// Include libslic3r headers BEFORE Qt so Qt's `emit` macro cannot collide
// with identifiers inside OrcaSlicer headers.
#include <libslic3r/GCode/GCodeProcessor.hpp>
#include <libslic3r/Model.hpp>
#include <libslic3r/Print.hpp>
#include <libslic3r/PrintConfig.hpp>
#include <libslic3r/Utils.hpp>

#include "SliceService.h"

#include "core/services/AppSettingsService.h"
#include "core/services/GCodeExportService.h"
#include "core/services/GCodePostProcessor.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceArtifactExtractor.h"
#include "core/services/SliceConfigBuilder.h"
#include "core/services/CalibrationSliceOverlay.h"
#include "core/util/LocalPath.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QMutexLocker>
#include <QPointer>
#include <QStringList>
#include <QThread>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <atomic>
#include <functional>
#include <mutex>
#include <stdexcept>

namespace
{

struct SlicePlateJobInput
{
  int targetPlateIndex = -1;
  int targetResultKey = -1;
  Slic3r::Vec3d plateOrigin = Slic3r::Vec3d::Zero();
  QString targetPlateLabel;
  QString sourcePath;
  QString appDir;
  std::unique_ptr<Slic3r::Model> modelForSlice;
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
  QString loadCachedDataDir;  // AU-slicedata: per-job cache root (empty=off)
  OWzx::PreviewPackOptions packOptions;
  bool buildPreviewPackage = true;
  // Batch 4A (gcode thumbnails): the plate's rendered thumbnail captured on
  // the GUI thread at job-build time. The engine's ThumbnailsGeneratorCallback
  // runs on this worker thread and must not touch GUI-owned PartPlate state,
  // so the implicitly-shared copy rides into the job (upstream passes a
  // render callback into export_gcode, BackgroundSlicingProcess.cpp:289-290).
  QImage plateThumbnail;
  quint64 generation = 0;
};

struct SlicePlateJobOutput
{
  int targetPlateIndex = -1;
  int targetResultKey = -1;
  Slic3r::Vec3d plateOrigin = Slic3r::Vec3d::Zero();
  QString targetPlateLabel;
  QString outputPath;
  QString errorText;
  bool cancelled = false;
  QString estimatedTimeLabel;
  QString stealthTimeLabel;
  QString resultWeightLabel;
  QString resultFilamentLabel;
  QString resultCostLabel;
  QString validationWarningText;
  int layerCount = 0;
  double wipeTowerWeightG = 0.0;
  double flushWeightG = 0.0;
  int totalToolchanges = 0;
  QVector<double> perExtruderLengthMm;
  QVector<double> perExtruderWeightG;
  PlateSliceArtifacts artifacts;
  std::shared_ptr<std::vector<SliceStepTiming>> stepTimeline;
  std::shared_ptr<PersistentSlice> persistentSlot;
  bool reusedPersistentPrint = false;
  std::shared_ptr<Slic3r::GCodeProcessorResult> processorResult;
  std::shared_ptr<OWzx::PreviewRenderPackage> previewPackage;
  std::shared_ptr<const OWzx::PlateSliceExportInfo> sliceInfo;
  quint64 generation = 0;
};

void initSlic3rPathsOnGuiThread()
{
  const QString tempDir = QDir::tempPath();
  const QString appDir = QCoreApplication::applicationDirPath();
  Slic3r::set_temporary_dir(tempDir.toStdString());
  Slic3r::set_data_dir(appDir.toStdString());
  Slic3r::set_resources_dir((appDir + QStringLiteral("/resources")).toStdString());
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

SlicePlateJobOutput executePlateSliceJob(
    SlicePlateJobInput &job,
    const std::shared_ptr<std::atomic_bool> &cancelFlag,
    const std::function<void(int, const QString &)> &progressCb,
    const std::function<void(const QString &, bool)> &stepWarningCb,
    const std::function<void(Slic3r::Print *)> &registerPrint,
    const std::function<void(Slic3r::Print *)> &unregisterPrint)
{
  SlicePlateJobOutput out;
  out.targetPlateIndex = job.targetPlateIndex;
  out.targetResultKey = job.targetResultKey;
  out.targetPlateLabel = job.targetPlateLabel;
  out.reusedPersistentPrint = job.reusedPersistentPrint;
  out.generation = job.generation;
  out.stepTimeline = std::make_shared<std::vector<SliceStepTiming>>();

  Slic3r::Print *registeredPrintPtr = nullptr;
  try {
    if (cancelFlag && cancelFlag->load())
      throw std::runtime_error("Slicing cancelled");

    std::unique_lock<std::mutex> engineLock(slic3rEngineMutex());
    if (cancelFlag && cancelFlag->load())
      throw std::runtime_error("Slicing cancelled");

    const auto stepRecorder = std::make_shared<OWzx::StepTimelineRecorder>(out.stepTimeline);
    const auto throttleTimer = std::make_shared<QElapsedTimer>();
    throttleTimer->start();
    const auto lastProgressMs = std::make_shared<qint64>(-100);
    const auto lastProgressLabel = std::make_shared<QString>();
    const auto lastProgressPercent = std::make_shared<int>(-1);

    auto emitThrottledProgress = [&](int p, const QString &label) {
      if (!progressCb)
        return;
      const qint64 nowMs = throttleTimer->elapsed();
      const bool labelChanged = (label != *lastProgressLabel);
      const bool boundaryPct = (p == 0 || p >= 100) && (p != *lastProgressPercent);
      if (labelChanged || boundaryPct || (nowMs - *lastProgressMs) >= 33) {
        *lastProgressMs = nowMs;
        *lastProgressLabel = label;
        *lastProgressPercent = p;
        progressCb(p, label);
      }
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
    registeredPrintPtr = &print;
    if (registerPrint)
      registerPrint(registeredPrintPtr);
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
      cp.shaper_type = job.calibShaperType;
      OWzx::CalibrationSliceOverlay::apply(config, *modelForSlicePtr, cp);
    }
    print.apply(*modelForSlicePtr, config);

    if (job.calibMode != 0) {
      print.set_calib_params(cp);
      job.persistentSlot->calibParamsApplied = true;
    }

    if (cancelFlag && cancelFlag->load()) {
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
      out.artifacts.clearance =
          OWzx::SliceArtifactExtractor::packSequentialClearance(collisionPolygons, heightPolygons);
      if (!validationError.string.empty())
        throw std::runtime_error("Slice validation failed: " + validationError.string);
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
        printStorage->~Print();
        new (printStorage) Slic3r::Print();
        if (job.targetPlateIndex >= 0)
          print.set_plate_index(job.targetPlateIndex);
        print.set_plate_origin(job.plateOrigin);
        print.set_status_callback(printStatusCb);
        print.apply(*modelForSlicePtr, config);
      }
    }
    if (!usedCachedData)
      print.process();
    if (cancelFlag && cancelFlag->load()) {
      print.cancel();
      throw std::runtime_error("Slicing cancelled");
    }

    auto processorResult = std::make_shared<Slic3r::GCodeProcessorResult>();
    const QString baseName = QFileInfo(job.sourcePath).completeBaseName();
    const QString fileName = QStringLiteral("%1_p%2_%3.gcode")
                                 .arg(baseName)
                                 .arg(job.targetResultKey >= 0 ? job.targetResultKey : 0)
                                 .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz")));
    const QString targetPath = QDir(job.appDir).filePath(fileName);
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
    const std::string generated = print.export_gcode(targetPath.toStdString(), processorResult.get(), thumbnailCb);
    out.outputPath = QString::fromStdString(generated);

    const OWzx::SliceResultSummary summary =
        OWzx::SliceArtifactExtractor::extractResultSummary(print, *processorResult);
    out.estimatedTimeLabel = summary.estimatedTimeLabel;
    out.stealthTimeLabel = summary.stealthTimeLabel;
    out.resultWeightLabel = summary.resultWeightLabel;
    out.resultFilamentLabel = summary.resultFilamentLabel;
    out.resultCostLabel = summary.resultCostLabel;
    out.layerCount = summary.layerCount;
    out.wipeTowerWeightG = summary.wipeTowerWeightG;
    out.flushWeightG = summary.flushWeightG;
    out.totalToolchanges = summary.totalToolchanges;
    out.perExtruderLengthMm = summary.perExtruderLengthMm;
    out.perExtruderWeightG = summary.perExtruderWeightG;
    // Batch 4A (slice_info): capture the slice_info.config payload while both
    // Print and GCodeProcessorResult are alive in the worker (upstream
    // PartPlateList::store_to_3mf_structure reads the same pair at export
    // time; here the export happens after the worker is gone, so the capture
    // must ride out with the result).
    out.sliceInfo = std::make_shared<const OWzx::PlateSliceExportInfo>(
        OWzx::SliceArtifactExtractor::extractSliceInfo(print, *processorResult));
    const int targetPlateIndex = job.targetPlateIndex;
    out.artifacts.wipeTower =
        OWzx::SliceArtifactExtractor::extractWipeTowerGeometry(print, targetPlateIndex);
    out.artifacts.filamentMap =
        OWzx::SliceArtifactExtractor::extractFilamentMap(print);

    stepRecorder->record(QLatin1String(OWzx::kStepTimelineDoneKey),
                         QObject::tr("Slice worker finished"), 100);
    engineLock.unlock();

    if (job.buildPreviewPackage && !processorResult->moves.empty()) {
      // Same resolved config the slice ran with -> printable_height for the
      // upstream contained_in_bed toolpath check (BuildVolume::all_paths_inside).
      double printableHeightMm = 0.0;
      if (const Slic3r::ConfigOption *heightOption = config.option("printable_height"))
        printableHeightMm = double(heightOption->getFloat());
      OWzx::PreviewBedContext bed;
      bed.polygonMm.reserve(job.configInputs.bedPoints.size());
      for (const QPointF &pt : job.configInputs.bedPoints)
        bed.polygonMm.append(QPointF(pt.x() + job.plateOrigin.x(), pt.y() + job.plateOrigin.y()));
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
          *processorResult, out.outputPath, job.packOptions, bed);
      processorResult.reset();
    } else if (!processorResult->moves.empty()) {
      out.processorResult = std::move(processorResult);
    }

    if (unregisterPrint && registeredPrintPtr)
      unregisterPrint(registeredPrintPtr);
    registeredPrintPtr = nullptr;

    out.persistentSlot = std::move(job.persistentSlot);
  } catch (const std::exception &ex) {
    if (unregisterPrint && registeredPrintPtr)
      unregisterPrint(registeredPrintPtr);
    out.errorText = QString::fromUtf8(ex.what());
  } catch (...) {
    if (unregisterPrint && registeredPrintPtr)
      unregisterPrint(registeredPrintPtr);
    out.errorText = QObject::tr("Slicing failed");
  }
  out.cancelled = cancelFlag && cancelFlag->load();
  return out;
}

} // namespace

SliceService::SliceService(ProjectService *projectService, QObject *parent)
    : QObject(parent), projectService_(projectService)
{
  if (projectService_)
  {
    connect(projectService_, &ProjectService::plateRemoved, this, [this](int printIndex) {
      releasePersistentSlice(printIndex);
      previewCache_.removeByPlateKey(printIndex);
      plateStepTimelines_.remove(printIndex);
      if (printIndex >= 0 && plateResults_.remove(printIndex) > 0)
        emit resultChanged();
    });
  }
}

SliceService::~SliceService()
{
  if (activeCancelFlag_)
    activeCancelFlag_->store(true);
  if (activeExportCancelFlag_)
    activeExportCancelFlag_->store(true);
  cancelAllActivePrints();

  activeSliceFuture_.waitForFinished();
  for (QFuture<void> &f : parallelSliceFutures_)
    f.waitForFinished();
  parallelSliceFutures_.clear();
  previousGcodeFuture_.waitForFinished();
  exportAllFuture_.waitForFinished();
  exportCopyFuture_.waitForFinished();
}

void SliceService::registerActivePrint(Slic3r::Print *print)
{
  if (!print)
    return;
  QMutexLocker locker(&activePrintsMutex_);
  if (!activePrints_.contains(print))
    activePrints_.append(print);
}

void SliceService::unregisterActivePrint(Slic3r::Print *print)
{
  QMutexLocker locker(&activePrintsMutex_);
  activePrints_.removeAll(print);
}

void SliceService::cancelAllActivePrints()
{
  // Print::cancel only sets an atomic flag. Keep the registration lock until
  // it returns so workers cannot unregister and destroy the Print meanwhile.
  QMutexLocker locker(&activePrintsMutex_);
  for (Slic3r::Print *print : activePrints_)
    print->cancel();
}

void SliceService::publishPlateArtifacts(
    const std::shared_ptr<const PlateSliceArtifacts> &artifacts)
{
  const PlateSliceArtifacts empty;
  const auto &data = artifacts ? *artifacts : empty;
  emit wipeTowerGeometryReady(data.wipeTower);
  emit filamentMapReady(data.filamentMap);
  emit sequentialPrintClearanceReady(data.clearance);
}

int SliceService::persistentSliceCount() const { return int(persistentSlices_.size()); }
qint64 SliceService::persistentSliceReuseCount() const { return persistentSliceReuseCount_; }
qint64 SliceService::persistentSliceRebuildCount() const { return persistentSliceRebuildCount_; }

int SliceService::progress() const { return progress_; }
bool SliceService::slicing() const { return slicing_; }
bool SliceService::canSwitchPlate() const { return !slicing_; }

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
QString SliceService::outputPath() const { return outputPath_; }
QString SliceService::estimatedTimeLabel() const { return estimatedTimeLabel_; }
QString SliceService::resultWeightLabel() const { return resultWeightLabel_; }
QString SliceService::resultPlateLabel() const { return resultPlateLabel_; }
int SliceService::resultPlateIndex() const { return resultPlateIndex_; }
QString SliceService::resultFilamentLabel() const { return resultFilamentLabel_; }
int SliceService::resultLayerCount() const { return resultLayerCount_; }
QString SliceService::resultCostLabel() const { return resultCostLabel_; }

double SliceService::resultTotalFilamentMm() const
{
  if (resultFilamentLabel_.isEmpty())
    return 0.0;
  bool ok = false;
  const double val = resultFilamentLabel_.left(resultFilamentLabel_.indexOf(QLatin1Char(' '))).toDouble(&ok);
  return ok ? val * 1000.0 : 0.0;
}

void SliceService::clearStoredResult()
{
  progress_ = 0;
  sliceState_ = State::Idle;
  statusLabel_ = QStringLiteral("Waiting to slice");
  outputPath_.clear();
  estimatedTimeLabel_.clear();
  resultWeightLabel_.clear();
  resultPlateLabel_.clear();
  resultPlateIndex_ = -1;
  resultFilamentLabel_.clear();
  resultLayerCount_ = 0;
  resultCostLabel_.clear();
  activeProcessorResult_.reset();
  publishPlateArtifacts({});
  emit progressChanged();
}

void SliceService::clearActiveTargetResult()
{
  if (activeTargetPlateIndex_ >= 0)
  {
    const int resultKey = activeTargetResultKey_ >= 0
        ? activeTargetResultKey_
        : resultKeyForPlateIndex(activeTargetPlateIndex_);
    plateResults_.remove(resultKey);
    previewCache_.removeByPlateKey(resultKey);
    const int currentPlateIndex = plateIndexForResultKey(resultKey);
    if (currentPlateIndex >= 0)
      setDomainResultValid(currentPlateIndex, false);
  }
  if (resultPlateIndex_ == activeTargetPlateIndex_)
    clearStoredResult();
  activeTargetResultKey_ = -1;
}

int SliceService::resultKeyForPlateIndex(int plateIndex) const
{
  if (projectService_)
  {
    const int stableId = projectService_->platePrintIndex(plateIndex);
    if (stableId >= 0)
      return stableId;
  }
  return plateIndex;
}

int SliceService::plateIndexForResultKey(int resultKey) const
{
  if (projectService_)
  {
    const int plateIndex = projectService_->plateIndexForPrintIndex(resultKey);
    if (plateIndex >= 0)
      return plateIndex;
  }
  return resultKey;
}

const PlateSliceResult *SliceService::resultForPlateIndex(int plateIndex) const
{
  const auto it = plateResults_.constFind(resultKeyForPlateIndex(plateIndex));
  return it == plateResults_.constEnd() ? nullptr : &it.value();
}

bool SliceService::removeResultForPlateIndex(int plateIndex)
{
  const int key = resultKeyForPlateIndex(plateIndex);
  previewCache_.removeByPlateKey(key);
  return plateResults_.remove(key) > 0;
}

void SliceService::storePlateResultForKey(int resultKey, const PlateSliceResult &result)
{
  if (resultKey >= 0)
    plateResults_[resultKey] = result;
}

void SliceService::storePlateResult(int plateIndex, const PlateSliceResult &result)
{
  if (plateIndex >= 0)
  {
    storePlateResultForKey(resultKeyForPlateIndex(plateIndex), result);
    setDomainResultValid(plateIndex, true);
  }
}

void SliceService::clearResults()
{
  const bool wasSlicing = slicing_;
  if (wasSlicing && activeCancelFlag_)
  {
    activeCancelFlag_->store(true);
    cancelAllActivePrints();
  }

  clearStoredResult();
  activeTargetPlateIndex_ = -1;
  activeTargetResultKey_ = -1;
  plateResults_.clear();
  plateStepTimelines_.clear();
  previewCache_.clear();
  ++sliceGeneration_;
  persistentSlices_.clear();
  setAllDomainResultsValid(false);
  emit resultChanged();
  emit sliceResultCleared();
  emit stateChanged();
  emit sliceStateChanged();
}

void SliceService::invalidateResultsPreservePrints(int targetPlateIndex)
{
  if (targetPlateIndex >= 0)
  {
    if (slicing_ && activeTargetPlateIndex_ == targetPlateIndex && activeCancelFlag_)
    {
      activeCancelFlag_->store(true);
      cancelAllActivePrints();
      ++sliceGeneration_;
    }
    removePlateResult(targetPlateIndex);
    return;
  }

  const bool wasSlicing = slicing_;
  if (wasSlicing && activeCancelFlag_)
  {
    activeCancelFlag_->store(true);
    cancelAllActivePrints();
  }

  clearStoredResult();
  activeTargetPlateIndex_ = -1;
  activeTargetResultKey_ = -1;
  plateResults_.clear();
  plateStepTimelines_.clear();
  previewCache_.clear();
  ++sliceGeneration_;
  // Preserve persistentSlices_ so Print::apply diffs the new config against
  // each plate's existing Slic3r::Print and reuses unchanged engine steps.
  setAllDomainResultsValid(false);
  emit resultChanged();
  emit sliceResultCleared();
  emit stateChanged();
  emit sliceStateChanged();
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
  // v2.5.3 B4 (混色): keep the project mixed keys with the slot snapshot so
  // both slice dispatch paths (startSlice and the batch/plate paths below)
  // hand buildSlicePrintConfig a consistent per-slot shape.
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

void SliceService::startSlice(const QString &projectName)
{
  Q_UNUSED(projectName);

  if (slicing_ || exportActive_)
    return;

  const QString sourcePath = projectService_ ? projectService_->sourceFilePath() : QString{};
  const int targetPlateIndex = projectService_ ? projectService_->currentPlateIndex() : -1;
  if (projectService_ && !projectService_->currentPlateCanSlice())
  {
    sliceState_ = State::Error;
    statusLabel_ = QStringLiteral("Current plate is outside the printable area");
    emit progressChanged();
    emit stateChanged();
    emit sliceStateChanged();
    emit sliceFailed(statusLabel_);
    return;
  }

  activeTargetPlateIndex_ = targetPlateIndex;
  const int targetResultKey = resultKeyForPlateIndex(targetPlateIndex);
  activeTargetResultKey_ = targetResultKey;
  plateResults_.remove(targetResultKey);
  previewCache_.removeByPlateKey(targetResultKey);
  setDomainResultValid(targetPlateIndex, false);
  clearStoredResult();
  reconcilePersistentSlices();
  emit resultChanged();
  emit sliceResultCleared();

  QString targetPlateLabel;
  std::unique_ptr<Slic3r::Model> modelForSlice;
  std::shared_ptr<PersistentSlice> reusedSlice;
  quint64 plateGeometrySignature = 0;
  bool reusePersistentPrint = false;

  if (projectService_)
  {
    const QStringList plateNames = projectService_->plateNames();
    if (targetPlateIndex >= 0 && targetPlateIndex < plateNames.size() && !plateNames[targetPlateIndex].isEmpty())
      targetPlateLabel = plateNames[targetPlateIndex];
    else if (targetPlateIndex >= 0)
      targetPlateLabel = QObject::tr("Plate %1").arg(targetPlateIndex + 1);

    plateGeometrySignature = projectService_->currentPlateGeometrySignature();
    const auto slotIt = persistentSlices_.find(targetResultKey);
    if (slotIt != persistentSlices_.end())
    {
      const bool hasValidPrint = slotIt->second && slotIt->second->print;
      const bool signatureMatch = hasValidPrint && slotIt->second->model
          && slotIt->second->geometrySignature == plateGeometrySignature;
      const bool calibClean = calibConfig_.mode == 0 && hasValidPrint && !slotIt->second->calibParamsApplied;
      if (signatureMatch && calibClean)
      {
        reusedSlice = std::move(slotIt->second);
        reusePersistentPrint = true;
        qInfo("[SliceService] reusing persistent plate print (sig=%llx, print id %d)",
              static_cast<unsigned long long>(plateGeometrySignature),
              targetResultKey);
      }
      else if (calibClean)
      {
        // Plate geometry changed, but Print::apply diffs ModelObjects by ObjectID
        // and reuses unchanged PrintObjects across edits (upstream PartPlate::m_print).
        modelForSlice = projectService_->cloneCurrentPlateModel();
        if (modelForSlice && !modelForSlice->objects.empty())
        {
          reusedSlice = std::move(slotIt->second);
          reusePersistentPrint = true;
          qInfo("[SliceService] incrementally reusing persistent plate print with updated model (sig %llx -> %llx, print id %d)",
                static_cast<unsigned long long>(reusedSlice->geometrySignature),
                static_cast<unsigned long long>(plateGeometrySignature),
                targetResultKey);
        }
      }
      else
      {
        qInfo("[SliceService] dropping stale persistent plate print (sig %llx vs %llx, calib %d/%d, print id %d)",
              static_cast<unsigned long long>(slotIt->second ? slotIt->second->geometrySignature : 0ull),
              static_cast<unsigned long long>(plateGeometrySignature),
              int(calibConfig_.mode),
              int(slotIt->second && slotIt->second->calibParamsApplied),
              targetResultKey);
      }
      persistentSlices_.erase(slotIt);
    }

    if (!reusePersistentPrint && !modelForSlice)
      modelForSlice = projectService_->cloneCurrentPlateModel();
  }

  if (sourcePath.isEmpty())
  {
    sliceState_ = State::Error;
    statusLabel_ = QStringLiteral("No sliceable model found");
    qWarning("[SliceService] slice failed source=%s plate=%d reason=%s",
             sourcePath.toUtf8().constData(),
             targetPlateIndex,
             statusLabel_.toUtf8().constData());
    emit progressChanged();
    emit stateChanged();
    emit sliceStateChanged();
    emit sliceFailed(statusLabel_);
    activeTargetPlateIndex_ = -1;
    activeTargetResultKey_ = -1;
    return;
  }

  if ((!modelForSlice && !reusedSlice)
      || (modelForSlice && modelForSlice->objects.empty()))
  {
    sliceState_ = State::Error;
    statusLabel_ = QStringLiteral("Current plate has no sliceable objects");
    qWarning("[SliceService] slice failed source=%s plate=%d reason=%s",
             sourcePath.toUtf8().constData(),
             targetPlateIndex,
             statusLabel_.toUtf8().constData());
    emit progressChanged();
    emit stateChanged();
    emit sliceStateChanged();
    emit sliceFailed(statusLabel_);
    activeTargetPlateIndex_ = -1;
    activeTargetResultKey_ = -1;
    return;
  }

  // Snapshot ALL GUI-thread configuration inputs by value before launching
  // the worker so the worker thread never reads GUI-owned members.
  OWzx::SliceConfigInputs configInputs;
  configInputs.bedPoints = bedShape_;
  if (configInputs.bedPoints.isEmpty() && appSettings_)
  {
    const QSizeF bedSize = appSettings_->bedSize();
    configInputs.bedPoints = {
        QPointF(0, 0),
        QPointF(bedSize.width(), 0),
        QPointF(bedSize.width(), bedSize.height()),
        QPointF(0, bedSize.height()),
    };
  }
  configInputs.mergedPresetConfig = mergedPresetConfig_;
  configInputs.filamentSlotNames = filamentSlotNames_;
  configInputs.filamentSlotValues = filamentSlotValues_;
  configInputs.filamentSlotColours = filamentSlotColours_;
  configInputs.mixedFilamentConfig = mixedFilamentConfig_;
  {
    const QString vendor = mergedPresetConfig_.value(QStringLiteral("printer_settings_id")).toString()
        + QLatin1Char(' ')
        + mergedPresetConfig_.value(QStringLiteral("printer_model")).toString();
    configInputs.isBblPrinter = vendor.contains(QLatin1String("Bambu Lab"), Qt::CaseInsensitive)
        || vendor.contains(QLatin1String("BBL"), Qt::CaseInsensitive);
  }
  if (projectService_)
  {
    const int plateIdx = targetPlateIndex >= 0 ? targetPlateIndex : projectService_->currentPlateIndex();
    if (plateIdx >= 0)
    {
      if (const Slic3r::DynamicPrintConfig *plateCfg = projectService_->plateDynamicConfig(plateIdx))
      {
        if (!plateCfg->empty())
          configInputs.plateDynamicConfig = *plateCfg;
      }
      configInputs.plateFilamentMapMode = projectService_->plateFilamentMapMode(plateIdx);
      const QList<int> plateMaps = projectService_->plateFilamentMaps(plateIdx);
      configInputs.plateFilamentMaps.assign(plateMaps.begin(), plateMaps.end());
      // Multi-nozzle batch A: carry the plate's per-filament nozzle/volume
      // maps into the slice-config snapshot (SliceConfigBuilder sizes them to
      // the slot count before Print::apply).
      const QList<int> plateNozzleMap = projectService_->plateFilamentNozzleMap(plateIdx);
      configInputs.plateFilamentNozzleMap.assign(plateNozzleMap.begin(),
                                                 plateNozzleMap.end());
      const QList<int> plateVolumeMap = projectService_->plateFilamentVolumeMap(plateIdx);
      configInputs.plateFilamentVolumeMap.assign(plateVolumeMap.begin(),
                                                 plateVolumeMap.end());
    }
  }

  const CalibConfig calibSnapshot = calibConfig_;
  const QString loadCachedDataDirSnapshot = m_loadCachedDataDir;
  calibConfig_.mode = 0;
  const OWzx::PreviewPackOptions packOptionsSnapshot = preferredPackOptions_;
  const bool buildPreviewPackage = buildPreviewPackageEnabled_;

  slicing_ = true;
  sliceState_ = State::Slicing;
  progress_ = 0;
  statusLabel_ = QStringLiteral("Preparing slice");
  outputPath_.clear();
  activeCancelFlag_ = std::make_shared<std::atomic_bool>(false);
  qInfo("[SliceService] slice start source=%s plate=%d label=%s",
        sourcePath.toUtf8().constData(),
        targetPlateIndex,
        targetPlateLabel.toUtf8().constData());
  emit slicingChanged();
  emit progressChanged();
  emit progressUpdated(progress_, statusLabel_);

  const QPointer<SliceService> receiver(this);
  const auto cancelFlag = activeCancelFlag_;
  const quint64 generation = sliceGeneration_;

  initSlic3rPathsOnGuiThread();

  auto jobPtr = std::make_shared<SlicePlateJobInput>();
  jobPtr->targetPlateIndex = targetPlateIndex;
  jobPtr->targetResultKey = targetResultKey;
  if (projectService_ && targetPlateIndex >= 0)
    jobPtr->plateOrigin = projectService_->plateOrigin(targetPlateIndex);
  jobPtr->targetPlateLabel = targetPlateLabel;
  jobPtr->sourcePath = sourcePath;
  jobPtr->appDir = QCoreApplication::applicationDirPath();
  jobPtr->modelForSlice = std::move(modelForSlice);
  jobPtr->persistentSlot = std::move(reusedSlice);
  jobPtr->reusedPersistentPrint = reusePersistentPrint;
  jobPtr->plateGeometrySignature = plateGeometrySignature;
  jobPtr->configInputs = std::move(configInputs);
  jobPtr->calibMode = calibSnapshot.mode;
  jobPtr->calibStart = calibSnapshot.start;
  jobPtr->calibEnd = calibSnapshot.end;
  jobPtr->calibStep = calibSnapshot.step;
  jobPtr->calibPrintNumbers = calibSnapshot.printNumbers;
  jobPtr->calibTestModel = calibSnapshot.testModel;
  jobPtr->calibFreqStartX = calibSnapshot.freqStartX;
  jobPtr->calibFreqEndX = calibSnapshot.freqEndX;
  jobPtr->calibFreqStartY = calibSnapshot.freqStartY;
  jobPtr->calibFreqEndY = calibSnapshot.freqEndY;
  jobPtr->calibShaperType = calibSnapshot.shaperType;
  jobPtr->loadCachedDataDir = loadCachedDataDirSnapshot;
  jobPtr->packOptions = packOptionsSnapshot;
  jobPtr->buildPreviewPackage = buildPreviewPackage;
  // Batch 4A (gcode thumbnails): GUI-thread capture of the plate's rendered
  // thumbnail for the engine's ThumbnailsGeneratorCallback (worker thread
  // reads the implicitly-shared copy only).
  if (projectService_ && targetPlateIndex >= 0)
    jobPtr->plateThumbnail = projectService_->plateThumbnailImage(targetPlateIndex);
  jobPtr->generation = generation;

  QPromise<SliceOutcome> outcomePromise;
  outcomePromise.setProgressRange(0, 100);
  outcomePromise.start();
  lastSliceOutcome_ = outcomePromise.future();

  activeSliceFuture_ = QtConcurrent::run(
      [receiver, cancelFlag, jobPtr,
       outcomePromise = std::move(outcomePromise)]() mutable
      {
        auto progressCb = [receiver](int p, const QString &label) {
          if (!receiver)
            return;
          QMetaObject::invokeMethod(receiver, [receiver, p, label]() {
            if (!receiver)
              return;
            if (p >= 0)
              receiver->progress_ = p;
            receiver->statusLabel_ = label;
            emit receiver->progressChanged();
            emit receiver->progressUpdated(receiver->progress_, label);
          }, Qt::QueuedConnection);
        };
        auto warningCb = [receiver](const QString &message, bool serious) {
          if (!receiver)
            return;
          QMetaObject::invokeMethod(receiver, [receiver, message, serious]() {
            if (receiver)
              emit receiver->sliceStepWarning(message, serious);
          }, Qt::QueuedConnection);
        };
        auto regPrint = [receiver](Slic3r::Print *p) {
          if (receiver)
            receiver->registerActivePrint(p);
        };
        auto unregPrint = [receiver](Slic3r::Print *p) {
          if (receiver)
            receiver->unregisterActivePrint(p);
        };

        auto outPtr = std::make_shared<SlicePlateJobOutput>(
            executePlateSliceJob(*jobPtr, cancelFlag, progressCb, warningCb, regPrint, unregPrint));

        {
          SliceOutcome outcome;
          outcome.errorText = outPtr->errorText;
          outcome.cancelled = outPtr->cancelled;
          outcome.outputPath = outPtr->outputPath;
          outcome.plateIndex = outPtr->targetPlateIndex;
          outcome.plateLabel = outPtr->targetPlateLabel;
          outcome.generation = outPtr->generation;
          outcomePromise.addResult(outcome);
        }

        if (!receiver)
          return;

        QMetaObject::invokeMethod(
            receiver,
            [receiver, cancelFlag, outPtr]() {
              if (!receiver)
                return;

              SlicePlateJobOutput &out = *outPtr;
              if (out.generation != receiver->sliceGeneration_)
              {
                if (receiver->activeCancelFlag_ == cancelFlag)
                {
                  receiver->slicing_ = false;
                  receiver->activeCancelFlag_.reset();
                  receiver->activeTargetPlateIndex_ = -1;
                  receiver->activeTargetResultKey_ = -1;
                  emit receiver->slicingChanged();
                }
                return;
              }
              receiver->slicing_ = false;
              receiver->activeCancelFlag_.reset();
              if (out.stepTimeline) {
                receiver->lastStepTimeline_ = std::move(*out.stepTimeline);
                if (out.targetPlateIndex >= 0)
                  receiver->plateStepTimelines_.insert(out.targetPlateIndex, receiver->lastStepTimeline_);
              }
              emit receiver->slicingChanged();

              if (cancelFlag && cancelFlag->load())
              {
                receiver->sliceState_ = State::Cancelled;
                receiver->statusLabel_ = QObject::tr("Slicing cancelled");
                receiver->clearActiveTargetResult();
                receiver->publishPlateArtifacts({});
                qInfo("[SliceService] slice cancelled plate=%d reason=%s",
                      out.targetPlateIndex,
                      receiver->statusLabel_.toUtf8().constData());
                emit receiver->progressChanged();
                emit receiver->resultChanged();
                emit receiver->sliceResultCleared();
                emit receiver->stateChanged();
                emit receiver->sliceFailed(receiver->statusLabel_);
                receiver->activeTargetPlateIndex_ = -1;
                receiver->activeTargetResultKey_ = -1;
                return;
              }

              if (!out.errorText.isEmpty())
              {
                receiver->sliceState_ = State::Error;
                receiver->statusLabel_ = out.errorText;
                receiver->clearActiveTargetResult();
                receiver->publishPlateArtifacts({});
                qWarning("[SliceService] slice failed plate=%d reason=%s",
                         out.targetPlateIndex,
                         out.errorText.toUtf8().constData());
                emit receiver->progressChanged();
                emit receiver->resultChanged();
                emit receiver->sliceResultCleared();
                emit receiver->stateChanged();
                emit receiver->sliceFailed(out.errorText);
                receiver->activeTargetPlateIndex_ = -1;
                receiver->activeTargetResultKey_ = -1;
                return;
              }

              receiver->sliceState_ = State::Completed;
              receiver->progress_ = 100;
              receiver->statusLabel_ = QObject::tr("Slice complete");
              receiver->outputPath_ = out.outputPath;
              receiver->estimatedTimeLabel_ = out.estimatedTimeLabel;
              receiver->resultWeightLabel_ = out.resultWeightLabel;
              receiver->resultPlateLabel_ = out.targetPlateLabel;
              receiver->resultPlateIndex_ = out.targetPlateIndex;
              receiver->resultFilamentLabel_ = out.resultFilamentLabel;
              receiver->resultCostLabel_ = out.resultCostLabel;
              receiver->resultLayerCount_ = out.layerCount;

              const auto artifacts = std::make_shared<const PlateSliceArtifacts>(
                  std::move(out.artifacts));

              if (out.targetPlateIndex >= 0 && out.generation == receiver->sliceGeneration_)
              {
                PlateSliceResult pr;
                pr.estimatedTimeLabel = out.estimatedTimeLabel;
                pr.stealthTimeLabel = out.stealthTimeLabel;
                pr.resultWeightLabel = out.resultWeightLabel;
                pr.resultFilamentLabel = out.resultFilamentLabel;
                pr.resultCostLabel = out.resultCostLabel;
                pr.outputPath = out.outputPath;
                pr.resultLayerCount = out.layerCount;
                pr.totalFilamentMm = receiver->resultTotalFilamentMm();
                pr.wipeTowerWeightG = out.wipeTowerWeightG;
                pr.flushWeightG = out.flushWeightG;
                pr.totalToolchanges = out.totalToolchanges;
                pr.perExtruderLengthMm = out.perExtruderLengthMm;
                pr.perExtruderWeightG = out.perExtruderWeightG;
                pr.source = int(ResultSource::ModelSlice);
                pr.artifacts = artifacts;
                pr.sliceInfo = out.sliceInfo;
                receiver->storePlateResultForKey(out.targetResultKey, pr);
                const int currentPlateIndex = receiver->plateIndexForResultKey(out.targetResultKey);
                if (currentPlateIndex >= 0)
                {
                  receiver->setDomainResultValid(currentPlateIndex, true);
                  if (receiver->projectService_ && out.previewPackage)
                    receiver->projectService_->setPlateToolpathOutside(
                        currentPlateIndex, !out.previewPackage->toolpathsContainedInBed);
                }
              }

              if (out.persistentSlot && out.generation == receiver->sliceGeneration_)
              {
                if (out.targetResultKey >= 0 && receiver->projectService_
                    && receiver->projectService_->plateIndexForPrintIndex(out.targetResultKey) >= 0)
                {
                  receiver->persistentSlices_[out.targetResultKey] = out.persistentSlot;
                  if (out.reusedPersistentPrint)
                  {
                    ++receiver->persistentSliceReuseCount_;
                    qInfo("[SliceService] persistent print reused (print id %d, reuse count %lld)",
                          out.targetResultKey,
                          static_cast<long long>(receiver->persistentSliceReuseCount_));
                  }
                  else
                  {
                    ++receiver->persistentSliceRebuildCount_;
                    qInfo("[SliceService] persistent print stored (print id %d, rebuild count %lld)",
                          out.targetResultKey,
                          static_cast<long long>(receiver->persistentSliceRebuildCount_));
                  }
                }
              }

              receiver->activeTargetPlateIndex_ = -1;
              receiver->activeTargetResultKey_ = -1;
              qInfo("[SliceService] slice finished plate=%d output=%s layers=%d",
                    out.targetPlateIndex,
                    out.outputPath.toUtf8().constData(),
                    out.layerCount);

              if (out.previewPackage)
              {
                ++receiver->processorResultId_;
                out.previewPackage->resultId = receiver->processorResultId_;
                out.previewPackage->plateResultKey = out.targetResultKey;
                receiver->activeProcessorResult_.reset();
                if (out.generation == receiver->sliceGeneration_)
                  receiver->previewCache_.insert(out.outputPath, out.targetResultKey, out.previewPackage);
              }
              else if (out.processorResult && !out.processorResult->moves.empty())
              {
                receiver->activeProcessorResult_ = out.processorResult;
                ++receiver->processorResultId_;
              }

              receiver->publishPlateArtifacts(artifacts);
              emit receiver->progressChanged();
              emit receiver->progressUpdated(100, receiver->statusLabel_);
              emit receiver->resultChanged();
              emit receiver->stateChanged();
              emit receiver->sliceStateChanged();
              if (!out.validationWarningText.trimmed().isEmpty())
                emit receiver->validateWarning(out.validationWarningText.trimmed());
              emit receiver->plateSliceCompleted(out.targetPlateIndex, out.outputPath);
              emit receiver->sliceFinished(receiver->estimatedTimeLabel_);
            },
            Qt::QueuedConnection);
      });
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
  return previewCache_.find(gcodePath);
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

void SliceService::cachePreviewSourceIndex(const QString &gcodePath,
                                           std::shared_ptr<const OWzx::PreviewSourceIndex> sourceIndex)
{
  previewCache_.attachSourceIndex(gcodePath, std::move(sourceIndex));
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
  if (!slicing_ || !activeCancelFlag_)
    return;

  activeCancelFlag_->store(true);
  statusLabel_ = QObject::tr("Cancelling slice");
  cancelAllActivePrints();
  emit progressChanged();
  emit stateChanged();
  emit sliceStateChanged();
}

bool SliceService::loadGCodeFromPrevious(const QString &gcodeFilePath)
{
  if (slicing_ || exportActive_)
    return false;

  const QFileInfo info(gcodeFilePath);
  const QString localPath = info.absoluteFilePath();
  const int targetPlateIndex = projectService_ ? projectService_->currentPlateIndex() : -1;
  const int targetResultKey = resultKeyForPlateIndex(targetPlateIndex);
  activeTargetPlateIndex_ = targetPlateIndex;
  activeTargetResultKey_ = targetResultKey;

  const PlateSliceResult previousMeta = resultForPlateIndex(targetPlateIndex)
      ? *resultForPlateIndex(targetPlateIndex)
      : PlateSliceResult{};
  removeResultForPlateIndex(targetPlateIndex);
  setDomainResultValid(targetPlateIndex, false);
  clearStoredResult();
  emit resultChanged();
  emit sliceResultCleared();

  if (!info.exists() || !info.isFile())
  {
    sliceState_ = State::Error;
    statusLabel_ = QObject::tr("G-code file does not exist");
    qWarning("[SliceService] slice failed source=%s plate=%d reason=%s",
             localPath.toUtf8().constData(),
             targetPlateIndex,
             statusLabel_.toUtf8().constData());
    emit progressChanged();
    emit stateChanged();
    emit sliceStateChanged();
    emit sliceFailed(statusLabel_);
    activeTargetPlateIndex_ = -1;
    activeTargetResultKey_ = -1;
    return false;
  }

  slicing_ = true;
  sliceState_ = State::Slicing;
  progress_ = 0;
  statusLabel_ = QObject::tr("Reusing existing G-code");
  outputPath_.clear();
  activeCancelFlag_ = std::make_shared<std::atomic_bool>(false);
  emit slicingChanged();
  emit sliceStateChanged();
  emit progressChanged();
  emit progressUpdated(progress_, statusLabel_);

  const QPointer<SliceService> receiver(this);
  const auto cancelFlag = activeCancelFlag_;
  const OWzx::PreviewPackOptions packOptionsSnapshot = preferredPackOptions_;
  const bool buildPreviewPackage = buildPreviewPackageEnabled_;
  const quint64 generation = sliceGeneration_;
  const Slic3r::Vec3d plateOrigin =
      (projectService_ && targetPlateIndex >= 0)
          ? projectService_->plateOrigin(targetPlateIndex)
          : Slic3r::Vec3d::Zero();

  QString targetPlateLabel;
  if (projectService_)
  {
    const QStringList plateNames = projectService_->plateNames();
    if (targetPlateIndex >= 0 && targetPlateIndex < plateNames.size() && !plateNames[targetPlateIndex].isEmpty())
      targetPlateLabel = plateNames[targetPlateIndex];
    else if (targetPlateIndex >= 0)
      targetPlateLabel = QObject::tr("Plate %1").arg(targetPlateIndex + 1);
  }

  previousGcodeFuture_ = QtConcurrent::run(
      [receiver, cancelFlag, localPath, targetPlateIndex, targetResultKey,
       plateOrigin, targetPlateLabel, previousMeta, packOptionsSnapshot,
       buildPreviewPackage, generation]()
      {
        QString errorText;
        QString estimatedTimeLabel;
        std::shared_ptr<Slic3r::GCodeProcessorResult> processorResult;
        std::shared_ptr<OWzx::PreviewRenderPackage> previewPackage;
        std::shared_ptr<const OWzx::PlateSliceExportInfo> previousSliceInfo;
        Slic3r::Print *registeredPrint = nullptr;

        try
        {
          Slic3r::Print print;
          if (targetPlateIndex >= 0)
            print.set_plate_index(targetPlateIndex);
          print.set_plate_origin(plateOrigin);
          registeredPrint = &print;
          if (receiver)
            receiver->registerActivePrint(registeredPrint);
          if (cancelFlag && cancelFlag->load())
            throw std::runtime_error("Slicing cancelled");
          processorResult = std::make_shared<Slic3r::GCodeProcessorResult>();
          print.export_gcode_from_previous_file(localPath.toStdString(), processorResult.get());
          estimatedTimeLabel = OWzx::SliceArtifactExtractor::formatDurationLabel(
              processorResult->print_statistics.modes[0].time);
          // Batch 4A (slice_info): the loaded G-code carries its own per-slot
          // statistics (filament_diameters/densities + total_volumes_per_extruder),
          // so the slice_info capture works from the processor result alone (the
          // throwaway Print has no Print::process statistics). Must run before
          // processorResult is released into the preview package below.
          if (!processorResult->moves.empty())
            previousSliceInfo = std::make_shared<const OWzx::PlateSliceExportInfo>(
                OWzx::SliceArtifactExtractor::extractSliceInfo(print, *processorResult));
          if (buildPreviewPackage && processorResult && !processorResult->moves.empty())
          {
            previewPackage = OWzx::PreviewGeometryBuilder::buildFromProcessorResult(
                *processorResult, localPath, packOptionsSnapshot);
            processorResult.reset();
          }
          if (receiver && registeredPrint)
            receiver->unregisterActivePrint(registeredPrint);
          registeredPrint = nullptr;
        }
        catch (const std::exception &ex)
        {
          if (receiver && registeredPrint)
            receiver->unregisterActivePrint(registeredPrint);
          errorText = QString::fromUtf8(ex.what());
        }
        catch (...)
        {
          if (receiver && registeredPrint)
            receiver->unregisterActivePrint(registeredPrint);
          errorText = QObject::tr("Failed to reuse G-code");
        }

        if (!receiver)
          return;

        QMetaObject::invokeMethod(
            receiver,
            [receiver, cancelFlag, localPath, errorText, estimatedTimeLabel,
             targetPlateIndex, targetResultKey, targetPlateLabel, previousMeta,
             processorResult, previewPackage, previousSliceInfo, generation]() {
              if (!receiver)
                return;

              if (generation != receiver->sliceGeneration_)
              {
                if (receiver->activeCancelFlag_ == cancelFlag)
                {
                  receiver->slicing_ = false;
                  receiver->activeCancelFlag_.reset();
                  receiver->activeTargetPlateIndex_ = -1;
                  receiver->activeTargetResultKey_ = -1;
                  emit receiver->slicingChanged();
                }
                return;
              }
              receiver->slicing_ = false;
              receiver->activeCancelFlag_.reset();
              emit receiver->slicingChanged();

              if (cancelFlag && cancelFlag->load())
              {
                receiver->sliceState_ = State::Cancelled;
                receiver->statusLabel_ = QObject::tr("Slicing cancelled");
                receiver->clearActiveTargetResult();
                receiver->publishPlateArtifacts({});
                qInfo("[SliceService] slice cancelled plate=%d reason=%s",
                      targetPlateIndex,
                      receiver->statusLabel_.toUtf8().constData());
                emit receiver->progressChanged();
                emit receiver->resultChanged();
                emit receiver->sliceResultCleared();
                emit receiver->stateChanged();
                emit receiver->sliceFailed(receiver->statusLabel_);
                receiver->activeTargetPlateIndex_ = -1;
                receiver->activeTargetResultKey_ = -1;
                return;
              }

              if (!errorText.isEmpty())
              {
                receiver->sliceState_ = State::Error;
                receiver->statusLabel_ = errorText;
                receiver->clearActiveTargetResult();
                qWarning("[SliceService] slice failed source=%s plate=%d reason=%s",
                         localPath.toUtf8().constData(),
                         targetPlateIndex,
                         errorText.toUtf8().constData());
                emit receiver->progressChanged();
                emit receiver->resultChanged();
                emit receiver->sliceResultCleared();
                emit receiver->stateChanged();
                emit receiver->sliceFailed(errorText);
                receiver->activeTargetPlateIndex_ = -1;
                receiver->activeTargetResultKey_ = -1;
                return;
              }

              receiver->sliceState_ = State::Completed;
              receiver->progress_ = 100;
              receiver->statusLabel_ = QObject::tr("Existing G-code reuse complete");
              receiver->outputPath_ = localPath;
              receiver->estimatedTimeLabel_ = estimatedTimeLabel.isEmpty()
                  ? previousMeta.estimatedTimeLabel
                  : estimatedTimeLabel;
              receiver->resultPlateLabel_ = targetPlateLabel;
              receiver->resultPlateIndex_ = targetPlateIndex;
              receiver->resultWeightLabel_ = previousMeta.resultWeightLabel;
              receiver->resultFilamentLabel_ = previousMeta.resultFilamentLabel;
              receiver->resultCostLabel_ = previousMeta.resultCostLabel;
              receiver->resultLayerCount_ = previousMeta.resultLayerCount;

              if (targetPlateIndex >= 0)
              {
                PlateSliceResult pr;
                pr.estimatedTimeLabel = receiver->estimatedTimeLabel_;
                pr.resultWeightLabel = previousMeta.resultWeightLabel;
                pr.resultFilamentLabel = previousMeta.resultFilamentLabel;
                pr.resultCostLabel = previousMeta.resultCostLabel;
                pr.outputPath = localPath;
                pr.resultLayerCount = previousMeta.resultLayerCount;
                pr.totalFilamentMm = previousMeta.totalFilamentMm;
                pr.source = int(ResultSource::PreviousGCode);
                if (previousMeta.outputPath == localPath)
                  pr.artifacts = previousMeta.artifacts;
                pr.sliceInfo = previousSliceInfo;
                receiver->storePlateResultForKey(targetResultKey, pr);
                const int currentPlateIndex = receiver->plateIndexForResultKey(targetResultKey);
                if (currentPlateIndex >= 0)
                  receiver->setDomainResultValid(currentPlateIndex, true);
              }
              receiver->activeTargetPlateIndex_ = -1;
              receiver->activeTargetResultKey_ = -1;
              receiver->publishPlateArtifacts(previousMeta.outputPath == localPath
                  ? previousMeta.artifacts : nullptr);

              if (previewPackage)
              {
                ++receiver->processorResultId_;
                previewPackage->resultId = receiver->processorResultId_;
                previewPackage->plateResultKey = targetResultKey;
                receiver->activeProcessorResult_.reset();
                if (generation == receiver->sliceGeneration_)
                  receiver->previewCache_.insert(localPath, targetResultKey, previewPackage);
              }
              else if (processorResult && !processorResult->moves.empty())
              {
                receiver->activeProcessorResult_ = processorResult;
                ++receiver->processorResultId_;
              }
              else
              {
                receiver->activeProcessorResult_.reset();
              }

              emit receiver->progressChanged();
              emit receiver->progressUpdated(100, receiver->statusLabel_);
              emit receiver->resultChanged();
              emit receiver->stateChanged();
              emit receiver->sliceStateChanged();
              emit receiver->sliceFinished(receiver->estimatedTimeLabel_);
            },
            Qt::QueuedConnection);
      });

  return true;
}

void SliceService::startSlicePlate(int plateIndex)
{
  if (slicing_)
    return;
  if (!projectService_ || !projectService_->setCurrentPlateIndex(plateIndex))
  {
    sliceState_ = State::Error;
    statusLabel_ = QStringLiteral("Invalid plate selection");
    emit stateChanged();
    emit sliceStateChanged();
    emit sliceFailed(statusLabel_);
    return;
  }
  if (!projectService_->isPlateReadyForSlice(plateIndex))
  {
    sliceState_ = State::Error;
    statusLabel_ = QStringLiteral("Selected plate is outside the printable area");
    emit stateChanged();
    emit sliceStateChanged();
    emit sliceFailed(statusLabel_);
    return;
  }
  startSlice(projectService_->projectName());
}

void SliceService::startSliceAllPlates(const QList<int> &plateIndices)
{
  if (slicing_ || exportActive_ || plateIndices.isEmpty())
    return;

  QList<int> uniquePlates;
  uniquePlates.reserve(plateIndices.size());
  for (int idx : plateIndices) {
    if (idx < 0 || uniquePlates.contains(idx))
      continue;
    if (projectService_ && !projectService_->isPlateReadyForSlice(idx))
      continue;
    uniquePlates.append(idx);
  }
  if (uniquePlates.isEmpty())
    return;

  if (uniquePlates.size() == 1) {
    startSlicePlate(uniquePlates.first());
    return;
  }

  for (QFuture<void> &f : parallelSliceFutures_)
    f.waitForFinished();
  parallelSliceFutures_.clear();

  const QString sourcePath = projectService_ ? projectService_->sourceFilePath() : QString{};
  if (sourcePath.isEmpty()) {
    sliceState_ = State::Error;
    statusLabel_ = QStringLiteral("No sliceable model found");
    emit progressChanged();
    emit stateChanged();
    emit sliceStateChanged();
    emit sliceFailed(statusLabel_);
    return;
  }

  reconcilePersistentSlices();
  clearStoredResult();

  const QStringList plateNames = projectService_ ? projectService_->plateNames() : QStringList{};
  const quint64 generation = sliceGeneration_;
  const CalibConfig calibSnapshot = calibConfig_;
  const QString loadCachedDataDirSnapshot = m_loadCachedDataDir;
  calibConfig_.mode = 0;
  const OWzx::PreviewPackOptions packOptionsSnapshot = preferredPackOptions_;
  const bool buildPreviewPackage = buildPreviewPackageEnabled_;
  const QString appDir = QCoreApplication::applicationDirPath();

  auto jobs = std::make_shared<std::vector<SlicePlateJobInput>>();
  jobs->reserve(size_t(uniquePlates.size()));

  // Upstream Plater::start_next_slice: skip plates that already have a valid
  // slice result so Slice All only works on unsliced/stale plates.
  QList<int> pendingPlates;
  pendingPlates.reserve(uniquePlates.size());
  for (int plateIndex : uniquePlates) {
    if (!hasPlateResult(plateIndex))
      pendingPlates.append(plateIndex);
  }
  if (pendingPlates.isEmpty()) {
    emit sliceAllCompleted(uniquePlates.size(), 0);
    return;
  }

  for (int plateIndex : pendingPlates) {
    const int targetResultKey = resultKeyForPlateIndex(plateIndex);
    plateResults_.remove(targetResultKey);
    previewCache_.removeByPlateKey(targetResultKey);
    setDomainResultValid(plateIndex, false);

    SlicePlateJobInput job;
    job.targetPlateIndex = plateIndex;
    job.targetResultKey = targetResultKey;
    if (projectService_ && plateIndex >= 0)
      job.plateOrigin = projectService_->plateOrigin(plateIndex);
    if (plateIndex >= 0 && plateIndex < plateNames.size() && !plateNames[plateIndex].isEmpty())
      job.targetPlateLabel = plateNames[plateIndex];
    else
      job.targetPlateLabel = QObject::tr("Plate %1").arg(plateIndex + 1);
    job.sourcePath = sourcePath;
    job.appDir = appDir;
    job.packOptions = packOptionsSnapshot;
    job.buildPreviewPackage = buildPreviewPackage;
    job.generation = generation;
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
    job.loadCachedDataDir = loadCachedDataDirSnapshot;
    // Batch 4A (gcode thumbnails): GUI-thread capture for the engine's
    // ThumbnailsGeneratorCallback (see the single-slice job build).
    if (projectService_)
      job.plateThumbnail = projectService_->plateThumbnailImage(plateIndex);

    if (projectService_) {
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

    job.configInputs.bedPoints = bedShape_;
    if (job.configInputs.bedPoints.isEmpty() && appSettings_) {
      const QSizeF bedSize = appSettings_->bedSize();
      job.configInputs.bedPoints = {
          QPointF(0, 0),
          QPointF(bedSize.width(), 0),
          QPointF(bedSize.width(), bedSize.height()),
          QPointF(0, bedSize.height()),
      };
    }
    job.configInputs.mergedPresetConfig = mergedPresetConfig_;
    job.configInputs.filamentSlotNames = filamentSlotNames_;
    job.configInputs.filamentSlotValues = filamentSlotValues_;
    job.configInputs.filamentSlotColours = filamentSlotColours_;
    job.configInputs.mixedFilamentConfig = mixedFilamentConfig_;
    {
      const QString vendor = mergedPresetConfig_.value(QStringLiteral("printer_settings_id")).toString()
          + QLatin1Char(' ')
          + mergedPresetConfig_.value(QStringLiteral("printer_model")).toString();
      job.configInputs.isBblPrinter = vendor.contains(QLatin1String("Bambu Lab"), Qt::CaseInsensitive)
          || vendor.contains(QLatin1String("BBL"), Qt::CaseInsensitive);
    }
    if (projectService_) {
      if (const Slic3r::DynamicPrintConfig *plateCfg = projectService_->plateDynamicConfig(plateIndex)) {
        if (!plateCfg->empty())
          job.configInputs.plateDynamicConfig = *plateCfg;
      }
      job.configInputs.plateFilamentMapMode = projectService_->plateFilamentMapMode(plateIndex);
      const QList<int> plateMaps = projectService_->plateFilamentMaps(plateIndex);
      job.configInputs.plateFilamentMaps.assign(plateMaps.begin(), plateMaps.end());
      // Multi-nozzle batch A: per-filament nozzle/volume plate maps (see the
      // single-plate capture site above for the sizing contract).
      const QList<int> plateNozzleMap = projectService_->plateFilamentNozzleMap(plateIndex);
      job.configInputs.plateFilamentNozzleMap.assign(plateNozzleMap.begin(),
                                                     plateNozzleMap.end());
      const QList<int> plateVolumeMap = projectService_->plateFilamentVolumeMap(plateIndex);
      job.configInputs.plateFilamentVolumeMap.assign(plateVolumeMap.begin(),
                                                     plateVolumeMap.end());
    }

    if (job.modelForSlice && !job.modelForSlice->objects.empty())
      jobs->push_back(std::move(job));
    else if (job.persistentSlot && job.reusedPersistentPrint)
      jobs->push_back(std::move(job));
  }

  emit resultChanged();
  emit sliceResultCleared();

  if (jobs->empty()) {
    sliceState_ = State::Error;
    statusLabel_ = QStringLiteral("No sliceable objects on queued plates");
    emit progressChanged();
    emit stateChanged();
    emit sliceStateChanged();
    emit sliceFailed(statusLabel_);
    return;
  }

  initSlic3rPathsOnGuiThread();

  slicing_ = true;
  sliceState_ = State::Slicing;
  progress_ = 0;
  statusLabel_ = QObject::tr("Slicing %1 plates").arg(int(jobs->size()));
  activeCancelFlag_ = std::make_shared<std::atomic_bool>(false);
  activeTargetPlateIndex_ = jobs->front().targetPlateIndex;
  activeTargetResultKey_ = jobs->front().targetResultKey;
  qInfo("[SliceService] batch slice start plates=%d source=%s",
        int(jobs->size()), sourcePath.toUtf8().constData());
  emit slicingChanged();
  emit progressChanged();
  emit progressUpdated(progress_, statusLabel_);

  struct ParallelBatchState
  {
    int total = 0;
    int remaining = 0;
    int succeeded = 0;
    int failed = 0;
    QString firstError;
    QString lastSuccessEstimate;
  };
  auto batch = std::make_shared<ParallelBatchState>();
  batch->total = int(jobs->size());
  batch->remaining = int(jobs->size());

  auto nextIdx = std::make_shared<std::atomic_int>(0);
  auto completedAtomic = std::make_shared<std::atomic_int>(0);
  const auto cancelFlag = activeCancelFlag_;
  const QPointer<SliceService> receiver(this);
  const int workerCount = std::min<int>(int(jobs->size()), 2);

  parallelSliceFutures_.reserve(workerCount);
  for (int w = 0; w < workerCount; ++w) {
    parallelSliceFutures_.append(QtConcurrent::run(
        [receiver, jobs, nextIdx, completedAtomic, batch, cancelFlag]() mutable {
          auto regPrint = [receiver](Slic3r::Print *p) {
            if (receiver)
              receiver->registerActivePrint(p);
          };
          auto unregPrint = [receiver](Slic3r::Print *p) {
            if (receiver)
              receiver->unregisterActivePrint(p);
          };

          for (;;) {
            const int idx = nextIdx->fetch_add(1, std::memory_order_relaxed);
            if (idx >= int(jobs->size()))
              break;
            SlicePlateJobInput &job = (*jobs)[size_t(idx)];
            auto progressCb = [receiver, completedAtomic, total = batch->total](int p, const QString &label) {
              if (!receiver)
                return;
              const int done = completedAtomic->load(std::memory_order_relaxed);
              const int aggPct = total > 0 ? qBound(0, (done * 100 + qBound(0, p, 100)) / total, 99) : p;
              QMetaObject::invokeMethod(receiver, [receiver, aggPct, label]() {
                if (!receiver || !receiver->slicing_)
                  return;
                receiver->progress_ = aggPct;
                receiver->statusLabel_ = label;
                emit receiver->progressChanged();
                emit receiver->progressUpdated(aggPct, label);
              }, Qt::QueuedConnection);
            };
            auto warningCb = [receiver](const QString &message, bool serious) {
              if (!receiver)
                return;
              QMetaObject::invokeMethod(receiver, [receiver, message, serious]() {
                if (receiver)
                  emit receiver->sliceStepWarning(message, serious);
              }, Qt::QueuedConnection);
            };

            auto outPtr = std::make_shared<SlicePlateJobOutput>(
                executePlateSliceJob(job, cancelFlag, progressCb, warningCb, regPrint, unregPrint));
            completedAtomic->fetch_add(1, std::memory_order_relaxed);

            if (!receiver)
              continue;

            QMetaObject::invokeMethod(
                receiver,
                [receiver, batch, cancelFlag, outPtr]() {
                  if (!receiver)
                    return;
                  SlicePlateJobOutput &out = *outPtr;
                  --batch->remaining;
                  if (out.stepTimeline) {
                    receiver->lastStepTimeline_ = std::move(*out.stepTimeline);
                    if (out.targetPlateIndex >= 0)
                      receiver->plateStepTimelines_.insert(out.targetPlateIndex, receiver->lastStepTimeline_);
                  }

                  const bool plateCancelled = (cancelFlag && cancelFlag->load()) || out.cancelled;
                  const bool plateSucceeded = !plateCancelled && out.errorText.isEmpty();

                  if (plateSucceeded) {
                    ++batch->succeeded;
                    batch->lastSuccessEstimate = out.estimatedTimeLabel;

                    receiver->outputPath_ = out.outputPath;
                    receiver->estimatedTimeLabel_ = out.estimatedTimeLabel;
                    receiver->resultWeightLabel_ = out.resultWeightLabel;
                    receiver->resultPlateLabel_ = out.targetPlateLabel;
                    receiver->resultPlateIndex_ = out.targetPlateIndex;
                    receiver->resultFilamentLabel_ = out.resultFilamentLabel;
                    receiver->resultCostLabel_ = out.resultCostLabel;
                    receiver->resultLayerCount_ = out.layerCount;

                    if (out.targetPlateIndex >= 0 && out.generation == receiver->sliceGeneration_) {
                      PlateSliceResult pr;
                      pr.estimatedTimeLabel = out.estimatedTimeLabel;
                      pr.stealthTimeLabel = out.stealthTimeLabel;
                      pr.resultWeightLabel = out.resultWeightLabel;
                      pr.resultFilamentLabel = out.resultFilamentLabel;
                      pr.resultCostLabel = out.resultCostLabel;
                      pr.outputPath = out.outputPath;
                      pr.resultLayerCount = out.layerCount;
                      pr.totalFilamentMm = receiver->resultTotalFilamentMm();
                      pr.wipeTowerWeightG = out.wipeTowerWeightG;
                      pr.flushWeightG = out.flushWeightG;
                      pr.totalToolchanges = out.totalToolchanges;
                      pr.perExtruderLengthMm = out.perExtruderLengthMm;
                      pr.perExtruderWeightG = out.perExtruderWeightG;
                      pr.source = int(ResultSource::ModelSlice);
                      pr.artifacts = std::make_shared<const PlateSliceArtifacts>(
                          std::move(out.artifacts));
                      pr.sliceInfo = out.sliceInfo;
                      receiver->storePlateResultForKey(out.targetResultKey, pr);
                      const int liveIdx = receiver->plateIndexForResultKey(out.targetResultKey);
                      if (liveIdx >= 0) {
                        receiver->setDomainResultValid(liveIdx, true);
                        if (receiver->projectService_ && out.previewPackage)
                          receiver->projectService_->setPlateToolpathOutside(
                              liveIdx, !out.previewPackage->toolpathsContainedInBed);
                      }
                    }
                    if (out.persistentSlot && out.generation == receiver->sliceGeneration_) {
                      if (out.targetResultKey >= 0 && receiver->projectService_
                          && receiver->projectService_->plateIndexForPrintIndex(out.targetResultKey) >= 0) {
                        receiver->persistentSlices_[out.targetResultKey] = out.persistentSlot;
                      }
                    }
                    if (out.previewPackage) {
                      ++receiver->processorResultId_;
                      out.previewPackage->resultId = receiver->processorResultId_;
                      out.previewPackage->plateResultKey = out.targetResultKey;
                      receiver->activeProcessorResult_.reset();
                      if (out.generation == receiver->sliceGeneration_)
                        receiver->previewCache_.insert(out.outputPath, out.targetResultKey, out.previewPackage);
                    }
                    if (!out.validationWarningText.trimmed().isEmpty())
                      emit receiver->validateWarning(out.validationWarningText.trimmed());
                  } else {
                    ++batch->failed;
                    if (batch->firstError.isEmpty())
                      batch->firstError = plateCancelled ? QObject::tr("Slicing cancelled") : out.errorText;
                  }

                  const bool isLast = (batch->remaining <= 0);
                  if (isLast) {
                    receiver->slicing_ = false;
                    receiver->activeCancelFlag_.reset();
                    receiver->activeTargetPlateIndex_ = -1;
                    receiver->activeTargetResultKey_ = -1;
                    if (cancelFlag && cancelFlag->load()) {
                      receiver->sliceState_ = State::Cancelled;
                      receiver->statusLabel_ = QObject::tr("Slicing cancelled");
                    } else if (batch->succeeded == 0) {
                      receiver->sliceState_ = State::Error;
                      receiver->statusLabel_ = batch->firstError;
                    } else {
                      receiver->sliceState_ = State::Completed;
                      receiver->progress_ = 100;
                      receiver->statusLabel_ = QObject::tr("Slice complete");
                    }
                    emit receiver->slicingChanged();
                  }

                  if (plateSucceeded) {
                    emit receiver->resultChanged();
                    emit receiver->plateSliceCompleted(out.targetPlateIndex, out.outputPath);
                    emit receiver->sliceFinished(out.estimatedTimeLabel);
                  } else if (!plateCancelled) {
                    emit receiver->plateSliceFailed(out.targetPlateIndex, out.errorText);
                  }

                  if (isLast) {
                    const int plate = receiver->projectService_
                        ? receiver->projectService_->currentPlateIndex()
                        : receiver->resultPlateIndex_;
                    if (cancelFlag && cancelFlag->load()) {
                      receiver->publishPlateArtifacts({});
                    } else if (batch->succeeded > 0) {
                      if (!receiver->activatePlateResult(plate)) {
                        receiver->sliceState_ = State::Completed;
                        receiver->statusLabel_ = QObject::tr("Slice complete");
                        receiver->progress_ = 100;
                      }
                    } else {
                      receiver->publishPlateArtifacts({});
                    }
                    emit receiver->progressChanged();
                    emit receiver->progressUpdated(receiver->progress_, receiver->statusLabel_);
                    emit receiver->stateChanged();
                    emit receiver->sliceStateChanged();
                    if ((cancelFlag && cancelFlag->load()) || batch->succeeded == 0)
                      emit receiver->sliceFailed(receiver->statusLabel_);
                    else
                      emit receiver->sliceAllCompleted(batch->succeeded, batch->failed);
                  }
                },
                Qt::QueuedConnection);
          }
        }));
  }
}

bool SliceService::exportGCodeToPath(const QString &targetPath)
{
  std::shared_ptr<const OWzx::PlateSliceExportInfo> sliceInfo;
  if (const PlateSliceResult *result = resultForPlateIndex(resultPlateIndex_))
    sliceInfo = result->sliceInfo;
  return exportSourceToPath(outputPath_, targetPath, defaultExportGCodeFileName(resultPlateIndex_),
                            std::move(sliceInfo));
}

QString SliceService::defaultExportGCodeFileName(int plateIndex) const
{
  QString baseName;
  if (projectService_)
  {
    baseName = projectService_->projectName();
    if (baseName.isEmpty())
      baseName = QFileInfo(projectService_->sourceFilePath()).completeBaseName();
  }
  if (baseName.isEmpty())
    baseName = QFileInfo(outputPath_).completeBaseName();
  baseName = OWzx::GCodeExportService::sanitizeFileStem(baseName);

  const int resolvedPlate = plateIndex >= 0
      ? plateIndex
      : (projectService_ ? projectService_->currentPlateIndex() : resultPlateIndex_);
  const int totalPlates = projectService_ ? projectService_->plateCount() : plateResults_.size();
  if (resolvedPlate >= 0 && totalPlates > 1)
  {
    QString plateLabel;
    if (projectService_)
    {
      const QStringList names = projectService_->plateNames();
      if (resolvedPlate < names.size())
        plateLabel = OWzx::GCodeExportService::sanitizeFileStem(names[resolvedPlate]);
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
        const QString resolvedName = QString::fromStdString(resolved);
        if (!resolvedName.trimmed().isEmpty())
        {
          // Sanitize illegal path characters in the stem (the format is user
          // input; upstream lets the OS reject, the task contract cleans it).
          QFileInfo resolvedInfo(resolvedName);
          QString dir = resolvedInfo.dir().path();
          QString stem = resolvedInfo.completeBaseName();
          const QString suffix = resolvedInfo.suffix();
          stem = OWzx::GCodeExportService::sanitizeFileStem(stem);
          QString out = stem;
          if (!suffix.isEmpty())
            out += QLatin1Char('.') + suffix;
          else
            out = OWzx::GCodeExportService::ensureGcodeSuffix(out);
          if (!dir.isEmpty() && dir != QLatin1String("."))
            out = dir + QLatin1Char('/') + out;
          return out;
        }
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

bool SliceService::exportAllPlateGCodeToDirectory(const QString &directoryPath, const QString &baseName)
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

  if (slicing_ || exportActive_)
  {
    const QString reason = slicing_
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
    for (const OWzx::GCodePlateExportJob &job : jobs)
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
      else if (OWzx::GCodeExportService::comparablePath(srcInfo) ==
               OWzx::GCodeExportService::comparablePath(targetInfo))
        reason = QObject::tr("Choose a different G-code export path");
      const QString comparableTarget = OWzx::GCodeExportService::comparablePath(targetInfo);
      if (reason.isEmpty() && seenTargets.contains(comparableTarget))
        reason = QObject::tr("G-code export targets collide");
      seenTargets.append(comparableTarget);
      if (!reason.isEmpty())
      {
        setExportStatus(State::Completed, progress_, reason);
        OWzx::GCodeExportService::logExportFailure(
            QStringLiteral("all"), job.sourceAbs, job.targetAbs, reason);
        emit exportFailed(reason);
        return false;
      }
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
                                      std::shared_ptr<const OWzx::PlateSliceExportInfo> sliceInfo)
{
  const auto failExport = [this, &sourcePath, &targetPath](const QString &reason) {
    if (!slicing_ && !exportActive_)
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

  if (slicing_)
    return failExport(QObject::tr("Cannot export while slicing"));
  if (exportActive_)
    return failExport(QObject::tr("A G-code export is already in progress"));

  activeExportCancelFlag_ = std::make_shared<std::atomic_bool>(false);
  exportActive_ = true;
  const quint64 generation = ++exportGeneration_;
  const QPointer<SliceService> receiver(this);
  const auto cancelFlag = activeExportCancelFlag_;

  setExportStatus(State::Exporting, 0, QObject::tr("Exporting G-code"));
  emit exportStarted(statusLabel_);

  exportCopyFuture_ = QtConcurrent::run([receiver, cancelFlag, sourceAbs, targetAbs, displayName, totalBytes, generation,
                                         sliceInfo]() {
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

    const OWzx::GCodeExportCopyOutcome outcome =
        OWzx::GCodeExportService::copyGcodeChunked(sourceAbs, targetAbs, totalBytes, cancelFlag, onProgress);

    if (!receiver)
      return;

    // Batch 4A (post_process): upstream finalize_gcode runs the configured
    // scripts on the G-code copy BEFORE the export finishes
    // (BackgroundSlicingProcess.cpp:871) and reports script failures as an
    // export error with nothing usable at the destination. Our target file IS
    // the copy (make_copy semantics), so the scripts edit it in place and a
    // failure removes it before reporting. Runs on this QtConcurrent worker —
    // never the GUI thread.
    OWzx::GCodePostProcessOutcome postProcess;
    if (outcome.ok && sliceInfo && !sliceInfo->postProcessScripts.isEmpty())
    {
      QMetaObject::invokeMethod(receiver, [receiver]() {
        if (receiver)
        {
          receiver->statusLabel_ = QObject::tr("Running post-processing scripts");
          emit receiver->progressUpdated(receiver->progress_, receiver->statusLabel_);
        }
      }, Qt::QueuedConnection);
      postProcess = OWzx::GCodePostProcessor::runScripts(sliceInfo->postProcessScripts,
                                                         outcome.finalPath,
                                                         sliceInfo->postProcessEnv);
    }

    QMetaObject::invokeMethod(receiver, [receiver, outcome, postProcess, sourceAbs, targetAbs, displayName, generation]() {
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

      // Batch 4A (post_process): a failing script leaves nothing usable at
      // the destination (upstream ExportError path). Remove the half-processed
      // copy and surface the script's message.
      if (!postProcess.ok && postProcess.ranScripts)
      {
        QFile::remove(outcome.finalPath);
        const QString reason = postProcess.error.isEmpty()
            ? QObject::tr("Post-processing script failed")
            : postProcess.error;
        receiver->setExportStatus(State::Completed, receiver->progress_, reason);
        OWzx::GCodeExportService::logExportFailure(QStringLiteral("single"), sourceAbs, targetAbs, reason);
        emit receiver->exportFailed(reason);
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

bool SliceService::hasPlateResult(int plateIndex) const
{
  const PlateSliceResult *result = resultForPlateIndex(plateIndex);
  return result && !result->outputPath.isEmpty() && QFileInfo::exists(result->outputPath);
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
  if (slicing_)
    return false;

  const PlateSliceResult *result = resultForPlateIndex(plateIndex);
  if (!result || result->outputPath.isEmpty() || !QFileInfo::exists(result->outputPath))
  {
    if (resultPlateIndex_ != -1 || !outputPath_.isEmpty())
    {
      clearStoredResult();
      emit resultChanged();
      emit sliceResultCleared();
      emit stateChanged();
      emit sliceStateChanged();
    }
    publishPlateArtifacts({});
    return false;
  }

  const auto artifacts = result->artifacts;
  sliceState_ = State::Completed;
  progress_ = 100;
  statusLabel_ = result->source == int(ResultSource::PreviousGCode)
      ? QObject::tr("Existing G-code reuse complete")
      : QObject::tr("Slice complete");
  outputPath_ = result->outputPath;
  estimatedTimeLabel_ = result->estimatedTimeLabel;
  resultWeightLabel_ = result->resultWeightLabel;
  resultPlateIndex_ = plateIndex;
  resultFilamentLabel_ = result->resultFilamentLabel;
  resultLayerCount_ = result->resultLayerCount;
  resultCostLabel_ = result->resultCostLabel;

  if (projectService_)
  {
    const QStringList plateNames = projectService_->plateNames();
    if (plateIndex >= 0 && plateIndex < plateNames.size() && !plateNames[plateIndex].isEmpty())
      resultPlateLabel_ = plateNames[plateIndex];
    else if (plateIndex >= 0)
      resultPlateLabel_ = QObject::tr("Plate %1").arg(plateIndex + 1);
    else
      resultPlateLabel_.clear();
  }

  publishPlateArtifacts(artifacts);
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
  clearStoredResult();
  activeTargetResultKey_ = -1;
  plateResults_.clear();
  plateStepTimelines_.clear();
  previewCache_.clear();
  ++sliceGeneration_;
  persistentSlices_.clear();
  setAllDomainResultsValid(false);
  emit resultChanged();
  emit sliceResultCleared();
  emit stateChanged();
  emit sliceStateChanged();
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
  const bool removedPlateMetadata = removeResultForPlateIndex(plateIndex);
  if (removedPlateMetadata)
    setDomainResultValid(plateIndex, false);
  bool clearedCurrentOutput = false;
  if (resultPlateIndex_ == plateIndex)
  {
    clearStoredResult();
    clearedCurrentOutput = true;
  }

  if (removedPlateMetadata || clearedCurrentOutput)
  {
    emit resultChanged();
    if (clearedCurrentOutput)
      emit sliceResultCleared();
    emit stateChanged();
    emit sliceStateChanged();
  }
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
                                  const QString &shaperType)
{
  calibConfig_ = {mode,   start,       end,      step,    printNumbers, testModel,
                  freqStartX, freqEndX, freqStartY, freqEndY,
                  shaperType.toStdString()};
}
