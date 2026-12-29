#include <libslic3r/Format/STL.hpp>
#include <libslic3r/TriangleMesh.hpp>

#include "IsolatedTestProfile.h"
#include "core/ai/AppToolRegistry.h"
#include "core/services/ExportDestination.h"
#include "core/services/GCodePostProcessor.h"
#include "core/services/PreviewRenderPackage.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceArtifactExtractor.h"
#include "core/services/SliceService.h"
#include "core/util/ExportFile.h"
#include "core/viewmodels/EditorViewModel.h"

#include <QtTest>
#include <QtConcurrent/QtConcurrentRun>
#include <QScopeGuard>
#include <filesystem>
#include <future>

namespace
{
QByteArray bytes(const QString &path)
{
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

bool writeNew(const QString &path, const QByteArray &content)
{
  QFile file(path);
  return file.open(QIODevice::WriteOnly | QIODevice::NewOnly)
      && file.write(content) == content.size() && file.flush();
}

QStringList entries(const QDir &dir)
{
  return dir.entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name);
}

bool makeBlock(const QString &path)
{
  Slic3r::TriangleMesh block(Slic3r::its_make_cube(24., 24., 10.));
  return Slic3r::store_stl(path.toUtf8().constData(), &block, true);
}

struct Scene
{
  QTemporaryDir dir;
  const QString source = dir.filePath("input.stl");
  const QString sentinel = dir.filePath("工作 #1 %25.3mf");
  ProjectService project;
  SliceService slice{&project};
  EditorViewModel editor{&project, &slice};
  OWzx::AppToolRegistry tools{&project, &slice, nullptr, &editor};

  bool prepare()
  {
    if (!dir.isValid() || !makeBlock(source))
      return false;
    QSignalSpy loaded(&project, &ProjectService::loadFinished);
    if (!project.loadFile(source) || (loaded.isEmpty() && !loaded.wait(20000))
        || !loaded.first().first().toBool() || !project.clonePlate(0) || !project.setCurrentPlateIndex(0)
        || !project.saveProjectAs(sentinel))
      return false;
    slice.setBedShape({{0, 0}, {220, 0}, {220, 220}, {0, 220}});
    return project.modelCount() == 2 && project.isPlateReadyForSlice(0) && project.isPlateReadyForSlice(1);
  }

  bool generate(int plate, QHash<QString, QVariant> settings = {})
  {
    settings.insert("filament_density", QVariantList{1.24});
    settings.insert("layer_height", plate == 0 ? 0.2 : 0.25);
    settings.insert("initial_layer_print_height", 0.2);
    settings.insert("printable_height", 250.);
    slice.setMergedPresetConfig(settings);
    QSignalSpy finished(&slice, &SliceService::sliceFinished);
    slice.startSlicePlate(plate);
    return QTest::qWaitFor([&] { return !slice.slicing(); }, 120000)
        && finished.size() == 1 && slice.hasPlateResult(plate);
  }

  OWzx::AppToolResult exportTool(int plate, const QString &path)
  {
    return tools.execute("export_gcode", {{"plateIndex", plate}, {"path", path}, {"overwrite", true}});
  }
};
} // namespace

class SliceExportSafetyTests : public QObject
{
  Q_OBJECT
  QTemporaryDir profile;

private slots:
  void initTestCase()
  {
    QVERIFY(installIsolatedTestProfile(profile));
  }

#ifdef Q_OS_MACOS
  void exclusiveFallbackKeepsTheWinningFile()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto target = dir.filePath("result.gcode");
    const auto publish = [&](const QByteArray &data) {
      QTemporaryFile stage(dir.filePath(".staging-XXXXXX"));
      if (!stage.open() || stage.write(data) != data.size() || !stage.flush())
        return false;
      stage.close();
      const bool linked = OWzx::ExportFileDetail::publishByLink(
          QFile::encodeName(stage.fileName()), QFile::encodeName(target));
      if (linked)
        stage.setAutoRemove(false);
      return linked;
    };
    QVERIFY(publish("first"));
    QVERIFY(!publish("second"));
    QCOMPARE(bytes(target), "first");
    QCOMPARE(entries(dir.path()), QStringList{"result.gcode"});
    QVERIFY(QFile::remove(target));
    QVERIFY(QFile::link(dir.filePath("absent"), target));
    QVERIFY(!publish("third"));
    QVERIFY(QFileInfo(target).isSymLink());
    QCOMPARE(entries(dir.path()), QStringList{"result.gcode"});
  }

  void crossVolumePublicationKeepsWinnerAndIdentity()
  {
    const auto volume = qEnvironmentVariable("OWZX_TEST_CROSS_VOLUME_DIR");
    if (volume.isEmpty()) {
      qInfo("Set OWZX_TEST_CROSS_VOLUME_DIR to exercise publication on a dedicated test volume");
      return;
    }
    QTemporaryDir dir(QDir(volume).filePath("owzx-publish-XXXXXX"));
    QVERIFY(dir.isValid());
    constexpr int count = 8;
    std::array<OWzx::ExportDestination, count> targets;
    QStringList staged;
    for (int i = 0; i < count; ++i) {
      const auto leaf = i % 2 ? QStringLiteral("成品.GCODE") : QStringLiteral("成品.gcode");
      QString error;
      // Case variants alias each other on case-insensitive test volumes.
      QVERIFY2(OWzx::ExportDestination::prepare(dir.filePath(leaf), {}, false, targets[i], error),
               qPrintable(error));
      staged.append(dir.filePath(QStringLiteral(".stage-%1").arg(i)));
      QVERIFY(writeNew(staged.last(), QByteArray(2 * 1024 * 1024 + i, char('A' + i))));
    }
    std::promise<void> ready;
    const auto start = ready.get_future().share();
    std::array<OWzx::SliceFileVersion, count> versions;
    std::array<std::future<bool>, count> finished;
    auto releaseWriters = qScopeGuard([&] { ready.set_value(); });
    for (int i = 0; i < count; ++i) {
      const auto source = staged.at(i);
      finished[i] = std::async(std::launch::async, [&, source, i] {
        start.wait();
        return targets[i].publish(source, &versions[i]);
      });
    }
    ready.set_value();
    releaseWriters.dismiss();
    int winners = 0;
    const bool caseAliases = QFileInfo(dir.filePath(QStringLiteral(".STAGE-0"))).exists();
    for (int i = 0; i < count; ++i) {
      const QByteArray expected(2 * 1024 * 1024 + i, char('A' + i));
      if (finished[i].get()) {
        ++winners;
        QCOMPARE(bytes(targets[i].path), expected);
        QVERIFY(versions[i] == OWzx::ExportDestination::fileVersion(targets[i].path));
        QVERIFY(!QFileInfo::exists(staged[i]));
      } else {
        QCOMPARE(bytes(staged[i]), expected);
      }
    }
    QCOMPARE(winners, caseAliases ? 1 : 2);
    // Exercise removal on the same volume and surface any cleanup failure.
    for (const auto &leaf : entries(dir.path()))
      QVERIFY(QFile::remove(dir.filePath(leaf)));
    QVERIFY(entries(dir.path()).isEmpty());
  }
#endif

  void sourceProjectAndOtherPlateSurviveAliases()
  {
    Scene s;
    QVERIFY2(s.prepare(), qPrintable(s.project.lastError()));
    QVERIFY2(s.generate(1), qPrintable(s.slice.statusLabel()));
    QVERIFY2(s.generate(0), qPrintable(s.slice.statusLabel()));
    const auto a = s.slice.plateOutputPath(0);
    const auto b = s.slice.plateOutputPath(1);
    const auto first = bytes(a);
    const auto other = bytes(b);
    const auto archive = bytes(s.sentinel);
    const auto model = bytes(s.source);
    QVERIFY(!first.isEmpty() && !other.isEmpty() && other != first);
    QVERIFY(archive.startsWith("PK") && !model.isEmpty());
    QVERIFY(s.project.isAllSliceResultReadyForExport());

    const auto existing = s.dir.filePath("prior.gcode");
    QVERIFY(writeNew(existing, "independent"));
    const auto url = QUrl::fromLocalFile(s.sentinel).toString(QUrl::FullyEncoded);
    const auto alias = s.dir.filePath("linked.gcode");
    const auto hard = s.dir.filePath("same-file.gcode");
    const auto dangling = s.dir.filePath("dangling.gcode");
    const auto missing = s.dir.filePath("missing");
    QStringList protectedPaths{a, b, s.sentinel, url, s.source, s.dir.filePath("./input.stl")};
#ifdef Q_OS_UNIX
    QVERIFY(QFile::link(s.sentinel, alias));
    QVERIFY(QFile::link(missing, dangling));
    std::error_code error;
    std::filesystem::create_hard_link(QFileInfo(b).filesystemFilePath(), QFileInfo(hard).filesystemFilePath(), error);
    QVERIFY2(!error, error.message().c_str());
    protectedPaths << alias << hard << dangling;
#endif
    const QString folded = s.dir.filePath("INPUT.STL");
    if (QFileInfo::exists(folded))
      protectedPaths << folded;
    const auto initial = entries(s.dir.path());
    for (const auto &path : std::as_const(protectedPaths)) {
      QVERIFY2(!s.exportTool(0, path).ok, qPrintable(path));
      QVERIFY2(!s.slice.exportPlateGCodeToPath(0, path), qPrintable(path));
      QVERIFY(!s.slice.exportBusy());
    }
    QVERIFY(!s.exportTool(0, existing).ok);
    QVERIFY(!s.project.exportGcode3mfAsync(0, s.sentinel, {{0, a}}, s.slice.plateSliceInfos()));
    QVERIFY(!s.project.exportGcode3mfAsync(0, b, {{0, a}}, s.slice.plateSliceInfos()));
    QCOMPARE(entries(s.dir.path()), initial);
    QCOMPARE(bytes(existing), "independent");
    QCOMPARE(bytes(s.sentinel), archive);
    QCOMPARE(bytes(s.source), model);
    QCOMPARE(bytes(a), first);
    QCOMPARE(bytes(b), other);
    QVERIFY(!QFileInfo::exists(missing));
    QVERIFY(s.slice.hasPlateResult(1));
    QVERIFY(s.project.isAllSliceResultsValid());
    QVERIFY(s.project.isAllSliceResultReadyForExport());

    // Only an explicitly selected GUI destination may replace this file.
    QSignalSpy done(&s.slice, &SliceService::exportFinished);
    QVERIFY(s.slice.exportPlateGCodeToPath(1, existing));
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 30000);
    QCOMPARE(bytes(existing), other);
    const auto fresh = s.dir.filePath("新 #1 %25.gcode");
    QList<OWzx::AppToolResult> replies;
    s.tools.executeAsync("export_gcode", {{"plateIndex", 0},
        {"path", QUrl::fromLocalFile(fresh).toString(QUrl::FullyEncoded)}},
        [&](const OWzx::AppToolResult &r) { replies.append(r); });
    QVERIFY(replies.isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 1, 30000);
    QVERIFY2(replies.first().ok, qPrintable(replies.first().error));
    QCOMPARE(replies.first().data.value("exported"), QJsonValue(true));
    QCOMPARE(replies.first().data.value("path").toString(), fresh);
    QCOMPARE(bytes(fresh), first);
    QVERIFY(!s.slice.exportBusy());
  }

  void publicationRechecksAuthorizationAndOwnership()
  {
    Scene s;
    QVERIFY(s.prepare());
    QVERIFY(s.generate(0));
    const auto path = s.dir.filePath("contested.gcode");
    const auto busyDir = s.dir.filePath("busy");
    const auto source = bytes(s.slice.outputPath());
    QSignalSpy finished(&s.slice, &SliceService::exportFinished);
    QSignalSpy failed(&s.slice, &SliceService::exportFailed);
    // A bound client reads the predicate only on its declared notification.
    bool ready = s.editor.canExportPlateGCode(0);
    QVERIFY(ready);
    QObject observer;
    connect(&s.editor, &EditorViewModel::sliceReadinessChanged, &observer,
            [&] { ready = s.editor.canExportPlateGCode(0); });
    QList<OWzx::AppToolResult> replies;
    const auto reply = [&](const OWzx::AppToolResult &r) { replies.append(r); };
    const auto race = [&](const QByteArray &content) {
      connect(&s.slice, &SliceService::exportStarted, this, [&, content] {
        if (QFileInfo::exists(path))
          QVERIFY(QFile::remove(path));
        QVERIFY(writeNew(path, content));
      }, Qt::SingleShotConnection);
    };
    race("concurrent creator");
    s.tools.executeAsync("export_gcode", {{"path", path}}, reply);
    QVERIFY(s.slice.exportBusy());
    QVERIFY(!ready);
    QVERIFY(!s.exportTool(0, busyDir + "/another.gcode").ok);
    QVERIFY(!s.slice.exportAllPlateGCodeToDirectory(busyDir));
    QVERIFY(!QFileInfo::exists(busyDir));
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 1, 30000);
    QVERIFY(!replies.first().ok);
    QCOMPARE(failed.size(), 1);
    QCOMPARE(bytes(path), "concurrent creator");
    QVERIFY(!s.slice.exportBusy());
    QVERIFY(ready);
    const auto stable = entries(s.dir.path());

    failed.clear();
    race("unrelated replacement");
    QVERIFY(s.slice.exportGCodeToPath(path));
    QVERIFY(!ready);
    QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 30000);
    QVERIFY(ready);
    QCOMPARE(bytes(path), "unrelated replacement");
    QCOMPARE(entries(s.dir.path()), stable);

    failed.clear();
    connect(&s.slice, &SliceService::exportStarted, &s.slice, &SliceService::cancelExport, Qt::SingleShotConnection);
    QVERIFY(s.slice.exportGCodeToPath(path));
    QVERIFY(s.slice.exportCancelling() && !ready);
    QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 30000);
    QCOMPARE(s.slice.sliceState(), SliceService::State::Cancelled);
    QVERIFY(ready);
    QCOMPARE(bytes(path), "unrelated replacement");
    QCOMPARE(entries(s.dir.path()), stable);

    failed.clear();
    bool active = true;
    const auto denied = s.dir.filePath("denied.gcode");
    connect(&s.slice, &SliceService::exportStarted, this, [&] { active = false; }, Qt::SingleShotConnection);
    s.tools.executeAsync("export_gcode", {{"path", denied}}, reply, [&] { return active; });
    QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 30000);
    QCOMPARE(replies.size(), 1); // disconnected caller
    QVERIFY(finished.isEmpty());
    QVERIFY(!s.slice.exportBusy());
    QCOMPARE(entries(s.dir.path()), stable);
    QCOMPARE(bytes(s.slice.outputPath()), source);

    failed.clear();
    connect(&s.slice, &SliceService::exportStarted, &s.slice, &SliceService::clearResults, Qt::SingleShotConnection);
    s.tools.executeAsync("export_gcode", {{"path", denied}}, reply);
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 2, 30000);
    QVERIFY(!replies.last().ok);
    QCOMPARE(failed.size(), 1);
    QVERIFY(finished.isEmpty());
    QVERIFY(!s.slice.exportBusy() && !s.slice.hasPlateResult(0));
    QVERIFY(!ready);
    QCOMPARE(entries(s.dir.path()), stable);
  }

  void packedInputMustMatchThePublishedFile()
  {
    Scene s;
    QVERIFY(s.prepare());
    QVERIFY(s.generate(0));
    const auto path = s.dir.filePath("published.gcode");
    const auto archive = path + ".3mf";
    const auto metadata = s.slice.plateSliceInfos();
    QSignalSpy finished(&s.slice, &SliceService::exportFinished);
    QVERIFY(s.slice.exportNewPlateGCodeToPath(0, path));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 30000);
    QVERIFY2(s.project.exportGcode3mf(0, archive, path, metadata), qPrintable(s.project.lastError()));
    const auto original = bytes(archive);
    QVERIFY(original.startsWith("PK"));
    QVERIFY(QFile::remove(path));
    QVERIFY(writeNew(path, "substituted"));
    QVERIFY(!s.project.exportGcode3mfAsync(0, archive, {{0, path}}, metadata));
    QCOMPARE(bytes(archive), original);
    QVERIFY(!s.project.isExportingGcode3mf());
  }

  void abandonedAuthorizationDoesNotNeedTheGuiEventLoop()
  {
    for (bool destroyOwner : {false, true}) {
      auto owner = std::make_unique<ProjectService>();
      auto cancel = std::make_shared<std::atomic_bool>(false);
      auto calls = std::make_shared<std::atomic_int>(0);
      auto guard = OWzx::ExportDestination::workerGuard(owner.get(), [calls] {
        ++*calls;
        return true;
      }, cancel);
      auto waiting = std::make_shared<QSemaphore>();
      auto exited = std::make_shared<QSemaphore>();
      auto result = QtConcurrent::run([guard, waiting, exited] {
        waiting->release();
        const bool allowed = guard();
        exited->release();
        return allowed;
      });
      // No event processing here. A writer waiting to ask the GUI must
      // also be able to exit while that GUI is synchronously joining it.
      QVERIFY(waiting->tryAcquire(1, 5000));
      QVERIFY(!exited->tryAcquire(1, 50));
      if (destroyOwner)
        owner.reset();
      else
        cancel->store(true);
      QVERIFY(exited->tryAcquire(1, 5000));
      QVERIFY(!result.result());
      QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
      QCOMPARE(calls->load(), 0);
    }
  }

  void destroyingEditorDuringAuthorizationCancelsMeshPublication()
  {
    Scene s;
    QVERIFY(s.prepare());
    auto owner = std::make_unique<EditorViewModel>(&s.project, &s.slice);
    const auto initial = entries(s.dir.path());
    bool delivered = false;
    QVERIFY(owner->exportNewMeshes(s.dir.filePath("abandoned.stl"), "stl", false, false, [&] {
      owner.reset();
      return true; // A late approval cannot resurrect the owner.
    }, [&](bool, const QStringList &) { delivered = true; }));
    QTRY_VERIFY_WITH_TIMEOUT(!owner, 30000);
    QTRY_COMPARE_WITH_TIMEOUT(entries(s.dir.path()), initial, 10000);
    QVERIFY(!delivered);
  }

  void meshStartObserverCanDestroyEditor_data()
  {
    QTest::addColumn<bool>("onBusy");
    QTest::newRow("busyStateChanged") << true;
    QTest::newRow("stateChanged") << false;
  }

  void meshStartObserverCanDestroyEditor()
  {
    QFETCH(bool, onBusy);
    Scene s;
    QVERIFY(s.prepare());
    const auto initial = entries(s.dir.path());
    auto owner = std::make_unique<EditorViewModel>(&s.project, &s.slice);
    const auto signal = onBusy ? &EditorViewModel::busyStateChanged : &EditorViewModel::stateChanged;
    connect(owner.get(), signal, this, [&] {
      if (owner && owner->exporting())
        owner.reset();
    }, Qt::DirectConnection);
    bool authorized = false, delivered = false;
    QVERIFY(owner->exportNewMeshes(s.dir.filePath("retired.stl"), "stl", false, false, [&] {
      authorized = true;
      return true;
    }, [&](bool, const QStringList &) { delivered = true; }));
    QVERIFY(!owner);
    QTRY_COMPARE_WITH_TIMEOUT(QThreadPool::globalInstance()->activeThreadCount(), 0, 10000);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QVERIFY(!authorized && !delivered);
    QCOMPARE(entries(s.dir.path()), initial);
  }

  void meshCompletionMayCloseEditor()
  {
    Scene s;
    QVERIFY(s.prepare());
    auto owner = std::make_unique<EditorViewModel>(&s.project, &s.slice);
    const auto path = s.dir.filePath("completed.stl");
    QList<bool> busy;
    bool delivered = false, successful = false;
    QString finishedPath;
    connect(owner.get(), &EditorViewModel::busyStateChanged, this, [&] {
      busy.append(owner->exporting());
    }, Qt::DirectConnection);
    connect(owner.get(), &EditorViewModel::modelExportFinished, this,
            [&](bool ok, const QString &file, const QString &error) {
      successful = ok && error.isEmpty() && !owner->exporting();
      finishedPath = file;
      owner.reset();
    }, Qt::DirectConnection);
    QVERIFY(owner->exportNewMeshes(path, "stl", false, false, {},
        [&](bool, const QStringList &) { delivered = true; }));
    QCOMPARE(busy, QList<bool>{true});
    QTRY_VERIFY_WITH_TIMEOUT(!owner, 30000);
    QCOMPARE(busy, (QList<bool>{true, false}));
    QVERIFY(successful && !delivered);
    QCOMPARE(finishedPath, path);
    Slic3r::TriangleMesh imported;
    QVERIFY(imported.ReadSTLFile(path.toUtf8().constData()));
    QCOMPARE(imported.its.indices.size(), size_t(24));
  }

  void sliceDestructorCanJoinDuringAuthorization()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto source = dir.filePath("input.gcode");
    QVERIFY(writeNew(source, "G90\nM83\nG1 X1 Y1 Z0.2 F600\n;TYPE:Outer wall\nG1 X20 E1\n"));
    ProjectService project;
    auto owner = std::make_unique<SliceService>(&project);
    QVERIFY(owner->loadGCodeFromPrevious(source));
    QTRY_VERIFY_WITH_TIMEOUT(!owner->slicing(), 30000);
    QVERIFY2(owner->hasPlateResult(0), qPrintable(owner->statusLabel()));
    bool delivered = false;
    QVERIFY(owner->exportNewPlateGCodeToPath(0, dir.filePath("abandoned.gcode"), [&] {
      owner.reset(); // Destructor cancels and waits for this very worker.
      return true;
    }, [&](bool, const QString &) { delivered = true; }));
    QTRY_VERIFY_WITH_TIMEOUT(!owner, 30000);
    QCOMPARE(entries(dir.path()), QStringList{"input.gcode"});
    QVERIFY(!delivered);
  }

#ifdef Q_OS_UNIX
  void postProcessorCannotTransferAnOverwriteApproval()
  {
    Scene s;
    QVERIFY(s.prepare());
    const auto script = s.dir.filePath("rename.sh");
    const auto name = s.dir.filePath("next-name");
    QVERIFY(writeNew(script, "cat \"${0%/*}/next-name\" > \"$1.output_name\"\n"));
    const auto command = QStringLiteral("/bin/sh '%1'").arg(QString(script).replace("'", "'\\''"));
    QVERIFY(s.generate(0, {{"post_process", QStringList{command}}}));
    const auto original = bytes(s.slice.outputPath());
    const auto project = bytes(s.sentinel);
    const auto pick = s.dir.filePath("approved.gcode");
    QVERIFY(writeNew(pick, "user output"));
    QVERIFY(writeNew(name, s.sentinel.toUtf8()));
    const auto initial = entries(s.dir.path());
    QSignalSpy failed(&s.slice, &SliceService::exportFailed);
    QVERIFY(s.slice.exportGCodeToPath(pick));
    QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 30000);
    QCOMPARE(bytes(s.sentinel), project);
    QCOMPARE(bytes(pick), "user output");
    QCOMPARE(entries(s.dir.path()), initial);

    QVERIFY(QFile::remove(name));
    QVERIFY(writeNew(name, "renamed.gcode"));
    QList<OWzx::AppToolResult> replies;
    const auto requested = s.dir.filePath("requested.gcode");
    const auto renamed = s.dir.filePath("renamed.gcode");
    s.tools.executeAsync("export_gcode", {{"path", requested}},
                         [&](const auto &reply) { replies.append(reply); });
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 1, 30000);
    QVERIFY2(replies.first().ok, qPrintable(replies.first().error));
    QCOMPARE(replies.first().data.value("path").toString(), renamed);
    QVERIFY(!QFileInfo::exists(requested));
    QCOMPARE(bytes(renamed), original);
    QCOMPARE(bytes(s.slice.outputPath()), original);
    QCOMPARE(entries(s.dir.path()).size(), initial.size() + 1);
  }
#endif

  void batchApprovalAppliesToTheObservedFilesOnly()
  {
    Scene s;
    QVERIFY(s.prepare());
    QVERIFY(s.generate(0));
    QVERIFY(s.generate(1));
    const auto a = s.dir.filePath("job_plate1.gcode");
    const auto b = s.dir.filePath("job_plate2.gcode");
    QVERIFY(writeNew(a, "previous"));
    QSignalSpy request(&s.slice, &SliceService::batchGcodeOverwriteRequested);
    QSignalSpy finished(&s.slice, &SliceService::exportFinished);
    QList<bool> busy;
    QObject observer;
    connect(&s.slice, &SliceService::exportingChanged, &observer,
            [&] { busy.append(s.slice.exportBusy()); });
    QVERIFY(!s.slice.exportAllPlateGCodeToDirectory(s.dir.path(), "job"));
    QCOMPARE(request.size(), 1);
    const auto approved = request.first().last().toStringList();
    QCOMPARE(approved, QStringList{a});
    QVERIFY(QFile::remove(a));
    QVERIFY(writeNew(a, "different file"));
    QVERIFY(!s.slice.exportAllPlateGCodeToDirectory(s.dir.path(), "job", approved));
    QCOMPARE(request.size(), 2);
    QCOMPARE(bytes(a), "different file");
    QVERIFY(!QFileInfo::exists(b));
    QVERIFY(busy.isEmpty());
    QVERIFY(s.slice.exportAllPlateGCodeToDirectory(s.dir.path(), "job", approved));
    const auto stage = s.slice.statusLabel();
    for (int plate : {0, 1}) {
      QVERIFY(s.slice.activatePlateResult(plate));
      QCOMPARE(s.slice.sliceState(), SliceService::State::Exporting);
      QCOMPARE(s.slice.statusLabel(), stage);
      QCOMPARE(s.slice.progress(), 0);
    }
    QCOMPARE(busy, QList<bool>{true});
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 2, 30000);
    QCOMPARE(busy, (QList<bool>{true, false}));
    QCOMPARE(bytes(a), bytes(s.slice.plateOutputPath(0)));
    QCOMPARE(bytes(b), bytes(s.slice.plateOutputPath(1)));
    QVERIFY(!s.slice.exportBusy());
  }

  void diagnosticOnly_data()
  {
    QTest::addColumn<QString>("fault");
    QTest::addColumn<bool>("preview");
    QTest::newRow("overweight-preview") << QString("mass") << true;
    QTest::newRow("overweight-no-preview") << QString("mass") << false;
    QTest::newRow("outside-engine-bounds") << QString("outside") << true;
    QTest::newRow("outside-within-engine-tolerance") << QString("edge") << false;
    QTest::newRow("incompatible-first-layer") << QString("filament") << true;
  }

  void diagnosticOnly()
  {
    QFETCH(QString, fault);
    QFETCH(bool, preview);
    Scene s;
    QVERIFY(s.prepare());
    QVERIFY2(s.generate(1), qPrintable(s.slice.statusLabel()));
    const auto good = s.slice.plateOutputPath(1);
    s.slice.setBuildPreviewPackageEnabled(preview);
    QHash<QString, QVariant> settings;
    if (fault == "mass")
      settings.insert("machine_max_printed_mass", 1.);
    else if (fault == "filament") {
      settings.insert("curr_bed_type", "High Temp Plate");
      settings.insert("hot_plate_temp_initial_layer", QVariantList{0});
    } else {
      // The engine accepts a 2 mm XY tolerance. A one-mm overshoot
      // exercises the stricter preview containment check without packing.
      const int x = fault == "edge" ? 221 : 230;
      settings.insert("machine_start_gcode", QStringLiteral(
          "G90\nM83\nG1 X200 Y20 Z0.2 F1200\n;TYPE:Outer wall\n;HEIGHT:0.2\n;WIDTH:0.4\n"
          "G1 X%1 Y20 E1 F600\n;TYPE:Custom\nG92 E0\n").arg(x));
    }
    QVERIFY2(s.generate(0, settings), qPrintable(s.slice.statusLabel()));
    const auto bad = s.slice.plateOutputPath(0);
    const auto info = s.slice.plateSliceInfos().value(0);
    QVERIFY(info.valid);
    if (fault == "mass") {
      QVERIFY(info.weightGrams > 1.);
      QVERIFY(info.gcodeCheckErrorCode & (1 << 11));
      QVERIFY(s.slice.exportBlockReason(0).contains("machine_max_printed_mass"));
    } else if (fault == "filament") {
      QVERIFY(info.filamentConflict);
    } else {
      QVERIFY(info.toolpathOutside);
      QCOMPARE(bool(info.gcodeCheckErrorCode & 0xf), fault == "outside");
    }
    QVERIFY(s.slice.hasPlateResult(0));
    QVERIFY(s.project.isAllSliceResultsValid());
    QVERIFY(!s.project.isAllSliceResultsReadyForPrint());
    QVERIFY(!s.project.isAllSliceResultReadyForExport());
    QVERIFY(s.editor.canPreview());
    QVERIFY(!s.editor.canExportGCode());
    QVERIFY(!s.editor.canExportPlateGCode(0));
    QVERIFY(s.editor.canExportPlateGCode(1));
    const auto cached = s.slice.cachedPreviewPackage(bad);
    if (preview)
      QVERIFY(cached.package && !cached.package->segments.empty());
    else
      QVERIFY(!cached.package);
    const auto initial = entries(s.dir.path());
    const auto file = s.dir.filePath("forbidden.gcode");
    const auto archive = file + ".3mf";
    const QMap<int, QString> both{{0, bad}, {1, good}};
    QVERIFY(!s.slice.exportGCodeToPath(file));
    QVERIFY(!s.slice.exportPlateGCodeToPath(0, file));
    QVERIFY(!s.exportTool(0, file).ok);
    QVERIFY(!s.slice.exportAllPlateGCodeToDirectory(s.dir.path(), "rejected"));
    QVERIFY(!s.project.exportGcode3mf(0, archive, bad));
    QVERIFY(!s.project.exportGcode3mfAsync(0, archive, both, s.slice.plateSliceInfos()));
    QVERIFY(!s.project.exportGcode3mfAsync(-2, archive, both));
    QVERIFY(!s.project.exportGcode3mfAsync(-2, archive, {{1, good}}));
    QVERIFY(!s.project.isExportingGcode3mf());
    QCOMPARE(entries(s.dir.path()), initial);
    QSignalSpy finished(&s.slice, &SliceService::exportFinished);
    QVERIFY(s.slice.exportPlateGCodeToPath(1, s.dir.filePath("good.gcode")));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 30000);
    QCOMPARE(bytes(s.dir.filePath("good.gcode")), bytes(good));

    // Reopening the same generated bytes through an alias must not
    // reconstruct a printable result from incomplete parser statistics.
#ifdef Q_OS_UNIX
    const auto link = s.dir.filePath("reused.gcode");
    QVERIFY(QFile::link(bad, link));
    QVERIFY(s.slice.loadGCodeFromPrevious(link));
    QTRY_VERIFY_WITH_TIMEOUT(!s.slice.slicing(), 30000);
    QVERIFY(s.slice.hasPlateResult(0));
    QVERIFY(!s.slice.exportGCodeToPath(file));
    QVERIFY(!QFileInfo::exists(file));
#endif
  }

  void warningStillAllowsExport()
  {
    Scene s;
    QVERIFY(s.prepare());
    QSignalSpy warnings(&s.slice, &SliceService::validateWarning);
    QVERIFY2(s.generate(0, {{"default_jerk", QVariantList{1.0}},
                            {"machine_max_junction_deviation", QVariantList{0.0}}}), qPrintable(s.slice.statusLabel()));
    QVERIFY(!warnings.isEmpty());
    QVERIFY(s.editor.canPreview());
    QVERIFY(s.editor.canExportGCode());
    const auto source = s.slice.outputPath();
    const auto archive = s.dir.filePath("warning.gcode.3mf");
    QSignalSpy packed(&s.project, &ProjectService::gcode3mfExportFinished);
    QVERIFY(s.project.exportGcode3mfAsync(0, archive, {{0, source}}, s.slice.plateSliceInfos()));
    QTRY_COMPARE_WITH_TIMEOUT(packed.size(), 1, 30000);
    QVERIFY2(packed.first().first().toBool(), qPrintable(packed.first().last().toString()));
    QVERIFY(bytes(archive).startsWith("PK"));
    QSignalSpy finished(&s.slice, &SliceService::exportFinished);
    const auto path = s.dir.filePath("warning.gcode");
    QVERIFY(s.slice.exportGCodeToPath(path));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 30000);
    QCOMPARE(bytes(path), bytes(source));
  }

  void archivePublicationIsAtomicOnCancelAndRace()
  {
    Scene s;
    QVERIFY(s.prepare());
    QVERIFY(s.generate(0));
    const auto target = s.dir.filePath("sliced.gcode.3mf");
    const QMap<int, QString> paths{{0, s.slice.outputPath()}};
    QSignalSpy done(&s.project, &ProjectService::gcode3mfExportFinished);
    connect(&s.project, &ProjectService::gcode3mfExportingChanged, this, [&] {
      QVERIFY(writeNew(target, "concurrent archive"));
    }, Qt::SingleShotConnection);
    QVERIFY(s.project.exportGcode3mfAsync(0, target, paths, s.slice.plateSliceInfos()));
    QVERIFY(!s.slice.exportGCodeToPath(s.dir.filePath("busy.gcode")));
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 30000);
    QVERIFY(!done.first().first().toBool());
    QCOMPARE(bytes(target), "concurrent archive");
    const auto initial = entries(s.dir.path());
    connect(&s.project, &ProjectService::gcode3mfExportingChanged,
            &s.project, &ProjectService::cancelGcode3mfExport, Qt::SingleShotConnection);
    QVERIFY(s.project.exportGcode3mfAsync(0, target, paths));
    QTRY_COMPARE_WITH_TIMEOUT(done.size(), 2, 30000);
    QVERIFY(!done.last().first().toBool());
    QCOMPARE(bytes(target), "concurrent archive");
    QCOMPARE(entries(s.dir.path()), initial);
    QVERIFY(!s.project.isExportingGcode3mf());
  }

  void mergedAndSelectedMeshWrites()
  {
    Scene s;
    QVERIFY(s.prepare());
    QVERIFY(s.generate(1));
    const auto source = bytes(s.source);
    const auto sentinel = bytes(s.sentinel);
    int calls = 0;
    QStringList published;
    bool success = false;
    const auto done = [&](bool ok, const QStringList &paths) {
      ++calls;
      success = ok;
      published = paths;
    };
    const auto output = s.dir.filePath("merged.stl");
    for (const auto &path : {s.source, s.sentinel, s.slice.plateOutputPath(1)}) {
      QVERIFY(!s.editor.exportNewMeshes(path, "stl", false, false, {}, done));
      QVERIFY(!s.editor.exportModel(path, "stl"));
    }
    QCOMPARE(calls, 0);
    QCOMPARE(bytes(s.source), source);
    QCOMPARE(bytes(s.sentinel), sentinel);
    const auto initial = entries(s.dir.path());
    QVERIFY(s.editor.exportNewMeshes(output, "stl", false, false, [] { return false; }, done));
    QTRY_COMPARE_WITH_TIMEOUT(calls, 1, 30000);
    QVERIFY(!success && published.isEmpty());
    QCOMPARE(entries(s.dir.path()), initial);

    QVERIFY(s.editor.exportNewMeshes(output, "stl", false, false, {}, done));
    QVERIFY(!s.editor.exportNewMeshes(output, "stl", false, false, {}, done));
    QTRY_COMPARE_WITH_TIMEOUT(calls, 2, 30000);
    QVERIFY(success);
    QCOMPARE(published, QStringList{output});
    const auto merged = bytes(output);
    QVERIFY(!s.editor.exportNewMeshes(output, "stl", false, false, {}, done));
    s.editor.selectAllOnPlate(0);
    const auto selected = s.dir.filePath("selected.stl");
    QVERIFY(s.editor.exportNewMeshes(selected, "stl", true, false, {}, done));
    QTRY_COMPARE_WITH_TIMEOUT(calls, 3, 30000);
    QVERIFY(success);
    QCOMPARE(published, QStringList{selected});
    QVERIFY(bytes(selected).size() > 84);
    QCOMPARE(merged.size() - 84, 2 * (bytes(selected).size() - 84));
    QVERIFY(QFile::remove(output));
    QVERIFY(writeNew(output, "previous"));
    QSignalSpy finished(&s.editor, &EditorViewModel::modelExportFinished);
    QVERIFY(s.editor.exportModel(output, "stl"));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 30000);
    QVERIFY(finished.first().first().toBool());
    QCOMPARE(bytes(output), merged);
  }

  void separateMeshesReportOnlyPublishedNames()
  {
    Scene s;
    QVERIFY(s.prepare());
    const QDir output(s.dir.filePath("meshes"));
    QVERIFY(output.mkpath("."));
    QVERIFY(s.project.renameObject(0, "../same.STL.stl"));
    QVERIFY(s.project.renameObject(1, "../same.stl"));
    int calls = 0;
    bool success = false;
    QStringList published;
    const auto done = [&](bool ok, const QStringList &paths) {
      ++calls;
      success = ok;
      published = paths;
    };
    QVERIFY(s.editor.exportNewMeshes(output.path(), "stl", false, true, {}, done));
    QTRY_COMPARE_WITH_TIMEOUT(calls, 1, 30000);
    QVERIFY(success);
    QCOMPARE(published.size(), 2);
    QVERIFY(published.first() != published.last());
    for (const auto &path : std::as_const(published)) {
      QCOMPARE(QFileInfo(path).absolutePath(), output.absolutePath());
      QVERIFY(bytes(path).size() > 84);
    }
    QVERIFY(!QFileInfo::exists(s.dir.filePath("same.stl")));
    QCOMPARE(entries(output).size(), 2);

    QVERIFY(s.project.renameObject(0, "part"));
    QVERIFY(s.project.renameObject(1, "part.stl"));
    const auto first = output.filePath("part.stl");
    const auto second = output.filePath("part(1).stl");
    const auto claimed = output.filePath("part(2).stl");
#ifdef Q_OS_UNIX
    QVERIFY(QFile::link(s.dir.filePath("absent"), first));
#else
    QVERIFY(writeNew(first, "occupied"));
#endif
    int checks = 0;
    bool onGuiThread = true;
    bool created = false;
    const auto allow = [&] {
      onGuiThread &= QThread::currentThread() == thread();
      if (++checks == 2)
        created = writeNew(claimed, "concurrent");
      return true;
    };
    QVERIFY(s.editor.exportNewMeshes(output.path(), "stl", false, true, allow, done));
    QTRY_COMPARE_WITH_TIMEOUT(calls, 2, 30000);
    QVERIFY(onGuiThread && created);
    QCOMPARE(checks, 2);
    QVERIFY(!success);
    QCOMPARE(published, QStringList{second});
    QCOMPARE(bytes(claimed), "concurrent");
    QVERIFY(bytes(second).size() > 84);
#ifdef Q_OS_UNIX
    QVERIFY(QFileInfo(first).isSymLink());
    QVERIFY(!QFileInfo::exists(s.dir.filePath("absent")));
#endif
    QCOMPARE(entries(output).size(), 5);
    QVERIFY(!s.editor.exporting());
  }

#ifdef OWZX_TEST_CLI
  void cliWithoutPreviewHonorsQualityBeforeWriting()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto source = dir.filePath("block.stl");
    QVERIFY(makeBlock(source));
    const QDir out(dir.filePath("out"));
    const QDir pack(dir.filePath("pack"));
    QVERIFY(out.mkpath(".") && pack.mkpath("."));
    const auto old = pack.filePath("block_plate1.gcode.3mf");
    QVERIFY(writeNew(old, "existing archive"));
    const auto run = [&](int limit) {
      QProcess cli;
      cli.setWorkingDirectory(dir.path());
      cli.start(QCoreApplication::applicationDirPath() + "/owzx-cli",
                {"--load", source, "--slice", "--machine_max_printed_mass", QString::number(limit),
                 "--filament_density", "1.24", "--output-dir", out.path(), "--export-gcode3mf", pack.path()});
      QVERIFY(cli.waitForStarted());
      QVERIFY(cli.waitForFinished(120000));
      QCOMPARE(cli.exitStatus(), QProcess::NormalExit);
      const auto errors = cli.readAllStandardError();
      if (limit) {
        QVERIFY(cli.exitCode() != 0);
        QVERIFY2(errors.contains("machine_max_printed_mass"), errors.constData());
        QVERIFY(entries(out).isEmpty());
        QCOMPARE(entries(pack).size(), 1);
      } else {
        QVERIFY2(cli.exitCode() == 0, errors.constData());
        QCOMPARE(entries(out).size(), 1);
        QVERIFY(bytes(out.filePath(entries(out).first())).contains("G1 "));
        QCOMPARE(entries(pack).size(), 2);
        QVERIFY(bytes(pack.filePath("block_plate1(1).gcode.3mf")).startsWith("PK"));
      }
      QCOMPARE(bytes(old), "existing archive");
    };
    run(1);
    run(0);
  }
#endif

  void postProcessorDrainsLargeOutputAndDetectsCrash()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString gcode = dir.filePath(QStringLiteral("sample.gcode"));
    QVERIFY(writeNew(gcode, QByteArrayLiteral("G1 X0 Y0\n")));

#ifdef Q_OS_WIN
    const QString noisyScript = dir.filePath(QStringLiteral("noisy.cmd"));
    QVERIFY(writeNew(noisyScript,
                     QByteArrayLiteral("@echo off\r\n"
                                       "powershell -NoProfile -Command \""
                                       "$s = 'A' * 1024; "
                                       "for ($i = 0; $i -lt 160; $i++) { "
                                       "[Console]::Out.WriteLine($s); "
                                       "[Console]::Error.WriteLine($s) }\"\r\n")));
    const QString noisyCmd = QStringLiteral("\"%1\"").arg(QDir::toNativeSeparators(noisyScript));
    const QString crashCmd = QStringLiteral(
        "powershell -NoProfile -Command \"[Environment]::FailFast('test crash')\"");
#else
    const QString noisyScript = dir.filePath(QStringLiteral("noisy.sh"));
    QVERIFY(writeNew(noisyScript,
                     QByteArrayLiteral("head -c 163840 /dev/zero | tr '\\0' 'A'\n"
                                       "head -c 163840 /dev/zero | tr '\\0' 'B' >&2\n"
                                       "exit 0\n")));
    const QString noisyCmd = QStringLiteral("/bin/sh '%1'").arg(
        QString(noisyScript).replace(QLatin1Char('\''), QStringLiteral("'\\''")));
    const QString crashCmd = QStringLiteral("kill -9 $$ #");
#endif

    // Verify large stdout/stderr (>128 KiB each) drains without pipe deadlock
    // even when cancel is null.
    const OWzx::GCodePostProcessOutcome noisyOutcome =
        OWzx::GCodePostProcessor::runScripts({noisyCmd}, gcode, {}, QStringLiteral("File"),
                                             gcode, nullptr);
    QVERIFY2(noisyOutcome.ok, qPrintable(noisyOutcome.error));
    QVERIFY(noisyOutcome.ranScripts);

    // Verify a crashing script (CrashExit) is never treated as success.
    const OWzx::GCodePostProcessOutcome crashOutcome =
        OWzx::GCodePostProcessor::runScripts({crashCmd}, gcode, {}, QStringLiteral("File"),
                                             gcode, nullptr);
    QVERIFY(!crashOutcome.ok);
    QVERIFY(crashOutcome.ranScripts);
    QVERIFY(!crashOutcome.error.isEmpty());
  }
};

QTEST_MAIN(SliceExportSafetyTests)
#include "SliceExportSafetyTests.moc"
