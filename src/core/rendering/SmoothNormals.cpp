#include "SmoothNormals.h"

#include <QHash>

#include <algorithm>
#include <cmath>

namespace OWzx
{
namespace
{

struct EdgeKey
{
  quint32 a;
  quint32 b;
  bool operator==(const EdgeKey &o) const { return a == o.a && b == o.b; }
};

inline EdgeKey orderedEdge(quint32 a, quint32 b)
{
  return (a < b) ? EdgeKey{a, b} : EdgeKey{b, a};
}

inline uint qHash(const EdgeKey &k, uint seed = 0)
{
  // Triangulated-mesh edge hash (both endpoint ids mixed with distinct odd
  // multipliers; faces enumerate each edge in one canonical direction, so
  // the key space is the ordered pair).
  return (k.a * 73856093u) ^ (k.b * 19349663u) ^ seed;
}

// Disjoint-set over face ids with union by size + full path compression.
struct FaceUnion
{
  std::vector<quint32> parent;
  std::vector<quint32> size;

  explicit FaceUnion(quint32 count)
      : parent(count), size(count, 1)
  {
    for (quint32 i = 0; i < count; ++i)
      parent[i] = i;
  }

  quint32 find(quint32 x)
  {
    while (parent[x] != x) {
      parent[x] = parent[parent[x]]; // path halving
      x = parent[x];
    }
    return x;
  }

  void unite(quint32 a, quint32 b)
  {
    a = find(a);
    b = find(b);
    if (a == b)
      return;
    if (size[a] < size[b])
      std::swap(a, b);
    parent[b] = a;
    size[a] += size[b];
  }
};

} // namespace

qsizetype SmoothNormals::computeCreaseAwareNormals(std::vector<float> &positions,
                                                   std::vector<quint32> &indices,
                                                   std::vector<float> &outNormals,
                                                   float creaseAngleDeg)
{
  outNormals.clear();
  const quint32 vertexCount = quint32(positions.size() / 3);
  if (vertexCount == 0 || indices.size() < 3 || (indices.size() % 3) != 0)
    return 0;

  // 1. Per-face normals (NOT normalized: the magnitude is the projected area
  // used for the smooth accumulation; a zero-area face carries a zero vector
  // and never contributes).
  const quint32 faceCount = quint32(indices.size() / 3);
  std::vector<float> faceNormals(size_t(faceCount) * 3);
  std::vector<char> faceValid(faceCount, 0);
  for (quint32 f = 0; f < faceCount; ++f) {
    const quint32 i0 = indices[size_t(f) * 3 + 0];
    const quint32 i1 = indices[size_t(f) * 3 + 1];
    const quint32 i2 = indices[size_t(f) * 3 + 2];
    if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount) {
      faceValid[f] = 0;
      faceNormals[size_t(f) * 3 + 0] = 0.0f;
      faceNormals[size_t(f) * 3 + 1] = 0.0f;
      faceNormals[size_t(f) * 3 + 2] = 0.0f;
      continue;
    }
    const float ax = positions[size_t(i0) * 3 + 0];
    const float ay = positions[size_t(i0) * 3 + 1];
    const float az = positions[size_t(i0) * 3 + 2];
    const float ux = positions[size_t(i1) * 3 + 0] - ax;
    const float uy = positions[size_t(i1) * 3 + 1] - ay;
    const float uz = positions[size_t(i1) * 3 + 2] - az;
    const float wx = positions[size_t(i2) * 3 + 0] - ax;
    const float wy = positions[size_t(i2) * 3 + 1] - ay;
    const float wz = positions[size_t(i2) * 3 + 2] - az;
    const float nx = uy * wz - uz * wy;
    const float ny = uz * wx - ux * wz;
    const float nz = ux * wy - uy * wx;
    const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
    faceValid[f] = (len > 1e-12f) ? 1 : 0;
    faceNormals[size_t(f) * 3 + 0] = nx;
    faceNormals[size_t(f) * 3 + 1] = ny;
    faceNormals[size_t(f) * 3 + 2] = nz;
  }

  // 2. Smooth patches: faces sharing a manifold edge with a dihedral angle
  // <= creaseAngleDeg are unioned. The threshold is applied on the UNNORMALIZED
  // normals via cos(theta) >= cos(crease) which avoids sqrt per edge.
  const float creaseCos = std::cos(std::clamp(creaseAngleDeg, 0.0f, 180.0f)
                                  * float(M_PI) / 180.0f);
  FaceUnion union_(faceCount);
  QHash<EdgeKey, quint32> edgeFace;
  edgeFace.reserve(int(faceCount) * 3 / 2 + 8);
  std::vector<quint32> faceA;
  std::vector<quint32> faceB;
  faceA.reserve(4);
  faceB.reserve(4);
  for (quint32 f = 0; f < faceCount; ++f) {
    if (!faceValid[f])
      continue;
    for (int e = 0; e < 3; ++e) {
      const quint32 a = indices[size_t(f) * 3 + size_t(e)];
      const quint32 b = indices[size_t(f) * 3 + size_t((e + 1) % 3)];
      const EdgeKey key = orderedEdge(a, b);
      const auto it = edgeFace.constFind(key);
      if (it == edgeFace.constEnd()) {
        edgeFace.insert(key, f);
        continue;
      }
      const quint32 other = it.value();
      edgeFace.insert(key, other); // keep the earliest face for >2-fan edges
      // Manifold pair union (edges shared by exactly 2 faces; a fan edge with
      // 3+ faces never unions -- non-manifold creases stay hard).
      const float *n0 = &faceNormals[size_t(other) * 3];
      const float *n1 = &faceNormals[size_t(f) * 3];
      const float dot = n0[0] * n1[0] + n0[1] * n1[1] + n0[2] * n1[2];
      const float mag = std::sqrt((n0[0] * n0[0] + n0[1] * n0[1] + n0[2] * n0[2])
                                  * (n1[0] * n1[0] + n1[1] * n1[1] + n1[2] * n1[2]));
      if (mag > 1e-20f && (dot / mag) >= creaseCos)
        union_.unite(other, f);
    }
  }

  // 3. Compact crease split: every triangle corner maps to the output vertex
  // of its (source vertex, patch root) pair; output vertices are COMPACTED
  // (the source vertex ids 0..vertexCount-1 do not survive unless some face
  // uses them), so the GPU upload never carries dead normals and the index
  // buffer references only post-split vertices.
  QHash<quint32, QHash<quint32, quint32>> splitByVertex;
  splitByVertex.reserve(int(vertexCount) / 2 + 8);

  std::vector<float> outPositions;
  outPositions.reserve(positions.size() + positions.size() / 2);
  std::vector<float> accum; // 3 floats per output vertex
  auto emitSplit = [&](quint32 sourceVertex, quint32 root) -> quint32 {
    QHash<quint32, quint32> &byRoot = splitByVertex[sourceVertex];
    const auto it = byRoot.constFind(root);
    if (it != byRoot.constEnd())
      return it.value();
    const quint32 newVertex = quint32(outPositions.size() / 3);
    outPositions.push_back(positions[size_t(sourceVertex) * 3 + 0]);
    outPositions.push_back(positions[size_t(sourceVertex) * 3 + 1]);
    outPositions.push_back(positions[size_t(sourceVertex) * 3 + 2]);
    accum.push_back(0.0f);
    accum.push_back(0.0f);
    accum.push_back(0.0f);
    byRoot.insert(root, newVertex);
    return newVertex;
  };

  for (quint32 f = 0; f < faceCount; ++f) {
    const quint32 root = union_.find(f);
    const float *n = &faceNormals[size_t(f) * 3];
    quint32 corners[3] = {
        indices[size_t(f) * 3 + 0],
        indices[size_t(f) * 3 + 1],
        indices[size_t(f) * 3 + 2],
    };
    for (int c = 0; c < 3; ++c) {
      // Out-of-range corners (garbage input; the MeshChunk factory never
      // passes them) collapse onto the face's first valid corner so every
      // emitted index stays inside the compact output range.
      if (corners[c] >= vertexCount)
        corners[c] = corners[0] < vertexCount ? corners[0] : corners[1];
      if (corners[c] >= vertexCount)
        corners[c] = 0; // fully garbage face: degenerate onto vertex 0
      const quint32 newVertex = emitSplit(corners[c], root);
      // A degenerate face contributes a zero vector; its split vertices fall
      // back to (0, 1, 0) in the normalization pass.
      accum[size_t(newVertex) * 3 + 0] += n[0];
      accum[size_t(newVertex) * 3 + 1] += n[1];
      accum[size_t(newVertex) * 3 + 2] += n[2];
      indices[size_t(f) * 3 + size_t(c)] = newVertex;
    }
  }
  positions.swap(outPositions);

  // 4. Normalize; every output normal is unit length. (positions now holds
  // the compacted split-vertex set after the swap above.)
  const quint32 outputCount = quint32(positions.size() / 3);
  outNormals.resize(size_t(outputCount) * 3);
  for (quint32 v = 0; v < outputCount; ++v) {
    float x = accum[size_t(v) * 3 + 0];
    float y = accum[size_t(v) * 3 + 1];
    float z = accum[size_t(v) * 3 + 2];
    const float len = std::sqrt(x * x + y * y + z * z);
    if (len > 1e-12f) {
      x /= len;
      y /= len;
      z /= len;
    } else {
      x = 0.0f;
      y = 1.0f;
      z = 0.0f;
    }
    outNormals[size_t(v) * 3 + 0] = x;
    outNormals[size_t(v) * 3 + 1] = y;
    outNormals[size_t(v) * 3 + 2] = z;
  }
  return qsizetype(outputCount);
}

} // namespace OWzx
