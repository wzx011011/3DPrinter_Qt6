#include "BedSurfaceLayout.h"

#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <limits>

namespace OWzx
{
namespace BedSurfaceLayout
{

QVector<BedSurfaceLayout::TexturedVertex> BedSurfaceLayout::plateQuadVertices(
    const QVector<float> &plateOffsetXs,
    const QVector<float> &plateOffsetZs,
    float bedWidth, float bedDepth,
    float originX, float originY,
    float hoverY)
{
  QVector<TexturedVertex> quads;
  const int plateCount = std::min(plateOffsetXs.size(), plateOffsetZs.size());
  if (plateCount <= 0 || bedWidth <= 0.0f || bedDepth <= 0.0f)
    return quads;

  quads.reserve(plateCount * 6);
  for (int p = 0; p < plateCount; ++p) {
    const float left = originX + plateOffsetXs.at(p);
    const float top = originY + plateOffsetZs.at(p);
    const float right = left + bedWidth;
    const float bottom = top + bedDepth;
    // v grows with the bed's +depth axis (image top edge maps to the bed's
    // top edge -- the QRhi upload convention the single-plate quad used).
    const auto append = [&quads, hoverY](float x, float z, float u, float v) {
      quads.append(TexturedVertex{x, hoverY, z, u, v});
    };
    append(left,  top,    0.0f, 0.0f);
    append(right, top,    1.0f, 0.0f);
    append(right, bottom, 1.0f, 1.0f);
    append(left,  top,    0.0f, 0.0f);
    append(right, bottom, 1.0f, 1.0f);
    append(left,  bottom, 0.0f, 1.0f);
  }
  return quads;
}

quint64 BedSurfaceLayout::bedModelBakeKey(qint64 bedModelGeneration, int plateCount,
                                          float bedWidth, float bedDepth,
                                          float originX, float originY)
{
  // FNV-1a over the raw bytes of every layout input (bit-exact -- float
  // bitwise identity is the semantics we want: a resize re-bakes, a no-op
  // setter round-trip does not).
  quint64 hash = 1469598103934665603ull;
  const auto mix = [&hash](const void *data, size_t bytes) {
    const unsigned char *p = static_cast<const unsigned char *>(data);
    for (size_t i = 0; i < bytes; ++i) {
      hash ^= p[i];
      hash *= 1099511628211ull;
    }
  };
  mix(&bedModelGeneration, sizeof(bedModelGeneration));
  mix(&plateCount, sizeof(plateCount));
  mix(&bedWidth, sizeof(bedWidth));
  mix(&bedDepth, sizeof(bedDepth));
  mix(&originX, sizeof(originX));
  mix(&originY, sizeof(originY));
  return hash;
}

bool BedSurfaceLayout::shouldRebakeBedModel(quint64 residentKey, quint64 incomingKey)
{
  // 0 = nothing resident (first upload, GPU reset, stream dropped).
  return residentKey == 0 || residentKey != incomingKey;
}

BedSurfaceLayout::BakedBedModel BedSurfaceLayout::bakeBedModelForPlates(
    const QVector<float> &basePositions,
    int plateCount,
    float bedWidth, float bedDepth,
    float originX, float originY,
    const QVector<float> &plateOffsetXs,
    const QVector<float> &plateOffsetZs)
{
  BakedBedModel baked;
  const int vertexCount = basePositions.size() / 3;
  if (vertexCount <= 0 || plateCount <= 0)
    return baked;

  // Upstream Bed3D::update_model_offset: the model is CENTERED on the bed
  // (assemble_transform at the extended bounding-box center) and sits 0.41 +
  // GROUND_Z below the bed plane. The raw bbox is computed once; every plate
  // copy re-uses it.
  float rawMinX = std::numeric_limits<float>::max();
  float rawMaxX = std::numeric_limits<float>::lowest();
  float rawMinZ = std::numeric_limits<float>::max();
  float rawMaxZ = std::numeric_limits<float>::lowest();
  for (int i = 0; i < vertexCount; ++i) {
    rawMinX = std::min(rawMinX, basePositions.at(i * 3 + 0));
    rawMaxX = std::max(rawMaxX, basePositions.at(i * 3 + 0));
    rawMinZ = std::min(rawMinZ, basePositions.at(i * 3 + 2));
    rawMaxZ = std::max(rawMaxZ, basePositions.at(i * 3 + 2));
  }

  baked.plateFirstVertex.reserve(plateCount);
  baked.plateVertexCount.reserve(plateCount);
  const int copies = std::min(plateCount,
                              int(std::min(plateOffsetXs.size(), plateOffsetZs.size())));
  for (int p = 0; p < copies; ++p) {
    const float plateCenterX = originX + plateOffsetXs.at(p) + bedWidth * 0.5f;
    const float plateCenterZ = originY + plateOffsetZs.at(p) + bedDepth * 0.5f;
    const float offsetX = plateCenterX - (rawMinX + rawMaxX) * 0.5f;
    const float offsetZ = plateCenterZ - (rawMinZ + rawMaxZ) * 0.5f;
    constexpr float kOffsetY = -0.44f;
    constexpr float kFrameR = 0.255f;
    constexpr float kFrameG = 0.255f;
    constexpr float kFrameB = 0.283f;
    constexpr float kFrameA = 1.0f;

    baked.plateFirstVertex.append(baked.vertices.size() / 7);
    baked.plateVertexCount.append(vertexCount);
    for (int i = 0; i < vertexCount; ++i) {
      baked.vertices.append(basePositions.at(i * 3 + 0) + offsetX);
      baked.vertices.append(basePositions.at(i * 3 + 1) + kOffsetY);
      baked.vertices.append(basePositions.at(i * 3 + 2) + offsetZ);
      baked.vertices.append(kFrameR);
      baked.vertices.append(kFrameG);
      baked.vertices.append(kFrameB);
      baked.vertices.append(kFrameA);
    }
  }

  // Flat per-face normals for the lit pipeline (same layout as the model
  // mesh normal stream): identical per plate copy, so recompute per copy
  // from the baked positions (keeps the helper self-contained).
  const int copyVertexCount = baked.vertices.size() / 7;
  baked.normals.resize(copyVertexCount * 3);
  for (int p = 0; p < copies; ++p) {
    const int first = baked.plateFirstVertex.at(p);
    const int tris = vertexCount / 3;
    for (int t = 0; t < tris; ++t) {
      const int base = (first + t * 3) * 7;
      const float ax = baked.vertices.at(base + 0);
      const float ay = baked.vertices.at(base + 1);
      const float az = baked.vertices.at(base + 2);
      const float ux = baked.vertices.at(base + 7 + 0) - ax;
      const float uy = baked.vertices.at(base + 7 + 1) - ay;
      const float uz = baked.vertices.at(base + 7 + 2) - az;
      const float wx = baked.vertices.at(base + 14 + 0) - ax;
      const float wy = baked.vertices.at(base + 14 + 1) - ay;
      const float wz = baked.vertices.at(base + 14 + 2) - az;
      float nx = uy * wz - uz * wy;
      float ny = uz * wx - ux * wz;
      float nz = ux * wy - uy * wx;
      const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
      if (len > 1e-9f) {
        nx /= len; ny /= len; nz /= len;
      } else {
        nx = 0.0f; ny = 1.0f; nz = 0.0f;
      }
      const int nBase = (first + t * 3) * 3;
      for (int k = 0; k < 3; ++k) {
        baked.normals[nBase + k * 3 + 0] = nx;
        baked.normals[nBase + k * 3 + 1] = ny;
        baked.normals[nBase + k * 3 + 2] = nz;
      }
    }
  }
  return baked;
}

} // namespace BedSurfaceLayout
} // namespace OWzx
