#pragma once
#include "core/rendering/CameraNavigation.h"

#include <QByteArray>
#include <QUrl>
#include <QHoverEvent>
#include <QImage>
#include <QPointF>
#include <QPointer>
#include <QQuickRhiItem>
#include <QElapsedTimer>
#include <QRectF>
#include <QSize>
#include <QString>
#include "core/rendering/NavigatorCube.h"

class QTimer;
#include <QVariant>
#include <QVector3D>
#include <QVector4D>
#include <array>
#include <optional>
#include <vector>

#include "CameraController.h"
#include "core/rendering/CutPlaneFrame.h"
#include "core/rendering/ObjectPicking.h"
#include "core/rendering/PaintSection.h"
#include "core/rendering/PrepareSceneData.h"
#include "core/rendering/SceneRenderStore.h"
#include "core/rendering/ViewportContextHit.h"
#include "core/theme/ThemeTokens.h"

class RhiViewportRenderer;

class RhiViewport : public QQuickRhiItem
{
  Q_OBJECT
  Q_PROPERTY(int canvasType READ canvasType WRITE setCanvasType NOTIFY canvasTypeChanged)
  // Phase 91 (ASMEXPLODE-01): explosion ratio mirroring upstream m_explosion_ratio
  // (GLCanvas3D.hpp:596, default 1.0). The setter calls update() so the renderer
  // re-applies the per-volume offset on every change. Bound from
  // editorVm.explosionRatio in AssemblePage.qml.
  Q_PROPERTY(float explosionRatio READ explosionRatio WRITE setExplosionRatio NOTIFY explosionRatioChanged)
  // Shared C++ render data bus (Phase C). Replaces multi-megabyte meshData and
  // previewData QByteArray bindings across QML with O(1) immutable snapshots.
  Q_PROPERTY(QObject *renderStore READ renderStore WRITE setRenderStore NOTIFY renderStoreChanged)
  // P15.11: backend-packed sequential clearance streams. Geometry is opaque
  // bytes here; collision calculation never occurs in QML/RHI.
  Q_PROPERTY(QByteArray sequentialClearanceOutline READ sequentialClearanceOutline WRITE setSequentialClearanceOutline)
  Q_PROPERTY(QByteArray sequentialClearanceFill READ sequentialClearanceFill WRITE setSequentialClearanceFill)
  Q_PROPERTY(QByteArray sequentialHeightFill READ sequentialHeightFill WRITE setSequentialHeightFill)
  Q_PROPERTY(bool sequentialClearanceActive READ sequentialClearanceActive WRITE setSequentialClearanceActive)
  // P15.11: true while the clearance streams hold the drag-time preview
  // (upstream render_fill=false). The renderer uploads the upstream NO_FILL
  // gray (0.75, 0.75, 0.75, 0.75) instead of the failure blue and keeps the
  // overlay visible during the gizmo drag (validation overlay stays hidden).
  Q_PROPERTY(bool sequentialClearancePreviewMode READ sequentialClearancePreviewMode WRITE setSequentialClearancePreviewMode)
  Q_PROPERTY(int layerMin READ layerMin WRITE setLayerMin)
  Q_PROPERTY(int layerMax READ layerMax WRITE setLayerMax)
  Q_PROPERTY(int moveEnd READ moveEnd WRITE setMoveEnd)
  Q_PROPERTY(bool showTravelMoves READ showTravelMoves WRITE setShowTravelMoves)
  Q_PROPERTY(bool showBed READ showBed WRITE setShowBed)
  Q_PROPERTY(float bedWidth READ bedWidth WRITE setBedWidth)
  Q_PROPERTY(float bedDepth READ bedDepth WRITE setBedDepth)
  Q_PROPERTY(float bedOriginX READ bedOriginX WRITE setBedOriginX)
  Q_PROPERTY(float bedOriginY READ bedOriginY WRITE setBedOriginY)
  Q_PROPERTY(int bedShapeType READ bedShapeType WRITE setBedShapeType)
  Q_PROPERTY(float bedDiameter READ bedDiameter WRITE setBedDiameter)
  // v5.15 (BEDTEX): printer-profile bed texture image (upstream PartPlate
  // m_logo_texture_filename sourced from the machine model's bed_texture).
  Q_PROPERTY(QUrl bedTextureUrl READ bedTextureUrl WRITE setBedTextureUrl NOTIFY bedTextureUrlChanged)
  // v5.16 (BEDMODEL): printer bed_model STL triangle stream (scene coords).
  Q_PROPERTY(QByteArray bedModelMeshData READ bedModelMeshData WRITE setBedModelMeshData)
  // v5.16 (EXCLAREA): bed_exclude_area polygons (flat x,y point lists,
  // upstream coPoints) rendered by PartPlate::render_exclude_area.
  Q_PROPERTY(QVariantList bedExcludeAreas READ bedExcludeAreas WRITE setBedExcludeAreas)
  // v5.16 (HTLIMIT): upstream render_height_limit — ByObject clearance rings
  // at extruder_clearance_height_to_rod/_to_lid (Plater.cpp:8151-8152).
  Q_PROPERTY(float bedHeightToRod READ bedHeightToRod WRITE setBedHeightToRod)
  Q_PROPERTY(float bedHeightToLid READ bedHeightToLid WRITE setBedHeightToLid)
  Q_PROPERTY(bool bedHeightLimitActive READ bedHeightLimitActive WRITE setBedHeightLimitActive)
  // Q9 (OUTOFBED): printer-preset printable_height feeding the print-volume
  // top clamp (upstream z_data = {0, printable_height}, GLCanvas3D.cpp:7183/
  // 7189). 0 keeps the clamp unbounded. The renderer forwards it to
  // PrepareSceneData::setPrintableHeight each synchronize (the setter is
  // nearlyEqual-guarded, so no scene churn on repeat values).
  Q_PROPERTY(float bedPrintableHeight READ bedPrintableHeight WRITE setBedPrintableHeight)
  // Per-extruder printable areas/heights (pin extruder_printable_area /
  // extruder_printable_height): area outlines + height tint in the prepare
  // viewport. Forwarded to PrepareSceneData each synchronize (guarded).
  Q_PROPERTY(QVariantList bedExtruderAreas READ bedExtruderAreas WRITE setBedExtruderAreas)
  Q_PROPERTY(QVariantList bedExtruderHeights READ bedExtruderHeights WRITE setBedExtruderHeights)
  // IDEX/IQEX parallel zones (multi-nozzle batch B): bed-local mm rects with
  // kind tags from EditorViewModel::refreshImexParallelZones (Slic3r engine
  // computation) + the imex_viz_theme palette key. Forwarded to
  // PrepareSceneData::setImexParallelZones each synchronize (guarded).
  Q_PROPERTY(QVariantList imexParallelZones READ imexParallelZones WRITE setImexParallelZones)
  Q_PROPERTY(QString imexVizTheme READ imexVizTheme WRITE setImexVizTheme)
  // v2.5.3 collision volumes (B2): resolved prism payload from
  // EditorViewModel::collisionVolumes — forwarded to
  // PrepareSceneData::setCollisionVolumes each synchronize (diff-guarded);
  // an empty list (no collision volumes configured) renders nothing.
  Q_PROPERTY(QVariantList collisionVolumes READ collisionVolumes WRITE setCollisionVolumes)
  // ── B5-B (v2.5.3 texture displacement): preview-surface light channel ──
  // The displaced preview MESH travels the C++ TexturePreviewBus
  // (TexturePreviewRenderData.h); only these small knobs cross QML. The
  // sync forwards them into PrepareSceneData + pulls the bus each frame.
  Q_PROPERTY(int texturePreviewMode READ texturePreviewMode WRITE setTexturePreviewMode)
  Q_PROPERTY(QVariantList texturePreviewUniforms READ texturePreviewUniforms WRITE setTexturePreviewUniforms)
  Q_PROPERTY(int texturePreviewObject READ texturePreviewObject WRITE setTexturePreviewObject)
  Q_PROPERTY(int texturePreviewVolume READ texturePreviewVolume WRITE setTexturePreviewVolume)
  // B5-B: the live camera world->clip matrix (the flip-compensated product
  // uploadCameraUniform writes into the UBO), mirrored for the projector
  // overlay's capture math. 16 floats (row-major) — light values.
  Q_PROPERTY(QVariantList viewProjectionMatrix READ viewProjectionMatrix WRITE setViewProjectionMatrix NOTIFY viewProjectionMatrixChanged)
  // v5.16 (BEDTYPE-TEX): BBL-only bed-type texture gates + assets + the
  // current plate's bed type index (Slic3r BedType).
  Q_PROPERTY(bool bedTypeTexturesActive READ bedTypeTexturesActive WRITE setBedTypeTexturesActive)
  Q_PROPERTY(bool bedCaliLinesActive READ bedCaliLinesActive WRITE setBedCaliLinesActive)
  Q_PROPERTY(QString bedTypeImagesDir READ bedTypeImagesDir WRITE setBedTypeImagesDir)
  Q_PROPERTY(int currentPlateBedType READ currentPlateBedType WRITE setCurrentPlateBedType)
  Q_PROPERTY(int currentPlateIndex READ currentPlateIndex WRITE setCurrentPlateIndex)
  Q_PROPERTY(int currentPlatePrintIndex READ currentPlatePrintIndex WRITE setCurrentPlatePrintIndex)
  Q_PROPERTY(int plateCount READ plateCount WRITE setPlateCount)
  Q_PROPERTY(QVariantList activePlateObjectIndices READ activePlateObjectIndices WRITE setActivePlateObjectIndices)
  Q_PROPERTY(QVariantList meshBatchSourceObjectIndices READ meshBatchSourceObjectIndices WRITE setMeshBatchSourceObjectIndices)
  Q_PROPERTY(QVariantList meshBatchVolumeIndices READ meshBatchVolumeIndices WRITE setMeshBatchVolumeIndices)
  Q_PROPERTY(QVariantList meshBatchInstanceIndices READ meshBatchInstanceIndices WRITE setMeshBatchInstanceIndices)
  // P15.1/15.2 (COLOR): per-batch render-channel metadata (volume type,
  // extruder id, printable flag) paralleling meshBatchSourceObjectIndices.
  Q_PROPERTY(QVariantList meshBatchVolumeTypes READ meshBatchVolumeTypes WRITE setMeshBatchVolumeTypes)
  Q_PROPERTY(QVariantList meshBatchExtruderIds READ meshBatchExtruderIds WRITE setMeshBatchExtruderIds)
  Q_PROPERTY(QVariantList meshBatchPrintableFlags READ meshBatchPrintableFlags WRITE setMeshBatchPrintableFlags)
  // S3 (2026-10-14): per-batch instance->world transform channel -- one
  // QMatrix4x4 variant per mesh blob batch, bound from editorVm.
  // meshBatchInstanceTransforms. The setter content-compares (protocol 2:
  // 16 floats per batch is cheaper than any re-mirror it guards) and bumps
  // m_instanceTransformGeneration, so the renderer re-composes changed
  // batches and the picking scene rebuilds WITHOUT a mesh-generation bump
  // (the decomposed blob is byte-stable under transform edits). Inert on
  // legacy world-baked blobs (PrepareSceneData ignores the channel there).
  Q_PROPERTY(QVariantList meshBatchInstanceTransforms READ meshBatchInstanceTransforms WRITE setMeshBatchInstanceTransforms)
  Q_PROPERTY(bool layerEditingInputActive READ layerEditingInputActive WRITE setLayerEditingInputActive)
  Q_PROPERTY(bool contextToolInputCaptured READ contextToolInputCaptured WRITE setContextToolInputCaptured)
  // Phase 138 (ASM-01): per-source-object assemble offset (GL X,Y,Z), one entry
  // per source object index (matches meshBatchSourceObjectIndices ordering).
  // Bound from editorVm.assembleOffsets in AssemblePage.qml. The renderer applies
  // it as a per-object translation on the CanvasAssembleView path in
  // buildModelVertices (alongside the explosion offset). Prepare/Preview unaffected.
  Q_PROPERTY(QVariantList assembleOffsets READ assembleOffsets WRITE setAssembleOffsets)
  // Phase 141 (DEBT-04): per-source-object assemble rotation (Euler XYZ, radians)
  // and scale (XYZ), parallel to assembleOffsets. The renderer composes the full
  // transform (translate * rotate * scale) in buildModelVertices so Rotate/Scale
  // gizmo drags reflect in the live CanvasAssembleView render (v4.8 tech debt).
  Q_PROPERTY(QVariantList assembleRotations READ assembleRotations WRITE setAssembleRotations)
  Q_PROPERTY(QVariantList assembleScales READ assembleScales WRITE setAssembleScales)
  // 5.2 batch 3: the assemble-canvas hidden volume set from
  // editorVm.assembleHiddenVolumeKeys (compact [sourceObjectIndex,
  // volumeIndex] pairs). Render-only: the assemble pass dims hidden batches
  // with the upstream MODEL_HIDDEN_COL tint (GLCanvas3D.cpp:3107-3117 /
  // 3DScene.cpp:199); Prepare/Preview ignore the list entirely.
  Q_PROPERTY(QVariantList assembleHiddenVolumeKeys READ assembleHiddenVolumeKeys
             WRITE setAssembleHiddenVolumeKeys)
  Q_PROPERTY(int selectedSourceObjectIndex READ selectedSourceObjectIndex WRITE setSelectedSourceObjectIndex)
  // PER-INSTANCE-SEL: instance row of the selected object the viewport
  // highlight + gizmo pivot scope to (-1 = object level). Bound from
  // editorVm.selectedInstanceIndex (PrepareViewportBridge); a change re-arms
  // the instanced-frame + highlight uploads so a stationary camera still
  // repaints the new scope.
  Q_PROPERTY(int selectedInstanceIndex READ selectedInstanceIndex WRITE setSelectedInstanceIndex)
  // P15.11 (MULTICENTER): ALL selected source object indices (upstream
  // Selection::get_bounding_box() unions every selected volume's bounds). The
  // renderer unions the AABBs of every listed index for the gizmo pivot, the
  // white selection-center sphere, and the corner-tick highlight box. The
  // single-index property above is kept for back-compat (picking still writes
  // it); the setter calls update() like its single-index twin.
  Q_PROPERTY(QVariantList selectedSourceObjectIndices READ selectedSourceObjectIndices WRITE setSelectedSourceObjectIndices)
  Q_PROPERTY(int hoveredSourceObjectIndex READ hoveredSourceObjectIndex WRITE setHoveredSourceObjectIndex)
  // SEL-MODIFIERS-RECT: rubber-band rectangle overlay state, in item-local
  // pixels (top-left origin). The viewport computes the drag rect; the QML
  // overlay only draws it (upstream GLSelectionRectangle::render,
  // GLSelectionRectangle.cpp:57-121). SoftwareViewport carries the same pair
  // as inert properties so both QML paths bind identically.
  Q_PROPERTY(QRectF selectionRubberBand READ selectionRubberBand NOTIFY selectionRubberBandChanged)
  Q_PROPERTY(bool selectionRubberBandActive READ selectionRubberBandActive NOTIFY selectionRubberBandChanged)
  // Phase 92 (ASMMEASURE-02): the two selected source-object indices the
  // Assembly measurement overlay annotates (volume A and volume B). Default -1
  // = not set. The setter calls update() so the renderer re-renders the
  // overlay on selection change. Bound from the viewmodel's first-two selected
  // indices in AssemblePage.qml (task 92-01-07).
  Q_PROPERTY(int assemblyMeasureSelectedA READ assemblyMeasureSelectedA WRITE setAssemblyMeasureSelectedA NOTIFY assemblyMeasureSelectionChanged)
  Q_PROPERTY(int assemblyMeasureSelectedB READ assemblyMeasureSelectedB WRITE setAssemblyMeasureSelectedB NOTIFY assemblyMeasureSelectionChanged)
  Q_PROPERTY(bool showWipeTower READ showWipeTower WRITE setShowWipeTower)
  Q_PROPERTY(float wipeTowerWidth READ wipeTowerWidth WRITE setWipeTowerWidth)
  Q_PROPERTY(float wipeTowerDepth READ wipeTowerDepth WRITE setWipeTowerDepth)
  Q_PROPERTY(float wipeTowerHeight READ wipeTowerHeight WRITE setWipeTowerHeight)
  Q_PROPERTY(float wipeTowerX READ wipeTowerX WRITE setWipeTowerX)
  Q_PROPERTY(float wipeTowerZ READ wipeTowerZ WRITE setWipeTowerZ)
  // Phase 109 (WTMESH-05): Option B real-mesh Q_PROPERTYs. hasRealMesh gates
  // the renderer branch (true -> buildWipeTowerMeshVertices, false -> Option A
  // buildWipeTowerVertices). meshVertices carries the flattened XYZ triples
  // (libslic3r world frame) as a QVariantList so it crosses the QML boundary
  // cleanly (mirrors the autoFilamentMaps QVariantList pattern). The setter
  // converts back to std::vector<float> for the renderer's synchronize() pull.
  Q_PROPERTY(bool wipeTowerHasRealMesh READ wipeTowerHasRealMesh WRITE setWipeTowerHasRealMesh)
  Q_PROPERTY(QVariantList wipeTowerMeshVertices READ wipeTowerMeshVertices WRITE setWipeTowerMeshVertices)
  Q_PROPERTY(float markerX READ markerX WRITE setMarkerX)
  Q_PROPERTY(float markerY READ markerY WRITE setMarkerY)
  Q_PROPERTY(float markerZ READ markerZ WRITE setMarkerZ)
  Q_PROPERTY(bool showMarker READ showMarker WRITE setShowMarker)
  /// Batch 3A ghost-shell visibility (preview options toggle; upstream
  /// GCodeViewer::Shells visible flag surfaced for the preview options panel).
  Q_PROPERTY(bool showShells READ showShells WRITE setShowShells)
  Q_PROPERTY(bool conflictActive READ conflictActive WRITE setConflictActive)
  Q_PROPERTY(float conflictHeightMm READ conflictHeightMm WRITE setConflictHeightMm)
  Q_PROPERTY(int gizmoMode READ gizmoMode WRITE setGizmoMode NOTIFY gizmoModeChanged)
  /// Monotonic scene-content generation (bumped by every scene-affecting
  /// setter); read by the opt-in preview first-frame diagnostic to
  /// associate a presented toolpath frame with the armed data generation.
  Q_PROPERTY(qint64 sceneGeneration READ sceneGeneration)
  Q_PROPERTY(QString sidebarField READ sidebarField WRITE setSidebarField NOTIFY sidebarFieldChanged)
  Q_PROPERTY(bool uniformScale READ uniformScale WRITE setUniformScale NOTIFY uniformScaleChanged)
  // P15.11 (SIDEBAR-LOCAL-AXES): local-axis orientation for the sidebar
  // transform hint arrows (Selection.cpp:2661-2760 orient the arrow matrix by
  // the selected object's rotation instead of the world axes). Bound from
  // editorVm.selectedHintLocalRotation; {0, 0, 0} = world axes.
  Q_PROPERTY(QVariantList hintLocalRotation READ hintLocalRotation WRITE setHintLocalRotation NOTIFY hintLocalRotationChanged)
  Q_PROPERTY(int coordinatesType READ coordinatesType WRITE setCoordinatesType NOTIFY coordinatesTypeChanged)
  Q_PROPERTY(bool wireframeMode READ wireframeMode WRITE setWireframeMode NOTIFY wireframeModeChanged)
  Q_PROPERTY(int gcodeViewMode READ gcodeViewMode WRITE setGcodeViewMode NOTIFY gcodeViewModeChanged)
  Q_PROPERTY(QVariantList roleVisibility READ roleVisibility WRITE setRoleVisibility NOTIFY roleVisibilityChanged)
  Q_PROPERTY(int cutAxis READ cutAxis WRITE setCutAxis)
  Q_PROPERTY(float cutPosition READ cutPosition WRITE setCutPosition)
  // 5.2 batch B6: the unified cut panel mode (0=planar, 1=T&G). The contour
  // right-click gesture is a planar-mode-only affordance (upstream
  // GLGizmoCut.cpp:438-446 gates on CutMode::cutPlanar).
  Q_PROPERTY(int cutMode READ cutMode WRITE setCutMode)
  // Phase 240 (GIZ-04): interactive cut-plane tilt (upstream GLGizmoCut3D
  // rotation grabbers). The renderer rotates the plane quad around its
  // on-axis center point by these Euler XYZ degrees.
  Q_PROPERTY(float cutRotationX READ cutRotationX WRITE setCutRotationX)
  Q_PROPERTY(float cutRotationY READ cutRotationY WRITE setCutRotationY)
  Q_PROPERTY(float cutRotationZ READ cutRotationZ WRITE setCutRotationZ)
  // Phase 240 (GIZ-05): in-scene measure overlay line stream (see
  // EditorViewModel::measureOverlayData for the wire format). Rendered with
  // the shared line pipeline while gizmoMode == GizmoMeasure.
  Q_PROPERTY(QByteArray measureOverlayData READ measureOverlayData WRITE setMeasureOverlayData)
  // Phase 240 (GIZ-03): hovered-facet highlight stream for the flatten
  // gizmo (see EditorViewModel::flattenHoverData for the wire format).
  // Rendered with the translucent fill pipeline while gizmoMode ==
  // GizmoFlatten.
  Q_PROPERTY(QByteArray flattenHoverData READ flattenHoverData WRITE setFlattenHoverData)
  Q_PROPERTY(QString lastThumbnailData READ lastThumbnailData NOTIFY thumbnailCaptured)
  // Phase 121 (PAINT-02/OV-02): reverse-channel Q_PROPERTY. The ViewModel
  // flattens the selected object's painted facets into a world-transformed byte
  // stream (see EditorViewModel::paintOverlayData); the renderer uploads it to
  // m_paintOverlayBuffer via uploadPaintOverlayBuffer and renders it after the
  // model mesh (reuse mesh pipeline -- GizmoVertex + m_fillPipeline). The
  // setter calls update() so a paintDataChanged -> QML binding -> setter ->
  // synchronize() -> uploadPaintOverlayBuffer loop closes on every paint stroke.
  Q_PROPERTY(QByteArray paintOverlayData READ paintOverlayData WRITE setPaintOverlayData)
  // Phase HOLLOW: drain-hole marker vertex byte stream (flattened by
  // EditorViewModel::hollowMarkerData). Same Q_PROPERTY-as-byte-pipe pattern
  // as paintOverlayData: QML binds viewport3d.hollowMarkerData to
  // editorVm.hollowMarkerData, the setter stashes it, and synchronize() hands
  // it to the renderer for upload.
  Q_PROPERTY(QByteArray hollowMarkerData READ hollowMarkerData WRITE setHollowMarkerData)
  // AU-3: brim-ear point marker stream (same packed format as hollow).
  Q_PROPERTY(QByteArray brimEarsMarkerData READ brimEarsMarkerData WRITE setBrimEarsMarkerData)
  Q_PROPERTY(QVariantList variableLayerHeightOverlayData READ variableLayerHeightOverlayData WRITE setVariableLayerHeightOverlayData)
  Q_PROPERTY(bool brimRightClickHandled READ brimRightClickHandled WRITE setBrimRightClickHandled)
  // v5.13: connector-pin marker byte stream (same format as hollowMarkerData;
  // EditorViewModel::advancedCutMarkerData producer).
  Q_PROPERTY(QByteArray advancedCutMarkerData READ advancedCutMarkerData WRITE setAdvancedCutMarkerData)
  // 5.2 batch B6: contour part overlay byte stream (same packed format;
  // EditorViewModel::cutContourOverlayData producer, scene-frame triangle
  // soup colored by part side). Rendered with the translucent fill pipeline
  // while gizmoMode == GizmoCut.
  Q_PROPERTY(QByteArray cutContourOverlayData READ cutContourOverlayData WRITE setCutContourOverlayData)
  // 5.2 batch B6: synchronous right-click handshake (the brimEar pattern).
  // The press emits cutContourRightClickRequested; the QML bridge routes it
  // to EditorViewModel::toggleCutContourByRay and writes the result back so
  // a consumed click (part toggled) suppresses the context menu (upstream
  // GLGizmoCut.cpp:438-446 consumes the RightDown).
  Q_PROPERTY(bool cutContourRightClickHandled READ cutContourRightClickHandled WRITE setCutContourRightClickHandled)
  // Cut connector editing toggle (EditorViewModel::advCutConnectors): while
  // set, a left click in GizmoCut places a connector pin on the cut plane
  // instead of grabbing the plane handles (mutual exclusion, upstream
  // m_connectors_editing).
  Q_PROPERTY(bool cutConnectorEditing READ cutConnectorEditing WRITE setCutConnectorEditing NOTIFY cutConnectorEditingChanged)
  // 5.2 batch B4: world-space pin base positions (pin order) for the
  // pin-proximity hit test + rectangle selection (no NOTIFY -- the marker
  // blob refresh re-renders; picks read the list on demand).
  Q_PROPERTY(QVariantList advancedCutConnectorPositions READ advancedCutConnectorPositions WRITE setAdvancedCutConnectorPositions)
  // Phase 121 (PAINT-03/OV-02/OV-05): brush params. emitPaintPickIfActive
  // forwards these to the ViewModel instead of the Phase 120 hardcoded
  // defaults (2.0/1/1). brushRadius is the world-space sphere/circle radius
  // (mm), brushCursorType mirrors PaintCursorType (0=Circle, 1=Sphere),
  // paintState is the EnforcerBlockerType int (1=Enforcer, 2=Blocker,
  // 3..16=ExtruderN). brushMouseScreenX/Y feed the sphere-cursor position
  // (rendered by renderBrushCursor), and brushButtonState drives its color
  // (0=hover black, 1=left blue, 2=right red).
  Q_PROPERTY(float brushRadius READ brushRadius WRITE setBrushRadius)
  Q_PROPERTY(int brushCursorType READ brushCursorType WRITE setBrushCursorType)
  Q_PROPERTY(int paintState READ paintState WRITE setPaintState)
  // Phase 240 (GIZ-02): smart-fill params. paintToolType mirrors
  // EditorViewModel::supportPaintToolType (0=Brush, 1=BucketFill,
  // 2=SmartFill, 3=GapFill); smartFillAngle is the seed-fill angle
  // threshold (deg); paintOnOverhangsOnly + paintOverhangAngle drive the
  // overhang filter (upstream m_paint_on_overhangs_only +
  // m_highlight_by_angle_threshold_deg). emitPaintPickIfActive forwards
  // these so the ViewModel picks the brush vs smart-fill path.
  Q_PROPERTY(int paintToolType READ paintToolType WRITE setPaintToolType)
  Q_PROPERTY(float smartFillAngle READ smartFillAngle WRITE setSmartFillAngle)
  // PAINT-MMU-TOOLS: the MMU gizmo's own tool chip mirroring
  // EditorViewModel::mmuPaintTool (0=Brush, 1=BucketFill, 3=GapFill,
  // 4=HeightRange; upstream GLGizmoMmuSegmentation m_current_tool -- each
  // painter gizmo instance keeps its own tool). emitPaintPickIfActive routes
  // MMU picks by it BEFORE the shared paintToolType channel.
  Q_PROPERTY(int mmuPaintTool READ mmuPaintTool WRITE setMmuPaintTool)
  // PAINT-MMU-TOOLS: bucket-fill edge detection mirroring
  // EditorViewModel::mmuBucketEdgeDetection (upstream
  // m_detect_geometry_edge, GLGizmoMmuSegmentation.cpp:623-637). Checked =
  // the bucket fill stops at facet edges steeper than smartFillAngle;
  // unchecked = angle -1 (no edge detection).
  Q_PROPERTY(bool mmuBucketEdgeDetection READ mmuBucketEdgeDetection WRITE setMmuBucketEdgeDetection)
  // PAINT-MMU-TOOLS: height-range band span (mm) mirroring
  // EditorViewModel::paintHeightRange (upstream m_cursor_height, 0.1..8 step
  // 0.2, GLGizmoPainterBase.hpp:242-245). Ctrl+wheel on the height-range
  // tool steps it and reports via heightRangeTuned so QML can write the
  // value back into the ViewModel (same opaque-forward bridge as gapArea).
  Q_PROPERTY(double brushHeightRange READ brushHeightRange WRITE setBrushHeightRange)
  // PAINT-GAPFILL-PORT: gap-fill area threshold (mm2) mirroring
  // EditorViewModel::supportPaintGapArea (upstream TriangleSelectorPatch::
  // gap_area, 0..5 step 0.2, GLGizmoPainterBase.hpp:117-119). Ctrl+wheel on
  // the gap-fill tool steps it and reports via gapAreaTuned so QML can write
  // the value back into the ViewModel (same opaque-forward bridge as the
  // pick signals).
  Q_PROPERTY(float gapArea READ gapArea WRITE setGapArea)
  // PAINT-ALT-WHEEL-CLIP: cross-section (clipping) plane ratio mirroring
  // EditorViewModel::paintClippingPosition (upstream ObjectClipper
  // m_clp_ratio, 0..1, 0 = off, GLGizmoPainterBase.cpp:632-641). Alt+wheel
  // with a paint gizmo active steps it and reports via paintClippingTuned so
  // QML can write the value back into the ViewModel (same opaque-forward
  // bridge as gapArea).
  Q_PROPERTY(double paintClippingPosition READ paintClippingPosition WRITE setPaintClippingPosition)
  // PAINT-ALT-WHEEL-CLIP: active instance anchor published by EditorViewModel
  // (xyz = origin in GL world with plate shift, w = model-part radius). Bound
  // once in QML; the renderer/hover/paint paths consume this single value.
  Q_PROPERTY(int activePaintInstanceIndex READ activePaintInstanceIndex WRITE setActivePaintInstanceIndex)
  Q_PROPERTY(QVector4D paintClipAnchor READ paintClipAnchor WRITE setPaintClipAnchor)
  Q_PROPERTY(bool paintOnOverhangsOnly READ paintOnOverhangsOnly WRITE setPaintOnOverhangsOnly)
  Q_PROPERTY(float paintOverhangAngle READ paintOverhangAngle WRITE setPaintOverhangAngle)
  // P11.B2.3 (upstream GLGizmoPainterBase m_vertical_only/m_horizontal_only,
  // GLGizmoPainterBase.cpp:738-742): brush-drag axis lock. 0=off, 1=Vertical
  // (drag strokes stay on the press column, screen X clamped), 2=Horizontal
  // (press row, screen Y clamped). The single int keeps the two options
  // mutually exclusive like the upstream MMU checkbox pair.
  Q_PROPERTY(int paintLockAxis READ paintLockAxis WRITE setPaintLockAxis)
  Q_PROPERTY(float brushMouseScreenX READ brushMouseScreenX WRITE setBrushMouseScreenX)
  Q_PROPERTY(float brushMouseScreenY READ brushMouseScreenY WRITE setBrushMouseScreenY)
  Q_PROPERTY(int brushButtonState READ brushButtonState WRITE setBrushButtonState)
  // Phase 121 (PAINT-02/OV-04): MMU per-extruder filament colors as hex
  // strings (mirrors EditorViewModel.extrudersColors). The renderer maps
  // ExtruderN -> colors[N-1] for the MMU overlay coloring.
  Q_PROPERTY(QVariantList extrudersColors READ extrudersColors WRITE setExtrudersColors)
  // v5.12 gap-closure: camera preferences (bound from settingsVm in QML).
  // Consumed by wheelEvent (reverseZoom/zoomToMouse) and mousePressEvent
  // Touchpad mode uses modifier-only movement. Free camera allows roll.
  Q_PROPERTY(bool reverseZoom READ reverseZoom WRITE setReverseZoom)
  Q_PROPERTY(bool zoomToMouse READ zoomToMouse WRITE setZoomToMouse)
  Q_PROPERTY(bool freeCamera READ freeCamera WRITE setFreeCamera)
  Q_PROPERTY(double cameraOrbitMultiplier READ cameraOrbitMultiplier WRITE setCameraOrbitMultiplier)
  Q_PROPERTY(int leftMouseDragAction READ leftMouseDragAction WRITE setLeftMouseDragAction)
  Q_PROPERTY(int middleMouseDragAction READ middleMouseDragAction WRITE setMiddleMouseDragAction)
  Q_PROPERTY(int rightMouseDragAction READ rightMouseDragAction WRITE setRightMouseDragAction)
  Q_PROPERTY(int cameraNavStyle READ cameraNavStyle WRITE setCameraNavStyle)
  // v5.16 (NAVIGATOR): upstream show_3d_navigator (app_config, default true,
  // AppConfig.cpp:200). Enables the bottom-left 3D navigator cube
  // (GLCanvas3D::_render_3d_navigator + ImGuizmo::ViewManipulate).
  Q_PROPERTY(bool navigatorEnabled READ navigatorEnabled WRITE setNavigatorEnabled NOTIFY navigatorEnabledChanged)
  // v5.16 (NAVIGATOR): lifts the cube above bottom overlays (the prepare
  // plate bar). Upstream anchors to the bare canvas corner
  // (GLCanvas3D.cpp:5721-5722) and instead reserves space for other toolbars
  // (:7849-7857); the Qt6 plate bar overlays the viewport bottom, so the cube
  // stacks above it with the same 128+5 reserve.
  Q_PROPERTY(int navigatorBottomOffset READ navigatorBottomOffset WRITE setNavigatorBottomOffset NOTIFY navigatorLabelsChanged)
  // v5.16 (NAVIGATOR): label overlay anchors for the navigator cube -- three
  // axis labels at 1.3x the axis directions plus the hovered-face label
  // (ImGuizmo.cpp:3037 / :2942). Entries carry kind ("axis"/"face"), text,
  // and item-pixel x/y; text stays untranslated ids so QML owns qsTr().
  Q_PROPERTY(QVariantList navigatorLabels READ navigatorLabels NOTIFY navigatorLabelsChanged)
  // Label count only: lets QML Repeaters key their delegate objects on the
  // (rarely-changing) count instead of rebinding the full QVariantList every
  // frame — rebinding at orbit frequency tears the delegate model down at
  // 60 Hz and crashed QQuickRepeater::disconnectModel on Qt 6.12.
  Q_PROPERTY(int navigatorLabelCount READ navigatorLabelCount NOTIFY navigatorLabelsChanged)
  // ── PLATEICONS-GL (2026-10-10): bed-surface plate icons ──────────────────
  // The per-plate icon column (delete/orient/arrange/lock/settings/
  // move-front), the rename pencil, the index badge, and the plate-name
  // text are rendered IN the 3D scene as ground-pinned quads (upstream
  // PartPlate::render_icons, PartPlate.cpp:1128-1230), so they move with
  // the plate, deform with the camera perspective, and are occluded by
  // objects. QML feeds the per-plate display states; the viewport builds
  // the icon atlas + quad batch and owns picking.
  // Entries: {locked: bool, custom: bool, name: string} per plate.
  Q_PROPERTY(QVariantList plateIconStates READ plateIconStates WRITE setPlateIconStates NOTIFY plateIconStatesChanged)
  // S6: theme input for the GL surfaces this item rasterizes (plate icon
  // atlas picks the upstream dark/light SVG variant; plate name/badge pen
  // color comes from ThemeTokens). Reads/writes the process-wide ThemeState;
  // every instance re-rasters its atlas when the flag flips, so pages need
  // no per-page binding to stay in sync -- the merged chain's single
  // dispatch point (BackendContext::applyTheme) pushes to all instances
  // through ThemeState::darkChanged.
  Q_PROPERTY(bool darkTheme READ darkTheme WRITE setDarkTheme NOTIFY darkThemeChanged)
  // Hover payload for the QML tooltip: {plate, icon, x, y} in item pixels
  // (upstream show_tooltip, PartPlate.cpp:1141). Empty when not hovering.
  Q_PROPERTY(QVariantMap plateIconHover READ plateIconHover NOTIFY plateIconHoverChanged)
  // Phase 237 (VIEW-01): projection toggle for the upstream View-menu radio
  // pair "Use Perspective View" / "Use Orthogonal View"
  // (MainFrame.cpp:2604-2620, app_config use_perspective_camera). The setter
  // calls update() so the next render rebuilds the projection.
  Q_PROPERTY(bool cameraInteracting READ cameraInteracting NOTIFY cameraInteractingChanged)
  Q_PROPERTY(bool orthographicCamera READ orthographicCamera WRITE setOrthographicCamera NOTIFY cameraProjectionChanged)
  Q_PROPERTY(QRectF previewCameraFrame READ previewCameraFrame WRITE setPreviewCameraFrame NOTIFY previewCameraFrameChanged)
  // View-menu selection outline gate. The renderer owns the actual outline
  // pass; this property carries the preference across the QML/RHI boundary.
  Q_PROPERTY(bool showSelectedOutline READ showSelectedOutline WRITE setShowSelectedOutline NOTIFY showSelectedOutlineChanged)

public:
  // Mirrors upstream ECanvasType { CanvasView3D=0, CanvasPreview=1,
  // CanvasAssembleView=2 } (GLCanvas3D.hpp:509-513). Phase 90 adds the third
  // canvas host so AssembleView reuses the default RHI/D3D11 mesh-render path.
  // S2: the numeric values are the single source; PrepareSceneData's canvas
  // routing constants mirror them and the equality is locked below.
  enum CanvasType
  {
    CanvasView3D = 0,
    CanvasPreview = 1,
    CanvasAssembleView = 2
  };
  Q_ENUM(CanvasType)
  static_assert(int(CanvasView3D) == PrepareSceneData::kCanvasView3D
                    && int(CanvasPreview) == PrepareSceneData::kCanvasPreview
                    && int(CanvasAssembleView) == PrepareSceneData::kCanvasAssembleView,
                "RhiViewport::CanvasType must mirror the PrepareSceneData canvas routing constants");

  enum GizmoMode {
    GizmoMove = 0,
    GizmoRotate = 1,
    GizmoScale = 2,
    GizmoMeasure = 3,
    GizmoFlatten = 4,
    GizmoCut = 5,
    GizmoSupportPaint = 6,
    GizmoSeamPaint = 7,
    GizmoHollow = 8,
    GizmoSimplify = 9,
    GizmoMmuSegmentation = 10,
    GizmoDrill = 11,
    GizmoEmboss = 12,
    GizmoMeshBoolean = 13,
    // Retired Qt6-only advanced-cut mode kept as a NUMERIC PLACEHOLDER: the
    // following enum values (15..) are published to QML and must never shift.
    // Nothing activates this mode any more; the connector-pin half moved into
    // GizmoCut (upstream GLGizmoCut3D connectors).
    GizmoRetiredAdvancedCut = 14,
    GizmoFaceDetector = 15,
    GizmoText = 16,
    GizmoSVG = 17,
    GizmoSlaSupports = 18,
    // Phase 92 (ASMMEASURE-01): Assembly measurement gizmo (Ctrl+Y,
    // GLGizmoAssembly / ONLY_ASSEMBLY). Distinct from GizmoMeasure (Prepare,
    // Ctrl+U) — mirrors upstream GLGizmoAssembly being a separate class from
    // GLGizmoMeasure (GLGizmoAssembly.hpp:9). The AssembleView mask returns
    // (1 << 19); the renderer gates the overlay on m_gizmoMode == 19.
    GizmoAssemblyMeasure = 19,
    // P3 (dev plan 2026-10-10 §6): FuzzySkin gizmo — upstream
    // EType::FuzzySkin (GLGizmosManager.hpp:82, GLGizmoFuzzySkin). The Qt
    // port carries the per-object fuzzy_skin config channel (EditorViewModel
    // fuzzySkin* API) + the GLToolbars registration; the facet-painting half
    // (TriangleSelector -> fuzzy_skin_facets, GLGizmoFuzzySkin.cpp:367-413)
    // is not ported, so this mode renders no brush/facet overlay — there is
    // no paint cursor to draw and no facets to show. Activation =
    // single-object selection like the upstream painter family
    // (GLGizmoPainterBase.cpp:1098-1102 is_single_full_instance).
    GizmoFuzzySkin = 20,
    // AU-3: Brim ears gizmo (upstream GLGizmoBrimEars, EType::BrimEars).
    // Click places/selects ear points; markers render via the translucent
    // fill pipeline gated on this mode (mirrors GizmoHollow plumbing).
    GizmoBrimEars = 21,
    // B5-B (v2.5.3 texture displacement): the texture-displacement workspace
    // (upstream GLGizmoTextureDisplacement, EType::TextureDisplacement).
    // Activation routes activePaintKind to 4 (PaintKind::TextureDisplacement)
    // so strokes paint the active layer slot, and opens the
    // PrepareTextureDisplacementPanel (layer stack + preview/bake controls).
    GizmoTextureDisplacement = 22,
    // Variable layer height tool (upstream GLGizmoSlaSupports-like layer
    // height editor / Plater layersediting). Interactive 2D curve + 3D band
    // overlay; no facet paint state.
    GizmoVariableLayerHeight = 23
  };
  Q_ENUM(GizmoMode)

  enum GCodeViewMode
  {
    GCodeFeature = 0,
    GCodeExtruder = 1,
    GCodeSpeed = 2,
    GCodeLayerHeight = 3,
    GCodePressure = 4,
    GCodePixel = 5
  };
  Q_ENUM(GCodeViewMode)

  // Q2 (PLATEICONS): QML-facing alias of the single-source icon ids
  // (PrepareSceneData::PlateIconId). Q_ENUM can only expose member enums, so
  // GLViewport re-exports the values as a pure conduit -- every initializer
  // IS the PrepareSceneData enumerator, never a literal, so the ids cannot
  // drift. PreparePage.qml switches on these names instead of magic 0-6.
  enum PlateIcon
  {
    PlateIconDelete = int(PrepareSceneData::PlateIconId::Delete),
    PlateIconOrient = int(PrepareSceneData::PlateIconId::Orient),
    PlateIconArrange = int(PrepareSceneData::PlateIconId::Arrange),
    PlateIconLock = int(PrepareSceneData::PlateIconId::Lock),
    PlateIconSettings = int(PrepareSceneData::PlateIconId::Settings),
    PlateIconMoveFront = int(PrepareSceneData::PlateIconId::MoveFront),
    PlateIconNameEdit = int(PrepareSceneData::PlateIconId::NameEdit),
  };
  Q_ENUM(PlateIcon)

  explicit RhiViewport(QQuickItem *parent = nullptr);

  QQuickRhiItemRenderer *createRenderer() override;

  int canvasType() const { return m_canvasType; }
  void setCanvasType(int value);
  // Phase 91 (ASMEXPLODE-01): explosion ratio mirroring upstream m_explosion_ratio
  // (GLCanvas3D.hpp:596). The setter triggers update() so synchronize()+render()
  // re-apply the per-volume offset on every change.
  float explosionRatio() const { return m_explosionRatio; }
  void setExplosionRatio(float value);

  QObject *renderStore() const;
  void setRenderStore(QObject *store);
  std::shared_ptr<const OWzx::SceneSnapshot> currentSceneSnapshot() const;
  std::shared_ptr<const OWzx::PreviewPayloadSnapshot> currentPreviewSnapshot() const;

  QByteArray sequentialClearanceOutline() const { return m_sequentialClearanceOutline; }
  QByteArray sequentialClearanceFill() const { return m_sequentialClearanceFill; }
  QByteArray sequentialHeightFill() const { return m_sequentialHeightFill; }
  bool sequentialClearanceActive() const { return m_sequentialClearanceActive; }
  bool sequentialClearancePreviewMode() const { return m_sequentialClearancePreviewMode; }
  void setSequentialClearanceActive(bool active);
  void setSequentialClearancePreviewMode(bool preview);
  void setSequentialClearanceOutline(const QByteArray &data);
  void setSequentialClearanceFill(const QByteArray &data);
  void setSequentialHeightFill(const QByteArray &data);

  int layerMin() const { return m_layerMin; }
  void setLayerMin(int value);
  int layerMax() const { return m_layerMax; }
  void setLayerMax(int value);
  int moveEnd() const { return m_moveEnd; }
  void setMoveEnd(int value);
  bool showTravelMoves() const { return m_showTravelMoves; }
  void setShowTravelMoves(bool value);
  bool showBed() const { return m_showBed; }
  void setShowBed(bool value);
  float bedWidth() const { return m_bedWidth; }
  void setBedWidth(float value);
  float bedDepth() const { return m_bedDepth; }
  void setBedDepth(float value);
  float bedOriginX() const { return m_bedOriginX; }
  void setBedOriginX(float value);
  float bedOriginY() const { return m_bedOriginY; }
  void setBedOriginY(float value);
  int bedShapeType() const { return m_bedShapeType; }
  void setBedShapeType(int value);
  float bedDiameter() const { return m_bedDiameter; }
  void setBedDiameter(float value);
  QUrl bedTextureUrl() const { return m_bedTextureUrl; }
  void setBedTextureUrl(const QUrl &value);
  QByteArray bedModelMeshData() const { return m_bedModelMeshData; }
  void setBedModelMeshData(const QByteArray &value);
  // PLATEICONS: raw size/top of the loaded bed model solid (same parse as
  // the renderer's model upload). The renderer CENTERS the solid on the
  // plate (offset = plateCenter - rawCenter, y -0.44), so the overlay quads
  // anchor at plateCenter ± halfSize to clear vendor frame overhangs (K1
  // Max sticks 15mm past the far print edge after centering).
  struct BedModelBounds
  {
    float topY = 0.0f;   // raw top; drawn top = topY - 0.44 (sit offset)
    float halfX = 0.0f;  // drawn extents: plateCenter ± half
    float halfZ = 0.0f;
    bool valid = false;
  };
  BedModelBounds bedModelBounds() const;
  QVariantList bedExcludeAreas() const { return m_bedExcludeAreas; }
  void setBedExcludeAreas(const QVariantList &value);
  float bedHeightToRod() const { return m_bedHeightToRod; }
  void setBedHeightToRod(float value);
  float bedHeightToLid() const { return m_bedHeightToLid; }
  void setBedHeightToLid(float value);
  bool bedHeightLimitActive() const { return m_bedHeightLimitActive; }
  void setBedHeightLimitActive(bool value);
  // Q9 (OUTOFBED): preset printable_height conduit (see the Q_PROPERTY note).
  float bedPrintableHeight() const { return m_bedPrintableHeight; }
  void setBedPrintableHeight(float value);
  QVariantList bedExtruderAreas() const { return m_bedExtruderAreas; }
  void setBedExtruderAreas(const QVariantList &value);
  QVariantList bedExtruderHeights() const { return m_bedExtruderHeights; }
  void setBedExtruderHeights(const QVariantList &value);
  // IDEX/IQEX parallel zones (multi-nozzle batch B) — plain value holders;
  // the renderer diff-checks them through the sync each frame.
  QVariantList imexParallelZones() const { return m_imexParallelZones; }
  void setImexParallelZones(const QVariantList &value);
  QString imexVizTheme() const { return m_imexVizTheme; }
  void setImexVizTheme(const QString &value);
  // v2.5.3 collision volumes (B2) — plain value holder; the renderer
  // diff-checks it through the sync each frame.
  QVariantList collisionVolumes() const { return m_collisionVolumes; }
  void setCollisionVolumes(const QVariantList &value);
  // B5-B preview-surface light channel (see the properties above).
  int texturePreviewMode() const { return m_texturePreviewMode; }
  void setTexturePreviewMode(int mode) { m_texturePreviewMode = mode; }
  const QVariantList &texturePreviewUniforms() const { return m_texturePreviewUniforms; }
  void setTexturePreviewUniforms(const QVariantList &value) { m_texturePreviewUniforms = value; }
  int texturePreviewObject() const { return m_texturePreviewObject; }
  void setTexturePreviewObject(int value) { m_texturePreviewObject = value; }
  int texturePreviewVolume() const { return m_texturePreviewVolume; }
  void setTexturePreviewVolume(int value) { m_texturePreviewVolume = value; }
  const QVariantList &viewProjectionMatrix() const { return m_viewProjectionMatrix; }
  void setViewProjectionMatrix(const QVariantList &value)
  {
    if (m_viewProjectionMatrix == value)
      return;
    m_viewProjectionMatrix = value;
    emit viewProjectionMatrixChanged();
  }
  bool bedTypeTexturesActive() const { return m_bedTypeTexturesActive; }
  void setBedTypeTexturesActive(bool value);
  bool bedCaliLinesActive() const { return m_bedCaliLinesActive; }
  void setBedCaliLinesActive(bool value);
  QString bedTypeImagesDir() const { return m_bedTypeImagesDir; }
  void setBedTypeImagesDir(const QString &value);
  int currentPlateBedType() const { return m_currentPlateBedType; }
  void setCurrentPlateBedType(int value);
  int currentPlateIndex() const { return m_currentPlateIndex; }
  void setCurrentPlateIndex(int value);
  int currentPlatePrintIndex() const { return m_currentPlatePrintIndex; }
  void setCurrentPlatePrintIndex(int value);
  int plateCount() const { return m_plateCount; }
  void setPlateCount(int value);
  QVariantList activePlateObjectIndices() const { return m_activePlateObjectIndices; }
  void setActivePlateObjectIndices(const QVariantList &value);
  QVariantList meshBatchSourceObjectIndices() const { return m_meshBatchSourceObjectIndices; }
  void setMeshBatchSourceObjectIndices(const QVariantList &value);
  QVariantList meshBatchVolumeIndices() const { return m_meshBatchVolumeIndices; }
  void setMeshBatchVolumeIndices(const QVariantList &value);
  QVariantList meshBatchInstanceIndices() const { return m_meshBatchInstanceIndices; }
  // P15.1/15.2 (COLOR): per-batch render-channel metadata.
  QVariantList meshBatchVolumeTypes() const { return m_meshBatchVolumeTypes; }
  QVariantList meshBatchExtruderIds() const { return m_meshBatchExtruderIds; }
  QVariantList meshBatchPrintableFlags() const { return m_meshBatchPrintableFlags; }
  // S3 (2026-10-14): per-batch instance->world transform channel (one
  // QMatrix4x4 variant per blob batch). The setter is the generation bump
  // point for transform-only edits.
  QVariantList meshBatchInstanceTransforms() const { return m_meshBatchInstanceTransforms; }
  void setMeshBatchInstanceTransforms(const QVariantList &value);
  void setMeshBatchInstanceIndices(const QVariantList &value);
  void setMeshBatchVolumeTypes(const QVariantList &value);
  void setMeshBatchExtruderIds(const QVariantList &value);
  void setMeshBatchPrintableFlags(const QVariantList &value);
  bool layerEditingInputActive() const { return m_layerEditingInputActive; }
  void setLayerEditingInputActive(bool value);
  bool contextToolInputCaptured() const { return m_contextToolInputCaptured; }
  void setContextToolInputCaptured(bool value);
  // Phase 138 (ASM-01): per-source-object assemble offset list (one QVector3D
  // per source object index, GL X,Y,Z).
  QVariantList assembleOffsets() const { return m_assembleOffsets; }
  void setAssembleOffsets(const QVariantList &value);
  // Phase 141 (DEBT-04): per-source-object assemble rotation/scale lists.
  QVariantList assembleRotations() const { return m_assembleRotations; }
  void setAssembleRotations(const QVariantList &value);
  QVariantList assembleScales() const { return m_assembleScales; }
  void setAssembleScales(const QVariantList &value);
  // 5.2 batch 3: hidden assemble volume keys (see the Q_PROPERTY above).
  QVariantList assembleHiddenVolumeKeys() const { return m_assembleHiddenVolumeKeys; }
  void setAssembleHiddenVolumeKeys(const QVariantList &value);
  // Pure parse of the compact [sourceObjectIndex, volumeIndex] key pairs
  // into the renderer's hidden set. Static so the sync contract is unit
  // testable without an RHI device (ViewportContextMenuTests).
  static QSet<QPair<int, int>> assembleHiddenPairsFromKeys(const QVariantList &keys);
  // Pure canvas gating for the hidden tint: true only on the assemble canvas
  // (Prepare/Preview are never tinted) for a hidden (sourceObjectIndex,
  // volumeIndex) batch.
  static bool assembleBatchShouldTint(const QSet<QPair<int, int>> &hiddenPairs,
                                      int canvasType, int sourceObjectIndex,
                                      int volumeIndex);
  int selectedSourceObjectIndex() const { return m_selectedSourceObjectIndex; }
  // PER-INSTANCE-SEL: instance row of the selected object (-1 = object level).
  int selectedInstanceIndex() const { return m_selectedInstanceIndex; }
  void setSelectedInstanceIndex(int value);
  void setSelectedSourceObjectIndex(int value);
  // P15.11 (MULTICENTER): full multi-selection list (see the Q_PROPERTY above).
  QVariantList selectedSourceObjectIndices() const { return m_selectedSourceObjectIndices; }
  void setSelectedSourceObjectIndices(const QVariantList &value);
  int hoveredSourceObjectIndex() const { return m_hoveredSourceObjectIndex; }
  void setHoveredSourceObjectIndex(int value);
  // SEL-MODIFIERS-RECT: rubber-band overlay getters (see the Q_PROPERTYs).
  QRectF selectionRubberBand() const { return m_selectionRubberBand; }
  bool selectionRubberBandActive() const { return m_selectionRubberBandActive; }
  // SEL-MODIFIERS-RECT: GLSelectionRectangle::contains projection primitive
  // (GLSelectionRectangle.cpp:33-49) applied to a world-space scene batch:
  // project the bounds corners into item-local screen pixels and return the
  // enclosing rect. Static + pure so the smoke tests can drive it with a
  // synthetic view-projection (no window, no scene graph).
  static QRectF projectBoundsToScreenRect(const PrepareSceneData::ModelBounds &bounds,
                                          const QMatrix4x4 &viewProjection,
                                          const QSizeF &viewportSize);
  // Upstream containment direction: the rubber-band rect contains part of the
  // projected geometry. The upstream picking pass selects a volume when any of
  // its rendered pixels falls inside the rectangle (GLCanvas3D.cpp:7019-7030);
  // the projected-bounds approximation keeps that partial-overlap semantics.
  static bool rectHitsProjectedBounds(const QRectF &rect, const QRectF &screenBounds);
  // Phase 92 (ASMMEASURE-02): Assembly measurement overlay selection indices.
  int assemblyMeasureSelectedA() const { return m_assemblyMeasureSelectedA; }
  void setAssemblyMeasureSelectedA(int value);
  int assemblyMeasureSelectedB() const { return m_assemblyMeasureSelectedB; }
  void setAssemblyMeasureSelectedB(int value);
  bool showWipeTower() const { return m_showWipeTower; }
  void setShowWipeTower(bool value);
  float wipeTowerWidth() const { return m_wipeTowerWidth; }
  void setWipeTowerWidth(float value);
  float wipeTowerDepth() const { return m_wipeTowerDepth; }
  void setWipeTowerDepth(float value);
  float wipeTowerHeight() const { return m_wipeTowerHeight; }
  void setWipeTowerHeight(float value);
  float wipeTowerX() const { return m_wipeTowerX; }
  void setWipeTowerX(float value);
  float wipeTowerZ() const { return m_wipeTowerZ; }
  void setWipeTowerZ(float value);
  // Phase 109 (WTMESH-05): Option B real-mesh getters/setters.
  bool wipeTowerHasRealMesh() const { return m_wipeTowerHasRealMesh; }
  void setWipeTowerHasRealMesh(bool value);
  QVariantList wipeTowerMeshVertices() const;
  void setWipeTowerMeshVertices(const QVariantList &value);
  float markerX() const { return m_markerX; }
  void setMarkerX(float value);
  float markerY() const { return m_markerY; }
  void setMarkerY(float value);
  float markerZ() const { return m_markerZ; }
  void setMarkerZ(float value);
  bool showMarker() const { return m_showMarker; }
  void setShowMarker(bool value);
  bool showShells() const { return m_showShells; }
  void setShowShells(bool value);
  bool conflictActive() const { return m_conflictActive; }
  void setConflictActive(bool value);
  float conflictHeightMm() const { return m_conflictHeightMm; }
  void setConflictHeightMm(float value);

  int gizmoMode() const { return m_gizmoMode; }
  qint64 sceneGeneration() const { return m_sceneGeneration; }
  void setGizmoMode(int value);
  QString sidebarField() const { return m_sidebarField; }
  void setSidebarField(const QString &value);
  bool uniformScale() const { return m_uniformScale; }
  void setUniformScale(bool value);
  // P15.11 (SIDEBAR-LOCAL-AXES): selected object's local-axis rotation for
  // the sidebar hint arrows, {rx, ry, rz} degrees in the slic3r frame (bound
  // from editorVm.selectedHintLocalRotation). The renderer converts to the
  // scene frame and premultiplies the hint vertices with it.
  QVariantList hintLocalRotation() const { return m_hintLocalRotation; }
  void setHintLocalRotation(const QVariantList &value);
  int coordinatesType() const { return m_coordinatesType; }
  void setCoordinatesType(int value);
  QQuaternion currentGizmoOrientation() const;

  // ── Batch 4B: gizmo handle hover (upstream Grabber hover_id) ────────────
  // Handle ids follow the GizmoGeometryOffsets convention: 0 = none,
  // 1..3 = +X/+Y/+Z, 4..6 = -X/-Y/-Z, 7..10 = uniform corner handles.
  // Updated by hoverMoveEvent's exact grabber-body hit test; the renderer
  // mirrors it into the shared CameraBlock gizmoFx uniform so the lit
  // grabber shader recolors the hovered handle without a buffer rebuild.
  int hoveredGizmoHandle() const { return m_hoveredGizmoHandle; }

  bool wireframeMode() const { return m_wireframeMode; }
  void setWireframeMode(bool value);

  int gcodeViewMode() const { return m_gcodeViewMode; }
  void setGcodeViewMode(int value);

  QVariantList roleVisibility() const { return m_roleVisibility; }
  void setRoleVisibility(const QVariantList &value);

  int cutAxis() const { return m_cutAxis; }
  void setCutAxis(int value);

  float cutPosition() const { return m_cutPosition; }
  void setCutPosition(float value);

  // Upstream plane flip (GLGizmoCut.cpp:2604): the shared cut-plane frame
  // inverts normal + v (local X half-turn), so the connector placement
  // normal follows the real cut exactly like the gizmo's m_clp_normal.
  Q_PROPERTY(bool cutPlaneFlipped READ cutPlaneFlipped WRITE setCutPlaneFlipped)
  bool cutPlaneFlipped() const { return m_cutPlaneFlipped; }
  void setCutPlaneFlipped(bool value);

  // 5.2 batch B6: unified cut panel mode (0=planar, 1=T&G) for the contour
  // right-click gate.
  int cutMode() const { return m_cutMode; }
  void setCutMode(int v) { m_cutMode = v; }

  // Phase 240 (GIZ-04): cut-plane rotation getters/setters.
  float cutRotationX() const { return m_cutRotationX; }
  void setCutRotationX(float v) { m_cutRotationX = v; updateCutPlane(); }
  float cutRotationY() const { return m_cutRotationY; }
  void setCutRotationY(float v) { m_cutRotationY = v; updateCutPlane(); }
  float cutRotationZ() const { return m_cutRotationZ; }
  void setCutRotationZ(float v) { m_cutRotationZ = v; updateCutPlane(); }

  // Phase 240 (GIZ-05): measure overlay byte-pipe getter/setter.
  QByteArray measureOverlayData() const { return m_measureOverlayData; }
  void setMeasureOverlayData(const QByteArray &data);

  // Phase 240 (GIZ-03): flatten hover highlight byte-pipe getter/setter.
  QByteArray flattenHoverData() const { return m_flattenHoverData; }
  void setFlattenHoverData(const QByteArray &data);

  QString lastThumbnailData() const { return m_lastThumbnailData; }

  // Phase 121 (PAINT-02/OV-02): paint overlay reverse-channel getter/setter.
  QByteArray paintOverlayData() const { return m_paintOverlayData; }
  void setPaintOverlayData(const QByteArray &data);
  QByteArray hollowMarkerData() const { return m_hollowMarkerData; }
  void setHollowMarkerData(const QByteArray &data);
  QByteArray brimEarsMarkerData() const { return m_brimEarsMarkerData; }
  void setBrimEarsMarkerData(const QByteArray &data);
  QVariantList variableLayerHeightOverlayData() const { return m_variableLayerHeightOverlayData; }
  void setVariableLayerHeightOverlayData(const QVariantList &data);
  bool brimRightClickHandled() const { return m_brimRightClickHandled; }
  void setBrimRightClickHandled(bool v) { m_brimRightClickHandled = v; }
  bool cutConnectorEditing() const { return m_cutConnectorEditing; }
  void setCutConnectorEditing(bool v)
  {
    if (m_cutConnectorEditing == v)
      return;
    m_cutConnectorEditing = v;
    emit cutConnectorEditingChanged();
  }
  QByteArray advancedCutMarkerData() const { return m_advancedCutMarkerData; }
  void setAdvancedCutMarkerData(const QByteArray &data);
  // 5.2 batch B6: contour part overlay byte-pipe getter/setter.
  QByteArray cutContourOverlayData() const { return m_cutContourOverlayData; }
  void setCutContourOverlayData(const QByteArray &data);
  bool cutContourRightClickHandled() const { return m_cutContourRightClickHandled; }
  void setCutContourRightClickHandled(bool v) { m_cutContourRightClickHandled = v; }
  // 5.2 batch B4: world-space pin base positions (pin order) fed next to the
  // marker blob; drives the pin-proximity hit test and the rectangle
  // selection. Render-side pass-through is not needed (the blob carries the
  // geometry); this list lives on the item for picking only.
  QVariantList advancedCutConnectorPositions() const { return m_advancedCutConnectorPositions; }
  void setAdvancedCutConnectorPositions(const QVariantList &positions)
  {
    if (m_advancedCutConnectorPositions == positions)
      return;
    m_advancedCutConnectorPositions = positions;
  }
  // Phase 121 (PAINT-03/OV-02/OV-05): brush params. Setters call update() so
  // the renderer re-renders the sphere cursor + overlay on every change.
  float brushRadius() const { return m_brushRadius; }
  void setBrushRadius(float r);
  int brushCursorType() const { return m_brushCursorType; }
  void setBrushCursorType(int t);
  int paintState() const { return m_paintState; }
  void setPaintState(int s);
  float brushMouseScreenX() const { return m_brushMouseScreenX; }
  void setBrushMouseScreenX(float x);
  float brushMouseScreenY() const { return m_brushMouseScreenY; }
  void setBrushMouseScreenY(float y);
  int brushButtonState() const { return m_brushButtonState; }
  void setBrushButtonState(int s);
  // Phase 240 (GIZ-02): smart-fill params (see the Q_PROPERTY block).
  int paintToolType() const { return m_paintToolType; }
  void setPaintToolType(int t) { m_paintToolType = t; }
  // PAINT-MMU-TOOLS: MMU gizmo tool chip + bucket edge detection (see the
  // Q_PROPERTY block).
  int mmuPaintTool() const { return m_mmuPaintTool; }
  void setMmuPaintTool(int t)
  {
    if (m_mmuPaintTool == t)
      return;
    m_mmuPaintTool = t;
    update();
  }
  bool mmuBucketEdgeDetection() const { return m_mmuBucketEdgeDetection; }
  void setMmuBucketEdgeDetection(bool b) { m_mmuBucketEdgeDetection = b; }
  // PAINT-MMU-TOOLS: height-range band span mm clamped to the upstream
  // CursorHeightMin/Max (0.1..8, GLGizmoPainterBase.hpp:242-245).
  double brushHeightRange() const { return m_brushHeightRange; }
  void setBrushHeightRange(double h)
  {
    const double clamped = qBound(0.1, h, 8.0);
    if (qFuzzyCompare(m_brushHeightRange, clamped))
      return;
    m_brushHeightRange = clamped;
    update();
  }
  int paintLockAxis() const { return m_paintLockAxis; }
  void setPaintLockAxis(int axis) { m_paintLockAxis = qBound(0, axis, 2); }
  float smartFillAngle() const { return m_smartFillAngle; }
  void setSmartFillAngle(float a) { m_smartFillAngle = a; }
  // PAINT-GAPFILL-PORT: gap-fill area threshold mm2 (see the Q_PROPERTY block).
  float gapArea() const { return m_gapArea; }
  void setGapArea(float a) { m_gapArea = qBound(0.0f, a, 5.0f); }
  // PAINT-ALT-WHEEL-CLIP: current cross-section ratio the Alt+wheel step
  // advances from (kept in lockstep with the ViewModel via the QML binding).
  double paintClippingPosition() const { return m_paintClippingPosition; }
  void setPaintClippingPosition(double p);
  Q_INVOKABLE void alignPaintClippingToCamera();
  QVector4D paintClipAnchor() const { return m_paintClipAnchor; }
  int activePaintInstanceIndex() const { return m_activePaintInstanceIndex; }
  void setActivePaintInstanceIndex(int instance);
  void setPaintClipAnchor(const QVector4D &anchor);
  QVector4D paintHoverPoint() const
  {
    return m_brushCursorHasHit ? QVector4D(m_brushCursorWorldHit, 1.f) : QVector4D();
  }
  Q_INVOKABLE void setPaintHoverPoint(const QVector4D &hit);
  bool paintOnOverhangsOnly() const { return m_paintOnOverhangsOnly; }
  void setPaintOnOverhangsOnly(bool b)
  {
    if (m_paintOnOverhangsOnly == b)
      return;
    m_paintOnOverhangsOnly = b;
    update();
  }
  float paintOverhangAngle() const { return m_paintOverhangAngle; }
  void setPaintOverhangAngle(float a)
  {
    if (qFuzzyCompare(m_paintOverhangAngle, a))
      return;
    m_paintOverhangAngle = a;
    update();
  }
  // v5.12 camera preferences
  bool reverseZoom() const { return m_reverseZoom; }
  void setReverseZoom(bool r) { m_reverseZoom = r; update(); }
  bool zoomToMouse() const { return m_zoomToMouse; }
  void setZoomToMouse(bool z) { m_zoomToMouse = z; update(); }
  bool freeCamera() const { return m_freeCamera; }
  void setFreeCamera(bool f)
  {
    m_freeCamera = f;
    m_camera.setFreeCamera(f);
    for (CameraController &cam : m_cameraRig)
      cam.setFreeCamera(f);
    update();
  }
  double cameraOrbitMultiplier() const { return m_cameraOrbitMultiplier; }
  int leftMouseDragAction() const { return m_leftMouseDragAction; }
  int middleMouseDragAction() const { return m_middleMouseDragAction; }
  int rightMouseDragAction() const { return m_rightMouseDragAction; }
  int cameraNavStyle() const { return m_cameraNavStyle; }
  void setCameraOrbitMultiplier(double v) { m_cameraOrbitMultiplier = OWzx::CameraNavigation::orbitMultiplier(v); }
  void setLeftMouseDragAction(int v) { m_leftMouseDragAction = OWzx::CameraNavigation::dragAction(v, OWzx::CameraNavigation::Rotate); }
  void setMiddleMouseDragAction(int v) { m_middleMouseDragAction = OWzx::CameraNavigation::dragAction(v, OWzx::CameraNavigation::Pan); }
  void setRightMouseDragAction(int v) { m_rightMouseDragAction = OWzx::CameraNavigation::dragAction(v, OWzx::CameraNavigation::Pan); }
  void setCameraNavStyle(int style)
  {
    if (m_cameraNavStyle == style)
      return;
    resetCameraGesture();
    m_cameraNavStyle = style;
  }
  Q_INVOKABLE QVector3D cameraEye() const { return m_camera.eye(); }
  Q_INVOKABLE QVector3D cameraTarget() const { return m_camera.target(); }
  QRectF previewCameraFrame() const { return m_previewCameraFrame; }
  void setPreviewCameraFrame(const QRectF &frame);
  // v5.16 (NAVIGATOR): bottom-left 3D navigator cube state.
  bool navigatorEnabled() const { return m_navigatorEnabled; }
  void setNavigatorEnabled(bool enabled);
  int navigatorBottomOffset() const { return m_navigatorBottomOffset; }
  void setNavigatorBottomOffset(int offset)
  {
    if (m_navigatorBottomOffset == offset)
      return;
    m_navigatorBottomOffset = offset;
    // Label anchors shift with the inset, so notify through the label signal.
    emit navigatorLabelsChanged();
    update();
  }
  QVariantList navigatorLabels() const;
  int navigatorLabelCount() const { return int(navigatorLabels().size()); }
  // ── PLATEICONS-GL (see the plateIconStates Q_PROPERTY above) ─────────────
  QVariantList plateIconStates() const { return m_plateIconStates; }
  void setPlateIconStates(const QVariantList &states);
  QVariantMap plateIconHover() const { return m_plateIconHover; }
  // S6: darkTheme Q_PROPERTY accessors — window onto the shared ThemeState.
  bool darkTheme() const { return ThemeState::instance().isDark(); }
  void setDarkTheme(bool dark) { ThemeState::instance().setDark(dark); }
  // Rebuilds the icon atlas + ground quad batch from the current plate
  // states and bed layout (UI thread; the renderer pulls the results in
  // synchronize()).
  void rebuildPlateIcons();
  // Quad-bytes pass only (hover swaps cells without re-rasterizing the
  // atlas).
  void refreshPlateIconQuads();
  // Rasterizes the icon/name/badge atlas (called by refreshPlateIconQuads
  // when the atlas is dirty).
  void buildPlateIconAtlas();
  // Ground-plane hit test against the icon rects. Returns true when the
  // position hits one; plateIndex/iconId receive the hit.
  bool plateIconAt(const QPointF &position, int &plateIndex, int &iconId) const;
  // MP4 (dev plan 多盘 2026-10-20): ground-plane hit test against a plate's
  // bed rectangle (upstream LeftUp over a plate body is select_plate action
  // 0, Plater.cpp:21651-21660). Icon rects keep priority -- callers check
  // plateIconAt first.
  bool plateBodyAt(const QPointF &position, int &plateIndex) const;
  void updatePlateIconHover(const QPointF &position);
  // MP5: fit the camera to the whole plate grid (bed rect inflated by the
  // grid strides + the icon-column overhang).
  void fitCameraToPlateGrid();
  // Phase 237 (VIEW-01): orthographic projection toggle (see the
  // orthographicCamera Q_PROPERTY above).
  bool cameraInteracting() const { return m_cameraInteracting; }
  bool orthographicCamera() const { return m_camera.useOrtho(); }
  void setOrthographicCamera(bool ortho);
  bool showSelectedOutline() const { return m_showSelectedOutline; }
  void setShowSelectedOutline(bool value);
  // Phase 121 (PAINT-02/OV-04): MMU per-extruder filament colors.
  QVariantList extrudersColors() const { return m_extrudersColors; }
  void setExtrudersColors(const QVariantList &c);

  Q_INVOKABLE void requestFitView(float cx, float cy, float cz, float r);
  Q_INVOKABLE void requestPreviewFit();
  Q_INVOKABLE void requestViewPreset(int preset);
  // MP5 (dev plan 多盘 2026-10-20): upstream zoom-to-plate trio semantics.
  // requestFitAllPlates = REQUIRES_ZOOM_TO_ALL_PLATE (Plater.cpp:12812,
  // fired after add_plate); requestZoomToPlate = select_plate_view
  // (PartPlate.cpp:6057-6065, topfront look at one plate -- slice-all
  // advances). The plate count setter fits the layout on a count increase.
  Q_INVOKABLE void requestFitAllPlates();
  Q_INVOKABLE void requestZoomToPlate(int plateIndex);
  // GAP-4 (upstream KBShortcutsDialog.cpp:262-263 "I"/"O" = Zoom in/out):
  // centered keyboard zoom through the same Camera::zoom path the wheel
  // uses (CameraController::zoom, upstream update_zoom Camera.cpp:83 with
  // +-1 per notch, bounds clamped by the scene box).
  Q_INVOKABLE void requestZoom(float delta);
  // Phase 237 (VIEW-01): upstream-named view selection (mirrors
  // GLCanvas3D::select_view -> Camera::select_view, Camera.cpp:86-107). The
  // accepted directions match the upstream key map "plate"/"top"/"bottom"/
  // "front"/"rear"/"left"/"right" (GLCanvas3D.cpp:3192-3201 Ctrl+0..6).
  // "plate" additionally zooms to the bed (upstream zoom_to_bed) using the
  // viewport bed Q_PROPERTYs.
  Q_INVOKABLE void selectView(const QString &direction);
  // 6-DOF cinematic / FPV drone camera control (perspective + roll + FOV).
  Q_INVOKABLE void setCinematicCameraPose(const QVector3D &eyeWorld,
                                          const QVector3D &targetWorld,
                                          float rollDeg = 0.0f,
                                          float fovDeg = 0.0f);
  Q_INVOKABLE void clearCinematicCamera();
  // v5.16 (CIRC-01): undo()/redo()/clearHistory() repaint-only no-ops removed.
  // History actions live on EditorViewModel (QUndoStack) and BackendContext.
  // Phase 240 (GIZ-05): project a world-space point to viewport pixel
  // coordinates (for the 2D measure annotation overlay projected from 3D
  // anchor points). Y follows Qt item coordinates (origin top-left). The
  // mapping uses the same proj/view matrices the renderer uploads each
  // frame, so it stays in lockstep with the 3D overlay geometry.
  Q_INVOKABLE QPointF projectWorldToScreen(float worldX, float worldY, float worldZ) const;
  // Phase 240 (GIZ-06): intersect the pick ray for a screen position with
  // the bed plane (Z=0). Returns the bed point in world mm; an invalid
  // QPointF when the ray is parallel to the bed / points away. Used by the
  // SVG drop flow to place the dropped SVG at the drop point (upstream
  // GLGizmoSVG workbench, minimal port).
  Q_INVOKABLE QPointF screenToBedPoint(qreal screenX, qreal screenY) const;
  // Exact triangle raycast against the active plate's models (no AABB
  // fallback). Returns {valid, sourceObjectIndex, instanceIndex, volumeIndex,
  // position, normal} in Slic3r world coordinates (with plateShift removed),
  // or an empty map when the ray misses every model.
  Q_INVOKABLE QVariantMap pickSurfaceAt(qreal screenX, qreal screenY) const;
  // G-04: variant 0 = main capture, 1 = picking (per-object flat colors).
  Q_INVOKABLE void requestThumbnailCapture(int plateIndex, int size = 128,
                                           int variant = 0);
  // ── MP-THUMB (multi-plate plate-list fix): deduplicated FIFO capture
  // queue ──
  // PreparePage::captureMissingPlateThumbnails() loops ALL plates and calls
  // requestThumbnailCapture in one tick; the former single scalar pending
  // slot was overwritten 6 times and silently dropped plates 0..N-2 (the
  // user-visible "7 plates, broken left list thumbnails" report). Requests
  // now queue (deduped on the full (plateIndex, variant, size) key) and
  // RhiViewportSync::synchronize() drains exactly one per frame while the
  // renderer is idle (no capture armed, no readback in flight).
  struct ThumbnailRequest
  {
    int plateIndex = 0;
    int size = 128;
    int variant = 0;
  };
  // Pure dedupe seam (unit-testable without an RHI device): true when an
  // equal request is already queued.
  static bool thumbnailQueueContains(const QList<ThumbnailRequest> &queue,
                                     const ThumbnailRequest &request);
  // Pure prune seam: drops queued requests whose plateIndex falls outside
  // [0, plateCount) so a plate deletion can never let a stale index capture
  // (and persist into) the wrong plate after the list shifts.
  static void pruneThumbnailQueue(QList<ThumbnailRequest> &queue,
                                  int plateCount);
  // Pure plate-framed capture camera (upstream select_plate_view +
  // zoom_to_box, PartPlate.cpp:6057-6065): copies `base` (ortho preference +
  // scene extent), re-aims topfront at plate `plateIndex`'s grid cell
  // (PrepareSceneData::plateGridOffset — the SAME layout BedGridPass and the
  // bed geometry bake) and fits the bed footprint like fitPlate. Returns the
  // square-aspect full projection * view product the thumbnail pass uploads.
  // Static so PartPlateTests can lock the 7-plate framing without an RHI
  // device.
  static QMatrix4x4 thumbnailCameraMvpForPlate(const CameraController &base,
                                               int plateIndex, int plateCount,
                                               float bedWidth, float bedDepth,
                                               float bedOriginX,
                                               float bedOriginY,
                                               int bedShapeType,
                                               float bedDiameter);
  // Test/render-side drain probe: the queued requests not yet handed to the
  // renderer (FIFO order).
  const QList<ThumbnailRequest> &pendingThumbnailRequests() const
  {
    return m_thumbnailQueue;
  }
  // Phase 95 (THUMBCAP-03): GUI-thread delivery slot the renderer targets via
  // a queued QMetaObject::invokeMethod. Encodes the captured QImage to the
  // base64 PNG m_lastThumbnailData format and emits thumbnailCaptured(), so
  // PreparePage.qml's contract (lastThumbnailData / onThumbnailCaptured) stays
  // unchanged. plateIndex is carried for Phase 96 per-plate routing.
  void deliverThumbnail(const QImage &image, int plateIndex, int variant = 0);

signals:
  void viewProjectionMatrixChanged(); // B5-B: live camera clip matrix mirror
  void renderStoreChanged();
  void bedTextureUrlChanged();
  void canvasTypeChanged();
  void explosionRatioChanged();
  // Phase 237 (VIEW-01): projection toggle notify (orthographicCamera).
  void cameraInteractingChanged();
  void cameraProjectionChanged();
  void previewCameraFrameChanged();
  void showSelectedOutlineChanged();
  // v5.16 (NAVIGATOR): navigator cube enable + label overlay updates.
  void navigatorEnabledChanged();
  void navigatorLabelsChanged();
  // PLATEICONS-GL: states rewritten / hover target moved. plateIconActivated
  // fires on a left click over a bed icon; QML routes it to the same
  // ViewModel actions the former QML cluster buttons ran.
  void plateIconStatesChanged();
  void plateIconHoverChanged();
  void plateIconActivated(int plateIndex, int iconId);
  // MP4: a plain left click on another plate's (icon-free) bed surface;
  // QML routes it to setCurrentPlateIndex (upstream action 0).
  void plateBodyPicked(int plateIndex);
  // S6: the darkTheme Q_PROPERTY NOTIFY — re-emitted per instance when the
  // shared ThemeState flips (this item re-rasters its atlas in the handler).
  void darkThemeChanged();
  void assemblyMeasureSelectionChanged();
  void gizmoModeChanged();
  /// Opt-in diagnostic (OWZX_RHI_PREVIEW_PERF): emitted (queued to the GUI
  /// thread) from the first frame whose GCodeToolpathPass actually recorded
  /// toolpath draws. Reslicing and plate switches can share a generation.
  void previewToolpathFramePresented(quint64 sceneGeneration, int plateKey, quint64 resultId);
  void sidebarFieldChanged();
  void uniformScaleChanged();
  void hintLocalRotationChanged();
  void coordinatesTypeChanged();
  void wireframeModeChanged();
  void gcodeViewModeChanged();
  void roleVisibilityChanged();
  void thumbnailCaptured();
  /// Phase 156 (CLOS-03): per-plate capture delivery signal. Carries the
  /// plateIndex so the QML consumer can route the bytes back into
  /// PartPlate::setThumbnail via ProjectService::setPlateThumbnailFromBase64.
  /// The legacy no-arg thumbnailCaptured() above stays for back-compat with
  /// QML bindings reading lastThumbnailData for the current plate's live preview.
  // G-04: variant rides the delivery (0=main, 1=picking) so the QML
  // consumer routes each capture into the right PartPlate variant cache.
  void thumbnailCapturedForPlate(int plateIndex, const QString &data,
                                 int variant = 0);
  void objectPickedSource(int sourceIndex);
  // PER-INSTANCE-SEL: plain-click pick carrying the instance row the hit
  // landed on (upstream Selection stores (object, instance) pairs). Emitted
  // right after objectPickedSource on every no-modifier object click, so
  // legacy objectPickedSource consumers stay untouched; QML routes it to
  // EditorViewModel::selectInstanceBySource (multi-instance clicks only —
  // instance 0 keeps the legacy object-level selection). -1 = no hit.
  void objectPickedInstance(int sourceIndex, int instanceIndex);
  // SEL-MODIFIERS-RECT (KBShortcutsDialog.cpp:235-236): click pick carrying
  // the press modifiers. Ctrl+click = additive toggle (GLCanvas3D.cpp:4152-4168),
  // Alt+click = volume-scope pick of the part under the cursor
  // (GLCanvas3D.cpp:4135). volumeIndex is -1 when no Ctrl/Alt was held (the
  // plain objectPickedSource signal above stays the no-modifier path) or when
  // the click missed every volume. QML forwards to the matching
  // EditorViewModel backend methods; the selection math stays in C++.
  void objectPickedSourceWithModifiers(int sourceIndex, int volumeIndex,
                                       int modifiers);
  // SEL-MODIFIERS-RECT (upstream m_rectangle_selection, GLCanvas3D.cpp:1872,
  // 3506-3508, 4136-4145): emitted on release of a Shift+left-drag rectangle.
  // modifiers are the press-time modifiers (Alt turns the stroke into a
  // deselect rectangle, GLCanvas3D.cpp:8676). rect is the item-local rubber
  // band; containedSourceIndices lists the visible source objects whose
  // projected bounds the rect hits. QML forwards all three opaquely to
  // EditorViewModel::selectObjectsInRect.
  void rectangleSelectionFinished(int modifiers, QRectF rect,
                                  QVariantList containedSourceIndices);
  // SEL-MODIFIERS-RECT: rubber-band overlay property change notify.
  void selectionRubberBandChanged();
  void contextMenuRequested(int targetKind,
                            int sourceObjectIndex,
                            int volumeIndex,
                            int instanceIndex,
                            int plateIndex,
                            qreal popupX,
                            qreal popupY);
  // Phase 69: emitted during a move-gizmo axis drag. worldDelta is the
  // incremental translation to apply to the selected object this frame
  // (in world mm); with Shift held the frame delta quantizes against the
  // 1 mm grid anchored at the drag start (upstream GLGizmoMove3D::
  // calc_projection). gizmoDragBegin fires once at press (before the first
  // move); gizmoDragEnd fires once at release (after the last move). The
  // ViewModel uses begin/end to coalesce the whole drag into one undo entry.
  void gizmoMoveRequested(const QVector3D &worldDelta);
  void gizmoRotateRequested(int axis, float radians);
  void gizmoScaleRequested(int axis, float factor);
  void gizmoDragBegin();
  void gizmoDragEnd();
  // CAM-PARITY: bed drag-move (upstream LeftDown on a volume arms
  // m_mouse.drag.move_volume_idx, GLCanvas3D.cpp:4508-4526; the drag moves
  // the object instead of orbiting the camera, :4531). Same begin/apply/end
  // contract as the gizmo drag: begin fires once past the drag threshold
  // (after the click-select signal made the grabbed object the selection),
  // requested carries the incremental bed-plane (y=0) translation per frame,
  // end commits the coalesced undo entry.
  void bedDragMoveBegin();
  void bedDragMoveRequested(const QVector3D &worldDelta);
  void bedDragMoveEnd();
  // Phase 115 (MEASURE-04): emitted on mouse-move/click while the measure
  // gizmo is active (m_gizmoMode == GizmoMeasure). worldOrigin/worldDirection
  // are the world-space pick ray (same GizmoMath::computeRay output the
  // object picking uses). pickedSourceIndex is the stage-1 AABB survivor
  // (RhiViewport::pickSourceObjectAt, Phase 113 stage-1). shiftHeld mirrors
  // the upstream Shift toggle (GLGizmoMeasure.cpp:409-442): true forces
  // EMode::PointSelection; false keeps the default FeatureSelection. QML
  // forwards these to EditorViewModel::pickMeasureFeatureAt which runs the
  // stage-2 SceneRaycaster + MeasureEngine::getFeature.
  //
  // Naming: the parameters are "worldOrigin/worldDirection" (not
  // "rayOrigin/rayDirection") because the rhiViewportSelectionPickingBridge
  // StaysCppOwned source-audit forbids the literal "ray" substring anywhere
  // in PreparePage.qml -- QML must not own picking/geometry-hit logic. The
  // QML handler forwards these args opaquely to the ViewModel; no ray math
  // lives in QML.
  void measurePickRequested(QVector3D worldOrigin,
                            QVector3D worldDirection,
                            int pickedSourceIndex,
                            bool shiftHeld);
  // Phase HOLLOW: emitted on left-click while the hollow gizmo is active
  // (m_gizmoMode == GizmoHollow). QML forwards to
  // EditorViewModel::placeHollowPoint, which runs the stage-2 SceneRaycaster
  // pick and appends a sla::DrainHole at the mesh-local intersection.
  void brimEarPickRequested(QVector3D worldOrigin,
                            QVector3D worldDirection,
                            int pickedSourceIndex,
                            int modifiers);
  // AU-3 review: point drag streaming (press on an existing point) and
  // rectangle-selection finish (Shift/Alt release or mouse release).
  void brimEarDragMoveRequested(QVector3D worldOrigin, QVector3D worldDirection);
  // AU-3 review: hover ghost preview streaming (move) and clear (leave).
  void brimEarHoverRequested(QVector3D worldOrigin, QVector3D worldDirection,
                             int pickedSourceIndex);
  void brimEarHoverLeaveRequested();
  // AU-3 review: right-click point delete + Ctrl+wheel radius requests.
  // The bridge answers right clicks synchronously via the
  // brimRightClickHandled property below (set during emit) so the press
  // handler can suppress the context menu exactly when a point was hit.
  void brimEarRightClickRequested(QVector3D worldOrigin, QVector3D worldDirection,
                                  int pickedSourceIndex);
  void brimEarRadiusWheelRequested(int steps);
  void brimEarDragEndRequested();
  void brimRectSelectFinished(int modifiers, QRectF rect, QSize viewportSize,
                              QMatrix4x4 viewMatrix, QMatrix4x4 projectionMatrix);
  void hollowPickRequested(QVector3D worldOrigin,
                           QVector3D worldDirection,
                           int pickedSourceIndex);
  // Emitted on left-click while GizmoCut is active with connector editing
  // on. worldPlaneHit is the pick ray's intersection with the REAL cut plane
  // (upstream unproject_on_cut_plane, GLGizmoCut.cpp:3694). QML forwards to
  // EditorViewModel::placeCutConnector.
  void cutConnectorPickRequested(QVector3D worldPlaneHit, int pickedSourceIndex);
  // 5.2 batch B4: a click landed ON an existing pin (screen-proximity hit
  // test) -- the VM selects/toggles/deselects it instead of placing a
  // duplicate pin. `modifiers` carries Shift (additive) / Alt (deselect).
  void cutConnectorPinPicked(int pinIndex, int modifiers);
  // 5.2 batch B4: a Shift/Alt rubber-band drag finished; pinIndices are the
  // pins whose projected positions lie inside the rect (upstream
  // process_selection_rectangle, GLGizmoCut.cpp:3959-3978).
  void cutConnectorRectSelectFinished(QVariantList pinIndices, bool additive);
  void cutConnectorEditingChanged();
  // 5.2 batch B6 (upstream GLGizmoCut.cpp:438-446 RightDown): right click in
  // planar cut mode with no modifiers and connector editing off. The bridge
  // routes the scene-frame ray to EditorViewModel::toggleCutContourByRay and
  // answers synchronously via cutContourRightClickHandled so a consumed
  // click (part toggled) suppresses the context menu exactly when a contour
  // part was hit.
  void cutContourRightClickRequested(QVector3D rayOrigin, QVector3D rayDir,
                                     int pickedSourceIndex);
  // Phase 115 (MEASURE-04): emitted on cursor-leave while the measure gizmo
  // is active. QML forwards to EditorViewModel::clearMeasureReadout so no
  // stale feature highlight lingers off-mesh.
  void measureHoverLeft();
  // Phase 120 (PAINT-01): emitted on mouse-down/move while a paint gizmo is
  // active (m_gizmoMode in {GizmoSupportPaint, GizmoSeamPaint,
  // GizmoMmuSegmentation}). worldOrigin/worldDirection are the world-space pick
  // ray (same GizmoMath::computeRay output object picking uses).
  // pickedSourceIndex is the stage-1 AABB survivor (RhiViewport::
  // pickSourceObjectAt). brushRadius + cursorType + paintState are the current
  // brush params (Phase 121 brush UI will source these from the gizmo state;
  // Phase 120 threads conservative defaults). QML forwards these to
  // EditorViewModel::paintAtFacet which runs the stage-2 SceneRaycaster +
  // PaintEngine::paintAt (TriangleSelector::select_patch).
  //
  // Naming follows measurePickRequested (world* not ray* -- the
  // rhiViewportSelectionPickingBridgeStaysCppOwned audit forbids the literal
  // "ray" substring in QML; QML forwards these opaquely, no ray math in QML).
  void paintHoverRequested(int source, QVector3D worldOrigin,
                           QVector3D worldDirection, QVector3D cameraForward);
  void paintPickRequested(QVector3D worldOrigin,
                          QVector3D worldDirection,
                          QVector3D cameraPosition,
                          QVector3D cameraForward,
                          int pickedSourceIndex,
                          double brushRadius,
                          int cursorType,
                          int paintState,
                          int smartFill);
  // Phase 240 (GIZ-02): smart-fill pick variant. Emitted instead of
  // paintPickRequested when the SmartFill tool is active or Shift is held on
  // click (Phase 240 spec: Shift+click = smart fill). Carries the seed-fill
  // angle + overhang filter state. All paint signals carry the direction
  // captured when the section was aimed, independent of the live pick ray.
  void smartFillPickRequested(QVector3D worldOrigin,
                              QVector3D worldDirection,
                              QVector3D cameraForward,
                              int pickedSourceIndex,
                              int paintState,
                              double smartFillAngle,
                              bool overhangsOnly,
                              double overhangAngle);
  // PAINT-MMU-TOOLS: bucket (connected-region) fill pick variant (upstream
  // POINTER brush + BUCKET_FILL tool, GLGizmoPainterBase.cpp:778-787).
  // Emitted instead of paintPickRequested when the MMU bucket-fill tool or
  // the pointer brush is active. seedFillAngle is the edge-detection
  // threshold (negative = disabled); propagate=true floods the connected
  // same-state region (bucket), false stages only the hit facet (pointer).
  // cameraForward feeds the cross-section plane rejection (same contract as
  // smartFillPickRequested).
  void bucketFillPickRequested(QVector3D worldOrigin,
                               QVector3D worldDirection,
                               QVector3D cameraForward,
                               int pickedSourceIndex,
                               int paintState,
                               double seedFillAngle,
                               bool propagate);
  // PAINT-MMU-TOOLS: height-range pick variant (upstream HEIGHT_RANGE brush,
  // GLGizmoPainterBase.cpp:703-733). Emitted on click while the MMU
  // height-range tool is active; carries the band span (mm). The ViewModel
  // anchors the band at the world Z of the ray hit and paints every volume
  // whose facets intersect [z, z + height].
  void heightRangePickRequested(QVector3D worldOrigin,
                                QVector3D worldDirection,
                                QVector3D cameraPosition,
                                QVector3D cameraForward,
                                int pickedSourceIndex,
                                int paintState,
                                double height);
  // PAINT-MMU-TOOLS: Ctrl+wheel stepped the height-range band span (upstream
  // GLGizmoPainterBase.cpp:585-588 -- m_cursor_height +-CursorHeightStep
  // clamped to [CursorHeightMin, CursorHeightMax]). Carries the clamped
  // value; QML writes it into EditorViewModel.paintHeightRange so the panel
  // slider follows the wheel (same round-trip contract as gapAreaTuned).
  void heightRangeTuned(double height);
  // PAINT-GAPFILL-PORT: Ctrl+wheel stepped the gap-fill area threshold
  // (upstream GLGizmoPainterBase.cpp:624-627 -- SLAGizmoEventType::
  // MouseWheelDown/Up steps TriangleSelectorPatch::gap_area by GapAreaStep
  // clamped to [GapAreaMin, GapAreaMax]). Carries the clamped value; QML
  // writes it into EditorViewModel.supportPaintGapArea so the -3 fragment
  // overlay + the panel slider follow the wheel.
  void gapAreaTuned(double gapArea);
  // PAINT-ALT-WHEEL-CLIP: Alt+wheel swept the cross-section (clipping) plane
  // ratio +-0.01 within [0, 1] (upstream GLGizmoPainterBase.cpp:632-641 --
  // ObjectClipper::set_position_by_ratio). Carries the clamped value; QML
  // writes it into EditorViewModel.paintClippingPosition so the pick
  // rejection + the panel sliders follow the wheel (same round-trip contract
  // as gapAreaTuned).
  void paintClippingTuned(double position);
  // Phase 240 (GIZ-03): flatten gizmo pick/hover. The hover variant feeds
  // the hovered-facet highlight; the click variant rotates the object so the
  // picked facet's normal faces down (upstream GLGizmoFlatten::on_mouse).
  void flattenHoverRequested(QVector3D worldOrigin,
                             QVector3D worldDirection,
                             int pickedSourceIndex);
  void flattenPickRequested(QVector3D worldOrigin,
                            QVector3D worldDirection,
                            int pickedSourceIndex);
  // Phase 240 (GIZ-04): interactive cut-plane manipulation (upstream
  // GLGizmoCut3D grabbers). The drag signal carries the new plane position
  // along the cut axis (mm); the rotate signal carries the axis index
  // (0=X, 1=Y, 2=Z) + the delta angle (degrees) accumulated during the drag.
  void cutPlaneDragRequested(float position);
  void cutPlaneRotateRequested(int rotationAxis, float deltaDegrees);

private:
  friend class RhiViewportRenderer;

  void updatePolish() override;
  bool event(QEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  // Qt Quick grab steal: a popup/overlay taking the exclusive grab mid-drag
  // ends event delivery WITHOUT a release; without this reset the latched
  // drag state keeps driving the camera/tool on the next interaction.
  void mouseUngrabEvent() override;
  void hoverMoveEvent(QHoverEvent *event) override;
  void hoverLeaveEvent(QHoverEvent *event) override;
  void wheelEvent(QWheelEvent *event) override;
  QMatrix4x4 cameraMvp(float aspect) const;
  void refreshPreviewSnapshot();
  void fitPreviewCameraToData();
  QVector3D plateCenter(int plateIndex) const;
  QRectF plateGridBounds() const;
  void fitPlateGrid(CameraController &camera, const QRectF &grid) const;
  void fitPlate(int plateIndex);
  void updatePickingMetadata();
  ObjectPicking::Hit pickSnapshotRay(const QVector3D &rayOrigin,
                                     const QVector3D &rayDirection,
                                     bool allowAabbFallback = false) const;
  bool activeToolCapturesContextGesture() const;
  // PER-INSTANCE-SEL: full-hit workhorse behind pickSourceObjectAt — one
  // snapshot raycast carrying (sourceObjectIndex, instanceIndex, volumeIndex).
  ObjectPicking::Hit pickHitAt(const QPointF &position, bool allowAabbFallback = false);
  int pickSourceObjectAt(const QPointF &position, bool allowAabbFallback = false);
  ViewportContextHit classifyContextAt(const QPointF &position);
  // SEL-MODIFIERS-RECT: rectangle-selection drag helpers.
  // updateSelectionRubberBand grows the overlay rect while Shift+drag moves;
  // containedRectangleSelectionSources projects every visible pick-scene batch
  // and collects the source objects the rect hits (QML never sees geometry).
  void updateSelectionRubberBand(const QPointF &position);
  QVariantList containedRectangleSelectionSources(const QRectF &rect);
  // v5.16 (NAVIGATOR): bottom-left 3D navigator cube (upstream
  // GLCanvas3D::_render_3d_navigator + ImGuizmo::ViewManipulate). The cube
  // consumes left presses/drags before any scene interaction, mirrors the
  // upstream 40-frame snap interpolation, and exposes label anchors.
  NavigatorCube::RectF navigatorRect() const;
  // OWZX-PERF: projection workhorse behind navigatorLabels(); the memoized
  // public getter calls this only when the content stamp changes.
  QVariantList buildNavigatorLabels(const NavigatorCube::RectF &rect) const;
  mutable QVariantList m_navLabelsCache;
  mutable quint64 m_navLabelsStamp = 0;
  bool startNavigatorPress(const QPointF &position);
  void navigatorDragMove(const QPointF &position);
  void finishNavigatorPress();
  void updateNavigatorHover(const QPointF &position, bool leave);
  void startNavigatorSnap(int box);
  void advanceNavigatorSnap();
  static QString navigatorFaceName(const QVector3D &normal);
  // Phase 69/70: gizmo-axis hit test and center derivation.
  int pickGizmoAxisAt(const QPointF &position);
  // Batch 4B: hover-side grabber hit test (same pickGizmoAxisAt math) that
  // keeps m_hoveredGizmoHandle current on mouse move without a drag.
  void updateGizmoHandleHover(const QPointF &position);
  QVector3D currentGizmoCenter() const;
  void resetGizmoDragState();
  // Phase 115 (MEASURE-04): emit measurePickRequested for the active GizmoMeasure
  // path. Runs the stage-1 pick (pickSourceObjectAt) to get the candidate source
  // index, builds the world-space ray via GizmoMath::computeRay, and reads the
  // Shift modifier from the supplied keyboardModifiers (Qt::ShiftModifier -> shift).
  // No-op when m_gizmoMode != GizmoMeasure (only the measure gizmo drives this).
  void emitMeasurePickIfActive(const QPointF &position,
                               Qt::KeyboardModifiers modifiers);
  // Phase HOLLOW: emit hollowPickRequested for the active hollow gizmo.
  // Mirrors emitMeasurePickIfActive: stage-1 pick (pickSourceObjectAt) for
  // the candidate source index, world ray via GizmoMath::computeRay. No-op
  // when m_gizmoMode != GizmoHollow.
  void emitHollowPickIfActive(const QPointF &position,
                              Qt::KeyboardModifiers modifiers);
  // AU-3: emit brimEarPickRequested for the active BrimEars gizmo (mirror of
  // emitHollowPickIfActive: stage-1 pick + world ray). No-op in other modes.
  void emitBrimEarPickIfActive(const QPointF &position,
                               Qt::KeyboardModifiers modifiers);
  void emitBrimEarHoverIfActive(const QPointF &position);
  // AU-3 review: finish the brim rectangle drag (modifier release or mouse
  // release), emitting brimRectSelectFinished. No-op when not dragging.
  void finishBrimRectSelect();
  // Emit cutConnectorPickRequested for GizmoCut with connector editing on
  // (connector pin placement; ray x cut-plane intersection). Mirror of
  // emitHollowPickIfActive. 5.2 batch B4: a pin-proximity hit emits
  // cutConnectorPinPicked instead (select, never place a duplicate), and a
  // Shift/Alt press on empty plane space starts the pin rectangle drag
  // (returns true when the press turned into a rect-select start so the
  // press branch arms the drag button).
  bool emitCutConnectorPickIfActive(const QPointF &position,
                                    Qt::KeyboardModifiers modifiers);
  // 5.2 batch B4: nearest pin whose projected base position is within the
  // grabber tolerance of the cursor (-1 = miss).
  int pickCutConnectorPinAt(const QPointF &position) const;
  // 5.2 batch B4: finish the pin rectangle drag, emitting
  // cutConnectorRectSelectFinished with the contained pin indices. No-op
  // when not dragging.
  void finishPinRectSelect();
  // Real cut-plane frame in scene coordinates (centre + normal) for the
  // connector placement intersection; false when nothing is selected.
  bool cutPlacementPlane(QVector3D &centerOut, QVector3D &normalOut) const;
  // Single-source cut-plane frame (CutPlaneFrame.h) over the selected
  // object's union batch bounds: center/normal/u/v/halfU/halfV shared by the
  // placement plane, drag/pick axis, grabber tangents and quad center
  // (cutPlaneCenter). False when nothing is selected or no batch matches.
  bool cutPlaneFrameForSelection(OWzx::CutPlaneSceneFrame &frameOut) const;
  // Phase 120 (PAINT-01): emit paintPickRequested for the active paint gizmos
  // (GizmoSupportPaint / GizmoSeamPaint / GizmoMmuSegmentation). Mirrors
  // emitMeasurePickIfActive: stage-1 pick (pickSourceObjectAt) for the candidate
  // source index, world ray via GizmoMath::computeRay, plus the current brush
  // params (radius / cursor type / paint state). No-op when m_gizmoMode is not
  // one of the three paint gizmos (keeps other gizmos' mouse handling untouched).
  void emitPaintPickIfActive(const QPointF &position,
                             Qt::KeyboardModifiers modifiers);
  // Phase 121 (PAINT-03/OV-05): update the brush-cursor tracking fields
  // (screen-space position + button state) so renderBrushCursor can draw the
  // sphere cursor at the mouse. No-op when no paint gizmo is active.
  bool paintTargetActive() const;
  void schedulePaintRefresh();
  void updateBrushCursorState(const QPointF &position, int buttonState);
  // Phase 240 (GIZ-03): emit flattenHoverRequested / flattenPickRequested
  // for the active GizmoFlatten mode. Stage-1 pick + world ray, same
  // contract as emitMeasurePickIfActive.
  void emitFlattenPickIfActive(const QPointF &position, bool click);
  // Phase 240 (GIZ-04): hit-test the interactive cut plane at the press
  // position. Returns 0 = miss, 1 = plane body (drag along axis), 2/3 =
  // rotation grabber (tilt around world X / Y). Uses the selected object's
  // bounds + the current cutAxis/cutPosition/rotation state.
  int pickCutPlaneAt(const QPointF &position);
  // Phase 240 (GIZ-04): the cut plane's world-space center + the two plane
  // axes (for the drag projection + grabber placement).
  QVector3D cutPlaneCenter() const;
  // Phase 240 (GIZ-04): push the current cut plane state to the renderer
  // (rotation changes mark the plane dirty).
  void updateCutPlane();

  int m_canvasType = CanvasView3D;
  // Phase 91 (ASMEXPLODE-01): explosion ratio mirroring upstream m_explosion_ratio
  // (GLCanvas3D.hpp:596, default 1.0). The setter triggers update() so the
  // renderer re-applies the per-volume offset (see RhiViewportRenderer).
  float m_explosionRatio = 1.0f;
  QPointer<OWzx::SceneRenderStore> m_renderStore;
  QMetaObject::Connection m_sceneStoreConn;
  QMetaObject::Connection m_previewStoreConn;
  QByteArray m_sequentialClearanceOutline;
  QByteArray m_sequentialClearanceFill;
  QByteArray m_sequentialHeightFill;
  bool m_sequentialClearanceActive = false;
  bool m_sequentialClearancePreviewMode = false;
  int m_layerMin = 0;
  int m_layerMax = 0;
  int m_moveEnd = 0;
  bool m_showTravelMoves = true;
  bool m_showBed = true;
  float m_bedWidth = 220.f;
  float m_bedDepth = 220.f;
  float m_bedOriginX = 0.f;
  float m_bedOriginY = 0.f;
  int m_bedShapeType = 0;
  float m_bedDiameter = 220.f;
  QUrl m_bedTextureUrl;
  QByteArray m_bedModelMeshData;
  // S2 (protocol 1): bumped by setBedModelMeshData on a real content change;
  // consumed by the renderer's DirtyBedModel channel key (with the per-
  // instance plate-offset keys).
  qint64 m_bedModelGeneration = 0;
  // PLATEICONS: bedModelBounds() cache, keyed on the generation above.
  mutable BedModelBounds m_bedModelBoundsCache;
  mutable qint64 m_bedModelBoundsGen = -1;
  QVariantList m_bedExcludeAreas;
  float m_bedHeightToRod = 0.0f;
  float m_bedHeightToLid = 0.0f;
  bool m_bedHeightLimitActive = false;
  float m_bedPrintableHeight = 0.0f; // Q9 (OUTOFBED): 0 = unbounded clamp
  QVariantList m_bedExtruderAreas;
  QVariantList m_bedExtruderHeights;
  QVariantList m_imexParallelZones;
  QString m_imexVizTheme;
  QVariantList m_collisionVolumes;
  // B5-B preview-surface light channel (the mesh payload never lands here).
  int m_texturePreviewMode = 0;
  QVariantList m_texturePreviewUniforms;
  int m_texturePreviewObject = -1;
  int m_texturePreviewVolume = -1;
  QVariantList m_viewProjectionMatrix;
  bool m_bedTypeTexturesActive = false;
  bool m_bedCaliLinesActive = false;
  QString m_bedTypeImagesDir;
  int m_currentPlateBedType = 0;
  int m_currentPlateIndex = 0;
  int m_currentPlatePrintIndex = -1;
  int m_plateCount = 1;
  QVariantList m_activePlateObjectIndices;
  QVariantList m_meshBatchSourceObjectIndices;
  QVariantList m_meshBatchVolumeIndices;
  QVariantList m_meshBatchInstanceIndices;
  // P15.1/15.2 (COLOR): per-batch render-channel metadata.
  QVariantList m_meshBatchVolumeTypes;
  QVariantList m_meshBatchExtruderIds;
  QVariantList m_meshBatchPrintableFlags;
  // S3 (2026-10-14): per-batch instance->world transform channel mirror.
  QVariantList m_meshBatchInstanceTransforms;
  // S3: bumped by setMeshBatchInstanceTransforms on a content change; gates
  // the picking-scene rebuild alongside the mesh/scene generations (the
  // decomposed blob no longer changes bytes on transform edits).
  qint64 m_instanceTransformGeneration = 0;
  bool m_layerEditingInputActive = false;
  bool m_contextToolInputCaptured = false;
  // Phase 138 (ASM-01): per-source-object assemble offset (GL X,Y,Z).
  QVariantList m_assembleOffsets;
  // Phase 141 (DEBT-04): parallel rotation/scale lists.
  QVariantList m_assembleRotations;
  QVariantList m_assembleScales;
  // 5.2 batch 3: hidden assemble volume keys ([sourceObjectIndex,
  // volumeIndex] pair lists; consumed in synchronize()).
  QVariantList m_assembleHiddenVolumeKeys;
  int m_selectedSourceObjectIndex = -1;
  // P15.11 (MULTICENTER): all selected source object indices (see the Q_PROPERTY).
  QVariantList m_selectedSourceObjectIndices;
  // PER-INSTANCE-SEL: instance row of the selected object (-1 = object level;
  // mirrored into PrepareSceneData by RhiViewportSync::synchronize).
  int m_selectedInstanceIndex = -1;
  int m_hoveredSourceObjectIndex = -1;
  // Phase 92 (ASMMEASURE-02): the two volumes the overlay annotates. -1 = not set.
  int m_assemblyMeasureSelectedA = -1;
  int m_assemblyMeasureSelectedB = -1;
  bool m_showWipeTower = false;
  float m_wipeTowerWidth = 10.f;
  float m_wipeTowerDepth = 10.f;
  float m_wipeTowerHeight = 50.f;
  float m_wipeTowerX = 100.f;
  float m_wipeTowerZ = 25.f;
  // Phase 109 (WTMESH-05): Option B real-mesh storage. Populated by the
  // wipeTowerHasRealMesh / wipeTowerMeshVertices Q_PROPERTY setters (declared
  // below) from the EditorViewModel readback. synchronize() pulls these into
  // RhiViewportRenderer. Defaults keep hasRealMesh=false so the pre-slice and
  // single-material paths take the Option A fallback (Phase 99 Frozen Decision
  // 2 baseline). The mesh vertices are flattened XYZ triples (libslic3r world
  // frame).
  bool m_wipeTowerHasRealMesh = false;
  std::vector<float> m_wipeTowerMeshVertices;
  float m_markerX = 0.f;
  float m_markerY = 0.f;
  float m_markerZ = 0.f;
  bool m_showMarker = true;
  bool m_showShells = true;
  bool m_conflictActive = false;
  float m_conflictHeightMm = 0.f;
  bool m_showSelectedOutline = true;
  int m_gizmoMode = GizmoMove;
  QString m_sidebarField;
  bool m_uniformScale = true;
  // P15.11 (SIDEBAR-LOCAL-AXES): {rx, ry, rz} degrees, slic3r frame.
  QVariantList m_hintLocalRotation;
  int m_coordinatesType = 0;
  bool m_wireframeMode = false;
  int m_gcodeViewMode = GCodeFeature;
  QVariantList m_roleVisibility;
  int m_cutAxis = 2;
  float m_cutPosition = 0.f;
  bool m_cutPlaneFlipped = false; // upstream flip_cut_plane state
  int m_cutMode = 0;  // 5.2 B6: unified cut panel mode (0=planar, 1=T&G)
  // Phase 240 (GIZ-04): interactive cut-plane tilt + drag state.
  float m_cutRotationX = 0.f;
  float m_cutRotationY = 0.f;
  float m_cutRotationZ = 0.f;
  int m_cutPlaneGrab = 0;          ///< 0=none, 1=plane body, 2=X grabber, 3=Y grabber
  float m_cutPlaneDragStartT = 0.f;
  float m_cutPlaneRotateStartAngle = 0.f;
  // Phase 240 (GIZ-05): measure overlay line stream.
  QByteArray m_measureOverlayData;
  // Phase 240 (GIZ-03): flatten hover facet stream.
  QByteArray m_flattenHoverData;
  QString m_lastThumbnailData;
  // Phase 121 (PAINT-02/OV-02): painted-facet overlay reverse-channel payload.
  // Flattened by EditorViewModel::paintOverlayData (world-transformed bytes).
  QByteArray m_paintOverlayData;
  quint64 m_paintOverlayGeneration = 0;
  // Flattened by EditorViewModel::hollowMarkerData (world-space disc fans).
  QByteArray m_hollowMarkerData;
  QByteArray m_brimEarsMarkerData;  // AU-3: packed brim-ear marker discs
  QVariantList m_variableLayerHeightOverlayData; // packed layer-height bands
  bool m_brimRightClickHandled = false;  // AU-3 review: bridge-set during right-click emit
  // v5.13: connector-pin markers (EditorViewModel::advancedCutMarkerData).
  QByteArray m_advancedCutMarkerData;
  QVariantList m_advancedCutConnectorPositions;  // 5.2 B4: pin world positions (pin order)
  bool m_cutConnectorEditing = false;  // GizmoCut connector editing toggle
  // 5.2 B6: contour part overlay bytes (EditorViewModel::cutContourOverlayData)
  // + the synchronous right-click handshake flag (brimEar pattern).
  QByteArray m_cutContourOverlayData;
  bool m_cutContourRightClickHandled = false;
  // Phase 121 (PAINT-03/OV-02/OV-05): brush params. emitPaintPickIfActive
  // forwards brushRadius/brushCursorType/paintState; renderBrushCursor uses
  // brushMouseScreenX/Y + brushButtonState for the sphere cursor.
  float m_brushRadius = 2.0f;
  int m_brushCursorType = 1; // 1=Sphere (PaintCursorType::Sphere)
  int m_paintState = 1;      // EnforcerBlockerType: 1=Enforcer
  // Phase 240 (GIZ-02): smart-fill params (see the Q_PROPERTY block).
  int m_paintToolType = 0;   // 0=Brush, 2=SmartFill, 3=GapFill
  int m_mmuPaintTool = 0;    // PAINT-MMU-TOOLS: 0=Brush, 1=BucketFill, 3=GapFill, 4=HeightRange
  bool m_mmuBucketEdgeDetection = false; // PAINT-MMU-TOOLS: bucket edge detection on/off
  double m_brushHeightRange = 0.2; // PAINT-MMU-TOOLS: height-range band span mm (upstream 0.2 default)
  float m_smartFillAngle = 30.f;
  float m_gapArea = 1.0f;    // PAINT-GAPFILL-PORT: gap-fill threshold mm2
  double m_paintClippingPosition = 0.0; // PAINT-ALT-WHEEL-CLIP: section ratio 0..1, 0 = off
  // GLCanvas3D::SectionView retains its aim across orbits and ratio resets.
  QVector3D m_paintClipForward;
  bool m_brushHoverPending = false;
  int m_activePaintInstanceIndex = -1;
  OWzx::PaintSection m_paintSection;
  QVector4D m_paintClipAnchor; // active instance origin+radius (GL world, plate shift included)
  bool m_paintOnOverhangsOnly = false;
  float m_paintOverhangAngle = 0.f;
  /// Phase 240 (GIZ-02): true while the current pick originates from a
  /// press event (smart fill is click-driven; drags keep the brush path).
  bool m_paintClickPress = false;
  // P11.B2.3: brush-drag axis lock (see the Q_PROPERTY block) and the press
  // anchor the clamp uses (upstream m_last_mouse_click, set on the hit click).
  int m_paintLockAxis = 0; // 0=off, 1=Vertical (lock screen X), 2=Horizontal
  QPointF m_paintPressPosition;
  // P11: button driving the current paint stroke (1=left, 2=right); right
  // paints the alternate state (upstream RightDown, GLGizmoPainterBase.cpp:649).
  int m_paintButton = 0;
  float m_brushMouseScreenX = 0.f;
  float m_brushMouseScreenY = 0.f;
  int m_brushButtonState = -1; // -1=hidden, 0=hover, 1=left, 2=right
  QVector3D m_brushCursorWorldHit;
  QVector3D m_brushCursorWorldNormal{0.f, 1.f, 0.f};
  bool m_brushCursorHasHit = false;
  // v5.12 camera preferences (bound from SettingsViewModel via QML)
  bool m_reverseZoom = false;
  bool m_zoomToMouse = true;
  bool m_freeCamera = false;
  double m_cameraOrbitMultiplier = 1.0;
  int m_leftMouseDragAction = OWzx::CameraNavigation::Rotate;
  int m_middleMouseDragAction = OWzx::CameraNavigation::Pan;
  int m_rightMouseDragAction = OWzx::CameraNavigation::Pan;
  int m_cameraNavStyle = 0;  // 0=Default, 1=Touchpad
  int m_cameraHoverAction = OWzx::CameraNavigation::Disabled;
  std::optional<QVector3D> m_ctrlRotationCenter;
  std::optional<QVector3D> m_cameraPanAnchor;
  // CAM-PARITY: bed drag-move state (upstream m_mouse.drag.move_volume_idx).
  // Candidate arms at LeftDown over a picked object without Ctrl/Alt/Shift;
  // active flips past the 4px threshold, and the whole stroke rides the
  // begin/apply/end signal chain into one undo entry.
  bool m_bedDragCandidate = false;
  bool m_bedDragActive = false;
  int m_bedDragSourceIndex = -1;
  bool m_bedDragLastWorldValid = false;
  QVector3D m_bedDragLastWorld;
  void resetCameraGesture();
  void applyCameraAction(int action, const QPointF &position, Qt::KeyboardModifiers modifiers);
  void applyCameraOrbit(float dxPx, float dyPx);
  bool orbitsScene() const;
  QVector3D cameraOrbitPivot(bool nativeGesture);
  QVector3D cameraPanAnchor(const QPointF &position, bool nativeGesture);
  void applyCameraPan(const QPointF &start, const QPointF &delta, bool nativeGesture = false);
  void markCameraInteracting();
  // P14 (CAM-PARITY): refresh the camera scene box from the live bed
  // properties (upstream Camera::set_scene_box; drives the zoom bounds and
  // the target validation).
  void updateSceneExtent(bool fitGrid = false);
  // Phase 121 (PAINT-02/OV-04): MMU per-extruder filament colors (hex strings).
  QVariantList m_extrudersColors;
  int m_fitRequestCount = 0;
  int m_viewPreset = 3;
  // Phase 95 (THUMBCAP-03): item-side capture-request queue filled by
  // requestThumbnailCapture (GUI thread). synchronize() drains ONE request
  // per frame into the renderer (only while no capture is armed and no
  // readback is in flight), preserving the FIFO order the multi-plate sweep
  // relies on. Replaces the former single scalar slot that silently dropped
  // plates 0..N-2 when a whole plate list was queued in one tick.
  QList<ThumbnailRequest> m_thumbnailQueue;
  // The GUI fits the same immutable snapshot that synchronize() will read.
  std::shared_ptr<const OWzx::PreviewPayloadSnapshot> m_previewSnapshot;
  quint64 m_previewFitGeometryRevision = 0;
  int m_previewFitPlateIndex = -1;
  int m_previewFitPrintIndex = -1;
  QVector4D m_previewFitHint;
  QRectF m_previewCameraFrame;
  qint64 m_sceneGeneration = 1;
  qint64 m_modelGeneration = 1;
  quint64 m_pickSnapshotRevision = 0;
  qint64 m_pickSceneGeneration = 0;
  QList<PrepareSceneData::ModelBatch> m_pickBatches;
  CameraController m_camera;
  std::array<CameraController, 3> m_cameraRig;
  std::array<bool, 3> m_cameraRigInitialized{{true, false, false}};
  PrepareSceneData m_pickScene;
  // v5.16 (NAVIGATOR): bottom-left 3D navigator cube interaction state.
  bool m_navigatorEnabled = true;      // upstream show_3d_navigator, default on
  int m_navigatorBottomOffset = 0;     // stack above bottom overlays
  int m_navigatorHoverBox = -1;        // ImGuizmo overBox under the cursor
  QVector3D m_navigatorHoverFaceNormal;
  bool m_navigatorPressActive = false;
  bool m_navigatorDragging = false;
  QPointF m_navigatorPressPos;
  QPointF m_navigatorLastPos;
  QTimer *m_navigatorSnapTimer = nullptr;  // 40-frame snap interpolation
  bool m_cameraInteracting = false;
  QTimer *m_cameraSettleTimer = nullptr;
  QVector3D m_navigatorSnapDir;
  QVector3D m_navigatorSnapTarget;
  int m_navigatorSnapFramesLeft = 0;
  QPointF m_lastMousePosition;
  QPointF m_pressPosition;
  Qt::MouseButton m_dragButton = Qt::NoButton;
  QPointF m_contextPressPosition;
  bool m_contextPressActive = false;
  bool m_contextDragExceeded = false;
  bool m_contextToolCapturedAtPress = false;
  bool m_contextLayerEditingAtPress = false;
  int m_pressPickedSourceObjectIndex = -1;
  // SEL-MODIFIERS-RECT: click/drag modifier state. m_pressModifiers is
  // captured at press (upstream reads the live key state at LeftDown,
  // GLCanvas3D.cpp:4135-4142) and drives the release routing; the volume
  // index is only valid for Ctrl/Alt clicks (full ObjectPicking::pick hit).
  Qt::KeyboardModifiers m_pressModifiers = Qt::NoModifier;
  int m_pressPickedVolumeIndex = -1;
  // PER-INSTANCE-SEL: instance row captured with the press pick (same
  // single snapshot raycast; -1 = miss / object level).
  int m_pressPickedInstanceIndex = -1;
  bool m_rectSelectActive = false;
  QPointF m_rectSelectStart;
  QRectF m_selectionRubberBand;
  bool m_selectionRubberBandActive = false;
  bool m_cameraDirty = true;
  bool m_bedTextureDirty = true;   // v5.15 (BEDTEX): consumed by renderer synchronize

  // ── PLATEICONS-GL: bed icon atlas + ground quad batch ─────────────────────
  // Per-plate display states ({locked, custom, name}), rebuilt into an
  // atlas QImage + ground quad bytes on every change; the renderer pulls
  // them in synchronize() and draws them depth-tested on the bed plane
  // (upstream render_icons, PartPlate.cpp:1128-1230).
  QVariantList m_plateIconStates;
  QImage m_plateIconAtlas;
  QByteArray m_plateIconQuadBytes;
  quint32 m_plateIconQuadCount = 0;
  // Q2: three explicit gates replace the former single sync latch (and its
  // dead m_plateIconQuadsDirty sibling). m_plateIconAtlasDirty is the UI-side
  // raster gate consumed by buildPlateIconAtlas; the two sync latches are
  // consumed by RhiViewportRenderer::synchronize() and latch INDEPENDENTLY
  // so a hover swap re-uploads only the vertex batch -- the 2048x2048 atlas
  // QImage crosses the thread boundary only after a real re-raster, and its
  // GPU transfer is additionally keyed on the cacheKey seam
  // (PrepareSceneData::plateIconAtlasUploadDecision).
  bool m_plateIconAtlasDirty = false;      // raster gate (UI thread)
  bool m_plateIconAtlasSyncDirty = false;  // renderer pull latch: atlas image
  bool m_plateIconQuadSyncDirty = false;   // renderer pull latch: quad bytes
  // Current hover target: plateIndex/iconId, -1 when not hovering; px
  // carries the cursor position for the QML tooltip anchor.
  int m_hoverPlateIndex = -1;
  int m_hoverPlateIconId = -1;
  QPointF m_hoverPlateIconPx;
  QVariantMap m_plateIconHover;

  // Phase 69/70: gizmo drag state.
  // m_gizmoAxis: 0=none; Batch 4B scale handles extend the range to
  // 1..3 (+axis), 4..6 (-axis), 7..10 (uniform corners). Move/Rotate stay
  // 1..3. m_gizmoDragMode records WHICH gizmo owns the drag.
  int m_gizmoAxis = 0;
  int m_gizmoDragMode = GizmoMove;
  bool m_gizmoDragging = false;
  float m_gizmoDragStartT = 0.f;
  // UPSTREAM-SNAP: last T applied along the move-drag axis (raw, or
  // Shift-quantized against the fixed press anchor held in
  // m_gizmoDragStartT). The move delta emits against it so Shift toggling
  // mid-drag re-quantizes the absolute displacement instead of accumulating
  // rounded increments -- the move twin of the RG-R4-01 rotate contract.
  float m_gizmoMoveEmittedT = 0.f;
  float m_gizmoRotateStartAngle = 0.f;
  // RG-R4-01: last emitted (possibly snap-quantized) rotate angle, so band
  // re-entry never re-emits a jump.
  float m_gizmoRotateSnappedAngle = 0.f;
  // Batch 4B: the angle captured at rotate-drag begin -- the swept-angle
  // sector fan renders from here to the current angle while the drag runs
  // (m_gizmoRotateStartAngle advances with the drag, this one does not).
  float m_gizmoRotateSectorStart = 0.f;
  QVector3D m_gizmoDragCenter;
  // Batch 4B: hovered grabber handle (0 = none), updated by
  // updateGizmoHandleHover on hover moves and cleared on leave/drag start.
  int m_hoveredGizmoHandle = 0;
};
