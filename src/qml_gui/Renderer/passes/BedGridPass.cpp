#include "../RhiViewportRenderer.h"
#include "../RhiViewport.h"
#include "core/rendering/AssemblyMeasureGeometry.h"
#include "core/rendering/BedSurfaceLayout.h"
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

// P15.8 (BOLDGRID) v2: screen-space bolder grid lines. Upstream render_grid
// runs the bolder set through the dashed_thick_lines geometry shader
// (PartPlate.cpp:1039-1052): a constant-width screen-space strip with an
// analytic alpha feather, so the line is ~2px at any zoom/orbit. QRhi has no
// geometry stage, so the expansion lives in the bold_line vertex shader and
// this pipeline carries its own shader pair, a blended/no-depth-write state
// (the feather is translucent) and a dedicated SRB: binding 0 = the shared
// camera UBO (MVP), binding 1 = the bold params UBO (viewport px size, core
// width, aa radius) that uploadCameraUniform keeps in sync.
bool RhiViewportRenderer::ensureBoldLinePipeline()
{
  if (m_boldLinePipeline)
    return true;
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr
      || !m_cameraUniformBuffer)
    return false;

  QShader vertexShader = loadShader(QStringLiteral(":/rhi_viewport/shaders/bold_line.vert.qsb"));
  QShader fragmentShader = loadShader(QStringLiteral(":/rhi_viewport/shaders/bold_line.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
    return false;

  if (!m_boldLineParamBuffer
      && !ensureBuffer(m_boldLineParamBuffer, 256, m_boldLineParamBufferBytes,
                       QRhiBuffer::UniformBuffer)) {
    m_boldLineParamBufferBytes = 0;
    return false;
  }
  if (!m_boldLineSrb) {
    m_boldLineSrb.reset(rhi()->newShaderResourceBindings());
    m_boldLineSrb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage, m_cameraUniformBuffer.get()),
        QRhiShaderResourceBinding::uniformBuffer(
            1, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
            m_boldLineParamBuffer.get()),
    });
    if (!m_boldLineSrb->create()) {
      m_boldLineSrb.reset();
      return false;
    }
  }

  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({QRhiVertexInputBinding(sizeof(BoldLineVertex))});
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, offsetof(BoldLineVertex, p0x)),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float3, offsetof(BoldLineVertex, p1x)),
      QRhiVertexInputAttribute(0, 2, QRhiVertexInputAttribute::Float2, offsetof(BoldLineVertex, end)),
      QRhiVertexInputAttribute(0, 3, QRhiVertexInputAttribute::Float4, offsetof(BoldLineVertex, r)),
      QRhiVertexInputAttribute(0, 4, QRhiVertexInputAttribute::Float2, offsetof(BoldLineVertex, spacing)),
  });

  m_renderPassDescriptor = renderTarget()->renderPassDescriptor();
  m_boldLinePipeline.reset(rhi()->newGraphicsPipeline());
  m_boldLinePipeline->setSampleCount(renderTarget()->renderPassDescriptor() ? renderTarget()->sampleCount() : 1);
  m_boldLinePipeline->setTopology(QRhiGraphicsPipeline::Triangles);
  m_boldLinePipeline->setShaderStages({
      QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
      QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
  });
  m_boldLinePipeline->setShaderResourceBindings(m_boldLineSrb.get());
  m_boldLinePipeline->setVertexInputLayout(inputLayout);
  m_boldLinePipeline->setRenderPassDescriptor(m_renderPassDescriptor);
  // BedGridPass runs as Pass 0 immediately after m_bedFillBuffer and before
  // models, toolpaths, bed-model, and axes. Keeping depthTest ON caused the
  // constant-clip.z screen-space line strips to z-fight with the y=0 bed fill
  // quad when orbiting (breaking grid lines into dashed patches along tilted
  // angles and the quad diagonal). Disabling depth test/write here eliminates
  // bed/grid z-fighting completely while m_bedFillBuffer keeps writing y=0
  // depth for sinking-model occlusion in ModelMeshPass.
  m_boldLinePipeline->setDepthTest(false);
  m_boldLinePipeline->setDepthWrite(false);
  QRhiGraphicsPipeline::TargetBlend blend;
  blend.enable = true;
  blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
  blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
  blend.srcAlpha = QRhiGraphicsPipeline::One;
  blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
  m_boldLinePipeline->setTargetBlends({blend});
  if (!m_boldLinePipeline->create()) {
    m_boldLinePipeline.reset();
    return false;
  }
  return true;
}

// ── v5.16 (BEDTYPE-TEX): BBL bed-type texture part tables ───────────────────
// Ported verbatim from upstream PartPlateList::init_bed_type_info /
// init_cali_texture_info (PartPlate.cpp:5505-5575): per-bed-type overlay
// strips positioned in mm relative to the plate origin. BedType indices
// follow libslic3r PrintConfig.hpp:255 (btDefault=0, SuperTack=1, PC=2,
// EP=3, PEI=4, PTE=5, PCT=6).
namespace {
struct BedTypePartDef {
  const char *file;
  float x, y, w, h;
};
const BedTypePartDef kBedTypeParts[][3] = {
    /* btDefault */ {},
    /* btSuperTack */ {{"bbl_bed_st_left.svg", 9, 70, 12.5f, 170},
                        {"bbl_bed_st_bottom.svg", 74, -10, 148, 12}, {}},
    /* btPC */ {{"bbl_bed_pc_left.svg", 10, 130, 10, 110},
                 {"bbl_bed_pc_bottom.svg", 74, -10, 148, 12}, {}},
    /* btEP */ {{"bbl_bed_ep_left.svg", 7.5f, 90, 12.5f, 150},
                 {"bbl_bed_ep_bottom.svg", 74, -10, 148, 12}, {}},
    /* btPEI */ {{"bbl_bed_pei_left.svg", 7.5f, 50, 12.5f, 190},
                  {"bbl_bed_pei_bottom.svg", 74, -10, 148, 12}, {}},
    /* btPTE */ {{"bbl_bed_pte_left.svg", 10, 80, 10, 160},
                  {"bbl_bed_pte_bottom.svg", 74, -10, 148, 12}, {}},
    /* btPCT */ {{"orca_bed_pct_left.svg", 10, 130, 10, 110},
                  {"bbl_bed_pc_bottom.svg", 74, -10, 148, 12}, {}},
};
const BedTypePartDef kCaliPart = {"bbl_cali_lines.svg", 18, 2, 224, 16};
} // namespace

// ── Cached soft ground contact shadow map & receiver quad ───────────────────
namespace {
constexpr int kGroundShadowMapSize = 512;
struct GroundShadowVert {
  float x, y, z, u, v;
  float texel = 1.0f / kGroundShadowMapSize;
};
} // namespace

void RhiViewportRenderer::releaseGroundShadowResources()
{
  m_groundShadowQuadPipeline.reset();
  m_groundShadowQuadSrb.reset();
  m_groundShadowQuadVb.reset();
  m_groundShadowQuadVbBytes = 0;
  m_shadowCasterPipeline.reset();
  m_shadowCasterSrb.reset();
  m_shadowCasterInstancedPipeline.reset();
  m_shadowCasterInstancedSrb.reset();
  m_shadowInstanceBuffer.reset();
  m_shadowInstanceBufferBytes = 0;
  m_shadowInstances.clear();
  m_shadowCasterSrbMatrixUbo = nullptr;
  m_shadowCasterSrbMatrixBytes = 0;
  m_shadowCameraUbo.reset();
  m_shadowCameraUboBytes = 0;
  m_groundShadowSampler.reset();
  m_groundShadowTarget.reset();
  if (m_groundShadowRpDesc != nullptr) {
    delete m_groundShadowRpDesc;
    m_groundShadowRpDesc = nullptr;
  }
  m_groundShadowDepth.reset();
  m_groundShadowTex.reset();
  m_groundShadowDirty = true;
  m_groundShadowValid = false;
}

bool RhiViewportRenderer::ensureGroundShadowResources()
{
  if (rhi() == nullptr)
    return false;
  if (!m_cameraUniformBuffer || (!instancedChunkPathActive() && !m_batchMatrixUbo))
    return false;

  if (!m_groundShadowTex) {
    m_groundShadowTex.reset(rhi()->newTexture(
        QRhiTexture::RGBA8, QSize(kGroundShadowMapSize, kGroundShadowMapSize),
        /*sampleCount=*/1, QRhiTexture::RenderTarget));
    if (!m_groundShadowTex || !m_groundShadowTex->create()) {
      releaseGroundShadowResources();
      return false;
    }
  }
  if (!m_groundShadowDepth) {
    m_groundShadowDepth.reset(rhi()->newRenderBuffer(
        QRhiRenderBuffer::DepthStencil,
        QSize(kGroundShadowMapSize, kGroundShadowMapSize),
        /*sampleCount=*/1));
    if (!m_groundShadowDepth || !m_groundShadowDepth->create()) {
      releaseGroundShadowResources();
      return false;
    }
  }
  if (!m_groundShadowTarget) {
    QRhiTextureRenderTargetDescription desc(
        QRhiColorAttachment(m_groundShadowTex.get()),
        m_groundShadowDepth.get());
    m_groundShadowTarget.reset(rhi()->newTextureRenderTarget(desc));
    if (!m_groundShadowTarget) {
      releaseGroundShadowResources();
      return false;
    }
    m_groundShadowRpDesc = m_groundShadowTarget->newCompatibleRenderPassDescriptor();
    m_groundShadowTarget->setRenderPassDescriptor(m_groundShadowRpDesc);
    if (!m_groundShadowTarget->create()) {
      releaseGroundShadowResources();
      return false;
    }
  }
  if (!m_groundShadowSampler) {
    m_groundShadowSampler.reset(rhi()->newSampler(
        QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
        QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    if (!m_groundShadowSampler || !m_groundShadowSampler->create()) {
      releaseGroundShadowResources();
      return false;
    }
  }
  if (!ensureBuffer(m_shadowCameraUbo, 256, m_shadowCameraUboBytes,
                    QRhiBuffer::UniformBuffer)) {
    return false;
  }

  if (!instancedChunkPathActive()) {
    const quint32 stride = qMax(quint32(rhi()->ubufAlignment()), quint32(64));
    if (!m_shadowCasterSrb
        || m_shadowCasterSrbMatrixUbo != m_batchMatrixUbo.get()
        || m_shadowCasterSrbMatrixBytes != m_batchMatrixUboBytes) {
      m_shadowCasterPipeline.reset();
      m_shadowCasterSrb.reset(rhi()->newShaderResourceBindings());
      m_shadowCasterSrb->setBindings({
          QRhiShaderResourceBinding::uniformBuffer(
              0, QRhiShaderResourceBinding::VertexStage, m_shadowCameraUbo.get()),
          QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
              1, QRhiShaderResourceBinding::VertexStage, m_batchMatrixUbo.get(), stride),
      });
      if (!m_shadowCasterSrb->create()) {
        m_shadowCasterSrb.reset();
        return false;
      }
      m_shadowCasterSrbMatrixUbo = m_batchMatrixUbo.get();
      m_shadowCasterSrbMatrixBytes = m_batchMatrixUboBytes;
    }

    if (!m_shadowCasterPipeline) {
      const QShader vs = loadShader(QStringLiteral(":/rhi_viewport/shaders/shadow_caster.vert.qsb"));
      const QShader fs = loadShader(QStringLiteral(":/rhi_viewport/shaders/shadow_caster.frag.qsb"));
      if (!vs.isValid() || !fs.isValid())
        return false;

      QRhiVertexInputLayout inputLayout;
      inputLayout.setBindings({QRhiVertexInputBinding(sizeof(Vertex))});
      inputLayout.setAttributes({
          QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, offsetof(Vertex, x)),
          QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float4, offsetof(Vertex, r)),
      });

      m_shadowCasterPipeline.reset(rhi()->newGraphicsPipeline());
      m_shadowCasterPipeline->setSampleCount(1);
      m_shadowCasterPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
      m_shadowCasterPipeline->setShaderStages({
          QRhiShaderStage(QRhiShaderStage::Vertex, vs),
          QRhiShaderStage(QRhiShaderStage::Fragment, fs),
      });
      m_shadowCasterPipeline->setShaderResourceBindings(m_shadowCasterSrb.get());
      m_shadowCasterPipeline->setVertexInputLayout(inputLayout);
      m_shadowCasterPipeline->setRenderPassDescriptor(m_groundShadowRpDesc);
      m_shadowCasterPipeline->setDepthTest(true);
      m_shadowCasterPipeline->setDepthWrite(true);
      m_shadowCasterPipeline->setTargetBlends({});
      if (!m_shadowCasterPipeline->create()) {
        m_shadowCasterPipeline.reset();
        return false;
      }
    }
  }

  if (!m_groundShadowQuadSrb) {
    m_groundShadowQuadSrb.reset(rhi()->newShaderResourceBindings());
    m_groundShadowQuadSrb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage, m_cameraUniformBuffer.get()),
        QRhiShaderResourceBinding::sampledTexture(
            1, QRhiShaderResourceBinding::FragmentStage,
            m_groundShadowTex.get(), m_groundShadowSampler.get()),
    });
    if (!m_groundShadowQuadSrb->create()) {
      m_groundShadowQuadSrb.reset();
      return false;
    }
  }

  return true;
}

bool RhiViewportRenderer::ensureGroundShadowQuadPipeline()
{
  if (m_groundShadowQuadPipeline)
    return true;
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr
      || !m_groundShadowQuadSrb)
    return false;

  const QShader vs = loadShader(QStringLiteral(":/rhi_viewport/shaders/ground_shadow.vert.qsb"));
  const QShader fs = loadShader(QStringLiteral(":/rhi_viewport/shaders/ground_shadow.frag.qsb"));
  if (!vs.isValid() || !fs.isValid())
    return false;

  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({QRhiVertexInputBinding(sizeof(GroundShadowVert))});
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, 0),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float3, 3 * sizeof(float)),
  });

  m_groundShadowQuadPipeline.reset(rhi()->newGraphicsPipeline());
  m_groundShadowQuadPipeline->setSampleCount(renderTarget()->sampleCount());
  m_groundShadowQuadPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
  m_groundShadowQuadPipeline->setShaderStages({
      QRhiShaderStage(QRhiShaderStage::Vertex, vs),
      QRhiShaderStage(QRhiShaderStage::Fragment, fs),
  });
  m_groundShadowQuadPipeline->setShaderResourceBindings(m_groundShadowQuadSrb.get());
  m_groundShadowQuadPipeline->setVertexInputLayout(inputLayout);
  m_groundShadowQuadPipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
  m_groundShadowQuadPipeline->setDepthTest(false);
  m_groundShadowQuadPipeline->setDepthWrite(false);
  QRhiGraphicsPipeline::TargetBlend blend;
  blend.enable = true;
  blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
  blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
  blend.srcAlpha = QRhiGraphicsPipeline::One;
  blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
  m_groundShadowQuadPipeline->setTargetBlends({blend});
  if (!m_groundShadowQuadPipeline->create()) {
    m_groundShadowQuadPipeline.reset();
    return false;
  }
  return true;
}

bool RhiViewportRenderer::uploadGroundShadowSetup(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr || !m_shadowCameraUbo)
    return false;

  const int plateCount = m_prepareScene.plateCount() > 0 ? m_prepareScene.plateCount() : 1;
  const float bedW = qMax(1.0f, m_prepareScene.bedWidth());
  const float bedD = qMax(1.0f, m_prepareScene.bedDepth());
  const float ox = m_prepareScene.bedOriginX();
  const float oy = m_prepareScene.bedOriginY();

  // Batch 4B: the fixed 512x512 shadow map previously stretched across the
  // WHOLE plate grid (the union frustum below), so on a 2x3 multi-plate
  // layout each plate got ~170 shadow-map pixels per side and the contact
  // shadows smeared. Upstream renders contact shadows per PartPlate
  // (Bed3D::renderShadow picks the plate-local volume). Tighten the
  // ortho frustum to the ACTIVE plate (+pad) so all 512 pixels serve one
  // plate's footprint and the shadow stays crisp at any multi-plate count.
  const int validPlate = (m_prepareScene.currentPlateIndex() >= 0
                          && m_prepareScene.currentPlateIndex() < plateCount)
      ? m_prepareScene.currentPlateIndex() : 0;
  float offX = 0.0f;
  float offZ = 0.0f;
  PrepareSceneData::plateGridOffset(validPlate, plateCount, bedW, bedD, offX, offZ);
  float minX = ox + offX;
  float maxX = ox + offX + bedW;
  float minZ = oy + offZ;
  float maxZ = oy + offZ + bedD;
  const float pad = 24.0f;
  minX -= pad;
  maxX += pad;
  minZ -= pad;
  maxZ += pad;
  m_shadowRectMinX = minX;
  m_shadowRectMaxX = maxX;
  m_shadowRectMinZ = minZ;
  m_shadowRectMaxZ = maxZ;

  QMatrix4x4 ortho;
  ortho.ortho(minX, maxX, minZ, maxZ, -10.0f, 400.0f);
  const QMatrix4x4 shadowProj = rhi()->clipSpaceCorrMatrix() * ortho;

  struct ShadowCamBlockPacked {
    float shadowProj[16];
    float lightShear[4];
  };
  ShadowCamBlockPacked camPacked{};
  std::memcpy(camPacked.shadowProj, shadowProj.constData(), 16 * sizeof(float));
  camPacked.lightShear[0] = 0.14f;
  camPacked.lightShear[1] = 0.12f;
  updates->updateDynamicBuffer(m_shadowCameraUbo.get(), 0, sizeof(camPacked), &camPacked);

  const bool flipV = !rhi()->isYUpInFramebuffer();
  const float vMinZ = flipV ? 1.0f : 0.0f;
  const float vMaxZ = flipV ? 0.0f : 1.0f;
  const float yQuad = 0.03f;
  const GroundShadowVert quad[6] = {
      {minX, yQuad, minZ, 0.0f, vMinZ},
      {maxX, yQuad, minZ, 1.0f, vMinZ},
      {maxX, yQuad, maxZ, 1.0f, vMaxZ},
      {minX, yQuad, minZ, 0.0f, vMinZ},
      {maxX, yQuad, maxZ, 1.0f, vMaxZ},
      {minX, yQuad, maxZ, 0.0f, vMaxZ},
  };
  const quint32 quadBytes = quint32(sizeof(quad));
  if (!ensureBuffer(m_groundShadowQuadVb, quadBytes, m_groundShadowQuadVbBytes,
                    QRhiBuffer::VertexBuffer)
      || !m_groundShadowQuadVb) {
    return false;
  }
  updates->uploadStaticBuffer(m_groundShadowQuadVb.get(), 0, quadBytes, quad);
  return true;
}

void RhiViewportRenderer::renderGroundShadowMapPass(QRhiCommandBuffer *cb,
                                                     QRhiResourceUpdateBatch *updates)
{
  if (instancedChunkPathActive()) {
    renderInstancedGroundShadowMapPass(cb, updates);
    return;
  }
  if (cb == nullptr || !m_groundShadowTarget || !m_shadowCasterPipeline
      || !m_shadowCasterSrb || !m_modelVertexBuffer || m_modelVertexCount == 0)
    return;

  cb->beginPass(m_groundShadowTarget.get(), QColor(0, 255, 0, 0), {1.0f, 0}, updates);
  resetPassBindings();
  cb->setViewport(QRhiViewport(0, 0, float(kGroundShadowMapSize), float(kGroundShadowMapSize)));
  setPipeline(cb, m_shadowCasterPipeline.get(), m_shadowCasterSrb.get());

  const quint32 stride = qMax(quint32(rhi()->ubufAlignment()), quint32(64));
  const QRhiCommandBuffer::VertexInput modelBinding(m_modelVertexBuffer.get(), 0);
  if (indexedModelPathActive() && m_modelIndexBuffer && m_modelIndexCount > 0) {
    cb->setVertexInput(0, 1, &modelBinding, m_modelIndexBuffer.get(), 0,
                       QRhiCommandBuffer::IndexUInt32);
    for (const PrepareSceneData::ModelBatch &batch : m_prepareScene.modelBatches()) {
      if (batch.translucent || batch.indexCount < 3
          || qsizetype(batch.firstVertex) + batch.vertexCount > m_modelVertexCount)
        continue;
      const quint32 dyn = quint32(batch.blobIndex < 0 ? 0 : batch.blobIndex) * stride;
      const QRhiCommandBuffer::DynamicOffset dynOffsets[1] = {
          QRhiCommandBuffer::DynamicOffset(1, dyn)};
      cb->setShaderResources(m_shadowCasterSrb.get(), 1, dynOffsets);
      cb->drawIndexed(batch.indexCount, 1, batch.firstIndex);
    }
  } else {
    cb->setVertexInput(0, 1, &modelBinding);
    const QRhiCommandBuffer::DynamicOffset dynOffsets[1] = {
        QRhiCommandBuffer::DynamicOffset(1, 0)};
    cb->setShaderResources(m_shadowCasterSrb.get(), 1, dynOffsets);
    cb->draw(m_modelVertexCount);
  }

  cb->endPass();
  resetPassBindings();
  m_groundShadowDirty = false;
  m_groundShadowValid = true;
}

void RhiViewportRenderer::renderGroundShadow(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || !m_groundShadowValid || !m_groundShadowQuadVb)
    return;
  if (!ensureGroundShadowQuadPipeline())
    return;
  setPipeline(cb, m_groundShadowQuadPipeline.get(), m_groundShadowQuadSrb.get());
  const QRhiCommandBuffer::VertexInput binding(m_groundShadowQuadVb.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(6);
  setSrb(cb, m_srb.get());
}

// ── v5.15 (BEDTEX): textured print-bed quad ────────────────────────────────
// Upstream contract: PartPlate::render_logo / render_logo_texture load the
// printer profile's bed_texture image (PNG directly, SVG rasterized, capped
// at 2048px) and draw it blended over the plate background + grid with depth
// test/write off (see PartPlate.cpp:736-878).
bool RhiViewportRenderer::ensureBedTexturePipeline()
{
  if (m_bedTexturePipeline)
    return true;
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr)
    return false;
  // The SRB references the texture + sampler, so creation is deferred until
  // a texture has actually been uploaded.
  if (!m_bedTexture || !m_bedTextureSampler || !m_cameraUniformBuffer)
    return false;

  if (!m_bedTextureSrb) {
    m_bedTextureSrb.reset(rhi()->newShaderResourceBindings());
    m_bedTextureSrb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage, m_cameraUniformBuffer.get()),
        QRhiShaderResourceBinding::sampledTexture(
            1, QRhiShaderResourceBinding::FragmentStage,
            m_bedTexture.get(), m_bedTextureSampler.get()),
    });
    if (!m_bedTextureSrb->create())
      return false;
  }

  const QShader vertexShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/bed_texture.vert.qsb"));
  const QShader fragmentShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/bed_texture.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
    return false;

  // 5 floats: pos.xyz + uv.xy
  struct BedTextureVertex { float x, y, z, u, v; };
  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({QRhiVertexInputBinding(sizeof(BedTextureVertex))});
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, 0),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float2, 3 * sizeof(float)),
  });

  m_bedTexturePipeline.reset(rhi()->newGraphicsPipeline());
  m_bedTexturePipeline->setSampleCount(renderTarget()->sampleCount());
  m_bedTexturePipeline->setTopology(QRhiGraphicsPipeline::Triangles);
  m_bedTexturePipeline->setShaderStages({
      QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
      QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
  });
  m_bedTexturePipeline->setShaderResourceBindings(m_bedTextureSrb.get());
  m_bedTexturePipeline->setVertexInputLayout(inputLayout);
  m_bedTexturePipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
  // SHADER-PORT v6: upstream draws the bed/logo texture with depth test ON
  // (GL_DEPTH_TEST stays enabled from the PartPlate::render entry,
  // PartPlate.cpp:3504; the re-enable in render_logo_texture is commented
  // out at :773) and depth write OFF (glDepthMask(GL_FALSE), :778). With the
  // test enabled, objects already drawn in front of the texture plane
  // occlude it instead of the texture painting over them.
  m_bedTexturePipeline->setDepthTest(true);
  m_bedTexturePipeline->setDepthWrite(false);
  QRhiGraphicsPipeline::TargetBlend blend;
  blend.enable = true;
  blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
  blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
  blend.srcAlpha = QRhiGraphicsPipeline::One;
  blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
  m_bedTexturePipeline->setTargetBlends({blend});
  if (!m_bedTexturePipeline->create()) {
    m_bedTexturePipeline.reset();
    m_bedTextureSrb.reset();
    return false;
  }
  return true;
}

bool RhiViewportRenderer::uploadBedTexture(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;

  // 1. (Re)load the source image when the pending path changed. Mirrors
  // upstream update_logo_texture_filename: only .png/.svg are considered;
  // anything else (or a missing file) clears the texture.
  if (m_bedTextureDirty) {
    m_bedTextureDirty = false;
    if (m_pendingBedTexturePath != m_bedTexturePath) {
      m_bedTexturePath = m_pendingBedTexturePath;
      QImage image;
      const bool isSvg = m_bedTexturePath.endsWith(QStringLiteral(".svg"), Qt::CaseInsensitive);
      const bool isPng = m_bedTexturePath.endsWith(QStringLiteral(".png"), Qt::CaseInsensitive);
      if (isSvg) {
        QSvgRenderer svg(m_bedTexturePath);
        if (svg.isValid()) {
          QSize sz = svg.defaultSize();
          if (sz.isEmpty())
            sz = QSize(1024, 1024);
          // Upstream GLTexture::load_from_svg scales the raster so its
          // LONGEST side equals max_size_px (2048, PartPlate.cpp:824) -- an
          // unconditional up-or-down scale, NOT a cap. The port used to only
          // cap, leaving the K1 Max texture at its 300x300 viewBox = 1px/mm
          // over the whole plate (the blur report).
          const int kTexSize = 2048;
          const int longest = std::max(sz.width(), sz.height());
          if (longest > 0 && longest != kTexSize) {
            const float s = float(kTexSize) / float(longest);
            sz = QSize(qMax(1, int(sz.width() * s)),
                       qMax(1, int(sz.height() * s)));
          }
          QImage raster(sz, QImage::Format_RGBA8888);
          raster.fill(Qt::transparent);
          QPainter painter(&raster);
          svg.render(&painter);
          painter.end();
          image = raster;
        }
      } else if (isPng) {
        image = QImage(m_bedTexturePath);
        if (!image.isNull())
          image = image.convertToFormat(QImage::Format_RGBA8888);
      }
      if (image.isNull()) {
        if (!m_bedTexturePath.isEmpty())
          qWarning("[RHI] bed texture load failed: %s", qPrintable(m_bedTexturePath));
        m_bedTextureImage = QImage();
      } else {
        m_bedTextureImage = image;
      }
      // GPU state is rebuilt from scratch on any path change (SRB references
      // the texture object, so the pipeline must be recreated too).
      m_bedTexture.reset();
      m_bedTextureSampler.reset();
      m_bedTextureSrb.reset();
      m_bedTexturePipeline.reset();
    }
  }

  if (m_bedTextureImage.isNull())
    return true;  // nothing to draw — the channel settles

  // 2. Create + upload the GPU texture.
  if (!m_bedTexture) {
    // Upstream loads the bed/logo SVG with use_mipmaps=true
    // (PartPlate.cpp:825) -- minified hard at glancing angles otherwise.
    m_bedTexture.reset(rhi()->newTexture(
        QRhiTexture::RGBA8, m_bedTextureImage.size(),
        1, QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips));
    if (!m_bedTexture->create()) {
      qWarning("[BEDTEX] texture create failed");
      m_bedTexture.reset();
      return false;  // keeps the channel pending; the next frame retries
    }
    m_bedTextureSampler.reset(rhi()->newSampler(
        QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Linear,
        QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
    if (!m_bedTextureSampler->create()) {
      qWarning("[BEDTEX] sampler create failed");
      m_bedTextureSampler.reset();
      m_bedTexture.reset();
      return false;
    }
    updates->uploadTexture(m_bedTexture.get(), m_bedTextureImage);
    updates->generateMips(m_bedTexture.get());
  }

  // 3. Re-anchor the bed quads on the plate grid. Batch 4B: ONE batched
  // vertex buffer covers EVERY plate (upstream PartPlate::render draws each
  // plate's logo texture; the shared printer texture never varies per
  // plate). The quad uses the same scene mapping as buildSceneVertices,
  // lifted to the bed-model top surface + 0.1 (PREVIEW-BEDTEX hover fix).
  // S2: rebuilt on every dispatched call (6 verts per plate) — the channel
  // bit is the only "needs work" state.
  struct BedTextureVertex { float x, y, z, u, v; };
  const int plateCount = m_prepareScene.plateCount() > 0 ? m_prepareScene.plateCount() : 1;
  QVector<float> plateOffsetXs(plateCount);
  QVector<float> plateOffsetZs(plateCount);
  for (int p = 0; p < plateCount; ++p)
    PrepareSceneData::plateGridOffset(p, plateCount,
                                      m_prepareScene.bedWidth(),
                                      m_prepareScene.bedDepth(),
                                      plateOffsetXs[p], plateOffsetZs[p]);
  // PREVIEW-BEDTEX: the hover height rides the loaded bed-model top surface
  // (+0.1mm) instead of a fixed offset -- vendor bed STLs put their print
  // face up to ~0.3 above the ground plane, which used to bury the quad.
  const float hoverY = m_bedModelTopY + 0.1f;
  const QVector<OWzx::BedSurfaceLayout::TexturedVertex> quads =
      OWzx::BedSurfaceLayout::plateQuadVertices(
          plateOffsetXs, plateOffsetZs,
          m_prepareScene.bedWidth(), m_prepareScene.bedDepth(),
          m_prepareScene.bedOriginX(), m_prepareScene.bedOriginY(),
          hoverY);
  const quint32 bytes = quint32(quads.size() * int(sizeof(BedTextureVertex)));
  static_assert(sizeof(BedTextureVertex) == sizeof(OWzx::BedSurfaceLayout::TexturedVertex),
                "bed texture vertex layouts must stay binary compatible");
  if (!ensureBuffer(m_bedTextureVertexBuffer, bytes, m_bedTextureVertexBytes, QRhiBuffer::VertexBuffer)
      || !m_bedTextureVertexBuffer || bytes == 0) {
    m_bedTextureVertexCount = 0;
    return false;
  }
  updates->uploadStaticBuffer(m_bedTextureVertexBuffer.get(), 0, bytes, quads.constData());
  m_bedTextureVertexCount = quint32(quads.size());
  if (rhiPreviewPerfEnabled())
    fprintf(stderr, "[RHI-PERF] bed quad rebuilt verts=%u hoverY=%.3f plates=%d\n",
            m_bedTextureVertexCount, hoverY, plateCount);
  return true;
}

void RhiViewportRenderer::renderBedTexture(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || !m_prepareScene.showBed())
    return;
  // PREVIEW-BEDTEX fix: the pipeline is CREATED here (ensure below) — the
  // old gate required m_bedTexturePipeline to already exist before calling
  // its own factory, a textbook deadlock: buffer+verts sat ready, the SKIP
  // branch returned on pipeline==null, and ensureBedTexturePipeline was
  // unreachable. Vertex/pipeline gates now follow the factory call.
  if (!m_bedTextureVertexBuffer || m_bedTextureVertexCount == 0)
    return;
  if (!ensureBedTexturePipeline())
    return;
  setPipeline(cb, m_bedTexturePipeline.get(), m_bedTextureSrb.get());
  const QRhiCommandBuffer::VertexInput binding(m_bedTextureVertexBuffer.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_bedTextureVertexCount);
  // Restore the shared camera-only SRB for the draws that follow.
  setSrb(cb, m_srb.get());
}

// ── PLATEICONS-GL: bed icon atlas upload (mirrors uploadBedTexture) ─────────
// Q2: gated by the two pending latches pulled in synchronize(); the atlas
// pixel transfer decision is delegated to the pure seam
// PrepareSceneData::plateIconAtlasUploadDecision (unit-locked: one cacheKey
// = one upload), so a quad-only hover swap re-uploads neither the atlas
// QImage copy nor the ~16.7MB texture.
quint32 RhiViewportRenderer::uploadPlateIcons(QRhiResourceUpdateBatch *updates)
{
  quint32 handled = 0;
  if (updates == nullptr || rhi() == nullptr)
    return handled;

  // S2: each half settles its own registry bit. A GPU-object creation
  // failure leaves the half pending (bit armed, staged payload kept) so the
  // next frame retries instead of silently dropping the handoff.
  if (m_plateIconAtlasUploadPending) {
    if (!m_plateIconAtlasPending.isNull()) {
      const PrepareSceneData::PlateIconAtlasUpload decision =
          PrepareSceneData::plateIconAtlasUploadDecision(
              m_plateIconAtlasCacheKey, m_plateIconAtlasUploadedKey,
              m_plateIconTexture != nullptr,
              m_plateIconTexture ? m_plateIconTexture->pixelSize() : QSize(),
              m_plateIconAtlasPending.size());
      bool ready = true;
      if (decision.recreateTexture) {
        // MipMapped: the icon quads minify hard while the camera orbits, and
        // bed_texture.frag's manual anisotropic sampling (textureLod) falls
        // back to level 0 on a mipless texture — the high-contrast white
        // tiles then crawl/strobe. Upstream renders the icons from GLTexture
        // svg loads built with use_mipmaps=true.
        m_plateIconTexture.reset(rhi()->newTexture(
            QRhiTexture::RGBA8, m_plateIconAtlasPending.size(),
            1, QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips));
        if (!m_plateIconTexture->create()) {
          m_plateIconTexture.reset();
          // Texture loss invalidates the resident pixels too.
          m_plateIconAtlasUploadedKey = 0;
          ready = false;
        } else {
          m_plateIconSampler.reset(rhi()->newSampler(
              QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Linear,
              QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
          if (!m_plateIconSampler->create()) {
            m_plateIconSampler.reset();
            m_plateIconTexture.reset();
            m_plateIconAtlasUploadedKey = 0;
            ready = false;
          } else {
            m_plateIconSrb.reset();
            m_plateIconPipeline.reset();
          }
        }
      }
      if (ready) {
        if (m_plateIconTexture && decision.uploadPixels) {
          updates->uploadTexture(m_plateIconTexture.get(), m_plateIconAtlasPending);
          // Rebuild the chain for every freshly resident atlas so the
          // anisotropic icon sampling has real LODs to walk.
          updates->generateMips(m_plateIconTexture.get());
          m_plateIconAtlasUploadedKey = m_plateIconAtlasCacheKey;
        }
        m_plateIconAtlasUploadPending = false;
        m_plateIconAtlasPending = QImage();
        handled |= PrepareSceneData::DirtyPlateIconAtlas;
      }
    } else {
      // Staged image already dropped (release path): settle the latch.
      m_plateIconAtlasUploadPending = false;
      handled |= PrepareSceneData::DirtyPlateIconAtlas;
    }
  }

  if (m_plateIconQuadUploadPending) {
    if (!m_plateIconQuadBytesSync.isEmpty()) {
      const quint32 bytes = quint32(m_plateIconQuadBytesSync.size());
      // Dynamic buffer + full-buffer immediate update: uploadStaticBuffer
      // records the source pointer into a batch that executes at submit, which
      // kept racing the GUI-side rebuild of the shared payload. The dynamic
      // update path memcpy's synchronously under the batch umbrella instead.
      if (!m_plateIconVertexBuffer
          || m_plateIconVertexByteCount != bytes) {
        m_plateIconVertexBuffer.reset(
            rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, bytes));
        if (!m_plateIconVertexBuffer || !m_plateIconVertexBuffer->create()) {
          m_plateIconVertexBuffer.reset();
          m_plateIconVertexByteCount = 0;
          m_plateIconVertexCount = 0;
          return handled;  // quad half stays pending for the next frame
        }
        m_plateIconVertexByteCount = bytes;
      }
      // updateDynamicBuffer copies the payload into QRhi's internal storage at
      // the next frame start; m_plateIconQuadBytesSync is a renderer-owned
      // member that stays valid until the next synchronize, which satisfies the
      // lifetime contract.
      updates->updateDynamicBuffer(m_plateIconVertexBuffer.get(), 0, bytes,
                                   m_plateIconQuadBytesSync.constData());
      m_plateIconVertexCount = bytes / quint32(sizeof(float) * 5);
    } else {
      m_plateIconVertexCount = 0;
    }
    m_plateIconQuadUploadPending = false;
    handled |= PrepareSceneData::DirtyPlateIconQuads;
  }
  return handled;
}

bool RhiViewportRenderer::ensurePlateIconPipeline()
{
  if (m_plateIconPipeline)
    return true;
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr)
    return false;
  if (!m_plateIconTexture || !m_plateIconSampler || !m_cameraUniformBuffer)
    return false;

  if (!m_plateIconSrb) {
    m_plateIconSrb.reset(rhi()->newShaderResourceBindings());
    m_plateIconSrb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage, m_cameraUniformBuffer.get()),
        QRhiShaderResourceBinding::sampledTexture(
            1, QRhiShaderResourceBinding::FragmentStage,
            m_plateIconTexture.get(), m_plateIconSampler.get()),
    });
    if (!m_plateIconSrb->create())
      return false;
  }

  const QShader vertexShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/bed_texture.vert.qsb"));
  const QShader fragmentShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/bed_texture.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
    return false;

  // Same 5-float layout as the bed quad: pos.xyz + uv.xy.
  struct BedTextureVertex { float x, y, z, u, v; };
  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({QRhiVertexInputBinding(sizeof(BedTextureVertex))});
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, 0),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float2, 3 * sizeof(float)),
  });

  m_plateIconPipeline.reset(rhi()->newGraphicsPipeline());
  m_plateIconPipeline->setSampleCount(renderTarget()->sampleCount());
  m_plateIconPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
  m_plateIconPipeline->setShaderStages({
      QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
      QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
  });
  m_plateIconPipeline->setShaderResourceBindings(m_plateIconSrb.get());
  m_plateIconPipeline->setVertexInputLayout(inputLayout);
  m_plateIconPipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
  // Depth test OFF (2026-10-28 user ruling): the overlay band lives outside
  // the bed, but at grazing angles the vendor frame's far wall/screws
  // (K1 Max) still depth-occluded the name text's lower half. Upstream
  // keeps the test on (PartPlate.cpp:1146-1149) but its flat Creality beds
  // never expose the difference; nothing printable can sit in front of the
  // out-of-bed band, so drawing it HUD-style over the solid is safe.
  m_plateIconPipeline->setDepthTest(false);
  m_plateIconPipeline->setDepthWrite(false);
  QRhiGraphicsPipeline::TargetBlend blend;
  blend.enable = true;
  blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
  blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
  blend.srcAlpha = QRhiGraphicsPipeline::One;
  blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
  m_plateIconPipeline->setTargetBlends({blend});
  if (!m_plateIconPipeline->create()) {
    m_plateIconPipeline.reset();
    m_plateIconSrb.reset();
    return false;
  }
  return true;
}

void RhiViewportRenderer::renderPlateIcons(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || m_plateIconVertexCount == 0)
    return;
  if (!ensurePlateIconPipeline())
    return;
  setPipeline(cb, m_plateIconPipeline.get(), m_plateIconSrb.get());
  const QRhiCommandBuffer::VertexInput binding(m_plateIconVertexBuffer.get(), 0);
  cb->setVertexInput(0, 1, &binding);
  cb->draw(m_plateIconVertexCount);
  // Restore the shared camera-only SRB for the draws that follow.
  setSrb(cb, m_srb.get());
}

// ── v5.15 (MODELLIT): two-light gouraud pipeline for model meshes ──────────
// Upstream contract: resources/shaders/140/gouraud.vs — ambient 0.3, top
// light (dir -0.457,0.457,0.762 / diffuse 0.8 / specular 0.125 / shininess
// 20) + front light (dir 0.699,0.140,0.699 / diffuse 0.3), evaluated in eye
// space. Shares m_srb (camera UBO); reads the per-face normal buffer at
// vertex-input binding 1 alongside the shared position/color buffer.
// ── v5.16 (BEDMODEL): printer frame STL (upstream Bed3D::render_model) ─────
// ── v5.16 (MODELLIT): two-light gouraud pipeline for model meshes ──────────
// Upstream contract: resources/shaders/140/gouraud.vs — ambient 0.3, top
// light (dir -0.457,0.457,0.762 / diffuse 0.8 / specular 0.125 / shininess
// 20) + front light (dir 0.699,0.140,0.699 / diffuse 0.3), evaluated in eye
// space. Shares m_srb (camera UBO); reads the per-face normal buffer at
// vertex-input binding 1 alongside the shared position/color buffer.
// ── v5.16 (BEDMODEL) + Batch 4B: printer frame STL, cached multi-plate ─────
// The STL byte stream is PARSED ONCE per generation into
// m_bedModelBasePositions; the GPU buffers hold EVERY plate's re-centered
// copy (BedSurfaceLayout::bakeBedModelForPlates). The bake is gated by the
// layout content key (bedModelBakeKey): a plate SWITCH keeps the key
// identical, so switching plates neither re-parses the stream nor re-uploads
// the mesh (upstream keeps one Bed3D per PartPlate for the same effect).
bool RhiViewportRenderer::uploadBedModelMesh(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  // Empty stream: nothing to draw — settle the channel (a later STL change
  // re-arms it through the bed-model generation mirror).
  if (!m_bedModelUploaded && m_bedModelMeshBytes.isEmpty())
    return true;

  // 1. Parse the stream into the base (unoffset) position array ONCE per
  // generation: [uint32 vertexCount][float x,y,z] * count.
  if (m_bedModelBaseGeneration != m_bedModelGeneration) {
    m_bedModelBasePositions.clear();
    if (m_bedModelMeshBytes.size() >= 4) {
      quint32 count = 0;
      std::memcpy(&count, m_bedModelMeshBytes.constData(), 4);
      const qint64 needed = 4 + qint64(count) * 12;
      if (count > 0 && m_bedModelMeshBytes.size() >= needed) {
        m_bedModelBasePositions.resize(int(count) * 3);
        const float *src = reinterpret_cast<const float *>(
            m_bedModelMeshBytes.constData() + 4);
        std::memcpy(m_bedModelBasePositions.data(), src,
                    size_t(count) * 3 * sizeof(float));
      }
    }
    m_bedModelBaseGeneration = m_bedModelGeneration;
    // PREVIEW-BEDTEX: the model's top surface (base frame, before the
    // -0.44 sit offset) so the branded texture quad sits just ABOVE it.
    m_bedModelTopY = 0.f;
    for (int i = 1; i < m_bedModelBasePositions.size(); i += 3) {
      if (m_bedModelBasePositions.at(i) > m_bedModelTopY)
        m_bedModelTopY = m_bedModelBasePositions.at(i);
    }
  }
  if (m_bedModelBasePositions.isEmpty()) {
    m_bedModelVertexCount = 0;
    m_bedModelUploaded = true;
    return true;
  }

  // 2. Bake (or reuse) the all-plates GPU batch, gated by the layout key.
  const int plateCount = m_prepareScene.plateCount() > 0 ? m_prepareScene.plateCount() : 1;
  QVector<float> plateOffsetXs(plateCount);
  QVector<float> plateOffsetZs(plateCount);
  for (int p = 0; p < plateCount; ++p)
    PrepareSceneData::plateGridOffset(p, plateCount,
                                      m_prepareScene.bedWidth(),
                                      m_prepareScene.bedDepth(),
                                      plateOffsetXs[p], plateOffsetZs[p]);
  const quint64 incomingKey = OWzx::BedSurfaceLayout::bedModelBakeKey(
      m_bedModelGeneration, plateCount,
      m_prepareScene.bedWidth(), m_prepareScene.bedDepth(),
      m_prepareScene.bedOriginX(), m_prepareScene.bedOriginY());
  if (OWzx::BedSurfaceLayout::shouldRebakeBedModel(m_bedModelBakeKey, incomingKey)) {
    const OWzx::BedSurfaceLayout::BakedBedModel baked =
        OWzx::BedSurfaceLayout::bakeBedModelForPlates(
            m_bedModelBasePositions, plateCount,
            m_prepareScene.bedWidth(), m_prepareScene.bedDepth(),
            m_prepareScene.bedOriginX(), m_prepareScene.bedOriginY(),
            plateOffsetXs, plateOffsetZs);
    if (baked.isEmpty()) {
      m_bedModelVertexCount = 0;
      m_bedModelUploaded = true;
      return true;
    }
    const quint32 bytes = quint32(baked.vertices.size() * int(sizeof(float)));
    if (!ensureBuffer(m_bedModelVertexBuffer, bytes, m_bedModelVertexBytes,
                      QRhiBuffer::VertexBuffer))
      return false;  // keeps the channel pending; the next frame retries
    if (m_bedModelVertexBuffer && bytes > 0)
      updates->uploadStaticBuffer(m_bedModelVertexBuffer.get(), 0, bytes,
                                  baked.vertices.constData());
    const quint32 normalBytes = quint32(baked.normals.size() * int(sizeof(float)));
    if (ensureBuffer(m_bedModelNormalBuffer, normalBytes, m_bedModelNormalBytes,
                     QRhiBuffer::VertexBuffer)
        && m_bedModelNormalBuffer && normalBytes > 0)
      updates->uploadStaticBuffer(m_bedModelNormalBuffer.get(), 0, normalBytes,
                                  baked.normals.constData());
    m_bedModelPlateFirstVertex = baked.plateFirstVertex;
    m_bedModelPlateVertexCount = baked.plateVertexCount;
    m_bedModelVertexCount = quint32(baked.totalVertexCount());
    m_bedModelBakeKey = incomingKey;
  }
  m_bedModelUploaded = true;
  return true;
}

void RhiViewportRenderer::renderBedModel(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || !m_bedModelVertexBuffer || m_bedModelVertexCount == 0)
    return;
  if (!m_modelLitEnabled || !ensureModelLitPipeline() || !m_bedModelNormalBuffer)
    return;
  const QRhiCommandBuffer::VertexInput bindings[2] = {
      QRhiCommandBuffer::VertexInput(m_bedModelVertexBuffer.get(), 0),
      QRhiCommandBuffer::VertexInput(m_bedModelNormalBuffer.get(), 0),
  };

  // Batch 4B: per-plate draw ranges. The ACTIVE plate keeps the hotbed
  // mixTarget=1 UBO variant (upstream draws the frame with the hotbed
  // shader, 3DBed.cpp:722); frames on OTHER plates bind the ungated
  // print-volume variant (m_axesLitSrb, type = -1) -- the current plate's
  // volume would white-wash frames sitting across the grid.
  const int plateCount = m_bedModelPlateFirstVertex.size();
  if (plateCount <= 0) {
    setPipeline(cb, m_modelLitPipeline.get(), m_bedLitSrb.get());
    cb->setVertexInput(0, 2, bindings);
    cb->draw(m_bedModelVertexCount);
    setSrb(cb, m_srb.get());
    return;
  }
  for (int p = 0; p < plateCount; ++p) {
    const int vertexCount = m_bedModelPlateVertexCount.at(p);
    if (vertexCount <= 0)
      continue;
    QRhiShaderResourceBindings *srb = m_bedLitSrb.get();
    if (p != m_prepareScene.currentPlateIndex() && m_axesLitSrb)
      srb = m_axesLitSrb.get();
    setPipeline(cb, m_modelLitPipeline.get(), srb);
    cb->setVertexInput(0, 2, bindings);
    cb->draw(quint32(vertexCount), 1, quint32(m_bedModelPlateFirstVertex.at(p)));
  }
  setSrb(cb, m_srb.get());
}
void RhiViewportRenderer::renderAxes(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || !m_prepareScene.showBed())
    return;
  if (m_bedAxesVertexBuffer == nullptr || m_bedAxesVertexCount == 0)
    return;
  if (m_bedAxesNormalBuffer == nullptr)
    return;
  if (!m_modelLitEnabled || !ensureModelLitPipeline()) {
    // Fallback: flat unlit arrows keep the orientation cue visible.
    if (m_fillPipeline == nullptr)
      return;
    setPipeline(cb, m_fillPipeline.get());
    const QRhiCommandBuffer::VertexInput binding(m_bedAxesVertexBuffer.get(), 0);
    cb->setVertexInput(0, 1, &binding);
    cb->draw(m_bedAxesVertexCount);
    return;
  }
  setPipeline(cb, m_modelLitPipeline.get(),
              m_axesLitSrb ? m_axesLitSrb.get() : m_srb.get());
  const QRhiCommandBuffer::VertexInput bindings[2] = {
      QRhiCommandBuffer::VertexInput(m_bedAxesVertexBuffer.get(), 0),
      QRhiCommandBuffer::VertexInput(m_bedAxesNormalBuffer.get(), 0),
  };
  cb->setVertexInput(0, 2, bindings);
  // SHADER-PORT v6: upstream draws the axes with gouraud_light, which has no
  // print-volume test (the ungated volume encoding is type = -1,
  // 3DScene.cpp:260) -- bind the variant UBO so the arrows at GROUND_Z
  // (-0.04, below the zMin=0 bed plane) are not darkened by the model
  // volumes' outside mix. Falls back to the shared UBO if unavailable.
  cb->draw(m_bedAxesVertexCount);
  // Restore the shared camera UBO: setShaderResources bindings persist across
  // setGraphicsPipeline, and the next draws (model body in the View3D branch;
  // ghost shells / preview segments / tool marker in the preview branch) bind
  // no SRB of their own -- they must not inherit printVolumeType=-1.
  setSrb(cb, m_srb.get());
}

// P15.5 (SINK): sinking-contour bands (upstream GLVolume::SinkingContours,
// 3DScene.cpp:108-161). Ranges whose object is hovered/displaced draw with
// the depth-test-off pipeline — the GL_ALWAYS branch of
// GLVolumeCollection::render (3DScene.cpp:1018-1034) — the rest depth-test
// normally (:936-947).
void RhiViewportRenderer::renderSinkingContours(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || m_sinkingContourBuffer == nullptr
      || m_sinkingContourVertexCount == 0)
    return;
  const QList<PrepareSceneData::SinkingContourRange> &ranges =
      m_prepareScene.sinkingContourRanges();
  if (ranges.isEmpty())
    return;
  const int hovered = m_prepareScene.hoveredSourceObjectIndex();

  auto drawRange = [this, cb](QRhiGraphicsPipeline *pipeline, QRhiBuffer *buffer,
                              quint32 firstVertex, quint32 vertexCount) {
    setPipeline(cb, pipeline);
    const QRhiCommandBuffer::VertexInput binding(buffer, 0);
    cb->setVertexInput(0, 1, &binding);
    cb->draw(vertexCount, 1, firstVertex, 0);
  };

  for (const PrepareSceneData::SinkingContourRange &range : ranges) {
    if (range.vertexCount <= 0)
      continue;
    if (range.sourceObjectIndex == hovered && m_sinkingAlwaysPipeline) {
      drawRange(m_sinkingAlwaysPipeline.get(), m_sinkingContourBuffer.get(),
                quint32(range.firstVertex), quint32(range.vertexCount));
    } else if (m_fillPipeline) {
      drawRange(m_fillPipeline.get(), m_sinkingContourBuffer.get(),
                quint32(range.firstVertex), quint32(range.vertexCount));
    }
  }
}

void RhiViewportRenderer::releaseBedTypeParts()
{
  qDeleteAll(m_bedTypePartGpu);
  m_bedTypePartGpu.clear();
}

bool RhiViewportRenderer::prepareBedTypeParts(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr || renderTarget() == nullptr)
    return false;
  if (m_bedTypeImagesDir.isEmpty() || m_bedTypeIndex <= 0
      || m_bedTypeIndex >= int(sizeof(kBedTypeParts) / sizeof(kBedTypeParts[0])))
    return true;  // nothing configurable — settle

  const BedTypePartDef *parts[4] = {nullptr, nullptr, nullptr, nullptr};
  int partCount = 0;
  for (const BedTypePartDef &def : kBedTypeParts[m_bedTypeIndex]) {
    if (def.file == nullptr || def.w <= 0.f)
      continue;
    parts[partCount++] = &def;
  }
  if (m_bedCaliActive)
    parts[partCount++] = &kCaliPart;
  if (partCount == 0)
    return true;  // settle

  // Plate origin in scene coords; upstream part rects are measured from the
  // plate's lower-left corner (y grows up), the bed quad maps depth growing
  // downward from the origin, so a part row y maps to depth (bedDepth - y).
  const float plateLeft = m_prepareScene.bedOriginX() + m_bedTypePlateOffsetX;
  const float plateDepth = m_prepareScene.bedDepth();
  const float plateTopMm = m_prepareScene.bedOriginY() + m_bedTypePlateOffsetZ;

  for (int i = 0; i < partCount; ++i) {
    const BedTypePartDef &def = *parts[i];
    const QString path = m_bedTypeImagesDir + QLatin1Char('/') + QLatin1String(def.file);
    BedTypePartGpu *gpu = m_bedTypePartGpu.value(path, nullptr);
    if (gpu == nullptr) {
      // Lazily rasterize the SVG (upstream GLTexture::load_from_svg_file,
      // 2048 cap) and create the texture + pipeline trio.
      QSvgRenderer svg(path);
      if (!svg.isValid())
        continue;
      QSize sz = svg.defaultSize();
      if (sz.isEmpty())
        sz = QSize(256, 256);
      const int kMaxTex = 2048;
      if (sz.width() > kMaxTex || sz.height() > kMaxTex) {
        const float scale = float(kMaxTex) / float(std::max(sz.width(), sz.height()));
        sz = QSize(int(sz.width() * scale), int(sz.height() * scale));
      }
      QImage image(sz, QImage::Format_RGBA8888);
      image.fill(Qt::transparent);
      QPainter painter(&image);
      svg.render(&painter);
      painter.end();

      gpu = new BedTypePartGpu;
      // MipMapped for the same reason as the plate icon atlas: these strips
      // minify at glancing angles and bed_texture.frag's textureLod-based
      // anisotropic sampling needs a real LOD chain.
      gpu->texture.reset(rhi()->newTexture(
          QRhiTexture::RGBA8, image.size(),
          1, QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips));
      gpu->sampler.reset(rhi()->newSampler(
          QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::Linear,
          QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
      if (!gpu->texture->create() || !gpu->sampler->create()) {
        delete gpu;
        continue;
      }
      gpu->srb.reset(rhi()->newShaderResourceBindings());
      gpu->srb->setBindings({
          QRhiShaderResourceBinding::uniformBuffer(
              0, QRhiShaderResourceBinding::VertexStage, m_cameraUniformBuffer.get()),
          QRhiShaderResourceBinding::sampledTexture(
              1, QRhiShaderResourceBinding::FragmentStage,
              gpu->texture.get(), gpu->sampler.get()),
      });
      if (!gpu->srb->create()) {
        delete gpu;
        continue;
      }
      QShader vs = loadShader(QStringLiteral(":/rhi_viewport/shaders/bed_texture.vert.qsb"));
      QShader fs = loadShader(QStringLiteral(":/rhi_viewport/shaders/bed_texture.frag.qsb"));
      if (!vs.isValid() || !fs.isValid()) {
        delete gpu;
        continue;
      }
      struct BedTextureVertex { float x, y, z, u, v; };
      QRhiVertexInputLayout inputLayout;
      inputLayout.setBindings({QRhiVertexInputBinding(sizeof(BedTextureVertex))});
      inputLayout.setAttributes({
          QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, 0),
          QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float2, 3 * sizeof(float)),
      });
      gpu->pipeline.reset(rhi()->newGraphicsPipeline());
      gpu->pipeline->setSampleCount(renderTarget()->sampleCount());
      gpu->pipeline->setTopology(QRhiGraphicsPipeline::Triangles);
      gpu->pipeline->setShaderStages({
          QRhiShaderStage(QRhiShaderStage::Vertex, vs),
          QRhiShaderStage(QRhiShaderStage::Fragment, fs),
      });
      gpu->pipeline->setShaderResourceBindings(gpu->srb.get());
      gpu->pipeline->setVertexInputLayout(inputLayout);
      gpu->pipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
      // SHADER-PORT v6: same depth semantics as the bed texture pipeline
      // (test on / write off, PartPlate.cpp:3504+778). The quads already sit
      // at GROUND_Z + 0.02 above the plate fill, so the enabled test passes.
      gpu->pipeline->setDepthTest(true);
      gpu->pipeline->setDepthWrite(false);
      QRhiGraphicsPipeline::TargetBlend blend;
      blend.enable = true;
      blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
      blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
      blend.srcAlpha = QRhiGraphicsPipeline::One;
      blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
      gpu->pipeline->setTargetBlends({blend});
      if (!gpu->pipeline->create()) {
        delete gpu;
        continue;
      }
      updates->uploadTexture(gpu->texture.get(), image);
      updates->generateMips(gpu->texture.get());
      m_bedTypePartGpu.insert(path, gpu);
    }

    if (gpu->vertexCount == 0) {
      // Quad for this part (y = GROUND_Z + 0.1, lifted from the upstream
      // 0.02 with the bed texture quad — same z-fight margin fix).
      struct BedTextureVertex { float x, y, z, u, v; };
      const float leftX = plateLeft + def.x;
      const float rightX = leftX + def.w;
      const float topZ = plateTopMm + (plateDepth - def.y - def.h);
      const float bottomZ = plateTopMm + (plateDepth - def.y);
      QVector<BedTextureVertex> quad;
      quad.reserve(6);
      const auto append = [&quad](float x, float z, float u, float v) {
        quad.append(BedTextureVertex{x, 0.1f, z, u, v});
      };
      append(leftX, topZ, 0.f, 0.f);
      append(rightX, topZ, 1.f, 0.f);
      append(rightX, bottomZ, 1.f, 1.f);
      append(leftX, topZ, 0.f, 0.f);
      append(rightX, bottomZ, 1.f, 1.f);
      append(leftX, bottomZ, 0.f, 1.f);
      const quint32 bytes = quint32(quad.size() * int(sizeof(BedTextureVertex)));
      if (ensureBuffer(gpu->vertexBuffer, bytes, gpu->vertexBytes, QRhiBuffer::VertexBuffer)
          && gpu->vertexBuffer && bytes > 0) {
        updates->uploadStaticBuffer(gpu->vertexBuffer.get(), 0, bytes, quad.constData());
        gpu->vertexCount = quint32(quad.size());
      }
    }
  }
  return true;
}

void RhiViewportRenderer::renderBedTypeParts(QRhiCommandBuffer *cb)
{
  if (cb == nullptr || !m_bedTypeActive)
    return;
  for (auto it = m_bedTypePartGpu.cbegin(); it != m_bedTypePartGpu.cend(); ++it) {
    BedTypePartGpu *gpu = it.value();
    if (gpu == nullptr || gpu->vertexCount == 0 || !gpu->pipeline)
      continue;
    setPipeline(cb, gpu->pipeline.get(), gpu->srb.get());
    const QRhiCommandBuffer::VertexInput binding(gpu->vertexBuffer.get(), 0);
    cb->setVertexInput(0, 1, &binding);
    cb->draw(gpu->vertexCount);
  }
  setSrb(cb, m_srb.get());
}


bool RhiViewportRenderer::uploadBedBuffers(QRhiResourceUpdateBatch *updates, quint32 dirtyFlags)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;

  const bool uploadScene =
      (dirtyFlags & (PrepareSceneData::DirtyBed
                     | PrepareSceneData::DirtyPlate
                     | PrepareSceneData::DirtyGpu)) != 0;
  // P15.5 (SINK): the contour bands follow the model mesh, not the bed.
  const QList<PrepareSceneData::ModelVertex> &sinkingSource =
      m_prepareScene.sinkingContourVertices();
  const bool uploadSinking = !m_sinkingContourBufferUploaded
      || ((dirtyFlags & (PrepareSceneData::DirtyMesh
                         | PrepareSceneData::DirtyGpu)) != 0
          && (m_sinkingContourVertexCount > 0 || !sinkingSource.isEmpty()));
  if (!uploadScene && !uploadSinking)
    return true;

  // Fast path: when only sinking contours changed (e.g. model transform drag),
  // update ONLY the sinking contour buffer instead of rebuilding the entire
  // bed fill, grid strips, limit lines, and axes normals every frame.
  if (!uploadScene) {
    QVector<Vertex> sinkingVertices;
    sinkingVertices.reserve(sinkingSource.size());
    for (const PrepareSceneData::ModelVertex &v : sinkingSource)
      sinkingVertices.append(Vertex{v.x, v.y, v.z, v.r, v.g, v.b, v.a});
    const quint32 sinkingBytes = quint32(sinkingVertices.size() * int(sizeof(Vertex)));
    if (!ensureBuffer(m_sinkingContourBuffer, sinkingBytes,
                      m_sinkingContourBufferBytes, QRhiBuffer::VertexBuffer))
      return false;
    m_sinkingContourVertexCount = quint32(sinkingVertices.size());
    if (m_sinkingContourBuffer && sinkingBytes > 0) {
      updates->uploadStaticBuffer(m_sinkingContourBuffer.get(), 0,
                                  sinkingBytes, sinkingVertices.constData());
    }
    m_sinkingContourBufferUploaded = true;
    return true;
  }

  // S2 (BEDTEX): the bed-texture quad re-anchors through the
  // DirtyBedTexture channel (kBedTextureFeedMask), not a side write here.

  const QVector<Vertex> fillVertices = buildSceneVertices(m_prepareScene.bedFillVertices());
  const QVector<Vertex> lineVertices = buildSceneVertices(m_prepareScene.bedLineVertices());
  // v5.16 (BEDBOTTOM): grid-only line set for below-horizon views.
  const QVector<Vertex> bottomLineVertices = buildSceneVertices(m_prepareScene.bedBottomLineVertices());
  // P15.8 (BOLDGRID) v2/v3: expand each BoldLine record into the six
  // BoldLineVertex corners the bold_line vertex shader expands to a
  // constant-width screen-space strip. Endpoints use the same bed->scene
  // mapping as buildSceneVertices (x, 0, y). Both the bolder set (100%
  // alpha) and the fine grid (60% alpha) take this transport so the grid
  // stops crawling while the camera orbits. `spacing` carries the set's own
  // grid pitch so the vertex shader can fade it out once the projected line
  // spacing undersamples the pixel grid (grazing-angle strobe).
  const auto expandStrips = [](const QList<PrepareSceneData::BoldLine> &source,
                               float spacingMm) {
    // With m_boldLinePipeline depthTest/depthWrite disabled, strips sit
    // directly on the y=0 bed plane with zero z-fighting and zero parallax
    // lift relative to model bottoms.
    const float stripY = 0.0f;
    QVector<BoldLineVertex> strips;
    strips.reserve(source.size() * 6);
    for (const PrepareSceneData::BoldLine &line : source) {
      const auto corner = [&](float end, float side) {
        return BoldLineVertex{line.x0, stripY, line.y0,
                              line.x1, stripY, line.y1,
                              end, side,
                              line.r, line.g, line.b, line.a,
                              spacingMm};
      };
      // Two triangles per line (no pipeline culling; winding is irrelevant).
      strips.append(corner(0.0f, -1.0f));
      strips.append(corner(0.0f, 1.0f));
      strips.append(corner(1.0f, 1.0f));
      strips.append(corner(0.0f, -1.0f));
      strips.append(corner(1.0f, 1.0f));
      strips.append(corner(1.0f, -1.0f));
    }
    return strips;
  };
  QVector<BoldLineVertex> boldVertices =
      expandStrips(m_prepareScene.bedBoldLines(), m_prepareScene.coarseGridSpacingMm());
  QVector<BoldLineVertex> fineStripVertices =
      expandStrips(m_prepareScene.bedFineLines(), m_prepareScene.fineGridSpacingMm());
  // BEDAUDIT v4: border/contour ride the same pipeline with a never-fade
  // spacing (the projected spacing can never undersample 1e6mm).
  fineStripVertices += expandStrips(m_prepareScene.bedEdgeLines(), 1.0e6f);
  // Per-extruder area contours: prepare-only (upstream draws extruder-only
  // areas on PartPlate; the preview bed has no such overlay).
  if (m_canvasType != RhiViewport::CanvasPreview)
    fineStripVertices += expandStrips(m_prepareScene.extruderAreaLines(), 1.0e6f);
  // The thumbnail pass renders through its own Vertex-layout line pipeline,
  // so it gets the fine grid as a plain 1px line list.
  QList<PrepareSceneData::Vertex> fineThumbSource;
  fineThumbSource.reserve(m_prepareScene.bedFineLines().size() * 2);
  for (const PrepareSceneData::BoldLine &line : m_prepareScene.bedFineLines()) {
    fineThumbSource.append(PrepareSceneData::Vertex{line.x0, line.y0, line.r, line.g, line.b, line.a});
    fineThumbSource.append(PrepareSceneData::Vertex{line.x1, line.y1, line.r, line.g, line.b, line.a});
  }
  const QVector<Vertex> fineThumbVertices = buildSceneVertices(fineThumbSource);
  // v5.16 (HTLIMIT): ModelVertex and Vertex share the 7-float layout; the
  // limit lines carry their height in y directly.
  const QList<PrepareSceneData::ModelVertex> &limitSource =
      m_prepareScene.bedLimitVertices();
  QVector<Vertex> limitVertices;
  limitVertices.reserve(limitSource.size());
  for (const PrepareSceneData::ModelVertex &v : limitSource)
    limitVertices.append(Vertex{v.x, v.y, v.z, v.r, v.g, v.b, v.a});
  // P15.5 (SINK) + P15.7 (AXES): ModelVertex triangle soup conversion.
  QVector<Vertex> sinkingVertices;
  sinkingVertices.reserve(sinkingSource.size());
  for (const PrepareSceneData::ModelVertex &v : sinkingSource)
    sinkingVertices.append(Vertex{v.x, v.y, v.z, v.r, v.g, v.b, v.a});
  const QList<PrepareSceneData::ModelVertex> &axesSource =
      m_prepareScene.bedAxesVertices();
  QVector<Vertex> axesVertices;
  axesVertices.reserve(axesSource.size());
  for (const PrepareSceneData::ModelVertex &v : axesSource)
    axesVertices.append(Vertex{v.x, v.y, v.z, v.r, v.g, v.b, v.a});
  const quint32 fillBytes = quint32(fillVertices.size() * int(sizeof(Vertex)));
  const quint32 lineBytes = quint32(lineVertices.size() * int(sizeof(Vertex)));
  const quint32 bottomLineBytes = quint32(bottomLineVertices.size() * int(sizeof(Vertex)));
  const quint32 boldBytes = quint32(boldVertices.size() * int(sizeof(BoldLineVertex)));
  const quint32 fineStripBytes = quint32(fineStripVertices.size() * int(sizeof(BoldLineVertex)));
  const quint32 fineThumbBytes = quint32(fineThumbVertices.size() * int(sizeof(Vertex)));
  const quint32 sinkingBytes = quint32(sinkingVertices.size() * int(sizeof(Vertex)));
  const quint32 axesBytes = quint32(axesVertices.size() * int(sizeof(Vertex)));
  const quint32 limitBytes = quint32(limitVertices.size() * int(sizeof(Vertex)));

  if (!ensureBuffer(m_bedFillBuffer, fillBytes, m_bedFillBufferBytes, QRhiBuffer::VertexBuffer)
      || !ensureBuffer(m_bedLineBuffer, lineBytes, m_bedLineBufferBytes, QRhiBuffer::VertexBuffer)
      || !ensureBuffer(m_bedBottomLineBuffer, bottomLineBytes, m_bedBottomLineBufferBytes, QRhiBuffer::VertexBuffer)
      || !ensureBuffer(m_bedBoldFillBuffer, boldBytes, m_bedBoldFillBufferBytes, QRhiBuffer::VertexBuffer)
      || !ensureBuffer(m_bedFineStripBuffer, fineStripBytes, m_bedFineStripBufferBytes, QRhiBuffer::VertexBuffer)
      || !ensureBuffer(m_thumbnailBedFineBuffer, fineThumbBytes, m_thumbnailBedFineBufferBytes, QRhiBuffer::VertexBuffer)
      || !ensureBuffer(m_sinkingContourBuffer, sinkingBytes, m_sinkingContourBufferBytes, QRhiBuffer::VertexBuffer)
      || !ensureBuffer(m_bedAxesVertexBuffer, axesBytes, m_bedAxesVertexBufferBytes, QRhiBuffer::VertexBuffer)
      || !ensureBuffer(m_bedLimitBuffer, limitBytes, m_bedLimitBufferBytes, QRhiBuffer::VertexBuffer))
    return false;

  m_bedFillVertexCount = quint32(fillVertices.size());
  m_bedLineVertexCount = quint32(lineVertices.size());
  m_bedBottomLineVertexCount = quint32(bottomLineVertices.size());
  m_bedBoldFillVertexCount = quint32(boldVertices.size());
  m_bedFineStripVertexCount = quint32(fineStripVertices.size());
  m_thumbnailBedFineVertexCount = quint32(fineThumbVertices.size());
  m_sinkingContourVertexCount = quint32(sinkingVertices.size());
  m_bedAxesVertexCount = quint32(axesVertices.size());
  m_bedLimitVertexCount = quint32(limitVertices.size());
  if (m_bedFillBuffer && fillBytes > 0) {
    updates->uploadStaticBuffer(m_bedFillBuffer.get(),
                                0,
                                fillBytes,
                                fillVertices.constData());
  }
  if (m_bedLineBuffer && lineBytes > 0) {
    updates->uploadStaticBuffer(m_bedLineBuffer.get(),
                                0,
                                lineBytes,
                                lineVertices.constData());
  }
  if (m_bedBottomLineBuffer && bottomLineBytes > 0) {
    updates->uploadStaticBuffer(m_bedBottomLineBuffer.get(),
                                0,
                                bottomLineBytes,
                                bottomLineVertices.constData());
  }
  if (m_bedBoldFillBuffer && boldBytes > 0) {
    updates->uploadStaticBuffer(m_bedBoldFillBuffer.get(),
                                0,
                                boldBytes,
                                boldVertices.constData());
  }
  if (m_bedFineStripBuffer && fineStripBytes > 0) {
    updates->uploadStaticBuffer(m_bedFineStripBuffer.get(),
                                0,
                                fineStripBytes,
                                fineStripVertices.constData());
  }
  if (m_thumbnailBedFineBuffer && fineThumbBytes > 0) {
    updates->uploadStaticBuffer(m_thumbnailBedFineBuffer.get(),
                                0,
                                fineThumbBytes,
                                fineThumbVertices.constData());
  }
  if (m_sinkingContourBuffer && sinkingBytes > 0) {
    updates->uploadStaticBuffer(m_sinkingContourBuffer.get(),
                                0,
                                sinkingBytes,
                                sinkingVertices.constData());
  }
  if (m_bedAxesVertexBuffer && axesBytes > 0) {
    updates->uploadStaticBuffer(m_bedAxesVertexBuffer.get(),
                                0,
                                axesBytes,
                                axesVertices.constData());
  }
  if (m_bedLimitBuffer && limitBytes > 0) {
    updates->uploadStaticBuffer(m_bedLimitBuffer.get(),
                                0,
                                limitBytes,
                                limitVertices.constData());
  }

  // P15.7 (AXES): parallel per-face normal array so the arrows can reuse
  // the lit pipeline (same layout as the model mesh buffers).
  if (axesBytes > 0) {
    QVector<float> axesNormals;
    axesNormals.reserve(axesVertices.size() * 3);
    const int triCount = axesVertices.size() / 3;
    for (int t = 0; t < triCount; ++t) {
      const Vertex &a = axesVertices[t * 3 + 0];
      const Vertex &b = axesVertices[t * 3 + 1];
      const Vertex &c = axesVertices[t * 3 + 2];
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
        axesNormals.append(nx);
        axesNormals.append(ny);
        axesNormals.append(nz);
      }
    }
    const quint32 normalBytes = quint32(axesNormals.size() * int(sizeof(float)));
    if (ensureBuffer(m_bedAxesNormalBuffer, normalBytes, m_bedAxesNormalBufferBytes,
                     QRhiBuffer::VertexBuffer)
        && m_bedAxesNormalBuffer && normalBytes > 0) {
      updates->uploadStaticBuffer(m_bedAxesNormalBuffer.get(), 0, normalBytes,
                                  axesNormals.constData());
    }
  } else {
    m_bedAxesNormalBuffer.reset();
    m_bedAxesNormalBufferBytes = 0;
  }

  m_bedBoldFillBufferUploaded = true;
  m_sinkingContourBufferUploaded = true;
  m_bedAxesBuffersUploaded = true;
  return uploadBedExcludeFillBuffer(updates);
}

bool RhiViewportRenderer::uploadBedExcludeFillBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  QVector<Vertex> excludeVertices = buildSceneVertices(m_prepareScene.bedExcludeFillVertices());
  const float liftY = std::max(0.015f, m_bedModelTopY + 0.12f);
  for (Vertex &v : excludeVertices)
    v.y = liftY;
  const quint32 excludeBytes = quint32(excludeVertices.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_bedExcludeFillBuffer, excludeBytes, m_bedExcludeFillBufferBytes,
                    QRhiBuffer::VertexBuffer))
    return false;
  m_bedExcludeFillVertexCount = quint32(excludeVertices.size());
  if (m_bedExcludeFillBuffer && excludeBytes > 0)
    updates->uploadStaticBuffer(m_bedExcludeFillBuffer.get(), 0, excludeBytes, excludeVertices.constData());
  return uploadImexZoneFillBuffer(updates);
}

// IDEX/IQEX parallel zone fills (multi-nozzle batch B): same translucent-fill
// transport as the exclude fills — lifted just above the bed, zero vertices
// unless a parallel mode is active.
bool RhiViewportRenderer::uploadImexZoneFillBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  QVector<Vertex> zoneVertices = buildSceneVertices(m_prepareScene.imexZoneFillVertices());
  const float liftY = std::max(0.02f, m_bedModelTopY + 0.14f);
  for (Vertex &v : zoneVertices)
    v.y = liftY;
  const quint32 zoneBytes = quint32(zoneVertices.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_imexZoneFillBuffer, zoneBytes, m_imexZoneFillBufferBytes,
                    QRhiBuffer::VertexBuffer))
    return false;
  m_imexZoneFillVertexCount = quint32(zoneVertices.size());
  if (m_imexZoneFillBuffer && zoneBytes > 0)
    updates->uploadStaticBuffer(m_imexZoneFillBuffer.get(), 0, zoneBytes, zoneVertices.constData());
  return uploadCollisionVolumeBuffers(updates);
}

// v2.5.3 collision volumes (B2): prism faces ride the translucent fill
// pipeline, the wireframe edges the translucent line pipeline — same Vertex
// transport as the exclude/IMEX fills, but the ModelVertex heights (real
// z_min..z_max mm) are carried verbatim: NO bed lift, the prisms stand on
// the plate like the upstream GLModel (PartPlate.cpp:2396 renders with the
// scene camera transform).
bool RhiViewportRenderer::uploadCollisionVolumeBuffers(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  const auto toScene = [](const PrepareSceneData::ModelVertex &v) {
    return Vertex{v.x, v.y, v.z, v.r, v.g, v.b, v.a};
  };
  const QList<PrepareSceneData::ModelVertex> &faceSource =
      m_prepareScene.collisionVolumeFaces();
  QVector<Vertex> faceVertices;
  faceVertices.reserve(faceSource.size());
  for (const PrepareSceneData::ModelVertex &v : faceSource)
    faceVertices.append(toScene(v));
  const QList<PrepareSceneData::ModelVertex> &edgeSource =
      m_prepareScene.collisionVolumeEdges();
  QVector<Vertex> edgeVertices;
  edgeVertices.reserve(edgeSource.size());
  for (const PrepareSceneData::ModelVertex &v : edgeSource)
    edgeVertices.append(toScene(v));

  const quint32 faceBytes = quint32(faceVertices.size() * int(sizeof(Vertex)));
  const quint32 edgeBytes = quint32(edgeVertices.size() * int(sizeof(Vertex)));
  if (!ensureBuffer(m_collisionVolumeFaceBuffer, faceBytes, m_collisionVolumeFaceBufferBytes,
                    QRhiBuffer::VertexBuffer)
      || !ensureBuffer(m_collisionVolumeEdgeBuffer, edgeBytes, m_collisionVolumeEdgeBufferBytes,
                       QRhiBuffer::VertexBuffer))
    return false;
  m_collisionVolumeFaceVertexCount = quint32(faceVertices.size());
  m_collisionVolumeEdgeVertexCount = quint32(edgeVertices.size());
  if (m_collisionVolumeFaceBuffer && faceBytes > 0)
    updates->uploadStaticBuffer(m_collisionVolumeFaceBuffer.get(), 0, faceBytes, faceVertices.constData());
  if (m_collisionVolumeEdgeBuffer && edgeBytes > 0)
    updates->uploadStaticBuffer(m_collisionVolumeEdgeBuffer.get(), 0, edgeBytes, edgeVertices.constData());
  return true;
}


QVector<RhiViewportRenderer::Vertex> RhiViewportRenderer::buildSceneVertices(const QList<PrepareSceneData::Vertex> &source) const
{
  QVector<Vertex> vertices;
  vertices.reserve(source.size());

  for (const PrepareSceneData::Vertex &sourceVertex : source) {
    vertices.append(Vertex{sourceVertex.x,
                           0.0f,
                           sourceVertex.y,
                           sourceVertex.r,
                           sourceVertex.g,
                           sourceVertex.b,
                           sourceVertex.a});
  }

  return vertices;
}


#include "RenderPasses.h"

namespace OWzx
{

class BedGridPass final : public IRenderPass
{
public:
  explicit BedGridPass(RhiViewportRenderer &renderer) : m_renderer(renderer) {}

  const char *name() const override { return "BedGridPass"; }

  quint32 prepare(RhiFrameContext &frame, QRhiResourceUpdateBatch *updates) override
  {
    quint32 handled = 0;
    const quint32 channels = frame.pendingChannels;
    if (frame.canvasType == RhiViewport::CanvasPreview) {
      if ((channels & PrepareSceneData::DirtyBedBuffers)
          && m_renderer.uploadBedBuffers(updates, frame.dirtyFlags)) {
        handled |= PrepareSceneData::DirtyBedBuffers;
      }
    } else {
      if (channels & (PrepareSceneData::DirtyPlateIconAtlas
                      | PrepareSceneData::DirtyPlateIconQuads)) {
        handled |= m_renderer.uploadPlateIcons(updates);
      }
    }
    // Upload bed model before bed texture so m_bedModelTopY is fresh when
    // re-anchoring the texture quad on the same frame.
    if ((channels & PrepareSceneData::DirtyBedModel)
        && m_renderer.uploadBedModelMesh(updates)) {
      handled |= PrepareSceneData::DirtyBedModel;
      m_renderer.uploadBedExcludeFillBuffer(updates);
    }
    if ((channels & PrepareSceneData::DirtyBedTexture)
        && m_renderer.uploadBedTexture(updates)) {
      handled |= PrepareSceneData::DirtyBedTexture;
    }
    if (channels & PrepareSceneData::DirtyBedTypeParts) {
      if (!m_renderer.m_bedTypeActive || m_renderer.prepareBedTypeParts(updates))
        handled |= PrepareSceneData::DirtyBedTypeParts;
    }
    return handled;
  }

  void render(RhiFrameContext &frame, QRhiCommandBuffer *cb) override
  {
    if (!frame.pipelinesReady)
      return;
    const bool isPreview = (frame.canvasType == RhiViewport::CanvasPreview);
    const bool hidePlate = !isPreview && frame.paintGizmoHidesPlate;
    const bool lookingDown = frame.lookingDown;

    if (m_renderer.m_prepareScene.showBed() && !hidePlate && lookingDown
        && m_renderer.m_bedFillBuffer && m_renderer.m_bedFillVertexCount > 0) {
      m_renderer.setPipeline(cb, m_renderer.m_fillPipeline.get());
      const QRhiCommandBuffer::VertexInput fillBinding(m_renderer.m_bedFillBuffer.get(), 0);
      cb->setVertexInput(0, 1, &fillBinding);
      cb->draw(m_renderer.m_bedFillVertexCount);
    }
    if (m_renderer.m_prepareScene.showBed() && !hidePlate && lookingDown
        && m_renderer.m_bedLineBuffer && m_renderer.m_bedLineVertexCount > 0
        && !m_renderer.m_boldLinePipeline) {
      m_renderer.setPipeline(cb, m_renderer.m_linePipeline.get());
      const QRhiCommandBuffer::VertexInput lineBinding(m_renderer.m_bedLineBuffer.get(), 0);
      cb->setVertexInput(0, 1, &lineBinding);
      cb->draw(m_renderer.m_bedLineVertexCount);
    }
    if (m_renderer.m_prepareScene.showBed() && !hidePlate && lookingDown
        && m_renderer.m_bedFineStripBuffer && m_renderer.m_bedFineStripVertexCount > 0
        && m_renderer.m_boldLinePipeline) {
      m_renderer.setPipeline(cb, m_renderer.m_boldLinePipeline.get(), m_renderer.m_boldLineSrb.get());
      const QRhiCommandBuffer::VertexInput fineBinding(m_renderer.m_bedFineStripBuffer.get(), 0);
      cb->setVertexInput(0, 1, &fineBinding);
      cb->draw(m_renderer.m_bedFineStripVertexCount);
    }
    if (m_renderer.m_prepareScene.showBed() && !hidePlate && lookingDown
        && m_renderer.m_bedBoldFillBuffer && m_renderer.m_bedBoldFillVertexCount > 0
        && m_renderer.m_boldLinePipeline) {
      m_renderer.setPipeline(cb, m_renderer.m_boldLinePipeline.get(), m_renderer.m_boldLineSrb.get());
      const QRhiCommandBuffer::VertexInput boldBinding(m_renderer.m_bedBoldFillBuffer.get(), 0);
      cb->setVertexInput(0, 1, &boldBinding);
      cb->draw(m_renderer.m_bedBoldFillVertexCount);
    }
    if (m_renderer.m_prepareScene.showBed() && !hidePlate && !lookingDown
        && m_renderer.m_bedBottomLineBuffer && m_renderer.m_bedBottomLineVertexCount > 0) {
      m_renderer.setPipeline(cb, m_renderer.m_translucentLinePipeline.get());
      const QRhiCommandBuffer::VertexInput bottomLineBinding(m_renderer.m_bedBottomLineBuffer.get(), 0);
      cb->setVertexInput(0, 1, &bottomLineBinding);
      cb->draw(m_renderer.m_bedBottomLineVertexCount);
    }
    if (!isPreview && m_renderer.m_prepareScene.showBed()
        && m_renderer.m_bedLimitBuffer && m_renderer.m_bedLimitVertexCount > 0) {
      m_renderer.setPipeline(cb, m_renderer.m_linePipeline.get());
      const QRhiCommandBuffer::VertexInput limitBinding(m_renderer.m_bedLimitBuffer.get(), 0);
      cb->setVertexInput(0, 1, &limitBinding);
      cb->draw(m_renderer.m_bedLimitVertexCount);
    }
    if (lookingDown)
      m_renderer.renderBedModel(cb);
    if (m_renderer.m_prepareScene.showBed() && !hidePlate && lookingDown) {
      if (m_renderer.m_bedTypeActive)
        m_renderer.renderBedTypeParts(cb);
      else
        m_renderer.renderBedTexture(cb);
    }
    if (m_renderer.m_prepareScene.showBed() && !hidePlate && lookingDown
        && m_renderer.m_bedExcludeFillBuffer && m_renderer.m_bedExcludeFillVertexCount > 0
        && m_renderer.m_translucentFillPipeline) {
      m_renderer.setPipeline(cb, m_renderer.m_translucentFillPipeline.get());
      const QRhiCommandBuffer::VertexInput exclBinding(m_renderer.m_bedExcludeFillBuffer.get(), 0);
      cb->setVertexInput(0, 1, &exclBinding);
      cb->draw(m_renderer.m_bedExcludeFillVertexCount);
    }
    // IDEX/IQEX parallel zones (multi-nozzle batch B): drawn after the exclude
    // fills at a slightly higher lift so copy/mirror/collision rects stay
    // legible over both the bed and the exclude overlay (upstream
    // render_imex_zones runs last in PartPlate::render, PartPlate.cpp:5380).
    if (m_renderer.m_prepareScene.showBed() && !hidePlate && lookingDown
        && m_renderer.m_imexZoneFillBuffer && m_renderer.m_imexZoneFillVertexCount > 0
        && m_renderer.m_translucentFillPipeline) {
      m_renderer.setPipeline(cb, m_renderer.m_translucentFillPipeline.get());
      const QRhiCommandBuffer::VertexInput zoneBinding(m_renderer.m_imexZoneFillBuffer.get(), 0);
      cb->setVertexInput(0, 1, &zoneBinding);
      cb->draw(m_renderer.m_imexZoneFillVertexCount);
    }
    // v2.5.3 collision volumes (B2): translucent prism faces, then the
    // wireframe edges on the translucent line pipeline. Drawn for both
    // camera postures (the prisms are real-height geometry — hiding them in
    // bottom views would hide exactly the toolhead hazards they mark;
    // upstream renders the preview with the scene camera, PartPlate.cpp:2396).
    if (m_renderer.m_prepareScene.showBed() && !hidePlate
        && m_renderer.m_collisionVolumeFaceBuffer && m_renderer.m_collisionVolumeFaceVertexCount > 0
        && m_renderer.m_translucentFillPipeline) {
      m_renderer.setPipeline(cb, m_renderer.m_translucentFillPipeline.get());
      const QRhiCommandBuffer::VertexInput collisionFaceBinding(m_renderer.m_collisionVolumeFaceBuffer.get(), 0);
      cb->setVertexInput(0, 1, &collisionFaceBinding);
      cb->draw(m_renderer.m_collisionVolumeFaceVertexCount);
    }
    if (m_renderer.m_prepareScene.showBed() && !hidePlate
        && m_renderer.m_collisionVolumeEdgeBuffer && m_renderer.m_collisionVolumeEdgeVertexCount > 0
        && m_renderer.m_translucentLinePipeline) {
      m_renderer.setPipeline(cb, m_renderer.m_translucentLinePipeline.get());
      const QRhiCommandBuffer::VertexInput collisionEdgeBinding(m_renderer.m_collisionVolumeEdgeBuffer.get(), 0);
      cb->setVertexInput(0, 1, &collisionEdgeBinding);
      cb->draw(m_renderer.m_collisionVolumeEdgeVertexCount);
    }
    if (!isPreview && !hidePlate && lookingDown && m_renderer.m_groundShadowValid)
      m_renderer.renderGroundShadow(cb);
    // A shared viewport can still hold the Prepare icon batch in Preview.
    if (frame.canvasType == RhiViewport::CanvasView3D && lookingDown && !hidePlate)
      m_renderer.renderPlateIcons(cb);
    m_renderer.renderAxes(cb);
  }

private:
  RhiViewportRenderer &m_renderer;
};

std::unique_ptr<IRenderPass> createBedGridPass(RhiViewportRenderer &renderer)
{
  return std::make_unique<BedGridPass>(renderer);
}

} // namespace OWzx
