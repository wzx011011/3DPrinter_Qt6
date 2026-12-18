#include <QElapsedTimer>
#include <utility>
#include "UndoCommands.h"
#include "ProjectService.h"
#include "CadParametricService.h"
#include "core/viewmodels/EditorViewModel.h"

#include <QDebug>
#include <QSignalBlocker>
#include <QHash>
#include <QSet>

// ── TransformCommand ────────────────────────────────────────────────────────

TransformCommand::TransformCommand(int objectIndex,
                                   const QVector3D &oldPos, const QVector3D &oldRot, const QVector3D &oldScale,
                                   ProjectService *service,
                                   QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Transform")), m_objectIndex(objectIndex),
      m_oldPos(oldPos), m_oldRot(oldRot), m_oldScale(oldScale),
      m_service(service)
{
  Q_UNUSED(parent)
}

void TransformCommand::setNewTransform(const QVector3D &newPos, const QVector3D &newRot, const QVector3D &newScale)
{
  m_newPos = newPos;
  m_newRot = newRot;
  m_newScale = newScale;
}

void TransformCommand::undo()
{
  if (m_service && m_objectIndex >= 0)
  {
    m_service->setObjectPosition(m_objectIndex, m_oldPos.x(), m_oldPos.y(), m_oldPos.z());
    m_service->setObjectRotation(m_objectIndex, m_oldRot.x(), m_oldRot.y(), m_oldRot.z());
    m_service->setObjectScale(m_objectIndex, m_oldScale.x(), m_oldScale.y(), m_oldScale.z());
    // A move across plates is undone together with its plate membership.
    m_service->reassignPlateByPosition(m_objectIndex);
  }
}

void TransformCommand::redo()
{
  if (m_service && m_objectIndex >= 0)
  {
    m_service->setObjectPosition(m_objectIndex, m_newPos.x(), m_newPos.y(), m_newPos.z());
    m_service->setObjectRotation(m_objectIndex, m_newRot.x(), m_newRot.y(), m_newRot.z());
    m_service->setObjectScale(m_objectIndex, m_newScale.x(), m_newScale.y(), m_newScale.z());
    m_service->reassignPlateByPosition(m_objectIndex);
  }
}

bool TransformCommand::mergeWith(const QUndoCommand *other)
{
  if (other->id() != id())
    return false;
  const auto *otherCmd = static_cast<const TransformCommand *>(other);
  if (otherCmd->m_objectIndex != m_objectIndex)
    return false;
  // Merge: take the new values from the other command
  m_newPos = otherCmd->m_newPos;
  m_newRot = otherCmd->m_newRot;
  m_newScale = otherCmd->m_newScale;
  return true;
}

// ── AssembleTransformCommand (ASM-01 Phase 138) ────────────────────────────
// Mirrors TransformCommand but writes the assemble transform (ModelInstance::
// m_assemble_transformation, Model.hpp:1253-1298) via setAssembleOffset/Rotation/
// Scale so assembly-canvas edits round-trip through undo/redo without disturbing
// the Prepare transform. Distinct id (7) so mergeWith never crosses the two kinds.

AssembleTransformCommand::AssembleTransformCommand(int objectIndex,
                                                   const QVector3D &oldPos, const QVector3D &oldRot, const QVector3D &oldScale,
                                                   ProjectService *service,
                                                   QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Assemble Transform")), m_objectIndex(objectIndex),
      m_oldPos(oldPos), m_oldRot(oldRot), m_oldScale(oldScale),
      m_service(service)
{
  Q_UNUSED(parent)
}

void AssembleTransformCommand::setNewTransform(const QVector3D &newPos, const QVector3D &newRot, const QVector3D &newScale)
{
  m_newPos = newPos;
  m_newRot = newRot;
  m_newScale = newScale;
}

void AssembleTransformCommand::undo()
{
  if (m_service && m_objectIndex >= 0)
  {
    m_service->setAssembleOffset(m_objectIndex, m_oldPos.x(), m_oldPos.y(), m_oldPos.z());
    m_service->setAssembleRotation(m_objectIndex, m_oldRot.x(), m_oldRot.y(), m_oldRot.z());
    m_service->setAssembleScale(m_objectIndex, m_oldScale.x(), m_oldScale.y(), m_oldScale.z());
  }
}

void AssembleTransformCommand::redo()
{
  if (m_service && m_objectIndex >= 0)
  {
    m_service->setAssembleOffset(m_objectIndex, m_newPos.x(), m_newPos.y(), m_newPos.z());
    m_service->setAssembleRotation(m_objectIndex, m_newRot.x(), m_newRot.y(), m_newRot.z());
    m_service->setAssembleScale(m_objectIndex, m_newScale.x(), m_newScale.y(), m_newScale.z());
  }
}

bool AssembleTransformCommand::mergeWith(const QUndoCommand *other)
{
  if (other->id() != id())
    return false;
  const auto *otherCmd = static_cast<const AssembleTransformCommand *>(other);
  if (otherCmd->m_objectIndex != m_objectIndex)
    return false;
  m_newPos = otherCmd->m_newPos;
  m_newRot = otherCmd->m_newRot;
  m_newScale = otherCmd->m_newScale;
  return true;
}

// ── MultiTransformCommand ───────────────────────────────────────────────────

MultiTransformCommand::MultiTransformCommand(ProjectService *service,
                                             QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Transform")), m_service(service)
{
  Q_UNUSED(parent)
}

void MultiTransformCommand::addTransform(int objectIndex,
                                         const QVector3D &oldPos, const QVector3D &oldRot, const QVector3D &oldScale,
                                         const QVector3D &newPos, const QVector3D &newRot, const QVector3D &newScale)
{
  m_entries.append({objectIndex, oldPos, oldRot, oldScale, newPos, newRot, newScale});
}

void MultiTransformCommand::undo()
{
  if (!m_service)
    return;
  for (const auto &e : m_entries)
  {
    m_service->setObjectPosition(e.index, e.oldPos.x(), e.oldPos.y(), e.oldPos.z());
    m_service->setObjectRotation(e.index, e.oldRot.x(), e.oldRot.y(), e.oldRot.z());
    m_service->setObjectScale(e.index, e.oldScale.x(), e.oldScale.y(), e.oldScale.z());
  }
}

void MultiTransformCommand::redo()
{
  if (!m_service)
    return;
  for (const auto &e : m_entries)
  {
    m_service->setObjectPosition(e.index, e.newPos.x(), e.newPos.y(), e.newPos.z());
    m_service->setObjectRotation(e.index, e.newRot.x(), e.newRot.y(), e.newRot.z());
    m_service->setObjectScale(e.index, e.newScale.x(), e.newScale.y(), e.newScale.z());
  }
}

// ── DeleteObjectsCommand ────────────────────────────────────────────────────

DeleteObjectsCommand::DeleteObjectsCommand(const QList<int> &indicesToDelete,
                                           ProjectService *service,
                                           EditorViewModel *viewModel,
                                           QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Delete Objects")), m_service(service), m_viewModel(viewModel)
{
  Q_UNUSED(parent)
  // Capture snapshots in reverse order (largest index first) for stable undo
  QList<int> sorted = indicesToDelete;
  std::sort(sorted.begin(), sorted.end(), std::greater<int>());
  for (int idx : sorted)
  {
    if (idx < 0 || !service)
      continue;
    ObjectSnapshot snap;
    snap.name = service->objectNames().value(idx);
    snap.pos = service->objectPosition(idx);
    snap.rot = service->objectRotation(idx);
    snap.scale = service->objectScale(idx);
    snap.printable = service->objectPrintable(idx);
    snap.visible = service->objectVisible(idx);
    snap.volumeCount = service->objectVolumeCount(idx);
    snap.plateIndex = service->plateIndexForObject(idx);
    snap.originalIndex = idx;
    // v5.16 (UNDO-01): full-object 3MF snapshot (mesh + volumes + config) —
    // mirrors upstream Plater::_take_snapshot whole-object fidelity. Empty in
    // mock mode / on capture failure; undo falls back to the name-only path.
    snap.full3mf = service->captureFullObjectSnapshot(idx, ProjectService::SnapshotPurpose::Undo);
    m_snapshots.append(snap);
  }
}

void DeleteObjectsCommand::undo()
{
  if (!m_service)
    return;

  // Re-insert objects. The snapshots are in reverse-index order,
  // so we re-insert from back to front (smallest index first)
  // to maintain correct ordering.
  for (int i = m_snapshots.size() - 1; i >= 0; --i)
  {
    const auto &snap = m_snapshots[i];
    int newIdx = -1;
    if (!snap.full3mf.isEmpty())
    {
      // v5.16 (UNDO-01): restore mesh + volumes + name/printable/visible/plate,
      // then re-apply the instance transform (restore leaves transforms alone).
      newIdx = m_service->restoreFullObjectSnapshot(snap.full3mf, snap.originalIndex,
                                                    snap.name, snap.printable,
                                                    snap.visible, snap.plateIndex);
      if (newIdx >= 0)
      {
        m_service->setObjectPosition(newIdx, snap.pos.x(), snap.pos.y(), snap.pos.z());
        m_service->setObjectRotation(newIdx, snap.rot.x(), snap.rot.y(), snap.rot.z());
        m_service->setObjectScale(newIdx, snap.scale.x(), snap.scale.y(), snap.scale.z());
      }
    }
    if (newIdx < 0)
    {
      // Fallback (mock mode / snapshot failure): old name-only restore.
      newIdx = m_service->addObject(snap.name);
      if (newIdx < 0)
        continue;
      m_service->setObjectPosition(newIdx, snap.pos.x(), snap.pos.y(), snap.pos.z());
      m_service->setObjectRotation(newIdx, snap.rot.x(), snap.rot.y(), snap.rot.z());
      m_service->setObjectScale(newIdx, snap.scale.x(), snap.scale.y(), snap.scale.z());
      m_service->setObjectPrintable(newIdx, snap.printable);
      m_service->setObjectVisible(newIdx, snap.visible);
      if (snap.plateIndex >= 0)
        m_service->setObjectPlateForIndex(newIdx, snap.plateIndex);
    }
    m_snapshots[i].restoredIndex = newIdx;
  }

  // Trigger view model rebuild
  if (m_viewModel)
    QMetaObject::invokeMethod(m_viewModel, "rebuildAfterArrangeUndo", Qt::QueuedConnection);
}

void DeleteObjectsCommand::redo()
{
  // The actual deletion was already performed before the command was pushed.
  // This is a no-op for the initial redo. For subsequent redos after undo,
  // we need to delete the re-inserted objects.
  if (!m_service)
    return;
  // QUndoStack::push() invokes redo() once right after the deletion — skip it
  // (Qt skip-first pattern; the old name-matching no-op could mis-delete a
  // same-named survivor on push).
  if (!m_firstRedoDone)
  {
    m_firstRedoDone = true;
    return;
  }

  // v5.16 (UNDO-01): prefer the restore indices captured by undo (identity,
  // immune to duplicate-name mismatches); name matching stays as the fallback
  // for snapshots restored through the mock path (restoredIndex < 0).
  QList<int> deleteIndices;
  bool haveRestoreIndices = true;
  for (const auto &snap : m_snapshots)
  {
    int idx = snap.restoredIndex;
    if (idx < 0)
    {
      haveRestoreIndices = false;
      break;
    }
    deleteIndices.append(idx);
  }
  if (!haveRestoreIndices)
  {
    deleteIndices.clear();
    const QStringList currentNames = m_service->objectNames();
    for (const auto &snap : m_snapshots)
    {
      // Find the first object matching this name
      for (int i = 0; i < currentNames.size(); ++i)
      {
        if (currentNames[i] == snap.name)
        {
          deleteIndices.append(i);
          break;
        }
      }
    }
  }

  // Delete highest index first so lower indices stay stable mid-loop.
  std::sort(deleteIndices.begin(), deleteIndices.end(), std::greater<int>());
  deleteIndices.erase(std::unique(deleteIndices.begin(), deleteIndices.end()),
                      deleteIndices.end());
  for (int idx : deleteIndices)
  {
    if (idx >= 0 && idx < m_service->objectNames().size())
      m_service->deleteObject(idx);
  }

  if (m_viewModel)
    QMetaObject::invokeMethod(m_viewModel, "rebuildAndNotify", Qt::QueuedConnection);
}

// ── AddObjectCommand ────────────────────────────────────────────────────────

AddObjectCommand::AddObjectCommand(int objectIndex, const QString &objectName,
                                   ProjectService *service,
                                   QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Add Object")), m_objectIndex(objectIndex),
      m_objectName(objectName), m_service(service)
{
  Q_UNUSED(parent)
  // v5.16 (UNDO-01/UNDO-05): the object exists at push time (paste pushes
  // after addObject), so capture the full state here — redo restores the
  // mesh-bearing object instead of re-adding an empty one. The capture may
  // legitimately come back empty (mock mode / IO failure): redo then falls
  // back to the old name-only path.
  if (m_service && m_objectIndex >= 0 && m_objectIndex < m_service->objectNames().size())
  {
    m_full3mf = m_service->captureFullObjectSnapshot(m_objectIndex, ProjectService::SnapshotPurpose::Undo);
    m_pos = m_service->objectPosition(m_objectIndex);
    m_rot = m_service->objectRotation(m_objectIndex);
    m_scale = m_service->objectScale(m_objectIndex);
    m_printable = m_service->objectPrintable(m_objectIndex);
    m_visible = m_service->objectVisible(m_objectIndex);
    m_plateIndex = m_service->plateIndexForObject(m_objectIndex);
  }
}

void AddObjectCommand::undo()
{
  if (!m_service || m_objectIndex < 0)
    return;
  // Delete the added object. The recorded index may have drifted if other
  // commands shifted the list; prefer the index when the name still matches
  // at that slot, else locate by name (name-collision risk is low here: the
  // object was just added — upstream undo of an add simply removes it).
  const QStringList currentNames = m_service->objectNames();
  int idx = -1;
  if (m_objectIndex < currentNames.size() && currentNames.value(m_objectIndex) == m_objectName)
    idx = m_objectIndex;
  else
    idx = currentNames.indexOf(m_objectName);
  if (idx >= 0)
    m_service->deleteObject(idx);
}

void AddObjectCommand::redo()
{
  if (!m_service)
    return;
  // QUndoStack::push() invokes redo() once while the object already exists —
  // skip that first call (Qt skip-first pattern).
  if (!m_firstRedoDone)
  {
    m_firstRedoDone = true;
    return;
  }
  if (!m_full3mf.isEmpty())
  {
    // v5.16 (UNDO-01/UNDO-05): restore the full mesh + volumes + state at the
    // tail (matches the original addObject append position).
    const int newIdx = m_service->restoreFullObjectSnapshot(
        m_full3mf, -1, m_objectName, m_printable, m_visible, m_plateIndex);
    if (newIdx >= 0)
    {
      m_service->setObjectPosition(newIdx, m_pos.x(), m_pos.y(), m_pos.z());
      m_service->setObjectRotation(newIdx, m_rot.x(), m_rot.y(), m_rot.z());
      m_service->setObjectScale(newIdx, m_scale.x(), m_scale.y(), m_scale.z());
    }
  }
  else
  {
    int newIdx = m_service->addObject(m_objectName);
    Q_UNUSED(newIdx)
  }
}

// ── SelectionCommand ────────────────────────────────────────────────────────

SelectionCommand::SelectionCommand(const QSet<int> &oldSelection, int oldPrimary,
                                   const QSet<int> &newSelection, int newPrimary,
                                   EditorViewModel *viewModel,
                                   QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Select")), m_oldSelection(oldSelection), m_oldPrimary(oldPrimary),
      m_newSelection(newSelection), m_newPrimary(newPrimary), m_viewModel(viewModel)
{
  Q_UNUSED(parent)
}

void SelectionCommand::undo()
{
  if (m_viewModel)
    m_viewModel->restoreSelection(m_oldSelection, m_oldPrimary);
}

void SelectionCommand::redo()
{
  if (m_viewModel)
    m_viewModel->restoreSelection(m_newSelection, m_newPrimary);
}

// ── RenameCommand ───────────────────────────────────────────────────────────

RenameCommand::RenameCommand(int objectIndex, const QString &oldName, const QString &newName,
                             ProjectService *service,
                             QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Rename")), m_objectIndex(objectIndex),
      m_oldName(oldName), m_newName(newName), m_service(service)
{
  Q_UNUSED(parent)
}

void RenameCommand::undo()
{
  if (m_service)
    m_service->renameObject(m_objectIndex, m_oldName);
}

void RenameCommand::redo()
{
  if (m_service)
    m_service->renameObject(m_objectIndex, m_newName);
}

// ── MoveObjectCommand ───────────────────────────────────────────────────────

namespace
{
// ProjectService::moveObject only keeps model_ (adjacent std::swap walk,
// upstream GUI_ObjectList.cpp:2028-2029) and the parallel name/printable/
// position arrays (single from↔to swap) consistent for ADJACENT moves; for
// |from-to| > 1 the two structures would permute differently. Every caller
// therefore walks the reorder as adjacent steps -- the same iteration the
// upstream OnDrop performs -- so each service call is consistent on both.
void walkObjectOrder(ProjectService *service, int fromIndex, int toIndex)
{
  if (!service || fromIndex == toIndex)
    return;
  const int delta = fromIndex < toIndex ? 1 : -1;
  for (int id = fromIndex; id != toIndex; id += delta)
    service->moveObject(id, id + delta);
}
} // namespace

MoveObjectCommand::MoveObjectCommand(int fromIndex, int toIndex,
                                     ProjectService *service,
                                     QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Move Object")), m_fromIndex(fromIndex),
      m_toIndex(toIndex), m_service(service)
{
  Q_UNUSED(parent)
}

void MoveObjectCommand::undo()
{
  // Inverse walk: adjacent steps in the opposite direction retrace the same
  // permutation (upstream "Object order changed" snapshot, :2005).
  walkObjectOrder(m_service, m_toIndex, m_fromIndex);
}

void MoveObjectCommand::redo()
{
  // X6: skip-first (see the class comment) — the caller pre-applied the
  // reorder before push(), and QUndoStack::push() runs redo() once.
  if (!m_firstRedoDone)
  {
    m_firstRedoDone = true;
    return;
  }
  walkObjectOrder(m_service, m_fromIndex, m_toIndex);
}

// ── CloneCommand ────────────────────────────────────────────────────────────

CloneCommand::CloneCommand(int sourceIndex, int clonedIndex,
                           ProjectService *service,
                           QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Clone")), m_sourceIndex(sourceIndex),
      m_clonedIndex(clonedIndex), m_service(service)
{
  Q_UNUSED(parent)
}

void CloneCommand::undo()
{
  if (m_service && m_clonedIndex >= 0)
    m_service->deleteObject(m_clonedIndex);
}

void CloneCommand::redo()
{
  if (!m_service)
    return;
  // QUndoStack::push() invokes redo() once while the clone already exists
  // (duplicateSelectedObjects duplicated before pushing) — skip that first
  // call (same skip-first pattern as Delete/AddObjectCommand). Without it,
  // every UI/AI duplicate created TWO clones.
  if (!m_firstRedoDone)
  {
    m_firstRedoDone = true;
    return;
  }
  if (m_sourceIndex >= 0)
    m_service->duplicateObject(m_sourceIndex);
}

// ── VolumeDeleteCommand ─────────────────────────────────────────────────────

VolumeDeleteCommand::VolumeDeleteCommand(int objectIndex, int volumeIndex,
                                         ProjectService *service,
                                         EditorViewModel *viewModel,
                                         QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Delete Volume")), m_objectIndex(objectIndex),
      m_volumeIndex(volumeIndex), m_service(service), m_viewModel(viewModel)
{
  Q_UNUSED(parent)
  // Capture volume data before deletion
  if (m_service)
  {
    m_volumeName = m_service->objectVolumeName(m_objectIndex, m_volumeIndex);
    // Map type label back to int type
    QString typeLabel = m_service->objectVolumeTypeLabel(m_objectIndex, m_volumeIndex);
    if (typeLabel == QLatin1String("Modifier"))
      m_volumeType = 2;
    else if (typeLabel == QLatin1String("Support Blocker"))
      m_volumeType = 3;
    else if (typeLabel == QLatin1String("Support Enforcer"))
      m_volumeType = 4;
    else
      m_volumeType = 0;
    m_extruderId = m_service->volumeExtruderId(m_objectIndex, m_volumeIndex);
    // v5.16 (UNDO-02): serialize the real mesh + type/transform/extruder so
    // undo rebuilds the true volume (addVolume fallback inherits the first
    // model_part mesh, which is wrong for a deleted part with own geometry).
    m_volumeMesh = m_service->captureVolumeMeshSnapshot(m_objectIndex, m_volumeIndex);
  }
}

void VolumeDeleteCommand::undo()
{
  if (!m_service)
    return;
  if (!m_volumeMesh.isEmpty())
  {
    // v5.16 (UNDO-02): rebuild the exact volume (its + type + transform +
    // extruder) at its original slot.
    m_service->restoreVolumeSnapshot(m_objectIndex, m_volumeIndex, m_volumeMesh,
                                     m_volumeName, m_volumeType);
  }
  else
  {
    // Fallback (mock mode / capture failure): re-create a placeholder volume.
    m_service->addVolume(m_objectIndex, m_volumeType);
    // Set the extruder if it was non-default
    if (m_extruderId >= 0)
      m_service->setVolumeExtruderId(m_objectIndex, m_volumeIndex, m_extruderId);
  }
  if (m_viewModel)
    QMetaObject::invokeMethod(m_viewModel, "rebuildAndNotify", Qt::QueuedConnection);
}

void VolumeDeleteCommand::redo()
{
  if (!m_service)
    return;
  // QUndoStack::push() invokes redo() once after the volume was already
  // deleted — skip that first call, otherwise it would delete the successor
  // volume that shifted into m_volumeIndex.
  if (!m_firstRedoDone)
  {
    m_firstRedoDone = true;
    return;
  }
  m_service->deleteObjectVolume(m_objectIndex, m_volumeIndex);
  if (m_viewModel)
    QMetaObject::invokeMethod(m_viewModel, "rebuildAndNotify", Qt::QueuedConnection);
}

// ── BooleanCommand ──────────────────────────────────────────────────────────

BooleanCommand::BooleanCommand(int srcObjectIndex, int srcVolumeIndex,
                               int toolObjectIndex, int toolVolumeIndex,
                               int operation, bool deleteToolVolume, bool keepPainting,
                               ProjectService *service, EditorViewModel *viewModel,
                               QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Boolean Operation")),
      m_srcObjectIndex(srcObjectIndex), m_srcVolumeIndex(srcVolumeIndex),
      m_toolObjectIndex(toolObjectIndex), m_toolVolumeIndex(toolVolumeIndex),
      m_operation(operation), m_deleteToolVolume(deleteToolVolume), m_keepPainting(keepPainting),
      m_service(service), m_viewModel(viewModel)
{
  Q_UNUSED(parent)
  const auto capture = [](ProjectService *svc, int idx, ObjectSnapshot &snap) {
    snap.originalIndex = idx;
    if (!svc || idx < 0)
      return;
    snap.name = svc->objectNames().value(idx);
    snap.pos = svc->objectPosition(idx);
    snap.rot = svc->objectRotation(idx);
    snap.scale = svc->objectScale(idx);
    snap.printable = svc->objectPrintable(idx);
    snap.visible = svc->objectVisible(idx);
    snap.plateIndex = svc->plateIndexForObject(idx);
    snap.full3mf = svc->captureFullObjectSnapshot(idx, ProjectService::SnapshotPurpose::Undo);
    if (svc->rawModel() && idx >= 0 && size_t(idx) < svc->rawModel()->objects.size())
      for (const auto *vol : svc->rawModel()->objects[size_t(idx)]->volumes)
        snap.volumeMaterialIds.append(QString::fromStdString(vol->material_id()));
  };
  capture(m_service, m_srcObjectIndex, m_srcSnapshot);
  capture(m_service, m_toolObjectIndex, m_toolSnapshot);
}

void BooleanCommand::undo()
{
  if (!m_service)
    return;
  const bool toolModified = m_deleteToolVolume || m_operation == 0;
  // Delete post-op objects (descending so indices stay valid), then
  // restore snapshots at their original indices.
  // Only objects the operation actually replaced get deleted+restored:
  // the source always; the tool only when its volume/object was consumed
  // (union, or diff/inter with delete-input). Deleting an untouched tool
  // and not restoring it was the diff-default undo corruption.
  int first = m_srcAfter, second = toolModified ? m_toolAfter : -1;
  if (second > first)
    std::swap(first, second);
  if (first >= 0)
    m_service->deleteObject(first);
  if (second >= 0 && second != first)
    m_service->deleteObject(second);

  const auto restoreOne = [this](const ObjectSnapshot &snap) {
    if (snap.full3mf.isEmpty())
      return;
    const int newIdx = m_service->restoreFullObjectSnapshot(
        snap.full3mf, snap.originalIndex, snap.name, snap.printable, snap.visible, snap.plateIndex);
    if (newIdx >= 0 && m_service->rawModel()
        && size_t(newIdx) < m_service->rawModel()->objects.size())
    {
      auto *obj = m_service->rawModel()->objects[size_t(newIdx)];
      const int n = std::min(int(obj->volumes.size()), int(snap.volumeMaterialIds.size()));
      for (int vi = 0; vi < n; ++vi)
        obj->volumes[size_t(vi)]->set_material_id(snap.volumeMaterialIds.at(vi).toStdString());
    }
    if (newIdx >= 0)
    {
      m_service->setObjectPosition(newIdx, snap.pos.x(), snap.pos.y(), snap.pos.z());
      m_service->setObjectRotation(newIdx, snap.rot.x(), snap.rot.y(), snap.rot.z());
      m_service->setObjectScale(newIdx, snap.scale.x(), snap.scale.y(), snap.scale.z());
    }
  };
  restoreOne(m_srcSnapshot);
  if (toolModified)
    restoreOne(m_toolSnapshot);

  if (m_viewModel)
    QMetaObject::invokeMethod(m_viewModel, "rebuildAndNotify", Qt::QueuedConnection);
}

void BooleanCommand::redo()
{
  if (!m_service)
    return;
  // QUndoStack::push() re-invokes redo() right after the operation already
  // ran -- skip that first call.
  if (!m_firstRedoDone)
  {
    m_firstRedoDone = true;
    return;
  }
  // After undo both operands are back at their original indices/volumes.
  m_service->meshBooleanVolumes(m_srcObjectIndex, m_srcVolumeIndex, m_toolObjectIndex,
                                m_toolVolumeIndex, m_operation, m_deleteToolVolume, m_keepPainting);
  if (m_viewModel)
    QMetaObject::invokeMethod(m_viewModel, "rebuildAndNotify", Qt::QueuedConnection);
}

// ── ArrangeUndoCommand ────────────────────────────────────────────────────

ArrangeUndoCommand::ArrangeUndoCommand(QList<Entry> before,
                                       QList<OWzx::ArrangePlateMeta> beforePlates, int beforeCurrentPlate,
                                       ProjectService *service, EditorViewModel *viewModel,
                                       QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Arrange")),
      m_before(std::move(before)), m_beforePlates(std::move(beforePlates)),
      m_beforeCurrent(beforeCurrentPlate), m_service(service), m_viewModel(viewModel)
{
  Q_UNUSED(parent)
}

void ArrangeUndoCommand::setAfter(QList<Entry> after,
                                  QList<OWzx::ArrangePlateMeta> afterPlates, int afterCurrentPlate)
{
  m_after = std::move(after);
  m_afterPlates = std::move(afterPlates);
  m_afterCurrent = afterCurrentPlate;
}

void ArrangeUndoCommand::apply(QList<Entry> &entries, QList<OWzx::ArrangePlateMeta> &plates, int currentPlate)
{
  if (!m_service)
    return;
  // Resolve entries by stable object identity: indices captured at
  // dispatch may have shifted (object deleted/reordered since); entries
  // whose object is gone are skipped, never applied to the object that
  // shifted into their place.
  const auto beforeInput = m_service->captureArrangeSnapshotInput();
  QHash<quint64, int> indexByStableId;
  for (int i = 0; i < beforeInput.stableIds.size(); ++i)
    if (const auto origin = beforeInput.stableIds.at(i))
      indexByStableId.insert(origin, i);
  const auto resolveIndex = [&indexByStableId](const Entry &e) -> int {
    if (e.stableId != 0)
    {
      const auto it = indexByStableId.constFind(e.stableId);
      return it == indexByStableId.cend() ? -1 : it.value();
    }
    return e.objectIndex;
  };

  // Affected plates (slice-cache invalidation): membership differences
  // vs the live state plus plates holding instances whose matrix this
  // apply actually changes. Untouched plates keep their slice validity.
  QSet<int> affectedPlates;
  for (int i = 0; i < int(plates.size()); ++i)
  {
    if (i >= int(beforeInput.plates.size())
        || beforeInput.plates[size_t(i)].members != plates[size_t(i)].members)
    {
      affectedPlates.insert(i);
    }
  }
  for (const Entry &e : entries)
  {
    const int resolved = resolveIndex(e);
    if (resolved < 0)
      continue;
    if (m_service->objectInstanceMatrixAt(resolved, e.instanceIndex) != e.matrix)
    {
      for (int i = 0; i < int(plates.size()); ++i)
        for (const auto &member : plates[size_t(i)].members)
          if ((member.first == resolved || member.first == e.objectIndex)
              && member.second == e.instanceIndex)
            affectedPlates.insert(i);
    }
  }

  // Instance-count adjustment (fill-bed adds instances; undo/redo must
  // remove/re-add them): target counts derive from the entry set.
  {
    QHash<int, int> targetCounts;
    for (const Entry &e : entries)
    {
      const int resolved = resolveIndex(e);
      if (resolved >= 0)
        targetCounts[resolved] = std::max(targetCounts.value(resolved, 0), e.instanceIndex + 1);
    }
    for (auto it = targetCounts.begin(); it != targetCounts.end(); ++it)
    {
      const int objectIndex = it.key();
      int count = m_service->objectInstanceCount(objectIndex);
      while (count > it.value())
      {
        if (!m_service->removeObjectInstanceAt(objectIndex, count - 1))
          break;
        --count;
      }
      while (count < it.value())
      {
        if (m_service->addObjectInstance(objectIndex) < 0)
          break;
        ++count;
      }
    }
  }

  // Batch: block per-instance projectChanged spray during the matrix
  // writes (same pattern as gizmo drags); one emission plus the plate
  // restore's plateDataLoaded close the batch.
  {
    const QSignalBlocker blocker(*m_service);
    for (const Entry &e : entries)
    {
      const int resolved = resolveIndex(e);
      if (resolved >= 0)
        m_service->setObjectInstanceMatrixAt(resolved, e.instanceIndex, e.matrix);
    }
  }
  QMetaObject::invokeMethod(m_service, "projectChanged", Qt::DirectConnection);
  m_service->restoreArrangePlateMetas(plates, currentPlate);

  for (int plateIndex : affectedPlates)
    m_service->setPlateSliceResultValid(plateIndex, false);
  if (m_viewModel)
  {
    // Revoke affected jobs in the same GUI turn as the transform restore.
    // The deferred rebuild must not invalidate the selected, untouched plate
    // or depend on the lifetime of this undo command.
    if (!affectedPlates.isEmpty())
      m_viewModel->invalidateSliceResultsForPlates(affectedPlates.values());
    QMetaObject::invokeMethod(m_viewModel, &EditorViewModel::rebuildAfterArrangeUndo,
                              Qt::QueuedConnection);
  }
}

void ArrangeUndoCommand::undo()
{
  apply(m_before, m_beforePlates, m_beforeCurrent);
}

void ArrangeUndoCommand::redo()
{
  if (!m_firstRedoDone)
  {
    m_firstRedoDone = true;
    return;
  }
  apply(m_after, m_afterPlates, m_afterCurrent);
}

// ── DrillCommand ────────────────────────────────────────────────────────────

DrillCommand::DrillCommand(int objectIndex, float radius, float depth,
                           int shape, int direction, bool oneLayerOnly,
                           ProjectService *service, EditorViewModel *viewModel,
                           QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Drill")),
      m_objectIndex(objectIndex), m_radius(radius), m_depth(depth),
      m_shape(shape), m_direction(direction), m_oneLayerOnly(oneLayerOnly),
      m_service(service), m_viewModel(viewModel)
{
  Q_UNUSED(parent)
  // Capture mesh snapshot BEFORE drilling
  m_meshSnapshot = m_service ? m_service->captureObjectMeshSnapshot(m_objectIndex) : QByteArray();
}

void DrillCommand::undo()
{
  if (!m_service || m_meshSnapshot.isEmpty())
    return;
  m_service->restoreObjectMeshSnapshot(m_objectIndex, m_meshSnapshot);
  if (m_viewModel)
    QMetaObject::invokeMethod(m_viewModel, "rebuildAndNotify", Qt::QueuedConnection);
}

void DrillCommand::redo()
{
  // The initial redo is a no-op (drill was already performed before push).
  // For subsequent redos after undo, re-execute the drill operation.
  if (!m_service)
    return;
  m_service->drillObject(m_objectIndex, m_radius, m_depth, m_shape, m_direction, m_oneLayerOnly);
  if (m_viewModel)
    QMetaObject::invokeMethod(m_viewModel, "rebuildAndNotify", Qt::QueuedConnection);
}

// ── SimplifyCommand ───────────────────────────────────────────────────────

SimplifyCommand::SimplifyCommand(int objectIndex, int wantedCount, float maxError,
                                 ProjectService *service, EditorViewModel *viewModel,
                                 QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Simplify")),
      m_objectIndex(objectIndex), m_wantedCount(wantedCount), m_maxError(maxError),
      m_service(service), m_viewModel(viewModel)
{
  Q_UNUSED(parent)
  // Capture mesh snapshot BEFORE simplification
  m_meshSnapshot = m_service ? m_service->captureObjectMeshSnapshot(m_objectIndex) : QByteArray();
}

void SimplifyCommand::undo()
{
  if (!m_service)
    return;
  if (m_hasExact && m_meshBefore && m_volumeIndex >= 0)
    m_service->restoreVolumeMeshHandleExact(m_objectIndex, m_volumeIndex, m_meshBefore, m_stateBefore);
  else if (m_meshBefore && m_volumeIndex >= 0)
    m_service->restoreVolumeMeshHandle(m_objectIndex, m_volumeIndex, m_meshBefore);
  else if (!m_meshSnapshot.isEmpty())
    m_service->restoreObjectMeshSnapshot(m_objectIndex, m_meshSnapshot);
  if (m_viewModel)
    QMetaObject::invokeMethod(m_viewModel, "rebuildAndNotify", Qt::QueuedConnection);
}

void SimplifyCommand::redo()
{
  if (!m_service)
    return;
  if (m_hasExact && m_meshAfterHandle && m_volumeIndex >= 0)
    m_service->restoreVolumeMeshHandleExact(m_objectIndex, m_volumeIndex, m_meshAfterHandle, m_stateAfter);
  else if (m_meshAfterHandle && m_volumeIndex >= 0)
    m_service->restoreVolumeMeshHandle(m_objectIndex, m_volumeIndex, m_meshAfterHandle);
  else if (!m_meshAfter.isEmpty())
    m_service->restoreObjectMeshSnapshot(m_objectIndex, m_meshAfter);
  else
    m_service->simplifyObject(m_objectIndex, m_wantedCount, m_maxError);
  if (m_viewModel)
    QMetaObject::invokeMethod(m_viewModel, "rebuildAndNotify", Qt::QueuedConnection);
}

// ── AddVolumeCommand ──────────────────────────────────────────────────────

AddVolumeCommand::AddVolumeCommand(int objectIndex, ProjectService *service, EditorViewModel *viewModel)
    : QUndoCommand(QObject::tr("Add Volume")),
      m_objectIndex(objectIndex), m_service(service), m_viewModel(viewModel)
{
}

void AddVolumeCommand::undo()
{
  if (!m_service || !m_volumeId || m_service->undoObjectId(m_objectIndex) != m_hostId
      || m_service->volumeStableId(m_objectIndex, m_volumeIndex) != m_volumeId
      || !m_service->takeAddedVolume(m_objectIndex, m_volumeIndex, m_detached))
    return;
  if (m_viewModel)
    QMetaObject::invokeMethod(m_viewModel, "rebuildAndNotify", Qt::QueuedConnection);
}

// ── UpdateVolumeMeshCommand ────────────────────────────────────────────────
// Phase 240 (GIZ-06): in-place text-volume re-generation undo. The BEFORE
// snapshot is captured in the constructor (pre-update state); setAfterSnapshot
// records the post-update mesh so redo reproduces the regenerated volume.
UpdateVolumeMeshCommand::UpdateVolumeMeshCommand(int objectIndex, int volumeIndex,
                                                 const QString &volumeName,
                                                 ProjectService *service,
                                                 EditorViewModel *viewModel,
                                                 QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Update Text Volume")),
      m_objectIndex(objectIndex), m_volumeIndex(volumeIndex),
      m_volumeName(volumeName), m_service(service), m_viewModel(viewModel)
{
  Q_UNUSED(parent)
  if (m_service)
  {
    m_before = m_service->captureVolumeMeshSnapshot(objectIndex, volumeIndex);
    m_beforeTextCfg = m_service->volumeTextConfiguration(objectIndex, volumeIndex);
  }
}

void UpdateVolumeMeshCommand::setAfterSnapshot(const QByteArray &after)
{
  m_after = after;
}

void UpdateVolumeMeshCommand::setAfterState(const QByteArray &after,
                                            const QString &afterName,
                                            const QVariantMap &afterTextCfg)
{
  m_after = after;
  m_afterVolumeName = afterName;
  m_afterTextCfg = afterTextCfg;
}

void UpdateVolumeMeshCommand::setVolumeType(int type)
{
  m_volumeType = type;
}

void UpdateVolumeMeshCommand::undo()
{
  if (!m_service || m_before.isEmpty())
    return;
  m_service->replaceVolumeMeshSnapshot(m_objectIndex, m_volumeIndex, m_before,
                                       m_volumeName, m_beforeTextCfg);
  if (m_viewModel)
    QMetaObject::invokeMethod(m_viewModel, "rebuildAndNotify", Qt::QueuedConnection);
}

void UpdateVolumeMeshCommand::redo()
{
  if (!m_service || m_after.isEmpty())
    return;
  // QUndoStack::push() invokes redo() once while the update is already
  // applied -- skip that first call (same pattern as PaintCommand).
  if (!m_firstRedoDone)
  {
    m_firstRedoDone = true;
    return;
  }
  const QString &name = m_afterVolumeName.isEmpty() ? m_volumeName : m_afterVolumeName;
  m_service->replaceVolumeMeshSnapshot(m_objectIndex, m_volumeIndex, m_after,
                                       name, m_afterTextCfg);
  if (m_viewModel)
    QMetaObject::invokeMethod(m_viewModel, "rebuildAndNotify", Qt::QueuedConnection);
}


void AddVolumeCommand::redo()
{
  if (!m_service)
    return;
  if (!m_firstRedoDone)
  {
    // QUndoStack pushes after the append. Other edits may have happened
    // between dispatching an asynchronous text job and this GUI-thread commit.
    m_hostId = m_service->undoObjectId(m_objectIndex);
    m_volumeIndex = m_service->objectVolumeCount(m_objectIndex) - 1;
    m_volumeId = m_service->volumeStableId(m_objectIndex, m_volumeIndex);
    m_firstRedoDone = true;
    return;
  }
  if (m_service->undoObjectId(m_objectIndex) != m_hostId
      || !m_service->restoreAddedVolume(m_objectIndex, m_volumeIndex, m_detached))
    return;
  m_volumeId = m_service->volumeStableId(m_objectIndex, m_volumeIndex);
  if (m_viewModel)
    QMetaObject::invokeMethod(m_viewModel, "rebuildAndNotify", Qt::QueuedConnection);
}

// ── PlateCommand (v5.16 UNDO-03) ──────────────────────────────────────────
// Upstream truth: plate ops take whole-model snapshots (PartPlate.cpp:7060
// "add partplate", :13993 "lock partplate", :14033 "move plate",
// :14074 "delete partplate"). This command swaps before/after plate-list
// snapshots captured around the operation, so every plate action (add /
// delete / move / clone / lock / printable) round-trips through the stack.

PlateCommand::PlateCommand(Action action, ProjectService *service,
                           EditorViewModel *viewModel, QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Plate Operation")), m_action(action),
      m_service(service), m_viewModel(viewModel)
{
  Q_UNUSED(parent)
  // DeletePlate embeds per-object 3MF snapshots for the plate's members so
  // undo can restore them with full mesh fidelity if they die with the plate.
  if (m_service)
    m_before = m_service->capturePlateListSnapshot(action == DeletePlate);
  switch (action)
  {
  case AddPlate:     setText(QObject::tr("Add Plate")); break;
  case DeletePlate:  setText(QObject::tr("Delete Plate")); break;
  case MovePlate:    setText(QObject::tr("Move Plate")); break;
  case ClonePlate:   setText(QObject::tr("Clone Plate")); break;
  case LockPlate:    setText(QObject::tr("Lock Plate")); break;
  case SetPrintable: setText(QObject::tr("Plate Printable")); break;
  }
}

void PlateCommand::setAfterState()
{
  if (m_service)
    m_after = m_service->capturePlateListSnapshot(false);
}

void PlateCommand::undo()
{
  if (!m_service || m_before.isEmpty())
    return;
  m_service->restorePlateListSnapshot(m_before);
  // Paint state follows the objects (a restored/removed object changes the
  // cached selectors), and the scene/object lists must be rebuilt.
  if (m_viewModel)
    QMetaObject::invokeMethod(m_viewModel, "rebuildAndNotify", Qt::QueuedConnection);
}

void PlateCommand::redo()
{
  if (!m_service)
    return;
  // QUndoStack::push() invokes redo() once right after the operation already
  // applied its effect — skip that first call (Qt skip-first pattern).
  if (!m_firstRedoDone)
  {
    m_firstRedoDone = true;
    return;
  }
  if (m_after.isEmpty())
    return;
  m_service->restorePlateListSnapshot(m_after);
  if (m_viewModel)
    QMetaObject::invokeMethod(m_viewModel, "rebuildAndNotify", Qt::QueuedConnection);
}

// ── PaintCommand (v5.16 UNDO-04) ──────────────────────────────────────────
// Upstream truth: GLGizmoPainterBase commits strokes via
// Plater::_take_snapshot(GizmoAction). Each paintAtFacet call pushes one
// command; mergeWith coalesces consecutive strokes on the same
// (object, volume, kind) so one drag collapses into one undo step.

PaintCommand::PaintCommand(int objectIndex, int volumeIndex, int kind,
                           const QByteArray &before, ProjectService *service,
                           EditorViewModel *viewModel, int textureSlot,
                           QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Paint")), m_objectIndex(objectIndex),
      m_volumeIndex(volumeIndex), m_kind(kind), m_textureSlot(textureSlot),
      m_before(before), m_service(service), m_viewModel(viewModel)
{
  Q_UNUSED(parent)
}

void PaintCommand::setNewResult(const QByteArray &after)
{
  m_after = after;
}

void PaintCommand::undo()
{
  if (!m_service)
    return;
  m_service->restorePaintSnapshot(m_objectIndex, m_volumeIndex, m_kind, m_before,
                                  m_textureSlot);
  // Direct call (SelectionCommand's restoreSelection pattern): the selector
  // must mirror the restored annotation before the next paintAt reads it.
  if (m_viewModel)
    m_viewModel->resyncPaintSelector(m_objectIndex, m_volumeIndex, m_kind,
                                     m_textureSlot);
}

void PaintCommand::redo()
{
  if (!m_service)
    return;
  // QUndoStack::push() invokes redo() once while the paint is already
  // applied — skip that first call (Qt skip-first pattern).
  if (!m_firstRedoDone)
  {
    m_firstRedoDone = true;
    return;
  }
  m_service->restorePaintSnapshot(m_objectIndex, m_volumeIndex, m_kind, m_after,
                                  m_textureSlot);
  if (m_viewModel)
    m_viewModel->resyncPaintSelector(m_objectIndex, m_volumeIndex, m_kind,
                                     m_textureSlot);
}

bool PaintCommand::mergeWith(const QUndoCommand *other)
{
  if (other->id() != id())
    return false;
  const auto *otherCmd = static_cast<const PaintCommand *>(other);
  if (otherCmd->m_objectIndex != m_objectIndex || otherCmd->m_volumeIndex != m_volumeIndex
      || otherCmd->m_kind != m_kind
      // B5-A: two texture-displacement strokes on different layer slots write
      // two different annotations — they must never collapse into one step.
      || otherCmd->m_textureSlot != m_textureSlot)
    return false;
  // Same stroke target: keep this command's BEFORE, take the newest AFTER
  // (TransformCommand merge semantics — the pair spans the whole drag).
  m_after = otherCmd->m_after;
  return true;
}

// ── MirrorCommand (P16.8) ──────────────────────────────────────────────────

MirrorCommand::MirrorCommand(int objectIndex,
                             const std::array<double, 16> &oldMatrix,
                             const std::array<double, 16> &newMatrix,
                             ProjectService *service,
                             QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Mirror")), m_objectIndex(objectIndex),
      m_oldMatrix(oldMatrix), m_newMatrix(newMatrix), m_service(service)
{
  Q_UNUSED(parent)
}

void MirrorCommand::undo()
{
  if (m_service && m_objectIndex >= 0)
    m_service->setObjectInstanceMatrix(m_objectIndex, m_oldMatrix);
}

void MirrorCommand::redo()
{
  if (m_service && m_objectIndex >= 0)
    m_service->setObjectInstanceMatrix(m_objectIndex, m_newMatrix);
}

// ── SceneSnapshotCommand (P16.8) ───────────────────────────────────────────

SceneSnapshotCommand::SceneSnapshotCommand(const QString &text,
                                           ProjectService *service,
                                           QUndoCommand *parent)
    : QUndoCommand(text), m_service(service)
{
  Q_UNUSED(parent)
  if (m_service)
    m_before = m_service->capturePlateListSnapshot(/*deepObjects=*/true);
}

void SceneSnapshotCommand::setAfterState()
{
  if (m_service)
    m_after = m_service->capturePlateListSnapshot(/*deepObjects=*/true);
}

void SceneSnapshotCommand::undo()
{
  if (m_service && !m_before.isEmpty())
    m_service->restorePlateListSnapshot(m_before);
}

void SceneSnapshotCommand::redo()
{
  if (!m_service || m_after.isEmpty())
    return;
  // QUndoStack::push() invokes redo() once while the structural operation's
  // result is already applied — skip that first call (Qt skip-first pattern).
  if (!m_firstRedoDone)
  {
    m_firstRedoDone = true;
    return;
  }
  m_service->restorePlateListSnapshot(m_after);
}

// ── PrintableCommand (P16.8 / P16.11) ──────────────────────────────────────

PrintableCommand::PrintableCommand(int objectIndex, int instanceIndex,
                                   bool oldPrintable, bool newPrintable,
                                   ProjectService *service,
                                   QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Set Printable")), m_objectIndex(objectIndex),
      m_instanceIndex(instanceIndex), m_oldPrintable(oldPrintable),
      m_newPrintable(newPrintable), m_service(service)
{
  Q_UNUSED(parent)
}

void PrintableCommand::undo()
{
  if (!m_service || m_objectIndex < 0)
    return;
  if (m_instanceIndex < 0)
    m_service->setObjectPrintable(m_objectIndex, m_oldPrintable);
  else
    m_service->setInstancePrintable(m_objectIndex, m_instanceIndex, m_oldPrintable);
}

void PrintableCommand::redo()
{
  if (!m_service || m_objectIndex < 0)
    return;
  if (m_instanceIndex < 0)
    m_service->setObjectPrintable(m_objectIndex, m_newPrintable);
  else
    m_service->setInstancePrintable(m_objectIndex, m_instanceIndex, m_newPrintable);
}

// ── ObjectSnapshotCommand (P16.8) ──────────────────────────────────────────

ObjectSnapshotCommand::ObjectSnapshotCommand(int objectIndex, const QString &text,
                                             ProjectService *service,
                                             QUndoCommand *parent)
    : QUndoCommand(text), m_objectIndex(objectIndex), m_service(service)
{
  Q_UNUSED(parent)
  if (!m_service)
    return;
  m_before.name = m_service->objectNames().value(m_objectIndex);
  m_before.printable = m_service->objectPrintable(m_objectIndex);
  m_before.visible = m_service->objectVisible(m_objectIndex);
  m_before.plateIndex = m_service->plateIndexForObject(m_objectIndex);
  m_before.full3mf = m_service->captureFullObjectSnapshot(m_objectIndex, ProjectService::SnapshotPurpose::Undo);
}

void ObjectSnapshotCommand::setAfterState()
{
  if (!m_service)
    return;
  m_after.name = m_service->objectNames().value(m_objectIndex);
  m_after.printable = m_service->objectPrintable(m_objectIndex);
  m_after.visible = m_service->objectVisible(m_objectIndex);
  m_after.plateIndex = m_service->plateIndexForObject(m_objectIndex);
  m_after.full3mf = m_service->captureFullObjectSnapshot(m_objectIndex, ProjectService::SnapshotPurpose::Undo);
  m_hasAfter = true;
}

void ObjectSnapshotCommand::undo()
{
  if (!m_service || m_before.full3mf.isEmpty() || m_objectIndex < 0)
    return;
  // The replacement kept the object index stable (convert_units swaps the
  // object in place), so delete + restore-at-index rebuilds the old state.
  if (m_objectIndex < m_service->objectNames().size())
    m_service->deleteObject(m_objectIndex);
  const int restored = m_service->restoreFullObjectSnapshot(
      m_before.full3mf, m_objectIndex, m_before.name,
      m_before.printable, m_before.visible, m_before.plateIndex);
  if (restored >= 0 && restored != m_objectIndex)
  {
    // Index drifted (object list changed since capture): still correct —
    // the restored object is the closest legal slot for the snapshot.
    m_objectIndex = restored;
  }
}

void ObjectSnapshotCommand::redo()
{
  if (!m_hasAfter || m_after.full3mf.isEmpty() || m_objectIndex < 0)
    return;
  // QUndoStack::push() invokes redo() once while the replacement is already
  // applied — skip that first call (Qt skip-first pattern).
  if (!m_firstRedoDone)
  {
    m_firstRedoDone = true;
    return;
  }
  if (m_objectIndex < m_service->objectNames().size())
    m_service->deleteObject(m_objectIndex);
  const int restored = m_service->restoreFullObjectSnapshot(
      m_after.full3mf, m_objectIndex, m_after.name,
      m_after.printable, m_after.visible, m_after.plateIndex);
  if (restored >= 0 && restored != m_objectIndex)
    m_objectIndex = restored;
}

// ── InstanceCountCommand (P16.8) ───────────────────────────────────────────

InstanceCountCommand::InstanceCountCommand(int objectIndex, int oldCount, int newCount,
                                           ProjectService *service,
                                           QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Set Number of Instances")), m_objectIndex(objectIndex),
      m_oldCount(oldCount), m_newCount(newCount), m_service(service)
{
  Q_UNUSED(parent)
}

void InstanceCountCommand::undo()
{
  if (m_service && m_objectIndex >= 0 && m_oldCount >= 1)
    m_service->setObjectInstanceCount(m_objectIndex, m_oldCount);
}

void InstanceCountCommand::redo()
{
  if (m_service && m_objectIndex >= 0 && m_newCount >= 1)
    m_service->setObjectInstanceCount(m_objectIndex, m_newCount);
}

// ── VolumeTransformCommand ─────────────────────────────────────────────────

VolumeTransformCommand::VolumeTransformCommand(int objectIndex,
                                               int volumeIndex,
                                               const QVector3D &oldPos, const QVector3D &oldRot, const QVector3D &oldScale,
                                               ProjectService *service,
                                               QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Volume Transform")), m_objectIndex(objectIndex),
      m_volumeIndex(volumeIndex), m_oldPos(oldPos), m_oldRot(oldRot), m_oldScale(oldScale),
      m_service(service)
{
  Q_UNUSED(parent)
}

void VolumeTransformCommand::setNewTransform(const QVector3D &newPos, const QVector3D &newRot, const QVector3D &newScale)
{
  m_newPos = newPos;
  m_newRot = newRot;
  m_newScale = newScale;
}

void VolumeTransformCommand::setHostPlacement(QList<OWzx::ObjectDropState> hosts)
{
  m_hosts = std::move(hosts);
}

bool VolumeTransformCommand::exchangeHosts()
{
  if (m_hosts.isEmpty())
    return true;
  const QSignalBlocker suppressIntermediateState(m_service);
  return m_service->exchangeObjectDrop(m_hosts);
}

void VolumeTransformCommand::undo()
{
  if (m_service && m_objectIndex >= 0 && m_volumeIndex >= 0 && exchangeHosts())
  {
    m_service->setVolumePosition(m_objectIndex, m_volumeIndex, m_oldPos.x(), m_oldPos.y(), m_oldPos.z());
    m_service->setVolumeRotation(m_objectIndex, m_volumeIndex, m_oldRot.x(), m_oldRot.y(), m_oldRot.z());
    m_service->setVolumeScale(m_objectIndex, m_volumeIndex, m_oldScale.x(), m_oldScale.y(), m_oldScale.z());
  }
}

void VolumeTransformCommand::redo()
{
  if (m_service && m_objectIndex >= 0 && m_volumeIndex >= 0
      && (std::exchange(m_firstRedo, false) || exchangeHosts()))
  {
    m_service->setVolumePosition(m_objectIndex, m_volumeIndex, m_newPos.x(), m_newPos.y(), m_newPos.z());
    m_service->setVolumeRotation(m_objectIndex, m_volumeIndex, m_newRot.x(), m_newRot.y(), m_newRot.z());
    m_service->setVolumeScale(m_objectIndex, m_volumeIndex, m_newScale.x(), m_newScale.y(), m_newScale.z());
  }
}

bool VolumeTransformCommand::mergeWith(const QUndoCommand *other)
{
  if (other->id() != id())
    return false;
  const auto *otherCmd = static_cast<const VolumeTransformCommand *>(other);
  if (otherCmd->m_objectIndex != m_objectIndex || otherCmd->m_volumeIndex != m_volumeIndex)
    return false;
  m_newPos = otherCmd->m_newPos;
  m_newRot = otherCmd->m_newRot;
  m_newScale = otherCmd->m_newScale;
  return true;
}

// ── InstanceTransformCommand (PER-INSTANCE-SEL) ────────────────────────────
// Per-instance twin of TransformCommand: undo/redo write exactly one
// ModelInstance row through setObjectInstancePosition/Rotation/Scale, so an
// instance-level move never disturbs sibling instances (instance 0 included).
// Plate membership re-derives from the instance positions the same way the
// object-level command reassigns (reassignPlateByPosition walks every
// instance row).

InstanceTransformCommand::InstanceTransformCommand(int objectIndex,
                                                   int instanceIndex,
                                                   const QVector3D &oldPos, const QVector3D &oldRot, const QVector3D &oldScale,
                                                   ProjectService *service,
                                                   QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Instance Transform")), m_objectIndex(objectIndex),
      m_instanceIndex(instanceIndex), m_oldPos(oldPos), m_oldRot(oldRot), m_oldScale(oldScale),
      m_service(service)
{
  Q_UNUSED(parent)
}

void InstanceTransformCommand::setNewTransform(const QVector3D &newPos, const QVector3D &newRot, const QVector3D &newScale)
{
  m_newPos = newPos;
  m_newRot = newRot;
  m_newScale = newScale;
}

void InstanceTransformCommand::undo()
{
  if (m_service && m_objectIndex >= 0 && m_instanceIndex >= 0)
  {
    m_service->setObjectInstancePosition(m_objectIndex, m_instanceIndex,
                                         m_oldPos.x(), m_oldPos.y(), m_oldPos.z());
    m_service->setObjectInstanceRotation(m_objectIndex, m_instanceIndex,
                                         m_oldRot.x(), m_oldRot.y(), m_oldRot.z());
    m_service->setObjectInstanceScale(m_objectIndex, m_instanceIndex,
                                      m_oldScale.x(), m_oldScale.y(), m_oldScale.z());
    // A move across plates is undone together with its plate membership
    // (same contract as TransformCommand::undo).
    m_service->reassignPlateByPosition(m_objectIndex);
  }
}

void InstanceTransformCommand::redo()
{
  if (m_service && m_objectIndex >= 0 && m_instanceIndex >= 0)
  {
    m_service->setObjectInstancePosition(m_objectIndex, m_instanceIndex,
                                         m_newPos.x(), m_newPos.y(), m_newPos.z());
    m_service->setObjectInstanceRotation(m_objectIndex, m_instanceIndex,
                                         m_newRot.x(), m_newRot.y(), m_newRot.z());
    m_service->setObjectInstanceScale(m_objectIndex, m_instanceIndex,
                                      m_newScale.x(), m_newScale.y(), m_newScale.z());
    m_service->reassignPlateByPosition(m_objectIndex);
  }
}

bool InstanceTransformCommand::mergeWith(const QUndoCommand *other)
{
  if (other->id() != id())
    return false;
  const auto *otherCmd = static_cast<const InstanceTransformCommand *>(other);
  if (otherCmd->m_objectIndex != m_objectIndex || otherCmd->m_instanceIndex != m_instanceIndex)
    return false;
  m_newPos = otherCmd->m_newPos;
  m_newRot = otherCmd->m_newRot;
  m_newScale = otherCmd->m_newScale;
  return true;
}

// ── BrimPointsCommand ─────────────────────────────────────────────────────

BrimPointsCommand::BrimPointsCommand(int objectIndex, const QVariantList &before,
                                     const QVariantList &after, ProjectService *service,
                                     QUndoCommand *parent)
    : QUndoCommand(parent),
      m_objectIndex(objectIndex),
      m_before(before),
      m_after(after),
      m_service(service)
{
  setText(QStringLiteral("Brim ears"));
}

void BrimPointsCommand::undo()
{
  if (m_service)
    m_service->setObjectBrimPoints(m_objectIndex, m_before);
}

void BrimPointsCommand::redo()
{
  if (m_service)
    m_service->setObjectBrimPoints(m_objectIndex, m_after);
}

// ── CadParametricUpdateCommand ──────────────────────────────────────────────

CadParametricUpdateCommand::CadParametricUpdateCommand(
    int objectIndex,
    quint64 stableId,
    const QString &cadId,
    const QByteArray &beforeMesh,
    const QByteArray &afterMesh,
    const OWzx::CadParametricRecord &beforeRecord,
    const OWzx::CadParametricRecord &afterRecord,
    ProjectService *service,
    EditorViewModel *viewModel,
    OWzx::CadParametricService *cadService,
    QUndoCommand *parent)
    : QUndoCommand(QObject::tr("Update Parametric CAD"), parent),
      m_objectIndex(objectIndex),
      m_stableId(stableId),
      m_cadId(cadId),
      m_beforeMesh(beforeMesh),
      m_afterMesh(afterMesh),
      m_beforeRecord(std::make_shared<OWzx::CadParametricRecord>(beforeRecord)),
      m_afterRecord(std::make_shared<OWzx::CadParametricRecord>(afterRecord)),
      m_service(service),
      m_viewModel(viewModel),
      m_cadService(cadService)
{
}

void CadParametricUpdateCommand::applyState(
    const QByteArray &meshSnapshot,
    const OWzx::CadParametricRecord &recordSnapshot)
{
  if (!m_service || meshSnapshot.isEmpty())
    return;
  int idx = -1;
  if (m_stableId != 0)
  {
    const int n = m_service->modelCount();
    for (int i = 0; i < n; ++i)
    {
      if (m_service->objectStableId(i) == m_stableId)
      {
        idx = i;
        break;
      }
    }
  }
  if (idx < 0 || idx >= m_service->modelCount())
    idx = m_objectIndex;
  if (idx < 0 || idx >= m_service->modelCount())
    return;

  if (m_service->restoreObjectMeshSnapshot(idx, meshSnapshot))
    m_service->dropObjectToBed(idx);
  if (m_cadService && !m_cadId.isEmpty())
    m_cadService->restoreRecordSnapshot(m_cadId, recordSnapshot);
  if (m_viewModel)
    m_viewModel->rebuildAndNotify();
}

void CadParametricUpdateCommand::undo()
{
  if (m_beforeRecord)
    applyState(m_beforeMesh, *m_beforeRecord);
}

void CadParametricUpdateCommand::redo()
{
  if (!m_firstRedoDone)
  {
    m_firstRedoDone = true;
    return;
  }
  if (m_afterRecord)
    applyState(m_afterMesh, *m_afterRecord);
}
