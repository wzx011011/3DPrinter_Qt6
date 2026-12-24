#pragma once

#include <QByteArray>
#include <QList>
#include <QMatrix4x4>
#include <QSize>
#include <QVariant>
#include <QVector4D>
#include <QtGlobal>
#include <QVector>

#include <memory>
#include <optional>
#include <QHash>

class PickingRaycaster;
namespace OWzx { struct SceneSnapshot; struct TexturePreviewRenderData; }

// ═══════════════════════════════════════════════════════════════════════════
// S2 (2026-10-14): the item↔renderer mirror contract — single point of truth
// ═══════════════════════════════════════════════════════════════════════════
// One RhiViewport (GUI thread) drives one RhiViewportRenderer (render
// thread). The renderer never calls into the item outside synchronize();
// everything render() consumes is a renderer-owned mirror written during
// synchronize(). Every cross-thread value transfer follows exactly one of
// three sanctioned change-detection protocols — a new channel picks one of
// these, never invents a fourth:
//
//   1. GENERATION (heavy payloads): the item bumps a qint64 counter in its
//      property setter (meshData → m_modelGeneration, scene bed shape →
//      m_sceneGeneration, previewData → m_previewDataGeneration, bed model
//      STL → m_bedModelGeneration); synchronize() compares the counter
//      (O(1)) and re-mirrors the payload only on a bump. Byte/byte compares
//      of multi-megabyte payloads on the render thread are forbidden.
//   2. CONTENT KEY (cheap payloads): small byte streams / scalars / lists
//      (overlay markers, clearance streams, gizmo fields, assemble lists,
//      marker floats) are compared directly in synchronize(). A content key
//      may only be used when a full compare is cheaper than the re-mirror it
//      guards.
//   3. DOCUMENTED LATCH (thread handoff only): when the GUI thread produces
//      an object asynchronously and synchronize() must pull exactly the
//      finished artifact (plate-icon atlas image + quad bytes, bed-texture
//      path, camera-dirty pulse, thumbnail request), the item side exposes a
//      boolean handoff latch that synchronize() consumes (resets) on pull.
//      A latch documents WHO hands WHAT to WHOM — it is not a generic dirty
//      flag, and it must not gate GPU uploads by itself.
//
// WRITE MUST BE READ: every mirror write lands in the S2 upload-channel
// registry below (markDirty). render() gates ALL uploads through one rule —
// read the registry once, allocate one batch, dispatch each pending channel,
// clear the bits that settled. There is no second gate list, no per-frame
// unconditional batch, and no first-N-frames window: a swapchain rebuild
// re-arms the registry through seedMaskForCanvas(). Payload writes go
// through the setters, which mark the payload bits (DirtyBed..DirtyCamera);
// renderer mirror writes mark their channel bits
// (DirtySceneBuffers..DirtyCameraUniform) directly on the renderer's
// m_prepareScene.
// ═══════════════════════════════════════════════════════════════════════════

class PrepareSceneData
{
public:
  struct Vertex
  {
    float x = 0.0f;
    float y = 0.0f;
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;

    bool operator==(const Vertex &other) const;
  };

  struct ModelVertex
  {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
  };

  // P15.8 (BOLDGRID): one bolder grid line in bed space. The renderer
  // expands each record into a screen-space strip in the bold_line vertex
  // shader (upstream dashed_thick_lines geometry shader contract); the
  // source carries only the line geometry.
  struct BoldLine
  {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 0.0f;
    float y1 = 0.0f;
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;

    bool operator==(const BoldLine &other) const;
  };

  struct ModelBounds
  {
    float minX = 0.0f;
    float minY = 0.0f;
    float minZ = 0.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;
    float maxZ = 0.0f;
  };

  struct ModelBatch
  {
    int renderObjectId = -1;
    int sourceObjectIndex = -1;
    int volumeIndex = -1;
    int instanceIndex = -1;
    int firstVertex = 0;
    int vertexCount = 0;
    // FIX-5M (indexed blob v3): the batch's triangle corner indices live in
    // the shared m_modelIndices stream. firstIndex/indexCount are the batch's
    // range there; a legacy v1/v2 (soup) batch has indexCount == 0 and its
    // triangles are still the implicit (firstVertex, vertexCount) runs.
    int firstIndex = 0;
    int indexCount = 0;
    ModelBounds bounds;
    // P15.2 (COLOR): alpha < 1 batches render in the second, depth-sorted
    // translucent pass (upstream _render_objects(Transparent)). Declared
    // after bounds so historical aggregate initializers keep compiling.
    bool translucent = false;
    // P15.3 (OUTOFBED): ProjectVolumeType int mirrored from the render
    // channels (0 = model part). Only model parts participate in the
    // outside-state check (upstream
    // shader_outside_printer_detection_enabled = is_model_part,
    // 3DScene.cpp:728). Trailing field keeps aggregate initializers valid.
    int volumeType = 0;
    // PREVIEW-GHOST-SHELL: upstream ModelVolume::extruder_id() for the batch
    // (0/absent when the render-channel arrays were not supplied). Consumed
    // by the preview ghost-shell pass to tint per volume
    // (update_colors_by_extruder, 3DScene.cpp:1216-1224). Trailing field.
    int extruderId = 0;
    // FIX5M-B3: this batch's index into the blob-aligned transform
    // channel; -1 for legacy blobs. Trailing field.
    int blobIndex = -1;
    // Cached volume-local AABB for O(1) world-bounds updates on drag frames
    // (avoids scanning millions of local vertices per mouse move).
    ModelBounds localBounds;
    bool hasLocalBounds = false;
  };

  // P15.3 (OUTOFBED): upstream PrintVolumeDetection (gouraud.fs:11-22),
  // expressed in the Qt scene frame (X=right, Y=up, Z=depth) consumed
  // directly by the model_lit fragment stage.
  struct PrintVolume
  {
    int type = -1; // 0 = rectangle, 1 = circle, -1 = disabled (gouraud.fs:13)
    // rect: (minX, minZ, maxX, maxZ); circle: (cx, cz, radius, 0)
    QVector4D xyData{0.0f, 0.0f, 0.0f, 0.0f};
    // height bounds on the Qt Y axis (upstream z_data: (min z, max z))
    float zMin = 0.0f;
    float zMax = 0.0f;
    // Per-extruder printable-height tint (pin 3DScene.cpp:1318-1328 +
    // gouraud.fs:285-290): active only when >1 extruder heights are
    // configured; heights[0]/[1] are the first two extruders' limits.
    // Inert (flag 0) for single-extruder printers, matching upstream's
    // pixel-identical single-extruder path.
    float extruderHeights[2] = {0.0f, 0.0f};
    bool extruderHeightTint = false;
  };

  // P15.5 (SINK): one bed-plane contour band range per sinking batch, into
  // sinkingContourVertices() (upstream GLVolume::SinkingContours, one band
  // model per volume, 3DScene.cpp:108-161).
  struct SinkingContourRange
  {
    int sourceObjectIndex = -1;
    int firstVertex = 0;
    int vertexCount = 0;
  };

  // ── S2 single dirty registry ─────────────────────────────────────────────
  // One word, two flag families:
  //  * payload bits (DirtyBed..DirtyCamera): WHAT scene data changed. Set by
  //    the setters, consumed as upload granularity by the scene/camera
  //    channels (uploadBedBuffers / uploadModelBuffer / uploadCameraUniform).
  //  * renderer channel bits (DirtySceneBuffers..DirtyCameraUniform): WHICH
  //    GPU upload channel is pending. Set by the renderer's synchronize()
  //    mirror writes / initialize() seeding, consumed ONLY through
  //    uploadChannelsForCanvas() by the single render() rule.
  // Camera motion feeds both the uniform and the navigator. Changes confined
  // to shader parameters (e.g. paint clipping) arm the uniform directly.
  enum DirtyFlag : quint32
  {
    DirtyNone = 0,
    // payload bits
    DirtyBed = 1u << 0,
    DirtyPlate = 1u << 1,
    DirtyMesh = 1u << 2,
    DirtyVisibility = 1u << 3,
    DirtyGpu = 1u << 4,
    DirtySelection = 1u << 5,
    DirtyCamera = 1u << 6,
    // renderer channel bits (S2 registry)
    DirtyPaintSection = 1u << 7,
    DirtySceneBuffers = 1u << 8,        // bed/model/highlight/assembly composite
    DirtyGizmoBuffer = 1u << 9,         // shared gizmo + selection-center + sidebar hints
    DirtyCutPlane = 1u << 10,
    DirtyWipeTower = 1u << 11,
    DirtyPaintOverlay = 1u << 12,
    DirtyBrushCursor = 1u << 13,
    DirtyHollowMarker = 1u << 14,
    DirtyAdvancedCutMarker = 1u << 15,
    DirtyMeasureOverlay = 1u << 16,
    DirtyFlattenHover = 1u << 17,
    DirtySequentialClearance = 1u << 18,
    DirtyPlateIconAtlas = 1u << 19,     // thread-handoff latch arms this
    DirtyPlateIconQuads = 1u << 20,     // thread-handoff latch arms this
    DirtyBedTexture = 1u << 21,
    DirtyBedModel = 1u << 22,
    DirtyBedTypeParts = 1u << 23,
    DirtyPreviewSegment = 1u << 24,
    DirtyToolMarker = 1u << 25,         // O1: DirtyGhostShell retired (the
                                        // ghost shells draw from the model
                                        // VB + the batch tint UBOs)
    DirtyPreviewCap = 1u << 26,         // Q3 seam arms this (was a boolean latch)
    DirtyNavigator = 1u << 27,
    DirtyCameraUniform = 1u << 28,      // direct shader edits or kCameraFeedMask
    DirtyBedBuffers = 1u << 29,         // PREVIEW-BED: bed vertex upload on the
                                        // preview canvas (derived from the
                                        // DirtyBed/DirtyPlate payload by routing)
    DirtyBrimEarsMarker = 1u << 30,     // AU-3: brim-ear point marker stream
    DirtyCutContourOverlay = 1u << 31,  // 5.2 B6: contour part overlay stream
  };

  // Registry layout constants (pure data, locked by static_asserts below and
  // exercised by PrepareSceneDataTests).
  static constexpr quint32 kScenePayloadMask =
      DirtyBed | DirtyPlate | DirtyMesh | DirtyVisibility | DirtyGpu
      | DirtySelection | DirtyCamera;
  // Payload bits whose change is reflected inside the camera UBO pack
  // (mvp/gizmoCenter/view/printVolume — uploadCameraUniform's feed). The
  // routing projects these bits onto EVERY channel that consumes the camera
  // state: the camera UBO AND the navigator cube (it re-projects its overlay
  // pixels through the inverse MVP, so an orbit must rebuild it). The
  // project-derived bits own no storage — the settle logic in render() keeps
  // these feed bits armed until every routed consumer succeeded.
  static constexpr quint32 kCameraFeedMask =
      DirtyCamera | DirtyGpu | DirtySelection | DirtyBed;
  // Payload bits whose change re-anchors the cut plane on the selected
  // object (uploadCutPlaneBuffers' legacy feed).
  static constexpr quint32 kCutPlaneFeedMask = DirtyMesh | DirtySelection | DirtyGpu;
  // Payload bits whose change re-anchors the bed-texture quad on the bed rect.
  static constexpr quint32 kBedTextureFeedMask = DirtyBed | DirtyGpu;
  // Every stored channel bit.
  static constexpr quint32 kRendererChannelMask =
      DirtySceneBuffers | DirtyGizmoBuffer | DirtyCutPlane | DirtyWipeTower
      | DirtyPaintSection | DirtyPaintOverlay | DirtyBrushCursor | DirtyHollowMarker
      | DirtyAdvancedCutMarker | DirtyMeasureOverlay | DirtyFlattenHover
      | DirtySequentialClearance | DirtyPlateIconAtlas | DirtyPlateIconQuads
      | DirtyBedTexture | DirtyBedModel | DirtyBedTypeParts
      | DirtyPreviewSegment | DirtyToolMarker
      | DirtyPreviewCap | DirtyNavigator | DirtyBedBuffers | DirtyBrimEarsMarker
      | DirtyCutContourOverlay | DirtyCameraUniform;
  // Channels routable per canvas family. Canvas values mirror
  // RhiViewport::CanvasType (equality is locked by static_assert in
  // RhiViewport.h — PrepareSceneData cannot include that header).
  static constexpr int kCanvasView3D = 0;
  static constexpr int kCanvasPreview = 1;
  static constexpr int kCanvasAssembleView = 2;
  static constexpr quint32 kSceneCanvasChannelMask =
      DirtySceneBuffers | DirtyGizmoBuffer | DirtyCutPlane | DirtyWipeTower
      | DirtyPaintSection | DirtyPaintOverlay | DirtyBrushCursor | DirtyHollowMarker
      | DirtyAdvancedCutMarker | DirtyMeasureOverlay | DirtyFlattenHover
      | DirtySequentialClearance | DirtyPlateIconAtlas | DirtyPlateIconQuads
      | DirtyBedTexture | DirtyBedModel | DirtyBedTypeParts | DirtyNavigator
      | DirtyBrimEarsMarker | DirtyCutContourOverlay | DirtyCameraUniform;
  static constexpr quint32 kPreviewCanvasChannelMask =
      DirtyPreviewSegment | DirtyToolMarker
      | DirtyPreviewCap | DirtyNavigator | DirtyBedBuffers | DirtyCameraUniform
      | DirtyBedTexture | DirtyBedModel | DirtyBedTypeParts;

  static_assert((kRendererChannelMask & kScenePayloadMask) == 0,
                "channel bits and payload bits must not collide");
  static_assert((kSceneCanvasChannelMask & ~kRendererChannelMask) == 0,
                "scene canvas mask must only name registry channels");
  static_assert((kPreviewCanvasChannelMask & ~kRendererChannelMask) == 0,
                "preview canvas mask must only name registry channels");

  // ── S2 pure routing/seeding seams (unit-locked, GPU-free) ────────────────
  // uploadChannelsForCanvas is THE render() gate: given the raw registry
  // word, return the channel bits this canvas must upload this frame. A
  // stored bit masked out for the canvas stays stored (harmless — a renderer
  // instance never changes canvas); payload bits are PROJECTED onto their
  // channel feeds (scene composite / camera / cut plane / bed-texture quad).
  static quint32 uploadChannelsForCanvas(int canvasType, quint32 dirtyFlags);
  // seedMaskForCanvas re-arms the registry after a swapchain rebuild: every
  // channel the canvas can route plus the full payload (the D3D12-safe
  // "first frame after initialize() re-uploads everything" guarantee of the
  // retired m_frameCount<=3 force window, expressed as registry state).
  static quint32 seedMaskForCanvas(int canvasType);

  PrepareSceneData();
  // PICK-BVH: movable, non-copyable. Moves are what keep scene builders
  // ergonomic without ever duplicating the (large) expanded vertex lists;
  // the shared_ptr member tolerates the incomplete raycaster type.
  PrepareSceneData(PrepareSceneData &&) = default;
  PrepareSceneData &operator=(PrepareSceneData &&) = default;

  void setBed(float widthMm,
              float depthMm,
              float originX,
              float originY,
              int shapeType,
              float diameterMm);
  void setShowBed(bool showBed);
  /// Upstream compute_colum_count (PartPlate.hpp:38): ceil(sqrt(count)).
  /// Public: the renderer bakes plate-grid offsets with the same formula.
  static int computePlateColumns(int plateCount);
  // P15.9 (PLATEANCHOR): per-plate grid offsets (upstream
  // PartPlate::compute_shape_position, PartPlate.cpp:3206: stride = bed size
  // * (1 + LOGICAL_PART_PLATE_GAP), PartPlate.cpp:53). Writes the scene X/Z
  // offsets of `plateIndex` relative to the bed origin. Callers add
  // their own bed origin. Shared by the bed geometry, the axes anchor, the
  // height-limit rings, the renderer's bed-type offset, and the RhiViewport
  // plateAnchors projection so every consumer uses one plate layout.
  static void plateGridOffset(int plateIndex, int plateCount,
                              float bedWidth, float bedDepth,
                              float &outOffsetX, float &outOffsetZ);
  // ── PLATEICONS-GL (2026-10-10): bed-surface plate icons ─────────────────
  // Upstream PartPlate::calc_vertex_for_icons / calc_vertex_for_number /
  // calc_vertex_for_plate_name_edit_icon (PartPlate.cpp:633-700, 3409-3422)
  // draws each plate's action icons as textured quads pinned to the bed
  // plane (GROUND_Z), so they move with the plate, deform with the camera
  // perspective, and are occluded by objects. One column at the plate's
  // max-X edge (overhanging gap-left outside the bed), descending from the
  // far edge; the index badge sits at the near-right corner; the rename
  // pencil sits right of the plate-name text at the far-left corner.
  // Qt scene frame: ground y=0, +Z toward the viewer; bedOriginY is the
  // plate's far (min-Z) edge (PrepareSceneData.cpp bed extents comment).
  enum class PlateIconId : int
  {
    Delete = 0,
    Orient = 1,
    Arrange = 2,
    Lock = 3,
    Settings = 4,
    MoveFront = 5,
    NameEdit = 6,
  };
  struct PlateIconRect
  {
    int plateIndex = 0;
    int iconId = 0;          // PlateIconId
    float x0 = 0, z0 = 0;    // min corner (ground plane)
    float x1 = 0, z1 = 0;    // max corner
  };
  // Upstream scale factor: bed_ext.size()(1) / 200 (PartPlate.cpp:639).
  static float plateIconScale(float bedDepth);
  // Upstream icon slots (PartPlate.cpp:3409-3422, single-extruder layout:
  // move-front takes slot 5; the dual-extruder filament-map slot is not
  // drawn). Returns the ground rect for one icon of one plate. iconId is a
  // PlateIconId value; the column slot follows the upstream index order
  // (Delete=0 ... MoveFront=5). plateCount feeds the grid column count, so
  // per-plate offsets stay consistent with the bed geometry.
  static PlateIconRect plateIconRect(int plateIndex, int plateCount,
                                     int iconId,
                                     float bedWidth, float bedDepth,
                                     float originX, float originY);
  // Upstream calc_vertex_for_plate_name_edit_icon (PartPlate.cpp:646-676):
  // 9-unit pencil right of the plate-name text at the far-left corner.
  static PlateIconRect plateNameEditRect(int plateIndex, int plateCount,
                                         float nameWidthWorldUnits,
                                         float bedWidth, float bedDepth,
                                         float originX, float originY);
  // Upstream calc_vertex_for_number #else branch (PartPlate.cpp:672-696):
  // index badge inset from the near-right corner.
  static PlateIconRect plateIndexBadgeRect(int plateIndex, int plateCount,
                                           float bedWidth, float bedDepth,
                                           float originX, float originY);
  // ── Q2 (PLATEICONS): pure decision seams for the icon pipeline ─────
  // The renderer must not hand-roll these conditions: the upload gate and
  // the hover early-exit are the two contracts that used to be "written but
  // never read" (m_plateIconAtlasCacheKey, hit-flag-only hover guard), and
  // both are permanently locked by PrepareSceneDataTests without a GPU.
  //
  // Atlas upload gate: pendingCacheKey identifies the atlas image staged by
  // the last synchronize(); uploadedCacheKey identifies the pixels actually
  // resident in the GPU texture. Equal keys + a valid same-sized texture
  // mean the 2048x2048x4 transfer can be skipped entirely.
  struct PlateIconAtlasUpload
  {
    bool recreateTexture = false;  // GPU texture missing or size mismatch
    bool uploadPixels = false;     // atlas pixels differ from the texture
  };
  static PlateIconAtlasUpload plateIconAtlasUploadDecision(
      quint64 pendingCacheKey, quint64 uploadedCacheKey,
      bool textureValid, const QSize &textureSize, const QSize &atlasSize);
  // Hover refresh gate: keyed on the hover TARGET (plate+icon; -1/-1 = not
  // hovering), not on the raw hit flag -- an empty-area mouse move is a
  // no-op instead of a full quad rebuild + sync-dirty latch.
  static bool plateIconHoverTargetChanged(int oldPlate, int oldIcon,
                                          bool hit, int newPlate, int newIcon);
  // ── Q3 (CAP-GATE): pure decision seam for the preview sequential-range
  // cap upload latch ──────────────────────────────────────────────────────
  // RhiViewportRenderer::synchronize() must not hand-roll this condition:
  // its former unconditional m_previewCapUploadPending = true neutered the
  // moveEnd change detection, so every preview frame with moveEnd > 0
  // re-ran rebuildPreviewCap's linear span scan (m_previewDrawSpans can hold
  // millions of spans) and re-uploaded the cap buffer even with the move
  // slider parked. The arm decision:
  //  - newMoveEnd != mirroredMoveEnd: the viewport's move position actually
  //    moved since the last synchronize() -> re-cap on the next frame;
  //  - newMoveEnd > 0 && lastCapMoveEnd != newMoveEnd: the GPU-side cap is
  //    missing or stale (renderer boot / first frame, resetPreviewGpuState
  //    after a payload swap or device reset dropped it to -1) even though
  //    moveEnd held still.
  // Inputs are the renderer's mirrors: mirroredMoveEnd is the last value
  // synchronize() stored (m_moveEnd); lastCapMoveEnd is the moveEnd the last
  // rebuildPreviewCap() attempt reflects (-1 = nothing resident).
  static bool previewCapUploadArmed(int newMoveEnd, int mirroredMoveEnd,
                                    int lastCapMoveEnd);
  void setPlateContext(int currentPlateIndex, int plateCount, const QList<int> &activeObjectIndices);
  void setMeshGeneration(qint64 generation);
  // P15.1/15.2 (COLOR): full render-channel form. batchVolumeTypes values are
  // ProjectVolumeType ints; extruderIds are upstream ModelVolume::extruder_id()
  // (1-based); extruderColors are the parsed filament_colour entries
  // (rgba 0..1, index 0 = extruder 1).
  // S3 (2026-10-14): batchWorldTransforms is the per-batch instance->world
  // transform channel (ProjectService::meshBatchInstanceTransforms, one
  // entry per blob batch). It is REQUIRED for the decomposed blob v2
  // (magic 'MDS2' -- volume-local geometry): a v2 blob without a covering
  // transform list fails the parse (fail-loud, never a silent identity
  // compose at the wrong place). Legacy world-baked blobs (v1) ignore it.
  void setModelMeshData(const QByteArray &meshData,
                        const QList<int> &batchSourceObjectIndices,
                        const QList<int> &batchVolumeIndices,
                        const QList<int> &batchInstanceIndices,
                        const QList<int> &activeSourceObjectIndices,
                        const QList<int> &batchVolumeTypes,
                        const QList<int> &batchExtruderIds,
                        const QList<int> &batchPrintableFlags,
                        const QList<QVector4D> &extruderColors,
                        const QList<QMatrix4x4> &batchWorldTransforms
                            = QList<QMatrix4x4>(),
                        bool expandIndexedToSoup = false,
                        bool composeWorld = true);
  // FIX-5M (indexed blob v3 'MDS3'): per batch [objectId][vertexCount]
  // [indexCount][xyz*vertexCount][uint32*indexCount]. Shared vertices +
  // corner indices; the parse composes each SOURCE vertex once (2.5M for a
  // 5M-face sphere instead of the v2 soup's 15M) and appends batch-relative
  // corner indices into m_modelIndices. Required covering transform list
  // (same contract as v2). Returns false on a malformed stream (the caller
  // clears the scene — same fail-loud contract).
  bool parseIndexedMeshV3(const QByteArray &meshData,
                          qsizetype offset,
                          qint32 batchCount,
                          bool composeWorld,
                          const QList<int> &batchSourceObjectIndices,
                          const QList<int> &batchVolumeIndices,
                          const QList<int> &batchInstanceIndices,
                          const QList<int> &activeSourceObjectIndices,
                          const QList<int> &batchVolumeTypes,
                          const QList<int> &batchExtruderIds,
                          const QList<int> &batchPrintableFlags,
                          const QList<QVector4D> &extruderColors,
                          const QList<QMatrix4x4> &batchWorldTransforms);
  // Direct ingestion from an immutable SceneSnapshot (Phase C zero-copy bus).
  // Reads directly from shared MeshChunk positions and pre-optimized indices
  // without MDS3 serialization, redundant meshopt_optimizeVertexCache, or
  // full-blob FNV-1a hashing.
  void setSceneSnapshot(const std::shared_ptr<const OWzx::SceneSnapshot> &snapshot,
                        const QList<int> &activeSourceObjectIndices,
                        bool filterByActiveSources,
                        const QList<QVector4D> &extruderColors,
                        bool expandIndexedToSoup = false,
                        bool composeWorld = true,
                        bool metadataOnly = false);

  // FIX-5M GPU transport bridge: expands the resident indexed scene into the
  // legacy corner-soup layout (vertex stream rebuilt through m_modelIndices,
  // batches remapped to corner ranges, index stream dropped). The render-side
  // scene opts in so every existing soup consumer (vertex pipelines, per-batch
  // recolor walks, contour/outside triangle walkers) keeps working unchanged;
  // the GUI-side picking scene stays indexed and lets the BVH dereference
  // corners through m_modelIndices. After expansion the batches are pure soup
  // (firstVertex/vertexCount corner ranges, indexCount == 0).
  void expandIndexedToSoupImpl();
  void setModelMeshData(const QByteArray &meshData,
                        const QList<int> &batchSourceObjectIndices,
                        const QList<int> &batchVolumeIndices,
                        const QList<int> &batchInstanceIndices,
                        const QList<int> &activeSourceObjectIndices)
  {
    setModelMeshData(meshData, batchSourceObjectIndices, batchVolumeIndices,
                     batchInstanceIndices, activeSourceObjectIndices,
                     QList<int>(), QList<int>(), QList<int>(),
                     QList<QVector4D>());
  }
  // Legacy v1 overload pair: hand-built world-baked blobs (tests, PerfBench).
  // A decomposed v2 blob fed through these fails the parse by design.
  void setModelMeshData(const QByteArray &meshData,
                        const QList<int> &batchSourceObjectIndices,
                        const QList<int> &activeSourceObjectIndices)
  {
    setModelMeshData(meshData, batchSourceObjectIndices,
                     QList<int>(batchSourceObjectIndices.size(), 0),
                     QList<int>(batchSourceObjectIndices.size(), 0),
                     activeSourceObjectIndices);
  }
  // S3: transform-only refresh of the resident decomposed scene. Recomposes
  // exactly the batches whose matrix changed (a one-object drag recomposes
  // that object's vertex range, not the scene), rebuilds the derived
  // world-space state (per-batch + scene bounds, sinking contours, outside
  // state, picking tree) and bumps instanceTransformGeneration. Inert on a
  // resident legacy blob (v1 bakes transforms into its vertices) and on an
  // unchanged list. THE S3 cheap path: no blob re-production, no re-parse --
  // the mesh blob itself is transform-free under the decomposed format.
  void setInstanceTransforms(const QList<QMatrix4x4> &batchWorldTransforms);
  // S3: how many accepted transform-channel revisions this scene reflects.
  qint64 instanceTransformGeneration() const { return m_instanceTransformGeneration; }
  // S3: true when the resident blob is decomposed (v2, volume-local +
  // transform channel); false for legacy world-baked blobs (v1).
  bool meshDecomposed() const { return m_meshDecomposedFormat; }
  // S3: the per-batch world transforms the resident scene was last composed
  // with (index-aligned with modelBatches()).
  const QList<QMatrix4x4> &batchWorldTransforms() const { return m_batchWorldTransforms; }
  // O1 (TINT): per-batch uniform color channels for the tint pipelines.
  // batchPickColors -- the pick-thumbnail palette (opaque alpha); drawn by
  // the thumbnail pick pass with a dynamic offset per batch, replacing the
  // recolored vertex duplicate. batchGhostColors -- the preview ghost shell
  // tint (extruder color + the upstream 0.5 alpha, negative alpha = the
  // never-drawn modifier sentinel). Both are index-aligned with
  // modelBatches() and rebuilt with the batches.
  const QList<QVector4D> &batchPickColors() const { return m_batchPickColors; }
  const QList<QVector4D> &batchGhostColors() const { return m_batchGhostColors; }
  // O2 (REGION UPLOAD): per-batch geometry revisions. A re-parse assigns
  // each batch a revision; a batch whose (sourceObject, volume) identity
  // and geometry bytes are unchanged from the previous parse INHERITS the
  // previous revision. Consumers (the renderer's per-batch upload skip)
  // compare against the revisions they last uploaded.
  const QList<quint64> &batchVertexRevisions() const { return m_batchVertexRevisions; }
  quint64 meshBatchDataGeneration() const { return m_batchDataGeneration; }
  void setSelectedSourceObjectIndex(int sourceObjectIndex);
  // P15.11 (MULTICENTER): ALL selected source object indices (upstream
  // Selection::get_bounding_box() unions every selected volume's bounds).
  // Consumers: the gizmo pivot, the white selection-center sphere, and the
  // white corner-tick highlight box all union across this list.
  void setSelectedSourceObjectIndices(const QList<int> &sourceObjectIndices);
  void setHoveredSourceObjectIndex(int sourceObjectIndex);
  // v5.16 (EXCLAREA): bed_exclude_area FLAT point stream [x1,y1,x2,y2,...]
  // (upstream coPoints; init_exclude_bounding_box groups every 4 points into
  // one rectangle). Bed-relative coordinates.
  void setBedExcludeAreas(const QVariantList &areas);
  const QVariantList &bedExcludeAreas() const { return m_bedExcludeAreas; }
  // v5.16 (HTLIMIT): upstream calc_height_limit/render_height_limit
  // (PartPlate.cpp:512-561/914) — ByObject plates draw clearance rings at
  // extruder_clearance_height_to_rod/_to_lid.
  void setHeightLimit(bool active, float heightToRod, float heightToLid);
  // P15.3 (OUTOFBED): print volume height clamp (upstream z_data =
  // {0, printable_height}, GLCanvas3D.cpp:7183/7189). Not yet plumbed from
  // the viewmodel, so the default is unbounded (FLT_MAX) which disables the
  // top-height darkening while the XZ boundary test stays exact.
  void setPrintableHeight(float height);
  // Per-extruder printable areas (pin extruder_printable_area groups):
  // QVariantList of flat [x1,y1,...] preset-coordinate point lists, one
  // per extruder. Drawn as plate outlines in the bed edge strip set.
  void setExtruderPrintableAreas(const QVariantList &areas);
  const QVariantList &extruderPrintableAreas() const { return m_extruderPrintableAreas; }
  // IDEX/IQEX parallel zone overlay (multi-nozzle batch B): list of
  // {x0,y0,x1,y1,kind} bed-local mm rects from EditorViewModel's
  // Slic3r::compute_imex_zone_layout call — kind "copy" | "mirror" |
  // "collision" | "margin" (ImexZoneLayout::copy_zones / mirror_zones /
  // collision_zones / margin_bands). Drawn per plate alongside the exclude
  // fills with the imex_viz_theme palette (upstream render_imex_zones,
  // PartPlate.cpp:1325-1417); an empty list (primary mode / non-IMEX
  // printers) renders nothing.
  void setImexParallelZones(const QVariantList &zones, const QString &vizTheme);
  const QVariantList &imexParallelZones() const { return m_imexParallelZones; }
  // v2.5.3 collision volumes (B2): resolved bed_exclude_volumes prisms from
  // EditorViewModel::refreshCollisionVolumes (the real upstream resolver
  // Slic3r::get_bed_excluded_regions_by_extruder). Each entry:
  // {points: [x1,y1,...] bed-local mm CCW polygon, zMin/zMax: mm heights,
  // extruder: 0-based owning nozzle}. Drawn as translucent grey prisms
  // (side walls + top cap, upstream PartPlate.cpp:2381 prism_color
  // .52/.52/.52/.38) with per-nozzle palette wireframe edges when the
  // payload carries more than one owning nozzle (upstream ownership colors,
  // PartPlate.cpp:2217-2224); collision volumes only — the legacy flat
  // bed_exclude_area keep-out keeps its EXCLAREA overlay. Empty list renders
  // nothing.
  void setCollisionVolumes(const QVariantList &volumes);
  const QVariantList &collisionVolumes() const { return m_collisionVolumes; }

  // ── B5-B (v2.5.3 texture displacement): preview surface extraction ──────
  // The heavy payload (displaced preview mesh, per-triangle paint flags,
  // corner UVs, decoded height field) arrives C++-side via the
  // TexturePreviewBus (RhiViewportSync pulls it in synchronize -- never
  // through QML). The LIGHT knobs (mode, ~12 uniform floats, resolved
  // target) ride the RhiViewport texturePreview* Q_PROPERTYs like the
  // collision-volume channel. Extraction produces the flat GL-world vertex
  // stream (pos3 + uv2 + weight1, 6 floats per vertex) the
  // TextureDisplacementPass uploads, and the std140 uniform block the
  // shaded/uvcheck shaders bind. Zero vertices when the mode is Off or no
  // payload is attached (bake committed / volume replaced / payload stale).
  void attachTexturePreviewPayload(
      const std::shared_ptr<const OWzx::TexturePreviewRenderData> &payload,
      quint64 revision);
  void setTexturePreviewSurface(int mode, const QVector<float> &uniforms,
                                int objectIndex, int volumeIndex);
  // 6 floats per vertex: GL-world position (3), texture uv (2), paint
  // weight (1). Empty when the preview surface is off.
  const QVector<float> &texturePreviewVertices() const { return m_texturePreviewVertices; }
  // std140 fragment/vertex uniform block matching TextureDisplacement*.vert/
  // .frag's PreviewBlock (see the .cpp extraction for the field order).
  struct TexturePreviewUniformBlock
  {
    float texAnchor[4] = {0, 0, 0, 0};       // xyz + hasPatchFrame (w)
    float patchCenter[4] = {0, 0, 0, 0};     // xyz + projectionMode (w)
    float patchAxis[4] = {0, 0, 1, 0};       // xyz + useVertexUv (w)
    float heightParams[4] = {0, 0, 0, 1};    // depth, tiling, rotationRad, texAspect
    float shadingParams[4] = {0, 0, 0, 8};   // invert, midlevel, uvCheckMode, checkerFreq
    float misc[4] = {0, 0, 0, 0};            // heightTexW, heightTexH, pad, pad
  };
  const TexturePreviewUniformBlock &texturePreviewUniformBlock() const
  {
    return m_texturePreviewUniformBlock;
  }
  // 64 palette entries as vec4 (sRGB RGB + count-in-w style padding), std140.
  // count <= 0 disables the shader lookup (the neutral-albedo path).
  struct TexturePaletteBlock
  {
    float colors[64][4] = {};
    float count = 0.0f;
    float pad[3] = {0, 0, 0};
  };
  const TexturePaletteBlock &texturePaletteBlock() const { return m_texturePaletteBlock; }
  quint64 texturePreviewRevision() const { return m_texturePreviewRevision; }
  quint64 texturePreviewGeometryGeneration() const { return m_texturePreviewGeometryGeneration; }
  quint64 texturePreviewSignature() const { return m_texturePreviewExtractedRevision; }
  const auto &texturePreviewPayload() const { return m_texturePreviewPayload; }
  int texturePreviewMode() const { return m_texturePreviewMode; }
  // The resolved preview target (which bus sample to pull / payload bound).
  int texturePreviewTargetObject() const { return m_texturePreviewObject; }
  int texturePreviewTargetVolume() const { return m_texturePreviewVolume; }
  // Per-extruder printable heights (pin extruder_printable_height),
  // sanitized like PartPlateList (missing/NaN/<=0 -> shared height): the
  // caller passes already-sanitized values; non-positive entries disable
  // the tint. Tint activates only with >1 heights (pin size()>1 gate).
  void setExtruderPrintableHeights(const QVector<float> &heights);
  const QVector<float> &extruderPrintableHeights() const { return m_extruderPrintableHeights; }
  void markCameraDirty();

  // ── S2 registry access (single render() rule + renderer mirror writes) ──
  // markDirty arms registry/payload bits (idempotent); clearDirtyFlags(mask)
  // settles exactly the handled bits so a failed channel stays pending while
  // its siblings' work is kept; takeDirtyFlags consumes the whole word (the
  // all-channels-settled fast path).
  void markDirty(quint32 flags);
  quint32 peekDirtyFlags() const;
  quint32 takeDirtyFlags();
  void clearDirtyFlags();
  // OWzx (2026-11-10, memory lever 2): drop the expanded model payload when
  // the owning canvas's generations move past this scene's build generation.
  // updatePickingScene() re-parses from the same mesh blob on the next
  // access, so this only discards data the rebuild would replace anyway
  // (~420MB expanded vertices + ~60MB indices + the BVH on a 5M scene).
  void releaseModelPayload();
  void clearDirtyFlags(quint32 mask);

  float bedWidth() const;
  float bedDepth() const;
  float bedOriginX() const;
  float bedOriginY() const;
  int bedShapeType() const;
  float bedDiameter() const;
  bool showBed() const;

  float fineGridSpacingMm() const;
  float coarseGridSpacingMm() const;

  int currentPlateIndex() const;
  int plateCount() const;
  const QList<int> &activeObjectIndices() const;
  qint64 meshGeneration() const;

  const QList<Vertex> &bedFillVertices() const;
  const QList<Vertex> &bedExcludeFillVertices() const;
  // v2.5.3 collision volumes (B2): translucent prism triangle faces
  // (side walls + top cap, upstream init_exclusion_volume_prism_model
  // PartPlate.cpp:1559-1613) and the wireframe edge line list (bottom loop +
  // top loop + verticals). Both empty when no collision volumes are
  // configured.
  const QList<ModelVertex> &collisionVolumeFaces() const
  {
    return m_collisionVolumeFaces;
  }
  const QList<ModelVertex> &collisionVolumeEdges() const
  {
    return m_collisionVolumeEdges;
  }
  // IDEX/IQEX parallel zone fill triangles (copy/mirror/collision/margin
  // rects; empty unless a parallel mode is active). Own translucent-fill
  // buffer, drawn after the exclude fills in BedGridPass.
  const QList<Vertex> &imexZoneFillVertices() const;
  const QList<Vertex> &bedLineVertices() const;
  // v5.16 (BEDBOTTOM): grid-only line set for below-horizon camera views
  // (upstream PartPlate::render_grid(true) draws the grid in
  // LINE_BOTTOM_COLOR while render_background/render_logo are skipped).
  const QList<Vertex> &bedBottomLineVertices() const;
  // P15.8 (BOLDGRID): every-5th grid line, one record per line in the plate
  // line color; the renderer expands it to a constant ~2px screen-space
  // strip (upstream render_grid draws the bolder line set a second time with
  // glLineWidth(2), PartPlate.cpp:909-911).
  const QList<BoldLine> &bedBoldLines() const;
  // P15.8 (BOLDGRID) v3: fine grid line records (same record format as the
  // bolder set, 60% alpha). The renderer expands these through the same
  // screen-space strip pipeline so the grid stops crawling while the camera
  // orbits; the 1px bedLineVertices keep only the border/contour.
  const QList<BoldLine> &bedFineLines() const;
  // BEDAUDIT v4: border/contour records (never-fade spacing) — the bed
  // outline also rides the analytic-AA strip pipeline; the 1px line buffer
  // keeps serving the thumbnail pass.
  const QList<BoldLine> &bedEdgeLines() const;
  // Per-extruder printable-area contours (separate sink so the Preview
  // canvas can exclude them: upstream draws extruder-only areas only on
  // the prepare PartPlate, never on the preview bed).
  const QList<BoldLine> &extruderAreaLines() const { return m_extruderAreaLines; }
  // P15.5 (SINK): white bed-plane contour bands of sinking batches
  // (upstream GLVolume::SinkingContours, 3DScene.cpp:108-161), split into
  // per-batch ranges so the renderer can draw hovered/displaced ranges
  // depth-unconditional (glDepthFunc(GL_ALWAYS), 3DScene.cpp:1018-1034).
  const QList<ModelVertex> &sinkingContourVertices() const;
  const QList<SinkingContourRange> &sinkingContourRanges() const;
  // P15.7 (AXES): origin arrows (X red / Y green / Z blue, upstream
  // Bed3D::Axes::render 3DBed.cpp:183-245) as lit-shader triangles.
  const QList<ModelVertex> &bedAxesVertices() const;
  const QList<ModelVertex> &bedLimitVertices() const;
  const QList<ModelVertex> &modelVertices() const;
  const QList<ModelBatch> &modelBatches() const;
  // FIX-5M (indexed blob v3): shared triangle-corner index stream. Empty for
  // legacy v1/v2 soup payloads (triangles are implicit vertex runs there).
  const QList<quint32> &modelIndices() const;
  // FIX5M-B3: true when the resident v3 payload keeps VOLUME-LOCAL
  // vertices (parse with composeWorld=false) -- per-batch world
  // matrices then live in the transform channel. False for world-
  // composed scenes and legacy v1/v2 blobs.
  bool meshVolumeLocal() const { return m_meshVolumeLocal; }
  // Triangle adapter: calls f(a, b, c) for every triangle of the batch,
  // indirection through m_modelIndices when the resident payload is indexed
  // v3, straight vertex runs for legacy soup. All triangle walkers (contours,
  // brute-force picking, outline rebuilds) consume through this so both
  // formats stay one source of truth.
  template <typename F>
  void forEachBatchTriangle(const ModelBatch &batch, F &&f) const {
    const int vertexTotal = int(m_modelVertices.size());
    if (batch.indexCount > 0) {
      const int end = batch.firstIndex + batch.indexCount;
      if (batch.firstIndex < 0
          || end > int(m_modelIndices.size()))
        return;
      const quint32 *idx = m_modelIndices.constData() + batch.firstIndex;
      for (int t = 0; t + 2 < batch.indexCount; t += 3) {
        const quint32 ia = idx[t], ib = idx[t + 1], ic = idx[t + 2];
        if (ia >= quint32(vertexTotal) || ib >= quint32(vertexTotal)
            || ic >= quint32(vertexTotal))
          continue;
        const ModelVertex &a = m_modelVertices[int(ia)];
        const ModelVertex &b = m_modelVertices[int(ib)];
        const ModelVertex &c = m_modelVertices[int(ic)];
        f(a.x, a.y, a.z, b.x, b.y, b.z, c.x, c.y, c.z);
      }
    } else {
      const int end = batch.firstVertex + batch.vertexCount;
      const int first = std::max(0, batch.firstVertex);
      if (end > vertexTotal)
        return;
      for (int i = first; i + 2 < end; i += 3) {
        const ModelVertex &a = m_modelVertices[i];
        const ModelVertex &b = m_modelVertices[i + 1];
        const ModelVertex &c = m_modelVertices[i + 2];
        f(a.x, a.y, a.z, b.x, b.y, b.z, c.x, c.y, c.z);
      }
    }
  }
  const ModelBounds &modelBounds() const;
  bool hasModelBounds() const;
  // PICK-BVH: BVH-accelerated nearest-triangle pick over the current model
  // batches -- the Qt6 counterpart of the upstream per-volume
  // GUI::MeshRaycaster AABB tree (MeshUtils.hpp:159). The tree is rebuilt
  // lazily on the first pick after every mesh revision (setModelMeshData /
  // clearModelGeometry drop it); input handling and nearest-hit semantics are
  // identical to ObjectPicking::pick. Returns null never: an empty scene
  // yields a valid-but-empty raycaster whose pick reports no hit.
  PickingRaycaster *pickingRaycaster();
  int selectedSourceObjectIndex() const;
  // P15.11 (MULTICENTER): full multi-selection index list (sorted).
  const QList<int> &selectedSourceObjectIndices() const;
  // PER-INSTANCE-SEL: instance row of the selected object the highlight +
  // gizmo pivot scope to (-1 = object level). Consumed by the highlight box,
  // gizmo center and the instanced-pass selection brighten.
  int selectedInstanceIndex() const { return m_selectedInstanceIndex; }
  void setSelectedInstanceIndex(int instanceIndex);
  int hoveredSourceObjectIndex() const;
  bool containsCurrentPlatePoint(float x, float z) const;
  // P15.3 (OUTOFBED): print volume uniforms for the current plate
  // (upstream m_volumes.set_print_volume, GLCanvas3D.cpp:7177-7205).
  const PrintVolume &printVolume() const;
  // P15.3 (OUTOFBED): true when any model-part instance of the current
  // plate is not fully inside the print volume (upstream
  // GLVolumeCollection::check_outside_state + _is_any_volume_outside,
  // 3DScene.cpp:1043-1171 / GLCanvas3D.cpp:7069-7090 — turns the viewport
  // background to the upstream error color).
  bool anyVolumeOutside() const;
  using InstancePlates = QHash<QPair<int, int>, int>;
  void setInstancePlates(const std::optional<InstancePlates> &plates);
  float printableHeight() const { return m_printableHeight; }

private:
  static float sanitizeExtent(float value, float fallback);
  static bool nearlyEqual(float left, float right);
  static bool sameObjectIndices(const QList<int> &left, const QList<int> &right);

  void rebuildBedGeometry();
  void rebuildPlateGeometry(int plateRow, int plateCol, float left, float top, bool selected);
  void clearModelGeometry();
  void updateModelBounds(const ModelVertex &vertex);
  // O1 (TINT): fills the per-batch pick/ghost color channels from the
  // resident batches (see the batchPickColors/batchGhostColors accessors).
  void rebuildBatchTintColors();
  // O2 (REGION UPLOAD): FNV-1a over a byte range (batch geometry hashing).
  static quint64 fnv1aHash(const char *data, qsizetype size, quint64 seed = 0);
  // PERF (scene_expand): the per-batch vertex walk specialized on the compose
  // mode so the hot loop carries no per-vertex compose branching (the S3
  // decomposed compose dispatched translate-only adds through two runtime
  // branches per vertex and regressed the stage-bench expand anchors). The
  // mirrored-instance (permuted) walk stays on its own runtime path -- rare
  // by contract. Defined in PrepareSceneData.cpp.
  template <bool ComposeTranslate, bool ComposeFull>
  static void expandBatchWalk(const char *batchBase, qsizetype vertexCount,
                              float tx, float ty, float tz,
                              const QMatrix4x4 &batchWorld, bool active,
                              float r, float g, float b, float a,
                              PrepareSceneData *self, ModelBatch *batch,
                              bool *batchHasBounds, bool *valid);
  static bool activeSourceContains(const QList<int> &activeSourceObjectIndices, int sourceObjectIndex);
  static quint32 colorForSourceObject(int sourceObjectIndex, float &r, float &g, float &b);
  void appendLine(float x1, float y1, float x2, float y2, float r, float g, float b, float a);
  void appendBottomLine(float x1, float y1, float x2, float y2);
  // P15.8 (BOLDGRID): ~2px-wide bolder grid line as a flat quad (two
  // triangles). Bottom-view twin: two parallel 1px lines (appendBottomLine).
  void appendBoldLine(float x1, float y1, float x2, float y2, float r, float g, float b);
  void appendRectFill(float left, float top, float right, float bottom,
                      float r, float g, float b, float a);
  void appendRectBorder(float left, float top, float right, float bottom,
                        float r, float g, float b);
  void appendExcludeFills(float plateLeft, float plateTop, bool selected);
  void appendImexZoneFills(float plateLeft, float plateTop);
  void appendExtruderAreaOutlines(float plateLeft, float plateTop);
  // v2.5.3 collision volumes (B2): translucent prism faces + wireframe edges
  // for the resolved payload, per plate grid slot.
  void appendCollisionVolumePrisms(float plateLeft, float plateTop);
  void rebuildHeightLimitGeometry();
  // P15.3 (OUTOFBED): print volume + per-instance outside state refresh
  // (bed shape and/or model batches changed).
  void updatePrintVolume();
  void recomputeOutsideState();
  // P15.5 (SINK): bed-plane contour band of one sinking batch.
  void appendSinkingContours(const ModelBatch &batch);
  // P15.5 (SINK) + S3: rebuild the full contour set from the resident
  // batches. Shared by the parse path and the S3 transform-only recompose
  // (sinking contact bands move with instance transforms).
  void rebuildSinkingContours();
  // S3: recompose one batch's vertex range in place into world coordinates
  // (matrix map + winding swap per triangle when det<0) and rebuild the
  // batch bounds. Returns the new bounds via outBounds.
  void recomposeBatchRange(ModelBatch &batch, const QMatrix4x4 &world,
                           bool swapWinding);
  // P15.7 (AXES): stilized arrow mesh along an axis (GLModel.cpp:850-932
  // stilized_arrow port), emitted as colored triangles.
  void appendArrow(const float origin[3], const float dir[3],
                   float stemLength, float r, float g, float b);
  void rebuildAxesGeometry();


  float m_bedWidth = 220.0f;
  float m_bedDepth = 220.0f;
  float m_bedOriginX = 0.0f;
  float m_bedOriginY = 0.0f;
  int m_bedShapeType = 0;
  float m_bedDiameter = 220.0f;
  bool m_showBed = true;

  QVariantList m_bedExcludeAreas;
  bool m_heightLimitActive = false;
  float m_heightToRod = 0.0f;
  float m_heightToLid = 0.0f;

  int m_currentPlateIndex = 0;
  int m_plateCount = 1;
  QList<int> m_activeObjectIndices;
  qint64 m_meshGeneration = 0;

  QList<Vertex> m_bedFillVertices;
  QList<Vertex> m_bedExcludeFillVertices;
  QList<Vertex> m_bedLineVertices;
  QList<Vertex> m_bedBottomLineVertices;
  // P15.8 (BOLDGRID): every-5th grid line records (screen-space expanded by
  // the renderer's bold_line pipeline).
  QList<BoldLine> m_bedBoldLines;
  // P15.8 (BOLDGRID) v3: fine grid line records (same screen-space strip
  // transport as the bolder set, at 60% alpha).
  QList<BoldLine> m_bedFineLines;
  // BEDAUDIT v4: border/contour records (never-fade).
  QList<BoldLine> m_bedEdgeLines;
  QList<BoldLine> m_extruderAreaLines;
  // P15.5 (SINK): white contour bands (Triangles) + per-batch ranges.
  QList<ModelVertex> m_sinkingContourVertices;
  QList<SinkingContourRange> m_sinkingContourRanges;
  // P15.7 (AXES): origin arrows (Triangles, lit pipeline).
  QList<ModelVertex> m_bedAxesVertices;
  QList<ModelVertex> m_bedLimitVertices;
  QList<ModelVertex> m_modelVertices;
  // FIX-5M (indexed blob v3): shared triangle-corner indices. Empty when the
  // resident blob is legacy v1/v2 soup (triangles are then implicit vertex
  // runs). uint32 keeps a 4B/tri corner — 5M faces = 60MB.
  QList<quint32> m_modelIndices;
  // FIX5M-B3: see meshVolumeLocal(). Only ever true for an indexed v3
  // scene parsed with composeWorld=false.
  bool m_meshVolumeLocal = false;
  QList<ModelBatch> m_modelBatches;
  ModelBounds m_modelBounds;
  bool m_hasModelBounds = false;
  // S3 (2026-10-14): decomposed-blob state. m_meshDecomposedFormat selects
  // the parse semantics of the resident blob; m_batchWorldTransforms is the
  // per-batch instance->world channel the world-space vertices were last
  // composed with (index-aligned with m_modelBatches); the generation counts
  // accepted transform-channel revisions ("transform 变更只 bump 变换通道
  // generation" -- S3 acceptance wording).
  bool m_meshDecomposedFormat = false;
  QList<QMatrix4x4> m_batchWorldTransforms;
  // O1 (TINT): per-batch pick/ghost tint channels (see the accessors above).
  QList<QVector4D> m_batchPickColors;
  QList<QVector4D> m_batchGhostColors;
  // The extruder palette the resident parse colored batches with (stashed
  // from setModelMeshData; the ghost tint channel resolves ids against it).
  QList<QVector4D> m_extruderColorsForTints;
  // O2 (REGION UPLOAD): per-batch geometry revisions (aligned with
  // m_modelBatches) + the identity-keyed hash map that lets a re-parse
  // inherit revisions for unchanged batches.
  QList<quint64> m_batchVertexRevisions;
  quint64 m_batchDataRevisionCounter = 0;
  quint64 m_batchDataGeneration = 0;
  // identity key -> (geometry hash, last revision)
  QHash<quint64, QPair<quint64, quint64>> m_batchGeometryHashes;
  qint64 m_instanceTransformGeneration = 0;
  int m_selectedSourceObjectIndex = -1;
  // PER-INSTANCE-SEL: instance row of the selected object (-1 = object level).
  int m_selectedInstanceIndex = -1;
  // P15.11 (MULTICENTER): every selected source object (sorted ascending).
  QList<int> m_selectedSourceObjectIndices;
  int m_hoveredSourceObjectIndex = -1;
  quint32 m_dirtyFlags = DirtyNone;
  // P15.3 (OUTOFBED): print volume + per-instance outside state.
  PrintVolume m_printVolume;
  bool m_anyVolumeOutside = false;
  std::optional<InstancePlates> m_instancePlates;
  float m_printableHeight = 0.0f; // 0 = unbounded top clamp
  QVariantList m_extruderPrintableAreas;
  QVector<float> m_extruderPrintableHeights;
  // IDEX/IQEX parallel zone rects ({x0,y0,x1,y1,kind}) + selected viz theme;
  // the fill triangles live in m_imexZoneFillVertices, rebuilt with the bed
  // geometry.
  QVariantList m_imexParallelZones;
  QString m_imexVizTheme;
  QList<Vertex> m_imexZoneFillVertices;
  // v2.5.3 collision volumes (B2): resolved prism payload + the derived
  // translucent faces / wireframe edges (rebuilt with the bed geometry).
  QVariantList m_collisionVolumes;
  QList<ModelVertex> m_collisionVolumeFaces;
  // B5-B: texture-displacement preview surface (C++-only payload; see the
  // setters above for the channel contract).
  void extractTexturePreviewSurface(bool geometryChanged);
  std::shared_ptr<const OWzx::TexturePreviewRenderData> m_texturePreviewPayload;
  quint64 m_texturePreviewRevision = 0;
  int m_texturePreviewMode = 0;          // TexturePreviewMode
  QVector<float> m_texturePreviewUniforms; // light knob vector from the VM
  int m_texturePreviewObject = -1;
  int m_texturePreviewVolume = -1;
  QVector<float> m_texturePreviewVertices;
  TexturePreviewUniformBlock m_texturePreviewUniformBlock;
  TexturePaletteBlock m_texturePaletteBlock;
  quint64 m_texturePreviewGeometryGeneration = 0;
  quint64 m_texturePreviewExtractedRevision = 0;
  QList<ModelVertex> m_collisionVolumeEdges;
  // PICK-BVH: lazily built ray over the model batches; dropped whenever the
  // mesh geometry is rebuilt (clearModelGeometry). shared_ptr (not
  // unique_ptr) so the implicitly-defined, inline destructor works in every
  // TU with PickingRaycaster incomplete.
  std::shared_ptr<PickingRaycaster> m_pickingRaycaster;
  std::shared_ptr<const OWzx::SceneSnapshot> m_metadataOnlySnapshot;
};
