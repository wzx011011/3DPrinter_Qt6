// ===========================================================================
// B5-B (v2.5.3 texture displacement): the preview-surface render pass.
//
// Dedicated pass (RenderPasses.h contract) over the TRUE displaced preview
// mesh from TextureDisplacementService. The heavy payload (displaced mesh,
// per-triangle paint flags, corner UVs, decoded height field) travels the
// C++ TexturePreviewBus -> PrepareSceneData extraction (see
// TexturePreviewRenderData.h for the channel contract); this file only
// uploads what the GPU needs: the flat vertex stream (pos3 + uv2 + weight1),
// the R8 height texture and the small std140 PreviewBlock.
//
// Two pipelines, one shared PreviewBlock UBO:
//   Shaded  - texture_displacement_shaded.{vert,frag}: relief shading +
//             parallax march (triplanar family) / Mikkelsen surface gradient
//             (vertex-uv projections), two-light gouraud.
//   UVCheck - texture_displacement_uvcheck.{vert,frag}: procedural checker /
//             distortion heatmap over the painted patch only.
// Draw order: after ModelMeshPass, depth-tested with a slope-scaled bias so
// the overlay sits exactly on the model without z-fighting (the shaded mode
// hides nothing: the displaced preview IS the model's next look).
//
// Zero-vertex contract: Off / no payload / stale payload uploads and draws
// nothing (releaseTextureDisplacementResources drops the GPU buffers when
// the preview clears).
// ===========================================================================

#include "RenderPasses.h"

#include "../RhiViewport.h"
#include "../RhiViewportRenderer.h"
#include "core/rendering/PrepareSceneData.h"
#include "core/rendering/TexturePreviewRenderData.h"

#include <QFile>
#include <QImage>

namespace OWzx {
namespace {
constexpr int kTextureDispPreviewBlockBytes = 96; // 6 x vec4, std140
constexpr int kTextureDispPaletteBlockBytes = 64 * 16 + 16; // vec4[64] + count/pad
constexpr int kTextureDispVertexStride = 6 * sizeof(float);
} // namespace
} // namespace OWzx

// ── RhiViewportRenderer implementation ─────────────────────────────────────

bool RhiViewportRenderer::prepareTextureDisplacementPass(QRhiResourceUpdateBatch *updates)
{
  if (rhi() == nullptr || renderTarget() == nullptr || !m_cameraUniformBuffer)
    return false;

  const PrepareSceneData &scene = m_prepareScene;
  const int mode = scene.texturePreviewMode();
  const QVector<float> &vertices = scene.texturePreviewVertices();

  if (mode == 0 || vertices.isEmpty()) {
    // Off / cleared / stale payload: drop the GPU side so the pass draws
    // nothing (the "zero vertices when no active preview" contract). The
    // pipelines stay (cheap, reused on the next preview).
    if (m_textureDispVertexCount != 0) {
      m_textureDispVertexBuffer.reset();
      m_textureDispVertexBufferBytes = 0;
      m_textureDispVertexCount = 0;
    }
    m_textureDispPayloadRevision = 0;
    if (m_textureDispHeightTextureReady) {
      m_textureDispHeightTexture.reset();
      m_textureDispHeightSampler.reset();
      m_textureDispShadedSrb.reset(); // rebound with the texture next preview
      m_textureDispHeightTextureReady = false;
    }
    return true;
  }

  const quint64 payloadRevision = scene.texturePreviewRevision();

  // ── Vertex buffer: re-upload only when the extraction changed. ──
  const quint32 vertexCount = quint32(vertices.size() / 6);
  const quint32 vertexBytes = quint32(vertices.size()) * sizeof(float);
  if (vertexCount == 0)
    return true;
  if (m_textureDispPayloadRevision != payloadRevision || m_textureDispVertexCount != vertexCount
      || !m_textureDispVertexBuffer) {
    if (!ensureBuffer(m_textureDispVertexBuffer, vertexBytes,
                      m_textureDispVertexBufferBytes, QRhiBuffer::VertexBuffer))
      return false;
    updates->uploadStaticBuffer(m_textureDispVertexBuffer.get(), 0, vertexBytes,
                                vertices.constData());
    m_textureDispVertexCount = vertexCount;
    m_textureDispPayloadRevision = payloadRevision;
    // The old pipelines' SRBs reference nothing mutable (UBO only), but the
    // height texture rebinding below rebuilds the shaded SRB anyway when the
    // payload moved.
  }

  // ── PreviewBlock UBO: small, uploaded on every uniform-sig change (the
  // extraction bumps the revision whenever the layer knobs move). ──
  if (!ensureBuffer(m_textureDispUniformBuffer, OWzx::kTextureDispPreviewBlockBytes,
                    m_textureDispUniformBufferBytes, QRhiBuffer::UniformBuffer))
    return false;
  const auto &block = scene.texturePreviewUniformBlock();
  updates->uploadStaticBuffer(m_textureDispUniformBuffer.get(), 0,
                              OWzx::kTextureDispPreviewBlockBytes, &block);

  // ── Height texture (Shaded only): R8 upload from the payload's decoded
  // grayscale field, shared_ptr held C++-side (bytes never cross QML). ──
  std::shared_ptr<const OWzx::TexturePreviewRenderData> payload;
  {
    const auto sample = OWzx::TexturePreviewBus::instance().latest(
        scene.texturePreviewTargetObject(), scene.texturePreviewTargetVolume());
    payload = sample.data;
  }
  const bool shaded = mode == 1;
  if (shaded && payload && !payload->heightPixels.isEmpty()) {
    const QSize size(payload->heightWidth, payload->heightHeight);
    const bool needNew = !m_textureDispHeightTexture || m_textureDispHeightSize != size;
    if (needNew) {
      m_textureDispHeightTexture.reset(rhi()->newTexture(QRhiTexture::R8, size, 1, QRhiTexture::Flags()));
      if (!m_textureDispHeightTexture->create())
        return false;
      m_textureDispHeightSampler.reset(rhi()->newSampler(
          QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
          QRhiSampler::Repeat, QRhiSampler::Repeat));
      if (!m_textureDispHeightSampler->create())
        return false;
      m_textureDispHeightSize = size;
      m_textureDispShadedSrb.reset(); // rebuild the SRB with the new texture
    }
    // Pack into a properly strided grayscale image (QRhi uploads the QImage
    // layout verbatim).
    QImage image(size, QImage::Format_Grayscale8);
    const char *pixels = payload->heightPixels.constData();
    for (int y = 0; y < size.height(); ++y)
      memcpy(image.scanLine(y), pixels + size_t(y) * size.width(),
             size_t(size.width()));
    updates->uploadTexture(m_textureDispHeightTexture.get(), image);
    m_textureDispHeightUpload = QByteArray(); // pixels live in the payload
    m_textureDispHeightTextureReady = true;
  }

  // ── Palette UBO + colour texture (shaded mode only, palette_count > 0). ──
  const bool wantColor = shaded && payload && payload->paletteCount > 0
      && !payload->colorPixels.isEmpty();
  if (wantColor && !payload->paletteRgba.isEmpty()) {
    if (!ensureBuffer(m_textureDispPaletteBuffer, OWzx::kTextureDispPaletteBlockBytes,
                      m_textureDispPaletteBufferBytes, QRhiBuffer::UniformBuffer))
      return false;
    updates->uploadStaticBuffer(m_textureDispPaletteBuffer.get(), 0,
                                OWzx::kTextureDispPaletteBlockBytes,
                                &scene.texturePaletteBlock());
    const QSize colorSize(payload->heightWidth, payload->heightHeight);
    if (!m_textureDispColorTexture || m_textureDispColorSize != colorSize) {
      m_textureDispColorTexture.reset(
          rhi()->newTexture(QRhiTexture::RGBA8, colorSize, 1, QRhiTexture::Flags()));
      if (!m_textureDispColorTexture->create())
        return false;
      m_textureDispColorSampler.reset(rhi()->newSampler(
          QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
          QRhiSampler::Repeat, QRhiSampler::Repeat));
      if (!m_textureDispColorSampler->create())
        return false;
      m_textureDispColorSize = colorSize;
      m_textureDispShadedSrb.reset();
    }
    QImage colorImage(colorSize, QImage::Format_RGBA8888);
    const char *src = payload->colorPixels.constData();
    for (int y = 0; y < colorSize.height(); ++y) {
      unsigned char *dst = colorImage.scanLine(y);
      for (int x = 0; x < colorSize.width(); ++x) {
        const int si = (size_t(y) * size_t(colorSize.width()) + size_t(x)) * 3;
        const int di = x * 4;
        dst[di + 0] = quint8(src[si + 0]);
        dst[di + 1] = quint8(src[si + 1]);
        dst[di + 2] = quint8(src[si + 2]);
        dst[di + 3] = 255;
      }
    }
    updates->uploadTexture(m_textureDispColorTexture.get(), colorImage);
    m_textureDispColorReady = true;
  } else if (m_textureDispColorReady) {
    m_textureDispColorTexture.reset();
    m_textureDispColorSampler.reset();
    m_textureDispPaletteBuffer.reset();
    m_textureDispPaletteBufferBytes = 0;
    m_textureDispColorSize = QSize();
    m_textureDispColorReady = false;
    m_textureDispShadedSrb.reset();
  }

  if (!shaded && m_textureDispHeightTextureReady) {
    // UVCheck needs no sampler; free it while that mode is active.
    m_textureDispHeightTexture.reset();
    m_textureDispHeightSampler.reset();
    m_textureDispShadedSrb.reset();
    m_textureDispHeightTextureReady = false;
  }

  // ── Pipelines + SRBs ──
  auto ensureShaded = [this]() -> bool {
    if (m_textureDispShadedPipeline)
      return true;
    if (m_pipelineFailed)
      return false;
    QShader vs = loadShader(QStringLiteral(
        ":/rhi_viewport/shaders/texture_displacement_shaded.vert.qsb"));
    QShader fs = loadShader(QStringLiteral(
        ":/rhi_viewport/shaders/texture_displacement_shaded.frag.qsb"));
    if (!vs.isValid() || !fs.isValid())
      return false;
    if (!m_textureDispShadedSrb) {
      const auto cameraBinding = QRhiShaderResourceBinding::uniformBuffer(
          0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
          m_cameraUniformBuffer.get());
      const auto previewBinding = QRhiShaderResourceBinding::uniformBuffer(
          1, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
          m_textureDispUniformBuffer.get());
      m_textureDispShadedSrb.reset(rhi()->newShaderResourceBindings());
      if (m_textureDispHeightTextureReady && m_textureDispHeightTexture) {
        // The height sampler rides binding 2; setBindings takes an
        // initializer_list, so the full list is built before create().
        const auto heightBinding = QRhiShaderResourceBinding::sampledTexture(
            2, QRhiShaderResourceBinding::FragmentStage,
            m_textureDispHeightTexture.get(), m_textureDispHeightSampler.get());
        if (m_textureDispColorReady && m_textureDispColorTexture && m_textureDispPaletteBuffer) {
          const auto paletteBinding = QRhiShaderResourceBinding::uniformBuffer(
              3, QRhiShaderResourceBinding::FragmentStage,
              m_textureDispPaletteBuffer.get());
          const auto colorBinding = QRhiShaderResourceBinding::sampledTexture(
              4, QRhiShaderResourceBinding::FragmentStage,
              m_textureDispColorTexture.get(), m_textureDispColorSampler.get());
          m_textureDispShadedSrb->setBindings(
              {cameraBinding, previewBinding, heightBinding, paletteBinding, colorBinding});
        } else {
          m_textureDispShadedSrb->setBindings({cameraBinding, previewBinding, heightBinding});
        }
      } else {
        m_textureDispShadedSrb->setBindings({cameraBinding, previewBinding});
      }
      if (!m_textureDispShadedSrb->create())
        return false;
    }
    m_textureDispShadedPipeline.reset(rhi()->newGraphicsPipeline());
    m_textureDispShadedPipeline->setSampleCount(renderTarget()->sampleCount());
    m_textureDispShadedPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
    m_textureDispShadedPipeline->setShaderStages({
        QRhiShaderStage(QRhiShaderStage::Vertex, vs),
        QRhiShaderStage(QRhiShaderStage::Fragment, fs),
    });
    m_textureDispShadedPipeline->setShaderResourceBindings(m_textureDispShadedSrb.get());
    QRhiVertexInputLayout inputLayout;
    inputLayout.setBindings({{OWzx::kTextureDispVertexStride}});
    inputLayout.setAttributes({
        QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, 0),
        QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float2, 3 * sizeof(float)),
        QRhiVertexInputAttribute(0, 2, QRhiVertexInputAttribute::Float, 5 * sizeof(float)),
    });
    m_textureDispShadedPipeline->setVertexInputLayout(inputLayout);
    m_textureDispShadedPipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    m_textureDispShadedPipeline->setDepthTest(true);
    m_textureDispShadedPipeline->setDepthWrite(false);
    // The displaced preview coincides with the model surface away from the
    // relief: a small slope-scaled bias keeps the overlay legible without
    // z-fighting (same lever the paint overlay's pipeline uses).
    m_textureDispShadedPipeline->setDepthBias(1.0f);
    if (!m_textureDispShadedPipeline->create()) {
      m_textureDispShadedPipeline.reset();
      return false;
    }
    return true;
  };

  auto ensureUvCheck = [this]() -> bool {
    if (m_textureDispUvCheckPipeline)
      return true;
    if (m_pipelineFailed)
      return false;
    QShader vs = loadShader(QStringLiteral(
        ":/rhi_viewport/shaders/texture_displacement_uvcheck.vert.qsb"));
    QShader fs = loadShader(QStringLiteral(
        ":/rhi_viewport/shaders/texture_displacement_uvcheck.frag.qsb"));
    if (!vs.isValid() || !fs.isValid())
      return false;
    if (!m_textureDispUvCheckSrb) {
      m_textureDispUvCheckSrb.reset(rhi()->newShaderResourceBindings());
      m_textureDispUvCheckSrb->setBindings({
          QRhiShaderResourceBinding::uniformBuffer(
              0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
              m_cameraUniformBuffer.get()),
          QRhiShaderResourceBinding::uniformBuffer(
              1, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
              m_textureDispUniformBuffer.get()),
      });
      if (!m_textureDispUvCheckSrb->create())
        return false;
    }
    m_textureDispUvCheckPipeline.reset(rhi()->newGraphicsPipeline());
    m_textureDispUvCheckPipeline->setSampleCount(renderTarget()->sampleCount());
    m_textureDispUvCheckPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
    m_textureDispUvCheckPipeline->setShaderStages({
        QRhiShaderStage(QRhiShaderStage::Vertex, vs),
        QRhiShaderStage(QRhiShaderStage::Fragment, fs),
    });
    m_textureDispUvCheckPipeline->setShaderResourceBindings(m_textureDispUvCheckSrb.get());
    QRhiVertexInputLayout inputLayout;
    inputLayout.setBindings({{OWzx::kTextureDispVertexStride}});
    inputLayout.setAttributes({
        QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, 0),
        QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float2, 3 * sizeof(float)),
        QRhiVertexInputAttribute(0, 2, QRhiVertexInputAttribute::Float, 5 * sizeof(float)),
    });
    m_textureDispUvCheckPipeline->setVertexInputLayout(inputLayout);
    m_textureDispUvCheckPipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    m_textureDispUvCheckPipeline->setDepthTest(true);
    m_textureDispUvCheckPipeline->setDepthWrite(false);
    m_textureDispUvCheckPipeline->setDepthBias(1.0f);
    if (!m_textureDispUvCheckPipeline->create()) {
      m_textureDispUvCheckPipeline.reset();
      return false;
    }
    return true;
  };

  if (shaded)
    return ensureShaded();
  if (mode == 2)
    return ensureUvCheck();
  return true; // PaintMask: the kind-4 paint overlay renders it
}

void RhiViewportRenderer::renderTextureDisplacementPass(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || m_textureDispVertexCount == 0)
    return;
  const int mode = m_prepareScene.texturePreviewMode();
  QRhiGraphicsPipeline *pipeline = mode == 1 ? m_textureDispShadedPipeline.get()
                                             : (mode == 2 ? m_textureDispUvCheckPipeline.get()
                                                          : nullptr);
  if (!pipeline || !m_textureDispVertexBuffer)
    return;
  setPipeline(cb, pipeline);
  const QRhiCommandBuffer::VertexInput binding(m_textureDispVertexBuffer.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_textureDispVertexCount);
}

void RhiViewportRenderer::releaseTextureDisplacementResources()
{
  m_textureDispShadedPipeline.reset();
  m_textureDispUvCheckPipeline.reset();
  m_textureDispShadedSrb.reset();
  m_textureDispUvCheckSrb.reset();
  m_textureDispUniformBuffer.reset();
  m_textureDispVertexBuffer.reset();
  m_textureDispVertexBufferBytes = 0;
  m_textureDispVertexCount = 0;
  m_textureDispPayloadRevision = 0;
  m_textureDispHeightTexture.reset();
  m_textureDispHeightSampler.reset();
  m_textureDispHeightTextureReady = false;
  m_textureDispHeightUpload.clear();
  m_textureDispHeightSize = QSize();
  m_textureDispPaletteBuffer.reset();
  m_textureDispPaletteBufferBytes = 0;
  m_textureDispColorTexture.reset();
  m_textureDispColorSampler.reset();
  m_textureDispColorSize = QSize();
  m_textureDispColorReady = false;
}

// ── The IRenderPass adapter (OWzx scope so the renderer's friend matches) ──

namespace OWzx {
class TextureDisplacementPass final : public IRenderPass
{
public:
  explicit TextureDisplacementPass(RhiViewportRenderer &renderer)
      : m_renderer(renderer)
  {}

  const char *name() const override { return "TextureDisplacementPass"; }

  quint32 prepare(RhiFrameContext &frame, QRhiResourceUpdateBatch *updates) override
  {
    // The preview surface only exists in the Prepare canvas.
    if (frame.canvasType != RhiViewport::CanvasView3D)
      return 0;
    if ((frame.pendingChannels & PrepareSceneData::DirtyGpu) == 0
        && m_renderer.m_textureDispPayloadRevision
               == m_renderer.m_prepareScene.texturePreviewRevision()
        && m_renderer.m_prepareScene.texturePreviewVertices().isEmpty()
               == (m_renderer.m_textureDispVertexCount == 0))
      return 0;
    if (m_renderer.prepareTextureDisplacementPass(updates))
      return PrepareSceneData::DirtyGpu;
    return 0;
  }

  void render(RhiFrameContext &frame, QRhiCommandBuffer *cb) override
  {
    Q_UNUSED(frame)
    m_renderer.renderTextureDisplacementPass(cb);
  }

  void releaseRenderPassDependentResources() override
  {
    m_renderer.releaseTextureDisplacementResources();
  }
  void releaseResources() override { releaseRenderPassDependentResources(); }

private:
  RhiViewportRenderer &m_renderer;
};

std::unique_ptr<IRenderPass> createTextureDisplacementPass(RhiViewportRenderer &renderer)
{
  return std::make_unique<TextureDisplacementPass>(renderer);
}

} // namespace OWzx
