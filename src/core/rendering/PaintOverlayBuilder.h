#pragma once

#include "core/rendering/SceneRenderStore.h"
#include <libslic3r/TriangleMesh.hpp>
#include <limits>

namespace OWzx {

// Positions are shared by every instance. Invalid triangles must be rejected
// as a unit to keep the following range aligned and its indices local.
inline void appendPaintSurface(PaintOverlay &overlay, const indexed_triangle_set &mesh,
                               const Slic3r::Transform3d &local, int source, int volume, int state)
{
  constexpr auto limit = std::numeric_limits<quint32>::max();
  if (mesh.vertices.size() > limit || size_t(overlay.positions.size()) > limit - mesh.vertices.size()
      || mesh.indices.size() > limit / 3 || size_t(overlay.indices.size()) > limit - 3 * mesh.indices.size())
    return;
  const quint32 base = quint32(overlay.positions.size());
  const quint32 first = quint32(overlay.indices.size());
  for (const auto &face : mesh.indices) {
    if (size_t(face[0]) >= mesh.vertices.size() || size_t(face[1]) >= mesh.vertices.size()
        || size_t(face[2]) >= mesh.vertices.size())
      continue;
    for (int corner = 0; corner < 3; ++corner)
      overlay.indices.append(base + quint32(face[corner]));
  }
  const auto count = quint32(overlay.indices.size()) - first;
  if (!count)
    return;
  for (const auto &vertex : mesh.vertices) {
    const Slic3r::Vec3d p = local * vertex.cast<double>();
    overlay.positions.append(QVector3D(float(p.x()), float(p.y()), float(p.z())));
  }
  overlay.ranges.append(PaintOverlay::Range{source, volume, state, first, count});
}

} // namespace OWzx
