#pragma once
#include "core/services/CalibrationMaterial.h"

#include <QObject>
#include <QString>
#include <QList>
#include <QMap>
#include <QHash>
#include <QVariant>
#include <QVector>
#include <QPointF>
#include <QFuture>
#include <QElapsedTimer>
#include <map>
#include <memory>
#include <atomic>
#include <functional>
#include <mutex>
#include <vector>

// Phase 108 (FMAP-01): PartPlate.h declares the OWzx::FilamentMapMode enum
// (widened to the upstream 4-value model in Phase 107) used by the
// FilamentMapResult POD below. Included here so the POD's mode field has the
// complete type on every consumer of this header (EditorViewModel, tests).
#include "core/model/PartPlate.h"
#include "core/services/CalibrationSliceOverlay.h"
#include "core/services/PreviewRenderPackage.h"
// fillCalibrationConfigInputs snapshots the job config inputs by value.
#include "core/services/SliceConfigBuilder.h"

class ProjectService;
class AppSettingsService;

// Batch 4A (slice_info): full definition lives in SliceArtifactExtractor.h
// (which includes this header first). shared_ptr of an incomplete pointee is
// fine for the PlateSliceResult member below (type-erased deleter).
namespace OWzx
{
struct PlateSliceExportInfo;
struct SlicePlateJobOutput;
class SliceOutput;
}

// P15.11: the static clearance packer exposes Slic3r::Polygons by reference;
// Polygons is a typedef so the real header is included instead of a shim.
#include <libslic3r/Polygon.hpp>
namespace Slic3r
{
  class Print;
  class DynamicPrintConfig;
  class Model;
  struct Calib_Params;
  // P1 (preview direct hand-off): the structured GCodeProcessorResult the
  // slice worker already produces (Print::export_gcode out-param). Declared
  // here so the GUI-thread hand-off accessors below can name it without
  // including the heavy GCodeProcessor.hpp in every consumer of this header.
  struct GCodeProcessorResult;
}

/// Phase 100 (WTREAD-01): Wipe-tower geometry captured BY VALUE inside the
/// SliceService worker after print.process() succeeds and before the Print is
/// invalidated. No Print* or WipeTowerData* may escape the worker (Frozen
/// Decision 1 from 99-GAP-MATRIX.md). The fields mirror upstream
/// Print::WipeTowerData (Print.hpp:740-786) and the width/position derivation
/// in Print.cpp:2871-2873 (bbx span + rib_offset). The Qt renderer uses X/Z as
/// the bed plane (upstream Y maps to Qt Z), matching buildWipeTowerVertices at
/// GizmoGeometry.cpp:449.
///
/// Phase 109 (WTMESH-01/02): the POD is EXTENDED (not replaced) with the real
/// mesh field hasRealMesh + meshVertices. The existing v4.4 dim fields above
/// are UNCHANGED so the Option A fallback (Phase 99 Frozen Decision 2) still
/// works when the engine did not populate wipe_tower_mesh_data. The new fields
/// default to false/empty so a v4.4-style dims-only capture leaves
/// hasRealMesh=false (the renderer takes the Option A else branch). When the
/// mesh is populated, meshVertices holds the flattened XYZ floats of the
/// convex hull of the merged real_wipe_tower_mesh + real_brim_mesh (mirrors
/// upstream 3DScene.cpp:906-914: mesh.merge(brim_mesh) then
/// mesh.convex_hull_3d() then its.vertices). NO TriangleMesh* or its* escapes
/// the worker -- meshVertices is a pure float vector (Frozen Decision 1
/// extended).
struct WipeTowerGeometry {
  /// Mirrors Print::has_wipe_tower() (Print.hpp:988). When false (single-material
  /// / enable_prime_tower off), the renderer must show no wipe-tower (WTREAD-02).
  bool valid = false;
  /// Tower origin X in the bed plane (bbx.min.x() + rib_offset.x()).
  float x = 0.f;
  /// Tower origin Z in the bed plane (bbx.min.y() + rib_offset.y()).
  float z = 0.f;
  /// Tower width (bbx.max.x() - bbx.min.x()).
  float width = 0.f;
  /// Tower depth (Print::get_wipe_tower_depth()).
  float depth = 0.f;
  /// Tower height (Print::wipe_tower_data().height).
  float height = 0.f;
  /// Tower brim width (Print::wipe_tower_data().brim_width).
  float brimWidth = 0.f;
  /// Rib offset X (Print::get_rib_offset().x()).
  float ribOffsetX = 0.f;
  /// Rib offset Y (Print::get_rib_offset().y()).
  float ribOffsetY = 0.f;
  /// Phase 109 (WTMESH-01): true ONLY when the engine populated
  /// Print::wipe_tower_data().wipe_tower_mesh_data (Print.hpp:766), so the
  /// merged+convex-hull mesh is available for real-mesh rendering (Option B).
  /// When false, meshVertices is empty and the renderer must take the Option A
  /// dimensioned-box path (Phase 99 Frozen Decision 2 baseline).
  bool hasRealMesh = false;
  /// Phase 109 (WTMESH-02): flattened XYZ TRIANGLE SOUP expanded from the
  /// convex hull of the merged real_wipe_tower_mesh + real_brim_mesh. Layout:
  /// [x0,y0,z0, x1,y1,z1, x2,y2,z2, ...] -- 9 floats per triangle (3 verts ×
  /// XYZ), size divisible by 9. The v4.4 W1 corner-to-center convention is
  /// ALREADY applied to the captured x/z above (SliceService.cpp adds half the
  /// bed-plane extents); this vector stores the upstream mesh vertices as-is
  /// (the bed-plane transform upstream Y -> Qt Z is applied in the renderer
  /// builder, not here). Empty when hasRealMesh is false. NO TriangleMesh* or
  /// its* is captured -- the worker EXPANDS shell.its.indices into this flat
  /// soup (its.vertices alone is a deduplicated point cloud that would render
  /// as garbage GL_TRIANGLES; the indices carry the triangle connectivity --
  /// Phase 109 REVIEW CRITICAL-1). Frozen Decision 1 extended.
  std::vector<float> meshVertices;
};

/// Phase 108 (FMAP-01): filament-map auto-recommendation readback captured BY
/// VALUE inside the SliceService worker after print.process() succeeds and
/// before the Print is invalidated. Mirrors the v4.4 WipeTowerGeometry capture
/// pattern (Frozen Decision 1 from 99-GAP-MATRIX.md): no Print* or libslic3r
/// reference type may escape the worker. The maps field mirrors upstream
/// Print::get_filament_maps() (Print.cpp:3051, declared Print.hpp:996), which
/// returns the result of the auto-recommendation computed inside print.process()
/// at Print.cpp:2484-2491 (ToolOrdering::get_recommended_filament_maps + the
/// +1 transform, so the values are 1-based group ids). The mode field is the
/// Phase 107 OWzx::FilamentMapMode enum (numeric values identical to upstream
/// Slic3r::FilamentMapMode, so a static_cast<int> round-trips losslessly).
/// When valid is false (user picked Manual, so mode >= fmmManual and no
/// auto-map was computed), receivers must not surface an auto recommendation.
struct FilamentMapResult {
  /// True ONLY when the upstream auto-recommendation actually ran, i.e. when the
  /// resolved mode was < fmmManual (Print.cpp:2485). When the user picked
  /// Manual, the engine does not compute an auto-map, so valid stays false and
  /// there is no recommendation to surface (mirrors WTREAD-02 gate logic).
  bool valid = false;
  /// The resolved per-plate filament-map mode (OWzx::FilamentMapMode). When
  /// capturing, the worker resolves fmmDefault against the resolved mode read
  /// from the print config (Print::get_filament_map_mode, Print.cpp:3056) so the
  /// value stored here is always one of the three concrete modes.
  OWzx::FilamentMapMode mode = OWzx::FilamentMapMode::fmmDefault;
  /// The auto-recommended per-extruder mapping (1-based group ids), as returned
  /// by Print::get_filament_maps(). Empty when valid is false.
  std::vector<int> maps;
};

/// P15.11: Qt-safe sequential-print clearance geometry captured by value in
/// the Print::validate worker call. Streams contain flattened XYZ floats in
/// millimeters; no libslic3r polygon or Print object crosses the worker boundary.
struct SequentialPrintClearance {
  bool valid = false;
  std::vector<float> collisionOutline;
  std::vector<float> collisionFill;
  std::vector<float> heightFill;
};
Q_DECLARE_METATYPE(SequentialPrintClearance)

/// Job-granular progress throttle shared by EVERY engine status callback of
/// one slice job. Print::process dispatches per-object steps through
/// tbb::parallel_for (submodule Print.cpp:3504 run_parallel_objects), so
/// slice() and make_perimeters() of DIFFERENT objects call PrintBase::
/// set_status -- and therefore this throttle -- CONCURRENTLY from different
/// TBB workers (ASan-confirmed 2026-12-19: the previous unlocked shared_ptr
/// throttle state raced two QString assignments into a double refcount
/// decrement and freed a buffer still captured by a queued GUI lambda --
/// the flowRate heap-corruption flake). Every field is guarded by mutex;
/// accept() must stay a leaf (no callbacks, no product or engine calls under
/// the lock) so no reentry or lock-order inversion is possible. The decision
/// contract is unchanged from the historical behavior: a label change, a
/// 0/100 boundary percent, or >=33 ms since the last accepted emission.
struct SliceProgressThrottle
{
  SliceProgressThrottle() { timer.start(); }

  /// Returns true when the emission must go out; updates the shared state
  /// under the lock. Callers emit OUTSIDE this call (never under lock).
  bool accept(int percent, const QString &label)
  {
    std::lock_guard<std::mutex> lock(mutex);
    const qint64 nowMs = timer.elapsed();
    const bool labelChanged = (label != lastLabel);
    const bool boundaryPct = (percent == 0 || percent >= 100) && (percent != lastPercent);
    if (!labelChanged && !boundaryPct && (nowMs - lastMs) < 33)
      return false;
    lastMs = nowMs;
    lastLabel = label;
    lastPercent = percent;
    return true;
  }

private:
  QElapsedTimer timer;
  qint64 lastMs = -100;
  QString lastLabel;
  int lastPercent = -1;
  std::mutex mutex;
};

struct PlateSliceArtifacts {
  WipeTowerGeometry wipeTower;
  FilamentMapResult filamentMap;
  SequentialPrintClearance clearance;
};

struct SliceStepTiming;

struct PlateSliceResult {
  quint64 resultId = 0;
  bool hasOutputFile() const;

  std::shared_ptr<const std::vector<SliceStepTiming>> stepTimeline;
  QString estimatedTimeLabel;
  QString stealthTimeLabel;
  QString resultWeightLabel;
  QString resultFilamentLabel;
  QString resultCostLabel;
  QString outputPath;
  int resultLayerCount = 0;
  double totalFilamentMm = 0.0;
  double wipeTowerWeightG = 0.0;
  double flushWeightG = 0.0;
  int totalToolchanges = 0;
  QVector<double> perExtruderLengthMm;
  QVector<double> perExtruderWeightG;
  int source = 0;
  /// Calibration G-code remains available for preview/export, but cannot
  /// satisfy an ordinary Slice All request for the same plate geometry.
  bool calibration = false;
  std::shared_ptr<const PlateSliceArtifacts> artifacts;
  /// Batch 4A (slice_info): the per-plate slice_info.config capture made in
  /// the slice worker (SliceArtifactExtractor::extractSliceInfo). Immutable
  /// shared_ptr so the QtConcurrent export worker can read it without locks.
  /// Null for mock slices (no real GCodeProcessorResult).
  std::shared_ptr<const OWzx::PlateSliceExportInfo> sliceInfo;
  std::shared_ptr<const OWzx::SliceOutput> outputOwner;
};


/// P4 (step profile, 2026-10-10 dev plan §6d; doc in git history): one entry of the
/// per-step slice wall-clock timeline captured BY VALUE inside the
/// SliceService worker. Mirrors the FilamentMapResult capture pattern (Frozen
/// Decision 1): a plain value type with no Slic3r reference crosses the
/// worker boundary. One entry per distinct step KEY, in first-occurrence
/// order; the step DURATION is derived downstream (PerfBench) as the delta
/// between adjacent firstAtMs stamps.
struct SliceStepTiming {
  /// Normalized step key: the four orchestration keys (model_prep,
  /// config_prep, param_apply, validate), the engine callback keys
  /// (mesh_slicing, perimeters, infill_regions, infill_toolpath,
  /// z_contouring, support, overhang_lift, skirt_brim, path_optimization,
  /// gcode_export), "unknown_<sanitized text>" for unmapped engine texts
  /// (an engine wording change must show up as a baseline mismatch -- by
  /// design), or the trailing "done" sentinel that anchors the last real
  /// step's duration (recorded when the worker finishes its success path).
  QString key;
  /// The raw first-occurrence text (engine set_status text or the notify
  /// label). Diagnostics only; the gate compares keys, never texts.
  QString text;
  /// Percent at first occurrence. Auxiliary: the engine reuses percents
  /// across steps, so the key (mapped from text) is the authority.
  int percent = 0;
  /// Milliseconds since the slice worker started when the step was first
  /// observed. Wall-clock, single worker clock for the whole timeline.
  qint64 firstAtMs = 0;
  /// Occurrence count (>=1). Per-layer/per-object engine progress spam
  /// (e.g. "Z contoured layer n/m", "Generating G-code: layer n") is
  /// deduped into the count so the timeline stays one-entry-per-step.
  int count = 0;
};

/// Qt 6.12 modernization phase 3 (2026-10-23): the slice worker's verdict as
/// a value. Carried out of the worker through a QPromise so callers can
/// consume the activation via QFuture semantics (waitForFinished / then /
/// onFailed on a copied future) instead of reaching into service state. The
/// signals (sliceFinished/sliceFailed/progressUpdated) remain the canonical
/// GUI delivery; this struct is the structured-programming surface for new
/// consumers and for the saveProjectAsync/export family to copy.
struct SliceOutcome
{
  /// Non-empty on failure (exception text or "Slicing failed").
  QString errorText;
  /// True when cancelled or invalidated before the worker returned.
  bool cancelled = false;
  /// G-code path on success ("(mock) ..." in mock builds).
  QString outputPath;
  /// Target plate index (-1 when unresolved).
  int plateIndex = -1;
  QString plateLabel;
  /// Slice generation captured at start time (review P1-3): lets a consumer
  /// drop an outcome that outlived a project reset.
  quint64 generation = 0;
  std::shared_ptr<const OWzx::SliceOutput> outputOwner;
  bool ok() const { return errorText.isEmpty() && !cancelled; }
};

/// PLATE-PRINT-LIFECYCLE (batch 2): persistent per-plate Print plus its
/// applied model clone, mirroring upstream PartPlate's per-plate ownership of
/// Print + GCodeResult (PartPlate::update_slice_context hands the plate's
/// m_print / m_gcode_result to BackgroundSlicingProcess, PartPlate.cpp:2839-
/// 2840). The slot is keyed by the plate's stable printIndex.
///
/// OWNERSHIP / THREAD MODEL (design-eliminates the two P0s from the
/// 2026-09-04 review of the perf/waves persistent WIP, section 4
/// P0-1/P0-2; doc in git history):
///  - Exactly ONE thread owns a slot at any instant, so no lock exists and no
///    lock-free handshake is needed. The GUI thread owns idle slots through
///    SliceService::persistentSlices_. startSlice() takes the slot OUT of the
///    map and hands it to the slice worker; the worker mutates it unlocked and
///    is its exclusive owner while slicing() gates the GUI thread away. On
///    success the worker carries the slot (by shared_ptr value) into the
///    queued GUI-thread completion lambda, which re-inserts it; on cancel or
///    failure the worker destroys it on the worker thread. (P0-1 was a
///    mutex-guarded map shared live between worker and GUI -- resolved by
///    design here: no shared mutable container exists.)
///  - Print lifetime is fully decoupled from SliceService lifetime: a slot
///    owned by an in-flight worker is never referenced by any SliceService
///    member, so the destructor cannot destroy a Print a worker still uses.
///    The destructor cancels each registered plate job (Print::cancel;
///    Print::process observes cancellation through PrintBase::
///    throw_if_canceled at every step boundary, PrintBase.hpp:150-186/542)
///    and then JOINS the worker through its QFuture before members die -- a
///    plain task wait, not a QThread wait, so the wait()-timeout qFatal of
///    the perf/waves WIP (review P0-2: a Print-carrying QThread destroyed
///    after a timeout) cannot recur by construction.
struct PersistentSlice
{
  /// The persistent engine state: applied model + completed slicing steps.
  /// Reused across slices of the same plate when only configs changed
  /// (Print::apply diffs configs/objects and invalidates only affected
  /// steps, PrintApply.cpp:1022+ / Print.cpp:73-353; process() skips still-
  /// DONE steps through the PrintBase step state machine).
  std::unique_ptr<Slic3r::Print> print;
  /// The model clone Print::apply consumed for the stored geometrySignature.
  std::unique_ptr<Slic3r::Model> model;
  /// Plate geometry fingerprint captured on the GUI thread when the slot was
  /// built (ProjectService::currentPlateGeometrySignature).
  quint64 geometrySignature = 0;
  QByteArray cacheConfigDigest; // resolved config before process-time tool-map updates
  /// True when the slice that built this Print ran with calibration params
  /// (set_calib_params). A slot with calibration state is never reused
  /// (conservative: apply() does not model calib params).
  bool calibParamsApplied = false;
};

class SliceService final : public QObject
{
  Q_OBJECT
  Q_PROPERTY(int progress READ progress NOTIFY progressChanged)
  Q_PROPERTY(bool exporting READ exportBusy NOTIFY exportingChanged)
  Q_PROPERTY(bool exportCancelling READ exportCancelling NOTIFY sliceStateChanged)
  Q_PROPERTY(QVariantMap sliceActivity READ sliceActivity NOTIFY progressChanged)
  Q_PROPERTY(bool slicing READ slicing NOTIFY slicingChanged)
  Q_PROPERTY(QString statusLabel READ statusLabel NOTIFY progressChanged)
  Q_PROPERTY(QString outputPath READ outputPath NOTIFY resultChanged)
  // Phase 196 (FEAT-01): expose the slice state enum so SliceProgress.qml can
  // render Cancelled/Error-specific UI (aligned with upstream
  // BackgroundSlicingProcess / ProgressIndicator).
  Q_PROPERTY(State sliceState READ sliceState NOTIFY sliceStateChanged)

public:
  static QString translatedValidationWarning(QString source);
  enum class State {
    Idle,
    Slicing,
    Exporting,
    Completed,
    Cancelled,
    Error
  };
  Q_ENUM(State)

  enum class ResultSource {
    None = 0,
    ModelSlice = 1,
    PreviousGCode = 2
  };
  Q_ENUM(ResultSource)

  State sliceState() const { return sliceState_; }
  explicit SliceService(ProjectService *projectService, QObject *parent = nullptr);
  /// PLATE-PRINT-LIFECYCLE (batch 2): cancels an in-flight slice (flag +
  /// activePrint) then JOINS the slice worker via its QFuture before members
  /// die; see the PersistentSlice ownership/thread-model note above.
  ~SliceService() override;

  /// PLATE-PRINT-LIFECYCLE (batch 2) diagnostics: live persistent per-plate
  /// Print slots, and how many COMPLETED slices reused an existing slot vs.
  /// rebuilt one. Test/log observability for the persistent lifecycle.
  Q_INVOKABLE int persistentSliceCount() const;
  Q_INVOKABLE qint64 persistentSliceReuseCount() const;
  Q_INVOKABLE qint64 persistentSliceRebuildCount() const;

  /// Phase 3 (Qt 6.12 modernization): future of the most recent slice
  /// activation's SliceOutcome. Valid once startSlice began; a copy taken
  /// before completion can be waitForFinished()/then()-chained -- the
  /// promise is always fulfilled (success, failure AND cancellation all
  /// addResult), so onFailed is reserved for real breakage (never fires in
  /// practice). The QML-facing signals stay authoritative for the UI.
  QFuture<SliceOutcome> lastSliceOutcome() const { return lastSliceOutcome_; }

  /// P15.11: packs engine polygons into the SequentialPrintClearance value
  /// streams (outline segments / fill fans / height fans at the polygon
  /// height). Shared by the Print::validate worker AND the drag-time
  /// sequential-clearance preview (SequentialClearanceCompute) so both paths
  /// emit the identical stream format.
  static SequentialPrintClearance packSequentialClearance(
      const Slic3r::Polygons &collision,
      const std::vector<std::pair<Slic3r::Polygon, float>> &height);
  /// P15.11: builds the resolved print config for a plate with the SAME merge
  /// sequence the slice worker uses (full_print_config defaults +
  /// restoreGenericEnumMaps + preset injection + plate overrides +
  /// normalize_fdm). Consumed by the drag-time sequential clearance preview so
  /// its clearance / skirt rules read exactly the values Print::apply would.
  static Slic3r::DynamicPrintConfig makeResolvedPlateConfig(
      const QHash<QString, QVariant> &mergedPreset,
      const Slic3r::DynamicPrintConfig *plateCfg);
  /// Builds the full multi-slot resolved print config for a plate via
  /// SliceConfigBuilder::buildSlicePrintConfig (filament slots, plate maps,
  /// bedShape_ fallback, and mixed-filament overlay). Optional overrides allow
  /// callers with live ConfigViewModel state (e.g. SliceDoctorController) to
  /// evaluate unsynced edits while keeping all plate/bed inputs identical to
  /// real slicing.
  Slic3r::DynamicPrintConfig makeResolvedFullPlateConfig(
      int plateIndex,
      const QHash<QString, QVariant> *mergedOverride = nullptr,
      const QStringList *slotNamesOverride = nullptr,
      const QList<QHash<QString, QVariant>> *slotValuesOverride = nullptr,
      const QStringList *slotColoursOverride = nullptr,
      const QHash<QString, QVariant> *mixedFilamentOverride = nullptr) const;

  /// B1 plate-switch gate: mirrors upstream
  /// BackgroundSlicingProcess::can_switch_print (BackgroundSlicingProcess.cpp:
  /// 140-155), which refuses only while a slice is RUNNING. Consumed by
  /// EditorViewModel::setCurrentPlateIndex before any state mutation.
  Q_INVOKABLE bool canSwitchPlate() const;

  int progress() const;
  bool slicing() const;
  QString statusLabel() const;
  QString outputPath() const;
  /// Acquire before dispatching a path-only reader. Imported files have no owner.
  std::shared_ptr<const OWzx::SliceOutput> retainOutput(const QString &path) const;
  QString estimatedTimeLabel() const;
  QString resultWeightLabel() const;
  QString resultPlateLabel() const;
  int resultPlateIndex() const;
  /// Filament usage length, aligned with upstream SliceInfoPanel filament used.
  QString resultFilamentLabel() const;
  /// Sliced layer count.
  int resultLayerCount() const;
  /// Estimated print cost, aligned with upstream PrintEstimatedStatistics.
  QString resultCostLabel() const;
  /// Total filament length in millimeters, used by average speed calculations.
  double resultTotalFilamentMm() const;

  /// Per-plate result accessors
  /// Current indices of the active request's plates, sorted and excluding
  /// removed plates and cache hits. Available from the first slicingChanged.
  QList<int> activeSlicePlateIndices() const;
  Q_INVOKABLE bool hasPlateResult(int plateIndex) const;
  Q_INVOKABLE QString plateEstimatedTime(int plateIndex) const;
  Q_INVOKABLE QString plateWeight(int plateIndex) const;
  Q_INVOKABLE QString plateFilament(int plateIndex) const;
  Q_INVOKABLE QString plateCost(int plateIndex) const;
  Q_INVOKABLE int plateLayerCount(int plateIndex) const;
  Q_INVOKABLE QString plateOutputPath(int plateIndex) const;
  quint64 plateResultId(int plateIndex) const;
  Q_INVOKABLE int plateResultSource(int plateIndex) const;
  Q_INVOKABLE bool activatePlateResult(int plateIndex);
  /// Batch 4A (slice_info): the per-plate slice_info capture (null when the
  /// plate has no real slice result — mock slices / previous-G-code loads
  /// without processor statistics). Read by the .gcode.3mf export callers.
  std::shared_ptr<const OWzx::PlateSliceExportInfo> plateSliceInfo(
      int plateIndex) const;
  /// Batch 4A (slice_info): all captured per-plate slice infos keyed by plate
  /// index (only plates with a capture). Consumed by the .gcode.3mf export
  /// callers (EditorViewModel / CliRunner) to hand the export payload its
  /// slice_info.config data.
  QMap<int, OWzx::PlateSliceExportInfo> plateSliceInfos() const;
  QString plateExtruderLengthLabel(int plateIndex, int extruderId) const;
  QString plateExtruderWeightLabel(int plateIndex, int extruderId) const;

  void setPreSliceHook(std::function<void()> hook) { preSliceHook_ = std::move(hook); }
  Q_INVOKABLE void startSlice(const QString &projectName);
  enum class Origin { Manual, Automatic };
  void startCurrentPlate(const OWzx::CalibrationMaterial &material, Origin origin = Origin::Manual);
  // The request is released before sliceFinished, so keep its origin through publication.
  bool automaticSlice() const;
  QVariantMap sliceActivity() const;
  // Only foreground requests reserve the editor. Background jobs own isolated
  // snapshots and are invalidated by the same edits that retire their output.
  bool blocksEditing() const { return slicing() && !automaticSlice(); }
  bool canAdoptAutomaticSlice(int plateIndex) const;
  bool adoptAutomaticSlice(int plateIndex);
  bool detachAutomaticSlice();
  bool calibrationArmed() const { return calibConfig_.mode != 0; }
  /// PA pattern auto-split dispatch (upstream Plater::_calib_pa_pattern
  /// creates one plate per arrangement bed, Plater.cpp:17059-17077): slices
  /// every listed plate with the armed calibration params and the STABLE
  /// logical-bed assignment the caller planned (one arrangement per run -
  /// plate jobs never re-arrange). Unlike the Slice-All batch path this
  /// KEEPS calibConfig_, and per-plate completion/failure uses the batch
  /// signals (plateSliceCompleted / plateSliceFailed / sliceAllCompleted).
  /// A failed or cancelled calibration run leaves NO per-plate results: the
  /// sweep is one unit and a half set is never exportable. Dropping any
  /// requested plate (unprintable) or a plan that does not cover the plate
  /// list fails the dispatch closed.
  void startCalibrationPlates(const QList<int> &plateIndices,
                              const OWzx::CalibrationMaterial &material,
                              const OWzx::PaPatternPlan &patternPlan);
  Q_INVOKABLE void startSlicePlate(int plateIndex);
  /// Reuse valid results and slice pending plates with bounded concurrency.
  Q_INVOKABLE bool startSliceAllPlates(const QList<int> &plateIndices);
  quint64 sliceGeneration() const { return sliceGeneration_; }
  Q_INVOKABLE void cancelSlice();
  /// Phase 239 (ENGN-03): cancels an in-flight G-code export (the copy runs on
  /// a QtConcurrent worker). Mirrors cancelSlice's flag semantics -- the worker
  /// aborts at the next chunk boundary and reports exportFailed("...cancelled").
  Q_INVOKABLE void cancelExport();
  /// G-13 followup (E2E timing): true while an async G-code export worker is
  /// still running -- requestExportAllGCode refuses when this is set, so
  /// tests/back-to-back callers must wait for it to clear.
  Q_INVOKABLE bool exportBusy() const { return exportActive_; }
  bool exportCancelling() const { return activeExportCancelFlag_ && activeExportCancelFlag_->load(); }
  Q_INVOKABLE bool loadGCodeFromPrevious(const QString &gcodeFilePath);
  Q_INVOKABLE QString defaultExportGCodeFileName(int plateIndex = -1) const;
  Q_INVOKABLE bool exportGCodeToPath(const QString &targetPath);
  bool exportNewGCodeToPath(const QString &targetPath);
  using ExportCompletion = std::function<void(bool, const QString &)>;
  bool exportNewPlateGCodeToPath(int plateIndex, const QString &targetPath,
                                 std::function<bool()> authorized = {}, ExportCompletion done = {});
  QString exportBlockReason(int plateIndex) const;
  Q_INVOKABLE bool exportPlateGCodeToPath(int plateIndex, const QString &targetPath);
  Q_INVOKABLE bool exportAllPlateGCodeToDirectory(const QString &directoryPath, const QString &baseName = QString(),
      const QStringList &approvedPaths = QStringList());
  Q_INVOKABLE void clearResults();
  /// Invalidate slice results and preview cache for one plate (targetPlateIndex >= 0)
  /// or all plates (targetPlateIndex < 0) while preserving persistent Slic3r::Print
  /// instances so Print::apply can reuse unchanged engine steps on reslice.
  Q_INVOKABLE void invalidateResultsPreservePrints(int targetPlateIndex = -1);

  /// Timelines belong to successfully published results. Reordering a plate
  /// keeps its profile, and invalidating a result also removes its profile.
  std::vector<SliceStepTiming> sliceStepTimeline() const;
  std::vector<SliceStepTiming> plateStepTimeline(int plateIndex) const;

  /// P1 (preview direct hand-off): the structured result of the most recent
  /// SUCCESSFUL slice (startSlice) or previous-G-code reuse
  /// (loadGCodeFromPrevious), delivered to the GUI thread through the same
  /// queued-invokeMethod completion chain that emits sliceFinished. Upstream
  /// GCodeViewer::load_as_gcode consumes exactly this object directly
  /// (GCodeViewer.hpp:186 load_as_gcode(const GCodeProcessorResult&, ...))
  /// instead of re-parsing the exported text -- this accessor gives the Qt6
  /// PreviewViewModel the same entry point. `resultId` (optional out) is a
  /// monotonically increasing id so consumers can distinguish a fresh result
  /// from one they already consumed. Null after releaseProcessorResult() or
  /// when no valid slice finished.
  std::shared_ptr<const Slic3r::GCodeProcessorResult> activeProcessorResult(
      quint64 *resultId = nullptr) const;
  /// P1: drops the stored result payload (the id keeps increasing). The
  /// consumer calls this after building its preview state so the ~40 MB moves
  /// vector is not kept duplicated next to the preview's own segment store
  /// (spec item: "构建完成后及时释放 result，评估与既有预览数据的重复存储").
  void releaseProcessorResult();

  /// Phase B: immutable off-thread preview render packages and per-plate LRU
  /// cache. Slice workers build PreviewRenderPackage off the GUI thread and
  /// release the raw GCodeProcessorResult moves vector immediately on the
  /// worker thread; PreviewViewModel adopts the cached package in O(1).
  quint64 currentResultId() const { return processorResultId_; }
  OWzx::PlatePreviewCache::LookupResult cachedPreviewPackage(
      const QString &gcodePath, quint64 *resultId = nullptr);
  bool hasCachedPreviewPackage(const QString &gcodePath) const;
  void cachePreviewPackage(const QString &gcodePath,
                           int plateResultKey,
                           std::shared_ptr<const OWzx::PreviewRenderPackage> package);
  void cachePreviewSourceIndex(const std::shared_ptr<const OWzx::PreviewRenderPackage> &package,
                               std::shared_ptr<const OWzx::PreviewSourceIndex> sourceIndex);
  void setPreferredPreviewPackOptions(const OWzx::PreviewPackOptions &options);
  void setBuildPreviewPackageEnabled(bool enabled);
  Q_INVOKABLE qint64 previewCacheHitCount() const;
  Q_INVOKABLE qint64 previewCacheMissCount() const;
  Q_INVOKABLE int previewCacheEntryCount() const;
  size_t previewCacheMemoryBytes() const;
  void setPreviewCacheMaxMemoryBytes(size_t bytes);
  void setPreviewCacheMaxEntries(int count);

  /// Inject merged preset config before startSlice(), aligned with upstream PresetBundle::full_fff_config.
  /// Values come from the current user-selected printer, filament, and print presets.
  void setMergedPresetConfig(const QHash<QString, QVariant> &config);
  /// C6/P1: the plater's filament slots (slot 0 first). At slice time every
  /// per-filament vector option is rebuilt from the slot presets, and
  /// filament_colour / filament_settings_id from the slot colours / names
  /// (upstream PresetBundle::full_fff_config). With fewer than two slots the
  /// merged single-filament config is used unchanged.
  void setFilamentSlots(const QStringList &presetNames,
                        const QList<QHash<QString, QVariant>> &presetValues,
                        const QStringList &colours);

  /// v2.5.3 B4 (混色): the 7 project-level mixed-filament keys
  /// (filament_is_mixed / filament_mixed_components / ... as QStringList
  /// columns, bools as "0"/"1"). Rides the slice-config snapshot into
  /// buildSlicePrintConfig, which writes them as typed engine vectors sized
  /// to the slot count (upstream full_fff_config applies project_config).
  void setMixedFilamentConfig(const QHash<QString, QVariant> &mixedConfig);

  /// Bed boundary in millimeters for the engine's printable_area.
  void setBedShape(const QVector<QPointF> &pointsMm);

  /// v2.7 P1: set calibration params, aligned with upstream Print::set_calib_params.
  /// Called before startSlice(); the worker injects params after print.apply() and before process().
  /// GCode::do_export then generates calibration G-code for supported calibration modes.
  /// mode=0 means normal slicing.
  /// AU-slicedata: when set, plate slices try Print::load_cached_data
  /// (<dir>/<plate+1>) first and generate toolpaths from the cached layers
  /// (upstream OrcaSlicer.cpp load_slicedata); any failure falls back to a
  /// normal slice. Empty = disabled.
  void setLoadCachedDataDir(const QString &dir) { m_loadCachedDataDir = dir; }
  /// AU-slicedata: export one plate's sliced layers as cached_data JSON
  /// (upstream Print::export_cached_data) from its persistent Print slot.
  /// GUI-thread only, after that plate's slice completed.
  bool exportPlateCachedData(int plateIndex, const QString &dir, QString &error);

  void setCalibParams(int mode, double start, double end, double step,
                      bool printNumbers = false, int testModel = 0,
                      double freqStartX = 0.0, double freqEndX = 0.0,
                      double freqStartY = 0.0, double freqEndY = 0.0,
                      const QString &shaperType = QString(), bool nozzleBasedResize = true,
                      double vfaLayerHeight = 0, const QList<double> &speeds = {},
                      const QList<double> &accelerations = {});

  /// PA pattern planning: the stable logical-bed assignment (which
  /// speed x acceleration combination goes on which plate, at which position)
  /// under the resolved job config. `plates == 0` = at least one pattern
  /// cannot be placed on any bed; `plates == 1` = the historical
  /// single-plate run. Pure read on the merged presets: same footprint +
  /// arrangement the slice worker would apply, never touches presets or the
  /// project. CalibrationService plans once per run and passes the result
  /// back to startCalibrationPlates.
  OWzx::PaPatternPlan planCalibrationPatternPlates(const Slic3r::Calib_Params &params,
                                                   const OWzx::CalibrationMaterial &material) const;

  /// v2.8 W3: inject AppSettingsService for persisted bed size lookup.
  void setAppSettings(AppSettingsService *appSettings) { appSettings_ = appSettings; }

  void clearPlateResults();
  void removePlateResult(int plateIndex);

private:
  /// B3: keep the PartPlate domain validity flag in sync with this service's
  /// per-plate result store so the PartPlateList aggregate gates (upstream
  /// is_all_slice_results_valid family, PartPlate.cpp:4989-5044) see the same
  /// truth the export paths act on.
  void setDomainResultValid(int plateIndex, bool valid);
  void setAllDomainResultsValid(bool valid);

signals:
  void stateChanged();
  void progressChanged();
  void slicingChanged();
  void sliceAdopted();
  void sliceCancelRequested();
  void progressUpdated(int percent, const QString &label);
  void resultChanged();
  /// Phase 196 (FEAT-01): emitted when sliceState_ changes (Idle/Slicing/
  /// Exporting/Completed/Cancelled/Error). SliceProgress.qml binds this to
  /// render Cancelled/Error-specific UI.
  void sliceStateChanged();
  /// Active preview only. Also emitted on dispatch and plate activation.
  void sliceResultCleared();
  /// Explicit invalidation, even if a worker has not published a result yet.
  /// A non-negative key identifies one plate. -1 resets all plates.
  void sliceResultsInvalidated(int printIndex);
  void sliceFinished(const QString &estimatedTime);
  void plateSliceCompleted(int plateIndex, const QString &gcodePath);
  /// One engine error per failed plate, for single and batch model slices.
  /// Keep the stable key and request identity across direct slot re-entry.
  void plateSliceFailed(int plateIndex, const QString &message, int printIndex, quint64 generation);
  void sliceAllCompleted(int succeededCount, int failedCount);
  /// Phase 100 (WTREAD-01): delivers the captured-by-value wipe-tower geometry
  /// to the GUI thread. Emitted on the success branch of the sliceFinished
  /// queued-invokeMethod lambda (SliceService.cpp worker). When valid is false
  /// (single-material / enable_prime_tower off), receivers must gate to
  /// showWipeTower=false (WTREAD-02).
  void wipeTowerGeometryReady(const WipeTowerGeometry &geometry);
  /// Phase 108 (FMAP-01): delivers the captured-by-value filament-map
  /// auto-recommendation to the GUI thread. Emitted on the success branch of
  /// the sliceFinished queued-invokeMethod lambda (SliceService.cpp worker),
  /// on the SAME gate as wipeTowerGeometryReady (cancel/error branches do NOT
  /// emit). When result.valid is false (user picked Manual, so no auto-map was
  /// computed by the engine), receivers must not surface an auto recommendation.
  void filamentMapReady(const FilamentMapResult &result);
  /// P15.11: delivers the post-validate sequential clearance streams. Invalid
  /// payloads clear stale geometry after non-ByObject/no-collision slices.
  void sequentialPrintClearanceReady(const SequentialPrintClearance &clearance);
  void sliceFailed(const QString &message);
  /// Phase 239 (ENGN-03): emitted after a slice SUCCEEDS when Print::validate
  /// reported a non-fatal warning (upstream fills the `warning` out-param,
  /// Print.cpp:1063 / layered_print_cleareance_valid Print.cpp:930-934, and
  /// the GUI shows it as a notification without aborting, Plater.cpp:13749).
  /// Empty messages are never emitted; errors still go through sliceFailed.
  void validateWarning(const QString &message, const QString &source = {});
  /// Engine per-step slicing warning (empty layers, floating regions, ...);
  /// serious = upstream SeriousWarningNotificationLevel.
  void sliceStepWarning(const QString &message, bool serious);
  /// Once per job boundary, including a batch that publishes multiple files.
  void exportingChanged();
  void exportStarted(const QString &stage);
  void batchGcodeOverwriteRequested(const QString &directory, const QString &baseName, const QStringList &files);
  void exportFinished(const QString &filePath);
  void exportFailed(const QString &message);

private:
  ProjectService *projectService_ = nullptr;
  /// PLATE-PRINT-LIFECYCLE (batch 2): GUI-thread-exclusive container of IDLE
  /// persistent slots keyed by the plate's stable printIndex. A slot being
  /// processed by a slice worker is NOT in this map (single-ownership
  /// handoff -- see the PersistentSlice note above). Released per plate when
  /// ProjectService::plateRemoved fires, reconciled against the live
  /// plate set at each startSlice, and dropped wholesale by clearResults /
  /// clearPlateResults (project-scoped resets are conservative full rebuilds).
  std::map<int, std::shared_ptr<PersistentSlice>> persistentSlices_;
  qint64 persistentSliceReuseCount_ = 0;
  qint64 persistentSliceRebuildCount_ = 0;
  int progress_ = 0;
  State sliceState_ = State::Idle;
  QString statusLabel_ = QStringLiteral("Waiting to slice");
  // Active output, statistics and per-plate exports all read plateResults_.
  int activeResultKey_ = -1;
  int lastProfileKey_ = -1;
  struct SliceRequest;
  std::shared_ptr<SliceRequest> activeRequest_;
  // Advance on dispatch and project-wide resets. A direct signal handler
  // may reset the project or start another job before publication returns.
  quint64 sliceGeneration_ = 0;
  quint64 automaticGeneration_ = 0;
  QVector<QFuture<void>> sliceFutures_;
  QFuture<SliceOutcome> lastSliceOutcome_;
  int lastOutcomeKey_ = -1;
  /// Phase 239 (ENGN-03): cancel flag for the QtConcurrent export worker
  /// (exportSourceToPath / exportAllPlateGCodeToDirectory). Null when idle.
  std::shared_ptr<std::atomic_bool> activeExportCancelFlag_;
  bool exportActive_ = false;
  quint64 exportGeneration_ = 0;
  QMap<QString, OWzx::SliceFileVersion> pendingBatchReplacements_;
  QFuture<void> exportAllFuture_;
  QFuture<void> exportCopyFuture_;
  /// P1 (preview direct hand-off): the last successful slice's structured
  /// result + its delivery id. GUI-thread-only (set/cleared inside the queued
  /// completion lambda / releaseProcessorResult), so no lock is needed.
  std::shared_ptr<Slic3r::GCodeProcessorResult> activeProcessorResult_;
  quint64 processorResultId_ = 0;

  // Phase B: per-plate immutable preview render package LRU cache and
  // preferred off-thread pre-pack options synced from PreviewViewModel.
  OWzx::PlatePreviewCache previewCache_;
  // Valid only during synchronous result delivery. A consumer can keep
  // drawing a package too large for admission without pinning it here.
  std::weak_ptr<const OWzx::PreviewRenderPackage> publishingPreview_;
  OWzx::PreviewPackOptions preferredPackOptions_ = OWzx::PreviewGeometryBuilder::defaultPrepackOptions();
  bool buildPreviewPackageEnabled_ = true;

  QMap<int, PlateSliceResult> plateResults_;
  QHash<QString, QVariant> mergedPresetConfig_; ///< Merged preset values injected from ConfigViewModel.
  QStringList filamentSlotNames_;
  QList<QHash<QString, QVariant>> filamentSlotValues_;
  QStringList filamentSlotColours_;
  /// v2.5.3 B4: project-level mixed-filament keys (see setMixedFilamentConfig).
  QHash<QString, QVariant> mixedFilamentConfig_;
  /// Bed shape in millimeters. Empty means using full_print_config defaults.
  /// SliceConfigBuilder resolves printable_area for both slicing and preview.
  QVector<QPointF> bedShape_;

  /// Calibration params set by setCalibParams. mode=0 means normal slicing.
  /// The worker injects these params after print.apply() so GCode::do_export uses calibration branches.
  struct CalibConfig
  {
    int mode = 0;        ///< CalibMode (0=None, 1=PA_Line, 5=Flow_Rate, 6=Temp_Tower)
    double start = 0.0;
    double end = 0.0;
    double step = 0.0;
    bool printNumbers = false;
    int testModel = 0;
    // Input-shaping sweep fields (Calib_Params::freqStartX/Y, freqEndX/Y,
    // shaper_type); consumed by the Calib_Input_shaping_* GCode branches.
    double freqStartX = 0.0;
    double freqEndX = 0.0;
    double freqStartY = 0.0;
    double freqEndY = 0.0;
    std::string shaperType;
    bool nozzleBasedResize = true;
    double vfaLayerHeight = 0;
    QList<double> speeds;
    QList<double> accelerations;
  } calibConfig_;
  QString m_loadCachedDataDir;  ///< AU-slicedata: --load-slicedata root (empty=off)

  /// App settings service for persisted bed size.
  AppSettingsService *appSettings_ = nullptr;
  std::function<void()> preSliceHook_;

  void startSliceJobs(const QList<int> &plateIndices, bool batch,
                      const OWzx::CalibrationMaterial &material = {},
                      bool keepCalibParams = false,
                      const OWzx::PaPatternPlan &patternPlan = {},
                      Origin origin = Origin::Manual, int reusedPlates = 0);
  /// GUI-thread snapshot of the per-plate config inputs for a calibration
  /// job (material override + resolved bed/preset/slot state). Shared by
  /// startSliceJobs and planCalibrationPatternPlates so planning cannot
  /// drift from the slice worker.
  void fillCalibrationConfigInputs(OWzx::SliceConfigInputs &inputs, int plateIndex,
                                   const OWzx::CalibrationMaterial &material,
                                   bool calibrationMode) const;
  void beginSlice(const std::shared_ptr<SliceRequest> &request, const QString &label);
  void publishSliceProgress(const std::shared_ptr<SliceRequest> &request);
  void completePlate(const std::shared_ptr<SliceRequest> &request, OWzx::SlicePlateJobOutput &out);
  void storePlateResult(SliceRequest &request, int plateIndex, OWzx::SlicePlateJobOutput &out);
  void failSliceStart(const QString &message);
  void resetResults(bool preservePrints);
  void invalidatePlateKey(int resultKey);
  void setActiveResultKey(int resultKey);
  int resultKeyForPlateIndex(int plateIndex) const;
  int plateIndexForResultKey(int resultKey) const;
  const PlateSliceResult *resultForPlateIndex(int plateIndex) const;
  const PlateSliceResult *activeResult() const;
  /// PLATE-PRINT-LIFECYCLE (batch 2): drops persistent slots whose stable
  /// printIndex no longer resolves to a live plate (safety net for plate
  /// pruning that bypasses the plateRemoved signal, e.g. deleteObject).
  void reconcilePersistentSlices();
  /// Releases the persistent slot of a deleted plate immediately (printIndex
  /// identities are never reused, so the entry could never re-validate).
  void releasePersistentSlice(int printIndex);
  void publishPlateArtifacts();
  void setExportStatus(State state, int progress, const QString &label);
  /// Phase 239 (ENGN-03): validates the source/target synchronously (so
  /// unsafe-target rejections stay immediate) then moves the chunked copy to a
  /// QtConcurrent worker with progress + cancel support (mirrors upstream
  /// BackgroundSlicingProcess running the export off the GUI thread).
  /// Returns true when the export STARTED; completion is reported through the
  /// exportFinished / exportFailed signals.
  bool exportSourceToPath(int plateIndex, const QString &targetPath, bool allowReplacement,
                          std::function<bool()> authorized = {}, ExportCompletion done = {});
  void queueExportProgress(quint64 generation, int percent, const QString &stage = {});
  QString exportBusyReason() const;
};
