#pragma once
#include "core/services/CalibrationMaterial.h"

#include <QObject>
#include <QBitArray>
#include <QHash>
#include <QSet>
#include <QStringList>
#include <QList>
#include <QPointer>
#include <QVariant>
#include <functional>
#include <optional>

class PresetService;
class ProjectService;
class QTranslator;
class ConfigOptionModel;
class PresetListModel;
class EditorViewModel;
class MixedFilamentEditor;

class ConfigViewModel final : public QObject
{
  Q_OBJECT
  Q_PROPERTY(QStringList presetNames READ presetNames NOTIFY stateChanged)
  Q_PROPERTY(QString currentPreset READ currentPreset NOTIFY stateChanged)
  Q_PROPERTY(double layerHeight READ layerHeight NOTIFY stateChanged)
  Q_PROPERTY(int printSpeed READ printSpeed NOTIFY stateChanged)
  Q_PROPERTY(bool supportEnabled READ supportEnabled NOTIFY stateChanged)
  Q_PROPERTY(int infillDensity READ infillDensity NOTIFY stateChanged)
  Q_PROPERTY(int nozzleTemp READ nozzleTemp NOTIFY stateChanged)
  Q_PROPERTY(int bedTemp READ bedTemp NOTIFY stateChanged)
  Q_PROPERTY(int wallCount READ wallCount NOTIFY stateChanged)
  Q_PROPERTY(int topLayers READ topLayers NOTIFY stateChanged)
  Q_PROPERTY(int bottomLayers READ bottomLayers NOTIFY stateChanged)
  Q_PROPERTY(bool enableBrim READ enableBrim NOTIFY stateChanged)
  Q_PROPERTY(QObject *printOptions READ printOptions CONSTANT)
  Q_PROPERTY(QObject *machineOptions READ machineOptions CONSTANT)
  Q_PROPERTY(QObject *filamentOptions READ filamentOptions CONSTANT)
  Q_PROPERTY(QObject *presetList READ presetList CONSTANT)
  Q_PROPERTY(bool isPresetDirty READ isPresetDirty NOTIFY stateChanged)
  Q_PROPERTY(bool isPrintPresetDirty READ isPrintPresetDirty NOTIFY stateChanged)
  Q_PROPERTY(bool isFilamentPresetDirty READ isFilamentPresetDirty NOTIFY stateChanged)
  Q_PROPERTY(bool isPrinterPresetDirty READ isPrinterPresetDirty NOTIFY stateChanged)
  Q_PROPERTY(QString pendingUnsavedTier READ pendingUnsavedTier NOTIFY stateChanged)
  Q_PROPERTY(QString settingsScope READ settingsScope NOTIFY stateChanged)
  Q_PROPERTY(QString settingsTargetType READ settingsTargetType NOTIFY stateChanged)
  Q_PROPERTY(QString settingsTargetName READ settingsTargetName NOTIFY stateChanged)
  Q_PROPERTY(int settingsTargetObjectIndex READ settingsTargetObjectIndex NOTIFY stateChanged)
  Q_PROPERTY(int settingsTargetVolumeIndex READ settingsTargetVolumeIndex NOTIFY stateChanged)
  Q_PROPERTY(QString activePresetTier READ activePresetTier NOTIFY stateChanged)
  Q_PROPERTY(QStringList printerPresetNames READ printerPresetNames NOTIFY stateChanged)
  /// P4: nozzle-variant siblings of the current printer preset (upstream
  /// Sidebar combo_nozzle_dia, Plater.cpp:2652-2690: same printer_model,
  /// different nozzle), their diameter labels, and the nozzle-type label.
  Q_PROPERTY(QStringList printerVariantPresets READ printerVariantPresets NOTIFY stateChanged)
  Q_PROPERTY(QStringList printerVariantLabels READ printerVariantLabels NOTIFY stateChanged)
  Q_PROPERTY(QString nozzleTypeLabel READ nozzleTypeLabel NOTIFY presetLabelsChanged)
  Q_PROPERTY(QStringList filamentPresetNames READ filamentPresetNames NOTIFY stateChanged)
  Q_PROPERTY(QStringList printPresetNames READ printPresetNames NOTIFY stateChanged)
  Q_PROPERTY(QStringList compatibleFilamentPresetNames READ compatibleFilamentPresetNames NOTIFY stateChanged)
  Q_PROPERTY(QStringList compatiblePrintPresetNames READ compatiblePrintPresetNames NOTIFY stateChanged)
  Q_PROPERTY(QString currentPrinterPreset READ currentPrinterPreset NOTIFY stateChanged)
  // v5.15 (BEDTEX): absolute bed texture path for the selected printer
  // preset (empty when none). Feeds the viewport's textured bed quad.
  Q_PROPERTY(QString bedTextureFile READ bedTextureFile NOTIFY stateChanged)
  // v5.16 (BEDMODEL/BEDTYPE-TEX): bed_model STL + the BBL-only bed-type
  // texture system gates (upstream Tab.cpp on_presets_changed).
  Q_PROPERTY(QString bedModelFile READ bedModelFile NOTIFY stateChanged)
  Q_PROPERTY(bool bedTypeTexturesActive READ bedTypeTexturesActive NOTIFY stateChanged)
  Q_PROPERTY(bool bedCaliLinesActive READ bedCaliLinesActive NOTIFY stateChanged)
  Q_PROPERTY(QString bedTypeImagesDir READ bedTypeImagesDir NOTIFY stateChanged)
  Q_PROPERTY(QString currentFilamentPreset READ currentFilamentPreset NOTIFY stateChanged)
  Q_PROPERTY(QString currentPrintPreset READ currentPrintPreset NOTIFY stateChanged)
  Q_PROPERTY(QString lastPresetError READ lastPresetError NOTIFY stateChanged)
  Q_PROPERTY(bool currentPresetCombinationValid READ currentPresetCombinationValid NOTIFY stateChanged)
  Q_PROPERTY(QString currentPresetCompatibilityMessage READ currentPresetCompatibilityMessage NOTIFY stateChanged)
  Q_PROPERTY(QString pendingUnsavedAction READ pendingUnsavedAction NOTIFY stateChanged)
  Q_PROPERTY(QString pendingUnsavedTarget READ pendingUnsavedTarget NOTIFY stateChanged)
  Q_PROPERTY(bool hasPendingUnsavedChanges READ hasPendingUnsavedChanges NOTIFY stateChanged)
  Q_PROPERTY(int globalModifiedCount READ globalModifiedCount NOTIFY stateChanged)
  // v5.16 (PSET2-03): single dirty-guard modal gate. Three SettingsDialog
  // instances share this viewmodel and all connect
  // pendingUnsavedChangesRequested; begin/endUnsavedDialog makes only the
  // first listener open its modal (upstream shows exactly one
  // UnsavedChangesDialog at a time).
  Q_PROPERTY(bool unsavedDialogActive READ unsavedDialogActive NOTIFY stateChanged)
  // Settings-lifecycle fix: the window that won beginUnsavedDialog()
  // (registered through the owner argument). A refused listener reads it to
  // surface the active dialog instead of silently swallowing the close
  // request.
  Q_PROPERTY(QObject* unsavedDialogOwner READ unsavedDialogOwner NOTIFY stateChanged)
  // v5.16 (PSET2-05): sectioned display lists ("— 用户预设 —" / "— 系统预设 —"
  // separators + " (不兼容)" gray-out suffixes) for the preset combos
  // (upstream PresetComboBoxes.cpp:1281-1317 Project/User/System sections +
  // LABEL_ITEM_DISABLED graying).
  Q_PROPERTY(QStringList decoratedPrinterPresetNames READ decoratedPrinterPresetNames NOTIFY presetLabelsChanged)
  Q_PROPERTY(QStringList decoratedFilamentPresetNames READ decoratedFilamentPresetNames NOTIFY presetLabelsChanged)
  Q_PROPERTY(QStringList decoratedPrintPresetNames READ decoratedPrintPresetNames NOTIFY presetLabelsChanged)
  // Per-extruder filament compatibility bitmap (item i = 1 when
  // isFilamentCompatibleForSlot(i), else 0; length = 1 + slot count). NOTIFY
  // property replacement for the former QML-side compatRefreshTick counter —
  // consumers read list[i] with a binding-tracked dependency instead of
  // re-evaluating Q_INVOKABLEs on every tick.
  Q_PROPERTY(QStringList filamentSlotCompatibilityMessages READ filamentSlotCompatibilityMessages NOTIFY filamentSlotCompatibilityChanged)
  Q_PROPERTY(QList<int> filamentSlotCompatibility READ filamentSlotCompatibility NOTIFY filamentSlotCompatibilityChanged)
  // v2.5.3 B4: NOTIFY-ful mixed-slot info list for the sidebar rows
  // (mixedFilamentSlots() as a binding-tracked property; see the
  // filamentSlotCompatibility pattern above). The total / physical slot
  // counts ride the same pattern so QML bindings re-evaluate on
  // stateChanged instead of pinning the Q_INVOKABLE call result.
  Q_PROPERTY(QObject *mixedEditor READ mixedEditor CONSTANT)
  Q_PROPERTY(QVariantList mixedFilamentSlotList READ mixedFilamentSlots NOTIFY stateChanged)
  Q_PROPERTY(QStringList filamentSlotPresetNames READ filamentSlotPresetNames NOTIFY stateChanged)
  Q_PROPERTY(int filamentSlotTotal READ filamentSlotCount NOTIFY stateChanged)
  Q_PROPERTY(int physicalFilamentSlotCount READ physicalFilamentSlotCount NOTIFY stateChanged)
  // Settings visibility mode, app-wide like upstream app_config "user_mode"
  // (GUI_App::get_saved_mode / save_mode, GUI_App.cpp:8110-8164): 0 Simple,
  // 1 Advanced, 2 Expert. viewMode is the effective level a row's
  // ConfigOptionDef::mode is compared against -- comDevelop (3) while
  // developer mode is on (GUI_App::get_mode), where the switch is locked.
  Q_PROPERTY(int userMode READ userMode WRITE setUserMode NOTIFY viewModeChanged)
  Q_PROPERTY(int viewMode READ viewMode NOTIFY viewModeChanged)
  Q_PROPERTY(bool developerMode READ developerMode WRITE setDeveloperMode NOTIFY viewModeChanged)

public:
  explicit ConfigViewModel(PresetService *presetService, ProjectService *projectService, QObject *parent = nullptr);

  /// Phase 222 (FIL-COLOUR): expose the PresetService so EditorViewModel
  /// can sync active filament colours into ProjectService.
  PresetService *presetService() const { return presetService_; }

  void setDisplayLanguage(const QString &code);
  QStringList presetNames() const;
  QString currentPreset() const;
  double layerHeight() const;

  int printSpeed() const { return printSpeed_; }
  bool supportEnabled() const { return supportEnabled_; }
  int infillDensity() const { return infillDensity_; }
  int nozzleTemp() const { return nozzleTemp_; }
  int bedTemp() const { return bedTemp_; }
  int wallCount() const { return wallCount_; }
  int topLayers() const { return topLayers_; }
  int bottomLayers() const { return bottomLayers_; }
  bool enableBrim() const { return enableBrim_; }
  QString settingsScope() const { return settingsScope_; }
  QString settingsTargetType() const { return settingsTargetType_; }
  QString settingsTargetName() const { return settingsTargetName_; }
  int settingsTargetObjectIndex() const { return settingsTargetObjectIndex_; }
  int settingsTargetVolumeIndex() const { return settingsTargetVolumeIndex_; }
  QString activePresetTier() const { return activePresetTier_; }

  QObject *printOptions() const;
  QObject *machineOptions() const;
  QObject *filamentOptions() const;
  QObject *presetList() const;

  QStringList printerPresetNames() const;
  QStringList filamentPresetNames() const;
  QStringList printPresetNames() const;
  Q_INVOKABLE QStringList userPresetNamesForCategory(int category) const;
  QStringList compatibleFilamentPresetNames() const;
  QStringList compatiblePrintPresetNames() const;
  QString currentPrinterPreset() const { return currentPrinterPreset_; }
  QString bedTextureFile() const;
  QString bedModelFile() const;
  bool bedTypeTexturesActive() const;
  bool bedCaliLinesActive() const;
  /// Upstream Sidebar::should_show_SEMM_buttons (Plater.cpp:6574-6581):
  /// the edited printer preset carries single_extruder_multi_material or is
  /// a BBL-vendor preset. Gates the filament row action menu
  /// (Plater.cpp:3740-3760) and the titlebar +/- buttons (:6589-6597).
  Q_PROPERTY(bool filamentActionMenuAvailable READ filamentActionMenuAvailable NOTIFY stateChanged)
  bool filamentActionMenuAvailable() const;
  /// Same predicate from the plater side; the row count conditions stay at
  /// the call sites (+ shows for the gate alone, - only with >1 slots).
  Q_PROPERTY(bool canAddRemoveFilamentSlots READ canAddRemoveFilamentSlots NOTIFY stateChanged)
  bool canAddRemoveFilamentSlots() const;
  /// Global per-feature filament selectors whose values follow the removed
  /// slot (upstream Plater::on_filaments_delete handles support_filament /
  /// support_interface_filament; OWzx carries the same rule across every
  /// key wired to the slot-count dynamic enum).
  QHash<QString, QVariant> filamentSlotKeyValues() const;
  void applyFilamentSlotKeyValues(const QHash<QString, QVariant> &values);
  QString bedTypeImagesDir() const;
  QString currentFilamentPreset() const { return currentFilamentPreset_; }
  QString currentPrintPreset() const { return currentPrintPreset_; }
  QString lastPresetError() const { return lastPresetError_; }
  bool currentPresetCombinationValid() const;
  QString currentPresetCompatibilityMessage() const;
  QString pendingUnsavedAction() const { return pendingUnsavedAction_; }
  QString pendingUnsavedTarget() const { return pendingUnsavedTarget_; }
  bool hasPendingUnsavedChanges() const { return !pendingUnsavedAction_.isEmpty(); }
  bool unsavedDialogActive() const { return m_unsavedDialogActive; }
  QObject *unsavedDialogOwner() const { return m_unsavedDialogOwner.data(); }
  QStringList decoratedPrinterPresetNames() const;
  QStringList decoratedFilamentPresetNames() const;
  QStringList decoratedPrintPresetNames() const;
  /// Per-extruder compatibility bitmap (see the Q_PROPERTY above).
  QStringList filamentSlotCompatibilityMessages() const { return filamentSlotCompatibilityMessages_; }
  QList<int> filamentSlotCompatibility() const { return filamentSlotCompatibility_; }

  // ── SavePresetDialog support (upstream SavePresetDialog.cpp) ────────────
  /// upstream Item::m_save_to_project (SavePresetDialog.hpp:75): the
  /// "User Preset" / "Preset Inside Project" radio state. The radio writes it
  /// (SavePresetDialog.cpp:163-165), update() force-sets it when the typed
  /// name hits an existing preset (cpp:240-252), and Tab::save_preset reads
  /// it back via get_save_to_project_selection (cpp:371-376, Tab.cpp:7378).
  Q_PROPERTY(bool saveToProjectSelection READ saveToProjectSelection WRITE setSaveToProjectSelection NOTIFY stateChanged)

  /// Save-name validation severity (upstream Item::ValidationType, hpp:40-45).
  enum SavePresetValidationType
  {
    SavePresetValid = 0,
    SavePresetWarning = 1,
    SavePresetNoValid = 2
  };
  /// Error codes returned by savePresetNameErrorCode, in the upstream
  /// Item::update() check order (SavePresetDialog.cpp:182-237).
  enum SavePresetNameError
  {
    SavePresetNameValid = 0,
    SavePresetNameIllegalChars = 1,     // cpp:182-191
    SavePresetNameIllegalSuffix = 2,    // cpp:193-196, " (modified)"
    SavePresetNameReserved = 3,         // cpp:198-202, three exact names
    SavePresetNameSystemOverwrite = 4,  // cpp:204-208, can_overwrite()
    SavePresetNameEmpty = 5,            // cpp:219-222
    SavePresetNameLeadingSpace = 6,     // cpp:224-227
    SavePresetNameTrailingSpace = 7,    // cpp:229-232
    SavePresetNameAliasConflict = 8     // cpp:234-237
  };
  /// Warning codes returned by savePresetNameWarningCode (cpp:210-217); a
  /// warning keeps the save allowed (upstream Warning type).
  enum SavePresetNameWarning
  {
    SavePresetNameNoWarning = 0,
    SavePresetNameExists = 1,
    SavePresetNameExistsIncompatible = 2
  };
  /// Physical-printer save actions (upstream ActionType, hpp:29-35).
  enum PhysicalPrinterAction
  {
    PhysicalPrinterChangePreset = 0,
    PhysicalPrinterAddPreset = 1,
    PhysicalPrinterSwitch = 2,
    PhysicalPrinterUndefAction = 3
  };

  bool saveToProjectSelection() const { return m_saveToProject; }
  void setSaveToProjectSelection(bool saveToProject);
  /// cpp:167-168: initial radio state = the edited preset's
  /// is_project_embedded.
  Q_INVOKABLE bool editedPresetIsProjectEmbedded(int category) const;
  /// cpp:240-252: an existing preset drives the forced/disabled radio state.
  Q_INVOKABLE bool presetIsProjectEmbedded(const QString &name) const;
  void clearProjectEmbeddedPresets();
  /// cpp:39-45: upstream suggested-name derivation. is_system ->
  /// "<name> - <suffix>", a trailing ".ini" is stripped; the is_default and
  /// bundle-alias branches have no counterpart in this backend and never
  /// apply (documented in the implementation).
  Q_INVOKABLE QString suggestedSavePresetName(int category, const QString &suffix) const;
  /// cpp:182-237 minus the cpp:210 overwrite notice (see
  /// savePresetNameWarningCode): a SavePresetNameError code for the typed
  /// name. Validates the raw text, so callers must not trim first.
  Q_INVOKABLE int savePresetNameErrorCode(int category, const QString &name) const;
  /// cpp:210-217: the overwrite-notice severity for an existing preset name
  /// (0 = no warning; the save itself stays allowed).
  Q_INVOKABLE int savePresetNameWarningCode(int category, const QString &name) const;
  /// cpp:116: parent preset for the Detach row -- a system preset is its own
  /// parent, a user preset uses its inherits() link (empty = "Unique preset").
  Q_INVOKABLE QString savePresetParentName(int category) const;
  Q_INVOKABLE QStringList filamentTemperatureWarnings() const;
  Q_INVOKABLE void suppressFilamentTemperatureWarnings(const QString &name);

  /// cpp:394-424: physical-printer info row + 3-action radio group on the
  /// printer tier. The Qt6 backend has no physical-printer store yet, so the
  /// selection lives on this viewmodel (empty = no selection = the block is
  /// hidden, exactly as upstream with no physical printer selected).
  Q_INVOKABLE bool physicalPrinterHasSelection() const;
  Q_INVOKABLE QString physicalPrinterSelectedName() const;
  Q_INVOKABLE QString physicalPrinterSelectedPresetName() const;
  Q_INVOKABLE void setPhysicalPrinterSelection(const QString &printerName, const QString &presetName);
  /// cpp:472-493 update_physical_printers: apply the chosen action on accept.
  Q_INVOKABLE void applyPhysicalPrinterAction(int action, const QString &presetName);

  Q_INVOKABLE void loadDefault();
  Q_INVOKABLE void setCurrentPreset(const QString &presetName);
  Q_INVOKABLE void setCurrentPrinterPreset(const QString &name);
  Q_INVOKABLE void setCurrentFilamentPreset(const QString &name);
  Q_INVOKABLE void setCurrentPrintPreset(const QString &name);
  Q_INVOKABLE bool requestCurrentPrinterPreset(const QString &name);
  Q_INVOKABLE bool requestCurrentFilamentPreset(const QString &name);
  /// v5.16 (CIRC-04): per-slot filament preset selection (upstream
  /// PresetBundle::filament_presets vector semantics). Slot 0 mirrors the
  /// global current selection; slots 1..N hold their own preset.
  /// F1 (R1C-10): the plater's filament slot count (slot vector + the
  /// global slot 0) — the single source the sidebar rows and the
  /// Change Filament menu model must follow (filaments_count semantics).
  Q_INVOKABLE int filamentSlotCount() const;
  Q_INVOKABLE QString filamentPresetForSlot(int slot) const;
  QStringList filamentSlotPresetNames() const;
  Q_INVOKABLE bool requestFilamentPresetForSlot(int slot, const QString &name);
  struct FilamentSlots {
    QString primaryPreset;
    QStringList additionalPresets;
    QStringList colours;
    // v2.5.3 B4 (混色): project-level mixed-filament metadata riding the
    // same snapshot (upstream PresetBundle::project_config per-slot arrays,
    // kept physical-first with mixed slots at the tail). Serialized engine
    // texts: bools "0"/"1", components "1,3", ratios "0.3333,0.6667",
    // gradient range "0.9,0.1", curve "x0,y0[,...]|x1,y1...".
    QStringList mixedFlags;
    QStringList mixedComponents;
    QStringList mixedSublayerRatios;
    QStringList mixedGradientFlags;
    QStringList mixedGradientRange;
    QStringList mixedGradientCurve;
    QStringList mixedGradientPerPart;
    // Only unsaved primary edits belong to the undo snapshot. Clean slots
    // resolve their preset from the store when they become primary.
    std::optional<QHash<QString, QVariant>> primaryEdits;
    QList<QHash<QString, QVariant>> additionalEdits;
    QVariant flushMatrix, flushVolumes;
    QStringList mixedSources;
    // Engaged only in commands that explicitly switch on sublayers.
    std::optional<QVariant> sublayerOverride;
  };
  FilamentSlots filamentSlots() const;
  QObject *mixedEditor();
  QVariant mixedSublayerOverride() const;
  QString recipeMaterialAt(int slot) const;
  bool insertRecipeRolls(int templateSlot, const QStringList &colors);
  void restoreFilamentSlots(const FilamentSlots &state);
  bool insertPhysicalFilamentSlots(int count);
  Q_INVOKABLE bool removeFilamentSlotAt(int slot);
  /// B4: slots whose filament_is_mixed flag is set (physical filaments are
  /// the complement). Upstream Plater::mixed_filament_config_indices.
  Q_INVOKABLE QList<int> mixedFilamentSlotIndices() const;
  /// Number of non-mixed slots (upstream PresetBundle::num_physical_filaments).
  /// The sidebar rows and the physical +/- buttons follow this, not the
  /// total count: mixed slots render in their own section. Exposed as a
  /// NOTIFY-ful Q_PROPERTY (see below) — a Q_INVOKABLE of the same name
  /// would collide with the property in QML member lookup.
  int physicalFilamentSlotCount() const;
  /// Whether slot `slot` (0-based) is a virtual mixed slot.
  Q_INVOKABLE bool isMixedFilamentSlot(int slot) const;

  // ── v2.5.3 B4: mixed-filament (混色) slot management ────────────────────
  // Upstream Sidebar::update_mixed_filament_list / add_mixed_filament /
  // edit_mixed_filament / delete_mixed_filament_at (Plater.cpp:4335-5400)
  // and the MixedFilamentDialog workflow. All parse/format/color/validation
  // work delegates to MixedFilamentService (the engine's FilamentMixer).
  /// Per-mixed-slot display info (one entry per mixed slot):
  /// {slot, number, components:[1-based], ratiosPercent, gradient,
  ///  gradientDirection, perPart, curveAnchors, color, broken, typeMismatch,
  ///  gradientStops}.
  Q_INVOKABLE QVariantList mixedFilamentSlots() const;
  /// Editor dialog input: physical component pool + the row being edited.
  /// {physicalColors, physicalNames, physicalTypes, physicalCount,
  ///  maxSlots, existing: {...}|null, broken: bool}.
  Q_INVOKABLE QVariantMap mixedFilamentEditorContext(int slot) const;
  /// Validate a dialog draft against the (simulated) slot metadata without
  /// committing: engine validate_mixed_filament_params over the draft shape.
  /// draft: {components:[1-based], ratiosPercent, gradient, gradientDirection,
  /// perPart, curveAnchors}.
  Q_INVOKABLE QVariantMap validateMixedFilamentDraft(const QVariantMap &draft,
                                                     int editSlot) const;
  /// Create (slot == -1, appended after the last slot) or edit (slot >= 0) a
  /// virtual mixed slot. Runs the same validation first and returns
  /// {ok, errors, slot} without touching state on failure.
  Q_INVOKABLE QVariantMap commitMixedFilamentSlot(int slot, const QVariantMap &draft);
  /// Delete/merge guard (upstream Plater.cpp:5897-5930
  /// Sidebar::change_filament + Plater::on_filaments_delete mixed remap):
  /// removal impact of slot `from` when merged into `to` (to < 0 = plain
  /// delete). {fromIsMixed, toIsMixed, mergeTargetUsesSource,
  /// referencingSlots: [{slot, number, components}]}.
  Q_INVOKABLE QVariantMap mixedSlotConflictForRemoval(int from, int to) const;
  /// Mixed-filament creation cap (Plater.cpp:5055).
  Q_INVOKABLE int filamentSlotLimit() const;
  /// Blended colour of slot `slot` (0-based): fixed slots blend via the
  /// engine over the current physical colours, gradient slots take the ramp
  /// midpoint, physical slots return the stored colour ("" when unset).
  Q_INVOKABLE QString mixedFilamentComputedColour(int slot) const;
  /// True when slot `slot` references a deleted/invalid component set
  /// (upstream check_mixed_filament_integrity) or mixes mismatched types
  /// (check_mixed_filament_type_consistency).
  Q_INVOKABLE bool mixedFilamentSlotBroken(int slot) const;
  /// Editor-dialog preview helpers over MixedFilamentService (the engine's
  /// FilamentMixer -- no QML-side color math).
  Q_INVOKABLE QString mixedBlendPreview(const QVariantList &hexColors,
                                        const QVariantList &weightsPercent) const;
  Q_INVOKABLE QVariantList mixedGradientRamp(const QString &firstHex, const QString &secondHex,
                                             const QString &curveText, const QString &rangeText,
                                             int steps) const;
  Q_INVOKABLE QVariantList mixedCurveSamples(const QString &curveText, const QString &rangeText,
                                             int steps) const;
  Q_INVOKABLE QString mixedSerializeGradientCurve(const QVariantList &anchors) const;
  /// C6: the plater colour chip edits the PROJECT's per-slot colour, as
  /// upstream does (PresetComboBoxes.cpp:267-290 writes
  /// project_config.filament_colour[idx]); presets are never touched. The
  /// colour rides the 3MF project config and the slice config.
  Q_INVOKABLE bool setFilamentColourForSlot(int slot, const QString &colour);
  /// Effective colour of a slot: the project colour when set, otherwise the
  /// slot preset's default_filament_colour.
  Q_INVOKABLE QString filamentColourForSlot(int slot) const;
  /// Per-slot vectors for the slice config (upstream full_fff_config):
  /// preset names, resolved preset values and effective colours, slot 0
  /// first, all of length filamentSlotCount().
  QStringList slotFilamentPresetNames() const;
  QList<QHash<QString, QVariant>> slotFilamentPresetValues() const;
  QStringList slotFilamentColours() const;
  /// v2.5.3 B4: the 7 project-level mixed-filament keys for the slice
  /// config (upstream full_fff_config applies project_config; the Qt slice
  /// builder writes them sized to the slot count). Values are QStringList
  /// columns (bools as "0"/"1" engine texts). Also used by project I/O.
  QHash<QString, QVariant> mixedFilamentConfigOverlay() const;
  Q_INVOKABLE bool isFilamentCompatibleForSlot(int slot) const;
  Q_INVOKABLE bool requestCurrentPrintPreset(const QString &name);
  Q_INVOKABLE bool saveCurrentPreset();
  Q_INVOKABLE bool savePresetForTier(const QString &tier);
  Q_INVOKABLE bool requestSavePresetForTier(const QString &tier);
  Q_INVOKABLE bool revertPresetForTier(const QString &tier);
  Q_INVOKABLE bool restoreSystemValuesForTier(const QString &tier);
  Q_INVOKABLE void setPrinterExtruderCount(int count);
  /// Phase 147 (PSET-02): request opening the CreatePresetsDialog. Emits
  /// createPresetRequired which SettingsDialog binds to dialog.open().
  Q_INVOKABLE void requestCreatePreset(const QString &tier = QString())
  { emit createPresetRequired(tier.isEmpty() ? activePresetTier_ : normalizedTier(tier)); }
  Q_INVOKABLE bool exportBundle(const QString &filePath) const;
  Q_INVOKABLE bool exportOrcaBundle(const QString &path, const QStringList &selectedNames);
  Q_INVOKABLE bool importBundle(const QString &filePath);
  /// v5.16 (PSET2-04): per-preset upstream-shape JSON bundle export/import
  /// (directory tree + index.json manifest). Proxies PresetService.
  Q_INVOKABLE int exportBundleIni(const QString &dirPath) const;
  Q_INVOKABLE int exportBundleIni(const QString &dirPath, const QStringList &presetNames) const;
  Q_INVOKABLE int importBundleIni(const QString &dirPath);
  bool isPresetDirty() const;
  Q_INVOKABLE bool isPresetDirtyForTier(const QString &tier) const;
  bool isPrintPresetDirty() const { return isPresetDirtyForTier(QStringLiteral("print")); }
  bool isFilamentPresetDirty() const { return isPresetDirtyForTier(QStringLiteral("filament")); }
  bool isPrinterPresetDirty() const { return isPresetDirtyForTier(QStringLiteral("printer")); }
  QString pendingUnsavedTier() const { return pendingUnsavedTier_; }
  int globalModifiedCount() const;
  Q_INVOKABLE int tierModifiedCount(const QString &tier) const;
  Q_INVOKABLE QStringList tierModifiedKeys(const QString &tier) const;
  enum class NewProjectPresetAction { Keep, Discard, Save };
  bool applyNewProjectPresets(NewProjectPresetAction action, const QVariantMap &keysByTier,
                              const QVariantMap &namesByTier = {}, const QStringList &overwriteTiers = {});
  Q_INVOKABLE QVariantMap editableValuesMapForTier(const QString &tier) const;

  // ── R-P1.J layering governance: wizard / wipe-tower preset proxies ──
  // ConfigWizardDialog / WipeTowerDialog must not touch the service
  // directly (qml-boundaries rule); these thin wrappers keep the QML on
  // the viewmodel layer. Pure pass-throughs to PresetService.
  Q_INVOKABLE QStringList wizardVendors() const;
  Q_INVOKABLE QStringList wizardAvailableVendorNames() const;
  Q_INVOKABLE QString wizardSelectedVendor() const;
  // Browsing may load a vendor into the dialog catalogue. Only Finish
  // publishes its selected system profiles to the active preset store.
  Q_INVOKABLE QVariantMap wizardBeginSelection(const QString &entryTier);
  Q_INVOKABLE bool wizardLoadVendor(const QString &vendor);
  Q_INVOKABLE bool wizardApplySelection(const QString &entryTier, int slot, const QString &vendor,
                                        const QStringList &printers, const QStringList &filaments,
                                        const QVariantMap &customPrinter);
  Q_INVOKABLE void wizardEndSelection();

private:
  QHash<QString, QString> systemFilamentAliases_;
  QSet<QString> systemFilamentIds_;
  bool filamentIndexLoading_ = false;
  PresetService *wizardCatalogue_ = nullptr;
  PresetService *wizardCatalogue() const { return wizardCatalogue_ ? wizardCatalogue_ : presetService_; }
  QStringList visibleWizardPresets(int category, QStringList names) const;

public:
  Q_INVOKABLE QStringList wizardPrinterModelsForVendor(const QString &vendor) const;
  Q_INVOKABLE QStringList wizardMaterialsForVendorAndPrinter(const QString &vendor, const QString &printerModel) const;
  Q_INVOKABLE QStringList wizardDefaultBedTypes() const;
  /// U-WIZ (upstream ConfigWizard PrinterPicker grid): flat printer preset
  /// names of `vendor` grouped into PrinterPicker cells. Each entry is a
  /// QVariantMap {model: QString, variants: QStringList} where `model` is the
  /// display family name and `variants` holds the full preset names of its
  /// nozzle variants (upstream ConfigWizard.cpp:198-373 renders one grid cell
  /// per model with a checkbox per variant; the Qt6 preset store is flat, so
  /// the "<model> <v> nozzle" trailing token is the grouping key and
  /// non-suffixed names become single-variant cells labelled from the
  /// preset's nozzle_diameter, falling back to 0.4).
  Q_INVOKABLE QVariantList wizardPrinterPickerGroups(const QString &vendor) const;
  /// U-WIZ (upstream PageFirmware gcode_flavor picker): enum labels of the
  /// upstream print_config_def "gcode_flavor" option (PrintConfig.cpp:4289,
  /// order marlin/klipper/reprapfirmware/repetier/marlin2; default index 0 =
  /// Marlin(legacy), gcfMarlinLegacy at PrintConfig.cpp:4321).
  Q_INVOKABLE QStringList wizardGcodeFlavorLabels() const;
  /// U-WIZ (upstream PageMaterials Type column): distinct filament type
  /// tokens (PLA/ABS/PETG/...) parsed from the filament preset names of all
  /// loaded vendors. Unknown tokens are skipped.
  Q_INVOKABLE QStringList wizardFilamentTypes() const;
  /// U-WIZ (upstream set_compatible_printers_html_window): printer presets of
  /// `vendor` compatible with the filament preset `filamentName`
  /// (compatible_printers match via isPresetCompatibleWithPrinter).
  Q_INVOKABLE QStringList wizardCompatiblePrinters(const QString &vendor, const QString &filamentName) const;
  /// U-WIZ (upstream apply_custom_config + on_bnt_finish): create a USER
  /// printer preset from the wizard's custom-printer path (gcode_flavor /
  /// printable_area / nozzle_diameter / filament_diameter values) and refresh
  /// the preset lists. Fails when the name is empty or already taken.
  Q_INVOKABLE bool wizardCreateCustomPrinterPreset(const QString &name, const QVariantMap &values,
                                                     const QVariantMap &bed);
  Q_PROPERTY(bool filamentIndexReady READ filamentIndexReady NOTIFY filamentIndexChanged)
  Q_PROPERTY(bool filamentIndexLoading READ filamentIndexLoading NOTIFY filamentIndexChanged)
  bool filamentIndexReady() const { return !systemFilamentIds_.isEmpty(); }
  bool filamentIndexLoading() const { return filamentIndexLoading_; }
  Q_INVOKABLE void prepareFilamentCreation();
  Q_INVOKABLE QStringList filamentCreationTypes() const;
  Q_INVOKABLE QStringList filamentCreationBases(const QString &type) const;
  Q_INVOKABLE QVariantList filamentCreationTemplates(const QString &type, const QString &base) const;
  Q_INVOKABLE QVariantMap createFilamentPresets(const QString &vendor, const QString &type, const QString &serial,
                                              const QString &base, const QVariantList &targets,
                                              bool aliasConfirmed, const QStringList &overwriteNames);
  Q_INVOKABLE bool createPrinterWithTemplates(const QString &name, const QString &base,
                                              const QVariantMap &form, const QStringList &filaments,
                                              const QStringList &processes, bool overwrite);
  Q_INVOKABLE QVariant wizardPresetValue(const QString &presetName, const QString &key) const;
  QStringList printerVariantPresets() const;
  QStringList printerVariantLabels() const;
  QString nozzleTypeLabel() const;
  Q_INVOKABLE QVariantList wizardFlushMatrix() const;
  Q_INVOKABLE bool wizardSaveFlushVolumes(const QVariantList &rows);
  /// U05 (WipeTowerDialog): real filament colours for the flush-matrix
  /// badges (upstream feeds filament_colour into the web table and derives
  /// the matrix from it; WipingDialog.html:532-534 also picks the badge text
  /// colour by luminance). Proxy to PresetService::activeFilamentColours.
  Q_INVOKABLE QStringList wizardFilamentColours() const;
  /// U05 (WipeTowerDialog): flush_multiplier persistence. Upstream writes it
  /// onto the project config next to flush_volumes_matrix
  /// (WipeTowerDialog.cpp:245-246) with the valid range [0, 3]
  /// (g_min/g_max_flush_multiplier, WipeTowerDialog.cpp:199-200). The OWzx
  /// service sink (PresetService::saveFlushVolumes) only accommodates the
  /// matrix, so the multiplier persists beside it in QSettings
  /// ("flush/multiplier") and is read back when the dialog opens.
  Q_INVOKABLE double flushMultiplier() const;
  Q_INVOKABLE void setFlushMultiplier(double multiplier);

  Q_INVOKABLE bool createCustomPreset(int category, const QString &name);
  /// v5.16 (PSET2-02): create a preset inheriting from `inherits` — the new
  /// preset's values start from the parent's resolved chain (CreatePresetsDialog
  /// "inherits from" selection, upstream CreatePresetsDialog.cpp).
  Q_INVOKABLE bool createCustomPreset(int category, const QString &name, const QString &inherits);
  /// 5.2 Print Host batch A (upstream PhysicalPrinterDialog reads/writes the
  /// printer preset config directly): the effective values of the nine
  /// print-host keys on the CURRENT printer preset. host_type normalizes to
  /// the exact engine config string (PrintHostCapabilities), unknown/absent
  /// falls back to the engine default htOctoPrint, printhost_authorization_type
  /// normalizes to the 0=key / 1=user dialog index, the remaining keys stay
  /// plain strings (empty = unset).
  Q_INVOKABLE QVariantMap currentPrinterHostConfig() const;
  /// 5.2 Print Host batch A: persist the nine print-host keys onto the named
  /// user printer preset. An existing USER preset is overwritten in place
  /// (only the nine keys change); a new name derives a user printer preset
  /// from the current edited printer tier values + the keys, then selects
  /// it. Read-only/system targets are refused through lastPresetError so
  /// the dialog's saveError path surfaces the failure.
  Q_INVOKABLE bool savePrinterHostConfig(const QString &presetName, const QVariantMap &hostValues);
  /// True when any stored preset already uses this exact name -- the probe
  /// behind the upstream create-flow duplicate warnings (CreatePresetsDialog
  /// is_alias_exist / find_preset, CreatePresetsDialog.cpp:1132/2778).
  Q_INVOKABLE bool presetExists(const QString &name) const;
  /// Create-flow clone primitive for the redesigned CreatePresetsDialog: the
  /// new preset starts from `baseName`'s resolved chain (recorded as the
  /// inherits parent) with `overrides` overlaid -- upstream
  /// clone_presets_for_filament / clone_presets_for_printer
  /// (CreatePresetsDialog.cpp:1144-1199 and the Page2 create flow). With
  /// `overwrite` an existing USER preset of the same name is replaced
  /// (upstream rewritten=true, CreatePresetsDialog.cpp:2778-2788).
  Q_INVOKABLE bool createPresetFromBase(int category, const QString &name,
                                        const QString &baseName,
                                        const QVariantMap &overrides,
                                        bool overwrite);
  /// Preset lists for an arbitrary base printer (printer-wizard template
  /// panel, upstream update_presets_list filters by the selected printer,
  /// not only the current one). Proxies
  /// PresetService::compatiblePresetNamesForCategory.
  Q_INVOKABLE QStringList compatiblePresetsForPrinter(int category, const QString &printerName) const;
  /// Tab::save_preset commits the edited tier before selecting the new name.
  bool saveEditedPresetAs(int category, const QString &name, bool detach)
  { return saveEditedPresetAs(category, name, detach, saveToProjectSelection()); }
  Q_INVOKABLE bool saveEditedPresetAs(int category, const QString &name, bool detach, bool projectOnly);
  Q_INVOKABLE bool overwriteUserPreset(int category, const QString &name);
  /// G-13: rebuild the preset lists from the service (fired after in-project
  /// embedded presets from a loaded 3MF were adopted).
  Q_INVOKABLE void refreshPresetLists();
  /// G-13: Detach — flatten an inherited USER preset (cut the inherits link,
  /// the resolved values become its own) and persist it. Keeps the current
  /// selection; fails for builtin/read-only targets.
  Q_INVOKABLE bool detachPresetFromParent(int category, const QString &name);
  /// G-13: name of the parent preset `name` inherits from (empty = none).
  Q_INVOKABLE QString presetInheritsParent(const QString &name) const;
  Q_INVOKABLE bool deletePreset(int category, const QString &name);
  Q_INVOKABLE bool renamePreset(int category, const QString &oldName, const QString &newName);
  Q_INVOKABLE bool canDeletePreset(const QString &name) const;
  /// v5.16 (PSET2-07): true when the preset is the current selection of any
  /// tier or per-extruder slot (drives the in-use delete warning).
  Q_INVOKABLE bool isPresetInUse(const QString &name) const;
  // v5.16 (PSET2-05): reverse of the decorated display lists — strips the
  // " (不兼容)" suffix so QML activation handlers can pass plain preset names.
  Q_INVOKABLE QString plainPresetName(const QString &displayName) const;
  Q_INVOKABLE QStringList comparePresets(const QString &presetA, const QString &presetB) const;
  /// Phase 154 (CLOS-01): structured diff variant — proxies to
  /// PresetService::comparePresets(A, B) which returns a QVariantList of
  /// {key, valueA, valueB, status} entries (status ∈ added/removed/changed).
  /// Each row is additionally enriched with the presentation data the
  /// PresetDiffDialog tree groups by (upstream DiffViewCtrl::Append input):
  /// category/group/label searcher-equivalent metadata, 30-char short
  /// valueA/valueB display strings (upstream get_short_string), the
  /// untruncated fullValueA/fullValueB for FullCompareDialog, and isLong.
  /// The legacy QStringList overload above stays for any older callers.
  Q_INVOKABLE QVariantList comparePresetsDetailed(const QString &presetA, const QString &presetB) const;
  /// Tab::transfer_options selects and edits the target. Only an explicit
  /// save can write a profile. One request per tier: {left, right, keys}.
  Q_INVOKABLE QString presetTransferBlocker(const QVariantList &requests) const;
  Q_INVOKABLE bool transferPresetBatch(const QVariantList &requests);

private:
  struct TransferEdit;
  QString planPresetTransfer(const QVariantList &requests, QList<TransferEdit> *edits) const;
  static int extruderCountFromValues(const QHash<QString, QVariant> &values);
  static bool resizePrinterExtruders(QHash<QString, QVariant> &values, int target);
  static bool overlayPrinterOptions(QHash<QString, QVariant> &target, QHash<QString, QVariant> source,
                                    const QStringList &keys);
  static bool transferableOption(int category, const QString &key);

public:
  /// System presets are read-only on disk, but can be edited and saved as a copy.
  Q_INVOKABLE bool presetIsReadOnly(const QString &presetName) const;
  /// Phase 154 (CLOS-01): request opening the PresetDiffDialog. Emits
  /// comparePresetsRequired which SettingsDialog binds to dialog.open().
  Q_INVOKABLE void requestComparePresets(const QString &tier = QString())
  { emit comparePresetsRequired(tier.isEmpty() ? activePresetTier_ : normalizedTier(tier)); }
  Q_INVOKABLE void autoMatchFilament();
  Q_INVOKABLE bool isCurrentFilamentCompatible() const;
  Q_INVOKABLE bool isFilamentCompatible(const QString &filamentName) const;
  Q_INVOKABLE bool canUseCurrentPresetCombination() const;
  Q_INVOKABLE QString presetActionBlocker(int category, const QString &presetName, const QString &action) const;
  Q_INVOKABLE void setLayerHeight(double v);
  Q_INVOKABLE QVariantMap requestLayerHeightEdit(double requestedMm);
  Q_INVOKABLE bool resolveLayerHeightEdit(quint32 token, bool adjust);
  Q_INVOKABLE void setPrintSpeed(int v);
  Q_INVOKABLE void setSupportEnabled(bool v);
  Q_INVOKABLE void setInfillDensity(int v);
  Q_INVOKABLE void setNozzleTemp(int v);
  Q_INVOKABLE void setBedTemp(int v);
  Q_INVOKABLE void setWallCount(int v);
  Q_INVOKABLE void setEnableBrim(bool v);
  Q_INVOKABLE void activateGlobalScope();
  Q_INVOKABLE void activateObjectScope(const QString &targetType, const QString &targetName, int objectIndex = -1, int volumeIndex = -1);
  Q_INVOKABLE void activatePlateScope(int plateIndex);
  Q_INVOKABLE bool requestGlobalScope();
  Q_INVOKABLE bool requestObjectScope(const QString &targetType, const QString &targetName, int objectIndex = -1, int volumeIndex = -1);
  Q_INVOKABLE bool requestPlateScope(int plateIndex);
  // Selection-driven scope state machine (moved out of LeftSidebar.qml into C++).
  void setEditorViewModel(EditorViewModel *editorVm);
  Q_INVOKABLE bool requestObjectsModeScope();
  Q_INVOKABLE bool syncScopeForCurrentSelection(bool force = false);
  Q_INVOKABLE bool activateTreeRowScope(int nodeType, int plateIndex, int sourceObjectIndex);
  Q_INVOKABLE void setActivePresetTier(const QString &tier);

  // Per-group reset (SETTINGS-05: per upstream Tab.cpp reset_group)
  Q_INVOKABLE void resetGroup(const QString &tier, const QString &groupName);
  // Per-option nullable flag proxy (delegates to optionModelForTier)
  Q_INVOKABLE bool optNullable(const QString &tier, int index) const;
  // Per-option isVector flag proxy
  Q_INVOKABLE bool optIsVector(const QString &tier, int index) const;
  // Per-option sidetext proxy
  Q_INVOKABLE QString optSidetext(const QString &tier, int index) const;
  // Group names for a given tier (delegates to optionModel->groupNames())
  Q_INVOKABLE QStringList groupNames(const QString &tier) const;
  // Per-group dirty count
  Q_INVOKABLE int dirtyCountForGroup(const QString &tier, const QString &groupName) const;

  Q_INVOKABLE bool requestSavePendingChanges();
  Q_INVOKABLE bool requestDiscardPendingChanges();
  Q_INVOKABLE bool requestCancelPendingChanges();
  /// v5.16 (PSET2-03): single dirty-guard modal gate. Returns false when a
  /// dialog is already up (the caller must not open a second one). `owner`
  /// records which window won the gate (exposed as the unsavedDialogOwner
  /// property so a refused listener can surface the active dialog).
  Q_INVOKABLE bool beginUnsavedDialog(QObject *owner = nullptr);
  Q_INVOKABLE void endUnsavedDialog();
  /// v5.16 (PSET2-03): Transfer — apply the selected modified keys onto the
  /// pending target preset without saving the source (upstream
  /// UnsavedChangesDialog Action::Transfer, UnsavedChangesDialog.cpp:1087,
  /// 2380). Only valid for preset-switch pending actions. Reverts the
  /// source tier's edits and proceeds with the pending switch.
  Q_INVOKABLE bool transferPendingChanges(const QStringList &keys);
  /// v5.16 (PSET2-06): resize the per-extruder filament preset slot vector
  /// (upstream update_multi_material_filament_presets resizes
  /// filament_presets with the extruder count).
  Q_INVOKABLE void setExtruderCount(int count);
  /// v5.16 (PSET2-06): preset-selection overlay persisted into the saved
  /// project config (printer/filament/print preset ids + the
  /// ";"-separated filament_presets slot vector, slot 0 = global selection).
  QVariantMap projectPresetConfigOverlay() const;
  quint64 projectPresetFingerprint() const;
  QVariantList projectEmbeddedPresets() const;

  Q_INVOKABLE QList<int> filterOptionIndices(const QString &category, const QString &searchText, bool advancedMode = false) const;
  Q_INVOKABLE QList<int> moveListItem(int fromRow, int toRow) const;
  Q_INVOKABLE QList<int> searchOptions(const QString &query) const;
  Q_INVOKABLE QString valueSourceForKey(const QString &key) const;
  Q_INVOKABLE QString valueChainForKey(const QString &key) const;
  /// Phase 236 (DLG-02): write a single option value by key (EditGCodeDialog
  /// save path). Routes through the owning ConfigOptionModel::setValue so the
  /// existing tier-mapping / dirty / scope pipeline applies — identical to an
  /// inline OptionRow edit. Returns false when no option model owns the key.
  Q_INVOKABLE bool setValue(const QString &key, const QVariant &value);
  /// EditGCodeDialog placeholder tree (upstream EditGCodeDialog::init_params_list,
  /// EditGCodeDialog.cpp:153-243): the 9 top-level groups built from the real
  /// ConfigDefs (cgp_* defs, PrintConfig.cpp:12410-12689) plus the
  /// custom-G-code "Specific for <key>" group (custom_gcode_specific_placeholders,
  /// PrintConfig.cpp:12695-12720) and the Presets group fed by
  /// Preset::print/filament/printer_options(). Each group is
  /// {id, params: [{key, kind, typeStr, label, fullLabel, tooltip}],
  ///  subgroups: [{id, params}]}; kind: 0=Scalar, 1=Vector (upstream get_type,
  /// EditGCodeDialog.cpp:148-151 -- FilamentVector is never constructed there).
  Q_INVOKABLE QVariantList editGcodeParamGroups(const QString &customGcodeKey) const;
  Q_INVOKABLE bool resetOptionToLevel(const QString &key, int level);
  Q_INVOKABLE QString searchResultSource(int searchIndex) const;
  Q_INVOKABLE QString searchResultPath(int searchIndex) const;
  Q_INVOKABLE QString searchResultGroup(int searchIndex) const;
  Q_INVOKABLE QString searchResultCategory(int searchIndex) const;
  Q_INVOKABLE QString searchResultPage(int searchIndex) const;
  Q_INVOKABLE QList<int> filterIndicesByCategory(const QList<int> &indices, const QString &category) const;
  Q_INVOKABLE QList<int> filterIndicesByPage(const QList<int> &indices, const QString &page) const;
  Q_INVOKABLE QString scopeDiffSummary(const QString &key) const;

  Q_INVOKABLE int scopeOverrideCount() const;
  Q_INVOKABLE QString scopeOverriddenKey(int index) const;
  Q_INVOKABLE bool resetScopeOverride(const QString &key);
  Q_INVOKABLE void resetAllScopeOverrides();

  Q_INVOKABLE QHash<QString, QVariant> mergedConfigValues() const;
  OWzx::CalibrationMaterial calibrationMaterial(const QString &name) const;
  /// Validate the selected nozzle in storage and all matching project slots
  /// before committing the calibration. Other project edits remain independent.
  bool saveCalibrationFields(const QString &presetName, const QStringList &keys,
                             const std::function<bool(QHash<QString, QVariant> &)> &update);
  Q_INVOKABLE void applyProjectConfig(const QHash<QString, QVariant> &config);

  // -- WP1: upstream Tab::apply_preset_config_values port ------------------
  /// Write a batch of settings into `tier`'s edited (global) preset through
  /// the same path as a hand edit (Tab.hpp:440-461, Tab.cpp:1700-1771). The
  /// whole batch validates first (unknown keys / readonly rows / invalid
  /// values abort before any state changes); a failed or throwing commit
  /// restores the pre-batch snapshot. Nothing is saved to disk -- the tier
  /// only becomes dirty, exactly like a manual edit. Independent of the
  /// current object/plate scope. Recognized tier aliases: printer/machine,
  /// filament, print/process; anything else is rejected instead of falling
  /// back to print. Returns
  /// {ok: bool, error, key, message, writtenKeys, inactiveKeys} with
  /// error in none | no_service | unsupported_tier | unknown_key |
  /// readonly_key | invalid_value | apply_failed. inactiveKeys lists the
  /// written keys the toggle rules disabled or hid after the recompute
  /// (D2: the caller surfaces a hint instead of silently no-op values).
  Q_INVOKABLE QVariantMap applyPresetConfigValues(const QString &tier, const QVariantMap &values);
  /// Effective value of `key` for `tier` (def defaults merged with the
  /// tier's edited mapping) -- the read half of the write-back contract,
  /// e.g. the calibration flow reading gcode_flavor / machine_max_junction_deviation.
  Q_INVOKABLE QVariant effectiveTierValue(const QString &tier, const QString &key) const;

  Q_INVOKABLE QString globalModifiedKey(int index) const;
  Q_INVOKABLE QString globalModifiedCurrentValue(const QString &key) const;
  Q_INVOKABLE QString globalModifiedDefaultValue(const QString &key) const;
  // Upstream UnsavedChangesDialog rows carry the option's category / group /
  // display name (PresetItem, UnsavedChangesDialog.cpp:1396-1448) and group
  // the list as category -> group -> option (update_list, :1329-1460).
  // Resolve those from the active tier's option model; empty when the key
  // has no model entry (globalModifiedLabel falls back to the raw key).
  Q_INVOKABLE QString globalModifiedCategory(const QString &key) const;
  Q_INVOKABLE QString globalModifiedGroup(const QString &key) const;
  Q_INVOKABLE QString globalModifiedLabel(const QString &key) const;
  Q_INVOKABLE bool resetGlobalOption(const QString &key);
  Q_INVOKABLE void resetAllGlobalOptions();
  Q_INVOKABLE QString tierModifiedKey(const QString &tier, int index) const;
  Q_INVOKABLE QString tierModifiedCurrentValue(const QString &tier, const QString &key) const;
  Q_INVOKABLE QString tierModifiedDefaultValue(const QString &tier, const QString &key) const;
  Q_INVOKABLE QString tierModifiedCategory(const QString &tier, const QString &key) const;
  Q_INVOKABLE QString tierModifiedGroup(const QString &tier, const QString &key) const;
  Q_INVOKABLE QString tierModifiedLabel(const QString &tier, const QString &key) const;
  Q_INVOKABLE bool resetOptionForTier(const QString &tier, const QString &key);
  Q_INVOKABLE void resetAllOptionsForTier(const QString &tier);
  /// Restore the active tier to its resolved system/parent values without
  /// writing the selected preset (upstream Tab::on_roll_back_value(true)).
  Q_INVOKABLE bool restoreAllSystemValues();
  /// Tab::on_roll_back_value(false) (the tab bar undo button): drop every
  /// unsaved change of the active tier, back to the saved preset.
  Q_INVOKABLE bool revertToSavedPreset();
  Q_INVOKABLE QString materialPresetName(int localIndex) const;

  Q_INVOKABLE int layerRangeCount() const;
  Q_INVOKABLE double layerRangeMinZ(int rangeIndex) const;
  Q_INVOKABLE double layerRangeMaxZ(int rangeIndex) const;
  Q_INVOKABLE bool addLayerRange(double minZ, double maxZ);
  Q_INVOKABLE bool removeLayerRange(int rangeIndex);
  Q_INVOKABLE bool setLayerRangeValue(int rangeIndex, const QString &key, const QVariant &value);
  Q_INVOKABLE QVariant layerRangeValue(int rangeIndex, const QString &key, const QVariant &fallback = QVariant()) const;

  int userMode() const { return userMode_; }
  void setUserMode(int mode);
  int viewMode() const { return developerMode_ ? 3 : userMode_; }
  bool developerMode() const { return developerMode_; }
  void setDeveloperMode(bool on);
  /// Upstream m_mode_icon: cycle Simple -> Advanced -> Expert (no-op in
  /// developer mode, Tab.cpp:430-437).
  Q_INVOKABLE void cycleUserMode();
  /// Upstream TabPrinter firmware-retraction prompt answer: yes = wipe off
  /// and retract_before_wipe 100%, no = use_firmware_retraction off.
  Q_INVOKABLE void resolveFirmwareRetractionConflict(bool setRetractBeforeWipeTo100);

signals:
  void orcaBundleExported(int count);
  void projectScriptsIgnored();
  void filamentIndexChanged();
  void viewModeChanged();
  /// Raised after a printer edit leaves use_firmware_retraction + wipe +
  /// retract_before_wipe < 100% (Tab.cpp:6200-6222 MessageDialog).
  void firmwareRetractionConflict();
  void stateChanged();
  void presetLabelsChanged();
  void sliceAffectingConfigChanged();
  /// Emitted for plate- or object/volume-scoped edits whose effect is confined
  /// to a single plate so unaffected plates keep their slice/preview results.
  void plateSliceAffectingConfigChanged(int plateIndex);
  void pendingUnsavedChangesRequested();
  void pendingActionApplied(const QString &action, const QString &target);
  void pendingActionCleared();
  void saveAsRequired();
  /// Phase 147 (PSET-02): emitted by requestCreatePreset; SettingsDialog binds
  /// it to open CreatePresetsDialog.
  void createPresetRequired(const QString &tier);
  /// Phase 154 (CLOS-01): emitted by requestComparePresets; SettingsDialog
  /// binds it to open PresetDiffDialog.
  void comparePresetsRequired(const QString &tier);
  /// filamentSlotCompatibility content changed (only when the diff guard sees
  /// a real change).
  void filamentSlotCompatibilityChanged();
  void embeddedPresetsChanged();

private:
  QVariantMap projectPresetMetadata() const;
  QStringList selectedProjectPresetNames() const;
  mutable QStringList fingerprintSelection_;
  mutable quint64 embeddedFingerprint_ = 0;
  int userMode_ = 0;
  bool developerMode_ = false;
  bool orcaExportActive_ = false;
  PresetService *presetService_ = nullptr;
  ProjectService *projectService_ = nullptr;
  QString displayLanguage_ = QStringLiteral("zh_CN");
  QTranslator *optionCatalog_ = nullptr;
  ConfigOptionModel *printOptions_ = nullptr;
  ConfigOptionModel *machineOptions_ = nullptr;
  ConfigOptionModel *filamentOptions_ = nullptr;
  PresetListModel *presetList_ = nullptr;

  void applyScopeValues();
  void handleOptionValueChanged(const QString &key, const QVariant &value);
  /// The global-branch tier-map write of handleOptionValueChanged, shared
  /// with the batch path so both write the mapping identically (upstream
  /// commit_preset_config_value, Tab.cpp:1674-1686).
  void commitTierEdit(const QString &tier, const QString &key, const QVariant &value);
  QVariant scopedValueForKey(const QString &key, const QVariant &fallback) const;
  QHash<QString, QVariant> buildScopeValues() const;
  QSet<QString> readonlyKeysForCurrentScope() const;
  QHash<QString, QVariant> effectivePresetValuesForTier(const QString &tier) const;
  QHash<QString, QVariant> editableValuesForTier(const QString &tier) const;
  QHash<QString, QVariant> referenceValuesForTier(const QString &tier) const;
  QHash<QString, QVariant> selectedPresetValuesForTier(const QString &tier) const;
  QHash<QString, QVariant> persistedEffectiveValuesForTier(const QString &tier) const;
  QHash<QString, QVariant> persistedComparisonValuesForTier(const QString &tier) const;
  void refreshDynamicEnumOptions();
  /// Filament display type of one slot preset via the engine
  /// (DynamicPrintConfig::get_filament_type, Plater.cpp:1392-1396), cached by
  /// preset name so value edits do not rebuild an engine config per edit.
  /// Invalidated by refreshPresetDerivedState on every preset-store change.
  /// Const so the NOTIFY-ful mixed-slot list can read slot types; the cache
  /// is a lazily filled memo (mutable).
  QString filamentTypeForPreset(const QString &presetName) const;
  ConfigOptionModel *optionModelForTier(const QString &tier) const;
  void refreshFilamentEditor();
  /// Runs the upstream toggle_field / toggle_line rules (OptionToggleRules)
  /// over the current values and pushes the result into the three models.
  void applyToggleRules(const QHash<QString, QVariant> &scopeValues, bool applyRepairs = true);
  QString normalizedTier(const QString &tier) const;
  void refreshOptionModelReferences();
  void updateMergedPresetValues();
  /// Push the valueSources_ mirror onto the three option models
  /// (ConfigOptionModel::setValueSources) so delegates can read it as the
  /// valueSource role. Call after every valueSources_ rebuild/patch.
  void pushValueSourcesToModels();
  /// Recompute filamentSlotCompatibility_ (length = 1 + filamentSlotPresets_
  /// size, item i = isFilamentCompatible(filamentPresetForSlot(i))); emits
  /// filamentSlotCompatibilityChanged only on a real diff.
  void refreshFilamentSlotCompatibility();
  /// PresetService::presetsChanged observer: coalesces the notification and
  /// processes it on the next event-loop pass (Qt::QueuedConnection), so a
  /// mutation batch lands as one refresh and the viewmodel's own
  /// bookkeeping (which often runs after the service call) is not read
  /// mid-flight.
  void onPresetsChanged(int category);
  void processPendingPresetChanges();
  /// Single convergence point for preset-store-derived state: the preset
  /// list model, the runtime dropdown candidates and the filament type
  /// cache. Light on purpose -- regular changes must not re-run the heavy
  /// applyScopeValues(); only processPendingPresetChanges's clean-tier
  /// reload does, after an external direct write.
  void refreshPresetDerivedState();
  /// Upstream "edited preset is dirty" flag semantics (Tab::m_presets
  /// is_dirty): tiers whose editable mapping carries unsaved hand edits
  /// (user writes via handleOptionValueChanged, project overlays, extruder
  /// resizes). isPresetDirtyForTier compares values against the service
  /// store, so an external direct write to the selected preset flips it to
  /// dirty even with no user edit -- exactly the ambiguity the preset-change
  /// reload must resolve, and why it gates on this flag instead.
  void markTierHandEdited(const QString &tier);
  void clearTierHandEdited(const QString &tier);
  bool tierHasHandEdits(const QString &tier) const { return handEditedTiers_.contains(normalizedTier(tier)); }
  /// WP9: zero the edited global values of the 9 filament slot keys that
  /// point past `newSlotCount` (upstream reset_invalid_filament made active
  /// for the global tier: the dropdown display and the stored value must
  /// agree once a slot vanishes).
  void repairOutOfRangeFilamentSlotKeys(int newSlotCount);
  // ── v2.5.3 B4 mixed-filament internals (implemented in
  // ConfigMixedFilament.cpp) ────────────────────────────────────────────────
  /// The mixed-slot bit array over all slots for the DynamicEnumCandidates
  /// physical/full split.
  QBitArray mixedSlotsBitArray() const;
  /// Grow/shrink the 7 mixed arrays to `newCount` with upstream defaults
  /// (resize_mixed_filament_metadata: truncate to min(old, size), then
  /// resize, fresh entries empty/false). Physical-first is maintained by the
  /// insert/erase helpers, not by resize alone.
  void resizeMixedMetadata(int newCount);
  /// Erase slot `slot` from the 7 mixed arrays after remapping component
  /// references (upstream PresetBundle::update_num_filaments tail: a
  /// physical delete remaps first, then erases the element everywhere).
  void eraseMixedSlot(int slot);
  /// Insert a fresh (default) metadata column for the appended tail slot.
  void appendMixedSlotMetadata();
  /// Recompute a mixed slot's blended colour into the slot-colour vector
  /// (fixed: blend_color_multi; gradient: ramp midpoint; broken: leave).
  void refreshMixedSlotColour(int slot);
  /// Physical slot indices, colours, preset display types/names for the
  /// editor dialog + guards.
  QStringList physicalSlotColours() const;
  QStringList physicalSlotTypes() const;
  QString nextPrinterSwitchTier(const QString &target, const QString &after) const;
  bool queuePendingAction(const QString &action, const QString &target);
  void clearPendingAction();
  bool applyPendingAction();
  void setCurrentPresetTierValue(const QString &tier, const QString &presetName);
  /// Re-read the tier mapping of the currently selected preset from
  /// PresetService (the "load stored values by name" half of
  /// setCurrentPresetTierValue, without selection changes) -- the external
  /// direct-write reload path.
  void reloadTierValues(const QString &tier);
  void mergePresetHierarchy();
  /// v5.16 (PSET2-05): shared builder for the three decorated* Q_PROPERTYs.
  QStringList decoratedPresetNamesForCategory(int category) const;
  /// v5.16 (PSET2-05): refresh presetList_ from the service including the
  /// per-preset section + compatibility data for the active printer.
public:
  Q_INVOKABLE void refreshPresetListModel();
private:
  /// Current tier selection used by the SavePresetDialog helpers (mirrors
  /// saveCurrentPreset's tier lookup, including the legacy currentPreset_
  /// fallback for the print tier).
  QString currentPresetNameForCategory(int category) const;
  /// Upstream cpp:234-237 alias lookup. The Qt6 preset backend carries no
  /// alias metadata yet, so this always returns empty and the alias-collision
  /// check stays dormant until the backend exposes aliases.
  QString presetAliasFor(const QString &name) const;

  QString currentPreset_;
  struct PendingLayerHeight {
    quint32 token;
    double requested;
    double adjusted;
    bool mandatory;
  };
  std::optional<PendingLayerHeight> pendingLayerHeight_;
  quint32 nextLayerHeightToken_ = 0;
  int printSpeed_ = 300;
  bool supportEnabled_ = false;
  int infillDensity_ = 15;
  int nozzleTemp_ = 220;
  int bedTemp_ = 65;
  int wallCount_ = 3;
  int topLayers_ = 4;
  int bottomLayers_ = 4;
  bool enableBrim_ = false;
  QString activePresetTier_ = QStringLiteral("print");
  QString lastPresetError_;
  QString settingsScope_ = QStringLiteral("global");
  QString settingsTargetType_;
  QString settingsTargetName_;
  int settingsTargetObjectIndex_ = -1;
  int settingsTargetVolumeIndex_ = -1;
  int settingsTargetPlateIndex_ = -1;
  bool applyingScopeValues_ = false;
  bool applyingForcedValues_ = false;
  /// True while applyPresetConfigValues writes its batch: the per-key
  /// value-change signal must not re-route into object/plate overrides nor
  /// re-run the heavy pipeline per key (one convergence pass at the end).
  bool applyingPresetBatch_ = false;
  /// True while programmatic value writes (reset_invalid_filament repairs,
  /// the input_shaping_type dialect reset) propagate through the models, so
  /// handleOptionValueChanged does not record them as hand edits.
  bool applyingDerivedValues_ = false;
  /// One more applyScopeValues pass is owed after the current one (e.g. the
  /// input_shaping_type dialect reset changed a value mid-pass and the
  /// toggle rules must re-run on it).
  bool reapplyAfterScopeValues_ = false;
  bool firmwareRetractionConflict_ = false;
  /// Tiers with unsaved hand edits (see markTierHandEdited).
  QSet<QString> handEditedTiers_;
  QHash<QString, QVariant> globalOptionValues_;
  QSet<QString> scopedWritableKeys_;

  QString currentPrinterPreset_;
  QString currentFilamentPreset_;
  QString currentPrintPreset_;
  /// v5.16 (CIRC-04): slots 1..N; slot 0 is currentFilamentPreset_ itself.
  QStringList filamentSlotPresets_;
  QList<QHash<QString, QVariant>> additionalFilamentEdits_;
  /// C6: project-level per-slot colour overrides (index = slot, slot 0 =
  /// filament 1). Empty entry = use the slot preset's colour.
  QStringList filamentSlotColours_;
  /// v2.5.3 B4 (混色): project-level mixed-filament metadata, one column per
  /// slot, engine-serialized texts (see FilamentSlots above). Kept sized to
  /// filamentSlotCount() with mixed slots at the tail (upstream
  /// PresetBundle::project_config arrays, resize_mixed_filament_metadata
  /// semantics).
  QStringList filamentMixedFlags_;
  QStringList filamentMixedComponents_;
  QStringList filamentMixedSublayerRatios_;
  QStringList filamentMixedGradientFlags_;
  QStringList filamentMixedGradientRange_;
  QStringList filamentMixedGradientCurve_;
  QStringList filamentMixedGradientPerPart_;
  QStringList filamentMixedSources_;
  friend class MixedFilamentEditor;
  MixedFilamentEditor *mixedEditor_ = nullptr;
  void refreshDependentMixes(int physicalSlot);
  void refreshRecipePrediction(int slot, const QList<int> &ids);
  bool refreshPendingMixes();
  /// Compatibility bitmap mirror of filamentSlotPresets_ (+ slot 0), see
  /// refreshFilamentSlotCompatibility().
  QList<int> filamentSlotCompatibility_;
  QStringList filamentSlotCompatibilityMessages_;
  QHash<QString, QVariant> printerPresetValues_;
  QHash<QString, QVariant> filamentPresetValues_;
  QHash<QString, QVariant> printPresetValues_;
  /// Preset name -> filament display type (see filamentTypeForPreset).
  mutable QHash<QString, QString> filamentTypeByPreset_;
  /// PresetService::presetsChanged coalescing state (see onPresetsChanged).
  QSet<int> pendingPresetCategories_;
  bool presetRefreshScheduled_ = false;
  QHash<QString, QString> valueSources_;
  QString pendingUnsavedAction_;
  QString pendingUnsavedTarget_;
  QString pendingUnsavedTier_;
  /// v5.16 (PSET2-03): dirty-guard modal re-entry gate.
  bool m_unsavedDialogActive = false;
  /// Settings-lifecycle fix: window that owns the gate (unsavedDialogOwner).
  QPointer<QObject> m_unsavedDialogOwner;
  mutable QList<int> m_lastSearchResults_;

  /// SavePresetDialog radio state (upstream Item::m_save_to_project,
  /// SavePresetDialog.hpp:75).
  bool m_saveToProject = false;
  QSet<QString> m_suppressedFilamentWarnings;
  /// Physical-printer selection mirror (upstream
  /// PhysicalPrinterCollection::get_selected_*). Empty = no selection.
  QString m_physicalPrinterName;
  QString m_physicalPrinterPresetName;
  QPointer<EditorViewModel> m_editorVm;
  QMetaObject::Connection m_editorSelectionConn;
  QMetaObject::Connection m_editorPlateConn;
};
