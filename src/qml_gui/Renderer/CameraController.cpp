#include "CameraController.h"

#include <QMatrix3x3>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace
{
// Upstream ZoomUnit (Camera.cpp:23): one wheel notch scales zoom by
// 1/(1 - 1*ZoomUnit).
constexpr float kZoomUnit = 0.1f;
// Upstream max_zoom (Camera.hpp:165).
constexpr float kMaxZoom = 250.0f;
// Upstream min_zoom = 0.2 * calc_zoom_to_bounding_box_factor(scene_box)
// (Camera.hpp:166). The fit zoom sits at roughly radius-to-distance parity,
// so the distance mapping is: closest = radius / 250, farthest = 5x radius.
constexpr float kMinZoomFactor = 0.2f;

QQuaternion rotationFromAzElImpl(float azimuthDeg, float elevationDeg)
{
  // World yaw about the horizon normal, then camera-right pitch. The
  // composition reproduces the legacy analytic frame exactly:
  // eye direction = (cos(el)sin(az), sin(el), cos(el)cos(az)); the negative
  // pitch converts eye elevation into camera look-down pitch.
  return QQuaternion::fromAxisAndAngle(0.0f, 1.0f, 0.0f, azimuthDeg) *
         QQuaternion::fromAxisAndAngle(1.0f, 0.0f, 0.0f, -elevationDeg);
}
} // namespace

CameraController::CameraController()
{
  // Upstream set_default_orientation (Camera.cpp:650-660): zenit 45 with a
  // 45-degree horizontal component; the Qt6 default view is azimuth 45,
  // elevation 35 (established K1C framing preserved from v5.12).
  m_rotation = rotationFromAzElImpl(45.0f, 35.0f);
}

void CameraController::setSceneExtent(float width, float depth, float height,
                                       float minZ, float minX)
{
  m_sceneMinX = minX;
  m_sceneMaxX = minX + width;
  m_sceneMinY = 0.0f;
  m_sceneMaxY = std::max(100.0f, height);
  // AXES-ROT: the bed occupies scene Z in [minZ, minZ + depth] — minZ is
  // negative under the rotation mapping (slic3r minY, the front/origin
  // edge, sits at scene max Z on the viewer side).
  m_sceneMinZ = minZ;
  m_sceneMaxZ = minZ + depth;
  m_sceneRadius = 0.5f * std::sqrt(width * width + depth * depth + m_sceneMaxY * m_sceneMaxY);
}

QVector3D CameraController::clampTarget(const QVector3D &target) const
{
  // Upstream validate_target (Camera.cpp:662-674): clamp into the scene box
  // scaled 3x around its own center.
  const QVector3D center((m_sceneMinX + m_sceneMaxX) * 0.5f,
                         (m_sceneMinY + m_sceneMaxY) * 0.5f,
                         (m_sceneMinZ + m_sceneMaxZ) * 0.5f);
  QVector3D half((m_sceneMaxX - m_sceneMinX) * 1.5f,
                 (m_sceneMaxY - m_sceneMinY) * 1.5f,
                 (m_sceneMaxZ - m_sceneMinZ) * 1.5f);
  return QVector3D(qBound(center.x() - half.x(), target.x(), center.x() + half.x()),
                   qBound(center.y() - half.y(), target.y(), center.y() + half.y()),
                   qBound(center.z() - half.z(), target.z(), center.z() + half.z()));
}

QQuaternion CameraController::rotationFromAzEl(float azimuthDeg,
                                               float elevationDeg) const
{
  return rotationFromAzElImpl(azimuthDeg, elevationDeg);
}

void CameraController::setRotationAzEl(float azimuthDeg, float elevationDeg)
{
  clearCinematicFov();
  m_rotation = rotationFromAzElImpl(azimuthDeg, elevationDeg);
}

void CameraController::orbit(float dAzimuth, float dElevation)
{
  // Upstream rotate_on_sphere (Camera.cpp:373-392): zenit clamps to exactly
  // +-90 and the overshoot is trimmed from the applied pitch so the rotation
  // stops at the pole instead of bouncing.
  if (!m_freeCamera) {
    const float el = elevation();
    const float clampedEl = qBound(-90.0f, el + dElevation, 90.0f);
    dElevation = clampedEl - el;
  }
  // World-up yaw, then camera-right pitch. Post-multiplication acts on the
  // camera-LOCAL axes, so the pitch axis is the local X (the post-multiplied
  // rotation maps it onto the world right); the negative angle converts the
  // eye-elevation delta into a look pitch so dElevation > 0 raises the eye
  // (matching the legacy m_elevation += dEl).
  m_rotation = QQuaternion::fromAxisAndAngle(0.0f, 1.0f, 0.0f, dAzimuth) * m_rotation;
  m_rotation = m_rotation * QQuaternion::fromAxisAndAngle(1.0f, 0.0f, 0.0f, -dElevation);
  m_rotation.normalize();
}

void CameraController::orbitAround(float dAzimuth, float dElevation,
                                   const QVector3D &pivot, bool limitElevation)
{
  // Upstream rotate_on_sphere_with_target (Camera.cpp:351-370): the pivot
  // substitutes the orbit center; eye and target rotate rigidly about it.
  if (!m_freeCamera && limitElevation) {
    // Clamp in DEGREES against both the camera orientation elevation and the
    // pivot radial elevation so constrained orbit can never cross the +/-90
    // degree poles and flip upside down (upVector().y() < 0). Previously
    // qAsin() was left in radians while clamping against +/-90 degrees, which
    // disabled pole clamping completely during repeated orbits.
    const QVector3D radial = eye() - pivot;
    const float radialEl =
        radial.lengthSquared() > 1e-8f
            ? qRadiansToDegrees(qAsin(qBound(-1.0f, radial.normalized().y(), 1.0f)))
            : elevation();
    const float camEl = elevation();
    const float maxUp = std::min(90.0f - camEl, 90.0f - radialEl);
    const float maxDown = std::max(-90.0f - camEl, -90.0f - radialEl);
    dElevation = qBound(maxDown, dElevation, maxUp);
  }
  const QQuaternion worldYaw =
      QQuaternion::fromAxisAndAngle(0.0f, 1.0f, 0.0f, dAzimuth);
  const QQuaternion pitch =
      QQuaternion::fromAxisAndAngle(rightVector(), -dElevation);
  const QQuaternion delta = worldYaw * pitch;
  // Upstream rotate_on_sphere_with_target (Camera.cpp:425-443) leaves the
  // rotated target free, but its pivots are always scene-bounded bbox
  // centers. The Qt6 Ctrl pivot is a cursor pick that can land far outside
  // the scene at low elevation, and an unbounded sweep is the observed
  // camera fly-away, so the rotated target is validated like set_target
  // would (Camera.cpp validate_target, 3x scene box).
  m_target = clampTarget(pivot + delta.rotatedVector(m_target - pivot));
  m_rotation = (delta * m_rotation).normalized();
}

void CameraController::rotateLocalAroundTarget(float pitchAroundRightRad,
                                               float yawAroundUpRad)
{
  // Upstream rotate_local_around_target (Camera.cpp:409-420): one rotation
  // about the combined screen-drag axis expressed in camera-local space; no
  // limits, so the camera may roll freely.
  const QVector3D axis(pitchAroundRightRad, yawAroundUpRad, 0.0f);
  const float angle = axis.length();
  if (angle < 1e-8f)
    return;
  const QVector3D localAxis = m_rotation.conjugated().rotatedVector(axis / angle);
  m_rotation *= QQuaternion::fromAxisAndAngle(localAxis, qRadiansToDegrees(angle));
  m_rotation.normalize();
}

void CameraController::recoverFromFreeCamera()
{
  // Upstream Camera::recover_from_free_camera (Camera.hpp:154-158): when the
  // right vector left the horizon OR the camera is upside down (up.y < 0),
  // rebuild the orientation through look_at(eye, target, world up), keeping
  // eye/target/distance intact.
  if (qAbs(rightVector().y()) < 1e-6f && upVector().y() >= 0.0f)
    return;
  const QVector3D back = (eye() - target()).normalized();
  QVector3D right = QVector3D::crossProduct(QVector3D(0, 1, 0), back);
  if (right.lengthSquared() < 1e-8f)
    return;
  right.normalize();
  const QVector3D up = QVector3D::crossProduct(back, right);
  m_rotation = QQuaternion::fromAxes(right, up, back);
}

void CameraController::translateWorld(const QVector3D &displacement)
{
  // Upstream Camera::translate_world (Camera.hpp:135): the target moves and
  // the position follows; set_target validates against the scene box.
  m_target = clampTarget(m_target + displacement);
}

void CameraController::clampDistance()
{
  // Upstream set_zoom bounds (Camera.cpp:75-84) mapped to distance:
  // closest  = radius / max_zoom(250), floored at 2mm because the fixed
  //            perspective near plane sits at 1mm (upstream tightens the
  //            frustum per view instead).
  // farthest = radius / min_zoom(=0.2 * fit factor) ~= 5x radius.
  const float closest = std::max(2.0f, m_sceneRadius / kMaxZoom);
  const float farthest = m_sceneRadius / kMinZoomFactor;
  m_distance = qBound(closest, m_distance, farthest);
}

void CameraController::zoom(float delta)
{
  // Upstream update_zoom (Camera.cpp:83): delta clamped to +-4, zoom is
  // multiplicative (zoom /= 1 - delta*ZoomUnit); distance runs inverse to
  // zoom, so distance multiplies by the same factor.
  delta = qBound(-4.0f, delta, 4.0f);
  m_distance *= (1.0f - delta * kZoomUnit);
  clampDistance();
}

void CameraController::zoomByFactor(float factor)
{
  if (std::isfinite(factor) && factor > 0.f) {
    m_distance /= factor;
    clampDistance();
  }
}

bool CameraController::panByPixels(const QPointF &delta, const QSizeF &viewport,
                                   const QVector3D &anchor)
{
  if (viewport.isEmpty() || delta.isNull())
    return false;
  const auto projection = projMatrix(float(viewport.width() / viewport.height()));
  const double sx = projection(0, 0) * viewport.width();
  const double sy = projection(1, 1) * viewport.height();
  if (!(sx > 1.e-6 && sy > 1.e-6))
    return false;
  float depth = m_useOrtho ? 1.f : QVector3D::dotProduct(anchor - eye(), forwardVector());
  if (!m_useOrtho && (!std::isfinite(depth) || depth <= 1.e-6f))
    depth = m_distance;
  const QVector3D move = 2.f * depth * (float(delta.y() / sy) * upVector()
                                      - float(delta.x() / sx) * rightVector());
  if (!std::isfinite(move.lengthSquared()))
    return false;
  translateWorld(move);
  return true;
}

void CameraController::setOrientation(float azimuthDeg, float elevationDeg)
{
  // The quaternion orientation has no pole singularity, so +-90 is exact
  // (upstream clamps zenit to +-90 as well).
  setRotationAzEl(azimuthDeg, qBound(-90.0f, elevationDeg, 90.0f));
}

void CameraController::setCinematicPose(const QVector3D &eyeWorld,
                                        const QVector3D &targetWorld,
                                        float rollDeg, float fovDeg)
{
  const QVector3D delta = targetWorld - eyeWorld;
  const float dist = delta.length();
  if (dist < 1e-5f || !std::isfinite(dist))
    return;

  m_useOrtho = false;
  m_cinematicFovDeg = (fovDeg > 1.0f) ? qBound(20.0f, fovDeg, 85.0f) : 0.0f;

  const QVector3D forward = delta / dist;
  const QVector3D back = -forward;
  const QVector3D worldUp =
      (qAbs(QVector3D::dotProduct(forward, QVector3D(0.0f, 1.0f, 0.0f))) > 0.99f)
          ? QVector3D(0.0f, 0.0f, -1.0f)
          : QVector3D(0.0f, 1.0f, 0.0f);

  QVector3D right = QVector3D::crossProduct(forward, worldUp).normalized();
  if (right.lengthSquared() < 1e-8f)
    return;
  QVector3D up = QVector3D::crossProduct(right, forward).normalized();

  if (qAbs(rollDeg) > 1e-5f) {
    const QQuaternion rollQ = QQuaternion::fromAxisAndAngle(forward, rollDeg);
    right = rollQ.rotatedVector(right).normalized();
    up = QVector3D::crossProduct(right, forward).normalized();
  }

  QMatrix3x3 rotMat;
  rotMat(0, 0) = right.x();
  rotMat(0, 1) = up.x();
  rotMat(0, 2) = back.x();
  rotMat(1, 0) = right.y();
  rotMat(1, 1) = up.y();
  rotMat(1, 2) = back.y();
  rotMat(2, 0) = right.z();
  rotMat(2, 1) = up.z();
  rotMat(2, 2) = back.z();

  m_rotation = QQuaternion::fromRotationMatrix(rotMat).normalized();
  m_target = targetWorld;
  m_distance = dist;
}

void CameraController::clearCinematicFov()
{
  m_cinematicFovDeg = 0.0f;
}

void CameraController::fitView(float cx, float cy, float cz, float radius)
{
  clearCinematicFov();
  // Upstream Camera::zoom_to_box (Camera.cpp:348-356) only updates the zoom
  // (here: distance) and the target; the user's current orientation is kept.
  // A view that needs the isometric reset sets it explicitly first
  // (resetToDefault / viewIso / viewPlate in RhiViewport::selectView), then
  // fits — so a user-rotated camera survives requestFitView / "plate" fits.
  m_target = clampTarget(QVector3D(cx, cy, cz));
  // FOV=45°, tan(22.5°)≈0.4142; 加 20% 边距
  const float minDist = 50.f;
  const float safeRadius = std::max(0.1f, radius);
  m_distance = std::max(minDist, safeRadius / 0.4142f * 1.2f);
  clampDistance();
}

void CameraController::resetToDefault()
{
  clearCinematicFov();
  // AXES-ROT: the 220mm default bed center is scene (110, 0, -110) under the
  // rotation mapping (slic3r bed center Y=110 negates into Z).
  m_target    = QVector3D(110.f, 0.f, -110.f);
  m_distance  = 380.0f;
  setRotationAzEl(45.0f, 35.0f);
}

void CameraController::viewTop()
{
  // Upstream select_view "top" (Camera.cpp:94-95): straight down, exact.
  setRotationAzEl(0.0f, 90.0f);
}

void CameraController::viewFront()
{
  setRotationAzEl(0.0f, 0.0f);
}

void CameraController::viewRight()
{
  setRotationAzEl(90.0f, 0.0f);
}

void CameraController::viewIso()
{
  setRotationAzEl(45.0f, 35.0f);
}

void CameraController::viewPlate()
{
  // Upstream Camera.cpp:102-106 uses topfront for the plate/default view.
  // In the Qt scene frame the bed is XZ and Y is up, so the eye is at
  // azimuth 0 with a 45-degree elevation above the bed.
  setRotationAzEl(0.0f, 45.0f);
}

void CameraController::viewPlateOver(const QVector3D &center)
{
  // Upstream select_plate_view: look_at(position above the plate center at
  // the current distance) then select_view("topfront") -- i.e. the target
  // moves to the plate center and the distance is kept (Camera::look_at
  // writes m_target and derives m_distance from |position - target|, which
  // equals the incoming distance). The Qt mapping re-targets (validated like
  // every other target mutation) and re-applies the topfront orientation.
  m_target = clampTarget(center);
  viewPlate();
}

// Phase 237 (VIEW-01): remaining Camera::select_view directions (upstream
// Camera.cpp:94-101). Qt6 Y-up mapping: bottom = -Y, rear = -Z, left = -X.
void CameraController::viewBottom()
{
  // Upstream select_view "bottom" (Camera.cpp:96-97): straight up from below
  // the bed, exact.
  setRotationAzEl(0.0f, -90.0f);
}

void CameraController::viewRear()
{
  setRotationAzEl(180.0f, 0.0f);
}

void CameraController::viewLeft()
{
  setRotationAzEl(-90.0f, 0.0f);
}

QVector3D CameraController::eye() const
{
  return m_target - forwardVector() * m_distance;
}

QVector3D CameraController::target() const   { return m_target; }
float     CameraController::distance() const { return m_distance; }

QVector3D CameraController::viewFrontPoint() const
{
  // Upstream tight-frustum near plane: the scene bbox front along the view
  // axis (Camera.cpp:505-527), floored like FrustrumMinNearZ.
  const float nearDist = std::max(2.0f, m_distance - m_sceneRadius);
  return eye() + forwardVector() * nearDist;
}

QVector3D CameraController::bedCenter() const
{
  // Scene box footprint center on the bed plane (GL world, Y-up).
  return QVector3D((m_sceneMinX + m_sceneMaxX) * 0.5f, 0.0f,
                   (m_sceneMinZ + m_sceneMaxZ) * 0.5f);
}

QVector3D CameraController::rightVector() const
{
  return m_rotation.rotatedVector(QVector3D(1, 0, 0));
}

QVector3D CameraController::upVector() const
{
  return m_rotation.rotatedVector(QVector3D(0, 1, 0));
}

QVector3D CameraController::forwardVector() const
{
  return m_rotation.rotatedVector(QVector3D(0, 0, -1));
}

float CameraController::azimuth() const
{
  // Target->eye direction (upstream zenit/azimuth convention: azimuth is the
  // horizontal angle of the eye direction measured from +Z toward +X).
  const QVector3D dir = -forwardVector();
  return qRadiansToDegrees(std::atan2(dir.x(), dir.z()));
}

float CameraController::elevation() const
{
  const QVector3D dir = -forwardVector();
  const float len = dir.length();
  if (len < 1e-8f)
    return 0.0f;
  return qRadiansToDegrees(qAsin(qBound(-1.0f, dir.y() / len, 1.0f)));
}

QMatrix4x4 CameraController::viewMatrix() const
{
  // Rotation-first view: world->camera is the conjugate rotation followed by
  // the eye translation. Equivalent to the legacy lookAt for every
  // non-degenerate orientation, and well-defined at the poles.
  QMatrix4x4 mat;
  mat.rotate(m_rotation.conjugated());
  mat.translate(-eye());
  return mat;
}

bool CameraController::groundPointOnPlane(const QMatrix4x4 &viewProj,
                                          const QSizeF &viewport,
                                          const QPointF &screen,
                                          QVector3D *outWorld)
{
  if (viewport.width() < 1.0 || viewport.height() < 1.0)
    return false;
  const float ndcX = float(2.0 * screen.x() / viewport.width() - 1.0);
  const float ndcY = float(1.0 - 2.0 * screen.y() / viewport.height());
  const QMatrix4x4 inverse = viewProj.inverted();
  const QVector4D nearPoint = inverse * QVector4D(ndcX, ndcY, -1.0f, 1.0f);
  const QVector4D farPoint = inverse * QVector4D(ndcX, ndcY, 1.0f, 1.0f);
  if (qFuzzyIsNull(nearPoint.w()) || qFuzzyIsNull(farPoint.w()))
    return false;
  // toVector3DAffine() already divides by w.
  const QVector3D p0 = nearPoint.toVector3DAffine();
  const QVector3D dir =
      farPoint.toVector3DAffine() - p0;
  if (qFuzzyIsNull(dir.y()))
    return false;
  const float t = -p0.y() / dir.y();
  if (!std::isfinite(t))
    return false;
  *outWorld = p0 + dir * t;
  return true;
}

bool CameraController::viewPlanePoint(const QMatrix4x4 &viewProj,
                                      const QSizeF &viewport,
                                      const QPointF &screen,
                                      const QVector3D &referencePoint,
                                      QVector3D *outWorld)
{
  if (viewport.width() < 1.0 || viewport.height() < 1.0)
    return false;
  // The NDC depth of the reference point defines the view-parallel plane.
  const QVector4D refClip = viewProj * QVector4D(referencePoint, 1.0f);
  if (qFuzzyIsNull(refClip.w()))
    return false;
  const float depth = refClip.z() / refClip.w();
  if (!std::isfinite(depth))
    return false;
  bool invertible = false;
  const QMatrix4x4 inverse = viewProj.inverted(&invertible);
  if (!invertible)
    return false;
  const float ndcX = float(2.0 * screen.x() / viewport.width() - 1.0);
  const float ndcY = float(1.0 - 2.0 * screen.y() / viewport.height());
  const QVector4D point = inverse * QVector4D(ndcX, ndcY, depth, 1.0f);
  if (qFuzzyIsNull(point.w()))
    return false;
  *outWorld = point.toVector3DAffine();
  return std::isfinite(outWorld->x()) && std::isfinite(outWorld->y())
      && std::isfinite(outWorld->z());
}

void CameraController::computeNearFar(float &outNear, float &outFar) const
{
  const QVector3D camEye = eye();
  const QVector3D fwd = forwardVector();

  // Start from a bounding sphere around the current target so panned targets
  // and unit-test scenes outside the default bed box are never clipped.
  const float targetRadius = std::max(50.0f, m_sceneRadius);
  float minZ = m_distance - targetRadius;
  float maxZ = m_distance + targetRadius;

  // Expand to encompass all 8 corners of the active scene bounding box
  // (upstream Camera::calc_tight_frustrum_zs_around).
  const float xs[2] = {m_sceneMinX, m_sceneMaxX};
  const float ys[2] = {m_sceneMinY, m_sceneMaxY};
  const float zs[2] = {m_sceneMinZ, m_sceneMaxZ};
  for (int ix = 0; ix < 2; ++ix) {
    for (int iy = 0; iy < 2; ++iy) {
      for (int iz = 0; iz < 2; ++iz) {
        const QVector3D corner(xs[ix], ys[iy], zs[iz]);
        const float projZ = QVector3D::dotProduct(corner - camEye, fwd);
        minZ = std::min(minZ, projZ);
        maxZ = std::max(maxZ, projZ);
      }
    }
  }

  const float span = std::max(20.0f, maxZ - minZ);
  const float margin = std::max(10.0f, span * 0.1f);
  outFar = std::max(50.0f, maxZ + margin);

  if (m_useOrtho) {
    outNear = std::min(outFar - 10.0f, minZ - margin);
    return;
  }

  // Keep far/near ratio well within 24-bit depth buffer precision while
  // letting close-up inspection tighten near down to 0.5 mm.
  const float minSafeNear = std::max(0.5f, outFar * 1e-4f);
  outNear = std::max(minSafeNear, minZ - margin);
  if (outNear >= outFar * 0.9f)
    outNear = std::max(0.5f, outFar * 0.01f);
}

QPointF CameraController::projectionCenter(const QSizeF &viewport) const
{
  const auto center = m_projectionFrame.isValid() ? m_projectionFrame.center() : QPointF(.5, .5);
  return {center.x() * viewport.width(), center.y() * viewport.height()};
}

QMatrix4x4 CameraController::projMatrix(float aspect) const
{
  const auto projection = fullProjection(aspect);
  if (!m_projectionFrame.isValid() || !(aspect > 0.f))
    return projection;

  // Keep the entire render target. The fitted sphere spans the shorter
  // available axis, with the same pixels/mm on both axes. Applying the
  // offset in homogeneous clip space also keeps depth and ray picks aligned.
  const auto center = m_projectionFrame.center();
  const auto scale = float(std::min(m_projectionFrame.width() * aspect, m_projectionFrame.height()));
  QMatrix4x4 frame;
  frame.translate(float(2. * center.x() - 1.), float(1. - 2. * center.y()), 0.f);
  frame.scale(scale, scale, 1.f);
  return frame * projection;
}

QMatrix4x4 CameraController::fullProjection(float aspect) const
{
  QMatrix4x4 mat;
  float nearZ = 1.0f;
  float farZ = 10000.0f;
  computeNearFar(nearZ, farZ);
  // Phase 237 (VIEW-01): orthographic branch for the upstream View-menu
  // "Use Orthogonal View" toggle (upstream Camera EType::Ortho,
  // MainFrame.cpp:2611-2616). The ortho half-height matches the perspective
  // frustum half-height at the target distance (distance * tan(fov/2)) so the
  // toggle preserves the apparent scene size.
  if (m_useOrtho)
  {
    const float halfH = m_distance * 0.4142f; // tan(45 deg / 2)
    const float clampedAspect = std::max(0.01f, aspect);
    mat.ortho(-halfH * clampedAspect, halfH * clampedAspect,
              -halfH, halfH, nearZ, farZ);
    return mat;
  }
  const float fov = (m_cinematicFovDeg > 1.0f)
                        ? qBound(20.0f, m_cinematicFovDeg, 85.0f)
                        : 45.0f;
  mat.perspective(fov, std::max(0.01f, aspect), nearZ, farZ);
  return mat;
}
