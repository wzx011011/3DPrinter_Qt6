// BackendRecoveryDiagnostics.cpp — crash-recovery (AutoSaveService) wiring
// and one-click diagnostic-log export for BackendContext.
//
// Split out of BackendContext.cpp: the shell context TU carries a hard
// PHASE-E size guard (<= 1500 lines) and these are two self-contained
// concerns (recovery session lifecycle / sanitized support archive).
#include "BackendContext.h"

#include "core/services/PresetService.h"
#include "core/services/ProjectService.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/ProjectViewModel.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QSysInfo>
#include <QVariantMap>
// Diagnostic-log packing (exportDiagnosticLogs): miniz is the archive
// writer everywhere else in this tree (Project3mfSidecars etc.).
#include <miniz.h>

namespace
{
// Defense in depth for diagnostic bundles: redact credential-shaped values
// (token=..., password: ..., Authorization: Bearer ...) from log text before
// it is packed. The bundle sources are our own logs, but a support archive
// must never carry a secret even if one leaked into a log line.
QString sanitizeLogText(const QString &text)
{
  // Two shapes must die: `key=value` / `key: value` credentials AND the
  // `Authorization: Bearer <jwt>` form where the secret is the SECOND token
  // (a plain `\S+` after the colon would only eat the scheme name).
  static const QRegularExpression secretPattern(
      QStringLiteral("\\b(token|password|passwd|secret|api[_-]?key|access[_-]?key|"
                     "authorization|bearer|private[_-]?key)\\b"
                     "(\\s*[:=]\\s*|\\s+)"
                     "((?:bearer\\s+)?\"[^\"]*\"|(?:bearer\\s+)?'[^']*'|"
                     "(?:bearer\\s+)?\\S+)"),
      QRegularExpression::CaseInsensitiveOption);
  QString sanitized = text;
  sanitized.replace(secretPattern, QStringLiteral("\\1\\2***"));
  return sanitized;
}

bool addZipFileEntry(mz_zip_archive &zip, const QString &archiveName,
                     const QString &path, bool sanitize)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    return false;
  QByteArray data = file.readAll();
  file.close();
  if (sanitize)
    data = sanitizeLogText(QString::fromUtf8(data)).toUtf8();
  return mz_zip_writer_add_mem(&zip, archiveName.toUtf8().constData(),
                               data.constData(), static_cast<size_t>(data.size()),
                               MZ_DEFAULT_COMPRESSION);
}

bool addZipBuffer(mz_zip_archive &zip, const QString &archiveName,
                  const QByteArray &data)
{
  return mz_zip_writer_add_mem(&zip, archiveName.toUtf8().constData(),
                               data.constData(), static_cast<size_t>(data.size()),
                               MZ_DEFAULT_COMPRESSION);
}

QString buildSystemSummary(const QVariantMap &sysInfo, const QString &printerPreset)
{
  const auto field = [&sysInfo](const QString &key, const QString &fallback) {
    const QString value = sysInfo.value(key).toString();
    return value.isEmpty() || value == QStringLiteral("n/a") ? fallback : value;
  };
  QString summary;
  summary += QStringLiteral("app version: ")
      + field(QStringLiteral("appVersion"), QStringLiteral("unknown")) + QStringLiteral("\n");
  summary += QStringLiteral("os/arch: ")
      + QSysInfo::prettyProductName() + QStringLiteral(" [")
      + QSysInfo::currentCpuArchitecture() + QStringLiteral("]\n");
  summary += QStringLiteral("qt version: ")
      + field(QStringLiteral("qtVersion"), QString::fromLatin1(qVersion())) + QStringLiteral("\n");
  summary += QStringLiteral("rhi backend: ")
      + field(QStringLiteral("graphicsApi"), QStringLiteral("unknown")) + QStringLiteral("\n");
  summary += QStringLiteral("surface format: ")
      + field(QStringLiteral("surfaceFormat"), QStringLiteral("unknown")) + QStringLiteral("\n");
  summary += QStringLiteral("gpu info: ") + field(QStringLiteral("glVendor"), QStringLiteral("n/a"))
      + QStringLiteral(" / ") + field(QStringLiteral("glRenderer"), QStringLiteral("n/a"))
      + QStringLiteral(" / ") + field(QStringLiteral("glVersion"), QStringLiteral("n/a"))
      + QStringLiteral("\n");
  summary += QStringLiteral("active printer preset: ")
      + (printerPreset.isEmpty() ? QStringLiteral("(none)") : printerPreset) + QStringLiteral("\n");
  const QString commit = sysInfo.value(QStringLiteral("buildCommit")).toString();
  summary += QStringLiteral("build commit: ")
      + (commit.isEmpty() ? QStringLiteral("unknown") : commit) + QStringLiteral("\n");
  summary += QStringLiteral("app data location: ")
      + field(QStringLiteral("appDataLocation"), QString()) + QStringLiteral("\n");
  return summary;
}
} // namespace

bool BackendContext::hasPendingRecovery() const
{
  if (autoSaveService_)
    return autoSaveService_->hasPendingRecovery();
  return hasPendingRecovery_;
}

QVariant BackendContext::recoveryProjectSummary() const
{
  if (autoSaveService_)
    return autoSaveService_->recoveryProjectSummary();
  return recoveryProjectSummary_;
}

void BackendContext::restorePendingRecovery()
{
  if (autoSaveService_)
    autoSaveService_->restorePendingRecovery();
}

void BackendContext::discardPendingRecovery()
{
  if (autoSaveService_)
    autoSaveService_->discardPendingRecovery();
}

bool BackendContext::exportDiagnosticLogs(const QString &destZipPath)
{
  if (destZipPath.isEmpty())
    return false;
  // Write beside the destination first and rename, so a failed pack never
  // truncates an archive the user picked over.
  const QString tmpPath = destZipPath + QStringLiteral(".tmp");
  QFile::remove(tmpPath);
  mz_zip_archive zip;
  mz_zip_zero_struct(&zip);
  if (!mz_zip_writer_init_file(&zip, tmpPath.toUtf8().constData(), 0))
    return false;

  bool ok = true;
  const QString exeDir = QCoreApplication::applicationDirPath();
  // startup diagnostics log (sanitized: it carries environment/paths).
  const QString startupLog = exeDir + QStringLiteral("/startup_diagnostics.log");
  if (QFileInfo::exists(startupLog))
    ok = addZipFileEntry(zip, QStringLiteral("startup_diagnostics.log"), startupLog,
                         /*sanitize=*/true) && ok;
  // crash logs / dumps: Windows crash_dumps/ next to the exe, macOS
  // crash_logs/ in the app data location (sanitized: backtraces may embed
  // argv/env fragments).
  const QStringList crashDirs{exeDir + QStringLiteral("/crash_dumps"),
                              QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
                                  + QStringLiteral("/crash_logs")};
  for (const QString &dirPath : crashDirs)
  {
    const QDir dir(dirPath);
    if (!dir.exists())
      continue;
    const QFileInfoList entries = dir.entryInfoList(QDir::Files, QDir::Name);
    for (const QFileInfo &entry : entries)
    {
      const QString archiveName = QStringLiteral("crash_logs/") + entry.fileName();
      ok = addZipFileEntry(zip, archiveName, entry.filePath(), /*sanitize=*/true) && ok;
    }
  }
  // system summary (generated from known-safe fields; no secrets by
  // construction).
  const QString printerPreset =
      presetService_ ? presetService_->selectedPresetForCategory(0) : QString();
  ok = addZipBuffer(zip, QStringLiteral("system_summary.txt"),
                    sanitizeLogText(buildSystemSummary(systemInfo(), printerPreset)).toUtf8())
       && ok;
  ok = mz_zip_writer_finalize_archive(&zip) && ok;
  mz_zip_writer_end(&zip);
  if (!ok)
  {
    QFile::remove(tmpPath);
    return false;
  }
  QFile::remove(destZipPath);
  if (!QFile::rename(tmpPath, destZipPath))
  {
    QFile::remove(tmpPath);
    return false;
  }
  return true;
}

void BackendContext::initCrashRecovery()
{
  // Crash recovery (AutoSaveService): periodic snapshot of the dirty
  // project (dirty + objects, never touching the dirty flag or the
  // current project path), plus pending-recovery detection at startup.
  {
    const auto projectActive = [this]() {
      return projectViewModel_ && projectViewModel_->isDirty()
          && editorViewModel_ && editorViewModel_->objectCount() > 0;
    };
    // Async capture: dispatch the bookkeeping-free .3mf snapshot (the heavy
    // XML/zip write runs on a worker from a GUI-thread payload copy) and
    // finalize it through snapshotFinished. Never blocks the GUI thread.
    const auto capture = [this](const QString &destPath) -> bool {
      if (!projectService_)
        return false;
      return projectService_->writeProjectSnapshotAsync(destPath);
    };
    const auto originalProject = [this]() {
      return projectViewModel_ ? projectViewModel_->currentProjectPath() : QString();
    };
    const auto restore = [this](const QString &path) -> bool {
      // Load the recovery .3mf through the existing open path, then re-adopt
      // the project as UNTITLED + DIRTY so the user chooses where to save
      // (the recovery file itself must never become the project identity).
      if (!topbarOpenProject(path))
        return false;
      if (projectViewModel_)
        projectViewModel_->adoptRecoveredProject(path);
      return true;
    };
    autoSaveService_ = new AutoSaveService(QString(), 120,
                                           projectActive, capture, restore,
                                           originalProject, this);
    // Dispatch completion bridge (also covers foreign snapshots: the service
    // ignores paths it did not dispatch).
    connect(projectService_, &ProjectService::snapshotFinished, autoSaveService_,
            &AutoSaveService::onCaptureFinished);
    connect(autoSaveService_, &AutoSaveService::crashRecoveryAvailable, this,
            [this]() {
      hasPendingRecovery_ = true;
      recoveryProjectSummary_ = autoSaveService_->recoveryProjectSummary().toMap();
      emit crashRecoveryAvailable();
    });
    autoSaveService_->checkPendingRecovery();
    autoSaveService_->start();
    // Clean exit: drop the session marker and stale recovery files.
    QObject::connect(QGuiApplication::instance(), &QGuiApplication::aboutToQuit,
                     this, [this]() {
                       if (autoSaveService_)
                         autoSaveService_->removeSession();
                     });
  }
}
