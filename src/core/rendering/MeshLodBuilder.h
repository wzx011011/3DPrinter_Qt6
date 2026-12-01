#pragma once

#include <QtGlobal>

#include "core/rendering/PrepareSceneData.h"

#include <vector>

namespace OWzx
{

// Builds a compact vertex-clustered LOD1 triangle index buffer that reuses
// the original positions buffer (0 extra vertex buffer VRAM) for large meshes.
// Returns an empty vector when the mesh has fewer than 150k triangles or when
// clustering does not achieve meaningful decimation.
std::vector<quint32> buildSpatialGridLod1(
    const std::vector<float> &positions,
    const std::vector<quint32> &indices,
    const PrepareSceneData::ModelBounds &bounds,
    quint32 targetTriangles = 180000);

} // namespace OWzx
