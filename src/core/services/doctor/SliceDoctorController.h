#pragma once

// SliceDoctorController — 切片医生产品接线 (pre-slice health check +
// post-slice G-code audit). Advisory only: NOTHING here can fail, delay or
// block a slice, an export or a preview; findings never gate legitimate
// output, and nothing is uploaded anywhere (the only AI action is an
// explicit user-initiated chat message).
//
// Wiring (attach() from the composition root, one line):
//   * 切前 (pre-slice): when a slice job starts (SliceService::slicingChanged
//     -> true) the controller takes ONLY cheap handles on the GUI thread —
//     the engine's immutable, refcounted mesh pointers
//     (shared_ptr<const TriangleMesh>) plus per-(instance, volume) matrices,
//     zero vertex work — and the worker pool performs the single
//     materialization (vertex transform into 按盘坐标 plate-local world
//     space) and SlicePreflight::run, concurrently with — never blocking —
//     the slice worker. 大模型不阻塞 GUI, meshes are never copied twice.
//     Re-slicing an unchanged plate reuses the stored report (same per-plate
//     geometry signature + print identity + config fingerprint), so an
//     unchanged plate is never re-materialized.
//   * 切后 (post-slice): on plateSliceCompleted the controller audits the
//     produced G-code file on the worker (GCodeProcessAudit, read-only open,
//     pure statistics). The audit result NEVER blocks export/preview of the
//     slice result it inspected.
//   * 报告过期 / 换盘 / 重排 / 重新切片: reports are keyed per plate and
//     carry (platePrintIndex, geometrySignature, configFingerprint,
//     resultId). Reads re-validate per plate — identity first (重排/删除),
//     then the plate's own geometry signature, then the config fingerprint —
//     so a plate is NOT marked stale merely for being non-current (非当前盘
//     不误判过期), while any real edit invalidates the pre-slice report and a
//     re-slice supersedes the stored audit's resultId.
//     sliceResultCleared (user/project-initiated) and loadFinished drop
//     everything and invalidate in-flight workers through the epoch.
//   * Delivery: each completed cycle appends ONE "slice_report" card
//     (Before/After) to the OFFLINE SliceDoctorViewModel — never to the AI
//     conversation transcript. The store survives AI enable/disable and
//     conversation clears (职责拆分: reports are slice-domain state), and
//     the card renders fully OFFLINE; its "ask AI" button is the only
//     AI-backed action and rides the normal, explicitly user-initiated
//     chat path.
//   * Independent entry (各入口可独立使用): runPreflightNow() lets any
//     caller run the pre-slice health check for a plate without a photo,
//     without the AI backend, and without slicing. The photo-diagnosis flow
//     keeps its own slice_doctor confirmation card — the two entries never
//     depend on each other.

#include <QHash>
#include <QObject>
#include <QString>
#include <QVariantMap>

#include <functional>

#include "GCodeProcessAudit.h"
#include "SlicePreflight.h"

class AiViewModel;
class ConfigViewModel;
class ProjectService;
class SliceService;

namespace OWzx
{

class SliceDoctorController final : public QObject
{
  Q_OBJECT

public:
  /// Composition-root one-liner: constructs the controller (parent-owned)
  /// and wires the slice lifecycle signals. Returns the controller, never
  /// null (all services are required; the doctor view model is where the
  /// offline report cards land — attach() refuses nulls instead of
  /// publishing nowhere).
  static SliceDoctorController *attach(SliceService *slice,
                                       ProjectService *project,
                                       ConfigViewModel *config,
                                       AiViewModel *aiViewModel,
                                       QObject *parent);

  ~SliceDoctorController() override;

  /// Manual entry (独立入口): snapshot + preflight for one plate off the GUI
  /// thread, then publish the report card immediately (before-only; a later
  /// audit for the same plate publishes its own combined card). False when
  /// the plate is empty or already running a preflight, no doctor view
  /// model is wired, or a slice is in progress (the slice-start path owns
  /// that case).
  Q_INVOKABLE bool runPreflightNow(int plateIndex);

  // ── Test-only injection (same idiom as PhotoDiagnosisService's transport
  // hook): deterministic gating of the two worker stages without timing
  // waits. Null (default) runs the real module functions.
  using AuditFn = std::function<Doctor::FileAuditResult(
      const QString &gcodePath, const Doctor::AuditOptions &options)>;
  using PreflightFn = std::function<SlicePreflight::Report(
      const std::vector<SlicePreflight::PreflightObject> &objects,
      const SlicePreflight::ConfigSnapshot &config)>;
  void setAuditFunctionForTest(AuditFn fn) { m_auditFn = std::move(fn); }
  void setPreflightFunctionForTest(PreflightFn fn) { m_preflightFn = std::move(fn); }
  /// Test-only: drives the slice-start preflight stage without a live slice,
  /// so the failure-before-preflight ordering is reproducible deterministically.
  void startSliceStartPreflightForTest(int plateIndex);

signals:
  /// A "slice_report" card was handed to the SliceDoctorViewModel.
  /// Test observability.
  void reportPublished(int plateIndex, const QString &reportId);

private:
  explicit SliceDoctorController(SliceService *slice, ProjectService *project,
                                 ConfigViewModel *config,
                                 AiViewModel *aiViewModel, QObject *parent);

  // SliceStart: at slice start (or the test hook); Backfill: at completion
  // time for a job plate whose pre-slice section is missing/stale (多盘按
  // 本次任务盘口 — every sliced plate ends up with a before/after pair);
  // Manual: the independent user entry.
  enum class PreflightSource { SliceStart, Backfill, Manual };

  struct StoredReport
  {
    QVariantMap before;         ///< pre-slice section payload (empty = none)
    QVariantMap after;          ///< post-slice section payload (empty = none)
    int printIndex = -1;        ///< stable plate identity at capture time
                                ///< (ProjectService::platePrintIndex) — reorders
                                ///< and deletions invalidate through it
    quint64 resultId = 0;       ///< audit key (SliceService::plateResultId)
    QString gcodePath;          ///< audited file (supersede/reuse checks)
    QString failureNote;        ///< recorded plateSliceFailed of the open cycle
    bool published = false;     ///< a card was already emitted for this cycle
    bool manualPublished = false;
    bool auditWaiting = false;  ///< audit stored but held for an in-flight preflight
  };

  void startPreflight(int plateIndex, PreflightSource source);
  /// 结构性生命周期重置（新建/打开工程等）：清报告、清在途、推进 epoch
  /// 使在途 worker 完成回调失效。普通切片开场的 clear 信号不会调用它。
  void resetForStructuralChange();
  void startAudit(int plateIndex, const QString &gcodePath, quint64 resultId);
  /// Composes and hands over the card for the plate's current stored state.
  void publishCard(int plateIndex, const QString &source,
                   const QString &failureNote = QString());

  SliceService *m_slice = nullptr;
  ProjectService *m_project = nullptr;
  ConfigViewModel *m_config = nullptr;
  AiViewModel *m_ai = nullptr;

  QHash<int, StoredReport> m_reports;     ///< keyed by stable printIndex, never by display order
  QHash<int, quint64> m_preflightInFlight;
  quint64 m_nextPreflight = 0;
  /// Per-plate audit generation: a newer completion supersedes an in-flight
  /// audit — the late worker result is dropped through the token instead of
  /// overwriting or double-publishing (同盘重切竞态).
  QHash<int, int> m_auditGeneration;
  /// Bumped on every USER/project-initiated result wipe (sliceResultCleared
  /// while idle). SliceService's own begin/finish clears happen mid-cycle
  /// and must NOT drop the cycle's reports (beginSlice emits the signal
  /// right after slicingChanged, before the preflight even lands).
  quint64 m_epoch = 0;

  AuditFn m_auditFn;
  PreflightFn m_preflightFn;
};

} // namespace OWzx
