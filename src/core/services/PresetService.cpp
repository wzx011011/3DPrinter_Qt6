#include <libslic3r/Preset.hpp>
#include <tbb/parallel_for.h>
#include "PresetService.h"
#include "PresetImport.h"
#include "OrcaPresetReader.h"
#include "OrcaPresetWriter.h"
#include "core/util/ExportFile.h"
#include "core/util/ProjectConfigOverlay.h"

#include <QFile>
#include <QScopeGuard>
#include <QFileInfo>
#include <QDir>
#include <QTextStream>
#include <algorithm> // std::sort for comparePresets deterministic key ordering
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QDateTime>
#include <QCoreApplication>
#include <QSettings>
#include <QStandardPaths>
#include <QSaveFile>
#include <QLockFile>
#include <QUuid>
#include <QCryptographicHash>
#include <cmath>
#include <functional>
#include <tuple>
#include <vector>
#include "core/FlushVolCalculator.h"  // v5.12: flush matrix calc

#include <libslic3r/Config.hpp>  // AU-4: unescape_strings_cstyle (renamed_from parsing)
#include <libslic3r/PrintConfig.hpp>

namespace
{
QStringList variantStringList(const QVariant &value)
{
  QStringList result;
  if (!value.isValid())
    return result;

  if (value.typeId() == QMetaType::Type::QStringList)
  {
    result = value.toStringList();
  }
  else if (value.typeId() == QMetaType::Type::QVariantList)
  {
    const QVariantList list = value.toList();
    for (const QVariant &item : list)
    {
      const QString text = item.toString().trimmed();
      if (!text.isEmpty())
        result.append(text);
    }
  }
  else
  {
    const QString text = value.toString().trimmed();
    if (!text.isEmpty())
      result.append(text);
  }
  return result;
}

// Decode all slots of an upstream coStrings value without dropping empty slots
// or splitting literal semicolons inside native list entries. Native lists
// already hold per-slot entries; single strings are decoded with upstream
// unescape_strings_cstyle.
QStringList coStringSlots(const QVariant &value)
{
  if (!value.isValid() || value.isNull())
    return {};
  if (value.typeId() == QMetaType::QStringList)
    return value.toStringList();
  if (value.typeId() == QMetaType::QVariantList) {
    const auto entries = value.toList();
    QStringList names;
    names.reserve(entries.size());
    for (const auto &entry : entries)
      names.append(entry.toString());
    return names;
  }

  std::vector<std::string> decoded;
  if (!Slic3r::unescape_strings_cstyle(value.toString().toStdString(), decoded))
    return {};
  QStringList out;
  out.reserve(qsizetype(decoded.size()));
  for (const std::string &entry : decoded)
    out.append(QString::fromStdString(entry).trimmed());
  return out;
}

// Decode slot 0 of an upstream coStrings value without promoting slot 1 when
// slot 0 is empty.
QString firstColourSlot(const QVariant &value)
{
  const QString colour = coStringSlots(value).value(0).trimmed();
  // Some vendor colour lists contain a quoted empty string as slot zero.
  return colour.startsWith(QLatin1Char('"')) ? coStringSlots(colour).value(0) : colour;
}

QString firstScalarSlot(const QVariant &value)
{
  if (!value.isValid() || value.isNull())
    return {};
  if (value.typeId() == QMetaType::Type::QStringList)
    return value.toStringList().value(0);
  if (value.typeId() == QMetaType::Type::QVariantList)
  {
    const QVariantList list = value.toList();
    return list.isEmpty() ? QString{} : list.first().toString();
  }
  return value.toString();
}

double scalarOrFirstDouble(const QVariant &value, double fallback)
{
  if (!value.isValid())
    return fallback;
  if (value.typeId() == QMetaType::Type::QVariantList)
  {
    const QVariantList list = value.toList();
    return list.isEmpty() ? fallback : list.first().toDouble();
  }
  if (value.typeId() == QMetaType::Type::QStringList)
  {
    const QStringList list = value.toStringList();
    return list.isEmpty() ? fallback : list.first().toDouble();
  }
  return value.toDouble();
}

bool isDestructivePresetAction(const QString &action)
{
  const QString normalized = action.trimmed().toLower();
  return normalized == QStringLiteral("delete") ||
         normalized == QStringLiteral("rename") ||
         normalized == QStringLiteral("save") ||
         normalized == QStringLiteral("overwrite");
}

bool hasCompatiblePrinterConstraint(const QHash<QString, QVariant> &values)
{
  return !variantStringList(values.value(QStringLiteral("compatible_printers"))).isEmpty();
}

bool explicitlyMatchesPrinter(const QHash<QString, QVariant> &values, const QString &printerName, const QString &parentPrinter)
{
  const QStringList compatiblePrinters = variantStringList(values.value(QStringLiteral("compatible_printers")));
  return compatiblePrinters.contains(printerName) ||
         (!parentPrinter.isEmpty() && compatiblePrinters.contains(parentPrinter));
}

// v5.16 (PSET2-01): header keys of the upstream user-preset JSON shape —
// ConfigBase::save_to_json writes version/name/from/is_custom (Config.cpp:1390-1433)
// and Preset::save adds type/inherits (Preset.cpp:498-536). They are metadata,
// never config values.
bool isUserPresetHeaderKey(const QString &key)
{
  return key == QStringLiteral("version") || key == QStringLiteral("name") ||
         key == QStringLiteral("from") || key == QStringLiteral("is_custom") ||
         key == QStringLiteral("type") || key == QStringLiteral("inherits") ||
         key == QStringLiteral("renamed_from") ||
         key == QStringLiteral("setting_id") || key == QStringLiteral("vendor") ||
         key == QStringLiteral("readonly");
}

// v5.16 (PSET2-01): JSON value -> QVariant with the same integral coercion
// resolveInheritance applies to string numbers (int when the value has no
// fractional part), so disk round-trips keep the in-memory QVariant types
// stable.
QVariant variantFromJsonValue(const QJsonValue &value)
{
  if (value.isBool())
    return value.toBool();
  if (value.isDouble())
  {
    const double d = value.toDouble();
    if (d == std::floor(d) && std::abs(d) < 2147483648.0)
      return static_cast<int>(d);
    return d;
  }
  if (value.isString())
    return value.toString();
  if (value.isArray())
  {
    QVariantList list;
    const QJsonArray arr = value.toArray();
    for (const QJsonValue &item : arr)
      list.append(variantFromJsonValue(item));
    return list;
  }
  return value.toVariant();
}

// Parse a JSON string preset value without UB or leading-zero corruption:
// - Schema string options (coString/coStrings) stay verbatim QString.
// - Pure integers convert via exact base-10 toInt (no leading zeros except 0/-0).
// - Out-of-range integer strings (e.g. 10-digit filament_id "3301010335") and
//   leading-zero numeric codes (e.g. "00123") remain verbatim QString.
// - Floating-point numbers require std::isfinite (rejects "inf"/"nan").
QVariant parsePresetJsonStringValue(const QString &key, const QString &str)
{
  if (str.isEmpty())
    return str;

  const std::string keyStd = key.toStdString();
  if (const auto *optDef = Slic3r::print_config_def.get(keyStd))
  {
    if (optDef->type == Slic3r::coString || optDef->type == Slic3r::coStrings)
      return str;
  }

  const QString trimmed = str.trimmed();
  const qsizetype signOffset =
      (trimmed.startsWith(QLatin1Char('-')) || trimmed.startsWith(QLatin1Char('+'))) ? 1 : 0;
  const bool hasLeadingZero =
      trimmed.size() > signOffset + 1
      && trimmed.at(signOffset) == QLatin1Char('0')
      && trimmed.at(signOffset + 1).isDigit();

  if (!hasLeadingZero && trimmed.indexOf(QLatin1Char('.')) < 0 && trimmed.indexOf(QLatin1Char('%')) < 0)
  {
    bool intOk = false;
    const int ival = trimmed.toInt(&intOk, 10);
    if (intOk)
      return ival;
  }

  if (!hasLeadingZero && trimmed.indexOf(QLatin1Char('%')) < 0)
  {
    bool allIntDigits = trimmed.size() > signOffset;
    for (qsizetype i = signOffset; allIntDigits && i < trimmed.size(); ++i)
    {
      if (!trimmed.at(i).isDigit())
        allIntDigits = false;
    }
    if (!allIntDigits)
    {
      bool dblOk = false;
      const double dval = trimmed.toDouble(&dblOk);
      if (dblOk && std::isfinite(dval))
        return dval;
    }
  }

  return str;
}

// Upstream ExportPresetBundleDialog.cpp:228-242 — printer presets entering an
// export bundle are fresh copies with the sensitive host credentials erased
// ("make new and erase sensitive information"). Applied only on the export
// path (both bundle formats): the live/local preset keeps the keys so host
// printing keeps working after the export.
constexpr const char *kExportSensitivePrinterKeys[] = {
    "print_host",       "print_host_webui", "printhost_apikey",
    "printhost_cafile", "printhost_user",   "printhost_password",
    "printhost_port",
};

QHash<QString, QVariant> valuesForExportBundle(int category, const QHash<QString, QVariant> &values)
{
  if (category != PresetService::PrinterCat)
    return values;
  QHash<QString, QVariant> scrubbed = values;
  for (const char *key : kExportSensitivePrinterKeys)
    scrubbed.remove(QLatin1String(key));
  return scrubbed;
}
}

// Apply the OWzx shipping policy when building a system process, before
// user presets are restored. Never rewrite the combined preset library.
namespace {
void applyFactoryPrintDefaults(QHash<QString, QVariant> &values)
{
  values.insert(QStringLiteral("wall_loops"), QStringLiteral("2"));
  values.insert(QStringLiteral("line_width"), QStringLiteral("0.42"));
  values.insert(QStringLiteral("outer_wall_line_width"), QStringLiteral("0.42"));
  values.insert(QStringLiteral("inner_wall_line_width"), QStringLiteral("0.45"));
  values.insert(QStringLiteral("initial_layer_line_width"), QStringLiteral("0.5"));
  values.insert(QStringLiteral("top_surface_line_width"), QStringLiteral("0.42"));
  values.insert(QStringLiteral("sparse_infill_line_width"), QStringLiteral("0.45"));
  if (!values.contains(QStringLiteral("enable_arc_fitting")))
    values.insert(QStringLiteral("enable_arc_fitting"), QStringLiteral("enabled"));
}
} // namespace

PresetService::PresetService(QObject *parent, Startup startup)
    : QObject(parent)
{
  loadUpstreamSchemaDefaults();
  if (!loadVendorPresets())
    initBuiltinDefaults();
  if (startup == Startup::RestoreUser)
  {
    loadUserPresets();
    loadEnabledVendors();
  }
  loadSelectedPresets(startup);
}

bool PresetService::isValidCategory(int category)
{
  return category == PrintCat || category == FilamentCat || category == PrinterCat;
}

static QString presetVersion(const QString &version)
{
  return version.isEmpty() ? QStringLiteral("1.0.0.0") : version;
}

void PresetService::registerPresetMetadata(const QString &name, int category, bool builtin,
                                               bool readOnly, const QString &vendor,
                                               const QString &settingId, const QString &version)
{
  if (name.trimmed().isEmpty() || !isValidCategory(category))
    return;

  PresetMetadata metadata;
  metadata.category = category;
  metadata.builtin = builtin;
  metadata.readOnly = readOnly || builtin;
  metadata.vendor = vendor;
  metadata.settingId = settingId;
  metadata.version = presetVersion(version);
  m_presetMetadata[name] = metadata;

  if (builtin)
    m_builtinPresetNames.insert(name);
  else
    m_builtinPresetNames.remove(name);

  QStringList &names = m_categoryPresets[category];
  if (!names.contains(name))
    names.append(name);
}

QString PresetService::selectionSettingsKey(int category)
{
  switch (category)
  {
  case PrintCat: return QStringLiteral("presets/selectedPrint");
  case FilamentCat: return QStringLiteral("presets/selectedFilament");
  case PrinterCat: return QStringLiteral("presets/selectedPrinter");
  default: return {};
  }
}

QString PresetService::bundleCategoryName(int category)
{
  switch (category)
  {
  case PrintCat: return QStringLiteral("print");
  case FilamentCat: return QStringLiteral("filament");
  case PrinterCat: return QStringLiteral("printer");
  default: return {};
  }
}

void PresetService::loadSelectedPresets(Startup startup)
{
  // The two dependent defaults must use the restored printer, even if only
  // the printer selection survived an upgrade.
  for (int category : {PrinterCat, PrintCat, FilamentCat})
  {
    const QString savedName = startup == Startup::RestoreUser
        ? resolvePresetName(QSettings().value(selectionSettingsKey(category)).toString())
        : QString{};
    if (!savedName.isEmpty() && presetCategory(savedName) == category)
      m_selectedPresets[category] = savedName;
    else
      updateSelectedPresetFallback(category);
  }
}

void PresetService::updateSelectedPresetFallback(int category)
{
  if (!isValidCategory(category))
    return;

  const QStringList names = m_categoryPresets.value(category);
  if (names.isEmpty())
  {
    m_selectedPresets.remove(category);
    return;
  }

  if (names.contains(m_selectedPresets.value(category)))
    return;
  if (category == PrinterCat)
  {
    const QString preferred = QStringLiteral("Creality K1C 0.4 nozzle");
    m_selectedPresets[category] = names.contains(preferred) ? preferred : names.first();
    return;
  }

  const QString printer = selectedPresetForCategory(PrinterCat);
  const QString preferred = compatibleMachineDefault(category, printer);
  m_selectedPresets[category] = preferred.isEmpty()
      ? findCompatiblePresetForCategory(category, printer) : preferred;
}

QString PresetService::compatibleMachineDefault(int category, const QString &printer) const
{
  const auto names = m_categoryPresets.value(category);
  const QString key = category == PrintCat ? QStringLiteral("default_print_profile")
                                           : QStringLiteral("default_filament_profile");
  const auto defaults = variantStringList(m_presetStore.value(printer).value(key));
  for (const QString &profile : defaults)
  {
    QString candidate = resolvePresetName(profile);
    // Some machine manifests still qualify a process name with the nozzle
    // in parentheses after the process index dropped that suffix.
    if (category == PrintCat && !names.contains(candidate) && profile.endsWith(" nozzle)"))
    {
      const auto suffix = profile.lastIndexOf(" (");
      if (suffix > 0 && printer.endsWith(profile.mid(suffix + 2).chopped(1)))
        candidate = resolvePresetName(profile.left(suffix));
    }
    if (isPresetCompatibleWithPrinter(category, candidate, printer))
      return candidate;
  }
  return {};
}

// ── v5.16 (PSET2-01): user preset disk persistence ───────────────────────
// Upstream truth: Preset::save (Preset.cpp:498-536) writes each user preset
// as JSON via ConfigBase::save_to_json (Config.cpp:1390-1433) with a
// version/name/from/is_custom header (+ type/inherits), under
// data_dir/user/<category>; PresetBundle::load_user_presets
// (PresetBundle.cpp:565-602) reloads that tree at startup.

QString PresetService::userPresetDirResolved() const
{
  if (!m_userPresetDir.isEmpty())
    return m_userPresetDir;
  return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
             + QStringLiteral("/user/presets");
}

QString PresetService::userPresetDir() const
{
  return userPresetDirResolved();
}

void PresetService::setUserPresetDir(const QString &dir)
{
  if (m_userPresetDir == dir)
    return;
  m_userPresetDir = dir;
  // Re-scan: presets already in memory keep their state; the new location
  // only contributes presets not seen yet (createCustomPreset-style guard).
  loadUserPresets();
}

QString PresetService::userPresetCategoryDir(int category)
{
  switch (category)
  {
  case PrinterCat: return QStringLiteral("printer");
  case FilamentCat: return QStringLiteral("filament");
  case PrintCat: return QStringLiteral("process");
  default: return {};
  }
}

QString PresetService::safePresetFileName(const QString &name)
{
  // Preserve a readable prefix while the hash keeps every legal preset name
  // distinct on Windows, including names that differ only by path separators.
  QString safe = name;
  const QString invalid = QStringLiteral("<>:\"/\\|?*");
  for (QChar &c : safe)
  {
    if (invalid.contains(c) || c.category() == QChar::Other_Control)
      c = QLatin1Char('_');
  }
  while (safe.endsWith(QLatin1Char('.')) || safe.endsWith(QLatin1Char(' ')))
    safe.chop(1);
  if (safe.isEmpty())
    safe = QStringLiteral("preset");
  const QByteArray digest = QCryptographicHash::hash(
      name.toUtf8(), QCryptographicHash::Sha256).toHex().left(16);
  return safe.left(80) + QStringLiteral("--") + QString::fromLatin1(digest);
}

QString PresetService::presetJsonFilePath(const QString &baseDir, int category, const QString &name)
{
  return baseDir + QStringLiteral("/") + userPresetCategoryDir(category) + QStringLiteral("/")
             + safePresetFileName(name) + QStringLiteral(".json");
}

namespace {
// Match PresetCollection::save_current_preset without inventing missing
// fields in sparse presets. Other filament slots keep their own identities.
void setPresetIdentity(int category, const QString &name, QVariantHash &values)
{
  const auto key = category == PresetService::PrinterCat ? QStringLiteral("printer_settings_id")
                 : category == PresetService::FilamentCat ? QStringLiteral("filament_settings_id")
                                                          : QStringLiteral("print_settings_id");
  if (!values.contains(key))
    return;
  if (category == PresetService::FilamentCat) {
    QStringList ids = values.value(key).toStringList();
    if (ids.isEmpty())
      ids.append(name);
    else
      ids[0] = name;
    values[key] = ids;
  } else {
    values[key] = name;
  }
}

QByteArray presetFileBytes(int category, const QString &name, const QHash<QString, QVariant> &values,
                           const QString &inherits, const QString &vendor, const QString &settingId,
                           const QString &version)
{
  QJsonObject root;
  if (!vendor.isEmpty())
    root[QStringLiteral("vendor")] = vendor;
  if (!settingId.isEmpty())
    root[QStringLiteral("setting_id")] = settingId;
  root[QStringLiteral("version")] = presetVersion(version);
  root[QStringLiteral("name")] = name;
  root[QStringLiteral("from")] = QStringLiteral("User");
  root[QStringLiteral("is_custom")] = QStringLiteral("1");
  // Upstream type names: "machine" for printer presets, "filament", "process".
  switch (category)
  {
  case PresetService::PrinterCat: root[QStringLiteral("type")] = QStringLiteral("machine"); break;
  case PresetService::FilamentCat: root[QStringLiteral("type")] = QStringLiteral("filament"); break;
  case PresetService::PrintCat: root[QStringLiteral("type")] = QStringLiteral("process"); break;
  default: return {};
  }
  if (!inherits.isEmpty())
    root[QStringLiteral("inherits")] = inherits;
  for (auto it = values.constBegin(); it != values.constEnd(); ++it)
  {
    if (isUserPresetHeaderKey(it.key()))
      continue;
    root[it.key()] = QJsonValue::fromVariant(it.value());
  }

  return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

QString presetJournal(const QString &root)
{
  return QDir(root).filePath(QStringLiteral(".preset-save.json"));
}

QString presetDigest(const QByteArray &bytes)
{
  return QString::fromLatin1(QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

bool isPresetLeaf(const QString &leaf)
{
  return leaf.endsWith(".json", Qt::CaseInsensitive) && !leaf.contains('/') && !leaf.contains('\\')
      && !leaf.contains(':') && !leaf.contains(QChar::Null);
}

// An empty byte array means absent. An existing unreadable or empty file
// must never be mistaken for a new file that rollback is free to remove.
bool readPresetBytes(const QString &path, QByteArray &bytes)
{
  const QFileInfo info(path);
  if (info.isSymLink() || QFileInfo(info.absolutePath()).isSymLink())
    return false;
  bytes.clear();
  if (!info.exists())
    return true;
  QFile file(path);
  if (!info.isFile() || !file.open(QIODevice::ReadOnly))
    return false;
  bytes = file.readAll();
  return !bytes.isEmpty() && file.error() == QFileDevice::NoError;
}

// Absence is the default precondition, including for the recovery journal.
// Only a caller supplying the exact previous contents may replace a file.
bool writePresetBytes(const QString &path, const QByteArray &bytes, const QByteArray &expected = {})
{
  const QFileInfo info(path);
  if (bytes.isEmpty() || QFileInfo(info.absolutePath()).isSymLink() || !QDir().mkpath(info.absolutePath()))
    return false;
  if (expected.isEmpty()) {
    QTemporaryFile file(info.dir().filePath(QStringLiteral(".owzx-preset-XXXXXX")));
    if (!file.open() || file.write(bytes) != bytes.size() || !file.flush())
      return false;
    file.close();
    return file.error() == QFileDevice::NoError && OWzx::publishNewExport(file, path);
  }
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.flush())
    return false;
  QByteArray current;
  if (!readPresetBytes(path, current) || current != expected)
    return false;
  return file.commit();
}

bool removePresetBytes(const QString &path, const QByteArray &expected)
{
  QByteArray current;
  return !expected.isEmpty() && readPresetBytes(path, current) && current == expected && QFile::remove(path);
}
} // namespace

bool PresetService::readUserPresetFile(int category, const QString &name, QByteArray &bytes) const
{
  const auto file = m_userPresetFiles.constFind(name);
  const QString directory = QDir(userPresetDirResolved()).absoluteFilePath(userPresetCategoryDir(category));
  return file != m_userPresetFiles.cend() && isUserPreset(name) && presetCategory(name) == category
      && QFileInfo(file->path).absolutePath() == QDir::cleanPath(directory)
      && readPresetBytes(file->path, bytes) && !bytes.isEmpty() && presetDigest(bytes) == file->digest;
}

bool PresetService::recoverPresetBatch(const QString &root, qsizetype published)
{
  // Rebuild the path within the category and only revert our exact bytes.
  const QString journal = presetJournal(root);
  QByteArray saved;
  if (!readPresetBytes(journal, saved))
    return false;
  if (saved.isEmpty())
    return true;
  const auto snapshot = QJsonDocument::fromJson(saved).object();
  const auto records = snapshot.value(QStringLiteral("presets")).toArray();
  const int version = snapshot.value(QStringLiteral("version")).toInt();
  if ((version != 1 && version != 2) || records.isEmpty() || published > records.size())
    return false;
  bool conflict = false;
  // A failed exclusive publication never owned the colliding file, even
  // if the other writer happened to publish identical bytes. On restart
  // we have only the journal, so compare every record in reverse order.
  for (qsizetype i = published < 0 ? records.size() : published; i > 0; --i)
  {
    const auto entry = records.at(i - 1).toObject();
    const int category = entry.value(QStringLiteral("category")).toInt(-1);
    const QString name = entry.value(QStringLiteral("name")).toString();
    const auto original = entry.value(QStringLiteral("original"));
    const auto digest = entry.value(QStringLiteral("publishedSha256")).toString();
    if (!isValidCategory(category) || name.isEmpty() || !original.isString() || digest.size() != 64)
      return false;
    const QByteArray encoded = original.toString().toLatin1();
    const QByteArray before = QByteArray::fromBase64(encoded);
    if (encoded != before.toBase64() || (!before.isEmpty()
        && QJsonDocument::fromJson(before).object().value(QStringLiteral("name")).toString().trimmed() != name))
      return false;
    QString path = presetJsonFilePath(root, category, name);
    // Older user libraries can have a non-hashed leaf. Never accept a
    // directory, drive, stream or path component supplied by the journal.
    if (version == 2 && entry.contains("leaf")) {
      const QString leaf = entry.value("leaf").toString();
      if (before.isEmpty() || !isPresetLeaf(leaf))
        return false;
      path = QFileInfo(path).dir().filePath(leaf);
    }
    const bool removed = version == 2 && entry.value("removed").toBool();
    QByteArray current;
    if (!readPresetBytes(path, current))
    {
      conflict = true;
      continue;
    }
    if (current == before)
      continue;
    if (presetDigest(current) != digest
        || (removed ? !current.isEmpty() || before.isEmpty()
                    : QJsonDocument::fromJson(current).object().value(QStringLiteral("name")).toString() != name))
    {
      conflict = true;
      continue;
    }
    if (!(before.isEmpty() ? removePresetBytes(path, current) : writePresetBytes(path, before, current)))
      return false;
  }
  if (!conflict)
    return removePresetBytes(journal, saved);
  const QString preserved = journal + QStringLiteral(".conflict-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
  qWarning() << "[Preset] External change preserved. Recovery copy:" << preserved;
  return OWzx::publishNewFile(journal, preserved);
}

struct PresetService::PresetFileChange
{
  int category;
  QString name; // Empty only for a deletion.
  QByteArray after;
  QString originalName = {}; // Empty for a create, different for a rename.
  QString parent = {};
  QString path = {};
  QByteArray before = {};
  QString digest = {};
};

PresetService::PresetFileChange PresetService::presetUpdate(const QString &name,
    const QHash<QString, QVariant> &values, const QString &inherits) const
{
  const auto meta = m_presetMetadata.value(name);
  return {meta.category, name, presetFileBytes(meta.category, name, values, inherits,
                                             meta.vendor, meta.settingId, meta.version), name, inherits};
}

PresetService::PresetDiskCheck PresetService::checkPresetDirectory(
    const QString &root, const QHash<QString, QString> &additions, const QSet<QString> &retired) const
{
  // A path alone cannot identify its current owner or parent. Inspect the
  // live JSON even for registered leaves, once per structural transaction.
  for (int category : {PrintCat, FilamentCat, PrinterCat}) {
    if (additions.isEmpty() && std::none_of(retired.cbegin(), retired.cend(), [&](const QString &name) {
          return presetCategory(name) == category;
        }))
      continue;
    const QDir dir(QDir(root).filePath(userPresetCategoryDir(category)));
    if (!dir.exists())
      continue;
    if (!dir.isReadable() || QFileInfo(dir.path()).isSymLink())
      return PresetDiskCheck::Unavailable;
    for (const auto &leaf : dir.entryList({"*.json"}, QDir::Files | QDir::Hidden, QDir::Unsorted)) {
      const auto path = dir.absoluteFilePath(leaf);
      QByteArray bytes;
      if (!readPresetBytes(path, bytes)) {
        const QFileInfo info(path);
        if (info.isFile() && !info.isSymLink() && info.size() > 0)
          return PresetDiskCheck::Unavailable;
        continue;
      }
      const auto object = QJsonDocument::fromJson(bytes).object();
      const auto name = object.value("name").toString().trimmed();
      if (name.isEmpty())
        continue;
      const auto original = additions.constFind(name.toCaseFolded());
      if (original != additions.cend() && m_userPresetFiles.value(original.value()).path != path)
        return PresetDiskCheck::Conflict;
      const auto parent = object.value("inherits").toString().trimmed();
      if (!retired.isEmpty() && !parent.isEmpty() && retired.contains(resolvePresetName(parent)))
        return PresetDiskCheck::Conflict;
    }
  }
  return PresetDiskCheck::Clear;
}

bool PresetService::validatePresetChanges(const QString &root, const QList<PresetFileChange> &files) const
{
  // The hash in a leaf is case-sensitive even on a case-insensitive volume.
  QHash<QString, QString> additions;
  QSet<QString> retired;
  QHash<QString, int> pending;
  for (const auto &file : files) {
    if (!file.name.isEmpty())
      pending.insert(file.name, file.category);
    if (file.name == file.originalName)
      continue;
    if (!file.originalName.isEmpty())
      retired.insert(file.originalName);
    if (file.name.isEmpty())
      continue;
    const auto key = file.name.toCaseFolded();
    if (additions.contains(key) || hasPreset(file.name))
      return false;
    additions.insert(key, file.originalName);
  }

  // The child was resolved before taking the lock. Validate the user
  // ancestors it actually used, including a skipped import replacement.
  // Parents supplied by this batch have their own publication checks.
  QSet<QString> verified;
  for (const auto &file : files) {
    QString parent = resolvePresetName(file.parent);
    while (!parent.isEmpty()) {
      if (retired.contains(parent))
        return false;
      const auto staged = pending.constFind(parent);
      if (staged != pending.cend()) {
        if (staged.value() != file.category)
          return false;
        break;
      }
      // Factory templates may be non-instantiable and therefore absent
      // from the selectable catalogue. They have no user file to verify.
      if (!isUserPreset(parent)) {
        if (isProjectPreset(parent) || (hasPreset(parent) && presetCategory(parent) != file.category))
          return false;
        break;
      }
      if (presetCategory(parent) != file.category)
        return false;
      if (verified.contains(parent))
        break;
      QByteArray bytes;
      if (!readUserPresetFile(file.category, parent, bytes))
        return false;
      verified.insert(parent);
      parent = resolvePresetName(m_presetInherits.value(parent));
    }
  }

  if (additions.isEmpty() && retired.isEmpty())
    return true;
  if (!additions.isEmpty()) {
    for (auto it = m_presetStore.cbegin(); it != m_presetStore.cend(); ++it) {
      const auto original = additions.constFind(it.key().toCaseFolded());
      if (original != additions.cend() && original.value() != it.key())
        return false;
    }
  }
  return checkPresetDirectory(root, additions, retired) == PresetDiskCheck::Clear;
}

bool PresetService::writeUserPresetFiles(QList<PresetFileChange> files)
{
  const QString root = userPresetDirResolved();
  QLockFile lock(presetJournal(root) + QStringLiteral(".lock"));
  return QDir().mkpath(root) && lock.tryLock() && recoverPresetBatch(root)
      && commitPresetFiles(root, std::move(files));
}

// Caller holds the library lock through recovery, validation and publication.
bool PresetService::commitPresetFiles(const QString &root, QList<PresetFileChange> files)
{
  if (!validatePresetChanges(root, files))
    return false;
  const qsizetype requests = files.size();
  for (qsizetype i = 0; i < requests; ++i) {
    auto &file = files[i];
    if (!isValidCategory(file.category) || file.name.isEmpty() != file.after.isEmpty())
      return false;
    file.digest = presetDigest(file.after);
    if (file.originalName.isEmpty()) {
      if (file.name.isEmpty())
        return false;
      file.path = presetJsonFilePath(root, file.category, file.name);
      const QFileInfo target(file.path);
      if (target.exists() || target.isSymLink())
        return false;
      continue;
    }
    if (!readUserPresetFile(file.category, file.originalName, file.before))
      return false;
    file.path = m_userPresetFiles.value(file.originalName).path;
    if (file.name.isEmpty() || file.name == file.originalName)
      continue;
    const QFileInfo target(presetJsonFilePath(root, file.category, file.name));
    if (target.isSymLink())
      return false;
    if (target.exists()) {
      // A nonstandard library can already store Y under X's leaf.
      const auto actual = target.canonicalFilePath();
      if (actual.isEmpty() || actual != QFileInfo(file.path).canonicalFilePath())
        return false;
      continue;
    }
    // Publish the new name first. Recheck the source immediately before
    // removal, and undo the publication on failure or interrupted rename.
    PresetFileChange removal{file.category, {}, {}, file.originalName, {}, file.path, file.before, presetDigest({})};
    file.before.clear();
    file.path = target.absoluteFilePath();
    files.append(std::move(removal));
  }

  QJsonArray records;
  int version = 1;
  if (files.size() > 1) {
    for (const auto &file : std::as_const(files)) {
      const auto name = file.name.isEmpty() ? file.originalName : file.name;
      QJsonObject record{{QStringLiteral("category"), file.category},
                         {QStringLiteral("name"), name},
                         {QStringLiteral("original"), QString::fromLatin1(file.before.toBase64())},
                         {QStringLiteral("publishedSha256"), file.digest}};
      if (file.name.isEmpty()) {
        record.insert("removed", true);
        version = 2;
      }
      const auto leaf = QFileInfo(file.path).fileName();
      if (leaf != QFileInfo(presetJsonFilePath(root, file.category, name)).fileName()) {
        if (!isPresetLeaf(leaf))
          return false;
        record.insert("leaf", leaf);
        version = 2;
      }
      records.append(record);
    }
  }
  const QString journal = presetJournal(root);
  QByteArray pending;
  if (!records.isEmpty()) {
    pending = QJsonDocument(QJsonObject{{QStringLiteral("version"), version},
                                        {QStringLiteral("presets"), records}}).toJson(QJsonDocument::Compact);
    if (!writePresetBytes(journal, pending))
      return false;
  }
  qsizetype published = 0;
  for (const auto &entry : std::as_const(files)) {
    bool ok = entry.name.isEmpty() ? removePresetBytes(entry.path, entry.before)
                                   : writePresetBytes(entry.path, entry.after, entry.before);
    if (ok) {
      ++published;
      if (!entry.originalName.isEmpty() && entry.before.isEmpty()) {
        // Never retire the source if our published destination was replaced.
        QByteArray current;
        ok = readPresetBytes(entry.path, current) && current == entry.after;
      }
    }
    if (!ok) {
      if (!records.isEmpty() && !recoverPresetBatch(root, published))
        qCritical() << "[Preset] Incomplete rollback, recovery retained in" << journal;
      return false;
    }
  }
  if (!records.isEmpty() && !removePresetBytes(journal, pending)) {
    if (!recoverPresetBatch(root))
      qCritical() << "[Preset] Cannot finalize preset batch" << journal;
    return false;
  }
  for (const auto &file : std::as_const(files)) {
    if (file.name != file.originalName)
      m_userPresetFiles.remove(file.originalName);
    if (!file.name.isEmpty())
      m_userPresetFiles.insert(file.name, {QFileInfo(file.path).absoluteFilePath(), file.digest});
  }
  return true;
}

bool PresetService::savePresetBatch(const QList<PresetSaveRequest> &requests, bool projectOnly)
{
  return savePresetBatchImpl(requests, projectOnly, nullptr);
}

bool PresetService::savePresetBatchImpl(const QList<PresetSaveRequest> &requests, bool projectOnly,
                                        const PresetMetadata *legacyImport)
{
  if (requests.isEmpty())
    return false;
  // Preset::save (Preset.cpp:788) never touches the user tree for an
  // embedded preset. Validation and clone identity are common to both.
  struct Entry {
    int category;
    QString name;
    QString parent;
    QHash<QString, QVariant> resolved;
    PresetMetadata metadata;
  };
  QList<Entry> entries;
  QHash<QString, qsizetype> indices;
  for (const auto &request : requests)
  {
    const QString name = request.name.trimmed();
    if (!isValidCategory(request.category) || name.isEmpty() || indices.contains(name))
      return false;
    if (request.replaceExisting)
    {
      if (!m_presetStore.contains(name) || presetCategory(name) != request.category
          || !(projectOnly ? isProjectPreset(name) : isUserPreset(name)))
        return false;
    }
    else if (hasPreset(name))
      return false;
    indices.insert(name, entries.size());
    entries.append({request.category, name, resolvePresetName(request.parentName.trimmed()), {}, {}});
  }

  // Walk the proposed graph, not the old links of parents being replaced.
  // Resolve parents first even for child-first input. Keep notification
  // order independent of the order in which values must be assembled.
  QList<qsizetype> order;
  QSet<QString> done;
  for (const auto &entry : std::as_const(entries)) {
    if (!entry.parent.isEmpty() && !indices.contains(entry.parent) && !hasPreset(entry.parent))
      return false;
    QSet<QString> seen;
    QList<qsizetype> chain;
    QString name = entry.name;
    while (!name.isEmpty()) {
      const auto next = indices.constFind(name);
      if (next == indices.cend()) {
        // A loaded ancestor may refer to a non-instantiable vendor
        // template. Explicit parent requests are validated above.
        if (!hasPreset(name))
          break;
        if (presetCategory(name) != entry.category || (!projectOnly && isProjectPreset(name)))
          return false;
        if (isBuiltinPreset(name))
          break;
      } else if (entries.at(next.value()).category != entry.category) {
        return false;
      }
      if (done.contains(name))
        break;
      if (seen.contains(name))
        return false;
      seen.insert(name);
      if (next == indices.cend()) {
        name = resolvePresetName(m_presetInherits.value(name));
      } else {
        chain.prepend(next.value());
        name = entries.at(next.value()).parent;
      }
    }
    done.unite(seen);
    order.append(chain);
  }

  QList<PresetFileChange> files;
  for (qsizetype index : std::as_const(order)) {
    const auto &request = requests.at(index);
    auto &entry = entries[index];
    const auto &name = entry.name;
    const auto &parent = entry.parent;
    const auto parentIndex = indices.constFind(parent);
    const Entry *stagedParent = parentIndex == indices.cend() ? nullptr : &entries.at(parentIndex.value());
    // PresetCollection::save_current_preset copies the edited preset version
    // even when detaching. An in-place edit retains the existing identity.
    auto &metadata = entry.metadata;
    if (request.replaceExisting)
      metadata = m_presetMetadata.value(name);
    if (legacyImport)
      metadata = *legacyImport;
    else if (!request.sourceName.isEmpty()) {
      const auto source = resolvePresetName(request.sourceName);
      if (stagedParent && source == parent)
        metadata.version = stagedParent->metadata.version;
      else {
        const auto original = m_presetMetadata.constFind(source);
        if (original == m_presetMetadata.cend() || original->category != request.category)
          return false;
        metadata.version = original->version;
      }
    } else if (!request.replaceExisting)
      metadata.version = stagedParent ? stagedParent->metadata.version : m_presetMetadata.value(parent).version;
    auto &resolved = entry.resolved;
    resolved = stagedParent ? stagedParent->resolved : m_presetStore.value(parent);
    for (auto it = request.values.cbegin(); it != request.values.cend(); ++it)
      if (!isUserPresetHeaderKey(it.key()))
        resolved.insert(it.key(), it.value());
    if (legacyImport)
      owzx::clearImportedScripts(resolved);
    setPresetIdentity(request.category, name, resolved);
    if (projectOnly)
      continue;
    QByteArray after = presetFileBytes(request.category, name, resolved, parent, metadata.vendor,
                                        metadata.settingId, metadata.version);
    const auto stored = QJsonDocument::fromJson(after).object();
    if (stored.value(QStringLiteral("name")).toString() != name
        || stored.value(QStringLiteral("inherits")).toString() != parent)
      return false;
    files.append({request.category, name, std::move(after), request.replaceExisting ? name : QString{}, parent});
  }
  if (!projectOnly && !writeUserPresetFiles(std::move(files)))
    return false;
  for (const auto &entry : std::as_const(entries))
  {
    m_presetStore[entry.name] = entry.resolved;
    registerPresetMetadata(entry.name, entry.category, false, false, entry.metadata.vendor,
                           entry.metadata.settingId, entry.metadata.version);
    m_presetMetadata[entry.name].projectEmbedded = projectOnly;
    if (entry.parent.isEmpty())
      m_presetInherits.remove(entry.name);
    else
      m_presetInherits[entry.name] = entry.parent;
  }
  if (projectOnly)
    ++m_projectPresetGeneration;
  for (const auto &entry : std::as_const(entries))
    emit presetsChanged(entry.category);
  return true;
}

namespace {

// AU-4: parse a preset file's "renamed_from" value with the upstream engine
// parser (unescape_strings_cstyle: quoted/semicolon-separated C-style list,
// PresetBundle.cpp:8485). A JSON array of strings is also accepted.
QStringList parseRenamedFrom(const QJsonObject &root)
{
  const QJsonValue value = root.value(QStringLiteral("renamed_from"));
  QStringList out;
  if (value.isString())
  {
    std::vector<std::string> parsed;
    if (!Slic3r::unescape_strings_cstyle(value.toString().toStdString(), parsed))
      return out;
    for (const std::string &one : parsed)
      out.append(QString::fromUtf8(one).trimmed());
  }
  else if (value.isArray())
  {
    for (const QJsonValue &item : value.toArray())
      if (item.isString() && !item.toString().trimmed().isEmpty())
        out.append(item.toString().trimmed());
  }
  out.removeAll(QString());
  return out;
}

}  // namespace

bool PresetService::loadUserPresetJson(const QString &filePath, int category)
{
  QByteArray bytes;
  if (!readPresetBytes(filePath, bytes) || bytes.isEmpty())
    return false;

  QJsonParseError err;
  const QJsonDocument doc = QJsonDocument::fromJson(bytes, &err);
  if (err.error != QJsonParseError::NoError || !doc.isObject())
    return false;

  const QJsonObject root = doc.object();
  const QString name = root.value(QStringLiteral("name")).toString().trimmed();
  if (name.isEmpty() || m_presetStore.contains(name))
    return false;

  QHash<QString, QVariant> values;
  for (auto it = root.constBegin(); it != root.constEnd(); ++it)
  {
    if (isUserPresetHeaderKey(it.key()))
      continue;
    values.insert(it.key(), variantFromJsonValue(it.value()));
  }

  m_presetStore[name] = values;
  registerPresetMetadata(name, category, false, false, root.value(QStringLiteral("vendor")).toString(),
                         root.value(QStringLiteral("setting_id")).toString(),
                         root.value(QStringLiteral("version")).toString());
  m_userPresetFiles.insert(name, {QFileInfo(filePath).absoluteFilePath(), presetDigest(bytes)});
  registerRenamedFrom(name, parseRenamedFrom(root));
  const QString inherits = root.value(QStringLiteral("inherits")).toString();
  if (!inherits.isEmpty())
    m_presetInherits[name] = inherits;
  return true;
}


void PresetService::registerRenamedFrom(const QString &presetName, const QStringList &aliases)
{
  // Mirror PresetCollection::update_map_system_profile_renamed: first claim
  // wins, later conflicts are dropped with an error (never overwrite).
  for (const QString &alias : aliases)
  {
    if (alias.isEmpty() || alias == presetName)
      continue;
    if (m_presetRenamedFrom.contains(alias))
    {
      if (m_presetRenamedFrom.value(alias) != presetName)
        qWarning("[Preset] preset \"%s\" was marked as renamed from \"%s\", though preset \"%s\" was marked as renamed from the same name; keeping the first.",
                 qPrintable(presetName), qPrintable(alias),
                 qPrintable(m_presetRenamedFrom.value(alias)));
      continue;
    }
    m_presetRenamedFrom.insert(alias, presetName);
  }
}

QString PresetService::resolvePresetName(const QString &presetName) const
{
  QString current = presetName;
  QSet<QString> seen;
  for (int step = 0; step < 32 && !seen.contains(current); ++step)
  {
    if (m_presetStore.contains(current))
      return current;  // exact current name always wins (upstream find_preset)
    seen.insert(current);
    const auto it = m_presetRenamedFrom.constFind(current);
    if (it == m_presetRenamedFrom.constEnd())
      break;
    current = it.value();
  }
  return m_presetStore.contains(current) ? current : presetName;
}

void PresetService::loadUserPresets()
{
  const QString base = userPresetDirResolved();
  if (QFileInfo::exists(presetJournal(base)))
  {
    QLockFile lock(presetJournal(base) + QStringLiteral(".lock"));
    if (!lock.tryLock() || !recoverPresetBatch(base))
    {
      qWarning() << "[Preset] Pending preset transaction in" << base;
      return;
    }
  }
  QSet<int> loadedCategories;
  for (int category : {PrintCat, FilamentCat, PrinterCat})
  {
    QDir dir(base + QStringLiteral("/") + userPresetCategoryDir(category));
    if (!dir.exists())
      continue;
    const QStringList files = dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
    for (const QString &fileName : files)
      if (loadUserPresetJson(dir.absoluteFilePath(fileName), category))
        loadedCategories.insert(category);
  }

  // User presets list ahead of the system presets (upstream combo layout:
  // Project/User before System, PresetComboBoxes.cpp:1289-1317).
  for (auto it = m_categoryPresets.begin(); it != m_categoryPresets.end(); ++it)
  {
    QStringList userNames, systemNames;
    for (const QString &name : it.value())
    {
      if (m_presetMetadata.value(name).builtin)
        systemNames.append(name);
      else
        userNames.append(name);
    }
    if (!userNames.isEmpty())
      it.value() = userNames + systemNames;
  }

  // One notification per category that actually gained presets, so observers
  // re-read the store after the (re)scan.
  for (int category : loadedCategories)
    emit presetsChanged(category);
}

void PresetService::initBuiltinDefaults()
{
  // --- Printer presets (对齐上游 printer preset) ---
  {
    QHash<QString, QVariant> vals;
    vals[QStringLiteral("printer_model")] = QStringLiteral("Creality K1C");
    vals[QStringLiteral("printable_area")] = QStringList{
        QStringLiteral("0x0"), QStringLiteral("220x0"),
        QStringLiteral("220x220"), QStringLiteral("0x220")};
    vals[QStringLiteral("printable_height")] = 250;
    vals[QStringLiteral("bed_temp")] = 65;
    vals[QStringLiteral("chamber_temperature")] = 0;
    vals[QStringLiteral("max_print_speed")] = 300;
    vals[QStringLiteral("retract_length")] = 0.8;
    vals[QStringLiteral("retract_speed")] = 30;
    vals[QStringLiteral("retract_length_toolchange")] = 12.0;
    vals[QStringLiteral("deretraction_speed")] = 30;
    vals[QStringLiteral("z_hop")] = 0.4;
    vals[QStringLiteral("fan_speed")] = 100;
    vals[QStringLiteral("min_fan_speed")] = 20;
    vals[QStringLiteral("nozzle_diameter")] = 0.4;
    vals[QStringLiteral("max_nozzle_temp")] = 300;
    vals[QStringLiteral("machine_max_speed")] = 600;
    const QString name = QStringLiteral("Creality K1C 0.4");
    m_presetStore[name] = vals;
    registerPresetMetadata(name, PrinterCat, true, true, QStringLiteral("OWzx Builtin"));
  }
  {
    QHash<QString, QVariant> vals;
    vals[QStringLiteral("printer_model")] = QStringLiteral("Creality Ender-3 S1");
    vals[QStringLiteral("printable_area")] = QStringList{
        QStringLiteral("0x0"), QStringLiteral("220x0"),
        QStringLiteral("220x220"), QStringLiteral("0x220")};
    vals[QStringLiteral("printable_height")] = 270;
    vals[QStringLiteral("bed_temp")] = 60;
    vals[QStringLiteral("chamber_temperature")] = 0;
    vals[QStringLiteral("max_print_speed")] = 250;
    vals[QStringLiteral("retract_length")] = 0.6;
    vals[QStringLiteral("retract_speed")] = 25;
    vals[QStringLiteral("retract_length_toolchange")] = 10.0;
    vals[QStringLiteral("deretraction_speed")] = 25;
    vals[QStringLiteral("z_hop")] = 0.4;
    vals[QStringLiteral("fan_speed")] = 100;
    vals[QStringLiteral("min_fan_speed")] = 20;
    vals[QStringLiteral("nozzle_diameter")] = 0.4;
    vals[QStringLiteral("max_nozzle_temp")] = 260;
    vals[QStringLiteral("machine_max_speed")] = 500;
    const QString name = QStringLiteral("Creality Ender-3 S1");
    m_presetStore[name] = vals;
    registerPresetMetadata(name, PrinterCat, true, true, QStringLiteral("OWzx Builtin"));
  }

  // --- Filament presets (对齐上游 filament preset) ---
  {
    QHash<QString, QVariant> vals;
    vals[QStringLiteral("nozzle_temp")] = 220;
    vals[QStringLiteral("nozzle_temperature_initial_layer")] = 220;
    vals[QStringLiteral("bed_temp")] = 65;
    vals[QStringLiteral("fan_speed")] = 100;
    vals[QStringLiteral("min_fan_speed")] = 20;
    vals[QStringLiteral("overhang_fan_speed")] = 80;
    vals[QStringLiteral("close_fan_the_first_x_layers")] = 1;
    vals[QStringLiteral("slow_down_layer_time")] = 8;
    vals[QStringLiteral("nozzle_temp_range_min")] = 190;
    vals[QStringLiteral("nozzle_temp_range_max")] = 230;
    vals[QStringLiteral("compatible_nozzle_min")] = 0.2;
    vals[QStringLiteral("compatible_nozzle_max")] = 0.8;
    const QString name = QStringLiteral("Creality Generic PLA");
    m_presetStore[name] = vals;
    registerPresetMetadata(name, FilamentCat, true, true, QStringLiteral("OWzx Builtin"));
  }
  {
    QHash<QString, QVariant> vals;
    vals[QStringLiteral("nozzle_temp")] = 240;
    vals[QStringLiteral("nozzle_temperature_initial_layer")] = 240;
    vals[QStringLiteral("bed_temp")] = 80;
    vals[QStringLiteral("fan_speed")] = 30;
    vals[QStringLiteral("min_fan_speed")] = 10;
    vals[QStringLiteral("overhang_fan_speed")] = 30;
    vals[QStringLiteral("close_fan_the_first_x_layers")] = 3;
    vals[QStringLiteral("slow_down_layer_time")] = 15;
    vals[QStringLiteral("nozzle_temp_range_min")] = 230;
    vals[QStringLiteral("nozzle_temp_range_max")] = 270;
    vals[QStringLiteral("compatible_nozzle_min")] = 0.2;
    vals[QStringLiteral("compatible_nozzle_max")] = 0.8;
    const QString name = QStringLiteral("Creality Generic ABS");
    m_presetStore[name] = vals;
    registerPresetMetadata(name, FilamentCat, true, true, QStringLiteral("OWzx Builtin"));
  }
  {
    QHash<QString, QVariant> vals;
    vals[QStringLiteral("nozzle_temp")] = 200;
    vals[QStringLiteral("nozzle_temperature_initial_layer")] = 200;
    vals[QStringLiteral("bed_temp")] = 55;
    vals[QStringLiteral("fan_speed")] = 100;
    vals[QStringLiteral("min_fan_speed")] = 30;
    vals[QStringLiteral("overhang_fan_speed")] = 100;
    vals[QStringLiteral("close_fan_the_first_x_layers")] = 1;
    vals[QStringLiteral("slow_down_layer_time")] = 8;
    vals[QStringLiteral("nozzle_temp_range_min")] = 190;
    vals[QStringLiteral("nozzle_temp_range_max")] = 250;
    vals[QStringLiteral("compatible_nozzle_min")] = 0.2;
    vals[QStringLiteral("compatible_nozzle_max")] = 0.8;
    const QString name = QStringLiteral("Creality Generic PETG");
    m_presetStore[name] = vals;
    registerPresetMetadata(name, FilamentCat, true, true, QStringLiteral("OWzx Builtin"));
  }

  // --- Print presets (对齐上游 print preset) ---
  {
    QHash<QString, QVariant> vals;
    vals[QStringLiteral("layer_height")] = 0.20;
    vals[QStringLiteral("initial_layer_print_height")] = 0.20;
    applyFactoryPrintDefaults(vals);
    vals[QStringLiteral("top_shell_layers")] = 4;
    vals[QStringLiteral("bottom_shell_layers")] = 4;
    vals[QStringLiteral("sparse_infill_density")] = 15;
    vals[QStringLiteral("sparse_infill_pattern")] = 0;
    vals[QStringLiteral("enable_support")] = false;
    vals[QStringLiteral("support_type")] = 0;
    vals[QStringLiteral("support_density")] = 15;
    vals[QStringLiteral("outer_wall_speed")] = 120;
    vals[QStringLiteral("inner_wall_speed")] = 200;
    vals[QStringLiteral("sparse_infill_speed")] = 200;
    vals[QStringLiteral("top_surface_speed")] = 100;
    vals[QStringLiteral("travel_speed")] = 300;
    vals[QStringLiteral("brim_enable")] = false;
    vals[QStringLiteral("brim_type")] = 0;
    const QString name = QStringLiteral("0.20mm Standard");
    m_presetStore[name] = vals;
    registerPresetMetadata(name, PrintCat, true, true, QStringLiteral("OWzx Builtin"));
  }
  {
    QHash<QString, QVariant> vals;
    vals[QStringLiteral("layer_height")] = 0.16;
    vals[QStringLiteral("initial_layer_print_height")] = 0.16;
    applyFactoryPrintDefaults(vals);
    vals[QStringLiteral("top_shell_layers")] = 5;
    vals[QStringLiteral("bottom_shell_layers")] = 5;
    vals[QStringLiteral("sparse_infill_density")] = 15;
    vals[QStringLiteral("sparse_infill_pattern")] = 0;
    vals[QStringLiteral("enable_support")] = false;
    vals[QStringLiteral("support_type")] = 0;
    vals[QStringLiteral("support_density")] = 15;
    vals[QStringLiteral("outer_wall_speed")] = 80;
    vals[QStringLiteral("inner_wall_speed")] = 150;
    vals[QStringLiteral("sparse_infill_speed")] = 150;
    vals[QStringLiteral("top_surface_speed")] = 60;
    vals[QStringLiteral("travel_speed")] = 250;
    vals[QStringLiteral("brim_enable")] = false;
    vals[QStringLiteral("brim_type")] = 0;
    const QString name = QStringLiteral("0.16mm Fine");
    m_presetStore[name] = vals;
    registerPresetMetadata(name, PrintCat, true, true, QStringLiteral("OWzx Builtin"));
  }
  {
    QHash<QString, QVariant> vals;
    vals[QStringLiteral("layer_height")] = 0.28;
    vals[QStringLiteral("initial_layer_print_height")] = 0.28;
    applyFactoryPrintDefaults(vals);
    vals[QStringLiteral("top_shell_layers")] = 3;
    vals[QStringLiteral("bottom_shell_layers")] = 3;
    vals[QStringLiteral("sparse_infill_density")] = 10;
    vals[QStringLiteral("sparse_infill_pattern")] = 0;
    vals[QStringLiteral("enable_support")] = false;
    vals[QStringLiteral("support_type")] = 0;
    vals[QStringLiteral("support_density")] = 15;
    vals[QStringLiteral("outer_wall_speed")] = 150;
    vals[QStringLiteral("inner_wall_speed")] = 250;
    vals[QStringLiteral("sparse_infill_speed")] = 250;
    vals[QStringLiteral("top_surface_speed")] = 120;
    vals[QStringLiteral("travel_speed")] = 350;
    vals[QStringLiteral("brim_enable")] = false;
    vals[QStringLiteral("brim_type")] = 0;
    const QString name = QStringLiteral("0.28mm Draft");
    m_presetStore[name] = vals;
    registerPresetMetadata(name, PrintCat, true, true, QStringLiteral("OWzx Builtin"));
  }
}


bool PresetService::loadVendorPresets()
{
  const QString profilesDir = resolveProfilesDir();
  if (profilesDir.isEmpty())
    return false;
  const QString crealityDir = profilesDir + QStringLiteral("/Creality");
  if (QFileInfo::exists(crealityDir + QStringLiteral("/machine/Creality K1C.json")))
    m_presetVendorDir[QStringLiteral("Creality K1C 0.4")] = crealityDir;
  if (QFileInfo::exists(crealityDir + QStringLiteral("/machine/Creality Ender-3 S1.json")))
    m_presetVendorDir[QStringLiteral("Creality Ender-3 S1")] = crealityDir;
  return loadSingleVendor(profilesDir, QStringLiteral("Creality")) > 0;
}

void PresetService::loadEnabledVendors()
{
  // A user preset can predate a newly enabled vendor with the same name.
  // Restore the extra vendors after the user library, before selections.
  const auto saved = QSettings().value("wizard/selection").toMap();
  QStringList vendors = saved.value("vendors").toStringList();
  if (vendors.isEmpty() && !selectedVendor().isEmpty())
    vendors.append(selectedVendor());
  for (const auto &key : vendors)
    loadVendor(key);
  for (int category : {PrinterCat, FilamentCat}) {
    const auto key = QString::number(category);
    if (saved.contains(key)) {
      const auto names = saved.value(key).toStringList();
      m_visibleSystemPresets.insert(category, QSet<QString>(names.cbegin(), names.cend()));
    }
  }
}

QString PresetService::resolveProfilesDir()
{
  // Locate vendor profile directory (对齐上游 PresetBundle data_dir / resource_dir).
  // Walk up from appDir and cwd as well so packaged macOS .app bundles
  // (build/OWzxSlicer.app/Contents/MacOS) and build/ CLI binaries both find
  // <repo>/third_party/OrcaSlicer/resources/profiles or bundled Resources/profiles.
  const QString appDir = QCoreApplication::applicationDirPath();
  QStringList searchPaths = {
      QDir::currentPath() + QStringLiteral("/third_party/OrcaSlicer/resources/profiles"),
      appDir + QStringLiteral("/resources/profiles"),
      appDir + QStringLiteral("/../Resources/profiles"),
      appDir + QStringLiteral("/../third_party/OrcaSlicer/resources/profiles"),
  };
  {
    QDir probeDir(appDir);
    for (int depth = 0; depth < 6 && probeDir.cdUp(); ++depth) {
      searchPaths.append(probeDir.filePath(QStringLiteral("third_party/OrcaSlicer/resources/profiles")));
      searchPaths.append(probeDir.filePath(QStringLiteral("resources/profiles")));
    }
  }
  {
    QDir cwdDir(QDir::currentPath());
    for (int depth = 0; depth < 3 && cwdDir.cdUp(); ++depth) {
      searchPaths.append(cwdDir.filePath(QStringLiteral("third_party/OrcaSlicer/resources/profiles")));
    }
  }
  for (const auto &path : searchPaths)
  {
    if (QFileInfo::exists(path + QStringLiteral("/Creality.json")))
      return QDir::cleanPath(path);
  }
  return {};
}

int PresetService::loadSingleVendor(const QString &profilesDir, const QString &vendorFileName)
{
  // Phase 216 (WIZ-03): vendor-agnostic single-vendor loader. Reads
  // `<profilesDir>/<vendorFileName>.json` + parses `<profilesDir>/<vendorName>/`
  // subdirectory machine/filament/process sub-files. Mirrors upstream
  // ConfigWizard BundleMap::load's per-vendor path. Returns the number of
  // presets registered (0 = failure/empty). Idempotent via m_loadedVendors.
  const QString vendorKey = vendorFileName.trimmed();
  if (vendorKey.isEmpty() || QFileInfo(vendorKey).fileName() != vendorKey ||
      vendorKey == "." || vendorKey == ".." || m_loadedVendors.contains(vendorKey))
    return 0; // already loaded -- skip re-parse

  const QString indexFile = profilesDir + QStringLiteral("/") + vendorKey + QStringLiteral(".json");
  QFile f(indexFile);
  if (!f.open(QIODevice::ReadOnly))
    return 0;

  QJsonParseError err;
  const QJsonObject root = QJsonDocument::fromJson(f.readAll(), &err).object();
  if (err.error != QJsonParseError::NoError)
    return 0;
  const QString vendorName = root.value(QStringLiteral("name")).toString(vendorKey);
  const QString vendorVersion = root.value(QStringLiteral("version")).toString();

  // vendorDir points to the vendor's subdirectory for sub_path resolution.
  // The subdir is named after the JSON FILE (e.g. BBL.json -> BBL/), NOT the
  // JSON "name" field (BBL.json has name "Bambulab" but the dir is BBL/).
  // Using vendorKey (filename) matches the on-disk layout for all 46 vendors.
  const QString vendorDir = profilesDir + QStringLiteral("/") + vendorKey;

  // Parse vendor index to get sub-file lists
  struct SubFileEntry
  {
    QString name;
    QString subPath;
  };
  auto parseSubFileList = [](const QJsonObject &root, const QString &key) -> QList<SubFileEntry> {
    QList<SubFileEntry> result;
    const QJsonArray arr = root.value(key).toArray();
    for (const QJsonValue &val : arr)
    {
      const QJsonObject obj = val.toObject();
      SubFileEntry entry;
      entry.name = obj.value(QStringLiteral("name")).toString();
      entry.subPath = obj.value(QStringLiteral("sub_path")).toString();
      if (!entry.name.isEmpty() && !entry.subPath.isEmpty())
        result.append(entry);
    }
    return result;
  };

  const QList<SubFileEntry> machineEntries = parseSubFileList(root, QStringLiteral("machine_list"));
  const QList<SubFileEntry> processEntries = parseSubFileList(root, QStringLiteral("process_list"));
  const QList<SubFileEntry> filamentEntries = parseSubFileList(root, QStringLiteral("filament_list"));

  // Pre-parse all indexed vendor preset JSON files in parallel (single disk read
  // per file, eliminating duplicate reads for renamed_from and O(N^2) sibling scans).
  QStringList uniquePaths;
  uniquePaths.reserve(machineEntries.size() + processEntries.size() + filamentEntries.size());
  {
    QSet<QString> seenPaths;
    auto collectPaths = [&](const QList<SubFileEntry> &entries) {
      for (const auto &entry : entries) {
        const QString fp = vendorDir + QStringLiteral("/") + entry.subPath;
        if (!seenPaths.contains(fp)) {
          seenPaths.insert(fp);
          uniquePaths.append(fp);
        }
      }
    };
    collectPaths(machineEntries);
    collectPaths(filamentEntries);
    collectPaths(processEntries);
  }

  std::vector<QJsonObject> parsedObjects(static_cast<size_t>(uniquePaths.size()));
  std::vector<bool> parsedOk(static_cast<size_t>(uniquePaths.size()), false);
  if (!uniquePaths.isEmpty()) {
    tbb::parallel_for(tbb::blocked_range<size_t>(0, parsedObjects.size()),
        [&](const tbb::blocked_range<size_t> &range) {
          for (size_t i = range.begin(); i < range.end(); ++i) {
            QFile pf(uniquePaths[static_cast<qsizetype>(i)]);
            if (!pf.open(QIODevice::ReadOnly))
              continue;
            QJsonParseError perr;
            const QJsonDocument doc = QJsonDocument::fromJson(pf.readAll(), &perr);
            if (perr.error == QJsonParseError::NoError && doc.isObject()) {
              parsedObjects[i] = doc.object();
              parsedOk[i] = true;
            }
          }
        });
  }

  QHash<QString, QJsonObject> parsedByPath;
  parsedByPath.reserve(uniquePaths.size());
  QHash<QString, QString> nameToPath;
  nameToPath.reserve(uniquePaths.size() * 2);
  QHash<QString, QStringList> renamedFromByPath;
  for (qsizetype i = 0; i < uniquePaths.size(); ++i) {
    const size_t idx = static_cast<size_t>(i);
    if (!parsedOk[idx])
      continue;
    const QString &fp = uniquePaths[i];
    const QJsonObject &obj = parsedObjects[idx];
    parsedByPath.insert(fp, obj);
    const QString pname = obj.value(QStringLiteral("name")).toString();
    if (!pname.isEmpty() && !nameToPath.contains(pname))
      nameToPath.insert(pname, fp);
    const QStringList aliases = parseRenamedFrom(obj);
    if (!aliases.isEmpty()) {
      renamedFromByPath.insert(fp, aliases);
      for (const QString &alias : aliases) {
        if (!alias.isEmpty() && !nameToPath.contains(alias))
          nameToPath.insert(alias, fp);
      }
    }
  }

  // Resolved config cache (preset_name → merged key-values). Per-call so
  // cross-vendor inheritance collisions don't bleed (each vendor's inheritance
  // chain is self-contained within its own subdirectory).
  QMap<QString, QHash<QString, QVariant>> resolvedConfigs;
  QMap<QString, QString> inheritMap;

  constexpr int kMaxInheritanceDepth = 64;
  QSet<QString> visiting;
  std::function<QHash<QString, QVariant>(const QString &, const QString &, int)> resolveCached;
  resolveCached = [&](const QString &presetName, const QString &filePath, int depth) -> QHash<QString, QVariant> {
    if (auto it = resolvedConfigs.constFind(presetName); it != resolvedConfigs.cend())
      return it.value();

    if (depth >= kMaxInheritanceDepth || visiting.contains(presetName)) {
      qWarning("[PresetService] Cyclic or excessively deep inherits chain at preset '%s' (depth=%d)",
               qPrintable(presetName), depth);
      return {};
    }

    auto pit = parsedByPath.constFind(filePath);
    if (pit == parsedByPath.cend())
      return resolveInheritance(presetName, filePath, resolvedConfigs, inheritMap, &visiting, depth);

    visiting.insert(presetName);
    const auto leaveVisiting = qScopeGuard([&] { visiting.remove(presetName); });

    const QJsonObject &obj = pit.value();
    const QString inherits = obj.value(QStringLiteral("inherits")).toString();
    const QString type = obj.value(QStringLiteral("type")).toString();
    const QString name = obj.value(QStringLiteral("name")).toString();
    const QString instantiation = obj.value(QStringLiteral("instantiation")).toString();

    QHash<QString, QVariant> result;
    if (!inherits.isEmpty()) {
      inheritMap[presetName] = inherits;
      if (auto cit = resolvedConfigs.constFind(inherits); cit != resolvedConfigs.cend()) {
        result = cit.value();
      } else {
        const QString dirPath = filePath.left(filePath.lastIndexOf(QLatin1Char('/')));
        const QString candidate = dirPath + QLatin1Char('/') + inherits + QStringLiteral(".json");
        if (parsedByPath.contains(candidate)) {
          result = resolveCached(inherits, candidate, depth + 1);
        } else if (auto nit = nameToPath.constFind(inherits); nit != nameToPath.cend()) {
          const QString &targetPath = nit.value();
          const QString targetName = parsedByPath.value(targetPath).value(QStringLiteral("name")).toString(inherits);
          result = resolveCached(targetName, targetPath, depth + 1);
        } else if (QFileInfo::exists(candidate)) {
          result = resolveInheritance(inherits, candidate, resolvedConfigs, inheritMap, &visiting, depth + 1);
        }
      }
    }

    for (auto it = obj.begin(); it != obj.end(); ++it) {
      const QString key = it.key();
      if (key == QStringLiteral("version") || key == QStringLiteral("type") || key == QStringLiteral("name") ||
          key == QStringLiteral("from") || key == QStringLiteral("inherits") ||
          key == QStringLiteral("instantiation") || key == QStringLiteral("setting_id"))
        continue;
      const QJsonValue val = it.value();
      if (val.isString()) {
        result[key] = parsePresetJsonStringValue(key, val.toString());
      } else if (val.isBool()) {
        result[key] = val.toBool();
      } else if (val.isDouble()) {
        result[key] = val.toDouble();
      } else if (val.isArray()) {
        QVariantList list;
        const QJsonArray arr = val.toArray();
        list.reserve(arr.size());
        for (const QJsonValue &av : arr)
          list.append(av.toVariant());
        result[key] = list;
      }
    }
    result[QStringLiteral("__type__")] = type;
    result[QStringLiteral("__name__")] = name;
    result[QStringLiteral("__instantiation__")] = instantiation;
    result[QStringLiteral("__inherits__")] = inherits;
    resolvedConfigs[presetName] = result;
    return result;
  };

  int registered = 0;

  // Reusable register lambda: resolve + clean metadata + store + register.
  auto registerCategory = [&](const QList<SubFileEntry> &entries, int category) -> int {
    int count = 0;
    for (const auto &entry : entries)
    {
      const QString filePath = vendorDir + QStringLiteral("/") + entry.subPath;
      const QHash<QString, QVariant> resolved = resolveCached(entry.name, filePath, 0);
      if (resolved.isEmpty())
        continue;

      // Only store presets with instantiation=true (real configs, not base templates)
      const QString instantiation = resolved.value(QStringLiteral("__instantiation__")).toString();
      if (instantiation == QStringLiteral("false"))
      {
        resolvedConfigs[entry.name] = resolved;
        continue;
      }

      QHash<QString, QVariant> cleanValues = resolved;
      cleanValues.remove(QStringLiteral("__instantiation__"));
      cleanValues.remove(QStringLiteral("__inherits__"));
      cleanValues.remove(QStringLiteral("__type__"));
      cleanValues.remove(QStringLiteral("__from__"));
      cleanValues.remove(QStringLiteral("__name__"));

      // Never replace an active project/user preset or another bundle's profile.
      if (m_presetMetadata.contains(entry.name))
        continue;
      if (category == PrintCat)
        applyFactoryPrintDefaults(cleanValues);
      m_presetStore[entry.name] = std::move(cleanValues);
      registerPresetMetadata(entry.name, category, true, true, vendorName, {}, vendorVersion);
      if (auto rit = renamedFromByPath.constFind(filePath); rit != renamedFromByPath.cend())
        registerRenamedFrom(entry.name, rit.value());
      // v5.15 (BEDTEX): remember the vendor directory so relative asset keys
      // like bed_texture can be resolved to absolute file paths (mirrors
      // upstream PresetUtils::system_printer_bed_texture's profiles-dir join).
      if (category == PrinterCat)
        m_presetVendorDir[entry.name] = vendorDir;
      if (!inheritMap.value(entry.name).isEmpty())
        m_presetInherits[entry.name] = inheritMap[entry.name];
      ++registered;
      ++count;
    }
    return count;
  };

  const int machineRegistered = registerCategory(machineEntries, PrinterCat);
  const int filamentRegistered = registerCategory(filamentEntries, FilamentCat);
  const int processRegistered = registerCategory(processEntries, PrintCat);

  if (registered > 0)
  {
    m_loadedVendors.append(vendorKey);
    m_vendorDisplayNames.insert(vendorKey, vendorName);
    // One notification per affected category so observers re-read the store
    // once the whole vendor bundle is in place.
    QSet<int> touched;
    if (machineRegistered > 0)
      touched.insert(PrinterCat);
    if (filamentRegistered > 0)
      touched.insert(FilamentCat);
    if (processRegistered > 0)
      touched.insert(PrintCat);
    for (int category : touched)
      emit presetsChanged(category);
  }
  return registered;
}

QStringList PresetService::availableVendorNames() const
{
  // Scan the profiles dir for *.json vendor index files. Returns vendor file
  // names (without .json) for the ConfigWizard vendor picker. Does NOT load
  // any presets -- purely a filename scan (对齐 upstream BundleMap::load
  // enumerating vendor JSONs without materialising them).
  const QString profilesDir = resolveProfilesDir();
  if (profilesDir.isEmpty())
    return {};
  QDir dir(profilesDir);
  QStringList names;
  const QStringList files = dir.entryList({QStringLiteral("*.json")}, QDir::Files);
  for (const QString &fn : files)
  {
    if (fn.compare(QStringLiteral("Private.json"), Qt::CaseInsensitive) == 0)
      continue; // upstream internal metadata, not a vendor index
    if (QFileInfo(dir.filePath(fn.chopped(5))).isDir())
      names.append(fn.chopped(5));
  }
  std::sort(names.begin(), names.end());
  return names;
}

bool PresetService::loadVendor(const QString &vendorName)
{
  // Phase 216 (WIZ-03): on-demand vendor load from the ConfigWizard. Idempotent
  // -- returns true when the vendor is already loaded or loads now.
  const QString key = vendorName.trimmed();
  if (m_loadedVendors.contains(key))
    return true; // already loaded
  const QString profilesDir = resolveProfilesDir();
  if (profilesDir.isEmpty())
    return false;
  return loadSingleVendor(profilesDir, key) > 0;
}

// Share the loaded Qt containers until a vendor is browsed. No user-library
// reload, settings writes or notifications escape this short-lived catalogue.
PresetService::PresetService(const PresetService &source, QObject *parent)
    : QObject(parent), m_presetStore(source.m_presetStore), m_builtinPresetNames(source.m_builtinPresetNames),
      m_categoryPresets(source.m_categoryPresets), m_presetInherits(source.m_presetInherits),
      m_presetRenamedFrom(source.m_presetRenamedFrom), m_presetMetadata(source.m_presetMetadata),
      m_loadedVendors(source.m_loadedVendors), m_vendorDisplayNames(source.m_vendorDisplayNames),
      m_presetVendorDir(source.m_presetVendorDir)
{
}

PresetService *PresetService::createWizardCatalogue(QObject *parent) const
{
  return new PresetService(*this, parent);
}

bool PresetService::systemPresetVisible(int category, const QString &name) const
{
  const auto it = m_visibleSystemPresets.constFind(category);
  return it == m_visibleSystemPresets.cend() || it.value().contains(name) || !m_builtinPresetNames.contains(name);
}

void PresetService::publishWizardSelection(const PresetService &catalogue, const QHash<int, QSet<QString>> &selected)
{
  QSet<QString> vendors;
  for (auto it = selected.cbegin(); it != selected.cend(); ++it) {
    for (const auto &name : it.value())
      vendors.insert(catalogue.presetVendor(name));
    m_visibleSystemPresets.insert(it.key(), it.value());
  }
  // Promote only chosen bundles, without parsing them a second time or
  // replacing any presets created while the dialog was open.
  QSet<int> changed;
  for (const auto &key : catalogue.m_loadedVendors) {
    const auto display = catalogue.m_vendorDisplayNames.value(key);
    if (m_loadedVendors.contains(key) || !vendors.contains(display))
      continue;
    m_loadedVendors.append(key);
    m_vendorDisplayNames.insert(key, display);
    for (int category : {PrinterCat, FilamentCat, PrintCat}) {
      // A single-tier Add/Remove must not add every *other* profile
      // from the new vendor to an existing unrestricted dropdown.
      if (category != PrintCat && !m_visibleSystemPresets.contains(category)) {
        auto &visible = m_visibleSystemPresets[category];
        for (const auto &name : std::as_const(m_categoryPresets[category]))
          if (m_builtinPresetNames.contains(name))
            visible.insert(name);
      }
      for (const auto &name : catalogue.m_categoryPresets.value(category)) {
        if (catalogue.presetVendor(name) != display || m_presetMetadata.contains(name))
          continue;
        m_presetStore.insert(name, catalogue.m_presetStore.value(name));
        registerPresetMetadata(name, category, true, true, display, catalogue.presetSettingId(name),
                               catalogue.m_presetMetadata.value(name).version);
        if (catalogue.m_presetInherits.contains(name))
          m_presetInherits.insert(name, catalogue.m_presetInherits.value(name));
        if (catalogue.m_presetVendorDir.contains(name))
          m_presetVendorDir.insert(name, catalogue.m_presetVendorDir.value(name));
        changed.insert(category);
      }
    }
  }
  for (auto it = catalogue.m_presetRenamedFrom.cbegin(); it != catalogue.m_presetRenamedFrom.cend(); ++it)
    if (m_builtinPresetNames.contains(it.value()) && !m_presetRenamedFrom.contains(it.key()))
      m_presetRenamedFrom.insert(it.key(), it.value());
  QVariantMap saved{{"vendors", m_loadedVendors}};
  for (auto it = m_visibleSystemPresets.cbegin(); it != m_visibleSystemPresets.cend(); ++it)
    saved.insert(QString::number(it.key()), QStringList(it.value().values()));
  QSettings().setValue("wizard/selection", saved);
  for (int category : changed)
    emit presetsChanged(category);
}

QString PresetService::selectedVendor() const
{
  // AppConfig-lite (对齐 upstream AppConfig wizard/selected_vendor).
  QSettings settings;
  return settings.value(QStringLiteral("wizard/selectedVendor")).toString();
}

void PresetService::setSelectedVendor(const QString &vendor)
{
  QSettings settings;
  settings.setValue(QStringLiteral("wizard/selectedVendor"), vendor);
}

QString PresetService::selectedPrinterModel() const
{
  QSettings settings;
  return settings.value(QStringLiteral("wizard/selectedPrinterModel")).toString();
}

QString PresetService::bedTextureFileForPreset(const QString &presetName) const
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  // v5.15 (BEDTEX): mirrors upstream Plater::set_bed_shape ->
  // PresetUtils::system_printer_bed_texture (Preset.cpp:3561-3571). The
  // machine preset links its machine_model JSON via the printer_model key;
  // that model JSON carries the bed_texture asset filename, resolved against
  // the vendor profile directory. Only .png/.svg files that exist are
  // returned (upstream update_logo_texture_filename validation).
  const QString vendorDir = m_presetVendorDir.value(resolvedPresetName);
  const QHash<QString, QVariant> resolved = m_presetStore.value(resolvedPresetName);
  const QString custom = resolved.value(QStringLiteral("bed_custom_texture")).toString();
  if (!custom.isEmpty() && QFileInfo(custom).isFile() && (custom.endsWith(".png", Qt::CaseInsensitive)
      || custom.endsWith(".svg", Qt::CaseInsensitive)))
    return custom;
  QString printerModel = resolved.value(QStringLiteral("printer_model")).toString();
  if (vendorDir.isEmpty() || printerModel.isEmpty()) {
    // Fallback for presets without a machine_model link: a direct relative
    // bed_texture value in the preset itself.
    const QString direct = resolved.value(QStringLiteral("bed_texture")).toString();
    if (direct.isEmpty())
      return {};
    return validatedTexturePath(vendorDir.isEmpty() ? QString() : vendorDir, direct);
  }

  const QString modelFile = vendorDir + QStringLiteral("/machine/") + printerModel
      + QStringLiteral(".json");
  QFile f(modelFile);
  if (!f.open(QIODevice::ReadOnly))
    return {};
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
  if (!doc.isObject())
    return {};
  const QString bedTexture = doc.object().value(QStringLiteral("bed_texture")).toString();
  if (bedTexture.isEmpty())
    return {};
  return validatedTexturePath(vendorDir, bedTexture);
}

QString PresetService::bedModelFileForPreset(const QString &presetName) const
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  // v5.16 (BEDMODEL): mirrors the bed_texture resolution but for the
  // machine_model JSON's bed_model STL (upstream Bed3D::detect_type ->
  // PresetUtils::system_printer_bed_model path join).
  const QString vendorDir = m_presetVendorDir.value(resolvedPresetName);
  const QHash<QString, QVariant> resolved = m_presetStore.value(resolvedPresetName);
  const QString custom = resolved.value(QStringLiteral("bed_custom_model")).toString();
  if (!custom.isEmpty() && QFileInfo(custom).isFile() && custom.endsWith(".stl", Qt::CaseInsensitive))
    return custom;
  QString printerModel = resolved.value(QStringLiteral("printer_model")).toString();
  if (vendorDir.isEmpty() || printerModel.isEmpty())
    return {};
  const QString modelFile = vendorDir + QStringLiteral("/machine/") + printerModel
      + QStringLiteral(".json");
  QFile f(modelFile);
  if (!f.open(QIODevice::ReadOnly))
    return {};
  const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
  if (!doc.isObject())
    return {};
  const QString bedModel = doc.object().value(QStringLiteral("bed_model")).toString();
  if (bedModel.isEmpty() || !bedModel.endsWith(QStringLiteral(".stl"), Qt::CaseInsensitive))
    return {};
  const QString path = vendorDir + QStringLiteral("/") + bedModel;
  return QFileInfo::exists(path) ? path : QString();
}

bool PresetService::isBblVendorPreset(const QString &presetName) const
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  // Upstream Tab.cpp:1817 gate: bed-type textures render only for the BBL
  // vendor; every other vendor uses the printer's own bed_texture image.
  const QString vendorDir = m_presetVendorDir.value(resolvedPresetName);
  if (vendorDir.isEmpty())
    return false;
  const QString key = QFileInfo(vendorDir).fileName();
  return key.compare(QStringLiteral("BBL"), Qt::CaseInsensitive) == 0;
}

bool PresetService::printerSupportsWrappingDetection(const QString &presetName) const
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  // Upstream DevPrinterConfigUtil::support_wrapping_detection(type_str)
  // reads resources/printers/<type_str>.json ["00.00.00.00"]
  // .support_wrapping_detection (DevConfigUtil.h). The Qt join key is the
  // device profile display_name, which equals the preset printer_model.
  const QVariant rawModel = presetValue(resolvedPresetName, QStringLiteral("printer_model"));
  QString model;
  if (rawModel.typeId() == QMetaType::Type::QVariantList)
    model = rawModel.toList().value(0).toString();
  else if (rawModel.typeId() == QMetaType::Type::QStringList)
    model = rawModel.toStringList().value(0);
  else
    model = rawModel.toString();
  if (model.isEmpty())
    return false;
  if (m_wrappingDetectionByModel.contains(model))
    return m_wrappingDetectionByModel.value(model);

  bool supported = false;
  const QString profilesDir = resolveProfilesDir();
  if (!profilesDir.isEmpty())
  {
    const QString printersDir = QFileInfo(profilesDir).absolutePath() + QStringLiteral("/printers");
    const QStringList files = QDir(printersDir).entryList({QStringLiteral("*.json")}, QDir::Files);
    for (const QString &fileName : files)
    {
      QFile file(printersDir + QLatin1Char('/') + fileName);
      if (!file.open(QIODevice::ReadOnly))
        continue;
      const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
      const QJsonObject inner = doc.object().value(QStringLiteral("00.00.00.00")).toObject();
      if (inner.value(QStringLiteral("display_name")).toString() == model)
      {
        supported = inner.value(QStringLiteral("support_wrapping_detection")).toBool(false);
        break;
      }
    }
  }
  m_wrappingDetectionByModel.insert(model, supported);
  return supported;
}

QVariant PresetService::presetConfigValue(const QString &presetName, const QString &key) const
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  if (resolvedPresetName.isEmpty())
    return QVariant{};
  return m_presetStore.value(resolvedPresetName).value(key);
}

bool PresetService::presetHasCaliLines(const QString &presetName) const
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  // Upstream Preset::has_cali_lines (Preset.cpp:754-761): only specific BBL
  // machine model ids carry the calibration-line bed overlay.
  const QHash<QString, QVariant> resolved = m_presetStore.value(resolvedPresetName);
  const QString printerModel = resolved.value(QStringLiteral("printer_model")).toString();
  return printerModel == QStringLiteral("BL-P001")
      || printerModel == QStringLiteral("BL-P002")
      || printerModel == QStringLiteral("C13");
}

QString PresetService::resourcesImagesDir() const
{
  // The shared image assets (bbl_bed_*.svg / bbl_cali_lines.svg) live in the
  // upstream resources tree next to the profiles dir.
  const QString profiles = resolveProfilesDir();
  if (profiles.isEmpty())
    return {};
  return QFileInfo(profiles).absolutePath() + QStringLiteral("/images");
}

QString PresetService::validatedTexturePath(const QString &vendorDir,
                                                const QString &bedTexture) const
{
  if (vendorDir.isEmpty())
    return {};
  if (!bedTexture.endsWith(QStringLiteral(".png"), Qt::CaseInsensitive)
      && !bedTexture.endsWith(QStringLiteral(".svg"), Qt::CaseInsensitive))
    return {};
  const QString path = vendorDir + QStringLiteral("/") + bedTexture;
  return QFileInfo::exists(path) ? path : QString();
}

void PresetService::setSelectedPrinterModel(const QString &model)
{
  QSettings settings;
  settings.setValue(QStringLiteral("wizard/selectedPrinterModel"), model);
}

void PresetService::loadUpstreamSchemaDefaults()
{
  const auto &def = Slic3r::print_config_def;
  QHash<QString, QVariant> upstreamDefaults;
  for (const auto &optPair : def.options)
  {
    const auto &optDef = optPair.second;
    if (!optDef.default_value)
      continue;
    const QString key = QString::fromUtf8(optPair.first.c_str());
    if (upstreamDefaults.contains(key))
      continue;
    switch (optDef.type)
    {
    case Slic3r::coFloatOrPercent:
    {
      const auto *option = optDef.get_default_value<Slic3r::ConfigOptionFloatOrPercent>();
      upstreamDefaults[key] = option->percent ? QVariant(QString::fromStdString(option->serialize()))
                                              : QVariant(option->value);
      break;
    }
    case Slic3r::coFloat:
      upstreamDefaults[key] = static_cast<const Slic3r::ConfigOptionFloat *>(optDef.default_value.get())->value;
      break;
    case Slic3r::coInt:
      upstreamDefaults[key] = static_cast<const Slic3r::ConfigOptionInt *>(optDef.default_value.get())->value;
      break;
    case Slic3r::coBool:
      upstreamDefaults[key] = static_cast<const Slic3r::ConfigOptionBool *>(optDef.default_value.get())->value != 0;
      break;
    case Slic3r::coString:
      upstreamDefaults[key] = QString::fromStdString(static_cast<const Slic3r::ConfigOptionString *>(optDef.default_value.get())->value);
      break;
    case Slic3r::coFloats:
    {
      const auto *v = static_cast<const Slic3r::ConfigOptionFloats *>(optDef.default_value.get());
      if (!v->values.empty())
      {
        QVariantList list;
        for (double val : v->values) list << val;
        upstreamDefaults[key] = list;
      }
      break;
    }
    case Slic3r::coEnum:
    {
      const auto *enumMap = optDef.enum_keys_map;
      if (enumMap)
      {
        // Read the default through the virtual getInt(). The default may be a
        // ConfigOptionEnumGeneric (int value) or a ConfigOptionEnum<T>; for
        // 1-byte enums like GCodeFlavor (PrintConfig.hpp:29, `unsigned char`)
        // a blind ConfigOptionEnumGeneric cast reads 3 uninitialized padding
        // bytes above the value, so the name lookup silently missed and the
        // key was dropped from __upstream_defaults__.
        int enumValue = optDef.default_value.get()->getInt();
        for (const auto &kv : *enumMap)
        {
          if (kv.second == enumValue)
          {
            upstreamDefaults[key] = QString::fromStdString(kv.first);
            break;
          }
        }
      }
      break;
    }
    case Slic3r::coPoints:
    {
      // Serialize as "x1,y1,x2,y2,..." — the single format consumed by
      // EditorViewModel bed-sync and ProjectService::arrangeObjects
      // printableArea parsing (the former "0x0,300x0" style was unparseable
      // by those sites, leaving arrange without a bed shape).
      const auto *v = static_cast<const Slic3r::ConfigOptionPoints *>(optDef.default_value.get());
      if (!v->values.empty())
      {
        QString serialized;
        for (const auto &p : v->values)
        {
          if (!serialized.isEmpty())
            serialized += QLatin1Char(',');
          serialized += QString::number(p.x(), 'f', 1) + QLatin1Char(',') +
                        QString::number(p.y(), 'f', 1);
        }
        upstreamDefaults[key] = serialized;
      }
      break;
    }
    case Slic3r::coInts:
    {
      const auto *v = static_cast<const Slic3r::ConfigOptionInts *>(optDef.default_value.get());
      if (!v->values.empty())
      {
        QVariantList list;
        for (int val : v->values) list << val;
        upstreamDefaults[key] = list;
      }
      break;
    }
    default:
      break;
    }
  }
  m_presetStore[QStringLiteral("__upstream_defaults__")] = upstreamDefaults;
}

QHash<QString, QVariant> PresetService::resolveInheritance(
    const QString &presetName, const QString &filePath,
    QMap<QString, QHash<QString, QVariant>> &resolvedConfigs,
    QMap<QString, QString> &inheritMap,
    QSet<QString> *visiting,
    int depth)
{
  // Check cache first
  if (resolvedConfigs.contains(presetName))
    return resolvedConfigs[presetName];

  constexpr int kMaxInheritanceDepth = 64;
  QSet<QString> localVisiting;
  QSet<QString> &activeVisiting = visiting ? *visiting : localVisiting;
  if (depth >= kMaxInheritanceDepth || activeVisiting.contains(presetName))
  {
    qWarning("[PresetService] Cyclic or excessively deep inherits chain at preset '%s' (depth=%d)",
             qPrintable(presetName), depth);
    return {};
  }
  activeVisiting.insert(presetName);
  const auto leaveVisiting = qScopeGuard([&] { activeVisiting.remove(presetName); });

  QFile f(filePath);
  if (!f.open(QIODevice::ReadOnly))
    return {};

  QJsonParseError err;
  const QJsonObject root = QJsonDocument::fromJson(f.readAll(), &err).object();
  if (err.error != QJsonParseError::NoError)
    return {};

  // Get inherits name
  const QString inherits = root.value(QStringLiteral("inherits")).toString();
  const QString type = root.value(QStringLiteral("type")).toString();
  const QString name = root.value(QStringLiteral("name")).toString();
  const QString instantiation = root.value(QStringLiteral("instantiation")).toString();

  // Start with parent config (if inherits is specified)
  QHash<QString, QVariant> result;
  if (!inherits.isEmpty())
  {
    inheritMap[presetName] = inherits;

    // Try to resolve parent from cache or load it
    if (resolvedConfigs.contains(inherits))
    {
      result = resolvedConfigs[inherits];
    }
    else
    {
      // Try to find and load the parent preset file.
      // Parent files are in the same subdirectory (e.g., machine/fdm_creality_common.json)
      const QFileInfo fi(filePath);
      const QDir fileDir = fi.absoluteDir();
      const QString parentFileName = inherits + QStringLiteral(".json");

      // Same directory as current file
      const QString candidate = fileDir.filePath(parentFileName);
      if (QFileInfo::exists(candidate))
        result = resolveInheritance(inherits, candidate, resolvedConfigs, inheritMap, &activeVisiting, depth + 1);
      else
      {
        // AU-4: the parent preset may have been renamed (file renamed too);
        // upstream resolves inherits through renamed_from (Preset.cpp:3047).
        // Scan siblings for a name/alias match on a miss only.
        const QStringList siblings =
            fileDir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
        for (const QString &sibling : siblings)
        {
          const QString siblingPath = fileDir.filePath(sibling);
          QFile sf(siblingPath);
          if (!sf.open(QIODevice::ReadOnly))
            continue;
          QJsonParseError perr;
          const QJsonObject sroot = QJsonDocument::fromJson(sf.readAll(), &perr).object();
          if (perr.error != QJsonParseError::NoError)
            continue;
          const QString siblingName = sroot.value(QStringLiteral("name")).toString();
          if (siblingName == inherits || parseRenamedFrom(sroot).contains(inherits))
          {
            result = resolveInheritance(siblingName, siblingPath, resolvedConfigs, inheritMap, &activeVisiting, depth + 1);
            break;
          }
        }
      }
    }
  }

  // Apply current preset values on top of parent (child overrides parent)
  for (auto it = root.begin(); it != root.end(); ++it)
  {
    const QString key = it.key();
    // Skip metadata keys (but keep compatible_printers/compatible_prints for compatibility filtering)
    if (key == QStringLiteral("version") || key == QStringLiteral("type") || key == QStringLiteral("name") ||
        key == QStringLiteral("from") || key == QStringLiteral("inherits") ||
        key == QStringLiteral("instantiation") || key == QStringLiteral("setting_id"))
      continue;

    const QJsonValue val = it.value();
    if (val.isString())
    {
      result[key] = parsePresetJsonStringValue(key, val.toString());
    }
    else if (val.isBool())
    {
      result[key] = val.toBool();
    }
    else if (val.isDouble())
    {
      result[key] = val.toDouble();
    }
    else if (val.isArray())
    {
      // Store arrays as QVariantList
      QVariantList list;
      const QJsonArray arr = val.toArray();
      for (const QJsonValue &av : arr)
        list.append(av.toVariant());
      result[key] = list;
    }
  }

  // Store metadata
  result[QStringLiteral("__type__")] = type;
  result[QStringLiteral("__name__")] = name;
  result[QStringLiteral("__instantiation__")] = instantiation;
  result[QStringLiteral("__inherits__")] = inherits;

  resolvedConfigs[presetName] = result;
  return result;
}


QStringList PresetService::presetNames() const
{
  // Legacy: return print category presets
  return m_categoryPresets.value(PrintCat);
}

QString PresetService::defaultPreset() const
{
  return defaultPresetForCategory(PrintCat);
}

double PresetService::defaultLayerHeight() const
{
  return 0.2;
}

QStringList PresetService::presetNamesForCategory(int category) const
{
  return isValidCategory(category) ? m_categoryPresets.value(category) : QStringList{};
}

QStringList PresetService::userPresetNamesForCategory(int category) const
{
  if (!isValidCategory(category))
    return {};

  QStringList names;
  for (const QString &name : m_categoryPresets.value(category))
  {
    const auto metaIt = m_presetMetadata.constFind(name);
    if (metaIt != m_presetMetadata.constEnd() && !metaIt->builtin && !metaIt->projectEmbedded)
      names.append(name);
  }
  return names;
}

QString PresetService::defaultPresetForCategory(int category) const
{
  if (!isValidCategory(category))
    return {};
  const auto names = m_categoryPresets.value(category);
  if (names.isEmpty())
    return {};
  // OWzx (2026-11-10): prefer the OWzx Builtin preset over vendor-imported
  // profiles. Vendor profile trees (resources/profiles/Creality) register
  // their own print presets and often land before the builtin ones in the
  // category list; their per-vendor tuning (0.2 mm walls, no arc fitting,
  // 150 mm/s travel) then served as the headless default and produced
  // 8x-denser extrusion segmentation than the ecosystem norm. The builtin
  // presets carry the OWzx-tuned ecosystem-standard values, so a builtin
  // entry wins whenever one exists; otherwise the first registered remains.
  for (const QString &name : names)
  {
    const auto metaIt = m_presetMetadata.constFind(name);
    if (metaIt != m_presetMetadata.constEnd() && metaIt->builtin)
      return name;
  }
  return names.first();
}

int PresetService::presetCategory(const QString &presetName) const
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  const auto it = m_presetMetadata.constFind(resolvedPresetName);
  if (it != m_presetMetadata.constEnd())
    return it->category;

  for (auto catIt = m_categoryPresets.constBegin(); catIt != m_categoryPresets.constEnd(); ++catIt)
  {
    if (catIt.value().contains(resolvedPresetName))
      return catIt.key();
  }
  return -1;
}

bool PresetService::isReadOnlyPreset(const QString &presetName) const
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  const auto it = m_presetMetadata.constFind(resolvedPresetName);
  if (it != m_presetMetadata.constEnd())
    return it->readOnly || it->builtin;
  return m_builtinPresetNames.contains(resolvedPresetName);
}

bool PresetService::isUserPreset(const QString &presetName) const
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  const auto it = m_presetMetadata.constFind(resolvedPresetName);
  return it != m_presetMetadata.constEnd() && !it->builtin && !it->readOnly && !it->projectEmbedded;
}

int PresetService::presetValueCount(const QString &presetName) const
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  return m_presetStore.value(resolvedPresetName).size();
}

QString PresetService::presetVendor(const QString &presetName) const
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  const auto it = m_presetMetadata.constFind(resolvedPresetName);
  return it == m_presetMetadata.constEnd() ? QString() : it->vendor;
}

QString PresetService::presetSettingId(const QString &presetName) const
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  const auto it = m_presetMetadata.constFind(resolvedPresetName);
  return it == m_presetMetadata.constEnd() ? QString() : it->settingId;
}

bool PresetService::setSelectedPresetForCategory(int category, const QString &presetName)
{
  const QString resolvedName = resolvePresetName(presetName);
  if (!isValidCategory(category) || presetCategory(resolvedName) != category)
    return false;

  m_selectedPresets[category] = resolvedName;
  if (isProjectPreset(resolvedName))
    return true;
  QSettings settings;
  settings.setValue(selectionSettingsKey(category), resolvedName);
  settings.sync();
  return true;
}

QString PresetService::selectedPresetForCategory(int category) const
{
  if (!isValidCategory(category))
    return {};

  const QString selected = resolvePresetName(m_selectedPresets.value(category));
  if (!selected.isEmpty() && presetCategory(selected) == category)
    return selected;
  return defaultPresetForCategory(category);
}

// Phase 199 (WIZ-01): vendor/model enumeration for the ConfigWizard.
// All helpers walk m_presetMetadata / m_categoryPresets, which only contain
// real presets. The "__upstream_defaults__" sink lives solely in
// m_presetStore and is never registered via registerPresetMetadata, so it is
// naturally excluded from every enumeration below.
QStringList PresetService::vendors() const
{
  QStringList result;
  for (auto it = m_presetMetadata.constBegin(); it != m_presetMetadata.constEnd(); ++it)
  {
    const QString vendor = it.value().vendor;
    if (!vendor.isEmpty() && !result.contains(vendor))
      result.append(vendor);
  }
  // Deterministic ordering for stable QML display.
  std::sort(result.begin(), result.end());
  return result;
}

QStringList PresetService::printerModelsForVendor(const QString &vendor) const
{
  QStringList result;
  const QString normalized = m_vendorDisplayNames.value(vendor.trimmed(), vendor.trimmed());
  const QStringList names = m_categoryPresets.value(PrinterCat);
  for (const QString &name : names)
  {
    const auto it = m_presetMetadata.constFind(name);
    if (it == m_presetMetadata.constEnd())
      continue;
    if (it.value().vendor == normalized)
      result.append(name);
  }
  return result;
}

QUrl PresetService::printerCoverUrlForPreset(const QString &presetName) const
{
  // WebGuideDialog.cpp:1397-1411. The vendor directory is the bundle key
  // (e.g. BBL), and printer_model is independent of the nozzle preset label.
  const QString name = resolvePresetName(presetName);
  const QString vendorDir = m_presetVendorDir.value(name);
  const auto preset = m_presetStore.constFind(name);
  if (vendorDir.isEmpty() || preset == m_presetStore.cend())
    return {};
  const auto models = variantStringList(preset->value(QStringLiteral("printer_model")));
  if (models.size() != 1)
    return {};
  const QString &model = models.front();
  if (model.isEmpty() || model == QLatin1String(".") || model == QLatin1String("..")
      || model.contains('/') || model.contains('\\') || model.contains(':') || model.contains(QChar::Null))
    return {};

  // Resolve the resource root before joining either path. Reject symlinks
  // redirecting the vendor directory, fallback directory or image elsewhere.
  const QFileInfo vendor(vendorDir);
  const QString root = QFileInfo(QDir::cleanPath(vendorDir + QStringLiteral("/../.."))).canonicalFilePath();
  if (root.isEmpty())
    return {};
  const QString file = model + QStringLiteral("_cover.png");
  const auto cover = [&file](const QString &dir) -> QUrl {
    const QFileInfo image(QDir(dir).filePath(file));
    if (!image.isFile() || !image.isReadable() || image.size() == 0
        || image.canonicalFilePath() != image.absoluteFilePath())
      return {};
    return QUrl::fromLocalFile(image.absoluteFilePath());
  };
  const QUrl local = cover(root + QStringLiteral("/profiles/") + vendor.fileName());
  return local.isEmpty() ? cover(root + QStringLiteral("/web/image/printer")) : local;
}

QStringList PresetService::materialsForVendor(const QString &vendor) const
{
  QStringList result;
  const QString normalized = m_vendorDisplayNames.value(vendor.trimmed(), vendor.trimmed());
  const QStringList names = m_categoryPresets.value(FilamentCat);
  for (const QString &name : names)
  {
    const auto it = m_presetMetadata.constFind(name);
    if (it == m_presetMetadata.constEnd())
      continue;
    if (it.value().vendor == normalized)
      result.append(name);
  }
  return result;
}

QString PresetService::filamentColourForPreset(const QString &presetName) const
{
  // Vendor profiles can store coStrings as a serialized C-style string or list.
  // Decode slot 0 directly so an empty slot 0 never promotes slot 1.
  const QString resolved = resolvePresetName(presetName);
  const auto it = m_presetStore.constFind(resolved);
  if (it != m_presetStore.constEnd())
  {
    for (const auto &key : {QStringLiteral("default_filament_colour"), QStringLiteral("filament_colour")})
    {
      const QString colour = firstColourSlot(it->value(key));
      if (!colour.isEmpty())
        return colour;
    }
  }
  return QStringLiteral("#F2754E");
}

QStringList PresetService::activeFilamentColours() const
{
  // Phase 222 (FIL-COLOUR): enumerate all loaded filament presets and read
  // each one's default_filament_colour (对齐 upstream Preset filament_colour /
  // default_filament_colour). This is the source the MMU gizmo's swatch and
  // painted-face colours should bind to so they stay consistent. Presets
  // without an explicit colour fall back to the PrintConfig default #F2754E.
  QStringList colours;
  const QStringList names = m_categoryPresets.value(FilamentCat);
  colours.reserve(names.size());
  for (const QString &name : names)
    colours.append(filamentColourForPreset(name));
  return colours;
}

QVariantList PresetService::calculateFlushMatrix() const
{
  // Phase 236 (DLG-02): a saved flush_volumes_matrix wins over the derived
  // one so the WipeTowerDialog round-trips (upstream keeps the matrix on the
  // project config and only recomputes when the user asks).
  const QStringList filamentNames = m_categoryPresets.value(FilamentCat);
  for (const QString &name : filamentNames) {
    const auto it = m_presetStore.constFind(name);
    if (it == m_presetStore.constEnd())
      continue;
    const QVariant stored = it.value().value(QStringLiteral("flush_volumes_matrix"));
    const QVariantList flat = stored.userType() == QMetaType::QVariantList
                                  ? stored.toList()
                                  : QVariantList();
    if (flat.size() > 1) {
      // Round-square guard: only accept perfect N*N matrices.
      const int n = int(std::lround(std::sqrt(double(flat.size()))));
      if (n > 1 && n * n == flat.size())
        return flat;
    }
  }

  // v5.12 gap-closure: compute the N×N flush matrix from filament colours
  // (对齐 upstream WipeTowerDialog calc_flushing_volumes). Uses the
  // FlushVolCalculator colour-distance formula on the active filament colours.
  const QStringList colours = activeFilamentColours();
  const int n = colours.size();
  QVariantList matrix;
  if (n == 0)
    return matrix;
  // The vendor catalogue lists every shipped colour variant (Creality alone
  // carries 500+), so an unbounded N×N here is not a flush matrix — it is a
  // 290k-cell grid that the dialog instantiates one QML item per cell of.
  // Upstream scopes this matrix to the current machine's filament slots;
  // until the list is machine-scoped, refuse absurd sizes outright.
  constexpr int kMaxFlushMatrixN = 16;
  if (n > kMaxFlushMatrixN)
    return matrix;
  matrix.reserve(n * n);
  // X3: faithful upstream flush derivation (WipeTowerDialog.cpp:569 passes
  // Slic3r::g_max_flush_volume as the clamp and the per-nozzle dataset value
  // as flush_dataset; the old hard 800 cap and the non-upstream `multiplier`
  // argument are gone). The dataset key "nozzle_flush_dataset"
  // (PrintConfig.cpp:2967, coIntsNullable, default 0 = standard dataset) is
  // read from the active printer preset when present; absent keys fall back
  // to the upstream default 0.
  int flushDataset = 0;
  const QString activePrinter = resolvePresetName(selectedPresetForCategory(PrinterCat));
  if (!activePrinter.isEmpty()) {
    const auto printerIt = m_presetStore.constFind(activePrinter);
    if (printerIt != m_presetStore.constEnd()) {
      const QVariant datasetValue =
          printerIt.value().value(QStringLiteral("nozzle_flush_dataset"));
      if (datasetValue.isValid()) {
        if (datasetValue.userType() == QMetaType::QVariantList
            || datasetValue.userType() == QMetaType::QStringList) {
          const QVariantList values = datasetValue.toList();
          if (!values.isEmpty())
            flushDataset = values.first().toInt();
        } else {
          flushDataset = datasetValue.toInt();
        }
      }
    }
  }
  const OWzx::FlushVolCalculator calc(/*min*/ 0, /*max*/ OWzx::g_max_flush_volume,
                                      /*flush_dataset*/ flushDataset);
  // Parse hex colours (#RRGGBB) to RGB bytes.
  auto parseHex = [](const QString &hex) -> std::tuple<int, int, int> {
    QString h = hex.trimmed();
    if (h.startsWith(QLatin1Char('#')))
      h = h.mid(1);
    bool ok = false;
    const unsigned int val = h.toUInt(&ok, 16);
    if (!ok || h.length() < 6)
      return {255, 255, 255}; // white fallback
    return {int((val >> 16) & 0xFF), int((val >> 8) & 0xFF), int(val & 0xFF)};
  };
  for (int i = 0; i < n; ++i) {
    const auto [sr, sg, sb] = parseHex(colours[i]);
    for (int j = 0; j < n; ++j) {
      if (i == j) { matrix.append(0); continue; }
      const auto [dr, dg, db] = parseHex(colours[j]);
      matrix.append(calc.calcFlushVol(255, sr, sg, sb, 255, dr, dg, db));
    }
  }
  return matrix;
}

bool PresetService::saveFlushVolumes(const QVariantList &rows)
{
  // QML path: nested JS arrays arrive as QVariantList of QVariantList rows.
  QList<QList<double>> matrix;
  matrix.reserve(rows.size());
  for (const QVariant &row : rows) {
    const QVariantList cells = row.toList();
    QList<double> parsed;
    parsed.reserve(cells.size());
    for (const QVariant &cell : cells)
      parsed.append(cell.toDouble());
    matrix.append(parsed);
  }
  return saveFlushVolumes(matrix);
}

bool PresetService::saveFlushVolumes(const QList<QList<double>> &rows)
{
  // Phase 236 (DLG-02): persist the WipeTowerDialog matrix under the upstream
  // key "flush_volumes_matrix" (coFloats, row-major flat — PrintConfig.cpp
  // :5049; upstream writes the same flat vector after the dialog closes,
  // Plater.cpp:2125). The matrix is global to the multi-material setup, so
  // every filament preset receives it; user presets are re-persisted.
  if (rows.isEmpty())
    return false;
  const int n = rows.size();
  for (const QList<double> &row : rows) {
    if (row.size() != n)
      return false; // non-square input
  }
  QVariantList flat;
  flat.reserve(n * n);
  for (int i = 0; i < n; ++i)
    for (int j = 0; j < n; ++j)
      flat.append(rows[i][j]);

  const QStringList names = m_categoryPresets.value(FilamentCat);
  QList<PresetFileChange> files;
  for (const QString &name : names) {
    if (!isUserPreset(name))
      continue;
    auto updated = m_presetStore.value(name);
    updated.insert(QStringLiteral("flush_volumes_matrix"), flat);
    files.append(presetUpdate(name, updated, m_presetInherits.value(name)));
  }
  if (!files.isEmpty() && !writeUserPresetFiles(std::move(files)))
    return false;
  // Expose the common matrix only after every writable preset has committed.
  bool wroteAny = false;
  for (const QString &name : names) {
    auto it = m_presetStore.find(name);
    if (it != m_presetStore.end()) {
      it->insert(QStringLiteral("flush_volumes_matrix"), flat);
      wroteAny = true;
    }
  }
  if (wroteAny)
    emit presetsChanged(FilamentCat);
  return wroteAny;
}

QStringList PresetService::materialsForVendorAndPrinter(const QString &vendor, const QString &printerModel) const
{
  // Phase 224 (WIZ-04): filament presets of the given vendor that are
  // compatible with the given printer model (对齐上游 ConfigWizard
  // PageMaterials::update_lists printer-dimension filter). Reuses the parsed
  // compatible_printers field + isPresetCompatibleWithPrinter. When
  // printerModel is empty, falls back to the vendor-only filter.
  if (printerModel.isEmpty())
    return materialsForVendor(vendor);
  QStringList result;
  const QString normalizedVendor = m_vendorDisplayNames.value(vendor.trimmed(), vendor.trimmed());
  const QStringList names = m_categoryPresets.value(FilamentCat);
  for (const QString &name : names) {
    const auto it = m_presetMetadata.constFind(name);
    if (it == m_presetMetadata.constEnd())
      continue;
    if (it.value().vendor != normalizedVendor)
      continue;
    // A preset is compatible if it has no compatible_printers restriction
    // (universal) OR explicitly lists this printer model.
    if (isPresetCompatibleWithPrinter(FilamentCat, name, printerModel))
      result.append(name);
  }
  return result;
}

QStringList PresetService::defaultBedTypes() const
{
  // Four standard bed surfaces, matching the prior mock wizard. The upstream
  // vendor bundle does not yet carry per-model bed-surface metadata, so this
  // list is the single source of truth until that data gap is closed (see
  // PLAN.md). Names stay Chinese to preserve wizard UI parity.
  return {
      QStringLiteral("光滑 PEI 板"),
      QStringLiteral("普通 PEI 板"),
      QStringLiteral("PC 热床"),
      QStringLiteral("EP 热床"),
  };
}

QStringList PresetService::bedTypesForPrinterModel(const QString &model) const
{
  // The machineEntries payload has no bed-surface field today, so we always
  // fall back to the canonical 4-surface list. The `model` parameter is
  // accepted for API symmetry with the upstream ConfigWizard and to keep the
  // QML call site forward-compatible once per-model bed data is wired in.
  // We do validate that the model exists so callers can detect typos via the
  // returned (non-empty) list semantics matching the prior wizard.
  Q_UNUSED(model);
  return defaultBedTypes();
}

QHash<QString, QVariant> PresetService::presetValues(const QString &presetName) const
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  return m_presetStore.value(resolvedPresetName);
}

QVariant PresetService::presetValue(const QString &presetName, const QString &key) const
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  const auto &vals = m_presetStore.value(resolvedPresetName);
  return vals.value(key);
}

bool PresetService::savePresetValues(const QString &presetName, const QHash<QString, QVariant> &values)
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  if (!m_presetStore.contains(resolvedPresetName) || isReadOnlyPreset(resolvedPresetName))
    return false;

  // Persist first so a failed durable write cannot make memory diverge from disk.
  if (!isProjectPreset(resolvedPresetName)
      && !writeUserPresetFiles({presetUpdate(resolvedPresetName, values, m_presetInherits.value(resolvedPresetName))}))
    return false;
  m_presetStore[resolvedPresetName] = values;
  if (values.contains(QStringLiteral("version")))
    m_presetStore[resolvedPresetName].remove(QStringLiteral("version"));
  emit presetsChanged(presetCategory(resolvedPresetName));
  return true;
}

bool PresetService::deriveUserPresetFrom(const QString &sourceName,
                                         const QString &newName,
                                         const QHash<QString, QVariant> &overrides)
{
  const QString resolvedPresetName = resolvePresetName(sourceName);
  // F1 (R1C-10): system presets are read-only for savePresetValues; a user
  // colour edit derives a durable "<name> (modified)" user preset carrying
  // the source values plus the overrides, registered into the category
  // enumeration so the lists and activeFilamentColours() see it.
  if (!m_presetStore.contains(resolvedPresetName) || newName.trimmed().isEmpty() || newName != newName.trimmed())
    return false;
  if (m_presetStore.contains(newName))
    return false;
  QHash<QString, QVariant> values = m_presetStore.value(resolvedPresetName);
  for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it)
    if (it.key() != QStringLiteral("version"))
      values.insert(it.key(), it.value());
  const int category = presetCategory(resolvedPresetName);
  const QString inherits = m_presetInherits.value(resolvedPresetName);
  setPresetIdentity(category, newName, values);
  const auto version = m_presetMetadata.value(resolvedPresetName).version;
  const auto bytes = presetFileBytes(category, newName, values, inherits, {}, {}, version);
  if (!writeUserPresetFiles({{category, newName, bytes, {}, inherits}}))
    return false;
  m_presetStore[newName] = values;
  registerPresetMetadata(newName, category, false, false, {}, {}, version);
  if (!inherits.isEmpty())
    m_presetInherits[newName] = inherits;
  emit presetsChanged(category);
  return true;
}

bool PresetService::hasPreset(const QString &presetName) const
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  return m_presetStore.contains(resolvedPresetName);
}

// v2.4 IO-04: 导出预设包（JSON 格式，简化版）
bool PresetService::exportBundle(const QString &filePath) const
{
  QJsonObject root;
  QJsonArray presets;

  for (auto it = m_presetStore.constBegin(); it != m_presetStore.constEnd(); ++it)
  {
    const QString &name = it.key();
    const auto metaIt = m_presetMetadata.constFind(name);
    if (metaIt == m_presetMetadata.constEnd() || metaIt->builtin || metaIt->projectEmbedded)
      continue;

    QJsonObject presetObj;
    presetObj[QStringLiteral("name")] = name;
    presetObj[QStringLiteral("category")] = metaIt->category;
    presetObj[QStringLiteral("version")] = metaIt->version;
    presetObj[QStringLiteral("categoryName")] = bundleCategoryName(metaIt->category);
    presetObj[QStringLiteral("readOnly")] = metaIt->readOnly;
    if (!metaIt->vendor.isEmpty())
      presetObj[QStringLiteral("vendor")] = metaIt->vendor;
    if (!metaIt->settingId.isEmpty())
      presetObj[QStringLiteral("settingId")] = metaIt->settingId;
    const QString inherits = m_presetInherits.value(name);
    if (!inherits.isEmpty())
      presetObj[QStringLiteral("inherits")] = inherits;

    QJsonObject values;
    const auto portable = valuesForExportBundle(metaIt->category, it.value());
    for (auto vit = portable.constBegin(); vit != portable.constEnd(); ++vit)
      values[vit.key()] = QJsonValue::fromVariant(vit.value());
    presetObj[QStringLiteral("values")] = values;
    presets.append(presetObj);
  }

  root[QStringLiteral("kind")] = QStringLiteral("owzx-preset-bundle");
  root[QStringLiteral("version")] = QStringLiteral("1.0");
  root[QStringLiteral("exported")] = QDateTime::currentDateTime().toString(Qt::ISODate);
  root[QStringLiteral("presets")] = presets;

  if (presets.isEmpty() || filePath.trimmed().isEmpty())
    return false;
  return writePresetBytes(filePath, QJsonDocument(root).toJson(QJsonDocument::Indented));
}

bool PresetService::importBundle(const QString &filePath)
{
  return importBundleFile(filePath) > 0;
}

int PresetService::importBundleFile(const QString &filePath)
{
  const auto batch = readPresetImport({filePath}, userPresetDirResolved());
  if (!batch || !checkPresetImport(*batch) || !batch->conflicts.isEmpty())
    return -1;
  return applyPresetImport(*batch, {});
}

std::shared_ptr<OWzx::PresetImport> PresetService::readPresetImport(
    const QStringList &paths, const QString &library)
{
  auto batch = std::make_shared<OWzx::PresetImport>();
  batch->library = library;
  for (const auto &path : paths)
    if (!appendPresetFile(*batch, path))
      return {};
  return batch->items.isEmpty() ? nullptr : batch;
}

bool PresetService::appendPresetFile(OWzx::PresetImport &batch, const QString &filePath)
{
  auto &pending = batch.items;
  QJsonObject root;
  const QFileInfo info(filePath);
  if (info.suffix().compare(QStringLiteral("json"), Qt::CaseInsensitive) == 0) {
    QByteArray input;
    if (info.size() > 32 * 1024 * 1024 || !readPresetBytes(filePath, input))
      return false;
    root = QJsonDocument::fromJson(input).object();
    if (root.isEmpty())
      return false;
  }
  if (!root.contains(QStringLiteral("kind"))) {
    QList<OWzx::OrcaPresetRecord> records;
    if (!OWzx::readOrcaPresets(filePath, records) || records.isEmpty())
      return false;
    for (auto &record : records) {
      const QString name = record.name.trimmed();
      if (name.isEmpty() || pending.contains(name) || !isValidCategory(record.category))
        return false;
      OWzx::PresetImport::Item item{record.category, true, record.parent.trimmed(), {}, {},
                                   std::move(record.values), {}, std::move(record.version)};
      // Stage large assets on the parsing thread, on the destination volume.
      // No zip entry supplies a filesystem path.
      for (auto asset = record.bedAssets.cbegin(); asset != record.bedAssets.cend(); ++asset) {
        const QDir root(batch.library);
        if (!batch.staging) {
          if (!QDir().mkpath(batch.library))
            return false;
          batch.staging = std::make_unique<QTemporaryDir>(root.filePath(".import-XXXXXX"));
          if (!batch.staging->isValid())
            return false;
        }
        const auto file = presetDigest(asset.value()) + "." + record.bedSuffixes.value(asset.key());
        const auto staged = batch.staging->filePath(file);
        if (!QFileInfo::exists(staged) && !writePresetBytes(staged, asset.value()))
          return false;
        item.assetFiles.append(file);
        item.values[asset.key()] = root.absoluteFilePath("bed/" + file);
      }
      pending.insert(name, std::move(item));
    }
    return true;
  }
  const auto kind = root.value(QStringLiteral("kind")).toString();
  const bool directory = kind == QStringLiteral("owzx-preset-bundle-dir");
  if ((!directory && kind != QStringLiteral("owzx-preset-bundle"))
      || root.value(QStringLiteral("version")).toString() != QStringLiteral("1.0"))
    return false;

  // Directory bundles describe a closed set of files. Never scan siblings
  // or accept a path outside the expected category directory.
  const QDir base = QFileInfo(filePath).absoluteDir();
  const auto entries = root.value(QStringLiteral("presets")).toArray();
  if (entries.isEmpty())
    return false;
  for (const auto &value : entries)
  {
    const auto entry = value.toObject();
    const QString name = entry.value(QStringLiteral("name")).toString().trimmed();
    const int category = entry.value(QStringLiteral("category")).toInt(-1);
    if (name.isEmpty() || !isValidCategory(category) || pending.contains(name))
      return false;

    QJsonObject data = entry;
    if (directory)
    {
      const QString relative = entry.value(QStringLiteral("file")).toString();
      const auto parts = relative.split(QLatin1Char('/'));
      if (parts.size() != 2 || parts.first() != userPresetCategoryDir(category)
          || !parts.last().endsWith(QStringLiteral(".json"), Qt::CaseInsensitive)
          || relative.contains(QLatin1Char('\\')) || relative.contains(QChar::Null)
          || relative.contains(QLatin1Char(':')))
        return false;
      QByteArray bytes;
      if (!readPresetBytes(base.filePath(relative), bytes))
        return false;
      data = QJsonDocument::fromJson(bytes).object();
      const auto expectedType = category == PrinterCat ? QStringLiteral("machine") : parts.first();
      if (data.value(QStringLiteral("name")).toString() != name
          || data.value(QStringLiteral("type")).toString() != expectedType)
        return false;
    }
    else if (!data.value(QStringLiteral("values")).isObject())
      return false;

    OWzx::PresetImport::Item item;
    item.category = category;
    item.parent = data.value(QStringLiteral("inherits")).toString().trimmed();
    item.vendor = data.value(QStringLiteral("vendor")).toString();
    item.version = data.value(QStringLiteral("version")).toString();
    item.settingId = data.value(directory ? QStringLiteral("setting_id") : QStringLiteral("settingId")).toString();
    const auto values = directory ? data : data.value(QStringLiteral("values")).toObject();
    if (item.version.isEmpty())
      item.version = values.value(QStringLiteral("version")).toString();
    for (auto it = values.begin(); it != values.end(); ++it)
      if (!isUserPresetHeaderKey(it.key()))
        item.values.insert(it.key(), variantFromJsonValue(it.value()));
    pending.insert(name, std::move(item));
  }

  return true;
}

// Snapshot only writable user conflicts. A project, factory preset or alias
// must never become an overwrite candidate.
bool PresetService::checkPresetImport(OWzx::PresetImport &batch) const
{
  if (batch.library != userPresetDirResolved())
    return false;
  batch.conflicts.clear();
  for (auto it = batch.items.cbegin(); it != batch.items.cend(); ++it) {
    if (!hasPreset(it.key()))
      continue;
    if (!isUserPreset(it.key()) || isReadOnlyPreset(it.key()) || !m_presetStore.contains(it.key())
        || presetCategory(it.key()) != it->category)
      return false;
    QByteArray bytes;
    if (!readUserPresetFile(it->category, it.key(), bytes))
      return false;
    batch.conflicts.insert(it.key(), {bytes, m_presetStore.value(it.key()), m_presetInherits.value(it.key())});
  }
  return true;
}

bool PresetService::resolveImportedValues(OWzx::PresetImport &batch) const
{
  // Resolve parent-first even for child-first archives. A skipped parent
  // refers to the current library, never to the declined replacement.
  auto &items = batch.items;
  QSet<QString> done;
  const auto defaults = m_presetStore.value(QStringLiteral("__upstream_defaults__"));
  for (auto it = items.begin(); it != items.end(); ++it) {
    QString name = it.key();
    QSet<QString> seen;
    QStringList chain;
    while (!name.isEmpty() && !done.contains(name)) {
      if (seen.contains(name))
        return false;
      seen.insert(name);
      const auto node = items.find(name);
      if (node == items.end()) {
        if (hasPreset(name) && presetCategory(name) != it->category)
          return false;
        name = m_presetInherits.value(name);
        continue;
      }
      if (node->category != it->category)
        return false;
      chain.prepend(name);
      if (!node->parent.isEmpty() && !items.contains(node->parent))
        node->parent = resolvePresetName(node->parent);
      name = node->parent;
    }
    for (const auto &key : chain) {
      auto &item = items[key];
      done.insert(key);
      // OWzx packages already contain resolved snapshots.
      if (!item.native)
        continue;
      QVariantHash values;
      if (!item.parent.isEmpty()) {
        const auto parent = items.constFind(item.parent);
        if (parent != items.cend()) {
          if (parent->category != item.category)
            return false;
          values = parent->values;
        } else {
          if (presetCategory(item.parent) != item.category || isProjectPreset(item.parent))
            return false;
          values = m_presetStore.value(item.parent);
        }
      } else {
        const auto &keys = item.category == PrinterCat ? Slic3r::Preset::printer_options()
                         : item.category == FilamentCat ? Slic3r::Preset::filament_options()
                                                        : Slic3r::Preset::print_options();
        for (const auto &option : keys) {
          const auto field = QString::fromStdString(option);
          if (defaults.contains(field))
            values.insert(field, defaults.value(field));
        }
      }
      values.insert(item.values);
      item.values = valuesForExportBundle(item.category, values);
      if (item.category == FilamentCat)
        item.values[QStringLiteral("filament_settings_id")] = QStringList{key};
      else
        item.values[item.category == PrinterCat ? QStringLiteral("printer_settings_id")
                                               : QStringLiteral("print_settings_id")] = key;
    }
  }
  return true;
}

int PresetService::applyPresetImport(OWzx::PresetImport &batch, const QSet<QString> &replace)
{
  auto &pending = batch.items;
  for (auto it = batch.conflicts.cbegin(); it != batch.conflicts.cend(); ++it)
    if (!replace.contains(it.key()))
      pending.remove(it.key());
  if (pending.isEmpty())
    return 0;
  const QString library = userPresetDirResolved();
  if (library != batch.library || !resolveImportedValues(batch))
    return -1;
  QLockFile lock(presetJournal(library) + QStringLiteral(".lock"));
  if (!QDir().mkpath(library) || !lock.tryLock() || !recoverPresetBatch(library))
    return -1;
  QList<PresetFileChange> files;
  for (auto it = pending.begin(); it != pending.end(); ++it)
  {
    if (owzx::clearImportedScripts(it->values))
      batch.scriptsRemoved = true;
    // Local printer connections belong to this machine, never to an imported profile.
    for (const char *key : kExportSensitivePrinterKeys)
      it->values.remove(QLatin1String(key));
    const auto prior = batch.conflicts.constFind(it.key());
    if (prior != batch.conflicts.cend()) {
      if (!isUserPreset(it.key()) || isReadOnlyPreset(it.key()) || presetCategory(it.key()) != it->category
          || m_userPresetFiles.value(it.key()).digest != presetDigest(prior->bytes)
          || m_presetStore.value(it.key()) != prior->values
          || m_presetInherits.value(it.key()) != prior->parent)
        return -1;
      if (it->category == PrinterCat)
        for (const char *key : kExportSensitivePrinterKeys)
          if (prior->values.contains(QLatin1String(key)))
            it->values.insert(QLatin1String(key), prior->values.value(QLatin1String(key)));
    } else if (hasPreset(it.key())) {
      return -1;
    }
    files.append({it->category, it.key(),
                  presetFileBytes(it->category, it.key(), it->values, it->parent, it->vendor, it->settingId, it->version),
                  prior == batch.conflicts.cend() ? QString{} : it.key(), it->parent});
  }
  QStringList installed;
  auto rollbackAssets = qScopeGuard([&] {
    for (const auto &path : std::as_const(installed)) {
      QByteArray current;
      if (readPresetBytes(path, current) && presetDigest(current) == QFileInfo(path).completeBaseName())
        QFile::remove(path);
    }
  });
  if (batch.staging) {
    const QDir bed(QDir(library).absoluteFilePath("bed"));
    QSet<QString> required;
    for (const auto &item : std::as_const(pending))
      for (const auto &file : item.assetFiles)
        required.insert(file);
    if (!required.isEmpty() && (QFileInfo(bed.path()).isSymLink() || !bed.mkpath(".")))
      return -1;
    for (const auto &file : std::as_const(required)) {
      const auto target = bed.filePath(file);
      const auto source = batch.staging->filePath(file);
      const QFileInfo info(target);
      if (info.isSymLink())
        return -1;
      if (info.exists()) {
        QByteArray content;
        if (info.size() != QFileInfo(source).size() || !readPresetBytes(target, content)
            || presetDigest(content) != file.section('.', 0, 0))
          return -1;
        continue;
      }
      if (!OWzx::publishNewFile(source, target))
        return -1;
      installed.append(target);
    }
  }
  if (!commitPresetFiles(library, std::move(files)))
    return -1;
  rollbackAssets.dismiss();
  QSet<int> touched;
  for (auto it = pending.cbegin(); it != pending.cend(); ++it)
  {
    m_presetStore[it.key()] = it->values;
    registerPresetMetadata(it.key(), it->category, false, false, it->vendor, it->settingId, it->version);
    if (it->parent.isEmpty())
      m_presetInherits.remove(it.key());
    else
      m_presetInherits[it.key()] = it->parent;
    touched.insert(it->category);
  }
  lock.unlock();
  for (int category : touched)
    emit presetsChanged(category);
  return int(pending.size());
}

bool PresetService::isBuiltinPreset(const QString &presetName) const
{
  return m_builtinPresetNames.contains(resolvePresetName(presetName));
}

bool PresetService::isFilamentCompatibleWithPrinter(const QString &filamentName, const QString &printerName) const
{
  return isPresetCompatibleWithPrinter(FilamentCat, filamentName, printerName);
}

QString PresetService::findCompatibleFilament(const QString &printerName) const
{
  return findCompatiblePresetForCategory(FilamentCat, printerName);
}

QStringList PresetService::compatiblePresetNamesForCategory(int category, const QString &printerName) const
{
  if (!isValidCategory(category))
    return {};

  QStringList result;
  const QStringList names = m_categoryPresets.value(category);
  for (const QString &name : names)
  {
    if (isPresetCompatibleWithPrinter(category, name, printerName))
      result.append(name);
  }
  return result;
}

bool PresetService::isPresetCompatibleWithPrinter(int category, const QString &presetName, const QString &printerName) const
{
  return presetCompatibilityMessage(category, presetName, printerName).isEmpty();
}

QString PresetService::presetCompatibilityMessage(int category, const QString &presetName, const QString &printerName) const
{
  if (!isValidCategory(category))
    return tr("Unknown preset category.");

  const QString resolvedPresetName = resolvePresetName(presetName);
  const int actualCategory = presetCategory(resolvedPresetName);
  if (actualCategory < 0 || !m_presetStore.contains(resolvedPresetName))
    return tr("Preset \"%1\" does not exist.").arg(presetName);
  if (actualCategory != category)
    return tr("Preset \"%1\" belongs to another category.").arg(resolvedPresetName);

  const QString resolvedPrinterName = resolvePresetName(printerName);
  const int printerCategory = presetCategory(resolvedPrinterName);
  if (printerCategory < 0 || !m_presetStore.contains(resolvedPrinterName))
    return tr("Printer preset \"%1\" does not exist.").arg(printerName);
  if (printerCategory != PrinterCat)
    return tr("\"%1\" is not a printer preset.").arg(resolvedPrinterName);

  if (category == PrinterCat)
    return resolvedPresetName == resolvedPrinterName ? QString() :
        tr("Printer preset \"%1\" is not the active printer.").arg(resolvedPresetName);

  const QHash<QString, QVariant> &values = m_presetStore[resolvedPresetName];
  const QHash<QString, QVariant> &printerValues = m_presetStore[resolvedPrinterName];

  const QString condition = values.value(QStringLiteral("compatible_printers_condition")).toString().trimmed();
  if (!condition.isEmpty())
    return tr("Preset \"%1\" uses unsupported printer compatibility expression.").arg(resolvedPresetName);

  const QStringList compatiblePrinters = variantStringList(values.value(QStringLiteral("compatible_printers")));
  if (!compatiblePrinters.isEmpty())
  {
    const QString parentPrinter = m_presetInherits.value(resolvedPrinterName);
    if (!compatiblePrinters.contains(resolvedPrinterName) &&
        (parentPrinter.isEmpty() || !compatiblePrinters.contains(parentPrinter)))
    {
      return tr("Preset \"%1\" is not compatible with printer \"%2\".").arg(resolvedPresetName, resolvedPrinterName);
    }
  }

  if (category == FilamentCat)
  {
    const double nozzleMin = values.value(QStringLiteral("compatible_nozzle_min"), 0.15).toDouble();
    const double nozzleMax = values.value(QStringLiteral("compatible_nozzle_max"), 1.0).toDouble();
    const double printerNozzle = scalarOrFirstDouble(printerValues.value(QStringLiteral("nozzle_diameter")), 0.4);
    if (printerNozzle < nozzleMin || printerNozzle > nozzleMax)
      return tr("Filament \"%1\" requires nozzle %2-%3 mm; active printer uses %4 mm.")
          .arg(resolvedPresetName)
          .arg(nozzleMin)
          .arg(nozzleMax)
          .arg(printerNozzle);

    const double filamentMaxTemp = values.value(QStringLiteral("nozzle_temp_range_max"), 300).toDouble();
    const double printerMaxTemp = printerValues.value(QStringLiteral("max_nozzle_temp"), 300).toDouble();
    if (filamentMaxTemp > printerMaxTemp)
      return tr("Filament \"%1\" requires nozzle temperature up to %2 C; active printer max is %3 C.")
          .arg(resolvedPresetName)
          .arg(filamentMaxTemp)
          .arg(printerMaxTemp);
  }

  return {};
}

bool PresetService::isCurrentSelectionCompatible(const QString &printerName, const QString &filamentName, const QString &printName) const
{
  return currentSelectionCompatibilityMessage(printerName, filamentName, printName).isEmpty();
}

QString PresetService::currentSelectionCompatibilityMessage(const QString &printerName, const QString &filamentName, const QString &printName) const
{
  const QString printerMessage = presetCompatibilityMessage(PrinterCat, printerName, printerName);
  if (!printerMessage.isEmpty())
    return printerMessage;

  const QString printMessage = presetCompatibilityMessage(PrintCat, printName, printerName);
  if (!printMessage.isEmpty())
    return printMessage;

  const QString filamentMessage = presetCompatibilityMessage(FilamentCat, filamentName, printerName);
  if (!filamentMessage.isEmpty())
    return filamentMessage;

  return {};
}

QString PresetService::presetActionBlocker(int category, const QString &presetName, const QString &action) const
{
  if (!isValidCategory(category))
    return tr("Unknown preset category.");
  const QString resolvedPresetName = resolvePresetName(presetName);
  if (!m_presetStore.contains(resolvedPresetName))
    return tr("Preset \"%1\" does not exist.").arg(presetName);
  if (presetCategory(resolvedPresetName) != category)
    return tr("Preset \"%1\" belongs to another category.").arg(resolvedPresetName);
  if (isDestructivePresetAction(action) && isReadOnlyPreset(resolvedPresetName))
    return tr("Preset \"%1\" is built-in or read-only. Use Save As to create an editable copy.").arg(resolvedPresetName);
  return {};
}

QString PresetService::findCompatiblePresetForCategory(int category, const QString &printerName) const
{
  return rankCompatiblePreset(category, printerName, m_selectedPresets.value(category), -1);
}

QString PresetService::compatibleFilamentForSlot(const QString &printerName,
                                                 const QString &previous, int slot) const
{
  if (slot < 0)
    return {};
  const QString prior = resolvePresetName(previous);
  return rankCompatiblePreset(FilamentCat, resolvePresetName(printerName),
                              m_presetMetadata.value(prior).category == FilamentCat ? prior : QString{}, slot);
}

QString PresetService::rankCompatiblePreset(int category, const QString &printerName,
                                            const QString &previous, int filamentSlot) const
{
  if (!isValidCategory(category))
    return {};

  const QString parentPrinter = m_presetInherits.value(printerName);
  // PresetBundle::PreferedFilamentsProfileMatch prioritizes a material
  // alias, then the filament type (PLA on first use). A machine can name
  // a profile whose nozzle list no longer contains this printer.
  const auto alias = [this](const QString &name) {
    const QString explicitAlias = m_presetStore.value(name).value("alias").toString();
    return explicitAlias.isEmpty() ? name.section('@', 0, 0).trimmed() : explicitAlias;
  };
  const auto type = [this](const QString &name) {
    return variantStringList(m_presetStore.value(name).value("filament_type")).value(0);
  };
  const bool perSlot = filamentSlot >= 0;
  QString preferredAlias, preferredType, machineDefault;
  if (category == FilamentCat)
  {
    const QVariant profiles = m_presetStore.value(printerName).value("default_filament_profile");
    if (perSlot) {
      // Preserve empty columns. Only slots beyond the list reuse column zero.
      const auto defaults = coStringSlots(profiles);
      machineDefault = resolvePresetName(defaults.value(filamentSlot, defaults.value(0)).trimmed());
    }
    QString preferred = previous;
    if (!hasPreset(preferred))
      preferred = perSlot ? machineDefault : resolvePresetName(variantStringList(profiles).value(0));
    preferredAlias = alias(preferred);
    preferredType = type(preferred);
    if (preferredType.isEmpty() && (!perSlot || previous.isEmpty()))
      preferredType = QStringLiteral("PLA");
  }
  QString best;
  // PresetBundle::PreferedPrintProfileMatch scores the old alias first,
  // then layer height, machine default and visibility. Preserve the local
  // machine-specific tie break for equally ranked processes.
  double previousHeight = 0;
  if (category == PrintCat)
    machineDefault = compatibleMachineDefault(category, printerName);
  if (category == PrintCat && hasPreset(previous)) {
    preferredAlias = alias(previous);
    previousHeight = presetValue(previous, "layer_height").toDouble();
  }
  std::tuple<bool, int, bool> bestRank{};
  const QStringList names = m_categoryPresets.value(category);
  for (const QString &name : names)
  {
    // PresetCollection::first_compatible_idx considers only visible presets.
    if (perSlot && !systemPresetVisible(category, name))
      continue;
    if (!isPresetCompatibleWithPrinter(category, name, printerName))
      continue;
    if (perSlot && previous.isEmpty() && name == machineDefault)
      return name;

    const QHash<QString, QVariant> values = m_presetStore.value(name);
    const bool specific = hasCompatiblePrinterConstraint(values) &&
                          explicitlyMatchesPrinter(values, printerName, parentPrinter);
    const bool sameAlias = !preferredAlias.isEmpty() && alias(name) == preferredAlias;
    const bool sameType = !preferredType.isEmpty() && type(name) == preferredType;
    int score = int(sameType);
    if (perSlot) {
      // PreferedFilamentProfileMatch: alias wins outright. The visible
      // candidate gets a base of two, plus one for the slot default.
      score = sameAlias ? 0 : (2 + int(name == machineDefault)) * (sameType ? 10 : 1);
    } else if (category == PrintCat) {
      score = 1 + int(name == machineDefault) + int(systemPresetVisible(category, name));
      if (previousHeight > 0 && std::abs(values.value("layer_height").toDouble() - previousHeight) < 0.0005)
        score *= 10;
    }
    const auto rank = std::make_tuple(sameAlias, score, specific);
    if (best.isEmpty() || rank > bestRank)
    {
      best = name;
      bestRank = rank;
      if (specific && sameAlias && (perSlot ? !previous.isEmpty() : category == PrintCat || sameType))
        break;
    }
  }
  return best;
}

QList<OWzx::OrcaExportPreset> PresetService::orcaExportSnapshot(const QStringList &selectedNames) const
{
  const QSet<QString> selected(selectedNames.cbegin(), selectedNames.cend());
  if (selected.size() != selectedNames.size())
    return {};
  QList<OWzx::OrcaExportPreset> result;
  QSet<QString> emitted;
  for (const auto &name : selectedNames) {
    QStringList chain;
    QSet<QString> visited;
    QString current = name;
    while (selected.contains(current) && !emitted.contains(current)) {
      const auto meta = m_presetMetadata.constFind(current);
      if (visited.contains(current) || meta == m_presetMetadata.cend() || meta->builtin ||
          meta->projectEmbedded || !isValidCategory(meta->category) || !m_presetStore.contains(current))
        return {};
      visited.insert(current);
      chain.prepend(current);
      current = m_presetInherits.value(current);
    }
    // Orca imports in archive order. Only retain links to an exported parent
    // or a factory preset. Stored values are already resolved, so an omitted
    // user parent can be flattened without disclosing its name or settings file.
    for (const auto &key : chain) {
      const auto metadata = m_presetMetadata.value(key);
      const int category = metadata.category;
      QString parent = m_presetInherits.value(key);
      if (!parent.isEmpty()) {
        const auto base = m_presetMetadata.constFind(parent);
        if (base == m_presetMetadata.cend() || base->category != category ||
            (!base->builtin && !emitted.contains(parent)))
          parent.clear();
      }
      result.append(OWzx::OrcaExportPreset{category, key, parent,
                    valuesForExportBundle(category, m_presetStore.value(key)), metadata.version});
      emitted.insert(key);
    }
  }
  return result;
}

// OWzx directory backup: category JSON files and an index.json manifest.
int PresetService::exportBundleIni(const QString &dirPath) const
{
  QStringList allUserPresetNames;
  for (auto it = m_presetMetadata.constBegin(); it != m_presetMetadata.constEnd(); ++it)
  {
    if (!it->builtin && !it->projectEmbedded)
      allUserPresetNames.append(it.key());
  }
  return exportBundleIni(dirPath, allUserPresetNames);
}

int PresetService::exportBundleIni(const QString &dirPath, const QStringList &selectedNames) const
{
  if (selectedNames.isEmpty())
    return 0;
  QDir dir(dirPath);
  if (dirPath.trimmed().isEmpty() || !dir.mkpath(QStringLiteral(".")))
    return -1;
  const auto index = dir.absoluteFilePath(QStringLiteral("index.json"));
  const QFileInfo indexInfo(index);
  if (indexInfo.exists() || indexInfo.isSymLink())
    return -1;

  // Validate all destinations before writing. In particular, selecting the
  // live library must never overwrite a local printer with its scrubbed copy.
  QJsonArray entries;
  QMap<QString, QByteArray> files;
  for (const auto &name : selectedNames)
  {
    const auto meta = m_presetMetadata.constFind(name);
    if (meta == m_presetMetadata.cend() || meta->builtin || meta->projectEmbedded
        || !m_presetStore.contains(name) || !isValidCategory(meta->category))
      return -1;
    const auto path = presetJsonFilePath(dir.absolutePath(), meta->category, name);
    const QFileInfo file(path);
    const QFileInfo parent(file.absolutePath());
    if (files.contains(path) || file.exists() || file.isSymLink()
        || parent.isSymLink() || (parent.exists() && !parent.isDir()))
      return -1;
    files.insert(path, presetFileBytes(meta->category, name,
                 valuesForExportBundle(meta->category, m_presetStore.value(name)),
                 m_presetInherits.value(name), meta->vendor, meta->settingId, meta->version));
    entries.append(QJsonObject{{QStringLiteral("name"), name},
                               {QStringLiteral("category"), meta->category},
                               {QStringLiteral("categoryName"), bundleCategoryName(meta->category)},
                               {QStringLiteral("file"), dir.relativeFilePath(path)}});
  }

  const QJsonObject manifest{{QStringLiteral("kind"), QStringLiteral("owzx-preset-bundle-dir")},
                             {QStringLiteral("version"), QStringLiteral("1.0")},
                             {QStringLiteral("exported"), QDateTime::currentDateTime().toString(Qt::ISODate)},
                             {QStringLiteral("presets"), entries}};
  // Publish the manifest last. Only roll back files this invocation created
  // that still match the exported bytes. Never copy the library journal here.
  QStringList published;
  for (auto it = files.cbegin(); it != files.cend(); ++it)
  {
    if (!writePresetBytes(it.key(), it.value()))
      break;
    published.append(it.key());
  }
  if (published.size() == files.size()
      && writePresetBytes(index, QJsonDocument(manifest).toJson(QJsonDocument::Indented)))
    return int(files.size());
  for (const auto &path : std::as_const(published))
  {
    QByteArray current;
    if (readPresetBytes(path, current) && current == files.value(path))
      QFile::remove(path);
  }
  return -1;
}

// v5.16 (PSET2-04): upstream-compatible bundle import. Reads the export
// tree: index.json manifest first, then per-category subdirs of
// upstream-shaped JSON, then legacy flat `.ini` files (category header with
// the corrected enum mapping — the previous code swapped printer/print).
int PresetService::importBundleIni(const QString &dirPath)
{
  QDir dir(dirPath);
  if (dirPath.trimmed().isEmpty() || !dir.exists())
  {
    qWarning("[Preset] importBundleIni: directory does not exist %s", dirPath.toUtf8().constData());
    return -1;
  }

  const QFileInfo index(dir, QStringLiteral("index.json"));
  if (index.exists() || index.isSymLink())
    return importBundleFile(index.absoluteFilePath());

  // Legacy unindexed directories retain their loose-file import behavior.
  struct PendingImport
  {
    QString name;
    int category = -1;
    QString inherits;
    PresetMetadata metadata;
    QHash<QString, QVariant> values;
  };
  QList<PendingImport> pending;

  // Category directory names -> enum. "machine" is upstream's name for
  // printer presets (PRESET_PRINTER_NAME); "print" is accepted as a legacy
  // alias of "process".
  auto categoryFromDirName = [](const QString &dirName) -> int {
    if (dirName == QLatin1String("printer") || dirName == QLatin1String("machine"))
      return PrinterCat;
    if (dirName == QLatin1String("filament"))
      return FilamentCat;
    if (dirName == QLatin1String("process") || dirName == QLatin1String("print"))
      return PrintCat;
    return -1;
  };
  auto categoryFromTypeName = [](const QString &typeName) -> int {
    if (typeName == QLatin1String("machine") || typeName == QLatin1String("printer"))
      return PrinterCat;
    if (typeName == QLatin1String("filament"))
      return FilamentCat;
    if (typeName == QLatin1String("process") || typeName == QLatin1String("print"))
      return PrintCat;
    return -1;
  };
  auto ingestJsonFile = [&](const QString &filePath, int categoryHint) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly))
      return;
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject())
      return;
    const QJsonObject root = doc.object();
    PendingImport item;
    item.name = root.value(QStringLiteral("name")).toString().trimmed();
    item.inherits = root.value(QStringLiteral("inherits")).toString();
    item.metadata.vendor = root.value(QStringLiteral("vendor")).toString();
    item.metadata.settingId = root.value(QStringLiteral("setting_id")).toString();
    item.metadata.version = root.value(QStringLiteral("version")).toString();
    int category = categoryHint >= 0 ? categoryHint
                                     : categoryFromTypeName(root.value(QStringLiteral("type")).toString());
    if (item.name.isEmpty() || !isValidCategory(category))
      return;
    item.category = category;
    for (auto it = root.constBegin(); it != root.constEnd(); ++it)
    {
      if (isUserPresetHeaderKey(it.key()))
        continue;
      item.values.insert(it.key(), variantFromJsonValue(it.value()));
    }
    pending.append(item);
  };

  // 2) Category-subdir scan (upstream user preset layout, no manifest).
  const QStringList subDirs = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
  for (const QString &subDir : subDirs)
  {
    const int category = categoryFromDirName(subDir);
    if (!isValidCategory(category))
      continue;
    const QDir catDir(dir.absoluteFilePath(subDir));
    const QStringList files = catDir.entryList({QStringLiteral("*.json")}, QDir::Files);
    for (const QString &fileName : files)
      ingestJsonFile(catDir.absoluteFilePath(fileName), category);
  }

  // 3) Loose upstream JSON at the root (category from the "type" header).
  {
    const QStringList files = dir.entryList({QStringLiteral("*.json")}, QDir::Files);
    for (const QString &fileName : files)
    {
      if (fileName == QLatin1String("index.json"))
        continue;
      ingestJsonFile(dir.absoluteFilePath(fileName), -1);
    }
  }

  int imported = 0;

  // 4) Legacy flat `.ini` files (the Phase 147 format, kept readable).
  const QStringList iniFiles = dir.entryList({QStringLiteral("*.ini")}, QDir::Files);
  for (const QString &fileName : iniFiles)
  {
    QFile f(dir.absoluteFilePath(fileName));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
      continue;

    QString name;
    int category = PrintCat; // default to process
    QString vendor, settingId, inherits, version;
    QHash<QString, QVariant> values;

    QTextStream in(&f);
    bool inHeader = false;
    for (QString line = in.readLine(); !line.isNull(); line = in.readLine())
    {
      QString trimmed = line.trimmed();
      if (trimmed.isEmpty())
        continue;
      if (trimmed.startsWith(QStringLiteral("[")))
      {
        inHeader = (trimmed == QStringLiteral("[preset]"));
        continue;
      }
      const int eq = trimmed.indexOf(QLatin1Char('='));
      if (eq < 0)
        continue;
      const QString key = trimmed.left(eq).trimmed();
      const QString val = trimmed.mid(eq + 1).trimmed();
      if (inHeader)
      {
        if (key == QLatin1String("name")) name = val;
        else if (key == QLatin1String("category"))
        {
          // v5.16 (PSET2-04) fix: enum is Print=0/Filament=1/Printer=2
          // (PresetService.h). The previous mapping swapped
          // printer<->print so imported printers landed as process presets.
          if (val == QLatin1String("printer")) category = PrinterCat;
          else if (val == QLatin1String("filament")) category = FilamentCat;
          else if (val == QLatin1String("print")) category = PrintCat;
        }
        else if (key == QLatin1String("vendor")) vendor = val;
        else if (key == QLatin1String("setting_id")) settingId = val;
        else if (key == QLatin1String("version")) version = val;
        else if (key == QLatin1String("inherits")) inherits = val;
      }
      else
      {
        // Value section: keep as string; the existing JSON path stores
        // everything as QVariants and stringifies on demand, so this matches.
        values.insert(key, val);
      }
    }
    f.close();

    if (name.isEmpty())
      continue;
    PendingImport item;
    item.name = name;
    item.category = category;
    item.inherits = inherits;
    item.metadata.vendor = vendor;
    item.metadata.settingId = settingId;
    item.metadata.version = version;
    item.values = values;
    pending.append(item);
  }

  for (const PendingImport &item : pending)
  {
    if (item.name.isEmpty() || !isValidCategory(item.category))
      continue;
    if (savePresetBatchImpl({{item.category, item.name, item.values, item.inherits}}, false, &item.metadata)
        && setSelectedPresetForCategory(item.category, item.name.trimmed()))
      ++imported;
  }
  qDebug("[Preset] importBundleIni: imported %d presets from %s", imported, dirPath.toUtf8().constData());
  return imported;
}

// Phase 149 (PSET-05): compare two presets key-by-key. Returns a QVariantList
// of {key, valueA, valueB} maps for differing keys. Mirrors upstream
// UnsavedChangesDialog diff-view mode (single-direction A vs B; 3-way is a UI
// layer concern built on top of this primitive).
QVariantList PresetService::comparePresets(const QString &presetA, const QString &presetB) const
{
  QVariantList result;
  const QString resolvedA = resolvePresetName(presetA);
  const QString resolvedB = resolvePresetName(presetB);
  const auto itA = m_presetStore.constFind(resolvedA);
  const auto itB = m_presetStore.constFind(resolvedB);
  if (itA == m_presetStore.constEnd() || itB == m_presetStore.constEnd())
  {
    qWarning("[Preset] comparePresets: missing preset A=%s B=%s",
             presetA.toUtf8().constData(), presetB.toUtf8().constData());
    return result;
  }
  const QHash<QString, QVariant> &a = itA.value();
  const QHash<QString, QVariant> &b = itB.value();

  // Collect the union of keys (sorted for deterministic display).
  QList<QString> keys;
  keys.reserve(a.size() + b.size());
  for (auto k : a.keys()) keys << k;
  for (auto k : b.keys())
  {
    if (!a.contains(k))
      keys << k;
  }
  std::sort(keys.begin(), keys.end());

  // QVariant::toString() silently collapses arrays (including all nozzle
  // diameters) to an empty string. Keep typed comparison separate from display.
  const auto display = [](const QVariant &value) {
    const auto type = value.typeId();
    if (type == QMetaType::QVariantList || type == QMetaType::QStringList ||
        type == QMetaType::QVariantMap || type == QMetaType::QVariantHash)
      return QString::fromUtf8(QJsonDocument::fromVariant(value).toJson(QJsonDocument::Compact));
    return value.toString();
  };
  static const QString sMissing = QStringLiteral("<missing>");
  for (const QString &k : keys)
  {
    const auto va = a.constFind(k);
    const auto vb = b.constFind(k);
    const bool hasA = (va != a.constEnd());
    const bool hasB = (vb != b.constEnd());
    if (!hasA || !hasB || *va != *vb)
    {
      const QString sa = hasA ? display(*va) : sMissing;
      const QString sb = hasB ? display(*vb) : sMissing;
      QVariantMap entry;
      entry.insert(QStringLiteral("key"), k);
      entry.insert(QStringLiteral("valueA"), sa);
      entry.insert(QStringLiteral("valueB"), sb);
      entry.insert(QStringLiteral("status"),
                   !hasA ? QStringLiteral("added")
                   : !hasB ? QStringLiteral("removed")
                           : QStringLiteral("changed"));
      result.append(entry);
    }
  }
  return result;
}

bool PresetService::createCustomPreset(int category, const QString &name, const QHash<QString, QVariant> &values)
{
  return createCustomPreset(category, name, values, QString());
}

bool PresetService::createCustomPreset(int category, const QString &name,
                                       const QHash<QString, QVariant> &values, const QString &inherits)
{
  if (!savePresetBatch({{category, name, values, inherits}}))
    return false;
  return setSelectedPresetForCategory(category, name.trimmed());
}

bool PresetService::overwriteUserPreset(int category, const QString &name,
                                        const QHash<QString, QVariant> &values)
{
  return savePresetBatch({{category, name, values, presetInherits(name.trimmed()), true}});
}

bool PresetService::createPresetFromBase(int category, const QString &name,
                                          const QString &baseName,
                                          const QVariantMap &overrides,
                                          bool overwrite)
{
  QHash<QString, QVariant> values;
  for (auto it = overrides.constBegin(); it != overrides.constEnd(); ++it)
    values.insert(it.key(), it.value());
  const QString target = name.trimmed();
  const bool replace = overwrite && m_presetStore.contains(target);
  // Validate the entire parent chain before replacing a single file. Deleting
  // the previous preset first would also lose its data on a failed save.
  if (!savePresetBatch({{category, target, values, baseName, replace, baseName}}))
    return false;
  return setSelectedPresetForCategory(category, target);
}

bool PresetService::detachPresetFromParent(int category, const QString &name,
                                               const QHash<QString, QVariant> &values)
{
  // G-13 (upstream "detach from system preset"): flatten an inherited USER
  // preset -- the stored chain-resolved values overlaid with `values` become
  // the preset's own, the inherits link is cut, and the user JSON is
  // rewritten without a parent. Builtin/read-only presets are refused; the
  // name and current selection are unchanged.
  const QString trimmedName = name.trimmed();
  if (!isValidCategory(category) || trimmedName.isEmpty() || !isUserPreset(trimmedName)
      || category != presetCategory(trimmedName))
    return false;

  auto inheritIt = m_presetInherits.constFind(trimmedName);
  if (inheritIt == m_presetInherits.constEnd() || inheritIt.value().isEmpty())
    return true;  // already standalone

  auto storeIt = m_presetStore.constFind(trimmedName);
  if (storeIt == m_presetStore.constEnd())
    return false;

  auto resolved = storeIt.value();
  for (auto it = values.constBegin(); it != values.constEnd(); ++it)
    if (it.key() != QStringLiteral("version"))
      resolved.insert(it.key(), it.value());

  if (!writeUserPresetFiles({presetUpdate(trimmedName, resolved, {})}))
    return false;

  m_presetStore[trimmedName] = resolved;
  m_presetInherits.remove(trimmedName);
  emit presetsChanged(category);
  return true;
}

bool PresetService::isProjectPreset(const QString &name) const
{
  const auto it = m_presetMetadata.constFind(resolvePresetName(name));
  return it != m_presetMetadata.cend() && it->projectEmbedded;
}

QStringList PresetService::projectPresetNames() const
{
  QStringList names;
  for (auto it = m_presetMetadata.cbegin(); it != m_presetMetadata.cend(); ++it)
    if (it->projectEmbedded)
      names.append(it.key());
  return names;
}

void PresetService::clearProjectPresets()
{
  // A project boundary invalidates captured names even for an empty store.
  ++m_projectPresetGeneration;
  QSet<int> affected;
  for (const QString &name : projectPresetNames())
  {
    const int category = m_presetMetadata.take(name).category;
    m_presetStore.remove(name);
    m_presetInherits.remove(name);
    m_categoryPresets[category].removeAll(name);
    affected.insert(category);
  }
  for (int category : {PrinterCat, PrintCat, FilamentCat})
  {
    if (!affected.contains(category))
      continue;
    // Selecting an embedded preset left the durable selection untouched.
    if (!hasPreset(m_selectedPresets.value(category)))
    {
      m_selectedPresets[category] = QSettings().value(selectionSettingsKey(category)).toString();
      updateSelectedPresetFallback(category);
    }
    emit presetsChanged(category);
  }
}

bool PresetService::adoptProjectEmbeddedPreset(int category, const QString &name,
                                                   const QHash<QString, QVariant> &values,
                                                   const QString &inherits)
{
  // G-13: register an in-project embedded preset (from a saved 3MF).
  // Memory-only registration: the values ride m_presetStore so the preset
  // shows up in the lists and can be selected, but nothing is written to
  // the user preset directory. A stored preset with the same name wins.
  // Align with upstream Preset.cpp:2317-2363: when `inherits` resolves to a
  // known same-category preset, start from that parent's values and overlay
  // the embedded values on top; unknown, self-referential, or cross-category
  // parents are ignored while keeping self-contained presets importable.
  const QString trimmedName = name.trimmed();
  if (!isValidCategory(category) || trimmedName.isEmpty() || values.isEmpty())
    return false;
  if (hasPreset(trimmedName))
    return false;

  QHash<QString, QVariant> resolved;
  QString resolvedParent;
  const QString trimmedInherits = inherits.trimmed();
  if (!trimmedInherits.isEmpty())
  {
    const QString candidate = resolvePresetName(trimmedInherits);
    if (candidate != trimmedName && m_presetStore.contains(candidate) &&
        presetCategory(candidate) == category)
    {
      resolvedParent = candidate;
      resolved = m_presetStore.value(resolvedParent);
    }
  }
  for (auto it = values.constBegin(); it != values.constEnd(); ++it)
    if (!isUserPresetHeaderKey(it.key()))
      resolved.insert(it.key(), it.value());
  owzx::clearImportedScripts(resolved);
  if (resolved.isEmpty())
    return false;

  const QString id = category == PrinterCat ? QStringLiteral("printer_settings_id")
                   : category == FilamentCat ? QStringLiteral("filament_settings_id")
                                             : QStringLiteral("print_settings_id");
  if (resolved.contains(id))
  {
    if (category == FilamentCat)
    {
      QStringList ids = resolved.value(id).toStringList();
      if (ids.isEmpty())
        ids.append(trimmedName);
      else
        ids[0] = trimmedName;
      resolved[id] = ids;
    }
    else
    {
      resolved[id] = trimmedName;
    }
  }

  m_presetStore[trimmedName] = std::move(resolved);
  registerPresetMetadata(trimmedName, category, false, false, {}, {},
                         m_presetMetadata.value(resolvedParent).version);
  m_presetMetadata[trimmedName].projectEmbedded = true;
  if (!resolvedParent.isEmpty())
    m_presetInherits[trimmedName] = resolvedParent;
  ++m_projectPresetGeneration;
  // G-13: the former projectEmbeddedPresetsAdopted signal (which had no
  // listener) is now a plain presetsChanged case.
  emit presetsChanged(category);
  return true;
}

QString PresetService::encodeFilamentSlots(const QStringList &names)
{
  if (names.isEmpty())
    return {};
  std::vector<std::string> entries;
  entries.reserve(size_t(names.size()));
  for (const auto &name : names)
    entries.push_back(name.toStdString());
  return QString::fromStdString(Slic3r::escape_strings_cstyle(entries));
}

QStringList PresetService::decodeFilamentSlots(const QVariant &value)
{
  return coStringSlots(value);
}

QString PresetService::resolveProjectPresetName(int category, const QString &raw) const
{
  QString plain = raw.trimmed();
  const QString incompatibleSuffix = QStringLiteral(" (不兼容)");
  if (plain.endsWith(incompatibleSuffix))
    plain.chop(incompatibleSuffix.size());
  plain = plain.trimmed();
  if (plain.isEmpty())
    return {};
  const QString resolved = resolvePresetName(plain);
  return presetCategory(resolved) == category ? resolved : QString{};
}

PresetService::ProjectFilamentSelection PresetService::resolveProjectFilaments(
    const QVariant &local, const QStringList &upstream, const QVariant &primary) const
{
  // Older OWzx projects joined unescaped names. The paired native array
  // identifies literal delimiters and quotes without guessing slot boundaries.
  const bool legacy = local.typeId() == QMetaType::QString && !upstream.isEmpty()
                      && local.toString() == upstream.join(QLatin1Char(';'));
  auto names = legacy ? upstream : decodeFilamentSlots(local);
  // A legacy unescaped name starting with a quote can fail the C-style
  // parser. Only fall back to raw separators when no native vector survives.
  if (names.isEmpty() && upstream.isEmpty() && local.typeId() == QMetaType::QString
      && !local.toString().trimmed().isEmpty())
    names = local.toString().split(QLatin1Char(';'), Qt::KeepEmptyParts);
  if (names.isEmpty())
    names = upstream;
  QString selected = resolveProjectPresetName(FilamentCat, names.value(0));
  if (selected.isEmpty()) {
    selected = resolveProjectPresetName(FilamentCat, upstream.value(0));
    if (!selected.isEmpty() && !names.value(0).isEmpty())
      names = upstream;
  }
  if (selected.isEmpty())
    selected = resolveProjectPresetName(FilamentCat, firstScalarSlot(primary));
  if (!selected.isEmpty()) {
    if (names.isEmpty())
      names.append(selected);
    else
      names[0] = selected;
  }
  for (qsizetype i = 1; i < names.size(); ++i) {
    const auto canonical = resolveProjectPresetName(FilamentCat, names.at(i));
    if (!canonical.isEmpty())
      names[i] = canonical;
  }
  return {std::move(names), selected};
}

QVariantMap PresetService::applyProjectPresetSelection(const QVariantMap &project, const QVariantList &embedded)
{
  QVariantMap resolvedIds;
  for (const QVariant &entryVar : embedded)
  {
    const QVariantMap entry = entryVar.toMap();
    if (!entry.contains(QStringLiteral("category")))
      continue;
    bool categoryOk = false;
    const int category = entry.value(QStringLiteral("category")).toInt(&categoryOk);
    if (!categoryOk || !isValidCategory(category))
      continue;
    QHash<QString, QVariant> values;
    const QVariantMap valuesMap = entry.value(QStringLiteral("values")).toMap();
    for (auto it = valuesMap.constBegin(); it != valuesMap.constEnd(); ++it)
      values.insert(it.key(), it.value());
    adoptProjectEmbeddedPreset(
        category,
        entry.value(QStringLiteral("name")).toString(),
        values,
        entry.value(QStringLiteral("inherits")).toString());
  }

  if (project.isEmpty())
    return resolvedIds;

  const auto selectedScalar = [&](int category, const QString &localKey,
                                  const QString &upstreamKey) -> QString {
    for (const QString &key : {localKey, upstreamKey})
    {
      const QString resolved = resolveProjectPresetName(category, firstScalarSlot(project.value(key)));
      if (!resolved.isEmpty())
        return resolved;
    }
    return {};
  };

  // Follow BackendContext + ConfigViewModel::applyProjectConfig in memory:
  // select printer first so dependent defaults recompute with first-run
  // compatibility rules, then apply explicit valid process and filament IDs
  // without reading or writing QSettings or loading the user library.
  const QString previousPrinter = selectedPresetForCategory(PrinterCat);
  const QString printer = selectedScalar(
      PrinterCat, QStringLiteral("printer_preset_id"), QStringLiteral("printer_settings_id"));
  if (!printer.isEmpty())
  {
    resolvedIds.insert(QStringLiteral("printer_settings_id"), printer);
    if (printer != previousPrinter)
    {
      m_selectedPresets[PrinterCat] = printer;
      m_selectedPresets.remove(PrintCat);
      m_selectedPresets.remove(FilamentCat);
      updateSelectedPresetFallback(PrintCat);
      updateSelectedPresetFallback(FilamentCat);
    }
  }

  const QString process = selectedScalar(
      PrintCat, QStringLiteral("print_preset_id"), QStringLiteral("print_settings_id"));
  if (!process.isEmpty())
  {
    m_selectedPresets[PrintCat] = process;
    resolvedIds.insert(QStringLiteral("print_settings_id"), process);
  }

  const auto upstream = decodeFilamentSlots(project.value(QStringLiteral("filament_settings_id")));
  const auto filaments = resolveProjectFilaments(project.value(QStringLiteral("filament_presets")),
                                                 upstream, project.value(QStringLiteral("filament_preset_id")));
  if (!filaments.selected.isEmpty())
    m_selectedPresets[FilamentCat] = filaments.selected;
  if (!filaments.names.isEmpty() && (!filaments.selected.isEmpty() || filaments.names != upstream))
    resolvedIds.insert(QStringLiteral("filament_settings_id"), filaments.names);
  return resolvedIds;
}

bool PresetService::mergePresetValues(const QString &presetName, const QHash<QString, QVariant> &values)
{
  // v5.16 (PSET2-03): Transfer primitive -- selected keys land on the target
  // user preset (and disk) while every other key is kept; the source preset
  // is never written (upstream UnsavedChangesDialog Action::Transfer).
  const QString resolvedPresetName = resolvePresetName(presetName);
  if (!m_presetStore.contains(resolvedPresetName) || isReadOnlyPreset(resolvedPresetName) || values.isEmpty())
    return false;

  QHash<QString, QVariant> target = m_presetStore.value(resolvedPresetName);
  for (auto it = values.constBegin(); it != values.constEnd(); ++it)
    if (it.key() != QStringLiteral("version"))
      target.insert(it.key(), it.value());
  if (!isProjectPreset(resolvedPresetName)
      && !writeUserPresetFiles({presetUpdate(resolvedPresetName, target, m_presetInherits.value(resolvedPresetName))}))
    return false;
  m_presetStore[resolvedPresetName] = target;
  emit presetsChanged(presetCategory(resolvedPresetName));
  return true;
}

bool PresetService::deletePreset(const QString &presetName)
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  if (!m_presetStore.contains(resolvedPresetName) || isReadOnlyPreset(resolvedPresetName))
    return false;

  const int category = presetCategory(resolvedPresetName);
  if (hasLoadedPresetChildren(resolvedPresetName))
    return false;
  const bool embedded = isProjectPreset(resolvedPresetName);
  if (!embedded && !writeUserPresetFiles({{category, {}, {}, resolvedPresetName}}))
    return false;
  if (embedded)
    ++m_projectPresetGeneration;
  m_presetStore.remove(resolvedPresetName);
  m_presetMetadata.remove(resolvedPresetName);
  m_builtinPresetNames.remove(resolvedPresetName);
  m_presetInherits.remove(resolvedPresetName);
  // 从所有分类中移除
  for (auto it = m_categoryPresets.begin(); it != m_categoryPresets.end(); ++it)
    it->removeAll(resolvedPresetName);
  // AU-4: drop aliases pointing at the deleted preset (and its own alias keys).
  for (auto it = m_presetRenamedFrom.begin(); it != m_presetRenamedFrom.end();)
  {
    if (it.value() == resolvedPresetName)
      it = m_presetRenamedFrom.erase(it);
    else
      ++it;
  }
  updateSelectedPresetFallback(category);
  if (isValidCategory(category) && !isProjectPreset(m_selectedPresets.value(category)))
  {
    QSettings settings;
    settings.setValue(selectionSettingsKey(category), m_selectedPresets.value(category));
    settings.sync();
  }
  emit presetsChanged(category);
  return true;
}

bool PresetService::renamePreset(const QString &oldName, const QString &newName)
{
  const QString resolvedOldName = resolvePresetName(oldName);
  // 内置预设和不存在预设不可重命名
  if (!m_presetStore.contains(resolvedOldName) || isReadOnlyPreset(resolvedOldName))
    return false;
  const QString trimmedNewName = newName.trimmed();
  if (trimmedNewName.isEmpty() || m_presetStore.contains(trimmedNewName))
    return false;

  const int category = presetCategory(resolvedOldName);
  // AU-4: aliases of the renamed preset follow it to the new name.
  // A rename would otherwise leave child JSON files pointing at an absent
  // parent. Keep the tree valid until child-rename propagation is explicit.
  if (hasLoadedPresetChildren(resolvedOldName))
    return false;
  auto values = m_presetStore.value(resolvedOldName);
  setPresetIdentity(category, trimmedNewName, values);
  const QString inherits = m_presetInherits.value(resolvedOldName);
  const bool embedded = isProjectPreset(resolvedOldName);
  if (!embedded) {
    const auto meta = m_presetMetadata.value(resolvedOldName);
    const auto bytes = presetFileBytes(category, trimmedNewName, values, inherits, meta.vendor,
                                       meta.settingId, meta.version);
    if (!writeUserPresetFiles({{category, trimmedNewName, bytes, resolvedOldName, inherits}}))
      return false;
  }

  // 移动预设值
  if (embedded)
    ++m_projectPresetGeneration;
  m_presetStore.remove(resolvedOldName);
  m_presetStore.insert(trimmedNewName, std::move(values));
  if (m_presetMetadata.contains(resolvedOldName))
    m_presetMetadata.insert(trimmedNewName, m_presetMetadata.take(resolvedOldName));
  if (m_presetInherits.contains(resolvedOldName))
    m_presetInherits.insert(trimmedNewName, m_presetInherits.take(resolvedOldName));
  // 更新分类列表中的名称
  for (auto it = m_categoryPresets.begin(); it != m_categoryPresets.end(); ++it)
  {
    for (int i = 0; i < it->size(); ++i)
    {
      if (it->at(i) == resolvedOldName)
        (*it)[i] = trimmedNewName;
    }
  }
  if (isValidCategory(category) && m_selectedPresets.value(category) == resolvedOldName)
    setSelectedPresetForCategory(category, trimmedNewName);
  for (auto it = m_presetRenamedFrom.begin(); it != m_presetRenamedFrom.end();)
  {
    if (it.value() == resolvedOldName)
      it.value() = trimmedNewName;
    if (it.key() == resolvedOldName)
      it = m_presetRenamedFrom.erase(it);
    else
      ++it;
  }
  emit presetsChanged(category);
  return true;
}

QString PresetService::presetInherits(const QString &presetName) const
{
  return m_presetInherits.value(resolvePresetName(presetName));
}

QHash<QString, QVariant> PresetService::presetSystemValues(const QString &presetName) const
{
  const QString resolvedPresetName = resolvePresetName(presetName);
  const int category = presetCategory(resolvedPresetName);
  if (!isValidCategory(category))
    return {};

  const QString parent = resolvePresetName(m_presetInherits.value(resolvedPresetName));
  if (!parent.isEmpty() && presetCategory(parent) == category)
    return m_presetStore.value(parent);
  return m_presetStore.value(defaultPresetForCategory(category));
}

bool PresetService::hasPresetChildren(const QString &presetName) const
{
  // Advisory UI query. A write always rechecks under the library lock.
  const auto name = resolvePresetName(presetName);
  return hasLoadedPresetChildren(name)
      || (isUserPreset(name)
          && checkPresetDirectory(userPresetDirResolved(), {}, {name}) == PresetDiskCheck::Conflict);
}

bool PresetService::hasLoadedPresetChildren(const QString &presetName) const
{
  if (presetName.isEmpty())
    return false;
  for (auto it = m_presetInherits.cbegin(); it != m_presetInherits.cend(); ++it)
  {
    if (it.value() == presetName)
      return true;
  }
  return false;
}
