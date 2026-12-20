#include "GizmoCenter.h"

#include <algorithm>
#include <cmath>

namespace GizmoCenter
{
QVector3D fromSelectedIndices(const QList<int> &selectedSourceObjectIndices,
                              const QList<PrepareSceneData::ModelBatch> &batches,
                              int instanceIndex, const InstanceSet &rows)
{
  if (selectedSourceObjectIndices.isEmpty())
    return {}; // no selection - gizmo sits at origin

  PrepareSceneData::ModelBounds bounds;
  bool found = false;
  for (const auto &b : batches)
  {
    if (!selectedSourceObjectIndices.contains(b.sourceObjectIndex))
      continue;
    // PER-INSTANCE-SEL: an instance-scoped pivot unions only the selected
    // instance row's batches (upstream pivots on the clicked instance).
    if (!matchesInstance(rows, instanceIndex, b.sourceObjectIndex, b.instanceIndex))
      continue;

    if (!found)
    {
      bounds = b.bounds;
      found = true;
      continue;
    }

    // Selection::get_bounding_box() merges all selected volume bounds before
    // taking the center, so do the same for every render batch of every
    // selected object.
    bounds.minX = std::min(bounds.minX, b.bounds.minX);
    bounds.minY = std::min(bounds.minY, b.bounds.minY);
    bounds.minZ = std::min(bounds.minZ, b.bounds.minZ);
    bounds.maxX = std::max(bounds.maxX, b.bounds.maxX);
    bounds.maxY = std::max(bounds.maxY, b.bounds.maxY);
    bounds.maxZ = std::max(bounds.maxZ, b.bounds.maxZ);
  }

  if (!found)
    return {}; // none of the selected indices is in current batches (stale selection)

  // Midpoint of the unioned world-space AABB, matching Selection::get_bounding_box().center().
  return QVector3D(
      (bounds.minX + bounds.maxX) * 0.5f,
      (bounds.minY + bounds.maxY) * 0.5f,
      (bounds.minZ + bounds.maxZ) * 0.5f);
}

QVector3D fromSelectedBatch(int selectedSourceObjectIndex,
                            const QList<PrepareSceneData::ModelBatch> &batches)
{
  if (selectedSourceObjectIndex < 0)
    return {}; // no selection - gizmo sits at origin
  return fromSelectedIndices(QList<int>{selectedSourceObjectIndex}, batches);
}

Sphere sphereFromSelectedIndices(const QList<int> &selectedSourceObjectIndices,
                                 const QList<PrepareSceneData::ModelBatch> &batches,
                                 int instanceIndex)
{
  Sphere out;
  if (selectedSourceObjectIndices.isEmpty())
    return out;

  PrepareSceneData::ModelBounds bounds;
  bool found = false;
  for (const auto &b : batches)
  {
    if (!selectedSourceObjectIndices.contains(b.sourceObjectIndex))
      continue;
    // PER-INSTANCE-SEL: instance-scoped sphere (see fromSelectedIndices).
    if (instanceIndex >= 0 && b.instanceIndex != instanceIndex)
      continue;
    if (!found)
    {
      bounds = b.bounds;
      found = true;
      continue;
    }
    bounds.minX = std::min(bounds.minX, b.bounds.minX);
    bounds.minY = std::min(bounds.minY, b.bounds.minY);
    bounds.minZ = std::min(bounds.minZ, b.bounds.minZ);
    bounds.maxX = std::max(bounds.maxX, b.bounds.maxX);
    bounds.maxY = std::max(bounds.maxY, b.bounds.maxY);
    bounds.maxZ = std::max(bounds.maxZ, b.bounds.maxZ);
  }
  if (!found)
    return out;

  out.center = QVector3D((bounds.minX + bounds.maxX) * 0.5f,
                         (bounds.minY + bounds.maxY) * 0.5f,
                         (bounds.minZ + bounds.maxZ) * 0.5f);
  const float dx = bounds.maxX - bounds.minX;
  const float dy = bounds.maxY - bounds.minY;
  const float dz = bounds.maxZ - bounds.minZ;
  out.radius = 0.5f * std::sqrt(dx * dx + dy * dy + dz * dz);
  out.valid = out.radius > 0.0f;
  return out;
}
} // namespace GizmoCenter
