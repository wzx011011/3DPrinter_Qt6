#include "core/services/project/VolumeRemoval.h"
#include "core/services/ProjectService.h"

#include <algorithm>

namespace OWzx {
namespace {
QList<quint64> volumeIds(const Slic3r::ModelObject &object)
{
  QList<quint64> ids;
  ids.reserve(object.volumes.size());
  for (const auto *v : object.volumes)
    ids.append(v ? v->id().id : 0);
  return ids;
}
}

bool VolumeRemoval::take(ProjectService &project, int objectIndex, QList<int> indices)
{
  const auto reject = [&](const QString &error) {
    project.lastError_ = error;
    emit project.projectChanged();
    return false;
  };
  auto *model = project.model_;
  if (project.loading_)
    return reject(ProjectService::tr("加载中，无法删除部件"));
  if (!model || size_t(objectIndex) >= model->objects.size() || !model->objects[objectIndex])
    return reject(ProjectService::tr("删除失败：对象索引无效"));
  auto *object = model->objects[objectIndex];
  auto &volumes = object->volumes;
  const auto ids = volumeIds(*object);
  if (model_ && (model_ != model->id().id || host_ != project.undoObjectId(objectIndex)
                 || ids != before_ || !removed_.empty()))
    return false;

  std::sort(indices.begin(), indices.end());
  indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
  if (indices.isEmpty() || indices.first() < 0 || size_t(indices.last()) >= volumes.size())
    return reject(ProjectService::tr("删除失败：部件索引无效"));
  if (ids.contains(0))
    return reject(ProjectService::tr("删除失败：部件无效"));
  int solids = int(std::count_if(volumes.begin(), volumes.end(), [](const auto *v) {
    return v->is_model_part();
  }));
  if (indices.size() == qsizetype(volumes.size()))
    return reject(ProjectService::tr("不能删除最后一个实体部件"));
  for (int index : indices) {
    const auto *v = volumes[index];
    if (object->is_cut() && (v->is_model_part() || v->is_negative_volume()))
      return reject(ProjectService::tr("当前切割对象暂不支持删除该部件"));
    if (v->is_model_part() && --solids == 0)
      return reject(ProjectService::tr("不能删除最后一个实体部件"));
  }

  objectIndex_ = objectIndex;
  model_ = model->id().id;
  host_ = project.undoObjectId(objectIndex);
  before_ = ids;
  removed_.reserve(indices.size());
  if (volumes.size() == size_t(indices.size()) + 1) {
    // ModelObject::delete_volume folds the last part's transform into EVERY
    // instance. GUI_ObjectList also promotes its settings to the object.
    // Save only these changed fields. The mesh and paint stay in place.
    size_t survivor = 0;
    while (survivor < size_t(indices.size()) && indices[int(survivor)] == int(survivor))
      ++survivor;
    auto *v = volumes[survivor];
    if (!collapse_)
      collapse_.emplace(*v);
    auto &frame = *collapse_;
    frame.local = v->get_transformation();
    frame.instances.clear();
    frame.instances.reserve(object->instances.size());
    for (auto *instance : object->instances)
      frame.instances.push_back(instance->get_transformation());
    frame.objectConfig.assign_config(object->config);
    frame.volumeConfig.assign_config(v->config);
    if (!v->config.empty()) {
      object->config.apply(v->config);
      v->config.reset();
    }
    for (auto *instance : object->instances)
      instance->set_transformation(Slic3r::Geometry::Transformation(
          instance->get_transformation().get_matrix() * frame.local.get_matrix()));
    v->set_transformation(Slic3r::Geometry::Transformation{});
    frame.after.restore(*v);
  }

  for (int i : indices)
    removed_.push_back({i, std::unique_ptr<Slic3r::ModelVolume>(volumes[i])});
  for (auto it = indices.crbegin(); it != indices.crend(); ++it)
    volumes.erase(volumes.begin() + *it);
  after_ = volumeIds(*object);
  // The placement mirror uses a packed (object, volume) key. Retain
  // only this host's entries, leaving other objects' edits independent.
  auto &overrides = project.m_mockVolumeOverrides;
  for (auto it = overrides.begin(); it != overrides.end();) {
    if ((it.key() >> 16) != objectIndex) {
      ++it;
      continue;
    }
    overrides_.insert(it.key(), std::move(it.value()));
    it = overrides.erase(it);
  }
  if (!collapse_) {
    for (auto it = overrides_.cbegin(); it != overrides_.cend(); ++it) {
      const int index = it.key() & 0xffff;
      const auto pos = std::lower_bound(indices.cbegin(), indices.cend(), index);
      if (pos == indices.cend() || *pos != index)
        overrides.insert(it.key() - int(pos - indices.cbegin()), it.value());
    }
  }
  object->invalidate_bounding_box();
  Slic3r::save_object_mesh(*object);
  if (collapse_) project.syncTransformsFromModel();
  project.lastError_.clear();
  emit project.projectChanged();
  return true;
}

bool VolumeRemoval::restore(ProjectService &project)
{
  auto *model = project.model_;
  if (!model || project.loading_ || model->id().id != model_ || removed_.empty()
      || project.undoObjectId(objectIndex_) != host_)
    return false;
  auto *object = model->objects[objectIndex_];
  if (volumeIds(*object) != after_
      || (collapse_ && object->instances.size() != collapse_->instances.size()))
    return false;

  auto &volumes = object->volumes;
  volumes.reserve(before_.size());
  if (collapse_) {
    const auto &frame = *collapse_;
    auto *v = volumes.front();
    frame.before.restore(*v);
    v->set_transformation(frame.local);
    v->config.assign_config(frame.volumeConfig);
    object->config.assign_config(frame.objectConfig);
    for (size_t i = 0; i < frame.instances.size(); ++i)
      object->instances[i]->set_transformation(frame.instances[i]);
  }
  for (auto &entry : removed_) {
    if (entry.volume->get_object() == object) {
      volumes.insert(volumes.begin() + entry.index, entry.volume.release());
    } else {
      // A deep restore may have replaced the parent. The engine copy
      // constructor rebinds it and shares the immutable mesh and hull.
      object->add_volume(*entry.volume);
      std::rotate(volumes.begin() + entry.index, volumes.end() - 1, volumes.end());
    }
  }
  removed_.clear();
  project.m_mockVolumeOverrides.removeIf([&](auto it) { return (it.key() >> 16) == objectIndex_; });
  project.m_mockVolumeOverrides.insert(overrides_);
  overrides_.clear();
  object->invalidate_bounding_box();
  Slic3r::save_object_mesh(*object);
  if (collapse_) project.syncTransformsFromModel();
  project.lastError_.clear();
  emit project.projectChanged();
  return true;
}

} // namespace OWzx
