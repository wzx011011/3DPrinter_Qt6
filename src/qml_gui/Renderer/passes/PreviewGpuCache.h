#pragma once

#include "../RhiDeviceContext.h"
#include "core/rendering/PreviewToolpathGeometry.h"

#include <list>
#include <memory>
#include <vector>

namespace OWzx
{

// Render-thread only. One QRhi owns all entries. A package is immutable and
// the CPU cache owns its lifetime; neither a path nor a plate id is unique
// across reslices and project changes. View state stays in the dynamic UBO.
class PreviewGpuCache final
{
public:
  struct Stream
  {
    std::unique_ptr<QRhiBuffer> buffer;
    std::vector<PreviewLayerRange> layers;
    quint32 count = 0;
    quint32 bytes = 0;
  };

  struct Entry
  {
    Stream extrusions, lines, markers;
    std::weak_ptr<const PreviewRenderPackage> source;
    int plate = -1;
    quint64 result = 0;

    quint64 gpuBytes() const { return quint64(extrusions.bytes) + lines.bytes + markers.bytes; }
    quint64 residentBytes() const
    {
      return gpuBytes() + sizeof(PreviewLayerRange) * (extrusions.layers.capacity()
          + lines.layers.capacity() + markers.layers.capacity());
    }
  };

  struct Activity
  {
    bool hit = false;
    quint32 builds = 0;
    quint32 uploads = 0;
    quint64 uploadBytes = 0;
    quint64 directBytes = 0;
    qint64 buildUs = 0;
    qint64 stagingUs = 0;
    qint64 enqueueUs = 0;
  };

  // Budget covers the active entry too. A single larger job can still draw,
  // but is dropped on deactivation and cannot coexist with other buffers.
  explicit PreviewGpuCache(quint64 maxBytes = 256ULL * 1024 * 1024,
                           unsigned maxEntries = PlatePreviewCache::kDefaultMaxEntries)
      : maxBytes_(maxBytes), maxEntries_(maxEntries ? maxEntries : 1) {}

  void deactivate();
  void releaseResources();
  // False with pending() requests another frame. False without it is a
  // failure. A hit activates immediately and records no upload.
  bool pending() const { return bool(pending_); }
  bool activate(const RhiDeviceContext &device, QRhiResourceUpdateBatch *updates,
                const std::shared_ptr<const PreviewRenderPackage> &package);
  const Entry *active() const { return active_ ? &entries_.front() : nullptr; }
  const Activity &activity() const { return activity_; }
  unsigned entryCount() const { return unsigned(entries_.size()); }
  quint64 gpuBytes() const;
  quint64 residentBytes() const;
  quint64 evictions() const { return evictions_; }
  quint64 resets() const { return resets_; }

private:
  struct Staging;
  std::shared_ptr<Staging> pending_;
  // Pending QRhi resources never leave the render thread. The worker
  // retains only the memory backing them until its release publication.
  Entry pendingBuffers_;
  void makeRoom(quint64 bytes);
  void prepareDestinations(const PreviewRenderPackage &package);
  // While a superseded job drains, only the most recent request is kept.
  std::weak_ptr<Staging> building_;
  const quint64 maxBytes_;
  const unsigned maxEntries_;
  std::list<Entry> entries_; // MRU first
  std::weak_ptr<const PreviewRenderPackage> failedSource_;
  quint64 failedResult_ = 0;
  QRhi *device_ = nullptr;
  bool active_ = false;
  Activity activity_;
  quint64 evictions_ = 0;
  quint64 resets_ = 0;
};

} // namespace OWzx
