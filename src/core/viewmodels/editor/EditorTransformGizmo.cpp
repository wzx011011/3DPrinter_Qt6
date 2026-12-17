#include "core/viewmodels/editor/EditorViewModelInternal.h"
#include "core/services/project/CutContourSelection.h" // 5.2 B6: contour gates

#include <libslic3r/CutUtils.hpp>  // 5.2 B3: Cut::Groove + calculate_groove_width for the spacing readout

#include <algorithm>
#include <utility>

using namespace OWzx::EditorInternal;


// AXES-ROT: the transform sidebar presents SLIC3R coordinates (upstream
// transform panel: X right, Y depth, Z height). objectPosition() carries the
// GL-convention tuple (x, height, -depth), so Y/ Z flip here.
static int activeTransformTargetVolume(const EditorViewModel *vm)
{
  return (vm && vm->hasSingleVolumeSelection()) ? vm->selectedVolumeIndex() : -1;
}

static QVector3D readTargetPos(const ProjectService *svc, int idx, int volIdx)
{
  return (volIdx >= 0) ? svc->volumePosition(idx, volIdx) : svc->objectPosition(idx);
}

static QVector3D readTargetRot(const ProjectService *svc, int idx, int volIdx)
{
  return (volIdx >= 0) ? svc->volumeRotation(idx, volIdx) : svc->objectRotation(idx);
}

static QVector3D readTargetScale(const ProjectService *svc, int idx, int volIdx)
{
  return (volIdx >= 0) ? svc->volumeScale(idx, volIdx) : svc->objectScale(idx);
}

static bool writeTargetPos(ProjectService *svc, int idx, int volIdx, const QVector3D &p)
{
  return (volIdx >= 0) ? svc->setVolumePosition(idx, volIdx, p.x(), p.y(), p.z())
                       : svc->setObjectPosition(idx, p.x(), p.y(), p.z());
}

static bool writeTargetRot(ProjectService *svc, int idx, int volIdx, const QVector3D &r)
{
  return (volIdx >= 0) ? svc->setVolumeRotation(idx, volIdx, r.x(), r.y(), r.z())
                       : svc->setObjectRotation(idx, r.x(), r.y(), r.z());
}

static bool writeTargetScale(ProjectService *svc, int idx, int volIdx, const QVector3D &s)
{
  return (volIdx >= 0) ? svc->setVolumeScale(idx, volIdx, s.x(), s.y(), s.z())
                       : svc->setObjectScale(idx, s.x(), s.y(), s.z());
}

static QUndoCommand *createTargetTransformCommand(int idx, int volIdx,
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
  auto *cmd = new TransformCommand(idx, oldPos, oldRot, oldScale, svc);
  cmd->setNewTransform(newPos, newRot, newScale);
  return cmd;
}

float EditorViewModel::objectPosX() const
{
  if (!projectService_) return 0;
  const int idx = primarySelectedSourceIndex(this);
  return readTargetPos(projectService_, idx, activeTransformTargetVolume(this)).x();
}
float EditorViewModel::objectPosY() const
{
  if (!projectService_) return 0;
  const int idx = primarySelectedSourceIndex(this);
  return -readTargetPos(projectService_, idx, activeTransformTargetVolume(this)).z();
}
float EditorViewModel::objectPosZ() const
{
  if (!projectService_) return 0;
  const int idx = primarySelectedSourceIndex(this);
  return readTargetPos(projectService_, idx, activeTransformTargetVolume(this)).y();
}
float EditorViewModel::objectRotX() const
{
  if (!projectService_) return 0;
  const int idx = primarySelectedSourceIndex(this);
  return readTargetRot(projectService_, idx, activeTransformTargetVolume(this)).x();
}
float EditorViewModel::objectRotY() const
{
  if (!projectService_) return 0;
  const int idx = primarySelectedSourceIndex(this);
  return readTargetRot(projectService_, idx, activeTransformTargetVolume(this)).y();
}
float EditorViewModel::objectRotZ() const
{
  if (!projectService_) return 0;
  const int idx = primarySelectedSourceIndex(this);
  return readTargetRot(projectService_, idx, activeTransformTargetVolume(this)).z();
}
float EditorViewModel::objectScaleX() const
{
  if (!projectService_) return 1;
  const int idx = primarySelectedSourceIndex(this);
  return readTargetScale(projectService_, idx, activeTransformTargetVolume(this)).x();
}
float EditorViewModel::objectScaleY() const
{
  if (!projectService_) return 1;
  const int idx = primarySelectedSourceIndex(this);
  return readTargetScale(projectService_, idx, activeTransformTargetVolume(this)).y();
}
float EditorViewModel::objectScaleZ() const
{
  if (!projectService_) return 1;
  const int idx = primarySelectedSourceIndex(this);
  return readTargetScale(projectService_, idx, activeTransformTargetVolume(this)).z();
}
bool EditorViewModel::uniformScale() const { return m_uniformScale; }
bool EditorViewModel::hasObjectManipSelection() const { return selectedObjectCount() == 1 && !hasSelectedVolume(); }
bool EditorViewModel::hasSingleVolumeSelection() const
{
  return projectService_ && m_selectedVolumeObjectSourceIndex >= 0
      && m_selectedVolumeIndices.size() == 1 && m_selectedVolumeIndex >= 0;
}

void EditorViewModel::setCoordinatesType(int type)
{
  const QVariantList allowed = availableCoordinatesTypes();
  int resolved = 0;
  for (const QVariant &v : allowed)
  {
    if (v.toInt() == type)
    {
      resolved = type;
      break;
    }
  }
  if (m_coordinatesType == resolved)
    return;
  m_coordinatesType = resolved;
  emitTransformEdited();
}

QVariantList EditorViewModel::availableCoordinatesTypes() const
{
  if (hasSingleVolumeSelection())
    return {0, 1, 2};
  if (hasObjectManipSelection())
    return {0, 1};
  return {0};
}

void EditorViewModel::setObjectPosX(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldPos = readTargetPos(projectService_, idx, volIdx);
  if (qFuzzyCompare(oldPos.x(), v))
    return;
  const QVector3D newPos(v, oldPos.y(), oldPos.z());
  writeTargetPos(projectService_, idx, volIdx, newPos);
  if (volIdx < 0)
    syncPlateMembershipAfterMove(idx);
  if (m_undoManager)
  {
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, oldPos, rot, scl,
                                                     newPos, rot, scl, projectService_));
  }
}
void EditorViewModel::setObjectPosY(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldPos = readTargetPos(projectService_, idx, volIdx);
  // AXES-ROT: sidebar Y is slic3r depth = -GL.z.
  const float glZ = -v;
  if (qFuzzyCompare(oldPos.z(), glZ))
    return;
  const QVector3D newPos(oldPos.x(), oldPos.y(), glZ);
  writeTargetPos(projectService_, idx, volIdx, newPos);
  if (volIdx < 0)
    syncPlateMembershipAfterMove(idx);
  if (m_undoManager)
  {
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, oldPos, rot, scl,
                                                     newPos, rot, scl, projectService_));
  }
}
void EditorViewModel::setObjectPosZ(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldPos = readTargetPos(projectService_, idx, volIdx);
  // AXES-ROT: sidebar Z is slic3r height = GL.y.
  if (qFuzzyCompare(oldPos.y(), v))
    return;
  const QVector3D newPos(oldPos.x(), v, oldPos.z());
  writeTargetPos(projectService_, idx, volIdx, newPos);
  if (m_undoManager)
  {
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, oldPos, rot, scl,
                                                     newPos, rot, scl, projectService_));
  }
}

void EditorViewModel::nudgeSelectedObjects(double dxMm, double dyMm)
{
  // VIEW-ARROW-NUDGE (upstream GLCanvas3D.cpp:3455-3470, on_key
  // TranslationProcessor): arrow keys apply a relative bed-plane translation
  // to the whole selection (10mm per press, Shift=1mm is decided in QML).
  // Each object pushes a TransformCommand whose mergeWith coalesces key
  // repeats into one undo step, mirroring upstream do_move on key-up.
  if (!projectService_ || (dxMm == 0.0 && dyMm == 0.0))
    return;

  QSet<int> targets = m_selectedSourceIndices;
  if (targets.isEmpty() && m_selectedVolumeObjectSourceIndex >= 0)
    targets.insert(m_selectedVolumeObjectSourceIndex);

  bool moved = false;
  for (const int idx : std::as_const(targets))
  {
    const QVector3D oldPos = projectService_->objectPosition(idx);
    // AXES-ROT: the nudge (dx, dy) is a bed-plane step in slic3r mm — X adds
    // to GL.x, slic3r Y+ (arrow-up, away from the viewer) subtracts from
    // GL.z. The old code added dy to the tuple's height slot, lifting the
    // selection vertically instead.
    const QVector3D newPos(float(oldPos.x() + dxMm), oldPos.y(),
                           float(oldPos.z() - dyMm));
    projectService_->setObjectPosition(idx, newPos.x(), newPos.y(), newPos.z());
    syncPlateMembershipAfterMove(idx);
    moved = true;
    if (m_undoManager)
    {
      auto *cmd = new TransformCommand(idx, oldPos, projectService_->objectRotation(idx),
                                       projectService_->objectScale(idx), projectService_);
      cmd->setNewTransform(newPos,
                           projectService_->objectRotation(idx),
                           projectService_->objectScale(idx));
      m_undoManager->push(cmd);
    }
  }
  if (moved)
    emit stateChanged();
}

void EditorViewModel::beginGizmoMoveDrag()
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
  {
    m_gizmoMoveDragActive = false;
    m_gizmoMoveDragSourceIndex = -1;
    m_gizmoMoveDragVolumeIndex = -1;
    m_gizmoMoveDragStartPos = {};
    return;
  }

  m_gizmoMoveDragActive = true;
  m_gizmoMoveDragSourceIndex = idx;
  m_gizmoMoveDragVolumeIndex = (m_activeCanvasType == 2) ? -1 : activeTransformTargetVolume(this);
  // Phase 138 (ASM-01): on the assembly canvas the baseline is the per-instance
  // assemble transform (ModelInstance::m_assemble_transformation, Model.hpp:1280-1294).
  if (m_activeCanvasType == 2)
    m_gizmoMoveDragStartPos = projectService_->assembleOffset(idx);
  else
    m_gizmoMoveDragStartPos = readTargetPos(projectService_, idx, m_gizmoMoveDragVolumeIndex);
  // P15.11: drag started (RhiViewport mousePressEvent -> gizmoDragBegin) --
  // capture the hull cache + show the live clearance preview.
  beginDragSequentialClearance();
}

void EditorViewModel::applyGizmoMoveDelta(float dx, float dy, float dz)
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
    return;

  const QVector3D delta(dx, dy, dz);
  if (delta.lengthSquared() <= 1e-12f)
    return;

  if (m_gizmoMoveDragActive && idx != m_gizmoMoveDragSourceIndex)
    return;

  // Phase 138 (ASM-01): route to the assemble transform on the assembly canvas.
  if (m_activeCanvasType == 2)
  {
    const QVector3D oldPos = projectService_->assembleOffset(idx);
    const QVector3D newPos = oldPos + delta;
    // S1 drag-frame merge: suppress the per-frame projectChanged spray (the
    // VM relay + BackendContext's file-tree/markDirty consumers would
    // re-deliver the whole page per frame). The move-end TransformCommand
    // push re-emits projectChanged exactly once.
    if (m_gizmoMoveDragActive)
    {
      const QSignalBlocker suppressPerFrameRelay(projectService_);
      projectService_->setAssembleOffset(idx, newPos.x(), newPos.y(), newPos.z());
    }
    else
    {
      projectService_->setAssembleOffset(idx, newPos.x(), newPos.y(), newPos.z());
    }
    // No slice invalidation on AssembleView — the assemble pose is not sliced (T-07).
    if (!m_gizmoMoveDragActive && m_undoManager)
    {
      auto *cmd = new AssembleTransformCommand(idx, oldPos,
                                               projectService_->assembleRotation(idx),
                                               projectService_->assembleScale(idx),
                                               projectService_);
      cmd->setNewTransform(newPos,
                           projectService_->assembleRotation(idx),
                           projectService_->assembleScale(idx));
      m_undoManager->push(cmd);
    }
    // S1: an active drag emits ONLY the transform channel (the audit's
    // per-frame re-delivery cure); a discrete edit adds the umbrella.
    if (m_gizmoMoveDragActive)
      emit transformChanged();
    else
      emitTransformEdited();
    return;
  }

  const int volIdx = m_gizmoMoveDragActive ? m_gizmoMoveDragVolumeIndex
                                           : activeTransformTargetVolume(this);
  const QVector3D appliedDelta = (volIdx >= 0)
      ? projectService_->worldGlDeltaToVolumeGlDelta(idx, delta)
      : delta;
  const QVector3D oldPos = readTargetPos(projectService_, idx, volIdx);
  const QVector3D newPos = oldPos + appliedDelta;
  // S1 drag-frame merge (see the assemble branch above).
  if (m_gizmoMoveDragActive)
  {
    const QSignalBlocker suppressPerFrameRelay(projectService_);
    writeTargetPos(projectService_, idx, volIdx, newPos);
  }
  else
  {
    writeTargetPos(projectService_, idx, volIdx, newPos);
  }
  if (volIdx >= 0 && m_gizmoMoveDragActive)
    refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  // P15.11: object moved during the drag -- restart the debounced preview.
  refreshDragSequentialClearance();

  if (!m_gizmoMoveDragActive && m_undoManager)
  {
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, oldPos, rot, scl,
                                                     newPos, rot, scl, projectService_));
  }

  // S1: transform-channel-only during the drag frame; umbrella when discrete.
  if (m_gizmoMoveDragActive)
    emit transformChanged();
  else
    emitTransformEdited();
}

void EditorViewModel::endGizmoMoveDrag()
{
  // P15.11: drag ended (RhiViewport mouseReleaseEvent -> gizmoDragEnd) --
  // cancel stale computes and restore the validation payload. Runs BEFORE the
  // active-flag early return so every end path restores the overlay.
  endDragSequentialClearance();
  if (!m_gizmoMoveDragActive)
    return;

  const int idx = m_gizmoMoveDragSourceIndex;
  const int volIdx = m_gizmoMoveDragVolumeIndex;
  m_gizmoMoveDragActive = false;
  m_gizmoMoveDragSourceIndex = -1;
  m_gizmoMoveDragVolumeIndex = -1;

  if (idx < 0 || !projectService_)
    return;

  // Phase 138 (ASM-01): assemble-transform path on the assembly canvas.
  if (m_activeCanvasType == 2)
  {
    const QVector3D finalPos = projectService_->assembleOffset(idx);
    const QVector3D delta = finalPos - m_gizmoMoveDragStartPos;
    if (delta.lengthSquared() <= 1e-12f)
    {
      m_gizmoMoveDragStartPos = {};
      // S1: net-zero drag -- the model converged back to its start pose, but
      // intermediate frames ran with the umbrella suppressed, so one closing
      // emission keeps the umbrella consumers (status/undo gates) in sync.
      emitTransformEdited();
      return;
    }
    if (m_undoManager)
    {
      auto *cmd = new AssembleTransformCommand(idx, m_gizmoMoveDragStartPos,
                                               projectService_->assembleRotation(idx),
                                               projectService_->assembleScale(idx),
                                               projectService_);
      cmd->setNewTransform(finalPos,
                           projectService_->assembleRotation(idx),
                           projectService_->assembleScale(idx));
      if (m_undoManager->isInMacro()) {
        m_undoManager->push(cmd);
      } else {
        m_undoManager->beginMacro(tr("Move object (assembly)"));
        m_undoManager->push(cmd);
        m_undoManager->endMacro();
      }
    }
    m_gizmoMoveDragStartPos = {};
    // S1: move end -- the TransformCommand push above re-emitted the single
    // coalesced projectChanged (file tree / persistence consumers); the
    // cluster + umbrella close the drag for the rest.
    emitTransformEdited();
    return;
  }

  const QVector3D finalPos = readTargetPos(projectService_, idx, volIdx);
  const QVector3D delta = finalPos - m_gizmoMoveDragStartPos;
  if (delta.lengthSquared() <= 1e-12f)
  {
    m_gizmoMoveDragStartPos = {};
    // S1: net-zero drag -- see the assemble branch above.
    emitTransformEdited();
    return;
  }

  auto hosts = projectService_->settleGizmoDrag(idx, volIdx >= 0, {});
  if (volIdx >= 0)
    invalidateSliceResultsForPlates(projectService_->platesForObjectInstances(idx));
  const QVector3D landedPos = readTargetPos(projectService_, idx, volIdx);
  if ((landedPos - m_gizmoMoveDragStartPos).lengthSquared() <= 1e-12f && hosts.isEmpty())
  {
    m_gizmoMoveDragStartPos = {};
    emitTransformEdited();
    return;
  }
  if (m_undoManager)
  {
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx);
    auto *cmd = createTargetTransformCommand(idx, volIdx, m_gizmoMoveDragStartPos, rot, scl,
                                             landedPos, rot, scl, projectService_, std::move(hosts));
    if (m_undoManager->isInMacro()) {
      m_undoManager->push(cmd);
    } else {
      m_undoManager->beginMacro(volIdx >= 0 ? tr("Move volume") : tr("Move object"));
      m_undoManager->push(cmd);
      m_undoManager->endMacro();
    }
  }

  m_gizmoMoveDragStartPos = {};
  if (volIdx < 0)
    syncPlateMembershipAfterMove(idx);
  // S1: move end -- single coalesced projectChanged (via the command push)
  // + transform cluster + umbrella close the drag.
  emitTransformEdited();
}
void EditorViewModel::syncPlateMembershipAfterMove(int sourceIndex)
{
  if (!projectService_ || sourceIndex < 0)
    return;
  const int before = projectService_->plateIndexForObject(sourceIndex);
  if (!projectService_->reassignPlateByPosition(sourceIndex))
    return;
  const int after = projectService_->plateIndexForObject(sourceIndex);
  if (before >= 0)
    invalidateSliceResultsForPlate(before);
  if (after >= 0)
    invalidateSliceResultsForPlate(after);
  rebuildObjectEntriesFromService();
  emit stateChanged();
}

void EditorViewModel::beginGizmoRotateDrag()
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
  {
    m_gizmoRotateDragActive = false;
    m_gizmoRotateDragSourceIndex = -1;
    m_gizmoRotateDragVolumeIndex = -1;
    m_gizmoRotateDragStartRot = {};
    return;
  }

  m_gizmoRotateDragActive = true;
  m_gizmoRotateDragSourceIndex = idx;
  m_gizmoRotateDragVolumeIndex = (m_activeCanvasType == 2) ? -1 : activeTransformTargetVolume(this);
  // Phase 138 (ASM-01): assemble-transform baseline on the assembly canvas.
  if (m_activeCanvasType == 2)
    m_gizmoRotateDragStartRot = projectService_->assembleRotation(idx);
  else
    m_gizmoRotateDragStartRot = readTargetRot(projectService_, idx, m_gizmoRotateDragVolumeIndex);
  // P15.11: rotate drags drive the live clearance preview too (upstream
  // update_sequential_clearance runs for the Move/Scale/Rotate gizmos,
  // GLCanvas3D.cpp:4051-4056).
  m_gizmoRotateStartBottoms = m_activeCanvasType == 2 ? QList<double>{}
      : projectService_->gizmoStartBottoms(idx, m_gizmoRotateDragVolumeIndex >= 0);
  beginDragSequentialClearance();
}

void EditorViewModel::applyGizmoRotateDelta(int axis, float radians)
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_ || axis < 1 || axis > 3)
    return;

  if (!std::isfinite(radians))
    return;

  if (qFuzzyIsNull(radians))
    return;

  if (m_gizmoRotateDragActive && idx != m_gizmoRotateDragSourceIndex)
    return;

  // Phase 138 (ASM-01): route to the assemble transform on the assembly canvas.
  if (m_activeCanvasType == 2)
  {
    const QVector3D oldRot = projectService_->assembleRotation(idx);
    QVector3D newRot = oldRot;
    // AXES-ROT: same scene->slic3r axial mapping as the prepare path below.
    const float degrees = radians * kRadiansToDegrees;
    if (axis == 1)
      newRot.setX(newRot.x() + degrees);
    else if (axis == 2)
      newRot.setZ(newRot.z() + degrees);
    else
      newRot.setY(newRot.y() - degrees);
    // S1 drag-frame merge (see applyGizmoMoveDelta).
    if (m_gizmoRotateDragActive)
    {
      const QSignalBlocker suppressPerFrameRelay(projectService_);
      projectService_->setAssembleRotation(idx, newRot.x(), newRot.y(), newRot.z());
    }
    else
    {
      projectService_->setAssembleRotation(idx, newRot.x(), newRot.y(), newRot.z());
    }
    // No slice invalidation on AssembleView (T-07).
    if (!m_gizmoRotateDragActive && m_undoManager)
    {
      auto *cmd = new AssembleTransformCommand(idx,
                                               projectService_->assembleOffset(idx),
                                               oldRot,
                                               projectService_->assembleScale(idx),
                                               projectService_);
      cmd->setNewTransform(projectService_->assembleOffset(idx),
                           newRot,
                           projectService_->assembleScale(idx));
      m_undoManager->push(cmd);
    }
    // S1: transform channel only during the drag frame.
    if (m_gizmoRotateDragActive)
      emit transformChanged();
    else
      emitTransformEdited();
    return;
  }

  const int volIdx = m_gizmoRotateDragActive ? m_gizmoRotateDragVolumeIndex
                                             : activeTransformTargetVolume(this);
  const QVector3D oldRot = readTargetRot(projectService_, idx, volIdx);
  // AXES-ROT: gizmo rings 1/2/3 map to slic3r X(+), Z(+), Y(-).
  const float degrees = radians * kRadiansToDegrees;
  const float dX = (axis == 1) ? degrees : 0.0f;
  const float dY = (axis == 3) ? -degrees : 0.0f;
  const float dZ = (axis == 2) ? degrees : 0.0f;
  const QVector3D newRot = projectService_->composeAxisRotation(
      idx, volIdx, dX, dY, dZ, m_coordinatesType);

  // S1 drag-frame merge (see applyGizmoMoveDelta).
  if (m_gizmoRotateDragActive)
  {
    const QSignalBlocker suppressPerFrameRelay(projectService_);
    writeTargetRot(projectService_, idx, volIdx, newRot);
  }
  else
  {
    writeTargetRot(projectService_, idx, volIdx, newRot);
  }
  if (volIdx >= 0 && m_gizmoRotateDragActive)
    refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  // P15.11: rotation changed during the drag -- restart the debounced preview.
  refreshDragSequentialClearance();

  if (!m_gizmoRotateDragActive && m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, pos, oldRot, scl,
                                                     pos, newRot, scl, projectService_));
  }

  // S1: transform channel only during the drag frame; umbrella when discrete.
  if (m_gizmoRotateDragActive)
    emit transformChanged();
  else
    emitTransformEdited();
}

void EditorViewModel::endGizmoRotateDrag()
{
  // P15.11: cancel stale computes + restore the validation payload first.
  endDragSequentialClearance();
  if (!m_gizmoRotateDragActive)
    return;

  const int idx = m_gizmoRotateDragSourceIndex;
  const int volIdx = m_gizmoRotateDragVolumeIndex;
  m_gizmoRotateDragActive = false;
  m_gizmoRotateDragSourceIndex = -1;
  m_gizmoRotateDragVolumeIndex = -1;

  if (idx < 0 || !projectService_)
    return;

  // Phase 138 (ASM-01): assemble-transform path on the assembly canvas.
  if (m_activeCanvasType == 2)
  {
    const QVector3D finalRot = projectService_->assembleRotation(idx);
    if ((finalRot - m_gizmoRotateDragStartRot).lengthSquared() <= 1e-12f)
    {
      m_gizmoRotateDragStartRot = {};
      // S1: net-zero drag -- see endGizmoMoveDrag.
      emitTransformEdited();
      return;
    }
    if (m_undoManager)
    {
      auto *cmd = new AssembleTransformCommand(idx,
                                               projectService_->assembleOffset(idx),
                                               m_gizmoRotateDragStartRot,
                                               projectService_->assembleScale(idx),
                                               projectService_);
      cmd->setNewTransform(projectService_->assembleOffset(idx),
                           finalRot,
                           projectService_->assembleScale(idx));
      if (m_undoManager->isInMacro()) {
        m_undoManager->push(cmd);
      } else {
        m_undoManager->beginMacro(tr("Rotate object (assembly)"));
        m_undoManager->push(cmd);
        m_undoManager->endMacro();
      }
    }
    m_gizmoRotateDragStartRot = {};
    // S1: rotate end -- coalesced projectChanged (command push) + cluster.
    emitTransformEdited();
    return;
  }

  const QVector3D finalRot = readTargetRot(projectService_, idx, volIdx);
  if ((finalRot - m_gizmoRotateDragStartRot).lengthSquared() <= 1e-12f)
  {
    m_gizmoRotateDragStartRot = {};
    // S1: net-zero drag -- see endGizmoMoveDrag.
    emitTransformEdited();
    return;
  }

  const QVector3D pos = readTargetPos(projectService_, idx, volIdx);
  auto hosts = projectService_->settleGizmoDrag(idx, volIdx >= 0, m_gizmoRotateStartBottoms);
  if (volIdx >= 0)
    invalidateSliceResultsForPlates(projectService_->platesForObjectInstances(idx));
  if (m_undoManager)
  {
    const QVector3D landedPos = readTargetPos(projectService_, idx, volIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx);
    auto *cmd = createTargetTransformCommand(idx, volIdx, pos, m_gizmoRotateDragStartRot, scl,
                                             landedPos, finalRot, scl, projectService_, std::move(hosts));
    if (m_undoManager->isInMacro()) {
      m_undoManager->push(cmd);
    } else {
      m_undoManager->beginMacro(volIdx >= 0 ? tr("Rotate volume") : tr("Rotate object"));
      m_undoManager->push(cmd);
      m_undoManager->endMacro();
    }
  }

  m_gizmoRotateDragStartRot = {};
  // S1: rotate end -- coalesced projectChanged (command push) + cluster.
  emitTransformEdited();
}

void EditorViewModel::beginGizmoScaleDrag()
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
  {
    m_gizmoScaleDragActive = false;
    m_gizmoScaleDragSourceIndex = -1;
    m_gizmoScaleDragVolumeIndex = -1;
    m_gizmoScaleDragStartScale = {};
    return;
  }

  m_gizmoScaleDragActive = true;
  m_gizmoScaleDragSourceIndex = idx;
  m_gizmoScaleDragVolumeIndex = (m_activeCanvasType == 2) ? -1 : activeTransformTargetVolume(this);
  // Phase 138 (ASM-01): assemble-transform baseline on the assembly canvas.
  if (m_activeCanvasType == 2)
    m_gizmoScaleDragStartScale = projectService_->assembleScale(idx);
  else
    m_gizmoScaleDragStartScale = readTargetScale(projectService_, idx, m_gizmoScaleDragVolumeIndex);
  // P15.11: scale drags drive the live clearance preview (upstream
  // Move/Scale/Rotate gizmo path, GLCanvas3D.cpp:4051-4056).
  m_gizmoScaleStartBottoms = m_activeCanvasType == 2 ? QList<double>{}
      : projectService_->gizmoStartBottoms(idx, m_gizmoScaleDragVolumeIndex >= 0);
  beginDragSequentialClearance();
}

void EditorViewModel::applyGizmoScaleFactor(int axis, float factor)
{
  const int idx = primarySelectedSourceIndex(this);
  // Batch 4B: axis 4 = uniform scale (the 4 base corner handles scale all
  // three axes together, upstream GLGizmoScale3D corner grabbers).
  if (idx < 0 || !projectService_ || axis < 1 || axis > 4)
    return;

  if (!std::isfinite(factor))
    return;

  const float clampedFactor = std::max(factor, 0.01f);
  if (qFuzzyCompare(clampedFactor, 1.0f))
    return;

  if (m_gizmoScaleDragActive && idx != m_gizmoScaleDragSourceIndex)
    return;

  // Phase 138 (ASM-01): route to the assemble transform on the assembly canvas.
  if (m_activeCanvasType == 2)
  {
    const QVector3D oldScale = projectService_->assembleScale(idx);
    QVector3D newScale = oldScale;
    // AXES-ROT: scene gizmo axes 1/2/3 = X/up/depth map to slic3r X/Z/Y.
    // Axis 4 (Batch 4B uniform corner handles) scales all three.
    if (axis == 4) {
      newScale.setX(newScale.x() * clampedFactor);
      newScale.setY(newScale.y() * clampedFactor);
      newScale.setZ(newScale.z() * clampedFactor);
    } else if (axis == 1)
      newScale.setX(newScale.x() * clampedFactor);
    else if (axis == 2)
      newScale.setZ(newScale.z() * clampedFactor);
    else
      newScale.setY(newScale.y() * clampedFactor);
    // S1 drag-frame merge (see applyGizmoMoveDelta).
    if (m_gizmoScaleDragActive)
    {
      const QSignalBlocker suppressPerFrameRelay(projectService_);
      projectService_->setAssembleScale(idx, newScale.x(), newScale.y(), newScale.z());
    }
    else
    {
      projectService_->setAssembleScale(idx, newScale.x(), newScale.y(), newScale.z());
    }
    // No slice invalidation on AssembleView (T-07).
    if (!m_gizmoScaleDragActive && m_undoManager)
    {
      auto *cmd = new AssembleTransformCommand(idx,
                                               projectService_->assembleOffset(idx),
                                               projectService_->assembleRotation(idx),
                                               oldScale,
                                               projectService_);
      cmd->setNewTransform(projectService_->assembleOffset(idx),
                           projectService_->assembleRotation(idx),
                           newScale);
      m_undoManager->push(cmd);
    }
    // S1: transform channel only during the drag frame.
    if (m_gizmoScaleDragActive)
      emit transformChanged();
    else
      emitTransformEdited();
    return;
  }

  const int volIdx = m_gizmoScaleDragActive ? m_gizmoScaleDragVolumeIndex
                                            : activeTransformTargetVolume(this);
  const QVector3D oldScale = readTargetScale(projectService_, idx, volIdx);
  QVector3D newScale = oldScale;
  // AXES-ROT: scene gizmo axes 1/2/3 = X/up/depth map to slic3r X/Z/Y.
  // Axis 4 (Batch 4B uniform corner handles) scales all three.
  if (axis == 4) {
    newScale.setX(newScale.x() * clampedFactor);
    newScale.setY(newScale.y() * clampedFactor);
    newScale.setZ(newScale.z() * clampedFactor);
  } else if (axis == 1)
    newScale.setX(newScale.x() * clampedFactor);
  else if (axis == 2)
    newScale.setZ(newScale.z() * clampedFactor);
  else
    newScale.setY(newScale.y() * clampedFactor);

  // S1 drag-frame merge (see applyGizmoMoveDelta).
  if (m_gizmoScaleDragActive)
  {
    const QSignalBlocker suppressPerFrameRelay(projectService_);
    writeTargetScale(projectService_, idx, volIdx, newScale);
  }
  else
  {
    writeTargetScale(projectService_, idx, volIdx, newScale);
  }
  if (volIdx >= 0 && m_gizmoScaleDragActive)
    refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  // P15.11: scale changed during the drag -- restart the debounced preview.
  refreshDragSequentialClearance();

  if (!m_gizmoScaleDragActive && m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx);
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, pos, rot, oldScale,
                                                     pos, rot, newScale, projectService_));
  }

  // S1: transform channel only during the drag frame; umbrella when discrete.
  if (m_gizmoScaleDragActive)
    emit transformChanged();
  else
    emitTransformEdited();
}

void EditorViewModel::endGizmoScaleDrag()
{
  // P15.11: cancel stale computes + restore the validation payload first.
  endDragSequentialClearance();
  if (!m_gizmoScaleDragActive)
    return;

  const int idx = m_gizmoScaleDragSourceIndex;
  const int volIdx = m_gizmoScaleDragVolumeIndex;
  m_gizmoScaleDragActive = false;
  m_gizmoScaleDragSourceIndex = -1;
  m_gizmoScaleDragVolumeIndex = -1;

  if (idx < 0 || !projectService_)
    return;

  // Phase 138 (ASM-01): assemble-transform path on the assembly canvas.
  if (m_activeCanvasType == 2)
  {
    const QVector3D finalScale = projectService_->assembleScale(idx);
    if ((finalScale - m_gizmoScaleDragStartScale).lengthSquared() <= 1e-12f)
    {
      m_gizmoScaleDragStartScale = {};
      // S1: net-zero drag -- see endGizmoMoveDrag.
      emitTransformEdited();
      return;
    }
    if (m_undoManager)
    {
      auto *cmd = new AssembleTransformCommand(idx,
                                               projectService_->assembleOffset(idx),
                                               projectService_->assembleRotation(idx),
                                               m_gizmoScaleDragStartScale,
                                               projectService_);
      cmd->setNewTransform(projectService_->assembleOffset(idx),
                           projectService_->assembleRotation(idx),
                           finalScale);
      if (m_undoManager->isInMacro()) {
        m_undoManager->push(cmd);
      } else {
        m_undoManager->beginMacro(tr("Scale object (assembly)"));
        m_undoManager->push(cmd);
        m_undoManager->endMacro();
      }
    }
    m_gizmoScaleDragStartScale = {};
    // S1: scale end -- coalesced projectChanged (command push) + cluster.
    emitTransformEdited();
    return;
  }

  const QVector3D finalScale = readTargetScale(projectService_, idx, volIdx);
  if ((finalScale - m_gizmoScaleDragStartScale).lengthSquared() <= 1e-12f)
  {
    m_gizmoScaleDragStartScale = {};
    // S1: net-zero drag -- see endGizmoMoveDrag.
    emitTransformEdited();
    return;
  }

  const QVector3D pos = readTargetPos(projectService_, idx, volIdx);
  auto hosts = projectService_->settleGizmoDrag(idx, volIdx >= 0, m_gizmoScaleStartBottoms);
  if (volIdx >= 0)
    invalidateSliceResultsForPlates(projectService_->platesForObjectInstances(idx));
  if (m_undoManager)
  {
    const QVector3D landedPos = readTargetPos(projectService_, idx, volIdx);
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx);
    auto *cmd = createTargetTransformCommand(idx, volIdx, pos, rot, m_gizmoScaleDragStartScale,
                                             landedPos, rot, finalScale, projectService_, std::move(hosts));
    if (m_undoManager->isInMacro()) {
      m_undoManager->push(cmd);
    } else {
      m_undoManager->beginMacro(volIdx >= 0 ? tr("Scale volume") : tr("Scale object"));
      m_undoManager->push(cmd);
      m_undoManager->endMacro();
    }
  }

  m_gizmoScaleDragStartScale = {};
  // S1: scale end -- coalesced projectChanged (command push) + cluster.
  emitTransformEdited();
}

void EditorViewModel::setObjectRotX(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldRot = readTargetRot(projectService_, idx, volIdx);
  if (qFuzzyCompare(oldRot.x(), v))
    return;
  const QVector3D newRot(v, oldRot.y(), oldRot.z());
  writeTargetRot(projectService_, idx, volIdx, newRot);
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, pos, oldRot, scl,
                                                     pos, newRot, scl, projectService_));
  }
}
void EditorViewModel::setObjectRotY(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldRot = readTargetRot(projectService_, idx, volIdx);
  if (qFuzzyCompare(oldRot.y(), v))
    return;
  const QVector3D newRot(oldRot.x(), v, oldRot.z());
  writeTargetRot(projectService_, idx, volIdx, newRot);
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, pos, oldRot, scl,
                                                     pos, newRot, scl, projectService_));
  }
}
void EditorViewModel::setObjectRotZ(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldRot = readTargetRot(projectService_, idx, volIdx);
  if (qFuzzyCompare(oldRot.z(), v))
    return;
  const QVector3D newRot(oldRot.x(), oldRot.y(), v);
  writeTargetRot(projectService_, idx, volIdx, newRot);
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, pos, oldRot, scl,
                                                     pos, newRot, scl, projectService_));
  }
}
void EditorViewModel::setObjectScaleX(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldScale = readTargetScale(projectService_, idx, volIdx);
  if (qFuzzyCompare(oldScale.x(), v))
    return;
  const QVector3D newScale = m_uniformScale ? QVector3D(v, v, v) : QVector3D(v, oldScale.y(), oldScale.z());
  writeTargetScale(projectService_, idx, volIdx, newScale);
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx);
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, pos, rot, oldScale,
                                                     pos, rot, newScale, projectService_));
  }
}
void EditorViewModel::setObjectScaleY(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldScale = readTargetScale(projectService_, idx, volIdx);
  if (qFuzzyCompare(oldScale.y(), v))
    return;
  const QVector3D newScale = m_uniformScale ? QVector3D(v, v, v) : QVector3D(oldScale.x(), v, oldScale.z());
  writeTargetScale(projectService_, idx, volIdx, newScale);
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx);
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, pos, rot, oldScale,
                                                     pos, rot, newScale, projectService_));
  }
}
void EditorViewModel::setObjectScaleZ(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldScale = readTargetScale(projectService_, idx, volIdx);
  if (qFuzzyCompare(oldScale.z(), v))
    return;
  const QVector3D newScale = m_uniformScale ? QVector3D(v, v, v) : QVector3D(oldScale.x(), oldScale.y(), v);
  writeTargetScale(projectService_, idx, volIdx, newScale);
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx);
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, pos, rot, oldScale,
                                                     pos, rot, newScale, projectService_));
  }
}
void EditorViewModel::setUniformScale(bool v)
{
  m_uniformScale = v;
  // S1: the link-scales toggle is a transform-panel state -- rides the
  // transform cluster + the transition umbrella.
  emitTransformEdited();
}

namespace {
bool vecNear(const QVector3D &a, const QVector3D &b, float eps)
{
  return std::abs(a.x() - b.x()) <= eps && std::abs(a.y() - b.y()) <= eps
         && std::abs(a.z() - b.z()) <= eps;
}
} // namespace

void EditorViewModel::captureRotateToolInitial()
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  m_rotateInitSourceIndex = idx;
  if (idx >= 0 && projectService_) {
    m_rotateInitRotation = readTargetRot(projectService_, idx, volIdx);
    m_rotateInitScale = readTargetScale(projectService_, idx, volIdx);
  }
  emit transformChanged();
}

bool EditorViewModel::canResetRotationToInitial() const
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || idx != m_rotateInitSourceIndex || !projectService_)
    return false;
  // upstream: !rotation.isApprox(m_init_rotation)
  return !vecNear(readTargetRot(projectService_, idx, volIdx), m_rotateInitRotation, 1e-3f);
}

bool EditorViewModel::canResetRotationToZero() const
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return false;
  return !vecNear(readTargetRot(projectService_, idx, volIdx), QVector3D(), 1e-3f);
}

bool EditorViewModel::canResetScale() const
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return false;
  // upstream: (m_cache.scale / 100 - Ones).norm() > 0.001
  return (readTargetScale(projectService_, idx, volIdx) - QVector3D(1.f, 1.f, 1.f)).length() > 0.001f;
}

void EditorViewModel::resetObjectRotation(bool toInitial)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return;
  if (toInitial && idx != m_rotateInitSourceIndex)
    return;
  const QVector3D pos = readTargetPos(projectService_, idx, volIdx);
  const QVector3D oldRot = readTargetRot(projectService_, idx, volIdx);
  const QVector3D oldScale = readTargetScale(projectService_, idx, volIdx);
  // reset_rotation_value(true) restores the initial matrix without offset
  // (rotation and scale); (false) is Transformation::reset_rotation().
  const QVector3D newRot = toInitial ? m_rotateInitRotation : QVector3D();
  const QVector3D newScale = toInitial ? m_rotateInitScale : oldScale;
  if (vecNear(oldRot, newRot, 1e-6f) && vecNear(oldScale, newScale, 1e-6f))
    return;
  writeTargetRot(projectService_, idx, volIdx, newRot);
  if (!vecNear(oldScale, newScale, 1e-6f))
    writeTargetScale(projectService_, idx, volIdx, newScale);
  if (m_undoManager) {
    auto *cmd = createTargetTransformCommand(idx, volIdx, pos, oldRot, oldScale,
                                             readTargetPos(projectService_, idx, volIdx),
                                             newRot, newScale, projectService_);
    cmd->setText(tr("Reset rotation"));
    // Upstream snapshots each reset on its own; the macro keeps the merging
    // TransformCommand from folding it into the preceding edit.
    if (m_undoManager->isInMacro()) {
      m_undoManager->push(cmd);
    } else {
      m_undoManager->beginMacro(tr("Reset rotation"));
      m_undoManager->push(cmd);
      m_undoManager->endMacro();
    }
  }
  emitTransformEdited();
}

void EditorViewModel::resetObjectScale()
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldScale = readTargetScale(projectService_, idx, volIdx);
  if (vecNear(oldScale, QVector3D(1.f, 1.f, 1.f), 1e-6f))
    return;
  // reset_scale_value: change_scale_value(axis, 100%) for X, Y, Z.
  const QVector3D newScale(1.f, 1.f, 1.f);
  writeTargetScale(projectService_, idx, volIdx, newScale);
  if (m_undoManager) {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx);
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx);
    auto *cmd = createTargetTransformCommand(idx, volIdx, pos, rot, oldScale,
                                             pos, rot, newScale, projectService_);
    cmd->setText(tr("Reset scale"));
    if (m_undoManager->isInMacro()) {
      m_undoManager->push(cmd);
    } else {
      m_undoManager->beginMacro(tr("Reset scale"));
      m_undoManager->push(cmd);
      m_undoManager->endMacro();
    }
  }
  emitTransformEdited();
}

float EditorViewModel::objectScalePercentX() const
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return 100.0f;
  if (volIdx >= 0)
    return (m_coordinatesType == 2) ? (projectService_->volumeScale(idx, volIdx).x() * 100.0f) : 100.0f;
  if (m_coordinatesType == 0)
  {
    const QVector3D sz = projectService_->boundingBoxSizeInCS(idx, -1, 0, false);
    const QVector3D unsz = projectService_->boundingBoxSizeInCS(idx, -1, 0, true);
    if (unsz.x() > 1e-4f)
      return (sz.x() / unsz.x()) * 100.0f;
  }
  return projectService_->objectScale(idx).x() * 100.0f;
}

float EditorViewModel::objectScalePercentY() const
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return 100.0f;
  if (volIdx >= 0)
    return (m_coordinatesType == 2) ? (projectService_->volumeScale(idx, volIdx).y() * 100.0f) : 100.0f;
  if (m_coordinatesType == 0)
  {
    const QVector3D sz = projectService_->boundingBoxSizeInCS(idx, -1, 0, false);
    const QVector3D unsz = projectService_->boundingBoxSizeInCS(idx, -1, 0, true);
    if (unsz.y() > 1e-4f)
      return (sz.y() / unsz.y()) * 100.0f;
  }
  return projectService_->objectScale(idx).y() * 100.0f;
}

float EditorViewModel::objectScalePercentZ() const
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return 100.0f;
  if (volIdx >= 0)
    return (m_coordinatesType == 2) ? (projectService_->volumeScale(idx, volIdx).z() * 100.0f) : 100.0f;
  if (m_coordinatesType == 0)
  {
    const QVector3D sz = projectService_->boundingBoxSizeInCS(idx, -1, 0, false);
    const QVector3D unsz = projectService_->boundingBoxSizeInCS(idx, -1, 0, true);
    if (unsz.z() > 1e-4f)
      return (sz.z() / unsz.z()) * 100.0f;
  }
  return projectService_->objectScale(idx).z() * 100.0f;
}

static void pushDiscreteTransformCommand(UndoRedoManager *undo, QUndoCommand *cmd,
                                         const QString &label)
{
  if (!undo || !cmd)
  {
    delete cmd;
    return;
  }
  cmd->setText(label);
  if (undo->isInMacro())
  {
    undo->push(cmd);
  }
  else
  {
    undo->beginMacro(label);
    undo->push(cmd);
    undo->endMacro();
  }
}

static void applyScalePercentAxis(EditorViewModel *vm, ProjectService *svc, UndoRedoManager *undo,
                                  int idx, int volIdx, int axis, int coordSys,
                                  bool uniformScale, float curPct, float targetPct)
{
  if (!svc || idx < 0 || targetPct <= 0.01f)
    return;
  const QVector3D oldScale = readTargetScale(svc, idx, volIdx);
  QVector3D newScale = oldScale;
  if (volIdx < 0 && (coordSys != 0 || vecNear(svc->objectRotation(idx), QVector3D(), 1e-3f)))
  {
    const float factorVal = targetPct / 100.0f;
    if (uniformScale)
      newScale = QVector3D(factorVal, factorVal, factorVal);
    else if (axis == 0)
      newScale.setX(factorVal);
    else if (axis == 1)
      newScale.setY(factorVal);
    else
      newScale.setZ(factorVal);
  }
  else if (volIdx >= 0 && coordSys == 2)
  {
    const float factorVal = targetPct / 100.0f;
    if (uniformScale)
      newScale = QVector3D(factorVal, factorVal, factorVal);
    else if (axis == 0)
      newScale.setX(factorVal);
    else if (axis == 1)
      newScale.setY(factorVal);
    else
      newScale.setZ(factorVal);
  }
  else
  {
    const float ratio = targetPct / std::max(0.01f, curPct);
    if (uniformScale)
      newScale *= ratio;
    else if (axis == 0)
      newScale.setX(newScale.x() * ratio);
    else if (axis == 1)
      newScale.setY(newScale.y() * ratio);
    else
      newScale.setZ(newScale.z() * ratio);
  }
  if (vecNear(oldScale, newScale, 1e-5f))
    return;
  writeTargetScale(svc, idx, volIdx, newScale);
  if (undo)
  {
    const QVector3D pos = readTargetPos(svc, idx, volIdx);
    const QVector3D rot = readTargetRot(svc, idx, volIdx);
    pushDiscreteTransformCommand(
        undo,
        createTargetTransformCommand(idx, volIdx, pos, rot, oldScale, pos, rot, newScale, svc),
        QObject::tr("Set scale"));
  }
  Q_UNUSED(vm);
}

void EditorViewModel::setObjectScalePercentX(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  applyScalePercentAxis(this, projectService_, m_undoManager, idx, volIdx, 0,
                        m_coordinatesType, m_uniformScale, objectScalePercentX(), v);
}

void EditorViewModel::setObjectScalePercentY(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  applyScalePercentAxis(this, projectService_, m_undoManager, idx, volIdx, 1,
                        m_coordinatesType, m_uniformScale, objectScalePercentY(), v);
}

void EditorViewModel::setObjectScalePercentZ(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  applyScalePercentAxis(this, projectService_, m_undoManager, idx, volIdx, 2,
                        m_coordinatesType, m_uniformScale, objectScalePercentZ(), v);
}

QVector3D EditorViewModel::activeTransformDimensions() const
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return QVector3D();
  return projectService_->boundingBoxSizeInCS(idx, volIdx, m_coordinatesType, false);
}

float EditorViewModel::absoluteRotX() const
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return 0.0f;
  const QVector3D r = (volIdx >= 0) ? projectService_->volumeRotationByQuaternion(idx, volIdx)
                                    : projectService_->objectRotationByQuaternion(idx);
  return std::abs(r.x()) < 1e-3f ? 0.0f : r.x();
}

float EditorViewModel::absoluteRotY() const
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return 0.0f;
  const QVector3D r = (volIdx >= 0) ? projectService_->volumeRotationByQuaternion(idx, volIdx)
                                    : projectService_->objectRotationByQuaternion(idx);
  return std::abs(r.y()) < 1e-3f ? 0.0f : r.y();
}

float EditorViewModel::absoluteRotZ() const
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return 0.0f;
  const QVector3D r = (volIdx >= 0) ? projectService_->volumeRotationByQuaternion(idx, volIdx)
                                    : projectService_->objectRotationByQuaternion(idx);
  return std::abs(r.z()) < 1e-3f ? 0.0f : r.z();
}

void EditorViewModel::syncCoordinatesTypeForTool(int gizmoMode)
{
  // Upstream defaults: Move -> World (object) / Object (volume);
  // Rotate -> World; Scale -> Object (object) / Part (volume).
  const bool isVol = hasSingleVolumeSelection();
  int desired = 0;
  if (gizmoMode == 1)      // GizmoMove
    desired = isVol ? 1 : 0;
  else if (gizmoMode == 2) // GizmoRotate
    desired = 0;
  else if (gizmoMode == 3) // GizmoScale
    desired = isVol ? 2 : 1;
  setCoordinatesType(desired);
}

void EditorViewModel::applyRelativeMove(float dxMm, float dyMm, float dzMm)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_)
    return;
  if (qFuzzyIsNull(dxMm) && qFuzzyIsNull(dyMm) && qFuzzyIsNull(dzMm))
    return;

  const QVector3D worldGlDelta = projectService_->localDeltaToWorldGl(
      idx, volIdx, dxMm, dyMm, dzMm, m_coordinatesType);
  const QVector3D appliedDelta = (volIdx >= 0)
      ? projectService_->worldGlDeltaToVolumeGlDelta(idx, worldGlDelta)
      : worldGlDelta;

  const QVector3D oldPos = readTargetPos(projectService_, idx, volIdx);
  const QVector3D newPos = oldPos + appliedDelta;
  writeTargetPos(projectService_, idx, volIdx, newPos);
  if (volIdx < 0)
    syncPlateMembershipAfterMove(idx);
  if (m_undoManager)
  {
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx);
    pushDiscreteTransformCommand(
        m_undoManager,
        createTargetTransformCommand(idx, volIdx, oldPos, rot, scl, newPos, rot, scl, projectService_),
        tr("Set position"));
  }
  emitTransformEdited();
}

void EditorViewModel::applyRelativeRotation(int axis, float deltaDeg)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_ || axis < 0 || axis > 2 || qFuzzyIsNull(deltaDeg))
    return;

  const QVector3D oldRot = readTargetRot(projectService_, idx, volIdx);
  const float dX = (axis == 0) ? deltaDeg : 0.0f;
  const float dY = (axis == 1) ? deltaDeg : 0.0f;
  const float dZ = (axis == 2) ? deltaDeg : 0.0f;
  const QVector3D newRot = projectService_->composeAxisRotation(
      idx, volIdx, dX, dY, dZ, m_coordinatesType);
  if (vecNear(oldRot, newRot, 1e-6f))
    return;
  writeTargetRot(projectService_, idx, volIdx, newRot);
  invalidateSliceResultsForCurrentPlate();
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx);
    pushDiscreteTransformCommand(
        m_undoManager,
        createTargetTransformCommand(idx, volIdx, pos, oldRot, scl, pos, newRot, scl, projectService_),
        tr("Set orientation"));
  }
  emitTransformEdited();
}

void EditorViewModel::setAbsoluteRotation(int axis, float deg)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_ || axis < 0 || axis > 2)
    return;

  const QVector3D oldRot = readTargetRot(projectService_, idx, volIdx);
  const float curAbs = (axis == 0) ? absoluteRotX()
                                   : (axis == 1 ? absoluteRotY() : absoluteRotZ());
  const float diff = deg - curAbs;
  if (qFuzzyIsNull(diff))
    return;

  const float dX = (axis == 0) ? diff : 0.0f;
  const float dY = (axis == 1) ? diff : 0.0f;
  const float dZ = (axis == 2) ? diff : 0.0f;
  const QVector3D newRot = projectService_->composeAxisRotation(
      idx, volIdx, dX, dY, dZ, m_coordinatesType);
  writeTargetRot(projectService_, idx, volIdx, newRot);
  invalidateSliceResultsForCurrentPlate();
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx);
    pushDiscreteTransformCommand(
        m_undoManager,
        createTargetTransformCommand(idx, volIdx, pos, oldRot, scl, pos, newRot, scl, projectService_),
        tr("Set absolute orientation"));
  }
  emitTransformEdited();
}

void EditorViewModel::setTargetSize(int axis, float sizeMm)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  if (idx < 0 || !projectService_ || axis < 0 || axis > 2 || sizeMm <= 0.01f)
    return;

  const QVector3D curDims = activeTransformDimensions();
  const float curAxisMm = (axis == 0) ? curDims.x() : (axis == 1 ? curDims.y() : curDims.z());
  if (curAxisMm <= 0.001f)
    return;

  const float ratio = sizeMm / curAxisMm;
  if (qFuzzyCompare(ratio, 1.0f))
    return;

  const QVector3D oldScale = readTargetScale(projectService_, idx, volIdx);
  QVector3D newScale = oldScale;
  if (m_uniformScale)
    newScale *= ratio;
  else if (axis == 0)
    newScale.setX(newScale.x() * ratio);
  else if (axis == 1)
    newScale.setY(newScale.y() * ratio);
  else
    newScale.setZ(newScale.z() * ratio);

  writeTargetScale(projectService_, idx, volIdx, newScale);
  invalidateSliceResultsForCurrentPlate();
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx);
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx);
    pushDiscreteTransformCommand(
        m_undoManager,
        createTargetTransformCommand(idx, volIdx, pos, rot, oldScale, pos, rot, newScale, projectService_),
        tr("Set size"));
  }
  emitTransformEdited();
}

void EditorViewModel::applyScaleFactor(float factor)
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldScale = projectService_->objectScale(idx);
  const QVector3D newScale(oldScale.x() * factor, oldScale.y() * factor, oldScale.z() * factor);
  projectService_->setObjectScale(idx, newScale.x(), newScale.y(), newScale.z());

  if (m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, projectService_->objectPosition(idx),
                                     projectService_->objectRotation(idx), oldScale, projectService_);
    cmd->setNewTransform(projectService_->objectPosition(idx),
                         projectService_->objectRotation(idx), newScale);
    m_undoManager->push(cmd);
  }
}

// --- Flatten / Cut (对齐上游 GLGizmoFlatten / GLGizmoCut) ---

// 5.2 batch B6: any cut-plane frame change invalidates the contour
// selection (upstream reset_cut_by_contours on plane drag/rotate, and the
// plane move resets m_part_selection, GLGizmoCut.cpp:2546/:2588-2599).
void EditorViewModel::setCutAxis(int axis)
{
  m_cutAxis = axis;
  resetCutContourState();
  emit cutToolChanged();
}
void EditorViewModel::setCutPosition(double pos)
{
  m_cutPosition = pos;
  resetCutContourState();
  emit cutToolChanged();
}
void EditorViewModel::setCutKeepMode(int mode)
{
  // Upstream GLGizmoCut.cpp:2937: the per-half "Keep" boxes are disabled
  // while "Cut to parts" is on (both halves are always kept).
  if (m_cutToParts)
    mode = 0;
  m_cutKeepMode = mode;
  emit cutToolChanged();
}

// 5.2 batch B2: per-half After-cut setters (upstream render_part_action_line,
// GLGizmoCut.cpp:3011-3013 — checking "Place on cut" clears "Flip" in the
// same half, checking "Flip" clears "Place on cut"; both checkboxes are
// disabled in parts mode, :2984-2997). The halves stay independent.
void EditorViewModel::setCutPlaceOnCutUpper(bool on)
{
  m_cutPlaceOnCutUpper = on && !m_cutToParts;
  if (m_cutPlaceOnCutUpper)
    m_cutFlipUpper = false;
  emit cutToolChanged();
}
void EditorViewModel::setCutPlaceOnCutLower(bool on)
{
  m_cutPlaceOnCutLower = on && !m_cutToParts;
  if (m_cutPlaceOnCutLower)
    m_cutFlipLower = false;
  emit cutToolChanged();
}
void EditorViewModel::setCutFlipUpper(bool on)
{
  m_cutFlipUpper = on && !m_cutToParts;
  if (m_cutFlipUpper)
    m_cutPlaceOnCutUpper = false;
  emit cutToolChanged();
}
void EditorViewModel::setCutFlipLower(bool on)
{
  m_cutFlipLower = on && !m_cutToParts;
  if (m_cutFlipLower)
    m_cutPlaceOnCutLower = false;
  emit cutToolChanged();
}

// Panel enable gates (upstream GLGizmoCut.cpp:3011-3013 disables the
// Place/Flip checkboxes of an unkept half; :3604-3611 forces keep-both and
// drops the flags with placed connector pins or parts mode).
bool EditorViewModel::cutUpperActionEnabled() const
{
  return !m_cutToParts && (m_cutKeepMode == 0 || m_cutKeepMode == 1)
      && advancedCutConnectorCount() == 0;
}
bool EditorViewModel::cutLowerActionEnabled() const
{
  return !m_cutToParts && (m_cutKeepMode == 0 || m_cutKeepMode == 2)
      && advancedCutConnectorCount() == 0;
}

void EditorViewModel::setCutToParts(bool on)
{
  // Upstream GLGizmoCut.cpp:2961-2965: ticking "Cut to parts" forces both
  // halves kept and drops the Place/Flip flags. Without KeepUpper, KeepAsParts
  // makes Cut::perform_with_plane dereference a null upper object (C1).
  // 5.2 batch B4: the connector toggle is unavailable in parts mode
  // (:2941), so an active connector editing session drops with it.
  m_cutToParts = on;
  if (on)
  {
    m_cutKeepMode = 0;
    m_cutPlaceOnCutUpper = false;
    m_cutPlaceOnCutLower = false;
    m_cutFlipUpper = false;
    m_cutFlipLower = false;
    if (m_advCutConnectors)
    {
      m_advCutConnectors = false;
      unselectAllCutConnectors();
    }
  }
  emit cutToolChanged();
}

// v5.12 gap-closure: independent groove params (对齐上游 Cut::Groove).
float EditorViewModel::grooveDepth() const { return m_grooveDepth; }
void EditorViewModel::setGrooveDepth(float v) { m_grooveDepth = v; emit cutToolChanged(); }
float EditorViewModel::grooveWidth() const { return m_grooveWidth; }
void EditorViewModel::setGrooveWidth(float v) { m_grooveWidth = v; emit cutToolChanged(); }
// Upstream clamps the Flap Angle input to 30..120 degrees
// (GLGizmoCut.cpp:2955 render_groove_angle_input) with a PI/3 (60 deg)
// default (:1982); the setter enforces the same window.
float EditorViewModel::grooveFlapsAngle() const { return m_grooveFlapsAngle; }
void EditorViewModel::setGrooveFlapsAngle(float v)
{
  m_grooveFlapsAngle = std::clamp(v, 30.0f, 120.0f);
  emit cutToolChanged();
}
// 5.2 batch B3: multi-slot groove setters (the getters ride the header's
// inline members). Upstream Count input clamps 1..100, GLGizmoCut.cpp:2767;
// the Gap input is disabled at count == 1 so a single-slot cut ignores it;
// the Groove Angle input spans 0..15, :2956).
void EditorViewModel::setCutGrooveCount(int v)
{
  const int clamped = std::clamp(v, 1, 100);
  if (m_cutGrooveCount == clamped)
    return;
  m_cutGrooveCount = clamped;
  emit cutToolChanged();
}
void EditorViewModel::setCutGrooveGap(double v)
{
  const double clamped = std::max(0.0, v);
  if (qFuzzyCompare(m_cutGrooveGap, clamped))
    return;
  m_cutGrooveGap = clamped;
  emit cutToolChanged();
}
void EditorViewModel::setCutGrooveAngle(double v)
{
  const double clamped = std::clamp(v, 0.0, 15.0);
  if (qFuzzyCompare(m_cutGrooveAngle, clamped))
    return;
  m_cutGrooveAngle = clamped;
  emit cutToolChanged();
}

// 5.2 batch B3: read-only slot spacing for the panel (upstream renders
// Spacing = gap + Cut::calculate_groove_width(groove, m_radius) disabled,
// GLGizmoCut.cpp:2976-2984, with m_radius = bounding-sphere radius of the
// selection, :1916). The geometry math stays in the engine; this only
// composes the same inputs the cut dispatch uses. 0 when nothing is selected.
double EditorViewModel::cutGrooveSpacing() const
{
  if (!projectService_)
    return 0.0;
  const int obj = primarySelectedSourceIndex(this);
  if (obj < 0 || !projectService_->rawModel()
      || size_t(obj) >= projectService_->rawModel()->objects.size()
      || !projectService_->rawModel()->objects[size_t(obj)]
      || projectService_->rawModel()->objects[size_t(obj)]->instances.empty())
    return 0.0;
  float depth = 0.f, width = 0.f, flapsAngleRad = 0.f;
  effectiveGrooveParams(&depth, &width, &flapsAngleRad);
  Slic3r::Cut::Groove groove;
  groove.depth = depth;
  groove.width = width;
  groove.flaps_angle = flapsAngleRad;
  groove.angle = float(m_cutGrooveAngle) * float(M_PI) / 180.0f;
  const float radius =
      float(projectService_->rawModel()->objects[size_t(obj)]
                ->instance_bounding_box(0)
                .radius());
  return double(m_cutGrooveGap)
       + double(Slic3r::Cut::calculate_groove_width(groove, radius));
}
float EditorViewModel::connectorDepth() const { return m_connectorDepth; }
void EditorViewModel::setConnectorDepth(float v)
{
  if (!qFuzzyCompare(m_connectorDepth, v))
  {
    m_connectorDepth = v;
    emit cutToolChanged();
    // 5.2 batch B4: the Depth change lands on every selected pin too (the
    // slider value is stored directly, GLGizmoCut.cpp:2471-2477).
    OWzx::CutConnectorPatch patch;
    patch.height = v;
    applySelectedConnectorPatch(patch, tr("Edit connector"));
  }
}

void EditorViewModel::centerCutPlane()
{
  // 将切割位置居中到选中对象中心 (对齐上游 cut plane reset). The cut position
  // is the offset from the object's bounding-box centre, so "centre" is 0
  // (it used to copy the object's world coordinate, which pushed the plane far
  // outside the object).
  if (!projectService_ || primarySelectedSourceIndex(this) < 0)
    return;
  m_cutPosition = 0.0;
  emit cutToolChanged();
}

void EditorViewModel::flattenSelected()
{
  if (!projectService_ || m_selectedSourceIndices.isEmpty())
    return;
  // Phase 129 (POLISH-02): real flatten via orientObject, which calls
  // Slic3r::orientation::orient (ProjectService::orientObject) -- the largest
  // flat face goes down, replacing the former mock.
  // Routed through autoOrientSelected(): orientObject rotates the instance
  // (like upstream OrientJob) and that path owns the "Orient" undo macro and
  // the transform-channel notification. The former private copy had no undo
  // command, so the flattened pose could not be undone.
  autoOrientSelected();
}

// ===========================================================================
// Phase 240 (GIZ-03): flatten face pick + hover highlight.
// Upstream: GLGizmoFlatten::on_mouse LeftDown (GLGizmoFlatten.cpp:22-38) ->
// Selection::flattening_rotate(normal) (Selection.cpp:1293-1310):
//   tnormal = world-space facet normal;
//   R_new   = Quaterniond().setFromTwoVectors(tnormal, -UnitZ) * R_old;
//   offset preserved. do_rotate takes the undo snapshot.
// ===========================================================================
QVector3D EditorViewModel::flattenRotationForNormal(const QVector3D &oldRotationDeg,
                                                    const QVector3D &worldNormal)
{
  // Pure-Qt port of the upstream Eigen math (Selection.cpp:1299-1305) so it
  // is unit-testable without HAS_LIBSLIC3R. QQuaternion::rotationTo is the
  // Qt equivalent of Eigen Quaterniond().setFromTwoVectors.
  //
  // Euler convention: libslic3r Geometry::assemble_transform composes
  // rotate X, then Y, then Z (Geometry.hpp:347-353), i.e. R = Rz*Ry*Rx --
  // the same convention ProjectService::setObjectRotation rebuilds the
  // instance transform with, so the returned angles round-trip through the
  // service byte-for-byte.
  const QVector3D n = worldNormal.normalized();
  if (qFuzzyIsNull(n.lengthSquared()))
    return oldRotationDeg;

  auto rotationMatrix = [](const QVector3D &eulerDeg) {
    QMatrix4x4 m;
    // Post-multiplication order Z,Y,X yields Rz*Ry*Rx (assemble_transform).
    m.rotate(eulerDeg.z(), 0.f, 0.f, 1.f);
    m.rotate(eulerDeg.y(), 0.f, 1.f, 0.f);
    m.rotate(eulerDeg.x(), 1.f, 0.f, 0.f);
    return m;
  };

  const QMatrix4x4 oldRot = rotationMatrix(oldRotationDeg);

  // Rotation aligning the world normal with the DOWN vector (-Z).
  const QQuaternion align = QQuaternion::rotationTo(n, QVector3D(0.f, 0.f, -1.f));
  QMatrix4x4 alignM;
  alignM.rotate(align);

  // R_new = R_align * R_old (upstream: rotation_matrix * old_inst_trafo).
  const QMatrix4x4 newRot = alignM * oldRot;

  // Extract Euler XYZ with the Rz*Ry*Rx convention (see above). Elements:
  // R20 = -sin(b); R10/R00 -> gamma(z); R21/R22 -> alpha(x).
  const float r20 = newRot(2, 0);
  const float b = std::asin(std::clamp(-r20, -1.f, 1.f));
  const float cb = std::cos(b);
  float a = 0.f, g = 0.f;
  if (std::abs(cb) > 1e-4f)
  {
    g = std::atan2(newRot(1, 0), newRot(0, 0));
    a = std::atan2(newRot(2, 1), newRot(2, 2));
  }
  else
  {
    // Gimbal lock: b = +/-90 deg, alpha collapses into gamma.
    g = std::atan2(-newRot(0, 1), newRot(1, 1));
    a = 0.f;
  }
  const float kRadToDeg = 180.f / float(M_PI);
  return QVector3D(a * kRadToDeg, b * kRadToDeg, g * kRadToDeg);
}

QByteArray EditorViewModel::flattenHoverData() const { return m_flattenHoverData; }

// S4: the flatten pick paths' private stage-2 helper (FlattenPickResult /
// flattenRaycast, which re-assembled the frame-mixed candidate transform)
// collapsed into the shared raycastObjectVolumes -- the chain contract lives
// in one place now (see the S4 block in the leading anonymous namespace).

void EditorViewModel::flattenHoverPick(int pickedSourceIndex,
                                       QVector3D worldOrigin,
                                       QVector3D worldDirection)
{
  if (!projectService_ || pickedSourceIndex < 0)
  {
    if (!m_flattenHoverData.isEmpty())
    {
      m_flattenHoverData.clear();
      // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
    }
    return;
  }
  // S4: the shared raycast lazily constructs the raycaster (single
  // ITS-source lambda across all entries) and walks the shared chain.
  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, pickedSourceIndex,
      worldOrigin, worldDirection);
  if (!pick.hasHit)
  {
    if (!m_flattenHoverData.isEmpty())
    {
      m_flattenHoverData.clear();
      // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
    }
    return;
  }

  // Rebuild the highlighted facet as a world-space triangle stream:
  // [int32 vertexCount][float x,y,z]* — the hovered ITS facet transformed
  // by the volume's world chain (upstream recolors the hovered flatten
  // plane, GLGizmoFlatten.cpp:107).
  const auto its = projectService_->volumeMeshIts(pick.hit.objectIndex,
                                                  pick.hit.volumeIndex);
  if (!its || pick.hit.facetIdx >= its->indices.size())
    return;
  const Slic3r::Transform3d worldTransform = pick.worldTransform;

  const Slic3r::Vec3i32 idx = its->indices[pick.hit.facetIdx];
  for (int corner = 0; corner < 3; ++corner)
  {
    if (idx(corner) < 0 || size_t(idx(corner)) >= its->vertices.size())
      return;
  }
  const Slic3r::Vec3f local[3] = {its->vertices[size_t(idx(0))],
                                  its->vertices[size_t(idx(1))],
                                  its->vertices[size_t(idx(2))]};
  QByteArray bytes;
  const int vertexCount = 3;
  bytes.reserve(int(sizeof(int)) + vertexCount * 3 * int(sizeof(float)));
  bytes.append(reinterpret_cast<const char *>(&vertexCount), int(sizeof(int)));
  for (const Slic3r::Vec3f &v : local)
  {
    const Slic3r::Vec3d w = worldTransform * v.cast<double>();
    const float coords[3] = {float(w.x()), float(w.y()), float(w.z())};
    bytes.append(reinterpret_cast<const char *>(coords), 3 * int(sizeof(float)));
  }
  if (m_flattenHoverData != bytes)
  {
    m_flattenHoverData = bytes;
    // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
  }
}

bool EditorViewModel::flattenPickFace(int pickedSourceIndex,
                                      QVector3D worldOrigin,
                                      QVector3D worldDirection)
{
  if (!projectService_ || m_selectedSourceIndices.isEmpty() || pickedSourceIndex < 0)
    return false;
  // S4: shared raycast + shared chain.
  const VolumeRaycastResult pick = raycastObjectVolumes(
      projectService_, m_sceneRaycaster, pickedSourceIndex,
      worldOrigin, worldDirection);
  if (!pick.hasHit)
    return false;

  const int idx = *m_selectedSourceIndices.constBegin();
  const QVector3D oldPos = projectService_->objectPosition(idx);
  const QVector3D oldRot = projectService_->objectRotation(idx);
  const QVector3D oldScale = projectService_->objectScale(idx);

  // Upstream math (Selection.cpp:1299-1305): rotate so the picked world
  // normal faces DOWN; the offset is preserved. The rotation stored by
  // setObjectRotation is slic3r-frame, so the GL-frame hit normal converts
  // back through the axes permutation first (upstream's world frame IS the
  // rotation frame; ours is GL).
  const QVector3D hitNormalGL(float(pick.hit.worldNormal.x()),
                              float(pick.hit.worldNormal.y()),
                              float(pick.hit.worldNormal.z()));
  const QVector3D hitNormalSlic3r =
      OWzx::SceneTransforms::glDirectionToSlic3r(hitNormalGL);
  const QVector3D newRot = flattenRotationForNormal(oldRot, hitNormalSlic3r);
  projectService_->setObjectRotation(idx, newRot.x(), newRot.y(), newRot.z());
  if (m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, oldPos, oldRot, oldScale,
                                     projectService_);
    cmd->setNewTransform(oldPos, newRot, oldScale);
    m_undoManager->push(cmd);
  }
  invalidateSliceResultsForCurrentPlate();
  statusText_ = tr("Placed on face (Gizmo)");
  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  // S1: paint/flatten plane rides the paintDataChanged carrier.
  emitPaintClusterChanged();
  return true;
}

// Shared tail of the plane-cut entry points. Cut replaces the object's volumes
// and appends the second piece, so the undo step is a whole-scene snapshot
// (the same fidelity as Split / Mesh boolean; upstream takes
// Plater::TakeSnapshot "Cut by Plane" and swaps whole objects). The retired
// per-mesh cut undo command only snapshotted one mesh and its undo spun
// forever (FB-R4-03).
bool EditorViewModel::runCutOperation(const std::function<int()> &cutOperation, int srcIdx, int keepMode)
{
  auto *cmd = m_undoManager ? new SceneSnapshotCommand(tr("Cut"), projectService_) : nullptr;
  const int cutNewIdx = cutOperation();
  if (cutNewIdx < 0)
  {
    delete cmd;
    statusText_ = projectService_->lastError().isEmpty() ? tr("Cut failed")
                                                         : projectService_->lastError();
    emit stateChanged();
    return false;
  }
  if (cmd)
  {
    cmd->setAfterState();
    m_undoManager->push(cmd);
  }
  // The cut object is replaced by its pieces, appended at the end of the
  // object list (cutNewIdx = first piece): select exactly those.
  Q_UNUSED(srcIdx); Q_UNUSED(keepMode);
  m_selectedSourceIndices.clear();
  for (int i = cutNewIdx; i < projectService_->modelCount(); ++i)
    m_selectedSourceIndices.insert(i);
  m_primarySelectedSourceIndex = cutNewIdx;
  statusText_ = tr("Object cut");
  rebuildObjectEntriesFromService();
  invalidateSliceResultsForCurrentPlate();
  refreshMeshCacheAndFitHint();
  emit stateChanged();
  return true;
}
