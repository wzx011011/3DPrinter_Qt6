#include "AutoSaveService.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QPointer>
#include <QLockFile>
#include <QTemporaryDir>
#include <QSaveFile>
#include <QStandardPaths>
#include <QTimer>

#include <cerrno>
#include <cstdio>

#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <signal.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace
{
bool pidRunning(qint64 pid)
{
  if (pid <= 0)
    return false;
  if (pid == QCoreApplication::applicationPid())
    return true;
#ifdef Q_OS_WIN
  const HANDLE handle =
      ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
  if (!handle)
    return ::GetLastError() == ERROR_ACCESS_DENIED; // not ours to judge
  DWORD exitCode = 0;
  bool running = true;
  if (::GetExitCodeProcess(handle, &exitCode))
    running = exitCode == STILL_ACTIVE;
  ::CloseHandle(handle);
  return running;
#else
  if (::kill(static_cast<pid_t>(pid), 0) == 0)
    return true;
  return errno == EPERM; // alive, owned by someone else
#endif
}

/// Atomic replace: rename(2) overwrites the destination in one step, while
/// QFile::rename refuses to clobber an existing file (the recovery snapshot
/// IS overwritten on every auto-save round).
bool atomicReplace(const QString &from, const QString &to)
{
#ifdef Q_OS_WIN
  return ::MoveFileExW(reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(from).utf16()),
                       reinterpret_cast<const wchar_t *>(QDir::toNativeSeparators(to).utf16()),
                       MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)
      != 0;
#else
  const QByteArray src = QFile::encodeName(from);
  const QByteArray dst = QFile::encodeName(to);
  return ::rename(src.constData(), dst.constData()) == 0;
#endif
}
} // namespace

AutoSaveService::AutoSaveService(const QString &recoveryDir,
                                 int intervalSec,
                                 const ProjectActiveFn &projectActive,
                                 const CaptureFn &capture,
                                 const RestoreFn &restore,
                                 const OriginalProjectFn &originalProject,
                                 QObject *parent)
    : QObject(parent)
{
  QString recoveryDirValue = recoveryDir;
  if (recoveryDirValue.isEmpty())
  {
    const QString base =
        QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    recoveryDirValue = base + QStringLiteral("/recovery");
  }
  while (recoveryDirValue.endsWith(QLatin1Char('/')))
    recoveryDirValue.chop(1);
  m_root = QDir(recoveryDirValue).absolutePath();
  m_recoveryDir = m_root;
  m_intervalSec = qMax(1, intervalSec);
  m_projectActive = projectActive;
  m_capture = capture;
  m_restore = restore;
  m_originalProject = originalProject;
  m_timer = new QTimer(this);
  QObject::connect(m_timer, &QTimer::timeout, this,
                   [this]() { requestCapture(); });
}

AutoSaveService::~AutoSaveService()
{
  releaseSession();
}

static std::unique_ptr<QLockFile> claimSession(const QString &dir)
{
  auto lock = std::make_unique<QLockFile>(QDir(dir).filePath(QStringLiteral("owner.lock")));
  lock->setStaleLockTime(0); // Long-running instances never expire by age.
  if (!lock->tryLock(0))
    return {};
  return lock;
}

bool AutoSaveService::startSession()
{
  if (m_lock)
    return true;
  if (!QDir().mkpath(m_root))
    return false;
  QTemporaryDir session(QDir(m_root).filePath(QStringLiteral("session-XXXXXX")));
  if (!session.isValid())
    return false;
  m_lock = claimSession(session.path());
  if (!m_lock)
    return false;
  session.setAutoRemove(false);
  m_recoveryDir = session.path();
  return true;
}

void AutoSaveService::releaseSession()
{
  m_lock.reset();
  // Never recursively remove a recovery directory. It may contain a draft.
  if (m_recoveryDir != m_root)
    QDir(m_root).rmdir(QFileInfo(m_recoveryDir).fileName());
  m_recoveryDir = m_root;
}

bool AutoSaveService::isRecoveryPath(const QString &path) const
{
  const QFileInfo target(path);
  if (target.fileName().compare(QStringLiteral("recovery_latest.3mf"), Qt::CaseInsensitive) != 0)
    return false;
  const QDir dir = target.absoluteDir();
  return dir == QDir(m_root) || (dir.dirName().startsWith(QStringLiteral("session-"))
                                  && QFileInfo(dir.absolutePath()).absoluteDir() == QDir(m_root));
}

void AutoSaveService::start()
{
  QDir().mkpath(m_recoveryDir);
  m_timer->start(m_intervalSec * 1000);
}

void AutoSaveService::stop()
{
  m_timer->stop();
}

void AutoSaveService::requestCapture()
{
  if (m_captureInFlight || m_hasPendingRecovery)
    return; // never overwrite an unresolved recovery snapshot
  // The active check can publish a pending dirty transition synchronously.
  // Recheck ownership before reserving the single writer.
  if (!m_projectActive || !m_projectActive() || m_captureInFlight || m_hasPendingRecovery)
    return;
  if (!startSession())
    return;
  // The capture writes to the .tmp sibling; this class atomically promotes
  // it once the writer reports success, so a torn write can never be
  // mistaken for a recoverable project.
  const QString tmpPath = recoveryFilePath() + QStringLiteral(".tmp");
  QFile::remove(tmpPath);
  m_captureInFlight = true;
  m_pendingCapturePath = tmpPath;
  if (!m_capture || !m_capture(tmpPath))
  {
    // Dispatch refused (busy save / no model): retry on the next tick.
    m_captureInFlight = false;
    m_pendingCapturePath.clear();
    QFile::remove(tmpPath);
    if (m_retireAfterCapture) {
      m_retireAfterCapture = false;
      releaseSession();
    }
  }
}

void AutoSaveService::onCaptureFinished(bool success, const QString &filePath)
{
  if (!m_captureInFlight || filePath != m_pendingCapturePath)
    return; // foreign snapshot (manual save / auto-backup) — not ours
  // The writer can finish in the event turn of an undo. Revalidate before
  // promotion, while removeSession() still knows the directory is in use.
  if (success && !m_retireAfterCapture && !m_projectActive())
    success = false;
  m_captureInFlight = false;
  m_pendingCapturePath.clear();
  if (m_retireAfterCapture) {
    m_retireAfterCapture = false;
    QFile::remove(filePath);
    releaseSession();
    return;
  }
  if (!success)
  {
    QFile::remove(filePath);
    return;
  }
  if (!atomicReplace(filePath, recoveryFilePath()))
  {
    QFile::remove(filePath);
    return;
  }
  m_ownsSnapshot = true;
  QJsonObject marker;
  marker.insert(QStringLiteral("timestamp"), QDateTime::currentDateTime().toString(Qt::ISODate));
  marker.insert(QStringLiteral("originalProjectPath"), m_originalProject ? m_originalProject() : QString());
  writeSessionMarker(marker);
}

void AutoSaveService::checkPendingRecovery()
{
  if (m_hasPendingRecovery || m_lock || m_captureInFlight)
    return;
  const QDir root(m_root);
  const auto sessions = root.entryInfoList({QStringLiteral("session-*")},
      QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot, QDir::Time);
  QStringList candidates;
  for (const auto &session : sessions)
    candidates.append(session.absoluteFilePath());
  candidates.append(m_root); // Flat layout written by earlier releases.

  for (const auto &dir : candidates) {
    const QFileInfo snapshot(QDir(dir).filePath(QStringLiteral("recovery_latest.3mf")));
    if (!snapshot.isFile() || snapshot.isSymLink())
      continue;
    auto lock = claimSession(dir);
    if (!lock)
      continue;
    // Probe again under ownership. A concurrent discard may have won.
    const QFileInfo claimed(snapshot.filePath());
    if (!claimed.isFile() || claimed.isSymLink() || claimed.size() <= 0)
      continue;
    QFile file(QDir(dir).filePath(QStringLiteral("session.json")));
    QJsonObject marker;
    if (file.exists()) {
      if (!QFileInfo(file).isFile() || QFileInfo(file).isSymLink() || !file.open(QIODevice::ReadOnly))
        continue;
      marker = QJsonDocument::fromJson(file.readAll()).object();
    }
    if (dir == m_root && pidRunning(marker.value(QStringLiteral("pid")).toInteger()))
      continue;
    // A crash can occur after the atomic promotion and before the marker
    // commit. Never hide a completed snapshot just because metadata is lost.
    if (marker.value(QStringLiteral("timestamp")).toString().isEmpty())
      marker.insert(QStringLiteral("timestamp"), claimed.lastModified().toString(Qt::ISODate));
    m_recoveryDir = dir;
    m_lock = std::move(lock);
    m_pendingMarker = marker;
    m_hasPendingRecovery = true;
    emit crashRecoveryAvailable();
    return;
  }
}

bool AutoSaveService::hasPendingRecovery() const
{
  return m_hasPendingRecovery;
}

QVariant AutoSaveService::recoveryProjectSummary() const
{
  if (!m_hasPendingRecovery)
    return QVariantMap();
  const QString original = m_pendingMarker.value(QStringLiteral("originalProjectPath")).toString();
  return QVariantMap{
      {QStringLiteral("timestamp"), m_pendingMarker.value(QStringLiteral("timestamp")).toString()},
      {QStringLiteral("originalName"), QFileInfo(original).fileName()},
      {QStringLiteral("recoveryPath"), recoveryFilePath()}};
}

void AutoSaveService::restorePendingRecovery()
{
  if (!m_hasPendingRecovery || m_restoreInFlight || !m_restore)
    return;
  m_restoreInFlight = true;
  const auto generation = ++m_restoreGeneration;
  m_restore(recoveryFilePath(), [self = QPointer<AutoSaveService>(this), generation](bool success) {
    if (!self || !self->m_restoreInFlight || self->m_restoreGeneration != generation)
      return;
    self->m_restoreInFlight = false;
    if (!success) {
      // Re-offer only after the dialog that dispatched the attempt closes.
      QTimer::singleShot(0, self, [self, generation] {
        if (self->m_hasPendingRecovery && self->m_restoreGeneration == generation)
          emit self->crashRecoveryAvailable();
      });
      return;
    }
    // The restored document is still dirty. Transfer ownership without
    // changing the capture time, original path or the snapshot itself.
    self->m_ownsSnapshot = true;
    self->writeSessionMarker(self->m_pendingMarker);
    self->m_hasPendingRecovery = false;
    self->m_pendingMarker = {};
  });
}

void AutoSaveService::discardPendingRecovery()
{
  if (!m_hasPendingRecovery || m_restoreInFlight)
    return;
  m_hasPendingRecovery = false;
  m_ownsSnapshot = true; // explicit discard authorizes removal
  removeSession();
  m_pendingMarker = {};
  QTimer::singleShot(0, this, &AutoSaveService::checkPendingRecovery);
}

void AutoSaveService::removeSession()
{
  if (m_hasPendingRecovery || !m_lock)
    return;
  if (m_ownsSnapshot) {
    m_ownsSnapshot = false;
    QFile::remove(recoveryFilePath());
    QFile::remove(sessionFilePath());
  }
  if (m_captureInFlight) {
    // Keep the directory claimed until the writer is done. A late completion
    // must never publish a retired project's snapshot into a new session.
    m_retireAfterCapture = true;
    return;
  }
  QFile::remove(recoveryFilePath() + QStringLiteral(".tmp"));
  releaseSession();
}

void AutoSaveService::writeSessionMarker(QJsonObject marker)
{
  marker.insert(QStringLiteral("pid"), QCoreApplication::applicationPid());
  marker.insert(QStringLiteral("recoveryPath"), recoveryFilePath());
  const QByteArray data = QJsonDocument(marker).toJson();
  // Never truncate the last usable marker if updating ownership fails.
  QSaveFile file(sessionFilePath());
  if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit())
    qWarning("Cannot commit auto-save session marker: %s", qPrintable(file.errorString()));
}

QString AutoSaveService::sessionFilePath() const
{
  return m_recoveryDir + QStringLiteral("/session.json");
}

QString AutoSaveService::recoveryFilePath() const
{
  return m_recoveryDir + QStringLiteral("/recovery_latest.3mf");
}
