#pragma once

#include "core/services/ExportDestination.h"
#include <QList>

namespace Slic3r {
class Model;
}

namespace OWzx {

enum class MeshExportResult { Written, Empty, WriteFailed };

struct MeshExportPlan
{
  QString format;
  QList<int> indices;
  QList<ExportDestination> targets;
  bool separateFiles = false;
  std::function<bool()> canPublish;
};

struct MeshExportOutcome
{
  MeshExportResult result = MeshExportResult::WriteFailed;
  QStringList paths;
};

// The worker reads a stable snapshot and publishes only the names reserved
// by this plan. Every completed file is reported, even on partial failure.
bool prepareMeshExport(const ProjectService &project, QList<int> indices, const QString &path,
                       const QString &format, bool separateFiles, bool allowReplacement,
                       MeshExportPlan &plan, QString &error);
MeshExportOutcome exportModelMesh(const Slic3r::Model &model, const MeshExportPlan &plan);

} // namespace OWzx
