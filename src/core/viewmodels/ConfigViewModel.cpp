#include "core/util/UiSettings.h"
#include "core/util/ProjectConfigOverlay.h"
#include "ConfigViewModel.h"
#include "MixedFilamentEditor.h"

#include "core/model/SceneTreeModel.h"
#include "core/viewmodels/EditorViewModel.h"

#include <QColor>
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include <QDataStream>
#include <QIODevice>
#include <QDebug>

#include <algorithm>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMap>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QSettings>
#include <QTranslator>

#include "core/services/OptionToggleRules.h"
#include "core/services/PresetService.h"
#include "core/services/OrcaPresetWriter.h"
#include "core/services/PresetValueTransaction.h"
#include "core/services/LayerHeightEditPolicy.h"
#include "core/services/SliceConfigBuilder.h"
#include "core/services/project/ProjectFilamentColumns.h"
#include "core/services/DynamicEnumCandidates.h"
#include "core/services/MixedFilamentService.h" // v2.5.3 B4 mixed-filament helpers
#include "core/services/PrintHost/PrintHostCapabilities.h" // 5.2 Print Host batch A
#include "core/services/ProjectService.h"
#include "core/model/ConfigOptionModel.h"
#include "core/model/PresetListModel.h"

#include <libslic3r/PrintConfig.hpp>
#include <libslic3r/Preset.hpp>

ConfigViewModel::ConfigViewModel(PresetService *presetService, ProjectService *projectService, QObject *parent)
    : QObject(parent), presetService_(presetService), projectService_(projectService)
{
  connect(this, &ConfigViewModel::stateChanged, this, &ConfigViewModel::presetLabelsChanged);
  printOptions_ = new ConfigOptionModel(this);
  machineOptions_ = new ConfigOptionModel(this);
  filamentOptions_ = new ConfigOptionModel(this);
  printOptions_->loadFromUpstreamSchema();
  machineOptions_->loadMachineSchema();
  filamentOptions_->loadFilamentSchema();
  presetList_ = new PresetListModel(this);
  refreshPresetListModel();

  scopedWritableKeys_ = {
      // Layer
      QStringLiteral("layer_height"),
      QStringLiteral("initial_layer_print_height"),
      QStringLiteral("line_width"),
      QStringLiteral("initial_layer_line_width"),
      // Shell
      QStringLiteral("wall_loops"),
      QStringLiteral("top_shell_layers"),
      QStringLiteral("bottom_shell_layers"),
      QStringLiteral("wall_infill_order"),
      QStringLiteral("infill_wall_overlap"),
      QStringLiteral("top_bottom_infill_wall_overlap"),
      QStringLiteral("outer_wall_line_width"),
      QStringLiteral("inner_wall_line_width"),
      QStringLiteral("wall_sequence"),
      // Infill
      QStringLiteral("sparse_infill_density"),
      QStringLiteral("sparse_infill_pattern"),
      QStringLiteral("infill_direction"),
      // Speed
      QStringLiteral("outer_wall_speed"),
      QStringLiteral("inner_wall_speed"),
      QStringLiteral("sparse_infill_speed"),
      QStringLiteral("top_surface_speed"),
      QStringLiteral("support_speed"),
      QStringLiteral("travel_speed"),
      QStringLiteral("initial_layer_speed"),
      QStringLiteral("bridge_speed"),
      QStringLiteral("internal_bridge_speed"),
      QStringLiteral("initial_layer_infill_speed"),
      QStringLiteral("gap_infill_speed"),
      // Acceleration
      QStringLiteral("outer_wall_acceleration"),
      QStringLiteral("inner_wall_acceleration"),
      QStringLiteral("travel_acceleration"),
      QStringLiteral("default_acceleration"),
      // Temperature
      QStringLiteral("nozzle_temp"),
      QStringLiteral("bed_temp"),
      QStringLiteral("chamber_temperature"),
      QStringLiteral("nozzle_temperature_initial_layer"),
      // Support
      QStringLiteral("enable_support"),
      QStringLiteral("support_type"),
      QStringLiteral("support_density"),
      QStringLiteral("support_on_build_plate_only"),
      QStringLiteral("support_interface_top_layers"),
      QStringLiteral("support_interface_bottom_layers"),
      QStringLiteral("support_speed"),
      QStringLiteral("support_angle"),
      // Adhesion
      QStringLiteral("brim_enable"),
      QStringLiteral("brim_width"),
      QStringLiteral("brim_type"),
      QStringLiteral("skirt_loops"),
      QStringLiteral("skirt_distance"),
      QStringLiteral("adhesion_type"),
      // Retraction
      QStringLiteral("retract_length"),
      QStringLiteral("retract_speed"),
      QStringLiteral("deretraction_speed"),
      QStringLiteral("retract_length_toolchange"),
      QStringLiteral("z_hop"),
      // Cooling
      QStringLiteral("fan_speed"),
      QStringLiteral("min_fan_speed"),
      QStringLiteral("overhang_fan_speed"),
      QStringLiteral("slow_down_layer_time"),
      QStringLiteral("close_fan_the_first_x_layers"),
      // Ironing
      QStringLiteral("ironing_type"),
      QStringLiteral("ironing_speed"),
      // Quality
      QStringLiteral("max_print_speed"),
      QStringLiteral("reduce_crossing_wall"),
      QStringLiteral("only_one_wall_top"),
      QStringLiteral("precise_outer_wall")};

  {
    // Upstream defaults to comSimple when no user_mode is saved. The former
    // per-view 简/全 switch persisted paramsAdvancedMode ("1" showed every
    // row), which maps onto Expert.
    QSettings settings;
    const auto uiSettings = OWzx::uiSettings(); // QML AppSettings store
    if (settings.contains(QStringLiteral("Config/userMode")))
      userMode_ = qBound(0, settings.value(QStringLiteral("Config/userMode")).toInt(), 2);
    else if (uiSettings.contains(QStringLiteral("paramsAdvancedMode")))
      userMode_ = uiSettings.value(QStringLiteral("paramsAdvancedMode")).toString() == QStringLiteral("1") ? 2 : 0;
    developerMode_ = settings.value(QStringLiteral("developerMode"), false).toBool();
  }

  connect(printOptions_, &ConfigOptionModel::optionValueChanged, this, &ConfigViewModel::handleOptionValueChanged);
  if (projectService_) {
    // A deletion or reload can reuse the selected object's row.
    connect(projectService_, &ProjectService::projectChanged, this, [this] {
      if (settingsScope_ != QLatin1String("global"))
        pendingLayerHeight_.reset();
    });
  }
  connect(machineOptions_, &ConfigOptionModel::optionValueChanged, this, &ConfigViewModel::handleOptionValueChanged);
  connect(filamentOptions_, &ConfigOptionModel::optionValueChanged, this, &ConfigViewModel::handleOptionValueChanged);
  // The printer Extruder N page re-runs the rules on that extruder's values.
  connect(machineOptions_, &ConfigOptionModel::activeExtruderChanged, this,
          [this]() { applyToggleRules(buildScopeValues()); });
  // Self-connect BEFORE loadDefault(): loadDefault() emits stateChanged on
  // both of its branches, which recomputes filamentSlotCompatibility_ so the
  // property is non-empty from construction on. The explicit call at the end
  // of the constructor is the second leg of the guarantee — either path
  // alone suffices; the O(n) diff guard makes the duplicate harmless.
  connect(this, &ConfigViewModel::stateChanged, this, &ConfigViewModel::refreshFilamentSlotCompatibility);
  // WP6: the preset store is observable. Queued + coalesced so a mutation
  // batch lands as one refresh on the next event-loop pass and this
  // viewmodel's own bookkeeping (which runs after the service call inside
  // its own mutation functions) is never read mid-flight.
  if (presetService_) {
    // A save can be requested before the queued hierarchy refresh.
    connect(presetService_, &PresetService::presetsChanged, this,
            [this]() { fingerprintSelection_.clear(); });
    connect(presetService_, &PresetService::presetsChanged, this,
            &ConfigViewModel::onPresetsChanged, Qt::QueuedConnection);
  }
  loadDefault();
  refreshFilamentSlotCompatibility();
  refreshDynamicEnumOptions();
}

QObject *ConfigViewModel::printOptions() const { return printOptions_; }
QObject *ConfigViewModel::machineOptions() const { return machineOptions_; }
QObject *ConfigViewModel::filamentOptions() const { return filamentOptions_; }
QObject *ConfigViewModel::presetList() const { return presetList_; }

QString ConfigViewModel::normalizedTier(const QString &tier) const
{
  // Accept both new tier strings ("printer"/"filament"/"print") and legacy aliases
  // ("machine"/"process") so existing callers don't break.
  if (tier == QStringLiteral("printer") || tier == QStringLiteral("machine"))
    return QStringLiteral("printer");
  if (tier == QStringLiteral("filament"))
    return QStringLiteral("filament");
  if (tier == QStringLiteral("print") || tier == QStringLiteral("process"))
    return QStringLiteral("print");
  return QStringLiteral("print");
}

ConfigOptionModel *ConfigViewModel::optionModelForTier(const QString &tier) const
{
  const QString normalized = normalizedTier(tier);
  if (normalized == QStringLiteral("printer"))
    return machineOptions_;
  if (normalized == QStringLiteral("filament"))
    return filamentOptions_;
  return printOptions_;
}

QHash<QString, QVariant> ConfigViewModel::editableValuesForTier(const QString &tier) const
{
  const QString normalized = normalizedTier(tier);
  if (normalized == QStringLiteral("printer"))
    return printerPresetValues_;
  if (normalized == QStringLiteral("filament"))
    return filamentPresetValues_;
  return printPresetValues_;
}

int ConfigViewModel::extruderCountFromValues(const QHash<QString, QVariant> &values)
{
  const QVariant &v = values.value(QStringLiteral("nozzle_diameter"));
  if (v.userType() == QMetaType::QVariantList)
    return qMax(1, int(v.toList().size()));
  if (v.userType() == QMetaType::QStringList)
    return qMax(1, int(v.toStringList().size()));
  return 1;
}

QHash<QString, QVariant> ConfigViewModel::referenceValuesForTier(const QString &tier) const
{
  return persistedComparisonValuesForTier(tier);
}

QHash<QString, QVariant> ConfigViewModel::selectedPresetValuesForTier(const QString &tier) const
{
  if (!presetService_)
    return {};

  const QString normalized = normalizedTier(tier);
  if (normalized == QStringLiteral("printer"))
    return presetService_->presetValues(currentPrinterPreset_);
  if (normalized == QStringLiteral("filament"))
    return presetService_->presetValues(currentFilamentPreset_);
  return presetService_->presetValues(currentPrintPreset_);
}

QHash<QString, QVariant> ConfigViewModel::persistedEffectiveValuesForTier(const QString &tier) const
{
  const QString normalized = normalizedTier(tier);
  QHash<QString, QVariant> values;

  if (printOptions_)
    values = printOptions_->defaultValuesByKey();

  if (normalized == QStringLiteral("printer"))
  {
    const auto printerValues = selectedPresetValuesForTier(QStringLiteral("printer"));
    for (auto it = printerValues.cbegin(); it != printerValues.cend(); ++it)
      values.insert(it.key(), it.value());
    values.insert(QStringLiteral("extruders_count"), extruderCountFromValues(values));
    return values;
  }

  values = persistedEffectiveValuesForTier(QStringLiteral("printer"));
  if (normalized == QStringLiteral("filament"))
  {
    const auto filamentValues = selectedPresetValuesForTier(QStringLiteral("filament"));
    for (auto it = filamentValues.cbegin(); it != filamentValues.cend(); ++it)
      values.insert(it.key(), it.value());
    return values;
  }

  values = persistedEffectiveValuesForTier(QStringLiteral("filament"));
  const auto printValues = selectedPresetValuesForTier(QStringLiteral("print"));
  for (auto it = printValues.cbegin(); it != printValues.cend(); ++it)
    values.insert(it.key(), it.value());
  return values;
}

QHash<QString, QVariant> ConfigViewModel::persistedComparisonValuesForTier(const QString &tier) const
{
  const QString normalized = normalizedTier(tier);
  if (normalized == QStringLiteral("printer"))
    return persistedEffectiveValuesForTier(QStringLiteral("printer"));

  if (normalized == QStringLiteral("filament"))
  {
    QHash<QString, QVariant> values = effectivePresetValuesForTier(QStringLiteral("printer"));
    const auto filamentValues = selectedPresetValuesForTier(QStringLiteral("filament"));
    for (auto it = filamentValues.cbegin(); it != filamentValues.cend(); ++it)
      values.insert(it.key(), it.value());
    return values;
  }

  QHash<QString, QVariant> values = effectivePresetValuesForTier(QStringLiteral("filament"));
  const auto printValues = selectedPresetValuesForTier(QStringLiteral("print"));
  for (auto it = printValues.cbegin(); it != printValues.cend(); ++it)
    values.insert(it.key(), it.value());
  return values;
}

QHash<QString, QVariant> ConfigViewModel::effectivePresetValuesForTier(const QString &tier) const
{
  const QString normalized = normalizedTier(tier);
  QHash<QString, QVariant> values;

  if (printOptions_)
    values = printOptions_->defaultValuesByKey();

  if (normalized == QStringLiteral("printer"))
  {
    for (auto it = printerPresetValues_.cbegin(); it != printerPresetValues_.cend(); ++it)
      values.insert(it.key(), it.value());
    values.insert(QStringLiteral("extruders_count"), extruderCountFromValues(values));
    return values;
  }

  values = effectivePresetValuesForTier(QStringLiteral("printer"));
  if (normalized == QStringLiteral("filament"))
  {
    for (auto it = filamentPresetValues_.cbegin(); it != filamentPresetValues_.cend(); ++it)
      values.insert(it.key(), it.value());
    return values;
  }

  values = effectivePresetValuesForTier(QStringLiteral("filament"));
  for (auto it = printPresetValues_.cbegin(); it != printPresetValues_.cend(); ++it)
    values.insert(it.key(), it.value());
  return values;
}

void ConfigViewModel::reloadTierValues(const QString &tier)
{
  if (!presetService_)
    return;
  const QString normalized = normalizedTier(tier);
  if (normalized == QStringLiteral("printer"))
    printerPresetValues_ = presetService_->presetValues(currentPrinterPreset_);
  else if (normalized == QStringLiteral("filament"))
    filamentPresetValues_ = presetService_->presetValues(currentFilamentPreset_);
  else
    printPresetValues_ = presetService_->presetValues(currentPrintPreset_);
}

void ConfigViewModel::markTierHandEdited(const QString &tier)
{
  handEditedTiers_.insert(normalizedTier(tier));
}

void ConfigViewModel::clearTierHandEdited(const QString &tier)
{
  handEditedTiers_.remove(normalizedTier(tier));
}

void ConfigViewModel::onPresetsChanged(int category)
{
  pendingPresetCategories_.insert(category);
  if (presetRefreshScheduled_)
    return;
  presetRefreshScheduled_ = true;
  QMetaObject::invokeMethod(this, &ConfigViewModel::processPendingPresetChanges,
                            Qt::QueuedConnection);
}

void ConfigViewModel::processPendingPresetChanges()
{
  presetRefreshScheduled_ = false;
  const QSet<int> pending = pendingPresetCategories_;
  pendingPresetCategories_.clear();

  // External direct writes (e.g. the SEMM merge or diff transfer)
  // change the stored preset under the
  // current selection. When that tier carries no dirty hand edits, re-read
  // the stored mapping so the UI and the slice pipeline see the new values
  // on the next event loop (upstream wizard save_preset ends with
  // update_presets_from_to reloading the tabs, CalibrationWizard.cpp:328).
  // A dirty tier keeps its in-memory edits: the user's unsaved work is never
  // overwritten by a background reload.
  for (const int category : pending)
  {
    const QString tier = category == PresetService::PrinterCat ? QStringLiteral("printer")
                         : category == PresetService::FilamentCat ? QStringLiteral("filament")
                                                                  : QStringLiteral("print");
    if (!tierHasHandEdits(tier))
    {
      // Calibration updates the active editor synchronously. A save to a
      // different filament may likewise leave this tier completely unchanged.
      if (category == PresetService::FilamentCat && filamentPresetValues_ == selectedPresetValuesForTier(tier))
        continue;
      reloadTierValues(tier);
      clearTierHandEdited(tier);
      mergePresetHierarchy();
    }
  }

  refreshPresetDerivedState();
  emit embeddedPresetsChanged();
}

void ConfigViewModel::refreshPresetDerivedState()
{
  // The service store changed: drop the per-preset filament-type cache,
  // rebuild the preset list model and recompute the runtime dropdown
  // candidates. setDynamicEnumOptions' diff guard keeps this silent when the
  // candidates did not actually move.
  filamentTypeByPreset_.clear();
  refreshPresetListModel();
  refreshDynamicEnumOptions();
}

void ConfigViewModel::setCurrentPresetTierValue(const QString &tier, const QString &presetName)
{
  const QString normalized = normalizedTier(tier);
  if (normalized == QStringLiteral("printer"))
  {
    if (presetService_ && !presetService_->setSelectedPresetForCategory(PresetService::PrinterCat, presetName))
      return;
    currentPrinterPreset_ = presetName;
    if (presetService_) {
      // PresetBundle::update_compatible matches each physical filament by
      // its own material. Mixed slots reference these slots by index.
      const int physicalSlots = physicalFilamentSlotCount();
      for (int slot = 0; slot < physicalSlots; ++slot) {
        const QString previous = filamentPresetForSlot(slot);
        if (presetService_->isPresetCompatibleWithPrinter(PresetService::FilamentCat,
                                                          previous, currentPrinterPreset_))
          continue;
        const QString replacement = presetService_->compatibleFilamentForSlot(
            currentPrinterPreset_, previous, slot);
        if (replacement.isEmpty())
          continue;
        if (slot == 0) {
          currentFilamentPreset_ = replacement;
          presetService_->setSelectedPresetForCategory(PresetService::FilamentCat, replacement);
          reloadTierValues(QStringLiteral("filament"));
          clearTierHandEdited(QStringLiteral("filament"));
        } else {
          filamentSlotPresets_[slot - 1] = replacement;
          if (slot <= additionalFilamentEdits_.size())
            additionalFilamentEdits_[slot - 1].clear();
        }
        refreshDependentMixes(slot);
      }

      if (!presetService_->isPresetCompatibleWithPrinter(PresetService::PrintCat,
                                                         currentPrintPreset_,
                                                         currentPrinterPreset_)) {
        const QString compatiblePrint =
            presetService_->findCompatiblePresetForCategory(PresetService::PrintCat,
                                                            currentPrinterPreset_);
        QString nextPrint = compatiblePrint;
        if (nextPrint.isEmpty())
          nextPrint = presetService_->defaultPresetForCategory(PresetService::PrintCat);
        if (!nextPrint.isEmpty() && nextPrint != currentPrintPreset_) {
          currentPrintPreset_ = nextPrint;
          currentPreset_ = nextPrint;
          presetService_->setSelectedPresetForCategory(PresetService::PrintCat, nextPrint);
          reloadTierValues(QStringLiteral("print"));
          clearTierHandEdited(QStringLiteral("print"));
        }
      }
    }
    reloadTierValues(QStringLiteral("printer"));
    clearTierHandEdited(QStringLiteral("printer"));
    refreshDynamicEnumOptions();
    return;
  }

  if (normalized == QStringLiteral("filament"))
  {
    if (presetService_ && !presetService_->setSelectedPresetForCategory(PresetService::FilamentCat, presetName))
      return;
    currentFilamentPreset_ = presetName;
    reloadTierValues(QStringLiteral("filament"));
    clearTierHandEdited(QStringLiteral("filament"));
    refreshDependentMixes(0);
    return;
  }

  if (presetService_ && !presetService_->setSelectedPresetForCategory(PresetService::PrintCat, presetName))
    return;
  currentPrintPreset_ = presetName;
  currentPreset_ = presetName;
  reloadTierValues(QStringLiteral("print"));
  clearTierHandEdited(QStringLiteral("print"));
}

void ConfigViewModel::updateMergedPresetValues()
{
  globalOptionValues_ = effectivePresetValuesForTier(QStringLiteral("print"));

  valueSources_.clear();
  const auto defaults = printOptions_ ? printOptions_->defaultValuesByKey() : QHash<QString, QVariant>{};
  for (auto it = globalOptionValues_.cbegin(); it != globalOptionValues_.cend(); ++it)
    valueSources_.insert(it.key(), QStringLiteral("default"));

  for (auto it = printerPresetValues_.cbegin(); it != printerPresetValues_.cend(); ++it)
    valueSources_.insert(it.key(), QStringLiteral("printer"));
  for (auto it = filamentPresetValues_.cbegin(); it != filamentPresetValues_.cend(); ++it)
    valueSources_.insert(it.key(), QStringLiteral("filament"));
  for (auto it = printPresetValues_.cbegin(); it != printPresetValues_.cend(); ++it)
    valueSources_.insert(it.key(), QStringLiteral("print"));

  for (auto it = defaults.cbegin(); it != defaults.cend(); ++it)
  {
    if (!globalOptionValues_.contains(it.key()))
      globalOptionValues_.insert(it.key(), it.value());
    if (!valueSources_.contains(it.key()))
      valueSources_.insert(it.key(), QStringLiteral("default"));
  }

  // PresetBundle::full_fff_config writes active names after merging all
  // tiers. A loaded project's old IDs or the schema's empty defaults must
  // never shadow the live selection passed to the slice worker.
  globalOptionValues_.insert(QStringLiteral("printer_settings_id"), currentPrinterPreset_);
  globalOptionValues_.insert(QStringLiteral("print_settings_id"), currentPrintPreset_);
  valueSources_.insert(QStringLiteral("printer_settings_id"), QStringLiteral("printer"));
  valueSources_.insert(QStringLiteral("print_settings_id"), QStringLiteral("print"));

  if (globalOptionValues_.contains(QStringLiteral("wall_loops")))
    wallCount_ = globalOptionValues_.value(QStringLiteral("wall_loops")).toInt();

  pushValueSourcesToModels();
}

void ConfigViewModel::pushValueSourcesToModels()
{
  // Mirror valueSources_ into the three option models so delegates can read
  // the per-key source as the valueSource role (replaces the per-row
  // valueSourceForKey Q_INVOKABLE reachback). The model-side diff keeps this
  // silent when nothing changed.
  if (printOptions_)
    printOptions_->setValueSources(valueSources_);
  if (machineOptions_)
    machineOptions_->setValueSources(valueSources_);
  if (filamentOptions_)
    filamentOptions_->setValueSources(valueSources_);
}

void ConfigViewModel::refreshFilamentSlotCompatibility()
{
  // Length = 1 + filamentSlotPresets_.size(); item i mirrors
  // isFilamentCompatibleForSlot(i) exactly — including the fallback semantics
  // of filamentPresetForSlot (slot 0 and out-of-range slots resolve to
  // currentFilamentPreset_).
  QList<int> next;
  QStringList messages;
  const int count = filamentSlotCount();
  next.reserve(count);
  messages.reserve(count);
  for (int slot = 0; slot < count; ++slot) {
    const auto message = presetService_ ? presetService_->presetCompatibilityMessage(
        PresetService::FilamentCat, filamentPresetForSlot(slot), currentPrinterPreset_) : QString{};
    messages.append(message);
    next.append(message.isEmpty() ? 1 : 0);
  }

  if (messages == filamentSlotCompatibilityMessages_)
    return;
  filamentSlotCompatibilityMessages_ = messages;
  filamentSlotCompatibility_ = next;
  emit filamentSlotCompatibilityChanged();
}

void ConfigViewModel::refreshOptionModelReferences()
{
  if (printOptions_) {
    printOptions_->setReferenceValues(referenceValuesForTier(QStringLiteral("print")));
    printOptions_->applyValues(buildScopeValues());
  }
  if (filamentOptions_) {
    filamentOptions_->setReferenceValues(referenceValuesForTier(QStringLiteral("filament")));
    filamentOptions_->applyValues(buildScopeValues());
  }
  if (machineOptions_) {
    machineOptions_->setReferenceValues(referenceValuesForTier(QStringLiteral("printer")));
    machineOptions_->applyValues(buildScopeValues());
  }
}

// Only prompt for tiers that the machine change will replace. Discard is
// provisional until all prompts have been accepted. Cancelling a later
// prompt therefore leaves earlier edits available without a second copy.
QString ConfigViewModel::nextPrinterSwitchTier(const QString &target, const QString &after) const
{
  if (after.isEmpty() && isPrinterPresetDirty())
    return QStringLiteral("printer");
  if (!presetService_ || after == QLatin1String("print"))
    return {};
  if (after != QLatin1String("filament") && isFilamentPresetDirty()
      && !presetService_->isPresetCompatibleWithPrinter(PresetService::FilamentCat,
                                                         currentFilamentPreset_, target))
    return QStringLiteral("filament");
  if (isPrintPresetDirty()
      && !presetService_->isPresetCompatibleWithPrinter(PresetService::PrintCat,
                                                         currentPrintPreset_, target))
    return QStringLiteral("print");
  return {};
}

bool ConfigViewModel::queuePendingAction(const QString &action, const QString &target)
{
  QString tier = normalizedTier(activePresetTier_);
  if (action == QLatin1String("switch-printer-preset"))
    tier = nextPrinterSwitchTier(target, {});
  else if (action == QLatin1String("switch-filament-preset"))
    tier = QStringLiteral("filament");
  else if (action == QLatin1String("switch-print-preset")
           || action.startsWith(QLatin1String("scope-")))
    tier = QStringLiteral("print");

  if (tier.isEmpty() || !isPresetDirtyForTier(tier)) {
    pendingUnsavedAction_.clear();
    pendingUnsavedTarget_.clear();
    pendingUnsavedTier_.clear();
    return true;
  }

  pendingUnsavedAction_ = action;
  pendingUnsavedTarget_ = target;
  pendingUnsavedTier_ = tier;
  activePresetTier_ = tier;
  emit stateChanged();
  emit pendingUnsavedChangesRequested();
  return false;
}

void ConfigViewModel::clearPendingAction()
{
  if (pendingUnsavedAction_.isEmpty() && pendingUnsavedTarget_.isEmpty()
      && pendingUnsavedTier_.isEmpty())
    return;
  pendingUnsavedAction_.clear();
  pendingUnsavedTarget_.clear();
  pendingUnsavedTier_.clear();
  emit stateChanged();
  emit pendingActionCleared();
}

bool ConfigViewModel::applyPendingAction()
{
  if (pendingUnsavedAction_.isEmpty())
    return true;

  const QString action = pendingUnsavedAction_;
  const QString target = pendingUnsavedTarget_;
  if (action == QLatin1String("switch-printer-preset")) {
    const auto next = nextPrinterSwitchTier(target, pendingUnsavedTier_);
    if (!next.isEmpty()) {
      pendingUnsavedTier_ = next;
      activePresetTier_ = next;
      emit stateChanged();
      // The previous modal still owns beginUnsavedDialog during onAccepted.
      QMetaObject::invokeMethod(this, [this, target, next] {
        if (pendingUnsavedAction_ == QLatin1String("switch-printer-preset")
            && pendingUnsavedTarget_ == target && pendingUnsavedTier_ == next)
          emit pendingUnsavedChangesRequested();
      }, Qt::QueuedConnection);
      return true;
    }
  }
  pendingUnsavedAction_.clear();
  pendingUnsavedTarget_.clear();
  pendingUnsavedTier_.clear();
  emit stateChanged();
  emit pendingActionApplied(action, target);

  if (action == QStringLiteral("switch-print-preset")) {
    setCurrentPrintPreset(target);
    return true;
  }
  if (action == QStringLiteral("switch-filament-preset")) {
    setCurrentFilamentPreset(target);
    return true;
  }
  if (action == QStringLiteral("switch-printer-preset")) {
    setCurrentPrinterPreset(target);
    return true;
  }
  if (action == QStringLiteral("scope-global")) {
    activateGlobalScope();
    return true;
  }
  if (action == QStringLiteral("scope-plate")) {
    activatePlateScope(target.toInt());
    return true;
  }
  if (action.startsWith(QStringLiteral("scope-object:"))) {
    const QStringList parts = action.split(QLatin1Char(':'));
    if (parts.size() == 5)
      activateObjectScope(parts[1], parts[2], parts[3].toInt(), parts[4].toInt());
    return true;
  }
  return true;
}

void ConfigViewModel::setActivePresetTier(const QString &tier)
{
  const QString normalized = normalizedTier(tier);
  if (activePresetTier_ == normalized)
    return;
  activePresetTier_ = normalized;
  refreshOptionModelReferences();
  emit stateChanged();
}

QStringList ConfigViewModel::presetNames() const
{
  return presetService_ ? presetService_->presetNames() : QStringList{};
}

QString ConfigViewModel::currentPreset() const
{
  return currentPreset_;
}

double ConfigViewModel::layerHeight() const
{
  return printOptions_->optionValueForKey(QStringLiteral("layer_height")).toDouble();
}

void ConfigViewModel::loadDefault()
{
  if (presetService_) {
    currentPrinterPreset_ = presetService_->selectedPresetForCategory(PresetService::PrinterCat);
    currentFilamentPreset_ = presetService_->selectedPresetForCategory(PresetService::FilamentCat);
    currentPrintPreset_ = presetService_->selectedPresetForCategory(PresetService::PrintCat);
    currentPreset_ = currentPrintPreset_;
    printerPresetValues_ = presetService_->presetValues(currentPrinterPreset_);
    filamentPresetValues_ = presetService_->presetValues(currentFilamentPreset_);
    printPresetValues_ = presetService_->presetValues(currentPrintPreset_);
  }
  handEditedTiers_.clear();
  printSpeed_ = 300;
  supportEnabled_ = false;
  infillDensity_ = 15;
  nozzleTemp_ = 220;
  bedTemp_ = 65;
  wallCount_ = 3;
  topLayers_ = 4;
  bottomLayers_ = 4;
  enableBrim_ = false;

  // Reset to global scope
  settingsScope_ = QStringLiteral("global");
  settingsTargetObjectIndex_ = -1;
  settingsTargetVolumeIndex_ = -1;
  settingsTargetPlateIndex_ = -1;

  // Reset model values to original defaults, then snapshot global values
  if (printOptions_)
    printOptions_->resetToDefaults();
  globalOptionValues_ = printOptions_ ? printOptions_->valuesByKey() : QHash<QString, QVariant>{};
  if (presetService_) {
    mergePresetHierarchy();
    emit stateChanged();
    return;
  }
  applyScopeValues();
  emit stateChanged();
}

void ConfigViewModel::setCurrentPreset(const QString &presetName)
{
  if (!presetService_)
  {
    currentPreset_ = presetName;
    emit stateChanged();
    emit sliceAffectingConfigChanged();
    return;
  }

  if (presetService_->presetCategory(presetName) != PresetService::PrintCat)
    return;
  if (!presetService_->setSelectedPresetForCategory(PresetService::PrintCat, presetName))
    return;

  setCurrentPresetTierValue(QStringLiteral("print"), presetName);
  settingsScope_ = QStringLiteral("global");
  settingsTargetObjectIndex_ = -1;
  settingsTargetVolumeIndex_ = -1;
  mergePresetHierarchy();
  emit stateChanged();
  emit sliceAffectingConfigChanged();
}

// v2.4 IO: preset bundle import/export.
bool ConfigViewModel::exportBundle(const QString &filePath) const
{
    if (!presetService_) return false;
    return presetService_->exportBundle(filePath);
}

bool ConfigViewModel::importBundle(const QString &filePath)
{
    if (!presetService_) return false;
    const bool ok = presetService_->importBundle(filePath);
    if (ok) {
      refreshPresetDerivedState();
      emit stateChanged();
    }
    return ok;
}

// v5.16 (PSET2-04): per-preset upstream-shape JSON bundle proxies.
bool ConfigViewModel::exportOrcaBundle(const QString &path, const QStringList &selectedNames)
{
    if (orcaExportActive_ || !presetService_ || path.trimmed().isEmpty() || selectedNames.isEmpty())
        return false;
    auto snapshot = presetService_->orcaExportSnapshot(selectedNames);
    if (snapshot.isEmpty())
        return false;

    orcaExportActive_ = true;
    auto *watcher = new QFutureWatcher<int>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        watcher->deleteLater();
        orcaExportActive_ = false;
        emit orcaBundleExported(watcher->result());
    });
    watcher->setFuture(QtConcurrent::run([path, presets = std::move(snapshot)] {
        return OWzx::writeOrcaPresetBundle(path, presets) ? int(presets.size()) : -1;
    }));
    return true;
}

int ConfigViewModel::exportBundleIni(const QString &dirPath) const
{
    return presetService_ ? presetService_->exportBundleIni(dirPath) : -1;
}

int ConfigViewModel::exportBundleIni(const QString &dirPath, const QStringList &presetNames) const
{
    return presetService_ ? presetService_->exportBundleIni(dirPath, presetNames) : -1;
}

int ConfigViewModel::importBundleIni(const QString &dirPath)
{
    if (!presetService_) return -1;
    const int imported = presetService_->importBundleIni(dirPath);
    if (imported > 0) {
      refreshPresetDerivedState();
      emit stateChanged();
    }
    return imported;
}

void ConfigViewModel::refreshPresetListModel()
{
  // v5.16 (PSET2-05): pass the active printer so the model can compute the
  // per-preset compatibility used for the in-list graying.
  if (presetList_ && presetService_)
    presetList_->refreshFromService(presetService_, currentPrinterPreset_);
}

bool ConfigViewModel::saveCurrentPreset()
{
  return savePresetForTier(activePresetTier_);
}

bool ConfigViewModel::savePresetForTier(const QString &tierName)
{
  if (!presetService_)
    return false;

  const QString tier = normalizedTier(tierName);
  QString targetPreset;
  if (tier == QStringLiteral("printer")) {
    targetPreset = currentPrinterPreset_;
  } else if (tier == QStringLiteral("filament")) {
    targetPreset = currentFilamentPreset_;
  } else {
    targetPreset = currentPrintPreset_.isEmpty() ? currentPreset_ : currentPrintPreset_;
  }

  if (targetPreset.isEmpty())
    return false;

  const QHash<QString, QVariant> tierValues = editableValuesForTier(tier);

  if (!presetService_->savePresetValues(targetPreset, tierValues))
    return false;

  if (tier == QStringLiteral("printer"))
    printerPresetValues_ = tierValues;
  else if (tier == QStringLiteral("filament"))
    filamentPresetValues_ = tierValues;
  else
    printPresetValues_ = tierValues;
  clearTierHandEdited(tier);
  updateMergedPresetValues();
  applyScopeValues();
  emit stateChanged();
  return true;
}

bool ConfigViewModel::requestSavePresetForTier(const QString &tierName)
{
  const QString tier = normalizedTier(tierName);
  activePresetTier_ = tier;
  const QString currentPresetName =
      tier == QStringLiteral("printer") ? currentPrinterPreset_ :
      tier == QStringLiteral("filament") ? currentFilamentPreset_ :
      (currentPrintPreset_.isEmpty() ? currentPreset_ : currentPrintPreset_);
  if (presetService_ && presetService_->isReadOnlyPreset(currentPresetName)) {
    emit stateChanged();
    emit saveAsRequired();
    return false;
  }

  if (!savePresetForTier(tier))
    return false;
  return applyPendingAction();
}

int ConfigViewModel::filamentSlotCount() const
{
  return filamentSlotPresets_.size() + 1;
}

bool ConfigViewModel::setFilamentColourForSlot(int slot, const QString &colour)
{
  // C6 (review 2026-11-03): upstream writes project_config.filament_colour[idx]
  // and re-runs the flush-volume calculation (PresetComboBoxes.cpp:267-290,
  // Plater.cpp EVT_FILAMENT_COLOR_CHANGED). The former implementation wrote
  // default_filament_colour into the slot's preset FILE (recolouring every
  // slot and project sharing that preset) or derived a "(modified)" preset,
  // which failed for the second slot on the same system preset.
  if (slot < 0 || slot >= filamentSlotCount() || isMixedFilamentSlot(slot)
      || !QColor::isValidColorName(colour))
    return false;
  const QString normalized = QColor(colour).name(QColor::HexRgb).toUpper();
  while (filamentSlotColours_.size() <= slot)
    filamentSlotColours_.append(QString());
  if (filamentSlotColours_.at(slot) == normalized)
    return true;
  filamentSlotColours_[slot] = normalized;
  refreshDependentMixes(slot);
  // Upstream refreshes the dynamic filament list on colour changes
  // (Plater.cpp:21593-21601): the dropdown chips carry the slot colour.
  refreshDynamicEnumOptions();
  emit stateChanged();
  // The colour lands in the G-code header/preview and the flush matrix.
  emit sliceAffectingConfigChanged();
  return true;
}

namespace
{
// "<model> (<d> nozzle)" -> "<model>": the fallback grouping for presets
// without printer_model (user presets created from scratch).
QString printerNameBase(const QString &name)
{
  static const QRegularExpression re(QStringLiteral("^(.*) \\([^()]* nozzle\\)$"));
  const auto m = re.match(name);
  return m.hasMatch() ? m.captured(1) : name;
}
QString firstValueText(const QVariant &v)
{
  if (v.userType() == QMetaType::QStringList)
  {
    const QStringList l = v.toStringList();
    return l.isEmpty() ? QString() : l.first();
  }
  if (v.userType() == QMetaType::QVariantList)
  {
    const QVariantList l = v.toList();
    return l.isEmpty() ? QString() : l.first().toString();
  }
  return v.toString();
}
} // namespace

QStringList ConfigViewModel::printerVariantPresets() const
{
  QStringList out;
  if (currentPrinterPreset_.isEmpty())
    return out;
  const QString model = presetService_
      ? firstValueText(presetService_->presetValue(currentPrinterPreset_, QStringLiteral("printer_model")))
      : QString();
  const QString base = printerNameBase(currentPrinterPreset_);
  for (const QString &name : printerPresetNames())
  {
    const QString otherModel = presetService_
        ? firstValueText(presetService_->presetValue(name, QStringLiteral("printer_model")))
        : QString();
    const bool sameModel = !model.isEmpty() ? otherModel == model
                                            : printerNameBase(name) == base;
    if (sameModel)
      out.append(name);
  }
  if (!out.contains(currentPrinterPreset_))
    out.prepend(currentPrinterPreset_);
  return out;
}

QStringList ConfigViewModel::printerVariantLabels() const
{
  static const QRegularExpression re(QStringLiteral("\\(([^()]*) nozzle\\)$"));
  QStringList labels;
  for (const QString &name : printerVariantPresets())
  {
    QString label = presetService_
        ? firstValueText(presetService_->presetValue(name, QStringLiteral("nozzle_diameter")))
        : QString();
    if (label.isEmpty())
    {
      const auto m = re.match(name);
      label = m.hasMatch() ? m.captured(1) : QStringLiteral("0.4");
    }
    labels.append(label);
  }
  return labels;
}

QString ConfigViewModel::nozzleTypeLabel() const
{
  if (!presetService_ || currentPrinterPreset_.isEmpty())
    return QString();
  const QString v = firstValueText(presetService_->presetValue(currentPrinterPreset_,
                                                               QStringLiteral("nozzle_type")));
  // Upstream NozzleType enum (PrintConfig.cpp) with the zh terms of
  // OrcaSlicer_zh_CN.po; unknown values pass through.
  if (v == QLatin1String("brass")) return tr("黄铜");
  if (v == QLatin1String("hardened_steel") || v == QLatin1String("hardened")) return tr("硬化钢");
  if (v == QLatin1String("stainless_steel") || v == QLatin1String("steel")) return tr("不锈钢");
  if (v == QLatin1String("tungsten_carbide")) return tr("碳化钨");
  if (v == QLatin1String("undefine")) return tr("未定义");
  if (v == QLatin1String("bi_metal")) return tr("双金属");
  return v;
}

QString ConfigViewModel::filamentColourForSlot(int slot) const
{
  if (slot >= 0 && slot < filamentSlotColours_.size() && !filamentSlotColours_.at(slot).isEmpty())
    return filamentSlotColours_.at(slot);
  if (presetService_)
  {
    const QString preset = filamentPresetForSlot(slot);
    if (!preset.isEmpty())
      return presetService_->filamentColourForPreset(preset);
  }
  return QStringLiteral("#F2754E");
}

QStringList ConfigViewModel::slotFilamentPresetNames() const
{
  QStringList names;
  const int count = filamentSlotCount();
  names.reserve(count);
  for (int slot = 0; slot < count; ++slot)
    names.append(filamentPresetForSlot(slot));
  return names;
}

OWzx::CalibrationMaterial ConfigViewModel::calibrationMaterial(const QString &name) const
{
  if (!presetService_ || name.isEmpty() || presetService_->presetCategory(name) != PresetService::FilamentCat)
    return {};

  OWzx::CalibrationMaterial result;
  result.name = name;
  result.colour = presetService_->filamentColourForPreset(name);
  result.filament = name == currentFilamentPreset_ ? filamentPresetValues_ : presetService_->presetValues(name);
  // Rebuild from the printer tier so omitted keys cannot inherit from another filament.
  result.merged = effectivePresetValuesForTier(QStringLiteral("printer"));
  result.merged.insert(result.filament);
  result.merged.insert(printPresetValues_);
  result.merged.insert(QStringLiteral("printer_settings_id"), currentPrinterPreset_);
  result.merged.insert(QStringLiteral("print_settings_id"), currentPrintPreset_);
  result.merged.insert(QStringLiteral("filament_settings_id"), QStringList{name});
  return result;
}

bool ConfigViewModel::saveCalibrationFields(
    const QString &presetName, const QStringList &keys,
    const std::function<bool(QHash<QString, QVariant> &)> &update)
{
  if (!presetService_ || presetName.isEmpty() || keys.isEmpty() || !update || applyingPresetBatch_)
    return false;

  const auto original = presetService_->presetValues(presetName);
  auto stored = original;
  if (!update(stored))
    return false;
  const bool primary = presetName == currentFilamentPreset_;
  auto live = primary ? filamentPresetValues_ : original;
  const auto base = live;
  if (primary && !update(live))
    return false;

  // Project columns take precedence over the stored preset at slice time.
  // Patch each existing override against its own original nozzle layout.
  auto staged = additionalFilamentEdits_;
  bool sliceChanged = false;
  for (int i = 0; i < staged.size() && i + 1 < filamentSlotCount(); ++i) {
    if (filamentPresetForSlot(i + 1) != presetName || staged.at(i).isEmpty())
      continue;
    auto slot = base;
    slot.insert(staged.at(i));
    if (!update(slot))
      return false;
    for (const auto &key : keys) {
      if (!staged.at(i).contains(key))
        continue;
      const auto value = slot.value(key);
      const auto inherited = (primary ? live : stored).value(key);
      // A single 3MF column may be wrapped in a list while its preset
      // stores a scalar. Do not leave an override masking future edits.
      const auto columns = value.toList();
      if (value == inherited || (columns.size() == 1 && columns.first() == inherited))
        staged[i].remove(key);
      else
        staged[i].insert(key, value);
      sliceChanged = true;
    }
  }

  QScopedValueRollback<bool> batch(applyingPresetBatch_, true);
  if (!presetService_->savePresetValues(presetName, stored))
    return false;
  if (!primary && !filamentSlotPresets_.contains(presetName))
    return true;
  additionalFilamentEdits_ = std::move(staged);
  if (primary)
  {
    const QString tier = QStringLiteral("filament");
    bool hasEditedColumns = false;
    for (const auto &key : keys)
    {
      sliceChanged |= filamentPresetValues_.value(key) != live.value(key);
      hasEditedColumns |= stored.value(key) != live.value(key);
      filamentPresetValues_.insert(key, live.value(key));
    }
    if (hasEditedColumns)
      markTierHandEdited(tier);
    else if (filamentPresetValues_ == stored)
      clearTierHandEdited(tier);

    // Recompute references even if the live value already matched the save.
    // Keep project/plate overrides, unrelated edits and pending dialogs intact.
    updateMergedPresetValues();
    refreshFilamentEditor();
    applyToggleRules(buildScopeValues(), /*applyRepairs=*/false);
  }
  emit stateChanged();
  if (!primary || sliceChanged)
    emit sliceAffectingConfigChanged();
  return true;
}

QList<QHash<QString, QVariant>> ConfigViewModel::slotFilamentPresetValues() const
{
  QList<QHash<QString, QVariant>> values;
  const int count = filamentSlotCount();
  values.reserve(count);
  for (int slot = 0; slot < count; ++slot)
  {
    const QString preset = filamentPresetForSlot(slot);
    // Slot 0 is the edited global selection: use its live (possibly unsaved)
    // values, like upstream's edited preset.
    if (slot == 0 || preset == currentFilamentPreset_)
      values.append(filamentPresetValues_);
    else
      values.append(presetService_ ? presetService_->presetValues(preset)
                                   : QHash<QString, QVariant>{});
  }
  for (int slot = 1; slot < count && slot <= additionalFilamentEdits_.size(); ++slot)
    values[slot].insert(additionalFilamentEdits_.at(slot - 1));
  return values;
}

QStringList ConfigViewModel::slotFilamentColours() const
{
  QStringList colours;
  const int count = filamentSlotCount();
  colours.reserve(count);
  for (int slot = 0; slot < count; ++slot)
    colours.append(filamentColourForSlot(slot));
  return colours;
}

bool ConfigViewModel::isPresetDirty() const
{
  return isPresetDirtyForTier(activePresetTier_);
}

bool ConfigViewModel::isPresetDirtyForTier(const QString &tierName) const
{
  const QString tier = normalizedTier(tierName);
  return effectivePresetValuesForTier(tier) != persistedComparisonValuesForTier(tier);
}

// ── 3-tier preset inheritance (对齐上游 PresetBundle) ──────────

QStringList ConfigViewModel::printerPresetNames() const
{
  return presetService_ ? visibleWizardPresets(PresetService::PrinterCat,
                                               presetService_->presetNamesForCategory(PresetService::PrinterCat)) : QStringList{};
}

QStringList ConfigViewModel::filamentPresetNames() const
{
  return presetService_ ? visibleWizardPresets(PresetService::FilamentCat,
                                               presetService_->presetNamesForCategory(PresetService::FilamentCat)) : QStringList{};
}

QStringList ConfigViewModel::printPresetNames() const
{
  return presetService_ ? presetService_->presetNamesForCategory(PresetService::PrintCat) : QStringList{};
}

QStringList ConfigViewModel::userPresetNamesForCategory(int category) const
{
  return presetService_ ? presetService_->userPresetNamesForCategory(category) : QStringList{};
}

QStringList ConfigViewModel::compatibleFilamentPresetNames() const
{
  if (!presetService_)
    return {};
  QStringList names =
      presetService_->compatiblePresetNamesForCategory(PresetService::FilamentCat, currentPrinterPreset_);
  if (!currentFilamentPreset_.isEmpty() && !names.contains(currentFilamentPreset_))
    names.prepend(currentFilamentPreset_);
  return visibleWizardPresets(PresetService::FilamentCat, std::move(names));
}

QStringList ConfigViewModel::compatiblePrintPresetNames() const
{
  if (!presetService_)
    return {};
  QStringList names =
      presetService_->compatiblePresetNamesForCategory(PresetService::PrintCat, currentPrinterPreset_);
  if (!currentPrintPreset_.isEmpty() && !names.contains(currentPrintPreset_))
    names.prepend(currentPrintPreset_);
  return names;
}

// ── v5.16 (PSET2-05): sectioned/grayed combo display lists ────────────────
// Upstream truth: PresetComboBoxes.cpp:1281-1317 — non-system (user) presets
// and system presets render under "User presets" / "System presets"
// separators, and incompatible entries are disabled with
// LABEL_ITEM_DISABLED. CxComboBox renders "— … —" entries as non-selectable
// section headers and " (不兼容)"-suffixed entries as disabled, so the plain
// preset lists above stay machine-readable and the decorated ones
// presentation-only.

namespace {
const QString kIncompatibleSuffix = QStringLiteral(" (不兼容)");

QString decoratedSectionHeader(const QString &label)
{
  return QStringLiteral("— ") + label + QStringLiteral(" —");
}
} // namespace

QString ConfigViewModel::plainPresetName(const QString &displayName) const
{
  if (displayName.endsWith(kIncompatibleSuffix))
    return displayName.left(displayName.size() - kIncompatibleSuffix.size());
  return displayName;
}

void ConfigViewModel::setDisplayLanguage(const QString &code)
{
  if (displayLanguage_ == code)
    return;
  QTranslator *previous = optionCatalog_;
  optionCatalog_ = nullptr;
  // English comes from the raw schema and Chinese uses the curated key
  // table. Other locales use the pinned OrcaSlicer catalogs, on demand.
  if (code != QStringLiteral("en") && code != QStringLiteral("zh_CN")) {
    optionCatalog_ = new QTranslator(this);
    if (!optionCatalog_->load(QStringLiteral(":/option_i18n/%1.qm").arg(code)))
      qWarning() << "Unable to load option translations for" << code;
  }
  displayLanguage_ = code;
  for (auto *model : {printOptions_, machineOptions_, filamentOptions_})
    model->setDisplayLanguage(code, optionCatalog_);
  delete previous;
  emit presetLabelsChanged();
}

QStringList ConfigViewModel::decoratedPrinterPresetNames() const
{
  return decoratedPresetNamesForCategory(PresetService::PrinterCat);
}

QStringList ConfigViewModel::decoratedFilamentPresetNames() const
{
  return decoratedPresetNamesForCategory(PresetService::FilamentCat);
}

QStringList ConfigViewModel::decoratedPrintPresetNames() const
{
  return decoratedPresetNamesForCategory(PresetService::PrintCat);
}

QStringList ConfigViewModel::decoratedPresetNamesForCategory(int category) const
{
  if (!presetService_ || category < PresetService::PrintCat ||
      category > PresetService::PrinterCat)
    return {};

  const QStringList names = visibleWizardPresets(category, presetService_->presetNamesForCategory(category));
  QString current;
  if (category == PresetService::PrinterCat)
    current = currentPrinterPreset_;
  else if (category == PresetService::FilamentCat)
    current = currentFilamentPreset_;
  else
    current = currentPrintPreset_;

  // Compatibility graying applies to filament/process presets against the
  // active printer (upstream update_compatible); printer combos never gray.
  const bool compatibilityRelevant = category != PresetService::PrinterCat;

  QStringList userEntries, systemEntries;
  for (const QString &name : names)
  {
    QString display = name;
    if (compatibilityRelevant && name != current &&
        !presetService_->isPresetCompatibleWithPrinter(category, name, currentPrinterPreset_))
    {
      // The current selection stays undecorated so combo lookup keeps
      // matching (upstream validate_selection keeps it selectable).
      display += kIncompatibleSuffix;
    }
    if (presetService_->isUserPreset(name))
      userEntries.append(display);
    else
      systemEntries.append(display);
  }

  QStringList result;
  if (!userEntries.isEmpty())
  {
    result.append(decoratedSectionHeader(tr("用户预设")));
    result.append(userEntries);
  }
  if (!systemEntries.isEmpty())
  {
    result.append(decoratedSectionHeader(tr("系统预设")));
    result.append(systemEntries);
  }
  return result;
}

bool ConfigViewModel::currentPresetCombinationValid() const
{
  return currentPresetCompatibilityMessage().isEmpty();
}

QString ConfigViewModel::currentPresetCompatibilityMessage() const
{
  if (!presetService_)
    return {};
  const auto first = presetService_->currentSelectionCompatibilityMessage(
      currentPrinterPreset_, currentFilamentPreset_, currentPrintPreset_);
  if (!first.isEmpty())
    return first;
  const int count = physicalFilamentSlotCount();
  for (int slot = 1; slot < count; ++slot) {
    const auto message = presetService_->presetCompatibilityMessage(
        PresetService::FilamentCat, filamentPresetForSlot(slot), currentPrinterPreset_);
    if (!message.isEmpty())
      return message;
  }
  return {};
}

void ConfigViewModel::setCurrentPrinterPreset(const QString &name)
{
  const QString beforePrinter = currentPrinterPreset_;
  const QString beforeFilament = currentFilamentPreset_;
  const QString beforePrint = currentPrintPreset_;
  setCurrentPresetTierValue(QStringLiteral("printer"), name);
  mergePresetHierarchy();
  emit stateChanged();
  if (beforePrinter != currentPrinterPreset_
      || beforeFilament != currentFilamentPreset_
      || beforePrint != currentPrintPreset_)
    emit sliceAffectingConfigChanged();
}

QString ConfigViewModel::bedTextureFile() const
{
  // v5.15 (BEDTEX): PresetService resolves the machine_model JSON's
  // bed_texture against the vendor profile dir (upstream
  // PresetUtils::system_printer_bed_texture mapping).
  if (presetService_ == nullptr || currentPrinterPreset_.isEmpty())
    return {};
  return presetService_->bedTextureFileForPreset(currentPrinterPreset_);
}

QString ConfigViewModel::bedModelFile() const
{
  if (presetService_ == nullptr || currentPrinterPreset_.isEmpty())
    return {};
  return presetService_->bedModelFileForPreset(currentPrinterPreset_);
}

bool ConfigViewModel::bedTypeTexturesActive() const
{
  if (presetService_ == nullptr || currentPrinterPreset_.isEmpty())
    return false;
  return presetService_->isBblVendorPreset(currentPrinterPreset_);
}

bool ConfigViewModel::bedCaliLinesActive() const
{
  if (presetService_ == nullptr || currentPrinterPreset_.isEmpty())
    return false;
  return presetService_->isBblVendorPreset(currentPrinterPreset_)
      && presetService_->presetHasCaliLines(currentPrinterPreset_);
}

namespace {
// The global per-feature filament selectors that follow the slot count.
// Upstream remaps support_filament / support_interface_filament in
// Plater::on_filaments_delete (Plater.cpp:21488-21496); OWzx carries the
// same selector semantics across every key wired to the slot-count dynamic
// enum (refreshDynamicEnumOptions kFilamentSlotKeys).
const char *const kFilamentSlotValueKeys[] = {
    "support_filament",
    "support_interface_filament",
    "outer_wall_filament_id",
    "inner_wall_filament_id",
    "sparse_infill_filament_id",
    "internal_solid_filament_id",
    "top_surface_filament_id",
    "bottom_surface_filament_id",
    "wipe_tower_filament",
};
} // namespace

// Upstream Sidebar::should_show_SEMM_buttons: the edited printer preset's
// single_extruder_multi_material flag or a BBL-vendor preset.
bool ConfigViewModel::filamentActionMenuAvailable() const
{
  if (presetService_ == nullptr || currentPrinterPreset_.isEmpty())
    return false;
  if (presetService_->isBblVendorPreset(currentPrinterPreset_))
    return true;
  return presetService_->presetConfigValue(currentPrinterPreset_,
                                           QStringLiteral("single_extruder_multi_material")).toBool();
}

bool ConfigViewModel::canAddRemoveFilamentSlots() const
{
  return filamentActionMenuAvailable();
}

QHash<QString, QVariant> ConfigViewModel::filamentSlotKeyValues() const
{
  // The visible option model may be showing an object or a plate. Its
  // values are not the global selectors saved by the command.
  QHash<QString, QVariant> values;
  for (const char *rawKey : kFilamentSlotValueKeys)
  {
    const QString key = QString::fromLatin1(rawKey);
    const QVariant stored = globalOptionValues_.value(key);
    const QVariant scalar = stored.typeId() == QMetaType::QVariantList
                             || stored.typeId() == QMetaType::QStringList
                             ? stored.toList().value(0) : stored;
    if (scalar.isValid())
      values.insert(key, scalar);
  }
  return values;
}

void ConfigViewModel::applyFilamentSlotKeyValues(const QHash<QString, QVariant> &values)
{
  const auto current = filamentSlotKeyValues();
  bool changed = false;
  for (const char *rawKey : kFilamentSlotValueKeys)
  {
    const QString key = QString::fromLatin1(rawKey);
    if (!values.contains(key) || current.value(key) == values.value(key))
      continue;
    printPresetValues_.insert(key, values.value(key));
    changed = true;
  }
  if (changed)
    updateMergedPresetValues();
  if (changed || settingsScope_ != QStringLiteral("global"))
    applyScopeValues();
  if (changed)
  {
    emit stateChanged();
    emit sliceAffectingConfigChanged();
  }
}


QString ConfigViewModel::bedTypeImagesDir() const
{
  return presetService_ ? presetService_->resourcesImagesDir() : QString();
}

void ConfigViewModel::setCurrentFilamentPreset(const QString &name)
{
  const QString before = currentFilamentPreset_;
  setCurrentPresetTierValue(QStringLiteral("filament"), name);
  mergePresetHierarchy();
  emit stateChanged();
  if (before != currentFilamentPreset_)
    emit sliceAffectingConfigChanged();
}

void ConfigViewModel::setCurrentPrintPreset(const QString &name)
{
  const QString before = currentPrintPreset_;
  setCurrentPresetTierValue(QStringLiteral("print"), name);
  mergePresetHierarchy();
  emit stateChanged();
  if (before != currentPrintPreset_)
    emit sliceAffectingConfigChanged();
}

void ConfigViewModel::mergePresetHierarchy()
{
  updateMergedPresetValues();
  applyScopeValues();
}

bool ConfigViewModel::createCustomPreset(int category, const QString &name)
{
  return createCustomPreset(category, name, QString());
}

// ── R-P1.J layering governance: wizard / wipe-tower proxies (pass-throughs)
QStringList ConfigViewModel::wizardVendors() const
{
  return wizardCatalogue_ ? wizardCatalogue_->loadedVendorKeys()
                          : presetService_ ? presetService_->vendors() : QStringList();
}

QStringList ConfigViewModel::wizardAvailableVendorNames() const
{
  return wizardCatalogue() ? wizardCatalogue()->availableVendorNames() : QStringList();
}

QString ConfigViewModel::wizardSelectedVendor() const
{
  return wizardCatalogue() ? wizardCatalogue()->selectedVendor() : QString();
}

QStringList ConfigViewModel::wizardPrinterModelsForVendor(const QString &vendor) const
{
  return wizardCatalogue() ? wizardCatalogue()->printerModelsForVendor(vendor) : QStringList();
}

QStringList ConfigViewModel::wizardMaterialsForVendorAndPrinter(const QString &vendor, const QString &printerModel) const
{
  return wizardCatalogue()
      ? wizardCatalogue()->materialsForVendorAndPrinter(vendor, printerModel)
      : QStringList();
}

QStringList ConfigViewModel::wizardDefaultBedTypes() const
{
  return wizardCatalogue() ? wizardCatalogue()->defaultBedTypes() : QStringList();
}

QVariantList ConfigViewModel::wizardPrinterPickerGroups(const QString &vendor) const
{
  // U-WIZ: group the vendor's flat printer preset names into PrinterPicker
  // cells (upstream ConfigWizard.cpp:198-373 walks VendorProfile::PrinterModel
  // and emits one grid cell per model with a checkbox per nozzle variant).
  // Vendor-profile preset names end with "<variant> nozzle"; built-in
  // fallback names do not, so they become single-variant cells whose label
  // comes from the preset's nozzle_diameter (default 0.4, upstream
  // PageDiameters fallback ConfigWizard.cpp:1328-1334).
  QVariantList groups;
  static const QRegularExpression nozzleTail(
      QStringLiteral("^(.*)\\s+([0-9.]+)\\s+nozzle$"));
  QMap<QString, QStringList> byModel;
  QStringList modelOrder;
  const QStringList names = wizardPrinterModelsForVendor(vendor);
  for (const QString &name : names)
  {
    const auto match = nozzleTail.match(name);
    QString model;
    if (match.hasMatch())
      model = match.captured(1);
    else
      model = name;
    if (!byModel.contains(model))
      modelOrder.append(model);
    byModel[model].append(name);
  }
  for (const QString &model : modelOrder)
  {
    const auto variants = byModel.value(model);
    QVariantMap cell;
    cell.insert(QStringLiteral("model"), model);
    cell.insert(QStringLiteral("variants"), variants);
    cell.insert(QStringLiteral("coverUrl"), wizardCatalogue()->printerCoverUrlForPreset(variants.front()));
    groups.append(cell);
  }
  return groups;
}

QStringList ConfigViewModel::wizardGcodeFlavorLabels() const
{
  // U-WIZ: upstream print_config_def "gcode_flavor" enum_labels
  // (PrintConfig.cpp:4289-4310). Order matches enum_values marlin / klipper /
  // reprapfirmware / repetier / marlin2; the upstream default is index 0
  // (gcfMarlinLegacy, PrintConfig.cpp:4321).
  return {
      QStringLiteral("Marlin(legacy)"),
      QStringLiteral("Klipper"),
      QStringLiteral("RepRapFirmware"),
      QStringLiteral("Repetier"),
      QStringLiteral("Marlin 2"),
  };
}

QStringList ConfigViewModel::wizardFilamentTypes() const
{
  // U-WIZ: PageMaterials Type column. The Qt6 preset store carries no
  // per-preset type metadata, so the type token is parsed from the preset
  // name (upstream derives the same grouping from filament preset aliases).
  static const char *tokens[] = {
      "PLA", "ABS", "ASA", "PETG", "TPU", "TPE", "PVA", "HIPS",
      "PA", "PC", "PP", "PET", "PEEK", "PEI", "POM", "PVB",
  };
  QStringList result;
  if (!wizardCatalogue())
    return result;
  const QStringList loadedVendors = wizardCatalogue()->vendors();
  for (const QString &vendor : loadedVendors)
  {
    const QStringList materials = wizardCatalogue()->materialsForVendor(vendor);
    for (const QString &name : materials)
    {
      for (const char *token : tokens)
      {
        if (name.contains(QLatin1String(token), Qt::CaseInsensitive)
            && !result.contains(QLatin1String(token)))
        {
          result.append(QLatin1String(token));
          break;
        }
      }
    }
  }
  return result;
}

QStringList ConfigViewModel::wizardCompatiblePrinters(const QString &vendor, const QString &filamentName) const
{
  // U-WIZ: feeds the compatible-printers preview window (upstream
  // PageMaterials::set_compatible_printers_html_window,
  // ConfigWizard.cpp:758/884). A printer is listed when the filament preset
  // has no compatible_printers restriction (universal) or names it.
  QStringList result;
  if (!wizardCatalogue())
    return result;
  const QStringList printers = wizardCatalogue()->printerModelsForVendor(vendor);
  for (const QString &printer : printers)
  {
    if (wizardCatalogue()->isPresetCompatibleWithPrinter(PresetService::FilamentCat, filamentName, printer))
      result.append(printer);
  }
  return result;
}

QVariant ConfigViewModel::wizardPresetValue(const QString &presetName, const QString &key) const
{
  return wizardCatalogue() ? wizardCatalogue()->presetValue(presetName, key) : QVariant();
}

QVariantList ConfigViewModel::wizardFlushMatrix() const
{
  return presetService_ ? presetService_->calculateFlushMatrix() : QVariantList();
}

bool ConfigViewModel::wizardSaveFlushVolumes(const QVariantList &rows)
{
  return presetService_ ? presetService_->saveFlushVolumes(rows) : false;
}

QStringList ConfigViewModel::wizardFilamentColours() const
{
  return presetService_ ? presetService_->activeFilamentColours() : QStringList();
}

double ConfigViewModel::flushMultiplier() const
{
  QSettings settings;
  return settings.value(QStringLiteral("flush/multiplier"), 1.0).toDouble();
}

void ConfigViewModel::setFlushMultiplier(double multiplier)
{
  // Valid range [0, 3] (g_min/g_max_flush_multiplier,
  // WipeTowerDialog.cpp:199-200; the web layer clamps the same window on
  // input, WipingDialog.html:599-609).
  multiplier = std::clamp(multiplier, 0.0, 3.0);
  QSettings settings;
  if (qFuzzyCompare(settings.value(QStringLiteral("flush/multiplier"), 1.0).toDouble(),
                    multiplier))
    return;
  settings.setValue(QStringLiteral("flush/multiplier"), multiplier);
}

bool ConfigViewModel::createCustomPreset(int category, const QString &name, const QString &inherits)
{
  lastPresetError_.clear();
  if (!presetService_) {
    lastPresetError_ = tr("Preset service is unavailable.");
    emit stateChanged();
    return false;
  }

  QString tier;
  if (category == PresetService::PrinterCat)
    tier = QStringLiteral("printer");
  else if (category == PresetService::FilamentCat)
    tier = QStringLiteral("filament");
  else if (category == PresetService::PrintCat)
    tier = QStringLiteral("print");
  else {
    lastPresetError_ = tr("Unsupported preset category.");
    emit stateChanged();
    return false;
  }

  // v5.16 (PSET2-02): with an explicit parent, seed the new preset from the
  // parent's resolved chain (CreatePresetsDialog "inherits from"); otherwise
  // fall back to the current tier edits (upstream save_current_preset).
  const QString parent = inherits.trimmed();
  QHash<QString, QVariant> tierValues;
  if (!parent.isEmpty())
  {
    if (!presetService_->hasPreset(parent)) {
      lastPresetError_ = tr("The selected parent preset no longer exists.");
      emit stateChanged();
      return false;
    }
    if (presetService_->presetCategory(parent) != category) {
      lastPresetError_ = tr("The selected parent belongs to another preset category.");
      emit stateChanged();
      return false;
    }
    tierValues = presetService_->presetValues(parent);
  }
  else
  {
    tierValues = editableValuesForTier(tier);
  }

  const QString trimmedName = name.trimmed();
  if (trimmedName.isEmpty()) {
    lastPresetError_ = tr("Preset name cannot be empty.");
    emit stateChanged();
    return false;
  }
  if (presetService_->hasPreset(trimmedName)) {
    lastPresetError_ = tr("A preset with this name already exists.");
    emit stateChanged();
    return false;
  }
  if (!presetService_->createCustomPreset(category, trimmedName, tierValues, parent)) {
    lastPresetError_ = tr("Failed to save preset '%1' to disk.").arg(trimmedName);
    emit stateChanged();
    return false;
  }

  setCurrentPresetTierValue(tier, trimmedName);

  refreshPresetDerivedState();
  mergePresetHierarchy();
  emit stateChanged();
  if (hasPendingUnsavedChanges())
    return applyPendingAction();
  return true;
}

// ── 5.2 Print Host batch A: dialog form <-> printer preset binding ────────

// The nine print-host keys (upstream printer_options / PhysicalPrinterDialog
// option group; they live in printer presets, never in the settings-tab
// option model rows).
static const char *kPrinterHostKeys[9] = {
    "host_type",
    "print_host",
    "print_host_webui",
    "printhost_authorization_type",
    "printhost_apikey",
    "printhost_cafile",
    "printhost_user",
    "printhost_password",
    "printhost_port",
};

QVariantMap ConfigViewModel::currentPrinterHostConfig() const
{
  QVariantMap out;
  const QHash<QString, QVariant> effective =
      effectivePresetValuesForTier(QStringLiteral("printer"));

  // host_type: accept the engine enum id (int) or the exact config string;
  // anything unrecognized falls back to the engine default htOctoPrint
  // (PrintConfig.cpp:5800), the same coercion ConfigOptionEnum applies.
  QString hostType;
  const QVariant hostRaw = effective.value(QStringLiteral("host_type"));
  if (hostRaw.userType() == QMetaType::Int || hostRaw.userType() == QMetaType::LongLong)
    hostType = OWzx::configValueForHostType(OWzx::PrintHostType(hostRaw.toInt()));
  else if (OWzx::hostTypeConfigValues().contains(hostRaw.toString()))
    hostType = hostRaw.toString();
  else
    hostType = OWzx::configValueForHostType(OWzx::PrintHostType::OctoPrint);
  out.insert(QStringLiteral("host_type"), hostType);

  for (const char *key : kPrinterHostKeys) {
    const QString k = QString::fromLatin1(key);
    if (k == QLatin1String("host_type"))
      continue;
    out.insert(k, effective.value(k).toString());
  }

  // printhost_authorization_type: engine enum key/user (PrintConfig.cpp
  // printhost_authorization_type enum_values) normalized to the dialog's
  // 0=API key / 1=HTTP digest index; absent resolves to the upstream
  // default atKeyPassword (0).
  const QVariant authRaw = effective.value(QStringLiteral("printhost_authorization_type"));
  int auth = 0;
  if (authRaw.userType() == QMetaType::Int || authRaw.userType() == QMetaType::LongLong) {
    const int raw = authRaw.toInt();
    if (raw == 1)
      auth = 1;
  } else if (authRaw.toString().compare(QStringLiteral("user"), Qt::CaseInsensitive) == 0) {
    auth = 1;
  }
  out.insert(QStringLiteral("printhost_authorization_type"), auth);
  return out;
}

bool ConfigViewModel::savePrinterHostConfig(const QString &presetName,
                                            const QVariantMap &hostValues)
{
  lastPresetError_.clear();
  if (!presetService_) {
    lastPresetError_ = tr("Preset service is unavailable.");
    emit stateChanged();
    return false;
  }
  const QString name = presetName.trimmed();
  if (name.isEmpty()) {
    lastPresetError_ = tr("Preset name cannot be empty.");
    emit stateChanged();
    return false;
  }

  // Only the nine host keys participate; an unknown host_type is rejected
  // instead of silently coercing to the engine default.
  QHash<QString, QVariant> hostKeys;
  for (const char *key : kPrinterHostKeys) {
    const QString k = QString::fromLatin1(key);
    if (!hostValues.contains(k))
      continue;
    QVariant value = hostValues.value(k);
    if (k == QLatin1String("host_type")) {
      const QString configValue = value.toString();
      if (!OWzx::hostTypeConfigValues().contains(configValue)) {
        lastPresetError_ = tr("Unknown print host type '%1'.").arg(configValue);
        emit stateChanged();
        return false;
      }
    } else if (k == QLatin1String("printhost_authorization_type")) {
      // Persist the upstream enum string ("key"/"user", PrintConfig.cpp
      // printhost_authorization_type enum_values) so the stored preset
      // stays engine-shaped; the dialog hands the 0/1 index over.
      const int authIndex = value.toInt();
      value = authIndex == 1 ? QStringLiteral("user") : QStringLiteral("key");
    } else {
      value = value.toString();
    }
    hostKeys.insert(k, value);
  }

  if (presetService_->hasPreset(name)) {
    if (!presetService_->isUserPreset(name)) {
      lastPresetError_ = tr("不允许覆盖系统配置。");
      emit stateChanged();
      return false;
    }
    // Overwrite in place: the target keeps its own stored values (the
    // resolved chain) and only the nine keys change.
    QHash<QString, QVariant> values = presetService_->presetValues(name);
    for (auto it = hostKeys.constBegin(); it != hostKeys.constEnd(); ++it)
      values.insert(it.key(), it.value());
    if (!presetService_->overwriteUserPreset(PresetService::PrinterCat, name, values)) {
      lastPresetError_ = tr("Failed to save preset '%1' to disk.").arg(name);
      emit stateChanged();
      return false;
    }
  } else {
    // New user printer preset: seed from the current edited printer tier
    // values (the same seeding the previous createCustomPreset path used)
    // plus the nine host keys, inheriting the current preset's parent chain
    // when that parent is a valid printer preset (a vendor structural
    // parent outside the printer store falls back to a standalone copy).
    QHash<QString, QVariant> values = editableValuesForTier(QStringLiteral("printer"));
    for (auto it = hostKeys.constBegin(); it != hostKeys.constEnd(); ++it)
      values.insert(it.key(), it.value());
    QString inherits = presetInheritsParent(currentPrinterPreset_);
    if (!inherits.isEmpty()
        && (!presetService_->hasPreset(inherits)
            || presetService_->presetCategory(inherits) != PresetService::PrinterCat))
      inherits.clear();
    if (!presetService_->createCustomPreset(PresetService::PrinterCat, name, values, inherits)) {
      lastPresetError_ = tr("Failed to save preset '%1' to disk.").arg(name);
      emit stateChanged();
      return false;
    }
  }

  // Select the target and keep printerPresetValues_ / presetsChanged in
  // sync (same tail as createCustomPreset).
  setCurrentPresetTierValue(QStringLiteral("printer"), name);
  refreshPresetDerivedState();
  mergePresetHierarchy();
  emit stateChanged();
  if (hasPendingUnsavedChanges())
    return applyPendingAction();
  return true;
}

bool ConfigViewModel::presetExists(const QString &name) const
{
  return presetService_ ? presetService_->hasPreset(name.trimmed()) : false;
}

bool ConfigViewModel::createPresetFromBase(int category, const QString &name,
                                           const QString &baseName,
                                           const QVariantMap &overrides, bool overwrite)
{
  lastPresetError_.clear();
  if (!presetService_) {
    lastPresetError_ = tr("Preset service is unavailable.");
    emit stateChanged();
    return false;
  }

  if (!presetService_->createPresetFromBase(category, name, baseName, overrides, overwrite)) {
    const QString trimmedName = name.trimmed();
    if (!overwrite && presetService_->hasPreset(trimmedName))
      lastPresetError_ = tr("A preset with this name already exists.");
    else
      lastPresetError_ = tr("Failed to save preset '%1' to disk.").arg(trimmedName);
    emit stateChanged();
    return false;
  }

  refreshPresetDerivedState();
  mergePresetHierarchy();
  emit stateChanged();
  return true;
}

QStringList ConfigViewModel::compatiblePresetsForPrinter(int category, const QString &printerName) const
{
  return presetService_
      ? presetService_->compatiblePresetNamesForCategory(category, printerName)
      : QStringList{};
}

void ConfigViewModel::refreshPresetLists()
{
  // G-13: re-read the service store (e.g. after in-project embedded presets
  // from a loaded 3MF were adopted) and surface the change.
  refreshPresetDerivedState();
  mergePresetHierarchy();
  emit stateChanged();
}

QString ConfigViewModel::presetInheritsParent(const QString &name) const
{
  // G-13: parent preset name for the Detach flow (empty = standalone).
  return presetService_ ? presetService_->presetInherits(name.trimmed()) : QString();
}

// ── SavePresetDialog support (upstream SavePresetDialog.cpp) ──────────────

QString ConfigViewModel::currentPresetNameForCategory(int category) const
{
  if (category == PresetService::PrinterCat)
    return currentPrinterPreset_;
  if (category == PresetService::FilamentCat)
    return currentFilamentPreset_;
  if (category == PresetService::PrintCat)
    return currentPrintPreset_.isEmpty() ? currentPreset_ : currentPrintPreset_;
  return QString();
}

void ConfigViewModel::setSaveToProjectSelection(bool saveToProject)
{
  // Upstream radio binding (SavePresetDialog.cpp:163-165): selecting a radio
  // writes Item::m_save_to_project.
  if (m_saveToProject == saveToProject)
    return;
  m_saveToProject = saveToProject;
  emit stateChanged();
}

bool ConfigViewModel::editedPresetIsProjectEmbedded(int category) const
{
  // Upstream Item ctor (SavePresetDialog.cpp:167-168): the initial radio
  // selection comes from get_edited_preset().is_project_embedded.
  return presetIsProjectEmbedded(currentPresetNameForCategory(category));
}

bool ConfigViewModel::presetIsProjectEmbedded(const QString &name) const
{
  return presetService_ && presetService_->isProjectPreset(name.trimmed());
}

void ConfigViewModel::clearProjectEmbeddedPresets()
{
  additionalFilamentEdits_.clear();
  if (!presetService_)
    return;
  const auto names = presetService_->projectPresetNames();
  if (names.isEmpty())
    return;
  presetService_->clearProjectPresets();
  // Leave unrelated preset edits alone, including choices explicitly kept
  // by the new-project dialog. Only the departing presets need replacement.
  for (int category : {PresetService::PrinterCat, PresetService::FilamentCat, PresetService::PrintCat})
  {
    if (!names.contains(currentPresetNameForCategory(category)))
      continue;
    const QString tier = category == PresetService::PrinterCat ? QStringLiteral("printer")
                       : category == PresetService::FilamentCat ? QStringLiteral("filament")
                                                                : QStringLiteral("print");
    setCurrentPresetTierValue(tier, presetService_->selectedPresetForCategory(category));
  }
  for (QString &slot : filamentSlotPresets_)
    if (names.contains(slot))
      slot = currentFilamentPreset_;
  for (const auto &name : names)
    m_suppressedFilamentWarnings.remove(name);
  m_saveToProject = false;
  refreshFilamentSlotCompatibility();
  refreshPresetDerivedState();
  mergePresetHierarchy();
  emit stateChanged();
  emit sliceAffectingConfigChanged();
}

QString ConfigViewModel::suggestedSavePresetName(int category, const QString &suffix) const
{
  // Upstream Item ctor (SavePresetDialog.cpp:39): is_default -> "Untitled";
  // is_system -> "<name> - <suffix>"; bundle alias -> alias; else the plain
  // name. This backend has no default-only preset object and no alias
  // metadata, so the first and third branches never apply here.
  QString presetName = currentPresetNameForCategory(category);
  if (presetName.isEmpty())
    return QString();
  if (presetService_ && presetService_->isBuiltinPreset(presetName)) {
    const QString effectiveSuffix = suffix.isEmpty() ? QStringLiteral("Copy") : suffix;
    presetName = presetName + QStringLiteral(" - ") + effectiveSuffix;
  }
  // cpp:41-45: a trailing ".ini" (any case) is stripped.
  if (presetName.endsWith(QStringLiteral(".ini"), Qt::CaseInsensitive))
    presetName.chop(4);
  return presetName;
}

QString ConfigViewModel::presetAliasFor(const QString &name) const
{
  // Upstream cpp:234-237 rejects a name equal to a preset alias
  // (PresetCollection::get_preset_name_by_alias). The Qt6 preset backend
  // carries no alias metadata yet, so this always returns empty and the
  // check stays dormant until the backend exposes aliases.
  Q_UNUSED(name);
  return QString();
}

int ConfigViewModel::savePresetNameErrorCode(int category, const QString &name) const
{
  // Upstream Item::update() (SavePresetDialog.cpp:182-237), same check
  // order. Upstream validates the raw input -- leading/trailing spaces have
  // their own messages, so no trimming here.
  const QString illegalChars = QStringLiteral("<>[]:/\\|?*\"");  // cpp:182
  for (const QChar &ch : illegalChars) {
    if (name.contains(ch))
      return SavePresetNameIllegalChars;
  }
  if (name.contains(QStringLiteral(" (modified)")))  // Preset.cpp:439 g_suffix_modified
    return SavePresetNameIllegalSuffix;
  if (name == QStringLiteral("Default Setting")
      || name == QStringLiteral("Default Filament")  // PresetBundle.cpp:115 ORCA_DEFAULT_FILAMENT_PLACEHOLDER
      || name == QStringLiteral("Default Printer"))
    return SavePresetNameReserved;
  if (presetService_) {
    // cpp:204-208: presets whose can_overwrite() is false (system/builtin)
    // must not be overwritten.
    const QString trimmed = name.trimmed();
    if (presetService_->presetNamesForCategory(category).contains(trimmed)
        && !presetService_->isUserPreset(trimmed) && !presetService_->isProjectPreset(trimmed))
      return SavePresetNameSystemOverwrite;
  }
  if (name.isEmpty())
    return SavePresetNameEmpty;
  if (name.startsWith(QLatin1Char(' ')))
    return SavePresetNameLeadingSpace;
  if (name.endsWith(QLatin1Char(' ')))
    return SavePresetNameTrailingSpace;
  if (!presetAliasFor(name).isEmpty())
    return SavePresetNameAliasConflict;
  return SavePresetNameValid;
}

int ConfigViewModel::savePresetNameWarningCode(int category, const QString &name) const
{
  // Upstream cpp:210-217: an existing preset other than the current
  // selection produces the overwrite warning; its compatibility decides the
  // wording and the save stays allowed (Warning, not NoValid).
  if (!presetService_)
    return SavePresetNameNoWarning;
  const QString trimmed = name.trimmed();
  if (trimmed.isEmpty() || !presetService_->presetNamesForCategory(category).contains(trimmed))
    return SavePresetNameNoWarning;
  if (trimmed == currentPresetNameForCategory(category))
    return SavePresetNameNoWarning;
  return presetService_->isPresetCompatibleWithPrinter(category, trimmed, currentPrinterPreset_)
             ? SavePresetNameExists
             : SavePresetNameExistsIncompatible;
}

QString ConfigViewModel::savePresetParentName(int category) const
{
  // Upstream cpp:114-117: a system preset is its own parent; a user preset
  // uses its inherits() link. Empty = "Unique preset".
  const QString name = currentPresetNameForCategory(category);
  if (name.isEmpty())
    return QString();
  if (presetService_ && presetService_->isBuiltinPreset(name))
    return name;
  return presetInheritsParent(name);
}

bool ConfigViewModel::physicalPrinterHasSelection() const
{
  return !m_physicalPrinterName.isEmpty();
}

QString ConfigViewModel::physicalPrinterSelectedName() const
{
  return m_physicalPrinterName;
}

QString ConfigViewModel::physicalPrinterSelectedPresetName() const
{
  return m_physicalPrinterPresetName;
}

void ConfigViewModel::setPhysicalPrinterSelection(const QString &printerName, const QString &presetName)
{
  if (m_physicalPrinterName == printerName && m_physicalPrinterPresetName == presetName)
    return;
  m_physicalPrinterName = printerName;
  m_physicalPrinterPresetName = presetName;
  emit stateChanged();
}

void ConfigViewModel::applyPhysicalPrinterAction(int action, const QString &presetName)
{
  // Upstream update_physical_printers (SavePresetDialog.cpp:472-493). The
  // Qt6 backend has no physical-printer store yet, so the selected printer's
  // preset association is kept consistent on this viewmodel; a Switch
  // unselects the printer, Change/Add re-select it with the new preset.
  if (action == PhysicalPrinterUndefAction || !physicalPrinterHasSelection())
    return;
  if (action == PhysicalPrinterSwitch) {
    m_physicalPrinterName.clear();
    m_physicalPrinterPresetName.clear();
  } else {
    m_physicalPrinterPresetName = presetName;
  }
  emit stateChanged();
}

QStringList ConfigViewModel::filamentTemperatureWarnings() const
{
  if (m_suppressedFilamentWarnings.contains(currentFilamentPreset_) || !isFilamentPresetDirty())
    return {};

  // Tab::validate_filament_temperature_pairs compares element zero only.
  // Missing or non-positive temperatures mean unsupported/off.
  QStringList warnings;
  const auto check = [&](const QString &label, const QString &firstKey, const QString &otherKey, int limit) {
    const int first = firstValueText(filamentPresetValues_.value(firstKey)).toInt();
    const int other = firstValueText(filamentPresetValues_.value(otherKey)).toInt();
    if (first <= 0 || other <= 0)
      return;
    const int delta = std::abs(first - other);
    if (delta > limit)
      warnings << tr("%1   首层 %2 °C，其他层 %3 °C，温差 %4 °C（上限 %5 °C）")
                      .arg(label).arg(first).arg(other).arg(delta).arg(limit);
  };
  check(tr("喷嘴"), QStringLiteral("nozzle_temperature_initial_layer"), QStringLiteral("nozzle_temperature"), 30);
  const auto *definition = Slic3r::print_config_def.get("curr_bed_type");
  const auto labels = m_editorVm ? m_editorVm->bedTypeLabels() : QStringList{};
  for (int i = Slic3r::btPC; definition && i < Slic3r::btCount; ++i) {
    const auto bed = static_cast<Slic3r::BedType>(i);
    const size_t index = size_t(i - Slic3r::btPC);
    if (index >= definition->enum_labels.size())
      continue;
    const auto label = i < labels.size() ? labels.at(i) : QString::fromStdString(definition->enum_labels[index]);
    check(label, QString::fromStdString(Slic3r::get_bed_temp_1st_layer_key(bed)),
          QString::fromStdString(Slic3r::get_bed_temp_key(bed)), 15);
  }
  return warnings;
}

void ConfigViewModel::suppressFilamentTemperatureWarnings(const QString &name)
{
  if (!name.isEmpty())
    m_suppressedFilamentWarnings.insert(name);
}

bool ConfigViewModel::overwriteUserPreset(int category, const QString &name)
{
  if (!presetService_ || !presetService_->isUserPreset(name.trimmed())) {
    lastPresetError_ = tr("This preset is built-in or read-only.");
    emit stateChanged();
    return false;
  }
  return saveEditedPresetAs(category, name, false, false);
}

bool ConfigViewModel::saveEditedPresetAs(int category, const QString &name, bool detach, bool projectOnly)
{
  lastPresetError_.clear();
  const auto fail = [&](const QString &reason) {
    lastPresetError_ = reason;
    emit stateChanged();
    return false;
  };
  if (!presetService_)
    return fail(tr("Preset service is unavailable."));
  const auto source = currentPresetNameForCategory(category);
  if (source.isEmpty())
    return fail(tr("Unsupported preset category."));
  const QString target = name.trimmed();
  if (target.isEmpty())
    return fail(tr("Preset name cannot be empty."));
  const bool replace = presetService_->hasPreset(target);
  if (replace && !(projectOnly ? presetService_->isProjectPreset(target) : presetService_->isUserPreset(target)))
    return fail(tr("This preset is built-in or read-only."));
  if (replace && presetService_->presetCategory(target) != category)
    return fail(tr("Unsupported preset category."));
  if (savePresetNameErrorCode(category, name) != SavePresetNameValid)
    return fail(tr("Failed to save preset '%1' to disk.").arg(target));

  const QString tier = category == PresetService::PrinterCat ? QStringLiteral("printer")
                     : category == PresetService::FilamentCat ? QStringLiteral("filament")
                     : QStringLiteral("print");
  auto values = editableValuesForTier(tier);
  // Tab::save_preset limits fresh copies of universal system filaments to
  // the selected printer's base model, including a replacement by name.
  if (category == PresetService::FilamentCat && source != target && presetService_->isBuiltinPreset(source)
      && !currentPrinterPreset_.isEmpty() && firstValueText(values.value(QStringLiteral("compatible_printers"))).isEmpty()) {
    QString printer = currentPrinterPreset_;
    QSet<QString> visited;
    while (!printer.isEmpty() && !visited.contains(printer) && !presetService_->isBuiltinPreset(printer)) {
      visited.insert(printer);
      const auto parent = presetService_->presetInherits(printer);
      if (parent.isEmpty() || presetService_->presetCategory(parent) != PresetService::PrinterCat)
        break;
      printer = parent;
    }
    values.insert(QStringLiteral("compatible_printers"), QStringList{printer});
  }

  // PresetCollection::save_current_preset rebuilds replacements from the
  // edited source, including its parent. Publish the selection after commit.
  QString parent = detach ? QString{} : savePresetParentName(category);
  // A user copy must remain loadable after the source project closes.
  if (!projectOnly && presetService_->isProjectPreset(parent))
    parent.clear();
  if (!presetService_->savePresetBatch({{category, target, values, parent, replace, source}}, projectOnly))
    return fail(tr("Failed to save preset '%1' to disk.").arg(target));
  setCurrentPresetTierValue(tier, target);
  refreshPresetDerivedState();
  mergePresetHierarchy();
  emit stateChanged();
  if (source != target)
    emit sliceAffectingConfigChanged();
  return pendingUnsavedTier_ == tier ? applyPendingAction() : true;
}

bool ConfigViewModel::detachPresetFromParent(int category, const QString &name)
{
  // G-13: Detach (upstream "detach from system preset") -- flatten an
  // inherited USER preset with the current tier edits and cut the inherits
  // link. In-place detach leaves the current selection unchanged.
  lastPresetError_.clear();
  if (!presetService_) {
    lastPresetError_ = tr("Preset service is unavailable.");
    emit stateChanged();
    return false;
  }

  QString tier;
  if (category == PresetService::PrinterCat)
    tier = QStringLiteral("printer");
  else if (category == PresetService::FilamentCat)
    tier = QStringLiteral("filament");
  else if (category == PresetService::PrintCat)
    tier = QStringLiteral("print");
  else {
    lastPresetError_ = tr("Unsupported preset category.");
    emit stateChanged();
    return false;
  }

  const QString trimmedName = name.trimmed();
  if (trimmedName.isEmpty()) {
    lastPresetError_ = tr("Preset name cannot be empty.");
    emit stateChanged();
    return false;
  }
  if (!presetService_->isUserPreset(trimmedName)) {
    lastPresetError_ = tr("This preset is built-in or read-only.");
    emit stateChanged();
    return false;
  }
  if (!presetService_->detachPresetFromParent(category, trimmedName,
                                              editableValuesForTier(tier))) {
    lastPresetError_ = tr("Failed to save preset '%1' to disk.").arg(trimmedName);
    emit stateChanged();
    return false;
  }

  refreshPresetDerivedState();
  mergePresetHierarchy();
  emit stateChanged();
  return true;
}

bool ConfigViewModel::deletePreset(int category, const QString &name)
{
  lastPresetError_.clear();
  if (!presetService_) {
    lastPresetError_ = tr("Preset service is unavailable.");
    emit stateChanged();
    return false;
  }
  if (presetService_->presetCategory(name) != category) {
    lastPresetError_ = tr("Preset does not belong to the selected category.");
    emit stateChanged();
    return false;
  }
  if (!presetService_->isUserPreset(name)) {
    lastPresetError_ = tr("This preset is built-in or read-only.");
    emit stateChanged();
    return false;
  }
  if (presetService_->hasPresetChildren(name)) {
    lastPresetError_ = tr("Presets inherited by other presets cannot be deleted.");
    emit stateChanged();
    return false;
  }

  // v5.16 (PSET2-07): the previous blanket "in use" early return made the
  // default-switch branches below unreachable dead code. Upstream allows
  // deleting the selected user preset and falls the selection back to the
  // category default (PresetCollection::delete_preset); the UI warns first
  // via isPresetInUse.
  bool ok = presetService_->deletePreset(name);
  if (ok)
  {
    // If the deleted preset was the tier's active selection, fall back to
    // the category default.
    if (name == currentPrintPreset_)
      setCurrentPrintPreset(presetService_->defaultPresetForCategory(PresetService::PrintCat));
    if (name == currentFilamentPreset_)
      setCurrentFilamentPreset(presetService_->defaultPresetForCategory(PresetService::FilamentCat));
    if (name == currentPrinterPreset_)
      setCurrentPrinterPreset(presetService_->defaultPresetForCategory(PresetService::PrinterCat));
    // Per-extruder slots referencing the deleted preset fall back to the
    // (already repaired) global selection.
    bool slotsChanged = false;
    for (QString &slot : filamentSlotPresets_)
    {
      if (slot == name)
      {
        slot = currentFilamentPreset_;
        slotsChanged = true;
      }
    }
    if (slotsChanged)
      emit sliceAffectingConfigChanged();
    // The slot count itself did not change here, but a slot preset swap can
    // change filament types under existing selectors; the repair pass is a
    // no-op unless something is genuinely out of range.
    repairOutOfRangeFilamentSlotKeys(filamentSlotCount());
    refreshPresetDerivedState();
    emit stateChanged();
  }
  return ok;
}

bool ConfigViewModel::isPresetInUse(const QString &name) const
{
  // v5.16 (PSET2-07): drives the delete confirmation copy — a preset counts
  // as in use when it is any tier's current selection or a per-extruder
  // slot's preset.
  return name == currentPrinterPreset_ || name == currentFilamentPreset_ ||
         name == currentPrintPreset_ || name == currentPreset_ ||
         filamentSlotPresets_.contains(name);
}

bool ConfigViewModel::renamePreset(int category, const QString &oldName, const QString &newName)
{
  lastPresetError_.clear();
  if (!presetService_) {
    lastPresetError_ = tr("Preset service is unavailable.");
    emit stateChanged();
    return false;
  }
  if (newName.trimmed().isEmpty()) {
    lastPresetError_ = tr("Preset name cannot be empty.");
    emit stateChanged();
    return false;
  }
  if (presetService_->presetCategory(oldName) != category) {
    lastPresetError_ = tr("Preset does not belong to the selected category.");
    emit stateChanged();
    return false;
  }
  if (!presetService_->isUserPreset(oldName)) {
    lastPresetError_ = tr("This preset is built-in or read-only.");
    emit stateChanged();
    return false;
  }
  if (presetService_->hasPresetChildren(oldName)) {
    lastPresetError_ = tr("A preset inherited by other presets cannot be renamed.");
    emit stateChanged();
    return false;
  }

  bool ok = presetService_->renamePreset(oldName, newName.trimmed());
  if (!ok) {
    lastPresetError_ = tr("A preset with this name already exists or could not be saved.");
    emit stateChanged();
  }
  if (ok)
  {
    // A renamed active profile changes exported IDs even when all numeric
    // settings stay the same. A library-only rename leaves the slice valid.
    const bool active = oldName == currentPrintPreset_ || oldName == currentPrinterPreset_
                     || oldName == currentFilamentPreset_ || filamentSlotPresets_.contains(oldName);
    if (oldName == currentPrintPreset_)
      currentPrintPreset_ = newName.trimmed();
    if (oldName == currentPreset_)
      currentPreset_ = newName.trimmed();
    if (oldName == currentFilamentPreset_)
      currentFilamentPreset_ = newName.trimmed();
    if (oldName == currentPrinterPreset_)
      currentPrinterPreset_ = newName.trimmed();
    // v5.16 (PSET2-07): keep per-extruder slot selections pointing at the
    // renamed preset (upstream rename keeps filament_presets in sync).
    for (QString &slot : filamentSlotPresets_)
    {
      if (slot == oldName)
        slot = newName.trimmed();
    }
    if (active)
      updateMergedPresetValues();
    refreshPresetDerivedState();
    emit stateChanged();
    if (active)
      emit sliceAffectingConfigChanged();
  }
  return ok;
}

bool ConfigViewModel::canDeletePreset(const QString &name) const
{
  return presetService_ && presetService_->isUserPreset(name);
}

QStringList ConfigViewModel::comparePresets(const QString &presetA, const QString &presetB) const
{
  QStringList diffs;
  if (!presetService_)
    return diffs;

  auto valsA = presetService_->presetValues(presetA);
  auto valsB = presetService_->presetValues(presetB);

  QSet<QString> allKeys;
  for (auto it = valsA.constBegin(); it != valsA.constEnd(); ++it) allKeys.insert(it.key());
  for (auto it = valsB.constBegin(); it != valsB.constEnd(); ++it) allKeys.insert(it.key());

  for (const auto &key : allKeys) {
    QVariant valA = valsA.value(key);
    QVariant valB = valsB.value(key);
    if (valA != valB)
      diffs.append(QStringLiteral("%1: %2 鈭?%3").arg(key, valA.toString(), valB.toString()));
  }

  return diffs;
}

namespace {
// PresetDiffDialog short display string — upstream DiffViewCtrl::get_short_string
// (UnsavedChangesDialog.cpp:660-675): empty and color-like ("#...") strings
// pass through untouched; anything else is cut at 30 chars or at the first
// newline (whichever is shorter) with a trailing ASCII "...".
QString diffShortString(const QString &fullString)
{
  static const int kMaxLen = 30;
  static const QString kDots = QStringLiteral("...");
  if (fullString.isEmpty() || fullString.startsWith(QLatin1Char('#')) ||
      (!fullString.contains(QLatin1Char('\n')) && fullString.length() < kMaxLen))
    return fullString;
  int cut = kMaxLen;
  const int newlinePos = fullString.indexOf(QLatin1Char('\n'));
  if (newlinePos != -1 && newlinePos < kMaxLen)
    cut = newlinePos;
  return fullString.left(cut) + kDots;
}

// PresetDiffDialog tree metadata for one option key (the Qt6 counterpart of
// the upstream searcher lookup in DiffPresetDialog::update_tree,
// UnsavedChangesDialog.cpp:2126-2138: category_local/group_local/label_local).
// Resolved from the option model that owns the compared preset category.
// Keys outside the model fall back to a generic bucket so every dirty option
// stays visible: the Qt6 schemas only cover a subset of the preset store, and
// the upstream searcher-less skip would hide most real diffs.
struct DiffOptionMeta
{
  QString category;
  QString group;
  QString label;
};

DiffOptionMeta diffOptionMeta(ConfigOptionModel *model, const QString &key)
{
  DiffOptionMeta meta;
  meta.category = QObject::tr("其他");
  meta.group = QObject::tr("参数");
  meta.label = key;

  if (!model)
    return meta;
  const int index = model->indexOfKey(key);
  if (index < 0)
    return meta;

  QString category = model->optCategory(index);
  if (category.isEmpty())
    category = model->optPage(index);
  if (!category.isEmpty())
    meta.category = category;

  const QString group = model->optGroup(index);
  if (!group.isEmpty())
    meta.group = group;

  const QVariant displayLabel = model->index(index, 0).data(ConfigOptionModel::DisplayLabelRole);
  if (displayLabel.isValid() && !displayLabel.toString().isEmpty())
    meta.label = displayLabel.toString();
  return meta;
}
} // namespace

// Phase 154 (CLOS-01): structured diff variant — proxies to
// PresetService::comparePresets (the Phase 149 primitive) and enriches
// each {key, valueA, valueB, status} row with the presentation data the
// PresetDiffDialog tree groups by (upstream DiffViewCtrl::Append input):
//   category/group/label   — searcher-equivalent metadata (diffOptionMeta)
//   valueA/valueB          — 30-char short display strings (diffShortString)
//   fullValueA/fullValueB  — untruncated values for FullCompareDialog
//   isLong                 — truncated/multiline row opens the full-compare
//                            sub dialog (upstream ItemData::is_long)
// The legacy QStringList overload above stays for older callers; this variant
// is the one consumed by PresetDiffDialog.
QVariantList ConfigViewModel::comparePresetsDetailed(const QString &presetA, const QString &presetB) const
{
  if (!presetService_)
    return {};

  // Metadata source follows the compared preset category: a preset row always
  // holds two presets of the same category (printer/filament/print).
  ConfigOptionModel *metaModel = printOptions_;
  switch (presetService_->presetCategory(presetA))
  {
  case PresetService::PrinterCat:
    metaModel = machineOptions_;
    break;
  case PresetService::FilamentCat:
    metaModel = filamentOptions_;
    break;
  default:
    break;
  }

  QVariantList enriched;
  const int category = presetService_->presetCategory(presetA);
  QVariantList rows = presetService_->comparePresets(presetA, presetB);
  // The extruder count is derived, not a serialized printer option.
  if (category == PresetService::PrinterCat && presetService_->presetCategory(presetB) == category) {
    const int left = extruderCountFromValues(presetService_->presetValues(presetA));
    const int right = extruderCountFromValues(presetService_->presetValues(presetB));
    rows.removeIf([](const QVariant &row) { return row.toMap().value("key") == "extruders_count"; });
    if (left != right)
      rows.prepend(QVariantMap{{"key", "extruders_count"}, {"valueA", left}, {"valueB", right},
                               {"status", "changed"}});
  }
  enriched.reserve(rows.size());
  for (const QVariant &entry : rows)
  {
    QVariantMap row = entry.toMap();
    const QString key = row.value(QStringLiteral("key")).toString();
    row.insert("transferable", row.value("status") != "added" && transferableOption(category, key));
    const QString fullA = row.value(QStringLiteral("valueA")).toString();
    const QString fullB = row.value(QStringLiteral("valueB")).toString();
    const QString shortA = diffShortString(fullA);
    const QString shortB = diffShortString(fullB);

    row.insert(QStringLiteral("valueA"), shortA);
    row.insert(QStringLiteral("valueB"), shortB);
    row.insert(QStringLiteral("fullValueA"), fullA);
    row.insert(QStringLiteral("fullValueB"), fullB);
    row.insert(QStringLiteral("isLong"), shortA != fullA || shortB != fullB);

    const DiffOptionMeta meta = diffOptionMeta(metaModel, key);
    row.insert(QStringLiteral("category"), meta.category);
    row.insert(QStringLiteral("group"), meta.group);
    row.insert(QStringLiteral("label"), meta.label);
    enriched.append(row);
  }
  return enriched;
}

bool ConfigViewModel::presetIsReadOnly(const QString &presetName) const
{
  return presetService_ && presetService_->isReadOnlyPreset(presetName);
}

void ConfigViewModel::autoMatchFilament()
{
  // 对齐上游 PresetBundle::update_compatible
  // 切换打印机后，自动选择兼容的耗材预设（基于 nozzle diameter / max_temp 匹配）
  if (!presetService_)
    return;

  const QString compatible = presetService_->findCompatibleFilament(currentPrinterPreset_);
  if (!compatible.isEmpty() && compatible != currentFilamentPreset_)
  {
    currentFilamentPreset_ = compatible;
    presetService_->setSelectedPresetForCategory(PresetService::FilamentCat, compatible);
    mergePresetHierarchy();
  }
  emit stateChanged();
}

bool ConfigViewModel::isCurrentFilamentCompatible() const
{
  if (!presetService_)
    return true;
  return presetService_->isPresetCompatibleWithPrinter(PresetService::FilamentCat,
                                                       currentFilamentPreset_,
                                                       currentPrinterPreset_);
}

bool ConfigViewModel::isFilamentCompatible(const QString &filamentName) const
{
  if (!presetService_)
    return true;
  return presetService_->isPresetCompatibleWithPrinter(PresetService::FilamentCat,
                                                       filamentName,
                                                       currentPrinterPreset_);
}

bool ConfigViewModel::canUseCurrentPresetCombination() const
{
  return currentPresetCombinationValid();
}

QString ConfigViewModel::presetActionBlocker(int category, const QString &presetName, const QString &action) const
{
  return presetService_ ? presetService_->presetActionBlocker(category, presetName, action) : QString();
}

void ConfigViewModel::setLayerHeight(double v)
{
  // A programmatic override supplies an explicit value. It can keep an
  // advisory outlier but must obey the same mandatory minimum as a field.
  const auto decision = requestLayerHeightEdit(v);
  if (!decision.isEmpty())
    resolveLayerHeightEdit(decision.value(QStringLiteral("token")).toUInt(), false);
}

QVariantMap ConfigViewModel::requestLayerHeightEdit(double requestedMm)
{
  pendingLayerHeight_.reset();
  if (!qIsFinite(requestedMm))
    return {};
  // optValue reads the entire unprojected vector including unsaved edits.
  const auto decision = LayerHeightEditPolicy::evaluate(requestedMm,
      machineOptions_->optionValueForKey(QStringLiteral("min_layer_height")),
      machineOptions_->optionValueForKey(QStringLiteral("max_layer_height")));
  if (decision.action != LayerHeightEditPolicy::Action::RequireAdjustment && qFuzzyCompare(layerHeight(), requestedMm))
    return {};
  if (decision.action == LayerHeightEditPolicy::Action::Commit) {
    printOptions_->setValueForKey(QStringLiteral("layer_height"), requestedMm);
    return {};
  }

  // Do not invalidate a slice or publish an intermediate value while the
  // user is choosing. A newer edit supersedes any open warning.
  const bool mandatory = decision.action == LayerHeightEditPolicy::Action::RequireAdjustment;
  const quint32 token = ++nextLayerHeightToken_;
  pendingLayerHeight_ = PendingLayerHeight{token, requestedMm, decision.heightMm, mandatory};
  return {{QStringLiteral("token"), token}, {QStringLiteral("height"), decision.heightMm},
          {QStringLiteral("mandatory"), mandatory}};
}

bool ConfigViewModel::resolveLayerHeightEdit(quint32 token, bool adjust)
{
  if (!pendingLayerHeight_ || pendingLayerHeight_->token != token)
    return false;
  const PendingLayerHeight edit = *pendingLayerHeight_;
  pendingLayerHeight_.reset();
  const double height = (edit.mandatory || adjust) ? edit.adjusted : edit.requested;
  if (!qFuzzyCompare(layerHeight(), height))
    printOptions_->setValueForKey(QStringLiteral("layer_height"), height);
  return true;
}
void ConfigViewModel::setPrintSpeed(int v)
{
  if (printSpeed_ == v)
    return;
  printSpeed_ = v;
  emit stateChanged();
  emit sliceAffectingConfigChanged();
}
void ConfigViewModel::setSupportEnabled(bool v)
{
  if (supportEnabled_ == v)
    return;
  supportEnabled_ = v;
  emit stateChanged();
  emit sliceAffectingConfigChanged();
}
void ConfigViewModel::setInfillDensity(int v)
{
  if (infillDensity_ == v)
    return;
  infillDensity_ = v;
  emit stateChanged();
  emit sliceAffectingConfigChanged();
}
void ConfigViewModel::setNozzleTemp(int v)
{
  if (nozzleTemp_ == v)
    return;
  nozzleTemp_ = v;
  emit stateChanged();
  emit sliceAffectingConfigChanged();
}
void ConfigViewModel::setBedTemp(int v)
{
  if (bedTemp_ == v)
    return;
  bedTemp_ = v;
  emit stateChanged();
  emit sliceAffectingConfigChanged();
}
void ConfigViewModel::setWallCount(int v)
{
  if (wallCount_ == v)
    return;
  wallCount_ = v;
  emit stateChanged();
  emit sliceAffectingConfigChanged();
}
void ConfigViewModel::setEnableBrim(bool v)
{
  if (enableBrim_ == v)
    return;
  enableBrim_ = v;
  emit stateChanged();
  emit sliceAffectingConfigChanged();
}

void ConfigViewModel::activateGlobalScope()
{
  settingsScope_ = QStringLiteral("global");
  settingsTargetObjectIndex_ = -1;
  settingsTargetVolumeIndex_ = -1;
  applyScopeValues();
  emit stateChanged();
}

void ConfigViewModel::activateObjectScope(const QString &targetType, const QString &targetName, int objectIndex, int volumeIndex)
{
  settingsTargetType_ = targetType;
  settingsTargetName_ = targetName;
  settingsTargetObjectIndex_ = objectIndex;
  settingsTargetVolumeIndex_ = volumeIndex;
  settingsTargetPlateIndex_ = -1;
  // Distinguish volume scope from object scope (对齐上游 Tab scope semantics)
  if (targetName.isEmpty())
    settingsScope_ = QStringLiteral("global");
  else if (volumeIndex >= 0)
    settingsScope_ = QStringLiteral("volume");
  else
    settingsScope_ = QStringLiteral("object");
  applyScopeValues();
  emit stateChanged();
}

void ConfigViewModel::activatePlateScope(int plateIndex)
{
  settingsScope_ = QStringLiteral("plate");
  settingsTargetPlateIndex_ = plateIndex;
  settingsTargetObjectIndex_ = -1;
  settingsTargetVolumeIndex_ = -1;
  settingsTargetType_ = QStringLiteral("plate");
  settingsTargetName_ = tr("骞虫澘 %1").arg(plateIndex + 1);
  applyScopeValues();
  emit stateChanged();
}

bool ConfigViewModel::requestCurrentPrinterPreset(const QString &name)
{
  // v5.16 (PSET2-05): accept both plain and decorated (combo display) names.
  const QString plain = plainPresetName(name);
  if (presetService_ && presetService_->presetCategory(plain) != PresetService::PrinterCat) {
    lastPresetError_ = tr("The selected printer preset is unavailable.");
    emit stateChanged();
    return false;
  }
  if (plain == currentPrinterPreset_)
    return true;
  if (queuePendingAction(QStringLiteral("switch-printer-preset"), plain))
  {
    setCurrentPrinterPreset(plain);
    return true;
  }
  return false;
}

bool ConfigViewModel::requestCurrentFilamentPreset(const QString &name)
{
  const QString plain = plainPresetName(name);
  if (presetService_ && presetService_->presetCategory(plain) != PresetService::FilamentCat) {
    lastPresetError_ = tr("The selected filament preset is unavailable.");
    emit stateChanged();
    return false;
  }
  if (queuePendingAction(QStringLiteral("switch-filament-preset"), plain))
  {
    setCurrentFilamentPreset(plain);
    return true;
  }
  return false;
}

QString ConfigViewModel::filamentPresetForSlot(int slot) const
{
  // Slot 0 is the global selection; slots 1..N index filamentSlotPresets_.
  if (slot <= 0)
    return currentFilamentPreset_;
  if (slot - 1 < filamentSlotPresets_.size())
    return filamentSlotPresets_.at(slot - 1);
  return currentFilamentPreset_;
}

QStringList ConfigViewModel::filamentSlotPresetNames() const
{
  const int n = filamentSlotCount();
  QStringList out;
  out.reserve(n);
  for (int i = 0; i < n; ++i)
    out.append(filamentPresetForSlot(i));
  return out;
}

bool ConfigViewModel::requestFilamentPresetForSlot(int slot, const QString &name)
{
  if (slot >= int(MAXIMUM_EXTRUDER_NUMBER) || isMixedFilamentSlot(slot))
    return false;
  const QString plain = plainPresetName(name);
  if (slot <= 0)
  {
    const auto previous = currentFilamentPreset_;
    const bool switched = requestCurrentFilamentPreset(plain);
    // A new preset brings its own colour (upstream sets the slot colour from
    // the selected preset's default_filament_colour).
    if (switched && (previous != currentFilamentPreset_ || !filamentSlotColours_.value(0).isEmpty()))
    {
      if (!filamentSlotColours_.isEmpty())
        filamentSlotColours_[0].clear();
      refreshDependentMixes(0);
      refreshDynamicEnumOptions();
      emit stateChanged();
      emit sliceAffectingConfigChanged();
    }
    return switched;
  }
  // Switching an additional slot leaves the edited primary preset intact.
  if (slot >= physicalFilamentSlotCount())
    setExtruderCount(filamentSlotCount() + slot + 1 - physicalFilamentSlotCount());
  if (slot >= physicalFilamentSlotCount())
    return false;
  if (filamentSlotPresets_.at(slot - 1) == plain)
    return true;
  filamentSlotPresets_[slot - 1] = plain;
  if (slot <= additionalFilamentEdits_.size())
    additionalFilamentEdits_[slot - 1].clear();
  if (slot < filamentSlotColours_.size())
    filamentSlotColours_[slot].clear();
  refreshDependentMixes(slot);
  refreshDynamicEnumOptions();
  emit stateChanged();
  // A per-slot preset change alters the effective multi-material config.
  emit sliceAffectingConfigChanged();
  return true;
}

ConfigViewModel::FilamentSlots ConfigViewModel::filamentSlots() const
{
  FilamentSlots state{currentFilamentPreset_, filamentSlotPresets_, filamentSlotColours_,
                      filamentMixedFlags_, filamentMixedComponents_,
                      filamentMixedSublayerRatios_, filamentMixedGradientFlags_,
                      filamentMixedGradientRange_, filamentMixedGradientCurve_,
                      filamentMixedGradientPerPart_, std::nullopt, additionalFilamentEdits_,
                      printPresetValues_.value("flush_volumes_matrix"),
                      printPresetValues_.value("flush_volumes_vector"), filamentMixedSources_, std::nullopt};
  if (tierHasHandEdits(QStringLiteral("filament")))
    state.primaryEdits = filamentPresetValues_;
  return state;
}

void ConfigViewModel::restoreFilamentSlots(const FilamentSlots &state)
{
  const bool primaryChanged = currentFilamentPreset_ != state.primaryPreset;
  currentFilamentPreset_ = state.primaryPreset;
  filamentSlotPresets_ = state.additionalPresets;
  additionalFilamentEdits_ = state.additionalEdits;
  const auto restoreColumn = [&](const QString &key, const QVariant &value) {
    if (value.isValid())
      printPresetValues_.insert(key, value);
    else
      printPresetValues_.remove(key);
  };
  restoreColumn("flush_volumes_matrix", state.flushMatrix);
  restoreColumn("flush_volumes_vector", state.flushVolumes);
  filamentSlotColours_ = state.colours;
  filamentMixedFlags_ = state.mixedFlags;
  filamentMixedComponents_ = state.mixedComponents;
  filamentMixedSublayerRatios_ = state.mixedSublayerRatios;
  filamentMixedGradientFlags_ = state.mixedGradientFlags;
  filamentMixedGradientRange_ = state.mixedGradientRange;
  filamentMixedGradientCurve_ = state.mixedGradientCurve;
  filamentMixedGradientPerPart_ = state.mixedGradientPerPart;
  filamentMixedSources_ = state.mixedSources;
  if (state.sublayerOverride) {
    restoreColumn("enable_mixed_color_sublayer", *state.sublayerOverride);
    const QString tier = QStringLiteral("print");
    if (printPresetValues_ == selectedPresetValuesForTier(tier))
      clearTierHandEdited(tier);
    else
      markTierHandEdited(tier);
  }
  // Mid-migration snapshots can carry short metadata; resize keeps the
  // per-slot arrays aligned with the restored slot vector.
  resizeMixedMetadata(filamentSlotCount());
  if (primaryChanged || state.primaryEdits.has_value() != tierHasHandEdits(QStringLiteral("filament"))
      || (state.primaryEdits && *state.primaryEdits != filamentPresetValues_))
  {
    // Sidebar::delete_filament (Plater.cpp:5860) selects the new primary
    // preset after deletion. Undo must also restore its unsaved edit layer.
    if (presetService_)
      presetService_->setSelectedPresetForCategory(PresetService::FilamentCat, currentFilamentPreset_);
    const QString tier = QStringLiteral("filament");
    if (state.primaryEdits)
    {
      filamentPresetValues_ = *state.primaryEdits;
      markTierHandEdited(tier);
    }
    else
    {
      filamentPresetValues_ = selectedPresetValuesForTier(tier);
      clearTierHandEdited(tier);
    }
  }
  mergePresetHierarchy();
  refreshPendingMixes();
  // A shrinking restore can strand selectors past the last slot; bring the
  // edited global values back in range before the candidates re-render.
  repairOutOfRangeFilamentSlotKeys(filamentSlotCount());
  refreshFilamentSlotCompatibility();
  refreshDynamicEnumOptions();
  emit stateChanged();
  emit sliceAffectingConfigChanged();
}

bool ConfigViewModel::removeFilamentSlotAt(int slot)
{
  if (filamentSlotCount() <= 1 || slot < 0 || slot >= filamentSlotCount()
      || (!isMixedFilamentSlot(slot) && physicalFilamentSlotCount() <= 1))
    return false;

  // Check the directed flush layout before changing any recipe metadata.
  auto matrix = printPresetValues_.value("flush_volumes_matrix");
  auto volumes = printPresetValues_.value("flush_volumes_vector");
  if (!OWzx::remapProjectFlushSlots(matrix, volumes, filamentSlotCount(), slot, -1, globalOptionValues_))
    return false;
  // v2.5.3 B4: the mixed metadata follows the same removal (upstream
  // PresetBundle::update_num_filaments: a physical delete remaps component
  // references first — component == del -> 0 sentinel, > del -> -1 — then
  // every mixed array erases the column). The erase runs against the live
  // member arrays while the slot count still includes the removed slot, so
  // the remap and bounds see the pre-delete shape.
  eraseMixedSlot(slot);

  auto state = filamentSlots();
  state.flushMatrix = std::move(matrix);
  state.flushVolumes = std::move(volumes);
  if (slot == 0)
  {
    // Rebase the surviving slots on their new primary. Slots sharing a
    // preset normally follow its live edits, but promoting a different
    // slot must preserve each survivor's effective values.
    const auto before = slotFilamentPresetValues();
    state.primaryPreset = state.additionalPresets.takeFirst();
    if (state.primaryPreset != currentFilamentPreset_)
      state.primaryEdits.reset();
    if (!state.additionalEdits.isEmpty() && !state.additionalEdits.first().isEmpty())
      state.primaryEdits = before.at(1);
    state.additionalEdits.resize(before.size() - 1);
    for (int i = 2; i < before.size(); ++i) {
      const auto &name = state.additionalPresets.at(i - 2);
      if (name != state.primaryPreset && name != currentFilamentPreset_)
        continue;
      const auto base = name == state.primaryPreset ? before.at(1)
                      : presetService_ ? presetService_->presetValues(name) : QHash<QString, QVariant>{};
      auto &edits = state.additionalEdits[i - 1];
      edits.clear();
      const auto &values = before.at(i);
      for (auto it = values.cbegin(); it != values.cend(); ++it)
        if (it.value() != base.value(it.key()))
          edits.insert(it.key(), it.value());
    }
  }
  else
    state.additionalPresets.removeAt(slot - 1);
  const int editIndex = std::max(0, slot - 1);
  if (editIndex < state.additionalEdits.size())
    state.additionalEdits.removeAt(editIndex);
  if (slot < state.colours.size())
    state.colours.removeAt(slot);
  restoreFilamentSlots(state);
  return true;
}

bool ConfigViewModel::isFilamentCompatibleForSlot(int slot) const
{
  return isFilamentCompatible(filamentPresetForSlot(slot));
}

bool ConfigViewModel::insertPhysicalFilamentSlots(int count)
{
  const int total = filamentSlotCount();
  const int insertAt = physicalFilamentSlotCount();
  if (count <= 0 || insertAt < 1 || count > int(MAXIMUM_EXTRUDER_NUMBER) - total)
    return false;
  if (!OWzx::insertProjectFlushSlots(printPresetValues_, globalOptionValues_, total, insertAt, count))
    return false;
  // Presets omit the primary slot. All other columns include it. The
  // insert position is the same physical/mixed boundary as Plater.cpp:5949.
  additionalFilamentEdits_.resize(total - 1);
  additionalFilamentEdits_.insert(insertAt - 1, count, {});
  filamentSlotPresets_.insert(insertAt - 1, count, currentFilamentPreset_);
  for (QStringList *column : {&filamentSlotColours_, &filamentMixedFlags_,
                              &filamentMixedComponents_, &filamentMixedSublayerRatios_,
                              &filamentMixedGradientFlags_, &filamentMixedGradientRange_,
                              &filamentMixedGradientCurve_, &filamentMixedGradientPerPart_,
                              &filamentMixedSources_})
  {
    column->resize(total);
    column->insert(insertAt, count, QString());
  }
  markTierHandEdited(QStringLiteral("printer"));
  updateMergedPresetValues();
  refreshFilamentSlotCompatibility();
  refreshDynamicEnumOptions();
  emit stateChanged();
  emit sliceAffectingConfigChanged();
  return true;
}

void ConfigViewModel::setExtruderCount(int count)
{
  const int target = qBound(1, count, int(MAXIMUM_EXTRUDER_NUMBER));
  // Standalone preset editing has no project coordinator. A bound editor
  // must also shift assignments, paint, plate maps and the undo stack.
  while (filamentSlotCount() > target)
  {
    const int physical = physicalFilamentSlotCount();
    const int removeAt = physical > 1 ? physical - 1 : filamentSlotCount() - 1;
    if (!(m_editorVm ? m_editorVm->deleteFilamentSlot(removeAt) : removeFilamentSlotAt(removeAt)))
      return;
  }
  if (!m_editorVm && filamentSlotCount() < target)
    insertPhysicalFilamentSlots(target - filamentSlotCount());
  while (m_editorVm && filamentSlotCount() < target)
    if (!m_editorVm->addFilamentSlot())
      return;
}

bool ConfigViewModel::resizePrinterExtruders(QHash<QString, QVariant> &values, int target)
{
  if (target < 1 || target > 16)
    return false;
  // Upstream Tab printer flow calls DynamicPrintConfig::set_num_extruders,
  // which (a) resizes extruder_variant_list to the new count padded with the
  // first entry, (b) rebuilds the flattened printer_extruder_id /
  // printer_extruder_variant columns from it, and (c) resizes every
  // per-extruder vector to its variant-aware width
  // (DynamicPrintConfig::get_parameter_size: variant_1 keys -> flattened
  // variant count, variant_2 machine-limit keys -> count x 2, the rest ->
  // extruder count), padding with the first value. Reuse that transform
  // verbatim on an engine config seeded with the current printer values so
  // the UI columns, the option models and the slicing assembly all share
  // one shape; the previous hand resize to `count` truncated every
  // variant-bearing vector of multi-variant presets.
  const auto toVariantList = [](const QVariant &raw) -> QVariantList {
    if (raw.typeId() == QMetaType::QVariantList)
      return raw.toList();
    if (raw.typeId() == QMetaType::QStringList)
    {
      QVariantList out;
      const QStringList strs = raw.toStringList();
      out.reserve(strs.size());
      for (const QString &str : strs)
        out.append(str);
      return out;
    }
    if (raw.isValid() && !raw.isNull())
      return QVariantList{raw};
    return {};
  };
  const auto optionToVariant = [](const Slic3r::ConfigOption *opt) -> QVariant {
    if (const auto *floats = dynamic_cast<const Slic3r::ConfigOptionFloats *>(opt))
    {
      QVariantList out;
      out.reserve(floats->values.size());
      for (double v : floats->values)
        out.append(v);
      return out;
    }
    if (const auto *ints = dynamic_cast<const Slic3r::ConfigOptionInts *>(opt))
    {
      QVariantList out;
      out.reserve(ints->values.size());
      for (int v : ints->values)
        out.append(v);
      return out;
    }
    if (const auto *strings = dynamic_cast<const Slic3r::ConfigOptionStrings *>(opt))
    {
      QStringList out;
      out.reserve(strings->values.size());
      for (const std::string &v : strings->values)
        out.append(QString::fromStdString(v));
      return out;
    }
    if (const auto *bools = dynamic_cast<const Slic3r::ConfigOptionBools *>(opt))
    {
      QVariantList out;
      out.reserve(bools->values.size());
      for (bool v : bools->values)
        out.append(v);
      return out;
    }
    if (const auto *floatOpt = dynamic_cast<const Slic3r::ConfigOptionFloat *>(opt))
      return floatOpt->value;
    if (const auto *intOpt = dynamic_cast<const Slic3r::ConfigOptionInt *>(opt))
      return intOpt->value;
    if (const auto *stringOpt = dynamic_cast<const Slic3r::ConfigOptionString *>(opt))
      return QString::fromStdString(stringOpt->value);
    return {};
  };

  try
  {
    Slic3r::DynamicPrintConfig config = Slic3r::DynamicPrintConfig::full_print_config();
    // extruder_variant_list is not part of FullPrintConfig defaults:
    // upstream extend_extruder_variant creates it on demand. Seed it here
    // so injectPresetConfig can apply the preset's own variant list
    // instead of the hard-coded single-variant default.
    if (!config.has("extruder_variant_list"))
      config.set_key_value("extruder_variant_list", new Slic3r::ConfigOptionStrings());
    OWzx::SliceConfigBuilder::injectPresetConfig(config, values);
    // extend_extruder_variant resizes extruder_variant_list using itself as
    // the padding source; a preset carrying an empty list would dereference
    // an empty vector. Upstream presets always carry at least the default
    // variant — seed it when missing/empty.
    if (auto *variantList = config.option<Slic3r::ConfigOptionStrings>("extruder_variant_list");
        variantList && variantList->values.empty())
      variantList->values.emplace_back("Direct Drive Standard");
    config.set_num_extruders(static_cast<unsigned int>(target));

    std::set<std::string> keys;
    for (const std::string &key : Slic3r::print_config_def.extruder_option_keys())
    {
      if (key == "default_filament_profile")
        continue;  // upstream never resizes this key (Dependencies page)
      keys.insert(key);
    }
    for (const std::string &key : Slic3r::printer_options_with_variant_2)
      keys.insert(key);
    keys.insert("extruder_variant_list");
    keys.insert("printer_extruder_id");
    keys.insert("printer_extruder_variant");

    for (const std::string &key : keys)
    {
      const Slic3r::ConfigOption *opt = config.option(key, false);
      if (!opt)
        continue;
      const QVariant resized = optionToVariant(opt);
      if (!resized.isValid())
        continue;
      const QString qkey = QString::fromStdString(key);
      const bool hadKey = values.contains(qkey);
      if (hadKey && toVariantList(values.value(qkey)) == toVariantList(resized))
        continue;
      values.insert(qkey, resized);
    }
  }
  catch (const std::exception &exception)
  {
    qWarning() << "[ConfigViewModel] set_num_extruders failed:" << exception.what();
    return false;
  }
  return true;
}

void ConfigViewModel::setPrinterExtruderCount(int count)
{
  const int target = qBound(1, count, 16);

  auto resized = printerPresetValues_;
  if (!resizePrinterExtruders(resized, target))
    return;
  bool anyChanged = resized != printerPresetValues_;
  printerPresetValues_ = std::move(resized);
  if (anyChanged && !applyingDerivedValues_)
    markTierHandEdited(QStringLiteral("printer"));

  // Expand per-slot filaments to cover all configured extruders.
  if (physicalFilamentSlotCount() < target)
  {
    setExtruderCount(filamentSlotCount() + target - physicalFilamentSlotCount());
    anyChanged = true;
  }

  if (!anyChanged)
    return;

  updateMergedPresetValues();
  applyScopeValues();
  // A shrink strands selectors past the new last slot (upstream
  // reset_invalid_filament); repair after the scope pass so the repaired
  // values propagate through one more merge.
  repairOutOfRangeFilamentSlotKeys(filamentSlotCount());
  refreshDynamicEnumOptions();
  emit stateChanged();
  emit sliceAffectingConfigChanged();
}

namespace
{
// Upstream TabPrinter::update_input_shaper_menu trigger (Tab.cpp:6705-6711):
// the G-code dialect of the edited printer preset. The stored form is the
// def enum_values key ("marlin"/"klipper"/...); the combo-index resolution
// through the printer model also absorbs label / legacy-index forms.
Slic3r::GCodeFlavor printerGCodeFlavor(const QHash<QString, QVariant> &printerValues,
                                       const ConfigOptionModel *machineOptions)
{
  Slic3r::GCodeFlavor flavor = Slic3r::gcfMarlinLegacy;  // def default (index 0)
  if (!machineOptions)
    return flavor;
  const int row = machineOptions->indexOfKey(QStringLiteral("gcode_flavor"));
  if (row < 0)
    return flavor;
  const QStringList keys = machineOptions->optEnumValuesList(row);
  const int idx = machineOptions->enumIndexOf(row, printerValues.value(QStringLiteral("gcode_flavor")));
  if (idx < 0 || idx >= keys.size())
    return flavor;
  const auto &keyMap = Slic3r::ConfigOptionEnum<Slic3r::GCodeFlavor>::get_enum_values();
  const auto it = keyMap.find(keys.at(idx).toStdString());
  if (it != keyMap.end())
    flavor = static_cast<Slic3r::GCodeFlavor>(it->second);
  return flavor;
}

// Inject the three keys DynamicPrintConfig::get_filament_type reads
// (PrintConfig.cpp:10707-10780) from one slot preset's stored values.
void injectFilamentTypeKeys(Slic3r::DynamicPrintConfig &config, const QHash<QString, QVariant> &values)
{
  auto addStrings = [&values](Slic3r::DynamicPrintConfig &cfg, const char *key) {
    const QVariant raw = values.value(QLatin1String(key));
    QStringList entries;
    if (raw.typeId() == QMetaType::QStringList)
      entries = raw.toStringList();
    else if (raw.typeId() == QMetaType::QVariantList)
      for (const QVariant &item : raw.toList())
        entries.append(item.toString());
    else if (raw.isValid() && !raw.isNull())
      entries.append(raw.toString());
    if (entries.isEmpty())
      return;
    auto *opt = new Slic3r::ConfigOptionStrings();
    opt->values.reserve(entries.size());
    for (const QString &entry : entries)
      opt->values.push_back(entry.toStdString());
    cfg.set_key_value(key, opt);
  };
  addStrings(config, "filament_type");
  addStrings(config, "filament_id");
  const QVariant rawSupport = values.value(QStringLiteral("filament_is_support"));
  if (rawSupport.isValid() && !rawSupport.isNull())
  {
    auto *opt = new Slic3r::ConfigOptionBools();
    const auto appendBool = [&opt](const QVariant &item) {
      if (item.typeId() == QMetaType::Bool)
        opt->values.push_back(item.toBool() ? 1 : 0);
      else if (item.typeId() == QMetaType::QString)
        opt->values.push_back(item.toString() == QLatin1String("1") ? 1 : 0);
      else
        opt->values.push_back(item.toBool() ? 1 : 0);
    };
    if (rawSupport.typeId() == QMetaType::QVariantList || rawSupport.typeId() == QMetaType::QStringList)
    {
      for (const QVariant &item : rawSupport.toList())
        appendBool(item);
    }
    else
      appendBool(rawSupport);
    config.set_key_value("filament_is_support", opt);
  }
}
} // namespace

QString ConfigViewModel::filamentTypeForPreset(const QString &presetName) const
{
  const auto cached = filamentTypeByPreset_.constFind(presetName);
  if (cached != filamentTypeByPreset_.constEnd())
    return cached.value();
  QString display;
  if (presetService_ && !presetName.isEmpty())
  {
    try
    {
      Slic3r::DynamicPrintConfig config;
      injectFilamentTypeKeys(config, presetService_->presetValues(presetName));
      std::string type;
      config.get_filament_type(type, 0);
      display = QString::fromStdString(type);
    }
    catch (const std::exception &e)
    {
      qWarning() << "[ConfigViewModel] filament type lookup failed:" << e.what();
    }
  }
  filamentTypeByPreset_.insert(presetName, display);
  return display;
}

void ConfigViewModel::repairOutOfRangeFilamentSlotKeys(int newSlotCount)
{
  if (newSlotCount <= 0)
    return;
  auto values = filamentSlotKeyValues();
  bool changed = false;
  for (auto it = values.begin(); it != values.end(); ++it)
  {
    if (it.value().toInt() <= newSlotCount)
      continue;
    it.value() = 0;
    changed = true;
  }
  if (changed)
    applyFilamentSlotKeyValues(values);
}

void ConfigViewModel::refreshDynamicEnumOptions()
{
  // Filament slot tables (upstream DynamicFilamentList): labels are the
  // preset's filament display type from the engine, values are 1-based slot
  // numbers, colors are the effective slot colours.
  const int count = filamentSlotCount();
  QStringList slotTypes;
  QStringList slotColours;
  slotTypes.reserve(count);
  slotColours.reserve(count);
  for (int slot = 0; slot < count; ++slot)
  {
    slotTypes.append(filamentTypeForPreset(filamentPresetForSlot(slot)));
    slotColours.append(filamentColourForSlot(slot));
  }
  // v2.5.3 B4: real mixed-slot flags from the project metadata. The physical
  // filter (support/wipe selectors) skips the virtual blended slots, the
  // per-feature *_filament_id tables list every slot (upstream
  // DynamicFilamentList physical_only, Plater.cpp:1390-1391).
  const QBitArray mixedSlots = mixedSlotsBitArray();
  const DynamicEnumCandidates::Candidates fullList =
      DynamicEnumCandidates::filamentSlots(slotTypes, slotColours, mixedSlots, /*physicalOnly=*/false);
  const DynamicEnumCandidates::Candidates physicalList =
      DynamicEnumCandidates::filamentSlots(slotTypes, slotColours, mixedSlots, /*physicalOnly=*/true);

  for (const DynamicEnumCandidates::Binding &binding : DynamicEnumCandidates::bindings())
  {
    const QString key = QString::fromLatin1(binding.key);
    switch (binding.source)
    {
    case DynamicEnumCandidates::Source::FilamentSlots:
      printOptions_->setDynamicEnumOptions(key, fullList.labels, fullList.values, fullList.colors,
                                           fullList.intValues, fullList.openEnum);
      break;
    case DynamicEnumCandidates::Source::PhysicalFilamentSlots:
      printOptions_->setDynamicEnumOptions(key, physicalList.labels, physicalList.values,
                                           physicalList.colors, physicalList.intValues,
                                           physicalList.openEnum);
      break;
    case DynamicEnumCandidates::Source::ShaperTypesForFlavor:
    {
      if (!machineOptions_)
        break;
      const int row = machineOptions_->indexOfKey(key);
      if (row < 0)
        break;
      // PrintConfig.cpp provides identical source labels and keys for
      // shaper types. The option model translates the allowed subset.
      const auto allowed =
          DynamicEnumCandidates::shaperTypes(printerGCodeFlavor(printerPresetValues_, machineOptions_));
      machineOptions_->setDynamicEnumOptions(key, allowed.values, allowed.values, allowed.colors,
                                             allowed.intValues, allowed.openEnum);
      // Tab.cpp:6652-6660: a stored value outside the dialect resets to the
      // first allowed entry, through the same path as a hand edit. The
      // membership probe resolves the stored key / zh-label / legacy-index
      // forms explicitly -- enumIndexOf's unmatched->0 fallback would mask
      // an invalid value as "the first entry".
      const QVariant storedValue = machineOptions_->optValue(row);
      QString currentKey;
      if (storedValue.typeId() == QMetaType::QString)
      {
        const int vi = machineOptions_->enumValueIndex(row, storedValue);
        if (vi >= 0 && vi < allowed.values.size())
          currentKey = allowed.values.at(vi);
      }
      else
      {
        bool ok = false;
        const int numeric = storedValue.toInt(&ok);
        if (ok && numeric >= 0 && numeric < allowed.values.size())
          currentKey = allowed.values.at(numeric);
      }
      if (allowed.values.isEmpty() || allowed.values.contains(currentKey))
        break;
      // Tab.cpp:6652-6660 applies through the config-manipulation path; here
      // the reset replays the hand-edit write path (model write -> tier map)
      // under the derived-write guard so it is not recorded as a user edit.
      applyingDerivedValues_ = true;
      machineOptions_->setEnumIndex(row, 0);
      applyingDerivedValues_ = false;
      if (applyingScopeValues_)
      {
        // Inside applyScopeValues the value-change signal is swallowed by
        // the re-entrancy guard, so the tier mapping is written here and one
        // follow-up pass re-runs the toggle rules on the reset value (same
        // pattern as the toggle-rule forced re-apply).
        printerPresetValues_.insert(key, machineOptions_->optValue(row));
        updateMergedPresetValues();
        reapplyAfterScopeValues_ = true;
      }
      // Outside it the optionValueChanged handler already ran the full
      // hand-edit path (tier mapping + merged values + applyScopeValues).
      break;
    }
    }
  }
}

QVariantMap ConfigViewModel::projectPresetMetadata() const
{
  // v5.16 (PSET2-06): preset selection state persisted with the project —
  // the tier preset ids plus the filament_presets slot vector (";"
  // separated, slot 0 mirrors the global selection; upstream stores the
  // vector in the 3MF config).
  QVariantMap overlay;
  overlay.insert(QStringLiteral("printer_preset_id"), currentPrinterPreset_);
  overlay.insert(QStringLiteral("filament_preset_id"), currentFilamentPreset_);
  overlay.insert(QStringLiteral("print_preset_id"), currentPrintPreset_);
  const auto slotList = slotFilamentPresetNames();
  overlay.insert(QStringLiteral("filament_presets"), PresetService::encodeFilamentSlots(slotList));
  // C6: the upstream project-config keys, so Orca/CP read the selection and
  // the per-slot colours back (PresetBundle s_project_options +
  // full_fff_config's *_settings_id). QStringList values are written as
  // ConfigOptionStrings.
  overlay.insert(QStringLiteral("printer_settings_id"), currentPrinterPreset_);
  overlay.insert(QStringLiteral("print_settings_id"), currentPrintPreset_);
  overlay.insert(QStringLiteral("filament_settings_id"), slotList);
  overlay.insert(QStringLiteral("filament_colour"), slotFilamentColours());
  // Saving, fingerprinting and slicing must see exactly the same columns,
  // even before the first edit creates explicit metadata for a physical roll.
  const auto mixed = mixedFilamentConfigOverlay();
  for (auto it = mixed.cbegin(); it != mixed.cend(); ++it)
    overlay.insert(it.key(), it.value());
  // Presentation provenance only. The seven native columns remain the
  // complete engine recipe and filament_colour is the saved prediction.
  if (std::any_of(filamentMixedSources_.cbegin(), filamentMixedSources_.cend(),
                  [](const QString &source) { return !source.isEmpty(); }))
    overlay.insert(QStringLiteral("owzx_mixed_color_source"), filamentMixedSources_);
  return overlay;
}

QStringList ConfigViewModel::selectedProjectPresetNames() const
{
  QStringList names{currentPrinterPreset_, currentPrintPreset_};
  names.append(slotFilamentPresetNames());
  return names;
}

QVariantList ConfigViewModel::projectEmbeddedPresets() const
{
  // Preserve the entire project library, including inactive presets and
  // filament slots. Keep shipping the selected profiles with the archive.
  QVariantList embed;
  if (!presetService_)
    return embed;
  QStringList names = selectedProjectPresetNames();
  auto library = presetService_->projectPresetNames();
  library.sort();
  names.append(library);
  names.removeDuplicates();
  for (const QString &name : std::as_const(names)) {
    if (name.isEmpty() || !presetService_->hasPreset(name))
      continue;
    QVariantMap entry;
    entry.insert(QStringLiteral("category"), presetService_->presetCategory(name));
    entry.insert(QStringLiteral("name"), name);
    QVariantMap values;
    const QHash<QString, QVariant> presetValues = presetService_->presetValues(name);
    for (auto it = presetValues.constBegin(); it != presetValues.constEnd(); ++it)
      values.insert(it.key(), it.value());
    entry.insert(QStringLiteral("values"), values);
    entry.insert(QStringLiteral("inherits"), presetService_->presetInherits(name));
    embed.append(entry);
  }
  return embed;
}

// Use the same slot identities, effective colours and normalized mixing
// settings as the writer. Only hash edits for additional slots, without
// constructing a full slicing configuration on every state change.
quint64 ConfigViewModel::projectPresetFingerprint() const
{
  // The service emits presetsChanged even for in-place edits (for
  // example a calibrated K in an embedded secondary filament). Cache
  // the digest only, never a parallel copy of the preset library.
  const auto selection = selectedProjectPresetNames();
  if (fingerprintSelection_ != selection) {
    QByteArray library;
    QDataStream out(&library, QIODevice::WriteOnly);
    out << projectEmbeddedPresets();
    embeddedFingerprint_ = qHash(library, 0);
    fingerprintSelection_ = selection;
  }
  QByteArray bytes;
  QDataStream stream(&bytes, QIODevice::WriteOnly);
  const auto writeValues = [&stream](const auto &values) {
    auto keys = values.keys();
    keys.sort();
    stream << quint64(keys.size());
    for (const auto &key : keys)
      stream << key << values.constFind(key).value();
  };
  writeValues(globalOptionValues_);
  stream << embeddedFingerprint_ << projectPresetMetadata();
  for (int i = 0; i < additionalFilamentEdits_.size() && i + 1 < filamentSlotCount(); ++i) {
    const auto &edits = additionalFilamentEdits_.at(i);
    if (!edits.isEmpty()) {
      stream << i;
      writeValues(edits);
    }
  }
  return qHash(bytes, 0);
}

QVariantMap ConfigViewModel::projectPresetConfigOverlay() const
{
  QVariantMap overlay = projectPresetMetadata();
  const auto slotList = overlay.value(QStringLiteral("filament_settings_id")).toStringList();
  // Carry the full effective parameter set (printer, filament, print tiers,
  // and project-imported values) through the shared overlay serializer while
  // keeping active GUI slot selections, colours, and mixed metadata on top.
  if (slotList.size() > 1) {
    OWzx::SliceConfigInputs inputs;
    inputs.mergedPresetConfig = globalOptionValues_;
    inputs.filamentSlotNames = slotList;
    inputs.filamentSlotValues = slotFilamentPresetValues();
    owzx::appendProjectConfigOverlay(overlay, OWzx::SliceConfigBuilder::projectFilamentValues(inputs));
  }
  owzx::appendProjectConfigOverlay(overlay, globalOptionValues_);
  return overlay;
}

bool ConfigViewModel::requestCurrentPrintPreset(const QString &name)
{
  const QString plain = plainPresetName(name);
  if (presetService_ && presetService_->presetCategory(plain) != PresetService::PrintCat) {
    lastPresetError_ = tr("The selected print preset is unavailable.");
    emit stateChanged();
    return false;
  }
  if (queuePendingAction(QStringLiteral("switch-print-preset"), plain))
  {
    setCurrentPrintPreset(plain);
    return true;
  }
  return false;
}

bool ConfigViewModel::requestGlobalScope()
{
  if (queuePendingAction(QStringLiteral("scope-global"), QString()))
  {
    activateGlobalScope();
    return true;
  }
  return false;
}

bool ConfigViewModel::requestObjectScope(const QString &targetType, const QString &targetName, int objectIndex, int volumeIndex)
{
  const QString action = QStringLiteral("scope-object:%1:%2:%3:%4")
      .arg(targetType, targetName)
      .arg(objectIndex)
      .arg(volumeIndex);
  if (queuePendingAction(action, QString()))
  {
    activateObjectScope(targetType, targetName, objectIndex, volumeIndex);
    return true;
  }
  return false;
}

bool ConfigViewModel::requestPlateScope(int plateIndex)
{
  if (queuePendingAction(QStringLiteral("scope-plate"), QString::number(plateIndex)))
  {
    activatePlateScope(plateIndex);
    return true;
  }
  return false;
}

void ConfigViewModel::setEditorViewModel(EditorViewModel *editorVm)
{
  if (m_editorVm == editorVm)
    return;
  if (m_editorSelectionConn)
    disconnect(m_editorSelectionConn);
  if (m_editorPlateConn)
    disconnect(m_editorPlateConn);
  m_editorVm = editorVm;
  if (m_editorVm)
  {
    m_editorSelectionConn = connect(
        m_editorVm, &EditorViewModel::selectionChanged, this,
        [this]() { syncScopeForCurrentSelection(false); });
    m_editorPlateConn = connect(
        m_editorVm, &EditorViewModel::currentPlateIndexChanged, this,
        [this]() { syncScopeForCurrentSelection(false); });
  }
}

bool ConfigViewModel::requestObjectsModeScope()
{
  if (settingsScope_ != QStringLiteral("global"))
    return true;
  return syncScopeForCurrentSelection(true);
}

bool ConfigViewModel::syncScopeForCurrentSelection(bool force)
{
  if (!m_editorVm)
    return false;
  const bool objectsMode = (settingsScope_ != QStringLiteral("global"));
  if (!objectsMode && !force)
    return false;
  if (m_editorVm->selectedObjectIndex() >= 0 && m_editorVm->canOpenSelectionSettings())
  {
    return requestObjectScope(m_editorVm->settingsTargetType(),
                              m_editorVm->settingsTargetName(),
                              m_editorVm->settingsTargetObjectIndex(), -1);
  }
  if (m_editorVm->currentPlateIndex() >= 0)
    return requestPlateScope(m_editorVm->currentPlateIndex());
  return false;
}

bool ConfigViewModel::activateTreeRowScope(int nodeType, int plateIndex, int sourceObjectIndex)
{
  if (settingsScope_ == QStringLiteral("global") || !m_editorVm)
    return false;
  if (nodeType == int(SceneTreeModel::NodePlate) && plateIndex >= 0)
    return requestPlateScope(plateIndex);
  if (nodeType == int(SceneTreeModel::NodeObject)
      && sourceObjectIndex >= 0
      && m_editorVm->canOpenSelectionSettings())
  {
    return requestObjectScope(m_editorVm->settingsTargetType(),
                              m_editorVm->settingsTargetName(),
                              m_editorVm->settingsTargetObjectIndex(), -1);
  }
  return false;
}

bool ConfigViewModel::requestSavePendingChanges()
{
  const QString tier = normalizedTier(
      pendingUnsavedTier_.isEmpty() ? activePresetTier_ : pendingUnsavedTier_);
  return requestSavePresetForTier(tier);
}

bool ConfigViewModel::requestDiscardPendingChanges()
{
  if (pendingUnsavedAction_ == QLatin1String("switch-printer-preset"))
    return applyPendingAction();
  const QString tier = normalizedTier(
      pendingUnsavedTier_.isEmpty() ? activePresetTier_ : pendingUnsavedTier_);
  const bool wasDirty = isPresetDirtyForTier(tier);
  if (tier == QStringLiteral("printer"))
    printerPresetValues_ = selectedPresetValuesForTier(tier);
  else if (tier == QStringLiteral("filament"))
    filamentPresetValues_ = selectedPresetValuesForTier(tier);
  else
    printPresetValues_ = selectedPresetValuesForTier(tier);
  clearTierHandEdited(tier);

  updateMergedPresetValues();
  applyScopeValues();
  emit stateChanged();
  if (wasDirty)
    emit sliceAffectingConfigChanged();
  return applyPendingAction();
}

bool ConfigViewModel::requestCancelPendingChanges()
{
  clearPendingAction();
  return true;
}

bool ConfigViewModel::beginUnsavedDialog(QObject *owner)
{
  // v5.16 (PSET2-03): re-entry gate — the first SettingsDialog listener to
  // call this owns the modal; the other two shared-configVm instances get
  // false and must not open theirs. The winner is recorded in
  // unsavedDialogOwner so a refused listener can surface the active dialog
  // instead of failing silently (settings-lifecycle fix).
  if (m_unsavedDialogActive)
    return false;
  m_unsavedDialogActive = true;
  m_unsavedDialogOwner = owner;
  emit stateChanged();
  return true;
}

void ConfigViewModel::endUnsavedDialog()
{
  if (!m_unsavedDialogActive)
    return;
  m_unsavedDialogActive = false;
  m_unsavedDialogOwner = nullptr;
  emit stateChanged();
}

bool ConfigViewModel::transferPendingChanges(const QStringList &keys)
{
  // v5.16 (PSET2-03): upstream Transfer (UnsavedChangesDialog.cpp:1087,
  // 2380) — move the selected modified keys onto the pending target preset,
  // leave the source preset unsaved, then proceed with the pending switch.
  if (!presetService_ || pendingUnsavedAction_.isEmpty() ||
      !pendingUnsavedAction_.startsWith(QStringLiteral("switch-")))
    return false;

  const QString target = pendingUnsavedTarget_;
  if (target.isEmpty() || !presetService_->hasPreset(target) ||
      presetService_->isReadOnlyPreset(target))
    return false;

  const QString tier = normalizedTier(
      pendingUnsavedTier_.isEmpty() ? activePresetTier_ : pendingUnsavedTier_);
  if (pendingUnsavedAction_ == QLatin1String("switch-printer-preset") && tier != QLatin1String("printer"))
    return false;
  const QHash<QString, QVariant> effective = effectivePresetValuesForTier(tier);
  QHash<QString, QVariant> selected;
  for (const QString &key : keys)
  {
    const auto it = effective.constFind(key);
    if (it != effective.constEnd())
      selected.insert(key, it.value());
  }
  if (!presetService_->mergePresetValues(target, selected))
    return false;

  // The source preset stays unsaved: revert the tier's edited values so the
  // dirty state clears (upstream Transfer moves values, source reverts).
  if (tier == QStringLiteral("printer"))
    printerPresetValues_ = selectedPresetValuesForTier(tier);
  else if (tier == QStringLiteral("filament"))
    filamentPresetValues_ = selectedPresetValuesForTier(tier);
  else
    printPresetValues_ = selectedPresetValuesForTier(tier);
  clearTierHandEdited(tier);
  updateMergedPresetValues();
  applyScopeValues();

  const bool applied = applyPendingAction();
  refreshPresetListModel();
  emit stateChanged();
  emit sliceAffectingConfigChanged();
  return applied;
}

void ConfigViewModel::applyScopeValues()
{
  // A preset or scope switch must never receive a previous dialog's edit.
  pendingLayerHeight_.reset();
  if (!printOptions_)
    return;

  applyingScopeValues_ = true;
  const auto values = buildScopeValues();
  printOptions_->setReferenceValues(referenceValuesForTier(QStringLiteral("print")));
  printOptions_->applyValues(values);
  if (machineOptions_) {
    machineOptions_->setReferenceValues(referenceValuesForTier(QStringLiteral("printer")));
    machineOptions_->applyValues(effectivePresetValuesForTier(QStringLiteral("printer")));
  }
  // Upstream project_config.nozzle_volume_type is synced from the printer
  // preset's default_nozzle_volume_type (PresetBundle) and drives the
  // Print/Object tab variant switch entries + column resolution. Push the
  // same source into the print-tier model (shared by global and object
  // scopes) so its switcher and indexed rows resolve identical columns.
  if (machineOptions_)
    printOptions_->setNozzleVolumeTypes(machineOptions_->configuredNozzleVolumeTypes());
  refreshFilamentEditor();
  printOptions_->setReadonlyKeys(readonlyKeysForCurrentScope());
  if (filamentOptions_) {
    // Dependencies "Set ..." lists the printer / process presets.
    filamentOptions_->setDependencyCandidates(QStringLiteral("compatible_printers"), printerPresetNames());
    filamentOptions_->setDependencyCandidates(QStringLiteral("compatible_prints"), printPresetNames());
  }
  applyToggleRules(values);
  refreshDynamicEnumOptions();
  applyingScopeValues_ = false;
  // The input_shaping_type dialect reset (and the object-scope filament
  // repairs) rewrote values mid-pass; run one more pass so the toggle rules
  // and the merged view see them (same tail as the forced re-apply).
  if (reapplyAfterScopeValues_)
  {
    reapplyAfterScopeValues_ = false;
    mergePresetHierarchy();
    emit stateChanged();
  }
}

void ConfigViewModel::refreshFilamentEditor()
{
  if (filamentOptions_) {
    filamentOptions_->setReferenceValues(referenceValuesForTier(QStringLiteral("filament")));
    filamentOptions_->applyValues(effectivePresetValuesForTier(QStringLiteral("filament")));
  }
}

void ConfigViewModel::applyToggleRules(const QHash<QString, QVariant> &scopeValues, bool applyRepairs)
{
  // Upstream re-runs the toggle functions after every value change
  // (Tab::update -> toggle_options, ConfigManipulation::toggle_print_fff_options).
  const QHash<QString, QVariant> printerValues = effectivePresetValuesForTier(QStringLiteral("printer"));
  const QHash<QString, QVariant> filamentValues = effectivePresetValuesForTier(QStringLiteral("filament"));
  OptionToggleRules::Context ctx;
  ctx.print = [&scopeValues](const QString &key) { return scopeValues.value(key); };
  ctx.printer = [&printerValues](const QString &key) { return printerValues.value(key); };
  ctx.filament = [&filamentValues](const QString &key) { return filamentValues.value(key); };
  ctx.project = ctx.print; // curr_bed_type rides on the merged scope values
  ctx.isBblPrinter = presetService_ && presetService_->isBblVendorPreset(currentPrinterPreset_);
  ctx.supportWrappingDetection = presetService_
      && presetService_->printerSupportsWrappingDetection(currentPrinterPreset_);
  ctx.isGlobalConfig = settingsScope_ == QStringLiteral("global") ||
                       (settingsScope_ != QStringLiteral("plate") && settingsTargetObjectIndex_ < 0);
  ctx.extruderIndex = machineOptions_ ? machineOptions_->activeExtruder() : 0;
  // reset_invalid_filament: slot count + the plater global config fallback.
  ctx.filamentCount = filamentSlotCount();
  // v2.5.3 B4: the physical-only selector reset also rejects mixed slots.
  ctx.isMixedSlot = [this](int slot0Based) { return isMixedFilamentSlot(slot0Based); };
  ctx.globalConfig = [this](const QString &key) { return globalOptionValues_.value(key); };

  // The rules read libslic3r option defs; a def-level exception must never
  // escape into the value-change path (rows simply keep their last state).
  try
  {
    const OptionToggleRules::Result print = OptionToggleRules::printToggles(ctx);
    printOptions_->setToggleState(print.hidden, print.disabled);
    const OptionToggleRules::Result printer = OptionToggleRules::printerToggles(ctx);
    if (machineOptions_)
    {
      machineOptions_->setToggleState(printer.hidden, printer.disabled);
      machineOptions_->setHiddenPages(printer.hiddenPages);
    }
    const OptionToggleRules::Result filament = OptionToggleRules::filamentToggles(ctx);
    if (filamentOptions_)
    {
      filamentOptions_->setToggleState(filament.hidden, filament.disabled);
      QHash<QString, QVariantMap> overrides;
      for (auto it = filament.overrides.cbegin(); it != filament.overrides.cend(); ++it)
        overrides.insert(it.key(), QVariantMap{{QStringLiteral("checked"), it->checked},
                                               {QStringLiteral("checkEnabled"), it->checkEnabled},
                                               {QStringLiteral("inheritedValue"), it->inheritedValue}});
      filamentOptions_->setOverrideStates(overrides);
    }
    firmwareRetractionConflict_ = printer.firmwareRetractionConflict;
    if (!applyRepairs)
      return;

    // Upstream apply(config, &new_conf) / load_config: the same functions
    // rewrite dependent values. Only the global preset values are edited
    // (object / plate overrides keep their own values), and only once per
    // pass -- the re-apply below re-runs the rules on the new values.
    if (ctx.isGlobalConfig && !applyingForcedValues_
        && (!print.forced.isEmpty() || !printer.forced.isEmpty() || !filament.forced.isEmpty()))
    {
      for (auto it = print.forced.cbegin(); it != print.forced.cend(); ++it)
        printPresetValues_.insert(it.key(), it.value());
      for (auto it = printer.forced.cbegin(); it != printer.forced.cend(); ++it)
        printerPresetValues_.insert(it.key(), it.value());
      for (auto it = filament.forced.cbegin(); it != filament.forced.cend(); ++it)
        filamentPresetValues_.insert(it.key(), it.value());
      applyingForcedValues_ = true;
      updateMergedPresetValues();
      const bool wasApplying = applyingScopeValues_;
      applyingScopeValues_ = false;
      applyScopeValues();
      applyingScopeValues_ = wasApplying;
      applyingForcedValues_ = false;
    }

    // Upstream reset_invalid_filament applies to the config being edited,
    // whatever scope owns it (ConfigManipulation.cpp:655-663 reads the plater
    // global as the fallback). Object / plate overrides write the repair into
    // their own storage; the global tier is repaired by the slot-shrink
    // entries instead (upstream's global pass falls back to itself = no-op).
    if (!ctx.isGlobalConfig && !print.filamentRepairs.isEmpty() && projectService_)
    {
      bool repairedAny = false;
      for (auto it = print.filamentRepairs.cbegin(); it != print.filamentRepairs.cend(); ++it)
      {
        bool stored = false;
        if (settingsScope_ == QStringLiteral("plate") && settingsTargetPlateIndex_ >= 0)
          stored = projectService_->setPlateScopedOptionValue(settingsTargetPlateIndex_, it.key(), it.value());
        else if (settingsTargetObjectIndex_ >= 0)
          stored = projectService_->setScopedOptionValue(settingsTargetObjectIndex_,
                                                         settingsTargetVolumeIndex_, it.key(), it.value());
        repairedAny = repairedAny || stored;
      }
      if (repairedAny)
      {
        const bool wasApplying = applyingScopeValues_;
        applyingScopeValues_ = false;
        applyScopeValues();
        applyingScopeValues_ = wasApplying;
      }
    }
  }
  catch (const std::exception &e)
  {
    qWarning() << "[ConfigViewModel] option toggle rules failed:" << e.what();
  }
}

void ConfigViewModel::commitTierEdit(const QString &tier, const QString &key, const QVariant &value)
{
  const QString normalized = normalizedTier(tier);
  if (normalized == QStringLiteral("printer") &&
      (key == QLatin1String("min_layer_height") || key == QLatin1String("max_layer_height"))) {
    printerPresetValues_.insert(key, LayerHeightEditPolicy::editedLimit(value,
        machineOptions_->activeExtruder(), machineOptions_->extruderCount(),
        presetService_ && presetService_->isBblVendorPreset(currentPrinterPreset_)));
  } else if (normalized == QStringLiteral("printer"))
    printerPresetValues_.insert(key, value);
  else if (normalized == QStringLiteral("filament"))
    filamentPresetValues_.insert(key, value);
  else
    printPresetValues_.insert(key, value);
}

void ConfigViewModel::handleOptionValueChanged(const QString &key, const QVariant &value)
{
  if (applyingScopeValues_ || applyingPresetBatch_)
    return;

  if (settingsScope_ == QStringLiteral("global") || (settingsScope_ != QStringLiteral("plate") && settingsTargetObjectIndex_ < 0))
  {
    QString tier = activePresetTier_.isEmpty() ? QStringLiteral("print") : activePresetTier_;
    if (sender() == machineOptions_)
      tier = QStringLiteral("printer");
    else if (sender() == filamentOptions_)
      tier = QStringLiteral("filament");
    else if (sender() == printOptions_)
      tier = QStringLiteral("print");
    const bool printerEdit = tier == QStringLiteral("printer");
    if (printerEdit && key == QLatin1String("extruders_count"))
    {
      setPrinterExtruderCount(value.toInt());
      return;
    }
    // A user write through the models is a hand edit; derived writes (the
    // reset_invalid_filament repairs, the dialect reset) replay the same
    // path under applyingDerivedValues_ and must not raise the flag.
    if (!applyingDerivedValues_)
      markTierHandEdited(tier);
    commitTierEdit(tier, key, value);
    updateMergedPresetValues();
    applyScopeValues();
    emit stateChanged();
    emit sliceAffectingConfigChanged();
    // Upstream asks while the printer's Extruder page is being edited, not
    // on preset load.
    if (printerEdit && firmwareRetractionConflict_)
      emit firmwareRetractionConflict();
    return;
  }

  // Plate scope: route to plate-scoped storage
  if (settingsScope_ == QStringLiteral("plate") && settingsTargetPlateIndex_ >= 0)
  {
    if (!projectService_ || !projectService_->setPlateScopedOptionValue(settingsTargetPlateIndex_, key, value))
      return;
    applyScopeValues();
    emit stateChanged();
    emit plateSliceAffectingConfigChanged(settingsTargetPlateIndex_);
    return;
  }

  // Object/volume scope
  if (!scopedWritableKeys_.contains(key))
    return;

  if (!projectService_ || !projectService_->setScopedOptionValue(settingsTargetObjectIndex_, settingsTargetVolumeIndex_, key, value))
    return;

  applyScopeValues();
  emit stateChanged();
  const int targetPlate = projectService_->plateIndexForObject(settingsTargetObjectIndex_);
  if (targetPlate >= 0)
    emit plateSliceAffectingConfigChanged(targetPlate);
  else
    emit sliceAffectingConfigChanged();
}

QVariant ConfigViewModel::scopedValueForKey(const QString &key, const QVariant &fallback) const
{
  if (!projectService_ || settingsTargetObjectIndex_ < 0)
    return fallback;

  return projectService_->scopedOptionValue(settingsTargetObjectIndex_, settingsTargetVolumeIndex_, key, fallback);
}

QHash<QString, QVariant> ConfigViewModel::buildScopeValues() const
{
  QHash<QString, QVariant> values = globalOptionValues_;

  if (settingsScope_ == QStringLiteral("plate") && settingsTargetPlateIndex_ >= 0)
  {
    // Apply plate-level overrides on top of global values
    if (projectService_)
    {
      for (auto it = values.begin(); it != values.end(); ++it)
      {
        const QVariant plateVal = projectService_->plateScopedOptionValue(settingsTargetPlateIndex_, it.key());
        if (plateVal.isValid())
          it.value() = plateVal;
      }
    }
    return values;
  }

  if ((settingsScope_ == QStringLiteral("object") || settingsScope_ == QStringLiteral("volume")) && settingsTargetObjectIndex_ >= 0)
  {
    // Apply object/volume-level overrides on top of global values
    for (auto it = values.begin(); it != values.end(); ++it)
      it.value() = scopedValueForKey(it.key(), it.value());
    return values;
  }

  return values;
}

QSet<QString> ConfigViewModel::readonlyKeysForCurrentScope() const
{
  if (settingsScope_ == QStringLiteral("volume"))
  {
    // Volume scope: same writable keys as object scope
    QSet<QString> readonly;
    for (auto it = globalOptionValues_.cbegin(); it != globalOptionValues_.cend(); ++it)
    {
      if (!scopedWritableKeys_.contains(it.key()))
        readonly.insert(it.key());
    }
    return readonly;
  }

  if (settingsScope_ == QStringLiteral("object"))
  {
    QSet<QString> readonly;
    for (auto it = globalOptionValues_.cbegin(); it != globalOptionValues_.cend(); ++it)
    {
      if (!scopedWritableKeys_.contains(it.key()))
        readonly.insert(it.key());
    }
    return readonly;
  }

  // Global and plate scope: all keys writable
  return {};
}

// Fuzzy matching helper based on upstream OptionsSearcher / fts_fuzzy_match:
// the scoring rule itself now lives in ConfigOptionModel.cpp (anonymous
// namespace, shared with matchesFilter()) so the legacy VM filter and the
// QML-side ConfigOptionFilterProxy cannot drift apart.
QList<int> ConfigViewModel::filterOptionIndices(const QString &category, const QString &searchText, bool advancedMode) const
{
  // Dispatch to the correct option model via the category/tier parameter.
  // Accepts new tier strings ("printer"/"filament"/"print") and legacy
  // aliases ("machine"/"process") for backward compatibility.
  ConfigOptionModel *model = optionModelForTier(category);
  if (!model)
    return {};

  const int n = model->rowCount();
  QList<int> result;
  result.reserve(n);

  const QString needle = searchText.toLower();

  for (int i = 0; i < n; ++i)
  {
    // Search + mode filter (upstream ConfigOptionMode: 0=comSimple, 1=comAdvanced, 2=comExpert, 3=comDevelop).
    // Simple mode (advancedMode=false) shows only comSimple options; advanced mode
    // (advancedMode=true) is a SUPERSET and shows comSimple + comAdvanced + comExpert
    // (comDevelop rows need developer mode, see ConfigViewModel::viewMode).
    // Never exclude a simple-mode option from advanced mode.
    if (!model->matchesFilter(i, needle, advancedMode))
      continue;

    result.append(i);
  }
  return result;
}

Q_INVOKABLE QList<int> ConfigViewModel::moveListItem(int fromRow, int toRow) const
{
  if (!printOptions_)
    return {};

  if (fromRow == toRow || fromRow < 0 || fromRow >= printOptions_->rowCount() || toRow < 0 || toRow >= printOptions_->rowCount())
    return {};

  // Return the swapped row indices for the QML side to handle the visual reorder
  return {fromRow, toRow};
}

QList<int> ConfigViewModel::filterIndicesByPage(const QList<int> &indices, const QString &page) const
{
  if (!printOptions_ || page.isEmpty())
    return indices;
  QList<int> result;
  result.reserve(indices.size());
  for (int idx : indices)
  {
    if (printOptions_->optPage(idx) == page)
      result.append(idx);
  }
  return result;
}

QList<int> ConfigViewModel::filterIndicesByCategory(const QList<int> &indices, const QString &category) const
{
  if (!printOptions_ || category.isEmpty())
    return indices;
  QList<int> result;
  result.reserve(indices.size());
  for (int idx : indices)
  {
    if (printOptions_->optCategory(idx) == category)
      result.append(idx);
  }
  return result;
}

QString ConfigViewModel::materialPresetName(int localIndex) const
{
  if (!presetList_ || localIndex < 0)
    return {};
  // v5.16 (CIRC-06): match PresetListModel's literal category tr("耗材").
  // The previous tr("鑰楁潗") was GBK mojibake and never matched, so every
  // filament slot displayed as unselected. (Per-slot selection itself is
  // reworked in Phase 232 / CIRC-04.)
  const int globalIdx = presetList_->globalIndex(QStringLiteral("耗材"), localIndex);
  return globalIdx >= 0 ? presetList_->presetName(globalIdx) : QString{};
}

// ── Layer range support (对齐上游 ModelObject::layer_config_ranges) ──────────

int ConfigViewModel::layerRangeCount() const
{
  if (!projectService_ || settingsTargetObjectIndex_ < 0)
    return 0;
  return projectService_->objectLayerRanges(settingsTargetObjectIndex_).size();
}

double ConfigViewModel::layerRangeMinZ(int rangeIndex) const
{
  if (!projectService_ || settingsTargetObjectIndex_ < 0)
    return 0.0;
  const auto ranges = projectService_->objectLayerRanges(settingsTargetObjectIndex_);
  return (rangeIndex >= 0 && rangeIndex < ranges.size()) ? ranges[rangeIndex].minZ : 0.0;
}

double ConfigViewModel::layerRangeMaxZ(int rangeIndex) const
{
  if (!projectService_ || settingsTargetObjectIndex_ < 0)
    return 0.0;
  const auto ranges = projectService_->objectLayerRanges(settingsTargetObjectIndex_);
  return (rangeIndex >= 0 && rangeIndex < ranges.size()) ? ranges[rangeIndex].maxZ : 0.0;
}

bool ConfigViewModel::addLayerRange(double minZ, double maxZ)
{
  if (!projectService_ || settingsTargetObjectIndex_ < 0)
    return false;
  if (projectService_->addObjectLayerRange(settingsTargetObjectIndex_, minZ, maxZ))
  {
    emit stateChanged();
    return true;
  }
  return false;
}

bool ConfigViewModel::removeLayerRange(int rangeIndex)
{
  if (!projectService_ || settingsTargetObjectIndex_ < 0)
    return false;
  if (projectService_->removeObjectLayerRange(settingsTargetObjectIndex_, rangeIndex))
  {
    emit stateChanged();
    return true;
  }
  return false;
}

bool ConfigViewModel::setLayerRangeValue(int rangeIndex, const QString &key, const QVariant &value)
{
  if (!projectService_ || settingsTargetObjectIndex_ < 0)
    return false;
  return projectService_->setLayerRangeValue(settingsTargetObjectIndex_, rangeIndex, key, value);
}

QVariant ConfigViewModel::layerRangeValue(int rangeIndex, const QString &key, const QVariant &fallback) const
{
  if (!projectService_ || settingsTargetObjectIndex_ < 0)
    return fallback;
  return projectService_->layerRangeValue(settingsTargetObjectIndex_, rangeIndex, key, fallback);
}

// ── Enhanced search (对齐上游 OptionsSearcher + fts_fuzzy_match) ──────────

namespace {

/// 对齐上游 fts_fuzzy_match：轻量级模糊匹配算法
/// 返回匹配分数（0=无匹配，正值越高匹配度越好），同时输出是否全部字符连续
/// 算法：贪心字符匹配 + 滑动窗口连续匹配 + 前缀/边界奖励
int fuzzyMatch(const QString &pattern, const QString &text, bool *outAllConsecutive = nullptr)
{
  if (pattern.isEmpty() || text.isEmpty())
    return 0;

  const QChar *pat = pattern.unicode();
  const QChar *str = text.unicode();
  const int patLen = pattern.length();
  const int strLen = text.length();

  // 贪心匹配：允许字符间跳过（gap），统计匹配得分
  int score = 0;
  int patIdx = 0;
  int consecutiveCount = 0;
  int lastMatchPos = -2;
  bool allConsecutive = true;

  for (int i = 0; i < strLen && patIdx < patLen; ++i) {
    if (str[i].toLower() == pat[patIdx].toLower()) {
      // 连续匹配奖励（对齐上游 sequential bonus）
      if (lastMatchPos == i - 1) {
        consecutiveCount++;
        score += 15 + consecutiveCount * 2;
      } else {
        consecutiveCount = 1;
        // 闈炶繛缁尮閰嶆椂閲嶇疆 allConsecutive 鏍囧織
        if (lastMatchPos >= 0)
          allConsecutive = false;
        score += 10;
      }
      // 鍓嶇紑鍖归厤棰濆濂栧姳
      if (patIdx == 0)
        score += 5;
      // 单词边界匹配奖励（首字母或前一个字符是分隔符）
      if (i == 0 || (str[i - 1] == '_' || str[i - 1] == ' ' || str[i - 1] == '-'))
        score += 10;
      // 全部字符大写匹配时额外奖励（缩写匹配）
      if (pat[patIdx].isUpper())
        score += 5;

      lastMatchPos = i;
      patIdx++;
    }
  }

  if (patIdx < patLen) {
    // 妯″紡鏈畬鍏ㄥ尮閰?
    if (outAllConsecutive) *outAllConsecutive = false;
    return 0;
  }

  // 惩罚跳过的字符数量（对齐上游 gap penalty）
  int gaps = strLen - (lastMatchPos - patIdx + 1 + (patLen - consecutiveCount));
  score -= gaps;

  if (outAllConsecutive)
    *outAllConsecutive = allConsecutive;

  return score;
}

/// Returns the best fuzzy score across searchable fields.
int bestFuzzyScore(const QString &needle, const QStringList &fields)
{
  int best = 0;
  for (const auto &field : fields) {
    // Direct substring match is strongest.
    if (field.toLower().contains(needle))
      return 1000 + needle.length() * 10;

    // Fuzzy subsequence match.
    bool dummy;
    int s = fuzzyMatch(needle, field, &dummy);
    if (s > best)
      best = s;
  }
  return best;
}

} // anonymous namespace

QList<int> ConfigViewModel::searchOptions(const QString &query) const
{
  if (!printOptions_ || query.isEmpty())
    return {};

  const QString needle = query.toLower().trimmed();
  // 对齐上游 OptionsSearcher：score > 阈值才返回
  static constexpr int MIN_SCORE = 10;

  struct ScoredIndex { int index; int score; };
  QList<ScoredIndex> scored;

  for (int i = 0; i < printOptions_->rowCount(); ++i)
  {
    QStringList fields = {
      printOptions_->optKey(i),
      printOptions_->optLabel(i),
      printOptions_->optCategory(i),
      printOptions_->optGroup(i)
    };

    int score = bestFuzzyScore(needle, fields);
    if (score >= MIN_SCORE) {
      scored.append({i, score});
    }
  }

  // 按分数降序排序（对齐上游：高分优先，同分按字母序）
  QObject *opts = printOptions_;
  std::sort(scored.begin(), scored.end(), [opts](const ScoredIndex &a, const ScoredIndex &b) {
    if (a.score != b.score)
      return a.score > b.score;
    auto *optModel = qobject_cast<ConfigOptionModel*>(opts);
    if (optModel)
      return optModel->optKey(a.index) < optModel->optKey(b.index);
    return a.index < b.index;
  });

  QList<int> result;
  result.reserve(scored.size());
  for (const auto &s : scored)
    result.append(s.index);

  m_lastSearchResults_ = result;
  return result;
}

QString ConfigViewModel::valueSourceForKey(const QString &key) const
{
  return valueSources_.value(key, QStringLiteral("default"));
}

bool ConfigViewModel::setValue(const QString &key, const QVariant &value)
{
  // Phase 236 (DLG-02): single-key write entry for QML surfaces that edit a
  // whole option outside OptionRow (EditGCodeDialog's editor saves its text
  // back onto machine_start_gcode / machine_end_gcode / ...). Find the option
  // model that owns the key (machine first: gcode keys live there), then run
  // the normal row-based edit so tier routing, dirty tracking and scope
  // handling behave exactly like an inline edit.
  ConfigOptionModel *const models[] = {machineOptions_, filamentOptions_, printOptions_};
  for (ConfigOptionModel *model : models) {
    if (!model)
      continue;
    const int row = model->indexOfKey(key);
    if (row >= 0) {
      model->setValue(row, value);
      return true;
    }
  }
  return false;
}

QVariantList ConfigViewModel::editGcodeParamGroups(const QString &customGcodeKey) const
{
  // EditGCodeDialog placeholder tree. 1:1 with upstream
  // EditGCodeDialog::init_params_list (EditGCodeDialog.cpp:153-243): the
  // [Global] Slicing State group with its Read Only / Read Write lock
  // subgroups (:161-175), Slicing State (:176-182), Print Statistics
  // (:187-192), Objects Info (:195-200), Dimensions (:203-208), Temperatures
  // (:211-216), Timestamps (:219-224), the per-key "Specific for <key>" group
  // (:228-236) and the Presets group with its three preset subgroups
  // (:238, add_presets_placeholders :301-312). All content comes from the
  // real libslic3r ConfigDefs, exactly like upstream -- no hardcoded key
  // lists on the QML side.
  QVariantList groups;
  using namespace Slic3r;

  // Function-local statics for the placeholder defs upstream keeps as dialog
  // members (EditGCodeDialog.hpp:36-45 + custom_gcode_specific_config_def).
  // Lazy construction sidesteps the static-init-order hazards that keep
  // libslic3r objects out of the global constructor phase.
  static const ReadOnlySlicingStatesConfigDef cgpRoSlicingStates;
  static const ReadWriteSlicingStatesConfigDef cgpRwSlicingStates;
  static const OtherSlicingStatesConfigDef cgpOtherSlicingStates;
  static const PrintStatisticsConfigDef cgpPrintStatistics;
  static const ObjectsInfoConfigDef cgpObjectsInfo;
  static const DimensionsConfigDef cgpDimensions;
  static const TemperaturesConfigDef cgpTemperatures;
  static const TimestampsConfigDef cgpTimestamps;
  static const OtherPresetsConfigDef cgpOtherPresets;
  static const CustomGcodeSpecificConfigDef cgpSpecific;

  // Type string for the selection label panel (upstream
  // EditGCodeDialog.cpp:372-387: float/integer/string/percent/"float or
  // percent"/point/bool/enum, vectors get a "[]" suffix).
  auto typeString = [](const ConfigOptionDef &def) {
    const ConfigOptionType scalarType =
        def.is_scalar() ? def.type : static_cast<ConfigOptionType>(def.type - coVectorType);
    QString typeStr =
        scalarType == coNone           ? QStringLiteral("none") :
        scalarType == coFloat          ? QStringLiteral("float") :
        scalarType == coInt            ? QStringLiteral("integer") :
        scalarType == coString         ? QStringLiteral("string") :
        scalarType == coPercent        ? QStringLiteral("percent") :
        scalarType == coFloatOrPercent ? QStringLiteral("float or percent") :
        scalarType == coPoint          ? QStringLiteral("point") :
        scalarType == coBool           ? QStringLiteral("bool") :
        scalarType == coEnum           ? QStringLiteral("enum") : QStringLiteral("undef");
    if (!def.is_scalar())
      typeStr += QStringLiteral("[]");
    return typeStr;
  };

  // Param node payload. Upstream AppendParam (EditGCodeDialog.cpp:481-492)
  // shows the bare key (vector keys rendered with a "[]" suffix); the def
  // metadata here feeds the selection label / description panel in QML.
  auto appendParam = [&typeString](QVariantList &out, const ConfigOptionDef *def,
                                   const std::string &optKey) {
    if (!def || def->type == coNone)
      return;
    QVariantMap node;
    node.insert(QStringLiteral("key"), QString::fromStdString(optKey));
    // kind: 0=Scalar, 1=Vector (upstream get_type, EditGCodeDialog.cpp:148-151;
    // FilamentVector is never constructed in that dialog).
    node.insert(QStringLiteral("kind"), def->is_scalar() ? 0 : 1);
    node.insert(QStringLiteral("typeStr"), typeString(*def));
    node.insert(QStringLiteral("label"), QString::fromStdString(def->label));
    node.insert(QStringLiteral("fullLabel"), QString::fromStdString(def->full_label));
    node.insert(QStringLiteral("tooltip"), QString::fromStdString(def->tooltip));
    out.append(node);
  };

  auto appendDefParams = [&appendParam](QVariantList &out, const ConfigDef &def) {
    for (const auto &entry : def.options)
      appendParam(out, &entry.second, entry.first);
  };

  // -- [Global] Slicing State + Read Only / Read Write lock subgroups
  //    (EditGCodeDialog.cpp:161-175) --
  {
    QVariantMap globalGroup;
    globalGroup.insert(QStringLiteral("id"), QStringLiteral("global_slicing_state"));
    QVariantList subgroups;
    if (!cgpRoSlicingStates.options.empty()) {
      QVariantMap ro;
      ro.insert(QStringLiteral("id"), QStringLiteral("read_only"));
      QVariantList roParams;
      appendDefParams(roParams, cgpRoSlicingStates);
      ro.insert(QStringLiteral("params"), roParams);
      subgroups.append(ro);
    }
    if (!cgpRwSlicingStates.options.empty()) {
      QVariantMap rw;
      rw.insert(QStringLiteral("id"), QStringLiteral("read_write"));
      QVariantList rwParams;
      appendDefParams(rwParams, cgpRwSlicingStates);
      rw.insert(QStringLiteral("params"), rwParams);
      subgroups.append(rw);
    }
    globalGroup.insert(QStringLiteral("subgroups"), subgroups);
    globalGroup.insert(QStringLiteral("params"), QVariantList());
    groups.append(globalGroup);
  }

  // -- Slicing State / Print Statistics / Objects Info / Dimensions /
  //    Temperatures / Timestamps (EditGCodeDialog.cpp:176-224) --
  const std::pair<const char *, const ConfigDef *> simpleGroups[] = {
      {"slicing_state", &cgpOtherSlicingStates}, {"print_statistics", &cgpPrintStatistics},
      {"objects_info", &cgpObjectsInfo},         {"dimensions", &cgpDimensions},
      {"temperatures", &cgpTemperatures},        {"timestamps", &cgpTimestamps},
  };
  for (const auto &entry : simpleGroups) {
    if (entry.second->options.empty())
      continue;
    QVariantMap group;
    group.insert(QStringLiteral("id"), QString::fromLatin1(entry.first));
    QVariantList params;
    appendDefParams(params, *entry.second);
    group.insert(QStringLiteral("params"), params);
    group.insert(QStringLiteral("subgroups"), QVariantList());
    groups.append(group);
  }

  // -- Specific for <key> (EditGCodeDialog.cpp:228-236): the placeholder list
  //    from custom_gcode_specific_placeholders(), each key resolved through
  //    CustomGcodeSpecificConfigDef and coNone defs skipped (:231). --
  {
    const auto &placeholders = custom_gcode_specific_placeholders();
    const auto it = placeholders.find(customGcodeKey.toStdString());
    if (it != placeholders.end() && !it->second.empty()) {
      QVariantList params;
      for (const auto &optKey : it->second)
        appendParam(params, cgpSpecific.get(optKey), optKey);
      if (!params.isEmpty()) {
        QVariantMap group;
        group.insert(QStringLiteral("id"), QStringLiteral("specific"));
        group.insert(QStringLiteral("params"), params);
        group.insert(QStringLiteral("subgroups"), QVariantList());
        groups.append(group);
      }
    }
  }

  // -- Presets (EditGCodeDialog.cpp:238 + add_presets_placeholders :301-312):
  //    three subgroups fed by the FFF preset option key sets, every key
  //    resolved through the full print_config_def (upstream full_config.optptr
  //    gate, :281). Keys are sorted alphabetically to mirror the upstream
  //    per-page std::map / std::set iteration order (init_from_tab :262-292);
  //    the per-tab-page breakdown is not reproduced here, matching the
  //    verified gap scope (three subgroups only). --
  {
    QVariantMap presetsGroup;
    presetsGroup.insert(QStringLiteral("id"), QStringLiteral("presets"));
    auto presetSubgroup = [&appendParam](const char *id,
                                         const std::vector<std::string> &keys) {
      QVariantMap sub;
      sub.insert(QStringLiteral("id"), QString::fromLatin1(id));
      std::vector<std::string> sorted(keys.cbegin(), keys.cend());
      std::sort(sorted.begin(), sorted.end());
      QVariantList params;
      for (const auto &optKey : sorted)
        appendParam(params, print_config_def.get(optKey), optKey);
      sub.insert(QStringLiteral("params"), params);
      return sub;
    };
    // Qt6 app is FFF-only; upstream picks the option sets by
    // plater()->printer_technology() (EditGCodeDialog.cpp:253-255).
    QVariantList subgroups;
    subgroups.append(presetSubgroup("print_settings", Preset::print_options()));
    subgroups.append(presetSubgroup("filament_settings", Preset::filament_options()));
    subgroups.append(presetSubgroup("printer_settings", Preset::printer_options()));
    presetsGroup.insert(QStringLiteral("subgroups"), subgroups);
    // Other preset-related params appended directly under Presets, after the
    // subgroups (EditGCodeDialog.cpp:239-242).
    QVariantList presetParams;
    appendDefParams(presetParams, cgpOtherPresets);
    presetsGroup.insert(QStringLiteral("params"), presetParams);
    groups.append(presetsGroup);
  }

  return groups;
}

QString ConfigViewModel::valueChainForKey(const QString &key) const
{
  // Return a JSON value chain for default/printer/filament/print levels.
  // Mirrors upstream PresetBundle value-at-level diagnostics.
  if (!printOptions_ || !presetService_)
    return QStringLiteral("{\"default\":\"\"}");

  QVariant defVal = printOptions_->defaultValuesByKey().value(key);
  QVariant printerVal = printerPresetValues_.value(key, presetService_->presetValue(currentPrinterPreset_, key));
  QVariant filamentVal = filamentPresetValues_.value(key, presetService_->presetValue(currentFilamentPreset_, key));
  QVariant printVal = printPresetValues_.value(key, presetService_->presetValue(currentPrintPreset_, key));
  QVariant currentVal = globalOptionValues_.value(key, defVal);

  // 鏋勫缓鏈€缁?JSON
  QString result = "{";
  result += "\"default\":\"" + defVal.toString() + "\"";
  result += ",\"printer\":\"" + (printerVal.isValid() ? printerVal.toString() : "-") + "\"";
  result += ",\"filament\":\"" + (filamentVal.isValid() ? filamentVal.toString() : "-") + "\"";
  result += ",\"print\":\"" + (printVal.isValid() ? printVal.toString() : "-") + "\"";
  result += ",\"current\":\"" + currentVal.toString() + "\"";
  result += "}";
  return result;
}

bool ConfigViewModel::resetOptionToLevel(const QString &key, int level)
{
  // level: 0=default, 1=print, 2=filament, 3=printer
  // 对齐上游 Tab reset_to_level
  if (!printOptions_ || !presetService_)
    return false;

  QVariant targetVal;
  switch (level) {
  case 0: targetVal = printOptions_->defaultValuesByKey().value(key); break;
  case 1: targetVal = presetService_->presetValue(currentPrintPreset_, key); break;
  case 2: targetVal = presetService_->presetValue(currentFilamentPreset_, key); break;
  case 3: targetVal = presetService_->presetValue(currentPrinterPreset_, key); break;
  default: return false;
  }

  if (!targetVal.isValid())
    return false;

  const QString tier = normalizedTier(activePresetTier_);
  if (tier == QStringLiteral("printer"))
    printerPresetValues_.insert(key, targetVal);
  else if (tier == QStringLiteral("filament"))
    filamentPresetValues_.insert(key, targetVal);
  else
    printPresetValues_.insert(key, targetVal);
  updateMergedPresetValues();
  applyScopeValues();

  // 鏇存柊鏉ユ簮灞傜骇
  switch (level) {
  case 0: valueSources_[key] = QStringLiteral("default"); break;
  case 1: valueSources_[key] = QStringLiteral("print"); break;
  case 2: valueSources_[key] = QStringLiteral("filament"); break;
  case 3: valueSources_[key] = QStringLiteral("printer"); break;
  }
  pushValueSourcesToModels();

  emit stateChanged();
  return true;
}

QString ConfigViewModel::searchResultSource(int searchIndex) const
{
  if (searchIndex < 0 || searchIndex >= m_lastSearchResults_.size() || !printOptions_)
    return QStringLiteral("default");
  const int idx = m_lastSearchResults_[searchIndex];
  return valueSources_.value(printOptions_->optKey(idx), QStringLiteral("default"));
}

QString ConfigViewModel::searchResultPath(int searchIndex) const
{
  if (searchIndex < 0 || searchIndex >= m_lastSearchResults_.size() || !printOptions_)
    return {};
  const int idx = m_lastSearchResults_[searchIndex];
  return printOptions_->optPage(idx) + QStringLiteral(" / ") +
         printOptions_->optCategory(idx) + QStringLiteral(" / ") +
         printOptions_->optGroup(idx);
}

QString ConfigViewModel::searchResultGroup(int searchIndex) const
{
  if (searchIndex < 0 || searchIndex >= m_lastSearchResults_.size() || !printOptions_)
    return {};
  return printOptions_->optGroup(m_lastSearchResults_[searchIndex]);
}

QString ConfigViewModel::searchResultCategory(int searchIndex) const
{
  if (searchIndex < 0 || searchIndex >= m_lastSearchResults_.size() || !printOptions_)
    return {};
  return printOptions_->optCategory(m_lastSearchResults_[searchIndex]);
}

QString ConfigViewModel::searchResultPage(int searchIndex) const
{
  if (searchIndex < 0 || searchIndex >= m_lastSearchResults_.size() || !printOptions_)
    return {};
  return printOptions_->optPage(m_lastSearchResults_[searchIndex]);
}

// ── Scope difference (对齐上游 Tab::is_modified_value per-scope diff) ──

QString ConfigViewModel::scopeDiffSummary(const QString &key) const
{
  // Returns a JSON string: {"global":v,"object":v_or_null,"volume":v_or_null,"plate":v_or_null}
  // null indicates no override at that scope
  auto globalVal = globalOptionValues_.value(key);
  if (!projectService_) return QStringLiteral("{}");

  QJsonObject obj;
  obj[QStringLiteral("global")] = QJsonValue::fromVariant(globalVal);

  if (settingsTargetObjectIndex_ >= 0) {
    auto objVal = projectService_->scopedOptionValue(settingsTargetObjectIndex_, -1, key, {});
    if (objVal.isValid())
      obj[QStringLiteral("object")] = QJsonValue::fromVariant(objVal);
    else
      obj[QStringLiteral("object")] = QJsonValue::Null;
  }
  if (settingsTargetObjectIndex_ >= 0 && settingsTargetVolumeIndex_ >= 0) {
    auto volVal = projectService_->scopedOptionValue(settingsTargetObjectIndex_, settingsTargetVolumeIndex_, key, {});
    if (volVal.isValid())
      obj[QStringLiteral("volume")] = QJsonValue::fromVariant(volVal);
    else
      obj[QStringLiteral("volume")] = QJsonValue::Null;
  }
  if (settingsTargetPlateIndex_ >= 0) {
    auto plateVal = projectService_->plateScopedOptionValue(settingsTargetPlateIndex_, key, {});
    if (plateVal.isValid())
      obj[QStringLiteral("plate")] = QJsonValue::fromVariant(plateVal);
    else
      obj[QStringLiteral("plate")] = QJsonValue::Null;
  }
  return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

int ConfigViewModel::scopeOverrideCount() const
{
  if (!projectService_) return 0;
  int count = 0;
  if (settingsScope_ == "object" && settingsTargetObjectIndex_ >= 0)
    count = projectService_->scopedOverrideCount(settingsTargetObjectIndex_, -1);
  else if (settingsScope_ == "volume" && settingsTargetObjectIndex_ >= 0 && settingsTargetVolumeIndex_ >= 0)
    count = projectService_->scopedOverrideCount(settingsTargetObjectIndex_, settingsTargetVolumeIndex_);
  else if (settingsScope_ == "plate" && settingsTargetPlateIndex_ >= 0)
    count = projectService_->plateScopedOverrideCount(settingsTargetPlateIndex_);
  return count;
}

QString ConfigViewModel::scopeOverriddenKey(int index) const
{
  if (!projectService_ || index < 0) return {};
  if (settingsScope_ == "object" && settingsTargetObjectIndex_ >= 0)
    return projectService_->scopedOverriddenKey(settingsTargetObjectIndex_, -1, index);
  if (settingsScope_ == "volume" && settingsTargetObjectIndex_ >= 0 && settingsTargetVolumeIndex_ >= 0)
    return projectService_->scopedOverriddenKey(settingsTargetObjectIndex_, settingsTargetVolumeIndex_, index);
  if (settingsScope_ == "plate" && settingsTargetPlateIndex_ >= 0)
    return projectService_->plateScopedOverriddenKey(settingsTargetPlateIndex_, index);
  return {};
}

bool ConfigViewModel::resetScopeOverride(const QString &key)
{
  if (!projectService_) return false;
  bool ok = false;
  if (settingsScope_ == "object" && settingsTargetObjectIndex_ >= 0)
    ok = projectService_->resetScopedOptionValue(settingsTargetObjectIndex_, -1, key);
  else if (settingsScope_ == "volume" && settingsTargetObjectIndex_ >= 0 && settingsTargetVolumeIndex_ >= 0)
    ok = projectService_->resetScopedOptionValue(settingsTargetObjectIndex_, settingsTargetVolumeIndex_, key);
  else if (settingsScope_ == "plate" && settingsTargetPlateIndex_ >= 0)
    ok = projectService_->resetPlateScopedOptionValue(settingsTargetPlateIndex_, key);
  if (ok) {
    applyScopeValues();
    emit stateChanged();
  }
  return ok;
}

void ConfigViewModel::resetAllScopeOverrides()
{
  if (!projectService_) return;
  int count = scopeOverrideCount();
  // Collect keys first since resetting changes the count
  QStringList keys;
  for (int i = 0; i < count; ++i)
    keys.append(scopeOverriddenKey(i));
  for (const auto &key : keys)
    resetScopeOverride(key);
}

// ── Global modified options (对齐上游 Tab::modified_options) ──────────

int ConfigViewModel::globalModifiedCount() const
{
  return tierModifiedCount(activePresetTier_);
}

QVariantMap ConfigViewModel::editableValuesMapForTier(const QString &tier) const
{
  const auto edited = editableValuesForTier(tier);
  QVariantMap values;
  for (auto it = edited.cbegin(); it != edited.cend(); ++it)
    values.insert(it.key(), it.value());
  return values;
}

QStringList ConfigViewModel::tierModifiedKeys(const QString &tier) const
{
  // One diff per tier. A new-project dialog may show all three at once.
  const auto effective = effectivePresetValuesForTier(tier);
  const auto reference = referenceValuesForTier(tier);
  QStringList keys;
  for (auto it = effective.cbegin(); it != effective.cend(); ++it)
    if (reference.value(it.key()) != it.value())
      keys.append(it.key());
  keys.sort();
  return keys;
}

bool ConfigViewModel::applyNewProjectPresets(NewProjectPresetAction action,
                                             const QVariantMap &keysByTier,
                                             const QVariantMap &namesByTier,
                                             const QStringList &overwriteTiers)
{
  if (!presetService_)
    return false;
  // PresetBundle::save_changes_for_preset starts with the stored preset
  // for unchecked keys. Build every tier first so one dirty tier cannot
  // affect another tier's comparison while the transaction is in flight.
  struct Tier {
    QString id;
    int category;
    QString &current;
    QHash<QString, QVariant> &edited;
    QHash<QString, QVariant> result;
    QString target;
    bool keepEdits = false;
  };
  Tier tiers[] = {
      {QStringLiteral("print"), PresetService::PrintCat, currentPrintPreset_, printPresetValues_, {}, {}},
      {QStringLiteral("filament"), PresetService::FilamentCat, currentFilamentPreset_, filamentPresetValues_, {}, {}},
      {QStringLiteral("printer"), PresetService::PrinterCat, currentPrinterPreset_, printerPresetValues_, {}, {}}};
  QList<PresetService::PresetSaveRequest> writes;
  for (auto &tier : tiers)
  {
    tier.result = selectedPresetValuesForTier(tier.id);
    if (action == NewProjectPresetAction::Discard)
      continue;
    const QStringList dirty = tierModifiedKeys(tier.id);
    const QStringList checked = keysByTier.contains(tier.id)
        ? keysByTier.value(tier.id).toStringList() : dirty;
    QStringList selected;
    for (const auto &key : dirty)
      if (checked.contains(key) && (tier.edited.contains(key) ||
          (tier.category == PresetService::PrinterCat && key == QLatin1String("extruders_count"))))
        selected.append(key);
    if (tier.category == PresetService::PrinterCat) {
      if (!overlayPrinterOptions(tier.result, tier.edited, selected))
        return false;
    } else {
      for (const auto &key : selected)
        tier.result.insert(key, tier.edited.value(key));
    }
    tier.keepEdits = !selected.isEmpty();
    if (action != NewProjectPresetAction::Save || !tier.keepEdits)
      continue;

    const bool replace = overwriteTiers.contains(tier.id);
    tier.target = namesByTier.value(tier.id).toString();
    if (replace)
    {
      if (tier.target != tier.current || !presetService_->isUserPreset(tier.target)
          || presetIsProjectEmbedded(tier.target))
        return false;
    }
    else if (savePresetNameErrorCode(tier.category, tier.target) != SavePresetNameValid
             || presetService_->hasPreset(tier.target))
      return false;
    const QString parent = replace ? presetService_->presetInherits(tier.current) : tier.current;
    writes.append({tier.category, tier.target, tier.result, parent, replace, tier.current});
  }
  if (action == NewProjectPresetAction::Save && !presetService_->savePresetBatch(writes))
    return false;

  for (auto &tier : tiers)
  {
    if (!tier.target.isEmpty())
    {
      tier.current = tier.target;
      presetService_->setSelectedPresetForCategory(tier.category, tier.target);
      tier.result = presetService_->presetValues(tier.target);
    }
    tier.edited = std::move(tier.result);
    if (action == NewProjectPresetAction::Keep && tier.keepEdits)
      markTierHandEdited(tier.id);
    else
      clearTierHandEdited(tier.id);
  }
  currentPreset_ = currentPrintPreset_;
  if (!writes.isEmpty())
    refreshPresetDerivedState();
  mergePresetHierarchy();
  emit stateChanged();
  emit sliceAffectingConfigChanged();
  return true;
}

int ConfigViewModel::tierModifiedCount(const QString &tierName) const
{
  const QString tier = normalizedTier(tierName);
  const auto effective = effectivePresetValuesForTier(tier);
  const auto reference = referenceValuesForTier(tier);
  int count = 0;
  for (auto it = effective.cbegin(); it != effective.cend(); ++it)
  {
    if (reference.value(it.key()) != it.value())
      ++count;
  }
  return count;
}

QHash<QString, QVariant> ConfigViewModel::mergedConfigValues() const
{
  return globalOptionValues_;
}

QVariant ConfigViewModel::effectiveTierValue(const QString &tier, const QString &key) const
{
  return effectivePresetValuesForTier(tier).value(key);
}

namespace
{
/// preset_type_options gate (Tab.cpp:1645-1654): the key must belong to the
/// tier's upstream option set (Slic3r::Preset::printer/filament/print_options).
bool keyBelongsToTier(const QString &tier, const QString &key)
{
  const QByteArray keyUtf8 = key.toUtf8();
  const std::string keyStd = keyUtf8.toStdString();
  if (tier == QStringLiteral("printer"))
  {
    const auto options = Slic3r::Preset::printer_options();
    return std::find(options.begin(), options.end(), keyStd) != options.end();
  }
  if (tier == QStringLiteral("filament"))
  {
    const auto options = Slic3r::Preset::filament_options();
    return std::find(options.begin(), options.end(), keyStd) != options.end();
  }
  const auto options = Slic3r::Preset::print_options();
  return std::find(options.begin(), options.end(), keyStd) != options.end();
}
} // namespace

QVariantMap ConfigViewModel::applyPresetConfigValues(const QString &tierName, const QVariantMap &values)
{
  // Upstream Tab::apply_preset_config_values (Tab.hpp:440-461,
  // Tab.cpp:1700-1771): validate the whole batch on a scratch basis, then
  // write every key through the hand-edit path, mark the tier dirty without
  // saving, and roll back on failure. The caller's QVariantMap result
  // mirrors the upstream std::invalid_argument contract.
  QVariantMap result;
  result.insert(QStringLiteral("ok"), false);
  result.insert(QStringLiteral("error"), QStringLiteral("none"));

  // Explicit tier validation: unlike normalizedTier, an unknown string is a
  // rejection here, not a silent fallback to print (Tab.cpp:1645-1654).
  QString tier;
  if (tierName == QStringLiteral("printer") || tierName == QStringLiteral("machine"))
    tier = QStringLiteral("printer");
  else if (tierName == QStringLiteral("filament"))
    tier = QStringLiteral("filament");
  else if (tierName == QStringLiteral("print") || tierName == QStringLiteral("process"))
    tier = QStringLiteral("print");
  else
  {
    result.insert(QStringLiteral("error"), QStringLiteral("unsupported_tier"));
    result.insert(QStringLiteral("message"),
                  tr("'%1' is not a preset tier.").arg(tierName));
    return result;
  }
  if (!presetService_)
  {
    result.insert(QStringLiteral("error"), QStringLiteral("no_service"));
    result.insert(QStringLiteral("message"), tr("Preset service is unavailable."));
    return result;
  }
  ConfigOptionModel *model = optionModelForTier(tier);
  if (!model)
  {
    result.insert(QStringLiteral("error"), QStringLiteral("no_service"));
    result.insert(QStringLiteral("message"), tr("Option model is unavailable."));
    return result;
  }

  // Phase 1: the whole batch validates before any state changes
  // (Tab.cpp:1712-1733). The Q_INVOKABLE surface carries a QVariantMap (no
  // duplicates possible); the sorted-key order is the deterministic write
  // order for the same reason upstream rejects duplicates.
  QVector<QPair<QString, QVariant>> pairs;
  pairs.reserve(values.size());
  for (auto it = values.constBegin(); it != values.constEnd(); ++it)
    pairs.append({it.key(), it.value()});
  const PresetValueTransaction::Plan plan =
      PresetValueTransaction::plan(*model,
                                   [&tier](const QString &key) { return keyBelongsToTier(tier, key); },
                                   pairs);
  if (!plan.ok)
  {
    result.insert(QStringLiteral("error"), plan.errorKind);
    result.insert(QStringLiteral("key"), plan.errorKey);
    result.insert(QStringLiteral("message"), plan.errorMessage);
    return result;
  }

  const QHash<QString, QVariant> before = editableValuesForTier(tier);
  QStringList writtenKeys;
  applyingPresetBatch_ = true;

  // Phase 2: all-or-nothing through the hand-edit path. Enum entries write
  // their normalized enum_values key / int (setEnumIndex), everything else
  // the raw value (Tab.cpp:1674-1686 commit_preset_config_value).
  bool ok = PresetValueTransaction::commit(
      plan.writes,
      [this, model, &tier, &writtenKeys](int row, const QVariant &value) {
        const QString key = model->optKey(row);
        const int enumIdx = model->enumValueIndex(row, value);
        if (enumIdx >= 0 && model->optType(row) == QStringLiteral("enum"))
          model->setEnumIndex(row, enumIdx);
        else
          model->setValue(row, value);
        commitTierEdit(tier, key, model->optValue(row));
        writtenKeys.append(key);
        return true;
      },
      [this, &tier, &before]() {
        // Roll back to the pre-batch snapshot (Tab.cpp:1735-1763) and let
        // the tail pass recompute every derived state from it.
        if (tier == QStringLiteral("printer"))
          printerPresetValues_ = before;
        else if (tier == QStringLiteral("filament"))
          filamentPresetValues_ = before;
        else
          printPresetValues_ = before;
      });

  applyingPresetBatch_ = false;

  // Single convergence pass for either outcome -- the restored snapshot and
  // the written values both flow through the same pipeline as a hand edit
  // (Tab.cpp:1765-1770 reload_config + update_dirty + update).
  updateMergedPresetValues();
  applyScopeValues();
  emit stateChanged();
  emit sliceAffectingConfigChanged();

  if (!ok)
  {
    result.insert(QStringLiteral("error"), QStringLiteral("apply_failed"));
    result.insert(QStringLiteral("message"),
                  tr("Applying the preset values failed; the previous values were restored."));
    return result;
  }

  // A batch write IS a hand edit: the queued presetsChanged refresh must
  // never reload this tier over it.
  markTierHandEdited(tier);

  // inactiveKeys after the recompute (D2): the caller hints instead of
  // letting disabled / hidden writes look like no-ops.
  QStringList inactiveKeys;
  for (const QString &key : std::as_const(writtenKeys))
  {
    if (model->isFieldDisabled(key) || model->isLineHidden(key))
      inactiveKeys.append(key);
  }
  result.insert(QStringLiteral("ok"), true);
  result.insert(QStringLiteral("writtenKeys"), writtenKeys);
  result.insert(QStringLiteral("inactiveKeys"), inactiveKeys);
  return result;
}

void ConfigViewModel::applyProjectConfig(const QHash<QString, QVariant> &config)
{
  if (mixedEditor_)
    mixedEditor_->invalidate();
  if (config.isEmpty()) return;

  // Prefer a valid OWzx selection. A stale or wrong-tier local ID must
  // not hide the upstream ID. Persist the canonical name after a vendor
  // rename so subsequent saves and slice headers identify the live preset.
  const auto selectedName = [&](int category, const QString &local, const QString &upstream) {
    if (presetService_) {
      for (const auto &key : {local, upstream}) {
        const auto name = presetService_->resolvePresetName(config.value(key).toString());
        if (!name.isEmpty() && presetService_->presetCategory(name) == category)
          return name;
      }
    }
    return QString();
  };
  const auto printer = selectedName(PresetService::PrinterCat, QStringLiteral("printer_preset_id"),
                                    QStringLiteral("printer_settings_id"));
  if (!printer.isEmpty())
    setCurrentPrinterPreset(printer);

  const auto process = selectedName(PresetService::PrintCat, QStringLiteral("print_preset_id"),
                                    QStringLiteral("print_settings_id"));
  if (!process.isEmpty())
    setCurrentPrintPreset(process);

  // Decode each slot before resolving aliases. A missing first entry
  // never promotes a later material to the global selection.
  const auto local = config.value(QStringLiteral("filament_presets"));
  const auto upstream = PresetService::decodeFilamentSlots(config.value(QStringLiteral("filament_settings_id")));
  QStringList slotNames;
  if (presetService_) {
    const auto filaments = presetService_->resolveProjectFilaments(
        local, upstream, config.value(QStringLiteral("filament_preset_id")));
    if (!filaments.selected.isEmpty())
      setCurrentFilamentPreset(filaments.selected);
    if (local.isValid() || !upstream.isEmpty())
      slotNames = filaments.names;
  } else {
    slotNames = PresetService::decodeFilamentSlots(local);
    if (slotNames.isEmpty())
      slotNames = upstream;
  }
  if (!slotNames.isEmpty())
    filamentSlotPresets_ = slotNames.mid(1);

  // C6: per-slot colours (upstream project_config.filament_colour). Entries
  // equal to the slot preset's own colour stay implicit.
  filamentSlotColours_.clear();
  const QStringList colours = PresetService::decodeFilamentSlots(config.value(QStringLiteral("filament_colour")));
  for (int slot = 0; slot < colours.size() && slot < filamentSlotCount(); ++slot)
  {
    const QString c = colours.at(slot).trimmed();
    filamentSlotColours_.append(QColor::isValidColorName(c)
                                    ? QColor(c).name(QColor::HexRgb).toUpper()
                                    : QString());
  }

  // v2.5.3 B4 (混色): restore the 7 project-level mixed-filament keys into
  // the metadata arrays (upstream PresetBundle load_mixed_filament_settings,
  // PresetBundle.cpp:3888-3902). Bools accept "1"/"0" string lists (the
  // engine's coBools serialize) or bool lists; the per-slot text keys pass
  // through verbatim; a comma-joined single string (the engine-load path
  // serializes vectors that way) is split first.
  const auto mixedListValue = [](const QVariant &raw) -> QStringList {
    if (raw.typeId() == QMetaType::QStringList || raw.typeId() == QMetaType::QVariantList)
    {
      QStringList out;
      for (const QVariant &item : raw.toList())
        out.append(item.toString());
      return out;
    }
    const QString text = raw.toString();
    if (text.isEmpty())
      return {};
    return text.split(QLatin1Char(','));
  };
  {
    const QStringList flags = mixedListValue(config.value(QStringLiteral("filament_is_mixed")));
    if (flags.isEmpty() && !slotNames.isEmpty())
      resizeMixedMetadata(0);
    if (!flags.isEmpty())
    {
      filamentMixedFlags_ = flags;
      filamentMixedSources_ = mixedListValue(config.value(QStringLiteral("owzx_mixed_color_source")));
      if (!filamentMixedSources_.isEmpty())
        static_cast<MixedFilamentEditor *>(mixedEditor())->ensureCatalog();
      filamentMixedComponents_ =
          mixedListValue(config.value(QStringLiteral("filament_mixed_components")));
      filamentMixedSublayerRatios_ =
          mixedListValue(config.value(QStringLiteral("filament_mixed_sublayer_ratios")));
      filamentMixedGradientFlags_ =
          mixedListValue(config.value(QStringLiteral("filament_mixed_gradient")));
      filamentMixedGradientRange_ =
          mixedListValue(config.value(QStringLiteral("filament_mixed_gradient_range")));
      filamentMixedGradientCurve_ =
          mixedListValue(config.value(QStringLiteral("filament_mixed_gradient_curve")));
      filamentMixedGradientPerPart_ =
          mixedListValue(config.value(QStringLiteral("filament_mixed_gradient_per_part")));
      // Sizing invariant: the arrays ride the (possibly grown) slot vector
      // with the same resize_mixed_filament_metadata defaults upstream uses.
      resizeMixedMetadata(filamentSlotCount());
      // Gradient-curve healing (upstream sanitize_mixed_gradient_curve_array,
      // FilamentMixer.cpp:636-650): a corrupted single-point curve clears to
      // the linear range fallback.
      for (int i = 0; i < filamentMixedGradientCurve_.size(); ++i)
      {
        const QString &curveText = filamentMixedGradientCurve_.at(i);
        if (!curveText.isEmpty()
            && OWzx::MixedFilamentService::parseGradientCurveAnchors(curveText).isEmpty())
          filamentMixedGradientCurve_[i] = QString();
      }
    }
  }

  // Project vectors are flattened by slot (and sometimes by nozzle
  // variant). Split them once, before applying the remaining print keys.
  QSet<QString> consumed;
  if (!slotNames.isEmpty()) {
    additionalFilamentEdits_.clear();
    OWzx::SliceConfigInputs inputs;
    inputs.filamentSlotNames = slotNames;
    inputs.filamentSlotValues = slotFilamentPresetValues();
    const auto defaults = OWzx::SliceConfigBuilder::projectFilamentValues(inputs);
    auto edits = OWzx::splitProjectFilamentColumns(config, defaults, slotNames);
    consumed = std::move(edits.consumed);
    if (!edits.bySlot.first().isEmpty()) {
      filamentPresetValues_.insert(edits.bySlot.first());
      markTierHandEdited(QStringLiteral("filament"));
    }
    edits.bySlot.removeFirst();
    additionalFilamentEdits_ = std::move(edits.bySlot);
  }

  // Preset::printer_options includes machine limits and nozzle columns.
  // Keep their project values on the machine that owns them, so a process
  // compatible with both printers cannot carry equipment across a switch.
  static const auto machineKeys = [] {
    QSet<QString> keys;
    for (const auto &key : Slic3r::Preset::printer_options())
      keys.insert(QString::fromStdString(key));
    for (const auto &key : Slic3r::Preset::print_options())
      keys.remove(QString::fromStdString(key));
    for (const auto &key : Slic3r::Preset::filament_options())
      keys.remove(QString::fromStdString(key));
    return keys;
  }();
  for (auto it = config.constBegin(); it != config.constEnd(); ++it)
  {
    const QString &key = it.key();
    if (consumed.contains(key))
      continue;
    // Skip meta keys that aren't real config options
    if (key == QStringLiteral("printer_preset_id") ||
        key == QStringLiteral("filament_preset_id") ||
        key == QStringLiteral("print_preset_id") ||
        key == QStringLiteral("filament_presets") ||
        key == QStringLiteral("printer_settings_id") ||
        key == QStringLiteral("print_settings_id") ||
        key == QStringLiteral("filament_settings_id") ||
        key == QStringLiteral("filament_colour") ||
        key == QStringLiteral("print_sequence") ||
        key == QStringLiteral("total_filament_names"))
      continue;
    // v2.5.3 B4: the 7 mixed-filament arrays were consumed into the project
    // metadata above; dumping them into the print tier would shadow the
    // live slot-state truth with a stale copy.
    if (key == QStringLiteral("owzx_mixed_color_source") ||
        key == QStringLiteral("filament_is_mixed") ||
        key == QStringLiteral("filament_mixed_components") ||
        key == QStringLiteral("filament_mixed_sublayer_ratios") ||
        key == QStringLiteral("filament_mixed_gradient") ||
        key == QStringLiteral("filament_mixed_gradient_range") ||
        key == QStringLiteral("filament_mixed_gradient_curve") ||
        key == QStringLiteral("filament_mixed_gradient_per_part"))
      continue;
    if (machineKeys.contains(key)) {
      printerPresetValues_[key] = it.value();
      markTierHandEdited(QStringLiteral("printer"));
      continue;
    }
    printPresetValues_[key] = it.value();
  }
  // The file can select a local preset as well as specify its own scripts.
  // Suppress both only in the project editing copy. A later manual edit or
  // explicit preset choice may configure post-processing again.
  const auto scripts = QStringLiteral("post_process");
  const bool ignored = owzx::clearImportedScripts(printPresetValues_);
  if (printerPresetValues_.contains(scripts) || filamentPresetValues_.contains(scripts))
    printPresetValues_[scripts] = QStringList{};
  if (ignored)
    emit projectScriptsIgnored();
  if (!config.isEmpty())
  {
    // Project overlays are unsaved work: a background preset-store reload
    // must not drop the imported parameters.
    markTierHandEdited(QStringLiteral("print"));
  }

  updateMergedPresetValues();
  applyScopeValues();

  if (refreshPendingMixes())
    refreshDynamicEnumOptions();

  // Sync individual Q_PROPERTY values from merged config
  if (globalOptionValues_.contains(QStringLiteral("speed_print")))
    printSpeed_ = globalOptionValues_.value(QStringLiteral("speed_print")).toInt();
  if (globalOptionValues_.contains(QStringLiteral("support_material")))
    supportEnabled_ = globalOptionValues_.value(QStringLiteral("support_material")).toBool();
  if (globalOptionValues_.contains(QStringLiteral("infill_density")))
    infillDensity_ = globalOptionValues_.value(QStringLiteral("infill_density")).toInt();
  if (globalOptionValues_.contains(QStringLiteral("temperature")))
    nozzleTemp_ = globalOptionValues_.value(QStringLiteral("temperature")).toInt();
  if (globalOptionValues_.contains(QStringLiteral("bed_temperature")))
    bedTemp_ = globalOptionValues_.value(QStringLiteral("bed_temperature")).toInt();
  if (globalOptionValues_.contains(QStringLiteral("wall_loops")))
    wallCount_ = globalOptionValues_.value(QStringLiteral("wall_loops")).toInt();
  if (globalOptionValues_.contains(QStringLiteral("top_solid_layers")))
    topLayers_ = globalOptionValues_.value(QStringLiteral("top_solid_layers")).toInt();
  if (globalOptionValues_.contains(QStringLiteral("bottom_solid_layers")))
    bottomLayers_ = globalOptionValues_.value(QStringLiteral("bottom_solid_layers")).toInt();
  if (globalOptionValues_.contains(QStringLiteral("brim_width")))
    enableBrim_ = globalOptionValues_.value(QStringLiteral("brim_width")).toDouble() > 0;

  emit stateChanged();
}

QString ConfigViewModel::globalModifiedKey(int index) const
{
  return tierModifiedKey(activePresetTier_, index);
}

QString ConfigViewModel::tierModifiedKey(const QString &tierName, int index) const
{
  if (index < 0)
    return {};
  const QString tier = normalizedTier(tierName);
  const auto effective = effectivePresetValuesForTier(tier);
  const auto reference = referenceValuesForTier(tier);
  int pos = 0;
  for (auto it = effective.cbegin(); it != effective.cend(); ++it)
  {
    if (reference.value(it.key()) != it.value())
    {
      if (pos == index)
        return it.key();
      ++pos;
    }
  }
  return {};
}

QString ConfigViewModel::globalModifiedCurrentValue(const QString &key) const
{
  return tierModifiedCurrentValue(activePresetTier_, key);
}

QString ConfigViewModel::tierModifiedCurrentValue(const QString &tierName, const QString &key) const
{
  return effectivePresetValuesForTier(tierName).value(key).toString();
}

QString ConfigViewModel::globalModifiedDefaultValue(const QString &key) const
{
  return tierModifiedDefaultValue(activePresetTier_, key);
}

QString ConfigViewModel::tierModifiedDefaultValue(const QString &tierName, const QString &key) const
{
  return referenceValuesForTier(tierName).value(key).toString();
}

QString ConfigViewModel::globalModifiedCategory(const QString &key) const
{
  return tierModifiedCategory(activePresetTier_, key);
}

QString ConfigViewModel::tierModifiedCategory(const QString &tierName, const QString &key) const
{
  ConfigOptionModel *model = optionModelForTier(normalizedTier(tierName));
  if (!model)
    return {};
  const int idx = model->indexOfKey(key);
  return idx < 0 ? QString() : model->hierarchyLabel(model->optPage(idx));
}

QString ConfigViewModel::globalModifiedGroup(const QString &key) const
{
  return tierModifiedGroup(activePresetTier_, key);
}

QString ConfigViewModel::tierModifiedGroup(const QString &tierName, const QString &key) const
{
  ConfigOptionModel *model = optionModelForTier(normalizedTier(tierName));
  if (!model)
    return {};
  const int idx = model->indexOfKey(key);
  return idx < 0 ? QString() : model->hierarchyLabel(model->optGroup(idx));
}

QString ConfigViewModel::globalModifiedLabel(const QString &key) const
{
  return tierModifiedLabel(activePresetTier_, key);
}

QString ConfigViewModel::tierModifiedLabel(const QString &tierName, const QString &key) const
{
  ConfigOptionModel *model = optionModelForTier(normalizedTier(tierName));
  if (!model)
    return key;
  const int idx = model->indexOfKey(key);
  return idx < 0 ? key : model->data(model->index(idx), ConfigOptionModel::DisplayLabelRole).toString();
}

bool ConfigViewModel::resetGlobalOption(const QString &key)
{
  return resetOptionForTier(activePresetTier_, key);
}

bool ConfigViewModel::resetOptionForTier(const QString &tierName, const QString &key)
{
  const QString tier = normalizedTier(tierName);
  if (tier == QStringLiteral("printer") && key == QLatin1String("extruders_count"))
  {
    const auto presetValues = selectedPresetValuesForTier(QStringLiteral("printer"));
    setPrinterExtruderCount(extruderCountFromValues(presetValues));
    return true;
  }
  const QVariant before = effectivePresetValuesForTier(tier).value(key);
  const auto presetValues = selectedPresetValuesForTier(tier);
  const auto fallbackValues = referenceValuesForTier(tier);
  if (!presetValues.contains(key) && !fallbackValues.contains(key))
    return false;
  const QVariant target = presetValues.contains(key) ? presetValues.value(key) : fallbackValues.value(key);
  if (tier == QStringLiteral("printer"))
    printerPresetValues_.insert(key, target);
  else if (tier == QStringLiteral("filament"))
    filamentPresetValues_.insert(key, target);
  else
    printPresetValues_.insert(key, target);
  updateMergedPresetValues();
  applyScopeValues();
  emit stateChanged();
  if (before != target)
    emit sliceAffectingConfigChanged();
  return true;
}

void ConfigViewModel::resetAllGlobalOptions()
{
  resetAllOptionsForTier(activePresetTier_);
}

void ConfigViewModel::resetAllOptionsForTier(const QString &tierName)
{
  const QString tier = normalizedTier(tierName);
  const auto before = effectivePresetValuesForTier(tier);
  const auto presetValues = selectedPresetValuesForTier(tier);
  if (tier == QStringLiteral("printer"))
    printerPresetValues_ = presetValues;
  else if (tier == QStringLiteral("filament"))
    filamentPresetValues_ = presetValues;
  else
    printPresetValues_ = presetValues;
  clearTierHandEdited(tier);
  updateMergedPresetValues();
  applyScopeValues();
  emit stateChanged();
  if (before != effectivePresetValuesForTier(tier))
    emit sliceAffectingConfigChanged();
}

bool ConfigViewModel::revertToSavedPreset()
{
  return revertPresetForTier(activePresetTier_);
}

bool ConfigViewModel::revertPresetForTier(const QString &tierName)
{
  const QString tier = normalizedTier(tierName);
  if (!presetService_ || !isPresetDirtyForTier(tier))
    return false;
  if (tier == QStringLiteral("printer"))
    printerPresetValues_ = selectedPresetValuesForTier(tier);
  else if (tier == QStringLiteral("filament"))
    filamentPresetValues_ = selectedPresetValuesForTier(tier);
  else
    printPresetValues_ = selectedPresetValuesForTier(tier);
  clearTierHandEdited(tier);
  updateMergedPresetValues();
  applyScopeValues();
  emit stateChanged();
  emit sliceAffectingConfigChanged();
  return true;
}

bool ConfigViewModel::restoreAllSystemValues()
{
  return restoreSystemValuesForTier(activePresetTier_);
}

bool ConfigViewModel::restoreSystemValuesForTier(const QString &tierName)
{
  if (!presetService_)
    return false;
  const QString tier = normalizedTier(tierName);
  QString presetName;
  if (tier == QStringLiteral("printer"))
    presetName = currentPrinterPreset_;
  else if (tier == QStringLiteral("filament"))
    presetName = currentFilamentPreset_;
  else
    presetName = currentPrintPreset_;
  if (presetName.isEmpty())
    return false;

  const auto before = effectivePresetValuesForTier(tier);
  const auto systemValues = presetService_->presetSystemValues(presetName);
  if (systemValues.isEmpty())
    return false;
  if (tier == QStringLiteral("printer"))
    printerPresetValues_ = systemValues;
  else if (tier == QStringLiteral("filament"))
    filamentPresetValues_ = systemValues;
  else
    printPresetValues_ = systemValues;
  clearTierHandEdited(tier);
  updateMergedPresetValues();
  applyScopeValues();
  emit stateChanged();
  if (before != effectivePresetValuesForTier(tier))
    emit sliceAffectingConfigChanged();
  return true;
}

// SETTINGS-05 reset-group: reset all options in a named group to reference values.
// Per upstream Tab.cpp reset_group behavior.
void ConfigViewModel::resetGroup(const QString &tier, const QString &groupName)
{
  ConfigOptionModel *model = optionModelForTier(tier);
  if (!model)
    return;

  bool anyReset = false;
  for (int i = 0; i < model->rowCount(); ++i)
  {
    if (model->optGroup(i) == groupName)
    {
      model->resetOption(i);
      anyReset = true;
    }
  }
  if (anyReset)
  {
    emit stateChanged();
    emit sliceAffectingConfigChanged();
  }
}

// Per-option nullable flag proxy — delegates to optionModelForTier.
bool ConfigViewModel::optNullable(const QString &tier, int index) const
{
  ConfigOptionModel *model = optionModelForTier(tier);
  return model ? model->optNullable(index) : false;
}

// Per-option isVector flag proxy — delegates to optionModelForTier.
bool ConfigViewModel::optIsVector(const QString &tier, int index) const
{
  ConfigOptionModel *model = optionModelForTier(tier);
  return model ? model->optIsVector(index) : false;
}

// Per-option sidetext proxy — delegates to optionModelForTier.
QString ConfigViewModel::optSidetext(const QString &tier, int index) const
{
  ConfigOptionModel *model = optionModelForTier(tier);
  return model ? model->optSidetext(index) : QString();
}

// Group names for a given tier — delegates to optionModel->groupNames().
QStringList ConfigViewModel::groupNames(const QString &tier) const
{
  ConfigOptionModel *model = optionModelForTier(tier);
  return model ? model->groupNames() : QStringList();
}

// Per-group dirty count — delegates to optionModel->dirtyCountForGroup().
int ConfigViewModel::dirtyCountForGroup(const QString &tier, const QString &groupName) const
{
  ConfigOptionModel *model = optionModelForTier(tier);
  return model ? model->dirtyCountForGroup(groupName) : 0;
}

void ConfigViewModel::setUserMode(int mode)
{
  mode = qBound(0, mode, 2);
  if (mode == userMode_)
    return;
  userMode_ = mode;
  QSettings().setValue(QStringLiteral("Config/userMode"), userMode_);
  emit viewModeChanged();
}

void ConfigViewModel::setDeveloperMode(bool on)
{
  if (on == developerMode_)
    return;
  developerMode_ = on;
  emit viewModeChanged();
}

void ConfigViewModel::resolveFirmwareRetractionConflict(bool setRetractBeforeWipeTo100)
{
  const QHash<QString, QVariant> printer = effectivePresetValuesForTier(QStringLiteral("printer"));
  const auto sized = [&printer](const char *key, const QVariant &value) {
    const QVariant current = printer.value(QString::fromLatin1(key));
    const qsizetype n = current.typeId() == QMetaType::QVariantList ? qMax<qsizetype>(1, current.toList().size()) : 1;
    QVariantList list;
    for (qsizetype i = 0; i < n; ++i)
      list.append(value);
    return QVariant(list);
  };
  if (setRetractBeforeWipeTo100)
  {
    printerPresetValues_.insert(QStringLiteral("wipe"), sized("wipe", false));
    printerPresetValues_.insert(QStringLiteral("retract_before_wipe"), sized("retract_before_wipe", QStringLiteral("100%")));
  }
  else
  {
    printerPresetValues_.insert(QStringLiteral("use_firmware_retraction"), false);
  }
  updateMergedPresetValues();
  applyScopeValues();
  emit stateChanged();
  emit sliceAffectingConfigChanged();
}

void ConfigViewModel::cycleUserMode()
{
  if (developerMode_)
    return;
  setUserMode((userMode_ + 1) % 3);
}
