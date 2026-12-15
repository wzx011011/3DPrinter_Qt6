#pragma once

#include <libslic3r/Model.hpp>

namespace OWzx
{
// Match TriangleMesh::transformed_bounding_box. Only a diagonal linear
// transform lets the two stored extrema represent every output axis exactly.
inline Slic3r::BoundingBoxf3 transformedMeshBounds(const Slic3r::TriangleMesh &mesh,
                                                 const Slic3r::Transform3d &matrix)
{
  if (mesh.its.vertices.empty())
    return {};
  if (mesh.empty() || !matrix.linear().isDiagonal(0.0))
    return mesh.transformed_bounding_box(matrix);

  // Merge points as upstream does. The two-corner constructor rejects
  // zero thickness, and a reflection may reverse just one axis.
  Slic3r::BoundingBoxf3 bounds;
  bounds.merge(Slic3r::Vec3d(matrix * mesh.stats().min.cast<double>()));
  bounds.merge(Slic3r::Vec3d(matrix * mesh.stats().max.cast<double>()));
  return bounds;
}

// Keep the model-part filter and transform order of ModelObject::instance_bounding_box.
inline Slic3r::BoundingBoxf3 instanceWorldBounds(const Slic3r::ModelObject &object, size_t index)
{
  Slic3r::BoundingBoxf3 bounds;
  if (index >= object.instances.size())
    return bounds;
  const auto *instance = object.instances[index];
  if (!instance)
    return bounds;
  const auto &matrix = instance->get_matrix();
  for (const auto *volume : object.volumes)
    if (volume && volume->is_model_part())
      bounds.merge(OWzx::transformedMeshBounds(volume->mesh(), matrix * volume->get_matrix()));
  return bounds;
}
} // namespace OWzx
