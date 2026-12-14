// B5-B: TexturePreviewBus implementation (see the header for the contract).
#include "core/rendering/TexturePreviewRenderData.h"

namespace OWzx {

TexturePreviewBus &TexturePreviewBus::instance()
{
  static TexturePreviewBus bus;
  return bus;
}

void TexturePreviewBus::publish(int objectIndex, int volumeIndex,
                                const std::shared_ptr<const TexturePreviewRenderData> &data,
                                quint64 revision)
{
  if (!data || revision == 0)
    return;
  QMutexLocker lock(&m_mutex);
  Sample &sample = m_samples[{objectIndex, volumeIndex}];
  sample.data = data;
  sample.revision = revision;
}

void TexturePreviewBus::clear(int objectIndex, int volumeIndex)
{
  QMutexLocker lock(&m_mutex);
  m_samples.remove({objectIndex, volumeIndex});
}

void TexturePreviewBus::clearAll()
{
  QMutexLocker lock(&m_mutex);
  m_samples.clear();
}

TexturePreviewBus::Sample TexturePreviewBus::latest(int objectIndex,
                                                    int volumeIndex) const
{
  QMutexLocker lock(&m_mutex);
  return m_samples.value({objectIndex, volumeIndex});
}

} // namespace OWzx
