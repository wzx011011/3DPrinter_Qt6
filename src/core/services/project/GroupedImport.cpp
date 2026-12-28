#include "core/services/MultipartPrompt.h"
#include "core/services/ProjectService.h"
#include "core/services/project/ProjectServiceInternal.h"
#include "core/services/project/BinaryStlFastReader.h"

#include "core/services/project/ObjColorImport.h"
#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>
#include <QPointer>
#include <QDir>
#include <QFileInfo>
#include "core/util/LocalPath.h"

using namespace OWzx::ProjectInternal;

// AU-grouping: grouped multi-file plate import (extracted from
// ProjectIOService.cpp for the file-size gate). Shared temp-model loading
// (fail-fast legacy + tolerant grouped), append/centring, and the
// ask_multi grouping entry points.

namespace {
bool readImportModels(const QStringList &filePaths, bool failFast,
                      QList<Slic3r::Model> &outModels, QStringList &outLoadedPaths,
                      QStringList &outErrors, int &cancelledCount, QString &lastError,
                      const std::shared_ptr<StepMeshPrompt> &stepPrompt,
                      const std::shared_ptr<MultipartPrompt> &multipartPrompt,
                      OWzx::ObjColor::Sources *colors = nullptr,
                      const std::shared_ptr<std::atomic_bool> &cancel = {})
{
  const QSet<QString> supportedSuffixes = {
      QStringLiteral("3mf"), QStringLiteral("stl"), QStringLiteral("obj"),
      QStringLiteral("step"), QStringLiteral("stp"), QStringLiteral("amf"),
      QStringLiteral("drc"), QStringLiteral("glb"), QStringLiteral("svg")};  // upstream pattern_drop (Plater.cpp:17321)
  outModels.clear();
  outLoadedPaths.clear();
  outErrors.clear();
  cancelledCount = 0;
  outModels.reserve(filePaths.size());
  for (const QString &pathValue : filePaths)
  {
    if (cancel && cancel->load())
      return false;
    const QString localPath = OWzx::urlToLocalPath(pathValue);
    const QFileInfo fileInfo(localPath);
    QString error;
    if (!fileInfo.isFile() || !supportedSuffixes.contains(fileInfo.suffix().toLower()))
    {
      error = ProjectService::tr("Invalid model file");
    }
    else
    {
      try
      {
        const Slic3r::LoadStrategy loadStrategy =
            Slic3r::LoadStrategy::AddDefaultInstances | Slic3r::LoadStrategy::LoadModel;
        bool stepCancelled = false;
        Slic3r::Model imported;
        if (isStepModelPath(localPath))
        {
          imported = readStepModel(fileInfo.absoluteFilePath(), loadStrategy, stepPrompt, &stepCancelled);
        }
        else if (colors && fileInfo.suffix().compare(QStringLiteral("obj"), Qt::CaseInsensitive) == 0)
          imported = OWzx::ObjColor::read(fileInfo.absoluteFilePath(), *colors, *cancel);
        else if (!tryReadBinaryStlFast(fileInfo.absoluteFilePath(), loadStrategy, imported, cancel))
        {
          imported = Slic3r::Model::read_from_file(
              QDir::toNativeSeparators(fileInfo.absoluteFilePath()).toStdString(), nullptr, nullptr, loadStrategy);
        }
        if (cancel && cancel->load())
          return false;
        if (stepCancelled)
        {
          ++cancelledCount;  // upstream skips a cancelled STEP file without an error
          continue;
        }
        const bool hasImportableObject = std::any_of(imported.objects.cbegin(), imported.objects.cend(),
            [](const Slic3r::ModelObject *object) { return object != nullptr; });
        if (!hasImportableObject)
          error = ProjectService::tr("Model file has no objects");
        else
        {
          // Upstream add_model: a model that reads as multiple objects at
          // different heights asks whether to load as a single object with
          // multiple parts (convert_multipart_object on YES). Temp models
          // here are never project loads, so is_project_file is false for
          // every file (upstream load_files LoadModel path) — no suffix
          // exclusion. Asked once per file, before any append.
          if (imported.looks_like_multipart_object()
              && multipartPrompt->ask(fileInfo.fileName(), int(imported.objects.size())))
            imported.convert_multipart_object(1);
          outModels.append(std::move(imported));
          outLoadedPaths.append(fileInfo.absoluteFilePath());
          continue;
        }
      }
      catch (const std::exception &exception)
      {
        error = QString::fromUtf8(exception.what());
      }
    }
    if (failFast)
    {
      lastError = error;
      return false;
    }
    outErrors.append(ProjectService::tr("%1: %2").arg(fileInfo.fileName(), error));
  }
  return !outModels.isEmpty();
}


void groupModels(QList<Slic3r::Model> &importedModels, bool asSingleMultipart)
{
  if (asSingleMultipart)
  {
    // Upstream convert-before-load (Plater.cpp:10109): merge every loaded
    // object's volumes into one multi-part object on a scratch model so
    // relative positioning survives exactly. With <2 objects there is
    // nothing to convert. Fall through to separate append.
    Slic3r::Model scratch;
    size_t totalObjects = 0;
    for (const Slic3r::Model &imported : importedModels)
      for (const Slic3r::ModelObject *obj : imported.objects)
        if (obj)
        {
          scratch.add_object(*obj);
          ++totalObjects;
        }
    if (totalObjects >= 2)
    {
      scratch.convert_multipart_object(0);
      if (!scratch.objects.empty())
      {
        importedModels.clear();
        importedModels.append(std::move(scratch));
      }
    }
  }
}

struct ObjBatch {
  QList<Slic3r::Model> models;
  QStringList paths;
  QString error;
  int skipped = 0;
  std::vector<std::shared_ptr<const OWzx::MeshChunk>> chunks;
  std::shared_ptr<const OWzx::ObjColor::Import> colors;
};
} // namespace

bool ProjectService::loadImportModels(const QStringList &filePaths, bool failFast,
                      QList<Slic3r::Model> &outModels, QStringList &outLoadedPaths,
                      QStringList &outErrors, int &cancelledCount)
{
  return readImportModels(filePaths, failFast, outModels, outLoadedPaths, outErrors,
                          cancelledCount, lastError_, stepMeshPrompt_, multipartPrompt_);
}

bool ProjectService::loadObjFilesForEditor(int plate, const QStringList &paths, bool grouped,
                                           bool singleObject, bool autoDrop)
{
  if (loading_ || activeCancelFlag_ || saving_ || !m_plateList || !m_plateList->plate(plate)
      || paths.empty()) {
    lastError_ = saving_ ? saveBusyReason() : tr("Cannot import into this plate now.");
    return false;
  }
  loading_ = true;
  lastLoadCanceled_ = false;
  loadProgress_ = 0;
  const auto cancel = activeCancelFlag_ = std::make_shared<std::atomic_bool>(false);
  const int targetPrintIndex = platePrintIndex(plate);
  auto *watcher = new QFutureWatcher<std::shared_ptr<ObjBatch>>(this);
  connect(this, &QObject::destroyed, watcher, [cancel] { cancel->store(true); });
  connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, cancel, plate, targetPrintIndex, grouped, autoDrop] {
    watcher->deleteLater();
    if (cancel != activeCancelFlag_)
      return;
    const auto batch = watcher->result();
    QPointer<ProjectService> guard(this);
    // Keep the token through the final notifications. Append as a document
    // edit after loading, so the normal dirty and file-tree observers run.
    loading_ = false;
    emit loadingChanged();
    if (!guard || activeCancelFlag_ != cancel)
      return;
    const auto cancelled = [&] {
      return cancel->load() || saving_ || !m_plateList || platePrintIndex(plate) != targetPrintIndex;
    };
    loadProgress_ = !cancelled() && batch->error.isEmpty() ? 100 : 0;
    emit loadProgressChanged();
    if (!guard || activeCancelFlag_ != cancel)
      return;
    if (loadProgress_ == 100)
      emit loadProgressUpdated(100, tr("完成导入"));
    if (!guard || activeCancelFlag_ != cancel)
      return;
    lastLoadCanceled_ = cancelled();
    bool success = false;
    m_lastImportMergedIntoScene = false;
    if (!lastLoadCanceled_ && batch->error.isEmpty()) {
      for (const auto &chunk : batch->chunks)
        m_meshBufferPool.store(chunk);
      emit editorImportCommitting(false);
      if (!guard || activeCancelFlag_ != cancel)
        return;
      if (cancelled())
        lastLoadCanceled_ = true;
      else
        success = appendImportedModels(plate, batch->models, batch->paths.first(), grouped, autoDrop);
      if (!guard || activeCancelFlag_ != cancel)
        return;
      m_lastImportMergedIntoScene = success;
    } else {
      lastError_ = batch->error;
    }
    if (lastLoadCanceled_)
      lastError_ = tr("已取消加载");
    activeCancelFlag_.reset();
    if (success)
      importedObjColors_ = batch->colors;
    const auto message = !success ? lastError_ : batch->skipped
        ? tr("Imported %1 of %2 file(s); skipped %3").arg(batch->paths.size())
             .arg(batch->paths.size() + batch->skipped).arg(batch->skipped)
        : tr("Imported %1 file(s)").arg(batch->paths.size());
    emit loadFinished(success, message);
    if (guard)
      importedObjColors_.reset();
  }, Qt::QueuedConnection);
  QPointer<ProjectService> self(this);
  QPointer<QFutureWatcher<std::shared_ptr<ObjBatch>>> watcherGuard(watcher);
  emit loadingChanged();
  if (!self || !watcherGuard || activeCancelFlag_ != cancel)
    return false;
  emit loadProgressChanged();
  if (!self || !watcherGuard || activeCancelFlag_ != cancel)
    return false;
  emit loadProgressUpdated(0, tr("读取数据"));
  if (!self || !watcherGuard || activeCancelFlag_ != cancel)
    return false;
  watcherGuard->setFuture(QtConcurrent::run([paths, grouped, singleObject, cancel,
                                         step = stepMeshPrompt_, multipart = multipartPrompt_] {
    auto batch = std::make_shared<ObjBatch>();
    try {
      OWzx::ObjColor::Sources sources;
      QStringList errors;
      int skipped = 0;
      if (!readImportModels(paths, !grouped, batch->models, batch->paths, errors, skipped,
                            batch->error, step, multipart, &sources, cancel)) {
        if (batch->error.isEmpty())
          batch->error = errors.empty() ? tr("No importable model files") : errors.join('\n');
        return batch;
      }
      batch->skipped = skipped + int(errors.size());
      groupModels(batch->models, singleObject);
      QList<const Slic3r::Model *> models;
      for (auto &model : batch->models) {
        if (cancel->load())
          return batch;
        model.add_default_instances();
        models.append(&model);
        auto chunks = prepareImportedChunks(model, *cancel);
        batch->chunks.insert(batch->chunks.end(), chunks.begin(), chunks.end());
      }
      batch->colors = OWzx::ObjColor::prepare(std::move(sources), models, *cancel);
    } catch (const std::exception &error) {
      batch->error = QString::fromUtf8(error.what());
    } catch (...) {
      batch->error = tr("Model import failed");
    }
    return batch;
  }));
  return true;
}

bool ProjectService::addFilesToPlateGrouped(int plateIndex, const QStringList &filePaths,
                                            bool asSingleMultipart, bool autoDrop,
                                            int *importedFileCount, int *skippedFileCount)
{
  if (importedFileCount)
    *importedFileCount = 0;
  if (skippedFileCount)
    *skippedFileCount = 0;
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount()
      || filePaths.isEmpty()) {
    lastError_ = tr("Invalid plate import request");
    return false;
  }
  if (saving_) {
    lastError_ = saveBusyReason();
    return false;
  }

  QList<Slic3r::Model> importedModels;
  QStringList loadedPaths;
  QStringList errors;
  int cancelledCount = 0;
  const bool loadedAny = loadImportModels(filePaths, false, importedModels, loadedPaths,
                                          errors, cancelledCount);
  const int skipped = int(errors.size()) + cancelledCount;
  if (skippedFileCount)
    *skippedFileCount = skipped;
  if (!loadedAny)
  {
    lastError_ = errors.isEmpty() ? tr("No importable model files") : errors.join(QStringLiteral("\n"));
    return false;
  }

  groupModels(importedModels, asSingleMultipart);
  const bool ok = appendImportedModels(plateIndex, importedModels,
                                       loadedPaths.isEmpty() ? QString() : loadedPaths.first(),
                                       true, autoDrop);
  if (importedFileCount)
    *importedFileCount = loadedAny ? int(loadedPaths.size()) : 0;
  return ok;
}

bool ProjectService::appendImportedModels(int plateIndex, QList<Slic3r::Model> &importedModels,
                                          const QString &firstLoadedPath, bool applyAutoDrop,
                                          bool autoDrop)
{
  if (!model_)
    model_ = new Slic3r::Model();
  OWzx::PartPlate *targetPlate = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  if (!targetPlate) {
    lastError_ = tr("Target plate is unavailable");
    return false;
  }

  // Every instance this call adds, so the batch can be placed on the target
  // plate once the loop is done (see the placement block below).
  std::vector<std::pair<Slic3r::ModelObject *, size_t>> addedInstances;
  for (const Slic3r::Model &imported : importedModels) {
    for (const Slic3r::ModelObject *importedObject : imported.objects) {
      if (!importedObject)
        continue;
      Slic3r::ModelObject *addedObject = model_->add_object(*importedObject);
      if (!addedObject)
        continue;
      if (addedObject->instances.empty())
        addedObject->add_instance();
      if (applyAutoDrop)
        addedObject->auto_drop = autoDrop;
      for (size_t instanceIdx = 0; instanceIdx < addedObject->instances.size(); ++instanceIdx)
        addedInstances.emplace_back(addedObject, instanceIdx);

      const int objectIndex = int(model_->objects.size()) - 1;
      objectNames_.append(addedObject->name.empty()
                              ? tr("Object %1").arg(objectIndex + 1)
                              : QString::fromStdString(addedObject->name));
      objectModuleNames_.append(addedObject->module_name.empty()
                                    ? QStringLiteral("default")
                                    : QString::fromStdString(addedObject->module_name));
      const bool printable = !addedObject->instances.empty()
          && addedObject->instances.front() && addedObject->instances.front()->printable;
      objectPrintableStates_.append(printable);
      objectVisibleStates_.append(printable);
      objectPositions_.append(QVector3D(0, 0, 0));
      objectRotations_.append(QVector3D(0, 0, 0));
      objectScales_.append(QVector3D(1, 1, 1));
      for (int instanceIndex = 0; instanceIndex < int(addedObject->instances.size()); ++instanceIndex) {
        if (addedObject->instances[size_t(instanceIndex)])
          targetPlate->addInstance(objectIndex, instanceIndex);
      }
    }
  }

  // Plate membership is derived from world position (computePlateIndex /
  // rebuildPlateMembership, and the arrange pipeline re-buckets by position), so
  // registering the instances on `targetPlate` alone is not enough: a model
  // keeps the coordinates it was authored with (around the first plate), the
  // next membership rebuild moves it to plate 0, and "add to plate N" silently
  // landed on plate 1. Upstream Plater::load_files centres the imported batch
  // on the target plate (center_instances_around_point of the plate); do the
  // same, keeping the batch's relative layout.
  const double plateW = m_plateList->plateWidth();
  const double plateD = m_plateList->plateDepth();
  if (!addedInstances.empty() && plateW > 0.0 && plateD > 0.0) {
    Slic3r::BoundingBoxf3 batchBox;
    for (const auto &entry : addedInstances)
      batchBox.merge(entry.first->instance_bounding_box(entry.second, false));
    if (batchBox.defined) {
      double plateOffsetX = 0.0, plateOffsetY = 0.0;
      OWzx::PartPlateGridLayout::gridOffset(plateIndex, m_plateList->plateCount(),
                                            plateW, plateD, &plateOffsetX, &plateOffsetY);
      const Slic3r::Vec3d batchCenter = batchBox.center();
      const Slic3r::Vec3d delta(plateOffsetX + plateW * 0.5 - batchCenter.x(),
                                plateOffsetY + plateD * 0.5 - batchCenter.y(), 0.0);
      for (const auto &entry : addedInstances) {
        Slic3r::ModelInstance *instance = entry.first->instances[entry.second];
        instance->set_offset(instance->get_offset() + delta);
      }
    }
  }

  // AU-grouping: upstream load_model_objects auto-drop (per-instance drop to
  // the bed) runs after centring; without it authored Z is preserved
  // (the legacy addFilesToPlate behavior, kept for existing callers).
  if (applyAutoDrop && autoDrop)
  {
    for (const auto &entry : addedInstances)
    {
      Slic3r::ModelInstance *instance = entry.first->instances[entry.second];
      const Slic3r::BoundingBoxf3 box = entry.first->instance_bounding_box(entry.second, false);
      if (box.defined && box.min.z() != 0.0)
      {
        Slic3r::Vec3d offset = instance->get_offset();
        offset.z() -= box.min.z();
        instance->set_offset(offset);
      }
    }
  }
  modelCount_ = objectNames_.size();
  // Only a user file changes the source. Bundled samples are scene edits.
  if (!firstLoadedPath.isEmpty())
    sourceFilePath_ = QFileInfo(firstLoadedPath).absoluteFilePath();
  syncTransformsFromModel();
  lastError_.clear();
  emit projectChanged();
  emit plateDataLoaded(m_plateList->plateCount());
  return true;
}

