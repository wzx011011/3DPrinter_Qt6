#include "RhiDeviceContext.h"

#include <QFile>

namespace OWzx
{

quint32 RhiDeviceContext::alignUboSize(quint32 bytes) const
{
  const quint32 align = m_rhi ? quint32(m_rhi->ubufAlignment()) : 256u;
  if (align <= 1u)
    return bytes;
  return (bytes + align - 1u) & ~(align - 1u);
}

QShader RhiDeviceContext::loadShader(const QString &path) const
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    return {};
  return QShader::fromSerialized(file.readAll());
}

bool RhiDeviceContext::ensureBuffer(std::unique_ptr<QRhiBuffer> &buffer,
                                    quint32 sizeBytes,
                                    quint32 &storedSize,
                                    QRhiBuffer::UsageFlags usage) const
{
  if (sizeBytes == 0) {
    buffer.reset();
    storedSize = 0;
    return true;
  }
  if (!m_rhi)
    return false;
  if (buffer && storedSize == sizeBytes)
    return true;

  const QRhiBuffer::Type type = (usage & QRhiBuffer::UniformBuffer) != 0
      ? QRhiBuffer::Dynamic
      : QRhiBuffer::Static;
  buffer.reset(m_rhi->newBuffer(type, usage, sizeBytes));
  if (!buffer || !buffer->create()) {
    buffer.reset();
    storedSize = 0;
    return false;
  }
  storedSize = sizeBytes;
  return true;
}

bool RhiDeviceContext::ensureDynamicBuffer(std::unique_ptr<QRhiBuffer> &buffer,
                                           quint32 sizeBytes,
                                           quint32 &storedCapacity,
                                           QRhiBuffer::UsageFlags usage) const
{
  if (sizeBytes == 0) {
    return true;
  }
  if (!m_rhi)
    return false;
  if (buffer && storedCapacity >= sizeBytes)
    return true;

  const quint32 newCapacity = storedCapacity > 0
      ? std::max(sizeBytes, storedCapacity * 2u)
      : std::max(sizeBytes, 4096u);
  buffer.reset(m_rhi->newBuffer(QRhiBuffer::Dynamic, usage, newCapacity));
  if (!buffer || !buffer->create()) {
    buffer.reset();
    storedCapacity = 0;
    return false;
  }
  storedCapacity = newCapacity;
  return true;
}

void RhiDeviceContext::resetPassBindings()
{
  m_activeSrb = nullptr;
  m_activePipeline = nullptr;
  m_pipelineSet = false;
}

void RhiDeviceContext::setPipeline(QRhiCommandBuffer *cb,
                                   QRhiGraphicsPipeline *ps,
                                   QRhiShaderResourceBindings *overrideSrb)
{
  if (!cb || !ps)
    return;
  cb->setGraphicsPipeline(ps);
  m_activePipeline = ps;
  m_pipelineSet = true;
  if (overrideSrb != nullptr) {
    m_activeSrb = overrideSrb;
    cb->setShaderResources(overrideSrb);
  } else if (m_activeSrb != nullptr) {
    QRhiShaderResourceBindings *pipeSrb = ps->shaderResourceBindings();
    if (pipeSrb == nullptr || pipeSrb == m_activeSrb
        || pipeSrb->isLayoutCompatible(m_activeSrb)) {
      cb->setShaderResources(m_activeSrb);
    }
  }
}

void RhiDeviceContext::setSrb(QRhiCommandBuffer *cb, QRhiShaderResourceBindings *srb)
{
  m_activeSrb = srb;
  if (!cb || !m_pipelineSet || !m_activePipeline)
    return;
  if (srb == nullptr) {
    cb->setShaderResources(nullptr);
    return;
  }
  QRhiShaderResourceBindings *pipeSrb = m_activePipeline->shaderResourceBindings();
  if (pipeSrb == nullptr || pipeSrb == srb || pipeSrb->isLayoutCompatible(srb)) {
    cb->setShaderResources(srb);
  }
}

} // namespace OWzx
