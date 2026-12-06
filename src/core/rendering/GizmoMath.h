#pragma once

#include <QMatrix4x4>
#include <QQuaternion>
#include <QSize>
#include <QVector3D>
#include <QVector4D>
#include <utility>

// GizmoMath - pure-math gizmo pick/drag functions, extracted from
// GLViewportRenderer (Phase 65, GMATH-01/02/03). Zero render dependencies
// (no GL / RHI / QtOpenGL includes) so the same math is reusable from the
// RHI path without dragging in OpenGL.
//
// Every function is fully parameterized: callers pass viewport size, camera
// matrices, gizmo center, etc. explicitly. There is no member state.
//
// Parameter-order convention:
//   (screen coords, viewport, camera matrices, gizmo state, ...rest)
// i.e. computeRay(sx, sy, viewSize, projMatrix, viewMatrix)
//      pickMoveAxis(sx, sy, viewSize, projMatrix, viewMatrix,
//                   gizmoCenter, cameraEye, hasSelection)
//      rayToAxisT(orig, dir, axisDir, gizmoCenter)
//      computeRotateAngle(sx, sy, axis, viewSize, projMatrix, viewMatrix,
//                         gizmoCenter, rotateStartAngle)
//
// Scope (Phase 65): the seven gizmo pick/drag functions only. Object picking
// lives in ObjectPicking (Phase 72) so RHI can use the same source-truth ray.
class GizmoMath
{
public:
  // Screen-space (sx, sy in widget pixels, origin top-left) -> world-space
  // ray (origin on near plane, normalized direction).
  // Returns {{0,0,0}, {1,0,0}} when viewSize is degenerate (w<=0 || h<=0).
  static std::pair<QVector3D, QVector3D> computeRay(
      float sx, float sy, const QSize &viewSize,
      const QMatrix4x4 &projMatrix, const QMatrix4x4 &viewMatrix);

  // World point where the screen ray crosses the Y=0 plane.
  // Returns {0,0,0} if the ray is parallel to the Y=0 plane
  // (abs(dir.y()) < 1e-6f).
  static QVector3D rayXZIntersect(
      float sx, float sy, const QSize &viewSize,
      const QMatrix4x4 &projMatrix, const QMatrix4x4 &viewMatrix);

  // Closest parametric t along axisDir (line through gizmoCenter) for the
  // screen ray (orig, dir). Used by move + scale drag.
  // Returns e (=dot(axisDir, orig-gizmoCenter)) when the ray and axis are
  // parallel (denom < 1e-8f).
  static float rayToAxisT(
      const QVector3D &orig, const QVector3D &dir,
      const QVector3D &axisDir, const QVector3D &gizmoCenter);

  // Which move-arrow axis (1=X, 2=Y, 3=Z, 0=none) the cursor hits.
  // X3: exact grabber-body picking - the ray is intersected against the same
  // cone triangles the renderer draws at the arrow tips (no proximity
  // threshold), closest hit along the ray wins; hasSelection=false forces
  // return 0 (mirrors the m_meshBatches.empty() early-return guard in the GL
  // original). Upstream mechanism: every grabber body is a SceneRaycaster
  // EType::Gizmo raycaster over its rendered mesh and hover resolves to the
  // closest hit (GLGizmoBase.cpp Grabber::render -> add_raycaster_for_picking;
  // GLGizmoMove.cpp cone grabbers at the arrow tips).
  // Convert slic3r-frame Euler XYZ degrees into GL-scene orientation quaternion.
  static QQuaternion slic3rEulerToGlQuaternion(const QVector3D &slic3rEulerDeg);

  static int pickMoveAxis(
      float sx, float sy, const QSize &viewSize,
      const QMatrix4x4 &projMatrix, const QMatrix4x4 &viewMatrix,
      const QVector3D &gizmoCenter, const QVector3D &cameraEye,
      bool hasSelection, const QQuaternion &orientation = QQuaternion());

  // Which rotate-ring axis (1=X, 2=Y, 3=Z, 0=none) the cursor hits.
  // X3: exact ray vs the drawn torus ring bodies (closest hit wins, no
  // threshold - see pickMoveAxis for the upstream mechanism reference).
  static int pickRotateAxis(
      float sx, float sy, const QSize &viewSize,
      const QMatrix4x4 &projMatrix, const QMatrix4x4 &viewMatrix,
      const QVector3D &gizmoCenter, const QVector3D &cameraEye,
      bool hasSelection, const QQuaternion &orientation = QQuaternion());

  // Which scale box-handle axis (1=X, 2=Y, 3=Z, 0=none) the cursor hits.
  // X3: exact ray vs the drawn box grabber at the end of each shaft (no
  // threshold - see pickMoveAxis for the upstream mechanism reference).
  // (The GL original returns 1/2/3 only; uniform (4) is reserved for a
  // future center handle and not exercised by the current drag loop.)
  static int pickScaleAxis(
      float sx, float sy, const QSize &viewSize,
      const QMatrix4x4 &projMatrix, const QMatrix4x4 &viewMatrix,
      const QVector3D &gizmoCenter, const QVector3D &cameraEye,
      bool hasSelection, const QQuaternion &orientation = QQuaternion());

  // Angle (radians) of the cursor projected onto the rotation plane
  // perpendicular to `axis` (1=X, 2=Y, 3=Z), measured from a reference axis
  // on that plane around gizmoCenter. Returns rotateStartAngle when the ray
  // is parallel to the rotation plane (abs(denom) < 1e-6f).
  static float computeRotateAngle(
      float sx, float sy, int axis, const QSize &viewSize,
      const QMatrix4x4 &projMatrix, const QMatrix4x4 &viewMatrix,
      const QVector3D &gizmoCenter, float rotateStartAngle,
      const QQuaternion &orientation = QQuaternion());

  // RG-R4-01: which rotate-snap band the cursor sits in, mirroring upstream
  // GLGizmoRotate::on_drag (GLGizmoRotate.cpp:110-133): the cursor's world
  // distance from the gizmo center selects the band -- inner ring
  // [R/3, 2R/3] snaps coarse (45 deg steps, SnapRegionsCount = 8), the outer
  // tooth [R, R + tooth] snaps fine (5 deg steps, ScaleStepsCount = 72), and
  // everything else (ring body included) stays free. R = the drawn ring
  // radius: kRotateMajorR * gizmoWorldScale(center, eye).
  // Returns 0 = free, 1 = coarse, 2 = fine.
  static int rotateSnapBand(
      float sx, float sy, int axis, const QSize &viewSize,
      const QMatrix4x4 &projMatrix, const QMatrix4x4 &viewMatrix,
      const QVector3D &gizmoCenter, const QVector3D &cameraEye,
      const QQuaternion &orientation = QQuaternion());

  // S4 (audit 2026-10-10 ch.4): the single source of the gizmo world scale
  //   max(distance(gizmoCenter, cameraEye) * 0.15, 5.0)
  // The gizmo shader maps gizmo-local units to world as
  //   world_pos = position * gizmoScale + gizmoCenter
  // (shaders/rhi_gizmo.vert:29), so pick (pickMoveAxis/pickRotateAxis/
  // pickScaleAxis test the drawn bodies) and render (RhiViewportRenderer's
  // selection-center sphere + uniform block) must resolve the SAME value --
  // previously the formula lived as inline copies on both sides of that
  // implicit contract.
  static float gizmoWorldScale(const QVector3D &gizmoCenter,
                               const QVector3D &cameraEye);

private:
  GizmoMath() = delete; // static-only utility
};
