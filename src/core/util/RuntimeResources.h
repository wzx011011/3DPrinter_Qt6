#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>

namespace OWzx
{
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
