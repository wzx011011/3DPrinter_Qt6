#pragma once

#include <QDir>
#include <QFileInfo>
#include <QTemporaryFile>
#ifdef Q_OS_MACOS
#include <cerrno>
#include <stdio.h>
#include <unistd.h>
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

#ifdef Q_OS_MACOS
namespace ExportFileDetail {
// A same-volume hard link publishes a complete file atomically. Even a
// dangling symlink at the destination prevents the link from being made.
inline bool publishByLink(const QByteArray &src, const QByteArray &dst)
{
  if (::link(src.constData(), dst.constData()) != 0)
    return false;
  // Publication has already succeeded. Do not roll back a name another
  // process may now own if the private staging link cannot be removed.
  if (::unlink(src.constData()) != 0)
    qWarning("Unable to remove the temporary export link");
  return true;
}
} // namespace ExportFileDetail
#endif

// A separate existence check followed by rename can clobber a file
// created by another writer. Require an exclusive filesystem operation.
inline bool publishNewFile(const QString &source, const QString &target)
{
#ifdef Q_OS_MACOS
  const QByteArray src = QFile::encodeName(source);
  const QByteArray dst = QFile::encodeName(target);
  if (::renamex_np(src.constData(), dst.constData(), RENAME_EXCL) == 0)
    return true;
  if (errno != ENOTSUP && errno != EOPNOTSUPP && errno != EINVAL)
    return false;
  return ExportFileDetail::publishByLink(src, dst);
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
