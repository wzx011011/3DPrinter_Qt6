#include <QCoreApplication>
#include <QMouseEvent>
#include <QSignalSpy>
#include <QtTest>
#include <cstring>

#include "core/debug/CrashHandlerWin.h"
#include "qml_gui/Renderer/RhiViewport.h"
#include "core/rendering/MeshBufferPool.h"
#include "core/rendering/SceneRenderStore.h"
#include "core/rendering/ViewportContextHit.h"

namespace
{
  template <typename Viewport>
  void sendRightClick(Viewport &viewport, const QPointF &position)
  {
    QMouseEvent press(QEvent::MouseButtonPress, position, position,
                      Qt::RightButton, Qt::RightButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&viewport, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, position, position,
                        Qt::RightButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&viewport, &release);
  }

  template <typename Viewport>
  void sendLeftClick(Viewport &viewport, const QPointF &position)
  {
    QMouseEvent press(QEvent::MouseButtonPress, position, position,
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&viewport, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, position, position,
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&viewport, &release);
  }

  template <typename Viewport>
  void sendRightDrag(Viewport &viewport, const QPointF &start, const QPointF &end)
  {
    QMouseEvent press(QEvent::MouseButtonPress, start, start,
                      Qt::RightButton, Qt::RightButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&viewport, &press);
    QMouseEvent move(QEvent::MouseMove, end, end,
                     Qt::NoButton, Qt::RightButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&viewport, &move);
    QMouseEvent release(QEvent::MouseButtonRelease, end, end,
                        Qt::RightButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&viewport, &release);
  }

  std::shared_ptr<OWzx::SceneSnapshot> buildModelSnapshot()
  {
    std::vector<float> positions = {
        -60.0f, 0.0f, -60.0f,
         60.0f, 0.0f, -60.0f,
          0.0f, 0.0f,  60.0f};
    std::vector<quint32> indices = {0, 1, 2};
    PrepareSceneData::ModelBounds bounds{-60.0f, 0.0f, -60.0f, 60.0f, 0.0f, 60.0f};
    auto chunk = OWzx::MeshChunk::create(
        1, nullptr, std::array<double, 16>{}, false,
        std::move(positions), std::move(indices), bounds);

    auto snap = std::make_shared<OWzx::SceneSnapshot>();
    snap->worldBounds = bounds;
    snap->hasWorldBounds = true;
    OWzx::SceneBatchSnapshot batch;
    batch.renderObjectId = 101;
    batch.sourceObjectIndex = 7;
    batch.volumeIndex = 2;
    batch.instanceIndex = 3;
    batch.blobIndex = 0;
    batch.worldBounds = bounds;
    batch.chunk = std::move(chunk);
    snap->batches.append(std::move(batch));
    return snap;
  }

  template <typename Viewport>
  void configureViewport(Viewport &viewport, bool includeModel)
  {
    viewport.setWidth(220);
    viewport.setHeight(220);
    viewport.setBedWidth(200.0f);
    viewport.setBedDepth(200.0f);
    viewport.setBedOriginX(-100.0f);
    viewport.setBedOriginY(-100.0f);
    viewport.setCurrentPlateIndex(0);
    viewport.setPlateCount(1);
    viewport.setActivePlateObjectIndices(includeModel ? QVariantList{7} : QVariantList{});
    viewport.setMeshBatchSourceObjectIndices(includeModel ? QVariantList{7} : QVariantList{});
    viewport.setMeshBatchVolumeIndices(includeModel ? QVariantList{2} : QVariantList{});
    viewport.setMeshBatchInstanceIndices(includeModel ? QVariantList{3} : QVariantList{});
    auto *store = new OWzx::SceneRenderStore(&viewport);
    if (includeModel)
      store->publishSceneSnapshot(buildModelSnapshot());
    viewport.setRenderStore(store);
    viewport.requestFitView(0.0f, 0.0f, 0.0f, 100.0f);
    viewport.requestViewPreset(0);
  }

  template <typename Viewport>
  void verifyMenuRequest(Viewport &viewport,
                         const QPointF &position,
                         int expectedTarget,
                         int expectedSource = -1,
                         int expectedVolume = -1,
                         int expectedInstance = -1)
  {
    QSignalSpy spy(&viewport, &Viewport::contextMenuRequested);
    sendRightClick(viewport, position);
    QCOMPARE(spy.count(), 1);
    const QList<QVariant> arguments = spy.takeFirst();
    QCOMPARE(arguments.at(0).toInt(), expectedTarget);
    QCOMPARE(arguments.at(1).toInt(), expectedSource);
    QCOMPARE(arguments.at(2).toInt(), expectedVolume);
    QCOMPARE(arguments.at(3).toInt(), expectedInstance);
    QCOMPARE(arguments.at(4).toInt(), expectedTarget == int(ViewportContextTarget::Empty) ? -1 : 0);
    QCOMPARE(arguments.at(5).toDouble(), position.x());
    QCOMPARE(arguments.at(6).toDouble(), position.y());
  }
}

class ViewportContextMenuTests final : public QObject
{
  Q_OBJECT

private slots:
  void initTestCase();
  void rhiExposesContextSignal();
  void selectedOutlinePropertyNotifiesAndRetainsState();
  void directRightClickClassificationMatchesRhiViewport();
  void cutConnectorPickIntersectsWithTheRealCutPlane();
  void dragToolLayerAndWipeSuppressContextRequests();
  void perModeCameraRigIsolatesPreparePreviewAndAssemble();
};

void ViewportContextMenuTests::initTestCase()
{
  // Q13: this suite's import-path crashes used to exit silently (fast-fail
  // 0xC0000409 bypasses everything) and sat non-blocking in verify since
  // 2026-08-31. Install the app's fail-fast/unhandled handlers so a crash
  // writes build/crash_dumps/crash_stack.log + a minidump instead of exiting
  // silently. CrashHandlerWin is built under if(WIN32) in CMakeLists
  // (mirrors main_qml.cpp:491).
#ifdef Q_OS_WIN
  CrashHandlerWin::install(QCoreApplication::applicationDirPath() +
                           QStringLiteral("/crash_dumps"));
#endif
}

void ViewportContextMenuTests::rhiExposesContextSignal()
{
  RhiViewport rhi;
  QVERIFY(rhi.metaObject()->indexOfSignal("contextMenuRequested(int,int,int,int,int,double,double)") >= 0);
}

void ViewportContextMenuTests::selectedOutlinePropertyNotifiesAndRetainsState()
{
  RhiViewport viewport;
  QVERIFY(viewport.showSelectedOutline());

  QSignalSpy changed(&viewport, &RhiViewport::showSelectedOutlineChanged);
  viewport.setShowSelectedOutline(false);
  QVERIFY(!viewport.showSelectedOutline());
  QCOMPARE(changed.count(), 1);

  viewport.setShowSelectedOutline(false);
  QCOMPARE(changed.count(), 1);
  viewport.setShowSelectedOutline(true);
  QVERIFY(viewport.showSelectedOutline());
  QCOMPARE(changed.count(), 2);
}

void ViewportContextMenuTests::directRightClickClassificationMatchesRhiViewport()
{
  RhiViewport rhi;
  const QPointF center(110.0, 110.0);
  const QPointF outside(5.0, 5.0);

  configureViewport(rhi, true);
  verifyMenuRequest(rhi, center, int(ViewportContextTarget::Part), 7, 2, 3);

  configureViewport(rhi, false);
  verifyMenuRequest(rhi, center, int(ViewportContextTarget::Plate));
  rhi.setGizmoMode(RhiViewport::GizmoMove);
  verifyMenuRequest(rhi, center, int(ViewportContextTarget::Plate));
  verifyMenuRequest(rhi, outside, int(ViewportContextTarget::Empty));
}


// Connector placement in the unified cut mode must intersect the REAL cut
// plane (model-frame plane through the bounds centre + cutPosition), not the
// mesh surface: a click whose ray crosses the plane high above the ground
// triangle must report the plane hit (scene y == plane height) while the
// legacy mesh-surface placement would have reported y ~= 0.
void ViewportContextMenuTests::cutConnectorPickIntersectsWithTheRealCutPlane()
{
  RhiViewport rhi;
  configureViewport(rhi, true);
  rhi.setSelectedSourceObjectIndex(7);
  rhi.setGizmoMode(RhiViewport::GizmoCut);
  rhi.setCutAxis(2);
  rhi.setCutPosition(20.0f);
  rhi.setCutConnectorEditing(true);

  // Click on the projection of an on-mesh point (inside the ground triangle,
  // scene y = 0): the camera sits above, so the ray crosses the cut plane at
  // scene y = 20 well before reaching the mesh.
  const QPointF click = rhi.projectWorldToScreen(0.0f, 0.0f, -20.0f);
  QVERIFY2(click.x() > 0.0 && click.y() > 0.0, "mesh point must project into the viewport");
  QSignalSpy spy(&rhi, &RhiViewport::cutConnectorPickRequested);
  sendLeftClick(rhi, click);
  QCOMPARE(spy.count(), 1);
  const QList<QVariant> arguments = spy.takeFirst();
  const QVector3D planeHit = arguments.at(0).value<QVector3D>();
  QCOMPARE(arguments.at(1).toInt(), 7);
  QVERIFY2(qAbs(planeHit.y() - 20.0f) < 0.5f,
           qPrintable(QStringLiteral("plane hit y %1 must sit on the cut plane y=20")
                          .arg(planeHit.y())));

  // Without the editing toggle the click must not emit (plane grabbing owns
  // the gesture instead).
  rhi.setCutConnectorEditing(false);
  QSignalSpy quietSpy(&rhi, &RhiViewport::cutConnectorPickRequested);
  sendLeftClick(rhi, click);
  QCOMPARE(quietSpy.count(), 0);
}

void ViewportContextMenuTests::dragToolLayerAndWipeSuppressContextRequests()
{
  RhiViewport rhi;
  const QPointF center(110.0, 110.0);
  configureViewport(rhi, false);

  QSignalSpy rhiSpy(&rhi, &RhiViewport::contextMenuRequested);

  sendRightDrag(rhi, center, QPointF(130.0, 130.0));
  QCOMPARE(rhiSpy.count(), 0);

  rhi.setLayerEditingInputActive(true);
  sendRightClick(rhi, center);
  QCOMPARE(rhiSpy.count(), 0);

  rhi.setLayerEditingInputActive(false);
  rhi.setContextToolInputCaptured(true);
  sendRightClick(rhi, center);
  QCOMPARE(rhiSpy.count(), 0);

  rhi.setContextToolInputCaptured(false);
  rhi.setShowWipeTower(true);
  rhi.setWipeTowerWidth(30.0f);
  rhi.setWipeTowerDepth(30.0f);
  rhi.setWipeTowerX(0.0f);
  rhi.setWipeTowerZ(0.0f);
  sendRightClick(rhi, center);
  QCOMPARE(rhiSpy.count(), 0);
}

void ViewportContextMenuTests::perModeCameraRigIsolatesPreparePreviewAndAssemble()
{
  RhiViewport viewport;
  viewport.setBedWidth(220.0f);
  viewport.setBedDepth(220.0f);

  // Set distinct views per canvas mode and verify each mode restores its own camera pose.
  viewport.setCanvasType(RhiViewport::CanvasView3D);
  viewport.selectView(QStringLiteral("top"));
  const QVector3D prepareEye = viewport.cameraEye();

  viewport.setCanvasType(RhiViewport::CanvasPreview);
  viewport.selectView(QStringLiteral("front"));
  const QVector3D previewEye = viewport.cameraEye();
  QVERIFY((previewEye - prepareEye).length() > 10.0f);

  viewport.setCanvasType(RhiViewport::CanvasAssembleView);
  viewport.selectView(QStringLiteral("right"));
  const QVector3D assembleEye = viewport.cameraEye();
  QVERIFY((assembleEye - previewEye).length() > 10.0f);

  // Round-trip back through all three modes and verify poses are preserved.
  viewport.setCanvasType(RhiViewport::CanvasView3D);
  QVERIFY((viewport.cameraEye() - prepareEye).length() < 1e-2f);

  viewport.setCanvasType(RhiViewport::CanvasPreview);
  QVERIFY((viewport.cameraEye() - previewEye).length() < 1e-2f);

  viewport.setCanvasType(RhiViewport::CanvasAssembleView);
  QVERIFY((viewport.cameraEye() - assembleEye).length() < 1e-2f);
}

QTEST_MAIN(ViewportContextMenuTests)
#include "ViewportContextMenuTests.moc"
