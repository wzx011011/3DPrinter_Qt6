#include "GCodeExportService.h"
#include "core/services/GCodePostProcessor.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QObject>
#include <QTemporaryDir>

namespace OWzx
{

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

bool GCodeExportService::prepareJob(GCodePlateExportJob &job, QString &error)
{
  if (job.sourceAbs.isEmpty()) {
    error = QObject::tr("No G-code to export; slice first");
    return false;
  }
  const auto version = ExportDestination::fileVersion(job.sourceAbs);
  if (version.size <= 0 || (job.sourceVersion.size >= 0 && !(job.sourceVersion == version))) {
    error = version.size < 0 ? QObject::tr("G-code source file does not exist")
          : version.size == 0 ? QObject::tr("G-code source file is empty")
                              : QObject::tr("G-code export verification failed");
    return false;
  }
  job.sourceVersion = version;
  if (!job.protectedPaths.contains(job.sourceAbs))
    job.protectedPaths.append(job.sourceAbs);
  if (!ExportDestination::prepare(job.targetAbs, job.protectedPaths, job.replaceExisting, job.destination, error))
    return false;
  job.targetAbs = job.destination.path;
  if (job.destination.parent.isEmpty()) {
    const QDir dir = QFileInfo(job.targetAbs).absoluteDir();
    if (!dir.mkpath(QStringLiteral(".")) || (job.destination.parent = dir.canonicalPath()).isEmpty()) {
      error = QObject::tr("Failed to create G-code export directory");
      return false;
    }
  }
  return true;
}

static GCodeExportCopyOutcome copyAtomic(
    const QString &sourceAbs,
    const ExportDestination &destination,
    const SliceFileVersion &sourceVersion,
    qint64 totalBytes,
    const std::shared_ptr<std::atomic_bool> &cancelFlag,
    const std::function<void(int)> &onProgress,
    const std::function<bool()> &canPublish = {})
{
  GCodeExportCopyOutcome outcome;
  outcome.finalPath = destination.path;
  if (cancelFlag && cancelFlag->load()) {
    outcome.cancelled = true;
    outcome.error = QObject::tr("Export cancelled");
    return outcome;
  }

  QFile input(sourceAbs);
  if (!input.open(QIODevice::ReadOnly))
  {
    outcome.error = QObject::tr("Failed to read G-code source file");
    return outcome;
  }

  // QTemporaryFile::close keeps its native handle open. Windows cannot
  // rename that file by path until the handle has actually been released.
  if (destination.parent.isEmpty()) {
    outcome.error = QObject::tr("Failed to open G-code export target");
    return outcome;
  }
  QTemporaryDir stage(QDir(destination.parent).filePath(QStringLiteral(".owzx-export-XXXXXX")));
  QFile output(stage.filePath(QStringLiteral("output.gcode")));
  if (!stage.isValid() || !output.open(QIODevice::WriteOnly | QIODevice::NewOnly))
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
    if (readBytes <= 0)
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

  if (copiedBytes <= 0 || copiedBytes != totalBytes || input.error() != QFileDevice::NoError) {
    outcome.error = QObject::tr("G-code export byte count mismatch");
    return outcome;
  }
  if (!output.flush() || output.size() != copiedBytes) {
    outcome.error = QObject::tr("Failed to write G-code export target");
    return outcome;
  }
  const QString stagedPath = output.fileName();
  output.close();
  if (!(ExportDestination::fileVersion(sourceAbs) == sourceVersion)) {
    outcome.error = QObject::tr("G-code export verification failed");
    return outcome;
  }
  if ((canPublish && !canPublish()) || (cancelFlag && cancelFlag->load())) {
    outcome.cancelled = true;
    outcome.error = QObject::tr("Export cancelled");
    return outcome;
  }
  if (output.error() != QFileDevice::NoError
      || !destination.publish(stagedPath, &outcome.finalVersion)) {
    outcome.error = QObject::tr("Failed to finalize G-code export");
    return outcome;
  }
  outcome.ok = true;
  outcome.finalBytes = copiedBytes;
  return outcome;
}

GCodeExportCopyOutcome GCodeExportService::copyGcodeChunked(
    const GCodePlateExportJob &job, qint64 totalBytes,
    const std::shared_ptr<std::atomic_bool> &cancelFlag,
    const std::function<void(int)> &onProgress,
    const std::function<void()> &onScripts)
{
  if (job.postProcessScripts.isEmpty())
    return copyAtomic(job.sourceAbs, job.destination, job.sourceVersion, totalBytes, cancelFlag, onProgress, job.canPublish);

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
  const ExportDestination scratchFile{input, QDir(staging.path()).canonicalPath(), {}};
  const auto prepared = copyAtomic(job.sourceAbs, scratchFile, job.sourceVersion, totalBytes, cancelFlag,
                                   [&](int pct) { if (onProgress) onProgress(pct / 2); });
  if (!prepared.ok)
    return prepared;
  if (onScripts)
    onScripts();
  const auto scripts = GCodePostProcessor::runScripts(job.postProcessScripts, input,
      job.postProcessEnv, QStringLiteral("File"), job.targetAbs, cancelFlag.get());
  if (cancelFlag && cancelFlag->load()) {
    auto cancelled = fail(QObject::tr("Export cancelled"));
    cancelled.cancelled = true;
    return cancelled;
  }
  if (!scripts.ok)
    return fail(scripts.error.isEmpty() ? QObject::tr("Post-processing script failed") : scripts.error);
  const QFileInfo processed(input);
  if (!processed.isFile() || processed.isSymLink() || processed.size() <= 0)
    return fail(QObject::tr("G-code export verification failed"));

  // PostProcessor.cpp accepts a bare filename or an absolute destination
  // with an existing parent. A script may not silently replace another file.
  ExportDestination destination = job.destination;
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
    const QString target = requested.isAbsolute() ? name : QFileInfo(job.targetAbs).absoluteDir().filePath(name);
    if (target != job.targetAbs) {
      QString error;
      if (!ExportDestination::prepare(target, job.protectedPaths, false, destination, error))
        return fail(error);
      const QString scratch = QDir(staging.path()).canonicalPath();
      if (destination.parent.isEmpty() || destination.parent == scratch
          || destination.parent.startsWith(scratch + QLatin1Char('/')))
        return fail(QObject::tr("Choose a G-code export path"));
    }
  }
  return copyAtomic(input, destination, ExportDestination::fileVersion(input), processed.size(), cancelFlag,
                    [&](int pct) { if (onProgress) onProgress(50 + pct / 2); }, job.canPublish);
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
    GCodePlateExportJob prepared = job;
    if (job.destination.path.isEmpty()) {
      // Raw jobs from non-UI callers have no preflight approval. A missing
      // source fails at its own position in the batch.
      prepared.replaceExisting = false;
      prepared.sourceVersion = ExportDestination::fileVersion(job.sourceAbs);
      if (prepared.sourceVersion.size <= 0) {
        batch.failureReason = QObject::tr("G-code source file does not exist");
        batch.failureSource = job.sourceAbs;
        batch.failureTarget = job.targetAbs;
        break;
      }
      prepared.destination = {job.targetAbs, QFileInfo(job.targetAbs).absoluteDir().canonicalPath(), {}};
    }
    const auto onFileProgress = [&onOverallProgress, doneJobs, totalJobs](int percent) {
      if (!onOverallProgress || totalJobs <= 0)
        return;
      onOverallProgress((doneJobs * 100 + percent) / totalJobs);
    };

    const GCodeExportCopyOutcome outcome =
        copyGcodeChunked(prepared, prepared.sourceVersion.size, cancelFlag, onFileProgress);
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
