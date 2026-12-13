#include "GCodeExportService.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QObject>
#include <QSaveFile>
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

GCodeExportCopyOutcome GCodeExportService::copyGcodeChunked(
    const QString &sourceAbs,
    const QString &targetAbs,
    qint64 totalBytes,
    const std::shared_ptr<std::atomic_bool> &cancelFlag,
    const std::function<void(int)> &onProgress)
{
  GCodeExportCopyOutcome outcome;
  outcome.finalPath = targetAbs;

  QFile input(sourceAbs);
  if (!input.open(QIODevice::ReadOnly))
  {
    outcome.error = QObject::tr("Failed to read G-code source file");
    return outcome;
  }

  QSaveFile output(targetAbs);
  if (!output.open(QIODevice::WriteOnly))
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
      output.cancelWriting();
      outcome.cancelled = true;
      outcome.error = QObject::tr("Export cancelled");
      return outcome;
    }
    const qint64 readBytes = input.read(buffer.data(), buffer.size());
    if (readBytes < 0)
    {
      output.cancelWriting();
      outcome.error = QObject::tr("Failed to read G-code source file");
      return outcome;
    }
    if (output.write(buffer.constData(), readBytes) != readBytes)
    {
      output.cancelWriting();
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
    output.cancelWriting();
    outcome.error = QObject::tr("G-code export byte count mismatch");
    return outcome;
  }

  if (!output.commit())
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
        copyGcodeChunked(job.sourceAbs, job.targetAbs, sourceBytes, cancelFlag, onFileProgress);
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
    // Batch 4A (post_process): the plate's scripts run on the exported copy
    // (upstream finalize_gcode). A failure removes this plate's file and
    // stops the batch — later plates are not exported (same deterministic
    // partial-artifact contract as the copy failures above).
    if (!job.postProcessScripts.isEmpty())
    {
      const GCodePostProcessOutcome postProcess = GCodePostProcessor::runScripts(
          job.postProcessScripts, outcome.finalPath, job.postProcessEnv);
      if (!postProcess.ok && postProcess.ranScripts)
      {
        QFile::remove(outcome.finalPath);
        batch.failureReason = postProcess.error.isEmpty()
            ? QObject::tr("Post-processing script failed")
            : postProcess.error;
        batch.failureSource = job.sourceAbs;
        batch.failureTarget = job.targetAbs;
        break;
      }
    }
    batch.exportedPaths.append(outcome.finalPath);
    ++doneJobs;
  }

  return batch;
}

} // namespace OWzx
