// 5.2 batch B6: CutContourSelection implementation. See the header comment
// for the upstream anchor map (GLGizmoCut.cpp:2068-2327 PartSelection).
#include "core/services/project/CutContourSelection.h"

#include <libslic3r/Geometry.hpp>
#include <libslic3r/TriangleMesh.hpp>
#include <libslic3r/TriangleMeshSlicer.hpp>

#include <algorithm>
#include <cmath>
#include <limits>

namespace OWzx
{
namespace
{

// libslic3r polygons live in scaled integer coordinates (SCALING_FACTOR
// units per mm); slice_mesh output follows the same convention.
double unscaledCoord(double scaled) { return scaled / SCALING_FACTOR; }

// True when the winding-number test of `p` against the closed polyline says
// strictly inside. Local helper: libslic3r exposes point-in-polygon only over
// scaled integer Points, and these contours are handled here as doubles.
bool pointInPolygon(const std::vector<Slic3r::Vec2d> &loop,
                    const Slic3r::Vec2d &p)
{
  if (loop.size() < 3)
    return false;
  bool inside = false;
  const size_t n = loop.size();
  for (size_t i = 0, j = n - 1; i < n; j = i++) {
    const Slic3r::Vec2d &a = loop[j];
    const Slic3r::Vec2d &b = loop[i];
    if (p == a || p == b)
      return false; // boundary points are not interior ray origins
    if ((a.y() > p.y()) != (b.y() > p.y())) {
      const double t = (p.y() - a.y()) / (b.y() - a.y());
      const double x = a.x() + t * (b.x() - a.x());
      if (x > p.x())
        inside = !inside;
    }
  }
  return inside;
}

// Convert a libslic3r loop (scaled integers) to unscaled doubles.
std::vector<Slic3r::Vec2d> unscaledLoop(const Slic3r::Polygon &poly)
{
  std::vector<Slic3r::Vec2d> loop;
  loop.reserve(poly.points.size());
  for (const Slic3r::Point &pt : poly.points)
    loop.emplace_back(unscaledCoord(pt.x()), unscaledCoord(pt.y()));
  return loop;
}

bool loopContains(const std::vector<Slic3r::Vec2d> &loop, const Slic3r::Vec2d &p)
{
  return pointInPolygon(loop, p);
}

// A strictly interior point of the island (inside `contour`, outside every
// hole) in mm: the longest contour edge's midpoint stepped toward the
// interior. Shrinking fractional steps are retried until the winding tests
// accept one, so thin sections still yield a usable ray origin. Returns mm
// coordinates.
bool interiorPointOnIsland(const Slic3r::ExPolygon &island, Slic3r::Vec2d &out)
{
  const std::vector<Slic3r::Vec2d> outer = unscaledLoop(island.contour);
  if (outer.size() < 3)
    return false;
  std::vector<std::vector<Slic3r::Vec2d>> holes;
  holes.reserve(island.holes.size());
  for (const Slic3r::Polygon &hole : island.holes) {
    std::vector<Slic3r::Vec2d> loop = unscaledLoop(hole);
    if (loop.size() >= 3)
      holes.push_back(std::move(loop));
  }

  // Signed area decides the traversal orientation (libslic3r keeps outer
  // contours CCW; verified rather than trusted).
  double area2 = 0.0;
  for (size_t i = 0, j = outer.size() - 1; i < outer.size(); j = i++) {
    area2 += outer[j].x() * outer[i].y() - outer[i].x() * outer[j].y();
  }
  const bool ccw = area2 > 0.0;

  size_t longest = 0;
  double longestLen = -1.0;
  for (size_t i = 0; i < outer.size(); ++i) {
    const size_t next = (i + 1) % outer.size();
    const double len = (outer[next] - outer[i]).norm();
    if (len > longestLen) {
      longestLen = len;
      longest = i;
    }
  }
  if (longestLen <= 1e-9)
    return false;
  const Slic3r::Vec2d a = outer[longest];
  const Slic3r::Vec2d b = outer[(longest + 1) % outer.size()];
  const Slic3r::Vec2d dir = (b - a) / longestLen;
  // Left of the edge direction is interior for CCW traversal.
  const Slic3r::Vec2d inward = ccw ? Slic3r::Vec2d(-dir.y(), dir.x())
                                   : Slic3r::Vec2d(dir.y(), -dir.x());
  const Slic3r::Vec2d mid = 0.5 * (a + b);
  for (double fraction : {0.25, 0.125, 0.0625, 0.03125, 0.015625}) {
    const Slic3r::Vec2d candidate = mid + inward * (longestLen * fraction);
    if (!loopContains(outer, candidate))
      continue;
    bool inHole = false;
    for (const auto &hole : holes)
      if (loopContains(hole, candidate)) {
        inHole = true;
        break;
      }
    if (!inHole) {
      out = candidate;
      return true;
    }
  }
  return false;
}

} // namespace

CutContourSelection::~CutContourSelection()
{
  // Slic3r::Model frees its objects in clear_objects(); drop the part book
  // keeping raw meshes alive first.
  m_parts.clear();
}

void CutContourSelection::reset()
{
  m_parts.clear();
  m_contourToParts.clear();
  m_ignoredContours.clear();
  m_contourPoints.clear();
  m_model.clear_objects();
  m_instanceIdx = 0;
  m_valid = false;
}

bool CutContourSelection::build(const Slic3r::ModelObject *srcObject,
                                int instanceIdx,
                                const Slic3r::Transform3d &cutMatrix)
{
  reset();
  if (!srcObject || instanceIdx < 0 ||
      size_t(instanceIdx) >= srcObject->instances.size() ||
      srcObject->volumes.empty())
    return false;

  // Upstream ctor (:2082-2093): Cut with the default KeepUpper|KeepLower|
  // KeepAsParts attributes, keep the merged result object, split every
  // splittable volume into connected components.
  Slic3r::Cut cut(srcObject, instanceIdx, cutMatrix);
  const Slic3r::ModelObjectPtrs &cut_objects = cut.perform_with_plane();
  if (cut_objects.empty() || !cut_objects.front())
    return false;
  m_model.add_object(*cut_objects.front());

  Slic3r::ModelObject *splitObj = m_model.objects.front();
  m_instanceIdx = instanceIdx;

  for (int id = int(splitObj->volumes.size()) - 1; id >= 0; --id)
    if (splitObj->volumes[size_t(id)]->is_splittable())
      splitObj->volumes[size_t(id)]->split(1, false); // paint remap happens
                                                      // inside perform_by_contour

  // The plane in world coordinates. The instance linear part is baked into
  // the split meshes, so the world assembly is instance offset + volume
  // offset (see PartEntry::worldOffset); the cut matrix translation is
  // instance-relative (MeshEditService::cutCenterRel), and its linear part
  // third column is the plane normal.
  const Slic3r::Vec3d instOffset =
      splitObj->instances[size_t(instanceIdx)]->get_offset();
  const Slic3r::Vec3d planeCenter = instOffset + cutMatrix.translation();
  Slic3r::Vec3d planeNormal = cutMatrix.linear().col(2);
  if (planeNormal.squaredNorm() < 1e-24)
    return false;
  planeNormal.normalize();

  m_parts.clear();
  m_parts.reserve(splitObj->volumes.size());
  for (const Slic3r::ModelVolume *volume : splitObj->volumes) {
    if (!volume)
      return false;
    PartEntry part;
    part.is_modifier = !volume->is_model_part();
    part.mesh = std::make_shared<const indexed_triangle_set>(
        volume->mesh().its);
    part.worldOffset = instOffset + volume->get_offset();
    if (part.mesh->vertices.empty() || part.mesh->indices.empty())
      return false;
    part.emesh =
        std::make_unique<Slic3r::AABBMesh>(*part.mesh, /*calculate_epsilon=*/true);

    // Above/below classification (upstream :2102-2112): first vertex with a
    // signed plane distance beyond EPSILON decides the side. Evaluated in
    // the exact world frame (the upstream per-volume inverse composition
    // mixes frames for rotated instances; for identity instances both
    // reduce to the same value).
    part.selected = true;
    constexpr double kEpsilon = 1e-5; // upstream bare EPSILON, libslic3r.h
    for (const Slic3r::Vec3f &v : part.mesh->vertices) {
      const Slic3r::Vec3d world = part.worldOffset + v.cast<double>();
      const double p = (world - planeCenter).dot(planeNormal);
      if (std::abs(p) > kEpsilon) {
        part.selected = p > 0.0;
        break;
      }
    }
    m_parts.push_back(std::move(part));
  }

  buildContourMap(planeCenter, planeNormal);
  m_valid = true;
  return true;
}

void CutContourSelection::buildContourMap(const Slic3r::Vec3d &center,
                                          const Slic3r::Vec3d &normal)
{
  m_contourPoints.clear();
  m_contourToParts.clear();
  m_ignoredContours.clear();
  if (m_parts.empty())
    return;

  // Slice the whole object at the cut plane (the ObjectClipper
  // point_per_contour equivalent): merge the model-part meshes into a cut
  // frame with the plane at z = 0 and keep one interior point per island.
  // Any rotation taking the plane normal to +Z defines such a frame; the
  // same matrix maps the found points back.
  const Eigen::Quaterniond rot =
      Eigen::Quaterniond::FromTwoVectors(normal, Slic3r::Vec3d::UnitZ());
  Slic3r::Transform3d worldToCut = Slic3r::Transform3d::Identity();
  worldToCut.linear() = rot.toRotationMatrix();
  worldToCut.translation() = rot.toRotationMatrix() * (-center);

  indexed_triangle_set merged;
  for (const PartEntry &part : m_parts) {
    if (part.is_modifier)
      continue;
    const size_t base = merged.vertices.size();
    merged.vertices.reserve(merged.vertices.size() + part.mesh->vertices.size());
    for (const Slic3r::Vec3f &v : part.mesh->vertices) {
      const Slic3r::Vec3d world = part.worldOffset + v.cast<double>();
      merged.vertices.push_back((worldToCut * world).cast<float>());
    }
    merged.indices.reserve(merged.indices.size() + part.mesh->indices.size());
    for (const Slic3r::Vec3i32 &tri : part.mesh->indices)
      merged.indices.push_back(Slic3r::Vec3i32(int(base) + tri.x(),
                                               int(base) + tri.y(),
                                               int(base) + tri.z()));
  }
  if (merged.vertices.empty() || merged.indices.empty())
    return;

  const std::vector<Slic3r::ExPolygons> sliced = Slic3r::slice_mesh_ex(
      merged, std::vector<float>{0.f}, Slic3r::MeshSlicingParamsEx{});
  if (sliced.empty())
    return;
  const Slic3r::ExPolygons &islands = sliced.front();

  m_contourToParts.resize(islands.size());
  for (size_t islandIdx = 0; islandIdx < islands.size(); ++islandIdx) {
    Slic3r::Vec2d interior{0.0, 0.0};
    if (!interiorPointOnIsland(islands[islandIdx], interior))
      continue;
    const Slic3r::Vec3d world =
        (worldToCut.inverse() *
         Slic3r::Vec3d(interior.x(), interior.y(), 0.0).homogeneous())
            .head<3>();
    m_contourPoints.push_back(world);

    // Upstream :2123-2148: cast rays both ways along the plane normal from
    // a hair off the plane and record the parts each direction lands
    // inside. The part meshes are world-oriented (translation-only lift),
    // so the ray passes through unchanged.
    const Slic3r::Vec3d projected =
        world + (center - world).dot(normal) * normal;
    for (std::size_t partId = 0; partId < m_parts.size(); ++partId) {
      const PartEntry &part = m_parts[partId];
      for (double d : {-1.0, 1.0}) {
        const Slic3r::Vec3d src =
            (projected + d * 0.01 * normal) - part.worldOffset;
        const Slic3r::AABBMesh::hit_result hit =
            part.emesh->query_ray_hit(src, d * normal);
        if (hit.is_inside()) {
          if (d == 1.0)
            m_contourToParts[islandIdx].first.push_back(partId);
          else
            m_contourToParts[islandIdx].second.push_back(partId);
        }
      }
    }
  }
}

bool CutContourSelection::isPartSelected(int partIdx) const
{
  return partIdx >= 0 && size_t(partIdx) < m_parts.size()
             ? m_parts[size_t(partIdx)].selected
             : false;
}

bool CutContourSelection::togglePartSelection(int partIdx)
{
  if (partIdx < 0 || size_t(partIdx) >= m_parts.size())
    return false;
  m_parts[size_t(partIdx)].selected = !m_parts[size_t(partIdx)].selected;
  recomputeIgnoredContours();
  return true;
}

// Upstream PartSelection::turn_over_selection (GLGizmoCut.cpp:2352-2356):
// the plane flip keeps the physical parts (the plane geometry is invariant
// under the local half-turn) and turns every selected flag over, then
// recomputes the ignored contours exactly like a toggle.
void CutContourSelection::turnOverSelection()
{
  if (!m_valid)
    return;
  for (PartEntry &part : m_parts)
    part.selected = !part.selected;
  recomputeIgnoredContours();
}

void CutContourSelection::recomputeIgnoredContours()
{
  // Upstream toggle_selection tail (:2307-2319): a contour is ignored when
  // any part above it shares a selected state with any part below it -- the
  // joined region the split will not separate.
  m_ignoredContours.clear();
  for (size_t contId = 0; contId < m_contourToParts.size(); ++contId) {
    const auto &partsAbove = m_contourToParts[contId].first;
    const auto &partsBelow = m_contourToParts[contId].second;
    for (std::size_t upper : partsAbove) {
      const bool upperSel = m_parts[upper].selected;
      if (std::find_if(partsBelow.begin(), partsBelow.end(),
                       [this, upperSel](std::size_t i) {
                         return m_parts[i].selected == upperSel;
                       }) != partsBelow.end()) {
        m_ignoredContours.push_back(contId);
        break;
      }
    }
  }
}

int CutContourSelection::pickPartByRay(const Slic3r::Vec3d &rayOrigin,
                                       const Slic3r::Vec3d &rayDir) const
{
  const double len = rayDir.norm();
  if (!m_valid || len < 1e-12)
    return -1;
  const Slic3r::Vec3d dir = rayDir / len;
  int best = -1;
  double bestDist = std::numeric_limits<double>::infinity();
  for (std::size_t id = 0; id < m_parts.size(); ++id) {
    const PartEntry &part = m_parts[id];
    const Slic3r::Vec3d src = rayOrigin - part.worldOffset;
    const Slic3r::AABBMesh::hit_result hit =
        part.emesh->query_ray_hit(src, dir);
    if (hit.is_hit() && hit.distance() < bestDist) {
      bestDist = hit.distance();
      best = int(id);
    }
  }
  return best;
}

bool CutContourSelection::isOneObject() const
{
  // Upstream :2259-2271: the contour bookkeeping is not trusted for
  // self-intersecting objects; the parts themselves decide.
  if (m_parts.size() < 2)
    return true;
  return std::all_of(m_parts.begin(), m_parts.end(),
                     [this](const PartEntry &part) {
                       return part.is_modifier ||
                              part.selected == m_parts.front().selected;
                     });
}

std::vector<Slic3r::Cut::Part> CutContourSelection::cutParts() const
{
  std::vector<Slic3r::Cut::Part> parts;
  parts.reserve(m_parts.size());
  for (const PartEntry &part : m_parts)
    parts.push_back({part.selected, part.is_modifier});
  return parts;
}

bool CutContourSelection::isModifierPart(int partIdx) const
{
  return partIdx >= 0 && size_t(partIdx) < m_parts.size()
             ? m_parts[size_t(partIdx)].is_modifier
             : false;
}

int CutContourSelection::selectedPartCount() const
{
  int count = 0;
  for (const PartEntry &part : m_parts)
    if (part.selected)
      ++count;
  return count;
}

void CutContourSelection::appendPartTriangles(
    int partIdx, std::vector<Slic3r::Vec3f> &out) const
{
  if (partIdx < 0 || size_t(partIdx) >= m_parts.size())
    return;
  const PartEntry &part = m_parts[size_t(partIdx)];
  const Slic3r::Vec3f offset = part.worldOffset.cast<float>();
  out.reserve(out.size() + part.mesh->indices.size() * 3);
  for (const Slic3r::Vec3i32 &tri : part.mesh->indices)
    for (int c = 0; c < 3; ++c)
      out.push_back(part.mesh->vertices[size_t(tri[c])] + offset);
}

} // namespace OWzx
