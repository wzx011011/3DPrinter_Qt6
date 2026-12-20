// REV-01. Synthetic documents through the production editor, archive worker,
// project router and async tool registry. QmlInteractiveUiTests separately
// drives the shell's modal decisions and keyboard shortcuts.
#include <QtTest>
#include <QCryptographicHash>
#include <QFile>
#include <QTemporaryDir>
#include <QScopeGuard>
#include <QSemaphore>
#include <QThreadPool>
#include <atomic>
#include <memory>

#include "IsolatedTestProfile.h"
#include "core/ai/AppToolRegistry.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceArtifactExtractor.h"
#include "core/services/SliceService.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/ProjectViewModel.h"
#include "qml_gui/BackendContext.h"

namespace {
QByteArray digest(const QString &path)
{
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly))
    return {};
  return QCryptographicHash::hash(f.readAll(), QCryptographicHash::Sha256);
}

bool writeSentinel(const QString &path)
{
  QFile f(path);
  return f.open(QIODevice::NewOnly | QIODevice::WriteOnly) && f.write("sentinel") == 8;
}

bool prepareSlicedPlate(ProjectService &project, const QString &path)
{
  const QByteArray bytes("G90\nM83\nG1 X10 Y10 Z0.2 F1200\nG1 X20 Y10 E0.4 F600\n");
  QFile gcode(path);
  if (!gcode.open(QIODevice::NewOnly | QIODevice::WriteOnly)
      || gcode.write(bytes) != bytes.size() || !gcode.flush())
    return false;
  gcode.close();
  if (project.addPrimitiveToPlate(0) < 0)
    return false;
  project.setPlateSliceResultValid(0, true);
  return project.isAllSliceResultReadyForExport();
}

struct Session {
  QTemporaryDir dir;
  const QString a = dir.filePath("A cube.3mf");
  const QString b = dir.filePath("B 圆柱 #1.3mf");
  BackendContext backend;
  ProjectService *project = backend.findChild<ProjectService *>();
  EditorViewModel *editor = qobject_cast<EditorViewModel *>(backend.editorViewModel());
  ProjectViewModel *vm = qobject_cast<ProjectViewModel *>(backend.projectViewModel());
  OWzx::AppToolRegistry registry{project, qobject_cast<SliceService *>(backend.sliceService()),
      qobject_cast<ConfigViewModel *>(backend.configViewModel()), editor, &backend,
      nullptr, nullptr, nullptr, vm};
  QList<OWzx::AppToolResult> replies;
  QSignalSpy saves{&backend, &BackendContext::projectSaveFinished};
  QSignalSpy loads{project, &ProjectService::loadFinished};
  int cube = 0;
  int cylinder = 0;
  QByteArray originalA;
  QByteArray originalB;
  QString id;
  bool replace = false;

  bool prepare()
  {
    if (!dir.isValid() || !editor || !vm || !project)
      return false;
    ProjectService second;
    if (second.addPrimitiveToPlate(2) < 0 || !second.renamePlate(0, "B")
        || !second.saveProjectAs(b))
      return false;
    cylinder = second.objectTriangleCount(0);
    if (!editor->addPrimitiveToPlate(0, {}, true) || !project->renamePlate(0, "A")
        || !backend.topbarSaveProjectAs(a) || !saves.wait(30000) || !saves.takeFirst().first().toBool())
      return false;
    cube = project->objectTriangleCount(0);
    originalA = digest(a);
    originalB = digest(b);
    return cube > 0 && cylinder > cube && !originalA.isEmpty() && !originalB.isEmpty()
        && originalA != originalB && vm->hasWritableProjectPath() && !vm->isDirty() && editor->canUndo();
  }

  // Claim the request as the shell does. The test explicitly resolves it.
  void present()
  {
    QObject::connect(&backend, &BackendContext::projectToolRequested, &backend,
                     [this](const QString &token, const QString &, const QString &, bool overwrites) {
      if (backend.claimProjectTool(token, &backend)) {
        id = token;
        replace = overwrites;
      }
    });
  }
  void invoke(const QString &name, const QString &path = {}, OWzx::ToolCallGuard guard = {})
  {
    QJsonObject args;
    if (!path.isNull())
      args.insert("path", path);
    registry.executeAsync(name, args, [this](OWzx::AppToolResult r) { replies.append(r); },
                          std::move(guard));
  }
  void answer(bool allow) { backend.resolveProjectTool(id, allow); }
  bool bothIntact() const { return digest(a) == originalA && digest(b) == originalB; }
};
}

class ProjectIdentityTests final : public QObject {
  Q_OBJECT
private slots:
  void initTestCase()
  {
    static QTemporaryDir settings;
    QVERIFY(installIsolatedTestProfile(settings));
  }

  void queuedArchiveJobsReleaseTheirOwners()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto source = dir.filePath("source.3mf");
    const auto target = dir.filePath("copy.3mf");
    const auto copy = dir.filePath("project.3mf");
    const auto gcode = dir.filePath("input.gcode");
    const auto packed = dir.filePath("plate.gcode.3mf");
    auto writer = std::make_unique<ProjectService>();
    auto reader = std::make_unique<ProjectService>();
    auto copier = std::make_unique<ProjectService>();
    auto packer = std::make_unique<ProjectService>();
    QVERIFY(copier->addPrimitiveToPlate(0) >= 0);
    QVERIFY(prepareSlicedPlate(*packer, gcode));
    const auto input = digest(gcode);
    QVERIFY(!input.isEmpty());
    QSignalSpy copies(copier.get(), &ProjectService::project3mfExportFinished);
    QSignalSpy packs(packer.get(), &ProjectService::gcode3mfExportFinished);
    QVERIFY(writer->addPrimitiveToPlate(2) >= 0);
    QVERIFY(writer->saveProjectAs(source));
    const auto original = digest(source);
    QVERIFY(!original.isEmpty());

    // No job can have started when its service is destroyed. A bounded
    // gate makes a destructor that joins the queue fail instead of hanging.
    auto *pool = QThreadPool::globalInstance();
    const int previous = pool->maxThreadCount();
    const auto entered = std::make_shared<QSemaphore>();
    const auto resume = std::make_shared<QSemaphore>();
    const auto expired = std::make_shared<std::atomic_bool>(false);
    const auto restore = qScopeGuard([&] {
      resume->release();
      pool->setMaxThreadCount(previous);
    });
    pool->setMaxThreadCount(1);
    pool->start([entered, resume, expired] {
      entered->release();
      if (!resume->tryAcquire(1, 15000))
        expired->store(true);
    });
    QTRY_VERIFY_WITH_TIMEOUT(entered->available(), 5000);

    // A worker retaining the completion can also keep UI state alive or
    // destroy a UI-bound closure on the wrong thread.
    const auto calls = std::make_shared<std::atomic_int>(0);
    auto token = std::make_shared<int>(0);
    const std::weak_ptr<int> weak = token;
    QVERIFY(reader->loadProjectGuarded(source, false, [calls, token] {
      ++*calls;
      return true;
    }, [calls, token](bool) { ++*calls; }));
    QVERIFY(writer->exportNew3mfAsync(target, [] { return true; },
                                     [calls, token](bool) { ++*calls; }));
    QVERIFY(copier->exportProject3mfCopyAsync(copy));
    QVERIFY(packer->exportGcode3mfAsync(0, packed, {{0, gcode}}));
    QVERIFY(copier->isExportingProject3mf() && packer->isExportingGcode3mf());
    token.reset();
    QVERIFY(!weak.expired());
    reader.reset();
    writer.reset();
    copier.reset();
    packer.reset();
    const bool released = weak.expired();
    const auto drained = std::make_shared<QSemaphore>();
    pool->start([drained] { drained->release(); });
    resume->release();
    QTRY_VERIFY_WITH_TIMEOUT(drained->available(), 30000);
    QTRY_COMPARE_WITH_TIMEOUT(pool->activeThreadCount(), 0, 30000);
    QCoreApplication::sendPostedEvents();
    QVERIFY(!expired->load());
    QVERIFY(released);
    QCOMPARE(calls->load(), 0);
    QCOMPARE(copies.count(), 0);
    QCOMPARE(packs.count(), 0);
    QVERIFY(!QFileInfo::exists(target));
    QVERIFY(!QFileInfo::exists(copy));
    QVERIFY(!QFileInfo::exists(packed));
    QCOMPARE(digest(source), original);
    QCOMPARE(digest(gcode), input);
  }

  void modelArchiveExportProtectsSourceAndConcurrentTarget_data()
  {
    QTest::addColumn<bool>("async");
    QTest::newRow("service") << false;
    QTest::newRow("editor") << true;
  }

  void modelArchiveExportProtectsSourceAndConcurrentTarget()
  {
    QFETCH(bool, async);
    Session s;
    QVERIFY(s.prepare());
    QVERIFY(s.project->renameObject(0, "edited for export"));
    QSignalSpy results(s.project, &ProjectService::snapshotFinished);
    const auto exportTo = [&](const QString &path) {
      return async ? s.editor->exportModel(path, "3mf") : s.project->exportModel(path, "3mf");
    };
    QVERIFY(!exportTo(s.a));
    QVERIFY(results.isEmpty());
    QVERIFY(s.bothIntact());
    const auto raced = s.dir.filePath("model race.3mf");
    QByteArray winner;
    connect(s.project, &ProjectService::projectPresetSnapshotRequested, this, [&] {
      QVERIFY(writeSentinel(raced));
      winner = digest(raced);
    }, Qt::SingleShotConnection);
    QCOMPARE(exportTo(raced), async);
    QVERIFY(!winner.isEmpty());
    if (async) {
      QTRY_COMPARE_WITH_TIMEOUT(results.count(), 1, 30000);
      QVERIFY(!results.takeFirst().first().toBool());
    }
    QCOMPARE(digest(raced), winner);
    const auto copy = s.dir.filePath("model copy.3mf");
    QVERIFY(exportTo(copy));
    if (async) {
      QTRY_COMPARE_WITH_TIMEOUT(results.count(), 1, 30000);
      QVERIFY(results.takeFirst().first().toBool());
    }
    ProjectService disk;
    QSignalSpy loaded(&disk, &ProjectService::loadFinished);
    QVERIFY(disk.loadProject(copy));
    QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 30000);
    QVERIFY(loaded.first().first().toBool());
    QCOMPARE(disk.objectNames().first(), QString("edited for export"));
    QCOMPARE(s.project->currentProjectPath(), s.a);
    QVERIFY(s.bothIntact());
  }

  void archiveExportDirectDestruction_data()
  {
    QTest::addColumn<bool>("sliced");
    QTest::addColumn<QString>("stage");
    for (const auto &stage : QStringList{"snapshot", "started", "idle", "cancelledIdle"}) {
      QTest::newRow(qPrintable("project-" + stage)) << false << stage;
      QTest::newRow(qPrintable("gcode-" + stage)) << true << stage;
    }
  }

  void archiveExportDirectDestruction()
  {
    QFETCH(bool, sliced);
    QFETCH(QString, stage);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath(sliced ? "plate.gcode.3mf" : "copy.3mf");
    const auto input = dir.filePath("plate.gcode");
    auto project = std::make_unique<ProjectService>();
    QVERIFY(prepareSlicedPlate(*project, input));
    const auto original = digest(input);
    QVERIFY(!original.isEmpty());
    QSignalSpy snapshots(project.get(), &ProjectService::projectPresetSnapshotRequested);
    QSignalSpy finished(project.get(), sliced ? &ProjectService::gcode3mfExportFinished
                                              : &ProjectService::project3mfExportFinished);
    if (stage == "snapshot")
      connect(project.get(), &ProjectService::projectPresetSnapshotRequested, this,
              [&] { project.reset(); });
    QList<bool> states;
    connect(project.get(), sliced ? &ProjectService::gcode3mfExportingChanged
                                  : &ProjectService::project3mfExportingChanged, this, [&] {
      const bool busy = sliced ? project->isExportingGcode3mf() : project->isExportingProject3mf();
      states.append(busy);
      if (stage == "started" || !busy)
        project.reset();
      else if (stage == "cancelledIdle") {
        if (sliced)
          project->cancelGcode3mfExport();
        else
          project->cancelProject3mfExport();
      }
    });
    const bool accepted = sliced ? project->exportGcode3mfAsync(0, path, {{0, input}})
                                 : project->exportProject3mfCopyAsync(path);
    QCOMPARE(accepted, stage == "idle" || stage == "cancelledIdle");
    if (!accepted)
      QVERIFY(!project);
    QTRY_VERIFY_WITH_TIMEOUT(!project, 30000);
    QTRY_COMPARE_WITH_TIMEOUT(QThreadPool::globalInstance()->activeThreadCount(), 0, 30000);
    QCoreApplication::sendPostedEvents();
    QCOMPARE(snapshots.count(), 1);
    if (stage == "snapshot")
      QVERIFY(states.isEmpty());
    else if (stage == "started")
      QCOMPARE(states, QList<bool>{true});
    else
      QCOMPARE(states, (QList<bool>{true, false}));
    QCOMPARE(finished.count(), 0);
    QCOMPARE(QFileInfo::exists(path), stage == "idle");
    if (stage == "idle") {
      ProjectService reader;
      const auto entry = sliced ? "Metadata/plate_1.gcode" : "3D/3dmodel.model";
      const auto extracted = reader.extractArchiveEntry(path, entry, dir.filePath("unpacked"));
      QVERIFY(QFileInfo(extracted).size() > 0);
      if (sliced)
        QCOMPARE(digest(extracted), original);
    }
    QCOMPARE(digest(input), original);
  }

  void archiveSnapshotRejectsCrossExport_data()
  {
    QTest::addColumn<bool>("sliced");
    QTest::newRow("project-during-gcode") << true;
    QTest::newRow("gcode-during-project") << false;
  }

  void archiveSnapshotRejectsCrossExport()
  {
    QFETCH(bool, sliced);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto input = dir.filePath("plate.gcode");
    const auto copy = dir.filePath("copy.3mf");
    const auto packed = dir.filePath("plate.gcode.3mf");
    ProjectService project;
    QVERIFY(prepareSlicedPlate(project, input));
    const auto original = digest(input);
    QVERIFY(!original.isEmpty());
    const auto before = project.projectStateFingerprint();
    QSignalSpy snapshots(&project, &ProjectService::projectPresetSnapshotRequested);
    QSignalSpy copies(&project, &ProjectService::project3mfExportFinished);
    QSignalSpy packs(&project, &ProjectService::gcode3mfExportFinished);
    QSignalSpy nestedBusy(&project, sliced ? &ProjectService::project3mfExportingChanged
                                           : &ProjectService::gcode3mfExportingChanged);
    const auto start = [&](bool pack) {
      return pack ? project.exportGcode3mfAsync(0, packed, {{0, input}})
                  : project.exportProject3mfCopyAsync(copy);
    };
    bool nested = true;
    connect(&project, &ProjectService::projectPresetSnapshotRequested, this,
            [&] { nested = start(!sliced); }, Qt::SingleShotConnection);
    QVERIFY(start(sliced));
    QVERIFY(!nested);
    QCOMPARE(snapshots.count(), 1);
    QCOMPARE(project.isExportingGcode3mf(), sliced);
    QCOMPARE(project.isExportingProject3mf(), !sliced);
    const auto &done = sliced ? packs : copies;
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 30000);
    QCoreApplication::sendPostedEvents();
    QCOMPARE(copies.count() + packs.count(), 1);
    QVERIFY2(done.first().first().toBool(), qPrintable(done.first().last().toString()));
    QCOMPARE(done.first().at(1).toString(), sliced ? packed : copy);
    QVERIFY(nestedBusy.isEmpty());
    QVERIFY(!project.isExportingGcode3mf() && !project.isExportingProject3mf());
    QVERIFY(!QFileInfo::exists(sliced ? copy : packed));
    if (sliced) {
      const auto extracted = project.extractArchiveEntry(
          packed, "Metadata/plate_1.gcode", dir.filePath("unpacked"));
      QCOMPARE(digest(extracted), original);
    } else {
      QVERIFY(!digest(copy).isEmpty());
    }
    QCOMPARE(digest(input), original);
    QCOMPARE(project.projectStateFingerprint(), before);
  }

  void saveDirectDestruction_data()
  {
    QTest::addColumn<QString>("stage");
    for (const auto &stage : QStringList{"authorize", "snapshot", "serialize", "started",
                                        "publish", "bookkeeping", "failedBookkeeping",
                                        "idle", "completion"})
      QTest::newRow(qPrintable(stage)) << stage;
  }

  void saveDirectDestruction()
  {
    QFETCH(QString, stage);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath("save.3mf");
    auto project = std::make_unique<ProjectService>();
    QVERIFY(project->addPrimitiveToPlate(0) >= 0);
    QSignalSpy saves(project.get(), &ProjectService::saveFinished);
    int checks = 0;
    QList<bool> replies;
    const auto destroy = [&] { project.reset(); };
    if (stage == "snapshot")
      connect(project.get(), &ProjectService::projectPresetSnapshotRequested, this, destroy);
    if (stage == "serialize")
      project->setParametricCadPersistence([&] { destroy(); return QByteArray{}; }, {});
    if (stage == "started" || stage == "idle")
      connect(project.get(), &ProjectService::savingChanged, this, [&] {
        if (project->isSaving() == (stage == "started"))
          destroy();
      });
    const bool bookkeeping = stage == "bookkeeping" || stage == "failedBookkeeping";
    if (bookkeeping)
      connect(project.get(), &ProjectService::projectChanged, this, destroy);
    auto authorize = [&] {
      ++checks;
      if (stage == "authorize" || (stage == "publish" && checks == 2))
        destroy();
      return stage != "failedBookkeeping" || checks == 1;
    };
    const bool accepted = bookkeeping
        ? project->saveProjectAsGuarded(path, false, authorize)
        : project->exportNew3mfAsync(path, authorize, [&](bool ok) {
            replies.append(ok);
            if (stage == "completion")
              destroy();
          });
    const bool written = stage == "bookkeeping" || stage == "idle" || stage == "completion";
    QCOMPARE(accepted, written || stage == "publish" || stage == "failedBookkeeping");
    QTRY_VERIFY_WITH_TIMEOUT(!project, 30000);
    QTRY_COMPARE_WITH_TIMEOUT(QThreadPool::globalInstance()->activeThreadCount(), 0, 30000);
    QCoreApplication::sendPostedEvents();
    QCOMPARE(checks, accepted ? 2 : 1);
    QCOMPARE(saves.count(), 0);
    QCOMPARE(replies, stage == "completion" ? QList<bool>{true} : QList<bool>{});
    QCOMPARE(QFileInfo::exists(path), written);
    if (written)
      QVERIFY(!digest(path).isEmpty());
  }

  void loadDirectDestruction_data()
  {
    QTest::addColumn<QString>("stage");
    for (const auto &stage : QStringList{"started", "initial", "progress", "updated",
                                        "authorize", "restore", "project", "plates", "presets",
                                        "idle", "failedIdle", "terminal", "completion"})
      QTest::newRow(qPrintable(stage)) << stage;
  }

  void loadDirectDestruction()
  {
    QFETCH(QString, stage);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = dir.filePath("source.3mf");
    ProjectService source;
    QVERIFY(source.addPrimitiveToPlate(2) >= 0);
    QVERIFY(source.saveProjectAs(path));
    const auto original = digest(path);
    auto project = std::make_unique<ProjectService>();
    QSignalSpy loads(project.get(), &ProjectService::loadFinished);
    QList<bool> replies;
    const auto destroy = [&] { project.reset(); };
    if (stage == "started" || stage == "idle" || stage == "failedIdle")
      connect(project.get(), &ProjectService::loadingChanged, this, [&] {
        if (project->loading() == (stage == "started"))
          destroy();
      });
    if (stage == "initial" || stage == "progress")
      connect(project.get(), &ProjectService::loadProgressChanged, this, [&] {
        if (project->loadProgress() == (stage == "initial" ? 0 : 10))
          destroy();
      });
    if (stage == "updated")
      connect(project.get(), &ProjectService::loadProgressUpdated, this, destroy);
    if (stage == "restore")
      project->setParametricCadPersistence({}, [&](const QByteArray &) { destroy(); });
    if (stage == "project")
      connect(project.get(), &ProjectService::projectChanged, this, destroy);
    if (stage == "plates")
      connect(project.get(), &ProjectService::plateDataLoaded, this, destroy);
    if (stage == "presets")
      connect(project.get(), &ProjectService::projectPresetsLoaded, this, destroy);
    if (stage == "terminal")
      connect(project.get(), &ProjectService::loadFinished, this, destroy);
    const bool accepted = project->loadProjectGuarded(path, false, [&] {
      if (stage == "authorize")
        destroy();
      return stage != "failedIdle";
    }, [&](bool ok) {
      replies.append(ok);
      if (stage == "completion")
        destroy();
    });
    QCOMPARE(accepted, stage != "started" && stage != "initial");
    QTRY_VERIFY_WITH_TIMEOUT(!project, 30000);
    QTRY_COMPARE_WITH_TIMEOUT(QThreadPool::globalInstance()->activeThreadCount(), 0, 30000);
    QCoreApplication::sendPostedEvents();
    QCOMPARE(loads.count(), stage == "terminal" || stage == "completion" ? 1 : 0);
    QCOMPARE(replies, stage == "completion" ? QList<bool>{true} : QList<bool>{});
    QCOMPARE(digest(path), original);
  }

  void archiveCancellationAndReplacementAreRequestScoped()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto a = dir.filePath("a.3mf");
    const auto b = dir.filePath("b.3mf");
    const auto bad = dir.filePath("bad.3mf");
    QVERIFY(writeSentinel(bad));
    ProjectService project, second;
    QVERIFY(project.addPrimitiveToPlate(0) >= 0);
    QVERIFY(second.addPrimitiveToPlate(2) >= 0);
    QVERIFY(project.saveProjectAs(a));
    QVERIFY(second.saveProjectAs(b));
    const auto originalA = digest(a), originalB = digest(b);
    const auto cube = project.objectTriangleCount(0);
    QVERIFY(cube > 0 && cube != second.objectTriangleCount(0));
    const auto before = project.projectStateFingerprint();

    QSignalSpy loads(&project, &ProjectService::loadFinished);
    QSignalSpy progress(&project, &ProjectService::loadProgressUpdated);
    QList<bool> replies;
    int checks = 0;
    bool onOwner = true;
    const auto done = [&](bool ok) {
      onOwner &= QThread::currentThread() == project.thread();
      replies.append(ok);
    };
    // Cancel from a direct progress listener. Do not send a stale stage
    // update after returning from that same listener.
    const auto stop = connect(&project, &ProjectService::loadProgressChanged, this, [&] {
      if (project.loadProgress() == 10)
        project.cancelLoad();
    });
    QVERIFY(project.loadProjectGuarded(b, false, [&] { ++checks; return true; }, done));
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 1, 30000);
    disconnect(stop);
    QCOMPARE(progress.count(), 0);
    QCOMPARE(checks, 0);
    QVERIFY(project.lastLoadWasCanceled());
    QCOMPARE(project.loadProgress(), 0);
    QVERIFY(!project.loadInFlight());

    // Authorization may itself reenter cancelLoad and still return true.
    QVERIFY(project.loadProjectGuarded(b, false, [&] {
      onOwner &= QThread::currentThread() == project.thread();
      ++checks;
      project.cancelLoad();
      return true;
    }, done));
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 2, 30000);
    QCOMPARE(checks, 1);
    QVERIFY(project.lastLoadWasCanceled());
    QCOMPARE(project.loadProgress(), 0);
    QCOMPARE(project.currentProjectPath(), a);
    QCOMPARE(project.projectStateFingerprint(), before);
    QVERIFY(project.loadProjectGuarded(bad, false, [&] { ++checks; return true; }, done));
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 3, 30000);
    QCOMPARE(checks, 1);
    QVERIFY(!project.lastLoadWasCanceled());
    QCOMPARE(project.projectStateFingerprint(), before);
    QCOMPARE(replies, (QList<bool>{false, false, false}));
    QCOMPARE(loads.count(), 3);
    for (const auto &row : loads)
      QVERIFY(!row.first().toBool());

    // A reentrant clear and restart retires the first reader. Its private
    // failure callback is still required, but only A may publish loadFinished.
    loads.clear();
    bool restarted = false;
    QList<bool> replacement;
    QVERIFY(project.loadProjectGuarded(b, false, [&] {
      project.clearProject();
      restarted = project.loadProjectGuarded(a, false, {}, [&](bool ok) { replacement.append(ok); });
      return true;
    }, done));
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 4, 30000);
    QVERIFY(restarted);
    QTRY_COMPARE_WITH_TIMEOUT(replacement.size(), 1, 30000);
    QCoreApplication::sendPostedEvents();
    QCOMPARE(replies, (QList<bool>{false, false, false, false}));
    QCOMPARE(replacement, QList<bool>{true});
    QCOMPARE(loads.count(), 1);
    QVERIFY(loads.first().first().toBool());
    QVERIFY(!progress.isEmpty());
    for (const auto &row : progress) {
      QVERIFY(row.first().toInt() >= 0 && row.first().toInt() <= 100);
      QVERIFY(!row.last().toString().isEmpty());
    }
    QCOMPARE(project.loadProgress(), 100);
    QVERIFY(onOwner);
    QVERIFY(!project.loadInFlight());
    QCOMPARE(project.currentProjectPath(), a);
    QCOMPARE(project.objectTriangleCount(0), cube);
    QCOMPARE(digest(a), originalA);
    QCOMPARE(digest(b), originalB);
  }

  void guardedExportReportsFinalPublicationOnce()
  {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto target = dir.filePath("copy.3mf");
    ProjectService project;
    QVERIFY(project.addPrimitiveToPlate(0) >= 0);
    QSignalSpy snapshots(&project, &ProjectService::snapshotFinished);
    QSignalSpy saves(&project, &ProjectService::saveFinished);
    QList<bool> replies;
    int checks = 0;
    bool onOwner = true;
    const auto authorize = [&] {
      onOwner &= QThread::currentThread() == project.thread();
      return ++checks != 2;
    };
    const auto done = [&](bool ok) {
      onOwner &= QThread::currentThread() == project.thread();
      replies.append(ok);
    };
    QVERIFY(project.exportNew3mfAsync(target, authorize, done));
    QVERIFY(replies.isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 1, 30000);
    QCOMPARE(replies.first(), false);
    QVERIFY(!project.isSaving());
    QVERIFY(!QFileInfo::exists(target));
    QVERIFY(project.exportNew3mfAsync(target, authorize, done));
    QTRY_COMPARE_WITH_TIMEOUT(replies.size(), 2, 30000);
    QCoreApplication::sendPostedEvents();
    QCOMPARE(checks, 4);
    QCOMPARE(replies, (QList<bool>{false, true}));
    QVERIFY(onOwner);
    QVERIFY(!project.isSaving());
    QVERIFY(!digest(target).isEmpty());
    QVERIFY(project.currentProjectPath().isEmpty());
    QCOMPARE(snapshots.count(), 0);
    QCOMPARE(saves.count(), 0);
  }

  void projectCopyProtectsImportedSourceAndPreservesIdentity()
  {
    Session s;
    QVERIFY(s.prepare());
    const auto saved = s.project->projectStateFingerprint();
    QVERIFY(s.editor->loadFile(s.b));
    QVERIFY(s.loads.wait(30000));
    QVERIFY2(s.loads.first().first().toBool(), qPrintable(s.project->lastError()));
    QTRY_VERIFY(s.vm->isDirty());
    QCOMPARE(s.project->modelCount(), 2);
    QCOMPARE(s.project->sourceFilePath(), s.a);
    const auto edited = s.project->projectStateFingerprint();
    const auto name = s.project->projectName();
    const auto recent = s.vm->recentProjects();
    QSignalSpy changes(s.project, &ProjectService::project3mfExportingChanged);
    QSignalSpy done(s.project, &ProjectService::project3mfExportFinished);

    // B is still the cylinder's reload source, even though A owns the scene.
    QVERIFY(!s.project->exportProject3mfCopyAsync(s.b));
    QVERIFY(!s.project->isExportingProject3mf());
    QVERIFY(changes.isEmpty() && done.isEmpty());
    QVERIFY(s.bothIntact());

    // A competing writer wins after preflight but before the worker starts.
    const auto raced = s.dir.filePath("raced.3mf");
    QByteArray sentinel;
    connect(s.project, &ProjectService::project3mfExportingChanged, this, [&] {
      QVERIFY(s.project->isExportingProject3mf());
      QVERIFY(writeSentinel(raced));
      sentinel = digest(raced);
    }, Qt::SingleShotConnection);
    QVERIFY(s.project->exportProject3mfCopyAsync(raced));
    QVERIFY(!sentinel.isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 30000);
    QVERIFY(!done.first().first().toBool());
    QCOMPARE(done.first().at(1).toString(), raced);
    QVERIFY(!done.first().last().toString().isEmpty());
    QCOMPARE(changes.count(), 2);
    QCOMPARE(digest(raced), sentinel);
    QCOMPARE(s.project->projectStateFingerprint(), edited);
    QCOMPARE(s.project->currentProjectPath(), s.a);
    QVERIFY(s.vm->isDirty() && s.bothIntact());

    const auto target = s.dir.filePath("share #1.3mf");
    QVERIFY(s.project->exportProject3mfCopyAsync(target));
    QTRY_COMPARE_WITH_TIMEOUT(done.count(), 2, 30000);
    QVERIFY2(done.last().first().toBool(), qPrintable(done.last().last().toString()));
    QCOMPARE(done.last().at(1).toString(), target);
    QCOMPARE(changes.count(), 4);
    QVERIFY(!s.project->isExportingProject3mf());
    ProjectService disk;
    QSignalSpy loaded(&disk, &ProjectService::loadFinished);
    QVERIFY(disk.loadProject(target));
    QVERIFY(loaded.wait(30000));
    QVERIFY2(loaded.first().first().toBool(), qPrintable(disk.lastError()));
    QCOMPARE(disk.modelCount(), 2);
    QCOMPARE(disk.objectTriangleCount(0), s.cube);
    QCOMPARE(disk.objectTriangleCount(1), s.cylinder);
    QCOMPARE(s.project->projectStateFingerprint(), edited);
    QCOMPARE(s.project->projectName(), name);
    QCOMPARE(s.project->currentProjectPath(), s.a);
    QCOMPARE(s.project->sourceFilePath(), s.a);
    QCOMPARE(s.vm->currentProjectPath(), s.a);
    QCOMPARE(s.vm->recentProjects(), recent);
    QVERIFY(s.vm->isDirty() && s.editor->canUndo() && s.saves.isEmpty());
    s.editor->undo();
    QCOMPARE(s.project->projectStateFingerprint(), saved);
    QTRY_VERIFY(!s.vm->isDirty());
    QVERIFY(s.bothIntact());
    QCOMPARE(digest(raced), sentinel);
  }

  void geometryIsAnUndoableAppend()
  {
    Session s;
    QVERIFY(s.prepare());
    const auto recent = s.vm->recentProjects();
    const auto before = s.project->projectStateFingerprint();
    QVERIFY(s.editor->loadFile(s.b));
    QVERIFY(s.loads.wait(30000));
    QVERIFY2(s.loads.takeFirst().first().toBool(), qPrintable(s.project->lastError()));
    QCOMPARE(s.project->modelCount(), 2);
    QCOMPARE(s.project->objectTriangleCount(0), s.cube);
    QCOMPARE(s.project->objectTriangleCount(1), s.cylinder);
    QCOMPARE(s.project->plateNames().first(), QString("A"));
    QCOMPARE(s.project->currentProjectPath(), s.a);
    QCOMPARE(s.vm->currentProjectPath(), s.a);
    QCOMPARE(s.vm->recentProjects(), recent);
    QTRY_VERIFY(s.vm->isDirty());
    s.editor->undo();
    QCOMPARE(s.project->modelCount(), 1);
    QCOMPARE(s.project->objectTriangleCount(0), s.cube);
    QCOMPARE(s.project->projectStateFingerprint(), before);
    QTRY_VERIFY(!s.vm->isDirty());
    QVERIFY(s.editor->canUndo());
    s.editor->redo();
    QCOMPARE(s.project->modelCount(), 2);
    QVERIFY(s.bothIntact());
    QVERIFY(s.backend.topbarSaveProject());
    QVERIFY(s.saves.wait(30000));
    QVERIFY(s.saves.first().first().toBool());
    QCOMPARE(digest(s.b), s.originalB);
    ProjectService reopened;
    QSignalSpy loaded(&reopened, &ProjectService::loadFinished);
    QVERIFY(reopened.loadProject(s.a));
    QVERIFY(loaded.wait(30000));
    QVERIFY(loaded.first().first().toBool());
    QCOMPARE(reopened.modelCount(), 2);
    QCOMPARE(reopened.objectTriangleCount(0), s.cube);
    QCOMPARE(reopened.objectTriangleCount(1), s.cylinder);
  }

  void geometryCannotBecomeAnOpenByReentry()
  {
    Session s;
    QVERIFY(s.prepare());
    const auto before = s.project->projectStateFingerprint();
    int finalProgress = 0;
    const auto connection = connect(s.project, &ProjectService::loadingChanged, this, [&] {
      if (s.project->loading())
        return;
      ++finalProgress;
      QVERIFY(!s.backend.topbarNewProject());
      QVERIFY(!s.backend.topbarOpenProject(s.b));
      QVERIFY(!s.backend.topbarSaveProject());
      s.project->cancelLoad();
    });
    // The model-library tool's contract is the active plate. Even an
    // archive with project settings cannot bypass the shell via this path.
    QVERIFY(s.backend.importDownloadedModel(s.b));
    QVERIFY(s.loads.wait(30000));
    disconnect(connection);
    QCOMPARE(finalProgress, 1);
    QVERIFY(!s.loads.takeFirst().first().toBool());
    QCOMPARE(s.project->projectStateFingerprint(), before);
    QCOMPARE(s.vm->currentProjectPath(), s.a);
    QVERIFY(!s.vm->hasUnsavedChanges());
    QVERIFY(s.bothIntact());
    QVERIFY(s.backend.importDownloadedModel(s.b));
    QVERIFY(s.loads.wait(30000));
    QVERIFY(s.loads.takeFirst().first().toBool());
    QCOMPARE(s.project->modelCount(), 2);
    QCOMPARE(s.project->currentProjectPath(), s.a);
    s.editor->undo();
    QCOMPARE(s.project->projectStateFingerprint(), before);
    QVERIFY(s.bothIntact());
  }

  void deniedAndFailedOpensLeaveNoContinuation()
  {
    Session s;
    QVERIFY(s.prepare());
    QVERIFY(s.editor->addPrimitiveToPlate(3, {}, true));
    const auto fingerprint = s.project->projectStateFingerprint();
    const auto recent = s.vm->recentProjects();
    // Even with a real VM and a UI provider, no shell means no approval.
    s.invoke("new_project");
    s.invoke("open_project", s.b);
    s.invoke("save_project");
    QCOMPARE(s.replies.size(), 3);
    for (const auto &reply : std::as_const(s.replies))
      QVERIFY(!reply.ok);
    s.replies.clear();
    s.present();
    s.invoke("open_project", s.dir.filePath("missing.3mf"));
    QCOMPARE(s.replies.size(), 1);
    QVERIFY(!s.replies.takeFirst().ok);
    s.invoke("open_project", s.b);
    QVERIFY(!s.id.isEmpty());
    const auto old = s.id;
    s.invoke("new_project");
    QCOMPARE(s.replies.size(), 1);
    QVERIFY(!s.replies.takeFirst().ok);
    s.answer(false);
    QCOMPARE(s.replies.size(), 1);
    QVERIFY(!s.replies.takeFirst().ok);
    QVERIFY(s.loads.isEmpty());

    // The old document cannot be saved over the requested input, and a
    // cancelled parent must stop its own pending save before publication.
    s.invoke("open_project", s.b);
    QVERIFY(!s.backend.saveBeforeProjectTool(s.id, s.b));
    QVERIFY(s.backend.saveBeforeProjectTool(s.id, {}));
    QVERIFY(s.project->isSaving());
    s.answer(false);
    QCOMPARE(s.replies.size(), 1);
    QVERIFY(!s.replies.takeFirst().ok);
    QVERIFY(s.saves.wait(30000));
    QVERIFY(!s.saves.takeFirst().first().toBool());
    QVERIFY(s.loads.isEmpty() && s.replies.isEmpty());
    QVERIFY(s.bothIntact());

    const auto bad = s.dir.filePath("bad.3mf");
    QVERIFY(writeSentinel(bad));
    for (const auto &file : {bad, s.b}) {
      s.invoke("open_project", file);
      s.backend.resolveProjectTool(old, true);
      QVERIFY(!s.project->loading());
      s.answer(true);
      QVERIFY(s.project->loading());
      QVERIFY(s.replies.isEmpty());
      if (file == s.b)
        s.project->cancelLoad();
      QVERIFY(s.loads.wait(30000));
      QVERIFY(!s.loads.takeFirst().first().toBool());
      QTRY_COMPARE(s.replies.size(), 1);
      QVERIFY(!s.replies.takeFirst().ok);
      QCOMPARE(s.vm->currentProjectPath(), s.a);
      QCOMPARE(s.project->currentProjectPath(), s.a);
      QCOMPARE(s.vm->recentProjects(), recent);
      QCOMPARE(s.project->projectStateFingerprint(), fingerprint);
      QVERIFY(s.vm->isDirty());
      QVERIFY(s.editor->canUndo());
      QVERIFY(s.bothIntact());
    }
  }

  void commitsAreTerminalAndReentrySafe()
  {
    Session s;
    QVERIFY(s.prepare());
    s.present();
    int reentered = 0;
    auto tryReentry = [&] {
      ++reentered;
      QVERIFY(!s.backend.topbarNewProject());
      QVERIFY(!s.backend.topbarOpenProject(s.a));
      QVERIFY(!s.backend.topbarSaveProject());
    };
    const auto loadConnection = connect(s.project, &ProjectService::loadingChanged, this, tryReentry);
    s.invoke("open_project", QUrl::fromLocalFile(s.b).toString(QUrl::FullyEncoded));
    s.answer(true);
    QCOMPARE(s.vm->currentProjectPath(), s.a);
    QVERIFY(s.replies.isEmpty());
    QVERIFY(s.project->loading());
    s.invoke("save_project");
    QCOMPARE(s.replies.size(), 1);
    QVERIFY(!s.replies.takeFirst().ok);
    QTRY_COMPARE_WITH_TIMEOUT(s.replies.size(), 1, 30000);
    disconnect(loadConnection);
    QCOMPARE(reentered, 2);
    const auto opened = s.replies.takeFirst();
    QVERIFY2(opened.ok, qPrintable(opened.error));
    QCOMPARE(opened.data.value("projectPath").toString(), s.b);
    QCOMPARE(s.project->currentProjectPath(), s.b);
    QCOMPARE(s.vm->currentProjectPath(), s.b);
    QCOMPARE(s.vm->recentProjects().first(), s.b);
    QCOMPARE(s.project->modelCount(), 1);
    QCOMPARE(s.project->objectTriangleCount(0), s.cylinder);
    QVERIFY(!s.editor->canUndo() && !s.editor->canRedo());
    QVERIFY(!s.vm->isDirty());
    QVERIFY(s.bothIntact());

    QVERIFY(s.editor->addPrimitiveToPlate(0, {}, true));
    s.invoke("save_project", s.a);
    QVERIFY(s.replace);
    s.answer(false);
    QCOMPARE(s.replies.size(), 1);
    QVERIFY(!s.replies.takeFirst().ok);
    s.invoke("save_project");
    QVERIFY(s.replace);
    s.answer(false);
    QCOMPARE(s.replies.size(), 1);
    QVERIFY(!s.replies.takeFirst().ok);
    QVERIFY(s.saves.isEmpty() && s.bothIntact());

    reentered = 0;
    const auto saveConnection = connect(s.project, &ProjectService::savingChanged, this, tryReentry);
    s.invoke("save_project");
    s.answer(true);
    QVERIFY(s.replies.isEmpty());
    QVERIFY(s.project->isSaving());
    QVERIFY(s.project->renameObject(0, "later"));
    QTRY_COMPARE_WITH_TIMEOUT(s.replies.size(), 1, 30000);
    disconnect(saveConnection);
    QCOMPARE(reentered, 2);
    const auto saved = s.replies.takeFirst();
    QVERIFY(saved.ok);
    QCOMPARE(saved.data.value("path").toString(), s.b);
    QCOMPARE(digest(s.a), s.originalA);
    QVERIFY(digest(s.b) != s.originalB);
    QVERIFY(s.vm->isDirty());
    QVERIFY(s.editor->canUndo());
    ProjectService disk;
    QSignalSpy loaded(&disk, &ProjectService::loadFinished);
    QVERIFY(disk.loadProject(s.b));
    QVERIFY(loaded.wait(30000));
    QVERIFY(loaded.first().first().toBool());
    QCOMPARE(disk.modelCount(), 2);
    QCOMPARE(disk.objectTriangleCount(0), s.cylinder);
    QCOMPARE(disk.objectTriangleCount(1), s.cube);
    QVERIFY(!disk.objectNames().contains("later"));

    s.invoke("new_project");
    s.answer(true);
    QCOMPARE(s.replies.size(), 1);
    QVERIFY(s.replies.first().ok);
    QCOMPARE(s.editor->modelCount(), 0);
    QVERIFY(!s.editor->canUndo() && !s.editor->canRedo());
    QVERIFY(!s.vm->isDirty());
    QVERIFY(s.project->currentProjectPath().isEmpty());
    QVERIFY(s.vm->currentProjectPath().isEmpty());
    QVERIFY(!s.backend.topbarSaveProject());
  }

  void saveAsCannotTakeAnUnapprovedFile()
  {
    Session s;
    QVERIFY(s.prepare());
    s.present();
    QVERIFY(s.editor->addPrimitiveToPlate(2, {}, true));
    QTRY_VERIFY(s.vm->isDirty());
    const auto fresh = s.dir.filePath("new.3mf");
    // An explicit but unusable path is never equivalent to an omitted one.
    s.invoke("save_project", QStringLiteral(""));
    s.invoke("save_project", s.dir.filePath("mesh.stl"));
    QCOMPARE(s.replies.size(), 2);
    QVERIFY(!s.replies.takeFirst().ok);
    QVERIFY(!s.replies.takeFirst().ok);
    QVERIFY(s.id.isEmpty());
    const auto existing = s.dir.filePath("existing.3mf");
    QVERIFY(QFile::copy(s.b, existing));
    s.invoke("save_project", existing);
    QVERIFY(s.replace);
    QVERIFY(QFile::remove(existing) && writeSentinel(existing));
    const auto changedFile = digest(existing);
    s.answer(true);
    QCOMPARE(s.replies.size(), 1);
    QVERIFY(!s.replies.takeFirst().ok);
    QCOMPARE(digest(existing), changedFile);
    QVERIFY(s.saves.isEmpty() && !s.project->isSaving());
    bool active = true;
    s.invoke("save_project", fresh, [&] { return active; });
    QVERIFY(!s.replace);
    s.answer(true);
    QVERIFY(s.project->isSaving());
    active = false;
    QVERIFY(s.saves.wait(30000));
    QVERIFY(!s.saves.takeFirst().first().toBool());
    QVERIFY(!QFileInfo::exists(fresh));
    QVERIFY(s.vm->isDirty());
    QCOMPARE(s.vm->currentProjectPath(), s.a);

    const auto collide = s.dir.filePath("raced.3mf");
    s.invoke("save_project", collide);
    QVERIFY(!s.replace);
    s.answer(true);
    QVERIFY(s.project->isSaving());
    QVERIFY(writeSentinel(collide));
    const auto sentinel = digest(collide);
    QTRY_COMPARE_WITH_TIMEOUT(s.replies.size(), 1, 30000);
    QVERIFY(!s.replies.takeFirst().ok);
    QCOMPARE(digest(collide), sentinel);
    QCOMPARE(s.vm->currentProjectPath(), s.a);
    QVERIFY(s.vm->isDirty());

    s.invoke("save_project", s.dir.filePath("missing/out.3mf"));
    s.answer(true);
    QTRY_COMPARE_WITH_TIMEOUT(s.replies.size(), 1, 30000);
    QVERIFY(!s.replies.takeFirst().ok);
    QCOMPARE(s.vm->currentProjectPath(), s.a);
    QVERIFY(s.vm->isDirty());
    s.invoke("save_project", fresh);
    s.answer(true);
    QVERIFY(s.replies.isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(s.replies.size(), 1, 30000);
    QVERIFY(s.replies.takeFirst().ok);
    QVERIFY(!digest(fresh).isEmpty());
    QVERIFY(s.bothIntact());
    QCOMPARE(s.vm->currentProjectPath(), fresh);
    QCOMPARE(s.project->currentProjectPath(), fresh);
    QVERIFY(!s.vm->isDirty());
    ProjectService disk;
    QSignalSpy read(&disk, &ProjectService::loadFinished);
    QVERIFY(disk.loadProject(fresh));
    QVERIFY(read.wait(30000));
    QVERIFY(read.first().first().toBool());
    QCOMPARE(disk.modelCount(), 2);
    QCOMPARE(disk.objectTriangleCount(0), s.cube);
    QCOMPARE(disk.objectTriangleCount(1), s.cylinder);

    // New authorization for the changed file can replace this exact
    // destination. Both original inputs and the previous Save As survive.
    const auto savedCopy = digest(fresh);
    s.invoke("save_project", existing);
    QVERIFY(s.replace && s.replies.isEmpty());
    s.answer(true);
    QVERIFY(s.replies.isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(s.replies.size(), 1, 30000);
    QVERIFY(s.replies.takeFirst().ok);
    QCOMPARE(s.vm->currentProjectPath(), existing);
    QCOMPARE(s.project->currentProjectPath(), existing);
    QVERIFY(digest(existing) != changedFile);
    QCOMPARE(digest(fresh), savedCopy);
    QVERIFY(s.bothIntact());
    QVERIFY(disk.loadProject(existing));
    QVERIFY(read.wait(30000));
    QVERIFY(read.last().first().toBool());
    QCOMPARE(disk.modelCount(), 2);

    // Projection-only changes must not grant Cmd+S or the tool the right
    // to replace an unrelated file.
    s.vm->openProject(s.a);
    QVERIFY(!s.backend.topbarSaveProject());
    s.invoke("save_project");
    QCOMPARE(s.replies.size(), 1);
    QVERIFY(!s.replies.first().ok);
    QVERIFY(s.bothIntact());
  }

  void revokedOrAbandonedOpenKeepsTheDocument()
  {
    Session s;
    QVERIFY(s.prepare());
    const auto before = s.project->projectStateFingerprint();
    const auto recent = s.vm->recentProjects();
    auto *owner = new QObject(&s.backend);
    const auto handle = connect(&s.backend, &BackendContext::projectToolRequested, this,
                                [&](const QString &id) { QVERIFY(s.backend.claimProjectTool(id, owner)); });
    s.invoke("new_project");
    QVERIFY(s.replies.isEmpty());
    delete owner;
    disconnect(handle);
    QCOMPARE(s.replies.size(), 1);
    QVERIFY(!s.replies.takeFirst().ok);
    s.present();
    bool active = true;
    s.invoke("open_project", s.b, [&] { return active; });
    s.answer(true);
    QVERIFY(s.project->loading());
    active = false;
    QVERIFY(s.loads.wait(30000));
    QVERIFY(!s.loads.takeFirst().first().toBool());
    QVERIFY(s.replies.isEmpty());
    QCOMPARE(s.project->projectStateFingerprint(), before);
    QCOMPARE(s.vm->recentProjects(), recent);
    QCOMPARE(s.vm->currentProjectPath(), s.a);
    QVERIFY(!s.vm->hasUnsavedChanges());
    QVERIFY(s.editor->canUndo() && s.bothIntact());

    const auto replaced = s.dir.filePath("replaced.3mf");
    QVERIFY(QFile::copy(s.b, replaced));
    s.invoke("open_project", replaced);
    QVERIFY(QFile::remove(replaced) && QFile::copy(s.a, replaced));
    s.answer(true);
    QCOMPARE(s.replies.size(), 1);
    QVERIFY(!s.replies.takeFirst().ok);
    QVERIFY(s.loads.isEmpty() && !s.project->loading());
    QCOMPARE(s.vm->currentProjectPath(), s.a);

    // A real edit made while the reader owned the loading indicator must
    // invalidate even an approved open and become visible as dirty.
    s.invoke("open_project", s.b);
    s.answer(true);
    QVERIFY(s.project->renameObject(0, "late edit"));
    QVERIFY(s.loads.wait(30000));
    QVERIFY(!s.loads.takeFirst().first().toBool());
    QCOMPARE(s.replies.size(), 1);
    QVERIFY(!s.replies.takeFirst().ok);
    QTRY_VERIFY(s.vm->isDirty());
    QCOMPARE(s.project->objectNames().first(), QString("late edit"));
    QCOMPARE(s.vm->currentProjectPath(), s.a);
    QVERIFY(s.bothIntact());
  }
};

QTEST_MAIN(ProjectIdentityTests)
#include "ProjectIdentityTests.moc"
