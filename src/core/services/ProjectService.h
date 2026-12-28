#pragma once

#include <QObject>
#include <array>
#include <QVariant>
#include <QStringList>
#include <QList>
#include <QByteArray>
#include <QMatrix4x4>
#include <QVector3D>
#include <atomic>
#include <functional>
#include <optional>
#include <vector>
#include <memory>
#include <map>

namespace Slic3r { class AABBMesh; } // has_valid_groove raycast cache (shared_ptr member)

#include "core/model/PartPlateList.h"
#include "core/services/project/ArrangeJob.h"
#include "core/services/project/AssemblyTransform.h"
#include "core/services/project/ObjectPlacement.h"
#include "core/services/UndoCommands.h"
#include "core/services/MultiNozzleService.h"  // FilamentRequirement (multi-nozzle batch A)
#include "core/rendering/MeshBufferPool.h"

class MultipartPrompt;
class StepMeshPrompt;
namespace OWzx
{
namespace ObjColor { struct Import; }
struct CadColorPart;
struct CadColorEditPart;
class SliceOutput;
class VolumeRemoval;
struct SceneSnapshot;
struct ArrangeJob;
struct ArrangeOutcome;
struct ArrangeApplyResult;
// Slot positions are zero-based. Model, tool-change and print-order IDs
// are one-based, with 0 reserved for inherited/default assignments.
struct FilamentSlotEdit
{
  enum Kind { Insert, Remove, Update };
  Kind kind;
  int slot;
  int mergeTarget = -1;
  int defaultVolume = 0;
  int previousCount = -1;
  int insertCount = 1;
  int replacement() const
  {
    return mergeTarget + 1 - (mergeTarget > slot ? 1 : 0);
  }
  int remapId(int id, int removedValue = 0) const
  {
    if (kind == Insert)
      return id + (id > slot ? insertCount : 0);
    if (kind == Remove)
      return id == slot + 1 ? removedValue : id - (id > slot + 1 ? 1 : 0);
    return id;
  }
};
class MeshRepairTransaction;
class CutContourSelection; // 5.2 B6: contour part selection (full type in project/CutContourSelection.h)
// 5.2 batch B4: partial connector update (upstream apply_selected_connectors
// writes only the field the user touched, GLGizmoCut.cpp:2413-2501). A nullopt
// field stays untouched on every targeted pin.
struct CutConnectorPatch
{
  std::optional<int> type;      // CutConnectorType as int (0=Plug 1=Dowel 2=Snap)
  std::optional<int> style;     // CutConnectorStyle as int (0=Prism 1=Frustum)
  std::optional<int> shape;     // CutConnectorShape as int (0=Tri 1=Square 2=Hex 3=Circle)
  std::optional<float> radius;  // mm
  std::optional<float> height;  // mm
  std::optional<float> zAngle;  // degrees (connector rotation about its axis)
};
}  // namespace OWzx
namespace OWzx::ProjectInternal
{
struct ProjectSavePayload;
}  // namespace OWzx::ProjectInternal

// Batch 4A (slice_info): the .gcode.3mf export signatures pass the per-plate
// slice capture by value in a QMap — Q_INVOKABLE metatype registration needs
// the complete type, so the extractor header comes in (no include cycle: it
// pulls SliceService.h, which only forward-declares ProjectService).
#include "core/services/SliceArtifactExtractor.h"

// Phase 112 (MEASURE-01): indexed_triangle_set lives at GLOBAL scope in
// libslic3r (forward-declared before `namespace Slic3r` at Measure.hpp:9 and
// used as a public value member of TriangleMesh at TriangleMesh.hpp:158). It
// is forward-declared here (not fully included) so the header stays free of
// the TriangleMesh.hpp / Point.hpp / admesh pollution; the complete type is
// only required in the .cpp where the accessor is implemented.
struct indexed_triangle_set;
namespace Slic3r
{
  class Model;
  class ModelVolume;
  class TriangleMesh;
  class TriangleSelector;
}

/// Volume type enum aligned with upstream Slic3r::ModelVolumeType plus
/// TextEmboss/SvgEmboss tags derived from ModelVolume::is_text()/is_svg().
/// v2.5.3 precise seam: the six PRECISE_SEAM_* engine values ride their RAW
/// enum ints (5..10, Model.hpp:362-375) so every `int(vol->type())` producer
/// (mesh batch tables, fingerprints) needs no remapping; the emboss identity
/// tags are UI-only and therefore parked at >=100 where no engine value can
/// ever collide (the old 5/6 tag space became engine values in v2.5.3).
enum class ProjectVolumeType {
  ModelPart = 0,
  NegativeVolume = 1,
  ParameterModifier = 2,
  SupportBlocker = 3,
  SupportEnforcer = 4,
  PreciseSeamCenter = 5,
  PreciseSeamLeft = 6,
  PreciseSeamRight = 7,
  PreciseSeamEnforced = 8,
  PreciseSeamBlocked = 9,
  PreciseSeamNeutral = 10,
  TextEmboss = 100,
  SvgEmboss = 101
};

/// Paint kind for the TriangleSelector -> FacetsAnnotation bridge.
// Batch 4B: FuzzySkin joins the painters (upstream GLGizmoFuzzySkin paints
// into ModelVolume::fuzzy_skin_facets like the other painter gizmos paint
// into their FacetsAnnotation). Kind order matches the enum's serialization
// int everywhere a PaintKind crosses a stream.
// B5-A: TextureDisplacement (4) joins the painters. Unlike the four kinds
// above it does not map to ONE annotation: the paint target is
// ModelVolume::texture_displacement_facet(slot) -- one independent mask per
// texture layer slot, 0..TEXTURE_DISPLACEMENT_MAX_LAYERS-1 (upstream
// Model.hpp:928-949). Every paint API below therefore carries a slot argument
// that only TextureDisplacement consumes (ignored by the other kinds).
enum class PaintKind { Support, Seam, Mmu, FuzzySkin, TextureDisplacement };

/// B5-A: the texture layer slot count. Mirrors the upstream
/// Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS (TextureDisplacement.hpp:44);
/// equality with the engine constant is static_asserted in the .cpp files
/// (this header stays free of libslic3r includes).
inline constexpr int kTextureDisplacementMaxLayers = 8;

/// B5-A: clamp helper for the texture layer slot (0..7). Everything that
/// routes PaintKind::TextureDisplacement funnels the QML-supplied slot
/// through this so no call site can index past the 8 FacetsAnnotation fields.
inline int clampedTextureSlot(int slot)
{
  return slot < 0 ? 0
       : (slot >= kTextureDisplacementMaxLayers ? kTextureDisplacementMaxLayers - 1
                                                : slot);
}

/// Layer range entry aligned with upstream t_layer_height_range -> ModelConfig.
struct ObjectLayerRange {
  double minZ = 0.0;
  double maxZ = 0.0;
  QHash<QString, QVariant> overrides;
};

class ProjectService final : public QObject
{
  Q_OBJECT
  Q_PROPERTY(QString projectName READ projectName NOTIFY projectChanged)
  Q_PROPERTY(int modelCount READ modelCount NOTIFY projectChanged)
  Q_PROPERTY(int plateCount READ plateCount NOTIFY plateDataLoaded)
  Q_PROPERTY(int currentPlateIndex READ currentPlateIndex NOTIFY plateSelectionChanged)
  // v3.2 Phase 29 D-29-15: read-only plate-grid geometry for debug/QML.
  // cols/stride derive from plateCount, so NOTIFY reuses plateDataLoaded.
  Q_PROPERTY(int plateCols READ plateCols NOTIFY plateDataLoaded)
  Q_PROPERTY(double plateStrideX READ plateStrideX NOTIFY plateDataLoaded)
  Q_PROPERTY(double plateStrideY READ plateStrideY NOTIFY plateDataLoaded)
  Q_PROPERTY(QString lastError READ lastError NOTIFY projectChanged)
  Q_PROPERTY(int loadProgress READ loadProgress NOTIFY loadProgressChanged)
  Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
  // Phase 236 (DLG-03): slicer/generator version string read from a loaded
  // 3MF's Metadata (upstream Application tag, e.g. "OrcaSlicer-2.2.0").
  // Empty when the project carries no version metadata. Aligned with the
  // upstream Newer3mfVersion/MsgDataIncompatible warning family — OWzx
  // surfaces it as a notification instead of a modal (no update server).
  Q_PROPERTY(QString projectVersionInfo READ projectVersionInfo NOTIFY projectVersionInfoChanged)

public:
  explicit ProjectService(QObject *parent = nullptr);
  ~ProjectService();

  /// STEP import mesh-parameter prompt (upstream StepMeshDialog).
  StepMeshPrompt *stepMeshPrompt() const { return stepMeshPrompt_.get(); }
  MultipartPrompt *multipartPrompt() const { return multipartPrompt_.get(); }

  QString projectName() const;
  int modelCount() const;
  int plateCount() const;
  // FB-R7-01: true when the most recent loadFile merged the imported model
  // into an existing document (instead of replacing it). Callers that
  // need "the objects that belong to the file just loaded" start at the
  // pre-load model count in that case.
  bool lastImportMergedIntoScene() const { return m_lastImportMergedIntoScene; }
  int currentPlateIndex() const;
  // v3.2 Phase 29 D-29-15: plate-grid geometry (read-only, derived from
  // PartPlateList). Null-guarded for safety before m_plateList is constructed.
  int plateCols() const { return m_plateList ? m_plateList->plateCols() : 0; }
  double plateStrideX() const { return m_plateList ? m_plateList->plateStrideX() : 0.0; }
  double plateStrideY() const { return m_plateList ? m_plateList->plateStrideY() : 0.0; }

  // v3.2 Phase 30: read-only access to the plate list (for tests / inspection).
  const OWzx::PartPlateList *plateListConst() const { return m_plateList.get(); }
  // v3.2 Phase 30: mutable access for tests (cache manipulation). Production
  // code should go through the Q_INVOKABLE API; this is a test seam.
  OWzx::PartPlateList *plateListMut() { return m_plateList.get(); }

  // ── Plate print-volume geometry (PLATE-PRINT-LIFECYCLE batch 1) ──────────
  // Upstream PartPlateList::find_instance / contains / intersects
  // (PartPlate.cpp:3948-3964, 4110-4167) resolve instance geometry from
  // m_model. Qt6 injects the bounds source into PartPlateList instead (see
  // PartPlateList::InstanceBoundsFn); this service owns the Model, so it
  // attaches the provider wherever m_plateList is (re)created.
  void attachPlateInstanceBounds();

  /// Plate whose print volume holds the bed-plane point (slic3r world X/Y,
  /// z=0) -- service wrapper over PartPlateList::findInstanceAt
  /// (PartPlate.cpp:4110-4129 loop structure). Unprintable plates never match
  /// (upstream keeps the unprintable shared plate out of m_plate_list,
  /// PartPlate.hpp:541). Returns the plate position index, or -1.
  Q_INVOKABLE int plateIndexAtPoint(double x, double y) const;

  /// Sets plate width/depth/height (mm) and refreshes origins. Test seam.
  void setPlateSize(int width, int depth, int height) {
    if (m_plateList) m_plateList->setPlateSize(width, depth, height);
  }
  /// FB-R2-06: the ONE authoritative print-bed footprint (mm) the service
  /// works with. The host (EditorViewModel) feeds it from the selected
  /// printer preset's printable_area (upstream: the bed always comes from the
  /// current printer preset). It drives (a) the plate list geometry -- the
  /// grid stride that places plate N in the world, (b) the auto-arrange rect
  /// used right after a model import, and (c) the plate normalisation of
  /// meshData(). Without a host (CLI / bare-service tests) it stays at the
  /// historical 220x220 default.
  void setBedSize(int width, int depth);
  void setBedExcludeAreas(const QVariantList &flatAreas);
  /// Typed per-extruder print-volume snapshot (pin Plater::set_bed_shape):
  /// printable_area bed shape + shared printable_height + per-extruder
  /// area groups/heights (plate-local preset coordinates). Stored on the
  /// plate list; rebuilds the cached libslic3r::BuildVolume.
  void setExtruderPrintVolumes(std::vector<Slic3r::Pointfs> areas,
                               std::vector<double> heights,
                               std::vector<Slic3r::Vec2d> bedShape,
                               double printableHeight);
  bool hasExtruderPrintVolumes() const;
  /// Per-extruder inside mask for one instance (pin
  /// BuildVolume::check_volume_bbox_state_with_extruder_areas on the
  /// plate-local instance bbox; empty when no extruder areas configured).
  QVector<bool> extruderInsideForInstance(int objectIndex, int instanceIndex) const;
  /// Names of objects limited for at least one of their used extruders
  /// (pin construct_extruder_unprintable_error aggregation, generic form).
  QStringList extruderLimitedObjectNames() const;
  /// Same, restricted to instances on one plate (plateIndex < 0 = all).
  /// Pin check_outside_state + update_slice_ready_status are current-plate
  /// scoped (3DScene.cpp:1472 curr_plate build volume, GLCanvas3D.cpp:3797),
  /// and slice-all validates plate by plate, so slice readiness is per-plate.
  QStringList extruderLimitedObjectNamesForPlate(int plateIndex) const;
  /// Multi-nozzle batch A: per-filament reachability constraints gathered
  /// from the instances on `plateIndex` (task-2 assignment input). Each entry
  /// carries the tallest world height an object/volume assigned to that
  /// filament reaches plus its bed-local footprint; filaments with no
  /// contributing geometry get no entry (unconstrained).
  std::vector<OWzx::FilamentRequirement> filamentRequirementsForPlate(int plateIndex) const;
  /// Synced global filament map + mode + BBL flag (SliceConfigBuilder's
  /// filament_map is the slicing truth; pin bed_exclusion_extruder_for_filament
  /// resolves a 1-based filament id to a physical extruder through it).
  void setGlobalFilamentMap(const std::vector<int> &map, int mode, bool isBbl);
  /// Physical 0-based extruders a 1-based filament id prints through on a
  /// plate (pin bed_exclusion_extruder_for_filament + expand_mixed): manual
  /// maps win; auto modes resolve via the plate/global map, else identity.
  std::vector<int> physicalExtrudersForFilament(int plateIndex, int filamentId1Based) const;
  int bedWidthMm() const { return m_bedWidthMm; }
  int bedDepthMm() const { return m_bedDepthMm; }
  /// Millimeter polygon for arrangeObjects(), with an integer rectangle fallback when no preset is bound.
  QString bedPrintableAreaString() const;

  /// Reconstruct per-plate instance membership from current model world offsets
  /// (v3.2 Phase 29, ARRANGE-02). Public test/load-path hook: useful for
  /// 3MF-loaded projects that already span multiple plates (their instance
  /// offsets were parsed from the archive), and for deterministic tests.
  /// exceptLocked=true preserves locked-plate membership.
  Q_INVOKABLE void rebuildPlateMembership(bool exceptLocked = true) {
    if (!m_plateList) return;
    m_plateList->setModel(model_);
    m_plateList->rebuildPlatesAfterArrangement(exceptLocked, /*recyclePlates=*/false);
    emit plateDataLoaded(m_plateList->plateCount());
  }
  QString lastError() const;
  int loadProgress() const;
  bool loading() const;
  // Editor imports can still be publishing synchronous progress and undo
  // notifications after dropping the loading indicator.
  bool loadInFlight() const { return loading_ || activeCancelFlag_; }
  QString sourceFilePath() const;
  // Opaque identity of the last calibration import. It is never a user file.
  QString calibrationSource() const;
  bool hasPlateEdits() const;

  std::unique_ptr<Slic3r::Model> cloneCurrentPlateModel() const;
  std::unique_ptr<Slic3r::Model> clonePlateModel(int plateIndex) const;
  Slic3r::Model *rawModel() const { return model_; }
  quint64 currentPlateGeometrySignature() const;
  quint64 plateGeometrySignature(int plateIndex) const;
  /// Persisted document values. Cache revisions and allocation identities
  /// never contribute to equality, so undo can restore the saved state.
  quint64 projectStateFingerprint() const;

  // Phase 122/123 (PAINT-04/05): write the painted TriangleSelector into the
  // ModelVolume FacetsAnnotation member for the given paint kind. Mirrors
  // upstream update_model_object (GLGizmoFdmSupports.cpp:577 for Support,
  // GLGizmoSeam.cpp:315 for Seam, GLGizmoMmuSegmentation.cpp:700 for Mmu).
  // FacetsAnnotation::set (Model.cpp:3524) serializes + touch() (timestamp bump
  // -> re-slice). cloneCurrentPlateModel deep-copies FacetsAnnotation, so the
  // slice consumes it automatically; 3MF persistence is automatic via
  // bbs_3mf paint_supports/paint_seam/paint_color attributes.
  bool writePaintToModelVolume(int objectIndex, int volumeIndex,
                               PaintKind kind,
                               const Slic3r::TriangleSelector &selector,
                               int textureSlot = 0);
  // Reset the FacetsAnnotation member for the given paint kind (clear paint).
  // textureSlot targets one of the 8 per-layer masks for
  // PaintKind::TextureDisplacement (ignored by the other kinds).
  bool clearPaintOnModelVolume(int objectIndex, int volumeIndex, PaintKind kind,
                               int textureSlot = 0);

  /// Load 3MF/STL/OBJ and other model files (real libslic3r path)
  Q_INVOKABLE bool loadFile(const QString &filePath);
  bool loadFileForEditor(const QString &filePath);
  // Only replace the unedited, temporary model produced by this calibration.
  bool loadCalibrationModel(const QString &filePath, const QString &expectedSource);
  void cancelCalibrationLoad();
  /// Phase 237 (VIEW-04): unit-inference hint for one object, porting the
  /// upstream saved-unit heuristics (Model.cpp:763-815): the object's raw STL
  /// volume is compared against volume_threshold_meters (0.008 = 0.2m cube)
  /// first and volume_threshold_inches (8.0 = 2in cube) second -- the same
  /// else-if order as Plater.cpp:4237-4253. Returns 0 = none, 1 = meters
  /// (offer x1000), 2 = imperial (offer x25.4).
  Q_INVOKABLE int loadedObjectUnitHint(int objectIndex) const;
  /// Phase 237 (VIEW-04): remove objects whose raw STL volume is below the
  /// upstream zero-volume epsilon (Model.cpp:830 zero_volume = 1e-10,
  /// Model::removed_objects_with_zero_volume, Plater.cpp:4231). Returns the
  /// number of objects removed.
  Q_INVOKABLE int removeObjectsWithZeroVolume();
  static bool hasProjectSettings(const QString &archivePath);
  /// Phase 236 (DLG-03): enumerate the importable model entries inside a
  /// zip archive (upstream FileArchiveDialog). Only *.stl/*.obj/*.3mf/*.amf
  /// entries are listed, in central-directory order. Uses miniz read-only
  /// (no extraction). Empty when the path is not a readable zip or holds no
  /// model entries.
  Q_INVOKABLE QStringList listArchiveEntries(const QString &archivePath);
  /// Phase 236 (DLG-03): extract one archive entry into destDir (created on
  /// demand) and return the absolute path of the extracted file; empty on
  /// failure. Feeds loadFile() for the FileArchiveDialog "import selected"
  /// flow.
  Q_INVOKABLE QString extractArchiveEntry(const QString &archivePath, const QString &entryName,
                                           const QString &destDir);
  // An OBJ-containing plate import uses the same editor commit and undo
  // boundary as loadFileForEditor, with grouping and drop choices preserved.
  bool loadObjFilesForEditor(int plate, const QStringList &paths, bool grouped,
                             bool singleObject, bool autoDrop);
  std::shared_ptr<const OWzx::ObjColor::Import> takeImportedObjColors() {
    return std::move(importedObjColors_);
  }
  /// Phase 236 (DLG-03): slicer/generator version recorded in a 3MF
  /// (Application metadata, e.g. "OrcaSlicer-2.2.0"). Empty when absent.
  QString projectVersionInfo() const { return m_projectVersionInfo; }
  Q_INVOKABLE void cancelLoad();
  /// True when the most recently delivered load ended because the user
  /// cancelled it (as opposed to a failure). Set on the GUI thread in the
  /// load-delivery path before loadFinished is emitted, so queued-import
  /// continuations can stop the remaining entries instead of dispatching them.
  bool lastLoadWasCanceled() const { return lastLoadCanceled_; }

  // v2.4 IO-01: 项目保存（调用 libslic3r store_3mf 真实导出 .3mf）
  Q_INVOKABLE bool saveProjectAs(const QString &filePath);
  /// Phase 241 (PAGE-04): write the current project to a .3mf snapshot
  /// WITHOUT changing currentProjectPath_ (unlike saveProjectAs). Backs the
  /// periodic auto-backup feature (upstream backup_switch). Returns false
  /// when no model is loaded or store_3mf fails.
  Q_INVOKABLE bool writeProjectSnapshot(const QString &filePath);
  // ── U8 (M2 增补批): 保存/自动备份移 worker ──
  // saveProject / saveProjectAs / writeProjectSnapshot 的异步对应入口，供
  // GUI 线程调用方（Ctrl+S / File 菜单 / autoSave 定时器）使用。3MF 写盘
  // （store_bbs_3mf + OWzx sidecar）在 QtConcurrent worker 上针对一份
  // GUI 线程快照执行（深拷贝 Model + PlateData + 缩略图字节 + 预置对象，
  // 见 ProjectService.cpp 的 ProjectSavePayload），调用线程只承担
  // memcpy 级快照成本，不再冻结在 XML 序列化 + zip 压缩上。
  // 返回 true = 任务已派发；
  // 返回 false = 拒绝派发（已有保存任务在飞 / 加载中 / 无模型），
  // lastError_ 携带原因。写盘结果在 GUI 线程经 saveFinished /
  // snapshotFinished 交付，失败原因原文随信号送达（写失败如实报错）。
  // 防重入口径：同一时刻只允许一个保存任务在飞（saving_ 单槽，GUI 线程
  // 独占读写，worker 从不触碰）；在飞期间的新请求按忙拒绝而非排队——
  // 排队意味着旧快照落盘会覆盖更新后的工程状态，这是队列化在此唯一
  // 不能接受的模式（loadFile 的忙拒绝同款语义）。
  Q_INVOKABLE bool saveProjectAsync(const QString &filePath);
  Q_INVOKABLE bool saveProjectAsAsync(const QString &filePath);
  // Final publication follows GUI-thread authorization. A new export never
  // replaces a file or changes the editable document identity.
  bool saveProjectAsGuarded(const QString &path, bool replace, std::function<bool()> authorized);
  bool exportNew3mfAsync(const QString &path, std::function<bool()> authorized,
                         std::function<void(bool)> finished);
  /// U8: async auto-backup primitive (writeProjectSnapshot semantics:
  /// currentProjectPath_ / sourceFilePath_ stay untouched). Outcome via
  /// snapshotFinished.
  Q_INVOKABLE bool writeProjectSnapshotAsync(const QString &filePath);
  /// FB-R11-02: Export-3MF save — carries the OWzx plate-state sidecar (so a
  /// re-open restores plate membership) but performs NO project bookkeeping
  /// (exporting must not rename/re-point the open project). Outcome via
  /// snapshotFinished, same contract as the auto-backup snapshot.
  bool export3mfAsync(const QString &filePath);
  /// U8: true while an async save/snapshot job is in flight (dispatch →
  /// GUI-thread delivery). BackendContext folds this into canSave() so a
  /// Ctrl+S during an in-flight write is a silent no-op instead of a
  /// busy-rejection that would open the Save-As dialog.
  bool isSaving() const { return saving_; }
  /// v5.16 (PSET2-06): preset-selection overlay written into the stored
  /// project config on the next save (printer/filament/print preset ids +
  /// the ";"-separated filament_presets slot vector). Upstream embeds the
  /// PresetBundle selections in the 3MF config; BackendContext pushes the
  /// ConfigViewModel state here before saveProject/saveProjectAs.
  void setProjectConfigOverlay(const QVariantMap &overlay);
  /// G-13: tier selections to embed as project presets on the next save
  /// (BackendContext pushes the current printer/filament/print selections
  /// before saveProject/saveProjectAs, mirroring upstream save_project).
  void setProjectEmbeddedPresets(const QVariantList &presets) { m_projectEmbeddedPresets = presets; }
  // v2.4 IO-02: 导出模型（STL/3MF/OBJ 格式）
  QString exportStlToDirectory(const QString &directory, const QString &baseName);
  Q_INVOKABLE bool exportModel(const QString &filePath, const QString &format);
  /// Committed writable document. Geometry imports and recovery never adopt their source.
  QString currentProjectPath() const { return currentProjectPath_; }
  /// G-13: embedded presets read from the last loaded 3MF; returns and
  /// clears. Empty when the archive carried none (or it was not a project).
  QVariantList takeProjectEmbeddedPresets();
  /// C6: preset selection + per-slot colours read from the last loaded 3MF's
  /// Metadata/project_settings.config (printer/print/filament_settings_id,
  /// filament_colour, and the OWzx *_preset_id / filament_presets keys);
  /// returns and clears. Consumed by ConfigViewModel::applyProjectConfig.
  QVariantMap takeProjectPresetSelection();

  /// 返回已加载的模型对象名称列表
  Q_INVOKABLE QStringList objectNames() const;
  QString objectDisplayName(int index) const;
  Q_INVOKABLE QStringList plateNames() const;
  Q_INVOKABLE QString objectModuleName(int index) const;
  Q_INVOKABLE bool setCurrentPlateIndex(int index);
  /// 添加新平板（对齐上游 Plater::PartPlateList）
  Q_INVOKABLE bool addPlate();
  /// 删除指定平板（至少保留 1 个平板）
  Q_INVOKABLE bool deletePlate(int plateIndex);
  /// 重命名指定平板
  Q_INVOKABLE bool renamePlate(int plateIndex, const QString &newName);
  /// 删除指定平板上的所有对象
  Q_INVOKABLE bool removeAllOnPlate(int plateIndex);
  /// 平板锁定状态
  Q_INVOKABLE bool isPlateLocked(int plateIndex) const;
  Q_INVOKABLE bool setPlateLocked(int plateIndex, bool locked);
  // ── v3.0 Phase 17: plate lifecycle completion (PLATE-03/04/05) ──
  /// Deep-copy a plate including its ModelObjects (D-06, upstream duplicate_plate).
  Q_INVOKABLE bool clonePlate(int sourceIndex);
  /// Reorder plate oldIndex to newIndex (D-07).
  Q_INVOKABLE bool movePlate(int oldIndex, int newIndex);
  Q_INVOKABLE bool setPlatePrintable(int plateIndex, bool printable);
  Q_INVOKABLE bool isPlatePrintable(int plateIndex) const;
  /// Stable upstream-style print identity for a positional plate index.
  /// Returns -1 for an invalid index or a plate without an assigned identity.
  int platePrintIndex(int plateIndex) const;
  /// Resolves a stable print identity back to the current positional index.
  int plateIndexForPrintIndex(int printIndex) const;
  /// World-space origin of a plate in libslic3r mm (upstream PartPlate::m_origin).
  Slic3r::Vec3d plateOrigin(int plateIndex) const;
  /// Slice readiness bridge to the PartPlate domain state machine.
  Q_INVOKABLE bool isPlateReadyForSlice(int plateIndex) const;
  Q_INVOKABLE bool currentPlateCanSlice() const;
  /// B3 all-plates aggregate readiness bridges (upstream
  /// is_all_slice_results_valid / is_all_slice_results_ready_for_print /
  /// is_all_slice_result_ready_for_export, PartPlate.cpp:4989-5044; consumed
  /// by the MainFrame.cpp:1372-1392 style print/export gates).
  Q_INVOKABLE bool isAllSliceResultsValid() const;
  Q_INVOKABLE bool isAllSliceResultsReadyForPrint() const;
  Q_INVOKABLE bool isAllSliceResultReadyForExport() const;
  /// Internal bridge keeping the PartPlate domain validity flag in sync with
  /// SliceService's per-plate result store (not exposed to QML).
  void setPlateSliceResultValid(int plateIndex, bool valid);
  void setPlateToolpathOutside(int plateIndex, bool outside);
  void setAllSliceResultsValid(bool valid);

  // v3.2 Phase 31 (FMAP-03, Manual mode) + v4.5 Phase 107 (FMAP-02): per-plate
  // filament->extruder mapping. `mode` is the widened 5-value FilamentMapMode
  // (OWzx::FilamentMapMode): fmmAutoForFlush=0, fmmAutoForMatch=1, fmmManual=2,
  // fmmNozzleManual=3, fmmDefault=4 (per-plate "inherit from global" sentinel;
  // the UI does NOT expose fmmDefault as a radio button -- anti-feature per
  // FEATURES.md).
  // maps[i] = the extruder index that filament i maps to (1-based, matching
  // upstream PlateData::filament_maps at bbs_3mf.hpp:98).
  Q_INVOKABLE bool setPlateFilamentMap(int plateIndex, int mode, const QList<int>& maps);
  // Phase 110 (FMAP-03): mode-only write path for the FilamentGroupPopup. The
  // full setPlateFilamentMap above takes mode + maps together; the popup only
  // changes the mode and leaves the per-extruder maps untouched, so this
  // thin variant reuses the existing plate-write plumbing (reads the current
  // maps then delegates to setPlateFilamentMap). PartPlate::setFilamentMapMode
  // (Phase 110 R-02 / FP-04) clamps out-of-range ints at the Q_INVOKABLE
  // boundary, so a QML caller passing mode=9 cannot store an invalid enum.
  Q_INVOKABLE bool setPlateFilamentMapMode(int plateIndex, int mode);
  Q_INVOKABLE int plateFilamentMapMode(int plateIndex) const;
  Q_INVOKABLE QList<int> plateFilamentMaps(int plateIndex) const;
  // Multi-nozzle batch A: per-plate per-filament nozzle-group / nozzle-volume
  // maps (upstream PartPlate.hpp:364-370; storage = the plate's
  // DynamicPrintConfig keys "filament_nozzle_map" / "filament_volume_map").
  // The setters mirror setPlateFilamentMap's plumbing: write the plate field,
  // mirror into the plate config (the storage IS the config for these two
  // maps), emit projectChanged for dirty tracking. Empty lists clear the key
  // (upstream clear_filament_nozzle_map / clear_filament_volume_map).
  Q_INVOKABLE bool setPlateFilamentNozzleMap(int plateIndex, const QList<int>& maps);
  Q_INVOKABLE bool setPlateFilamentVolumeMap(int plateIndex, const QList<int>& maps);
  Q_INVOKABLE QList<int> plateFilamentNozzleMap(int plateIndex) const;
  Q_INVOKABLE QList<int> plateFilamentVolumeMap(int plateIndex) const;
  // Multi-nozzle batch B: per-plate IDEX/IQEX parallel print mode + head
  // filament map (upstream PartPlate::set_imex_mode / get_imex_mode,
  // PartPlate.cpp:457-505, stored on the plate's DynamicPrintConfig; the
  // engine's bbs_3mf writer/reader round-trip both keys, bbs_3mf.cpp:8517-8530
  // / :4676-4683). "primary" is the reserved single-carriage mode; the setter
  // erases the stored key on it (upstream semantics: the process preset's
  // value then survives the config merge) and invalidates the plate's slice
  // result (update_slice_result_valid_state(false), the active mode changes
  // the zone layout + placement checks).
  Q_INVOKABLE bool setPlateImexMode(int plateIndex, const QString &mode);
  Q_INVOKABLE QString plateImexMode(int plateIndex) const;
  Q_INVOKABLE bool setPlateImexHeadFilamentMap(int plateIndex, const QString &map);
  Q_INVOKABLE QString plateImexHeadFilamentMap(int plateIndex) const;
  /// Filament colours for the current print config (对齐上游
  /// Plater::get_extruders_colors / filament_colour coStrings option).
  /// Returns the configured filament colour hex strings (e.g. "#F2754E");
  /// falls back to the single default colour when the option is absent.
  /// Drives the MMU segmentation gizmo's extruder colour swatches.
  Q_INVOKABLE QStringList plateFilamentColours() const;
  /// Number of filaments/extruders in the current config (对齐上游
  /// filaments_count). Used by the MMU gizmo to show the honest
  /// "requires multi-material" notice when <= 1.
  Q_INVOKABLE int filamentCount() const;
  /// Phase 222 (FIL-COLOUR): the active filament colour list, synced from
  /// PresetService by EditorViewModel. plateFilamentColours()/filamentCount()
  /// read this first (falls back to plate config when empty).
  void setActiveFilamentColours(const QStringList &colours)
  {
    if (m_activeFilamentColours == colours)
      return;
    m_activeFilamentColours = colours;
    emit activeFilamentColoursChanged();
  }
  QStringList activeFilamentColours() const { return m_activeFilamentColours; }
  // v3.0 Phase 19 (D-15): per-plate DynamicPrintConfig for slice config merge.
  // Returns Slic3r::DynamicPrintConfig* (forward-declared in the HAS_LIBSLIC3R block).
  const ::Slic3r::DynamicPrintConfig *plateDynamicConfig(int plateIndex) const;
  Q_INVOKABLE QList<int> plateObjectIndices(int plateIndex) const;
  Q_INVOKABLE QList<int> currentPlateObjectIndices() const;
  Q_INVOKABLE int plateObjectCount(int index) const;
  Q_INVOKABLE int plateIndexForObject(int objectIndex) const;
  /// Transfer (object, instance) pairs atomically, preserving bed-local offsets.
  bool relocateInstancesToPlate(const QList<QPair<int, int>> &instances, int targetPlate,
                                QSet<int> &affected);
  /// Update membership for objects whose transforms are already in place.
  void setObjectPlateForIndex(int objectIndex, int plateIndex);
  /// FB-R6 (cross-plate move): re-seat an object's plate membership from where
  /// its instances now sit (upstream Plater::priv::on_object_move ->
  /// partplate_list.notify_instance_update). Membership is registered at
  /// import/arrange time and is NOT derived from position afterwards, so
  /// dragging / typing an object onto another plate left it owned by the old
  /// plate (object list, slicing scope, outside-bed check all wrong). Locked
  /// or unprintable plates are never a source or destination; a centre that
  /// lies in the inter-plate gap keeps the current membership. Returns true
  /// when any instance changed plate (projectChanged is emitted then).
  bool reassignPlateByPosition(int objectIndex);
  Q_INVOKABLE bool objectPrintable(int index) const;
  Q_INVOKABLE bool setObjectPrintable(int index, bool printable);
  /// P16.11 per-instance printable granularity (对齐上游
  /// ObjectList::toggle_printable_state, GUI_ObjectList.cpp:5817 —
  /// itInstance rows toggle ModelInstance::printable individually).
  Q_INVOKABLE bool instancePrintable(int objectIndex, int instanceIndex) const;
  Q_INVOKABLE bool setInstancePrintable(int objectIndex, int instanceIndex, bool printable);
  /// P16.8 mirror read/write for the extended TransformCommand undo path
  /// (对齐上游 ModelInstance::get_mirror / set_mirror).
  QVector3D objectMirror(int index) const;
  bool setObjectMirror(int index, float x, float y, float z);
  /// Exact instance transformation (row-major 4x4, slic3r frame). Mirror edits
  /// compose with rotation (mirror X + mirror Y == rotation by 180 deg), so a
  /// per-axis mirror vector cannot restore them; undo snapshots the matrix.
  std::array<double, 16> objectInstanceMatrix(int index) const;
  bool setObjectInstanceMatrix(int index, const std::array<double, 16> &matrix);
  std::array<double, 16> objectInstanceMatrixAt(int objectIndex, int instanceIndex) const;
  bool setObjectInstanceMatrixAt(int objectIndex, int instanceIndex, const std::array<double, 16> &matrix);
  /// Rebuilds the plate list from captured ArrangePlateMeta values (the
  /// lightweight arrange-undo restore; no mesh serialization involved).
  Q_INVOKABLE bool objectVisible(int index) const;
  Q_INVOKABLE bool setObjectVisible(int index, bool visible);
  Q_INVOKABLE int objectVolumeCount(int index) const;
  /// ── Hollow / drain hole editing (对齐上游 ModelObject::sla_drain_holes) ──
  /// SLA drain holes live on ModelObject (libslic3r/Model.hpp:384) and are
  /// persisted to 3MF by upstream. These accessors read/append/clear them
  /// through a QML-friendly variant form so the Hollow gizmo can place and
  /// remove holes without exposing libslic3r types.
  Q_INVOKABLE int objectDrainHoleCount(int objectIndex) const;
  /// Each hole is a QVariantMap{px,py,pz, nx,ny,nz, radius, height} in
  /// MESH-LOCAL coordinates (matches upstream DrainHole::pos/normal space).
  Q_INVOKABLE QVariantList objectDrainHoles(int objectIndex) const;
  /// Append a drain hole at the mesh-local point/normal. Returns true on
  /// success and emits projectChanged so the renderer refreshes markers.
  Q_INVOKABLE bool appendObjectDrainHole(int objectIndex, float px, float py, float pz,
                                         float nx, float ny, float nz,
                                         float radius, float height);
  Q_INVOKABLE bool clearObjectDrainHoles(int objectIndex);
  // AU-3 Brim Ears (upstream GLGizmoBrimEars): painted brim-ear points live
  // on ModelObject::brim_points in object space (pos + head_front_radius,
  // mm), persist through the engine 3MF writer (brim_points_format_version),
  // and are consumed by libslic3r Brim.cpp when brim_type == painted.
  Q_INVOKABLE int objectBrimPointCount(int objectIndex) const;
  /// Each point is QVariantMap{x,y,z,r} in object space (mm).
  Q_INVOKABLE QVariantList objectBrimPoints(int objectIndex) const;
  /// Replace all points of an object (undo apply path). Emits projectChanged.
  Q_INVOKABLE bool setObjectBrimPoints(int objectIndex, const QVariantList &points);
  Q_INVOKABLE bool appendObjectBrimPoint(int objectIndex, float x, float y, float z, float radius);
  Q_INVOKABLE bool removeObjectBrimPoint(int objectIndex, int pointIndex);
  Q_INVOKABLE bool clearObjectBrimPoints(int objectIndex);
  /// Upstream GLGizmoBrimEars::auto_generate: slice the first layer at
  /// z=0.1, Douglas-Peucker decimate by detectionLengthMm, then place ears
  /// at convex (outer) / concave (holes, unless outerOnly) outline points
  /// whose angle exceeds maxAngleDeg. Appends; returns points added.
  Q_INVOKABLE int autoGenerateObjectBrimPoints(int objectIndex, float maxAngleDeg,
                                                 float detectionLengthMm, float radiusMm,
                                                 bool outerOnly);
  /// Object-level brim_type override is "painted" (upstream gizmo warning gate).
  Q_INVOKABLE bool objectBrimTypeIsPainted(int objectIndex) const;
  Q_INVOKABLE bool setObjectBrimTypePainted(int objectIndex);
  /// AU-3 review: slic3r-frame matrices for exact brim-point frame conversion
  /// (upstream stores points in the instance frame: vol_matrix * mesh_local).
  QMatrix4x4 objectVolumeMatrix(int objectIndex, int volumeIndex) const;
  QMatrix4x4 objectInstanceMatrix(int objectIndex, int instanceIndex) const;
  Q_INVOKABLE int objectInstanceCountForFrame(int objectIndex) const;
  /// 每个对象的实例数量（对齐上游 ModelObject::instances.size()）
  Q_INVOKABLE int objectInstanceCount(int index) const;
  /// Append a copy of the object's first instance (fill-bed undo adjust).
  /// Returns the new instance index or -1.
  int addObjectInstance(int objectIndex);
  /// Remove one instance (fill-bed undo adjust); refuses the last instance
  /// and out-of-range indices. Model-level only, emits projectChanged.
  bool removeObjectInstanceAt(int objectIndex, int instanceIndex);
  /// Full instance layout of an object: one 16-double row-major matrix per
  /// instance. setObjectInstanceTransforms resizes the instance list to the
  /// given layout and applies every matrix (undo/redo of instance-adding
  /// operations such as fill bed, upstream "Fill bed" snapshot).
  QVariantList objectInstanceTransforms(int objectIndex) const;
  bool setObjectInstanceTransforms(int objectIndex, const QVariantList &transforms);
  Q_INVOKABLE QString objectVolumeName(int objectIndex, int volumeIndex) const;
  Q_INVOKABLE QString objectVolumeTypeLabel(int objectIndex, int volumeIndex) const;
  /// Get volume type as integer (0=ModelPart, 1=NegativeVolume, etc.) for the given volume
  Q_INVOKABLE int objectVolumeType(int objectIndex, int volumeIndex) const;
  /// P16.9 Flush Options (对齐上游 MenuFactory::append_menu_items_flush_options,
  /// GUI_Factories.cpp:937-1028; keys are the FREQ_SETTINGS_BUNDLE_FFF
  /// "Flush options" bundle GUI_Factories.cpp:69). optionIndex:
  /// 0=flush_into_infill, 1=flush_into_objects, 2=flush_into_support.
  /// Reads fall back to the object's plate config like the upstream fallback
  /// to the global print preset.
  Q_INVOKABLE bool objectFlushOption(int objectIndex, int optionIndex) const;
  Q_INVOKABLE bool setObjectFlushOption(int objectIndex, int optionIndex, bool value);
  /// P16.9 Invalidate cut info (对齐上游 ObjectList::has_selected_cut_object /
  /// invalidate_cut_info_for_selection, GUI_ObjectList.cpp:3033-3076).
  /// objectHasCutInfo mirrors ModelObject::is_cut(); invalidateCutInfo clears
  /// cut_id on the object AND every object sharing its cut id.
  Q_INVOKABLE bool objectHasCutInfo(int objectIndex) const;
  Q_INVOKABLE bool invalidateCutInfo(int objectIndex);
  QVariant scopedOptionValue(int objectIndex, int volumeIndex, const QString &key, const QVariant &fallbackValue = QVariant()) const;
  bool setScopedOptionValue(int objectIndex, int volumeIndex, const QString &key, const QVariant &value);
  /// Plate-level scoped overrides (对齐上游 PartPlate config override)
  QVariant plateScopedOptionValue(int plateIndex, const QString &key, const QVariant &fallbackValue = QVariant()) const;
  bool setPlateScopedOptionValue(int plateIndex, const QString &key, const QVariant &value);
  /// Count overridden keys for per-scope diff panel
  int scopedOverrideCount(int objectIndex, int volumeIndex) const;
  QString scopedOverriddenKey(int objectIndex, int volumeIndex, int index) const;
  bool resetScopedOptionValue(int objectIndex, int volumeIndex, const QString &key);
  int plateScopedOverrideCount(int plateIndex) const;
  QString plateScopedOverriddenKey(int plateIndex, int index) const;
  bool resetPlateScopedOptionValue(int plateIndex, const QString &key);
  Q_INVOKABLE bool deleteObjectVolume(int objectIndex, int volumeIndex);
  /// Add a new volume to the specified object (对齐上游 GUI_ObjectList::load_subobject / load_generic_subobject)
  /// volumeType: 0=ModelPart, 1=NegativeVolume, 2=ParameterModifier, 3=SupportBlocker, 4=SupportEnforcer
  Q_INVOKABLE bool addVolume(int objectIndex, int volumeType);
  /// Change volume type (对齐上游 GUI_ObjectList::load_generic_subobject type conversion)
  Q_INVOKABLE bool changeVolumeType(int objectIndex, int volumeIndex, int newVolumeType,
                                    bool preservePreciseSeamSubtype = true);
  /// Volume-level extruder assignment (对齐上游 ModelVolume::extruder_id)
  /// Returns -1 if inherit from object/parent, 0+ for specific extruder
  Q_INVOKABLE int volumeExtruderId(int objectIndex, int volumeIndex) const;
  /// Set volume extruder assignment. -1 = inherit, 0+ = specific extruder (1-based in UI, 0-based internally)
  Q_INVOKABLE bool setVolumeExtruderId(int objectIndex, int volumeIndex, int extruderId);
  /// Build the reversible model, paint, plate and tool-change edit before publishing it.
  struct FilamentSlotRemap;
  std::shared_ptr<const FilamentSlotRemap> prepareFilamentSlotRemap(
      const OWzx::FilamentSlotEdit &edit) const;
  std::shared_ptr<const FilamentSlotRemap> prepareFilamentSlotRemap(
      int removedSlot, int mergeTargetSlot) const
  {
    return prepareFilamentSlotRemap({OWzx::FilamentSlotEdit::Remove, removedSlot, mergeTargetSlot});
  }
  bool applyFilamentSlotRemap(const FilamentSlotRemap &remap, bool forward);
  /// 从外部文件导入 volume（对齐上游 GUI_ObjectList::load_generic_subobject 文件加载）
  /// Mock 模式：创建 volume 条目并命名
  Q_INVOKABLE bool addVolumeFromFile(int objectIndex, const QString &filePath, int volumeType);
  /// 添加原始体 volume（对齐上游 create_mesh + add_volume）
  /// primitiveType: 0=立方体, 1=球体, 2=圆柱体, 3=圆环
  /// volumeType: target ModelVolumeType (P16.5 add-volume submenu ports the
  /// upstream append_submenu_add_generic per-type submenus, GUI_Factories.cpp:675;
  /// 0=ModelPart keeps the historical single-type behaviour).
  /// size carries the size dialog's per-type dimensions ({} -> the built-in
  /// 20 mm reference defaults); the placement/naming/extruder/builtin-flag
  /// details mirror upstream load_generic_subobject
  /// (GUI_ObjectList.cpp:2644-2673).
  Q_INVOKABLE bool addPrimitive(int objectIndex, int primitiveType, int volumeType = 0,
                                const std::vector<double> &size = {});
  /// 添加文字浮雕 volume（对齐上游 GLGizmoText）
  /// Mock 模式：创建 TextEmboss 类型 volume
  Q_INVOKABLE bool addTextVolume(int objectIndex, const QString &text);
  /// Phase 145 (EMB-03): async variant of addTextVolume. Spawns a Qt Concurrent
  /// worker that runs the text2shapes + polygons2model pipeline off the GUI
  /// thread; result is delivered via the embossVolumeAdded signal on the GUI
  /// thread. Caller should connect to embossVolumeAdded + embossVolumeFailed
  /// before invoking. cancelEmbossVolume() cancels the in-flight job (a second
  /// invocation auto-cancels the prior — typing fast does not pile up stale
  /// jobs). Mirrors the codebase's QtConcurrent::run + atomic-cancel pattern
  /// used by loadModelFromPath (ProjectService.cpp:540+) and SliceService.
  Q_INVOKABLE void addTextVolumeAsync(int objectIndex, const QString &text);
  Q_INVOKABLE void cancelEmbossVolume();
  /// Synchronous helper (worker-thread side) that performs the actual
  /// text2shapes+polygons2model pipeline and writes the resulting volume to the
  /// model. Returns false on failure + fills `errMsg`. Pre-Phase-145 this was
  /// the body of addTextVolume; the synchronous Q_INVOKABLE now forwards to it,
  /// and addTextVolumeAsync spawns it via QtConcurrent::run.
  bool performEmbossVolumeAdd(int objectIndex, const QString &text, QString &errMsg);
  /// Offsets a new object's first instance to the current plate's centre
  /// (Slic3r::ModelObject* / ModelInstance*; plate-grid coordinates).
  void centerInstanceOnCurrentPlate(void *object, void *instance);
  /// Phase 144 (EMB-01): font path + height/depth setters. Used by addTextVolume
  /// to parameterize the Emboss pipeline (was hardcoded arial.ttf / 10mm / 2mm).
  /// The viewmodel forwards the user-selected font + embossHeight/embossDepth
  /// Q_PROPERTY values here before invoking addTextVolume.
  void setEmbossFont(const QString &fontPath);
  void setEmbossHeight(float mm);
  void setEmbossDepth(float mm);
  /// Phase 158 (EMBO-F01): style axes forwarded from the EditorViewModel
  /// Q_PROPERTYs before addTextVolume runs. Boldness + italic map directly to
  /// upstream FontProp fields (boldness / skew) and deform glyphs in text2shapes.
  /// use-surface + curve-projection are projection/placement concepts (NOT
  /// FontProp fields upstream — Emboss.hpp has no ProjectCurve class); they are
  /// persisted into TextConfiguration for round-trip fidelity but their geometry
  /// deformation is deferred with a documented TODO referencing the upstream gap.
  void setEmbossBoldness(float boldness);
  void setEmbossItalic(bool italic);
  void setEmbossUseSurface(bool useSurface);
  void setEmbossCurveProjection(bool curveProjection);
  /// Phase 144 (EMB-01): enumerate system fonts via upstream
  /// Emboss::get_font_list_by_enumeration (Windows) or get_font_list_by_folder.
  /// Returns a list of {family name, font file path} pairs for QML.
  QVariantList embossFontList() const;
  /// Phase 240 (GIZ-06): read a volume's stored TextConfiguration (upstream
  /// ModelVolume::text_configuration, Model.hpp:876) back into a QVariantMap
  /// {valid, text, fontPath, height, depth, boldness, italic}. valid=false
  /// when the volume carries no text configuration (not a re-editable text
  /// volume).
  Q_INVOKABLE QVariantMap volumeTextConfiguration(int objectIndex, int volumeIndex) const;
  /// Phase 240 (GIZ-06): re-generate an existing text volume's mesh IN PLACE
  /// from the current emboss state (upstream GLGizmoEmboss in-place editing:
  /// edit text -> text2shapes -> polygons2model -> same volume). Keeps the
  /// volume identity, updates the name + TextConfiguration, refreshes the
  /// mock entry. Returns false on failure / no text configuration.
  Q_INVOKABLE bool updateTextVolume(int objectIndex, int volumeIndex, const QString &text);
  /// 添加 SVG 浮雕 volume（对齐上游 GLGizmoSVG）
  /// Mock 模式：创建 SvgEmboss 类型 volume
  /// Phase 158 (EMBO-F02): depthModifier scales the imported mesh's Z extent
  /// (1.0 = no change, 2.0 = double depth). Default 1.0 preserves backward compat.
  int addSvgObjectAtBedPoint(const QString &path, float depthModifier, const QPointF &bed);
  bool addSvgVolumeOnSurface(int objectIndex,
                             int instanceIndex,
                             const QString &svgFilePath,
                             float depthModifier,
                             const QVector3D &slicerPos,
                             const QVector3D &slicerNormal);
  Q_INVOKABLE bool addSvgVolume(int objectIndex, const QString &svgFilePath, float depthModifier = 1.0f);
  /// 简化对象网格（对齐上游 GLGizmoSimplify → its_quadric_edge_collapse）
  /// wantedCount: 目标三角面数 (0=不限制), maxError: 最大误差 (0=不限制)
  Q_INVOKABLE bool simplifyObject(int objectIndex, int wantedCount, float maxError);
  /// Phase 240 (GIZ-06): preview-only decimation (upstream GLGizmoSimplify
  /// three-stage start/preview/apply). Runs its_quadric_edge_collapse on a
  /// COPY of the object's mesh and returns the resulting facet count WITHOUT
  /// touching the model (Apply goes through simplifyObject). Returns -1 on
  /// failure / without libslic3r.
  Q_INVOKABLE int simplifyObjectPreview(int objectIndex, int wantedCount, float maxError) const;
  /// Commit precomputed preview meshes (pin apply_simplify set_mesh(result)):
  /// replaces the bound volume mesh, recalculates hull, honors keepPainting.
  bool applySimplifiedMeshes(int objectIndex, int volumeIndex,
                             const std::shared_ptr<const indexed_triangle_set> &mesh,
                             bool keepPainting);
  quint64 objectStableId(int objectIndex) const;
  // Only for matching undo records across a deep restore. Live async
  // operations must use objectStableId to reject stale computations.
  quint64 undoObjectId(int index) const;
  /// Stable volume id + shared source mesh identity (exact stale binding).
  quint64 volumeStableId(int objectIndex, int volumeIndex) const;
  const void *volumeSourceMeshPtr(int objectIndex, int volumeIndex) const;
  /// Volume-local matrix (mesh_ptr space) for preview chunk building.
  std::array<double, 16> volumeLocalMatrix(int objectIndex, int volumeIndex) const;
  /// All plates holding at least one instance of the object (sorted, unique).
  QList<int> platesForObjectInstances(int objectIndex) const;
  /// Lightweight undo support: restore one volume to a shared mesh handle.
  bool restoreVolumeMeshHandle(int objectIndex, int volumeIndex,
                               const std::shared_ptr<const Slic3r::TriangleMesh> &mesh);
  /// Exact simplify-undo state: saved painting, instance transforms, volume id.
  using SimplifyUndoState = ::SimplifyUndoState;
  SimplifyUndoState captureSimplifyUndoState(int objectIndex, int volumeIndex) const;
  bool restoreVolumeMeshHandleExact(int objectIndex, int volumeIndex,
                                    const std::shared_ptr<const Slic3r::TriangleMesh> &mesh,
                                    const SimplifyUndoState &state);
  /// Multi-color parametric CAD import & exact multi-volume undo/redo helpers.
  bool importMultiVolumeCadObject(int plateIndex, const QString &displayName,
                                  const QList<OWzx::CadColorPart> &colorParts,
                                  const QList<int> &extruderIds1Based,
                                  int *outObjectIndex = nullptr);
  using MultiVolumeUndoState = ::MultiVolumeUndoState;
  MultiVolumeUndoState captureMultiVolumeUndoState(int objectIndex) const;
  bool replaceObjectVolumesExact(int objectIndex,
                                 const QList<OWzx::CadColorEditPart> &parts,
                                 const QList<int> &extruderIds1Based,
                                 const MultiVolumeUndoState &poseState);
  bool restoreMultiVolumeUndoState(int objectIndex,
                                   const MultiVolumeUndoState &state);
  /// 自动朝向指定对象（对齐上游 Slic3r::orientation::orient(ModelObject*)）
  /// HAS_LIBSLIC3R: 调用真实 orient API；Mock: 返回 false
  Q_INVOKABLE bool orientObject(int objectIndex);
  /// 自动排列全部对象（对齐上游 Plater::priv::on_arrange → Slic3r::arrange_objects）
  /// HAS_LIBSLIC3R: 调用真实 arrange_objects API；Mock: 返回 false
  /// wipeTowerContext: review P1-5 -- the wipe-tower arrange obstacle reads
  /// the GLOBAL preset config (upstream ArrangeJob reads preset_bundle, not
  /// the plate config): enable_prime_tower(bool), timelapse_type(int),
  /// prime_tower_width/prime_volume/prime_tower_brim_width(floats) and the
  /// per-plate wipe_tower_x/wipe_tower_y floats. Empty map = no tower.
  /// onlyPlateIndex >= 0 scopes the arrange to that ONE plate (upstream
  /// "Arrange objects on selected plates"): the other plates' objects are not
  /// touched, overflow goes onto NEW plates appended after the existing ones,
  /// and no empty plate is recycled. -1 (default) is the all-plates arrange.
  /// Upstream FillBedJob (Jobs/FillBedJob.cpp): fill the free area of the
  /// object's plate with copies of its first instance in ONE arrange run.
  /// Other objects on the plate stay fixed; the object's existing printable
  /// instances are re-packed together with the candidates; candidates that do
  /// not fit on the plate are dropped. Returns the number of instances added
  /// (0 = plate already full), or -1 on invalid input.
  Q_INVOKABLE int fillBedWithInstances(int objectIndex, float spacing, bool allowRotation,
                                       const QString &printableArea,
                                       const QVariantMap &wipeTowerContext = {});
  Q_INVOKABLE bool arrangeObjects(float spacing, bool allowRotation, bool alignY,
                                    const QString &printableArea = QString(),
                                    const QVariantMap &wipeTowerContext = {},
                                    int onlyPlateIndex = -1);
  // AU-1: snapshot/compute/apply split of arrangeObjects/fillBedWithInstances.
  // prepare* capture polygon copies + a full-model signature on the calling
  // thread; OWzx::computeArrangeJob runs the nesting on a worker (see
  // ArrangeJob.h); apply* re-verifies the signature on the GUI thread and
  // commits only when the model is unchanged. arrangeObjects() above remains
  // the synchronous wrapper (load-path callers keep their ordering).
  std::shared_ptr<OWzx::ArrangeJob> prepareArrangeJob(float spacing, bool allowRotation,
                                                      bool alignY, const QString &printableArea,
                                                      const QVariantMap &wipeTowerContext,
                                                      int onlyPlateIndex = -1);
  std::shared_ptr<OWzx::ArrangeJob> prepareFillBedJob(int objectIndex, float spacing,
                                                      bool allowRotation,
                                                      const QString &printableArea,
                                                      const QVariantMap &wipeTowerContext,
                                                      bool fillWithObjects = false);
  OWzx::ArrangeApplyResult applyArrangeJob(const std::shared_ptr<OWzx::ArrangeJob> &job,
                                           const OWzx::ArrangeOutcome &outcome);
  /// The FillBed apply step (PlateFillBedService.cpp): materializes the
  /// packed outcome as added instances (fillWithObjects=false, upstream
  /// FillBedJob(true)) or NEW distinct objects (true, FillBedJob(false)).
  OWzx::ArrangeApplyResult applyFillBedArrangeJob(
      const std::shared_ptr<OWzx::ArrangeJob> &job, const OWzx::ArrangeOutcome &outcome);  /// WIPE-TOWER-BEDTEMP-GATE test seam: the per-plate "does this plate need
  /// the wipe-tower arrange obstacle" decision over the same context map
  /// arrangeObjects consumes. Truth-table unit tests exercise the gate
  /// (enable gate, seq print, smooth timelapse, multi-extruder object,
  /// allow_multi with bed-temp grouping) without running a real arrange.
  Q_INVOKABLE bool arrangeWipeTowerNeededForPlate(int plateIndex,
                                                  const QVariantMap &wipeTowerContext) const;
  /// 切割对象（对齐上游 GLGizmoCut::perform_cut → cut_mesh）
  /// axis: 0=X, 1=Y, 2=Z; position: 切割平面位置(mm); keepMode: 0=all, 1=upper, 2=lower
  /// Returns the index of the new object created (≥0 on success, -1 on failure)
  /// RG-R4-02 (F8-e): placeOnCut rests each kept part's cut face on the cut
  /// plane (engine PlaceOnCutUpper/Lower), cutAsParts keeps the results as
  /// volumes of ONE object (engine KeepAsParts). Defaults keep the legacy
  /// call sites intact.
  Q_INVOKABLE int cutObject(int objectIndex, int axis, double position, int keepMode,
                            bool placeOnCut = false, bool cutAsParts = false);
  /// 5.2 batch B2: per-half After-cut flags (upstream GLGizmoCut.cpp
  /// :3604-3611 PlaceOnCutUpper/Lower + FlipUpper/Lower, each gated by its
  /// kept half and cleared in parts mode). The legacy cutObject/cutObjectWithRotation
  /// signatures delegate here with the single placeOnCut flag applied to both
  /// kept halves, keeping every programmatic/AI/test caller source-compatible.
  int cutObjectPerHalf(int objectIndex, int axis, double position, int keepMode,
                       bool placeUpper, bool placeLower,
                       bool flipUpper, bool flipLower, bool cutAsParts,
                       bool flipPlane = false);
  /// 榫卯切割（对齐上游 GLGizmoCut::perform_cut → Cut::perform_with_groove）
  /// axis: 0=X, 1=Y, 2=Z; position: 切割平面位置(mm); keepMode: 0=all, 1=upper, 2=lower
  /// grooveDepth/width/flapsAngle/angle: 榫卯参数（对齐上游 Cut::Groove，弧度）
  /// 5.2 batch B3: grooveCount/grooveGap spread multiple slots symmetrically
  /// around the plane (CutUtils.cpp offset_x math; gap ignored at count == 1);
  /// the trailing per-half flags ride the shared attribute construction.
  /// flipPlane rides the upstream plane flip (GLGizmoCut.cpp:2602-2605
  /// m_rotation_m *= rotation_transform(PI·UnitX)): the plane position is
  /// invariant, the plane frame turns over local X, upper/lower swap.
  /// Returns the index of the new object created (≥0 on success, -1 on failure)
  Q_INVOKABLE int cutObjectWithGroove(int objectIndex, int axis, double position, int keepMode,
                                       float grooveDepth, float grooveWidth, float grooveFlapsAngle, float grooveAngle,
                                       int grooveCount = 1, float grooveGap = 0.0f,
                                       bool placeUpper = false, bool placeLower = false,
                                       bool flipUpper = false, bool flipLower = false,
                                       bool flipPlane = false);
  /// Upstream GLGizmoCut3D::has_valid_groove (GLGizmoCut.cpp:3448-3472) as
  /// a service-level gate: the numeric flaps-width fit (CutGrooveProfile)
  /// plus the real geometry probe -- every groove profile segment must
  /// reach the cut model through an (upstream intersects_line equivalent)
  /// line/mesh intersection against a non-modifier volume. Same input set
  /// and clamps as cutObjectWithGroove so the gate and the execution can
  /// never disagree on plane or profile.
  Q_INVOKABLE bool hasValidGroove(int objectIndex, int axis, double position,
                                  float grooveDepth, float grooveWidth,
                                  float grooveFlapsAngle, float grooveAngle,
                                  int grooveCount = 1, float grooveGap = 0.0f) const;
  /// ── v5.13 gap-closure: discrete cut connector pins (upstream GLGizmoCut3D
  /// connector system) ──
  /// 连接器存在 ModelObject::cut_connectors（mesh-local pos + 轴向旋转）。
  /// applyCutConnectorsInModel 把它们物化为 NEGATIVE_VOLUME（cut_info 置位），
  /// cutObjectWithConnectors 走 Cut::perform_with_plane（内部
  /// process_connector_cut 消费连接器，在两半生成孔/凸台）。
  Q_INVOKABLE int objectCutConnectorCount(int objectIndex) const;
  /// 每个 connector 是 QVariantMap{px,py,pz, radius,height, nx,ny,nz}（mesh-local
  /// 位置 + 半径/高度 + 轴向单位向量，供标记渲染重建）。
  Q_INVOKABLE QVariantList objectCutConnectors(int objectIndex) const;
  /// 追加一个连接器。px/py/pz 是 mesh-local 位置；radius/height 单位 mm；
  /// type 0=Plug 1=Dowel；style 0=Prism 1=Frustum；shape 0=Triangle 1=Square
  /// 2=Hexagon 3=Circle；axis 是切割轴（0=X 1=Y 2=Z），连接器 Z 轴对齐该轴。
  Q_INVOKABLE bool addCutConnector(int objectIndex, double px, double py, double pz,
                                   float radius, float height,
                                   int type, int style, int shape, int axis);
  Q_INVOKABLE bool clearCutConnectors(int objectIndex);
  /// 5.2 batch B4 (upstream GLGizmoCut.cpp:3910-3931 delete_selected_connectors):
  /// removes the listed pin indices (invalid entries skipped, duplicates
  /// ignored, indices erased in descending order so earlier indices stay
  /// valid). Returns true when at least one pin was removed.
  bool removeCutConnectors(int objectIndex, const QList<int> &connectorIndices);
  /// 5.2 batch B4 (upstream GLGizmoCut.cpp:2413-2501 apply_selected_connectors):
  /// applies ONLY the patch fields set on `patch` to ONLY the listed pin
  /// indices. type 0=Plug 1=Dowel 2=Snap; style 0=Prism 1=Frustum;
  /// shape 0=Triangle 1=Square 2=Hexagon 3=Circle; radius/height in mm;
  /// zAngle in degrees. Returns true when at least one pin changed.
  bool updateCutConnectors(int objectIndex, const QList<int> &connectorIndices,
                           const OWzx::CutConnectorPatch &patch);
  /// Upstream apply_cut_connectors port plus the apply_connectors_in_model
  /// pre-processing (GLGizmoCut.cpp:3479-3501): pins are re-oriented onto the
  /// cut plane (planeRotation), Dowel+Prism doubles the height and counts
  /// into dowelsCount, other types shift half a height along the plane
  /// normal. Materializes the pins as cut_info negative volumes; returns the
  /// materialized count (0 = no connectors / failure).
  int applyCutConnectorsInModel(int objectIndex, const Slic3r::Transform3d &planeRotation,
                                int &dowelsCount);
  /// 走 Cut::perform_with_plane 的平面切（与 cutObject 的裸 cut_mesh 不同，
  /// 该路径消费连接器体积）。keepPaint rides the engine KeepPaint attribute
  /// (upstream reads the keep_painting preference, GLGizmoCut.cpp:3591).
  /// Returns the new object index (>=0 on success).
  Q_INVOKABLE int cutObjectWithConnectors(int objectIndex, int axis, double position,
                                          int keepMode, bool keepPaint = false,
                                          bool flipPlane = false);
  /// Phase 240 (GIZ-04): plane cut with an interactively rotated cut plane
  /// (upstream GLGizmoCut3D get_cut_matrix, GLGizmoCut.cpp:3234-3253: the
  /// matrix is translation(cut_center_offset) * m_rotation_m). rotX/rotY/
  /// rotZ are Euler XYZ degrees tilting the plane normal around the world
  /// axes on top of the base axis alignment; 0/0/0 reproduces the plain
  /// axis-aligned plane. Returns the new object index (>=0 on success).
  Q_INVOKABLE int cutObjectWithRotation(int objectIndex, int axis, double position,
                                        float rotX, float rotY, float rotZ,
                                        int keepMode,
                                        bool placeOnCut = false, bool cutAsParts = false);
  /// 5.2 batch B2: per-half flags implementation behind cutObjectPerHalf /
  /// the legacy cutObjectWithRotation (see the cutObjectPerHalf comment).
  int cutObjectWithRotationPerHalf(int objectIndex, int axis, double position,
                                   float rotX, float rotY, float rotZ,
                                   int keepMode,
                                   bool placeUpper, bool placeLower,
                                   bool flipUpper, bool flipLower, bool cutAsParts,
                                   bool flipPlane = false);
  /// 5.2 batch B6 (upstream GLGizmoCut.cpp:2601-2627 process_contours planar
  /// branch + PartSelection ctor): build the contour part classification for
  /// the cut plane (axis/position/Euler tilt degrees + upstream plane flip)
  /// over the object. The frame composition matches cutObjectWithRotationPerHalf
  /// byte for byte. Returns false (and resets `out`) on an invalid target /
  /// engine failure.
  bool buildCutContourSelection(int objectIndex, int axis, double position,
                                float rotX, float rotY, float rotZ,
                                OWzx::CutContourSelection &out,
                                bool flipPlane = false) const;
  /// 5.2 batch B6 (upstream GLGizmoCut.cpp:3579-3637 perform_cut contour
  /// branch): Cut::perform_by_contour over the built selection. Placed pins
  /// are copied onto the contour source (:3600-3601), materialized there and
  /// force keep-both + CreateDowels. Results replace the original object via
  /// the shared cut-result path; returns the first new object index.
  int cutObjectByContour(int objectIndex, int axis, double position,
                         float rotX, float rotY, float rotZ,
                         int keepMode,
                         bool placeUpper, bool placeLower,
                         bool flipUpper, bool flipLower,
                         bool cutAsParts,
                         const OWzx::CutContourSelection &selection,
                         bool keepPaint = false, bool flipPlane = false);
  /// 镜像对象（对齐上游 ModelInstance::set_mirror）
  Q_INVOKABLE bool mirrorObject(int objectIndex, int axis);
  /// 布尔运算（对齐上游 GLGizmoMeshBoolean 的体积级操作）：operation
  /// 0=union(A+B), 1=difference(A-B), 2=intersection(A∩B)。只替换 srcVolume，
  /// 保留源对象其他体积与全部实例；结果帧为源体积本地帧（pin m_src.trafo =
  /// volume get_matrix()，不含实例变换）。deleteToolVolume 时删除工具体积
  /// （工具对象体积清空时整对象删除）；并集由调用方强制删除工具输入。
  Q_INVOKABLE bool meshBooleanVolumes(int srcObjectIndex, int srcVolumeIndex,
                                      int toolObjectIndex, int toolVolumeIndex,
                                      int operation, bool deleteToolVolume,
                                      bool keepPainting = false);
  /// X3: part-menu "Mesh boolean" backend (对齐上游 ObjectList::boolean,
  /// GUI_ObjectList.cpp:3294-3363) — combines ALL volumes of ONE object into
  /// a single mesh via the real CSG union (Plater::combine_mesh_fff,
  /// Plater.cpp:18461-18543: mcut over the csgmesh, positive/negative parts,
  /// soup-merge fallback), creates a NEW single-part object carrying the old
  /// object's name + config (ensure_on_bed + center_around_origin), and
  /// replaces the old object (removed; result appended at the model tail like
  /// upstream add_object_to_list). Returns the new object index (>=0) or -1.
  Q_INVOKABLE int booleanCombineObjectVolumes(int objectIndex);
  /// X3: upstream can_mesh_boolean gate (GUI_ObjectList.cpp:3595-3603) — the
  /// object is multi-volume, or a single volume that is splittable.
  bool canMeshBoolean(int objectIndex) const;
  /// 钻孔操作（对齐上游 GLGizmoDrill → sla::hollow_mesh_and_drill / MeshBoolean::cgal::minus）
  /// shape: 0=Circle(cylinder), 1=Triangle(triPrism), 2=Square(cube)
  /// direction: 0=Normal(top-down), 1=Bottom-up, 2=Both
  /// Simplified: drills from top of bounding box along -Z at object center
  Q_INVOKABLE bool drillObject(int objectIndex, float radius, float depth, int shape, int direction, bool oneLayerOnly);
  /// v5.11 gap-closure: rectangular array (对齐上游 instance-array). Generates
  /// rows*cols instances of the object on a grid with the given X/Y spacing
  /// (mm). Each instance gets a grid-offset translation. Emits projectChanged.
  Q_INVOKABLE bool arrayObject(int objectIndex, int rows, int cols, float spacingX, float spacingY);
  /// 从真实模型同步变换到 Mock 数组（orient/split/arrange/cut 等 API 变更模型后调用）
  void syncTransformsFromModel();
  /// S5 (audit 2026-10-10 ch.4): the ONE writer for the per-object metadata
  /// mirrors (objectNames_ / objectModuleNames_ / objectPrintableStates_ /
  /// objectVisibleStates_ / objectPositions_ / objectRotations_ /
  /// objectScales_). Rebuilds all seven from the real Slic3r::Model and
  /// updates modelCount_. Replaces the 11 copy-pasted ~30-line rebuild
  /// blocks that had drifted (English vs translated fallback names, a
  /// printable default of false, and a +off.y GL.z position mapping where
  /// the loader and the objectPosition/objectRotation/objectScale accessors
  /// use the AXES-ROT mapping GL.z=-slic3r.y). Without a model (non-lib
  /// build / model_==nullptr) this clears the mirrors and zeroes
  /// modelCount_.
  void syncObjectMetadataMirrors();
  /// S5: clear the per-object metadata mirrors WITHOUT rebuilding. Used by
  /// the failed/aborted load delivery paths: a failed load must leave an
  /// EMPTY workspace even when model_ still holds the previous project's
  /// objects (rebuilding from it would resurrect stale entries). Also
  /// zeroes modelCount_ so the seven mirrors and the count stay consistent.
  void clearObjectMetadataMirrors();

  /// ── Mesh snapshot for undo/redo (used by BooleanCommand / DrillCommand) ──
  /// Serializes the first model_part volume mesh of the given object to a byte array.
  /// Returns empty QByteArray if the object does not exist or has no model_part volume.
  QByteArray captureObjectMeshSnapshot(int objectIndex) const;
  /// Restores the first model_part volume mesh of the given object from a previously captured snapshot.
  /// Returns true on success.
  bool restoreObjectMeshSnapshot(int objectIndex, const QByteArray &snapshot);

  // ── v5.16 UNDO-01/UNDO-05: 整对象快照（对齐上游 Plater::_take_snapshot 的
  // 全对象保真——Qt6 逐命令模式下用单对象 3MF 序列化保存网格/volumes/配置）──
  // 把指定对象深拷贝进单对象 Slic3r::Model（Model::add_object(const ModelObject&)
  // → ModelObject::new_clone，Model.cpp:435），经临时 3MF 文件（store_3mf，对齐
  // saveProjectAs 路径）序列化为 QByteArray。失败返回空。
  enum class SnapshotPurpose { Copy, Undo };
  QByteArray captureFullObjectSnapshot(int objectIndex, SnapshotPurpose purpose = SnapshotPurpose::Copy) const;
  // 把快照恢复为 model_ 的新对象：写临时文件 → Model::read_from_file → 把
  // objects[0] 移进 model_->objects（insertAt 合法则插入该索引，否则 append）。
  // 本 API 只负责网格+volumes+name/printable/visible/plate 归属；instance 变换由
  // 调用方通过 setObjectPosition/Rotation/Scale 负责。返回新索引，失败 -1。
  int restoreFullObjectSnapshot(const QByteArray &snapshot, int insertAt,
                                const QString &name, bool printable, bool visible,
                                int plateIndex);

  // Mesh replacement snapshots. Structural deletion uses VolumeRemoval.
  // 序列化指定 volume 的 its + 类型/耗材/4x4 变换矩阵（名字由调用方保存）。
  // 失败返回空。
  QByteArray captureVolumeMeshSnapshot(int objectIndex, int volumeIndex) const;
  // 在 objectIndex 的 volumeIndex 处用快照重建 volume（its+类型+变换+耗材恢复，
  // 名字用 volName）。失败返回 false。
  bool restoreVolumeSnapshot(int objectIndex, int volumeIndex,
                             const QByteArray &snapshot, const QString &volName,
                             int volType);
  bool replaceVolumeMeshSnapshot(int objectIndex, int volumeIndex,
                                 const QByteArray &snapshot,
                                 const QString &volName,
                                 const QVariantMap &textConfig = {});

  // ── v5.16 UNDO-03: whole plate-list snapshot (plate-op undo fidelity) ──
  // Upstream truth: every plate operation takes a whole-model snapshot
  // (PartPlate.cpp:7060 "add partplate", :13993 "lock partplate",
  // :14033 "move plate", :14074 "delete partplate"). Qt6 equivalent in the
  // per-command architecture: serialize the full PartPlateList state (plate
  // count, current index, per-plate name/locked/printable/bedType/
  // printSequence/spiralMode/first+other layer sequences/filament maps+mode/
  // instance membership + per-plate DynamicPrintConfig) into one QByteArray.
  // Structural scene edits may request full object blobs. Plate operations
  // keep only exact instance poses, plate identities and layer instructions.
  QByteArray capturePlateListSnapshot(bool deepObjects = false) const;
  /// Value-only snapshot input for the arrange worker (plate metadata +
  /// per-object transforms/ids from the mirrors); paired with
  /// serializeArrangeSnapshot on the worker.
  OWzx::ArrangeSnapshotInput captureArrangeSnapshotInput() const;
  /// Rebuilds the plate list from captured ArrangePlateMeta values (the
  /// lightweight arrange-undo restore; no mesh serialization involved).
  void restoreArrangePlateMetas(const QList<OWzx::ArrangePlateMeta> &plates, int currentPlateIndex);
  // Rebuilds the plate list to the snapshot state: objects not present in the
  // snapshot name list are removed (clone-plate undo deletes the copies),
  // missing deep-snapshot objects are re-inserted at their original indices
  // (delete-plate undo), then the plates/membership/current index are
  // restored. Returns false on parse failure (state untouched on failure).
  bool restorePlateListSnapshot(const QByteArray &snapshot);

  // ── v5.16 UNDO-04: FacetsAnnotation snapshot (paint-stroke undo) ──
  // Serializes the ModelVolume FacetsAnnotation of the given paint kind
  // (0=Support, 1=Seam, 2=Mmu, 4=TextureDisplacement) — the
  // TriangleSplittingData (triangles_to_split + bitstream + used_states,
  // TriangleSelector.hpp:253). textureSlot picks one of the 8 per-layer masks
  // for kind 4 (ignored by the other kinds).
  // Returns a header-only (still non-empty) buffer when the annotation holds
  // no paint; returns an empty QByteArray on invalid object/volume/kind
  // (capture failure — callers treat empty as "nothing to restore").
  QByteArray capturePaintSnapshot(int objectIndex, int volumeIndex, int kind,
                                  int textureSlot = 0) const;
  // Restores the annotation from a capturePaintSnapshot buffer: a
  // TriangleSelector is rebuilt over the volume mesh, the data is
  // deserialized into it (TriangleSelector::deserialize, upstream 3MF paint
  // load path) and written back through FacetsAnnotation::set (touch ->
  // re-slice). Empty paint data round-trips to a pristine annotation the
  // same way. Mirrors upstream GLGizmoPainterBase undo semantics.
  bool restorePaintSnapshot(int objectIndex, int volumeIndex, int kind,
                            const QByteArray &snapshot, int textureSlot = 0);
  // Mirror the (just restored) FacetsAnnotation into an existing
  // TriangleSelector so the PaintEngine cache stays in sync after undo/redo
  // (the cache does NOT auto-reload from the ModelVolume).
  bool deserializePaintIntoSelector(int objectIndex, int volumeIndex,
                                    PaintKind kind,
                                    Slic3r::TriangleSelector &selector,
                                    int textureSlot = 0) const;
  bool hasPaintOnModelVolume(int objectIndex, int volumeIndex,
                             PaintKind kind, int textureSlot = 0) const;

  /// ── Layer range support (对齐上游 ModelObject::layer_config_ranges) ──
  /// Get layer ranges for an object
  QList<ObjectLayerRange> objectLayerRanges(int objectIndex) const;
  /// Add a new layer range to an object
  Q_INVOKABLE bool addObjectLayerRange(int objectIndex, double minZ, double maxZ);
  /// Remove a layer range by index
  Q_INVOKABLE bool removeObjectLayerRange(int objectIndex, int rangeIndex);
  /// Set an override value for a specific layer range
  Q_INVOKABLE bool setLayerRangeValue(int objectIndex, int rangeIndex, const QString &key, const QVariant &value);
  /// Get override value for a specific layer range
  QVariant layerRangeValue(int objectIndex, int rangeIndex, const QString &key, const QVariant &fallback = QVariant()) const;
  struct LayerRangeSnapshot;
  std::shared_ptr<LayerRangeSnapshot> snapshotLayerRanges(int objectIndex) const;
  bool swapLayerRanges(int objectIndex, LayerRangeSnapshot &snapshot);
  bool editObjectLayerRange(int objectIndex, int rangeIndex, double minZ, double maxZ);
  bool insertObjectLayerRange(int objectIndex, double minZ, double maxZ,
                              const QVariant &height, const QVariant &presetHeight);
  QVariantList layerRangeBounds(int objectIndex) const;

  Q_INVOKABLE bool deleteObject(int index);

  /**
   * 提取所有三角面顶点为紧凑 float 数组 (x,y,z per vertex, 3 verts per face)。
   * 坐标系转换：libslic3r Z-up → GL Y-up：GL(x,z,y)
   * S3 (2026-10-14): bakes VOLUME-LOCAL geometry only (magic 'MDS2' blob) --
   * instance transforms ride meshBatchInstanceTransforms; the retired
   * world-bake (instMat*volMat per triangle, parity-retired) no longer
   * exists. Topology cadence: the blob is transform-free, so
   * refreshMeshCacheAndFitHint is topology-only by contract.
   */
  QByteArray meshData() const;
  // Builds an immutable SceneSnapshot backed by m_meshBufferPool. Unchanged
  // volumes and multi-instance duplicates share the same std::shared_ptr<const MeshChunk>
  // with O(1) refcount copies and zero MDS3 serialization.
  std::shared_ptr<OWzx::SceneSnapshot> buildSceneSnapshot() const;
  const OWzx::MeshBufferPool &meshBufferPool() const { return m_meshBufferPool; }
  QList<int> meshBatchSourceObjectIndices() const;
  QList<int> meshBatchVolumeIndices() const;
  QList<int> meshBatchInstanceIndices() const;
  // S3 (2026-10-14): per-batch instance->world transform channel, the
  // decomposed-mesh counterpart of meshData(). One entry per mesh batch, in
  // exactly the batch order meshData() emits (collectMeshBatchIdentities
  // walk: object -> instance -> volume), so batch i of the blob pairs with
  // entry i of this list. Each matrix is the FULL GL-frame instance transform
  // T(plateShift) * A * instanceMatrix * A^-1 -- A is the slic3r->GL AXES-ROT
  // (GL.x=x, GL.y=z, GL.z=-y), the conjugation carries rotation/scale AND the
  // instance mirror (det<0 flips triangle winding, consumed by the scene
  // compose), and plateShift is the production-time plate-normalization
  // shift frozen by the last meshData() call. The blob bakes ONLY volume-local
  // geometry (volMat, no instMat, no plate shift), so its bytes never change
  // under pure instance-transform edits and this channel is the single thing
  // that moves -- transform changes ride this list instead of re-running
  // refreshMeshCacheAndFitHint (S3: change-driven instead of whitelist
  // enumeration; S1's transformChanged will own the NOTIFY re-point).
  QList<QMatrix4x4> meshBatchInstanceTransforms(bool assembly = false,
                                               float explosionRatio = 1.0f) const;
  // S3 (2026-10-14): single-walk snapshot of ALL per-batch render tables
  // (the six meshBatch* lists in blob batch order + the instance transform
  // channel). The old contract ran one full model walk PER GETTER -- a mesh
  // refresh walked the scene six times; refreshMeshCacheAndFitHint now takes
  // ONE snapshot. The individual getters remain for ad-hoc reads (each still
  // walks on demand).
  struct MeshBatchRenderTables
  {
    QList<int> sourceObjectIndices;
    QList<int> volumeIndices;
    QList<int> instanceIndices;
    QList<int> volumeTypes;
    QList<int> extruderIds;
    QList<int> printableFlags;
    QList<QMatrix4x4> instanceTransforms;
  };
  MeshBatchRenderTables meshBatchRenderTables() const;
  // P15.1/15.2 (COLOR): per-batch render-channel metadata paralleling
  // meshBatchSourceObjectIndices. volumeType = ProjectVolumeType int,
  // extruderId = upstream ModelVolume::extruder_id() (1-based),
  // printableFlags = ModelInstance::printable.
  QList<int> meshBatchVolumeTypes() const;
  QList<int> meshBatchExtruderIds() const;
  QList<int> meshBatchPrintableFlags() const;

  bool setObjectInstanceCount(int objectIndex, int count);
  bool exportObjects(const QList<int> &objectIndices,
                     const QString &outputPath,
                     bool separateFiles,
                     bool drcFormat);
  /// Import model files into one explicit plate without changing other plates.
  bool addFilesToPlate(int plateIndex, const QStringList &filePaths);
  /// AU-grouping: tolerant multi-file import with the upstream grouping
  /// decision applied (Plater::load_files ask_multi): asSingleMultipart
  /// merges all loaded objects via Model::convert_multipart_object;
  /// autoDrop drops each resulting instance to the bed (else authored Z is
  /// kept). Bad files are skipped and counted; returns false only when
  /// nothing importable remains.
  bool addFilesToPlateGrouped(int plateIndex, const QStringList &filePaths,
                              bool asSingleMultipart, bool autoDrop,
                              int *importedFileCount, int *skippedFileCount);
  /// FB-R7-01 (P0): append an already-parsed plain model's objects onto the
  /// current plate (centered on it, addFilesToPlate semantics) instead of
  /// replacing the whole project. Used by loadFile when the project already
  /// holds objects and the file carried no plate data.
  bool mergeImportedModelIntoCurrentPlate(Slic3r::Model *loadedModel);
  /// Import one upstream handy-model bundle from deployed resources/handy_models.
  bool addHandyModelToPlate(int plateIndex, const QString &modelId);
  bool replaceAllOnPlateWithFiles(int plateIndex, const QStringList &filePaths);

  /// Align the object with the build plate using ModelObject::ensure_on_bed.
  bool dropObjectToBed(int objectIndex);
  // nullopt is a one-shot manual drop, preserving each object's preference.
  bool applyObjectDrop(const QList<int> &indices, std::optional<bool> autoDrop,
                       QList<OWzx::ObjectDropState> &previous);
  bool exchangeObjectDrop(QList<OWzx::ObjectDropState> &state);
  // Object gizmos edit the first instance. A part edit affects every host.
  QList<double> gizmoStartBottoms(int objectIndex, bool part) const;
  // Move has no start-bottom test. For a part, return the displaced host
  // offsets so the volume edit and its landing can be undone together.
  QList<OWzx::ObjectDropState> settleGizmoDrag(int objectIndex, bool part,
                                   const QList<double> &startBottoms);
  /// Subdivide selected mesh volumes through upstream TriangleMeshDeal.
  bool subdivideObject(int objectIndex, int volumeIndex = -1);
  /// Convert an object's mesh units using upstream ModelObject::convert_units.
  bool convertObjectUnits(int objectIndex, int conversionType);

  /// 复制指定对象（对齐上游 Plater::clone_selection 行为）
  /// 返回新对象的索引，失败返回 -1
  Q_INVOKABLE int duplicateObject(int sourceIndex);
  /// 拆分指定对象（对齐上游 ModelObject::split）
  /// HAS_LIBSLIC3R: 调用真实 split API 返回新对象索引列表；Mock: 返回空列表
  Q_INVOKABLE QList<int> splitObject(int objectIndex);
  /// 修复网格（对齐上游 MeshRepairDialog / fix_mesh）
  void fixMeshForObject(int objectIndex);
  /// 修复网格并返回结果（对齐上游 MeshRepairDialog / fix_mesh）
  bool fixMesh(int objectIndex);
  /// 5.2 batch B5 (upstream GLGizmoCut.cpp:3639-3682 walks
  /// its_num_open_edges over the cut results): returns (objectIndex,
  /// volumeIndex) pairs whose volume mesh carries open edges
  /// (Slic3r::its_num_open_edges > 0, TriangleMesh.hpp:238). Only the listed
  /// object indices are inspected.
  QList<QPair<int, int>> findOpenEdgeVolumes(const QList<int> &objectIndices) const;
  // A single atomic operation. Invalid targets, engine failures and
  // residual defects leave the live project and slice caches untouched.
  bool applyMeshRepair(OWzx::MeshRepairTransaction &repair);
  bool repairObjectVolumesWithCgal(const QList<QPair<int, int>> &objectVolumePairs,
                                   bool keepPainting, QString *errorOut = nullptr);
  /// 从磁盘重新加载对象源文件（对齐上游 Plater::reload_from_disk）
  bool reloadFromDisk(int objectIndex);
  /// 用 STL 文件替换指定 volume 的网格（对齐上游 GUI_ObjectList::load_subobject）
  bool replaceVolume(int objectIndex, int volumeIndex, const QString &stlPath);
  bool splitVolumeIntoParts(int objectIndex, int volumeIndex);
  /// 合并多个对象为一个多部件对象（对齐上游 GUI_ObjectList::assemble）
  bool assembleObjects(const QList<int> &objIndices);
  /// P16.1: assemble variant returning the merged object's index (-1 on
  /// failure) so the caller can select the new "Assembly" object like the
  /// upstream add_object_to_list + select_item tail (GUI_ObjectList.cpp:2786-2788).
  int assembleObjectsReturningIndex(const QList<int> &objIndices);
  /// P16.2: merge all parts of one object into a single mesh volume
  /// (对齐上游 ObjectList::merge(false) -> ModelObject::merge, Model.cpp:2010-2028;
  /// per-part configs are dropped by the upstream merge itself).
  bool mergeObjectVolumes(int objectIndex);
  /// 将指定实例复制为独立对象（对齐上游 GUI_ObjectList::instance_to_object）
  bool duplicateInstanceAsObject(int objectIndex, int instanceIndex);
  /// 创建原始几何体到当前平板（对齐上游 create_mesh + add_volume）
  /// type: 0=Cube, 1=Sphere, 2=Cylinder, 3=Cone, 4=TruncatedCone, 5=Torus, 6=Disc
  /// size carries the size dialog's per-type dimensions ({} -> the built-in
  /// 20 mm reference defaults); the current-plate center placement is kept.
  Q_INVOKABLE int addPrimitiveToPlate(int type, const std::vector<double> &size = {});
  /// Upstream emboss create with nothing selected (GLGizmoEmboss::
  /// create_volume(INVALID) -> start_create_object_job): a new object named
  /// after the text, holding one text volume, on the current plate's
  /// centre. Returns the new object index or -1 (lastError).
  int addTextObjectToPlate(const QString &text);
  /// 重命名对象（对齐上游 Plater::rename_object）
  Q_INVOKABLE bool renameObject(int index, const QString &newName);
  /// 移动对象位置（对齐上游 GUI_ObjectList 拖拽重排序）
  Q_INVOKABLE bool moveObject(int fromIndex, int toIndex);

  // ── X6 补全（2026-11-11）：体（volume）行服务面 ─────────────────────────
  // 上游 GUI_ObjectList 体拖拽规则（:1845-2054）：仅 MODEL_PART 可移动；
  // SUPPORT_BLOCKER 及以上类型不可移动（:1952-1953）；对象只有一个
  // MODEL_PART 时该 part 不可移动（首 part 承载对象变换）。
  /// 体拖拽重排（对齐上游 OnDrop 同对象内逐对 swap）。fromIndex/toIndex 是
  /// 对象内的体序号。违反类型约束返回 false（lastError_ 携带原因）。
  Q_INVOKABLE bool moveVolume(int objectIndex, int fromIndex, int toIndex);
  /// 体列表内重命名（对齐上游 update_name_in_model :1196）。空名拒绝；
  /// 非法文件名字符拒绝（has_illegal_filename_characters 等价）。
  Q_INVOKABLE bool renameVolume(int objectIndex, int volumeIndex,
                                const QString &newName);

  /// 平板设置（对齐上游 PlateSettingsDialog）
  Q_INVOKABLE int plateBedType(int plateIndex) const;
  Q_INVOKABLE bool setPlateBedType(int plateIndex, int bedType);
  /// v5.16 (PLATE-01/02/03): read a plate-config key back (int / bool /
  /// ints-as-QVariantList). Proves the UI settings landed in the
  /// DynamicPrintConfig that SliceService merges.
  Q_INVOKABLE QVariant plateConfigValue(int plateIndex, const QString &key) const;
  Q_INVOKABLE int platePrintSequence(int plateIndex) const;
  Q_INVOKABLE bool setPlatePrintSequence(int plateIndex, int seq);
  Q_INVOKABLE int plateSpiralMode(int plateIndex) const;
  Q_INVOKABLE bool setPlateSpiralMode(int plateIndex, int mode);
  /// 首层耗材顺序（对齐上游 first_layer_print_sequence）
  Q_INVOKABLE int plateFirstLayerSeqChoice(int plateIndex) const;
  Q_INVOKABLE bool setPlateFirstLayerSeqChoice(int plateIndex, int choice);
  Q_INVOKABLE QVariantList plateFirstLayerSeqOrder(int plateIndex) const;
  Q_INVOKABLE bool setPlateFirstLayerSeqOrder(int plateIndex, const QVariantList &order);
  /// 其他层耗材顺序（对齐上游 other_layers_print_sequence）
  Q_INVOKABLE int plateOtherLayersSeqChoice(int plateIndex) const;
  Q_INVOKABLE bool setPlateOtherLayersSeqChoice(int plateIndex, int choice);
  /// 其他层序列条目数
  Q_INVOKABLE int plateOtherLayersSeqCount(int plateIndex) const;
  /// 获取指定条目的 begin_layer
  Q_INVOKABLE int plateOtherLayersSeqBegin(int plateIndex, int entryIndex) const;
  /// 获取指定条目的 end_layer
  Q_INVOKABLE int plateOtherLayersSeqEnd(int plateIndex, int entryIndex) const;
  /// 获取指定条目的耗材顺序
  Q_INVOKABLE QVariantList plateOtherLayersSeqOrder(int plateIndex, int entryIndex) const;
  /// 添加其他层序列条目
  Q_INVOKABLE bool addPlateOtherLayersSeqEntry(int plateIndex, int beginLayer, int endLayer);
  /// 删除其他层序列条目
  Q_INVOKABLE bool removePlateOtherLayersSeqEntry(int plateIndex, int entryIndex);
  /// 修改其他层序列条目的层范围
  Q_INVOKABLE bool setPlateOtherLayersSeqRange(int plateIndex, int entryIndex, int beginLayer, int endLayer);
  /// 修改其他层序列条目的耗材顺序
  Q_INVOKABLE bool setPlateOtherLayersSeqOrder(int plateIndex, int entryIndex, const QVariantList &order);
  /// 获取当前平板使用的耗材数（Mock 模式基于对象数推断）
  Q_INVOKABLE int plateExtruderCount(int plateIndex) const;
  // Phase 98 (THUMBVERIFY-01): real persisted-thumbnail accessor for the UI
  // plate-card fallback. Returns the cached PartPlate::thumbnail() as base64
  // PNG (empty when no thumbnail is cached -- never fabricates a placeholder).
  // Replaces the removed mock QPainter fallback so non-current plates display
  // their saved/reloaded thumbnail instead of a fake.
  Q_INVOKABLE QString plateThumbnailBase64(int plateIndex) const;
  /// Batch 4A (gcode thumbnails): the cached PartPlate::thumbnail() QImage
  /// (implicit-share copy; null when never captured). Captured on the GUI
  /// thread at slice-job build time so the slice worker can satisfy the
  /// engine's ThumbnailsGeneratorCallback from the existing render.
  QImage plateThumbnailImage(int plateIndex) const;
  /// Phase 156 (CLOS-03): runtime thumbnail WRITE path. Decodes the base64
  /// PNG (with or without the `data:image/png;base64,` prefix) into a QImage
  /// and routes it into PartPlate::setThumbnail for the given plate. This is
  /// the missing piece that lets non-current plates show real thumbnails
  /// captured in-session (Phase 151 shipped the read accessor + 3MF save/load
  /// round-trip only). Returns true on successful decode + store.
  Q_INVOKABLE bool setPlateThumbnailFromBase64(int plateIndex, const QString &base64);
  /// G-04: picking variant cache (per-object flat colors); written by the
  /// picking thumbnail capture and consumed by storeProject3mf's pick family.
  Q_INVOKABLE bool setPlatePickThumbnailFromBase64(int plateIndex, const QString &base64);

  /// 添加新对象到当前平板（对齐上游 Plater 粘贴剪贴板行为）
  /// 返回新对象的索引，失败返回 -1
  Q_INVOKABLE int addObject(const QString &name);

  /// 获取/设置对象变换（对齐上游 ModelObject::get_transformation / set_transformation）
  QVector3D objectPosition(int index) const;
  QVector3D objectRotation(int index) const;  // degrees
  QVector3D objectScale(int index) const;
  bool setObjectPosition(int index, float x, float y, float z);
  bool setObjectRotation(int index, float x, float y, float z);
  bool setObjectScale(int index, float x, float y, float z);
  bool setObjectScaleUniform(int index, float s);

  // ── PER-INSTANCE-SEL (upstream Selection carries (object, instance) pairs):
  // per-instance transform accessors. instanceIndex < 0 or out of range
  // resolves to instance 0, so every legacy call site keeps its exact
  // first-instance-proxy behavior through these twins (objectPosition IS
  // objectInstancePosition(obj, 0)). Instance 0 writes still sync the
  // objectPositions_ mock mirror via setObjectPosition, so the mock-store
  // dual-path convention is preserved; instance rows > 0 write the live
  // ModelInstance only (the mock store carries no per-instance geometry).
  QVector3D objectInstancePosition(int objectIndex, int instanceIndex = 0) const;
  QVector3D objectInstanceRotation(int objectIndex, int instanceIndex = 0) const;  // degrees
  QVector3D objectInstanceScale(int objectIndex, int instanceIndex = 0) const;
  bool setObjectInstancePosition(int objectIndex, int instanceIndex, float x, float y, float z);
  bool setObjectInstanceRotation(int objectIndex, int instanceIndex, float x, float y, float z);
  bool setObjectInstanceScale(int objectIndex, int instanceIndex, float x, float y, float z);

  // P15.11 (SIDEBAR-LOCAL-AXES): Euler XYZ degrees (slic3r frame, radians
  // under the hood) backing the sidebar transform-hint orientation. Upstream
  // orients the hint arrows on the selected object's local axes via the
  // first selected volume's instance rotation matrix, composed with the
  // volume rotation for a single-volume selection (Selection.cpp:2003-2020).
  // Both accessors follow the objectRotation() convention: first instance,
  // degrees out, no GL axis swap (the renderer owns the frame conversion).
  QVector3D objectInstanceRotationDegrees(int objectIndex) const;
  /// Combined instance * volume rotation for a selected volume; falls back
  /// to the instance rotation when the volume index does not resolve.
  QVector3D objectVolumeRotationDegrees(int objectIndex, int volumeIndex) const;

  // Per-volume transform accessors (GL frame for position, slic3r deg for rotation).
  QVector3D volumePosition(int objectIndex, int volumeIndex) const;
  QVector3D volumeRotation(int objectIndex, int volumeIndex) const;
  QVector3D volumeScale(int objectIndex, int volumeIndex) const;
  bool setVolumePosition(int objectIndex, int volumeIndex, float x, float y, float z);
  bool setVolumeRotation(int objectIndex, int volumeIndex, float x, float y, float z);
  bool setVolumeScale(int objectIndex, int volumeIndex, float x, float y, float z);

  // Quaternion-extracted absolute Euler degrees matching upstream Transformation::get_rotation_by_quaternion.
  QVector3D objectRotationByQuaternion(int objectIndex) const;
  QVector3D volumeRotationByQuaternion(int objectIndex, int volumeIndex) const;

  // Bounding-box size (dx, dy, dz) in slic3r coordinates aligned to the given
  // reference system (0 = World, 1 = Object/Instance, 2 = Part/Local).
  // volumeIndex < 0 inspects the whole first instance; >= 0 inspects that volume.
  QVector3D boundingBoxSizeInCS(int objectIndex, int volumeIndex, int coordSystem, bool unscaled) const;
  QVector3D objectLocalBoundingBoxSize(int objectIndex) const;
  QVector3D volumeLocalBoundingBoxSize(int objectIndex, int volumeIndex) const;

  // Compose a delta Euler rotation (degrees) around the axes of coordSystem
  // (0 = World, 1 = Object/Instance, 2 = Part/Local) and return the new target
  // Euler XYZ degrees to store on the instance (volumeIndex < 0) or volume.
  // PER-INSTANCE-SEL: instanceIndex >= 0 composes against that instance row's
  // live rotation (upstream composes per selected instance); the default -1
  // keeps the first-instance-proxy base.
  QVector3D composeAxisRotation(int objectIndex, int volumeIndex,
                                float deltaDegX, float deltaDegY, float deltaDegZ,
                                int coordSystem, int instanceIndex = -1) const;
  // Convert a GL world-frame displacement into a parent-instance-local GL
  // displacement for moving a single ModelVolume interactively.
  QVector3D worldGlDeltaToVolumeGlDelta(int objectIndex, const QVector3D &glDelta) const;
  // Convert a slic3r-mm displacement expressed in coordSystem (0=World,
  // 1=Object/Instance, 2=Part/Local) into a GL world-frame displacement.
  QVector3D localDeltaToWorldGl(int objectIndex, int volumeIndex,
                                float dxMm, float dyMm, float dzMm,
                                int coordSystem) const;

  // The gizmo and history use the native matrix. Only the presentation
  // accessors below convert to GL space and degrees.
  std::optional<OWzx::AssemblyTransform> assemblyTransform(int index, int row) const;
  bool setAssemblyTransform(const OWzx::AssemblyTransform &pose);
  QVector3D assembleOffset(int index, int row = 0) const;
  QVector3D assembleRotation(int index, int row = 0) const;  // degrees
  QVector3D assembleScale(int index, int row = 0) const;
  bool setAssembleOffset(int index, float x, float y, float z, int row = 0);
  bool setAssembleRotation(int index, float x, float y, float z, int row = 0);  // degrees in
  bool setAssembleScale(int index, float x, float y, float z, int row = 0);
  bool isAssembleInitialized(int index, int row = 0) const;

  /// 清空当前项目（新建项目/重置场景）
  Q_INVOKABLE void clearProject();
  void setParametricCadPersistence(std::function<QByteArray()> serializer,
                                   std::function<void(const QByteArray &)> deserializer)
  {
    m_parametricCadSerializer = std::move(serializer);
    m_parametricCadDeserializer = std::move(deserializer);
  }
  /// Phase 237 (VIEW-06): world-space (GL coords: x=sx, y=sz, z=sy) union
  /// bounding box of the given objects across all their instances. Returns
  /// an empty map when libslic3r is unavailable or no object resolves.
  /// Backs scaleSelectionToFitBed (upstream Selection::get_bounding_box).
  QVariantMap selectionWorldBoundingBox(const QList<int> &objectIndices) const;
  /// GL-frame bbox (minX/minY/minZ..) for one instance / one volume (-1=all).
  QVariantMap instanceWorldBoundingBox(int objectIndex, int instanceIndex, int volumeIndex = -1) const;
  /// Engine-space (slic3r) bbox of one instance/volume in a composed frame:
  /// toFrame * instance * volume applied to cached convex-hull bounds (pin
  /// instance_box_in_frame/volume_box_in_frame). Returned as GL keys.
  QVariantMap instanceBoundingBoxInFrame(int objectIndex, int instanceIndex, int volumeIndex,
                                         const std::array<double, 16> &toFrameRowMajor) const;
  /// Instance rotation-only linear part (pin reset_scaling_factor) as
  /// row-major 3x3 in engine space.
  std::array<double, 9> instanceRotationBasis(int objectIndex, int instanceIndex) const;
  /// GL position of one instance (first-instance proxy via objectPosition).
  QVector3D instancePosition(int objectIndex, int instanceIndex) const;
  bool setInstancePosition(int objectIndex, int instanceIndex, float x, float y, float z);
  bool setObjectInstanceRotationAt(int objectIndex, int instanceIndex, float xDeg, float yDeg, float zDeg);
  /// Plate GL box (minX..maxZ) for align-to-plate targets.
  QVariantMap plateWorldBoundingBox(int plateIndex) const;
  bool objectAutoDrop(int objectIndex) const;
  bool objectIsCut(int objectIndex) const;
  /// Phase 237 (VIEW-06): export the current plate's sliced G-code plus the
  /// plate 3MF block into one zip named *.gcode.3mf (upstream
  /// Plater::export_gcode_3mf, Plater.cpp:11499-11573; the G-code entry
  /// name follows the upstream GCODE_FILE_FORMAT
  /// "Metadata/plate_%1%.gcode", bbs_3mf.hpp:22). gcodeSourcePath is the
  /// sliced .gcode file produced by SliceService. Returns false on any
  /// writer failure (lastError_ carries the reason).
  /// Batch 4A (slice_info): sliceInfoByPlate (SliceService::plateSliceInfos)
  /// feeds Metadata/slice_info.config; callers without a capture export the
  /// pre-existing shape (empty stats, no <filament/> rows).
  Q_INVOKABLE bool exportGcode3mf(int plateIndex, const QString &destPath,
                                  const QString &gcodeSourcePath,
                                  const QMap<int, OWzx::PlateSliceExportInfo> &sliceInfoByPlate = {});
  /// AU-gcode3mf: async sliced-file archive (upstream Plater::export_gcode_3mf
  /// with PLATE_ALL_IDX=-2 for all plates). plateIndex>=0 exports that plate;
  /// -2 exports every export-ready plate present in gcodeByPlate. The write
  /// runs on a worker from a GUI-thread snapshot (SkipModel archive: gcode +
  /// md5 entries, no mesh files); the engine writes dest+".tmp" and renames,
  /// so failures/cancel never corrupt an existing dest file. Completion
  /// arrives via gcode3mfExportFinished.
  Q_INVOKABLE bool exportGcode3mfAsync(int plateIndex, const QString &destPath,
                                       const QMap<int, QString> &gcodeByPlate,
                                       const QMap<int, OWzx::PlateSliceExportInfo> &sliceInfoByPlate = {});
  // Temporary slice inputs must survive edits and project changes during packing.
  bool exportGcode3mfAsync(int plateIndex, const QString &destPath,
                           const QMap<int, QString> &gcodeByPlate,
                           const QMap<int, OWzx::PlateSliceExportInfo> &sliceInfoByPlate,
                           std::vector<std::shared_ptr<const OWzx::SliceOutput>> outputs);
private:
  // Undo restores a fresh engine object. Its history follows the original
  // object while renderer, slice and async guards keep using the fresh ID.
  QHash<quint64, quint64> restoredObjectOrigins_;
  int indexOfUndoObject(quint64 stableId) const;
  bool importFilesToPlate(int plateIndex, const QStringList &filePaths, bool updateSource);
  bool loadImportModels(const QStringList &filePaths, bool failFast,
                        QList<Slic3r::Model> &outModels, QStringList &outLoadedPaths,
                        QStringList &outErrors, int &cancelledCount);
  bool appendImportedModels(int plateIndex, QList<Slic3r::Model> &importedModels,
                            const QString &firstLoadedPath, bool applyAutoDrop, bool autoDrop);
  bool prepareGcode3mfPayload(int plateIndex, const QMap<int, QString> &gcodeByPlate,
                              const QString &destPath,
                              const std::shared_ptr<std::atomic_bool> &cancel,
                              std::shared_ptr<OWzx::ProjectInternal::ProjectSavePayload> &outPayload, QString &error,
                              const QMap<int, OWzx::PlateSliceExportInfo> &sliceInfoByPlate = {});
public:
  Q_INVOKABLE void cancelGcode3mfExport();
  /// AU-gcode3mf follow-up: ordinary project 3MF pure export (upstream
  /// Plater::export_3mf_copy semantics: Silence|SplitModel|ShareMesh, no
  /// FullPathSources, no project bookkeeping — current path, dirty state
  /// and saved baseline are untouched). Async from a GUI snapshot;
  /// completion via project3mfExportFinished, cancellable.
  Q_INVOKABLE bool exportProject3mfCopyAsync(const QString &destPath);
  Q_INVOKABLE void cancelProject3mfExport();
  Q_INVOKABLE bool isExportingProject3mf() const { return m_exportingProject3mf; }
  Q_INVOKABLE bool isExportingGcode3mf() const { return m_exportingGcode3mf; }
  /// 加载项目元数据（对齐上游 Plater::load_project，Mock 模式从 JSON 恢复）
  Q_INVOKABLE bool loadProject(const QString &filePath);
  // Archive requests own their completion. Both callbacks run on the GUI
  // thread. A rejected dispatch does not install either callback.
  bool loadProjectGuarded(const QString &filePath, bool recovery,
                          std::function<bool()> canCommit, std::function<void(bool)> finished);
  /// 保存项目元数据（对齐上游 MainFrame::do_save / Plater::save_project）
  /// Mock 模式保存为 JSON；真实模式调用 3MF writer
  Q_INVOKABLE bool saveProject(const QString &filePath);
  bool exportProjectMetadata(const QString &filePath);

  /// 获取对象三角面数（HAS_LIBSLIC3R 真实统计）
  Q_INVOKABLE int objectTriangleCount(int objectIndex) const;
  /// 获取对象未修复的非流形边数（对齐上游 TriangleMeshStats::open_edges）
  Q_INVOKABLE int objectOpenEdges(int objectIndex) const;
  /// 获取对象已修复的错误总数（对齐上游 ModelObject::get_repaired_errors_count）
  Q_INVOKABLE int objectRepairedErrors(int objectIndex) const;
  /// 获取对象网格体积 mm^3（对齐上游 TriangleMeshStats::volume，考虑实例变换）
  Q_INVOKABLE float objectVolume(int objectIndex) const;

  // == Phase 112 (MEASURE-01): per-volume ITS accessor ========================
  // Returns the per-volume indexed_triangle_set (ITS) for the ModelVolume at
  // (objectIndex, volumeIndex), as a std::shared_ptr<const indexed_triangle_set>.
  //
  // This is the PUBLIC API that unblocks the cross-workstream dependencies:
  //   - Phase 113 (SceneRaycaster port, one raycaster per volume,
  //     SceneRaycaster.hpp:71-72 m_volumes).
  //   - Phase 114 (Measure::Measuring ctor, Measure.hpp:122
  //     `explicit Measuring(const indexed_triangle_set&)`).
  //   - AssembleViewDataPool ModelObjectsClipper (the reserved
  //     AssembleViewDataID::ModelObjectsClipper = 1 << 4 slot at
  //     AssembleViewDataPool.h:44).
  //
  // == OWNERSHIP CONTRACT (Pitfalls.md pitfall 6 / MI-02) =====================
  // The returned shared_ptr is a SHALLOW-SHARE aliasing pointer: it shares the
  // refcount of the ModelVolume's internal std::shared_ptr<const TriangleMesh>
  // (Model.hpp:856 mesh_ptr(), member m_mesh at Model.hpp:1040) and points at
  // &mesh.its (TriangleMesh.hpp:158 -- `its` is a public value member). Because
  // the refcount is shared, the TriangleMesh (and therefore the ITS) stays
  // alive for as long as ANY caller holds the returned shared_ptr -- even if the
  // ModelVolume itself is removed mid-use (deleteObject / cut / boolean / etc.
  // drop the ModelVolume, but the previous ITS shared_ptr remains valid until
  // the last holder releases it). This closes the use-after-free hazard at the
  // libslic3r->Qt boundary documented in pitfall 6 (the "detach-on-copy" and
  // "rebuild timing" lifetime bugs).
  //
  // == SHALLOW-SHARE DECISION (MI-03) =========================================
  // Shallow-share is SAFE here and is chosen over a copy:
  //   1. The ModelVolume already owns the TriangleMesh via a shared_ptr (NOT a
  //      raw owning pointer), so the ITS reference is stable for the
  //      TriangleMesh's lifetime, and the TriangleMesh is reference-counted.
  //   2. set_mesh / reset_mesh (Model.hpp:857-863) always construct a NEW
  //      shared_ptr (make_shared); they never mutate the existing TriangleMesh
  //      in place. A caller holding a prior ITS therefore never observes a
  //      torn-down or detached ITS -- the worst case is a STALE-but-valid ITS,
  //      which is exactly the contract Measure::Measuring needs (it indexes
  //      the mesh in its ctor and treats it as immutable thereafter).
  //   3. Qt implicit-sharing detach does NOT apply: TriangleMesh / ITS are
  //      plain libslic3r types (no QSharedData), and the shared_ptr<const ...>
  //      constness prevents writes from the Qt side.
  // The aliasing constructor (std::shared_ptr<const indexed_triangle_set>(
  // meshSharedPtr, &meshSharedPtr->its)) gives zero-copy shallow-share while
  // preserving the refcount tie to the TriangleMesh. This is the cleanest
  // approach.
  //
  // == CACHE DECISION (MI-04) =================================================
  // NO separate mesh cache is added on ProjectService. Rationale: the
  // ModelVolume's shared_ptr<const TriangleMesh> m_mesh IS the cache -- it is
  // the in-memory source of truth, it is already reference-counted, and
  // set_mesh/reset_mesh atomically swap it. A parallel cache keyed by
  // (objectIndex, volumeIndex) would (a) duplicate the libslic3r ownership
  // model, (b) require its own invalidation wiring on every model mutation
  // (load/cut/boolean/simplify/drill/orient/arrange), and (c) risk diverging
  // from the live mesh after a mutation if a cache-flush is missed. The
  // accessor reads the live m_mesh every call (O(1) pointer dereference), so
  // there is no construction cost to amortize. If a future phase proves that
  // hot-path callers (e.g. per-mouse-move raycast in Phase 113) need a stable
  // snapshot independent of mutations, they hold the returned shared_ptr for
  // the duration of their use -- that is the cache, and it is caller-owned.
  //
  // == DEFENSIVE NULL RETURN (MI-05) ==========================================
  // Returns nullptr for: no model loaded; objectIndex out of range; object
  // null; volumeIndex out of range; volume null; volume mesh empty. Callers
  // MUST null-check before dereferencing. No exceptions, no crashes.
  //
  // == SURFACE FEATURE BOUNDARY (MI-06 / pitfall 6, FUTURE Phase 113/114) =====
  // This accessor returns the ITS ONLY. It does NOT return libslic3r
  // SurfaceFeature instances. SurfaceFeature (Measure.hpp:27-99) carries raw
  // `void* volume` (Measure.hpp:95) and `std::vector<int>* plane_indices`
  // (Measure.hpp:96) that point at libslic3r-owned memory. These raw pointers
  // MUST NOT escape into Qt -- Phase 113 (raycaster) and Phase 114 (Measuring)
  // are responsible for scrubbing/repointing them to Qt-owned handles at the
  // boundary (e.g. cast a Qt volume index to void* for SurfaceFeature::volume,
  // never hand through a libslic3r ModelVolume*). This accessor flags that
  // boundary concern in its contract so the downstream phases cannot miss it.
  std::shared_ptr<const indexed_triangle_set> volumeMeshIts(int objectIndex, int volumeIndex) const;

  // == Phase 120 (PAINT-01): per-volume TriangleMesh accessor =================
  // Returns the per-volume TriangleMesh for the ModelVolume at (objectIndex,
  // volumeIndex), as a std::shared_ptr<const Slic3r::TriangleMesh>.
  //
  // TriangleSelector's ctor takes `const TriangleMesh&` (TriangleSelector.hpp:
  // 299) and stores it as a reference for its whole lifetime
  // (TriangleSelector.hpp:477 m_mesh). So the TriangleMesh MUST outlive every
  // TriangleSelector that references it. This accessor returns the SAME
  // shared_ptr<const TriangleMesh> ModelVolume already owns (mesh_ptr(),
  // Model.hpp:856 -- the aliasing target is the TriangleMesh itself, NOT its
  // `its` member like volumeMeshIts above). The shared_ptr refcount therefore
  // keeps the TriangleMesh alive as long as any PaintEngine selector holds it
  // -- even if the ModelVolume is deleted mid-use (load/cut/boolean/etc.
  // drop the volume, but the prior shared_ptr stays valid until released).
  //
  // Mirrors the volumeMeshIts ownership contract (MI-02/MI-03 shallow-share,
  // MI-04 no parallel cache, MI-05 defensive nullptr). The only difference is
  // the aliasing target: &mesh (this accessor) vs &mesh.its (volumeMeshIts).
  // Both share the SAME refcount on ModelVolume::m_mesh.
  //
  // Returns nullptr for: no model loaded; objectIndex/volumeIndex out of
  // range; volume null; mesh empty. Callers MUST null-check.
  std::shared_ptr<const Slic3r::TriangleMesh> volumeMeshTriangleMesh(int objectIndex, int volumeIndex) const;

signals:
  void activeFilamentColoursChanged();
  void projectChanged();
  void meshRepairCommitted(const QList<int> &plates);
  void plateDataLoaded(int plateCount);
  void plateSelectionChanged();
  void loadingChanged();
  void loadProgressChanged();
  void loadProgressUpdated(int progress, const QString &stageText);
  // Emitted synchronously at adoption, only for editor model imports.
  void importZeroVolumeObjectsRemoved(int count);
  void editorImportCommitting(bool replacesEmptyScene);
  void loadFinished(bool success, const QString &message);
  /// A successful document replacement (including an empty preset library).
  /// Adopt presets before the selection/config and terminal loadFinished.
  /// Plain model imports leave the active project's presets untouched.
  void projectPresetsLoaded();
  /// Owner-thread notification before a 3MF is snapshotted. A connected
  /// composition root refreshes the active overlay and project library.
  void projectPresetSnapshotRequested();
  /// Emitted when a 3MF project loads with embedded config (对齐上游 Plater::priv::load_config_file)
  void projectConfigLoaded(const QHash<QString, QVariant> &config);
  /// Phase 236 (DLG-03): fired with the loaded 3MF's generator version.
  void projectVersionInfoChanged();
  /// Phase 145 (EMB-03): async emboss result delivery. Fires on the GUI thread
  /// after addTextVolumeAsync's worker completes successfully. objectIndex is
  /// the target object; volumeName is the (possibly truncated) text label.
  void embossVolumeAdded(int objectIndex, const QString &volumeName);
  /// Phase 145 (EMB-03): async emboss failure delivery. Fires on the GUI thread
  /// after addTextVolumeAsync's worker fails (font load, empty shapes, mesh
  /// generation, or cancellation).
  void embossVolumeFailed(const QString &reason);
  /// PLATE-PRINT-LIFECYCLE (batch 2): fired by deletePlate after the plate
  /// left the list, carrying the removed plate's stable printIndex so stores
  /// keyed by that identity (SliceService persistent Print slots and
  /// per-plate results) release the entry immediately -- printIndex
  /// identities are never reused.
  void plateRemoved(int printIndex);
  /// U8: async project save settled (saveProjectAsync / saveProjectAsAsync).
  /// Emitted on the GUI thread with the terminal write outcome; error carries
  /// the human-readable failure reason (empty on success). Success has already
  /// applied the saveProject/saveProjectAs bookkeeping (sourceFilePath_ /
  /// currentProjectPath_ / projectName_) and emitted projectChanged.
  void saveFinished(bool success, const QString &filePath, const QString &error);
  void gcode3mfExportFinished(bool success, const QString &filePath, const QString &error);
  void project3mfExportFinished(bool success, const QString &filePath, const QString &error);
  void project3mfExportingChanged();
  void gcode3mfExportingChanged();
  /// U8: async auto-backup snapshot settled (writeProjectSnapshotAsync).
  /// Emitted on the GUI thread; error carries the failure reason (empty on
  /// success). Snapshot outcomes never touch project bookkeeping.
  void snapshotFinished(bool success, const QString &filePath, const QString &error);
  /// U8: saving_ toggled at dispatch and at GUI-thread delivery. BackendContext
  /// re-emits its stateChanged from this so the canSave gate stays fresh.
  void savingChanged();

private:
  friend class OWzx::PlateContents;
  friend class OWzx::VolumeRemoval;
  friend class ModelImportCommand;
  friend class AddVolumeCommand;
  bool takeAddedVolume(int objectIndex, int volumeIndex, std::shared_ptr<Slic3r::ModelVolume> &part);
  bool restoreAddedVolume(int objectIndex, int volumeIndex, std::shared_ptr<Slic3r::ModelVolume> &part);
  std::shared_ptr<const OWzx::ObjColor::Import> importedObjColors_;
  struct CalibrationImport {
    QString source;
    quint64 fingerprint;
  };
  bool loadFileImpl(const QString &filePath, bool prepareScene,
                    std::optional<CalibrationImport> calibration = std::nullopt);
  /// v2.4: 当前项目保存路径（saveProjectAs 后更新）
  QString currentProjectPath_;
  /// Phase 236 (DLG-03): generator version string parsed from the loaded
  /// 3MF's Application metadata (empty when the file carries none).
  QString m_projectVersionInfo;
  /// v5.16 (PSET2-06): preset-selection overlay applied into the stored
  /// project config by saveProjectAs (see setProjectConfigOverlay).
  QVariantMap m_projectConfigOverlay;
  /// Phase 144 (EMB-01/02): emboss font path + height/depth. Set by the
  /// viewmodel from EditorViewModel Q_PROPERTYs before addTextVolume runs.
  /// Empty path = fall back to a known system font. Defaults preserve the
  /// pre-Phase-144 behavior (10mm height, 2mm depth).
  std::string m_embossFontPath;
  float m_embossHeight = 10.0f;
  float m_embossDepth = 2.0f;
  /// Phase 158 (EMBO-F01): style axes. boldness + italic map to FontProp
  /// fields; use-surface + curve-projection are projection concepts persisted
  /// into TextConfiguration for round-trip (geometry deformation deferred).
  float m_embossBoldness = 0.0f;
  bool m_embossItalic = false;
  bool m_embossUseSurface = false;
  bool m_embossCurveProjection = false;
  /// Phase 145 (EMB-03): in-flight async emboss cancellation flag. A new
  /// addTextVolumeAsync invocation sets this to true on the prior flag (if any),
  /// then installs a fresh flag for itself. The worker polls via load().
  /// Mirrors the activeCancelFlag_ pattern used for model loading.
  std::shared_ptr<std::atomic_bool> m_embossCancelFlag;

  /// Phase 155 (CLOS-02): attach upstream `TextConfiguration` to a freshly
  /// created emboss volume so store_bbs_3mf writes the `<slic3rpe:text>` block.
  /// Called from both the sync performEmbossVolumeAdd path and the async
  /// addTextVolumeAsync GUI-thread result handler — kept in one place so the
  /// two paths persist identical metadata. `volume` is a ModelVolume* (opaque
  /// in the header; full type only needed in the .cpp). `depth` is recorded
  /// only into the volume name suffix as an in-session affordance — depth is
  /// a projection property upstream, not a FontProp field, so it round-trips
  /// via the mesh Z extent (geometry already persisted as MODEL_PART).
  void attachEmbossMetadata(void *volume, const QString &text,
                            const std::string &fontPath, float height, float depth,
                            float boldness = 0.0f, bool italic = false);
  /// Phase 237 (VIEW-06): shared store_bbs_3mf writer (the block saveProject
  /// used inline). Writes the model + plate list + per-plate thumbnails.
  /// Returns false on failure (lastError_ set).
  bool storeProject3mf(const QString &filePath);
  /// U8: what the async save books on success. Snapshot = write only
  /// (auto-backup semantics, no project identity change); Project =
  /// sourceFilePath_ + projectName_; ProjectAs = those + currentProjectPath_.
  enum class AsyncSaveKind { Project, ProjectAs, Snapshot, Export3mf };
  /// U8: single async engine behind saveProjectAsync / saveProjectAsAsync /
  /// writeProjectSnapshotAsync. Builds the writer snapshot on the calling
  /// (GUI) thread, then runs store_bbs_3mf + the OWzx sidecar write on a
  /// QtConcurrent worker. A service-owned watcher delivers the result on
  /// the GUI thread without making the worker depend on service lifetime.
  bool startAsyncSave(const QString &filePath, AsyncSaveKind kind,
                      std::function<bool()> authorized = {}, bool replace = true,
                      std::function<void(bool)> finished = {});
  /// U8 复核: the ONE success-bookkeeping body behind saveProject (archive
  /// branch), saveProjectAs and the async delivery — a future field
  /// lands on all of them or none. Project = sourceFilePath_ + projectName_;
  /// ProjectAs = those + currentProjectPath_. Clears lastError_ and emits
  /// projectChanged.
  void applyProjectSaveBookkeeping(AsyncSaveKind kind, const QString &filePath);
  /// U8 复核: the single translated busy-rejection reason shared by the
  /// four saving_ guard sites (saveProject / saveProjectAs /
  /// writeProjectSnapshot / startAsyncSave) and the load-side guards.
  QString saveBusyReason() const { return tr("已有保存任务进行中"); }
  /// U8: one save job in flight (dispatch → GUI delivery). Mutated only on
  /// the GUI thread (set in startAsyncSave, cleared in the delivery lambda),
  /// so no atomicity is required; the worker never touches it.
  bool saving_ = false;
  // Snapshot hooks can synchronously request another save or export.
  bool m_capturing3mf = false;
  enum class ArchiveExportKind { ProjectCopy, SlicedFile };
  bool dispatchArchiveExport(ArchiveExportKind kind, const QString &path,
                             const std::shared_ptr<std::atomic_bool> &cancel,
                             std::function<bool(QString &)> write);
  bool m_exportingGcode3mf = false;
  std::shared_ptr<std::atomic_bool> m_gcode3mfCancel;
  bool m_exportingProject3mf = false;
  std::shared_ptr<std::atomic_bool> m_project3mfCancel;
  bool m_lastImportMergedIntoScene = false;
  bool capture3mfPayload(const QString &path, OWzx::ProjectInternal::ProjectSavePayload &payload,
                         bool includePlateState = true);
  /// Mock-mode per-object scoped overrides (objectIndex → key-value map)
  QHash<int, QHash<QString, QVariant>> m_mockObjectOverrides;
  /// Mock-mode per-volume scoped overrides ((objectIndex << 16 | volumeIndex) → key-value map)
  QHash<int, QHash<QString, QVariant>> m_mockVolumeOverrides;
  /// Per-plate scoped overrides adapted for QML/QVariant consumers.
  QHash<int, QHash<QString, QVariant>> m_mockPlateOverrides;

  QString projectName_; // Empty until named. Translate the placeholder at read time.
  int modelCount_ = 0;
  QString lastError_;
  QString sourceFilePath_;
  QString calibrationSource_;
  quint64 calibrationFingerprint_ = 0;
  /// has_valid_groove raycast cache (upstream GLGizmoCut.cpp:3487-3503
  /// probes the selection volumes through per-volume MeshRaycasters that
  /// the gizmo builds once per activation). Keyed by volume; an entry is
  /// reused only while its cached mesh is STILL the volume's current mesh,
  /// so any mesh replacement (edit / simplify / reload) rebuilds the BVH
  /// instead of raycasting stale geometry.
  struct GrooveRaycastEntry
  {
    std::shared_ptr<const Slic3r::TriangleMesh> mesh;
    std::shared_ptr<Slic3r::AABBMesh> emesh;
  };
  mutable std::map<const Slic3r::ModelVolume *, GrooveRaycastEntry> m_grooveRaycastCache;
  QStringList objectNames_;
  QHash<quint64, QString> primitiveNameKeys_;
  QStringList objectModuleNames_;
  QList<bool> objectPrintableStates_;
  QList<bool> objectVisibleStates_;
  /// v3.0 Phase 16 (D-05): single source of truth for ALL plate state.
  /// Replaces the previous parallel QList vectors (plateCount_, plateNames_,
  /// plateObjectIndices_, plateLockedStates_, plateBedTypes_, platePrintSequences_,
  /// plateSpiralModes_, plateFirstLayerSeq*, plateOtherLayersSeq*, m_mockPlateOverrides).
  std::unique_ptr<OWzx::PartPlateList> m_plateList;
  /// Source-compat alias for the layer-sequence entry (now defined in PartPlate.h as
  /// OWzx::LayerSeqEntry). Kept so untouched .cpp call sites compile.
  using MockLayerSeqEntry = OWzx::LayerSeqEntry;
  /// Per-object transforms (Mock mode)
  QList<QVector3D> objectPositions_;   // (x, y, z) in mm
  QList<QVector3D> objectRotations_;   // (x, y, z) in degrees
  QList<QVector3D> objectScales_;      // (x, y, z) factors
  /// G-13: see setProjectEmbeddedPresets. Consumed (and cleared-to-last-push)
  /// by storeProject3mf.
  QVariantList m_projectEmbeddedPresets;
  /// G-13: embedded presets read back from the 3MF being loaded (worker
  /// publishes them through the load-delivery lambda; BackendContext takes
  /// and adopts them into the PresetService on loadFinished).
  QVariantList m_projectEmbeddedPresetsFromLoad;
  QVariantMap m_projectPresetSelectionFromLoad;
  int loadProgress_ = 0;
  bool loading_ = false;
  bool lastLoadCanceled_ = false;

  std::shared_ptr<std::atomic_bool> activeCancelFlag_;
  std::weak_ptr<std::atomic_bool> calibrationCancelFlag_;
  // Upstream StepMeshDialog bridge; shared so a worker-thread import that is
  // waiting on it keeps it alive past service teardown.
  std::shared_ptr<StepMeshPrompt> stepMeshPrompt_;
  std::shared_ptr<MultipartPrompt> multipartPrompt_;

  // v3.0 Phase 18 (D-12): staging buffers for per-plate state captured during async
  // 3MF load (PlateData lives in the read lambda; m_plateList is rebuilt in a later
  // lambda). These carry locked/bed-type/print-seq/spiral across the two lambdas so
  // the rebuild restores ALL plate state. Cleared before each load, applied during rebuild.
  QList<bool> pendingPlateLocked_;
  QList<int> pendingPlateBedType_;
  QList<int> pendingPlatePrintSeq_;
  QList<int> pendingPlateSpiral_;
  // v5.16 (PLATE-03): per-plate filament print sequences from the upstream
  // plate config block (first_layer_print_sequence coInts;
  // other_layers_print_sequence flattened + other_layers_print_sequence_nums).
  void restorePlateOptions(OWzx::PartPlate &plate, int index) const;
  QList<QList<int>> pendingPlateFirstLayerSeq_;
  QList<QList<int>> pendingPlateOtherLayersSeq_;
  QList<int> pendingPlateOtherLayersSeqNums_;
  // v3.2 Phase 31 (FMAP-02): per-plate filament maps + mode extracted from 3MF
  // PlateData during load; applied to PartPlate in the rebuild.
  QList<QList<int>> pendingPlateFilamentMaps_;
  // Multi-nozzle batch A: per-plate nozzle/volume map restore (see
  // ProjectServiceInternal.h OwzxPlateFilamentState for the channels).
  QList<QList<int>> pendingPlateFilamentNozzleMaps_;
  QList<QList<int>> pendingPlateFilamentVolumeMaps_;
  QList<int> pendingPlateFilamentMapMode_;
  // Multi-nozzle batch B: per-plate IDEX/IQEX parallel mode + head filament
  // map extracted from 3MF PlateData::config during load (the engine reader
  // restores both into plate->config, bbs_3mf.cpp:4676-4683); applied to
  // PartPlate in the rebuild. Empty string = primary (key erased upstream).
  QList<QString> pendingPlateImexModes_;
  QList<QString> pendingPlateImexHeadFilamentMaps_;
  // v3.2 Phase 30 (THUMB-02): per-plate thumbnails extracted from 3MF
  // PlateData::plate_thumbnail during load; applied to PartPlate in the rebuild.
  QList<QImage> pendingPlateThumbnails_;

  // Forward-declared to keep libslic3r/Config.hpp out of the header (header pollution).
  class DynamicPrintConfig;
  Slic3r::Model *model_ = nullptr;
  // S3 (2026-10-14): plate-normalization shift frozen by the last meshData()
  // production so meshBatchInstanceTransforms() pairs with the resident blob.
  mutable QVector3D m_instanceChannelPlateShift{0.0f, 0.0f, 0.0f};
  mutable bool m_instanceChannelShiftValid = false;
  mutable OWzx::MeshBufferPool m_meshBufferPool;
  struct FingerprintCache;
  mutable std::shared_ptr<FingerprintCache> m_fingerprintCache;
  void applyCachedBedExcludeAreas();
  // FB-R2-06: authoritative bed footprint (see setBedSize()).
  int m_bedWidthMm = 220;
  int m_bedDepthMm = 220;
  bool m_bedSizeKnown = false;  // true once a host pushed the preset bed
  QVariantList m_cachedBedExcludeAreas;
  /// Phase 222: active filament colours synced from PresetService.
  /// Read first by plateFilamentColours()/filamentCount() (plate config fallback).
  QStringList m_activeFilamentColours;
  std::vector<int> m_globalFilamentMap;
  int m_globalFilamentMapMode = 0;
  bool m_globalFilamentMapIsBbl = false;
  bool m_globalFilamentMapKnown = false;
  std::function<QByteArray()> m_parametricCadSerializer;
  std::function<void(const QByteArray &)> m_parametricCadDeserializer;
};
