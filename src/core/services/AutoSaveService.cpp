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
  m_recoveryDir = recoveryDirValue;
  m_intervalSec = qMax(1, intervalSec);
  m_projectActive = projectActive;
  m_capture = capture;
  m_restore = restore;
  m_originalProject = originalProject;
  m_timer = new QTimer(this);
  QObject::connect(m_timer, &QTimer::timeout, this,
                   [this]() { requestCapture(); });
}

AutoSaveService::~AutoSaveService() = default;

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
  // Only capture when the project is dirty and has objects; the dirty flag
  // and current project path are never modified by this service.
  if (!m_projectActive || !m_projectActive())
    return;
  QDir().mkpath(m_recoveryDir);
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
  }
}

void AutoSaveService::onCaptureFinished(bool success, const QString &filePath)
{
  if (!m_captureInFlight || filePath != m_pendingCapturePath)
    return; // foreign snapshot (manual save / auto-backup) — not ours
  m_captureInFlight = false;
  m_pendingCapturePath.clear();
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
  if (m_hasPendingRecovery)
    return;
  const QString sessionPath = sessionFilePath();
  if (!QFileInfo::exists(sessionPath))
    return;
  QFile file(sessionPath);
  if (!file.open(QIODevice::ReadOnly))
    return;
  const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
  file.close();
  if (!doc.isObject())
    return;
  const QJsonObject obj = doc.object();
  const qint64 pid = static_cast<qint64>(obj.value(QStringLiteral("pid")).toDouble());
  if (pidRunning(pid))
    return; // prior instance still alive: not a pending crash recovery
  const QString recoveryPath = recoveryFilePath();
  const QFileInfo recoveryInfo(recoveryPath);
  if (!recoveryInfo.exists() || recoveryInfo.size() <= 0)
    return; // marker without a snapshot: nothing to restore
  m_pendingMarker = obj;
  m_hasPendingRecovery = true;
  emit crashRecoveryAvailable();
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
}

void AutoSaveService::removeSession()
{
  if (m_hasPendingRecovery || !m_ownsSnapshot)
    return;
  m_ownsSnapshot = false;
  QFile::remove(sessionFilePath());
  QFile::remove(recoveryFilePath());
  QFile::remove(recoveryFilePath() + QStringLiteral(".tmp"));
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
