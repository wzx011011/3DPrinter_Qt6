#pragma once

#include <QHash>
#include <QSet>
#include <QtGlobal>

#include "core/rendering/PrepareSceneData.h"

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <vector>

class PickingRaycaster;
struct indexed_triangle_set;

namespace OWzx
{

// Immutable volume-local triangle mesh chunk shared across all instances and
// viewports via std::shared_ptr<const MeshChunk>.
//
// Positions are stored in volume-local GL coordinates (AXES-ROT: x, z, -y) as
// tightly packed float triples (12 B/vertex). Indices are Forsyth vertex-cache
// optimized ONCE at creation time. The volume-local BVH is built lazily on
// first pick via std::call_once and reused across all instances and transforms
// without copying vertices or rebuilding the tree during gizmo drags.
struct MeshChunk final
{
  quint64 chunkId = 0;
  quint64 volumeId = 0;
  std::shared_ptr<const indexed_triangle_set> sourceMesh;
  std::array<double, 16> volMatrix{};
  bool localLeftHanded = false;
  bool watertight = false;

  // Tightly packed volume-local GL positions [x0, y0, z0, x1, y1, z1, ...].
  std::vector<float> positions;
  // Batch 4B: crease-aware smooth vertex normals, 3 floats per vertex of
  // `positions` (the vector AFTER crease-splitting, so positions.size() is a
  // multiple of 3 and normals.size() == positions.size()). Computed once in
  // create() via SmoothNormals::computeCreaseAwareNormals; consumers fall
  // back to derivative face normals when a vertex normal is zero-length.
  std::vector<float> normals;
  // Tightly packed triangle corner indices (already vertex-cache optimized).
  std::vector<quint32> indices;
  PrepareSceneData::ModelBounds localBounds;

  int vertexCount() const { return int(positions.size() / 3); }
  int indexCount() const { return int(indices.size()); }
  bool isEmpty() const { return positions.empty() || indices.size() < 3; }

  // Thread-safe lazy accessor for the volume-local BVH.
  const PickingRaycaster *localRaycaster() const;
  bool hasBuiltRaycaster() const;

  // Schedules asynchronous BVH construction on the global thread pool once per chunk.
  static void prewarmRaycasterAsync(const std::shared_ptr<const MeshChunk> &self);

  // Thread-safe lazy accessor and background prewarm for interactive LOD1 indices.
  const std::vector<quint32> *lod1Indices() const;
  bool hasLod1() const;
  static void prewarmLod1Async(const std::shared_ptr<const MeshChunk> &self);

  // Factory that runs meshopt_optimizeVertexCache + vertexFetch once and assigns a unique
  // monotonic chunkId.
  static std::shared_ptr<const MeshChunk> create(
      quint64 volumeId,
      std::shared_ptr<const indexed_triangle_set> sourceMesh,
      const std::array<double, 16> &volMatrix,
      bool localLeftHanded,
      std::vector<float> positions,
      std::vector<quint32> indices,
      const PrepareSceneData::ModelBounds &localBounds,
      bool watertight = false);

private:
  mutable std::once_flag bvhOnce_;
  mutable std::atomic<bool> bvhReady_{false};
  mutable std::atomic<bool> bvhPrewarmScheduled_{false};
  mutable std::shared_ptr<PickingRaycaster> localBvh_;
  mutable std::once_flag lod1Once_;
  mutable std::atomic<bool> lod1Ready_{false};
  mutable std::atomic<bool> lod1PrewarmScheduled_{false};
  mutable std::vector<quint32> lod1Indices_;
};

// Caches immutable MeshChunk instances keyed by ModelVolume id so unchanged
// volumes and multi-instance duplicates share the exact same geometry and BVH
// in O(1) without rebuilding or copying vertex buffers.
class MeshBufferPool final
{
public:
  MeshBufferPool() = default;

  std::shared_ptr<const MeshChunk> findReusable(
      quint64 volumeId,
      const indexed_triangle_set *meshSourcePtr,
      const std::array<double, 16> &volMatrix) const;

  void store(const std::shared_ptr<const MeshChunk> &chunk);
  void pruneExcept(const QSet<quint64> &liveVolumeIds);
  void clear();

  int cachedChunkCount() const;
  quint64 cacheHits() const { return cacheHits_; }
  quint64 cacheMisses() const { return cacheMisses_; }

private:
  QHash<quint64, std::shared_ptr<const MeshChunk>> chunks_;
  mutable quint64 cacheHits_ = 0;
  mutable quint64 cacheMisses_ = 0;
};

} // namespace OWzx
