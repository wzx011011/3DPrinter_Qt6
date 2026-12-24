#pragma once

#include <rhi/qrhi.h>

namespace OWzx {

inline void configureDisplacementDepth(QRhiGraphicsPipeline &pipeline)
{
  // Coplanar fragments must survive the base mesh, but stay behind occluders.
  pipeline.setDepthTest(true);
  pipeline.setDepthWrite(false);
  pipeline.setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
  pipeline.setDepthBias(-2);
}

inline void bindDisplacementSurface(QRhiShaderResourceBindings &bindings, QRhiBuffer *camera,
                                    QRhiBuffer *preview, QRhiTexture *height, QRhiBuffer *palette,
                                    QRhiTexture *color, QRhiSampler *sampler)
{
  using B = QRhiShaderResourceBinding;
  const auto both = B::VertexStage | B::FragmentStage;
  bindings.setBindings({B::uniformBuffer(0, both, camera), B::uniformBuffer(1, both, preview),
                        B::sampledTexture(2, B::FragmentStage, height, sampler),
                        B::uniformBuffer(3, B::FragmentStage, palette),
                        B::sampledTexture(4, B::FragmentStage, color, sampler)});
}

} // namespace OWzx
