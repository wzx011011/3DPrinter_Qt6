#pragma once

#include <QDir>
#include <QFileInfo>
#include <QTemporaryFile>
#ifdef Q_OS_MACOS
#include <cerrno>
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
  const QByteArray src = QFile::encodeName(source);
  const QByteArray dst = QFile::encodeName(target);
  if (::renamex_np(src.constData(), dst.constData(), RENAME_EXCL) == 0)
    return true;
  // SMB, exFAT, FAT32, and NFS volumes on macOS do not support RENAME_EXCL
  // and return ENOTSUP/EOPNOTSUPP/EINVAL; fall back to an existence check +
  // rename so SD card, USB, and NAS exports succeed without overwriting.
  if (errno == ENOTSUP || errno == EOPNOTSUPP || errno == EINVAL) {
    const QFileInfo dstInfo(target);
    if (dstInfo.exists() || dstInfo.isSymLink())
      return false;
    return ::rename(src.constData(), dst.constData()) == 0;
  }
  return false;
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
