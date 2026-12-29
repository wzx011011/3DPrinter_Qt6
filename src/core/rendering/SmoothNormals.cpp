#include "SmoothNormals.h"
#include "core/util/ScratchVector.h"

#include <QHash>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numeric>

namespace OWzx
{
namespace
{

// Disjoint-set over face ids with union by size + path halving.
struct FaceUnion
{
  ScratchVector<quint32> parent;
  ScratchVector<quint32> size;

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
  ScratchVector<float> faceNormals(size_t(faceCount) * 3);
  ScratchVector<size_t> offsets(size_t(vertexCount) + 1, 0);
  ScratchVector<char> faceValid(faceCount);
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
    if (faceValid[f]) {
      ++offsets[std::min(i0, i1)];
      ++offsets[std::min(i1, i2)];
      ++offsets[std::min(i2, i0)];
    }
    faceNormals[size_t(f) * 3 + 0] = nx;
    faceNormals[size_t(f) * 3 + 1] = ny;
    faceNormals[size_t(f) * 3 + 2] = nz;
  }

  // 2. Bucket undirected edges by lower endpoint. Filling backwards
  // turns cumulative end offsets into start offsets, keeping the sentinel.
  const float creaseCos = std::cos(std::clamp(creaseAngleDeg, 0.0f, 180.0f)
                                  * float(M_PI) / 180.0f);
  FaceUnion patches(faceCount);
  {
    struct Incident { quint32 neighbor, face; };
    std::partial_sum(offsets.begin(), offsets.end(), offsets.begin());
    ScratchVector<Incident> edges(offsets.back());
    for (quint32 f = 0; f < faceCount; ++f) {
      if (!faceValid[f])
        continue;
      const auto *triangle = &indices[size_t(f) * 3];
      for (int e = 0; e < 3; ++e) {
        const quint32 a = triangle[e], b = triangle[(e + 1) % 3];
        edges[--offsets[std::min(a, b)]] = {std::max(a, b), f};
      }
    }

    for (quint32 v = 0; v < vertexCount; ++v) {
      const size_t end = offsets[v + 1];
      if (end - offsets[v] < 2)
        continue;
      std::sort(edges.begin() + offsets[v], edges.begin() + end,
                [](const Incident &a, const Incident &b) { return a.neighbor < b.neighbor; });
      for (size_t i = offsets[v]; i < end;) {
        const size_t first = i++;
        while (i < end && edges[i].neighbor == edges[first].neighbor)
          ++i;
        // Do not merge the first pair until we know there is no third face.
        if (i - first != 2)
          continue;
        const quint32 a = edges[first].face, b = edges[first + 1].face;
        const float *n0 = &faceNormals[size_t(a) * 3];
        const float *n1 = &faceNormals[size_t(b) * 3];
        const float dot = n0[0] * n1[0] + n0[1] * n1[1] + n0[2] * n1[2];
        const float mag = std::sqrt((n0[0] * n0[0] + n0[1] * n0[1] + n0[2] * n0[2])
                                    * (n1[0] * n1[0] + n1[1] * n1[1] + n1[2] * n1[2]));
        if (mag > 1e-20f && dot / mag >= creaseCos)
          patches.unite(a, b);
      }
    }
  }

  // Only parent links are needed for the subsequent find operations.
  ScratchVector<quint32>().swap(patches.size);
  ScratchVector<size_t>().swap(offsets);
  ScratchVector<char>().swap(faceValid);

  // 3. Emit in triangle order. Most vertices belong to just one patch.
  // Keep that case contiguous and hash only the additional crease splits.
  constexpr quint32 unused = std::numeric_limits<quint32>::max();
  struct Split { quint32 root, vertex; };
  ScratchVector<Split> primary(vertexCount, Split{unused, 0});
  QHash<quint64, quint32> extra;
  std::vector<float> outPositions;
  outPositions.reserve(positions.size());
  outNormals.reserve(positions.size());
  auto emitSplit = [&](quint32 sourceVertex, quint32 root) -> quint32 {
    auto &slot = primary[sourceVertex];
    if (slot.root == root)
      return slot.vertex;
    const quint32 newVertex = quint32(outPositions.size() / 3);
    if (slot.root == unused) {
      slot = {root, newVertex};
    } else {
      const quint64 key = (quint64(sourceVertex) << 32) | root;
      const auto it = extra.constFind(key);
      if (it != extra.constEnd())
        return it.value();
      extra.insert(key, newVertex);
    }
    outPositions.push_back(positions[size_t(sourceVertex) * 3 + 0]);
    outPositions.push_back(positions[size_t(sourceVertex) * 3 + 1]);
    outPositions.push_back(positions[size_t(sourceVertex) * 3 + 2]);
    outNormals.push_back(0.0f);
    outNormals.push_back(0.0f);
    outNormals.push_back(0.0f);
    return newVertex;
  };

  for (quint32 f = 0; f < faceCount; ++f) {
    const quint32 root = patches.find(f);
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
      outNormals[size_t(newVertex) * 3 + 0] += n[0];
      outNormals[size_t(newVertex) * 3 + 1] += n[1];
      outNormals[size_t(newVertex) * 3 + 2] += n[2];
      indices[size_t(f) * 3 + size_t(c)] = newVertex;
    }
  }
  positions.swap(outPositions);

  // 4. Normalize; every output normal is unit length. (positions now holds
  // the compacted split-vertex set after the swap above.)
  const quint32 outputCount = quint32(positions.size() / 3);
  for (quint32 v = 0; v < outputCount; ++v) {
    float x = outNormals[size_t(v) * 3 + 0];
    float y = outNormals[size_t(v) * 3 + 1];
    float z = outNormals[size_t(v) * 3 + 2];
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
