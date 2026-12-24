#pragma once

#include <atomic>
#include <functional>
#include <QFutureWatcher>
#include <QObject>
#include <QList>
#include <QRectF>
#include <QSet>
#include <QString>
#include <QByteArray>
#include <QVariant>
#include <QUrl>
#include <QVector3D>
#include <QVector4D>
#include <QHash>
#include <QImage>
#include <memory>
#include <optional>

#include "core/services/UndoCommands.h"
#include "core/services/project/AssemblyTransform.h"
// AppSettingsService backs the primitive-size dialog and clone preferences.
#include "core/services/AppSettingsService.h"
#include "core/rendering/SupportPaintTypes.h"
// Phase 93 (ASMROUTE-02): AssembleView data pool — caches per-object info for
// the AssembleView gizmos. Pure data (no libslic3r, no QRhi). See
// src/core/rendering/AssembleViewDataPool.h for the upstream mirror + the
// ModelObjectsClipper deferral.
#include "core/rendering/AssembleViewDataPool.h"
// PrepareSceneData.h is lightweight (Qt Core only — no QRhi, no libslic3r);
// included so the Assembly-measure bounds helper can return ModelBounds values
// (mirrors the GizmoCenter.h include pattern).
#include "core/rendering/PrepareSceneData.h"
#include "core/rendering/MeshBufferPool.h"
#include "core/rendering/SceneRenderStore.h"
#include "core/rendering/ViewportContextHit.h"
// Phase 100 (WTREAD-01): SliceService.h defines the WipeTowerGeometry POD
// struct captured by value in the worker; included here so the
// onWipeTowerGeometryReady slot signature has the complete type.
#include "core/services/SliceService.h"
// ICadStagingHost (pure interface) so EditorViewModel can implement the
// staged-CAD placement bridge without a src/qml_gui dependency. The header
// is Qt-core-only PODs (no libslic3r).
#include "core/services/CadParametricService.h"
// P15.11: drag-time sequential clearance preview. The header declares only
// plain-value structs (no libslic3r types) -- safe to include unconditionally.
#include "core/services/SequentialClearanceCompute.h"

namespace Slic3r { class Model; class TriangleSelector; }
class ProjectService;
enum class PaintKind;
class SceneSnapshotCommand;
namespace OWzx {
class CadParametricService;
class CadTimelinePreview;
struct CadBuildResult;
}
class UndoRedoManager;
class ConfigViewModel;
class SceneTreeModel;
class QTimer;
namespace OWzx {
struct ArrangeJob;
struct ArrangeOutcome;
struct MultiNozzleProfile;
struct FilamentSlotEdit;
class MeasureEngine;
class SceneRaycaster;  // Phase 115 (MEASURE-04): two-stage pick stage-2.
class PaintEngine;     // Phase 120 (PAINT-01): per-volume TriangleSelector owner.
class TextureDisplacementService;  // B5-A: layer stack + async preview/bake.
} // namespace OWzx

namespace OWzx
{
  class SceneRenderStore;
  class SceneSelectionViewModel;
  class TransformGizmoViewModel;
  class PlateViewModel;
  class MeshToolViewModel;
  // 5.2 batch B4: partial connector update payload (defined in
  // ProjectService.h; const-ref parameters only need the declaration).
  struct CutConnectorPatch;
  // 5.2 batch B6: contour part classification (defined in
  // project/CutContourSelection.h; unique_ptr member only needs the
  // declaration because the EditorViewModel destructor lives in the .cpp).
  class CutContourSelection;
  class MeshRepairTransaction;
}

class EditorViewModel final : public QObject, public OWzx::ICadStagingHost
{
  Q_OBJECT
  // Phase 93 (ASMROUTE-02): test access to private pool/members for the
  // assembleViewDataPoolIsolatedFromPrepareAndPreview isolation slot.
  friend class ViewModelSmokeTests;
  // 5.2 batch B5: the real-window dialog test injects the open-shell volume
  // through the app's live projectService_ (the STL import path arrives
  // repaired, so no public API can create the non-manifold source).
  friend class QmlInteractiveUiTests;
  Q_PROPERTY(QString projectName READ projectName NOTIFY workspaceStatusChanged)
  Q_PROPERTY(QObject *sceneSelectionViewModel READ sceneSelectionViewModel CONSTANT)
  Q_PROPERTY(QObject *transformGizmoViewModel READ transformGizmoViewModel CONSTANT)
  Q_PROPERTY(QObject *plateViewModel READ plateViewModel CONSTANT)
  Q_PROPERTY(QObject *meshToolViewModel READ meshToolViewModel CONSTANT)
  Q_PROPERTY(int modelCount READ modelCount NOTIFY sceneTopologyChanged)
  // ── S1 plate cluster ────────────────────────────────────────────────────
  // Plate list/count/index and per-plate display states move on plate-scoped
  // edits (add/delete/clone/move/lock/rename/settings/printability, plate
  // switches) and on scene loads (topology fan-out includes plateChanged).
  // projectName/modelCount stay on the umbrella (project-level identity).
  Q_PROPERTY(int plateCount READ plateCount NOTIFY plateChanged)
  Q_PROPERTY(int maxPlateCount READ maxPlateCount CONSTANT)
  Q_PROPERTY(bool canAddPlate READ canAddPlate NOTIFY plateChanged)
  // Dedicated switch signal: the QML Connections handler
  // onCurrentPlateIndexChanged (PreparePage GL-thumbnail re-request) listens
  // for exactly this -- before S1 the handler connected to a signal that did
  // not exist and never fired.
  Q_PROPERTY(int currentPlateIndex READ currentPlateIndex NOTIFY currentPlateIndexChanged)
  Q_PROPERTY(int currentPlatePrintIndex READ currentPlatePrintIndex NOTIFY plateChanged)
  Q_PROPERTY(QVariantList activePlateObjectIndices READ activePlateObjectIndices NOTIFY plateChanged)
  /// PLATEICONS-GL probe states, property-ized (S1): one {locked, custom,
  /// name} map per plate, composed live from the service on read. Replaces
  /// the PreparePage Connections-onStateChanged full re-query + the
  /// dialog.closed manual refresh layers -- a plateChanged emission (relay or
  /// VM-local) re-evaluates the binding.
  Q_PROPERTY(QVariantList plateIconStates READ plateIconStates NOTIFY plateChanged)
  // MP9 (dev plan 多盘 2026-10-20): Select Plate rail entries (upstream
  // _update_imgui_select_plate_toolbar, GLCanvas3D.cpp:7022+) -- thumbnail,
  // sliced state, object count, lock, current. Rides the same plateChanged
  // carrier as plateIconStates (thumbnail writes, plate switches, and --
  // wired with the rail -- slice start/finish all emit it).
  Q_PROPERTY(QVariantList plateRailModel READ plateRailModel NOTIFY plateChanged)
  /// Current plate's session thumbnail as base64 (PreviewPage plate card).
  /// Property-ized (S1) with the same plateChanged carrier: thumbnail cache
  /// writes emit plateChanged from the VM write paths.
  Q_PROPERTY(QString currentPlateThumbnailBase64 READ currentPlateThumbnailBase64 NOTIFY plateChanged)
  Q_PROPERTY(QVariantList meshBatchSourceObjectIndices READ meshBatchSourceObjectIndices NOTIFY sceneTopologyChanged)
  Q_PROPERTY(QVariantList meshBatchVolumeIndices READ meshBatchVolumeIndices NOTIFY sceneTopologyChanged)
  Q_PROPERTY(QVariantList meshBatchInstanceIndices READ meshBatchInstanceIndices NOTIFY sceneTopologyChanged)
  // P15.1/15.2 (COLOR): per-batch render-channel metadata paralleling
  // meshBatchSourceObjectIndices. Drives the upstream model coloring
  // (filament_colour by extruder, translucent modifier volumes, unprintable
  // black) in PrepareSceneData.
  Q_PROPERTY(QVariantList meshBatchVolumeTypes READ meshBatchVolumeTypes NOTIFY sceneTopologyChanged)
  Q_PROPERTY(QVariantList meshBatchExtruderIds READ meshBatchExtruderIds NOTIFY sceneTopologyChanged)
  Q_PROPERTY(QVariantList meshBatchPrintableFlags READ meshBatchPrintableFlags NOTIFY sceneTopologyChanged)
  // S3 (2026-10-14): per-batch instance->world transform channel (one
  // QMatrix4x4 per blob batch, ProjectService::meshBatchInstanceTransforms).
  // Under the decomposed mesh blob this is the ONLY thing that moves on a
  // transform edit -- the S1 transformChanged cluster re-evaluates the QML
  // binding (per drag frame; the umbrella is merged away during drags), the
  // viewport setter content-compares, and the scene recomposes changed
  // batches. Legacy world-baked blobs ignore the channel viewport-side
  // (inert).
  Q_PROPERTY(QVariantList meshBatchInstanceTransforms READ meshBatchInstanceTransforms NOTIFY transformChanged)
  // 5.2 batch 3 (upstream GLCanvas3D.cpp:3107-3117 pure render state): the
  // assemble-canvas hidden volume set as compact [sourceObjectIndex,
  // volumeIndex] pairs. Render-only: the renderer dims hidden assemble
  // batches (upstream MODEL_HIDDEN_COL), and the set clears on scene
  // topology rebuilds -- zero Model writes, zero printable writes, no undo
  // command (coordinator decision D2).
  Q_PROPERTY(QVariantList assembleHiddenVolumeKeys READ assembleHiddenVolumeKeys
             NOTIFY assembleVisibilityChanged)

  // Variable layer height (upstream layer height editor / adaptive profile)
  Q_PROPERTY(bool variableLayerHeightAvailable READ variableLayerHeightAvailable NOTIFY variableLayerHeightChanged)
  Q_PROPERTY(bool variableLayerHeightHasProfile READ variableLayerHeightHasProfile NOTIFY variableLayerHeightChanged)
  Q_PROPERTY(double variableLayerHeightMinMm READ variableLayerHeightMinMm NOTIFY variableLayerHeightChanged)
  Q_PROPERTY(double variableLayerHeightMaxMm READ variableLayerHeightMaxMm NOTIFY variableLayerHeightChanged)
  Q_PROPERTY(double variableLayerHeightDefaultMm READ variableLayerHeightDefaultMm NOTIFY variableLayerHeightChanged)
  Q_PROPERTY(double variableLayerHeightObjectHeightMm READ variableLayerHeightObjectHeightMm NOTIFY variableLayerHeightChanged)
  Q_PROPERTY(int variableLayerHeightEstimatedLayers READ variableLayerHeightEstimatedLayers NOTIFY variableLayerHeightChanged)
  Q_PROPERTY(QVariantList variableLayerHeightSamples READ variableLayerHeightSamples NOTIFY variableLayerHeightChanged)
  Q_PROPERTY(float variableLayerHeightQuality READ variableLayerHeightQuality WRITE setVariableLayerHeightQuality NOTIFY variableLayerHeightChanged)
  Q_PROPERTY(int variableLayerHeightSmoothRadius READ variableLayerHeightSmoothRadius WRITE setVariableLayerHeightSmoothRadius NOTIFY variableLayerHeightChanged)
  Q_PROPERTY(double variableLayerHeightHoverZ READ variableLayerHeightHoverZ NOTIFY variableLayerHeightHoverChanged)
  Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)
  Q_PROPERTY(int loadProgress READ loadProgress NOTIFY loadProgressChanged)
  Q_PROPERTY(QString loadStage READ loadStage NOTIFY loadStageChanged)
  Q_PROPERTY(int arrangeProgress READ arrangeProgress NOTIFY arrangeProgressChanged)
  Q_PROPERTY(bool loading READ loading NOTIFY busyStateChanged)
  /// U4: true while the synchronous drag-drop file parse (addFilesToCurrentPlate
  /// -> Slic3r::Model::read_from_file) blocks the GUI thread. BackendContext's
  /// central busy-cursor manager reads this through its direct stateChanged
  /// connection: set before the parse, reset after, so the override cursor is
  /// applied while the GUI thread is inside the blocking read. Rides the
  /// stateChanged umbrella like every other property here (no new signal
  /// channel; S1 signal-cluster split will carry it along).
  Q_PROPERTY(bool importing READ importing NOTIFY busyStateChanged)
  /// Background activity remains interactive during placement and mesh writes.
  Q_PROPERTY(bool arranging READ arranging NOTIFY busyStateChanged)
  Q_PROPERTY(bool exporting READ exporting NOTIFY busyStateChanged)
  Q_PROPERTY(bool showAllObjects READ showAllObjects NOTIFY selectionChanged)
  Q_PROPERTY(int objectOrganizeMode READ objectOrganizeMode NOTIFY selectionChanged)
  Q_PROPERTY(bool hasSelection READ hasSelection NOTIFY selectionChanged)
  Q_PROPERTY(bool hasSelectedVolume READ hasSelectedVolume NOTIFY selectionChanged)
  Q_PROPERTY(int selectedVolumeCount READ selectedVolumeCount NOTIFY selectionChanged)
  Q_PROPERTY(bool canOpenSelectionSettings READ canOpenSelectionSettings NOTIFY selectionChanged)
  Q_PROPERTY(bool canRenameSelectedObject READ canRenameSelectedObject NOTIFY selectionChanged)
  Q_PROPERTY(bool canDuplicateSelectedObjects READ canDuplicateSelectedObjects NOTIFY selectionChanged)
  Q_PROPERTY(bool canDeleteSelection READ canDeleteSelection NOTIFY selectionChanged)
  Q_PROPERTY(bool selectionAutoDrop READ selectionAutoDrop NOTIFY selectionChanged)
  Q_PROPERTY(bool canSetSelectionPrintable READ canSetSelectionPrintable NOTIFY selectionChanged)
  Q_PROPERTY(bool canTransformSelection READ canTransformSelection NOTIFY selectionChanged)
  Q_PROPERTY(bool canAlignSelection READ canAlignSelection NOTIFY selectionChanged)
  Q_PROPERTY(bool canAlignSelectionToParent READ canAlignSelectionToParent NOTIFY selectionChanged)
  Q_PROPERTY(bool canDistributeSelection READ canDistributeSelection NOTIFY selectionChanged)
  Q_PROPERTY(bool canArrangeObjects READ canArrangeObjects NOTIFY sceneTopologyChanged)
  Q_PROPERTY(int availableGizmoMask READ availableGizmoMask NOTIFY selectionChanged)
  Q_PROPERTY(QString settingsTargetType READ settingsTargetType NOTIFY selectionChanged)
  Q_PROPERTY(QString settingsTargetName READ settingsTargetName NOTIFY selectionChanged)
  Q_PROPERTY(int settingsTargetObjectIndex READ settingsTargetObjectIndex NOTIFY selectionChanged)
  Q_PROPERTY(int settingsTargetVolumeIndex READ settingsTargetVolumeIndex NOTIFY selectionChanged)
  // Object-list panel support
  Q_PROPERTY(int objectCount READ objectCount NOTIFY sceneTopologyChanged)
  // Phase 236 (DLG-03): RecenterDialog data — entries are
  // { "index": <source object index>, "name": <display name> } maps for every
  // object whose estimated footprint leaves the printable area. Refreshed by
  // checkObjectsOutsideBed() via stateChanged (upstream RecenterDialog input).
  Q_PROPERTY(QVariantList objectsOutsideBed READ objectsOutsideBed NOTIFY viewportWarningChanged)
  Q_PROPERTY(QVariantList pendingObjColors READ pendingObjColors NOTIFY pendingObjColorsChanged)
  Q_PROPERTY(int pendingObjObjectIndex READ pendingObjObjectIndex NOTIFY pendingObjColorsChanged)
  Q_PROPERTY(QVariantMap objColorChoices READ objColorChoices NOTIFY pendingObjColorsChanged)
  Q_PROPERTY(QVariantMap objColorMapping READ objColorMapping NOTIFY objColorMappingChanged)
  Q_PROPERTY(int selectedObjectIndex READ selectedObjectIndex NOTIFY selectionChanged)
  Q_PROPERTY(int selectedSourceObjectIndex READ selectedSourceObjectIndex NOTIFY selectionChanged)
  // PER-INSTANCE-SEL: the instance row of selectedSourceObjectIndex the
  // selection targets (upstream Selection carries (object, instance) pairs).
  // -1 = object-level (all instances / first-instance proxy — the legacy
  // behavior every pre-existing selection path keeps), >= 0 = that instance:
  // the viewport highlight, gizmo pivot and every transform edit route to
  // exactly that instance. Out-of-range writes resolve to -1.
  Q_PROPERTY(int selectedInstanceIndex READ selectedInstanceIndex WRITE setSelectedInstanceIndex NOTIFY selectionChanged)
  // P15.11 (MULTICENTER): sorted list of ALL selected source object indices
  // (upstream Selection::get_bounding_box() unions every selected volume's
  // bounds). The gizmo pivot and the white selection-center sphere sit at the
  // center of this union AABB, not the primary selection's.
  Q_PROPERTY(QVariantList selectedSourceObjectIndices READ selectedSourceObjectIndices NOTIFY selectionChanged)
  Q_PROPERTY(int selectedObjectCount READ selectedObjectCount NOTIFY selectionChanged)
  /// Phase 198 (PHASE198): currently selected single volume index for the
  /// per-object settings / layer-range dialogs. Exposed so QML dialogs bound
  /// to `editorVm.selectedVolumeIndex` resolve (previously undefined).
  Q_PROPERTY(int selectedVolumeIndex READ selectedVolumeIndex NOTIFY selectionChanged)
  /// P15.11 (SIDEBAR-LOCAL-AXES): orientation of the sidebar transform hint
  /// arrows on the selected object's local axes (upstream Selection.cpp
  /// orient_matrix: instance rotation, composed with the volume rotation for
  /// a single-volume selection). {rx, ry, rz} Euler degrees in the slic3r
  /// frame; {0, 0, 0} when there is no selection (world axes preserved).
  Q_PROPERTY(QVariantList selectedHintLocalRotation READ selectedHintLocalRotation NOTIFY transformChanged)
  Q_PROPERTY(int contextMenuFamily READ contextMenuFamily NOTIFY selectionChanged)
  Q_PROPERTY(int contextSourceObjectIndex READ contextSourceObjectIndex NOTIFY selectionChanged)
  Q_PROPERTY(int contextVolumeIndex READ contextVolumeIndex NOTIFY selectionChanged)
  Q_PROPERTY(int contextInstanceIndex READ contextInstanceIndex NOTIFY selectionChanged)
  Q_PROPERTY(int contextPlateIndex READ contextPlateIndex NOTIFY selectionChanged)
  // P15.11: post-validate clearance streams, packed as raw float XYZ triples.
  Q_PROPERTY(QByteArray sequentialClearanceOutline READ sequentialClearanceOutline NOTIFY sequentialClearanceChanged)
  Q_PROPERTY(QByteArray sequentialClearanceFill READ sequentialClearanceFill NOTIFY sequentialClearanceChanged)
  Q_PROPERTY(QByteArray sequentialHeightFill READ sequentialHeightFill NOTIFY sequentialClearanceChanged)
  // P15.11: true while the sequentialClearance* streams hold the DRAG-TIME
  // preview geometry (upstream update_sequential_clearance, render_fill=false
  // gray hulls) instead of the post-validate failure payload. Bound to
  // RhiViewport so the renderer switches to the NO_FILL gray color and keeps
  // drawing during the gizmo drag (upstream resets the overlay at mouse-up).
  Q_PROPERTY(bool sequentialClearancePreviewMode READ sequentialClearancePreviewMode NOTIFY sequentialClearanceChanged)
  /// 加载完成后的相机适应提示: (cx, cy, cz, radius)，全零表示无效
  Q_PROPERTY(QVector4D fitHint READ fitHint NOTIFY sceneTopologyChanged)
  /// 选中对象边界框尺寸 (dx, dy, dz, volume)，全零表示无选中.
  /// S1: NOTIFY is the transform cluster -- the tracked bbox moves on transform
  /// edits (the only cluster that fires per drag frame), and the selection /
  /// topology clusters fan out into transformChanged on their edits
  /// (emitSelectionClusterChanged / emitSceneTopologyClusterChanged), so every
  /// path that can move this bbox re-evaluates the binding.
  Q_PROPERTY(QVector4D measureDimensions READ measureDimensions NOTIFY transformChanged)
  /// 选中对象详细信息文本（对齐上游 Plater::show_object_info）
  Q_PROPERTY(QString selectedObjectInfoText READ selectedObjectInfoText NOTIFY selectedObjectInfoTextChanged)
  /// 选中对象三角面数
  Q_PROPERTY(int selectedObjectTriangles READ selectedObjectTriangles NOTIFY selectionChanged)
  /// 选中对象未修复的非流形边数（对齐上游 TriangleMeshStats::open_edges）
  Q_PROPERTY(int selectedObjectOpenEdges READ selectedObjectOpenEdges NOTIFY selectionChanged)
  /// 选中对象已修复错误总数（对齐上游 ModelObject::get_repaired_errors_count）
  Q_PROPERTY(int selectedObjectRepairedErrors READ selectedObjectRepairedErrors NOTIFY selectionChanged)
  /// 选中对象是否为流形网格（对齐上游 TriangleMeshStats::manifold）
  Q_PROPERTY(bool selectedObjectIsManifold READ selectedObjectIsManifold NOTIFY selectionChanged)
  /// 对象变换（对齐上游 ObjectManipulation）—— S1 transform 簇：拖拽帧走
  /// transformChanged 增量通道（伞信号在拖拽帧被合并抑制），离散编辑经
  /// emitTransformEdited 补发伞信号；selection/topology 簇 fan-out 覆盖
  /// 换选/增删对象后的读数刷新。
  Q_PROPERTY(float objectPosX READ objectPosX WRITE setObjectPosX NOTIFY transformChanged)
  Q_PROPERTY(float objectPosY READ objectPosY WRITE setObjectPosY NOTIFY transformChanged)
  Q_PROPERTY(float objectPosZ READ objectPosZ WRITE setObjectPosZ NOTIFY transformChanged)
  Q_PROPERTY(float objectRotX READ objectRotX WRITE setObjectRotX NOTIFY transformChanged)
  Q_PROPERTY(float objectRotY READ objectRotY WRITE setObjectRotY NOTIFY transformChanged)
  Q_PROPERTY(float objectRotZ READ objectRotZ WRITE setObjectRotZ NOTIFY transformChanged)
  Q_PROPERTY(float objectScaleX READ objectScaleX WRITE setObjectScaleX NOTIFY transformChanged)
  Q_PROPERTY(float objectScaleY READ objectScaleY WRITE setObjectScaleY NOTIFY transformChanged)
  Q_PROPERTY(float objectScaleZ READ objectScaleZ WRITE setObjectScaleZ NOTIFY transformChanged)
  Q_PROPERTY(bool uniformScale READ uniformScale WRITE setUniformScale NOTIFY transformChanged)
  Q_PROPERTY(bool hasObjectManipSelection READ hasObjectManipSelection NOTIFY selectionChanged)
  Q_PROPERTY(bool hasSingleVolumeSelection READ hasSingleVolumeSelection NOTIFY selectionChanged)
  Q_PROPERTY(int coordinatesType READ coordinatesType WRITE setCoordinatesType NOTIFY transformChanged)
  Q_PROPERTY(QVariantList availableCoordinatesTypes READ availableCoordinatesTypes NOTIFY selectionChanged)
  Q_PROPERTY(float objectScalePercentX READ objectScalePercentX WRITE setObjectScalePercentX NOTIFY transformChanged)
  Q_PROPERTY(float objectScalePercentY READ objectScalePercentY WRITE setObjectScalePercentY NOTIFY transformChanged)
  Q_PROPERTY(float objectScalePercentZ READ objectScalePercentZ WRITE setObjectScalePercentZ NOTIFY transformChanged)
  Q_PROPERTY(QVector3D activeTransformDimensions READ activeTransformDimensions NOTIFY transformChanged)
  Q_PROPERTY(float absoluteRotX READ absoluteRotX NOTIFY transformChanged)
  Q_PROPERTY(float absoluteRotY READ absoluteRotY NOTIFY transformChanged)
  Q_PROPERTY(float absoluteRotZ READ absoluteRotZ NOTIFY transformChanged)
  /// Undo/Redo (对齐上游 UndoRedo 框架)
  Q_PROPERTY(bool canUndo READ canUndo NOTIFY historyAndClipboardChanged)
  Q_PROPERTY(bool canRedo READ canRedo NOTIFY historyAndClipboardChanged)
  Q_PROPERTY(bool showLabels READ showLabels WRITE setShowLabels NOTIFY selectionChanged)
  /// Phase 91 (ASMEXPLODE-01): explosion ratio for AssembleView multi-part
  /// separation. Mirrors upstream m_explosion_ratio (default 1.0,
  /// GLCanvas3D.hpp:596). NOTIFY transformChanged (S1) drives the QML slider
  /// readout AND the RhiViewport re-render (the offset pass keys on this
  /// value) -- the slider mutates per tick, which is a transform-channel
  /// mutation, not a whole-page one.
  Q_PROPERTY(float explosionRatio READ explosionRatio WRITE setExplosionRatio NOTIFY transformChanged)
  // Phase 92 (ASMMEASURE-01/02): Assembly measurement gizmo state. The gizmo
  // is activable only on AssembleView with explosion ratio ~= 1.0 AND >=2
  // volumes selected (mirrors GLGizmoAssembly::on_is_activable,
  // GLGizmoAssembly.cpp:53-68). The distance/angle/plane accessors expose the
  // current measurement between the first two selected volumes; they are
  // computed via AssemblyMeasureGeometry (AABB-center distance + longest-axis
  // angle — documented Phase 92 simplification of the full feature-picking
  // engine, which needs ITS + raycaster + data pool from Phase 93).
  Q_PROPERTY(int measureFeatureCount READ measureFeatureCount NOTIFY measureReadoutChanged)
  Q_PROPERTY(bool assemblyMeasureGizmoActive READ assemblyMeasureGizmoActive NOTIFY assemblyMeasureGizmoActiveChanged)
  Q_PROPERTY(QString assemblyMeasureDistanceText READ assemblyMeasureDistanceText NOTIFY measureReadoutChanged)
  Q_PROPERTY(QString assemblyMeasureAngleText READ assemblyMeasureAngleText NOTIFY measureReadoutChanged)
  Q_PROPERTY(QVector3D assemblyMeasureDistanceXyz READ assemblyMeasureDistanceXyz NOTIFY measureReadoutChanged)
  Q_PROPERTY(QString assemblyMeasurePlaneText READ assemblyMeasurePlaneText NOTIFY measureReadoutChanged)
  // Phase 114 (MEASURE-03): real feature-picking measurement readouts. The
  // Assembly Q_PROPERTYs above are the COARSE AABB-center multi-volume
  // fallback (AssemblyMeasureGeometry, Phase 92). These are the PRECISE
  // single-feature readouts from MeasureEngine (Measure::Measuring on the
  // per-volume ITS). The Phase 115 snap UX binds the measure*Text readouts
  // directly; the raw float/vector Q_PROPERTYs are exposed for debug + the
  // Phase 115 point/edge/circle/plane overlay. measureReadoutValid is the
  // gate (mirrors the WTREAD-02 / FMAP-01 valid-flag pattern): false until a
  // valid measurement is computed, so no stale readout leaks to QML.
  //
  // Mirrors upstream GLGizmoMeasure.cpp:1990-2048 readout table: angle
  // (AngleAndEdges.angle), perpendicular distance (distance_infinite),
  // direct distance (distance_strict), distance XYZ (distance_xyz).
  Q_PROPERTY(bool measureReadoutValid READ measureReadoutValid NOTIFY measureReadoutChanged)
  Q_PROPERTY(QString measureAngleText READ measureAngleText NOTIFY measureReadoutChanged)
  Q_PROPERTY(QString measurePerpendicularDistanceText READ measurePerpendicularDistanceText NOTIFY measureReadoutChanged)
  Q_PROPERTY(QString measureDirectDistanceText READ measureDirectDistanceText NOTIFY measureReadoutChanged)
  Q_PROPERTY(QString measureDistanceXyzText READ measureDistanceXyzText NOTIFY measureReadoutChanged)
  Q_PROPERTY(float measureAngleDeg READ measureAngleDeg NOTIFY measureReadoutChanged)
  Q_PROPERTY(float measurePerpendicularDistance READ measurePerpendicularDistance NOTIFY measureReadoutChanged)
  Q_PROPERTY(float measureDirectDistance READ measureDirectDistance NOTIFY measureReadoutChanged)
  Q_PROPERTY(QVector3D measureDistanceXyz READ measureDistanceXyz NOTIFY measureReadoutChanged)

public:
  enum ContextMenuFamily
  {
    ContextMenuNone = -1,
    ContextMenuDefault = 0,
    ContextMenuObject = 1,
    ContextMenuPart = 2,
    ContextMenuMulti = 3,
    ContextMenuPlate = 4,
    ContextMenuText = 5,
    ContextMenuSvg = 6,
    // 5.2 batch 3 (upstream Plater.cpp:14245-14256): the three
    // CanvasAssembleView menus, routed when the active canvas is the
    // assemble view (same current_panel == assemble_view dispatch).
    ContextMenuAssembleObject = 7,
    ContextMenuAssemblePart = 8,
    ContextMenuAssembleMulti = 9
  };
  Q_ENUM(ContextMenuFamily)

  enum SliceResultStatus {
    SliceResultMissing = 0,
    SliceResultValid = 1,
    SliceResultStale = 2
  };
  Q_ENUM(SliceResultStatus)

  explicit EditorViewModel(ProjectService *projectService, SliceService *sliceService, QObject *parent = nullptr);
  // Phase 114 (MEASURE-03): destructor defined out-of-line in the .cpp so the
  // unique_ptr<MeasureEngine> member (forward-declared here) can be destroyed
  // where MeasureEngine is a complete type.
  ~EditorViewModel();

  QString projectName() const;
  int modelCount() const;
  int plateCount() const;
  int maxPlateCount() const;
  int currentPlateIndex() const;
  int currentPlatePrintIndex() const;
  QVariantList activePlateObjectIndices() const;
  // S1 plate cluster property getters (see the Q_PROPERTY block).
  QVariantList plateIconStates() const;
  QVariantList plateRailModel() const;
  QString currentPlateThumbnailBase64() const;
  // MP-THUMB: reactive revision getter (see the Q_PROPERTY near
  // plateThumbnailBase64).
  int plateThumbnailRevision() const { return m_plateThumbnailRevision; }
  QVariantList meshBatchSourceObjectIndices() const;
  QVariantList meshBatchVolumeIndices() const;
  QVariantList meshBatchInstanceIndices() const;
  // P15.1/15.2 (COLOR): per-batch render-channel metadata.
  QVariantList meshBatchVolumeTypes() const;
  QVariantList meshBatchExtruderIds() const;
  QVariantList meshBatchPrintableFlags() const;
  // S3 (2026-10-14): per-batch instance->world transform channel (one
  // QMatrix4x4 variant per blob batch). Lazy: served from the live model
  // state through ProjectService::meshBatchInstanceTransforms on every
  // read, so no transform-family refresh call is needed anywhere.
  QVariantList meshBatchInstanceTransforms() const;
  // 5.2 batch 3: the assemble-canvas hidden volume set (render-only; see
  // the property comment above). The label probes mirror upstream
  // append_menu_item_set_visible's has_one_shown (GUI_Factories.cpp:571-581)
  // and setSelectedAssembleVisible mirrors Plater::set_selected_visible
  // without the Model/snapshot side effects (D2: no undo command).
  QVariantList assembleHiddenVolumeKeys() const;
  Q_INVOKABLE bool assembleSelectionHasShown() const;
  Q_INVOKABLE bool assembleSelectionHasHidden() const;
  Q_INVOKABLE void setSelectedAssembleVisible(bool visible);
  Q_INVOKABLE void clearAssembleHiddenVolumes();
  QString statusText() const;
  int loadProgress() const;
  QString loadStage() const { return m_loadStage; }
  int arrangeProgress() const;
  Q_INVOKABLE void cancelLoad();
  bool loading() const;
  /// U4: synchronous GUI-blocking operation states (see the Q_PROPERTYs).
  //@{
  bool importing() const { return m_importing; }
  bool arranging() const { return m_arranging; }
  bool exporting() const { return m_exporting; }
  //@}
  /// U13: consumes the snapshotFinished delivery that belongs to an async
  /// 3MF model export (writeProjectSnapshotAsync dispatch from exportModel).
  /// Returns true when the completion was the export's — flips m_exporting,
  /// reports status and emits modelExportFinished; BackendContext then skips
  /// its auto-backup toast. U8's saving_ single-slot guarantees at most one
  /// outstanding snapshot, so the pending-path match is exact.
  bool consumePendingExportSnapshot(bool success, const QString &filePath, const QString &error);
  bool showAllObjects() const;
  bool showLabels() const;
  int objectOrganizeMode() const;
  bool hasSelection() const;
  bool hasSelectedVolume() const;
  int selectedVolumeCount() const;
  bool canOpenSelectionSettings() const;
  bool canRenameSelectedObject() const;
  bool canDuplicateSelectedObjects() const;
  bool canDeleteSelection() const;
  bool canSetSelectionPrintable() const;
  bool canTransformSelection() const;
  bool canArrangeObjects() const;
  int availableGizmoMask() const;
  QString settingsTargetType() const;
  QString settingsTargetName() const;
  int settingsTargetObjectIndex() const;
  int settingsTargetVolumeIndex() const;
  // Shared C++ render bus (Phase C). BackendContext injects the shared store;
  // standalone unit tests receive a default VM-owned store automatically.
  void setSceneRenderStore(OWzx::SceneRenderStore *store);
  OWzx::SceneRenderStore *sceneRenderStore() const { return m_sceneRenderStore; }
  QByteArray sequentialClearanceOutline() const { return m_sequentialClearanceOutline; }
  QByteArray sequentialClearanceFill() const { return m_sequentialClearanceFill; }
  QByteArray sequentialHeightFill() const { return m_sequentialHeightFill; }
  // P15.11: drag-time preview flag (see the Q_PROPERTY comment).
  bool sequentialClearancePreviewMode() const { return m_sequentialClearancePreviewMode; }
  // S3 (2026-10-14): non-inline -- under the decomposed blob the getter
  // derives the whole-plate fit box LIVE from the cached per-batch local
  // bounds composed through the live transform channel (O(batches) per
  // read); the trailer-derived m_fitHint stays the legacy-format value.
  QVector4D fitHint() const;
  // Q8(1) contract (Q_PROPERTY doc above): the SELECTED objects' bounding-box
  // size (dx, dy, dz, volume); all zeros = no selection. Lazily recomputed
  // from the cached mesh blob when stateChanged marks the memo dirty (both
  // selection and mesh changes flow through stateChanged until S1 splits the
  // NOTIFYs) -- the old implementation returned the whole-plate bbox and only
  // refreshed with the mesh.
  QVector4D measureDimensions() const;

  // Object info (对齐上游 Plater::show_object_info)
  QString selectedObjectInfoText() const;
  int selectedObjectTriangles() const;
  int selectedObjectOpenEdges() const;
  int selectedObjectRepairedErrors() const;
  bool selectedObjectIsManifold() const;

  // Object manipulation (对齐上游 ObjectManipulation)
  float objectPosX() const;
  float objectPosY() const;
  float objectPosZ() const;
  float objectRotX() const;
  float objectRotY() const;
  float objectRotZ() const;
  float objectScaleX() const;
  float objectScaleY() const;
  float objectScaleZ() const;
  bool uniformScale() const;
  bool hasObjectManipSelection() const;
  bool hasSingleVolumeSelection() const;
  int coordinatesType() const { return m_coordinatesType; }
  void setCoordinatesType(int type);
  QVariantList availableCoordinatesTypes() const;
  float objectScalePercentX() const;
  float objectScalePercentY() const;
  float objectScalePercentZ() const;
  void setObjectScalePercentX(float v);
  void setObjectScalePercentY(float v);
  void setObjectScalePercentZ(float v);
  QVector3D activeTransformDimensions() const;
  float absoluteRotX() const;
  float absoluteRotY() const;
  float absoluteRotZ() const;
  Q_INVOKABLE void syncCoordinatesTypeForTool(int gizmoMode);
  Q_INVOKABLE void applyRelativeMove(float dxMm, float dyMm, float dzMm);
  Q_INVOKABLE void applyRelativeRotation(int axis, float deltaDeg);
  Q_INVOKABLE void setAbsoluteRotation(int axis, float deg);
  Q_INVOKABLE void setTargetSize(int axis, float sizeMm);

  // Flatten/Cut (对齐上游 GLGizmoFlatten / GLGizmoCut)
  int flattenFaceCount() const { return m_flattenFaceCount; }
  int cutAxis() const { return m_cutAxis; }
  void setCutAxis(int axis);
  qreal cutPosition() const { return m_cutPosition; }
  void setCutPosition(qreal pos);
  int cutKeepMode() const { return m_cutKeepMode; }
  // 5.2 batch B2: per-half After-cut flags (upstream GLGizmoCut.hpp:128-131
  // defaults: upper place=true, lower place=false, flips=false; the setters
  // enforce the per-half Place/Flip mutual exclusivity of
  // GLGizmoCut.cpp:3011-3013 and no-op while parts mode is active).
  bool cutPlaceOnCutUpper() const { return m_cutPlaceOnCutUpper; }
  void setCutPlaceOnCutUpper(bool on);
  bool cutPlaceOnCutLower() const { return m_cutPlaceOnCutLower; }
  void setCutPlaceOnCutLower(bool on);
  bool cutFlipUpper() const { return m_cutFlipUpper; }
  void setCutFlipUpper(bool on);
  bool cutFlipLower() const { return m_cutFlipLower; }
  void setCutFlipLower(bool on);
  /// Panel enable gates (GLGizmoCut.cpp:3011-3013 render gates): the half
  /// must be kept, "Cut to parts" and placed connector pins disable both
  /// rows (:3604-3611 forces keep-both and drops the flags there). QML only
  /// reads these -- zero business logic in the panel.
  bool cutUpperActionEnabled() const;
  bool cutLowerActionEnabled() const;
  bool cutToParts() const { return m_cutToParts; }
  void setCutToParts(bool on);
  void setCutKeepMode(int mode);
  // Cut connector settings (对齐上游 GLGizmoCut connector)
  int cutMode() const;
  void setCutMode(int mode);
  int connectorType() const;
  void setConnectorType(int v);
  int connectorStyle() const;
  void setConnectorStyle(int v);
  int connectorShape() const;
  void setConnectorShape(int v);
  float connectorSize() const;
  /// v5.12 gap-closure: independent groove parameters (upstream Cut::Groove).
  /// When set, these override the connectorSize-derived defaults in performCut.
  float grooveDepth() const;
  float grooveWidth() const;
  float grooveFlapsAngle() const;  // degrees, clamped 30..120 (upstream input range)
  /// 5.2 batch B3: multi-slot groove parameters (upstream GLGizmoCut.cpp
  /// :2956-2959 Count 1..100, Gap disabled at count == 1, Groove Angle 0..15).
  int cutGrooveCount() const { return m_cutGrooveCount; }
  void setCutGrooveCount(int v);
  double cutGrooveGap() const { return m_cutGrooveGap; }
  void setCutGrooveGap(double v);
  double cutGrooveAngle() const { return m_cutGrooveAngle; }
  void setCutGrooveAngle(double v);
  /// Read-only slot spacing (upstream renders Spacing = gap +
  /// Cut::calculate_groove_width(groove, m_radius), GLGizmoCut.cpp:2976-2984;
  /// m_radius is the selected object's bounding-sphere radius, :1916).
  /// Computed in C++ against the engine -- QML only displays it.
  Q_INVOKABLE double cutGrooveSpacing() const;
  Q_PROPERTY(double cutGrooveSpacing READ cutGrooveSpacing NOTIFY cutToolChanged)
  void setConnectorSize(float v);
  void setGrooveDepth(float v);
  void setGrooveWidth(float v);
  void setGrooveFlapsAngle(float v);
  float connectorDepth() const;
  void setConnectorDepth(float v);
  // Measure selection (对齐上游 GLGizmoMeasure)
  int measureSelectionMode() const;
  void setMeasureSelectionMode(int mode);
  // Support painting (对齐上游 GLGizmoFdmSupports)
  int supportPaintTool() const;
  void setSupportPaintTool(int tool);
  int supportPaintCursorType() const;
  void setSupportPaintCursorType(int type);
  int supportPaintToolType() const;
  void setSupportPaintToolType(int type);
  float supportPaintCursorRadius() const;
  void setSupportPaintCursorRadius(float radius);
  int activePaintKind() const;
  void setActivePaintKind(int kind);
  float supportPaintAngleThreshold() const;
  void setSupportPaintAngleThreshold(float angle);
  float supportPaintSmartFillAngle() const;
  void setSupportPaintSmartFillAngle(float angle);
  float supportPaintGapArea() const;
  void setSupportPaintGapArea(float area);
  /// PAINT-MMU-TOOLS: the MMU gizmo's own tool chip (upstream
  /// GLGizmoMmuSegmentation m_current_tool, each painter gizmo instance keeps
  /// its own). 0=Brush (circle/sphere/pointer cursor via
  /// supportPaintCursorType), 1=BucketFill, 3=GapFill, 4=HeightRange. The
  /// values mirror supportPaintToolType where the tools overlap so the shared
  /// channels stay comparable.
  int mmuPaintTool() const;
  void setMmuPaintTool(int tool);
  /// PAINT-MMU-TOOLS: bucket-fill edge detection (upstream
  /// m_detect_geometry_edge, GLGizmoMmuSegmentation.cpp:623-637). Checked =
  /// the fill stops at facet edges steeper than the smart-fill angle;
  /// unchecked = angle -1 (no edge detection, floods every same-state
  /// neighbour).
  bool mmuBucketEdgeDetection() const;
  void setMmuBucketEdgeDetection(bool on);
  /// PAINT-MMU-TOOLS: height-range band span in mm (upstream m_cursor_height,
  /// CursorHeightMin=0.1 / Max=8 / Step=0.2, GLGizmoPainterBase.hpp:242-245).
  /// Clamped to [0.1, 8]; Ctrl+wheel on the height-range tool steps it 0.2
  /// (round-trips through RhiViewport::heightRangeTuned).
  float paintHeightRange() const;
  void setPaintHeightRange(float height);
  bool supportPaintOnOverhangsOnly() const;
  void setSupportPaintOnOverhangsOnly(bool on);
  /// Phase 240 (GIZ-02): overhang filter angle in degrees (upstream
  /// m_highlight_by_angle_threshold_deg, GLGizmoPainterBase.hpp:280; sourced
  /// upstream from the object's support threshold config via
  /// get_selection_support_threshold_angle, GLGizmoFdmSupports.cpp:223-227 —
  /// Qt6 delta: exposed as a panel property until per-object config plumbing
  /// reaches the paint gizmo).
  float supportPaintOverhangAngle() const;
  void setSupportPaintOverhangAngle(float angle);
  bool supportEnable() const;
  void setSupportEnable(bool enable);
  int supportType() const;
  void setSupportType(int type);
  /// Set support paint tool from QML (tool: 0=enforcer, 1=blocker, 2=erase)
  Q_INVOKABLE void setSupportPaintToolFromQml(int tool);
  /// Clear all support painting on selected volumes (aligns with upstream "Erase all painting")
  Q_INVOKABLE void clearSupportPaintOnSelection();
  /// 设置三角形支撑状态（对齐上游 TriangleSelector select_triangle）
  Q_INVOKABLE void setTriangleSupportState(int objectIndex, int triangleIndex, int paintState);
  /// 清除所有绘制数据（对齐上游 TriangleSelector reset）
  Q_INVOKABLE void clearAllPaintData();
  // Phase 120 (PAINT-01 / TS-05): the paint-pick entry point. Mirrors the
  // upstream GLGizmoPainterBase mouse-down flow:
  //   1. Stage-1 (RhiViewport::pickSourceObjectAt) already narrowed the scene
  //      to pickedSourceIndex (cheap ray->AABB prefilter).
  //   2. Stage-2 (HERE -- SceneRaycaster::hitTest) runs the per-triangle ITS
  //      raycast over the candidate volume(s) and returns facetIdx + the
  //      mesh-local hit point (TS-02 meshLocalPosition).
  //   3. PaintEngine::paintAt drives TriangleSelector::select_patch with a
  //      cursor built from brushRadius/cursorType (TS-04).
  //
  // rayOrigin/rayDir are the world-space pick ray (QVector3D from QML, opaque
  // -- no ray math in QML). pickedSourceIndex is the stage-1 survivor.
  // hit{X,Y,Z} are the world-space hit (carried through for back-compat /
  // future overlay anchor). state is the EnforcerBlockerType int
  // (0=None,1=Enforcer,2=Blocker, 3..N=ExtruderN for MMU). brushRadius is in
  // world mm. cursorType is PaintCursorType (0=Circle,1=Sphere).
  //
  // Returns true when a facet was hit and the selector was painted.
  // cameraForward (PAINT-ALT-WHEEL-CLIP) is the viewport camera look
  // direction (world space) -- upstream builds the cross-section plane normal
  // from -camera.get_dir_forward() (ObjectClipper::set_position_by_ratio,
  // GLGizmosCommon.cpp:346).
  Q_INVOKABLE bool paintAtFacet(int obj, int vol, int facetIdx,
                                double hitX, double hitY, double hitZ,
                                int state, double brushRadius, int cursorType,
                                int pickedSourceIndex,
                                QVector3D rayOrigin, QVector3D rayDir,
                                QVector3D cameraPosition,
                                QVector3D cameraForward);
  /// Phase 240 (GIZ-02): smart (seed) fill pick entry. Same two-stage pick
  /// contract as paintAtFacet, but instead of the brush cursor it drives
  /// TriangleSelector::seed_fill_select_triangles + seed_fill_apply_on_
  /// triangles (upstream SMART_FILL tool click, GLGizmoPainterBase.cpp:
  /// 773-781). seedFillAngle is the region-growth threshold bound to the
  /// supportPaintSmartFillAngle Q_PROPERTY; overhangsOnly threads the
  /// overhang filter angle (upstream m_paint_on_overhangs_only ->
  /// m_highlight_by_angle_threshold_deg). Returns true when a facet was hit
  /// and the seed fill committed. cameraForward (PAINT-ALT-WHEEL-CLIP) is the
  /// camera look direction the cross-section plane normal derives from.
  Q_INVOKABLE bool smartFillAtFacet(int state,
                                    double seedFillAngle,
                                    bool overhangsOnly,
                                    double overhangAngle,
                                    int pickedSourceIndex,
                                    QVector3D rayOrigin, QVector3D rayDir,
                                    QVector3D cameraForward);
  /// PAINT-MMU-TOOLS: bucket (connected-region) fill pick entry. Same
  /// two-stage pick contract as smartFillAtFacet, but drives
  /// TriangleSelector::bucket_fill_select_triangles (upstream POINTER brush +
  /// BUCKET_FILL tool click, GLGizmoPainterBase.cpp:778-787). seedFillAngle
  /// is the edge-detection threshold; a negative value disables it (pointer
  /// brush + unchecked edge detection). propagate=true floods the connected
  /// same-state region (bucket fill); false stages only the hit facet
  /// (pointer brush). Returns true when a facet was hit and the fill ran.
  Q_INVOKABLE bool bucketFillAtFacet(int state,
                                     double seedFillAngle,
                                     bool propagate,
                                     int pickedSourceIndex,
                                     QVector3D rayOrigin, QVector3D rayDir,
                                     QVector3D cameraForward);
  /// PAINT-MMU-TOOLS: height-range pick entry (upstream HEIGHT_RANGE brush,
  /// GLGizmoPainterBase.cpp:703-733 + GLGizmoMmuSegmentation.cpp:667-668).
  /// The world Z of the ray hit anchors the band [z, z + height]; the band is
  /// applied to EVERY part volume of the picked object whose facets intersect
  /// it (upstream get_projected_height_range scans all part volumes,
  /// GLGizmoPainterBase.cpp:515-573). Returns true when at least one volume
  /// was painted.
  Q_INVOKABLE bool paintHeightRangeAt(int state,
                                      double height,
                                      int pickedSourceIndex,
                                      QVector3D rayOrigin, QVector3D rayDir,
                                      QVector3D cameraPosition,
                                      QVector3D cameraForward);
  Q_INVOKABLE QVector4D paintHoverPoint(int source, QVector3D rayOrigin,
                                      QVector3D rayDir, QVector3D cameraForward);
  /// PAINT-ALT-WHEEL-CLIP: cross-section (clipping) plane position for the
  /// painter gizmos, 0..1 (upstream ObjectClipper m_clp_ratio; 0 = clipping
  /// off). While > 0 paint picks that hit the mesh on the clipped side of
  /// the plane are rejected (upstream is_mesh_point_clipped,
  /// GLGizmoPainterBase.cpp:383-393).
  double paintClippingPosition() const;
  void setPaintClippingPosition(double pos);
  /// PAINT-ALT-WHEEL-CLIP: active-instance anchor in the render/GL world
  /// frame (xyz = instance origin with plate shift baked in, w = model-part
  /// bounding radius). Single geometry source for renderer, hover and paint
  /// picks (upstream ObjectClipper::on_update / instance_bounding_box).
  int activePaintInstanceIndex() const { return paintInstanceIndex(selectedSourceObjectIndex()); }
  QVector4D paintClipAnchor() const { return m_paintClipAnchor; }
  /// PAINT-ALT-WHEEL-CLIP: reset the plane to 0 = off (upstream
  /// SLAGizmoEventType::ResetClippingPlane -> set_position_by_ratio(-1.),
  /// GLGizmoPainterBase.cpp:643-646; the Qt6 port models "off" as ratio 0).
  Q_INVOKABLE void resetPaintClippingPlane();
  /// Phase 120 (PAINT-01): drop all PaintEngine selectors for one object.
  /// Called on gizmo-exit cleanup (mirrors GLGizmoPainterBase on_exit).
  Q_INVOKABLE void clearPaintOnObject(int objectIndex);
  /// v5.16 (UNDO-04): re-sync the PaintEngine's cached TriangleSelector for
  /// (objectIndex, volumeIndex) from the ModelVolume FacetsAnnotation of the
  /// given paint kind (0=Support, 1=Seam, 2=Mmu, 4=TextureDisplacement).
  /// textureSlot: the layer slot for kind 4 (-1 = every texture slot of the
  /// volume, used after a stack reorder moves masks between slots). Called by
  /// PaintCommand after undo/redo restored the annotation — the PaintEngine
  /// cache does NOT auto-reload from the ModelVolume, so without this the
  /// overlay would keep rendering the pre-undo paint (mirrors upstream
  /// GLGizmoPainterBase data_changed -> update_model_object round-trip).
  Q_INVOKABLE void resyncPaintSelector(int objectIndex, int volumeIndex, int kind,
                                       int textureSlot = -1);
  int enforcedSupportCount() const;
  int blockedSupportCount() const;
  int totalPaintedTriangleCount() const;
  std::shared_ptr<const OWzx::PaintOverlay> paintOverlayData() const;
  // Phase 121 (PAINT-02/OV-04): MMU per-extruder filament colors as hex strings
  // (matches PreviewViewModel::extruderColor). Used by the overlay renderer to
  // color ExtruderN facets.
  QVariantList extrudersColors() const;
  // ── B5-A: texture displacement (v2.5.3) QML surface ─────────────────────
  // The service (TextureDisplacementService) owns the layer stack, the async
  // preview/bake pipeline and the texture library; this surface forwards it
  // to QML as metadata-only bindings + explicit commands. All mesh/texture
  // bytes stay in C++ (the layer summary carries counts and parameters, never
  // image bytes). Layer ops target the ACTIVE texture target: the selected
  // object + selectedVolumeIndex (falling back to its first model part).
  //
  // Painting routes through the shared painter gizmo path: activePaintKind=4
  // (PaintKind::TextureDisplacement) sends strokes into the slot selected by
  // activeTextureLayerIndex (0..7), exactly like the other four kinds route
  // into their FacetsAnnotation members.
  QVariantList textureDisplacementLayers() const;
  /// The texture layer slot Paint Kind 4 strokes write into (0..7, clamped).
  /// Switching re-syncs the PaintEngine overlay to that slot's mask (mirrors
  /// upstream set_active_layer rebuilding the selectors from the new slot).
  int activeTextureLayerIndex() const;
  void setActiveTextureLayerIndex(int index);
  bool textureDisplacementBusy() const;
  double textureDisplacementProgress() const;
  QString textureDisplacementStatus() const;
  QString textureDisplacementError() const;
  /// Resolved active texture target: (object, volume); volume falls back to
  /// the object's first model part when selectedVolumeIndex is not a part.
  Q_INVOKABLE QVariantList textureDisplacementTarget() const;
  Q_INVOKABLE int addTextureLayerFromFile(const QString &imagePath);
  /// Programmatic grayscale layer (tests / procedural textures): width*height
  /// 8-bit luminance bytes. Returns the new stack index, -1 on failure.
  Q_INVOKABLE int addTextureLayerFromGray(const QString &name, int width,
                                          int height, const QByteArray &gray);
  Q_INVOKABLE bool removeTextureLayer(int layerIndex);
  Q_INVOKABLE int duplicateTextureLayer(int layerIndex);
  Q_INVOKABLE bool moveTextureLayer(int fromLayerIndex, int toLayerIndex);
  Q_INVOKABLE bool updateTextureLayerParam(int layerIndex, const QString &key,
                                           const QVariant &value);
  Q_INVOKABLE bool updateTextureStackOption(const QString &key, const QVariant &value);
  Q_INVOKABLE bool setTextureLayerEnabled(int layerIndex, bool enabled);
  Q_INVOKABLE bool clearTextureLayerMask(int layerIndex);
  /// Upstream build_texture_displacement preview (async, no simplification).
  /// Cached preview mesh stays in C++ (previewMesh accessor below for the
  /// Batch B renderer); QML gets previewReady + progress only.
  Q_INVOKABLE bool requestTexturePreview();
  /// Upstream bake pipeline (async) committing the displaced mesh through an
  /// undoable ObjectSnapshotCommand; invalidates slice results + refreshes
  /// the 3D scene on completion.
  Q_INVOKABLE bool bakeTextureDisplacement();
  Q_INVOKABLE void cancelTextureJob();
  /// Texture library entries [{name, path, source}]; source "shipped"/"user".
  Q_INVOKABLE QVariantList availableLibraryTextures() const;
  /// Import one image into the user library as 8-bit grayscale PNG. Returns
  /// the stored path (empty + textureDisplacementError on failure).
  Q_INVOKABLE QString importTextureToLibrary(const QString &sourcePath);
  /// C++-only preview accessor (Batch B's QRhi preview pass). Not exposed to
  /// QML: shared_ptr<const indexed_triangle_set>, null when no preview ran.
  std::shared_ptr<const indexed_triangle_set>
  texturePreviewMesh(int objectIndex, int volumeIndex) const;
  // ── B5-B: preview surface light channel + UV editor/projector surface ──
  // The MESH travels the C++ bus (TexturePreviewRenderData.h); these small
  // values ride QML bindings onto the RhiViewport like every other overlay
  // channel. 0=Off, 1=Shaded, 2=UVCheck, 3=PaintMask (PaintMask shows the
  // existing kind-4 paint overlay, no displaced-surface pass).
  int texturePreviewMode() const;
  void setTexturePreviewMode(int mode);
  /// Flat float vector for the shader PreviewBlock (contract order, see
  /// PrepareSceneData::setTexturePreviewSurface): [depthMm, tilingScale,
  /// rotationRad, offsetX, offsetY, invert, midlevel, projectionMode,
  /// uvCheckMode, checkerFreq, texAspect]. Read from the active layer.
  QVariantList texturePreviewUniforms() const;
  /// The resolved preview target (textureDisplacementTarget) as two ints so
  /// the render-thread bus pull keys the right volume.
  int texturePreviewObject() const;
  int texturePreviewVolume() const;
  /// Upstream apply_projection_frame (GLGizmoTextureDisplacement.cpp:3238):
  /// the exact 3x4 projective map from volume-LOCAL space to the projector
  /// frame's uv. viewProjection is the renderer's clip matrix for the active
  /// volume chain (proj*view*instance*volume, GL frame), viewportW/H the
  /// pixel viewport, frameX/Y/W/H the overlay frame rect in the same pixel
  /// space. Returns 12 row-major floats (row_u | row_v | row_w); empty on a
  /// degenerate frame.
  /// `explicitChain` (16 row-major floats, empty = resolve the active
  /// volume's render chain internally) lets tests pin the composition to
  /// identity; the projector overlay passes nothing and gets the live chain.
  Q_INVOKABLE QVariantList computeViewProjectMatrix(
      const QVariantList &viewProjection, double viewportW, double viewportH,
      double frameX, double frameY, double frameW, double frameH,
      const QVariantList &explicitChain = QVariantList()) const;
  /// UV chart summary for one layer (upstream PatchUnwrap via
  /// compute_patch_unwrap over the painted patch): per island {chart,
  /// centroidX/Y, rotation, scale, minX/Y/maxX/Y, outline: [x,y,...] in the
  /// unwrap's mm space}. Metadata-only across QML (a few hundred floats).
  Q_INVOKABLE QVariantList textureUvChart(int layerIndex) const;
  /// The active layer's texture as a QImage for the dialog thumbnail
  /// provider (image://texturethumb/<obj>/<vol>/<layer>) — decoded here,
  /// served through the registered provider; bytes never cross as QByteArray.
  QImage textureLayerThumbnail(int objectIndex, int volumeIndex, int layerIndex) const;
  /// The lazy service instance (created on first texture-surface use; wired
  /// to the undo manager + the paint re-sync hook).
  OWzx::TextureDisplacementService *textureDisplacementService() const;
  // Seam painting (对齐上游 GLGizmoSeam)
  int seamPaintTool() const;
  void setSeamPaintTool(int tool);
  float seamPaintCursorRadius() const;
  void setSeamPaintCursorRadius(float radius);
  bool seamPaintOnOverhangsOnly() const;
  void setSeamPaintOnOverhangsOnly(bool on);
  // P11.B2.3 brush-drag axis lock (paint gizmos)
  int paintLockAxis() const;
  void setPaintLockAxis(int axis);
  /// Clear all seam painting on selected volumes
  Q_INVOKABLE void clearSeamPaintOnSelection();
  // Hollow gizmo (对齐上游 GLGizmoHollow)
  bool hollowEnabled() const;
  void setHollowEnabled(bool on);
  float hollowHoleRadius() const;
  void setHollowHoleRadius(float r);
  float hollowHoleHeight() const;
  void setHollowHoleHeight(float h);
  float hollowOffset() const;
  void setHollowOffset(float v);
  float hollowQuality() const;
  void setHollowQuality(float v);
  float hollowClosingDistance() const;
  void setHollowClosingDistance(float v);
  int hollowHoleCount() const;
  QByteArray hollowMarkerData() const;
  Q_INVOKABLE void deleteSelectedHollowPoints();
  /// Phase 220 (HOLLOW-REFRESH): rebuild the hollow marker stream on demand.
  /// Called from QML on gizmo-mode change (entering GizmoHollow) so loaded
  /// drain holes render without a place/delete first.
  Q_INVOKABLE void refreshHollowMarkers();
  /// Place a drain hole at the mesh surface hit by the given world ray
  /// (对齐上游 GLGizmoHollow::on_mouse → unproject_on_mesh). Reuses the
  /// shared SceneRaycaster to find the mesh-local intersection, then appends
  /// a sla::DrainHole to ModelObject::sla_drain_holes via ProjectService.
  /// Returns true if a hole was placed.
  Q_INVOKABLE bool placeHollowPoint(int pickedSourceIndex, QVector3D rayOrigin, QVector3D rayDir);
  // AU-3 Brim Ears gizmo (对齐上游 GLGizmoBrimEars)
  float brimEarRadius() const;
  void setBrimEarRadius(float r);
  float brimEarsMaxAngle() const;
  void setBrimEarsMaxAngle(float v);
  float brimEarsDetectionLength() const;
  void setBrimEarsDetectionLength(float v);
  bool brimEarsOuterOnly() const;
  void setBrimEarsOuterOnly(bool on);
  int brimEarPointCount() const;
  bool brimEarsPainted() const;
  int brimEarsInvalidCount() const;
  QByteArray brimEarsMarkerData() const;
  /// Click placement (对齐上游 on_mouse): raycast the picked object; a click
  /// near an existing point toggles its selection, otherwise a new ear point
  /// is appended at the hit (object space). Undoable.
  Q_INVOKABLE bool placeBrimEarPoint(int pickedSourceIndex, QVector3D rayOrigin, QVector3D rayDir,
                                     int modifiers = 0);
  /// AU-3 review: point dragging (upstream on_dragging — hover point follows
  /// the mesh hit, z kept). Begun by a plain press on an existing point.
  Q_INVOKABLE void moveBrimEarPointDrag(QVector3D rayOrigin, QVector3D rayDir);
  Q_INVOKABLE void endBrimEarPointDrag();
  Q_INVOKABLE void selectAllBrimEarPoints();
  /// AU-3 review: right-click on an ear point selects only it and deletes
  /// (upstream RightDown with hover). Returns true when a point was hit —
  /// the bridge uses it to suppress the context menu for that click.
  Q_INVOKABLE bool rightClickBrimEarPoint(int pickedSourceIndex, QVector3D rayOrigin, QVector3D rayDir);
  /// AU-3 review: Ctrl+wheel radius step (upstream MouseWheelUp/Down with
  /// control_down: ±0.1 clamped [0.1, 100], live-applied to selected points,
  /// one undo entry per burst). steps is the signed notch count.
  Q_INVOKABLE void adjustBrimEarRadiusByWheel(int steps);
  /// Commit a pending radius burst as a single undo entry (upstream
  /// apply_radius_change on the next non-wheel action / slider release).
  Q_INVOKABLE void commitBrimEarRadiusChange();
  /// AU-3 review: rectangle select/deselect (upstream Shift/Alt drag +
  /// get_unobscured_idxs occlusion filter). Projects stored points through
  /// the given GL view/projection, keeps unoccluded hits inside `rect`
  /// (item-local pixels), selects (Shift) or deselects (Alt) them.
  Q_INVOKABLE void applyBrimEarRectSelection(QRectF rect, QSize viewportSize,
                                             QMatrix4x4 view, QMatrix4x4 projection,
                                             int modifiers);
  Q_INVOKABLE void deleteSelectedBrimEarPoints();
  Q_INVOKABLE void clearBrimEarPoints();
  Q_INVOKABLE void autoGenerateBrimEars();
  Q_INVOKABLE void setVariableLayerHeightQuality(float quality);
  Q_INVOKABLE void setVariableLayerHeightSmoothRadius(int radius);
  Q_INVOKABLE bool applyAdaptiveVariableLayerHeight(float quality = -1.0f);
  Q_INVOKABLE bool applySmoothVariableLayerHeight(int radius = -1, bool keepMin = false);
  Q_INVOKABLE bool resetVariableLayerHeight();
  Q_INVOKABLE bool sculptVariableLayerHeight(double zMm, double radiusMm, double deltaMm, bool commitUndo);
  Q_INVOKABLE void setVariableLayerHeightHoverZ(double zMm);
  Q_INVOKABLE QVariantList variableLayerHeightBands() const;
  Q_INVOKABLE QByteArray variableLayerHeightOverlayData() const;
  bool variableLayerHeightAvailable() const;
  bool variableLayerHeightHasProfile() const;
  double variableLayerHeightMinMm() const;
  double variableLayerHeightMaxMm() const;
  double variableLayerHeightDefaultMm() const;
  double variableLayerHeightObjectHeightMm() const;
  int variableLayerHeightEstimatedLayers() const;
  QVariantList variableLayerHeightSamples() const;
  float variableLayerHeightQuality() const { return m_variableLayerHeightQuality; }
  int variableLayerHeightSmoothRadius() const { return m_variableLayerHeightSmoothRadius; }
  double variableLayerHeightHoverZ() const { return m_variableLayerHeightHoverZ; }
  /// Upstream warning-link action: set this object's brim_type to "painted".
  Q_INVOKABLE void setBrimTypePainted();
  /// Rebuild markers/counts for the current selection (QML gizmo-enter call,
  /// mirrors refreshHollowMarkers). Also seeds the default ear radius from
  /// the merged config (initial_layer_line_width * 8, upstream
  /// get_brim_default_radius).
  Q_INVOKABLE void refreshBrimEarMarkers();
  /// AU-3 review: hover ghost preview (upstream render_hover_point). Raycast
  /// per move; hit shows a translucent disc at the current ear radius, miss
  /// clears. Never writes the model or the undo stack.
  Q_INVOKABLE void updateBrimEarHover(int pickedSourceIndex, QVector3D rayOrigin, QVector3D rayDir);
  Q_INVOKABLE void clearBrimEarHover();
  bool brimEarsHoverActive() const;
  // Simplify gizmo (对齐上游 GLGizmoSimplify)
  int simplifyWantedCount() const;
  void setSimplifyWantedCount(int count);
  float simplifyMaxError() const;
  void setSimplifyMaxError(float error);
  Q_INVOKABLE bool simplifySelected();
  /// GLGizmoAlignment commands (pin align_objects/distribute_objects):
  /// axis 0=X 1=Y(depth) 2=Z(height); kind 0=min 1=center 2=max.
  /// alignParent: parts to their parent box, objects to plate (X/Y only).
  Q_INVOKABLE bool alignSelected(int axis, int kind, bool alignParent);
  /// Instance-scoped selection (scene-tree instance rows / viewport picks):
  /// plain click replaces, Ctrl toggles. Empty = whole-object semantics.
  Q_INVOKABLE void selectViewportInstance(int sourceIndex, int instanceIndex, bool toggle, bool drag);
  Q_INVOKABLE void selectInstanceBySource(int sourceObjectIndex, int instanceIndex);
  Q_INVOKABLE void toggleInstanceSelectionBySource(int sourceObjectIndex, int instanceIndex);
  Q_INVOKABLE void selectInstance(int filteredObjectIndex, int instanceIndex);
  /// Selected (object,instance) pairs as "obj:inst" strings; empty = whole objects.
  Q_PROPERTY(QStringList selectedInstanceKeys READ selectedInstanceKeys NOTIFY selectionChanged)
  QStringList selectedInstanceKeys() const;
  Q_INVOKABLE bool distributeSelected(int axis);
  Q_INVOKABLE bool canAlignSelected(int kind, bool alignParent) const;
  Q_INVOKABLE bool canDistributeSelected() const;
  bool canAlignSelection() const { return canAlignSelected(0, false); }
  bool canAlignSelectionToParent() const { return canAlignSelected(1, true); }
  bool canDistributeSelection() const { return canDistributeSelected(); }
  /// Phase 240 (GIZ-06): upstream GLGizmoSimplify three-stage flow (start /
  /// preview / apply + cancel, GLGizmoSimplify.cpp process / close / apply).
  /// simplifyPreviewStart runs the decimation on a mesh COPY off the model
  /// (no mutation), exposing the resulting facet count via
  /// simplifyPreviewTriangleCount. simplifyPreviewApply commits through the
  /// existing simplifySelected() undo path; simplifyPreviewCancel discards.
  Q_INVOKABLE void simplifyPreviewStart();
  Q_INVOKABLE void simplifyPreviewApply();
  Q_INVOKABLE void simplifyPreviewCancel();
  /// True while the preview decimation job is in flight.
  bool simplifyPreviewRunning() const { return m_simplifyPreviewRunning; }
  /// Facet count after the last preview decimation (-1 = no preview).
  int simplifyPreviewTriangleCount() const { return m_simplifyPreviewTriangleCount; }
  /// True when a preview result is staged and Apply/Cancel is offered.
  bool simplifyPreviewValid() const { return m_simplifyPreviewTriangleCount >= 0; }
  /// True when real preview geometry is staged (pin init_model(result)).
  bool simplifyPreviewHasGeometry() const { return !m_simplifyPreviewMeshes.empty(); }
  Q_INVOKABLE int selectedObjectTriangleCount() const;
  // MMU segmentation gizmo (对齐上游 GLGizmoMmuSegmentation)
  int mmuSelectedExtruder() const;
  void setMmuSelectedExtruder(int idx);
  int mmuExtruderCount() const;
  QStringList mmuExtruderColors() const;
  Q_INVOKABLE bool clearMmuSegmentation();

  /// ── Drill gizmo properties (对齐上游 GLGizmoDrill) ──
  float drillRadius() const;
  void setDrillRadius(float r);
  float drillDepth() const;
  void setDrillDepth(float d);
  int drillShape() const;
  void setDrillShape(int s);
  int drillDirection() const;
  void setDrillDirection(int d);
  bool drillOneLayerOnly() const;
  void setDrillOneLayerOnly(bool v);
  Q_INVOKABLE bool drillSelected();

  /// ── Emboss gizmo properties (对齐上游 GLGizmoEmboss) ──
  QString embossText() const;
  void setEmbossText(const QString &t);
  float embossHeight() const;
  void setEmbossHeight(float h);
  float embossDepth() const;
  void setEmbossDepth(float d);
  /// Phase 144 (EMB-01): user-selected font path (empty = default arial.ttf).
  QString embossFontPath() const;
  void setEmbossFontPath(const QString &path);
  /// Phase 158 (EMBO-F01): style axes. boldness + italic map to upstream
  /// FontProp; use-surface + curve-projection are projection concepts persisted
  /// for round-trip (geometry deformation deferred — see header note above).
  float embossBoldness() const;
  void setEmbossBoldness(float b);
  bool embossItalic() const;
  void setEmbossItalic(bool i);
  bool embossUseSurface() const;
  void setEmbossUseSurface(bool u);
  bool embossCurveProjection() const;
  void setEmbossCurveProjection(bool c);
  /// Phase 158 (EMBO-F02): SVG depth-modifier (Z-scale; 1.0 = no change).
  float svgDepthModifier() const;
  void setSvgDepthModifier(float m);
  /// Phase 144 (EMB-01): enumerate system fonts (proxies ProjectService).
  Q_INVOKABLE QVariantList embossFontList() const;
  Q_INVOKABLE bool embossSelected();
  /// Phase 145 (EMB-03): async variant of embossSelected. Forwards inputs to
  /// ProjectService::addTextVolumeAsync. The result arrives via the
  /// embossVolumeAdded / embossVolumeFailed signals (which QML binds to).
  /// A second invocation auto-cancels the prior job.
  Q_INVOKABLE void embossSelectedAsync();
  Q_INVOKABLE void cancelEmboss();
  /// Phase 196 (FEAT-01): true while an async emboss job is in flight.
  bool embossRunning() const;
  /// Phase 240 (GIZ-06): in-place emboss editing (upstream GLGizmoEmboss
  /// edits the SELECTED text volume's TextConfiguration and re-generates
  /// its mesh in place instead of adding a new volume). Reads the selected
  /// volume's stored text configuration into the emboss* Q_PROPERTYs so the
  /// panel populates on selection. Returns true when the selected volume is
  /// a re-editable text volume and the configuration was loaded.
  Q_INVOKABLE bool loadEmbossFromSelectedVolume();
  /// Phase 240 (GIZ-06): true when the currently selected volume carries a
  /// TextConfiguration (panel switches to re-generate mode).
  bool embossEditingExistingVolume() const;
  /// Phase 240 (GIZ-06): re-generate the SELECTED text volume's mesh from
  /// the current emboss* Q_PROPERTYs (upstream GLGizmoEmboss in-place
  /// editing). Returns true when the volume was regenerated. When the
  /// selected volume is NOT a text volume this falls back to embossSelected
  /// (create mode) so the panel button keeps working in both modes.
  Q_INVOKABLE bool updateEmbossVolume();

  /// ── MeshBoolean gizmo properties (对齐上游 GLGizmoMeshBoolean) ──
  int booleanOperation() const; // 0=union, 1=diff, 2=intersect
  void setBooleanOperation(int op);
  /// Pin gizmo Delete-input checkboxes (GLGizmoMeshBoolean.hpp:93-94,
  /// both default false): delete the tool VOLUME after difference /
  /// intersection. Union always consumes the tool volume.
  bool booleanDeleteInputDiff() const { return m_booleanDeleteInputDiff; }
  void setBooleanDeleteInputDiff(bool v);
  bool booleanDeleteInputInter() const { return m_booleanDeleteInputInter; }
  void setBooleanDeleteInputInter(bool v);
  /// Gizmo picking state (pin SelectSource -> SelectTool clicks): picked
  /// source/tool volume (object+volume indices, -1 unset). The execute
  /// path prefers a complete picked pair over the legacy two-object
  /// selection fallback.
  int booleanSrcObjectIndex() const { return m_booleanSrcObjectIndex; }
  int booleanSrcVolumeIndex() const { return m_booleanSrcVolumeIndex; }
  int booleanToolObjectIndex() const { return m_booleanToolObjectIndex; }
  int booleanToolVolumeIndex() const { return m_booleanToolVolumeIndex; }
  bool booleanSelectingTool() const { return m_booleanSrcObjectIndex >= 0 && m_booleanToolObjectIndex < 0; }
  Q_INVOKABLE bool booleanPickVolume(int objectIndex, int volumeIndex);
  Q_INVOKABLE void cancelBooleanSelection();
  Q_INVOKABLE bool booleanExecute();

  /// ── Cut connector editing (upstream GLGizmoCut3D m_connectors_editing,
  /// riding the unified GizmoCut panel) ──
  bool advCutConnectors() const;
  void setAdvCutConnectors(bool v);
  /// Place a connector pin at the given rendered-world intersection of the
  /// pick ray with the real cut plane (upstream add_connector +
  /// unproject_on_cut_plane, GLGizmoCut.cpp:3880-3911/:3694; the viewport
  /// computes the plane hit and routes it through the bridge). The pin's axis
  /// aligns to the current cut axis; radius/height/type/style/shape come from
  /// the connector* properties. Returns true when placed.
  Q_INVOKABLE bool placeCutConnector(int pickedSourceIndex, QVector3D worldPlaneHit);
  /// Placed connector count on the selected object（面板显示）。
  Q_INVOKABLE int advancedCutConnectorCount() const;
  QByteArray advancedCutMarkerData() const;
  /// 5.2 batch B4: world-space pin base positions (one entry per pin, pin
  /// order) for the viewport's pin-proximity hit test and rect selection.
  QVariantList advancedCutConnectorWorldPositions() const;
  /// Rebuild pin markers on gizmo entry (called from QML
  /// onGizmoModeChanged), mirroring refreshHollowMarkers.
  Q_INVOKABLE void refreshAdvancedCutConnectors();
  /// Clear the selected object's connector pins.
  Q_INVOKABLE bool clearAdvancedCutConnectors();
  // ── 5.2 batch B4: per-pin selection / delete / bulk edit (upstream
  // m_selected + unselect_all_connectors / delete_selected_connectors /
  // apply_selected_connectors, GLGizmoCut.cpp:2400-2501/:3910-3985) ──
  /// Selected pin indices on the selected cut object (pin order).
  const QList<int> &advancedCutSelectedConnectors() const { return m_advancedCutSelectedConnectors; }
  int advancedCutSelectedConnectorCount() const { return m_advancedCutSelectedConnectors.size(); }
  /// Upstream is_selection_changed (GLGizmoCut.cpp:3945-3957): a plain click
  /// resets the selection to `index`; `additive` (Shift) selects without
  /// clearing; `remove` (Alt) deselects `index`.
  Q_INVOKABLE void selectCutConnector(int index, bool additive = false, bool remove = false);
  /// Select a set of pins (rect selection; additive=false replaces).
  Q_INVOKABLE void selectCutConnectorsInList(const QList<int> &indices, bool additive = false);
  Q_INVOKABLE void unselectAllCutConnectors();
  /// Upstream delete_selected_connectors (:3910-3931) as an undoable
  /// in-object snapshot ("Delete connector"); clears the selection, rebuilds
  /// markers, emits cutToolChanged.
  Q_INVOKABLE bool deleteSelectedCutConnectors();
  /// Upstream GLGizmoCut.cpp:2941 gate: the connector toggle needs planar
  /// mode, both halves kept, and no "Cut to parts".
  bool advCutConnectorsAvailable() const;
  // ── 5.2 batch B5: non-manifold prompt + real ModelVolume::repair (D3) ──
  int pendingNonManifoldVolumeCount() const { return int(m_pendingNonManifoldVolumes.size()); }
  /// Fired once per successful cut whose results carry open edges
  /// (upstream shows the prompt once per cut, GLGizmoCut.cpp:3653-3659).
  Q_INVOKABLE bool repairPendingNonManifoldCutResults();
  Q_INVOKABLE void dismissPendingNonManifoldCutResults();

  /// ── FaceDetector gizmo properties (对齐上游 GLGizmoFaceDetector) ──
  float faceDetectorAngle() const;
  int faceDetectorResultCount() const;
  void setFaceDetectorAngle(float a);
  Q_INVOKABLE bool detectFlatFaces();

  /// ── Text gizmo properties (对齐上游 GLGizmoText) ──
  QString textContent() const;
  void setTextContent(const QString &t);
  float textSize() const;
  void setTextSize(float s);
  Q_INVOKABLE bool addTextObject();
  /// "添加标准模型 > 文字" with nothing selected (append_menu_itemm_add_,
  /// ModelVolumeType::INVALID): a new text object ("浮雕文字", upstream
  /// _u8L("Embossed text")) on the context plate, selected, undoable.
  Q_INVOKABLE bool addTextObjectToContextPlate();
  /// "添加标准模型 > SVG" with nothing selected: the chosen SVG becomes a
  /// new object on the context plate (GLGizmoSVG::create_volume(INVALID)).
  Q_INVOKABLE bool addSvgObjectToContextPlate(const QString &filePath);

  /// ── SVG gizmo properties (对齐上游 GLGizmoSVG) ──
  QString svgFilePath() const;
  void setSvgFilePath(const QString &p);
  float svgScale() const;
  void setSvgScale(float s);
  Q_INVOKABLE bool importSVG();
  /// C10: file-import / drop entry for one .svg (upstream emboss_svg +
  /// load_files): with a selection the SVG becomes an embossed part of the
  /// selected object; without one it is imported as a new object on the
  /// current plate (Model::read_from_file -> load_svg), undoable.
  Q_INVOKABLE bool importSvgFile(const QString &filePath);
  /// When no model surface is hit, add an independent SVG at the bed point.
  Q_INVOKABLE int placeSvgAtBedPoint(const QString &svgPath, float bedX, float bedY);
  // Upstream GLGizmoSVG / EmbossJob::start_create_volume_on_surface_job:
  // attach a dropped SVG as a new part volume on the hit object's surface,
  // oriented along the hit face normal, with undo/redo via AddVolumeCommand.
  Q_INVOKABLE bool placeSvgOnSurface(const QString &svgPath,
                                     int objectIndex,
                                     int instanceIndex,
                                     const QVector3D &slicerPos,
                                     const QVector3D &slicerNormal);

  void setObjectPosX(float v);
  void setObjectPosY(float v);
  void setObjectPosZ(float v);
  // Phase 69: begin/end bracket a move-gizmo drag so undo sees one
  // TransformCommand for the whole drag, not one command per frame.
  Q_INVOKABLE void beginGizmoMoveDrag();
  Q_INVOKABLE void applyGizmoMoveDelta(float dx, float dy, float dz);
  Q_INVOKABLE void endGizmoMoveDrag();
  // VIEW-ARROW-NUDGE (upstream GLCanvas3D.cpp:3455-3470): relative bed-plane
  // translation of the whole selection; per-object TransformCommands merge
  // via mergeWith so key repeats collapse into one undo step.
  Q_INVOKABLE void nudgeSelectedObjects(double dxMm, double dyMm);
  Q_INVOKABLE void beginGizmoRotateDrag();
  Q_INVOKABLE void applyGizmoRotateDelta(int axis, float radians);
  Q_INVOKABLE void endGizmoRotateDrag();
  Q_INVOKABLE void beginGizmoScaleDrag();
  Q_INVOKABLE void applyGizmoScaleFactor(int axis, float factor);
  Q_INVOKABLE void endGizmoScaleDrag();
  void setObjectRotX(float v);
  void setObjectRotY(float v);
  void setObjectRotZ(float v);
  void setObjectScaleX(float v);
  void setObjectScaleY(float v);
  void setObjectScaleZ(float v);
  void setUniformScale(bool v);

  // Upstream GizmoObjectManipulation reset buttons
  // (update_reset_buttons_visibility / reset_rotation_value /
  // reset_scale_value, GizmoObjectManipulation.cpp). The rotation tool
  // records the selection's transform when it opens (GLGizmoRotate
  // set_init_rotation); "reset relative" restores that rotation+scale,
  // "reset to zero" clears the rotation only.
  Q_PROPERTY(bool canResetRotationToInitial READ canResetRotationToInitial NOTIFY transformChanged)
  Q_PROPERTY(bool canResetRotationToZero READ canResetRotationToZero NOTIFY transformChanged)
  Q_PROPERTY(bool canResetScale READ canResetScale NOTIFY transformChanged)
  bool canResetRotationToInitial() const;
  bool canResetRotationToZero() const;
  bool canResetScale() const;
  Q_INVOKABLE void captureRotateToolInitial();
  Q_INVOKABLE void resetObjectRotation(bool toInitial);
  Q_INVOKABLE void resetObjectScale();
  Q_INVOKABLE void applyScaleFactor(float factor);

  // Object list accessors (safe Q_INVOKABLE — no QVariantList)
  int objectCount() const;
  /// Phase 236 (DLG-03): backing store of the objectsOutsideBed Q_PROPERTY
  /// (populated by checkObjectsOutsideBed()).
  QVariantList objectsOutsideBed() const { return m_objectsOutsideBed; }
  QVariantList pendingObjColors() const;
  int pendingObjObjectIndex() const;
  QVariantMap objColorChoices() const;
  QVariantMap objColorMapping() const;
  int selectedObjectIndex() const;
  int selectedSourceObjectIndex() const;
  // PER-INSTANCE-SEL: getter backing the selectedInstanceIndex Q_PROPERTY.
  // Derived from the primary selected object + the primary instance key
  // (m_primarySelectedSourceIndex / m_primaryInstanceIndex + the
  // m_selectedInstanceKeysSet trust chain paintInstanceIndex already uses),
  // so every instance-scoped selection writer feeds it automatically and a
  // selection that drops the primary instance scope reads as -1.
  int selectedInstanceIndex() const;
  /// PER-INSTANCE-SEL: instance-scoped selection write. instanceIndex within
  /// [0, instanceCount(primary)) replaces the tree-instance selection with
  /// that single row; anything else (out of range / no selection / negative)
  /// clears the instance scope back to object-level. Emits the selection
  /// cluster either way when the state changed.
  void setSelectedInstanceIndex(int instanceIndex);
  /// Shared scene service accessor (read-only use from the transform-gizmo
  /// helpers and tests).
  ProjectService *projectService() const { return projectService_; }
  // UI requests run off the GUI thread. The synchronous entry points
  // return the final outcome to tool callers.
  Q_PROPERTY(bool meshRepairBusy READ meshRepairBusy NOTIFY meshRepairBusyChanged)
  bool meshRepairBusy() const { return bool(m_meshRepair); }
  Q_INVOKABLE void requestMeshRepair(bool cutResults);
  Q_INVOKABLE void cancelMeshRepair();
  Q_INVOKABLE bool repairSelectedObject();
  /// P15.11 (MULTICENTER): getter backing the selectedSourceObjectIndices
  /// Q_PROPERTY. Sorted ascending so the renderer's union AABB is order-stable
  /// across QML round-trips; empty when nothing is selected.
  QVariantList selectedSourceObjectIndices() const;
  int selectedObjectCount() const;
  /// Phase 198 (PHASE198): getter backing the selectedVolumeIndex Q_PROPERTY.
  int selectedVolumeIndex() const;
  /// P15.11 (SIDEBAR-LOCAL-AXES): getter backing the selectedHintLocalRotation
  /// Q_PROPERTY. Returns {rx, ry, rz} degrees (slic3r frame) for the primary
  /// selection -- instance rotation, or instance * volume rotation when a
  /// single volume is selected; {0, 0, 0} when nothing is selected.
  QVariantList selectedHintLocalRotation() const;
  int contextMenuFamily() const;
  int contextSourceObjectIndex() const;
  int contextVolumeIndex() const;
  int contextInstanceIndex() const;
  int contextPlateIndex() const;
  Q_INVOKABLE int synchronizeViewportContext(int targetKind,
                                             int sourceObjectIndex,
                                             int volumeIndex,
                                             int instanceIndex,
                                             int plateIndex);
  Q_INVOKABLE bool contextActionAvailable(const QString &action) const;
  Q_INVOKABLE QString objectName(int i) const;
  Q_INVOKABLE QString objectModuleName(int i) const;
  Q_INVOKABLE QString objectGroupLabel(int i) const;
  Q_INVOKABLE int objectGroupCount(int i) const;
  Q_INVOKABLE bool objectGroupExpanded(int i) const;
  Q_INVOKABLE void toggleObjectGroupExpanded(int i);
  Q_INVOKABLE bool objectExpanded(int i) const;
  Q_INVOKABLE void toggleObjectExpanded(int i);
  Q_INVOKABLE int objectVolumeCount(int i) const;
  Q_INVOKABLE int objectInstanceCount(int i) const;
  // PER-INSTANCE-SEL: source-index twin of objectInstanceCount(i) — that one
  // maps a FILTERED tree row through mapFilteredToSourceIndex, while the
  // viewport pick carries SOURCE indices directly.
  Q_INVOKABLE int objectInstanceCountForSource(int sourceIndex) const;
  Q_INVOKABLE QString objectVolumeName(int i, int volumeIndex) const;
  Q_INVOKABLE QString objectVolumeTypeLabel(int i, int volumeIndex) const;
  Q_INVOKABLE bool isVolumeSelected(int i, int volumeIndex) const;
  Q_INVOKABLE void selectVolume(int i, int volumeIndex);
  Q_INVOKABLE void toggleVolumeSelection(int i, int volumeIndex);
  /// Change volume type (对齐上游 GUI_ObjectList::load_generic_subobject type conversion)
  Q_INVOKABLE bool changeVolumeType(int newVolumeType);
  /// v2.5.3 Precise Seam Type picker (upstream set_volume_type with
  /// preserve_ps_subtype=false, GUI_Factories.cpp:1543-1549): sets one of
  /// the six subtypes (5..10) VERBATIM on the selected volume, so CENTER
  /// stays reachable on mixed-subtype selections.
  Q_INVOKABLE bool setVolumePreciseSeamSubtype(int subtype);
  /// Volume-level extruder assignment (对齐上游 ModelVolume::extruder_id)
  /// Returns -1 if inherit from object, 0+ for specific extruder
  Q_INVOKABLE int volumeExtruderId(int objectIndex, int volumeIndex) const;
  /// Set volume extruder. -1 = inherit, 0+ = specific extruder
  Q_INVOKABLE bool setVolumeExtruderId(int objectIndex, int volumeIndex, int extruderId);
  /// 从外部文件导入 volume（对齐上游 GUI_ObjectList::load_generic_subobject 文件加载）
  Q_INVOKABLE bool addVolumeFromFile(int objectIndex, const QString &filePath, int volumeType);
  /// 添加原始体 volume（对齐上游 create_mesh + add_volume）. size carries the
  /// size dialog's dimensions ({} -> built-in defaults); with undoable=true
  /// an ObjectSnapshotCommand("Add primitive") is captured before the
  /// mutation (upstream take_snapshot ordering: after the dialog confirms,
  /// before the object is touched). Default undoable=false keeps the
  /// non-interactive programmatic callers (AI tools, tests) byte-compatible;
  /// the interactive size-dialog flow passes true, and a cancelled dialog
  /// never calls this, so it leaves no undo entry.
  Q_INVOKABLE bool addPrimitive(int objectIndex, int primitiveType, int volumeType = 0,
                                const QVariantList &size = {}, bool undoable = false);
  /// 添加文字浮雕 volume（对齐上游 GLGizmoText）
  Q_INVOKABLE bool addTextVolume(int objectIndex, const QString &text);
  /// 添加 SVG 浮雕 volume（对齐上游 GLGizmoSVG）
  Q_INVOKABLE bool addSvgVolume(int objectIndex, const QString &svgFilePath);
  Q_INVOKABLE bool isObjectSelected(int i) const;
  Q_INVOKABLE bool objectPrintable(int i) const;
  Q_INVOKABLE void setObjectPrintable(int i, bool printable);
  Q_INVOKABLE void deleteObject(int i);
  Q_INVOKABLE void deleteSelectedObjects();
  Q_INVOKABLE void selectObject(int i);
  Q_INVOKABLE bool selectSourceObject(int sourceIndex);
  // 5.2 batch A1 (upstream NotificationManager.cpp:2717-2762 Jump-to):
  // exact-name -> source object index lookup over the project model mirror
  // (-1 when absent), and the conflict-banner entry that selects ALL
  // resolved names (both conflicted objects upstream) and reports whether
  // anything was selected.
  Q_INVOKABLE int sourceIndexForObjectName(const QString &name) const;
  Q_INVOKABLE bool selectObjectsByNames(const QStringList &names);
  Q_INVOKABLE void toggleObjectSelection(int i);
  // SEL-MODIFIERS-RECT (upstream GLCanvas3D.cpp:4152-4168, Ctrl+click removes
  // an already selected volume / adds a missed one additively): source-index
  // form of toggleObjectSelection() for the viewport pick path, which has no
  // filtered-list index to map.
  Q_INVOKABLE void toggleSourceObjectSelection(int sourceIndex);
  // SEL-MODIFIERS-RECT (upstream GLCanvas3D.cpp:4135, Alt+click switches the
  // click into volume selection mode, KBShortcutsDialog.cpp:235 "Alt+Left
  // mouse button = Select a part"): select one volume (part) of an object by
  // source index.
  Q_INVOKABLE void selectVolumeBySource(int sourceIndex, int volumeIndex);
  // OWzx (2026-11-11, X6 补全)：体行双击 = 缩放到该体（上游 zoom_to_selection
  // 的体级等价）。世界坐标 AABB 由体 mesh 经 instance 变换得到，以
  // volumeFitHint 属性暴露（QML 调 viewport3d.requestFitView）。返回值：
  // true = hint 已更新。
  Q_INVOKABLE bool zoomToVolume(int sourceIndex, int volumeIndex);
  Q_PROPERTY(QVector4D volumeFitHint READ volumeFitHint NOTIFY volumeFitHintChanged)
  QVector4D volumeFitHint() const { return m_volumeFitHint; }
  // 体拖拽重排 / 体重命名 —— X6 面板发起面，走 ProjectService 新服务面。
  Q_INVOKABLE bool moveVolume(int sourceObjectIndex, int fromIndex, int toIndex);
  Q_INVOKABLE bool renameVolume(int sourceObjectIndex, int volumeIndex,
                                const QString &newName);
  QVector4D m_volumeFitHint;
  // SEL-MODIFIERS-RECT: rubber-band rectangle selection backend. The viewport
  // resolves which visible source objects the screen rect hits (the upstream
  // GLSelectionRectangle::contains projection test) and forwards the raw press
  // modifiers + rect + contained source indices; this method owns the state
  // change (upstream _update_selection_from_hover, GLCanvas3D.cpp:9518-9600):
  // Shift rect replaces the selection (additive when Ctrl is held, :9576),
  // Alt rect removes the contained objects (:9588-9589), an empty Shift rect
  // clears the whole selection (:9522-9526). QML forwards opaquely.
  Q_INVOKABLE void selectObjectsInRect(int modifiers, const QRectF &rect,
                                       const QVariantList &containedSourceIndices);
  Q_INVOKABLE void clearObjectSelection();
  Q_INVOKABLE void selectAllVisibleObjects();
  Q_INVOKABLE void setSelectedObjectsPrintable(bool printable);
  Q_INVOKABLE void deleteSelection();
  /// 复制选中对象（对齐上游 Plater::clone_selection）
  Q_INVOKABLE void duplicateSelectedObjects();
  // ── CloneDialog flow (upstream Plater::clone_selection -> CloneDialog) ──
  /// Number of selected objects (upstream clone_selection's empty guard).
  Q_INVOKABLE int cloneSelectionCount() const;
  /// Opens the CloneDialog through the page shell: emits
  /// cloneDialogRequested() when the selection is cloneable. Every Clone
  /// entry (object context menu, Edit menu, Ctrl+K) routes here --
  /// upstream MainFrame.cpp:3252 / Plater.cpp:22528.
  Q_INVOKABLE void requestCloneDialog();
  /// Upstream CloneDialog OK path: one "Selection-clone" undo macro that
  /// duplicates each selected object N times (1..1000), selects the last
  /// round's clones and, with autoArrange, re-arranges the plate inside the
  /// same macro so a single Undo reverts clone + layout.
  Q_INVOKABLE bool cloneSelectedObjects(int copies, bool autoArrange);
  /// Whether cloning auto-arranges afterwards; persisted through
  /// AppSettingsService ("auto_arrange", upstream default true).
  Q_PROPERTY(bool cloneAutoArrangePreferred READ cloneAutoArrangePreferred
             WRITE setCloneAutoArrangePreferred NOTIFY cloneAutoArrangePreferredChanged)
  bool cloneAutoArrangePreferred() const;
  void setCloneAutoArrangePreferred(bool preferred);
  /// 剪贴板操作（对齐上游 Selection::copy_to_clipboard / paste_objects_from_clipboard）
  Q_INVOKABLE void copySelectedObjects();
  Q_INVOKABLE void pasteObjects();
  Q_INVOKABLE void cutSelectedObjects();
  /// 剪贴板是否有内容
  Q_PROPERTY(bool hasClipboardContent READ hasClipboardContent NOTIFY historyAndClipboardChanged)
  bool hasClipboardContent() const;
  /// 镜像选中对象（对齐上游 ModelInstance::set_mirror，同步真实模型）
  Q_INVOKABLE void mirrorSelectedObjects(int axis);
  /// 自动朝向（对齐上游 Plater::orient() / AutoOrienter）
  Q_INVOKABLE void autoOrientSelected();
  /// 拆分选中对象为独立对象（对齐上游 Plater::priv::split_object）
  Q_INVOKABLE void splitSelectedObject();
  /// 修复选中对象网格（对齐上游 MeshRepairDialog / fix_mesh）
  Q_INVOKABLE bool fixMeshSelected();
  /// 简化选中对象网格（对齐上游 GLGizmoSimplify — stub, needs simplify dialog）
  Q_INVOKABLE bool simplifyMeshSelected();
  // Phase 141 / DEBT-02: meshBooleanSelected() removed — was a no-op stub called only
  // by the orphaned "网格布尔运算" CxMenuItem. The real boolean path is the boolean
  // dialog → booleanExecute → ProjectService::meshBoolean.
  /// 按显式索引修改 volume 类型（对齐上游 GUI_ObjectList::load_generic_subobject）
  Q_INVOKABLE bool changeVolumeTypeByIndex(int objIdx, int volIdx, int newType);
  /// 重新从磁盘加载选中对象源文件（对齐上游 Plater::reload_from_disk）
  Q_INVOKABLE bool reloadSelectedFromDisk();
  /// 用 STL 文件替换选中 volume 的网格（对齐上游 GUI_ObjectList::load_subobject）
  Q_INVOKABLE bool replaceWithStl(const QString &path);
  /// 重新加载当前平板所有对象（对齐上游 Plater::reload_all_from_disk）
  Q_INVOKABLE bool reloadAllOnPlate(int plateIndex);
  /// 合并选中对象为单一多部件对象（对齐上游 GUI_ObjectList::assemble）
  Q_INVOKABLE bool assembleSelectedObjects();
  /// P16.2: merge all parts of the selected object into one mesh object
  /// (对齐上游 ObjectList::merge(false), GUI_ObjectList.cpp:2792-2810).
  Q_INVOKABLE bool mergeSelectedPartsToSingleObject();
  /// X3: part-menu "Mesh boolean" — real CSG combine of the context
  /// object's volumes into a new single-part object (对齐上游
  /// ObjectList::boolean, GUI_ObjectList.cpp:3294-3363; gate = can_mesh_
  /// boolean :3595-3603). Returns the combined object's index or -1.
  Q_INVOKABLE int booleanCombineSelectedParts();
  /// P16.4: Change Filament submenu (upstream MenuFactory::
  /// append_menu_item_change_filament GUI_Factories.cpp:1879-1961 +
  /// ObjectList::set_extruder_for_selected_items GUI_ObjectList.cpp:5622).
  /// extruder 0 = "Default"; 1..n = Filament n.
  /// F1 (R1C-10): plater colour chip -> slot filament preset colour; syncs
  /// the active-colour chain and notifies the swatch consumers.
  Q_INVOKABLE bool setFilamentColourForSlot(int slot, const QString &colour);
  Q_INVOKABLE int configFilamentCount() const;
  Q_INVOKABLE int objectExtruderId(int objectIndex) const;
  Q_INVOKABLE void setExtruderForSelectedItems(int extruder);
  /// P16.9: Flush Options submenu (upstream append_menu_items_flush_options,
  /// GUI_Factories.cpp:937-1028). optionIndex: 0=infill, 1=object, 2=support.
  Q_INVOKABLE bool flushOptionValue(int optionIndex) const;
  Q_INVOKABLE bool toggleFlushOption(int optionIndex);
  /// P16.9: Invalidate cut info (upstream has_selected_cut_object /
  /// invalidate_cut_info_for_selection, GUI_ObjectList.cpp:3033-3076).
  Q_INVOKABLE bool anySelectedObjectHasCutInfo() const;
  Q_INVOKABLE bool invalidateSelectedCutInfo();
  /// P16.11: per-instance printable (upstream itInstance toggle,
  /// ObjectList::toggle_printable_state GUI_ObjectList.cpp:5817-5866).
  /// X6: SOURCE object index addressing (scene-tree instance rows).
  Q_INVOKABLE bool instancePrintable(int sourceIndex, int instanceIndex) const;
  Q_INVOKABLE void toggleInstancePrintable(int sourceIndex, int instanceIndex);
  /// 将指定实例复制为独立对象（对齐上游 GUI_ObjectList::instance_to_object）
  Q_INVOKABLE bool instanceToObject(int instIdx);
  Q_INVOKABLE bool setSelectedInstanceCount(int count);
  Q_INVOKABLE bool addSelectedInstance();
  Q_INVOKABLE bool removeSelectedInstance();
  Q_INVOKABLE bool fillBedWithInstances();
  /// v5.11 gap-closure: rectangular array of the selected object (对齐上游
  /// instance-array). rows*cols instances on a grid with the given spacing.
  Q_INVOKABLE bool arraySelectedObject(int rows, int cols, float spacingX, float spacingY);
  Q_INVOKABLE bool arrangeObjectGrid(int rows, int cols, float spacingX, float spacingY);
  Q_INVOKABLE bool splitSelectedToObjects();
  Q_INVOKABLE bool splitSelectedToParts();
  Q_INVOKABLE bool exportSelectedObjects(const QString &outputPath,
                                         bool separateFiles = false,
                                         bool drcFormat = false);
  /// C9: upstream "Export all objects as (one) STL/DRC(s)" (MainFrame.cpp:2895-2906)
  /// exports EVERY model object on every plate and leaves the selection alone.
  Q_INVOKABLE bool exportAllObjects(const QString &outputPath, bool separateFiles, bool drcFormat);
  Q_INVOKABLE bool addFilesToContextPlate(const QStringList &filePaths);
  /// Phase 237 (VIEW-03): synchronous batch import into the CURRENT plate
  /// (upstream PlaterDropTarget::OnDropFiles -> Plater::load_files,
  /// Plater.cpp:2738-2767). Thin sibling of addFilesToContextPlate that
  /// targets currentPlateIndex instead of the context-menu plate.
  Q_INVOKABLE bool addFilesToCurrentPlate(const QStringList &filePaths);
  /// AU-grouping: multi-file import with the upstream grouping decision
  /// applied (singleObject = convert to one multi-part object; autoDrop
  /// drops instances to the bed, else authored Z is preserved). One
  /// "Import" undo entry; bad files are skipped and reported in statusText.
  Q_INVOKABLE bool addFilesToCurrentPlateGrouped(const QStringList &filePaths, bool singleObject,
                                                 bool autoDrop);
  /// Parametric CAD import & in-place rebuild (build123d MVP). Keeps
  /// SceneSnapshotCommand / CadParametricUpdateCommand undo parity, mesh cache
  /// refresh, and slice invalidation inside the ViewModel.
  void bindCadParametricService(OWzx::CadParametricService *cad);
  QList<int> ensureFilamentSlotsForCadColors(const QList<OWzx::CadColorPart> &colorParts,
                                             bool projectWasEmpty);
  int importCadParametricModel(const QString &stlPath, const QString &displayName,
                               int plateIndex = -1,
                               const QList<OWzx::CadColorPart> &colorParts = {});
  // ICadStagingHost (staged async CAD builds, 方案 1): imports via
  // importCadParametricModel so undo/selection/rebuild parity holds, shifting
  // X/Y onto a non-overlapping free spot for the current-plate case (or
  // falling back to a fresh plate when the bed has no room).
  int placeCadModelOnPlate(const QString &stlPath, const QString &displayName,
                           int plateIndex, bool onNewPlate,
                           const QList<OWzx::CadColorPart> &colorParts = {}) override;
  bool applyCadParametricMeshUpdate(int objectIndex, const QString &stlPath,
                                    const QString &cadId,
                                    OWzx::CadParametricService *cadService,
                                    const OWzx::CadBuildResult &buildResult);
  Q_INVOKABLE bool addHandyModelToContextPlate(const QString &modelId);
  Q_INVOKABLE bool addHandyModelToCurrentPlate(const QString &modelId);
  Q_INVOKABLE bool replaceAllOnContextPlate(const QStringList &filePaths);
  bool selectionAutoDrop() const;
  Q_INVOKABLE bool toggleSelectionAutoDrop();
  Q_INVOKABLE bool dropSelectedObjectsToBed();
  Q_INVOKABLE bool subdivideSelectedMesh();
  Q_INVOKABLE bool convertSelectedObjectUnits(int conversionType);
  Q_INVOKABLE bool copyContextProcessSettings();
  Q_INVOKABLE bool pasteContextProcessSettings();
  Q_INVOKABLE bool hasContextProcessSettingsClipboard() const;
  Q_INVOKABLE bool addPrimitiveToContextPlate(int type, const QVariantList &size = {},
                                              bool undoable = false);
  Q_INVOKABLE bool pasteToContextPlate();
  Q_INVOKABLE bool autoOrientContextPlate();
  /// 获取选中 volume 的类型枚举（对齐上游 ModelVolumeType）
  Q_INVOKABLE int getSelectedVolumeType() const;
  /// True when exactly one object is selected. The Qt6 viewport selection is
  /// object-level (always covers all instances), so this mirrors the upstream
  /// Selection::is_single_full_object gate used for the dynamic "Set as
  /// Individual Objects" label (GUI_Factories.cpp:891-892).
  Q_INVOKABLE bool selectionIsSingleFullObject() const;
  /// True when the selection context carries a PARAMETER_MODIFIER volume.
  /// Drives the Change Filament "Default" row, which upstream only appends
  /// when a modifier is among the selected items (GUI_Factories.cpp:2271-2278,
  /// loop start :2280).
  Q_INVOKABLE bool selectionHasModifierVolume() const;
  /// 添加原始几何体到当前平板（对齐上游 create_mesh + add_volume）. size
  /// carries the size dialog's dimensions ({} -> built-in defaults); with
  /// undoable=true a SceneSnapshotCommand("Add Primitive") is captured
  /// before the mutation (upstream load_shape_object ordering). Default
  /// undoable=false keeps the non-interactive programmatic callers
  /// byte-compatible; the interactive size-dialog flow passes true.
  Q_INVOKABLE bool addPrimitiveToPlate(int type, const QVariantList &size = {},
                                       bool undoable = false);
  /// Size-dialog support (upstream primitive_size_fields / primitive_size,
  /// GUI_ObjectList.cpp:2511-2568): per-type field rows with the bed
  /// default overlaid by the saved size; the uniform-scale ratio math;
  /// the enable_primitive_size_dialog preference; and the remembered-size
  /// store. All rules live here so QML stays presentation-only.
  Q_INVOKABLE QVariantList primitiveSizeFields(int type) const;
  Q_INVOKABLE QVariantList computeUniformScaledPrimitiveSize(int changedIndex, double newValue,
                                                             const QVariantList &lastValidValues) const;
  Q_INVOKABLE bool primitiveSizeDialogEnabled() const;
  Q_INVOKABLE void setPrimitiveSizeDialogEnabled(bool enabled);
  Q_INVOKABLE void savePrimitiveSizeDefault(int type, const QVariantList &values);
  /// AppSettingsService for the preferences above; optional so plain
  /// test/service builds fall back to the built-in defaults.
  void setAppSettingsService(AppSettingsService *settings);
  Q_INVOKABLE bool addFilamentSlot();
  /// 删除指定耗材槽位（对齐上游 filament slot management）
  Q_INVOKABLE bool deleteFilamentSlot(int index);
  /// v2.5.3 B4 (混色): create (slot == -1) / edit (slot >= 0) a virtual
  /// mixed filament through ConfigViewModel::commitMixedFilamentSlot, then
  /// refresh the plater colour mirror + paint swatches the same way the
  /// per-slot colour edit does (validation errors return {ok:false,...}).
  Q_INVOKABLE QVariantMap commitMixedFilamentSlot(int slot, const QVariantMap &draft);
  bool addMixedFilamentRolls(int templateSlot, const QStringList &colors);
  /// 合并两个耗材槽位的预设（对齐上游 filament slot merge）
  Q_INVOKABLE bool mergeFilamentSlots(int from, int to);
  Q_INVOKABLE void fixMeshForObject(int i);
  Q_INVOKABLE void exportObjectAsStl(int i);
  /// 扁平平放（对齐上游 GLGizmoFlatten）— 将选中对象最大面朝下
  Q_INVOKABLE void flattenSelected();
  /// Phase 240 (GIZ-03): flatten face pick. Runs the stage-2 SceneRaycaster
  /// pick over the stage-1 survivor, then rotates the object so the picked
  /// facet's world normal faces DOWN (upstream GLGizmoFlatten::on_mouse
  /// LeftDown -> Selection::flattening_rotate, GLGizmoFlatten.cpp:22-38 +
  /// Selection.cpp:1293-1310). Offset is preserved (upstream keeps the
  /// offset matrix). Pushed as one TransformCommand (undoable, mirrors the
  /// upstream do_rotate "Gizmo-Place on Face" snapshot). Returns true when a
  /// facet was hit and the rotation applied.
  Q_INVOKABLE bool flattenPickFace(int pickedSourceIndex,
                                   QVector3D worldOrigin, QVector3D worldDirection);
  /// Phase 240 (GIZ-03): flatten hover pick. Same stage-2 pick, but instead
  /// of rotating it refreshes the hovered-facet highlight stream
  /// (flattenHoverData) that the renderer paints (upstream m_hover_id plane
  /// recolor, GLGizmoFlatten.cpp:107). No-op highlight clear on miss.
  Q_INVOKABLE void flattenHoverPick(int pickedSourceIndex,
                                    QVector3D worldOrigin, QVector3D worldDirection);
  /// Phase 240 (GIZ-03): hovered-facet highlight byte stream for the RHI
  /// overlay renderer. Wire format mirrors hollowMarkerData: header
  /// [int32 vertexCount] then vertexCount * [float x,y,z] world-space
  /// triangle soup (9 floats per highlighted facet). Empty when no hover.
  /// NOTIFY stateChanged (refreshed by flattenHoverPick).
  QByteArray flattenHoverData() const;
  /// Phase 240 (GIZ-03): pure math helper for the flatten rotation (unit
  /// testable headless). Given the object's current Euler XYZ rotation
  /// (degrees) and a WORLD-space facet normal, returns the new Euler XYZ
  /// rotation (degrees) that rotates the object so the normal faces down
  /// (-Z). Upstream math: tnormal = world normal (Selection.cpp:1299-1301);
  /// R_new = Quaterniond().setFromTwoVectors(tnormal, -UnitZ) * R_old
  /// (Selection.cpp:1303-1305). Implemented with QMatrix4x4/QQuaternion so
  /// it compiles without HAS_LIBSLIC3R.
  static QVector3D flattenRotationForNormal(const QVector3D &oldRotationDeg,
                                            const QVector3D &worldNormal);
  /// Unified cut execution (upstream GLGizmoCut3D perform_cut): validates
  /// canPerformCut, then dispatches on the panel state -- cutMode == 1 runs
  /// the tongue-and-groove cut, placed connector pins run the connector cut,
  /// otherwise the plane cut (with the interactive tilt when any cutRotation*
  /// is non-zero). QML binds the execute button here and never picks the
  /// method itself.
  Q_INVOKABLE bool performCut();
  /// Execute gate mirroring upstream can_perform_cut (GLGizmoCut.cpp
  /// :3422-3434): needs exactly one selected object, refuses while connector
  /// editing is on or the effective groove parameters are invalid
  /// (has_valid_groove).
  Q_PROPERTY(bool canPerformCut READ canPerformCut NOTIFY cutToolChanged)
  bool canPerformCut() const;
  /// 5.2 batch B6 contour selection (upstream m_part_selection lifecycle).
  /// toggleCutContourAtPart lazily builds the classification for the current
  /// object + cut plane frame, then flips the part's side flag. Returns
  /// whether the state changed.
  Q_INVOKABLE bool toggleCutContourAtPart(int partIdx);
  /// Viewport right-click entry (upstream GLGizmoCut.cpp:438-446): raycast
  /// the parts under the scene-frame ray, flip the nearest hit. Returns
  /// false (no toggle) on a miss so the context menu keeps its behavior.
  Q_INVOKABLE bool toggleCutContourByRay(QVector3D rayOriginScene,
                                         QVector3D rayDirScene,
                                         int objectIndex);
  /// Per-part selected-state read (tests + future UI).
  Q_INVOKABLE bool cutContourPartSelected(int partIdx) const;
  /// Drops the contour selection + overlay (upstream reset_cut_by_contours).
  Q_INVOKABLE void resetCutContourSelection();
  /// Lazily builds the selection for the primary selected object at the
  /// current cut plane frame; keeps an existing valid selection. Exposed as
  /// a plain method (not INVOKABLE): QML builds only via the toggles.
  bool ensureCutContourSelection();
  /// True when the live selection exists for exactly this object and the
  /// current cut-plane frame (the structural freshness contract).
  /// `ignorePlaneFlip` lets the flip transition itself check freshness
  /// BEFORE the stored flip flag is updated (the flip turns the selection
  /// over instead of dropping it -- upstream flip_cut_plane tail).
  bool cutContourStateCurrent(int objectIndex,
                              bool ignorePlaneFlip = false) const;
  bool cutContourActive() const;
  bool cutContourIsOneObject() const;
  int cutContourPartCount() const;
  int cutContourSelectedCount() const;
  QByteArray cutContourOverlayData() const;
  /// Phase 240 (GIZ-04): interactive cut-plane tilt (upstream GLGizmoCut3D
  /// rotation grabbers, GLGizmoCut.cpp:1635-1644). Euler XYZ degrees applied
  /// on top of the base axis alignment; any non-zero tilt routes performCut
  /// through the rotated-plane cut.
  Q_PROPERTY(float cutRotationX READ cutRotationX WRITE setCutRotationX NOTIFY cutToolChanged)
  Q_PROPERTY(float cutRotationY READ cutRotationY WRITE setCutRotationY NOTIFY cutToolChanged)
  Q_PROPERTY(float cutRotationZ READ cutRotationZ WRITE setCutRotationZ NOTIFY cutToolChanged)
  float cutRotationX() const { return m_cutRotationX; }
  float cutRotationY() const { return m_cutRotationY; }
  float cutRotationZ() const { return m_cutRotationZ; }
  // 5.2 batch B6: a tilt change moves the cut plane frame, so the contour
  // selection resets with it (upstream reset_cut_by_contours).
  void setCutRotationX(float v) { if (!qFuzzyCompare(m_cutRotationX, v)) { m_cutRotationX = v; resetCutContourState(); emit cutToolChanged(); } }
  void setCutRotationY(float v) { if (!qFuzzyCompare(m_cutRotationY, v)) { m_cutRotationY = v; resetCutContourState(); emit cutToolChanged(); } }
  void setCutRotationZ(float v) { if (!qFuzzyCompare(m_cutRotationZ, v)) { m_cutRotationZ = v; resetCutContourState(); emit cutToolChanged(); } }
  /// 切割平面属性（对齐上游 GLGizmoCut 控制面板）
  Q_PROPERTY(int cutAxis READ cutAxis WRITE setCutAxis NOTIFY cutToolChanged)
  Q_PROPERTY(qreal cutPosition READ cutPosition WRITE setCutPosition NOTIFY cutToolChanged)
  Q_PROPERTY(int cutKeepMode READ cutKeepMode WRITE setCutKeepMode NOTIFY cutToolChanged)
  // RG-R4-02 (F8-e) + 5.2 batch B2: the upstream After-cut group
  // (GLGizmoCut.cpp:3011-3013 render_part_action_line) as per-half
  // Place on cut / Flip flags with per-row enable gates.
  Q_PROPERTY(bool cutPlaceOnCutUpper READ cutPlaceOnCutUpper WRITE setCutPlaceOnCutUpper NOTIFY cutToolChanged)
  Q_PROPERTY(bool cutPlaceOnCutLower READ cutPlaceOnCutLower WRITE setCutPlaceOnCutLower NOTIFY cutToolChanged)
  Q_PROPERTY(bool cutFlipUpper READ cutFlipUpper WRITE setCutFlipUpper NOTIFY cutToolChanged)
  Q_PROPERTY(bool cutFlipLower READ cutFlipLower WRITE setCutFlipLower NOTIFY cutToolChanged)
  Q_PROPERTY(bool cutUpperActionEnabled READ cutUpperActionEnabled NOTIFY cutToolChanged)
  Q_PROPERTY(bool cutLowerActionEnabled READ cutLowerActionEnabled NOTIFY cutToolChanged)
  Q_PROPERTY(bool cutToParts READ cutToParts WRITE setCutToParts NOTIFY cutToolChanged)
  /// 切割连接器设置（对齐上游 GLGizmoCut connector type/shape/size）
  Q_PROPERTY(int cutMode READ cutMode WRITE setCutMode NOTIFY cutToolChanged)
  Q_PROPERTY(int connectorType READ connectorType WRITE setConnectorType NOTIFY cutToolChanged)
  Q_PROPERTY(int connectorStyle READ connectorStyle WRITE setConnectorStyle NOTIFY cutToolChanged)
  Q_PROPERTY(int connectorShape READ connectorShape WRITE setConnectorShape NOTIFY cutToolChanged)
  Q_PROPERTY(float connectorSize READ connectorSize WRITE setConnectorSize NOTIFY cutToolChanged)
  /// v5.12 gap-closure: independent groove params (override connectorSize defaults)
  Q_PROPERTY(float grooveDepth READ grooveDepth WRITE setGrooveDepth NOTIFY cutToolChanged)
  Q_PROPERTY(float grooveWidth READ grooveWidth WRITE setGrooveWidth NOTIFY cutToolChanged)
  Q_PROPERTY(float grooveFlapsAngle READ grooveFlapsAngle WRITE setGrooveFlapsAngle NOTIFY cutToolChanged)
  /// 5.2 batch B3: multi-slot groove params (upstream Count/Gap/Groove Angle).
  Q_PROPERTY(int cutGrooveCount READ cutGrooveCount WRITE setCutGrooveCount NOTIFY cutToolChanged)
  Q_PROPERTY(double cutGrooveGap READ cutGrooveGap WRITE setCutGrooveGap NOTIFY cutToolChanged)
  Q_PROPERTY(double cutGrooveAngle READ cutGrooveAngle WRITE setCutGrooveAngle NOTIFY cutToolChanged)
  Q_PROPERTY(float connectorDepth READ connectorDepth WRITE setConnectorDepth NOTIFY cutToolChanged)
  /// 测量拾取模式（对齐上游 GLGizmoMeasure feature/point selection）
  Q_PROPERTY(int measureSelectionMode READ measureSelectionMode WRITE setMeasureSelectionMode NOTIFY selectionChanged)
  /// 支撑绘制设置（对齐上游 GLGizmoFdmSupports）
  // Phase 122/123 (PAINT-04/05): which paint kind is active so paintAtFacet
  // can route the write-back to the correct ModelVolume FacetsAnnotation member
  // (0=Support->supported_facets, 1=Seam->seam_facets, 2=Mmu->mmu_segmentation_facets).
  // QML sets this when switching gizmo (GizmoSupportPaint=6->0, GizmoSeamPaint=7->1, GizmoMmuSegmentation=10->2).
  Q_PROPERTY(int activePaintKind READ activePaintKind WRITE setActivePaintKind NOTIFY paintDataChanged)
  // ── B5-A: texture displacement surface ─────────────────────────────────
  // Layer summaries for the active texture target, in slot (blend) order.
  // Metadata only -- image bytes never cross this boundary.
  Q_PROPERTY(QVariantList textureDisplacementLayers READ textureDisplacementLayers NOTIFY textureDisplacementChanged)
  // The layer slot Paint Kind 4 strokes target (0..7). Switching also emits
  // paintDataChanged so the overlay re-syncs to the new slot's mask.
  Q_PROPERTY(int activeTextureLayerIndex READ activeTextureLayerIndex WRITE setActiveTextureLayerIndex NOTIFY activeTextureLayerChanged)
  // Job cluster: busy/progress/status share one fine-grained carrier
  // (jobStateChanged from the service), NOT the coarse stateChanged.
  Q_PROPERTY(bool textureDisplacementBusy READ textureDisplacementBusy NOTIFY textureDisplacementJobChanged)
  Q_PROPERTY(double textureDisplacementProgress READ textureDisplacementProgress NOTIFY textureDisplacementJobChanged)
  Q_PROPERTY(QString textureDisplacementStatus READ textureDisplacementStatus NOTIFY textureDisplacementJobChanged)
  Q_PROPERTY(QString textureDisplacementError READ textureDisplacementError NOTIFY textureDisplacementJobChanged)
  // B5-B preview surface selector + light shader knobs (the mesh itself
  // travels the C++ TexturePreviewBus, never these bindings).
  Q_PROPERTY(int texturePreviewMode READ texturePreviewMode WRITE setTexturePreviewMode NOTIFY texturePreviewChanged)
  Q_PROPERTY(QVariantList texturePreviewUniforms READ texturePreviewUniforms NOTIFY texturePreviewChanged)
  Q_PROPERTY(int texturePreviewObject READ texturePreviewObject NOTIFY texturePreviewChanged)
  Q_PROPERTY(int texturePreviewVolume READ texturePreviewVolume NOTIFY texturePreviewChanged)
  Q_PROPERTY(int supportPaintTool READ supportPaintTool WRITE setSupportPaintTool NOTIFY paintDataChanged)
  Q_PROPERTY(int supportPaintCursorType READ supportPaintCursorType WRITE setSupportPaintCursorType NOTIFY paintDataChanged)
  Q_PROPERTY(int supportPaintToolType READ supportPaintToolType WRITE setSupportPaintToolType NOTIFY paintDataChanged)
  Q_PROPERTY(float supportPaintCursorRadius READ supportPaintCursorRadius WRITE setSupportPaintCursorRadius NOTIFY paintDataChanged)
  Q_PROPERTY(float supportPaintAngleThreshold READ supportPaintAngleThreshold WRITE setSupportPaintAngleThreshold NOTIFY paintDataChanged)
  Q_PROPERTY(float supportPaintSmartFillAngle READ supportPaintSmartFillAngle WRITE setSupportPaintSmartFillAngle NOTIFY paintDataChanged)
  Q_PROPERTY(float supportPaintGapArea READ supportPaintGapArea WRITE setSupportPaintGapArea NOTIFY paintDataChanged)
  // PAINT-MMU-TOOLS: the MMU gizmo's own tool chip (0=Brush, 1=BucketFill,
  // 3=GapFill, 4=HeightRange; upstream GLGizmoMmuSegmentation m_current_tool
  // Triangle/Fill/HeightRange/GapFill icons) + the bucket-fill edge-detection
  // checkbox (m_detect_geometry_edge) + the height-range band span
  // (m_cursor_height, 0.1..8 step 0.2). mmuPaintTool changes also emit
  // paintDataChanged so the -3 gap-fragment preview follows the chip.
  Q_PROPERTY(int mmuPaintTool READ mmuPaintTool WRITE setMmuPaintTool NOTIFY paintDataChanged)
  Q_PROPERTY(bool mmuBucketEdgeDetection READ mmuBucketEdgeDetection WRITE setMmuBucketEdgeDetection NOTIFY paintDataChanged)
  Q_PROPERTY(float paintHeightRange READ paintHeightRange WRITE setPaintHeightRange NOTIFY paintDataChanged)
  // Moving the section changes the uniform, never the painted facet stream.
  Q_PROPERTY(double paintClippingPosition READ paintClippingPosition WRITE setPaintClippingPosition NOTIFY paintClippingPositionChanged)
  /// PAINT-ALT-WHEEL-CLIP: active instance origin+radius (xyz,w) in the
  /// render/GL world frame; all clipping consumers share this published value.
  Q_PROPERTY(int activePaintInstanceIndex READ activePaintInstanceIndex NOTIFY selectionChanged)
  Q_PROPERTY(QVector4D paintClipAnchor READ paintClipAnchor NOTIFY paintClipAnchorChanged)
  Q_PROPERTY(bool supportPaintOnOverhangsOnly READ supportPaintOnOverhangsOnly WRITE setSupportPaintOnOverhangsOnly NOTIFY paintDataChanged)
  /// Phase 240 (GIZ-02): overhang filter angle (see supportPaintOverhangAngle).
  Q_PROPERTY(float supportPaintOverhangAngle READ supportPaintOverhangAngle WRITE setSupportPaintOverhangAngle NOTIFY paintDataChanged)
  Q_PROPERTY(bool supportEnable READ supportEnable WRITE setSupportEnable NOTIFY paintDataChanged)
  Q_PROPERTY(int supportType READ supportType WRITE setSupportType NOTIFY paintDataChanged)
  /// 支撑绘制数据（对齐上游 GLGizmoFdmSupports paint state）
  Q_PROPERTY(int enforcedSupportCount READ enforcedSupportCount NOTIFY paintDataChanged)
  Q_PROPERTY(int blockedSupportCount READ blockedSupportCount NOTIFY paintDataChanged)
  Q_PROPERTY(int totalPaintedTriangleCount READ totalPaintedTriangleCount NOTIFY paintDataChanged)
  // Phase 121 (PAINT-02/OV-04): MMU per-extruder filament colors so the overlay
  // renderer can map ExtruderN -> a real color (mirrors PreviewViewModel::
  // extruderColor, upstream 8-color cycle). Exposed as a hex-string list so QML
  // + the renderer both decode with QColor(hex). NOTIFY paintDataChanged keeps
  // it in lockstep with the overlay stream.
  Q_PROPERTY(QVariantList extrudersColors READ extrudersColors NOTIFY paintDataChanged)
  /// 缝线绘制设置（对齐上游 GLGizmoSeam）
  Q_PROPERTY(int seamPaintTool READ seamPaintTool WRITE setSeamPaintTool NOTIFY paintDataChanged)
  Q_PROPERTY(float seamPaintCursorRadius READ seamPaintCursorRadius WRITE setSeamPaintCursorRadius NOTIFY paintDataChanged)
  Q_PROPERTY(bool seamPaintOnOverhangsOnly READ seamPaintOnOverhangsOnly WRITE setSeamPaintOnOverhangsOnly NOTIFY paintDataChanged)
  /// P11.B2.3 笔刷拖动轴锁（对齐上游 GLGizmoPainterBase m_vertical_only/
  /// m_horizontal_only）：0=关，1=垂直（锁屏幕 X），2=水平（锁屏幕 Y）。
  /// 单值天然互斥，等价上游 MMU 面板两个复选框的联动行为。
  Q_PROPERTY(int paintLockAxis READ paintLockAxis WRITE setPaintLockAxis NOTIFY paintDataChanged)
  /// SLA 空洞标记设置（对齐上游 GLGizmoHollow）
  Q_PROPERTY(bool hollowEnabled READ hollowEnabled WRITE setHollowEnabled NOTIFY hollowToolChanged)
  Q_PROPERTY(float hollowHoleRadius READ hollowHoleRadius WRITE setHollowHoleRadius NOTIFY hollowToolChanged)
  Q_PROPERTY(float hollowHoleHeight READ hollowHoleHeight WRITE setHollowHoleHeight NOTIFY hollowToolChanged)
  Q_PROPERTY(float hollowOffset READ hollowOffset WRITE setHollowOffset NOTIFY hollowToolChanged)
  Q_PROPERTY(float hollowQuality READ hollowQuality WRITE setHollowQuality NOTIFY hollowToolChanged)
  Q_PROPERTY(float hollowClosingDistance READ hollowClosingDistance WRITE setHollowClosingDistance NOTIFY hollowToolChanged)
  Q_PROPERTY(int hollowHoleCount READ hollowHoleCount NOTIFY hollowToolChanged)
  /// Drain-hole marker geometry for the renderer (对齐上游 GLGizmoHollow point
  /// rendering). A packed vertex byte stream (world-space small-disc per hole)
  /// consumed by RhiViewportRenderer. Refreshed whenever holes change.
  Q_PROPERTY(QByteArray hollowMarkerData READ hollowMarkerData NOTIFY hollowDataChanged)
  /// AU-3 Brim Ears gizmo (对齐上游 GLGizmoBrimEars): painted ear radius for
  /// new points, auto-generate angle/detection parameters, point count, and
  /// the world-space marker disc stream for the renderer.
  Q_PROPERTY(float brimEarRadius READ brimEarRadius WRITE setBrimEarRadius NOTIFY brimEarsToolChanged)
  Q_PROPERTY(float brimEarsMaxAngle READ brimEarsMaxAngle WRITE setBrimEarsMaxAngle NOTIFY brimEarsToolChanged)
  Q_PROPERTY(float brimEarsDetectionLength READ brimEarsDetectionLength WRITE setBrimEarsDetectionLength NOTIFY brimEarsToolChanged)
  Q_PROPERTY(bool brimEarsOuterOnly READ brimEarsOuterOnly WRITE setBrimEarsOuterOnly NOTIFY brimEarsToolChanged)
  Q_PROPERTY(int brimEarPointCount READ brimEarPointCount NOTIFY brimEarsToolChanged)
  Q_PROPERTY(bool brimEarsPainted READ brimEarsPainted NOTIFY brimEarsToolChanged)
  Q_PROPERTY(int brimEarsInvalidCount READ brimEarsInvalidCount NOTIFY brimEarsToolChanged)
  Q_PROPERTY(QByteArray brimEarsMarkerData READ brimEarsMarkerData NOTIFY brimEarsDataChanged)
  Q_PROPERTY(bool brimEarsHoverActive READ brimEarsHoverActive NOTIFY brimEarsToolChanged)
  /// 网格简化设置（对齐上游 GLGizmoSimplify）
  Q_PROPERTY(int simplifyWantedCount READ simplifyWantedCount WRITE setSimplifyWantedCount NOTIFY meshToolChanged)
  Q_PROPERTY(float simplifyMaxError READ simplifyMaxError WRITE setSimplifyMaxError NOTIFY meshToolChanged)
  /// MMU 多耗材分段设置（对齐上游 GLGizmoMmuSegmentation）
  Q_PROPERTY(int mmuSelectedExtruder READ mmuSelectedExtruder WRITE setMmuSelectedExtruder NOTIFY paintDataChanged)
  Q_PROPERTY(int mmuExtruderCount READ mmuExtruderCount NOTIFY sliceReadinessChanged)
  /// Configured filament colours for the MMU swatches (对齐上游
  /// m_extruders_colors). Bound from ProjectService::plateFilamentColours
  /// instead of hard-coded Theme constants.
  Q_PROPERTY(QStringList mmuExtruderColors READ mmuExtruderColors NOTIFY sliceReadinessChanged)
  /// Drill 设置（对齐上游 GLGizmoDrill）
  Q_PROPERTY(float drillRadius READ drillRadius WRITE setDrillRadius NOTIFY meshToolChanged)
  Q_PROPERTY(float drillDepth READ drillDepth WRITE setDrillDepth NOTIFY meshToolChanged)
  Q_PROPERTY(int drillShape READ drillShape WRITE setDrillShape NOTIFY meshToolChanged)
  Q_PROPERTY(int drillDirection READ drillDirection WRITE setDrillDirection NOTIFY meshToolChanged)
  Q_PROPERTY(bool drillOneLayerOnly READ drillOneLayerOnly WRITE setDrillOneLayerOnly NOTIFY meshToolChanged)
  /// Emboss 设置（对齐上游 GLGizmoEmboss）
  Q_PROPERTY(QString embossText READ embossText WRITE setEmbossText NOTIFY meshToolChanged)
  Q_PROPERTY(float embossHeight READ embossHeight WRITE setEmbossHeight NOTIFY meshToolChanged)
  Q_PROPERTY(float embossDepth READ embossDepth WRITE setEmbossDepth NOTIFY meshToolChanged)
  /// Phase 144 (EMB-01): user-selected font path (empty = default system font).
  Q_PROPERTY(QString embossFontPath READ embossFontPath WRITE setEmbossFontPath NOTIFY meshToolChanged)
  /// Phase 158 (EMBO-F01): style axes. boldness + italic map to upstream
  /// FontProp fields and reach text2shapes; use-surface + curve-projection are
  /// projection concepts persisted into TextConfiguration for round-trip
  /// (geometry deformation deferred — upstream Emboss.hpp has no ProjectCurve).
  Q_PROPERTY(float embossBoldness READ embossBoldness WRITE setEmbossBoldness NOTIFY meshToolChanged)
  Q_PROPERTY(bool embossItalic READ embossItalic WRITE setEmbossItalic NOTIFY meshToolChanged)
  Q_PROPERTY(bool embossUseSurface READ embossUseSurface WRITE setEmbossUseSurface NOTIFY meshToolChanged)
  Q_PROPERTY(bool embossCurveProjection READ embossCurveProjection WRITE setEmbossCurveProjection NOTIFY meshToolChanged)
  /// Phase 196 (FEAT-01): true while an async emboss job is in flight.
  /// QML binds this to a spinner (CxBusyIndicator) so the user sees feedback
  /// during async text generation. Set true on embossSelectedAsync() start,
  /// false on embossVolumeAdded/embossVolumeFailed.
  Q_PROPERTY(bool embossRunning READ embossRunning NOTIFY embossRunningChanged)
  /// Phase 158 (EMBO-F02): SVG depth-modifier (Z-scale on the imported mesh;
  /// 1.0 = no change). Forwarded via importSVG() → addSvgVolume(idx, path, dz).
  Q_PROPERTY(float svgDepthModifier READ svgDepthModifier WRITE setSvgDepthModifier NOTIFY meshToolChanged)
  /// MeshBoolean 设置（对齐上游 GLGizmoMeshBoolean）
  Q_PROPERTY(int booleanOperation READ booleanOperation WRITE setBooleanOperation NOTIFY meshToolChanged)
  Q_PROPERTY(bool booleanDeleteInputDiff READ booleanDeleteInputDiff WRITE setBooleanDeleteInputDiff NOTIFY meshToolChanged)
  Q_PROPERTY(int booleanSrcObjectIndex READ booleanSrcObjectIndex NOTIFY meshToolChanged)
  Q_PROPERTY(int booleanSrcVolumeIndex READ booleanSrcVolumeIndex NOTIFY meshToolChanged)
  Q_PROPERTY(int booleanToolObjectIndex READ booleanToolObjectIndex NOTIFY meshToolChanged)
  Q_PROPERTY(int booleanToolVolumeIndex READ booleanToolVolumeIndex NOTIFY meshToolChanged)
  Q_PROPERTY(bool booleanSelectingTool READ booleanSelectingTool NOTIFY meshToolChanged)
  Q_PROPERTY(bool booleanDeleteInputInter READ booleanDeleteInputInter WRITE setBooleanDeleteInputInter NOTIFY meshToolChanged)
  /// Cut connector editing toggle (upstream GLGizmoCut3D
  /// m_connectors_editing, unified into the GizmoCut panel).
  Q_PROPERTY(bool advCutConnectors READ advCutConnectors WRITE setAdvCutConnectors NOTIFY cutToolChanged)
  /// v5.13: placed connector pin count on the selected object.
  Q_PROPERTY(int advancedCutConnectorCount READ advancedCutConnectorCount NOTIFY cutToolChanged)
  /// v5.13: connector-pin marker geometry for the renderer (same packed
  /// [uint32 count][GizmoVertex...] format as hollowMarkerData; one
  /// axis-aligned cylinder per pin, world space).
  Q_PROPERTY(QByteArray advancedCutMarkerData READ advancedCutMarkerData NOTIFY advancedCutConnectorDataChanged)
  // ── 5.2 batch B4: per-pin selection + upstream connector toggle gate ──
  Q_PROPERTY(QList<int> advancedCutSelectedConnectors READ advancedCutSelectedConnectors NOTIFY cutToolChanged)
  Q_PROPERTY(int advancedCutSelectedConnectorCount READ advancedCutSelectedConnectorCount NOTIFY cutToolChanged)
  /// GLGizmoCut.cpp:2941: planar mode + both halves kept + not cut-to-parts.
  Q_PROPERTY(bool advCutConnectorsAvailable READ advCutConnectorsAvailable NOTIFY cutToolChanged)
  /// 5.2 batch B4: world-space pin base positions for the viewport hit test.
  Q_PROPERTY(QVariantList advancedCutConnectorWorldPositions READ advancedCutConnectorWorldPositions NOTIFY advancedCutConnectorDataChanged)
  // ── 5.2 batch B5: non-manifold prompt state (once per cut) ──
  Q_PROPERTY(int pendingNonManifoldVolumeCount READ pendingNonManifoldVolumeCount NOTIFY cutNonManifoldStateChanged)
  // ── 5.2 batch B6: Cut by contour (upstream GLGizmoCut3D m_part_selection,
  //    ported as the core CutContourSelection service) ──
  /// True when a contour selection is valid AND at least one part has been
  /// toggled away from the default above/below classification.
  Q_PROPERTY(bool cutContourActive READ cutContourActive NOTIFY cutToolChanged)
  /// Upstream PartSelection::is_one_object (:2259): every non-modifier part
  /// shares one side, so no split can happen; drives the execute + connector
  /// gates (:2941, :3430-3431).
  Q_PROPERTY(bool cutContourIsOneObject READ cutContourIsOneObject NOTIFY cutToolChanged)
  Q_PROPERTY(int cutContourPartCount READ cutContourPartCount NOTIFY cutToolChanged)
  Q_PROPERTY(int cutContourSelectedCount READ cutContourSelectedCount NOTIFY cutToolChanged)
  /// Colored part triangle soup for the viewport overlay (packed
  /// [uint32 count][GizmoVertex...] like advancedCutMarkerData; scene-frame
  /// coordinates, cyan above / magenta below the plane per the panel markers).
  Q_PROPERTY(QByteArray cutContourOverlayData READ cutContourOverlayData NOTIFY cutToolChanged)
  /// FaceDetector 设置（对齐上游 GLGizmoFaceDetector）
  Q_PROPERTY(float faceDetectorAngle READ faceDetectorAngle WRITE setFaceDetectorAngle NOTIFY paintDataChanged)
  /// v5.12 gap-closure: number of flat faces found by detectFlatFaces.
  Q_PROPERTY(int faceDetectorResultCount READ faceDetectorResultCount NOTIFY paintDataChanged)
  /// Text 设置（对齐上游 GLGizmoText）
  Q_PROPERTY(QString textContent READ textContent WRITE setTextContent NOTIFY meshToolChanged)
  Q_PROPERTY(float textSize READ textSize WRITE setTextSize NOTIFY meshToolChanged)
  /// SVG 设置（对齐上游 GLGizmoSVG）
  Q_PROPERTY(QString svgFilePath READ svgFilePath WRITE setSvgFilePath NOTIFY meshToolChanged)
  Q_PROPERTY(float svgScale READ svgScale WRITE setSvgScale NOTIFY meshToolChanged)
  /// 扁平可用面数（对齐上游 GLGizmoFlatten 面）
  Q_PROPERTY(int flattenFaceCount READ flattenFaceCount NOTIFY paintDataChanged)
  /// Phase 240 (GIZ-03): hovered-facet highlight stream for the renderer.
  Q_PROPERTY(QByteArray flattenHoverData READ flattenHoverData NOTIFY flattenHoverChanged)
  /// Phase 240 (GIZ-06): simplify preview state (upstream GLGizmoSimplify
  /// three-stage start/preview/apply).
  Q_PROPERTY(bool simplifyPreviewRunning READ simplifyPreviewRunning NOTIFY meshToolChanged)
  Q_PROPERTY(int simplifyPreviewTriangleCount READ simplifyPreviewTriangleCount NOTIFY meshToolChanged)
  Q_PROPERTY(bool simplifyPreviewValid READ simplifyPreviewValid NOTIFY meshToolChanged)
  /// Phase 240 (GIZ-06): true when the selected volume carries a
  /// TextConfiguration (emboss panel switches to in-place re-generate mode).
  Q_PROPERTY(bool embossEditingExistingVolume READ embossEditingExistingVolume NOTIFY meshToolChanged)
  /// Phase 240 (GIZ-05): in-scene measure overlay line stream + projected
  /// 2D annotation anchors.
  Q_PROPERTY(QByteArray measureOverlayData READ measureOverlayData NOTIFY measureReadoutChanged)
  Q_PROPERTY(QVariantList measureOverlayLabels READ measureOverlayLabels NOTIFY measureReadoutChanged)
  /// 翻转切割平面（对齐上游 GLGizmoCut::flip_cut_plane）
  Q_INVOKABLE void flipCutPlane();
  /// 上游平面翻转状态（GLGizmoCut.cpp:2604 m_rotation_m *= 旋转 PI·UnitX）：
  /// 位置不变、平面局部 X 半翻、法线/上下半互换。只读，供渲染法线与面板使用。
  Q_PROPERTY(bool cutPlaneFlipped READ cutPlaneFlipped NOTIFY cutToolChanged)
  bool cutPlaneFlipped() const { return m_cutPlaneFlipped; }
  /// 居中切割位置到选中对象中心
  Q_INVOKABLE void centerCutPlane();
  Q_INVOKABLE void requestSelectionSettings();
  /// Phase 174 (FEAT-01): per-object/volume scoped option API proxies.
  /// These forward to ProjectService so QML (SelectionSettingsDialog) can
  /// read/write per-object print/filament parameter overrides without holding
  /// a direct service reference (QML boundary rule).
  Q_INVOKABLE QVariant scopedOptionValue(int objectIndex, int volumeIndex, const QString &key, const QVariant &fallback = QVariant()) const;
  Q_INVOKABLE bool setScopedOptionValue(int objectIndex, int volumeIndex, const QString &key, const QVariant &value);
  Q_INVOKABLE int scopedOverrideCount(int objectIndex, int volumeIndex) const;
  Q_INVOKABLE QString scopedOverriddenKey(int objectIndex, int volumeIndex, int index) const;
  Q_INVOKABLE bool resetScopedOptionValue(int objectIndex, int volumeIndex, const QString &key);
  // ── P3: FuzzySkin gizmo backend — per-object fuzzy_skin config channel ──
  // Port of the upstream GLGizmoFuzzySkin config interactions
  // (Gizmos/GLGizmoFuzzySkin.cpp:326-359): the gizmo reads the effective
  // fuzzy_skin state as object-override-else-global-preset
  // (obj_cfg.option("fuzzy_skin") ? override : glb_cfg.opt_enum, :328-330)
  // and its "Enable painted fuzzy skin for this object" link writes
  // fuzzy_skin=None into the object config (:350-354). The facet-painting
  // half of the upstream gizmo (TriangleSelector -> ModelVolume::
  // fuzzy_skin_facets, :367-413) is NOT ported -- the Qt channel is
  // config-only by milestone scope (dev plan 2026-10-10 §6 P3); the reads
  // below report real annotation state and never fabricate paint.
  // Distinct name from both upstream enums: Slic3r::FuzzySkinType is the
  // value enum mirrored here (PrintConfig.hpp:58-66, "Painted only" ..
  // "Disabled"); Slic3r::FuzzySkinMode is the unrelated generator-mode enum
  // (fuzzy_skin_mode, PrintConfig.cpp:3946).
  enum FuzzySkinState {
    FuzzySkinPaintedOnly = 0,  // upstream FuzzySkinType::None ("Painted only")
    FuzzySkinContour = 1,      // upstream External ("Contour")
    FuzzySkinHole = 2,         // upstream Hole
    FuzzySkinContourAndHole = 3, // upstream All ("Contour and hole")
    FuzzySkinAllWalls = 4,     // upstream AllWalls
    FuzzySkinDisabled = 5      // upstream Disabled_fuzzy -- global preset default (PrintConfig.cpp:3917)
  };
  Q_ENUM(FuzzySkinState)
  /// true when the object carries its own fuzzy_skin override
  /// (upstream obj_cfg.option("fuzzy_skin") != nullptr, :328).
  Q_INVOKABLE bool fuzzySkinHasObjectOverride(int objectIndex) const;
  /// The object's own override as a FuzzySkinState int; -1 = no override (or
  /// an unresolvable stored representation).
  Q_INVOKABLE int fuzzySkinObjectOverrideMode(int objectIndex) const;
  /// Effective mode = object override else global print-preset value
  /// (upstream effective_fuzzy_skin_state, :329-330); -1 when neither
  /// resolves (no model / unknown representation).
  Q_INVOKABLE int fuzzySkinEffectiveMode(int objectIndex) const;
  /// Upstream ModelObject::is_fuzzy_skin_painted (Model.hpp:1032): any part
  /// volume carries a non-empty fuzzy_skin_facets annotation. Config-only
  /// port: this reads the REAL annotation (3MF-loaded paint round-trips),
  /// it is always false until a painter writes facets.
  Q_INVOKABLE bool isFuzzySkinPainted(int objectIndex) const;
  /// The upstream "Enable painted fuzzy skin for this object" write
  /// (:350-354): set fuzzy_skin=None on the object config while every other
  /// override stays intact, then invalidate the current-plate slice results
  /// (upstream posts EVT_GLCANVAS_SCHEDULE_BACKGROUND_PROCESS, :384). Returns
  /// false with statusText on a rejected write.
  Q_INVOKABLE bool enableFuzzySkinOnObject(int objectIndex);
  /// Phase 175 (FEAT-02): per-object layer-range editor API proxies.
  /// Forward to ProjectService so the ObjectLayersDialog QML can manage
  /// per-layer-height ranges (add/remove/set-value/get-value).
  Q_INVOKABLE int objectLayerRangeCount(int objectIndex) const;
  Q_INVOKABLE double layerRangeMinZ(int objectIndex, int rangeIndex) const;
  Q_INVOKABLE double layerRangeMaxZ(int objectIndex, int rangeIndex) const;
  Q_INVOKABLE QVariant layerRangeValue(int objectIndex, int rangeIndex, const QString &key, const QVariant &fallback = QVariant()) const;
  Q_INVOKABLE bool addObjectLayerRange(int objectIndex, double minZ, double maxZ, const QVariant &height = QVariant());
  Q_INVOKABLE bool addObjectLayerRangeAfter(int objectIndex, int row);
  Q_INVOKABLE bool editObjectLayerRange(int objectIndex, int rangeIndex, double minZ, double maxZ);
  Q_INVOKABLE QVariantList layerRangeBounds(int objectIndex) const;
  Q_SIGNAL void layerRangesRestored();
  Q_INVOKABLE bool removeObjectLayerRange(int objectIndex, int rangeIndex);
  Q_INVOKABLE bool setLayerRangeValue(int objectIndex, int rangeIndex, const QString &key, const QVariant &value);
  /// Phase 198 (PHASE198): request opening the per-object layer-range editor
  /// dialog for the currently selected object. Mirrors requestSelectionSettings
  /// -- Q_INVOKABLE emits a signal the page observes, rather than the list
  /// holding a dialog reference (对齐上游 GUI_ObjectList right-click "Layers").
  Q_INVOKABLE void requestObjectLayerRanges();
  Q_INVOKABLE QString plateName(int i) const;
  Q_INVOKABLE int plateObjectCount(int i) const;
  Q_INVOKABLE int objectPlateIndex(int i) const;
  Q_INVOKABLE QString objectPlateName(int i) const;
  Q_INVOKABLE bool setCurrentPlateIndex(int i);
  Q_INVOKABLE void setShowAllObjects(bool showAll);
  void setShowLabels(bool v);
  Q_INVOKABLE void setObjectOrganizeMode(int mode);
  /// 平板管理（对齐上游 PartPlateList）
  Q_INVOKABLE bool addPlate();
  Q_INVOKABLE bool canAddPlate() const;
  Q_INVOKABLE bool deletePlate(int plateIndex);
  Q_INVOKABLE bool canDeletePlate(int plateIndex) const;
  /// 平板级操作（对齐上游 create_plate_menu）
  Q_INVOKABLE void selectAllOnPlate(int plateIndex);
  Q_INVOKABLE void removeAllOnPlate(int plateIndex);
  Q_INVOKABLE bool renamePlate(int plateIndex, const QString &newName);
  Q_INVOKABLE bool isPlateLocked(int plateIndex) const;
  Q_INVOKABLE void togglePlateLocked(int plateIndex);
  // ── v3.0 Phase 17: plate lifecycle completion (PLATE-03/04/05) ──
  /// 克隆平板（深拷贝含 ModelObject，对齐上游 duplicate_plate）
  Q_INVOKABLE bool clonePlate(int sourceIndex);
  /// 重排平板（oldIndex → newIndex）
  Q_INVOKABLE bool movePlate(int oldIndex, int newIndex);
  Q_INVOKABLE bool setPlatePrintable(int plateIndex, bool printable);
  Q_INVOKABLE bool isPlatePrintable(int plateIndex) const;
  /// Object count of the context plate. The upstream plate menu enables
  /// Select All / Delete All / Arrange / Reload All / Auto Rotate only on a
  /// non-empty plate (GUI_Factories.cpp:1714-1717, :1732-1735, :1746-1748,
  /// :1760, :1771-1773).
  Q_INVOKABLE int contextPlateObjectCount() const;
  /// True when the project holds at least one object; gates the upstream
  /// "Select All Plates" entry (GUI_Factories.cpp:1721-1727).
  Q_INVOKABLE bool hasAnyModelObjects() const;
  // Phase 110 (FMAP-03): mode-only write path for the FilamentGroupPopup.
  // Delegates to ProjectService::setPlateFilamentMapMode, which reuses the
  // existing plate-write plumbing and is guarded by the R-02 / FP-04 clamp at
  // PartPlate::setFilamentMapMode(int). Emits stateChanged so the preview
  // surface refreshes; the popup reads the Phase 108 auto* Q_PROPERTYs for the
  // auto-recommended preview.
  Q_INVOKABLE bool setPlateFilamentMapMode(int plateIndex, int mode);
  Q_INVOKABLE int plateFilamentMapMode(int plateIndex) const;
  // ── Multi-nozzle batch A: per-plate nozzle/volume filament maps ──
  // Viewmodel boundary over ProjectService::setPlateFilament{Nozzle,Volume}Map
  // (upstream PartPlate.hpp:364-370). Both setters push an undo snapshot
  // (before-lists restore verbatim) and invalidate the plate's slice result,
  // mirroring the setPlateFilamentMapMode plumbing.
  Q_INVOKABLE bool setPlateFilamentNozzleMap(int plateIndex, const QList<int> &maps);
  Q_INVOKABLE bool setPlateFilamentVolumeMap(int plateIndex, const QList<int> &maps);
  Q_INVOKABLE QList<int> plateFilamentNozzleMap(int plateIndex) const;
  Q_INVOKABLE QList<int> plateFilamentVolumeMap(int plateIndex) const;
  /// Per-extruder nozzle capability metadata for QML (task 2): a list of maps
  /// {extruderId, diameter, volumeType, maxNozzleCount, printableHeight,
  /// hasPrintableArea} resolved from the merged printer preset. Empty when no
  /// config viewmodel is attached.
  Q_INVOKABLE QVariantList multiNozzleExtruderCapabilities() const;
  /// True when the resolved printer profile is multi-nozzle / mixed-nozzle
  /// (upstream should_pop_up semantics widened past nozzle-count: >1 extruder,
  /// a nozzle cluster, distinct diameters, distinct volume types or Hybrid).
  Q_INVOKABLE bool multiNozzleProfileActive() const;
  /// Auto-assignment entry: computes the plate's per-filament extruder map
  /// from per-object reachability (height/area/nozzle compatibility) and
  /// writes filament_maps + filament_nozzle_map + filament_volume_map onto
  /// the plate as one undoable step. Returns false when no attached config
  /// makes the printer capabilities resolvable or the assignment is
  /// infeasible (caller surfaces validatePlateFilamentAssignment warnings).
  Q_INVOKABLE bool autoAssignPlateFilaments(int plateIndex);
  /// Mixed-nozzle constraint validation for the plate's current assignment
  /// (upstream pre-slice validation dialect). Empty list = printable.
  Q_INVOKABLE QStringList validatePlateFilamentAssignment(int plateIndex) const;
  // ── Multi-nozzle batch B: plate mapping UI boundary ──
  /// Per-filament extruder assignment read (1-based, ProjectService::plateFilamentMaps).
  /// Empty when no plate carries an explicit map.
  Q_INVOKABLE QList<int> plateFilamentMaps(int plateIndex) const;
  Q_INVOKABLE QList<int> resolvedPlateExtruders(int plateIndex) const;
  /// Single-slot extruder write (mapping-table row edit): rewrites the plate's
  /// whole filament map with only `slotIndex` changed to `extruderId`, keeping
  /// the plate's current mode (ProjectService::setPlateFilamentMap plumbing =
  /// undoable + slice invalidation, upstream PartPlate::set_filament_map).
  Q_INVOKABLE bool setPlateFilamentExtruderForSlot(int plateIndex, int slotIndex, int extruderId);
  /// Single-slot nozzle-group / volume-type writes over the batch A maps.
  Q_INVOKABLE bool setPlateFilamentNozzleForSlot(int plateIndex, int slotIndex, int nozzleGroup);
  Q_INVOKABLE bool setPlateFilamentVolumeForSlot(int plateIndex, int slotIndex, int volumeType);
  /// Compact per-filament nozzle badge text (LeftSidebar slot rows): one entry
  /// per filament slot, e.g. "E1 · 0.4" / "E2 · 0.6 (HF)" from the plate's
  /// resolved extruder assignment + the printer's per-extruder capability
  /// snapshot. Empty strings when the slot count or capabilities are unknown.
  /// All capability/format logic lives here so QML stays pure presentation.
  Q_INVOKABLE QStringList plateFilamentNozzleBadges(int plateIndex) const;
  /// Mapping-table nozzle/volume selector descriptor (pure presentation
  /// input): {mode: "volume"|"group"|"none", options: [{value, label}]}.
  /// "volume" (Hybrid or mixed concrete volume types) lists the concrete
  /// NozzleVolumeType values; "group" (nozzle cluster, one volume type) lists
  /// the 0-based nozzle-group indices; "none" (single-Standard fleet) hides
  /// the selector. Labels are pre-translated here (the bedTypeLabels pattern).
  Q_INVOKABLE QVariantMap plateNozzleSelectorModel() const;
  // ── U02 (FGATE): FilamentGroupPopup behavior cluster ──
  /// PartPlate::get_real_filament_map_mode (PartPlate.cpp:337-349): a concrete
  /// per-plate mode returns as-is; the per-plate inherit sentinel (value 3)
  /// resolves against the global filament_map_mode (merged preset config),
  /// falling back to the upstream default AutoForFlush when the merged map
  /// carries no key (PrintConfig.cpp:2509). The popup's radio seeding uses
  /// this instead of the raw plate mode so the sentinel never leaks as "0".
  Q_INVOKABLE int resolvedFilamentMapMode() const;
  Q_INVOKABLE int resolvedPlateFilamentMapMode(int plateIndex) const;
  Q_INVOKABLE QString effectivePlateImexMode(int plateIndex) const;
  /// Upstream FilamentGroupPopup m_connected analog (see the Q_PROPERTY
  /// comment); writable so the composition root can push real sync state.
  bool machineSyncReady() const;
  void setMachineSyncReady(bool on);
  /// should_pop_up() analog (FilamentGroupPopup.cpp:16-23; see Q_PROPERTY).
  bool multiNozzleConfigured() const;
  /// 查询指定平板是否有有效切片结果
  Q_INVOKABLE bool isPlateSliced(int plateIndex) const;
  /// 移动选中对象到指定平板（对齐上游 Plater::priv::on_arrange 跨平板拖拽）
  Q_INVOKABLE bool canMoveSelectionToPlate(int targetPlateIndex) const;
  Q_INVOKABLE bool moveSelectedObjectToPlate(int targetPlateIndex);
  /// AI move_objects_to_plate moves whole objects independently of the UI
  /// selection. Both paths record one undoable plate transition.
  Q_INVOKABLE bool moveObjectsToPlate(const QList<int> &sourceIndices, int targetPlateIndex);
  // Phase 98 (THUMBVERIFY-01): persisted-thumbnail accessor for QML. Empty
  // when no thumbnail is cached (plate-card renders nothing, not a mock).
  Q_INVOKABLE QString plateThumbnailBase64(int plateIndex) const;
  // ── MP-THUMB (multi-plate plate-list fix): reactive thumbnail revision ──
  // plateThumbnailBase64() above is a Q_INVOKABLE with ZERO QML property
  // dependency, so a plate card bound to it never re-evaluates when that
  // plate's async capture lands (the 7-plate left list showed stale/empty
  // cards forever). This monotonic revision bumps on EVERY thumbnail cache
  // write (main + picking variants); QML bindings reference the property to
  // re-query the invokable the instant any plate's capture completes.
  Q_PROPERTY(int plateThumbnailRevision READ plateThumbnailRevision
             NOTIFY plateThumbnailsChanged)
  /// Phase 156 (CLOS-03): runtime thumbnail WRITE proxy — forwards to
  /// ProjectService::setPlateThumbnailFromBase64. QML calls this from the
  /// per-plate capture handler so non-current plates get real thumbnails.
  /// S1: emits plateChanged on success (the service cache write emits
  /// nothing itself; the property-ized currentPlateThumbnailBase64 /
  /// plateIconStates bindings re-evaluate off this emission).
  Q_INVOKABLE bool setPlateThumbnailFromBase64(int plateIndex, const QString &base64);
  /// G-04: picking-cache variant of the thumbnail write proxy (forwards to
  /// ProjectService::setPlatePickThumbnailFromBase64). Before S1 PreparePage
  /// called this name on editorVm where it never existed -- every variant=1
  /// capture delivery threw a TypeError and picking thumbnails silently
  /// never landed. Emits plateChanged on success like the main variant.
  Q_INVOKABLE bool setPlatePickThumbnailFromBase64(int plateIndex, const QString &base64);
  /// 重命名对象（对齐上游 GUI_ObjectList 列表内重命名，GUI_ObjectList.cpp:
  /// 6080-6098 + update_name_in_model :1176-1213）。X6 (2026-10-15)：语义改为
  /// SOURCE 对象索引（场景树桥按源索引寻址，组织模式过滤表索引面不适用）；
  /// 空名与上游非法文件名字符集 "<>:/\|?*\"" 拒绝（Plater.cpp:290-298）；
  /// 命中即入 RenameCommand undo。
  Q_INVOKABLE bool renameObject(int sourceIndex, const QString &newName);
  /// 拖拽重排对象顺序（对齐上游 GUI_ObjectList::OnDrop "Object order changed"，
  /// GUI_ObjectList.cpp:1992-2035：同板内逐对 swap + 快照）。X6：补齐缺失的
  /// undo 入栈（MoveObjectCommand）与刷新面（重排改变 mesh blob 对象顺序）。
  /// 语义为 SOURCE 对象索引；跨板拒绝（上游 can_drop :1920-1930 同板守卫）。
  Q_INVOKABLE bool moveObject(int fromSourceIndex, int toSourceIndex);
  /// X6: per-row printable toggle for the object-list panel (upstream
  /// toggle_printable_state single-row case, GUI_ObjectList.cpp:6812-6867).
  /// Source-index addressing; routes through PrintableCommand like the
  /// selection-wide setSelectedObjectsPrintable path.
  Q_INVOKABLE bool toggleObjectPrintableAt(int sourceIndex);
  /// X6: source-index selection probe for the scene-tree bridge (the
  /// Q_INVOKABLE isObjectSelected(i) above maps a FILTERED index first).
  Q_INVOKABLE bool objectSelectedBySource(int sourceIndex) const;
  /// X6: the object-list panel's scene-tree bridge (root=plates → objects →
  /// volumes/instances). Created once in the constructor against this VM's
  /// ProjectService; QML binds it into a TreeView. CONSTANT: the instance is
  /// stable for the VM lifetime (refresh rides the model's own signal
  /// subscriptions, not re-creation).
  Q_PROPERTY(SceneTreeModel *sceneTreeModel READ sceneTreeModel CONSTANT)
  SceneTreeModel *sceneTreeModel() const { return m_sceneTreeModel; }
  /// Upstream StepMeshDialog bridge (ProjectService's StepMeshPrompt): the
  /// shell opens StepMeshDialog on its dialogRequested and answers via finish.
  Q_PROPERTY(QObject *stepMeshPrompt READ stepMeshPrompt CONSTANT)
  QObject *stepMeshPrompt() const;
  Q_PROPERTY(QObject *multipartPrompt READ multipartPrompt CONSTANT)
  QObject *multipartPrompt() const;
  /// 平板设置（对齐上游 PlateSettingsDialog）
  Q_INVOKABLE int plateBedType(int plateIndex) const;
  Q_INVOKABLE bool setPlateBedType(int plateIndex, int bedType);
  Q_INVOKABLE int platePrintSequence(int plateIndex) const;
  /// Resolve a plate's ByDefault sequence against the effective global print
  /// config; returns the UI sequence index (0=ByDefault, 1=ByLayer, 2=ByObject).
  Q_INVOKABLE int resolvedPlatePrintSequence(int plateIndex) const;
  Q_INVOKABLE bool setPlatePrintSequence(int plateIndex, int seq);
  Q_INVOKABLE int plateSpiralMode(int plateIndex) const;
  Q_INVOKABLE bool setPlateSpiralMode(int plateIndex, int mode);
  /// Plate-customization probe for the per-plate settings icon (upstream
  /// has_plate_settings, PartPlate.cpp:1216): true when the bed type, print
  /// sequence, first/other-layer filament sequences, or spiral mode have
  /// diverged from the defaults.
  Q_INVOKABLE bool plateHasCustomSettings(int plateIndex) const;
  /// 首层耗材顺序（对齐上游 first_layer_print_sequence）
  Q_INVOKABLE int plateFirstLayerSeqChoice(int plateIndex) const;
  Q_INVOKABLE bool setPlateFirstLayerSeqChoice(int plateIndex, int choice);
  Q_INVOKABLE QVariantList plateFirstLayerSeqOrder(int plateIndex) const;
  Q_INVOKABLE bool setPlateFirstLayerSeqOrder(int plateIndex, const QVariantList &order);
  /// 其他层耗材顺序（对齐上游 other_layers_print_sequence）
  Q_INVOKABLE int plateOtherLayersSeqChoice(int plateIndex) const;
  Q_INVOKABLE bool setPlateOtherLayersSeqChoice(int plateIndex, int choice);
  Q_INVOKABLE int plateOtherLayersSeqCount(int plateIndex) const;
  Q_INVOKABLE int plateOtherLayersSeqBegin(int plateIndex, int entryIndex) const;
  Q_INVOKABLE int plateOtherLayersSeqEnd(int plateIndex, int entryIndex) const;
  Q_INVOKABLE QVariantList plateOtherLayersSeqOrder(int plateIndex, int entryIndex) const;
  Q_INVOKABLE bool addPlateOtherLayersSeqEntry(int plateIndex, int beginLayer, int endLayer);
  Q_INVOKABLE bool removePlateOtherLayersSeqEntry(int plateIndex, int entryIndex);
  Q_INVOKABLE bool setPlateOtherLayersSeqRange(int plateIndex, int entryIndex, int beginLayer, int endLayer);
  Q_INVOKABLE bool setPlateOtherLayersSeqOrder(int plateIndex, int entryIndex, const QVariantList &order);
  /// 当前平板使用的耗材数（Mock 模式）
  Q_INVOKABLE int plateExtruderCount(int plateIndex) const;
  /// 居中选中对象到热床（对齐上游 Plater::priv::on_center / ModelObject::center_instances）
  Q_INVOKABLE void centerSelectedObjects();
  /// 铺满热床副本（对齐上游 Plater::fill_bed_with_copies -> FillBedJob(false)）:
  /// packs the current plate and adds NEW distinct ModelObjects
  /// (deep copies named "<name> <seq>" with the arranged transforms) inside
  /// one undoable command, unlike fillBedWithInstances which adds instances
  /// of the template (upstream CloneDialog's Fill button).
  Q_INVOKABLE bool fillBedWithCopies();
  /// 导出选中对象为 STL（对齐上游 Plater::priv::on_export_stl）
  Q_INVOKABLE void exportSelectedAsStl();

  // Slice-progress bridge (delegates to SliceService)
  Q_PROPERTY(QString sliceStatusLabel READ sliceStatusLabel NOTIFY sliceProgressChanged)
  Q_PROPERTY(QString sliceEstimatedTime READ sliceEstimatedTime NOTIFY sliceReadinessChanged)
  Q_PROPERTY(QString sliceOutputPath READ sliceOutputPath NOTIFY sliceReadinessChanged)
  Q_PROPERTY(QString sliceResultWeight READ sliceResultWeight NOTIFY sliceReadinessChanged)
  Q_PROPERTY(QString sliceResultPlateLabel READ sliceResultPlateLabel NOTIFY sliceReadinessChanged)
  Q_PROPERTY(QString sliceResultFilament READ sliceResultFilament NOTIFY sliceReadinessChanged)
  /// R-P1.E: G-code path of the ACTIVE slice result (SliceService::outputPath).
  /// Consumed by PrintDialog -> SelectMachineDialog; previously the dialog read
  /// a nonexistent property and always opened with an empty path.
  Q_PROPERTY(QString lastGcodePath READ lastGcodePath NOTIFY sliceReadinessChanged)
  Q_PROPERTY(QString sliceResultCost READ sliceResultCost NOTIFY sliceReadinessChanged)
  Q_PROPERTY(int sliceResultLayerCount READ sliceResultLayerCount NOTIFY sliceReadinessChanged)
  /// 模型尺寸文本（对齐上游 SliceInfoPanel 模型信息）
  Q_PROPERTY(QString modelSizeText READ modelSizeText NOTIFY transformChanged)
  /// 平均打印速度（对齐上游 PrintEstimatedStatistics）
  Q_PROPERTY(QString avgPrintSpeed READ avgPrintSpeed NOTIFY sliceReadinessChanged)
  /// 预估打印时间（对齐上游 PrintEstimatedStatistics）
  Q_PROPERTY(QString estimatedPrintTime READ estimatedPrintTime NOTIFY sliceReadinessChanged)
  /// 视口告警类型（对齐上游 EWarning）
  Q_PROPERTY(int viewportWarning READ viewportWarning NOTIFY viewportWarningChanged)
  Q_PROPERTY(QString viewportWarningMessage READ viewportWarningMessage NOTIFY viewportWarningChanged)
  Q_PROPERTY(bool hasViewportWarning READ hasViewportWarning NOTIFY viewportWarningChanged)
  /// 排列设置（对齐上游 ArrangeSettings）
  Q_PROPERTY(float arrangeDistance READ arrangeDistance WRITE setArrangeDistance NOTIFY arrangeOptionsChanged)
  Q_PROPERTY(bool arrangeRotation READ arrangeRotation WRITE setArrangeRotation NOTIFY arrangeOptionsChanged)
  Q_PROPERTY(bool arrangeAlignY READ arrangeAlignY WRITE setArrangeAlignY NOTIFY arrangeOptionsChanged)
  Q_PROPERTY(bool arrangeMultiMaterial READ arrangeMultiMaterial WRITE setArrangeMultiMaterial NOTIFY arrangeOptionsChanged)
  Q_PROPERTY(bool arrangeAvoidCalibration READ arrangeAvoidCalibration WRITE setArrangeAvoidCalibration NOTIFY arrangeOptionsChanged)
  /// 全部平板已切片标记（对齐上游 SliceAll 完成状态）
  Q_PROPERTY(bool allPlatesSliced READ allPlatesSliced NOTIFY sliceReadinessChanged)
  /// 挤出机耗材用量（对齐上游 SliceInfoPanel per-extruder filament breakdown）
  /// 热床尺寸（对齐上游 BedShapeDialog / bed_shape config）
  Q_PROPERTY(float bedWidth READ bedWidth WRITE setBedWidth NOTIFY bedShapeChanged)
  Q_PROPERTY(float bedDepth READ bedDepth WRITE setBedDepth NOTIFY bedShapeChanged)
  Q_PROPERTY(float bedMaxHeight READ bedMaxHeight WRITE setBedMaxHeight NOTIFY bedShapeChanged)
  Q_PROPERTY(float bedOriginX READ bedOriginX WRITE setBedOriginX NOTIFY bedShapeChanged)
  Q_PROPERTY(float bedOriginY READ bedOriginY WRITE setBedOriginY NOTIFY bedShapeChanged)
  Q_PROPERTY(int bedShapeType READ bedShapeType WRITE setBedShapeType NOTIFY bedShapeChanged)
  Q_PROPERTY(float bedDiameter READ bedDiameter WRITE setBedDiameter NOTIFY bedShapeChanged)
  /// v5.15 (BEDTEX): printer-profile bed texture image (upstream PartPlate
  /// m_logo_texture_filename). READ-only + NOTIFY: the path flows from the
  /// selected printer preset via ConfigViewModel/PresetService.
  Q_PROPERTY(QUrl bedTextureUrl READ bedTextureUrl NOTIFY bedShapeChanged)
  /// U02 (BEDSHAPE-DLG): the printer's bed_model STL path, parallel to
  /// bedTextureUrl (upstream bed_custom_model / machine_model asset seeded
  /// into the BedShapeDialog Model group).
  Q_PROPERTY(QUrl bedModelUrl READ bedModelUrl NOTIFY bedShapeChanged)
  /// v5.16 (EXCLAREA): bed_exclude_area polygons parsed from the printer
  /// preset (upstream coPoints; Plater.cpp:8169 feeds them to PartPlate).
  /// Each entry is a flat [x1,y1,x2,y2,...] point list for one polygon.
  Q_PROPERTY(QVariantList bedExcludeAreas READ bedExcludeAreas NOTIFY bedShapeChanged)
  /// Per-extruder printable-range warning (pin GLCanvas3D
  /// construct_extruder_unprintable_error, generic form): names of objects
  /// that do not fit an assigned extruder's printable area/height.
  /// Empty when no extruder areas are configured or all objects fit.
  Q_PROPERTY(QString extruderRangeWarning READ extruderRangeWarning NOTIFY viewportWarningChanged)
  /// Per-extruder printable-area polygons (pin extruder_printable_area):
  /// one flat [x1,y1,x2,y2,...] list per extruder, preset coordinates.
  /// Feeds the viewport area outlines via the RHI viewport bridge.
  Q_PROPERTY(QVariantList extruderPrintableAreas READ extruderPrintableAreas NOTIFY bedShapeChanged)
  /// Per-extruder printable heights (pin extruder_printable_height),
  /// sanitized (missing/NaN/<=0 -> shared printable_height). Feeds the
  /// viewport height-tint uniform; empty/single for single-extruder.
  Q_PROPERTY(QVariantList extruderPrintableHeights READ extruderPrintableHeights NOTIFY bedShapeChanged)
  // ── IDEX/IQEX parallel printing (multi-nozzle batch B) ─────────────────
  /// True when the resolved printer preset enables IDEX/IQEX parallel
  /// printing: is_imex with a configured mode roster (imex_mode_names) or the
  /// parallel-printheads capability (support_parallel_printheads). Gates the
  /// 并行打印模式 selector (upstream gates the parallel surface on is_imex,
  /// Tab.cpp:6889-6898).
  Q_PROPERTY(bool imexParallelAvailable READ imexParallelAvailable NOTIFY imexZonesChanged)
  /// The selectable parallel modes: "primary" followed by the printer's
  /// configured imex_mode_names roster (upstream IMEXHelpers.hpp:90 mode
  /// order). Empty roster = primary only.
  Q_PROPERTY(QStringList imexParallelModes READ imexParallelModes NOTIFY imexZonesChanged)
  /// The active plate's effective parallel mode (upstream PartPlate::
  /// get_effective_imex_mode, PartPlate.cpp:469-483: the plate's own mode wins
  /// unless it is primary, else the process preset's imex_parallel_mode, else
  /// primary).
  Q_PROPERTY(QString imexParallelMode READ effectiveImexParallelMode NOTIFY imexZonesChanged)
  /// Active IDEX/IQEX parallel zone layout for the current plate, computed by
  /// Slic3r::compute_imex_zone_layout (IMEXZones.cpp) for the effective mode:
  /// a list of {x0, y0, x1, y1, kind} rects in bed-local mm with kind =
  /// "copy" | "mirror" | "collision" | "margin" (ImexZoneLayout::copy_zones /
  /// mirror_zones / collision_zones / margin_bands). Empty when no parallel
  /// mode is in effect (primary mode / non-IMEX printers) — zero rendering
  /// impact for single-carriage beds.
  Q_PROPERTY(QVariantList imexParallelZones READ imexParallelZones NOTIFY imexZonesChanged)
  /// The printer's imex_viz_theme key (the zone-overlay palette the renderer
  /// selects; upstream render_imex_zones reads the printer preset, PartPlate.cpp:1361-1372).
  Q_PROPERTY(QString imexVizTheme READ imexVizTheme NOTIFY imexZonesChanged)
  /// Per-filament-slot nozzle badge text (LeftSidebar rows, e.g. "E1 · 0.4"),
  /// one entry per slot from plateFilamentNozzleBadges(currentPlateIndex),
  /// refreshed with the multi-nozzle surface. Empty strings = no badge
  /// (single-nozzle printers / unknown capabilities).
  Q_PROPERTY(QVariantList filamentNozzleBadges READ filamentNozzleBadges NOTIFY imexZonesChanged)
  /// v2.5.3 collision volumes (B2): resolved bed_exclude_volumes /
  /// extruder_bed_exclude_volumes prisms for the current plate, one entry per
  /// collision volume in the Slic3r::get_bed_excluded_regions_by_extruder
  /// (PrintConfig.cpp:14207) upstream shape:
  ///   { points: [x1,y1,...] mm bed-local polygon (CCW),
  ///     zMin / zMax: mm heights (full height when the spec has no Z range),
  ///     extruder: 0-based owning physical nozzle }
  /// Shared mode resolves one group (every entry extruder 0);
  /// toolhead_offset / per_extruder resolve one group per nozzle with the
  /// upstream per-nozzle ownership (renderer picks the fallback nozzle
  /// palette when more than one extruder appears). Empty list = no collision
  /// volumes configured — zero rendering impact.
  Q_PROPERTY(QVariantList collisionVolumes READ collisionVolumes NOTIFY collisionVolumesChanged)
  Q_INVOKABLE bool setPlateImexMode(int plateIndex, const QString &mode);
  Q_INVOKABLE QString plateImexMode(int plateIndex) const;
  Q_INVOKABLE QString plateImexHeadFilamentMap(int plateIndex) const;
  Q_INVOKABLE bool setPlateImexHeadFilamentMap(int plateIndex, const QString &map);
  /// v5.16 (HTLIMIT): extruder_clearance_height_to_rod/_to_lid from the
  /// printer preset (Plater.cpp:8151-8152). The ByObject gate is applied via
  /// resolvedPlatePrintSequence(currentPlateIndex) == 2.
  Q_PROPERTY(float bedHeightToRod READ bedHeightToRod NOTIFY bedShapeChanged)
  Q_PROPERTY(float bedHeightToLid READ bedHeightToLid NOTIFY bedShapeChanged)
  /// Q9 (OUTOFBED): real print-height limit from the merged machine preset
  /// (printable_height; printableHeightMm()). Feeds the renderer's print
  /// volume top clamp — upstream z_data = {0, printable_height}
  /// (GLCanvas3D.cpp:7183/7189) — so over-height objects get the OUTOFBED
  /// dimming again. 0 when unknown: the clamp stays unbounded instead of
  /// inventing a bed height. NOTIFY rides bedShapeChanged because the value
  /// only changes where syncBedFromPrinterPreset() re-applies the preset
  /// (the same point the other preset-derived bed properties refresh at).
  Q_PROPERTY(float printableHeight READ printableHeightMm NOTIFY bedShapeChanged)
  /// v5.16 (BEDMODEL): the printer's bed_model STL packed as a triangle
  /// stream ([uint32 vertexCount][float x,y,z scene-space] * count).
  Q_PROPERTY(QByteArray bedModelMeshData READ bedModelMeshData NOTIFY bedShapeChanged)
  /// v5.16 (BEDTYPE-TEX): BBL-only bed-type texture system gates + assets.
  Q_PROPERTY(bool bedTypeTexturesActive READ bedTypeTexturesActive NOTIFY bedShapeChanged)
  Q_PROPERTY(bool bedCaliLinesActive READ bedCaliLinesActive NOTIFY bedShapeChanged)
  Q_PROPERTY(QString bedTypeImagesDir READ bedTypeImagesDir NOTIFY bedShapeChanged)
  /// v5.16: current plate's bed type (Slic3r BedType index) driving the
  /// bed-type texture parts. S1 plate cluster: the write path is
  /// setPlateBedType (service emits projectChanged -> relay fans
  /// plateChanged) and a plate switch swaps the value (plateChanged again).
  Q_PROPERTY(int currentPlateBedType READ currentPlateBedType NOTIFY plateChanged)
  /// Q11-④: the single source for bed-type combo labels, indexed by the
  /// libslic3r BedType enum (PrintConfig.hpp:404-412: btDefault=0, btPC=1,
  /// btEP=2, btPEI=3, btPTE=4, btPCT=5, btSuperTack=6, btCount=7 sentinel).
  /// Every bed-type combo (LeftSidebar, PreparePage plate settings) renders
  /// this list; no QML file may carry its own copy — the previous two
  /// hand-copied 8-label tables were misaligned with this enum order and
  /// wrote a fabricated btCount "custom" value.
  Q_PROPERTY(QStringList bedTypeLabels READ bedTypeLabels CONSTANT)
  /// Phase 100 (WTREAD-01): post-slice wipe-tower geometry read back from
  /// Print::wipe_tower_data() via SliceService. READ-only + NOTIFY because the
  /// dims flow from SliceService (libslic3r worker), not from QML. showWipeTower
  /// is the WTREAD-02 gate (has_wipe_tower()): false on single-material slices
  /// so no placeholder box leaks. Defaults match RhiViewport.h:304-309
  /// (show=false, 10/10/50/100/25) so the pre-slice renderer is unchanged.
  Q_PROPERTY(bool showWipeTower READ showWipeTower NOTIFY wipeTowerGeometryChanged)
  Q_PROPERTY(float wipeTowerWidth READ wipeTowerWidth NOTIFY wipeTowerGeometryChanged)
  Q_PROPERTY(float wipeTowerDepth READ wipeTowerDepth NOTIFY wipeTowerGeometryChanged)
  Q_PROPERTY(float wipeTowerHeight READ wipeTowerHeight NOTIFY wipeTowerGeometryChanged)
  Q_PROPERTY(float wipeTowerX READ wipeTowerX NOTIFY wipeTowerGeometryChanged)
  Q_PROPERTY(float wipeTowerZ READ wipeTowerZ NOTIFY wipeTowerGeometryChanged)
  /// Phase 109 (WTMESH-01/02): Option B real-mesh readback. hasRealMesh gates
  /// the renderer branch (true -> buildWipeTowerMeshVertices, false -> Option A
  /// buildWipeTowerVertices, Phase 99 Frozen Decision 2 baseline). meshVertices
  /// carries the flattened XYZ triples (libslic3r world frame) as a
  /// QVariantList so it crosses the QML boundary cleanly. Both are READ-only +
  /// NOTIFY (wipeTowerGeometryChanged) because they flow from SliceService
  /// (libslic3r worker), not from QML -- same one-way flow as the dim
  /// Q_PROPERTYs above. When hasRealMesh is false, meshVertices is empty and
  /// PreparePage.qml binds the renderer to the Option A fallback.
  Q_PROPERTY(bool wipeTowerHasRealMesh READ wipeTowerHasRealMesh NOTIFY wipeTowerGeometryChanged)
  Q_PROPERTY(QVariantList wipeTowerMeshVertices READ wipeTowerMeshVertices NOTIFY wipeTowerGeometryChanged)
  /// Phase 108 (FMAP-01): post-slice filament-map auto-recommendation read
  /// back from Print::get_filament_maps() via SliceService. READ-only + NOTIFY
  /// because the map flows from SliceService (libslic3r worker), not from QML
  /// -- one-way libslic3r -> GUI flow, mirroring the wipe-tower Q_PROPERTYs.
  /// hasAutoFilamentMap is the gate (mirrors the v4.4 WTREAD-02 showWipeTower
  /// gate): false until a valid auto recommendation arrives (the engine only
  /// computes an auto-map when mode < fmmManual). autoFilamentMapMode exposes
  /// the resolved OWzx::FilamentMapMode as an int for Phase 110 UI binding.
  /// autoFilamentMaps exposes the 1-based per-extruder group ids. Phase 110
  /// builds the FilamentGroupPopup UI on top of these bindings.
  Q_PROPERTY(bool hasAutoFilamentMap READ hasAutoFilamentMap NOTIFY filamentMapChanged)
  Q_PROPERTY(int autoFilamentMapMode READ autoFilamentMapMode NOTIFY filamentMapChanged)
  Q_PROPERTY(QVariantList autoFilamentMaps READ autoFilamentMaps NOTIFY filamentMapChanged)
  // U02 (FGATE): FilamentGroupPopup machine-sync gate. Mirrors the upstream
  // popup's m_connected (FilamentGroupPopup.cpp:244-257 — Convenience mode is
  // grayed/disabled with a "(Sync with printer)" hint until a machine is
  // connected, and picking it falls back to AutoForFlush, :335/:343-347).
  // Source: Plater::get_machine_sync_status (FilamentGroupPopup.cpp:271). The
  // Qt mock stack has no machine-connection channel wired into this VM yet,
  // so it defaults to false (the upstream disconnected behavior) until that
  // channel lands; BackendContext can push real state through the setter.
  Q_PROPERTY(bool machineSyncReady READ machineSyncReady WRITE setMachineSyncReady NOTIFY machineSyncReadyChanged)
  // U02 (FGATE): upstream should_pop_up (FilamentGroupPopup.cpp:16-23) — the
  // popup only surfaces on printers whose nozzle_diameter config holds more
  // than one entry. The merged preset config (ConfigViewModel::
  // mergedConfigValues) is the fork's preset_bundle->full_config analog.
  Q_PROPERTY(bool multiNozzleConfigured READ multiNozzleConfigured NOTIFY sliceReadinessChanged)
  Q_PROPERTY(bool multiNozzleProfileActive READ multiNozzleProfileActive NOTIFY sliceReadinessChanged)
  Q_PROPERTY(int extruderCount READ extruderCount NOTIFY sliceReadinessChanged)
  Q_PROPERTY(bool hasSliceResult READ hasSliceResult NOTIFY sliceReadinessChanged)
  /// Phase 52 PREPSB-05: staleness exposed to QML so Preview/Export can show a
  /// "stale -- reslice" indicator and disable export of stale results.
  Q_PROPERTY(QVariantList stalePlateIndices READ stalePlateIndices NOTIFY sliceReadinessChanged)
  Q_PROPERTY(bool hasStaleSliceResults READ hasStaleSliceResults NOTIFY sliceReadinessChanged)
  Q_PROPERTY(bool canRequestSlice READ canRequestSlice NOTIFY sliceReadinessChanged)
  Q_PROPERTY(bool canSliceAll READ canSliceAll NOTIFY sliceReadinessChanged)
  Q_PROPERTY(bool canPreview READ canPreview NOTIFY sliceReadinessChanged)
  /// Phase 239 (ENGN-01): true while a switch-to-preview request is waiting
  /// for the auto-reslice (or the previous-G-code reuse parse) to finish. The
  /// page switch completes on sliceFinished (upstream Plater.cpp:6165-6234
  /// do_reslice keeps the user on the plater until the background process
  /// completes, then reload_print lands in preview).
  Q_PROPERTY(bool pendingPreviewAfterSlice READ pendingPreviewAfterSlice NOTIFY sliceReadinessChanged)
  /// Phase 239 (ENGN-02): true when the current preview entry reused the
  /// plate's previous G-code instead of reslicing (upstream
  /// export_gcode_from_previous_file, BackgroundSlicingProcess.cpp:199-221).
  /// Cleared by the same invalidation set that marks slice results stale.
  Q_PROPERTY(bool previewReusedPreviousGcode READ previewReusedPreviousGcode NOTIFY sliceReadinessChanged)
  Q_PROPERTY(bool canExportGCode READ canExportGCode NOTIFY sliceReadinessChanged)
  Q_PROPERTY(QString sliceReadinessReason READ sliceReadinessReason NOTIFY sliceReadinessChanged)
  Q_PROPERTY(QString previewActionHint READ previewActionHint NOTIFY sliceReadinessChanged)
  Q_PROPERTY(QString exportActionHint READ exportActionHint NOTIFY sliceReadinessChanged)
  Q_PROPERTY(QString sliceActionLabel READ sliceActionLabel NOTIFY sliceReadinessChanged)
  Q_PROPERTY(QString sliceActionHint READ sliceActionHint NOTIFY sliceReadinessChanged)
  Q_PROPERTY(int sliceProgress READ sliceProgress NOTIFY sliceProgressChanged)
  Q_INVOKABLE int sliceProgress() const;
  Q_INVOKABLE bool isSlicing() const;
  /// G-13 followup (E2E timing): true while an async G-code export worker is
  /// still running -- requestExportAllGCode refuses until it clears.
  Q_INVOKABLE bool exportBusy() const;
  /// Phase 196 (FEAT-01): returns the SliceService::State enum value so QML
  /// (SliceProgress.qml) can render Cancelled/Error-specific UI. Values map to
  /// SliceService::State (Idle=0, Slicing=1, Exporting=2, Completed=3,
  /// Cancelled=4, Error=5).
  Q_INVOKABLE int sliceState() const;
  QString sliceStatusLabel() const;
  QString sliceEstimatedTime() const;
  QString sliceOutputPath() const;
  QString sliceResultWeight() const;
  QString sliceResultPlateLabel() const;
  QString sliceResultFilament() const;
  /// R-P1.E: see lastGcodePath property.
  QString lastGcodePath() const;
  QString sliceResultCost() const;
  int sliceResultLayerCount() const;
  QString modelSizeText() const;
  QString avgPrintSpeed() const;
  QString estimatedPrintTime() const;
  int viewportWarning() const;
  QString viewportWarningMessage() const;
  bool hasViewportWarning() const;
  // Arrange settings (对齐上游 ArrangeSettings)
  float arrangeDistance() const;
  void setArrangeDistance(float v);
  bool arrangeRotation() const;
  void setArrangeRotation(bool v);
  bool arrangeAlignY() const;
  void setArrangeAlignY(bool v);
  bool arrangeMultiMaterial() const;
  void setArrangeMultiMaterial(bool v);
  /// 自动排列全部对象（对齐上游 Plater::priv::on_arrange → arrange_objects）
  /// AU-1: dispatched asynchronously (snapshot/compute on a worker/apply on
  /// the GUI thread); returns immediately with `arranging` true. A second
  /// dispatch while one runs is ignored.
  Q_INVOKABLE void arrangeAllObjects();
  Q_INVOKABLE bool arrangePlate(int plateIndex);
  /// AU-1: cancel the in-flight background arrangement (all-plates, per-plate
  /// or fill-bed). The computed layout is discarded; the model is untouched.
  Q_INVOKABLE void cancelArrange();
private:
  bool changeLayerRanges(int objectIndex, const std::function<bool()> &change);
  /// AU-1: pending background arrangement state (single flight). Job holds
  /// polygon copies + signature; undo entries captured at dispatch are
  /// deleted without push when the run is cancelled, fails, or is stale.
  struct PendingArrange
  {
    std::shared_ptr<OWzx::ArrangeJob> job;
    std::shared_ptr<std::atomic_bool> cancel;
    ArrangeUndoCommand *arrangeCmd = nullptr;
    struct BeforeEntry
    {
      int index;
      QVector3D position, rotation, scale;
    };
    QList<BeforeEntry> before;
    int plateIndex = -1;
    bool fillBed = false;
    // FillBed mode selector: false = upstream FillBedJob(true) (instances of
    // the template), true = upstream FillBedJob(false) (new distinct
    // objects, fillBedWithCopies). The undo carrier switches with it:
    // instance fill keeps the lightweight ArrangeUndoCommand, object fill
    // rides a whole-scene SceneSnapshotCommand (undo must delete objects,
    // not only adjust instance counts).
    bool fillWithObjects = false;
    int fillObjectIndex = -1;
    SceneSnapshotCommand *sceneCmd = nullptr;
  };
  bool dispatchArrangeJob(std::unique_ptr<PendingArrange> pending);
  void onArrangeFinished();
  void onGcode3mfExportFinished(bool success, const QString &filePath, const QString &error);
  void onProject3mfExportFinished(bool success, const QString &filePath, const QString &error);
  bool dispatchMeshExport(const QString &path, const QString &format, bool selectedOnly,
                          bool separateFiles, bool allowReplacement, std::function<bool()> authorized,
                          std::function<void(bool, const QStringList &)> done);
  bool dispatchGcode3mfExport(int plateIndex, const QString &targetPath);
  void setArranging(bool value);
public:
  bool arrangeAvoidCalibration() const;
  void setArrangeAvoidCalibration(bool v);
  /// 重置排列设置到默认值（对齐上游 ArrangeSettings Reset）
  Q_INVOKABLE void resetArrangeSettings();
  // Bed shape (对齐上游 BedShapeDialog)
  float bedWidth() const;
  void setBedWidth(float v);
  float bedDepth() const;
  void setBedDepth(float v);
  float bedMaxHeight() const;
  void setBedMaxHeight(float v);
  float bedOriginX() const;
  void setBedOriginX(float v);
  float bedOriginY() const;
  void setBedOriginY(float v);
  int bedShapeType() const;
  void setBedShapeType(int v);
  float bedDiameter() const;
  void setBedDiameter(float v);
  // ── U02 (BEDSHAPE-COMMIT): BedShapeDialog OK path ──
  /// Single commit point mirroring upstream Tab.cpp:7856-7862 (OK ->
  /// load_key_value("printable_area", shape) + update_changed_ui()): writes
  /// the whole dialog state through the bed_* setters (viewport bed_shape
  /// analog + QSettings persistence + refresh notifications) and the
  /// rectangle footprint into the plate-list geometry — the fork's
  /// printable_area analog (ProjectService embeds it as printable_area
  /// on save, :11001-11013, and arrange reads the same bbox, :4790-4797).
  Q_INVOKABLE void commitBedShape(double widthMm, double depthMm,
                                  double originXMm, double originYMm,
                                  double diameterMm, int shapeType,
                                  double maxHeightMm);
  /// U02 (BEDSHAPE-STL): horizontal-projection outline of an STL file
  /// (upstream BedShapePanel::load_stl geometry half, BedShapeDialog.cpp:
  /// 549-593). Returns the projected contour flattened as [x0,y0,x1,y1,...]
  /// in millimeters, or an empty list when the file is missing/unreadable or
  /// carries no geometry (the caller surfaces the upstream error text).
  Q_INVOKABLE QVariantList bedShapeProjectionFromStl(const QString &stlPath) const;
  /// U02 (BEDSHAPE-DLG): file-existence probe for the Texture/Model groups'
  /// missing-file red state (upstream #E14747 label branch,
  /// BedShapeDialog.cpp:334-341/:427-434). Accepts a local path or file URL.
  Q_INVOKABLE bool fileExists(const QString &path) const;
  /// U02b (BEDSHAPE-DLG): existence probe that also honours the vendor-asset
  /// fallback used by the bed render chain — a bare profile-bundled name
  /// (bed_custom_texture / bed_custom_model) never loads directly but the
  /// renderer falls back to the machine_model asset, so it must not paint
  /// the missing-file red. kind: "texture" | "model".
  Q_INVOKABLE bool bedAssetExists(const QString &kind, const QString &path) const;
  // v5.15 (BEDTEX): bed texture path from the selected printer preset.
  QUrl bedTextureUrl() const;
  // U02 (BEDSHAPE-DLG): bed model STL path (see the Q_PROPERTY comment).
  QUrl bedModelUrl() const;
  // v5.16 (BEDMODEL/BEDTYPE-TEX): bed model mesh + bed-type texture state
  // (accessors for the Q_PROPERTYs above; definitions live with the
  // syncBedFromPrinterPreset body).
  QByteArray bedModelMeshData() const { return m_bedModelMeshData; }
  bool bedTypeTexturesActive() const { return m_bedTypeTexturesActive; }
  bool bedCaliLinesActive() const { return m_bedCaliLinesActive; }
  QString bedTypeImagesDir() const { return m_bedTypeImagesDir; }
  QVariantList bedExcludeAreas() const { return m_bedExcludeAreas; }
  QString extruderRangeWarning() const { return m_extruderRangeWarning; }
  QVariantList extruderPrintableAreas() const;
  QVariantList extruderPrintableHeights() const;
  // ── IDEX/IQEX parallel printing (multi-nozzle batch B) getters ──
  bool imexParallelAvailable() const;
  QStringList imexParallelModes() const;
  QString effectiveImexParallelMode() const;
  QVariantList imexParallelZones() const { return m_imexParallelZones; }
  QString imexVizTheme() const;
  QVariantList filamentNozzleBadges() const
  {
    QVariantList out;
    out.reserve(m_filamentNozzleBadges.size());
    for (const QString &badge : m_filamentNozzleBadges)
      out.append(badge);
    return out;
  }
  /// Volume-type chip label (PrintConfig.hpp:620-630 value → SF/HF/EHF/混合).
  QString nozzleVolumeTypeLabel(int volumeType) const;
  /// Selector option label for a concrete volume type.
  QString volumeSelectorOptionLabel(int volumeType) const;
  /// Recomputes the active plate's IDEX/IQEX zone layout through
  /// Slic3r::compute_imex_zone_layout and, on any change, refreshes
  /// m_imexParallelZones + emits imexZonesChanged. Called from
  /// syncBedFromPrinterPreset (preset/plate-config drives the layout) and the
  /// plate-mode write path.
  void refreshImexParallelZones();
  /// v2.5.3 collision volumes (B2): re-resolves bed_exclude_volumes /
  /// bed_exclude_volume_mode / extruder_bed_exclude_volumes / extruder_offset
  /// through the real Slic3r::get_bed_excluded_regions_by_extruder resolver
  /// and, on any change, refreshes m_collisionVolumes + emits
  /// collisionVolumesChanged. Called from syncBedFromPrinterPreset next to
  /// refreshImexParallelZones so the prism overlay follows every preset /
  /// same-preset value edit live.
  void refreshCollisionVolumes();
  QVariantList collisionVolumes() const { return m_collisionVolumes; }
  float bedHeightToRod() const { return m_bedHeightToRod; }
  float bedHeightToLid() const { return m_bedHeightToLid; }
  /// v5.16: current plate's bed type (Slic3r BedType index).
  int currentPlateBedType() const;
  /// Q11-④: bed-type combo labels indexed by the libslic3r BedType enum
  /// (see the Q_PROPERTY above for the contract).
  QStringList bedTypeLabels() const;
  /// v5.15: pull printable_area + bed_texture from the selected printer
  /// preset into the viewport bed state (mirrors upstream set_bed_shape).
  void syncBedFromPrinterPreset();
  /// FB-R2-06: push the viewport bed (preset printable_area, or the user's
  /// BedShapeDialog edit) into ProjectService so the plate list / import
  /// arrange / plate normalisation use the SAME footprint the renderer draws.
  void syncProjectBedSize();
  /// FB-R6: after a user move (panel / nudge / gizmo drag end) re-seat the
  /// object's plate membership from its new position (cross-plate move).
  void syncPlateMembershipAfterMove(int sourceIndex);
  /// v5.16 (BEDMODEL): load the printer's bed_model STL into the triangle
  /// stream consumed by the viewport (defined in the .cpp).
  QByteArray loadBedModelMesh(const QString &stlPath) const;
  // Phase 100 (WTREAD-01): wipe-tower geometry getters (read-only; set from
  // the SliceService-received WipeTowerGeometry struct, not from QML).
  bool showWipeTower() const;
  float wipeTowerWidth() const;
  float wipeTowerDepth() const;
  float wipeTowerHeight() const;
  float wipeTowerX() const;
  float wipeTowerZ() const;
  // Phase 109 (WTMESH-01/02): Option B real-mesh getters (read-only; set from
  // the SliceService-received WipeTowerGeometry struct, not from QML).
  bool wipeTowerHasRealMesh() const;
  QVariantList wipeTowerMeshVertices() const;
  // Phase 108 (FMAP-01): filament-map auto-recommendation getters (read-only;
  // set from the SliceService-received FilamentMapResult struct, not from QML).
  bool hasAutoFilamentMap() const;
  int autoFilamentMapMode() const;
  QVariantList autoFilamentMaps() const;

  bool allPlatesSliced() const;
  int extruderCount() const;
  Q_INVOKABLE QString extruderUsedLength(int extruderId) const;
  Q_INVOKABLE QString extruderUsedWeight(int extruderId) const;
  bool hasSliceResult() const;
  bool pendingPreviewAfterSlice() const;
  bool previewReusedPreviousGcode() const;
  // Phase 52 PREPSB-05: staleness surface for Preview/Export gating
  QVariantList stalePlateIndices() const;
  bool hasStaleSliceResults() const;
  bool canRequestSlice() const;
  bool canSliceAll() const;
  bool canPreview() const;
  bool canExportGCode() const;
  Q_INVOKABLE bool canExportPlateGCode(int plateIndex) const;
  QString sliceReadinessReason() const;
  QString previewActionHint() const;
  QString exportActionHint() const;
  QString sliceActionLabel() const;
  QString sliceActionHint() const;
  Q_INVOKABLE int plateSliceResultStatus(int plateIndex) const;

  Q_INVOKABLE void requestSlice();
  // An explicit tool request may reslice a fresh plate. The Prepare button
  // continues to require a missing or stale result.
  bool requestPlateSlice(int plateIndex, bool force, bool automatic = false);
  bool sliceInteractionActive() const;
  bool autoSliceBlocked() const;
  Q_INVOKABLE bool requestSliceAll();
  // v2.4 IO: 项目保存/导出转发（EditorVM 持有 projectService_）
  Q_INVOKABLE bool saveProjectAs(const QString &filePath) const;
  /// U13: the model export no longer blocks the GUI thread. STL/OBJ run on a
  /// QtConcurrent worker against a GUI-thread deep-copy of the project model
  /// (same clone-then-handoff idiom as SliceService::startSlice), 3MF rides
  /// ProjectService::writeProjectSnapshotAsync (the U8 async snapshot
  /// engine). Returns true = the export was dispatched; the outcome arrives
  /// through modelExportFinished (BackendContext posts the toast). Returns
  /// false = rejected up front (no model / busy / unsupported format) with
  /// the reason in statusText.
  /// U4: dropped const -- the method flips m_exporting (observable busy
  /// state for BackendContext's central busy cursor) for the whole export
  /// flight. Q_INVOKABLE signature is unchanged for QML/tests.
  Q_INVOKABLE bool exportModel(const QString &filePath, const QString &format);
  // Tool requests may only create new files. A rejected dispatch returns
  // false without a callback. Otherwise report the actual published paths,
  // including successful files preceding a failed batch entry.
  bool exportNewMeshes(const QString &path, const QString &format, bool selectedOnly,
                       bool separateFiles, std::function<bool()> authorized,
                       std::function<void(bool, const QStringList &)> done);
  Q_INVOKABLE void cancelSlice();
  Q_INVOKABLE QString defaultExportGCodeFileName(int plateIndex = -1) const;
  Q_INVOKABLE QUrl defaultExportGCodeUrl(int plateIndex = -1, bool slicedProject = false) const;
  // Keep the publication ID opaque to QML (quint64 exceeds JS integer precision).
  Q_INVOKABLE QString gcodeExportIdentity(int plateIndex = -1) const;
  Q_INVOKABLE QString gcodeExportValidationError(const QString &identity, int plateIndex = -1) const;
  Q_INVOKABLE void rememberGCodeDialogSelection(const QUrl &file);
  Q_INVOKABLE bool requestExportGCode(const QString &targetPath);
  Q_INVOKABLE void requestExportPlateGCode(int plateIndex);
  Q_INVOKABLE bool exportPlateGCodeToPath(int plateIndex, const QString &targetPath);
  Q_INVOKABLE bool requestExportAllGCode(const QString &directoryPath, const QString &baseName = QString(),
      const QStringList &approvedPaths = QStringList());
  /// 请求切换到预览页面（对齐上游 Plater::priv::on_preview）
  Q_INVOKABLE void switchToPreview();
  Q_INVOKABLE bool canActivateGizmo(int gizmoMode) const;
  Q_INVOKABLE QString gizmoStatusText(int gizmoMode) const;
  /// 加载模型文件 (3MF/STL/OBJ)
  Q_INVOKABLE bool loadFile(const QString &filePath);
  /// Phase 237 (VIEW-04): apply a unit conversion to one object (upstream
  /// Plater.cpp:4237-4253 offers model.convert_from_meters(true) /
  /// convert_from_imperial_units(true) after the looks_likeSavedInMeters /
  /// looks_like_imperial_units checks). conversionType is the upstream
  /// Slic3r::ConversionType int (1 = CONV_FROM_INCH x25.4,
  /// 3 = CONV_FROM_METER x1000) forwarded to
  /// ProjectService::convertObjectUnits -> ModelObject::convert_units.
  Q_INVOKABLE bool applyUnitConversion(int objectIndex, int conversionType);
  /// Phase 237 (VIEW-04): unit-inference hint for one object (0 = none,
  /// 1 = meters, 2 = imperial); proxies
  /// ProjectService::loadedObjectUnitHint.
  Q_INVOKABLE int loadedObjectUnitHint(int objectIndex) const;
  /// Phase 237 (VIEW-06): uniform-scale the current selection so it fits the
  /// printable bed bbox, preserving proportions (port of upstream
  /// priv::scale_selection_to_fit_print_volume, Plater.cpp:5135 ->
  /// Selection::scale_to_fit_print_volume, Selection.cpp:1419-1508 rectangle
  /// branch). Returns the applied scale factor (0 = no-op / nothing
  /// selected).
  Q_INVOKABLE double scaleSelectionToFitBed();
  /// Phase 237 (VIEW-06): export the current plate's sliced G-code + plate
  /// 3MF block as *.gcode.3mf (upstream Plater::export_gcode_3mf,
  /// Plater.cpp:11499-11573). targetPath gets the .gcode.3mf suffix appended
  /// when missing (upstream appends .3mf the same way, Plater.cpp:11546
  /// -11547). Returns false when no valid slice result exists.
  Q_INVOKABLE bool requestExportGcode3mf(const QString &targetPath);
  /// AU-gcode3mf: all-plates sliced-file archive (upstream export_all=true).
  Q_INVOKABLE bool requestExportGcode3mfAll(const QString &targetPath);
  /// AU-gcode3mf follow-up: ordinary project 3MF pure export
  /// (upstream export_3mf_copy); never touches project identity/dirty.
  Q_INVOKABLE bool requestExportProject3mfCopy(const QString &targetPath);
  Q_INVOKABLE void cancelExportProject3mf();
  Q_PROPERTY(bool project3mfExporting READ project3mfExporting NOTIFY project3mfExportingChanged)
  bool gcode3mfExporting() const { return m_gcode3mfExporting; }
  bool project3mfExporting() const { return m_project3mfExporting; }
  Q_INVOKABLE void cancelExportGcode3mf();
  Q_PROPERTY(bool gcode3mfExporting READ gcode3mfExporting NOTIFY gcode3mfExportingChanged)
  // Phase 236 (DLG-03): RecenterDialog plumbing (upstream
  // Plater::priv::update_undo_redo_gui / RecenterDialog). Re-runs the
  // outside-bed detection against the real bed Q_PROPERTYs and returns the
  // number of offending objects; objectsOutsideBed refreshes via stateChanged.
  Q_INVOKABLE int checkObjectsOutsideBed();
  /// Phase 236 (DLG-03): move every outside-bed object back into the
  /// printable area (clamp to the bed rectangle, keep the current height).
  /// Returns the number of moved objects; invalidates slice results.
  Q_INVOKABLE int recenterObjectsOutsideBed();
  /// Phase 236 (DLG-03): list the importable model entries of a zip archive
  /// (FileArchiveDialog data source; proxies ProjectService).
  Q_INVOKABLE QStringList listArchiveEntries(const QString &archivePath) const;
  /// Phase 236 (DLG-03): extract the selected entries of a zip archive into a
  /// per-import temp directory and load each through the normal loadFile()
  /// path (FileArchiveDialog "import selected").
  /// U13: the entry sequence is signal-continued — the old implementation
  /// spun QCoreApplication::processEvents() between entries (up to 10s of
  /// busy-wait with full user-input reentrancy mid-import). Returns true
  /// when the sequence started; the imported count is delivered through
  /// archiveImportFinished when the last entry's load settles.
  Q_INVOKABLE bool importArchiveEntries(const QString &archivePath, const QStringList &entries);
  // 1-based project ID, 0 = keep unpainted, -1 = stage a new physical colour.
  Q_INVOKABLE bool assignObjColor(int row, int filamentId);
  Q_INVOKABLE bool setObjColorLimit(int count);
  Q_INVOKABLE void resetObjColors(bool nearestOnly = false);
  bool syncObjRecipe(int row, int assignedId = -1, int inserted = 0, bool appended = false);
  Q_INVOKABLE bool applyPendingObjColors();
  Q_INVOKABLE void dismissPendingObjColors();
  /// 清空当前场景与项目状态（用于顶部工具栏新建）
  Q_INVOKABLE void clearWorkspace();
  /// JSON 项目加载后刷新 UI 状态（供 BackendContext 调用）
  void refreshAfterLoad();
  /// AI/automation refresh hook (OWzx-only, docs/ai-control.md): rebuild the
  /// VM mirrors (object entries, mesh cache, slice-result staleness) after a
  /// scene mutation performed directly on ProjectService by an external
  /// actor (AI tools / scripts). Mirrors the refresh sequence the in-VM
  /// mutation flows run (e.g. duplicateSelectedObjects).
  void refreshAfterExternalSceneChange();
  /// Phase 52 PREPSB-05: invalidate slice/preview/export results for ALL
  /// plates (a preset/scope/option change affects every plate's result). Made
  /// public so the composition root (BackendContext) can call it on
  /// ConfigViewModel::stateChanged. Callers must re-emit stateChanged() so the
  /// stalePlateIndices / hasStaleSliceResults Q_PROPERTYs refresh in QML.
  void invalidateAllSliceResults();
  /// Config-change invalidation that preserves persistent Slic3r::Print slots
  /// for engine incremental step reuse (targetPlateIndex >= 0 scopes to one plate).
  void invalidateSliceResultsForConfigChange(int targetPlateIndex = -1);

  /// Undo/Redo integration (对齐上游 UndoRedo 框架)
  void setUndoRedoManager(UndoRedoManager *manager);
  /// Phase 90 (ASMROUTE-01): active canvas type injected by BackendContext on
  /// view-mode change. Mirrors upstream
  /// get_current_canvas3D()->get_canvas_type() (GLCanvas3D.hpp:509-513). The
  /// int value equals RhiViewport::CanvasType (0=View3D, 1=Preview,
  /// 2=AssembleView). Drives selection/gizmo/undo-redo routing in
  /// availableGizmoMask() and selectSourceObject() (see Plater.cpp:7322,11601,
  /// 11635). Phase 92 adds the Assembly gizmo to the mask.
  void setActiveCanvasType(int type);
  int activeCanvasType() const { return m_activeCanvasType; }
  /// Phase 91 (ASMEXPLODE-01): explosion ratio for AssembleView, mirroring
  /// upstream m_explosion_ratio (GLCanvas3D.hpp:596). setExplosionRatio drives
  /// the per-volume separation rendering via NOTIFY stateChanged.
  float explosionRatio() const { return m_explosionRatio; }
  void setExplosionRatio(float ratio);
  /// Phase 91 (ASMEXPLODE-01): reset explosion ratio to default 1.0, mirroring
  /// upstream reset_explosion_ratio()
  /// (third_party/OrcaSlicer/src/slic3r/GUI/GLCanvas3D.hpp:770-771).
  Q_INVOKABLE void resetExplosionRatio();
  // Phase 92 (ASMMEASURE-01): activate the Assembly measurement gizmo. Mirrors
  // upstream GLGizmoAssembly (Ctrl+Y, ONLY_ASSEMBLY mode,
  // third_party/OrcaSlicer/src/slic3r/GUI/Gizmos/GLGizmoAssembly.cpp:45-51).
  // Returns true if the gizmo is activable (AssembleView + explosion ~ 1.0 +
  // >=2 volumes selected, GLGizmoAssembly.cpp:53-68) and was activated.
  Q_INVOKABLE bool activateAssemblyMeasureGizmo();
  Q_INVOKABLE void deactivateAssemblyMeasureGizmo();
  // Phase 92 (ASMMEASURE-01): Assembly measurement gizmo state accessors. The
  // text/vector accessors compute lazily from the first two selected volumes'
  // AABBs via AssemblyMeasureGeometry (center-to-center distance + longest-axis
  // angle — documented simplification). Empty/zero when <2 volumes selected.
  bool assemblyMeasureGizmoActive() const { return m_assemblyMeasureGizmoActive; }
  QString assemblyMeasureDistanceText() const;
  QString assemblyMeasureAngleText() const;
  QVector3D assemblyMeasureDistanceXyz() const;
  QString assemblyMeasurePlaneText() const;
  // Phase 114 (MEASURE-03): real feature-picking measurement readout
  // accessors (ME-04). The text variants format to upstream precision
  // (3 decimals + unit/glyph, GLGizmoMeasure.cpp:24 format_double). The
  // raw float/vector variants expose the underlying value for debug + the
  // Phase 115 overlay. measureReadoutValid is the gate.
  bool measureReadoutValid() const { return m_measureReadout.valid; }
  QString measureAngleText() const;
  QString measurePerpendicularDistanceText() const;
  QString measureDirectDistanceText() const;
  QString measureDistanceXyzText() const;
  float measureAngleDeg() const { return m_measureReadout.angleDeg; }
  float measurePerpendicularDistance() const
  { return m_measureReadout.perpendicularDistance; }
  float measureDirectDistance() const { return m_measureReadout.directDistance; }
  QVector3D measureDistanceXyz() const { return m_measureReadout.distanceXyz; }
  /// Phase 240 (GIZ-05): in-scene measure overlay geometry (world-space
  /// line stream for the RHI renderer, gated on GizmoMeasure). Wire format:
  /// header [int32 segmentCount] then segmentCount * 2 * [float x,y,z]
  /// segments. Segments: from-anchor -> current/hover anchor (the dimension
  /// line) + a short cross marker at each anchor (upstream renders 3D lines
  /// + dashed dimension line, GLGizmoMeasure.cpp render dimensioning).
  /// Empty when no valid measurement + no hover anchor.
  QByteArray measureOverlayData() const;
  /// Phase 240 (GIZ-05): 2D annotation anchors projected from the 3D
  /// measurement points. Each element is a QVariantMap {x,y,z, label} in
  /// world space; QML positions the label via RhiViewport::
  /// projectWorldToScreen (2D overlay projected from 3D anchor points is
  /// the accepted upstream delta -- the RHI renderer has no text pipeline).
  QVariantList measureOverlayLabels() const;
  /// Phase 114 (MEASURE-03): drive a measurement readout from a Phase 113
  /// SceneRaycaster hit + an optional second hit. Computes the picked
  /// feature(s) via MeasureEngine (Measure::Measuring on the per-volume ITS,
  /// pitfall-6 scrubbed) and the measurement readouts between them, caches
  /// the result into the measure* Q_PROPERTYs, and emits
  /// measureReadoutChanged(). Returns true if a valid readout was produced.
  ///
  /// The single-hit overload (secondHit=false) resolves the feature at the
  /// hit but produces no measurement (measureReadoutValid stays false until
  /// a second feature is supplied) -- the Phase 115 snap UX uses the first
  /// hit to set the "from" feature, the second to compute the readout.
  /// Mirrors the upstream two-click measure flow
  /// (GLGizmoMeasure.cpp m_selected_features first/second).
  ///
  /// All inputs are world-space. objectIndex/volumeIndex/facetIdx come from
  /// SceneRaycasterHit; worldPoint is the hit position; the volume's world
  /// transform is reconstructed on the C++ side from translation + euler
  /// rotation (radians, XYZ order) + scale (Eigen types cannot cross QML,
  /// so the renderer decomposes the candidate worldTransform it already
  /// holds). onlySelectPlane forces the plane feature
  /// (Measuring::get_feature last arg, Measure.hpp:128).
  Q_INVOKABLE bool computeMeasureReadoutFromHit(int objectIndex,
                                                int volumeIndex,
                                                int facetIdx,
                                                QVector3D worldPoint,
                                                QVector3D volumeTranslation,
                                                QVector3D volumeRotationRad,
                                                QVector3D volumeScale,
                                                bool onlySelectPlane,
                                                bool forcePointFeature = false,
                                                int instanceIndex = 0);
  /// Phase 114 (MEASURE-03): clear the cached measurement readout (sends
  /// the measure* Q_PROPERTYs back to their invalid defaults). Call on
  /// cursor-leave / gizmo-deactivate so no stale readout lingers.
  Q_INVOKABLE void clearMeasureReadout();
  Q_INVOKABLE void clearMeasureSecondFeature();
  int measureFeatureCount() const { return !m_measureFromFeatureValid ? 0 : m_measureReadout.valid ? 2 : 1; }

  /// Phase 115 (MEASURE-04): drive the snap UX from a mouse event. Runs the
  /// two-stage pick (Phase 113 SceneRaycaster over the picked source object's
  /// volumes only -- pitfall 7 mitigation, NO whole-scene loop) and feeds the
  /// closest world-space hit through computeMeasureReadoutFromHit (Phase 114
  /// MeasureEngine::getFeature). The shiftHeld arg implements the upstream
  /// Shift toggle (GLGizmoMeasure.cpp:409-442): shiftHeld==true forces
  /// EMode::PointSelection -- the raw world hit point is used as a Point
  /// feature (no feature snapping). shiftHeld==false keeps the default
  /// FeatureSelection (snap to nearest edge/circle/plane). Returns true when
  /// a feature was resolved and the readout (or the "from" stash) updated.
  ///
  /// pickedSourceIndex is the stage-1 survivor from RhiViewport::pickSourceObjectAt
  /// (the cheap ray->AABB prefilter). Stage 2 narrows to that object's volumes.
  Q_INVOKABLE bool pickMeasureFeatureAt(QVector3D rayOrigin,
                                        QVector3D rayDirection,
                                        int pickedSourceIndex,
                                        bool shiftHeld, int instanceIndex = 0);
  /// Phase 115 (MEASURE-04): the FeatureKind of the most recently picked
  /// feature (0=Undef, 1=Point, 2=Edge, 4=Circle, 8=Plane -- mirrors
  /// OWzx::FeatureKind / Measure::SurfaceFeatureType). Drives the gizmo
  /// overlay highlight type (point marker / edge line / circle / plane).
  /// 0 when no feature is currently hovered (ray missed / gizmo off).
  Q_PROPERTY(int measureHoverFeatureKind READ measureHoverFeatureKind NOTIFY measureReadoutChanged)
  int measureHoverFeatureKind() const { return m_measureHoverFeatureKind; }
  /// Phase 115 (MEASURE-04): the world-space position of the most recently
  /// picked feature (the snapped point for PointSelection, or the feature's
  /// representative point for FeatureSelection). Drives the gizmo overlay
  /// marker placement. Origin when no feature is hovered.
  Q_PROPERTY(QVector3D measureHoverWorldPosition READ measureHoverWorldPosition NOTIFY measureReadoutChanged)
  QVector3D measureHoverWorldPosition() const { return m_measureHoverWorldPosition; }
  /// Phase 114 (MEASURE-03): invalidate the per-volume Measure::Measuring
  /// cache. Wire to every mutation that changes a volume mesh (load, cut,
  /// boolean, simplify, drill) -- mirrors the upstream rebuild-on-mesh-
  /// change signal (GLGizmoMeasure.cpp m_curr_measuring rebuild, pitfall 6).
  /// Without this, a stale Measuring would serve features from the OLD mesh.
  Q_INVOKABLE void invalidateMeasureEngine();
  /// Rebuild the packed hollow-marker vertex byte stream from the selected
  /// object's drain holes (mesh-local → world). Emits hollowDataChanged via
  /// callers; this only mutates m_hollowMarkerData.
  void rebuildHollowMarkerData();
  /// AU-3: rebuild the packed brim-ear marker disc stream for the selection.
  void rebuildBrimEarMarkerData();
  /// AU-3: push the BrimPointsCommand for a just-applied edit + slice invalidation.
  void finishBrimPointsEdit(int obj, const QVariantList &before);
  /// v5.13: rebuild the connector-pin marker byte stream from the selected
  /// object's cut_connectors（同 hollow 标记打包格式）。
  void rebuildAdvancedCutConnectorMarkers();
  /// 5.2 batch B6 (EditorCutContourActions.cpp): rebuild the contour part
  /// overlay byte stream from the live CutContourSelection (scene-frame
  /// triangle soup, packed like the marker streams).
  void rebuildCutContourOverlay();
  /// 5.2 batch B6: drop the contour selection + overlay WITHOUT notifying
  /// (the callers emit cutToolChanged themselves, upstream
  /// reset_cut_by_contours on any plane-frame/mode change).
  void resetCutContourState();
  // ── 5.2 batches B4/B5 (EditorCutConnectorActions.cpp) ──
  /// Bulk-edit tail shared by the connector property setters: applies the
  /// patch to the selected pins inside an undoable in-object snapshot and
  /// rebuilds the markers. Returns true when at least one pin changed.
  bool applySelectedConnectorPatch(const OWzx::CutConnectorPatch &patch, const QString &undoText);
  /// B5 tail of a successful cut: scan [firstNewObjectIndex, modelCount) for
  /// open edges; non-empty stores the pending list and emits
  /// cutNonManifoldDetected once (upstream GLGizmoCut.cpp:3639-3682).
  void raiseNonManifoldIfNeeded(int firstNewObjectIndex);
  /// Phase 222 (FIL-COLOUR): sync the active filament colours from
  /// PresetService (via ConfigViewModel) into ProjectService so
  /// plateFilamentColours()/filamentCount() reflect the configured filaments.
  void syncFilamentColours();
  /// Phase 114 (MEASURE-03): test accessor exposing the cached Measuring
  /// count for the measureEngineInstantiatedPerVolume smoke assertion.
  /// Returns 0 when no Measuring is cached (or HAS_LIBSLIC3R is off).
  int measureEngineCachedCount() const;
  /// Config preset injection (对齐上游 PresetBundle::full_fff_config → BackgroundSlicingProcess)
  void setConfigViewModel(ConfigViewModel *vm);
  Q_INVOKABLE void undo();
  Q_INVOKABLE void redo();
  Q_INVOKABLE void clearUndoStack();
  bool canUndo() const;
  bool canRedo() const;
  /// Restore selection state from undo/redo commands (internal use)
  Q_INVOKABLE void restoreSelection(const QSet<int> &sourceIndices, int primaryIndex);
  /// Rebuild object list and notify (called by undo/redo commands after model changes)
  Q_INVOKABLE void rebuildAndNotify();
  UndoRedoManager *undoRedoManager() const { return m_undoManager; }
  // 5.2 batch 3: the target volumes of the assemble visibility action --
  // the volume selection when present, else all volumes of each selected
  // source object (upstream selection.get_volume_idxs()).
  QList<QPair<int, int>> assembleSelectionTargetVolumes() const;

private slots:
  /// Phase 100 (WTREAD-01): receives the captured-by-value wipe-tower geometry
  /// delivered by SliceService::wipeTowerGeometryReady on the GUI thread.
  /// Applies the has_wipe_tower() gate (WTREAD-02): when geometry.valid is
  /// false, m_showWipeTower is forced to false and the dim members are left
  /// untouched (no placeholder pushed as "real" geometry). Always emits
  /// wipeTowerGeometryChanged() so the QML bindings refresh.
  void onWipeTowerGeometryReady(const WipeTowerGeometry &geometry);
  void onSequentialPrintClearanceReady(const SequentialPrintClearance &clearance);
  /// Phase 108 (FMAP-01): receives the captured-by-value filament-map auto-
  /// recommendation delivered by SliceService::filamentMapReady on the GUI
  /// thread. Applies the valid gate: when result.valid is false (user picked
  /// Manual, so the engine computed no auto-map), m_hasAutoFilamentMap is
  /// forced to false and the maps/mode members are left untouched (no stale
  /// map leaks to the Phase 110 UI). Always emits filamentMapChanged() so the
  /// QML bindings refresh.
  void onFilamentMapReady(const FilamentMapResult &result);

signals:
  void stateChanged();
  /// "修复模型" terminal report: success flag, open-edge count before/after
  /// the CGAL repair, and a ready-to-show human message (BackendContext turns
  /// it into a toast). Emitted for both the no-op (already watertight) and
  /// the failure paths so the user always gets feedback.
  void objectRepairFinished(bool success, int openEdgesBefore,
                            int openEdgesAfter, const QString &message);
  void meshRepairBusyChanged();
  // ── S1 (2026-10-15): semantic-cluster NOTIFY signals ────────────────────
  // The audit ④ S1 god-signal split. stateChanged stays as the TRANSITION
  // umbrella: every discrete mutation still emits it (unmigrated consumers
  // keep working); only per-frame drag moves drop it (they emit
  // transformChanged alone). The cluster signals model "which sub-state
  // changed" for the first time:
  //   transformChanged     -- instance/assemble transforms edited (the ONLY
  //                           signal a gizmo drag frame emits; per S3 the
  //                           channel is meshBatchInstanceTransforms /
  //                           assemble*), the ObjectManipulation panel
  //                           readouts, and the position-live viewport
  //                           warning scan (which also re-runs on bed
  //                           geometry changes).
  //   selectionChanged     -- the selected object/volume set, the primary
  //                           selection, or the context-menu probes changed.
  //   plateChanged         -- plate list/count/name/lock/custom-settings or
  //                           the current plate switched.
  //   sceneTopologyChanged -- objects/volumes/instances/mesh content added,
  //                           removed or replaced (mesh blob + batch tables).
  //   busyStateChanged     -- the U4 synchronous busy flags (importing /
  //                           arranging / exporting) flipped.
  // Emission matrix (the *ClusterChanged() helpers in the .cpp): a drag frame
  // emits transformChanged ONLY; a discrete transform edit adds the umbrella;
  // a selection edit also re-emits transformChanged (the manipulation panel
  // must re-read the new selection); a topology edit fans out to ALL four
  // clusters; a plate edit stays plate-scoped. Q_PROPERTYs re-point onto
  // these signals cluster by cluster (one S1 commit per cluster); the
  // umbrella is deleted once every consumer has migrated (S1 follow-up).
  void transformChanged();
  void selectionChanged();
  void selectedObjectInfoTextChanged();
  void plateChanged();
  /// MP-THUMB: any plate's thumbnail cache changed (main or picking variant
  /// write landed, or the cache was cleared). The reactive carrier for the
  /// plateThumbnailRevision Q_PROPERTY -- plate-card bindings read the
  /// revision to re-query the plateThumbnailBase64 invokable live.
  void plateThumbnailsChanged();
  /// The current-plate switch -- deliberately narrower than plateChanged so
  /// the per-switch GL-thumbnail re-request (PreparePage
  /// onCurrentPlateIndexChanged) does not fire on every plate-scoped edit.
  void currentPlateIndexChanged();
  /// CloneDialog flow: emitted by requestCloneDialog() when the selection
  /// is cloneable; the page shell opens the pure-presentation dialog.
  void cloneDialogRequested();
  /// Clone auto-arrange preference changed (persisted through
  /// AppSettingsService).
  void cloneAutoArrangePreferredChanged();
  /// The assemble hidden-volume set changed (render-only state).
  void assembleVisibilityChanged();
  /// MP5 (dev plan 多盘 2026-10-20): slice-all advanced to the next plate
  /// (upstream on_process_completed -> select_plate + select_plate_view,
  /// Plater.cpp:12761-12782) -- the viewport answers with a topfront
  /// zoom onto that plate.
  void sliceAllAdvanced(int plateIndex);
  void plateGCodeExportRequested(int plateIndex);
  void gcode3mfOverwriteRequested(int plateIndex, const QString &finalPath);
  void batchGcodeOverwriteRequested(const QString &directory, const QString &baseName, const QStringList &files);
  /// MP9-followup (dev plan 多盘 2026-10-20): per-slice progress ticks for
  /// the rail's live percentage label — a dedicated carrier so the hot
  /// per-percent updates do NOT ride plateChanged (which rebuilds the rail's
  /// thumbnail model).
  void sliceProgressChanged();
  void statusTextChanged();
  // Emitted for edits only. Clearing results on load/reset is not a request to slice.
  void sliceInputsEdited(int plateIndex);
  void sliceInteractionFinished();
  void sceneTopologyChanged();
  void busyStateChanged();
  void loadProgressChanged();
  void loadStageChanged();
  void arrangeProgressChanged();
  void gcode3mfExportingChanged();
  void project3mfExportingChanged();
  void flattenHoverChanged();
  void paintDataChanged();
  /// B5-A: texture layer stack mutated (service op, undo/redo of a stack
  /// command, or layer enablement flip). Carries textureDisplacementLayers.
  void textureDisplacementChanged();
  /// B5-A: the active texture slot switched (also drives paintDataChanged
  /// for the PaintEngine overlay re-sync).
  void activeTextureLayerChanged();
  /// B5-A: async preview/bake job cluster carrier (busy/progress/status).
  void textureDisplacementJobChanged();
  /// B5-B: preview surface / UV editor state changed (mode flip, preview
  /// landed, layer edit that moves the uniforms).
  void texturePreviewChanged();
  /// PAINT-ALT-WHEEL-CLIP: the published active-instance anchor changed
  /// (selection, primary instance, or scene snapshot/transform refresh).
  void paintClipAnchorChanged();
  void paintClippingPositionChanged();
  // Phase B fine-grained domain signals replacing catch-all NOTIFY stateChanged.
  void workspaceStatusChanged();
  void historyAndClipboardChanged();
  void cutToolChanged();
  void hollowToolChanged();
  void brimEarsToolChanged();
  void variableLayerHeightChanged();
  void variableLayerHeightHoverChanged();
  void meshToolChanged();
  void arrangeOptionsChanged();
  void sliceReadinessChanged();
  void viewportWarningChanged();
  void volumeFitHintChanged();
  /// G-03: emitted on every successful slice with the fresh G-code path —
  /// the print dialog listens for this to continue into device selection
  /// after an on-demand slice (upstream Plater.cpp:7172 slices from the
  /// print flow; BackgroundSlicingProcess finished -> send).
  void printSliceReady(const QString &gcodePath);
  /// FB-R7-09: re-emitted from SliceService::sliceFailed so QML flows (the
  /// print dialog's on-demand slice) can react to a real failure
  /// deterministically instead of polling stateChanged.
  void sliceFailed(const QString &message);
  void hollowDataChanged();
  void brimEarsDataChanged();
  void advancedCutConnectorDataChanged();
  void bedShapeChanged();
  // 5.2 batch B5: fired ONCE per successful cut whose results carry open
  // edges (upstream shows the prompt once per cut, GLGizmoCut.cpp:3653-3659);
  // cutNonManifoldStateChanged rides the pending-list mutations.
  void cutNonManifoldDetected(int affectedVolumeCount);
  void cutNonManifoldStateChanged();
  // U02 (FGATE): emitted when setMachineSyncReady flips the gate so the
  // FilamentGroupPopup Convenience-mode bindings refresh.
  void machineSyncReadyChanged();
  void sequentialClearanceChanged();
  // Multi-nozzle batch B: the IDEX/IQEX parallel surface changed — availability,
  // mode roster, the active plate's effective mode, the computed zone layout or
  // the per-slot nozzle badges. Replaces the five separate NOTIFYs these
  // Q_PROPERTYs would otherwise need (they all recompute from the same
  // resolved-config snapshot).
  void imexZonesChanged();
  // v2.5.3 collision volumes (B2): the resolved prism list changed (see the
  // collisionVolumes Q_PROPERTY contract).
  void collisionVolumesChanged();
  void pendingObjColorsChanged();
  void objColorMappingChanged();
  void objColorMappingRequested(const QString &objectName);
  /// Phase 237 (VIEW-04): a freshly imported object tripped the upstream
  /// saved-unit heuristic (Plater.cpp:4237-4253) — the shell should offer the
  /// scale-to-millimeters confirm. unitHint: 1 = meters (x1000),
  /// 2 = imperial (x25.4).
  void unitConversionPromptRequested(int objectIndex, int unitHint, const QString &objectName);
  /// Phase 237 (VIEW-04): zero-volume objects were auto-removed after an
  /// import (upstream Model::removed_objects_with_zero_volume +
  /// Plater.cpp:4231-4233 info dialog; OWzx surfaces a notification).
  void zeroVolumeObjectsRemoved(int removedCount);
  /// Phase 145 (EMB-03): async emboss result delivery. Re-emitted from
  /// ProjectService's embossVolumeAdded/Failed so QML binds to a single
  /// EditorViewModel signal source.
  void embossVolumeAdded(int objectIndex, const QString &volumeName);
  void embossVolumeFailed(const QString &reason);
  /// Phase 196 (FEAT-01): emitted when m_embossRunning changes.
  void embossRunningChanged();
  /// Phase 100 (WTREAD-01): emitted whenever the wipe-tower geometry is
  /// refreshed from a SliceService readback (valid or invalid). Drives the
  /// six wipe-tower Q_PROPERTYs above.
  void wipeTowerGeometryChanged();
  /// Phase 108 (FMAP-01): emitted whenever the filament-map auto-recommendation
  /// is refreshed from a SliceService readback (valid or invalid). Drives the
  /// three auto* Q_PROPERTYs above.
  void filamentMapChanged();
  /// Phase 114 (MEASURE-03): emitted whenever the feature-picking
  /// measurement readout is refreshed (valid or cleared). Drives the nine
  /// measure* Q_PROPERTYs above.
  void measureReadoutChanged();
  void assemblyMeasureGizmoActiveChanged();
  void selectionSettingsRequested();
  /// Phase 198 (PHASE198): emitted by requestObjectLayerRanges() so the host
  /// page opens the per-object layer-range editor (对齐上游 GUI_ObjectLayers).
  void objectLayerRangeRequested();
  /// 请求切换到预览页面（对齐上游 Plater::priv::on_preview）
  void previewRequested();
  /// U13: async model export (exportModel) settled. success=false carries
  /// the failure reason. BackendContext turns this into the export toast.
  void modelExportFinished(bool success, const QString &filePath, const QString &error);
  /// U13: the zip-archive import sequence started by importArchiveEntries
  /// finished — imported of requested entries loaded successfully.
  void archiveImportFinished(int imported, int requested);
  /// AU-grouping: archive multi-entry import awaits the QML grouping
  /// decision (extracted file paths, temp dirs kept alive by the caller).
  void importGroupingRequested(const QStringList &filePaths);

private:
  bool applySelectionDrop(bool toggleAutoDrop);
  bool addHandyModelToPlate(int plateIndex, const QString &modelId);
  void refreshMeshCacheAndFitHint();
  bool m_paintRefreshPending = false;
  void schedulePaintOverlay();
  void syncSceneRenderStoreTransforms();
  /// Re-resolve the published paint clipping anchor from the current active
  /// source/instance + published SceneSnapshot (one O(batches) scan).
  void refreshPaintClipAnchor();
  int paintInstanceIndex(int source) const;
  // ── S1: cluster emission helpers (see the signals block for the matrix).
  /// Discrete transform edit: transform channel + umbrella.
  void emitTransformEdited();
  /// Selection edit: selection + transform (panel re-read) + umbrella.
  void emitSelectionClusterChanged();
  /// Plate edit: plate + umbrella. Callers that also touch the selection
  /// (e.g. a plate switch revalidating it) pair this with
  /// emitSelectionClusterChanged().
  void emitPlateClusterChanged();
  /// Scene topology edit: all four clusters + umbrella (an object added or
  /// removed changes the mesh blob, the batch tables, the transform channel
  /// length and usually the selection/plate views at once).
  void emitSceneTopologyClusterChanged();
  /// Paint/flatten-gizmo state edit: paint channel + umbrella. The paint
  /// readouts (brush params, MMU extruder pick, flatten probes) already
  /// re-evaluate off the pre-existing paintDataChanged carrier.
  void emitPaintClusterChanged();
  bool removeFilamentSlot(int from, int to);
  // Only commands with this editor as their resync target invalidate their
  // own plates. Other PaintCommand users can supply a null view model.
  class PlateScopedPaintCommand final : public PaintCommand {
  public:
    using PaintCommand::PaintCommand;
  };
  static bool isPaintOnly(const QUndoCommand *command);
  bool commitStudyCoupon(Slic3r::Model *model);
  bool commitStudyPaint(int index, const Slic3r::TriangleSelector &selector);
  friend class MixedFilamentEditor;
  friend class ObjColorMappingTests; // fault injection at the compound edit boundary
  bool changeFilamentSlot(OWzx::FilamentSlotEdit edit, const QString &label,
                          const std::function<bool()> &applyConfig,
                          const std::function<void(bool)> &applyScene = {},
                          const std::function<bool()> &sceneValid = {});
  void invalidateSliceResultsForCurrentPlate();
  void invalidateSliceResultsForPlate(int plateIndex);
  void markPublishedSlicesStale();
  void handOffCurrentSlice();
public:
  /// Revoke the affected plates before queued slice completions can run.
  Q_INVOKABLE void invalidateSliceResultsForPlates(const QList<int> &plateIndices);
  /// rebuildAndNotify without its blanket current-plate slice invalidation:
  /// arrange undo/redo invalidates exactly the affected plates itself.
  Q_INVOKABLE void rebuildAfterArrangeUndo();
  /// Shared dispatch-time capture for arrange/fill undo entries.
  static QList<ArrangeUndoCommand::Entry> captureArrangeEntries(ProjectService *svc);
private:
  /// Review P1-5: the wipe-tower arrange obstacle reads the GLOBAL merged
  /// preset config (upstream ArrangeJob reads preset_bundle::full_config,
  /// not the per-plate config). Built once per arrange call and handed to
  /// ProjectService::arrangeObjects as the wipeTowerContext map.
  QVariantMap arrangeWipeTowerContext() const;
  // P15.11: drag-time sequential clearance preview (upstream
  // GLCanvas3D::update_sequential_clearance + reset_sequential_print_clearance).
  // begin is called by every beginGizmo{Move,Rotate,Scale}Drag (the
  // RhiViewport mouse-handler drag hooks emit gizmoDragBegin/gizmoDragEnd for
  // them); refresh restarts the 150 ms debounce on each applyGizmo*Delta;
  // end cancels stale computes and restores the validation payload. All three
  // gate on the resolved ByObject print sequence (GLCanvas3D.cpp:5193-5195).
  void beginDragSequentialClearance();
  void refreshDragSequentialClearance();
  void endDragSequentialClearance();
  /// P15.11: debounce-timer callback -- collects the CURRENT instance poses
  /// (value only) and runs SequentialClearanceCompute::runCompute on
  /// QtConcurrent with a generation counter; the finished handler drops stale
  /// results and reuses onSequentialPrintClearanceReady for delivery.
  void dispatchDragSequentialClearanceCompute();
  void rebuildObjectEntriesFromService();
  /// FB-R7-05 (P1): push the merged preset config + bed shape into
  /// SliceService before ANY slice dispatch. requestSlice used to be the only
  /// caller, so a slice-all that ran before the first single-plate slice
  /// sliced with factory defaults (layer_height 0.2 instead of the preset).
  void pushSliceConfigToService();
  bool sliceDispatchReady(bool allowAutomaticSlicing) const;
  bool sliceDispatchAvailable() const;
  bool eligibleForSliceAll(int plateIndex) const;
  /// Shared tail of every plane-cut dispatch (plain, rotated, groove,
  /// connector): whole-scene undo snapshot around \a cutOperation,
  /// selection of the cut pieces, refresh. \a cutOperation returns the index
  /// of the first resulting object or -1 on failure.
  bool runCutOperation(const std::function<int()> &cutOperation, int srcIdx, int keepMode);
  /// Effective tongue-and-groove parameters for performCut / canPerformCut
  /// (independent groove values when >0, else the connectorSize-derived
  /// defaults; flaps angle converted to radians).
  void effectiveGrooveParams(float *depthOut, float *widthOut, float *flapsAngleRadOut) const;
  /// Phase 240 (GIZ-02): shared paint commit path. Mirrors the painted
  /// TriangleSelector into the Qt data layer (setTriangleSupportState),
  /// writes the FacetsAnnotation back to the ModelVolume (so the slice
  /// consumes the paint) and pushes a PaintCommand (undoable). Used by both
  /// paintAtFacet (brush) and smartFillAtFacet (seed fill).
  void commitPaintedSelector(int objectIndex, int volumeIndex, int facetIdx, int state);
  void clearSelectedPaint(PaintKind kind, const QString &label);
  bool deleteSelectedVolumesBySource();
  void ensureValidObjectSelection(bool preferFirstVisible);
  void clearContextState();
  QList<int> baseVisibleObjectIndices() const;
  QString sourceObjectGroupLabel(int sourceIndex) const;
  QString sourceObjectGroupKey(int sourceIndex) const;
  int mapFilteredToSourceIndex(int filteredIndex) const;
  QList<int> visibleObjectIndices() const;
  bool currentPlateHasPrintableObjects() const;
  bool hasValidSliceResultForPlate(int plateIndex) const;
  void checkViewportWarnings();
  // ── Q8(1): measureDimensions contract implementation ────────────────────
  /// Selected-set bounding-box size (dx, dy, dz, dx*dy*dz) derived from the
  /// cached mesh blob (parseAllSourceObjectBoundsFromMeshBlob), unioned over
  /// m_selectedSourceIndices. All zeros when the selection is empty or none
  /// of the selected objects has a renderable batch — the header contract
  /// ("全零表示无选中") is the single source of truth for consumers.
  QVector4D computeSelectedMeasureDimensions() const;
  // ── Q8(2): single real-bed detection track ───────────────────────────────
  /// One bed scan shared by checkViewportWarnings (viewport warning banner)
  /// and checkObjectsOutsideBed (RecenterDialog input), so the two consumers
  /// can never drift apart again. Reads the REAL bed Q_PROPERTYs
  /// (bedWidth/bedDepth/bedOriginX/bedOriginY, synced from the printer
  /// preset's printable_area by syncBedFromPrinterPreset) — the old
  /// viewportWarning track hardcoded a 220x220/250 mock bed.
  struct BedOutsideScan
  {
    struct Entry
    {
      int index = -1;
      int instance = -1;
      int plate = -1;
      float minX = 0.f;
      float maxX = 0.f;
      float minY = 0.f;
      float maxY = 0.f;
    };
    QVector<Entry> outside;  ///< one entry per instance outside its bed
  };
  BedOutsideScan scanObjectsAgainstBed(float marginMm) const;
  /// The shared per-object footprint estimate used by every bed consumer
  /// (warning banner, RecenterDialog detection and recenter clamp). Mock-mode
  /// heuristic (no per-object mesh size on the Q_PROPERTY API): scale * 5.
  void objectBedFootprint(int objectIndex, float *outHalfW, float *outHalfD) const;
  /// Real print-height limit from the merged machine preset
  /// (printable_height). Returns 0 when unknown — the height warning is
  /// suppressed instead of inventing a bed height.
  float printableHeightMm() const;
  // ── U13: GUI-freeze removal ──────────────────────────────────────────────
  /// Dispatches the next pending zip-archive entry (or finishes the
  /// sequence). Re-entered from the loadFinished continuation connection
  /// after each entry's async load settles (registered after the main
  /// loadFinished handler, so per-entry post-load rebuild runs first).
  void startNextArchiveImport();
  /// Ends the archive-import sequence: clears the pending queue, reports the
  /// imported/requested count through archiveImportFinished.
  void finishArchiveImportSequence();
  // Phase 92 (ASMMEASURE-01): Assembly measurement gizmo activability. Mirrors
  // upstream GLGizmoAssembly::on_is_activable()
  // (third_party/OrcaSlicer/src/slic3r/GUI/Gizmos/GLGizmoAssembly.cpp:53-68):
  // active canvas is AssembleView (2) AND explosion ratio ~= 1.0 (within 1e-2,
  // matching upstream abs(ratio-1.0f) < 1e-2) AND >=2 volumes selected. Used by
  // availableGizmoMask() AssembleView branch and activateAssemblyMeasureGizmo().
  int assemblySelectedVolumeCount() const;
  bool isAssemblyMeasureActivable() const;
  bool setAssemblyMeasureGizmoActive(bool active);
  // Refresh the assembly object data pool from the displayed scene when
  // m_activeCanvasType == 2 (CanvasAssembleView), mirroring upstream
  // GLGizmosManager.cpp:427-431 running in the AssembleView-only gizmo
  // update. Prepare/Preview never call this (isolation constraint).
  void refreshAssembleViewDataPool();
  // Phase 93 (ASMROUTE-02): test accessor exposing the cached object count
  // for the AssembleView data pool. Returns 0 when the pool is not currently
  // valid (i.e. when not on AssembleView, or update() has released the
  // resource) — which is itself the isolation assertion consumed by the
  // assembleViewDataPoolIsolatedFromPrepareAndPreview smoke test.
  int assembleViewDataPoolObjectCountForTest() const;

  struct ObjectEntry
  {
    QString name;
    bool printable = true;
  };

  ProjectService *projectService_ = nullptr;
  SliceService *sliceService_ = nullptr;
  // MP-THUMB: monotonic plate-thumbnail revision (plateThumbnailRevision
  // Q_PROPERTY). Bumped on every successful thumbnail cache write so QML
  // plate-card bindings referencing the property re-query the
  // plateThumbnailBase64 invokable live.
  int m_plateThumbnailRevision = 0;
  OWzx::CadParametricService *m_cadParametricService = nullptr;
  OWzx::CadTimelinePreview *m_cadTimeline = nullptr;
  // Service this editor registered itself with as ICadStagingHost (cleared
  // symmetrically in bindCadParametricService / ~EditorViewModel so the raw
  // staging-host pointer in the service never dangles).
  OWzx::CadParametricService *m_cadStagingService = nullptr;
  QList<QMetaObject::Connection> m_cadConnections;
  // Staged async CAD builds (方案 1): scans `objectIndex`'s bed rectangle
  // against every other object on `plateIndex` and slides X/Y onto the
  // nearest non-overlapping free spot inside the bed bounds. True when the
  // object already fits without overlap or a free spot was found.
  bool shiftObjectToFreeSpot(int objectIndex, int plateIndex);
  ConfigViewModel *configViewModel_ = nullptr;
  UndoRedoManager *m_undoManager = nullptr;
  // Multi-nozzle batch A: the resolved printer profile snapshot behind
  // multiNozzleExtruderCapabilities / multiNozzleProfileActive /
  // autoAssignPlateFilaments (full-config resolution of the merged preset
  // through SliceConfigBuilder, then MultiNozzleService::profileFromConfig).
  OWzx::MultiNozzleProfile multiNozzleProfileFromConfig() const;
  // Primitive-size dialog + clone preferences (upstream app_config);
  // optional so plain test/service builds use the built-in defaults.
  AppSettingsService *m_appSettings = nullptr;
  // 5.2 batch 3: the assemble-canvas hidden volume set, keyed
  // (sourceObjectIndex, volumeIndex) -- pure render state (see the
  // assembleHiddenVolumeKeys property comment). Cleared whenever the scene
  // topology rebuilds (rebuildObjectEntriesFromService), matching upstream
  // where a scene reload rebuilds GLVolumes visible again.
  QSet<QPair<int, int>> m_assembleHiddenVolumes;
  // X6: object-list panel scene-tree bridge (see the sceneTreeModel
  // Q_PROPERTY above). Owned by this VM; reads the service source-index
  // surface, mutates only through this VM's undo-wired methods.
  SceneTreeModel *m_sceneTreeModel = nullptr;
  // Phase 90 (ASMROUTE-01): active canvas type (0=View3D, 1=Preview,
  // 2=AssembleView). Default View3D. Set by BackendContext::setCurrentViewMode.
  int m_activeCanvasType = 0;
  // Phase 91 (ASMEXPLODE-01): explosion ratio mirroring upstream
  // m_explosion_ratio (GLCanvas3D.hpp:596, default 1.0). Drives the per-volume
  // separation offset in RhiViewportRenderer's CanvasAssembleView branch.
  float m_explosionRatio = 1.0f;
  // Phase 92 (ASMMEASURE-01): Assembly measurement gizmo active flag. Set by
  // activateAssemblyMeasureGizmo() only when isAssemblyMeasureActivable() is
  // true. Mirrors upstream GLGizmoBase::m_state activation.
  bool m_assemblyMeasureGizmoActive = false;
  // Phase 93 (ASMROUTE-02): AssembleView data pool — caches per-object info
  // for the AssembleView gizmos. Updated ONLY when m_activeCanvasType == 2
  // (CanvasAssembleView), mirroring upstream GLGizmosManager.cpp:427-431
  // where update_data() runs the pool update with the full bitmask on
  // AssembleView and with None otherwise (releasing all resources).
  // Prepare/Preview never populate or read it (isolation constraint).
  AssembleViewDataPool m_assembleViewDataPool;
  QString statusText_ = tr("就绪");
  QList<ObjectEntry> m_objects;
  QVariantList m_objectsOutsideBed;
  struct ObjDraft;
  std::shared_ptr<ObjDraft> m_objDraft;
  static bool containsObjFile(const QStringList &paths);
  bool loadObjFiles(int plate, const QStringList &paths, bool grouped, bool singleObject, bool autoDrop);
  void beginObjColorMapping(int first);
  void matchObjColors(int count, bool nearestOnly, bool keepAssignments = false);
  void discardStaleObjColors();
  void finishObjColorMapping(bool resume);
  void promptImportedUnits(int first);
  bool m_objBatchLoading = false;
  /// Phase 237 (VIEW-04): set by loadFile and consumed by the loadFinished
  /// handler so the zero-volume / unit-inference checks only run for model
  /// imports (upstream gates them on !is_project_file, Plater.cpp:4229).
  bool m_pendingLoadIsModelImport = false;
  int m_preLoadModelCount = 0;
  std::unique_ptr<ModelImportCommand> m_pendingImportUndo;
  QSet<int> m_selectedSourceIndices;
  QSet<QString> m_selectedInstanceKeysSet;
  int m_primaryInstanceIndex = -1;
  QSet<QString> m_collapsedGroupKeys;
  QSet<int> m_collapsedObjectSourceIndices;
  QList<ObjectEntry> m_clipboard; ///< 剪贴板缓冲区
  /// v5.16 (UNDO-05): 剪贴板整对象 3MF 快照（与 m_clipboard 条目平行，对齐上游
  /// Selection::copy_to_clipboard 的对象深拷贝语义——粘贴恢复网格/变换/覆盖而非仅名字）
  QList<QByteArray> m_clipboardSnapshots;
  int m_primarySelectedSourceIndex = -1;
  int m_rotateInitSourceIndex = -1;
  QVector3D m_rotateInitRotation;
  QVector3D m_rotateInitScale{1.f, 1.f, 1.f};
  int m_selectedVolumeObjectSourceIndex = -1;
  QSet<int> m_selectedVolumeIndices;
  int m_selectedVolumeIndex = -1;
  bool m_showAllObjects = false;
  bool m_showLabels = false;
  int m_objectOrganizeMode = 0;
  QVector4D m_fitHint; ///< (cx, cy, cz, radius) in GL coords; zero = invalid
  // Q8(1): memoized selected-set bbox behind measureDimensions(). Mutable
  // because the getter lazily rebuilds it; m_measureDimensionsDirty is set by
  // the stateChanged hook (constructor) and by refreshMeshCacheAndFitHint.
  mutable QVector4D m_measureDimensions; ///< (dx, dy, dz, volume) in mm; zero = no selection
  mutable bool m_measureDimensionsDirty = true;
  bool m_uniformScale = true;     ///< uniform scale lock (对齐上游 ObjectManipulation)
  int m_coordinatesType = 0;      ///< 0=World, 1=Object/Instance, 2=Part/Local
  // Flatten/Cut state (对齐上游 GLGizmoFlatten / GLGizmoCut)
  int m_flattenFaceCount = 0;
  int m_cutAxis = 2;              ///< 0=X, 1=Y, 2=Z (默认沿 Z 轴切割)
  qreal m_cutPosition = 0.0;
  /// Upstream plane flip state (GLGizmoCut.cpp:2604): the plane frame
  /// carries a local X half-turn -- position invariant, normal inverted.
  bool m_cutPlaneFlipped = false;
  int m_cutKeepMode = 0;          ///< 0=全部保留, 1=保留上半, 2=保留下半
  // RG-R4-02 (F8-e) + 5.2 batch B2: upstream per-half After-cut flags with
  // the D2 defaults (GLGizmoCut.hpp:128-131: upper place=true, everything
  // else false).
  bool m_cutPlaceOnCutUpper = true;
  bool m_cutPlaceOnCutLower = false;
  bool m_cutFlipUpper = false;
  bool m_cutFlipLower = false;
  bool m_cutToParts = false;
  /// Phase 240 (GIZ-03/GIZ-04): flatten hover highlight payload + interactive
  /// cut-plane tilt (upstream GLGizmoCut3D m_rotation).
  QByteArray m_flattenHoverData;
  float m_cutRotationX = 0.0f;    ///< degrees, tilt around world X
  float m_cutRotationY = 0.0f;    ///< degrees, tilt around world Y
  float m_cutRotationZ = 0.0f;    ///< degrees, spin around the plane normal
  // Cut connector (对齐上游 GLGizmoCut connector settings)
  int m_cutMode = 0;              ///< 0=Planar, 1=TongueAndGroove
  int m_connectorType = 0;        ///< 0=Plug, 1=Dowel, 2=Snap
  int m_connectorStyle = 0;       ///< 0=Prism, 1=Frustum
  int m_connectorShape = 3;       ///< 0=Triangle, 1=Square, 2=Hexagon, 3=Circle
  float m_connectorSize = 5.0f;   ///< 连接器尺寸 mm
  /// v5.12 gap-closure: independent groove params (upstream Cut::Groove).
  /// When >0, override the connectorSize-derived defaults. grooveFlapsAngle
  /// is in degrees from QML; performCut converts to radians.
  float m_grooveDepth = 0.0f;         ///< 0 = use connectorSize default
  float m_grooveWidth = 0.0f;         ///< 0 = use connectorSize*4 default
  float m_grooveFlapsAngle = 60.0f;   ///< degrees, clamped 30..120 (upstream default PI/3 = 60)
  // 5.2 batch B3: multi-slot groove params (upstream GLGizmoCut.hpp:135-139:
  // count 1, gap 10 in the gizmo; the OWzx panel seeds gap 0 per the locked
  // B3 contract, and the gap only matters at count > 1).
  int m_cutGrooveCount = 1;
  double m_cutGrooveGap = 0.0;
  double m_cutGrooveAngle = 0.0;      ///< degrees 0..15 (upstream input range)
  float m_connectorDepth = 3.0f;  ///< connector height in mm (upstream Depth slider value, GLGizmoCut.cpp:3891-3894)
  // Measure selection (upstream GLGizmoMeasure)
  int m_measureSelectionMode = 0; ///< 0=Default point, 1=Feature selection
  OWzx::SceneRenderStore *m_sceneRenderStore = nullptr;
  OWzx::SceneRenderStore *m_ownedSceneRenderStore = nullptr;
  QByteArray m_sequentialClearanceOutline;
  QByteArray m_sequentialClearanceFill;
  QByteArray m_sequentialHeightFill;
  // P15.11: drag-time preview state. m_validationClearance* backs up the
  // post-validate payload while the drag overwrites the live streams; the
  // restore at drag end (upstream reset_sequential_print_clearance at
  // mouse_up, GLCanvas3D.cpp:4698) brings the last validation result back
  // (empty backup = cleared). The generation counter cancels in-flight
  // QtConcurrent computes when the drag ends or a newer tick supersedes them.
  bool m_sequentialClearancePreviewMode = false;
  bool m_dragClearanceActive = false;
  quint64 m_dragClearanceGeneration = 0;
  QTimer *m_dragClearanceTimer = nullptr; ///< 150 ms single-shot move debounce
  SequentialClearanceCompute::HullCache m_dragClearanceHullCache;
  SequentialClearanceCompute::ConfigValues m_dragClearanceConfig;
  QByteArray m_validationClearanceOutline;
  QByteArray m_validationClearanceFill;
  QByteArray m_validationClearanceHeightFill;
  QList<int> m_cachedMeshBatchSourceObjectIndices;
  QList<int> m_cachedMeshBatchVolumeIndices;
  QList<int> m_cachedMeshBatchInstanceIndices;
  // P15.1/15.2 (COLOR): per-batch render-channel metadata caches.
  QList<int> m_cachedMeshBatchVolumeTypes;
  QList<int> m_cachedMeshBatchExtruderIds;
  QList<int> m_cachedMeshBatchPrintableFlags;
  ContextMenuFamily m_contextMenuFamily = ContextMenuNone;
  int m_contextSourceObjectIndex = -1;
  int m_contextVolumeIndex = -1;
  int m_contextInstanceIndex = -1;
  int m_contextPlateIndex = -1;
  QHash<QString, QVariant> m_contextProcessSettingsClipboard;
  bool m_contextProcessSettingsAreVolumeScoped = false;
  bool m_slicingAll = false;
  /// MP9-followup: plates whose last slice FAILED — the rail's persistent
  /// SLICE_FAILED badge (upstream keeps the failure flag until the plate is
  /// re-sliced successfully). Cleared on success and on full invalidation.
  QSet<int> m_failedPlateKeys;
  QSet<int> m_stalePlateKeys; ///< tracks plates whose previous slice result no longer matches current inputs
  /// Phase 239 (ENGN-01): set by switchToPreview() when the current plate's
  /// result is stale (kick reslice) or valid (kick previous-G-code reuse);
  /// consumed by the sliceFinished handler to complete the page switch.
  bool m_pendingPreviewAfterSlice = false;
  /// Phase 239 (ENGN-02): the current preview entry reused the previous
  /// G-code; cleared by the slice-result invalidation set.
  bool m_previewReusedPreviousGcode = false;
  // U4: synchronous GUI-blocking operation states (importing / arranging /
  // exporting Q_PROPERTYs). Each is set true immediately before the blocking
  // run and false immediately after, so BackendContext's direct-connection
  // busy-cursor slot applies the override cursor BEFORE the GUI thread blocks
  // and releases it on every linear path (success / failure / early return).
  //@{
  QString m_loadStage;
  bool m_importing = false;
  bool m_arranging = false;
  bool m_exporting = false;
  bool m_gcode3mfExporting = false;  // AU-gcode3mf async sliced-file write
  bool m_project3mfExporting = false;  // AU-gcode3mf follow-up: project copy export
  //@}
  // AU-1: in-flight background arrangement (single flight). The job holds
  // polygon copies + a full-model signature; computeArrangeJob runs on a
  // worker thread, applyArrangeJob re-verifies the signature on this thread.
  std::unique_ptr<PendingArrange> m_pendingArrange;
  QFutureWatcher<OWzx::ArrangeOutcome> *m_arrangeWatcher = nullptr;
  //@{
  // ── U13: GUI-freeze removal ──────────────────────────────────────────────
  /// Target path of the 3MF model export dispatched through
  /// ProjectService::writeProjectSnapshotAsync; consumed by
  /// consumePendingExportSnapshot when snapshotFinished delivers.
  QString m_pendingExportSnapshotPath;
  /// Zip-archive import sequence state (signal-continued since U13).
  bool m_archiveImportActive = false;
  QString m_archiveImportArchivePath;
  QStringList m_archiveImportPendingEntries;
  int m_archiveImportTotalCount = 0;
  int m_archiveImportedCount = 0;
  //@}
  // Viewport warnings (对齐上游 EWarning)
  int m_viewportWarning = 0;    ///< 0=none, 1=ObjectOutside, 2=ObjectClashed
  QString m_viewportWarningMessage;
  /// Cached extruderRangeWarning text, recomputed only by
  /// checkViewportWarnings() (geometry/transform/plate/bed/filament-assignment
  /// triggers) so QML reads never rescan the model on the hot path.
  QString m_extruderRangeWarning;
  // Arrange settings (对齐上游 ArrangeSettings)
  float m_arrangeDistance = 0.f;       ///< 0 = auto spacing
  bool  m_arrangeRotation = false;    ///< 自动旋转
  bool  m_arrangeAlignY = false;      ///< 对齐 Y 轴
  bool  m_arrangeMultiMaterial = true; ///< 允许多耗材同板
  bool  m_arrangeAvoidCalibration = true; ///< 避免校准区域
  // Support painting (对齐上游 GLGizmoFdmSupports)
  int m_activePaintKind = -1;              ///< -1=passive MMU, 0=Support, 1=Seam, 2=Mmu, 3=FuzzySkin, 4=TextureDisplacement (B5-A) write-back routing
  // B5-A: the texture layer slot (0..7) Paint Kind 4 strokes write into
  // (upstream GLGizmoTextureDisplacement m_active_layer_slot).
  int m_activeTextureLayerIndex = 0;
  // B5-A: QML-facing error line (last service error or a target-resolution
  // failure). The service keeps its own lastError; this member is the single
  // surface the property exposes.
  QString m_textureDisplacementError;
  // B5-B: preview surface mode (0 Off / 1 Shaded / 2 UVCheck / 3 PaintMask).
  int m_texturePreviewMode = 0;
  // B5-A: the lazy texture-displacement service (layer stack + async
  // preview/bake + library). Created on first surface use; owned here so its
  // signals fan into this VM's refresh cluster.
  mutable std::unique_ptr<OWzx::TextureDisplacementService> m_textureDisplacementService;
  int m_supportPaintTool = 1;              ///< 0=None, 1=Enforcer, 2=Blocker
  int m_supportPaintCursorType = 0;        ///< 0=Circle, 1=Sphere, 2=Pointer, 3=HeightRange, 4=GapFill
  int m_supportPaintToolType = 0;          ///< 0=Brush, 1=BucketFill, 2=SmartFill, 3=GapFill
  float m_supportPaintCursorRadius = 5.0f; ///< Brush radius in mm
  float m_supportPaintAngleThreshold = 45.0f; ///< Overhang highlight angle
  float m_supportPaintSmartFillAngle = 30.0f; ///< Smart fill angle threshold
  float m_supportPaintGapArea = 1.0f;      ///< Gap fill area threshold mm2 (upstream TriangleSelectorPatch::gap_area, 0..5 step 0.2)
  int m_mmuPaintTool = 0;                 ///< PAINT-MMU-TOOLS: 0=Brush, 1=BucketFill, 3=GapFill, 4=HeightRange (upstream m_current_tool)
  bool m_mmuBucketEdgeDetection = false;  ///< PAINT-MMU-TOOLS: bucket-fill edge detection (upstream m_detect_geometry_edge)
  float m_paintHeightRange = 0.2f;        ///< PAINT-MMU-TOOLS: height-range band span mm (upstream m_cursor_height, 0.2 default, 0.1..8)
  double m_paintClippingPosition = 0.0;   ///< PAINT-ALT-WHEEL-CLIP: cross-section ratio, 0 = off (upstream ObjectClipper m_clp_ratio)
  QVector4D m_paintClipAnchor;            ///< Active instance origin+radius (GL world, plate shift included)
  bool m_supportPaintOnOverhangsOnly = false; ///< Restrict painting to overhangs
  float m_supportPaintOverhangAngle = 0.0f;   ///< GIZ-02 overhang filter angle (deg)
  bool m_supportEnable = false;            ///< Support enabled flag
  int m_supportType = 0;                   ///< 0=normal, 1=tree
  QList<OWzx::ObjectPaintData> m_paintData;  ///< 对齐上游 per-volume paint data
  // Seam painting (对齐上游 GLGizmoSeam)
  int m_seamPaintTool = 0;                 ///< 0=None, 1=Enforcer, 2=Blocker
  float m_seamPaintCursorRadius = 2.0f;
  bool m_seamPaintOnOverhangsOnly = false;
  // P11.B2.3 brush-drag axis lock: 0=off, 1=Vertical, 2=Horizontal
  int m_paintLockAxis = 0;
  // Hollow gizmo (对齐上游 GLGizmoHollow)
  bool m_hollowEnabled = true;             ///< m_enable_hollowing
  float m_hollowHoleRadius = 2.0f;        ///< m_new_hole_radius
  float m_hollowHoleHeight = 6.0f;        ///< m_new_hole_height
  float m_hollowOffset = 3.0f;            ///< m_offset_stash
  float m_hollowQuality = 0.5f;           ///< m_quality_stash
  float m_hollowClosingDistance = 2.0f;    ///< m_closing_d_stash
  int m_hollowHoleCount = 0;      ///< selected drain holes count
  QByteArray m_hollowMarkerData;         ///< packed world-space disc vertices for renderer
  // AU-3 Brim Ears gizmo (对齐上游 GLGizmoBrimEars)
  float m_brimEarRadius = 3.2f;          ///< m_new_point_head_radius (seeded from config on refresh)
  float m_brimEarsMaxAngle = 125.0f;     ///< brim_ears_max_angle default
  float m_brimEarsDetectionLength = 1.0f;///< brim_ears_detection_length default
  bool m_brimEarsOuterOnly = false;      ///< brim_ears_outer_only default

  // Variable layer height
  float m_variableLayerHeightQuality = 0.5f;
  int m_variableLayerHeightSmoothRadius = 5;
  double m_variableLayerHeightHoverZ = -1.0;
  QByteArray m_variableLayerHeightBefore;
  bool m_variableLayerHeightDragActive = false;
  int m_brimEarPointCount = 0;
  int m_brimEarsInvalidCount = 0;
  QSet<int> m_brimSelectedPoints;
  int m_brimDragIndex = -1;              ///< point being dragged (AU-3 review)
  bool m_brimHoverValid = false;         ///< AU-3 review: hover ghost shown
  int m_brimHoverObject = -1;
  QVector3D m_brimHoverStored;
  // AU-3 review radius burst (upstream begin/apply_radius_change pair).
  bool m_brimRadiusPending = false;
  QVariantList m_brimRadiusBefore;
  QTimer *m_brimRadiusCommitTimer = nullptr;
  int m_brimDragObject = -1;
  QVariantList m_brimDragBefore;
  QByteArray m_brimEarsMarkerData;       ///< packed world-space disc vertices for renderer
  QByteArray m_advancedCutMarkerData;    ///< v5.13: packed connector-pin marker vertices
  int m_simplifyWantedCount = 0;          ///< target triangle count (0=auto)
  float m_simplifyMaxError = 0.0f;       ///< max quadric error (0=auto)
  int m_mmuSelectedExtruder = 0;          ///< currently selected extruder for MMU painting
  // Drill (对齐上游 GLGizmoDrill)
  float m_drillRadius = 5.0f;
  float m_drillDepth = 50.0f;
  int m_drillShape = 0;                  ///< 0=Circle, 1=Triangle, etc.
  int m_drillDirection = 0;              ///< 0=Top-down, 1=Bottom-up
  bool m_drillOneLayerOnly = false;
  // Emboss (对齐上游 GLGizmoEmboss)
  QString m_embossText;
  float m_embossHeight = 2.0f;
  float m_embossDepth = 1.0f;
  QString m_embossFontPath; // Phase 144 (EMB-01): empty = default system font
  // Phase 158 (EMBO-F01): style axes. boldness + italic map to FontProp;
  // use-surface + curve-projection are projection concepts (geometry
  // deformation deferred — upstream has no ProjectCurve class).
  float m_embossBoldness = 0.0f;
  bool m_embossItalic = false;
  bool m_embossUseSurface = false;
  bool m_embossCurveProjection = false;
  // Phase 196 (FEAT-01): true while an async emboss job is in flight.
  bool m_embossRunning = false;
  bool m_embossSignalsConnected = false;
  int m_pendingEmbossObjectIndex = -1;
  // Phase 158 (EMBO-F02): SVG depth-modifier (Z-scale on the imported mesh).
  float m_svgDepthModifier = 1.0f;
  // MeshBoolean (对齐上游 GLGizmoMeshBoolean)
  int m_booleanOperation = 1;             ///< 0=union, 1=diff, 2=intersect
  bool m_booleanDeleteInputDiff = false;  ///< pin m_diff_delete_input default
  int m_booleanSrcObjectIndex = -1;
  int m_booleanSrcVolumeIndex = -1;
  int m_booleanToolObjectIndex = -1;
  int m_booleanToolVolumeIndex = -1;
  bool m_booleanDeleteInputInter = false; ///< pin m_inter_delete_input default

  enum class AssemblyTool { Move, Rotate, Scale };
  struct AssemblyDrag {
    AssemblyTool tool;
    OWzx::AssemblyTransform start;
    OWzx::AssemblyTransform preview;
    Slic3r::Vec3d cumulative;
  };
  std::optional<AssemblyDrag> m_assemblyDrag;
  std::optional<OWzx::AssemblyTransform> selectedAssemblyTransform() const;
  void beginAssemblyDrag(AssemblyTool tool);
  void applyAssemblyDelta(AssemblyTool tool, const Slic3r::Vec3d &delta);
  void endAssemblyDrag(AssemblyTool tool);
  void finishActiveAssemblyDrag();
  void cancelAssemblyDrag(bool restore = true);
  void commitAssemblyEdit(const OWzx::AssemblyTransform &before, const OWzx::AssemblyTransform &after,
                          const QString &dragLabel = {});

  // Phase 69: move-gizmo drag coalescing state (supports multi-selection).
  struct GizmoMoveDragTarget {
    int sourceIndex = -1;
    int volumeIndex = -1;
    int instanceIndex = -1;
    quint64 objectId = 0;
    QVector3D startPos;
    QList<int> startPlates;
    QString instanceKey;
  };
  QList<QPair<int, int>> selectedPlateMoveInstances() const;
  bool transferInstancesToPlate(const QList<QPair<int, int>> &instances, int targetPlateIndex);
  QList<GizmoMoveDragTarget> resolveGizmoMoveTargets() const;
  bool isGizmoMoveTargetValid(const GizmoMoveDragTarget &target) const;
  bool matchesActiveGizmoMoveSelection(const QList<GizmoMoveDragTarget> &dragTargets) const;
  bool m_gizmoMoveDragActive = false;
  int m_gizmoMoveDragCanvasType = 0;
  bool m_gizmoMoveDragIsMultiInstance = false;
  bool m_gizmoMoveDragPlatesInvalidated = false;
  int m_gizmoMoveDragInstanceKeyCount = 0;
  QList<int> m_gizmoMoveDragAffectedPlates;
  QList<GizmoMoveDragTarget> m_gizmoMoveDragTargets;
  QList<double> m_gizmoRotateStartBottoms;
  bool m_gizmoRotateDragActive = false;
  QVector3D m_gizmoRotateDragStartRot;
  int m_gizmoRotateDragSourceIndex = -1;
  int m_gizmoRotateDragVolumeIndex = -1;
  // PER-INSTANCE-SEL: instance row captured at drag begin (-1 = object level).
  int m_gizmoRotateDragInstanceIndex = -1;
  QList<double> m_gizmoScaleStartBottoms;
  bool m_gizmoScaleDragActive = false;
  QVector3D m_gizmoScaleDragStartScale;
  int m_gizmoScaleDragSourceIndex = -1;
  int m_gizmoScaleDragVolumeIndex = -1;
  // PER-INSTANCE-SEL: instance row captured at drag begin (-1 = object level).
  int m_gizmoScaleDragInstanceIndex = -1;
  // Cut connector editing toggle (upstream GLGizmoCut3D
  // m_connectors_editing, unified into the GizmoCut panel).
  bool m_advCutConnectors = false;
  // 5.2 batch B4: selected pin indices on the selected cut object (pin
  // order); B5: open-edge (objectIndex, volumeIndex) pairs awaiting the
  // repair prompt decision (upstream once-per-cut prompt state).
  QList<int> m_advancedCutSelectedConnectors;
  QList<QPair<int, int>> m_pendingNonManifoldVolumes;
  QList<quint64> m_pendingCutVolumeIds;
  std::shared_ptr<OWzx::MeshRepairTransaction> m_meshRepair;
  QList<QPair<int, int>> meshRepairTargets(int singleObject = -1) const;
  bool runMeshRepair(const QList<QPair<int, int>> &targets, bool cutResults, bool background);
  bool finishMeshRepair(const std::shared_ptr<OWzx::MeshRepairTransaction> &job, bool cutResults);
  static bool isMeshRepair(const QUndoCommand *command);
  // 5.2 batch B6: contour part classification (upstream GLGizmoCut3D
  // m_part_selection) owned by the VM; rebuilt on demand and reset whenever
  // the cut plane frame, cut mode, connector editing or selection changes.
  std::unique_ptr<OWzx::CutContourSelection> m_cutContourSelection;
  bool m_cutContourToggled = false; ///< any part flipped away from default
  QByteArray m_cutContourOverlayData;  ///< packed scene-frame part triangles
  // The (object, cut-plane frame) signature the selection was built for;
  // ensureCutContourSelection rebuilds when the live state drifts, so the
  // gates can never consume a classification from a stale plane.
  int m_cutContourObjectIndex = -1;
  int m_cutContourFrameAxis = -1;
  double m_cutContourFramePosition = 0.0;
  float m_cutContourFrameRotX = 0.f;
  float m_cutContourFrameRotY = 0.f;
  float m_cutContourFrameRotZ = 0.f;
  bool m_cutContourFrameFlipped = false;
  /// 5.2 batch B4: world-space pin base positions (pin order) rebuilt with
  /// the marker blob; feeds the viewport pin hit test + rect selection.
  QVariantList m_advancedCutConnectorWorldPositions;
  // Phase 240 (GIZ-06): simplify three-stage preview state (upstream
  // GLGizmoSimplify m_state running/success + preview triangle count).
  bool m_simplifyPreviewRunning = false;
  int m_simplifyPreviewTriangleCount = -1;
  quint64 m_simplifyPreviewGeneration = 0;
  int m_simplifyPreviewObjectIndex = -1;
  int m_simplifyPreviewWantedCount = 0;
  float m_simplifyPreviewMaxError = 0.f;
  std::vector<std::shared_ptr<const indexed_triangle_set>> m_simplifyPreviewMeshes;
  quint64 m_simplifyPreviewObjectId = 0;
  quint64 m_simplifyPreviewVolumeId = 0;
  int m_simplifyPreviewVolumeIndex = -1;
  const void *m_simplifyPreviewSourcePtr = nullptr;
  std::shared_ptr<std::atomic_bool> m_simplifyPreviewCancelFlag;
  std::shared_ptr<const OWzx::MeshChunk> m_simplifyPreviewChunk;
  std::shared_ptr<const OWzx::SceneSnapshot> m_simplifyPreviewBase;
  QHash<quint64, std::shared_ptr<const OWzx::MeshChunk>> m_simplifyPreviewOrigChunks;
  void publishSimplifyPreviewSnapshot();
  void restoreSceneSnapshotAfterSimplifyPreview();
  // FaceDetector (对齐上游 GLGizmoFaceDetector)
  float m_faceDetectorAngle = 5.0f;
  int m_faceDetectorResultCount = 0;  ///< v5.12: faces found by detectFlatFaces
  // Text (对齐上游 GLGizmoText)
  QString m_textContent;
  float m_textSize = 20.0f;
  // SVG (对齐上游 GLGizmoSVG)
  QString m_svgFilePath;
  float m_svgScale = 1.0f;
  // Bed shape state (对齐上游 BedShapeDialog / bed_shape)
  float m_bedWidth = 220.0f;
  float m_bedDepth = 220.0f;
  float m_bedMaxHeight = 300.0f;
  float m_bedOriginX = 0.0f;
  float m_bedOriginY = 0.0f;
  int m_bedShapeType = 0;                 ///< 0=Rectangle, 1=Circle, 2=Custom
  float m_bedDiameter = 220.0f;
  // v5.15 (BEDTEX): bed texture path + last-synced printer preset (guards
  // the stateChanged-driven re-sync so only preset changes re-apply the bed).
  QUrl m_bedTextureUrl;
  // U02 (BEDSHAPE-DLG): bed model STL path (parallel to m_bedTextureUrl).
  QUrl m_bedModelUrl;
  // U02 (FGATE): machine-sync gate (defaults false = upstream disconnected).
  bool m_machineSyncReady = false;
  QString m_bedSyncedPreset;
  QByteArray m_bedModelMeshData;
  bool m_bedTypeTexturesActive = false;
  bool m_bedCaliLinesActive = false;
  QString m_bedTypeImagesDir;
  QVariantList m_bedExcludeAreas;
  // Multi-nozzle batch B: the active plate's computed IDEX/IQEX zone layout
  // (refreshImexParallelZones output; see the Q_PROPERTY contract) plus the
  // resolved parallel surface the same refresh publishes.
  QVariantList m_imexParallelZones;
  // v2.5.3 collision volumes (B2): the active plate's resolved prism list
  // (refreshCollisionVolumes output; see the Q_PROPERTY contract).
  QVariantList m_collisionVolumes;
  bool m_imexParallelAvailable = false;
  QStringList m_imexParallelModes;
  QString m_imexParallelMode = QStringLiteral("primary");
  // LeftSidebar per-slot badge list (same refresh as the parallel surface).
  QStringList m_filamentNozzleBadges;
  // Last extruder print-volume snapshot pushed to ProjectService
  // (syncBedFromPrinterPreset change detection, pin set_bed_shape inputs).
  std::vector<Slic3r::Pointfs> m_syncedExtruderAreas;
  std::vector<double> m_syncedExtruderHeights;
  std::vector<Slic3r::Vec2d> m_syncedPrintableArea;
  double m_syncedPrintableHeight = -1.0;
  bool syncExtruderPrintSnapshot();
  float m_bedHeightToRod = 0.0f;
  float m_bedHeightToLid = 0.0f;
  // Phase 100 (WTREAD-01): wipe-tower geometry mirrored from the SliceService
  // readback (Print::wipe_tower_data() captured by value in the worker).
  // Defaults match RhiViewport.h:304-309 (show=false, 10/10/50/100/25) so the
  // pre-slice renderer is unchanged. m_showWipeTower is the WTREAD-02 gate
  // (Print::has_wipe_tower()): false on single-material slices so no
  // placeholder box leaks.
  bool m_showWipeTower = false;
  float m_wipeTowerWidth = 10.f;
  float m_wipeTowerDepth = 10.f;
  float m_wipeTowerHeight = 50.f;
  float m_wipeTowerX = 100.f;
  float m_wipeTowerZ = 25.f;
  // Phase 109 (WTMESH-01/02): Option B real-mesh readback state. m_hasRealMesh
  // gates the renderer branch; m_meshVertices carries the flattened XYZ triples
  // (libslic3r world frame) as a std::vector<float> for the getter to convert
  // to QVariantList. Defaults keep hasRealMesh=false so the pre-slice and
  // single-material paths take the Option A fallback.
  bool m_wipeTowerHasRealMesh = false;
  std::vector<float> m_wipeTowerMeshVertices;
  // Phase 108 (FMAP-01): filament-map auto-recommendation readback state.
  // m_hasAutoFilamentMap is the valid gate (mirrors WTREAD-02 showWipeTower):
  // false until a valid auto recommendation arrives. m_autoFilamentMapMode is
  // the resolved OWzx::FilamentMapMode; m_autoFilamentMaps is the 1-based
  // per-extruder group id list. Defaults keep the pre-slice UI inert so no
  // stale recommendation leaks before the first real readback.
  bool m_hasAutoFilamentMap = false;
  int m_autoFilamentMapMode = static_cast<int>(OWzx::FilamentMapMode::fmmDefault);
  QVariantList m_autoFilamentMaps;
  // Phase 114 (MEASURE-03): feature-picking measurement readout cache.
  // m_measureReadoutValid is the gate (mirrors WTREAD-02 / FMAP-01 valid-
  // flag pattern): false until a valid readout is computed, so no stale
  // value leaks to the Phase 115 UI. The text getters format on demand;
  // the raw values live here and are surfaced via the Q_PROPERTY getters.
  struct MeasureReadout
  {
    bool valid = false;
    bool hasAngle = false;
    float angleDeg = 0.0f;          // Measure::AngleAndEdges.angle, deg
    bool hasPerpendicularDistance = false;
    float perpendicularDistance = 0.0f; // distance_infinite
    bool hasDirectDistance = false;
    float directDistance = 0.0f;    // distance_strict
    bool hasDistanceXyz = false;
    QVector3D distanceXyz;          // distance_xyz
  };
  MeasureReadout m_measureReadout;
  // Phase 114 (MEASURE-03): per-volume Measure::Measuring engine. Held via
  // unique_ptr + forward-declared so the MeasureEngine.h (and its libslic3r
  // Point.hpp include) does NOT leak into this header. Lazily constructed
  // on the first computeMeasureReadoutFromHit call, invalidated on mesh
  // change via invalidateMeasureEngine(). Null when HAS_LIBSLIC3R is off.
  std::unique_ptr<OWzx::MeasureEngine> m_measureEngine;
  // Phase 114 (MEASURE-03): the first ("from") feature of the two-click
  // measure flow (mirrors GLGizmoMeasure m_selected_features.first). When
  // set, the next computeMeasureReadoutFromHit measures against it; when
  // empty, the next hit becomes the "from" feature. Held as the hit fields
  // (no libslic3r SurfaceFeature -- pitfall 6). The volume world transform
  // is stored as its translation/rotation/scale decomposition so the C++
  // side can rebuild the Eigen Transform3d (Eigen types cannot be Q_PROPERTY
  // members and cannot cross QML). The valid flag + world point moved
  // outside the guard (Phase 240 GIZ-05 overlay getters).
  int m_measureFromObjectIndex = -1;
  int m_measureFromInstanceIndex = 0;
  int m_measureFromVolumeIndex = -1;
  QVector3D m_measureFromVolumeTranslation;
  QVector3D m_measureFromVolumeRotationRad;
  QVector3D m_measureFromVolumeScale{1.0f, 1.0f, 1.0f};
  int m_measureFromFacetIdx = -1;
  // Phase 115 (MEASURE-04): two-stage pick stage-2 raycaster. Lazily built on
  // the first pickMeasureFeatureAt call from the SAME ITS source MeasureEngine
  // uses (ProjectService::volumeMeshIts, Phase 112). invalidateMeasureEngine
  // drops both caches so a mesh change refreshes them together (pitfall 6/7).
  std::unique_ptr<OWzx::SceneRaycaster> m_sceneRaycaster;
  // Phase 120 (PAINT-01): per-volume TriangleSelector owner. Lazily built on
  // the first paintAtFacet call from ProjectService::volumeMeshTriangleMesh
  // (TS-01 aliasing shared_ptr -- keeps the TriangleMesh alive for the
  // selector's lifetime). Reuses m_sceneRaycaster for the stage-2 hit so the
  // raycaster + paint engine share the same ITS identity + cache invalidation
  // (invalidateMeasureEngine drops both). The m_paintData QList<ObjectPaintData>
  // above is kept only as a back-compat enum mirror; PaintEngine is the real
  // per-volume owner (replaces the flat placeholder, CONTEXT.md gap 3).
  // Per-kind PaintEngine caches (0=Support, 1=Seam, 2=Mmu) so switching paint
  // gizmos never mixes annotations and normal Prepare view can persist MMU
  // painted facets across all objects on the active plate.
  // Batch 4B: slot 3 = FuzzySkin (PaintKind::FuzzySkin).
  // B5-A: slots 4..11 = the eight texture-displacement layer slots
  // (PaintKind::TextureDisplacement + activeTextureLayerIndex); each slot is
  // its own per-volume selector cache because each is its own annotation.
  mutable std::array<std::unique_ptr<OWzx::PaintEngine>, 12> m_paintEngines;
  OWzx::PaintEngine *ensurePaintEngineForKind(int kind) const;
  OWzx::PaintEngine *cachedPaintEngineForKind(int kind) const;
  /// B5-A: the PaintEngine for texture layer slot (index 4 + slot).
  OWzx::PaintEngine *ensurePaintEngineForTextureSlot(int slot) const;
  OWzx::PaintEngine *cachedPaintEngineForTextureSlot(int slot) const;
  void hydratePaintSelectorIfNeeded(OWzx::PaintEngine *engine, int objIdx,
                                    int volIdx, int kind, int textureSlot = -1) const;
  // PAINT-ALT-WHEEL-CLIP: bounding sphere (xyz = center, w = radius) of the
  // active selection in the render/GL world frame (plate shift baked in), from
  // the SAME SceneSnapshot batches the renderer's model batches carry. This is
  // the single geometry source for the typed PaintClippingState shared by the
  // CPU paint paths, the brush cursor and the fragment-shader uniform.
  // Phase 114 (MEASURE-03) + Phase 240 (GIZ-05): the "from" anchor flag +
  // world point live OUTSIDE the HAS_LIBSLIC3R guard so the overlay getters
  // (measureOverlayData/Labels) compile unconditionally with a defined
  // (false/origin) value when libslic3r is off (same pattern as
  // m_measureHoverWorldPosition below).
  bool m_measureFromFeatureValid = false;
  QVector3D m_measureFromWorldPoint;
  // 5.2 batch C: whether the stashed "from" pick was a Shift (PointSelection)
  // pick -- the from-feature re-resolves as the raw point, matching the
  // current-click side (GLGizmoMeasure.cpp:409-442).
  bool m_measureFromForcePoint = false;
  // Phase 115 (MEASURE-04): the most recently picked feature kind + world
  // position (drives the gizmo overlay highlight). Reset to Undef/origin by
  // clearMeasureReadout() (mirrors WTREAD-02 / FMAP-01 always-emit pattern).
  // Kept outside the HAS_LIBSLIC3R guard so the Q_PROPERTY getters always have
  // a defined value (0/origin) when libslic3r is off.
public:
  QObject *sceneSelectionViewModel() const;
  QObject *transformGizmoViewModel() const;
  QObject *plateViewModel() const;
  QObject *meshToolViewModel() const;

private:
  OWzx::SceneSelectionViewModel *m_sceneSelectionVm = nullptr;
  OWzx::TransformGizmoViewModel *m_transformGizmoVm = nullptr;
  OWzx::PlateViewModel *m_plateVm = nullptr;
  OWzx::MeshToolViewModel *m_meshToolVm = nullptr;
  int m_measureHoverFeatureKind = 0;  // OWzx::FeatureKind::Undef == 0
  QVector3D m_measureHoverWorldPosition;
};
