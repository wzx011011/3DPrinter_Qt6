// 5.2 Print Host batch B: the upload queue implementation.
#include "core/services/PrintHost/PrintHostUploadQueue.h"

#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <atomic>
#include <memory>
#include <utility>

namespace OWzx
{

PrintHostUploadQueue::PrintHostUploadQueue(QObject *parent)
    : QObject(parent)
{}

PrintHostUploadQueue::~PrintHostUploadQueue()
{
  // Drop the liveness flag first: the abort below completes asynchronously
  // and the terminal callbacks must not touch a destroyed queue.
  m_alive->store(false);
  if (m_activeHandle)
    m_activeHandle->cancel();
}

void PrintHostUploadQueue::setNetworkAccessManager(QNetworkAccessManager *nam)
{
  m_nam = nam;
}

PrintHostUploadQueue::Record *PrintHostUploadQueue::recordById(int jobId)
{
  for (Record &record : m_jobs)
    if (record.id == jobId)
      return &record;
  return nullptr;
}

const PrintHostUploadQueue::Record *PrintHostUploadQueue::recordById(int jobId) const
{
  for (const Record &record : m_jobs)
    if (record.id == jobId)
      return &record;
  return nullptr;
}

int PrintHostUploadQueue::enqueue(const PrintHostJob &job)
{
  Record record;
  record.id = m_nextId++;
  record.job = job;
  // The dialog row identity: the target file name and the host label
  // (upstream PrintHostQueueDialog columns). The remote target name wins --
  // a temp sliced source must not surface its temp name.
  record.filename = QFileInfo(job.upload.uploadPath.isEmpty()
                                  ? job.upload.sourcePath
                                  : job.upload.uploadPath)
                        .fileName();
  record.hostLabel = capabilities(job.hostType).displayLabel;
  const QFileInfo sourceInfo(job.upload.sourcePath);
  record.sizeBytes = sourceInfo.exists() ? sourceInfo.size() : qint64(0);
  m_jobs.push_back(record);

  emit jobEnqueued(record.id, record.filename, record.hostLabel, record.sizeBytes);
  emit jobsChanged();
  startNext();
  return record.id;
}

void PrintHostUploadQueue::startNext()
{
  if (m_activeId >= 0)
    return; // one upload in flight (upstream single-worker queue)
  if (m_nam == nullptr)
    m_nam = (m_ownedNam = std::make_unique<QNetworkAccessManager>()).get();

  int index = -1;
  for (int i = 0; i < m_jobs.size(); ++i) {
    if (m_jobs[i].state == JobState::New) {
      index = i;
      break;
    }
  }
  if (index < 0)
    return;

  Record &record = m_jobs[index];
  std::shared_ptr<PrintHostClient> client =
      createPrintHostClient(record.job.hostType, record.job.config);
  if (!client) {
    settle(index, JobState::Error,
           QObject::tr("Print host '%1' has no upload client implemented yet.")
               .arg(record.hostLabel));
    startNext();
    return;
  }

  m_activeId = record.id;
  m_activeClient = client;
  record.state = JobState::Progress;
  const int jobId = record.id;
  const auto upload = record.job.upload;
  const bool switchTab = upload.switchToDeviceTab;
  // Move the source from the history row into the callbacks for both network
  // stages. Aborts can finish after queue destruction, so check liveness first.
  const std::shared_ptr<std::atomic_bool> alive = m_alive;
  const auto indexOfJob = [this, jobId]() -> int {
    for (int i = 0; i < m_jobs.size(); ++i)
      if (m_jobs[i].id == jobId)
        return i;
    return -1;
  };
  const PrintHostUploadCallbacks callbacks{
      // progress
      [this, jobId, indexOfJob, alive](int percent) {
        if (!alive->load())
          return;
        const int index = indexOfJob();
        if (index >= 0 && m_jobs[index].progress != percent) {
          m_jobs[index].progress = percent;
          emit jobProgress(jobId, percent);
          emit jobsChanged();
        }
      },
      // finished
      [this, jobId, switchTab, indexOfJob, alive]() {
        if (!alive->load())
          return;
        const int index = indexOfJob();
        m_activeId = -1;
        m_activeHandle = nullptr;
        m_activeClient.reset();
        if (index >= 0) {
          removeSourceIfRequested(m_jobs[index]);
          m_jobs[index].progress = 100;
        }
        settle(index, JobState::Completed, QString());
        emit jobFinished(jobId, switchTab);
        startNext();
      },
      // error
      [this, jobId, indexOfJob, alive](const QString &error) {
        if (!alive->load())
          return;
        const int index = indexOfJob();
        m_activeId = -1;
        m_activeHandle = nullptr;
        m_activeClient.reset();
        if (index >= 0)
          removeSourceIfRequested(m_jobs[index]);
        settle(index, JobState::Error, error);
        startNext();
      },
      // cancelled
      [this, jobId, indexOfJob, alive]() {
        if (!alive->load())
          return;
        const int index = indexOfJob();
        m_activeId = -1;
        m_activeHandle = nullptr;
        m_activeClient.reset();
        if (index >= 0)
          removeSourceIfRequested(m_jobs[index]);
        settle(index, JobState::Cancelled, QString());
        startNext();
      },
      std::move(record.job.sourceOutput),
  };

  emit jobsChanged();
  PrintHostUploadHandle *handle = client->upload(m_nam, upload, callbacks);
  // If upload() settled synchronously (e.g. missing source, bad CA, or
  // empty apiKey), m_activeId has already been cleared or advanced to the
  // next queued job -- do not overwrite m_activeHandle with a stale handle.
  if (m_activeId != jobId)
    return;
  m_activeHandle = handle;
  // A cancel that raced ahead of the handle creation routes through the
  // already-cancelled flag; abort it now so the session ends.
  if (m_activeHandle && recordById(jobId)
      && recordById(jobId)->state == JobState::Cancelling)
    m_activeHandle->cancel();
}

void PrintHostUploadQueue::cancel(int jobId)
{
  Record *record = recordById(jobId);
  if (record == nullptr)
    return;
  if (record->id == m_activeId && m_activeHandle != nullptr) {
    if (record->state == JobState::Progress || record->state == JobState::New) {
      record->state = JobState::Cancelling;
      emit jobsChanged();
      m_activeHandle->cancel();
    }
    return;
  }
  if (record->state == JobState::New) {
    // Queued, not yet started: the cancel channel marks it immediately.
    const int index = [&]() {
      for (int i = 0; i < m_jobs.size(); ++i)
        if (m_jobs[i].id == jobId)
          return i;
      return -1;
    }();
    removeSourceIfRequested(*record);
    settle(index, JobState::Cancelled, QString());
  }
}

void PrintHostUploadQueue::settle(int index, JobState state, const QString &error)
{
  if (index < 0 || index >= m_jobs.size())
    return;
  Record &record = m_jobs[index];
  record.job.sourceOutput.reset(); // Cancelled before dispatch or unsupported host.
  record.state = state;
  record.error = error;
  if (state == JobState::Error)
    emit jobFailed(record.id, error);
  else if (state == JobState::Cancelled)
    emit jobCancelled(record.id);
  emit jobsChanged();
}

void PrintHostUploadQueue::removeSourceIfRequested(const Record &record)
{
  // remove_source (PrintHost.cpp): the temp sliced output is deleted when
  // the job settles if the caller requested it.
  if (record.job.upload.removeSource && !record.job.upload.sourcePath.isEmpty())
    QFile::remove(record.job.upload.sourcePath);
}

QVariantList PrintHostUploadQueue::jobs() const
{
  QVariantList rows;
  rows.reserve(m_jobs.size());
  for (const Record &record : m_jobs) {
    QVariantMap row;
    row.insert(QStringLiteral("id"), record.id);
    row.insert(QStringLiteral("progress"), record.progress);
    row.insert(QStringLiteral("status"), int(record.state));
    row.insert(QStringLiteral("host"), record.hostLabel);
    row.insert(QStringLiteral("sizeBytes"), record.sizeBytes);
    row.insert(QStringLiteral("filename"), record.filename);
    row.insert(QStringLiteral("error"), record.error);
    row.insert(QStringLiteral("cancellable"),
               record.state == JobState::New || record.state == JobState::Progress);
    rows.append(row);
  }
  return rows;
}

bool PrintHostUploadQueue::hasActiveJobs() const
{
  for (const Record &record : m_jobs) {
    if (record.state == JobState::New || record.state == JobState::Progress
        || record.state == JobState::Cancelling)
      return true;
  }
  return false;
}

} // namespace OWzx
