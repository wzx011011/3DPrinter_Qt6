#pragma once

#include <QDir>
#include <QFileInfo>
#include <QTemporaryFile>
#ifdef Q_OS_MACOS
#include <stdio.h>
#endif

namespace OWzx {

// Matching Plater::export_stl, a directory pick never authorizes replacement.
inline QString availableExportPath(const QDir &directory, const QString &stem, const QString &suffix)
{
  for (qint64 number = 0; ; ++number) {
    const QString tag = number ? QStringLiteral("(%1)").arg(number) : QString();
    const QFileInfo candidate(directory, stem + tag + suffix);
    if (!candidate.exists() && !candidate.isSymLink())
      return candidate.absoluteFilePath();
  }
}

// Check again at publication, including a file created while encoding.
inline bool publishNewFile(const QString &source, const QString &target)
{
#ifdef Q_OS_MACOS
  return ::renamex_np(QFile::encodeName(source).constData(),
                      QFile::encodeName(target).constData(), RENAME_EXCL) == 0;
#else
  return QFile::rename(source, target);
#endif
}

inline bool publishNewExport(QTemporaryFile &file, const QString &target)
{
#ifdef Q_OS_MACOS
  if (!publishNewFile(file.fileName(), target))
#else
  if (!file.rename(target))
#endif
    return false;
  file.setAutoRemove(false);
  return true;
}

} // namespace OWzx
