#include "core/services/project/PlateContents.h"
#include "core/services/ProjectService.h"
#include "core/services/project/HistoryIdentity.h"

#include <QSet>
#include <algorithm>
#include <map>

namespace OWzx {

bool PlateContents::take(ProjectService &project, int plateIndex)
{
  auto *model = project.model_;
  auto *list = project.m_plateList.get();
  auto *plate = list ? list->plate(plateIndex) : nullptr;
  if (project.loading_ || !model || !plate || modelId_ != 0)
    return false;
  if (plate->empty())
    return true;

  // Validate the entire selection before changing any index. Multiple
  // instances of one object can belong to different, even locked, plates.
  std::map<int, std::vector<int>> removed;
  for (const auto &[oi, ii] : plate->objToInstanceSet()) {
    if (size_t(oi) >= model->objects.size()) return false;
    const auto *object = model->objects[size_t(oi)];
    if (!object || size_t(ii) >= object->instances.size() || !object->instances[size_t(ii)])
      return false;
    removed[oi].push_back(ii);
  }

  return takeSelection(project, removed);
}

bool PlateContents::takeObjects(ProjectService &project, const QList<int> &indices)
{
  auto *model = project.model_;
  auto *list = project.m_plateList.get();
  if (project.loading_) {
    project.lastError_ = ProjectService::tr("加载中，无法删除对象");
    return false;
  }
  if (!model || !list || modelId_ || indices.isEmpty())
    return false;
  std::map<int, std::vector<int>> removed;
  for (int oi : indices) {
    if (size_t(oi) >= model->objects.size() || !model->objects[oi])
      return false;
    removed.try_emplace(oi);
  }
  // Whole-object history owns only the removed memberships. Locked beds
  // and explicit outside flags cannot be inferred from XY on restore.
  for (int pi = 0; pi < list->plateCount(); ++pi) {
    auto *plate = list->plate(pi);
    for (const auto &[oi, ii] : plate->objToInstanceSet()) {
      if (removed.count(oi))
        members_.push_back({plate->printIndex(), oi, ii,
                            plate->instanceOutsideSet().count({oi, ii}) != 0});
    }
  }
  wholeObjects_ = true;
  return takeSelection(project, removed);
}

bool PlateContents::takeSelection(ProjectService &project,
                                  const std::map<int, std::vector<int>> &removed)
{
  auto *model = project.model_;
  auto *list = project.m_plateList.get();
  modelId_ = model->id().id;
  objectOverrides_ = project.m_mockObjectOverrides;
  volumeOverrides_ = project.m_mockVolumeOverrides;
  std::vector<int> newIndex(model->objects.size());
  int retained = 0;
  for (int oi = 0; oi < int(model->objects.size()); ++oi) {
    auto *object = model->objects[size_t(oi)];
    const auto found = removed.find(oi);
    if (found != removed.end()) {
      const auto origin = project.undoObjectId(oi);
      const auto &indices = found->second;
      if (wholeObjects_ || indices.size() == object->instances.size()) {
        objects_.push_back({oi, origin});
        newIndex[size_t(oi)] = -1;
        continue;
      }
      for (auto it = indices.rbegin(); it != indices.rend(); ++it) {
        auto member = object->instances.begin() + *it;
        instances_.push_back({oi, *it, origin, std::unique_ptr<Slic3r::ModelInstance>(*member)});
        object->instances.erase(member);
      }
      object->invalidate_bounding_box();
    }
    newIndex[size_t(oi)] = retained++;
  }
  detached_.objects.reserve(objects_.size());
  for (const auto &entry : objects_)
    detached_.objects.push_back(model->objects[size_t(entry.index)]);
  if (!objects_.empty()) {
    for (size_t i = 0; i < newIndex.size(); ++i)
      if (newIndex[i] >= 0)
        model->objects[size_t(newIndex[i])] = model->objects[i];
    model->objects.resize(size_t(retained));
    project.m_mockObjectOverrides.clear();
    project.m_mockVolumeOverrides.clear();
    for (auto it = objectOverrides_.cbegin(); it != objectOverrides_.cend(); ++it) {
      if (size_t(it.key()) < newIndex.size() && newIndex[size_t(it.key())] >= 0)
        project.m_mockObjectOverrides.insert(newIndex[size_t(it.key())], it.value());
    }
    for (auto it = volumeOverrides_.cbegin(); it != volumeOverrides_.cend(); ++it) {
      const auto oi = size_t(it.key() >> 16);
      if (oi < newIndex.size() && newIndex[oi] >= 0)
        project.m_mockVolumeOverrides.insert((newIndex[oi] << 16) | (it.key() & 0xffff), it.value());
    }
  }
  list->remapMembers([&](PartPlateList::InstanceKey key) -> PartPlateList::InstanceKey {
    const auto [oi, ii] = key;
    if (size_t(oi) >= newIndex.size() || newIndex[size_t(oi)] < 0)
      return {-1, -1};
    const auto found = removed.find(oi);
    if (found == removed.end()) return {newIndex[size_t(oi)], ii};
    const auto &indices = found->second;
    const auto next = std::lower_bound(indices.begin(), indices.end(), ii);
    if (next != indices.end() && *next == ii) return {-1, -1};
    return {newIndex[size_t(oi)], ii - int(next - indices.begin())};
  });
  project.syncObjectMetadataMirrors();
  if (wholeObjects_) project.lastError_.clear();
  emit project.projectChanged();
  emit project.plateDataLoaded(list->plateCount());
  if (wholeObjects_) emit project.plateSelectionChanged();
  return true;
}

bool PlateContents::restore(ProjectService &project)
{
  auto *model = project.model_;
  if (!model || model->id().id != modelId_ || project.loading_) return false;
  for (const auto &member : members_)
    if (project.plateIndexForPrintIndex(member.printIndex) < 0) return false;
  // Check the *post-insertion* host slots before taking anything out of
  // detached_. Never attach to another object after a stale history entry.
  const int restoredCount = int(model->objects.size() + objects_.size());
  std::vector<int> liveIndex(size_t(restoredCount), -1);
  std::vector<int> restoredSlot(model->objects.size());
  QSet<quint64> present;
  size_t next = 0;
  for (int slot = 0, live = 0; slot < restoredCount; ++slot) {
    if (next < objects_.size() && objects_[next].index == slot) {
      ++next;
      continue;
    }
    if (size_t(live) >= model->objects.size()) return false;
    present.insert(project.undoObjectId(live));
    restoredSlot[size_t(live)] = slot;
    liveIndex[size_t(slot)] = live++;
  }
  for (const auto &entry : objects_)
    if (present.contains(entry.origin)) return false;
  std::map<int, std::vector<int>> insertions;
  for (auto it = instances_.rbegin(); it != instances_.rend(); ++it) {
    if (it->objectIndex >= restoredCount) return false;
    const int live = liveIndex[size_t(it->objectIndex)];
    if (live < 0 || project.undoObjectId(live) != it->origin)
      return false;
    auto &positions = insertions[live];
    if (size_t(it->instanceIndex) > model->objects[size_t(live)]->instances.size() + positions.size())
      return false;
    positions.push_back(it->instanceIndex - int(positions.size()));
  }

  model->objects.reserve(size_t(restoredCount));
  for (size_t i = 0; i < objects_.size(); ++i) {
    const auto &entry = objects_[i];
    auto *object = detached_.objects[i];
    // Object deletion invalidates outstanding jobs. Preserve child IDs
    // and the history origin, but issue a fresh live host ID on resurrection.
    if (wholeObjects_) {
      const auto key = project.primitiveNameKeys_.take(object->id().id);
      HistoryIdentity{}.restore(*object);
      if (!key.isEmpty())
        project.primitiveNameKeys_.insert(object->id().id, key);
    }
    model->objects.insert(model->objects.begin() + entry.index, object);
    if (quint64(object->id().id) != entry.origin)
      project.restoredObjectOrigins_.insert(object->id().id, entry.origin);
  }
  detached_.objects.clear();
  // Reverse the descending removals. An intervening delete/undo may have
  // reconstructed the surviving host under a new engine ID.
  for (auto it = instances_.rbegin(); it != instances_.rend(); ++it) {
    auto *host = model->objects[size_t(it->objectIndex)];
    if (it->instance->get_object() == host) {
      host->instances.insert(host->instances.begin() + it->instanceIndex, it->instance.release());
    } else {
      auto *copy = host->add_instance(*it->instance);
      HistoryIdentity(*it->instance).restore(*copy);
      if (it->instance->is_assemble_initialized())
        copy->set_assemble_transformation(it->instance->get_assemble_transformation());
      copy->loaded_id = it->instance->loaded_id;
      copy->arrange_order = it->instance->arrange_order;
      copy->use_loaded_id_for_label = it->instance->use_loaded_id_for_label;
      std::rotate(host->instances.begin() + it->instanceIndex, host->instances.end() - 1,
                  host->instances.end());
    }
    host->invalidate_bounding_box();
  }
  // Reverse pure renumbering separately so an untouched plate keeps its cache.
  project.m_plateList->remapMembers([&](PartPlateList::InstanceKey key) -> PartPlateList::InstanceKey {
    auto [oi, ii] = key;
    if (size_t(oi) >= restoredSlot.size()) return {-1, -1};
    if (const auto it = insertions.find(oi); it != insertions.end()) {
      const auto &at = it->second;
      ii += int(std::upper_bound(at.begin(), at.end(), ii) - at.begin());
    }
    return {restoredSlot[size_t(oi)], ii};
  });
  for (const auto &member : members_) {
    auto *plate = project.m_plateList->plate(project.plateIndexForPrintIndex(member.printIndex));
    plate->addInstance(member.object, member.instance);
    plate->setInstanceOutside(member.object, member.instance, member.outside);
  }
  members_.clear();
  project.m_mockObjectOverrides = std::move(objectOverrides_);
  project.m_mockVolumeOverrides = std::move(volumeOverrides_);
  modelId_ = 0;
  objects_.clear();
  instances_.clear();
  project.syncObjectMetadataMirrors();
  if (wholeObjects_) {
    wholeObjects_ = false;
    project.lastError_.clear();
    emit project.projectChanged();
    emit project.plateDataLoaded(project.plateCount());
    emit project.plateSelectionChanged();
  }
  return true;
}

} // namespace OWzx
