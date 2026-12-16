#pragma once

#include <QObject>
#include <QJsonObject>
#include <QString>
#include <QVariant>
#include <QVariantMap>
#include <functional>
#include <memory>

class QLockFile;
class QTimer;

/// Periodic auto-save / crash recovery for the active project.
///
/// Stores recovery snapshots under a configurable root directory
/// (default QStandardPaths::AppDataLocation + "/recovery/"). Each writer
/// owns a locked session subdirectory until cleanup or process exit. A session
/// marker file (session.json: PID, timestamp, original project path,
/// recovery .3mf path) is maintained; when a snapshot was written and the
/// process later exits uncleanly, the next instance detects the pending
/// recovery and exposes it for the crash-recovery dialog.
///
/// The capture itself is dispatched asynchronously (CaptureFn writes on a
/// worker through the project's async .3mf snapshot path) so the GUI thread
/// never blocks on XML serialization / zip compression; this class only
/// finalizes the finished snapshot with an atomic rename and then records
/// the session marker. The user's dirty flag and current project path are
/// never touched.
class AutoSaveService : public QObject
{
  Q_OBJECT
public:
  using ProjectActiveFn = std::function<bool()>; ///< dirty project with objects
  /// Dispatch an asynchronous write of the project to destPath. Returns true
  /// when the job was dispatched (the completion MUST then be reported
  /// through onCaptureFinished with the same path).
  using CaptureFn = std::function<bool(const QString &destPath)>;
  /// Report the actual load outcome, either immediately or after the worker
  /// has installed the recovered project on the service's thread.
  using RestoreDone = std::function<void(bool success)>;
  using RestoreFn = std::function<void(const QString &, RestoreDone)>;
  using OriginalProjectFn = std::function<QString()>; ///< current project path

  explicit AutoSaveService(const QString &recoveryDir,
                           int intervalSec = 120,
                           const ProjectActiveFn &projectActive = nullptr,
                           const CaptureFn &capture = nullptr,
                           const RestoreFn &restore = nullptr,
                           const OriginalProjectFn &originalProject = nullptr,
                           QObject *parent = nullptr);
  ~AutoSaveService() override;

  void start();
  void stop();
  /// Capture the active project (only when the project is dirty and has
  /// objects). Never blocks the GUI thread: the periodic trigger comes from
  /// a QTimer and the heavy write runs on the capture's own worker.
  void requestCapture();
  /// Completion bridge for the dispatched capture (wired to the project
  /// service's snapshotFinished). Ignored for foreign paths.
  void onCaptureFinished(bool success, const QString &filePath);
  /// Detect a pending recovery from a prior unclean exit.
  void checkPendingRecovery();
  bool hasPendingRecovery() const;
  QVariant recoveryProjectSummary() const;
  /// Restore the pending recovery .3mf (project stays untitled/dirty;
  /// the user chooses where to save). Transfer the marker to this process on success
  /// so another crash before the next timer still offers the snapshot.
  void restorePendingRecovery();
  /// Discard the pending recovery and clean the recovery files.
  void discardPendingRecovery();
  /// Retire only a draft owned by this document on successful save,
  /// document replacement or clean exit. Pending restores stay protected.
  void removeSession();

  bool isRecoveryPath(const QString &path) const;
  /// Selected session directory, or the legacy root before selection.
  QString recoveryDir() const { return m_recoveryDir; }
  QString sessionFilePath() const;
  QString recoveryFilePath() const;

signals:
  void crashRecoveryAvailable();

private:
  void writeSessionMarker(QJsonObject marker);
  bool startSession();
  void releaseSession();
  QString m_root;
  QString m_recoveryDir;
  std::unique_ptr<QLockFile> m_lock;
  int m_intervalSec = 120;
  ProjectActiveFn m_projectActive;
  CaptureFn m_capture;
  RestoreFn m_restore;
  OriginalProjectFn m_originalProject;
  bool m_ownsSnapshot = false;
  bool m_hasPendingRecovery = false;
  bool m_restoreInFlight = false;
  quint64 m_restoreGeneration = 0;
  QJsonObject m_pendingMarker;
  bool m_captureInFlight = false;
  bool m_retireAfterCapture = false;
  QString m_pendingCapturePath;
  QTimer *m_timer = nullptr;
};
