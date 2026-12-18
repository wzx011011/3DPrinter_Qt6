// ProjectService TU split (PHASE-E-SIZE: ProjectService.cpp stays <= 2000
// lines) -- per-instance transform accessors. One cohesive domain: the
// (objectIndex, instanceIndex) transform twins of the objectPosition/
// Rotation/Scale block (PER-INSTANCE-SEL). Upstream Selection carries
// (object, instance) pairs, so these address ONE ModelInstance row.
#include <libslic3r/Point.hpp>

#include "core/services/ProjectService.h"

// ── PER-INSTANCE-SEL: per-instance transform accessors ─────────────────────
// (objectIndex, instanceIndex) transform twins of the objectPosition/Rotation/
// Scale block above. Out-of-range instanceIndex resolves to instance 0 (the
// legacy first-instance proxy), so these never regress the single-instance
// call sites. Instance 0 writes delegate to setObjectPosition/Rotation/Scale,
// which keeps the objectPositions_/objectRotations_/objectScales_ mock-store
// mirrors coherent; rows > 0 write the live ModelInstance only.

namespace {
// Resolved instance row for a read: -1 when neither the model nor the row
// exists; out-of-range clamps to 0 (first-instance proxy).
int resolveInstanceRowRead(const Slic3r::Model *model, int objectIndex, int instanceIndex)
{
  if (!model || objectIndex < 0 || size_t(objectIndex) >= model->objects.size())
    return -1;
  const Slic3r::ModelObject *obj = model->objects[size_t(objectIndex)];
  if (!obj)
    return -1;
  if (obj->instances.empty())
    return -1;
  if (instanceIndex < 0 || instanceIndex >= int(obj->instances.size()))
    return 0;
  return instanceIndex;
}
}  // namespace

QVector3D ProjectService::objectInstancePosition(int objectIndex, int instanceIndex) const
{
  const int row = resolveInstanceRowRead(model_, objectIndex, instanceIndex);
  if (row >= 0)
  {
    const auto *inst = model_->objects[size_t(objectIndex)]->instances[size_t(row)];
    if (inst)
    {
      const auto off = inst->get_offset();
      // slic3r(X,Y,Z) → GL(AXES-ROT): GL.x=slic3r.x, GL.y=slic3r.z, GL.z=-slic3r.y
      return QVector3D(static_cast<float>(off.x()), static_cast<float>(off.z()),
                       -static_cast<float>(off.y()));
    }
  }
  return (objectIndex >= 0 && objectIndex < objectPositions_.size())
             ? objectPositions_[objectIndex] : QVector3D(0, 0, 0);
}

QVector3D ProjectService::objectInstanceRotation(int objectIndex, int instanceIndex) const
{
  const int row = resolveInstanceRowRead(model_, objectIndex, instanceIndex);
  if (row >= 0)
  {
    const auto *inst = model_->objects[size_t(objectIndex)]->instances[size_t(row)];
    if (inst)
    {
      const auto rot = inst->get_rotation();  // radians in slic3r space
      return QVector3D(
        qRadiansToDegrees(static_cast<float>(rot.x())),
        qRadiansToDegrees(static_cast<float>(rot.y())),
        qRadiansToDegrees(static_cast<float>(rot.z())));
    }
  }
  return (objectIndex >= 0 && objectIndex < objectRotations_.size())
             ? objectRotations_[objectIndex] : QVector3D(0, 0, 0);
}

QVector3D ProjectService::objectInstanceScale(int objectIndex, int instanceIndex) const
{
  const int row = resolveInstanceRowRead(model_, objectIndex, instanceIndex);
  if (row >= 0)
  {
    const auto *inst = model_->objects[size_t(objectIndex)]->instances[size_t(row)];
    if (inst)
    {
      const auto sc = inst->get_scaling_factor();
      return QVector3D(static_cast<float>(sc.x()), static_cast<float>(sc.y()),
                       static_cast<float>(sc.z()));
    }
  }
  return (objectIndex >= 0 && objectIndex < objectScales_.size())
             ? objectScales_[objectIndex] : QVector3D(1, 1, 1);
}

bool ProjectService::setObjectInstancePosition(int objectIndex, int instanceIndex,
                                               float x, float y, float z)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size())
    return false;
  // Out-of-range (or instance 0) rows resolve to the object-level write:
  // identical semantics + mock-mirror sync + projectChanged.
  if (instanceIndex <= 0 || !model_ || size_t(objectIndex) >= model_->objects.size() ||
      !model_->objects[size_t(objectIndex)] ||
      instanceIndex >= int(model_->objects[size_t(objectIndex)]->instances.size()))
    return setObjectPosition(objectIndex, x, y, z);
  auto *obj = model_->objects[size_t(objectIndex)];
  auto *inst = obj->instances[size_t(instanceIndex)];
  if (!inst)
    return setObjectPosition(objectIndex, x, y, z);
  // GL(AXES-ROT) → slic3r: slic3r.x=GL.x, slic3r.y=-GL.z, slic3r.z=GL.y
  inst->set_offset(Slic3r::Vec3d(x, -z, y));
  obj->invalidate_bounding_box();
  emit projectChanged();
  return true;
}

bool ProjectService::setObjectInstanceRotation(int objectIndex, int instanceIndex,
                                               float x, float y, float z)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size())
    return false;
  if (instanceIndex <= 0 || !model_ || size_t(objectIndex) >= model_->objects.size() ||
      !model_->objects[size_t(objectIndex)] ||
      instanceIndex >= int(model_->objects[size_t(objectIndex)]->instances.size()))
    return setObjectRotation(objectIndex, x, y, z);
  auto *obj = model_->objects[size_t(objectIndex)];
  auto *inst = obj->instances[size_t(instanceIndex)];
  if (!inst)
    return setObjectRotation(objectIndex, x, y, z);
  inst->set_rotation(Slic3r::Vec3d(
    qDegreesToRadians(x), qDegreesToRadians(y), qDegreesToRadians(z)));
  obj->invalidate_bounding_box();
  emit projectChanged();
  return true;
}

bool ProjectService::setObjectInstanceScale(int objectIndex, int instanceIndex,
                                            float x, float y, float z)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size())
    return false;
  if (instanceIndex <= 0 || !model_ || size_t(objectIndex) >= model_->objects.size() ||
      !model_->objects[size_t(objectIndex)] ||
      instanceIndex >= int(model_->objects[size_t(objectIndex)]->instances.size()))
    return setObjectScale(objectIndex, x, y, z);
  auto *obj = model_->objects[size_t(objectIndex)];
  auto *inst = obj->instances[size_t(instanceIndex)];
  if (!inst)
    return setObjectScale(objectIndex, x, y, z);
  inst->set_scaling_factor(Slic3r::Vec3d(x, y, z));
  obj->invalidate_bounding_box();
  emit projectChanged();
  return true;
}

