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

namespace
{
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
  return std::min(8u, std::max(1u, hw));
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

  std::vector<std::thread> workers;
  workers.reserve(threads - 1);
  const size_t chunk = (count + threads - 1) / threads;
  for (unsigned int t = 1; t < threads; ++t) {
    const size_t begin = size_t(t) * chunk;
    if (begin >= count)
      break;
    const size_t end = std::min(count, begin + chunk);
    workers.emplace_back([t, threads, begin, end, &fn]() {
      fn(t, threads, begin, end);
    });
  }
  const size_t mainEnd = std::min(count, chunk);
  fn(0u, threads, size_t(0), mainEnd);
  for (std::thread &w : workers)
    w.join();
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
      std::vector<int> localLeftCounts(threads, 0);
      std::vector<size_t> chunkStarts(threads, 0);
      std::vector<size_t> chunkEnds(threads, 0);
      unsigned int actualThreads = 0;
      {
        const unsigned int used = std::min<unsigned int>(
            threads, static_cast<unsigned int>(std::max(1, count / 4096)));
        actualThreads = used;
        const size_t step = (size_t(count) + used - 1) / used;
        std::vector<std::thread> workers;
        workers.reserve(used > 0 ? used - 1 : 0);
        for (unsigned int t = 0; t < used; ++t) {
          const size_t b = size_t(t) * step;
          if (b >= size_t(count)) {
            actualThreads = t;
            break;
          }
          const size_t e = std::min(size_t(count), b + step);
          chunkStarts[t] = b;
          chunkEnds[t] = e;
          if (t > 0) {
            workers.emplace_back([&, t, b, e]() {
              int c = 0;
              for (size_t i = b; i < e; ++i) {
                if (tris[orderData[size_t(first) + i]].centroid[bestAxis] < plane)
                  ++c;
              }
              localLeftCounts[t] = c;
            });
          }
        }
        int c0 = 0;
        for (size_t i = chunkStarts[0]; i < chunkEnds[0]; ++i) {
          if (tris[orderData[size_t(first) + i]].centroid[bestAxis] < plane)
            ++c0;
        }
        localLeftCounts[0] = c0;
        for (std::thread &w : workers)
          w.join();
      }

      int totalLeft = 0;
      for (unsigned int t = 0; t < actualThreads; ++t)
        totalLeft += localLeftCounts[t];
      leftCount = totalLeft;

      if (totalLeft > 0 && totalLeft < count) {
        std::vector<size_t> leftOff(actualThreads, 0);
        std::vector<size_t> rightOff(actualThreads, 0);
        size_t curL = 0;
        size_t curR = size_t(totalLeft);
        for (unsigned int t = 0; t < actualThreads; ++t) {
          const size_t n = chunkEnds[t] - chunkStarts[t];
          leftOff[t] = curL;
          rightOff[t] = curR;
          curL += size_t(localLeftCounts[t]);
          curR += (n - size_t(localLeftCounts[t]));
        }

        std::vector<std::thread> workers;
        workers.reserve(actualThreads > 0 ? actualThreads - 1 : 0);
        auto scatterRange = [&](unsigned int t) {
          size_t lo = leftOff[t];
          size_t ro = rightOff[t];
          for (size_t i = chunkStarts[t]; i < chunkEnds[t]; ++i) {
            const int ord = orderData[size_t(first) + i];
            if (tris[ord].centroid[bestAxis] < plane)
              parallelTmp[lo++] = ord;
            else
              parallelTmp[ro++] = ord;
          }
        };
        for (unsigned int t = 1; t < actualThreads; ++t)
          workers.emplace_back(scatterRange, t);
        scatterRange(0);
        for (std::thread &w : workers)
          w.join();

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
  std::vector<TriInfo> tris;
  std::vector<int> parallelTmp;
};

struct PickingRaycaster::FrontierTask
{
  int first = 0;
  int count = 0;
  int depth = 0;
  int parentNodeIdx = 0;
  bool isRightChild = false;
};

int PickingRaycaster::buildRangeLocal(const BuildScratch &scratch,
                                      int *orderData,
                                      std::vector<Node> &outNodes,
                                      int first,
                                      int count,
                                      int depth)
{
  const int nodeIndex = int(outNodes.size());
  outNodes.emplace_back();

  if (count <= kMaxLeafSize || depth >= kMaxDepth) {
    const Bounds leafBounds = computeNodeBoundsOnly(scratch.tris.data(), orderData, first, count);
    Node &node = outNodes[size_t(nodeIndex)];
    node.minX = leafBounds.minX;
    node.minY = leafBounds.minY;
    node.minZ = leafBounds.minZ;
    node.maxX = leafBounds.maxX;
    node.maxY = leafBounds.maxY;
    node.maxZ = leafBounds.maxZ;
    node.firstChildOrTriangle = first;
    node.secondChildOrZero = 0;
    node.triangleCount = count;
    return nodeIndex;
  }

  Bounds nodeBounds;
  const int leftCount = chooseAndPartitionSplit(
      scratch.tris.data(), orderData, first, count, 1u, nullptr, nodeBounds);

  {
    Node &node = outNodes[size_t(nodeIndex)];
    node.minX = nodeBounds.minX;
    node.minY = nodeBounds.minY;
    node.minZ = nodeBounds.minZ;
    node.maxX = nodeBounds.maxX;
    node.maxY = nodeBounds.maxY;
    node.maxZ = nodeBounds.maxZ;
    node.triangleCount = 0;
  }

  const int leftChild = buildRangeLocal(
      scratch, orderData, outNodes, first, leftCount, depth + 1);
  const int rightChild = buildRangeLocal(
      scratch, orderData, outNodes, first + leftCount, count - leftCount, depth + 1);
  outNodes[size_t(nodeIndex)].firstChildOrTriangle = leftChild;
  outNodes[size_t(nodeIndex)].secondChildOrZero = rightChild;
  return nodeIndex;
}

void PickingRaycaster::buildFromScratch(BuildScratch &scratch, bool buildBatchLookup)
{
  const unsigned int threads = workerThreadCount();
  if (m_triangleCount < kParallelBuildThreshold || threads <= 1) {
    m_nodes.reserve(size_t(m_triangleCount / 3 + 64));
    buildRangeLocal(scratch, m_triangleOrder.data(), m_nodes, 0, m_triangleCount, 0);

    m_leafTriangleCornerStart.resize(size_t(m_triangleCount));
    if (buildBatchLookup) {
      m_leafTriangleBatch.resize(size_t(m_triangleCount));
      for (int k = 0; k < m_triangleCount; ++k) {
        const int ordinal = m_triangleOrder[size_t(k)];
        m_leafTriangleBatch[size_t(k)] = m_triangleBatch[size_t(ordinal)];
        m_leafTriangleCornerStart[size_t(k)] = m_triangleCornerStart[size_t(ordinal)];
      }
    } else {
      for (int k = 0; k < m_triangleCount; ++k) {
        const int ordinal = m_triangleOrder[size_t(k)];
        m_leafTriangleCornerStart[size_t(k)] = m_triangleCornerStart[size_t(ordinal)];
      }
    }
    return;
  }

  // Phase 1: Expand top tree to collect balanced disjoint subtree tasks.
  const int parallelThreshold = std::max(8192, m_triangleCount / int(threads * 8));
  if (m_triangleCount >= kParallelPartitionThreshold)
    scratch.parallelTmp.resize(size_t(m_triangleCount));
  m_nodes.reserve(size_t(m_triangleCount / 3 + 256));

  std::vector<FrontierTask> tasks;
  tasks.reserve(128);

  auto expandTop = [&](auto &self, int first, int count, int depth) -> int {
    const int nodeIndex = int(m_nodes.size());
    m_nodes.emplace_back();

    if (count <= kMaxLeafSize || depth >= kMaxDepth) {
      const Bounds leafBounds =
          computeNodeBoundsOnly(scratch.tris.data(), m_triangleOrder.data(), first, count);
      Node &node = m_nodes[size_t(nodeIndex)];
      node.minX = leafBounds.minX;
      node.minY = leafBounds.minY;
      node.minZ = leafBounds.minZ;
      node.maxX = leafBounds.maxX;
      node.maxY = leafBounds.maxY;
      node.maxZ = leafBounds.maxZ;
      node.firstChildOrTriangle = first;
      node.secondChildOrZero = 0;
      node.triangleCount = count;
      return nodeIndex;
    }

    Bounds nodeBounds;
    const int leftCount = chooseAndPartitionSplit(
        scratch.tris.data(), m_triangleOrder.data(), first, count,
        threads, scratch.parallelTmp.empty() ? nullptr : scratch.parallelTmp.data(),
        nodeBounds);

    {
      Node &node = m_nodes[size_t(nodeIndex)];
      node.minX = nodeBounds.minX;
      node.minY = nodeBounds.minY;
      node.minZ = nodeBounds.minZ;
      node.maxX = nodeBounds.maxX;
      node.maxY = nodeBounds.maxY;
      node.maxZ = nodeBounds.maxZ;
      node.triangleCount = 0;
    }

    const int nextDepth = depth + 1;
    const int rightCount = count - leftCount;

    if (leftCount <= kMaxLeafSize || nextDepth >= kMaxDepth) {
      const int leftChild = self(self, first, leftCount, nextDepth);
      m_nodes[size_t(nodeIndex)].firstChildOrTriangle = leftChild;
    } else if (leftCount <= parallelThreshold || nextDepth >= kFrontierMaxDepth) {
      tasks.push_back(FrontierTask{first, leftCount, nextDepth, nodeIndex, false});
    } else {
      const int leftChild = self(self, first, leftCount, nextDepth);
      m_nodes[size_t(nodeIndex)].firstChildOrTriangle = leftChild;
    }

    if (rightCount <= kMaxLeafSize || nextDepth >= kMaxDepth) {
      const int rightChild = self(self, first + leftCount, rightCount, nextDepth);
      m_nodes[size_t(nodeIndex)].secondChildOrZero = rightChild;
    } else if (rightCount <= parallelThreshold || nextDepth >= kFrontierMaxDepth) {
      tasks.push_back(FrontierTask{first + leftCount, rightCount, nextDepth, nodeIndex, true});
    } else {
      const int rightChild = self(self, first + leftCount, rightCount, nextDepth);
      m_nodes[size_t(nodeIndex)].secondChildOrZero = rightChild;
    }

    return nodeIndex;
  };

  expandTop(expandTop, 0, m_triangleCount, 0);
  // Release partition scratch before parallel subtree allocation to keep RSS flat.
  std::vector<int>().swap(scratch.parallelTmp);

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
    std::vector<std::vector<Node>> workerNodes(activeWorkers);
    std::vector<int> taskWorker(tasks.size(), 0);
    std::vector<int> taskLocalRoot(tasks.size(), 0);
    std::atomic<size_t> nextTask{0};

    auto runWorker = [&](unsigned int workerId) {
      std::vector<Node> &out = workerNodes[workerId];
      out.reserve(size_t(m_triangleCount) / (activeWorkers * 3) + 128);
      for (;;) {
        const size_t seq = nextTask.fetch_add(1, std::memory_order_relaxed);
        if (seq >= taskOrder.size())
          break;
        const int taskIdx = taskOrder[seq];
        const FrontierTask &task = tasks[size_t(taskIdx)];
        const int localRoot = buildRangeLocal(
            scratch, m_triangleOrder.data(), out, task.first, task.count, task.depth);
        taskWorker[size_t(taskIdx)] = int(workerId);
        taskLocalRoot[size_t(taskIdx)] = localRoot;
      }
    };

    std::vector<std::thread> workers;
    workers.reserve(activeWorkers > 0 ? activeWorkers - 1 : 0);
    for (unsigned int w = 1; w < activeWorkers; ++w)
      workers.emplace_back(runWorker, w);
    runWorker(0);
    for (std::thread &w : workers)
      w.join();

    // Phase 3: Merge thread-local node vectors into m_nodes and patch parent links.
    std::vector<int> workerOffsets(activeWorkers, 0);
    size_t totalNodes = m_nodes.size();
    for (unsigned int w = 0; w < activeWorkers; ++w) {
      workerOffsets[w] = int(totalNodes);
      totalNodes += workerNodes[w].size();
    }
    m_nodes.resize(totalNodes);

    for (unsigned int w = 0; w < activeWorkers; ++w) {
      const int offset = workerOffsets[w];
      const std::vector<Node> &src = workerNodes[w];
      for (size_t i = 0; i < src.size(); ++i) {
        Node dst = src[i];
        if (dst.triangleCount == 0) {
          dst.firstChildOrTriangle += offset;
          dst.secondChildOrZero += offset;
        }
        m_nodes[size_t(offset) + i] = dst;
      }
      std::vector<Node>().swap(workerNodes[w]);
    }

    for (size_t ti = 0; ti < tasks.size(); ++ti) {
      const FrontierTask &task = tasks[ti];
      const int globalRoot = workerOffsets[size_t(taskWorker[ti])] + taskLocalRoot[ti];
      if (task.isRightChild)
        m_nodes[size_t(task.parentNodeIdx)].secondChildOrZero = globalRoot;
      else
        m_nodes[size_t(task.parentNodeIdx)].firstChildOrTriangle = globalRoot;
    }
  }

  // Phase 4: Parallel scatter of leaf lookup arrays.
  m_leafTriangleCornerStart.resize(size_t(m_triangleCount));
  if (buildBatchLookup) {
    m_leafTriangleBatch.resize(size_t(m_triangleCount));
    parallelForChunks(size_t(m_triangleCount), threads,
                      [&](unsigned int, unsigned int, size_t b, size_t e) {
                        for (size_t k = b; k < e; ++k) {
                          const int ordinal = m_triangleOrder[k];
                          m_leafTriangleBatch[k] = m_triangleBatch[size_t(ordinal)];
                          m_leafTriangleCornerStart[k] = m_triangleCornerStart[size_t(ordinal)];
                        }
                      });
  } else {
    parallelForChunks(size_t(m_triangleCount), threads,
                      [&](unsigned int, unsigned int, size_t b, size_t e) {
                        for (size_t k = b; k < e; ++k) {
                          const int ordinal = m_triangleOrder[k];
                          m_leafTriangleCornerStart[k] = m_triangleCornerStart[size_t(ordinal)];
                        }
                      });
  }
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
        std::vector<uint8_t> validMask(batchTris, 1);
        std::atomic<bool> anyInvalid{false};

        parallelForChunks(
            batchTris, workerThreadCount(),
            [&](unsigned int, unsigned int, size_t b, size_t e) {
              for (size_t tri = b; tri < e; ++tri) {
                const int t = batch.firstIndex + int(tri * 3);
                const quint32 ia = indexBase[t];
                const quint32 ib = indexBase[t + 1];
                const quint32 ic = indexBase[t + 2];
                if (int(ia) >= vertexCount || int(ib) >= vertexCount
                    || int(ic) >= vertexCount) {
                  validMask[tri] = 0;
                  anyInvalid.store(true, std::memory_order_relaxed);
                  continue;
                }
                const PrepareSceneData::ModelVertex &a = vertBase[int(ia)];
                const PrepareSceneData::ModelVertex &bV = vertBase[int(ib)];
                const PrepareSceneData::ModelVertex &c = vertBase[int(ic)];
                if (!std::isfinite(a.x) || !std::isfinite(a.y) || !std::isfinite(a.z)
                    || !std::isfinite(bV.x) || !std::isfinite(bV.y) || !std::isfinite(bV.z)
                    || !std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z)) {
                  validMask[tri] = 0;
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
            if (!validMask[tri])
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
        if (int(ia) >= vertexCount || int(ib) >= vertexCount
            || int(ic) >= vertexCount)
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

  // PERF (pick_ray): every node's AABB is tested exactly once. The previous
  // traversal re-tested each child at pop time even though it had already
  // been tested (and bestT-culled) when pushed, doubling the AABB work per
  // internal node. The pop-time re-check only ever skipped subtrees whose
  // entry distance already exceeded the then-current bestT -- they hold no
  // closer triangle -- so dropping it changes the visited set, never the
  // nearest hit. Bounds are finite by construction (build() admits only
  // finite triangles) and the ray was validated above, so the unchecked
  // fast twin is exact here.
  const Node &root = m_nodes.front();
  float tRoot = 0.0f;
  if (!rayAABBFast(rayOrigin, direction, root.minX, root.minY, root.minZ,
                   root.maxX, root.maxY, root.maxZ, tRoot))
    return {};

  // Near-child-first ordered traversal; the kMaxDepth cap bounds the stack
  // occupancy to kMaxDepth + 1 entries.
  std::array<int, kMaxDepth + 2> stack;
  int stackTop = 0;
  stack[stackTop++] = 0;

  // Hoisted base pointers: the lists are fixed for the duration of the pick
  // (same lists the tree was built from) and the leaf loop is the hot path.
  const PrepareSceneData::ModelVertex *const vertexBase = vertices.constData();
  const PrepareSceneData::ModelBatch *const batchBase = batches.constData();

  while (stackTop > 0) {
    const Node &node = m_nodes[stack[--stackTop]];

    if (node.triangleCount > 0) {
      const int end = node.firstChildOrTriangle + node.triangleCount;
      if (m_indexedTriangles) {
        // FIX-5M: leaf slots locate triangles in the caller's corner-index
        // stream; the three corners dereference through it.
        const quint32 *const indexBase = indices.constData();
        for (int k = node.firstChildOrTriangle; k < end; ++k) {
          const int cornerStart = m_leafTriangleCornerStart[size_t(k)];
          const quint32 ia = indexBase[cornerStart];
          const quint32 ib = indexBase[cornerStart + 1];
          const quint32 ic = indexBase[cornerStart + 2];
          float tTriangle = 0.0f;
          if (!rayTriangleFast(rayOrigin, direction,
                               vertexBase[int(ia)],
                               vertexBase[int(ib)],
                               vertexBase[int(ic)],
                               tTriangle))
            continue;
          if (tTriangle < bestT) {
            const PrepareSceneData::ModelBatch &batch =
                batchBase[m_leafTriangleBatch[size_t(k)]];
            bestT = tTriangle;
            bestHit.sourceObjectIndex = batch.sourceObjectIndex;
            bestHit.volumeIndex = batch.volumeIndex;
            bestHit.instanceIndex = batch.instanceIndex;
            bestHit.distance = tTriangle;
            bestHit.position = rayOrigin + direction * tTriangle;
            const auto &va = vertexBase[int(ia)];
            const auto &vb = vertexBase[int(ib)];
            const auto &vc = vertexBase[int(ic)];
            bestHit.normal = PickingPrimitives::facingNormal(va, vb, vc, direction);
          }
        }
        continue;
      }
      for (int k = node.firstChildOrTriangle; k < end; ++k) {
        // Leaf slots address the pre-permuted slot-ordered arrays directly.
        const int vertexIndex = m_leafTriangleCornerStart[size_t(k)];
        float tTriangle = 0.0f;
        if (!rayTriangleFast(rayOrigin, direction,
                             vertexBase[vertexIndex],
                             vertexBase[vertexIndex + 1],
                             vertexBase[vertexIndex + 2],
                             tTriangle))
          continue;
        if (tTriangle < bestT) {
          const PrepareSceneData::ModelBatch &batch =
              batchBase[m_leafTriangleBatch[size_t(k)]];
          bestT = tTriangle;
          bestHit.sourceObjectIndex = batch.sourceObjectIndex;
          bestHit.volumeIndex = batch.volumeIndex;
          bestHit.instanceIndex = batch.instanceIndex;
          bestHit.distance = tTriangle;
          bestHit.position = rayOrigin + direction * tTriangle;
          const auto &va = vertexBase[vertexIndex];
          const auto &vb = vertexBase[vertexIndex + 1];
          const auto &vc = vertexBase[vertexIndex + 2];
          bestHit.normal = PickingPrimitives::facingNormal(va, vb, vc, direction);
        }
      }
      continue;
    }

    const int left = node.firstChildOrTriangle;
    const int right = node.secondChildOrZero;
    const Node &leftNode = m_nodes[left];
    const Node &rightNode = m_nodes[right];
    float tLeft = 0.0f;
    float tRight = 0.0f;
    const bool hitLeft = rayAABBFast(rayOrigin, direction,
                                     leftNode.minX, leftNode.minY, leftNode.minZ,
                                     leftNode.maxX, leftNode.maxY, leftNode.maxZ,
                                     tLeft)
        && tLeft <= bestT;
    const bool hitRight = rayAABBFast(rayOrigin, direction,
                                      rightNode.minX, rightNode.minY, rightNode.minZ,
                                      rightNode.maxX, rightNode.maxY, rightNode.maxZ,
                                      tRight)
        && tRight <= bestT;
    if (!hitLeft && !hitRight)
      continue;
    // Push the farther child first so the nearer one is tested first.
    if (hitLeft && hitRight && tLeft > tRight) {
      stack[stackTop++] = left;
      stack[stackTop++] = right;
    } else if (hitLeft && hitRight) {
      stack[stackTop++] = right;
      stack[stackTop++] = left;
    } else {
      stack[stackTop++] = hitLeft ? left : right;
    }
  }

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
    m_triangleCornerStart.resize(triEstimate);
    m_triangleOrder.resize(triEstimate);
    std::vector<uint8_t> validMask(triEstimate, 1);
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
                            validMask[tri] = 0;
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
                            validMask[tri] = 0;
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
                          m_triangleCornerStart[tri] = int(t);
                          m_triangleOrder[tri] = int(tri);
                        }
                      });

    if (anyInvalid.load(std::memory_order_acquire)) {
      size_t writeIdx = 0;
      for (size_t tri = 0; tri < triEstimate; ++tri) {
        if (!validMask[tri])
          continue;
        if (writeIdx != tri) {
          scratch.tris[writeIdx] = scratch.tris[tri];
          m_triangleCornerStart[writeIdx] = m_triangleCornerStart[tri];
        }
        m_triangleOrder[writeIdx] = int(writeIdx);
        ++writeIdx;
      }
      scratch.tris.resize(writeIdx);
      m_triangleCornerStart.resize(writeIdx);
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

  // Free intermediate build-order arrays; traversal reads only leaf arrays.
  std::vector<int>().swap(m_triangleOrder);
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

  const Node &root = m_nodes.front();
  float tRoot = 0.0f;
  if (!rayAABBFast(localOrigin, direction, root.minX, root.minY, root.minZ,
                   root.maxX, root.maxY, root.maxZ, tRoot)
      || tRoot > bestT)
    return false;

  std::array<int, kMaxDepth + 2> stack;
  int stackTop = 0;
  stack[stackTop++] = 0;

  const float *const posBase = positions.data();
  const quint32 *const indexBase = indices.data();

  while (stackTop > 0) {
    const Node &node = m_nodes[size_t(stack[--stackTop])];

    if (node.triangleCount > 0) {
      const int end = node.firstChildOrTriangle + node.triangleCount;
      for (int k = node.firstChildOrTriangle; k < end; ++k) {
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
      continue;
    }

    const int left = node.firstChildOrTriangle;
    const int right = node.secondChildOrZero;
    const Node &leftNode = m_nodes[size_t(left)];
    const Node &rightNode = m_nodes[size_t(right)];
    float tLeft = 0.0f;
    float tRight = 0.0f;
    const bool hitLeft = rayAABBFast(localOrigin, direction,
                                     leftNode.minX, leftNode.minY, leftNode.minZ,
                                     leftNode.maxX, leftNode.maxY, leftNode.maxZ,
                                     tLeft)
        && tLeft <= bestT;
    const bool hitRight = rayAABBFast(localOrigin, direction,
                                      rightNode.minX, rightNode.minY, rightNode.minZ,
                                      rightNode.maxX, rightNode.maxY, rightNode.maxZ,
                                      tRight)
        && tRight <= bestT;
    if (!hitLeft && !hitRight)
      continue;
    if (hitLeft && hitRight && tLeft > tRight) {
      stack[stackTop++] = left;
      stack[stackTop++] = right;
    } else if (hitLeft && hitRight) {
      stack[stackTop++] = right;
      stack[stackTop++] = left;
    } else {
      stack[stackTop++] = hitLeft ? left : right;
    }
  }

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
