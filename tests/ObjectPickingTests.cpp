// ObjectPickingTests - pure CPU tests for precise RHI object picking.
//
// Phase 72 (GPICK-01). These tests pin the source-truth picking behavior used
// by the GL path: screen ray -> ray-AABB prefilter -> Moller-Trumbore
// ray-triangle intersection -> nearest source-object hit.
//
// AUTOMOC caveat (single-file QtTest with cpp-internal Q_OBJECT, see
// tests/GizmoMathTests.cpp:1-12): after editing private slots here, re-run
// cmake configure (the canonical verify script does this automatically).

#include <QtTest>
#include <QByteArray>
#include <QList>
#include <QMatrix4x4>
#include <QSize>
#include <QVector3D>

#include "core/rendering/GizmoMath.h"
#include "core/rendering/MeshBufferPool.h"
#include "core/rendering/ObjectPicking.h"
#include "core/rendering/PickingRaycaster.h"
#include "core/rendering/SceneRenderStore.h"
#include "core/rendering/SceneTransforms.h"
#include "core/rendering/PrepareSceneData.h"

#include <algorithm>

#include <array>
#include <cmath>
#include <limits>

namespace
{
  void appendInt32(QByteArray &bytes, qint32 value)
  {
    bytes.append(reinterpret_cast<const char *>(&value), sizeof(value));
  }

  // Projects a world point to widget pixel coordinates through the same
  // proj*view chain GizmoMath::computeRay inverts, so tests can aim the pick
  // cursor at an exact world-space body point (X3 grabber-picking tests).
  QPointF worldToScreen(const QVector3D &world, const QMatrix4x4 &proj,
                        const QMatrix4x4 &view, const QSize &viewSize)
  {
    const QVector4D clip = proj * view * QVector4D(world, 1.0f);
    const float ndcX = clip.x() / clip.w();
    const float ndcY = clip.y() / clip.w();
    return QPointF(float((ndcX + 1.0) * 0.5 * viewSize.width()),
                   float((1.0 - ndcY) * 0.5 * viewSize.height()));
  }

  void appendFloat(QByteArray &bytes, float value)
  {
    bytes.append(reinterpret_cast<const char *>(&value), sizeof(value));
  }

  void appendTriangle(QByteArray &bytes,
                      int objectId,
                      const QList<float> &vertices)
  {
    appendInt32(bytes, objectId);
    appendInt32(bytes, 1);
    for (float value : vertices)
      appendFloat(bytes, value);
  }

  QByteArray packedMeshWithTriangles(const QList<int> &objectIds,
                                     const QList<QList<float>> &triangles)
  {
    QByteArray bytes;
    appendInt32(bytes, objectIds.size());
    for (int i = 0; i < objectIds.size(); ++i)
      appendTriangle(bytes, objectIds.at(i), triangles.at(i));

    appendFloat(bytes, -100.0f);
    appendFloat(bytes, -100.0f);
    appendFloat(bytes, -100.0f);
    appendFloat(bytes, 100.0f);
    appendFloat(bytes, 100.0f);
    appendFloat(bytes, 100.0f);
    return bytes;
  }

  // PrepareSceneData is intentionally non-copyable (it carries the full
  // expanded vertex lists), so scene-building helpers fill a caller-owned
  // scene instead of returning one.
  void fillTriangleScene(PrepareSceneData &scene,
                         const QList<int> &sourceObjectIndices,
                         const QList<QList<float>> &triangles)
  {
    QList<int> objectIds;
    objectIds.reserve(sourceObjectIndices.size());
    for (int i = 0; i < sourceObjectIndices.size(); ++i)
      objectIds.append(100 + i);

    scene.clearDirtyFlags();
    scene.setPlateContext(0, 1, sourceObjectIndices);
    scene.setModelMeshData(packedMeshWithTriangles(objectIds, triangles),
                           sourceObjectIndices,
                           sourceObjectIndices);
  }

  PrepareSceneData::ModelBounds boundsFor(const QList<PrepareSceneData::ModelVertex> &vertices,
                                          int first,
                                          int count)
  {
    PrepareSceneData::ModelBounds bounds;
    if (first < 0 || count <= 0 || first + count > vertices.size())
      return bounds;

    const auto &v0 = vertices.at(first);
    bounds = {v0.x, v0.y, v0.z, v0.x, v0.y, v0.z};
    for (int i = first + 1; i < first + count; ++i) {
      const auto &v = vertices.at(i);
      bounds.minX = std::min(bounds.minX, v.x);
      bounds.minY = std::min(bounds.minY, v.y);
      bounds.minZ = std::min(bounds.minZ, v.z);
      bounds.maxX = std::max(bounds.maxX, v.x);
      bounds.maxY = std::max(bounds.maxY, v.y);
      bounds.maxZ = std::max(bounds.maxZ, v.z);
    }
    return bounds;
  }

  // PICK-BVH: full nearest-hit parity between the BVH raycaster and the
  // brute-force sweep for one ray.
  void assertRaycasterParity(const PrepareSceneData &scene,
                             const QVector3D &origin,
                             const QVector3D &direction)
  {
    PickingRaycaster raycaster;
    raycaster.build(scene.modelVertices(), scene.modelIndices(), scene.modelBatches());
    const ObjectPicking::Hit brute = ObjectPicking::pick(
        origin, direction, scene.modelVertices(), scene.modelIndices(), scene.modelBatches());
    const ObjectPicking::Hit fast = raycaster.pick(
        origin, direction, scene.modelVertices(), scene.modelIndices(), scene.modelBatches());

    QCOMPARE(fast.isValid(), brute.isValid());
    QCOMPARE(fast.sourceObjectIndex, brute.sourceObjectIndex);
    QCOMPARE(fast.volumeIndex, brute.volumeIndex);
    QCOMPARE(fast.instanceIndex, brute.instanceIndex);
    if (!brute.isValid())
      return;
    const float tolerance = 1e-4f * std::max(1.0f, brute.distance);
    QVERIFY(std::abs(fast.distance - brute.distance) <= tolerance);
    QVERIFY((fast.position - brute.position).length() <= 1e-3f);
    QVERIFY((fast.normal - brute.normal).length() <= 1e-4f);
  }

  // Deterministic LCG scene: `batchCount` overlapping boxes of ~`trisPerBox`
  // big triangles each, scene bbox roughly [0,10] x [0,10] x [0,4.5].
  void fillRandomBoxesScene(PrepareSceneData &scene, int batchCount,
                            int trisPerBox)
  {
    quint32 seed = 0x12345678u;
    const auto nextFloat = [&seed](float lo, float hi) {
      seed = seed * 1664525u + 1013904223u;
      return lo + float((seed >> 8) & 0xFFFFu) / 65535.0f * (hi - lo);
    };

    QByteArray mesh;
    QList<int> objectIds;
    appendInt32(mesh, batchCount);
    for (int b = 0; b < batchCount; ++b) {
      objectIds.append(900 + b);
      const float ox = nextFloat(0.0f, 6.0f);
      const float oy = nextFloat(0.0f, 6.0f);
      const float oz = nextFloat(0.0f, 3.0f);
      appendInt32(mesh, 900 + b);
      appendInt32(mesh, trisPerBox);
      for (int t = 0; t < trisPerBox; ++t) {
        for (int v = 0; v < 3; ++v) {
          appendFloat(mesh, ox + nextFloat(0.0f, 4.0f));
          appendFloat(mesh, oy + nextFloat(0.0f, 4.0f));
          appendFloat(mesh, oz + nextFloat(0.0f, 1.5f));
        }
      }
    }
    for (float value : {-20.0f, -20.0f, -20.0f, 40.0f, 40.0f, 40.0f})
      appendFloat(mesh, value);

    scene.clearDirtyFlags();
    scene.setPlateContext(0, 1, QList<int>{});
    scene.setModelMeshData(mesh, objectIds, objectIds);
  }

  struct LookDownZ
  {
    QSize viewSize{800, 600};
    float eyeZ = 5.0f;
    float aspect = 800.0f / 600.0f;

    QMatrix4x4 projMatrix() const
    {
      QMatrix4x4 p;
      p.perspective(45.0f, aspect, 0.1f, 100.0f);
      return p;
    }

    QMatrix4x4 viewMatrix() const
    {
      QMatrix4x4 v;
      v.translate(0.0f, 0.0f, -eyeZ);
      return v;
    }

    float sxCenter() const { return float(viewSize.width()) * 0.5f; }
    float syCenter() const { return float(viewSize.height()) * 0.5f; }
  };

  // S4: barycentric point-in-triangle on a raw ITS facet (2D in the facet
  // plane via the dominant-axis projection -- the test quad is axis-aligned
  // so a plain XY check suffices).
  bool pointInFacetXY(const QVector3D &p,
                      const QVector3D &a, const QVector3D &b, const QVector3D &c)
  {
    const float d = (b.y() - c.y()) * (a.x() - c.x())
                  + (c.x() - b.x()) * (a.y() - c.y());
    if (std::abs(d) < 1e-9f)
      return false;
    const float u = ((b.y() - c.y()) * (p.x() - c.x())
                   + (c.x() - b.x()) * (p.y() - c.y())) / d;
    const float v = ((c.y() - a.y()) * (p.x() - c.x())
                   + (a.x() - c.x()) * (p.y() - c.y())) / d;
    const float w = 1.0f - u - v;
    return u >= -1e-4f && v >= -1e-4f && w >= -1e-4f;
  }
}

class ObjectPickingTests final : public QObject
{
  Q_OBJECT

private slots:
  void aabbHitTriangleMissDoesNotPickObject();
  void nearestTriangleHitWinsAcrossBatches();
  void nearestTriangleHitCarriesVolumeAndInstanceIdentity();
  void invalidAndDegenerateBatchesAreIgnored();
  void screenRayUsesGizmoMathAndSceneVertices();
  void raycasterMatchesBruteForceOnCraftedScenes();
  void raycasterMatchesBruteForceOnRandomScene();
  void raycasterNeverHitsInvalidBatchTriangles();
  void sceneRaycasterRebuildsAfterMeshChange();
  // X3: gizmo grabber bodies are picked exactly (ray vs drawn triangles,
  // closest hit wins, no world-unit proximity threshold).
  void gizmoMovePickHitsDrawnConeBody();
  void gizmoMovePickMissesRadialGapThatOldThresholdAccepted();
  void gizmoScalePickHitsBoxHandleAndMissesRadialGap();
  void gizmoRotatePickHitsRingTubeAndMissesBeyondTube();
  // S4 (audit 2026-10-10 ch.4): the pick/render shared transform chain -- a
  // 90°-rotated instance's raw ITS facets must land exactly where the render
  // compose draws them, and the facet the render highlights must be the
  // facet the paint/measure chain resolves (the pre-S4 frame-mixed candidate
  // transform hit rotated ghosts instead).
  void rotatedInstanceChainPlacesRawFacetWhereRenderDrawsIt();
  // S4 re-review: the height-range band axis. The vendored HeightRange cursor
  // compares (trafo*p).z() against the band in Z-UP world semantics, so the
  // cursor must consume A^-1 * chain (height frame = render up axis), not the
  // GL chain (whose z column is the desktop depth axis -- the S4 regression
  // this pins).
  void heightBandAxisIsRenderUpNotDepth();
  // S4: the gizmo world scale max(dist*0.15, 5.0) is single-sourced in
  // GizmoMath::gizmoWorldScale (pick bodies == rendered bodies).
  void gizmoWorldScaleFormulaSingleSourced();
  void sceneSnapshotZeroCopyPickingMatchesBruteForceAcrossTransforms();
  void localBvhPicksOriginalCornersAfterFilteringLargeChunk();
  void preparePicksParkedInstancesWithoutOpeningOtherBeds();
};

void ObjectPickingTests::aabbHitTriangleMissDoesNotPickObject()
{
  PrepareSceneData scene;
  fillTriangleScene(scene,
      QList<int>{7},
      QList<QList<float>>{
          QList<float>{0.0f, 0.0f, 0.0f,
                       10.0f, 0.0f, 0.0f,
                       0.0f, 10.0f, 0.0f}});

  const int hit = ObjectPicking::pickSourceObject(
      QVector3D(9.0f, 9.0f, 5.0f),
      QVector3D(0.0f, 0.0f, -1.0f),
      scene.modelVertices(),
      scene.modelIndices(),
      scene.modelBatches());

  QCOMPARE(hit, -1);
}

void ObjectPickingTests::nearestTriangleHitWinsAcrossBatches()
{
  PrepareSceneData scene;
  fillTriangleScene(scene,
      QList<int>{4, 7},
      QList<QList<float>>{
          QList<float>{0.0f, 0.0f, 2.0f,
                       1.0f, 0.0f, 2.0f,
                       0.0f, 1.0f, 2.0f},
          QList<float>{0.0f, 0.0f, 5.0f,
                       1.0f, 0.0f, 5.0f,
                       0.0f, 1.0f, 5.0f}});

  const int hit = ObjectPicking::pickSourceObject(
      QVector3D(0.25f, 0.25f, 10.0f),
      QVector3D(0.0f, 0.0f, -1.0f),
      scene.modelVertices(),
      scene.modelIndices(),
      scene.modelBatches());

  QCOMPARE(hit, 7);
}

void ObjectPickingTests::nearestTriangleHitCarriesVolumeAndInstanceIdentity()
{
  const QByteArray mesh = packedMeshWithTriangles(
      QList<int>{100, 200},
      QList<QList<float>>{
          QList<float>{0.0f, 0.0f, 2.0f,
                       1.0f, 0.0f, 2.0f,
                       0.0f, 1.0f, 2.0f},
          QList<float>{0.0f, 0.0f, 5.0f,
                       1.0f, 0.0f, 5.0f,
                       0.0f, 1.0f, 5.0f}});
  PrepareSceneData scene;
  scene.setPlateContext(0, 1, QList<int>{4, 7});
  scene.setModelMeshData(mesh, QList<int>{4, 7}, QList<int>{2, 6},
                         QList<int>{1, 3}, QList<int>{4, 7});

  const ObjectPicking::Hit hit = ObjectPicking::pick(
      QVector3D(0.25f, 0.25f, 10.0f), QVector3D(0.0f, 0.0f, -1.0f),
      scene.modelVertices(), scene.modelIndices(), scene.modelBatches());
  QVERIFY(hit.isValid());
  QCOMPARE(hit.sourceObjectIndex, 7);
  QCOMPARE(hit.volumeIndex, 6);
  QCOMPARE(hit.instanceIndex, 3);
}

void ObjectPickingTests::invalidAndDegenerateBatchesAreIgnored()
{
  QList<PrepareSceneData::ModelVertex> vertices;
  vertices << PrepareSceneData::ModelVertex{0.0f, 0.0f, 3.0f, 1.0f, 1.0f, 1.0f, 1.0f}
           << PrepareSceneData::ModelVertex{1.0f, 0.0f, 3.0f, 1.0f, 1.0f, 1.0f, 1.0f}
           << PrepareSceneData::ModelVertex{0.0f, 1.0f, 3.0f, 1.0f, 1.0f, 1.0f, 1.0f}
           << PrepareSceneData::ModelVertex{0.0f, 0.0f, 2.0f, 1.0f, 1.0f, 1.0f, 1.0f}
           << PrepareSceneData::ModelVertex{1.0f, 0.0f, 2.0f, 1.0f, 1.0f, 1.0f, 1.0f}
           << PrepareSceneData::ModelVertex{0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f}
           << PrepareSceneData::ModelVertex{0.5f, 0.5f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f}
           << PrepareSceneData::ModelVertex{1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};

  QList<PrepareSceneData::ModelBatch> batches;
  batches << PrepareSceneData::ModelBatch{101, -1, -1, -1, 0, 3, 0, 0, boundsFor(vertices, 0, 3)}
          << PrepareSceneData::ModelBatch{102, 5, 0, 0, 3, 2, 0, 0, boundsFor(vertices, 3, 2)}
          << PrepareSceneData::ModelBatch{103, 6, 0, 0, 5, 3, 0, 0, boundsFor(vertices, 5, 3)};

  const int hit = ObjectPicking::pickSourceObject(
      QVector3D(0.25f, 0.25f, 10.0f),
      QVector3D(0.0f, 0.0f, -1.0f),
      vertices,
      QList<quint32>(),
      batches);

  QCOMPARE(hit, -1);
}

void ObjectPickingTests::screenRayUsesGizmoMathAndSceneVertices()
{
  const LookDownZ camera;
  const auto [origin, direction] = GizmoMath::computeRay(
      camera.sxCenter(),
      camera.syCenter(),
      camera.viewSize,
      camera.projMatrix(),
      camera.viewMatrix());

  PrepareSceneData scene;
  fillTriangleScene(scene,
      QList<int>{42},
      QList<QList<float>>{
          QList<float>{-1.0f, -1.0f, 0.0f,
                       1.0f, -1.0f, 0.0f,
                       0.0f, 1.0f, 0.0f}});

  const int hit = ObjectPicking::pickSourceObject(
      origin,
      direction,
      scene.modelVertices(),
      scene.modelIndices(),
      scene.modelBatches());

  QCOMPARE(hit, 42);
}

void ObjectPickingTests::raycasterMatchesBruteForceOnCraftedScenes()
{
  // Two overlapping batches, nearest-hit across batch order.
  PrepareSceneData twoBatch;
  fillTriangleScene(twoBatch,
      QList<int>{4, 7},
      QList<QList<float>>{
          QList<float>{0.0f, 0.0f, 2.0f, 1.0f, 0.0f, 2.0f, 0.0f, 1.0f, 2.0f},
          QList<float>{0.0f, 0.0f, 5.0f, 1.0f, 0.0f, 5.0f, 0.0f, 1.0f, 5.0f}});

  // One batch whose triangle spans a wide area (exercises leaf splitting).
  PrepareSceneData wide;
  fillTriangleScene(wide,
      QList<int>{42},
      QList<QList<float>>{
          QList<float>{-30.0f, -30.0f, 0.0f, 30.0f, -30.0f, 0.0f,
                       30.0f, 30.0f, 0.0f}});

  for (float x = -2.0f; x <= 2.0f; x += 0.5f) {
    for (float y = -2.0f; y <= 2.0f; y += 0.5f) {
      assertRaycasterParity(twoBatch,
                            QVector3D(x, y, 10.0f),
                            QVector3D(0.0f, 0.0f, -1.0f));
      assertRaycasterParity(wide,
                            QVector3D(x, y, 10.0f),
                            QVector3D(0.0f, 0.0f, -1.0f));
    }
  }
  // Oblique rays against the wide triangle.
  assertRaycasterParity(wide,
                        QVector3D(-40.0f, 5.0f, 20.0f),
                        QVector3D(1.0f, -0.1f, -1.0f));
  assertRaycasterParity(wide,
                        QVector3D(40.0f, -5.0f, 20.0f),
                        QVector3D(-1.0f, 0.1f, -1.0f));

  // Both child boxes intersect each ray. Visit the closer subtree first
  // from either side, including when the ray starts inside the root.
  QList<int> layers;
  QList<QList<float>> faces;
  for (int i = 0; i < 65; ++i) {
    const float z = float(i) - 32.f;
    layers.append(i);
    faces.append({-4.f, -4.f, z, 4.f, -4.f, z, 0.f, 4.f, z});
  }
  PrepareSceneData stacked;
  fillTriangleScene(stacked, layers, faces);
  for (float z : {-40.f, -0.25f, 0.25f, 40.f})
    for (float dz : {-1.f, 1.f})
      assertRaycasterParity(stacked, QVector3D(0.f, 0.f, z), QVector3D(0.f, 0.f, dz));
}

void ObjectPickingTests::raycasterMatchesBruteForceOnRandomScene()
{
  PrepareSceneData scene;
  fillRandomBoxesScene(scene, 5, 60);

  PickingRaycaster raycaster;
  raycaster.build(scene.modelVertices(), scene.modelIndices(), scene.modelBatches());
  QVERIFY(raycaster.isValid());
  QCOMPARE(raycaster.triangleCount(), 5 * 60);
  QVERIFY(raycaster.nodeCount() > 0);

  quint32 raySeed = 0xDEADBEEFu;
  for (int i = 0; i < 24; ++i) {
    raySeed = raySeed * 1664525u + 1013904223u;
    const float ox = float((raySeed >> 8) & 0xFFu) / 255.0f * 24.0f - 12.0f;
    raySeed = raySeed * 1664525u + 1013904223u;
    const float oy = float((raySeed >> 8) & 0xFFu) / 255.0f * 24.0f - 12.0f;
    raySeed = raySeed * 1664525u + 1013904223u;
    const float oz = float((raySeed >> 8) & 0xFFu) / 255.0f * 12.0f + 8.0f;
    assertRaycasterParity(scene,
                          QVector3D(ox, oy, oz),
                          QVector3D(0.05f, 0.0f, -1.0f));
  }
}

void ObjectPickingTests::raycasterNeverHitsInvalidBatchTriangles()
{
  // Same situation as invalidAndDegenerateBatchesAreIgnored: the batch
  // carries a geometrically hittable triangle but an invalid identity, so it
  // must never enter the BVH.
  QList<PrepareSceneData::ModelVertex> vertices;
  vertices << PrepareSceneData::ModelVertex{0.0f, 0.0f, 3.0f, 1.0f, 1.0f, 1.0f, 1.0f}
           << PrepareSceneData::ModelVertex{1.0f, 0.0f, 3.0f, 1.0f, 1.0f, 1.0f, 1.0f}
           << PrepareSceneData::ModelVertex{0.0f, 1.0f, 3.0f, 1.0f, 1.0f, 1.0f, 1.0f};

  QList<PrepareSceneData::ModelBatch> batches;
  batches << PrepareSceneData::ModelBatch{101, -1, -1, -1, 0, 3, 0, 0,
                                          boundsFor(vertices, 0, 3)};

  PickingRaycaster raycaster;
  raycaster.build(vertices, QList<quint32>(), batches);
  QVERIFY(!raycaster.isValid());

  const ObjectPicking::Hit hit = raycaster.pick(
      QVector3D(0.25f, 0.25f, 10.0f), QVector3D(0.0f, 0.0f, -1.0f),
      vertices, QList<quint32>(), batches);
  QVERIFY(!hit.isValid());
}

void ObjectPickingTests::sceneRaycasterRebuildsAfterMeshChange()
{
  // Empty scene: valid empty raycaster, no hit, no crash.
  PrepareSceneData scene;
  PickingRaycaster *raycaster = scene.pickingRaycaster();
  QVERIFY(raycaster != nullptr);
  QVERIFY(!raycaster->isValid());
  QVERIFY(!scene
               .pickingRaycaster()
               ->pick(QVector3D(0.0f, 0.0f, 5.0f),
                      QVector3D(0.0f, 0.0f, -1.0f),
                      scene.modelVertices(), scene.modelIndices(), scene.modelBatches())
               .isValid());

  // First mesh: one triangle of object 11.
  const QList<int> firstObjects{11};
  const QList<QList<float>> firstTris{
      QList<float>{0.0f, 0.0f, 2.0f, 1.0f, 0.0f, 2.0f, 0.0f, 1.0f, 2.0f}};
  scene.clearDirtyFlags();
  scene.setPlateContext(0, 1, firstObjects);
  scene.setModelMeshData(packedMeshWithTriangles(QList<int>{100}, firstTris),
                         firstObjects, firstObjects);
  QCOMPARE(scene.pickingRaycaster()->triangleCount(), 1);
  QCOMPARE(scene.pickingRaycaster()
               ->pick(QVector3D(0.25f, 0.25f, 10.0f),
                      QVector3D(0.0f, 0.0f, -1.0f),
                      scene.modelVertices(), scene.modelIndices(), scene.modelBatches())
               .sourceObjectIndex,
           11);

  // Replacement mesh (same scene object): the cached tree must reflect the
  // new geometry, not the first mesh.
  const QList<int> secondObjects{13};
  const QList<QList<float>> secondTris{
      QList<float>{5.0f, 5.0f, 1.0f, 6.0f, 5.0f, 1.0f, 5.0f, 6.0f, 1.0f}};
  scene.clearDirtyFlags();
  scene.setPlateContext(0, 1, secondObjects);
  scene.setModelMeshData(packedMeshWithTriangles(QList<int>{200}, secondTris),
                         secondObjects, secondObjects);
  const ObjectPicking::Hit moved = scene.pickingRaycaster()->pick(
      QVector3D(0.25f, 0.25f, 10.0f), QVector3D(0.0f, 0.0f, -1.0f),
      scene.modelVertices(), scene.modelIndices(), scene.modelBatches());
  QVERIFY(!moved.isValid());
  QCOMPARE(scene.pickingRaycaster()->triangleCount(), 1);
  QCOMPARE(scene.pickingRaycaster()
               ->pick(QVector3D(5.5f, 5.5f, 10.0f),
                      QVector3D(0.0f, 0.0f, -1.0f),
                      scene.modelVertices(), scene.modelIndices(), scene.modelBatches())
               .sourceObjectIndex,
           13);
}

// ===========================================================================
// X3: gizmo grabber precise picking (exact body hit, no proximity threshold)
//
// Camera rig: eye (0,0,40) looking at the origin, so gizmoWorldScale =
// max(40*0.15, 5) = 6.0 and every drawn body is comfortably inside the
// 45-degree frustum (half-extent at z=0 is tan(22.5)*40 = 16.57). Body
// geometry in world units at scale 6.0 (gizmo-local * 6.0):
//   move cone   axial [4.68, 6.0], base radius 0.33 -> apex 0
//   scale box   center (4.68,0,0), half extents 0.24
//   rings       center-circle radius 4.2, tube radius 0.21
// Old heuristic thresholds for comparison: move 6*0.08 = 0.48, rotate/scale
// 6*0.10 = 0.60 world units - the negative cases below sit inside those old
// thresholds but outside the drawn bodies, pinning that the threshold
// heuristic is gone.
// ===========================================================================

void ObjectPickingTests::gizmoMovePickHitsDrawnConeBody()
{
  LookDownZ cam;
  cam.eyeZ = 40.0f;
  const QMatrix4x4 proj = cam.projMatrix();
  const QMatrix4x4 view = cam.viewMatrix();
  const QVector3D gizmoCenter{0, 0, 0};

  // Halfway up the X cone, 0.05 from the axis: strictly inside the body
  // (cone radius there is ~0.165).
  const QPointF cursor = worldToScreen(QVector3D(5.34f, 0.05f, 0.0f),
                                       proj, view, cam.viewSize);
  const int ax = GizmoMath::pickMoveAxis(float(cursor.x()), float(cursor.y()),
                                         cam.viewSize, proj, view,
                                         gizmoCenter, QVector3D(0.0f, 0.0f, cam.eyeZ),
                                         /*hasSelection=*/true);
  QCOMPARE(ax, 1);
}

void ObjectPickingTests::gizmoMovePickMissesRadialGapThatOldThresholdAccepted()
{
  LookDownZ cam;
  cam.eyeZ = 40.0f;
  const QMatrix4x4 proj = cam.projMatrix();
  const QMatrix4x4 view = cam.viewMatrix();
  const QVector3D gizmoCenter{0, 0, 0};

  // Same axial position but 0.3 off the X axis: outside the drawn cone
  // (~0.165 there) yet inside the old 0.48 world-unit threshold, which used
  // to report a hit. The ray must now miss everything -> 0.
  const QPointF cursor = worldToScreen(QVector3D(5.34f, 0.30f, 0.0f),
                                       proj, view, cam.viewSize);
  const int ax = GizmoMath::pickMoveAxis(float(cursor.x()), float(cursor.y()),
                                         cam.viewSize, proj, view,
                                         gizmoCenter, QVector3D(0.0f, 0.0f, cam.eyeZ),
                                         /*hasSelection=*/true);
  QCOMPARE(ax, 0);
}

void ObjectPickingTests::gizmoScalePickHitsBoxHandleAndMissesRadialGap()
{
  LookDownZ cam;
  cam.eyeZ = 40.0f;
  const QMatrix4x4 proj = cam.projMatrix();
  const QMatrix4x4 view = cam.viewMatrix();
  const QVector3D gizmoCenter{0, 0, 0};

  // Inside the X box handle (|y|,|z| <= 0.24): hit -> axis 1.
  QPointF cursor = worldToScreen(QVector3D(4.68f, 0.10f, 0.10f),
                                 proj, view, cam.viewSize);
  int ax = GizmoMath::pickScaleAxis(float(cursor.x()), float(cursor.y()),
                                    cam.viewSize, proj, view,
                                    gizmoCenter, QVector3D(0.0f, 0.0f, cam.eyeZ),
                                    /*hasSelection=*/true);
  QCOMPARE(ax, 1);

  // 0.4 off the axis at the box's axial position: outside the 0.24 half
  // extent but inside the old 0.60 threshold -> must miss now.
  cursor = worldToScreen(QVector3D(4.68f, 0.40f, 0.0f), proj, view,
                         cam.viewSize);
  ax = GizmoMath::pickScaleAxis(float(cursor.x()), float(cursor.y()),
                                cam.viewSize, proj, view,
                                gizmoCenter, QVector3D(0.0f, 0.0f, cam.eyeZ),
                                /*hasSelection=*/true);
  QCOMPARE(ax, 0);
}

void ObjectPickingTests::gizmoRotatePickHitsRingTubeAndMissesBeyondTube()
{
  LookDownZ cam;
  cam.eyeZ = 40.0f;
  const QMatrix4x4 proj = cam.projMatrix();
  const QMatrix4x4 view = cam.viewMatrix();
  const QVector3D gizmoCenter{0, 0, 0};

  // On the Z ring's center circle at 45 degrees: inside the tube (radius
  // 0.21) and clear of the X/Y rings (1.23 from their circles) -> axis 3.
  QPointF cursor = worldToScreen(QVector3D(2.97f, 2.97f, 0.0f),
                                 proj, view, cam.viewSize);
  int ax = GizmoMath::pickRotateAxis(float(cursor.x()), float(cursor.y()),
                                     cam.viewSize, proj, view,
                                     gizmoCenter, QVector3D(0.0f, 0.0f, cam.eyeZ),
                                     /*hasSelection=*/true);
  QCOMPARE(ax, 3);

  // 0.35 beyond the center circle (radially outward at 45 degrees): outside
  // the 0.21 tube but inside the old 0.60 threshold -> must miss now.
  cursor = worldToScreen(QVector3D(3.2244f, 3.2244f, 0.0f), proj, view,
                         cam.viewSize);
  ax = GizmoMath::pickRotateAxis(float(cursor.x()), float(cursor.y()),
                                 cam.viewSize, proj, view,
                                 gizmoCenter, QVector3D(0.0f, 0.0f, cam.eyeZ),
                                 /*hasSelection=*/true);
  QCOMPARE(ax, 0);
}

// ===========================================================================
// S4 (audit 2026-10-10 ch.4): pick/render shared transform chain.
//
// The scene: a 10x10 raw ITS quad (slic3r frame, volume-local, pre-volMat --
// exactly what ProjectService::volumeMeshIts hands the stage-2 raycaster)
// split into two facets by the (0,0)-(10,10) diagonal, on an instance
// rotated 90° about the slic3r Z axis (the "imported then rotated" case
// that produced the pre-S4 rotated ghost) with the production plate
// normalization shift applied. The render truth is the real scene compose:
// a decomposed 'MDS2' blob (volume-local GL vertices A·v) plus the S3
// instance channel matrix, consumed by PrepareSceneData -- the same parse +
// compose the renderer walks every frame.
// ===========================================================================

void ObjectPickingTests::rotatedInstanceChainPlacesRawFacetWhereRenderDrawsIt()
{
  const QVector3D raw[4] = {
      {0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f},
      {0.0f, 10.0f, 0.0f}, {10.0f, 10.0f, 0.0f}};
  const int facet0[3] = {0, 1, 2};
  const int facet1[3] = {1, 3, 2};

  // Instance: 90° about slic3r Z; plate shift = the normalization center.
  QMatrix4x4 instMat;
  instMat.rotate(90.0f, 0.0f, 0.0f, 1.0f);
  const QVector3D plateShift(110.0f, 0.0f, -110.0f);

  // The S3 channel entry, composed exactly like the production spelling
  // (ProjectService::glWorldInstanceMatrix): conjugate first, then the
  // QMatrix4x4::translate plate-shift append.
  const QMatrix4x4 A = OWzx::SceneTransforms::slic3rToGlAxes();
  QMatrix4x4 channel = A * instMat * A.inverted();
  channel.translate(plateShift);

  // Render side: the v2 blob + channel through the real scene compose.
  const auto bakeGL = [&A](const QVector3D &v) { return A.map(v); };
  const auto toWorld = [&channel, &A](const QVector3D &v) {
    return channel.map(A.map(v));
  };
  QVector3D bmin(1e30f, 1e30f, 1e30f);
  QVector3D bmax(-1e30f, -1e30f, -1e30f);
  QByteArray blob;
  appendInt32(blob, 0x3244534D); // 'MDS2' little-endian (ProjectService kMeshBlobMagicV2)
  appendInt32(blob, 1);          // one batch
  appendInt32(blob, 777);        // render object id (stable-id stand-in)
  appendInt32(blob, 2);          // two triangles
  for (int f = 0; f < 2; ++f) {
    const int *fac = (f == 0) ? facet0 : facet1;
    for (int k = 0; k < 3; ++k) {
      const QVector3D g = bakeGL(raw[fac[k]]);
      appendFloat(blob, g.x());
      appendFloat(blob, g.y());
      appendFloat(blob, g.z());
      const QVector3D w = toWorld(raw[fac[k]]);
      bmin = QVector3D(std::min(bmin.x(), w.x()), std::min(bmin.y(), w.y()),
                       std::min(bmin.z(), w.z()));
      bmax = QVector3D(std::max(bmax.x(), w.x()), std::max(bmax.y(), w.y()),
                       std::max(bmax.z(), w.z()));
    }
  }
  const float trailer[6] = {bmin.x(), bmin.y(), bmin.z(),
                            bmax.x(), bmax.y(), bmax.z()};
  for (float value : trailer)
    appendFloat(blob, value);

  PrepareSceneData scene;
  scene.clearDirtyFlags();
  scene.setPlateContext(0, 1, QList<int>{42});
  scene.setModelMeshData(blob,
                         QList<int>{42}, QList<int>{0}, QList<int>{0},
                         QList<int>{42},
                         QList<int>{0}, QList<int>{1}, QList<int>{1},
                         QList<QVector4D>(),
                         QList<QMatrix4x4>{channel});

  // (1) Chain parity -- the S4 pick chain places every raw ITS vertex on the
  // rendered vertex. The pre-S4 frame-mixed candidate transform (GL-mapped
  // translation + slic3r rotation, no volume matrix, no plate shift) placed
  // rotated geometry elsewhere: the ghost.
  const QMatrix4x4 chain = OWzx::SceneTransforms::volumeWorldMatrix(channel);
  const auto verts = scene.modelVertices();
  QCOMPARE(verts.size(), 6);
  int renderedIdx = 0;
  for (int f = 0; f < 2; ++f) {
    const int *fac = (f == 0) ? facet0 : facet1;
    for (int k = 0; k < 3; ++k) {
      const QVector3D world = chain.map(raw[fac[k]]);
      const PrepareSceneData::ModelVertex &mv = verts.at(renderedIdx++);
      QVERIFY(std::abs(world.x() - mv.x) < 1e-3f);
      QVERIFY(std::abs(world.y() - mv.y) < 1e-3f);
      QVERIFY(std::abs(world.z() - mv.z) < 1e-3f);
    }
  }

  // Ghost control: the un-rotated placement (what a frame-mixed transform
  // effectively tests against) is far away from the rendered geometry.
  {
    QMatrix4x4 naive;
    naive.translate(plateShift);
    const float miss = (naive.map(A.map(raw[3])) - chain.map(raw[3])).length();
    QVERIFY(miss > 10.0f);
  }

  // (2) Highlight parity -- the cursor ray through the chain-mapped facet-1
  // centroid (perpendicular to the rendered facet) hits OUR object on the
  // render side, and the hit position un-chains onto the RAW facet 1: the
  // same facet the paint/measure stage-2 raycast resolves through this
  // chain. Under the pre-S4 mixed transform the resolved facet was a
  // rotated ghost the render never highlighted.
  const QVector3D rawCentroid(
      (raw[1].x() + raw[3].x() + raw[2].x()) / 3.0f,
      (raw[1].y() + raw[3].y() + raw[2].y()) / 3.0f,
      (raw[1].z() + raw[3].z() + raw[2].z()) / 3.0f);
  const QVector3D facetNormal =
      chain.mapVector(QVector3D(0.0f, 0.0f, 1.0f)).normalized();
  const QVector3D aim = chain.map(rawCentroid);

  const ObjectPicking::Hit render = ObjectPicking::pick(
      aim + facetNormal * 50.0f, -facetNormal,
      scene.modelVertices(), scene.modelIndices(), scene.modelBatches());
  QVERIFY(render.isValid());
  QCOMPARE(render.sourceObjectIndex, 42);
  QCOMPARE(render.volumeIndex, 0);
  QCOMPARE(render.instanceIndex, 0);

  const QMatrix4x4 chainInv = chain.inverted();
  const QVector3D local = chainInv.map(render.position);
  QVERIFY(pointInFacetXY(local, raw[1], raw[3], raw[2]));  // resolved facet 1
  QVERIFY(!pointInFacetXY(local, raw[0], raw[1], raw[2])); // not facet 0

  // (3) Direction back-conversion: the GL-frame facet normal returns to the
  // raw slic3r normal through the axes permutation (the flatten path feeds
  // its rotation math with slic3r-frame normals).
  const QVector3D backNormal =
      OWzx::SceneTransforms::glDirectionToSlic3r(facetNormal);
  QVERIFY(std::abs(backNormal.x()) < 1e-4f);
  QVERIFY(std::abs(backNormal.y()) < 1e-4f);
  QVERIFY(backNormal.z() > 0.99f);
}

void ObjectPickingTests::heightBandAxisIsRenderUpNotDepth()
{
  // Same rig as rotatedInstanceChainPlacesRawFacetWhereRenderDrawsIt: a
  // 90°-about-slic3r-Z instance with the production plate shift. Under this
  // instance the height axis (GL world Y) is NOT the GL chain's z column
  // (depth) -- the exact mix-up that silently re-anchored the MMU/height-
  // range band along the desktop depth axis.
  QMatrix4x4 instMat;
  instMat.rotate(90.0f, 0.0f, 0.0f, 1.0f);
  const QVector3D plateShift(110.0f, 0.0f, -110.0f);
  const QMatrix4x4 A = OWzx::SceneTransforms::slic3rToGlAxes();
  QMatrix4x4 channel = A * instMat * A.inverted();
  channel.translate(plateShift);
  const QMatrix4x4 chain = OWzx::SceneTransforms::volumeWorldMatrix(channel);
  // The height frame the vendored HeightRange cursor needs: A^T * chain
  // (A^T == A^-1 exactly -- +-1 orthonormal permutation). Production spells
  // it as OWzx::glToSlic3rAxes() * chain under HAS_LIBSLIC3R.
  const QMatrix4x4 heightFrame = A.transposed() * chain;

  // A raw mesh column along the height axis (slic3r Z): rotation about Z
  // preserves raw z, so world height must track raw z monotonically.
  const QVector3D column[3] = {
      {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 5.0f}, {0.0f, 0.0f, 10.0f}};
  float prevHeight = -1e30f;
  for (const QVector3D &v : column) {
    const QVector3D gl = chain.map(v);
    const float height = heightFrame.map(v).z();
    // (1) The band axis IS the render up axis: height-frame z == GL world y
    // (GL Y is up in the scene the mesh renders in).
    QVERIFY(std::abs(height - gl.y()) < 1e-3f);
    // (2) Monotone with mesh height, and actually carrying the raw height
    // through the rotated instance (band [z, z+h] lands where the mesh is).
    QVERIFY(height > prevHeight);
    QVERIFY(std::abs(height - v.z()) < 1e-3f); // rotZ(90) preserves raw z
    // (3) Regression discriminator: the GL chain's z column is the depth
    // axis -- anchoring the band on it (the S4 regression) selects a
    // different axis entirely (here: ~110mm plate-shift depth vs the mm-
    // scale height).
    QVERIFY(std::abs(gl.z() - height) > 1.0f);
    prevHeight = height;
  }

  // The flat quad from the parity slot: heights order with raw z (=0 there),
  // and every quad vertex also satisfies the axis identity.
  const QVector3D raw[4] = {
      {0.0f, 0.0f, 0.0f}, {10.0f, 0.0f, 0.0f},
      {0.0f, 10.0f, 0.0f}, {10.0f, 10.0f, 0.0f}};
  for (const QVector3D &v : raw) {
    QVERIFY(std::abs(heightFrame.map(v).z() - chain.map(v).y()) < 1e-3f);
  }
}

void ObjectPickingTests::gizmoWorldScaleFormulaSingleSourced()
{
  // The S4 single source: max(distance * 0.15, 5.0). 40 units -> 6.0 (the
  // X3 grabber-picking rig above); 5 units -> the 5.0 floor wins.
  QCOMPARE(GizmoMath::gizmoWorldScale(QVector3D(0.0f, 0.0f, 0.0f),
                                      QVector3D(0.0f, 0.0f, 40.0f)),
           6.0f);
  QCOMPARE(GizmoMath::gizmoWorldScale(QVector3D(3.0f, 4.0f, 0.0f),
                                      QVector3D(0.0f, 0.0f, 0.0f)),
           5.0f);
}

void ObjectPickingTests::sceneSnapshotZeroCopyPickingMatchesBruteForceAcrossTransforms()
{
  // Build one immutable volume-local unit quad (2 triangles on local z=0, x/y in [-5, 5]).
  std::vector<float> positions = {
      -5.0f, -5.0f, 0.0f,
       5.0f, -5.0f, 0.0f,
       5.0f,  5.0f, 0.0f,
      -5.0f,  5.0f, 0.0f};
  std::vector<quint32> indices = {0, 1, 2, 0, 2, 3};
  PrepareSceneData::ModelBounds localBounds{-5.0f, -5.0f, 0.0f, 5.0f, 5.0f, 0.0f};
  auto sharedChunk = OWzx::MeshChunk::create(
      42, nullptr, std::array<double, 16>{}, false,
      std::move(positions), std::move(indices), localBounds);
  QVERIFY(!sharedChunk->hasBuiltRaycaster());

  // Two instances sharing the exact same MeshChunk:
  //  - Instance 0: translated + rotated + non-uniformly scaled at z = 10
  //  - Instance 1: mirrored (det < 0) + translated at z = 20
  QMatrix4x4 mat0;
  mat0.translate(10.0f, 2.0f, 10.0f);
  mat0.rotate(30.0f, QVector3D(0.0f, 0.0f, 1.0f));
  mat0.scale(2.0f, 1.5f, 1.0f);

  QMatrix4x4 mat1;
  mat1.translate(10.0f, 2.0f, 20.0f);
  mat1.scale(-1.0f, 1.0f, 1.0f);

  auto snap = std::make_shared<OWzx::SceneSnapshot>();
  for (int inst = 0; inst < 2; ++inst) {
    OWzx::SceneBatchSnapshot batch;
    batch.renderObjectId = inst + 1;
    batch.sourceObjectIndex = inst;
    batch.volumeIndex = 0;
    batch.instanceIndex = inst;
    batch.blobIndex = inst;
    batch.worldTransform = (inst == 0) ? mat0 : mat1;
    batch.worldBounds = OWzx::SceneSnapshot::transformBounds(localBounds, batch.worldTransform);
    batch.chunk = sharedChunk;
    snap->batches.append(std::move(batch));
  }

  OWzx::SceneRenderStore store;
  store.publishSceneSnapshot(std::move(snap));
  const auto published = store.sceneSnapshot();
  QVERIFY(published != nullptr);

  // Build world-composed PrepareSceneData from the same SceneSnapshot as reference.
  PrepareSceneData refScene;
  refScene.setSceneSnapshot(published, {0, 1}, /*filterByActiveSources=*/true,
                            {}, /*expandIndexedToSoup=*/false, /*composeWorld=*/true);

  const QList<QPair<QVector3D, QVector3D>> testRays = {
      // Ray from +Z toward -Z: hits instance 1 (z=20) before instance 0 (z=10).
      {QVector3D(10.0f, 2.0f, 50.0f), QVector3D(0.0f, 0.0f, -1.0f)},
      // Ray from -Z toward +Z: hits instance 0 (z=10) before instance 1 (z=20).
      {QVector3D(10.0f, 2.0f, -50.0f), QVector3D(0.0f, 0.0f, 1.0f)},
      // Off-center hit on the larger scaled instance 0 only (misses instance 1).
      {QVector3D(17.5f, 2.0f, 50.0f), QVector3D(0.0f, 0.0f, -1.0f)},
      // Complete miss.
      {QVector3D(100.0f, 100.0f, 50.0f), QVector3D(0.0f, 0.0f, -1.0f)},
  };

  for (const auto &ray : testRays) {
    const ObjectPicking::Hit brute = ObjectPicking::pick(
        ray.first, ray.second,
        refScene.modelVertices(), refScene.modelIndices(), refScene.modelBatches());
    const ObjectPicking::Hit zeroCopy = published->pick(
        ray.first, ray.second, {0, 1}, /*filterByActiveSources=*/true);

    QCOMPARE(zeroCopy.isValid(), brute.isValid());
    QCOMPARE(zeroCopy.sourceObjectIndex, brute.sourceObjectIndex);
    QCOMPARE(zeroCopy.volumeIndex, brute.volumeIndex);
    QCOMPARE(zeroCopy.instanceIndex, brute.instanceIndex);
    if (brute.isValid()) {
      QVERIFY(std::abs(zeroCopy.distance - brute.distance) <= 1e-3f);
      QVERIFY((zeroCopy.position - brute.position).length() <= 1e-3f);
      QVERIFY((zeroCopy.normal - brute.normal).length() <= 1e-4f);
      QVERIFY(qAbs(zeroCopy.normal.length() - 1.f) < 1e-4f);
    }
  }

  // Shared local BVH was built lazily once and survives transform-only updates.
  QVERIFY(sharedChunk->hasBuiltRaycaster());
  const PickingRaycaster *bvhBefore = sharedChunk->localRaycaster();
  const quint64 topoBefore = store.sceneTopologyRevision();

  // Move instance 1 far away via transform-only fast path; now the +Z ray hits instance 0.
  QMatrix4x4 mat1Moved;
  mat1Moved.translate(200.0f, 0.0f, 20.0f);
  QVERIFY(store.updateSceneTransforms({mat0, mat1Moved}));
  QCOMPARE(store.sceneTopologyRevision(), topoBefore);
  QCOMPARE(sharedChunk->localRaycaster(), bvhBefore);

  const ObjectPicking::Hit movedHit = store.sceneSnapshot()->pick(
      QVector3D(10.0f, 2.0f, 50.0f), QVector3D(0.0f, 0.0f, -1.0f),
      {0, 1}, /*filterByActiveSources=*/true);
  QVERIFY(movedHit.isValid());
  QCOMPARE(movedHit.sourceObjectIndex, 0);
  QVERIFY(std::abs(movedHit.distance - 40.0f) <= 1e-3f);
}

void ObjectPickingTests::localBvhPicksOriginalCornersAfterFilteringLargeChunk()
{
  // Exercise the large-chunk build with both dense and filtered input. The
  // two omitted entries come from different validation branches.
  // Stay above the parallel partition threshold even after filtering.
  constexpr quint32 triangleCount = 262147;
  constexpr quint32 nonFiniteTriangle = triangleCount / 2;
  std::vector<float> positions;
  std::vector<quint32> indices;
  positions.reserve(triangleCount * 9);
  indices.reserve(triangleCount * 3);
  for (quint32 i = 0; i < triangleCount; ++i) {
    const float x = float(i * 2);
    positions.insert(positions.end(), {x, 0.f, 0.f, x + 1.f, 0.f, 0.f, x, 1.f, 0.f});
    indices.insert(indices.end(), {i * 3, i * 3 + 1, i * 3 + 2});
  }

  PickingRaycaster raycaster;
  for (bool filtered : {false, true}) {
    if (filtered) {
      indices[0] = triangleCount * 3;
      positions[nonFiniteTriangle * 9] = std::numeric_limits<float>::quiet_NaN();
    }
    raycaster.buildPositions(positions, indices);
    QCOMPARE(raycaster.triangleCount(), int(triangleCount) - (filtered ? 2 : 0));
    for (quint32 triangle : {0u, 1u, nonFiniteTriangle - 1, nonFiniteTriangle,
                            nonFiniteTriangle + 1, triangleCount - 1}) {
      const QVector3D origin(float(triangle * 2) + 0.25f, 0.25f, 2.f);
      const bool expectedHit = !filtered || (triangle != 0 && triangle != nonFiniteTriangle);
      float distance = -1.f;
      QCOMPARE(raycaster.pickPositions(origin, QVector3D(0.f, 0.f, -1.f),
                                       positions, indices, 10.f, distance), expectedHit);
      if (expectedHit) {
        QCOMPARE(distance, 2.f);
        float unchanged = -1.f;
        QVERIFY(!raycaster.pickPositions(origin, QVector3D(0.f, 0.f, -1.f),
                                         positions, indices, distance, unchanged));
        QCOMPARE(unchanged, -1.f);
      }
    }
  }
}

void ObjectPickingTests::preparePicksParkedInstancesWithoutOpeningOtherBeds()
{
  using namespace OWzx;
  const PrepareSceneData::ModelBounds bounds{-1.f, -1.f, 0.f, 1.f, 1.f, 0.f};
  const auto mesh = MeshChunk::create(42, nullptr, {}, false,
      {-1.f, -1.f, 0.f, 1.f, -1.f, 0.f, 0.f, 1.f, 0.f}, {0, 1, 2}, bounds);
  auto scene = std::make_shared<SceneSnapshot>();
  auto add = [&](int source, int instance, float x, float z) {
    SceneBatchSnapshot batch;
    batch.sourceObjectIndex = source;
    batch.instanceIndex = instance;
    batch.volumeIndex = 0;
    batch.chunk = mesh;
    batch.worldTransform.translate(x, 0.f, z);
    batch.worldBounds = SceneSnapshot::transformBounds(bounds, batch.worldTransform);
    scene->batches.append(batch);
  };
  add(0, 0, 0.f, 0.f); // current bed
  add(0, 1, 4.f, 2.f); // other bed, in front of a parked sibling
  add(0, 2, 4.f, 0.f);
  add(1, 0, 8.f, 0.f); // entirely outside, no current source index
  scene->batches.last().printable = false; // the eye controls slicing, not picking
  SceneSnapshot::InstancePlates owners{{{0, 0}, 0}, {{0, 1}, 1}};
  scene->instancePlates = owners;
  SceneRenderStore store;
  store.publishSceneSnapshot(std::move(scene));
  const auto before = store.sceneSnapshot();
  const QVector3D down(0.f, 0.f, -1.f);
  const QVector3D overlap(4.f, 0.f, 10.f);
  const QVector3D outside(8.f, 0.f, 10.f);
  QCOMPARE(before->pick(overlap, down, {0}, true, true, 0).instanceIndex, 2);
  QCOMPARE(before->pick(overlap, down, {0}, true, false, 0).instanceIndex, 2);
  QCOMPARE(before->pick(outside, down, {}, true, false, 2).sourceObjectIndex, 1);
  QCOMPARE(before->pick(overlap, down, {0}, true, false, 1).instanceIndex, 1);
  QCOMPARE(before->pick(overlap, down).instanceIndex, 1); // assembly
  QVERIFY(!before->pick(outside, down, {0}, true).isValid()); // preview
  const auto rectangle = before->toMetadataBatches({0}, true, 0);
  QCOMPARE(rectangle.size(), 3);
  QCOMPARE(rectangle.at(0).instanceIndex, 0);
  QCOMPARE(rectangle.at(1).instanceIndex, 2);
  QCOMPARE(rectangle.at(2).sourceObjectIndex, 1);

  // The final drag frame already supplied the transform. Reassignment alone
  // must invalidate cached bounds for selection without rebuilding the BVH.
  QVERIFY(!store.updateInstancePlates(owners));
  owners.insert({1, 0}, 1);
  QVERIFY(store.updateInstancePlates(owners));
  const auto after = store.sceneSnapshot();
  QVERIFY(after->revision > before->revision);
  QCOMPARE(after->topologyRevision, before->topologyRevision);
  QCOMPARE(after->transformRevision, before->transformRevision);
  QCOMPARE(after->batches.last().chunk.get(), mesh.get());
  QVERIFY(!after->pick(outside, down, {0}, true, false, 0).isValid());
  QCOMPARE(after->toMetadataBatches({0}, true, 0).size(), 2);
  QCOMPARE(after->pick(outside, down, {0, 1}, true, false, 1).sourceObjectIndex, 1);
  QVERIFY(before->pick(outside, down, {0}, true, false, 0).isValid());

  // Deleting the only occupied bed leaves a valid but empty membership map.
  QVERIFY(store.updateInstancePlates({}));
  QCOMPARE(store.sceneSnapshot()->toMetadataBatches({}, true, 0).size(), 4);
  QVERIFY(store.sceneSnapshot()->pick(outside, down, {}, true, false, 0).isValid());
  QVERIFY(!store.sceneSnapshot()->pick(outside, down, {}, true).isValid());
}

QTEST_MAIN(ObjectPickingTests)
#include "ObjectPickingTests.moc"
