#pragma once

#include <QSet>
#include <QList>
#include <QVector3D>

// GizmoCenter only needs the POD bounds fields, but the batch type lives in
// PrepareSceneData.h. That header is lightweight (Qt Core only - no QRhi,
// no libslic3r), so including it here keeps this header test-friendly.
#include "core/rendering/PrepareSceneData.h"

// Gizmo center computation (Phase 67, GWIRE-02). Free functions in a namespace
// so they can be unit-tested without linking the full RhiViewportRenderer
// (which would drag in QRhi + libslic3r). RhiViewportRenderer::computeGizmoCenter
// forwards to fromSelectedIndices().
namespace GizmoCenter
{
using InstanceSet = QSet<QPair<int, int>>;

inline bool matchesInstance(const InstanceSet &rows, int primaryRow, int source, int row)
{
  return rows.isEmpty() ? primaryRow < 0 || row == primaryRow : rows.contains({source, row});
}

// P15.11 (MULTICENTER): midpoint of the union AABB of all batches belonging to
// ANY of `selectedSourceObjectIndices` (upstream Selection::get_bounding_box()
// unions the bounds of every selected volume before taking the center).
// Returns origin (0,0,0) when the list is empty or no listed index is found in
// `batches` (stale selection).
// PER-INSTANCE-SEL: instanceIndex >= 0 unions only the batches of that
// instance row (upstream pivots on the clicked instance's bbox); < 0 keeps
// the object-level union.
QVector3D fromSelectedIndices(const QList<int> &selectedSourceObjectIndices,
                              const QList<PrepareSceneData::ModelBatch> &batches,
                              int instanceIndex = -1,
                              const InstanceSet &rows = {});

// Single-index convenience overload (kept for the picking-path callers and the
// GWIRE-02 tests); delegates to fromSelectedIndices().
// Returns the midpoint of the union AABB of all batches whose sourceObjectIndex
// matches `selectedSourceObjectIndex`. Returns origin (0,0,0) when the index is
// < 0 or not found in `batches`.
QVector3D fromSelectedBatch(int selectedSourceObjectIndex,
                            const QList<PrepareSceneData::ModelBatch> &batches);

// P0 (PAINT-CLIP-SHARED): bounding sphere of the union AABB of all batches
// belonging to `selectedSourceObjectIndices`, in the render/GL world frame
// (plate shift already baked into the batch bounds). center + radius are the
// exact inputs the typed PaintClippingState needs, so the CPU paint paths, the
// brush cursor and the fragment-shader uniform all derive their section plane
// from one rule. valid == false when no selected batch is present.
struct Sphere
{
  QVector3D center;
  float radius = 0.0f;
  bool valid = false;
};
Sphere sphereFromSelectedIndices(const QList<int> &selectedSourceObjectIndices,
                                 const QList<PrepareSceneData::ModelBatch> &batches,
                                 int instanceIndex = -1);
}
