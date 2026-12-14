#pragma once

#include <QDir>
#include <QStandardPaths>

namespace OWzx
{
// Installed binaries and signed bundles are read-only. Benchmarks can use
// a process-specific directory so they never read the user's startup log.
inline QString diagnosticDirectory()
{
  const QString overrideDir = qEnvironmentVariable("OWZX_DIAGNOSTIC_DIR");
  if (QDir::isAbsolutePath(overrideDir))
    return QDir::cleanPath(overrideDir);
  return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
      .filePath(QStringLiteral("log"));
}
} // namespace OWzx
