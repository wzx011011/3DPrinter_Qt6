#include <CGAL/Exact_predicates_inexact_constructions_kernel.h>
#include <CGAL/Polygon_mesh_processing/orientation.h>
#include <CGAL/Polygon_mesh_processing/self_intersections.h>
#include <CGAL/Surface_mesh.h>
#include <CGAL/squared_distance_3.h>

#include "core/services/VibeMeshRepair.h"
#include <libslic3r/TriangleMesh.hpp>
#include <algorithm>
#include <cmath>
#include <set>
#include <tuple>
#include <vector>

namespace OWzx {
namespace {
using Kernel = CGAL::Exact_predicates_inexact_constructions_kernel;
using Surface = CGAL::Surface_mesh<Kernel::Point_3>;
using Face = Surface::Face_index;
using Vertex = Surface::Vertex_index;
using Triangle = Kernel::Triangle_3;
using Slic3r::Vec3d;
constexpr double tolerance = .01; // millimetres

// A near-coplanar quadrilateral with the wrong diagonal can turn back
// over its one-ring. Re-triangulate that patch without moving any vertex.
// Only the two face slots incident to the old diagonal can change.
struct Flip {
  unsigned first, second;
  int a, b, c, d;
  double agreement;
};

// A plane or volume test alone misses a ridge hidden under the reversed
// triangle. The tolerance neighbourhood of one triangle is convex. Certify
// a whole patch when all three corners lie in the same neighbourhood, and
// subdivide across seams. Reject if the proof runs out of work or depth.
bool covered(const Triangle &patch, const std::vector<Triangle> &faces, int &budget, int depth = 0)
{
  if (--budget < 0) return false;
  unsigned coveredCorners = 0;
  for (const auto &face : faces) {
    unsigned corners = 0;
    for (int i = 0; i < 3; ++i)
      if (CGAL::squared_distance(patch[i],face) <= tolerance*tolerance) corners |= 1u << i;
    if (corners == 7) return true;
    coveredCorners |= corners;
  }
  if (coveredCorners != 7 || depth >= 16) return false;
  const auto ab = CGAL::midpoint(patch[0],patch[1]);
  const auto bc = CGAL::midpoint(patch[1],patch[2]);
  const auto ca = CGAL::midpoint(patch[2],patch[0]);
  return covered({patch[0],ab,ca},faces,budget,depth+1)
      && covered({ab,patch[1],bc},faces,budget,depth+1)
      && covered({ca,bc,patch[2]},faces,budget,depth+1)
      && covered({ab,bc,ca},faces,budget,depth+1);
}

bool buildSurface(const Slic3r::TriangleMesh &mesh, Surface &surface)
{
  const auto &stats = mesh.stats();
  const auto &in = mesh.its;
  if (in.indices.empty() || in.indices.size()!=stats.number_of_facets || !stats.manifold()
      || !(stats.volume > 0) || !std::isfinite(stats.volume)) return false;
  surface.reserve(in.vertices.size(),in.indices.size()*3/2,in.indices.size());
  for (const auto &v : in.vertices) {
    if (!v.allFinite()) return false;
    surface.add_vertex({v.x(),v.y(),v.z()});
  }
  for (const auto &t : in.indices) {
    if (t.minCoeff()<0 || size_t(t.maxCoeff()) >= in.vertices.size() ||
        CGAL::collinear(surface.point(Vertex(t[0])),surface.point(Vertex(t[1])),surface.point(Vertex(t[2]))) ||
        surface.add_face(Vertex(t[0]),Vertex(t[1]),Vertex(t[2])) == Surface::null_face()) return false;
  }
  return CGAL::is_closed(surface);
}

PartMesh prepare(const PartMesh &source)
{
  Surface surface;
  if (!source || !buildSurface(*source,surface)) return {};
  const auto &in = source->its;
  using Hit = std::pair<Face,Face>;
  std::vector<Hit> hits;
  constexpr size_t limit = 2048;
  CGAL::Polygon_mesh_processing::self_intersections(surface,std::back_inserter(hits),
      CGAL::parameters::maximum_number(limit));
  if (hits.empty()) return CGAL::Polygon_mesh_processing::does_bound_a_volume(surface) ? source : PartMesh{};
  if (hits.size()>=limit) return {};

  std::set<Face> affected;
  for (const auto &[u,v] : hits) {
    affected.insert(u);
    affected.insert(v);
  }
  const auto point = [&](int i) -> Vec3d { return in.vertices[i].cast<double>(); };
  std::vector<Flip> flips;
  for (Face f : affected) {
    for (auto h : CGAL::halfedges_around_face(surface.halfedge(f),surface)) {
      const auto opposite = surface.opposite(h);
      const auto g = surface.face(opposite);
      const auto a = int(surface.source(h).idx()), b = int(surface.target(h).idx());
      const auto c = int(surface.target(surface.next(h)).idx());
      const auto d = int(surface.target(surface.next(opposite)).idx());
      if (c == d || surface.halfedge(Vertex(c),Vertex(d)) != Surface::null_halfedge()) continue;
      const Vec3d ab=point(b)-point(a), ac=point(c)-point(a), ad=point(d)-point(a);
      const Vec3d normal=ab.cross(ac).normalized();
      if (normal.dot(ad.cross(ab).normalized()) > -.6) continue;
      // Do not flatten a seam or alter a material feature. Bound deviation
      // from the supporting plane as well as relative volume change below.
      if (std::abs(ad.dot(normal)) > tolerance) continue;
      const Vec3d cd=ad-ac;
      const Vec3d n1=cd.cross(ab-ac).normalized(), n2=cd.cross(ac).normalized();
      const double score=std::min({n1.dot(n2),normal.dot(n1),normal.dot(n2)});
      if (score > .8) flips.push_back({f.idx(),g.idx(),a,b,c,d,score});
    }
  }
  if (flips.empty()) return {};
  std::sort(flips.begin(),flips.end(),[](const Flip &a, const Flip &b){
    if (a.agreement != b.agreement) return a.agreement>b.agreement;
    return std::tie(a.first,a.second) < std::tie(b.first,b.second);
  });
  std::set<unsigned> changed;
  auto out = in;
  std::vector<Flip> applied;
  for (const auto &flip : flips) {
    if (changed.count(flip.first) || changed.count(flip.second)) continue;
    changed.insert(flip.first);
    changed.insert(flip.second);
    applied.push_back(flip);
    out.indices[flip.first] = {flip.c,flip.d,flip.b};
    out.indices[flip.second] = {flip.d,flip.c,flip.a};
  }
  const auto triangle = [&](const auto &t) {
    return Triangle(surface.point(Vertex(t[0])),surface.point(Vertex(t[1])),surface.point(Vertex(t[2])));
  };
  int budget = 100000;
  for (const auto &flip : applied) {
    std::vector<Triangle> before, after;
    for (unsigned id : {flip.first,flip.second}) {
      before.push_back(triangle(in.indices[id]));
      after.push_back(triangle(out.indices[id]));
    }
    // The old fold can span several consecutive faces around its tip.
    // Include the complete unchanged one-ring, never a remote shell.
    std::set<unsigned> neighbours;
    for (int id : {flip.a,flip.b,flip.c,flip.d}) {
      for (Face face : CGAL::faces_around_target(surface.halfedge(Vertex(id)),surface)) {
        if (neighbours.size() >= 256) return {};
        if (!changed.count(face.idx())) neighbours.insert(face.idx());
      }
    }
    for (unsigned id : neighbours) after.push_back(triangle(out.indices[id]));
    for (const auto &old : before)
      if (!covered(old,after,budget)) return {};
    for (unsigned id : {flip.first,flip.second})
      if (!covered(triangle(out.indices[id]),before,budget)) return {};
  }
  surface = Surface{};
  auto mesh = std::make_shared<Slic3r::TriangleMesh>(std::move(out));
  if (std::abs(mesh->stats().volume-source->stats().volume) > .0001*source->stats().volume ||
      !validEditSolid(*mesh)) return {};
  return mesh;
}
}

bool validEditSolid(const Slic3r::TriangleMesh &mesh)
{
  try {
    Surface surface;
    return buildSurface(mesh,surface)
        && !CGAL::Polygon_mesh_processing::does_self_intersect(surface)
        && CGAL::Polygon_mesh_processing::does_bound_a_volume(surface);
  } catch (const std::exception &) {
    return false;
  }
}

PartMesh prepareEditMesh(const PartMesh &source)
{
  try {
    return prepare(source);
  } catch (const std::exception &) {
    return {};
  }
}
}
