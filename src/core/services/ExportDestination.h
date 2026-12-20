#pragma once

#include "core/model/SliceOutputChecks.h"

#include <QFileInfo>
#include <QStringList>

#include <atomic>
#include <functional>
#include <memory>

class ProjectService;

namespace OWzx
{

// Prepared before dispatch. Only an explicitly selected, existing ordinary
// file is eligible for replacement. A missing name remains create-only.
struct ExportDestination
{
  QString path;
  QString parent;
  SliceFileVersion approved;

  bool replacesFile() const { return approved.size >= 0; }
  bool publish(const QString &stagedPath, SliceFileVersion *publishedVersion = nullptr) const;

  static QString comparablePath(const QFileInfo &info);
  static SliceFileVersion fileVersion(const QString &path);
  static QStringList protectedPaths(const ProjectService *project);
  static bool prepare(const QString &targetPath, const QStringList &protectedPaths,
                      bool allowReplacement, ExportDestination &destination, QString &error);

  // Construct on the owner thread. A writer can request a final decision
  // without borrowing the owner's lifetime across threads. Cancellation
  // also releases the writer during synchronous teardown.
  static std::function<bool()> workerGuard(QObject *owner, std::function<bool()> authorized,
                                          std::shared_ptr<std::atomic_bool> cancel = {});
};

} // namespace OWzx
