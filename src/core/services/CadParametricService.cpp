#include "core/services/CadParametricService.h"

#include "core/services/CadArchiveBindings.h"
#include "core/services/CadProjectPersistence.h"
#include "core/services/CadQuadViewRenderer.h"
#include "core/services/CadSandboxRunner.h"

#include "core/services/ProjectService.h"

#include <libslic3r/Format/STL.hpp>
#include <libslic3r/Model.hpp>

#include <QUrl>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QPointer>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <limits>

namespace OWzx {

namespace {

/// Shared QML-info map builder for parametricInfoForObject /
/// activeRecordInfo (deduplicates the hasStep + editSerial + cached quadViews decoration).
QVariantMap buildRecordInfo(const CadParametricService &service,
                            const CadParametricRecord &rec,
                            int resolvedObjectIndex) {
  Q_UNUSED(service);
  QVariantMap map = rec.toVariantMap(resolvedObjectIndex);
  map.insert(QStringLiteral("hasStep"),
             !rec.stepPath.isEmpty() && QFileInfo::exists(rec.stepPath));
  map.insert(QStringLiteral("editSerial"), QString::number(rec.editSerial));
  bool hasColorStl = false;
  for (const CadColorPart &p : rec.colorParts) {
    if (!p.stlPath.isEmpty() && QFileInfo::exists(p.stlPath)) {
      hasColorStl = true;
      break;
    }
  }
  const bool hasQuadViews =
      rec.quadView.available || hasColorStl ||
      (!rec.stlPath.isEmpty() && QFileInfo::exists(rec.stlPath));
  map.insert(QStringLiteral("hasQuadViews"), hasQuadViews);
  QVariantList cachedViews;
  if (rec.quadView.available) {
    cachedViews.reserve(rec.quadView.views.size());
    for (const CadRenderedView &v : rec.quadView.views) {
      QVariantMap item;
      item.insert(QStringLiteral("view"), v.viewName);
      item.insert(QStringLiteral("label"), v.label);
      item.insert(QStringLiteral("width"), v.width);
      item.insert(QStringLiteral("height"), v.height);
      item.insert(QStringLiteral("dataUri"),
                  QStringLiteral("data:image/png;base64,") + v.base64Png);
      cachedViews.append(item);
    }
  }
  map.insert(QStringLiteral("quadViews"), cachedViews);
  return map;
}

}  // namespace

// ── CadParametricService ─────────────────────────────────────────────────────

CadParametricService::CadParametricService(ProjectService *project,
                                           QObject *parent)
    : QObject(parent) {
  qRegisterMetaType<OWzx::CadBuildResult>("OWzx::CadBuildResult");
  qRegisterMetaType<OWzx::CadQuadViewSnapshot>("OWzx::CadQuadViewSnapshot");
  timelineTimer_ = new QTimer(this);
  timelineTimer_->setInterval(550);
  connect(timelineTimer_, &QTimer::timeout, this,
          &CadParametricService::advanceTimelineStep);
  workRootDir_ = std::make_shared<QTemporaryDir>(
      QDir::temp().filePath(QStringLiteral("owzx_cad_XXXXXX")));
  setProjectService(project);
}

bool CadParametricService::invalidateCrossProjectState() {
  // 工程上下文切换（3MF 加载 / 清空 / 换 ProjectService 实例）：一切在途
  // 异步结果与暂存卡片都描述旧工程的盘与对象索引，写回去就是错绑。统一在
  // 这里失效（拒绝过期请求），并把 epoch 推给尚未抵达的完成回调自查。
  const QPointer<CadParametricService> self(this);
  const auto epoch = ++projectEpoch_;
  invalidatingProject_ = true;
  cancelAsyncUpdate();
  if (!self || epoch != projectEpoch_)
    return false;
  closeTimeline(false);
  if (!self || epoch != projectEpoch_)
    return false;
  clearStagedBuilds();
  if (!self || epoch != projectEpoch_)
    return false;
  invalidatingProject_ = false;
  return true;
}

void CadParametricService::setProjectService(ProjectService *project) {
  if (project_ == project)
    return;
  // An editor may still have a debounce pending for the old project.
  // Unpublish its records before exposing another project's object ids.
  const QPointer<CadParametricService> guard(this);
  const auto nextEpoch = projectEpoch() + 1;
  clearRecords();
  if (!guard || projectEpoch() != nextEpoch)
    return;
  disconnect(projectPlatesConn_);
  if (projectDestroyedConn_)
    disconnect(projectDestroyedConn_);
  if (project_)
    project_->setParametricCadPersistence({}, {});
  project_ = project;
  if (project_) {
    QPointer<CadParametricService> self(this);
    projectDestroyedConn_ = connect(project_, &QObject::destroyed, this,
                                    [this] {
                                      project_ = nullptr;
                                      clearRecords();
                                    });
    projectPlatesConn_ = connect(project_, &ProjectService::plateDataLoaded, this, [this, self]() {
      // A move can change the ordinal without changing the plate count.
      // Keep a key snapshot because notifying a listener can resolve a card.
      const auto ids = staged_.keys();
      for (const auto &id : ids) {
        auto it = staged_.find(id);
        if (it == staged_.end())
          continue;
        const int index = project_->plateIndexForPrintIndex(it->targetPrintIndex);
        if (it->targetPlateIndex != index) {
          it->targetPlateIndex = index;
          emit stagedTargetChanged(id, index);
          if (!self)
            return;
        }
      }
    });
    project_->setParametricCadPersistence(
        [self]() -> QByteArray {
          return self ? self->serializeRecordsToJson() : QByteArray{};
        },
        [self](const QByteArray &bytes) {
          if (self)
            self->restoreRecordsFromJson(bytes);
        });
  }
}

CadParametricService::~CadParametricService() {
  if (timelineTimer_)
    timelineTimer_->stop();
  if (projectDestroyedConn_)
    disconnect(projectDestroyedConn_);
  if (project_)
    project_->setParametricCadPersistence({}, {});
  // Do not publish busyChanged from a partially destroyed service.
  ++asyncGeneration_;
}

void CadParametricService::setPythonExecutable(const QString &pythonPath) {
  pythonExecutable_ = pythonPath.trimmed();
}

QString CadParametricService::resolvePythonExecutable() const {
  return CadSandbox::resolvePythonExecutable(pythonExecutable_);
}

void CadParametricService::setRunnerScriptPath(const QString &scriptPath) {
  runnerScriptPath_ = scriptPath.trimmed();
}

QString CadParametricService::resolveRunnerScriptPath() const {
  return CadSandbox::resolveRelativeCadAsset(
      runnerScriptPath_, "OWZX_CAD_RUNNER_SCRIPT",
      QStringLiteral("scripts/cad/run_build123d_sandbox.py"));
}

void CadParametricService::setNodeExecutable(const QString &nodePath) {
  nodeExecutable_ = nodePath.trimmed();
}

QString CadParametricService::resolveNodeExecutable() const {
  return CadSandbox::resolveNodeExecutable(nodeExecutable_);
}

void CadParametricService::setThreejsRunnerScriptPath(const QString &scriptPath) {
  threejsRunnerScriptPath_ = scriptPath.trimmed();
}

QString CadParametricService::resolveThreejsRunnerScriptPath() const {
  return CadSandbox::resolveRelativeCadAsset(
      threejsRunnerScriptPath_, "OWZX_THREEJS_RUNNER_SCRIPT",
      QStringLiteral("scripts/cad/run_threejs_sandbox.mjs"));
}

QString CadParametricService::resolveThreejsNodeModulesDir() const {
  return CadSandbox::resolveThreejsNodeModulesDir();
}

void CadParametricService::setTimeoutMs(int timeoutMs) {
  timeoutMs_ = std::max(50, timeoutMs);
}

void CadParametricService::setBedDimensions(double widthMm, double depthMm,
                                            double heightMm) {
  if (widthMm > 0.0)
    bedWidthMm_ = widthMm;
  if (depthMm > 0.0)
    bedDepthMm_ = depthMm;
  if (heightMm >= 0.0)
    bedHeightMm_ = heightMm;
}

bool CadParametricService::isEnvironmentAvailable(QString *reason,
                                                  bool probeImport) const {
  return CadSandbox::checkBuild123dEnvironment(resolveRunnerScriptPath(),
                                               resolvePythonExecutable(),
                                               probeImport, reason);
}

bool CadParametricService::isThreejsEnvironmentAvailable(QString *reason,
                                                         bool probeModules) const {
  return CadSandbox::checkThreejsEnvironment(resolveThreejsRunnerScriptPath(),
                                             resolveNodeExecutable(),
                                             resolveThreejsNodeModulesDir(),
                                             probeModules, reason);
}

void CadParametricService::evaluateBedFit(CadGeometryCheck &geo,
                                          double bedWidthMm,
                                          double bedDepthMm,
                                          double bedHeightMm) {
  CadSandbox::evaluateBedFit(geo, bedWidthMm, bedDepthMm, bedHeightMm);
}

QString CadParametricService::allocateRunDirectory() const {
  if (!workRootDir_ || !workRootDir_->isValid())
    return {};
  const quint64 seq = ++runSeq_;
  const QString dir = QDir(workRootDir_->path())
                          .filePath(QStringLiteral("run_%1").arg(seq));
  if (!QDir().mkpath(dir))
    return {};
  return dir;
}

CadBuildResult CadParametricService::executeScript(
    const QString &script, const QString &modelName,
    const QVariantMap &paramOverrides, double stlTolerance,
    double stlAngularTolerance, bool checkOnly,
    const QString &engine) const {
  double bedW = bedWidthMm_;
  double bedD = bedDepthMm_;
  if (project_) {
    if (project_->bedWidthMm() > 0)
      bedW = double(project_->bedWidthMm());
    if (project_->bedDepthMm() > 0)
      bedD = double(project_->bedDepthMm());
  }

  const QString normEngine = CadSandbox::normalizeCadEngine(engine);
  const bool isThreejs = (normEngine == QLatin1String("threejs"));
  const QString runtimeExe = isThreejs ? resolveNodeExecutable() : resolvePythonExecutable();
  const QString runner = isThreejs ? resolveThreejsRunnerScriptPath() : resolveRunnerScriptPath();
  const QString nodeModules = isThreejs ? resolveThreejsNodeModulesDir() : QString();

  return CadSandbox::runSandboxProcess(normEngine, runtimeExe, runner, nodeModules,
                                       allocateRunDirectory(), script, modelName,
                                       paramOverrides, stlTolerance, stlAngularTolerance,
                                       checkOnly, timeoutMs_, bedW, bedD, bedHeightMm_);
}

bool CadBuildResult::prepareEdit() {
  if (!ok)
    return false;
  if (editMesh)
    return true;
  try {
    Slic3r::Model model;
    if (!stlPath.isEmpty() && Slic3r::load_stl(stlPath.toStdString().c_str(), &model) &&
        !model.objects.empty() && !model.objects.front()->volumes.empty()) {
      editMesh = model.objects.front()->volumes.front()->mesh_ptr();
      editColorParts.clear();
      if (colorParts.size() > 1) {
        try {
          QList<CadColorEditPart> loadedParts;
          loadedParts.reserve(colorParts.size());
          bool allLoaded = true;
          for (const CadColorPart &part : colorParts) {
            if (part.stlPath.isEmpty() || !QFileInfo::exists(part.stlPath)) {
              allLoaded = false;
              break;
            }
            Slic3r::Model partModel;
            if (!Slic3r::load_stl(part.stlPath.toStdString().c_str(), &partModel) ||
                partModel.objects.empty() || partModel.objects.front()->volumes.empty()) {
              allLoaded = false;
              break;
            }
            const auto meshPtr = partModel.objects.front()->volumes.front()->mesh_ptr();
            if (!meshPtr || meshPtr->its.vertices.empty() || meshPtr->its.indices.empty()) {
              allLoaded = false;
              break;
            }
            CadColorEditPart ep;
            ep.name = part.name;
            ep.color = part.color;
            ep.mesh = meshPtr;
            loadedParts.append(std::move(ep));
          }
          if (allLoaded && loadedParts.size() == colorParts.size())
            editColorParts = std::move(loadedParts);
        } catch (const std::exception &) {
          editColorParts.clear();
        }
      }
      // Quad-view thumbnails are rendered lazily on demand in quadViewDataUris()
      // so interactive slider recomputes stay responsive without blocking on
      // 4x software rasterization + PNG encoding when the preview strip is closed.
      return true;
    }
  } catch (const std::exception &) {
    editMesh.reset();
    editColorParts.clear();
  }
  ok = false;
  errorType = QStringLiteral("geometry_error");
  error = QStringLiteral("Failed to read CAD STL mesh");
  return false;
}

void CadParametricService::executeScriptAsync(
    const QString &script, const QString &modelName,
    const QVariantMap &paramOverrides, double stlTolerance,
    double stlAngularTolerance, bool checkOnly, const QString &engine,
    std::function<void(const CadBuildResult &)> onDone, bool prepareEdit, CadStlFrame stlFrame) {
  // Resolve every sandbox input on the caller's (GUI) thread, capture by
  // value, and run the subprocess on the global pool.
  double bedW = bedWidthMm_;
  double bedD = bedDepthMm_;
  if (project_) {
    if (project_->bedWidthMm() > 0)
      bedW = double(project_->bedWidthMm());
    if (project_->bedDepthMm() > 0)
      bedD = double(project_->bedDepthMm());
  }
  const double bedH = bedHeightMm_;
  const int timeout = timeoutMs_;

  const QString normEngine = CadSandbox::normalizeCadEngine(engine);
  const bool isThreejs = (normEngine == QLatin1String("threejs"));
  const QString runtimeExe = isThreejs ? resolveNodeExecutable() : resolvePythonExecutable();
  const QString runner = isThreejs ? resolveThreejsRunnerScriptPath() : resolveRunnerScriptPath();
  const QString nodeModules = isThreejs ? resolveThreejsNodeModulesDir() : QString();
  const QString outDir = allocateRunDirectory();

  // QFutureWatcher owns the GUI-thread delivery. The worker never examines
  // a QObject that might concurrently be destroyed, and retains its scratch
  // directory until the sandbox subprocess exits.
  auto *watcher = new QFutureWatcher<CadBuildResult>(this);
  connect(watcher, &QFutureWatcher<CadBuildResult>::finished, this,
          [watcher, onDone = std::move(onDone)] {
            // Delivery itself may destroy the service.
            watcher->setParent(nullptr);
            watcher->deleteLater();
            if (onDone)
              onDone(watcher->result());
          });
  watcher->setFuture(QtConcurrent::run(
      [normEngine, runtimeExe, runner, nodeModules, outDir, script, modelName,
       paramOverrides, stlTolerance, stlAngularTolerance, checkOnly, timeout,
       bedW, bedD, bedH, prepareEdit, stlFrame, workRoot = workRootDir_] {
        Q_UNUSED(workRoot);
        auto result = CadSandbox::runSandboxProcess(
            normEngine, runtimeExe, runner, nodeModules, outDir, script, modelName,
            paramOverrides, stlTolerance, stlAngularTolerance, checkOnly, timeout,
            bedW, bedD, bedH, stlFrame);
        if (prepareEdit)
          result.prepareEdit();
        if (result.ok && !checkOnly && stlFrame == CadStlFrame::PrintBed &&
            !result.editViews.available &&
            (!result.colorParts.isEmpty() ||
             (!result.stlPath.isEmpty() && QFileInfo::exists(result.stlPath)))) {
          result.editViews = renderColoredCadViews(result.colorParts, result.stlPath, -1, 0, 512);
        }
        return result;
      }));
}

QString CadParametricService::registerRecord(const CadBuildResult &buildResult,
                                             const QString &script,
                                             quint64 stableId,
                                             int objectIndex) {
  closeTimeline(true);
  CadParametricRecord rec;
  rec.cadId = QUuid::createUuid().toString(QUuid::WithoutBraces).left(12);
  rec.engine = CadSandbox::normalizeCadEngine(buildResult.engine);
  rec.stableId = stableId;
  rec.lastObjectIndex = objectIndex;
  rec.name = buildResult.name;
  rec.script = script;
  rec.initialParams = buildResult.params;
  rec.params = buildResult.params;
  rec.paramSchema = buildResult.paramSchema;
  rec.buildSteps = buildResult.buildSteps;
  rec.colorParts = buildResult.colorParts;
  rec.stepPath = buildResult.stepPath;
  rec.stlPath = buildResult.stlPath;
  rec.geometry = buildResult.geometry;
  rec.revision = 1;

  rec.editSerial = ++editSerial_;
  if (buildResult.editViews.available) {
    rec.quadView = buildResult.editViews;
    rec.quadView.objectIndex = objectIndex;
    rec.quadView.stableId = stableId;
  }
  records_.insert(rec.cadId, rec);
  recordOrder_.append(rec.cadId);
  if (!lastError_.isEmpty()) {
    lastError_.clear();
    emit lastErrorChanged();
  }
  emit recordsChanged();
  if (rec.buildSteps.size() > 1) {
    startTimelineReplay(rec.cadId, true);
    emit timelineFocusRequested(objectIndex);
  }
  return rec.cadId;
}

void CadParametricService::setStagingHost(ICadStagingHost *host) {
  stagingHost_ = host;
}

QString CadParametricService::stageBuildResult(const CadBuildResult &buildRes,
                                               const QString &script,
                                               int targetPlateIndex) {
  StagedCadBuild staged;
  staged.stagedId = QUuid::createUuid().toString(QUuid::WithoutBraces).left(12);
  if (project_ && targetPlateIndex >= 0) {
    staged.targetPrintIndex = project_->platePrintIndex(targetPlateIndex);
    if (staged.targetPrintIndex >= 0)
      staged.targetPlateIndex = targetPlateIndex;
  }
  staged.createdAtMs = QDateTime::currentMSecsSinceEpoch();
  staged.build = buildRes;
  // The original script rides the staged card: placing it later registers a
  // fully parametric record (PARAMS sliders + cad_update_params keep working
  // exactly like the synchronous import path).
  staged.script = script;
  // Offscreen 4-view snapshot straight from the STL artifact: reuse the
  // worker-rendered views from executeScriptAsync() when available so the GUI
  // thread stays responsive, falling back to synchronous rendering only for
  // direct non-async callers.
  if (buildRes.editViews.available) {
    staged.quadView = buildRes.editViews;
  } else if (!buildRes.colorParts.isEmpty()
             || (!buildRes.stlPath.isEmpty() && QFileInfo::exists(buildRes.stlPath))) {
    staged.quadView = renderColoredCadViews(buildRes.colorParts, buildRes.stlPath, -1, 0, 512);
  }
  staged_.insert(staged.stagedId, staged);
  emit buildStaged(staged.stagedId, stagedBuildCard(staged.stagedId));
  return staged.stagedId;
}

std::optional<StagedCadBuild> CadParametricService::stagedBuild(
    const QString &stagedId) const {
  const auto it = staged_.constFind(stagedId);
  if (it == staged_.constEnd())
    return std::nullopt;
  return it.value();
}

QVariantMap StagedCadBuild::toCardMap() const {
  QVariantMap card;
  card.insert(QStringLiteral("stagedId"), stagedId);
  card.insert(QStringLiteral("name"), build.name);
  card.insert(QStringLiteral("engine"), build.engine);
  card.insert(QStringLiteral("watertight"), build.geometry.watertight);
  card.insert(QStringLiteral("fitsBed"), build.geometry.fitsBed);
  card.insert(QStringLiteral("triangleCount"), build.geometry.triangleCount);
  card.insert(QStringLiteral("volumeCm3"), build.geometry.volumeCm3);
  card.insert(QStringLiteral("buildStepCount"), build.buildSteps.size());
  card.insert(QStringLiteral("targetPlateIndex"), targetPlateIndex);
  QVariantMap size;
  size.insert(QStringLiteral("x"), build.geometry.sizeMm.x());
  size.insert(QStringLiteral("y"), build.geometry.sizeMm.y());
  size.insert(QStringLiteral("z"), build.geometry.sizeMm.z());
  card.insert(QStringLiteral("sizeMm"), size);
  if (!build.colorParts.isEmpty()) {
    QVariantList colors;
    colors.reserve(build.colorParts.size());
    for (const CadColorPart &p : build.colorParts) {
      QVariantMap entry;
      entry.insert(QStringLiteral("name"), p.name);
      entry.insert(QStringLiteral("color"), p.color);
      colors.append(entry);
    }
    card.insert(QStringLiteral("colorParts"), colors);
  }
  if (quadView.available && !quadView.views.isEmpty() &&
      !quadView.views.first().base64Png.isEmpty()) {
    card.insert(QStringLiteral("thumbnail"),
                QStringLiteral("data:image/png;base64,") +
                    quadView.views.first().base64Png);
  }
  return card;
}

QVariantMap CadParametricService::stagedBuildCard(const QString &stagedId) const {
  const auto it = staged_.constFind(stagedId);
  return it != staged_.constEnd() ? it.value().toCardMap() : QVariantMap();
}

bool CadParametricService::placeStagedBuild(const QString &stagedId,
                                            bool onNewPlate) {
  const auto it = staged_.constFind(stagedId);
  if (it == staged_.constEnd()) {
    lastError_ = QStringLiteral("Unknown staged CAD build id: %1").arg(stagedId);
    emit lastErrorChanged();
    return false;
  }
  if (!stagingHost_) {
    lastError_ = QStringLiteral(
        "No CAD staging host available (headless degraded); staged build kept "
        "for retry");
    emit lastErrorChanged();
    return false;
  }

  const StagedCadBuild staged = it.value();
  // 拒绝失效请求：暂存的 STL 产物是会话内临时文件；缺失时该卡片永远无法
  // 放置，直接丢弃而不是留下一个必然失败的入口。
  if (staged.build.stlPath.isEmpty() || !QFileInfo::exists(staged.build.stlPath)) {
    staged_.remove(stagedId);
    lastError_ =
        QStringLiteral("Staged CAD build artifacts are gone (temp files "
                       "cleaned); the card was discarded");
    emit lastErrorChanged();
    emit stagedBuildResolved(stagedId, QStringLiteral("expired"));
    return false;
  }
  const int target = project_ ? project_->plateIndexForPrintIndex(staged.targetPrintIndex) : -1;
  if (!onNewPlate && target < 0) {
    lastError_ = QStringLiteral("Original CAD target plate no longer exists");
    emit lastErrorChanged();
    return false;
  }
  const int newIdx = stagingHost_->placeCadModelOnPlate(
      staged.build.stlPath, staged.build.name, target,
      onNewPlate, staged.build.colorParts);
  if (newIdx < 0) {
    lastError_ = project_ ? project_->lastError()
                          : QStringLiteral("Staged CAD placement failed");
    if (lastError_.isEmpty())
      lastError_ = QStringLiteral("Staged CAD placement failed");
    emit lastErrorChanged();
    return false;  // staged entry kept so the card can retry placement
  }

  // Register the parametric record (renderStlQuadViews cache + recordsChanged)
  // and auto-start the step-by-step timeline replay -- registerRecord does
  // both, exactly matching the synchronous import path. The ORIGINAL script
  // rides the staged entry, so the placed object stays fully parametric.
  const quint64 stableId = project_ ? project_->undoObjectId(newIdx) : 0;
  const bool placedOnOriginal = !onNewPlate && project_ &&
      project_->platePrintIndex(project_->plateIndexForObject(newIdx)) == staged.targetPrintIndex;
  CadBuildResult placedBuild = staged.build;
  if (!placedBuild.editViews.available && staged.quadView.available)
    placedBuild.editViews = staged.quadView;
  registerRecord(placedBuild, staged.script, stableId, newIdx);

  staged_.remove(stagedId);
  emit stagedBuildResolved(stagedId, placedOnOriginal ? QStringLiteral("placed_current")
                                                     : QStringLiteral("placed_new"));
  return true;
}

bool CadParametricService::dismissStagedBuild(const QString &stagedId) {
  if (!staged_.contains(stagedId))
    return false;
  staged_.remove(stagedId);
  emit stagedBuildResolved(stagedId, QStringLiteral("dismissed"));
  return true;
}

void CadParametricService::clearStagedBuilds() {
  if (staged_.isEmpty())
    return;
  const QPointer<CadParametricService> self(this);
  const auto ids = staged_.keys();
  staged_.clear();
  for (const auto &id : ids) {
    emit stagedBuildResolved(id, QStringLiteral("expired"));
    if (!self)
      return;
  }
}

bool CadParametricService::updateRecordFromBuild(
    const QString &cadId, const CadBuildResult &buildResult, quint64 stableId,
    int objectIndex) {
  auto it = records_.find(cadId);
  if (it == records_.end() || (it->stableId && stableId && it->stableId != stableId))
    return false;
  CadParametricRecord &rec = it.value();
  if (stableId != 0)
    rec.stableId = stableId;
  if (objectIndex >= 0)
    rec.lastObjectIndex = objectIndex;
  rec.params = buildResult.params;
  rec.paramSchema = buildResult.paramSchema;
  rec.buildSteps = buildResult.buildSteps;
  rec.colorParts = buildResult.colorParts;
  rec.stepPath = buildResult.stepPath;
  rec.stlPath = buildResult.stlPath;
  rec.geometry = buildResult.geometry;
  if (rec.revision < std::numeric_limits<int>::max())
    ++rec.revision;
  rec.editSerial = ++editSerial_;
  rec.quadView = buildResult.editViews;
  rec.quadView.objectIndex = rec.lastObjectIndex;
  rec.quadView.stableId = rec.stableId;
  // A notification can itself replace the document. The edit has already
  // been committed, so the caller must never roll it back on the new one.
  const auto current = editGuard(rec);
  closeTimeline(false);
  if (!current())
    return true;
  if (!lastError_.isEmpty()) {
    lastError_.clear();
    emit lastErrorChanged();
    if (!current())
      return true;
  }
  emit recordUpdated(cadId);
  if (current())
    emit recordsChanged();
  return true;
}

bool CadParametricService::restoreRecordSnapshot(
    const QString &cadId, const CadParametricRecord &snapshot) {
  const auto it = records_.find(cadId);
  if (it == records_.end() || snapshot.cadId != cadId || it->stableId != snapshot.stableId)
    return false;

  *it = snapshot;
  it->editSerial = ++editSerial_;
  if (project_) {
    it->lastObjectIndex = resolveObjectIndex(*it);
    it->quadView.objectIndex = it->lastObjectIndex;
  }
  const auto current = editGuard(*it);
  if (busyCadId_ == cadId)
    cancelAsyncUpdate();
  if (!current())
    return false;
  closeTimeline(false);
  if (!current())
    return false;
  emit recordUpdated(cadId);
  if (current())
    emit recordsChanged();
  return current();
}

int CadParametricService::resolveObjectIndex(
    const CadParametricRecord &record) const {
  if (!project_)
    return -1;
  // undoObjectId（而非裸 objectStableId）才是撤销深恢复后仍指向同一逻辑
  // 对象的身份：restoreFullObjectSnapshot 会给恢复出的对象分配新裸 id，并
  // 在 restoredObjectOrigins_ 里保留原 id 映射。
  if (record.stableId != 0) {
    const int n = project_->modelCount();
    for (int i = 0; i < n; ++i) {
      if (project_->undoObjectId(i) == record.stableId)
        return i;
    }
    // 登记过的对象已删除（或被同名对象替换）：绝不允许按名字重绑——那会
    // 把参数化重建写到无关对象上。宁缺毋滥，返回 -1。
    return -1;
  }
  // 没有 stableId 的记录（旧版持久化 / 外来文件）才允许名字兜底：
  // 索引+名字，再退到唯一名字匹配（重名一律拒绝，避免错绑）。
  const QStringList names = project_->objectNames();
  if (record.lastObjectIndex >= 0 && record.lastObjectIndex < names.size() &&
      names.at(record.lastObjectIndex) == record.name) {
    return record.lastObjectIndex;
  }
  int matched = -1;
  int matchCount = 0;
  for (int i = 0; i < names.size(); ++i) {
    if (names.at(i) == record.name) {
      matched = i;
      ++matchCount;
    }
  }
  return matchCount == 1 ? matched : -1;
}

std::optional<CadParametricRecord> CadParametricService::recordByCadId(
    const QString &cadId) const {
  auto it = records_.constFind(cadId);
  if (it == records_.constEnd())
    return std::nullopt;
  return it.value();
}

std::optional<CadParametricRecord> CadParametricService::recordForObject(
    int objectIndex) const {
  if (!project_ || objectIndex < 0 || objectIndex >= project_->modelCount())
    return std::nullopt;
  const quint64 sid = project_->undoObjectId(objectIndex);
  if (sid != 0) {
    for (const QString &id : recordOrder_) {
      const CadParametricRecord &rec = records_.value(id);
      if (rec.stableId == sid)
        return rec;
    }
  }
  const QString objName = project_->objectNames().value(objectIndex);
  if (!objName.isEmpty()) {
    for (auto it = recordOrder_.crbegin(); it != recordOrder_.crend(); ++it) {
      const CadParametricRecord &rec = records_.value(*it);
      if (rec.name == objName && resolveObjectIndex(rec) == objectIndex)
        return rec;
    }
  }
  return std::nullopt;
}

QList<CadParametricRecord> CadParametricService::allRecords() const {
  QList<CadParametricRecord> out;
  out.reserve(recordOrder_.size());
  for (const QString &id : recordOrder_) {
    if (records_.contains(id))
      out.append(records_.value(id));
  }
  return out;
}

void CadParametricService::clearRecords() {
  // 换工程 / 清空记录：先失效跨工程状态（epoch、在途异步、暂存卡片），
  // 再清记录本身。即使记录本来为空也必须执行——在途异步完成回调不看
  // records_，只认 epoch 与 asyncGeneration。
  const bool hadStaged = !staged_.isEmpty();
  if (!invalidateCrossProjectState())
    return;
  if (records_.isEmpty()) {
    if (hadStaged)
      emit recordsChanged();  // 暂存卡片被清也要让面板知道
    return;
  }
  records_.clear();
  recordOrder_.clear();
  if (!lastError_.isEmpty()) {
    const QPointer<CadParametricService> self(this);
    lastError_.clear();
    emit lastErrorChanged();
    if (!self)
      return;
  }
  emit recordsChanged();
}

QVariantMap CadParametricService::parametricInfoForObject(int objectIndex) const {
  const auto rec = recordForObject(objectIndex);
  if (!rec.has_value())
    return {};
  return buildRecordInfo(*this, *rec, objectIndex);
}

QVariantList CadParametricService::parametricSchemaForObject(int objectIndex) const {
  const auto rec = recordForObject(objectIndex);
  if (!rec.has_value())
    return {};
  QVariantList out;
  for (const CadParamDescriptor &p : rec->paramSchema)
    out.append(p.toVariantMap());
  return out;
}

QVariantMap CadParametricService::activeRecordInfo(int selectedObjectIndex) const {
  if (selectedObjectIndex >= 0) {
    if (const auto rec = recordForObject(selectedObjectIndex))
      return buildRecordInfo(*this, *rec, selectedObjectIndex);
  }
  for (auto it = recordOrder_.crbegin(); it != recordOrder_.crend(); ++it) {
    const auto recIt = records_.constFind(*it);
    if (recIt == records_.constEnd())
      continue;
    const CadParametricRecord &rec = recIt.value();
    const int idx = resolveObjectIndex(rec);
    if (project_ && idx < 0)
      continue;
    return buildRecordInfo(*this, rec, idx);
  }
  return {};
}

void CadParametricService::cacheQuadViewSnapshot(
    const QString &cadId, const CadQuadViewSnapshot &snapshot) {
  if (cadId.isEmpty() || !snapshot.available)
    return;
  auto it = records_.find(cadId);
  if (it == records_.end())
    return;
  it->quadView = snapshot;
  emit recordUpdated(cadId);
}

std::optional<CadQuadViewSnapshot> CadParametricService::cachedQuadViewSnapshot(
    const QString &cadId) const {
  const auto it = records_.constFind(cadId);
  if (it == records_.cend() || !it->quadView.available)
    return std::nullopt;
  return it->quadView;
}

QVariantList CadParametricService::quadViewDataUris(const QString &cadId) const {
  QVariantList out;
  const auto it = records_.constFind(cadId);
  if (it == records_.cend())
    return out;
  if (!it->quadView.available) {
    CadQuadViewSnapshot rendered;
    if (!it->colorParts.isEmpty()) {
      rendered = renderColoredCadViews(it->colorParts, it->stlPath,
                                       it->lastObjectIndex, it->stableId, 512);
    } else if (!it->stlPath.isEmpty() && QFileInfo::exists(it->stlPath)) {
      rendered = renderStlQuadViews(it->stlPath, it->lastObjectIndex, it->stableId, 320);
    }
    if (rendered.available)
      it->quadView = std::move(rendered);
  }
  if (!it->quadView.available)
    return out;
  for (const CadRenderedView &v : it->quadView.views) {
    QVariantMap item;
    item.insert(QStringLiteral("view"), v.viewName);
    item.insert(QStringLiteral("label"), v.label);
    item.insert(QStringLiteral("width"), v.width);
    item.insert(QStringLiteral("height"), v.height);
    item.insert(QStringLiteral("dataUri"),
                QStringLiteral("data:image/png;base64,") + v.base64Png);
    out.append(item);
  }
  return out;
}

QVariantMap CadParametricService::environmentStatus(bool probeImport) const {
  QVariantMap out;
  const QString py = resolvePythonExecutable();
  const QString runner = resolveRunnerScriptPath();
  QString reason;
  const bool ok = isEnvironmentAvailable(&reason, probeImport);
  const QString version =
      (ok && probeImport) ? CadSandbox::probeBuild123dVersion(py) : QString();
  out.insert(QStringLiteral("available"), ok);
  out.insert(QStringLiteral("pythonPath"), py);
  out.insert(QStringLiteral("runnerPath"), runner);
  out.insert(QStringLiteral("build123dVersion"), version);
  out.insert(QStringLiteral("reason"), reason);
  out.insert(QStringLiteral("installCommand"),
             QStringLiteral("uv venv ~/.cache/owzx-cad-venv --python 3.12 && uv pip install --python ~/.cache/owzx-cad-venv/bin/python build123d"));

  QString threejsReason;
  const bool threejsOk = isThreejsEnvironmentAvailable(&threejsReason, probeImport);
  out.insert(QStringLiteral("threejsAvailable"), threejsOk);
  out.insert(QStringLiteral("nodePath"), resolveNodeExecutable());
  out.insert(QStringLiteral("threejsRunnerPath"), resolveThreejsRunnerScriptPath());
  out.insert(QStringLiteral("threejsNodeModulesDir"), resolveThreejsNodeModulesDir());
  out.insert(QStringLiteral("threejsReason"), threejsReason);
  return out;
}

bool CadParametricService::exportStepToPath(const QString &cadId,
                                            const QString &destPath) const {
  const auto rec = recordByCadId(cadId);
  if (!rec.has_value() || rec->stepPath.isEmpty() || !QFileInfo::exists(rec->stepPath))
    return false;
  QString target = destPath.trimmed();
  if (target.startsWith(QStringLiteral("file://")))
    target = QUrl(target).toLocalFile();
  if (target.isEmpty())
    return false;
  if (!target.endsWith(QStringLiteral(".step"), Qt::CaseInsensitive) &&
      !target.endsWith(QStringLiteral(".stp"), Qt::CaseInsensitive)) {
    target += QStringLiteral(".step");
  }
  if (QFileInfo::exists(target))
    QFile::remove(target);
  return QFile::copy(rec->stepPath, target);
}

void CadParametricService::resetParamsToInitial(const QString &cadId) {
  const auto rec = recordByCadId(cadId);
  if (!rec.has_value() || rec->initialParams.isEmpty())
    return;
  requestAsyncParamUpdate(cadId, rec->initialParams);
}

QByteArray CadParametricService::serializeRecordsToJson() const {
  QList<CadParametricRecord> ordered;
  ordered.reserve(recordOrder_.size());
  const QStringList names = project_ ? project_->objectNames() : QStringList{};
  for (const QString &id : recordOrder_) {
    const auto it = records_.constFind(id);
    if (it == records_.constEnd())
      continue;
    auto rec = it.value();
    rec.lastObjectIndex = resolveObjectIndex(rec);
    if (project_ && rec.lastObjectIndex < 0)
      continue;
    if (rec.lastObjectIndex >= 0 && rec.lastObjectIndex < names.size())
      rec.name = names.at(rec.lastObjectIndex);
    ordered.append(rec);
  }
  return CadProjectPersistence::serializeRecordsJson(
      ordered,
      [](const CadParametricRecord &rec) { return rec.lastObjectIndex; });
}

int CadParametricService::restoreRecordsFromJson(const QByteArray &jsonBytes) {
  const QPointer<CadParametricService> self(this);
  const auto nextEpoch = projectEpoch() + 1;
  clearRecords();  // 顺带失效跨工程状态（epoch / 在途异步 / 暂存卡片）
  if (!self || projectEpoch() != nextEpoch)
    return 0;
  QList<CadParametricRecord> parsed;
  if (!CadProjectPersistence::parseRecordsJson(jsonBytes, &parsed))
    return 0;
  int restored = 0;
  const auto names = project_ ? project_->objectNames() : QStringList{};
  for (CadParametricRecord &rec : parsed) {
    if (records_.contains(rec.cadId))
      continue;
    if (project_) {
      const int index = CadArchiveBindings::objectIndex(names, rec.lastObjectIndex, rec.name);
      if (index < 0)
        continue;
      rec.lastObjectIndex = index;
      rec.stableId = project_->undoObjectId(index);
      if (!rec.stableId)
        continue;
    }
    rec.editSerial = ++editSerial_;
    records_.insert(rec.cadId, rec);
    recordOrder_.append(rec.cadId);
    ++restored;
  }
  if (restored > 0)
    emit recordsChanged();
  if (self && projectEpoch() == nextEpoch && restored < parsed.size())
    emit restoreIncomplete(int(parsed.size()) - restored);
  return restored;
}

QVariantMap CadParametricService::effectiveMergedParams(
    const QVariantMap &baseParams, const QVariantMap &overrides,
    QString *errorOut) {
  QVariantMap merged = baseParams;
  for (auto it = overrides.cbegin(); it != overrides.cend(); ++it) {
    if (!baseParams.contains(it.key())) {
      if (errorOut) {
        *errorOut = QStringLiteral("Unknown parameter '%1'").arg(it.key());
      }
      return {};
    }
    merged.insert(it.key(), it.value());
  }
  return merged;
}

std::function<bool()> CadParametricService::editGuard(const CadParametricRecord &record) const {
  const int index = resolveObjectIndex(record);
  const auto raw = index >= 0 ? project_->objectStableId(index) : 0;
  const auto volume = index >= 0 ? project_->volumeStableId(index, 0) : 0;
  const auto mesh = index >= 0 ? project_->volumeMeshTriangleMesh(index, 0) : nullptr;
  return [self = QPointer<const CadParametricService>(this), id = record.cadId,
          serial = record.editSerial, raw, volume, mesh = std::weak_ptr(mesh)] {
    if (!self || self->invalidatingProject_)
      return false;
    const auto current = self->records_.constFind(id);
    if (current == self->records_.cend() || current->editSerial != serial)
      return false;
    if (!self->project_)
      return true; // Standalone sandbox clients have no scene to update.
    const int live = self->resolveObjectIndex(*current);
    return live >= 0 && raw && self->project_->objectStableId(live) == raw
        && self->project_->volumeStableId(live, 0) == volume
        && !mesh.expired() && self->project_->volumeMeshTriangleMesh(live, 0) == mesh.lock();
  };
}

void CadParametricService::requestAsyncParamUpdate(
    const QString &cadId, const QVariantMap &newParams) {
  if (invalidatingProject_)
    return;
  const QPointer<CadParametricService> self(this);
  const auto previous = asyncGeneration_.load();
  const auto id = cadId;
  const auto params = newParams;
  const auto rec = recordByCadId(id);
  if (!rec) {
    emit asyncBuildFailed(id, QStringLiteral("Unknown parametric CAD id: %1").arg(id));
    return;
  }

  const auto target = editGuard(*rec);
  if (!target()) {
    emit asyncBuildFailed(id, QStringLiteral("Parametric object is no longer present"));
    return;
  }
  closeTimeline(true);
  if (!self || previous != asyncGeneration_.load() || !target())
    return;

  QString mergeErr;
  const QVariantMap merged = effectiveMergedParams(rec->params, params, &mergeErr);
  if (!mergeErr.isEmpty()) {
    emit asyncBuildFailed(id, mergeErr);
    return;
  }

  // Every direct signal may synchronously cancel, replace the update, switch
  // projects, or destroy the service. Recheck the same generation afterwards.
  const auto current = [self, gen = ++asyncGeneration_] {
    return self && gen == self->asyncGeneration_.load();
  };
  busyCadId_ = id;
  if (!busy_) {
    busy_ = true;
    emit busyChanged();
    if (!current())
      return;
  }

  if (!target()) {
    cancelAsyncUpdate();
    return;
  }
  executeScriptAsync(rec->script, rec->name, merged, 0.005, 0.1, false, rec->engine,
      [this, current, target, id](const CadBuildResult &build) {
        if (!current())
          return;
        const auto valid = [current, target] { return current() && target(); };
        busyCadId_.clear();
        busy_ = false;
        emit busyChanged();
        if (!valid())
          return;

        if (!build.ok || !lastError_.isEmpty()) {
          lastError_ = build.ok ? QString() : build.error;
          emit lastErrorChanged();
          if (!valid())
            return;
        }
        if (!build.ok) {
          emit asyncBuildFailed(id, build.error);
          return;
        }
        auto result = build;
        result.cadId = id;
        result.canCommit = valid;
        emit asyncBuildCompleted(id, result);
      }, project_ != nullptr);
}

void CadParametricService::cancelAsyncUpdate() {
  ++asyncGeneration_;
  const QString cancelledId = busyCadId_;
  busyCadId_.clear();
  if (busy_) {
    busy_ = false;
    emit busyChanged();
    if (!cancelledId.isEmpty())
      emit asyncBuildCancelled(cancelledId);
  }
}

int CadParametricService::activeTimelineStepCount() const {
  if (activeTimelineCadId_.isEmpty())
    return 0;
  const auto it = records_.constFind(activeTimelineCadId_);
  return it != records_.constEnd() ? it.value().buildSteps.size() : 0;
}

QVariantList CadParametricService::activeTimelineSteps() const {
  QVariantList out;
  if (activeTimelineCadId_.isEmpty())
    return out;
  const auto it = records_.constFind(activeTimelineCadId_);
  if (it == records_.constEnd())
    return out;
  out.reserve(it.value().buildSteps.size());
  for (const CadBuildStep &step : it.value().buildSteps)
    out.append(step.toVariantMap());
  return out;
}

QString CadParametricService::activeTimelineTitle() const {
  if (activeTimelineCadId_.isEmpty() || activeTimelineStep_ < 0)
    return {};
  const auto it = records_.constFind(activeTimelineCadId_);
  if (it == records_.constEnd() ||
      activeTimelineStep_ >= it.value().buildSteps.size()) {
    return {};
  }
  return it.value().buildSteps.at(activeTimelineStep_).title;
}

void CadParametricService::startTimelineReplay(const QString &cadId,
                                               bool autoPlay) {
  if (timelineTimer_)
    timelineTimer_->stop();

  const auto rec = recordByCadId(cadId);
  if (!rec.has_value() || rec->buildSteps.isEmpty()) {
    closeTimeline(false);
    return;
  }

  activeTimelineCadId_ = cadId;
  activeTimelineStep_ = 0;
  timelineVisible_ = true;
  timelinePlaying_ = autoPlay && rec->buildSteps.size() > 1;
  if (timelinePlaying_ && timelineTimer_)
    timelineTimer_->start(550);
  emit timelineChanged();
}

void CadParametricService::selectTimelineStep(int stepIndex) {
  if (!timelineVisible_ || activeTimelineCadId_.isEmpty())
    return;
  const auto rec = recordByCadId(activeTimelineCadId_);
  if (!rec.has_value() || stepIndex < 0 ||
      stepIndex >= rec->buildSteps.size()) {
    return;
  }

  if (timelineTimer_)
    timelineTimer_->stop();
  timelinePlaying_ = false;
  activeTimelineStep_ = stepIndex;
  emit timelineChanged();
}

void CadParametricService::toggleTimelinePlay() {
  if (!timelineVisible_ || activeTimelineCadId_.isEmpty())
    return;
  const auto rec = recordByCadId(activeTimelineCadId_);
  if (!rec.has_value() || rec->buildSteps.size() <= 1)
    return;

  if (timelinePlaying_) {
    if (timelineTimer_)
      timelineTimer_->stop();
    timelinePlaying_ = false;
    emit timelineChanged();
    return;
  }

  if (activeTimelineStep_ >= rec->buildSteps.size() - 1) {
    startTimelineReplay(activeTimelineCadId_, true);
    return;
  }

  timelinePlaying_ = true;
  if (timelineTimer_)
    timelineTimer_->start(550);
  emit timelineChanged();
}

void CadParametricService::closeTimeline(bool restoreFinal) {
  if (timelineTimer_)
    timelineTimer_->stop();

  const bool hadState =
      timelineVisible_ || !activeTimelineCadId_.isEmpty() ||
      activeTimelineStep_ != -1 || timelinePlaying_;
  // Previews only replace render chunks. Closing never reloads an STL or
  // changes the document, even when a scratch file has already gone away.
  Q_UNUSED(restoreFinal);
  activeTimelineCadId_.clear();
  activeTimelineStep_ = -1;
  timelinePlaying_ = false;
  timelineVisible_ = false;

  if (hadState)
    emit timelineChanged();
}

void CadParametricService::ensureFinalGeometryActive() {
  if (timelineVisible_ || activeTimelineStep_ >= 0)
    closeTimeline(true);
}

void CadParametricService::advanceTimelineStep() {
  if (!timelineVisible_ || activeTimelineCadId_.isEmpty()) {
    closeTimeline(false);
    return;
  }
  const auto rec = recordByCadId(activeTimelineCadId_);
  if (!rec.has_value() || rec->buildSteps.isEmpty()) {
    closeTimeline(false);
    return;
  }

  const int nextStep = activeTimelineStep_ + 1;
  if (nextStep >= rec->buildSteps.size()) {
    if (timelineTimer_)
      timelineTimer_->stop();
    if (timelinePlaying_) {
      timelinePlaying_ = false;
      emit timelineChanged();
    }
    return;
  }

  activeTimelineStep_ = nextStep;
  if (nextStep >= rec->buildSteps.size() - 1) {
    if (timelineTimer_)
      timelineTimer_->stop();
    timelinePlaying_ = false;
  }
  emit timelineChanged();
}

}  // namespace OWzx
