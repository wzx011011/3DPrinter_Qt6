#pragma once

#include "core/services/ExportDestination.h"
#include <QMap>

namespace OWzx::ProjectInternal {

struct ProjectSavePayload;

// Capture the approved destination before snapshot hooks run. Only a complete
// archive with unchanged inputs can be published at that location.
struct ArchiveTarget
{
  ExportDestination destination;
  QMap<QString, SliceFileVersion> inputs;

  bool prepare(ProjectService *project, const QString &path, const QMap<int, QString> &sources,
               bool allowReplacement, QString &error);
  bool publish(ProjectSavePayload &payload, QString &error, const std::atomic_bool *cancel = nullptr,
               const std::function<bool()> &authorized = {}) const;
};

} // namespace OWzx::ProjectInternal
