#pragma once

#include <QtGlobal>

#include <vector>

namespace OWzx
{

// Crease-aware smooth vertex normals for indexed triangle soups.
//
// Upstream renders curved model surfaces through per-vertex (gouraud) or
// per-face (flat) pipelines; the Qt6 instanced model path replaced both with
// screen-space derivative face normals (model_instanced.frag), which shades
// every triangle flat and makes curved meshes (spheres, cylinders, Benchy
// hulls) read as faceted low-poly solids. This generator restores smooth
// shading WITHOUT smearing hard edges:
//
//  1. Per-face normals are computed with the cross product (area-weighted).
//  2. Faces joined by a shared manifold edge whose dihedral angle
//     (face-normal angle) is <= creaseAngleDeg are merged into one smooth
//     patch (union-find over faces). 35 deg keeps sphere/cylinder strips
//     smooth while every cube/chamfer edge (90 deg) stays crisp.
//  3. A triangle corner is assigned the smooth patch of its face; a mesh
//     vertex touched by faces of k distinct patches is SPLIT into k output
//     vertices (same position, patch-averaged normal) and the corner indices
//     are remapped. A cube therefore keeps three crisp 90 deg corner normals
//     instead of one smeared diagonal.
//
// Only edges with exactly two valid faces join patches. Edge sorting is
// local to each lower endpoint. O(V + F) storage is used once per chunk
// creation (MeshChunk::create) -- never per frame, and the pick BVH / LOD1
// builders consume the remapped positions/indices afterwards so pick == draw.
namespace SmoothNormals
{

// Default crease threshold (degrees). Upstream CAD-style exporters use the
// same ~30-40 deg band; 35 keeps stl_curve tessellations smooth and hard
// edges hard.
constexpr float kDefaultCreaseAngleDeg = 35.0f;

// Appends split vertices for (source vertex, smooth patch) pairs.
//   positions      - in/out; tightly packed xyz triples. The output is the
//                    COMPACTED split-vertex set (unreferenced source vertices
//                    and their normals never reach the GPU upload).
//   indices        - in/out; triangle corner indices are remapped onto the
//                    split vertices. Every emitted index is < the output
//                    vertex count; out-of-range input corners collapse onto
//                    the face's first valid corner (degenerate but in range).
//   outNormals     - receives exactly 3 floats per OUTPUT vertex (positions
//                    size / 3 after the call), unit length; degenerate
//                    accumulations fall back to (0, 1, 0).
// Returns the output vertex count.
qsizetype computeCreaseAwareNormals(std::vector<float> &positions,
                                    std::vector<quint32> &indices,
                                    std::vector<float> &outNormals,
                                    float creaseAngleDeg = kDefaultCreaseAngleDeg);

} // namespace SmoothNormals

} // namespace OWzx
