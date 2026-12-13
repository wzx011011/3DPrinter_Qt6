#pragma once

#include <QFileInfo>
#include <QList>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <memory>

namespace OWzx
{

struct GCodeExportCopyOutcome
{
  bool ok = false;
  bool cancelled = false;
  QString error;
  QString finalPath;
  qint64 finalBytes = 0;
};

struct GCodePlateExportJob
{
  QString sourceAbs;
  QString targetAbs;
  // Batch 4A (post_process): the plate's slice-captured script list + SLIC3R_*
  // env (upstream finalize_gcode runs the configured scripts per exported
  // file). Empty = no post-processing for this plate.
  QStringList postProcessScripts;
  QHash<QString, QString> postProcessEnv;
};

struct GCodeBatchExportOutcome
{
  bool cancelled = false;
  QString failureReason;
  QString failureSource;
  QString failureTarget;
  QStringList exportedPaths;
};

class GCodeExportService
{
public:
  static QString comparablePath(const QFileInfo &info);
  static QString sanitizeFileStem(const QString &stem);
  static QString ensureGcodeSuffix(QString fileName);
  static void logExportFailure(const QString &operation,
                               const QString &sourcePath,
                               const QString &targetPath,
                               const QString &reason);

  // Validates source and target paths synchronously on the GUI thread before
  // launching the async chunked copy worker.
  static bool validateSingleExportPaths(const QString &sourcePath,
                                        const QString &targetPath,
                                        QString *sourceAbsOut,
                                        QString *targetAbsOut,
                                        qint64 *sourceBytesOut,
                                        QString *errorOut);

  // Runs a 1 MiB chunked atomic copy via QSaveFile on a worker thread with
  // per-chunk cancellation and monotonic progress callback.
  static GCodeExportCopyOutcome copyGcodeChunked(
      const QString &sourceAbs,
      const QString &targetAbs,
      qint64 totalBytes,
      const std::shared_ptr<std::atomic_bool> &cancelFlag,
      const std::function<void(int)> &onProgress);

  // Copies a batch of plate G-code files sequentially on a worker thread.
  static GCodeBatchExportOutcome copyPlateBatchChunked(
      const QList<GCodePlateExportJob> &jobs,
      const std::shared_ptr<std::atomic_bool> &cancelFlag,
      const std::function<void(int)> &onOverallProgress);
};

} // namespace OWzx
