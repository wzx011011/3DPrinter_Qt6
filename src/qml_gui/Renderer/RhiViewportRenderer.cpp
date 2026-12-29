#include "FrameTiming.h"
#include "RhiViewportRenderer.h"
#include "RhiViewport.h"
#include "passes/RenderPasses.h"
#include "core/rendering/AssemblyMeasureGeometry.h"
#include "core/rendering/GizmoGeometry.h"
#include "core/rendering/GizmoMath.h" // S4: gizmoWorldScale single source
#include "core/rendering/PaintEngine.h"

#include <QDebug>
#ifdef Q_OS_MACOS
#include <malloc/malloc.h>
#endif
#include <QFile>
#include <QHash>
#include <QPainter>
#include <QQuaternion>
#include <QSvgRenderer>

#include <algorithm>
#include <cmath>
#include <atomic>
#include <cstddef>

// Phase 207 (REPRO-01): env-gated structured render diagnostics. Enable with
// OWZX_RHI_TRACE=1 to emit a tagged log line per render() milestone so the
// D3D12 0xC0000005 crash frame can be located without a native debugger. The
// gate is read once and cached; release builds with the env unset emit zero
// overhead.
namespace {
bool rhiTraceEnabled()
{
  static const bool enabled = qEnvironmentVariableIsSet("OWZX_RHI_TRACE");
  return enabled;
}
void rhiTrace(const char *milestone)
{
  if (rhiTraceEnabled())
    qInfo("[RHI-TRACE] %s", milestone);
}
// Q3: the preview frame timings and the preview draw-range line are
// diagnostics, not chatter. They used to print unconditionally during
// playback ([RHI-PERF] every preview frame; [RHI] preview ranges on every
// moveEnd tick), so a playback session cost a log line + string formatting
// per frame. Default-off exactly like rhiTrace above -- deliberately an env
// flag rather than a QLoggingCategory because main_qml.cpp REPLACES
// QT_LOGGING_RULES at startup, which would cage a category shut with no
// runtime escape; OWZX_RHI_PREVIEW_PERF=1 restores both lines. Callers gate
// the qInfo itself, so a disabled run never formats the arguments.
bool rhiPreviewPerfEnabled()
{
  static const bool enabled = qEnvironmentVariableIsSet("OWZX_RHI_PREVIEW_PERF");
  return enabled;
}
// OWZX-PERF (2026-11-09): value compare for the assemble transform lists.
// QVariant equality has no registered operator== for QVector3D wrappers, so
// QVariantList != reported unequal for value-identical lists and reset the
// model upload flag at frame rate. Component-exact compare: both sides come
// from the same deterministic getter, so identical state yields identical
// floats.
bool assembleVecListEqual(const QVariantList &a, const QVariantList &b)
{
  if (a.size() != b.size())
    return false;
  for (int i = 0; i < a.size(); ++i) {
    const QVector3D va = a.at(i).value<QVector3D>();
    const QVector3D vb = b.at(i).value<QVector3D>();
    if (va != vb)
      return false;
  }
  return true;
}
} // namespace

// Phase 209 (MIT-02 / Seam B): POD mirror of the GLSL std140 CameraBlock
// declared by the gizmo shader (mesh shader's CameraBlock declares only the
// mat4 mvp and ignores the trailing bytes). Packing all three sub-ranges into
// one struct lets uploadCameraUniform issue a single updateDynamicBuffer
// instead of three separate sub-range writes, which is more efficient and
// avoids the D3D12 multi-record coalescing path (a plausible 0xC0000005
// source when binding the SRB against a buffer with three pending uploads).
//
// std140 layout (matches the existing inline comment in uploadCameraUniform):
//   offset 0:   mat4 mvp        (64 bytes; QMatrix4x4 is 16 contiguous floats)
//   offset 64:  vec3 gizmoCenter (12 bytes; QVector3D is 3 contiguous floats)
//   offset 76:  float gizmoScale (4 bytes; packs into the vec3's std140 tail)
//   offset 80:  mat4 view        (64 bytes; v5.15 MODELLIT eye-space lighting)
//   offset 144: float printVolumeType       (P15.3 OUTOFBED; 0 rect, 1 circle,
//                                           <0 ungated -- gouraud.fs:13)
//   offset 160: vec4 printVolumeXyData     (rect: minX/minZ/maxX/maxZ Qt scene;
//                                           circle: cx, cz, radius, 0)
//   offset 176: vec2 printVolumeZData     (height bounds on the Qt Y axis)
//   offset 184: float emissionFactor      (SHADER-PORT v6; gouraud_light.fs:4,
//                                           additive; prepare passes = 0.0)
//   offset 188: float mixTarget           (SHADER-PORT v6; 0.0 = outside mixes
//                                           toward ZERO -- model volumes,
//                                           gouraud.fs:263; 1.0 = toward WHITE --
//                                           bed frame, hotbed.fs:43)
// Total = 192 bytes. The first 80 bytes are bit-identical to the mesh/gizmo
// std140 CameraBlock; the v5.15 lit/bed shaders extend the block with the
// raw view matrix at offset 80 (declared as vec4 gizmoCenter + mat4 view,
// which reads the same bytes at [64,80)); the model_lit fragment stage
// appends the print volume at [144,192). The 256-byte backing buffer is
// allocated elsewhere (D3D12 cbuffer alignment); only the first 192 bytes
// are written. uploadCameraUniform also writes two per-draw variants of this
// pack (bed frame mixTarget=1, axes printVolumeType=-1) into their own UBOs.
struct CameraBlockPacked {
  // P15.3 (OUTOFBED): explicit float arrays keep the std140 offsets stable
  // (QVector3D/QVector4D carry 16-byte ABI alignment that shifts the fields).
  float mvp[16];          // offset 0,   64 bytes
  float gizmoCenter[3];   // offset 64,  12 bytes
  float gizmoScale;       // offset 76,  4 bytes
  float view[16];         // offset 80,  64 bytes (v5.15 MODELLIT)
  float printVolumeType;  // offset 144, 4 bytes (P15.3 OUTOFBED)
  float extruderHeightData[3]; // offsets 148/152/156: per-extruder heights + flag (pin 3DScene.cpp:1318)
  float printVolumeXy[4]; // offset 160
  float printVolumeZ[2];  // offset 176 (vec2 in GLSL reads xy)
  float emissionFactor;   // offset 184 (SHADER-PORT v6)
  float mixTarget;        // offset 188 (SHADER-PORT v6)
  float clippingPlane[4]; // offset 192: xyz=world normal, w=-offset
  float overhangParams[4];// offset 208: x=-cos(rad(angle)), y=active
  // Batch 4B: gizmo hover/drag handle ids consumed by the lit grabber-body
  // shader (rhi_gizmo_lit.frag): x = hovered handle id (0 = none), y =
  // dragged handle id. A UBO refresh carries the hover swap -- the static
  // gizmo buffers never rebuild on hover.
  float gizmoFx[4];       // offset 224
};
// Only the first 240 bytes are uploaded (fits inside the 256-byte D3D12
// cbuffer allocation); the asserts pin every field to its GLSL std140 offset.
static_assert(sizeof(CameraBlockPacked) >= 240,
              "CameraBlockPacked must be at least 240 bytes to hold the GLSL "
              "std140 CameraBlock layout including clippingPlane, overhangParams and gizmoFx.");
static_assert(offsetof(CameraBlockPacked, printVolumeType) == 144,
              "printVolumeType must land at the std140 offset 144");
static_assert(offsetof(CameraBlockPacked, printVolumeXy) == 160,
              "printVolumeXyData must land at the std140 offset 160");
static_assert(offsetof(CameraBlockPacked, printVolumeZ) == 176,
              "printVolumeZData must land at the std140 offset 176");
static_assert(offsetof(CameraBlockPacked, emissionFactor) == 184,
              "emissionFactor must land at the std140 offset 184");
static_assert(offsetof(CameraBlockPacked, mixTarget) == 188,
              "mixTarget must land at the std140 offset 188");
static_assert(offsetof(CameraBlockPacked, clippingPlane) == 192,
              "clippingPlane must land at the std140 offset 192");
static_assert(offsetof(CameraBlockPacked, overhangParams) == 208,
              "overhangParams must land at the std140 offset 208");

RhiViewportRenderer::RhiViewportRenderer()
{
  if (qEnvironmentVariableIsSet("OWZX_FRAME_STATS"))
    m_frameTiming = std::make_unique<OWzx::FrameTiming>();
  m_passes.reserve(5);
  m_passes.push_back(OWzx::createBedGridPass(*this));
  m_passes.push_back(OWzx::createModelMeshPass(*this));
  // B5-B: the texture-displacement preview surface draws right after the
  // model (depth-biased overlay), before the toolpath/gizmo overlays.
  m_passes.push_back(OWzx::createTextureDisplacementPass(*this));
  m_passes.push_back(OWzx::createGCodeToolpathPass(*this));
  m_passes.push_back(OWzx::createOverlayPass(*this));
  m_passes.push_back(OWzx::createGizmoPass(*this));
}

RhiViewportRenderer::~RhiViewportRenderer()
{
  releaseResources();
}

void RhiViewportRenderer::resetPassBindings()
{
  m_deviceContext.resetPassBindings();
}
void RhiViewportRenderer::setPipeline(QRhiCommandBuffer *cb, QRhiGraphicsPipeline *ps,
                                      QRhiShaderResourceBindings *srb)
{
  m_deviceContext.setPipeline(cb, ps, srb);
}
void RhiViewportRenderer::setSrb(QRhiCommandBuffer *cb, QRhiShaderResourceBindings *srb)
{
  m_deviceContext.setSrb(cb, srb);
}

void RhiViewportRenderer::initialize(QRhiCommandBuffer *cb)
{
  Q_UNUSED(cb);
  rhiTrace("initialize-enter");
  static std::atomic<int> s_initCount{0};
  const int n = ++s_initCount;
  if (rhiTraceEnabled())
    qInfo("[RHI-TRACE] initialize-call#%d canvasType=%d backend=%s", n, int(m_canvasType),
          rhi() ? rhi()->backendName() : "(null)");
  QRhiRenderPassDescriptor *currentRenderPass = renderTarget()
      ? renderTarget()->renderPassDescriptor() : nullptr;
  m_deviceContext.attach(rhi(), currentRenderPass);
  // OWZX-PERF (2026-11-09): QQuickRhiItem calls initialize() on EVERY frame
  // with the macOS Metal backend (the swapchain re-initializes per frame
  // there; on Windows D3D it fires only on real swapchain events, which is
  // why the upstream dev never saw this). The flag wipe below therefore ran
  // 60x/second on macOS: every frame re-uploaded the full model staging
  // (15M-corner rebuild, 400MB+) — the multi-hundred-ms jank frames on the
  // 5M-sphere scene. The wipe is only CORRECT when the render pass actually
  // changed (a real swapchain rebuild — exactly what the descriptor compare
  // above already detects), so gate it on that.
  const int samples = renderTarget() ? renderTarget()->sampleCount() : 0;
  const bool renderPassChanged = m_renderPassDescriptor != nullptr
      && (currentRenderPass != m_renderPassDescriptor || samples != m_renderSamples);
  m_renderSamples = samples;
  if (renderPassChanged)
  {
    // QRhi graphics pipelines are render-pass compatible objects. A swapchain
    // rebuild may replace the descriptor even when the QRhi and buffers survive,
    // so every on-screen dependent pipeline must be recreated before drawing.
    releaseRenderPassDependentResources();
  }
  m_renderPassDescriptor = currentRenderPass;

  // BUG FIX: do NOT call releaseResources() here unconditionally.
  // QQuickRhiItemRenderer::initialize() is called on every swapchain rebuild
  // (window resize, visibility change, etc). Clearing all GPU buffers here
  // forces a full re-upload every frame, which makes the bed grid flash or
  // disappear entirely (the original "blank viewport" symptom).
  // The pipelines and buffers themselves are reused; only the per-buffer
  // upload flags are reset so the next render re-uploads their contents.
  m_pipelineFailed = false;
  // Phase 210 (MIT-03 / Seam C): reset ALL buffer-uploaded flags on every
  // swapchain rebuild. D3D12 may invalidate the GPU-side backing memory of
  // buffers tied to the previous swapchain's device-context state; without
  // this reset, the first render() after a rebuild would skip re-uploading
  // camera/model/highlight/gizmo/cutplane/wipetower/paint/assembly buffers
  // and bind stale or invalid memory. Re-uploading once per rebuild is cheap
  // and backend-agnostic (D3D11/Vulkan/Metal tolerate it as a no-op cost).
  // This mirrors what releaseResources() does for the full-destroy path.
  // (OWZX-PERF: now gated on renderPassChanged — see the comment at the top
  // of this function; unconditional here meant 60x/second on macOS Metal.)
  if (renderPassChanged) {
  m_modelVertexBufferUploaded = false;
  m_uploadedRecomposeGeneration = -1;
  m_uploadedBatchDataGeneration = -1;
  m_batchMatrixUboDirty = true;
  m_highlightVertexBufferUploaded = false;
  m_gizmoVertexBufferUploaded = false;
  m_cutPlaneFillBufferUploaded = false;
  m_cutPlaneOutlineBufferUploaded = false;
  m_wipeTowerBufferUploaded = false;
  m_paintOverlayBufferUploaded = false;
  m_hollowMarkerBufferUploaded = false;
  m_advancedCutMarkerBufferUploaded = false;  // v5.13
  m_assemblyConnectorBufferUploaded = false;
  m_assemblyMeasureLineBufferUploaded = false;
  m_assemblyMeasureTriBufferUploaded = false;
  m_assemblyMeasureValueBufferUploaded = false;
  m_previewSegmentBufferUploaded = false;
  m_previewTemplateUploaded = false;
  m_previewUniformDirty = true;
  // Phase 238 (PREV-02): tool marker re-upload on rebuild.
  // Batch 4A: the transform-only offset also re-arms after a device rebuild.
  m_toolMarkerVertexCount = 0;
  m_nozzleOffsetDirty = true;
  // P15.5 (SINK)/P15.7 (AXES)/P15.8 (BOLDGRID): derived bed buffers follow
  // the same swapchain-rebuild re-upload rule as the scene buffers.
  m_bedBoldFillBufferUploaded = false;
  m_sinkingContourBufferUploaded = false;
  m_bedAxesBuffersUploaded = false;
  m_selectionCenterBufferUploaded = false;
  m_brimEarsMarkerBufferUploaded = false;
  m_variableLayerHeightOverlayUploaded = false;
  m_cutContourOverlayBufferUploaded = false;
  m_measureOverlayBufferUploaded = false;
  m_flattenHoverBufferUploaded = false;
  m_conflictPlaneBufferUploaded = false;
  m_embossFrameBufferUploaded = false;
  m_embossFrameDirty = true;
  // S2: the retired m_frameCount<=3 force window, expressed as registry
  // state. Seeding re-arms every channel this canvas routes (plus the full
  // payload, which re-runs the scene sub-buffer granularity once), so the
  // first render() after the rebuild uploads everything through the single
  // rule — per-channel first-frame visibility by construction. synchronize()
  // runs before initialize() in the QQuickRhiItem frame (sync phase precedes
  // the render phase), so m_canvasType is already mirrored here.
  m_prepareScene.markDirty(PrepareSceneData::seedMaskForCanvas(m_canvasType));
  rhiTrace("seamC-initialize-reset");
  } // renderPassChanged gate (OWZX-PERF)
}

// ── S2: the single upload-channel dispatcher ────────────────────────────────
// The ONLY consumer of the PrepareSceneData channel registry (defined before
// render() so the flow reads route → dispatch → settle top-down). Every
// branch is one registry bit; a channel that uploaded — or has nothing left
// to do — contributes its bit to the return value, while a failed channel
// stays silent so its bit keeps it pending for the next frame. The former
// four gating regimes (scene-dirty branch, the *Uploaded else-if list, the
// unconditional CanvasPreview batch, the m_frameCount force window) all live
// as registry bits now.
quint32 RhiViewportRenderer::uploadPendingChannels(QRhiResourceUpdateBatch *updates,
                                                   quint32 channels,
                                                   quint32 dirtyFlags)
{
  OWzx::RhiFrameContext frame;
  frame.device = &m_deviceContext;
  frame.canvasType = m_canvasType;
  frame.dirtyFlags = dirtyFlags;
  frame.pendingChannels = channels;

  quint32 handled = 0;
  // Camera uniform must be recorded before beginPass on the shared pre-pass batch.
  if ((channels & PrepareSceneData::DirtyCameraUniform)
      && uploadCameraUniform(updates)) {
    handled |= PrepareSceneData::DirtyCameraUniform;
  }

  for (const std::unique_ptr<OWzx::IRenderPass> &pass : m_passes) {
    if (pass)
      handled |= pass->prepare(frame, updates);
  }

  return handled;
}

void RhiViewportRenderer::render(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || rhi() == nullptr || renderTarget() == nullptr) {
    return;
  }
  m_deviceContext.attach(rhi(), renderTarget()->renderPassDescriptor());
  const QPointer<RhiViewport> visibleGate = m_viewportItem;
  if (visibleGate.isNull() || !m_effectivelyVisible) {
    return;
  }
  if (m_frameTiming)
    m_frameTiming->beginRender();
  rhiTrace("render-enter");
  if (qEnvironmentVariableIsSet("OWZX_UPLOAD_TRACE")) {
    qDebug() << "[VIS] this" << (void*)this << "canvas" << int(m_canvasType)
             << "effectivelyVisible" << m_effectivelyVisible;
  }

  if (m_thumbnailReadbackInFlight && !m_thumbnailReadbackResult.data.isEmpty()) {
    m_thumbnailReadbackInFlight = false;
    deliverCompletedThumbnail();
  }

  // Single upload-channel dispatch rule.
  QRhiResourceUpdateBatch *updates = nullptr;
  // Same-aspect resizes and DPR changes leave the projection unchanged.
  if (m_cameraPixelSize != renderTarget()->pixelSize())
    m_prepareScene.markDirty(PrepareSceneData::DirtyCameraUniform | PrepareSceneData::DirtyNavigator);
  const quint32 dirtyFlags = m_prepareScene.peekDirtyFlags();
  if ((dirtyFlags & (PrepareSceneData::DirtyMesh
                     | PrepareSceneData::DirtyPlate
                     | PrepareSceneData::DirtyBed
                     | PrepareSceneData::DirtyVisibility
                     | PrepareSceneData::DirtyGpu)) != 0
      || m_batchMatrixUboDirty) {
    m_groundShadowDirty = true;
  }
  const quint32 channels =
      PrepareSceneData::uploadChannelsForCanvas(m_canvasType, dirtyFlags);
  if (channels != PrepareSceneData::DirtyNone && !m_pipelineFailed) {
    updates = rhi()->nextResourceUpdateBatch();
    const quint32 handled = uploadPendingChannels(updates, channels, dirtyFlags);
    quint32 settledPayload = 0;
    if (handled & PrepareSceneData::DirtySceneBuffers)
      settledPayload |= PrepareSceneData::kScenePayloadMask;
    quint32 feedConsumers = 0;
    if (channels & PrepareSceneData::DirtyCameraUniform)
      feedConsumers |= PrepareSceneData::DirtyCameraUniform;
    if (channels & PrepareSceneData::DirtyNavigator)
      feedConsumers |= PrepareSceneData::DirtyNavigator;
    if (channels & PrepareSceneData::DirtyCutPlane)
      feedConsumers |= PrepareSceneData::DirtyCutPlane;
    const bool feedSettled =
        feedConsumers == 0 || (feedConsumers & handled) == feedConsumers;
    if (!feedSettled) {
      settledPayload &= ~PrepareSceneData::kCameraFeedMask;
      settledPayload &= ~PrepareSceneData::kCutPlaneFeedMask;
    } else if ((handled & PrepareSceneData::DirtyCameraUniform) != 0
               && m_canvasType == RhiViewport::CanvasPreview) {
      settledPayload |= PrepareSceneData::kCameraFeedMask;
    }
    if (handled == channels)
      m_prepareScene.takeDirtyFlags();
    else
      m_prepareScene.clearDirtyFlags(
          (handled & PrepareSceneData::kRendererChannelMask) | settledPayload);
  }

  if (m_pendingReadbackUpdates != nullptr) {
    if (updates == nullptr)
      updates = rhi()->nextResourceUpdateBatch();
    updates->merge(m_pendingReadbackUpdates);
    m_pendingReadbackUpdates->release();
    m_pendingReadbackUpdates = nullptr;
    rhiTrace("seamA-folded");
  }

  // Studio background gradient resource prep (uploaded on pre-pass batch).
  const bool darkNow = ThemeState::instance().isDark();
  if (!m_pipelineFailed) {
    const bool needBgPrep = !m_bgGradientPipeline
        || !m_bgGradientVbUploaded
        || m_bgGradientUboDirty
        || m_bgGradientLastClearColor != m_clearColor
        || m_bgGradientLastDark != darkNow;
    if (needBgPrep) {
      if (updates == nullptr)
        updates = rhi()->nextResourceUpdateBatch();
      if (ensureBgGradientResources(updates))
        uploadBgGradientUniform(updates);
    }
  }

  if (instancedChunkPathActive() && !m_pipelineFailed) {
    const bool interactiveLod = (m_cameraInteracting || m_gizmoDragging);
    const OWzx::SceneSnapshot *snapPtr = m_sceneSnapshot.get();
    const quint64 topoRev = snapPtr ? snapPtr->topologyRevision : 0;
    const quint64 xformRev = snapPtr ? snapPtr->transformRevision : 0;
    const bool needInstancedPrep = m_instancedModelFrameDirty
        || m_chunkCacheDirty
        || (!m_modelInstanceBuffer && !m_frameModelInstances.isEmpty())
        || snapPtr != m_instancedLastSnapshotPtr
        || topoRev != m_instancedLastTopoRev
        || xformRev != m_instancedLastXformRev
        || m_canvasType != m_instancedLastCanvasType
        || interactiveLod != m_instancedLastInteractiveLod
        || m_cameraMvp != m_instancedLastCameraMvp
        || m_cameraView != m_instancedLastCameraView;
    if (needInstancedPrep) {
      if (updates == nullptr)
        updates = rhi()->nextResourceUpdateBatch();
      if (prepareInstancedModelFrame(updates)) {
        m_instancedModelFrameDirty = false;
        m_instancedLastSnapshotPtr = snapPtr;
        m_instancedLastTopoRev = topoRev;
        m_instancedLastXformRev = xformRev;
        m_instancedLastCanvasType = m_canvasType;
        m_instancedLastInteractiveLod = interactiveLod;
        m_instancedLastCameraMvp = m_cameraMvp;
        m_instancedLastCameraView = m_cameraView;
      }
    }
  } else if (m_indexedPathArmed && (!m_sceneSnapshot || m_sceneSnapshot->isEmpty())
             && !m_chunkGpuCache.empty()) {
    m_chunkGpuCache.clear();
    m_frameModelInstances.clear();
    m_shadowInstances.clear();
    m_instancedModelFrameDirty = true;
  }

  // Cached soft ground contact shadow map pass (skipped completely on orbit frames
  // unless models/bed/transforms changed). Consumes `updates` inside beginPass so
  // no resourceUpdate() ever runs between render passes (D3D12-safe).
  const bool hasShadowModelData = instancedChunkPathActive()
      ? !m_shadowDrawGroups.isEmpty()
      : (m_modelVertexBuffer != nullptr && m_modelVertexCount > 0 && !m_prepareScene.modelBatches().isEmpty());
  const bool hasShadowCasters =
      (m_canvasType != RhiViewport::CanvasPreview)
      && !m_pipelineFailed
      && m_prepareScene.showBed()
      && hasShadowModelData;
  if (!hasShadowCasters) {
    m_groundShadowValid = false;
  } else if (m_groundShadowDirty || !m_groundShadowValid) {
    if (updates == nullptr)
      updates = rhi()->nextResourceUpdateBatch();
    if (ensureGroundShadowResources() && uploadGroundShadowSetup(updates)) {
      renderGroundShadowMapPass(cb, updates);
      updates = nullptr;
    }
  }

  const auto *previewEntry = m_canvasType == RhiViewport::CanvasPreview && m_previewInstancedMode
      ? m_previewGpuCache.active() : nullptr;
  auto *target = m_previewPasses.prepare(rhi(), renderTarget(),
      renderTarget()->sampleCount() > 1 ? resolveTexture() : colorTexture(),
      depthStencilBuffer(), previewEntry, std::min(m_layerMin, m_layerMax),
      std::max(m_layerMin, m_layerMax), m_moveEnd,
      m_previewSnapshot ? &m_previewSnapshot->viewState : nullptr);
  if (previewEntry && m_previewSnapshot && m_previewTargetFailed != (target == nullptr)) {
    m_previewTargetFailed = !target;
    const auto geometry = m_previewSnapshot->geometryRevision;
    QMetaObject::invokeMethod(visibleGate.data(),
        [visibleGate, scene = m_sceneGeneration, geometry, failed = m_previewTargetFailed] {
          if (visibleGate) visibleGate->reportPreviewTarget(scene, geometry, failed);
        }, Qt::QueuedConnection);
  }
  // On allocation failure consume pending uploads and clear the actual output.
  // Never submit a known-oversized pass or claim a previous result as current.
  if (!target) {
    cb->beginPass(renderTarget(), m_clearColor, {1.0f, 0}, updates);
    cb->endPass();
    if (m_frameTiming) m_frameTiming->endRender();
    return;
  }
  cb->beginPass(target, m_clearColor, {1.0f, 0}, updates);
  resetPassBindings();
  rhiTrace("beginPass-done");

  OWzx::RhiFrameContext frame;
  frame.device = &m_deviceContext;
  frame.canvasType = m_canvasType;
  frame.dirtyFlags = dirtyFlags;
  frame.pendingChannels = channels;
  frame.lookingDown = cameraLookingDown();
  frame.paintGizmoHidesPlate =
      RhiViewport::isPaintGizmoMode(m_gizmoMode);
  frame.pipelinesReady = ensurePipelines();
  frame.sceneGeneration = m_sceneGeneration;

  if (frame.pipelinesReady) {
    ensureBoldLinePipeline();
    if (m_canvasType == RhiViewport::CanvasPreview)
      m_previewFrameTimer.start();
    cb->setViewport(QRhiViewport(0, 0, float(renderTarget()->pixelSize().width()),
                                 float(renderTarget()->pixelSize().height())));
    renderBackgroundGradient(cb);
    setSrb(cb, m_srb.get());
    rhiTrace("setShaderResources-done");
  }

  for (const std::unique_ptr<OWzx::IRenderPass> &pass : m_passes) {
    if (pass)
      pass->render(frame, cb);
  }

  // Bottom-left 3D navigator cube renders last, over every scene layer.
  renderNavigator(cb);

  cb->endPass();
  m_previewPasses.resolveIfNeeded(cb);
  rhiTrace("endPass-done");

  // Phase 95 (THUMBCAP-01/02/03): offscreen thumbnail pass runs AFTER the
  // on-screen pass completes, as a second beginPass/endPass pair on the same
  // command buffer. Thumbnail capture is a View3D/AssembleView feature
  // (Preview thumbnails are out of scope). The readback is issued on the
  // offscreen pass's resource-update batch and completes on a later frame.
  if (m_thumbnailRequestPending && !m_thumbnailReadbackInFlight
      && m_canvasType != RhiViewport::CanvasPreview
      && m_cameraUniformBuffer != nullptr && m_srb != nullptr
      && m_thumbnailSize > 0
      && ensureThumbnailRenderTarget(m_thumbnailSize))
  {
    rhiTrace("thumbnail-pass-begin");
    renderThumbnailPass(cb);
    rhiTrace("thumbnail-pass-done");
    // Issue the readback on a fresh batch merged into the next beginPass of
    // the on-screen RT — but since the offscreen pass just ended, use a
    // resource-update batch that the QRhi processes as part of this frame's
    // command stream. The readback result lands in m_thumbnailReadbackResult
    // on a subsequent frame.
    QRhiResourceUpdateBatch *readbackUpdates = rhi()->nextResourceUpdateBatch();
    issueThumbnailReadback(readbackUpdates);
    // Phase 208 (MIT-01 / Seam A): stash the readback batch for the NEXT
    // frame's on-screen beginPass instead of issuing it directly on the bare
    // command buffer here. cb->resourceUpdate() between two passes (the
    // thumbnail pass just ended) is the only pass-external resourceUpdate in
    // this file and a plausible D3D12 0xC0000005 contributor (BUG-V31-1
    // pattern: resource updates must be folded into beginPass's 4th arg).
    // The next render() merges m_pendingReadbackUpdates into its updates batch
    // before beginPass. m_thumbnailReadbackInFlight is still set now so no
    // duplicate capture is attempted during the one-frame deferral window.
    m_pendingReadbackUpdates = readbackUpdates;
    rhiTrace("seamA-deferred");
    m_thumbnailReadbackInFlight = true;
    m_thumbnailResultPlateIndex = m_thumbnailPlateIndex;
    m_thumbnailResultSize = m_thumbnailSize;
    m_thumbnailRequestPending = false;
    // Request a follow-up frame so the async readback result is polled on the
    // next render(). Without this, a single capture on an otherwise-idle
    // scene would never deliver the QImage.
    const QPointer<RhiViewport> viewport = m_viewportItem;
    if (viewport != nullptr) {
      QMetaObject::invokeMethod(viewport.data(), "update", Qt::QueuedConnection);
    }
  }
  rhiTrace("render-exit");
  if (m_frameTiming) {
    if (!m_frameTiming->modelSeen && m_canvasType == RhiViewport::CanvasView3D
        && !m_pipelineFailed && hasShadowModelData) {
      m_frameTiming->modelSeen = true;
      qInfo() << "[FRAME-MODEL-READY]";
    }
    m_frameTiming->endRender();
  }
}

void RhiViewportRenderer::releaseRenderPassDependentResources()
{
  m_previewPasses.release();
  m_linePipeline.reset();
  m_fillPipeline.reset();
  m_translucentFillPipeline.reset();
  m_translucentLinePipeline.reset();
  m_overlayTranslucentFillPipeline.reset();
  m_paintOverlayPipeline.reset();
  // P15.8 (BOLDGRID) v2: screen-space bold-line pipeline + param UBO.
  m_boldLinePipeline.reset();
  m_boldLineSrb.reset();
  m_boldLineParamBuffer.reset();
  m_boldLineParamBufferBytes = 0;
  // P15.5 (SINK): depth-test-off contour clone.
  m_sinkingAlwaysPipeline.reset();
  m_bedTexturePipeline.reset();
  m_bgGradientPipeline.reset();
  m_groundShadowQuadPipeline.reset();
  m_plateIconPipeline.reset();
  m_previewLitPipeline.reset();
  // Batch 4A: nozzle lit pipeline + its SRB/UBO follow the pass-dependent
  // lifecycle (the SRB borrows m_cameraUniformBuffer, rebuilt here too).
  m_nozzlePipeline.reset();
  m_nozzleSrb.reset();
  m_previewInstancedPipeline.reset();
  m_previewLineInstancedPipeline.reset();
  m_previewMarkerInstancedPipeline.reset();
  m_modelLitPipeline.reset();
  m_modelLitBlendPipeline.reset();
  delete m_modelP3Pipeline;
  m_modelP3Pipeline = nullptr;
  delete m_modelP3BlendPipeline;
  m_modelP3BlendPipeline = nullptr;
  delete m_modelP3IndexedPipeline;
  m_modelP3IndexedPipeline = nullptr;
  m_modelP3IndexedPipelineSrb = nullptr;
  // O1 (TINT): ghost tint pipeline rides the main render pass descriptor.
  m_modelGhostTintPipeline.reset();
  m_modelGhostTintPipelineSrb = nullptr;
  releaseInstancedModelPipelines();
  m_gizmoLinePipeline.reset();
  m_gizmoTriPipeline.reset();
  // Batch 4B: lit grabber + sweep pipelines follow the pass descriptor.
  m_gizmoLitTriPipeline.reset();
  m_gizmoSweepPipeline.reset();
  m_gizmoPipelineCreated = false;
  // Bed-type parts own per-part pipelines bound to the old descriptor. Rebuild
  // their complete GPU bundles lazily so SRB/texture ownership stays simple.
  releaseBedTypeParts();
  for (const std::unique_ptr<OWzx::IRenderPass> &pass : m_passes) {
    if (pass)
      pass->releaseRenderPassDependentResources();
  }
  m_pipelineFailed = false;
}

void RhiViewportRenderer::releaseResources()
{
  m_previewPasses.release();
  // Drop deferred readback commands before destroying the texture they refer
  // to. The batch is render-thread owned and is returned to QRhi's pool here.
  if (m_pendingReadbackUpdates != nullptr) {
    m_pendingReadbackUpdates->release();
    m_pendingReadbackUpdates = nullptr;
  }
  // Phase 95 (THUMBCAP-01): release offscreen thumbnail RT + pipelines.
  releaseThumbnailResources();
  releaseGroundShadowResources();
  m_bgGradientPipeline.reset();
  m_bgGradientSrb.reset();
  m_bgGradientUbo.reset();
  m_bgGradientVb.reset();
  m_bgGradientVbBytes = 0;
  m_bgGradientUboBytes = 0;
  m_bgGradientVbUploaded = false;
  m_bgGradientUboDirty = true;
  m_thumbnailRequestPending = false;
  m_linePipeline.reset();
  m_fillPipeline.reset();
  m_translucentFillPipeline.reset();
  m_translucentLinePipeline.reset();
  m_overlayTranslucentFillPipeline.reset();
  m_paintOverlayPipeline.reset();
  // P15.8 (BOLDGRID) v2: screen-space bold-line pipeline + param UBO.
  m_boldLinePipeline.reset();
  m_boldLineSrb.reset();
  m_boldLineParamBuffer.reset();
  m_boldLineParamBufferBytes = 0;
  // P15.5 (SINK): depth-test-off contour clone.
  m_sinkingAlwaysPipeline.reset();
  // v5.15 (BEDTEX/MODELLIT): bed texture + lit model resources.
  m_bedTexturePipeline.reset();
  m_bedTextureSrb.reset();
  m_bedTexture.reset();
  m_bedTextureSampler.reset();
  m_bedTextureVertexBuffer.reset();
  m_bedTextureImage = QImage();
  m_bedTexturePath.clear();
  m_pendingBedTexturePath.clear();
  m_bedTextureDirty = false;
  // PLATEICONS-GL: icon atlas + quad batch release. Dropping the texture
  // also forgets the uploaded cacheKey so the next upload decision cannot
  // mistake a dead texture for a freshly-uploaded one.
  m_plateIconPipeline.reset();
  m_plateIconSrb.reset();
  m_plateIconTexture.reset();
  m_plateIconSampler.reset();
  m_plateIconVertexBuffer.reset();
  m_plateIconVertexByteCount = 0;
  m_plateIconVertexCount = 0;
  m_plateIconAtlasPending = QImage();
  m_plateIconAtlasCacheKey = 0;
  m_plateIconAtlasUploadedKey = 0;
  m_plateIconQuadBytesSync.clear();
  m_plateIconAtlasUploadPending = false;
  m_plateIconQuadUploadPending = false;
  m_bedTextureVertexBytes = 0;
  m_bedTextureVertexCount = 0;
  m_modelLitPipeline.reset();
  m_modelLitBlendPipeline.reset();
  delete m_modelP3Pipeline;
  m_modelP3Pipeline = nullptr;
  delete m_modelP3BlendPipeline;
  m_modelP3BlendPipeline = nullptr;
  delete m_modelP3IndexedPipeline;
  m_modelP3IndexedPipeline = nullptr;
  m_modelNormalBuffer.reset();
  m_modelNormalBufferBytes = 0;
  releaseInstancedModelResources();
  // P15.2 (COLOR): translucent model pass buffers.
  m_modelTranslucentBuffer.reset();
  m_modelTranslucentNormalBuffer.reset();
  m_modelTranslucentBufferBytes = 0;
  m_modelTranslucentNormalBufferBytes = 0;
  m_modelTranslucentVertexCount = 0;
  m_modelTranslucentBatches.clear();
  // v5.16 (BEDMODEL/BEDTYPE-TEX)
  m_bedModelVertexBuffer.reset();
  m_bedModelNormalBuffer.reset();
  m_bedModelVertexBytes = 0;
  m_bedModelNormalBytes = 0;
  m_bedModelVertexCount = 0;
  m_bedModelMeshBytes.clear();
  m_bedModelUploaded = false;
  m_bedModelTopY = 0.f;
  m_bedModelBakeKey = 0;
  m_syncedBedModelBakeKey = 0;
  m_bedModelBaseGeneration = -1;
  m_bedModelGeneration = 0;
  releaseBedTypeParts();
  // Phase 68: gizmo pipelines + vertex buffer.
  m_gizmoLinePipeline.reset();
  m_gizmoTriPipeline.reset();
  // Batch 4B: lit grabber pipeline + parallel handle-id stream + dynamic
  // rotate dial batches + Emboss frame.
  m_gizmoLitTriPipeline.reset();
  m_gizmoSweepPipeline.reset();
  m_gizmoHandleIdBuffer.reset();
  m_gizmoHandleIdBytes = 0;
  m_gizmoHandleIdVerts = 0;
  m_gizmoDialLineBuffer.reset();
  m_gizmoDialLineBytes = 0;
  m_gizmoDialLineCount = 0;
  m_gizmoDialSectorBuffer.reset();
  m_gizmoDialSectorBytes = 0;
  m_gizmoDialSectorCount = 0;
  m_dialLastActive = false;
  m_dialLastAxis = -2;
  m_embossFrameBuffer.reset();
  m_embossFrameBytes = 0;
  m_embossFrameVertexCount = 0;
  m_embossFrameBufferUploaded = false;
  m_embossFrameDirty = true;
  m_gizmoVertexBuffer.reset();
  m_selectionCenterBuffer.reset();
  m_cutPlaneFillBuffer.reset();
  m_cutPlaneOutlineBuffer.reset();
  m_wipeTowerBuffer.reset();
  m_sectionBuffer.reset();
  m_sectionBytes = m_sectionCount = 0;
  m_paintOverlayBuffer.reset();   // Phase 121 (PAINT-02)
  m_paintIndexBuffer.reset();
  m_paintInstanceBuffer.reset();
  m_paintDraws.clear();
  m_hollowMarkerBuffer.reset();   // Phase HOLLOW
  m_advancedCutMarkerBuffer.reset();  // v5.13
  m_brimEarsMarkerBuffer.reset();
  m_variableLayerHeightOverlayBuffer.reset();
  m_cutContourOverlayBuffer.reset();
  m_collisionVolumeFaceBuffer.reset();
  m_collisionVolumeEdgeBuffer.reset();
  m_sequentialClearanceOutlineBuffer.reset();
  m_sequentialClearanceFillBuffer.reset();
  m_sequentialHeightFillBuffer.reset();
  m_measureOverlayBuffer.reset();
  m_flattenHoverBuffer.reset();
  m_brushCursorBuffer.reset();    // Phase 121 (PAINT-03)
  m_assemblyConnectorBuffer.reset();  // Phase 91
  m_assemblyMeasureLineBuffer.reset();
  m_assemblyMeasureTriBuffer.reset();
  m_assemblyMeasureValueBuffer.reset();
  m_srb.reset();
  m_cameraUniformBuffer.reset();
  // FIX5M-B3/O1: the batch matrix + tint SRBs reference m_cameraUniformBuffer
  // and the batch UBOs; a full teardown destroys those, so the SRBs must die
  // with them (a SRB still referencing a destroyed buffer reads a dead
  // resource -- the invisible-sphere lesson). ensureBatchMatrixSrb /
  // ensureBatchTintSrbs rebuild everything lazily on the next use. Every
  // member may be null here (a no-RHI harness never created them).
  delete m_batchMatrixSrb;
  m_batchMatrixSrb = nullptr;
  m_batchMatrixCount = -1;
  m_batchMatrixUbo.reset();
  m_batchMatrixUboBytes = 0;
  m_batchPickTintSrb.reset();
  m_batchGhostTintSrb.reset();
  m_thumbnailP3fSrb.reset();
  m_batchTintSrbMatrixBytes = 0;
  m_batchTintSrbPickBytes = 0;
  m_batchTintSrbGhostBytes = 0;
  m_modelP3IndexedPipelineSrb = nullptr;
  m_modelGhostTintPipelineSrb = nullptr;
  m_thumbnailTintPipelineSrb = nullptr;
  m_thumbnailP3fPipelineSrb = nullptr;
  m_batchPickTintUbo.reset();
  m_batchPickTintUboBytes = 0;
  m_batchGhostTintUbo.reset();
  m_batchGhostTintUboBytes = 0;
  m_modelGhostTintPipeline.reset();
  m_modelIndexBuffer.reset();
  m_modelIndexBufferBytes = 0;
  m_modelIndexCount = 0;
  // SHADER-PORT v6: per-draw uniform variants ride the same lifecycle.
  m_bedLitSrb.reset();
  m_axesLitSrb.reset();
  m_paintOverlaySrb.reset();
  m_paintOverlayPipeline.reset();
  m_bedLitUniformBuffer.reset();
  m_axesLitUniformBuffer.reset();
  m_paintOverlayUniformBuffer.reset();
  m_highlightVertexBuffer.reset();
  m_modelVertexBuffer.reset();
  m_bedLineBuffer.reset();
  m_bedBottomLineBuffer.reset();
  // P15.8 (BOLDGRID)/P15.5 (SINK)/P15.7 (AXES): derived bed buffers.
  m_bedBoldFillBuffer.reset();
  // P15.8 (BOLDGRID) v3: fine strip + thumbnail fine line buffers.
  m_bedFineStripBuffer.reset();
  m_thumbnailBedFineBuffer.reset();
  m_sinkingContourBuffer.reset();
  m_bedAxesVertexBuffer.reset();
  m_bedAxesNormalBuffer.reset();
  m_bedLimitBuffer.reset();
  m_bedExcludeFillBuffer.reset();
  m_imexZoneFillBuffer.reset();
  m_bedFillBuffer.reset();
  // v5.16 (NAVIGATOR): overlay cube buffer.
  m_navigatorFillBuffer.reset();
  resetPreviewGpuState(true);
  m_previewTemplateBuffer.reset();
  m_previewTemplateIndexBuffer.reset();
  m_previewTemplateBufferBytes = 0;
  m_previewTemplateIndexBytes = 0;
  m_previewMarkerTemplateBuffer.reset();
  m_previewMarkerTemplateIndexBuffer.reset();
  m_previewMarkerTemplateBufferBytes = 0;
  m_previewMarkerTemplateIndexBytes = 0;
  m_previewLineTemplateBuffer.reset();
  m_previewLineTemplateBufferBytes = 0;
  m_previewTemplateUploaded = false;
  m_previewUniformBuffer.reset();
  m_previewUniformBufferBytes = 0;
  m_previewInstancedSrb.reset();
  m_previewInstancedPipeline.reset();
  m_previewLineInstancedPipeline.reset();
  m_previewMarkerInstancedPipeline.reset();
  m_syncedPreviewGeometryRevision = 0;
  // Phase 238 (PREV-02): drop the preview tool-marker GPU buffer with the
  // rest of the scene resources. (O1: the ghost shell has no buffer of its
  // own anymore; the batch tint state rides the m_batch* lifecycle below.)
  m_toolMarkerBuffer.reset();
  m_toolMarkerBufferBytes = 0;
  m_toolMarkerVertexCount = 0;
  // Batch 4A: nozzle pipeline/UBO ride the same scene-resource lifecycle.
  m_nozzleNormalBuffer.reset();
  m_nozzleNormalBufferBytes = 0;
  m_nozzlePipeline.reset();
  m_nozzleSrb.reset();
  m_nozzleUniformBuffer.reset();
  m_nozzleUniformBufferBytes = 0;
  m_nozzleOffsetDirty = true;
  m_conflictPlaneFillBuffer.reset();
  m_conflictPlaneFillBufferBytes = 0;
  m_conflictPlaneFillVertexCount = 0;
  m_conflictPlaneLineBuffer.reset();
  m_conflictPlaneLineBufferBytes = 0;
  m_conflictPlaneLineVertexCount = 0;
  m_conflictPlaneBufferUploaded = false;
  m_renderPassDescriptor = nullptr;
  m_modelVertexBufferUploaded = false;
  m_uploadedRecomposeGeneration = -1;
  m_uploadedBatchDataGeneration = -1;
  m_batchMatrixUboDirty = true;
  m_highlightVertexBufferUploaded = false;
  m_gizmoVertexBufferUploaded = false;       // Phase 68
  m_selectionCenterBufferUploaded = false;
  m_cutPlaneFillBufferUploaded = false;
  m_cutPlaneOutlineBufferUploaded = false;
  m_wipeTowerBufferUploaded = false;
  m_paintOverlayBufferUploaded = false;   // Phase 121 (PAINT-02)
  m_hollowMarkerBufferUploaded = false;   // Phase HOLLOW
  m_advancedCutMarkerBufferUploaded = false;   // v5.13
  m_brimEarsMarkerBufferUploaded = false;
  m_variableLayerHeightOverlayUploaded = false;
  m_cutContourOverlayBufferUploaded = false;
  m_measureOverlayBufferUploaded = false;
  m_flattenHoverBufferUploaded = false;
  m_assemblyConnectorBufferUploaded = false;  // Phase 91
  m_assemblyMeasureLineBufferUploaded = false;
  m_assemblyMeasureTriBufferUploaded = false;
  m_assemblyMeasureValueBufferUploaded = false;
  m_gizmoPipelineCreated = false;            // Phase 68
  m_bedFillBufferBytes = 0;
  m_bedExcludeFillBufferBytes = 0;
  m_imexZoneFillBufferBytes = 0;
  m_imexZoneFillVertexCount = 0;
  m_bedLineBufferBytes = 0;
  m_bedBottomLineBufferBytes = 0;
  // P15.8 (BOLDGRID)/P15.5 (SINK)/P15.7 (AXES)
  m_bedBoldFillBufferBytes = 0;
  m_bedFineStripBufferBytes = 0;
  m_thumbnailBedFineBufferBytes = 0;
  m_sinkingContourBufferBytes = 0;
  m_bedAxesVertexBufferBytes = 0;
  m_bedAxesNormalBufferBytes = 0;
  m_bedBoldFillVertexCount = 0;
  m_bedFineStripVertexCount = 0;
  m_thumbnailBedFineVertexCount = 0;
  m_sinkingContourVertexCount = 0;
  m_bedAxesVertexCount = 0;
  m_bedBoldFillBufferUploaded = false;
  m_sinkingContourBufferUploaded = false;
  m_bedAxesBuffersUploaded = false;
  m_navigatorFillBufferBytes = 0;
  m_bedLimitBufferBytes = 0;
  m_bedLimitVertexCount = 0;
  m_modelVertexBufferBytes = 0;
  m_highlightVertexBufferBytes = 0;
  m_cameraUniformBufferBytes = 0;
  m_bedLitUniformBufferBytes = 0;
  m_axesLitUniformBufferBytes = 0;
  m_paintOverlayUniformBufferBytes = 0;
  m_gizmoVertexBufferBytes = 0;              // Phase 68
  m_selectionCenterBufferBytes = 0;
  m_selectionCenterVertexCount = 0;
  m_cutPlaneFillBufferBytes = 0;
  m_cutPlaneOutlineBufferBytes = 0;
  m_wipeTowerBufferBytes = 0;
  m_paintOverlayBufferBytes = 0;   // Phase 121 (PAINT-02)
  m_hollowMarkerBufferBytes = 0;   // Phase HOLLOW
  m_advancedCutMarkerBufferBytes = 0;   // v5.13
  m_brimEarsMarkerBufferBytes = 0;
  m_brimEarsMarkerVertexCount = 0;
  m_variableLayerHeightOverlayBufferBytes = 0;
  m_variableLayerHeightOverlayVertexCount = 0;
  m_cutContourOverlayBufferBytes = 0;
  m_cutContourOverlayVertexCount = 0;
  m_collisionVolumeFaceBufferBytes = 0;
  m_collisionVolumeFaceVertexCount = 0;
  m_collisionVolumeEdgeBufferBytes = 0;
  m_collisionVolumeEdgeVertexCount = 0;
  m_sequentialClearanceOutlineBytes = 0;
  m_sequentialClearanceOutlineVertexCount = 0;
  m_sequentialClearanceFillBytes = 0;
  m_sequentialClearanceFillVertexCount = 0;
  m_sequentialHeightFillBytes = 0;
  m_sequentialHeightFillVertexCount = 0;
  m_measureOverlayBufferBytes = 0;
  m_flattenHoverBufferBytes = 0;
  m_brushCursorBufferBytes = 0;    // Phase 121 (PAINT-03)
  m_assemblyConnectorBufferBytes = 0;
  m_assemblyMeasureLineBufferBytes = 0;
  m_assemblyMeasureTriBufferBytes = 0;
  m_assemblyMeasureValueBufferBytes = 0;
  m_moveGizmoOffsets = {};
  m_rotateGizmoOffsets = {};
  m_scaleGizmoOffsets = {};
  m_bedFillVertexCount = 0;
  m_bedLineVertexCount = 0;
  m_bedBottomLineVertexCount = 0;
  m_navigatorFillVertexCount = 0;
  m_modelVertexCount = 0;
  m_highlightVertexCount = 0;
  m_cutPlaneFillVertexCount = 0;
  m_cutPlaneOutlineVertexCount = 0;
  m_wipeTowerVertexCount = 0;
  m_paintInstanceBytes = m_paintIndexBytes = 0;
  m_measureOverlayVertexCount = 0;
  m_flattenHoverVertexCount = 0;
  m_brushCursorVertexCount = 0;    // Phase 121 (PAINT-03)
  m_assemblyMeasureLineVertexCount = 0;
  m_assemblyMeasureTriVertexCount = 0;
  m_assemblyMeasureValueVertexCount = 0;
  m_sceneGeneration = 0;
  m_modelGeneration = 0;
  m_syncedSceneTopologyRevision = 0;
  m_syncedSceneTransformRevision = 0;
  m_uploadedSceneContentKey = 0;
  m_syncedPreviewRevision = 0;
  for (const std::unique_ptr<OWzx::IRenderPass> &pass : m_passes) {
    if (pass)
      pass->releaseResources();
  }
  m_cutPlaneDirty = true;
  m_wipeTowerDirty = true;
}


// v5.16 (BEDBOTTOM): upstream is_looking_downward() (Camera.hpp:152) tests
// get_dir_forward().dot(worldUp) < 0. The view matrix maps world to eye space
// and the camera looks along -Z_eye, so mapping the eye-space forward back
// through the inverse view matrix recovers the world forward. This renderer
// is Y-up (CameraController::eye uses +Y as the world up axis), and the
// strict `< 0` matches upstream: a horizon-level camera (el == 0) counts as
// NOT looking down, hiding the bed surfaces exactly like upstream does.
bool RhiViewportRenderer::cameraLookingDown() const
{
  const QMatrix4x4 inverseView = m_cameraView.inverted();
  const QVector4D worldForward = inverseView.map(QVector4D(0.0f, 0.0f, -1.0f, 0.0f));
  return worldForward.y() < 0.0f;
}


bool RhiViewportRenderer::ensurePipelines()
{
  rhiTrace("ensurePipelines-enter");
  // OWZX-PERF (2026-11-09): the camera UBO must gate this early return
  // alongside the pipelines. releaseRenderPassDependentResources() (swapchain
  // rebuild on macOS: first show, occlusion, resize) resets m_srb AND
  // m_cameraUniformBuffer while the four pipelines survive -- with the UBO
  // gone, uploadBatchMatrixUbo failed every frame, uploadModelBuffer never
  // committed its content hashes, and the whole 15M-vertex model staging was
  // rebuilt at 60 Hz (the multi-hundred-ms jank frames on the 5M-sphere
  // scene). The !m_cameraUniformBuffer fallthrough re-creates the UBO and
  // the null-tested m_srb below; existing pipelines are untouched.
  if (m_fillPipeline && m_linePipeline && m_translucentFillPipeline
      && m_translucentLinePipeline && m_overlayTranslucentFillPipeline
      && m_cameraUniformBuffer != nullptr)
    return true;
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr)
    return false;

  if (!m_cameraUniformBuffer
      && !ensureBuffer(m_cameraUniformBuffer,
                       256,  // 256-byte aligned for D3D12 cbuffer (see uploadCameraUniform)
                       m_cameraUniformBufferBytes,
                       QRhiBuffer::UniformBuffer)) {
    m_cameraUniformBufferBytes = 0;
    m_pipelineFailed = true;
    return false;
  }

  if (!m_srb)
  {
    // P15.3 (OUTOFBED): the model_lit FRAGMENT stage reads the camera UBO
    // (print volume test), so binding 0 must expose both stages.
    m_srb.reset(rhi()->newShaderResourceBindings());
    m_srb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(0,
                                                 QRhiShaderResourceBinding::VertexStage
                                                     | QRhiShaderResourceBinding::FragmentStage,
                                                 m_cameraUniformBuffer.get())
    });
    if (!m_srb->create()) {
      m_pipelineFailed = true;
      return false;
    }
  }

  // P15.5 (SINK): depth-test-off fill clone for hovered/displaced sinking
  // contours (glDepthFunc(GL_ALWAYS), 3DScene.cpp:1018-1034). Depth writes
  // stay off so the overlay cannot corrupt later depth-tested draws.
  if (!m_sinkingAlwaysPipeline
      && !ensurePipeline(m_sinkingAlwaysPipeline, QRhiGraphicsPipeline::Triangles,
                         /*enableDepthWrite=*/false,
                         /*enableBlending=*/false,
                         /*srb=*/nullptr,
                         /*enableDepthTest=*/false))
    return false;

  return ensurePipeline(m_fillPipeline, QRhiGraphicsPipeline::Triangles)
      && ensurePipeline(m_linePipeline, QRhiGraphicsPipeline::Lines)
      && ensurePipeline(m_translucentFillPipeline, QRhiGraphicsPipeline::Triangles,
                        /*enableDepthWrite=*/false,
                        /*enableBlending=*/true)
      && ensurePipeline(m_translucentLinePipeline, QRhiGraphicsPipeline::Lines,
                        /*enableDepthWrite=*/false,
                        /*enableBlending=*/true)
      && ensurePipeline(m_overlayTranslucentFillPipeline, QRhiGraphicsPipeline::Triangles,
                        /*enableDepthWrite=*/false,
                        /*enableBlending=*/true,
                        /*srb=*/nullptr,
                        /*enableDepthTest=*/false);
}

bool RhiViewportRenderer::ensurePipeline(std::unique_ptr<QRhiGraphicsPipeline> &pipeline,
                                         QRhiGraphicsPipeline::Topology topology,
                                         bool enableDepthWrite,
                                         bool enableBlending,
                                         QRhiShaderResourceBindings *srb,
                                         bool enableDepthTest)
{
  if (pipeline)
    return true;
  // v5.16 (NAVIGATOR): pipelines built on a dedicated overlay SRB must not
  // depend on the scene m_srb existing yet (the navigator uploads before the
  // scene pipeline block creates m_srb on the first frame).
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr
      || (srb == nullptr && m_srb == nullptr))
    return false;

  QShader vertexShader = loadShader(QStringLiteral(":/rhi_viewport/shaders/rhi_viewport.vert.qsb"));
  QShader fragmentShader = loadShader(QStringLiteral(":/rhi_viewport/shaders/rhi_viewport.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid()) {
    m_pipelineFailed = true;
    return false;
  }

  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({QRhiVertexInputBinding(sizeof(Vertex))});
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, offsetof(Vertex, x)),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float4, offsetof(Vertex, r)),
  });

  m_renderPassDescriptor = renderTarget()->renderPassDescriptor();
  pipeline.reset(rhi()->newGraphicsPipeline());
  pipeline->setSampleCount(renderTarget()->sampleCount());
  pipeline->setTopology(topology);
  pipeline->setShaderStages({
      QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
      QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
  });
  // v5.16 (NAVIGATOR): callers may bind a dedicated overlay SRB (pixel-space
  // ortho uniform instead of the scene camera).
  pipeline->setShaderResourceBindings(srb ? srb : m_srb.get());
  pipeline->setVertexInputLayout(inputLayout);
  pipeline->setRenderPassDescriptor(m_renderPassDescriptor);
  // Depth test enabled so overlapping geometry occludes correctly instead of
  // relying purely on draw order. Requires the depth-stencil buffer that
  // QQuickRhiItem creates when sampleCount > 1 (set in RhiViewport ctor).
  // Qt 6.10 QRhi API: setDepthTest + setDepthWrite (compare op hardcoded Less).
  // v5.16 (NAVIGATOR): overlay passes disable the depth test entirely.
  pipeline->setDepthTest(enableDepthTest);
  pipeline->setDepthWrite(enableDepthWrite);
  if (enableBlending)
  {
    QRhiGraphicsPipeline::TargetBlend enable;
    enable.enable = true;
    enable.srcColor = QRhiGraphicsPipeline::SrcAlpha;
    enable.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    enable.srcAlpha = QRhiGraphicsPipeline::One;
    enable.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    pipeline->setTargetBlends({enable});
  }
  else
  {
    // Standard color blend (no blending for opaque scene geometry).
    pipeline->setTargetBlends({});
  }
  if (!pipeline->create()) {
    pipeline.reset();
    m_pipelineFailed = true;
    return false;
  }

  return true;
}


bool RhiViewportRenderer::uploadSceneBuffers(QRhiResourceUpdateBatch *updates, quint32 dirtyFlags)
{
  rhiTrace("uploadSceneBuffers-enter");
  if (updates == nullptr || rhi() == nullptr)
    return false;

  // S2: this is now purely the scene composite — the camera uniform, bed
  // texture / bed model / bed-type parts, plate icons, sequential clearance,
  // cut plane and wipe tower each register their own channel and are
  // dispatched by uploadPendingChannels, so a change in one no longer waits
  // for (or rides) an unrelated scene dirty.
  if (!uploadBedBuffers(updates, dirtyFlags))
    return false;
  if (!uploadModelBuffer(updates, dirtyFlags))
    return false;
  if (!uploadHighlightBuffer(updates, dirtyFlags))
    return false;
  // Phase 91 (ASMEXPLODE-02): connector guide lines (AssembleView, ratio > 1.0).
  if (!uploadAssemblyConnectorBuffer(updates, dirtyFlags))
    return false;
  // Phase 92 (ASMMEASURE-02): Assembly measurement overlay (AssembleView,
  // gizmo mode 19). Upload is a no-op (empty buffers) outside that gate.
  if (!uploadAssemblyMeasureBuffers(updates, dirtyFlags))
    return false;
  return true;
}


bool RhiViewportRenderer::uploadCameraUniform(QRhiResourceUpdateBatch *updates)
{
  rhiTrace("uploadCameraUniform-enter");
  if (updates == nullptr || rhi() == nullptr)
    return false;

  // uploadChannelsForCanvas is the sole upload gate. A stationary camera
  // still needs a fresh block when the section plane or overhang changes.
  // D3D12 requires uniform buffers to be 256-byte aligned (HLSL cbuffer
  // minimum size). The MVP matrix is 64 bytes, but the backing buffer must be
  // padded to a 256-byte boundary or D3D12's setShaderResources reads past the
  // buffer end and segfaults. D3D11/Vulkan/Metal tolerate the smaller size,
  // so this only manifests under D3D12. We allocate 256 bytes, upload only
  // the 64-byte MVP, and leave the rest as padding.
  if (!ensureBuffer(m_cameraUniformBuffer, 256, m_cameraUniformBufferBytes, QRhiBuffer::UniformBuffer))
    return false;

  // Empirical (runtime-verified 2026-10-09, D3D11 + QQuickRhiItem): the item
  // compositor presents the offscreen color texture with a vertical flip
  // relative to raw NDC. D3D11's clipSpaceCorrMatrix is a Z-only remap
  // ("Y is already good", qrhid3d11.cpp:601-611 -- probe-confirmed on this
  // Qt 6.10.2 build), yet a scene rendered through it alone came out upside
  // down (origin axes at the near bed corner, Z arrow pointing down). Fold
  // the compensating clip-Y flip in here so the presented image matches the
  // GL-style camera convention the pick/anchor math already assumes.
  QMatrix4x4 corrected = rhi()->clipSpaceCorrMatrix() * m_cameraMvp;
  {
    QMatrix4x4 flipY;
    flipY.scale(1.0f, -1.0f, 1.0f);
    corrected = flipY * corrected;
  }
  // B5-B: mirror the same flip-compensated clip matrix the overlay capture
  // math consumes (the projector frame's view_project_matrix derivation).
  // Post to the GUI thread; QQuickItem signals must never fire from render().
  if (m_viewport && (!m_hasLastMirroredVpm || m_lastMirroredVpm != corrected)) {
    m_lastMirroredVpm = corrected;
    m_hasLastMirroredVpm = true;
    QVariantList matrix;
    matrix.reserve(16);
    const float *v = corrected.constData();
    // Column-major (QMatrix4x4 storage) -> row-major for the QML contract.
    for (int r = 0; r < 4; ++r)
      for (int c = 0; c < 4; ++c)
        matrix.append(double(v[c * 4 + r]));
    const QPointer<RhiViewport> target = m_viewport;
    QMetaObject::invokeMethod(
        target.data(),
        [target, matrix = std::move(matrix)] {
          if (target)
            target->setViewProjectionMatrix(matrix);
        },
        Qt::QueuedConnection);
  }

  // Phase 209 (MIT-02 / Seam B): pack MVP + gizmoCenter + gizmoScale into a
  // single 80-byte struct and issue ONE updateDynamicBuffer. Previously this
  // was three separate sub-range writes (offsets 0/64/76); each enqueued a
  // distinct upload record on the same buffer, forcing the D3D12 backend to
  // coalesce them and risking an off-by-one during SRB bind (a plausible
  // 0xC0000005 source). The pack matches the GLSL std140 CameraBlock exactly
  // (see CameraBlockPacked above): mesh shader reads only the first 64 bytes
  // (mat4 mvp), gizmo shader reads the full 80. gizmoScale is the S4
  // single-sourced distance-based value (clamped to >= 5) the grabber pick
  // resolves through the same helper.
  const float gizmoScale = GizmoMath::gizmoWorldScale(m_gizmoCenter, m_cameraEye);
  CameraBlockPacked packed;
  std::memcpy(packed.mvp, corrected.constData(), 16 * sizeof(float));
  packed.gizmoCenter[0] = m_gizmoCenter.x();
  packed.gizmoCenter[1] = m_gizmoCenter.y();
  packed.gizmoCenter[2] = m_gizmoCenter.z();
  packed.gizmoScale = gizmoScale;
  std::memcpy(packed.view, m_cameraView.constData(), 16 * sizeof(float));
  // P15.3 (OUTOFBED): print volume uniforms in Qt scene coordinates
  // (PrepareSceneData::updatePrintVolume mirrors GLCanvas3D.cpp:7177-7205).
  const PrepareSceneData::PrintVolume &pv = m_prepareScene.printVolume();
  packed.printVolumeType = float(pv.type);
  packed.printVolumeXy[0] = pv.xyData.x();
  packed.printVolumeXy[1] = pv.xyData.y();
  packed.printVolumeXy[2] = pv.xyData.z();
  packed.printVolumeXy[3] = pv.xyData.w();
  packed.printVolumeZ[0] = pv.zMin;
  packed.printVolumeZ[1] = pv.zMax;
  packed.extruderHeightData[0] = pv.extruderHeights[0];
  packed.extruderHeightData[1] = pv.extruderHeights[1];
  // Tint scope: model-volume canvases only (pin sets the uniform in
  // GLVolumeCollection::render; the preview toolpath shader has no such
  // term). Assemble keeps it, matching upstream's shared render path.
  const bool extruderTintActive = pv.extruderHeightTint && m_canvasType != RhiViewport::CanvasPreview;
  packed.extruderHeightData[2] = extruderTintActive ? 2.0f : 0.0f;
  // SHADER-PORT v6 (gouraud_light.fs:4 / gouraud.fs:263): the prepare scene
  // never emits (emission 0.0; upstream passes 0.0 for models and the bed
  // model, 3DBed.cpp:694, GCodeViewer.cpp:257) and model volumes mix toward
  // ZERO outside the print volume.
  packed.emissionFactor = 0.0f;
  packed.mixTarget = 0.0f;
  packed.clippingPlane[0] = 0.0f;
  packed.clippingPlane[1] = 0.0f;
  packed.clippingPlane[2] = 0.0f;
  packed.clippingPlane[3] = 0.0f;
  packed.overhangParams[0] = 0.0f;
  packed.overhangParams[1] = 0.0f;
  packed.overhangParams[2] = 0.0f;
  packed.overhangParams[3] = 0.0f;
  // Batch 4B: hovered/dragged gizmo handle ids for the lit grabber shader.
  packed.gizmoFx[0] = float(m_hoveredGizmoHandle);
  packed.gizmoFx[1] = float(m_draggedGizmoHandle);
  packed.gizmoFx[2] = 0.0f;
  packed.gizmoFx[3] = 0.0f;

  // GPU real-time paint clipping plane + support overhang highlight (Prepare/Assemble only).
  // Batch 4B: GizmoFuzzySkin (20) paints through the shared overlay path.
  // texture displacement (22) rides the same plane --
  // its mask brush uses the shared cross-section (upstream PainterBase
  // clipping plane, Alt+wheel).
  const bool isPaintMode = RhiViewport::isPaintGizmoMode(m_gizmoMode);
  if (m_canvasType != RhiViewport::CanvasPreview && isPaintMode) {
    std::memcpy(packed.clippingPlane, m_paintPlane.data(), sizeof(packed.clippingPlane));
    if (m_gizmoMode == 6 && m_paintOverhangAngle > 0.0f) {
      packed.overhangParams[0] = OWzx::computeOverhangNormalYThreshold(m_paintOverhangAngle);
      packed.overhangParams[1] = 1.0f;
    }
  }
  updates->updateDynamicBuffer(m_cameraUniformBuffer.get(), 0,
                               240, &packed);
  rhiTrace("seamB-packed");

  // Paint overlay UBO variant: keeps clippingPlane so painted facets clip in
  // lockstep with the mesh, but disables overhangParams so painted enforcer/
  // blocker colors stay pure without red overhang tinting.
  if (ensureBuffer(m_paintOverlayUniformBuffer, 256, m_paintOverlayUniformBufferBytes,
                   QRhiBuffer::UniformBuffer)
      && m_paintOverlayUniformBuffer) {
    CameraBlockPacked paintPacked = packed;
    paintPacked.overhangParams[0] = 0.0f;
    paintPacked.overhangParams[1] = 0.0f;
    updates->updateDynamicBuffer(m_paintOverlayUniformBuffer.get(), 0,
                                 240, &paintPacked);
    if (!m_paintOverlaySrb) {
      m_paintOverlaySrb.reset(rhi()->newShaderResourceBindings());
      m_paintOverlaySrb->setBindings({
          QRhiShaderResourceBinding::uniformBuffer(
              0, QRhiShaderResourceBinding::VertexStage
                     | QRhiShaderResourceBinding::FragmentStage,
              m_paintOverlayUniformBuffer.get())});
      if (!m_paintOverlaySrb->create())
        m_paintOverlaySrb.reset();
    }
  }

  // Zero paint clipping/overhang on bed and axes UBO variants.
  CameraBlockPacked unclipped = packed;
  std::memset(unclipped.clippingPlane, 0, sizeof(unclipped.clippingPlane));
  std::memset(unclipped.overhangParams, 0, sizeof(unclipped.overhangParams));

  // P15.8 (BOLDGRID) v2: bold-line params ride the camera gate — a viewport
  // resize explicitly re-arms this channel even at constant aspect with
  // the same dirty channel. Values mirror upstream render_grid: width
  // uniform 0.25 clamps to the 1px core, aa_radius 0.5
  // (PartPlate.cpp:1045, dashed_thick_lines.gs).
  if (ensureBuffer(m_boldLineParamBuffer, 256, m_boldLineParamBufferBytes,
                   QRhiBuffer::UniformBuffer)) {
    m_cameraPixelSize = renderTarget()->pixelSize();
    const float boldParams[8] = {
        float(renderTarget()->pixelSize().width()),
        float(renderTarget()->pixelSize().height()),
        1.0f,  // core width (px)
        0.5f,  // aa radius (px)
        rhi()->isClipDepthZeroToOne() ? 0.0f : -1.0f, 0, 0, 0,
    };
    updates->updateDynamicBuffer(m_boldLineParamBuffer.get(), 0,
                                 sizeof(boldParams), boldParams);
  }

  // SHADER-PORT v6: the lit pipeline is shared by model volumes, the bed
  // frame STL and the origin axes, but upstream binds different shaders (and
  // therefore different print-volume semantics) per draw:
  //   bed frame -> hotbed shader: outside mixes toward WHITE, 0.3333
  //                (hotbed.fs:43) -- the light outer rim, not a dark edge;
  //   axes      -> gouraud_light shader: NO print-volume test at all. The
  //                upstream ungated-volume encoding is type = -1
  //                (3DScene.cpp:260), which skips the mix in model_lit.frag.
  // Both variants are the same 192-byte pack in their own UBO + SRB; the
  // model-volume path keeps the shared m_srb. Failure falls back to the
  // shared UBO (previous behavior) instead of failing the scene.
  if (ensureBuffer(m_bedLitUniformBuffer, 256, m_bedLitUniformBufferBytes,
                   QRhiBuffer::UniformBuffer)
      && m_bedLitUniformBuffer) {
    unclipped.mixTarget = 1.0f; // hotbed.fs:43
    // Upstream pins the hotbed print-volume z lower bound to -1 regardless of
    // the real volume (3DBed.cpp:706-708: zs[0] = -1 before
    // set_uniform("print_volume.z_data", zs)), so frame parts below the bed
    // plane pass the z check -- only XY-outside parts lift toward WHITE. The
    // shared pack's zMin=0 would flag the whole sub-bed skirt.
    unclipped.printVolumeZ[0] = -1.0f;
    unclipped.extruderHeightData[2] = 0.0f; // hotbed.fs has no per-extruder tint
    updates->updateDynamicBuffer(m_bedLitUniformBuffer.get(), 0, 224, &unclipped);
    unclipped.mixTarget = 0.0f;
    unclipped.printVolumeZ[0] = pv.zMin;
    unclipped.extruderHeightData[2] = extruderTintActive ? 2.0f : 0.0f;
    if (!m_bedLitSrb) {
      m_bedLitSrb.reset(rhi()->newShaderResourceBindings());
      m_bedLitSrb->setBindings({
          QRhiShaderResourceBinding::uniformBuffer(
              0, QRhiShaderResourceBinding::VertexStage
                     | QRhiShaderResourceBinding::FragmentStage,
              m_bedLitUniformBuffer.get())});
      if (!m_bedLitSrb->create())
        m_bedLitSrb.reset();
    }
  }
  if (ensureBuffer(m_axesLitUniformBuffer, 256, m_axesLitUniformBufferBytes,
                   QRhiBuffer::UniformBuffer)
      && m_axesLitUniformBuffer) {
    unclipped.printVolumeType = -1.0f; // gouraud_light has no print-volume test
    unclipped.extruderHeightData[2] = 0.0f;
    updates->updateDynamicBuffer(m_axesLitUniformBuffer.get(), 0, 224, &unclipped);
    unclipped.extruderHeightData[2] = extruderTintActive ? 2.0f : 0.0f;
    unclipped.printVolumeType = float(pv.type);
    if (!m_axesLitSrb) {
      m_axesLitSrb.reset(rhi()->newShaderResourceBindings());
      m_axesLitSrb->setBindings({
          QRhiShaderResourceBinding::uniformBuffer(
              0, QRhiShaderResourceBinding::VertexStage
                     | QRhiShaderResourceBinding::FragmentStage,
              m_axesLitUniformBuffer.get())});
      if (!m_axesLitSrb->create())
        m_axesLitSrb.reset();
    }
  }

  return true;
}

bool RhiViewportRenderer::ensureBuffer(std::unique_ptr<QRhiBuffer> &buffer,
                                       quint32 byteSize,
                                       quint32 &storedSize,
                                       QRhiBuffer::UsageFlags usage)
{
  m_deviceContext.attach(rhi(), renderTarget() ? renderTarget()->renderPassDescriptor() : nullptr);
  const bool ok = m_deviceContext.ensureBuffer(buffer, byteSize, storedSize, usage);
  if (!ok && byteSize > 0)
    m_pipelineFailed = true;
  return ok;
}

bool RhiViewportRenderer::ensureDynamicBuffer(std::unique_ptr<QRhiBuffer> &buffer,
                                              quint32 byteSize,
                                              quint32 &storedCapacity,
                                              QRhiBuffer::UsageFlags usage)
{
  m_deviceContext.attach(rhi(), renderTarget() ? renderTarget()->renderPassDescriptor() : nullptr);
  const bool ok = m_deviceContext.ensureDynamicBuffer(buffer, byteSize, storedCapacity, usage);
  if (!ok && byteSize > 0)
    m_pipelineFailed = true;
  return ok;
}

bool RhiViewportRenderer::ensurePaintOverlayPipeline()
{
  if (m_paintOverlayPipeline)
    return true;
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr || m_srb == nullptr)
    return false;

  const QShader vertexShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/paint_instanced.vert.qsb"));
  const QShader fragmentShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_p3.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
    return false;

  QRhiVertexInputLayout inputLayout;
  static_assert(sizeof(QVector3D) == 3 * sizeof(float));
  inputLayout.setBindings({
      QRhiVertexInputBinding(sizeof(QVector3D)),
      QRhiVertexInputBinding(sizeof(PaintInstance), QRhiVertexInputBinding::PerInstance)});
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, 0),
      QRhiVertexInputAttribute(1, 1, QRhiVertexInputAttribute::Float4, 0),
      QRhiVertexInputAttribute(1, 2, QRhiVertexInputAttribute::Float4, 16),
      QRhiVertexInputAttribute(1, 3, QRhiVertexInputAttribute::Float4, 32),
      QRhiVertexInputAttribute(1, 4, QRhiVertexInputAttribute::Float4, 48),
      QRhiVertexInputAttribute(1, 5, QRhiVertexInputAttribute::Float4, offsetof(PaintInstance, color)),
  });

  m_renderPassDescriptor = renderTarget()->renderPassDescriptor();
  m_paintOverlayPipeline.reset(rhi()->newGraphicsPipeline());
  m_paintOverlayPipeline->setSampleCount(renderTarget()->sampleCount());
  m_paintOverlayPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
  m_paintOverlayPipeline->setShaderStages({
      QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
      QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
  });
  m_paintOverlayPipeline->setShaderResourceBindings(
      m_paintOverlaySrb ? m_paintOverlaySrb.get() : m_srb.get());
  m_paintOverlayPipeline->setVertexInputLayout(inputLayout);
  m_paintOverlayPipeline->setRenderPassDescriptor(m_renderPassDescriptor);
  m_paintOverlayPipeline->setDepthTest(true);
  m_paintOverlayPipeline->setDepthWrite(true);
  // Negative depth bias pulls painted facets cleanly in front of coplanar base
  // mesh triangles across Metal/D3D11/D3D12/OpenGL without Z-fighting.
  m_paintOverlayPipeline->setDepthBias(-2);
  m_paintOverlayPipeline->setSlopeScaledDepthBias(-1.5f);
  m_paintOverlayPipeline->setTargetBlends({});
  if (!m_paintOverlayPipeline->create()) {
    m_paintOverlayPipeline.reset();
    return false;
  }
  return true;
}

bool RhiViewportRenderer::ensureBgGradientResources(QRhiResourceUpdateBatch *updates)
{
  if (rhi() == nullptr || renderTarget() == nullptr)
    return false;

  if (!ensureBuffer(m_bgGradientVb, 6 * sizeof(float), m_bgGradientVbBytes,
                    QRhiBuffer::VertexBuffer)) {
    return false;
  }
  if (!m_bgGradientVbUploaded && updates != nullptr) {
    static constexpr float kFullscreenTri[6] = {
        -1.0f, -1.0f,
         3.0f, -1.0f,
        -1.0f,  3.0f,
    };
    updates->uploadStaticBuffer(m_bgGradientVb.get(), 0, sizeof(kFullscreenTri), kFullscreenTri);
    m_bgGradientVbUploaded = true;
  }

  if (!ensureBuffer(m_bgGradientUbo, 256, m_bgGradientUboBytes,
                    QRhiBuffer::UniformBuffer)) {
    return false;
  }

  if (!m_bgGradientSrb) {
    m_bgGradientSrb.reset(rhi()->newShaderResourceBindings());
    m_bgGradientSrb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::FragmentStage, m_bgGradientUbo.get()),
    });
    if (!m_bgGradientSrb->create()) {
      m_bgGradientSrb.reset();
      return false;
    }
  }

  if (!m_bgGradientPipeline) {
    const QShader vs = loadShader(QStringLiteral(":/rhi_viewport/shaders/bg_gradient.vert.qsb"));
    const QShader fs = loadShader(QStringLiteral(":/rhi_viewport/shaders/bg_gradient.frag.qsb"));
    if (!vs.isValid() || !fs.isValid())
      return false;

    QRhiVertexInputLayout inputLayout;
    inputLayout.setBindings({QRhiVertexInputBinding(2 * sizeof(float))});
    inputLayout.setAttributes({
        QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float2, 0),
    });

    m_bgGradientPipeline.reset(rhi()->newGraphicsPipeline());
    m_bgGradientPipeline->setSampleCount(renderTarget()->sampleCount());
    m_bgGradientPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
    m_bgGradientPipeline->setShaderStages({
        QRhiShaderStage(QRhiShaderStage::Vertex, vs),
        QRhiShaderStage(QRhiShaderStage::Fragment, fs),
    });
    m_bgGradientPipeline->setShaderResourceBindings(m_bgGradientSrb.get());
    m_bgGradientPipeline->setVertexInputLayout(inputLayout);
    m_bgGradientPipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    m_bgGradientPipeline->setDepthTest(false);
    m_bgGradientPipeline->setDepthWrite(false);
    m_bgGradientPipeline->setTargetBlends({});
    if (!m_bgGradientPipeline->create()) {
      m_bgGradientPipeline.reset();
      return false;
    }
  }
  return true;
}

void RhiViewportRenderer::uploadBgGradientUniform(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || !m_bgGradientUbo)
    return;

  struct BgGradientBlockPacked {
    float topColor[4];
    float bottomColor[4];
    float centerGlow[4];
    float params[4];
  };

  BgGradientBlockPacked packed{};
  const bool darkNow = ThemeState::instance().isDark();
  const bool outOfBedError = (m_canvasType != RhiViewport::CanvasPreview)
      && m_prepareScene.anyVolumeOutside();

  if (outOfBedError) {
    packed.topColor[0] = 0.78f; packed.topColor[1] = 0.22f; packed.topColor[2] = 0.06f; packed.topColor[3] = 1.0f;
    packed.bottomColor[0] = 0.64f; packed.bottomColor[1] = 0.14f; packed.bottomColor[2] = 0.03f; packed.bottomColor[3] = 1.0f;
    packed.centerGlow[0] = 0.86f; packed.centerGlow[1] = 0.26f; packed.centerGlow[2] = 0.08f; packed.centerGlow[3] = 0.35f;
    packed.params[0] = 0.08f;
  } else if (darkNow) {
    packed.topColor[0] = 43.0f / 255.0f; packed.topColor[1] = 45.0f / 255.0f; packed.topColor[2] = 51.0f / 255.0f; packed.topColor[3] = 1.0f;
    packed.bottomColor[0] = 33.0f / 255.0f; packed.bottomColor[1] = 35.0f / 255.0f; packed.bottomColor[2] = 41.0f / 255.0f; packed.bottomColor[3] = 1.0f;
    packed.centerGlow[0] = 65.0f / 255.0f; packed.centerGlow[1] = 68.0f / 255.0f; packed.centerGlow[2] = 78.0f / 255.0f; packed.centerGlow[3] = 0.65f;
    packed.params[0] = 0.08f;
  } else {
    packed.topColor[0] = 220.0f / 255.0f; packed.topColor[1] = 225.0f / 255.0f; packed.topColor[2] = 231.0f / 255.0f; packed.topColor[3] = 1.0f;
    packed.bottomColor[0] = 209.0f / 255.0f; packed.bottomColor[1] = 214.0f / 255.0f; packed.bottomColor[2] = 221.0f / 255.0f; packed.bottomColor[3] = 1.0f;
    packed.centerGlow[0] = 241.0f / 255.0f; packed.centerGlow[1] = 244.0f / 255.0f; packed.centerGlow[2] = 247.0f / 255.0f; packed.centerGlow[3] = 0.55f;
    packed.params[0] = 0.04f;
  }

  updates->updateDynamicBuffer(m_bgGradientUbo.get(), 0, sizeof(packed), &packed);
  m_bgGradientLastClearColor = m_clearColor;
  m_bgGradientLastDark = darkNow;
  m_bgGradientUboDirty = false;
}

void RhiViewportRenderer::renderBackgroundGradient(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || !m_bgGradientPipeline || !m_bgGradientSrb || !m_bgGradientVb)
    return;
  setPipeline(cb, m_bgGradientPipeline.get(), m_bgGradientSrb.get());
  const QRhiCommandBuffer::VertexInput binding(m_bgGradientVb.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(3);
}

QShader RhiViewportRenderer::loadShader(const QString &path) const
{
  return m_deviceContext.loadShader(path);
}

