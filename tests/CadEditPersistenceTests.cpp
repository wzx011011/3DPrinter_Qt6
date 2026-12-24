#include <QtTest>
#include <QProcess>
#include <QScopeGuard>
#include <QThreadPool>

#include "IsolatedTestProfile.h"
#include "core/services/AutoSaveService.h"
#include "core/services/CadParametricService.h"
#include "core/services/CadQuadViewRenderer.h"
#include "core/services/CadSandboxRunner.h"
#include "core/services/PresetService.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/services/UndoRedoManager.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include <QImage>
#include <QSet>

#include <libslic3r/GCodeReader.hpp>
#include <libslic3r/TriangleMesh.hpp>
#include <libslic3r/miniz_extension.hpp>

namespace {
using OWzx::CadBuildResult;
using OWzx::CadParametricService;

const auto name = QStringLiteral("Same box");
const auto script = QStringLiteral(
    "from build123d import *\n"
    "PARAMS = {'width': 20}\n"
    "RESULT = Box(PARAMS['width'], 12, 6, align=(Align.MIN, Align.MIN, Align.MIN))\n");

struct Scene {
  QTemporaryDir dir;
  ProjectService project;
  SliceService slice{&project};
  CadParametricService cad{&project};
  UndoRedoManager undo;
  EditorViewModel editor{&project, &slice};

  Scene() {
    editor.setUndoRedoManager(&undo);
    editor.bindCadParametricService(&cad);
  }

  CadBuildResult box(int width) {
    CadBuildResult build;
    build.name = name;
    build.stlPath = dir.filePath(QStringLiteral("box-%1.stl").arg(width));
    build.ok = dir.isValid() &&
        Slic3r::make_cube(width, 12, 6).write_binary(build.stlPath.toStdString().c_str());
    build.params = {{"width", width}};
    build.paramSchema = {{"width", "integer", width, 1, 80, 1, "mm", "Width"}};
    auto &g = build.geometry;
    g.valid = g.watertight = g.meshWatertight = g.brepValid = g.brepManifold = g.fitsBed = true;
    g.sizeMm = g.bboxMaxMm = QVector3D(width, 12, 6);
    g.volumeMm3 = width * 12 * 6;
    g.volumeCm3 = g.volumeMm3 / 1000.;
    g.surfaceAreaMm2 = 2 * (width * 18 + 12 * 6);
    g.solidCount = g.shellCount = 1;
    g.triangleCount = 12;
    g.bedWidthMm = g.bedDepthMm = 220;
    g.bedHeightMm = 250;
    return build;
  }

  QString add(const CadBuildResult &build, const QString &source = script) {
    if (!build.ok)
      return {};
    const int index = editor.importCadParametricModel(build.stlPath, build.name);
    return index < 0 ? QString{} : cad.registerRecord(build, source, project.undoObjectId(index), index);
  }

  double displayedVolume(int index = 0) const {
    const auto scene = editor.sceneRenderStore()->sceneSnapshot();
    if (scene) {
      for (const auto &batch : scene->batches)
        if (batch.sourceObjectIndex == index && batch.volumeIndex == 0 &&
            batch.chunk && batch.chunk->sourceMesh)
          return Slic3r::its_volume(*batch.chunk->sourceMesh);
    }
    return -1.;
  }

  void load(const QString &path) {
    QSignalSpy loaded(&project, &ProjectService::loadFinished);
    QVERIFY2(project.loadProject(path), qPrintable(project.lastError()));
    QTRY_COMPARE_WITH_TIMEOUT(loaded.size(), 1, 30000);
    QVERIFY2(loaded.first().first().toBool(), qPrintable(project.lastError()));
  }

  void verifyBox(int index, const QString &id, int width, int revision) const {
    const auto record = cad.recordForObject(index);
    QVERIFY(record);
    QCOMPARE(record->cadId, id);
    QCOMPARE(record->stableId, project.undoObjectId(index));
    QCOMPARE(cad.resolveObjectIndex(*record), index);
    QCOMPARE(record->params.value("width").toInt(), width);
    QCOMPARE(record->revision, revision);
    QCOMPARE(record->geometry.sizeMm, QVector3D(width, 12, 6));
    QCOMPARE(record->geometry.volumeMm3, double(width * 72));
    QVERIFY(qAbs(project.objectVolume(index) - width * 72.) < 0.1);
    const auto size = project.objectLocalBoundingBoxSize(index);
    QVERIFY((size - QVector3D(width, 12, 6)).length() < 0.01f);
  }

  void sliceAndCheckWidth(double width) {
    slice.setBedShape({{0., 0.}, {220., 0.}, {220., 220.}, {0., 220.}});
    slice.setMergedPresetConfig({{"filament_density", QVariantList{1.24}}});
    QSignalSpy finished(&slice, &SliceService::sliceFinished);
    QSignalSpy failed(&slice, &SliceService::sliceFailed);
    slice.startSlicePlate(0);
    QTRY_VERIFY_WITH_TIMEOUT(!slice.slicing(), 60000);
    QVERIFY2(failed.isEmpty(), qPrintable(slice.statusLabel()));
    QCOMPARE(finished.size(), 1);
    QVERIFY(slice.hasPlateResult(0));
    Slic3r::GCodeConfig config;
    config.use_relative_e_distances.value = true;
    Slic3r::GCodeReader reader;
    reader.apply_config(config);
    Slic3r::BoundingBoxf bounds;
    bool outer = false;
    int walls = 0;
    QVERIFY(reader.parse_file(slice.plateOutputPath(0).toStdString(),
        [&](Slic3r::GCodeReader &state, const Slic3r::GCodeReader::GCodeLine &line) {
          if (line.raw().rfind(";TYPE:", 0) == 0)
            outer = line.raw().rfind(";TYPE:Outer wall", 0) == 0;
          if (outer && line.extruding(state) && line.dist_XY(state) > 0.) {
            bounds.merge(Slic3r::Vec2d(line.new_X(state), line.new_Y(state)));
            ++walls;
          }
        }));
    QVERIFY(walls > 0);
    QVERIFY(qAbs(bounds.size().x() - width) < 0.8);
    QVERIFY(qAbs(bounds.size().y() - 12.) < 0.8);
  }
};

QByteArray sidecar(const QString &path) {
  mz_zip_archive zip{};
  if (!Slic3r::open_zip_reader(&zip, path.toStdString()))
    return {};
  const auto close = qScopeGuard([&] { Slic3r::close_zip_reader(&zip); });
  const int index = mz_zip_reader_locate_file(&zip, "Metadata/owzx_parametric_cad.json", nullptr, 0);
  mz_zip_archive_file_stat entry{};
  if (index < 0 || !mz_zip_reader_file_stat(&zip, index, &entry) || entry.m_uncomp_size > 4194304)
    return {};
  QByteArray bytes(qsizetype(entry.m_uncomp_size), Qt::Uninitialized);
  return mz_zip_reader_extract_to_mem(&zip, index, bytes.data(), bytes.size(), 0)
      ? bytes : QByteArray{};
}
} // namespace

class CadEditPersistenceTests final : public QObject {
  Q_OBJECT
private slots:
  void initTestCase() {
    static QTemporaryDir profile;
    QVERIFY(installIsolatedTestProfile(profile));
  }

  void packagedRunnerWinsOverCheckout() {
    using OWzx::CadSandbox::resolveRelativeCadAsset;
    QTemporaryDir tree;
    QVERIFY(tree.isValid());
    const auto app = tree.filePath("EmberSlice.app/Contents/MacOS");
    const auto rel = QStringLiteral("scripts/cad/run_threejs_sandbox.mjs");
    const auto checkout = tree.filePath(rel);
    const auto bundled = tree.filePath("EmberSlice.app/Contents/Resources/" + rel);
    QVERIFY(QDir().mkpath(app));
    for (const auto &path : {checkout, bundled}) {
      QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
      QFile f(path);
      QVERIFY(f.open(QIODevice::NewOnly | QIODevice::WriteOnly));
    }
    QCOMPARE(resolveRelativeCadAsset({}, nullptr, rel, app), bundled);
    QCOMPARE(resolveRelativeCadAsset(checkout, nullptr, rel, app), checkout);
    QVERIFY(QFile::remove(bundled));
    QCOMPARE(resolveRelativeCadAsset({}, nullptr, rel, app), checkout);
  }

  void queuedEditCannotSurviveUndoRedo() {
    Scene s;
    const auto id = s.add(s.box(20));
    QVERIFY(!id.isEmpty());
    s.editor.clearUndoStack();
    const auto p0Mesh = s.project.volumeMeshTriangleMesh(0, 0);
    const auto p0Views = s.cad.quadViewDataUris(id);
    QVERIFY(!p0Views.isEmpty());
    const auto p1 = s.box(26);
    QVERIFY(p1.ok && s.editor.applyCadParametricMeshUpdate(0, p1.stlPath, id, &s.cad, p1));
    const auto p1Mesh = s.project.volumeMeshTriangleMesh(0, 0);
    const auto p1Views = s.cad.quadViewDataUris(id);
    QVERIFY(!p1Views.isEmpty() && p1Views != p0Views);
    const auto rec = s.cad.recordByCadId(id);
    QVERIFY(rec);
    const auto target = s.cad.editGuard(*rec);
    QVERIFY(target());
    QSignalSpy completed(&s.cad, &CadParametricService::asyncBuildCompleted);
    QSignalSpy failed(&s.cad, &CadParametricService::asyncBuildFailed);
    s.cad.requestAsyncParamUpdate(id, {{"width", 35}});
    QVERIFY(s.cad.busy());
    QVERIFY(QThreadPool::globalInstance()->waitForDone(90000));
    QVERIFY(s.cad.busy());
    s.editor.undo();
    QVERIFY(!s.cad.busy());
    s.verifyBox(0, id, 20, 1);
    QCOMPARE(s.project.volumeMeshTriangleMesh(0, 0), p0Mesh);
    QCOMPARE(s.cad.quadViewDataUris(id), p0Views);
    QVERIFY(s.undo.canRedo());
    s.editor.redo();
    s.verifyBox(0, id, 26, 2);
    QCOMPARE(s.project.volumeMeshTriangleMesh(0, 0), p1Mesh);
    QCOMPARE(s.cad.quadViewDataUris(id), p1Views);
    // Same stable object, public revision and mesh as at dispatch.
    QVERIFY(!target());
    QCoreApplication::sendPostedEvents();
    QVERIFY(completed.isEmpty() && failed.isEmpty());
    s.verifyBox(0, id, 26, 2);
    QCOMPARE(s.undo.stack()->count(), 1);
    QCOMPARE(s.undo.stack()->index(), 1);
    s.editor.undo();
    s.verifyBox(0, id, 20, 1);
  }

  void undoCannotTargetReplacement() {
    Scene s;
    const auto a = s.add(s.box(20));
    const auto b = s.add(s.box(32));
    QVERIFY(!a.isEmpty() && !b.isEmpty());
    s.editor.clearUndoStack();
    const auto p1 = s.box(26);
    QVERIFY(p1.ok && s.editor.applyCadParametricMeshUpdate(0, p1.stlPath, a, &s.cad, p1));
    const auto survivor = s.project.captureObjectMeshSnapshot(1);
    QVERIFY(!survivor.isEmpty());
    QVERIFY(s.project.deleteObject(0));
    QCOMPARE(s.project.modelCount(), 1);
    s.undo.undo();
    s.verifyBox(0, b, 32, 1);
    QCOMPARE(s.project.captureObjectMeshSnapshot(0), survivor);
    const auto dead = s.cad.recordByCadId(a);
    QVERIFY(dead);
    QCOMPARE(s.cad.resolveObjectIndex(*dead), -1);
    s.undo.redo();
    QCOMPARE(s.project.captureObjectMeshSnapshot(0), survivor);
    const auto saved = QJsonDocument::fromJson(s.cad.serializeRecordsToJson()).object()["records"].toArray();
    QCOMPARE(saved.size(), 1);
    QCOMPARE(saved.first().toObject()["cadId"].toString(), b);
    QCOMPARE(saved.first().toObject()["objectIndex"].toInt(-1), 0);
  }

  void stepZeroSaveRecoveryAndSlice() {
    Scene s;
    const auto step = s.box(8);
    auto final = s.box(30);
    QVERIFY(step.ok && final.ok);
    final.buildSteps = {{0, "Base", step.stlPath}, {1, "Finish", final.stlPath}};
    const auto id = s.add(final);
    QVERIFY(!id.isEmpty());
    s.cad.selectTimelineStep(0);
    QTRY_COMPARE_WITH_TIMEOUT(s.displayedVolume(), 8. * 72., 5000);
    QCOMPARE(s.cad.activeTimelineStep(), 0);
    QVERIFY(!s.cad.timelinePlaying());
    const auto mesh = s.project.volumeMeshTriangleMesh(0, 0);
    const auto state = s.project.projectStateFingerprint();
    const auto metadata = s.cad.serializeRecordsToJson();
    const auto count = s.undo.stack()->count();
    QVERIFY(mesh && !metadata.isEmpty());
    s.verifyBox(0, id, 30, 1);

    const auto path = s.dir.filePath("saved.3mf");
    QSignalSpy saved(&s.project, &ProjectService::saveFinished);
    QVERIFY(s.project.saveProjectAsAsync(path));
    QTRY_COMPARE_WITH_TIMEOUT(saved.size(), 1, 30000);
    QVERIFY2(saved.first().first().toBool(), qPrintable(s.project.lastError()));
    QCOMPARE(sidecar(path), metadata);
    QCOMPARE(s.cad.activeTimelineStep(), 0);
    QCOMPARE(s.displayedVolume(), 8. * 72.);
    Scene reopened;
    reopened.load(path);
    if (QTest::currentTestFailed()) return;
    reopened.verifyBox(0, id, 30, 1);
    QCOMPARE(reopened.cad.serializeRecordsToJson(), metadata);
    QVERIFY(!reopened.cad.timelineVisible());

    const auto root = s.dir.filePath("drafts");
    QString draft;
    {
      AutoSaveService writer(root, 120, [&] { return s.project.modelCount() == 1; },
          [&](const QString &file) { return s.project.writeProjectSnapshotAsync(file); },
          {}, [&] { return s.project.currentProjectPath(); });
      connect(&s.project, &ProjectService::snapshotFinished, &writer, &AutoSaveService::onCaptureFinished);
      QSignalSpy captured(&s.project, &ProjectService::snapshotFinished);
      writer.requestCapture();
      QTRY_COMPARE_WITH_TIMEOUT(captured.size(), 1, 30000);
      QVERIFY2(captured.first().first().toBool(), qPrintable(s.project.lastError()));
      draft = writer.recoveryFilePath();
      QCOMPARE(sidecar(draft), metadata);
      QVERIFY(QFileInfo::exists(writer.sessionFilePath()));
      QCOMPARE(s.project.currentProjectPath(), path);
    }
    Scene recovered;
    AutoSaveService reader(root, 120, {}, {},
        [&](const QString &file, AutoSaveService::RestoreDone done) {
          if (!recovered.project.loadProjectGuarded(file, true, {}, done))
            done(false);
        });
    reader.checkPendingRecovery();
    QVERIFY(reader.hasPendingRecovery());
    QCOMPARE(reader.recoveryFilePath(), draft);
    QSignalSpy restored(&recovered.project, &ProjectService::loadFinished);
    reader.restorePendingRecovery();
    QTRY_COMPARE_WITH_TIMEOUT(restored.size(), 1, 30000);
    QVERIFY2(restored.first().first().toBool(), qPrintable(recovered.project.lastError()));
    QVERIFY(!reader.hasPendingRecovery());
    QVERIFY(recovered.project.currentProjectPath().isEmpty());
    recovered.verifyBox(0, id, 30, 1);
    QCOMPARE(recovered.cad.serializeRecordsToJson(), metadata);
    recovered.sliceAndCheckWidth(30.);
    if (QTest::currentTestFailed()) return;

    // A missing artifact can never trap the document on an intermediate step.
    QVERIFY(QFile::remove(final.stlPath));
    QCOMPARE(s.cad.activeTimelineStep(), 0);
    QCOMPARE(s.displayedVolume(), 8. * 72.);
    s.sliceAndCheckWidth(30.);
    if (QTest::currentTestFailed()) return;
    QVERIFY(!s.cad.timelineVisible());
    QCOMPARE(s.displayedVolume(), 30. * 72.);
    s.cad.startTimelineReplay(id, false);
    QTRY_COMPARE_WITH_TIMEOUT(s.displayedVolume(), 8. * 72., 5000);
    s.cad.selectTimelineStep(1);
    QCOMPARE(s.displayedVolume(), 30. * 72.);
    s.cad.selectTimelineStep(0);
    QVERIFY(QThreadPool::globalInstance()->waitForDone(30000));
    s.cad.closeTimeline(false);
    QCoreApplication::sendPostedEvents();
    QCOMPARE(s.displayedVolume(), 30. * 72.);
    QVERIFY(QFile::remove(step.stlPath));
    s.cad.startTimelineReplay(id, false);
    QTRY_VERIFY_WITH_TIMEOUT(!s.cad.timelineVisible(), 5000);
    QCOMPARE(s.displayedVolume(), 30. * 72.);
    QCOMPARE(s.project.volumeMeshTriangleMesh(0, 0), mesh);
    QCOMPARE(s.cad.serializeRecordsToJson(), metadata);
    QCOMPARE(s.project.projectStateFingerprint(), state);
    QCOMPARE(s.undo.stack()->count(), count);
    s.verifyBox(0, id, 30, 1);
  }

  void multiColorCadImportUpdateUndoAndPersistence() {
    PresetService presets;
    Scene s;
    ConfigViewModel config(&presets, &s.project);
    s.editor.setConfigViewModel(&config);

    const QString mcScript = QStringLiteral(R"JS(
const PARAMS = {
  length: 80, // min=50, max=120, step=5, unit=mm, label=长度
};
const group = new THREE.Group();
const halfL = PARAMS.length / 2;
const body = CAD.loft([
  [[-12, 0, -halfL], [12, 0, -halfL], [10, 14, -halfL], [-10, 14, -halfL]],
  [[-16, 0, 0], [16, 0, 0], [13, 18, 0], [-13, 18, 0]],
  [[-12, 0, halfL], [12, 0, halfL], [10, 12, halfL], [-10, 12, halfL]],
], { name: "Body", color: 0x1E222A });
group.add(body);

const stripe = CAD.part(
  new THREE.Mesh(new THREE.BoxGeometry(26, 4, 16)),
  "YellowTrim",
  0xF0C91C
);
stripe.position.set(0, 18, 0);
group.add(stripe);

const tail = CAD.part(
  new THREE.Mesh(new THREE.BoxGeometry(20, 4, 8)),
  "TailBar",
  0xE02439
);
tail.position.set(0, 10, -halfL - 2);
group.add(tail);

const RESULT = group;
)JS");

    const CadBuildResult build1 = s.cad.executeScript(
        mcScript, QStringLiteral("MultiColorCar"), {}, 0.005, 0.1, false,
        QStringLiteral("threejs"));
    QVERIFY2(build1.ok, qPrintable(build1.error));
    QVERIFY(build1.geometry.watertight);
    QCOMPARE(build1.colorParts.size(), 3);

    // Verify 6-angle 512px true-color views (Front 3/4, Rear 3/4, Front & Rear, Side & Top).
    const OWzx::CadQuadViewSnapshot colored = OWzx::renderColoredCadViews(
        build1.colorParts, build1.stlPath, -1, 0, 512);
    QVERIFY2(colored.available, qPrintable(colored.unavailableReason));
    QCOMPARE(colored.views.size(), 4);
    QCOMPARE(colored.views.at(0).viewName, QStringLiteral("isometric"));
    QCOMPARE(colored.views.at(1).viewName, QStringLiteral("rear_iso"));
    QCOMPARE(colored.views.at(2).viewName, QStringLiteral("front_rear"));
    QCOMPARE(colored.views.at(3).viewName, QStringLiteral("side_top"));
    QCOMPARE(colored.views.at(0).width, 512);
    QCOMPARE(colored.views.at(0).height, 512);
    QImage isoImg;
    QVERIFY(isoImg.loadFromData(colored.views.at(0).pngBytes, "PNG"));
    int yellowPixels = 0;
    for (int y = 0; y < isoImg.height(); y += 2) {
      for (int x = 0; x < isoImg.width(); x += 2) {
        const QColor c = isoImg.pixelColor(x, y);
        if (c.red() > 140 && c.green() > 110 && c.blue() < 80)
          ++yellowPixels;
      }
    }
    QVERIFY2(yellowPixels > 20, "Expected visible yellow accent pixels in colored CAD iso view");

    // Import onto empty plate: slot 0 overwritten + 2 new physical slots added,
    // ONE ModelObject with 3 volumes and 3 distinct 1-based extruder IDs.
    const int objIdx = s.editor.importCadParametricModel(
        build1.stlPath, build1.name, 0, build1.colorParts);
    QCOMPARE(objIdx, 0);
    const QString cadId = s.cad.registerRecord(
        build1, mcScript, s.project.undoObjectId(objIdx), objIdx);
    QVERIFY(!cadId.isEmpty());
    QCOMPARE(s.project.modelCount(), 1);
    QCOMPARE(s.project.objectVolumeCount(0), 3);
    QCOMPARE(config.physicalFilamentSlotCount(), 3);

    QSet<QString> slotColors;
    for (int slot = 0; slot < config.physicalFilamentSlotCount(); ++slot)
      slotColors.insert(config.filamentColourForSlot(slot).toUpper());
    QVERIFY(slotColors.contains(QStringLiteral("#1E222A")));
    QVERIFY(slotColors.contains(QStringLiteral("#F0C91C")));
    QVERIFY(slotColors.contains(QStringLiteral("#E02439")));

    QSet<int> extsBefore;
    for (int v = 0; v < 3; ++v)
      extsBefore.insert(s.project.volumeExtruderId(0, v));
    QCOMPARE(extsBefore.size(), 3);
    QVERIFY(extsBefore.contains(1) && extsBefore.contains(2) && extsBefore.contains(3));

    const float volBefore = s.project.objectVolume(0);
    QVERIFY(volBefore > 1000.0f);
    s.editor.clearUndoStack();

    // Parametric update: length 80 -> 110 preserves 3 color volumes + extruders.
    const CadBuildResult build2 = s.cad.executeScript(
        mcScript, QStringLiteral("MultiColorCar"), {{QStringLiteral("length"), 110}},
        0.005, 0.1, false, QStringLiteral("threejs"));
    QVERIFY2(build2.ok, qPrintable(build2.error));
    QCOMPARE(build2.colorParts.size(), 3);
    QVERIFY(s.editor.applyCadParametricMeshUpdate(0, build2.stlPath, cadId, &s.cad, build2));
    QCOMPARE(s.project.objectVolumeCount(0), 3);
    const float volAfter = s.project.objectVolume(0);
    QVERIFY(volAfter > volBefore + 2000.0f);
    QSet<int> extsAfter;
    for (int v = 0; v < 3; ++v)
      extsAfter.insert(s.project.volumeExtruderId(0, v));
    QCOMPARE(extsAfter, extsBefore);

    // Undo / Redo restores exact multi-volume geometry and extruders.
    s.editor.undo();
    QCOMPARE(s.project.objectVolumeCount(0), 3);
    QVERIFY(qAbs(s.project.objectVolume(0) - volBefore) < 5.0f);
    QSet<int> extsUndone;
    for (int v = 0; v < 3; ++v)
      extsUndone.insert(s.project.volumeExtruderId(0, v));
    QCOMPARE(extsUndone, extsBefore);

    s.editor.redo();
    QCOMPARE(s.project.objectVolumeCount(0), 3);
    QVERIFY(qAbs(s.project.objectVolume(0) - volAfter) < 5.0f);

    // Save + reload .3mf preserves colorParts metadata without trusting archive stlPath.
    const QString savedPath = s.dir.filePath(QStringLiteral("multicolor.3mf"));
    QVERIFY2(s.project.saveProjectAs(savedPath), qPrintable(s.project.lastError()));
    Scene reopened;
    reopened.load(savedPath);
    if (QTest::currentTestFailed()) return;
    QCOMPARE(reopened.project.modelCount(), 1);
    QCOMPARE(reopened.project.objectVolumeCount(0), 3);
    const auto rec = reopened.cad.recordByCadId(cadId);
    QVERIFY(rec.has_value());
    QCOMPARE(rec->colorParts.size(), 3);
    for (const OWzx::CadColorPart &p : rec->colorParts) {
      QVERIFY(!p.color.isEmpty());
      QVERIFY2(p.stlPath.isEmpty(), "Archive stlPath must never be trusted on reload");
    }
  }

#ifdef OWZX_CAD_TEST_CLI
  void cliRoundTripIsPassiveAndEditable() {
    QTemporaryDir files;
    QVERIFY(files.isValid());
    const auto input = files.filePath("A.3mf"), output = files.filePath("B.3mf");
    const auto stale = files.filePath("with-deleted.3mf"), filtered = files.filePath("filtered.3mf");
    const auto formatted = files.filePath("formatted.3mf"), copied = files.filePath("copied.3mf");
    const auto marker = files.filePath("unexpected-script");
    const auto dormant = QStringLiteral("open(%1, 'w').close()\n")
        .arg(QString::fromUtf8(QJsonDocument(QJsonArray{marker}).toJson(QJsonDocument::Compact)) + "[0]");
    QString a, b, removed;
    QByteArray expected, expectedFiltered, expectedFormatted;
    {
      Scene source;
      removed = source.add(source.box(11));
      a = source.add(source.box(20));
      b = source.add(source.box(32), dormant);
      QVERIFY(!removed.isEmpty() && !a.isEmpty() && !b.isEmpty());
      QVERIFY(source.project.deleteObject(0));
      source.verifyBox(0, a, 20, 1);
      source.verifyBox(1, b, 32, 1);
      expected = source.cad.serializeRecordsToJson();
      QVERIFY(!expected.isEmpty());
      QVERIFY2(source.project.saveProjectAs(input), qPrintable(source.project.lastError()));
      QCOMPARE(sidecar(input), expected);
      const auto records = QJsonDocument::fromJson(expected).object()["records"].toArray();
      QCOMPARE(records.size(), 2);
      QCOMPARE(records.at(0).toObject()["cadId"].toString(), a);
      QCOMPARE(records.at(1).toObject()["cadId"].toString(), b);
      QCOMPARE(records.at(0).toObject()["name"], records.at(1).toObject()["name"]);
      QCOMPARE(records.at(1).toObject()["script"].toString(), dormant);

      // An older producer might have kept a deleted record. Also exercise
      // opaque fields which this version of the GUI does not understand.
      auto root = QJsonDocument::fromJson(expected).object();
      root.insert("extension", QJsonObject{{"mode", "unchanged"}});
      auto extended = records.at(1).toObject();
      extended.insert("futureField", QJsonArray{3, 5, "opaque"});
      QJsonArray withExtension{records.first(), extended};
      root.insert("records", withExtension);
      expectedFiltered = QJsonDocument(root).toJson(QJsonDocument::Compact);
      expectedFormatted = QJsonDocument(root).toJson(QJsonDocument::Indented);
      source.project.setParametricCadPersistence([expectedFormatted] { return expectedFormatted; }, {});
      QVERIFY2(source.project.saveProjectAs(formatted), qPrintable(source.project.lastError()));
      QCOMPARE(sidecar(formatted), expectedFormatted);
      auto deleted = extended;
      deleted.insert("cadId", removed);
      deleted.insert("objectIndex", 2);
      withExtension.prepend(deleted);
      root.insert("records", withExtension);
      const auto staleBytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
      source.project.setParametricCadPersistence([staleBytes] { return staleBytes; }, {});
      QVERIFY2(source.project.saveProjectAs(stale), qPrintable(source.project.lastError()));
      QCOMPARE(sidecar(stale), staleBytes);
    }

    // Point both CAD interpreter overrides to a local launch detector.
    // The CLI must copy the records without probing or executing either.
    QFile probe(files.filePath("probe"));
    QVERIFY(probe.open(QIODevice::WriteOnly));
    const QByteArray bytes("#!/bin/sh\n: > \"$0.called\"\nexit 23\n");
    QCOMPARE(probe.write(bytes), bytes.size());
    probe.close();
    QVERIFY(probe.setPermissions(QFile::ReadOwner | QFile::ExeOwner));
    auto environment = QProcessEnvironment::systemEnvironment();
    for (const auto &key : {"HOME", "CFFIXED_USER_HOME", "OWZX_ISOLATED_HOME", "TMPDIR"})
      environment.insert(key, files.path());
    for (const auto &key : {"OWZX_CAD_PYTHON", "OWZX_CAD_NODE"})
      environment.insert(key, probe.fileName());
    const auto transfer = [&](const QString &from, const QString &to) {
      QProcess process;
      process.setWorkingDirectory(files.path());
      process.setProcessEnvironment(environment);
      process.start(QString::fromUtf8(OWZX_CAD_TEST_CLI), {"--load", from, "--export-3mf", to});
      QVERIFY2(process.waitForStarted(10000), qPrintable(process.errorString()));
      QVERIFY2(process.waitForFinished(60000), qPrintable(process.errorString()));
      QCOMPARE(process.exitStatus(), QProcess::NormalExit);
      QVERIFY2(process.exitCode() == 0, process.readAllStandardError().constData());
      QVERIFY(!QFileInfo::exists(probe.fileName() + ".called"));
      QVERIFY(!QFileInfo::exists(marker));
    };
    transfer(input, output);
    if (QTest::currentTestFailed()) return;
    QCOMPARE(sidecar(output), expected);
    QCOMPARE(sidecar(input), expected);
    transfer(stale, filtered);
    if (QTest::currentTestFailed()) return;
    QCOMPARE(sidecar(filtered), expectedFiltered);
    transfer(formatted, copied);
    if (QTest::currentTestFailed()) return;
    QCOMPARE(sidecar(copied), expectedFormatted);

    Scene cold;
    cold.load(output);
    if (QTest::currentTestFailed()) return;
    QCOMPARE(cold.project.modelCount(), 2);
    QCOMPARE(cold.cad.recordCount(), 2);
    QVERIFY(!cold.cad.recordByCadId(removed));
    cold.verifyBox(0, a, 20, 1);
    cold.verifyBox(1, b, 32, 1);
    QCOMPARE(cold.cad.serializeRecordsToJson(), expected);
    const auto untouched = cold.project.captureObjectMeshSnapshot(1);
    QVERIFY(!untouched.isEmpty());
    const auto p0 = cold.project.captureObjectMeshSnapshot(0);
    QSignalSpy finished(&cold.cad, &CadParametricService::asyncBuildCompleted);
    QSignalSpy failed(&cold.cad, &CadParametricService::asyncBuildFailed);
    cold.cad.requestAsyncParamUpdate(a, {{"width", 27}});
    QTRY_VERIFY_WITH_TIMEOUT(!cold.cad.busy(), 90000);
    QVERIFY2(failed.isEmpty(), qPrintable(cold.cad.lastError()));
    QCOMPARE(finished.size(), 1);
    cold.verifyBox(0, a, 27, 2);
    const auto p1 = cold.project.captureObjectMeshSnapshot(0);
    QVERIFY(!p0.isEmpty() && !p1.isEmpty() && p1 != p0);
    QCOMPARE(cold.project.captureObjectMeshSnapshot(1), untouched);
    QCOMPARE(cold.undo.stack()->count(), 1);
    cold.editor.undo();
    QCOMPARE(cold.project.captureObjectMeshSnapshot(0), p0);
    QCOMPARE(cold.cad.serializeRecordsToJson(), expected);
    cold.editor.redo();
    QCOMPARE(cold.project.captureObjectMeshSnapshot(0), p1);
    cold.verifyBox(0, a, 27, 2);
    cold.verifyBox(1, b, 32, 1);
    QCOMPARE(cold.project.captureObjectMeshSnapshot(1), untouched);
    QVERIFY(!QFileInfo::exists(marker));
  }
#endif
};

QTEST_MAIN(CadEditPersistenceTests)
#include "CadEditPersistenceTests.moc"
