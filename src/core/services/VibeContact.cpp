#include "core/services/VibePartEdit.h"
#include <libslic3r/TriangleMesh.hpp>
#include <libslic3r/AABBTreeIndirect.hpp>
#include <Eigen/LU>
#include <algorithm>
#include <cmath>

namespace OWzx {
namespace {
using Slic3r::Vec3f;
using Slic3r::Vec3d;
namespace Tree = Slic3r::AABBTreeIndirect;

// Work entirely in the original volume's coordinate system. A ray can
// encounter several surfaces (fingers, hilt, base), so pair hits by depth.
struct Solid {
  const indexed_triangle_set &mesh;
  Tree::Tree<3, float> tree;
  Eigen::Affine3d fromLocal;
  Solid(const indexed_triangle_set &m, const Eigen::Affine3d &transform)
      : mesh(m), tree(Tree::build_aabb_tree_over_indexed_triangle_set(m.vertices, m.indices)),
        fromLocal(transform) {}
  bool crossings(const Vec3d &origin, std::vector<igl::Hit<float>> &hits) const
  {
    const Vec3d start = fromLocal * origin;
    const Vec3d ray = fromLocal.linear().col(1);
    if (!Tree::intersect_ray_all_hits(mesh.vertices, mesh.indices, tree, start, ray, hits))
      return false;
    hits.erase(std::unique(hits.begin(), hits.end(), [](const auto &a, const auto &b) {
      return std::abs(a.t - b.t) < 1e-5;
    }), hits.end());
    return !hits.empty() && hits.size() % 2 == 0;
  }
};

struct Interval {
  double lo, hi;
  bool seen = false;
};

// Integrate positive-thickness intersections. Only join neighbouring samples
// with overlapping depth intervals. A tip touching the base stays separate.
Contact largestJoint(const Solid &host, const Slic3r::TriangleMesh &part)
{
  constexpr int N = 144;
  const Solid tool(part.its, Eigen::Affine3d::Identity());
  const Vec3d low = part.stats().min.cast<double>();
  const Vec3d step = part.stats().size.cast<double>() / N;
  if (step.minCoeff() <= 0) return {};
  // Start outside both solids, including when the connector is fully
  // embedded. Starting inside the host would discard odd hit counts.
  double base = low.y();
  const auto toLocal = host.fromLocal.inverse();
  for (const auto &v : host.mesh.vertices)
    base = std::min(base, (toLocal * v.cast<double>()).y());
  auto start = [&](int k) {
    return Vec3d(low.x() + (k % N + .483) * step.x(), base - 1,
                low.z() + (k / N + .529) * step.z());
  };
  std::vector<std::vector<Interval>> map(N*N);
  std::vector<igl::Hit<float>> a, b;
  for (int k = 0; k < N*N; ++k) {
    const auto p = start(k);
    if (!tool.crossings(p, a) || !host.crossings(p, b)) continue;
    for (size_t i=0; i<a.size(); i+=2)
      for (size_t j=0; j<b.size(); j+=2) {
        double lo = std::max(a[i].t, b[j].t), hi = std::min(a[i+1].t, b[j+1].t);
        if (hi - lo > 1e-4) map[k].push_back({lo, hi});
      }
  }
  Contact best;
  std::vector<std::pair<int,Interval *>> todo;
  for (int seed=0; seed<N*N; ++seed) {
    for (auto &interval : map[seed]) {
      if (interval.seen) continue;
      interval.seen = true;
      todo.emplace_back(seed, &interval);
      double weight = 0;
      int count = 0;
      Vec3d center = Vec3d::Zero();
      while (!todo.empty()) {
        auto [k, slice] = todo.back();
        todo.pop_back();
        const double thickness = slice->hi - slice->lo;
        Vec3d p = start(k);
        p.y() += (slice->lo + slice->hi) * .5;
        center += thickness * p;
        weight += thickness;
        ++count;
        for (int next : {k-1,k+1,k-N,k+N}) {
          if (next < 0 || next >= N*N || std::abs(next%N - k%N) > 1) continue;
          for (auto &other : map[next]) {
            if (!other.seen && other.lo < slice->hi && slice->lo < other.hi) {
              other.seen = true;
              todo.emplace_back(next, &other);
            }
          }
        }
      }
      const double volume = weight * step.x() * step.z();
      if (count >= 4 && volume > best.volume) {
        center /= weight;
        best = {{center.x(),center.y(),center.z()}, volume};
      }
    }
  }
  return best;
}

// Rank pairs of opposite end caps by relative transverse span. The
// narrower end is the likely grip. Keep the artist's orientation intact.
Vec3d grip(const Slic3r::TriangleMesh &m, const Vec3d &fallback)
{
  const Vec3d size = m.stats().size.cast<double>();
  Vec3d anchor = m.stats().min.cast<double>() + fallback.cwiseProduct(size);
  double best = .65;
  for (int axis=0; axis<3; ++axis) {
    if (size[axis] < .28 * size.maxCoeff()) continue;
    Eigen::AlignedBox3d caps[2];
    for (const auto &p : m.its.vertices) {
      double t = (p[axis] - m.stats().min[axis]) / size[axis];
      if (t <= .1 || t >= .9) caps[t > .5].extend(p.cast<double>());
    }
    double span[2];
    for (int i=0; i<2; ++i) {
      Vec3d s = caps[i].sizes();
      s[axis] = 0;
      span[i] = s.norm();
    }
    const int end = span[1] < span[0];
    if (span[end] < best * span[1-end]) {
      best = span[end] / span[1-end];
      anchor = caps[end].center();
    }
  }
  return anchor;
}
}

Contact partContact(const PartTarget &target, const Slic3r::TriangleMesh *candidate)
{
  Contact best;
  if (!target.selected.mesh) return best;
  const Eigen::Affine3d local(Eigen::Map<const Eigen::Matrix4d>(target.selected.matrix.data()));
  for (const auto &sibling : target.others) {
    Eigen::Affine3d host(Eigen::Map<const Eigen::Matrix4d>(sibling.matrix.data()));
    if (std::abs(host.linear().determinant()) < 1e-12 || !sibling.mesh->stats().manifold()) continue;
    auto c = largestJoint(Solid(sibling.mesh->its, host.inverse() * local),
                          candidate ? *candidate : *target.selected.mesh);
    if (c.volume > best.volume) best = c;
  }
  return best;
}

bool attachPart(const PartTarget &target, Slic3r::TriangleMesh &mesh, const Contact &contact)
{
  if (!(contact.volume > 0)) return false;
  const auto &stats = target.selected.mesh->stats();
  if (stats.size.minCoeff() <= 0 || mesh.stats().size.minCoeff() <= 0) return false;
  const Vec3d joint = Eigen::Map<const Vec3d>(contact.point.data());
  const Vec3d ratio = (joint - stats.min.cast<double>()).cwiseQuotient(stats.size.cast<double>());
  mesh.translate((joint - grip(mesh, ratio)).cast<float>());
  return partContact(target, &mesh).volume > 0;
}
}
