#include <libslic3r/Model.hpp>
#include "core/model/PartPlateList.h"
#include "core/services/CadParametricService.h"
#include "core/services/ProjectService.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/Vibe3DViewModel.h"
#include "qml_gui/BackendContext.h"
#include <QDataStream>
#include <QInputMethodEvent>
#include <QJsonDocument>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <QtTest>
#include <functional>
#include <optional>
#include <utility>

namespace {
using OWzx::Fit;
using Slic3r::Transform3d;
using Slic3r::Vec3d;
using Runtime = OWzx::NativeAiAgentRuntime;
using Find = std::function<QQuickItem *(const char *)>;

const Vec3d oldCenter(3, -2, 4);
const Vec3d newCenter(13, -7, -3);
const Vec3d newSize(10, 8, 10);

Slic3r::TriangleMesh box(const Vec3d &center, const Vec3d &size)
{
  auto mesh = Slic3r::make_cube(size.x(), size.y(), size.z());
  mesh.translate((center - size * .5).cast<float>());
  return mesh;
}

Transform3d component(double dx = 0)
{
  Transform3d t;
  t.matrix() << 0, -.75, 0, 4 + dx, 1.25, 0, 0, -6, 0, 0, 1.5, 2, 0, 0, 0, 1;
  return t;
}

Transform3d instance(int i)
{
  Transform3d t = Transform3d::Identity();
  if (i) t.matrix() << 0, -1, 0, 146, 1, 0, 0, 88, 0, 0, 1, 10, 0, 0, 0, 1;
  else t.translation() = Vec3d(60, 65, 10);
  return t;
}

Transform3d assembly(int i)
{
  auto t = instance(1 - i);
  t.translation() = Vec3d(70 + 40 * i, 33, 21);
  return t;
}

// Compare the eight actual world-space corners, allowing STL vertex duplication.
bool corners(const std::vector<Slic3r::Vec3f> &vertices, const Transform3d &actual,
             const Transform3d &expected, const Vec3d &center = newCenter)
{
  unsigned seen = 0;
  for (const auto &v : vertices) {
    const Vec3d p = actual * v.cast<double>();
    bool found = false;
    for (int k = 0; k < 8; ++k) {
      const Vec3d signs(k & 1 ? 1 : -1, k & 2 ? 1 : -1, k & 4 ? 1 : -1);
      const Vec3d want = expected * (center + .5 * signs.cwiseProduct(newSize));
      if ((want - p).norm() < 1e-4) {
        seen |= 1u << k;
        found = true;
        break;
      }
    }
    if (!found) return false;
  }
  return seen == 255;
}

void checkInstances(const Slic3r::ModelObject &object, int target, const Vec3d &center)
{
  QCOMPARE(object.instances.size(), 2u);
  const auto &volume = *object.volumes.at(target);
  QVERIFY(volume.get_matrix().isApprox(component(), 1e-8));
  QVERIFY(corners(volume.mesh().its.vertices, Transform3d::Identity(), Transform3d::Identity(), center));
  for (int i = 0; i < 2; ++i) {
    auto &copy = *object.instances.at(i);
    QVERIFY(copy.get_matrix().isApprox(instance(i), 1e-8));
    QVERIFY(copy.is_assemble_initialized());
    QVERIFY(copy.get_assemble_transformation().get_matrix().isApprox(assembly(i), 1e-8));
    QVERIFY(copy.get_offset_to_assembly().isApprox(Vec3d(3, -4, i), 1e-8));
    for (int j = 1; j < int(object.volumes.size()); ++j) {
      const auto &part = *object.volumes[j];
      const auto expected = component(j == target ? 0 : j == 3 ? -30 : 30);
      QVERIFY(corners(part.mesh().its.vertices, copy.get_matrix() * part.get_matrix(),
                      instance(i) * expected, center));
      QVERIFY(corners(part.mesh().its.vertices, copy.get_assemble_transformation().get_matrix() * part.get_matrix(),
                      assembly(i) * expected, center));
    }
  }
}

// Reuse the legacy bare-3MF path exercised by
// ViewModelSmokeTests::fullObjectSnapshotCarriesConnectorsAndLegacyBlobs.
void checkSnapshot(ProjectService *project, bool registered)
{
  const auto center = project->volumeMeshTriangleMesh(0, 1)->center();
  const auto snapshot = project->captureFullObjectSnapshot(0);
  QDataStream data(snapshot);
  data.setByteOrder(QDataStream::LittleEndian);
  data.setVersion(QDataStream::Qt_6_0);
  QCOMPARE(data.skipRawData(8), 8);
  quint32 version = 0;
  QByteArray archive;
  data >> version >> archive;
  QCOMPARE(version, 1u);
  QCOMPARE(data.status(), QDataStream::Ok);
  for (const auto &blob : {snapshot, archive}) {
    ProjectService restored;
    QCOMPARE(restored.restoreFullObjectSnapshot(blob, -1, "copy", true, true, 0), 0);
    QCOMPARE(restored.objectVolumeCount(0), 2);
    auto *object = restored.rawModel()->objects.at(0);
    const auto &part = *object->volumes[1];
    if (registered) {
      checkInstances(*object, 1, newCenter);
    } else {
      // Center and Grip still take the unmarked reader path even for
      // off-center meshes with no source filename.
      QVERIFY(part.mesh().center().norm() < 1e-5);
      QVERIFY(corners(part.mesh().its.vertices, part.get_matrix(), component(), center));
    }
  }
}

// Read just the standard 3MF build, production components and mesh resources.
// This calculation does not consult model_settings.config or the BBS importer.
void checkArchive(ProjectService *project, const QString &archive, int target, bool shared)
{
  QTemporaryDir extracted;
  QVERIFY(extracted.isValid());
  const auto read = [&](const QString &path) {
    QFile file(project->extractArchiveEntry(archive, path, extracted.path()));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
  };
  QXmlStreamReader xml(read("3D/3dmodel.model"));
  std::vector<Transform3d> build, parts;
  QStringList ids, paths;
  QString root;
  while (!xml.atEnd()) {
    xml.readNext();
    if (!xml.isStartElement()) continue;
    const auto a = xml.attributes();
    if (xml.name() == u"object") root = a.value("id").toString();
    if (xml.name() != u"component" && xml.name() != u"item") continue;
    const auto values = a.value("transform").toString().simplified().split(' ');
    QCOMPARE(values.size(), 12);
    Transform3d t = Transform3d::Identity();
    for (int k = 0; k < 12; ++k) {
      bool ok = false;
      t(k % 3, k / 3) = values[k].toDouble(&ok);
      QVERIFY(ok);
    }
    if (xml.name() == u"item") {
      QCOMPARE(a.value("objectid").toString(), root);
      build.push_back(t);
    } else {
      parts.push_back(t);
      ids << a.value("objectid").toString();
      paths << a.value("p:path").toString();
    }
  }
  QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
  QCOMPARE(build.size(), 2u);
  QCOMPARE(parts.size(), 4u);
  if (shared) {
    QCOMPARE(ids.at(1), ids.at(2));
    QCOMPARE(ids.at(1), ids.at(3));
    QCOMPARE(paths.at(1), paths.at(2));
    QCOMPARE(paths.at(1), paths.at(3));
  }
  for (int j = 1; j < 4; ++j) {
    QVERIFY(paths[j].startsWith("/3D/"));
    QXmlStreamReader mesh(read(paths[j].mid(1)));
    bool selected = false;
    std::vector<Slic3r::Vec3f> vertices;
    while (!mesh.atEnd()) {
      mesh.readNext();
      if (!mesh.isStartElement()) continue;
      const auto a = mesh.attributes();
      if (mesh.name() == u"object") selected = a.value("id") == ids[j];
      if (selected && mesh.name() == u"vertex")
        vertices.emplace_back(a.value("x").toFloat(), a.value("y").toFloat(), a.value("z").toFloat());
    }
    QVERIFY2(!mesh.hasError(), qPrintable(mesh.errorString()));
    for (int i = 0; i < 2; ++i)
      QVERIFY(corners(vertices, build[i] * parts[j],
                      instance(i) * component(j == target ? 0 : j == 3 ? -30 : 30)));
  }
}

bool click(QQuickWindow *window, const Find &find, const char *name)
{
  QSignalSpy frame(window, &QQuickWindow::afterAnimating);
  window->update();
  if (frame.isEmpty() && !frame.wait(2000)) return false;
  auto *item = find(name);
  auto *panel = find("vibeTools");
  if (!item || !panel || !item->isVisible() || !item->isEnabled() || item->window() != window
      || item->width() <= 0 || item->height() <= 0) return false;
  const QPointF point(item->width() / 2, item->height() / 2);
  if (panel->isAncestorOf(item)) {
    const auto y = item->mapToItem(panel, point).y();
    const auto end = panel->property("contentHeight").toDouble() - panel->height();
    const auto top = panel->property("contentY").toDouble() + y - panel->height() / 2;
    panel->setProperty("contentY", qBound(0., top, qMax(0., end)));
    if (!panel->contains(item->mapToItem(panel, point))) return false;
  }
  const auto at = item->mapToScene(point).toPoint();
  if (!window->contentItem()->contains(at)) return false;
  QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, at);
  QCoreApplication::processEvents();
  return true;
}
} // namespace

void verifyVibePlacement(BackendContext *backend, QQuickWindow *window, int fit,
                         bool generated, bool segment, const Find &find)
{
  auto *project = backend->findChild<ProjectService *>();
  auto *editor = qobject_cast<EditorViewModel *>(backend->editorViewModel());
  auto *vm = qobject_cast<OWzx::Vibe3DViewModel *>(backend->vibe3D());
  QVERIFY(project && editor && vm);
  auto *runtime = vm->findChild<Runtime *>();
  QVERIFY(runtime);
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const auto path = dir.filePath("fixture.stl");
  const auto url = QUrl::fromLocalFile(path);
  const auto tool = segment ? box({22.5, 10, 10}, {7, 5, 5}) : box(newCenter, newSize);
  QVERIFY(tool.write_binary(path.toStdString().c_str()));
  const QString script = QStringLiteral("const Y_UP = false; const PARAMS = {}; const RESULT = new THREE.Group(); "
                                        "const part = new THREE.Mesh(new THREE.BoxGeometry(%1)); "
                                        "part.position.set(%2); RESULT.add(part);")
      .arg(segment ? "7,5,5" : "10,8,10", segment ? "22.5,10,10" : "13,-7,-3");

  std::function<void()> reply;
  QByteArray request;
  const int choice = backend->dirtyProjectChoice();
  backend->setDirtyProjectChoice(2);
  const auto cleanup = qScopeGuard([&] {
    vm->close();
    runtime->setRequestSenderForTest({});
    vm->configure({});
    backend->topbarNewProject();
    backend->setDirtyProjectChoice(choice);
  });
  QVERIFY(backend->topbarNewProject());
  runtime->setRequestSenderForTest([&](const auto &, const auto &, const QByteArray &body,
                                      Runtime::ChunkCallback chunk, Runtime::FinishedCallback done) {
    request = body;
    reply = [chunk, done, script] {
      const auto text = QJsonDocument(QJsonObject{{"name", "Fixture"}, {"script", script}})
                            .toJson(QJsonDocument::Compact);
      const QJsonObject delta{{"content", QString::fromUtf8(text)}};
      const QJsonArray choices{QJsonObject{{"delta", delta}}};
      chunk("data: " + QJsonDocument(QJsonObject{{"choices", choices}}).toJson(QJsonDocument::Compact) + "\n\n");
      done(200, {});
    };
    return Runtime::AbortCallback{};
  });
  Runtime::Config cfg;
  cfg.protocol = OWzx::AiApiProtocol::OpenAi;
  cfg.baseUrl = QStringLiteral("http://localhost:8080/v1");
  cfg.model = QStringLiteral("vibe-placement");
  vm->configure(cfg);

  QCOMPARE(project->addPrimitiveToPlate(0), 0);
  auto object = [&] { return project->rawModel()->objects.at(0); };
  if (segment) {
    // Same disconnected hand as VibeGeometryTests::segmentReplacement.
    auto body = Slic3r::make_cube(20, 20, 20);
    body.merge(box({30, 10, 10}, {8, 8, 8}));
    object()->volumes[0]->set_mesh(std::move(body));
    object()->volumes[0]->set_transformation(Transform3d::Identity());
  } else {
    QVERIFY(project->addPrimitive(0, 0, 0));
    QCOMPARE(project->addObjectInstance(0), 1);
    project->plateListMut()->plate(0)->addInstance(0, 1);
    auto *obj = object();
    obj->volumes[0]->set_mesh(box({-5.5, -2, 4}, {5, 20, 24}));
    obj->volumes[1]->set_mesh(box(oldCenter, {20, 8, 10}));
    for (int i = 0; i < 2; ++i) {
      obj->volumes[i]->set_transformation(component());
      obj->instances[i]->set_transformation(Slic3r::Geometry::Transformation(instance(i)));
      obj->instances[i]->set_assemble_from_transform(assembly(i));
      obj->instances[i]->set_offset_to_assembly(Vec3d(3, -4, i));
    }
  }
  object()->invalidate_bounding_box();
  editor->rebuildAndNotify();
  const auto press = [&](const char *name) { return click(window, find, name); };
  const auto selectFit = [&](int wanted) {
    auto *combo = find("vibeFit");
    if (!combo || !combo->isVisible() || !combo->isEnabled()) return false;
    combo->forceActiveFocus(Qt::TabFocusReason);
    if (!combo->hasActiveFocus()) return false;
    const auto index = [&] { return combo->property("currentIndex").toInt(); };
    for (int remaining = 2; remaining && index() != wanted; --remaining)
      QTest::keyClick(window, wanted < index() ? Qt::Key_Up : Qt::Key_Down);
    return index() == wanted && combo->property("currentText").toString().size() > 0;
  };
  int target = segment ? 0 : 1;
  const auto open = [&] {
    if (segment) editor->selectObject(0);
    else editor->selectVolumeBySource(0, target);
    vm->open();
    QCOMPARE(vm->index(), target);
    QTRY_COMPARE_WITH_TIMEOUT(vm->focusViews().size(), 4, 15000);
    QTRY_VERIFY(find("vibeReplaceMode") && find("vibeReplaceMode")->isVisible());
    QVERIFY(press("vibeReplaceMode"));
    if (segment) {
      QVector<OWzx::SurfaceView> views;
      OWzx::previewTarget(OWzx::capturePart(project, 0, 0), &views);
      QCOMPARE(views.size(), 4);
      const auto p = views[0].projection.map(QVector3D(30, 6, 10));
      const double x = p.x() / views[0].side, y = p.y() / views[0].side;
      vm->lasso(0, {QPointF(x - .04, y - .04), QPointF(x + .04, y - .04),
                    QPointF(x + .04, y + .04), QPointF(x - .04, y + .04)});
      QVERIFY(vm->selectedFaces() > 0);
    }
    QVERIFY(selectFit(fit));
  };
  const auto ready = [&] {
    QTRY_VERIFY_WITH_TIMEOUT(!vm->busy(), 30000);
    QVERIFY2(vm->ready(), qPrintable(vm->error()));
    QCOMPARE(vm->candidateFit(), fit);
    QCOMPARE(vm->candidateMode(), segment ? 2 : 1);
    for (int i = 0; i < 4; ++i) {
      QVERIFY(!vm->image(i, false).isEmpty());
      QVERIFY(!vm->image(i, true).isEmpty());
    }
  };
  const auto deliver = [&] {
    QTRY_VERIFY_WITH_TIMEOUT(reply || !vm->busy(), 15000);
    QVERIFY2(reply, qPrintable(vm->error()));
    QVERIFY(!request.contains(path.toUtf8()));
    if (fit == int(Fit::Original)) {
      QVERIFY(request.contains(segment ? "(30,10,10)" : "(3,-2,4)"));
      if (segment) QVERIFY(request.contains("(20,10,10)"));
    }
    std::exchange(reply, {})();
    ready();
  };
  const auto apply = [&] {
    const auto before = project->volumeMeshTriangleMesh(0, target);
    const auto sibling = project->volumeMeshTriangleMesh(0, 0);
    const auto revision = project->projectStateFingerprint();
    QVERIFY(press("vibeApply"));
    QTRY_VERIFY(!find("vibeCancel") || !find("vibeCancel")->isVisible());
    const auto after = project->volumeMeshTriangleMesh(0, target);
    QVERIFY(after && after != before);
    const auto updated = project->projectStateFingerprint();
    QVERIFY(updated != revision);
    editor->undo();
    QVERIFY(project->volumeMeshTriangleMesh(0, target) == before);
    QCOMPARE(project->projectStateFingerprint(), revision);
    editor->redo();
    QVERIFY(project->volumeMeshTriangleMesh(0, target) == after);
    QCOMPARE(project->projectStateFingerprint(), updated);
    if (segment) {
      QVERIFY(after->stats().manifold());
      QVERIFY(std::abs(after->stats().volume - 8150.) < .01);
      QCOMPARE(after->stats().max.x(), 26.f);
    } else {
      QVERIFY(project->volumeMeshTriangleMesh(0, 0) == sibling);
      Vec3d center = fit == int(Fit::Original) ? newCenter : oldCenter;
      if (fit == int(Fit::Grip)) {
        // The old joint is centered at (-5,-2,4), 10% along X. The new
        // tool is half as long and has identical transverse dimensions.
        center.x() = after->center().x();
        QVERIFY(std::abs(center.x() + 1) < .08);
        QVERIFY(OWzx::partContact(OWzx::capturePart(project, 0, target)).volume > 0);
      }
      checkInstances(*object(), target, center);
    }
  };

  open();
  if (QTest::currentTestFailed()) return;
  if (!segment) QVERIFY(vm->hasContact());
  const auto revision = project->projectStateFingerprint();
  const auto label = find("vibeFit")->property("currentText").toString();
  if (generated) {
    QVERIFY(press("vibePrompt"));
    QVERIFY(find("vibePrompt")->hasActiveFocus());
    QInputMethodEvent input;
    input.setCommitString(QStringLiteral("Replace the fixture"));
    QCoreApplication::sendEvent(window, &input);
    QVERIFY(press("vibeGenerate"));
    deliver();
  } else {
    const int index = find("vibeFit")->property("currentIndex").toInt();
    if (segment) vm->loadSegment(url, index);
    else vm->load(url, index);
    ready();
  }
  if (QTest::currentTestFailed()) return;
  QCOMPARE(project->projectStateFingerprint(), revision);
  QTRY_VERIFY(find("vibeCandidateFit") && find("vibeCandidateFit")->isVisible());
  QCOMPARE(find("vibeCandidateFit")->property("text").toString(), label);
  if (fit == int(Fit::Original)) {
    QVERIFY(press("vibeCancel"));
    QVERIFY(selectFit(int(Fit::Center)));
    QVERIFY(press("vibeBrushMode"));
    vm->recall(0);
    QTRY_VERIFY(find("vibeCandidateFit")->isVisible());
    QCOMPARE(find("vibeCandidateFit")->property("text").toString(), label);
    QVERIFY(press("vibeCancel"));
    QTRY_VERIFY(find("vibeFit")->isVisible());
    QCOMPARE(find("vibeFit")->property("currentIndex").toInt(), fit);
    vm->recall(0);
    if (generated) {
      vm->generateWithContext("Keep the same anchor", int(Fit::Center), false);
      deliver();
      if (QTest::currentTestFailed()) return;
      QCOMPARE(vm->history().size(), 2);
    }
    QCOMPARE(project->projectStateFingerprint(), revision);
  }
  apply();
  if (!QTest::currentTestFailed() && !segment && !generated)
    checkSnapshot(project, fit == int(Fit::Original));
  if (QTest::currentTestFailed() || segment || fit != int(Fit::Original)) return;

  // Same mesh, three component poses. The unregistered component must
  // retain ordinary centering in either XML order. The two registered
  // components must continue sharing their unmodified vertices.
  auto *part = object()->volumes.at(1);
  auto *ordinary = object()->add_volume_with_shared_mesh(*part);
  ordinary->set_transformation(component(30));
  auto *twin = object()->add_volume_with_shared_mesh(*part);
  twin->source = part->source;
  ordinary->name = twin->name = part->name;
  twin->set_transformation(component(-30));
  if (generated) {
    std::swap(object()->volumes[1], object()->volumes[2]);
    target = 2;
  }
  object()->invalidate_bounding_box();
  editor->rebuildAndNotify();
  for (int pass = 0; pass < 2; ++pass) {
    const auto archive = dir.filePath(QStringLiteral("registered-%1.3mf").arg(pass));
    QVERIFY2(project->saveProject(archive), qPrintable(project->lastError()));
    checkArchive(project, archive, target, pass == 0);
    if (QTest::currentTestFailed()) return;
    QVERIFY(backend->topbarNewProject());
    QSignalSpy loaded(project, &ProjectService::loadFinished);
    QVERIFY(project->loadProject(archive));
    QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 30000);
    QVERIFY2(loaded.first().first().toBool(), qPrintable(project->lastError()));
    editor->rebuildAndNotify();
    QCOMPARE(project->objectVolumeCount(0), 4);
    const auto registered = project->volumeMeshTriangleMesh(0, target);
    const auto unmarked = project->volumeMeshTriangleMesh(0, 3 - target);
    QVERIFY(registered && unmarked && registered != unmarked);
    QVERIFY(unmarked->center().norm() < 1e-6);
    if (pass == 0) QVERIFY(registered == project->volumeMeshTriangleMesh(0, 3));
    checkInstances(*object(), target, newCenter);
    if (QTest::currentTestFailed()) return;
    open();
    if (QTest::currentTestFailed()) return;
    vm->load(url, fit);
    ready();
    if (QTest::currentTestFailed()) return;
    apply();
    if (QTest::currentTestFailed()) return;
  }

  open();
  if (QTest::currentTestFailed()) return;
  vm->load(url, -1);
  vm->generate("Invalid placement", 3);
  QVERIFY(!vm->busy() && !vm->ready() && !reply);
  vm->generate("Late answer", fit);
  QVERIFY(vm->busy() && reply);
  QVERIFY(backend->topbarNewProject());
  QCOMPARE(project->addPrimitiveToPlate(0), 0);
  QVERIFY(project->addPrimitive(0, 0, 0));
  if (target == 2) QVERIFY(project->addPrimitive(0, 0, 0));
  editor->rebuildAndNotify();
  editor->selectVolumeBySource(0, target);
  const auto fresh = project->projectStateFingerprint();
  std::exchange(reply, {})();
  QCoreApplication::processEvents();
  QVERIFY(!vm->busy() && !vm->ready() && !vm->apply());
  QVERIFY(vm->history().isEmpty());
  QCOMPARE(project->projectStateFingerprint(), fresh);
  QVERIFY(press("vibeCancel"));

  if (generated) {
    // The same script in standalone CAD still centers XY and sits on Z=0.
    std::optional<OWzx::CadBuildResult> result;
    OWzx::CadParametricService cad;
    cad.executeScriptAsync(script, "Fixture", {}, .005, .1, false, "threejs",
                           [&](const OWzx::CadBuildResult &r) { result = r; });
    QTRY_VERIFY_WITH_TIMEOUT(result.has_value(), 30000);
    QVERIFY2(result->ok, qPrintable(result->error));
    QCOMPARE(result->geometry.bboxMinMm, QVector3D(-5, -4, 0));
    QCOMPARE(result->geometry.bboxMaxMm, QVector3D(5, 4, 10));
  }
}
