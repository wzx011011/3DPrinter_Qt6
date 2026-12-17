#include <libslic3r/Model.hpp>

#include "core/services/ProjectService.h"

#include <algorithm>
#include <utility>

QList<double> ProjectService::gizmoStartBottoms(int objectIndex, bool part) const
{
  QList<double> bottoms;
  if (!objectAutoDrop(objectIndex))
    return bottoms;
  const auto *object = model_->objects[size_t(objectIndex)];
  const size_t count = part ? object->instances.size() : std::min(size_t(1), object->instances.size());
  bottoms.reserve(qsizetype(count));
  for (size_t i = 0; i < count; ++i)
    bottoms.append(object->get_instance_min_z(i));
  return bottoms;
}

QList<OWzx::ObjectDropState> ProjectService::settleGizmoDrag(
    int objectIndex, bool part, const QList<double> &startBottoms)
{
  if (!objectAutoDrop(objectIndex))
    return {};
  auto *object = model_->objects[size_t(objectIndex)];
  const size_t count = part ? object->instances.size() : std::min(size_t(1), object->instances.size());
  if (!startBottoms.isEmpty() && size_t(startBottoms.size()) != count)
    return {};

  OWzx::ObjectDropState previous{objectIndex, undoObjectId(objectIndex), object->auto_drop, {}};
  if (part) {
    previous.instanceZ.reserve(qsizetype(count));
    for (const auto *instance : object->instances)
      previous.instanceZ.append(instance->get_offset(Slic3r::Z));
  }

  // GLCanvas3D::do_move/rotate/scale (FFF). A move can intentionally sink
  // the model. A rotation or scale preserves an existing sunk placement.
  object->invalidate_bounding_box();
  bool changed = false;
  for (size_t i = 0; i < count; ++i) {
    const double bottom = object->get_instance_min_z(i);
    const bool startedAbove = !startBottoms.isEmpty()
                              && startBottoms[qsizetype(i)] >= Slic3r::SINKING_Z_THRESHOLD;
    if (bottom != 0.0 && (startedAbove || bottom > Slic3r::SINKING_Z_THRESHOLD)) {
      object->translate_instance(i, Slic3r::Vec3d(0., 0., -bottom));
      changed = true;
    }
  }
  if (!changed)
    return {};
  if (objectIndex < objectPositions_.size())
    objectPositions_[objectIndex] = objectPosition(objectIndex);
  emit projectChanged();
  // Object transforms already record their own old and new positions.
  if (part)
    return {std::move(previous)};
  return {};
}

bool ProjectService::dropObjectToBed(int objectIndex)
{
  QList<OWzx::ObjectDropState> previous;
  return applyObjectDrop({objectIndex}, std::nullopt, previous);
}

bool ProjectService::applyObjectDrop(const QList<int> &indices, std::optional<bool> autoDrop,
                                     QList<OWzx::ObjectDropState> &previous)
{
  previous.clear();
  if (!model_ || indices.isEmpty())
    return false;
  // Collect the entire undo record before the first mutation. The engine
  // translates every instance by the same distance, including other plates.
  for (int index : indices) {
    auto *object = index >= 0 && size_t(index) < model_->objects.size()
                     ? model_->objects[size_t(index)] : nullptr;
    if (!object || object->instances.empty() || object->volumes.empty()) {
      lastError_ = tr("Invalid drop target");
      return false;
    }
    OWzx::ObjectDropState entry{index, undoObjectId(index), object->auto_drop, {}};
    for (const auto *instance : object->instances)
      entry.instanceZ.append(instance->get_offset(Slic3r::Z));
    previous.append(std::move(entry));
  }
  try {
    for (const auto &entry : std::as_const(previous)) {
      auto *object = model_->objects[size_t(entry.objectIndex)];
      object->auto_drop = autoDrop.value_or(true);
      if (object->auto_drop) {
        object->invalidate_bounding_box();
        object->ensure_on_bed();
      }
      if (!autoDrop.has_value())
        object->auto_drop = entry.autoDrop;
    }
  } catch (const std::exception &exception) {
    exchangeObjectDrop(previous);
    lastError_ = QString::fromLatin1(exception.what());
    return false;
  }
  syncTransformsFromModel();
  lastError_.clear();
  emit projectChanged();
  return true;
}

bool ProjectService::exchangeObjectDrop(QList<OWzx::ObjectDropState> &state)
{
  if (!model_ || state.isEmpty())
    return false;
  for (const auto &entry : std::as_const(state)) {
    const int index = entry.objectIndex;
    const auto *object = index >= 0 && size_t(index) < model_->objects.size()
                           ? model_->objects[size_t(index)] : nullptr;
    if (!object || undoObjectId(index) != entry.origin
        || object->instances.size() != size_t(entry.instanceZ.size()))
      return false;
  }
  for (auto &entry : state) {
    auto *object = model_->objects[size_t(entry.objectIndex)];
    std::swap(object->auto_drop, entry.autoDrop);
    for (qsizetype i = 0; i < entry.instanceZ.size(); ++i) {
      auto *instance = object->instances[size_t(i)];
      const double current = instance->get_offset(Slic3r::Z);
      instance->set_offset(Slic3r::Z, entry.instanceZ[i]);
      entry.instanceZ[i] = current;
    }
    object->invalidate_bounding_box();
  }
  syncTransformsFromModel();
  emit projectChanged();
  return true;
}
