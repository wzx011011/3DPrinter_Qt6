// EditorAssembleActions.cpp — the assemble-canvas actions of EditorViewModel
// (5.2 batch 3), split into their own file.
//
// The hidden-volume set here is PURE RENDER STATE, matching upstream
// GLCanvas3D::set_selected_visible (GLCanvas3D.cpp:3107-3117): upstream only
// flips GLVolume::visible / render_color (MODEL_HIDDEN_COL, 3DScene.cpp:199)
// and never touches the Model, printable, or the undo stack contents the
// Model sees. Coordinator decision D2 keeps the Qt port at the same
// strictness: no ProjectService mutation, no printable write, no undo
// command. The set clears on scene topology rebuilds, matching upstream
// where a scene reload rebuilds GLVolumes visible again (the snapshot taken
// by Plater::set_selected_visible does not restore hiddenness).

#include "core/viewmodels/editor/EditorViewModelInternal.h"
#include "core/services/CadParametricService.h"

// Resolves the target volumes of the assemble visibility action: the volume
// selection when present, else every volume of each selected source object --
// the same target set upstream iterates via selection.get_volume_idxs()
// (GUI_Factories.cpp:573-576).
QList<QPair<int, int>> EditorViewModel::assembleSelectionTargetVolumes() const
{
  QList<QPair<int, int>> targets;
  if (!projectService_)
    return targets;
  if (hasSelectedVolume() && m_selectedVolumeObjectSourceIndex >= 0)
  {
    for (int volumeIndex : m_selectedVolumeIndices)
      targets.append({m_selectedVolumeObjectSourceIndex, volumeIndex});
    return targets;
  }
  QList<int> selected = m_selectedSourceIndices.values();
  std::sort(selected.begin(), selected.end());
  for (int sourceIndex : selected)
  {
    const int volumeCount = projectService_->objectVolumeCount(sourceIndex);
    for (int volumeIndex = 0; volumeIndex < volumeCount; ++volumeIndex)
      targets.append({sourceIndex, volumeIndex});
  }
  return targets;
}

QVariantList EditorViewModel::assembleHiddenVolumeKeys() const
{
  QVariantList keys;
  keys.reserve(int(m_assembleHiddenVolumes.size()));
  for (const auto &key : m_assembleHiddenVolumes)
  {
    QVariantList pair;
    pair.append(key.first);
    pair.append(key.second);
    keys.append(QVariant(pair));
  }
  return keys;
}

// Upstream append_menu_item_set_visible's has_one_shown: true when ANY target
// volume is currently visible (not hidden). The menu shows "Hide" then.
bool EditorViewModel::assembleSelectionHasShown() const
{
  const QList<QPair<int, int>> targets = assembleSelectionTargetVolumes();
  if (targets.isEmpty())
    return true; // nothing targeted: the label defaults to the shown state
  for (const auto &key : targets)
  {
    if (!m_assembleHiddenVolumes.contains(key))
      return true;
  }
  return false; // every target volume is hidden
}

// The inverse probe: true when ANY target volume is hidden ("Show" label).
bool EditorViewModel::assembleSelectionHasHidden() const
{
  const QList<QPair<int, int>> targets = assembleSelectionTargetVolumes();
  for (const auto &key : targets)
  {
    if (m_assembleHiddenVolumes.contains(key))
      return true;
  }
  return false;
}

// Upstream Plater::set_selected_visible -> GLCanvas3D::set_selected_visible
// with the D2 simplifications: no snapshot, no Model/printable writes, no
// undo command -- only the render-state hidden set moves.
void EditorViewModel::setSelectedAssembleVisible(bool visible)
{
  const QList<QPair<int, int>> targets = assembleSelectionTargetVolumes();
  bool changed = false;
  for (const auto &key : targets)
  {
    if (visible)
      changed |= m_assembleHiddenVolumes.remove(key) > 0;
    else if (!m_assembleHiddenVolumes.contains(key))
    {
      m_assembleHiddenVolumes.insert(key);
      changed = true;
    }
  }
  if (changed)
    emit assembleVisibilityChanged();
}

void EditorViewModel::bindCadParametricService(OWzx::CadParametricService *cad)
{
  for (const QMetaObject::Connection &conn : std::as_const(m_cadConnections))
    disconnect(conn);
  m_cadConnections.clear();
  m_cadParametricService = cad;

  if (sliceService_)
  {
    QPointer<OWzx::CadParametricService> cadGuard(cad);
    sliceService_->setPreSliceHook([cadGuard]() {
      if (cadGuard)
        cadGuard->ensureFinalGeometryActive();
    });
  }

  if (!cad)
    return;

  m_cadConnections.append(connect(
      cad, &OWzx::CadParametricService::asyncBuildCompleted, this,
      [this, cad](const QString &cadId, const OWzx::CadBuildResult &res) {
        if (const auto rec = cad->recordByCadId(cadId))
          if (const int idx = cad->resolveObjectIndex(*rec); idx >= 0)
            applyCadParametricMeshUpdate(idx, res.stlPath, cadId, cad, res);
      }));

  m_cadConnections.append(connect(
      cad, &OWzx::CadParametricService::timelineStepMeshRequested, this,
      [this](int objectIndex, const QString &stlPath) {
        applyCadTimelinePreviewMesh(objectIndex, stlPath);
      }));
}

bool EditorViewModel::applyCadTimelinePreviewMesh(int objectIndex,
                                                  const QString &stlPath)
{
  if (!projectService_ || objectIndex < 0
      || objectIndex >= projectService_->modelCount() || stlPath.isEmpty())
    return false;

  if (!projectService_->replaceVolume(objectIndex, 0, stlPath))
    return false;
  projectService_->dropObjectToBed(objectIndex);

  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  return true;
}

int EditorViewModel::importCadParametricModel(const QString &stlPath,
                                              const QString &displayName,
                                              int plateIndex)
{
  if (!projectService_ || stlPath.isEmpty())
    return -1;
  const int plate = plateIndex >= 0 ? plateIndex : currentPlateIndex();
  if (plate < 0 || plate >= plateCount() || !projectService_->setCurrentPlateIndex(plate))
    return -1;

  auto *cmd = m_undoManager
      ? new SceneSnapshotCommand(tr("CAD Build Parametric"), projectService_)
      : nullptr;
  const OWzx::EditorInternal::SyncBusyScope busy(this, &EditorViewModel::m_importing);
  const int countBefore = projectService_->modelCount();
  if (!projectService_->addFilesToPlate(plate, {stlPath})
      || projectService_->modelCount() <= countBefore)
  {
    delete cmd;
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return -1;
  }

  const int newIdx = projectService_->modelCount() - 1;
  const QString trimmedName = displayName.trimmed();
  if (!trimmedName.isEmpty())
    projectService_->renameObject(newIdx, trimmedName);
  projectService_->dropObjectToBed(newIdx);

  if (cmd)
  {
    cmd->setAfterState();
    m_undoManager->push(cmd);
  }

  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForPlate(plate);
  selectSourceObject(newIdx);
  statusText_ = tr("已生成参数化模型：%1")
                    .arg(trimmedName.isEmpty()
                             ? projectService_->objectNames().value(newIdx)
                             : trimmedName);
  emit stateChanged();
  return newIdx;
}

bool EditorViewModel::applyCadParametricMeshUpdate(
    int objectIndex, const QString &stlPath, const QString &cadId,
    OWzx::CadParametricService *cadService,
    const OWzx::CadBuildResult &buildResult)
{
  if (!projectService_ || !cadService || objectIndex < 0
      || objectIndex >= projectService_->modelCount())
    return false;

  cadService->ensureFinalGeometryActive();

  const auto beforeRecordOpt = cadService->recordByCadId(cadId);
  if (!beforeRecordOpt.has_value())
    return false;
  const OWzx::CadParametricRecord beforeRecord = *beforeRecordOpt;
  const QByteArray beforeMesh = projectService_->captureObjectMeshSnapshot(objectIndex);
  const quint64 stableId = projectService_->objectStableId(objectIndex);

  if (!projectService_->replaceVolume(objectIndex, 0, stlPath))
  {
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  projectService_->dropObjectToBed(objectIndex);

  if (!cadService->updateRecordFromBuild(cadId, buildResult, stableId, objectIndex))
    return false;

  const auto afterRecordOpt = cadService->recordByCadId(cadId);
  const QByteArray afterMesh = projectService_->captureObjectMeshSnapshot(objectIndex);
  if (m_undoManager && !beforeMesh.isEmpty() && !afterMesh.isEmpty()
      && afterRecordOpt.has_value())
  {
    m_undoManager->push(new CadParametricUpdateCommand(
        objectIndex, stableId, cadId, beforeMesh, afterMesh,
        beforeRecord, *afterRecordOpt, projectService_, this, cadService));
  }

  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  statusText_ = tr("已更新参数化模型：%1").arg(beforeRecord.name);
  emit stateChanged();
  return true;
}

// Scene-revision hook: a topology rebuild invalidates the render-only set the
// same way upstream's scene reload rebuilds GLVolumes visible again.
void EditorViewModel::clearAssembleHiddenVolumes()
{
  if (m_assembleHiddenVolumes.isEmpty())
    return;
  m_assembleHiddenVolumes.clear();
  emit assembleVisibilityChanged();
}
