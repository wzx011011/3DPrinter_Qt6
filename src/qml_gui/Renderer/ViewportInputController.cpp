#include "RhiViewport.h"

#include "core/model/PartPlateList.h"
#include "core/rendering/GizmoCenter.h"
#include "core/rendering/GizmoMath.h"
#include "core/rendering/NavigatorCube.h"
#include "core/rendering/ObjectPicking.h"
#include "core/rendering/PickingRaycaster.h"

#include <QBuffer>
#include <QByteArray>
#include <QColor>
#include <QCursor>
#include <QHoverEvent>
#include <QImage>
#include <QMatrix4x4>
#include <QMouseEvent>
#include <QPainter>
#include <QSvgRenderer>
#include <QTimer>
#include <QVector4D>
#include <QWheelEvent>
#include <QtGlobal>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace {
static const QVector3D kGizmoAxes[3] = {
    QVector3D(1, 0, 0), QVector3D(0, 1, 0), QVector3D(0, 0, 1)};
} // namespace

bool RhiViewport::startNavigatorPress(const QPointF &position)
{
  if (!m_navigatorEnabled)
    return false;
  const NavigatorCube::CameraBasis basis =
      NavigatorCube::cameraBasis(m_camera.viewMatrix());
  const NavigatorCube::Hit hit =
      NavigatorCube::hitTest(position, basis, navigatorRect());
  if (!hit.isValid())
    return false;
  m_navigatorPressActive = true;
  m_navigatorDragging = false;
  m_navigatorPressPos = position;
  m_navigatorLastPos = position;
  return true;
}

void RhiViewport::navigatorDragMove(const QPointF &position)
{
  const QPointF delta = position - m_navigatorLastPos;
  // ImGuizmo cancels the click once the press moves (ImGuizmo.cpp:3060-3069).
  if (!m_navigatorDragging
      && std::hypot(position.x() - m_navigatorPressPos.x(),
                    position.y() - m_navigatorPressPos.y()) > 4.0) {
    m_navigatorDragging = true;
    m_navigatorSnapFramesLeft = 0;
    if (m_navigatorSnapTimer)
      m_navigatorSnapTimer->stop();
  }
  if (m_navigatorDragging) {
    const NavigatorCube::CameraBasis basis =
        NavigatorCube::cameraBasis(m_camera.viewMatrix());
    const QVector3D dir = NavigatorCube::dragRotateClamped(
        basis.forward, basis.right,
        float(delta.x()) * NavigatorCube::kDragRadiansPerPixel,
        float(delta.y()) * NavigatorCube::kDragRadiansPerPixel);
    float azimuth = 0.0f;
    float elevation = 0.0f;
    NavigatorCube::orientationForDirection(dir, azimuth, elevation);
    if (std::isnan(azimuth))
      azimuth = m_camera.azimuth();
    m_camera.setOrientation(azimuth, elevation);
    m_cameraDirty = true;
    update();
    emit navigatorLabelsChanged();
  }
  m_navigatorLastPos = position;
  updateNavigatorHover(position, false);
}

void RhiViewport::finishNavigatorPress()
{
  const bool wasClick = !m_navigatorDragging;
  m_navigatorPressActive = false;
  m_navigatorDragging = false;
  if (!wasClick)
    return;
  // Snap on click release: ImGuizmo applies overBox at release
  // (ImGuizmo.cpp:3070-3078).
  const NavigatorCube::CameraBasis basis =
      NavigatorCube::cameraBasis(m_camera.viewMatrix());
  const NavigatorCube::Hit hit =
      NavigatorCube::hitTest(m_navigatorLastPos, basis, navigatorRect());
  if (hit.isValid())
    startNavigatorSnap(hit.box);
}

void RhiViewport::updateNavigatorHover(const QPointF &position, bool leave)
{
  int box = -1;
  QVector3D faceNormal;
  if (m_navigatorEnabled && !leave) {
    const NavigatorCube::CameraBasis basis =
        NavigatorCube::cameraBasis(m_camera.viewMatrix());
    const NavigatorCube::Hit hit =
        NavigatorCube::hitTest(position, basis, navigatorRect());
    box = hit.box;
    faceNormal = hit.faceNormal;
  }
  if (box != m_navigatorHoverBox) {
    m_navigatorHoverBox = box;
    m_navigatorHoverFaceNormal = faceNormal;
    emit navigatorLabelsChanged();
    update();
  }
}

void RhiViewport::startNavigatorSnap(int box)
{
  const QVector3D target = NavigatorCube::snapDirectionForBox(box);
  if (target.isNull())
    return;
  m_navigatorSnapTarget = target;
  m_navigatorSnapDir =
      NavigatorCube::cameraBasis(m_camera.viewMatrix()).forward;
  m_navigatorSnapFramesLeft = NavigatorCube::kSnapFrameCount;
  if (m_navigatorSnapTimer == nullptr) {
    m_navigatorSnapTimer = new QTimer(this);
    m_navigatorSnapTimer->setInterval(16);
    connect(m_navigatorSnapTimer, &QTimer::timeout, this,
            &RhiViewport::advanceNavigatorSnap);
  }
  m_navigatorSnapTimer->start();
}

void RhiViewport::advanceNavigatorSnap()
{
  if (m_navigatorSnapFramesLeft <= 0) {
    if (m_navigatorSnapTimer)
      m_navigatorSnapTimer->stop();
    return;
  }
  m_navigatorSnapFramesLeft--;
  // ImGuizmo.cpp:3042-3048: the direction lerps 0.2 toward the target each
  // frame (their up-vector lerp result is immediately overwritten, so the
  // up snaps -- mirrored by writing az/el directly).
  m_navigatorSnapDir += (m_navigatorSnapTarget - m_navigatorSnapDir)
                        * NavigatorCube::kSnapDirLerp;
  m_navigatorSnapDir.normalize();
  float azimuth = 0.0f;
  float elevation = 0.0f;
  NavigatorCube::orientationForDirection(m_navigatorSnapDir, azimuth,
                                         elevation);
  if (std::isnan(azimuth))
    azimuth = m_camera.azimuth();
  m_camera.setOrientation(azimuth, elevation);
  m_cameraDirty = true;
  update();
  emit navigatorLabelsChanged();
}

void RhiViewport::mousePressEvent(QMouseEvent *event)
{
  // CANVAS-FOCUS (upstream GLCanvas mouse-down grabs focus): a press on the
  // canvas makes it the focused item again so the page key table revives
  // after a sidebar control took focus. QQuickItem does not do this by
  // default, unlike the wx canvas.
  forceActiveFocus();
  // v5.16 (NAVIGATOR): the bottom-left cube consumes left presses before any
  // scene interaction (upstream ImGui processes the ImGuizmo hit first).
  if (event->button() == Qt::LeftButton
      && startNavigatorPress(event->position())) {
    event->accept();
    return;
  }
  // PLATEICONS-GL: a left click over a bed icon activates it before any
  // scene interaction (upstream picking dispatches the icon action on
  // LeftDown, render_icons picking ids).
  if (event->button() == Qt::LeftButton) {
    int iconPlate = -1;
    int iconId = -1;
    if (plateIconAt(event->position(), iconPlate, iconId)) {
      event->accept();
      emit plateIconActivated(iconPlate, iconId);
      return;
    }
  }
  if (event->button() == Qt::RightButton) {
    // P11 (upstream GLGizmoPainterBase.cpp:649 RightDown): with a paint gizmo
    // active the right button paints instead of opening the context menu.
    // MMU disables the right button entirely (upstream
    // GLGizmoMmuSegmentation.hpp:94 returns -1 and the event is dropped).
    if ((m_gizmoMode == GizmoSupportPaint ||
         m_gizmoMode == GizmoSeamPaint ||
         m_gizmoMode == GizmoMmuSegmentation) &&
        m_gizmoMode != GizmoMmuSegmentation) {
      m_dragButton = Qt::RightButton;
      m_paintButton = 2;
      m_paintPressPosition = event->position();
      updateBrushCursorState(event->position(), 2 /*right*/);
      m_paintClickPress = true;
      emitPaintPickIfActive(event->position(), event->modifiers());
      m_paintClickPress = false;
      m_contextPressActive = false;
      event->accept();
      return;
    }
    // AU-3 review: right-click in BrimEars mode deletes the ear point under
    // the cursor (upstream RightDown with hover). The signal is answered
    // synchronously by the QML bridge (brimRightClickHandled); only a hit
    // suppresses the context menu — a miss falls through to the arming below.
    if (m_gizmoMode == GizmoBrimEars) {
      const int pickedSourceIndex = pickSourceObjectAt(event->position());
      if (pickedSourceIndex >= 0) {
        const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
        if (viewSize.width() > 1 && viewSize.height() > 1)
        {
          const float aspect = float(viewSize.width()) / float(viewSize.height());
          auto [rayOrigin, rayDirection] = GizmoMath::computeRay(
              float(event->position().x()), float(event->position().y()),
              viewSize, m_camera.projMatrix(aspect), m_camera.viewMatrix());
          m_brimRightClickHandled = false;
          emit brimEarRightClickRequested(rayOrigin, rayDirection, pickedSourceIndex);
          if (m_brimRightClickHandled) {
            m_brimRightClickHandled = false;
            m_contextPressActive = false;
            event->accept();
            return;
          }
        }
      }
    }
    m_contextPressPosition = event->position();
    m_contextPressActive = true;
    m_contextDragExceeded = false;
    m_contextToolCapturedAtPress = activeToolCapturesContextGesture();
    m_contextLayerEditingAtPress = m_layerEditingInputActive;
    // CAM-PARITY: right drag pans the camera (upstream default
    // right_mouse_drag_action = Pan, AppConfig.cpp:248-249); the camera move
    // latches m_contextDragExceeded so the menu stays closed, mirroring the
    // upstream ignore_right_up latch. Sub-threshold releases keep the menu.
    // Tools that capture the right button (layer editing / gizmo context
    // capture) keep their gesture instead.
    m_rightDragPan = !m_contextToolCapturedAtPress && !m_contextLayerEditingAtPress;
    m_pressPosition = event->position();
    m_lastMousePosition = event->position();
    event->accept();
    return;
  }

  m_lastMousePosition = event->position();
  m_pressPosition = event->position();
  m_dragButton = event->button();
  m_pressPickedSourceObjectIndex = -1;
  // SEL-MODIFIERS-RECT: press-time modifiers drive the release routing
  // (upstream reads the live key state at LeftDown, GLCanvas3D.cpp:4135-4142).
  m_pressModifiers = event->modifiers();
  m_pressPickedVolumeIndex = -1;
  m_rectSelectActive = false;
  // Upstream GLCanvas3D.cpp:4310-4317: Ctrl+drag orbits around the canvas
  // center unprojected onto the bed plane (m_rotation_center), cached once
  // per press. Shift is excluded: Shift+left belongs to the rectangle
  // selection drag (GLCanvas3D.cpp:4136-4145), not the orbit pivot.
  m_ctrlRotationCenterActive = false;
  if (event->button() == Qt::LeftButton
      && (event->modifiers() & Qt::ControlModifier)
      && !(event->modifiers() & Qt::ShiftModifier)) {
    QVector3D hit;
    const float aspect = height() > 0 ? float(width()) / float(height()) : 1.0f;
    if (CameraController::groundPointOnPlane(
            cameraMvp(aspect), QSizeF(width(), height()),
            QPointF(width() * 0.5, height() * 0.5), &hit)) {
      // Upstream pivots on _mouse_to_3d(screen_center)
      // (GLCanvas3D.cpp:4583, raycast/bed fallback). The Qt6 bed-plane pick
      // lands far outside the scene at low elevation and an unbounded pivot
      // sweeps the orbit target away, so the pivot is bounded to the same 3x
      // scene box the camera target uses (Camera.cpp validate_target).
      m_ctrlRotationCenterActive = true;
      m_ctrlRotationCenter = m_camera.clampTarget(hit);
    }
  }
  if (m_gizmoDragging)
    emit gizmoDragEnd();
  resetGizmoDragState();

  // Phase 115 (MEASURE-04): the measure gizmo does not drag the object -- a
  // left click drives the two-click measure flow (first click sets A, second
  // sets B). Emit measurePickRequested so the ViewModel runs the stage-2
  // pick + getFeature + the readout math. Mirrors upstream GLGizmoMeasure
  // gizmo_event handling LeftDown (the upstream two-click measure flow).
  if (event->button() == Qt::LeftButton && m_gizmoMode == GizmoMeasure) {
    // AU-3 review: brim-ear hover ghost follows the cursor over the mesh
  // (upstream GLGizmoBrimEars Moving -> render_hover_point). Suppressed
  // while a button is held (drag/rect own the stream) or a rect drag runs.
  if (m_gizmoMode == GizmoBrimEars && m_dragButton == Qt::NoButton && !m_rectSelectActive)
    emitBrimEarHoverIfActive(event->position());
  emitMeasurePickIfActive(event->position(), event->modifiers());
    event->accept();
    return;
  }
  // X3: the assembly-measure gizmo (mode 19) ALSO drives the picked-feature
  // two-click measurement (its readouts re-route to MeasureEngine), but the
  // click must NOT be swallowed: the same click still toggles the assembly
  // two-volume selection the overlay anchors on. Emit without accept.
  if (event->button() == Qt::LeftButton && m_gizmoMode == GizmoAssemblyMeasure)
    // AU-3 review: brim-ear hover ghost follows the cursor over the mesh
  // (upstream GLGizmoBrimEars Moving -> render_hover_point). Suppressed
  // while a button is held (drag/rect own the stream) or a rect drag runs.
  if (m_gizmoMode == GizmoBrimEars && m_dragButton == Qt::NoButton && !m_rectSelectActive)
    emitBrimEarHoverIfActive(event->position());
  emitMeasurePickIfActive(event->position(), event->modifiers());

  // Phase HOLLOW: a left click in the hollow gizmo places a drain hole at
  // the mesh surface under the cursor (对齐上游 GLGizmoHollow::on_mouse
  // LeftDown → unproject_on_mesh). Emit hollowPickRequested so the ViewModel
  // runs the stage-2 SceneRaycaster pick + appendObjectDrainHole.
  if (event->button() == Qt::LeftButton && m_gizmoMode == GizmoHollow) {
    emitHollowPickIfActive(event->position(), event->modifiers());
    event->accept();
    return;
  }

  // AU-3: Brim ears placement (click adds/selects an ear point at the mesh
  // surface hit; 对齐上游 GLGizmoBrimEars::on_mouse LeftDown). Shift/Alt press
  // starts the selection rectangle instead (upstream gizmo_event LeftDown
  // with shift_down||alt_down).
  if (event->button() == Qt::LeftButton && m_gizmoMode == GizmoBrimEars) {
    if (event->modifiers() & (Qt::ShiftModifier | Qt::AltModifier)) {
      m_rectSelectActive = true;
      m_pressModifiers = event->modifiers();
      m_rectSelectStart = event->position();
      updateSelectionRubberBand(event->position());
      event->accept();
      return;
    }
    emitBrimEarPickIfActive(event->position(), event->modifiers());
    event->accept();
    return;
  }

  // v5.13: cut connector-pin placement. Only consumes the click while the
  // connector editing toggle is on (bridge-bound from the VM), so the plane
  // grabbers below stay reachable otherwise (upstream keeps "Add connectors"
  // and the plane manipulation mutually exclusive, GLGizmoCut.cpp:2938-2944).
  if (event->button() == Qt::LeftButton && m_gizmoMode == GizmoCut
      && m_cutConnectorEditing) {
    emitCutConnectorPickIfActive(event->position(), event->modifiers());
    event->accept();
    return;
  }

  // Phase 240 (GIZ-04): interactive cut-plane grab. The plane body drags the
  // cut position along the axis; the border grabbers tilt the plane normal
  // (upstream GLGizmoCut3D use_grabbers, GLGizmoCut.cpp:271-345).
  if (event->button() == Qt::LeftButton && m_gizmoMode == GizmoCut)
  {
    const int grab = pickCutPlaneAt(event->position());
    if (grab != 0)
    {
      m_cutPlaneGrab = grab;
      m_dragButton = Qt::LeftButton;
      const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
      const float aspect = float(viewSize.width()) / float(viewSize.height());
      const QVector3D center = cutPlaneCenter();
      const QVector3D axisDir = (m_cutAxis == 0) ? QVector3D(1.f, 0.f, 0.f)
                                 : (m_cutAxis == 1) ? QVector3D(0.f, 1.f, 0.f)
                                                    : QVector3D(0.f, 0.f, 1.f);
      auto [orig, dir] = GizmoMath::computeRay(
          float(event->position().x()), float(event->position().y()),
          viewSize, m_camera.projMatrix(aspect), m_camera.viewMatrix());
      if (grab == 1)
        m_cutPlaneDragStartT = GizmoMath::rayToAxisT(orig, dir, axisDir, center);
      else
        m_cutPlaneRotateStartAngle = GizmoMath::computeRotateAngle(
            float(event->position().x()), float(event->position().y()),
            /*axis=*/grab - 1 /* 2->X(1), 3->Y(2) */, viewSize,
            m_camera.projMatrix(aspect), m_camera.viewMatrix(), center,
            m_cutPlaneRotateStartAngle);
      event->accept();
      return;
    }
  }

  // Phase 240 (GIZ-03): flatten face pick. A left click on the mesh rotates
  // the object so the picked facet's normal faces down (upstream
  // GLGizmoFlatten::on_mouse LeftDown, GLGizmoFlatten.cpp:22-38).
  if (event->button() == Qt::LeftButton && m_gizmoMode == GizmoFlatten) {
    emitFlattenPickIfActive(event->position(), /*click=*/true);
    event->accept();
    return;
  }

  // Phase 120 (PAINT-01): a paint-gizmo left click drives the TriangleSelector
  // brush. Emit paintPickRequested so the ViewModel runs the stage-2 pick +
  // PaintEngine::paintAt (select_patch). Mirrors upstream
  // GLGizmoPainterBase gizmo_event handling LeftDown. Phase 121 (PAINT-03) also
  // sets the brush-cursor button state to left so renderBrushCursor paints the
  // cursor blue while painting.
  if (event->button() == Qt::LeftButton &&
      (m_gizmoMode == GizmoSupportPaint ||
       m_gizmoMode == GizmoSeamPaint ||
       m_gizmoMode == GizmoMmuSegmentation)) {
    updateBrushCursorState(event->position(), 1 /*left*/);
    // P11.B2.3 (upstream m_last_mouse_click, GLGizmoPainterBase.cpp:715):
    // remember the press point so an axis-locked drag can clamp to it.
    m_paintPressPosition = event->position();
    m_paintButton = 1;
    // Phase 240 (GIZ-02): smart fill fires on PRESS only (a shift-drag keeps
    // the erase-brush path).
    m_paintClickPress = true;
    emitPaintPickIfActive(event->position(), event->modifiers());
    m_paintClickPress = false;
    event->accept();
    return;
  }

  // Phase 69/70: active gizmo hit tests take priority over object picking.
  // P15.11 (MULTICENTER): a non-empty multi-selection list also hosts the
  // gizmo (the drawn gizmo sits at the union center in that case).
  if (event->button() == Qt::LeftButton &&
      (m_gizmoMode == GizmoMove || m_gizmoMode == GizmoRotate || m_gizmoMode == GizmoScale) &&
      (m_selectedSourceObjectIndex >= 0 || !m_selectedSourceObjectIndices.isEmpty()))
  {
    const int axis = pickGizmoAxisAt(event->position());
    if (axis != 0)
    {
      m_gizmoAxis = axis;
      m_gizmoDragMode = m_gizmoMode;
      m_gizmoDragging = true;
      m_gizmoDragCenter = currentGizmoCenter();
      const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
      const float aspect = float(viewSize.width()) / float(viewSize.height());
      auto [orig, dir] = GizmoMath::computeRay(
          float(event->position().x()), float(event->position().y()),
          viewSize,
          m_camera.projMatrix(aspect), m_camera.viewMatrix());
      if (m_gizmoDragMode == GizmoRotate)
      {
        m_gizmoRotateStartAngle = GizmoMath::computeRotateAngle(
            float(event->position().x()), float(event->position().y()), axis,
            viewSize, m_camera.projMatrix(aspect), m_camera.viewMatrix(),
            m_gizmoDragCenter, m_gizmoRotateStartAngle,
            currentGizmoOrientation());
        m_gizmoRotateSnappedAngle = m_gizmoRotateStartAngle;
      }
      else
      {
        const QVector3D axisDir = currentGizmoOrientation().rotatedVector(kGizmoAxes[axis - 1]);
        m_gizmoDragStartT = GizmoMath::rayToAxisT(orig, dir, axisDir,
                                                  m_gizmoDragCenter);
      }
      emit gizmoDragBegin();
      event->accept();
      return;
    }
  }

  if (event->button() == Qt::LeftButton) {
    // SEL-MODIFIERS-RECT (upstream GLCanvas3D.cpp:4136-4145): Shift+left
    // starts the rectangle selection drag instead of a single pick. Alt turns
    // the stroke into a deselect rectangle (GLCanvas3D.cpp:8676 "alt_pressed
    // = deselect by rectangle"; applied through GLSelectionRectangle::EState::
    // Deselect, GLCanvas3D.cpp:9588-9589). Active gizmos never reach here
    // (their branches above accept the press first), mirroring the upstream
    // gizmo-consumed guard.
    if (event->modifiers() & Qt::ShiftModifier) {
      m_rectSelectActive = true;
      m_rectSelectStart = event->position();
      updateSelectionRubberBand(event->position());
      event->accept();
      return;
    }
    m_pressPickedSourceObjectIndex = pickSourceObjectAt(event->position());
    // SEL-MODIFIERS-RECT (GLCanvas3D.cpp:4135/4152-4168): Ctrl+click toggles
    // the object, Alt+click picks the volume (part) under the cursor -- both
    // need the full hit with the volume index, not just the source index.
    if (m_pressPickedSourceObjectIndex >= 0
        && (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier))) {
      const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
      const float aspect = float(viewSize.width()) / float(viewSize.height());
      auto [rayOrigin, rayDirection] = GizmoMath::computeRay(
          float(event->position().x()), float(event->position().y()),
          viewSize,
          m_camera.projMatrix(aspect),
          m_camera.viewMatrix());
      const ObjectPicking::Hit hit = pickSnapshotRay(rayOrigin, rayDirection);
      if (hit.isValid())
        m_pressPickedVolumeIndex = hit.volumeIndex;
    }
    // CAM-PARITY: a plain left press on an object arms the bed drag-move
    // (upstream GLCanvas3D.cpp:4508-4526 arms m_mouse.drag.move_volume_idx
    // when m_moving_enabled and the press lands inside a volume bbox with no
    // Ctrl; the Dragging branch :4531 then moves the object instead of
    // orbiting). Ctrl keeps the canvas-center orbit pivot, Alt keeps the
    // part-pick gesture, and Shift never reaches here (rectangle selection).
    // Layer editing owns the left drag while active, mirroring the upstream
    // layers-editing branch ordering.
    m_bedDragCandidate = m_pressPickedSourceObjectIndex >= 0
        && !m_ctrlRotationCenterActive
        && !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier))
        && !m_layerEditingInputActive;
    m_bedDragActive = false;
    m_bedDragSourceIndex = m_bedDragCandidate ? m_pressPickedSourceObjectIndex : -1;
    m_bedDragLastWorldValid = false;
    setHoveredSourceObjectIndex(m_pressPickedSourceObjectIndex);
  }
  event->accept();
}

void RhiViewport::mouseMoveEvent(QMouseEvent *event)
{
  // v5.16 (NAVIGATOR): an active cube press drags/rotates the camera through
  // the navigator and never reaches the scene handlers.
  if (m_navigatorPressActive) {
    navigatorDragMove(event->position());
    event->accept();
    return;
  }
  if (m_contextPressActive) {
    const QPointF delta = event->position() - m_contextPressPosition;
    m_contextDragExceeded = m_contextDragExceeded || std::hypot(delta.x(), delta.y()) > 4.0;
    // CAM-PARITY: right-drag pans (upstream is_camera_pan branch,
    // GLCanvas3D.cpp:4692-4721; right_mouse_drag_action defaults to Pan).
    // The pick-based pan unprojects the previous and current cursor at one
    // shared view-plane depth, so it works for any armed press position.
    if (m_rightDragPan)
      applyCameraPan(event->position());
    m_lastMousePosition = event->position();
    event->accept();
    return;
  }
  // AU-3 review: brim-ear point drag streaming (press on an existing point
  // armed the VM-side drag; moves raycast through the VM). No-op in the VM
  // when no point drag is active.
  if (m_dragButton == Qt::LeftButton && m_gizmoMode == GizmoBrimEars && !m_rectSelectActive) {
    const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
    if (viewSize.width() > 1 && viewSize.height() > 1)
    {
      const float aspect = float(viewSize.width()) / float(viewSize.height());
      auto [rayOrigin, rayDirection] = GizmoMath::computeRay(
          float(event->position().x()), float(event->position().y()),
          viewSize, m_camera.projMatrix(aspect), m_camera.viewMatrix());
      emit brimEarDragMoveRequested(rayOrigin, rayDirection);
    }
    m_lastMousePosition = event->position();
    event->accept();
    return;
  }

  // Phase 120 (PAINT-01): continuous-paint-on-drag. While a paint gizmo is
  // active and the left button is held, every mouse-move drives the
  // TriangleSelector brush (mirrors upstream GLGizmoPainterBase on_mouse
  // move-while-LeftDown). mousePressEvent already accept()-ed the initial
  // click for paint gizmos, so m_gizmoDragging stays false here.
  if ((m_dragButton == Qt::LeftButton || m_dragButton == Qt::RightButton) &&
      (m_gizmoMode == GizmoSupportPaint ||
       m_gizmoMode == GizmoSeamPaint ||
       m_gizmoMode == GizmoMmuSegmentation)) {
    // P11.B2.3 (upstream GLGizmoPainterBase.cpp:738-742): during a brush
    // drag, Vertical lock clamps the screen X to the press column and
    // Horizontal lock clamps the screen Y to the press row, so the stroke
    // stays a straight line through the click point. The clamp applies to
    // the whole downstream path (cursor + pick ray).
    QPointF paintPos = event->position();
    if (m_paintLockAxis == 1)
      paintPos.setX(m_paintPressPosition.x());
    else if (m_paintLockAxis == 2)
      paintPos.setY(m_paintPressPosition.y());
    updateBrushCursorState(paintPos, m_dragButton == Qt::RightButton ? 2 : 1);
    emitPaintPickIfActive(paintPos, event->modifiers());
    event->accept();
    return;
  }
  // Phase 240 (GIZ-04): active cut-plane drag. Grab 1 moves the plane along
  // the cut axis (position delta from the ray-to-axis projection); grabs 2/3
  // tilt the plane normal around the world X/Y axes (circular drag angle
  // delta, same computeRotateAngle the rotate gizmo uses).
  if (m_cutPlaneGrab != 0 && m_dragButton == Qt::LeftButton)
  {
    const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
    const float aspect = float(std::max(1, viewSize.width())) / float(std::max(1, viewSize.height()));
    const QVector3D center = cutPlaneCenter();
    if (center.isNull())
    {
      m_cutPlaneGrab = 0;
      event->accept();
      return;
    }
    const QVector3D axisDir = (m_cutAxis == 0) ? QVector3D(1.f, 0.f, 0.f)
                           : (m_cutAxis == 1) ? QVector3D(0.f, 1.f, 0.f)
                                              : QVector3D(0.f, 0.f, 1.f);
    auto [orig, dir] = GizmoMath::computeRay(
        float(event->position().x()), float(event->position().y()), viewSize,
        m_camera.projMatrix(aspect), m_camera.viewMatrix());
    if (m_cutPlaneGrab == 1)
    {
      const float curT = GizmoMath::rayToAxisT(orig, dir, axisDir, center);
      const float deltaT = curT - m_cutPlaneDragStartT;
      m_cutPlaneDragStartT = curT;
      emit cutPlaneDragRequested(m_cutPosition + deltaT);
    }
    else
    {
      const int rotateAxis = m_cutPlaneGrab - 1; // 2->X(1), 3->Y(2)
      const float currentAngle = GizmoMath::computeRotateAngle(
          float(event->position().x()), float(event->position().y()),
          rotateAxis, viewSize, m_camera.projMatrix(aspect),
          m_camera.viewMatrix(), center, m_cutPlaneRotateStartAngle);
      const float deltaAngle = currentAngle - m_cutPlaneRotateStartAngle;
      m_cutPlaneRotateStartAngle = currentAngle;
      emit cutPlaneRotateRequested(
          rotateAxis,
          float(deltaAngle * 180.0 / M_PI));
    }
    m_lastMousePosition = event->position();
    event->accept();
    return;
  }

  // Phase 69: active gizmo drag translates the selected object along the
  // picked axis. Phase 70 extends the same consumed drag path to rotate/scale.
  if (m_gizmoDragging && m_dragButton == Qt::LeftButton)
  {
    if (m_gizmoAxis < 1 || m_gizmoAxis > 3)
    {
      resetGizmoDragState();
      emit gizmoDragEnd();
      event->accept();
      return;
    }

    const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
    const float aspect = float(std::max(1, viewSize.width())) / float(std::max(1, viewSize.height()));
    auto [orig, dir] = GizmoMath::computeRay(
        float(event->position().x()), float(event->position().y()), viewSize,
        m_camera.projMatrix(aspect), m_camera.viewMatrix());
    if (m_gizmoDragMode == GizmoRotate)
    {
      const QQuaternion orient = currentGizmoOrientation();
      const float currentAngle = GizmoMath::computeRotateAngle(
          float(event->position().x()), float(event->position().y()),
          m_gizmoAxis, viewSize, m_camera.projMatrix(aspect),
          m_camera.viewMatrix(), m_gizmoDragCenter, m_gizmoRotateStartAngle,
          orient);
      // RG-R4-01: band-based snapping mirrors upstream GLGizmoRotate::on_drag
      // -- inner band steps 45 degrees, the outer tooth steps 5 degrees, the
      // ring body stays free. The emitted delta always runs against the last
      // EMITTED (possibly quantized) angle so re-entering a band never jumps.
      float targetAngle = currentAngle;
      const int band = GizmoMath::rotateSnapBand(
          float(event->position().x()), float(event->position().y()),
          m_gizmoAxis, viewSize, m_camera.projMatrix(aspect),
          m_camera.viewMatrix(), m_gizmoDragCenter, m_camera.eye(), orient);
      if (band == 1)
        targetAngle = float(M_PI / 4.0) * std::round(currentAngle / float(M_PI / 4.0));
      else if (band == 2)
        targetAngle = float(M_PI / 36.0) * std::round(currentAngle / float(M_PI / 36.0));
      const float deltaAngle = targetAngle - m_gizmoRotateSnappedAngle;
      m_gizmoRotateSnappedAngle = targetAngle;
      m_gizmoRotateStartAngle = currentAngle;
      if (deltaAngle != 0.0f)
        emit gizmoRotateRequested(m_gizmoAxis, deltaAngle);
    }
    else
    {
      const QVector3D axisDir = currentGizmoOrientation().rotatedVector(kGizmoAxes[m_gizmoAxis - 1]);
      const float curT = GizmoMath::rayToAxisT(orig, dir, axisDir, m_gizmoDragCenter);
      const float worldDeltaT = curT - m_gizmoDragStartT;
      m_gizmoDragStartT = curT;
      if (m_gizmoDragMode == GizmoScale)
      {
        const float factor = std::max(1.0f + worldDeltaT * 0.01f, 0.01f);
        emit gizmoScaleRequested(m_gizmoAxis, factor);
      }
      else
      {
        const QVector3D frameDelta = axisDir * worldDeltaT;
        emit gizmoMoveRequested(frameDelta);
      }
    }
    m_lastMousePosition = event->position();
    event->accept();
    return;
  }

  // SEL-MODIFIERS-RECT (upstream GLCanvas3D.cpp:4255-4260): while the
  // rectangle-selection drag is active, a left-drag only grows the rubber
  // band -- camera orbit and hover picking stay suppressed.
  if (m_rectSelectActive && m_dragButton == Qt::LeftButton) {
    // AU-3 review: releasing Shift/Alt ends the brim rectangle even before
    // mouse release (upstream ShiftUp/AltUp actions).
    if (m_gizmoMode == GizmoBrimEars
        && !(event->modifiers() & (Qt::ShiftModifier | Qt::AltModifier))) {
      finishBrimRectSelect();
      m_lastMousePosition = event->position();
      event->accept();
      return;
    }
    updateSelectionRubberBand(event->position());
    m_lastMousePosition = event->position();
    event->accept();
    return;
  }

  const QPointF delta = event->position() - m_lastMousePosition;
  // v5.12 gap-closure: cameraNavStyle Touchpad (1) routes navigation through
  // the keyboard modifiers exactly like upstream (is_camera_rotate /
  // is_camera_pan, GLCanvas3D.cpp:4940-4957): Alt+move rotates, Shift+move
  // pans, unmapped buttons do nothing. Shift+left keeps the rectangle
  // selection, whose own branch above already consumed the stroke. Default
  // (0): Left=orbit, Middle=pan; right pans inside the context-gesture branch
  // above (upstream AppConfig.cpp:242-249 mapping).
  const bool touchpad = (m_cameraNavStyle == 1);
  const bool touchpadRotate = touchpad && (event->modifiers() & Qt::AltModifier);
  const bool touchpadPan = touchpad && (event->modifiers() & Qt::ShiftModifier);
  if (m_dragButton == Qt::LeftButton && m_bedDragCandidate) {
    // CAM-PARITY: the press landed on an object without Ctrl/Alt/Shift -- a
    // drag moves the object across the bed instead of orbiting the camera
    // (upstream GLCanvas3D.cpp:4531, the move branch precedes the camera
    // branch; :4613 also forbids camera rotation while a volume is hovered).
    const QPointF pressDelta = event->position() - m_pressPosition;
    const bool becameDrag = std::hypot(pressDelta.x(), pressDelta.y()) > 4.0;
    if (m_bedDragActive || becameDrag) {
      if (!m_bedDragActive) {
        // Select the grabbed object first so the move chain (which operates
        // on the primary selection) drives it; a drag past the threshold is
        // not a click, so the release-side click-select stays suppressed.
        if (m_bedDragSourceIndex != m_selectedSourceObjectIndex)
          emit objectPickedSource(m_bedDragSourceIndex);
        m_bedDragActive = true;
        emit bedDragMoveBegin();
      }
      QVector3D groundPoint;
      const float aspect = height() > 0 ? float(width()) / float(height()) : 1.0f;
      if (CameraController::groundPointOnPlane(cameraMvp(aspect),
                                               QSizeF(width(), height()),
                                               event->position(),
                                               &groundPoint)) {
        // Bed-plane (y=0) pick per frame: the delta slides the object
        // horizontally and never lifts it (upstream _mouse_to_3d z=0 pick,
        // GLCanvas3D.cpp:4540-4560).
        if (m_bedDragLastWorldValid)
          emit bedDragMoveRequested(groundPoint - m_bedDragLastWorld);
        m_bedDragLastWorld = groundPoint;
        m_bedDragLastWorldValid = true;
      }
    } else {
      setHoveredSourceObjectIndex(m_pressPickedSourceObjectIndex);
    }
  } else if (m_dragButton == Qt::LeftButton) {
    if (touchpad) {
      if (touchpadRotate)
        applyCameraOrbit(float(delta.x()), float(delta.y()));
      else if (touchpadPan)
        applyCameraPan(event->position());
    } else if (m_pressPickedSourceObjectIndex >= 0) {
      // Modifier presses (Ctrl pivot / Alt part-pick) keep the camera drag:
      // hover tracks until the drag threshold, then the orbit takes over.
      const QPointF pressDelta = event->position() - m_pressPosition;
      const bool becameDrag = std::hypot(pressDelta.x(), pressDelta.y()) > 4.0;
      if (!becameDrag) {
        setHoveredSourceObjectIndex(m_pressPickedSourceObjectIndex);
      } else {
        m_pressPickedSourceObjectIndex = -1;
        setHoveredSourceObjectIndex(pickSourceObjectAt(event->position(), /*allowAabbFallback=*/true));
        // Raw screen deltas, matching upstream (GLCanvas3D.cpp:4622: rot =
        // pos - drag.start, y-DOWN positive; Camera's positive delta_zenit /
        // dElevation raises the eye). Negating y inverted the vertical orbit
        // so dragging "up" dived the camera under the bed, where the +-90
        // zenit clamp parked it -- the bed top face was unreachable.
        applyCameraOrbit(float(delta.x()), float(delta.y()));
      }
    } else {
      // Raw screen deltas, matching upstream (GLCanvas3D.cpp:4622): see the
      // note above on the y-DOWN convention.
      applyCameraOrbit(float(delta.x()), float(delta.y()));
    }
  } else if (m_dragButton == Qt::MiddleButton) {
    if (touchpad) {
      if (touchpadRotate)
        applyCameraOrbit(float(delta.x()), float(delta.y()));
      else if (touchpadPan)
        applyCameraPan(event->position());
    } else {
      applyCameraPan(event->position());
    }
  }
  m_lastMousePosition = event->position();
  event->accept();
}

// P14 (CAM-PARITY): shared constrained/free orbit routing mirroring the
void RhiViewport::markCameraInteracting()
{
  m_cameraInteracting = true;
  if (m_cameraSettleTimer != nullptr)
    m_cameraSettleTimer->start(120);
}

// upstream left-drag block (GLCanvas3D.cpp:4275-4332).
void RhiViewport::applyCameraOrbit(float dxPx, float dyPx)
{
  // Upstream sensitivity (GLCanvas3D.cpp:4276, TRACKBALLSIZE=0.8 at :80):
  // both the constrained sphere orbit and the free trackball use 0.8
  // degrees per pixel.
  if (m_freeCamera) {
    // Upstream GLCanvas3D.cpp:4288-4290: free camera = virtual trackball
    // (rotate_local_around_target), no angle limits.
    const float radiansPerPixel = float(M_PI) * 0.8f / 180.0f;
    m_camera.rotateLocalAroundTarget(dyPx * radiansPerPixel,
                                     dxPx * radiansPerPixel);
  } else {
    // Upstream GLCanvas3D.cpp:4308: recover_from_free_camera before every
    // constrained rotation so the horizon stays level.
    m_camera.recoverFromFreeCamera();
    QVector3D pivot;
    if (m_ctrlRotationCenterActive) {
      // Upstream GLCanvas3D.cpp:4310-4317: Ctrl pivots on the cached
      // canvas-center ground pick.
      pivot = m_ctrlRotationCenter;
    } else {
      // USER-RULING (2026-10-10): the plain orbit always pivots on the
      // CURRENT PLATE CENTER, replacing the upstream selection-pivot
      // (GLCanvas3D.cpp:4661-4662 rotates on the selection bbox center).
      // Selection-following made the bed sweep around a model dragged
      // off-center, which read as a broken rotation axis.
      // MP-NAV follow-up (2026-10-20): bedCenter() is the SCENE-BOX
      // center -- with multiple plates that is the gap BETWEEN plates, and
      // orbiting on plate 2 swept the whole grid around a dead point (the
      // intermittent multi-plate rotation complaint). Compute the true
      // current-plate center from the same grid offset the bed quads use;
      // camera space negates scene Z (AXES-ROT), single plate degenerates
      // to bedCenter() exactly.
      float plateOffX = 0.0f;
      float plateOffZ = 0.0f;
      PrepareSceneData::plateGridOffset(m_currentPlateIndex, qMax(1, m_plateCount),
                                        m_bedWidth, m_bedDepth,
                                        plateOffX, plateOffZ);
      pivot = QVector3D(m_bedOriginX + plateOffX + m_bedWidth * 0.5f, 0.0f,
                        -(m_bedOriginY + plateOffZ + m_bedDepth * 0.5f));
    }
    m_camera.orbitAround(dxPx * 0.8f, dyPx * 0.8f, pivot);
  }
  markCameraInteracting();
  m_cameraDirty = true;
  update();
  emit navigatorLabelsChanged();
}

// P14 (CAM-PARITY): pick-based pan (upstream is_camera_pan block,
// GLCanvas3D.cpp:4692-4721): unproject the PREVIOUS and CURRENT cursor
// positions at ONE shared depth plane and translate the target by the world
// delta so the scene follows the cursor. Upstream unprojects both points at
// window z=0 -- the tight-frustum near plane (Camera.cpp
// calc_tight_frustrum_zs_around), i.e. a plane PERPENDICULAR to the view
// direction at the scene front -- and, crucially, REPLACES
// drag.start_position_2D with the cursor after every pan event
// (GLCanvas3D.cpp:4721): the translation is a per-frame delta. The previous
// Qt6 code anchored the "orig" pick at the press position and never advanced
// it, re-applying the cumulative press->cursor displacement on EVERY move --
// the total translation grew quadratically with the frame count, which read
// as "one small drag sweeps the whole scene". The plane choice sets the pan
// gain: the scene-front plane keeps the delta damped and scene-bounded
// exactly like upstream (the earlier bed-plane y=0 pick exploded at low
// elevation and flew the camera).
void RhiViewport::applyCameraPan(const QPointF &currentPosition)
{
  const float aspect = height() > 0 ? float(width()) / float(height()) : 1.0f;
  const QMatrix4x4 mvp = cameraMvp(aspect);
  const QSizeF vp(width(), height());
  const QVector3D referencePoint = m_camera.viewFrontPoint();
  QVector3D previousPoint;
  QVector3D currentPoint;
  if (CameraController::viewPlanePoint(mvp, vp, m_lastMousePosition,
                                       referencePoint, &previousPoint)
      && CameraController::viewPlanePoint(mvp, vp, currentPosition,
                                          referencePoint, &currentPoint)) {
    m_camera.translateWorld(previousPoint - currentPoint);
    markCameraInteracting();
    m_cameraDirty = true;
    update();
  }
}

// P14 (CAM-PARITY): the camera scene box follows the live bed footprint and
// height (upstream Camera::set_scene_box; drives the zoom bounds and the
// target validation in CameraController).
void RhiViewport::updateSceneExtent()
{
  const bool roundBed = m_bedShapeType == 1;
  const float width = roundBed ? m_bedDiameter : m_bedWidth;
  const float depth = roundBed ? m_bedDiameter : m_bedDepth;
  const float height = m_bedHeightToLid > 0.0f ? m_bedHeightToLid : 100.0f;
  // MP-NAV (dev plan 多盘 follow-up 2026-10-20): the scene box must span the
  // whole plate GRID, not one bed -- a single-bed box fed clampTarget a 3x
  // footprint around plate 0, so orbiting/panning near plate 2 snapped the
  // camera target back (the intermittent "rotation sometimes misbehaves"
  // report on multi-plate projects). Single plate degenerates to the old
  // extent exactly (cols = rows = 1).
  const int plateCount = qMax(1, m_plateCount);
  const int columns = OWzx::compute_colum_count(plateCount);
  const int rows = (plateCount + columns - 1) / columns;
  const float gridWidth =
      width + float(columns - 1) * float(OWzx::PartPlateGridLayout::strideX(width));
  const float gridDepth =
      depth + float(rows - 1) * float(OWzx::PartPlateGridLayout::strideY(depth));
  // AXES-ROT: the bed rect occupies scene Z in [-(originY+depth), -originY]
  // (raw slic3r originY negates into scene Z). The minZ argument stays the
  // single-bed near edge; the enlarged depth argument extends the far side
  // over the extra grid rows.
  m_camera.setSceneExtent(gridWidth, gridDepth, height, -(m_bedOriginY + depth));
  m_cameraDirty = true;
}

void RhiViewport::mouseReleaseEvent(QMouseEvent *event)
{
  m_ctrlRotationCenterActive = false;
  // v5.16 (NAVIGATOR): cube release either starts the snap interpolation
  // (click) or ends the drag; the scene handlers never see it.
  if (event->button() == Qt::LeftButton && m_navigatorPressActive) {
    finishNavigatorPress();
    event->accept();
    return;
  }
  if (event->button() == Qt::RightButton) {
    // P11: a right-button paint stroke ends here; it suppresses the context
    // menu (m_contextPressActive was cleared at press) and clears the
    // stroke button so hover painting does not inherit it.
    if (m_paintButton == 2) {
      m_paintButton = 0;
      m_dragButton = Qt::NoButton;
    }
    // CAM-PARITY: a right stroke that panned latches m_contextDragExceeded
    // (4px threshold) so the popup stays closed -- the upstream
    // ignore_right_up behavior after a camera move (GLCanvas3D.cpp:4641).
    m_rightDragPan = false;
    const bool suppress = !m_contextPressActive || m_contextDragExceeded
        || m_contextLayerEditingAtPress || m_contextToolCapturedAtPress;
    m_contextPressActive = false;
    m_contextToolCapturedAtPress = false;
    m_contextLayerEditingAtPress = false;
    if (!suppress) {
      const ViewportContextHit hit = classifyContextAt(event->position());
      if (hit.isMenuRequest()) {
        emit contextMenuRequested(int(hit.target), hit.sourceObjectIndex,
                                  hit.volumeIndex, hit.instanceIndex,
                                  hit.plateIndex, hit.popupPosition.x(),
                                  hit.popupPosition.y());
      }
    }
    event->accept();
    return;
  }
  // Phase 69: end the gizmo drag. The ViewModel coalesces all frame deltas
  // into one undo command.
  if (m_gizmoDragging && event->button() == Qt::LeftButton)
  {
    resetGizmoDragState();
    m_dragButton = Qt::NoButton;
    emit gizmoDragEnd();
    event->accept();
    return;
  }

  // AU-3 review: end a brim-ear point drag (VM pushes the undo command).
  if (event->button() == Qt::LeftButton && m_gizmoMode == GizmoBrimEars && !m_rectSelectActive) {
    emit brimEarDragEndRequested();
    m_dragButton = Qt::NoButton;
    event->accept();
    return;
  }

  // Phase 240 (GIZ-04): end the cut-plane grab (upstream on_stop_dragging
  // takes the "Move/Rotate cut plane" snapshot).
  if (m_cutPlaneGrab != 0 && event->button() == Qt::LeftButton)
  {
    m_cutPlaneGrab = 0;
    m_dragButton = Qt::NoButton;
    event->accept();
    return;
  }

  // SEL-MODIFIERS-RECT (upstream GLCanvas3D.cpp:4384-4391): LeftUp applies
  // the rectangle selection and stops the drag. The containment candidates
  // are resolved here in C++ (projection of the visible pick-scene batches);
  // QML only forwards modifiers + rect + contained sources to
  // EditorViewModel::selectObjectsInRect, which owns the state change.
  if (event->button() == Qt::LeftButton && m_rectSelectActive) {
    // AU-3 review: in BrimEars mode the rectangle drives point (de)selection
    // (upstream gizmo_event LeftUp with rectangle dragging), never the
    // object rubber-band selection.
    if (m_gizmoMode == GizmoBrimEars) {
      finishBrimRectSelect();
      m_dragButton = Qt::NoButton;
      m_pressPickedSourceObjectIndex = -1;
      m_pressPickedVolumeIndex = -1;
      event->accept();
      return;
    }
    m_rectSelectActive = false;
    const QRectF rect = m_selectionRubberBand;
    if (m_selectionRubberBandActive) {
      m_selectionRubberBandActive = false;
      emit selectionRubberBandChanged();
    }
    const QVariantList contained = containedRectangleSelectionSources(rect);
    emit rectangleSelectionFinished(int(m_pressModifiers), rect, contained);
    m_dragButton = Qt::NoButton;
    m_pressPickedSourceObjectIndex = -1;
    m_pressPickedVolumeIndex = -1;
    event->accept();
    return;
  }

  // CAM-PARITY: end the bed drag-move before click routing -- a moved object
  // is not a click, so the click-select below stays suppressed
  // (m_pressPickedSourceObjectIndex cleared); a sub-threshold release keeps
  // the candidate inert and falls through to the normal click select.
  if (event->button() == Qt::LeftButton && m_bedDragActive) {
    emit bedDragMoveEnd();
    m_bedDragActive = false;
    m_bedDragCandidate = false;
    m_bedDragSourceIndex = -1;
    m_bedDragLastWorldValid = false;
    m_pressPickedSourceObjectIndex = -1;
  }
  m_bedDragCandidate = false;
  m_bedDragSourceIndex = -1;

  if (event->button() == Qt::LeftButton && m_pressPickedSourceObjectIndex >= 0) {
    const QPointF releaseDelta = event->position() - m_pressPosition;
    const bool isClick = std::hypot(releaseDelta.x(), releaseDelta.y()) <= 4.0;
    if (isClick && pickSourceObjectAt(event->position()) == m_pressPickedSourceObjectIndex) {
      // SEL-MODIFIERS-RECT: Ctrl/Alt clicks route through the modifier-
      // carrying signal (Ctrl = additive toggle, Alt = part pick); the
      // no-modifier path keeps emitting objectPickedSource unchanged.
      // MeshBoolean gizmo picking needs the hit volumeIndex on plain
      // clicks too (pin GLGizmoMeshBoolean::gizmo_event picks volumes):
      // route those through the modifier-carrying signal as well.
      const bool modifierClick = (m_pressModifiers & (Qt::ControlModifier | Qt::AltModifier)) != 0
          || m_gizmoMode == GizmoMeshBoolean;
      if (modifierClick)
        emit objectPickedSourceWithModifiers(m_pressPickedSourceObjectIndex,
                                             m_pressPickedVolumeIndex,
                                             int(m_pressModifiers));
      else
        emit objectPickedSource(m_pressPickedSourceObjectIndex);
    }
  } else if (event->button() == Qt::LeftButton && m_pressPickedSourceObjectIndex < 0) {
    // Upstream GLCanvas3D.cpp LeftUp empty-canvas branch: a left click that
    // pressed and released on neither a volume nor a plate deselects all.
    // Guards mirrored from upstream: not while layer editing; Shift belongs
    // to the rectangle selection (handled in its own branch); with a gizmo
    // active a Ctrl+click keeps the selection, a plain click on empty canvas
    // closes it via deselect_all. The -1 pick forwards to
    // EditorViewModel::clearObjectSelection (PreparePage).
    const QPointF releaseDelta = event->position() - m_pressPosition;
    const bool isClick = std::hypot(releaseDelta.x(), releaseDelta.y()) <= 4.0;
    const bool ctrlHeld = (m_pressModifiers & Qt::ControlModifier) != 0;
    const bool gizmoGuardsSelection = ctrlHeld && m_selectedSourceObjectIndex >= 0;
    if (isClick && !m_layerEditingInputActive && !gizmoGuardsSelection) {
      // MP4 (dev plan 多盘 2026-10-20): a plain click on ANOTHER plate's
      // bed surface switches plates (upstream select_plate_by_hover_id
      // action 0, GLCanvas3D.cpp:4763-4771 -> Plater.cpp:21651-21660; the
      // plate switch itself rebuilds the per-plate selection). Icon rects
      // keep priority, and any modifier click stays a deselect so the
      // Ctrl/Shift selection semantics are untouched.
      int bodyPlate = -1;
      int iconPlate = -1;
      int iconId = -1;
      const bool plainClick = (m_pressModifiers
          & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier)) == 0;
      if (plainClick
          && !plateIconAt(event->position(), iconPlate, iconId)
          && plateBodyAt(event->position(), bodyPlate)
          && bodyPlate != m_currentPlateIndex) {
        emit plateBodyPicked(bodyPlate);
      } else {
        emit objectPickedSource(-1);
      }
    }
  }
  m_dragButton = Qt::NoButton;
  m_paintButton = 0;
  m_pressPickedSourceObjectIndex = -1;
  m_pressPickedVolumeIndex = -1;
  // Phase 121 (PAINT-03): release returns the brush cursor to hover (black).
  if (m_gizmoMode == GizmoSupportPaint ||
      m_gizmoMode == GizmoSeamPaint ||
      m_gizmoMode == GizmoMmuSegmentation)
    updateBrushCursorState(event->position(), 0 /*hover*/);
  event->accept();
}

bool RhiViewport::activeToolCapturesContextGesture() const
{
  return m_contextToolInputCaptured || m_gizmoDragging;
}

void RhiViewport::mouseUngrabEvent()
{
  // A stolen grab (popup opening, item hiding, window losing the pointer)
  // ends event delivery without a release. Leaving the latched drag state
  // would keep the camera orbit/pan (or an active tool) driving from stale
  // positions on the next interaction -- the intermittent fly-away class of
  // bugs. Reset every press-scoped latch the release paths clear.
  if (m_gizmoDragging) {
    resetGizmoDragState();
    emit gizmoDragEnd();
  }
  m_dragButton = Qt::NoButton;
  m_paintButton = 0;
  m_navigatorPressActive = false;
  m_contextPressActive = false;
  m_contextToolCapturedAtPress = false;
  m_contextLayerEditingAtPress = false;
  m_ctrlRotationCenterActive = false;
  m_cutPlaneGrab = 0;
  m_pressPickedSourceObjectIndex = -1;
  m_pressPickedVolumeIndex = -1;
  if (m_rectSelectActive) {
    m_rectSelectActive = false;
    if (m_selectionRubberBandActive) {
      m_selectionRubberBandActive = false;
      emit selectionRubberBandChanged();
    }
  }
}

void RhiViewport::hoverMoveEvent(QHoverEvent *event)
{
  // v5.16 (NAVIGATOR): cube hover highlight + face label (ImGuizmo hovered
  // face recolor, ImGuizmo.cpp:2923-2925).
  updateNavigatorHover(event->position(), false);
  // PLATEICONS-GL: bed icon hover swap + tooltip payload.
  updatePlateIconHover(event->position());
  setHoveredSourceObjectIndex(pickSourceObjectAt(event->position(), /*allowAabbFallback=*/true));
  // Phase 115 (MEASURE-04): drive the snap UX on mouse-move while the measure
  // gizmo is active. The ViewModel runs the two-stage pick + getFeature and
  // updates the readout live. Mirrors upstream GLGizmoMeasure on_mouse move.
  // AU-3 review: brim-ear hover ghost follows the cursor over the mesh
  // (upstream GLGizmoBrimEars Moving -> render_hover_point). Suppressed
  // while a button is held (drag/rect own the stream) or a rect drag runs.
  if (m_gizmoMode == GizmoBrimEars && m_dragButton == Qt::NoButton && !m_rectSelectActive)
    emitBrimEarHoverIfActive(event->position());
  emitMeasurePickIfActive(event->position(), event->modifiers());
  // Phase 240 (GIZ-03): drive the flatten hover highlight on mouse-move
  // (upstream GLGizmoFlatten hover recolors the hovered plane,
  // GLGizmoFlatten.cpp:107).
  emitFlattenPickIfActive(event->position(), /*click=*/false);
  // Phase 121 (PAINT-03/OV-05): track the brush-cursor position on hover so
  // the sphere cursor follows the mouse before a click (hover -> black cursor).
  updateBrushCursorState(event->position(), 0 /*hover*/);
  event->accept();
}

void RhiViewport::hoverLeaveEvent(QHoverEvent *event)
{
  // v5.16 (NAVIGATOR): clear the cube hover when the cursor leaves.
  updateNavigatorHover(event->position(), true);
  // PLATEICONS-GL: clear the bed-icon hover + tooltip payload.
  updatePlateIconHover(QPointF(-1e6, -1e6));
  setHoveredSourceObjectIndex(-1);
  // Phase 115 (MEASURE-04): clear the hovered feature when the cursor leaves
  // the viewport so no stale highlight lingers off-mesh. X3: the assembly
  // measure gizmo shares the flow.
  if (m_gizmoMode == GizmoMeasure || m_gizmoMode == GizmoAssemblyMeasure)
    emit measureHoverLeft();
  // Phase 240 (GIZ-03): clear the flatten hover highlight when the cursor
  // leaves the viewport (pickedSourceIndex -1 clears it in the ViewModel).
  if (m_gizmoMode == GizmoFlatten)
    emitFlattenPickIfActive(event->position(), /*click=*/false);
  // AU-3 review: cursor left the viewport — drop the brim hover ghost.
  if (m_gizmoMode == GizmoBrimEars)
    emit brimEarHoverLeaveRequested();
  // Phase 121 (PAINT-03): hide the brush cursor when the mouse leaves.
  updateBrushCursorState(event->position(), -1 /*hide*/);
  event->accept();
}

void RhiViewport::wheelEvent(QWheelEvent *event)
{
  // PAINT-CTRL-WHEEL (upstream GLGizmoPainterBase.cpp:584-631): with a paint
  // gizmo active, Ctrl+wheel tunes the brush parameters instead of zooming.
  // Brush cursors step the radius 0.2 within [0.4, 8] (CursorRadius*); the
  // SmartFill tool steps its seed-fill angle 1 deg within [0, 90]
  // (SmartFillAngle*); the GapFill tool steps the gap area 0.2 mm2 within
  // [0, 5] (GapArea*, PAINT-GAPFILL-PORT, GLGizmoPainterBase.cpp:624-627).
  // PAINT-MMU-TOOLS: the MMU tool set routes its own channels in the upstream
  // order -- HeightRange steps the band span 0.2 within [0.1, 8]
  // (CursorHeight*, GLGizmoPainterBase.cpp:584-592, first branch upstream),
  // BucketFill steps the fill angle, GapFill steps the gap area, and the
  // pointer brush tunes nothing (upstream POINTER matches no branch -- the
  // wheel falls through to zoom).
  // AU-3 review: Ctrl+wheel tunes the brim-ear radius (upstream
  // GLGizmoBrimEars MouseWheelUp/Down with control_down, ±0.1 per notch).
  if (m_gizmoMode == GizmoBrimEars && (event->modifiers() & Qt::ControlModifier)) {
    const float delta = float(event->angleDelta().y()) / 120.0f;
    if (delta != 0.f) {
      emit brimEarRadiusWheelRequested(delta > 0.f ? 1 : -1);
      event->accept();
      return;
    }
  }
  const bool mmuTool = (m_gizmoMode == GizmoMmuSegmentation);
  const bool mmuPointerBrush =
      mmuTool && m_mmuPaintTool == 0 && m_brushCursorType == 2;
  if (event->modifiers() & Qt::ControlModifier &&
      (m_gizmoMode == GizmoSupportPaint ||
       m_gizmoMode == GizmoSeamPaint ||
       m_gizmoMode == GizmoMmuSegmentation)) {
    const float delta = float(event->angleDelta().y()) / 120.0f;
    if (delta != 0.f && !mmuPointerBrush) {
      const bool down = delta < 0.f;
      if (mmuTool && m_mmuPaintTool == 4) {
        // PAINT-MMU-TOOLS: m_cursor_height step (upstream
        // GLGizmoPainterBase.cpp:584-592 -- CursorHeightStep 0.2 clamped to
        // [CursorHeightMin 0.1, CursorHeightMax 8],
        // GLGizmoPainterBase.hpp:242-245). The new value round-trips through
        // heightRangeTuned -> QML -> EditorViewModel.paintHeightRange so the
        // band + the panel slider follow the wheel.
        const double next = down ? m_brushHeightRange - 0.2
                                 : m_brushHeightRange + 0.2;
        m_brushHeightRange = qBound(0.1, next, 8.0);
        emit heightRangeTuned(m_brushHeightRange);
      } else if ((m_paintToolType == 3 &&
                  m_gizmoMode == GizmoSupportPaint) ||
                 (mmuTool && m_mmuPaintTool == 3)) {
        // PAINT-GAPFILL-PORT: gap_area step (upstream
        // GLGizmoPainterBase.cpp:624-627). The new value round-trips through
        // gapAreaTuned -> QML -> EditorViewModel.supportPaintGapArea so the
        // -3 fragment overlay and the panel slider follow the wheel.
        // PAINT-MMU-TOOLS: the MMU GapFill chip steps the same shared
        // threshold (upstream GAP_FILL wheel is gizmo-independent).
        const float next = down ? m_gapArea - 0.2f : m_gapArea + 0.2f;
        m_gapArea = qBound(0.0f, next, 5.0f);
        emit gapAreaTuned(double(m_gapArea));
      } else if (m_paintToolType == 2 || (mmuTool && m_mmuPaintTool == 1)) {
        const float next = down ? m_smartFillAngle - 1.f : m_smartFillAngle + 1.f;
        m_smartFillAngle = qBound(0.0f, next, 90.0f);
      } else {
        const float next = down ? m_brushRadius - 0.2f : m_brushRadius + 0.2f;
        m_brushRadius = qBound(0.4f, next, 8.0f);
      }
      event->accept();
      update();
      return;
    }
  }
  // PAINT-ALT-WHEEL-CLIP (upstream GLGizmoPainterBase.cpp:632-641, the
  // else-if after the ctrl_down branch): with a paint gizmo active, Alt+wheel
  // sweeps the cross-section (clipping) plane ratio instead of zooming --
  // wheel down steps -0.01 clamped to 0, wheel up steps +0.01 clamped to 1
  // (ObjectClipper::set_position_by_ratio). The new ratio round-trips through
  // paintClippingTuned -> QML -> EditorViewModel.paintClippingPosition so the
  // clipped-side pick rejection + the panel sliders follow the wheel (same
  // write-back contract as gapAreaTuned).
  else if (event->modifiers() & Qt::AltModifier &&
           (m_gizmoMode == GizmoSupportPaint ||
            m_gizmoMode == GizmoSeamPaint ||
            m_gizmoMode == GizmoMmuSegmentation)) {
    const float delta = float(event->angleDelta().y()) / 120.0f;
    if (delta != 0.f) {
      const double next = (delta < 0.f)
          ? m_paintClippingPosition - 0.01
          : m_paintClippingPosition + 0.01;
      m_paintClippingPosition = qBound(0.0, next, 1.0);
      emit paintClippingTuned(m_paintClippingPosition);
      event->accept();
      update();
      return;
    }
  }
  // v5.12 gap-closure: reverseZoom inverts the wheel direction (upstream
  // reverse_mouse_wheel_zoom, GLCanvas3D.cpp:3765). One notch = +-1 like the
  // upstream GetWheelRotation/GetWheelDelta ratio.
  float delta = float(event->angleDelta().y()) / 120.0f;
  if (m_reverseZoom)
    delta = -delta;
  if (!m_zoomToMouse) {
    // Upstream GLCanvas3D.cpp:3768: plain center zoom.
    m_camera.zoom(delta);
  } else {
    // Upstream zoom_to_mouse (GLCanvas3D.cpp:4007-4028): displacement between
    // the cursor and the canvas center unprojected at ONE shared depth plane
    // (upstream window z=0 = tight-frustum near plane; here the scene-front
    // plane via viewFrontPoint, matching the pan pick), translate, zoom, then
    // translate back scaled by the zoom ratio so the point under the cursor
    // stays. The view-parallel plane keeps the displacement scene-bounded at
    // any elevation -- the earlier bed-plane pick exploded at low elevation
    // and flew the camera.
    const float aspect = height() > 0 ? float(width()) / float(height()) : 1.0f;
    const QMatrix4x4 mvp = cameraMvp(aspect);
    const QSizeF vp(width(), height());
    const QVector3D referencePoint = m_camera.viewFrontPoint();
    QVector3D centerPoint;
    QVector3D mousePoint;
    if (CameraController::viewPlanePoint(
            mvp, vp, QPointF(width() * 0.5, height() * 0.5),
            referencePoint, &centerPoint)
        && CameraController::viewPlanePoint(mvp, vp, event->position(),
                                            referencePoint, &mousePoint)) {
      const QVector3D displacement = mousePoint - centerPoint;
      m_camera.translateWorld(displacement);
      const float distanceBefore = m_camera.distance();
      m_camera.zoom(delta);
      const float distanceAfter = m_camera.distance();
      if (distanceAfter > 1e-5f) {
        // Upstream: translate(-displacement / (new_zoom / origin_zoom));
        // zoom ~ 1/distance puts distanceAfter/distanceBefore in the
        // denominator position.
        m_camera.translateWorld(-displacement
                                * (distanceAfter / distanceBefore));
      }
    } else {
      m_camera.zoom(delta);
    }
  }
  markCameraInteracting();
  m_cameraDirty = true;
  event->accept();
  update();
  emit navigatorLabelsChanged();
}


// ===========================================================================
// Phase 69/70: gizmo-axis picking helpers
// ===========================================================================
QVector3D RhiViewport::currentGizmoCenter() const
{
  // P15.11 (MULTICENTER): pivot on the union AABB of ALL selected objects
  // (upstream Selection::get_bounding_box().center()), matching the center the
  // renderer draws the gizmo at. Falls back to the back-compat single index
  // when only that legacy property was written.
  QList<int> indices;
  indices.reserve(m_selectedSourceObjectIndices.size());
  for (const QVariant &entry : m_selectedSourceObjectIndices)
    indices.append(entry.toInt());
  if (indices.isEmpty() && m_selectedSourceObjectIndex >= 0)
    indices.append(m_selectedSourceObjectIndex);
  return GizmoCenter::fromSelectedIndices(indices, m_pickBatches);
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

void RhiViewport::resetGizmoDragState()
{
  m_gizmoDragging = false;
  m_gizmoAxis = 0;
  m_gizmoDragMode = GizmoMove;
  m_gizmoDragStartT = 0.f;
  m_gizmoRotateStartAngle = 0.f;
  m_gizmoDragCenter = {};
}

// ===========================================================================
// Phase 115 (MEASURE-04): measure-gizmo snap UX wiring
// ===========================================================================
void RhiViewport::emitMeasurePickIfActive(const QPointF &position,
                                          Qt::KeyboardModifiers modifiers)
{
  // The measure gizmo (Prepare) and the assembly-measure gizmo (X3: the
  // assembly readouts re-route to the same picked-feature flow) drive this
  // path. Other gizmos (move/rotate/scale/cut/flatten/...) keep their
  // existing mouse handling untouched.
  if (m_gizmoMode != GizmoMeasure && m_gizmoMode != GizmoAssemblyMeasure)
    return;

  // Stage-1: cheap ray->AABB prefilter over the scene vertices. Returns -1
  // when the ray misses every object's AABB (the ViewModel clears the hover
  // highlight in that case).
  const int pickedSourceIndex = pickSourceObjectAt(position);
  if (pickedSourceIndex < 0) {
    emit measureHoverLeft();
    return;
  }

  // Build the world-space pick ray (same GizmoMath::computeRay the object
  // picking + gizmo-axis picking already use). The ViewModel feeds this to
  // SceneRaycaster::hitTest (Phase 113 stage-2).
  const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
  if (viewSize.width() <= 1 || viewSize.height() <= 1)
    return;
  const float aspect = float(viewSize.width()) / float(viewSize.height());
  auto [rayOrigin, rayDirection] = GizmoMath::computeRay(
      float(position.x()), float(position.y()),
      viewSize,
      m_camera.projMatrix(aspect), m_camera.viewMatrix());

  // Shift toggle (GLGizmoMeasure.cpp:409-442): Qt::ShiftModifier forces
  // EMode::PointSelection; absence keeps the default FeatureSelection.
  const bool shiftHeld = (modifiers & Qt::ShiftModifier) != 0;
  // The parameters are named worldOrigin/worldDirection on the signal (not
  // rayOrigin/rayDirection) to keep the literal "ray" out of PreparePage.qml
  // (the rhiViewportSelectionPickingBridgeStaysCppOwned audit forbids it).
  emit measurePickRequested(rayOrigin, rayDirection, pickedSourceIndex, shiftHeld);
}

// ===========================================================================
// Phase HOLLOW: hollow-gizmo pick wiring (drain hole placement)
// ===========================================================================
void RhiViewport::emitHollowPickIfActive(const QPointF &position,
                                         Qt::KeyboardModifiers modifiers)
{
  // Only the hollow gizmo drives this path (mirror of emitMeasurePickIfActive).
  if (m_gizmoMode != GizmoHollow)
    return;

  Q_UNUSED(modifiers); // hollow placement is single-click, no modifier branching

  // Stage-1: cheap ray->AABB prefilter over the scene vertices.
  const int pickedSourceIndex = pickSourceObjectAt(position);
  if (pickedSourceIndex < 0)
    return; // missed every object's AABB -- no hole placed

  // Build the world-space pick ray (same GizmoMath::computeRay the measure
  // path uses). The ViewModel feeds this to SceneRaycaster::hitTest.
  const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
  if (viewSize.width() <= 1 || viewSize.height() <= 1)
    return;
  const float aspect = float(viewSize.width()) / float(viewSize.height());
  auto [rayOrigin, rayDirection] = GizmoMath::computeRay(
      float(position.x()), float(position.y()),
      viewSize,
      m_camera.projMatrix(aspect), m_camera.viewMatrix());

  emit hollowPickRequested(rayOrigin, rayDirection, pickedSourceIndex);
}

// AU-3: BrimEars pick emit (mirror of emitHollowPickIfActive).
void RhiViewport::emitBrimEarPickIfActive(const QPointF &position,
                                         Qt::KeyboardModifiers modifiers)
{
  // Only the BrimEars gizmo drives this path (mirror of emitMeasurePickIfActive).
  if (m_gizmoMode != GizmoBrimEars)
    return;

  Q_UNUSED(modifiers); // hollow placement is single-click, no modifier branching

  // Stage-1: cheap ray->AABB prefilter over the scene vertices.
  const int pickedSourceIndex = pickSourceObjectAt(position);
  if (pickedSourceIndex < 0)
    return; // missed every object's AABB -- no ear placed

  // Build the world-space pick ray (same GizmoMath::computeRay the measure
  // path uses). The ViewModel feeds this to SceneRaycaster::hitTest.
  const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
  if (viewSize.width() <= 1 || viewSize.height() <= 1)
    return;
  const float aspect = float(viewSize.width()) / float(viewSize.height());
  auto [rayOrigin, rayDirection] = GizmoMath::computeRay(
      float(position.x()), float(position.y()),
      viewSize,
      m_camera.projMatrix(aspect), m_camera.viewMatrix());

  emit brimEarPickRequested(rayOrigin, rayDirection, pickedSourceIndex, int(modifiers));
}

// AU-3 review: hover streaming (mirror of emitBrimEarPickIfActive, but a
// stage-1 miss still emits with index -1 so the VM clears the ghost).
void RhiViewport::emitBrimEarHoverIfActive(const QPointF &position)
{
  if (m_gizmoMode != GizmoBrimEars)
    return;
  const int pickedSourceIndex = pickSourceObjectAt(position);
  const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
  if (viewSize.width() <= 1 || viewSize.height() <= 1)
    return;
  const float aspect = float(viewSize.width()) / float(viewSize.height());
  auto [rayOrigin, rayDirection] = GizmoMath::computeRay(
      float(position.x()), float(position.y()),
      viewSize, m_camera.projMatrix(aspect), m_camera.viewMatrix());
  emit brimEarHoverRequested(rayOrigin, rayDirection, pickedSourceIndex);
}

// AU-3 review: finish the brim rectangle drag (upstream LeftUp/ShiftUp/
// AltUp with the rectangle dragging). Emits the rect + camera matrices; the
// ViewModel owns projection, occlusion and (de)selection.
void RhiViewport::finishBrimRectSelect()
{
  if (!m_rectSelectActive)
    return;
  m_rectSelectActive = false;
  const QRectF rect = m_selectionRubberBand;
  if (m_selectionRubberBandActive) {
    m_selectionRubberBandActive = false;
    emit selectionRubberBandChanged();
  }
  const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
  const float aspect = float(viewSize.width()) / float(viewSize.height());
  emit brimRectSelectFinished(int(m_pressModifiers), rect, viewSize,
                              m_camera.viewMatrix(), m_camera.projMatrix(aspect));
}

// ===========================================================================
// v5.13: cut connector-pin pick wiring (place connector on click). The
// placement point is the pick ray's intersection with the REAL cut plane
// (upstream unproject_on_cut_plane, GLGizmoCut.cpp:3694) -- not the mesh
// surface hit -- so the pin always straddles the plane that actually cuts.
// ===========================================================================
void RhiViewport::emitCutConnectorPickIfActive(const QPointF &position,
                                               Qt::KeyboardModifiers modifiers)
{
  // Only the unified cut gizmo with connector editing on drives this path
  // (the press branch additionally guards m_cutConnectorEditing).
  if (m_gizmoMode != GizmoCut || !m_cutConnectorEditing)
    return;
  Q_UNUSED(modifiers);

  QVector3D planeCenter, planeNormal;
  if (!cutPlacementPlane(planeCenter, planeNormal))
    return;

  const int pickedSourceIndex = pickSourceObjectAt(position);
  if (pickedSourceIndex < 0)
    return;

  const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
  if (viewSize.width() <= 1 || viewSize.height() <= 1)
    return;
  const float aspect = float(viewSize.width()) / float(viewSize.height());
  auto [rayOrigin, rayDirection] = GizmoMath::computeRay(
      float(position.x()), float(position.y()),
      viewSize,
      m_camera.projMatrix(aspect), m_camera.viewMatrix());

  const float denom = QVector3D::dotProduct(planeNormal, rayDirection);
  if (qFuzzyIsNull(denom))
    return; // ray parallel to the cut plane
  const float t = QVector3D::dotProduct(planeNormal, planeCenter - rayOrigin) / denom;
  if (t <= 0.f)
    return; // plane behind the camera
  emit cutConnectorPickRequested(rayOrigin + rayDirection * t, pickedSourceIndex);
}

// Real cut-plane frame in scene coordinates for connector placement. The
// service cut (MeshEditService buildCutPlaneFrame) passes the plane through
// the instance bounding-box centre offset by cutPosition along the MODEL
// axis; the scene frame permutes the model axes (model (x,y,z) renders as
// scene (x, z, -y)). The rendered plane quad still uses the legacy scene-axis
// slot convention (pre-existing Phase 240 behaviour), so placement derives
// the plane here from the model semantics instead of reusing that centre.
bool RhiViewport::cutPlacementPlane(QVector3D &centerOut, QVector3D &normalOut) const
{
  const_cast<RhiViewport *>(this)->updatePickingMetadata();
  const int selected = m_selectedSourceObjectIndex;
  if (selected < 0)
    return false;
  bool found = false;
  float minX = 0.f, minY = 0.f, minZ = 0.f, maxX = 0.f, maxY = 0.f, maxZ = 0.f;
  for (const PrepareSceneData::ModelBatch &batch : m_pickBatches) {
    if (batch.sourceObjectIndex != selected)
      continue;
    if (!found) {
      minX = batch.bounds.minX; minY = batch.bounds.minY; minZ = batch.bounds.minZ;
      maxX = batch.bounds.maxX; maxY = batch.bounds.maxY; maxZ = batch.bounds.maxZ;
      found = true;
      continue;
    }
    minX = std::min(minX, batch.bounds.minX);
    minY = std::min(minY, batch.bounds.minY);
    minZ = std::min(minZ, batch.bounds.minZ);
    maxX = std::max(maxX, batch.bounds.maxX);
    maxY = std::max(maxY, batch.bounds.maxY);
    maxZ = std::max(maxZ, batch.bounds.maxZ);
  }
  if (!found)
    return false;
  // Scene bounds centre -> model frame (inverse of model (x,y,z) -> scene
  // (x, z, -y)), shift along the model axis, then map back to scene.
  const QVector3D sceneCenter((minX + maxX) * 0.5f, (minY + maxY) * 0.5f, (minZ + maxZ) * 0.5f);
  QVector3D modelCenter(sceneCenter.x(), -sceneCenter.z(), sceneCenter.y());
  const float posOnAxis = float(m_cutPosition);
  switch (m_cutAxis) {
  case 0: modelCenter.setX(modelCenter.x() + posOnAxis); break;
  case 1: modelCenter.setY(modelCenter.y() + posOnAxis); break;
  default: modelCenter.setZ(modelCenter.z() + posOnAxis); break;
  }
  centerOut = QVector3D(modelCenter.x(), modelCenter.z(), -modelCenter.y());
  // Model axis normals in scene coordinates (model Y renders as scene -Z,
  // model Z as scene Y), tilted by the interactive plane rotation with the
  // same world->scene axis mapping the rendered quad and grabbers use.
  QVector3D axisScene(1.f, 0.f, 0.f);
  if (m_cutAxis == 1)
    axisScene = QVector3D(0.f, 0.f, -1.f);
  else if (m_cutAxis == 2)
    axisScene = QVector3D(0.f, 1.f, 0.f);
  QMatrix4x4 tilt;
  tilt.rotate(m_cutRotationX, 1.f, 0.f, 0.f);
  tilt.rotate(m_cutRotationY, 0.f, 0.f, 1.f);
  tilt.rotate(m_cutRotationZ, 0.f, 1.f, 0.f);
  normalOut = tilt.mapVector(axisScene).normalized();
  return true;
}

// ===========================================================================
// Phase 120 (PAINT-01): paint-gizmo pick wiring
// ===========================================================================
void RhiViewport::emitPaintPickIfActive(const QPointF &position,
                                        Qt::KeyboardModifiers modifiers)
{
  // Only the three paint gizmos drive this path. Other gizmos (move/rotate/
  // scale/measure/cut/flatten/...) keep their existing mouse handling.
  // TS-06: gate on m_gizmoMode in {GizmoSupportPaint, GizmoSeamPaint,
  // GizmoMmuSegmentation}.
  const bool isPaintGizmo =
      (m_gizmoMode == GizmoSupportPaint ||
       m_gizmoMode == GizmoSeamPaint ||
       m_gizmoMode == GizmoMmuSegmentation);
  if (!isPaintGizmo)
    return;

  // Stage-1: cheap ray->AABB prefilter (same pickSourceObjectAt the measure
  // path uses). Returns -1 when the ray misses every object's AABB.
  const int pickedSourceIndex = pickSourceObjectAt(position);
  if (pickedSourceIndex < 0)
    return;

  // Build the world-space pick ray (same GizmoMath::computeRay the object
  // picking + measure pick already use). The ViewModel feeds this to
  // SceneRaycaster::hitTest (Phase 113 stage-2) which resolves the facet +
  // mesh-local hit that PaintEngine::paintAt needs.
  const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
  if (viewSize.width() <= 1 || viewSize.height() <= 1)
    return;
  const float aspect = float(viewSize.width()) / float(viewSize.height());
  auto [rayOrigin, rayDirection] = GizmoMath::computeRay(
      float(position.x()), float(position.y()),
      viewSize,
      m_camera.projMatrix(aspect), m_camera.viewMatrix());

  // Phase 240 (GIZ-02): when the SmartFill tool is active OR Shift is held on
  // CLICK, the pick routes to the smart-fill path instead (upstream
  // ToolType::SMART_FILL seed fill; Phase 240 spec maps Shift+click to smart
  // fill). Smart fill only fires on press -- a shift-DRAG keeps the brush
  // path so a drag does not spam seed fills (upstream SMART_FILL is
  // click-driven).
  const double brushRadius = double(m_brushRadius);
  const int    cursorType  = m_brushCursorType;
  const bool   shiftHeld   = (modifiers & Qt::ShiftModifier) != 0;
  // P11 (upstream GLGizmoPainterBase.cpp:662-671): Shift holds new_state at
  // NONE, i.e. Shift is a temporary ERASER for every painter gizmo (the
  // earlier smart-fill mapping inverted this). The right button paints the
  // alternate state (PainterBase default right=BLOCKER; the complement of
  // the active tool keeps the Enforcer/Blocker pair symmetric).
  int paintState;
  if (m_paintButton == 2)
    paintState = (m_paintState == 2) ? 1 : 2;
  else if (shiftHeld)
    paintState = 0;
  else
    paintState = m_paintState;
  // PAINT-MMU-TOOLS: the MMU gizmo routes its own tool set BEFORE the shared
  // channels (upstream GLGizmoMmuSegmentation keeps its own m_current_tool
  // independent of the other painter gizmos). Press-only like the smart fill
  // -- a drag would restage the same region on every move event. Shift keeps
  // its temporary-eraser meaning (paintState NONE above), so Shift+click on
  // these tools erases the region/band (upstream runs the same fill branch
  // with new_state NONE).
  if (m_gizmoMode == GizmoMmuSegmentation) {
    // HeightRange tool (upstream HeightRangeIcon -> BRUSH + HEIGHT_RANGE):
    // click anchors the band at the hit's world Z.
    if (m_mmuPaintTool == 4) {
      if (m_paintClickPress && m_paintButton != 2) {
        emit heightRangePickRequested(rayOrigin, rayDirection, m_camera.eye(),
                                      m_camera.forwardVector(),
                                      pickedSourceIndex, paintState,
                                      m_brushHeightRange);
      }
      return;
    }
    // BucketFill tool (upstream FillButtonIcon -> BUCKET_FILL) and the
    // pointer brush (upstream TriangleButtonIcon -> BRUSH + POINTER, routed
    // as bucket_fill with angle -1 + propagate false,
    // GLGizmoMmuSegmentation.cpp:594-595 + GLGizmoPainterBase.cpp:790-793).
    const bool bucketTool = (m_mmuPaintTool == 1);
    const bool pointerBrush =
        (m_mmuPaintTool == 0 && m_brushCursorType == 2);
    if ((bucketTool || pointerBrush) && m_paintClickPress &&
        m_paintButton != 2) {
      // Unchecked edge detection = angle -1 (upstream m_smart_fill_angle =
      // -1.f when m_detect_geometry_edge is off,
      // GLGizmoMmuSegmentation.cpp:633-637).
      const double seedFillAngle = bucketTool
          ? (m_mmuBucketEdgeDetection ? double(m_smartFillAngle) : -1.0)
          : -1.0;
      emit bucketFillPickRequested(rayOrigin, rayDirection,
                                   m_camera.forwardVector(),
                                   pickedSourceIndex, paintState,
                                   seedFillAngle, /*propagate=*/bucketTool);
      return;
    }
    // GapFill tool (upstream GapFillIcon -> GAP_FILL): clicks paint nothing
    // (upstream GAP_FILL matches no click branch -- the fragment merge runs
    // from the Perform button; the Qt6 port keeps the -3 preview only).
    if (m_mmuPaintTool == 3)
      return;
  }
  // Phase 240 (GIZ-02): SmartFill is the tool chip (paintToolType==2) firing
  // on PRESS only -- a shift-DRAG keeps the brush path and the right button
  // never smart-fills.
  const bool   smartFill   = (m_paintToolType == 2) && !shiftHeld &&
                             m_paintButton != 2 && m_paintClickPress;

  if (smartFill) {
    emit smartFillPickRequested(rayOrigin, rayDirection,
                                m_camera.forwardVector(), pickedSourceIndex,
                                paintState, double(m_smartFillAngle),
                                m_paintOnOverhangsOnly,
                                double(m_paintOverhangAngle));
    return;
  }

  // Forward to QML opaquely (no ray math in QML -- same contract as
  // measurePickRequested). QML connects this to EditorViewModel::paintAtFacet.
  // cameraForward (PAINT-ALT-WHEEL-CLIP) is the camera look direction the
  // cross-section plane normal derives from (upstream -camera.
  // get_dir_forward(), ObjectClipper::set_position_by_ratio).
  emit paintPickRequested(rayOrigin, rayDirection, m_camera.eye(),
                          m_camera.forwardVector(),
                          pickedSourceIndex, brushRadius, cursorType, paintState,
                          /*smartFill=*/0);
}

// ===========================================================================
// Phase 240 (GIZ-03): flatten gizmo pick wiring (hover highlight + click)
// ===========================================================================
void RhiViewport::emitFlattenPickIfActive(const QPointF &position, bool click)
{
  // Only the Flatten gizmo drives this path.
  if (m_gizmoMode != GizmoFlatten)
    return;

  // Stage-1: cheap ray->AABB prefilter (same pickSourceObjectAt the measure
  // path uses). -1 = miss (hover clears the highlight).
  const int pickedSourceIndex = pickSourceObjectAt(position);

  const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
  if (viewSize.width() <= 1 || viewSize.height() <= 1)
    return;
  const float aspect = float(viewSize.width()) / float(viewSize.height());
  auto [rayOrigin, rayDirection] = GizmoMath::computeRay(
      float(position.x()), float(position.y()),
      viewSize,
      m_camera.projMatrix(aspect), m_camera.viewMatrix());

  if (click)
    emit flattenPickRequested(rayOrigin, rayDirection, pickedSourceIndex);
  else
    emit flattenHoverRequested(rayOrigin, rayDirection, pickedSourceIndex);
}

// ===========================================================================
// Phase 240 (GIZ-04): interactive cut-plane pick + drag helpers
// ===========================================================================
QVector3D RhiViewport::cutPlaneCenter() const
{
  // The plane sits on the cut axis at cutPosition inside the selected
  // object's bounds; the renderer builds the quad from the same bounds.
  // Rebuild them from the picking scene batches (same data source the
  // renderer's uploadCutPlaneBuffers uses).
  const_cast<RhiViewport *>(this)->updatePickingMetadata();
  const int selected = m_selectedSourceObjectIndex;
  if (selected < 0)
    return {};
  bool found = false;
  float minX = 0.f, minY = 0.f, minZ = 0.f, maxX = 0.f, maxY = 0.f, maxZ = 0.f;
  for (const PrepareSceneData::ModelBatch &batch : m_pickBatches) {
    if (batch.sourceObjectIndex != selected)
      continue;
    if (!found) {
      minX = batch.bounds.minX; minY = batch.bounds.minY; minZ = batch.bounds.minZ;
      maxX = batch.bounds.maxX; maxY = batch.bounds.maxY; maxZ = batch.bounds.maxZ;
      found = true;
      continue;
    }
    minX = std::min(minX, batch.bounds.minX);
    minY = std::min(minY, batch.bounds.minY);
    minZ = std::min(minZ, batch.bounds.minZ);
    maxX = std::max(maxX, batch.bounds.maxX);
    maxY = std::max(maxY, batch.bounds.maxY);
    maxZ = std::max(maxZ, batch.bounds.maxZ);
  }
  if (!found)
    return {};
  switch (m_cutAxis) {
  case 0: return QVector3D(m_cutPosition, (minY + maxY) * 0.5f, (minZ + maxZ) * 0.5f);
  case 1: return QVector3D((minX + maxX) * 0.5f, m_cutPosition, (minZ + maxZ) * 0.5f);
  default: return QVector3D((minX + maxX) * 0.5f, (minY + maxY) * 0.5f, m_cutPosition);
  }
}

int RhiViewport::pickCutPlaneAt(const QPointF &position)
{
  if (m_gizmoMode != GizmoCut)
    return 0;
  if (m_selectedSourceObjectIndex < 0)
    return 0;
  const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
  if (viewSize.width() <= 1 || viewSize.height() <= 1)
    return 0;
  const float aspect = float(viewSize.width()) / float(viewSize.height());
  const QMatrix4x4 proj = m_camera.projMatrix(aspect);
  const QMatrix4x4 view = m_camera.viewMatrix();

  const QVector3D center = cutPlaneCenter();
  if (center.isNull())
    return 0;

  // Grabber screen hit test (upstream GLGizmoCut3D rotation grabbers sit on
  // the plane border). Two tilt grabbers: one on +X side of the plane (tilt
  // around world X), one on +Y side (tilt around world Y). 14px hit radius
  // matches the gizmo axis hit tolerance.
  const QVector3D axisX = QVector3D(1.f, 0.f, 0.f);
  const QVector3D axisY = QVector3D(0.f, 1.f, 0.f);
  // Plane-local frame: the two axes perpendicular to the cut axis.
  QVector3D u, v;
  switch (m_cutAxis) {
  case 0: u = QVector3D(0.f, 1.f, 0.f); v = QVector3D(0.f, 0.f, 1.f); break;
  case 1: u = QVector3D(1.f, 0.f, 0.f); v = QVector3D(0.f, 0.f, 1.f); break;
  default: u = QVector3D(1.f, 0.f, 0.f); v = QVector3D(0.f, 1.f, 0.f); break;
  }
  auto projectToScreen = [&](const QVector3D &world) -> QVector2D {
    const QVector4D clip = proj * view * QVector4D(world, 1.f);
    if (qFuzzyIsNull(clip.w()))
      return {};
    const QVector3D ndc = clip.toVector3D() / clip.w();
    return QVector2D((ndc.x() * 0.5f + 0.5f) * float(viewSize.width()),
                     (1.f - (ndc.y() * 0.5f + 0.5f)) * float(viewSize.height()));
  };
  // Grabber extent: a small world-space offset along the plane axes so the
  // handles sit on the plane border area; the plane tilt rotates the
  // offsets so the pick stays glued to the rendered grabbers.
  QMatrix4x4 grabRot;
  grabRot.rotate(m_cutRotationX, 1.f, 0.f, 0.f);   // world X -> scene X
  grabRot.rotate(m_cutRotationY, 0.f, 0.f, 1.f);   // world Y -> scene Z
  grabRot.rotate(m_cutRotationZ, 0.f, 1.f, 0.f);   // world Z -> scene Y
  const QVector3D g1 = center + grabRot.mapVector(u * 6.f);
  const QVector3D g2 = center + grabRot.mapVector(v * 6.f);
  const QVector2D s1 = projectToScreen(g1);
  const QVector2D s2 = projectToScreen(g2);
  const QVector2D cursor(float(position.x()), float(position.y()));
  const float grabRadius = 14.f;
  if ((cursor - s1).length() <= grabRadius)
    return 2; // tilt around world X
  if ((cursor - s2).length() <= grabRadius)
    return 3; // tilt around world Y

  // Plane body: project the cursor ray onto the cut axis parameter and
  // accept when the ray's closest approach to the plane center is within the
  // object's half-diagonal (coarse plane hit; upstream unprojects onto the
  // cut plane).
  auto [orig, dir] = GizmoMath::computeRay(
      float(position.x()), float(position.y()), viewSize, proj, view);
  const QVector3D axisDir =
      (m_cutAxis == 0) ? axisX : (m_cutAxis == 1) ? axisY : QVector3D(0.f, 0.f, 1.f);
  const float t = GizmoMath::rayToAxisT(orig, dir, axisDir, center);
  if (t <= -1e6f)
    return 0; // ray parallel to axis -- treat as miss
  // Closest point on the ray to the plane center (perpendicular distance to
  // the plane quad, coarse).
  const QVector3D onAxis = center + axisDir * t;
  const QVector3D toRay = orig + dir * 1.f - onAxis;
  Q_UNUSED(toRay);
  // Accept the drag when the cursor is near the plane's on-axis position
  // (within 1/3 screen height of the projected center, matching the coarse
  // gizmo hit tolerance).
  const QVector2D centerScreen = projectToScreen(center);
  const QVector2D onAxisScreen = projectToScreen(onAxis);
  if ((centerScreen - onAxisScreen).length() <= float(viewSize.height()) * 0.2f)
    return 1;
  return 0;
}

void RhiViewport::updateCutPlane()
{
  // Rotation changes must re-upload the rotated plane quad. The renderer
  // keys off m_cutPlaneDirty via synchronize(); there is no direct handle
  // from the item, so bump the picking scene generation which the renderer
  // treats as a scene change (mirrors how cutAxis/cutPosition setters work
  // through the synchronize pull).
  ++m_modelGeneration;
  update();
}

// ===========================================================================
// Phase 240 (GIZ-05/GIZ-06): world<->screen helpers
// ===========================================================================
QPointF RhiViewport::projectWorldToScreen(float worldX, float worldY,
                                          float worldZ) const
{
  const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
  if (viewSize.width() <= 1 || viewSize.height() <= 1)
    return {};
  const float aspect = float(viewSize.width()) / float(viewSize.height());
  const QVector4D clip = m_camera.projMatrix(aspect) * m_camera.viewMatrix()
                             * QVector4D(worldX, worldY, worldZ, 1.f);
  if (qFuzzyIsNull(clip.w()))
    return {};
  const QVector3D ndc = clip.toVector3D() / clip.w();
  return QPointF(double((ndc.x() * 0.5f + 0.5f) * float(viewSize.width())),
                 double((1.f - (ndc.y() * 0.5f + 0.5f)) * float(viewSize.height())));
}

QPointF RhiViewport::screenToBedPoint(qreal screenX, qreal screenY) const
{
  const QSize viewSize{std::max(1, int(width())), std::max(1, int(height()))};
  if (viewSize.width() <= 1 || viewSize.height() <= 1)
    return QPointF();
  const float aspect = float(viewSize.width()) / float(viewSize.height());
  auto [orig, dir] = GizmoMath::computeRay(
      float(screenX), float(screenY), viewSize,
      m_camera.projMatrix(aspect), m_camera.viewMatrix());
  // Scene coordinates use Y as vertical, so the bed is the Y=0 plane and the
  // 2D bed coordinates are (X, Z). AXES-ROT: scene Z negates slic3r Y, so
  // the returned slic3r bed point is (hit.x, -hit.z). Reject parallel and
  // behind-camera hits.
  if (qFuzzyIsNull(dir.y()))
    return QPointF();
  const float t = -orig.y() / dir.y();
  if (t < 0.f)
    return QPointF();
  const QVector3D hit = orig + dir * t;
  return QPointF(double(hit.x()), double(-hit.z()));
}

// Phase 121 (PAINT-03/OV-05): track the mouse screen position + button state so
// renderBrushCursor can draw the sphere cursor at the brush location. buttonState
// drives the cursor color (0=hover black, 1=left blue, 2=right red). No-op when
// no paint gizmo is active (keeps the cursor hidden outside paint mode).
void RhiViewport::updateBrushCursorState(const QPointF &position, int buttonState)
{
  const bool isPaintGizmo =
      (m_gizmoMode == GizmoSupportPaint ||
       m_gizmoMode == GizmoSeamPaint ||
       m_gizmoMode == GizmoMmuSegmentation);
  if (!isPaintGizmo)
  {
    // Clear the cursor when not painting so it does not linger.
    if (m_brushButtonState != 0 || m_brushMouseScreenX != 0.f
        || m_brushMouseScreenY != 0.f)
    {
      m_brushButtonState = 0;
      m_brushMouseScreenX = 0.f;
      m_brushMouseScreenY = 0.f;
      update();
    }
    return;
  }
  m_brushMouseScreenX = float(position.x());
  m_brushMouseScreenY = float(position.y());
  m_brushButtonState = buttonState;
  update();
}
