// EditorViewModel TU split (PHASE-E-SIZE: EditorTransformGizmo.cpp stays
// <= 2000 lines) -- one cohesive domain: the SIDEBAR NUMERIC-PANEL edit
// paths. Rotation-tool capture + resets, scale-percent triplets, absolute
// rotation, target size, relative moves/rotations and the object-wide scale
// factor all route through the shared target-resolution helpers
// (EditorTransformTargets.h: volume scope, then PER-INSTANCE-SEL instance
// scope, then the legacy object-level first-instance proxy).
#include "core/viewmodels/editor/EditorViewModelInternal.h"
#include "core/viewmodels/editor/EditorTransformTargets.h"

#include <algorithm>
#include <cmath>

using namespace OWzx::EditorInternal;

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
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  m_rotateInitSourceIndex = idx;
  if (idx >= 0 && projectService_) {
    m_rotateInitRotation = readTargetRot(projectService_, idx, volIdx, instIdx);
    m_rotateInitScale = readTargetScale(projectService_, idx, volIdx, instIdx);
  }
  emit transformChanged();
}

bool EditorViewModel::canResetRotationToInitial() const
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || idx != m_rotateInitSourceIndex || !projectService_)
    return false;
  // upstream: !rotation.isApprox(m_init_rotation)
  return !vecNear(readTargetRot(projectService_, idx, volIdx, instIdx), m_rotateInitRotation, 1e-3f);
}

bool EditorViewModel::canResetRotationToZero() const
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_)
    return false;
  return !vecNear(readTargetRot(projectService_, idx, volIdx, instIdx), QVector3D(), 1e-3f);
}

bool EditorViewModel::canResetScale() const
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_)
    return false;
  // upstream: (m_cache.scale / 100 - Ones).norm() > 0.001
  return (readTargetScale(projectService_, idx, volIdx, instIdx) - QVector3D(1.f, 1.f, 1.f)).length() > 0.001f;
}

void EditorViewModel::resetObjectRotation(bool toInitial)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_)
    return;
  if (toInitial && idx != m_rotateInitSourceIndex)
    return;
  const QVector3D pos = readTargetPos(projectService_, idx, volIdx, instIdx);
  const QVector3D oldRot = readTargetRot(projectService_, idx, volIdx, instIdx);
  const QVector3D oldScale = readTargetScale(projectService_, idx, volIdx, instIdx);
  // reset_rotation_value(true) restores the initial matrix without offset
  // (rotation and scale); (false) is Transformation::reset_rotation().
  const QVector3D newRot = toInitial ? m_rotateInitRotation : QVector3D();
  const QVector3D newScale = toInitial ? m_rotateInitScale : oldScale;
  if (vecNear(oldRot, newRot, 1e-6f) && vecNear(oldScale, newScale, 1e-6f))
    return;
  writeTargetRot(projectService_, idx, volIdx, instIdx, newRot);
  if (!vecNear(oldScale, newScale, 1e-6f))
    writeTargetScale(projectService_, idx, volIdx, instIdx, newScale);
  if (m_undoManager) {
    auto *cmd = createTargetTransformCommand(idx, volIdx, instIdx, pos, oldRot, oldScale,
                                             readTargetPos(projectService_, idx, volIdx, instIdx),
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
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldScale = readTargetScale(projectService_, idx, volIdx, instIdx);
  if (vecNear(oldScale, QVector3D(1.f, 1.f, 1.f), 1e-6f))
    return;
  // reset_scale_value: change_scale_value(axis, 100%) for X, Y, Z.
  const QVector3D newScale(1.f, 1.f, 1.f);
  writeTargetScale(projectService_, idx, volIdx, instIdx, newScale);
  if (m_undoManager) {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx, instIdx);
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx, instIdx);
    auto *cmd = createTargetTransformCommand(idx, volIdx, instIdx, pos, rot, oldScale,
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
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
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
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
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
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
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
                                  int idx, int volIdx, int instIdx, int axis, int coordSys,
                                  bool uniformScale, float curPct, float targetPct)
{
  if (!svc || idx < 0 || targetPct <= 0.01f)
    return;
  const QVector3D oldScale = readTargetScale(svc, idx, volIdx, instIdx);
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
  writeTargetScale(svc, idx, volIdx, instIdx, newScale);
  if (undo)
  {
    const QVector3D pos = readTargetPos(svc, idx, volIdx, instIdx);
    const QVector3D rot = readTargetRot(svc, idx, volIdx, instIdx);
    pushDiscreteTransformCommand(
        undo,
        createTargetTransformCommand(idx, volIdx, instIdx, pos, rot, oldScale, pos, rot, newScale, svc),
        QObject::tr("Set scale"));
  }
  Q_UNUSED(vm);
}

void EditorViewModel::setObjectScalePercentX(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  applyScalePercentAxis(this, projectService_, m_undoManager, idx, volIdx,
                        activeTransformTargetInstance(this, idx, volIdx), 0,
                        m_coordinatesType, m_uniformScale, objectScalePercentX(), v);
}

void EditorViewModel::setObjectScalePercentY(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  applyScalePercentAxis(this, projectService_, m_undoManager, idx, volIdx,
                        activeTransformTargetInstance(this, idx, volIdx), 1,
                        m_coordinatesType, m_uniformScale, objectScalePercentY(), v);
}

void EditorViewModel::setObjectScalePercentZ(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  applyScalePercentAxis(this, projectService_, m_undoManager, idx, volIdx,
                        activeTransformTargetInstance(this, idx, volIdx), 2,
                        m_coordinatesType, m_uniformScale, objectScalePercentZ(), v);
}

QVector3D EditorViewModel::activeTransformDimensions() const
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_)
    return QVector3D();
  return projectService_->boundingBoxSizeInCS(idx, volIdx, m_coordinatesType, false);
}

float EditorViewModel::absoluteRotX() const
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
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
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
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
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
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
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_)
    return;
  if (qFuzzyIsNull(dxMm) && qFuzzyIsNull(dyMm) && qFuzzyIsNull(dzMm))
    return;

  const QVector3D worldGlDelta = projectService_->localDeltaToWorldGl(
      idx, volIdx, dxMm, dyMm, dzMm, m_coordinatesType);
  const QVector3D appliedDelta = (volIdx >= 0)
      ? projectService_->worldGlDeltaToVolumeGlDelta(idx, worldGlDelta)
      : worldGlDelta;

  const QVector3D oldPos = readTargetPos(projectService_, idx, volIdx, instIdx);
  const QVector3D newPos = oldPos + appliedDelta;
  writeTargetPos(projectService_, idx, volIdx, instIdx, newPos);
  if (volIdx < 0)
    syncPlateMembershipAfterMove(idx);
  if (m_undoManager)
  {
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx, instIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx, instIdx);
    pushDiscreteTransformCommand(
        m_undoManager,
        createTargetTransformCommand(idx, volIdx, instIdx, oldPos, rot, scl, newPos, rot, scl, projectService_),
        tr("Set position"));
  }
  emitTransformEdited();
}

void EditorViewModel::applyRelativeRotation(int axis, float deltaDeg)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_ || axis < 0 || axis > 2 || qFuzzyIsNull(deltaDeg))
    return;

  const QVector3D oldRot = readTargetRot(projectService_, idx, volIdx, instIdx);
  const float dX = (axis == 0) ? deltaDeg : 0.0f;
  const float dY = (axis == 1) ? deltaDeg : 0.0f;
  const float dZ = (axis == 2) ? deltaDeg : 0.0f;
  const QVector3D newRot = projectService_->composeAxisRotation(
      idx, volIdx, dX, dY, dZ, m_coordinatesType, instIdx);
  if (vecNear(oldRot, newRot, 1e-6f))
    return;
  writeTargetRot(projectService_, idx, volIdx, instIdx, newRot);
  invalidateSliceResultsForCurrentPlate();
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx, instIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx, instIdx);
    pushDiscreteTransformCommand(
        m_undoManager,
        createTargetTransformCommand(idx, volIdx, instIdx, pos, oldRot, scl, pos, newRot, scl, projectService_),
        tr("Set orientation"));
  }
  emitTransformEdited();
}

void EditorViewModel::setAbsoluteRotation(int axis, float deg)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_ || axis < 0 || axis > 2)
    return;

  const QVector3D oldRot = readTargetRot(projectService_, idx, volIdx, instIdx);
  const float curAbs = (axis == 0) ? absoluteRotX()
                                   : (axis == 1 ? absoluteRotY() : absoluteRotZ());
  const float diff = deg - curAbs;
  if (qFuzzyIsNull(diff))
    return;

  const float dX = (axis == 0) ? diff : 0.0f;
  const float dY = (axis == 1) ? diff : 0.0f;
  const float dZ = (axis == 2) ? diff : 0.0f;
  const QVector3D newRot = projectService_->composeAxisRotation(
      idx, volIdx, dX, dY, dZ, m_coordinatesType, instIdx);
  writeTargetRot(projectService_, idx, volIdx, instIdx, newRot);
  invalidateSliceResultsForCurrentPlate();
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx, instIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx, instIdx);
    pushDiscreteTransformCommand(
        m_undoManager,
        createTargetTransformCommand(idx, volIdx, instIdx, pos, oldRot, scl, pos, newRot, scl, projectService_),
        tr("Set absolute orientation"));
  }
  emitTransformEdited();
}

void EditorViewModel::setTargetSize(int axis, float sizeMm)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_ || axis < 0 || axis > 2 || sizeMm <= 0.01f)
    return;

  const QVector3D curDims = activeTransformDimensions();
  const float curAxisMm = (axis == 0) ? curDims.x() : (axis == 1 ? curDims.y() : curDims.z());
  if (curAxisMm <= 0.001f)
    return;

  const float ratio = sizeMm / curAxisMm;
  if (qFuzzyCompare(ratio, 1.0f))
    return;

  const QVector3D oldScale = readTargetScale(projectService_, idx, volIdx, instIdx);
  QVector3D newScale = oldScale;
  if (m_uniformScale)
    newScale *= ratio;
  else if (axis == 0)
    newScale.setX(newScale.x() * ratio);
  else if (axis == 1)
    newScale.setY(newScale.y() * ratio);
  else
    newScale.setZ(newScale.z() * ratio);

  writeTargetScale(projectService_, idx, volIdx, instIdx, newScale);
  invalidateSliceResultsForCurrentPlate();
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx, instIdx);
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx, instIdx);
    pushDiscreteTransformCommand(
        m_undoManager,
        createTargetTransformCommand(idx, volIdx, instIdx, pos, rot, oldScale, pos, rot, newScale, projectService_),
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

