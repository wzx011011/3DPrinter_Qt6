#include "core/viewmodels/editor/EditorViewModelInternal.h"

using namespace OWzx::EditorInternal;


// AXES-ROT: the transform sidebar presents SLIC3R coordinates (upstream
// transform panel: X right, Y depth, Z height). objectPosition() carries the
// GL-convention tuple (x, height, -depth), so Y/ Z flip here.
float EditorViewModel::objectPosX() const { return projectService_ ? projectService_->objectPosition(primarySelectedSourceIndex(this)).x() : 0; }
float EditorViewModel::objectPosY() const { return projectService_ ? -projectService_->objectPosition(primarySelectedSourceIndex(this)).z() : 0; }
float EditorViewModel::objectPosZ() const { return projectService_ ? projectService_->objectPosition(primarySelectedSourceIndex(this)).y() : 0; }
float EditorViewModel::objectRotX() const { return projectService_ ? projectService_->objectRotation(primarySelectedSourceIndex(this)).x() : 0; }
float EditorViewModel::objectRotY() const { return projectService_ ? projectService_->objectRotation(primarySelectedSourceIndex(this)).y() : 0; }
float EditorViewModel::objectRotZ() const { return projectService_ ? projectService_->objectRotation(primarySelectedSourceIndex(this)).z() : 0; }
float EditorViewModel::objectScaleX() const { return projectService_ ? projectService_->objectScale(primarySelectedSourceIndex(this)).x() : 1; }
float EditorViewModel::objectScaleY() const { return projectService_ ? projectService_->objectScale(primarySelectedSourceIndex(this)).y() : 1; }
float EditorViewModel::objectScaleZ() const { return projectService_ ? projectService_->objectScale(primarySelectedSourceIndex(this)).z() : 1; }
bool EditorViewModel::uniformScale() const { return m_uniformScale; }
bool EditorViewModel::hasObjectManipSelection() const { return selectedObjectCount() == 1 && !hasSelectedVolume(); }

void EditorViewModel::setObjectPosX(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldPos = projectService_->objectPosition(idx);
  if (qFuzzyCompare(oldPos.x(), v))
    return;
  projectService_->setObjectPosition(idx, v, oldPos.y(), oldPos.z());
  syncPlateMembershipAfterMove(idx);
  if (m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, oldPos, projectService_->objectRotation(idx),
                                     projectService_->objectScale(idx), projectService_);
    cmd->setNewTransform(QVector3D(v, oldPos.y(), oldPos.z()),
                         projectService_->objectRotation(idx),
                         projectService_->objectScale(idx));
    m_undoManager->push(cmd);
  }
}
void EditorViewModel::setObjectPosY(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldPos = projectService_->objectPosition(idx);
  // AXES-ROT: sidebar Y is slic3r depth = -GL.z.
  const float glZ = -v;
  if (qFuzzyCompare(oldPos.z(), glZ))
    return;
  projectService_->setObjectPosition(idx, oldPos.x(), oldPos.y(), glZ);
  syncPlateMembershipAfterMove(idx);
  if (m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, oldPos, projectService_->objectRotation(idx),
                                     projectService_->objectScale(idx), projectService_);
    cmd->setNewTransform(QVector3D(oldPos.x(), oldPos.y(), glZ),
                         projectService_->objectRotation(idx),
                         projectService_->objectScale(idx));
    m_undoManager->push(cmd);
  }
}
void EditorViewModel::setObjectPosZ(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldPos = projectService_->objectPosition(idx);
  // AXES-ROT: sidebar Z is slic3r height = GL.y.
  if (qFuzzyCompare(oldPos.y(), v))
    return;
  projectService_->setObjectPosition(idx, oldPos.x(), v, oldPos.z());
  if (m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, oldPos, projectService_->objectRotation(idx),
                                     projectService_->objectScale(idx), projectService_);
    cmd->setNewTransform(QVector3D(oldPos.x(), v, oldPos.z()),
                         projectService_->objectRotation(idx),
                         projectService_->objectScale(idx));
    m_undoManager->push(cmd);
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
    m_gizmoMoveDragStartPos = {};
    return;
  }

  m_gizmoMoveDragActive = true;
  m_gizmoMoveDragSourceIndex = idx;
  // Phase 138 (ASM-01): on the assembly canvas the baseline is the per-instance
  // assemble transform (ModelInstance::m_assemble_transformation, Model.hpp:1280-1294).
  if (m_activeCanvasType == 2)
    m_gizmoMoveDragStartPos = projectService_->assembleOffset(idx);
  else
    m_gizmoMoveDragStartPos = projectService_->objectPosition(idx);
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

  const QVector3D oldPos = projectService_->objectPosition(idx);
  const QVector3D newPos = oldPos + delta;
  // S1 drag-frame merge (see the assemble branch above).
  if (m_gizmoMoveDragActive)
  {
    const QSignalBlocker suppressPerFrameRelay(projectService_);
    projectService_->setObjectPosition(idx, newPos.x(), newPos.y(), newPos.z());
  }
  else
  {
    projectService_->setObjectPosition(idx, newPos.x(), newPos.y(), newPos.z());
  }
  invalidateSliceResultsForCurrentPlate();
  // P15.11: object moved during the drag -- restart the debounced preview.
  refreshDragSequentialClearance();

  if (!m_gizmoMoveDragActive && m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, oldPos, projectService_->objectRotation(idx),
                                     projectService_->objectScale(idx), projectService_);
    cmd->setNewTransform(newPos,
                         projectService_->objectRotation(idx),
                         projectService_->objectScale(idx));
    m_undoManager->push(cmd);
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
  m_gizmoMoveDragActive = false;
  m_gizmoMoveDragSourceIndex = -1;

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

  const QVector3D finalPos = projectService_->objectPosition(idx);
  const QVector3D delta = finalPos - m_gizmoMoveDragStartPos;
  if (delta.lengthSquared() <= 1e-12f)
  {
    m_gizmoMoveDragStartPos = {};
    // S1: net-zero drag -- see the assemble branch above.
    emitTransformEdited();
    return;
  }

  if (m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, m_gizmoMoveDragStartPos,
                                     projectService_->objectRotation(idx),
                                     projectService_->objectScale(idx), projectService_);
    cmd->setNewTransform(finalPos,
                         projectService_->objectRotation(idx),
                         projectService_->objectScale(idx));
    if (m_undoManager->isInMacro()) {
      m_undoManager->push(cmd);
    } else {
      m_undoManager->beginMacro(tr("Move object"));
      m_undoManager->push(cmd);
      m_undoManager->endMacro();
    }
  }

  m_gizmoMoveDragStartPos = {};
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
    m_gizmoRotateDragStartRot = {};
    return;
  }

  m_gizmoRotateDragActive = true;
  m_gizmoRotateDragSourceIndex = idx;
  // Phase 138 (ASM-01): assemble-transform baseline on the assembly canvas.
  if (m_activeCanvasType == 2)
    m_gizmoRotateDragStartRot = projectService_->assembleRotation(idx);
  else
    m_gizmoRotateDragStartRot = projectService_->objectRotation(idx);
  // P15.11: rotate drags drive the live clearance preview too (upstream
  // update_sequential_clearance runs for the Move/Scale/Rotate gizmos,
  // GLCanvas3D.cpp:4051-4056).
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

  const QVector3D oldRot = projectService_->objectRotation(idx);
  QVector3D newRot = oldRot;
  // AXES-ROT: gizmo rings are scene-axis aligned (1=X, 2=up, 3=depth). Under
  // the rotation mapping a scene-frame axial rotation maps to the slic3r
  // Euler components as 1->X(+), 2->Z(+), 3->Y(-) — the depth ring negates.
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
    projectService_->setObjectRotation(idx, newRot.x(), newRot.y(), newRot.z());
  }
  else
  {
    projectService_->setObjectRotation(idx, newRot.x(), newRot.y(), newRot.z());
  }
  invalidateSliceResultsForCurrentPlate();
  // P15.11: rotation changed during the drag -- restart the debounced preview.
  refreshDragSequentialClearance();

  if (!m_gizmoRotateDragActive && m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, projectService_->objectPosition(idx),
                                     oldRot, projectService_->objectScale(idx),
                                     projectService_);
    cmd->setNewTransform(projectService_->objectPosition(idx),
                         newRot,
                         projectService_->objectScale(idx));
    m_undoManager->push(cmd);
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
  m_gizmoRotateDragActive = false;
  m_gizmoRotateDragSourceIndex = -1;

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

  const QVector3D finalRot = projectService_->objectRotation(idx);
  if ((finalRot - m_gizmoRotateDragStartRot).lengthSquared() <= 1e-12f)
  {
    m_gizmoRotateDragStartRot = {};
    // S1: net-zero drag -- see endGizmoMoveDrag.
    emitTransformEdited();
    return;
  }

  if (m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, projectService_->objectPosition(idx),
                                     m_gizmoRotateDragStartRot,
                                     projectService_->objectScale(idx),
                                     projectService_);
    cmd->setNewTransform(projectService_->objectPosition(idx),
                         finalRot,
                         projectService_->objectScale(idx));
    if (m_undoManager->isInMacro()) {
      m_undoManager->push(cmd);
    } else {
      m_undoManager->beginMacro(tr("Rotate object"));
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
    m_gizmoScaleDragStartScale = {};
    return;
  }

  m_gizmoScaleDragActive = true;
  m_gizmoScaleDragSourceIndex = idx;
  // Phase 138 (ASM-01): assemble-transform baseline on the assembly canvas.
  if (m_activeCanvasType == 2)
    m_gizmoScaleDragStartScale = projectService_->assembleScale(idx);
  else
    m_gizmoScaleDragStartScale = projectService_->objectScale(idx);
  // P15.11: scale drags drive the live clearance preview (upstream
  // Move/Scale/Rotate gizmo path, GLCanvas3D.cpp:4051-4056).
  beginDragSequentialClearance();
}

void EditorViewModel::applyGizmoScaleFactor(int axis, float factor)
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_ || axis < 1 || axis > 3)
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
    if (axis == 1)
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

  const QVector3D oldScale = projectService_->objectScale(idx);
  QVector3D newScale = oldScale;
  // AXES-ROT: scene gizmo axes 1/2/3 = X/up/depth map to slic3r X/Z/Y.
  if (axis == 1)
    newScale.setX(newScale.x() * clampedFactor);
  else if (axis == 2)
    newScale.setZ(newScale.z() * clampedFactor);
  else
    newScale.setY(newScale.y() * clampedFactor);

  // S1 drag-frame merge (see applyGizmoMoveDelta).
  if (m_gizmoScaleDragActive)
  {
    const QSignalBlocker suppressPerFrameRelay(projectService_);
    projectService_->setObjectScale(idx, newScale.x(), newScale.y(), newScale.z());
  }
  else
  {
    projectService_->setObjectScale(idx, newScale.x(), newScale.y(), newScale.z());
  }
  invalidateSliceResultsForCurrentPlate();
  // P15.11: scale changed during the drag -- restart the debounced preview.
  refreshDragSequentialClearance();

  if (!m_gizmoScaleDragActive && m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, projectService_->objectPosition(idx),
                                     projectService_->objectRotation(idx), oldScale,
                                     projectService_);
    cmd->setNewTransform(projectService_->objectPosition(idx),
                         projectService_->objectRotation(idx),
                         newScale);
    m_undoManager->push(cmd);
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
  m_gizmoScaleDragActive = false;
  m_gizmoScaleDragSourceIndex = -1;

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

  const QVector3D finalScale = projectService_->objectScale(idx);
  if ((finalScale - m_gizmoScaleDragStartScale).lengthSquared() <= 1e-12f)
  {
    m_gizmoScaleDragStartScale = {};
    // S1: net-zero drag -- see endGizmoMoveDrag.
    emitTransformEdited();
    return;
  }

  if (m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, projectService_->objectPosition(idx),
                                     projectService_->objectRotation(idx),
                                     m_gizmoScaleDragStartScale,
                                     projectService_);
    cmd->setNewTransform(projectService_->objectPosition(idx),
                         projectService_->objectRotation(idx),
                         finalScale);
    if (m_undoManager->isInMacro()) {
      m_undoManager->push(cmd);
    } else {
      m_undoManager->beginMacro(tr("Scale object"));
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
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldRot = projectService_->objectRotation(idx);
  if (qFuzzyCompare(oldRot.x(), v))
    return;
  projectService_->setObjectRotation(idx, v, oldRot.y(), oldRot.z());
  if (m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, projectService_->objectPosition(idx),
                                     oldRot, projectService_->objectScale(idx), projectService_);
    cmd->setNewTransform(projectService_->objectPosition(idx),
                         QVector3D(v, oldRot.y(), oldRot.z()),
                         projectService_->objectScale(idx));
    m_undoManager->push(cmd);
  }
}
void EditorViewModel::setObjectRotY(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldRot = projectService_->objectRotation(idx);
  if (qFuzzyCompare(oldRot.y(), v))
    return;
  projectService_->setObjectRotation(idx, oldRot.x(), v, oldRot.z());
  if (m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, projectService_->objectPosition(idx),
                                     oldRot, projectService_->objectScale(idx), projectService_);
    cmd->setNewTransform(projectService_->objectPosition(idx),
                         QVector3D(oldRot.x(), v, oldRot.z()),
                         projectService_->objectScale(idx));
    m_undoManager->push(cmd);
  }
}
void EditorViewModel::setObjectRotZ(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldRot = projectService_->objectRotation(idx);
  if (qFuzzyCompare(oldRot.z(), v))
    return;
  projectService_->setObjectRotation(idx, oldRot.x(), oldRot.y(), v);
  if (m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, projectService_->objectPosition(idx),
                                     oldRot, projectService_->objectScale(idx), projectService_);
    cmd->setNewTransform(projectService_->objectPosition(idx),
                         QVector3D(oldRot.x(), oldRot.y(), v),
                         projectService_->objectScale(idx));
    m_undoManager->push(cmd);
  }
}
void EditorViewModel::setObjectScaleX(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldScale = projectService_->objectScale(idx);
  if (qFuzzyCompare(oldScale.x(), v))
    return;
  if (m_uniformScale)
    projectService_->setObjectScaleUniform(idx, v);
  else
    projectService_->setObjectScale(idx, v, oldScale.y(), oldScale.z());
  if (m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, projectService_->objectPosition(idx),
                                     projectService_->objectRotation(idx), oldScale, projectService_);
    cmd->setNewTransform(projectService_->objectPosition(idx),
                         projectService_->objectRotation(idx),
                         m_uniformScale ? QVector3D(v, v, v) : QVector3D(v, oldScale.y(), oldScale.z()));
    m_undoManager->push(cmd);
  }
}
void EditorViewModel::setObjectScaleY(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldScale = projectService_->objectScale(idx);
  if (qFuzzyCompare(oldScale.y(), v))
    return;
  if (m_uniformScale)
    projectService_->setObjectScaleUniform(idx, v);
  else
    projectService_->setObjectScale(idx, oldScale.x(), v, oldScale.z());
  if (m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, projectService_->objectPosition(idx),
                                     projectService_->objectRotation(idx), oldScale, projectService_);
    cmd->setNewTransform(projectService_->objectPosition(idx),
                         projectService_->objectRotation(idx),
                         m_uniformScale ? QVector3D(v, v, v) : QVector3D(oldScale.x(), v, oldScale.z()));
    m_undoManager->push(cmd);
  }
}
void EditorViewModel::setObjectScaleZ(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldScale = projectService_->objectScale(idx);
  if (qFuzzyCompare(oldScale.z(), v))
    return;
  if (m_uniformScale)
    projectService_->setObjectScaleUniform(idx, v);
  else
    projectService_->setObjectScale(idx, oldScale.x(), oldScale.y(), v);
  if (m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, projectService_->objectPosition(idx),
                                     projectService_->objectRotation(idx), oldScale, projectService_);
    cmd->setNewTransform(projectService_->objectPosition(idx),
                         projectService_->objectRotation(idx),
                         m_uniformScale ? QVector3D(v, v, v) : QVector3D(oldScale.x(), oldScale.y(), v));
    m_undoManager->push(cmd);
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
  m_rotateInitSourceIndex = idx;
  if (idx >= 0 && projectService_) {
    m_rotateInitRotation = projectService_->objectRotation(idx);
    m_rotateInitScale = projectService_->objectScale(idx);
  }
  emit transformChanged();
}

bool EditorViewModel::canResetRotationToInitial() const
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || idx != m_rotateInitSourceIndex || !projectService_)
    return false;
  // upstream: !rotation.isApprox(m_init_rotation)
  return !vecNear(projectService_->objectRotation(idx), m_rotateInitRotation, 1e-3f);
}

bool EditorViewModel::canResetRotationToZero() const
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
    return false;
  return !vecNear(projectService_->objectRotation(idx), QVector3D(), 1e-3f);
}

bool EditorViewModel::canResetScale() const
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
    return false;
  // upstream: (m_cache.scale / 100 - Ones).norm() > 0.001
  return (projectService_->objectScale(idx) - QVector3D(1.f, 1.f, 1.f)).length() > 0.001f;
}

void EditorViewModel::resetObjectRotation(bool toInitial)
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
    return;
  if (toInitial && idx != m_rotateInitSourceIndex)
    return;
  const QVector3D pos = projectService_->objectPosition(idx);
  const QVector3D oldRot = projectService_->objectRotation(idx);
  const QVector3D oldScale = projectService_->objectScale(idx);
  // reset_rotation_value(true) restores the initial matrix without offset
  // (rotation and scale); (false) is Transformation::reset_rotation().
  const QVector3D newRot = toInitial ? m_rotateInitRotation : QVector3D();
  const QVector3D newScale = toInitial ? m_rotateInitScale : oldScale;
  if (vecNear(oldRot, newRot, 1e-6f) && vecNear(oldScale, newScale, 1e-6f))
    return;
  projectService_->setObjectRotation(idx, newRot.x(), newRot.y(), newRot.z());
  if (!vecNear(oldScale, newScale, 1e-6f))
    projectService_->setObjectScale(idx, newScale.x(), newScale.y(), newScale.z());
  if (m_undoManager) {
    auto *cmd = new TransformCommand(idx, pos, oldRot, oldScale, projectService_);
    cmd->setNewTransform(projectService_->objectPosition(idx), newRot, newScale);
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
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldScale = projectService_->objectScale(idx);
  if (vecNear(oldScale, QVector3D(1.f, 1.f, 1.f), 1e-6f))
    return;
  // reset_scale_value: change_scale_value(axis, 100%) for X, Y, Z.
  projectService_->setObjectScale(idx, 1.f, 1.f, 1.f);
  if (m_undoManager) {
    auto *cmd = new TransformCommand(idx, projectService_->objectPosition(idx),
                                     projectService_->objectRotation(idx), oldScale, projectService_);
    cmd->setNewTransform(projectService_->objectPosition(idx),
                         projectService_->objectRotation(idx), QVector3D(1.f, 1.f, 1.f));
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

void EditorViewModel::resetObjectTransform()
{
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
    return;

  const QVector3D oldPos = projectService_->objectPosition(idx);
  const QVector3D oldRot = projectService_->objectRotation(idx);
  const QVector3D oldScale = projectService_->objectScale(idx);

  projectService_->setObjectPosition(idx, 0, 0, 0);
  projectService_->setObjectRotation(idx, 0, 0, 0);
  projectService_->setObjectScaleUniform(idx, 1);

  if (m_undoManager)
  {
    auto *cmd = new TransformCommand(idx, oldPos, oldRot, oldScale, projectService_);
    cmd->setNewTransform(QVector3D(0, 0, 0), QVector3D(0, 0, 0), QVector3D(1, 1, 1));
    m_undoManager->push(cmd);
  }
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

void EditorViewModel::setCutAxis(int axis)
{
  m_cutAxis = axis;
  emit cutToolChanged();
}
void EditorViewModel::setCutPosition(double pos)
{
  m_cutPosition = pos;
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

void EditorViewModel::setCutPlaceOnCut(bool on)
{
  // Upstream GLGizmoCut.cpp:2943: "Place on cut" is disabled in parts mode.
  m_cutPlaceOnCut = on && !m_cutToParts;
  emit cutToolChanged();
}

void EditorViewModel::setCutToParts(bool on)
{
  // Upstream GLGizmoCut.cpp:2961-2965: ticking "Cut to parts" forces both
  // halves kept and clears place-on-cut. Without KeepUpper, KeepAsParts makes
  // Cut::perform_with_plane dereference a null upper object (C1).
  m_cutToParts = on;
  if (on)
  {
    m_cutKeepMode = 0;
    m_cutPlaceOnCut = false;
  }
  emit cutToolChanged();
}

// Cut connector settings (对齐上游 GLGizmoCut connector)
int EditorViewModel::cutMode() const { return m_cutMode; }
void EditorViewModel::setCutMode(int mode)
{
  if (m_cutMode != mode)
  {
    m_cutMode = mode;
    emit cutToolChanged();
  }
}
int EditorViewModel::connectorType() const { return m_connectorType; }
void EditorViewModel::setConnectorType(int v)
{
  if (m_connectorType == v)
    return;

  m_connectorType = v;

  // 对齐上游 GLGizmoCut: Dowel 固定 Prism，Snap 固定 Circle。
  if (m_connectorType == 1)
    m_connectorStyle = 0;
  else if (m_connectorType == 2)
    m_connectorShape = 3;

  emit cutToolChanged();
}
int EditorViewModel::connectorStyle() const { return m_connectorStyle; }
void EditorViewModel::setConnectorStyle(int v)
{
  if (m_connectorType != 0)
    v = 0;
  if (m_connectorStyle != v)
  {
    m_connectorStyle = v;
    emit cutToolChanged();
  }
}
int EditorViewModel::connectorShape() const { return m_connectorShape; }
void EditorViewModel::setConnectorShape(int v)
{
  if (m_connectorType == 2)
    v = 3;
  if (m_connectorShape != v)
  {
    m_connectorShape = v;
    emit cutToolChanged();
  }
}
float EditorViewModel::connectorSize() const { return m_connectorSize; }
void EditorViewModel::setConnectorSize(float v)
{
  if (!qFuzzyCompare(m_connectorSize, v))
  {
    m_connectorSize = v;
    emit cutToolChanged();
  }
}
// v5.12 gap-closure: independent groove params (对齐上游 Cut::Groove).
float EditorViewModel::grooveDepth() const { return m_grooveDepth; }
void EditorViewModel::setGrooveDepth(float v) { m_grooveDepth = v; emit cutToolChanged(); }
float EditorViewModel::grooveWidth() const { return m_grooveWidth; }
void EditorViewModel::setGrooveWidth(float v) { m_grooveWidth = v; emit cutToolChanged(); }
float EditorViewModel::grooveFlapsAngle() const { return m_grooveFlapsAngle; }
void EditorViewModel::setGrooveFlapsAngle(float v) { m_grooveFlapsAngle = v; emit cutToolChanged(); }
float EditorViewModel::connectorDepth() const { return m_connectorDepth; }
void EditorViewModel::setConnectorDepth(float v)
{
  if (!qFuzzyCompare(m_connectorDepth, v))
  {
    m_connectorDepth = v;
    emit cutToolChanged();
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
// Plater::TakeSnapshot "Cut by Plane" and swaps whole objects). The former
// CutCommand only snapshotted one mesh and its undo spun forever (FB-R4-03).
bool EditorViewModel::runCutOperation(const std::function<int()> &performCut, int srcIdx, int keepMode)
{
  auto *cmd = m_undoManager ? new SceneSnapshotCommand(tr("Cut"), projectService_) : nullptr;
  const int cutNewIdx = performCut();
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
void EditorViewModel::cutSelected(int axis, double position)
{
  if (!projectService_ || m_selectedSourceIndices.isEmpty())
    return;

  // 对齐上游 GLGizmoCut::perform_cut()
  // 仅支持单对象切割
  if (m_selectedSourceIndices.size() != 1)
  {
    statusText_ = tr("切割操作仅支持选中单个对象");
    emit stateChanged();
    return;
  }

  const int srcIdx = *m_selectedSourceIndices.constBegin();
  const QString origName = (srcIdx >= 0 && srcIdx < m_objects.size())
                               ? m_objects[srcIdx].name
                               : tr("对象");
  statusText_ = tr("正在切割对象...");
  emit stateChanged();

  runCutOperation([&]() {
                    return projectService_->cutObject(srcIdx, axis, position, m_cutKeepMode,
                                                      m_cutPlaceOnCut, m_cutToParts);
                  },
                  srcIdx, m_cutKeepMode);
  return;
  // Capture undo command before cut (captures source mesh snapshot and object count)
  auto *cmd = new CutCommand(srcIdx, axis, position, m_cutKeepMode, projectService_, this);
  cmd->setCutOptions(m_cutPlaceOnCut, m_cutToParts);
  // Mock mode: 将对象沿指定轴切割为上下两部分
  const int newIdx = projectService_->addObject(origName + tr("_upper"));
  if (newIdx >= 0)
  {
    if (m_undoManager)
      m_undoManager->push(cmd);

    // Mock: 缩放上半部分和下半部分
    projectService_->setObjectPosition(newIdx,
                                       projectService_->objectPosition(srcIdx).x() + 2,
                                       projectService_->objectPosition(srcIdx).y(),
                                       projectService_->objectPosition(srcIdx).z() + (axis == 2 ? 5 : 0));

    if (m_cutKeepMode != 2) // 保留上半
    {
      m_selectedSourceIndices.clear();
      m_selectedSourceIndices.insert(srcIdx);
      m_selectedSourceIndices.insert(newIdx);
    }
    else // 仅保留下半
    {
      m_selectedSourceIndices.clear();
      m_selectedSourceIndices.insert(srcIdx);
    }
    statusText_ = tr("已切割为 2 个部分（Mock）");
  }
  else
  {
    delete cmd;
    statusText_ = tr("切割失败");
  }

  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  emit stateChanged();
}
