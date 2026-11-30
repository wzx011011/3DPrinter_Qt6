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

void RhiDeviceContext::resetPassBindings()
{
  m_activeSrb = nullptr;
  m_pipelineSet = false;
}

void RhiDeviceContext::setPipeline(QRhiCommandBuffer *cb,
                                   QRhiGraphicsPipeline *ps,
                                   QRhiShaderResourceBindings *overrideSrb)
{
  if (!cb || !ps)
    return;
  cb->setGraphicsPipeline(ps);
  m_pipelineSet = true;
  if (overrideSrb != nullptr) {
    m_activeSrb = overrideSrb;
    cb->setShaderResources(overrideSrb);
  } else if (m_rhi != nullptr && m_rhi->backend() == QRhi::OpenGLES2) {
    cb->setShaderResources(m_activeSrb);
  }
}

void RhiDeviceContext::setSrb(QRhiCommandBuffer *cb, QRhiShaderResourceBindings *srb)
{
  m_activeSrb = srb;
  if (!cb)
    return;
  if (!m_pipelineSet && m_rhi != nullptr && m_rhi->backend() == QRhi::OpenGLES2)
    return;
  cb->setShaderResources(srb);
}

} // namespace OWzx
