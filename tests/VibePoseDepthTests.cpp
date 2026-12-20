#include "VibePoseFixture.h"
#include "core/services/ProjectService.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/Vibe3DViewModel.h"
#include "qml_gui/BackendContext.h"
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>
#include <functional>
#include <limits>

namespace {
using Runtime = OWzx::NativeAiAgentRuntime;
using Reply = std::function<void(const QJsonArray &)>;

// Rounded landmarks from VibePoseTests::importedStlWithRoundedPins.
const QList<QPointF> pins{{.39922,.39402}, {.24805,.39402}, {.09687,.39402}, {.46641,.45281},
                          {.60078,.39402}, {.75195,.39402}, {.90313,.39402}, {.53359,.45281}};

QJsonObject arm(int index, double depth)
{
  const auto xy = [index](int joint) {
    const auto &p = pins.at(4 * index + joint);
    return QJsonArray{p.x(), p.y()};
  };
  return {{"shoulder", xy(0)}, {"elbow", xy(1)}, {"wrist", xy(2)}, {"target", xy(3)}, {"depth", depth}};
}
} // namespace

void verifyVibePoseDepth(BackendContext *backend, QQuickWindow *window, bool manual,
                         const std::function<QQuickItem *(const char *)> &find)
{
  auto *project = backend->findChild<ProjectService *>();
  auto *editor = qobject_cast<EditorViewModel *>(backend->editorViewModel());
  auto *vm = qobject_cast<OWzx::Vibe3DViewModel *>(backend->vibe3D());
  QVERIFY(project && editor && vm);
  auto *runtime = vm->findChild<Runtime *>();
  QVERIFY(runtime);
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const auto path = dir.filePath("arms.stl");
  QVERIFY(VibePoseFixture::figure().write_binary(path.toStdString().c_str()));

  QList<Reply> replies;
  const auto cleanup = qScopeGuard([&] {
    vm->close();
    runtime->setRequestSenderForTest({});
    vm->configure({});
    backend->topbarNewProject();
  });
  runtime->setRequestSenderForTest([&](const auto &, const auto &, const auto &,
                                      Runtime::ChunkCallback chunk, Runtime::FinishedCallback done) {
    replies.append([chunk, done](const QJsonArray &arms) {
      const auto text = QJsonDocument(QJsonObject{{"arms", arms}}).toJson(QJsonDocument::Compact);
      const QJsonObject delta{{"content", QString::fromUtf8(text)}};
      const QJsonArray choices{QJsonObject{{"delta", delta}}};
      chunk("data: " + QJsonDocument(QJsonObject{{"choices", choices}}).toJson(QJsonDocument::Compact) + "\n\n");
      done(200, {});
    });
    return Runtime::AbortCallback{};
  });
  Runtime::Config cfg;
  cfg.protocol = OWzx::AiApiProtocol::OpenAi;
  cfg.baseUrl = QStringLiteral("http://localhost:8080/v1");
  cfg.model = QStringLiteral("pose-test");
  vm->configure(cfg);

  const auto nextFrame = [&] {
    QSignalSpy frame(window, &QQuickWindow::afterAnimating);
    window->update();
    return !frame.isEmpty() || frame.wait(2000);
  };
  const auto click = [&](const char *name, QPointF fraction = {.5, .5}) {
    if (!nextFrame()) return false;
    auto *item = find(name);
    auto *panel = find("vibeTools");
    if (!panel || !item || item->window() != window || !item->isVisible() || !item->isEnabled()
        || item->width() <= 0 || item->height() <= 0) return false;
    const QPointF point(item->width() * fraction.x(), item->height() * fraction.y());
    if (panel->isAncestorOf(item)) {
      const double y = item->mapToItem(panel, point).y();
      if (y < 24 || y > panel->height() - 24) {
        const double top = panel->property("contentY").toDouble() + y - panel->height() / 2;
        const double end = panel->property("contentHeight").toDouble() - panel->height();
        panel->setProperty("contentY", qBound(0., top, qMax(0., end)));
      }
      if (!panel->contains(item->mapToItem(panel, point))) return false;
    }
    const auto at = item->mapToScene(point).toPoint();
    if (!window->contentItem()->contains(at)) return false;
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, at);
    QCoreApplication::processEvents();
    return true;
  };
  const auto load = [&] {
    QSignalSpy loaded(project, &ProjectService::loadFinished);
    QVERIFY(editor->loadFile(path));
    QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 30000);
    QVERIFY(loaded.first().first().toBool());
    QCOMPARE(project->modelCount(), 1);
    editor->selectObject(0);
    vm->open();
    QTRY_COMPARE_WITH_TIMEOUT(vm->focusViews().size(), 4, 15000);
    QVERIFY(vm->surfaceReady());
    QTRY_VERIFY(find("vibePoseMode") && find("vibePoseMode")->isEnabled());
    QVERIFY(click("vibePoseMode"));
    QTRY_VERIFY(find("vibePoseDepth") && find("vibePoseDepth")->isVisible());
  };
  QVERIFY(backend->topbarNewProject());
  load();
  if (QTest::currentTestFailed()) return;

  const auto request = [&] {
    auto *prompt = find("vibePrompt");
    auto *consent = find("vibeShareViews");
    if (!prompt || !consent) return false;
    if (prompt->property("text").toString().isEmpty()) {
      if (!click("vibePrompt") || !prompt->hasActiveFocus()) return false;
      QInputMethodEvent input;
      input.setCommitString(QStringLiteral("Move both fists"));
      QCoreApplication::sendEvent(window, &input);
    }
    if (!consent->property("checked").toBool() && !click("vibeShareViews")) return false;
    const auto count = replies.size();
    return click("vibeGenerate") && vm->busy() && replies.size() == count + 1;
  };
  const auto key = [&](const char *name, Qt::Key direction) {
    if (!nextFrame()) return false;
    auto *slider = find(name);
    if (!slider || !slider->isVisible() || !slider->isEnabled() || slider->width() <= 0
        || slider->height() <= 0 || slider->window() != window) return false;
    slider->forceActiveFocus(Qt::TabFocusReason);
    if (!slider->hasActiveFocus()) return false;
    QTest::keyClick(window, direction);
    return true;
  };
  const auto first = [&] { return find("vibePoseDepth")->property("value").toDouble(); };
  const auto second = [&] { return find("vibeSecondPoseDepth")->property("value").toDouble(); };
  const auto separate = [&] {
    auto *slider = find("vibeSecondPoseDepth");
    return slider && slider->isVisible() && slider->isEnabled();
  };
  if (!manual) {
    QVERIFY(request());
    replies.takeFirst()({arm(0, .17477), arm(1, -.18477)});
    QTRY_COMPARE(vm->posePins(), pins);
    QTRY_VERIFY(separate());
    QCOMPARE(first(), .17477);
    QCOMPARE(second(), -.18477);
    const auto label = [&](const char *name, const QString &range, const QString &percent) {
      auto *note = find(name);
      return note && note->isVisible() && note->property("text").toString()
          == range + QCoreApplication::translate("Vibe3DDialog", "朝向镜头 %1%").arg(percent);
    };
    QVERIFY(label("vibePoseDepthLabel", "1–4 · ", "17.477"));
    QVERIFY(label("vibeSecondPoseDepthLabel", "5–8 · ", "-18.477"));

    // An invalid replacement cannot publish a half-parsed pair.
    QVERIFY(request());
    replies.takeFirst()({arm(0, .13), arm(1, 1.01)});
    QTRY_VERIFY(!vm->busy() && !vm->error().isEmpty());
    QCOMPARE(first(), .17477);
    QCOMPARE(second(), -.18477);
    QVERIFY(click("vibeSecondPoseDepth", {.59, .5}));
    const double editedSecond = vm->property("secondPoseDepth").toDouble();
    QVERIFY(editedSecond > .1 && editedSecond < .3);
    QCOMPARE(first(), .17477);
    QCOMPARE(second(), editedSecond);
    QVERIFY(click("vibeRemovePosePin"));
    QCOMPARE(vm->posePins().size(), 7);
    QVERIFY(!find("vibePosePreview")->isEnabled());
    QVERIFY(click("vibeSurface", pins.last()));
    QCOMPARE(vm->posePins().size(), 8);
    QCOMPARE(second(), editedSecond);
    for (int i = 0; i < 4; ++i) QVERIFY(click("vibeRemovePosePin"));
    QCOMPARE(vm->posePins().size(), 4);
    QVERIFY(!separate());
    for (int i = 4; i < 8; ++i) QVERIFY(click("vibeSurface", pins.at(i)));
    QCOMPARE(vm->posePins().size(), 8);
    QVERIFY(!separate());
    QCOMPARE(vm->property("secondPoseDepth").toDouble(), .17477);

    QVERIFY(request());
    replies.takeFirst()({arm(0, .18), arm(1, .2)});
    QTRY_VERIFY(separate());
    QVERIFY(request());
    replies.takeFirst()({arm(0, .15)});
    QTRY_COMPARE(vm->posePins().size(), 4);
    QVERIFY(!separate());
    QCOMPARE(vm->property("secondPoseDepth").toDouble(), .15);
    for (int i = 0; i < 4; ++i) QVERIFY(click("vibeRemovePosePin"));
    QCOMPARE(vm->poseView(), -1);
    QCOMPARE(first(), 0.);

    QVERIFY(request());
    replies.takeFirst()({arm(0, .17), arm(1, .19)});
    QTRY_VERIFY(separate());
    auto *surface = find("vibeSurface");
    QVERIFY(surface && surface->isVisible() && surface->isEnabled() && surface->width() > 100);
    const auto center = surface->mapToScene(surface->boundingRect().center()).toPoint();
    const auto end = center + QPoint(50, 15);
    QTest::mousePress(window, Qt::RightButton, {}, center);
    QTest::mouseMove(window, end);
    QTest::mouseRelease(window, Qt::RightButton, {}, end);
    QTRY_VERIFY_WITH_TIMEOUT(!vm->orbiting() && vm->focusViews().size() == 5, 15000);
    QVERIFY(vm->posePins().isEmpty() && !separate());
    QCOMPARE(first(), 0.);
    QVERIFY(click("vibeView0"));

    // Stop and project invalidation must retire both stream callbacks, even
    // when a new request has the same model, object index, view and pins.
    QVERIFY(request());
    replies.takeFirst()({arm(0, .16), arm(1, .21)});
    QTRY_VERIFY(separate());
    QVERIFY(request());
    QVERIFY(!find("vibePoseDepth")->isEnabled() && !find("vibeSecondPoseDepth")->isEnabled());
    vm->setPoseDepth(.25);
    QVERIFY(click("vibeCancel"));
    QVERIFY(!vm->busy() && !vm->ready());
    QCOMPARE(first(), .16);
    QCOMPARE(second(), .21);
    QVERIFY(request());
    replies.takeFirst()({arm(0, .33), arm(1, -.21)});
    QVERIFY(vm->busy() && vm->posePins() == pins);
    QCOMPARE(first(), .16);
    QCOMPARE(second(), .21);
    QVERIFY(backend->topbarNewProject());
    QTRY_COMPARE(vm->index(), -1);
    QVERIFY(vm->posePins().isEmpty() && !vm->busy() && !vm->ready());
    load();
    if (QTest::currentTestFailed()) return;
    QCOMPARE(first(), 0.);
    QVERIFY(!separate());
    QVERIFY(request());
    replies.takeFirst()({arm(0, .3), arm(1, .4)});
    QVERIFY(vm->busy() && vm->posePins().isEmpty());
    replies.takeFirst()({arm(0, .17477), arm(1, .18477)});
    QTRY_VERIFY(separate());
    QCOMPARE(vm->posePins(), pins);
    QCOMPARE(first(), .17477);
    QCOMPARE(second(), .18477);
  } else {
    // Use exact landmarks for the solve. UI pixel rounding is exercised by
    // the remove/re-pick sequence in the other row.
    vm->setPoseDepth(.17977);
    for (int i = 0; i < pins.size(); ++i) vm->setPosePin(0, i, pins.at(i));
    QCOMPARE(vm->posePins(), pins);
    QVERIFY(!separate());
    QCOMPARE(first(), .17977);
  }
  QVERIFY(replies.isEmpty());
  const auto clean = project->projectStateFingerprint();
  const auto original = project->volumeMeshTriangleMesh(0, 0);
  QVERIFY(original);
  vm->setPoseDepth(std::numeric_limits<double>::quiet_NaN());
  vm->setPoseDepth(1.1);
  QCOMPARE(first(), manual ? .17977 : .17477);
  QSignalSpy broad(vm, &OWzx::Vibe3DViewModel::changed);
  QVERIFY(key("vibePoseDepth", Qt::Key_Right));
  if (!manual) {
    QCOMPARE(first(), .17977);
    QCOMPARE(second(), .18477);
    QVERIFY(key("vibeSecondPoseDepth", Qt::Key_Left));
    QCOMPARE(first(), .17977);
    QCOMPARE(second(), .17977);
    QVERIFY(separate());
    QVERIFY(key("vibePoseDepth", Qt::Key_Right));
    QCOMPARE(second(), .17977);
  }
  QCOMPARE(broad.size(), 0);
  QCOMPARE(first(), .18477);
  QCOMPARE(vm->poseDepth(), .18477);
  const double rightDepth = manual ? .18477 : .17977;
  QCOMPARE(vm->property("secondPoseDepth").toDouble(), rightDepth);
  if (!manual) {
    // Cancel synchronously at the busy transition, before the queued result.
    // The retry below must publish the only history entry.
    bool stopped = false;
    const auto stop = QObject::connect(vm, &OWzx::Vibe3DViewModel::changed, vm, [&] {
      if (vm->busy()) {
        stopped = true;
        vm->cancel();
      }
    }, Qt::SingleShotConnection);
    const bool started = click("vibePosePreview");
    QObject::disconnect(stop);
    QVERIFY(started && stopped && !vm->busy() && !vm->ready());
    QVERIFY(!vm->apply() && vm->history().isEmpty());
    QCOMPARE(first(), .18477);
    QCOMPARE(second(), .17977);
  }
  QVERIFY(click("vibePosePreview"));
  QTRY_VERIFY_WITH_TIMEOUT(!vm->busy(), 30000);
  QVERIFY2(vm->ready(), qPrintable(vm->error()));
  QCOMPARE(vm->history().size(), 1);
  QCOMPARE(project->projectStateFingerprint(), clean);
  if (!manual) {
    QVERIFY(click("vibeView3"));
    QVERIFY(click("vibeCancel"));
    QVERIFY(separate());
    QCOMPARE(first(), .18477);
    QCOMPARE(second(), .17977);
    QVERIFY(click("vibeView1"));
    QVERIFY(vm->posePins().isEmpty());
    QCOMPARE(first(), 0.);
    QVERIFY(!separate());
    QVERIFY(click("vibeBrushMode"));
    vm->recall(0);
    QVERIFY(vm->ready());
    QVERIFY(click("vibeCancel"));
    QTRY_VERIFY(separate());
    QCOMPARE(find("vibeTools")->property("editView").toInt(), 0);
    QCOMPARE(vm->posePins(), pins);
    QCOMPARE(first(), .18477);
    QCOMPARE(second(), .17977);
    QVERIFY(click("vibePosePreview"));
    QTRY_VERIFY_WITH_TIMEOUT(!vm->busy(), 30000);
    QVERIFY2(vm->ready(), qPrintable(vm->error()));
  }
  QVERIFY(original == project->volumeMeshTriangleMesh(0, 0));
  QVERIFY(click("vibeApply"));
  const auto applied = project->volumeMeshTriangleMesh(0, 0);
  QVERIFY(applied && original != applied);
  QVERIFY(project->projectStateFingerprint() != clean);
  // The front projection fills 86% of the square. Positive depth is -Y.
  // Use the two original fist rings as independent physical witnesses.
  const double width = 102.4 / .86;
  const auto center = original->center();
  for (int sign : {-1, 1}) {
    const auto goal = pins.at(sign < 0 ? 3 : 7);
    const auto fist = VibePoseFixture::centerAt(*original, *applied, 48 * sign);
    const Slic3r::Vec3d expected = center + width * Slic3r::Vec3d(
        goal.x() - .5, -(sign < 0 ? .18477 : rightDepth), .52 - goal.y());
    QVERIFY2((fist - expected).norm() < .005, sign < 0 ? "first wrist" : "second wrist");
  }
  editor->undo();
  QVERIFY(original == project->volumeMeshTriangleMesh(0, 0));
  QCOMPARE(project->projectStateFingerprint(), clean);
  editor->redo();
  QVERIFY(applied == project->volumeMeshTriangleMesh(0, 0));
}
