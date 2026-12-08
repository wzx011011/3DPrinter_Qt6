#pragma once

#include <QtGlobal>

class QRhiCommandBuffer;
class QRhiResourceUpdateBatch;

namespace OWzx
{

class RhiDeviceContext;

struct RhiFrameContext final
{
  RhiDeviceContext *device = nullptr;
  int canvasType = 0;
  quint32 dirtyFlags = 0;
  quint32 pendingChannels = 0;
  bool lookingDown = true;
  bool paintGizmoHidesPlate = false;
  bool pipelinesReady = false;
  // Viewport scene generation mirrored in synchronize(): the scene this
  // frame actually draws (diagnostic association only).
  qint64 sceneGeneration = 0;
};

// Modular rendering pass contract implemented by BedGridPass, ModelMeshPass,
// GCodeToolpathPass, GizmoPass, and OverlayPass.
class IRenderPass
{
public:
  virtual ~IRenderPass() = default;

  virtual const char *name() const = 0;

  // Uploads any pending dirty channels owned by this pass and returns the bitmask
  // of PrepareSceneData::DirtyFlag channels that settled successfully.
  virtual quint32 prepare(RhiFrameContext &frame, QRhiResourceUpdateBatch *updates) = 0;

  // Records draw commands for this pass inside the active render pass.
  virtual void render(RhiFrameContext &frame, QRhiCommandBuffer *cb) = 0;

  // Releases pipelines bound to a retired QRhiRenderPassDescriptor.
  virtual void releaseRenderPassDependentResources() {}

  // Releases all GPU resources owned by this pass.
  virtual void releaseResources() {}
};

} // namespace OWzx
