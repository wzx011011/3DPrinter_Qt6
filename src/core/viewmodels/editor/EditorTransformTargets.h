#pragma once

// Shared transform-target helpers for the EditorViewModel transform TUs
// (EditorTransformGizmo.cpp + EditorTransformPanelValues.cpp). Split out of
// EditorTransformGizmo.cpp when the panel-values domain moved into its own
// TU (PHASE-E-SIZE line cap). One source of truth for the target-resolution
// contract:
//   * volume scope (single-volume selection) wins,
//   * else PER-INSTANCE-SEL instance scope (selectedInstanceIndex >= 0 on a
//     multi-instance object routes every read/write/undo to that row),
//   * else the legacy object-level first-instance proxy.

#include <QUndoCommand>
#include <QVector3D>
#include <utility>

#include "core/viewmodels/EditorViewModel.h"
#include "core/services/ProjectService.h"
#include "core/services/UndoCommands.h"

namespace OWzx::EditorInternal
{

// AXES-ROT: the transform sidebar presents SLIC3R coordinates (upstream
// transform panel: X right, Y depth, Z height). objectPosition() carries the
// GL-convention tuple (x, height, -depth), so Y/ Z flip here.
inline int activeTransformTargetVolume(const EditorViewModel *vm)
{
  return (vm && vm->hasSingleVolumeSelection()) ? vm->selectedVolumeIndex() : -1;
}

// PER-INSTANCE-SEL: the instance row the transform targets. Volume scope
// wins (a single-volume selection transforms the volume inside its host
// instance), so an active volume selection always reports -1 here.
inline int activeTransformTargetInstance(const EditorViewModel *vm, int idx, int volIdx)
{
  if (!vm || volIdx >= 0 || idx < 0)
    return -1;
  const int inst = vm->selectedInstanceIndex();
  if (inst < 0 || !vm->projectService())
    return -1;
  if (vm->projectService()->objectInstanceCount(idx) <= inst)
    return -1;
  return inst;
}

inline QVector3D readTargetPos(const ProjectService *svc, int idx, int volIdx, int instIdx)
{
  if (volIdx >= 0)
    return svc->volumePosition(idx, volIdx);
  if (instIdx >= 0)
    return svc->objectInstancePosition(idx, instIdx);
  return svc->objectPosition(idx);
}

inline QVector3D readTargetRot(const ProjectService *svc, int idx, int volIdx, int instIdx)
{
  if (volIdx >= 0)
    return svc->volumeRotation(idx, volIdx);
  if (instIdx >= 0)
    return svc->objectInstanceRotation(idx, instIdx);
  return svc->objectRotation(idx);
}

inline QVector3D readTargetScale(const ProjectService *svc, int idx, int volIdx, int instIdx)
{
  if (volIdx >= 0)
    return svc->volumeScale(idx, volIdx);
  if (instIdx >= 0)
    return svc->objectInstanceScale(idx, instIdx);
  return svc->objectScale(idx);
}

inline bool writeTargetPos(ProjectService *svc, int idx, int volIdx, int instIdx, const QVector3D &p)
{
  if (volIdx >= 0)
    return svc->setVolumePosition(idx, volIdx, p.x(), p.y(), p.z());
  if (instIdx >= 0)
    return svc->setObjectInstancePosition(idx, instIdx, p.x(), p.y(), p.z());
  return svc->setObjectPosition(idx, p.x(), p.y(), p.z());
}

inline bool writeTargetRot(ProjectService *svc, int idx, int volIdx, int instIdx, const QVector3D &r)
{
  if (volIdx >= 0)
    return svc->setVolumeRotation(idx, volIdx, r.x(), r.y(), r.z());
  if (instIdx >= 0)
    return svc->setObjectInstanceRotation(idx, instIdx, r.x(), r.y(), r.z());
  return svc->setObjectRotation(idx, r.x(), r.y(), r.z());
}

inline bool writeTargetScale(ProjectService *svc, int idx, int volIdx, int instIdx, const QVector3D &s)
{
  if (volIdx >= 0)
    return svc->setVolumeScale(idx, volIdx, s.x(), s.y(), s.z());
  if (instIdx >= 0)
    return svc->setObjectInstanceScale(idx, instIdx, s.x(), s.y(), s.z());
  return svc->setObjectScale(idx, s.x(), s.y(), s.z());
}

inline QUndoCommand *createTargetTransformCommand(int idx, int volIdx, int instIdx,
                                                  const QVector3D &oldPos,
                                                  const QVector3D &oldRot,
                                                  const QVector3D &oldScale,
                                                  const QVector3D &newPos,
                                                  const QVector3D &newRot,
                                                  const QVector3D &newScale,
                                                  ProjectService *svc,
                                                  QList<OWzx::ObjectDropState> hosts = {})
{
  if (volIdx >= 0)
  {
    auto *cmd = new VolumeTransformCommand(idx, volIdx, oldPos, oldRot, oldScale, svc);
    cmd->setHostPlacement(std::move(hosts));
    cmd->setNewTransform(newPos, newRot, newScale);
    return cmd;
  }
  // PER-INSTANCE-SEL: instance-scope transforms undo through the per-instance
  // command so restore touches exactly the moved row (sibling instances and
  // instance 0 stay put).
  if (instIdx >= 0)
  {
    auto *cmd = new InstanceTransformCommand(idx, instIdx, oldPos, oldRot, oldScale, svc);
    cmd->setNewTransform(newPos, newRot, newScale);
    return cmd;
  }
  auto *cmd = new TransformCommand(idx, oldPos, oldRot, oldScale, svc);
  cmd->setNewTransform(newPos, newRot, newScale);
  return cmd;
}

}  // namespace OWzx::EditorInternal
