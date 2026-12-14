#include "ConfigViewModel.h"
#include "core/services/PresetService.h"

#include <algorithm>

QStringList ConfigViewModel::visibleWizardPresets(int category, QStringList names) const
{
  names.removeIf([&](const QString &name) {
    if (presetService_->systemPresetVisible(category, name))
      return false;
    // Keep references from open projects and other material slots reachable.
    return category == PresetService::PrinterCat ? name != currentPrinterPreset_
         : name != currentFilamentPreset_ && !filamentSlotPresets_.contains(name);
  });
  return names;
}

QVariantMap ConfigViewModel::wizardBeginSelection(const QString &entryTier)
{
  wizardEndSelection();
  if (!presetService_)
    return {};
  wizardCatalogue_ = presetService_->createWizardCatalogue(this);
  const auto vendors = wizardCatalogue_->loadedVendorKeys();
  QString active = presetService_->selectedVendor();
  if (!vendors.contains(active))
    active = vendors.value(0);
  QVariantMap variants;
  QStringList filaments;
  // Add/Remove starts from the visible library, including pre-upgrade
  // installations with no saved restriction. First-run starts unselected.
  if (!entryTier.isEmpty() || presetService_->hasWizardSelection(PresetService::PrinterCat)
      || presetService_->hasWizardSelection(PresetService::FilamentCat)) {
    for (const auto &vendor : vendors) {
      for (const auto &item : wizardPrinterPickerGroups(vendor)) {
        const auto group = item.toMap();
        const auto prefix = group.value("model").toString() + QChar(0x1f);
        for (const auto &name : group.value("variants").toStringList())
          if (presetService_->isBuiltinPreset(name) && presetService_->systemPresetVisible(PresetService::PrinterCat, name))
            variants.insert(prefix + name, true);
      }
      for (const auto &name : wizardCatalogue_->materialsForVendor(vendor))
        if (presetService_->isBuiltinPreset(name) && presetService_->systemPresetVisible(PresetService::FilamentCat, name))
          filaments.append(name);
    }
  }
  return {{"vendor", active}, {"variants", variants}, {"filaments", filaments}};
}

bool ConfigViewModel::wizardLoadVendor(const QString &vendor)
{
  return wizardCatalogue_ && wizardCatalogue_->loadVendor(vendor);
}

void ConfigViewModel::wizardEndSelection()
{
  delete wizardCatalogue_;
  wizardCatalogue_ = nullptr;
}

bool ConfigViewModel::wizardApplySelection(const QString &entryTier, int slot, const QString &vendor,
                                           const QStringList &printers, const QStringList &filaments,
                                           const QVariantMap &customPrinter)
{
  const bool printerPage = entryTier.isEmpty() || entryTier == "printer";
  const bool filamentPage = entryTier.isEmpty() || entryTier == "filament";
  const auto fail = [this](const QString &message) {
    lastPresetError_ = message;
    emit stateChanged();
    return false;
  };
  const auto customName = customPrinter.value("name").toString().trimmed();
  const auto invalid = tr("请检查配置向导中选择的预设。");
  if (!wizardCatalogue_ || !presetService_ || (!printerPage && !filamentPage)
      || (printerPage && printers.isEmpty() && customPrinter.isEmpty())
      || (entryTier == "filament" && filaments.isEmpty())
      || (filamentPage && (slot < 0 || slot >= physicalFilamentSlotCount() || isMixedFilamentSlot(slot)))
      || (!customPrinter.isEmpty() && (!entryTier.isEmpty() || customName.isEmpty()
          || wizardCatalogue_->hasPreset(customName))))
    return fail(invalid);

  QHash<int, QSet<QString>> selected;
  if (printerPage)
    selected.insert(PresetService::PrinterCat, QSet<QString>(printers.cbegin(), printers.cend()));
  if (filamentPage && !filaments.isEmpty())
    selected.insert(PresetService::FilamentCat, QSet<QString>(filaments.cbegin(), filaments.cend()));
  for (auto it = selected.cbegin(); it != selected.cend(); ++it)
    for (const auto &name : it.value())
      if (!wizardCatalogue_->isBuiltinPreset(name) || wizardCatalogue_->presetCategory(name) != it.key())
        return fail(invalid);

  // PresetBundle::apply_vendor_config retains valid selections. A system
  // profile that was removed needs a replacement from the enabled set.
  QString printer = currentPrinterPreset_;
  if (!customPrinter.isEmpty())
    printer = customName;
  else if (printerPage && !printers.contains(printer) && presetService_->isBuiltinPreset(printer))
    printer = printers.first();
  const bool switchPrinter = printer != currentPrinterPreset_;
  const QString previousMaterial = filamentPresetForSlot(slot);
  QString material = previousMaterial;
  if (filamentPage && !filaments.isEmpty() && presetService_->isBuiltinPreset(material)) {
    const auto compatible = [&](const QString &name) {
      return wizardCatalogue_->isPresetCompatibleWithPrinter(PresetService::FilamentCat, name, printer);
    };
    // A list edit does not reselect a still-checked active material.
    // With a changed printer, let its compatibility fallback stand if
    // none of the checked materials is usable (PresetBundle.cpp:2084).
    if (!filaments.contains(material) || (switchPrinter && !compatible(material))) {
      const auto it = std::find_if(filaments.cbegin(), filaments.cend(), compatible);
      material = it == filaments.cend() ? QString() : *it;
    }
  }
  if ((switchPrinter && (isPrinterPresetDirty() || isPrintPresetDirty() || isFilamentPresetDirty()))
      || (!material.isEmpty() && material != previousMaterial && isFilamentPresetDirty()))
    return fail(tr("应用配置前请先保存或放弃未保存的预设修改。"));

  lastPresetError_.clear();
  if (!customPrinter.isEmpty() && !wizardCreateCustomPrinterPreset(customName,
          customPrinter.value("values").toMap(), customPrinter.value("bed").toMap()))
    return false;
  presetService_->publishWizardSelection(*wizardCatalogue_, selected);
  if (printerPage) {
    presetService_->setSelectedVendor(vendor);
    presetService_->setSelectedPrinterModel(printer);
    if (switchPrinter)
      setCurrentPrinterPreset(printer);
  }
  if (filamentPage && !filaments.isEmpty() && !material.isEmpty() && material != filamentPresetForSlot(slot)) {
    if (slot == 0)
      setCurrentFilamentPreset(material);
    else
      requestFilamentPresetForSlot(slot, material);
  }
  refreshPresetDerivedState();
  emit stateChanged();
  return true;
}
