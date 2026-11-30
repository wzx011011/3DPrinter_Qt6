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
#include "core/services/ProjectService.h"
#include "core/services/SliceArtifactExtractor.h"
#include "core/services/SliceConfigBuilder.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QStringList>
#include <QtConcurrent/QtConcurrentRun>

#include <stdexcept>

SliceService::SliceService(ProjectService *projectService, QObject *parent)
    : QObject(parent), projectService_(projectService)
{
  if (projectService_)
  {
    connect(projectService_, &ProjectService::plateRemoved, this, [this](int printIndex) {
      releasePersistentSlice(printIndex);
      previewCache_.removeByPlateKey(printIndex);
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
  if (Slic3r::Print *active = activePrint_.load(std::memory_order_acquire))
    active->cancel();

  activeSliceFuture_.waitForFinished();
  previousGcodeFuture_.waitForFinished();
  exportAllFuture_.waitForFinished();
  exportCopyFuture_.waitForFinished();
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
    if (Slic3r::Print *active = activePrint_.load(std::memory_order_acquire))
      active->cancel();
  }

  clearStoredResult();
  activeTargetPlateIndex_ = -1;
  activeTargetResultKey_ = -1;
  plateResults_.clear();
  previewCache_.clear();
  ++sliceGeneration_;
  persistentSlices_.clear();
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
    }
  }

  const CalibConfig calibSnapshot = calibConfig_;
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

  QPromise<SliceOutcome> outcomePromise;
  outcomePromise.setProgressRange(0, 100);
  outcomePromise.start();
  lastSliceOutcome_ = outcomePromise.future();

  activeSliceFuture_ = QtConcurrent::run(
      [receiver, cancelFlag, sourcePath, targetPlateIndex, targetResultKey, targetPlateLabel,
       modelForSlice = std::move(modelForSlice),
       persistentSlot = std::move(reusedSlice),
       plateGeometrySignature,
       configInputs = std::move(configInputs),
       calibSnapshot,
       packOptionsSnapshot,
       buildPreviewPackage,
       generation,
       outcomePromise = std::move(outcomePromise)]() mutable
      {
        QString errorText;
        QString outputPath;
        QString estimatedTimeLabel;
        QString resultWeightLabel;
        QString resultFilamentLabel;
        QString resultCostLabel;
        QString resultPlateLabel;
        QString validationWarningText;
        int resultPlateIndex = -1;
        int layerCount = 0;
        WipeTowerGeometry capturedGeometry{};
        FilamentMapResult capturedFilamentMap{};
        SequentialPrintClearance capturedClearance{};
        auto stepTimeline = std::make_shared<std::vector<SliceStepTiming>>();
        std::shared_ptr<Slic3r::GCodeProcessorResult> processorResult;
        std::shared_ptr<OWzx::PreviewRenderPackage> previewPackage;
        bool reusedPersistentPrint = false;

        try
        {
          const auto stepRecorder = std::make_shared<OWzx::StepTimelineRecorder>(stepTimeline);
          auto notify = [receiver, stepRecorder](const char *stepKey, int progress, const QString &label) {
            stepRecorder->record(QString::fromLatin1(stepKey), label, progress);
            if (!receiver)
              return;
            QMetaObject::invokeMethod(receiver, [receiver, progress, label]() {
              if (!receiver)
                return;
              receiver->progress_ = progress;
              receiver->statusLabel_ = label;
              emit receiver->progressChanged();
              emit receiver->progressUpdated(progress, label);
            }, Qt::QueuedConnection);
          };

          if (persistentSlot && !persistentSlot->print)
            persistentSlot.reset();
          if (!persistentSlot)
          {
            persistentSlot = std::make_shared<PersistentSlice>();
            persistentSlot->model = std::move(modelForSlice);
            persistentSlot->print = std::make_unique<Slic3r::Print>();
            persistentSlot->geometrySignature = plateGeometrySignature;
          }
          else
          {
            reusedPersistentPrint = true;
            if (modelForSlice)
            {
              persistentSlot->model = std::move(modelForSlice);
              persistentSlot->geometrySignature = plateGeometrySignature;
            }
          }

          Slic3r::Model *modelForSlicePtr = persistentSlot->model.get();
          Slic3r::Print &print = *persistentSlot->print;
          receiver->activePrint_.store(&print, std::memory_order_release);

          notify("model_prep", 2, QObject::tr("Preparing current plate model"));
          if (!modelForSlicePtr || modelForSlicePtr->objects.empty())
            throw std::runtime_error("Current plate has no sliceable objects");
          {
            int totalVolumes = 0;
            for (const auto *obj : modelForSlicePtr->objects)
            {
              if (obj)
                totalVolumes += int(obj->volumes.size());
            }
            if (totalVolumes == 0)
              throw std::runtime_error("cloned model has 0 volumes (mesh data missing)");
          }
          if (cancelFlag && cancelFlag->load())
            throw std::runtime_error("Slicing cancelled");

          notify("config_prep", 10, QObject::tr("Preparing slice parameters"));
          Slic3r::DynamicPrintConfig config =
              OWzx::SliceConfigBuilder::buildSlicePrintConfig(configInputs);

          print.set_status_callback([receiver, stepRecorder](const Slic3r::PrintBase::SlicingStatus &st) {
            if (!st.text.empty())
            {
              stepRecorder->record(OWzx::SliceArtifactExtractor::stepKeyForEngineText(st.text),
                                   QString::fromStdString(st.text),
                                   st.percent);
            }
            if (!receiver)
              return;
            if (st.flags & (Slic3r::PrintBase::SlicingStatus::UPDATE_PRINT_STEP_WARNINGS
                            | Slic3r::PrintBase::SlicingStatus::UPDATE_PRINT_OBJECT_STEP_WARNINGS))
            {
              if (st.text.empty())
                return;
              const QString message = QString::fromStdString(st.text);
              const bool serious =
                  st.message_type == Slic3r::PrintStateBase::SlicingNotificationType::SlicingReplaceInitEmptyLayers
                  || st.message_type == Slic3r::PrintStateBase::SlicingNotificationType::SlicingEmptyGcodeLayers;
              QMetaObject::invokeMethod(receiver, [receiver, message, serious]() {
                if (receiver)
                  emit receiver->sliceStepWarning(message, serious);
              }, Qt::QueuedConnection);
              return;
            }
            const int p = qBound(0, st.percent, 100);
            const QString label = st.text.empty() ? QObject::tr("Slicing") : QString::fromStdString(st.text);
            QMetaObject::invokeMethod(receiver, [receiver, p, label]() {
              if (!receiver)
                return;
              if (p >= 0)
                receiver->progress_ = p;
              receiver->statusLabel_ = label;
              emit receiver->progressChanged();
              emit receiver->progressUpdated(receiver->progress_, label);
            }, Qt::QueuedConnection);
          });

          notify("param_apply", 18, QObject::tr("Applying slice parameters"));

          {
            const QString tempDir = QDir::tempPath();
            Slic3r::set_temporary_dir(tempDir.toStdString());
            Slic3r::set_data_dir(QCoreApplication::applicationDirPath().toStdString());
            Slic3r::set_resources_dir((QCoreApplication::applicationDirPath() + "/resources").toStdString());
          }

          print.apply(*modelForSlicePtr, config);

          if (calibSnapshot.mode != 0)
          {
            Slic3r::Calib_Params cp;
            cp.mode = static_cast<Slic3r::CalibMode>(calibSnapshot.mode);
            cp.start = calibSnapshot.start;
            cp.end = calibSnapshot.end;
            cp.step = calibSnapshot.step;
            cp.print_numbers = calibSnapshot.printNumbers;
            print.set_calib_params(cp);
            persistentSlot->calibParamsApplied = true;
          }

          if (cancelFlag && cancelFlag->load())
          {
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
            capturedClearance =
                OWzx::SliceArtifactExtractor::packSequentialClearance(collisionPolygons, heightPolygons);
            if (!validationError.string.empty())
              throw std::runtime_error("Slice validation failed: " + validationError.string);
            QString validationWarningJoined;
            for (const Slic3r::StringObjectException &warning : validationWarnings)
            {
              if (warning.string.empty())
                continue;
              if (!validationWarningJoined.isEmpty())
                validationWarningJoined += QLatin1Char('\n');
              validationWarningJoined += QString::fromUtf8(warning.string.c_str());
            }
            validationWarningText = validationWarningJoined;
          }

          notify("validate", 25, QObject::tr("Running slice"));
          print.process();
          if (cancelFlag && cancelFlag->load())
          {
            print.cancel();
            throw std::runtime_error("Slicing cancelled");
          }

          processorResult = std::make_shared<Slic3r::GCodeProcessorResult>();
          const QString appDir = QCoreApplication::applicationDirPath();
          const QString baseName = QFileInfo(sourcePath).completeBaseName();
          const QString fileName = QStringLiteral("%1_p%2_%3.gcode")
                                       .arg(baseName)
                                       .arg(targetResultKey >= 0 ? targetResultKey : 0)
                                       .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_HHmmss_zzz")));
          const QString targetPath = QDir(appDir).filePath(fileName);
          const std::string generated = print.export_gcode(targetPath.toStdString(), processorResult.get());
          outputPath = QString::fromStdString(generated);

          const OWzx::SliceResultSummary summary =
              OWzx::SliceArtifactExtractor::extractResultSummary(print, *processorResult);
          estimatedTimeLabel = summary.estimatedTimeLabel;
          resultWeightLabel = summary.resultWeightLabel;
          resultFilamentLabel = summary.resultFilamentLabel;
          resultCostLabel = summary.resultCostLabel;
          layerCount = summary.layerCount;

          capturedGeometry =
              OWzx::SliceArtifactExtractor::extractWipeTowerGeometry(print, targetPlateIndex);
          capturedFilamentMap =
              OWzx::SliceArtifactExtractor::extractFilamentMap(print);

          resultPlateLabel = targetPlateLabel;
          resultPlateIndex = targetPlateIndex;

          // Record P4 step-profile sentinel right after engine export so
          // gcode_export timing measures libslic3r export cleanly.
          stepRecorder->record(QLatin1String(OWzx::kStepTimelineDoneKey),
                               QObject::tr("Slice worker finished"), 100);

          // Phase B: build immutable PreviewRenderPackage + pre-packed GCV1
          // payload off the GUI thread, then release the ~40 MB processor moves
          // vector immediately on the worker thread.
          if (buildPreviewPackage && processorResult && !processorResult->moves.empty())
          {
            previewPackage = OWzx::PreviewGeometryBuilder::buildFromProcessorResult(
                *processorResult, outputPath, packOptionsSnapshot);
            processorResult.reset();
          }

          receiver->activePrint_.store(nullptr, std::memory_order_release);
        }
        catch (const std::exception &ex)
        {
          receiver->activePrint_.store(nullptr, std::memory_order_release);
          errorText = QString::fromUtf8(ex.what());
        }
        catch (...)
        {
          receiver->activePrint_.store(nullptr, std::memory_order_release);
          errorText = QObject::tr("Slicing failed");
        }

        {
          SliceOutcome outcome;
          outcome.errorText = errorText;
          outcome.cancelled = cancelFlag && cancelFlag->load();
          outcome.outputPath = outputPath;
          outcome.plateIndex = resultPlateIndex;
          outcome.plateLabel = resultPlateLabel;
          outcome.generation = generation;
          outcomePromise.addResult(outcome);
        }

        if (!receiver)
          return;

        QMetaObject::invokeMethod(
            receiver,
            [receiver, cancelFlag, outputPath, errorText, estimatedTimeLabel,
             resultWeightLabel, resultPlateLabel, resultPlateIndex, targetResultKey,
             resultFilamentLabel, resultCostLabel, layerCount, validationWarningText,
             capturedGeometry, capturedFilamentMap, capturedClearance, stepTimeline,
             persistentSlot, reusedPersistentPrint, processorResult, previewPackage,
             generation]() {
              if (!receiver)
                return;

              receiver->slicing_ = false;
              receiver->activeCancelFlag_.reset();
              receiver->lastStepTimeline_ = std::move(*stepTimeline);
              emit receiver->slicingChanged();

              if (cancelFlag && cancelFlag->load())
              {
                receiver->sliceState_ = State::Cancelled;
                receiver->statusLabel_ = QObject::tr("Slicing cancelled");
                receiver->clearActiveTargetResult();
                emit receiver->sequentialPrintClearanceReady(SequentialPrintClearance{});
                qInfo("[SliceService] slice cancelled plate=%d reason=%s",
                      resultPlateIndex,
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
                emit receiver->sequentialPrintClearanceReady(SequentialPrintClearance{});
                qWarning("[SliceService] slice failed plate=%d reason=%s",
                         resultPlateIndex,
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
              receiver->statusLabel_ = QObject::tr("Slice complete");
              receiver->outputPath_ = outputPath;
              receiver->estimatedTimeLabel_ = estimatedTimeLabel;
              receiver->resultWeightLabel_ = resultWeightLabel;
              receiver->resultPlateLabel_ = resultPlateLabel;
              receiver->resultPlateIndex_ = resultPlateIndex;
              receiver->resultFilamentLabel_ = resultFilamentLabel;
              receiver->resultCostLabel_ = resultCostLabel;
              receiver->resultLayerCount_ = layerCount;

              if (resultPlateIndex >= 0 && generation == receiver->sliceGeneration_)
              {
                PlateSliceResult pr;
                pr.estimatedTimeLabel = estimatedTimeLabel;
                pr.resultWeightLabel = resultWeightLabel;
                pr.resultFilamentLabel = resultFilamentLabel;
                pr.resultCostLabel = resultCostLabel;
                pr.outputPath = outputPath;
                pr.resultLayerCount = receiver->resultLayerCount_;
                pr.totalFilamentMm = receiver->resultTotalFilamentMm();
                pr.source = int(ResultSource::ModelSlice);
                receiver->storePlateResultForKey(targetResultKey, pr);
                const int currentPlateIndex = receiver->plateIndexForResultKey(targetResultKey);
                if (currentPlateIndex >= 0)
                  receiver->setDomainResultValid(currentPlateIndex, true);
              }

              if (persistentSlot && generation == receiver->sliceGeneration_)
              {
                if (targetResultKey >= 0 && receiver->projectService_
                    && receiver->projectService_->plateIndexForPrintIndex(targetResultKey) >= 0)
                {
                  receiver->persistentSlices_[targetResultKey] = persistentSlot;
                  if (reusedPersistentPrint)
                  {
                    ++receiver->persistentSliceReuseCount_;
                    qInfo("[SliceService] persistent print reused (print id %d, reuse count %lld)",
                          targetResultKey,
                          static_cast<long long>(receiver->persistentSliceReuseCount_));
                  }
                  else
                  {
                    ++receiver->persistentSliceRebuildCount_;
                    qInfo("[SliceService] persistent print stored (print id %d, rebuild count %lld)",
                          targetResultKey,
                          static_cast<long long>(receiver->persistentSliceRebuildCount_));
                  }
                }
              }

              receiver->activeTargetPlateIndex_ = -1;
              receiver->activeTargetResultKey_ = -1;
              qInfo("[SliceService] slice finished plate=%d output=%s layers=%d",
                    resultPlateIndex,
                    outputPath.toUtf8().constData(),
                    layerCount);

              if (previewPackage)
              {
                ++receiver->processorResultId_;
                previewPackage->resultId = receiver->processorResultId_;
                previewPackage->plateResultKey = targetResultKey;
                receiver->activeProcessorResult_.reset();
                if (generation == receiver->sliceGeneration_)
                  receiver->previewCache_.insert(outputPath, targetResultKey, previewPackage);
              }
              else if (processorResult && !processorResult->moves.empty())
              {
                receiver->activeProcessorResult_ = processorResult;
                ++receiver->processorResultId_;
              }

              emit receiver->progressChanged();
              emit receiver->progressUpdated(100, receiver->statusLabel_);
              emit receiver->resultChanged();
              if (!validationWarningText.trimmed().isEmpty())
                emit receiver->validateWarning(validationWarningText.trimmed());
              emit receiver->sliceFinished(receiver->estimatedTimeLabel_);

              qInfo("[SliceService] wipe-tower ready valid=%d w=%.2f d=%.2f h=%.2f x=%.2f z=%.2f",
                    capturedGeometry.valid ? 1 : 0,
                    capturedGeometry.width, capturedGeometry.depth,
                    capturedGeometry.height, capturedGeometry.x, capturedGeometry.z);
              emit receiver->wipeTowerGeometryReady(capturedGeometry);

              qInfo("[SliceService] filament-map ready valid=%d mode=%d count=%d",
                    capturedFilamentMap.valid ? 1 : 0,
                    static_cast<int>(capturedFilamentMap.mode),
                    static_cast<int>(capturedFilamentMap.maps.size()));
              emit receiver->filamentMapReady(capturedFilamentMap);
              emit receiver->sequentialPrintClearanceReady(capturedClearance);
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
  if (Slic3r::Print *active = activePrint_.load(std::memory_order_acquire))
    active->cancel();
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
  progress_ = 0;
  statusLabel_ = QObject::tr("Reusing existing G-code");
  outputPath_.clear();
  activeCancelFlag_ = std::make_shared<std::atomic_bool>(false);
  emit slicingChanged();
  emit progressChanged();
  emit progressUpdated(progress_, statusLabel_);

  const QPointer<SliceService> receiver(this);
  const auto cancelFlag = activeCancelFlag_;
  const OWzx::PreviewPackOptions packOptionsSnapshot = preferredPackOptions_;
  const bool buildPreviewPackage = buildPreviewPackageEnabled_;
  const quint64 generation = sliceGeneration_;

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
       targetPlateLabel, previousMeta, packOptionsSnapshot, buildPreviewPackage,
       generation]()
      {
        QString errorText;
        QString estimatedTimeLabel;
        std::shared_ptr<Slic3r::GCodeProcessorResult> processorResult;
        std::shared_ptr<OWzx::PreviewRenderPackage> previewPackage;

        try
        {
          Slic3r::Print print;
          processorResult = std::make_shared<Slic3r::GCodeProcessorResult>();
          print.export_gcode_from_previous_file(localPath.toStdString(), processorResult.get());
          estimatedTimeLabel = OWzx::SliceArtifactExtractor::formatDurationLabel(
              processorResult->print_statistics.modes[0].time);
          if (buildPreviewPackage && processorResult && !processorResult->moves.empty())
          {
            previewPackage = OWzx::PreviewGeometryBuilder::buildFromProcessorResult(
                *processorResult, localPath, packOptionsSnapshot);
            processorResult.reset();
          }
        }
        catch (const std::exception &ex)
        {
          errorText = QString::fromUtf8(ex.what());
        }
        catch (...)
        {
          errorText = QObject::tr("Failed to reuse G-code");
        }

        if (!receiver)
          return;

        QMetaObject::invokeMethod(
            receiver,
            [receiver, cancelFlag, localPath, errorText, estimatedTimeLabel,
             targetPlateIndex, targetResultKey, targetPlateLabel, previousMeta,
             processorResult, previewPackage, generation]() {
              if (!receiver)
                return;

              receiver->slicing_ = false;
              receiver->activeCancelFlag_.reset();
              emit receiver->slicingChanged();

              if (cancelFlag && cancelFlag->load())
              {
                receiver->sliceState_ = State::Cancelled;
                receiver->statusLabel_ = QObject::tr("Slicing cancelled");
                receiver->clearActiveTargetResult();
                emit receiver->sequentialPrintClearanceReady(SequentialPrintClearance{});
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
                receiver->storePlateResultForKey(targetResultKey, pr);
                const int currentPlateIndex = receiver->plateIndexForResultKey(targetResultKey);
                if (currentPlateIndex >= 0)
                  receiver->setDomainResultValid(currentPlateIndex, true);
              }
              receiver->activeTargetPlateIndex_ = -1;
              receiver->activeTargetResultKey_ = -1;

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

bool SliceService::exportGCodeToPath(const QString &targetPath)
{
  return exportSourceToPath(outputPath_, targetPath, defaultExportGCodeFileName(resultPlateIndex_));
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
  return exportSourceToPath(result->outputPath, targetPath, defaultExportGCodeFileName(plateIndex));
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
      QDir::cleanPath(OWzx::GCodeExportService::localPathFromDialogValue(directoryPath).trimmed());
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

  QList<OWzx::GCodePlateExportJob> jobs;
  qInfo("[SliceService] export all start dir=%s base=%s storedPlates=%d",
        dir.absolutePath().toUtf8().constData(),
        stem.toUtf8().constData(),
        int(plateResults_.size()));
  for (auto it = plateResults_.constBegin(); it != plateResults_.constEnd(); ++it)
  {
    const int plateIndex = plateIndexForResultKey(it.key());
    if (plateIndex < 0)
      continue;
    if (projectService_ && (projectService_->isPlateLocked(plateIndex) || !projectService_->isPlatePrintable(plateIndex)))
      continue;
    if (it->outputPath.isEmpty())
      continue;

    OWzx::GCodePlateExportJob job;
    job.sourceAbs = it->outputPath;
    job.targetAbs = dir.filePath(
        OWzx::GCodeExportService::ensureGcodeSuffix(QStringLiteral("%1_plate%2").arg(stem).arg(plateIndex + 1)));
    jobs.append(job);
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

bool SliceService::exportSourceToPath(const QString &sourcePath, const QString &targetPath, const QString &displayName)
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

  exportCopyFuture_ = QtConcurrent::run([receiver, cancelFlag, sourceAbs, targetAbs, displayName, totalBytes, generation]() {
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
    return false;
  }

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

  emit progressChanged();
  emit resultChanged();
  emit stateChanged();
  emit sliceStateChanged();
  return true;
}

void SliceService::clearPlateResults()
{
  clearStoredResult();
  activeTargetResultKey_ = -1;
  plateResults_.clear();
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

void SliceService::setCalibParams(int mode, double start, double end, double step,
                                  bool printNumbers, int testModel)
{
  calibConfig_ = {mode, start, end, step, printNumbers, testModel};
}
