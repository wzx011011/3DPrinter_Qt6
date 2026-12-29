// Include TBB before any Qt header (Qt's `emit` macro collides with tbb/profiling.h).
#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>

#include "core/services/project/BinaryStlFastReader.h"
#include "core/util/ScratchVector.h"

#include <libslic3r/TriangleMesh.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QThread>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace OWzx::ProjectInternal
{
namespace
{

uint32_t canonicalFloatBits(float f)
{
  if (f == 0.0f)
    f = 0.0f;
  uint32_t bits = 0;
  std::memcpy(&bits, &f, sizeof(bits));
  return bits;
}

uint32_t mixVertexHash(uint32_t bx, uint32_t by, uint32_t bz)
{
  uint32_t h = (bx * 73856093u) ^ (by * 19349663u) ^ (bz * 83492791u);
  h ^= (h >> 16);
  h *= 0x85ebca6bu;
  h ^= (h >> 13);
  return h;
}

size_t nextPow2AtLeast16(size_t n)
{
  size_t cap = 16;
  while (cap < n)
    cap <<= 1;
  return cap;
}

} // namespace

bool tryReadBinaryStlFast(const QString &localPath,
                          Slic3r::LoadStrategy loadStrategy,
                          Slic3r::Model &outModel,
                          const std::shared_ptr<std::atomic_bool> &cancelFlag)
{
  if (!localPath.endsWith(QStringLiteral(".stl"), Qt::CaseInsensitive))
    return false;

  const auto t0 = std::chrono::steady_clock::now();
  QFile file(localPath);
  if (!file.open(QIODevice::ReadOnly))
    return false;
  const qint64 fileSize = file.size();
  if (fileSize < 84)
    return false;
  uchar *mappedRaw = file.map(0, fileSize);
  if (!mappedRaw)
    return false;

  const uchar *const mapped = mappedRaw;
  uint32_t triCount = 0;
  std::memcpy(&triCount, mapped + 80, sizeof(triCount));
  if (triCount == 0 || triCount > 100000000u
      || (qint64(84) + qint64(triCount) * 50) != fileSize) {
    file.unmap(mappedRaw);
    return false;
  }

  const uchar *const triBase = mapped + 84;
  constexpr unsigned int kBuckets = 64u;
  const unsigned int numStripes = (triCount >= 4096u)
      ? std::min<unsigned int>(16u, std::max<unsigned int>(1u, QThread::idealThreadCount() * 2))
      : 1u;

  std::vector<std::array<uint32_t, kBuckets>> stripeCounts(numStripes);
  std::atomic<bool> invalid{false};

  // Pass 1: parallel validation + bucket counting over mmap'd binary STL records.
  tbb::parallel_for(
      tbb::blocked_range<unsigned int>(0u, numStripes, 1u),
      [&](const tbb::blocked_range<unsigned int> &r) {
        for (unsigned int s = r.begin(); s != r.end(); ++s) {
          const size_t triStart = (size_t(triCount) * s) / numStripes;
          const size_t triEnd = (size_t(triCount) * (s + 1)) / numStripes;
          auto &counts = stripeCounts[s];
          counts.fill(0u);
          for (size_t t = triStart; t < triEnd; ++t) {
            if ((t & 4095u) == 0u && cancelFlag && cancelFlag->load(std::memory_order_relaxed)) {
              invalid.store(true, std::memory_order_relaxed);
              return;
            }
            if (invalid.load(std::memory_order_relaxed))
              return;
            float verts[9];
            std::memcpy(verts, triBase + t * 50 + 12, sizeof(verts));
            for (float v : verts) {
              if (!std::isfinite(v)) {
                invalid.store(true, std::memory_order_relaxed);
                return;
              }
            }
            const uint32_t bx0 = canonicalFloatBits(verts[0]);
            const uint32_t by0 = canonicalFloatBits(verts[1]);
            const uint32_t bz0 = canonicalFloatBits(verts[2]);
            const uint32_t bx1 = canonicalFloatBits(verts[3]);
            const uint32_t by1 = canonicalFloatBits(verts[4]);
            const uint32_t bz1 = canonicalFloatBits(verts[5]);
            const uint32_t bx2 = canonicalFloatBits(verts[6]);
            const uint32_t by2 = canonicalFloatBits(verts[7]);
            const uint32_t bz2 = canonicalFloatBits(verts[8]);
            if ((bx0 == bx1 && by0 == by1 && bz0 == bz1)
                || (bx1 == bx2 && by1 == by2 && bz1 == bz2)
                || (bx2 == bx0 && by2 == by0 && bz2 == bz0)) {
              invalid.store(true, std::memory_order_relaxed);
              return;
            }
            counts[mixVertexHash(bx0, by0, bz0) & (kBuckets - 1u)] += 1u;
            counts[mixVertexHash(bx1, by1, bz1) & (kBuckets - 1u)] += 1u;
            counts[mixVertexHash(bx2, by2, bz2) & (kBuckets - 1u)] += 1u;
          }
        }
      });

  if (invalid.load(std::memory_order_acquire)) {
    file.unmap(mappedRaw);
    return false;
  }

  std::array<size_t, kBuckets + 1> bucketStarts{};
  std::vector<std::array<size_t, kBuckets>> stripeWritePos(numStripes);
  size_t running = 0;
  for (unsigned int b = 0; b < kBuckets; ++b) {
    bucketStarts[b] = running;
    for (unsigned int s = 0; s < numStripes; ++s) {
      stripeWritePos[s][b] = running;
      running += stripeCounts[s][b];
    }
  }
  bucketStarts[kBuckets] = running;

  struct ScatterVertex
  {
    uint32_t bx;
    uint32_t by;
    uint32_t bz;
    uint32_t cornerIdx;
  };
  ScratchVector<ScatterVertex> scattered(size_t(triCount) * 3);

  // Pass 2: scatter corners into 64 hash buckets.
  tbb::parallel_for(
      tbb::blocked_range<unsigned int>(0u, numStripes, 1u),
      [&](const tbb::blocked_range<unsigned int> &r) {
        for (unsigned int s = r.begin(); s != r.end(); ++s) {
          const size_t triStart = (size_t(triCount) * s) / numStripes;
          const size_t triEnd = (size_t(triCount) * (s + 1)) / numStripes;
          std::array<size_t, kBuckets> pos = stripeWritePos[s];
          for (size_t t = triStart; t < triEnd; ++t) {
            float verts[9];
            std::memcpy(verts, triBase + t * 50 + 12, sizeof(verts));
            const uint32_t cornerBase = uint32_t(t * 3);
            for (int c = 0; c < 3; ++c) {
              const uint32_t bx = canonicalFloatBits(verts[c * 3 + 0]);
              const uint32_t by = canonicalFloatBits(verts[c * 3 + 1]);
              const uint32_t bz = canonicalFloatBits(verts[c * 3 + 2]);
              const unsigned int bkt = mixVertexHash(bx, by, bz) & (kBuckets - 1u);
              scattered[pos[bkt]++] = ScatterVertex{bx, by, bz, cornerBase + uint32_t(c)};
            }
          }
        }
      });

  file.unmap(mappedRaw);

  if (cancelFlag && cancelFlag->load(std::memory_order_acquire))
    return false;

  const auto tScatter = std::chrono::steady_clock::now();

  // Pass 3: parallel exact-bit vertex welding inside each bucket.
  std::array<std::vector<stl_vertex>, kBuckets> bucketVerts;
  tbb::parallel_for(
      tbb::blocked_range<unsigned int>(0u, kBuckets, 1u),
      [&](const tbb::blocked_range<unsigned int> &r) {
        for (unsigned int b = r.begin(); b != r.end(); ++b) {
          if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
            return;
          const size_t start = bucketStarts[b];
          const size_t end = bucketStarts[b + 1];
          const size_t count = end - start;
          if (count == 0)
            continue;
          const size_t cap = nextPow2AtLeast16(count + count / 2 + 16);
          const size_t mask = cap - 1;
          std::vector<int32_t> table(cap, -1);
          auto &vertsOut = bucketVerts[b];
          vertsOut.reserve(count / 4 + 16);

          for (size_t idx = start; idx < end; ++idx) {
            ScatterVertex &sv = scattered[idx];
            const uint32_t bx = sv.bx;
            const uint32_t by = sv.by;
            const uint32_t bz = sv.bz;
            size_t slot = size_t(mixVertexHash(bx, by, bz) >> 6) & mask;
            for (;;) {
              const int32_t existing = table[slot];
              if (existing < 0) {
                const int32_t localIdx = int32_t(vertsOut.size());
                float fx = 0.0f, fy = 0.0f, fz = 0.0f;
                std::memcpy(&fx, &bx, sizeof(float));
                std::memcpy(&fy, &by, sizeof(float));
                std::memcpy(&fz, &bz, sizeof(float));
                vertsOut.emplace_back(fx, fy, fz);
                table[slot] = localIdx;
                sv.bx = uint32_t(localIdx);
                break;
              }
              const stl_vertex &ev = vertsOut[size_t(existing)];
              uint32_t ex = 0, ey = 0, ez = 0;
              std::memcpy(&ex, &ev.x(), sizeof(uint32_t));
              std::memcpy(&ey, &ev.y(), sizeof(uint32_t));
              std::memcpy(&ez, &ev.z(), sizeof(uint32_t));
              if (ex == bx && ey == by && ez == bz) {
                sv.bx = uint32_t(existing);
                break;
              }
              slot = (slot + 1) & mask;
            }
          }
        }
      });

  if (cancelFlag && cancelFlag->load(std::memory_order_acquire))
    return false;

  std::array<size_t, kBuckets> vertBases{};
  size_t totalVerts = 0;
  for (unsigned int b = 0; b < kBuckets; ++b) {
    vertBases[b] = totalVerts;
    totalVerts += bucketVerts[b].size();
  }
  if (totalVerts == 0 || totalVerts > size_t(std::numeric_limits<int>::max()))
    return false;

  ::indexed_triangle_set its;
  its.vertices.resize(totalVerts);
  its.indices.resize(triCount);

  // Pass 4: parallel materialization of welded vertices and triangle indices.
  tbb::parallel_for(
      tbb::blocked_range<unsigned int>(0u, kBuckets, 1u),
      [&](const tbb::blocked_range<unsigned int> &r) {
        for (unsigned int b = r.begin(); b != r.end(); ++b) {
          const size_t vBase = vertBases[b];
          if (!bucketVerts[b].empty()) {
            std::memcpy(its.vertices.data() + vBase,
                        bucketVerts[b].data(),
                        bucketVerts[b].size() * sizeof(stl_vertex));
          }
          if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
            return;
          const size_t start = bucketStarts[b];
          const size_t end = bucketStarts[b + 1];
          for (size_t idx = start; idx < end; ++idx) {
            const ScatterVertex &sv = scattered[idx];
            const uint32_t c = sv.cornerIdx;
            its.indices[c / 3][c % 3] = int32_t(vBase + sv.bx);
          }
        }
      });

  ScratchVector<ScatterVertex>().swap(scattered);
  for (auto &bv : bucketVerts)
    std::vector<stl_vertex>().swap(bv);

  if (cancelFlag && cancelFlag->load(std::memory_order_acquire))
    return false;

  const auto tWelded = std::chrono::steady_clock::now();

  Slic3r::TriangleMesh mesh(std::move(its));
  if (mesh.empty() || mesh.stats().number_of_facets != triCount
      || mesh.stats().open_edges != 0 || !(mesh.stats().volume > 0.0f)) {
    return false;
  }

  // Inter-shell pinch-vertex guard: multi-shell STLs whose separate shells touch
  // at shared vertices (e.g. stacked test towers) need admesh per-shell repair to
  // avoid slicing/winding artifacts across fused shells.
  if (mesh.stats().number_of_parts > 1
      && totalVerts < size_t(triCount) / 2 + size_t(mesh.stats().number_of_parts)) {
    return false;
  }

  const auto tStats = std::chrono::steady_clock::now();
  const std::string pathStd = QDir::toNativeSeparators(localPath).toStdString();
  const std::string objName = QFileInfo(localPath).fileName().toStdString();

  // Full 3D hulls are only needed by consumers that request their faces.
  // The engine uses the original mesh for exact spans and projected footprints.
  const bool deferHull = totalVerts > 16384;
  outModel.add_object(objName.c_str(), pathStd.c_str(), std::move(mesh), deferHull);

  const auto tModel = std::chrono::steady_clock::now();
  const double scatterMs = std::chrono::duration<double, std::milli>(tScatter - t0).count();
  const double weldMs = std::chrono::duration<double, std::milli>(tWelded - tScatter).count();
  const double statsMs = std::chrono::duration<double, std::milli>(tStats - tWelded).count();
  const double modelMs = std::chrono::duration<double, std::milli>(tModel - tStats).count();
  qInfo("[import-prof] fast-stl tris=%u verts=%zu scatter=%.0fms weld=%.0fms stats=%.0fms model=%.0fms",
        triCount, totalVerts, scatterMs, weldMs, statsMs, modelMs);

  for (Slic3r::ModelObject *o : outModel.objects)
    o->input_file = pathStd;
  if (loadStrategy & Slic3r::LoadStrategy::AddDefaultInstances)
    outModel.add_default_instances();
  return !outModel.objects.empty();
}

} // namespace OWzx::ProjectInternal
