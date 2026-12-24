// Exercise the shipped ChatSidebar and both CAD cards with window events.
// All objects are local boxes. Positive updates use the production sandbox.
#include <QtTest>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QThreadPool>
#include <memory>

#include "IsolatedTestProfile.h"
#include "core/services/CadParametricService.h"
#include "core/services/ProjectService.h"
#include "core/services/UndoRedoManager.h"
#include "core/viewmodels/AiViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "qml_gui/BackendContext.h"
#include <libslic3r/TriangleMesh.hpp>

using OWzx::CadBuildResult;
using OWzx::CadParametricService;

namespace {
const QString boxScript = QStringLiteral(
    "from build123d import *\n"
    "PARAMS = {'width': 20, 'depth': 12, 'label': 'seed'}\n"
    "RESULT = Box(PARAMS['width'], PARAMS['depth'], 6)\n");

QQuickItem *visualChild(QQuickItem *root, const QString &name)
{
  if (root->objectName() == name)
    return root;
  for (auto *child : root->childItems())
    if (auto *match = visualChild(child, name))
      return match;
  return nullptr;
}

QString chatText(const char *source)
{
  return QCoreApplication::translate("ChatSidebar", source);
}
} // namespace

class CadCardInteractionTests : public QObject
{
  Q_OBJECT

  QTemporaryDir profile_;
  std::unique_ptr<QQmlApplicationEngine> engine_;
  std::unique_ptr<QQuickWindow> window_;
  CadParametricService *cad_ = nullptr;
  EditorViewModel *editor_ = nullptr;
  AiViewModel *ai_ = nullptr;
  ProjectService *project_ = nullptr;
  QUndoStack *stack_ = nullptr;

  QQuickItem *item(const QString &name) const
  {
    return visualChild(window_->contentItem(), name);
  }

  bool ready(const QString &name) const
  {
    auto *control = item(name);
    return control && control->isVisible() && control->isEnabled() &&
           control->width() > 0 && control->height() > 0 &&
           window_->contentItem()->contains(control->mapToScene(control->boundingRect().center()));
  }

  CadBuildResult box(int width, int depth = 12) const
  {
    CadBuildResult build;
    build.name = QStringLiteral("Same name");
    build.stlPath = profile_.filePath(QStringLiteral("box-%1-%2.stl").arg(width).arg(depth));
    build.ok = Slic3r::make_cube(width, depth, 6).write_binary(build.stlPath.toStdString().c_str());
    build.geometry.valid = build.geometry.watertight = build.geometry.fitsBed = true;
    build.geometry.sizeMm = QVector3D(width, depth, 6);
    build.params = {{"width", width}, {"depth", depth}, {"label", "seed"}};
    build.paramSchema = {{"width", "integer", width, 1, 80, 1},
                         {"depth", "integer", depth, 1, 80, 1},
                         {"label", "string", "seed"}};
    return build;
  }

  QString addBox(int width, int plate = 0)
  {
    const auto build = box(width);
    if (!build.ok)
      return {};
    const int index = editor_->importCadParametricModel(build.stlPath, build.name, plate);
    if (index < 0)
      return {};
    return cad_->registerRecord(build, boxScript, project_->undoObjectId(index), index);
  }

  void select(int index, const QString &id)
  {
    QVERIFY(!id.isEmpty());
    QVERIFY(editor_->selectSourceObject(index));
    QCOMPARE(item("cadParametricCard")->property("cadId").toString(), id);
  }

  void increase(const QString &name, int before, int steps = 1)
  {
    const QString control = "cadParamSlider_" + name;
    QTRY_VERIFY_WITH_TIMEOUT(ready(control), 2000);
    auto *slider = item(control);
    QCOMPARE(slider->property("value").toInt(), before);
    slider->forceActiveFocus(Qt::TabFocusReason);
    QVERIFY(slider->hasActiveFocus());
    for (int i = 0; i < steps; ++i)
      QTest::keyClick(window_.get(), Qt::Key_Right);
    QCOMPARE(slider->property("value").toInt(), before + steps);
    QVERIFY(!cad_->busy());
  }

  void verifyRecord(int index, const QString &id, int revision,
                    const QVariantMap &params, const QByteArray &mesh)
  {
    const auto record = cad_->recordForObject(index);
    QVERIFY(record);
    QCOMPARE(record->cadId, id);
    QCOMPARE(record->stableId, project_->undoObjectId(index));
    QCOMPARE(record->revision, revision);
    QCOMPARE(record->params, params);
    QVERIFY(!mesh.isEmpty());
    QCOMPARE(project_->captureObjectMeshSnapshot(index), mesh);
  }

  // Drain the actual worker without giving the UI thread its queued commit.
  // This makes undo/selection changes before delivery deterministic.
  void holdCompletion(QSignalSpy &busy)
  {
    QVERIFY(busy.wait(5000));
    QVERIFY(cad_->busy());
    QVERIFY(QThreadPool::globalInstance()->waitForDone(90000));
    QVERIFY(cad_->busy());
  }

  void deliver()
  {
    QCoreApplication::sendPostedEvents();
    QVERIFY2(!cad_->busy(), qPrintable(cad_->lastError()));
  }

 private slots:
  void initTestCase()
  {
    QVERIFY(installIsolatedTestProfile(profile_));
    extern void qml_register_types_OWzx();
    qml_register_types_OWzx();
    engine_ = std::make_unique<QQmlApplicationEngine>();
    auto *backend = engine_->singletonInstance<BackendContext *>("OWzx", "Backend");
    QVERIFY(backend);
    cad_ = qobject_cast<CadParametricService *>(backend->cadParametricService());
    editor_ = qobject_cast<EditorViewModel *>(backend->editorViewModel());
    ai_ = qobject_cast<AiViewModel *>(backend->aiViewModel());
    QVERIFY(cad_ && editor_ && ai_ && editor_->undoRedoManager());
    stack_ = editor_->undoRedoManager()->stack();
    project_ = cad_->projectService();
    QVERIFY(project_ && project_ == editor_->projectService());
  }

  void init()
  {
    editor_->clearWorkspace();
    ai_->clearHistory();
    if (!project_->plateCount())
      QVERIFY(project_->addPlate());
    QCOMPARE(project_->plateCount(), 1);
    QVERIFY(project_->setCurrentPlateIndex(0));
    window_ = std::make_unique<QQuickWindow>();
    window_->resize(420, 900);
    QQmlComponent component(engine_.get(), QUrl("qrc:/qml/OWzx/panels/ChatSidebar.qml"));
    auto *sidebar = qobject_cast<QQuickItem *>(component.create());
    QVERIFY2(sidebar, qPrintable(component.errorString()));
    sidebar->setParent(window_.get());
    sidebar->setParentItem(window_->contentItem());
    sidebar->setSize(window_->size());
    window_->show();
    QVERIFY(QTest::qWaitForWindowExposed(window_.get()));
    QVERIFY(item("cadParametricCard"));
  }

  void cleanup()
  {
    window_.reset();
    cad_->cancelAsyncUpdate();
    QVERIFY(QThreadPool::globalInstance()->waitForDone(90000));
    QCoreApplication::sendPostedEvents();
  }

  void pendingEditExpires_data()
  {
    QTest::addColumn<QString>("change");
    for (const char *change : {"selectB", "sameSchema", "backToA", "renameBack", "removeA",
                               "reuseSlot", "reloadSameIds", "detachAndReattach",
                               "undo", "undoRedo", "textFocus"})
      QTest::newRow(change) << QString::fromLatin1(change);
  }

  void pendingEditExpires()
  {
    QFETCH(QString, change);
    const QString b = addBox(32);
    const int widthA = change == "sameSchema" ? 32 : 20;
    const QString a = addBox(widthA);
    QVERIFY(!a.isEmpty() && !b.isEmpty() && a != b);
    select(1, a);
    editor_->clearUndoStack();
    const auto sidecar = cad_->serializeRecordsToJson();
    QVERIFY(!sidecar.isEmpty());
    const auto originalId = project_->undoObjectId(1);
    const auto bMesh = project_->captureObjectMeshSnapshot(0);
    QVERIFY(cad_->recordForObject(0));
    const auto bParams = cad_->recordForObject(0)->params;
    const bool undo = change.startsWith("undo");
    if (undo) {
      const auto p1 = box(25);
      QVERIFY(p1.ok && editor_->applyCadParametricMeshUpdate(1, p1.stlPath, a, cad_, p1));
      QCOMPARE(stack_->count(), 1);
    }

    QSignalSpy busy(cad_, &CadParametricService::busyChanged);
    QSignalSpy failed(cad_, &CadParametricService::asyncBuildFailed);
    if (change == "textFocus") {
      QTRY_VERIFY(ready("cadParamText_label"));
      auto *field = item("cadParamText_label");
      field->forceActiveFocus(Qt::TabFocusReason);
      QVERIFY(field->hasActiveFocus());
      QTest::keyClick(window_.get(), Qt::Key_End);
      QTest::keyClick(window_.get(), Qt::Key_X);
      QCOMPARE(field->property("text").toString(), QStringLiteral("seedx"));
    } else {
      increase("width", undo ? 25 : widthA);
    }

    if (change == "removeA" || change == "reuseSlot") {
      editor_->deleteSelectedObjects();
      QCOMPARE(project_->modelCount(), 1);
      if (change == "reuseSlot") {
        const auto replacement = addBox(45);
        QVERIFY(replacement != a && project_->undoObjectId(1) != originalId);
        select(1, replacement);
      } else {
        select(0, b);
      }
    } else if (change == "reloadSameIds") {
      const auto epoch = cad_->projectEpoch();
      editor_->clearWorkspace();
      if (!project_->plateCount())
        QVERIFY(project_->addPlate());
      for (const int width : {32, 20}) {
        const auto build = box(width);
        QVERIFY(build.ok && editor_->importCadParametricModel(build.stlPath, build.name, 0) >= 0);
      }
      QCOMPARE(cad_->restoreRecordsFromJson(sidecar), 2);
      QVERIFY(cad_->projectEpoch() > epoch && project_->undoObjectId(1) != originalId);
      select(1, a);
    } else if (change == "detachAndReattach") {
      cad_->setProjectService(nullptr);
      const bool unpublished = !cad_->recordCount() && !item("cadParametricCard")->isVisible();
      cad_->setProjectService(project_);
      QVERIFY(unpublished);
      QCOMPARE(cad_->restoreRecordsFromJson(sidecar), 2);
      select(1, a);
    } else if (undo) {
      editor_->undo();
      QVERIFY(stack_->canRedo());
      const auto restored = cad_->recordForObject(1);
      QVERIFY(restored);
      QCOMPARE(restored->revision, 1);
      if (change == "undoRedo")
        editor_->redo();
    } else if (change == "renameBack") {
      QVERIFY(project_->renameObject(1, "temporary"));
      QVERIFY(project_->renameObject(1, "Same name"));
    } else {
      select(0, b);
      if (change == "sameSchema") {
        QTRY_VERIFY(ready("cadParamSlider_width"));
        QCOMPARE(item("cadParamSlider_width")->property("value").toInt(), 32);
      }
      if (change == "backToA")
        select(1, a);
    }

    const int count = stack_->count(), index = stack_->index();
    const auto other = cad_->recordForObject(1);
    QCOMPARE(other.has_value(), change != "removeA");
    const auto mesh = project_->captureObjectMeshSnapshot(1);
    QTest::qWait(400); // Cross the live 180 ms debounce including a frame boundary.
    QVERIFY(QThreadPool::globalInstance()->waitForDone(90000));
    deliver();
    verifyRecord(0, b, 1, bParams, bMesh);
    if (other)
      verifyRecord(1, other->cadId, other->revision, other->params, mesh);
    QCOMPARE(stack_->count(), count);
    QCOMPARE(stack_->index(), index);
    QVERIFY(busy.isEmpty() && failed.isEmpty());
    if (change == "undo")
      QVERIFY(stack_->canRedo());
  }

  void onlyCurrentInputsCoalesce()
  {
    const auto a = addBox(20);
    const auto b = addBox(32);
    QVERIFY(!a.isEmpty() && !b.isEmpty());
    select(0, a);
    editor_->clearUndoStack();
    const auto aMesh = project_->captureObjectMeshSnapshot(0);
    const auto bMesh = project_->captureObjectMeshSnapshot(1);
    QVERIFY(cad_->recordForObject(0) && cad_->recordForObject(1));
    const auto aParams = cad_->recordForObject(0)->params;
    const auto bParams = cad_->recordForObject(1)->params;
    QSignalSpy busy(cad_, &CadParametricService::busyChanged);
    QSignalSpy completed(cad_, &CadParametricService::asyncBuildCompleted);
    increase("width", 20);
    select(1, b);
    increase("depth", 12, 2);
    QTRY_VERIFY(ready("cadParamText_label"));
    auto *field = item("cadParamText_label");
    field->forceActiveFocus(Qt::TabFocusReason);
    QVERIFY(field->hasActiveFocus());
    QTest::keyClick(window_.get(), Qt::Key_End);
    QTest::keyClick(window_.get(), Qt::Key_Y);
    QTest::keyClick(window_.get(), Qt::Key_Return);
    holdCompletion(busy);
    select(0, a);
    deliver();
    QVERIFY2(completed.size() == 1, qPrintable(cad_->lastError()));
    QCOMPARE(completed.first().first().toString(), b);
    QCOMPARE(busy.size(), 2);
    verifyRecord(0, a, 1, aParams, aMesh);
    auto expected = bParams;
    expected["depth"] = 14;
    expected["label"] = QStringLiteral("seedy");
    const auto built = project_->captureObjectMeshSnapshot(1);
    QVERIFY(built != bMesh);
    verifyRecord(1, b, 2, expected, built);
    const auto size = project_->objectLocalBoundingBoxSize(1);
    QVERIFY(qAbs(size.x() - 32) < 0.05 && qAbs(size.y() - 14) < 0.05);
    QCOMPARE(stack_->count(), 1);
    editor_->undo();
    verifyRecord(1, b, 1, bParams, bMesh);
    editor_->redo();
    verifyRecord(1, b, 2, expected, built);
    verifyRecord(0, a, 1, aParams, aMesh);
  }

  void undoBeforeQueuedCompletion()
  {
    const auto a = addBox(20);
    const auto b = addBox(32);
    QVERIFY(!a.isEmpty() && !b.isEmpty());
    select(0, a);
    editor_->clearUndoStack();
    const auto p0Mesh = project_->captureObjectMeshSnapshot(0);
    const auto bMesh = project_->captureObjectMeshSnapshot(1);
    QVERIFY(cad_->recordForObject(0) && cad_->recordForObject(1));
    const auto bParams = cad_->recordForObject(1)->params;
    const auto p0 = cad_->recordForObject(0)->params;
    const auto p1 = box(25);
    QVERIFY(p1.ok && editor_->applyCadParametricMeshUpdate(0, p1.stlPath, a, cad_, p1));
    const auto p1Mesh = project_->captureObjectMeshSnapshot(0);
    QSignalSpy busy(cad_, &CadParametricService::busyChanged);
    QSignalSpy failed(cad_, &CadParametricService::asyncBuildFailed);
    increase("width", 25);
    holdCompletion(busy);
    editor_->undo();
    select(1, b);
    deliver();
    QVERIFY2(failed.isEmpty(), qPrintable(cad_->lastError()));
    verifyRecord(0, a, 1, p0, p0Mesh);
    verifyRecord(1, b, 1, bParams, bMesh);
    QCOMPARE(stack_->count(), 1);
    QCOMPARE(stack_->index(), 0);
    QVERIFY(stack_->canRedo());
    editor_->redo();
    verifyRecord(0, a, 2, p1.params, p1Mesh);
  }

  void filteredRowUsesSourceIndex()
  {
    const auto a = addBox(20);
    QVERIFY(editor_->addPlate());
    const auto b = addBox(32, 1);
    QVERIFY(!a.isEmpty() && !b.isEmpty());
    editor_->setShowAllObjects(false);
    QCOMPARE(editor_->selectedObjectIndex(), 0);
    QCOMPARE(editor_->selectedSourceObjectIndex(), 1);
    select(1, b);
    QTRY_VERIFY(ready("cadParamSlider_width"));
    QCOMPARE(item("cadParamSlider_width")->property("value").toInt(), 32);
  }

  void stagedPlacement_data()
  {
    QTest::addColumn<QString>("change");
    for (const char *change : {"switch", "move", "deleteAndReuse", "full", "newProject"})
      QTest::newRow(change) << QString::fromLatin1(change);
  }

  void stagedPlacement()
  {
    QFETCH(QString, change);
    QVERIFY(editor_->addPlate());
    const auto existing = change == "full" ? box(project_->bedWidthMm() - 1, project_->bedDepthMm() - 1)
                                           : box(28);
    QVERIFY(existing.ok);
    QCOMPARE(editor_->importCadParametricModel(existing.stlPath, "Existing", 1), 0);
    const int key = project_->platePrintIndex(1);
    QVERIFY(key >= 0);
    const auto build = box(20);
    QVERIFY(build.ok);
    const auto id = cad_->stageBuildResult(build, boxScript, 1);
    QVERIFY(!id.isEmpty());
    const QString original = "cadStagePlaceCurrentButton";
    const QString fresh = "cadStagePlaceNewPlateButton";
    const QString status = "cadStageResolution";
    QTRY_VERIFY(ready(original));
    const auto targetLabel = chatText("放入原打印盘（第 %1 盘）");
    QCOMPARE(item(original)->property("text").toString(), targetLabel.arg(2));
    QVERIFY(editor_->setCurrentPlateIndex(0));
    QCOMPARE(item(original)->property("text").toString(), targetLabel.arg(2));
    if (change == "newProject") {
      editor_->clearWorkspace();
      QTRY_VERIFY(item(status) && item(status)->isVisible());
      QCOMPARE(item(status)->property("text").toString(), chatText("暂存模型已失效"));
      QVERIFY(!ready(original) && !ready(fresh));
      QCOMPARE(project_->modelCount(), 0);
      return;
    }
    if (change == "move")
      QVERIFY(editor_->movePlate(1, 0));
    if (change == "deleteAndReuse") {
      QVERIFY(editor_->deletePlate(1));
      QVERIFY(editor_->addPlate());
      QCOMPARE(project_->plateIndexForPrintIndex(key), -1);
      QTRY_VERIFY(!ready(original));
      QTRY_VERIFY(ready(fresh));
      QVERIFY(item("cadStageTargetHint"));
      QCOMPARE(item("cadStageTargetHint")->property("text").toString(),
               chatText("原打印盘已删除，可放入新盘或暂不放入。"));
    } else {
      const int target = project_->plateIndexForPrintIndex(key);
      QCOMPARE(target, change == "move" ? 0 : 1);
      QVERIFY(target != project_->currentPlateIndex());
      QTRY_COMPARE(item(original)->property("text").toString(), targetLabel.arg(target + 1));
    }
    const int objects = project_->modelCount(), plates = project_->plateCount();
    const auto action = change == "deleteAndReuse" ? fresh : original;
    // Let the layout close the gap left by a removed target before hit testing.
    QSignalSpy frame(window_.get(), &QQuickWindow::frameSwapped);
    window_->update();
    QTRY_VERIFY_WITH_TIMEOUT(!frame.isEmpty(), 2000);
    QTRY_VERIFY(ready(action));
    auto *button = item(action);
    QTest::mouseClick(window_.get(), Qt::LeftButton, Qt::NoModifier,
                      button->mapToScene(button->boundingRect().center()).toPoint());
    QTRY_COMPARE(project_->modelCount(), objects + 1);
    QCOMPARE(cad_->stagedBuildCount(), 0);
    const bool onNew = change == "full" || change == "deleteAndReuse";
    QCOMPARE(project_->plateCount(), plates + int(onNew));
    const int target = onNew ? plates : project_->plateIndexForPrintIndex(key);
    QCOMPARE(project_->plateIndexForObject(objects), target);
    QVERIFY(project_->plateObjectIndices(target).contains(objects));
    QCOMPARE(editor_->selectedSourceObjectIndex(), objects);
    QVERIFY(cad_->recordForObject(objects));
    QTRY_VERIFY(item(status) && item(status)->isVisible());
    QCOMPARE(item(status)->property("text").toString(),
             onNew ? chatText("已放入新打印盘") : chatText("已放入原打印盘"));
    QVERIFY(!ready(original) && !ready(fresh));
  }

  void sliderDragWaitsForReleaseAndQueuesWhileBusy()
  {
    const auto id = addBox(20);
    QVERIFY(!id.isEmpty());
    select(0, id);
    editor_->clearUndoStack();

    QTRY_VERIFY_WITH_TIMEOUT(ready("cadParamSlider_width"), 2000);
    QTRY_VERIFY_WITH_TIMEOUT(ready("cadParamSlider_depth"), 2000);
    QSignalSpy frame(window_.get(), &QQuickWindow::frameSwapped);
    window_->update();
    QTRY_VERIFY_WITH_TIMEOUT(!frame.isEmpty(), 2000);
    QPointer<QQuickItem> widthSlider = item("cadParamSlider_width");
    QPointer<QQuickItem> depthSlider = item("cadParamSlider_depth");
    QVERIFY(widthSlider && depthSlider);

    QSignalSpy busy(cad_, &CadParametricService::busyChanged);
    QSignalSpy completed(cad_, &CadParametricService::asyncBuildCompleted);

    // 1. Real mouse drag held longer than the 180 ms debounce must NOT kick
    // off a mid-drag recompute or disable the slider.
    const QPointF startScene = widthSlider->mapToScene(
        QPointF(widthSlider->width() * 0.25, widthSlider->height() * 0.5));
    const QPointF endScene = widthSlider->mapToScene(
        QPointF(widthSlider->width() * 0.55, widthSlider->height() * 0.5));
    QTest::mousePress(window_.get(), Qt::LeftButton, Qt::NoModifier, startScene.toPoint());
    QTRY_VERIFY(widthSlider->property("pressed").toBool());
    QTest::mouseMove(window_.get(), endScene.toPoint(), 20);
    QTest::qWait(260);
    QVERIFY(widthSlider->isEnabled());
    QVERIFY(!cad_->busy());
    QVERIFY(busy.isEmpty());

    const int draggedWidth = widthSlider->property("value").toInt();
    QVERIFY(draggedWidth != 20);

    // 2. Releasing the drag commits via the debounce window cleanly.
    QTest::mouseRelease(window_.get(), Qt::LeftButton, Qt::NoModifier, endScene.toPoint());
    holdCompletion(busy);
    QVERIFY(cad_->busy());

    // 3. While build #1 is still busy, the second slider remains interactive
    // and queues a follow-up update instead of dropping it.
    QVERIFY(!depthSlider.isNull());
    QVERIFY(depthSlider->isEnabled());
    depthSlider->forceActiveFocus(Qt::TabFocusReason);
    QTest::keyClick(window_.get(), Qt::Key_Right);
    QTest::keyClick(window_.get(), Qt::Key_Right);
    QVERIFY(!depthSlider.isNull());
    QCOMPARE(depthSlider->property("value").toInt(), 14);

    // 4. Deliver build #1 -> Repeater delegates survive in-place (not destroyed)
    // and queued follow-up build #2 coalesces and commits automatically.
    QCoreApplication::sendPostedEvents();
    QVERIFY(!widthSlider.isNull());
    QVERIFY(!depthSlider.isNull());
    QCOMPARE(completed.size(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(completed.size() == 2 && !cad_->busy(), 15000);
    QVERIFY(!widthSlider.isNull());
    QVERIFY(!depthSlider.isNull());

    const auto finalRec = cad_->recordForObject(0);
    QVERIFY(finalRec);
    QCOMPARE(finalRec->revision, 3);
    QCOMPARE(finalRec->params.value("width").toInt(), draggedWidth);
    QCOMPARE(finalRec->params.value("depth").toInt(), 14);
    const auto size = project_->objectLocalBoundingBoxSize(0);
    QVERIFY(qAbs(size.x() - draggedWidth) < 0.05 && qAbs(size.y() - 14.0) < 0.05);
  }

  void lazyQuadViewsRenderOnDemand()
  {
    const auto id = addBox(20);
    QVERIFY(!id.isEmpty());
    select(0, id);

    // Collapsed by default: quadViews stay lazy until the user opens the strip.
    const QVariantMap infoBefore = cad_->activeRecordInfo(0);
    QVERIFY(infoBefore.value("hasQuadViews").toBool());
    QVERIFY(infoBefore.value("quadViews").toList().isEmpty());

    QTRY_VERIFY_WITH_TIMEOUT(ready("cadQuadViewToggleButton"), 2000);
    QSignalSpy frame(window_.get(), &QQuickWindow::frameSwapped);
    window_->update();
    QTRY_VERIFY_WITH_TIMEOUT(!frame.isEmpty(), 2000);
    auto *toggleBtn = item("cadQuadViewToggleButton");
    QTest::mouseClick(window_.get(), Qt::LeftButton, Qt::NoModifier,
                      toggleBtn->mapToScene(toggleBtn->boundingRect().center()).toPoint());
    QTRY_VERIFY(item("cadParametricCard")->property("showQuadViews").toBool());
    QTRY_COMPARE(item("cadParametricCard")->property("quadViews").toList().size(), 4);
    QCOMPARE(cad_->activeRecordInfo(0).value("quadViews").toList().size(), 4);
  }
};

int main(int argc, char **argv)
{
  qputenv("QT_QPA_PLATFORM", "offscreen");
  qputenv("QT_QUICK_BACKEND", "software");
  qputenv("QT_SCALE_FACTOR", "1");
  QGuiApplication app(argc, argv);
  CadCardInteractionTests tests;
  return QTest::qExec(&tests, argc, argv);
}

#include "CadCardInteractionTests.moc"
