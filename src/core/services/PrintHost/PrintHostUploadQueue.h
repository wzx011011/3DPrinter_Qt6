#pragma once

// 5.2 Print Host batch B: the async upload queue.
//
// Upstream anchor: PrintHostJobQueue (Utils/PrintHost.cpp:228-512) -- a
// background FIFO worker with a cancel channel. The Qt port runs the same
// sequential (one upload in flight) discipline over the async clients: an
// enqueue starts immediately when idle, otherwise waits its turn; a cancel
// aborts the ACTIVE upload through its session handle (Cancelling ->
// Cancelled) and marks a not-yet-started job Cancelled immediately. The
// five states mirror the upstream queue dialog's status machine (New /
// Progress / Error / Cancelling / Cancelled / Completed). When a job
// settles with removeSource set, its source file is deleted
// (remove_source, PrintHost.cpp) -- the temp sliced output never lingers.
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariantList>
#include <QVector>
#include <atomic>
#include <memory>

#include "core/services/PrintHost/PrintHostClient.h"

class QNetworkAccessManager;

namespace OWzx
{

class PrintHostUploadQueue final : public QObject
{
  Q_OBJECT
public:
  // Mirror of the upstream PrintHostQueueDialog state machine
  // (PrintHostDialogs.hpp NEW -> PROGRESS / ERROR / CANCELLING / CANCELLED
  // / COMPLETED).
  enum class JobState : int
  {
    New = 0,
    Progress = 1,
    Error = 2,
    Cancelling = 3,
    Cancelled = 4,
    Completed = 5,
  };
  Q_ENUM(JobState)

  explicit PrintHostUploadQueue(QObject *parent = nullptr);
  ~PrintHostUploadQueue() override;

  // Test seam: inject a NAM (otherwise the queue owns a default one).
  void setNetworkAccessManager(QNetworkAccessManager *nam);

  // Assigns a monotonic job id, appends the job and starts it immediately
  // when no upload is in flight (upstream FIFO discipline). Returns the id.
  int enqueue(const PrintHostJob &job);
  // Cancels an ACTIVE job through its session handle (state Cancelling)
  // or marks a queued-not-yet-started job Cancelled immediately (the
  // upstream cancel-channel semantics).
  void cancel(int jobId);

  QVariantList jobs() const;
  bool hasActiveJobs() const;
  int jobCount() const { return int(m_jobs.size()); }

signals:
  void jobEnqueued(int id, const QString &filename, const QString &host,
                   qint64 sizeBytes);
  void jobProgress(int id, int percent);
  void jobCancelled(int id);
  void jobFailed(int id, const QString &message);
  // `switchToDeviceTab` rides the job (upstream perform_job's
  // switch_to_device_tab).
  void jobFinished(int id, bool switchToDeviceTab);
  void jobsChanged();

private:
  struct Record
  {
    int id = -1;
    PrintHostJob job;
    JobState state = JobState::New;
    int progress = 0;
    QString error;
    QString filename;
    QString hostLabel;
    qint64 sizeBytes = 0;
  };

  void startNext();
  void settle(int index, JobState state, const QString &error);
  void removeSourceIfRequested(const Record &record);
  Record *recordById(int jobId);
  const Record *recordById(int jobId) const;

  QNetworkAccessManager *m_nam = nullptr;      // injected or owned
  std::unique_ptr<QNetworkAccessManager> m_ownedNam;
  QVector<Record> m_jobs;
  int m_nextId = 1;
  int m_activeId = -1;                          // -1 when idle
  QPointer<PrintHostUploadHandle> m_activeHandle;
  // The active session's client: an upload touches the client across BOTH
  // async stages, so shared ownership keeps it alive until the terminal
  // callback cleared it.
  std::shared_ptr<PrintHostClient> m_activeClient;
  // Liveness flag the upload callbacks share: an abort issued in the dtor
  // completes asynchronously, so the terminal callbacks must never touch a
  // destroyed queue.
  std::shared_ptr<std::atomic_bool> m_alive =
      std::make_shared<std::atomic_bool>(true);
};

} // namespace OWzx
