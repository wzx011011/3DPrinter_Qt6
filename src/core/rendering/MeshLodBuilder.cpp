#include "MeshLodBuilder.h"

#include <meshoptimizer.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace OWzx
{

std::vector<quint32> buildInteractiveLod1(
    const std::vector<float> &positions,
    const std::vector<float> &normals,
    const std::vector<quint32> &indices,
    const PrepareSceneData::ModelBounds &bounds,
    quint32 targetTriangles,
    size_t minIndexCount,
    float targetError)
{
  const size_t vcount = positions.size() / 3;
  if (vcount < 16 || indices.size() < minIndexCount || (indices.size() % 3) != 0)
    return {};

  const float dx = std::max(0.0f, bounds.maxX - bounds.minX);
  const float dy = std::max(0.0f, bounds.maxY - bounds.minY);
  const float dz = std::max(0.0f, bounds.maxZ - bounds.minZ);
  const float maxExtent = std::max({dx, dy, dz});
  if (!(maxExtent > 1e-5f) || !std::isfinite(maxExtent))
    return {};

  // Reject out-of-range indices before handing raw pointers to meshoptimizer.
  for (const quint32 idx : indices) {
    if (size_t(idx) >= vcount)
      return {};
  }

  const size_t targetIndexCount = std::min(
      indices.size(),
      std::max<size_t>(3, size_t(targetTriangles) * 3));
  if (targetIndexCount >= (indices.size() * 7) / 10)
    return {};

  const float clampedError = std::clamp(targetError, 1e-5f, 0.05f);
  constexpr unsigned int kOptions = meshopt_SimplifyLockBorder;

  std::vector<quint32> lod1(indices.size());
  size_t simplifiedCount = 0;

  if (normals.size() == positions.size()) {
    // Protect crease-aware smooth normals alongside XYZ position so thin
    // grooves, knurling, and curved fillets never inherit perpendicular
    // neighbor normals or warp under lighting during camera orbit.
    constexpr float kNormalWeights[3] = {0.5f, 0.5f, 0.5f};
    simplifiedCount = meshopt_simplifyWithAttributes(
        lod1.data(),
        indices.data(),
        indices.size(),
        positions.data(),
        vcount,
        3 * sizeof(float),
        normals.data(),
        3 * sizeof(float),
        kNormalWeights,
        3,
        nullptr,
        targetIndexCount,
        clampedError,
        kOptions,
        nullptr);
  } else {
    simplifiedCount = meshopt_simplify(
        lod1.data(),
        indices.data(),
        indices.size(),
        positions.data(),
        vcount,
        3 * sizeof(float),
        targetIndexCount,
        clampedError,
        kOptions,
        nullptr);
  }

  // Only keep LOD1 if error-bounded simplification achieved >= 30% savings.
  if (simplifiedCount < 3 || simplifiedCount >= (indices.size() * 7) / 10)
    return {};

  lod1.resize(simplifiedCount);
  lod1.shrink_to_fit();

  // Compact active vertex ranks before FIFO cache optimization when LOD1 uses
  // less than half the source vertices so FIFO's internal tables stay compact.
  std::vector<quint32> remap(vcount, std::numeric_limits<quint32>::max());
  std::vector<quint32> original;
  original.reserve(std::min(vcount, simplifiedCount));
  for (const quint32 idx : lod1) {
    if (remap[idx] == std::numeric_limits<quint32>::max()) {
      remap[idx] = quint32(original.size());
      original.push_back(idx);
    }
  }

  if (original.size() <= vcount / 2) {
    for (quint32 &idx : lod1)
      idx = remap[idx];
    std::vector<quint32>().swap(remap);
    meshopt_optimizeVertexCacheFifo(
        lod1.data(), lod1.data(), lod1.size(), original.size(), 16);
    for (quint32 &idx : lod1)
      idx = original[idx];
  } else {
    std::vector<quint32>().swap(remap);
    std::vector<quint32>().swap(original);
    meshopt_optimizeVertexCacheFifo(
        lod1.data(), lod1.data(), lod1.size(), vcount, 16);
  }
  return lod1;
}

} // namespace OWzx
