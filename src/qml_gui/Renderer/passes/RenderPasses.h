#pragma once

#include "../IRenderPass.h"

#include <memory>

class RhiViewportRenderer;

namespace OWzx
{

std::unique_ptr<IRenderPass> createBedGridPass(RhiViewportRenderer &renderer);
std::unique_ptr<IRenderPass> createModelMeshPass(RhiViewportRenderer &renderer);
std::unique_ptr<IRenderPass> createGCodeToolpathPass(RhiViewportRenderer &renderer);
std::unique_ptr<IRenderPass> createGizmoPass(RhiViewportRenderer &renderer);
std::unique_ptr<IRenderPass> createOverlayPass(RhiViewportRenderer &renderer);
std::unique_ptr<IRenderPass> createTextureDisplacementPass(RhiViewportRenderer &renderer); // B5-B

} // namespace OWzx
