// Include libslic3r headers BEFORE Qt so Qt's `emit` macro cannot collide
// with identifiers inside OrcaSlicer headers.
#include <libslic3r/GCode/GCodeProcessor.hpp>
#include <libslic3r/GCodeWriter.hpp>
#include <libslic3r/I18N.hpp>
#include <libslic3r/Model.hpp>
#include <libslic3r/Print.hpp>
#include <libslic3r/PrintConfig.hpp>
#include <libslic3r/Utils.hpp>

#include "SliceService.h"

#include "core/services/AppSettingsService.h"
#include "core/services/GCodeExportService.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceArtifactExtractor.h"
#include "core/services/SliceConfigBuilder.h"
#include "core/services/BeltCalibration.h"
#include "core/services/CalibrationSliceOverlay.h"
#include "core/util/LocalPath.h"
#include "core/util/RuntimeResources.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QStandardPaths>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QPromise>
#include <QScopeGuard>
#include <QPointer>
#include <QStringList>
#include <QThread>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <map>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace OWzx
{
// One private directory per request keeps plates of the same batch
// together. A user export placed beside a result must survive cleanup.
struct SliceWorkspace
{
  QTemporaryDir dir{QDir::temp().filePath(QStringLiteral("OWzx-slice-XXXXXX"))};

  ~SliceWorkspace()
  {
    dir.setAutoRemove(false);
    if (dir.isValid())
      QDir().rmdir(dir.path()); // empty directories only
  }
};

// Keep each plate file independently until the last reader drops it.
// Only the writer can construct this owner, never a path supplied by a user.
class SliceOutput final
{
public:
  SliceOutput(const std::shared_ptr<SliceWorkspace> &workspace, const QString &fileName)
      : workspace_(workspace), path_(workspace->dir.filePath(fileName)) {}

  const QString &path() const { return path_; }

  ~SliceOutput()
  {
    QFile::remove(path_);
  }

private:
  const std::shared_ptr<SliceWorkspace> workspace_;
  const QString path_;
};

struct SlicePlateJobOutput
{
  int targetResultKey = -1;
  PlateSliceResult result;
  QString errorText;
  QString validationWarningText;
  std::shared_ptr<PersistentSlice> persistentSlot;
  bool reusedPersistentPrint = false;
  std::shared_ptr<Slic3r::GCodeProcessorResult> processorResult;
  std::shared_ptr<PreviewRenderPackage> previewPackage;
};
} // namespace OWzx

namespace
{

// A cancellation belongs to exactly one snapshot. It remains effective
// before Print registration, during processing and after GUI delivery queues.
struct PlateCancellation
{
  std::atomic_bool cancelled{false};

  void cancel()
  {
    cancelled.store(true);
    // Print::cancel only sets an atomic flag. Pin the registration until
    // it returns so the worker cannot destroy the Print concurrently.
    QMutexLocker lock(&mutex);
    if (activePrint)
      activePrint->cancel();
  }

  void setPrint(Slic3r::Print *print)
  {
    QMutexLocker lock(&mutex);
    activePrint = print;
    if (print && cancelled.load())
      print->cancel();
  }

private:
  QMutex mutex;
  Slic3r::Print *activePrint = nullptr;
};

struct SlicePlateJobInput
{
  std::shared_ptr<PlateCancellation> cancellation = std::make_shared<PlateCancellation>();
  int targetPlateIndex = -1;
  int targetResultKey = -1;
  Slic3r::Vec3d plateOrigin = Slic3r::Vec3d::Zero();
  QString targetPlateLabel;
  QString outputStem;
  std::shared_ptr<OWzx::SliceWorkspace> workspace;
  std::unique_ptr<Slic3r::Model> modelForSlice;
  struct RangeFallback {
    Slic3r::ModelConfig config;
    Slic3r::ConfigOptionFloat *height = nullptr; // owned by config until swapped
  };
  std::map<Slic3r::ModelConfig *, RangeFallback> rangeFallbacks;
  std::shared_ptr<PersistentSlice> persistentSlot;
  bool reusedPersistentPrint = false;
  quint64 plateGeometrySignature = 0;
  OWzx::SliceConfigInputs configInputs;
  int calibMode = 0;
  double calibStart = 0.0;
  double calibEnd = 0.0;
  double calibStep = 0.0;
  bool calibPrintNumbers = false;
  int calibTestModel = 0;
  double calibFreqStartX = 0.0;
  double calibFreqEndX = 0.0;
  double calibFreqStartY = 0.0;
  double calibFreqEndY = 0.0;
  std::string calibShaperType;
  bool calibNozzleBasedResize = true;
  double calibVfaLayerHeight = 0;
  QList<double> calibSpeeds;
  QList<double> calibAccelerations;
  /// PA pattern auto-split: the run's stable logical-bed assignment. Empty
  /// (plates == 0) for every other mode and for the historical single-plate
  /// calibration dispatch, whose job self-arranges.
  OWzx::PaPatternPlan patternPlan;
  QString loadCachedDataDir;  // AU-slicedata: per-job cache root (empty=off)
  OWzx::PreviewPackOptions packOptions;
  bool buildPreviewPackage = true;
  // Batch 4A (gcode thumbnails): the plate's rendered thumbnail captured on
  // the GUI thread at job-build time. The engine's ThumbnailsGeneratorCallback
  // runs on this worker thread and must not touch GUI-owned PartPlate state,
  // so the implicitly-shared copy rides into the job (upstream passes a
  // render callback into export_gcode, BackgroundSlicingProcess.cpp:289-290).
  QImage plateThumbnail;
};

double filamentLengthMm(const QString &label)
{
  bool ok = false;
  const double val = label.left(label.indexOf(QLatin1Char(' '))).toDouble(&ok);
  return ok ? val * 1000.0 : 0.0;
}

// Print::validate translates before it formats and combines warnings.
// Keep the motion-limit messages discoverable by lupdate.
static constexpr const char *motionWarnings[] = {
    QT_TRANSLATE_NOOP("SlicerEngine", "Setting the jerk speed too low could lead to artifacts on curved surfaces"),
    QT_TRANSLATE_NOOP("SlicerEngine", "The jerk setting exceeds the printer's maximum jerk (machine_max_jerk_x/machine_max_jerk_y).\n"
                      "Orca will automatically cap the jerk speed to ensure it doesn't surpass the printer's capabilities.\n"
                      "You can adjust the maximum jerk setting in your printer's configuration to get higher speeds."),
    QT_TRANSLATE_NOOP("SlicerEngine", "Junction deviation setting exceeds the printer's maximum value (machine_max_junction_deviation).\n"
                      "Orca will automatically cap the junction deviation to ensure it doesn't surpass the printer's capabilities.\n"
                      "You can adjust the machine_max_junction_deviation value in your printer's configuration to get higher limits."),
    QT_TRANSLATE_NOOP("SlicerEngine", "The acceleration setting exceeds the printer's maximum acceleration (machine_max_acceleration_extruding).\n"
                      "Orca will automatically cap the acceleration speed to ensure it doesn't surpass the printer's capabilities.\n"
                      "You can adjust the machine_max_acceleration_extruding value in your printer's configuration to get higher speeds."),
    QT_TRANSLATE_NOOP("SlicerEngine", "The travel acceleration setting exceeds the printer's maximum travel acceleration (machine_max_acceleration_travel).\n"
                      "Orca will automatically cap the travel acceleration speed to ensure it doesn't surpass the printer's capabilities.\n"
                      "You can adjust the machine_max_acceleration_travel value in your printer's configuration to get higher speeds."),
};

static std::string translateEngineMessage(const char *source)
{
  // Preserve complete motion-limit source keys across the worker boundary.
  // Other engine strings may be format templates and must be translated here.
  for (const char *key : motionWarnings)
    if (qstrcmp(source, key) == 0)
      return source;
  return QCoreApplication::translate("SlicerEngine", source).toStdString();
}

void initSlic3rPathsOnGuiThread()
{
  const QString tempDir = QDir::tempPath();
  Slic3r::set_temporary_dir(tempDir.toStdString());
  Slic3r::set_data_dir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation).toStdString());
  Slic3r::set_resources_dir(OWzx::runtimeResources().absolutePath().toStdString());
}

// Upstream libslic3r holds process-global mutable static state (e.g.
// Slic3r::Extruder::m_share_E and m_share_retracted) mutated without locks
// during Print::_make_skirt() and Print::export_gcode(). Serialize the
// libslic3r critical section so each plate runs with uncontended internal TBB
// threads and zero data races, while post-slice preview building overlaps.
std::mutex &slic3rEngineMutex()
{
  static std::mutex mutex;
  return mutex;
}

OWzx::SlicePlateJobOutput executePlateSliceJob(
    SlicePlateJobInput &job,
    const std::function<void(int, const QString &)> &progressCb,
    const std::function<void(const QString &, bool)> &stepWarningCb)
{
  OWzx::SlicePlateJobOutput out;
  out.targetResultKey = job.targetResultKey;
  out.reusedPersistentPrint = job.reusedPersistentPrint;
  auto &result = out.result;
  result.source = int(SliceService::ResultSource::ModelSlice);
  result.calibration = job.calibMode != 0;
  const auto timeline = std::make_shared<std::vector<SliceStepTiming>>();
  result.stepTimeline = timeline;
  auto artifacts = std::make_shared<PlateSliceArtifacts>();
  result.artifacts = artifacts;

  try {
    if (job.cancellation->cancelled.load())
      throw std::runtime_error("Slicing cancelled");

    std::unique_lock<std::mutex> engineLock(slic3rEngineMutex());
    if (job.cancellation->cancelled.load())
      throw std::runtime_error("Slicing cancelled");

    const auto stepRecorder = std::make_shared<OWzx::StepTimelineRecorder>(timeline);
    // One locked throttle per job (see SliceProgressThrottle): the engine's
    // per-object parallel steps invoke set_status -- and this gate --
    // concurrently from several TBB workers. accept() is a leaf; the
    // emission goes out only after it returns, so no product or engine lock
    // is ever taken while the throttle mutex is held.
    const auto throttle = std::make_shared<SliceProgressThrottle>();

    auto emitThrottledProgress = [&](int p, const QString &label) {
      if (!progressCb)
        return;
      if (throttle->accept(p, label))
        progressCb(p, label);
    };

    auto notify = [&](const char *stepKey, int progress, const QString &label) {
      stepRecorder->record(QString::fromLatin1(stepKey), label, progress);
      emitThrottledProgress(progress, label);
    };

    if (job.persistentSlot && !job.persistentSlot->print)
      job.persistentSlot.reset();
    if (!job.persistentSlot) {
      job.persistentSlot = std::make_shared<PersistentSlice>();
      job.persistentSlot->model = std::move(job.modelForSlice);
      job.persistentSlot->print = std::make_unique<Slic3r::Print>();
      job.persistentSlot->geometrySignature = job.plateGeometrySignature;
    } else if (job.modelForSlice) {
      job.persistentSlot->model = std::move(job.modelForSlice);
      job.persistentSlot->geometrySignature = job.plateGeometrySignature;
    }

    Slic3r::Model *modelForSlicePtr = job.persistentSlot->model.get();
    Slic3r::Print &print = *job.persistentSlot->print;
    job.cancellation->setPrint(&print);
    const auto unregister = qScopeGuard([&] { job.cancellation->setPrint(nullptr); });
    if (job.targetPlateIndex >= 0)
      print.set_plate_index(job.targetPlateIndex);
    print.set_plate_origin(job.plateOrigin);
    print.is_BBL_printer() = job.configInputs.isBblPrinter;
    if (modelForSlicePtr)
      modelForSlicePtr->curr_plate_index = job.targetPlateIndex >= 0 ? job.targetPlateIndex : 0;

    notify("model_prep", 2, QObject::tr("Preparing current plate model"));
    if (!modelForSlicePtr || modelForSlicePtr->objects.empty())
      throw std::runtime_error("Current plate has no sliceable objects");
    {
      int totalVolumes = 0;
      for (const auto *obj : modelForSlicePtr->objects) {
        if (obj)
          totalVolumes += int(obj->volumes.size());
      }
      if (totalVolumes == 0)
        throw std::runtime_error("cloned model has 0 volumes (mesh data missing)");
    }

    notify("config_prep", 10, QObject::tr("Preparing slice parameters"));
    Slic3r::DynamicPrintConfig config =
        OWzx::SliceConfigBuilder::buildSlicePrintConfig(job.configInputs);

    auto printStatusCb = [&](const Slic3r::PrintBase::SlicingStatus &st) {
      if (!st.text.empty()) {
        stepRecorder->record(OWzx::SliceArtifactExtractor::stepKeyForEngineText(st.text),
                             QString::fromStdString(st.text),
                             st.percent);
      }
      if (st.flags & (Slic3r::PrintBase::SlicingStatus::UPDATE_PRINT_STEP_WARNINGS
                      | Slic3r::PrintBase::SlicingStatus::UPDATE_PRINT_OBJECT_STEP_WARNINGS)) {
        if (st.text.empty())
          return;
        const QString message = QString::fromStdString(st.text);
        // v2.5.3 collision volumes (B2): the engine's CRITICAL step warnings
        // (e.g. GCode.cpp:3084 "A G-code move intersects a collision
        // volume...") are serious by definition — the upstream UI shows them
        // as errors, not advisory text. The two legacy notification types
        // keep their historical serious mapping.
        const bool serious =
            st.warning_level == Slic3r::PrintStateBase::WarningLevel::CRITICAL
            || st.message_type == Slic3r::PrintStateBase::SlicingNotificationType::SlicingReplaceInitEmptyLayers
            || st.message_type == Slic3r::PrintStateBase::SlicingNotificationType::SlicingEmptyGcodeLayers;
        if (stepWarningCb)
          stepWarningCb(message, serious);
        return;
      }
      const int p = qBound(0, st.percent, 100);
      const QString label = st.text.empty() ? QObject::tr("Slicing") : QString::fromStdString(st.text);
      emitThrottledProgress(p, label);
    };
    print.set_status_callback(printStatusCb);

    notify("param_apply", 18, QObject::tr("Applying slice parameters"));
    // WP4: the calibration params must exist before print.apply so the
    // job-scoped generation-time overlay (upstream Plater.cpp:17916-18118)
    // receives the exact job's Calib_Params and can rewrite the job-local
    // config / cloned model without touching ConfigViewModel or presets.
    Slic3r::Calib_Params cp;
    cp.mode = static_cast<Slic3r::CalibMode>(job.calibMode);
    if (job.calibMode != 0) {
      cp.start = job.calibStart;
      cp.end = job.calibEnd;
      cp.step = job.calibStep;
      cp.print_numbers = job.calibPrintNumbers;
      cp.test_model = job.calibTestModel;
      cp.freqStartX = job.calibFreqStartX;
      cp.freqEndX = job.calibFreqEndX;
      cp.freqStartY = job.calibFreqStartY;
      cp.freqEndY = job.calibFreqEndY;
      // RepRapFirmware's M593 is global. A hidden Y value retained from
      // a previous two-axis printer must not override X (calib_dlg.cpp:1536).
      if ((cp.mode == Slic3r::CalibMode::Calib_Input_shaping_freq
           || cp.mode == Slic3r::CalibMode::Calib_Input_shaping_damp)
          && config.opt_enum<Slic3r::GCodeFlavor>("gcode_flavor") == Slic3r::gcfRepRapFirmware) {
        cp.freqStartY = cp.freqStartX;
        cp.freqEndY = cp.freqEndX;
      }
      cp.shaper_type = job.calibShaperType;
      cp.nozzle_based_resize = job.calibNozzleBasedResize;
      cp.vfa_layer_height = job.calibVfaLayerHeight;
      if (cp.mode == Slic3r::CalibMode::Calib_PA_Pattern) {
        // The overlay writes pattern G-code before _do_export initializes
        // these engine flags. Use this job's dialect under slic3rEngineMutex.
        Slic3r::GCodeWriter::full_gcode_comment = config.opt_bool("gcode_comments");
        Slic3r::GCodeProcessor::s_IsBBLPrinter = job.configInputs.isBblPrinter;
        cp.speeds.assign(job.calibSpeeds.cbegin(), job.calibSpeeds.cend());
        cp.accelerations.assign(job.calibAccelerations.cbegin(), job.calibAccelerations.cend());
      }
      // The PA pattern overlay consumes the run's stable logical-bed
      // assignment (upstream Plater.cpp:17059-17077); the project plate
      // index IS the ordinal of an auto-split calibration run. Without a
      // plan the job self-arranges (historical single-plate path).
      OWzx::CalibrationSliceOverlay::apply(config, *modelForSlicePtr, cp, job.plateOrigin.head<2>(),
                                           job.configInputs.isBblPrinter, job.targetPlateIndex,
                                           job.patternPlan.plates > 0 ? &job.patternPlan : nullptr);
      OWzx::applyBeltCalibration(config, *modelForSlicePtr, cp, job.plateOrigin.head<2>());
    }
    // Print::apply already builds layer ranges. A non-positive layer height
    // can stall it before the subsequent geometry validation is reached.
    const auto errors = config.validate();
    if (!errors.empty()) {
      const auto &[key, reason] = *errors.begin();
      throw std::runtime_error(key + ": " + reason);
    }
    {
      // Slicing.cpp:258 reads layer_height unconditionally, even for a
      // range imported with only other overrides. Print::apply copies the
      // ranges. Restore the reusable input so the next job inherits anew.
      const auto restore = qScopeGuard([&] {
        for (auto &[range, fallback] : job.rangeFallbacks)
          if (!fallback.height)
            std::swap(*range, fallback.config);
      });
      for (auto *object : modelForSlicePtr->objects) {
        if (!object || object->layer_config_ranges.empty())
          continue;
        const auto *base = object->config.option("layer_height");
        if (!base)
          base = config.option("layer_height");
        for (auto &[bounds, range] : object->layer_config_ranges) {
          const auto *option = range.option("layer_height");
          const auto *effective = option ? option : base;
          const double height = effective ? effective->getFloat() : 0.0;
          if (!std::isfinite(height) || height <= 0.0)
            throw std::runtime_error("layer_height: height range requires a finite positive layer height");
          if (!option) {
            const auto it = job.rangeFallbacks.find(&range);
            if (it == job.rangeFallbacks.end())
              throw std::runtime_error("layer_height: unprepared height range");
            auto &fallback = it->second;
            fallback.height->value = height;
            std::swap(range, fallback.config);
            fallback.height = nullptr;
          }
        }
      }
      print.apply(*modelForSlicePtr, config);
    }

    if (job.calibMode != 0) {
      // Overhang provini switch temperatures via discrete custom G-code.
      if (!(cp.mode == Slic3r::CalibMode::Calib_Temp_Tower && cp.test_model >= 1
            && config.opt_bool("belt_printer")))
        print.set_calib_params(cp);
      job.persistentSlot->calibParamsApplied = true;
    }

    if (job.cancellation->cancelled.load()) {
      print.cancel();
      throw std::runtime_error("Slicing cancelled");
    }

    {
      std::vector<Slic3r::StringObjectException> validationWarnings;
      Slic3r::Polygons collisionPolygons;
      std::vector<std::pair<Slic3r::Polygon, float>> heightPolygons;
      stepRecorder->record(QStringLiteral("validate"),
                           QObject::tr("Pre-slice validation"), 24);
      Slic3r::StringObjectException validationError = print.validate(
          &validationWarnings, &collisionPolygons, &heightPolygons);
      artifacts->clearance =
          OWzx::SliceArtifactExtractor::packSequentialClearance(collisionPolygons, heightPolygons);
      if (!validationError.string.empty())
        throw std::runtime_error("Slice validation failed: " + validationError.string
            + (validationError.opt_key.empty() ? "" : " [" + validationError.opt_key + "]"));
      QString validationWarningJoined;
      for (const Slic3r::StringObjectException &warning : validationWarnings) {
        if (warning.string.empty())
          continue;
        if (!validationWarningJoined.isEmpty())
          validationWarningJoined += QLatin1Char('\n');
        validationWarningJoined += QString::fromUtf8(warning.string.c_str());
      }
      out.validationWarningText = validationWarningJoined;
    }

    notify("validate", 25, QObject::tr("Running slice"));
    // AU-slicedata: cached layers -> toolpaths only (upstream
    // OrcaSlicer.cpp load_slicedata branch); any load failure falls back
    // to a normal slice of the current model/config.
    bool usedCachedData = false;
    if (!job.loadCachedDataDir.isEmpty() && job.calibMode == 0)
    {
      const std::string plateDir =
          QDir(job.loadCachedDataDir)
              .filePath(QString::number(job.targetPlateIndex + 1))
              .toStdString();
      if (print.load_cached_data(plateDir) == 0)
      {
        print.process(nullptr, true);
        usedCachedData = true;
      }
      else if (stepWarningCb)
      {
        stepWarningCb(QObject::tr("Cached slice data not usable — slicing normally"), false);
      }
      if (!usedCachedData)
      {
        // load_cached_data clears layers before parsing; a failed load
        // leaves partial state behind on a reused slot (steps still DONE).
        // Rebuild the slot's Print in place and re-apply so the fallback
        // slice runs from scratch — upstream's fresh-Print CLI path never
        // hits this (its fallback process() starts from a clean Print).
        Slic3r::Print *printStorage = job.persistentSlot->print.get();
        job.cancellation->setPrint(nullptr);
        printStorage->~Print();
        new (printStorage) Slic3r::Print();
        job.cancellation->setPrint(printStorage);
        if (job.targetPlateIndex >= 0)
          print.set_plate_index(job.targetPlateIndex);
        print.set_plate_origin(job.plateOrigin);
        print.set_status_callback(printStatusCb);
        print.apply(*modelForSlicePtr, config);
      }
    }
    if (!usedCachedData)
      print.process();
    if (job.cancellation->cancelled.load()) {
      print.cancel();
      throw std::runtime_error("Slicing cancelled");
    }

    auto processorResult = std::make_shared<Slic3r::GCodeProcessorResult>();
    const QString fileName = QStringLiteral("%1_p%2_%3.gcode")
                                 .arg(job.outputStem)
                                 .arg(job.targetResultKey >= 0 ? job.targetResultKey : 0)
                                 .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz")));
    auto output = std::make_shared<OWzx::SliceOutput>(job.workspace, fileName);
    // GCode.cpp stages the engine write next to the target before rename.
    const auto discardPartial = qScopeGuard([&] {
      QFile::remove(output->path() + QStringLiteral(".tmp"));
    });
    // Batch 4A (gcode thumbnails): the callback backs the engine's thumbnail
    // writer with the plate's rendered thumbnail. The engine drives the whole
    // pipeline itself: it parses `thumbnails` from the resolved config
    // (GCode.cpp _do_export -> make_and_check_thumbnail_list), requests each
    // configured WxH through this callback, compresses (PNG/JPG/QOI/BTT/ColPic)
    // and writes the `; thumbnail begin/end` blocks + base64 payload. A null
    // thumbnail (never captured) yields invalid ThumbnailData entries the
    // engine skips, so the export degrades to the pre-4A no-thumbnail shape.
    const Slic3r::ThumbnailsGeneratorCallback thumbnailCb =
        [plateThumb = job.plateThumbnail](const Slic3r::ThumbnailsParams &params) {
          if (plateThumb.isNull())
            return Slic3r::ThumbnailsList{};
          return OWzx::SliceArtifactExtractor::thumbnailsFromImage(
              plateThumb, params.sizes);
        };
    const std::string generated = print.export_gcode(output->path().toStdString(), processorResult.get(), thumbnailCb);
    result.outputPath = QString::fromStdString(generated);
    if (result.outputPath != output->path())
      throw std::runtime_error("Unexpected slice output path");
    result.outputOwner = output;

    const OWzx::SliceResultSummary summary =
        OWzx::SliceArtifactExtractor::extractResultSummary(print, *processorResult);
    result.estimatedTimeLabel = summary.estimatedTimeLabel;
    result.stealthTimeLabel = summary.stealthTimeLabel;
    result.resultWeightLabel = summary.resultWeightLabel;
    result.resultFilamentLabel = summary.resultFilamentLabel;
    result.resultCostLabel = summary.resultCostLabel;
    result.resultLayerCount = summary.layerCount;
    result.totalFilamentMm = filamentLengthMm(result.resultFilamentLabel);
    result.wipeTowerWeightG = summary.wipeTowerWeightG;
    result.flushWeightG = summary.flushWeightG;
    result.totalToolchanges = summary.totalToolchanges;
    result.perExtruderLengthMm = summary.perExtruderLengthMm;
    result.perExtruderWeightG = summary.perExtruderWeightG;
    // Batch 4A (slice_info): capture the slice_info.config payload while both
    // Print and GCodeProcessorResult are alive in the worker (upstream
    // PartPlateList::store_to_3mf_structure reads the same pair at export
    // time; here the export happens after the worker is gone, so the capture
    // must ride out with the result).
    result.sliceInfo = std::make_shared<const OWzx::PlateSliceExportInfo>(
        OWzx::SliceArtifactExtractor::extractSliceInfo(print, *processorResult));
    const int targetPlateIndex = job.targetPlateIndex;
    artifacts->wipeTower =
        OWzx::SliceArtifactExtractor::extractWipeTowerGeometry(print, targetPlateIndex);
    artifacts->filamentMap =
        OWzx::SliceArtifactExtractor::extractFilamentMap(print);

    stepRecorder->record(QLatin1String(OWzx::kStepTimelineDoneKey),
                         QObject::tr("Slice worker finished"), 100);
    engineLock.unlock();

    if (job.cancellation->cancelled.load())
      return out;

    if (job.buildPreviewPackage && !processorResult->moves.empty()) {
      // Same resolved config the slice ran with -> printable_height for the
      // upstream contained_in_bed toolpath check (BuildVolume::all_paths_inside).
      double printableHeightMm = 0.0;
      if (const Slic3r::ConfigOption *heightOption = config.option("printable_height"))
        printableHeightMm = double(heightOption->getFloat());
      OWzx::PreviewBedContext bed;
      if (const auto *area = config.option<Slic3r::ConfigOptionPoints>("printable_area", false)) {
        bed.polygonMm.reserve(qsizetype(area->values.size()));
        for (const auto &pt : area->values)
          bed.polygonMm.append(QPointF(pt.x() + job.plateOrigin.x(), pt.y() + job.plateOrigin.y()));
      }
      bed.maxPrintHeightMm = printableHeightMm;
      // Ghost-shell raft offset: upstream load_shells raises each object's
      // shell volume by its SlicingParameters::object_print_z_min when a raft
      // is present (GCodeViewer.cpp:3146-3155). The plate-wide shell offset
      // is the tallest object's raft height (per-object offsets need a
      // source-object -> PrintObject mapping the preview scene does not carry).
      for (const Slic3r::PrintObject *obj : print.objects())
        bed.shellZOffsetMm = std::max(bed.shellZOffsetMm,
                                      obj->slicing_parameters().object_print_z_min);
      out.previewPackage = OWzx::PreviewGeometryBuilder::buildFromProcessorResult(
          *processorResult, result.outputPath, job.packOptions, bed);
      processorResult.reset();
    } else if (!processorResult->moves.empty()) {
      out.processorResult = std::move(processorResult);
    }

    // The status callback captures job-local references. Never leave it
    // attached to a Print handed back to the persistent cache.
    print.set_status_default();
    out.persistentSlot = std::move(job.persistentSlot);
  } catch (const std::exception &ex) {
    out.errorText = QString::fromUtf8(ex.what());
  } catch (...) {
    out.errorText = QObject::tr("Slicing failed");
  }
  return out;
}

} // namespace

// GUI-thread request state. Workers only own their individual cancellation
// and immutable job inputs. Retain all keys until the last callback so a
// later invalidation can also remove an earlier success from the batch tally.
struct SliceService::SliceRequest
{
  quint64 generation = 0;
  bool batch = false;
  bool cancelled = false;
  /// Calibration multi-plate run (startCalibrationPlates): the sweep is one
  /// unit - a failed or cancelled run leaves no per-plate results behind.
  bool calibrationPlates = false;
  int remaining = 0;
  QString firstError;
  QHash<int, std::shared_ptr<PlateCancellation>> plates;
  std::map<int, OWzx::SlicePlateJobOutput> pendingCalibrationResults;

  void cancel()
  {
    cancelled = true;
    for (const auto &plate : std::as_const(plates))
      plate->cancel();
  }
};

SliceService::SliceService(ProjectService *projectService, QObject *parent)
    : QObject(parent), projectService_(projectService)
{
  // Install once before slicing. The callback resolves the active Qt
  // catalog on each call and never retains a UI or service instance.
  static std::once_flag translation;
  std::call_once(translation, Slic3r::I18N::set_translate_callback, translateEngineMessage);

  if (projectService_)
  {
    connect(projectService_, &ProjectService::plateRemoved, this, [this](int printIndex) {
      releasePersistentSlice(printIndex);
      invalidatePlateKey(printIndex);
    });
  }
}

SliceService::~SliceService()
{
  if (activeRequest_)
    activeRequest_->cancel();
  if (activeExportCancelFlag_)
    activeExportCancelFlag_->store(true);

  for (QFuture<void> &f : sliceFutures_)
    f.waitForFinished();
  exportAllFuture_.waitForFinished();
  exportCopyFuture_.waitForFinished();
}

QString SliceService::translatedValidationWarning(QString source)
{
  for (const char *key : motionWarnings) {
    const QString original = QString::fromUtf8(key);
    if (source.contains(original))
      source.replace(original, QCoreApplication::translate("SlicerEngine", key));
  }
  return source;
}

void SliceService::publishPlateArtifacts()
{
  const int key = activeResultKey_;
  const quint64 generation = sliceGeneration_;
  const auto *result = activeResult();
  const auto artifacts = result ? result->artifacts : nullptr;
  const PlateSliceArtifacts empty;
  const auto &data = artifacts ? *artifacts : empty;
  emit wipeTowerGeometryReady(data.wipeTower);
  if (generation == sliceGeneration_ && key == activeResultKey_)
    emit filamentMapReady(data.filamentMap);
  if (generation == sliceGeneration_ && key == activeResultKey_)
    emit sequentialPrintClearanceReady(data.clearance);
}

int SliceService::persistentSliceCount() const { return int(persistentSlices_.size()); }
qint64 SliceService::persistentSliceReuseCount() const { return persistentSliceReuseCount_; }
qint64 SliceService::persistentSliceRebuildCount() const { return persistentSliceRebuildCount_; }

int SliceService::progress() const { return progress_; }
bool SliceService::slicing() const { return bool(activeRequest_); }
bool SliceService::canSwitchPlate() const { return !slicing(); }

void SliceService::setDomainResultValid(int plateIndex, bool valid)
{
  if (projectService_)
    projectService_->setPlateSliceResultValid(plateIndex, valid);
}

void SliceService::setAllDomainResultsValid(bool valid)
{
  if (projectService_)
    projectService_->setAllSliceResultsValid(valid);
}

QString SliceService::statusLabel() const { return statusLabel_; }

int SliceService::resultKeyForPlateIndex(int plateIndex) const
{
  return projectService_ ? projectService_->platePrintIndex(plateIndex) : plateIndex;
}

int SliceService::plateIndexForResultKey(int resultKey) const
{
  return projectService_ ? projectService_->plateIndexForPrintIndex(resultKey) : resultKey;
}

QList<int> SliceService::activeSlicePlateIndices() const
{
  QList<int> indices;
  if (!activeRequest_)
    return indices;
  const auto &plates = activeRequest_->plates;
  indices.reserve(plates.size());
  for (auto it = plates.cbegin(); it != plates.cend(); ++it) {
    const int index = plateIndexForResultKey(it.key());
    if (index >= 0)
      indices.append(index);
  }
  std::sort(indices.begin(), indices.end());
  return indices;
}

const PlateSliceResult *SliceService::resultForPlateIndex(int plateIndex) const
{
  const auto it = plateResults_.constFind(resultKeyForPlateIndex(plateIndex));
  return it == plateResults_.constEnd() ? nullptr : &it.value();
}

quint64 SliceService::plateResultId(int plateIndex) const
{
  const auto *result = resultForPlateIndex(plateIndex);
  return result ? result->resultId : 0;
}

const PlateSliceResult *SliceService::activeResult() const
{
  const auto it = plateResults_.constFind(activeResultKey_);
  return it == plateResults_.constEnd() ? nullptr : &it.value();
}

int SliceService::resultPlateIndex() const
{
  return plateIndexForResultKey(activeResultKey_);
}

QString SliceService::resultPlateLabel() const
{
  const int index = resultPlateIndex();
  if (!projectService_ || index < 0)
    return {};
  const QString name = projectService_->plateNames().value(index);
  return name.isEmpty() ? QObject::tr("Plate %1").arg(index + 1) : name;
}

std::shared_ptr<const OWzx::SliceOutput> SliceService::retainOutput(const QString &path) const
{
  if (!path.isEmpty()) {
    for (const auto &result : plateResults_) {
      if (result.outputOwner && (result.outputPath == path || QFileInfo(result.outputPath) == QFileInfo(path)))
        return result.outputOwner;
    }
  }
  return {};
}

QString SliceService::outputPath() const
{
  const auto *result = activeResult();
  return result ? result->outputPath : QString{};
}

QString SliceService::estimatedTimeLabel() const
{
  const auto *result = activeResult();
  return result ? result->estimatedTimeLabel : QString{};
}

QString SliceService::resultWeightLabel() const
{
  const auto *result = activeResult();
  return result ? result->resultWeightLabel : QString{};
}

QString SliceService::resultFilamentLabel() const
{
  const auto *result = activeResult();
  return result ? result->resultFilamentLabel : QString{};
}

int SliceService::resultLayerCount() const
{
  const auto *result = activeResult();
  return result ? result->resultLayerCount : 0;
}

QString SliceService::resultCostLabel() const
{
  const auto *result = activeResult();
  return result ? result->resultCostLabel : QString{};
}

double SliceService::resultTotalFilamentMm() const
{
  const auto *result = activeResult();
  return result ? result->totalFilamentMm : 0.0;
}

std::vector<SliceStepTiming> SliceService::sliceStepTimeline() const
{
  return plateStepTimeline(plateIndexForResultKey(lastProfileKey_));
}

std::vector<SliceStepTiming> SliceService::plateStepTimeline(int plateIndex) const
{
  const auto *result = resultForPlateIndex(plateIndex);
  return result && result->stepTimeline ? *result->stepTimeline : std::vector<SliceStepTiming>{};
}

void SliceService::setActiveResultKey(int resultKey)
{
  if (activeResultKey_ != resultKey || resultKey < 0)
    activeProcessorResult_.reset();
  activeResultKey_ = resultKey;
}

void SliceService::resetResults(bool preservePrints)
{
  ++sliceGeneration_;
  if (activeRequest_)
    activeRequest_->cancel();

  setActiveResultKey(-1);
  lastProfileKey_ = -1;
  progress_ = 0;
  sliceState_ = State::Idle;
  statusLabel_ = QStringLiteral("Waiting to slice");
  lastSliceOutcome_ = {};
  plateResults_.clear();
  previewCache_.clear();
  if (!preservePrints)
    persistentSlices_.clear();
  setAllDomainResultsValid(false);
  publishPlateArtifacts();
  emit progressChanged();
  emit resultChanged();
  emit sliceResultCleared();
  emit stateChanged();
  emit sliceStateChanged();
}

void SliceService::clearResults()
{
  resetResults(false);
}

void SliceService::invalidateResultsPreservePrints(int targetPlateIndex)
{
  if (targetPlateIndex >= 0)
    removePlateResult(targetPlateIndex);
  else
    resetResults(true);
}

void SliceService::setMergedPresetConfig(const QHash<QString, QVariant> &config)
{
  mergedPresetConfig_ = config;
}

void SliceService::setFilamentSlots(const QStringList &presetNames,
                                    const QList<QHash<QString, QVariant>> &presetValues,
                                    const QStringList &colours)
{
  filamentSlotNames_ = presetNames;
  filamentSlotValues_ = presetValues;
  filamentSlotColours_ = colours;
}

void SliceService::setMixedFilamentConfig(const QHash<QString, QVariant> &mixedConfig)
{
  // Keep the project mixed keys with the slot snapshot for every plate.
  mixedFilamentConfig_ = mixedConfig;
}

SequentialPrintClearance SliceService::packSequentialClearance(
    const Slic3r::Polygons &collision,
    const std::vector<std::pair<Slic3r::Polygon, float>> &height)
{
  return OWzx::SliceArtifactExtractor::packSequentialClearance(collision, height);
}

Slic3r::DynamicPrintConfig SliceService::makeResolvedPlateConfig(
    const QHash<QString, QVariant> &mergedPreset,
    const Slic3r::DynamicPrintConfig *plateCfg)
{
  return OWzx::SliceConfigBuilder::makeResolvedPlateConfig(mergedPreset, plateCfg);
}

void SliceService::failSliceStart(const QString &message)
{
  calibConfig_ = {};
  sliceState_ = State::Error;
  statusLabel_ = message;
  qWarning("[SliceService] slice failed reason=%s", qPrintable(message));
  emit progressChanged();
  emit stateChanged();
  emit sliceStateChanged();
  emit sliceFailed(message);
}

void SliceService::startSlice(const QString &projectName)
{
  Q_UNUSED(projectName);
  startCurrentPlate({});
}

void SliceService::startCurrentPlate(const OWzx::CalibrationMaterial &material)
{
  if (slicing() || exportActive_) {
    // A rejected dispatch must not arm the next ordinary slice.
    calibConfig_ = {};
    return;
  }
  if (preSliceHook_)
    preSliceHook_();
  if (!projectService_ || !projectService_->currentPlateCanSlice())
  {
    failSliceStart(QStringLiteral("Current plate is outside the printable area"));
    return;
  }
  startSliceJobs({projectService_->currentPlateIndex()}, false, material);
}

void SliceService::startCalibrationPlates(const QList<int> &plateIndices,
                                          const OWzx::CalibrationMaterial &material,
                                          const OWzx::PaPatternPlan &patternPlan)
{
  if (slicing() || exportActive_ || !projectService_) {
    // A rejected dispatch must not arm the next ordinary slice.
    calibConfig_ = {};
    return;
  }
  if (preSliceHook_)
    preSliceHook_();
  // The params were armed by setCalibParams; a dispatch without them is a
  // caller bug, not a sliceable job.
  if (calibConfig_.mode == 0) {
    failSliceStart(QStringLiteral("Calibration slice unavailable"));
    return;
  }
  // The calibration run is one unit: dropping a requested plate would slice
  // a partial sweep, and a plan that does not cover the plate list would
  // mis-assign combinations. Both fail the dispatch closed.
  QList<int> plates;
  for (int idx : plateIndices)
    if (idx >= 0 && !plates.contains(idx) && projectService_->isPlateReadyForSlice(idx))
      plates.append(idx);
  int maxPlate = -1;
  for (int idx : plates)
    maxPlate = std::max(maxPlate, idx);
  const bool patternRun = calibConfig_.mode == int(Slic3r::CalibMode::Calib_PA_Pattern);
  if (plates.isEmpty() || plates.size() != plateIndices.size()
      || (patternRun && (patternPlan.plates <= 0 || maxPlate >= patternPlan.plates))) {
    calibConfig_ = {};
    failSliceStart(QStringLiteral("Selected plate is outside the printable area"));
    return;
  }
  // Batch request semantics (per-plate signals + sliceAllCompleted) with the
  // armed calibration params intact: the Slice-All batch path deliberately
  // strips them, this calibration dispatch must not.
  startSliceJobs(plates, /*batch=*/true, material, /*keepCalibParams=*/true, patternPlan);
}

OWzx::PaPatternPlan SliceService::planCalibrationPatternPlates(const Slic3r::Calib_Params &params,
                                                               const OWzx::CalibrationMaterial &material) const
{
  if (!projectService_)
    return {};
  // Assemble exactly the job-local config a calibration slice would build
  // (PA pattern mode, material override included, plate 0), then ask the
  // overlay for the stable logical-bed assignment. The plan travels to every
  // plate job of the run, so the slice worker never re-arranges and the
  // executed per-plate subsets cannot drift from the plan.
  OWzx::SliceConfigInputs inputs;
  fillCalibrationConfigInputs(inputs, 0, material, /*calibrationMode=*/true);
  const Slic3r::DynamicPrintConfig resolved = OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs);
  try {
    return OWzx::CalibrationSliceOverlay::planPaPattern(resolved, params, inputs.isBblPrinter);
  } catch (const std::exception &) {
    // Invalid inputs stay on the real slice path, which reports the exact
    // error through sliceFailed; planning only reports "no fit".
    return {};
  }
}

void SliceService::fillCalibrationConfigInputs(OWzx::SliceConfigInputs &inputs, int plateIndex,
                                               const OWzx::CalibrationMaterial &material,
                                               bool calibrationMode) const
{
  inputs.bedPoints = bedShape_;
  if (inputs.bedPoints.isEmpty() && appSettings_) {
    const QSizeF bedSize = appSettings_->bedSize();
    inputs.bedPoints = {
        QPointF(0, 0),
        QPointF(bedSize.width(), 0),
        QPointF(bedSize.width(), bedSize.height()),
        QPointF(0, bedSize.height()),
    };
  }
  const bool singleMaterial = calibrationMode && !material.name.isEmpty();
  if (singleMaterial) {
    inputs.mergedPresetConfig = material.merged;
    inputs.filamentSlotNames = QStringList{material.name};
    inputs.filamentSlotValues = {material.filament};
    inputs.filamentSlotColours = QStringList{material.colour};
  } else {
    inputs.mergedPresetConfig = mergedPresetConfig_;
    inputs.filamentSlotNames = filamentSlotNames_;
    inputs.filamentSlotValues = filamentSlotValues_;
    inputs.filamentSlotColours = filamentSlotColours_;
    inputs.mixedFilamentConfig = mixedFilamentConfig_;
  }
  {
    const QString vendor = inputs.mergedPresetConfig.value(QStringLiteral("printer_settings_id")).toString()
        + QLatin1Char(' ')
        + inputs.mergedPresetConfig.value(QStringLiteral("printer_model")).toString();
    inputs.isBblPrinter = vendor.contains(QLatin1String("Bambu Lab"), Qt::CaseInsensitive)
        || vendor.contains(QLatin1String("BBL"), Qt::CaseInsensitive);
  }
  if (!singleMaterial) {
    if (const Slic3r::DynamicPrintConfig *plateCfg = projectService_->plateDynamicConfig(plateIndex)) {
      if (!plateCfg->empty())
        inputs.plateDynamicConfig = *plateCfg;
    }
    inputs.plateFilamentMapMode = projectService_->plateFilamentMapMode(plateIndex);
    const QList<int> plateMaps = projectService_->plateFilamentMaps(plateIndex);
    inputs.plateFilamentMaps.assign(plateMaps.begin(), plateMaps.end());
    // The builder sizes these per-filament maps to the slot count.
    const QList<int> plateNozzleMap = projectService_->plateFilamentNozzleMap(plateIndex);
    inputs.plateFilamentNozzleMap.assign(plateNozzleMap.begin(),
                                         plateNozzleMap.end());
    const QList<int> plateVolumeMap = projectService_->plateFilamentVolumeMap(plateIndex);
    inputs.plateFilamentVolumeMap.assign(plateVolumeMap.begin(),
                                         plateVolumeMap.end());
  }
}

void SliceService::startSlicePlate(int plateIndex)
{
  if (slicing() || exportActive_)
    return;
  if (preSliceHook_)
    preSliceHook_();
  if (!projectService_ || !projectService_->setCurrentPlateIndex(plateIndex))
  {
    failSliceStart(QStringLiteral("Invalid plate selection"));
    return;
  }
  if (!projectService_->isPlateReadyForSlice(plateIndex))
  {
    failSliceStart(QStringLiteral("Selected plate is outside the printable area"));
    return;
  }
  startSlice(projectService_->projectName());
}

void SliceService::startSliceAllPlates(const QList<int> &plateIndices)
{
  if (slicing() || exportActive_ || !projectService_)
    return;
  if (preSliceHook_)
    preSliceHook_();

  // Decide what needs slicing before disturbing the active preview, the
  // per-plate Print slots or the one-shot calibration parameters.
  QList<int> uniquePlates;
  QList<int> pendingPlates;
  for (int idx : plateIndices) {
    if (idx < 0 || uniquePlates.contains(idx) || !projectService_->isPlateReadyForSlice(idx))
      continue;
    uniquePlates.append(idx);
    const auto *result = resultForPlateIndex(idx);
    if (!result || result->calibration || !result->hasOutputFile())
      pendingPlates.append(idx);
  }
  if (uniquePlates.isEmpty())
    return;
  if (pendingPlates.isEmpty()) {
    const int current = projectService_->currentPlateIndex();
    int succeeded = int(uniquePlates.size());
    if (resultPlateIndex() != current) {
      const quint64 generation = sliceGeneration_;
      activatePlateResult(current);
      if (generation != sliceGeneration_)
        return;
      succeeded = int(std::count_if(uniquePlates.cbegin(), uniquePlates.cend(),
                                    [this](int index) { return hasPlateResult(index); }));
    }
    emit sliceAllCompleted(succeeded, int(uniquePlates.size()) - succeeded);
    return;
  }
  startSliceJobs(pendingPlates, true);
}

void SliceService::beginSlice(const std::shared_ptr<SliceRequest> &request, const QString &label)
{
  // Install every cancellation before the first signal. A direct slot can
  // edit a plate even while the GUI is announcing the start of a batch.
  request->generation = ++sliceGeneration_;
  request->remaining = int(request->plates.size());
  activeRequest_ = request;
  sliceFutures_.removeIf([](const QFuture<void> &future) { return future.isFinished(); });
  for (auto it = request->plates.cbegin(); it != request->plates.cend(); ++it) {
    const int key = it.key();
    plateResults_.remove(key);
    previewCache_.removeByPlateKey(key);
    setDomainResultValid(plateIndexForResultKey(key), false);
  }
  setActiveResultKey(-1);
  sliceState_ = State::Slicing;
  progress_ = 0;
  statusLabel_ = label;
  emit slicingChanged();
  if (sliceGeneration_ != request->generation)
    return;
  publishPlateArtifacts();
  emit resultChanged();
  emit sliceResultCleared();
  emit sliceStateChanged();
  emit progressChanged();
  emit progressUpdated(progress_, statusLabel_);
}

void SliceService::startSliceJobs(const QList<int> &pendingPlates, bool batch,
                                  const OWzx::CalibrationMaterial &material,
                                  bool keepCalibParams,
                                  const OWzx::PaPatternPlan &patternPlan)
{
  const QString sourcePath = projectService_->sourceFilePath();
  // In-memory primitives have no source file. Plate readiness and the
  // printable model snapshot below determine whether this job can slice.
  const QString outputStem = sourcePath.isEmpty()
      ? OWzx::GCodeExportService::sanitizeFileStem(projectService_->projectName())
      : QFileInfo(sourcePath).completeBaseName();

  reconcilePersistentSlices();
  const auto request = std::make_shared<SliceRequest>();
  request->batch = batch;
  const QStringList plateNames = projectService_->plateNames();
  // Slice-All strips one-shot calibration params; the calibration multi-plate
  // dispatch (startCalibrationPlates) keeps them for every job.
  const CalibConfig calibSnapshot = batch && !keepCalibParams ? CalibConfig{} : calibConfig_;
  request->calibrationPlates = keepCalibParams && calibSnapshot.mode != 0;
  const QString loadCachedDataDirSnapshot = m_loadCachedDataDir;
  const OWzx::PreviewPackOptions packOptionsSnapshot = preferredPackOptions_;
  const bool buildPreviewPackage = buildPreviewPackageEnabled_;
  const auto workspace = std::make_shared<OWzx::SliceWorkspace>();
  if (!workspace->dir.isValid()) {
    failSliceStart(workspace->dir.errorString());
    return;
  }
  auto jobs = std::make_shared<std::vector<SlicePlateJobInput>>();
  jobs->reserve(size_t(pendingPlates.size()));

  for (int plateIndex : pendingPlates) {
    const int targetResultKey = resultKeyForPlateIndex(plateIndex);

    SlicePlateJobInput job;
    job.targetPlateIndex = plateIndex;
    job.targetResultKey = targetResultKey;
    job.plateOrigin = projectService_->plateOrigin(plateIndex);
    if (plateIndex >= 0 && plateIndex < plateNames.size() && !plateNames[plateIndex].isEmpty())
      job.targetPlateLabel = plateNames[plateIndex];
    else
      job.targetPlateLabel = QObject::tr("Plate %1").arg(plateIndex + 1);
    job.outputStem = outputStem;
    job.workspace = workspace;
    job.packOptions = packOptionsSnapshot;
    job.buildPreviewPackage = buildPreviewPackage;
    job.calibMode = calibSnapshot.mode;
    job.calibStart = calibSnapshot.start;
    job.calibEnd = calibSnapshot.end;
    job.calibStep = calibSnapshot.step;
    job.calibPrintNumbers = calibSnapshot.printNumbers;
    job.calibTestModel = calibSnapshot.testModel;
    job.calibFreqStartX = calibSnapshot.freqStartX;
    job.calibFreqEndX = calibSnapshot.freqEndX;
    job.calibFreqStartY = calibSnapshot.freqStartY;
    job.calibFreqEndY = calibSnapshot.freqEndY;
    job.calibShaperType = calibSnapshot.shaperType;
    job.calibNozzleBasedResize = calibSnapshot.nozzleBasedResize;
    job.calibVfaLayerHeight = calibSnapshot.vfaLayerHeight;
    job.calibSpeeds = calibSnapshot.speeds;
    job.calibAccelerations = calibSnapshot.accelerations;
    // The run's stable logical-bed assignment rides into every job.
    job.patternPlan = patternPlan;
    job.loadCachedDataDir = loadCachedDataDirSnapshot;
    // Capture on the GUI thread for the engine's ThumbnailsGeneratorCallback.
    job.plateThumbnail = projectService_->plateThumbnailImage(plateIndex);

    {
      job.plateGeometrySignature = projectService_->plateGeometrySignature(plateIndex);
      const auto slotIt = persistentSlices_.find(targetResultKey);
      if (slotIt != persistentSlices_.end()) {
        const bool hasValidPrint = slotIt->second && slotIt->second->print;
        const bool signatureMatch = hasValidPrint && slotIt->second->model
            && slotIt->second->geometrySignature == job.plateGeometrySignature;
        const bool calibClean = calibSnapshot.mode == 0 && hasValidPrint
            && !slotIt->second->calibParamsApplied;
        if (signatureMatch && calibClean) {
          job.persistentSlot = std::move(slotIt->second);
          job.reusedPersistentPrint = true;
        } else if (calibClean) {
          job.modelForSlice = projectService_->clonePlateModel(plateIndex);
          if (job.modelForSlice && !job.modelForSlice->objects.empty()) {
            job.persistentSlot = std::move(slotIt->second);
            job.reusedPersistentPrint = true;
          }
        }
        persistentSlices_.erase(slotIt);
      }
      if (!job.reusedPersistentPrint && !job.modelForSlice)
        job.modelForSlice = projectService_->clonePlateModel(plateIndex);
    }

    // ModelConfig::set_key_value increments a non-atomic global timestamp.
    // Prepare only missing options here on the GUI thread. Their effective
    // values are known only after the worker resolves plate and object settings.
    auto *snapshot = job.modelForSlice ? job.modelForSlice.get()
                   : job.persistentSlot ? job.persistentSlot->model.get() : nullptr;
    if (snapshot) {
      for (auto *object : snapshot->objects) {
        if (!object)
          continue;
        for (auto &[bounds, range] : object->layer_config_ranges) {
          if (range.has("layer_height"))
            continue;
          auto &fallback = job.rangeFallbacks[&range];
          fallback.config = range;
          fallback.height = new Slic3r::ConfigOptionFloat();
          fallback.config.set_key_value("layer_height", fallback.height);
        }
      }
    }

    fillCalibrationConfigInputs(job.configInputs, plateIndex, material,
                                calibSnapshot.mode != 0);

    if (!batch && !job.reusedPersistentPrint && (!job.modelForSlice || job.modelForSlice->objects.empty())) {
      failSliceStart(QStringLiteral("Current plate has no sliceable objects"));
      return;
    }
    request->plates.insert(targetResultKey, job.cancellation);
    jobs->push_back(std::move(job));
  }

  std::shared_ptr<QPromise<SliceOutcome>> outcomePromise;
  if (!batch) {
    outcomePromise = std::make_shared<QPromise<SliceOutcome>>();
    outcomePromise->setProgressRange(0, 100);
    outcomePromise->start();
    lastOutcomeKey_ = jobs->front().targetResultKey;
    lastSliceOutcome_ = outcomePromise->future();
  } else {
    lastSliceOutcome_ = {};
  }
  calibConfig_ = {};
  initSlic3rPathsOnGuiThread();
  const int total = int(jobs->size());
  qInfo("[SliceService] slice start plates=%d source=%s", total, qPrintable(sourcePath));
  beginSlice(request, batch ? QObject::tr("Slicing %1 plates").arg(total)
                            : QStringLiteral("Preparing slice"));

  const auto nextIdx = std::make_shared<std::atomic_int>(0);
  const auto completed = std::make_shared<std::atomic_int>(0);
  const QPointer<SliceService> receiver(this);
  const int workerCount = std::min(total, 2);

  for (int w = 0; w < workerCount; ++w) {
    sliceFutures_.append(QtConcurrent::run(
        [receiver, jobs, nextIdx, completed, total, request, outcomePromise]() {
          for (;;) {
            const int idx = nextIdx->fetch_add(1, std::memory_order_relaxed);
            if (idx >= total)
              break;
            auto &job = (*jobs)[size_t(idx)];
            const auto &token = job.cancellation;
            // Queued-GUI delivery contract (ASan 2026-12-19): the engine may
            // run this callback on any TBB worker, so every value below is
            // per-invocation. `label` rides into the queued callable as its
            // own QString reference (a copy of the callback-local string --
            // no throttler state is involved), so the GUI thread always sees
            // a stable value and the cancellation/generation filters stay
            // exactly as before.
            auto progressCb = [receiver, completed, total, request, token](int p, const QString &label) {
              if (!receiver || token->cancelled.load())
                return;
              const int done = completed->load(std::memory_order_relaxed);
              const int percent = total == 1 ? p : qBound(0, (done * 100 + p) / total, 99);
              QMetaObject::invokeMethod(receiver, [receiver, request, token, percent, label]() {
                if (!receiver || receiver->activeRequest_ != request || token->cancelled.load())
                  return;
                receiver->progress_ = percent;
                receiver->statusLabel_ = label;
                emit receiver->progressChanged();
                if (receiver && receiver->activeRequest_ == request && !token->cancelled.load())
                  emit receiver->progressUpdated(percent, label);
              }, Qt::QueuedConnection);
            };
            auto warningCb = [receiver, request, token](const QString &message, bool serious) {
              if (!receiver || token->cancelled.load())
                return;
              QMetaObject::invokeMethod(receiver, [receiver, request, token, message, serious]() {
                if (receiver && receiver->activeRequest_ == request && !token->cancelled.load())
                  emit receiver->sliceStepWarning(message, serious);
              }, Qt::QueuedConnection);
            };

            auto out = std::make_shared<OWzx::SlicePlateJobOutput>(
                executePlateSliceJob(job, progressCb, warningCb));
            completed->fetch_add(1, std::memory_order_relaxed);
            if (outcomePromise) {
              SliceOutcome outcome;
              outcome.cancelled = token->cancelled.load();
              outcome.errorText = out->errorText;
              if (outcome.ok()) {
                outcome.outputPath = out->result.outputPath;
                outcome.outputOwner = out->result.outputOwner;
              }
              outcome.plateIndex = job.targetPlateIndex;
              outcome.plateLabel = job.targetPlateLabel;
              outcome.generation = request->generation;
              outcomePromise->addResult(std::move(outcome));
              outcomePromise->finish();
            }

            if (receiver)
              QMetaObject::invokeMethod(receiver, [receiver, request, out]() {
                if (receiver)
                  receiver->completePlate(request, *out);
              }, Qt::QueuedConnection);
          }
        }));
  }
}

void SliceService::storePlateResult(int plateIndex, OWzx::SlicePlateJobOutput &out)
{
  const int key = out.targetResultKey;
  setActiveResultKey(key);
  if (out.result.stepTimeline)
    lastProfileKey_ = key;
  if (out.persistentSlot) {
    persistentSlices_[key] = std::move(out.persistentSlot);
    if (out.reusedPersistentPrint)
      ++persistentSliceReuseCount_;
    else
      ++persistentSliceRebuildCount_;
  }
  out.result.resultId = ++processorResultId_;
  if (out.previewPackage) {
    out.previewPackage->outputOwner = out.result.outputOwner;
    out.previewPackage->resultId = out.result.resultId;
    out.previewPackage->plateResultKey = key;
    previewCache_.insert(out.result.outputPath, key, out.previewPackage);
    if (projectService_)
      projectService_->setPlateToolpathOutside(plateIndex, !out.previewPackage->toolpathsContainedInBed);
  } else if (out.processorResult && !out.processorResult->moves.empty()) {
    activeProcessorResult_ = std::move(out.processorResult);
  }
  plateResults_.insert(key, std::move(out.result));
  setDomainResultValid(plateIndex, true);
}

void SliceService::completePlate(const std::shared_ptr<SliceRequest> &request,
                                 OWzx::SlicePlateJobOutput &out)
{
  if (activeRequest_ != request)
    return;
  const int key = out.targetResultKey;
  const auto token = request->plates.value(key);
  const auto currentRequest = [&] { return request->generation == sliceGeneration_; };
  const auto currentPlate = [&] {
    return currentRequest() && !token->cancelled.load()
        && (!projectService_ || plateIndexForResultKey(key) >= 0);
  };

  // Never publish a snapshot against its original numeric slot. The plate
  // can move, disappear or become stale while a completion is queued.
  const bool success = currentPlate() && out.errorText.isEmpty();
  if (success && request->calibrationPlates) {
    request->pendingCalibrationResults.emplace(key, std::move(out));
  } else if (success) {
    storePlateResult(plateIndexForResultKey(key), out);
  } else if (currentPlate()) {
    if (request->firstError.isEmpty())
      request->firstError = out.errorText;
    if (request->batch)
      emit plateSliceFailed(plateIndexForResultKey(key), out.errorText);
  }

  // Direct signal handlers may invalidate the result or replace the project.
  // Snapshot signal arguments and recheck ownership before each success.
  const auto publishSuccess = [&] {
    const auto stillActive = [&] {
      return currentPlate() && activeResultKey_ == key && plateResults_.contains(key);
    };
    if (!stillActive())
      return false;
    const QString path = outputPath();
    const QString estimate = estimatedTimeLabel();
    const bool modelSlice = activeResult()->source == int(ResultSource::ModelSlice);
    if (!out.validationWarningText.trimmed().isEmpty())
      emit validateWarning(translatedValidationWarning(out.validationWarningText.trimmed()), out.validationWarningText.trimmed());
    if (modelSlice && stillActive())
      emit plateSliceCompleted(plateIndexForResultKey(key), path);
    if (!stillActive())
      return false;
    emit sliceFinished(estimate);
    return true;
  };

  if (request->batch && success && !request->calibrationPlates) {
    emit resultChanged();
    publishSuccess();
  }

  if (--request->remaining > 0)
    return;
  activeRequest_.reset();
  if (!currentRequest()) {
    // resetResults already cleared the project. Only release the busy gate.
    emit slicingChanged();
    return;
  }

  const auto successCount = [&] {
    int count = 0;
    for (auto it = request->plates.cbegin(); it != request->plates.cend(); ++it) {
      if (!it.value()->cancelled.load() && plateResults_.contains(it.key())
          && (!projectService_ || plateIndexForResultKey(it.key()) >= 0))
        ++count;
    }
    return count;
  };

  const int requestSucceeded = request->calibrationPlates
      ? int(std::count_if(request->pendingCalibrationResults.begin(),
                          request->pendingCalibrationResults.end(),
                          [&](const auto &entry) {
                            return !request->plates.value(entry.first)->cancelled.load()
                                && plateIndexForResultKey(entry.first) >= 0;
                          }))
      : successCount();
  const bool anySuccess = requestSucceeded > 0;
  // Keep completed calibration outputs private until the whole sweep succeeds.
  // Destroying a failed request releases its temporary outputs without making
  // them visible to preview, report, or export consumers.
  const bool calibrationRunFailed = request->calibrationPlates
      && (request->cancelled || requestSucceeded < int(request->plates.size()));
  if (request->calibrationPlates && !calibrationRunFailed) {
    for (auto &[resultKey, output] : request->pendingCalibrationResults)
      storePlateResult(plateIndexForResultKey(resultKey), output);
  }
  if (request->batch) {
    const int current = projectService_->currentPlateIndex();
    setActiveResultKey(hasPlateResult(current) ? resultKeyForPlateIndex(current) : -1);
  }
  if (request->cancelled || (!request->calibrationPlates && !anySuccess && request->firstError.isEmpty())) {
    sliceState_ = State::Cancelled;
    statusLabel_ = QObject::tr("Slicing cancelled");
    qInfo("[SliceService] slice cancelled print id=%d", key);
  } else if (calibrationRunFailed || !anySuccess) {
    sliceState_ = State::Error;
    statusLabel_ = request->firstError.isEmpty()
        ? QObject::tr("Calibration plate slice failed")
        : request->firstError;
    qWarning("[SliceService] slice failed print id=%d reason=%s", key, qPrintable(statusLabel_));
  } else {
    sliceState_ = State::Completed;
    progress_ = 100;
    statusLabel_ = activeResult() && activeResult()->source == int(ResultSource::PreviousGCode)
        ? QObject::tr("Existing G-code reuse complete")
        : QObject::tr("Slice complete");
  }

  emit slicingChanged();
  if (!currentRequest())
    return;
  publishPlateArtifacts();
  emit progressChanged();
  emit progressUpdated(progress_, statusLabel_);
  emit resultChanged();
  if (!activeResult() && currentRequest())
    emit sliceResultCleared();
  emit stateChanged();
  emit sliceStateChanged();

  if (!currentRequest())
    return;
  if (request->calibrationPlates && !calibrationRunFailed) {
    for (const auto &[resultKey, output] : request->pendingCalibrationResults) {
      if (!currentRequest())
        return;
      const auto result = plateResults_.constFind(resultKey);
      const int plate = plateIndexForResultKey(resultKey);
      if (plate < 0 || result == plateResults_.cend())
        continue;
      const QString path = result->outputPath;
      if (!output.validationWarningText.trimmed().isEmpty())
        emit validateWarning(translatedValidationWarning(output.validationWarningText.trimmed()), output.validationWarningText.trimmed());
      if (currentRequest() && plateResults_.contains(resultKey))
        emit plateSliceCompleted(plate, path);
    }
  }
  if (!request->batch && anySuccess && publishSuccess())
    return;
  if (!currentRequest())
    return;
  // Calibration reports job outcomes even when a partial sweep was withheld.
  // Ordinary batches re-read live state after direct signal handlers.
  const int succeeded = request->calibrationPlates ? requestSucceeded : successCount();
  if (request->cancelled || succeeded == 0) {
    if (anySuccess) {
      sliceState_ = State::Cancelled;
      statusLabel_ = QObject::tr("Slicing cancelled");
      emit progressChanged();
      emit sliceStateChanged();
    }
    if (currentRequest())
      emit sliceFailed(statusLabel_);
  } else if (request->batch) {
    emit sliceAllCompleted(succeeded, int(request->plates.size()) - succeeded);
  }
}

std::shared_ptr<const Slic3r::GCodeProcessorResult> SliceService::activeProcessorResult(
    quint64 *resultId) const
{
  if (resultId)
    *resultId = processorResultId_;
  return activeProcessorResult_;
}

void SliceService::releaseProcessorResult()
{
  activeProcessorResult_.reset();
}

OWzx::PlatePreviewCache::LookupResult SliceService::cachedPreviewPackage(
    const QString &gcodePath, quint64 *resultId)
{
  if (resultId)
    *resultId = processorResultId_;
  return previewCache_.find(gcodePath, gcodePath == outputPath() ? activeResultKey_ : -1);
}

bool SliceService::hasCachedPreviewPackage(const QString &gcodePath) const
{
  return previewCache_.contains(gcodePath);
}

void SliceService::cachePreviewPackage(const QString &gcodePath,
                                       int plateResultKey,
                                       std::shared_ptr<const OWzx::PreviewRenderPackage> package)
{
  previewCache_.insert(gcodePath, plateResultKey, std::move(package));
}

void SliceService::cachePreviewSourceIndex(
    const std::shared_ptr<const OWzx::PreviewRenderPackage> &package,
    std::shared_ptr<const OWzx::PreviewSourceIndex> sourceIndex)
{
  previewCache_.attachSourceIndex(package, std::move(sourceIndex));
}

void SliceService::setPreferredPreviewPackOptions(const OWzx::PreviewPackOptions &options)
{
  preferredPackOptions_ = options;
}

void SliceService::setBuildPreviewPackageEnabled(bool enabled)
{
  buildPreviewPackageEnabled_ = enabled;
}

qint64 SliceService::previewCacheHitCount() const { return previewCache_.hitCount(); }
qint64 SliceService::previewCacheMissCount() const { return previewCache_.missCount(); }
int SliceService::previewCacheEntryCount() const { return previewCache_.entryCount(); }
size_t SliceService::previewCacheMemoryBytes() const { return previewCache_.totalMemoryBytes(); }

void SliceService::setPreviewCacheMaxMemoryBytes(size_t bytes)
{
  previewCache_.setMaxMemoryBytes(bytes);
}

void SliceService::setPreviewCacheMaxEntries(int count)
{
  previewCache_.setMaxEntries(count);
}

void SliceService::cancelSlice()
{
  if (!activeRequest_ || activeRequest_->generation != sliceGeneration_)
    return;

  activeRequest_->cancel();
  lastSliceOutcome_ = {};
  statusLabel_ = QObject::tr("Cancelling slice");
  emit progressChanged();
  emit stateChanged();
  emit sliceStateChanged();
}

bool SliceService::loadGCodeFromPrevious(const QString &gcodeFilePath)
{
  if (slicing() || exportActive_)
    return false;

  const QFileInfo info(gcodeFilePath);
  const QString localPath = info.absoluteFilePath();
  const int targetPlateIndex = projectService_ ? projectService_->currentPlateIndex() : -1;
  const int targetResultKey = resultKeyForPlateIndex(targetPlateIndex);
  if (!info.exists() || !info.isFile()) {
    invalidatePlateKey(targetResultKey);
    failSliceStart(QObject::tr("G-code file does not exist"));
    return false;
  }

  const auto *previous = resultForPlateIndex(targetPlateIndex);
  auto out = std::make_shared<OWzx::SlicePlateJobOutput>();
  out->targetResultKey = targetResultKey;
  auto &metadata = out->result;
  if (previous && previous->outputPath == localPath)
    metadata = *previous;
  metadata.outputOwner = retainOutput(localPath);
  lastSliceOutcome_ = {};
  metadata.source = int(ResultSource::PreviousGCode);
  metadata.outputPath = localPath;

  const QPointer<SliceService> receiver(this);
  const OWzx::PreviewPackOptions packOptionsSnapshot = preferredPackOptions_;
  const bool buildPreviewPackage = buildPreviewPackageEnabled_;
  const Slic3r::Vec3d plateOrigin =
      (projectService_ && targetPlateIndex >= 0)
          ? projectService_->plateOrigin(targetPlateIndex)
          : Slic3r::Vec3d::Zero();

  const auto request = std::make_shared<SliceRequest>();
  const auto token = std::make_shared<PlateCancellation>();
  request->plates.insert(targetResultKey, token);
  beginSlice(request, QObject::tr("Reusing existing G-code"));

  sliceFutures_.append(QtConcurrent::run(
      [receiver, request, token, out, localPath, targetPlateIndex,
       plateOrigin, packOptionsSnapshot, buildPreviewPackage]()
      {
        try
        {
          Slic3r::Print print;
          if (targetPlateIndex >= 0)
            print.set_plate_index(targetPlateIndex);
          print.set_plate_origin(plateOrigin);
          token->setPrint(&print);
          const auto unregister = qScopeGuard([&] { token->setPrint(nullptr); });
          if (token->cancelled.load())
            throw std::runtime_error("Slicing cancelled");
          auto processorResult = std::make_shared<Slic3r::GCodeProcessorResult>();
          print.export_gcode_from_previous_file(localPath.toStdString(), processorResult.get());
          const QString estimate = OWzx::SliceArtifactExtractor::formatDurationLabel(
              processorResult->print_statistics.modes[0].time);
          if (!estimate.isEmpty())
            out->result.estimatedTimeLabel = estimate;
          if (!processorResult->moves.empty() && !token->cancelled.load()) {
            if (!out->result.sliceInfo)
              out->result.sliceInfo = std::make_shared<const OWzx::PlateSliceExportInfo>(
                  OWzx::SliceArtifactExtractor::extractSliceInfo(print, *processorResult));
            if (buildPreviewPackage)
              out->previewPackage = OWzx::PreviewGeometryBuilder::buildFromProcessorResult(
                  *processorResult, localPath, packOptionsSnapshot);
            else
              out->processorResult = std::move(processorResult);
          }
        }
        catch (const std::exception &ex)
        {
          out->errorText = QString::fromUtf8(ex.what());
        }
        catch (...)
        {
          out->errorText = QObject::tr("Failed to reuse G-code");
        }

        if (receiver)
          QMetaObject::invokeMethod(receiver, [receiver, request, out]() {
            if (receiver)
              receiver->completePlate(request, *out);
          }, Qt::QueuedConnection);
      }));

  return true;
}

bool SliceService::exportGCodeToPath(const QString &targetPath)
{
  std::shared_ptr<const OWzx::PlateSliceExportInfo> sliceInfo;
  if (const PlateSliceResult *result = resultForPlateIndex(resultPlateIndex()))
    sliceInfo = result->sliceInfo;
  return exportSourceToPath(outputPath(), targetPath, defaultExportGCodeFileName(resultPlateIndex()),
                            std::move(sliceInfo));
}

bool SliceService::exportNewGCodeToPath(const QString &targetPath)
{
  const auto *result = resultForPlateIndex(resultPlateIndex());
  return exportSourceToPath(outputPath(), targetPath, QFileInfo(targetPath).fileName(),
                            result ? result->sliceInfo : nullptr, false);
}

QString SliceService::defaultExportGCodeFileName(int plateIndex) const
{
  const auto safeStem = [](QString name) {
    for (QChar &ch : name)
      if (ch.category() == QChar::Other_Control || ch.category() == QChar::Other_Format)
        ch = QLatin1Char('_');
    return OWzx::GCodeExportService::sanitizeFileStem(name);
  };
  QString baseName;
  if (projectService_)
  {
    baseName = projectService_->projectName();
    if (baseName.isEmpty())
      baseName = QFileInfo(projectService_->sourceFilePath()).completeBaseName();
  }
  if (baseName.isEmpty())
    baseName = QFileInfo(outputPath()).completeBaseName();
  baseName = safeStem(baseName);

  const int resolvedPlate = plateIndex >= 0
      ? plateIndex
      : (projectService_ ? projectService_->currentPlateIndex() : resultPlateIndex());
  const int totalPlates = projectService_ ? projectService_->plateCount() : plateResults_.size();
  if (resolvedPlate >= 0 && totalPlates > 1)
  {
    QString plateLabel;
    if (projectService_)
    {
      const QStringList names = projectService_->plateNames();
      if (resolvedPlate < names.size())
        plateLabel = safeStem(names[resolvedPlate]);
    }
    if (plateLabel.isEmpty())
      plateLabel = QStringLiteral("plate%1").arg(resolvedPlate + 1);
    baseName += QStringLiteral("_%1").arg(plateLabel);
  }

  // Batch 4A (filename_format): resolve the upstream filename_format template
  // through the sliced plate's own Print (Print::output_filename,
  // Print.cpp:5651 — the exact entry point upstream BackgroundSlicingProcess::
  // output_filepath_for_project drives for the export dialog's default name,
  // BackgroundSlicingProcess.cpp:213-219). The print statistics placeholders
  // ({print_time}, {total_cost}, ...) come from the Print itself, so the
  // template the user configured actually shapes the exported name. The
  // multi-plate suffix rides inside input_filename_base (the format's
  // {input_filename_base} keeps today's per-plate naming). Graceful fallback:
  // no sliced Print (mock result / previous-G-code / nothing sliced yet) or a
  // template parse failure (PlaceholderParserError) keeps the plain
  // "<base>.gcode" name.
  if (resolvedPlate >= 0)
  {
    const int resultKey = resultKeyForPlateIndex(resolvedPlate);
    const auto slotIt = persistentSlices_.find(resultKey);
    if (slotIt != persistentSlices_.end() && slotIt->second && slotIt->second->print)
    {
      try
      {
        const std::string resolved =
            slotIt->second->print->output_filename(baseName.toStdString());
        // The template supplies a filename only. Discard directory components
        // from either platform and always use the G-code export extension.
        QString name = QString::fromStdString(resolved);
        name.replace(QLatin1Char('\\'), QLatin1Char('/'));
        const QString stem = QFileInfo(name).completeBaseName();
        if (!stem.trimmed().isEmpty())
          return OWzx::GCodeExportService::ensureGcodeSuffix(safeStem(stem));
      }
      catch (const std::exception &)
      {
        // PlaceholderParserError / runtime_error — keep the plain default.
      }
      catch (...)
      {
      }
    }
  }

  return OWzx::GCodeExportService::ensureGcodeSuffix(baseName);
}

bool SliceService::exportPlateGCodeToPath(int plateIndex, const QString &targetPath)
{
  const PlateSliceResult *result = resultForPlateIndex(plateIndex);
  if (!result)
  {
    setExportStatus(State::Completed, progress_, QObject::tr("No G-code result for plate %1").arg(plateIndex + 1));
    OWzx::GCodeExportService::logExportFailure(QStringLiteral("plate"), QString{}, targetPath, statusLabel_);
    emit exportFailed(statusLabel_);
    return false;
  }
  return exportSourceToPath(result->outputPath, targetPath, defaultExportGCodeFileName(plateIndex),
                            result->sliceInfo);
}

bool SliceService::exportAllPlateGCodeToDirectory(const QString &directoryPath, const QString &baseName,
                                                   const QStringList &approvedPaths)
{
  if (!projectService_ || !projectService_->isAllSliceResultReadyForExport())
  {
    setExportStatus(State::Completed, progress_, QObject::tr("Not all plates are ready for export"));
    OWzx::GCodeExportService::logExportFailure(QStringLiteral("all"), QString{}, directoryPath, statusLabel_);
    emit exportFailed(statusLabel_);
    return false;
  }

  const QString cleanDirectory =
      QDir::cleanPath(OWzx::urlToLocalPath(directoryPath).trimmed());
  if (cleanDirectory.isEmpty())
  {
    setExportStatus(State::Completed, progress_, QObject::tr("Choose a G-code export directory"));
    OWzx::GCodeExportService::logExportFailure(QStringLiteral("all"), QString{}, directoryPath, statusLabel_);
    emit exportFailed(statusLabel_);
    return false;
  }

  QDir dir(cleanDirectory);
  if (!dir.exists() && !dir.mkpath(QStringLiteral(".")))
  {
    setExportStatus(State::Completed, progress_, QObject::tr("Failed to create export directory"));
    OWzx::GCodeExportService::logExportFailure(QStringLiteral("all"), QString{}, cleanDirectory, statusLabel_);
    emit exportFailed(statusLabel_);
    return false;
  }
  if (!QFileInfo(cleanDirectory).isDir())
  {
    setExportStatus(State::Completed, progress_, QObject::tr("G-code export target is not a directory"));
    OWzx::GCodeExportService::logExportFailure(QStringLiteral("all"), QString{}, cleanDirectory, statusLabel_);
    emit exportFailed(statusLabel_);
    return false;
  }

  if (slicing() || exportActive_)
  {
    const QString reason = slicing()
        ? QObject::tr("Cannot export while slicing")
        : QObject::tr("A G-code export is already in progress");
    OWzx::GCodeExportService::logExportFailure(QStringLiteral("all"), QString{}, cleanDirectory, reason);
    emit exportFailed(reason);
    return false;
  }

  QString stem = OWzx::GCodeExportService::sanitizeFileStem(baseName);
  if (baseName.trimmed().isEmpty())
  {
    stem = OWzx::GCodeExportService::sanitizeFileStem(projectService_ ? projectService_->projectName() : QString{});
    if (stem == QStringLiteral("output") && projectService_)
      stem = OWzx::GCodeExportService::sanitizeFileStem(QFileInfo(projectService_->sourceFilePath()).completeBaseName());
  }

  QList<QPair<int, OWzx::GCodePlateExportJob>> indexedJobs;
  qInfo("[SliceService] export all start dir=%s base=%s storedPlates=%d",
        dir.absolutePath().toUtf8().constData(),
        stem.toUtf8().constData(),
        int(plateResults_.size()));
  int brokenPlateIndex = -1;
  for (auto it = plateResults_.constBegin(); it != plateResults_.constEnd(); ++it)
  {
    const int plateIndex = plateIndexForResultKey(it.key());
    if (plateIndex < 0)
      continue;
    if (projectService_ && (projectService_->isPlateLocked(plateIndex) || !projectService_->isPlatePrintable(plateIndex)))
      continue;
    if (it->outputPath.isEmpty())
    {
      // A ready, printable plate whose stored result carries no G-code file
      // is a broken result, not a plate to skip silently: reporting success
      // would leave the user with a missing plate file unnoticed.
      brokenPlateIndex = plateIndex;
      continue;
    }

    OWzx::GCodePlateExportJob job;
    job.sourceAbs = it->outputPath;
    job.outputOwner = it->outputOwner;
    job.targetAbs = dir.filePath(
        OWzx::GCodeExportService::ensureGcodeSuffix(QStringLiteral("%1_plate%2").arg(stem).arg(plateIndex + 1)));
    // Batch 4A (post_process): per-plate scripts + SLIC3R_* env ride the job
    // so the batch worker runs them on each exported copy (upstream
    // finalize_gcode per exported file).
    if (it->sliceInfo)
    {
      job.postProcessScripts = it->sliceInfo->postProcessScripts;
      job.postProcessEnv = it->sliceInfo->postProcessEnv;
    }
    indexedJobs.append({plateIndex, job});
  }

  // Copy in plate order (plateResults_ is keyed by stable print identity, so
  // its iteration order is not the plate order after a reorder). A
  // deterministic order makes the partial-artifact set on a mid-batch
  // failure deterministic too: plates before the failing one are exported,
  // the failing and later plates are not.
  std::stable_sort(indexedJobs.begin(), indexedJobs.end(),
                   [](const QPair<int, OWzx::GCodePlateExportJob> &a,
                      const QPair<int, OWzx::GCodePlateExportJob> &b) { return a.first < b.first; });
  QList<OWzx::GCodePlateExportJob> jobs;
  jobs.reserve(indexedJobs.size());
  for (const auto &indexed : indexedJobs)
    jobs.append(indexed.second);

  if (brokenPlateIndex >= 0)
  {
    setExportStatus(State::Completed, progress_,
                    QObject::tr("No G-code result for plate %1").arg(brokenPlateIndex + 1));
    OWzx::GCodeExportService::logExportFailure(QStringLiteral("all"), QString{}, cleanDirectory, statusLabel_);
    emit exportFailed(statusLabel_);
    return false;
  }

  // Pre-validate every job synchronously so detectable failures (missing or
  // empty source, directory/colliding/same-as-source target) are
  // all-or-nothing: no plate file is created before the worker launches.
  // Mid-copy I/O failures remain possible and stop the batch at the failing
  // plate via exportFailed, with earlier plates already exported.
  {
    QStringList seenTargets;
    QStringList existing;
    QSet<QString> sources;
    for (const auto &job : std::as_const(jobs))
      sources.insert(OWzx::GCodeExportService::comparablePath(QFileInfo(job.sourceAbs)));
    for (auto &job : jobs)
    {
      const QFileInfo srcInfo(job.sourceAbs);
      const QFileInfo targetInfo(job.targetAbs);
      QString reason;
      if (!srcInfo.exists() || !srcInfo.isFile())
        reason = QObject::tr("G-code source file does not exist");
      else if (srcInfo.size() <= 0)
        reason = QObject::tr("G-code source file is empty");
      else if (targetInfo.exists() && targetInfo.isDir())
        reason = QObject::tr("G-code export target is a directory");
      else if (targetInfo.isSymLink() || sources.contains(OWzx::GCodeExportService::comparablePath(targetInfo)))
        reason = QObject::tr("Choose a different G-code export path");
      const QString comparableTarget = OWzx::GCodeExportService::comparablePath(targetInfo);
      if (reason.isEmpty() && seenTargets.contains(comparableTarget))
        reason = QObject::tr("G-code export targets collide");
      seenTargets.append(comparableTarget);
      job.replaceExisting = targetInfo.exists();
      if (job.replaceExisting)
        existing.append(targetInfo.absoluteFilePath());
      if (!reason.isEmpty())
      {
        setExportStatus(State::Completed, progress_, reason);
        OWzx::GCodeExportService::logExportFailure(
            QStringLiteral("all"), job.sourceAbs, job.targetAbs, reason);
        emit exportFailed(reason);
        return false;
      }
    }
    // A folder picker never confirms replacement of individual files.
    // Recompute the complete collision set on each approval attempt.
    if (!existing.isEmpty() && existing != approvedPaths) {
      emit batchGcodeOverwriteRequested(dir.absolutePath(), baseName, existing);
      return false;
    }
  }

  if (jobs.isEmpty())
  {
    setExportStatus(State::Completed, progress_, QObject::tr("No sliced plates to export"));
    OWzx::GCodeExportService::logExportFailure(QStringLiteral("all"), QString{}, cleanDirectory, statusLabel_);
    emit exportFailed(statusLabel_);
    return false;
  }

  activeExportCancelFlag_ = std::make_shared<std::atomic_bool>(false);
  exportActive_ = true;
  const quint64 generation = ++exportGeneration_;
  const QPointer<SliceService> receiver(this);
  const auto cancelFlag = activeExportCancelFlag_;

  setExportStatus(State::Exporting, 0, QObject::tr("Exporting G-code"));
  emit exportStarted(statusLabel_);

  exportAllFuture_ = QtConcurrent::run([receiver, cancelFlag, jobs, generation]() {
    const auto onOverallProgress = [receiver](int overall) {
      if (!receiver)
        return;
      QMetaObject::invokeMethod(receiver, [receiver, overall]() {
        if (!receiver)
          return;
        receiver->progress_ = overall;
        emit receiver->progressChanged();
        emit receiver->progressUpdated(overall, receiver->statusLabel_);
      }, Qt::QueuedConnection);
    };

    const OWzx::GCodeBatchExportOutcome batch =
        OWzx::GCodeExportService::copyPlateBatchChunked(jobs, cancelFlag, onOverallProgress);

    if (!receiver)
      return;

    QMetaObject::invokeMethod(receiver, [receiver, batch, generation]() {
      if (!receiver || receiver->exportGeneration_ != generation)
        return;

      receiver->exportActive_ = false;
      receiver->activeExportCancelFlag_.reset();

      if (batch.cancelled || !batch.failureReason.isEmpty())
      {
        receiver->setExportStatus(batch.cancelled ? State::Cancelled : State::Completed,
                                  receiver->progress_,
                                  batch.failureReason);
        OWzx::GCodeExportService::logExportFailure(
            QStringLiteral("all"), batch.failureSource, batch.failureTarget, batch.failureReason);
        emit receiver->exportFailed(receiver->statusLabel_);
        return;
      }

      for (const QString &path : batch.exportedPaths)
        emit receiver->exportFinished(path);
      receiver->setExportStatus(State::Completed, 100, QObject::tr("Exported all sliced plates"));
    }, Qt::QueuedConnection);
  });

  return true;
}

void SliceService::setExportStatus(State state, int progress, const QString &label)
{
  sliceState_ = state;
  progress_ = qBound(0, progress, 100);
  statusLabel_ = label;
  emit progressChanged();
  emit stateChanged();
  emit sliceStateChanged();
}

bool SliceService::exportSourceToPath(const QString &sourcePath, const QString &targetPath, const QString &displayName,
                                      std::shared_ptr<const OWzx::PlateSliceExportInfo> sliceInfo, bool replaceExisting)
{
  const auto failExport = [this, &sourcePath, &targetPath](const QString &reason) {
    if (!slicing() && !exportActive_)
      setExportStatus(sliceState_, progress_, reason);
    OWzx::GCodeExportService::logExportFailure(QStringLiteral("single"), sourcePath, targetPath, reason);
    emit exportFailed(reason);
    return false;
  };

  QString sourceAbs;
  QString targetAbs;
  qint64 totalBytes = 0;
  QString validationError;
  if (!OWzx::GCodeExportService::validateSingleExportPaths(
          sourcePath, targetPath, &sourceAbs, &targetAbs, &totalBytes, &validationError))
  {
    return failExport(validationError);
  }

  if (slicing())
    return failExport(QObject::tr("Cannot export while slicing"));
  if (exportActive_)
    return failExport(QObject::tr("A G-code export is already in progress"));

  // exportStarted can synchronously invalidate the plate.
  const auto outputOwner = retainOutput(sourcePath);
  activeExportCancelFlag_ = std::make_shared<std::atomic_bool>(false);
  exportActive_ = true;
  const quint64 generation = ++exportGeneration_;
  const QPointer<SliceService> receiver(this);
  const auto cancelFlag = activeExportCancelFlag_;

  setExportStatus(State::Exporting, 0, QObject::tr("Exporting G-code"));
  emit exportStarted(statusLabel_);

  exportCopyFuture_ = QtConcurrent::run([receiver, cancelFlag, sourceAbs, targetAbs, displayName, totalBytes, generation,
                                         sliceInfo, outputOwner, replaceExisting]() {
    const auto onProgress = [receiver](int percent) {
      if (!receiver)
        return;
      QMetaObject::invokeMethod(receiver, [receiver, percent]() {
        if (!receiver)
          return;
        receiver->progress_ = percent;
        emit receiver->progressChanged();
        emit receiver->progressUpdated(percent, receiver->statusLabel_);
      }, Qt::QueuedConnection);
    };

    OWzx::GCodePlateExportJob job;
    job.sourceAbs = sourceAbs;
    job.targetAbs = targetAbs;
    job.replaceExisting = replaceExisting;
    job.outputOwner = outputOwner;
    if (sliceInfo) {
      job.postProcessScripts = sliceInfo->postProcessScripts;
      job.postProcessEnv = sliceInfo->postProcessEnv;
    }
    const auto onScripts = [receiver]() {
      if (receiver)
        QMetaObject::invokeMethod(receiver, [receiver]() {
          if (!receiver)
            return;
          receiver->statusLabel_ = QObject::tr("Running post-processing scripts");
          emit receiver->progressUpdated(receiver->progress_, receiver->statusLabel_);
        }, Qt::QueuedConnection);
    };
    const auto outcome = OWzx::GCodeExportService::copyGcodeChunked(
        job, totalBytes, cancelFlag, onProgress, onScripts);
    if (!receiver)
      return;
    QMetaObject::invokeMethod(receiver, [receiver, outcome, sourceAbs, targetAbs, displayName, generation]() {
      if (!receiver || receiver->exportGeneration_ != generation)
        return;

      receiver->exportActive_ = false;
      receiver->activeExportCancelFlag_.reset();

      if (outcome.cancelled)
      {
        receiver->setExportStatus(State::Cancelled, receiver->progress_, outcome.error);
        OWzx::GCodeExportService::logExportFailure(QStringLiteral("single"), sourceAbs, targetAbs, outcome.error);
        emit receiver->exportFailed(receiver->statusLabel());
        return;
      }

      if (!outcome.ok)
      {
        receiver->setExportStatus(State::Completed, receiver->progress_, outcome.error);
        OWzx::GCodeExportService::logExportFailure(QStringLiteral("single"), sourceAbs, targetAbs, outcome.error);
        emit receiver->exportFailed(receiver->statusLabel_);
        return;
      }

      const QFileInfo finalInfo(outcome.finalPath);
      const QString exportedName = finalInfo.fileName().isEmpty() ? displayName : finalInfo.fileName();
      receiver->setExportStatus(State::Completed, 100, QObject::tr("Exported: %1").arg(exportedName));
      qInfo("[SliceService] export finished source=%s target=%s bytes=%lld",
            sourceAbs.toUtf8().constData(),
            outcome.finalPath.toUtf8().constData(),
            static_cast<long long>(outcome.finalBytes));
      emit receiver->exportFinished(outcome.finalPath);
    }, Qt::QueuedConnection);
  });

  return true;
}

void SliceService::cancelExport()
{
  if (!exportActive_ || !activeExportCancelFlag_)
    return;

  activeExportCancelFlag_->store(true);
  statusLabel_ = QObject::tr("Cancelling G-code export");
  emit progressChanged();
  emit stateChanged();
  emit sliceStateChanged();
}

bool PlateSliceResult::hasOutputFile() const
{
  return !outputPath.isEmpty() && QFileInfo::exists(outputPath);
}

bool SliceService::hasPlateResult(int plateIndex) const
{
  const PlateSliceResult *result = resultForPlateIndex(plateIndex);
  return result && result->hasOutputFile();
}

QString SliceService::plateEstimatedTime(int plateIndex) const
{
  const PlateSliceResult *result = resultForPlateIndex(plateIndex);
  return result ? result->estimatedTimeLabel : QString();
}

QString SliceService::plateWeight(int plateIndex) const
{
  const PlateSliceResult *result = resultForPlateIndex(plateIndex);
  return result ? result->resultWeightLabel : QString();
}

QString SliceService::plateFilament(int plateIndex) const
{
  const PlateSliceResult *result = resultForPlateIndex(plateIndex);
  return result ? result->resultFilamentLabel : QString();
}

QString SliceService::plateCost(int plateIndex) const
{
  const PlateSliceResult *result = resultForPlateIndex(plateIndex);
  return result ? result->resultCostLabel : QString();
}

int SliceService::plateLayerCount(int plateIndex) const
{
  const PlateSliceResult *result = resultForPlateIndex(plateIndex);
  return result ? result->resultLayerCount : 0;
}

QString SliceService::plateOutputPath(int plateIndex) const
{
  const PlateSliceResult *result = resultForPlateIndex(plateIndex);
  return result ? result->outputPath : QString();
}

int SliceService::plateResultSource(int plateIndex) const
{
  const PlateSliceResult *result = resultForPlateIndex(plateIndex);
  return result ? result->source : int(ResultSource::None);
}

std::shared_ptr<const OWzx::PlateSliceExportInfo> SliceService::plateSliceInfo(
    int plateIndex) const
{
  const PlateSliceResult *result = resultForPlateIndex(plateIndex);
  return result ? result->sliceInfo : nullptr;
}

QMap<int, OWzx::PlateSliceExportInfo> SliceService::plateSliceInfos() const
{
  QMap<int, OWzx::PlateSliceExportInfo> out;
  for (auto it = plateResults_.constBegin(); it != plateResults_.constEnd(); ++it)
  {
    if (!it->sliceInfo)
      continue;
    // plateResults_ is keyed by the stable result key; remap to the export
    // path's plate index (gcodeByPlate / exportedPlates are plate-indexed).
    const int plateIndex = plateIndexForResultKey(it.key());
    if (plateIndex >= 0)
      out.insert(plateIndex, *it->sliceInfo);
  }
  return out;
}

bool SliceService::activatePlateResult(int plateIndex)
{
  if (slicing())
    return false;

  if (!hasPlateResult(plateIndex))
  {
    if (activeResult())
    {
      setActiveResultKey(-1);
      sliceState_ = State::Idle;
      progress_ = 0;
      statusLabel_ = QStringLiteral("Waiting to slice");
      emit progressChanged();
      emit resultChanged();
      emit sliceResultCleared();
      emit stateChanged();
      emit sliceStateChanged();
    }
    publishPlateArtifacts();
    return false;
  }

  setActiveResultKey(resultKeyForPlateIndex(plateIndex));
  sliceState_ = State::Completed;
  progress_ = 100;
  statusLabel_ = activeResult()->source == int(ResultSource::PreviousGCode)
      ? QObject::tr("Existing G-code reuse complete")
      : QObject::tr("Slice complete");

  publishPlateArtifacts();
  emit progressChanged();
  emit resultChanged();
  emit stateChanged();
  emit sliceStateChanged();
  return true;
}

QString SliceService::plateExtruderLengthLabel(int plateIndex, int extruderId) const
{
  const PlateSliceResult *res = resultForPlateIndex(plateIndex);
  if (!res || extruderId < 0)
    return QString();
  if (extruderId < res->perExtruderLengthMm.size())
  {
    const double mm = res->perExtruderLengthMm.at(extruderId);
    return mm > 0.0
        ? QStringLiteral("%1 m").arg(QString::number(mm / 1000.0, 'f', 2))
        : QString();
  }
  return extruderId == 0 ? res->resultFilamentLabel : QString();
}

QString SliceService::plateExtruderWeightLabel(int plateIndex, int extruderId) const
{
  const PlateSliceResult *res = resultForPlateIndex(plateIndex);
  if (!res || extruderId < 0)
    return QString();
  if (extruderId < res->perExtruderWeightG.size())
  {
    const double grams = res->perExtruderWeightG.at(extruderId);
    return grams > 0.0
        ? QStringLiteral("%1 g").arg(QString::number(grams, 'f', 2))
        : QString();
  }
  return extruderId == 0 ? res->resultWeightLabel : QString();
}

void SliceService::clearPlateResults()
{
  clearResults();
}

void SliceService::reconcilePersistentSlices()
{
  for (auto it = persistentSlices_.begin(); it != persistentSlices_.end();)
  {
    if (!projectService_ || projectService_->plateIndexForPrintIndex(it->first) < 0)
    {
      qInfo("[SliceService] persistent print released (plate gone) print id %d", it->first);
      previewCache_.removeByPlateKey(it->first);
      it = persistentSlices_.erase(it);
    }
    else
    {
      ++it;
    }
  }
}

void SliceService::releasePersistentSlice(int printIndex)
{
  if (printIndex < 0)
    return;
  if (persistentSlices_.erase(printIndex) > 0)
    qInfo("[SliceService] persistent print released (plate removed) print id %d", printIndex);
}

void SliceService::removePlateResult(int plateIndex)
{
  const int key = resultKeyForPlateIndex(plateIndex);
  if (key >= 0)
    invalidatePlateKey(key);
}

void SliceService::invalidatePlateKey(int key)
{
  if (key == lastOutcomeKey_)
    lastSliceOutcome_ = {};
  if (activeRequest_) {
    if (const auto token = activeRequest_->plates.value(key))
      token->cancel();
  }

  previewCache_.removeByPlateKey(key);
  const int plateIndex = plateIndexForResultKey(key);
  if (plateIndex >= 0)
    setDomainResultValid(plateIndex, false);
  if (!plateResults_.remove(key))
    return;

  const bool clearedOutput = activeResultKey_ == key;
  if (clearedOutput) {
    setActiveResultKey(-1);
    if (!slicing()) {
      progress_ = 0;
      sliceState_ = State::Idle;
      statusLabel_ = QStringLiteral("Waiting to slice");
      emit progressChanged();
    }
    publishPlateArtifacts();
  }
  emit resultChanged();
  if (clearedOutput)
    emit sliceResultCleared();
  emit stateChanged();
  emit sliceStateChanged();
}

void SliceService::setBedShape(const QVector<QPointF> &pointsMm)
{
  bedShape_ = pointsMm;
}

bool SliceService::exportPlateCachedData(int plateIndex, const QString &dir, QString &error)
{
  const int key = resultKeyForPlateIndex(plateIndex);
  const auto it = persistentSlices_.find(key);
  if (it == persistentSlices_.end() || !it->second || !it->second->print)
  {
    error = tr("No sliced result for plate %1").arg(plateIndex + 1);
    return false;
  }
  // export_cached_data creates only the leaf plate directory.
  QDir().mkpath(QFileInfo(dir).absolutePath());
  const int ret = it->second->print->export_cached_data(QDir(dir).absolutePath().toStdString(), false);
  if (ret != 0)
  {
    error = tr("export_cached_data failed for plate %1 (code %2)").arg(plateIndex + 1).arg(ret);
    return false;
  }
  error.clear();
  return true;
}

void SliceService::setCalibParams(int mode, double start, double end, double step,
                                  bool printNumbers, int testModel,
                                  double freqStartX, double freqEndX,
                                  double freqStartY, double freqEndY,
                                  const QString &shaperType, bool nozzleBasedResize, double vfaLayerHeight,
                                  const QList<double> &speeds, const QList<double> &accelerations)
{
  calibConfig_ = {mode,   start,       end,      step,    printNumbers, testModel,
                  freqStartX, freqEndX, freqStartY, freqEndY,
                  shaperType.toStdString(), nozzleBasedResize, vfaLayerHeight, speeds, accelerations};
}
