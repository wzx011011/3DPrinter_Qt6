// ===========================================================================
// Phase 113 (MEASURE-02): pure-CPU MeshRaycaster port implementation.
// See MeshRaycaster.h for the upstream anchor + MR-01/MR-02 contracts.
// ===========================================================================

#include "MeshRaycaster.h"

#include <cmath>
#include <stdexcept>

namespace OWzx {
namespace {
std::shared_ptr<const indexed_triangle_set>
checkedMesh(std::shared_ptr<const indexed_triangle_set> mesh)
{
  // Validate once, before either AABBMesh or its_face_normals reads a vertex.
  if (!mesh || mesh->vertices.empty() || mesh->indices.empty())
    throw std::invalid_argument("MeshRaycaster requires a non-empty mesh");
  for (const auto &vertex : mesh->vertices)
    if (!vertex.allFinite())
      throw std::invalid_argument("MeshRaycaster requires finite vertices");
  for (const auto &face : mesh->indices)
    for (int i = 0; i < 3; ++i)
      if (static_cast<size_t>(face(i)) >= mesh->vertices.size())
        throw std::invalid_argument("MeshRaycaster triangle index out of range");
  return mesh;
}

bool normalizeRay(const Slic3r::Vec3d &origin, const Slic3r::Vec3d &direction,
                  Slic3r::Vec3d &unit)
{
  const double length = direction.norm();
  if (!origin.allFinite() || !std::isfinite(length) || length <= 0)
    return false;
  unit = direction / length;
  return true;
}
} // namespace

MeshRaycaster::MeshRaycaster(std::shared_ptr<const indexed_triangle_set> its,
                             bool calculate_epsilon)
    : m_its(checkedMesh(std::move(its)))
    // AABBMesh builds the BVH once here (AABBMesh.cpp:14-31 init()). The
    // calculate_epsilon flag mirrors upstream MeshUtils.hpp:166
    // (`m_emesh(*m_mesh, true)`): true => derive the ray-triangle epsilon
    // from the average edge length; false => default 1e-6.
    , m_emesh(*m_its, calculate_epsilon)
    // its_face_normals (TriangleMesh.hpp:328) mirrors upstream
    // MeshUtils.hpp:167 `m_normals(its_face_normals(m_mesh->its))`.
    , m_normals(Slic3r::its_face_normals(*m_its))
{
}

MeshRaycasterHit MeshRaycaster::rayCast(const Slic3r::Vec3d &rayOrigin,
                                        const Slic3r::Vec3d &rayDir) const
{
  // Mirror of upstream unproject_on_mesh / closest_hit
  // (MeshUtils.cpp:436 `m_emesh.query_ray_hits(point, direction)` +
  // :532 closest_hit which takes the nearest hit). We use the single-hit
  // query_ray_hit() (AABBMesh.hpp:118) which already returns the closest --
  // it is the libslic3r primitive closest_hit builds on.
  //
  // Phase 113 REVIEW M-01: AABBMesh::query_ray_hit asserts
  // is_approx(dir.norm(), 1.) at entry (AABBMesh.cpp:154). Normalize
  // defensively so callers (including SceneRaycaster's inverse-transformed
  // mesh-local dir under non-uniform scale) never trip the Debug assert.
  Slic3r::Vec3d normalizedDir;
  if (!normalizeRay(rayOrigin, rayDir, normalizedDir))
    return {};
  const Slic3r::AABBMesh::hit_result result = m_emesh.query_ray_hit(rayOrigin, normalizedDir);

  MeshRaycasterHit out;
  if (!result.is_hit())
    return out; // hit == false, no intersection

  out.hit      = true;
  // position()/normal() are in the same mesh-local space as the ray the
  // caller passed in (the caller is responsible for the world->mesh inverse
  // transform -- mirror of MeshUtils.cpp:432-434).
  out.position = result.position().cast<float>();
  out.normal   = result.normal().cast<float>();
  out.facetIdx = static_cast<std::size_t>(result.face());
  return out;
}

std::vector<MeshRaycasterHit> MeshRaycaster::rayCastAll(
    const Slic3r::Vec3d &rayOrigin, const Slic3r::Vec3d &rayDir) const
{
  // Mirror upstream unproject_on_mesh's query_ray_hits (MeshUtils.cpp:456):
  // every intersection along the ray, sorted near -> far by AABBMesh.
  std::vector<MeshRaycasterHit> out;
  Slic3r::Vec3d normalizedDir;
  if (!normalizeRay(rayOrigin, rayDir, normalizedDir))
    return {};
  const std::vector<Slic3r::AABBMesh::hit_result> results =
      m_emesh.query_ray_hits(rayOrigin, normalizedDir);
  out.reserve(results.size());
  for (const Slic3r::AABBMesh::hit_result &result : results) {
    if (!result.is_hit())
      continue;
    MeshRaycasterHit hit;
    hit.hit = true;
    hit.position = result.position().cast<float>();
    hit.normal = result.normal().cast<float>();
    hit.facetIdx = static_cast<std::size_t>(result.face());
    out.push_back(hit);
  }
  return out;
}

Slic3r::Vec3f MeshRaycaster::triangleNormal(std::size_t facetIdx) const
{
  // Mirror of upstream MeshRaycaster::get_triangle_normal (MeshUtils.cpp:412).
  if (facetIdx >= m_normals.size())
    return Slic3r::Vec3f::Zero();
  return m_normals[facetIdx];
}

} // namespace OWzx
