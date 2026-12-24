#include "IsolatedTestProfile.h"
#include "core/services/PresetService.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/services/doctor/SliceDoctorController.h"
#include "core/viewmodels/AiViewModel.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/SliceDoctorViewModel.h"

#include <libslic3r/Model.hpp>
#include <libslic3r/PrintConfig.hpp>

#include <QSemaphore>
#include <QThreadPool>
#include <QtTest>

#include <atomic>
#include <memory>

namespace {
using OWzx::SliceDoctorController;

struct Scene
{
  ScopedTestProfile profile;
  PresetService presets;
  ProjectService project;
  ConfigViewModel config{&presets, &project};
  SliceService slice{&project};
  AiViewModel ai{nullptr};
  QObject scope;
  SliceDoctorController *doctor = SliceDoctorController::attach(&slice, &project, &config, &ai, &scope);
  OWzx::SliceDoctorViewModel *store = qobject_cast<OWzx::SliceDoctorViewModel *>(ai.sliceDoctorReports());
  QSignalSpy published{doctor, &SliceDoctorController::reportPublished};
  QSignalSpy failed{&slice, &SliceService::sliceFailed};
  QSignalSpy plateFailed{&slice, &SliceService::plateSliceFailed};

  bool prepare(int primitive = 0)
  {
    project.setBedSize(220, 220);
    slice.setBedShape({{0, 0}, {220, 0}, {220, 220}, {0, 220}});
    slice.setMergedPresetConfig({{"layer_height", 0.2}, {"initial_layer_print_height", 0.2},
                                 {"printable_height", 250.0}, {"nozzle_diameter", QVariantList{0.4}}});
    return profile.isValid() && store && doctor && project.setCurrentPlateIndex(0)
        && project.addPrimitiveToPlate(primitive) >= 0 && project.currentPlateCanSlice();
  }

  // A malformed imported height range passes the dispatch readiness gate.
  // The real engine job rejects it during apply, after the doctor starts.
  bool breakRange(int plate)
  {
    const int object = project.plateObjectIndices(plate).value(0, -1);
    if (object < 0 || !project.addObjectLayerRange(object, 0., 2.))
      return false;
    auto &ranges = project.rawModel()->objects.at(size_t(object))->layer_config_ranges;
    if (ranges.size() != 1)
      return false;
    ranges.begin()->second.set_key_value("layer_height", new Slic3r::ConfigOptionFloat(0.));
    return project.isPlateReadyForSlice(plate);
  }
};

// Delay only diagnosis. The model snapshot, slice worker, error delivery,
// preflight computation and offline store all run through production code.
struct Gate
{
  struct State {
    QSemaphore hold;
    std::atomic<bool> timedOut{false};
  };
  std::shared_ptr<State> state = std::make_shared<State>();

  explicit Gate(SliceDoctorController *doctor)
  {
    doctor->setPreflightFunctionForTest([s = state](const auto &objects, const auto &config) {
      // Leave a worker available for slicing even on a two-core runner.
      auto *pool = QThreadPool::globalInstance();
      pool->releaseThread();
      if (!s->hold.tryAcquire(1, 90000))
        s->timedOut = true;
      pool->reserveThread();
      return OWzx::SlicePreflight::run(objects, config);
    });
  }

  ~Gate() { state->hold.release(2); }

  bool finish()
  {
    state->hold.release(2);
    if (!QThreadPool::globalInstance()->waitForDone(30000))
      return false;
    QCoreApplication::processEvents();
    return !state->timedOut;
  }
};

bool failureCard(const QVariantMap &card, int plate, int key, quint64 signature, const QString &message)
{
  const auto before = card.value("before").toMap();
  return !message.isEmpty() && card.value("failureNote").toString() == message
      && card.value("source") == "slice_start" && card.value("plateIndex").toInt() == plate
      && card.value("printIndex").toInt() == key && card.value("after").toMap().isEmpty()
      && before.value("available").toBool() && !before.value("backfilled").toBool()
      && before.value("geometrySignature").toULongLong() == signature;
}
} // namespace

class SliceFailureLifecycleTests final : public QObject
{
  Q_OBJECT
  QTemporaryDir settings;

private slots:
  void initTestCase()
  {
    QVERIFY(installIsolatedTestProfile(settings));
  }

  void singleFailureKeepsOtherPlateAndReusesBefore()
  {
    Scene s;
    QVERIFY(s.prepare());
    QVERIFY(s.project.clonePlate(0));
    QVERIFY(s.breakRange(1));
    s.slice.startSlicePlate(0);
    QTRY_COMPARE_WITH_TIMEOUT(s.published.size(), 1, 60000);
    QVERIFY2(s.slice.hasPlateResult(0), qPrintable(s.slice.statusLabel()));
    const auto good = s.store->reportAt(0);
    const auto goodId = s.slice.plateResultId(0);
    QCOMPARE(good.value("after").toMap().value("resultId").toULongLong(), goodId);
    QVERIFY(s.project.setCurrentPlateIndex(1));
    QVERIFY(!s.slice.activatePlateResult(1));
    QCOMPARE(s.store->reportAt(0), good);

    auto runs = std::make_shared<std::atomic<int>>(0);
    s.doctor->setPreflightFunctionForTest([runs](const auto &objects, const auto &config) {
      ++*runs;
      return OWzx::SlicePreflight::run(objects, config);
    });
    QVERIFY(s.doctor->runPreflightNow(1));
    QTRY_COMPARE_WITH_TIMEOUT(s.published.size(), 2, 10000);
    const int key = s.project.platePrintIndex(1);
    const auto signature = s.project.plateGeometrySignature(1);
    for (int attempt = 1; attempt <= 2; ++attempt) {
      s.slice.startSlicePlate(1);
      QVERIFY(s.slice.slicing());
      QTRY_COMPARE_WITH_TIMEOUT(s.failed.size(), attempt, 30000);
      QCOMPARE(s.slice.sliceState(), SliceService::State::Error);
      QCOMPARE(s.plateFailed.size(), attempt);
      const auto message = s.failed.last().first().toString();
      QVERIFY2(message.contains("layer_height"), qPrintable(message));
      QCOMPARE(s.plateFailed.last().at(1).toString(), message);
      QCOMPARE(s.published.size(), attempt + 2);
      QCOMPARE(s.store->reportCount(), attempt + 2);
      const auto card = s.store->reportAt(attempt + 1);
      QVERIFY(failureCard(card, 1, key, signature, message));
      QCOMPARE(card.value("reportId").toString(), s.published.last().at(1).toString());
      QVERIFY(!card.value("before").toMap().value("stale").toBool());
      QCOMPARE(runs->load(), 1);
      QCOMPARE(s.slice.plateResultId(0), goodId);
      QVERIFY(!s.slice.hasPlateResult(1));
      QCOMPARE(s.store->reportAt(0), good);
    }
    s.slice.removePlateResult(1);
    QCOMPARE(s.store->reportCount(), 1);
    QCOMPARE(s.store->reportAt(0), good);
    s.slice.clearResults();
    QCOMPARE(s.store->reportCount(), 0);
  }

  void railStateFollowsPlateIdentity()
  {
    Scene s;
    EditorViewModel editor(&s.project, &s.slice);
    QVERIFY(s.prepare());
    QVERIFY(s.project.clonePlate(0));
    QVERIFY(s.breakRange(1));
    const auto failed = [&](int index) {
      return editor.plateRailModel().at(index).toMap().value("failed").toBool();
    };
    const int goodKey = s.project.platePrintIndex(0);
    QVERIFY(s.slice.startSliceAllPlates({0, 1}));
    QTRY_VERIFY_WITH_TIMEOUT(!s.slice.slicing(), 30000);
    QVERIFY(s.slice.hasPlateResult(0));
    QVERIFY(!failed(0) && failed(1));
    editor.invalidateSliceResultsForConfigChange(0);
    QCOMPARE(editor.stalePlateIndices(), QVariantList{0});
    QVERIFY(s.project.movePlate(0, 1));
    QCOMPARE(s.project.platePrintIndex(1), goodKey);
    QVERIFY(failed(0) && !failed(1));
    QCOMPARE(editor.stalePlateIndices(), QVariantList{1});
    QVERIFY(s.project.deletePlate(0));
    QVERIFY(!failed(0));
    QCOMPARE(editor.stalePlateIndices(), QVariantList{0});
    s.slice.startSlicePlate(0);
    QTRY_VERIFY_WITH_TIMEOUT(!s.slice.slicing(), 30000);
    QVERIFY(s.slice.hasPlateResult(0));
    QVERIFY(!editor.hasStaleSliceResults());
  }

  void allFailedFollowMovedPlates()
  {
    Scene s;
    QVERIFY(s.prepare());
    QVERIFY(s.project.clonePlate(0));
    // Distinct errors: one range fails in apply, the other plate reaches
    // Print::validate with a layer thicker than its nozzle.
    QVERIFY(s.breakRange(0));
    auto &cfg = s.project.plateListMut()->plate(1)->config();
    cfg.set_key_value("nozzle_diameter", new Slic3r::ConfigOptionFloats{0.4});
    cfg.set_key_value("layer_height", new Slic3r::ConfigOptionFloat(0.5));
    QHash<int, quint64> signatures;
    for (int plate : {0, 1}) {
      QVERIFY(s.project.renamePlate(plate, QStringLiteral("bad-%1").arg(plate)));
      signatures.insert(s.project.platePrintIndex(plate), s.project.plateGeometrySignature(plate));
    }
    const auto names = s.project.plateNames();
    Gate gate(s.doctor);
    QVERIFY(s.slice.startSliceAllPlates({0, 1}));
    QTRY_COMPARE_WITH_TIMEOUT(s.failed.size(), 1, 30000);
    QCOMPARE(s.slice.sliceState(), SliceService::State::Error);
    QCOMPARE(s.plateFailed.size(), 2);
    QVERIFY(s.plateFailed.first().at(1) != s.plateFailed.last().at(1));
    QCOMPARE(s.published.size(), 0);
    QVERIFY(s.project.movePlate(0, 1));
    QVERIFY(gate.finish());
    QTRY_COMPARE_WITH_TIMEOUT(s.published.size(), 2, 10000);
    QCOMPARE(s.store->reportCount(), 2);
    for (const auto &failure : s.plateFailed) {
      const int oldPlate = failure.at(0).toInt();
      const int plate = 1 - oldPlate;
      const int key = s.project.platePrintIndex(plate);
      QVERIFY(signatures.contains(key));
      QCOMPARE(failure.at(2).toInt(), key);
      QCOMPARE(failure.at(3).toULongLong(), s.slice.sliceGeneration());
      const int row = s.store->reportAt(0).value("printIndex").toInt() == key ? 0 : 1;
      const auto card = s.store->reportAt(row);
      QCOMPARE(card.value("plateLabel").toString(), names.at(oldPlate));
      QVERIFY(failureCard(card, plate, key, signatures.take(key), failure.at(1).toString()));
      const auto before = card.value("before").toMap();
      QVERIFY(before.value("stale").toBool());
      bool excessiveHeight = false;
      for (const auto &finding : before.value("findings").toList())
        excessiveHeight |= finding.toMap().value("id") == "config.layer_height_exceeds_nozzle";
      QCOMPARE(excessiveHeight, oldPlate == 1);
    }
    QVERIFY(signatures.isEmpty());
    QVERIFY(s.project.deletePlate(0));
    QCOMPARE(s.store->reportCount(), 1);
    QCOMPARE(s.store->reportAt(0).value("printIndex").toInt(), s.project.platePrintIndex(0));
  }

  void supersededFailure_data()
  {
    QTest::addColumn<QString>("action");
    for (const char *action : {"cancel", "active-clear", "clear", "plate", "reports", "replace", "retry"})
      QTest::newRow(action) << QString::fromLatin1(action);
  }

  void clearReportsDuringSuccessfulSlice()
  {
    Scene s;
    QVERIFY(s.prepare());
    s.slice.startSlicePlate(0);
    QVERIFY(s.slice.slicing());
    s.store->clearReports();
    QTRY_VERIFY_WITH_TIMEOUT(!s.slice.slicing(), 30000);
    const auto first = s.slice.plateResultId(0);
    QVERIFY2(first, qPrintable(s.slice.statusLabel()));
    QVERIFY(QThreadPool::globalInstance()->waitForDone(30000));
    QCoreApplication::processEvents();
    QCOMPARE(s.published.size(), 0);
    QCOMPARE(s.store->reportCount(), 0);
    s.slice.startSlicePlate(0);
    QTRY_COMPARE_WITH_TIMEOUT(s.published.size(), 1, 30000);
    QVERIFY(s.slice.plateResultId(0) > first);
    QCOMPARE(s.store->reportAt(0).value("after").toMap().value("resultId").toULongLong(),
             s.slice.plateResultId(0));
  }

  void supersededFailure()
  {
    QFETCH(QString, action);
    Scene s;
    QVERIFY(s.prepare());
    QVERIFY(s.breakRange(0));
    Gate gate(s.doctor);
    s.slice.startSlicePlate(0);
    QVERIFY(s.slice.slicing());
    if (action == "cancel" || action == "active-clear") {
      if (action == "cancel")
        s.slice.cancelSlice();
      else
        s.slice.clearResults();
      QTRY_VERIFY_WITH_TIMEOUT(!s.slice.slicing(), 30000);
      QCOMPARE(s.plateFailed.size(), 0);
      QCOMPARE(s.slice.sliceState(), action == "cancel" ? SliceService::State::Cancelled
                                                        : SliceService::State::Idle);
    } else {
      QTRY_COMPARE_WITH_TIMEOUT(s.failed.size(), 1, 30000);
      QCOMPARE(s.plateFailed.size(), 1);
      QCOMPARE(s.store->reportCount(), 0);
      if (action == "clear")
        s.slice.clearResults();
      else if (action == "plate")
        s.slice.removePlateResult(0);
      else if (action == "reports")
        s.store->clearReports();
      else {
        if (action == "replace") {
          s.project.clearProject();
          QVERIFY(s.prepare());
        } else {
          s.project.rawModel()->objects.front()->layer_config_ranges.clear();
        }
        s.doctor->setPreflightFunctionForTest({});
        s.slice.startSlicePlate(0);
        QTRY_COMPARE_WITH_TIMEOUT(s.published.size(), 1, 60000);
        QVERIFY2(s.slice.hasPlateResult(0), qPrintable(s.slice.statusLabel()));
      }
    }
    QVERIFY(gate.finish());
    const bool retried = action == "replace" || action == "retry";
    QCOMPARE(s.published.size(), retried ? 1 : 0);
    QCOMPARE(s.store->reportCount(), retried ? 1 : 0);
    if (retried) {
      const auto card = s.store->reportAt(0);
      QCOMPARE(card.value("printIndex").toInt(), s.project.platePrintIndex(0));
      QVERIFY(card.value("failureNote").toString().isEmpty());
      QCOMPARE(card.value("after").toMap().value("resultId").toULongLong(), s.slice.plateResultId(0));
      QCOMPARE(card.value("before").toMap().value("geometrySignature").toULongLong(),
               s.project.plateGeometrySignature(0));
    }
  }

  void integerThresholdsOnRealGcode()
  {
    Scene s;
    QVERIFY(s.prepare(1)); // Sphere has downward faces above the bed contact band.
    auto &config = s.project.plateListMut()->plate(0)->config();
    config.set_key_value("support_threshold_angle", new Slic3r::ConfigOptionInt(30));
    config.set_key_value("nozzle_temperature_range_low", new Slic3r::ConfigOptionInts{190});
    config.set_key_value("nozzle_temperature_range_high", new Slic3r::ConfigOptionInts{220});
    config.set_key_value("machine_start_gcode", new Slic3r::ConfigOptionString(
        "M104 S230\nM104 S220\nM104 S190\nM104 S180\nM104 S0\nM104 S205\n"));
    s.slice.startSlicePlate(0);
    QVERIFY(s.slice.slicing());
    // A live edit after dispatch must not change this job's audit.
    config.set_key_value("nozzle_temperature_range_high", new Slic3r::ConfigOptionInts{245});
    QTRY_VERIFY_WITH_TIMEOUT(!s.slice.slicing(), 60000);
    QVERIFY2(s.slice.hasPlateResult(0), qPrintable(s.slice.statusLabel()));
    QTRY_COMPARE_WITH_TIMEOUT(s.published.size(), 1, 30000);
    const auto card = s.store->reportAt(0);
    const auto before = card.value("before").toMap();
    bool sawThreshold = false;
    for (const auto &finding : before.value("findings").toList()) {
      if (finding.toMap().value("id") != "geometry.unsupported_overhang")
        continue;
      for (const auto &metric : finding.toMap().value("metrics").toList()) {
        if (metric.toMap().value("name") == "threshold_deg") {
          QCOMPARE(metric.toMap().value("value").toDouble(), 31.0); // Upstream includes one degree.
          sawThreshold = true;
        }
      }
    }
    QVERIFY(sawThreshold);

    QFile file(s.slice.plateOutputPath(0));
    QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
    const auto lines = file.readAll().split('\n');
    const int start = lines.indexOf("M104 S230");
    QVERIFY(start >= 0);
    const auto findings = card.value("after").toMap().value("findings").toList();
    QMap<int, QString> judged;
    for (const auto &entry : findings) {
      const auto finding = entry.toMap();
      const auto code = finding.value("code").toString();
      if (code == "temp.over-material-max" || code == "temp.under-material-min") {
        QCOMPARE(finding.value("tool").toInt(), 0);
        judged.insert(finding.value("line").toInt(), code);
      }
    }
    QCOMPARE(judged.value(start + 1), QString("temp.over-material-max"));
    QCOMPARE(judged.value(start + 4), QString("temp.under-material-min"));
    for (int offset : {2, 3, 5, 6})
      QVERIFY(!judged.contains(start + offset));
  }
};

QTEST_MAIN(SliceFailureLifecycleTests)
#include "SliceFailureLifecycleTests.moc"
