#pragma once

#include <QMatrix4x4>
#include <QVector3D>

// Single source of truth for the CUT-PLANE preview frame in SCENE coordinates.
//
// The scene keeps the AXES-ROT mapping (PrepareSceneData.cpp setBed comment;
// SceneTransforms::slic3rToGlAxes): model (x, y, z) renders as scene
// (x, z, -y), so scene Y is up = model Z. Everything that positions or
// interacts with the interactive cut plane -- the rendered quad + outline
// (GizmoGeometry::buildCutPlaneVertices), the drag/pick axis
// (RhiViewport cutPlaneCenter/pickCutPlaneAt), the tilt grabbers
// (GizmoPass uploadCutPlaneBuffers) and the connector placement plane
// (RhiViewport::cutPlacementPlane) -- MUST derive its geometry here so the
// preview always coincides with the real service cut
// (MeshEditService::buildCutPlaneFrame puts the plane at
// instance-bbox-center + position along the MODEL axis, GLGizmoCut.cpp
// get_cut_matrix).
//
// Sign contract (unit-locked in tests/GizmoGeometryTests.cpp +
// tests/ViewportContextMenuTests.cpp cutPlaneSceneFrameMatchesPlacementPlane):
//   axis 0 (model X) -> scene +X: center.x = boundsCenter.x + positionMm
//                       normal (1, 0, 0); plane spans scene Y & Z.
//   axis 1 (model Y) -> model +Y renders as scene -Z:
//                       center.z = boundsCenter.z - positionMm
//                       normal (0, 0, -1); plane spans scene X & Y.
//   axis 2 (model Z, default) -> model +Z renders as scene +Y (up):
//                       center.y = boundsCenter.y + positionMm
//                       normal (0, 1, 0); plane spans scene X & Z
//                       (the horizontal cut plane).
// `positionMm` is the CENTER-RELATIVE offset the cut panel slider and the
// viewport drag carry (MeshEditService::cutCenterRel + position), so the
// center shifts the scene bounds center by the mapped offset -- exactly what
// RhiViewport::cutPlacementPlane derived by hand before this helper existed.
namespace OWzx
{

struct CutPlaneSceneFrame
{
  QVector3D center; // plane center in scene coordinates
  QVector3D normal; // unit model-axis direction mapped through (x, z, -y)
  QVector3D u;      // orthonormal plane tangent 1 in scene coordinates
  QVector3D v;      // orthonormal plane tangent 2 in scene coordinates
  float halfU = 0.0f; // half extent along u (bounds + the 5% quad expansion)
  float halfV = 0.0f; // half extent along v (bounds + the 5% quad expansion)
};

// The model-frame cut axis expressed as a unit vector in scene coordinates.
// Clamped to [0, 2] like every other cutAxis consumer.
inline QVector3D cutPlaneModelAxisInScene(int modelAxis)
{
  switch (modelAxis)
  {
  case 0:
    return QVector3D(1.f, 0.f, 0.f); // model X -> scene +X
  case 1:
    return QVector3D(0.f, 0.f, -1.f); // model Y -> scene -Z (AXES-ROT)
  default:
    return QVector3D(0.f, 1.f, 0.f); // model Z -> scene +Y (up)
  }
}

// Full scene frame of the cut plane for `modelAxis` at `positionMm` over the
// given scene bounds. u/v are the first two scene basis vectors orthogonal to
// the normal (deterministic order so grabber 1/2 identities stay stable);
// halfU/halfV reproduce the renderer's historical 5% bounds expansion along
// the two spanned axes.
// `flipped` mirrors the upstream plane flip (GLGizmoCut.cpp:2604 flip_cut_plane,
// m_rotation_m *= rotation_transform(PI·UnitX)): a LOCAL half-turn about the
// plane frame's X axis. The plane position and geometry are invariant; the
// normal (local Z) and the v tangent (local Y) invert -- u (local X)
// survives -- which is exactly how the service frame flips for the executed
// cut (MeshEditService applyCutPlaneFlip).
inline CutPlaneSceneFrame cutPlaneSceneFrame(int modelAxis, float positionMm,
                                             const QVector3D &sceneBoundsMin,
                                             const QVector3D &sceneBoundsMax,
                                             bool flipped = false)
{
  const int axis = modelAxis < 0 ? 0 : modelAxis > 2 ? 2 : modelAxis;
  CutPlaneSceneFrame frame;
  frame.normal = cutPlaneModelAxisInScene(axis);

  const QVector3D boundsCenter = (sceneBoundsMin + sceneBoundsMax) * 0.5f;
  frame.center = boundsCenter + frame.normal * positionMm;

  // First two scene basis vectors orthogonal to the normal, in X, Y, Z order.
  const QVector3D basis[3] = {
      QVector3D(1.f, 0.f, 0.f),
      QVector3D(0.f, 1.f, 0.f),
      QVector3D(0.f, 0.f, 1.f),
  };
  int spanned[3];
  int spannedCount = 0;
  for (int i = 0; i < 3; ++i)
  {
    if (qFuzzyIsNull(QVector3D::dotProduct(frame.normal, basis[i])))
      spanned[spannedCount++] = i;
  }
  frame.u = basis[spanned[0]];
  frame.v = basis[spanned[1]];

  if (flipped)
  {
    // Local X half-turn: normal (local Z) and v (local Y) invert.
    frame.normal = -frame.normal;
    frame.v = -frame.v;
  }

  const float extentU = qAbs(QVector3D::dotProduct(sceneBoundsMax - sceneBoundsMin, frame.u));
  const float extentV = qAbs(QVector3D::dotProduct(sceneBoundsMax - sceneBoundsMin, frame.v));
  // 5% expansion on each side (the quad overhang the renderer always had).
  frame.halfU = extentU * 1.1f * 0.5f;
  frame.halfV = extentV * 1.1f * 0.5f;
  return frame;
}

// The interactive plane tilt (world/libslic3r Euler X, Y, Z degrees) as a scene
// quaternion-free matrix. Under AXES-ROT (SceneTransforms::slic3rToGlAxes),
// model axes map to scene axes as X->+X, Y->-Z, Z->+Y, matching
// MeshEditService::buildCutPlaneFrame (Rx * Ry * Rz) conjugated by
// slic3rToGlAxes(), so one matrix serves the plane quad tilt, the grabber
// offsets, and the placement normal without drifting apart.
inline QMatrix4x4 cutPlaneTiltMatrix(float rotationXDeg, float rotationYDeg,
                                     float rotationZDeg)
{
  QMatrix4x4 tilt;
  tilt.rotate(rotationXDeg, 1.f, 0.f, 0.f);  // world X -> scene +X
  tilt.rotate(rotationYDeg, 0.f, 0.f, -1.f); // world Y -> scene -Z (AXES-ROT)
  tilt.rotate(rotationZDeg, 0.f, 1.f, 0.f);  // world Z -> scene +Y
  return tilt;
}

} // namespace OWzx
