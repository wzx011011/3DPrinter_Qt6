// P14 (CAM-PARITY): regression lock for the upstream camera behavior
// migration (Slic3r::GUI::Camera). Each test cites the upstream function it
// pins, and the default-orientation test pins the legacy analytic frame so
// the quaternion rewrite introduces no visual shift.
#include <QtTest/QtTest>
#include <QLineF>
#include <QMatrix4x4>
#include <QQuaternion>
#include <QVector3D>
#include <QtMath>
#include <algorithm>

#include "qml_gui/Renderer/CameraController.h"

namespace
{
constexpr float kPi = 3.14159265358979f;

// The pre-rewrite analytic frame (azimuth/elevation + fixed-up lookAt). The
// quaternion camera must reproduce it outside the poles.
QMatrix4x4 legacyViewMatrix(float azimuthDeg, float elevationDeg, float distance,
                            const QVector3D &target)
{
  const float az = qDegreesToRadians(azimuthDeg);
  const float el = qDegreesToRadians(elevationDeg);
  const QVector3D dir(qCos(el) * qSin(az), qSin(el), qCos(el) * qCos(az));
  QMatrix4x4 mat;
  mat.lookAt(target + dir * distance, target, QVector3D(0, 1, 0));
  return mat;
}

bool matNear(const QMatrix4x4 &a, const QMatrix4x4 &b, float eps)
{
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      if (std::abs(a(r, c) - b(r, c)) > eps)
        return false;
  return true;
}
} // namespace

class CameraParityTests : public QObject
{
  Q_OBJECT

private slots:
  void defaultOrientationMatchesLegacyAnalytic();
  void constrainedOrbitClampsAtExactlyPlus90();
  void constrainedOrbitRecoversFromPole();
  void constrainedOrbitKeepsHorizonLevel();
  void freeTrackballIsUnboundedAndRolls();
  void recoverFromFreeCameraRestoresHorizon();
  void orbitAroundPivotPreservesPivotDistance();
  void zoomIsMultiplicativePerNotch();
  void zoomBoundsFollowSceneBox();
  void translateWorldClampsTargetTo3xSceneBox();
  void plateViewMatchesUpstreamTopFront();
  // 5.2 batch C (D6): the Ctrl+7 ViewPlate preset keeps the camera distance
  // and re-aims at the given plate center with the topfront orientation.
  void viewPlateOverKeepsDistanceAndReAims();
  void fitViewPreservesOrientation();
  void asymmetricProjectionFitsPicksAndPansWithoutShiftingThumbnails();
  void groundPointOnPlaneRoundTrip();
  void viewPlanePointRoundTrip();
  void viewPlanePointIsViewParallel();
  void viewPlanePointStaysSceneBoundedAtLowElevation();
  void orbitAroundFarPivotKeepsTargetInScene();
  void zoomToMouseCompositionStaysBounded();
  // P2 (mouse-navigation upstream alignment, 开发计划 §6 P2):
  void rightDragPanAdvancesPerFrameNotPressAnchored();
  void bedDragDeltasSlideOnBedPlaneAndCompose();
  void orbitPivotFallsBackToPlateScopeCenter();
  void orbitAroundClampsElevationInDegreesAndNeverFlipsUpsideDown();
  void recoverFromFreeCameraRestoresUpsideDownCamera();
  void tightFrustumNearFarAdaptsToZoomAndSceneExtent();
  void multiPlateSceneExtentKeepsFarCornersInsideNearFar();
};

void CameraParityTests::defaultOrientationMatchesLegacyAnalytic()
{
  // The analytic default (azimuth 45, elevation 35, distance 380) must
  // survive the quaternion rewrite unchanged so no view shifts on upgrade.
  // AXES-ROT: the default target moved to the bed center in scene coords
  // (110, 0, -110) — the 220mm slic3r bed center Y negates into Z.
  CameraController cam;
  QVERIFY(matNear(cam.viewMatrix(),
                  legacyViewMatrix(45.0f, 35.0f, 380.0f,
                                   QVector3D(110, 0, -110)),
                  1e-3f));
  // And an arbitrary mid-range orientation.
  cam.setOrientation(213.0f, -57.0f);
  QVERIFY(matNear(cam.viewMatrix(),
                  legacyViewMatrix(213.0f, -57.0f, cam.distance(),
                                   cam.target()),
                  1e-3f));
}

void CameraParityTests::constrainedOrbitClampsAtExactlyPlus90()
{
  // Upstream rotate_on_sphere clamp (Camera.cpp:376-385): zenit stops at
  // exactly 90 degrees -- straight top-down is reachable.
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, 0.0f);
  cam.orbit(0.0f, 1000.0f);
  QCOMPARE(cam.elevation(), 90.0f);
  // Camera straight above the target looking straight down.
  const QVector3D radial = cam.eye() - cam.target();
  QVERIFY(qAbs(radial.x()) < 1e-3f);
  QVERIFY(qAbs(radial.z()) < 1e-3f);
  QVERIFY(radial.y() > 0.0f);
  QVERIFY(matNear(cam.viewMatrix(), cam.viewMatrix(), 0.0f));
  // Further upward orbit keeps the exact pole without flipping.
  cam.orbit(30.0f, 50.0f);
  QCOMPARE(cam.elevation(), 90.0f);
  // Upstream delta adjustment (Camera.cpp:378): the applied pitch is
  // trimmed so a downward stroke pulls back the full amount.
  cam.orbit(0.0f, -30.0f);
  QVERIFY(qAbs(cam.elevation() - 60.0f) < 1e-3f);
}

void CameraParityTests::constrainedOrbitRecoversFromPole()
{
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, 0.0f);
  cam.orbit(0.0f, -1000.0f);
  QCOMPARE(cam.elevation(), -90.0f);
  // The azimuth bookkeeping keeps composing through the pole
  // (legacy m_azimuth += dAzimuth): 45 + 45 = 90.
  cam.orbit(45.0f, 45.0f);
  QVERIFY(qAbs(cam.elevation() - -45.0f) < 1e-3f);
  QVERIFY(qAbs(cam.azimuth() - 90.0f) < 1e-3f);
}

void CameraParityTests::constrainedOrbitKeepsHorizonLevel()
{
  // Constrained orbit must keep the right vector parallel to the horizon
  // (upstream constrained camera never rolls).
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, 0.0f);
  for (int i = 0; i < 200; ++i) {
    cam.orbit(7.0f, 1.3f);
    QVERIFY(std::abs(cam.rightVector().y()) < 1e-3f);
  }
}

void CameraParityTests::freeTrackballIsUnboundedAndRolls()
{
  // Upstream rotate_local_around_target (Camera.cpp:409-420): no limits,
  // roll is allowed, distance stays fixed.
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, 0.0f);
  const float distance0 = cam.distance();
  bool rolled = false;
  for (int i = 0; i < 400; ++i) {
    cam.rotateLocalAroundTarget(0.05f, 0.03f);
    QCOMPARE(cam.distance(), distance0);
    if (std::abs(cam.rightVector().y()) > 0.2f)
      rolled = true;
  }
  QVERIFY(rolled);
  // Elevation derived from the rolled orientation saturates but the
  // orientation itself stays a normalized rotation (eye stays on the sphere).
  const QVector3D radial = cam.eye() - cam.target();
  QVERIFY(qAbs(radial.length() - distance0) < 1e-2f);
}

void CameraParityTests::recoverFromFreeCameraRestoresHorizon()
{
  // Upstream recover_from_free_camera (Camera.hpp:154-158): right vector
  // back on the horizon, eye/target/distance untouched.
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, 0.0f);
  for (int i = 0; i < 120; ++i)
    cam.rotateLocalAroundTarget(0.06f, 0.04f);
  QVERIFY(std::abs(cam.rightVector().y()) > 1e-4f);
  const QVector3D eye0 = cam.eye();
  cam.recoverFromFreeCamera();
  QVERIFY(std::abs(cam.rightVector().y()) < 1e-4f);
  QVERIFY((cam.eye() - eye0).length() < 1e-3f);
}

void CameraParityTests::orbitAroundPivotPreservesPivotDistance()
{
  // Upstream rotate_on_sphere_with_target (Camera.cpp:351-370): eye and
  // target rotate rigidly about the pivot; pivot distances are preserved.
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, 0.0f);
  const QVector3D pivot(130.0f, 12.0f, 90.0f);
  const float eyePivot0 = (cam.eye() - pivot).length();
  const float targetPivot0 = (cam.target() - pivot).length();
  for (int i = 0; i < 50; ++i)
    cam.orbitAround(3.0f, 0.7f, pivot);
  QVERIFY(std::abs((cam.eye() - pivot).length() - eyePivot0) < 1e-2f);
  QVERIFY(std::abs((cam.target() - pivot).length() - targetPivot0) < 1e-2f);
  // Zenit of the radial still clamps to +-90 (upstream apply_limits).
  cam.orbitAround(0.0f, 500.0f, pivot);
  const float el = qRadiansToDegrees(
      qAsin(qBound(-1.0f, (cam.eye() - pivot).normalized().y(), 1.0f)));
  QVERIFY(el <= 90.0f + 1e-3f);
}

void CameraParityTests::zoomIsMultiplicativePerNotch()
{
  // Upstream update_zoom (Camera.cpp:83): one notch (delta=1) scales zoom by
  // 1/(1-0.1); distance runs inverse, so distance multiplies by (1-0.1).
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, 0.0f);
  const float d0 = cam.distance();
  cam.zoom(1.0f);
  QVERIFY(std::abs(cam.distance() - d0 * 0.9f) < 1e-2f);
  // Delta clamps to +-4 (Camera.cpp:83).
  cam.zoom(50.0f);
  QVERIFY(std::abs(cam.distance() - d0 * 0.9f * (1.0f - 4.0f * 0.1f)) < 1e-2f);
}

void CameraParityTests::zoomBoundsFollowSceneBox()
{
  // Upstream set_zoom bounds (Camera.cpp:75-84): closest = radius/250
  // (floored at the 2mm near-plane margin documented in clampDistance),
  // farthest = radius / (0.2 * fit) ~= 5x radius for the mapped scene box.
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, 0.0f);
  for (int i = 0; i < 500; ++i)
    cam.zoom(1.0f);
  const float radius = 0.5f * std::sqrt(220.0f * 220.0f + 220.0f * 220.0f
                                        + 120.0f * 120.0f);
  QVERIFY(cam.distance() <= std::max(2.0f, radius / 250.0f) + 1e-2f);
  for (int i = 0; i < 5000; ++i)
    cam.zoom(-1.0f);
  QVERIFY(cam.distance() <= radius / 0.2f + 1e-2f);
  QVERIFY(cam.distance() >= std::max(2.0f, radius / 250.0f) - 1e-2f);
}

void CameraParityTests::translateWorldClampsTargetTo3xSceneBox()
{
  // Upstream validate_target (Camera.cpp:662-674): target clamped into the
  // scene box enlarged 3x around its center.
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, 0.0f);
  cam.translateWorld(QVector3D(10000.0f, -5000.0f, 10000.0f));
  const QVector3D t = cam.target();
  // 3x box: center (110,60,110), half extents (330,180,330).
  QVERIFY(t.x() <= 110.0f + 330.0f + 1e-3f);
  QVERIFY(t.x() >= 110.0f - 330.0f - 1e-3f);
  QVERIFY(t.y() >= 60.0f - 180.0f - 1e-3f);
  QVERIFY(t.z() <= 110.0f + 330.0f + 1e-3f);
  QCOMPARE(t.y(), 60.0f - 180.0f);
}

void CameraParityTests::plateViewMatchesUpstreamTopFront()
{
  // Upstream Camera::select_view("plate") (Camera.cpp:102-106) is the
  // top-front oblique view, distinct from the isometric default. The Qt
  // scene frame maps the upstream vertical axis to Y and bed depth to Z.
  CameraController cam;
  const QVector3D target = cam.target();
  cam.viewPlate();
  const QVector3D eyeDirection = (cam.eye() - target).normalized();
  QVERIFY(std::abs(eyeDirection.x()) < 1e-3f);
  QVERIFY(std::abs(eyeDirection.y() - std::sqrt(0.5f)) < 1e-3f);
  QVERIFY(std::abs(eyeDirection.z() - std::sqrt(0.5f)) < 1e-3f);
  QVERIFY(std::abs(cam.elevation() - 45.0f) < 1e-3f);
}

void CameraParityTests::viewPlateOverKeepsDistanceAndReAims()
{
  // Upstream Ctrl+7 ViewPlate: PartPlateList::select_plate_view keeps the
  // camera distance through Camera::look_at and re-aims at the current
  // plate center, then select_view("topfront") applies the oblique
  // orientation (PartPlate.cpp:8058-8066 + Camera.cpp:109-113). The window
  // shell routes Ctrl+7 here through RhiViewport::selectView("plate");
  // ViewDefault (Ctrl+0) is the FITTED variant (zoom_to_bed).
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, 0.0f);
  cam.viewPlate();
  cam.fitView(110.0f, 0.0f, -110.0f, 110.0f); // the Ctrl+0 default fit
  const float fittedDistance = cam.distance();
  cam.zoom(2.0); // the user zooms in before asking for the plate view
  const float zoomedDistance = cam.distance();
  QVERIFY2(zoomedDistance < fittedDistance,
           "precondition: the zoom must have moved the camera closer");
  cam.viewPlateOver(QVector3D(110.0f, 0.0f, -100.0f));
  // The zoom is KEPT -- ViewPlate never refits (that is ViewDefault).
  QCOMPARE(cam.distance(), zoomedDistance);
  // The oblique topfront orientation (azimuth 0, elevation 45).
  QVERIFY(qAbs(cam.azimuth()) < 1e-3f);
  QVERIFY(qAbs(cam.elevation() - 45.0f) < 1e-3f);
  // The target re-aimed at the requested plate center (scene frame).
  const QVector3D target = cam.target();
  QVERIFY(qAbs(target.x() - 110.0f) < 1e-3f);
  QVERIFY(qAbs(target.y()) < 1e-3f);
  QVERIFY(qAbs(target.z() + 100.0f) < 1e-3f);
}

void CameraParityTests::fitViewPreservesOrientation()
{
  // Q7: upstream Camera::zoom_to_box (Camera.cpp:348-356) updates only the
  // zoom and the target — a fit after the user rotated the view must not
  // snap the camera back to the isometric default. The isometric reset lives
  // in resetToDefault()/the explicit view presets.
  CameraController cam;
  cam.orbit(30.0f, -20.0f); // user rotates away from the 45/35 default
  const float azBefore = cam.azimuth();
  const float elBefore = cam.elevation();
  cam.fitView(120.0f, 5.0f, -120.0f, 90.0f);
  QVERIFY(std::abs(cam.azimuth() - azBefore) < 1e-4f);
  QVERIFY(std::abs(cam.elevation() - elBefore) < 1e-4f);
  // The fit still moved the frame onto the box: target centers it and the
  // distance re-fits (upstream zoom_to_box set_target + m_zoom).
  QVERIFY(std::abs(cam.target().x() - 120.0f) < 1e-4f);
  QVERIFY(std::abs(cam.target().z() + 120.0f) < 1e-4f);
  QVERIFY(cam.distance() > 0.0f);

  // The explicit view paths still land isometric when the caller asks for it
  // (RhiViewport::selectView("plate") sets the orientation first, then fits).
  cam.viewIso();
  cam.fitView(0.0f, 0.0f, 0.0f, 40.0f);
  QVERIFY(std::abs(cam.azimuth() - 45.0f) < 1e-3f);
  QVERIFY(std::abs(cam.elevation() - 35.0f) < 1e-3f);

  // resetToDefault() remains the isometric reset path.
  cam.orbit(80.0f, 60.0f);
  cam.resetToDefault();
  QVERIFY(std::abs(cam.azimuth() - 45.0f) < 1e-3f);
  QVERIFY(std::abs(cam.elevation() - 35.0f) < 1e-3f);
}

void CameraParityTests::groundPointOnPlaneRoundTrip()
{
  // The pan/zoom-to-mouse pick (upstream _mouse_to_3d with z=0): a known
  // ground point, projected to the screen and picked back, must round-trip.
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, 0.0f);
  const QSizeF viewport(800.0, 600.0);
  const QMatrix4x4 viewProj =
      cam.projMatrix(float(viewport.width() / viewport.height()))
      * cam.viewMatrix();
  const QVector3D ground(150.0f, 0.0f, 60.0f);
  const QVector4D clip = viewProj * QVector4D(ground, 1.0f);
  if (clip.w() <= 0.0f)
    QSKIP("point behind camera for the default view");
  const QPointF screen(float((clip.x() / clip.w() + 1.0) * 0.5 * viewport.width()),
                       float((1.0 - clip.y() / clip.w()) * 0.5 * viewport.height()));
  QVector3D picked;
  QVERIFY(CameraController::groundPointOnPlane(viewProj, viewport, screen,
                                               &picked));
  QVERIFY((picked - ground).length() < 1e-2f);
  // A level camera (eye on the bed plane, elevation 0) shoots rays parallel
  // to the plane: no pick.
  CameraController levelCam;
  levelCam.setOrientation(0.0f, 0.0f);
  QVERIFY(levelCam.target().y() == 0.0f);
  QVERIFY(std::abs(levelCam.eye().y()) < 1e-3f);
  const QMatrix4x4 levelViewProj =
      levelCam.projMatrix(float(viewport.width() / viewport.height()))
      * levelCam.viewMatrix();
  QVector3D ignored;
  QCOMPARE(CameraController::groundPointOnPlane(levelViewProj, viewport,
                                                QPointF(400, 300), &ignored),
           false);
}

void CameraParityTests::viewPlanePointRoundTrip()
{
  // The pan/zoom-to-mouse pick (upstream _mouse_to_3d with z=0): a known
  // point, projected to the screen and picked back at the reference depth,
  // must round-trip exactly.
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, 0.0f);
  cam.setOrientation(200.0f, -30.0f);
  const QSizeF viewport(800.0, 600.0);
  const QMatrix4x4 viewProj =
      cam.projMatrix(float(viewport.width() / viewport.height()))
      * cam.viewMatrix();
  const QVector3D reference(150.0f, 40.0f, 80.0f);
  const QVector4D clip = viewProj * QVector4D(reference, 1.0f);
  QVERIFY(clip.w() > 0.0f);
  const QPointF screen(float((clip.x() / clip.w() + 1.0) * 0.5 * viewport.width()),
                       float((1.0 - clip.y() / clip.w()) * 0.5 * viewport.height()));
  QVector3D back;
  QVERIFY(CameraController::viewPlanePoint(viewProj, viewport, screen,
                                           reference, &back));
  QVERIFY((back - reference).length() < 1e-2f);
}

void CameraParityTests::viewPlanePointIsViewParallel()
{
  // The delta between two picks on the shared depth plane is screen-parallel
  // (perpendicular to the view direction), like the upstream tight-frustum
  // z=0 pair -- so pan direction and scale do not depend on the bed plane.
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, 0.0f);
  cam.setOrientation(200.0f, -30.0f);
  const QSizeF viewport(800.0, 600.0);
  const QMatrix4x4 viewProj =
      cam.projMatrix(float(viewport.width() / viewport.height()))
      * cam.viewMatrix();
  QVector3D a;
  QVector3D b;
  QVERIFY(CameraController::viewPlanePoint(viewProj, viewport,
                                           QPointF(300, 200), cam.target(), &a));
  QVERIFY(CameraController::viewPlanePoint(viewProj, viewport,
                                           QPointF(500, 350), cam.target(), &b));
  const QVector3D delta = b - a;
  QVERIFY(delta.length() > 1.0f);
  QVERIFY(qAbs(QVector3D::dotProduct(delta.normalized(),
                                     cam.forwardVector())) < 1e-3f);
}

void CameraParityTests::viewPlanePointStaysSceneBoundedAtLowElevation()
{
  // FLYAWAY regression: at a 5-degree elevation the cursor ray hits the bed
  // plane (y=0) thousands of mm away, so the previous ground-plane pan /
  // zoom-to-mouse displacement flew the camera. The view-parallel depth
  // plane (upstream tight-frustum z=0, GLCanvas3D.cpp:4011-4028/:4622-4638)
  // bounds the same full-viewport drag to scene scale.
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, 0.0f);
  cam.setOrientation(45.0f, 5.0f);
  const QSizeF viewport(800.0, 600.0);
  const QMatrix4x4 viewProj =
      cam.projMatrix(float(viewport.width() / viewport.height()))
      * cam.viewMatrix();
  QVector3D a;
  QVector3D b;
  QVERIFY(CameraController::viewPlanePoint(viewProj, viewport,
                                           QPointF(100, 100), cam.target(), &a));
  QVERIFY(CameraController::viewPlanePoint(viewProj, viewport,
                                           QPointF(700, 500), cam.target(), &b));
  const float viewPlaneDelta = (b - a).length();
  // The world width visible at the target distance is
  // 2*tan(fov/2)*distance (~315mm here); a full-viewport drag cannot exceed
  // a small multiple of it.
  const float bound =
      2.0f * qTan(qDegreesToRadians(22.5f)) * cam.distance() * 2.0f;
  QVERIFY(viewPlaneDelta < bound);
  // Contrast: the bed-plane pick for two near-horizon screen rows really is
  // the kilometer-scale outlier this test guards against (at 5 degrees the
  // horizon sits ~23% of the half-height above the screen center; just
  // below it the ray grazes the bed plane and lands thousands of mm away).
  QVector3D gA;
  QVector3D gB;
  const bool hasGround =
      CameraController::groundPointOnPlane(viewProj, viewport,
                                           QPointF(400, 240), &gA)
      && CameraController::groundPointOnPlane(viewProj, viewport,
                                              QPointF(400, 250), &gB);
  if (hasGround)
    QVERIFY((gB - gA).length() > viewPlaneDelta);
}

void CameraParityTests::orbitAroundFarPivotKeepsTargetInScene()
{
  // FLYAWAY regression: an unbounded pivot (cursor ground pick far outside
  // the scene) sweeping the rigid orbit used to carry the target away with
  // it. The rotated target is now validated like set_target
  // (Camera.cpp validate_target, 3x scene box).
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, 0.0f);
  const QVector3D farPivot(1.0e5f, 0.0f, 1.0e5f);
  for (int i = 0; i < 30; ++i)
    cam.orbitAround(4.0f, 1.0f, farPivot);
  const QVector3D t = cam.target();
  // 3x box: center (110,60,110), half extents (330,180,330).
  QVERIFY(t.x() >= 110.0f - 330.0f - 1e-3f);
  QVERIFY(t.x() <= 110.0f + 330.0f + 1e-3f);
  QVERIFY(t.y() >= 60.0f - 180.0f - 1e-3f);
  QVERIFY(t.y() <= 60.0f + 180.0f + 1e-3f);
  QVERIFY(t.z() >= 110.0f - 330.0f - 1e-3f);
  QVERIFY(t.z() <= 110.0f + 330.0f + 1e-3f);
}

void CameraParityTests::asymmetricProjectionFitsPicksAndPansWithoutShiftingThumbnails()
{
  const QSizeF canvas(1048., 830.);
  const float aspect = float(canvas.width() / canvas.height());
  for (bool ortho : {false, true}) {
    for (const QRectF available : {QRectF(122., 0., 572., 770.), QRectF(122., 54., 880., 716.)}) {
      CameraController cam;
      cam.setSceneExtent(220.f, 220.f, 250.f, -220.f);
      cam.setUseOrtho(ortho);
      cam.viewTop();
      const QVector3D target(110.f, 0.f, -110.f);
      cam.fitView(target.x(), target.y(), target.z(), 50.f);
      const auto thumbnail = cam.projMatrix(1.f);
      const auto eye = cam.eye();
      cam.setProjectionFrame(QRectF(available.x() / canvas.width(), available.y() / canvas.height(),
                                    available.width() / canvas.width(), available.height() / canvas.height()));
      const auto project = [&](const QVector3D &point) {
        const auto ndc = (cam.projMatrix(aspect) * cam.viewMatrix()).map(point);
        return QPointF((1. + ndc.x()) * canvas.width() / 2., (1. - ndc.y()) * canvas.height() / 2.);
      };
      QCOMPARE(cam.eye(), eye);
      QVERIFY(matNear(cam.fullProjection(1.f), thumbnail, 1.e-6f));
      QVERIFY(QLineF(project(target), available.center()).length() < .01);
      QVERIFY(QLineF(cam.projectionCenter(canvas), available.center()).length() < .01);
      const double diameter = std::min(available.width(), available.height()) / 1.2;
      for (const auto &axis : {cam.upVector(), cam.rightVector()}) {
        const auto a = project(target - axis * 50.f);
        const auto b = project(target + axis * 50.f);
        QVERIFY(available.contains(a) && available.contains(b));
        QVERIFY(std::abs(QLineF(a, b).length() - diameter) < .1);
      }
      const QVector3D anchor(126.f, 0.f, -91.f);
      const auto pixel = project(anchor);
      QVector3D hit;
      QVERIFY(CameraController::groundPointOnPlane(cam.projMatrix(aspect) * cam.viewMatrix(),
                                                  canvas, pixel, &hit));
      QVERIFY((anchor - hit).length() < .02f);
      const QPointF drag(24., -16.);
      QVERIFY(cam.panByPixels(drag, canvas, anchor));
      QVERIFY(QLineF(pixel + drag, project(anchor)).length() < .01);
    }
  }
}

void CameraParityTests::zoomToMouseCompositionStaysBounded()
{
  // The zoom-to-mouse translate/zoom/translate-back round trip (upstream
  // GLCanvas3D.cpp:4007-4028) keeps the target within a bounded
  // neighborhood at low elevation.
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, 0.0f);
  cam.setOrientation(45.0f, 5.0f);
  const QSizeF viewport(800.0, 600.0);
  const QMatrix4x4 viewProj =
      cam.projMatrix(float(viewport.width() / viewport.height()))
      * cam.viewMatrix();
  const QVector3D target0 = cam.target();
  QVector3D centerPoint;
  QVector3D mousePoint;
  QVERIFY(CameraController::viewPlanePoint(viewProj, viewport,
                                           QPointF(400, 300), target0,
                                           &centerPoint));
  QVERIFY(CameraController::viewPlanePoint(viewProj, viewport,
                                           QPointF(750, 560), target0,
                                           &mousePoint));
  const QVector3D displacement = mousePoint - centerPoint;
  cam.translateWorld(displacement);
  const float distanceBefore = cam.distance();
  cam.zoom(1.0f);
  const float distanceAfter = cam.distance();
  cam.translateWorld(-displacement * (distanceAfter / distanceBefore));
  QVERIFY((cam.target() - target0).length() < 600.0f);
}

// GLCanvas3D::pan_camera keeps the initially picked depth. Project a
// stationary world point after each real camera update to detect drift.
void CameraParityTests::rightDragPanAdvancesPerFrameNotPressAnchored()
{
  for (bool ortho : {false, true}) {
    CameraController cam;
    cam.setSceneExtent(220.f, 220.f, 120.f, -220.f);
    cam.setUseOrtho(ortho);
    const QSizeF viewport(800., 600.);
    const QVector3D anchor = cam.target() + cam.upVector() * 20.f - cam.forwardVector() * 80.f;
    const auto project = [&] {
      const auto p = (cam.projMatrix(4.f / 3.f) * cam.viewMatrix()).map(anchor);
      return QPointF(400. * (1. + p.x()), 300. * (1. - p.y()));
    };
    const QPointF start = project();
    const QPointF delta(22., -9.);
    const auto target = cam.target();
    for (int i = 1; i <= 10; ++i) {
      QVERIFY(cam.panByPixels(delta, viewport, anchor));
      const QPointF difference = project() - start - delta * i;
      QVERIFY(std::hypot(difference.x(), difference.y()) < 0.01);
    }
    const auto move = cam.target() - target;
    QVERIFY(move.length() > 1.f);
    QVERIFY(qAbs(QVector3D::dotProduct(move, cam.forwardVector())) < .001f);
    QVERIFY(!cam.panByPixels(delta, {}, anchor));
    const float initialDistance = cam.distance();
    cam.zoomByFactor(1.25f);
    QVERIFY(qAbs(cam.distance() * 1.25f - initialDistance) < .001f);
    const float distance = cam.distance();
    cam.zoomByFactor(0.f);
    cam.zoomByFactor(-1.f);
    QCOMPARE(cam.distance(), distance);
  }
}

// P2 (CAM-PARITY): left-drag on a model moves it across the bed (upstream
// LeftDown inside a volume bbox arms m_mouse.drag.move_volume_idx,
// GLCanvas3D.cpp:4508-4526, and the Dragging branch moves the object instead
// of orbiting, :4531+). The camera-side protocol RhiViewport drives: per-frame
// groundPointOnPlane picks at the frozen camera (orbit is suppressed while the
// move branch owns the drag), the per-frame delta current - previous goes to
// EditorViewModel::applyGizmoMoveDelta (PreparePage onBedDragMoveRequested).
// Lock: every pick sits on the bed plane so the delta never lifts the object,
// and the per-frame deltas compose exactly to the first->last displacement no
// matter how the event stream samples the path (event-rate independence).
void CameraParityTests::bedDragDeltasSlideOnBedPlaneAndCompose()
{
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, 0.0f);
  const QSizeF viewport(800.0, 600.0);
  const QMatrix4x4 viewProj =
      cam.projMatrix(float(viewport.width() / viewport.height()))
      * cam.viewMatrix();
  const QPointF path[] = {QPointF(360.0, 320.0), QPointF(390.0, 330.0),
                          QPointF(410.0, 350.0), QPointF(450.0, 360.0)};
  QVector3D picked[4];
  for (int i = 0; i < 4; ++i)
    QVERIFY(CameraController::groundPointOnPlane(viewProj, viewport, path[i],
                                                 &picked[i]));
  // The bed-drag channel slides on y=0: no pick ever lifts the object
  // (upstream _mouse_to_3d z=0 pick, GLCanvas3D.cpp:4540-4560).
  for (int i = 0; i < 4; ++i)
    QVERIFY(qAbs(picked[i].y()) < 1e-4f);
  // Per-frame deltas compose exactly, independent of the frame split.
  const QVector3D coarse = picked[3] - picked[0];
  const QVector3D fine = (picked[1] - picked[0]) + (picked[2] - picked[1])
                         + (picked[3] - picked[2]);
  QVERIFY((coarse - fine).length() < 1e-3f);
  QVERIFY(coarse.length() > 1e-3f);
  // Every per-frame delta is horizontal (object never lifts mid-stroke).
  QVERIFY(qAbs((picked[1] - picked[0]).y()) < 1e-4f);
  QVERIFY(qAbs((picked[2] - picked[1]).y()) < 1e-4f);
  QVERIFY(qAbs((picked[3] - picked[2]).y()) < 1e-4f);
}

// P2 (CAM-PARITY): the plain left-drag orbit pivot falls back to the CURRENT
// PLATE footprint center (user ruling 2026-10-10 replacing the upstream
// selection pivot, GLCanvas3D.cpp:4661-4662 -- selection-following made the
// bed sweep around a dragged model). RhiViewport::applyCameraOrbit pivots on
// CameraController::bedCenter(); updateSceneExtent refreshes the extent per
// plate (footprint + AXES-ROT minZ = -(originY + depth)), so the fallback
// pivot must track the plate scope, not the world origin or a fixed default.
// Ctrl+drag keeps the cached canvas-center pick instead (GLCanvas3D.cpp
// :4310-4317); when that ground pick fails (level camera, locked false in
// groundPointOnPlaneRoundTrip) applyCameraOrbit falls through to this plate
// pivot.
void CameraParityTests::orbitPivotFallsBackToPlateScopeCenter()
{
  // Plate with slic3r originY = 40, 220 mm deep: scene Z in [-260, -40].
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, -260.0f);
  const QVector3D pivot = cam.bedCenter();
  QVERIFY((pivot - QVector3D(110.0f, 0.0f, -150.0f)).length() < 1e-3f);
  // A different plate origin moves the pivot with the plate scope...
  CameraController otherPlate;
  otherPlate.setSceneExtent(220.0f, 220.0f, 120.0f, -220.0f);
  QVERIFY((otherPlate.bedCenter() - QVector3D(110.0f, 0.0f, -110.0f))
              .length() < 1e-3f);
  // ...and the pivot is the plate footprint center on the bed plane, never
  // the world origin.
  QVERIFY(pivot.y() == 0.0f);
  QVERIFY(pivot.length() > 1e-3f);
  // Rigid orbit about the plate pivot: distances are preserved (upstream
  // rotate_on_sphere_with_target, Camera.cpp:351-370) and the pivot itself
  // does not drift, so a long orbit stroke keeps spinning the same plate.
  const float eyePivot0 = (cam.eye() - pivot).length();
  const float targetPivot0 = (cam.target() - pivot).length();
  for (int i = 0; i < 50; ++i)
    cam.orbitAround(3.0f, 0.7f, pivot);
  QVERIFY(std::abs((cam.eye() - pivot).length() - eyePivot0) < 1e-2f);
  QVERIFY(std::abs((cam.target() - pivot).length() - targetPivot0) < 1e-2f);
  QCOMPARE(cam.bedCenter(), pivot);
}

void CameraParityTests::orbitAroundClampsElevationInDegreesAndNeverFlipsUpsideDown()
{
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, -220.0f);
  const QVector3D pivot = cam.bedCenter();

  // Repeated aggressive upward/downward drags over many turns must clamp at
  // +/-90 degrees and NEVER flip the camera upside down (upVector().y() < 0).
  for (int i = 0; i < 60; ++i) {
    cam.orbitAround(15.0f, 12.0f, pivot);
    QVERIFY2(cam.upVector().y() >= -1e-4f,
             qPrintable(QStringLiteral("camera flipped upside down on step %1: up.y=%2")
                            .arg(i).arg(double(cam.upVector().y()))));
    QVERIFY(std::abs(cam.rightVector().y()) < 1e-3f);
  }
  QVERIFY(cam.elevation() <= 90.0f + 1e-3f);

  for (int i = 0; i < 80; ++i) {
    cam.orbitAround(-11.0f, -15.0f, pivot);
    QVERIFY2(cam.upVector().y() >= -1e-4f,
             qPrintable(QStringLiteral("camera flipped upside down going down on step %1: up.y=%2")
                            .arg(i).arg(double(cam.upVector().y()))));
    QVERIFY(std::abs(cam.rightVector().y()) < 1e-3f);
  }
  QVERIFY(cam.elevation() >= -90.0f - 1e-3f);

  // Even a huge single stroke (+500 / -500 deg) must stay upright.
  cam.orbitAround(0.0f, 500.0f, pivot);
  QVERIFY(cam.upVector().y() >= -1e-4f);
  cam.orbitAround(0.0f, -500.0f, pivot);
  QVERIFY(cam.upVector().y() >= -1e-4f);
}

void CameraParityTests::recoverFromFreeCameraRestoresUpsideDownCamera()
{
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, -220.0f);
  // Flip upside down around camera-local X (keeps rightVector().y() == 0,
  // but flips upVector().y() < 0).
  cam.setFreeCamera(true);
  cam.orbit(0.0f, 130.0f);
  QVERIFY(std::abs(cam.rightVector().y()) < 1e-4f);
  QVERIFY(cam.upVector().y() < -0.1f);

  cam.setFreeCamera(false);
  cam.recoverFromFreeCamera();
  QVERIFY(cam.upVector().y() > 0.1f);
  QVERIFY(std::abs(cam.rightVector().y()) < 1e-4f);
}

void CameraParityTests::tightFrustumNearFarAdaptsToZoomAndSceneExtent()
{
  CameraController cam;
  cam.setSceneExtent(220.0f, 220.0f, 120.0f, -220.0f);
  float nearZ = 0.0f;
  float farZ = 0.0f;
  cam.computeNearFar(nearZ, farZ);
  QVERIFY2(nearZ > 1.0f, "default bed framing should tighten near plane above 1 mm");
  QVERIFY2(farZ < 2500.0f, "default bed framing should tighten far plane well below 10000 mm");
  QVERIFY2(farZ / nearZ < 1000.0f, "depth precision ratio far/near should stay tight");

  // Close-up inspection must pull near plane down so nearby faces are not clipped.
  for (int i = 0; i < 80; ++i)
    cam.zoom(1.0f);
  float closeNear = 0.0f;
  float closeFar = 0.0f;
  cam.computeNearFar(closeNear, closeFar);
  QVERIFY2(closeNear <= 1.0f, "close zoom should tighten near plane <= 1.0 mm");
  QVERIFY(closeNear >= 0.5f);
  QVERIFY(closeFar > closeNear);

  // Large multi-plate grid must expand far plane so back-row plates stay visible.
  CameraController multi;
  multi.setSceneExtent(1200.0f, 1200.0f, 250.0f, -1200.0f);
  multi.fitView(600.0f, 0.0f, -600.0f, 850.0f);
  float multiNear = 0.0f;
  float multiFar = 0.0f;
  multi.computeNearFar(multiNear, multiFar);
  QVERIFY(multiNear > 0.5f);
  QVERIFY(multiFar > multi.distance() + 500.0f);

  // Ortho mode keeps a valid frustum that covers the full scene box.
  cam.setUseOrtho(true);
  float orthoNear = 0.0f;
  float orthoFar = 0.0f;
  cam.computeNearFar(orthoNear, orthoFar);
  QVERIFY(std::isfinite(orthoNear) && std::isfinite(orthoFar));
  QVERIFY(orthoNear < orthoFar);
}

void CameraParityTests::multiPlateSceneExtentKeepsFarCornersInsideNearFar()
{
  // The second row starts at slic3r Y = -264, so after mapping
  // scene Z = -Y the two rows span [-220, 264].
  CameraController cam;
  cam.setSceneExtent(484.0f, 484.0f, 120.0f, -220.0f);
  cam.fitView(242.0f, 0.0f, 22.0f, 0.5f * std::sqrt(484.0f * 484.0f * 2.0f));

  float nearZ = 0.0f;
  float farZ = 0.0f;
  cam.computeNearFar(nearZ, farZ);
  QVERIFY2(nearZ > 0.5f, "multi-plate near plane must stay positive and tight");
  QVERIFY2(farZ > cam.distance() + 200.0f,
           "multi-plate far plane must reach the back-row plates");
  QVERIFY2(farZ / nearZ < 1000.0f, "multi-plate depth ratio must stay bounded");

  // Every corner of the 3-plate scene box must project strictly inside the
  // computed frustum across orbit/pan angles (the clipped-plate live-test bug).
  const float xs[2] = {0.0f, 484.0f};
  const float ys[2] = {0.0f, 120.0f};
  const float zs[2] = {-220.0f, 264.0f};
  const float azimuths[] = {0.0f, 45.0f, 135.0f, 225.0f, 315.0f};
  const float elevations[] = {5.0f, 35.0f, 70.0f};
  for (float az : azimuths) {
    for (float el : elevations) {
      cam.setOrientation(az, el);
      cam.computeNearFar(nearZ, farZ);
      const QVector3D e = cam.eye();
      const QVector3D f = cam.forwardVector();
      for (float x : xs) {
        for (float y : ys) {
          for (float z : zs) {
            const float proj = QVector3D::dotProduct(QVector3D(x, y, z) - e, f);
            QVERIFY2(proj >= nearZ - 0.01f,
                     qPrintable(QStringLiteral("scene corner projected %1 < near %2")
                                    .arg(proj).arg(nearZ)));
            QVERIFY2(proj <= farZ + 0.01f,
                     qPrintable(QStringLiteral("scene corner projected %1 > far %2")
                                    .arg(proj).arg(farZ)));
          }
        }
      }
    }
  }

  // Panning far beyond the grid must clamp back into the 3-plate box, not the
  // old single-bed box (that snap-back was the other half of the clip bug).
  const QVector3D clamped = cam.clampTarget(QVector3D(1.0e5f, 0.0f, -1.0e5f));
  QCOMPARE(clamped, QVector3D(968.f, 0.f, -704.f));
  QCOMPARE(cam.clampTarget(QVector3D(0.f, 0.f, 1.e5f)).z(), 748.f);

  // A centred round bed reports its X footprint from -r, not from 0.
  CameraController round;
  round.setSceneExtent(220.0f, 220.0f, 100.0f, -220.0f, -110.0f);
  const QVector3D roundClamped = round.clampTarget(QVector3D(-1.0e5f, 0.0f, 0.0f));
  QVERIFY2(roundClamped.x() >= -110.0f - 330.0f - 0.01f,
           "centred round bed scene box must start at -radius");
}

QTEST_MAIN(CameraParityTests)
#include "CameraParityTests.moc"
