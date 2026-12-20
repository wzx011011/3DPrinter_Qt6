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
#include "core/model/PartPlateGridLayout.h"
#include "core/services/CadParametricService.h"
#include "core/viewmodels/editor/CadTimelinePreview.h"

#include <QSignalBlocker>

#include <limits>
#include <optional>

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
  if (m_cadTimeline) {
    m_cadTimeline->clear();
    delete m_cadTimeline;
    m_cadTimeline = nullptr;
  }
  for (const QMetaObject::Connection &conn : std::as_const(m_cadConnections))
    disconnect(conn);
  m_cadConnections.clear();
  m_cadParametricService = cad;

  // ICadStagingHost registration (staged async CAD builds, 方案 1): register
  // symmetrically so the service's raw host pointer never dangles.
  if (m_cadStagingService && m_cadStagingService != cad)
    m_cadStagingService->setStagingHost(nullptr);
  m_cadStagingService = cad;
  if (cad)
    cad->setStagingHost(this);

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
        if (res.canCommit && !res.canCommit())
          return;
        if (const auto rec = cad->recordByCadId(cadId))
          if (const int idx = cad->resolveObjectIndex(*rec); idx >= 0)
            applyCadParametricMeshUpdate(idx, res.stlPath, cadId, cad, res);
      }));

  m_cadConnections.append(connect(cad, &QObject::destroyed, this, [this] {
    m_cadParametricService = nullptr;
    m_cadStagingService = nullptr;
  }));
  m_cadTimeline = new OWzx::CadTimelinePreview(*this, *cad);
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

int EditorViewModel::placeCadModelOnPlate(const QString &stlPath,
                                          const QString &displayName,
                                          int plateIndex, bool onNewPlate)
{
  if (!projectService_ || stlPath.isEmpty())
    return -1;

  if (!onNewPlate && plateIndex >= 0 && plateIndex < plateCount())
  {
    const int idx = importCadParametricModel(stlPath, displayName, plateIndex);
    if (idx < 0)
      return -1;
    if (shiftObjectToFreeSpot(idx, plateIndex))
      return idx;
    // Bed has no room for a non-overlapping spot: roll the placement back
    // (the import pushed its own undo command; removing the fresh object is
    // the matching counter-move) and fall through to a fresh last plate.
    const int countBefore = projectService_->modelCount();
    selectSourceObject(idx);
    deleteSelectedObjects();
    if (projectService_->modelCount() != countBefore - 1)
      return -1;  // rollback failed: refuse to leave an overlap behind
  }

  if (!addPlate())
    return -1;
  // addFilesToPlate centers the import batch on the target plate
  // (ProjectIOService platePlacementCenter), so the fresh last plate gets a
  // centered import; the free-spot shift only guards an odd authored offset.
  const int newIdx = importCadParametricModel(stlPath, displayName,
                                              plateCount() - 1);
  if (newIdx >= 0)
    shiftObjectToFreeSpot(newIdx, plateCount() - 1);
  return newIdx;
}

bool EditorViewModel::shiftObjectToFreeSpot(int objectIndex, int plateIndex)
{
  if (!projectService_ || objectIndex < 0 ||
      objectIndex >= projectService_->modelCount() || plateIndex < 0 ||
      plateIndex >= plateCount())
    return false;

  const float bedW = bedWidth();
  const float bedD = bedDepth();
  if (bedW <= 0.f || bedD <= 0.f)
    return false;

  // Every plate sits at its own grid slot in the shared GL world; make bed
  // rectangles plate-relative (EditorPlateCoordinator convention), with the
  // slic3r depth axis mapping to -GL z.
  double plateOffX = 0.0, plateOffY = 0.0;
  const int plateTotal = qMax(1, plateCount());
  OWzx::PartPlateGridLayout::gridOffset(plateIndex, plateTotal, double(bedW),
                                        double(bedD), &plateOffX, &plateOffY);
  auto bedRectOf = [this, plateOffX, plateOffY](int idx) -> std::optional<QRectF> {
    const QVariantMap box = projectService_->instanceWorldBoundingBox(idx, 0, -1);
    if (box.isEmpty())
      return std::nullopt;
    QRectF r;
    r.setLeft(box.value(QStringLiteral("minX")).toDouble() - plateOffX);
    r.setRight(box.value(QStringLiteral("maxX")).toDouble() - plateOffX);
    r.setTop(-box.value(QStringLiteral("maxZ")).toDouble() - plateOffY);
    r.setBottom(-box.value(QStringLiteral("minZ")).toDouble() - plateOffY);
    return r.normalized();
  };

  const std::optional<QRectF> selfOpt = bedRectOf(objectIndex);
  if (!selfOpt)
    return false;
  const QRectF self = *selfOpt;

  QList<QRectF> others;
  others.reserve(projectService_->plateObjectCount(plateIndex));
  const QList<int> plateIndices = projectService_->plateObjectIndices(plateIndex);
  for (const int idx : plateIndices)
  {
    if (idx == objectIndex)
      continue;
    if (const std::optional<QRectF> r = bedRectOf(idx))
      others.append(*r);
  }

  constexpr qreal kMargin = 2.0;  // mm kept between objects
  // Bed rectangle in plate-relative coords = [origin, origin + size] (the
  // same rectangle scanObjectsAgainstBed tests against; the origin is
  // non-zero for shifted/circular bed shapes).
  const double originX = double(bedOriginX());
  const double originY = double(bedOriginY());
  const QRectF bed(originX, originY, double(bedW), double(bedD));
  auto overlaps = [&others](const QRectF &cand)
  {
    for (const QRectF &o : others)
      if (cand.intersects(o.adjusted(-kMargin, -kMargin, kMargin, kMargin)))
        return true;
    return false;
  };

  if (bed.contains(self) && !overlaps(self))
    return true;  // already free where it landed

  // Deterministic nearest-free-spot scan: grid of candidate centers across
  // the bed, preferring the spot closest to the object's landing position
  // (ties broken by scan order, row-major from the bed origin).
  const QPointF startCenter = self.center();
  const qreal w = self.width();
  const qreal h = self.height();
  const qreal step = qBound<qreal>(1.0, qMin(w, h) / 2.0, 10.0);
  bool found = false;
  QPointF best;
  qreal bestDist = std::numeric_limits<qreal>::max();
  for (qreal cy = bed.top() + h / 2.0; cy <= bed.bottom() - h / 2.0 + 1e-9;
       cy += step)
  {
    for (qreal cx = bed.left() + w / 2.0; cx <= bed.right() - w / 2.0 + 1e-9;
         cx += step)
    {
      const QRectF cand(cx - w / 2.0, cy - h / 2.0, w, h);
      if (!bed.contains(cand) || overlaps(cand))
        continue;
      const QPointF center = cand.center();
      const qreal dx = center.x() - startCenter.x();
      const qreal dy = center.y() - startCenter.y();
      const qreal dist = dx * dx + dy * dy;
      if (dist < bestDist - 1e-9)
      {
        bestDist = dist;
        best = center;
        found = true;
      }
    }
  }
  if (!found)
    return false;

  // Apply the bed-space delta in GL coords (slic3r depth y = -GL z; the same
  // convention shiftObjectsForPlateReflow uses for its row deltas).
  const QPointF delta = best - startCenter;
  const QVector3D pos = projectService_->objectPosition(objectIndex);
  if (!projectService_->setObjectPosition(objectIndex, pos.x() + float(delta.x()),
                                          pos.y(), pos.z() - float(delta.y())))
    return false;
  projectService_->dropObjectToBed(objectIndex);
  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  return true;
}

bool EditorViewModel::applyCadParametricMeshUpdate(
    int objectIndex, const QString &stlPath, const QString &cadId,
    OWzx::CadParametricService *cadService,
    const OWzx::CadBuildResult &buildResult)
{
  if (!projectService_ || !cadService || cadService->projectService() != projectService_
      || objectIndex < 0 || objectIndex >= projectService_->modelCount()
      || stlPath != buildResult.stlPath || (!buildResult.cadId.isEmpty() && buildResult.cadId != cadId))
    return false;

  const QPointer<EditorViewModel> self(this);
  const QPointer<OWzx::CadParametricService> service(cadService);
  const auto epoch = service->projectEpoch();
  cadService->ensureFinalGeometryActive();
  if (!self || !service || service->projectEpoch() != epoch
      || (buildResult.canCommit && !buildResult.canCommit()))
    return false;

  const auto before = service->recordByCadId(cadId);
  if (!before || !before->stableId || projectService_->undoObjectId(objectIndex) != before->stableId
      || projectService_->objectVolumeType(objectIndex, 0) != int(ProjectVolumeType::ModelPart))
  {
    statusText_ = tr("参数化模型已失效：原对象已删除或被同名对象替换");
    emit stateChanged();
    return false;
  }

  auto prepared = buildResult;
  if (!prepared.prepareEdit())
    return false;
  CadParametricUpdateCommand::State original(*projectService_, objectIndex, *before);
  if (!original.mesh)
    return false;
  {
    // Publish a single consistent document. A synchronous projectChanged
    // observer must never save the new mesh with the old parameters.
    const QSignalBlocker block(projectService_);
    if (!projectService_->restoreVolumeMeshHandleExact(objectIndex, 0, prepared.editMesh, original.state))
      return false;
    if (!projectService_->dropObjectToBed(objectIndex)) {
      projectService_->restoreVolumeMeshHandleExact(objectIndex, 0, original.mesh, original.state);
      return false;
    }
  }
  if (!service->updateRecordFromBuild(cadId, prepared, before->stableId, objectIndex)) {
    const QSignalBlocker block(projectService_);
    projectService_->restoreVolumeMeshHandleExact(objectIndex, 0, original.mesh, original.state);
    return false;
  }
  if (!self || !service || service->projectEpoch() != epoch
      || projectService_->volumeMeshTriangleMesh(objectIndex, 0) != prepared.editMesh)
    return false;
  const auto after = service->recordByCadId(cadId);
  if (!after || after->stableId != before->stableId)
    return false;
  if (m_undoManager)
    m_undoManager->push(new CadParametricUpdateCommand(
        std::move(original), CadParametricUpdateCommand::State(*projectService_, objectIndex, *after),
        this, service));
  emit projectService_->projectChanged();
  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForPlates(projectService_->platesForObjectInstances(objectIndex));
  statusText_ = tr("已更新参数化模型：%1").arg(before->name);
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
