#include "RhiViewport.h"

#include "core/rendering/GizmoCenter.h"
#include "core/rendering/GizmoMath.h"

#include <QMouseEvent>
#include <QVector4D>

#include <algorithm>
#include <cmath>

// ============================================================================
// ViewportGizmoInput.cpp -- the transform-gizmo input helpers of RhiViewport
// (Batch 4B: split out of ViewportInputController.cpp to keep that TU under
// the PHASE-D-SIZE 2000-line guard; same class, same private contract).
// Contents: the gizmo pivot resolution (currentGizmoCenter), the exact
// grabber-body pick (pickGizmoAxisAt, Batch 4B extended scale-handle ids),
// the hover-side hit test (updateGizmoHandleHover) and the drag-state reset.
// ============================================================================

// ===========================================================================
// Phase 69/70: gizmo-axis picking helpers
// ===========================================================================
QVector3D RhiViewport::currentGizmoCenter() const
{
  // P15.11 (MULTICENTER): pivot on the union AABB of ALL selected objects
  // (upstream Selection::get_bounding_box().center()), matching the center the
  // renderer draws the gizmo at. Falls back to the back-compat single index
  // when only that legacy property was written.
  // PER-INSTANCE-SEL: an instance-scoped selection pivots on THAT instance's
  // world bbox (m_pickBatches carry per-instance identities), not instance
  // 0's — the drawn gizmo and the drag math stay on the same center.
  QList<int> indices;
  indices.reserve(m_selectedSourceObjectIndices.size());
  for (const QVariant &entry : m_selectedSourceObjectIndices)
    indices.append(entry.toInt());
  if (indices.isEmpty() && m_selectedSourceObjectIndex >= 0)
    indices.append(m_selectedSourceObjectIndex);
  return GizmoCenter::fromSelectedIndices(indices, m_pickBatches, m_selectedInstanceIndex, m_selectedInstances);
}

int RhiViewport::pickGizmoAxisAt(const QPointF &position)
{
  if (m_selectedSourceObjectIndex < 0 && m_selectedSourceObjectIndices.isEmpty())
    return 0;
  updatePickingMetadata();
  const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
  if (viewSize.width() <= 0 || viewSize.height() <= 0)
    return 0;
  const float aspect = float(viewSize.width()) / float(viewSize.height());
  const QQuaternion orient = currentGizmoOrientation();
  if (m_gizmoMode == GizmoMove)
  {
    return GizmoMath::pickMoveAxis(
        float(position.x()), float(position.y()), viewSize,
        m_camera.projMatrix(aspect), m_camera.viewMatrix(),
        currentGizmoCenter(), m_camera.eye(),
        /*hasSelection=*/true, orient);
  }
  if (m_gizmoMode == GizmoRotate)
  {
    return GizmoMath::pickRotateAxis(
        float(position.x()), float(position.y()), viewSize,
        m_camera.projMatrix(aspect), m_camera.viewMatrix(),
        currentGizmoCenter(), m_camera.eye(),
        /*hasSelection=*/true, orient);
  }
  if (m_gizmoMode == GizmoScale)
  {
    return GizmoMath::pickScaleAxis(
        float(position.x()), float(position.y()), viewSize,
        m_camera.projMatrix(aspect), m_camera.viewMatrix(),
        currentGizmoCenter(), m_camera.eye(),
        /*hasSelection=*/true, orient);
  }
  return 0;
}

// Batch 4B: hover-side grabber hit test. Same exact-body picking as the
// press path (pickGizmoAxisAt), gated to the three transform gizmos with a
// live selection and a free mouse button. The change fires update() so the
// renderer's gizmoFx uniform recolor lands the same frame.
void RhiViewport::updateGizmoHandleHover(const QPointF &position)
{
  int handle = 0;
  if (m_dragButton == Qt::NoButton
      && (m_gizmoMode == GizmoMove || m_gizmoMode == GizmoRotate
          || m_gizmoMode == GizmoScale)
      && (m_selectedSourceObjectIndex >= 0
          || !m_selectedSourceObjectIndices.isEmpty())) {
    handle = pickGizmoAxisAt(position);
  }
  if (handle != m_hoveredGizmoHandle) {
    m_hoveredGizmoHandle = handle;
    update();
  }
}

void RhiViewport::resetGizmoDragState()
{
  m_gizmoDragging = false;
  m_gizmoAxis = 0;
  m_gizmoDragMode = GizmoMove;
  m_gizmoDragStartT = 0.f;
  m_gizmoMoveEmittedT = 0.f;
  m_gizmoRotateStartAngle = 0.f;
  m_gizmoDragCenter = {};
}

