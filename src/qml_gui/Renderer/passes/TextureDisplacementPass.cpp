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
// Draw order: after ModelMeshPass, depth-tested with a constant depth bias so
// the overlay sits exactly on the model without z-fighting (the shaded mode
// hides nothing: the displaced preview IS the model's next look).
//
// Zero-vertex contract: Off / no payload / stale payload uploads and draws
// nothing (releaseTextureDisplacementResources drops the GPU buffers when
// the preview clears).
// ===========================================================================

#include "RenderPasses.h"
#include "TextureDisplacementPipeline.h"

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
    releaseTextureDisplacementResources();
    m_textureDispSignature = scene.texturePreviewSignature();
    return true;
  }

  const quint64 payloadRevision = scene.texturePreviewGeometryGeneration();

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
  }

  // ── PreviewBlock UBO: small, uploaded on every uniform-sig change (the
  // extraction bumps the revision whenever the layer knobs move). ──
  if (!ensureBuffer(m_textureDispUniformBuffer, OWzx::kTextureDispPreviewBlockBytes,
                    m_textureDispUniformBufferBytes, QRhiBuffer::UniformBuffer))
    return false;
  const auto &block = scene.texturePreviewUniformBlock();
  static_assert(sizeof(block) == OWzx::kTextureDispPreviewBlockBytes);
  updates->updateDynamicBuffer(m_textureDispUniformBuffer.get(), 0, sizeof(block), &block);

  // Use the exact snapshot that supplied the vertices. The bus may already
  // hold a newer revision by the time the render thread records this batch.
  const auto &payload = scene.texturePreviewPayload();
  const bool shaded = mode == 1;
  if (shaded && !payload)
    return false;
  if (shaded && (!m_textureDispHeightTexture || m_textureDispPayloadRevision != payloadRevision)) {
    const QSize size(payload->heightWidth, payload->heightHeight);
    const qint64 pixels = qint64(size.width()) * size.height();
    const bool hasHeight = !size.isEmpty() && pixels == payload->heightPixels.size();
    auto palette = scene.texturePaletteBlock();
    static_assert(sizeof(palette) == OWzx::kTextureDispPaletteBlockBytes);
    const bool hasColor = !size.isEmpty() && palette.count > 0
        && payload->paletteRgba.size() >= int(palette.count) * 4
        && pixels <= payload->colorPixels.size() / 3;
    if (!hasColor)
      palette.count = 0;
    if (!ensureBuffer(m_textureDispPaletteBuffer, sizeof(palette),
                      m_textureDispPaletteBufferBytes, QRhiBuffer::UniformBuffer))
      return false;
    updates->updateDynamicBuffer(m_textureDispPaletteBuffer.get(), 0, sizeof(palette), &palette);

    if (!m_textureDispHeightSampler) {
      m_textureDispHeightSampler.reset(rhi()->newSampler(
          QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Linear,
          QRhiSampler::Repeat, QRhiSampler::Repeat));
      if (!m_textureDispHeightSampler->create()) {
        m_textureDispHeightSampler.reset();
        return false;
      }
    }
    auto upload = [&](std::unique_ptr<QRhiTexture> &texture, QRhiTexture::Format format,
                      const QImage &image) {
      if (image.isNull())
        return false;
      if (!texture || texture->pixelSize() != image.size()) {
        std::unique_ptr<QRhiTexture> next(rhi()->newTexture(format, image.size(), 1,
            QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips));
        if (!next->create())
          return false;
        m_textureDispShadedPipeline.reset();
        m_textureDispShadedSrb.reset();
        texture = std::move(next);
      }
      updates->uploadTexture(texture.get(), image);
      updates->generateMips(texture.get());
      return true;
    };
    // Both samplers are statically declared. A flat height and a disabled
    // palette still need valid bindings on Metal and D3D.
    QImage height(hasHeight ? size : QSize(1, 1), QImage::Format_Grayscale8);
    if (height.isNull())
      return false;
    if (hasHeight) {
      for (int y = 0; y < size.height(); ++y)
        memcpy(height.scanLine(y), payload->heightPixels.constData() + qsizetype(y) * size.width(),
               size.width());
    } else {
      height.fill(0);
    }
    if (!upload(m_textureDispHeightTexture, QRhiTexture::R8, height))
      return false;
    QImage color;
    if (hasColor) {
      color = QImage(reinterpret_cast<const uchar *>(payload->colorPixels.constData()),
                     size.width(), size.height(), qsizetype(size.width()) * 3,
                     QImage::Format_RGB888).convertToFormat(QImage::Format_RGBA8888);
    } else {
      color = QImage(1, 1, QImage::Format_RGBA8888);
      color.fill(Qt::black);
    }
    if (!upload(m_textureDispColorTexture, QRhiTexture::RGBA8, color))
      return false;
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
      m_textureDispShadedSrb.reset(rhi()->newShaderResourceBindings());
      OWzx::bindDisplacementSurface(*m_textureDispShadedSrb, m_cameraUniformBuffer.get(),
          m_textureDispUniformBuffer.get(), m_textureDispHeightTexture.get(),
          m_textureDispPaletteBuffer.get(), m_textureDispColorTexture.get(),
          m_textureDispHeightSampler.get());
      if (!m_textureDispShadedSrb->create()) {
        m_textureDispShadedSrb.reset();
        return false;
      }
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
    OWzx::configureDisplacementDepth(*m_textureDispShadedPipeline);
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
    OWzx::configureDisplacementDepth(*m_textureDispUvCheckPipeline);
    if (!m_textureDispUvCheckPipeline->create()) {
      m_textureDispUvCheckPipeline.reset();
      return false;
    }
    return true;
  };

  if (!(shaded ? ensureShaded() : ensureUvCheck()))
    return false;
  m_textureDispPayloadRevision = payloadRevision;
  m_textureDispSignature = scene.texturePreviewSignature();
  return true;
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
  setPipeline(cb, pipeline, pipeline->shaderResourceBindings());
  const QRhiCommandBuffer::VertexInput binding(m_textureDispVertexBuffer.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_textureDispVertexCount);
  setSrb(cb, m_srb.get());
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
  m_textureDispSignature = 0;
  m_textureDispPaletteBuffer.reset();
  m_textureDispPaletteBufferBytes = 0;
  m_textureDispColorTexture.reset();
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
    // DirtyGpu is a payload bit, never a pending channel. Mode and knob
    // changes can leave the bus revision and vertex count unchanged.
    if (m_renderer.m_textureDispSignature == m_renderer.m_prepareScene.texturePreviewSignature())
      return 0;
    // Commit uploads only once all referenced resources and the pipeline
    // exist. Failed setup must not leave dangling writes in the frame batch.
    auto *pending = frame.device->rhi()->nextResourceUpdateBatch();
    if (m_renderer.prepareTextureDisplacementPass(pending)) {
      updates->merge(pending);
      pending->release();
    } else {
      pending->release();
      m_renderer.releaseTextureDisplacementResources();
    }
    return 0;
  }

  void render(RhiFrameContext &frame, QRhiCommandBuffer *cb) override
  {
    if (frame.pipelinesReady && frame.canvasType == RhiViewport::CanvasView3D)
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
