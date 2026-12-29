#pragma once

#include <QString>
#include <QtGlobal>

#include <rhi/qrhi.h>
#include <rhi/qshader.h>

#include <memory>

namespace OWzx
{

// Isolates low-level QRhi resource/pipeline state helpers (shader loading,
// aligned dynamic UBO sizing, buffer reallocation, and cross-backend pipeline
// + SRB bind ordering for OpenGL/D3D11/D3D12/Metal).
class RhiDeviceContext final
{
public:
  RhiDeviceContext() = default;

  void attach(QRhi *rhi, QRhiRenderPassDescriptor *renderPassDesc)
  {
    m_rhi = rhi;
    m_renderPassDesc = renderPassDesc;
  }

  QRhi *rhi() const { return m_rhi; }
  QRhiRenderPassDescriptor *renderPassDescriptor() const { return m_renderPassDesc; }
  bool isValid() const { return m_rhi != nullptr; }

  // Aligns an offset/stride up to the current backend's UBO alignment.
  quint32 alignUboSize(quint32 bytes) const;

  // Loads a compiled Qt shader bundle (.qsb) from qrc or disk.
  QShader loadShader(const QString &path) const;

  // For vertex/index data uploaded exactly once, before the first draw.
  // Replace the buffer when geometry changes. Never use this for streaming.
  static std::unique_ptr<QRhiBuffer> createImmutableGeometry(
      QRhi *rhi, QRhiBuffer::UsageFlag binding, quint32 bytes);

  // Only for a newly created immutable buffer, before any draw/update.
  // Call on the render thread. The lease keeps just the native storage
  // alive during an asynchronous fill, even if the QRhi is torn down.
  static std::shared_ptr<char> initialWriteMapping(QRhiBuffer *buffer);

  // Ensures a GPU buffer exists with exact `sizeBytes` (0 resets the buffer).
  bool ensureBuffer(std::unique_ptr<QRhiBuffer> &buffer,
                    quint32 sizeBytes,
                    quint32 &storedSize,
                    QRhiBuffer::UsageFlags usage) const;

  // Ensures a Dynamic GPU buffer exists with at least `sizeBytes` capacity,
  // growing geometrically so frequent drag updates avoid buffer churn.
  bool ensureDynamicBuffer(std::unique_ptr<QRhiBuffer> &buffer,
                           quint32 sizeBytes,
                           quint32 &storedCapacity,
                           QRhiBuffer::UsageFlags usage) const;

  // Backend-safe pipeline + SRB binding state machine: OpenGL binds uniforms
  // onto the currently bound program, so setPipeline() re-applies m_activeSrb
  // after switching pipelines on OpenGL while keeping D3D11/Metal zero-overhead.
  void resetPassBindings();
  void setPipeline(QRhiCommandBuffer *cb,
                   QRhiGraphicsPipeline *ps,
                   QRhiShaderResourceBindings *overrideSrb = nullptr);
  void setSrb(QRhiCommandBuffer *cb, QRhiShaderResourceBindings *srb);

private:
  QRhi *m_rhi = nullptr;
  QRhiRenderPassDescriptor *m_renderPassDesc = nullptr;
  QRhiGraphicsPipeline *m_activePipeline = nullptr;
  QRhiShaderResourceBindings *m_activeSrb = nullptr;
  bool m_pipelineSet = false;
};

} // namespace OWzx
