#pragma once

#include "core/services/ExportDestination.h"
#include "core/services/SliceService.h"

#include <libslic3r/Model.hpp>
#include <libslic3r/Print.hpp>
#include <libslic3r_version.h>
#include <cereal/archives/binary.hpp>
#include <cereal/types/string.hpp>
#include <cereal/types/vector.hpp>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTemporaryDir>
#include <cstring>
#include <limits>
#include <ostream>

namespace OWzx::SliceDataCache {

// Print.cpp identifies each JSON by its first instance. IDs may repeat
// across processes, and region hashes omit inputs such as global layer
// height and instance transforms. Bind a complete plate to its inputs
// before letting load_cached_data clear any layers.
class DigestBuffer final : public std::streambuf
{
public:
  QByteArray result()
  {
    flush();
    return hash_.result();
  }

private:
  void flush()
  {
    hash_.addData(QByteArrayView(bytes_, used_));
    used_ = 0;
  }

  std::streamsize xsputn(const char *bytes, std::streamsize count) override
  {
    // Batch the archive's small scalar writes. Large mesh buffers go
    // directly to the digest without an additional copy.
    if (count > std::streamsize(sizeof(bytes_)) - used_)
      flush();
    if (count >= std::streamsize(sizeof(bytes_)))
      hash_.addData(QByteArrayView(bytes, count));
    else if (count > 0) {
      std::memcpy(bytes_ + used_, bytes, count);
      used_ += count;
    }
    return count;
  }

  QCryptographicHash hash_{QCryptographicHash::Sha256};
  char bytes_[8192];
  std::streamsize used_ = 0;
};

// Use the engine's typed archive. Text serialization loses precision in
// floats and cannot reliably distinguish unset values. Keep the small
// digest, not a second copy of the config, before Print adjusts tool maps.
inline bool appendConfig(cereal::BinaryOutputArchive &archive, const Slic3r::DynamicPrintConfig &config)
{
  archive(config.size());
  Slic3r::ConfigOptionDef codec;
  for (auto it = config.cbegin(); it != config.cend(); ++it) {
    const auto *option = it->second.get();
    if (!option || option->type() == Slic3r::coNone)
      return false;
    // The dynamic option may have a different nullable specialization
    // than its schema (e.g. extruder_printable_height in PrintConfig.cpp).
    // Select the engine codec by the actual stored type.
    codec.type = option->type();
    codec.nullable = option->nullable();
    archive(it->first, codec.type, codec.nullable);
    if (codec.type == Slic3r::coEnum)
      archive(option->getInt()); // Both ConfigOptionEnum<T> and Generic.
    else
      codec.save_option_to_archive(archive, option);
  }
  return true;
}

inline QByteArray configDigest(const Slic3r::DynamicPrintConfig &config)
{
  DigestBuffer buffer;
  std::ostream stream(&buffer);
  cereal::BinaryOutputArchive archive(stream);
  return appendConfig(archive, config) ? buffer.result() : QByteArray{};
}

inline QString inputKey(const PersistentSlice &slot)
{
  if (slot.cacheConfigDigest.isEmpty())
    return {};
  DigestBuffer buffer;
  std::ostream stream(&buffer);
  cereal::BinaryOutputArchive archive(stream);
  const auto &model = *slot.model;
  const auto &print = *slot.print;
  archive(std::string("owzx-slicedata-v1/") + SLIC3R_BUILD_ID, print.get_plate_index(),
          print.get_plate_origin(), print.is_BBL_printer());
  archive.saveBinary(slot.cacheConfigDigest.constData(), slot.cacheConfigDigest.size());
  const auto codes = model.get_curr_plate_custom_gcodes();
  archive(codes.mode, codes.gcodes.size());
  for (const auto &item : codes.gcodes)
    archive(item.print_z, item.type, item.extruder, item.color, item.extra);
  archive(model.objects.size());
  const auto vector = [&](const auto &values) {
    archive(values.size());
    if (!values.empty())
      archive.saveBinary(values.data(), values.size() * sizeof(values.front()));
  };
  const auto transform = [&](const auto &entity) {
    const auto &matrix = entity.get_matrix().matrix();
    archive.saveBinary(matrix.data(), sizeof(double) * 16);
  };
  for (const auto *object : model.objects) {
    if (!appendConfig(archive, object->config.get()))
      return {};
    archive(object->name, object->printable, object->origin_translation,
            object->layer_height_profile.get(), object->layer_config_ranges.size());
    for (const auto &[bounds, range] : object->layer_config_ranges) {
      archive(bounds.first, bounds.second);
      if (!appendConfig(archive, range.get()))
        return {};
    }
    archive(object->brim_points.size());
    for (const auto &point : object->brim_points)
      archive(point.pos, point.head_front_radius);
    archive(object->volumes.size());
    for (const auto *volume : object->volumes) {
      if (!appendConfig(archive, volume->config.get()))
        return {};
      archive(volume->type(), volume->material_id());
      transform(*volume);
      vector(volume->mesh().its.vertices);
      vector(volume->mesh().its.indices);
      archive(volume->supported_facets.get_data(), volume->seam_facets.get_data(),
              volume->mmu_segmentation_facets.get_data(), volume->fuzzy_skin_facets.get_data());
      for (size_t i = 0; i < Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS; ++i)
        archive(volume->texture_displacement_facet(int(i)).get_data());
      const auto &layers = volume->texture_displacement_layers;
      archive(Slic3r::texture_displacement_layers_to_json(layers, volume->texture_displacement_options));
      for (const auto &layer : layers) {
        archive(bool(layer.image_data));
        if (layer.image_data)
          vector(*layer.image_data);
      }
      vector(volume->texture_uv);
    }
    archive(object->instances.size());
    for (const auto *instance : object->instances) {
      archive(instance->printable, instance->print_volume_state,
              instance->loaded_id ? instance->loaded_id : instance->id().id);
      transform(*instance);
    }
  }
  return QString::fromLatin1(buffer.result().toHex());
}

inline QString manifestPath(const QDir &dir)
{
  return dir.filePath(QStringLiteral("owzx-slicedata.json"));
}

using Versions = QMap<QString, SliceFileVersion>;

inline Versions objectFiles(const QDir &dir, const PersistentSlice &slot)
{
  Versions versions;
  // Match exactly the paths Print::load_cached_data can open, including
  // possible shared objects. Leave unrelated files in the directory alone.
  for (const auto *object : slot.print->objects()) {
    if (object->instances().empty() || !object->instances().front().model_instance)
      return {};
    const auto *instance = object->instances().front().model_instance;
    const auto id = instance->loaded_id > 0 ? instance->loaded_id : instance->id().id;
    // Upstream exports size_t but narrows the ID to int when opening
    // the cache. Never validate a different path after that conversion.
    if (id > size_t(std::numeric_limits<int>::max()))
      return {};
    const QFileInfo file(dir.filePath(QStringLiteral("obj_%1.json").arg(id)));
    if (!file.exists() && !file.isSymLink())
      continue;
    if (!file.isFile() || file.isSymLink() || file.size() <= 0)
      return {};
    versions.insert(file.fileName(), ExportDestination::fileVersion(file.absoluteFilePath()));
  }
  return versions;
}

inline QJsonObject checksums(const QDir &dir, const Versions &files)
{
  QJsonObject result;
  for (auto it = files.cbegin(); it != files.cend(); ++it) {
    QFile file(dir.filePath(it.key()));
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file) || file.pos() != it->size)
      return {};
    result.insert(it.key(), QString::fromLatin1(hash.result().toHex()));
  }
  return result;
}

inline QJsonObject readManifest(const QDir &dir)
{
  QFile manifest(manifestPath(dir));
  if (QFileInfo(manifest).isSymLink() || !manifest.open(QIODevice::ReadOnly)
      || manifest.size() <= 0 || manifest.size() > 4 * 1024 * 1024)
    return {};
  return QJsonDocument::fromJson(manifest.readAll()).object();
}

inline bool store(const QDir &destination, const PersistentSlice &slot, const QStringList &protectedPaths)
{
  // Print::export_cached_data recursively deletes its argument. It must
  // only ever receive a private, unused path, even on a failed export.
  if (QFileInfo(destination.absolutePath()).isSymLink() || !QDir().mkpath(destination.absolutePath()))
    return false;
  QTemporaryDir stage(destination.filePath(QStringLiteral(".owzx-cache-XXXXXX")));
  if (!stage.isValid())
    return false;
  const QDir dir(stage.filePath(QStringLiteral("data")));
  const auto key = inputKey(slot);
  if (key.isEmpty() || slot.print->export_cached_data(dir.absolutePath().toStdString(), false) != 0)
    return false;
  const auto versions = objectFiles(dir, slot);
  int expected = 0;
  for (const auto *object : slot.print->objects())
    if (!object->get_shared_object())
      ++expected;
  if (!expected || expected != versions.size())
    return false;
  const auto payload = checksums(dir, versions);
  if (payload.isEmpty() || objectFiles(dir, slot) != versions)
    return false;
  const auto data = QJsonDocument(QJsonObject{{QStringLiteral("input"), key},
                                              {QStringLiteral("files"), payload}}).toJson(QJsonDocument::Compact);
  QSaveFile manifest(manifestPath(dir));
  if (!manifest.open(QIODevice::WriteOnly) || manifest.write(data) != data.size() || !manifest.commit())
    return false;

  // Preflight all names before publishing anything. Only names owned by
  // an earlier cache are replaceable. Publish the manifest last so that
  // a concurrent or interrupted write cannot look like a valid hit.
  const auto previous = readManifest(destination);
  const auto owned = previous.value(QStringLiteral("files")).toObject();
  const auto meta = QFileInfo(manifestPath(dir)).fileName();
  QStringList files = versions.keys();
  files.append(meta);
  QList<ExportDestination> targets;
  for (const auto &name : files) {
    ExportDestination target;
    QString error;
    const bool replace = !owned.isEmpty() && previous.value(QStringLiteral("input")).toString().size() == 64
        && (name == meta || owned.contains(name));
    if (!ExportDestination::prepare(destination.filePath(name), protectedPaths, replace, target, error))
      return false;
    targets.append(std::move(target));
  }
  for (qsizetype i = 0; i < files.size(); ++i)
    if (!targets[i].publish(dir.filePath(files[i])))
      return false;
  return objectFiles(destination, slot).keys() == versions.keys();
}

inline bool load(const QDir &dir, const PersistentSlice &slot)
{
  const auto data = readManifest(dir);
  const auto key = data.value(QStringLiteral("input")).toString();
  if (key.isEmpty() || key != inputKey(slot))
    return false;
  const auto expected = data.value(QStringLiteral("files")).toObject();
  const auto versions = objectFiles(dir, slot);
  if (expected.isEmpty() || expected.size() != versions.size() || checksums(dir, versions) != expected)
    return false;
  // Recheck after the engine reopens the paths. A concurrent cache
  // replacement must discard the partially populated Print as well.
  return slot.print->load_cached_data(dir.absolutePath().toStdString()) == 0
      && objectFiles(dir, slot) == versions;
}

} // namespace OWzx::SliceDataCache
