// Include TBB before Qt's emit macro.
#include <tbb/parallel_for.h>
#include <tbb/task_group.h>
#include "core/util/ScratchVector.h"
#include "PickingRaycaster.h"

#include "PickingPrimitives.h"

#include <QVector3D>

#include <algorithm>
#include <array>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <limits>
#include <thread>
#include <utility>

namespace
{
constexpr unsigned int kMaxWorkers = 8;
constexpr int kMaxLeafSize = 8;
constexpr int kMaxDepth = 64;
constexpr int kBinCount = 8;
constexpr int kParallelBuildThreshold = 32768;
constexpr int kParallelBinThreshold = 131072;
constexpr int kParallelPartitionThreshold = 262144;
constexpr int kFrontierMaxDepth = 6;

unsigned int workerThreadCount()
{
  const unsigned int hw = std::thread::hardware_concurrency();
  return std::min(kMaxWorkers, std::max(1u, hw));
}

// Keep logical partitions and the order of reductions independent of
// scheduler order. Use the engine pool instead of starting OS threads for
// each tree node and each partition pass.
template<class Fn>
void runPartitions(unsigned int count, const Fn &fn)
{
  tbb::task_group_context context(tbb::task_group_context::isolated);
  tbb::parallel_for(0u, count, fn, context);
}

template <typename Fn>
void parallelForChunks(size_t count, unsigned int maxThreads, Fn &&fn)
{
  if (count == 0)
    return;
  const unsigned int threads = std::min<unsigned int>(
      maxThreads, static_cast<unsigned int>(std::max<size_t>(1, count / 4096)));
  if (threads <= 1) {
    fn(0u, 0u, size_t(0), count);
    return;
  }

  const size_t chunk = (count + threads - 1) / threads;
  runPartitions(threads, [&](unsigned int t) {
    const size_t begin = size_t(t) * chunk;
    fn(t, threads, begin, std::min(count, begin + chunk));
  });
}

// PERF (pick_ray): finite-check-free twins of the PickingPrimitives math for
// the raycaster's own traversal. Preconditions are established by callers:
// pick() validates the ray once at entry, and build() admits only triangles
// with all-finite vertices, so every node bound and every stored vertex is
// finite by construction. The arithmetic is statement-for-statement the same
// as PickingPrimitives::rayAABB / rayTriangleMoller, so results are
// bit-identical on those inputs (parity with ObjectPicking::pick preserved).
bool rayAABBFast(const QVector3D &origin,
                 const QVector3D &direction,
                 float bminX, float bminY, float bminZ,
                 float bmaxX, float bmaxY, float bmaxZ,
                 float &t)
{
  float tmin = -FLT_MAX;
  float tmax = FLT_MAX;
  const float ov[3] = {origin.x(), origin.y(), origin.z()};
  const float dv[3] = {direction.x(), direction.y(), direction.z()};
  const float bmin[3] = {bminX, bminY, bminZ};
  const float bmax[3] = {bmaxX, bmaxY, bmaxZ};

  for (int axis = 0; axis < 3; ++axis) {
    if (std::abs(dv[axis]) < 1e-8f) {
      if (ov[axis] < bmin[axis] || ov[axis] > bmax[axis])
        return false;
      continue;
    }

    float t1 = (bmin[axis] - ov[axis]) / dv[axis];
    float t2 = (bmax[axis] - ov[axis]) / dv[axis];
    if (t1 > t2)
      std::swap(t1, t2);
    tmin = std::max(tmin, t1);
    tmax = std::min(tmax, t2);
    if (tmin > tmax)
      return false;
  }

  if (tmax < 0.0f)
    return false;
  t = std::max(tmin, 0.0f);
  return true;
}

bool rayTriangleFast(const QVector3D &origin,
                     const QVector3D &direction,
                     const PrepareSceneData::ModelVertex &a,
                     const PrepareSceneData::ModelVertex &b,
                     const PrepareSceneData::ModelVertex &c,
                     float &t)
{
  const float e0x = b.x - a.x;
  const float e0y = b.y - a.y;
  const float e0z = b.z - a.z;
  const float e1x = c.x - a.x;
  const float e1y = c.y - a.y;
  const float e1z = c.z - a.z;

  const float dx = direction.x();
  const float dy = direction.y();
  const float dz = direction.z();
  // h = cross(direction, e1) -- component order matches QVector3D::crossProduct.
  const float hx = dy * e1z - dz * e1y;
  const float hy = dz * e1x - dx * e1z;
  const float hz = dx * e1y - dy * e1x;

  const float det = e0x * hx + e0y * hy + e0z * hz;
  if (det > -1e-6f && det < 1e-6f)
    return false;

  const float invDet = 1.0f / det;
  const float sx = origin.x() - a.x;
  const float sy = origin.y() - a.y;
  const float sz = origin.z() - a.z;

  const float u = invDet * (sx * hx + sy * hy + sz * hz);
  if (u < 0.0f || u > 1.0f)
    return false;

  // q = cross(s, e0).
  const float qx = sy * e0z - sz * e0y;
  const float qy = sz * e0x - sx * e0z;
  const float qz = sx * e0y - sy * e0x;

  const float v = invDet * (dx * qx + dy * qy + dz * qz);
  if (v < 0.0f || u + v > 1.0f)
    return false;

  const float hitT = invDet * (e1x * qx + e1y * qy + e1z * qz);
  if (hitT < 1e-4f || !std::isfinite(hitT))
    return false;

  t = hitT;
  return true;
}

struct Bounds
{
  float minX = FLT_MAX;
  float minY = FLT_MAX;
  float minZ = FLT_MAX;
  float maxX = -FLT_MAX;
  float maxY = -FLT_MAX;
  float maxZ = -FLT_MAX;

  bool isValid() const { return minX <= maxX && minY <= maxY && minZ <= maxZ; }

  void extend(float x, float y, float z)
  {
    minX = std::min(minX, x);
    minY = std::min(minY, y);
    minZ = std::min(minZ, z);
    maxX = std::max(maxX, x);
    maxY = std::max(maxY, y);
    maxZ = std::max(maxZ, z);
  }

  void extend(const Bounds &other)
  {
    minX = std::min(minX, other.minX);
    minY = std::min(minY, other.minY);
    minZ = std::min(minZ, other.minZ);
    maxX = std::max(maxX, other.maxX);
    maxY = std::max(maxY, other.maxY);
    maxZ = std::max(maxZ, other.maxZ);
  }

  // Surface area (half-perimeter form is enough for SAH comparisons).
  float area() const
  {
    if (!isValid())
      return 0.0f;
    const float dx = maxX - minX;
    const float dy = maxY - minY;
    const float dz = maxZ - minZ;
    return dx * dy + dy * dz + dx * dz;
  }

  int longestAxis() const
  {
    const float dx = maxX - minX;
    const float dy = maxY - minY;
    const float dz = maxZ - minZ;
    if (dy > dx && dy > dz)
      return 1;
    if (dz > dx && dz > dy)
      return 2;
    return 0;
  }
};

struct TriInfo
{
  Bounds bounds;
  std::array<float, 3> centroid{};
};

struct SahBin
{
  Bounds bounds;
  int count = 0;
};

Bounds computeNodeBoundsOnly(const TriInfo *tris, const int *orderData, int first, int count)
{
  Bounds b;
  for (int k = first; k < first + count; ++k)
    b.extend(tris[orderData[k]].bounds);
  return b;
}

int chooseAndPartitionSplit(const TriInfo *tris,
                            int *orderData,
                            int first,
                            int count,
                            unsigned int threads,
                            int *parallelTmp,
                            Bounds &outNodeBounds)
{
  std::array<float, 3> centroidMin{{FLT_MAX, FLT_MAX, FLT_MAX}};
  std::array<float, 3> centroidMax{{-FLT_MAX, -FLT_MAX, -FLT_MAX}};

  if (threads > 1 && count >= kParallelBinThreshold) {
    struct LocalSummary
    {
      Bounds bounds;
      std::array<float, 3> cmin{{FLT_MAX, FLT_MAX, FLT_MAX}};
      std::array<float, 3> cmax{{-FLT_MAX, -FLT_MAX, -FLT_MAX}};
    };
    std::vector<LocalSummary> summaries(threads);
    parallelForChunks(size_t(count), threads, [&](unsigned int tid, unsigned int, size_t b, size_t e) {
      LocalSummary s;
      for (size_t idx = b; idx < e; ++idx) {
        const TriInfo &tri = tris[orderData[size_t(first) + idx]];
        s.bounds.extend(tri.bounds);
        for (int a = 0; a < 3; ++a) {
          s.cmin[a] = std::min(s.cmin[a], tri.centroid[a]);
          s.cmax[a] = std::max(s.cmax[a], tri.centroid[a]);
        }
      }
      summaries[tid] = s;
    });
    for (const LocalSummary &s : summaries) {
      outNodeBounds.extend(s.bounds);
      for (int a = 0; a < 3; ++a) {
        centroidMin[a] = std::min(centroidMin[a], s.cmin[a]);
        centroidMax[a] = std::max(centroidMax[a], s.cmax[a]);
      }
    }
  } else {
    for (int k = first; k < first + count; ++k) {
      const TriInfo &tri = tris[orderData[k]];
      outNodeBounds.extend(tri.bounds);
      centroidMin[0] = std::min(centroidMin[0], tri.centroid[0]);
      centroidMin[1] = std::min(centroidMin[1], tri.centroid[1]);
      centroidMin[2] = std::min(centroidMin[2], tri.centroid[2]);
      centroidMax[0] = std::max(centroidMax[0], tri.centroid[0]);
      centroidMax[1] = std::max(centroidMax[1], tri.centroid[1]);
      centroidMax[2] = std::max(centroidMax[2], tri.centroid[2]);
    }
  }

  std::array<float, 3> extents{{
      centroidMax[0] - centroidMin[0],
      centroidMax[1] - centroidMin[1],
      centroidMax[2] - centroidMin[2]}};
  std::array<bool, 3> activeAxis{{extents[0] > 0.0f, extents[1] > 0.0f, extents[2] > 0.0f}};
  std::array<float, 3> scales{{
      activeAxis[0] ? float(kBinCount) / extents[0] : 0.0f,
      activeAxis[1] ? float(kBinCount) / extents[1] : 0.0f,
      activeAxis[2] ? float(kBinCount) / extents[2] : 0.0f}};

  int bestAxis = -1;
  int bestSplit = -1;
  float bestCost = FLT_MAX;

  if (activeAxis[0] || activeAxis[1] || activeAxis[2]) {
    std::array<std::array<SahBin, kBinCount>, 3> bins{};

    if (threads > 1 && count >= kParallelBinThreshold) {
      std::vector<std::array<std::array<SahBin, kBinCount>, 3>> threadBins(threads);
      parallelForChunks(size_t(count), threads, [&](unsigned int tid, unsigned int, size_t b, size_t e) {
        auto &localBins = threadBins[tid];
        for (size_t idx = b; idx < e; ++idx) {
          const TriInfo &tri = tris[orderData[size_t(first) + idx]];
          for (int a = 0; a < 3; ++a) {
            if (!activeAxis[a])
              continue;
            int binIdx = int((tri.centroid[a] - centroidMin[a]) * scales[a]);
            binIdx = std::clamp(binIdx, 0, kBinCount - 1);
            localBins[a][binIdx].count += 1;
            localBins[a][binIdx].bounds.extend(tri.bounds);
          }
        }
      });
      for (unsigned int tid = 0; tid < threads; ++tid) {
        for (int a = 0; a < 3; ++a) {
          if (!activeAxis[a])
            continue;
          for (int k = 0; k < kBinCount; ++k) {
            if (threadBins[tid][a][k].count == 0)
              continue;
            bins[a][k].count += threadBins[tid][a][k].count;
            bins[a][k].bounds.extend(threadBins[tid][a][k].bounds);
          }
        }
      }
    } else {
      for (int k = first; k < first + count; ++k) {
        const TriInfo &tri = tris[orderData[k]];
        for (int a = 0; a < 3; ++a) {
          if (!activeAxis[a])
            continue;
          int binIdx = int((tri.centroid[a] - centroidMin[a]) * scales[a]);
          binIdx = std::clamp(binIdx, 0, kBinCount - 1);
          bins[a][binIdx].count += 1;
          bins[a][binIdx].bounds.extend(tri.bounds);
        }
      }
    }

    for (int axis = 0; axis < 3; ++axis) {
      if (!activeAxis[axis])
        continue;
      std::array<Bounds, kBinCount> rightBounds;
      std::array<int, kBinCount> rightCount{};
      Bounds carry;
      int carryCount = 0;
      for (int k = kBinCount - 1; k >= 0; --k) {
        if (bins[axis][k].count > 0) {
          carry.extend(bins[axis][k].bounds);
          carryCount += bins[axis][k].count;
        }
        rightBounds[k] = carry;
        rightCount[k] = carryCount;
      }

      Bounds leftBounds;
      int leftCountAcc = 0;
      for (int k = 0; k < kBinCount - 1; ++k) {
        if (bins[axis][k].count == 0)
          continue;
        leftBounds.extend(bins[axis][k].bounds);
        leftCountAcc += bins[axis][k].count;
        if (rightCount[k + 1] == 0)
          continue;
        const float cost = leftBounds.area() * float(leftCountAcc)
            + rightBounds[k + 1].area() * float(rightCount[k + 1]);
        if (cost < bestCost) {
          bestCost = cost;
          bestAxis = axis;
          bestSplit = k;
        }
      }
    }
  }

  int leftCount = 0;
  const float leafCost = outNodeBounds.area() * float(count);
  if (bestAxis >= 0 && bestCost < leafCost) {
    const float plane = centroidMin[bestAxis]
        + float(bestSplit + 1) * extents[bestAxis] / float(kBinCount);
    if (parallelTmp != nullptr && threads > 1 && count >= kParallelPartitionThreshold) {
      // Both passes use the same logical chunks. Prefix offsets preserve
      // the input order on both sides, even for coincident centroids.
      struct Partition { int left = 0; size_t lo = 0; };
      std::array<Partition, kMaxWorkers> parts{};
      const auto goesLeft = [&](int ordinal) {
        return tris[ordinal].centroid[bestAxis] < plane;
      };
      const int *order = orderData + first;
      parallelForChunks(size_t(count), threads,
                        [&](unsigned int t, unsigned int, size_t begin, size_t end) {
        int left = 0;
        for (size_t i = begin; i < end; ++i)
          left += goesLeft(order[i]);
        parts[t].left = left;
      });
      for (unsigned int t = 0; t < threads; ++t) {
        parts[t].lo = size_t(leftCount);
        leftCount += parts[t].left;
      }
      if (leftCount > 0 && leftCount < count) {
        parallelForChunks(size_t(count), threads,
                          [&](unsigned int t, unsigned int, size_t begin, size_t end) {
          size_t lo = parts[t].lo;
          size_t hi = size_t(leftCount) + begin - lo;
          for (size_t i = begin; i < end; ++i) {
            const int ordinal = order[i];
            parallelTmp[goesLeft(ordinal) ? lo++ : hi++] = ordinal;
          }
        });
        std::memcpy(orderData + first, parallelTmp, size_t(count) * sizeof(int));
      }
    } else {
      int *const firstPtr = orderData + first;
      int *const lastPtr = firstPtr + count;
      int *const midPtr = std::partition(firstPtr, lastPtr, [&](int ordinal) {
        return tris[ordinal].centroid[bestAxis] < plane;
      });
      leftCount = int(midPtr - firstPtr);
    }
  }

  // Degenerate partition or unbeneficial SAH split: median split keeps
  // the build terminating and the tree balanced.
  if (leftCount == 0 || leftCount == count) {
    const int axis = bestAxis >= 0 ? bestAxis : outNodeBounds.longestAxis();
    int *const firstPtr = orderData + first;
    int *const lastPtr = firstPtr + count;
    int *const midPtr = firstPtr + count / 2;
    std::nth_element(firstPtr, midPtr, lastPtr, [&](int lhs, int rhs) {
      return tris[lhs].centroid[axis] < tris[rhs].centroid[axis];
    });
    leftCount = count / 2;
  }

  return leftCount;
}
} // namespace

struct PickingRaycaster::BuildScratch
{
  OWzx::ScratchVector<TriInfo> tris;
  OWzx::ScratchVector<int> parallelTmp;
};

struct PickingRaycaster::Frontier
{
  struct Task { int first, count, depth, root; };
  unsigned int threads;
  int threshold;
  std::vector<Task> tasks;
};

template<class Nodes>
PickingRaycaster::Node PickingRaycaster::buildRange(
    BuildScratch &scratch, int *orderData, Nodes &nodes,
    int first, int count, int depth, Frontier *frontier)
{
  if (count <= kMaxLeafSize || depth >= kMaxDepth) {
    const Bounds b = computeNodeBoundsOnly(scratch.tris.data(), orderData, first, count);
    return {b.minX, b.minY, b.minZ, b.maxX, b.maxY, b.maxZ, first, count};
  }

  Bounds b;
  const int leftCount = chooseAndPartitionSplit(
      scratch.tris.data(), orderData, first, count, frontier ? frontier->threads : 1u,
      frontier && !scratch.parallelTmp.empty() ? scratch.parallelTmp.data() : nullptr, b);

  // Both boxes are always tested together. Reserve the pair before descending
  // so a ray reads 64 consecutive bytes even across parallel subtree boundaries.
  const int left = int(nodes.size());
  nodes.resize(nodes.size() + 2);
  auto child = [&](int slot, int start, int length) {
    if (frontier && length > kMaxLeafSize && depth + 1 < kMaxDepth
        && (length <= frontier->threshold || depth + 1 >= kFrontierMaxDepth)) {
      frontier->tasks.push_back({start, length, depth + 1, slot});
      return;
    }
    // Recursion can reallocate nodes. Resolve the slot after returning.
    const Node node = buildRange(scratch, orderData, nodes, start, length, depth + 1, frontier);
    nodes[size_t(slot)] = node;
  };
  child(left, first, leftCount);
  child(left + 1, first + leftCount, count - leftCount);
  return {b.minX, b.minY, b.minZ, b.maxX, b.maxY, b.maxZ, left, 0};
}

void PickingRaycaster::buildFromScratch(BuildScratch &scratch, bool buildBatchLookup)
{
  auto finishLeafLookups = [&](unsigned int threads) {
    if (buildBatchLookup) {
      m_leafTriangleCornerStart.resize(size_t(m_triangleCount));
      m_leafTriangleBatch.resize(size_t(m_triangleCount));
      parallelForChunks(size_t(m_triangleCount), threads,
                        [&](unsigned int, unsigned int, size_t begin, size_t end) {
                          for (size_t k = begin; k < end; ++k) {
                            const int ordinal = m_triangleOrder[k];
                            m_leafTriangleBatch[k] = m_triangleBatch[size_t(ordinal)];
                            m_leafTriangleCornerStart[k] = m_triangleCornerStart[size_t(ordinal)];
                          }
                        });
      return;
    }

    // The chunk BVH needs only corner starts in leaf order. The partition
    // permutation has reached that order already, so convert it in place.
    int *const order = m_triangleOrder.data();
    const int *const cornerStarts = m_triangleCornerStart.empty()
        ? nullptr : m_triangleCornerStart.data();
    parallelForChunks(size_t(m_triangleCount), threads,
                      [&](unsigned int, unsigned int, size_t begin, size_t end) {
                        if (cornerStarts) {
                          for (size_t k = begin; k < end; ++k)
                            order[k] = cornerStarts[size_t(order[k])];
                        } else {
                          for (size_t k = begin; k < end; ++k)
                            order[k] = int(size_t(order[k]) * 3);
                        }
                      });
    m_leafTriangleCornerStart = std::move(m_triangleOrder);
  };

  const unsigned int threads = workerThreadCount();
  const bool parallel = m_triangleCount >= kParallelBuildThreshold && threads > 1;
  Frontier frontier{threads, std::max(8192, m_triangleCount / int(threads * 8)), {}};
  if (parallel && m_triangleCount >= kParallelPartitionThreshold)
    scratch.parallelTmp.resize(size_t(m_triangleCount));

  m_nodes.reserve(parallel ? (1u << (kFrontierMaxDepth + 1)) : size_t(m_triangleCount / 3 + 64));
  m_nodes.emplace_back();
  const Node root = buildRange(scratch, m_triangleOrder.data(), m_nodes, 0, m_triangleCount,
                               0, parallel ? &frontier : nullptr);
  m_nodes.front() = root;
  if (!parallel) {
    finishLeafLookups(1);
    return;
  }

  auto &tasks = frontier.tasks;
  // Release partition scratch before parallel subtree allocation to keep RSS flat.
  OWzx::ScratchVector<int>().swap(scratch.parallelTmp);

  // Phase 2: Sort tasks largest-first (LPT) and build subtrees into thread-local buffers.
  if (!tasks.empty()) {
    std::vector<int> taskOrder(tasks.size());
    for (size_t i = 0; i < tasks.size(); ++i)
      taskOrder[i] = int(i);
    std::sort(taskOrder.begin(), taskOrder.end(), [&](int a, int b) {
      return tasks[size_t(a)].count > tasks[size_t(b)].count;
    });

    const unsigned int activeWorkers = std::min<unsigned int>(
        threads, static_cast<unsigned int>(tasks.size()));
    std::vector<OWzx::ScratchVector<Node>> workerNodes(activeWorkers);
    std::vector<int> taskWorker(tasks.size(), 0);
    std::atomic<size_t> nextTask{0};

    auto runWorker = [&](unsigned int workerId) {
      auto &out = workerNodes[workerId];
      out.reserve(size_t(m_triangleCount) / (activeWorkers * 3) + 128);
      for (;;) {
        const size_t seq = nextTask.fetch_add(1, std::memory_order_relaxed);
        if (seq >= taskOrder.size())
          break;
        const int taskIdx = taskOrder[seq];
        const auto &task = tasks[size_t(taskIdx)];
        // The top vector is fixed until the join and every task owns one slot.
        m_nodes[size_t(task.root)] = buildRange(
            scratch, m_triangleOrder.data(), out, task.first, task.count, task.depth, nullptr);
        taskWorker[size_t(taskIdx)] = int(workerId);
      }
    };

    runPartitions(activeWorkers, runWorker);

    // Phase 3: Merge thread-local node vectors into m_nodes and patch parent links.
    std::vector<int> workerOffsets(activeWorkers, 0);
    size_t totalNodes = m_nodes.size();
    for (unsigned int w = 0; w < activeWorkers; ++w) {
      workerOffsets[w] = int(totalNodes);
      totalNodes += workerNodes[w].size();
    }
    m_nodes.resize(totalNodes);

    runPartitions(activeWorkers, [&](unsigned int w) {
      const int offset = workerOffsets[w];
      const auto &src = workerNodes[w];
      for (size_t i = 0; i < src.size(); ++i) {
        Node dst = src[i];
        if (dst.triangleCount == 0)
          dst.firstChildOrTriangle += offset;
        m_nodes[size_t(offset) + i] = dst;
      }
    });
    for (size_t ti = 0; ti < tasks.size(); ++ti)
      m_nodes[size_t(tasks[ti].root)].firstChildOrTriangle += workerOffsets[size_t(taskWorker[ti])];
  }

  // Phase 4: Materialize leaf lookup arrays.
  finishLeafLookups(threads);
}

void PickingRaycaster::build(const QList<PrepareSceneData::ModelVertex> &vertices,
                             const QList<quint32> &indices,
                             const QList<PrepareSceneData::ModelBatch> &batches)
{
  m_nodes.clear();
  m_triangleOrder.clear();
  m_triangleBatch.clear();
  m_triangleCornerStart.clear();
  m_leafTriangleBatch.clear();
  m_leafTriangleCornerStart.clear();
  m_triangleCount = 0;
  m_indexedTriangles = !indices.isEmpty();

  const int vertexCount = vertices.size();

  // Exact upper-bound reservation to eliminate dynamic reallocations on large meshes.
  size_t triEstimate = 0;
  for (int batchIndex = 0; batchIndex < batches.size(); ++batchIndex) {
    const PrepareSceneData::ModelBatch &batch = batches.at(batchIndex);
    if (m_indexedTriangles
        ? !PickingPrimitives::validIndexedBatchSpan(batch, indices.size())
        : !PickingPrimitives::validBatchSpan(batch, vertexCount))
      continue;
    if (m_indexedTriangles) {
      if (batch.firstIndex >= 0 && batch.firstIndex + batch.indexCount <= indices.size())
        triEstimate += size_t(batch.indexCount / 3);
    } else {
      triEstimate += size_t(batch.vertexCount / 3);
    }
  }

  BuildScratch scratch;
  scratch.tris.reserve(triEstimate);
  m_triangleBatch.reserve(triEstimate);
  m_triangleCornerStart.reserve(triEstimate);
  m_triangleOrder.reserve(triEstimate);

  // Same batch validity predicate as the brute-force sweep: triangles of
  // invalid batches must never produce a hit, so they never enter the tree.
  for (int batchIndex = 0; batchIndex < batches.size(); ++batchIndex) {
    const PrepareSceneData::ModelBatch &batch = batches.at(batchIndex);
    if (m_indexedTriangles
        ? !PickingPrimitives::validIndexedBatchSpan(batch, indices.size())
        : !PickingPrimitives::validBatchSpan(batch, vertexCount))
      continue;

    if (m_indexedTriangles) {
      // FIX-5M: corners come from the shared index stream (batch.firstIndex
      // is the batch's base there; validBatchSpan above already vetted the
      // batch's vertex range, so all corners it spans are in-range).
      const int indexEnd = batch.firstIndex + batch.indexCount;
      if (batch.firstIndex < 0 || indexEnd > indices.size())
        continue;
      const quint32 *const indexBase = indices.constData();
      const PrepareSceneData::ModelVertex *const vertBase = vertices.constData();
      const size_t batchTris = size_t(indexEnd - batch.firstIndex) / 3;
      if (batchTris >= kParallelBuildThreshold) {
        const size_t baseTri = scratch.tris.size();
        scratch.tris.resize(baseTri + batchTris);
        m_triangleBatch.resize(baseTri + batchTris);
        m_triangleCornerStart.resize(baseTri + batchTris);
        m_triangleOrder.resize(baseTri + batchTris);
        std::atomic<bool> anyInvalid{false};

        parallelForChunks(
            batchTris, workerThreadCount(),
            [&](unsigned int, unsigned int, size_t b, size_t e) {
              for (size_t tri = b; tri < e; ++tri) {
                const int t = batch.firstIndex + int(tri * 3);
                const quint32 ia = indexBase[t];
                const quint32 ib = indexBase[t + 1];
                const quint32 ic = indexBase[t + 2];
                if (size_t(ia) >= size_t(vertexCount)
                    || size_t(ib) >= size_t(vertexCount)
                    || size_t(ic) >= size_t(vertexCount)) {
                  m_triangleOrder[baseTri + tri] = -1;
                  anyInvalid.store(true, std::memory_order_relaxed);
                  continue;
                }
                const PrepareSceneData::ModelVertex &a = vertBase[int(ia)];
                const PrepareSceneData::ModelVertex &bV = vertBase[int(ib)];
                const PrepareSceneData::ModelVertex &c = vertBase[int(ic)];
                if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(a.z)
                    || !std::isfinite(bV.x) || !std::isfinite(bV.y) || !std::isfinite(bV.z)
                    || !std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z)) {
                  m_triangleOrder[baseTri + tri] = -1;
                  anyInvalid.store(true, std::memory_order_relaxed);
                  continue;
                }
                TriInfo info;
                info.bounds.extend(a.x, a.y, a.z);
                info.bounds.extend(bV.x, bV.y, bV.z);
                info.bounds.extend(c.x, c.y, c.z);
                info.centroid = {(a.x + bV.x + c.x) * (1.0f / 3.0f),
                                 (a.y + bV.y + c.y) * (1.0f / 3.0f),
                                 (a.z + bV.z + c.z) * (1.0f / 3.0f)};
                const size_t dstIdx = baseTri + tri;
                scratch.tris[dstIdx] = info;
                m_triangleBatch[dstIdx] = batchIndex;
                m_triangleCornerStart[dstIdx] = t;
                m_triangleOrder[dstIdx] = int(dstIdx);
              }
            });

        if (anyInvalid.load(std::memory_order_acquire)) {
          size_t writeIdx = baseTri;
          for (size_t tri = 0; tri < batchTris; ++tri) {
            if (m_triangleOrder[baseTri + tri] < 0)
              continue;
            const size_t srcIdx = baseTri + tri;
            if (writeIdx != srcIdx) {
              scratch.tris[writeIdx] = scratch.tris[srcIdx];
              m_triangleBatch[writeIdx] = m_triangleBatch[srcIdx];
              m_triangleCornerStart[writeIdx] = m_triangleCornerStart[srcIdx];
            }
            m_triangleOrder[writeIdx] = int(writeIdx);
            ++writeIdx;
          }
          scratch.tris.resize(writeIdx);
          m_triangleBatch.resize(writeIdx);
          m_triangleCornerStart.resize(writeIdx);
          m_triangleOrder.resize(writeIdx);
        }
        continue;
      }

      for (int t = batch.firstIndex; t + 2 < indexEnd; t += 3) {
        const quint32 ia = indexBase[t];
        const quint32 ib = indexBase[t + 1];
        const quint32 ic = indexBase[t + 2];
        if (size_t(ia) >= size_t(vertexCount)
            || size_t(ib) >= size_t(vertexCount)
            || size_t(ic) >= size_t(vertexCount))
          continue;
        const PrepareSceneData::ModelVertex &a = vertBase[int(ia)];
        const PrepareSceneData::ModelVertex &b = vertBase[int(ib)];
        const PrepareSceneData::ModelVertex &c = vertBase[int(ic)];
        if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(a.z)
            || !std::isfinite(b.x) || !std::isfinite(b.y) || !std::isfinite(b.z)
            || !std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z))
          continue;

        TriInfo info;
        info.bounds.extend(a.x, a.y, a.z);
        info.bounds.extend(b.x, b.y, b.z);
        info.bounds.extend(c.x, c.y, c.z);
        info.centroid = {(a.x + b.x + c.x) * (1.0f / 3.0f),
                         (a.y + b.y + c.y) * (1.0f / 3.0f),
                         (a.z + b.z + c.z) * (1.0f / 3.0f)};

        const int ordinal = int(scratch.tris.size());
        scratch.tris.push_back(info);
        m_triangleBatch.push_back(batchIndex);
        m_triangleCornerStart.push_back(t);
        m_triangleOrder.push_back(ordinal);
      }
      continue;
    }

    const int end = batch.firstVertex + batch.vertexCount;
    const PrepareSceneData::ModelVertex *const vertBase = vertices.constData();
    for (int i = batch.firstVertex; i + 2 < end; i += 3) {
      const PrepareSceneData::ModelVertex &a = vertBase[i];
      const PrepareSceneData::ModelVertex &b = vertBase[i + 1];
      const PrepareSceneData::ModelVertex &c = vertBase[i + 2];
      if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(a.z)
          || !std::isfinite(b.x) || !std::isfinite(b.y) || !std::isfinite(b.z)
          || !std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z))
        continue;

      TriInfo info;
      info.bounds.extend(a.x, a.y, a.z);
      info.bounds.extend(b.x, b.y, b.z);
      info.bounds.extend(c.x, c.y, c.z);
      info.centroid = {(a.x + b.x + c.x) * (1.0f / 3.0f),
                       (a.y + b.y + c.y) * (1.0f / 3.0f),
                       (a.z + b.z + c.z) * (1.0f / 3.0f)};

      const int ordinal = int(scratch.tris.size());
      scratch.tris.push_back(info);
      m_triangleBatch.push_back(batchIndex);
      m_triangleCornerStart.push_back(i);
      m_triangleOrder.push_back(ordinal);
    }
  }

  m_triangleCount = int(scratch.tris.size());
  if (m_triangleCount == 0)
    return;

  buildFromScratch(scratch, /*buildBatchLookup=*/true);

  std::vector<int>().swap(m_triangleOrder);
  std::vector<int>().swap(m_triangleBatch);
  std::vector<int>().swap(m_triangleCornerStart);
}

// Both coordinate spaces use the same near-first traversal. Keep the entry
// distance for queued siblings: after a nearer hit there is no need to fetch
// a distant subtree, or to intersect its bounding box a second time.
template<class Visit>
void PickingRaycaster::visitLeaves(const QVector3D &origin, const QVector3D &direction,
                                   float &bestT, const Visit &visit) const
{
  const auto intersects = [&](const Node &node, float &entry) {
    return rayAABBFast(origin, direction, node.minX, node.minY, node.minZ,
                       node.maxX, node.maxY, node.maxZ, entry) && entry <= bestT;
  };
  float rootT;
  if (!intersects(m_nodes.front(), rootT))
    return;
  struct Pending { int node; float entry; };
  std::array<Pending, kMaxDepth + 2> stack;
  int top = 0;
  stack[top++] = {0, rootT};
  while (top > 0) {
    const Pending current = stack[--top];
    if (current.entry > bestT)
      continue;
    const Node &node = m_nodes[size_t(current.node)];
    if (node.triangleCount > 0) {
      visit(node.firstChildOrTriangle, node.firstChildOrTriangle + node.triangleCount);
      continue;
    }
    const int left = node.firstChildOrTriangle;
    float tl, tr;
    const bool hitLeft = intersects(m_nodes[size_t(left)], tl);
    const bool hitRight = intersects(m_nodes[size_t(left + 1)], tr);
    // The left child wins equal distances, preserving the original tie order.
    if (hitLeft && hitRight && tl > tr) {
      stack[top++] = {left, tl};
      stack[top++] = {left + 1, tr};
    } else {
      if (hitRight)
        stack[top++] = {left + 1, tr};
      if (hitLeft)
        stack[top++] = {left, tl};
    }
  }
}

ObjectPicking::Hit PickingRaycaster::pick(
    const QVector3D &rayOrigin,
    const QVector3D &rayDirection,
    const QList<PrepareSceneData::ModelVertex> &vertices,
    const QList<quint32> &indices,
    const QList<PrepareSceneData::ModelBatch> &batches) const
{
  // Input handling mirrors ObjectPicking::pick exactly.
  if (!isValid())
    return {};
  if (!PickingPrimitives::isFiniteVec(rayOrigin) || !PickingPrimitives::isFiniteVec(rayDirection)
      || rayDirection.lengthSquared() <= 1e-12f)
    return {};

  const QVector3D direction = rayDirection.normalized();
  float bestT = std::numeric_limits<float>::max();
  ObjectPicking::Hit bestHit;

  const auto *const vertexBase = vertices.constData();
  const auto *const batchBase = batches.constData();
  const auto *const indexBase = indices.constData();
  visitLeaves(rayOrigin, direction, bestT, [&](int first, int end) {
    for (int k = first; k < end; ++k) {
      const int corner = m_leafTriangleCornerStart[size_t(k)];
      const int ia = m_indexedTriangles ? int(indexBase[corner]) : corner;
      const int ib = m_indexedTriangles ? int(indexBase[corner + 1]) : corner + 1;
      const int ic = m_indexedTriangles ? int(indexBase[corner + 2]) : corner + 2;
      const auto &a = vertexBase[ia];
      const auto &b = vertexBase[ib];
      const auto &c = vertexBase[ic];
      float t;
      if (!rayTriangleFast(rayOrigin, direction, a, b, c, t) || t >= bestT)
        continue;
      bestT = t;
      const auto &batch = batchBase[m_leafTriangleBatch[size_t(k)]];
      bestHit.sourceObjectIndex = batch.sourceObjectIndex;
      bestHit.volumeIndex = batch.volumeIndex;
      bestHit.instanceIndex = batch.instanceIndex;
      bestHit.distance = t;
      bestHit.position = rayOrigin + direction * t;
      bestHit.normal = PickingPrimitives::facingNormal(a, b, c, direction);
    }
  });
  return bestHit;
}

void PickingRaycaster::buildPositions(const std::vector<float> &positions,
                                      const std::vector<quint32> &indices)
{
  m_nodes.clear();
  m_triangleOrder.clear();
  m_triangleBatch.clear();
  m_triangleCornerStart.clear();
  m_leafTriangleBatch.clear();
  m_leafTriangleCornerStart.clear();
  m_triangleCount = 0;
  m_indexedTriangles = true;

  const size_t vertexCount = positions.size() / 3;
  if (vertexCount == 0 || indices.size() < 3)
    return;

  const size_t triEstimate = indices.size() / 3;
  BuildScratch scratch;
  const float *const posData = positions.data();
  const quint32 *const indexData = indices.data();

  if (triEstimate >= kParallelBuildThreshold) {
    scratch.tris.resize(triEstimate);
    m_triangleOrder.resize(triEstimate);
    std::atomic<bool> anyInvalid{false};

    parallelForChunks(triEstimate, workerThreadCount(),
                      [&](unsigned int, unsigned int, size_t b, size_t e) {
                        for (size_t tri = b; tri < e; ++tri) {
                          const size_t t = tri * 3;
                          const quint32 ia = indexData[t];
                          const quint32 ib = indexData[t + 1];
                          const quint32 ic = indexData[t + 2];
                          if (size_t(ia) >= vertexCount || size_t(ib) >= vertexCount
                              || size_t(ic) >= vertexCount) {
                            m_triangleOrder[tri] = -1;
                            anyInvalid.store(true, std::memory_order_relaxed);
                            continue;
                          }
                          const float *const pa = posData + size_t(ia) * 3;
                          const float *const pb = posData + size_t(ib) * 3;
                          const float *const pc = posData + size_t(ic) * 3;
                          const float ax = pa[0], ay = pa[1], az = pa[2];
                          const float bx = pb[0], by = pb[1], bz = pb[2];
                          const float cx = pc[0], cy = pc[1], cz = pc[2];
                          if (!std::isfinite(ax) || !std::isfinite(ay) || !std::isfinite(az)
                              || !std::isfinite(bx) || !std::isfinite(by) || !std::isfinite(bz)
                              || !std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(cz)) {
                            m_triangleOrder[tri] = -1;
                            anyInvalid.store(true, std::memory_order_relaxed);
                            continue;
                          }

                          TriInfo info;
                          info.bounds.extend(ax, ay, az);
                          info.bounds.extend(bx, by, bz);
                          info.bounds.extend(cx, cy, cz);
                          info.centroid = {(ax + bx + cx) * (1.0f / 3.0f),
                                           (ay + by + cy) * (1.0f / 3.0f),
                                           (az + bz + cz) * (1.0f / 3.0f)};
                          scratch.tris[tri] = info;
                          m_triangleOrder[tri] = int(tri);
                        }
                      });

    if (anyInvalid.load(std::memory_order_acquire)) {
      // Valid input has cornerStart == 3 * ordinal. Keep an explicit lookup
      // only when filtering breaks that identity.
      m_triangleCornerStart.reserve(triEstimate);
      size_t writeIdx = 0;
      for (size_t tri = 0; tri < triEstimate; ++tri) {
        if (m_triangleOrder[tri] < 0)
          continue;
        if (writeIdx != tri)
          scratch.tris[writeIdx] = scratch.tris[tri];
        m_triangleCornerStart.push_back(int(tri * 3));
        m_triangleOrder[writeIdx] = int(writeIdx);
        ++writeIdx;
      }
      scratch.tris.resize(writeIdx);
      m_triangleOrder.resize(writeIdx);
    }
  } else {
    scratch.tris.reserve(triEstimate);
    m_triangleCornerStart.reserve(triEstimate);
    m_triangleOrder.reserve(triEstimate);

    for (size_t t = 0; t + 2 < indices.size(); t += 3) {
      const quint32 ia = indexData[t];
      const quint32 ib = indexData[t + 1];
      const quint32 ic = indexData[t + 2];
      if (size_t(ia) >= vertexCount || size_t(ib) >= vertexCount
          || size_t(ic) >= vertexCount)
        continue;
      const float *const pa = posData + size_t(ia) * 3;
      const float *const pb = posData + size_t(ib) * 3;
      const float *const pc = posData + size_t(ic) * 3;
      const float ax = pa[0], ay = pa[1], az = pa[2];
      const float bx = pb[0], by = pb[1], bz = pb[2];
      const float cx = pc[0], cy = pc[1], cz = pc[2];
      if (!std::isfinite(ax) || !std::isfinite(ay) || !std::isfinite(az)
          || !std::isfinite(bx) || !std::isfinite(by) || !std::isfinite(bz)
          || !std::isfinite(cx) || !std::isfinite(cy) || !std::isfinite(cz))
        continue;

      TriInfo info;
      info.bounds.extend(ax, ay, az);
      info.bounds.extend(bx, by, bz);
      info.bounds.extend(cx, cy, cz);
      info.centroid = {(ax + bx + cx) * (1.0f / 3.0f),
                       (ay + by + cy) * (1.0f / 3.0f),
                       (az + bz + cz) * (1.0f / 3.0f)};

      const int ordinal = int(scratch.tris.size());
      scratch.tris.push_back(info);
      m_triangleCornerStart.push_back(int(t));
      m_triangleOrder.push_back(ordinal);
    }
  }

  m_triangleCount = int(scratch.tris.size());
  if (m_triangleCount == 0)
    return;

  buildFromScratch(scratch, /*buildBatchLookup=*/false);

  // The permutation now lives in the leaf array.
  std::vector<int>().swap(m_triangleCornerStart);
}

bool PickingRaycaster::pickPositions(const QVector3D &localOrigin,
                                     const QVector3D &localDirection,
                                     const std::vector<float> &positions,
                                     const std::vector<quint32> &indices,
                                     float maxLocalT,
                                     float &outLocalT,
                                     QVector3D *outLocalNormal) const
{
  if (!isValid() || positions.empty() || indices.size() < 3)
    return false;
  if (!PickingPrimitives::isFiniteVec(localOrigin)
      || !PickingPrimitives::isFiniteVec(localDirection)
      || localDirection.lengthSquared() <= 1e-12f)
    return false;

  const QVector3D direction = localDirection.normalized();
  float bestT = maxLocalT;
  int bestCornerStart = -1;
  bool found = false;

  const float *const posBase = positions.data();
  const quint32 *const indexBase = indices.data();
  visitLeaves(localOrigin, direction, bestT, [&](int first, int end) {
    for (int k = first; k < end; ++k) {
      const int cornerStart = m_leafTriangleCornerStart[size_t(k)];
      const size_t ia = size_t(indexBase[cornerStart]) * 3;
      const size_t ib = size_t(indexBase[cornerStart + 1]) * 3;
      const size_t ic = size_t(indexBase[cornerStart + 2]) * 3;
      const PrepareSceneData::ModelVertex a{
          posBase[ia], posBase[ia + 1], posBase[ia + 2], 0, 0, 0, 1};
      const PrepareSceneData::ModelVertex b{
          posBase[ib], posBase[ib + 1], posBase[ib + 2], 0, 0, 0, 1};
      const PrepareSceneData::ModelVertex c{
          posBase[ic], posBase[ic + 1], posBase[ic + 2], 0, 0, 0, 1};
      float tTriangle = 0.0f;
      if (!rayTriangleFast(localOrigin, direction, a, b, c, tTriangle))
        continue;
      if (tTriangle < bestT) {
        bestT = tTriangle;
        bestCornerStart = cornerStart;
        found = true;
      }
    }
  });

  if (found) {
    outLocalT = bestT;
    if (outLocalNormal) {
      const size_t ia = size_t(indexBase[bestCornerStart]) * 3;
      const size_t ib = size_t(indexBase[bestCornerStart + 1]) * 3;
      const size_t ic = size_t(indexBase[bestCornerStart + 2]) * 3;
      const QVector3D va(posBase[ia], posBase[ia + 1], posBase[ia + 2]);
      const QVector3D vb(posBase[ib], posBase[ib + 1], posBase[ib + 2]);
      const QVector3D vc(posBase[ic], posBase[ic + 1], posBase[ic + 2]);
      QVector3D n = QVector3D::crossProduct(vb - va, vc - va);
      *outLocalNormal = (n.lengthSquared() > 1e-12f) ? n.normalized() : QVector3D();
    }
  }
  return found;
}
