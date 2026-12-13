#include "GizmoGeometry.h"

#include "core/rendering/CutPlaneFrame.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <QColor>
#include <QMatrix4x4>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// GizmoGeometry implementation - vertex generation ported VERBATIM from
// GLViewportRenderer.cpp (Phase 66 extraction). The position math is
// identical to the GL originals; the only addition is expanding each output
// vertex into the GizmoVertex struct {x,y,z,r,g,b,a} with
// the per-axis color from kAxisColorRGB.
//
// Source locations in GLViewportRenderer.cpp at HEAD (before Phase 66):
//   buildGizmoGeometry       (move arrows):  lines 940-1077
//   buildRotateGizmoGeometry (torus rings):  lines 1434-1506
//   buildScaleGizmoGeometry  (shafts+boxes): lines 1553-1626

namespace
{
  // Hardcoded move-gizmo vertex positions, copied verbatim from
  // GLViewportRenderer.cpp:944-1059. 114 vertices total: 3 axes x 38 verts
  // (2 shaft line endpoints + 36 cone triangle verts). Per axis:
  //   shaft: indices [ax*38 + 0 .. ax*38 + 1]  (2 verts, GL_LINES)
  //   cone:  indices [ax*38 + 2 .. ax*38 + 37] (36 verts, GL_TRIANGLES)
  static const float kMoveVerts[114][3] = {
      // X axis (indices 0-37)
      {0.00000f, 0.00000f, 0.00000f},
      {0.78000f, 0.00000f, 0.00000f},
      {1.00000f, 0.00000f, 0.00000f},
      {0.78000f, 0.05500f, 0.00000f},
      {0.78000f, 0.02750f, 0.04763f},
      {0.78000f, 0.00000f, 0.00000f},
      {0.78000f, 0.02750f, 0.04763f},
      {0.78000f, 0.05500f, 0.00000f},
      {1.00000f, 0.00000f, 0.00000f},
      {0.78000f, 0.02750f, 0.04763f},
      {0.78000f, -0.02750f, 0.04763f},
      {0.78000f, 0.00000f, 0.00000f},
      {0.78000f, -0.02750f, 0.04763f},
      {0.78000f, 0.02750f, 0.04763f},
      {1.00000f, 0.00000f, 0.00000f},
      {0.78000f, -0.02750f, 0.04763f},
      {0.78000f, -0.05500f, 0.00000f},
      {0.78000f, 0.00000f, 0.00000f},
      {0.78000f, -0.05500f, 0.00000f},
      {0.78000f, -0.02750f, 0.04763f},
      {1.00000f, 0.00000f, 0.00000f},
      {0.78000f, -0.05500f, 0.00000f},
      {0.78000f, -0.02750f, -0.04763f},
      {0.78000f, 0.00000f, 0.00000f},
      {0.78000f, -0.02750f, -0.04763f},
      {0.78000f, -0.05500f, 0.00000f},
      {1.00000f, 0.00000f, 0.00000f},
      {0.78000f, -0.02750f, -0.04763f},
      {0.78000f, 0.02750f, -0.04763f},
      {0.78000f, 0.00000f, 0.00000f},
      {0.78000f, 0.02750f, -0.04763f},
      {0.78000f, -0.02750f, -0.04763f},
      {1.00000f, 0.00000f, 0.00000f},
      {0.78000f, 0.02750f, -0.04763f},
      {0.78000f, 0.05500f, 0.00000f},
      {0.78000f, 0.00000f, 0.00000f},
      {0.78000f, 0.05500f, 0.00000f},
      {0.78000f, 0.02750f, -0.04763f},
      // Y axis (indices 38-75)
      {0.00000f, 0.00000f, 0.00000f},
      {0.00000f, 0.78000f, 0.00000f},
      {0.00000f, 1.00000f, 0.00000f},
      {0.05500f, 0.78000f, 0.00000f},
      {0.02750f, 0.78000f, 0.04763f},
      {0.00000f, 0.78000f, 0.00000f},
      {0.02750f, 0.78000f, 0.04763f},
      {0.05500f, 0.78000f, 0.00000f},
      {0.00000f, 1.00000f, 0.00000f},
      {0.02750f, 0.78000f, 0.04763f},
      {-0.02750f, 0.78000f, 0.04763f},
      {0.00000f, 0.78000f, 0.00000f},
      {-0.02750f, 0.78000f, 0.04763f},
      {0.02750f, 0.78000f, 0.04763f},
      {0.00000f, 1.00000f, 0.00000f},
      {-0.02750f, 0.78000f, 0.04763f},
      {-0.05500f, 0.78000f, 0.00000f},
      {0.00000f, 0.78000f, 0.00000f},
      {-0.05500f, 0.78000f, 0.00000f},
      {-0.02750f, 0.78000f, 0.04763f},
      {0.00000f, 1.00000f, 0.00000f},
      {-0.05500f, 0.78000f, 0.00000f},
      {-0.02750f, 0.78000f, -0.04763f},
      {0.00000f, 0.78000f, 0.00000f},
      {-0.02750f, 0.78000f, -0.04763f},
      {-0.05500f, 0.78000f, 0.00000f},
      {0.00000f, 1.00000f, 0.00000f},
      {-0.02750f, 0.78000f, -0.04763f},
      {0.02750f, 0.78000f, -0.04763f},
      {0.00000f, 0.78000f, 0.00000f},
      {0.02750f, 0.78000f, -0.04763f},
      {-0.02750f, 0.78000f, -0.04763f},
      {0.00000f, 1.00000f, 0.00000f},
      {0.02750f, 0.78000f, -0.04763f},
      {0.05500f, 0.78000f, 0.00000f},
      {0.00000f, 0.78000f, 0.00000f},
      {0.05500f, 0.78000f, 0.00000f},
      {0.02750f, 0.78000f, -0.04763f},
      // Z axis (indices 76-113)
      {0.00000f, 0.00000f, 0.00000f},
      {0.00000f, 0.00000f, 0.78000f},
      {0.00000f, 0.00000f, 1.00000f},
      {0.05500f, 0.00000f, 0.78000f},
      {0.02750f, 0.04763f, 0.78000f},
      {0.00000f, 0.00000f, 0.78000f},
      {0.02750f, 0.04763f, 0.78000f},
      {0.05500f, 0.00000f, 0.78000f},
      {0.00000f, 0.00000f, 1.00000f},
      {0.02750f, 0.04763f, 0.78000f},
      {-0.02750f, 0.04763f, 0.78000f},
      {0.00000f, 0.00000f, 0.78000f},
      {-0.02750f, 0.04763f, 0.78000f},
      {0.02750f, 0.04763f, 0.78000f},
      {0.00000f, 0.00000f, 1.00000f},
      {-0.02750f, 0.04763f, 0.78000f},
      {-0.05500f, 0.00000f, 0.78000f},
      {0.00000f, 0.00000f, 0.78000f},
      {-0.05500f, 0.00000f, 0.78000f},
      {-0.02750f, 0.04763f, 0.78000f},
      {0.00000f, 0.00000f, 1.00000f},
      {-0.05500f, 0.00000f, 0.78000f},
      {-0.02750f, -0.04763f, 0.78000f},
      {0.00000f, 0.00000f, 0.78000f},
      {-0.02750f, -0.04763f, 0.78000f},
      {-0.05500f, 0.00000f, 0.78000f},
      {0.00000f, 0.00000f, 1.00000f},
      {-0.02750f, -0.04763f, 0.78000f},
      {0.02750f, -0.04763f, 0.78000f},
      {0.00000f, 0.00000f, 0.78000f},
      {0.02750f, -0.04763f, 0.78000f},
      {-0.02750f, -0.04763f, 0.78000f},
      {0.00000f, 0.00000f, 1.00000f},
      {0.02750f, -0.04763f, 0.78000f},
      {0.05500f, 0.00000f, 0.78000f},
      {0.00000f, 0.00000f, 0.78000f},
      {0.05500f, 0.00000f, 0.78000f},
      {0.02750f, -0.04763f, 0.78000f},
  };

  // Per-axis number of move-gizmo vertices (shaft + cone).
  static constexpr int kMoveVertsPerAxis = 38;
  static constexpr int kMoveShaftVertsPerAxis = 2;
  static constexpr int kMoveConeVertsPerAxis = 36;

  // Rotate torus ring parameters (verbatim from GLViewportRenderer.cpp:1438-1441).
  static constexpr int kRotateSegments = 48;
  static constexpr int kRotateSides = 6;
  static constexpr float kRotateMajorR = 0.7f;
  static constexpr float kRotateMinorR = 0.035f;
  // 6 verts per quad (2 tris * 3 verts); per ring = segments * sides * 6.
  static constexpr int kRotateVertsPerRing = kRotateSegments * kRotateSides * 6;

  // Scale shaft + box parameters (verbatim from GLViewportRenderer.cpp:1558-1560).
  static constexpr float kScaleShaftEnd = 0.7f;
  static constexpr float kScaleBoxSize = 0.08f;
  static constexpr float kScaleBoxCenter = 0.78f;
  static constexpr int kScaleShaftVertsPerAxis = 2;
  static constexpr int kScaleBoxVerts = 36; // 6 faces * 2 tris * 3 verts

  // Append a single Vertex with the per-axis color baked in.
  inline void appendVert(QVector<GizmoVertex> &out,
                         float x, float y, float z, int axisIndex)
  {
    const float *rgb = GizmoGeometry::kAxisColorRGB[axisIndex];
    out.append({x, y, z, rgb[0], rgb[1], rgb[2], 1.0f});
  }

  inline void appendColoredVert(QVector<GizmoVertex> &out,
                                const float p[3],
                                const float color[4])
  {
    out.append({p[0], p[1], p[2], color[0], color[1], color[2], color[3]});
  }

  static const float kCutFillColors[3][4] = {
      {1.0f, 0.3f, 0.3f, 0.30f},
      {0.3f, 1.0f, 0.3f, 0.30f},
      {0.3f, 0.3f, 1.0f, 0.30f},
  };

  void buildCutPlaneCorners(const QVector3D &boundsMin,
                            const QVector3D &boundsMax,
                            int cutAxis,
                            float cutPosition,
                            float corners[4][3])
  {
    // Single source of truth (CutPlaneFrame.h): the model-frame axis+position
    // maps into the SCENE frame (model (x,y,z) renders as scene (x,z,-y)),
    // so axis 2 (model Z, the default) draws a horizontal plane at
    // scene Y = boundsCenter.y + cutPosition and axis 1 maps to scene -Z.
    // The former per-slot writes pinned the model axis index onto a scene
    // slot, which put the Y/Z previews on a vertical quad that never agreed
    // with the real cut plane.
    const OWzx::CutPlaneSceneFrame frame =
        OWzx::cutPlaneSceneFrame(cutAxis, cutPosition, boundsMin, boundsMax);
    for (int i = 0; i < 4; ++i)
    {
      const float uSign = (i < 2) ? -1.0f : 1.0f;
      const float vSign = (i % 2 == 0) ? -1.0f : 1.0f;
      const QVector3D p = frame.center
                          + frame.u * (frame.halfU * uSign)
                          + frame.v * (frame.halfV * vSign);
      corners[i][0] = p.x();
      corners[i][1] = p.y();
      corners[i][2] = p.z();
    }
  }
} // namespace

// ===========================================================================
// buildMoveGizmoVertices
// ===========================================================================
QVector<GizmoVertex>
GizmoGeometry::buildMoveGizmoVertices(GizmoGeometryOffsets *out)
{
  QVector<GizmoVertex> verts;
  verts.reserve(114);

  for (int i = 0; i < 114; ++i)
  {
    int axisIndex = i / kMoveVertsPerAxis; // 0=X, 1=Y, 2=Z
    appendVert(verts, kMoveVerts[i][0], kMoveVerts[i][1], kMoveVerts[i][2], axisIndex);
  }

  if (out)
  {
    for (int ax = 0; ax < 3; ++ax)
    {
      out->shaftBase[ax] = ax * kMoveVertsPerAxis;
      out->coneBase[ax] = ax * kMoveVertsPerAxis + kMoveShaftVertsPerAxis;
    }
    out->shaftVertCount = kMoveShaftVertsPerAxis;
    out->coneVertCount = kMoveConeVertsPerAxis;
  }
  return verts;
}

// ===========================================================================
// buildRotateGizmoVertices  -- ported verbatim from GLViewportRenderer.cpp:1448-1495
// ===========================================================================
QVector<GizmoVertex>
GizmoGeometry::buildRotateGizmoVertices(GizmoGeometryOffsets *out)
{
  QVector<GizmoVertex> verts;
  verts.reserve(3 * kRotateVertsPerRing);

  // Generate a torus ring in a specific plane.
  // axisIndex: 0=X (YZ plane), 1=Y (XZ plane), 2=Z (XY plane)
  auto addRing = [&](int axisIndex) -> int
  {
    int baseVertex = verts.size();
    for (int i = 0; i < kRotateSegments; i++)
    {
      float theta1 = 2.f * float(M_PI) * i / kRotateSegments;
      float theta2 = 2.f * float(M_PI) * (i + 1) / kRotateSegments;

      for (int j = 0; j < kRotateSides; j++)
      {
        float phi1 = 2.f * float(M_PI) * j / kRotateSides;
        float phi2 = 2.f * float(M_PI) * (j + 1) / kRotateSides;

        auto point = [&](float theta, float phi) -> void
        {
          float r = kRotateMajorR + kRotateMinorR * std::cos(phi);
          float y = kRotateMinorR * std::sin(phi);
          // Base ring in XZ plane
          float x = r * std::cos(theta);
          float z = r * std::sin(theta);
          // Rotate to target plane
          if (axisIndex == 0)
            appendVert(verts, y, x, z, axisIndex); // X ring: YZ plane
          else if (axisIndex == 1)
            appendVert(verts, x, y, z, axisIndex); // Y ring: XZ plane
          else
            appendVert(verts, x, z, y, axisIndex); // Z ring: XY plane
        };

        // Triangle 1: p00, p10, p11
        point(theta1, phi1);
        point(theta2, phi1);
        point(theta2, phi2);
        // Triangle 2: p00, p11, p01
        point(theta1, phi1);
        point(theta2, phi2);
        point(theta1, phi2);
      }
    }
    return baseVertex;
  };

  if (out)
  {
    out->ringBase[0] = addRing(0); // X ring
    out->ringBase[1] = addRing(1); // Y ring
    out->ringBase[2] = addRing(2); // Z ring
    out->ringVertCount = kRotateVertsPerRing;
  }
  else
  {
    addRing(0);
    addRing(1);
    addRing(2);
  }
  return verts;
}

// ===========================================================================
// buildScaleGizmoVertices  -- ported verbatim from GLViewportRenderer.cpp:1563-1614
// ===========================================================================
QVector<GizmoVertex>
GizmoGeometry::buildScaleGizmoVertices(GizmoGeometryOffsets *out)
{
  // Batch 4B: +axis handles (ids 1..3) + negative-axis handles (ids 4..6)
  // + 4 base corner uniform handles (ids 7..10), mirroring the upstream
  // GLGizmoScale3D grabber set (GLGizmoScale.cpp:265-288: grabbers 0..5 on
  // the +-axes, 6..9 the base corners with GRABBER_UNIFORM_COL).
  QVector<GizmoVertex> verts;
  verts.reserve(3 * (kScaleShaftVertsPerAxis + kScaleBoxVerts)
                + 3 * kScaleBoxVerts + 4 * kScaleBoxVerts);

  static const float kAxes[3][3] = {
      {1, 0, 0}, {0, 1, 0}, {0, 0, 1}};

  // Generate a unit cube centered at `center` with size `size`. `color` is
  // baked per vertex (axis color for +-axis handles, cyan for corners).
  auto addCube = [&](const float *center, const float *size, int axisIndex)
  {
    float hx = size[0] * 0.5f, hy = size[1] * 0.5f, hz = size[2] * 0.5f;
    float cx = center[0], cy = center[1], cz = center[2];

    // 8 corners
    float c[8][3] = {
        {cx - hx, cy - hy, cz - hz}, {cx + hx, cy - hy, cz - hz},
        {cx + hx, cy + hy, cz - hz}, {cx - hx, cy + hy, cz - hz},
        {cx - hx, cy - hy, cz + hz}, {cx + hx, cy - hy, cz + hz},
        {cx + hx, cy + hy, cz + hz}, {cx - hx, cy + hy, cz + hz}};

    // 12 triangles (6 faces). Each face: 4 corner indices -> 2 tris.
    int faces[6][4] = {
        {0, 1, 2, 3}, // -Z
        {4, 6, 5, 7}, // +Z
        {0, 4, 5, 1}, // -Y
        {2, 6, 7, 3}, // +Y
        {0, 3, 7, 4}, // -X
        {1, 5, 6, 2}, // +X
    };

    const float *rgb = GizmoGeometry::kAxisColorRGB[axisIndex];
    for (auto &f : faces)
    {
      // Tri 1: a b c
      appendVert(verts, c[f[0]][0], c[f[0]][1], c[f[0]][2], axisIndex);
      appendVert(verts, c[f[1]][0], c[f[1]][1], c[f[1]][2], axisIndex);
      appendVert(verts, c[f[2]][0], c[f[2]][1], c[f[2]][2], axisIndex);
      // Tri 2: a c d
      appendVert(verts, c[f[0]][0], c[f[0]][1], c[f[0]][2], axisIndex);
      appendVert(verts, c[f[2]][0], c[f[2]][1], c[f[2]][2], axisIndex);
      appendVert(verts, c[f[3]][0], c[f[3]][1], c[f[3]][2], axisIndex);
    }
  };

  // Corner cube variant with the GRABBER_UNIFORM_COL cyan.
  auto addCornerCube = [&](const float *center, const float *size)
  {
    float hx = size[0] * 0.5f, hy = size[1] * 0.5f, hz = size[2] * 0.5f;
    float cx = center[0], cy = center[1], cz = center[2];
    float c[8][3] = {
        {cx - hx, cy - hy, cz - hz}, {cx + hx, cy - hy, cz - hz},
        {cx + hx, cy + hy, cz - hz}, {cx - hx, cy + hy, cz - hz},
        {cx - hx, cy - hy, cz + hz}, {cx + hx, cy - hy, cz + hz},
        {cx + hx, cy + hy, cz + hz}, {cx - hx, cy + hy, cz + hz}};
    int faces[6][4] = {
        {0, 1, 2, 3}, {4, 6, 5, 7}, {0, 4, 5, 1},
        {2, 6, 7, 3}, {0, 3, 7, 4}, {1, 5, 6, 2},
    };
    const float *rgb = GizmoGeometry::kScaleCornerColorRGB;
    for (auto &f : faces)
    {
      const float p0[3] = {c[f[0]][0], c[f[0]][1], c[f[0]][2]};
      const float p1[3] = {c[f[1]][0], c[f[1]][1], c[f[1]][2]};
      const float p2[3] = {c[f[2]][0], c[f[2]][1], c[f[2]][2]};
      const float p3[3] = {c[f[3]][0], c[f[3]][1], c[f[3]][2]};
      const float color[4] = {rgb[0], rgb[1], rgb[2], 1.0f};
      appendColoredVert(verts, p0, color);
      appendColoredVert(verts, p1, color);
      appendColoredVert(verts, p2, color);
      appendColoredVert(verts, p0, color);
      appendColoredVert(verts, p2, color);
      appendColoredVert(verts, p3, color);
    }
  };

  for (int ax = 0; ax < 3; ax++)
  {
    if (out)
      out->shaftBase[ax] = verts.size();

    // Shaft line (origin to shaftEnd along the axis).
    appendVert(verts, 0.f, 0.f, 0.f, ax);
    appendVert(verts, kAxes[ax][0] * kScaleShaftEnd,
               kAxes[ax][1] * kScaleShaftEnd,
               kAxes[ax][2] * kScaleShaftEnd, ax);

    if (out)
      out->boxBase[ax] = verts.size();

    // +axis box handle at end of axis (id ax+1).
    float center[3] = {
        kAxes[ax][0] * kScaleBoxCenter,
        kAxes[ax][1] * kScaleBoxCenter,
        kAxes[ax][2] * kScaleBoxCenter};
    float size[3] = {kScaleBoxSize, kScaleBoxSize, kScaleBoxSize};
    addCube(center, size, ax);

    if (out)
      out->negBoxBase[ax] = verts.size();

    // -axis box handle mirrored across the origin (id ax+4): upstream
    // GLGizmoScale3D places the negative grabbers at -box_half_size
    // (GLGizmoScale.cpp:265/270/275); the fixed unit gizmo mirrors the
    // +axis handle so pick == render at the SAME displaced positions.
    float negCenter[3] = {
        -kAxes[ax][0] * kScaleBoxCenter,
        -kAxes[ax][1] * kScaleBoxCenter,
        -kAxes[ax][2] * kScaleBoxCenter};
    addCube(negCenter, size, ax);
  }

  // 4 base corner uniform handles (ids 7..10): upstream grabbers 6..9 sit at
  // (+-hx, +-hy, -hz) = the selection box base corners. The unit gizmo spans
  // X (scene right) and Z (scene depth) on the bed plane, so the corners are
  // (+-c, 0, +-c) with c = kScaleBoxCenter.
  {
    const float c = kScaleBoxCenter;
    const float corners[4][3] = {
        {-c, 0.f, -c}, {c, 0.f, -c}, {c, 0.f, c}, {-c, 0.f, c},
    };
    const float size[3] = {kScaleBoxSize, kScaleBoxSize, kScaleBoxSize};
    for (int i = 0; i < 4; ++i)
    {
      if (out)
        out->cornerBase[i] = verts.size();
      addCornerCube(corners[i], size);
    }
  }

  if (out)
  {
    out->shaftVertCount = kScaleShaftVertsPerAxis;
    out->boxVertCount = kScaleBoxVerts;
    out->negBoxVertCount = kScaleBoxVerts;
    out->cornerVertCount = kScaleBoxVerts;
  }
  return verts;
}

// ===========================================================================
// buildSidebarHintVertices
// ===========================================================================
QVector<GizmoVertex>
GizmoGeometry::buildSidebarHintVertices(const QString &field, bool uniformScale,
                                        const QQuaternion &orientation)
{
  QVector<GizmoVertex> result;
  if (field.isEmpty())
    return result;

  const bool position = field.startsWith(QStringLiteral("position"));
  const bool rotation = field.startsWith(QStringLiteral("rotation"));
  const bool scale = field.startsWith(QStringLiteral("scale"));
  if (!position && !rotation && !scale)
    return result;

  int axis = -1;
  if (field.endsWith(QLatin1Char('x'))) axis = 0;
  else if (field.endsWith(QLatin1Char('y'))) axis = 1;
  else if (field.endsWith(QLatin1Char('z'))) axis = 2;
  if (axis < 0)
    return result;

  auto appendTransformed = [&result](const QVector<GizmoVertex> &source,
                                     const QMatrix4x4 &transform,
                                     int colorAxis) {
    const float *rgb = GizmoGeometry::kAxisColorRGB[colorAxis];
    for (const GizmoVertex &v : source) {
      const QVector3D p = transform * QVector3D(v.x, v.y, v.z);
      result.append({p.x(), p.y(), p.z(), rgb[0], rgb[1], rgb[2], v.a});
    }
  };

  // Upstream Selection::render_sidebar_hints renders m_arrow in its canonical
  // +Y orientation, then rotates that one primitive into X/Z. The previous Qt
  // code selected an already axis-oriented gizmo primitive and rotated it again,
  // so position_x/position_z (and scale/rotation hints) landed on the wrong
  // world axis. Keep the canonical source and apply upstream transforms once.
  if (position || scale) {
    const QVector<GizmoVertex> source = GizmoGeometry::buildMoveGizmoVertices();
    const int first = 1 * 38 + 2; // canonical straight arrow (+Y), cone only
    const int count = 36;
    auto addArrow = [&](int selectedAxis, float offset, bool reverse) {
      QMatrix4x4 transform;
      transform.setToIdentity();
      if (selectedAxis == 0) transform.rotate(90.f, 0.f, 0.f, -1.f);
      else if (selectedAxis == 2) transform.rotate(90.f, 1.f, 0.f, 0.f);
      if (reverse) {
        // Upstream: T(-5Y) * Rz(PI), with column-vector multiplication.
        transform.translate(0.f, -5.f, 0.f);
        transform.rotate(180.f, 0.f, 0.f, 1.f);
      }
      else if (offset != 0.f) {
        transform.translate(0.f, offset, 0.f);
      }
      QVector<GizmoVertex> part;
      part.reserve(count);
      for (int i = 0; i < count; ++i) part.append(source[first + i]);
      appendTransformed(part, transform, selectedAxis);
    };
    if (position)
      addArrow(axis, 0.f, false);
    else {
      const int firstAxis = uniformScale ? 0 : axis;
      const int lastAxis = uniformScale ? 2 : axis;
      for (int current = firstAxis; current <= lastAxis; ++current) {
        addArrow(current, 5.f, false);
        addArrow(current, -5.f, true);
      }
    }
  }
  else if (rotation) {
    const QVector<GizmoVertex> source = GizmoGeometry::buildRotateGizmoVertices();
    const int ringSize = 1728;
    const int first = 2 * ringSize; // canonical curved arrow ring (normal +Z)
    for (int direction = 0; direction < 2; ++direction) {
      QMatrix4x4 transform;
      transform.setToIdentity();
      if (axis == 0) transform.rotate(90.f, 0.f, 1.f, 0.f);
      else if (axis == 1) transform.rotate(-90.f, 1.f, 0.f, 0.f);
      if (direction) transform.rotate(180.f, 0.f, 0.f, 1.f);
      QVector<GizmoVertex> part;
      part.reserve(ringSize);
      for (int i = 0; i < ringSize; ++i) part.append(source[first + i]);
      appendTransformed(part, transform, axis);
    }
  }

  // P15.11 (SIDEBAR-LOCAL-AXES): re-orient the assembled hint onto the
  // selected object's local axes. The renderer converts the mirrored
  // slic3r-frame Euler triple into this scene-frame quaternion; identity
  // keeps the world-axis layout byte-for-byte.
  if (!orientation.isIdentity()) {
    for (GizmoVertex &v : result) {
      const QVector3D p = orientation.rotatedVector(QVector3D(v.x, v.y, v.z));
      v.x = p.x();
      v.y = p.y();
      v.z = p.z();
    }
  }
  return result;
}

// ===========================================================================
// buildCutPlaneVertices
// ===========================================================================
QVector<GizmoVertex>
GizmoGeometry::buildCutPlaneVertices(const QVector3D &boundsMin,
                                     const QVector3D &boundsMax,
                                     int cutAxis,
                                     float cutPosition)
{
  const int axis = std::clamp(cutAxis, 0, 2);
  float corners[4][3] = {};
  buildCutPlaneCorners(boundsMin, boundsMax, axis, cutPosition, corners);

  const int order[6] = {0, 1, 2, 2, 1, 3};
  QVector<GizmoVertex> verts;
  verts.reserve(6);
  for (int idx : order)
    appendColoredVert(verts, corners[idx], kCutFillColors[axis]);
  return verts;
}

// ===========================================================================
// buildCutPlaneOutlineVertices
// ===========================================================================
QVector<GizmoVertex>
GizmoGeometry::buildCutPlaneOutlineVertices(const QVector3D &boundsMin,
                                            const QVector3D &boundsMax,
                                            int cutAxis,
                                            float cutPosition)
{
  const int axis = std::clamp(cutAxis, 0, 2);
  float corners[4][3] = {};
  buildCutPlaneCorners(boundsMin, boundsMax, axis, cutPosition, corners);

  float outlineColor[4] = {
      kCutFillColors[axis][0],
      kCutFillColors[axis][1],
      kCutFillColors[axis][2],
      0.90f};
  const int order[8] = {0, 1, 1, 3, 3, 2, 2, 0};
  QVector<GizmoVertex> verts;
  verts.reserve(8);
  for (int idx : order)
    appendColoredVert(verts, corners[idx], outlineColor);
  return verts;
}

// ===========================================================================
// buildWipeTowerVertices
//
// Phase 101 (WTRENDER-02) - Option A v4.4 baseline (LOCKED per Phase 99 Frozen
// Decision 2, WT-RENDER-UPGRADE, in 99-GAP-MATRIX.md). This builder emits a
// 36-vertex dimensioned rectangular prism from the REAL sliced width/depth/
// height/position delivered by Phase 100's readback (Print::wipe_tower_data()
// -> SliceService::WipeTowerGeometry -> EditorViewModel Q_PROPERTYs ->
// PreparePage.qml GLViewport binding -> RhiViewportRenderer::synchronize ->
// uploadWipeTowerBuffer). It mirrors the upstream default box-preview path
// `GLVolumeCollection::load_wipe_tower_preview` (3DScene.cpp:840-885), which
// builds `make_cube(width, depth, height)` at :855 from the real sliced dims
// and sets `v.is_wipe_tower = true` at :882. The single hardcoded color
// {0.35, 0.60, 0.85, 0.50} below is the Qt-side simplification of upstream's
// per-extruder colored slices (3DScene.cpp:851-873); per-extruder coloring is
// out of scope for v4.4.
//
// Input contract (Phase 100 REVIEW W1, commit b12d0e5): `x` and `z` arrive as
// the box CENTER in the bed plane (SliceService.cpp converts the upstream
// corner origin `bbx.min + rib_offset` to center by adding half the
// width/depth before delivery). This builder's `x - hw` / `x + hw` /
// `z - hd` / `z + hd` convention is therefore correct: it reconstructs the
// box faces around the supplied center. Y is up; kGroundY (-0.04f) is the bed
// surface so the box sits on the plate.
//
// Option B (real wipe-tower mesh) is a LOCKED FUTURE UPGRADE - DO NOT
// implement it without re-opening WTAUDIT-02. Option B mirrors the upstream
// high-fidelity path `GLVolumeCollection::load_real_wipe_tower_preview`
// (3DScene.cpp:887-925), which builds the real mesh via
// `mesh.convex_hull_3d()` at :914 from
// `wipe_tower_mesh_data->real_wipe_tower_mesh` + `real_brim_mesh`
// (Print.hpp:745-746, held in the optional `wipe_tower_mesh_data` at
// Print.hpp:766). Option B requires an ITS (indexed_triangle_set) vertex
// format extension in GizmoGeometry (this builder emits a fixed 36-vertex box
// layout, not an arbitrary mesh) and a non-box upload path in
// RhiViewportRenderer, plus handling for `wipe_tower_mesh_data == std::nullopt`
// (its clear() resets it to nullopt at Print.hpp:776). Option B shows the
// brim/rib/cone base; Option A does not. v4.4 ships Option A only.
// ===========================================================================
QVector<GizmoVertex>
GizmoGeometry::buildWipeTowerVertices(float x,
                                      float z,
                                      float width,
                                      float depth,
                                      float height)
{
  QVector<GizmoVertex> verts;
  if (width <= 0.f || depth <= 0.f || height <= 0.f)
    return verts;

  static constexpr float kGroundY = -0.04f;
  static constexpr float kColor[4] = {0.35f, 0.60f, 0.85f, 0.50f};

  const float hw = width * 0.5f;
  const float hd = depth * 0.5f;
  const float xMin = x - hw;
  const float xMax = x + hw;
  const float y0 = kGroundY;
  const float y1 = y0 + height;
  // AXES-ROT: the tower position z is slic3r Y (depth); scene Z negates it.
  const float zMin = -z - hd;
  const float zMax = -z + hd;

  const float positions[36][3] = {
      // Bottom face
      {xMin, y0, zMin}, {xMax, y0, zMin}, {xMax, y0, zMax},
      {xMin, y0, zMin}, {xMax, y0, zMax}, {xMin, y0, zMax},
      // Top face
      {xMin, y1, zMin}, {xMax, y1, zMax}, {xMax, y1, zMin},
      {xMin, y1, zMin}, {xMin, y1, zMax}, {xMax, y1, zMax},
      // Front face
      {xMin, y0, zMax}, {xMax, y0, zMax}, {xMax, y1, zMax},
      {xMin, y0, zMax}, {xMax, y1, zMax}, {xMin, y1, zMax},
      // Back face
      {xMax, y0, zMin}, {xMin, y0, zMin}, {xMin, y1, zMin},
      {xMax, y0, zMin}, {xMin, y1, zMin}, {xMax, y1, zMin},
      // Right face
      {xMax, y0, zMin}, {xMax, y0, zMax}, {xMax, y1, zMax},
      {xMax, y0, zMin}, {xMax, y1, zMax}, {xMax, y1, zMin},
      // Left face
      {xMin, y0, zMax}, {xMin, y0, zMin}, {xMin, y1, zMin},
      {xMin, y0, zMax}, {xMin, y1, zMin}, {xMin, y1, zMax},
  };

  verts.reserve(36);
  for (const auto &p : positions)
    appendColoredVert(verts, p, kColor);
  return verts;
}

// ===========================================================================
// buildWipeTowerMeshVertices
//
// Phase 109 (WTMESH-03) - Option B real wipe-tower mesh builder, PARALLEL to
// the Option A buildWipeTowerVertices above. This builder does NOT modify
// Option A (Phase 99 Frozen Decision 2 baseline). It maps the
// convex-hull-of-merged-wipe-tower-and-brim mesh captured BY VALUE in the
// SliceService worker (WipeTowerGeometry::meshVertices, flattened XYZ triples)
// into the GizmoVertex format the RHI mesh path consumes.
//
// Mirrors upstream load_real_wipe_tower_preview (3DScene.cpp:887-925): the
// engine merges real_wipe_tower_mesh + real_brim_mesh then runs
// convex_hull_3d() to get the silhouette shell (3DScene.cpp:914). The Qt port
// captures that shell's its.vertices as a flat float vector in the worker
// (no TriangleMesh* escapes -- Frozen Decision 1), and this builder rebuilds
// the triangle soup on the renderer side. The single hardcoded color matches
// Option A so the two paths render consistently; per-extruder coloring is out
// of scope (upstream chose the silhouette over stripes).
//
// Coordinate transform: captured mesh is in libslic3r convention (X right, Y
// into the bed, Z up). Qt renderer uses X/Z as the bed plane and Y up (matches
// Option A's buildWipeTowerVertices). So each captured (mx, my, mz) maps to
// Qt-space (mx, mz, my). The v4.4 W1 corner-to-center convention is ALREADY
// applied to the captured x/z passed in (SliceService.cpp adds half the bed-
// plane extents); the builder therefore treats x/z as the box CENTER, matching
// Option A. The captured mesh vertices are already in the libslic3r world
// frame (origin at the bed corner), and the upstream load_real_wipe_tower_preview
// applies a position offset (pos_x, pos_y) via set_volume_offset at
// 3DScene.cpp:918. The Qt SliceService worker captures the mesh after the
// engine applies that offset (the read point is post-process, between
// print.process() and activePrint_.store(nullptr)), so the vertices already
// reflect the real bed position -- NO additional offset is applied here.
// The x/z arguments are accepted for API symmetry with Option A and for the
// capture-invariant-defensive empty-mesh case (caller falls back to Option A
// when meshVertices is empty, so this builder is only called with a non-empty
// mesh).
//
// kGroundY (-0.04f) mirrors Option A so the mesh sits at the same bed plane.
// ===========================================================================
QVector<GizmoVertex>
GizmoGeometry::buildWipeTowerMeshVertices(const std::vector<float> &meshVertices,
                                          float x,
                                          float z)
{
  Q_UNUSED(x);
  Q_UNUSED(z);
  QVector<GizmoVertex> verts;
  // Defensive: the capture invariant guarantees size % 3 == 0 and non-empty on
  // the Option B path (SliceService.cpp checks its.vertices.empty() before
  // populating meshVertices and sets hasRealMesh=true only when non-empty). A
  // malformed vector returns empty so the renderer draws nothing (safer than
  // crashing on an out-of-bounds read).
  if (meshVertices.empty() || meshVertices.size() % 3 != 0)
    return verts;

  static constexpr float kGroundY = -0.04f;
  static constexpr float kColor[4] = {0.35f, 0.60f, 0.85f, 0.50f};

  const size_t vertCount = meshVertices.size() / 3;
  verts.reserve(int(vertCount));
  for (size_t i = 0; i < vertCount; ++i)
  {
    const float mx = meshVertices[i * 3 + 0];
    const float my = meshVertices[i * 3 + 1];
    const float mz = meshVertices[i * 3 + 2];
    // libslic3r (X right, Y into bed, Z up) -> Qt (X right, Y up, Z away).
    // Y in the captured mesh is "into the bed" (depth); AXES-ROT makes the
    // Qt Z axis point AWAY from the viewer for slic3r +Y (rotation mapping,
    // not the old mirror), so the swap is (mx, mz, -my). kGroundY anchors
    // the bed plane the same as Option A.
    const float p[3] = {mx, mz + kGroundY, -my};
    appendColoredVert(verts, p, kColor);
  }
  return verts;
}

// ===========================================================================
// buildBrushSphereVertices
//
// Phase 121 (PAINT-03/OV-05) - brush cursor sphere. UV-sphere (lat/long
// tessellation) for the translucent brush preview that follows the mouse while
// a paint gizmo is active. Mirrors the upstream GLGizmoPainterBase cursor
// sphere (GLGizmoPainterBase.hpp:231-234). The color is baked per-vertex so the
// caller switches left-button blue / right-button red / hover black.
// slices=16, stacks=12 -> 16*12*2 triangles = 384 triangles = 1152 verts.
// ===========================================================================
QVector<GizmoVertex>
GizmoGeometry::buildBrushSphereVertices(const QVector3D &center,
                                        float radius,
                                        const float color[4])
{
  QVector<GizmoVertex> verts;
  if (radius <= 0.f)
    return verts;

  const int slices = 16; // longitude segments
  const int stacks = 12; // latitude segments (pole-to-pole)
  const float cx = center.x();
  const float cy = center.y();
  const float cz = center.z();

  // Generate the lat/long vertex grid first, then emit two triangles per quad
  // (skipping degenerate quads at the poles where the longitude collapses).
  // This matches the canonical UV-sphere tessellation (same approach as the
  // upstream cursor sphere in GLGizmoPainterBase::render_cursor_sphere).
  auto vertexAt = [&](int stack, int slice) {
    // stack 0 = north pole, stack stacks = south pole.
    const float theta = float(M_PI) * float(stack) / float(stacks);   // [0, PI]
    const float phi = 2.f * float(M_PI) * float(slice) / float(slices); // [0, 2PI)
    const float sinT = std::sin(theta);
    float p[3] = {
        cx + radius * sinT * std::cos(phi),
        cy + radius * std::cos(theta),
        cz + radius * sinT * std::sin(phi),
    };
    return GizmoVertex{p[0], p[1], p[2], color[0], color[1], color[2], color[3]};
  };

  verts.reserve(slices * stacks * 6);
  for (int st = 0; st < stacks; ++st)
  {
    for (int sl = 0; sl < slices; ++sl)
    {
      // Four corners of the quad (counter-clockwise from bottom-left).
      const GizmoVertex v00 = vertexAt(st, sl);
      const GizmoVertex v10 = vertexAt(st, sl + 1);
      const GizmoVertex v11 = vertexAt(st + 1, sl + 1);
      const GizmoVertex v01 = vertexAt(st + 1, sl);
      // Two triangles per quad.
      verts.append(v00);
      verts.append(v10);
      verts.append(v11);
      verts.append(v00);
      verts.append(v11);
      verts.append(v01);
    }
  }
  return verts;
}

QVector<GizmoVertex>
GizmoGeometry::buildBrushCircleVertices(const QVector3D &center,
                                        const QVector3D &normal,
                                        float radius,
                                        const float color[4])
{
  QVector<GizmoVertex> verts;
  if (radius <= 0.f)
    return verts;

  QVector3D n = normal;
  if (n.lengthSquared() < 1e-8f)
    n = QVector3D(0.f, 1.f, 0.f);
  else
    n.normalize();

  const QVector3D ref = (std::abs(n.y()) < 0.9f)
      ? QVector3D(0.f, 1.f, 0.f)
      : QVector3D(1.f, 0.f, 0.f);
  const QVector3D tangent = QVector3D::crossProduct(ref, n).normalized();
  const QVector3D bitangent = QVector3D::crossProduct(n, tangent).normalized();
  const QVector3D origin = center + n * 0.05f;

  constexpr int kSegments = 32;
  verts.reserve(kSegments * 3);
  const GizmoVertex centerV{origin.x(), origin.y(), origin.z(),
                            color[0], color[1], color[2], color[3]};
  for (int i = 0; i < kSegments; ++i)
  {
    const float a0 = 2.f * float(M_PI) * float(i) / float(kSegments);
    const float a1 = 2.f * float(M_PI) * float(i + 1) / float(kSegments);
    const QVector3D p0 = origin + (tangent * std::cos(a0) + bitangent * std::sin(a0)) * radius;
    const QVector3D p1 = origin + (tangent * std::cos(a1) + bitangent * std::sin(a1)) * radius;
    verts.append(centerV);
    verts.append(GizmoVertex{p0.x(), p0.y(), p0.z(), color[0], color[1], color[2], color[3]});
    verts.append(GizmoVertex{p1.x(), p1.y(), p1.z(), color[0], color[1], color[2], color[3]});
  }
  return verts;
}

QVector<GizmoVertex>
GizmoGeometry::buildHeightRangeBandVertices(const QVector3D &boundsMin,
                                            const QVector3D &boundsMax,
                                            float yBot,
                                            float height,
                                            const float color[4])
{
  QVector<GizmoVertex> verts;
  if (height <= 0.f)
    return verts;

  constexpr float kPad = 0.6f;
  const float x0 = boundsMin.x() - kPad;
  const float x1 = boundsMax.x() + kPad;
  const float z0 = boundsMin.z() - kPad;
  const float z1 = boundsMax.z() + kPad;
  if (x1 <= x0 || z1 <= z0)
    return verts;

  const float y0 = yBot;
  const float y1 = yBot + height;
  auto emitQuad = [&](const QVector3D &a, const QVector3D &b,
                      const QVector3D &c, const QVector3D &d) {
    verts.append(GizmoVertex{a.x(), a.y(), a.z(), color[0], color[1], color[2], color[3]});
    verts.append(GizmoVertex{b.x(), b.y(), b.z(), color[0], color[1], color[2], color[3]});
    verts.append(GizmoVertex{c.x(), c.y(), c.z(), color[0], color[1], color[2], color[3]});
    verts.append(GizmoVertex{a.x(), a.y(), a.z(), color[0], color[1], color[2], color[3]});
    verts.append(GizmoVertex{c.x(), c.y(), c.z(), color[0], color[1], color[2], color[3]});
    verts.append(GizmoVertex{d.x(), d.y(), d.z(), color[0], color[1], color[2], color[3]});
  };

  verts.reserve(24);
  emitQuad({x0, y0, z0}, {x1, y0, z0}, {x1, y1, z0}, {x0, y1, z0});
  emitQuad({x1, y0, z0}, {x1, y0, z1}, {x1, y1, z1}, {x1, y1, z0});
  emitQuad({x1, y0, z1}, {x0, y0, z1}, {x0, y1, z1}, {x1, y1, z1});
  emitQuad({x0, y0, z1}, {x0, y0, z0}, {x0, y1, z0}, {x0, y1, z1});
  return verts;
}

void GizmoGeometry::resolvePaintStateColor(int state,
                                           const QVariantList &extruderColors,
                                           bool mmuMode,
                                           float out[4])
{
  // Gap-fragment preview marker (-3): amber in both Support and MMU modes.
  if (state == -3)
  {
    out[0] = 1.0f; out[1] = 0.9f; out[2] = 0.4f; out[3] = 1.0f;
    return;
  }
  // In MMU mode, states 1..16 map directly to configured extruder colors
  // (including Extruder 1 and 2 instead of hardcoding Support green/red).
  if (mmuMode && state >= 1 && state <= 16)
  {
    if (!extruderColors.isEmpty())
    {
      const int idx = (state - 1) % extruderColors.size();
      const QColor c(extruderColors.at(idx).toString());
      if (c.isValid())
      {
        out[0] = float(c.redF());
        out[1] = float(c.greenF());
        out[2] = float(c.blueF());
        out[3] = 1.0f;
        return;
      }
    }
    static constexpr float kFallbackMmu[4][3] = {
        {0.00f, 0.68f, 0.26f},
        {0.92f, 0.34f, 0.14f},
        {0.18f, 0.56f, 0.92f},
        {0.95f, 0.78f, 0.12f},
    };
    const int fi = (state - 1) % 4;
    out[0] = kFallbackMmu[fi][0];
    out[1] = kFallbackMmu[fi][1];
    out[2] = kFallbackMmu[fi][2];
    out[3] = 1.0f;
    return;
  }
  // Support / Seam mode: 1 = Enforcer (light green), 2 = Blocker (light red).
  if (state == 1)
  {
    out[0] = 0.5f; out[1] = 1.0f; out[2] = 0.5f; out[3] = 1.0f;
    return;
  }
  if (state == 2)
  {
    out[0] = 1.0f; out[1] = 0.5f; out[2] = 0.5f; out[3] = 1.0f;
    return;
  }
  if (state >= 3 && state <= 16 && !extruderColors.isEmpty())
  {
    const int idx = (state - 1) % extruderColors.size();
    const QColor c(extruderColors.at(idx).toString());
    if (c.isValid())
    {
      out[0] = float(c.redF());
      out[1] = float(c.greenF());
      out[2] = float(c.blueF());
      out[3] = 1.0f;
      return;
    }
  }
  out[0] = 0.7f; out[1] = 0.7f; out[2] = 0.7f; out[3] = 1.0f;
}

// ===========================================================================
// buildToolMarkerVertices
//
// Phase 238 (PREV-02) - 3D tool-position marker for the G-code preview.
// Port of the upstream sequential-view marker: the default stylized arrow
// stilized_arrow(16, /*tipRadius*/1.5f, /*tipHeight*/3.0f,
//                      /*stemRadius*/0.8f, /*stemHeight*/3.0f)
// (GCodeViewer.cpp:285-292) in white with alpha 0.5, flipped M_PI about X by
// set_world_position so the TIP touches the tracked position
// (GCodeViewer.cpp:295-299; Marker::render :306-330 draws it blended with
// depth-mask off). Here the flip is baked into the geometry: the apex sits at
// `position` and points DOWN, the cone widens upward to tipRadius across
// tipHeight, then a stem cylinder of stemRadius runs to tipHeight+stemHeight.
// Triangles only (16-sided cone + 16-sided open cylinder) -> translucent
// triangle pipeline in the renderer.
// ===========================================================================
QVector<GizmoVertex>
GizmoGeometry::buildToolMarkerVertices(const QVector3D &position)
{
  // Upstream stilized_arrow parameters (GCodeViewer.cpp:288).
  constexpr int kResolution = 16;
  constexpr float kTipRadius = 1.5f;
  constexpr float kTipHeight = 3.0f;
  constexpr float kStemRadius = 0.8f;
  constexpr float kStemHeight = 3.0f;
  // Upstream Marker::init color: white, 50% alpha.
  constexpr float kColor[4] = {1.0f, 1.0f, 1.0f, 0.5f};

  QVector<GizmoVertex> verts;
  verts.reserve(kResolution * 6 + kResolution * 6);

  const float px = position.x();
  const float py = position.y();
  const float pz = position.z();

  auto vertexAt = [&](float radius, float height, float angle) {
    return GizmoVertex{px + radius * std::cos(angle),
                       py + height,
                       pz + radius * std::sin(angle),
                       kColor[0], kColor[1], kColor[2], kColor[3]};
  };

  // Cone (flipped: apex at y=0 pointing down, base at y=+kTipHeight).
  for (int i = 0; i < kResolution; ++i)
  {
    const float a0 = 2.f * float(M_PI) * float(i) / float(kResolution);
    const float a1 = 2.f * float(M_PI) * float(i + 1) / float(kResolution);
    const GizmoVertex apex{px, py, pz, kColor[0], kColor[1], kColor[2], kColor[3]};
    verts.append(apex);
    verts.append(vertexAt(kTipRadius, kTipHeight, a0));
    verts.append(vertexAt(kTipRadius, kTipHeight, a1));
  }

  // Stem cylinder (open, from y=+kTipHeight to y=+kTipHeight+kStemHeight).
  for (int i = 0; i < kResolution; ++i)
  {
    const float a0 = 2.f * float(M_PI) * float(i) / float(kResolution);
    const float a1 = 2.f * float(M_PI) * float(i + 1) / float(kResolution);
    const GizmoVertex b0 = vertexAt(kStemRadius, kTipHeight, a0);
    const GizmoVertex b1 = vertexAt(kStemRadius, kTipHeight, a1);
    const GizmoVertex t0 = vertexAt(kStemRadius, kTipHeight + kStemHeight, a0);
    const GizmoVertex t1 = vertexAt(kStemRadius, kTipHeight + kStemHeight, a1);
    verts.append(b0);
    verts.append(b1);
    verts.append(t1);
    verts.append(b0);
    verts.append(t1);
    verts.append(t0);
  }
  return verts;
}

// ===========================================================================
// buildNozzleMarkerVertices (batch 4A)
//
// The realistic hotend silhouette that replaces the crude arrow marker. ONE
// static mesh at the scene origin (tip at (0,0,0), body along +Y) — the
// renderer moves it per frame through a model-offset UBO, never by
// rebuilding vertices. See the header comment for the part stack and the
// transform-only contract. All triangles face outward (CCW seen from
// outside) so the lit pipeline shades both sides correctly.
// ===========================================================================
void GizmoGeometry::buildNozzleMarkerVertices(QVector<GizmoVertex> &outVertices,
                                              QVector<float> &outNormals)
{
  outVertices.clear();
  outNormals.clear();

  // ── Part table (bottom -> top). Radius pair + Y span + color. ──────────
  // Brass: molten-brass nozzle tone; steel: brushed throat; nut: darker
  // steel; block: matte heater block (with the classic dark-silicone look).
  struct Part
  {
    float y0;
    float y1;
    float r0;
    float r1;
    int sides;         // 0 = box (heater block), else N-sided prism
    float color[4];
    int caps;          // bit 1 = bottom disc, bit 2 = top disc
  };
  constexpr float kAlpha = 0.55f;  // upstream marker blend (Marker::render)
  const Part parts[] = {
      // conical nozzle tip (brass); top disc closes the flange under the nut
      {0.0f, 2.2f, 0.0f, 1.4f, 24, {0.855f, 0.647f, 0.125f, kAlpha}, 2},
      // throat cylinder (steel)
      {2.2f, 4.2f, 1.0f, 1.0f, 20, {0.545f, 0.565f, 0.605f, kAlpha}, 0},
      // hex clamping nut (dark steel); bottom disc hides the throat junction
      {4.2f, 6.4f, 2.2f, 2.2f, 6, {0.290f, 0.306f, 0.342f, kAlpha}, 3},
      // heater block (box, matte dark)
      {6.4f, 8.4f, 2.5f, 2.0f, 0, {0.165f, 0.176f, 0.196f, kAlpha}, 0},
  };

  auto pushTri = [&outVertices, &outNormals](const float p0[3], const float n0[3],
                                             const float p1[3], const float n1[3],
                                             const float p2[3], const float n2[3],
                                             const float color[4]) {
    const float *positions[3] = {p0, p1, p2};
    const float *normals[3] = {n0, n1, n2};
    for (int k = 0; k < 3; ++k)
    {
      outVertices.append(GizmoVertex{positions[k][0], positions[k][1], positions[k][2],
                                     color[0], color[1], color[2], color[3]});
      outNormals.append(normals[k][0]);
      outNormals.append(normals[k][1]);
      outNormals.append(normals[k][2]);
    }
  };

  auto ringPoint = [](float radius, float angle, float y, float out[3]) {
    out[0] = radius * std::cos(angle);
    out[1] = y;
    out[2] = radius * std::sin(angle);
  };

  for (const Part &part : parts)
  {
    if (part.sides > 0)
    {
      const float twoPi = 2.f * float(M_PI);
      // Side surface: prism/cylinder frustum. For the cone (r0=0) the bottom
      // "ring" degenerates to the tip point and the normal tilts with the
      // slant. Winding verified against the outward normal via cross(b-a,
      // c-a): bottom(a0) -> top(a0) -> top(a1) and bottom(a0) -> top(a1) ->
      // bottom(a1) (the perimeter runs bottom(a0) -> top(a0) -> top(a1) ->
      // bottom(a1), NOT the angle-first order).
      for (int i = 0; i < part.sides; ++i)
      {
        const float a0 = twoPi * float(i) / float(part.sides);
        const float a1 = twoPi * float(i + 1) / float(part.sides);
        float p00[3], p01[3], p10[3], p11[3];
        ringPoint(part.r0, a0, part.y0, p00);
        ringPoint(part.r0, a1, part.y0, p01);
        ringPoint(part.r1, a0, part.y1, p10);
        ringPoint(part.r1, a1, part.y1, p11);

        const bool cone = part.r0 <= 0.f;
        // Outward normal of a cone frustum side: radial component scaled by
        // the slant drop, plus the vertical slope component.
        float n0[3], n1[3];
        if (cone)
        {
          const float height = part.y1 - part.y0;
          const float slope = part.r1 / height;
          const float invLen = 1.f / std::sqrt(1.f + slope * slope);
          const float mid = 0.5f * (a0 + a1);
          n0[0] = std::cos(mid) * invLen;
          n0[1] = -slope * invLen;
          n0[2] = std::sin(mid) * invLen;
          std::memcpy(n1, n0, sizeof(float) * 3);
        }
        else
        {
          // Flat-sided prism (hex nut): face normal bisects the two ring
          // angles; cylinders approximate the same with per-vertex radial.
          const float mid = 0.5f * (a0 + a1);
          n0[0] = std::cos(mid);
          n0[1] = 0.f;
          n0[2] = std::sin(mid);
          std::memcpy(n1, n0, sizeof(float) * 3);
        }

        pushTri(p00, n0, p10, n0, p11, n1, part.color);
        // The cone's bottom ring degenerates to the apex — the second quad
        // triangle would duplicate it (zero-area), so only the frustum emits
        // the closing triangle.
        if (!cone)
          pushTri(p00, n0, p11, n1, p01, n1, part.color);

        if (part.caps & 1)
        {
          // Bottom disc (normal -Y): (center, q_i, q_{i+1}) is CCW seen from
          // below (verified: cross points -Y).
          const float nDown[3] = {0.f, -1.f, 0.f};
          const float center[3] = {0.f, part.y0, 0.f};
          pushTri(center, nDown, p00, nDown, p01, nDown, part.color);
        }
        if (part.caps & 2)
        {
          // Top disc (normal +Y): (center, q_{i+1}, q_i) is CCW seen from
          // above (verified: cross points +Y).
          const float nUp[3] = {0.f, 1.f, 0.f};
          const float center[3] = {0.f, part.y1, 0.f};
          pushTri(center, nUp, p11, nUp, p10, nUp, part.color);
        }
      }
    }
    else
    {
      // Heater block: axis-aligned box (half extents from r0 = X/Z, r1 = Y).
      const float hx = part.r0;   // X half extent
      const float hz = part.r1;   // Z half extent
      const float y0 = part.y0;
      const float y1 = part.y1;
      const float corners[8][3] = {
          {-hx, y0, -hz}, {+hx, y0, -hz}, {+hx, y0, +hz}, {-hx, y0, +hz},
          {-hx, y1, -hz}, {+hx, y1, -hz}, {+hx, y1, +hz}, {-hx, y1, +hz},
      };
      auto face = [&](int a, int b, int c, int d, const float n[3]) {
        pushTri(corners[a], n, corners[b], n, corners[c], n, part.color);
        pushTri(corners[a], n, corners[c], n, corners[d], n, part.color);
      };
      // Outward faces (bottom cap sits on the nut; the nut's top disc closes
      // that junction, so only the +Y cap is emitted).
      const float nZm[3] = {0.f, 0.f, -1.f};
      const float nZp[3] = {0.f, 0.f, +1.f};
      const float nXm[3] = {-1.f, 0.f, 0.f};
      const float nXp[3] = {+1.f, 0.f, 0.f};
      const float nUp[3] = {0.f, 1.f, 0.f};
      face(1, 0, 4, 5, nZm);  // -Z
      face(3, 2, 6, 7, nZp);  // +Z
      face(0, 3, 7, 4, nXm);  // -X
      face(2, 1, 5, 6, nXp);  // +X
      face(4, 7, 6, 5, nUp);  // +Y
    }
  }
}

// ===========================================================================
// Batch 4B: graduated rotate dial (upstream GLGizmoRotate::render_scale).
// 72 fine 5-degree ticks around the ACTIVE ring plane; every 9th tick is
// the 45-degree major with the full ScaleLongTooth (0.1 * radius) extension,
// matching the coarse snap band the port's rotateSnapBand quantizes to.
// Ring-plane convention identical to buildRotateGizmoVertices: the base
// circle lies in XZ (x = r cos t, z = r sin t), then the per-axis remap
// (X ring -> YZ, Y ring -> XZ, Z ring -> XY).
// ===========================================================================
QVector<GizmoVertex>
GizmoGeometry::buildRotateDialVertices(int axis)
{
  QVector<GizmoVertex> verts;
  if (axis < 1 || axis > 3)
    return verts;

  constexpr int kSteps = 72;               // upstream ScaleStepsCount (5 deg)
  constexpr float kLongTooth = 0.1f;       // upstream ScaleLongTooth
  constexpr int kLongEvery = 9;            // 45-degree majors (5 deg * 9)
  const float twoPi = 2.f * float(M_PI);
  const float inR = kRotateMajorR;
  const float outShort = kRotateMajorR * (1.0f + 0.5f * kLongTooth);
  const float outLong = kRotateMajorR * (1.0f + kLongTooth);

  verts.reserve(kSteps * 2);
  for (int i = 0; i < kSteps; ++i)
  {
    const float theta = twoPi * float(i) / float(kSteps);
    const float cosT = std::cos(theta);
    const float sinT = std::sin(theta);
    const float outR = (i % kLongEvery == 0) ? outLong : outShort;
    float p0[3] = {cosT * inR, 0.0f, sinT * inR};
    float p1[3] = {cosT * outR, 0.0f, sinT * outR};
    const int ax = axis - 1;
    // Same plane remap as the rotate ring builder.
    if (ax == 0) { std::swap(p0[0], p0[1]); std::swap(p1[0], p1[1]); }
    else if (ax == 2) { std::swap(p0[1], p0[2]); std::swap(p1[1], p1[2]); }
    const float color[4] = {
        kDialTickColorRGBA[0], kDialTickColorRGBA[1],
        kDialTickColorRGBA[2], kDialTickColorRGBA[3]};
    appendColoredVert(verts, p0, color);
    appendColoredVert(verts, p1, color);
  }
  return verts;
}

// ===========================================================================
// Batch 4B: swept-angle sector fan (upstream render_angle_arc,
// AngleResolution = 64). CCW sweep from startAngle to endAngle at `radius`
// in the ACTIVE ring plane; translucent amber fan (kSweepSectorColorRGBA).
// ===========================================================================
QVector<GizmoVertex>
GizmoGeometry::buildRotateSweepSectorVertices(int axis, float startAngle,
                                              float endAngle, float radius,
                                              int segments)
{
  QVector<GizmoVertex> verts;
  if (axis < 1 || axis > 3 || radius <= 0.0f || segments < 1)
    return verts;

  float sweep = std::fmod(endAngle - startAngle, 2.f * float(M_PI));
  if (sweep <= 1e-6f)
    sweep += 2.f * float(M_PI);
  const int ax = axis - 1;
  const float color[4] = {
      kSweepSectorColorRGBA[0], kSweepSectorColorRGBA[1],
      kSweepSectorColorRGBA[2], kSweepSectorColorRGBA[3]};

  verts.reserve(segments * 3);
  const GizmoVertex center{0.f, 0.f, 0.f, color[0], color[1], color[2], color[3]};
  auto pointAt = [&](float theta) {
    float p[3] = {std::cos(theta) * radius, 0.0f, std::sin(theta) * radius};
    if (ax == 0) std::swap(p[0], p[1]);
    else if (ax == 2) std::swap(p[1], p[2]);
    return GizmoVertex{p[0], p[1], p[2], color[0], color[1], color[2], color[3]};
  };
  for (int s = 0; s < segments; ++s)
  {
    const float t0 = startAngle + sweep * float(s) / float(segments);
    const float t1 = startAngle + sweep * float(s + 1) / float(segments);
    verts.append(center);
    verts.append(pointAt(t0));
    verts.append(pointAt(t1));
  }
  return verts;
}

// ===========================================================================
// Batch 4B: radius spoke from the gizmo center to the ring at `angle`, plus
// the trailing arc back to startAngle when the drag has swept (upstream
// render_radius). Line pairs in the ACTIVE ring plane.
// ===========================================================================
QVector<GizmoVertex>
GizmoGeometry::buildRotateSpokeVertices(int axis, float angle, float startAngle,
                                        float radius)
{
  QVector<GizmoVertex> verts;
  if (axis < 1 || axis > 3 || radius <= 0.0f)
    return verts;

  const int ax = axis - 1;
  const float color[4] = {
      kDialTickColorRGBA[0], kDialTickColorRGBA[1],
      kDialTickColorRGBA[2], kDialTickColorRGBA[3]};
  auto emitLine = [&verts, &color, ax](float t0, float r0, float t1, float r1) {
    float p0[3] = {std::cos(t0) * r0, 0.0f, std::sin(t0) * r0};
    float p1[3] = {std::cos(t1) * r1, 0.0f, std::sin(t1) * r1};
    if (ax == 0) { std::swap(p0[0], p0[1]); std::swap(p1[0], p1[1]); }
    else if (ax == 2) { std::swap(p0[1], p0[2]); std::swap(p1[1], p1[2]); }
    appendColoredVert(verts, p0, color);
    appendColoredVert(verts, p1, color);
  };

  // Center -> cursor spoke.
  emitLine(0.0f, 0.0f, angle, radius);
  // Trailing arc from the drag start to the current angle (both directions
  // covered by sampling the CCW sweep; identical to the sector outline).
  constexpr int kArcSegs = 16;
  float sweep = std::fmod(angle - startAngle, 2.f * float(M_PI));
  if (sweep <= 1e-6f)
    sweep += 2.f * float(M_PI);
  for (int s = 0; s < kArcSegs; ++s)
  {
    const float t0 = startAngle + sweep * float(s) / float(kArcSegs);
    const float t1 = startAngle + sweep * float(s + 1) / float(kArcSegs);
    emitLine(t0, radius, t1, radius);
  }
  return verts;
}

// ===========================================================================
// Batch 4B: Emboss placement frame (upstream GLGizmoEmboss draws the active
// text volume's 3D bounding frame). 12 box edges = 24 line vertices in the
// scene frame bounds the caller passes (batch-union AABB already carries
// the AXES-ROT mapping), white with a slight translucency so the frame
// reads as an overlay without hiding the volume.
// ===========================================================================
QVector<GizmoVertex>
GizmoGeometry::buildEmbossFrameVertices(const QVector3D &boundsMin,
                                        const QVector3D &boundsMax)
{
  QVector<GizmoVertex> verts;
  const float x0 = boundsMin.x(), y0 = boundsMin.y(), z0 = boundsMin.z();
  const float x1 = boundsMax.x(), y1 = boundsMax.y(), z1 = boundsMax.z();
  if (x1 <= x0 || y1 <= y0 || z1 <= z0)
    return verts;

  constexpr float kFrameColor[4] = {1.0f, 1.0f, 1.0f, 0.85f};
  const float c[8][3] = {
      {x0, y0, z0}, {x1, y0, z0}, {x1, y1, z0}, {x0, y1, z0},
      {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1},
  };
  // 12 edges of the box.
  const int edges[12][2] = {
      {0, 1}, {1, 2}, {2, 3}, {3, 0}, // bottom ring
      {4, 5}, {5, 6}, {6, 7}, {7, 4}, // top ring
      {0, 4}, {1, 5}, {2, 6}, {3, 7}, // pillars
  };
  verts.reserve(24);
  for (const auto &e : edges)
  {
    appendColoredVert(verts, c[e[0]], kFrameColor);
    appendColoredVert(verts, c[e[1]], kFrameColor);
  }
  return verts;
}
