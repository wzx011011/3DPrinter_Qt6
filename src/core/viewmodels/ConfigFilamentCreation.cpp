#include "ConfigViewModel.h"
#include "core/services/PresetService.h"

#include <QCryptographicHash>
#include <QFutureWatcher>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cmath>

namespace {
constexpr int filament = PresetService::FilamentCat;

QString aliasOf(const QString &name)
{
  return name.section(" @", 0, 0).trimmed();
}

QStringList strings(const QVariant &value)
{
  return value.metaType().id() == QMetaType::QString ? QStringList{value.toString()} : value.toStringList();
}

QString typeOf(const PresetService &service, const QString &name)
{
  return strings(service.presetValue(name, "filament_type")).value(0);
}

// CreatePresetsDialog.cpp:1277 groups templates by identity. Distinct IDs
// sharing a public label must remain independently selectable.
QMap<QString, QString> bases(const PresetService &service, const QStringList &names, const QString &type)
{
  QMap<QString, QString> labels;
  QSet<QString> seen;
  for (const auto &name : names) {
    if (typeOf(service, name) != type || (service.isUserPreset(name) && !service.presetInherits(name).isEmpty()))
      continue;
    const auto id = service.presetValue(name, "filament_id").toString();
    if (id.isEmpty() || id == "null" || seen.contains(id))
      continue;
    seen.insert(id);
    const auto label = aliasOf(name);
    auto unique = label;
    for (int i = 2; labels.contains(unique); ++i)
      unique = QString("%1 (%2)").arg(label).arg(i);
    labels.insert(unique, id);
  }
  return labels;
}
} // namespace

void ConfigViewModel::prepareFilamentCreation()
{
  if (filamentIndexReady() || filamentIndexLoading_)
    return;
  filamentIndexLoading_ = true;
  emit filamentIndexChanged();
  using Index = QHash<QString, QString>;
  auto *watcher = new QFutureWatcher<Index>(this);
  connect(watcher, &QFutureWatcher<Index>::finished, this, [this, watcher] {
    const auto identities = watcher->result();
    watcher->deleteLater();
    for (auto it = identities.cbegin(); it != identities.cend(); ++it) {
      systemFilamentIds_.insert(it.value());
      systemFilamentAliases_.insert(aliasOf(it.key()), it.value());
    }
    filamentIndexLoading_ = false;
    emit filamentIndexChanged();
  });
  watcher->setFuture(QtConcurrent::run(&PresetService::loadFilamentIdentities));
}

QStringList ConfigViewModel::filamentCreationTypes() const
{
  QSet<QString> types;
  for (const auto &name : filamentPresetNames()) {
    const auto type = typeOf(*presetService_, name);
    if (!type.isEmpty())
      types.insert(type);
  }
  QStringList result = types.values();
  result.sort();
  return result;
}

QStringList ConfigViewModel::filamentCreationBases(const QString &type) const
{
  return presetService_ ? bases(*presetService_, filamentPresetNames(), type).keys() : QStringList{};
}

QVariantList ConfigViewModel::filamentCreationTemplates(const QString &type, const QString &base) const
{
  if (!presetService_ || type.isEmpty())
    return {};
  const auto names = filamentPresetNames();
  const auto printers = printerPresetNames();
  const auto id = base.isEmpty() ? QString() : bases(*presetService_, names, type).value(base);
  if (!base.isEmpty() && id.isEmpty())
    return {};

  // As in get_filament_presets_by_machine, unrestricted materials can
  // seed any visible printer. Explicit lists apply to the named machines.
  const QSet<QString> visible(printers.cbegin(), printers.cend());
  QHash<QString, QStringList> byPrinter;
  for (const auto &name : names) {
    const auto materialId = presetService_->presetValue(name, "filament_id").toString();
    if (materialId.isEmpty() || materialId == "null" || typeOf(*presetService_, name) != type)
      continue;
    if (!base.isEmpty() && (materialId != id ||
        (presetService_->isUserPreset(name) && !presetService_->presetInherits(name).isEmpty())))
      continue;
    auto compatible = strings(presetService_->presetValue(name, "compatible_printers"));
    compatible.removeAll(QString());
    if (compatible.isEmpty())
      compatible = printers;
    for (const auto &printer : std::as_const(compatible))
      if (visible.contains(printer))
        byPrinter[printer].append(name);
  }

  // CreatePresetsDialog.cpp:1590 puts 0.4 mm first and breaks ties
  // by the smaller nozzle, then name. Use the profile's actual diameter
  // so renamed user printers participate without parsing display text.
  auto ordered = byPrinter.keys();
  QHash<QString, int> microns;
  for (const auto &printer : std::as_const(ordered)) {
    const auto option = presetService_->presetValue(printer, "nozzle_diameter");
    const auto list = option.toList();
    const double mm = list.isEmpty() ? option.toDouble() : list.first().toDouble();
    microns.insert(printer, std::isfinite(mm) && mm > 0 && mm < 100 ? qRound(mm * 1000) : 100000);
  }
  std::sort(ordered.begin(), ordered.end(), [&](const QString &a, const QString &b) {
    const int x = microns.value(a), y = microns.value(b);
    if (x == y)
      return a < b;
    const int dx = std::abs(x - 400), dy = std::abs(y - 400);
    return dx == dy ? x < y : dx < dy;
  });
  QVariantList result;
  for (const auto &printer : std::as_const(ordered))
    result.append(QVariantMap{{"printer", printer}, {"choices", byPrinter.value(printer)}});
  return result;
}

QVariantMap ConfigViewModel::createFilamentPresets(const QString &vendor, const QString &type, const QString &serial,
                                                  const QString &base, const QVariantList &targets,
                                                  bool aliasConfirmed, const QStringList &overwriteNames)
{
  lastPresetError_.clear();
  const auto fail = [this](const QString &error) {
    lastPresetError_ = error;
    emit stateChanged();
    return QVariantMap{{"status", "error"}};
  };
  const auto invalid = tr("请选择与打印机兼容的耗材模板。");
  if (!presetService_ || !filamentIndexReady() || vendor.trimmed().isEmpty() || serial.trimmed().isEmpty()
      || type.isEmpty() || targets.isEmpty() || vendor.contains('@') || serial.contains('@'))
    return fail(invalid);
  const auto label = vendor.trimmed() + " " + (type == "PLA-AERO" ? QString("PLA Aero") : type)
                   + " " + serial.trimmed();

  QHash<QString, QStringList> allowed;
  for (const auto &item : filamentCreationTemplates(type, base)) {
    const auto row = item.toMap();
    allowed.insert(row.value("printer").toString(), row.value("choices").toStringList());
  }

  auto id = systemFilamentAliases_.value(label);
  QSet<QString> used;
  bool aliasExists = false;
  for (const auto &name : presetService_->presetNamesForCategory(filament)) {
    const auto existingId = presetService_->presetValue(name, "filament_id").toString();
    used.insert(existingId);
    if (aliasOf(name) == label) {
      aliasExists = true;
      if (!existingId.isEmpty() && existingId != "null")
        id = existingId;
    }
  }
  if (id.isEmpty()) {
    // Upstream get_filament_id uses P + the first seven hex digits of
    // MD5(name). Salt only actual collisions with another material.
    for (int salt = 0; ; ++salt) {
      const auto seed = label.toUtf8() + (salt ? QByteArray::number(salt) : QByteArray());
      id = "P" + QString::fromLatin1(QCryptographicHash::hash(seed, QCryptographicHash::Md5).toHex().left(7));
      if (!used.contains(id) && !systemFilamentIds_.contains(id))
        break;
    }
  }

  QList<PresetService::PresetSaveRequest> batch;
  QStringList conflicts;
  bool active = false;
  bool inUse = false;
  for (const auto &item : targets) {
    const auto row = item.toMap();
    const auto printer = row.value("printer").toString();
    const auto source = row.value("source").toString();
    if (!allowed.take(printer).contains(source))
      return fail(invalid);
    QString target = label + " @" + printer;
    // Older Qt builds inserted a space after @. Recognize that exact
    // profile as a conflict instead of silently creating a duplicate.
    const auto legacy = label + " @ " + printer;
    if (!presetService_->hasPreset(target) && presetService_->hasPreset(legacy))
      target = legacy;
    const bool replace = presetService_->hasPreset(target);
    if (replace) {
      if (!presetService_->isUserPreset(target) || presetService_->isReadOnlyPreset(target)
          || presetService_->presetCategory(target) != filament)
        return fail(tr("不允许覆盖系统配置。"));
      conflicts.append(target);
      active |= target == currentFilamentPreset_;
      inUse |= filamentSlotPresets_.contains(target);
    }

    // PresetCollection::clone_presets clears inherits. Copy the resolved
    // template and give each machine its own identity and compatibility.
    auto values = presetService_->presetValues(source);
    values["filament_settings_id"] = QStringList{target};
    values["filament_id"] = id;
    values["filament_vendor"] = QStringList{vendor.trimmed()};
    values["filament_type"] = QStringList{type};
    values["compatible_printers"] = QStringList{printer};
    batch.append({filament, target, std::move(values), {}, replace, source});
  }
  if (active && isFilamentPresetDirty())
    return fail(tr("覆盖当前耗材预设前，请先保存或放弃未保存的修改。"));
  if (aliasExists && !aliasConfirmed)
    return {{"status", "alias"}, {"alias", label}};
  if (!conflicts.isEmpty() && conflicts != overwriteNames)
    return {{"status", "overwrite"}, {"names", conflicts}};
  if (!presetService_->savePresetBatch(batch))
    return fail(tr("Failed to save preset '%1' to disk.").arg(label));
  if (active)
    reloadTierValues("filament");
  refreshPresetLists();
  if (active || inUse)
    emit sliceAffectingConfigChanged();
  return {{"status", "created"}};
}
