#import <Metal/Metal.h>

#include "RhiDeviceContext.h"
#include <cstring>

namespace OWzx
{

std::shared_ptr<char> RhiDeviceContext::initialWriteMapping(QRhiBuffer *buffer)
{
  if (!buffer || buffer->rhi()->backend() != QRhi::Metal
      || buffer->type() != QRhiBuffer::Immutable
      || !buffer->usage().testFlag(QRhiBuffer::StorageBuffer))
    return {};

  // QRhi exposes a pointer to the native handle. Never write through just
  // one slot of a replicated buffer, or a managed/private allocation.
  const auto native = buffer->nativeBuffer();
  if (native.slotCount != 1 || !native.objects[0])
    return {};
  void *handle = nullptr;
  std::memcpy(&handle, native.objects[0], sizeof(handle));
  id<MTLBuffer> metal = (__bridge id<MTLBuffer>)handle;
  if (!metal || metal.storageMode != MTLStorageModeShared
      || metal.length < buffer->size() || !metal.contents)
    return {};

  // Shared memory needs no blit. The caller publishes completion before
  // encoding the first GPU read. ARC retains the buffer, not the QRhi.
  return std::shared_ptr<char>(static_cast<char *>(metal.contents),
                               [metal](char *) { (void)metal; });
}

} // namespace OWzx
