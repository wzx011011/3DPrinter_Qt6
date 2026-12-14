#pragma once

#include <QColor>
#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QMatrix4x4>
#include <QPointer>
#include <QSet>
#include <QQuickRhiItem>
#include <QVariant>
#include <QVariantList>
#include <QVector>
#include <QVector3D>
#include <QVector4D>

#include <limits>
#include <memory>
#include <unordered_map>
#include <vector>

#include "core/rendering/PrepareSceneData.h"
#include "core/rendering/PreviewToolpathGeometry.h"
#include "core/rendering/SceneRenderStore.h"

namespace OWzx {
class TextureDisplacementPass; // B5-B preview-surface pass (friend below)
}
#include "core/rendering/GizmoGeometry.h"
#include "core/rendering/GizmoVertex.h"
#include "core/rendering/NavigatorCube.h"
#include "IRenderPass.h"
#include "RhiDeviceContext.h"

#include <rhi/qrhi.h>
#include <rhi/qshader.h>

class RhiViewport;

namespace OWzx
{
class BedGridPass;
class ModelMeshPass;
class GCodeToolpathPass;
class GizmoPass;
class OverlayPass;
} // namespace OWzx

// OWZX-BENCH (2026-11-09): per-frame render timing for the OWZX_FRAME_STATS=1
// benchmark mode. Written at the tail of RhiViewportRenderer::render(), read
// by the RhiViewport stats timer (gui-thread render loop, so no locking).
struct OwzxFrameStats
{
  mutable int frames = 0;
  mutable double renderSumMs = 0.0;
  mutable double maxMs = 0.0;
  // Fixed-bucket histogram (0.5 ms buckets, capped at 64 ms) — enough for
  // p50/p95 from the timer without storing per-frame samples.
  mutable int buckets[129] = {};
  double p50() const
  {
    if (frames == 0) return 0.0;
    const int target = frames / 2;
    int acc = 0;
    for (int i = 0; i < 129; ++i) {
      acc += buckets[i];
      if (acc >= target) return i * 0.5 + 0.25;
    }
    return maxMs;
  }
  double p95() const
  {
    if (frames == 0) return 0.0;
    const int target = (frames * 19 + 19) / 20; // ceil(0.95*N)
    int acc = 0;
    for (int i = 0; i < 129; ++i) {
      acc += buckets[i];
      if (acc >= target) return i * 0.5 + 0.25;
    }
    return maxMs;
  }
  void add(double ms)
  {
    ++frames;
    renderSumMs += ms;
    if (ms > maxMs) maxMs = ms;
    int idx = int(ms * 2.0);
    if (idx > 128) idx = 128;
    ++buckets[idx];
  }
  void reset() const
  {
    frames = 0;
    renderSumMs = 0.0;
    maxMs = 0.0;
    for (int &b : buckets) b = 0;
  }
};
inline OwzxFrameStats &owzxFrameStats()
{
  static OwzxFrameStats s;
  return s;
}

class RhiViewportRenderer : public QQuickRhiItemRenderer
{
  friend class OWzx::BedGridPass;
  friend class OWzx::ModelMeshPass;
  friend class OWzx::GCodeToolpathPass;
  friend class OWzx::GizmoPass;
  friend class OWzx::OverlayPass;
  friend class OWzx::TextureDisplacementPass; // B5-B preview surface pass
public:
  // Vertex layout is defined in core/rendering/GizmoVertex.h (shared with
  // the gizmo geometry builders so they can produce vertices without pulling
  // in this heavy header). Alias kept for call-site compatibility.
  using Vertex = GizmoVertex;
  // P15.8 (BOLDGRID) v2: GPU transport for the screen-space bolder grid
  // lines — both scene-space endpoints plus the (end, side) corner and the
  // baked color, 13 floats. The bold_line vertex shader expands these into
  // a constant-width pixel strip (upstream dashed_thick_lines GS contract).
  // `spacing` is the line's own grid pitch in mm (fine 10 / bolder 50), used
  // by the vertex shader to fade the set out when the projected line spacing
  // drops under the pixel budget (the grazing-angle strobe fix).
  struct BoldLineVertex
  {
    float p0x, p0y, p0z;
    float p1x, p1y, p1z;
    float end;
    float side;
    float r, g, b, a;
    float spacing;
    // QRhi vertex attributes have no Float1 format, so the spacing rides a
    // Float2 slot with this padding member.
    float pad = 0.0f;
  };
  struct PreviewDrawRange
  {
    quint32 firstVertex = 0;
    quint32 vertexCount = 0;
    // P17.2: true = extrusion prism spans (triangle topology), false = lines.
    bool triangles = false;
  };
  struct ModelGpuInstance
  {
    float world[16];
    float color[4];
    // Batch 4B: x = selected flag (upstream GLVolume::is_selected -- drives
    // the Fresnel rim contour in model_instanced.frag; the albedo lift is
    // baked CPU-side via the upstream brighten_color(1.25) port). y..w
    // reserved (hover/paint). Must stay zero for the pick thumbnail (flat
    // palette) and the preview ghost shells (resolveGhostColor path).
    float params[4];
  };
  static_assert(sizeof(ModelGpuInstance) == 96,
                "ModelGpuInstance must be 96 bytes (mat4 + vec4 + params vec4)");
  struct ChunkGpuEntry
  {
    std::unique_ptr<QRhiBuffer> posVb;
    quint32 posVbBytes = 0;
    std::unique_ptr<QRhiBuffer> lod0Ib;
    quint32 lod0IbBytes = 0;
    quint32 lod0IndexCount = 0;
    std::unique_ptr<QRhiBuffer> lod1Ib;
    quint32 lod1IbBytes = 0;
    quint32 lod1IndexCount = 0;
    bool watertight = false;
  };
  struct InstancedDrawGroup
  {
    quint64 chunkId = 0;
    quint32 firstInstance = 0;
    quint32 instanceCount = 0;
    bool useLod1 = false;
    bool backfaceCull = false;
  };
  struct TranslucentInstancedDraw
  {
    quint64 chunkId = 0;
    quint32 instanceIndex = 0;
    bool useLod1 = false;
    float viewDepth = 0.0f;
  };

  RhiViewportRenderer();
  ~RhiViewportRenderer() override;

protected:
  void initialize(QRhiCommandBuffer *cb) override;
  void synchronize(QQuickRhiItem *item) override;
  void render(QRhiCommandBuffer *cb) override;

private:
  void releaseResources();
  void releaseRenderPassDependentResources();
  void resetPreviewGpuState(bool keepCpuStaging);
  // S2 single rule: the ONLY consumer of the PrepareSceneData channel
  // registry. Given the routed channel bits, upload each pending channel
  // into one batch and return the bits whose upload settled (a failed
  // channel keeps its bit and retries next frame).
  quint32 uploadPendingChannels(QRhiResourceUpdateBatch *updates,
                                quint32 channels, quint32 dirtyFlags);
  // Pipeline/srb binding order helpers delegated to m_deviceContext.
  void resetPassBindings();
  void setPipeline(QRhiCommandBuffer *cb, QRhiGraphicsPipeline *ps,
                   QRhiShaderResourceBindings *srb = nullptr);
  void setSrb(QRhiCommandBuffer *cb, QRhiShaderResourceBindings *srb = nullptr);
  OWzx::RhiDeviceContext m_deviceContext;
  std::vector<std::unique_ptr<OWzx::IRenderPass>> m_passes;
  int m_lastCanvasType = -1;
  QPointer<RhiViewport> m_viewport; // B5-B: clip-matrix mirror target
  bool m_lastFilterActiveSources = false;
  bool ensurePipelines();
  bool ensurePipeline(std::unique_ptr<QRhiGraphicsPipeline> &pipeline,
                      QRhiGraphicsPipeline::Topology topology,
                      bool enableDepthWrite = true,
                      bool enableBlending = false,
                      QRhiShaderResourceBindings *srb = nullptr,
                      bool enableDepthTest = true);
  // P15.8 (BOLDGRID) v2: screen-space bolder grid lines (own shader pair +
  // blended pipeline + param UBO; see ensureBoldLinePipeline definition).
  bool ensureBoldLinePipeline();
  // Studio background gradient pass (runs at start of main render pass).
  bool ensureBgGradientResources(QRhiResourceUpdateBatch *updates);
  void uploadBgGradientUniform(QRhiResourceUpdateBatch *updates);
  void renderBackgroundGradient(QRhiCommandBuffer *cb);
  // Cached real-time soft ground contact shadow pass (0ms cost during orbit).
  bool ensureGroundShadowResources();
  bool ensureGroundShadowQuadPipeline();
  bool uploadGroundShadowSetup(QRhiResourceUpdateBatch *updates);
  void renderGroundShadowMapPass(QRhiCommandBuffer *cb, QRhiResourceUpdateBatch *updates);
  void renderGroundShadow(QRhiCommandBuffer *cb);
  void releaseGroundShadowResources();
  bool uploadSceneBuffers(QRhiResourceUpdateBatch *updates, quint32 dirtyFlags);
  bool uploadBedBuffers(QRhiResourceUpdateBatch *updates, quint32 dirtyFlags);
  bool uploadBedExcludeFillBuffer(QRhiResourceUpdateBatch *updates);
  bool uploadImexZoneFillBuffer(QRhiResourceUpdateBatch *updates);
  // v2.5.3 collision volumes (B2): prism faces + wireframe edges upload,
  // chained after the IMEX zone fills.
  bool uploadCollisionVolumeBuffers(QRhiResourceUpdateBatch *updates);
  bool uploadModelBuffer(QRhiResourceUpdateBatch *updates, quint32 dirtyFlags);
  bool uploadHighlightBuffer(QRhiResourceUpdateBatch *updates, quint32 dirtyFlags);
  bool uploadSequentialClearanceBuffers(QRhiResourceUpdateBatch *updates);
  void renderSequentialClearance(QRhiCommandBuffer *cb);
  bool uploadCutPlaneBuffers(QRhiResourceUpdateBatch *updates, quint32 dirtyFlags);
  bool uploadWipeTowerBuffer(QRhiResourceUpdateBatch *updates);
  // Phase 121 (PAINT-02/OV-03): parse m_paintOverlayData bytes -> GizmoVertex
  // (per-state color) -> ensureBuffer + uploadStaticBuffer. Reuses the mesh
  // pipeline (m_fillPipeline); no new shader/pipeline.
  bool uploadPaintOverlayBuffer(QRhiResourceUpdateBatch *updates);
  void renderPaintOverlay(QRhiCommandBuffer *cb);
  // Phase HOLLOW: drain-hole marker disc upload + render (translucent fill).
  bool uploadHollowMarkerBuffer(QRhiResourceUpdateBatch *updates);
  void renderHollowMarkers(QRhiCommandBuffer *cb);
  // AU-3: brim-ear point marker discs (same packed format as hollow).
  bool uploadBrimEarsMarkerBuffer(QRhiResourceUpdateBatch *updates);
  void renderBrimEarsMarkers(QRhiCommandBuffer *cb);
  bool uploadVariableLayerHeightOverlay(QRhiResourceUpdateBatch *updates);
  void renderVariableLayerHeightOverlay(QRhiCommandBuffer *cb);
  // v5.13: connector-pin marker upload + render (AdvancedCut gizmo).
  bool uploadAdvancedCutMarkerBuffer(QRhiResourceUpdateBatch *updates);
  void renderAdvancedCutMarkers(QRhiCommandBuffer *cb);
  // 5.2 batch B6: contour part overlay upload + render (translucent fill,
  // GizmoCut only). Same packed format as the marker streams; the VM emits
  // scene-frame triangles colored by part side.
  bool uploadCutContourOverlayBuffer(QRhiResourceUpdateBatch *updates);
  void renderCutContourOverlay(QRhiCommandBuffer *cb);
  // Phase 240 (GIZ-05): measure overlay line upload + render (line
  // pipeline, GizmoMeasure only). Parses m_measureOverlayData
  // ([int32 segmentCount][x,y,z pairs]) into GizmoVertex line soup.
  bool uploadMeasureOverlayBuffer(QRhiResourceUpdateBatch *updates);
  void renderMeasureOverlay(QRhiCommandBuffer *cb);
  // Phase 240 (GIZ-03): flatten hovered-facet highlight upload + render
  // (translucent fill pipeline, GizmoFlatten only). Parses
  // m_flattenHoverData ([int32 vertexCount][x,y,z triples]).
  bool uploadFlattenHoverBuffer(QRhiResourceUpdateBatch *updates);
  void renderFlattenHover(QRhiCommandBuffer *cb);
  // Phase 121 (PAINT-03/OV-05): translucent sphere cursor that follows the
  // mouse while a paint gizmo is active. Built from buildBrushSphereVertices.
  bool uploadBrushCursorBuffer(QRhiResourceUpdateBatch *updates);
  void renderBrushCursor(QRhiCommandBuffer *cb);
  // Phase 91 (ASMEXPLODE-02): yellow dashed connector guide lines between
  // originally-adjacent volumes of the same object on AssembleView when
  // ratio > 1.0 (matches shotScreen/装配页_爆炸.png).
  bool uploadAssemblyConnectorBuffer(QRhiResourceUpdateBatch *updates, quint32 dirtyFlags);
  void renderAssemblyConnectors(QRhiCommandBuffer *cb);
  // Phase 92 (ASMMEASURE-02): Assembly measurement overlay (white dashed
  // dimension line + arrowheads + teal value box) between the two selected
  // volumes. Gated to m_gizmoMode == GizmoAssemblyMeasure on CanvasAssembleView.
  bool uploadAssemblyMeasureBuffers(QRhiResourceUpdateBatch *updates, quint32 dirtyFlags);
  void renderAssemblyMeasureOverlay(QRhiCommandBuffer *cb);
  bool uploadCameraUniform(QRhiResourceUpdateBatch *updates);
  bool ensureGizmoPipeline();                                  // Phase 68
  bool uploadGizmoBuffer(QRhiResourceUpdateBatch *updates);   // Phase 68/70
  bool uploadSelectionCenterBuffer(QRhiResourceUpdateBatch *updates);
  // v5.15 (BEDTEX/MODELLIT): bed texture upload (image + quad) and the
  // per-face model normal upload for the lit pipeline.
  bool ensureBedTexturePipeline();
  // S2: channel uploads return true when the channel settled (uploaded, or
  // nothing left to do) so the dispatcher can clear its registry bit; false
  // keeps the bit pending for the next frame.
  bool uploadBedTexture(QRhiResourceUpdateBatch *updates);
  void renderBedTexture(QRhiCommandBuffer *cb);
  // ── PLATEICONS-GL (2026-10-10): bed-surface plate icon quads ─────────────
  // Upstream PartPlate::render_icons (PartPlate.cpp:1128-1230) draws the
  // per-plate icon column, index badge, and plate name as textured ground
  // quads (depth test on / write off, alpha blend). Reuses the bed-texture
  // vertex format and shaders with a dedicated atlas texture.
  bool ensurePlateIconPipeline();
  // Returns the subset of DirtyPlateIconAtlas|DirtyPlateIconQuads that
  // settled (the two halves pend independently).
  quint32 uploadPlateIcons(QRhiResourceUpdateBatch *updates);
  void renderPlateIcons(QRhiCommandBuffer *cb);
  bool ensureModelLitPipeline();
  // FIX5M-B3 (step 2, additive): per-batch world matrices for the
  // volume-local model path. One SRB with a dynamic-offset UBO
  // binding; unused until the indexed pipeline switches on.
  bool ensureBatchMatrixSrb();
  bool uploadBatchMatrixUbo(QRhiResourceUpdateBatch *updates);
  // O1 (TINT): per-batch pick/ghost color UBOs + the SRBs binding them.
  // ensureBatchTintSrbs rebuilds the SRBs whenever any referenced UBO
  // resized (a resized UBO invalidates the SRB -- the FIX5M-B3 lesson).
  bool uploadBatchTintUbos(QRhiResourceUpdateBatch *updates);
  bool ensureBatchTintSrbs();
  bool ensureGhostTintPipeline();
  bool ensureThumbnailTintPipeline();
  bool ensureThumbnailP3fPipeline();
  // FIX5M-B3 (step 3): indexed model pipeline (volume-local vertices +
  // shared IB + per-batch BatchBlock offsets). Armed by OWZX_B3_INDEXED=1
  // AND a volume-local scene; otherwise the existing path runs untouched.
  bool ensureModelP3IndexedPipeline();
  bool indexedModelPathActive() const;
  // P2 GPU-resident per-chunk instanced model path (zero monolithic VB/IB copy).
  bool instancedChunkPathActive() const;
  bool prepareInstancedModelFrame(QRhiResourceUpdateBatch *updates);
  void renderInstancedOpaqueModels(QRhiCommandBuffer *cb);
  void renderInstancedTranslucentModels(QRhiCommandBuffer *cb);
  void renderInstancedGhostModels(QRhiCommandBuffer *cb);
  void prepareInstancedThumbnailInstances(QRhiResourceUpdateBatch *updates, bool picking);
  void renderInstancedThumbnailModels(QRhiCommandBuffer *cb);
  void renderInstancedGroundShadowMapPass(QRhiCommandBuffer *cb, QRhiResourceUpdateBatch *updates);
  void releaseInstancedModelPipelines();
  void releaseInstancedModelResources();
  // FIX5M: P3 derivative-lit pipeline for the model pass (single binding,
  // no normal attribute -- normals from screen-space derivatives).
  bool ensureModelP3Pipeline();
  bool ensureModelP3BlendPipeline();
  // P15.2 (COLOR): blended clone of the lit pipeline for the translucent
  // model pass (blend on, depth write off).
  bool ensureModelLitBlendPipeline();
  void renderModelTranslucentPass(QRhiCommandBuffer *cb);
  // v5.16 (BEDMODEL/BEDTYPE-TEX)
  bool uploadBedModelMesh(QRhiResourceUpdateBatch *updates);
  void renderBedModel(QRhiCommandBuffer *cb);
  // P15.7 (AXES): origin arrows through the lit pipeline.
  void renderAxes(QRhiCommandBuffer *cb);
  // P15.5 (SINK): sinking-contour bands; hovered/displaced ranges draw
  // depth-unconditional (upstream glDepthFunc(GL_ALWAYS), 3DScene.cpp:1018).
  void renderSinkingContours(QRhiCommandBuffer *cb);
  void releaseBedTypeParts();
  bool prepareBedTypeParts(QRhiResourceUpdateBatch *updates);
  void renderBedTypeParts(QRhiCommandBuffer *cb);
  // ── B5-B (v2.5.3 texture displacement): preview surface pass ────────────
  // Shaded (lit displaced preview, relief shading + parallax march) and
  // UVCheck (procedural checker / distortion heatmap) over the TRUE
  // displaced preview mesh from TextureDisplacementService. The heavy
  // payload arrives through the C++ TexturePreviewBus into PrepareSceneData;
  // this pass uploads only the extracted flat vertex stream + the height
  // texture (R8) + the small PreviewBlock UBO. Zero vertices -> no draw.
  bool prepareTextureDisplacementPass(QRhiResourceUpdateBatch *updates);
  void renderTextureDisplacementPass(QRhiCommandBuffer *cb);
  void releaseTextureDisplacementResources();
  void renderSelectionCenter(QRhiCommandBuffer *cb);         // P15.11
  void renderSidebarHints(QRhiCommandBuffer *cb);
  void renderMoveGizmo(QRhiCommandBuffer *cb);                // Phase 68
  void renderRotateGizmo(QRhiCommandBuffer *cb);              // Phase 70
  void renderScaleGizmo(QRhiCommandBuffer *cb);               // Phase 70
  // Batch 4B: graduated rotate dial + swept sector (rebuild in prepare,
  // draw here) and the Emboss placement frame (GizmoEmboss = 12).
  void updateRotateDialBuffers(QRhiResourceUpdateBatch *updates);
  void renderRotateDial(QRhiCommandBuffer *cb);
  bool uploadEmbossFrameBuffer(QRhiResourceUpdateBatch *updates);
  void renderEmbossFrame(QRhiCommandBuffer *cb);
  void renderCutPlane(QRhiCommandBuffer *cb);                  // Phase 71
  void renderWipeTower(QRhiCommandBuffer *cb);                 // Phase 71
  bool ensureBuffer(std::unique_ptr<QRhiBuffer> &buffer,
                    quint32 byteSize,
                    quint32 &storedSize,
                    QRhiBuffer::UsageFlags usage);
  bool ensureDynamicBuffer(std::unique_ptr<QRhiBuffer> &buffer,
                           quint32 byteSize,
                           quint32 &storedCapacity,
                           QRhiBuffer::UsageFlags usage);
  bool ensurePaintOverlayPipeline();
  // v5.16 (NAVIGATOR): bottom-left 3D navigator cube (upstream
  // GLCanvas3D::_render_3d_navigator + ImGuizmo::ViewManipulate). Drawn in
  // overlay pixel space with a dedicated ortho UBO (no depth, blended).
  bool uploadNavigatorBuffer(QRhiResourceUpdateBatch *updates);
  void renderNavigator(QRhiCommandBuffer *cb);

  // ── Phase 26: Preview segment pipeline (D-26-01..04) + P1 GPU Instancing ──
  void parsePreviewSegments();
  void parsePreviewPackage();
  void buildPreviewInstancesFromPackage();
  bool ensurePreviewInstancedPipeline();
  bool ensurePreviewLinePipeline();
  bool ensurePreviewMarkerPipeline();
  bool uploadPreviewInstancedBuffers(QRhiResourceUpdateBatch *updates);
  bool updatePreviewUniformBuffer(QRhiResourceUpdateBatch *updates);
  bool uploadPreviewSegmentBuffer(QRhiResourceUpdateBatch *updates);
  void rebuildPreviewCap();  // P17.7: sequential-range cap quad
  QVector<PreviewDrawRange> computePreviewDrawRanges() const;
  quint64 computePreviewRangeCacheKey() const;

  // ── Phase 238 (PREV-02): tool marker ──
  // The 3D tool-position arrow (upstream GCodeViewer::SequentialView::Marker,
  // Marker::render GCodeViewer.cpp:306-330) rendered at markerX/Y/Z while
  // showMarker is true. The properties already existed on RhiViewport but the
  // renderer never consumed them; this closes the gap.
  bool uploadToolMarkerBuffer(QRhiResourceUpdateBatch *updates);
  bool uploadConflictPlaneBuffer(QRhiResourceUpdateBatch *updates);

  QVector<Vertex> buildSceneVertices(const QList<PrepareSceneData::Vertex> &source) const;
  QVector<Vertex> buildModelVertices(const QList<PrepareSceneData::ModelVertex> &source) const;
  QVector<Vertex> buildHighlightVertices() const;
  QShader loadShader(const QString &path) const;
  // v5.16 (BEDBOTTOM): upstream bed/plate bottom gate. GLCanvas3D passes
  // bottom = !camera.is_looking_downward() into _render_bed/_render_platelist
  // (GLCanvas3D.cpp:1912/1922); when the camera looks from below (or exactly
  // horizontal) the plate background, exclude areas, logo texture and bed
  // model are skipped so objects stay visible (PartPlate::render `if (!bottom)`,
  // Bed3D::render_system `if (!bottom)`). Only the grid remains, in
  // LINE_BOTTOM_COLOR (render_grid(true)).
  bool cameraLookingDown() const;

  // ── Phase 95 (THUMBCAP-01/02/03): offscreen thumbnail capture ──
  // Real QRhi texture readback replacing the solid-color stub. The thumbnail
  // is rendered into a separate single-sample offscreen QRhiTexture RT at the
  // requested size, then read back via QRhiResourceUpdateBatch::readBackTexture.
  // The request crosses GUI->render via synchronize() (mirroring the
  // m_fitRequestCount pattern); the QImage crosses back via a queued
  // QMetaObject::invokeMethod to RhiViewport::deliverThumbnail.
  bool ensureThumbnailRenderTarget(int size);
  void releaseThumbnailResources();
  void renderThumbnailPass(QRhiCommandBuffer *cb);
  void issueThumbnailReadback(QRhiResourceUpdateBatch *updates);
  void deliverCompletedThumbnail();
  // G-04: thumbnail variants (upstream Plater.cpp:12051-12094 renders the
  // main, no_light, top and picking families per plate; 0=main capture,
  // 1=picking per-object flat colors). no_light is served by the main
  // capture (the Qt6 pipeline is unlit end to end).
  enum ThumbnailVariant { ThumbnailMain = 0, ThumbnailPicking = 1 };
  void setThumbnailVariant(int variant) { m_thumbnailVariant = variant; }
  int m_thumbnailVariant = 0;
  // Phase 67: instance helper forwarding to the static testable one.
  QVector3D computeGizmoCenter() const;
  // P15.11 (MULTICENTER): the effective selection set -- every mirrored
  // selected source object index, or the back-compat single index when only
  // that legacy property is bound (e.g. the Assemble canvas). Consumers:
  // computeGizmoCenter, buildHighlightVertices, and the transform-gizmo /
  // selection-center draw gates.
  QList<int> effectiveSelectedSourceIndices() const;
  /// True when at least one render batch belongs to the current selection.
  /// Prevents stale selection indices from drawing transform gizmos at (0,0,0)
  /// on an empty bed or after switching plates.
  bool hasSelectedModelBatch() const;

  // PLATEICONS-GL: atlas + quad batch pulled from RhiViewport in synchronize.
  // Q2: atlas and quads pend independently (a hover swap re-uploads only the
  // vertex batch), and the atlas pixel transfer is gated through the
  // PrepareSceneData::plateIconAtlasUploadDecision seam: m_plateIconAtlasCacheKey
  // identifies the staged image, m_plateIconAtlasUploadedKey the pixels
  // actually resident in m_plateIconTexture -- equal keys + valid texture
  // skip the ~16.7MB uploadTexture.
  // S2: the two pending flags below are the RENDER-SIDE HALF of the
  // documented thread-handoff latch (RhiViewport::m_plateIconAtlasSyncDirty /
  // m_plateIconQuadSyncDirty): they say which half of the handoff is still in
  // flight. They are not the gate -- the upload gate is the
  // DirtyPlateIconAtlas / DirtyPlateIconQuads registry bit, armed from these
  // flags at the end of the synchronize pull (write must be read).
  QImage m_plateIconAtlasPending;
  quint64 m_plateIconAtlasCacheKey = 0;
  quint64 m_plateIconAtlasUploadedKey = 0;
  QByteArray m_plateIconQuadBytesSync;
  bool m_plateIconAtlasUploadPending = false;
  bool m_plateIconQuadUploadPending = false;
  std::unique_ptr<QRhiTexture> m_plateIconTexture;
  std::unique_ptr<QRhiSampler> m_plateIconSampler;
  std::unique_ptr<QRhiShaderResourceBindings> m_plateIconSrb;
  std::unique_ptr<QRhiGraphicsPipeline> m_plateIconPipeline;
  std::unique_ptr<QRhiBuffer> m_plateIconVertexBuffer;
  quint32 m_plateIconVertexByteCount = 0;
  quint32 m_plateIconVertexCount = 0;
  std::unique_ptr<QRhiBuffer> m_bedFillBuffer;
  std::unique_ptr<QRhiBuffer> m_bedExcludeFillBuffer;
  // IDEX/IQEX parallel zone fills (multi-nozzle batch B) — same translucent
  // pipeline as the exclude fills, own buffer so a mode switch rebuilds only
  // this stream.
  std::unique_ptr<QRhiBuffer> m_imexZoneFillBuffer;
  // v2.5.3 collision volumes (B2): translucent prism faces (Triangles,
  // translucent fill pipeline) + wireframe edges (Lines, translucent line
  // pipeline) — own buffers so a volumes edit rebuilds only these streams.
  std::unique_ptr<QRhiBuffer> m_collisionVolumeFaceBuffer;
  std::unique_ptr<QRhiBuffer> m_collisionVolumeEdgeBuffer;
  std::unique_ptr<QRhiBuffer> m_bedLineBuffer;
  // v5.16 (BEDBOTTOM): grid-only lines for below-horizon camera views
  // (upstream PartPlate::render_grid(true) LINE_BOTTOM_COLOR).
  std::unique_ptr<QRhiBuffer> m_bedBottomLineBuffer;
  // P15.8 (BOLDGRID): every-5th grid lines; the renderer expands each
  // PrepareSceneData::BoldLine to a screen-space strip in the bold_line
  // vertex shader (upstream render_grid second bolder draw,
  // PartPlate.cpp:909-911).
  std::unique_ptr<QRhiBuffer> m_bedBoldFillBuffer;
  // P15.8 (BOLDGRID) v3: fine grid lines share the bolder set's screen-space
  // strip pipeline (60% alpha keeps the hierarchy); the 1px bed line buffer
  // keeps only the border/contour. The thumbnail pass (separate Vertex-layout
  // pipeline) draws the fine grid as plain 1px lines from its own buffer.
  std::unique_ptr<QRhiBuffer> m_bedFineStripBuffer;
  std::unique_ptr<QRhiBuffer> m_thumbnailBedFineBuffer;
  // P15.5 (SINK): white bed-plane contour bands of sinking batches
  // (upstream GLVolume::SinkingContours, 3DScene.cpp:108-161).
  std::unique_ptr<QRhiBuffer> m_sinkingContourBuffer;
  // P15.7 (AXES): origin arrows (upstream Bed3D::Axes::render,
  // 3DBed.cpp:183-245) drawn with the lit pipeline + face normals.
  std::unique_ptr<QRhiBuffer> m_bedAxesVertexBuffer;
  std::unique_ptr<QRhiBuffer> m_bedAxesNormalBuffer;
  // P15.5 (SINK): depth-test-off clone of the fill pipeline for the
  // hovered/displaced contour ranges (glDepthFunc(GL_ALWAYS),
  // 3DScene.cpp:1018-1034).
  std::unique_ptr<QRhiGraphicsPipeline> m_sinkingAlwaysPipeline;
  // v5.16 (NAVIGATOR): overlay cube buffer. The cube is projected to world
  // space on the CPU and drawn with the verified scene translucent pipeline
  // (dedicated overlay SRB/UBO attempts produced no visible output on the
  // D3D11 runtime; see P13.6 in the migration tracker).
  std::unique_ptr<QRhiBuffer> m_navigatorFillBuffer;
  // v5.16 (HTLIMIT): ByObject clearance rings (upstream render_height_limit).
  std::unique_ptr<QRhiBuffer> m_bedLimitBuffer;
  std::unique_ptr<QRhiBuffer> m_modelVertexBuffer;
  std::unique_ptr<QRhiBuffer> m_highlightVertexBuffer;
  std::unique_ptr<QRhiBuffer> m_sequentialClearanceOutlineBuffer;
  std::unique_ptr<QRhiBuffer> m_sequentialClearanceFillBuffer;
  std::unique_ptr<QRhiBuffer> m_sequentialHeightFillBuffer;
  std::unique_ptr<QRhiBuffer> m_cameraUniformBuffer;
  std::unique_ptr<QRhiShaderResourceBindings> m_srb;
  // SHADER-PORT v6: per-draw variants of the shared camera UBO for the lit
  // draws whose upstream shader differs from the model volumes (gouraud):
  // the bed frame uses hotbed (outside mix toward WHITE, hotbed.fs:43) and
  // the axes use gouraud_light (no print-volume test; ungated type=-1,
  // 3DScene.cpp:260). Written by uploadCameraUniform, consumed by
  // renderBedModel / renderAxes; null variants fall back to m_srb.
  std::unique_ptr<QRhiBuffer> m_bedLitUniformBuffer;
  std::unique_ptr<QRhiShaderResourceBindings> m_bedLitSrb;
  std::unique_ptr<QRhiBuffer> m_axesLitUniformBuffer;
  std::unique_ptr<QRhiShaderResourceBindings> m_axesLitSrb;
  std::unique_ptr<QRhiBuffer> m_paintOverlayUniformBuffer;
  std::unique_ptr<QRhiShaderResourceBindings> m_paintOverlaySrb;
  std::unique_ptr<QRhiGraphicsPipeline> m_paintOverlayPipeline;
  std::unique_ptr<QRhiGraphicsPipeline> m_fillPipeline;
  std::unique_ptr<QRhiGraphicsPipeline> m_linePipeline;
  // Translucent cut/wipe/highlight pipelines test depth but do not write it,
  // and enable source-alpha blending so baked vertex alpha is visible.
  std::unique_ptr<QRhiGraphicsPipeline> m_translucentFillPipeline;
  std::unique_ptr<QRhiGraphicsPipeline> m_translucentLinePipeline;
  // Depth-test-disabled translucent overlay pipeline (e.g. NavigatorCube so
  // nearby 3D models never occlude the HUD ViewCube).
  std::unique_ptr<QRhiGraphicsPipeline> m_overlayTranslucentFillPipeline;
  // P15.8 (BOLDGRID) v2: screen-space bolder grid lines. Own pipeline (own
  // shader pair, blended, depth write off) + SRB: binding 0 = shared camera
  // UBO, binding 1 = bold line params (viewport px size, core width, aa
  // radius) written by uploadCameraUniform so resizes stay in sync.
  std::unique_ptr<QRhiGraphicsPipeline> m_boldLinePipeline;
  std::unique_ptr<QRhiShaderResourceBindings> m_boldLineSrb;
  std::unique_ptr<QRhiBuffer> m_boldLineParamBuffer;
  quint32 m_boldLineParamBufferBytes = 0;
  // v5.15 (BEDTEX): textured print-bed quad. Mirrors upstream PartPlate
  // render_logo_texture — the printer profile's bed_texture image drawn over
  // the plate background/grid, blended, depth test+write off. Separate SRB
  // because binding 1 carries the sampled texture.
  std::unique_ptr<QRhiGraphicsPipeline> m_bedTexturePipeline;
  std::unique_ptr<QRhiShaderResourceBindings> m_bedTextureSrb;
  std::unique_ptr<QRhiTexture> m_bedTexture;
  std::unique_ptr<QRhiSampler> m_bedTextureSampler;
  std::unique_ptr<QRhiBuffer> m_bedTextureVertexBuffer;
  QImage m_bedTextureImage;
  QString m_bedTexturePath;
  QString m_pendingBedTexturePath;
  // S2: the path-change content key of the documented bed-texture thread
  // handoff (RhiViewport::m_bedTextureDirty latch). The upload gate is the
  // DirtyBedTexture registry bit.
  bool m_bedTextureDirty = false;
  quint32 m_bedTextureVertexBytes = 0;
  quint32 m_bedTextureVertexCount = 0;
  // Studio viewport background gradient state.
  std::unique_ptr<QRhiBuffer> m_bgGradientVb;
  std::unique_ptr<QRhiBuffer> m_bgGradientUbo;
  std::unique_ptr<QRhiShaderResourceBindings> m_bgGradientSrb;
  std::unique_ptr<QRhiGraphicsPipeline> m_bgGradientPipeline;
  quint32 m_bgGradientVbBytes = 0;
  quint32 m_bgGradientUboBytes = 0;
  QColor m_bgGradientLastClearColor;
  bool m_bgGradientLastDark = false;
  bool m_bgGradientVbUploaded = false;
  bool m_bgGradientUboDirty = true;
  // Cached offscreen soft ground contact shadow map state (sampleCount=1 RT).
  std::unique_ptr<QRhiTexture> m_groundShadowTex;
  std::unique_ptr<QRhiRenderBuffer> m_groundShadowDepth;
  std::unique_ptr<QRhiTextureRenderTarget> m_groundShadowTarget;
  QRhiRenderPassDescriptor *m_groundShadowRpDesc = nullptr;
  std::unique_ptr<QRhiSampler> m_groundShadowSampler;
  std::unique_ptr<QRhiBuffer> m_shadowCameraUbo;
  quint32 m_shadowCameraUboBytes = 0;
  std::unique_ptr<QRhiShaderResourceBindings> m_shadowCasterSrb;
  QRhiBuffer *m_shadowCasterSrbMatrixUbo = nullptr;
  quint32 m_shadowCasterSrbMatrixBytes = 0;
  // Batch 4B: the world-space rect the cached shadow map covers (ACTIVE
  // plate + pad, uploadGroundShadowSetup). The shadow-map passes cull model
  // batches outside it so multi-plate scenes stop rasterizing off-plate
  // geometry into the 512px map.
  float m_shadowRectMinX = 0.0f;
  float m_shadowRectMaxX = 0.0f;
  float m_shadowRectMinZ = 0.0f;
  float m_shadowRectMaxZ = 0.0f;
  std::unique_ptr<QRhiGraphicsPipeline> m_shadowCasterPipeline;
  std::unique_ptr<QRhiBuffer> m_groundShadowQuadVb;
  quint32 m_groundShadowQuadVbBytes = 0;
  std::unique_ptr<QRhiShaderResourceBindings> m_groundShadowQuadSrb;
  std::unique_ptr<QRhiGraphicsPipeline> m_groundShadowQuadPipeline;
  bool m_groundShadowDirty = true;
  bool m_groundShadowValid = false;
  // v5.15 (MODELLIT): two-light gouraud pipeline for model meshes (upstream
  // gouraud.vs constants). Shares m_srb (camera UBO only) and reads a
  // parallel per-face-normal buffer alongside m_modelVertexBuffer.
  std::unique_ptr<QRhiGraphicsPipeline> m_modelLitPipeline;
  std::unique_ptr<QRhiBuffer> m_modelNormalBuffer;
  quint32 m_modelNormalBufferBytes = 0;
  bool m_modelLitEnabled = true;
  // FIX5M: P3 derivative-lit pipeline (model pass only; bedAxes keeps
  // the two-binding model_lit pipeline).
  QRhiGraphicsPipeline *m_modelP3Pipeline = nullptr;
  QRhiGraphicsPipeline *m_modelP3BlendPipeline = nullptr;
  QRhiShaderResourceBindings *m_modelP3Srb = nullptr;
  // P15.2 (COLOR): upstream _render_objects(Transparent) — translucent
  // modifier/negative volumes drawn after the opaque pass and the bed/plate,
  // depth-tested without depth writes, far-to-near by view-space depth
  // (3DScene.cpp:852-887). Same lit shaders; blend enabled, depth write off.
  std::unique_ptr<QRhiGraphicsPipeline> m_modelLitBlendPipeline;
  std::unique_ptr<QRhiBuffer> m_modelTranslucentBuffer;
  std::unique_ptr<QRhiBuffer> m_modelTranslucentNormalBuffer;
  quint32 m_modelTranslucentBufferBytes = 0;
  quint32 m_modelTranslucentNormalBufferBytes = 0;
  quint32 m_modelTranslucentVertexCount = 0;
  struct TranslucentBatchRange
  {
    quint32 firstVertex = 0;
    quint32 vertexCount = 0;
    QVector3D center;
  };
  QVector<TranslucentBatchRange> m_modelTranslucentBatches;
  // Per-batch draw base into the opaque model VB, aligned with
  // m_prepareScene.modelBatches(). Indexed mode keeps the full unique-vertex
  // stream (the shared IB's bases depend on it), so the entry is the batch's
  // own firstVertex; soup mode records the compacted position (translucent
  // batches are excluded from the opaque VB and carry 0 here -- the draw
  // loops skip them anyway).
  QList<quint32> m_batchOpaqueFirstVertex;
  // O2 (REGION UPLOAD): the per-batch state behind the last VB/IB upload --
  // a batch whose revision and layout match skips its byte range.
  QList<quint64> m_uploadedBatchRevisions;
  QList<quint32> m_uploadedBatchVertexCounts;
  QList<quint32> m_uploadedBatchIndexCounts;
  quint32 m_uploadedModelVertexCount = 0;
  QString m_extrudersColorsSignature;
  // FIX5M-B3 (step 2, additive): per-batch world-matrix UBO + SRB.
  std::unique_ptr<QRhiBuffer> m_batchMatrixUbo;
  quint32 m_batchMatrixUboBytes = 0;
  int m_batchMatrixCount = -1;
  QRhiShaderResourceBindings *m_batchMatrixSrb = nullptr;
  // O1 (TINT): per-batch uniform color UBOs + the SRBs that bind them. The
  // pick thumbnail and the preview ghost shell draw the model VB per batch
  // with a dynamic-offset tint instead of recolored vertex duplicates.
  std::unique_ptr<QRhiBuffer> m_batchPickTintUbo;
  quint32 m_batchPickTintUboBytes = 0;
  std::unique_ptr<QRhiBuffer> m_batchGhostTintUbo;
  quint32 m_batchGhostTintUboBytes = 0;
  std::unique_ptr<QRhiShaderResourceBindings> m_batchPickTintSrb;
  std::unique_ptr<QRhiShaderResourceBindings> m_batchGhostTintSrb;
  // Sizes the tint SRBs were built against (a resized UBO invalidates the
  // SRB that references it -- the FIX5M-B3 lesson).
  quint32 m_batchTintSrbMatrixBytes = 0;
  quint32 m_batchTintSrbPickBytes = 0;
  quint32 m_batchTintSrbGhostBytes = 0;
  std::unique_ptr<QRhiGraphicsPipeline> m_modelGhostTintPipeline;
  // FIX5M-B3 (step 3): shared index buffer + the indexed pipeline.
  std::unique_ptr<QRhiBuffer> m_modelIndexBuffer;
  quint32 m_modelIndexBufferBytes = 0;
  quint32 m_modelIndexCount = 0;
  QRhiGraphicsPipeline *m_modelP3IndexedPipeline = nullptr;
  // The SRB each batch pipeline was created with. A UBO resize makes
  // ensureBatchMatrixSrb/ensureBatchTintSrbs replace the SRB object; a
  // pipeline still holding the replaced SRB reads a dead resource, so the
  // ensure functions rebuild the pipeline when the captured pointer no
  // longer matches (importing a 3-object scene after a 1-object scene is
  // the trivial trigger).
  QRhiShaderResourceBindings *m_modelP3IndexedPipelineSrb = nullptr;
  QRhiShaderResourceBindings *m_modelGhostTintPipelineSrb = nullptr;
  QRhiShaderResourceBindings *m_thumbnailTintPipelineSrb = nullptr;
  QRhiShaderResourceBindings *m_thumbnailP3fPipelineSrb = nullptr;
  bool m_indexedPathArmed = true; // GPU-matrix indexed path (default ON; OWZX_B3_INDEXED=0 disables)
  bool m_indexedPathLatched = false;
  // P2 GPU-resident per-chunk cache + frustum-culled hardware instancing state.
  std::shared_ptr<const OWzx::SceneSnapshot> m_sceneSnapshot;
  bool m_cameraInteracting = false;
  bool m_chunkCacheDirty = true;
  bool m_instancedModelFrameDirty = true;
  const OWzx::SceneSnapshot *m_instancedLastSnapshotPtr = nullptr;
  quint64 m_instancedLastTopoRev = 0;
  quint64 m_instancedLastXformRev = 0;
  int m_instancedLastCanvasType = -1;
  bool m_instancedLastInteractiveLod = false;
  QMatrix4x4 m_instancedLastCameraMvp;
  QMatrix4x4 m_instancedLastCameraView;
  std::unordered_map<quint64, ChunkGpuEntry> m_chunkGpuCache;
  std::unique_ptr<QRhiBuffer> m_modelInstanceBuffer;
  quint32 m_modelInstanceBufferBytes = 0;
  std::unique_ptr<QRhiBuffer> m_thumbnailInstanceBuffer;
  quint32 m_thumbnailInstanceBufferBytes = 0;
  std::unique_ptr<QRhiBuffer> m_shadowInstanceBuffer;
  quint32 m_shadowInstanceBufferBytes = 0;
  QVector<ModelGpuInstance> m_frameModelInstances;
  QVector<ModelGpuInstance> m_thumbnailInstances;
  QVector<ModelGpuInstance> m_shadowInstances;
  QVector<InstancedDrawGroup> m_opaqueDrawGroups;
  QVector<TranslucentInstancedDraw> m_translucentDraws;
  QVector<InstancedDrawGroup> m_ghostDrawGroups;
  QVector<InstancedDrawGroup> m_thumbnailDrawGroups;
  QVector<InstancedDrawGroup> m_shadowDrawGroups;
  // Batch 3A ghost-shell state: user toggle (upstream GCodeViewer::Shells
  // visibility; the preview options panel toggle) and the raft top-z offset
  // the shells render at (PreviewRenderPackage::shellZOffsetMm -- upstream
  // SlicingParameters::object_print_z_min, GCodeViewer.cpp:3146-3155).
  bool m_showShells = true;
  float m_shellZOffsetMm = 0.f;
  float m_uploadedShellZOffsetMm = -1.f;
  std::unique_ptr<QRhiGraphicsPipeline> m_modelInstancedCullPipeline;
  std::unique_ptr<QRhiGraphicsPipeline> m_modelInstancedNoCullPipeline;
  std::unique_ptr<QRhiGraphicsPipeline> m_modelInstancedBlendPipeline;
  std::unique_ptr<QRhiGraphicsPipeline> m_modelInstancedGhostPipeline;
  std::unique_ptr<QRhiGraphicsPipeline> m_thumbnailInstancedPipeline;
  std::unique_ptr<QRhiShaderResourceBindings> m_shadowCasterInstancedSrb;
  std::unique_ptr<QRhiGraphicsPipeline> m_shadowCasterInstancedPipeline;
  // Monotonic revisions of the SceneSnapshot mirrored from SceneRenderStore.
  quint64 m_syncedSceneTopologyRevision = 0;
  quint64 m_syncedSceneTransformRevision = 0;
  quint64 m_parsedSceneContentKey = 0;
  int m_parsedPlateContext = -1;
  int m_parsedPlateCount = -1;
  QList<int> m_parsedActiveSources;
  quint64 m_uploadedSceneContentKey = 0;
  int m_uploadedPlateContext = -1;
  qint64 m_uploadedRecomposeGeneration = -1;
  qint64 m_uploadedBatchDataGeneration = -1;
  bool m_batchMatrixUboDirty = false;
  // Parsed filament colours (rgba 0..1, index 0 = extruder 1) mirrored from
  // RhiViewport::m_extrudersColors; consumed by the P15.1 tint and the
  // P17.5 ghost-shell tint.
  QList<QVector4D> m_extrudersColorsParsed;
  // v5.16 (BEDMODEL): printer bed_model STL drawn with the lit pipeline in
  // DEFAULT_MODEL_COLOR_DARK (upstream Bed3D::render_model).
  std::unique_ptr<QRhiBuffer> m_bedModelVertexBuffer;
  std::unique_ptr<QRhiBuffer> m_bedModelNormalBuffer;
  quint32 m_bedModelVertexBytes = 0;
  quint32 m_bedModelNormalBytes = 0;
  // PREVIEW-BEDTEX: top surface of the loaded bed STL in scene space (0
  // when no model), the hover plane the branded texture quad rides on.
  float m_bedModelTopY = 0.f;
  quint32 m_bedModelVertexCount = 0;
  QByteArray m_bedModelMeshBytes;
  bool m_bedModelUploaded = false;
  // ── Batch 4B: cached multi-plate bed model ──────────────────────────────
  // The STL byte stream is parsed ONCE per generation into
  // m_bedModelBasePositions (scene coords, no plate offset); the GPU vertex
  // buffer holds EVERY plate's re-centered copy with per-plate draw ranges.
  // m_bedModelBakeKey is the layout content key (BedSurfaceLayout::
  // bedModelBakeKey): a plate SWITCH keeps the key (and the buffers)
  // untouched -- only an STL change or a real layout change re-bakes.
  qint64 m_bedModelBaseGeneration = -1;
  QVector<float> m_bedModelBasePositions;
  quint64 m_bedModelBakeKey = 0;
  // S2 arm-side mirror: the bake key synchronize() last saw (separate from
  // the renderer-resident m_bedModelBakeKey the upload maintains, so an
  // armed channel never suppresses the renderer's own re-bake compare).
  quint64 m_syncedBedModelBakeKey = 0;
  QVector<int> m_bedModelPlateFirstVertex;
  QVector<int> m_bedModelPlateVertexCount;
  // Non-active plates' bed frames bind m_axesLitSrb (the existing ungated
  // print-volume variant UBO, type = -1) instead of the hotbed mix variant
  // -- the current plate's volume would white-wash frames sitting across
  // the grid; the ACTIVE plate keeps the hotbed mix through m_bedLitSrb.
  // S2: the current-plate grid offsets the bed-TYPE part quads were last
  // anchored with (per-instance change keys — the former function-level
  // statics s_lastBedModelOffX/Z were shared by every renderer instance,
  // violating the per-instance mirror contract). The bed MODEL no longer
  // depends on these (Batch 4B bakes all plates), only the BBL overlay
  // strips do.
  float m_lastBedModelGridOffsetX = 1e9f;
  float m_lastBedModelGridOffsetZ = 1e9f;
  // S2: generation mirrors of the heavy item payloads (protocol 1). The item
  // bumps them in its setters; synchronize() compares the counters instead
  // of memcmp-ing multi-megabyte byte arrays on the render thread.
  qint64 m_bedModelGeneration = 0;
  quint64 m_syncedPreviewRevision = 0;
  // v5.16 (BEDTYPE-TEX): BBL bed-type texture parts (upstream PartPlateList
  // bed_texture_info). One texture+pipeline per part (2-3 visible).
  struct BedTypePartGpu {
    std::unique_ptr<QRhiTexture> texture;
    std::unique_ptr<QRhiSampler> sampler;
    std::unique_ptr<QRhiShaderResourceBindings> srb;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline;
    std::unique_ptr<QRhiBuffer> vertexBuffer;
    quint32 vertexBytes = 0;
    quint32 vertexCount = 0;
  };
  QHash<QString, BedTypePartGpu *> m_bedTypePartGpu;
  // ── B5-B texture displacement preview GPU state (see the methods above).
  std::unique_ptr<QRhiGraphicsPipeline> m_textureDispShadedPipeline;
  std::unique_ptr<QRhiGraphicsPipeline> m_textureDispUvCheckPipeline;
  std::unique_ptr<QRhiShaderResourceBindings> m_textureDispShadedSrb;
  std::unique_ptr<QRhiShaderResourceBindings> m_textureDispUvCheckSrb;
  std::unique_ptr<QRhiBuffer> m_textureDispUniformBuffer;
  std::unique_ptr<QRhiBuffer> m_textureDispVertexBuffer;
  quint32 m_textureDispVertexBufferBytes = 0;
  quint32 m_textureDispUniformBufferBytes = 0;
  quint32 m_textureDispVertexCount = 0;
  quint64 m_textureDispPayloadRevision = 0;
  QByteArray m_textureDispHeightUpload; // grayscale pixels, revision-tagged
  QSize m_textureDispHeightSize;
  std::unique_ptr<QRhiTexture> m_textureDispHeightTexture;
  std::unique_ptr<QRhiSampler> m_textureDispHeightSampler;
  bool m_textureDispHeightTextureReady = false;
  // Colour mapping (upstream palette_count > 0): a 64-entry palette UBO and
  // an RGB888 texture carrying the source colour for the shaded preview.
  std::unique_ptr<QRhiBuffer> m_textureDispPaletteBuffer;
  quint32 m_textureDispPaletteBufferBytes = 0;
  std::unique_ptr<QRhiTexture> m_textureDispColorTexture;
  std::unique_ptr<QRhiSampler> m_textureDispColorSampler;
  QSize m_textureDispColorSize;
  bool m_textureDispColorReady = false;
  bool m_bedTypeActive = false;
  bool m_bedCaliActive = false;
  QString m_bedTypeImagesDir;
  int m_bedTypeIndex = -1;
  float m_bedTypePlateOffsetX = 0.0f;
  float m_bedTypePlateOffsetZ = 0.0f;
  // Phase 68: gizmo pipelines. Separate from m_fill/m_line because the gizmo
  // shader applies position*scale+center displacement. Lines for shafts,
  // triangles for cones/rings/boxes. No depth write so the gizmo stays
  // visible through objects (matches GL glClear(GL_DEPTH_BUFFER_BIT) before
  // each gizmo render).
  std::unique_ptr<QRhiGraphicsPipeline> m_gizmoLinePipeline;
  std::unique_ptr<QRhiGraphicsPipeline> m_gizmoTriPipeline;
  // Batch 4B: lit grabber-body pipeline (rhi_gizmo_lit shaders). The solid
  // triangle handles (move cones / rotate rings / scale +-axis + corner
  // boxes) gain directional shading + per-handle hover/drag recolor; the
  // line pipeline keeps the flat passthrough for shafts/connections.
  std::unique_ptr<QRhiGraphicsPipeline> m_gizmoLitTriPipeline;
  // Blended clone of the lit pipeline for the translucent swept-angle
  // rotate sector (depth test off, SrcAlpha blending, no depth write).
  std::unique_ptr<QRhiGraphicsPipeline> m_gizmoSweepPipeline;
  // Parallel per-triangle-vertex handle-id Float4 stream (binding 1 of the
  // lit pipeline), built once in uploadGizmoBuffer from the builder offsets.
  std::unique_ptr<QRhiBuffer> m_gizmoHandleIdBuffer;
  quint32 m_gizmoHandleIdBytes = 0;
  quint32 m_gizmoHandleIdVerts = 0;
  std::unique_ptr<QRhiBuffer> m_gizmoVertexBuffer;
  std::unique_ptr<QRhiBuffer> m_selectionCenterBuffer;
  std::unique_ptr<QRhiBuffer> m_cutPlaneFillBuffer;
  std::unique_ptr<QRhiBuffer> m_cutPlaneOutlineBuffer;
  std::unique_ptr<QRhiBuffer> m_wipeTowerBuffer;
  // Phase 121 (PAINT-02/OV-03): painted-facet overlay buffer. Reuses the mesh
  // pipeline (m_fillPipeline + GizmoVertex). Uploaded from m_paintOverlayData.
  std::unique_ptr<QRhiBuffer> m_paintOverlayBuffer;
  // Phase HOLLOW: drain-hole marker disc buffer (translucent fill pipeline).
  std::unique_ptr<QRhiBuffer> m_hollowMarkerBuffer;
  std::unique_ptr<QRhiBuffer> m_brimEarsMarkerBuffer;
  std::unique_ptr<QRhiBuffer> m_variableLayerHeightOverlayBuffer;
  std::unique_ptr<QRhiBuffer> m_advancedCutMarkerBuffer;  // v5.13
  std::unique_ptr<QRhiBuffer> m_cutContourOverlayBuffer;  // 5.2 B6
  // Phase 240 (GIZ-05): measure overlay line buffer (line pipeline).
  std::unique_ptr<QRhiBuffer> m_measureOverlayBuffer;
  // Phase 240 (GIZ-03): flatten hovered-facet highlight buffer (translucent
  // fill pipeline).
  std::unique_ptr<QRhiBuffer> m_flattenHoverBuffer;
  // Phase 121 (PAINT-03/OV-05): brush sphere cursor buffer (translucent).
  std::unique_ptr<QRhiBuffer> m_brushCursorBuffer;
  // Phase 91 (ASMEXPLODE-02): assembly connector guide-line buffer.
  std::unique_ptr<QRhiBuffer> m_assemblyConnectorBuffer;
  // Phase 92 (ASMMEASURE-02): Assembly measurement overlay buffers. The
  // dimension line uses the line pipeline (white GL_LINES dashes); the
  // arrowheads + teal value-box quad use the triangle pipelines (gizmo tri
  // for white arrowheads, translucent fill for the teal box). Drawn only when
  // m_gizmoMode == GizmoAssemblyMeasure on CanvasAssembleView.
  std::unique_ptr<QRhiBuffer> m_assemblyMeasureLineBuffer;
  std::unique_ptr<QRhiBuffer> m_assemblyMeasureTriBuffer;
  std::unique_ptr<QRhiBuffer> m_assemblyMeasureValueBuffer;
  bool m_gizmoVertexBufferUploaded = false;
  bool m_selectionCenterBufferUploaded = false;
  bool m_cutPlaneFillBufferUploaded = false;
  bool m_cutPlaneOutlineBufferUploaded = false;
  bool m_wipeTowerBufferUploaded = false;
  // Phase 121 (PAINT-02/OV-03): overlay + brush-cursor upload flags.
  bool m_paintOverlayBufferUploaded = false;
  // Phase HOLLOW: drain-hole marker disc upload flag.
  bool m_hollowMarkerBufferUploaded = false;
  bool m_brimEarsMarkerBufferUploaded = false;
  bool m_variableLayerHeightOverlayUploaded = false;
  bool m_advancedCutMarkerBufferUploaded = false;  // v5.13
  bool m_cutContourOverlayBufferUploaded = false;  // 5.2 B6
  // Phase 240 (GIZ-05/GIZ-03): overlay upload flags.
  bool m_measureOverlayBufferUploaded = false;
  bool m_flattenHoverBufferUploaded = false;
  bool m_assemblyConnectorBufferUploaded = false;
  bool m_assemblyMeasureLineBufferUploaded = false;
  bool m_assemblyMeasureTriBufferUploaded = false;
  bool m_assemblyMeasureValueBufferUploaded = false;
  bool m_gizmoPipelineCreated = false;
  quint32 m_gizmoVertexBufferBytes = 0;
  quint32 m_selectionCenterBufferBytes = 0;
  quint32 m_cutPlaneFillBufferBytes = 0;
  quint32 m_cutPlaneOutlineBufferBytes = 0;
  quint32 m_wipeTowerBufferBytes = 0;
  // Phase 121 (PAINT-02/OV-03): overlay + brush-cursor buffer byte sizes.
  quint32 m_paintOverlayBufferBytes = 0;
  quint32 m_hollowMarkerBufferBytes = 0;
  quint32 m_brimEarsMarkerBufferBytes = 0;
  quint32 m_variableLayerHeightOverlayBufferBytes = 0;
  quint32 m_variableLayerHeightOverlayVertexCount = 0;
  quint32 m_advancedCutMarkerBufferBytes = 0;  // v5.13
  quint32 m_cutContourOverlayBufferBytes = 0;  // 5.2 B6
  quint32 m_measureOverlayBufferBytes = 0;   // Phase 240 (GIZ-05)
  quint32 m_flattenHoverBufferBytes = 0;     // Phase 240 (GIZ-03)
  quint32 m_brushCursorBufferBytes = 0;
  quint32 m_assemblyConnectorBufferBytes = 0;
  quint32 m_assemblyMeasureLineBufferBytes = 0;
  quint32 m_assemblyMeasureTriBufferBytes = 0;
  quint32 m_assemblyMeasureValueBufferBytes = 0;
  GizmoGeometryOffsets m_moveGizmoOffsets;
  GizmoGeometryOffsets m_rotateGizmoOffsets;
  GizmoGeometryOffsets m_scaleGizmoOffsets;
  // ── Batch 4B: gizmo hover + rotate-dial state (mirrored from RhiViewport) ─
  // hoveredGizmoHandle: 0 = none, else the handle id convention of
  // GizmoGeometryOffsets (1..3 +axis, 4..6 -axis, 7..10 corners). Updated by
  // the viewport's hoverMoveEvent hit test and consumed through the shared
  // CameraBlock's gizmoFx vec4 (x = hovered, y = dragged) -- a UBO refresh,
  // never a static-buffer rebuild.
  int m_hoveredGizmoHandle = 0;
  int m_draggedGizmoHandle = 0;
  // Rotate-dial inputs mirrored from the viewport while a rotate drag runs:
  // the active ring axis, the sector start angle captured at drag begin, and
  // the current (possibly snap-quantized) drag angle. The dial/sector/spoke
  // vertex batches rebuild only when one of these changes.
  int m_gizmoRotateDialAxis = 0;
  float m_gizmoRotateSectorStart = 0.0f;
  float m_gizmoRotateDialAngle = 0.0f;
  bool m_gizmoRotateDialActive = false;
  // Dynamic dial batch (line ticks + spoke, then the blended sector fan).
  std::unique_ptr<QRhiBuffer> m_gizmoDialLineBuffer;
  quint32 m_gizmoDialLineBytes = 0;
  quint32 m_gizmoDialLineCount = 0;
  std::unique_ptr<QRhiBuffer> m_gizmoDialSectorBuffer;
  quint32 m_gizmoDialSectorBytes = 0;
  quint32 m_gizmoDialSectorCount = 0;
  int m_dialLastAxis = -2;
  float m_dialLastAngle = 0.0f;
  float m_dialLastSectorStart = 0.0f;
  bool m_dialLastActive = false;
  // ── Batch 4B: Emboss placement frame (GizmoEmboss = 12) ──
  std::unique_ptr<QRhiBuffer> m_embossFrameBuffer;
  quint32 m_embossFrameBytes = 0;
  quint32 m_embossFrameVertexCount = 0;
  bool m_embossFrameBufferUploaded = false;
  bool m_embossFrameDirty = true;
  // Dedicated world-space 0.75 mm selection-center sphere vertex count (drawn
  // with m_sinkingAlwaysPipeline so camera zoom never rebuilds the static
  // gizmo buffer).
  quint32 m_selectionCenterVertexCount = 0;
  quint32 m_sidebarHintVertexBase = 0;
  quint32 m_sidebarHintVertexCount = 0;
  QString m_sidebarField;
  bool m_uniformScale = true;
  // P15.11 (SIDEBAR-LOCAL-AXES): selected object's local-axis rotation
  // mirrored from RhiViewport::m_hintLocalRotation ({rx, ry, rz} degrees,
  // slic3r frame). Premultiplied into the sidebar hint vertices at upload.
  QVector3D m_hintLocalRotationDegrees{0.f, 0.f, 0.f};
  int m_coordinatesType = 0;
  QRhiRenderPassDescriptor *m_renderPassDescriptor = nullptr;
  // S2: m_sceneBuffersUploaded and the m_frameCount force window are retired
  // — the DirtySceneBuffers registry channel plus initialize()'s
  // seedMaskForCanvas() seeding carry both roles (first-upload guarantee and
  // swapchain-rebuild re-upload). The remaining *Uploaded flags are internal
  // residency/content guards read inside their upload functions.
  bool m_modelVertexBufferUploaded = false;
  bool m_highlightVertexBufferUploaded = false;
  bool m_pipelineFailed = false;
  quint32 m_bedFillBufferBytes = 0;
  quint32 m_bedExcludeFillBufferBytes = 0;
  quint32 m_imexZoneFillBufferBytes = 0;
  quint32 m_collisionVolumeFaceBufferBytes = 0;
  quint32 m_collisionVolumeEdgeBufferBytes = 0;
  quint32 m_bedLineBufferBytes = 0;
  quint32 m_bedBottomLineBufferBytes = 0;
  // P15.8 (BOLDGRID)/P15.5 (SINK)/P15.7 (AXES): derived bed geometry buffers.
  quint32 m_bedBoldFillBufferBytes = 0;
  quint32 m_bedFineStripBufferBytes = 0;
  quint32 m_thumbnailBedFineBufferBytes = 0;
  quint32 m_sinkingContourBufferBytes = 0;
  quint32 m_bedAxesVertexBufferBytes = 0;
  quint32 m_bedAxesNormalBufferBytes = 0;
  quint32 m_navigatorFillBufferBytes = 0;
  quint32 m_bedLimitBufferBytes = 0;
  quint32 m_modelVertexBufferBytes = 0;
  quint32 m_highlightVertexBufferBytes = 0;
  quint32 m_sequentialClearanceOutlineBytes = 0;
  quint32 m_sequentialClearanceFillBytes = 0;
  quint32 m_sequentialHeightFillBytes = 0;
  quint32 m_cameraUniformBufferBytes = 0;
  quint32 m_bedLitUniformBufferBytes = 0;
  quint32 m_axesLitUniformBufferBytes = 0;
  quint32 m_paintOverlayUniformBufferBytes = 0;
  quint32 m_bedFillVertexCount = 0;
  quint32 m_bedExcludeFillVertexCount = 0;
  quint32 m_imexZoneFillVertexCount = 0;
  quint32 m_collisionVolumeFaceVertexCount = 0;
  quint32 m_collisionVolumeEdgeVertexCount = 0;
  quint32 m_bedLineVertexCount = 0;
  quint32 m_bedBottomLineVertexCount = 0;
  quint32 m_bedBoldFillVertexCount = 0;
  quint32 m_bedFineStripVertexCount = 0;
  quint32 m_thumbnailBedFineVertexCount = 0;
  quint32 m_sinkingContourVertexCount = 0;
  quint32 m_bedAxesVertexCount = 0;
  // P15.5 (SINK): upload gates for the derived bed buffers.
  bool m_bedBoldFillBufferUploaded = false;
  bool m_sinkingContourBufferUploaded = false;
  bool m_bedAxesBuffersUploaded = false;
  // P15.4 (SELBOX): gizmo-drag state mirrored from RhiViewport in
  // synchronize(); upstream suppresses the selection outline while a gizmo
  // runs (if (!m_gizmos.is_running()), GLCanvas3D.cpp:7367).
  bool m_gizmoDragging = false;
  quint32 m_navigatorFillVertexCount = 0;
  // v5.16 (NAVIGATOR): cube state mirrored from RhiViewport in synchronize().
  // S2: the DirtyNavigator registry bit replaces the former per-frame
  // rebuild cache (m_navigatorLast* members + m_navigatorBufferUploaded
  // flag). It is armed from two sources: synchronize() compares the mirrored
  // local inputs (rect/hover/enabled), and uploadChannelsForCanvas projects
  // the camera feed (kCameraFeedMask — view/MVP/eye changes) onto the bit on
  // BOTH canvases, because uploadNavigatorBuffer consumes m_cameraView and
  // m_cameraMvp; a dispatched upload rebuilds unconditionally. A resize
  // re-arms it through the aspect-corrected camera MVP (the feed projection).
  bool m_navigatorEnabled = true;
  NavigatorCube::RectF m_navigatorRect;
  int m_navigatorHoverBox = -1;
  QVector3D m_navigatorHoverFaceNormal;
  quint32 m_bedLimitVertexCount = 0;
  quint32 m_modelVertexCount = 0;
  quint32 m_highlightVertexCount = 0;
  quint32 m_sequentialClearanceOutlineVertexCount = 0;
  quint32 m_sequentialClearanceFillVertexCount = 0;
  quint32 m_sequentialHeightFillVertexCount = 0;
  quint32 m_cutPlaneFillVertexCount = 0;
  quint32 m_cutPlaneOutlineVertexCount = 0;
  quint32 m_wipeTowerVertexCount = 0;
  // Phase 121 (PAINT-02/OV-03): overlay + brush-cursor vertex counts.
  quint32 m_paintOverlayVertexCount = 0;
  quint32 m_hollowMarkerVertexCount = 0;
  quint32 m_brimEarsMarkerVertexCount = 0;
  quint32 m_advancedCutMarkerVertexCount = 0;  // v5.13
  quint32 m_cutContourOverlayVertexCount = 0;  // 5.2 B6
  quint32 m_measureOverlayVertexCount = 0;   // Phase 240 (GIZ-05)
  quint32 m_flattenHoverVertexCount = 0;     // Phase 240 (GIZ-03)
  quint32 m_brushCursorVertexCount = 0;
  quint32 m_assemblyConnectorVertexCount = 0;
  quint32 m_assemblyMeasureLineVertexCount = 0;
  quint32 m_assemblyMeasureTriVertexCount = 0;
  quint32 m_assemblyMeasureValueVertexCount = 0;
  int m_canvasType = 0;
  // Phase 91 (ASMEXPLODE-02): explosion ratio mirrored from RhiViewport in
  // synchronize(). Drives the per-volume offset in buildModelVertices when the
  // active canvas is CanvasAssembleView. m_lastExplosionRatio forces a model
  // re-upload when the ratio changes (default 1.0 == no offset).
  float m_explosionRatio = 1.0f;
  float m_lastExplosionRatio = 1.0f;
  // Phase 138 (ASM-01): per-source-object assemble offset (GL X,Y,Z), mirrored
  // from RhiViewport::m_assembleOffsets in synchronize(). Applied as a per-object
  // translation in buildModelVertices on the CanvasAssembleView path.
  QVariantList m_assembleOffsets;
  // Phase 141 (DEBT-04): per-source-object assemble rotation (Euler XYZ, radians)
  // and scale (XYZ), mirrored from RhiViewport. Composed with the offset into the
  // per-source transform matrix below (v4.8 tech-debt closure: translate-only → full).
  QVariantList m_assembleRotations;
  QVariantList m_assembleScales;
  // Phase 138 (ASM-01): offset map keyed by sourceObjectIndex, built in
  // synchronize() by zipping m_assembleOffsets with the viewport's parallel
  // meshBatchSourceObjectIndices list. Consumed by buildModelVertices.
  QHash<int, QVector3D> m_assembleOffsetBySource;
  // Phase 141 (DEBT-04): full per-source assemble transform (translate * rotate *
  // scale), built in synchronize() from the three parallel lists. Empty entry =
  // identity (no compose). Applied to each vertex in buildModelVertices on the
  // CanvasAssembleView branch.
  QHash<int, QMatrix4x4> m_assembleTransformBySource;
  // 5.2 batch 3: hidden assemble volume set, rebuilt in synchronize() from
  // the viewport's assembleHiddenVolumeKeys. Consumed by the assemble render
  // pass (MODEL_HIDDEN_COL tint, GLCanvas3D.cpp:3107-3117); Prepare/Preview
  // canvases ignore it entirely.
  QSet<QPair<int, int>> m_assembleHiddenPairs;
  // Phase 92 (ASMMEASURE-02): the two selected source indices the overlay
  // annotates. Mirrored from RhiViewport in synchronize(); a change forces an
  // overlay re-upload. Default -1 = not set (nothing drawn).
  int m_assemblyMeasureSelectedA = -1;
  int m_assemblyMeasureSelectedB = -1;
  int m_assemblyMeasureLastSelectedA = -1;
  int m_assemblyMeasureLastSelectedB = -1;
  int m_meshBytes = 0;
  int m_previewBytes = 0;
  qint64 m_sceneGeneration = 0;
  qint64 m_modelGeneration = 0;
  PrepareSceneData m_prepareScene;
  QMatrix4x4 m_cameraMvp;
  QMatrix4x4 m_cameraView;      // v5.15 (MODELLIT): world->eye for gouraud lighting
  QColor m_clearColor = QColor(14, 20, 28);

  // ── Phase 67: Gizmo state read from RhiViewport in synchronize() ──
  // The viewport item owns gizmoMode/cutAxis/cutPosition as Q_PROPERTY values;
  // the renderer mirrors them here so render() (Phase 68+) can branch on them.
  // gizmoCenter is computed from the selection's union AABB midpoint via
  // GizmoCenter::fromSelectedIndices (src/core/rendering/GizmoCenter.h) over
  // every selected source object (P15.11 MULTICENTER), unit-tested
  // independently.
  int m_gizmoMode = 0;          // RhiViewport::GizmoMode (0=Move, 1=Rotate, 2=Scale, 5=Cut, ...)
  bool m_showSelectedOutline = true;
  int m_cutAxis = 2;            // 0=X, 1=Y, 2=Z (default Z)
  float m_cutPosition = 0.f;    // cut-plane offset along cutAxis (mm)
  bool m_cutPlaneFlipped = false; // upstream flip_cut_plane (GLGizmoCut.cpp:2604)
  // Phase 240 (GIZ-04): interactive cut-plane tilt (Euler XYZ degrees,
  // upstream GLGizmoCut3D m_rotation). Applied to the plane quad around its
  // on-axis center in uploadCutPlaneBuffers.
  float m_cutRotationX = 0.f;
  float m_cutRotationY = 0.f;
  float m_cutRotationZ = 0.f;
  QVector3D m_gizmoCenter;      // midpoint of ALL selected objects' union AABB; origin if no selection
  QVector3D m_cameraEye;        // Phase 68: camera position for gizmoScale computation
  // S2: m_cutPlaneDirty / m_wipeTowerDirty are the synchronize-local change
  // keys: set by the input compares, read at the end of synchronize() where
  // they arm the DirtyCutPlane / DirtyWipeTower registry channels, and reset
  // by their upload functions on success (so a failed upload retries with
  // the key still armed). They no longer decide render()-side gating.
  bool m_cutPlaneDirty = true;
  bool m_showWipeTower = false;
  float m_wipeTowerWidth = 10.f;
  float m_wipeTowerDepth = 10.f;
  float m_wipeTowerHeight = 50.f;
  float m_wipeTowerX = 100.f;
  float m_wipeTowerZ = 25.f;
  bool m_wipeTowerDirty = true;
  // Phase 109 (WTMESH-03/WM-04/WM-05): Option B real-mesh state mirrored from
  // RhiViewport in synchronize(). When m_wipeTowerHasRealMesh is true,
  // uploadWipeTowerBuffer builds the vertex buffer from m_wipeTowerMeshVertices
  // via buildWipeTowerMeshVertices (Option B); otherwise it falls back to
  // buildWipeTowerVertices (Option A, Phase 99 Frozen Decision 2 baseline).
  // The mesh vertices are flattened XYZ triples (libslic3r world frame); the
  // builder applies the upstream Y -> Qt Z transform. No libslic3r types cross
  // into the renderer.
  bool m_wipeTowerHasRealMesh = false;
  std::vector<float> m_wipeTowerMeshVertices;

  // ── Phase 121 (PAINT-02/PAINT-03): paint overlay + brush cursor state ──
  // Mirrored from RhiViewport in synchronize(). m_paintOverlayData is the byte
  // stream from EditorViewModel::paintOverlayData (world-transformed facets).
  // m_extrudersColors carries the MMU hex strings for ExtruderN coloring.
  // Brush fields drive the sphere cursor (position/color/radius).
  QByteArray m_paintOverlayData;
  quint64 m_paintOverlayGeneration = 0;
  qint32 m_paintOverlayModeLabel = 0;
  std::array<float, 4> m_paintPlane{};
  std::shared_ptr<const OWzx::SceneSnapshot> m_paintScene;
  std::shared_ptr<const std::vector<Vertex>> m_sectionFill;
  std::unique_ptr<QRhiBuffer> m_sectionBuffer;
  quint32 m_sectionBytes = 0;
  quint32 m_sectionCount = 0;
  bool m_paintOnOverhangsOnly = false;
  float m_paintOverhangAngle = 0.f;
  int m_mmuPaintTool = 0;
  double m_brushHeightRange = 0.2;
  QVector3D m_brushCursorWorldHit;
  QVector3D m_brushCursorWorldNormal{0.f, 1.f, 0.f};
  bool m_brushCursorHasHit = false;
  // Phase HOLLOW: drain-hole marker byte stream from
  // EditorViewModel::hollowMarkerData (world-space disc-fan GizmoVertex).
  QByteArray m_hollowMarkerData;
  QByteArray m_brimEarsMarkerData;  // AU-3: packed brim-ear disc vertices
  QVariantList m_variableLayerHeightOverlayData;
  QByteArray m_variableLayerHeightOverlayBytes;
  // v5.13: connector-pin marker byte stream from
  // EditorViewModel::advancedCutMarkerData.
  QByteArray m_advancedCutMarkerData;
  // 5.2 B6: contour part overlay bytes
  QByteArray m_cutContourOverlayData;
  // Phase 240 (GIZ-05): measure overlay line stream from
  // EditorViewModel::measureOverlayData.
  QByteArray m_measureOverlayData;
  // Phase 240 (GIZ-03): flatten hovered-facet stream from
  // EditorViewModel::flattenHoverData.
  QByteArray m_flattenHoverData;
  QByteArray m_sequentialClearanceOutline;
  QByteArray m_sequentialClearanceFill;
  QByteArray m_sequentialHeightFill;
  bool m_sequentialClearanceActive = false;
  // P15.11: true while the streams above hold the drag-time preview; selects
  // the upstream NO_FILL gray color and the during-draw visibility gate.
  bool m_sequentialClearancePreviewMode = false;
  QVariantList m_extrudersColors;
  float m_brushRadius = 2.0f;
  int m_brushCursorType = 1;     // 1=Sphere
  int m_paintState = 1;          // EnforcerBlockerType int
  int m_brushButtonState = 0;    // 0=hover, 1=left, 2=right, -1=hide

  // Preview segment pipeline state mirrored from SceneRenderStore.
  std::shared_ptr<const OWzx::PreviewPayloadSnapshot> m_previewSnapshot;
  quint64 m_syncedPreviewGeometryRevision = 0;
  QByteArray m_previewData;              // GCV1 payload (legacy fallback)
  int m_layerMin = 0;
  int m_layerMax = 0;
  int m_moveEnd = 0;
  bool m_showTravelMoves = true;
  int m_gcodeViewMode = 0;
  QVector<bool> m_roleVisibility;  ///< Per-role extrusion mask from RhiViewport (render-side skip).

  // P1 GPU Hardware-Instanced Preview state (96B per extrusion segment).
  // Batch 3A: the instance records, templates, layer-range table and UBO
  // packer live in core/rendering/PreviewToolpathGeometry so the pass and
  // the unit tests share one source of truth.
  using GpuToolpathInstance = OWzx::GpuToolpathInstance;
  using GpuPreviewLineInstance = OWzx::GpuPreviewLineInstance;
  using GpuPreviewMarkerInstance = OWzx::GpuPreviewMarkerInstance;
  using PreviewLayerRange = OWzx::PreviewLayerRange;
  using PreviewInstanceDrawRange = OWzx::PreviewInstanceDrawRange;

  bool m_previewInstancedMode = false;
  int m_previewTotalMoveCount = 0;
  QVector<GpuToolpathInstance> m_previewInstances;
  QVector<GpuPreviewLineInstance> m_previewLineInstances;
  QVector<GpuPreviewMarkerInstance> m_previewMarkerInstances;
  quint32 m_previewExtrusionInstanceCount = 0;
  quint32 m_previewLineInstanceCount = 0;
  quint32 m_previewMarkerInstanceCount = 0;
  // Per-layer contiguous instance range tables (tiny; retained while the
  // big instance staging vectors are released after the GPU upload).
  std::vector<PreviewLayerRange> m_previewExtrusionLayerRanges;
  std::vector<PreviewLayerRange> m_previewLineLayerRanges;
  std::vector<PreviewLayerRange> m_previewMarkerLayerRanges;
  bool m_previewInstancesReleased = false;
  bool m_previewInstanceBuffersUploaded = false;
  bool m_previewUniformDirty = true;
  bool m_previewTemplateUploaded = false;
  std::unique_ptr<QRhiBuffer> m_previewTemplateBuffer;
  std::unique_ptr<QRhiBuffer> m_previewTemplateIndexBuffer;
  quint32 m_previewTemplateBufferBytes = 0;
  quint32 m_previewTemplateIndexBytes = 0;
  std::unique_ptr<QRhiBuffer> m_previewMarkerTemplateBuffer;
  std::unique_ptr<QRhiBuffer> m_previewMarkerTemplateIndexBuffer;
  quint32 m_previewMarkerTemplateBufferBytes = 0;
  quint32 m_previewMarkerTemplateIndexBytes = 0;
  std::unique_ptr<QRhiBuffer> m_previewLineTemplateBuffer;
  quint32 m_previewLineTemplateBufferBytes = 0;
  std::unique_ptr<QRhiBuffer> m_previewInstanceBuffer;
  quint32 m_previewInstanceBufferBytes = 0;
  std::unique_ptr<QRhiBuffer> m_previewLineBuffer;
  quint32 m_previewLineBufferBytes = 0;
  std::unique_ptr<QRhiBuffer> m_previewMarkerBuffer;
  quint32 m_previewMarkerBufferBytes = 0;
  std::unique_ptr<QRhiBuffer> m_previewUniformBuffer;
  quint32 m_previewUniformBufferBytes = 0;
  std::unique_ptr<QRhiShaderResourceBindings> m_previewInstancedSrb;
  std::unique_ptr<QRhiGraphicsPipeline> m_previewInstancedPipeline;
  std::unique_ptr<QRhiGraphicsPipeline> m_previewLineInstancedPipeline;
  std::unique_ptr<QRhiGraphicsPipeline> m_previewMarkerInstancedPipeline;

  QVector<Vertex> m_previewVertices;     // expanded preview vertices (legacy fallback)
  struct PreviewDrawSpan {
    int layer;
    int move;
    quint32 vertexOffset;
    quint32 vertexCount;
    int role;  ///< Canonical libvgcode EGCodeExtrusionRole index for render-side filtering.
    // P17.2: true for extrusion segments expanded into the solid prism
    // (triangle topology, translucent fill pipeline), false for the 2-vertex
    // line segments (travel/retract/marker, line pipeline).
    bool triangles = false;
  };
  QVector<PreviewDrawSpan> m_previewDrawSpans;
  // P17.7: sequential-range cap (upstream SequentialRangeCap, GCodeViewer.hpp:
  // 509-520 / :3618-3690) — a quad capping the toolpath end at the current
  // move position while dragging. Rebuilt when moveEnd changes.
  // Q3 (CAP-GATE) protocol, unit-locked via
  // PrepareSceneData::previewCapUploadArmed in PrepareSceneDataTests:
  // synchronize() arms the DirtyPreviewCap registry channel ONLY through
  // that pure seam (a real moveEnd change, or a stale/missing GPU-side cap
  // such as renderer boot or a resetPreviewGpuState after a payload swap);
  // m_previewCapMoveEnd records the moveEnd the last rebuildPreviewCap()
  // ATTEMPT reflects (-1 = nothing resident, set by resetPreviewGpuState);
  // the S2 dispatcher settles the channel once the attempt's outcome
  // (uploaded cap, or "no cap buildable" with empty vertices) is final and
  // keeps it armed only to retry a failed buffer upload; an unbuildable
  // outcome also zeroes m_previewCapVertexCount so the stale previous cap
  // stops drawing. Never arm the channel unconditionally — that is exactly
  // the bug this protocol replaced.
  QVector<Vertex> m_previewCapVertices;
  int m_previewCapMoveEnd = -1;
  std::unique_ptr<QRhiBuffer> m_previewCapBuffer;
  quint32 m_previewCapBufferBytes = 0;
  quint32 m_previewCapVertexCount = 0;
  std::unique_ptr<QRhiBuffer> m_previewSegmentBuffer;
  quint32 m_previewSegmentBufferBytes = 0;
  quint32 m_previewSegmentVertexCount = 0;
  bool m_previewSegmentBufferUploaded = false;
  // PREVIEW-SOLID: opaque lit pipeline for extrusion prisms (upstream
  // render_toolpaths draws volume instances opaquely with gouraud lighting --
  // the solid-print look). Parallel normal buffer, index-aligned 1:1 with
  // m_previewVertices (3 floats per vertex; line-span vertices carry an
  // unused (0,1,0) filler).
  std::unique_ptr<QRhiGraphicsPipeline> m_previewLitPipeline;
  std::unique_ptr<QRhiBuffer> m_previewNormalBuffer;
  quint32 m_previewNormalBufferBytes = 0;
  QVector<float> m_previewNormals;       // CPU staging, 3 per preview vertex
  bool ensurePreviewLitPipeline();

  // ── Phase 238 (PREV-02): preview tool-marker GPU state ──
  // (The ghost shell no longer owns a vertex buffer: O1 (TINT) draws the
  // model VB per batch with the ghost tint UBO -- see m_batchGhostTintUbo.)
  // Batch 4A: the marker buffer holds the STATIC nozzle mesh built once at
  // the scene origin (tip at (0,0,0), body along +Y) -- playback/scrub
  // position updates NEVER touch it. The transform lives in
  // m_nozzleUniformBuffer (NozzleBlock, vec4 offset) and is refreshed with a
  // 16-byte updateDynamicBuffer whenever synchronize() sees the marker move;
  // m_nozzleSrb binds the shared camera UBO (binding 0) + the nozzle UBO
  // (binding 1) for the nozzle_marker.vert / model_lit.frag lit pipeline.
  std::unique_ptr<QRhiBuffer> m_toolMarkerBuffer;
  std::unique_ptr<QRhiBuffer> m_nozzleNormalBuffer;
  quint32 m_nozzleNormalBufferBytes = 0;
  quint32 m_toolMarkerBufferBytes = 0;
  quint32 m_toolMarkerVertexCount = 0;
  bool m_toolMarkerBufferUploaded = false;
  std::unique_ptr<QRhiGraphicsPipeline> m_nozzlePipeline;
  std::unique_ptr<QRhiShaderResourceBindings> m_nozzleSrb;
  std::unique_ptr<QRhiBuffer> m_nozzleUniformBuffer;
  quint32 m_nozzleUniformBufferBytes = 0;
  bool m_nozzleOffsetDirty = true;
  bool ensureNozzlePipeline();
  // Marker state mirrored from RhiViewport in synchronize() (PREV-02). The
  // last* fields detect position changes so the transform-only nozzle UBO
  // write fires when the tool actually moves (playback) or toggles -- the
  // static nozzle geometry is never rebuilt on a move.
  float m_markerX = 0.f;
  float m_markerY = 0.f;
  float m_markerZ = 0.f;
  bool m_showMarker = true;
  float m_lastMarkerX = std::numeric_limits<float>::lowest();
  float m_lastMarkerY = std::numeric_limits<float>::lowest();
  float m_lastMarkerZ = std::numeric_limits<float>::lowest();
  std::unique_ptr<QRhiBuffer> m_conflictPlaneFillBuffer;
  quint32 m_conflictPlaneFillBufferBytes = 0;
  quint32 m_conflictPlaneFillVertexCount = 0;
  std::unique_ptr<QRhiBuffer> m_conflictPlaneLineBuffer;
  quint32 m_conflictPlaneLineBufferBytes = 0;
  quint32 m_conflictPlaneLineVertexCount = 0;
  bool m_conflictPlaneBufferUploaded = false;
  bool m_conflictActive = false;
  float m_conflictHeightMm = 0.f;
  bool m_lastConflictActive = false;
  float m_lastConflictHeightMm = std::numeric_limits<float>::lowest();

  // Cache for computePreviewDrawRanges — the function is called every render
  // frame but its inputs (layer range, moveEnd, role visibility, span set)
  // change rarely. Without this, each idle frame re-traverses the full span
  // vector (can be millions of spans for large G-code). The cache is keyed by
  // a hash of all inputs; m_previewDrawSpans rebuild (parsePreviewSegments)
  // and span-set mutations invalidate it by resetting the key to 0.
  // Members are mutable because computePreviewDrawRanges is const.
  mutable quint64 m_previewRangeCacheKey = 0;
  mutable QVector<PreviewDrawRange> m_cachedPreviewRanges;
  mutable quint32 m_lastLoggedPreviewFirstVertex = std::numeric_limits<quint32>::max();
  mutable quint32 m_lastLoggedPreviewVertexCount = std::numeric_limits<quint32>::max();
  mutable int m_lastLoggedPreviewLayerLow = std::numeric_limits<int>::min();
  mutable int m_lastLoggedPreviewLayerHigh = std::numeric_limits<int>::min();
  mutable int m_lastLoggedPreviewMoveEnd = std::numeric_limits<int>::min();

  // ── Phase 27: Preview performance instrumentation (PERF-01) ──
  QElapsedTimer m_previewFrameTimer;
  // OWZX-BENCH: whole-render wall timer for the OWZX_FRAME_STATS histogram.
  QElapsedTimer m_renderStatsTimer;
  qint64 m_previewLastUploadMs = -1;
  qint64 m_previewLastFrameMs = -1;
  qint64 m_previewFirstFrameMs = -1;
  bool m_previewFirstFrameDone = false;

  // ── Phase 95 (THUMBCAP-01/02/03): offscreen thumbnail capture state ──
  // The offscreen RT is single-sample (sample count 1) so NO MSAA resolve is
  // needed at readback (frozen decision 2). It has its own render-pass
  // descriptor because the thumbnail pipelines cannot share the on-screen
  // renderTarget()'s RPD. The thumbnail pipelines reuse the same .qsb shaders
  // and vertex layout as m_fillPipeline/m_linePipeline but are separate
  // instances bound to the thumbnail RPD.
  std::unique_ptr<QRhiTexture> m_thumbnailTexture;
  std::unique_ptr<QRhiRenderBuffer> m_thumbnailDepthBuffer;
  std::unique_ptr<QRhiTextureRenderTarget> m_thumbnailRenderTarget;
  QRhiRenderPassDescriptor *m_thumbnailRenderPassDescriptor = nullptr;
  std::unique_ptr<QRhiGraphicsPipeline> m_thumbnailFillPipeline;
  std::unique_ptr<QRhiGraphicsPipeline> m_thumbnailLinePipeline;
  // Dedicated uniform buffer + SRB for the thumbnail pass (Phase 95 REVIEW W-2).
  // The thumbnail pass previously overwrote the shared m_cameraUniformBuffer's
  // MVP and relied on a next-frame refresh to restore the on-screen value. A
  // dedicated buffer + SRB removes that modify-restore coupling entirely: the
  // thumbnail pipelines bind m_thumbnailSrb (pointing at m_thumbnailUniformBuffer)
  // so the on-screen camera UBO is never touched by a capture.
  std::unique_ptr<QRhiBuffer> m_thumbnailUniformBuffer;
  std::unique_ptr<QRhiShaderResourceBindings> m_thumbnailSrb;
  quint32 m_thumbnailUniformBufferBytes = 0;
  // O1 (TINT): the pick thumbnail draws the model VB per batch with the
  // pick palette UBO (no recolored vertex duplicate).
  std::unique_ptr<QRhiGraphicsPipeline> m_thumbnailTintPipeline;
  std::unique_ptr<QRhiGraphicsPipeline> m_thumbnailP3fPipeline;
  std::unique_ptr<QRhiShaderResourceBindings> m_thumbnailP3fSrb;
  // Request mirror (copied from the item in synchronize()).
  bool m_thumbnailRequestPending = false;
  int m_thumbnailPlateIndex = 0;
  int m_thumbnailSize = 128;
  int m_thumbnailLastBuiltSize = 0;
  // Async readback state: readBackTexture completes on a later frame, so the
  // renderer polls m_thumbnailReadbackResult at the start of render() and
  // delivers the QImage only when data is populated.
  bool m_thumbnailReadbackInFlight = false;
  QRhiReadbackResult m_thumbnailReadbackResult;
  int m_thumbnailResultPlateIndex = 0;
  int m_thumbnailResultSize = 0;
  // Phase 208 (MIT-01 / Seam A): thumbnail readback batch deferred from the
  // frame in which the offscreen capture pass ran to the NEXT frame's on-
  // screen beginPass. The previous code issued cb->resourceUpdate() directly
  // on the bare command buffer after the thumbnail pass ended - the only
  // pass-external resourceUpdate in this file, and a plausible D3D12 0xC0000005
  // contributor. Holding the batch for one frame and merging it into the next
  // beginPass's 4th-argument batch keeps all resource updates folded into a
  // pass, matching QRhi's documented usage. Render-thread owned; QRhi does not
  // take ownership (the batch is returned to the pool via delete after merge).
  QRhiResourceUpdateBatch *m_pendingReadbackUpdates = nullptr;
  // Item pointer for the queued callback (QPointer survives item recreation
  // and nulls itself if the item is destroyed before the readback completes).
  QPointer<RhiViewport> m_viewportItem;
  // Camera snapshot copied during synchronize(); render() must not call into
  // the GUI-owned RhiViewport or its CameraController.
  QMatrix4x4 m_thumbnailCameraMvp;
  bool m_thumbnailCameraMvpValid = false;
};
