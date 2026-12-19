#include "core/services/CadParametricService.h"

#include "core/services/CadProjectPersistence.h"
#include "core/services/CadQuadViewRenderer.h"
#include "core/services/CadSandboxRunner.h"

#include "core/services/ProjectService.h"

#include <QUrl>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QUuid>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>

namespace OWzx {

namespace {

/// Shared QML-info map builder for parametricInfoForObject /
/// activeRecordInfo (deduplicates the hasStep + quadViews decoration).
QVariantMap buildRecordInfo(const CadParametricService &service,
                            const CadParametricRecord &rec,
                            int resolvedObjectIndex) {
  QVariantMap map = rec.toVariantMap(resolvedObjectIndex);
  map.insert(QStringLiteral("hasStep"),
             !rec.stepPath.isEmpty() && QFileInfo::exists(rec.stepPath));
  map.insert(QStringLiteral("quadViews"), service.quadViewDataUris(rec.cadId));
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
  workRootDir_ = std::make_unique<QTemporaryDir>(
      QDir::temp().filePath(QStringLiteral("owzx_cad_XXXXXX")));
  setProjectService(project);
}

void CadParametricService::invalidateCrossProjectState() {
  // 工程上下文切换（3MF 加载 / 清空 / 换 ProjectService 实例）：一切在途
  // 异步结果与暂存卡片都描述旧工程的盘与对象索引，写回去就是错绑。统一在
  // 这里失效（拒绝过期请求），并把 epoch 推给尚未抵达的完成回调自查。
  ++projectEpoch_;
  cancelAsyncUpdate();
  closeTimeline(false);
  staged_.clear();
}

void CadParametricService::setProjectService(ProjectService *project) {
  if (project_ == project)
    return;
  invalidateCrossProjectState();
  if (projectDestroyedConn_)
    disconnect(projectDestroyedConn_);
  if (project_)
    project_->setParametricCadPersistence({}, {});
  project_ = project;
  if (project_) {
    QPointer<CadParametricService> self(this);
    projectDestroyedConn_ = connect(project_, &QObject::destroyed, this,
                                    [this]() { project_ = nullptr; });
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
  cancelAsyncUpdate();
  workRootDir_.reset();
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

void CadParametricService::executeScriptAsync(
    const QString &script, const QString &modelName,
    const QVariantMap &paramOverrides, double stlTolerance,
    double stlAngularTolerance, bool checkOnly, const QString &engine,
    std::function<void(const CadBuildResult &)> onDone) {
  // Resolve every sandbox input on the caller's (GUI) thread, capture by
  // value, and run the subprocess on the global pool. QMetaObject::invokeMethod
  // hops the outcome back onto this service's thread; the QPointer guard
  // drops the result cleanly when the service died while the sandbox ran.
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

  QPointer<CadParametricService> self(this);
  (void)QtConcurrent::run([self, normEngine, runtimeExe, runner, nodeModules,
                           outDir, script, modelName, paramOverrides,
                           stlTolerance, stlAngularTolerance, checkOnly,
                           timeout, bedW, bedD, bedH, onDone]() {
    const CadBuildResult result = CadSandbox::runSandboxProcess(
        normEngine, runtimeExe, runner, nodeModules, outDir, script, modelName,
        paramOverrides, stlTolerance, stlAngularTolerance, checkOnly, timeout,
        bedW, bedD, bedH);
    if (!self)
      return;
    QMetaObject::invokeMethod(
        self.data(),
        [self, onDone, result]() {
          if (!self)
            return;
          if (onDone)
            onDone(result);
        },
        Qt::QueuedConnection);
  });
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
  rec.stepPath = buildResult.stepPath;
  rec.stlPath = buildResult.stlPath;
  rec.geometry = buildResult.geometry;
  rec.revision = 1;

  records_.insert(rec.cadId, rec);
  recordOrder_.append(rec.cadId);
  if (!rec.stlPath.isEmpty() && QFileInfo::exists(rec.stlPath)) {
    const CadQuadViewSnapshot snap =
        renderStlQuadViews(rec.stlPath, objectIndex, stableId, 320);
    if (snap.available)
      quadViewCache_.insert(rec.cadId, snap);
  }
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
  staged.targetPlateIndex = targetPlateIndex;
  if (project_ && targetPlateIndex >= 0)
    staged.targetPrintIndex = project_->platePrintIndex(targetPlateIndex);
  staged.createdAtMs = QDateTime::currentMSecsSinceEpoch();
  staged.build = buildRes;
  // The original script rides the staged card: placing it later registers a
  // fully parametric record (PARAMS sliders + cad_update_params keep working
  // exactly like the synchronous import path).
  staged.script = script;
  // Offscreen 4-view snapshot straight from the STL artifact: the AI's
  // multimodal VLM self-check keeps working even though the model is NOT
  // imported onto any plate yet, and the confirmation card gets its
  // isometric thumbnail from the same snapshot.
  if (!buildRes.stlPath.isEmpty() && QFileInfo::exists(buildRes.stlPath))
    staged.quadView = renderStlQuadViews(buildRes.stlPath, -1, 0, 320);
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
    emit stagedBuildResolved(stagedId, QStringLiteral("dismissed"));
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
      onNewPlate);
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
  registerRecord(staged.build, staged.script, stableId, newIdx);

  staged_.remove(stagedId);
  emit stagedBuildResolved(stagedId,
                           onNewPlate ? QStringLiteral("placed_new")
                                      : QStringLiteral("placed_current"));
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
  staged_.clear();
  emit recordsChanged();
}

bool CadParametricService::updateRecordFromBuild(
    const QString &cadId, const CadBuildResult &buildResult, quint64 stableId,
    int objectIndex) {
  closeTimeline(false);
  auto it = records_.find(cadId);
  if (it == records_.end())
    return false;
  CadParametricRecord &rec = it.value();
  if (stableId != 0)
    rec.stableId = stableId;
  if (objectIndex >= 0)
    rec.lastObjectIndex = objectIndex;
  rec.params = buildResult.params;
  rec.paramSchema = buildResult.paramSchema;
  if (!buildResult.buildSteps.isEmpty())
    rec.buildSteps = buildResult.buildSteps;
  rec.stepPath = buildResult.stepPath;
  rec.stlPath = buildResult.stlPath;
  rec.geometry = buildResult.geometry;
  rec.revision += 1;
  if (!rec.stlPath.isEmpty() && QFileInfo::exists(rec.stlPath)) {
    const CadQuadViewSnapshot snap =
        renderStlQuadViews(rec.stlPath, rec.lastObjectIndex, rec.stableId, 320);
    if (snap.available)
      quadViewCache_.insert(cadId, snap);
  }
  if (!lastError_.isEmpty()) {
    lastError_.clear();
    emit lastErrorChanged();
  }
  emit recordUpdated(cadId);
  emit recordsChanged();
  return true;
}

bool CadParametricService::restoreRecordSnapshot(
    const QString &cadId, const CadParametricRecord &snapshot) {
  if (cadId.isEmpty())
    return false;
  closeTimeline(false);
  if (!records_.contains(cadId))
    recordOrder_.append(cadId);
  records_.insert(cadId, snapshot);
  emit recordUpdated(cadId);
  emit recordsChanged();
  return true;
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
  invalidateCrossProjectState();
  if (records_.isEmpty() && quadViewCache_.isEmpty()) {
    if (hadStaged)
      emit recordsChanged();  // 暂存卡片被清也要让面板知道
    return;
  }
  records_.clear();
  recordOrder_.clear();
  quadViewCache_.clear();
  if (!lastError_.isEmpty()) {
    lastError_.clear();
    emit lastErrorChanged();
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
  quadViewCache_.insert(cadId, snapshot);
  emit recordUpdated(cadId);
}

std::optional<CadQuadViewSnapshot> CadParametricService::cachedQuadViewSnapshot(
    const QString &cadId) const {
  const auto it = quadViewCache_.constFind(cadId);
  if (it == quadViewCache_.constEnd())
    return std::nullopt;
  return it.value();
}

QVariantList CadParametricService::quadViewDataUris(const QString &cadId) const {
  QVariantList out;
  const auto it = quadViewCache_.constFind(cadId);
  if (it == quadViewCache_.constEnd() || !it.value().available)
    return out;
  for (const CadRenderedView &v : it.value().views) {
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
  clearRecords();  // 顺带失效跨工程状态（epoch / 在途异步 / 暂存卡片）
  QList<CadParametricRecord> parsed;
  if (!CadProjectPersistence::parseRecordsJson(jsonBytes, &parsed))
    return 0;
  int restored = 0;
  for (CadParametricRecord &rec : parsed) {
    if (project_) {
      // 3MF 保存/加载保持 model.objects 顺序（写入按对象表顺序产出
      // <object> 元素，读取按文档顺序 add_object），而保存侧的 objectIndex
      // 是按 stableId 精确解析的——因此同工程重开时保存的索引就是权威绑
      // 定，即使对象被改名或与他人重名也能各归各位（双同名不同网格不串）。
      // 名字匹配只兜底索引越界的异常文件，且仅接受唯一名字。
      int matchedIdx = -1;
      const QStringList names = project_->objectNames();
      if (rec.lastObjectIndex >= 0 && rec.lastObjectIndex < names.size()) {
        // Old sidecars may reference a slot now occupied by another object.
        if (names.at(rec.lastObjectIndex) != rec.name)
          continue;
        matchedIdx = rec.lastObjectIndex;
      } else {
        int matchCount = 0;
        for (int i = 0; i < names.size(); ++i) {
          if (names.at(i) == rec.name) {
            matchedIdx = i;
            ++matchCount;
          }
        }
        if (matchCount != 1)
          matchedIdx = -1;
      }
      if (matchedIdx >= 0) {
        rec.lastObjectIndex = matchedIdx;
        // 跨进程的旧 stableId 不可信（id 计数器每进程重置），一律用当前
        // 工程的 undoObjectId 重写；名字跟随对象，保持改名后的显示与兜底
        // 匹配一致。
        rec.stableId = project_->undoObjectId(matchedIdx);
        if (!names.at(matchedIdx).isEmpty())
          rec.name = names.at(matchedIdx);
      } else {
        continue;  // Never let an ambiguous record bind to a future object.
      }
    }

    records_.insert(rec.cadId, rec);
    recordOrder_.append(rec.cadId);
    ++restored;
  }
  if (restored > 0)
    emit recordsChanged();
  if (restored < parsed.size())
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

void CadParametricService::requestAsyncParamUpdate(
    const QString &cadId, const QVariantMap &newParams) {
  closeTimeline(true);
  const auto rec = recordByCadId(cadId);
  if (!rec.has_value()) {
    emit asyncBuildFailed(cadId, QStringLiteral("Unknown parametric CAD id: %1").arg(cadId));
    return;
  }

  QString mergeErr;
  const QVariantMap merged = effectiveMergedParams(rec->params, newParams, &mergeErr);
  if (!mergeErr.isEmpty()) {
    emit asyncBuildFailed(cadId, mergeErr);
    return;
  }

  const quint64 gen = ++asyncGeneration_;
  if (!busy_) {
    busy_ = true;
    emit busyChanged();
  }

  const QString engine = CadSandbox::normalizeCadEngine(rec->engine);
  const bool isThreejs = (engine == QLatin1String("threejs"));
  const QString runtimeExe = isThreejs ? resolveNodeExecutable() : resolvePythonExecutable();
  const QString runner = isThreejs ? resolveThreejsRunnerScriptPath() : resolveRunnerScriptPath();
  const QString nodeModules = isThreejs ? resolveThreejsNodeModulesDir() : QString();
  const QString outDir = allocateRunDirectory();
  const QString script = rec->script;
  const QString name = rec->name;
  const int timeout = timeoutMs_;
  const double bedW = (project_ && project_->bedWidthMm() > 0)
                          ? double(project_->bedWidthMm())
                          : bedWidthMm_;
  const double bedD = (project_ && project_->bedDepthMm() > 0)
                          ? double(project_->bedDepthMm())
                          : bedDepthMm_;
  const double bedH = bedHeightMm_;

  QPointer<CadParametricService> self(this);
  (void)QtConcurrent::run([self, gen, cadId, engine, runtimeExe, runner, nodeModules,
                           outDir, script, name, merged, timeout, bedW, bedD, bedH]() {
    CadBuildResult result = CadSandbox::runSandboxProcess(
        engine, runtimeExe, runner, nodeModules, outDir, script, name, merged,
        0.005, 0.1, false, timeout, bedW, bedD, bedH);
    result.cadId = cadId;

    if (!self)
      return;
    QMetaObject::invokeMethod(
        self.data(),
        [self, gen, cadId, result]() {
          if (!self || gen != self->asyncGeneration_.load())
            return;  // Drop stale worker result cleanly.
          if (self->busy_) {
            self->busy_ = false;
            emit self->busyChanged();
          }
          if (result.ok) {
            if (!self->lastError_.isEmpty()) {
              self->lastError_.clear();
              emit self->lastErrorChanged();
            }
            emit self->asyncBuildCompleted(cadId, result);
          } else {
            self->lastError_ = result.error;
            emit self->lastErrorChanged();
            emit self->asyncBuildFailed(cadId, result.error);
          }
        },
        Qt::QueuedConnection);
  });
}

void CadParametricService::cancelAsyncUpdate() {
  ++asyncGeneration_;
  if (busy_) {
    busy_ = false;
    emit busyChanged();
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
  emit timelineChanged();

  const int objIdx = resolveObjectIndex(*rec);
  const QString &stepStl = rec->buildSteps.first().stlPath;
  if (objIdx >= 0 && !stepStl.isEmpty() && QFileInfo::exists(stepStl))
    emit timelineStepMeshRequested(objIdx, stepStl);

  if (timelinePlaying_ && timelineTimer_)
    timelineTimer_->start(550);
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

  const int objIdx = resolveObjectIndex(*rec);
  const QString &stepStl = rec->buildSteps.at(stepIndex).stlPath;
  if (objIdx >= 0 && !stepStl.isEmpty() && QFileInfo::exists(stepStl))
    emit timelineStepMeshRequested(objIdx, stepStl);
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
  emit timelineChanged();
  if (timelineTimer_)
    timelineTimer_->start(550);
}

void CadParametricService::closeTimeline(bool restoreFinal) {
  if (timelineTimer_)
    timelineTimer_->stop();

  const bool hadState =
      timelineVisible_ || !activeTimelineCadId_.isEmpty() ||
      activeTimelineStep_ != -1 || timelinePlaying_;
  const QString prevCadId = activeTimelineCadId_;
  const int prevStep = activeTimelineStep_;

  int restoreObjIdx = -1;
  QString restoreStlPath;
  if (restoreFinal && !prevCadId.isEmpty()) {
    if (const auto rec = recordByCadId(prevCadId)) {
      const bool onNonFinalStep =
          rec->buildSteps.isEmpty() ||
          (prevStep >= 0 && prevStep < rec->buildSteps.size() - 1);
      if (onNonFinalStep && !rec->stlPath.isEmpty() &&
          QFileInfo::exists(rec->stlPath)) {
        restoreObjIdx = resolveObjectIndex(*rec);
        restoreStlPath = rec->stlPath;
      }
    }
  }

  activeTimelineCadId_.clear();
  activeTimelineStep_ = -1;
  timelinePlaying_ = false;
  timelineVisible_ = false;

  if (hadState)
    emit timelineChanged();
  if (restoreObjIdx >= 0 && !restoreStlPath.isEmpty())
    emit timelineStepMeshRequested(restoreObjIdx, restoreStlPath);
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

  const int objIdx = resolveObjectIndex(*rec);
  const QString &stepStl = rec->buildSteps.at(nextStep).stlPath;
  if (objIdx >= 0 && !stepStl.isEmpty() && QFileInfo::exists(stepStl))
    emit timelineStepMeshRequested(objIdx, stepStl);
}

}  // namespace OWzx
