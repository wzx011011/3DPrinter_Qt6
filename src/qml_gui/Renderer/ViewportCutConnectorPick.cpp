// ViewportCutConnectorPick.cpp -- 5.2 batches B4 connector-pin pick wiring
// for RhiViewport, split out of ViewportInputController.cpp (PHASE-E-SIZE;
// the RhiViewport class already spans multiple TUs, e.g.
// ViewportPlateIcons.cpp). Covers: the pin-proximity click resolution
// (select, never place a duplicate), the Shift/Alt rubber-band rectangle
// start/finish, and the real-cut-plane placement pick
// (upstream GLGizmoCut.cpp:3945-3978 connector selection +
// unproject_on_cut_plane :3694).
#include "RhiViewport.h"

#include "core/rendering/CutPlaneFrame.h"
#include "core/rendering/GizmoMath.h"

#include <QMouseEvent>

#include <algorithm>

// ===========================================================================
// v5.13: cut connector-pin pick wiring (place connector on click). The
// placement point is the pick ray's intersection with the REAL cut plane
// (upstream unproject_on_cut_plane, GLGizmoCut.cpp:3694) -- not the mesh
// surface hit -- so the pin always straddles the plane that actually cuts.
// 5.2 batch B4: a click ON an existing pin selects it (never places a
// duplicate on top), and Shift/Alt on empty plane space starts the pin
// rectangle drag (upstream process_selection_rectangle, :3959-3978).
// ===========================================================================
bool RhiViewport::emitCutConnectorPickIfActive(const QPointF &position,
                                               Qt::KeyboardModifiers modifiers)
{
  // Only the unified cut gizmo with connector editing on drives this path
  // (the press branch additionally guards m_cutConnectorEditing).
  if (m_gizmoMode != GizmoCut || !m_cutConnectorEditing)
    return false;

  // Pin hit first: selecting an existing pin always wins over placement.
  const int pinHit = pickCutConnectorPinAt(position);
  if (pinHit >= 0) {
    emit cutConnectorPinPicked(pinHit, int(modifiers));
    return false;
  }

  // Shift (additive select) / Alt (deselect) on empty plane space starts the
  // rubber-band pin rectangle instead of placing a pin.
  if (modifiers & (Qt::ShiftModifier | Qt::AltModifier)) {
    m_rectSelectActive = true;
    m_pressModifiers = modifiers;
    m_rectSelectStart = position;
    updateSelectionRubberBand(position);
    return true;
  }

  QVector3D planeCenter, planeNormal;
  if (!cutPlacementPlane(planeCenter, planeNormal))
    return false;

  const int pickedSourceIndex = pickSourceObjectAt(position);
  if (pickedSourceIndex < 0)
    return false;

  const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
  if (viewSize.width() <= 1 || viewSize.height() <= 1)
    return false;
  const float aspect = float(viewSize.width()) / float(viewSize.height());
  auto [rayOrigin, rayDirection] = GizmoMath::computeRay(
      float(position.x()), float(position.y()),
      viewSize,
      m_camera.projMatrix(aspect), m_camera.viewMatrix());

  const float denom = QVector3D::dotProduct(planeNormal, rayDirection);
  if (qFuzzyIsNull(denom))
    return false; // ray parallel to the cut plane
  const float t = QVector3D::dotProduct(planeNormal, planeCenter - rayOrigin) / denom;
  if (t <= 0.f)
    return false; // plane behind the camera
  emit cutConnectorPickRequested(rayOrigin + rayDirection * t, pickedSourceIndex);
  return false;
}

// 5.2 batch B4 (upstream hovers the connector bodies before click routing,
// GLGizmoCut.cpp:3945-3957): the nearest pin whose projected base position
// sits within the same 14 px tolerance the cut-plane grabbers use.
int RhiViewport::pickCutConnectorPinAt(const QPointF &position) const
{
  const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
  if (viewSize.width() <= 1 || viewSize.height() <= 1)
    return -1;
  int best = -1;
  float bestDist = 14.f;
  for (int i = 0; i < m_advancedCutConnectorPositions.size(); ++i) {
    const QVector3D world = m_advancedCutConnectorPositions.at(i).value<QVector3D>();
    const QPointF screen = projectWorldToScreen(world.x(), world.y(), world.z());
    if (screen.isNull())
      continue;
    const float dist = float(QVector2D(float(screen.x() - position.x()),
                                       float(screen.y() - position.y())).length());
    if (dist <= bestDist) {
      bestDist = dist;
      best = i;
    }
  }
  return best;
}

// 5.2 batch B4: finish the pin rectangle drag (upstream
// process_selection_rectangle: every pin whose projected position lies
// inside the rect is selected; the rectangle state decides select vs
// deselect -- here Shift = select, Alt = deselect).
void RhiViewport::finishPinRectSelect()
{
  if (!m_rectSelectActive)
    return;
  m_rectSelectActive = false;
  const QRectF rect = m_selectionRubberBand;
  if (m_selectionRubberBandActive) {
    m_selectionRubberBandActive = false;
    emit selectionRubberBandChanged();
  }
  QVariantList inside;
  for (int i = 0; i < m_advancedCutConnectorPositions.size(); ++i) {
    const QVector3D world = m_advancedCutConnectorPositions.at(i).value<QVector3D>();
    const QPointF screen = projectWorldToScreen(world.x(), world.y(), world.z());
    if (!screen.isNull() && rect.contains(screen))
      inside.append(i);
  }
  emit cutConnectorRectSelectFinished(inside,
                                      (m_pressModifiers & Qt::ShiftModifier) != 0);
}

// Real cut-plane frame in scene coordinates for connector placement. Shares
// the single-source cutPlaneSceneFrame with the rendered quad, the drag/pick
// axis and the grabber tangents (the model-frame mapping the service cut
// uses), so a pin can only land on the plane the preview draws. The
// interactive tilt rotates the plane normal with the shared scene Euler
// mapping (CutPlaneFrame.h cutPlaneTiltMatrix); the center is tilt-invariant
// because the tilt rotates about it.
bool RhiViewport::cutPlacementPlane(QVector3D &centerOut, QVector3D &normalOut) const
{
  OWzx::CutPlaneSceneFrame frame;
  if (!cutPlaneFrameForSelection(frame))
    return false;
  centerOut = frame.center;
  normalOut = OWzx::cutPlaneTiltMatrix(m_cutRotationX, m_cutRotationY,
                                       m_cutRotationZ)
                  .mapVector(frame.normal)
                  .normalized();
  return true;
}

