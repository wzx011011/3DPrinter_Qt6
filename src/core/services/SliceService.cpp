// Include libslic3r headers BEFORE Qt so Qt's `emit` macro cannot collide
// with identifiers inside OrcaSlicer headers.
#include <libslic3r/GCode/GCodeProcessor.hpp>
#include <libslic3r/GCodeWriter.hpp>
#include <libslic3r/I18N.hpp>
#include <libslic3r/Model.hpp>
#include <libslic3r/Print.hpp>
#include <libslic3r/PrintConfig.hpp>
#include <libslic3r/Utils.hpp>
#include <tbb/task_arena.h>

#include "SliceService.h"
#include "SliceDataCache.h"
#include "Slic3rEngineMutex.h"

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
#include <chrono>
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
    Slic3r::ConfigOptionFloat *height = nullptr; // consumed once, before the first swap
    bool applied = false;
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
// Keep complete, unformatted warnings discoverable by lupdate.
static constexpr const char *retranslatableWarnings[] = {
    QT_TRANSLATE_NOOP("SlicerEngine", "A gradient mixed filament is used, but 'Mixed color sublayer' is disabled. The gradient will not be printed."),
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
  // Preserve complete warning source keys across the worker boundary.
  // Other engine strings may be format templates and must be translated here.
  for (const char *key : retranslatableWarnings)
    if (qstrcmp(source, key) == 0)
      return source;
  return QCoreApplication::translate("SlicerEngine", source).toStdString();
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

    std::unique_lock engineLock(OWzx::slic3rEngineMutex());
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
      // Preparation precedes the first engine milestone (mesh slicing at 5%).
      emitThrottledProgress(qBound(1, progress / 6, 4), label);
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
    auto &engine = job.persistentSlot->print;
    const auto unregister = qScopeGuard([&] { job.cancellation->setPrint(nullptr); });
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
      // Layer numbers change at engine speed. The panel reports the stage.
      const QString label = st.text.empty() ? QObject::tr("Slicing")
          : st.text.rfind("Generating G-code", 0) == 0 ? QObject::tr("Generating G-code")
          : QCoreApplication::translate("SlicerEngine", st.text.c_str());
      emitThrottledProgress(p, label);
    };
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
    OWzx::SliceConfigBuilder::preparePlateMixes(config, job.configInputs, *modelForSlicePtr);
    // Print::apply already builds layer ranges. A non-positive layer height
    // can stall it before the subsequent geometry validation is reached.
    const auto errors = config.validate();
    if (!errors.empty()) {
      const auto &[key, reason] = *errors.begin();
      throw std::runtime_error(key + ": " + reason);
    }
    job.persistentSlot->cacheConfigDigest = OWzx::SliceDataCache::configDigest(config);
    const auto apply = [&] {
      job.cancellation->setPrint(engine.get());
      if (job.targetPlateIndex >= 0)
        engine->set_plate_index(job.targetPlateIndex);
      engine->set_plate_origin(job.plateOrigin);
      engine->is_BBL_printer() = job.configInputs.isBblPrinter;
      engine->set_status_callback(printStatusCb);
      // Slicing.cpp:258 reads layer_height unconditionally, even for a
      // range imported with only other overrides. Print::apply copies the
      // ranges. Restore the reusable input so the next job inherits anew.
      const auto restore = qScopeGuard([&] {
        for (auto &[range, fallback] : job.rangeFallbacks)
          if (fallback.applied) {
            std::swap(*range, fallback.config);
            fallback.applied = false;
          }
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
            // The resolved height is the same for both applies. The
            // option pointer must never be reused after a config swap.
            if (fallback.height)
              std::exchange(fallback.height, nullptr)->value = height;
            std::swap(range, fallback.config);
            fallback.applied = true;
          }
        }
      }
      engine->apply(*modelForSlicePtr, config);
    };
    apply();

    if (OWzx::SliceConfigBuilder::fitWipeTowerToPrintableArea(config, *engine)) {
      job.persistentSlot->cacheConfigDigest = OWzx::SliceDataCache::configDigest(config);
      apply();
    }

    if (job.calibMode != 0) {
      // Overhang provini switch temperatures via discrete custom G-code.
      if (!(cp.mode == Slic3r::CalibMode::Calib_Temp_Tower && cp.test_model >= 1
            && config.opt_bool("belt_printer")))
        engine->set_calib_params(cp);
      job.persistentSlot->calibParamsApplied = true;
    }

    if (job.cancellation->cancelled.load()) {
      engine->cancel();
      throw std::runtime_error("Slicing cancelled");
    }

    {
      std::vector<Slic3r::StringObjectException> validationWarnings;
      Slic3r::Polygons collisionPolygons;
      std::vector<std::pair<Slic3r::Polygon, float>> heightPolygons;
      stepRecorder->record(QStringLiteral("validate"),
                           QObject::tr("Pre-slice validation"), 24);
      Slic3r::StringObjectException validationError = engine->validate(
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
      const QDir plateDir(QDir(job.loadCachedDataDir).filePath(QString::number(job.targetPlateIndex + 1)));
      try {
        usedCachedData = OWzx::SliceDataCache::load(plateDir, *job.persistentSlot);
      } catch (const std::exception &) {
        // File-system errors and malformed engine payloads are misses.
        usedCachedData = false;
      }
      if (job.cancellation->cancelled.load())
        throw std::runtime_error("Slicing cancelled");
      if (usedCachedData) {
        engine->process(nullptr, true);
        stepRecorder->record(QStringLiteral("cache_hit"), QStringLiteral("Verified cached layers"), 25);
      } else {
        if (stepWarningCb)
          stepWarningCb(QObject::tr("Cached slice data not usable — slicing normally"), false);
        // load_cached_data clears layers before it parses them. Never
        // process a partial Print or one with old steps marked DONE.
        job.cancellation->setPrint(nullptr);
        out.reusedPersistentPrint = false;
        engine = std::make_unique<Slic3r::Print>();
        apply();
      }
    }
    auto &print = *engine;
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
    auto info = std::make_shared<OWzx::PlateSliceExportInfo>(
        OWzx::SliceArtifactExtractor::extractSliceInfo(print, *processorResult));
    info->outputPath = result.outputPath;
    info->outputVersion = OWzx::ExportDestination::fileVersion(result.outputPath);
    if (info->outputVersion.size <= 0)
      throw std::runtime_error("G-code export verification failed");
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

    if (!processorResult->moves.empty()) {
      emitThrottledProgress(95, QObject::tr("Preparing preview"));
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
      // The artifact extractor already checked the back-transformed
      // envelope for belts. The raw vertices are in machine coordinates.
      if (print.config().belt_printer.value && processorResult->belt_tilt_angle > 0.f)
        bed.polygonMm.clear();
      if (job.buildPreviewPackage) {
        for (const Slic3r::PrintObject *obj : print.objects())
          bed.shellZOffsetMm = std::max(bed.shellZOffsetMm,
                                        obj->slicing_parameters().object_print_z_min);
        out.previewPackage = OWzx::PreviewGeometryBuilder::buildFromProcessorResult(
            *processorResult, result.outputPath, job.packOptions, bed);
        info->toolpathOutside |= !out.previewPackage->toolpathsContainedInBed;
        out.previewPackage->toolpathsContainedInBed = !info->toolpathOutside;
        processorResult.reset();
      } else {
        info->toolpathOutside |= !OWzx::toolpathsContainedInBed(*processorResult, bed);
        out.processorResult = std::move(processorResult);
      }
    }
    result.sliceInfo = std::move(info);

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
  Origin origin = Origin::Manual;
  bool batch = false;
  bool cancelled = false;
  /// Calibration multi-plate run (startCalibrationPlates): the sweep is one
  /// unit - a failed or cancelled run leaves no per-plate results behind.
  bool calibrationPlates = false;
  int remaining = 0;
  // Only the GUI thread updates these records, keyed by stable print identity.
  struct PlateProgress {
    int percent = 0;
    QString stage;
    bool settled = false;
  };
  QMap<int, PlateProgress> progress;
  int reused = 0;
  QString firstError;
  QHash<int, std::shared_ptr<PlateCancellation>> plates;
  std::map<int, OWzx::SlicePlateJobOutput> pendingCalibrationResults;
  std::shared_ptr<const OWzx::PreviewRenderPackage> uncachedPreview;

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
  OWzx::initializeEnginePaths();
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
  for (const char *key : retranslatableWarnings) {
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
bool SliceService::canSwitchPlate() const { return !blocksEditing(); }

bool SliceService::automaticSlice() const
{
  return automaticGeneration_ != 0
      && automaticGeneration_ == (activeRequest_ ? activeRequest_->generation : sliceGeneration_);
}

bool SliceService::canAdoptAutomaticSlice(int plateIndex) const
{
  if (!activeRequest_ || !automaticSlice() || activeRequest_->generation != sliceGeneration_)
    return false;
  const auto token = activeRequest_->plates.value(resultKeyForPlateIndex(plateIndex));
  return token && !token->cancelled.load();
}

bool SliceService::adoptAutomaticSlice(int plateIndex)
{
  if (!canAdoptAutomaticSlice(plateIndex))
    return false;
  automaticGeneration_ = 0;
  emit sliceAdopted();
  emit progressChanged();
  return true;
}

bool SliceService::detachAutomaticSlice()
{
  if (!activeRequest_ || !automaticSlice())
    return false;
  activeRequest_->cancel();
  activeRequest_.reset();
  automaticGeneration_ = 0;
  if (!exportActive_) {
    sliceState_ = activeResult() ? State::Completed : State::Idle;
    progress_ = activeResult() ? 100 : 0;
    statusLabel_ = activeResult()
        ? QObject::tr("Slice complete")
        : QStringLiteral("Waiting to slice");
  }
  emit slicingChanged();
  emit progressChanged();
  emit stateChanged();
  emit sliceStateChanged();
  return true;
}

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
  if (!activeRequest_ || activeRequest_->generation != sliceGeneration_)
    return indices;
  const auto &plates = activeRequest_->plates;
  indices.reserve(plates.size());
  for (auto it = plates.cbegin(); it != plates.cend(); ++it) {
    const int index = plateIndexForResultKey(it.key());
    if (index >= 0 && !it.value()->cancelled.load())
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
  pendingBatchReplacements_.clear();
  ++sliceGeneration_;
  if (activeRequest_)
    activeRequest_->cancel();

  setActiveResultKey(-1);
  lastProfileKey_ = -1;
  if (!exportActive_) {
    progress_ = 0;
    sliceState_ = State::Idle;
    statusLabel_ = QStringLiteral("Waiting to slice");
  }
  lastSliceOutcome_ = {};
  plateResults_.clear();
  previewCache_.clear();
  if (!preservePrints)
    persistentSlices_.clear();
  setAllDomainResultsValid(false);
  const auto generation = sliceGeneration_;
  emit sliceResultsInvalidated(-1);
  if (generation != sliceGeneration_)
    return;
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

Slic3r::DynamicPrintConfig SliceService::makeResolvedFullPlateConfig(
    int plateIndex,
    const QHash<QString, QVariant> *mergedOverride,
    const QStringList *slotNamesOverride,
    const QList<QHash<QString, QVariant>> *slotValuesOverride,
    const QStringList *slotColoursOverride,
    const QHash<QString, QVariant> *mixedFilamentOverride) const
{
  OWzx::SliceConfigInputs inputs;
  if (projectService_ && plateIndex >= 0 && plateIndex < projectService_->plateCount()) {
    fillCalibrationConfigInputs(inputs, plateIndex, {}, false);
  } else {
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
    inputs.mergedPresetConfig = mergedPresetConfig_;
    inputs.filamentSlotNames = filamentSlotNames_;
    inputs.filamentSlotValues = filamentSlotValues_;
    inputs.filamentSlotColours = filamentSlotColours_;
    inputs.mixedFilamentConfig = mixedFilamentConfig_;
  }
  if (mergedOverride)
    inputs.mergedPresetConfig = *mergedOverride;
  if (slotNamesOverride)
    inputs.filamentSlotNames = *slotNamesOverride;
  if (slotValuesOverride)
    inputs.filamentSlotValues = *slotValuesOverride;
  if (slotColoursOverride)
    inputs.filamentSlotColours = *slotColoursOverride;
  if (mixedFilamentOverride)
    inputs.mixedFilamentConfig = *mixedFilamentOverride;
  const QString vendor =
      inputs.mergedPresetConfig.value(QStringLiteral("printer_settings_id")).toString()
      + QLatin1Char(' ')
      + inputs.mergedPresetConfig.value(QStringLiteral("printer_model")).toString();
  inputs.isBblPrinter =
      vendor.contains(QLatin1String("Bambu Lab"), Qt::CaseInsensitive)
      || vendor.contains(QLatin1String("BBL"), Qt::CaseInsensitive);
  return OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs);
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

void SliceService::startCurrentPlate(const OWzx::CalibrationMaterial &material, Origin origin)
{
  if (origin == Origin::Automatic && (slicing() || exportActive_ || calibrationArmed()))
    return;
  const bool supersedeAutomatic = (origin == Origin::Manual && slicing() && automaticSlice());
  if ((slicing() && !supersedeAutomatic) || exportActive_) {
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
  if (supersedeAutomatic && activeRequest_)
    activeRequest_->cancel();
  startSliceJobs({projectService_->currentPlateIndex()}, false, material, false, {}, origin);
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
  try {
    const auto resolved = OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs);
    return OWzx::CalibrationSliceOverlay::planPaPattern(resolved, params, inputs.isBblPrinter);
  } catch (const std::exception &) {
    // Invalid configuration and impossible footprints both reject the run
    // before any plate is built or any one-shot parameters are armed.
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

bool SliceService::startSliceAllPlates(const QList<int> &plateIndices)
{
  const bool supersedeAutomatic = slicing() && automaticSlice();
  if ((slicing() && !supersedeAutomatic) || exportActive_ || !projectService_)
    return false;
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
    return false;
  if (pendingPlates.isEmpty()) {
    if (supersedeAutomatic)
      detachAutomaticSlice();
    const int current = projectService_->currentPlateIndex();
    const int targetPlate = hasPlateResult(current) ? current : uniquePlates.first();
    int succeeded = int(uniquePlates.size());
    if (resultPlateIndex() != targetPlate) {
      const quint64 generation = sliceGeneration_;
      activatePlateResult(targetPlate);
      if (generation != sliceGeneration_)
        return false;
      succeeded = int(std::count_if(uniquePlates.cbegin(), uniquePlates.cend(),
                                    [this](int index) { return hasPlateResult(index); }));
    }
    // A manual cache hit publishes synchronously, bypassing beginSlice.
    automaticGeneration_ = 0;
    emit sliceAllCompleted(succeeded, int(uniquePlates.size()) - succeeded);
    return true;
  }
  if (supersedeAutomatic && pendingPlates.size() == 1
      && canAdoptAutomaticSlice(pendingPlates.first())) {
    activeRequest_->batch = true;
    activeRequest_->reused = int(uniquePlates.size() - 1);
    automaticGeneration_ = 0;
    emit sliceAdopted();
    publishSliceProgress(activeRequest_);
    return true;
  }
  if (supersedeAutomatic && activeRequest_)
    activeRequest_->cancel();
  startSliceJobs(pendingPlates, true, {}, false, {}, Origin::Manual,
                 int(uniquePlates.size() - pendingPlates.size()));
  return slicing();
}

QVariantMap SliceService::sliceActivity() const
{
  const auto &request = activeRequest_;
  if (!request || request->generation != sliceGeneration_)
    return {};

  QVariantList rows;
  QVariantMap percentages;
  for (auto it = request->progress.cbegin(); it != request->progress.cend(); ++it) {
    if (it->settled || request->plates.value(it.key())->cancelled.load())
      continue;
    const int index = plateIndexForResultKey(it.key());
    if (index < 0)
      continue;
    rows.append(QVariantMap{{"index", index}, {"percent", it->percent}, {"stage", it->stage}});
    percentages.insert(QString::number(index), it->percent);
  }
  const int total = request->reused + int(request->plates.size());
  return {{"total", total}, {"processed", total - request->remaining},
          {"automatic", automaticSlice()}, {"cancelling", request->cancelled},
          {"rows", rows}, {"percentages", percentages}};
}

void SliceService::publishSliceProgress(const std::shared_ptr<SliceRequest> &request)
{
  if (activeRequest_ != request || request->generation != sliceGeneration_ || request->cancelled)
    return;
  const int total = request->reused + int(request->plates.size());
  int sum = (total - request->remaining) * 100;
  for (const auto &plate : std::as_const(request->progress))
    if (!plate.settled)
      sum += plate.percent;
  progress_ = qMin(99, sum / total);
  emit progressChanged();
  if (activeRequest_ == request && request->generation == sliceGeneration_ && !request->cancelled)
    emit progressUpdated(progress_, statusLabel_);
}

void SliceService::beginSlice(const std::shared_ptr<SliceRequest> &request, const QString &label)
{
  pendingBatchReplacements_.clear();
  // Install every cancellation before the first signal. A direct slot can
  // edit a plate even while the GUI is announcing the start of a batch.
  request->generation = ++sliceGeneration_;
  automaticGeneration_ = request->origin == Origin::Automatic ? request->generation : 0;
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
  progress_ = request->reused * 100 / (request->remaining + request->reused);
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
                                  const OWzx::PaPatternPlan &patternPlan, Origin origin, int reusedPlates)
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
  request->origin = origin;
  request->reused = reusedPlates;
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
  const int total = int(jobs->size());
  qInfo("[SliceService] slice start plates=%d source=%s", total, qPrintable(sourcePath));
  beginSlice(request, batch ? QObject::tr("Slicing %1 plates").arg(total)
                            : QStringLiteral("Preparing slice"));

  const auto nextIdx = std::make_shared<std::atomic_int>(0);
  const QPointer<SliceService> receiver(this);
  const int workerCount = std::min(total, 2);

  for (int w = 0; w < workerCount; ++w) {
    sliceFutures_.append(QtConcurrent::run(
        [receiver, jobs, nextIdx, total, request, outcomePromise]() {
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
            auto progressCb = [receiver, request, token, key = job.targetResultKey](int p, const QString &label) {
              if (!receiver || token->cancelled.load())
                return;
              QMetaObject::invokeMethod(receiver, [receiver, request, token, key, p, label]() {
                if (!receiver || receiver->activeRequest_ != request || token->cancelled.load())
                  return;
                auto &plate = request->progress[key];
                if (plate.settled)
                  return;
                // Engine stages may restart their percentage. Reserve 100 for
                // accepted completion, including the preview and G-code.
                const int percent = qBound(plate.percent, p, 99);
                // Preserve stage transitions even on fast CLI jobs. The
                // worker already throttles repeated ticks for each stage.
                if (plate.percent == percent && plate.stage == label)
                  return;
                plate.percent = percent;
                plate.stage = label;
                receiver->statusLabel_ = label;
                receiver->publishSliceProgress(request);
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

            const auto runJob = [&] {
              return std::make_shared<OWzx::SlicePlateJobOutput>(
                  executePlateSliceJob(job, progressCb, warningCb));
            };
            // Restrict only this speculative job's TBB arena, never the process-wide pool.
            std::shared_ptr<OWzx::SlicePlateJobOutput> out;
            if (request->origin == Origin::Automatic) {
              tbb::task_arena arena(std::max(1, QThread::idealThreadCount() / 2));
              out = arena.execute(runJob);
            } else {
              out = runJob();
            }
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

void SliceService::storePlateResult(SliceRequest &request, int plateIndex, OWzx::SlicePlateJobOutput &out)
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
    if (!previewCache_.insert(out.result.outputPath, key, out.previewPackage)
        && (!request.batch || (projectService_ && projectService_->currentPlateIndex() == plateIndex)))
      request.uncachedPreview = std::move(out.previewPackage);
  } else if (out.processorResult && !out.processorResult->moves.empty()) {
    activeProcessorResult_ = std::move(out.processorResult);
  }
  if (auto *plates = projectService_ ? projectService_->plateListMut() : nullptr)
    if (auto *plate = plates->plate(plateIndex))
      plate->setSliceOutputChecks(out.result.sliceInfo);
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
    storePlateResult(*request, plateIndexForResultKey(key), out);
  } else if (currentPlate()) {
    if (request->firstError.isEmpty())
      request->firstError = out.errorText;
    if (out.result.source != int(ResultSource::PreviousGCode))
      emit plateSliceFailed(plateIndexForResultKey(key), out.errorText, key, request->generation);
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
    publishingPreview_ = request->uncachedPreview;
    emit resultChanged();
    publishingPreview_.reset();
    publishSuccess();
  }

  request->progress[key].settled = true;
  if (--request->remaining > 0) {
    publishSliceProgress(request);
    return;
  }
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
      storePlateResult(*request, plateIndexForResultKey(resultKey), output);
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
  publishingPreview_ = request->uncachedPreview;
  emit resultChanged();
  publishingPreview_.reset();
  request->uncachedPreview.reset();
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
  if (const auto package = publishingPreview_.lock();
      package && package->plateResultKey == activeResultKey_ && package->sourceGcodePath == gcodePath
      && activeResult() && activeResult()->resultId == package->resultId)
    return {package, package->sourceIndex};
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
  emit sliceCancelRequested();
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

  const auto version = OWzx::ExportDestination::fileVersion(localPath);
  const auto *previous = resultForPlateIndex(targetPlateIndex);
  if (previous && previous->sliceInfo && previous->outputPath == localPath
      && !(previous->sliceInfo->outputVersion == version)) {
    invalidatePlateKey(targetResultKey);
    failSliceStart(QObject::tr("G-code export verification failed"));
    return false;
  }
  auto out = std::make_shared<OWzx::SlicePlateJobOutput>();
  out->targetResultKey = targetResultKey;
  auto &metadata = out->result;
  // Re-parsing a generated file cannot reconstruct GCode.cpp's final
  // quality checks. Preserve the original verdict even through aliases.
  for (const auto &known : std::as_const(plateResults_)) {
    if (!known.sliceInfo || !(known.sliceInfo->outputVersion == version))
      continue;
    metadata = known;
    break;
  }
  auto previousBed = bedShape_;
  const auto merged = mergedPresetConfig_;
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
       plateOrigin, packOptionsSnapshot, buildPreviewPackage, version, previousBed, merged]()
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
          const QString vendor =
              merged.value(QStringLiteral("printer_settings_id")).toString()
              + QLatin1Char(' ')
              + merged.value(QStringLiteral("printer_model")).toString();
          bool isBbl = vendor.contains(QLatin1String("Bambu Lab"), Qt::CaseInsensitive)
              || vendor.contains(QLatin1String("BBL"), Qt::CaseInsensitive);
          if (!isBbl) {
            QFile probe(localPath);
            if (probe.open(QIODevice::ReadOnly)) {
              const QByteArray head = probe.read(65536);
              if (head.contains("; BambuStudio")
                  || head.contains("; generated by BambuStudio")
                  || head.contains("; CHANGE_LAYER")
                  || head.contains("; FEATURE:")) {
                isBbl = true;
              }
            }
          }
          auto processorResult = std::make_shared<Slic3r::GCodeProcessorResult>();
          {
            // Serialize access to GCodeProcessor::s_IsBBLPrinter across slice
            // workers and preview loaders while allowing prompt cancellation.
            std::unique_lock engineLock(OWzx::slic3rEngineMutex(), std::defer_lock);
            while (!engineLock.try_lock_for(std::chrono::milliseconds(50))) {
              if (token->cancelled.load())
                throw std::runtime_error("Slicing cancelled");
            }
            if (token->cancelled.load())
              throw std::runtime_error("Slicing cancelled");
            print.is_BBL_printer() = isBbl;
            print.export_gcode_from_previous_file(localPath.toStdString(), processorResult.get());
          }
          const QString estimate = OWzx::SliceArtifactExtractor::formatDurationLabel(
              processorResult->print_statistics.modes[0].time);
          if (!estimate.isEmpty())
            out->result.estimatedTimeLabel = estimate;
          if (!(OWzx::ExportDestination::fileVersion(localPath) == version))
            throw std::runtime_error("G-code export verification failed");
          if (!token->cancelled.load()) {
            OWzx::PreviewBedContext bed;
            auto &captured = out->result.sliceInfo;
            if (!captured) {
              auto info = std::make_shared<OWzx::PlateSliceExportInfo>(
                  OWzx::SliceArtifactExtractor::extractSliceInfo(print, *processorResult));
              info->outputPath = localPath;
              info->outputVersion = version;
              bed.polygonMm = previousBed;
              if (bed.polygonMm.isEmpty())
                for (const auto &pt : processorResult->printable_area)
                  bed.polygonMm.append({pt.x(), pt.y()});
              for (auto &pt : bed.polygonMm)
                pt += QPointF(plateOrigin.x(), plateOrigin.y());
              bed.maxPrintHeightMm = merged.value(QStringLiteral("printable_height"),
                                                 processorResult->printable_height).toDouble();
              // Belt G-code stores machine travel in Z; skip raw Cartesian XY bounds.
              if (merged.value(QStringLiteral("belt_printer")).toBool() && processorResult->belt_tilt_angle > 0.f)
                bed.polygonMm.clear();
              info->toolpathOutside |= !OWzx::toolpathsContainedInBed(*processorResult, bed);
              const double limit = merged.value(QStringLiteral("machine_max_printed_mass")).toDouble();
              if (limit > EPSILON) {
                double bedMass = 0;
                for (const auto &filament : std::as_const(info->filaments))
                  bedMass += filament.usedG;
                for (const auto &[id, volume] : processorResult->print_statistics.flush_per_filament)
                  if (size_t(id) < processorResult->filament_densities.size())
                    bedMass -= volume * processorResult->filament_densities[size_t(id)] * 0.001;
                if (bedMass > limit)
                  info->gcodeCheckErrorCode |= 1 << 11;
              }
              captured = std::move(info);
            }
            if (buildPreviewPackage && !processorResult->moves.empty()) {
              out->previewPackage = OWzx::PreviewGeometryBuilder::buildFromProcessorResult(
                  *processorResult, localPath, packOptionsSnapshot);
              out->previewPackage->toolpathsContainedInBed = !captured->toolpathOutside;
            } else if (!processorResult->moves.empty()) {
              out->processorResult = std::move(processorResult);
            }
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

QString SliceService::exportBusyReason() const
{
  if (slicing())
    return QObject::tr("Cannot export while slicing");
  if (exportActive_)
    return QObject::tr("A G-code export is already in progress");
  if (projectService_) {
    if (projectService_->loading())
      return ProjectService::tr("已有任务正在加载");
    if (projectService_->isSaving())
      return ProjectService::tr("已有保存任务进行中");
    if (projectService_->isExportingGcode3mf() || projectService_->isExportingProject3mf())
      return ProjectService::tr("3MF export already in progress");
  }
  return {};
}

QString SliceService::exportBlockReason(int plateIndex) const
{
  const QString busy = exportBusyReason();
  if (!busy.isEmpty())
    return busy;
  const auto *result = resultForPlateIndex(plateIndex);
  const auto *plates = projectService_ ? projectService_->plateListConst() : nullptr;
  const auto *plate = plates ? plates->plate(plateIndex) : nullptr;
  if (result && result->sliceInfo && result->sliceInfo->blocksPrint())
    return OWzx::SliceArtifactExtractor::exportBlockReason(*result->sliceInfo);
  if (plate && plate->toolpathOutside())
    return QObject::tr("G-code exceeds the printable area or height");
  if (!result || result->outputPath.isEmpty() || !result->sliceInfo || !result->sliceInfo->valid
      || !plate || !plate->isSliceResultReadyForPrint() || plate->sliceOutputChecks() != result->sliceInfo.get())
    return QObject::tr("No G-code result for plate %1").arg(plateIndex + 1);
  if (!(OWzx::ExportDestination::fileVersion(result->outputPath) == result->sliceInfo->outputVersion))
    return QObject::tr("G-code export verification failed");
  return {};
}

bool SliceService::exportGCodeToPath(const QString &targetPath)
{
  return exportSourceToPath(resultPlateIndex(), targetPath, true);
}

bool SliceService::exportNewGCodeToPath(const QString &targetPath)
{
  return exportNewPlateGCodeToPath(resultPlateIndex(), targetPath);
}

bool SliceService::exportNewPlateGCodeToPath(int plateIndex, const QString &targetPath,
                                            std::function<bool()> authorized, ExportCompletion done)
{
  return exportSourceToPath(plateIndex, targetPath, false, std::move(authorized), std::move(done));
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
  return exportSourceToPath(plateIndex, targetPath, true);
}

bool SliceService::exportAllPlateGCodeToDirectory(const QString &directoryPath, const QString &baseName,
                                                  const QStringList &approvedPaths)
{
  if (!exportBusyReason().isEmpty())
    return false;
  const auto fail = [&](const QString &reason) {
    OWzx::GCodeExportService::logExportFailure(QStringLiteral("all"), {}, directoryPath, reason);
    setExportStatus(sliceState_, progress_, reason);
    emit exportFailed(reason);
    return false;
  };
  if (!projectService_ || !projectService_->isAllSliceResultReadyForExport()) {
    for (int i = 0; projectService_ && i < projectService_->plateCount(); ++i) {
      const auto *result = resultForPlateIndex(i);
      if (result && result->sliceInfo && result->sliceInfo->blocksPrint()
          && projectService_->isPlatePrintable(i) && !projectService_->isPlateLocked(i))
        return fail(exportBlockReason(i));
    }
    return fail(QObject::tr("Not all plates are ready for export"));
  }

  const QString localDirectory = OWzx::urlToLocalPath(directoryPath);
  if (localDirectory.trimmed().isEmpty() || localDirectory.contains(QChar::Null))
    return fail(QObject::tr("Choose a G-code export directory"));
  QDir dir(localDirectory);
  if (!dir.exists() && !dir.mkpath(QStringLiteral(".")))
    return fail(QObject::tr("Failed to create export directory"));

  QString stem = OWzx::GCodeExportService::sanitizeFileStem(baseName);
  if (baseName.trimmed().isEmpty())
  {
    stem = OWzx::GCodeExportService::sanitizeFileStem(projectService_ ? projectService_->projectName() : QString{});
    if (stem == QStringLiteral("output") && projectService_)
      stem = OWzx::GCodeExportService::sanitizeFileStem(QFileInfo(projectService_->sourceFilePath()).completeBaseName());
  }

  const auto protectedPaths = OWzx::ExportDestination::protectedPaths(projectService_);
  QList<OWzx::GCodePlateExportJob> jobs;
  QStringList existing;
  QMap<QString, OWzx::SliceFileVersion> replacements;
  for (int index = 0; index < projectService_->plateCount(); ++index) {
    const auto *result = resultForPlateIndex(index);
    if (projectService_->isPlateLocked(index) || !projectService_->isPlatePrintable(index))
      continue;
    if (!result && projectService_->plateObjectCount(index) == 0)
      continue;
    QString error = exportBlockReason(index);
    if (!error.isEmpty())
      return fail(error);
    OWzx::GCodePlateExportJob job;
    job.sourceAbs = result->outputPath;
    job.sourceVersion = result->sliceInfo->outputVersion;
    job.outputOwner = result->outputOwner;
    job.targetAbs = dir.absoluteFilePath(stem + QStringLiteral("_plate%1.gcode").arg(index + 1));
    job.protectedPaths = protectedPaths;
    job.postProcessScripts = result->sliceInfo->postProcessScripts;
    job.postProcessEnv = result->sliceInfo->postProcessEnv;
    job.replaceExisting = true;
    if (!OWzx::GCodeExportService::prepareJob(job, error))
      return fail(error);
    if (job.destination.replacesFile()) {
      existing.append(job.targetAbs);
      replacements.insert(job.targetAbs, job.destination.approved);
    }
    jobs.append(std::move(job));
  }

  if (jobs.isEmpty())
    return fail(QObject::tr("No sliced plates to export"));

  // A script may redirect its own output, but cannot take the name
  // assigned to another plate even before that file has been created.
  for (auto &job : jobs) {
    if (job.postProcessScripts.isEmpty())
      continue;
    for (const auto &other : std::as_const(jobs))
      if (other.targetAbs != job.targetAbs)
        job.protectedPaths.append(other.targetAbs);
  }

  // A folder pick cannot approve individual files. Confirm again if the
  // same name now refers to another file or its contents have changed.
  if (!existing.isEmpty() && (existing != approvedPaths || replacements != pendingBatchReplacements_)) {
    pendingBatchReplacements_ = replacements;
    emit batchGcodeOverwriteRequested(dir.absolutePath(), baseName, existing);
    return false;
  }
  pendingBatchReplacements_.clear();

  activeExportCancelFlag_ = std::make_shared<std::atomic_bool>(false);
  const quint64 generation = ++exportGeneration_;
  const QPointer<SliceService> receiver(this);
  const auto cancelFlag = activeExportCancelFlag_;

  setExportStatus(State::Exporting, 0, QObject::tr("Exporting G-code"));
  emit exportStarted(statusLabel_);

  exportAllFuture_ = QtConcurrent::run([receiver, cancelFlag, jobs, generation]() {
    const auto onOverallProgress = [receiver, generation](int overall) {
      if (receiver)
        receiver->queueExportProgress(generation, overall);
    };

    const OWzx::GCodeBatchExportOutcome batch =
        OWzx::GCodeExportService::copyPlateBatchChunked(jobs, cancelFlag, onOverallProgress);

    if (!receiver)
      return;

    QMetaObject::invokeMethod(receiver, [receiver, batch, generation]() {
      if (!receiver || receiver->exportGeneration_ != generation)
        return;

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

      receiver->setExportStatus(State::Completed, 100, QObject::tr("Exported all sliced plates"));
      for (const QString &path : batch.exportedPaths)
        emit receiver->exportFinished(path);
    }, Qt::QueuedConnection);
  });

  return true;
}

void SliceService::setExportStatus(State state, int progress, const QString &label)
{
  const bool wasExporting = exportActive_;
  exportActive_ = state == State::Exporting;
  if (!exportActive_)
    activeExportCancelFlag_.reset();
  sliceState_ = state;
  progress_ = qBound(0, progress, 100);
  statusLabel_ = label;
  if (wasExporting != exportActive_)
    emit exportingChanged();
  emit progressChanged();
  emit stateChanged();
  emit sliceStateChanged();
}

bool SliceService::exportSourceToPath(int plateIndex, const QString &targetPath, bool allowReplacement,
                                      std::function<bool()> authorized, ExportCompletion done)
{
  // A rejected second request has no terminal signal of its own. The
  // first job still owns progress, status and completion.
  if (!exportBusyReason().isEmpty())
    return false;
  const auto fail = [&](const QString &reason) {
    OWzx::GCodeExportService::logExportFailure(QStringLiteral("single"), plateOutputPath(plateIndex), targetPath, reason);
    setExportStatus(sliceState_, progress_, reason);
    emit exportFailed(reason);
    return false;
  };
  QString error = exportBlockReason(plateIndex);
  if (!error.isEmpty())
    return fail(error);
  const auto *result = resultForPlateIndex(plateIndex);
  const auto checks = result->sliceInfo;
  OWzx::GCodePlateExportJob job;
  job.sourceAbs = result->outputPath;
  job.sourceVersion = result->sliceInfo->outputVersion;
  job.outputOwner = result->outputOwner;
  job.targetAbs = OWzx::urlToLocalPath(targetPath);
  job.replaceExisting = allowReplacement;
  job.protectedPaths = OWzx::ExportDestination::protectedPaths(projectService_);
  job.postProcessScripts = result->sliceInfo->postProcessScripts;
  job.postProcessEnv = result->sliceInfo->postProcessEnv;
  if (!OWzx::GCodeExportService::prepareJob(job, error))
    return fail(error);

  activeExportCancelFlag_ = std::make_shared<std::atomic_bool>(false);
  const quint64 generation = ++exportGeneration_;
  const QPointer<SliceService> receiver(this);
  const auto cancelFlag = activeExportCancelFlag_;
  if (!allowReplacement) {
    // A tool request can outlive its connection or the plate it addressed.
    // GUI Save As deliberately retains the snapshot selected by the user.
    auto stillCurrent = [receiver, plateIndex, id = result->resultId, guard = std::move(authorized)] {
      if ((guard && !guard()) || !receiver)
        return false;
      const auto *current = receiver->resultForPlateIndex(plateIndex);
      const auto *plates = receiver->projectService_ ? receiver->projectService_->plateListConst() : nullptr;
      const auto *plate = plates ? plates->plate(plateIndex) : nullptr;
      return current && current->resultId == id && plate && plate->isSliceResultReadyForPrint()
          && plate->sliceOutputChecks() == current->sliceInfo.get();
    };
    job.canPublish = OWzx::ExportDestination::workerGuard(this, std::move(stillCurrent), cancelFlag);
  }
  setExportStatus(State::Exporting, 0, QObject::tr("Exporting G-code"));
  emit exportStarted(statusLabel_);

  exportCopyFuture_ = QtConcurrent::run([receiver, cancelFlag, job, generation, plateIndex, checks,
                                         done = std::move(done)]() {
    const auto onProgress = [receiver, generation](int percent) {
      if (receiver)
        receiver->queueExportProgress(generation, percent);
    };
    const auto onScripts = [receiver, generation]() {
      if (receiver)
        receiver->queueExportProgress(generation, 50, QObject::tr("Running post-processing scripts"));
    };
    const auto outcome = OWzx::GCodeExportService::copyGcodeChunked(
        job, job.sourceVersion.size, cancelFlag, onProgress, onScripts);
    if (!receiver)
      return;
    QMetaObject::invokeMethod(receiver, [receiver, outcome, generation, plateIndex, checks, done]() {
      if (!receiver || receiver->exportGeneration_ != generation)
        return;
      if (!outcome.ok) {
        receiver->setExportStatus(outcome.cancelled ? State::Cancelled : State::Completed,
                                  receiver->progress_, outcome.error);
        emit receiver->exportFailed(outcome.error);
      } else {
        auto *plates = receiver->projectService_ ? receiver->projectService_->plateListMut() : nullptr;
        auto *plate = plates ? plates->plate(plateIndex) : nullptr;
        if (plate && plate->sliceOutputChecks() == checks.get())
          plate->setPublishedSliceFile(outcome.finalVersion);
        receiver->setExportStatus(State::Completed, 100,
            QObject::tr("Exported: %1").arg(QFileInfo(outcome.finalPath).fileName()));
        qInfo("[SliceService] export finished bytes=%lld", static_cast<long long>(outcome.finalBytes));
        emit receiver->exportFinished(outcome.finalPath);
      }
      if (done)
        done(outcome.ok, outcome.ok ? outcome.finalPath : outcome.error);
    }, Qt::QueuedConnection);
  });
  return true;
}

void SliceService::queueExportProgress(quint64 generation, int percent, const QString &stage)
{
  QMetaObject::invokeMethod(this, [this, generation, percent, stage] {
    if (!exportActive_ || generation != exportGeneration_ || exportCancelling())
      return;
    const int next = qMax(progress_, qMin(percent, 99));
    if (next == progress_ && (stage.isEmpty() || stage == statusLabel_))
      return;
    progress_ = next;
    if (!stage.isEmpty())
      statusLabel_ = stage;
    emit progressChanged();
    if (generation == exportGeneration_ && exportActive_ && !exportCancelling())
      emit progressUpdated(progress_, statusLabel_);
  }, Qt::QueuedConnection);
}

void SliceService::cancelExport()
{
  if (!exportActive_ || !activeExportCancelFlag_)
    return;

  if (activeExportCancelFlag_->exchange(true))
    return;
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
      if (!exportActive_) {
        sliceState_ = State::Idle;
        progress_ = 0;
        statusLabel_ = QStringLiteral("Waiting to slice");
        emit progressChanged();
      }
      emit resultChanged();
      emit sliceResultCleared();
      emit stateChanged();
      emit sliceStateChanged();
    }
    publishPlateArtifacts();
    return false;
  }

  setActiveResultKey(resultKeyForPlateIndex(plateIndex));
  // Activating a cached preview must not finish the independent file copy.
  if (!exportActive_) {
    sliceState_ = State::Completed;
    progress_ = 100;
    statusLabel_ = activeResult()->source == int(ResultSource::PreviousGCode)
        ? QObject::tr("Existing G-code reuse complete")
        : QObject::tr("Slice complete");
  }

  publishPlateArtifacts();
  if (!exportActive_)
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
  pendingBatchReplacements_.clear();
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
  const bool removed = plateResults_.remove(key);
  const bool clearedOutput = removed && activeResultKey_ == key;
  const bool resetProgress = clearedOutput && !slicing() && !exportActive_;
  if (clearedOutput) {
    setActiveResultKey(-1);
    if (resetProgress) {
      progress_ = 0;
      sliceState_ = State::Idle;
      statusLabel_ = QStringLiteral("Waiting to slice");
    }
  }
  const auto generation = sliceGeneration_;
  // A pending preflight or a failed slice has no output to remove.
  if (key >= 0)
    emit sliceResultsInvalidated(key);
  if (!removed || generation != sliceGeneration_)
    return;
  if (resetProgress)
    emit progressChanged();
  if (clearedOutput)
    publishPlateArtifacts();
  emit resultChanged();
  if (clearedOutput && !activeResult() && generation == sliceGeneration_)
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
  if (it == persistentSlices_.end() || !it->second || !it->second->print
      || !it->second->model || it->second->calibParamsApplied || !hasPlateResult(plateIndex)
      || plateResultSource(plateIndex) != int(ResultSource::ModelSlice))
  {
    error = tr("No sliced result for plate %1").arg(plateIndex + 1);
    return false;
  }
  try {
    if (!dir.trimmed().isEmpty() && OWzx::SliceDataCache::store(
            QDir(dir), *it->second, OWzx::ExportDestination::protectedPaths(projectService_))) {
      error.clear();
      return true;
    }
  } catch (const std::exception &) {
    // Filesystem and archive errors follow the same CLI failure path.
  }
  error = tr("Could not write verified slice data for plate %1 to %2").arg(plateIndex + 1).arg(dir);
  return false;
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
