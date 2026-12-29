// GizmoGeometryTests - snapshot tests pinning the vertex counts, per-axis
// colors, bounding ranges, and offset metadata of the three gizmo geometry
// builders (Phase 66, GGEO-01/02/03).
//
// These pin the layout so Phase 67 (RHI state wiring) and Phase 68 (RHI
// rendering) can consume the same vertices via QRhi without re-deriving the
// counts/offsets. If any snapshot drifts, the change is intentional and the
// expected values here should be updated to match.
//
// AUTOMOC caveat (single-file QtTest, see tests/GizmoMathTests.cpp:1-10):
// after editing private slots here, delete
// build/GizmoGeometryTests_autogen/timestamp before any incremental rebuild,
// or re-run cmake configure (the canonical verify script does this).

#include <QtTest>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QMatrix4x4>
#include <QVector>
#include <QVector3D>

#include "core/rendering/CutPlaneFrame.h"
#include "core/rendering/GizmoGeometry.h"
#include "core/rendering/GizmoMath.h"
#include "core/rendering/GizmoVertex.h"

#include <cmath>
#include <cfloat>

namespace
{
  QByteArray msg(const char *fmt, int a = 0, int b = 0, int c = 0)
  {
    return QString::asprintf(fmt, a, b, c).toLocal8Bit();
  }

  QByteArray msgF(const char *fmt, float a = 0.f, float b = 0.f, float c = 0.f)
  {
    return QString::asprintf(fmt, double(a), double(b), double(c)).toLocal8Bit();
  }

  bool approx(float a, float b, float eps = 1e-4f) { return std::abs(a - b) <= eps; }

  // Returns true if the vertex color matches kAxisColorRGB[axis] with alpha 1.
  bool colorMatchesAxis(const GizmoVertex &v, int axis)
  {
    const float *rgb = GizmoGeometry::kAxisColorRGB[axis];
    return approx(v.r, rgb[0]) && approx(v.g, rgb[1]) &&
           approx(v.b, rgb[2]) && approx(v.a, 1.0f);
  }
}

class GizmoGeometryTests final : public QObject
{
  Q_OBJECT

private slots:
  void initTestCase();

  // Move gizmo
  void testMoveGizmoVertexCount();
  void testMoveGizmoAxisColors();
  void testMoveGizmoBoundingBox();
  void testMoveGizmoHasNegativePerpendicularCoords();
  void testMoveGizmoOffsets();

  // Rotate gizmo
  void testRotateGizmoVertexCount();
  void testRotateGizmoAxisColors();
  void testRotateGizmoBoundingBox();
  void testRotateGizmoOffsets();

  // Scale gizmo
  void testScaleGizmoVertexCount();
  void testScaleGizmoAxisColors();
  void testScaleGizmoBoundingBox();
  void testScaleGizmoOffsets();
  // Batch 4B: negative-axis + corner handles, rotate dial/sector, emboss frame
  void testScaleGizmoNegativeAndCornerHandles();
  void testRotateDialTicksAndSweepSector();
  void testEmbossFrameVertices();

  // Sidebar transform hints
  void testSidebarPositionHintsUseWorldAxes();
  void testSidebarScaleHintsUseWorldAxes();
  void testSidebarRotationHintsUseWorldPlanes();
  void testSidebarHintLocalAxisOrientation();

  // Cut plane + wipe tower
  void testCutPlaneGeometry();
  void testCutPlaneAxisColors();
  void testCutPlaneFrameCenterRelativeOnArbitraryBounds();
  void cutPlaneSceneFrameMatchesPlacementPlaneMath();
  void cutPlaneTiltMatrixMatchesSlic3rEulerConjugation();
  void cutPlaneDragMovesRealCutPlane();
  void testWipeTowerGeometry();
  void testWipeTowerRejectsInvalidDimensions();

  // Shared color constants
  void testAxisColorConstants();

  // Paint overlay state colors + Circle/HeightRange cursors (Batch 2B)
  void testPaintStateColorMmuUsesExtruderColorsFor1And2();
  void testBrushCircleAndHeightRangeBandGeometry();

  // Batch 4A: sequential-view nozzle toolhead (static origin mesh +
  // transform-only move contract).
  void testNozzleMarkerOriginAnchoredMesh();
  void testNozzleMarkerOutwardNormals();
};

void GizmoGeometryTests::initTestCase()
{
  // Sanity: the builders must be callable without any GL/RHI context.
  QVERIFY(GizmoGeometry::buildMoveGizmoVertices().size() > 0);
  QVERIFY(GizmoGeometry::buildRotateGizmoVertices().size() > 0);
  QVERIFY(GizmoGeometry::buildScaleGizmoVertices().size() > 0);
}

// ===========================================================================
// Move gizmo
// ===========================================================================

void GizmoGeometryTests::testMoveGizmoVertexCount()
{
  auto verts = GizmoGeometry::buildMoveGizmoVertices();
  QCOMPARE(verts.size(), 114);
}

void GizmoGeometryTests::testMoveGizmoAxisColors()
{
  auto verts = GizmoGeometry::buildMoveGizmoVertices();
  QCOMPARE(verts.size(), 114);
  // 3 axes x 38 verts each: [0..37]=X, [38..75]=Y, [76..113]=Z.
  for (int i = 0; i < 114; ++i)
  {
    int axis = i / 38;
    QVERIFY2(colorMatchesAxis(verts[i], axis),
             msg("move vert %d has wrong color for axis %d (i=%d)", i, axis, 0));
  }
}

void GizmoGeometryTests::testMoveGizmoBoundingBox()
{
  auto verts = GizmoGeometry::buildMoveGizmoVertices();
  float minxyz[3] = {FLT_MAX, FLT_MAX, FLT_MAX};
  float maxxyz[3] = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
  for (const auto &v : verts)
  {
    float coords[3] = {v.x, v.y, v.z};
    for (int k = 0; k < 3; ++k)
    {
      if (coords[k] < minxyz[k]) minxyz[k] = coords[k];
      if (coords[k] > maxxyz[k]) maxxyz[k] = coords[k];
    }
  }
  // Each axis spans [0, 1.0] on its own coordinate (shaft 0->0.78, cone tip 1.0).
  // Perpendicular cone-base coords span [-0.055, 0.055]. The origin (0,0,0) is
  // shared by all three axis shafts, so the global min on each coordinate is
  // at most 0 (origin) and at least -0.055 (perpendicular cone radius from
  // the OTHER two axes' cones). Assert the global min is within [-0.06, 0.01]
  // and the global max is ~1.0 (cone tip on the active axis).
  for (int k = 0; k < 3; ++k)
  {
    QVERIFY2(approx(maxxyz[k], 1.0f, 1e-3f),
             msgF("axis coord max should be ~1.0 (cone tip), got %f", maxxyz[k], 0, 0));
    QVERIFY2(minxyz[k] >= -0.06f && minxyz[k] <= 0.01f,
             msgF("axis coord min should be in [-0.06, 0.01] (origin or -cone radius), got %f", minxyz[k], 0, 0));
  }
}

void GizmoGeometryTests::testMoveGizmoHasNegativePerpendicularCoords()
{
  // The Y-axis cone verts (indices 38-75) carry negative X (e.g. -0.02750,
  // -0.05500) since X is a perpendicular axis for the Y shaft. Same for
  // Z-axis cone verts carrying negative X/Y. This explicitly counts negative
  // entries per coordinate to confirm the perpendicular cone radius is real.
  auto verts = GizmoGeometry::buildMoveGizmoVertices();
  QCOMPARE(verts.size(), 114);
  int negX = 0, negY = 0, negZ = 0;
  for (const auto &v : verts)
  {
    if (v.x < -1e-5f) ++negX;
    if (v.y < -1e-5f) ++negY;
    if (v.z < -1e-5f) ++negZ;
  }
  // Each axis has 12 negative-perpendicular verts (cone base radius spans
  // both sides). X is perpendicular for Y and Z axes -> ~24 negX. Same for
  // Y and Z. Assert >= 10 each (loose lower bound to allow for indexing
  // variance).
  QVERIFY2(negX >= 10, msg("expected >=10 verts with negative X (Y/Z cone radius), got %d", negX, 0, 0));
  QVERIFY2(negY >= 10, msg("expected >=10 verts with negative Y (X/Z cone radius), got %d", negY, 0, 0));
  QVERIFY2(negZ >= 10, msg("expected >=10 verts with negative Z (X/Y cone radius), got %d", negZ, 0, 0));
}

void GizmoGeometryTests::testMoveGizmoOffsets()
{
  GizmoGeometryOffsets offsets;
  auto verts = GizmoGeometry::buildMoveGizmoVertices(&offsets);
  QCOMPARE(verts.size(), 114);
  // shaftBase[ax] = ax*38; coneBase[ax] = ax*38 + 2 (matches GL lines 1061-1066).
  QCOMPARE(offsets.shaftBase[0], 0);
  QCOMPARE(offsets.coneBase[0], 2);
  QCOMPARE(offsets.shaftBase[1], 38);
  QCOMPARE(offsets.coneBase[1], 40);
  QCOMPARE(offsets.shaftBase[2], 76);
  QCOMPARE(offsets.coneBase[2], 78);
  QCOMPARE(offsets.shaftVertCount, 2);
  QCOMPARE(offsets.coneVertCount, 36);
}

// ===========================================================================
// Rotate gizmo
// ===========================================================================

void GizmoGeometryTests::testRotateGizmoVertexCount()
{
  QFile geometrySource(QDir(QStringLiteral(QT_TESTCASE_SOURCEDIR)).filePath(
      QStringLiteral("src/core/rendering/GizmoGeometry.cpp")));
  QVERIFY2(geometrySource.open(QIODevice::ReadOnly | QIODevice::Text),
           "Unable to read GizmoGeometry.cpp");
  const QString source = QString::fromUtf8(geometrySource.readAll());
  QVERIFY2(source.contains(QStringLiteral("verts.reserve(3 * kRotateVertsPerRing);")),
           "Rotate gizmo reserve must use vertex count, not byte count");
  QVERIFY2(!source.contains(QStringLiteral("kRotateVertsPerRing * int(sizeof(GizmoVertex))")),
           "Rotate gizmo reserve must not multiply the vertex count by sizeof(GizmoVertex)");

  auto verts = GizmoGeometry::buildRotateGizmoVertices();
  // 3 rings x 48 segments x 6 sides x 6 verts = 5184.
  QCOMPARE(verts.size(), 5184);
}

void GizmoGeometryTests::testRotateGizmoAxisColors()
{
  auto verts = GizmoGeometry::buildRotateGizmoVertices();
  QCOMPARE(verts.size(), 5184);
  const int perRing = 5184 / 3; // 1728
  for (int i = 0; i < 5184; ++i)
  {
    int ring = i / perRing;
    QVERIFY2(colorMatchesAxis(verts[i], ring),
             msg("rotate vert %d has wrong color for ring %d (i=%d)", i, ring, 0));
  }
}

void GizmoGeometryTests::testRotateGizmoBoundingBox()
{
  auto verts = GizmoGeometry::buildRotateGizmoVertices();
  float maxAbs = 0.f;
  for (const auto &v : verts)
  {
    maxAbs = std::max(maxAbs, std::abs(v.x));
    maxAbs = std::max(maxAbs, std::abs(v.y));
    maxAbs = std::max(maxAbs, std::abs(v.z));
  }
  // majorR + minorR = 0.7 + 0.035 = 0.735.
  QVERIFY2(maxAbs <= 0.74f,
           msgF("rotate max coord magnitude should be <= 0.74 (majorR+minorR=0.735), got %f", maxAbs, 0, 0));
  QVERIFY2(maxAbs >= 0.73f,
           msgF("rotate max coord magnitude should be >= 0.73 (ring reaches majorR+minorR), got %f", maxAbs, 0, 0));
}

void GizmoGeometryTests::testRotateGizmoOffsets()
{
  GizmoGeometryOffsets offsets;
  auto verts = GizmoGeometry::buildRotateGizmoVertices(&offsets);
  QCOMPARE(verts.size(), 5184);
  QCOMPARE(offsets.ringBase[0], 0);
  QCOMPARE(offsets.ringBase[1], 1728);
  QCOMPARE(offsets.ringBase[2], 3456);
  QCOMPARE(offsets.ringVertCount, 1728);
}

// ===========================================================================
// Scale gizmo
// ===========================================================================

void GizmoGeometryTests::testScaleGizmoVertexCount()
{
  auto verts = GizmoGeometry::buildScaleGizmoVertices();
  // Batch 4B: 3 axes x (2 shaft + 36 box + 36 -axis box) = 222
  // + 4 uniform corner handles x 36 = 144. Total 366.
  QCOMPARE(verts.size(), 366);
}

void GizmoGeometryTests::testScaleGizmoAxisColors()
{
  auto verts = GizmoGeometry::buildScaleGizmoVertices();
  QCOMPARE(verts.size(), 366);
  const int perAxis = 74; // 2 shaft + 36 box + 36 neg box
  for (int i = 0; i < 3 * perAxis; ++i)
  {
    int axis = i / perAxis;
    QVERIFY2(colorMatchesAxis(verts[i], axis),
             msg("scale vert %d has wrong color for axis %d (i=%d)", i, axis, 0));
  }
  // The 4 uniform corner handles carry the GRABBER_UNIFORM cyan.
  const int cornerBase = 3 * perAxis;
  for (int i = cornerBase; i < cornerBase + 4 * 36; ++i)
  {
    QVERIFY2(verts[i].r == GizmoGeometry::kScaleCornerColorRGB[0]
                 && verts[i].g == GizmoGeometry::kScaleCornerColorRGB[1]
                 && verts[i].b == GizmoGeometry::kScaleCornerColorRGB[2],
             msg("corner vert %d has wrong uniform color", i, 0, 0));
  }
}

void GizmoGeometryTests::testScaleGizmoBoundingBox()
{
  auto verts = GizmoGeometry::buildScaleGizmoVertices();
  float minxyz[3] = {FLT_MAX, FLT_MAX, FLT_MAX};
  float maxxyz[3] = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
  for (const auto &v : verts)
  {
    float coords[3] = {v.x, v.y, v.z};
    for (int k = 0; k < 3; ++k)
    {
      if (coords[k] < minxyz[k]) minxyz[k] = coords[k];
      if (coords[k] > maxxyz[k]) maxxyz[k] = coords[k];
    }
  }
  // Box handle center is at 0.78 along the axis, box size 0.08, so the box
  // extends to 0.78 + 0.04 = 0.82 on the active axis. Shaft goes 0 -> 0.7.
  // Batch 4B: the mirrored -axis handles (at -0.78) and the bed-plane corner
  // handles ((+-0.78, 0, +-0.78)) make every coordinate span symmetric:
  // [-0.82, 0.82] on X and Z, [-0.04, 0.82] on Y (no -Y handle on the bed
  // plane corners, only the -Y axis handle).
  for (int k = 0; k < 3; ++k)
  {
    QVERIFY2(approx(maxxyz[k], 0.82f, 1e-3f),
             msgF("scale axis %d max should be ~0.82 (boxCenter+boxSize/2), got %f", maxxyz[k], 0, 0));
  }
  QVERIFY2(approx(minxyz[0], -0.82f, 1e-3f),
           msgF("scale min X should be ~-0.82 (mirrored -X handle), got %f", minxyz[0], 0, 0));
  QVERIFY2(approx(minxyz[2], -0.82f, 1e-3f),
           msgF("scale min Z should be ~-0.82 (mirrored -Z handle), got %f", minxyz[2], 0, 0));
}

void GizmoGeometryTests::testScaleGizmoOffsets()
{
  GizmoGeometryOffsets offsets;
  auto verts = GizmoGeometry::buildScaleGizmoVertices(&offsets);
  QCOMPARE(verts.size(), 366);
  // Per axis: 74 verts (2 shaft + 36 box + 36 -axis box). shaftBase[ax]=ax*74,
  // boxBase[ax]=ax*74+2, negBoxBase[ax]=ax*74+38; corners start after 222.
  QCOMPARE(offsets.shaftBase[0], 0);
  QCOMPARE(offsets.boxBase[0], 2);
  QCOMPARE(offsets.negBoxBase[0], 38);
  QCOMPARE(offsets.shaftBase[1], 74);
  QCOMPARE(offsets.boxBase[1], 76);
  QCOMPARE(offsets.negBoxBase[1], 112);
  QCOMPARE(offsets.shaftBase[2], 148);
  QCOMPARE(offsets.boxBase[2], 150);
  QCOMPARE(offsets.negBoxBase[2], 186);
  QCOMPARE(offsets.cornerBase[0], 222);
  QCOMPARE(offsets.cornerBase[1], 258);
  QCOMPARE(offsets.cornerBase[2], 294);
  QCOMPARE(offsets.cornerBase[3], 330);
  QCOMPARE(offsets.shaftVertCount, 2);
  QCOMPARE(offsets.boxVertCount, 36);
  QCOMPARE(offsets.negBoxVertCount, 36);
  QCOMPARE(offsets.cornerVertCount, 36);
}

// ===========================================================================
// Batch 4B: negative-axis + corner scale handles, rotate dial/sector/spoke,
// Emboss frame
// ===========================================================================

void GizmoGeometryTests::testScaleGizmoNegativeAndCornerHandles()
{
  GizmoGeometryOffsets offsets;
  auto verts = GizmoGeometry::buildScaleGizmoVertices(&offsets);
  // Box handles are 0.08 cubes centered at +-0.78; verify each handle's
  // coordinate EXTENTS (exact, unlike a triangle-soup vertex mean which
  // carries the face-triangulation weighting bias).
  auto boundsAt = [&](int base, float out[2][3]) {
    float lo[3] = {FLT_MAX, FLT_MAX, FLT_MAX};
    float hi[3] = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
    for (int i = base; i < base + offsets.boxVertCount; ++i) {
      const float p[3] = {verts[i].x, verts[i].y, verts[i].z};
      for (int k = 0; k < 3; ++k) {
        lo[k] = std::min(lo[k], p[k]);
        hi[k] = std::max(hi[k], p[k]);
      }
    }
    out[0][0] = lo[0]; out[0][1] = lo[1]; out[0][2] = lo[2];
    out[1][0] = hi[0]; out[1][1] = hi[1]; out[1][2] = hi[2];
  };
  auto checkBox = [&](int base, const float center[3], const char *what) {
    float b[2][3];
    boundsAt(base, b);
    Q_UNUSED(what);
    for (int k = 0; k < 3; ++k) {
      QVERIFY2(std::abs(b[0][k] - (center[k] - 0.04f)) < 1e-4f
                   && std::abs(b[1][k] - (center[k] + 0.04f)) < 1e-4f,
               msg("handle extent mismatch on axis %d", k, 0, 0));
    }
  };
  const float negCenters[3][3] = {{-0.78f, 0.f, 0.f}, {0.f, -0.78f, 0.f}, {0.f, 0.f, -0.78f}};
  for (int ax = 0; ax < 3; ++ax)
    checkBox(offsets.negBoxBase[ax], negCenters[ax], "-axis handle");
  // 4 uniform corners at (+-0.78, 0, +-0.78) on the bed plane.
  const float cornerCenters[4][3] = {
      {-0.78f, 0.f, -0.78f}, {0.78f, 0.f, -0.78f},
      {0.78f, 0.f, 0.78f}, {-0.78f, 0.f, 0.78f}};
  for (int i = 0; i < 4; ++i)
    checkBox(offsets.cornerBase[i], cornerCenters[i], "uniform corner handle");
}

void GizmoGeometryTests::testRotateDialTicksAndSweepSector()
{
  // 72 fine 5-degree ticks; every 9th (45-degree) tick is the long major.
  // Axis 3 = Z ring (gizmo axis ids 1=X/2=Y/3=Z), whose ring plane is XY.
  const auto dial = GizmoGeometry::buildRotateDialVertices(3);
  QCOMPARE(dial.size(), 72 * 2);
  int longTicks = 0;
  float maxExtent = 0.f;
  for (int i = 0; i < 72; ++i) {
    const float r0 = std::hypot(dial[i * 2].x, dial[i * 2].y);
    const float r1 = std::hypot(dial[i * 2 + 1].x, dial[i * 2 + 1].y);
    QVERIFY2(std::abs(r0 - 0.7f) < 1e-3f, "tick inner radius must be the ring radius");
    maxExtent = std::max(maxExtent, r1);
    if (i % 9 == 0)
      ++longTicks;
  }
  QCOMPARE(longTicks, 8);
  // 45-degree majors extend 0.1*R beyond the ring; short ticks 0.05*R.
  QVERIFY2(std::abs(maxExtent - 0.7f * 1.1f) < 1e-3f,
           "major tick must carry the full 0.1R tooth");
  // All dial vertices stay in the ring plane (Z ring -> XY, z == 0).
  for (const auto &v : dial)
    QVERIFY2(std::abs(v.z) < 1e-6f, "Z-ring dial ticks must lie in the XY plane");

  // Swept-angle sector: a non-zero drag delta fans center->arc triangles.
  const auto sector = GizmoGeometry::buildRotateSweepSectorVertices(
      3, 0.0f, float(M_PI) / 2.0f, 0.7f, 64);
  QCOMPARE(sector.size(), 64 * 3);
  // First vertex of every fan triangle is the gizmo center.
  for (int t = 0; t < 64; ++t)
    QVERIFY2(std::abs(sector[t * 3].x) < 1e-6f
                 && std::abs(sector[t * 3].y) < 1e-6f,
             "sector fan must be anchored at the gizmo center");
  // The last arc vertex sits at the swept end angle (90 degrees: +Y).
  const auto &last = sector[64 * 3 - 1];
  QVERIFY2(std::abs(last.x) < 1e-3f && std::abs(last.y - 0.7f) < 1e-3f,
           "sector must sweep to the requested end angle");
  // A zero delta returns an empty sector (no 360-degree flash on drag start).
  const auto zeroSector = GizmoGeometry::buildRotateSweepSectorVertices(3, 1.0f, 1.0f, 0.7f, 8);
  QCOMPARE(zeroSector.size(), 0);

  // A negative drag draws the minor negative arc instead of wrapping to +345 deg.
  const auto negSector = GizmoGeometry::buildRotateSweepSectorVertices(
      3, 0.0f, -float(M_PI) / 4.0f, 0.7f, 16);
  QCOMPARE(negSector.size(), 16 * 3);
  for (int i = 0; i < negSector.size(); ++i)
    QVERIFY2(negSector[i].y <= 1e-5f,
             "negative sweep from 0 to -pi/4 must stay in the negative-Y half-plane");
  const auto &negLast = negSector[16 * 3 - 1];
  const float expectedCoord = 0.7f * std::sqrt(0.5f);
  QVERIFY2(approx(negLast.x, expectedCoord, 1e-3f)
               && approx(negLast.y, -expectedCoord, 1e-3f),
           "negative sweep must terminate at -pi/4");

  // Radius spoke: center->ring pair + the 16-segment trailing arc when swept,
  // or center->ring pair only when delta is zero.
  const auto spoke = GizmoGeometry::buildRotateSpokeVertices(3, 0.5f, 0.0f, 0.7f);
  QCOMPARE(spoke.size(), 2 * (1 + 16));
  const auto zeroSpoke = GizmoGeometry::buildRotateSpokeVertices(3, 1.0f, 1.0f, 0.7f);
  QCOMPARE(zeroSpoke.size(), 2);
  const auto negSpoke = GizmoGeometry::buildRotateSpokeVertices(
      3, -float(M_PI) / 4.0f, 0.0f, 0.7f);
  QCOMPARE(negSpoke.size(), 2 * (1 + 16));
  for (int i = 2; i < negSpoke.size(); ++i)
    QVERIFY2(negSpoke[i].y <= 1e-5f,
             "negative spoke trailing arc must stay in the negative-Y half-plane");
}

void GizmoGeometryTests::testEmbossFrameVertices()
{
  const auto frame = GizmoGeometry::buildEmbossFrameVertices(
      QVector3D(-1.f, 0.f, -2.f), QVector3D(1.f, 3.f, 2.f));
  QCOMPARE(frame.size(), 24); // 12 edges x 2
  float minX = FLT_MAX, maxX = -FLT_MAX;
  float minY = FLT_MAX, maxY = -FLT_MAX;
  float minZ = FLT_MAX, maxZ = -FLT_MAX;
  for (const auto &v : frame) {
    minX = std::min(minX, v.x); maxX = std::max(maxX, v.x);
    minY = std::min(minY, v.y); maxY = std::max(maxY, v.y);
    minZ = std::min(minZ, v.z); maxZ = std::max(maxZ, v.z);
  }
  QVERIFY2(approx(minX, -1.f, 1e-5f) && approx(maxX, 1.f, 1e-5f)
               && approx(minY, 0.f, 1e-5f) && approx(maxY, 3.f, 1e-5f)
               && approx(minZ, -2.f, 1e-5f) && approx(maxZ, 2.f, 1e-5f),
           "emboss frame must hug the requested bounds");
  // Degenerate bounds produce no frame.
  QVERIFY(GizmoGeometry::buildEmbossFrameVertices(
      QVector3D(0, 0, 0), QVector3D(0, 0, 0)).isEmpty());
}

// ===========================================================================
// Sidebar transform hints
// ===========================================================================

void GizmoGeometryTests::testSidebarPositionHintsUseWorldAxes()
{
  const std::pair<QString, QVector3D> cases[] = {
      {QStringLiteral("position_x"), QVector3D(1.f, 0.f, 0.f)},
      {QStringLiteral("position_y"), QVector3D(0.f, 1.f, 0.f)},
      {QStringLiteral("position_z"), QVector3D(0.f, 0.f, 1.f)}};
  for (const auto &caseData : cases)
  {
    const auto verts = GizmoGeometry::buildSidebarHintVertices(caseData.first);
    QCOMPARE(verts.size(), 36);
    float best = -FLT_MAX;
    QVector3D tip;
    for (const auto &v : verts)
    {
      const QVector3D p(v.x, v.y, v.z);
      const float along = QVector3D::dotProduct(p, caseData.second);
      if (along > best)
      {
        best = along;
        tip = p;
      }
    }
    QVERIFY2(best > 0.99f,
             "sidebar position hint must point along its named world axis");
    QVERIFY2(std::abs(tip.x() - caseData.second.x() * best) < 0.08f
                 && std::abs(tip.y() - caseData.second.y() * best) < 0.08f
                 && std::abs(tip.z() - caseData.second.z() * best) < 0.08f,
             "sidebar position hint tip must not retain a second axis rotation");
  }
}

void GizmoGeometryTests::testSidebarScaleHintsUseWorldAxes()
{
  // scale_x = forward arrow on +X at [5,6] plus the upstream reverse arrow
  // T(-5Y)*Rz(PI), which lands on [4,5] pointing back at the center.
  const auto verts = GizmoGeometry::buildSidebarHintVertices(QStringLiteral("scale_x"), false);
  QCOMPARE(verts.size(), 72);
  float minX = FLT_MAX;
  float maxX = -FLT_MAX;
  for (const auto &v : verts)
  {
    minX = std::min(minX, v.x);
    maxX = std::max(maxX, v.x);
  }
  // scale_x = opposed arrow pair bracketing the center: the upstream
  // T(+5Y) forward arrow lands on [5,6] and the T(-5Y)*Rz(PI) reverse
  // arrow lands on [-6,-5] (Rz flips the shifted arrow to the far side).
  QVERIFY2(minX > -6.1f && minX < -5.9f,
           "scale_x reverse arrow must reach the -5 offset");
  QVERIFY2(maxX > 5.9f && maxX < 6.1f,
           "scale_x forward arrow must reach the +5 offset plus cone tip");
}

void GizmoGeometryTests::testSidebarRotationHintsUseWorldPlanes()
{
  // rotation_x curved arrows rotate AROUND X, i.e. they lie in the YZ plane:
  // the X extent is only the ring tube thickness, while Y/Z span the ring.
  const auto verts = GizmoGeometry::buildSidebarHintVertices(QStringLiteral("rotation_x"));
  QCOMPARE(verts.size(), 3456);
  float minX = FLT_MAX;
  float maxX = -FLT_MAX;
  float minY = FLT_MAX;
  float maxY = -FLT_MAX;
  float minZ = FLT_MAX;
  float maxZ = -FLT_MAX;
  for (const auto &v : verts)
  {
    minX = std::min(minX, v.x);
    maxX = std::max(maxX, v.x);
    minY = std::min(minY, v.y);
    maxY = std::max(maxY, v.y);
    minZ = std::min(minZ, v.z);
    maxZ = std::max(maxZ, v.z);
  }
  QVERIFY2(minX > -0.1f && maxX < 0.1f,
           "rotation_x hint must stay thin along its rotation axis X");
  QVERIFY2(maxY - minY > 1.3f && maxZ - minZ > 1.3f,
           "rotation_x hint ring must span the Y and Z plane axes");
}

// P15.11 (SIDEBAR-LOCAL-AXES): the renderer premultiplies the sidebar hint
// vertices with the mirrored selection rotation (Selection.cpp:2003-2020
// orient_matrix). Lock the axis mapping with the exact scene quaternion the
// renderer derives from a slic3r instance rotated Rz(90): qY(-rz)*qZ(-ry)*
// qX(-rx) with (rx,ry,rz)=(0,0,90) is qY(-90). The local +X arrow must swing
// onto scene +Z, which is slic3r world +Y -- exactly where an instance
// Rz(90) carries the local X axis.
void GizmoGeometryTests::testSidebarHintLocalAxisOrientation()
{
  const QQuaternion instanceRz90 = QQuaternion::fromAxisAndAngle(0.f, 1.f, 0.f, -90.f);
  const auto rotated = GizmoGeometry::buildSidebarHintVertices(
      QStringLiteral("position_x"), false, instanceRz90);
  QCOMPARE(rotated.size(), 36);
  float best = -FLT_MAX;
  QVector3D tip;
  for (const auto &v : rotated)
  {
    const QVector3D p(v.x, v.y, v.z);
    const float along = QVector3D::dotProduct(p, QVector3D(0.f, 0.f, 1.f));
    if (along > best)
    {
      best = along;
      tip = p;
    }
  }
  QVERIFY2(best > 0.99f,
           "Rz(90) instance must swing the local X arrow onto scene Z");
  QVERIFY2(std::abs(tip.x()) < 0.08f && std::abs(tip.y()) < 0.08f,
           "rotated arrow tip must stay on the +Z axis");

  // Identity (the {0,0,0} no-selection default) must keep the world-axis
  // layout byte-for-byte so existing hint behavior is untouched.
  const auto worldAxis = GizmoGeometry::buildSidebarHintVertices(QStringLiteral("position_y"));
  const auto identity = GizmoGeometry::buildSidebarHintVertices(
      QStringLiteral("position_y"), false, QQuaternion());
  QCOMPARE(worldAxis.size(), identity.size());
  for (int i = 0; i < worldAxis.size(); ++i)
  {
    if (worldAxis[i].x != identity[i].x || worldAxis[i].y != identity[i].y
        || worldAxis[i].z != identity[i].z)
      QFAIL("identity orientation must not perturb the world-axis hint");
  }
}

// ===========================================================================
// Cut plane + wipe tower
// ===========================================================================

// 5.2 batch B1 (cut-plane preview axis fix): the quad must draw the REAL
// model->scene cut plane. Axis 2 (model Z, the default) is the horizontal
// plane at scene Y = boundsCenterY + cutPosition spanning scene X & Z
// (AXES-ROT: model (x,y,z) renders as scene (x,z,-y)). Bounds here keep the
// scene center at (10, 0, 0), so the center-relative offset equals the
// absolute scene coordinate and the literal lock "scene Y == cutPosition"
// holds exactly.
void GizmoGeometryTests::testCutPlaneGeometry()
{
  const QVector3D boundsMin(-10.f, -10.f, -20.f);
  const QVector3D boundsMax(30.f, 10.f, 20.f);
  const auto fill = GizmoGeometry::buildCutPlaneVertices(boundsMin, boundsMax, 2, 12.5f);
  const auto outline = GizmoGeometry::buildCutPlaneOutlineVertices(boundsMin, boundsMax, 2, 12.5f);

  QCOMPARE(fill.size(), 6);
  QCOMPARE(outline.size(), 8);

  float minX = FLT_MAX;
  float maxX = -FLT_MAX;
  float minZ = FLT_MAX;
  float maxZ = -FLT_MAX;
  for (const auto &v : fill)
  {
    QVERIFY2(approx(v.y, 12.5f), msgF("cut plane scene Y should equal cutPosition, got %f", v.y, 0, 0));
    QVERIFY2(approx(v.r, 0.3f) && approx(v.g, 0.3f) && approx(v.b, 1.0f),
             "Z cut plane fill should be blue");
    QVERIFY2(approx(v.a, 0.30f), msgF("cut plane fill alpha should be 0.30, got %f", v.a, 0, 0));
    minX = std::min(minX, v.x);
    maxX = std::max(maxX, v.x);
    minZ = std::min(minZ, v.z);
    maxZ = std::max(maxZ, v.z);
  }

  // X span 40 (center 10) expands by 5 percent on each side -> [-12, 32].
  QVERIFY2(approx(minX, -12.f), msgF("cut plane min X should be -12, got %f", minX, 0, 0));
  QVERIFY2(approx(maxX, 32.f), msgF("cut plane max X should be 32, got %f", maxX, 0, 0));
  // Z span 40 (center 0) expands by 5 percent on each side -> [-22, 22].
  QVERIFY2(approx(minZ, -22.f), msgF("cut plane min Z should be -22, got %f", minZ, 0, 0));
  QVERIFY2(approx(maxZ, 22.f), msgF("cut plane max Z should be 22, got %f", maxZ, 0, 0));

  for (const auto &v : outline)
  {
    QVERIFY2(approx(v.y, 12.5f), msgF("outline scene Y should equal cutPosition, got %f", v.y, 0, 0));
    QVERIFY2(approx(v.a, 0.90f), msgF("outline alpha should be 0.90, got %f", v.a, 0, 0));
  }
}

// Per-axis model->scene slot locks (5.2 batch B1): axis 0 keeps scene X ==
// cutPosition, axis 1 maps to scene -Z (scene Z == -cutPosition), axis 2 maps
// to scene up (scene Y == cutPosition). Fill colors stay per-axis.
void GizmoGeometryTests::testCutPlaneAxisColors()
{
  const QVector3D boundsMin(-10.f, -10.f, -15.f);
  const QVector3D boundsMax(10.f, 10.f, 15.f);

  const auto xFill = GizmoGeometry::buildCutPlaneVertices(boundsMin, boundsMax, 0, 4.f);
  const auto yFill = GizmoGeometry::buildCutPlaneVertices(boundsMin, boundsMax, 1, 5.f);
  const auto zFill = GizmoGeometry::buildCutPlaneVertices(boundsMin, boundsMax, 2, 6.f);
  QCOMPARE(xFill.size(), 6);
  QCOMPARE(yFill.size(), 6);
  QCOMPARE(zFill.size(), 6);

  QVERIFY2(approx(xFill.first().r, 1.0f) && approx(xFill.first().g, 0.3f)
               && approx(xFill.first().b, 0.3f) && approx(xFill.first().a, 0.30f),
           "X cut fill should be red with alpha 0.30");
  QVERIFY2(approx(yFill.first().r, 0.3f) && approx(yFill.first().g, 1.0f)
               && approx(yFill.first().b, 0.3f) && approx(yFill.first().a, 0.30f),
           "Y cut fill should be green with alpha 0.30");
  QVERIFY2(approx(zFill.first().r, 0.3f) && approx(zFill.first().g, 0.3f)
               && approx(zFill.first().b, 1.0f) && approx(zFill.first().a, 0.30f),
           "Z cut fill should be blue with alpha 0.30");

  // Slot locks: every quad vertex sits on the mapped scene slot.
  for (const auto &v : xFill)
    QVERIFY2(approx(v.x, 4.f), msgF("axis 0 plane must sit at scene X == cutPosition, got %f", v.x, 0, 0));
  for (const auto &v : yFill)
    QVERIFY2(approx(v.z, -5.f), msgF("axis 1 plane must sit at scene Z == -cutPosition, got %f", v.z, 0, 0));
  for (const auto &v : zFill)
    QVERIFY2(approx(v.y, 6.f), msgF("axis 2 plane must sit at scene Y == cutPosition, got %f", v.y, 0, 0));

  // Frame normals carry the same mapping.
  const OWzx::CutPlaneSceneFrame fx =
      OWzx::cutPlaneSceneFrame(0, 4.f, boundsMin, boundsMax);
  const OWzx::CutPlaneSceneFrame fy =
      OWzx::cutPlaneSceneFrame(1, 5.f, boundsMin, boundsMax);
  const OWzx::CutPlaneSceneFrame fz =
      OWzx::cutPlaneSceneFrame(2, 6.f, boundsMin, boundsMax);
  QVERIFY(approx(fx.normal.x(), 1.f) && approx(fx.normal.y(), 0.f) && approx(fx.normal.z(), 0.f));
  QVERIFY(approx(fy.normal.x(), 0.f) && approx(fy.normal.y(), 0.f) && approx(fy.normal.z(), -1.f));
  QVERIFY(approx(fz.normal.x(), 0.f) && approx(fz.normal.y(), 1.f) && approx(fz.normal.z(), 0.f));
  // Orthonormal tangents always lie IN the plane.
  const OWzx::CutPlaneSceneFrame *frames[3] = {&fx, &fy, &fz};
  for (const OWzx::CutPlaneSceneFrame *f : frames)
  {
    QVERIFY(approx(f->u.lengthSquared(), 1.f) && approx(f->v.lengthSquared(), 1.f));
    QVERIFY(std::abs(QVector3D::dotProduct(f->u, f->normal)) < 1e-5f);
    QVERIFY(std::abs(QVector3D::dotProduct(f->v, f->normal)) < 1e-5f);
    QVERIFY(std::abs(QVector3D::dotProduct(f->u, f->v)) < 1e-5f);
  }
}

// The helper is CENTER-RELATIVE (the cut panel slider and the viewport drag
// carry an offset from the object center, and MeshEditService::buildCutPlaneFrame
// / RhiViewport::cutPlacementPlane both place the plane at center + offset).
// On arbitrary off-origin bounds the quad must shift by the bounds center --
// the previous absolute-slot writes drew the plane at the world origin.
void GizmoGeometryTests::testCutPlaneFrameCenterRelativeOnArbitraryBounds()
{
  const QVector3D boundsMin(-10.f, -5.f, 0.f);
  const QVector3D boundsMax(30.f, 15.f, 40.f);
  // Scene bounds center = (10, 5, 20).
  const auto fill = GizmoGeometry::buildCutPlaneVertices(boundsMin, boundsMax, 2, 12.5f);
  QCOMPARE(fill.size(), 6);
  for (const auto &v : fill)
    QVERIFY2(approx(v.y, 17.5f),
             msgF("axis 2 plane must ride the bounds center (5 + 12.5), got %f", v.y, 0, 0));

  const OWzx::CutPlaneSceneFrame fy =
      OWzx::cutPlaneSceneFrame(1, 5.f, boundsMin, boundsMax);
  // Axis 1: center.z = boundsCenter.z - position = 20 - 5.
  QVERIFY(approx(fy.center.z(), 15.f));
  QVERIFY(approx(fy.center.x(), 10.f) && approx(fy.center.y(), 5.f));
  const OWzx::CutPlaneSceneFrame fx =
      OWzx::cutPlaneSceneFrame(0, 4.f, boundsMin, boundsMax);
  QVERIFY(approx(fx.center.x(), 14.f));
  QVERIFY(approx(fx.center.y(), 5.f) && approx(fx.center.z(), 20.f));
}

// Parity with the placement-plane derivation the connector pick uses
// (RhiViewport::cutPlacementPlane): scene bounds center -> model frame,
// shift along the model axis, map back through (x, z, -y). The full
// viewport-level parity (real batches + tilt) is locked in
// ViewportContextMenuTests::cutPlaneSceneFrameMatchesPlacementPlane.
void GizmoGeometryTests::cutPlaneSceneFrameMatchesPlacementPlaneMath()
{
  const QVector3D boundsMin(2.f, -30.f, -70.f);
  const QVector3D boundsMax(50.f, 24.f, -10.f);
  const QVector3D sceneCenter((boundsMin.x() + boundsMax.x()) * 0.5f,
                              (boundsMin.y() + boundsMax.y()) * 0.5f,
                              (boundsMin.z() + boundsMax.z()) * 0.5f);
  for (int axis = 0; axis < 3; ++axis)
  {
    const float positions[3] = {-7.5f, 0.f, 13.25f};
    for (float position : positions)
    {
      const OWzx::CutPlaneSceneFrame frame =
          OWzx::cutPlaneSceneFrame(axis, position, boundsMin, boundsMax);
      // cutPlacementPlane's derivation, verbatim.
      QVector3D modelCenter(sceneCenter.x(), -sceneCenter.z(), sceneCenter.y());
      if (axis == 0)
        modelCenter.setX(modelCenter.x() + position);
      else if (axis == 1)
        modelCenter.setY(modelCenter.y() + position);
      else
        modelCenter.setZ(modelCenter.z() + position);
      const QVector3D mapped(modelCenter.x(), modelCenter.z(), -modelCenter.y());
      QVERIFY2(approx(frame.center.x(), mapped.x(), 1e-3f)
                   && approx(frame.center.y(), mapped.y(), 1e-3f)
                   && approx(frame.center.z(), mapped.z(), 1e-3f),
               "cutPlaneSceneFrame center must equal the placement-plane mapping");
      // And with the interactive tilt applied, the placement normal equals
      // tilt * frame.normal for every axis.
      const OWzx::CutPlaneSceneFrame untilted =
          OWzx::cutPlaneSceneFrame(axis, 0.f, boundsMin, boundsMax);
      const QMatrix4x4 tilt = OWzx::cutPlaneTiltMatrix(20.f, -35.f, 50.f);
      QVector3D axisScene(1.f, 0.f, 0.f);
      if (axis == 1)
        axisScene = QVector3D(0.f, 0.f, -1.f);
      else if (axis == 2)
        axisScene = QVector3D(0.f, 1.f, 0.f);
      const QVector3D tilted = tilt.mapVector(axisScene).normalized();
      const QVector3D frameTilted = tilt.mapVector(untilted.normal).normalized();
      QVERIFY2(approx(tilted.x(), frameTilted.x(), 1e-4f)
                   && approx(tilted.y(), frameTilted.y(), 1e-4f)
                   && approx(tilted.z(), frameTilted.z(), 1e-4f),
               "tilted frame normal must equal the legacy placement normal");
    }
  }
}

void GizmoGeometryTests::cutPlaneTiltMatrixMatchesSlic3rEulerConjugation()
{
  // AXES-ROT maps slic3r (x, y, z) -> scene (x, z, -y).
  auto slic3rToGl = [](const QVector3D &v) {
    return QVector3D(v.x(), v.z(), -v.y());
  };

  const float cases[][3] = {
      {0.f, 30.f, 0.f},
      {20.f, -35.f, 50.f},
      {-45.f, 60.f, -15.f},
  };
  const QVector3D probeSlic3r(1.f, 2.f, 3.f);
  const QVector3D probeGl = slic3rToGl(probeSlic3r);

  for (const auto &c : cases)
  {
    QMatrix4x4 slic3rTilt;
    slic3rTilt.rotate(c[0], 1.f, 0.f, 0.f);
    slic3rTilt.rotate(c[1], 0.f, 1.f, 0.f);
    slic3rTilt.rotate(c[2], 0.f, 0.f, 1.f);
    const QVector3D expectedGl = slic3rToGl(slic3rTilt.mapVector(probeSlic3r));
    const QVector3D actualGl =
        OWzx::cutPlaneTiltMatrix(c[0], c[1], c[2]).mapVector(probeGl);
    QVERIFY2(approx(actualGl.x(), expectedGl.x(), 1e-4f)
                 && approx(actualGl.y(), expectedGl.y(), 1e-4f)
                 && approx(actualGl.z(), expectedGl.z(), 1e-4f),
             "cutPlaneTiltMatrix must equal slic3rToGl(Rx * Ry * Rz * v)");
  }
}

// Pure-math lock of the drag contract (5.2 batch B1): a cursor drag whose ray
// sweeps along the frame normal must move cutPosition with the mapped sign so
// the real cut plane follows the previewed plane exactly
// (MeshEditService::buildCutPlaneFrame puts the plane at
// modelCenter + axis * cutPosition; the scene frame center moves by
// normal * delta, which is the same plane mapped through AXES-ROT).
void GizmoGeometryTests::cutPlaneDragMovesRealCutPlane()
{
  const QVector3D boundsMin(0.f, -40.f, -30.f);
  const QVector3D boundsMax(60.f, 40.f, 30.f);
  for (int axis = 0; axis < 3; ++axis)
  {
    const OWzx::CutPlaneSceneFrame frame =
        OWzx::cutPlaneSceneFrame(axis, 5.f, boundsMin, boundsMax);
    // Two synthetic rays perpendicular to the normal, anchored at
    // center + normal * t: rayToAxisT must report exactly t (the projection
    // parameter along the axis line through the center).
    const QVector3D perp = frame.u; // orthogonal to the normal by construction
    const auto rayAt = [&](float t) {
      const QVector3D orig = frame.center + frame.normal * t;
      return GizmoMath::rayToAxisT(orig, perp, frame.normal, frame.center);
    };
    const float t0 = rayAt(0.f);
    const float t1 = rayAt(8.5f);
    const float deltaT = t1 - t0;
    QVERIFY2(std::abs(deltaT - 8.5f) < 1e-3f,
             "drag delta along the scene normal must reach cutPosition one-to-one");
    // The real cut plane after the drag: center moves by normal * delta
    // (center-relative semantics), i.e. the plane the engine cuts at
    // (model center + axis * (position + delta)) mapped to the scene.
    const OWzx::CutPlaneSceneFrame dragged =
        OWzx::cutPlaneSceneFrame(axis, 5.f + deltaT, boundsMin, boundsMax);
    const QVector3D expected = frame.center + frame.normal * deltaT;
    QVERIFY2(approx(dragged.center.x(), expected.x(), 1e-3f)
                 && approx(dragged.center.y(), expected.y(), 1e-3f)
                 && approx(dragged.center.z(), expected.z(), 1e-3f),
             "dragged cutPosition must land the preview on the real cut plane");
    // Sign: sweeping the ray toward scene +normal must INCREASE the plane
    // offset along the mapped axis (axis 2 -> scene up raises the cut;
    // axis 1 -> scene -Z raises it along model +Y).
    QVERIFY2(QVector3D::dotProduct(dragged.center - frame.center, frame.normal) > 0.f,
             "drag toward +normal must move the plane along +normal");
  }
}

void GizmoGeometryTests::testWipeTowerGeometry()
{
  const auto verts = GizmoGeometry::buildWipeTowerVertices(100.f, 25.f, 20.f, 10.f, 50.f);
  QCOMPARE(verts.size(), 36);

  float minX = FLT_MAX;
  float maxX = -FLT_MAX;
  float minY = FLT_MAX;
  float maxY = -FLT_MAX;
  float minZ = FLT_MAX;
  float maxZ = -FLT_MAX;
  for (const auto &v : verts)
  {
    minX = std::min(minX, v.x);
    maxX = std::max(maxX, v.x);
    minY = std::min(minY, v.y);
    maxY = std::max(maxY, v.y);
    minZ = std::min(minZ, v.z);
    maxZ = std::max(maxZ, v.z);
    QVERIFY2(approx(v.r, 0.35f) && approx(v.g, 0.60f) && approx(v.b, 0.85f),
             "wipe tower color should match GL path accent color");
    QVERIFY2(approx(v.a, 0.50f), msgF("wipe tower alpha should be 0.50, got %f", v.a, 0, 0));
  }

  QVERIFY2(approx(minX, 90.f), msgF("wipe tower min X should be 90, got %f", minX, 0, 0));
  QVERIFY2(approx(maxX, 110.f), msgF("wipe tower max X should be 110, got %f", maxX, 0, 0));
  // AXES-ROT: scene Z negates the tower's slic3r depth position (25 -> [-30,-20]).
  QVERIFY2(approx(minZ, -30.f), msgF("wipe tower min Z should be -30, got %f", minZ, 0, 0));
  QVERIFY2(approx(maxZ, -20.f), msgF("wipe tower max Z should be -20, got %f", maxZ, 0, 0));
  QVERIFY2(approx(minY, -0.04f), msgF("wipe tower min Y should be -0.04, got %f", minY, 0, 0));
  QVERIFY2(approx(maxY, 49.96f), msgF("wipe tower max Y should be 49.96, got %f", maxY, 0, 0));
}

void GizmoGeometryTests::testWipeTowerRejectsInvalidDimensions()
{
  QVERIFY(GizmoGeometry::buildWipeTowerVertices(0.f, 0.f, 0.f, 10.f, 10.f).isEmpty());
  QVERIFY(GizmoGeometry::buildWipeTowerVertices(0.f, 0.f, 10.f, 0.f, 10.f).isEmpty());
  QVERIFY(GizmoGeometry::buildWipeTowerVertices(0.f, 0.f, 10.f, 10.f, 0.f).isEmpty());
  QVERIFY(GizmoGeometry::buildWipeTowerVertices(0.f, 0.f, -1.f, 10.f, 10.f).isEmpty());
}

// ===========================================================================
// Color constants
// ===========================================================================

void GizmoGeometryTests::testAxisColorConstants()
{
  // X red
  QVERIFY2(approx(GizmoGeometry::kAxisColorRGB[0][0], 0.90f), "X red R should be 0.90");
  QVERIFY2(approx(GizmoGeometry::kAxisColorRGB[0][1], 0.18f), "X red G should be 0.18");
  QVERIFY2(approx(GizmoGeometry::kAxisColorRGB[0][2], 0.18f), "X red B should be 0.18");
  // Y green
  QVERIFY2(approx(GizmoGeometry::kAxisColorRGB[1][0], 0.22f), "Y green R should be 0.22");
  QVERIFY2(approx(GizmoGeometry::kAxisColorRGB[1][1], 0.80f), "Y green G should be 0.80");
  QVERIFY2(approx(GizmoGeometry::kAxisColorRGB[1][2], 0.22f), "Y green B should be 0.22");
  // Z blue
  QVERIFY2(approx(GizmoGeometry::kAxisColorRGB[2][0], 0.18f), "Z blue R should be 0.18");
  QVERIFY2(approx(GizmoGeometry::kAxisColorRGB[2][1], 0.40f), "Z blue G should be 0.40");
  QVERIFY2(approx(GizmoGeometry::kAxisColorRGB[2][2], 0.95f), "Z blue B should be 0.95");
}

void GizmoGeometryTests::testPaintStateColorMmuUsesExtruderColorsFor1And2()
{
  const QVariantList palette = {QStringLiteral("#112233"), QStringLiteral("#4488cc"), QStringLiteral("#ffaa00")};
  float c[4] = {};

  // MMU mode: states 1 and 2 must map to extruderColors[0] and [1], not Support green/red.
  GizmoGeometry::resolvePaintStateColor(1, palette, /*mmuMode=*/true, c);
  QVERIFY(approx(c[0], 0x11 / 255.f, 0.01f));
  QVERIFY(approx(c[1], 0x22 / 255.f, 0.01f));
  QVERIFY(approx(c[2], 0x33 / 255.f, 0.01f));
  QVERIFY(approx(c[3], 1.0f));

  GizmoGeometry::resolvePaintStateColor(2, palette, /*mmuMode=*/true, c);
  QVERIFY(approx(c[0], 0x44 / 255.f, 0.01f));
  QVERIFY(approx(c[1], 0x88 / 255.f, 0.01f));
  QVERIFY(approx(c[2], 0xcc / 255.f, 0.01f));

  QVariantList extended(33, QStringLiteral("#123456"));
  for (int id : {5, 17, 32}) {
    extended[id - 1] = QColor(id * 5, 17, 200).name();
    GizmoGeometry::resolvePaintStateColor(id, extended, true, c);
    QVERIFY(approx(c[0], id * 5 / 255.f, 0.001f));
    QVERIFY(approx(c[1], 17 / 255.f, 0.001f));
    QVERIFY(approx(c[2], 200 / 255.f, 0.001f));
  }
  GizmoGeometry::resolvePaintStateColor(5, palette, true, c);
  QVERIFY(approx(c[0], 0.7f) && approx(c[1], 0.7f) && approx(c[2], 0.7f));
  GizmoGeometry::resolvePaintStateColor(33, extended, true, c);
  QVERIFY(approx(c[0], 0.7f) && approx(c[1], 0.7f) && approx(c[2], 0.7f));

  // Support/Seam mode: state 1 = light green, state 2 = light red.
  GizmoGeometry::resolvePaintStateColor(1, palette, /*mmuMode=*/false, c);
  QVERIFY(approx(c[0], 0.5f) && approx(c[1], 1.0f) && approx(c[2], 0.5f));
  GizmoGeometry::resolvePaintStateColor(2, palette, /*mmuMode=*/false, c);
  QVERIFY(approx(c[0], 1.0f) && approx(c[1], 0.5f) && approx(c[2], 0.5f));

  // Gap fragment marker (-3) stays amber in both modes.
  GizmoGeometry::resolvePaintStateColor(-3, palette, /*mmuMode=*/true, c);
  QVERIFY(approx(c[0], 1.0f) && approx(c[1], 0.9f) && approx(c[2], 0.4f));
}

void GizmoGeometryTests::testBrushCircleAndHeightRangeBandGeometry()
{
  const float color[4] = {0.f, 0.f, 1.f, 0.25f};
  const QVector3D center(10.f, 20.f, -5.f);
  const QVector3D normal(0.f, 1.f, 0.f);
  const auto circle = GizmoGeometry::buildBrushCircleVertices(center, normal, 4.f, color);
  QCOMPARE(circle.size(), 32 * 3);
  for (const auto &v : circle) {
    QVERIFY(approx(v.y, center.y() + 0.05f, 1e-3f));
    const float r = std::hypot(v.x - center.x(), v.z - center.z());
    QVERIFY(r <= 4.01f);
  }

  const auto band = GizmoGeometry::buildHeightRangeBandVertices(
      QVector3D(0.f, 0.f, -10.f), QVector3D(20.f, 30.f, 0.f), 5.f, 3.f, color);
  QCOMPARE(band.size(), 24);
  float minY = FLT_MAX, maxY = -FLT_MAX;
  for (const auto &v : band) {
    minY = std::min(minY, v.y);
    maxY = std::max(maxY, v.y);
  }
  QVERIFY(approx(minY, 5.f));
  QVERIFY(approx(maxY, 8.f));
}

// ===========================================================================
// Batch 4A: nozzle toolhead mesh (GizmoGeometry::buildNozzleMarkerVertices)
// ===========================================================================

void GizmoGeometryTests::testNozzleMarkerOriginAnchoredMesh()
{
  QVector<GizmoVertex> verts;
  QVector<float> normals;
  GizmoGeometry::buildNozzleMarkerVertices(verts, normals);

  QVERIFY2(verts.size() > 0, "the nozzle mesh must not be empty");
  QCOMPARE(normals.size(), verts.size() * 3);

  // Tip touches the origin (0,0,0): the lowest vertex sits at y == 0 and at
  // the axis (x=z=0 -- the cone apex), and the mesh extends UPWARD (+Y body).
  float minY = FLT_MAX;
  float maxY = -FLT_MAX;
  double sumX = 0.0;
  double sumZ = 0.0;
  int tipCount = 0;
  for (const GizmoVertex &v : verts)
  {
    minY = std::min(minY, v.y);
    maxY = std::max(maxY, v.y);
    sumX += double(v.x);
    sumZ += double(v.z);
    if (std::abs(v.y) < 1e-5f && std::abs(v.x) < 1e-5f && std::abs(v.z) < 1e-5f)
      ++tipCount;
  }
  QVERIFY2(std::abs(minY) < 1e-5f,
           qPrintable(QString::asprintf("the nozzle tip must touch y == 0, got %f",
                                        double(minY))));
  QVERIFY2(tipCount > 0,
           "the cone apex must sit exactly at the origin (0,0,0)");
  QVERIFY2(maxY > 4.f,
           qPrintable(QString::asprintf("the nozzle body must extend upward (+Y), maxY=%f",
                                        double(maxY))));
  // Position-independent build: the mesh is centered on the Y axis, so a
  // transform-only offset is the ONLY way it reaches the toolhead position
  // (no baked-in position -- the builder takes no position argument).
  const double meanX = sumX / double(verts.size());
  const double meanZ = sumZ / double(verts.size());
  QVERIFY2(std::abs(meanX) < 1e-3,
           qPrintable(QString::asprintf("mesh must be X-centered at origin, meanX=%f", meanX)));
  QVERIFY2(std::abs(meanZ) < 1e-3,
           qPrintable(QString::asprintf("mesh must be Z-centered at origin, meanZ=%f", meanZ)));
}

void GizmoGeometryTests::testNozzleMarkerOutwardNormals()
{
  QVector<GizmoVertex> verts;
  QVector<float> normals;
  GizmoGeometry::buildNozzleMarkerVertices(verts, normals);
  QVERIFY(verts.size() > 0);

  // For every triangle: the supplied per-vertex normals must be unit length
  // AND agree with the geometric normal from the CCW winding
  // (dot > 0 = pointing outward). This locks the "shades cleanly with the
  // lit pipeline" contract: no flipped-face shading artifacts.
  for (int i = 0; i + 2 < verts.size(); i += 3)
  {
    const GizmoVertex &a = verts.at(i);
    const GizmoVertex &b = verts.at(i + 1);
    const GizmoVertex &c = verts.at(i + 2);
    const float e1[3] = {b.x - a.x, b.y - a.y, b.z - a.z};
    const float e2[3] = {c.x - a.x, c.y - a.y, c.z - a.z};
    const float gn[3] = {
        e1[1] * e2[2] - e1[2] * e2[1],
        e1[2] * e2[0] - e1[0] * e2[2],
        e1[0] * e2[1] - e1[1] * e2[0],
    };
    const float gnLen = std::sqrt(gn[0] * gn[0] + gn[1] * gn[1] + gn[2] * gn[2]);
    QVERIFY2(gnLen > 1e-8f,
             qPrintable(QString::asprintf("degenerate triangle at vertex %d", i)));
    for (int k = 0; k < 3; ++k)
    {
      const int idx = (i + k) * 3;
      const float nx = normals.at(idx);
      const float ny = normals.at(idx + 1);
      const float nz = normals.at(idx + 2);
      const float nLen = std::sqrt(nx * nx + ny * ny + nz * nz);
      QVERIFY2(std::abs(nLen - 1.f) < 1e-4f,
               qPrintable(QString::asprintf(
                   "normal at vertex %d must be unit length, len=%f",
                   i + k, double(nLen))));
      const float dot = (nx * gn[0] + ny * gn[1] + nz * gn[2]) / gnLen;
      QVERIFY2(dot > 0.f,
               qPrintable(QString::asprintf(
                   "normal at vertex %d must point outward (dot=%f) -- flipped face",
                   i + k, double(dot))));
    }
  }
}

QTEST_MAIN(GizmoGeometryTests)
#include "GizmoGeometryTests.moc"
