#include "ConfigViewModel.h"
#include "core/services/PresetService.h"

#include <libslic3r/Preset.hpp>

#include <algorithm>

namespace {
using Values = QHash<QString, QVariant>;
const QString countKey = QStringLiteral("extruders_count");

QSet<QString> optionSet(const std::vector<std::string> &keys)
{
  QSet<QString> result;
  result.reserve(keys.size());
  for (const auto &key : keys)
    result.insert(QString::fromStdString(key));
  return result;
}
} // namespace

struct ConfigViewModel::TransferEdit
{
  int category;
  QString tier;
  QString target;
  Values values;
};

bool ConfigViewModel::transferableOption(int category, const QString &key)
{
  // DiffPresetDialog omits profile identity and other non-option metadata
  // (UnsavedChangesDialog.cpp:2490). Keep those rows visible for inspection.
  if (key.endsWith(QLatin1String("_settings_id")) || key == "printer_model" ||
      key == "default_print_profile" || key == "default_filament_profile")
    return false;
  static const auto printer = optionSet(Slic3r::Preset::printer_options());
  static const auto filament = optionSet(Slic3r::Preset::filament_options());
  static const auto print = optionSet(Slic3r::Preset::print_options());
  if (category == PresetService::PrinterCat)
    return key == countKey || printer.contains(key);
  if (category == PresetService::FilamentCat)
    return filament.contains(key);
  return category == PresetService::PrintCat && print.contains(key);
}

bool ConfigViewModel::overlayPrinterOptions(Values &target, Values source, const QStringList &keys)
{
  if (keys.isEmpty())
    return true;
  // Tab::apply_config_from_cache applies the printer count first, followed
  // by just the checked keys. An unchecked count must also be respected
  // when e.g. transferring nozzle diameters of a different vector length.
  const int originalCount = extruderCountFromValues(target);
  const int sourceCount = extruderCountFromValues(source);
  if (originalCount != sourceCount) {
    if (keys.contains(countKey)) {
      if (!resizePrinterExtruders(target, sourceCount))
        return false;
    } else if (!resizePrinterExtruders(source, originalCount))
      return false;
  }
  for (const auto &key : keys)
    if (key != countKey)
      target.insert(key, source.value(key));
  return true;
}

QString ConfigViewModel::planPresetTransfer(const QVariantList &requests, QList<TransferEdit> *edits) const
{
  const QString invalid = tr("预设或选项已发生变化，请重新比较。");
  const QString modified = tr("传输前请先保存或放弃未保存的预设修改。");
  if (!presetService_ || requests.isEmpty())
    return invalid;
  QSet<int> categories;
  for (const auto &request : requests) {
    const auto pair = request.toMap();
    const auto left = pair.value("left").toString();
    const auto right = pair.value("right").toString();
    const auto keys = pair.value("keys").toStringList();
    const int category = presetService_->presetCategory(left);
    if (left.isEmpty() || right.isEmpty() || left == right || keys.isEmpty() ||
        category < 0 || category != presetService_->presetCategory(right) ||
        categories.contains(category) || !presetService_->hasPreset(left) || !presetService_->hasPreset(right))
      return invalid;
    categories.insert(category);
    const QString tier = category == PresetService::PrinterCat ? QStringLiteral("printer")
                         : category == PresetService::FilamentCat ? QStringLiteral("filament")
                                                                  : QStringLiteral("print");
    const bool changing = currentPresetNameForCategory(category) != right;
    if (changing && isPresetDirtyForTier(tier))
      return modified;
    if (changing && category == PresetService::PrinterCat) {
      // Selecting a printer can implicitly switch incompatible dependent
      // presets. Guard these tiers even if the dialog only shows printers.
      if ((isPrintPresetDirty() &&
           !presetService_->isPresetCompatibleWithPrinter(PresetService::PrintCat, currentPrintPreset_, right)) ||
          (isFilamentPresetDirty() &&
           !presetService_->isPresetCompatibleWithPrinter(PresetService::FilamentCat, currentFilamentPreset_, right)))
        return modified;
    }
    const auto source = presetService_->presetValues(left);
    for (const auto &key : keys)
      if (!transferableOption(category, key) || (key != countKey && !source.value(key).isValid()))
        return invalid;
    if (!edits)
      continue;

    Values values = changing ? presetService_->presetValues(right) : editableValuesForTier(tier);
    if (category == PresetService::PrinterCat) {
      if (!overlayPrinterOptions(values, source, keys))
        return tr("无法调整目标打印机的喷头数量。");
    } else {
      for (const auto &key : keys)
        values.insert(key, source.value(key));
    }
    edits->append({category, tier, right, std::move(values)});
  }
  return {};
}

QString ConfigViewModel::presetTransferBlocker(const QVariantList &requests) const
{
  return planPresetTransfer(requests, nullptr);
}

bool ConfigViewModel::transferPresetBatch(const QVariantList &requests)
{
  QList<TransferEdit> edits;
  lastPresetError_ = planPresetTransfer(requests, &edits);
  if (!lastPresetError_.isEmpty()) {
    emit stateChanged();
    return false;
  }
  // Tab::transfer_options selects the destination and edits it in memory.
  // Printer first, so its compatibility updates precede explicit selections.
  std::sort(edits.begin(), edits.end(), [](const auto &a, const auto &b) {
    return a.category > b.category;
  });
  for (auto &edit : edits) {
    if (currentPresetNameForCategory(edit.category) != edit.target)
      setCurrentPresetTierValue(edit.tier, edit.target);
    auto &target = edit.category == PresetService::PrinterCat ? printerPresetValues_
                 : edit.category == PresetService::FilamentCat ? filamentPresetValues_
                                                               : printPresetValues_;
    target = std::move(edit.values);
    if (isPresetDirtyForTier(edit.tier))
      markTierHandEdited(edit.tier);
    else
      clearTierHandEdited(edit.tier);
  }
  mergePresetHierarchy();
  refreshFilamentSlotCompatibility();
  refreshDynamicEnumOptions();
  emit stateChanged();
  emit sliceAffectingConfigChanged();
  return true;
}
