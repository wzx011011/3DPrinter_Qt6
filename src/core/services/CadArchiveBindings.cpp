#include "core/services/CadArchiveBindings.h"

#include "core/services/ProjectService.h"
#include "core/services/project/ProjectServiceInternal.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <algorithm>

namespace OWzx::CadArchiveBindings {
namespace {
struct BoundRecord {
  quint64 objectId;
  int objectIndex;
  qsizetype recordIndex;
};
} // namespace

void attachForExport(ProjectService &project, const QString &archivePath)
{
  // loadFile can replace the whole document more than once in a CLI run.
  // A later mesh append, in contrast, keeps the preceding document binding.
  project.setParametricCadPersistence({}, {});
  if (!archivePath.endsWith(QStringLiteral(".3mf"), Qt::CaseInsensitive))
    return;
  const auto bytes = ProjectInternal::readOwzxParametricCadBytes(archivePath);
  if (bytes.isEmpty())
    return;

  const auto records = QJsonDocument::fromJson(bytes).object().value(QStringLiteral("records")).toArray();
  const auto names = project.objectNames();
  QList<BoundRecord> bound;
  QSet<QString> seen;
  for (qsizetype row = 0; row < records.size(); ++row) {
    const auto record = records.at(row).toObject();
    const auto id = record.value(QStringLiteral("cadId")).toString();
    const auto slot = record.value(QStringLiteral("objectIndex"));
    const int index = objectIndex(names, slot.isUndefined() ? -1 : slot.toInt(-2),
                                  record.value(QStringLiteral("name")).toString());
    if (index < 0 || id.isEmpty() || seen.contains(id)
        || record.value(QStringLiteral("script")).toString().isEmpty())
      continue;
    const auto objectId = project.undoObjectId(index);
    if (!objectId)
      continue;
    seen.insert(id);
    bound.append({objectId, index, row});
  }
  if (bound.isEmpty())
    return;

  project.setParametricCadPersistence([&project, bytes, names, bound, count = records.size()] {
    const auto currentNames = project.objectNames();
    // Preserve even unknown fields, whitespace and numeric spelling in an
    // unchanged project. Decode again only when filtering or rebinding.
    if (bound.size() == count && names == currentNames &&
        std::all_of(bound.cbegin(), bound.cend(), [&](const BoundRecord &binding) {
          return project.undoObjectId(binding.objectIndex) == binding.objectId;
        }))
      return bytes;
    auto document = QJsonDocument::fromJson(bytes).object();
    const auto source = document.take(QStringLiteral("records")).toArray();
    QHash<quint64, int> live;
    for (int i = 0; i < currentNames.size(); ++i)
      live.insert(project.undoObjectId(i), i);
    QJsonArray surviving;
    for (const auto &binding : bound) {
      const int index = live.value(binding.objectId, -1);
      if (index < 0)
        continue;
      auto data = source.at(binding.recordIndex).toObject();
      data.insert(QStringLiteral("objectIndex"), index);
      data.insert(QStringLiteral("name"), currentNames.at(index));
      surviving.append(data);
    }
    if (surviving.isEmpty())
      return QByteArray{};
    document.insert(QStringLiteral("records"), surviving);
    return QJsonDocument(document).toJson(QJsonDocument::Compact);
  }, {});
}
} // namespace OWzx::CadArchiveBindings
