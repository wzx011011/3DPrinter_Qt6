#include "../RhiViewportRenderer.h"
#include "../RhiViewport.h"
#include "core/rendering/AssemblyMeasureGeometry.h"
#include "core/rendering/GizmoCenter.h"
#include "core/rendering/GizmoGeometry.h"
#include "core/rendering/GizmoMath.h"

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
#include <cstddef>
#include <cstring>

namespace {
bool rhiPreviewPerfEnabled()
{
  static const bool enabled = qEnvironmentVariableIsSet("OWZX_RHI_PREVIEW_PERF");
  return enabled;
}
} // namespace

// ===========================================================================
// Phase 95 (THUMBCAP-01/02/03): offscreen thumbnail capture infrastructure.
// Replaces the RhiViewport::requestThumbnailCapture solid-color stub with a
// real QRhi texture readback. The thumbnail RT is single-sample (frozen
// decision 2: no MSAA resolve), sized to the requested thumbnail dimensions
// (frozen decision 1: Option A offscreen RT), and rendered AFTER the on-screen
// pass completes. The readback is async (completes on a later frame), so the
// renderer polls the result at the start of render() and delivers the QImage
// back to the item via a queued callback (frozen decision 3: synchronize()
// queue pattern + queued signal).
// ===========================================================================
void RhiViewportRenderer::releaseThumbnailResources()
{
  m_thumbnailFillPipeline.reset();
  m_thumbnailLinePipeline.reset();
  // O1 (TINT): thumbnail tint pipelines + the SRB bound to the thumbnail UBO.
  m_thumbnailInstancedPipeline.reset();
  m_thumbnailInstanceBuffer.reset();
  m_thumbnailInstanceBufferBytes = 0;
  m_thumbnailInstances.clear();
  m_thumbnailDrawGroups.clear();
  m_thumbnailTintPipeline.reset();
  m_thumbnailP3fPipeline.reset();
  m_thumbnailP3fSrb.reset();
  m_batchPickTintSrb.reset();
  m_batchTintSrbMatrixBytes = 0;
  m_batchTintSrbPickBytes = 0;
  m_batchTintSrbGhostBytes = 0;
  m_thumbnailSrb.reset();
  m_thumbnailUniformBuffer.reset();
  m_thumbnailUniformBufferBytes = 0;
  // The render target references this descriptor, so destroy the target before
  // releasing the descriptor. Keep both operations on the render thread.
  m_thumbnailRenderTarget.reset();
  if (m_thumbnailRenderPassDescriptor != nullptr) {
    delete m_thumbnailRenderPassDescriptor;
    m_thumbnailRenderPassDescriptor = nullptr;
  }
  m_thumbnailTexture.reset();
  m_thumbnailDepthBuffer.reset();
  m_thumbnailReadbackInFlight = false;
  m_thumbnailReadbackResult = {};
  m_thumbnailCameraMvpValid = false;
  m_thumbnailLastBuiltSize = 0;
}

bool RhiViewportRenderer::ensureThumbnailRenderTarget(int size)
{
  if (rhi() == nullptr)
    return false;
  // Already built for this size: reuse.
  if (m_thumbnailRenderTarget && m_thumbnailLastBuiltSize == size)
    return true;

  // Tear down any previous-size RT before rebuilding.
  releaseThumbnailResources();

  // Phase 95 (THUMBCAP-02): single-sample (sample count 1) offscreen texture.
  // No multisample flag, no resolve step. RGBA8 matches the QImage the
  // readback produces.
  m_thumbnailTexture.reset(rhi()->newTexture(QRhiTexture::RGBA8,
                                             QSize(size, size),
                                             /*sampleCount=*/1,
                                             QRhiTexture::RenderTarget));
  if (!m_thumbnailTexture || !m_thumbnailTexture->create()) {
    releaseThumbnailResources();
    return false;
  }

  // Dedicated depth-stencil attachment so offscreen thumbnails (both Main and
  // Picking passes) resolve hidden surfaces and overlapping parts accurately.
  m_thumbnailDepthBuffer.reset(rhi()->newRenderBuffer(QRhiRenderBuffer::DepthStencil,
                                                      QSize(size, size),
                                                      /*sampleCount=*/1));
  if (!m_thumbnailDepthBuffer || !m_thumbnailDepthBuffer->create()) {
    releaseThumbnailResources();
    return false;
  }

  // Offscreen RT needs its OWN QRhiRenderPassDescriptor (the on-screen
  // renderTarget()->renderPassDescriptor() is not compatible with the
  // thumbnail texture format).
  QRhiTextureRenderTargetDescription desc(QRhiColorAttachment(m_thumbnailTexture.get()));
  desc.setDepthStencilBuffer(m_thumbnailDepthBuffer.get());
  m_thumbnailRenderTarget.reset(rhi()->newTextureRenderTarget(desc));
  m_thumbnailRenderPassDescriptor = m_thumbnailRenderTarget->newCompatibleRenderPassDescriptor();
  m_thumbnailRenderTarget->setRenderPassDescriptor(m_thumbnailRenderPassDescriptor);
  if (!m_thumbnailRenderTarget->create()) {
    releaseThumbnailResources();
    return false;
  }

  // Build the thumbnail pipelines reusing the SAME .qsb shaders and vertex
  // input layout as the on-screen m_fillPipeline/m_linePipeline, but bound to
  // the thumbnail RPD. They are separate instances because the render-pass
  // descriptors differ (cannot reuse on-screen pipelines for the offscreen RT).
  QShader vertexShader = loadShader(QStringLiteral(":/rhi_viewport/shaders/rhi_viewport.vert.qsb"));
  QShader fragmentShader = loadShader(QStringLiteral(":/rhi_viewport/shaders/rhi_viewport.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid()) {
    releaseThumbnailResources();
    return false;
  }

  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({QRhiVertexInputBinding(sizeof(Vertex))});
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, offsetof(Vertex, x)),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float4, offsetof(Vertex, r)),
  });

  // Dedicated uniform buffer + SRB for the thumbnail pass (Phase 95 REVIEW W-2).
  // Same 256-byte aligned Dynamic layout as the on-screen m_cameraUniformBuffer,
  // but a separate instance so the thumbnail pass never overwrites the on-screen
  // camera UBO. The thumbnail pipelines bind this SRB, not m_srb.
  if (!ensureBuffer(m_thumbnailUniformBuffer,
                    256,  // 256-byte aligned for D3D12 cbuffer (matches on-screen)
                    m_thumbnailUniformBufferBytes,
                    QRhiBuffer::UniformBuffer)) {
    releaseThumbnailResources();
    return false;
  }
  m_thumbnailSrb.reset(rhi()->newShaderResourceBindings());
  m_thumbnailSrb->setBindings({
      QRhiShaderResourceBinding::uniformBuffer(0,
                                               QRhiShaderResourceBinding::VertexStage,
                                               m_thumbnailUniformBuffer.get())
  });
  if (!m_thumbnailSrb->create()) {
    releaseThumbnailResources();
    return false;
  }

  auto buildOne = [&](std::unique_ptr<QRhiGraphicsPipeline> &pipe,
                      QRhiGraphicsPipeline::Topology topology) -> bool {
    pipe.reset(rhi()->newGraphicsPipeline());
    pipe->setTopology(topology);
    pipe->setShaderStages({
        QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
        QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
    });
    // Bind the dedicated thumbnail SRB (Phase 95 REVIEW W-2): the thumbnail
    // pipelines read the thumbnail-aspect MVP from m_thumbnailUniformBuffer,
    // not the shared on-screen camera UBO.
    pipe->setShaderResourceBindings(m_thumbnailSrb.get());
    pipe->setVertexInputLayout(inputLayout);
    pipe->setRenderPassDescriptor(m_thumbnailRenderPassDescriptor);
    pipe->setDepthTest(true);
    pipe->setDepthWrite(true);
    pipe->setTargetBlends({});
    if (!pipe->create()) {
      pipe.reset();
      return false;
    }
    return true;
  };

  if (!buildOne(m_thumbnailFillPipeline, QRhiGraphicsPipeline::Triangles)
      || !buildOne(m_thumbnailLinePipeline, QRhiGraphicsPipeline::Lines)) {
    releaseThumbnailResources();
    return false;
  }



  m_thumbnailLastBuiltSize = size;
  return true;
}

void RhiViewportRenderer::renderThumbnailPass(QRhiCommandBuffer *cb)
{
  // Phase 95 (THUMBCAP-01): render the SAME scene (bed fill + grid lines +
  // model mesh) as the on-screen View3D/AssembleView pass, but into the
  // offscreen thumbnail RT. Reuses the on-screen vertex buffers + SRB.
  // Thumbnail capture is a View3D/AssembleView feature; Preview thumbnails are
  // out of scope for this phase (gated by the m_canvasType != CanvasPreview
  // check in the caller).
  if (cb == nullptr || m_thumbnailRenderTarget == nullptr)
    return;

  // Re-upload the camera uniform with the thumbnail aspect ratio. The
  // thumbnail is square so aspect = 1.0 (no distortion). Use the item's
  // cameraMvp(1.0f) so the offscreen pass does not inherit the on-screen
  // viewport's wide aspect ratio.
  const QMatrix4x4 thumbnailMvp = m_thumbnailCameraMvpValid
      ? m_thumbnailCameraMvp
      : m_cameraMvp;

  QRhiResourceUpdateBatch *thumbUpdates = rhi()->nextResourceUpdateBatch();
  // Upload the thumbnail-aspect MVP into the DEDICATED thumbnail uniform buffer
  // (Phase 95 REVIEW W-2). This leaves the on-screen m_cameraUniformBuffer
  // untouched, so no next-frame refresh is needed to restore the on-screen MVP.
  // Only the 64-byte MVP is written; the tail is zero-initialized/irrelevant
  // for the thumbnail (no gizmos drawn).
  const QMatrix4x4 corrected = rhi()->clipSpaceCorrMatrix() * thumbnailMvp;
  thumbUpdates->updateDynamicBuffer(m_thumbnailUniformBuffer.get(), 0, 64,
                                    corrected.constData());
  if (instancedChunkPathActive()) {
    prepareInstancedThumbnailInstances(thumbUpdates,
                                       m_thumbnailVariant == ThumbnailPicking);
  }

  cb->beginPass(m_thumbnailRenderTarget.get(), m_clearColor, {1.0f, 0}, thumbUpdates);
  resetPassBindings();
  cb->setViewport(QRhiViewport(0, 0, float(m_thumbnailLastBuiltSize),
                               float(m_thumbnailLastBuiltSize)));
  setSrb(cb, m_thumbnailSrb.get());

  // Bed fill (triangles).
  if (m_prepareScene.showBed() && m_bedFillBuffer && m_bedFillVertexCount > 0) {
    setPipeline(cb, m_thumbnailFillPipeline.get());
    const QRhiCommandBuffer::VertexInput fillBinding(m_bedFillBuffer.get(), 0);
    cb->setVertexInput(0, 1, &fillBinding);
    cb->draw(m_bedFillVertexCount);
  }
  // Bed grid lines.
  if (m_prepareScene.showBed() && m_bedLineBuffer && m_bedLineVertexCount > 0) {
    setPipeline(cb, m_thumbnailLinePipeline.get());
    const QRhiCommandBuffer::VertexInput lineBinding(m_bedLineBuffer.get(), 0);
    cb->setVertexInput(0, 1, &lineBinding);
    cb->draw(m_bedLineVertexCount);
  }
  // P15.8 (BOLDGRID) v3: the fine grid left the 1px bed line buffer (it rides
  // the screen-space strip pipeline on the main pass); thumbnails draw it
  // from their own 1px list so the small render keeps the full grid.
  if (m_prepareScene.showBed() && m_thumbnailBedFineBuffer
      && m_thumbnailBedFineVertexCount > 0) {
    setPipeline(cb, m_thumbnailLinePipeline.get());
    const QRhiCommandBuffer::VertexInput fineBinding(m_thumbnailBedFineBuffer.get(), 0);
    cb->setVertexInput(0, 1, &fineBinding);
    cb->draw(m_thumbnailBedFineVertexCount);
  }
  // Model mesh (triangles) — the actual rendered scene, not just a clear color.
  if (instancedChunkPathActive()) {
    renderInstancedThumbnailModels(cb);
  } else if (m_thumbnailVariant == ThumbnailPicking) {
    // G-04 + O1 (TINT): the picking pass draws the model VB per batch with
    // the pick palette UBO (one flat palette color per ModelBatch keyed by
    // sourceObjectIndex) -- the upstream pick_thumbnail family
    // (Plater.cpp:12086-12094). No recolored vertex duplicate.
    if (m_modelVertexBuffer && m_modelVertexCount > 0
        && ensureThumbnailTintPipeline() && ensureBatchTintSrbs()) {
      setPipeline(cb, m_thumbnailTintPipeline.get());
      const QRhiCommandBuffer::VertexInput pickBinding(m_modelVertexBuffer.get(), 0);
      const bool pickIndexed = indexedModelPathActive()
          && m_modelIndexBuffer && m_modelIndexCount > 0;
      if (pickIndexed) {
        cb->setVertexInput(0, 1, &pickBinding, m_modelIndexBuffer.get(), 0,
                           QRhiCommandBuffer::IndexUInt32);
      } else {
        cb->setVertexInput(0, 1, &pickBinding);
      }
      // Some RHI backends report ubufAlignment() == 1 (macOS GL); sizing the
      // per-slot UBOs from it would allocate below the 64-byte matrix
      // payload and overflow every upload. Clamp to 64 -- a multiple of
      // every alignment <= 64, so the dynamic-offset invariant holds.
      const quint32 stride = qMax(quint32(rhi()->ubufAlignment()), quint32(64));
      const bool pickRangesValid = m_batchOpaqueFirstVertex.size()
          == m_prepareScene.modelBatches().size();
      int pickSlot = 0;
      for (const PrepareSceneData::ModelBatch &batch : m_prepareScene.modelBatches()) {
        const int slot = pickSlot++;
        if (batch.translucent || !pickRangesValid)
          continue;
        if (pickIndexed
            && (batch.indexCount < 3
                || batch.firstIndex < 0
                || qsizetype(batch.firstIndex) + batch.indexCount > m_modelIndexCount))
          continue;
        // O2: draw base into the opaque VB (direct firstVertex on the
        // full indexed stream; compacted position on soup).
        const quint32 drawFirst = pickIndexed
            ? quint32(batch.firstVertex)
            : m_batchOpaqueFirstVertex.at(slot);
        if (!pickIndexed
            && qsizetype(drawFirst) + batch.vertexCount > m_modelVertexCount)
          continue;
        const quint32 matrixDyn = quint32(batch.blobIndex < 0 ? 0 : batch.blobIndex) * stride;
        const quint32 tintDyn = quint32(slot) * stride;
        const QRhiCommandBuffer::DynamicOffset offsets[2] = {
            QRhiCommandBuffer::DynamicOffset(1, matrixDyn),
            QRhiCommandBuffer::DynamicOffset(2, tintDyn)};
        cb->setShaderResources(m_batchPickTintSrb.get(), 2, offsets);
        if (pickIndexed)
          cb->drawIndexed(batch.indexCount, 1, batch.firstIndex);
        else
          cb->draw(quint32(batch.vertexCount), 1, drawFirst);
      }
    }
  } else if (m_modelVertexBuffer && m_modelVertexCount > 0) {
    if (indexedModelPathActive() && m_modelIndexBuffer && m_modelIndexCount > 0
        && ensureThumbnailP3fPipeline() && ensureBatchTintSrbs()) {
      // O1 (TINT): indexed path -- the VB is the volume-local unique-vertex
      // stream, so the soup single-draw fill would render garbage. Draw per
      // batch through the flat p3f pipeline with the BatchBlock matrices.
      setPipeline(cb, m_thumbnailP3fPipeline.get());
      const QRhiCommandBuffer::VertexInput modelBinding(m_modelVertexBuffer.get(), 0);
      cb->setVertexInput(0, 1, &modelBinding, m_modelIndexBuffer.get(), 0,
                         QRhiCommandBuffer::IndexUInt32);
      // Some RHI backends report ubufAlignment() == 1 (macOS GL); sizing the
      // per-slot UBOs from it would allocate below the 64-byte matrix
      // payload and overflow every upload. Clamp to 64 -- a multiple of
      // every alignment <= 64, so the dynamic-offset invariant holds.
      const quint32 stride = qMax(quint32(rhi()->ubufAlignment()), quint32(64));
      for (const PrepareSceneData::ModelBatch &batch : m_prepareScene.modelBatches()) {
        if (batch.translucent || batch.indexCount < 3
            || qsizetype(batch.firstVertex) + batch.vertexCount > m_modelVertexCount)
          continue;
        const QRhiCommandBuffer::DynamicOffset offsets[1] = {
            QRhiCommandBuffer::DynamicOffset(
                1, quint32(batch.blobIndex < 0 ? 0 : batch.blobIndex) * stride)};
        cb->setShaderResources(m_thumbnailP3fSrb.get(), 1, offsets);
        cb->drawIndexed(batch.indexCount, 1, batch.firstIndex);
      }
    } else {
      setPipeline(cb, m_thumbnailFillPipeline.get());
      const QRhiCommandBuffer::VertexInput modelBinding(m_modelVertexBuffer.get(), 0);
      cb->setVertexInput(0, 1, &modelBinding);
      cb->draw(m_modelVertexCount);
    }
  }

  cb->endPass();
}

void RhiViewportRenderer::issueThumbnailReadback(QRhiResourceUpdateBatch *updates)
{
  // Phase 95 (THUMBCAP-01): issue the async readback. readBackTexture completes
  // on a later frame; the result is polled in render() via
  // m_thumbnailReadbackResult.data becoming non-empty.
  if (updates == nullptr || m_thumbnailTexture == nullptr)
    return;
  m_thumbnailReadbackResult = {};
  QRhiReadbackDescription rb(m_thumbnailTexture.get());
  updates->readBackTexture(rb, &m_thumbnailReadbackResult);
}

void RhiViewportRenderer::deliverCompletedThumbnail()
{
  // Phase 95 (THUMBCAP-01/03): construct the QImage from the completed
  // readback result and post it to the GUI thread via a queued
  // QMetaObject::invokeMethod to RhiViewport::deliverThumbnail. The QRhi
  // readback produces raw RGBA8 pixel bytes in m_thumbnailReadbackResult.data
  // (format == QRhiTexture::RGBA8); wrap them into a QImage.
  if (m_viewportItem == nullptr)
    return;

  const QSize size(m_thumbnailResultSize, m_thumbnailResultSize);
  if (m_thumbnailReadbackResult.data.isEmpty() || size.isEmpty())
    return;

  // QRhiReadbackResult.format is QRhiTexture::Format. The thumbnail RT is
  // RGBA8, so the bytes are 4 bytes/pixel in R,G,B,A order. QImage's
  // Format_RGBA8888 matches that byte order exactly (no swizzle needed).
  // The QImage is constructed as a non-owning view over the readback buffer,
  // then copy()'d into a deep copy with its own pixel buffer in the SAME
  // expression. This guarantees the detached copy is the only thing handed
  // to the queued invokeMethod, so a future readback (or any mutation of
  // m_thumbnailReadbackResult.data) can never reach the delivered image.
  // (Phase 95 REVIEW W-1 hardening.)
  QImage image = QImage(reinterpret_cast<const uchar *>(m_thumbnailReadbackResult.data.constData()),
                        size.width(), size.height(), size.width() * 4,
                        QImage::Format_RGBA8888).copy();

  const int plateIndex = m_thumbnailResultPlateIndex;
  const int variant = m_thumbnailVariant;
  const QPointer<RhiViewport> viewport = m_viewportItem;
  if (viewport == nullptr)
    return;
  QMetaObject::invokeMethod(
      viewport.data(),
      [viewport, image, plateIndex, variant]() {
        // The queued callback runs on the GUI thread. Recheck the guarded item
        // there because it may have been destroyed after readback completion.
        if (viewport != nullptr)
          viewport->deliverThumbnail(image, plateIndex, variant);
      },
      Qt::QueuedConnection);
}


// FIX5M (P3 derivative lighting): single-binding model pipeline. The
// fragment stage derives the flat per-face normal from screen-space
// derivatives, so no parallel normal buffer exists on this path. The
// blended twin serves the depth-sorted translucent pass.
bool RhiViewportRenderer::ensureModelP3Pipeline()
{
  if (m_modelP3Pipeline)
    return true;
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr || m_srb == nullptr)
    return false;

  const QShader vertexShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_p3.vert.qsb"));
  const QShader fragmentShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_p3.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
    return false;

  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({
      QRhiVertexInputBinding(sizeof(Vertex)),          // pos3 + color4
  });
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, offsetof(Vertex, x)),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float4, offsetof(Vertex, r)),
  });

  m_renderPassDescriptor = renderTarget()->renderPassDescriptor();
  m_modelP3Pipeline = rhi()->newGraphicsPipeline();
  m_modelP3Pipeline->setSampleCount(renderTarget()->sampleCount());
  m_modelP3Pipeline->setTopology(QRhiGraphicsPipeline::Triangles);
  m_modelP3Pipeline->setShaderStages({
      QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
      QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
  });
  m_modelP3Pipeline->setShaderResourceBindings(m_srb.get());
  m_modelP3Pipeline->setVertexInputLayout(inputLayout);
  m_modelP3Pipeline->setRenderPassDescriptor(m_renderPassDescriptor);
  m_modelP3Pipeline->setDepthTest(true);
  m_modelP3Pipeline->setDepthWrite(true);
  m_modelP3Pipeline->setTargetBlends({});
  if (!m_modelP3Pipeline->create()) {
    delete m_modelP3Pipeline;
    m_modelP3Pipeline = nullptr;
    return false;
  }
  return true;
}

bool RhiViewportRenderer::ensureModelP3BlendPipeline()
{
  if (m_modelP3BlendPipeline)
    return true;
  if (!ensureModelP3Pipeline())
    return false;

  const QShader vertexShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_p3.vert.qsb"));
  const QShader fragmentShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_p3.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
    return false;

  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({
      QRhiVertexInputBinding(sizeof(Vertex)),
  });
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, offsetof(Vertex, x)),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float4, offsetof(Vertex, r)),
  });

  m_renderPassDescriptor = renderTarget()->renderPassDescriptor();
  m_modelP3BlendPipeline = rhi()->newGraphicsPipeline();
  m_modelP3BlendPipeline->setSampleCount(renderTarget()->sampleCount());
  m_modelP3BlendPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
  m_modelP3BlendPipeline->setShaderStages({
      QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
      QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
  });
  m_modelP3BlendPipeline->setShaderResourceBindings(m_srb.get());
  m_modelP3BlendPipeline->setVertexInputLayout(inputLayout);
  m_modelP3BlendPipeline->setRenderPassDescriptor(m_renderPassDescriptor);
  m_modelP3BlendPipeline->setDepthTest(true);
  m_modelP3BlendPipeline->setDepthWrite(false);
  QRhiGraphicsPipeline::TargetBlend blend; // alpha blend, same as lit blend
  m_modelP3BlendPipeline->setTargetBlends({blend});
  if (!m_modelP3BlendPipeline->create()) {
    delete m_modelP3BlendPipeline;
    m_modelP3BlendPipeline = nullptr;
    return false;
  }
  return true;
}

// FIX5M-B3 (step 3): the indexed path arms ONLY when the env switch is
// set AND the scene is volume-local. Default builds keep the exact
// existing behavior.
bool RhiViewportRenderer::indexedModelPathActive() const
{
  return m_indexedPathArmed && m_prepareScene.meshVolumeLocal()
      && !m_prepareScene.modelIndices().isEmpty();
}

bool RhiViewportRenderer::ensureModelP3IndexedPipeline()
{
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr)
    return false;
  if (!ensureBatchMatrixSrb())
    return false;
  // Rebuild when the matrix SRB was replaced (a UBO resize recreates the
  // SRB object; a pipeline holding the replaced one reads a dead resource).
  if (m_modelP3IndexedPipeline && m_modelP3IndexedPipelineSrb == m_batchMatrixSrb)
    return true;
  if (m_modelP3IndexedPipeline) {
    m_modelP3IndexedPipeline->deleteLater();
    m_modelP3IndexedPipeline = nullptr;
  }

  const QShader vertexShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_p3i.vert.qsb"));
  const QShader fragmentShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_p3i.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
    return false;

  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({
      QRhiVertexInputBinding(sizeof(Vertex)),          // pos3 + color4
  });
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, offsetof(Vertex, x)),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float4, offsetof(Vertex, r)),
  });

  m_renderPassDescriptor = renderTarget()->renderPassDescriptor();
  m_modelP3IndexedPipeline = rhi()->newGraphicsPipeline();
  m_modelP3IndexedPipeline->setSampleCount(renderTarget()->sampleCount());
  m_modelP3IndexedPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
  m_modelP3IndexedPipeline->setShaderStages({
      QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
      QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
  });
  m_modelP3IndexedPipeline->setShaderResourceBindings(m_batchMatrixSrb);
  m_modelP3IndexedPipeline->setVertexInputLayout(inputLayout);
  m_modelP3IndexedPipeline->setRenderPassDescriptor(m_renderPassDescriptor);
  m_modelP3IndexedPipeline->setDepthTest(true);
  m_modelP3IndexedPipeline->setDepthWrite(true);
  m_modelP3IndexedPipeline->setTargetBlends({});
  if (!m_modelP3IndexedPipeline->create()) {
    m_modelP3IndexedPipeline->deleteLater();
    m_modelP3IndexedPipeline = nullptr;
    return false;
  }
  m_modelP3IndexedPipelineSrb = m_batchMatrixSrb;
  return true;
}

// FIX5M-B3 (step 2, additive): per-batch world matrices for the volume-
// local model path. Entry stride = rhi()->ubufAlignment() (256B on D3D11/
// Vulkan); each draw selects its batch entry via setShaderResources with a
// dynamic offset. The buffer uploads in full -- batchCount * 256B at most
// (tens of KB), so a drag frame pays a tiny constant upload instead of
// any vertex traffic. Identity entries for world-baked scenes make the
// same pipeline usable by both modes.
bool RhiViewportRenderer::ensureBatchMatrixSrb()
{
  // O1: slot count covers the transform channel AND every batch (identity
  // beyond the channel) so the per-batch dynamic offsets of the tint draws
  // (which run on world-baked soup scenes with an empty channel too) stay
  // in range and read identity.
  const int slotCountSrb = qMax(int(m_prepareScene.batchWorldTransforms().size()),
                                int(m_prepareScene.modelBatches().size()));
  if (m_batchMatrixSrb && m_batchMatrixCount == slotCountSrb)
    return true;
  if (m_pipelineFailed || rhi() == nullptr || m_cameraUniformBuffer == nullptr) {
    return false;
  }

  // Some RHI backends report ubufAlignment() == 1 (macOS GL); sizing the
      // per-slot UBOs from it would allocate below the 64-byte matrix
      // payload and overflow every upload. Clamp to 64 -- a multiple of
      // every alignment <= 64, so the dynamic-offset invariant holds.
      const quint32 stride = qMax(quint32(rhi()->ubufAlignment()), quint32(64));
  const quint32 bytes = quint32(qMax(slotCountSrb, 1)) * stride;
  const bool uboResized = !m_batchMatrixUbo || m_batchMatrixUboBytes != bytes;
  if (!ensureBuffer(m_batchMatrixUbo, bytes, m_batchMatrixUboBytes,
                    QRhiBuffer::UniformBuffer))
    return false;
  // FIX5M-B3: a resized UBO invalidates the SRB that references it (the
  // old buffer object was destroyed inside ensureBuffer) -- rebuild the
  // SRB too, or the BatchBlock binding reads a dead resource and the
  // sphere draws nowhere (the invisible-sphere bug).
  if (uboResized && m_batchMatrixSrb) {
    m_batchMatrixSrb->deleteLater();
    m_batchMatrixSrb = nullptr;
  }

  if (!m_batchMatrixSrb) {
    m_batchMatrixSrb = rhi()->newShaderResourceBindings();
    m_batchMatrixSrb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(0,
                                                 QRhiShaderResourceBinding::VertexStage
                                                     | QRhiShaderResourceBinding::FragmentStage,
                                                 m_cameraUniformBuffer.get()),
        QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(1,
                                                 QRhiShaderResourceBinding::VertexStage,
                                                 m_batchMatrixUbo.get(),
                                                 stride),
    });
    if (!m_batchMatrixSrb->create()) {
      m_batchMatrixSrb->deleteLater();
      m_batchMatrixSrb = nullptr;
      m_pipelineFailed = true;
      return false;
    }
  }
  m_batchMatrixCount = slotCountSrb;
  return true;
}

// FIX5M-B3 (step 2, additive): fill + upload the per-batch matrix array.
// Identity for world-baked scenes; the live channel entry per blob batch
// for the volume-local render scene. O1: identity beyond the channel so
// the tint draws' per-batch offsets always read a valid (identity) entry
// on soup scenes.
bool RhiViewportRenderer::uploadBatchMatrixUbo(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  if (!ensureBatchMatrixSrb())
    return false;
  const QList<QMatrix4x4> &channel = m_prepareScene.batchWorldTransforms();
  const QList<PrepareSceneData::ModelBatch> &batches = m_prepareScene.modelBatches();
  const int batchCount = int(batches.size());
  const int channelCount = int(channel.size());
  const int slotCount = qMax(qMax(channelCount, batchCount), 1);
  // Some RHI backends report ubufAlignment() == 1 (macOS GL); sizing the
  // per-slot UBOs from it would allocate below the 64-byte matrix
  // payload and overflow every upload. Clamp to 64 -- a multiple of
  // every alignment <= 64, so the dynamic-offset invariant holds.
  const quint32 stride = qMax(quint32(rhi()->ubufAlignment()), quint32(64));
  const quint32 bytes = quint32(slotCount) * stride;
  const bool volumeLocal = m_prepareScene.meshVolumeLocal();
  const bool applyExplosion = (m_canvasType == RhiViewport::CanvasAssembleView)
      && !qFuzzyIsNull(m_explosionRatio - 1.0f);
  const bool applyAssemble = (m_canvasType == RhiViewport::CanvasAssembleView)
      && (!m_assembleTransformBySource.isEmpty() || !m_assembleOffsetBySource.isEmpty());
  QHash<int, QMatrix4x4> blobExplosionMatrix;
  if (applyExplosion) {
    QHash<int, PrepareSceneData::ModelBounds> objectBoundsBySource;
    objectBoundsBySource.reserve(batches.size() * 2);
    for (const PrepareSceneData::ModelBatch &batch : batches) {
      if (batch.sourceObjectIndex < 0 || batch.vertexCount <= 0)
        continue;
      auto it = objectBoundsBySource.find(batch.sourceObjectIndex);
      if (it == objectBoundsBySource.end()) {
        objectBoundsBySource.insert(batch.sourceObjectIndex, batch.bounds);
      } else {
        PrepareSceneData::ModelBounds &ub = it.value();
        ub.minX = std::min(ub.minX, batch.bounds.minX);
        ub.minY = std::min(ub.minY, batch.bounds.minY);
        ub.minZ = std::min(ub.minZ, batch.bounds.minZ);
        ub.maxX = std::max(ub.maxX, batch.bounds.maxX);
        ub.maxY = std::max(ub.maxY, batch.bounds.maxY);
        ub.maxZ = std::max(ub.maxZ, batch.bounds.maxZ);
      }
    }
    const float t = m_explosionRatio - 1.0f;
    for (const PrepareSceneData::ModelBatch &batch : batches) {
      if (batch.blobIndex < 0 || batch.sourceObjectIndex < 0 || batch.vertexCount <= 0)
        continue;
      const auto it = objectBoundsBySource.constFind(batch.sourceObjectIndex);
      if (it == objectBoundsBySource.constEnd())
        continue;
      const PrepareSceneData::ModelBounds &ob = it.value();
      const float offX = ((batch.bounds.minX + batch.bounds.maxX) * 0.5f
                          - (ob.minX + ob.maxX) * 0.5f) * t;
      const float offY = ((batch.bounds.minY + batch.bounds.maxY) * 0.5f
                          - (ob.minY + ob.maxY) * 0.5f) * t;
      const float offZ = ((batch.bounds.minZ + batch.bounds.maxZ) * 0.5f
                          - (ob.minZ + ob.maxZ) * 0.5f) * t;
      if (!qFuzzyIsNull(offX) || !qFuzzyIsNull(offY) || !qFuzzyIsNull(offZ)) {
        QMatrix4x4 m;
        m.translate(offX, offY, offZ);
        blobExplosionMatrix.insert(batch.blobIndex, m);
      }
    }
  }
  QHash<int, QMatrix4x4> blobAssembleMatrix;
  if (applyAssemble) {
    for (const PrepareSceneData::ModelBatch &batch : batches) {
      if (batch.blobIndex < 0 || batch.sourceObjectIndex < 0)
        continue;
      const auto tIt = m_assembleTransformBySource.constFind(batch.sourceObjectIndex);
      if (tIt != m_assembleTransformBySource.constEnd()) {
        blobAssembleMatrix.insert(batch.blobIndex, tIt.value());
      } else {
        const auto oIt = m_assembleOffsetBySource.constFind(batch.sourceObjectIndex);
        if (oIt != m_assembleOffsetBySource.constEnd()) {
          QMatrix4x4 m;
          m.translate(oIt.value());
          blobAssembleMatrix.insert(batch.blobIndex, m);
        }
      }
    }
  }
  QByteArray blob;
  blob.resize(int(bytes));
  for (int i = 0; i < slotCount; ++i) {
    QMatrix4x4 mat = (volumeLocal && i < channelCount)
        ? channel.at(i) : QMatrix4x4();
    if (applyExplosion) {
      const auto it = blobExplosionMatrix.constFind(i);
      if (it != blobExplosionMatrix.constEnd())
        mat = it.value() * mat;
    }
    if (applyAssemble) {
      const auto it = blobAssembleMatrix.constFind(i);
      if (it != blobAssembleMatrix.constEnd())
        mat = it.value() * mat;
    }
    memcpy(blob.data() + i * int(stride), mat.constData(), 64);
  }
  updates->updateDynamicBuffer(m_batchMatrixUbo.get(), 0, bytes, blob.constData());
  m_batchMatrixUboDirty = false;
  return true;
}

// O1 (TINT): upload the per-batch pick/ghost tint color channels. Two
// stride-aligned UBOs (16B vec4 payload per slot) -- a few KB against the
// recolored full-model vertex duplicates they replace.
bool RhiViewportRenderer::uploadBatchTintUbos(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  const int batchCount = int(m_prepareScene.modelBatches().size());
  const int slotCount = qMax(batchCount, 1);
  // Some RHI backends report ubufAlignment() == 1 (macOS GL); sizing the
  // per-slot UBOs from it would allocate below the 64-byte matrix
  // payload and overflow every upload. Clamp to 64 -- a multiple of
  // every alignment <= 64, so the dynamic-offset invariant holds.
  const quint32 stride = qMax(quint32(rhi()->ubufAlignment()), quint32(64));
  const quint32 bytes = quint32(slotCount) * stride;

  // Slot payload: vec4 tint + vec4 params (32 of the 64-byte stride).
  // params.x = ghost-shell raft Z offset for the ghost channel (the pick
  // thumbnail channel uploads zeros so the shared model_tint.vert stays a
  // no-op there).
  auto uploadOne = [&](std::unique_ptr<QRhiBuffer> &ubo, quint32 &uboBytes,
                       const QList<QVector4D> &colors, float shellZOffset) -> bool {
    if (!ensureBuffer(ubo, bytes, uboBytes, QRhiBuffer::UniformBuffer))
      return false;
    QByteArray blob;
    blob.resize(int(bytes));
    for (int i = 0; i < slotCount; ++i) {
      char *slot = blob.data() + i * int(stride);
      const QVector4D tint = (i < batchCount && i < colors.size())
          ? colors.at(i) : QVector4D(0.0f, 0.0f, 0.0f, -1.0f);
      memcpy(slot, &tint, 16);
      const float params[4] = {shellZOffset, 0.f, 0.f, 0.f};
      memcpy(slot + 16, params, 16);
    }
    updates->updateDynamicBuffer(ubo.get(), 0, bytes, blob.constData());
    return true;
  };
  if (!uploadOne(m_batchPickTintUbo, m_batchPickTintUboBytes,
                 m_prepareScene.batchPickColors(), 0.0f))
    return false;
  return uploadOne(m_batchGhostTintUbo, m_batchGhostTintUboBytes,
                   m_prepareScene.batchGhostColors(), m_shellZOffsetMm);
}

// O1 (TINT): the tint SRBs. Each binds its pass camera (thumbnail UBO for
// the pick thumbnail, the shared scene camera for the ghost), the shared
// per-batch matrix UBO (dynamic offset) and the pass tint UBO (dynamic
// offset). Built per pass camera: a missing thumbnail UBO must not take
// the ghost down with it (and vice versa). Rebuilt whenever any referenced
// UBO resized -- ensureBuffer destroys the old buffer object, and a SRB
// still referencing it reads a dead resource (the FIX5M-B3
// invisible-sphere lesson).
bool RhiViewportRenderer::ensureBatchTintSrbs()
{
  if (m_pipelineFailed || rhi() == nullptr || !m_batchMatrixUbo
      || !m_batchPickTintUbo || !m_batchGhostTintUbo)
    return false;
  const bool thumbnailReady = m_thumbnailUniformBuffer != nullptr;
  const bool sceneCameraReady = m_cameraUniformBuffer != nullptr;
  const bool stampsMatch =
      m_batchTintSrbMatrixBytes == m_batchMatrixUboBytes
      && m_batchTintSrbPickBytes == m_batchPickTintUboBytes
      && m_batchTintSrbGhostBytes == m_batchGhostTintUboBytes;
  if (stampsMatch
      && (!thumbnailReady || (m_batchPickTintSrb && m_thumbnailP3fSrb))
      && (!sceneCameraReady || m_batchGhostTintSrb))
    return true;

  // Some RHI backends report ubufAlignment() == 1 (macOS GL); sizing the
      // per-slot UBOs from it would allocate below the 64-byte matrix
      // payload and overflow every upload. Clamp to 64 -- a multiple of
      // every alignment <= 64, so the dynamic-offset invariant holds.
      const quint32 stride = qMax(quint32(rhi()->ubufAlignment()), quint32(64));
  auto buildSrb = [&](std::unique_ptr<QRhiShaderResourceBindings> &srb,
                      QRhiBuffer *cameraUbo, QRhiBuffer *tintUbo,
                      bool withTint) -> bool {
    if (srb) {
      // Transfer ownership to QRhi::endFrame() via release()->deleteLater().
      // Calling srb->deleteLater() followed by srb.reset() double-frees the
      // QRhiResource and crashes in QRhi::endFrame() -> qDeleteAll().
      srb.release()->deleteLater();
    }
    srb.reset(rhi()->newShaderResourceBindings());
    const QRhiShaderResourceBinding camera =
        QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage
                   | QRhiShaderResourceBinding::FragmentStage,
            cameraUbo);
    const QRhiShaderResourceBinding matrices =
        QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
            1, QRhiShaderResourceBinding::VertexStage, m_batchMatrixUbo.get(),
            stride);
    if (withTint) {
      // model_tint.vert declares TintBlock at binding 2 in the vertex stage
      // and passes vTint to model_tint.frag. Binding it only to FragmentStage
      // leaves binding 2 unbound in the vertex shader on Metal/Vulkan/D3D.
      const QRhiShaderResourceBinding tints =
          QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
              2, QRhiShaderResourceBinding::VertexStage, tintUbo, stride);
      srb->setBindings({camera, matrices, tints});
    } else {
      srb->setBindings({camera, matrices});
    }
    if (!srb->create()) {
      srb.reset();
      m_pipelineFailed = true;
      return false;
    }
    return true;
  };
  if (m_thumbnailUniformBuffer && (!stampsMatch || !m_batchPickTintSrb || !m_thumbnailP3fSrb)) {
    if (!buildSrb(m_batchPickTintSrb, m_thumbnailUniformBuffer.get(),
                  m_batchPickTintUbo.get(), true))
      return false;
    if (!buildSrb(m_thumbnailP3fSrb, m_thumbnailUniformBuffer.get(), nullptr,
                  false))
      return false;
  }
  if (m_cameraUniformBuffer && (!stampsMatch || !m_batchGhostTintSrb)) {
    if (!buildSrb(m_batchGhostTintSrb, m_cameraUniformBuffer.get(),
                  m_batchGhostTintUbo.get(), true))
      return false;
  }

  m_batchTintSrbMatrixBytes = m_batchMatrixUboBytes;
  m_batchTintSrbPickBytes = m_batchPickTintUboBytes;
  m_batchTintSrbGhostBytes = m_batchGhostTintUboBytes;
  return true;
}

// O1 (TINT): the ghost-shell pass pipeline -- the model_tint shaders over
// the main render pass, blended (SrcAlpha/OneMinusSrcAlpha), depth test on
// and depth write off (mirrors the upstream glDepthMask(GL_FALSE)).
bool RhiViewportRenderer::ensureGhostTintPipeline()
{
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr)
    return false;
  if (!ensureBatchTintSrbs())
    return false;
  if (!m_batchGhostTintSrb)
    return false;
  // Rebuild when the tint SRB was replaced (a UBO resize recreates the SRB
  // object; a pipeline holding the replaced one reads a dead resource).
  if (m_modelGhostTintPipeline && m_modelGhostTintPipelineSrb == m_batchGhostTintSrb.get())
    return true;
  if (m_modelGhostTintPipeline)
    m_modelGhostTintPipeline.reset();

  const QShader vertexShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_tint.vert.qsb"));
  // Batch 3A: lit translucent ghost shading (upstream render_shells,
  // GCodeViewer.cpp:3411-3435). The flat model_tint.frag stays reserved for
  // the pick thumbnail pass, which reads exact palette colors back.
  const QShader fragmentShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_tint_lit.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
    return false;

  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({
      QRhiVertexInputBinding(sizeof(Vertex)),          // pos3 + color4
  });
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, offsetof(Vertex, x)),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float4, offsetof(Vertex, r)),
  });

  m_modelGhostTintPipeline.reset(rhi()->newGraphicsPipeline());
  m_modelGhostTintPipeline->setSampleCount(renderTarget()->sampleCount());
  m_modelGhostTintPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
  m_modelGhostTintPipeline->setShaderStages({
      QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
      QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
  });
  m_modelGhostTintPipeline->setShaderResourceBindings(m_batchGhostTintSrb.get());
  m_modelGhostTintPipeline->setVertexInputLayout(inputLayout);
  m_modelGhostTintPipeline->setRenderPassDescriptor(m_renderPassDescriptor);
  m_modelGhostTintPipeline->setDepthTest(true);
  m_modelGhostTintPipeline->setDepthWrite(false);
  QRhiGraphicsPipeline::TargetBlend blend;
  blend.enable = true;
  blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
  blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
  blend.srcAlpha = QRhiGraphicsPipeline::One;
  blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
  m_modelGhostTintPipeline->setTargetBlends({blend});
  if (!m_modelGhostTintPipeline->create()) {
    m_modelGhostTintPipeline.reset();
    m_pipelineFailed = true;
    return false;
  }
  m_modelGhostTintPipelineSrb = m_batchGhostTintSrb.get();
  return true;
}

// O1 (TINT): the pick-thumbnail pipeline -- flat per-batch palette colors
// over the thumbnail render pass, opaque.
bool RhiViewportRenderer::ensureThumbnailTintPipeline()
{
  if (m_pipelineFailed || rhi() == nullptr
      || m_thumbnailRenderPassDescriptor == nullptr)
    return false;
  if (!ensureBatchTintSrbs())
    return false;
  if (!m_batchPickTintSrb)
    return false;
  // Rebuild when the tint SRB was replaced (a UBO resize recreates the SRB
  // object; a pipeline holding the replaced one reads a dead resource).
  if (m_thumbnailTintPipeline && m_thumbnailTintPipelineSrb == m_batchPickTintSrb.get())
    return true;
  if (m_thumbnailTintPipeline)
    m_thumbnailTintPipeline.reset();

  const QShader vertexShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_tint.vert.qsb"));
  const QShader fragmentShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_tint.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
    return false;

  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({
      QRhiVertexInputBinding(sizeof(Vertex)),
  });
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, offsetof(Vertex, x)),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float4, offsetof(Vertex, r)),
  });

  m_thumbnailTintPipeline.reset(rhi()->newGraphicsPipeline());
  m_thumbnailTintPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
  m_thumbnailTintPipeline->setShaderStages({
      QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
      QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
  });
  m_thumbnailTintPipeline->setShaderResourceBindings(m_batchPickTintSrb.get());
  m_thumbnailTintPipeline->setVertexInputLayout(inputLayout);
  m_thumbnailTintPipeline->setRenderPassDescriptor(m_thumbnailRenderPassDescriptor);
  m_thumbnailTintPipeline->setDepthTest(true);
  m_thumbnailTintPipeline->setDepthWrite(true);
  m_thumbnailTintPipeline->setTargetBlends({});
  if (!m_thumbnailTintPipeline->create()) {
    m_thumbnailTintPipeline.reset();
    m_pipelineFailed = true;
    return false;
  }
  m_thumbnailTintPipelineSrb = m_batchPickTintSrb.get();
  return true;
}

// O1 (TINT): flat vertex-color fill over the model_p3i vertex stage for
// the thumbnail model draw on the indexed path (volume-local vertices need
// the per-batch matrix; the soup single-draw fill pipeline cannot address
// them).
bool RhiViewportRenderer::ensureThumbnailP3fPipeline()
{
  if (m_pipelineFailed || rhi() == nullptr
      || m_thumbnailRenderPassDescriptor == nullptr)
    return false;
  if (!ensureBatchTintSrbs())
    return false;
  if (!m_thumbnailP3fSrb)
    return false;
  // Rebuild when the tint SRB was replaced (a UBO resize recreates the SRB
  // object; a pipeline holding the replaced one reads a dead resource).
  if (m_thumbnailP3fPipeline && m_thumbnailP3fPipelineSrb == m_thumbnailP3fSrb.get())
    return true;
  if (m_thumbnailP3fPipeline)
    m_thumbnailP3fPipeline.reset();

  const QShader vertexShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_p3i.vert.qsb"));
  const QShader fragmentShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_p3f.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
    return false;

  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({
      QRhiVertexInputBinding(sizeof(Vertex)),
  });
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, offsetof(Vertex, x)),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float4, offsetof(Vertex, r)),
  });

  m_thumbnailP3fPipeline.reset(rhi()->newGraphicsPipeline());
  m_thumbnailP3fPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
  m_thumbnailP3fPipeline->setShaderStages({
      QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
      QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
  });
  m_thumbnailP3fPipeline->setShaderResourceBindings(m_thumbnailP3fSrb.get());
  m_thumbnailP3fPipeline->setVertexInputLayout(inputLayout);
  m_thumbnailP3fPipeline->setRenderPassDescriptor(m_thumbnailRenderPassDescriptor);
  m_thumbnailP3fPipeline->setDepthTest(true);
  m_thumbnailP3fPipeline->setDepthWrite(true);
  m_thumbnailP3fPipeline->setTargetBlends({});
  if (!m_thumbnailP3fPipeline->create()) {
    m_thumbnailP3fPipeline.reset();
    m_pipelineFailed = true;
    return false;
  }
  m_thumbnailP3fPipelineSrb = m_thumbnailP3fSrb.get();
  return true;
}

bool RhiViewportRenderer::ensureModelLitPipeline()
{
  if (m_modelLitPipeline)
    return true;
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr || m_srb == nullptr)
    return false;

  const QShader vertexShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_lit.vert.qsb"));
  const QShader fragmentShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_lit.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
    return false;

  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({
      QRhiVertexInputBinding(sizeof(Vertex)),          // pos3 + color4
      QRhiVertexInputBinding(3 * sizeof(float)),       // normal3 (parallel)
  });
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, offsetof(Vertex, x)),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float4, offsetof(Vertex, r)),
      QRhiVertexInputAttribute(1, 2, QRhiVertexInputAttribute::Float3, 0),
  });

  m_renderPassDescriptor = renderTarget()->renderPassDescriptor();
  m_modelLitPipeline.reset(rhi()->newGraphicsPipeline());
  m_modelLitPipeline->setSampleCount(renderTarget()->sampleCount());
  m_modelLitPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
  m_modelLitPipeline->setShaderStages({
      QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
      QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
  });
  m_modelLitPipeline->setShaderResourceBindings(m_srb.get());
  m_modelLitPipeline->setVertexInputLayout(inputLayout);
  m_modelLitPipeline->setRenderPassDescriptor(m_renderPassDescriptor);
  m_modelLitPipeline->setDepthTest(true);
  m_modelLitPipeline->setDepthWrite(true);
  m_modelLitPipeline->setTargetBlends({});
  if (!m_modelLitPipeline->create()) {
    m_modelLitPipeline.reset();
    return false;
  }
  return true;
}

// P15.2 (COLOR): blended clone of the lit pipeline — same shaders, SRB and
// vertex layout as ensureModelLitPipeline, but source-alpha blended with the
// depth write disabled (upstream transparent volumes pass).
bool RhiViewportRenderer::ensureModelLitBlendPipeline()
{
  if (m_modelLitBlendPipeline)
    return true;
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr || m_srb == nullptr)
    return false;

  const QShader vertexShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_lit.vert.qsb"));
  const QShader fragmentShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_lit.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
    return false;

  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({
      QRhiVertexInputBinding(sizeof(Vertex)),
      QRhiVertexInputBinding(3 * sizeof(float)),
  });
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, offsetof(Vertex, x)),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float4, offsetof(Vertex, r)),
      QRhiVertexInputAttribute(1, 2, QRhiVertexInputAttribute::Float3, 0),
  });

  m_modelLitBlendPipeline.reset(rhi()->newGraphicsPipeline());
  m_modelLitBlendPipeline->setSampleCount(renderTarget()->sampleCount());
  m_modelLitBlendPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
  m_modelLitBlendPipeline->setShaderStages({
      QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
      QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
  });
  m_modelLitBlendPipeline->setShaderResourceBindings(m_srb.get());
  m_modelLitBlendPipeline->setVertexInputLayout(inputLayout);
  m_modelLitBlendPipeline->setRenderPassDescriptor(
      renderTarget()->renderPassDescriptor());
  m_modelLitBlendPipeline->setDepthTest(true);
  m_modelLitBlendPipeline->setDepthWrite(false);
  QRhiGraphicsPipeline::TargetBlend blend;
  blend.enable = true;
  m_modelLitBlendPipeline->setTargetBlends({blend});
  if (!m_modelLitBlendPipeline->create()) {
    m_modelLitBlendPipeline.reset();
    return false;
  }
  return true;
}

// P15.2 (COLOR): the transparent volumes pass. Batches draw far-to-near by
// view-space depth (upstream 3DScene.cpp:871-879 sorts the volume collection
// the same way before blending).
void RhiViewportRenderer::renderModelTranslucentPass(QRhiCommandBuffer *cb)
{
  if (m_modelTranslucentVertexCount == 0 || m_modelTranslucentBatches.isEmpty())
    return;
  if (cb == nullptr || m_modelTranslucentBuffer == nullptr)
    return;
  if (!ensureModelLitBlendPipeline() || m_modelTranslucentNormalBuffer == nullptr) {
    // Fallback: unlit translucent fill keeps the volumes visible even when
    // the lit pipeline cannot be built.
    if (m_translucentFillPipeline == nullptr)
      return;
    setPipeline(cb, m_translucentFillPipeline.get());
    const QRhiCommandBuffer::VertexInput binding(m_modelTranslucentBuffer.get(), 0);
    cb->setVertexInput(0, 1, &binding);
    cb->draw(m_modelTranslucentVertexCount);
    return;
  }
  QVector<QPair<float, const TranslucentBatchRange *>> drawOrder;
  drawOrder.reserve(m_modelTranslucentBatches.size());
  for (const TranslucentBatchRange &range : m_modelTranslucentBatches) {
    // View-space depth: eye looks down -z, so farther = smaller z.
    const QVector3D eye = m_cameraView * range.center;
    drawOrder.append({eye.z(), &range});
  }
  std::sort(drawOrder.begin(), drawOrder.end(),
            [](const QPair<float, const TranslucentBatchRange *> &a,
               const QPair<float, const TranslucentBatchRange *> &b) {
              return a.first < b.first; // far (small z) first
            });
  // FIX5M (P3): derivative-lit blended path needs no normal buffer. The
  // normal-buffer variants (blend/fill) remain as fallbacks.
  if (ensureModelP3BlendPipeline()) {
    setPipeline(cb, m_modelP3BlendPipeline);
    const QRhiCommandBuffer::VertexInput p3Binding(
        m_modelTranslucentBuffer.get(), 0);
    cb->setVertexInput(0, 1, &p3Binding);
    setSrb(cb, m_srb.get());
    for (const auto &entry : drawOrder) {
      if (entry.second->vertexCount > 0)
        cb->draw(entry.second->vertexCount, 1, entry.second->firstVertex, 0);
    }
    return;
  }
  setPipeline(cb, m_modelLitBlendPipeline.get());
  const QRhiCommandBuffer::VertexInput bindings[2] = {
      QRhiCommandBuffer::VertexInput(m_modelTranslucentBuffer.get(), 0),
      QRhiCommandBuffer::VertexInput(m_modelTranslucentNormalBuffer.get(), 0),
  };
  cb->setVertexInput(0, 2, bindings);
  setSrb(cb, m_srb.get());
  for (const auto &entry : drawOrder) {
    if (entry.second->vertexCount > 0)
      cb->draw(entry.second->vertexCount, 1, entry.second->firstVertex, 0);
  }
}


bool RhiViewportRenderer::uploadModelBuffer(QRhiResourceUpdateBatch *updates, quint32 dirtyFlags)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;

  if (instancedChunkPathActive()) {
    // P2: models live in per-chunk GPU buffers managed by InstancedModelPass.
    // Release any legacy monolithic buffers and settle content/transform gates
    // without allocating staging arrays.
    if (m_modelVertexBuffer) {
      m_modelVertexBuffer.reset();
      m_modelVertexBufferBytes = 0;
      m_modelVertexCount = 0;
    }
    if (m_modelNormalBuffer) {
      m_modelNormalBuffer.reset();
      m_modelNormalBufferBytes = 0;
    }
    if (m_modelIndexBuffer) {
      m_modelIndexBuffer.reset();
      m_modelIndexBufferBytes = 0;
      m_modelIndexCount = 0;
    }
    if (m_modelTranslucentBuffer) {
      m_modelTranslucentBuffer.reset();
      m_modelTranslucentBufferBytes = 0;
      m_modelTranslucentVertexCount = 0;
      m_modelTranslucentBatches.clear();
    }
    m_uploadedSceneContentKey = m_parsedSceneContentKey;
    m_uploadedPlateContext = m_parsedPlateContext;
    m_uploadedRecomposeGeneration = m_prepareScene.instanceTransformGeneration();
    m_uploadedBatchDataGeneration = qint64(m_prepareScene.meshBatchDataGeneration());
    m_uploadedShellZOffsetMm = m_shellZOffsetMm;
    m_modelVertexBufferUploaded = true;
    m_batchMatrixUboDirty = false;
    return true;
  }

  // FIX5M: content-revision gate. The dirty word carries bits re-armed by
  // every channel during binding storms and bits that never settle in
  // the routing; either made this ~1.4GB rebuild run per frame. The
  // model buffer content only changes when the parsed blob hash / plate
  // context changes (topology) or when setInstanceTransforms recomposed
  // vertex data in place (drag; generation bump).
  const qint64 recomposeGeneration = m_prepareScene.instanceTransformGeneration();
  const qint64 batchDataGeneration = qint64(m_prepareScene.meshBatchDataGeneration());
  const bool topologyOrPlateChanged =
      m_uploadedSceneContentKey != m_parsedSceneContentKey
      || m_uploadedPlateContext != m_parsedPlateContext;
  const bool transformChanged =
      m_uploadedRecomposeGeneration != recomposeGeneration
      || m_batchMatrixUboDirty;
  // Batch 3A: a ghost-shell raft-offset change (re-slice with raft toggled
  // on the same scene) must reach the tint UBO without a full scene rebuild.
  const bool shellOffsetChanged = m_uploadedShellZOffsetMm != m_shellZOffsetMm;
  const bool uploadModel = !m_modelVertexBufferUploaded || topologyOrPlateChanged
      || transformChanged || shellOffsetChanged;
  if (!uploadModel)
    return true;

  // FIX5M-B3 pure GPU-matrix fast path: in volume-local indexed mode, a drag
  // frame only updates the per-batch 64B world matrix UBO (zero vertex/index
  // staging, zero heap churn, zero GPU VB/IB upload) as long as topology,
  // winding/index data (batchDataGeneration), and translucent buffers are unchanged.
  if (m_modelVertexBufferUploaded
      && !topologyOrPlateChanged
      && !shellOffsetChanged
      && indexedModelPathActive()
      && m_uploadedBatchDataGeneration == batchDataGeneration
      && m_modelTranslucentVertexCount == 0) {
    if (!uploadBatchMatrixUbo(updates))
      return false;
    m_uploadedRecomposeGeneration = recomposeGeneration;
    return true;
  }

  // P15.2 (COLOR): split the scene vertices into the opaque pass buffer and
  // the translucent modifier pass buffer (upstream _render_objects Opaque /
  // Transparent, 3DScene.cpp:852-887). Translucent batches keep their ranges
  // for the per-frame far-to-near sorted draws.
  const QVector<PrepareSceneData::ModelVertex> &sceneVertices =
      m_prepareScene.modelVertices();
  const QList<PrepareSceneData::ModelBatch> &sceneBatches =
      m_prepareScene.modelBatches();
  const QVector<Vertex> allVertices = buildModelVertices(sceneVertices);
  QVector<Vertex> modelVertices;
  QVector<Vertex> translucentVertices;
  const bool indexedMode = indexedModelPathActive();
  qsizetype opaqueCorners = 0;
  qsizetype translucentCorners = 0;
  for (const PrepareSceneData::ModelBatch &batch : sceneBatches) {
    if (batch.firstVertex < 0
        || qsizetype(batch.firstVertex) + batch.vertexCount > allVertices.size())
      continue;
    if (batch.translucent)
      translucentCorners += indexedMode && batch.indexCount > 0 ? batch.indexCount : batch.vertexCount;
    else
      opaqueCorners += batch.vertexCount;
  }
  if (!indexedMode && translucentCorners > 0)
    modelVertices.reserve(opaqueCorners);
  if (translucentCorners > 0)
    translucentVertices.reserve(translucentCorners);
  // O1 (TINT): the pick thumbnail no longer gets a recolored vertex
  // duplicate -- the pick pass draws the model VB per batch with the pick
  // palette UBO (uploadBatchTintUbos below).
  m_modelTranslucentBatches.clear();
  m_modelTranslucentVertexCount = 0;
  // O2: per-batch draw base into the opaque VB. Indexed mode keeps the
  // FULL unique-vertex stream (the shared IB's per-batch bases depend on
  // it -- compacting translucent corners out would corrupt every later
  // batch's index base); soup mode compacts and records the position.
  m_batchOpaqueFirstVertex.clear();
  m_batchOpaqueFirstVertex.reserve(sceneBatches.size());
  {
    const QList<quint32> &indices = m_prepareScene.modelIndices();
    const QList<QMatrix4x4> &worldTransforms = m_prepareScene.batchWorldTransforms();
    quint32 opaqueCursor = 0;
    for (int batchIndex = 0; batchIndex < sceneBatches.size(); ++batchIndex) {
      const PrepareSceneData::ModelBatch &batch = sceneBatches.at(batchIndex);
      if (batch.firstVertex < 0
          || qsizetype(batch.firstVertex) + batch.vertexCount > allVertices.size()) {
        m_batchOpaqueFirstVertex.append(0);
        continue;
      }
      if (!batch.translucent) {
        m_batchOpaqueFirstVertex.append(indexedMode
            ? quint32(batch.firstVertex) : opaqueCursor);
        if (!indexedMode && translucentCorners > 0) {
          for (int i = 0; i < batch.vertexCount; ++i)
            modelVertices.append(allVertices.at(batch.firstVertex + i));
          opaqueCursor += quint32(batch.vertexCount);
        }
        continue;
      }
      m_batchOpaqueFirstVertex.append(0);
      TranslucentBatchRange range;
      range.firstVertex = quint32(translucentVertices.size());
      if (indexedMode && batch.indexCount >= 3
          && batch.firstIndex >= 0
          && batch.firstIndex + batch.indexCount <= indices.size()) {
        QMatrix4x4 mat = (batch.blobIndex >= 0 && batch.blobIndex < worldTransforms.size())
            ? worldTransforms.at(batch.blobIndex) : QMatrix4x4();
        if (m_canvasType == RhiViewport::CanvasAssembleView && batch.sourceObjectIndex >= 0) {
          if (!qFuzzyIsNull(m_explosionRatio - 1.0f)) {
            PrepareSceneData::ModelBounds ob = batch.bounds;
            for (const PrepareSceneData::ModelBatch &sib : sceneBatches) {
              if (sib.sourceObjectIndex != batch.sourceObjectIndex || sib.vertexCount <= 0)
                continue;
              ob.minX = std::min(ob.minX, sib.bounds.minX);
              ob.minY = std::min(ob.minY, sib.bounds.minY);
              ob.minZ = std::min(ob.minZ, sib.bounds.minZ);
              ob.maxX = std::max(ob.maxX, sib.bounds.maxX);
              ob.maxY = std::max(ob.maxY, sib.bounds.maxY);
              ob.maxZ = std::max(ob.maxZ, sib.bounds.maxZ);
            }
            const float t = m_explosionRatio - 1.0f;
            QMatrix4x4 expM;
            expM.translate(((batch.bounds.minX + batch.bounds.maxX) * 0.5f
                            - (ob.minX + ob.maxX) * 0.5f) * t,
                           ((batch.bounds.minY + batch.bounds.maxY) * 0.5f
                            - (ob.minY + ob.maxY) * 0.5f) * t,
                           ((batch.bounds.minZ + batch.bounds.maxZ) * 0.5f
                            - (ob.minZ + ob.maxZ) * 0.5f) * t);
            mat = expM * mat;
          }
          const auto tIt = m_assembleTransformBySource.constFind(batch.sourceObjectIndex);
          if (tIt != m_assembleTransformBySource.constEnd()) {
            mat = tIt.value() * mat;
          } else {
            const auto oIt = m_assembleOffsetBySource.constFind(batch.sourceObjectIndex);
            if (oIt != m_assembleOffsetBySource.constEnd()) {
              QMatrix4x4 offM;
              offM.translate(oIt.value());
              mat = offM * mat;
            }
          }
        }
        for (int t = 0; t < batch.indexCount; ++t) {
          const quint32 vi = indices.at(batch.firstIndex + t);
          if (qsizetype(vi) >= allVertices.size())
            continue;
          Vertex v = allVertices.at(qsizetype(vi));
          const QVector3D wp = mat.map(QVector3D(v.x, v.y, v.z));
          v.x = wp.x();
          v.y = wp.y();
          v.z = wp.z();
          translucentVertices.append(v);
        }
        range.vertexCount = quint32(translucentVertices.size()) - range.firstVertex;
      } else {
        for (int i = 0; i < batch.vertexCount; ++i)
          translucentVertices.append(allVertices.at(batch.firstVertex + i));
        range.vertexCount = quint32(batch.vertexCount);
      }
      range.center = QVector3D(
        (batch.bounds.minX + batch.bounds.maxX) * 0.5f,
        (batch.bounds.minY + batch.bounds.maxY) * 0.5f,
        (batch.bounds.minZ + batch.bounds.maxZ) * 0.5f);
      m_modelTranslucentBatches.append(range);
    }
  }
  m_modelTranslucentVertexCount = quint32(translucentVertices.size());
  // Share allVertices without duplicating: in indexedMode the VB always holds
  // the full unique-vertex stream (so IB bases remain valid); in soup mode it
  // shares allVertices whenever there are no translucent batches.
  if (indexedMode || translucentVertices.isEmpty())
    modelVertices = allVertices;

  const quint32 modelBytes = quint32(modelVertices.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_modelVertexBuffer, modelBytes, m_modelVertexBufferBytes, QRhiBuffer::VertexBuffer)) {
    // FIX5M: back off instead of retrying per frame. A failed 400MB
    // creation under VRAM pressure used to return false without
    // recording the content revisions, so every following frame rebuilt
    // the whole ~1GB staging (the retry spiral that fragmented the heap
    // to multiple GB and crashed the AMD driver). Record the revisions
    // and retry once on the next genuine content event instead.
    qWarning("[FIX5M] model VB create failed (%u MB) -- backing off",
             modelBytes / 1048576u);
    m_uploadedSceneContentKey = m_parsedSceneContentKey;
    m_uploadedPlateContext = m_parsedPlateContext;
    m_uploadedRecomposeGeneration = recomposeGeneration;
    m_modelVertexBufferUploaded = true;
    return true;
  }

  m_modelVertexCount = quint32(modelVertices.size());
  // O2 (REGION UPLOAD): a batch whose geometry revision and layout match
  // the last upload skips its byte range; any structural change (batch
  // count, stream size, buffer recreate) falls back to the full upload.
  const QList<quint64> &revisions = m_prepareScene.batchVertexRevisions();
  const bool vbLayoutStable =
      m_uploadedBatchRevisions.size() == sceneBatches.size()
      && m_uploadedBatchVertexCounts.size() == sceneBatches.size()
      && m_uploadedModelVertexCount == m_modelVertexCount
      && m_modelVertexBufferBytes == modelBytes
      && m_batchOpaqueFirstVertex.size() == sceneBatches.size()
      && revisions.size() == sceneBatches.size();
  QList<bool> batchDirty;
  batchDirty.resize(sceneBatches.size());
  if (vbLayoutStable) {
    for (int i = 0; i < sceneBatches.size(); ++i) {
      batchDirty[i] = m_uploadedBatchRevisions.at(i) != revisions.at(i)
          || m_uploadedBatchVertexCounts.at(i) != quint32(sceneBatches.at(i).vertexCount);
    }
  } else {
    for (int i = 0; i < sceneBatches.size(); ++i)
      batchDirty[i] = true;
  }
  if (vbLayoutStable && modelBytes > 0) {
    for (int i = 0; i < sceneBatches.size(); ++i) {
      const PrepareSceneData::ModelBatch &batch = sceneBatches.at(i);
      if (!batchDirty.at(i) || batch.translucent || batch.vertexCount <= 0)
        continue;
      const quint32 first = m_batchOpaqueFirstVertex.at(i);
      const quint32 rangeBytes = quint32(batch.vertexCount) * sizeof(Vertex);
      updates->uploadStaticBuffer(m_modelVertexBuffer.get(),
                                  size_t(first) * sizeof(Vertex), rangeBytes,
                                  modelVertices.constData() + first);
    }
  } else if (m_modelVertexBuffer && modelBytes > 0) {
    updates->uploadStaticBuffer(m_modelVertexBuffer.get(),
                                0,
                                modelBytes,
                                modelVertices.constData());
  }
  m_uploadedBatchRevisions = revisions;
  m_uploadedBatchVertexCounts.clear();
  for (const PrepareSceneData::ModelBatch &batch : sceneBatches)
    m_uploadedBatchVertexCounts.append(quint32(batch.vertexCount));
  m_uploadedModelVertexCount = m_modelVertexCount;

  const quint32 translucentBytes = quint32(translucentVertices.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_modelTranslucentBuffer, translucentBytes,
                    m_modelTranslucentBufferBytes, QRhiBuffer::VertexBuffer))
    return false;
  if (m_modelTranslucentBuffer && translucentBytes > 0) {
    updates->uploadStaticBuffer(m_modelTranslucentBuffer.get(),
                                0,
                                translucentBytes,
                                translucentVertices.constData());
  }

  // Helper shared by both normal arrays (one normal per vertex, three
  // identical normals per triangle) for the lit pipelines.
  const auto buildNormals = [](const QVector<Vertex> &verts) {
    QVector<float> normals;
    normals.reserve(verts.size() * 3);
    const int triCount = verts.size() / 3;
    const Vertex *v = verts.constData();
    for (int t = 0; t < triCount; ++t) {
      const Vertex &a = v[t * 3 + 0];
      const Vertex &b = v[t * 3 + 1];
      const Vertex &c = v[t * 3 + 2];
      const float ux = b.x - a.x, uy = b.y - a.y, uz = b.z - a.z;
      const float wx = c.x - a.x, wy = c.y - a.y, wz = c.z - a.z;
      float nx = uy * wz - uz * wy;
      float ny = uz * wx - ux * wz;
      float nz = ux * wy - uy * wx;
      const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
      if (len > 1e-9f) {
        nx /= len; ny /= len; nz /= len;
      } else {
        nx = 0.f; ny = 1.f; nz = 0.f;
      }
      for (int k = 0; k < 3; ++k) {
        normals.append(nx);
        normals.append(ny);
        normals.append(nz);
      }
    }
    return normals;
  };

  // v5.15 (MODELLIT): parallel per-face normal array for the lit pipeline.
  // Computed here so the normal buffer always matches the position buffer
  // even when the mesh stream rebuilds.
  // FIX5M: skipped entirely while the P3 derivative pipeline is active --
  // it derives normals per fragment and never binds this buffer (171MB
  // CPU+GPU saved per upload on a 5M-face scene). Built only for the
  // model_lit fallback path.
  {
    const bool normalsNeeded = !ensureModelP3Pipeline();
    const QVector<float> normals = normalsNeeded ? buildNormals(modelVertices)
                                                : QVector<float>();
    const quint32 normalBytes = quint32(normals.size() * int(sizeof(float)));
    if (ensureBuffer(m_modelNormalBuffer, normalBytes, m_modelNormalBufferBytes, QRhiBuffer::VertexBuffer)
        && m_modelNormalBuffer && normalBytes > 0) {
      updates->uploadStaticBuffer(m_modelNormalBuffer.get(), 0, normalBytes, normals.constData());
    }
  }
  // P15.2 (COLOR): the translucent pass shares the lit shader, so it needs
  // its own matching normal array.
  {
    const QVector<float> normals = buildNormals(translucentVertices);
    const quint32 normalBytes = quint32(normals.size() * int(sizeof(float)));
    if (ensureBuffer(m_modelTranslucentNormalBuffer, normalBytes,
                     m_modelTranslucentNormalBufferBytes, QRhiBuffer::VertexBuffer)
        && m_modelTranslucentNormalBuffer && normalBytes > 0) {
      updates->uploadStaticBuffer(m_modelTranslucentNormalBuffer.get(),
                                  0, normalBytes, normals.constData());
    }
  }

  // FIX5M-B3 (step 3b): indexed-path bookkeeping. The IB is the scene's
  // index stream verbatim; the VB already uploaded above IS the unique-
  // vertex stream when the scene is volume-local (no soup expansion ran
  // -- W1 followed the switch). Only runs when the path is armed.
  if (indexedModelPathActive()) {
    const QList<quint32> &indices = m_prepareScene.modelIndices();
    m_modelIndexCount = quint32(indices.size());
    const quint32 indexBytes = m_modelIndexCount * sizeof(quint32);
    if (indexBytes > 0) {
      // O2 (REGION UPLOAD): the IB mirrors the VB's per-batch dirty logic.
      const bool ibLayoutStable =
          m_modelIndexBufferBytes == indexBytes
          && m_uploadedBatchIndexCounts.size() == sceneBatches.size()
          && m_uploadedBatchRevisions.size() == sceneBatches.size();
      if (!ensureBuffer(m_modelIndexBuffer, indexBytes, m_modelIndexBufferBytes,
                        QRhiBuffer::IndexBuffer))
        return false;
      if (ibLayoutStable) {
        for (int i = 0; i < sceneBatches.size(); ++i) {
          const PrepareSceneData::ModelBatch &batch = sceneBatches.at(i);
          if (!batchDirty.at(i) || batch.indexCount <= 0)
            continue;
          const qsizetype first = batch.firstIndex;
          const quint32 rangeBytes = quint32(batch.indexCount) * sizeof(quint32);
          updates->uploadStaticBuffer(m_modelIndexBuffer.get(),
                                      size_t(first) * sizeof(quint32),
                                      rangeBytes,
                                      indices.constData() + first);
        }
      } else {
        updates->uploadStaticBuffer(m_modelIndexBuffer.get(), 0, indexBytes,
                                    indices.constData());
      }
      m_uploadedBatchIndexCounts.clear();
      for (const PrepareSceneData::ModelBatch &batch : sceneBatches)
        m_uploadedBatchIndexCounts.append(quint32(batch.indexCount));
    }
  }
  // O1 (TINT): the per-batch matrix + tint arrays serve both modes (the
  // tint draws run on soup scenes too -- identity matrices there), so
  // they upload unconditionally.
  if (!uploadBatchMatrixUbo(updates) || !uploadBatchTintUbos(updates)) {
    return false;
  }
  m_uploadedShellZOffsetMm = m_shellZOffsetMm;

  m_uploadedSceneContentKey = m_parsedSceneContentKey;
  m_uploadedPlateContext = m_parsedPlateContext;
  m_uploadedRecomposeGeneration = recomposeGeneration;
  m_uploadedBatchDataGeneration = batchDataGeneration;
  m_modelVertexBufferUploaded = true;
#ifdef Q_OS_MACOS
  // OWzx-PERF (2026-11-10): the staging build (15M corners, ~400MB+) died
  // at this function's exit, but macOS keeps those pages in the allocator's
  // free lists — the load-time churn inflated the footprint (vmmap showed
  // ~430MB in Small-empty regions after one load). Hand the freed pages
  // back; runs only on genuine content commits, never per frame.
  malloc_zone_pressure_relief(malloc_default_zone(), 0);
#endif
  return true;
}


QVector<RhiViewportRenderer::Vertex> RhiViewportRenderer::buildModelVertices(const QList<PrepareSceneData::ModelVertex> &source) const
{
  QVector<Vertex> vertices;
  vertices.reserve(source.size());

  // Functional source-truth mapping: upstream GLCanvas3D draws transformed
  // PartPlate-filtered model triangles in world coordinates. The QRhi path keeps
  // the same source-space contract and only changes the GPU transport.
  for (const PrepareSceneData::ModelVertex &sourceVertex : source) {
    vertices.append(Vertex{sourceVertex.x,
                           sourceVertex.y,
                           sourceVertex.z,
                           sourceVertex.r,
                           sourceVertex.g,
                           sourceVertex.b,
                           sourceVertex.a});
  }

  // Phase 91 (ASMEXPLODE-02): per-volume explosion offset on AssembleView only.
  // Mirrors upstream m_explosion_ratio separation (GLCanvas3D.hpp:596): each
  // volume is pushed radially away from its parent object's center by
  // (volumeCenter - objectCenter) * (ratio - 1.0). objectCenter is the midpoint
  // of the union of all sibling volume batches sharing a sourceObjectIndex.
  // Strictly gated to CanvasAssembleView and to ratio != 1.0, so Prepare
  // (CanvasView3D) and Preview (CanvasPreview) rendering is byte-for-byte
  // unaffected (CONTEXT.md decision 4 offset formula).
  if (m_canvasType == RhiViewport::CanvasAssembleView
      && !indexedModelPathActive()
      && !qFuzzyIsNull(m_explosionRatio - 1.0f)
      && !vertices.isEmpty())
  {
    const QList<PrepareSceneData::ModelBatch> &batches = m_prepareScene.modelBatches();

    // Precompute per-object unioned bounds midpoint (objectCenter).
    QHash<int, PrepareSceneData::ModelBounds> objectBoundsBySource;
    objectBoundsBySource.reserve(batches.size() * 2);
    for (const PrepareSceneData::ModelBatch &batch : batches)
    {
      if (batch.sourceObjectIndex < 0 || batch.vertexCount <= 0)
        continue;
      auto it = objectBoundsBySource.find(batch.sourceObjectIndex);
      if (it == objectBoundsBySource.end())
      {
        objectBoundsBySource.insert(batch.sourceObjectIndex, batch.bounds);
      }
      else
      {
        PrepareSceneData::ModelBounds &ub = it.value();
        ub.minX = std::min(ub.minX, batch.bounds.minX);
        ub.minY = std::min(ub.minY, batch.bounds.minY);
        ub.minZ = std::min(ub.minZ, batch.bounds.minZ);
        ub.maxX = std::max(ub.maxX, batch.bounds.maxX);
        ub.maxY = std::max(ub.maxY, batch.bounds.maxY);
        ub.maxZ = std::max(ub.maxZ, batch.bounds.maxZ);
      }
    }

    const float t = m_explosionRatio - 1.0f;
    for (const PrepareSceneData::ModelBatch &batch : batches)
    {
      if (batch.sourceObjectIndex < 0 || batch.vertexCount <= 0)
        continue;
      const auto it = objectBoundsBySource.constFind(batch.sourceObjectIndex);
      if (it == objectBoundsBySource.constEnd())
        continue;

      const PrepareSceneData::ModelBounds &objectBounds = it.value();
      const float objectCenterX = (objectBounds.minX + objectBounds.maxX) * 0.5f;
      const float objectCenterY = (objectBounds.minY + objectBounds.maxY) * 0.5f;
      const float objectCenterZ = (objectBounds.minZ + objectBounds.maxZ) * 0.5f;
      // batchCenter = midpoint of this volume's own bounds.
      const float batchCenterX = (batch.bounds.minX + batch.bounds.maxX) * 0.5f;
      const float batchCenterY = (batch.bounds.minY + batch.bounds.maxY) * 0.5f;
      const float batchCenterZ = (batch.bounds.minZ + batch.bounds.maxZ) * 0.5f;
      const float offX = (batchCenterX - objectCenterX) * t;
      const float offY = (batchCenterY - objectCenterY) * t;
      const float offZ = (batchCenterZ - objectCenterZ) * t;

      const int endVertex = std::min(batch.firstVertex + batch.vertexCount, int(vertices.size()));
      for (int i = std::max(0, batch.firstVertex); i < endVertex; ++i)
      {
        Vertex &v = vertices[i];
        v.x += offX;
        v.y += offY;
        v.z += offZ;
      }
    }
  }

  // Phase 138 (ASM-01): per-object assemble-offset translation on AssembleView.
  // The mesh blob above already bakes the ordinary per-object m_transformation
  // (offset/rotation/scale) into world space, but NOT the per-instance assemble
  // transform (ModelInstance::m_assemble_transformation, Model.hpp:1280-1294)
  // which upstream stores separately. On the assembly canvas, Move/Rotate/Scale
  // gizmo edits write the assemble transform (Plan 138-02 routing); the ViewModel
  // exposes per-source-object offsets (assembleOffsets Q_PROPERTY) which the
  // viewport forwards here. We apply the assemble translation (offset) to every
  // vertex of each batch keyed by sourceObjectIndex. Rotate/scale of the assemble
  // pose are persisted (Plan 01/02) and round-trip (Plan 04) but are not yet
  // reflected in the live render — translate-only rendering is the ASM-01 minimum
  // (Move is the primary interaction); full-matrix compose is a render-fidelity
  // follow-up. Gated to CanvasAssembleView; Prepare/Preview unaffected.
  // m_assembleOffsetBySource is built in synchronize() by zipping the offsets
  // with the parallel meshBatchSourceObjectIndices list.
  //
  // Phase 141 (DEBT-04): the loop now prefers the full composed transform
  // (m_assembleTransformBySource, populated when any rotate/scale is non-identity)
  // and falls back to the legacy translate-only offset map otherwise. This closes
  // the v4.8 tech debt where Rotate/Scale gizmo drags persisted + round-tripped
  // but were not reflected in the live CanvasAssembleView render.
  if (m_canvasType == RhiViewport::CanvasAssembleView
      && !indexedModelPathActive()
      && (!m_assembleTransformBySource.isEmpty() || !m_assembleOffsetBySource.isEmpty())
      && !vertices.isEmpty())
  {
    const QList<PrepareSceneData::ModelBatch> &batches = m_prepareScene.modelBatches();
    for (const PrepareSceneData::ModelBatch &batch : batches)
    {
      if (batch.sourceObjectIndex < 0 || batch.vertexCount <= 0)
        continue;
      const auto tIt = m_assembleTransformBySource.constFind(batch.sourceObjectIndex);
      const bool hasFull = (tIt != m_assembleTransformBySource.constEnd());
      const auto oIt = m_assembleOffsetBySource.constFind(batch.sourceObjectIndex);
      const bool hasOff = (oIt != m_assembleOffsetBySource.constEnd());
      if (!hasFull && !hasOff)
        continue;
      const int endVertex = std::min(batch.firstVertex + batch.vertexCount, int(vertices.size()));
      if (hasFull)
      {
        const QMatrix4x4 &m = tIt.value();
        for (int i = std::max(0, batch.firstVertex); i < endVertex; ++i)
        {
          Vertex &v = vertices[i];
          const QVector3D p = m.map(QVector3D(v.x, v.y, v.z));
          v.x = p.x();
          v.y = p.y();
          v.z = p.z();
        }
      }
      else
      {
        const QVector3D &off = oIt.value();
        for (int i = std::max(0, batch.firstVertex); i < endVertex; ++i)
        {
          Vertex &v = vertices[i];
          v.x += off.x();
          v.y += off.y();
          v.z += off.z();
        }
      }
    }
  }

  return vertices;
}


#include "RenderPasses.h"

namespace OWzx
{

class ModelMeshPass final : public IRenderPass
{
public:
  explicit ModelMeshPass(RhiViewportRenderer &renderer) : m_renderer(renderer) {}

  const char *name() const override { return "ModelMeshPass"; }

  quint32 prepare(RhiFrameContext &frame, QRhiResourceUpdateBatch *updates) override
  {
    quint32 handled = 0;
    if (frame.canvasType != RhiViewport::CanvasPreview
        && (frame.pendingChannels & PrepareSceneData::DirtySceneBuffers)) {
      if (m_renderer.uploadSceneBuffers(updates, frame.dirtyFlags))
        handled |= PrepareSceneData::DirtySceneBuffers;
    } else if (frame.canvasType == RhiViewport::CanvasPreview
               && (frame.pendingChannels & PrepareSceneData::DirtyBedBuffers)) {
      // CanvasPreview renders ghost shells from the resident model VB/IB and
      // batch matrix/tint UBOs. Switching Prepare -> Preview (or switching
      // plates in Preview) changes filterActiveSources and rebuilds the scene
      // batches; refresh the model buffers here so ghost shells match the
      // active plate (steady frames return immediately via the content gate).
      m_renderer.uploadModelBuffer(updates, frame.dirtyFlags);
    }
    return handled;
  }

  void render(RhiFrameContext &frame, QRhiCommandBuffer *cb) override
  {
    if (!frame.pipelinesReady)
      return;

    if (frame.canvasType != RhiViewport::CanvasPreview) {
      if (m_renderer.instancedChunkPathActive()) {
        m_renderer.renderInstancedOpaqueModels(cb);
        m_renderer.renderInstancedTranslucentModels(cb);
        m_renderer.renderSinkingContours(cb);
        return;
      }
      if (m_renderer.m_modelVertexBuffer && m_renderer.m_modelVertexCount > 0
          && m_renderer.indexedModelPathActive()
          && m_renderer.ensureModelP3IndexedPipeline()
          && m_renderer.m_modelIndexBuffer && m_renderer.m_modelIndexCount > 0) {
        m_renderer.setPipeline(cb, m_renderer.m_modelP3IndexedPipeline);
        const QRhiCommandBuffer::VertexInput modelBinding(
            m_renderer.m_modelVertexBuffer.get(), 0);
        cb->setVertexInput(0, 1, &modelBinding,
                           m_renderer.m_modelIndexBuffer.get(), 0,
                           QRhiCommandBuffer::IndexUInt32);
        const quint32 stride = qMax(quint32(m_renderer.rhi()->ubufAlignment()), quint32(64));
        for (const PrepareSceneData::ModelBatch &batch : m_renderer.m_prepareScene.modelBatches()) {
          if (batch.translucent || batch.indexCount < 3
              || qsizetype(batch.firstVertex) + batch.vertexCount > m_renderer.m_modelVertexCount)
            continue;
          const quint32 dyn = quint32(batch.blobIndex < 0 ? 0 : batch.blobIndex) * stride;
          const QRhiCommandBuffer::DynamicOffset dynOffsets[1] = {
              QRhiCommandBuffer::DynamicOffset(1, dyn)};
          cb->setShaderResources(m_renderer.m_batchMatrixSrb, 1, dynOffsets);
          cb->drawIndexed(batch.indexCount, 1, batch.firstIndex);
        }
      } else if (m_renderer.m_modelVertexBuffer && m_renderer.m_modelVertexCount > 0) {
        if (m_renderer.m_modelLitEnabled && m_renderer.ensureModelP3Pipeline()) {
          m_renderer.setPipeline(cb, m_renderer.m_modelP3Pipeline);
          const QRhiCommandBuffer::VertexInput modelBinding(
              m_renderer.m_modelVertexBuffer.get(), 0);
          cb->setVertexInput(0, 1, &modelBinding);
        } else if (m_renderer.m_modelLitEnabled && m_renderer.ensureModelLitPipeline()
                   && m_renderer.m_modelNormalBuffer) {
          m_renderer.setPipeline(cb, m_renderer.m_modelLitPipeline.get());
          const QRhiCommandBuffer::VertexInput modelBindings[2] = {
              QRhiCommandBuffer::VertexInput(m_renderer.m_modelVertexBuffer.get(), 0),
              QRhiCommandBuffer::VertexInput(m_renderer.m_modelNormalBuffer.get(), 0),
          };
          cb->setVertexInput(0, 2, modelBindings);
        } else {
          m_renderer.setPipeline(cb, m_renderer.m_fillPipeline.get());
          const QRhiCommandBuffer::VertexInput modelBinding(m_renderer.m_modelVertexBuffer.get(), 0);
          cb->setVertexInput(0, 1, &modelBinding);
        }
        cb->draw(m_renderer.m_modelVertexCount);
      }
      m_renderer.renderModelTranslucentPass(cb);
      m_renderer.renderSinkingContours(cb);
      return;
    }

    // CanvasPreview: ghost shells behind toolpaths using the resident model VB.
    if (m_renderer.instancedChunkPathActive()) {
      m_renderer.renderInstancedGhostModels(cb);
      return;
    }
    if (m_renderer.m_showShells
        && m_renderer.m_modelVertexBuffer && m_renderer.m_modelVertexCount > 0
        && m_renderer.ensureGhostTintPipeline() && m_renderer.ensureBatchTintSrbs()) {
      m_renderer.setPipeline(cb, m_renderer.m_modelGhostTintPipeline.get());
      const QRhiCommandBuffer::VertexInput ghostBinding(m_renderer.m_modelVertexBuffer.get(), 0);
      const bool ghostIndexed = m_renderer.indexedModelPathActive()
          && m_renderer.m_modelIndexBuffer && m_renderer.m_modelIndexCount > 0;
      if (ghostIndexed) {
        cb->setVertexInput(0, 1, &ghostBinding, m_renderer.m_modelIndexBuffer.get(), 0,
                           QRhiCommandBuffer::IndexUInt32);
      } else {
        cb->setVertexInput(0, 1, &ghostBinding);
      }
      const quint32 stride = qMax(quint32(m_renderer.rhi()->ubufAlignment()), quint32(64));
      const bool rangesValid = m_renderer.m_batchOpaqueFirstVertex.size()
          == m_renderer.m_prepareScene.modelBatches().size();
      int ghostSlot = 0;
      for (const PrepareSceneData::ModelBatch &batch : m_renderer.m_prepareScene.modelBatches()) {
        const int slot = ghostSlot++;
        if (batch.volumeType != 0)
          continue;
        if (batch.vertexCount <= 0 || !rangesValid)
          continue;
        if (ghostIndexed
            && (batch.indexCount < 3
                || batch.firstIndex < 0
                || qsizetype(batch.firstIndex) + batch.indexCount > m_renderer.m_modelIndexCount))
          continue;
        const quint32 drawFirst = ghostIndexed
            ? quint32(batch.firstVertex)
            : m_renderer.m_batchOpaqueFirstVertex.at(slot);
        if (!ghostIndexed
            && qsizetype(drawFirst) + batch.vertexCount > m_renderer.m_modelVertexCount)
          continue;
        const QRhiCommandBuffer::DynamicOffset offsets[2] = {
            QRhiCommandBuffer::DynamicOffset(
                1, quint32(batch.blobIndex < 0 ? 0 : batch.blobIndex) * stride),
            QRhiCommandBuffer::DynamicOffset(2, quint32(slot) * stride)};
        cb->setShaderResources(m_renderer.m_batchGhostTintSrb.get(), 2, offsets);
        if (ghostIndexed)
          cb->drawIndexed(batch.indexCount, 1, batch.firstIndex);
        else
          cb->draw(quint32(batch.vertexCount), 1, drawFirst);
      }
    }
  }

private:
  RhiViewportRenderer &m_renderer;
};

std::unique_ptr<IRenderPass> createModelMeshPass(RhiViewportRenderer &renderer)
{
  return std::make_unique<ModelMeshPass>(renderer);
}

} // namespace OWzx
