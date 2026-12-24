#pragma once

// CadParametricService — AI-driven parametric B-Rep modeling backend
// (build123d + OpenCASCADE) for OWzx Slicer.
//
// Design constraints (see .codex/rules/core-architecture.md):
//   - Lives in src/core/services; zero dependencies on src/qml_gui.
//   - Executes AI/user build123d Python scripts strictly inside an isolated
//     subprocess (scripts/cad/run_build123d_sandbox.py) with static AST
//     allowlist validation, restricted builtins, and a hard timeout fuse.
//   - Produces exact .step + watertight .stl artifacts, extracts PARAMS
//     slider metadata, evaluates geometric checks (dimensions, volume,
//     watertightness, bed fit), and tracks parametric records by stable
//     object ID for fast local PARAMS recompute and undo/redo.
//   - Reserves the 4-view offscreen render + multimodal inspection contract
//     (ICadOffscreenViewProvider / CadQuadViewSnapshot) for VLM self-check.

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTimer>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>
#include <QVector3D>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

class ProjectService;
namespace Slic3r { class TriangleMesh; }

namespace OWzx {

// ── Multimodal 4-view offscreen render inspection contract ───────────────────

enum class CadViewAngle {
  Isometric = 0,
  Front = 1,
  Top = 2,
  Right = 3,
};

struct CadRenderedView {
  QString viewName;   // "isometric" | "front" | "top" | "right"
  QString label;      // human-facing view label
  QByteArray pngBytes;
  QString base64Png;
  int width = 0;
  int height = 0;

  QJsonObject toMetadataJson() const;
};

struct CadQuadViewSnapshot {
  bool available = false;
  int objectIndex = -1;
  quint64 stableId = 0;
  QList<CadRenderedView> views;
  QString unavailableReason;

  QJsonObject toMetadataJson() const;
  /// Anthropic Messages API content blocks: [{"type":"image","source":{...}}].
  QJsonArray toAnthropicImageBlocks() const;
  /// OpenAI Chat Completions content blocks: [{"type":"image_url","image_url":{...}}].
  QJsonArray toOpenAiImageBlocks() const;
};

/// Abstract offscreen quad-view capture provider implemented by the UI/RHI
/// layer (or left null / default-unavailable in headless mode).
class ICadOffscreenViewProvider {
 public:
  virtual ~ICadOffscreenViewProvider() = default;
  virtual CadQuadViewSnapshot captureObjectQuadViews(int objectIndex,
                                                     int imageSizePx = 512) = 0;
};

// ── Parametric script schema, geometry check & build records ─────────────────

struct CadParamDescriptor {
  QString name;
  QString type;  // "number" | "integer" | "boolean" | "string"
  QVariant value;
  QVariant minValue;
  QVariant maxValue;
  QVariant step;
  QString unit;
  QString label;
  bool inferredBounds = false;

  QJsonObject toJson() const;
  QVariantMap toVariantMap() const;
};

// Part-local scripts specify their own origin. Ordinary CAD builds align to the bed.
enum class CadStlFrame { PrintBed, PartLocal };

struct CadGeometryCheck {
  bool valid = false;
  QVector3D bboxMinMm;
  QVector3D bboxMaxMm;
  QVector3D sizeMm;
  double volumeMm3 = 0.0;
  double volumeCm3 = 0.0;
  double surfaceAreaMm2 = 0.0;
  int solidCount = 0;
  int shellCount = 0;
  int triangleCount = 0;
  int openEdges = 0;
  int nonManifoldEdges = 0;
  bool brepValid = false;
  bool brepManifold = false;
  bool meshWatertight = false;
  bool watertight = false;
  bool fitsBed = false;
  QStringList exceedsBedAxes;
  double bedWidthMm = 0.0;
  double bedDepthMm = 0.0;
  double bedHeightMm = 0.0;

  QJsonObject toJson() const;
  QVariantMap toVariantMap() const;
};

struct CadBuildStep {
  int index = 0;
  QString title;
  QString stlPath;
  int triangleCount = 0;
  double volumeCm3 = 0.0;
  int elapsedMs = 0;

  QJsonObject toJson() const;
  QVariantMap toVariantMap() const;
};

struct CadColorPart {
  int index = 0;
  QString name;
  QString color;  // normalized "#RRGGBB"
  QString stlPath;
  int triangleCount = 0;
  double volumeCm3 = 0.0;

  QJsonObject toJson() const;
  QVariantMap toVariantMap() const;
};

struct CadColorEditPart {
  QString name;
  QString color;
  std::shared_ptr<const Slic3r::TriangleMesh> mesh;
};

struct CadBuildResult {
  bool ok = false;
  QString engine = QStringLiteral("build123d");  // "build123d" | "threejs"
  QString cadId;
  QString name;
  QString errorType;  // syntax_error | security_violation | runtime_error | geometry_error | timeout | environment_error
  QString error;
  QString stderrOutput;
  QString stdoutOutput;
  int errorLine = 0;
  QStringList securityViolations;
  QString stepPath;
  QString stlPath;
  QString build123dVersion;
  QString engineVersion;
  QVariantMap params;
  QList<CadParamDescriptor> paramSchema;
  QList<CadBuildStep> buildSteps;
  QList<CadColorPart> colorParts;
  CadGeometryCheck geometry;
  int elapsedMs = 0;

  // Built on the pool for an in-place edit. The undo command and the
  // document retain the same immutable mesh handle.
  std::shared_ptr<const Slic3r::TriangleMesh> editMesh;
  QList<CadColorEditPart> editColorParts;
  CadQuadViewSnapshot editViews;
  bool prepareEdit();

  // GUI-thread delivery only. Never serialized or passed to the sandbox.
  std::function<bool()> canCommit;

  QJsonObject toJson() const;
};

struct CadParametricRecord {
  QString cadId;
  QString engine = QStringLiteral("build123d");  // "build123d" | "threejs"
  quint64 stableId = 0;
  int lastObjectIndex = -1;
  QString name;
  QString script;
  QVariantMap initialParams;
  QVariantMap params;
  QList<CadParamDescriptor> paramSchema;
  QList<CadBuildStep> buildSteps;
  QList<CadColorPart> colorParts;
  QString stepPath;
  QString stlPath;
  CadGeometryCheck geometry;
  int revision = 1;
  // Session state. Undo restores the views but always allocates a fresh
  // edit serial, even if the public revision returns to its previous value.
  // Mutable so quadViewDataUris() can lazily render and cache on demand.
  mutable CadQuadViewSnapshot quadView;
  quint64 editSerial = 0;

  QJsonObject toJson(int resolvedObjectIndex = -1) const;
  QVariantMap toVariantMap(int resolvedObjectIndex = -1) const;
};

// ── Staged async builds (smart placement confirmation, 方案 1) ───────────────

/// GUI-side host bridge for placing a staged build onto a plate. Implemented
/// by EditorViewModel and registered via setStagingHost() inside
/// bindCadParametricService(), so this core service never depends on
/// src/qml_gui. Placement MUST run through the editor host so undo
/// snapshots, selection, object-list rebuild and slice-result invalidation
/// stay identical to a normal CAD import.
class ICadStagingHost {
 public:
  virtual ~ICadStagingHost() = default;
  /// Imports `stlPath` as a new object named `displayName` onto the existing
  /// plate `plateIndex` (when onNewPlate == false), shifting X/Y onto a
  /// non-overlapping free spot inside the bed; falls back to a freshly
  /// appended last plate when the bed has no room. When onNewPlate is true,
  /// always appends a new plate and imports centered there. Selects the new
  /// object either way. Returns the new object index, or -1 on failure
  /// (ProjectService::lastError carries the reason).
  virtual int placeCadModelOnPlate(const QString &stlPath,
                                   const QString &displayName, int plateIndex,
                                   bool onNewPlate,
                                   const QList<CadColorPart> &colorParts = {}) = 0;
};

/// A completed sandbox build parked by stageBuildResult() awaiting explicit
/// user confirmation (target plate not empty). Retains the STEP/STL
/// artifacts, PARAMS schema, build steps and the offscreen 4-view snapshot
/// until the user places or dismisses it.
struct StagedCadBuild {
  QString stagedId;
  int targetPrintIndex = -1;
  int targetPlateIndex = -1;  // display index only, derived from targetPrintIndex
  qint64 createdAtMs = 0;
  CadBuildResult build;
  /// The original build123d / Three.js script that produced `build`. Kept
  /// through staging so placeStagedBuild() can register a fully parametric
  /// record — placing a staged card must behave exactly like the synchronous
  /// import path (PARAMS sliders + cad_update_params keep working).
  QString script;
  CadQuadViewSnapshot quadView;  // rendered straight from build.stlPath

  QVariantMap toCardMap() const;
};

// ── Service ──────────────────────────────────────────────────────────────────

class CadParametricService final : public QObject {
  Q_OBJECT
  Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
  Q_PROPERTY(int recordCount READ recordCount NOTIFY recordsChanged)
  Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
  Q_PROPERTY(QString activeTimelineCadId READ activeTimelineCadId NOTIFY timelineChanged)
  Q_PROPERTY(int activeTimelineStep READ activeTimelineStep NOTIFY timelineChanged)
  Q_PROPERTY(int activeTimelineStepCount READ activeTimelineStepCount NOTIFY timelineChanged)
  Q_PROPERTY(bool timelinePlaying READ timelinePlaying NOTIFY timelineChanged)
  Q_PROPERTY(bool timelineVisible READ timelineVisible NOTIFY timelineChanged)
  Q_PROPERTY(QVariantList activeTimelineSteps READ activeTimelineSteps NOTIFY timelineChanged)
  Q_PROPERTY(QString activeTimelineTitle READ activeTimelineTitle NOTIFY timelineChanged)

 public:
  explicit CadParametricService(ProjectService *project = nullptr,
                                QObject *parent = nullptr);
  ~CadParametricService() override;

  void setProjectService(ProjectService *project);
  ProjectService *projectService() const { return project_; }

  // Keep sandbox artifacts alive during an off-thread timeline mesh read.
  std::shared_ptr<const QTemporaryDir> retainArtifacts() const { return workRootDir_; }

  void setPythonExecutable(const QString &pythonPath);
  QString pythonExecutable() const { return pythonExecutable_; }
  QString resolvePythonExecutable() const;

  void setRunnerScriptPath(const QString &scriptPath);
  QString runnerScriptPath() const { return runnerScriptPath_; }
  QString resolveRunnerScriptPath() const;

  void setNodeExecutable(const QString &nodePath);
  QString nodeExecutable() const { return nodeExecutable_; }
  QString resolveNodeExecutable() const;

  void setThreejsRunnerScriptPath(const QString &scriptPath);
  QString threejsRunnerScriptPath() const { return threejsRunnerScriptPath_; }
  QString resolveThreejsRunnerScriptPath() const;
  QString resolveThreejsNodeModulesDir() const;

  void setTimeoutMs(int timeoutMs);
  int timeoutMs() const { return timeoutMs_; }

  void setBedDimensions(double widthMm, double depthMm, double heightMm = 0.0);
  double bedWidthMm() const { return bedWidthMm_; }
  double bedDepthMm() const { return bedDepthMm_; }
  double bedHeightMm() const { return bedHeightMm_; }

  bool busy() const { return busy_; }
  int recordCount() const { return records_.size(); }
  QString lastError() const { return lastError_; }

  /// Monotonic counter bumped whenever the surrounding project context is
  /// swapped (3MF load / restoreRecordsFromJson / clearRecords /
  /// setProjectService to another instance). Async workers capture it at
  /// dispatch; a completion whose epoch no longer matches belongs to a scene
  /// that no longer exists and must be discarded instead of written.
  quint64 projectEpoch() const { return projectEpoch_; }

  QString activeTimelineCadId() const { return activeTimelineCadId_; }
  int activeTimelineStep() const { return activeTimelineStep_; }
  int activeTimelineStepCount() const;
  bool timelinePlaying() const { return timelinePlaying_; }
  bool timelineVisible() const { return timelineVisible_; }
  QVariantList activeTimelineSteps() const;
  QString activeTimelineTitle() const;

  /// Checks whether the sandbox runner script and a Python executable exist.
  /// If probeImport is true, also checks that `import build123d` succeeds.
  bool isEnvironmentAvailable(QString *reason = nullptr,
                              bool probeImport = false) const;

  /// Checks whether Node.js, run_threejs_sandbox.mjs, and three + manifold-3d
  /// packages exist (and optionally probes loading them in Node).
  bool isThreejsEnvironmentAvailable(QString *reason = nullptr,
                                     bool probeModules = false) const;

  /// Evaluates bed-fit flags on `geo` against the given bed extents (mm).
  static void evaluateBedFit(CadGeometryCheck &geo, double bedWidthMm,
                             double bedDepthMm, double bedHeightMm);

  /// Executes `script` synchronously inside the sandboxed subprocess with a
  /// timeout circuit breaker. `engine` selects `"build123d"` (default) or
  /// `"threejs"`. Used by AppToolRegistry on the GUI thread and headless tests.
  CadBuildResult executeScript(const QString &script,
                               const QString &modelName = {},
                               const QVariantMap &paramOverrides = {},
                               double stlTolerance = 0.005,
                               double stlAngularTolerance = 0.1,
                               bool checkOnly = false,
                               const QString &engine = QStringLiteral("build123d")) const;

  /// Shared asynchronous path for AI tools and local parameter updates.
  /// The pool job owns its inputs and retains the scratch root through exit.
  /// A service-owned QFutureWatcher delivers onDone once on the service
  /// thread, never synchronously. Destroying the service drops delivery.
  void executeScriptAsync(const QString &script,
                          const QString &modelName = {},
                          const QVariantMap &paramOverrides = {},
                          double stlTolerance = 0.005,
                          double stlAngularTolerance = 0.1,
                          bool checkOnly = false,
                          const QString &engine = QStringLiteral("build123d"),
                          std::function<void(const CadBuildResult &)> onDone = {},
                          bool prepareEdit = false,
                          CadStlFrame stlFrame = CadStlFrame::PrintBed);

  /// Registers a newly imported parametric CAD object and returns its cadId.
  QString registerRecord(const CadBuildResult &buildResult,
                         const QString &script, quint64 stableId,
                         int objectIndex);

  // ── Staged async builds (smart placement confirmation) ──────────────────
  // Case B of the non-blocking CAD flow: when the target plate already has
  // models, the finished sandbox build is parked here instead of being
  // imported, so the user's plate/selection/camera are never stolen. The AI's
  // multimodal VLM self-check still works because stageBuildResult() renders
  // the offscreen 4-view snapshot directly from build.stlPath.

  /// GUI-side placement host (EditorViewModel); see ICadStagingHost. The host
  /// unregisters itself symmetrically (bind / destroy) so a raw pointer never
  /// dangles here.
  void setStagingHost(ICadStagingHost *host);
  ICadStagingHost *stagingHost() const { return stagingHost_; }

  /// Parks a completed sandbox build for explicit user confirmation and
  /// returns its stagedId. Emits buildStaged() with the confirmation-card
  /// payload (name, W×D×H, watertight badge, isometric thumbnail).
  QString stageBuildResult(const CadBuildResult &buildRes, const QString &script,
                           int targetPlateIndex);

  std::optional<StagedCadBuild> stagedBuild(const QString &stagedId) const;
  int stagedBuildCount() const { return staged_.size(); }
  /// QML-friendly confirmation-card payload for one stagedId (empty when
  /// unknown / already resolved).
  Q_INVOKABLE QVariantMap stagedBuildCard(const QString &stagedId) const;

  /// Resolves a staged build: imports via the staging host (onNewPlate
  /// appends a fresh last plate; otherwise imports onto the original target
  /// plate at a non-overlapping free spot, falling back to a new plate when
  /// the bed is full), registers the parametric record and auto-starts the
  /// step-by-step timeline replay. Emits stagedBuildResolved("placed_current"
  /// / "placed_new") on success; keeps the staged build for a retry on
  /// failure.
  Q_INVOKABLE bool placeStagedBuild(const QString &stagedId, bool onNewPlate);
  /// Marks the card dismissed cleanly without touching any plate.
  Q_INVOKABLE bool dismissStagedBuild(const QString &stagedId);
  void clearStagedBuilds();

  /// Updates an existing record after a local PARAMS rebuild.
  bool updateRecordFromBuild(const QString &cadId,
                             const CadBuildResult &buildResult,
                             quint64 stableId, int objectIndex);

  /// Restores an exact record snapshot (used by CadParametricUpdateCommand
  /// undo/redo).
  bool restoreRecordSnapshot(const QString &cadId,
                             const CadParametricRecord &snapshot);

  std::optional<CadParametricRecord> recordByCadId(const QString &cadId) const;
  std::optional<CadParametricRecord> recordForObject(int objectIndex) const;
  /// Resolves the live scene index a record is bound to. Records registered
  /// with a stable id match ONLY that object (undo-aware identity, survives
  /// deep undo restores); when the object is gone the record resolves to -1 —
  /// never re-bound by name, so deleting an object and importing a same-named
  /// replacement cannot hijack the record's updates. Name fallbacks apply
  /// solely to stable-id-less legacy records (index+name, then unique name;
  /// duplicate names stay unresolved).
  int resolveObjectIndex(const CadParametricRecord &record) const;
  QList<CadParametricRecord> allRecords() const;
  void clearRecords();

  /// QML-friendly inspection helpers for parameter-slider panels.
  Q_INVOKABLE QVariantMap parametricInfoForObject(int objectIndex) const;
  Q_INVOKABLE QVariantList parametricSchemaForObject(int objectIndex) const;
  Q_INVOKABLE QVariantMap activeRecordInfo(int selectedObjectIndex = -1) const;
  Q_INVOKABLE QVariantList quadViewDataUris(const QString &cadId) const;
  Q_INVOKABLE QVariantMap environmentStatus(bool probeImport = false) const;
  Q_INVOKABLE bool exportStepToPath(const QString &cadId,
                                    const QString &destPath) const;
  Q_INVOKABLE void resetParamsToInitial(const QString &cadId);

  /// Caches a 4-view snapshot for a cadId so QML cards and tools share it.
  void cacheQuadViewSnapshot(const QString &cadId,
                             const CadQuadViewSnapshot &snapshot);
  std::optional<CadQuadViewSnapshot> cachedQuadViewSnapshot(
      const QString &cadId) const;

  /// Lossless JSON persistence for 3MF project round-trip.
  QByteArray serializeRecordsToJson() const;
  int restoreRecordsFromJson(const QByteArray &jsonBytes);

  // Captures the exact record, object incarnation and source mesh. A new
  // selection or a shifted list index does not invalidate a live object.
  std::function<bool()> editGuard(const CadParametricRecord &record) const;

  /// Non-blocking async parameter recompute for UI slider drags.
  /// Stale worker outcomes are discarded via a monotonic generation counter.
  Q_INVOKABLE void requestAsyncParamUpdate(const QString &cadId,
                                           const QVariantMap &newParams);
  Q_INVOKABLE void cancelAsyncUpdate();

  /// Step-by-step modeling timeline replay controls & safety guards.
  Q_INVOKABLE void startTimelineReplay(const QString &cadId, bool autoPlay = true);
  Q_INVOKABLE void selectTimelineStep(int stepIndex);
  Q_INVOKABLE void toggleTimelinePlay();
  Q_INVOKABLE void closeTimeline(bool restoreFinal = true);
  Q_INVOKABLE void ensureFinalGeometryActive();

 signals:
  void busyChanged();
  void recordsChanged();
  void recordUpdated(const QString &cadId);
  void lastErrorChanged();
  void restoreIncomplete(int unresolvedCount);
  void asyncBuildCompleted(const QString &cadId,
                           const OWzx::CadBuildResult &result);
  void asyncBuildFailed(const QString &cadId, const QString &error);
  void asyncBuildCancelled(const QString &cadId);
  /// A finished sandbox build is waiting for placement confirmation
  /// (AiViewModel inserts the kind:"cad_stage" card from this payload).
  void buildStaged(const QString &stagedId, const QVariantMap &card);
  void stagedTargetChanged(const QString &stagedId, int targetPlateIndex);
  /// "placed_current" means the original plate. A full bed may instead
  /// yield "placed_new". Stale builds expire independently of dismissal.
  void stagedBuildResolved(const QString &stagedId, const QString &resolution);
  void timelineChanged();
  void timelineFocusRequested(int objectIndex);

 private:
  void advanceTimelineStep();
  QString allocateRunDirectory() const;
  /// Drops every piece of state that belongs to a previous project context:
  /// bumps projectEpoch_, cancels in-flight async work, closes the timeline
  /// without a restore emission, and discards staged confirmation cards.
  bool invalidateCrossProjectState();
  static QVariantMap effectiveMergedParams(const QVariantMap &baseParams,
                                           const QVariantMap &overrides,
                                           QString *errorOut);

  ProjectService *project_ = nullptr;
  QMetaObject::Connection projectDestroyedConn_;
  QMetaObject::Connection projectPlatesConn_;
  QString pythonExecutable_;
  QString runnerScriptPath_;
  QString nodeExecutable_;
  QString threejsRunnerScriptPath_;
  int timeoutMs_ = 30000;
  double bedWidthMm_ = 220.0;
  double bedDepthMm_ = 220.0;
  double bedHeightMm_ = 250.0;

  std::shared_ptr<QTemporaryDir> workRootDir_;
  mutable std::atomic<quint64> runSeq_{0};

  QHash<QString, CadParametricRecord> records_;
  QList<QString> recordOrder_;
  quint64 editSerial_ = 0;

  ICadStagingHost *stagingHost_ = nullptr;
  QHash<QString, StagedCadBuild> staged_;

  bool invalidatingProject_ = false;
  bool busy_ = false;
  QString busyCadId_;
  QString lastError_;
  std::atomic<quint64> asyncGeneration_{0};
  /// Project-context epoch (see projectEpoch()); bumped on every 3MF load /
  /// record restore / record clear so stale async completions are dropped.
  std::atomic<quint64> projectEpoch_{1};

  QTimer *timelineTimer_ = nullptr;
  QString activeTimelineCadId_;
  int activeTimelineStep_ = -1;
  bool timelinePlaying_ = false;
  bool timelineVisible_ = false;
};

}  // namespace OWzx

Q_DECLARE_METATYPE(OWzx::CadBuildResult)
Q_DECLARE_METATYPE(OWzx::CadQuadViewSnapshot)
