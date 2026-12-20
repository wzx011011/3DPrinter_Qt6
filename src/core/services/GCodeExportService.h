#pragma once

#include "ExportDestination.h"

#include <QFileInfo>
#include <QHash>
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
  SliceFileVersion finalVersion;
};

class SliceOutput;

struct GCodePlateExportJob
{
  QString sourceAbs;
  QString targetAbs;
  // Batch 4A (post_process): the plate's slice-captured script list + SLIC3R_*
  // env (upstream finalize_gcode runs the configured scripts per exported
  // file). Empty = no post-processing for this plate.
  QStringList postProcessScripts;
  QHash<QString, QString> postProcessEnv;
  bool replaceExisting = false;
  std::shared_ptr<const SliceOutput> outputOwner;
  ExportDestination destination;
  SliceFileVersion sourceVersion;
  QStringList protectedPaths;
  std::function<bool()> canPublish;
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
  static QString sanitizeFileStem(const QString &stem);
  static QString ensureGcodeSuffix(QString fileName);
  static void logExportFailure(const QString &operation,
                               const QString &sourcePath,
                               const QString &targetPath,
                               const QString &reason);

  // Capture approval before any signal can reenter the caller.
  static bool prepareJob(GCodePlateExportJob &job, QString &error);

  // Scripted exports edit a private copy first. Only the final copy
  // commits the user-visible destination, with per-chunk cancellation.
  static GCodeExportCopyOutcome copyGcodeChunked(
      const GCodePlateExportJob &job,
      qint64 totalBytes,
      const std::shared_ptr<std::atomic_bool> &cancelFlag,
      const std::function<void(int)> &onProgress,
      const std::function<void()> &onScripts = {});

  // Copies a batch of plate G-code files sequentially on a worker thread.
  static GCodeBatchExportOutcome copyPlateBatchChunked(
      const QList<GCodePlateExportJob> &jobs,
      const std::shared_ptr<std::atomic_bool> &cancelFlag,
      const std::function<void(int)> &onOverallProgress);
};

} // namespace OWzx
