#include <libslic3r/Preset.hpp>
#include <libslic3r/Semver.hpp>
#include <miniz.h>

#include "OrcaPresetWriter.h"
#include "OrcaPresetLimits.h"
#include "PresetService.h"
#include "core/util/ExportFile.h"
#include "core/util/PrintableArea.h"
#include "core/util/ProjectConfigOverlay.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPair>
#include <QScopeGuard>
#include <QUuid>

#include <sstream>

namespace OWzx
{
namespace
{
using namespace OrcaPresetLimits;

bool setOption(Slic3r::ConfigOption &option, const QVariant &value)
{
  if (option.type() == Slic3r::coPoints)
  {
    auto &points = static_cast<Slic3r::ConfigOptionPoints &>(option).values;
    points.clear();
    const auto coords = owzx::flatPointCoordsMm(value);
    if (coords.isEmpty() && (!value.toString().isEmpty() || !value.toList().isEmpty()))
      return false;
    for (qsizetype i = 0; i < coords.size(); i += 2)
      points.emplace_back(coords[i], coords[i + 1]);
    return true;
  }
  QString text;
  QStringList columns;
  if (owzx::formatProjectConfigArray(value, columns))
  {
    if (option.type() == Slic3r::coStrings)
    {
      auto &strings = static_cast<Slic3r::ConfigOptionStrings &>(option).values;
      strings.clear();
      strings.reserve(size_t(columns.size()));
      for (const auto &column : columns)
        strings.push_back(column.toStdString());
      return true;
    }
    // Config.cpp parses legacy string arrays such as K1C thumbnails with commas.
    if (option.is_scalar() && option.type() != Slic3r::coString && columns.size() != 1)
      return false;
    const bool grouped = option.type() == Slic3r::coPointsGroups || option.type() == Slic3r::coIntsGroups;
    text = columns.join(grouped ? '#' : ',');
  }
  else if (!owzx::formatProjectConfigScalar(value, text) && value.typeId() != QMetaType::QString)
    return false;
  if (option.type() == Slic3r::coBool || option.type() == Slic3r::coBools)
    text = owzx::projectBoolValues(text);
  return option.deserialize(text.toStdString());
}

bool encodePreset(const OrcaExportPreset &preset, const std::string &parent, std::string &payload)
{
  Slic3r::DynamicPrintConfig config;
  const auto &keys = preset.category == PresetService::PrinterCat ? Slic3r::Preset::printer_options()
                   : preset.category == PresetService::FilamentCat ? Slic3r::Preset::filament_options()
                                                                   : Slic3r::Preset::print_options();
  for (const auto &key : keys)
  {
    if (key == "inherits" || key == "bed_custom_texture" || key == "bed_custom_model")
      continue;
    const auto it = preset.values.constFind(QString::fromStdString(key));
    if (it == preset.values.cend() || config.has(key))
      continue;
    auto *option = config.option(key, true);
    if (!option || !setOption(*option, it.value())) {
      qWarning("Cannot encode preset option %s (%s)", key.c_str(), it.value().typeName());
      return false;
    }
  }
  if (preset.category == PresetService::FilamentCat)
  {
    // filament_colour sits outside s_Preset_filament_options (Preset.cpp
    // comments it out of the savable list) yet upstream Preset::save stores
    // the whole config verbatim, so an exported filament preset keeps the
    // palette exactly like an upstream user file;
    // PresetService::filamentColourForPreset reads it back on import.
    const auto colour = preset.values.constFind(QStringLiteral("filament_colour"));
    if (colour != preset.values.cend()
        && !setOption(*config.option("filament_colour", true), colour.value()))
    {
      qWarning("Cannot encode preset option filament_colour");
      return false;
    }
    config.option<Slic3r::ConfigOptionStrings>("filament_settings_id", true)->values = {preset.name.toStdString()};
  }
  else
    config.option<Slic3r::ConfigOptionString>(preset.category == PresetService::PrinterCat
        ? "printer_settings_id" : "print_settings_id", true)->value = preset.name.toStdString();
  config.option<Slic3r::ConfigOptionString>("inherits", true)->value = parent;
  // The manifest binds embedded assets. Empty overrides also prevent an
  // inherited custom bed from reappearing when explicitly cleared.
  if (preset.category == PresetService::PrinterCat)
    for (const char *key : {"bed_custom_model", "bed_custom_texture"})
      if (preset.values.contains(QString::fromLatin1(key)))
        config.option<Slic3r::ConfigOptionString>(key, true)->value.clear();

  std::ostringstream stream;
  const auto version = preset.version.toStdString();
  if (!Slic3r::Semver::parse(version))
    return false;
  config.save_to_json(stream, preset.name.toStdString(), "User", version);
  if (!stream)
    return false;
  payload = std::move(stream).str();
  return !payload.empty() && payload.size() <= maxJson;
}

bool addBedFiles(mz_zip_archive &zip, const QVariantHash &values, qsizetype index,
                 QJsonObject &assets, qint64 &remaining)
{
  for (const QString &key : {QStringLiteral("bed_custom_model"), QStringLiteral("bed_custom_texture")})
  {
    const QString source = values.value(key).toString();
    if (source.isEmpty())
      continue;
    const QFileInfo info(source);
    const QString ext = info.suffix().toLower();
    const bool model = key == QStringLiteral("bed_custom_model");
    if (!info.isAbsolute() || !info.isFile() || info.isSymLink() || info.size() > remaining ||
        (model ? ext != QStringLiteral("stl") : ext != QStringLiteral("png") && ext != QStringLiteral("svg")))
      return false;
    QFile file(source);
    if (!file.open(QIODevice::ReadOnly))
      return false;
    const QByteArray bytes = file.read(remaining + 1);
    if (bytes.isEmpty() || bytes.size() != info.size() || file.error() != QFile::NoError)
      return false;
    const QString entry = QStringLiteral("bed/%1/%2.%3").arg(index)
        .arg(model ? QStringLiteral("model") : QStringLiteral("texture"), ext);
    if (!mz_zip_writer_add_mem(&zip, entry.toUtf8().constData(), bytes.constData(),
                               size_t(bytes.size()), MZ_DEFAULT_COMPRESSION))
      return false;
    remaining -= bytes.size();
    assets.insert(key, entry);
  }
  return true;
}

bool writeArchive(QTemporaryFile &file, const QList<OrcaExportPreset> &presets,
                  const QHash<QPair<int, QString>, qsizetype> &indices)
{
  mz_zip_archive zip{};
  zip.m_pIO_opaque = &file;
  zip.m_pWrite = [](void *opaque, mz_uint64 offset, const void *data, size_t size) -> size_t {
    auto &output = *static_cast<QTemporaryFile *>(opaque);
    if (output.pos() != qint64(offset) && !output.seek(qint64(offset)))
      return 0;
    return output.write(static_cast<const char *>(data), qint64(size)) == qint64(size) ? size : 0;
  };
  if (!mz_zip_writer_init(&zip, 0))
    return false;
  const auto close = qScopeGuard([&] { mz_zip_writer_end(&zip); });
  const QString bundleId = QStringLiteral("offline_") + QUuid::createUuid().toString(QUuid::WithoutBraces);
  const Slic3r::PresetOrigin origin(Slic3r::PresetOrigin::Kind::LocalBundle, bundleId.toStdString());
  QJsonArray printers, processes, filaments;
  QJsonObject assets;
  qint64 jsonRemaining = maxTotalJson;
  qint64 assetRemaining = maxTotalAssets;
  for (const auto &preset : presets)
  {
    const bool printer = preset.category == PresetService::PrinterCat;
    const bool filament = preset.category == PresetService::FilamentCat;
    auto &list = printer ? printers : filament ? filaments : processes;
    const auto folder = printer ? QStringLiteral("printer/") : filament ? QStringLiteral("filament/")
                                                                         : QStringLiteral("process/");
    const QString entry = folder + preset.name + QStringLiteral(".json");
    // PresetBundle registers each earlier preset under its bundle-qualified
    // name. Only external factory parents are resolved by bare name.
    const auto parent = indices.contains({preset.category, preset.parent})
        ? Slic3r::get_preset_canonical_name(preset.parent.toStdString(), origin)
        : preset.parent.toStdString();
    std::string payload;
    if (!encodePreset(preset, parent, payload) || payload.size() > size_t(jsonRemaining) ||
        !mz_zip_writer_add_mem(&zip, entry.toUtf8().constData(), payload.data(),
                               payload.size(), MZ_DEFAULT_COMPRESSION))
      return false;
    jsonRemaining -= qint64(payload.size());
    if (printer)
    {
      QJsonObject files;
      if (!addBedFiles(zip, preset.values, printers.size(), files, assetRemaining))
        return false;
      if (!files.isEmpty())
        assets.insert(entry, files);
    }
    list.append(entry);
  }

  QJsonObject manifest{
      {"version", QStringLiteral("")},
      // BundleMetadata reads id for routing and bundle_id for the display name.
      {"id", bundleId}, {"bundle_id", bundleId},
      {"bundle_type", QStringLiteral("printer config bundle")},
      {"printer_preset_name", QStringLiteral("export")},
      {"printer_config", printers}, {"filament_config", filaments}, {"process_config", processes}};
  if (!assets.isEmpty())
    manifest.insert(QStringLiteral("printer_asset"), assets);
  const auto bytes = QJsonDocument(manifest).toJson(QJsonDocument::Compact);
  return zip.m_total_files < maxEntries && bytes.size() <= maxJson && bytes.size() <= jsonRemaining &&
         mz_zip_writer_add_mem(&zip, "bundle_structure.json", bytes.constData(), size_t(bytes.size()),
                               MZ_DEFAULT_COMPRESSION) && mz_zip_writer_finalize_archive(&zip);
}
}

bool writeOrcaPresetBundle(const QString &path, const QList<OrcaExportPreset> &presets)
{
  const QFileInfo target(path);
  if (presets.isEmpty() || presets.size() >= maxEntries || target.exists() || target.isSymLink())
    return false;
  QHash<QPair<int, QString>, qsizetype> indices;
  for (qsizetype i = 0; i < presets.size(); ++i)
  {
    const auto &preset = presets.at(i);
    const QString &name = preset.name;
    const QPair<int, QString> key{preset.category, name};
    if (preset.category < PresetService::PrintCat || preset.category > PresetService::PrinterCat ||
        name.trimmed().isEmpty() || name.trimmed() != name || name == QStringLiteral(".") ||
        name == QStringLiteral("..") || name == QStringLiteral("project_settings") ||
        name.compare(QStringLiteral("bundle_structure"), Qt::CaseInsensitive) == 0 ||
        name.startsWith(QStringLiteral("._")) || name.contains('/') || name.contains('\\') ||
        name.contains(':') || name.contains(QChar::Null) || name.contains(QChar::ReplacementCharacter) ||
        name.toUtf8().size() > 250 || indices.contains(key))
      return false;
    indices.insert(key, i);
  }
  for (qsizetype i = 0; i < presets.size(); ++i)
  {
    const auto &preset = presets.at(i);
    const auto parent = indices.value({preset.category, preset.parent}, -1);
    if (parent >= i)
      return false;
  }
  QTemporaryFile file(target.absoluteDir().filePath(QStringLiteral(".owzx-XXXXXX.orca_bundle")));
  try
  {
    if (!file.open() || !writeArchive(file, presets, indices) || !file.flush())
      return false;
    file.close();
    return file.error() == QFile::NoError && publishNewExport(file, target.absoluteFilePath());
  }
  catch (const std::exception &)
  {
    return false;
  }
}
}
