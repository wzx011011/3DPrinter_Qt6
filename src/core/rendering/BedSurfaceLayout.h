#pragma once

#include <QtGlobal>

#include <QVector>

class QVector3D;

namespace OWzx
{

// Batch 4B: pure multi-plate bed-surface layout helpers.
//
// Upstream renders EVERY PartPlate with its own branded bed texture and 3D
// bed model (PartPlate::render renders per-plate; each plate's Bed3D draws
// its own logo texture + model). The Qt renderer previously drew the bed
// texture quad only on the current plate and re-baked the whole bed-model
// vertex array on every plate switch (a multi-MB CPU rebuild per click).
// These helpers are the pure layout layer the renderer consumes:
//
//   - plateQuadVertices(): the textured bed-quad batch covering EVERY plate
//     at its grid offset (one shared texture, one batched draw).
//   - bakeBedModelForPlates(): the bed STL triangle stream re-centered onto
//     EVERY plate (per-plate draw ranges), baked from the CACHED base arrays.
//   - bedModelBakeKey()/shouldRebakeBedModel(): the content key that gates
//     the GPU re-bake -- a plate SWITCH never changes the key, only a real
//     layout/STL change does, so switching plates no longer re-parses or
//     re-uploads the vendor bed mesh.
//
// All functions are pure CPU math (no QRhi / renderer dependencies) so the
// unit tests drive the exact geometry the passes upload.
namespace BedSurfaceLayout
{

// The bed-texture vertex layout the bed_texture pipeline binds:
// {pos.xyz, uv.xy} -- 5 floats, 20 bytes (renderer BedTextureVertex).
struct TexturedVertex
{
  float x, y, z, u, v;
};

// Builds the textured bed-quad batch (6 vertices per plate) covering every
// plate in the grid. `originX/originY` is the plate-0 base origin (the
// per-plate stride comes from PrepareSceneData::plateGridOffset, passed in
// precomputed to keep this unit pure). v grows with the bed's +depth axis,
// matching the QRhi image-top-at-v=0 upload convention.
QVector<TexturedVertex> plateQuadVertices(
    const QVector<float> &plateOffsetXs,   // per-plate grid offset X (scene)
    const QVector<float> &plateOffsetZs,   // per-plate grid offset Z (scene)
    float bedWidth, float bedDepth,
    float originX, float originY,
    float hoverY);

// Bake content key for the cached 3D bed mesh: the STL generation plus the
// FULL layout the bake depends on. Deliberately EXCLUDES the current-plate
// index -- a plate switch must never invalidate the bake (all plates are
// resident at once).
quint64 bedModelBakeKey(qint64 bedModelGeneration, int plateCount,
                        float bedWidth, float bedDepth,
                        float originX, float originY);

// Re-bake decision: 0 = nothing resident (first upload / GPU reset), and a
// key mismatch (layout or STL changed) forces a re-bake. A plate switch
// keeps the key identical and returns false.
bool shouldRebakeBedModel(quint64 residentKey, quint64 incomingKey);

// Baked bed-model batch: interleaved Vertex floats ({x,y,z,r,g,b,a}, 7 per
// vertex) + parallel per-face normals (3 per vertex) + the per-plate draw
// ranges into those arrays.
struct BakedBedModel
{
  QVector<float> vertices;      // 7 floats per vertex (Vertex layout)
  QVector<float> normals;       // 3 floats per vertex (face normals)
  QVector<int> plateFirstVertex;
  QVector<int> plateVertexCount;
  int totalVertexCount() const { return vertices.size() / 7; }
  bool isEmpty() const { return vertices.isEmpty(); }
};

// Re-centers the parsed base triangle stream (scene coords, 3 floats per
// vertex, NO plate offset) onto EVERY plate center and emits the per-plate
// lit draw batch. The raw stream's bbox is computed internally (the
// upstream Bed3D::update_model_offset centering) and every plate copy
// carries the -0.44 sit offset. Normals are flat per-face, matching the
// bed-model lit pipeline contract.
BakedBedModel bakeBedModelForPlates(
    const QVector<float> &basePositions,   // 3 floats per vertex, scene coords
    int plateCount,
    float bedWidth, float bedDepth,
    float originX, float originY,
    const QVector<float> &plateOffsetXs,
    const QVector<float> &plateOffsetZs);

} // namespace BedSurfaceLayout

} // namespace OWzx
