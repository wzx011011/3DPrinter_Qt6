#pragma once

#include "core/rendering/PreviewToolpathGeometry.h"
#include <rhi/qrhi.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <initializer_list>

namespace OWzx {

struct PreviewExtrusionTemplate
{
  const PreviewTemplateVertex *vertices;
  const std::uint16_t *indices;
  quint32 vertexBytes;
  quint32 indexBytes;
};

// Static upload only. Keep the shared geometry, winding, face order, and
// interpolated attributes identical to the CPU and non-Metal paths.
inline PreviewExtrusionTemplate previewExtrusionTemplateForUpload(QRhi::Implementation backend)
{
  const auto &vertices = stadiumTemplateVertices();
  const auto &indices = stadiumTemplateIndices();
  constexpr auto indexBytes = quint32(sizeof(indices));
  if (backend != QRhi::Metal)
    return {vertices.data(), indices.data(), quint32(sizeof(vertices)), indexBytes};

  // On Metal with 4x MSAA, triangles sharing both indices of an edge can
  // change each other's sample colors at unchanged depth. Break every edge
  // at one or both ends. Disjoint faces may still use the same copy.
  struct MetalTemplate {
    std::array<PreviewTemplateVertex, 31> vertices;
    std::array<std::uint16_t, 96> indices;
  };
  static const auto metal = [] {
    const auto &source = stadiumTemplateVertices();
    MetalTemplate mesh{{}, stadiumTemplateIndices()};
    std::copy(source.begin(), source.end(), mesh.vertices.begin());
    auto next = source.size();
    // Faces 0..15 are the eight body quads. Faces 16..31 alternate
    // start/end caps. Each row names one source vertex and all faces
    // using its second copy. The five unlisted vertices are independent.
    const auto duplicate = [&](std::uint16_t vertex, std::initializer_list<unsigned> faces) {
      Q_ASSERT(next < mesh.vertices.size() && vertex < source.size());
      mesh.vertices[next] = source[vertex];
      for (unsigned face : faces) {
        Q_ASSERT(face < mesh.indices.size() / 3);
        for (unsigned j = 3 * face; j < 3 * face + 3; ++j)
          if (mesh.indices[j] == vertex)
            mesh.indices[j] = std::uint16_t(next);
      }
      ++next;
    };
    duplicate(0, {14, 16});
    duplicate(2, {2, 4, 5});
    duplicate(4, {8, 22});
    duplicate(6, {10, 28});
    duplicate(15, {12, 29});
    duplicate(8, {15, 17});
    duplicate(9, {0, 19});
    duplicate(10, {2, 21});
    duplicate(11, {5, 7, 21});
    duplicate(12, {6, 25});
    duplicate(13, {8, 25});
    duplicate(14, {11, 13, 29});
    duplicate(16, {16, 20, 24, 28});
    Q_ASSERT(next == mesh.vertices.size());
    return mesh;
  }();
  return {metal.vertices.data(), metal.indices.data(), quint32(sizeof(metal.vertices)), indexBytes};
}

} // namespace OWzx
