#include <QCoreApplication>
#include <QLineF>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QKeyEvent>
#include <QSignalSpy>
#include <QtTest>
#include <cstring>

// 5.2 batch B6: the arch fixture builds a real welded mesh.
#include <libslic3r/Model.hpp>
#include <libslic3r/TriangleMesh.hpp>
#include <libslic3r/MeshBoolean.hpp>
#include <libslic3r/Geometry.hpp>
#include <libslic3r/GCode/GCodeProcessor.hpp>

#include "core/debug/CrashHandlerWin.h"
#include "core/model/PartPlateList.h"
#include "qml_gui/Renderer/RhiViewport.h"
#include "qml_gui/Renderer/FrameTiming.h"
#include "core/rendering/CutPlaneFrame.h"
#include "core/rendering/MeshBufferPool.h"
#include "core/rendering/SceneRenderStore.h"
#include "core/rendering/ViewportContextHit.h"
#include "core/services/PreviewRenderPackage.h"
// 5.2 batch 3: the assemble context-menu family resolution drives the real
// EditorViewModel + ProjectService stack.
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/services/UndoRedoManager.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/services/project/PrimitiveGeometry.h"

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

  void sendHover(RhiViewport &viewport, const QPointF &position, Qt::KeyboardModifiers modifiers)
  {
    QHoverEvent move(QEvent::HoverMove, position, position, {}, modifiers);
    QCoreApplication::sendEvent(&viewport, &move);
  }

  void dragViewport(RhiViewport &viewport, Qt::MouseButton button,
                    Qt::KeyboardModifiers modifiers = Qt::NoModifier)
  {
    const QPointF start(300., 300.);
    const QPointF end(325., 300.);
    QMouseEvent press(QEvent::MouseButtonPress, start, start, button, button, modifiers);
    QCoreApplication::sendEvent(&viewport, &press);
    QMouseEvent move(QEvent::MouseMove, end, end, Qt::NoButton, button, modifiers);
    QCoreApplication::sendEvent(&viewport, &move);
    QMouseEvent release(QEvent::MouseButtonRelease, end, end, button, Qt::NoButton, modifiers);
    QCoreApplication::sendEvent(&viewport, &release);
  }

  void orbitViewport(RhiViewport &viewport)
  {
    const QPointF start(60.0, 60.0);
    const QPointF end(112.0, 78.0);
    QMouseEvent press(QEvent::MouseButtonPress, start, start,
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&viewport, &press);
    QMouseEvent move(QEvent::MouseMove, end, end, Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&viewport, &move);
    QMouseEvent release(QEvent::MouseButtonRelease, end, end,
                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&viewport, &release);
  }

  std::shared_ptr<OWzx::PreviewRenderPackage> buildPlatePreview(
      int printIndex, const QVector3D &sceneCenter)
  {
    Slic3r::GCodeProcessorResult result;
    Slic3r::GCodeProcessorResult::MoveVertex move{};
    move.type = Slic3r::EMoveType::Travel;
    move.position = Slic3r::Vec3f(sceneCenter.x() - 18.f, -sceneCenter.z(), sceneCenter.y());
    move.print_z = sceneCenter.y();
    move.layer_id = 0;
    result.moves.push_back(move);
    move.type = Slic3r::EMoveType::Extrude;
    move.extrusion_role = Slic3r::erExternalPerimeter;
    move.position.x() += 36.f;
    move.delta_extruder = 1.f;
    move.width = 0.45f;
    move.height = 0.2f;
    move.feedrate = 60.f;
    result.moves.push_back(move);
    auto pkg = OWzx::PreviewGeometryBuilder::buildFromProcessorResult(result, {});
    if (pkg)
      pkg->plateResultKey = printIndex;
    return pkg;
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

  // 5.2 batch B1: a closed 8-vertex box snapshot with exact bounds so the
  // cut-plane parity test can drive the real cutPlacementPlane over
  // deliberately off-origin bounds (the flat ground triangle above keeps
  // scene Y == 0, which would mask a center-relative offset).
  std::shared_ptr<OWzx::SceneSnapshot> buildBoxSnapshot(
      const PrepareSceneData::ModelBounds &bounds)
  {
    const float x0 = bounds.minX, y0 = bounds.minY, z0 = bounds.minZ;
    const float x1 = bounds.maxX, y1 = bounds.maxY, z1 = bounds.maxZ;
    std::vector<float> positions;
    positions.reserve(8 * 3);
    const float corners[8][3] = {
        {x0, y0, z0}, {x1, y0, z0}, {x1, y1, z0}, {x0, y1, z0},
        {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1},
    };
    for (const auto &c : corners)
    {
      positions.push_back(c[0]);
      positions.push_back(c[1]);
      positions.push_back(c[2]);
    }
    // 12 closed-box triangles over the corner indices above.
    std::vector<quint32> indices = {
        0, 2, 1, 0, 3, 2, // bottom (scene y0)
        4, 5, 6, 4, 6, 7, // top (scene y1)
        0, 1, 5, 0, 5, 4, // z0 face
        3, 7, 6, 3, 6, 2, // z1 face
        1, 2, 6, 1, 6, 5, // x1 face
        0, 4, 7, 0, 7, 3, // x0 face
    };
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

  // 5.2 batch B1: same camera rig, but the scene is the exact-bounds box so
  // the cut-plane parity test controls the batch bounds precisely.
  void configureViewportBounds(RhiViewport &viewport,
                               const PrepareSceneData::ModelBounds &bounds)
  {
    configureViewport(viewport, true);
    auto *store = new OWzx::SceneRenderStore(&viewport);
    store->publishSceneSnapshot(buildBoxSnapshot(bounds));
    viewport.setRenderStore(store);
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
  void frameTimingCountsRealIntervalsAndSeparatesViewports()
  {
    OWzx::FrameTiming swaps, render;
    QVERIFY(!swaps.record(0));
    for (int n = 1; n < 20; ++n)
      QVERIFY(!swaps.record(n * 16000000LL));
    QVERIFY(!render.record(900000000, 500000));
    const auto interval = swaps.record(1100000000);
    QVERIFY(interval);
    QCOMPARE(interval->frames, 20);
    QCOMPARE(interval->elapsedMs, 1100.);
    QCOMPARE(interval->p95, 16.);
    QCOMPARE(interval->maximum, 796.);
    const auto next = swaps.record(2100000000);
    QVERIFY(next);
    QCOMPARE(next->frames, 1);
    QCOMPARE(next->p50, 1000.);
    const auto cpu = render.record(2000000000, 90000000);
    QVERIFY(cpu);
    QCOMPARE(cpu->frames, 2);
    QCOMPARE(cpu->p50, .5);
    QCOMPARE(cpu->p95, 90.);
    QCOMPARE(cpu->sum, 90.5);
  }

  void initTestCase();
  void rhiExposesContextSignal();
  void selectedOutlinePropertyNotifiesAndRetainsState();
  void directRightClickClassificationMatchesRhiViewport();
  void cutConnectorPickIntersectsWithTheRealCutPlane();
  void cutPlaneSceneFrameMatchesPlacementPlane();
  // 5.2 batch B4: clicking an existing pin SELECTS it (never places a
  // duplicate), Shift-click carries the additive modifier, empty-plane
  // clicks still place, the Shift-drag rectangle selects the contained pins,
  // and the VM Delete routing removes pins instead of the object.
  void viewportConnectorPickAndDeleteKey();
  // 5.2 batch B6: right-click in planar cut mode toggles the contour part
  // and suppresses the context menu; connector editing / non-cut keep it.
  void viewportRightClickTogglesCutContour();
  void dragToolLayerAndWipeSuppressContextRequests();
  void perModeCameraRigIsolatesPreparePreviewAndAssemble();
  void touchpadMovesOnlyWithoutButtonsAndWithOneModifier();
  void mouseMappingsAndOrbitMultiplierDriveActualDrags();
  void nativeGesturesRotateAtPlateAndPanAtInitialDepth();
  void controlPivotSurvivesTouchpadOrbit();
  void previewAllocationFailureTracksCurrentScene();
  void previewReentryFitsPublishedPlateBeforeFirstFrame_data();
  void previewReentryFitsPublishedPlateBeforeFirstFrame();
  void previewFrameTracksOverlaysAndLeavesOtherCanvasesCentered();
  void previewRejectsOtherPlateUntilMatchingSnapshotArrives();
  void previewPackedGeometryUsesSceneAxesAndForgetsInvalidBounds();
  void bedOriginAndCircularDiameterRefreshAllCameraSlots();
  // 5.2 batch 3: the assemble canvas resolves the three assemble menu
  // families (upstream Plater.cpp:14245-14256), skipping the prepare-canvas
  // current-plate membership gate; the hidden-key sync contract parses and
  // gates by canvas (assemble-only tint).
  void assembleContextMenuFamilyResolution();
  void assembleHiddenKeySyncParsesAndGatesByCanvas();
  void multiPlateRowTwoOrbitPivotAndSceneExtentStayInPlateFrame();
  void nonMeasurePressDoesNotEmitSpuriousMeasurePick();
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

  const QPointF beforeDrag = rhi.projectWorldToScreen(0.0f, 0.0f, 0.0f);
  sendRightDrag(rhi, center, QPointF(130.0, 130.0));
  QCOMPARE(rhiSpy.count(), 0);
  sendRightDrag(rhi, center, center + QPointF(1.0, 0.0));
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
  // Panning moved the tower on screen. Exercise the same world point with
  // and without the tower to distinguish suppression from a missed click.
  const QPointF towerCenter = rhi.projectWorldToScreen(0.0f, 0.0f, 0.0f);
  QVERIFY(QLineF(beforeDrag, towerCenter).length() > 4.0);
  QVERIFY(rhi.boundingRect().contains(towerCenter));
  sendRightClick(rhi, towerCenter);
  QCOMPARE(rhiSpy.count(), 0);
  rhi.setShowWipeTower(false);
  verifyMenuRequest(rhi, towerCenter, int(ViewportContextTarget::Plate));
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

void ViewportContextMenuTests::touchpadMovesOnlyWithoutButtonsAndWithOneModifier()
{
  RhiViewport viewport;
  viewport.setWidth(800);
  viewport.setHeight(600);
  const QPointF start(400., 300.);
  const QPointF end(425., 310.);
  const auto initial = viewport.cameraEye();
  for (auto style : {0, 1}) {
    viewport.setCameraNavStyle(style);
    for (const auto modifiers : {Qt::KeyboardModifiers(), Qt::AltModifier | Qt::ShiftModifier,
                                  Qt::KeyboardModifiers(Qt::ControlModifier)}) {
      sendHover(viewport, start, modifiers);
      sendHover(viewport, end, modifiers);
      QCOMPARE(viewport.cameraEye(), initial);
    }
    if (style == 0) {
      for (auto modifier : {Qt::ShiftModifier, Qt::AltModifier}) {
        sendHover(viewport, start, modifier);
        sendHover(viewport, end, modifier);
        QCOMPARE(viewport.cameraEye(), initial);
      }
    }
  }
  for (auto button : {Qt::LeftButton, Qt::MiddleButton, Qt::RightButton}) {
    for (auto modifier : {Qt::NoModifier, Qt::AltModifier, Qt::ShiftModifier}) {
      dragViewport(viewport, button, modifier);
      QCOMPARE(viewport.cameraEye(), initial);
    }
  }
  const auto center = viewport.cameraTarget();
  sendHover(viewport, start, Qt::AltModifier);
  QCOMPARE(viewport.cameraEye(), initial);
  sendHover(viewport, end, Qt::AltModifier);
  const auto orbited = viewport.cameraEye();
  QVERIFY((orbited - initial).length() > 1.f);
  QCOMPARE(viewport.cameraTarget(), center);
  sendHover(viewport, start, Qt::ShiftModifier);
  QCOMPARE(viewport.cameraEye(), orbited);
  sendHover(viewport, end, Qt::ShiftModifier);
  const auto panned = viewport.cameraEye();
  QVERIFY((panned - orbited).length() > 1.f);
  QVERIFY((panned - orbited - (viewport.cameraTarget() - center)).length() < .001f);
  const auto projected = viewport.projectWorldToScreen(center.x(), center.y(), center.z());
  QVERIFY(QLineF(projected, end).length() < .1);
  QKeyEvent up(QEvent::KeyRelease, Qt::Key_Shift, Qt::NoModifier);
  QCoreApplication::sendEvent(&viewport, &up);
  sendHover(viewport, start, Qt::ShiftModifier);
  QCOMPARE(viewport.cameraEye(), panned);
  sendHover(viewport, end, Qt::ShiftModifier | Qt::AltModifier);
  QCOMPARE(viewport.cameraEye(), panned);
  sendHover(viewport, start, Qt::AltModifier);
  QCOMPARE(viewport.cameraEye(), panned);
  viewport.setCameraNavStyle(0);
  viewport.setCameraNavStyle(1);
  sendHover(viewport, end, Qt::AltModifier);
  QCOMPARE(viewport.cameraEye(), panned);
}

void ViewportContextMenuTests::mouseMappingsAndOrbitMultiplierDriveActualDrags()
{
  for (auto button : {Qt::LeftButton, Qt::MiddleButton, Qt::RightButton}) {
    for (int action : {0, 1, 2}) {
      RhiViewport viewport;
      viewport.setWidth(800);
      viewport.setHeight(600);
      viewport.setLeftMouseDragAction(action);
      viewport.setMiddleMouseDragAction(action);
      viewport.setRightMouseDragAction(action);
      viewport.setCameraOrbitMultiplier(.5);
      const auto initial = viewport.cameraEye();
      const auto center = viewport.cameraTarget();
      QSignalSpy menu(&viewport, &RhiViewport::contextMenuRequested);
      dragViewport(viewport, button);
      QCOMPARE(menu.count(), 0);
      if (action == 0) {
        QCOMPARE(viewport.cameraEye(), initial);
        QCOMPARE(viewport.cameraTarget(), center);
      } else if (action == 1) {
        const auto translation = viewport.cameraTarget() - center;
        QVERIFY(translation.length() > 1.f);
        QVERIFY((viewport.cameraEye() - initial - translation).length() < .001f);
      } else {
        const auto yaw = QQuaternion::fromAxisAndAngle(0, 1, 0, 10.f);
        const auto expected = center + yaw.rotatedVector(initial - center);
        QVERIFY((viewport.cameraEye() - expected).length() < .001f);
        QCOMPARE(viewport.cameraTarget(), center);
      }
    }
  }
}

void ViewportContextMenuTests::controlPivotSurvivesTouchpadOrbit()
{
  for (auto modifier : {Qt::ControlModifier, Qt::MetaModifier}) {
    RhiViewport viewport;
    viewport.setWidth(800);
    viewport.setHeight(600);
    viewport.setCameraNavStyle(1);
    viewport.requestFitView(75.f, 0.f, -80.f, 100.f);
    const auto initial = viewport.cameraEye();
    const auto target = viewport.cameraTarget();
    sendHover(viewport, {300., 300.}, Qt::AltModifier | modifier);
    sendHover(viewport, {330., 300.}, Qt::AltModifier | modifier);
    QVERIFY((viewport.cameraEye() - initial).length() > 1.f);
#ifndef Q_OS_MACOS
    if (modifier == Qt::MetaModifier) {
      QVERIFY((viewport.cameraTarget() - target).length() > 1.f);
      continue;
    }
#endif
    QVERIFY((viewport.cameraTarget() - target).length() < .02f);
  }
}

void ViewportContextMenuTests::nativeGesturesRotateAtPlateAndPanAtInitialDepth()
{
  for (auto style : {0, 1}) {
    RhiViewport viewport;
    viewport.setWidth(800);
    viewport.setHeight(600);
    viewport.setPlateCount(6);
    viewport.setCurrentPlateIndex(5);
    viewport.setFreeCamera(true);
    viewport.setCameraNavStyle(style);
    viewport.setCameraOrbitMultiplier(.5);
    viewport.requestFitView(606.f, 0.f, 144.f, 75.f);
    const auto gesture = [&](Qt::NativeGestureType type, double value = 0.,
                             const QPointF &delta = {}) {
      const QPointF pos = QPointF(400, 300) + delta;
      QNativeGestureEvent evt(type, QPointingDevice::primaryPointingDevice(), 2,
                              pos, pos, pos, value, delta);
      evt.ignore();
      QCoreApplication::sendEvent(&viewport, &evt);
      return evt.isAccepted();
    };
    const QVector3D pivot(638.f, 0.f, 154.f);
    const auto before = viewport.cameraEye();
    const auto projected = viewport.projectWorldToScreen(pivot.x(), pivot.y(), pivot.z());
    QVERIFY(gesture(Qt::BeginNativeGesture));
    QVERIFY(gesture(Qt::RotateNativeGesture, 10.));
    QVERIFY(gesture(Qt::RotateNativeGesture, 20.));
    const auto expected = pivot + QQuaternion::fromAxisAndAngle(0, 1, 0, -30.f)
                                   .rotatedVector(before - pivot);
    QVERIFY((viewport.cameraEye() - expected).length() < .002f);
    QVERIFY(QLineF(viewport.projectWorldToScreen(pivot.x(), pivot.y(), pivot.z()),
                   projected).length() < .1);
    const auto center = viewport.cameraTarget();
    const auto distance = (center - viewport.cameraEye()).length();
    QVERIFY(gesture(Qt::ZoomNativeGesture, .25));
    QVERIFY(std::abs((center - viewport.cameraEye()).length() * 1.25f - distance) < .001f);
    QVERIFY(gesture(Qt::PanNativeGesture, 0., {12., 6.}));
    QVERIFY(gesture(Qt::PanNativeGesture, 0., {12., 6.}));
    QVERIFY(gesture(Qt::EndNativeGesture));
    const auto after = viewport.projectWorldToScreen(center.x(), center.y(), center.z());
    QVERIFY(QLineF(after, QPointF(424., 312.)).length() < .1);
  }
}

void ViewportContextMenuTests::previewAllocationFailureTracksCurrentScene()
{
  OWzx::SceneRenderStore store;
  RhiViewport view;
  view.setRenderStore(&store);
  view.setCanvasType(RhiViewport::CanvasPreview);
  view.setCurrentPlatePrintIndex(1);
  store.publishPreviewSnapshot(buildPlatePreview(1, {100.f, 2.f, -100.f}), OWzx::PreviewViewState{});
  const auto scene = view.sceneGeneration();
  const auto geom = store.previewSnapshot()->geometryRevision;
  QSignalSpy changes(&view, &RhiViewport::previewTargetFailedChanged);
  view.reportPreviewTarget(scene, geom, true);
  view.reportPreviewTarget(scene, geom, true);
  QVERIFY(view.previewTargetFailed());
  QCOMPARE(changes.count(), 1);
  view.reportPreviewTarget(scene - 1, geom, false);
  view.reportPreviewTarget(scene, geom + 1, false);
  QVERIFY(view.previewTargetFailed());
  view.reportPreviewTarget(scene, geom, false);
  QVERIFY(!view.previewTargetFailed());
  QCOMPARE(changes.count(), 2);
  view.reportPreviewTarget(scene, geom, true);
  store.publishPreviewSnapshot(buildPlatePreview(1, {110.f, 3.f, -110.f}), OWzx::PreviewViewState{});
  QVERIFY(!view.previewTargetFailed());
  view.reportPreviewTarget(scene, geom, true);
  QVERIFY(!view.previewTargetFailed());
  const auto next = store.previewSnapshot()->geometryRevision;
  view.reportPreviewTarget(view.sceneGeneration(), next, true);
  QVERIFY(view.previewTargetFailed());
  view.setCanvasType(RhiViewport::CanvasView3D);
  QVERIFY(!view.previewTargetFailed());
  view.setCanvasType(RhiViewport::CanvasPreview);
  view.reportPreviewTarget(scene, next, true);
  QVERIFY(!view.previewTargetFailed());
  QCOMPARE(changes.count(), 6);
}

void ViewportContextMenuTests::previewReentryFitsPublishedPlateBeforeFirstFrame_data()
{
  QTest::addColumn<int>("count");
  QTest::addColumn<int>("plate");
  QTest::addColumn<QPointF>("origin");
  QTest::addColumn<bool>("circular");
  QTest::newRow("second-column") << 2 << 1 << QPointF() << false;
  QTest::newRow("sixth-plate") << 6 << 5 << QPointF() << false;
  QTest::newRow("offset-origin") << 6 << 4 << QPointF(830, -720) << false;
  QTest::newRow("round-bed") << 6 << 5 << QPointF(-110, -110) << true;
}

void ViewportContextMenuTests::previewReentryFitsPublishedPlateBeforeFirstFrame()
{
  QFETCH(int, count);
  QFETCH(int, plate);
  QFETCH(QPointF, origin);
  QFETCH(bool, circular);
  OWzx::PartPlateList plates;
  plates.setPlateSize(220, 220, 250);
  OWzx::SceneRenderStore store;
  RhiViewport viewport;
  viewport.setWidth(800);
  viewport.setHeight(600);
  viewport.setRenderStore(&store);
  viewport.setCurrentPlatePrintIndex(plates.plate(0)->printIndex());
  const QVector3D targetA(120.f, 2.f, -105.f);
  auto packageA = buildPlatePreview(plates.plate(0)->printIndex(), targetA);
  QVERIFY(packageA && packageA->hasSceneBounds);
  store.publishPreviewSnapshot(packageA, OWzx::PreviewViewState{});
  viewport.setCanvasType(RhiViewport::CanvasPreview);
  QVERIFY((viewport.cameraTarget() - targetA).length() < 0.01f);
  viewport.selectView(QStringLiteral("top"));
  viewport.requestZoom(2.f);

  viewport.setCanvasType(RhiViewport::CanvasView3D);
  for (int i = 1; i < count; ++i)
    QVERIFY(plates.createPlate());
  if (plate > 1)
    QVERIFY(plates.movePlate(1, plate));
  viewport.setPlateCount(count);
  viewport.setBedOriginX(float(origin.x()));
  viewport.setBedOriginY(float(origin.y()));
  viewport.setBedShapeType(circular ? 1 : 0);
  viewport.setCurrentPlateIndex(plate);
  const int printIndex = plates.plate(plate)->printIndex();
  viewport.setCurrentPlatePrintIndex(printIndex);
  const auto &offset = plates.plate(plate)->origin();
  const QVector3D center(float(origin.x() + 110. + offset.x()), 0.f,
                         -float(origin.y() + 110. + offset.y()));
  const QVector3D targetB = center + QVector3D(5.f, 2.f, -3.f);
  auto packageB = buildPlatePreview(printIndex, targetB);
  QVERIFY(packageB && packageB->hasSceneBounds);
  const auto preparePose = viewport.cameraEye();
  store.publishPreviewSnapshot(packageB, OWzx::PreviewViewState{});
  QCOMPARE(viewport.cameraEye(), preparePose);

  // The renderer can synchronize immediately upon the mode change. Check
  // both the notification and the next event turn to catch delayed grid fits.
  QVector3D firstTarget;
  connect(&viewport, &RhiViewport::canvasTypeChanged, &viewport,
          [&]() { firstTarget = viewport.cameraTarget(); });
  viewport.setCanvasType(RhiViewport::CanvasPreview);
  QCOMPARE(viewport.currentPreviewSnapshot().get(), store.previewSnapshot().get());
  QVERIFY((firstTarget - targetB).length() < 0.01f);
  QVERIFY((viewport.cameraEye() - targetB).normalized().y() > 0.999f);
  const QVector3D firstEye = viewport.cameraEye();
  QCoreApplication::processEvents();
  QCOMPARE(viewport.cameraEye(), firstEye);
  const auto project = [&](const QVector3D &p) {
    return viewport.projectWorldToScreen(p.x(), p.y(), p.z());
  };
  QVERIFY(QLineF(project(targetB), QPointF(400, 300)).length() < 0.1);
  const QPointF pivot = project(center);
  QVERIFY(QRectF(0, 0, 800, 600).contains(pivot));
  orbitViewport(viewport);
  const auto orbitedEye = viewport.cameraEye();
  QVERIFY((orbitedEye - firstEye).length() > 1.f);
  QVERIFY(QLineF(project(center), pivot).length() < 0.5);
  OWzx::PreviewViewState scrub;
  scrub.currentMove = 1;
  store.updatePreviewViewState(scrub);
  QCOMPARE(viewport.cameraEye(), orbitedEye);
  viewport.setCanvasType(RhiViewport::CanvasView3D);
  QCOMPARE(viewport.cameraEye(), preparePose);
  viewport.setCanvasType(RhiViewport::CanvasPreview);
  QCOMPARE(viewport.cameraEye(), orbitedEye);
  viewport.requestPreviewFit();
  QVERIFY((viewport.cameraTarget() - targetB).length() < 0.01f);
}

void ViewportContextMenuTests::previewFrameTracksOverlaysAndLeavesOtherCanvasesCentered()
{
  RhiViewport view;
  // An uninitialised view cannot identify a bed point. (0,0) is valid.
  const auto invalidBed = view.screenToBedPoint(0, 0);
  QVERIFY(qIsNaN(invalidBed.x()) && qIsNaN(invalidBed.y()));
  view.setWidth(1000);
  view.setHeight(800);
  view.setBedWidth(220.f);
  view.setBedDepth(220.f);
  view.selectView(QStringLiteral("top"));
  const auto project = [&](const QVector3D &point) {
    return view.projectWorldToScreen(point.x(), point.y(), point.z());
  };
  view.setPreviewCameraFrame(QRectF(.12, 0., .54, .9));
  const QPointF canvasCenter(500., 400.);
  QVERIFY(QLineF(project(view.cameraTarget()), canvasCenter).length() < .1);
  view.setCanvasType(RhiViewport::CanvasPreview);
  const QPointF frameCenter(390., 360.);
  const auto pivot = view.cameraTarget();
  QVERIFY(QLineF(project(pivot), frameCenter).length() < .1);
  const auto bed = view.screenToBedPoint(frameCenter.x(), frameCenter.y());
  QVERIFY(QLineF(bed, QPointF(pivot.x(), -pivot.z())).length() < .1);
  orbitViewport(view);
  QVERIFY(QLineF(project(pivot), frameCenter).length() < .1);
  const auto eye = view.cameraEye();
  view.setPreviewCameraFrame(QRectF(.12, .06, .82, .84));
  const QPointF expanded(530., 384.);
  QCOMPARE(view.cameraEye(), eye);
  QVERIFY(QLineF(project(pivot), expanded).length() < .1);
  for (int canvas : {RhiViewport::CanvasAssembleView, RhiViewport::CanvasView3D}) {
    view.setCanvasType(canvas);
    QVERIFY(QLineF(project(view.cameraTarget()), canvasCenter).length() < .1);
  }
  view.setCanvasType(RhiViewport::CanvasPreview);
  QCOMPARE(view.cameraEye(), eye);
  QVERIFY(QLineF(project(pivot), expanded).length() < .1);
}

void ViewportContextMenuTests::previewRejectsOtherPlateUntilMatchingSnapshotArrives()
{
  OWzx::SceneRenderStore store;
  RhiViewport viewport;
  viewport.setRenderStore(&store);
  viewport.setPlateCount(2);
  viewport.setCurrentPlatePrintIndex(11);
  viewport.setCanvasType(RhiViewport::CanvasPreview);
  auto a = buildPlatePreview(11, {82.f, 1.f, -55.f});
  auto b = buildPlatePreview(27, {355.f, 2.f, -120.f});
  QVERIFY(a && b);
  store.publishPreviewSnapshot(a, OWzx::PreviewViewState{});
  viewport.setCanvasType(RhiViewport::CanvasView3D);
  viewport.setCurrentPlateIndex(1);
  viewport.setCurrentPlatePrintIndex(27);
  viewport.setCanvasType(RhiViewport::CanvasPreview);
  QVERIFY(!viewport.currentPreviewSnapshot());
  viewport.requestPreviewFit();
  QCOMPARE(viewport.cameraTarget(), QVector3D(374.f, 0.f, -110.f));
  store.publishPreviewSnapshot(b, OWzx::PreviewViewState{});
  QVERIFY(viewport.currentPreviewSnapshot());
  QCOMPARE(viewport.cameraTarget(), QVector3D(355.f, 2.f, -120.f));
  // A replacement plate can inherit the same grid slot and toolpath bounds.
  // A payload arriving first must stay invisible until its identity matches.
  viewport.requestZoom(2.f);
  const auto zoomedEye = viewport.cameraEye();
  auto replacement = buildPlatePreview(44, {355.f, 2.f, -120.f});
  store.publishPreviewSnapshot(replacement, OWzx::PreviewViewState{});
  QVERIFY(!viewport.currentPreviewSnapshot());
  viewport.setCurrentPlatePrintIndex(44);
  QVERIFY(viewport.currentPreviewSnapshot());
  QCOMPARE(viewport.cameraTarget(), QVector3D(355.f, 2.f, -120.f));
  QVERIFY((viewport.cameraEye() - zoomedEye).length() > 1.f);
  viewport.setCanvasType(RhiViewport::CanvasView3D);
  store.clearPreviewSnapshot();
  viewport.setCanvasType(RhiViewport::CanvasPreview);
  viewport.requestPreviewFit();
  QCOMPARE(viewport.cameraTarget(), QVector3D(374.f, 0.f, -110.f));
  viewport.setPlateCount(6);
  viewport.setCurrentPlateIndex(2);
  QCOMPARE(viewport.cameraTarget(), QVector3D(638.f, 0.f, -110.f));
  viewport.setPlateCount(4);
  QCOMPARE(viewport.cameraTarget(), QVector3D(110.f, 0.f, 154.f));
}

void ViewportContextMenuTests::previewPackedGeometryUsesSceneAxesAndForgetsInvalidBounds()
{
  OWzx::SceneRenderStore store;
  RhiViewport viewport;
  viewport.setRenderStore(&store);
  viewport.setCanvasType(RhiViewport::CanvasPreview);
  OWzx::PreviewRenderPackage package;
  OWzx::PreviewSegment first;
  first.x1 = 24.f;
  first.y1 = 12.f;
  first.z1 = 1.f;
  first.x2 = 30.f;
  first.y2 = 20.f;
  first.z2 = 3.f;
  first.role = 2;
  auto second = first;
  second.x1 = first.x2;
  second.y1 = first.y2;
  second.z1 = first.z2;
  second.x2 = 36.f;
  second.y2 = 28.f;
  second.z2 = 5.f;
  second.role = 8;
  second.move = 1;
  package.segments = {first, second};
  package.moveCount = 2;
  const QByteArray bytes = OWzx::PreviewGeometryBuilder::packSegments(
      package, OWzx::PreviewGeometryBuilder::defaultPrepackOptions()).gcv1Data;
  // Independently check both wire strides and the trailing role field, then
  // let the viewport consume the real payload without precomputed bounds.
  QCOMPARE(bytes.left(4), QByteArray("GCV1"));
  QCOMPARE(bytes.size(), 8 + 2 * 96);
  const auto field = [&](qsizetype offset) {
    qint32 value;
    std::memcpy(&value, bytes.constData() + offset, sizeof(value));
    return value;
  };
  QCOMPARE(field(4), 2);
  QCOMPARE(field(8 + 92), 2);
  QCOMPARE(field(8 + 96 + 92), 8);
  store.publishPreviewSnapshot(nullptr, bytes);
  QCOMPARE(viewport.cameraTarget(), QVector3D(30.f, 3.f, -20.f));
  store.publishPreviewSnapshot(nullptr, bytes.chopped(1));
  viewport.requestPreviewFit();
  QCOMPARE(viewport.cameraTarget(), QVector3D(110.f, 0.f, -110.f));
}

void ViewportContextMenuTests::bedOriginAndCircularDiameterRefreshAllCameraSlots()
{
  RhiViewport viewport;
  viewport.setCanvasType(RhiViewport::CanvasAssembleView);
  viewport.selectView(QStringLiteral("left"));
  viewport.setCanvasType(RhiViewport::CanvasPreview);
  viewport.setBedOriginX(950.f);
  viewport.setBedOriginY(-920.f);
  viewport.setBedShapeType(1);
  viewport.setBedDiameter(160.f);
  const QVector3D expected(1060.f, 0.f, 810.f);
  QCOMPARE(viewport.cameraTarget(), expected);
  viewport.setCanvasType(RhiViewport::CanvasAssembleView);
  QCOMPARE(viewport.cameraTarget(), expected);
  QVERIFY((viewport.cameraEye() - expected).normalized().x() < -0.999f);
  viewport.setCanvasType(RhiViewport::CanvasView3D);
  QCOMPARE(viewport.cameraTarget(), expected);
  const float distance = (viewport.cameraEye() - expected).length();
  viewport.setBedDiameter(200.f);
  QVERIFY((viewport.cameraEye() - expected).length() > distance * 1.2f);
  viewport.setBedOriginY(-1230.f);
  viewport.selectView(QStringLiteral("default"));
  QCOMPARE(viewport.cameraTarget(), QVector3D(1060.f, 0.f, 1120.f));
}

// 5.2 batch B1: the single-source cut-plane frame (CutPlaneFrame.h) must
// agree with the REAL cutPlacementPlane the connector pick drives -- for all
// three model axes, arbitrary off-origin bounds, and the interactive tilt
// (upstream MeshEditService::buildCutPlaneFrame parity: model axis+center
// offset expressed in scene coordinates through AXES-ROT).
void ViewportContextMenuTests::cutPlaneSceneFrameMatchesPlacementPlane()
{
  const PrepareSceneData::ModelBounds boxBounds{-40.f, 4.f, -35.f, 20.f, 46.f, 15.f};
  const float tiltSets[2][3] = {{0.f, 0.f, 0.f}, {18.f, -24.f, 40.f}};
  for (int axis = 0; axis < 3; ++axis)
  {
    for (const float position : {-6.5f, 8.f})
    {
      for (const auto &tilt : tiltSets)
      {
        RhiViewport rhi;
        configureViewportBounds(rhi, boxBounds);
        rhi.setSelectedSourceObjectIndex(7);
        rhi.setGizmoMode(RhiViewport::GizmoCut);
        rhi.setCutAxis(axis);
        rhi.setCutPosition(position);
        rhi.setCutRotationX(tilt[0]);
        rhi.setCutRotationY(tilt[1]);
        rhi.setCutRotationZ(tilt[2]);
        // Route the click through the connector-placement plane path (the
        // same gate the existing cutConnectorPick test uses).
        rhi.setCutConnectorEditing(true);

        // Expected frame from the single-source helper + shared tilt matrix.
        const OWzx::CutPlaneSceneFrame frame = OWzx::cutPlaneSceneFrame(
            axis, position,
            QVector3D(boxBounds.minX, boxBounds.minY, boxBounds.minZ),
            QVector3D(boxBounds.maxX, boxBounds.maxY, boxBounds.maxZ));
        const QVector3D expectedNormal =
            OWzx::cutPlaneTiltMatrix(tilt[0], tilt[1], tilt[2])
                .mapVector(frame.normal)
                .normalized();
        const QVector3D expectedCenter = frame.center;
        // The tilt leg must genuinely change the plane, otherwise the
        // comparison carries no information.
        if (tilt[0] != 0.f || tilt[1] != 0.f || tilt[2] != 0.f)
          QVERIFY2((expectedNormal - frame.normal).length() > 1e-3f,
                   "the tilt set must rotate the plane normal");

        // Click the projection of the expected center: the ray passes
        // through the plane center, so the REAL placement plane (driven
        // through the connector pick path) must return exactly that point
        // when it agrees with the helper frame.
        const QPointF click = rhi.projectWorldToScreen(
            expectedCenter.x(), expectedCenter.y(), expectedCenter.z());
        QVERIFY2(click.x() > 0.0 && click.y() > 0.0,
                 "cut plane center must project into the viewport");
        QSignalSpy spy(&rhi, &RhiViewport::cutConnectorPickRequested);
        sendLeftClick(rhi, click);
        QCOMPARE(spy.count(), 1);
        const QList<QVariant> arguments = spy.takeFirst();
        QCOMPARE(arguments.at(1).toInt(), 7);
        const QVector3D planeHit = arguments.at(0).value<QVector3D>();
        QVERIFY2((planeHit - expectedCenter).length() < 1e-3f,
                 qPrintable(QStringLiteral(
                                "axis %1 pos %2 tilt %3/%4/%5: pick hit (%6, %7, %8) "
                                "must sit on the helper plane center (%9, %10, %11)")
                                .arg(axis)
                                .arg(position)
                                .arg(tilt[0])
                                .arg(tilt[1])
                                .arg(tilt[2])
                                .arg(double(planeHit.x()), 0, 'f', 3)
                                .arg(double(planeHit.y()), 0, 'f', 3)
                                .arg(double(planeHit.z()), 0, 'f', 3)
                                .arg(double(expectedCenter.x()), 0, 'f', 3)
                                .arg(double(expectedCenter.y()), 0, 'f', 3)
                                .arg(double(expectedCenter.z()), 0, 'f', 3)));
      }
    }
  }
}

// 5.2 batch B4 (upstream GLGizmoCut.cpp:3945-3978 connector click/rect
// selection + :4039-4043 Delete routing): the real viewport resolves a pin
// click by screen proximity BEFORE the plane-placement pick, the modifier
// set rides the signal, and the VM-level Delete routing deletes pins --
// never the object.
void ViewportContextMenuTests::viewportConnectorPickAndDeleteKey()
{
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  UndoRedoManager undo;
  editor.setUndoRedoManager(&undo);
  QVERIFY(editor.addPrimitiveToPlate(0));
  editor.rebuildAndNotify();

  const PrepareSceneData::ModelBounds boxBounds{-30.f, 0.f, -30.f, 30.f, 40.f, 30.f};
  RhiViewport rhi;
  configureViewportBounds(rhi, boxBounds);
  rhi.setSelectedSourceObjectIndex(7);
  rhi.setGizmoMode(RhiViewport::GizmoCut);
  rhi.setCutAxis(2);
  rhi.setCutPosition(0.0f);
  rhi.setCutConnectorEditing(true);
  editor.setAdvCutConnectors(true); // void; the gate is asserted on the VM side

  // Two pins sitting on the real cut plane (plane center = bounds center at
  // cut position 0): (0, 20, -10) and (0, 20, +10) in scene coordinates.
  const QVector3D pinA(0.f, 20.f, -10.f);
  const QVector3D pinB(0.f, 20.f, 10.f);
  QVariantList positions;
  positions << QVariant::fromValue(pinA) << QVariant::fromValue(pinB);
  rhi.setAdvancedCutConnectorPositions(positions);

  QSignalSpy pinSpy(&rhi, &RhiViewport::cutConnectorPinPicked);
  QSignalSpy placeSpy(&rhi, &RhiViewport::cutConnectorPickRequested);
  QSignalSpy rectSpy(&rhi, &RhiViewport::cutConnectorRectSelectFinished);

  // Plain click on pin A: the pin signal fires, the plane placement does not.
  const QPointF clickA = rhi.projectWorldToScreen(pinA.x(), pinA.y(), pinA.z());
  QVERIFY2(clickA.x() > 0.0 && clickA.y() > 0.0, "pin A must project into the viewport");
  sendLeftClick(rhi, clickA);
  QCOMPARE(pinSpy.count(), 1);
  QCOMPARE(pinSpy.takeFirst().at(0).toInt(), 0);
  QCOMPARE(placeSpy.count(), 0);
  QCOMPARE(rectSpy.count(), 0);

  // Shift-click on pin B: the same pin signal with the Shift modifier.
  const QPointF clickB = rhi.projectWorldToScreen(pinB.x(), pinB.y(), pinB.z());
  QVERIFY2(clickB.x() > 0.0 && clickB.y() > 0.0, "pin B must project into the viewport");
  {
    QMouseEvent press(QEvent::MouseButtonPress, clickB, clickB,
                      Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
    QCoreApplication::sendEvent(&rhi, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, clickB, clickB,
                        Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
    QCoreApplication::sendEvent(&rhi, &release);
    QCoreApplication::processEvents();
  }
  QCOMPARE(pinSpy.count(), 1);
  QCOMPARE(pinSpy.takeFirst().at(0).toInt(), 1);
  QCOMPARE(placeSpy.count(), 0);

  // Plain click on empty cut-plane space still requests a placement.
  const QVector3D emptySpot(22.f, 20.f, 0.f);
  const QPointF clickEmpty = rhi.projectWorldToScreen(emptySpot.x(), emptySpot.y(),
                                                     emptySpot.z());
  QVERIFY2(clickEmpty.x() > 0.0 && clickEmpty.y() > 0.0, "empty spot must project");
  sendLeftClick(rhi, clickEmpty);
  QCOMPARE(placeSpy.count(), 1);
  QCOMPARE(pinSpy.count(), 0);

  // Shift-drag rectangle over BOTH pins: the release emits the rect result
  // with both indices, additive.
  const QPointF dragStart = clickA + QPointF(-40.0, -40.0);
  const QPointF dragEnd = clickB + QPointF(40.0, 40.0);
  {
    QMouseEvent press(QEvent::MouseButtonPress, dragStart, dragStart,
                      Qt::LeftButton, Qt::LeftButton, Qt::ShiftModifier);
    QCoreApplication::sendEvent(&rhi, &press);
    QMouseEvent move(QEvent::MouseMove, dragEnd, dragEnd,
                     Qt::NoButton, Qt::LeftButton, Qt::ShiftModifier);
    QCoreApplication::sendEvent(&rhi, &move);
    QMouseEvent release(QEvent::MouseButtonRelease, dragEnd, dragEnd,
                        Qt::LeftButton, Qt::NoButton, Qt::ShiftModifier);
    QCoreApplication::sendEvent(&rhi, &release);
    QCoreApplication::processEvents();
  }
  QCOMPARE(rectSpy.count(), 1);
  const QList<QVariant> rectArgs = rectSpy.takeFirst();
  const QVariantList inside = rectArgs.at(0).toList();
  QCOMPARE(inside.size(), 2);
  QCOMPARE(rectArgs.at(1).toBool(), true);
  QCOMPARE(placeSpy.count(), 1); // the drag never placed a pin

  // VM Delete routing: two real pins in the service, pin 0 selected ->
  // deleteSelection() removes the PIN, not the object.
  // The instance bounding box is world-frame, so the plane hits are plain
  // world points (placeCutConnector converts them to mesh-local itself).
  const Slic3r::Vec3d center =
      project.rawModel()->objects[0]->instance_bounding_box(0).center();
  for (const double dz : {-3.0, 3.0})
  {
    const Slic3r::Vec3d world = center + Slic3r::Vec3d(0.0, 0.0, dz);
    QVERIFY(editor.placeCutConnector(0, QVector3D(float(world.x()), float(world.y()),
                                                  float(world.z()))));
  }
  QCOMPARE(editor.advancedCutConnectorCount(), 2);
  QCOMPARE(project.modelCount(), 1);
  editor.selectCutConnector(0);
  editor.deleteSelection();
  QCOMPARE(editor.advancedCutConnectorCount(), 1);
  QCOMPARE(project.modelCount(), 1);
  undo.undo();
  QCoreApplication::processEvents();
  QCOMPARE(editor.advancedCutConnectorCount(), 2);
  QCOMPARE(project.modelCount(), 1);
}

QTEST_MAIN(ViewportContextMenuTests)

void ViewportContextMenuTests::assembleContextMenuFamilyResolution()
{
  // Upstream Plater::priv::on_right_click (Plater.cpp:14245-14256): on the
  // assemble canvas a volume hit routes to assemble_part_menu, a single
  // full instance/object hit to assemble_object_menu, and everything else
  // (multi selection) to assemble_multi_selection_menu -- and the
  // prepare-canvas current-plate membership gate is skipped, so an object
  // on a non-current plate still resolves.
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  UndoRedoManager undoManager;
  editor.setUndoRedoManager(&undoManager);
  QVERIFY(editor.addPrimitiveToPlate(0));
  QVERIFY(editor.addPrimitiveToPlate(0)); // second object for multi
  editor.rebuildAndNotify();

  editor.setActiveCanvasType(2); // CanvasAssembleView

  // Single-volume object hit: a plain object with one volume is NOT a part
  // selection (the same rule the prepare canvas applies), so it resolves to
  // the assemble OBJECT family.
  QCOMPARE(editor.synchronizeViewportContext(1 /*Object target*/, 0, 0, 0, 0),
           int(EditorViewModel::ContextMenuFamily::ContextMenuAssembleObject));

  // Multi-volume object part hit: the volume selection on a multi-volume
  // object resolves to the assemble PART family. Build a 2-volume object
  // via the non-undoable programmatic primitive path.
  QVERIFY(editor.addPrimitive(0, int(OWzx::Primitives::Type::Cone), 0, QVariantList{}, false));
  editor.rebuildAndNotify();
  QCOMPARE(project.objectVolumeCount(0), 2);
  QCOMPARE(editor.synchronizeViewportContext(1 /*Part target (ViewportContextTarget::Part)*/,
                                              0, 1, 0, 0),
           int(EditorViewModel::ContextMenuFamily::ContextMenuAssemblePart));

  // Multi selection: select both objects and hit one of them.
  editor.selectObject(0);
  editor.toggleObjectSelection(1);
  QCOMPARE(editor.synchronizeViewportContext(1 /*Object target*/, 1, 0, 0, 0),
           int(EditorViewModel::ContextMenuFamily::ContextMenuAssembleMulti));

  // The prepare-canvas current-plate gate is skipped on the assemble canvas:
  // object 1 (single volume) sits on plate 0 while plate 1 is current -- the
  // hit still resolves to the assemble OBJECT family. A fresh single
  // selection first (the multi leg left both objects selected and the hit on
  // a selected object keeps the multi set, which is the upstream multi menu
  // routing).
  editor.selectObject(1);
  QVERIFY(editor.addPlate());
  QVERIFY(editor.setCurrentPlateIndex(1));
  QCOMPARE(editor.synchronizeViewportContext(1 /*Object target*/, 1, 0, 0, 1),
           int(EditorViewModel::ContextMenuFamily::ContextMenuAssembleObject));

  // The prepare canvas still enforces the gate: the same hit on canvas 0
  // resolves nothing (object 1 is not on the current plate).
  editor.setActiveCanvasType(0);
  QCOMPARE(editor.synchronizeViewportContext(1 /*Object target*/, 1, 0, 0, 1),
           int(EditorViewModel::ContextMenuFamily::ContextMenuNone));
}

void ViewportContextMenuTests::assembleHiddenKeySyncParsesAndGatesByCanvas()
{
  // The sync contract of editorVm.assembleHiddenVolumeKeys -> renderer pair
  // set, exercised without an RHI device through the pure statics the sync
  // and the assemble pass share (RhiViewport::assembleHiddenPairsFromKeys /
  // assembleBatchShouldTint).
  QVariantList keys;
  {
    QVariantList pair0;
    pair0 << 2 << 1;
    QVariantList pair1;
    pair1 << 2 << 3;
    keys.append(QVariant(pair0));
    keys.append(QVariant(pair1));
  }
  const QSet<QPair<int, int>> pairs = RhiViewport::assembleHiddenPairsFromKeys(keys);
  QCOMPARE(pairs.size(), 2);
  QVERIFY(pairs.contains({2, 1}));
  QVERIFY(pairs.contains({2, 3}));
  // Malformed entries are dropped, never crash the sync.
  QVariantList broken;
  broken << QVariant(QVariantList{5}) << QVariant(QStringLiteral("junk")) << keys.at(0);
  QCOMPARE(RhiViewport::assembleHiddenPairsFromKeys(broken).size(), 1);

  // Canvas gating: the tint applies ONLY on CanvasAssembleView.
  QVERIFY(RhiViewport::assembleBatchShouldTint(pairs, RhiViewport::CanvasAssembleView, 2, 1));
  QVERIFY(RhiViewport::assembleBatchShouldTint(pairs, RhiViewport::CanvasAssembleView, 2, 3));
  QVERIFY(!RhiViewport::assembleBatchShouldTint(pairs, RhiViewport::CanvasAssembleView, 2, 2));
  QVERIFY(!RhiViewport::assembleBatchShouldTint(pairs, RhiViewport::CanvasAssembleView, -1, 1));
  for (const int canvas : {RhiViewport::CanvasView3D, RhiViewport::CanvasPreview}) {
    QVERIFY2(!RhiViewport::assembleBatchShouldTint(pairs, canvas, 2, 1),
             "Prepare/Preview canvases must never read the assemble hidden set");
  }

  // The viewport property retains the list (the QML binding writes here).
  RhiViewport viewport;
  viewport.setCanvasType(RhiViewport::CanvasAssembleView);
  viewport.setAssembleHiddenVolumeKeys(keys);
  QCOMPARE(viewport.assembleHiddenVolumeKeys().size(), 2);
}

// 5.2 batch B6 (upstream GLGizmoCut.cpp:438-446 RightDown): a right click in
// planar cut mode with no modifiers and connector editing off toggles the
// contour part under the ray and suppresses the context menu; connector
// editing mode and non-cut gizmos keep the menu behavior.
void ViewportContextMenuTests::viewportRightClickTogglesCutContour()
{
  ProjectService project;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  UndoRedoManager undo;
  editor.setUndoRedoManager(&undo);
  QVERIFY(editor.addPrimitiveToPlate(0) >= 0);
  // Centered multi-branch arch on the instance origin at bed (100,100,z10):
  // scene bbox x 90..110, y 0..20, z -102..-98 (AXES-ROT bed -> scene).
  {
    auto appendBox = [](indexed_triangle_set &dst, float x0, float x1,
                        float y0, float y1, float z0, float z1) {
      indexed_triangle_set box = Slic3r::its_make_cube(x1 - x0, y1 - y0, z1 - z0);
      for (Slic3r::Vec3f &v : box.vertices)
        v += Slic3r::Vec3f(x0, y0, z0);
      Slic3r::its_merge(dst, box);
    };
    indexed_triangle_set soup;
    appendBox(soup, -10.f, -6.f, -2.f, 2.f, -10.f, 10.f);
    appendBox(soup, 6.f, 10.f, -2.f, 2.f, -10.f, 10.f);
    appendBox(soup, -10.f, 10.f, -2.f, 2.f, 6.f, 10.f);
    Slic3r::TriangleMesh mesh(soup);
    Slic3r::MeshBoolean::self_union(mesh);
    const Slic3r::Vec3f c = mesh.bounding_box().center().cast<float>();
    mesh.translate(-c.x(), -c.y(), -c.z());
    Slic3r::ModelObject *obj = project.rawModel()->objects[0];
    obj->volumes[0]->set_mesh(std::move(mesh));
    obj->volumes[0]->set_transformation(Slic3r::Geometry::Transformation());
    obj->instances.front()->set_offset(Slic3r::Vec3d(100.0, 100.0, 10.0));
    obj->invalidate_bounding_box();
  }
  editor.rebuildAndNotify();
  editor.selectObject(0);

  // Scene snapshot over the arch bounds, sourceObjectIndex 0 so the picked
  // index matches the VM's cut target (the shared helpers pin 7).
  const PrepareSceneData::ModelBounds archBounds{
      90.f, 0.f, -102.f, 110.f, 20.f, -98.f};
  RhiViewport rhi;
  {
    rhi.setWidth(220);
    rhi.setHeight(220);
    rhi.setBedWidth(200.0f);
    rhi.setBedDepth(200.0f);
    rhi.setBedOriginX(-100.0f);
    rhi.setBedOriginY(-100.0f);
    rhi.setCurrentPlateIndex(0);
    rhi.setPlateCount(1);
    rhi.setActivePlateObjectIndices(QVariantList{0});
    rhi.setMeshBatchSourceObjectIndices(QVariantList{0});
    rhi.setMeshBatchVolumeIndices(QVariantList{0});
    rhi.setMeshBatchInstanceIndices(QVariantList{0});
    // Closed-box stage-1 scene over the arch bounds, tagged object 0 (the
    // buildBoxSnapshot helper pins 7; the VM here owns object 0).
    const float x0 = archBounds.minX, y0 = archBounds.minY, z0 = archBounds.minZ;
    const float x1 = archBounds.maxX, y1 = archBounds.maxY, z1 = archBounds.maxZ;
    std::vector<float> positions;
    const float corners[8][3] = {
        {x0, y0, z0}, {x1, y0, z0}, {x1, y1, z0}, {x0, y1, z0},
        {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1},
    };
    for (const auto &corner : corners) {
      positions.push_back(corner[0]);
      positions.push_back(corner[1]);
      positions.push_back(corner[2]);
    }
    std::vector<quint32> indices = {
        0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4,
        3, 7, 6, 3, 6, 2, 1, 2, 6, 1, 6, 5, 0, 4, 7, 0, 7, 3,
    };
    auto chunk = OWzx::MeshChunk::create(
        1, nullptr, std::array<double, 16>{}, false,
        std::move(positions), std::move(indices), archBounds);
    auto snap = std::make_shared<OWzx::SceneSnapshot>();
    snap->worldBounds = archBounds;
    snap->hasWorldBounds = true;
    OWzx::SceneBatchSnapshot batch;
    batch.renderObjectId = 101;
    batch.sourceObjectIndex = 0;
    batch.volumeIndex = 0;
    batch.instanceIndex = 0;
    batch.blobIndex = 0;
    batch.worldBounds = archBounds;
    batch.chunk = std::move(chunk);
    snap->batches.append(std::move(batch));
    auto *store = new OWzx::SceneRenderStore(&rhi);
    store->publishSceneSnapshot(snap);
    rhi.setRenderStore(store);
    const QVector3D center((archBounds.minX + archBounds.maxX) * 0.5f,
                           (archBounds.minY + archBounds.maxY) * 0.5f,
                           (archBounds.minZ + archBounds.maxZ) * 0.5f);
    rhi.requestFitView(center.x(), center.y(), center.z(), 15.0f);
    // Horizontal front view: the click ray stays at its scene height, so it
    // cannot graze the upper part before reaching the lower pillar face.
    rhi.selectView(QStringLiteral("front"));
  }
  rhi.setGizmoMode(RhiViewport::GizmoCut);
  rhi.setCutMode(0);
  rhi.setCutAxis(2);
  rhi.setCutPosition(0.0f);
  rhi.setCutConnectorEditing(false);

  // The bridge handshake, wired exactly like PrepareViewportBridge.qml.
  QObject::connect(&rhi, &RhiViewport::cutContourRightClickRequested, &rhi,
                   [&rhi, &editor](QVector3D origin, QVector3D dir, int picked) {
                     rhi.setCutContourRightClickHandled(
                         editor.toggleCutContourByRay(origin, dir, picked));
                   });

  // Click the left pillar face, clearly inside the LOWER half (bed
  // (92, 100, 5) -> scene (92, 5, -100)); a mid-height click would graze
  // the cut plane itself.
  const QPointF click = rhi.projectWorldToScreen(92.f, 5.f, -100.f);
  QVERIFY2(click.x() > 0.0 && click.y() > 0.0 && click.x() < 220.0 && click.y() < 220.0,
           qPrintable(QStringLiteral("pillar point must project into the viewport: %1,%2")
                          .arg(click.x()).arg(click.y())));

  QSignalSpy contourSpy(&rhi, &RhiViewport::cutContourRightClickRequested);
  QSignalSpy menuSpy(&rhi, &RhiViewport::contextMenuRequested);
  sendRightClick(rhi, click);
  QCOMPARE(contourSpy.count(), 1);
  QCOMPARE(menuSpy.count(), 0); // the consumed right click never opens the menu
  QCOMPARE(editor.cutContourPartCount(), 3);
  QVERIFY(editor.cutContourActive());
  QCOMPARE(editor.cutContourSelectedCount(), 2);

  // Connector editing mode: the same right click keeps the menu behavior and
  // must not toggle contour parts (upstream refuses while m_connectors_editing).
  rhi.setCutConnectorEditing(true);
  editor.resetCutContourSelection();
  sendRightClick(rhi, click);
  QCOMPARE(menuSpy.count(), 1);
  QCOMPARE(editor.cutContourPartCount(), 0);
  rhi.setCutConnectorEditing(false);

  // Non-cut gizmo: the contour gesture is gone, the menu stays.
  rhi.setGizmoMode(RhiViewport::GizmoMove);
  sendRightClick(rhi, click);
  QCOMPARE(menuSpy.count(), 2);
  QCOMPARE(editor.cutContourPartCount(), 0);
}

void ViewportContextMenuTests::multiPlateRowTwoOrbitPivotAndSceneExtentStayInPlateFrame()
{
  RhiViewport viewport;
  viewport.setWidth(400);
  viewport.setHeight(300);
  viewport.setBedWidth(220.0f);
  viewport.setBedDepth(220.0f);
  viewport.setBedOriginX(0.0f);
  viewport.setBedOriginY(0.0f);
  viewport.setPlateCount(6);
  // Plate 4 is on row 1. Its model offset is (264, -264).
  viewport.setCurrentPlateIndex(4);

  float offX = 0.0f;
  float offZ = 0.0f;
  PrepareSceneData::plateGridOffset(4, 6, 220.0f, 220.0f, offX, offZ);
  QCOMPARE(offX, 264.f);
  QCOMPARE(offZ, 264.f);

  viewport.requestZoomToPlate(4);
  const QVector3D expectedPivot(offX + 110.0f, 0.0f, -110.0f + offZ);
  // Drag-orbit on empty space around row-1 plate: project expectedPivot before
  // and after orbiting; because the camera pivots about expectedPivot, its
  // screen projection stays centered in the viewport instead of swinging to +Z.
  const QPointF beforeProj = viewport.projectWorldToScreen(
      expectedPivot.x(), expectedPivot.y(), expectedPivot.z());
  QVERIFY(QLineF(beforeProj, QPointF(200., 150.)).length() < 0.1);
  const auto eye = viewport.cameraEye();
  orbitViewport(viewport);
  QVERIFY((eye - viewport.cameraEye()).length() > 1.f);
  const QPointF afterProj = viewport.projectWorldToScreen(
      expectedPivot.x(), expectedPivot.y(), expectedPivot.z());
  QVERIFY2(std::hypot(afterProj.x() - beforeProj.x(), afterProj.y() - beforeProj.y()) < 2.0,
           qPrintable(QStringLiteral("row-1 plate center drifted during orbit: (%1,%2) -> (%3,%4)")
                          .arg(beforeProj.x()).arg(beforeProj.y())
                          .arg(afterProj.x()).arg(afterProj.y())));
}

void ViewportContextMenuTests::nonMeasurePressDoesNotEmitSpuriousMeasurePick()
{
  RhiViewport viewport;
  configureViewport(viewport, true);
  viewport.setGizmoMode(RhiViewport::GizmoMove);
  QSignalSpy measureSpy(&viewport, &RhiViewport::measurePickRequested);
  QVERIFY(measureSpy.isValid());
  sendLeftClick(viewport, QPointF(110.0, 110.0));
  QCOMPARE(measureSpy.count(), 0);
}

#include "ViewportContextMenuTests.moc"
