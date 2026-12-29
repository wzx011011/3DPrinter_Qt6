#pragma once

#include <QObject>
#include <QStringList>
#include <QHash>
#include <QVariant>
#include <QMap>
#include <QSet>
#include <QUrl>
#include <memory>

namespace OWzx { struct PresetImport; struct OrcaExportPreset; }

class PresetService final : public QObject
{
  Q_OBJECT

signals:
  /// Preset-store change notification (the upstream chain behind
  /// PresetComboBox updates + Tab::on_presets_changed): emitted after every
  /// successful store mutation. `category` is a PresetService::Category;
  /// batch operations (vendor load, bundle import) emit once per affected
  /// category. ConfigViewModel observes this to keep preset-derived state
  /// (list model, runtime dropdown candidates, tier value mirrors) in sync
  /// without every call site remembering to refresh.
  void presetsChanged(int category);

public:
  // Headless slices use the same selection as a clean first launch, without
  // reading a previous session's settings or modifying the user library.
  enum class Startup { RestoreUser, FactoryOnly };
  explicit PresetService(QObject *parent = nullptr, Startup startup = Startup::RestoreUser);

  /// Preset categories (对齐上游 PresetBundle: print/filament/printer)
  enum Category { PrintCat = 0, FilamentCat = 1, PrinterCat = 2 };

  Q_INVOKABLE QStringList presetNames() const; // legacy flat list
  Q_INVOKABLE QString defaultPreset() const;
  Q_INVOKABLE double defaultLayerHeight() const;

  /// Category-aware preset lists
  Q_INVOKABLE QStringList presetNamesForCategory(int category) const;
  /// Editable user presets for export and user-managed selection surfaces.
  Q_INVOKABLE QStringList userPresetNamesForCategory(int category) const;
  Q_INVOKABLE QString defaultPresetForCategory(int category) const;
  Q_INVOKABLE int presetCategory(const QString &presetName) const;
  Q_INVOKABLE bool isReadOnlyPreset(const QString &presetName) const;
  Q_INVOKABLE bool isUserPreset(const QString &presetName) const;
  Q_INVOKABLE int presetValueCount(const QString &presetName) const;
  Q_INVOKABLE QString presetVendor(const QString &presetName) const;
  Q_INVOKABLE QString presetSettingId(const QString &presetName) const;
  Q_INVOKABLE bool setSelectedPresetForCategory(int category, const QString &presetName);
  Q_INVOKABLE QString selectedPresetForCategory(int category) const;

  /// Phase 199 (WIZ-01): vendor/model enumeration for the ConfigWizard.
  /// These reuse the already-parsed m_presetMetadata / m_categoryPresets
  /// (no re-parse of vendor JSON). All enumerations exclude the internal
  /// "__upstream_defaults__" sink (which lives only in m_presetStore, never
  /// in the metadata/category maps, so it is naturally absent here).
  /// Mirrors the upstream ConfigWizard vendor/printer/filament picker model.
  /// Return distinct vendor names across all categories. With only the
  /// built-in bundle this yields "OWzx Builtin"; once vendor JSON (e.g.
  /// Creality) is loaded it yields "Creality".
  Q_INVOKABLE QStringList vendors() const;
  /// Printer (machine) preset names whose vendor matches `vendor`.
  Q_INVOKABLE QStringList printerModelsForVendor(const QString &vendor) const;
  /// Local WebGuide cover for a machine preset, or an empty URL for the placeholder.
  QUrl printerCoverUrlForPreset(const QString &presetName) const;
  /// Filament preset names whose vendor matches `vendor`.
  Q_INVOKABLE QStringList materialsForVendor(const QString &vendor) const;
  /// Supported bed-surface types for a printer model. The upstream bundle
  /// does not yet expose per-model bed-surface metadata in machineEntries,
  /// so this returns a 4-entry default list (mirrors the prior mock). Data
  /// gap documented in PLAN.md. Falls back to the default list when the
  /// model is unknown.
  Q_INVOKABLE QStringList bedTypesForPrinterModel(const QString &model) const;
  /// v5.15 (BEDTEX): absolute path of the printer preset's bed texture image
  /// (.png/.svg from the linked machine_model JSON, resolved against the
  /// vendor profile dir). Empty when the preset has no usable texture.
  /// Mirrors upstream PresetUtils::system_printer_bed_texture.
  Q_INVOKABLE QString bedTextureFileForPreset(const QString &presetName) const;
  /// v5.16 (BEDMODEL): absolute path of the preset's bed_model STL (the 3D
  /// printer frame, upstream Bed3D::render_model). Empty when unavailable.
  Q_INVOKABLE QString bedModelFileForPreset(const QString &presetName) const;
  /// v5.16 (BEDTYPE-TEX): upstream enables the bed-type texture system only
  /// for BBL-vendor printers (Tab.cpp on_presets_changed is_bbl_vendor).
  Q_INVOKABLE bool isBblVendorPreset(const QString &presetName) const;
  /// Upstream DevPrinterConfigUtil::support_wrapping_detection: the BBL
  /// device profile (resources/printers/<model>.json) capability flag,
  /// joined here by display_name == preset printer_model.
  Q_INVOKABLE bool printerSupportsWrappingDetection(const QString &presetName) const;
  /// v5.16 (CALI): upstream render_cali gate — BBL printer model ids
  /// BL-P001/BL-P002/C13 (Preset::has_cali_lines, Preset.cpp:754).
  Q_INVOKABLE bool presetHasCaliLines(const QString &presetName) const;
  /// One parsed key from a preset's stored key/value set (upstream reads the
  /// edited printer preset's DynamicPrintConfig, e.g. the SEMM flag in
  /// Sidebar::should_show_SEMM_buttons, Plater.cpp:6574-6581). Invalid
  /// QVariant when the preset or key is absent.
  QVariant presetConfigValue(const QString &presetName, const QString &key) const;
  /// v5.16: upstream resources/images dir (bed-type/cali SVG assets).
  Q_INVOKABLE QString resourcesImagesDir() const;
  /// Default bed-surface list (4 entries) shared by the wizard when a model
  /// has no per-model override. Exposed for QML/tests.
  Q_INVOKABLE QStringList defaultBedTypes() const;

  /// 获取指定预设的值映射（不存在则返回空）
  /// AU-4: resolve a preset name through renamed_from aliases (exact current
  /// name wins; multi-step chains followed). Unknown names return unchanged.
  Q_INVOKABLE QString resolvePresetName(const QString &presetName) const;
  QHash<QString, QVariant> presetValues(const QString &presetName) const;
  /// 获取指定预设中单个 key 的值（不存在返回无效 QVariant）
  /// Q_INVOKABLE so the ConfigWizard can read per-preset temperatures.
  Q_INVOKABLE QVariant presetValue(const QString &presetName, const QString &key) const;
  /// 保存当前值到指定预设
  bool savePresetValues(const QString &presetName, const QHash<QString, QVariant> &values);
  /// F1 (R1C-10): create a durable user preset from a (possibly read-only)
  /// source preset with the given overrides applied — the "<name> (modified)"
  /// derivation for system presets that savePresetValues must not touch.
  bool deriveUserPresetFrom(const QString &sourceName, const QString &newName,
                            const QHash<QString, QVariant> &overrides);
  /// F1 (R1C-10): one preset's filament swatch colour (the per-preset half
  /// of activeFilamentColours()).
  QString filamentColourForPreset(const QString &presetName) const;
  /// 检查指定预设是否存在
  bool hasPreset(const QString &presetName) const;
  // v2.4 IO-04/05: 预设包导入导出（JSON 格式，简化版）
  Q_INVOKABLE bool exportBundle(const QString &filePath) const;
  QList<OWzx::OrcaExportPreset> orcaExportSnapshot(const QStringList &selectedNames) const;
  Q_INVOKABLE bool importBundle(const QString &filePath);
  // Single JSON bundle or a directory manifest. Negative on failure.
  int importBundleFile(const QString &filePath);
  static std::shared_ptr<OWzx::PresetImport> readPresetImport(const QStringList &paths, const QString &library);
  bool checkPresetImport(OWzx::PresetImport &batch) const;
  int applyPresetImport(OWzx::PresetImport &batch, const QSet<QString> &replace);
  /// Phase 147 (PSET-01) / v5.16 (PSET2-04): upstream-compatible bundle
  /// export. Writes one JSON file per user preset under
  /// `<dirPath>/{printer,filament,process}/` in the upstream user-preset
  /// shape (Config.cpp:1390-1433 save_to_json + Preset::save
  /// type/inherits, Preset.cpp:498-536), plus an `index.json` manifest.
  /// OWzx directory backup, separate from .orca_bundle. Returns the count of exported
  /// presets (-1 = invalid selection, conflict or write failure).
  Q_INVOKABLE int exportBundleIni(const QString &dirPath) const;
  /// Export only the named user presets into the supported directory JSON
  /// bundle. An empty selection is rejected so the UI cannot claim to export
  /// content that was not selected.
  Q_INVOKABLE int exportBundleIni(const QString &dirPath, const QStringList &presetNames) const;
  /// Phase 147 (PSET-01) / v5.16 (PSET2-04): upstream-compatible bundle
  /// import. Reads the export tree (index.json or per-category subdirs of
  /// upstream-shaped JSON) plus legacy flat `.ini` files. Returns the count
  /// of imported presets (-1 = invalid directory or manifest).
  Q_INVOKABLE int importBundleIni(const QString &dirPath);
  /// Phase 149 (PSET-05): compare two presets key-by-key. Returns a QVariantList
  /// of {key, valueA, valueB} maps for every key where the two presets differ
  /// (added/removed/changed). Keys present in only one preset get a missing
  /// marker ("<missing>") on the other side. Mirrors the upstream
  /// UnsavedChangesDialog diff-view mode (single-direction diff A vs B; the
  /// 3-way variant is a UI-layer concern on top of this primitive).
  Q_INVOKABLE QVariantList comparePresets(const QString &presetA, const QString &presetB) const;

  struct PresetSaveRequest {
    int category;
    QString name;
    QHash<QString, QVariant> values;
    QString parentName;
    bool replaceExisting = false;
    // A detached copy still has a source, even when it has no parent.
    QString sourceName = {};
  };
  /// Publish all files before changing the library. The caller owns selection.
  bool savePresetBatch(const QList<PresetSaveRequest> &requests, bool projectOnly = false);

  /// 创建自定义预设（对齐上游 PresetBundle::save_current_preset）
  bool createCustomPreset(int category, const QString &name, const QHash<QString, QVariant> &values);
  /// v5.16 (PSET2-02): create with an explicit parent preset. The stored
  /// values start from the parent's resolved chain (resolveInheritance output
  /// captured at vendor-load time) overlaid with `values`, and the preset
  /// records `inherits` (upstream Preset::inherits). Fails when the parent
  /// does not exist.
  bool createCustomPreset(int category, const QString &name, const QHash<QString, QVariant> &values,
                          const QString &inherits);
  /// G-01: replace an existing USER-created preset in place with `values`
  /// (upstream SavePresetDialog replace path, SavePresetDialog.cpp:216-222:
  /// user presets are replaceable with a warning while bundled/vendor presets
  /// are not). Refuses when the name is unknown, builtin, or read-only.
  bool overwriteUserPreset(int category, const QString &name,
                           const QHash<QString, QVariant> &values);
  /// Create-flow clone primitive behind the redesigned CreatePresetsDialog
  /// (upstream clone_presets_for_filament / clone_presets_for_printer,
  /// CreatePresetsDialog.cpp:1144-1199 + the Page2 create flow). The new
  /// preset starts from `baseName`'s resolved chain -- recorded as its
  /// inherits parent -- with `overrides` overlaid on top. With `overwrite`
  /// an existing USER preset of the same name is replaced atomically
  /// (upstream rewritten=true path, CreatePresetsDialog.cpp:2778-2788).
  /// builtin/read-only targets always refuse, and a preset that still has
  /// local children keeps them ("...presets without the same preset name
  /// will be reserved").
  Q_INVOKABLE bool createPresetFromBase(int category, const QString &name,
                                        const QString &baseName,
                                        const QVariantMap &overrides,
                                        bool overwrite);
  bool isProjectPreset(const QString &name) const;
  QStringList projectPresetNames() const;
  /// A captured embedded preset name is valid only within this generation.
  /// Editing its values in place preserves identity.
  quint64 projectPresetGeneration() const { return m_projectPresetGeneration; }
  void clearProjectPresets();
  /// G-13: register an in-project embedded preset loaded from a saved 3MF
  /// (Metadata/*_settings_1.config). Memory-only: never written to the user
  /// library; skipped when a stored preset with the same name already exists
  /// (the user library takes precedence).
  bool adoptProjectEmbeddedPreset(int category, const QString &name,
                                  const QHash<QString, QVariant> &values,
                                  const QString &inherits);
  /// OWzx stores an escaped string alongside the native filament_settings_id array.
  static QString encodeFilamentSlots(const QStringList &names);
  static QStringList decodeFilamentSlots(const QVariant &value);
  struct ProjectFilamentSelection {
    QStringList names;
    QString selected;
  };
  ProjectFilamentSelection resolveProjectFilaments(const QVariant &local,
                                                   const QStringList &upstream,
                                                   const QVariant &primary) const;
  /// Adopt in-project embedded presets and apply a project's preset selection
  /// in memory without reading or writing QSettings or the user library.
  /// Changing the printer recomputes dependent defaults using first-run
  /// compatibility rules before applying any explicit valid project choices.
  /// Returns a lightweight map containing only the canonical *_settings_id
  /// keys that resolved from the project (leaving unresolved self-contained
  /// project IDs untouched).
  QVariantMap applyProjectPresetSelection(const QVariantMap &project, const QVariantList &embedded);
  /// G-13: Detach — cut a USER preset's inheritance link, flattening the
  /// parent-resolved chain overlaid with `values` into a standalone preset
  /// (upstream "detach from system preset" flow). The name and selection are
  /// unchanged; builtin/read-only presets are refused.
  bool detachPresetFromParent(int category, const QString &name,
                              const QHash<QString, QVariant> &values);
  /// v5.16 (PSET2-03): merge `values` into an existing user preset without
  /// replacing its other keys and persist to disk. This is the Transfer
  /// primitive (upstream UnsavedChangesDialog Action::Transfer,
  /// UnsavedChangesDialog.cpp:1087/2380): selected keys move onto the target
  /// preset; the source preset is never saved. Read-only targets reject.
  bool mergePresetValues(const QString &presetName, const QHash<QString, QVariant> &values);
  /// 删除自定义预设（内置预设不可删除）
  bool deletePreset(const QString &presetName);
  /// 重命名自定义预设（对齐上游 PresetBundle 重命名，内置预设不可重命名）
  bool renamePreset(const QString &oldName, const QString &newName);
  /// 检查指定预设是否为内置预设（内置不可删除）
  bool isBuiltinPreset(const QString &presetName) const;
  /// 检查耗材预设是否与打印机预设兼容（对齐上游 PresetBundle::update_compatible）
  bool isFilamentCompatibleWithPrinter(const QString &filamentName, const QString &printerName) const;
  /// Phase 222 (FIL-COLOUR): the colour hex strings of all loaded filament
  /// presets (default_filament_colour), in enumeration order. Drives the MMU
  /// gizmo's extruder colour source so the swatches and painted faces match
  /// the configured filament colours. Falls back to the PrintConfig default
  /// (#F2754E) for presets without an explicit colour.
  Q_INVOKABLE QStringList activeFilamentColours() const;
  /// Phase 224 (WIZ-04): filament presets of the given vendor that are
  /// compatible with the given printer model (对齐上游 PageMaterials 3-way
  /// filter's printer dimension). Reuses the parsed compatible_printers field.
  Q_INVOKABLE QStringList materialsForVendorAndPrinter(const QString &vendor, const QString &printerModel) const;
  Q_INVOKABLE QStringList compatiblePresetNamesForCategory(int category, const QString &printerName) const;
  /// v5.12 gap-closure: compute the N×N flush matrix from filament colours
  /// (对齐上游 WipeTowerDialog calc_flushing_volumes → FlushVolCalculator).
  /// Returns a flat QVariantList of N*N ints (row-major); flush[i*N+j] = flush
  /// volume from extruder i to extruder j. Uses the loaded filament colours.
  /// Phase 236 (DLG-02): a previously saved flush_volumes_matrix (see
  /// saveFlushVolumes) takes precedence over the colour-derived calculation,
  /// making the WipeTowerDialog OK button a real round trip.
  Q_INVOKABLE QVariantList calculateFlushMatrix() const;
  /// Phase 236 (DLG-02): persist the WipeTowerDialog flush matrix under the
  /// upstream key "flush_volumes_matrix" (PrintConfig.cpp:5049, coFloats,
  /// row-major flat N*N). Upstream stores it on the project config after the
  /// dialog closes (Plater.cpp:2125); the preset store's filament presets are
  /// the OWzx equivalent sink, so every filament preset receives the same
  /// matrix (the matrix is global to the multi-material setup, not per
  /// filament). User presets are re-persisted to the user tree.
  Q_INVOKABLE bool saveFlushVolumes(const QVariantList &rows);
  /// C++ overload (tests / non-QML callers): rows[i][j] = flush volume from
  /// extruder i to extruder j. Non-square input is rejected.
  bool saveFlushVolumes(const QList<QList<double>> &rows);
  Q_INVOKABLE bool isPresetCompatibleWithPrinter(int category, const QString &presetName, const QString &printerName) const;
  Q_INVOKABLE QString presetCompatibilityMessage(int category, const QString &presetName, const QString &printerName) const;
  Q_INVOKABLE bool isCurrentSelectionCompatible(const QString &printerName, const QString &filamentName, const QString &printName) const;
  Q_INVOKABLE QString currentSelectionCompatibilityMessage(const QString &printerName, const QString &filamentName, const QString &printName) const;
  Q_INVOKABLE QString presetActionBlocker(int category, const QString &presetName, const QString &action) const;
  QString findCompatiblePresetForCategory(int category, const QString &printerName) const;
  /// Replacement for an incompatible slot, using its own previous material
  /// and the printer's zero-based default_filament_profile column.
  QString compatibleFilamentForSlot(const QString &printerName, const QString &previous, int slot) const;
  /// 查找第一个兼容的耗材预设（对齐上游 PresetBundle::update_compatible 自动匹配）
  QString findCompatibleFilament(const QString &printerName) const;

  /// 获取预设继承的父预设名（对齐上游 Preset::inherits）
  QString presetInherits(const QString &presetName) const;
  /// Return the values supplied by the preset's parent, or its category default.
  QHash<QString, QVariant> presetSystemValues(const QString &presetName) const;
  /// True when another local preset inherits from this preset.
  bool hasPresetChildren(const QString &presetName) const;

  /// v5.16 (PSET2-01): user preset persistence root. Defaults to
  /// QStandardPaths AppDataLocation + "/user/presets" (mirrors upstream
  /// data_dir/user/<category>, PresetBundle.cpp:565-602). create/rename/
  /// delete/save all touch this tree and the constructor loads it. Tests
  /// redirect to a throwaway directory via setUserPresetDir (changing it
  /// re-scans the new location; names already loaded are kept).
  Q_INVOKABLE QString userPresetDir() const;
  Q_INVOKABLE void setUserPresetDir(const QString &dir);

private:
  struct PresetMetadata
  {
    int category = -1;
    bool builtin = false;
    bool readOnly = false;
    bool projectEmbedded = false;
    QString vendor;
    QString settingId;
    QString version;
  };
  bool savePresetBatchImpl(const QList<PresetSaveRequest> &requests, bool projectOnly,
                           const PresetMetadata *legacyImport);

  /// 预设值存储（预设名 → key-value 映射）
  QMap<QString, QHash<QString, QVariant>> m_presetStore;
  /// 内置预设名集合（不可删除）
  QSet<QString> m_builtinPresetNames;
  /// 按类别存储的预设名列表（category → names）
  QMap<int, QStringList> m_categoryPresets;
  /// 预设继承关系（预设名 → 父预设名）
  QMap<QString, QString> m_presetInherits;
  /// AU-4: renamed_from alias map (old name -> current preset name), built
  /// first-wins at load like upstream update_map_system_profile_renamed.
  QMap<QString, QString> m_presetRenamedFrom;
  QMap<QString, PresetMetadata> m_presetMetadata;
  quint64 m_projectPresetGeneration = 0;
  QMap<int, QString> m_selectedPresets;
  /// 已加载的厂商文件名集合（loadSingleVendor 去重，避免重复解析）
  QStringList m_loadedVendors;
  QHash<QString, QString> m_vendorDisplayNames;
  QHash<int, QSet<QString>> m_visibleSystemPresets;
  PresetService(const PresetService &source, QObject *parent);
  /// v5.15 (BEDTEX): printer preset name -> vendor profile dir (absolute),
  /// recorded by loadSingleVendor for bed-texture asset resolution.
  QMap<QString, QString> m_presetVendorDir;
  /// printer_model -> support_wrapping_detection from the BBL device
  /// profiles (resources/printers/*.json); empty value means "no match".
  mutable QMap<QString, bool> m_wrappingDetectionByModel;
  QString validatedTexturePath(const QString &vendorDir, const QString &bedTexture) const;

  /// 初始化内置默认预设值（对齐上游 PresetBundle 默认值）
  void initBuiltinDefaults();
  static bool isValidCategory(int category);
  static bool appendPresetFile(OWzx::PresetImport &batch, const QString &filePath);
  bool resolveImportedValues(OWzx::PresetImport &batch) const;
  void registerPresetMetadata(const QString &name, int category, bool builtin, bool readOnly,
                              const QString &vendor = QString(), const QString &settingId = QString(),
                              const QString &version = QString());
  void registerRenamedFrom(const QString &presetName, const QStringList &aliases);
  void loadSelectedPresets(Startup startup);
  void updateSelectedPresetFallback(int category);
  QString compatibleMachineDefault(int category, const QString &printer) const;
  QString resolveProjectPresetName(int category, const QString &raw) const;
  QString rankCompatiblePreset(int category, const QString &printerName,
                               const QString &previous, int filamentSlot) const;
  static QString selectionSettingsKey(int category);
  static QString bundleCategoryName(int category);

  // ── v5.16 (PSET2-01): user preset disk persistence ───────────────────
  /// Effective user preset root (injection dir when set, AppData default).
  QString userPresetDirResolved() const;
  /// Directory name per category under the user preset root
  /// ("printer"/"filament"/"process").
  static QString userPresetCategoryDir(int category);
  /// Filesystem-safe preset file name (upstream replaces path-hostile chars).
  static QString safePresetFileName(const QString &name);
  /// <baseDir>/<category>/<name>.json
  static QString presetJsonFilePath(const QString &baseDir, int category, const QString &name);
  // A user preset owns only the file and revision actually read or committed.
  struct UserPresetFile {
    QString path;
    QString digest;
  };
  QHash<QString, UserPresetFile> m_userPresetFiles;
  struct PresetFileChange;
  bool readUserPresetFile(int category, const QString &name, QByteArray &bytes) const;
  bool hasLoadedPresetChildren(const QString &name) const;
  enum class PresetDiskCheck { Clear, Conflict, Unavailable };
  PresetDiskCheck checkPresetDirectory(const QString &root, const QHash<QString, QString> &additions,
                                      const QSet<QString> &retired) const;
  bool validatePresetChanges(const QString &root, const QList<PresetFileChange> &files) const;
  bool writeUserPresetFiles(QList<PresetFileChange> files);
  bool commitPresetFiles(const QString &root, QList<PresetFileChange> files);
  bool recoverPresetBatch(const QString &root, qsizetype published = -1);
  PresetFileChange presetUpdate(const QString &name, const QHash<QString, QVariant> &values,
                                const QString &inherits) const;
  /// Scan <userDir>/{printer,filament,process}/*.json and register each as a
  /// user preset ahead of the system presets (upstream load_user_presets).
  void loadUserPresets();
  /// Parse one upstream-shaped user preset JSON file. Returns false when the
  /// file is not valid JSON or carries no usable name.
  bool loadUserPresetJson(const QString &filePath, int category);
  QString m_userPresetDir;
  /// Resolve the vendor profiles directory (source tree or installed).
  /// Returns empty when not found. Shared by loadVendorPresets /
  /// loadSingleVendor / availableVendorNames.
  static QString resolveProfilesDir();

  /// 从上游 vendor JSON 预设文件加载真实预设（对齐上游 PresetBundle::load_vendor_configs_from_json）
  bool loadVendorPresets();
  void loadEnabledVendors();
  /// 加载单个厂商的全部预设（machine/filament/process）。厂商无关：读
  /// `<profilesDir>/<vendorFileName>.json` + 解析 `<profilesDir>/<vendorName>/`
  /// 子目录。对齐上游 ConfigWizard BundleMap::load 的单厂商路径。返回加载的
  /// 预设数（0 表示失败或空）。已加载的厂商会被跳过（m_loadedVendors 去重）。
  int loadSingleVendor(const QString &profilesDir, const QString &vendorFileName);
public:
  /// 列出 profiles 目录下所有可用厂商 JSON 文件名（不含路径和 .json 后缀）。
  /// 不加载任何预设，只扫描文件名供 ConfigWizard 厂商选择器使用。
  Q_INVOKABLE QStringList availableVendorNames() const;
  /// 按需加载一个厂商的预设（对齐上游 ConfigWizard 选厂商时加载该厂商
  /// bundle）。幂等：已加载的厂商返回 true 不重复加载。返回 false 表示
  /// profiles 目录未找到或解析失败。
  Q_INVOKABLE bool loadVendor(const QString &vendorName);
  static QHash<QString, QString> loadFilamentIdentities();
  QStringList loadedVendorKeys() const { return m_loadedVendors; }
  PresetService *createWizardCatalogue(QObject *parent) const;
  void publishWizardSelection(const PresetService &catalogue, const QHash<int, QSet<QString>> &selected);
  bool systemPresetVisible(int category, const QString &name) const;
  bool hasWizardSelection(int category) const { return m_visibleSystemPresets.contains(category); }
  /// AppConfig-lite: 用户在 ConfigWizard 选的厂商（QSettings wizard/selectedVendor）
  Q_INVOKABLE QString selectedVendor() const;
  Q_INVOKABLE void setSelectedVendor(const QString &vendor);
  /// AppConfig-lite: 用户在 ConfigWizard 选的打印机型号（QSettings wizard/selectedPrinterModel）
  Q_INVOKABLE QString selectedPrinterModel() const;
  Q_INVOKABLE void setSelectedPrinterModel(const QString &model);
private:
  /// 从上游 print_config_def schema 提取所有默认值到 __upstream_defaults__
  void loadUpstreamSchemaDefaults();
  /// 加载单个预设 JSON 文件并解析继承链
  QHash<QString, QVariant> loadPresetJson(const QString &filePath, int category);
  /// 递归解析继承链，返回合并后的完整配置
  static QHash<QString, QVariant> resolveInheritance(const QString &presetName, const QString &filePath,
                                               QMap<QString, QHash<QString, QVariant>> &resolvedConfigs,
                                               QMap<QString, QString> &inheritMap,
                                               QSet<QString> *visiting = nullptr,
                                               int depth = 0);
};
