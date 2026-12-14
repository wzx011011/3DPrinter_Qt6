#include "PresetService.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

QHash<QString, QString> PresetService::loadFilamentIdentities()
{
  // PresetBundle::load_system_filaments_json loads the shared library first.
  // This worker reads only installed resources. Never read live presets or
  // mutate libslic3r's process-global resource directory from this thread.
  const auto profiles = resolveProfilesDir();
  if (profiles.isEmpty())
    return {};
  const QDir root(profiles);
  auto vendors = root.entryList({"*.json"}, QDir::Files, QDir::Name);
  const QString library = "OrcaFilamentLibrary.json";
  if (vendors.removeOne(library))
    vendors.prepend(library);

  QHash<QString, QString> identities;
  QMap<QString, QHash<QString, QVariant>> shared;
  for (const auto &file : vendors) {
    const auto key = file.chopped(5);
    const QDir bundle(root.filePath(key));
    if (!bundle.exists() || key == "Private")
      continue;
    QFile manifest(root.filePath(file));
    if (!manifest.open(QIODevice::ReadOnly))
      return {};
    const auto index = QJsonDocument::fromJson(manifest.readAll());
    if (!index.isObject())
      return {};
    const auto entries = index.object().value("filament_list").toArray();
    auto resolved = shared;
    QMap<QString, QString> parents;
    for (const auto &item : entries) {
      const auto entry = item.toObject();
      const auto name = entry.value("name").toString();
      const auto path = entry.value("sub_path").toString();
      if (name.isEmpty() || !path.startsWith("filament/") || path.contains(".."))
        return {};
      const auto values = resolveInheritance(name, bundle.filePath(path), resolved, parents);
      if (values.isEmpty())
        return {};
      const auto id = values.value("filament_id").toString();
      if (!id.isEmpty() && id != "null")
        identities.insert(name, id);
    }
    if (file == library)
      shared = std::move(resolved);
  }
  return identities;
}
