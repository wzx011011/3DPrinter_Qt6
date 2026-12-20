#include <libslic3r/Model.hpp>
#include <libslic3r/TriangleSelector.hpp>
#include "MixedSurfaceStudy.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <set>

namespace OWzx::MixedSurface {
namespace {
using namespace Slic3r;
bool valid(const Recipe &r)
{
  if (!(r.nozzle > 0 && r.nozzle <= 5 && r.height > 0 && r.height <= r.nozzle)
      || r.slot < 3 || r.slot > 32 || r.tools.size() != r.weights.size()
      || r.tools.size() < 2 || r.tools.size() > 3)
    return false;
  std::set<int> ids;
  int sum = 0;
  for (int i = 0; i < r.tools.size(); ++i) {
    if (r.tools[i] <= 0 || r.tools[i] >= r.slot || !ids.insert(r.tools[i]).second
        || r.weights[i] < 1 || r.weights[i] >= 100)
      return false;
    sum += r.weights[i];
  }
  return sum == 100;
}

// Use the same 4-way, reverse-child tree as TriangleSelector::serialize.
// Subdivide only across strip boundaries. No model triangles are replaced.
struct Bands {
  const Recipe &recipe;
  double low, pitch;
  TriangleSelector::TriangleSplittingData data;
  int leaves = 0;
  void nibble(int n) {
    for (int i = 0; i < 4; ++i)
      data.bitstream.push_back(n & (1 << i));
  }
  int band(double x) const {
    double pos = std::max(0., (x - low) / pitch);
    int cycle = int(std::floor(pos));
    int limit = 0;
    for (int i = 0; i < recipe.weights.size(); ++i) {
      limit += recipe.weights[i];
      if (100 * (pos - cycle) < limit)
        return cycle * int(recipe.weights.size()) + i;
    }
    return (cycle + 1) * int(recipe.weights.size()) - 1;
  }
  bool emitTree(double a, double b, double c, int depth = 0) {
    const auto [l, h] = std::minmax({a, b, c});
    if (leaves >= 500000 || depth > 18)
      return false;
    if (h - l > recipe.nozzle / 4 && band(l + 1e-8) != band(h - 1e-8)) {
      // When an edge is parallel to the bands, do not repeatedly
      // subdivide it. The other two midpoints form the new contour.
      const double x[] = {a,b,c};
      for (int i=0; i<3; ++i) {
        const double u=x[i], v=x[(i+1)%3], w=x[(i+2)%3];
        if (std::abs(v-w) > 1e-8) continue;
        nibble(2 | (i << 2));
        const double q=(u+v)/2, r=(u+w)/2;
        return emitTree(v,w,r,depth+1) && emitTree(q,v,r,depth+1)
            && emitTree(u,q,r,depth+1);
      }
      nibble(3);
      const double m = (a+b)/2, n = (b+c)/2, p = (c+a)/2;
      return emitTree(m,n,p,depth+1) && emitTree(n,c,p,depth+1)
          && emitTree(m,b,n,depth+1) && emitTree(a,m,p,depth+1);
    }
    const int id = recipe.tools[band((a+b+c)/3) % recipe.tools.size()];
    nibble(std::min(id, 3) << 2);
    if (id >= 3) nibble(std::min(id-3, 15));
    if (id >= 18) nibble(id-18);
    ++leaves;
    return true;
  }
};
} // namespace

Surface capture(const Slic3r::ModelVolume &part, const Recipe &recipe)
{
  const auto *object = part.get_object();
  if (!valid(recipe) || !part.is_model_part() || !part.mmu_segmentation_facets.empty()
      || !object || object->instances.empty() || part.extruder_id() != recipe.slot)
    return {};
  const auto &first = object->instances.front()->get_matrix();
  for (const auto *instance : object->instances)
    if (!instance->get_matrix().linear().isApprox(first.linear()))
      return {}; // A paint annotation is shared by all instances.
  const auto linear = (first * part.get_matrix()).linear().eval();
  Surface input{part.mesh_ptr()};
  std::copy_n(linear.data(), 9, input.matrix.begin());
  return input;
}

Plan plan(const Slic3r::ModelVolume &part, const Recipe &recipe)
{
  return plan(capture(part,recipe),recipe);
}

Plan plan(const Surface &input, const Recipe &recipe)
{
  Plan result;
  if (!input.mesh || !valid(recipe)) return {};
  const Eigen::Map<const Eigen::Matrix3d> linear(input.matrix.data());
  const auto &mesh = input.mesh->its;
  if (mesh.indices.empty() || !linear.allFinite() || std::abs(linear.determinant()) < 1e-12)
    return {};
  const double sign = linear.determinant() < 0 ? -1 : 1;
  const auto point = [&](int id) { return (linear * mesh.vertices[id].cast<double>()).eval(); };
  Eigen::AlignedBox3d box;
  for (int i = 0; i < int(mesh.vertices.size()); ++i)
    box.extend(point(i));
  if (!box.min().allFinite() || !box.max().allFinite()) return {};
  const int axis = box.sizes().x() >= box.sizes().y() ? 0 : 1;
  // Two line widths per narrowest strip leave a printable core after
  // tessellation and perimeter quantisation. Fit complete repeats to the part.
  const double minPitch = 200. * recipe.nozzle / *std::min_element(recipe.weights.begin(), recipe.weights.end());
  const double cycles = std::floor(box.sizes()[axis] / minPitch);
  if (!(cycles >= 1 && cycles <= 10000)) return {};
  // Fit to the selector's dyadic splits when possible. A 50:50 edge
  // then lands on a shared midpoint, not a staircase of sub-nozzle slivers.
  int denominator = 100;
  for (int weight : recipe.weights)
    denominator = std::gcd(denominator, weight);
  int odd = 100 / denominator;
  while ((odd & 1) == 0) odd /= 2;
  result.cycles = 1;
  while (result.cycles * 2 <= cycles) result.cycles *= 2;
  // Non-dyadic ratios cannot align at both ends. Limit the number
  // of boundaries and give the minority tool more than two lines.
  if (odd > 1 && result.cycles > 1) result.cycles /= 2;
  result.pitch = box.sizes()[axis] / result.cycles;
  Bands bands{recipe, box.min()[axis], result.pitch, {}};
  // A curved shoulder changes slope over the footprint of a line. Require
  // both the face and its smooth neighbours to expose at least a line per
  // layer. Sharp creases start a separate surface.
  const auto neighbours = its_face_neighbors(mesh);
  const auto normal = [&](int f) {
    const auto &t = mesh.indices[f];
    const auto a = point(t[0]);
    return (sign * (point(t[1])-a).cross(point(t[2])-a)).eval();
  };
  const double threshold = recipe.nozzle / std::hypot(recipe.nozzle, recipe.height);
  for (int i = 0; i < int(mesh.indices.size()); ++i) {
    const auto &t = mesh.indices[i];
    Vec3d n = normal(i);
    const double area = n.norm() * .5;
    if (!(area > 0)) continue;
    n.normalize();
    double nz = n.z();
    if (nz >= threshold) {
      for (int edge = 0; edge < 3; ++edge) {
        const int other = neighbours[i][edge];
        if (other < 0) continue;
        const Vec3d adjacent = normal(other).normalized();
        if (n.dot(adjacent) > .96) nz = std::min(nz, adjacent.z());
      }
    }
    if (nz < threshold) {
      result.areaZ += area;
      continue;
    }
    result.areaXY += area;
    bands.data.triangles_to_split.emplace_back(i, int(bands.data.bitstream.size()));
    if (!bands.emitTree(point(t[0])[axis], point(t[1])[axis], point(t[2])[axis]))
      return {};
  }
  if (bands.leaves == 0 || !bands.data.update_used_states(0))
    return {};
  for (int id : recipe.tools)
    if (!bands.data.used_states[id]) return {};
  result.paint = std::make_unique<TriangleSelector>(*input.mesh);
  result.paint->deserialize(bands.data);
  return result;
}

std::unique_ptr<Slic3r::Model> coupon(const Recipe &recipe, bool hybrid)
{
  if (!valid(recipe)) return {};
  // Extrude a convex YZ profile. A 45-degree ramp is tangent to the R4
  // shoulder. All stations share vertices, including both end caps.
  std::vector<Vec2f> yz{{0,0},{18,0},{18,4},{14,8}};
  constexpr double pi = 3.141592653589793;
  for (int i = 1; i <= 8; ++i) {
    double a = pi * (8+i) / 32;
    yz.emplace_back(float(14 + 4*std::cos(a) - std::sqrt(8.)),
                    float(8 + 4*std::sin(a) - std::sqrt(8.)));
  }
  yz.emplace_back(0, yz.back().y());
  indexed_triangle_set its;
  for (float x : {-16.f,16.f})
    for (const auto &v : yz)
      its.vertices.emplace_back(x,v.x()-9.f,v.y());
  int n = int(yz.size());
  for (int i = 0; i < n; ++i) {
    const int j = (i+1)%n;
    its.indices.emplace_back(i,j,j+n);
    its.indices.emplace_back(i,j+n,i+n);
    if (i > 0 && i < n-1) {
      its.indices.emplace_back(0,i+1,i);
      its.indices.emplace_back(n,n+i,n+i+1);
    }
  }
  auto model = std::make_unique<Model>();
  auto *obj = model->add_object();
  obj->name = hybrid ? "XY+Z 32x18" : "Z 32x18";
  obj->config.set("extruder", recipe.slot);
  auto *part = obj->add_volume(TriangleMesh(std::move(its)));
  obj->add_instance();
  if (hybrid) {
    auto bands = plan(*part, recipe);
    if (!bands.paint || !part->mmu_segmentation_facets.set(*bands.paint)) return {};
  }
  return model;
}
} // namespace OWzx::MixedSurface
