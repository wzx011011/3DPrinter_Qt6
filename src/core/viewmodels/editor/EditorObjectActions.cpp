#include "core/viewmodels/editor/EditorViewModelInternal.h"

#include "core/util/LocalPath.h"
#include "core/services/project/PrimitiveGeometry.h"

#include <algorithm>
#include <functional>
#include <QSignalBlocker>

using namespace OWzx::EditorInternal;


void EditorViewModel::mirrorSelectedObjects(int axis)
{
  if (!canTransformSelection())
    return;

  // Sync real model mirror state. P16.8: each mirrored object enters the undo
  // stack as a MirrorCommand (upstream Selection::mirror rides on a
  // Plater::take_snapshot; GUI_Factories.cpp:1109-1125 menu).
  struct MirrorPair { int index; std::array<double, 16> oldMatrix, newMatrix; };
  QList<MirrorPair> pairs;
  for (int srcIdx : m_selectedSourceIndices)
  {
    const std::array<double, 16> oldMatrix = projectService_->objectInstanceMatrix(srcIdx);
    if (!projectService_->mirrorObject(srcIdx, axis))
      continue;
    pairs.append(MirrorPair{srcIdx, oldMatrix, projectService_->objectInstanceMatrix(srcIdx)});
  }
  projectService_->syncTransformsFromModel();

  if (m_undoManager && !pairs.isEmpty())
  {
    if (pairs.size() == 1)
    {
      m_undoManager->push(new MirrorCommand(pairs[0].index, pairs[0].oldMatrix,
                                            pairs[0].newMatrix, projectService_));
    }
    else
    {
      m_undoManager->beginMacro(tr("Mirror"));
      for (const MirrorPair &pair : pairs)
        m_undoManager->push(new MirrorCommand(pair.index, pair.oldMatrix,
                                              pair.newMatrix, projectService_));
      m_undoManager->endMacro();
    }
  }

  // The active viewport handles the visual mirror through its bound state.
  invalidateSliceResultsForCurrentPlate();
  emit stateChanged();
}

void EditorViewModel::cutSelectedObjects()
{
  if (!canDuplicateSelectedObjects())
    return;

  copySelectedObjects();
  deleteSelectedObjects();
}

void EditorViewModel::autoOrientSelected()
{
  if (!canTransformSelection())
    return;

  statusText_ = tr("正在计算最优朝向...");
  emit stateChanged();

  // 对齐上游 Plater::orient() + OrientJob → Slic3r::orientation::orient(ModelObject*)
  // U9: 上游 orient 前置 take_snapshot("Orient")（Plater.cpp:13630）。摆向
  // 是纯变换（只改 rotation，对象集合与盘成员都不动），而
  // restorePlateListSnapshot 对幸存对象不回填变换——所以这里用逐对象
  // TransformCommand 宏（同 setSelectedInstanceCount 的排布随行模式），
  // 而不是付出整景深快照的捕获成本却还原不回摆向。
  struct BeforeEntry
  {
    int index;
    QVector3D position, rotation, scale;
  };
  QList<BeforeEntry> before;
  if (m_undoManager)
  {
    for (int index = 0; index < projectService_->objectNames().size(); ++index)
      before.append(BeforeEntry{index, projectService_->objectPosition(index),
                                projectService_->objectRotation(index),
                                projectService_->objectScale(index)});
  }
  auto indices = m_selectedSourceIndices.values();
  bool anyOriented = false;

  for (int idx : indices)
  {
    if (projectService_->orientObject(idx))
      anyOriented = true;
  }

  if (anyOriented)
  {
    projectService_->syncTransformsFromModel();
    if (m_undoManager)
    {
      m_undoManager->beginMacro(tr("Orient"));
      for (const BeforeEntry &entry : before)
      {
        const QVector3D newPos = projectService_->objectPosition(entry.index);
        const QVector3D newRot = projectService_->objectRotation(entry.index);
        const QVector3D newScale = projectService_->objectScale(entry.index);
        if (newPos == entry.position && newRot == entry.rotation && newScale == entry.scale)
          continue;
        auto *cmd = new TransformCommand(entry.index, entry.position,
                                         entry.rotation, entry.scale,
                                         projectService_);
        cmd->setNewTransform(newPos, newRot, newScale);
        m_undoManager->push(cmd);
      }
      m_undoManager->endMacro();
    }
  }

  statusText_ = anyOriented ? tr("自动朝向完成") : tr("自动朝向完成（无变更）");
  rebuildObjectEntriesFromService();
  // S3: orient is a pure rotation transform -- the meshBatchInstanceTransforms
  // channel carries it to the renderer; refreshMeshCacheAndFitHint is
  // topology-only by contract.
  emit stateChanged();

}

void EditorViewModel::splitSelectedObject()
{
  if (!canRenameSelectedObject())
    return;

  // 对齐上游 Plater::priv::split_object()
  // 仅支持单个选中对象拆分
  if (m_selectedSourceIndices.size() != 1)
  {
    statusText_ = tr("拆分操作仅支持选中单个对象");
    emit stateChanged();
    return;
  }

  const int srcIdx = *m_selectedSourceIndices.constBegin();
  statusText_ = tr("正在拆分对象...");
  emit stateChanged();

  // U9: 拆分快照入栈就在这一层做（上游 Plater::priv::split_object 的成功
  // 分支前置 Plater::TakeSnapshot "Split to Objects"，Plater.cpp:10338）。
  // 拆分会把对象索引整批移位（原对象消失、N 个部分末端追加），只有整盘
  // 深快照能表达；快照在变更前捕获、确认拆分发生后入栈。这样 QML 直调
  // 本 Q_INVOKABLE 与 splitSelectedToObjects 包装两条路都恰好入栈一次。
  auto *cmd = m_undoManager ? new SceneSnapshotCommand(tr("Split to objects"), projectService_) : nullptr;
  bool splitDone = false;

  // 对齐上游 Plater::priv::split_object() → ModelObject::split()
  QList<int> newIndices = projectService_->splitObject(srcIdx);
  if (!newIndices.isEmpty())
  {
    m_selectedSourceIndices.clear();
    for (int newIdx : newIndices)
      m_selectedSourceIndices.insert(newIdx);
    statusText_ = tr("已拆分为 %1 个部分").arg(newIndices.size());
    splitDone = true;
  }
  else
  {
    statusText_ = tr("无法拆分（对象已是最简形式）");
  }

  if (splitDone)
  {
    if (cmd)
    {
      cmd->setAfterState();
      m_undoManager->push(cmd);
    }
  }
  else
  {
    delete cmd;
  }

  rebuildObjectEntriesFromService();
  invalidateSliceResultsForCurrentPlate();
  refreshMeshCacheAndFitHint();
  emit stateChanged();
}

bool EditorViewModel::fixMeshSelected()
{
  return repairSelectedObject();
}

bool EditorViewModel::simplifyMeshSelected()
{
  // Phase 176 (FEAT-03): delegate to the real simplifySelected()
  // implementation (which forwards to ProjectService::simplifyObject,
  // which calls libslic3r its_quadric_edge_collapse). Was a v3.x stub that
  // logged "not yet implemented" — PreparePage.qml:447 and ObjectList.qml:928
  // call this method but it was a no-op.
  return simplifySelected();
}

bool EditorViewModel::changeVolumeTypeByIndex(int objIdx, int volIdx, int newType)
{
  if (!projectService_)
    return false;
  if (objIdx < 0 || volIdx < 0)
    return false;

  // Upstream "Change part type" snapshot ordering (GUI_ObjectList.cpp:6121).
  auto *cmd = m_undoManager
      ? new ObjectSnapshotCommand(objIdx, tr("Change part type"), projectService_)
      : nullptr;

  if (!projectService_->changeVolumeType(objIdx, volIdx, newType))
  {
    delete cmd;
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }

  if (cmd)
  {
    cmd->setAfterState();
    m_undoManager->push(cmd);
  }
  rebuildObjectEntriesFromService();
  statusText_ = tr("已转换部件类型");
  emit stateChanged();
  return true;
}

bool EditorViewModel::reloadSelectedFromDisk()
{
  if (!canTransformSelection())
    return false;

  // P16.8: Reload from disk rides the undo stack via in-place object
  // snapshot swaps (upstream reload takes a Plater snapshot).
  const QList<int> targets = m_selectedSourceIndices.values();
  QList<ObjectSnapshotCommand *> commands;
  if (m_undoManager)
  {
    for (int objectIndex : targets)
      commands.append(new ObjectSnapshotCommand(objectIndex, tr("Reload from disk"),
                                                projectService_));
  }

  bool anyReloaded = false;
  for (int i = 0; i < targets.size(); ++i)
  {
    const bool ok = projectService_->reloadFromDisk(targets[i]);
    if (i < commands.size())
    {
      if (ok)
        commands[i]->setAfterState(); // reload keeps the object index stable
      else
      {
        delete commands[i];
        commands[i] = nullptr;
      }
    }
    anyReloaded = ok || anyReloaded;
  }

  if (m_undoManager)
  {
    for (ObjectSnapshotCommand *cmd : commands)
    {
      if (cmd)
        m_undoManager->push(cmd);
    }
  }

  if (anyReloaded)
  {
    rebuildObjectEntriesFromService();
    refreshMeshCacheAndFitHint();
    invalidateSliceResultsForCurrentPlate();
    statusText_ = tr("已从磁盘重新加载");
  }
  else
  {
    statusText_ = tr("重新加载失败");
  }
  emit stateChanged();
  return anyReloaded;
}

bool EditorViewModel::replaceWithStl(const QString &path)
{
  if (!projectService_ || !hasSelectedVolume())
    return false;

  const int srcIdx = m_selectedVolumeObjectSourceIndex;
  if (srcIdx < 0)
    return false;

  if (!projectService_->replaceVolume(srcIdx, m_selectedVolumeIndex, path))
  {
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }

  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  statusText_ = tr("已替换部件网格");
  emit stateChanged();
  return true;
}

bool EditorViewModel::reloadAllOnPlate(int plateIndex)
{
  if (!projectService_)
    return false;

  const int targetPlate = plateIndex >= 0 ? plateIndex : projectService_->currentPlateIndex();
  if (targetPlate < 0 || targetPlate >= projectService_->plateCount())
    return false;

  QList<int> plateObjs = projectService_->plateObjectIndices(targetPlate);
  bool anyReloaded = false;
  for (int idx : plateObjs)
  {
    if (projectService_->reloadFromDisk(idx))
      anyReloaded = true;
  }

  if (anyReloaded)
  {
    rebuildObjectEntriesFromService();
    refreshMeshCacheAndFitHint();
    invalidateSliceResultsForCurrentPlate();
    statusText_ = tr("已重新加载当前平板所有对象");
  }
  else
  {
    statusText_ = tr("重新加载失败");
  }
  emit stateChanged();
  return anyReloaded;
}

bool EditorViewModel::assembleSelectedObjects()
{
  if (!projectService_ || m_selectedSourceIndices.size() < 2)
  {
    statusText_ = tr("合并需要至少选中两个对象");
    emit stateChanged();
    return false;
  }

  QList<int> indices = m_selectedSourceIndices.values();
  std::sort(indices.begin(), indices.end());

  // P16.8: upstream takes a whole-model "Assemble" snapshot
  // (Plater::TakeSnapshot, GUI_ObjectList.cpp:2674); the Qt6 equivalent is
  // the deep scene snapshot command.
  auto *cmd = m_undoManager ? new SceneSnapshotCommand(tr("Assemble"), projectService_) : nullptr;

  const int mergedIndex = projectService_->assembleObjectsReturningIndex(indices);
  if (mergedIndex < 0)
  {
    delete cmd;
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  if (cmd)
  {
    cmd->setAfterState();
    m_undoManager->push(cmd);
  }

  // Select the merged object like the upstream add_object_to_list +
  // select_item tail (GUI_ObjectList.cpp:2784-2788).
  m_selectedSourceIndices.clear();
  m_selectedSourceIndices.insert(mergedIndex);
  m_primarySelectedSourceIndex = mergedIndex;
  m_selectedVolumeObjectSourceIndex = -1;
  m_selectedVolumeIndices.clear();
  m_selectedVolumeIndex = -1;

  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  statusText_ = tr("已合并选中对象");
  emit stateChanged();
  return true;
}

bool EditorViewModel::mergeSelectedPartsToSingleObject()
{
  // P16.2: ObjectList::merge(false) — merge every part of ONE object into a
  // single mesh object; per-part settings are dropped by the upstream merge
  // itself (GUI_ObjectList.cpp:2792-2810 + Model.cpp:2010-2028).
  if (!projectService_)
    return false;

  const int sourceIndex = m_contextSourceObjectIndex >= 0
                              ? m_contextSourceObjectIndex
                              : selectedSourceObjectIndex();
  if (sourceIndex < 0 || projectService_->objectVolumeCount(sourceIndex) <= 1)
  {
    statusText_ = tr("合并部件需要选中含多个部件的对象");
    emit stateChanged();
    return false;
  }

  auto *cmd = m_undoManager
                  ? new SceneSnapshotCommand(tr("Merge parts to an object"), projectService_)
                  : nullptr;

  if (!projectService_->mergeObjectVolumes(sourceIndex))
  {
    delete cmd;
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  if (cmd)
  {
    cmd->setAfterState();
    m_undoManager->push(cmd);
  }

  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  statusText_ = tr("已合并部件为单一对象");
  emit stateChanged();
  return true;
}

int EditorViewModel::booleanCombineSelectedParts()
{
  // X3: part-menu "Mesh boolean" entry — upstream ObjectList::boolean
  // (GUI_ObjectList.cpp:3294) with the can_mesh_boolean gate (:3595-3603).
  // Mirrors the mergeSelectedPartsToSingleObject wiring: context object,
  // SceneSnapshotCommand undo, mesh-cache/slice invalidation tail.
  if (!projectService_)
    return -1;

  const int sourceIndex = m_contextSourceObjectIndex >= 0
                              ? m_contextSourceObjectIndex
                              : selectedSourceObjectIndex();
  if (sourceIndex < 0 || !projectService_->canMeshBoolean(sourceIndex))
  {
    statusText_ = tr("网格布尔需要选中多部件或可分裂部件的对象");
    emit stateChanged();
    return -1;
  }

  auto *cmd = m_undoManager
                  ? new SceneSnapshotCommand(tr("Mesh boolean"), projectService_)
                  : nullptr;

  const int newIndex = projectService_->booleanCombineObjectVolumes(sourceIndex);
  if (newIndex < 0)
  {
    delete cmd;
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return -1;
  }
  if (cmd)
  {
    cmd->setAfterState();
    m_undoManager->push(cmd);
  }

  // The combined object replaces the source at the model tail (upstream
  // remove() + add_object_to_list(...->size() - 1) + select_item) — the
  // selection follows it there.
  m_selectedSourceIndices.clear();
  m_selectedSourceIndices.insert(newIndex);
  m_primarySelectedSourceIndex = newIndex;
  m_contextSourceObjectIndex = newIndex;

  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  statusText_ = tr("已合并对象为单一网格");
  emit stateChanged();
  return newIndex;
}

// ── P16.4: Change Filament (GUI_Factories.cpp:1879-1961) ───────────────────

int EditorViewModel::configFilamentCount() const
{
  // Upstream filaments_count equivalent (GUI_Factories.cpp:1893: the
  // submenu is dropped entirely when <= 1).
  return projectService_ ? projectService_->filamentCount() : 1;
}

int EditorViewModel::objectExtruderId(int objectIndex) const
{
  if (!projectService_)
    return -1;
  const int sourceIndex = mapFilteredToSourceIndex(objectIndex);
  if (sourceIndex < 0)
    return -1;
  // Upstream initial_extruder reads the item config "extruder" key
  // (GUI_Factories.cpp:1915-1922); -1 marks "not configured / inherit".
  const QVariant value = projectService_->scopedOptionValue(
      sourceIndex, -1, QStringLiteral("extruder"), QVariant(-1));
  return value.toInt();
}

void EditorViewModel::setExtruderForSelectedItems(int extruder)
{
  // P16.4: port of ObjectList::set_extruder_for_selected_items
  // (GUI_ObjectList.cpp:5622-5695).
  if (!projectService_ || extruder < 0)
    return;
  if (extruder > projectService_->filamentCount())
    return; // upstream clamp against the configured colors (:5626-5629)

  if (hasSelectedVolume() && m_selectedVolumeObjectSourceIndex >= 0)
  {
    const int objIdx = m_selectedVolumeObjectSourceIndex;
    const int volIdx = m_selectedVolumeIndex;
    const int volType = projectService_->objectVolumeType(objIdx, volIdx);
    // Only MODEL_PART / PARAMETER_MODIFIER volumes take a filament
    // (:5639-5651).
    if (volType != int(ProjectVolumeType::ModelPart)
        && volType != int(ProjectVolumeType::ParameterModifier))
      return;
    int newExtruder = extruder;
    if (extruder == 0 && volType == int(ProjectVolumeType::ModelPart))
    {
      // "Default" on a part resolves to the parent object's extruder
      // (:5659-5666); 1 when the object carries no explicit extruder.
      const QVariant parentValue = projectService_->scopedOptionValue(
          objIdx, -1, QStringLiteral("extruder"), QVariant(1));
      newExtruder = qMax(1, parentValue.toInt());
    }
    projectService_->setVolumeExtruderId(objIdx, volIdx, newExtruder);
  }
  else if (!m_selectedSourceIndices.isEmpty())
  {
    for (int objIdx : m_selectedSourceIndices)
    {
      // "Default" on an object resolves to extruder 1 (:5659-5662).
      const int newExtruder = extruder == 0 ? 1 : extruder;
      projectService_->setScopedOptionValue(objIdx, -1, QStringLiteral("extruder"),
                                            newExtruder);
      // Clear every part volume's extruder override so the object assignment
      // rules (:5679-5688).
      const int volCount = projectService_->objectVolumeCount(objIdx);
      for (int v = 0; v < volCount; ++v)
        projectService_->setVolumeExtruderId(objIdx, v, -1);
    }
  }
  else
  {
    return;
  }
  statusText_ = tr("已更新所选对象耗材");
  checkViewportWarnings();
  emit stateChanged();
}

// ── P16.9: Flush Options (GUI_Factories.cpp:937-1028) ──────────────────────

bool EditorViewModel::flushOptionValue(int optionIndex) const
{
  if (!projectService_)
    return false;
  const int sourceIndex = m_contextSourceObjectIndex >= 0
                              ? m_contextSourceObjectIndex
                              : selectedSourceObjectIndex();
  if (sourceIndex < 0)
    return false;
  return projectService_->objectFlushOption(sourceIndex, optionIndex);
}

bool EditorViewModel::toggleFlushOption(int optionIndex)
{
  // Upstream flips the object-config bool and refreshes the settings panel
  // (GUI_Factories.cpp:966-975).
  if (!projectService_)
    return false;
  const int sourceIndex = m_contextSourceObjectIndex >= 0
                              ? m_contextSourceObjectIndex
                              : selectedSourceObjectIndex();
  if (sourceIndex < 0)
    return false;
  const bool flipped = !projectService_->objectFlushOption(sourceIndex, optionIndex);
  if (!projectService_->setObjectFlushOption(sourceIndex, optionIndex, flipped))
  {
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  invalidateSliceResultsForCurrentPlate();
  emit stateChanged();
  return true;
}

// ── P16.9: Invalidate cut info (GUI_ObjectList.cpp:3033-3076) ──────────────

bool EditorViewModel::anySelectedObjectHasCutInfo() const
{
  if (!projectService_)
    return false;
  for (int sourceIndex : m_selectedSourceIndices)
  {
    if (projectService_->objectHasCutInfo(sourceIndex))
      return true;
  }
  return false;
}

bool EditorViewModel::invalidateSelectedCutInfo()
{
  if (!projectService_ || m_selectedSourceIndices.isEmpty())
    return false;
  // Upstream invalidates the cut info of the selected object; every object
  // sharing its cut id is invalidated inside the service
  // (GUI_ObjectList.cpp:3051-3076).
  bool anyInvalidated = false;
  for (int sourceIndex : m_selectedSourceIndices)
    anyInvalidated = projectService_->invalidateCutInfo(sourceIndex) || anyInvalidated;
  if (!anyInvalidated)
  {
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  statusText_ = tr("已失效切割信息");
  emit stateChanged();
  return true;
}

// ── P16.11: per-instance printable (GUI_ObjectList.cpp:5817-5866) ──────────
// X6 (2026-10-15): both take the SOURCE object index now -- the scene-tree
// instance rows carry source indices and the organize-mode filtered surface
// does not apply to them. No caller ever used the filtered mapping outside
// identity-mapped scenes.

bool EditorViewModel::instancePrintable(int sourceIndex, int instanceIndex) const
{
  if (!projectService_)
    return false;
  return sourceIndex >= 0 && projectService_->instancePrintable(sourceIndex, instanceIndex);
}

void EditorViewModel::toggleInstancePrintable(int sourceIndex, int instanceIndex)
{
  if (!projectService_)
    return;
  if (sourceIndex < 0 || instanceIndex < 0)
    return;
  const bool flipped = !projectService_->instancePrintable(sourceIndex, instanceIndex);
  if (!projectService_->setInstancePrintable(sourceIndex, instanceIndex, flipped))
  {
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return;
  }
  // P16.8: single-instance toggle undo (upstream toggle_printable_state
  // takes a snapshot, GUI_ObjectList.cpp:5830).
  if (m_undoManager)
    m_undoManager->push(new PrintableCommand(sourceIndex, instanceIndex, !flipped,
                                             flipped, projectService_));
  invalidateSliceResultsForCurrentPlate();
  emit stateChanged();
}

bool EditorViewModel::instanceToObject(int instIdx)
{
  if (!projectService_)
    return false;

  const int sourceIndex = selectedSourceObjectIndex();
  if (sourceIndex < 0)
    return false;

  if (instIdx < 0)
    instIdx = m_contextInstanceIndex;

  if (!projectService_->duplicateInstanceAsObject(sourceIndex, instIdx))
  {
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }

  rebuildObjectEntriesFromService();
  statusText_ = tr("已将实例转换为独立对象");
  emit stateChanged();
  return true;
}

bool EditorViewModel::setSelectedInstanceCount(int count)
{
  const int sourceIndex = selectedSourceObjectIndex();
  if (!projectService_ || sourceIndex < 0 || count < 1)
    return false;

  // P16.8: instance-count changes ride the undo stack. The count delta is
  // one command; the follow-up arrange's position changes ride along as
  // TransformCommand entries so a full undo restores the pre-arrange layout.
  struct Before
  {
    int index;
    QVector3D position, rotation, scale;
  };
  QList<Before> before;
  if (m_undoManager)
  {
    for (int index = 0; index < projectService_->objectNames().size(); ++index)
      before.append(Before{index, projectService_->objectPosition(index),
                           projectService_->objectRotation(index),
                           projectService_->objectScale(index)});
  }
  const int oldCount = projectService_->objectInstanceCount(sourceIndex);

  if (!projectService_->setObjectInstanceCount(sourceIndex, count)) {
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }

  const QString printableArea = QStringLiteral("0,0,%1,0,%1,%2,0,%2")
      .arg(m_bedWidth).arg(m_bedDepth);
  // U4: re-arranging after the instance-count change is a synchronous
  // arrangement run -- same busy scope as the toolbar arrange actions.
  const SyncBusyScope busy(this, &EditorViewModel::m_arranging);
  projectService_->arrangeObjects(m_arrangeDistance, m_arrangeRotation,
                                  m_arrangeAlignY, printableArea,
                                  arrangeWipeTowerContext());

  if (m_undoManager)
  {
    m_undoManager->beginMacro(tr("Set Number of Instances"));
    m_undoManager->push(new InstanceCountCommand(sourceIndex, oldCount, count, projectService_));
    for (const Before &entry : before)
    {
      const QVector3D newPos = projectService_->objectPosition(entry.index);
      const QVector3D newRot = projectService_->objectRotation(entry.index);
      const QVector3D newScale = projectService_->objectScale(entry.index);
      if (newPos == entry.position && newRot == entry.rotation && newScale == entry.scale)
        continue;
      auto *cmd = new TransformCommand(entry.index, entry.position, entry.rotation,
                                       entry.scale, projectService_);
      cmd->setNewTransform(newPos, newRot, newScale);
      m_undoManager->push(cmd);
    }
    m_undoManager->endMacro();
  }

  ensureValidObjectSelection(false);
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  emit selectionChanged();
  emit stateChanged();
  return true;
}

bool EditorViewModel::addSelectedInstance()
{
  const int sourceIndex = selectedSourceObjectIndex();
  return sourceIndex >= 0 && projectService_
      && setSelectedInstanceCount(projectService_->objectInstanceCount(sourceIndex) + 1);
}

bool EditorViewModel::removeSelectedInstance()
{
  const int sourceIndex = selectedSourceObjectIndex();
  if (!projectService_ || sourceIndex < 0)
    return false;
  const int currentCount = projectService_->objectInstanceCount(sourceIndex);
  return currentCount > 1 && setSelectedInstanceCount(currentCount - 1);
}

bool EditorViewModel::fillBedWithInstances()
{
  const int sourceIndex = selectedSourceObjectIndex();
  if (!projectService_ || sourceIndex < 0 || m_pendingArrange)
    return false;

  const QString printableArea = QStringLiteral("0,0,%1,0,%1,%2,0,%2")
      .arg(m_bedWidth).arg(m_bedDepth);
  if (projectService_->objectInstanceCount(sourceIndex) < 1)
    return false;

  // C3 (review 2026-11-03): upstream FillBedJob -- ONE arrange run with the
  // plate's other objects fixed, wrapped in a "Fill bed" undo snapshot. The
  // former loop re-arranged the whole bed once per added copy (minutes on the
  // GUI thread), moved every other object, and could not be undone.
  // AU-1: the nesting run itself now executes on a worker thread via the
  // shared snapshot/compute/apply split; the undo command is captured at
  // dispatch and pushed only on a verified apply (onArrangeFinished).
  auto job = projectService_->prepareFillBedJob(sourceIndex, m_arrangeDistance,
                                                m_arrangeRotation, printableArea,
                                                arrangeWipeTowerContext());
  if (!job || !job->valid)
  {
    statusText_ = (job && job->failCode == 0)
        ? tr("No free space left on the plate for another copy")
        : projectService_->lastError();
    emit stateChanged();
    return false;
  }
  auto pending = std::make_unique<PendingArrange>();
  pending->job = std::move(job);
  pending->fillBed = true;
  pending->fillObjectIndex = sourceIndex;
  pending->arrangeCmd = m_undoManager
      ? new ArrangeUndoCommand(captureArrangeEntries(projectService_),
                               pending->job->snapshotInput.plates,
                               pending->job->snapshotInput.currentPlateIndex, projectService_, this)
      : nullptr;
  return dispatchArrangeJob(std::move(pending));
}

bool EditorViewModel::arraySelectedObject(int rows, int cols, float spacingX, float spacingY)
{
  // v5.11 gap-closure: rectangular array (aligned to upstream instance-array).
  const int sourceIndex = selectedSourceObjectIndex();
  if (!projectService_ || sourceIndex < 0)
    return false;
  auto *cmd = m_undoManager ? new ObjectSnapshotCommand(sourceIndex, tr("Array object"), projectService_) : nullptr;
  const bool ok = projectService_->arrayObject(sourceIndex, rows, cols, spacingX, spacingY);
  if (ok)
  {
    if (cmd)
    {
      cmd->setAfterState();
      m_undoManager->push(cmd);
    }
    rebuildObjectEntriesFromService();
    refreshMeshCacheAndFitHint();
    invalidateSliceResultsForCurrentPlate();
    emit stateChanged();
  }
  else
  {
    delete cmd;
    statusText_ = projectService_->lastError();
    emit stateChanged();
  }
  return ok;
}

bool EditorViewModel::arrangeObjectGrid(int rows, int cols, float spacingX, float spacingY)
{
  return arraySelectedObject(rows, cols, spacingX, spacingY);
}

bool EditorViewModel::splitSelectedToObjects()
{
  // U9: the whole-model snapshot push moved into splitSelectedObject (the
  // single source of split bookkeeping — upstream Plater::priv::split_object
  // takes one "Split to Objects" snapshot, Plater.cpp:10338). This wrapper
  // now only reports whether the split changed the scene, so both this
  // toolbar/menu entry and a direct Q_INVOKABLE call undo exactly once.
  const int beforeCount = modelCount();
  splitSelectedObject();
  return modelCount() != beforeCount;
}

bool EditorViewModel::splitSelectedToParts()
{
  if (!projectService_ || !hasSelectedVolume())
    return false;

  auto *cmd = m_undoManager ? new SceneSnapshotCommand(tr("Split to parts"), projectService_) : nullptr;
  if (!projectService_->splitVolumeIntoParts(m_selectedVolumeObjectSourceIndex,
                                              m_selectedVolumeIndex))
  {
    delete cmd;
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  if (cmd)
  {
    cmd->setAfterState();
    m_undoManager->push(cmd);
  }
  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  emit stateChanged();
  return true;
}

bool EditorViewModel::exportSelectedObjects(const QString &outputPath,
                                             bool separateFiles,
                                             bool drcFormat)
{
  if (!projectService_)
    return false;
  if (m_selectedSourceIndices.isEmpty()) {
    statusText_ = tr("Select at least one object to export");
    emit stateChanged();
    return false;
  }
  const QList<int> sourceIndices = m_selectedSourceIndices.values();
  const bool ok = projectService_->exportObjects(sourceIndices, OWzx::urlToLocalPath(outputPath),
                                                  separateFiles, drcFormat);
  statusText_ = ok ? tr("Export completed") : projectService_->lastError();
  emit stateChanged();
  return ok;
}

bool EditorViewModel::importSvgFile(const QString &filePath)
{
  // A dialog pick arrives as a local path or a file:// URL string.
  const QString localPath = OWzx::urlToLocalPath(filePath);
  if (localPath.isEmpty())
    return false;
  setSvgFilePath(localPath);
  if (hasSelection())
    return importSVG();
  return addFilesToCurrentPlate(QStringList{localPath});
}

bool EditorViewModel::exportAllObjects(const QString &outputPath, bool separateFiles,
                                       bool drcFormat)
{
  if (!projectService_)
    return false;
  QList<int> sourceIndices;
  for (int index = 0; index < projectService_->modelCount(); ++index)
    sourceIndices.append(index);
  if (sourceIndices.isEmpty()) {
    statusText_ = tr("Nothing to export");
    emit stateChanged();
    return false;
  }
  const bool ok = projectService_->exportObjects(sourceIndices, OWzx::urlToLocalPath(outputPath),
                                                  separateFiles, drcFormat);
  statusText_ = ok ? tr("Export completed") : projectService_->lastError();
  emit stateChanged();
  return ok;
}

bool EditorViewModel::addFilesToContextPlate(const QStringList &filePaths)
{
  if (!projectService_ || m_contextPlateIndex < 0 || m_contextPlateIndex >= plateCount()
      || !projectService_->setCurrentPlateIndex(m_contextPlateIndex))
    return false;
  // Dialog picks and drops arrive as local paths or file:// URL strings.
  const QStringList localPaths = OWzx::urlsToLocalPaths(filePaths);
  if (containsObjFile(localPaths))
    return loadObjFiles(m_contextPlateIndex, localPaths, false, false, false);
  auto *cmd = m_undoManager ? new SceneSnapshotCommand(tr("Import"), projectService_) : nullptr;
  const SyncBusyScope busy(this, &EditorViewModel::m_importing);
  if (!projectService_->addFilesToPlate(m_contextPlateIndex, localPaths)) {
    delete cmd;
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  if (cmd)
  {
    cmd->setAfterState();
    m_undoManager->push(cmd);
  }
  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForPlate(m_contextPlateIndex);
  emit stateChanged();
  return true;
}

// Phase 237 (VIEW-03): drop-target batch import into the CURRENT plate
// (upstream PlaterDropTarget::OnDropFiles -> Plater::load_files,
// Plater.cpp:2738-2767 -> 2764). Same post-import refresh as the
// context-plate variant.
bool EditorViewModel::addFilesToCurrentPlate(const QStringList &filePaths)
{
  if (!projectService_ || filePaths.isEmpty())
    return false;
  const int plate = currentPlateIndex();
  if (plate < 0 || !projectService_->setCurrentPlateIndex(plate))
    return false;
  const QStringList localPaths = OWzx::urlsToLocalPaths(filePaths);
  if (containsObjFile(localPaths))
    return loadObjFiles(plate, localPaths, false, false, false);
  auto *cmd = m_undoManager ? new SceneSnapshotCommand(tr("Import"), projectService_) : nullptr;
  const SyncBusyScope busy(this, &EditorViewModel::m_importing);
  if (!projectService_->addFilesToPlate(plate, localPaths)) {
    delete cmd;
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  if (cmd)
  {
    cmd->setAfterState();
    m_undoManager->push(cmd);
  }
  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForPlate(plate);
  statusText_ = tr("Dropped %1 file(s) imported").arg(filePaths.size());
  emit stateChanged();
  return true;
}

bool EditorViewModel::addFilesToCurrentPlateGrouped(const QStringList &filePaths, bool singleObject,
                                                     bool autoDrop)
{
  if (!projectService_ || filePaths.isEmpty())
    return false;
  const int plate = currentPlateIndex();
  if (plate < 0 || !projectService_->setCurrentPlateIndex(plate))
    return false;
  const QStringList localPaths = OWzx::urlsToLocalPaths(filePaths);
  if (containsObjFile(localPaths))
    return loadObjFiles(plate, localPaths, true, singleObject, autoDrop);
  auto *cmd = m_undoManager ? new SceneSnapshotCommand(tr("Import"), projectService_) : nullptr;
  const SyncBusyScope busy(this, &EditorViewModel::m_importing);
  int imported = 0, skipped = 0;
  if (!projectService_->addFilesToPlateGrouped(plate, localPaths, singleObject,
                                               autoDrop, &imported, &skipped)) {
    delete cmd;
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  if (cmd)
  {
    cmd->setAfterState();
    m_undoManager->push(cmd);
  }
  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForPlate(plate);
  statusText_ = skipped > 0
      ? tr("Imported %1 of %2 file(s); skipped %3").arg(imported).arg(filePaths.size()).arg(skipped)
      : tr("Imported %1 file(s)").arg(imported);
  emit stateChanged();
  return true;
}

bool EditorViewModel::addHandyModelToContextPlate(const QString &modelId)
{
  return addHandyModelToPlate(m_contextPlateIndex, modelId);
}

bool EditorViewModel::addHandyModelToCurrentPlate(const QString &modelId)
{
  return addHandyModelToPlate(currentPlateIndex(), modelId);
}

bool EditorViewModel::addHandyModelToPlate(int plateIndex, const QString &modelId)
{
  if (!projectService_ || plateIndex < 0 || plateIndex >= plateCount()
      || loading() || projectService_->isSaving() || m_importing || m_archiveImportActive
      || m_pendingArrange || m_exporting || m_project3mfExporting || m_gcode3mfExporting
      || (sliceService_ && (sliceService_->blocksEditing() || sliceService_->exportBusy())))
    return false;

  const SyncBusyScope busy(this, &EditorViewModel::m_importing);
  const bool arrange = modelId == QStringLiteral("orca-cube")
                    || modelId == QStringLiteral("orca-sliced-combo");
  // Standalone imports finish here. The two multi-model bundles still run
  // their existing asynchronous arrange after import.
  auto cmd = m_undoManager && !arrange
      ? std::make_unique<SceneSnapshotCommand>(tr("Import"), projectService_) : nullptr;
  if (!projectService_->addHandyModelToPlate(plateIndex, modelId)) {
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  projectService_->setCurrentPlateIndex(plateIndex);
  if (cmd) {
    cmd->setAfterState();
    m_undoManager->push(cmd.release());
  }
  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForPlate(plateIndex);
  if (arrange) {
    // U9 + AU-1 review: raw arrange (no undo push) dispatched through the
    // same background split — the arrange is part of the import, not a
    // user-initiated arrange step, and must not block the GUI thread either.
    // Completion refreshes the mesh cache in onArrangeFinished.
    const float spacing = (m_arrangeDistance > 0.f) ? m_arrangeDistance : 6.0f;
    QString printableArea;
    if (configViewModel_)
      printableArea = owzx::flatPointCoordsString(
          configViewModel_->mergedConfigValues().value(QStringLiteral("printable_area")));
    if (auto job = projectService_->prepareArrangeJob(spacing, m_arrangeRotation,
                                                      m_arrangeAlignY, printableArea,
                                                      arrangeWipeTowerContext(),
                                                      plateIndex);
        job && job->valid && !m_pendingArrange)
    {
      auto pending = std::make_unique<PendingArrange>();
      pending->job = std::move(job);
      pending->plateIndex = plateIndex;
      dispatchArrangeJob(std::move(pending));
    }
    refreshMeshCacheAndFitHint();
  }
  emit stateChanged();
  return true;
}

bool EditorViewModel::replaceAllOnContextPlate(const QStringList &filePaths)
{
  if (!projectService_ || m_contextPlateIndex < 0 || m_contextPlateIndex >= plateCount())
    return false;
  // U9: replace-all wipes the plate before importing, so the pre-replace
  // snapshot is the only way back — same import-family snapshot as
  // addFilesToContextPlate (upstream "Import Object(s)", Plater.cpp:15717).
  auto *cmd = m_undoManager ? new SceneSnapshotCommand(tr("Import"), projectService_) : nullptr;
  if (!projectService_->replaceAllOnPlateWithFiles(m_contextPlateIndex, filePaths)) {
    delete cmd;
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  if (cmd)
  {
    cmd->setAfterState();
    m_undoManager->push(cmd);
  }

  m_selectedSourceIndices.clear();
  m_primarySelectedSourceIndex = -1;
  m_selectedVolumeObjectSourceIndex = -1;
  m_selectedVolumeIndices.clear();
  m_selectedVolumeIndex = -1;
  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForPlate(m_contextPlateIndex);
  emit stateChanged();
  return true;
}

bool EditorViewModel::pasteToContextPlate()
{
  if (!projectService_ || m_contextPlateIndex < 0 || m_contextPlateIndex >= plateCount()
      || !projectService_->setCurrentPlateIndex(m_contextPlateIndex) || m_clipboard.isEmpty())
    return false;
  const int beforeCount = modelCount();
  pasteObjects();
  return modelCount() > beforeCount;
}

bool EditorViewModel::autoOrientContextPlate()
{
  if (!projectService_ || m_contextPlateIndex < 0 || m_contextPlateIndex >= plateCount()
      || !projectService_->setCurrentPlateIndex(m_contextPlateIndex)
      || projectService_->plateObjectIndices(m_contextPlateIndex).isEmpty())
    return false;
  selectAllOnPlate(m_contextPlateIndex);
  autoOrientSelected();
  return true;
}

bool EditorViewModel::subdivideSelectedMesh()
{
  if (!projectService_ || m_contextSourceObjectIndex < 0)
    return false;
  const int volumeIndex = m_contextVolumeIndex >= 0 ? m_contextVolumeIndex : -1;
  const bool ok = projectService_->subdivideObject(m_contextSourceObjectIndex, volumeIndex);
  if (ok) {
    refreshMeshCacheAndFitHint();
    invalidateSliceResultsForCurrentPlate();
  } else {
    statusText_ = projectService_->lastError();
  }
  emit stateChanged();
  return ok;
}

bool EditorViewModel::convertSelectedObjectUnits(int conversionType)
{
  if (!projectService_ || m_selectedSourceIndices.isEmpty())
    return false;

  // P16.8: one in-place object snapshot swap per converted object
  // (upstream convert-unit menu rides on Plater::TakeSnapshot).
  const QList<int> targets = m_selectedSourceIndices.values();
  QList<ObjectSnapshotCommand *> commands;
  if (m_undoManager)
  {
    for (int objectIndex : targets)
      commands.append(new ObjectSnapshotCommand(objectIndex, tr("Convert units"),
                                                projectService_));
  }

  bool changed = false;
  for (int i = 0; i < targets.size(); ++i)
  {
    const bool ok = projectService_->convertObjectUnits(targets[i], conversionType);
    if (i < commands.size())
    {
      if (ok)
        commands[i]->setAfterState(); // convert keeps the object index stable
      else
      {
        delete commands[i];
        commands[i] = nullptr; // failed conversion pushes nothing
      }
    }
    changed = ok || changed;
  }

  if (m_undoManager)
  {
    for (ObjectSnapshotCommand *cmd : commands)
    {
      if (cmd)
        m_undoManager->push(cmd);
    }
  }

  if (changed) {
    refreshMeshCacheAndFitHint();
    invalidateSliceResultsForCurrentPlate();
    // F8: same as applyUnitConversion -- the swapped-in ModelObject carries
    // new geometry; only sceneTopologyChanged re-reads the meshData binding.
    emit sceneTopologyChanged();
  } else {
    statusText_ = projectService_->lastError();
  }
  emit stateChanged();
  return changed;
}

bool EditorViewModel::copyContextProcessSettings()
{
  if (!projectService_ || m_contextSourceObjectIndex < 0)
    return false;
  const int volumeIndex = m_contextVolumeIndex >= 0 ? m_contextVolumeIndex : -1;
  const int count = projectService_->scopedOverrideCount(m_contextSourceObjectIndex, volumeIndex);
  QHash<QString, QVariant> copied;
  for (int index = 0; index < count; ++index) {
    const QString key = projectService_->scopedOverriddenKey(
        m_contextSourceObjectIndex, volumeIndex, index);
    if (!key.isEmpty())
      copied.insert(key, projectService_->scopedOptionValue(
          m_contextSourceObjectIndex, volumeIndex, key));
  }
  if (copied.isEmpty()) {
    statusText_ = tr("No process settings are overridden on this selection");
    emit stateChanged();
    return false;
  }
  m_contextProcessSettingsClipboard = copied;
  m_contextProcessSettingsAreVolumeScoped = volumeIndex >= 0;
  statusText_ = tr("Process settings copied");
  emit stateChanged();
  return true;
}

bool EditorViewModel::pasteContextProcessSettings()
{
  if (!projectService_ || m_contextSourceObjectIndex < 0
      || m_contextProcessSettingsClipboard.isEmpty())
    return false;
  const int volumeIndex = m_contextProcessSettingsAreVolumeScoped ? m_contextVolumeIndex : -1;
  if (volumeIndex < 0 && m_contextProcessSettingsAreVolumeScoped) {
    statusText_ = tr("Select a part to paste part process settings");
    emit stateChanged();
    return false;
  }
  bool changed = false;
  for (auto it = m_contextProcessSettingsClipboard.cbegin();
       it != m_contextProcessSettingsClipboard.cend(); ++it) {
    changed = projectService_->setScopedOptionValue(
        m_contextSourceObjectIndex, volumeIndex, it.key(), it.value()) || changed;
  }
  statusText_ = changed ? tr("Process settings pasted") : projectService_->lastError();
  emit stateChanged();
  return changed;
}

bool EditorViewModel::hasContextProcessSettingsClipboard() const
{
  return !m_contextProcessSettingsClipboard.isEmpty();
}

int EditorViewModel::getSelectedVolumeType() const
{
  if (!projectService_ || m_selectedVolumeObjectSourceIndex < 0)
    return 0;
  return projectService_->objectVolumeType(m_selectedVolumeObjectSourceIndex, m_selectedVolumeIndex);
}

bool EditorViewModel::selectionIsSingleFullObject() const
{
  // Qt6 selects whole objects (instances included), so a one-object
  // selection is always an upstream full-object selection
  // (Selection::is_single_full_object, GUI_Factories.cpp:891-892).
  return m_selectedSourceIndices.size() == 1;
}

bool EditorViewModel::selectionHasModifierVolume() const
{
  if (!projectService_ || m_selectedVolumeObjectSourceIndex < 0
      || m_selectedVolumeIndex < 0)
    return false;
  return projectService_->objectVolumeType(m_selectedVolumeObjectSourceIndex,
                                           m_selectedVolumeIndex)
      == int(ProjectVolumeType::ParameterModifier);
}

namespace
{
class AppliedEditCommand : public QUndoCommand
{
public:
  AppliedEditCommand(const QString &text, std::function<void(bool)> apply)
      : QUndoCommand(text), m_apply(std::move(apply)) {}

  void undo() override { m_apply(false); }
  void redo() override
  {
    if (m_firstRedo)
      m_firstRedo = false;
    else
      m_apply(true);
  }

private:
  std::function<void(bool)> m_apply;
  bool m_firstRedo = true;
};
class AppliedPaintCommand final : public AppliedEditCommand
{
public:
  using AppliedEditCommand::AppliedEditCommand;
};
}

bool EditorViewModel::isPaintOnly(const QUndoCommand *command)
{
  if (!command)
    return false;
  if (!command->childCount())
    return dynamic_cast<const PlateScopedPaintCommand *>(command) || dynamic_cast<const AppliedPaintCommand *>(command);
  for (int i = 0; i < command->childCount(); ++i)
    if (!isPaintOnly(command->child(i)))
      return false;
  return true;
}

bool EditorViewModel::selectionAutoDrop() const
{
  if (!projectService_ || hasSelectedVolume() || m_selectedSourceIndices.isEmpty())
    return false;
  for (int index : m_selectedSourceIndices)
    if (!projectService_->objectAutoDrop(index))
      return false;
  return true;
}

bool EditorViewModel::toggleSelectionAutoDrop()
{
  if (hasSelectedVolume())
    return false;
  return applySelectionDrop(true);
}

bool EditorViewModel::dropSelectedObjectsToBed()
{
  return applySelectionDrop(false);
}

bool EditorViewModel::applySelectionDrop(bool toggleAutoDrop)
{
  if (!projectService_ || m_selectedSourceIndices.isEmpty())
    return false;

  const std::optional<bool> enabled = toggleAutoDrop ? std::optional<bool>(!selectionAutoDrop())
                                                     : std::nullopt;
  QList<OWzx::ObjectDropState> previous;
  if (!projectService_->applyObjectDrop(m_selectedSourceIndices.values(), enabled, previous)) {
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }

  QSet<int> plates;
  for (const auto &entry : std::as_const(previous))
    for (int plate : projectService_->platesForObjectInstances(entry.objectIndex))
      plates.insert(plate);
  invalidateSliceResultsForPlates(plates.values());

  if (m_undoManager) {
    const QString label = toggleAutoDrop ? tr("Auto Drop") : tr("Drop");
    m_undoManager->push(new AppliedEditCommand(label,
        [service = projectService_, state = std::move(previous)](bool) mutable {
          service->exchangeObjectDrop(state);
        }));
  }
  return true;
}

bool EditorViewModel::addFilamentSlot()
{
  if (!configViewModel_ || configViewModel_->filamentSlotCount() >= int(MAXIMUM_EXTRUDER_NUMBER))
    return false;
  return changeFilamentSlot({OWzx::FilamentSlotEdit::Insert, configViewModel_->physicalFilamentSlotCount()},
                            tr("Add filament"), [this] {
                              return configViewModel_->insertPhysicalFilamentSlots(1);
                            });
}

bool EditorViewModel::deleteFilamentSlot(int index)
{
  return removeFilamentSlot(index, -1);
}

bool EditorViewModel::mergeFilamentSlots(int from, int to)
{
  return to >= 0 && removeFilamentSlot(from, to);
}

bool EditorViewModel::removeFilamentSlot(int from, int to)
{
  if (!configViewModel_)
    return false;
  const int count = configViewModel_->filamentSlotCount();
  if (count <= 1 || from < 0 || from >= count || to == from || to >= count
      || (!configViewModel_->isMixedFilamentSlot(from) && configViewModel_->physicalFilamentSlotCount() <= 1))
    return false;

  return changeFilamentSlot({OWzx::FilamentSlotEdit::Remove, from, to},
                            to < 0 ? tr("Delete filament") : tr("Merge filaments"),
                            [this, from] { return configViewModel_->removeFilamentSlotAt(from); });
}

bool EditorViewModel::changeFilamentSlot(OWzx::FilamentSlotEdit edit, const QString &label,
                                         const std::function<bool()> &applyConfig,
                                         const std::function<void(bool)> &applyScene,
                                         const std::function<bool()> &sceneValid)
{
  using Edit = OWzx::FilamentSlotEdit;
  if (!projectService_ || projectService_->loading() || (sceneValid && !sceneValid()))
    return false;
  if (!applyConfig) {
    if (!applyScene)
      return false;
    const auto apply = [editor = QPointer<EditorViewModel>(this), applyScene, sceneValid](bool forward) {
      if (editor && (!sceneValid || sceneValid())) {
        applyScene(forward);
        editor->emitPaintClusterChanged();
      }
    };
    apply(true);
    if (m_undoManager)
      m_undoManager->push(new AppliedPaintCommand(label, apply));
    return true;
  }
  if (!configViewModel_)
    return false;
  edit.previousCount = configViewModel_->filamentSlotCount();
  if (edit.kind == Edit::Insert)
  {
    const auto volumes = OWzx::MultiNozzleService::autoAssignVolumeMap(multiNozzleProfileFromConfig(), {1});
    if (!volumes.empty())
      edit.defaultVolume = volumes.front();
  }
  const int selectedBefore = m_mmuSelectedExtruder;
  const int selectedAfter = edit.remapId(selectedBefore + 1, std::max(1, edit.replacement())) - 1;
  // Never wrap a displaced active brush onto another filament.
  if (edit.kind == Edit::Insert && selectedAfter > selectedBefore
      && selectedAfter >= int(Slic3r::EnforcerBlockerType::ExtruderMax))
    return false;
  const auto remap = projectService_->prepareFilamentSlotRemap(edit);
  if (!remap)
  {
    if (!projectService_->loading())
    {
      statusText_ = tr("This change would move painted faces beyond filament %1.")
                        .arg(int(Slic3r::EnforcerBlockerType::ExtruderMax));
      emit stateChanged();
    }
    return false;
  }

  auto before = configViewModel_->filamentSlots();
  const auto sublayers = configViewModel_->mixedSublayerOverride();
  const auto globalBefore = configViewModel_->filamentSlotKeyValues();
  const bool movesIds = edit.kind == Edit::Remove
                     || (edit.kind == Edit::Insert && edit.slot < edit.previousCount);
  const auto refresh = [this, movesIds](int selected) {
    m_mmuSelectedExtruder = selected;
    syncFilamentColours();
    if (movesIds)
    {
      if (auto *engine = cachedPaintEngineForKind(int(PaintKind::Mmu)))
      {
        for (int object = 0; object < projectService_->modelCount(); ++object)
          for (int volume = 0; volume < projectService_->objectVolumeCount(object); ++volume)
          {
            if (!engine->cachedSelectorForVolume(object, volume))
              continue;
            if (auto *selector = engine->ensureSelector(object, volume))
              projectService_->deserializePaintIntoSelector(object, volume, PaintKind::Mmu, *selector);
          }
      }
      rebuildObjectEntriesFromService();
      refreshMeshCacheAndFitHint();
    }
    emitPaintClusterChanged();
  };

  // No observer may see half of a compound insertion. The scene callback
  // only exchanges prevalidated, already computed annotations.
  const auto publish = [](ProjectService *project, ConfigViewModel *config) {
    emit project->projectChanged();
    emit config->filamentSlotCompatibilityChanged();
    emit config->stateChanged();
    emit config->sliceAffectingConfigChanged();
  };
  const bool atomic = applyScene || edit.kind == Edit::Insert || edit.kind == Edit::Update;
  QSignalBlocker blockConfig(atomic ? configViewModel_ : nullptr);
  QSignalBlocker blockProject(atomic ? projectService_ : nullptr);
  const bool accepted = applyConfig();
  if (sublayers != configViewModel_->mixedSublayerOverride())
    before.sublayerOverride = sublayers;
  if (!accepted || (sceneValid && !sceneValid())
      || !projectService_->applyFilamentSlotRemap(*remap, true))
  {
    if (accepted || applyScene || before.sublayerOverride) {
      configViewModel_->restoreFilamentSlots(before);
      configViewModel_->applyFilamentSlotKeyValues(globalBefore);
    }
    return false;
  }
  if (applyScene)
    applyScene(true);
  auto globalAfter = globalBefore;
  for (auto it = globalAfter.begin(); it != globalAfter.end(); ++it)
  {
    const int id = it.value().toInt();
    const int mapped = edit.remapId(id);
    if (mapped != id)
      it.value() = mapped;
  }
  configViewModel_->applyFilamentSlotKeyValues(globalAfter);
  if (m_undoManager)
  {
    auto after = configViewModel_->filamentSlots();
    if (before.sublayerOverride)
      after.sublayerOverride = configViewModel_->mixedSublayerOverride();
    const QPointer<EditorViewModel> editor(this);
    const QPointer<ConfigViewModel> config(configViewModel_);
    m_undoManager->push(new AppliedEditCommand(
        label, [editor, config, remap, before, after, globalBefore, globalAfter,
                selectedBefore, selectedAfter, refresh, applyScene, sceneValid, publish, atomic](bool forward) {
          if (!editor || !config || editor->configViewModel_ != config.data()
              || !editor->projectService_ || (sceneValid && !sceneValid()))
            return;
          {
            QSignalBlocker configGuard(atomic ? config.data() : nullptr);
            QSignalBlocker projectGuard(atomic ? editor->projectService_ : nullptr);
            if (!editor->projectService_->applyFilamentSlotRemap(*remap, forward))
              return;
            config->restoreFilamentSlots(forward ? after : before);
            config->applyFilamentSlotKeyValues(forward ? globalAfter : globalBefore);
            if (applyScene)
              applyScene(forward);
          }
          if (atomic) {
            editor->m_mmuSelectedExtruder = forward ? selectedAfter : selectedBefore;
            publish(editor->projectService_, config);
          }
          refresh(forward ? selectedAfter : selectedBefore);
        }));
  }
  if (atomic) {
    m_mmuSelectedExtruder = selectedAfter;
    blockProject.unblock();
    blockConfig.unblock();
    publish(projectService_, configViewModel_);
  }
  if (edit.kind == Edit::Remove)
    statusText_ = edit.mergeTarget < 0 ? tr("已删除耗材槽位 %1").arg(edit.slot + 1)
                                      : tr("已合并耗材槽位 %1 -> %2").arg(edit.slot + 1).arg(edit.mergeTarget + 1);
  refresh(selectedAfter);
  invalidateAllSliceResults();
  emit stateChanged();
  return true;
}

bool EditorViewModel::showLabels() const { return m_showLabels; }

void EditorViewModel::setShowLabels(bool v)
{
  if (m_showLabels == v) return;
  m_showLabels = v;
  emit stateChanged();
}

void EditorViewModel::fixMeshForObject(int i)
{
  if (!projectService_)
    return;
  const int sourceIndex = mapFilteredToSourceIndex(i);
  if (sourceIndex < 0)
    return;

  runMeshRepair(meshRepairTargets(sourceIndex), false, false);
}

void EditorViewModel::exportObjectAsStl(int i)
{
  if (!projectService_)
    return;
  const int sourceIndex = mapFilteredToSourceIndex(i);
  if (sourceIndex < 0)
    return;

  m_selectedSourceIndices.clear();
  m_selectedSourceIndices.insert(sourceIndex);
  m_primarySelectedSourceIndex = sourceIndex;
  exportSelectedObjects(QString(), false, false);
}

void EditorViewModel::requestSelectionSettings()
{
  if (!canOpenSelectionSettings())
    return;

  emit selectionSettingsRequested();
}

// Phase 198 (PHASE198): request opening the per-object layer-range editor.
// Requires exactly one source object selected (the dialog reads ranges by
// selectedObjectIndex). Mirrors requestSelectionSettings's signal pattern.
void EditorViewModel::requestObjectLayerRanges()
{
  if (m_selectedSourceIndices.size() != 1)
    return;

  emit objectLayerRangeRequested();
}

// Phase 174 (FEAT-01): per-object/volume scoped option API proxies. Forward
// to ProjectService so the SelectionSettingsDialog QML can read/write
// per-object print/filament overrides via the viewmodel (QML boundary rule —
// QML never holds direct service references).
QVariant EditorViewModel::scopedOptionValue(int objectIndex, int volumeIndex, const QString &key, const QVariant &fallback) const
{
  return projectService_ ? projectService_->scopedOptionValue(objectIndex, volumeIndex, key, fallback) : fallback;
}

bool EditorViewModel::setScopedOptionValue(int objectIndex, int volumeIndex, const QString &key, const QVariant &value)
{
  if (!projectService_)
    return false;
  const bool ok = projectService_->setScopedOptionValue(objectIndex, volumeIndex, key, value);
  if (ok)
    emit stateChanged();
  return ok;
}

int EditorViewModel::scopedOverrideCount(int objectIndex, int volumeIndex) const
{
  return projectService_ ? projectService_->scopedOverrideCount(objectIndex, volumeIndex) : 0;
}

QString EditorViewModel::scopedOverriddenKey(int objectIndex, int volumeIndex, int index) const
{
  return projectService_ ? projectService_->scopedOverriddenKey(objectIndex, volumeIndex, index) : QString();
}

bool EditorViewModel::resetScopedOptionValue(int objectIndex, int volumeIndex, const QString &key)
{
  if (!projectService_)
    return false;
  const bool ok = projectService_->resetScopedOptionValue(objectIndex, volumeIndex, key);
  if (ok)
    emit stateChanged();
  return ok;
}

// Phase 175 (FEAT-02): per-object layer-range editor API proxies. Forward to
// ProjectService so ObjectLayersDialog QML can manage per-layer-height
// ranges (add/remove/set-value/get-value).
int EditorViewModel::objectLayerRangeCount(int objectIndex) const
{
  return projectService_ ? projectService_->objectLayerRanges(objectIndex).size() : 0;
}

double EditorViewModel::layerRangeMinZ(int objectIndex, int rangeIndex) const
{
  if (!projectService_) return 0.0;
  const auto ranges = projectService_->objectLayerRanges(objectIndex);
  if (rangeIndex < 0 || rangeIndex >= ranges.size()) return 0.0;
  return ranges[rangeIndex].minZ;
}

double EditorViewModel::layerRangeMaxZ(int objectIndex, int rangeIndex) const
{
  if (!projectService_) return 0.0;
  const auto ranges = projectService_->objectLayerRanges(objectIndex);
  if (rangeIndex < 0 || rangeIndex >= ranges.size()) return 0.0;
  return ranges[rangeIndex].maxZ;
}

QVariant EditorViewModel::layerRangeValue(int objectIndex, int rangeIndex, const QString &key, const QVariant &fallback) const
{
  return projectService_ ? projectService_->layerRangeValue(objectIndex, rangeIndex, key, fallback) : fallback;
}

QVariantList EditorViewModel::layerRangeBounds(int index) const
{
  return projectService_ ? projectService_->layerRangeBounds(index) : QVariantList{};
}

bool EditorViewModel::changeLayerRanges(int index, const std::function<bool()> &change)
{
  if (!projectService_) return false;
  const auto before = m_undoManager ? projectService_->snapshotLayerRanges(index) : nullptr;
  if (!change()) return false;
  if (before) {
    const QPointer<EditorViewModel> editor(this);
    const QPointer<ProjectService> project(projectService_);
    m_undoManager->push(new AppliedEditCommand(
        QCoreApplication::translate("ObjectLayersDialog", "层高范围"),
        [editor, project, index, before](bool) {
          if (editor && project && editor->projectService_ == project &&
              project->swapLayerRanges(index, *before)) {
            editor->invalidateSliceResultsForConfigChange();
            emit editor->layerRangesRestored();
            emit editor->stateChanged();
          }
        }));
  }
  invalidateSliceResultsForConfigChange();
  emit stateChanged();
  return true;
}

bool EditorViewModel::addObjectLayerRange(int index, double lo, double hi, const QVariant &height)
{
  return changeLayerRanges(index, [&] {
    if (!height.isValid() && !configViewModel_)
      return projectService_->addObjectLayerRange(index, lo, hi);
    const auto preset = !height.isValid() && configViewModel_
        ? QVariant(configViewModel_->layerHeight()) : QVariant{};
    return projectService_->insertObjectLayerRange(index, lo, hi, height, preset);
  });
}

bool EditorViewModel::addObjectLayerRangeAfter(int index, int row)
{
  if (!projectService_) return false;
  const auto bounds = projectService_->layerRangeBounds(index);
  if (row < 0 || row >= bounds.size()) return false;
  const double lo = bounds.at(row).toMap().value("maxZ").toDouble();
  if (++row == bounds.size()) return addObjectLayerRange(index, lo, lo + 2.);

  // GUI_ObjectList::add_layer_range_after_current fills a gap or splits
  // the adjacent range. Preserve the upper portion and its overrides.
  const auto next = bounds.at(row).toMap();
  const double start = next.value("minZ").toDouble();
  const double end = next.value("maxZ").toDouble();
  const auto limits = configViewModel_ ? configViewModel_->mergedConfigValues().value("min_layer_height") : QVariant{};
  const auto values = limits.canConvert<QVariantList>() ? limits.toList() : QVariantList{limits};
  const auto minimum = [&](int extruder) {
    const double value = values.value(std::max(0, extruder - 1), values.value(0)).toDouble();
    return value > 0. ? value : variableLayerHeightMinMm();
  };
  const double addedMin = minimum(0);
  if (start != lo)
    return start - lo >= addedMin - 1e-4 && addObjectLayerRange(index, lo, start);
  const double oldMin = minimum(layerRangeValue(index, row, "extruder").toInt());
  const double delta = end - start;
  if (delta < oldMin + addedMin - 1e-4) return false;
  const double middle = addedMin > delta * .5 ? end - addedMin : start + std::max(oldMin, delta * .5);
  return addObjectLayerRange(index, lo, middle);
}

bool EditorViewModel::editObjectLayerRange(int index, int row, double lo, double hi)
{
  return changeLayerRanges(index, [&] {
    return projectService_->editObjectLayerRange(index, row, lo, hi);
  });
}

bool EditorViewModel::removeObjectLayerRange(int index, int row)
{
  return changeLayerRanges(index, [&] { return projectService_->removeObjectLayerRange(index, row); });
}

bool EditorViewModel::setLayerRangeValue(int index, int row, const QString &key, const QVariant &value)
{
  return changeLayerRanges(index, [&] { return projectService_->setLayerRangeValue(index, row, key, value); });
}

QString EditorViewModel::plateName(int i) const
{
  if (!projectService_)
    return {};
  const QStringList names = projectService_->plateNames();
  return (i >= 0 && i < names.size()) ? names[i] : QString{};
}

int EditorViewModel::plateObjectCount(int i) const
{
  return projectService_ ? projectService_->plateObjectCount(i) : 0;
}

int EditorViewModel::objectPlateIndex(int i) const
{
  if (!projectService_)
    return -1;

  const int sourceIndex = mapFilteredToSourceIndex(i);
  if (sourceIndex < 0)
    return -1;

  return projectService_->plateIndexForObject(sourceIndex);
}

QString EditorViewModel::objectPlateName(int i) const
{
  if (!projectService_)
    return QString{};

  return plateName(objectPlateIndex(i));
}

bool EditorViewModel::setCurrentPlateIndex(int i)
{
  // B1 (upstream BackgroundSlicingProcess::can_switch_print,
  // BackgroundSlicingProcess.cpp:140-155): refuse plate switches while a slice
  // is RUNNING. This is the single QML entry point; the programmatic
  // ProjectService::setCurrentPlateIndex call sites stay unguarded so
  // mid/post-slice flows keep working.
  if (sliceService_ && !sliceService_->canSwitchPlate())
  {
    statusText_ = QStringLiteral("当前切片任务进行中，无法切换平板");
    emit stateChanged();
    return false;
  }
  const bool ok = projectService_->setCurrentPlateIndex(i);
  if (!ok)
    return false;

  ensureValidObjectSelection(true);
  // S3: plate context is not topology -- the mesh blob and per-batch tables
  // are plate-independent (all-objects), and the viewport re-parses through
  // the activePlateObjectIndices generation bump on the stateChanged emit.
  // S1: the service setCurrentPlateIndex emits plateSelectionChanged (the
  // relay fans plate/selection clusters + the narrow switch signal); the
  // local emission stays for the transition umbrella.
  emit stateChanged();
  return true;
}

void EditorViewModel::setShowAllObjects(bool showAll)
{
  if (m_showAllObjects == showAll)
    return;
  m_showAllObjects = showAll;

  ensureValidObjectSelection(true);
  // S3: the show-all toggle is a UI-side object-list filter -- neither the
  // mesh blob nor the per-batch tables nor the viewport active set depend on
  // it; refreshMeshCacheAndFitHint is topology-only by contract.
  // S1: ensureValidObjectSelection may silently re-point the selection -- the
  // cluster fan-out keeps the transform readouts tracking the new selection.
  emitSelectionClusterChanged();
}

void EditorViewModel::setObjectOrganizeMode(int mode)
{
  const int normalizedMode = mode == 1 ? 1 : 0;
  if (m_objectOrganizeMode == normalizedMode)
    return;

  m_objectOrganizeMode = normalizedMode;
  ensureValidObjectSelection(true);
  // S1: see setShowAllObjects -- the silent selection revalidation rides the
  // selection cluster so the transform panel tracks it.
  emitSelectionClusterChanged();
}

bool EditorViewModel::addPlate()
{
  if (!canAddPlate())
    return false;
  // v5.16 (UNDO-03): plate ops enter the undo stack. The BEFORE snapshot is
  // captured here (upstream truth: "add partplate" takes a whole-model
  // snapshot, PartPlate.cpp:7060); setAfterState + push happen post-success.
  PlateCommand *cmd = m_undoManager
      ? new PlateCommand(PlateCommand::AddPlate, projectService_, this)
      : nullptr;
  const int oldColumns = projectService_->plateCols();
  if (projectService_->addPlate())
  {
    if (cmd)
    {
      cmd->setAfterState();
      m_undoManager->push(cmd);
    }
    rebuildObjectEntriesFromService();
    if (oldColumns != projectService_->plateCols())
      refreshMeshCacheAndFitHint();
    emit stateChanged();
    return true;
  }
  delete cmd;
  return false;
}

bool EditorViewModel::canAddPlate() const
{
  return projectService_ && plateCount() < maxPlateCount();
}

bool EditorViewModel::deletePlate(int plateIndex)
{
  if (!canDeletePlate(plateIndex))
    return false;
  // Deleted members are parked off-grid and remain in the document.
  PlateCommand *cmd = m_undoManager
      ? new PlateCommand(PlateCommand::DeletePlate, projectService_, this)
      : nullptr;
  if (projectService_->deletePlate(plateIndex))
  {
    if (cmd)
    {
      cmd->setAfterState();
      m_undoManager->push(cmd);
    }
    invalidateAllSliceResults();
    rebuildObjectEntriesFromService();
    // R-P1.I: the service may switch the current plate internally; without a
    // mesh refresh the viewport kept rendering the DELETED plate's meshes
    // (setCurrentPlateIndex() refreshes -- this path must too). Also revalidate
    // the selection, which can point past the remaining objects.
    ensureValidObjectSelection(true);
    refreshMeshCacheAndFitHint();
    // S1: a delete can renumber plates and switch the current one -- the
    // narrow switch signal rides with the topology fanout.
    emit currentPlateIndexChanged();
    emitSceneTopologyClusterChanged();
    return true;
  }
  delete cmd;
  return false;
}
