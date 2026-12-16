#include "GCodeExportService.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QObject>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTemporaryFile>
#ifdef Q_OS_MACOS
#include <stdio.h>
#endif
#include "core/services/GCodePostProcessor.h"
#include "core/util/LocalPath.h"

namespace OWzx
{

QString GCodeExportService::comparablePath(const QFileInfo &info)
{
  const QString path = info.exists() ? info.canonicalFilePath() : info.absoluteFilePath();
#ifdef Q_OS_WIN
  return QDir::cleanPath(path).toCaseFolded();
#else
  return QDir::cleanPath(path);
#endif
}

QString GCodeExportService::sanitizeFileStem(const QString &stem)
{
  QString out = stem.trimmed();
  if (out.isEmpty())
    out = QStringLiteral("output");

  static const QString invalidChars = QStringLiteral("<>:\"/\\|?*");
  for (QChar &ch : out)
  {
    if (invalidChars.contains(ch) || ch.unicode() < 0x20)
      ch = QChar('_');
  }

  while (out.contains(QStringLiteral("__")))
    out.replace(QStringLiteral("__"), QStringLiteral("_"));
  out = out.trimmed();
  while (out.endsWith(QLatin1Char('.')) || out.endsWith(QLatin1Char(' ')))
    out.chop(1);
  return out.isEmpty() ? QStringLiteral("output") : out;
}

QString GCodeExportService::ensureGcodeSuffix(QString fileName)
{
  if (!fileName.endsWith(QStringLiteral(".gcode"), Qt::CaseInsensitive))
    fileName += QStringLiteral(".gcode");
  return fileName;
}

void GCodeExportService::logExportFailure(const QString &operation,
                                          const QString &sourcePath,
                                          const QString &targetPath,
                                          const QString &reason)
{
  qWarning("[SliceService] export failed op=%s source=%s target=%s reason=%s",
           operation.toUtf8().constData(),
           sourcePath.toUtf8().constData(),
           targetPath.toUtf8().constData(),
           reason.toUtf8().constData());
}

bool GCodeExportService::validateSingleExportPaths(const QString &sourcePath,
                                                   const QString &targetPath,
                                                   QString *sourceAbsOut,
                                                   QString *targetAbsOut,
                                                   qint64 *sourceBytesOut,
                                                   QString *errorOut)
{
  const auto fail = [errorOut](const QString &msg) {
    if (errorOut)
      *errorOut = msg;
    return false;
  };

  if (sourcePath.isEmpty())
    return fail(QObject::tr("No G-code to export; slice first"));

  const QFileInfo srcInfo(urlToLocalPath(sourcePath));
  if (!srcInfo.exists() || !srcInfo.isFile())
    return fail(QObject::tr("G-code source file does not exist"));
  if (srcInfo.size() <= 0)
    return fail(QObject::tr("G-code source file is empty"));

  const QString cleanTarget = QDir::cleanPath(urlToLocalPath(targetPath).trimmed());
  if (cleanTarget.isEmpty())
    return fail(QObject::tr("Choose a G-code export path"));

  QFileInfo targetInfo(cleanTarget);
  if (targetInfo.exists() && targetInfo.isDir())
    return fail(QObject::tr("G-code export target is a directory"));

  QDir targetDir = targetInfo.absoluteDir();
  if (!targetDir.exists() && !targetDir.mkpath(QStringLiteral(".")))
    return fail(QObject::tr("Failed to create G-code export directory"));

  targetInfo = QFileInfo(cleanTarget);
  if (comparablePath(srcInfo) == comparablePath(targetInfo))
    return fail(QObject::tr("Choose a different G-code export path"));

  if (sourceAbsOut)
    *sourceAbsOut = srcInfo.absoluteFilePath();
  if (targetAbsOut)
    *targetAbsOut = targetInfo.absoluteFilePath();
  if (sourceBytesOut)
    *sourceBytesOut = srcInfo.size();
  return true;
}

static GCodeExportCopyOutcome copyAtomic(
    const QString &sourceAbs,
    const QString &targetAbs,
    qint64 totalBytes,
    const std::shared_ptr<std::atomic_bool> &cancelFlag,
    const std::function<void(int)> &onProgress,
    bool replaceExisting = true)
{
  GCodeExportCopyOutcome outcome;
  outcome.finalPath = targetAbs;

  QFile input(sourceAbs);
  if (!input.open(QIODevice::ReadOnly))
  {
    outcome.error = QObject::tr("Failed to read G-code source file");
    return outcome;
  }

  QSaveFile replacement(targetAbs);
  QTemporaryFile fresh(QFileInfo(targetAbs).absoluteDir().filePath(QStringLiteral(".owzx-export-XXXXXX")));
  QFileDevice &output = replaceExisting ? static_cast<QFileDevice &>(replacement)
                                       : static_cast<QFileDevice &>(fresh);
  if (!(replaceExisting ? replacement.open(QIODevice::WriteOnly) : fresh.open()))
  {
    outcome.error = QObject::tr("Failed to open G-code export target");
    return outcome;
  }

  constexpr qint64 kChunkSize = 1024 * 1024;
  QByteArray buffer;
  buffer.resize(int(kChunkSize));
  qint64 copiedBytes = 0;
  int lastPercent = -1;
  while (!input.atEnd())
  {
    if (cancelFlag && cancelFlag->load())
    {
      outcome.cancelled = true;
      outcome.error = QObject::tr("Export cancelled");
      return outcome;
    }
    const qint64 readBytes = input.read(buffer.data(), buffer.size());
    if (readBytes < 0)
    {
      outcome.error = QObject::tr("Failed to read G-code source file");
      return outcome;
    }
    if (output.write(buffer.constData(), readBytes) != readBytes)
    {
      outcome.error = QObject::tr("Failed to write G-code export target");
      return outcome;
    }
    copiedBytes += readBytes;
    if (onProgress && totalBytes > 0)
    {
      qint64 pct64 = copiedBytes * 100 / totalBytes;
      if (pct64 < 0) pct64 = 0;
      else if (pct64 > 100) pct64 = 100;
      const int pct = int(pct64);
      if (pct != lastPercent)
      {
        lastPercent = pct;
        onProgress(pct);
      }
    }
  }

  if (totalBytes > 0 && copiedBytes != totalBytes)
  {
    outcome.error = QObject::tr("G-code export byte count mismatch");
    return outcome;
  }

  if (cancelFlag && cancelFlag->load()) {
    outcome.cancelled = true;
    outcome.error = QObject::tr("Export cancelled");
    return outcome;
  }
  // Only paths confirmed at preflight may replace an existing file.
  bool committed = false;
  if (replaceExisting) {
    committed = replacement.commit();
  } else if (fresh.flush()) {
    fresh.close();
#ifdef Q_OS_MACOS
    committed = ::renamex_np(QFile::encodeName(fresh.fileName()).constData(),
                             QFile::encodeName(targetAbs).constData(), RENAME_EXCL) == 0;
#else
    committed = fresh.rename(targetAbs);
#endif
    if (committed)
      fresh.setAutoRemove(false);
  }
  if (!committed)
  {
    outcome.error = QObject::tr("Failed to finalize G-code export");
    return outcome;
  }

  const QFileInfo finalInfo(targetAbs);
  if (!finalInfo.exists() || !finalInfo.isFile() || (totalBytes > 0 && finalInfo.size() != totalBytes))
  {
    outcome.error = QObject::tr("G-code export verification failed");
    return outcome;
  }

  outcome.ok = true;
  outcome.finalBytes = finalInfo.size();
  return outcome;
}

GCodeExportCopyOutcome GCodeExportService::copyGcodeChunked(
    const GCodePlateExportJob &job, qint64 totalBytes,
    const std::shared_ptr<std::atomic_bool> &cancelFlag,
    const std::function<void(int)> &onProgress,
    const std::function<void()> &onScripts)
{
  if (job.postProcessScripts.isEmpty())
    return copyAtomic(job.sourceAbs, job.targetAbs, totalBytes, cancelFlag, onProgress, job.replaceExisting);

  // BackgroundSlicingProcess::finalize_gcode runs scripts on a disposable
  // copy. They may replace or delete their input, or fail after writing it.
  QTemporaryDir staging;
  const auto fail = [](const QString &reason) {
    GCodeExportCopyOutcome result;
    result.error = reason;
    return result;
  };
  if (!staging.isValid())
    return fail(staging.errorString());
  const QString input = staging.filePath(QFileInfo(job.targetAbs).fileName());
  const auto prepared = copyAtomic(job.sourceAbs, input, totalBytes, cancelFlag,
                                   [&](int pct) { if (onProgress) onProgress(pct / 2); });
  if (!prepared.ok)
    return prepared;
  if (onScripts)
    onScripts();
  const auto scripts = GCodePostProcessor::runScripts(job.postProcessScripts, input,
      job.postProcessEnv, QStringLiteral("File"), job.targetAbs);
  if (!scripts.ok)
    return fail(scripts.error.isEmpty() ? QObject::tr("Post-processing script failed") : scripts.error);
  const QFileInfo processed(input);
  if (!processed.isFile() || processed.isSymLink() || processed.size() <= 0)
    return fail(QObject::tr("G-code export verification failed"));

  // PostProcessor.cpp accepts a bare filename or an absolute destination
  // with an existing parent. A script may not silently replace another file.
  QString target = job.targetAbs;
  QFile sidecar(input + QStringLiteral(".output_name"));
  const QFileInfo sidecarInfo(sidecar);
  if (sidecarInfo.isSymLink() || (sidecarInfo.exists() && !sidecarInfo.isFile()))
    return fail(QObject::tr("Choose a G-code export path"));
  if (sidecarInfo.exists()) {
    if (!sidecar.open(QIODevice::ReadOnly))
      return fail(sidecar.errorString());
    QString name = QString::fromUtf8(sidecar.readLine());
    while (name.endsWith(QLatin1Char('\n')) || name.endsWith(QLatin1Char('\r')))
      name.chop(1);
    const QFileInfo requested(name);
    if (name.trimmed().isEmpty() || requested.fileName().isEmpty()
        || (requested.isRelative() && requested.fileName() != name))
      return fail(QObject::tr("Choose a G-code export path"));
    target = requested.isAbsolute() ? name : QFileInfo(job.targetAbs).absoluteDir().filePath(name);
    const QFileInfo destination(target);
    const QString parent = destination.absoluteDir().canonicalPath();
    const QString scratch = QDir(staging.path()).canonicalPath();
    if (parent.isEmpty() || destination.isDir() || parent == scratch
        || parent.startsWith(scratch + QLatin1Char('/')))
      return fail(QObject::tr("Choose a G-code export path"));
    if (comparablePath(destination) != comparablePath(QFileInfo(job.targetAbs))
        && (destination.exists() || destination.isSymLink()))
      return fail(QObject::tr("G-code export targets collide"));
  }
  return copyAtomic(input, target, processed.size(), cancelFlag,
                    [&](int pct) { if (onProgress) onProgress(50 + pct / 2); },
                    job.replaceExisting && target == job.targetAbs);
}

GCodeBatchExportOutcome GCodeExportService::copyPlateBatchChunked(
    const QList<GCodePlateExportJob> &jobs,
    const std::shared_ptr<std::atomic_bool> &cancelFlag,
    const std::function<void(int)> &onOverallProgress)
{
  GCodeBatchExportOutcome batch;
  const int totalJobs = jobs.size();
  int doneJobs = 0;

  for (const GCodePlateExportJob &job : jobs)
  {
    const qint64 sourceBytes = QFileInfo(job.sourceAbs).size();
    const auto onFileProgress = [&onOverallProgress, doneJobs, totalJobs](int percent) {
      if (!onOverallProgress || totalJobs <= 0)
        return;
      onOverallProgress((doneJobs * 100 + percent) / totalJobs);
    };

    const GCodeExportCopyOutcome outcome =
        copyGcodeChunked(job, sourceBytes, cancelFlag, onFileProgress);
    if (outcome.cancelled)
    {
      batch.cancelled = true;
      batch.failureReason = outcome.error;
      batch.failureSource = job.sourceAbs;
      batch.failureTarget = job.targetAbs;
      break;
    }
    if (!outcome.ok)
    {
      batch.failureReason = outcome.error;
      batch.failureSource = job.sourceAbs;
      batch.failureTarget = job.targetAbs;
      break;
    }
    batch.exportedPaths.append(outcome.finalPath);
    ++doneJobs;
  }

  return batch;
}

} // namespace OWzx
