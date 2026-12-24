#include "core/viewmodels/editor/EditorViewModelInternal.h"
#include "core/viewmodels/editor/EditorTransformTargets.h"  // shared target-resolution helpers (volume/instance/object scope)
#include "core/services/project/CutContourSelection.h" // 5.2 B6: contour gates

#include <libslic3r/CutUtils.hpp>  // 5.2 B3: Cut::Groove + calculate_groove_width for the spacing readout

#include <algorithm>
#include <optional>
#include <utility>

using namespace OWzx::EditorInternal;


float EditorViewModel::objectPosX() const
{
  if (!projectService_) return 0;
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  return readTargetPos(projectService_, idx, volIdx,
                       activeTransformTargetInstance(this, idx, volIdx)).x();
}
float EditorViewModel::objectPosY() const
{
  if (!projectService_) return 0;
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  return -readTargetPos(projectService_, idx, volIdx,
                        activeTransformTargetInstance(this, idx, volIdx)).z();
}
float EditorViewModel::objectPosZ() const
{
  if (!projectService_) return 0;
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  return readTargetPos(projectService_, idx, volIdx,
                       activeTransformTargetInstance(this, idx, volIdx)).y();
}
float EditorViewModel::objectRotX() const
{
  if (!projectService_) return 0;
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  return readTargetRot(projectService_, idx, volIdx,
                       activeTransformTargetInstance(this, idx, volIdx)).x();
}
float EditorViewModel::objectRotY() const
{
  if (!projectService_) return 0;
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  return readTargetRot(projectService_, idx, volIdx,
                       activeTransformTargetInstance(this, idx, volIdx)).y();
}
float EditorViewModel::objectRotZ() const
{
  if (!projectService_) return 0;
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  return readTargetRot(projectService_, idx, volIdx,
                       activeTransformTargetInstance(this, idx, volIdx)).z();
}
float EditorViewModel::objectScaleX() const
{
  if (!projectService_) return 1;
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  return readTargetScale(projectService_, idx, volIdx,
                         activeTransformTargetInstance(this, idx, volIdx)).x();
}
float EditorViewModel::objectScaleY() const
{
  if (!projectService_) return 1;
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  return readTargetScale(projectService_, idx, volIdx,
                         activeTransformTargetInstance(this, idx, volIdx)).y();
}
float EditorViewModel::objectScaleZ() const
{
  if (!projectService_) return 1;
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  return readTargetScale(projectService_, idx, volIdx,
                         activeTransformTargetInstance(this, idx, volIdx)).z();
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
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldPos = readTargetPos(projectService_, idx, volIdx, instIdx);
  if (qFuzzyCompare(oldPos.x(), v))
    return;
  const QVector3D newPos(v, oldPos.y(), oldPos.z());
  writeTargetPos(projectService_, idx, volIdx, instIdx, newPos);
  if (volIdx < 0)
    syncPlateMembershipAfterMove(idx);
  if (m_undoManager)
  {
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx, instIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx, instIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, instIdx, oldPos, rot, scl,
                                                     newPos, rot, scl, projectService_));
  }
}
void EditorViewModel::setObjectPosY(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldPos = readTargetPos(projectService_, idx, volIdx, instIdx);
  // AXES-ROT: sidebar Y is slic3r depth = -GL.z.
  const float glZ = -v;
  if (qFuzzyCompare(oldPos.z(), glZ))
    return;
  const QVector3D newPos(oldPos.x(), oldPos.y(), glZ);
  writeTargetPos(projectService_, idx, volIdx, instIdx, newPos);
  if (volIdx < 0)
    syncPlateMembershipAfterMove(idx);
  if (m_undoManager)
  {
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx, instIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx, instIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, instIdx, oldPos, rot, scl,
                                                     newPos, rot, scl, projectService_));
  }
}
void EditorViewModel::setObjectPosZ(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldPos = readTargetPos(projectService_, idx, volIdx, instIdx);
  // AXES-ROT: sidebar Z is slic3r height = GL.y.
  if (qFuzzyCompare(oldPos.y(), v))
    return;
  const QVector3D newPos(oldPos.x(), v, oldPos.z());
  writeTargetPos(projectService_, idx, volIdx, instIdx, newPos);
  if (m_undoManager)
  {
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx, instIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx, instIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, instIdx, oldPos, rot, scl,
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

  if (m_activeCanvasType == 2 || !m_selectedInstanceKeysSet.isEmpty()) {
    applyGizmoMoveDelta(float(dxMm), 0.f, -float(dyMm));
    return;
  }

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

namespace {
QList<int> platesForMoveTarget(const ProjectService *svc, int sourceIndex)
{
  if (!svc || sourceIndex < 0)
    return {};
  QList<int> plates = svc->platesForObjectInstances(sourceIndex);
  if (plates.isEmpty())
  {
    const int singlePlate = svc->plateIndexForObject(sourceIndex);
    if (singlePlate >= 0)
      plates.append(singlePlate);
  }
  return plates;
}

void insertPlates(QSet<int> &dst, const QList<int> &plates)
{
  for (int plate : plates)
  {
    if (plate >= 0)
      dst.insert(plate);
  }
}

bool sameMoveTargetKey(const QPair<int, int> &a, const QPair<int, int> &b)
{
  return a.first == b.first && a.second == b.second;
}

}  // namespace

std::optional<OWzx::AssemblyTransform> EditorViewModel::selectedAssemblyTransform() const
{
  if (!projectService_ || m_activeCanvasType != 2 || hasSelectedVolume() || m_selectedSourceIndices.size() != 1)
    return std::nullopt;
  const int index = primarySelectedSourceIndex(this);
  if (m_selectedInstanceKeysSet.isEmpty() && projectService_->objectInstanceCount(index) == 1)
    return projectService_->assemblyTransform(index, 0);
  if (m_selectedInstanceKeysSet.size() != 1)
    return std::nullopt;
  return projectService_->assemblyTransform(index, selectedInstanceIndex());
}

void EditorViewModel::beginAssemblyDrag(AssemblyTool tool)
{
  if (m_assemblyDrag)
    return;
  const auto start = selectedAssemblyTransform();
  if (start)
    m_assemblyDrag = AssemblyDrag{tool, *start, *start,
        Slic3r::Vec3d::Constant(tool == AssemblyTool::Scale ? 1.0 : 0.0)};
}

void EditorViewModel::applyAssemblyDelta(AssemblyTool tool, const Slic3r::Vec3d &delta)
{
  if (!delta.allFinite() || m_gizmoMoveDragActive || m_gizmoRotateDragActive || m_gizmoScaleDragActive)
    return;
  const auto current = selectedAssemblyTransform();
  if (!current || (m_assemblyDrag && (m_assemblyDrag->tool != tool || !(m_assemblyDrag->preview == *current))))
    return;

  // As in Selection::setup_cache, compose each preview from the original
  // matrix. The relative input alone determines whether we returned home.
  const auto &start = m_assemblyDrag ? m_assemblyDrag->start : *current;
  Slic3r::Vec3d total = delta;
  if (m_assemblyDrag) {
    if (tool == AssemblyTool::Scale)
      total = total.cwiseProduct(m_assemblyDrag->cumulative);
    else
      total += m_assemblyDrag->cumulative;
  }
  if (!total.allFinite())
    return;

  auto next = start;
  switch (tool) {
  case AssemblyTool::Move:
    if (total.squaredNorm() > 1.e-12)
      next.matrix.translation() += total;
    break;
  case AssemblyTool::Rotate:
    for (int i = 0; i < 3; ++i)
      total[i] = std::remainder(total[i], 2.0 * M_PI);
    if (total.squaredNorm() > 1.e-12)
      next.matrix.linear() = Slic3r::Geometry::rotation_transform(total).linear() * start.matrix.linear();
    break;
  case AssemblyTool::Scale:
    if (total.minCoeff() <= 0.0)
      return;
    if ((total.array() - 1.0).abs().maxCoeff() > 1.e-6)
      next.matrix.scale(total);
    break;
  }
  if (next.matrix.matrix() != start.matrix.matrix())
    next.initialized = true;
  if (next == *current)
    return;

  {
    const QSignalBlocker block(projectService_);
    if (!projectService_->setAssemblyTransform(next))
      return;
  }
  if (m_assemblyDrag) {
    m_assemblyDrag->cumulative = total;
    m_assemblyDrag->preview = next;
    emit transformChanged();
  } else {
    commitAssemblyEdit(*current, next);
  }
}

void EditorViewModel::endAssemblyDrag(AssemblyTool tool)
{
  if (!m_assemblyDrag || m_assemblyDrag->tool != tool)
    return;
  const auto drag = std::exchange(m_assemblyDrag, std::nullopt);
  const auto &start = drag->start;
  if (!projectService_ || !(projectService_->assemblyTransform(start.objectIndex, start.instanceIndex) == drag->preview))
    return;
  if (start == drag->preview) {
    emitTransformEdited();
    return;
  }
  const QString label = tool == AssemblyTool::Move ? tr("Move object (assembly)")
                      : tool == AssemblyTool::Rotate ? tr("Rotate object (assembly)") : tr("Scale object (assembly)");
  commitAssemblyEdit(start, drag->preview, label);
}

void EditorViewModel::finishActiveAssemblyDrag()
{
  if (m_assemblyDrag)
    endAssemblyDrag(m_assemblyDrag->tool);
}

void EditorViewModel::cancelAssemblyDrag(bool restore)
{
  if (!m_assemblyDrag)
    return;
  const auto drag = std::exchange(m_assemblyDrag, std::nullopt);
  if (restore && projectService_ && !(drag->start == drag->preview)) {
    const QSignalBlocker block(projectService_);
    projectService_->setAssemblyTransform(drag->start);
  }
}

void EditorViewModel::commitAssemblyEdit(const OWzx::AssemblyTransform &before,
                                         const OWzx::AssemblyTransform &after, const QString &dragLabel)
{
  // Any synchronous projectChanged observer can now save, change selection
  // or undo the edit. The history entry and the live instance must agree.
  QPointer<ProjectService> project(projectService_);
  if (m_undoManager)
    m_undoManager->push(new AssembleTransformCommand(project, before, after, dragLabel));
  if (project)
    emit project->projectChanged();
}

QList<EditorViewModel::GizmoMoveDragTarget> EditorViewModel::resolveGizmoMoveTargets() const
{
  if (!projectService_)
    return {};

  // Single-volume selection transforms that volume inside its host object.
  if (hasSingleVolumeSelection())
  {
    const int idx = primarySelectedSourceIndex(this);
    const int volIdx = activeTransformTargetVolume(this);
    if (idx < 0 || idx >= m_objects.size() || volIdx < 0
        || volIdx >= projectService_->objectVolumeCount(idx))
      return {};
    return {GizmoMoveDragTarget{idx, volIdx, -1, projectService_->undoObjectId(idx),
                                readTargetPos(projectService_, idx, volIdx, -1),
                                platesForMoveTarget(projectService_, idx)}};
  }

  // Do not move whole objects while multiple volumes are selected.
  if (hasSelectedVolume() || m_selectedSourceIndices.isEmpty())
    return {};

  // Explicit per-instance selection (supports both single-object multi-instance
  // such as {"0:0","0:1"} and cross-object instance pairs such as {"0:1","1:0"}).
  // Use instance targets only when the key set cleanly covers every selected
  // source object; never widen a stale row selection to whole objects.
  if (!m_selectedInstanceKeysSet.isEmpty())
  {
    QList<QPair<int, int>> instancePairs;
    QSet<int> coveredObjects;
    for (const QString &key : std::as_const(m_selectedInstanceKeysSet))
    {
      const QStringList parts = key.split(QLatin1Char(':'));
      if (parts.size() != 2)
        return {};
      bool okObj = false;
      bool okInst = false;
      const int obj = parts.at(0).toInt(&okObj);
      const int inst = parts.at(1).toInt(&okInst);
      if (!okObj || !okInst || obj < 0 || obj >= m_objects.size()
          || !m_selectedSourceIndices.contains(obj)
          || inst < 0 || inst >= projectService_->objectInstanceCount(obj))
        return {};
      instancePairs.append({obj, inst});
      coveredObjects.insert(obj);
    }
    if (coveredObjects == m_selectedSourceIndices && !instancePairs.isEmpty())
    {
      std::sort(instancePairs.begin(), instancePairs.end());
      instancePairs.erase(std::unique(instancePairs.begin(), instancePairs.end(), sameMoveTargetKey),
                          instancePairs.end());
      QList<GizmoMoveDragTarget> out;
      out.reserve(instancePairs.size());
      for (const auto &pair : std::as_const(instancePairs))
      {
        out.append(GizmoMoveDragTarget{
            pair.first, -1, pair.second, projectService_->undoObjectId(pair.first),
            readTargetPos(projectService_, pair.first, -1, pair.second),
            platesForMoveTarget(projectService_, pair.first),
            QStringLiteral("%1:%2").arg(pair.first).arg(pair.second)});
      }
      return out;
    }
    return {};
  }

  if (m_selectedSourceIndices.size() == 1)
  {
    const int idx = primarySelectedSourceIndex(this);
    if (idx < 0 || idx >= m_objects.size())
      return {};
    const int instIdx = activeTransformTargetInstance(this, idx, -1);
    return {GizmoMoveDragTarget{idx, -1, instIdx, projectService_->undoObjectId(idx),
                                readTargetPos(projectService_, idx, -1, instIdx),
                                platesForMoveTarget(projectService_, idx),
                                {}}};
  }

  // Multi-object selection (upstream Selection::translate loops every entry).
  QList<int> indices = m_selectedSourceIndices.values();
  std::sort(indices.begin(), indices.end());
  QList<GizmoMoveDragTarget> out;
  out.reserve(indices.size());
  for (int idx : std::as_const(indices))
  {
    if (idx < 0 || idx >= m_objects.size())
      continue;
    out.append(GizmoMoveDragTarget{idx, -1, -1, projectService_->undoObjectId(idx),
                                   readTargetPos(projectService_, idx, -1, -1),
                                   platesForMoveTarget(projectService_, idx),
                                   {}});
  }
  return out;
}

bool EditorViewModel::isGizmoMoveTargetValid(const GizmoMoveDragTarget &target) const
{
  if (!projectService_ || target.sourceIndex < 0 || target.sourceIndex >= m_objects.size())
    return false;
  if (target.objectId != 0 && projectService_->undoObjectId(target.sourceIndex) != target.objectId)
    return false;
  if (target.volumeIndex >= 0 && target.volumeIndex >= projectService_->objectVolumeCount(target.sourceIndex))
    return false;
  return target.instanceIndex < 0
      || target.instanceIndex < projectService_->objectInstanceCount(target.sourceIndex);
}

bool EditorViewModel::matchesActiveGizmoMoveSelection(
    const QList<GizmoMoveDragTarget> &dragTargets) const
{
  // Allocation-free per-frame check against the snapshot captured at drag begin.
  if (dragTargets.isEmpty() || m_activeCanvasType != m_gizmoMoveDragCanvasType)
    return false;

  const auto &first = dragTargets.front();
  if (dragTargets.size() == 1 && first.volumeIndex >= 0)
  {
    return hasSingleVolumeSelection() && m_selectedSourceIndices.size() == 1
        && m_selectedSourceIndices.contains(first.sourceIndex)
        && m_selectedVolumeIndex == first.volumeIndex;
  }

  if (hasSelectedVolume())
    return false;

  if (m_gizmoMoveDragIsMultiInstance)
  {
    if (m_selectedInstanceKeysSet.size() != dragTargets.size())
      return false;
    for (const auto &target : dragTargets)
    {
      if (!m_selectedInstanceKeysSet.contains(target.instanceKey))
        return false;
    }
    return true;
  }

  if (dragTargets.size() == 1)
  {
    return m_selectedSourceIndices.size() == 1
        && m_selectedSourceIndices.contains(first.sourceIndex)
        && m_selectedInstanceKeysSet.size() == m_gizmoMoveDragInstanceKeyCount
        && activeTransformTargetInstance(this, first.sourceIndex, -1) == first.instanceIndex;
  }

  if (m_selectedSourceIndices.size() != dragTargets.size()
      || m_selectedInstanceKeysSet.size() != m_gizmoMoveDragInstanceKeyCount)
    return false;
  for (const auto &target : dragTargets)
  {
    if (!m_selectedSourceIndices.contains(target.sourceIndex))
      return false;
  }
  return true;
}

void EditorViewModel::beginGizmoMoveDrag()
{
  if (m_activeCanvasType == 2 || m_assemblyDrag) {
    beginAssemblyDrag(AssemblyTool::Move);
    return;
  }
  m_gizmoMoveDragTargets = resolveGizmoMoveTargets();
  m_gizmoMoveDragAffectedPlates.clear();
  m_gizmoMoveDragPlatesInvalidated = false;
  m_gizmoMoveDragIsMultiInstance = false;
  m_gizmoMoveDragInstanceKeyCount = 0;
  if (m_gizmoMoveDragTargets.isEmpty() || !projectService_)
  {
    m_gizmoMoveDragActive = false;
    m_gizmoMoveDragCanvasType = 0;
    m_gizmoMoveDragTargets.clear();
    return;
  }

  m_gizmoMoveDragActive = true;
  m_gizmoMoveDragCanvasType = m_activeCanvasType;
  m_gizmoMoveDragInstanceKeyCount = int(m_selectedInstanceKeysSet.size());
  m_gizmoMoveDragIsMultiInstance = (m_gizmoMoveDragTargets.size() > 1
      && m_gizmoMoveDragTargets.front().instanceIndex >= 0);

  {
    QSet<int> plates;
    for (const auto &target : std::as_const(m_gizmoMoveDragTargets))
      insertPlates(plates, target.startPlates);
    m_gizmoMoveDragAffectedPlates = plates.values();
  }
  // P15.11: drag started (RhiViewport mousePressEvent -> gizmoDragBegin) --
  // capture the hull cache + show the live clearance preview.
  beginDragSequentialClearance();
}

void EditorViewModel::applyGizmoMoveDelta(float dx, float dy, float dz)
{
  if (!projectService_)
    return;

  const QVector3D delta(dx, dy, dz);
  if (delta.lengthSquared() <= 1e-12f)
    return;

  if (m_activeCanvasType == 2 || m_assemblyDrag) {
    applyAssemblyDelta(AssemblyTool::Move, Slic3r::Vec3d(dx, -dz, dy));
    return;
  }

  QList<GizmoMoveDragTarget> discreteTargets;
  const QList<GizmoMoveDragTarget> *targetsPtr = nullptr;
  if (m_gizmoMoveDragActive)
  {
    if (!matchesActiveGizmoMoveSelection(m_gizmoMoveDragTargets))
      return;
    for (const auto &target : std::as_const(m_gizmoMoveDragTargets))
    {
      if (!isGizmoMoveTargetValid(target))
        return;
    }
    targetsPtr = &m_gizmoMoveDragTargets;
  }
  else
  {
    discreteTargets = resolveGizmoMoveTargets();
    targetsPtr = &discreteTargets;
  }

  const auto &targets = *targetsPtr;
  if (targets.isEmpty())
    return;

  struct DiscreteMoveEntry {
    GizmoMoveDragTarget target;
    QVector3D oldPos;
    QVector3D newPos;
  };
  QList<DiscreteMoveEntry> discreteMoved;
  if (!m_gizmoMoveDragActive)
    discreteMoved.reserve(targets.size());

  bool anyVolumeMoved = false;
  {
    std::optional<QSignalBlocker> suppressPerFrameRelay;
    if (m_gizmoMoveDragActive)
      suppressPerFrameRelay.emplace(projectService_);
    for (const auto &target : targets)
    {
      const int idx = target.sourceIndex;
      const int volIdx = target.volumeIndex;
      const int instIdx = target.instanceIndex;
      const QVector3D appliedDelta = (volIdx >= 0)
          ? projectService_->worldGlDeltaToVolumeGlDelta(idx, delta)
          : delta;
      const QVector3D oldPos = readTargetPos(projectService_, idx, volIdx, instIdx);
      const QVector3D newPos = oldPos + appliedDelta;
      writeTargetPos(projectService_, idx, volIdx, instIdx, newPos);
      if (volIdx >= 0)
        anyVolumeMoved = true;
      if (!m_gizmoMoveDragActive)
        discreteMoved.append(DiscreteMoveEntry{target, oldPos, newPos});
    }
  }

  if (m_gizmoMoveDragActive)
  {
    if (anyVolumeMoved)
      refreshMeshCacheAndFitHint();
    if (!m_gizmoMoveDragPlatesInvalidated && !m_gizmoMoveDragAffectedPlates.isEmpty())
    {
      invalidateSliceResultsForPlates(m_gizmoMoveDragAffectedPlates);
      m_gizmoMoveDragPlatesInvalidated = true;
    }
    // P15.11: object moved during the drag -- restart the debounced preview.
    refreshDragSequentialClearance();
    // S1: transform-channel-only during the drag frame.
    emit transformChanged();
    return;
  }

  QSet<int> affectedPlates;
  bool plateMembershipChanged = false;
  for (const auto &entry : std::as_const(discreteMoved))
  {
    insertPlates(affectedPlates, entry.target.startPlates);
    if (entry.target.volumeIndex < 0
        && projectService_->reassignPlateByPosition(entry.target.sourceIndex))
      plateMembershipChanged = true;
    insertPlates(affectedPlates, platesForMoveTarget(projectService_, entry.target.sourceIndex));
  }
  if (!affectedPlates.isEmpty())
    invalidateSliceResultsForPlates(affectedPlates.values());
  if (plateMembershipChanged)
  {
    rebuildObjectEntriesFromService();
    emit stateChanged();
  }
  // P15.11: keep the clearance hook consistent for discrete calls too.
  refreshDragSequentialClearance();

  if (m_undoManager && !discreteMoved.isEmpty())
  {
    const bool useMacro = discreteMoved.size() > 1 && !m_undoManager->isInMacro();
    if (useMacro)
      m_undoManager->beginMacro(tr("Move objects"));
    for (const auto &entry : std::as_const(discreteMoved))
    {
      const int idx = entry.target.sourceIndex;
      const int volIdx = entry.target.volumeIndex;
      const int instIdx = entry.target.instanceIndex;
      const QVector3D rot = readTargetRot(projectService_, idx, volIdx, instIdx);
      const QVector3D scl = readTargetScale(projectService_, idx, volIdx, instIdx);
      m_undoManager->push(createTargetTransformCommand(idx, volIdx, instIdx, entry.oldPos, rot, scl,
                                                       entry.newPos, rot, scl, projectService_));
    }
    if (useMacro)
      m_undoManager->endMacro();
  }

  emitTransformEdited();
}

void EditorViewModel::endGizmoMoveDrag()
{
  if (m_assemblyDrag) {
    endAssemblyDrag(AssemblyTool::Move);
    return;
  }
  // P15.11: drag ended (RhiViewport mouseReleaseEvent -> gizmoDragEnd) --
  // cancel stale computes and restore the validation payload. Runs BEFORE the
  // active-flag early return so every end path restores the overlay.
  endDragSequentialClearance();
  if (!m_gizmoMoveDragActive)
    return;

  const QList<GizmoMoveDragTarget> targets = std::move(m_gizmoMoveDragTargets);
  m_gizmoMoveDragActive = false;
  emit sliceInteractionFinished();
  m_gizmoMoveDragCanvasType = 0;
  m_gizmoMoveDragIsMultiInstance = false;
  m_gizmoMoveDragPlatesInvalidated = false;
  m_gizmoMoveDragInstanceKeyCount = 0;
  m_gizmoMoveDragAffectedPlates.clear();
  m_gizmoMoveDragTargets.clear();

  if (targets.isEmpty() || !projectService_)
    return;

  struct MovedTarget {
    GizmoMoveDragTarget target;
    QVector3D landedPos;
    QList<OWzx::ObjectDropState> hosts;
  };
  QList<MovedTarget> moved;
  moved.reserve(targets.size());
  QSet<int> affectedPlates;
  bool allInstances = true;

  for (const auto &target : std::as_const(targets))
  {
    if (!isGizmoMoveTargetValid(target))
      continue;
    const int idx = target.sourceIndex;
    const int volIdx = target.volumeIndex;
    const int instIdx = target.instanceIndex;
    const QVector3D finalPos = readTargetPos(projectService_, idx, volIdx, instIdx);
    if ((finalPos - target.startPos).lengthSquared() <= 1e-12f)
      continue;

    // PER-INSTANCE-SEL: bed-drop settle only runs for object/volume scope
    // drags. An instance-scoped drag must not disturb sibling rows.
    auto hosts = instIdx >= 0 ? QList<OWzx::ObjectDropState>{}
                              : projectService_->settleGizmoDrag(idx, volIdx >= 0, {});
    const QVector3D landedPos = readTargetPos(projectService_, idx, volIdx, instIdx);
    if ((landedPos - target.startPos).lengthSquared() <= 1e-12f && hosts.isEmpty())
      continue;

    if (instIdx < 0)
      allInstances = false;
    insertPlates(affectedPlates, target.startPlates);
    moved.append(MovedTarget{target, landedPos, std::move(hosts)});
  }

  if (moved.isEmpty())
  {
    // Close a net-zero drag without adding to the undo stack.
    emitTransformEdited();
    return;
  }

  // Reassign plate ownership BEFORE pushing undo commands so we capture both
  // pre- and post-move plates accurately for slice invalidation (locked or
  // non-printable plates refuse reassignment inside reassignPlateByPosition).
  bool plateMembershipChanged = false;
  for (const auto &entry : std::as_const(moved))
  {
    if (entry.target.volumeIndex < 0
        && projectService_->reassignPlateByPosition(entry.target.sourceIndex))
      plateMembershipChanged = true;
    insertPlates(affectedPlates, platesForMoveTarget(projectService_, entry.target.sourceIndex));
  }
  if (!affectedPlates.isEmpty())
    invalidateSliceResultsForPlates(affectedPlates.values());
  if (plateMembershipChanged)
  {
    rebuildObjectEntriesFromService();
    emit stateChanged();
  }

  if (m_undoManager)
  {
    const bool useMacro = !m_undoManager->isInMacro();
    if (useMacro)
    {
      QString label;
      if (moved.size() > 1)
        label = allInstances ? tr("Move instances") : tr("Move objects");
      else
      {
        const auto &t = moved.front().target;
        label = t.volumeIndex >= 0 ? tr("Move volume")
                                   : (t.instanceIndex >= 0 ? tr("Move instance") : tr("Move object"));
      }
      m_undoManager->beginMacro(label);
    }
    for (auto &entry : moved)
    {
      const int idx = entry.target.sourceIndex;
      const int volIdx = entry.target.volumeIndex;
      const int instIdx = entry.target.instanceIndex;
      const QVector3D rot = readTargetRot(projectService_, idx, volIdx, instIdx);
      const QVector3D scl = readTargetScale(projectService_, idx, volIdx, instIdx);
      m_undoManager->push(createTargetTransformCommand(
          idx, volIdx, instIdx, entry.target.startPos, rot, scl,
          entry.landedPos, rot, scl, projectService_, std::move(entry.hosts)));
    }
    if (useMacro)
      m_undoManager->endMacro();
  }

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
  if (m_activeCanvasType == 2 || m_assemblyDrag) {
    beginAssemblyDrag(AssemblyTool::Rotate);
    return;
  }
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
  {
    m_gizmoRotateDragActive = false;
    m_gizmoRotateDragSourceIndex = -1;
    m_gizmoRotateDragVolumeIndex = -1;
    m_gizmoRotateDragInstanceIndex = -1;
    m_gizmoRotateDragStartRot = {};
    return;
  }

  m_gizmoRotateDragActive = true;
  m_gizmoRotateDragSourceIndex = idx;
  m_gizmoRotateDragVolumeIndex = activeTransformTargetVolume(this);
  m_gizmoRotateDragInstanceIndex = activeTransformTargetInstance(this, idx, m_gizmoRotateDragVolumeIndex);
  m_gizmoRotateDragStartRot = readTargetRot(projectService_, idx, m_gizmoRotateDragVolumeIndex,
                                               m_gizmoRotateDragInstanceIndex);
  m_gizmoRotateStartBottoms = projectService_->gizmoStartBottoms(idx, m_gizmoRotateDragVolumeIndex >= 0);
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

  if (m_activeCanvasType == 2 || m_assemblyDrag) {
    // Scene rings X, up and depth map to native X, Z and negative Y.
    applyAssemblyDelta(AssemblyTool::Rotate, Slic3r::Vec3d(axis == 1 ? radians : 0.0,
                                                          axis == 3 ? -radians : 0.0,
                                                          axis == 2 ? radians : 0.0));
    return;
  }

  const int volIdx = m_gizmoRotateDragActive ? m_gizmoRotateDragVolumeIndex
                                             : activeTransformTargetVolume(this);
  // PER-INSTANCE-SEL: rotate the selected instance row (composeAxisRotation
  // builds the delta against that row's live rotation basis).
  const int instIdx = m_gizmoRotateDragActive ? m_gizmoRotateDragInstanceIndex
                                              : activeTransformTargetInstance(this, idx, volIdx);
  const QVector3D oldRot = readTargetRot(projectService_, idx, volIdx, instIdx);
  // AXES-ROT: gizmo rings 1/2/3 map to slic3r X(+), Z(+), Y(-).
  const float degrees = radians * kRadiansToDegrees;
  const float dX = (axis == 1) ? degrees : 0.0f;
  const float dY = (axis == 3) ? -degrees : 0.0f;
  const float dZ = (axis == 2) ? degrees : 0.0f;
  const QVector3D newRot = projectService_->composeAxisRotation(
      idx, volIdx, dX, dY, dZ, m_coordinatesType, instIdx);

  // S1 drag-frame merge (see applyGizmoMoveDelta).
  if (m_gizmoRotateDragActive)
  {
    const QSignalBlocker suppressPerFrameRelay(projectService_);
    writeTargetRot(projectService_, idx, volIdx, instIdx, newRot);
  }
  else
  {
    writeTargetRot(projectService_, idx, volIdx, instIdx, newRot);
  }
  if (volIdx >= 0 && m_gizmoRotateDragActive)
    refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  // P15.11: rotation changed during the drag -- restart the debounced preview.
  refreshDragSequentialClearance();

  if (!m_gizmoRotateDragActive && m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx, instIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx, instIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, instIdx, pos, oldRot, scl,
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
  if (m_assemblyDrag) {
    endAssemblyDrag(AssemblyTool::Rotate);
    return;
  }
  // P15.11: cancel stale computes + restore the validation payload first.
  endDragSequentialClearance();
  if (!m_gizmoRotateDragActive)
    return;

  const int idx = m_gizmoRotateDragSourceIndex;
  const int volIdx = m_gizmoRotateDragVolumeIndex;
  const int instIdx = m_gizmoRotateDragInstanceIndex;
  m_gizmoRotateDragActive = false;
  emit sliceInteractionFinished();
  m_gizmoRotateDragSourceIndex = -1;
  m_gizmoRotateDragVolumeIndex = -1;
  m_gizmoRotateDragInstanceIndex = -1;

  if (idx < 0 || !projectService_)
    return;

  const QVector3D finalRot = readTargetRot(projectService_, idx, volIdx, instIdx);
  if ((finalRot - m_gizmoRotateDragStartRot).lengthSquared() <= 1e-12f)
  {
    m_gizmoRotateDragStartRot = {};
    // S1: net-zero drag -- see endGizmoMoveDrag.
    emitTransformEdited();
    return;
  }

  // PER-INSTANCE-SEL: skip the whole-object bed-drop settle for instance
  // scope (see endGizmoMoveDrag).
  const QVector3D pos = readTargetPos(projectService_, idx, volIdx, instIdx);
  auto hosts = instIdx >= 0 ? QList<OWzx::ObjectDropState>{}
                            : projectService_->settleGizmoDrag(idx, volIdx >= 0, m_gizmoRotateStartBottoms);
  if (volIdx >= 0)
    invalidateSliceResultsForPlates(projectService_->platesForObjectInstances(idx));
  if (m_undoManager)
  {
    const QVector3D landedPos = readTargetPos(projectService_, idx, volIdx, instIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx, instIdx);
    auto *cmd = createTargetTransformCommand(idx, volIdx, instIdx, pos, m_gizmoRotateDragStartRot, scl,
                                             landedPos, finalRot, scl, projectService_, std::move(hosts));
    if (m_undoManager->isInMacro()) {
      m_undoManager->push(cmd);
    } else {
      m_undoManager->beginMacro(volIdx >= 0 ? tr("Rotate volume")
                                : (instIdx >= 0 ? tr("Rotate instance") : tr("Rotate object")));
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
  if (m_activeCanvasType == 2 || m_assemblyDrag) {
    beginAssemblyDrag(AssemblyTool::Scale);
    return;
  }
  const int idx = primarySelectedSourceIndex(this);
  if (idx < 0 || !projectService_)
  {
    m_gizmoScaleDragActive = false;
    m_gizmoScaleDragSourceIndex = -1;
    m_gizmoScaleDragVolumeIndex = -1;
    m_gizmoScaleDragInstanceIndex = -1;
    m_gizmoScaleDragStartScale = {};
    return;
  }

  m_gizmoScaleDragActive = true;
  m_gizmoScaleDragSourceIndex = idx;
  m_gizmoScaleDragVolumeIndex = activeTransformTargetVolume(this);
  m_gizmoScaleDragInstanceIndex = activeTransformTargetInstance(this, idx, m_gizmoScaleDragVolumeIndex);
  m_gizmoScaleDragStartScale = readTargetScale(projectService_, idx, m_gizmoScaleDragVolumeIndex,
                                               m_gizmoScaleDragInstanceIndex);
  m_gizmoScaleStartBottoms = projectService_->gizmoStartBottoms(idx, m_gizmoScaleDragVolumeIndex >= 0);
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

  if (m_activeCanvasType == 2 || m_assemblyDrag) {
    Slic3r::Vec3d scale = Slic3r::Vec3d::Ones();
    if (axis == 4)
      scale.setConstant(clampedFactor);
    else
      scale[axis == 1 ? 0 : axis == 2 ? 2 : 1] = clampedFactor;
    applyAssemblyDelta(AssemblyTool::Scale, scale);
    return;
  }

  const int volIdx = m_gizmoScaleDragActive ? m_gizmoScaleDragVolumeIndex
                                            : activeTransformTargetVolume(this);
  // PER-INSTANCE-SEL: scale the selected instance row.
  const int instIdx = m_gizmoScaleDragActive ? m_gizmoScaleDragInstanceIndex
                                             : activeTransformTargetInstance(this, idx, volIdx);
  const QVector3D oldScale = readTargetScale(projectService_, idx, volIdx, instIdx);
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
    writeTargetScale(projectService_, idx, volIdx, instIdx, newScale);
  }
  else
  {
    writeTargetScale(projectService_, idx, volIdx, instIdx, newScale);
  }
  if (volIdx >= 0 && m_gizmoScaleDragActive)
    refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  // P15.11: scale changed during the drag -- restart the debounced preview.
  refreshDragSequentialClearance();

  if (!m_gizmoScaleDragActive && m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx, instIdx);
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx, instIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, instIdx, pos, rot, oldScale,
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
  if (m_assemblyDrag) {
    endAssemblyDrag(AssemblyTool::Scale);
    return;
  }
  // P15.11: cancel stale computes + restore the validation payload first.
  endDragSequentialClearance();
  if (!m_gizmoScaleDragActive)
    return;

  const int idx = m_gizmoScaleDragSourceIndex;
  const int volIdx = m_gizmoScaleDragVolumeIndex;
  const int instIdx = m_gizmoScaleDragInstanceIndex;
  m_gizmoScaleDragActive = false;
  emit sliceInteractionFinished();
  m_gizmoScaleDragSourceIndex = -1;
  m_gizmoScaleDragVolumeIndex = -1;
  m_gizmoScaleDragInstanceIndex = -1;

  if (idx < 0 || !projectService_)
    return;

  const QVector3D finalScale = readTargetScale(projectService_, idx, volIdx, instIdx);
  if ((finalScale - m_gizmoScaleDragStartScale).lengthSquared() <= 1e-12f)
  {
    m_gizmoScaleDragStartScale = {};
    // S1: net-zero drag -- see endGizmoMoveDrag.
    emitTransformEdited();
    return;
  }

  // PER-INSTANCE-SEL: skip the whole-object bed-drop settle for instance
  // scope (see endGizmoMoveDrag).
  const QVector3D pos = readTargetPos(projectService_, idx, volIdx, instIdx);
  auto hosts = instIdx >= 0 ? QList<OWzx::ObjectDropState>{}
                            : projectService_->settleGizmoDrag(idx, volIdx >= 0, m_gizmoScaleStartBottoms);
  if (volIdx >= 0)
    invalidateSliceResultsForPlates(projectService_->platesForObjectInstances(idx));
  if (m_undoManager)
  {
    const QVector3D landedPos = readTargetPos(projectService_, idx, volIdx, instIdx);
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx, instIdx);
    auto *cmd = createTargetTransformCommand(idx, volIdx, instIdx, pos, rot, m_gizmoScaleDragStartScale,
                                             landedPos, rot, finalScale, projectService_, std::move(hosts));
    if (m_undoManager->isInMacro()) {
      m_undoManager->push(cmd);
    } else {
      m_undoManager->beginMacro(volIdx >= 0 ? tr("Scale volume")
                                : (instIdx >= 0 ? tr("Scale instance") : tr("Scale object")));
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
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldRot = readTargetRot(projectService_, idx, volIdx, instIdx);
  if (qFuzzyCompare(oldRot.x(), v))
    return;
  const QVector3D newRot(v, oldRot.y(), oldRot.z());
  writeTargetRot(projectService_, idx, volIdx, instIdx, newRot);
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx, instIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx, instIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, instIdx, pos, oldRot, scl,
                                                     pos, newRot, scl, projectService_));
  }
}
void EditorViewModel::setObjectRotY(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldRot = readTargetRot(projectService_, idx, volIdx, instIdx);
  if (qFuzzyCompare(oldRot.y(), v))
    return;
  const QVector3D newRot(oldRot.x(), v, oldRot.z());
  writeTargetRot(projectService_, idx, volIdx, instIdx, newRot);
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx, instIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx, instIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, instIdx, pos, oldRot, scl,
                                                     pos, newRot, scl, projectService_));
  }
}
void EditorViewModel::setObjectRotZ(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldRot = readTargetRot(projectService_, idx, volIdx, instIdx);
  if (qFuzzyCompare(oldRot.z(), v))
    return;
  const QVector3D newRot(oldRot.x(), oldRot.y(), v);
  writeTargetRot(projectService_, idx, volIdx, instIdx, newRot);
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx, instIdx);
    const QVector3D scl = readTargetScale(projectService_, idx, volIdx, instIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, instIdx, pos, oldRot, scl,
                                                     pos, newRot, scl, projectService_));
  }
}
void EditorViewModel::setObjectScaleX(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldScale = readTargetScale(projectService_, idx, volIdx, instIdx);
  if (qFuzzyCompare(oldScale.x(), v))
    return;
  const QVector3D newScale = m_uniformScale ? QVector3D(v, v, v) : QVector3D(v, oldScale.y(), oldScale.z());
  writeTargetScale(projectService_, idx, volIdx, instIdx, newScale);
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx, instIdx);
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx, instIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, instIdx, pos, rot, oldScale,
                                                     pos, rot, newScale, projectService_));
  }
}
void EditorViewModel::setObjectScaleY(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldScale = readTargetScale(projectService_, idx, volIdx, instIdx);
  if (qFuzzyCompare(oldScale.y(), v))
    return;
  const QVector3D newScale = m_uniformScale ? QVector3D(v, v, v) : QVector3D(oldScale.x(), v, oldScale.z());
  writeTargetScale(projectService_, idx, volIdx, instIdx, newScale);
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx, instIdx);
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx, instIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, instIdx, pos, rot, oldScale,
                                                     pos, rot, newScale, projectService_));
  }
}
void EditorViewModel::setObjectScaleZ(float v)
{
  const int idx = primarySelectedSourceIndex(this);
  const int volIdx = activeTransformTargetVolume(this);
  const int instIdx = activeTransformTargetInstance(this, idx, volIdx);
  if (idx < 0 || !projectService_)
    return;
  const QVector3D oldScale = readTargetScale(projectService_, idx, volIdx, instIdx);
  if (qFuzzyCompare(oldScale.z(), v))
    return;
  const QVector3D newScale = m_uniformScale ? QVector3D(v, v, v) : QVector3D(oldScale.x(), oldScale.y(), v);
  writeTargetScale(projectService_, idx, volIdx, instIdx, newScale);
  if (m_undoManager)
  {
    const QVector3D pos = readTargetPos(projectService_, idx, volIdx, instIdx);
    const QVector3D rot = readTargetRot(projectService_, idx, volIdx, instIdx);
    m_undoManager->push(createTargetTransformCommand(idx, volIdx, instIdx, pos, rot, oldScale,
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
  const int row = std::max(0, selectedInstanceIndex());
  const bool eligible = canActivateGizmo(4) && pickedSourceIndex >= 0
      && pickedSourceIndex == selectedSourceObjectIndex();
  const VolumeRaycastResult pick = eligible
      ? raycastObjectVolumes(projectService_, m_sceneRaycaster, pickedSourceIndex,
                             worldOrigin, worldDirection, -1, -1, nullptr, row)
      : VolumeRaycastResult{};
  if (!pick.hasHit)
  {
    if (!m_flattenHoverData.isEmpty())
    {
      m_flattenHoverData.clear();
      emit flattenHoverChanged();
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
    emit flattenHoverChanged();
  }
}

bool EditorViewModel::flattenPickFace(int pickedSourceIndex,
                                      QVector3D worldOrigin,
                                      QVector3D worldDirection)
{
  if (!canActivateGizmo(4) || pickedSourceIndex < 0 || pickedSourceIndex != selectedSourceObjectIndex())
    return false;
  const int idx = pickedSourceIndex;
  const int row = std::max(0, selectedInstanceIndex());
  const auto pick = raycastObjectVolumes(projectService_, m_sceneRaycaster, idx,
                                         worldOrigin, worldDirection, -1, -1, nullptr, row);
  if (!pick.hasHit || pick.hit.objectIndex != idx)
    return false;

  const QVector3D oldPos = readTargetPos(projectService_, idx, -1, row);
  const QVector3D oldRot = readTargetRot(projectService_, idx, -1, row);
  const QVector3D oldScale = readTargetScale(projectService_, idx, -1, row);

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
  if (newRot == oldRot || !writeTargetRot(projectService_, idx, -1, row, newRot))
    return false;
  m_flattenHoverData.clear();
  if (m_undoManager) {
    const bool macro = !m_undoManager->isInMacro();
    if (macro)
      m_undoManager->beginMacro(tr("Placed on face (Gizmo)"));
    m_undoManager->push(createTargetTransformCommand(idx, -1, row, oldPos, oldRot, oldScale,
                                                     oldPos, newRot, oldScale, projectService_));
    if (macro)
      m_undoManager->endMacro();
  }
  invalidateSliceResultsForPlates(projectService_->platesForObjectInstances(idx));
  statusText_ = tr("Placed on face (Gizmo)");
  emit flattenHoverChanged();
  emitTransformEdited();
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
