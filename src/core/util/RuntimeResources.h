#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>

namespace OWzx
{
// Call on the application thread after setting the application identity,
// before a project or stand-alone G-code processor can launch workers.
// The first caller selects the process-wide scratch directory. A private
// directory must outlive the engine's background workers.
void initializeEnginePaths(const QString &temporaryDir = {});

// Resolve engine data and bundled example models from the same deployment.
// Never use the caller's working directory to locate bundled content.
inline QDir runtimeResources()
{
  const QDir executable(QCoreApplication::applicationDirPath());
#ifdef Q_OS_MACOS
  const QDir bundle(executable.absoluteFilePath(QStringLiteral("../Resources")));
  if (QFileInfo(bundle, QStringLiteral("info/nozzle_info.json")).isFile())
    return QDir(QDir::cleanPath(bundle.absolutePath()));
#endif
  return QDir(executable.absoluteFilePath(QStringLiteral("resources")));
}
} // namespace OWzx
