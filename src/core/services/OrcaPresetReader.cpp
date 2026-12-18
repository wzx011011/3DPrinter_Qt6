#include <libslic3r/Preset.hpp>
#include <libslic3r/Semver.hpp>
#include <libslic3r/miniz_extension.hpp>

#include "OrcaPresetReader.h"
#include "OrcaPresetLimits.h"
#include "PresetService.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QTemporaryDir>

#include <algorithm>
#include <cstring>
#include <map>
#include <utility>

namespace OWzx
{
namespace
{
using namespace OrcaPresetLimits;

QVariant presetValue(const std::string &key, const Slic3r::ConfigOption &option)
{
  // SliceConfigBuilder consumes decoded ID strings and literal vector
  // columns. Grouped options instead need the native '#' separator.
  if (key == "print_settings_id" || key == "printer_settings_id")
    return QString::fromStdString(static_cast<const Slic3r::ConfigOptionString &>(option).value);
  if (option.is_vector() && option.type() != Slic3r::coPointsGroups && option.type() != Slic3r::coIntsGroups)
  {
    QStringList columns;
    for (const auto &column : static_cast<const Slic3r::ConfigOptionVectorBase &>(option).vserialize())
      columns.append(QString::fromStdString(column));
    return columns;
  }
  switch (option.type())
  {
  case Slic3r::coBool: return option.getBool();
  case Slic3r::coInt: return option.getInt();
  case Slic3r::coFloat: return option.getFloat();
  case Slic3r::coFloatOrPercent:
    if (!static_cast<const Slic3r::ConfigOptionFloatOrPercent &>(option).percent)
      return option.getFloat();
    break;
  default: break;
  }
  return QString::fromStdString(option.serialize());
}

// ConfigBase::load_from_json can stop at an invalid array yet report success.
// Native preset options are strings or homogeneous arrays of strings.
bool validArray(const QJsonArray &array)
{
  const bool nested = !array.isEmpty() && array.first().isArray();
  for (const auto &item : array)
  {
    if (!nested && item.isString())
      continue;
    if (!nested || !item.isArray())
      return false;
    for (const auto &part : item.toArray())
      if (!part.isString())
        return false;
  }
  return true;
}

bool parseJson(const QByteArray &bytes, const QString &stagingPath,
               QList<OrcaPresetRecord> &records)
{
  const auto doc = QJsonDocument::fromJson(bytes);
  if (!doc.isObject())
    return false;
  const auto json = doc.object();
  if (!json.contains(QStringLiteral("printer_settings_id")) &&
      !json.contains(QStringLiteral("print_settings_id")) &&
      !json.contains(QStringLiteral("filament_settings_id")))
    return true; // unrelated JSON, never sufficient for a successful import

  for (auto it = json.begin(); it != json.end(); ++it)
  {
    if ((it.key() == QStringLiteral("bed_custom_model") || it.key() == QStringLiteral("bed_custom_texture")) &&
        !it.value().isString())
      return false;
    if (it.key() == QStringLiteral("is_custom_defined"))
      continue;
    if (!it.value().isString() && !(it.value().isArray() && validArray(it.value().toArray())))
      return false;
  }

  // The upstream loader requires a filename. Archive entries never supply
  // filesystem paths, and the loader sees the exact bytes checked above.
  QFile file(stagingPath);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
      file.write(bytes) != bytes.size() || !file.flush())
    return false;
  file.close();

  Slic3r::DynamicPrintConfig config;
  Slic3r::ConfigSubstitutionContext context(Slic3r::ForwardCompatibilitySubstitutionRule::Enable);
  std::map<std::string, std::string> metadata;
  std::string reason;
  if (config.load_from_json(QDir::toNativeSeparators(stagingPath).toStdString(), context,
                            true, metadata, reason) != 0 ||
      !Slic3r::Semver::parse(metadata[BBL_JSON_KEY_VERSION]))
    return false;

  OrcaPresetRecord record;
  record.version = QString::fromStdString(metadata[BBL_JSON_KEY_VERSION]);
  record.name = QString::fromStdString(metadata[BBL_JSON_KEY_NAME]);
  if (record.name.trimmed().isEmpty() || record.name == QStringLiteral("project_settings") ||
      record.name == QStringLiteral(".") ||
      record.name == QStringLiteral("..") || record.name.contains('/') ||
      record.name.contains('\\') || record.name.contains(QChar::Null))
    return false;
  if (int(config.has("printer_settings_id")) + int(config.has("print_settings_id")) +
      int(config.has("filament_settings_id")) != 1)
    return false;
  if (config.has("printer_settings_id"))
    record.category = PresetService::PrinterCat;
  else if (config.has("print_settings_id"))
    record.category = PresetService::PrintCat;
  else if (config.has("filament_settings_id"))
    record.category = PresetService::FilamentCat;
  else
    return false;

  if (const auto *parent = config.option<Slic3r::ConfigOptionString>(BBL_JSON_KEY_INHERITS))
    record.parent = QString::fromStdString(parent->value);
  const auto &allowed = record.category == PresetService::PrinterCat ? Slic3r::Preset::printer_options()
                      : record.category == PresetService::FilamentCat ? Slic3r::Preset::filament_options()
                                                                      : Slic3r::Preset::print_options();
  for (const auto &key : config.keys())
  {
    // filament_colour is commented out of s_Preset_filament_options
    // (Preset.cpp:1524) but upstream Preset::save stores the whole config
    // verbatim, so imported files keep the palette; slot colours resolve
    // from this key (PresetService::filamentColourForPreset).
    const bool colourKey = key == "filament_colour"
                           && record.category == PresetService::FilamentCat;
    if (key == BBL_JSON_KEY_INHERITS ||
        (!colourKey && std::find(allowed.begin(), allowed.end(), key) == allowed.end()))
      continue;
    // Security: `post_process` is the one preset value OWzx executes
    // (GCodePostProcessor runs the script list on every G-code export,
    // mirroring upstream run_post_process_scripts_impl). An Orca-format
    // file cannot prove its origin, so its script lines never enter the
    // library; own scripts are re-entered through the process settings UI.
    if (key == "post_process")
      continue;
    const auto *option = config.option(key);
    record.values.insert(QString::fromStdString(key), presetValue(key, *option));
  }
  // Keep the original nonempty marker even if upstream compatibility
  // substitution turned a malformed path into an empty default.
  for (const auto &key : {QStringLiteral("bed_custom_model"), QStringLiteral("bed_custom_texture")})
    if (record.category == PresetService::PrinterCat && !json.value(key).toString().isEmpty())
      record.values.insert(key, json.value(key).toString());
  records.append(std::move(record));
  return true;
}

bool attachBedAssets(mz_zip_archive &zip, const QJsonObject &manifest,
                     const QHash<QString, mz_uint> &entries, const QHash<QString, qsizetype> &printers,
                     QList<OrcaPresetRecord> &records)
{
  const auto mapping = manifest.value(QStringLiteral("printer_asset"));
  if (mapping.isUndefined())
    return true;
  if (!mapping.isObject())
    return false;
  QSet<QString> listed;
  for (const auto &item : manifest.value(QStringLiteral("printer_config")).toArray())
  {
    const QString path = item.toString().replace('\\', '/');
    if (!printers.contains(path) || listed.contains(path))
      return false;
    listed.insert(path);
  }

  static const QRegularExpression model(QStringLiteral(R"(\Abed/[0-9]+/model\.(?i:stl)\z)"));
  static const QRegularExpression texture(QStringLiteral(R"(\Abed/[0-9]+/texture\.(?i:png|svg)\z)"));
  qint64 remaining = maxTotalAssets;
  QSet<QString> claimed;
  const auto assets = mapping.toObject();
  for (auto it = assets.begin(); it != assets.end(); ++it)
  {
    QString printer = it.key();
    printer.replace('\\', '/');
    if (!listed.remove(printer) || !it.value().isObject())
      return false;
    auto &record = records[printers.value(printer)];
    const auto files = it.value().toObject();
    for (auto file = files.begin(); file != files.end(); ++file)
    {
      const QString key = file.key();
      const QString path = file.value().toString().replace('\\', '/');
      const bool valid = (key == QStringLiteral("bed_custom_model") && model.match(path).hasMatch()) ||
                         (key == QStringLiteral("bed_custom_texture") && texture.match(path).hasMatch());
      if (!valid || !entries.contains(path) || claimed.contains(path))
        return false;
      claimed.insert(path);
      const mz_uint index = entries.value(path);
      mz_zip_archive_file_stat stat{};
      if (!mz_zip_reader_file_stat(&zip, index, &stat) || stat.m_is_directory ||
          !stat.m_uncomp_size || stat.m_uncomp_size > quint64(remaining))
        return false;
      QByteArray data(qsizetype(stat.m_uncomp_size), Qt::Uninitialized);
      if (!mz_zip_reader_extract_to_mem(&zip, index, data.data(), size_t(data.size()), 0))
        return false;
      remaining -= data.size();
      record.values.remove(key); // never expose the exporting machine's path
      record.bedAssets.insert(key, std::move(data));
      record.bedSuffixes.insert(key, path.section('.', -1).toLower());
    }
  }
  return true;
}

bool readArchive(const QString &path, const QString &stagingPath, QList<OrcaPresetRecord> &records)
{
  mz_zip_archive zip{};
  if (!Slic3r::open_zip_reader(&zip, QDir::toNativeSeparators(path).toStdString()))
    return false;
  const auto close = qScopeGuard([&] { Slic3r::close_zip_reader(&zip); });
  const mz_uint count = mz_zip_reader_get_num_files(&zip);
  if (count > maxEntries)
    return false;
  QHash<QString, mz_uint> entries;
  QHash<QString, qsizetype> printers;
  QJsonObject manifest;
  bool foundManifest = false;
  qint64 remaining = maxTotalJson;
  for (mz_uint i = 0; i < count; ++i)
  {
    mz_zip_archive_file_stat stat{};
    if (!mz_zip_reader_file_stat(&zip, i, &stat) ||
        mz_zip_reader_get_filename(&zip, i, nullptr, 0) != std::strlen(stat.m_filename) + 1)
      return false;
    QString entry = QString::fromUtf8(stat.m_filename);
    entry.replace('\\', '/');
    if (entry.isEmpty() || entry.startsWith('/') || entry.contains(':') ||
        entry.split('/').contains(QStringLiteral("..")) || entries.contains(entry) ||
        entry.contains(QChar::ReplacementCharacter))
      return false;
    entries.insert(entry, i);
    const QString leaf = entry.section('/', -1);
    if (!leaf.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive) ||
        leaf.startsWith(QStringLiteral("._")) || entry.startsWith(QStringLiteral("__MACOSX/")))
      continue;
    if (stat.m_uncomp_size > maxJson || stat.m_uncomp_size > quint64(remaining))
      return false;
    QByteArray bytes(qsizetype(stat.m_uncomp_size), Qt::Uninitialized);
    remaining -= bytes.size();
    if (!mz_zip_reader_extract_to_mem(&zip, i, bytes.data(), size_t(bytes.size()), 0))
      return false;
    if (leaf.compare(QStringLiteral("bundle_structure.json"), Qt::CaseInsensitive) == 0)
    {
      const auto doc = QJsonDocument::fromJson(bytes);
      if (foundManifest || !doc.isObject())
        return false;
      foundManifest = true;
      manifest = doc.object();
      continue;
    }
    const auto index = records.size();
    if (!parseJson(bytes, stagingPath, records))
      return false;
    if (index < records.size() && records.at(index).category == PresetService::PrinterCat)
      printers.insert(entry, index);
  }
  // Orca keeps imported presets under _local/<bundle_id> while OWzx uses
  // a single library. Only unqualify references within this very archive.
  const auto bundleId = manifest.value(QStringLiteral("id")).toString(
      manifest.value(QStringLiteral("bundle_id")).toString());
  if (!bundleId.isEmpty()) {
    const Slic3r::PresetOrigin origin(Slic3r::PresetOrigin::Kind::LocalBundle, bundleId.toStdString());
    QHash<QString, QString> localNames;
    for (const auto &record : std::as_const(records))
      localNames.insert(QString::fromStdString(Slic3r::get_preset_canonical_name(record.name.toStdString(), origin)),
                        record.name);
    for (auto &record : records)
      record.parent = localNames.value(record.parent, record.parent);
  }
  return attachBedAssets(zip, manifest, entries, printers, records);
}
}

bool readOrcaPresets(const QString &path, QList<OrcaPresetRecord> &out)
{
  const QFileInfo info(path);
  if (!info.isFile() || info.size() > maxArchive)
    return false;
  QTemporaryDir staging;
  if (!staging.isValid())
    return false;
  const QString stagingPath = staging.filePath(QStringLiteral("preset.json"));
  QList<OrcaPresetRecord> records;
  try
  {
    const QString suffix = info.suffix().toLower();
    if (suffix == QStringLiteral("json"))
    {
      QFile file(path);
      if (!file.open(QIODevice::ReadOnly))
        return false;
      const auto bytes = file.read(maxJson + 1);
      if (file.error() != QFile::NoError || bytes.size() > maxJson ||
          !parseJson(bytes, stagingPath, records))
        return false;
    }
    else if (suffix == QStringLiteral("zip") || suffix == QStringLiteral("orca_printer") ||
             suffix == QStringLiteral("orca_bundle") || suffix == QStringLiteral("orca_filament"))
    {
      if (!readArchive(path, stagingPath, records))
        return false;
    }
  }
  catch (const std::exception &)
  {
    return false;
  }
  if (records.isEmpty())
    return false;
  // Any nonempty path still present lacks a matching archive asset. Never
  // resolve such paths on this machine, including for standalone JSON.
  for (const auto &record : std::as_const(records))
    if (!record.values.value(QStringLiteral("bed_custom_model")).toString().isEmpty() ||
        !record.values.value(QStringLiteral("bed_custom_texture")).toString().isEmpty())
      return false;
  out.append(std::move(records));
  return true;
}
}
