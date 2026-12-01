#include "MeshBufferPool.h"

#include "PickingRaycaster.h"

#include <QRunnable>
#include <QThreadPool>

#include <meshoptimizer.h>

#include <atomic>
#include <cmath>
#include <utility>

namespace OWzx
{

namespace
{
std::atomic<quint64> g_nextMeshChunkId{1};

bool matricesExactlyEqual(const std::array<double, 16> &a,
                          const std::array<double, 16> &b)
{
  for (size_t i = 0; i < 16; ++i) {
    if (a[i] != b[i])
      return false;
  }
  return true;
}
} // namespace

const PickingRaycaster *MeshChunk::localRaycaster() const
{
  std::call_once(bvhOnce_, [this]() {
    auto bvh = std::make_shared<PickingRaycaster>();
    if (!isEmpty())
      bvh->buildPositions(positions, indices);
    localBvh_ = std::move(bvh);
    bvhReady_.store(true, std::memory_order_release);
  });
  return localBvh_.get();
}

bool MeshChunk::hasBuiltRaycaster() const
{
  return bvhReady_.load(std::memory_order_acquire);
}

void MeshChunk::prewarmRaycasterAsync(const std::shared_ptr<const MeshChunk> &self)
{
  if (!self || self->isEmpty() || self->hasBuiltRaycaster())
    return;
  if (self->bvhPrewarmScheduled_.exchange(true, std::memory_order_acq_rel))
    return;
  QThreadPool::globalInstance()->start(QRunnable::create([self]() {
    (void)self->localRaycaster();
  }), -1);
}

std::shared_ptr<const MeshChunk> MeshChunk::create(
    quint64 volumeId,
    const void *meshSourcePtr,
    const std::array<double, 16> &volMatrix,
    bool localLeftHanded,
    std::vector<float> positions,
    std::vector<quint32> indices,
    const PrepareSceneData::ModelBounds &localBounds)
{
  auto chunk = std::make_shared<MeshChunk>();
  chunk->chunkId = g_nextMeshChunkId.fetch_add(1, std::memory_order_relaxed);
  chunk->volumeId = volumeId;
  chunk->meshSourcePtr = meshSourcePtr;
  chunk->volMatrix = volMatrix;
  chunk->localLeftHanded = localLeftHanded;
  chunk->positions = std::move(positions);
  chunk->localBounds = localBounds;

  const size_t vcount = chunk->positions.size() / 3;
  if (vcount > 0 && indices.size() >= 3 && (indices.size() % 3) == 0) {
    chunk->indices.resize(indices.size());
    meshopt_optimizeVertexCache(chunk->indices.data(),
                                indices.data(),
                                indices.size(),
                                vcount);
  } else {
    chunk->indices = std::move(indices);
  }
  return chunk;
}

std::shared_ptr<const MeshChunk> MeshBufferPool::findReusable(
    quint64 volumeId,
    const void *meshSourcePtr,
    const std::array<double, 16> &volMatrix) const
{
  if (volumeId == 0 || meshSourcePtr == nullptr) {
    ++cacheMisses_;
    return {};
  }
  const auto it = chunks_.constFind(volumeId);
  if (it != chunks_.constEnd()) {
    const std::shared_ptr<const MeshChunk> &entry = it.value();
    if (entry && entry->meshSourcePtr == meshSourcePtr
        && matricesExactlyEqual(entry->volMatrix, volMatrix)) {
      ++cacheHits_;
      return entry;
    }
  }
  ++cacheMisses_;
  return {};
}

void MeshBufferPool::store(const std::shared_ptr<const MeshChunk> &chunk)
{
  if (!chunk || chunk->volumeId == 0)
    return;
  chunks_.insert(chunk->volumeId, chunk);
}

void MeshBufferPool::pruneExcept(const QSet<quint64> &liveVolumeIds)
{
  for (auto it = chunks_.begin(); it != chunks_.end();) {
    if (!liveVolumeIds.contains(it.key()))
      it = chunks_.erase(it);
    else
      ++it;
  }
}

void MeshBufferPool::clear()
{
  chunks_.clear();
}

int MeshBufferPool::cachedChunkCount() const
{
  return int(chunks_.size());
}

} // namespace OWzx
