#pragma once

#include <QtGlobal>

#include "core/rendering/PrepareSceneData.h"

#include <cstddef>
#include <vector>

namespace OWzx
{

// Minimum index count (1.2M triangles) before interactive camera LOD1 is built.
// Meshes below this threshold render at full LOD0 even during camera orbit so
// detailed CAD/parametric models never pop or simplify while rotating.
inline constexpr size_t kInteractiveLodMinIndexCount = 3600000;
inline constexpr quint32 kInteractiveLodDefaultTargetTriangles = 450000;
inline constexpr float kInteractiveLodDefaultTargetError = 0.0025f;

// Builds a topology-, border-, and normal-preserving LOD1 triangle index buffer
// via meshopt_simplifyWithAttributes (reusing the original vertex buffer with
// zero extra vertex-buffer VRAM) for ultra-dense meshes (> 1.2M triangles).
// Returns an empty vector when the mesh is below minIndexCount, invalid, or
// cannot be reduced by at least 30% within targetError.
std::vector<quint32> buildInteractiveLod1(
    const std::vector<float> &positions,
    const std::vector<float> &normals,
    const std::vector<quint32> &indices,
    const PrepareSceneData::ModelBounds &bounds,
    quint32 targetTriangles = kInteractiveLodDefaultTargetTriangles,
    size_t minIndexCount = kInteractiveLodMinIndexCount,
    float targetError = kInteractiveLodDefaultTargetError);

} // namespace OWzx
