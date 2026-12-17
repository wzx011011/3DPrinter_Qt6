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
inline bool publishNewExport(QTemporaryFile &file, const QString &target)
{
#ifdef Q_OS_MACOS
  if (::renamex_np(QFile::encodeName(file.fileName()).constData(),
                   QFile::encodeName(target).constData(), RENAME_EXCL) != 0)
    return false;
#else
  if (!file.rename(target))
    return false;
#endif
  file.setAutoRemove(false);
  return true;
}

} // namespace OWzx
