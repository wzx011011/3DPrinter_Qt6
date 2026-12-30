#include "MeshBufferPool.h"

#include "MeshLodBuilder.h"
#include "PickingRaycaster.h"
#include "SmoothNormals.h"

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

const std::vector<quint32> *MeshChunk::lod1Indices() const
{
  std::call_once(lod1Once_, [this]() {
    if (!isEmpty() && indices.size() >= kInteractiveLodMinIndexCount)
      lod1Indices_ = buildInteractiveLod1(positions, normals, indices, localBounds);
    lod1Ready_.store(true, std::memory_order_release);
  });
  return &lod1Indices_;
}

bool MeshChunk::hasLod1() const
{
  return lod1Ready_.load(std::memory_order_acquire) && !lod1Indices_.empty();
}

void MeshChunk::prewarmLod1Async(const std::shared_ptr<const MeshChunk> &self)
{
  if (!self || self->isEmpty() || self->indices.size() < kInteractiveLodMinIndexCount
      || self->lod1Ready_.load(std::memory_order_acquire))
    return;
  if (self->lod1PrewarmScheduled_.exchange(true, std::memory_order_acq_rel))
    return;
  QThreadPool::globalInstance()->start(QRunnable::create([self]() {
    (void)self->lod1Indices();
  }), -1);
}

std::shared_ptr<const MeshChunk> MeshChunk::create(
    quint64 volumeId,
    std::shared_ptr<const indexed_triangle_set> sourceMesh,
    const std::array<double, 16> &volMatrix,
    bool localLeftHanded,
    std::vector<float> positions,
    std::vector<quint32> indices,
    const PrepareSceneData::ModelBounds &localBounds,
    bool watertight)
{
  auto chunk = std::make_shared<MeshChunk>();
  chunk->chunkId = g_nextMeshChunkId.fetch_add(1, std::memory_order_relaxed);
  chunk->volumeId = volumeId;
  chunk->sourceMesh = std::move(sourceMesh);
  chunk->volMatrix = volMatrix;
  chunk->localLeftHanded = localLeftHanded;
  chunk->watertight = watertight;
  chunk->localBounds = localBounds;

  const size_t vcount = positions.size() / 3;
  if (vcount == 0 || indices.size() < 3 || (indices.size() % 3) != 0)
    return chunk;
  for (quint32 idx : indices) {
    if (size_t(idx) >= vcount)
      return chunk;
  }

  chunk->indices.resize(indices.size());
  meshopt_optimizeVertexCache(chunk->indices.data(),
                              indices.data(),
                              indices.size(),
                              vcount);
  std::vector<quint32>().swap(indices);

  chunk->positions.resize(vcount * 3);
  const size_t uniqueVerts = meshopt_optimizeVertexFetch(
      chunk->positions.data(),
      chunk->indices.data(),
      chunk->indices.size(),
      positions.data(),
      vcount,
      3 * sizeof(float));
  std::vector<float>().swap(positions);
  chunk->positions.resize(uniqueVerts * 3);

  // Normals run on the final fetch order. Sharp creases may append split
  // vertices, and the pick BVH and LOD1 builders use those same arrays.
  OWzx::SmoothNormals::computeCreaseAwareNormals(
      chunk->positions, chunk->indices, chunk->normals);
  return chunk;
}

std::shared_ptr<const MeshChunk> MeshBufferPool::findReusable(
    quint64 volumeId,
    const indexed_triangle_set *meshSourcePtr,
    const std::array<double, 16> &volMatrix) const
{
  if (meshSourcePtr == nullptr) {
    ++cacheMisses_;
    return {};
  }
  if (volumeId != 0) {
    const auto it = chunks_.constFind(volumeId);
    if (it != chunks_.constEnd()) {
      const std::shared_ptr<const MeshChunk> &entry = it.value();
      if (entry && entry->sourceMesh.get() == meshSourcePtr
          && matricesExactlyEqual(entry->volMatrix, volMatrix)) {
        ++cacheHits_;
        return entry;
      }
    }
  }
  // Secondary match by shared immutable source geometry + volume matrix (covers
  // duplicateObject clones that receive a new volumeId while sharing mesh_ptr).
  for (auto it = chunks_.constBegin(); it != chunks_.constEnd(); ++it) {
    const std::shared_ptr<const MeshChunk> &entry = it.value();
    if (entry && entry->sourceMesh.get() == meshSourcePtr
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
