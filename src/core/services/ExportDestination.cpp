#include <libslic3r/Model.hpp>

#include "ExportDestination.h"
#include "ProjectService.h"
#include "core/util/ExportFile.h"

#include <QCoreApplication>
#include <QPointer>
#include <QScopeGuard>
#include <QSemaphore>
#include <QThread>
#include <filesystem>
#ifdef Q_OS_UNIX
#include <sys/stat.h>
#ifdef Q_OS_MACOS
#include <fcntl.h>
#include <sys/mount.h>
#endif
#elif defined(Q_OS_WIN)
#include <qt_windows.h>
#endif

namespace OWzx
{

#ifdef Q_OS_UNIX
namespace
{
SliceFileVersion versionFromStat(const struct stat &info)
{
  if (!S_ISREG(info.st_mode))
    return {};
#ifdef Q_OS_MACOS
  const auto time = info.st_mtimespec;
#else
  const auto time = info.st_mtim;
#endif
  return {quint64(info.st_dev), quint64(info.st_ino), qint64(info.st_size),
          qint64(time.tv_sec) * 1000000000 + time.tv_nsec};
}

#ifdef Q_OS_MACOS
bool publishExclusiveCopy(const QString &stagedPath, const QString &parent, const QString &name,
                          SliceFileVersion *publishedVersion)
{
  const int dir = ::open(QFile::encodeName(parent).constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (dir < 0)
    return false;
  const auto closeDir = qScopeGuard([&] { ::close(dir); });
  struct statfs fs {};
  if (::fstatfs(dir, &fs) != 0)
    return false;
  const QByteArray fsType(fs.f_fstypename);
  // macOS exFAT, FAT32 (msdos), and some network filesystems lack exclusive
  // rename and/or hard links. Reserve the name with O_EXCL and write strictly
  // through that descriptor.
  if (fsType != "exfat" && fsType != "msdos" && fsType != "smbfs"
      && fsType != "nfs" && fsType != "webdav")
    return false;

  QFile input(stagedPath);
  if (!input.open(QIODevice::ReadOnly))
    return false;
  const qint64 size = input.size();
  const auto leaf = QFile::encodeName(name);
  const int fd = ::openat(dir, leaf.constData(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
  if (fd < 0)
    return false;
  bool committed = false;
  struct stat written {};
  const auto cleanup = qScopeGuard([&] {
    if (!committed) {
      struct stat current {};
      if (::fstat(fd, &written) == 0
          && ::fstatat(dir, leaf.constData(), &current, AT_SYMLINK_NOFOLLOW) == 0
          && written.st_dev == current.st_dev && written.st_ino == current.st_ino)
        ::unlinkat(dir, leaf.constData(), 0);
    }
    ::close(fd);
  });
  QFile output;
  if (!output.open(fd, QIODevice::WriteOnly, QFileDevice::DontCloseHandle))
    return false;
  QByteArray buffer(1024 * 1024, Qt::Uninitialized);
  qint64 copied = 0;
  while (copied < size) {
    const auto count = input.read(buffer.data(), qMin(qint64(buffer.size()), size - copied));
    if (count <= 0 || output.write(buffer.constData(), count) != count)
      return false;
    copied += count;
  }
  struct stat current {};
  if (!output.flush() || ::fsync(fd) != 0 || ::fstat(fd, &written) != 0 || written.st_size != size
      || ::fstatat(dir, leaf.constData(), &current, AT_SYMLINK_NOFOLLOW) != 0
      || !(versionFromStat(written) == versionFromStat(current)))
    return false;
  if (publishedVersion)
    *publishedVersion = versionFromStat(written);
  committed = true;
  if (!QFile::remove(stagedPath))
    qWarning("Unable to remove the temporary exclusive export file");
  return true;
}
#endif
} // namespace
#endif

QString ExportDestination::comparablePath(const QFileInfo &info)
{
  QString path = info.canonicalFilePath();
  if (path.isEmpty()) {
    const auto directory = info.absoluteDir().canonicalPath();
    path = directory.isEmpty() ? info.absoluteFilePath() : QDir(directory).filePath(info.fileName());
  }
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
  return QDir::cleanPath(path).normalized(QString::NormalizationForm_C).toCaseFolded();
#else
  return QDir::cleanPath(path);
#endif
}

SliceFileVersion ExportDestination::fileVersion(const QString &path)
{
  SliceFileVersion version;
#ifdef Q_OS_UNIX
  struct stat info {};
  if (::stat(QFile::encodeName(path).constData(), &info) != 0)
    return version;
  return versionFromStat(info);
#elif defined(Q_OS_WIN)
  const QString native = QDir::toNativeSeparators(path);
  const HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()), FILE_READ_ATTRIBUTES,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
  if (handle == INVALID_HANDLE_VALUE)
    return version;
  BY_HANDLE_FILE_INFORMATION info {};
  const bool ok = GetFileInformationByHandle(handle, &info);
  CloseHandle(handle);
  if (!ok || (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
    return version;
  version.volume = info.dwVolumeSerialNumber;
  version.file = (quint64(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
  version.size = (qint64(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
  version.modified = (qint64(info.ftLastWriteTime.dwHighDateTime) << 32) | info.ftLastWriteTime.dwLowDateTime;
#endif
  return version;
}

QStringList ExportDestination::protectedPaths(const ProjectService *project)
{
  if (!project)
    return {};
  QStringList paths{project->currentProjectPath(), project->sourceFilePath()};
  const auto *plates = project->plateListConst();
  for (int i = 0; plates && i < plates->plateCount(); ++i) {
    const auto *plate = plates->plate(i);
    if (plate && plate->sliceOutputChecks())
      paths.append(plate->sliceOutputChecks()->outputPath);
  }
  // Saving an imported model as a project changes sourceFilePath. Keep the
  // file used by Reload From Disk protected, including multi-volume imports.
  const QString basePath = !project->currentProjectPath().isEmpty()
      ? project->currentProjectPath()
      : project->sourceFilePath();
  const QDir base = QFileInfo(basePath).absoluteDir();
  const auto addInput = [&](const std::string &name) {
    if (!name.empty())
      paths.append(base.absoluteFilePath(QString::fromStdString(name)));
  };
  if (const auto *model = project->rawModel()) {
    for (const auto *object : model->objects) {
      if (!object)
        continue;
      addInput(object->input_file);
      for (const auto *volume : object->volumes)
        if (volume)
          addInput(volume->source.input_file);
    }
  }
  paths.removeAll(QString());
  paths.removeDuplicates();
  return paths;
}

bool ExportDestination::prepare(const QString &targetPath, const QStringList &protectedPaths,
                                bool allowReplacement, ExportDestination &destination, QString &error)
{
  const auto fail = [&](const QString &reason) {
    error = reason;
    return false;
  };
  if (targetPath.trimmed().isEmpty() || targetPath.contains(QChar::Null))
    return fail(QObject::tr("Choose a G-code export path"));
  const QFileInfo target(targetPath);
  if (target.isDir() || target.fileName().isEmpty())
    return fail(QObject::tr("G-code export target is a directory"));
  if (target.isSymLink() || target.isAlias() || (target.exists() && !target.isFile()))
    return fail(QObject::tr("Choose a different G-code export path"));

  ExportDestination candidate;
  candidate.path = target.absoluteFilePath();
  candidate.parent = target.absoluteDir().canonicalPath();
  // Cleaning "symlink/../file" lexically may select a different file
  // than the one the OS presented for approval. Reject ambiguous picks.
  if (targetPath.split(QLatin1Char('/')).contains(QStringLiteral(".."))
      || targetPath.split(QLatin1Char('\\')).contains(QStringLiteral(".."))) {
    std::error_code ec;
    const auto parent = std::filesystem::canonical(target.filesystemFilePath().parent_path(), ec);
    if (ec || QFileInfo(parent).canonicalFilePath() != candidate.parent)
      return fail(QObject::tr("Choose a different G-code export path"));
  }
  if (target.exists()) {
    if (!allowReplacement)
      return fail(QObject::tr("G-code export targets collide"));
    candidate.approved = fileVersion(candidate.path);
    if (!candidate.replacesFile())
      return fail(QObject::tr("Choose a different G-code export path"));
  }
  const QString key = comparablePath(target);
  for (const auto &path : protectedPaths) {
    if (path.isEmpty())
      continue;
    if (key == comparablePath(QFileInfo(path)))
      return fail(QObject::tr("Choose a different G-code export path"));
    if (candidate.replacesFile()) {
      const auto source = fileVersion(path);
      if (source.size >= 0 && source.volume == candidate.approved.volume && source.file == candidate.approved.file)
        return fail(QObject::tr("Choose a different G-code export path"));
    }
  }
  destination = std::move(candidate);
  return true;
}

bool ExportDestination::publish(const QString &stagedPath, SliceFileVersion *publishedVersion) const
{
  const QFileInfo target(path);
  if (parent.isEmpty() || target.absoluteDir().canonicalPath() != parent)
    return false;
  const QString resolved = QDir(parent).filePath(target.fileName());
  // A rename or link preserves the staged inode. Exclusive copy returns
  // the version of its new file from the exclusive descriptor instead.
  SliceFileVersion stagedVersion;
  if (publishedVersion) {
    stagedVersion = fileVersion(stagedPath);
    if (stagedVersion.size < 0)
      return false;
  }
  if (!replacesFile()) {
    if (publishNewFile(stagedPath, resolved)) {
      if (publishedVersion)
        *publishedVersion = stagedVersion;
      return true;
    }
#ifdef Q_OS_MACOS
    if (errno == EEXIST)
      return false;
    return publishExclusiveCopy(stagedPath, parent, target.fileName(), publishedVersion);
#else
    return false;
#endif
  }

  // Rename the directory entry itself. QSaveFile follows symlinks when
  // opening the destination, including links installed after preflight.
  if (QFileInfo(resolved).isSymLink() || !(fileVersion(resolved) == approved))
    return false;
  std::error_code ec;
  std::filesystem::rename(QFileInfo(stagedPath).filesystemFilePath(),
                          QFileInfo(resolved).filesystemFilePath(), ec);
  if (ec)
    return false;
  if (publishedVersion)
    *publishedVersion = stagedVersion;
  return true;
}

std::function<bool()> ExportDestination::workerGuard(QObject *owner, std::function<bool()> authorized,
                                                     std::shared_ptr<std::atomic_bool> cancel)
{
  if (!authorized)
    return {};
  if (!owner || owner->thread() != QThread::currentThread())
    return [] { return false; };

  // The service/editor may be destroyed without waiting for its writer.
  // Queue to a separately owned GUI-thread receiver. Only that thread
  // reads the guarded pointer or calls/destroys the authorization closure.
  struct Dispatch : QObject {
    QPointer<QObject> owner;
    std::function<bool()> authorized;
    std::shared_ptr<std::atomic_bool> cancel;
    std::atomic_bool closed{false};

    bool stopped() const { return closed.load() || (cancel && cancel->load()); }
    bool check() const
    {
      if (stopped() || !owner)
        return false;
      // Authorization can itself cancel the request or destroy the owner.
      return authorized() && owner && !stopped();
    }
  };
  auto dispatch = std::shared_ptr<Dispatch>(new Dispatch, [](Dispatch *context) { context->deleteLater(); });
  dispatch->owner = owner;
  dispatch->authorized = std::move(authorized);
  dispatch->cancel = std::move(cancel);
  const auto close = [context = dispatch.get()] { context->closed.store(true); };
  QObject::connect(owner, &QObject::destroyed, dispatch.get(), close, Qt::DirectConnection);
  if (auto *thread = owner->thread())
    QObject::connect(thread, &QThread::finished, dispatch.get(), close, Qt::DirectConnection);
  if (auto *app = QCoreApplication::instance())
    QObject::connect(app, &QCoreApplication::aboutToQuit, dispatch.get(), close, Qt::DirectConnection);

  return [dispatch = std::move(dispatch)] {
    if (dispatch->stopped())
      return false;
    if (QThread::currentThread() == dispatch->thread())
      return dispatch->check();
    struct Decision {
      QSemaphore ready;
      bool allowed = false;
    };
    auto decision = std::make_shared<Decision>();
    if (!QMetaObject::invokeMethod(dispatch.get(), [weak = std::weak_ptr(dispatch), decision] {
          if (auto current = weak.lock())
            decision->allowed = current->check();
          decision->ready.release();
        }, Qt::QueuedConnection))
      return false;
    // SliceService cancels and joins workers in its destructor. It cannot
    // service a queued authorization while waiting for this job to exit.
    while (!decision->ready.tryAcquire(1, 25)) {
      if (dispatch->stopped())
        return false;
    }
    return decision->allowed && !dispatch->stopped();
  };
}

} // namespace OWzx
