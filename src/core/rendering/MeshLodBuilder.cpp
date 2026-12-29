#include "MeshLodBuilder.h"
#include "core/util/ScratchVector.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace OWzx
{
namespace
{

constexpr size_t kMinLod1IndexCount = 450000; // 150k triangles

size_t nextPow2AtLeast64(size_t n)
{
  size_t cap = 64;
  while (cap < n)
    cap <<= 1;
  return cap;
}

uint64_t hashCellKey(uint64_t key)
{
  key ^= key >> 33;
  key *= 0xff51afd7ed558ccdULL;
  key ^= key >> 33;
  key *= 0xc4ceb9fe1a85ec53ULL;
  key ^= key >> 33;
  return key;
}

} // namespace

std::vector<quint32> buildSpatialGridLod1(
    const std::vector<float> &positions,
    const std::vector<quint32> &indices,
    const PrepareSceneData::ModelBounds &bounds,
    quint32 targetTriangles)
{
  const size_t vcount = positions.size() / 3;
  if (vcount < 16 || indices.size() < kMinLod1IndexCount || (indices.size() % 3) != 0)
    return {};

  const float dx = std::max(0.0f, bounds.maxX - bounds.minX);
  const float dy = std::max(0.0f, bounds.maxY - bounds.minY);
  const float dz = std::max(0.0f, bounds.maxZ - bounds.minZ);
  const float maxExtent = std::max({dx, dy, dz});
  if (!(maxExtent > 1e-5f) || !std::isfinite(maxExtent))
    return {};

  // Isotropic grid resolution sized so closed surfaces yield ~targetTriangles clustered tris.
  const int gridDim = std::clamp(
      int(std::sqrt(double(std::max<quint32>(targetTriangles, 8192u)) * 0.5 / 3.2)),
      48, 220);
  const float cellSize = maxExtent / float(gridDim);
  const float invCellSize = float(gridDim) / maxExtent;

  struct CellRec
  {
    uint64_t key = 0;
    quint32 repVertex = 0;
    float bestDistSq = std::numeric_limits<float>::max();
  };

  size_t tableCap = nextPow2AtLeast64(
      std::min<size_t>(vcount, size_t(targetTriangles)) * 2 + 64);
  size_t tableMask = tableCap - 1;
  std::vector<int32_t> buckets(tableCap, -1);
  std::vector<CellRec> cells;
  cells.reserve(std::min<size_t>(vcount, size_t(targetTriangles) + 1024));
  ScratchVector<quint32> vertRemap(vcount);

  auto rehash = [&](size_t newCap) {
    buckets.assign(newCap, -1);
    tableCap = newCap;
    tableMask = newCap - 1;
    for (int32_t cellIdx = 0; cellIdx < int32_t(cells.size()); ++cellIdx) {
      size_t slot = size_t(hashCellKey(cells[size_t(cellIdx)].key)) & tableMask;
      while (buckets[slot] >= 0)
        slot = (slot + 1) & tableMask;
      buckets[slot] = cellIdx;
    }
  };

  const float *const pos = positions.data();
  for (size_t vi = 0; vi < vcount; ++vi) {
    const float x = pos[vi * 3 + 0];
    const float y = pos[vi * 3 + 1];
    const float z = pos[vi * 3 + 2];
    const uint32_t cx = uint32_t(std::clamp(int((x - bounds.minX) * invCellSize), 0, 0xFFFFF));
    const uint32_t cy = uint32_t(std::clamp(int((y - bounds.minY) * invCellSize), 0, 0xFFFFF));
    const uint32_t cz = uint32_t(std::clamp(int((z - bounds.minZ) * invCellSize), 0, 0xFFFFF));
    const uint64_t key = (uint64_t(cx) << 40) | (uint64_t(cy) << 20) | uint64_t(cz);

    const float cMidX = bounds.minX + (float(cx) + 0.5f) * cellSize;
    const float cMidY = bounds.minY + (float(cy) + 0.5f) * cellSize;
    const float cMidZ = bounds.minZ + (float(cz) + 0.5f) * cellSize;
    const float ddx = x - cMidX;
    const float ddy = y - cMidY;
    const float ddz = z - cMidZ;
    const float distSq = ddx * ddx + ddy * ddy + ddz * ddz;

    if (cells.size() * 10 >= tableCap * 6)
      rehash(tableCap * 2);

    size_t slot = size_t(hashCellKey(key)) & tableMask;
    int32_t cellIdx = -1;
    for (;;) {
      const int32_t existing = buckets[slot];
      if (existing < 0) {
        cellIdx = int32_t(cells.size());
        cells.push_back(CellRec{key, quint32(vi), distSq});
        buckets[slot] = cellIdx;
        break;
      }
      if (cells[size_t(existing)].key == key) {
        cellIdx = existing;
        if (distSq < cells[size_t(existing)].bestDistSq) {
          cells[size_t(existing)].bestDistSq = distSq;
          cells[size_t(existing)].repVertex = quint32(vi);
        }
        break;
      }
      slot = (slot + 1) & tableMask;
    }
    vertRemap[vi] = quint32(cellIdx);
  }

  std::vector<int32_t>().swap(buckets);

  for (quint32 &cell : vertRemap)
    cell = cells[cell].repVertex;
  const size_t representativeCount = cells.size();
  std::vector<CellRec>().swap(cells);

  std::vector<quint32> lod1;
  lod1.reserve(size_t(targetTriangles) * 3);
  const quint32 *const idxData = indices.data();
  const size_t icount = indices.size();
  for (size_t i = 0; i < icount; i += 3) {
    const quint32 a = idxData[i + 0];
    const quint32 b = idxData[i + 1];
    const quint32 c = idxData[i + 2];
    if (size_t(a) >= vcount || size_t(b) >= vcount || size_t(c) >= vcount)
      continue;
    const quint32 ra = vertRemap[a];
    const quint32 rb = vertRemap[b];
    const quint32 rc = vertRemap[c];
    if (ra != rb && rb != rc && rc != ra) {
      lod1.push_back(ra);
      lod1.push_back(rb);
      lod1.push_back(rc);
    }
  }

  // Only keep LOD1 if clustering materially reduced triangle count (>= 30% savings).
  if (lod1.size() < 3 || lod1.size() >= (indices.size() * 7) / 10)
    return {};

  // FIFO builds four tables proportional to the supplied vertex count.
  // Reuse the remap as a rank table only when clustering at least halves
  // their size. Every chosen representative maps to itself. Ranking those
  // fixed points in source order preserves FIFO's dead-end restart order.
  std::vector<quint32> original;
  if (representativeCount <= vcount / 2) {
    original.reserve(representativeCount);
    for (size_t i = 0; i < vcount; ++i) {
      if (vertRemap[i] == i) {
        vertRemap[i] = quint32(original.size());
        original.push_back(quint32(i));
      }
    }
    for (quint32 &index : lod1)
      index = vertRemap[index];
  }
  ScratchVector<quint32>().swap(vertRemap);
  meshopt_optimizeVertexCacheFifo(
      lod1.data(), lod1.data(), lod1.size(), original.empty() ? vcount : original.size(), 16);
  if (!original.empty()) {
    for (quint32 &index : lod1)
      index = original[index];
  }
  return lod1;
}

} // namespace OWzx
