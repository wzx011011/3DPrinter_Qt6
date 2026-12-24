#include "core/model/PlateDock.h"
#include "core/viewmodels/editor/EditorViewModelInternal.h"
#include "core/services/CadParametricService.h"
#include "core/services/project/MeshExport.h"
#include "core/util/LocalPath.h"

#include <QFutureWatcher>
#include <QPointer>

using namespace OWzx::EditorInternal;
bool EditorViewModel::canDeletePlate(int plateIndex) const
{
  return projectService_ && plateIndex >= 0 && plateIndex < plateCount() && plateCount() > 1;
}

void EditorViewModel::selectAllOnPlate(int plateIndex)
{
  if (!projectService_)
    return;
  const QList<int> objs = projectService_->plateObjectIndices(plateIndex);
  m_selectedSourceIndices.clear();
  m_primarySelectedSourceIndex = -1;
  for (int objIdx : objs)
    m_selectedSourceIndices.insert(objIdx);
  if (!objs.isEmpty())
    m_primarySelectedSourceIndex = objs.first();
  // S1: selection edits fan the transform cluster too -- the
  // manipulation panel re-reads the new selection's transform.
  emitSelectionClusterChanged();
}

void EditorViewModel::removeAllOnPlate(int plateIndex)
{
  if (!projectService_ || projectService_->plateObjectCount(plateIndex) == 0)
    return;
  if (m_undoManager) {
    auto cmd = std::make_unique<PlateCommand>(PlateCommand::ClearPlate, projectService_, this);
    if (!cmd->clearPlate(plateIndex)) return;
    cmd->setAfterState();
    m_undoManager->push(cmd.release());
  } else if (!projectService_->removeAllOnPlate(plateIndex)) {
    return;
  }
  invalidateSliceResultsForPlate(plateIndex);
  m_selectedSourceIndices.clear();
  m_primarySelectedSourceIndex = -1;
  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  emitSelectionClusterChanged();
  emit stateChanged();
}

bool EditorViewModel::renamePlate(int plateIndex, const QString &newName)
{
  if (!projectService_)
    return false;
  return projectService_->renamePlate(plateIndex, newName);
}

bool EditorViewModel::isPlateLocked(int plateIndex) const
{
  if (!projectService_)
    return false;
  return projectService_->isPlateLocked(plateIndex);
}

void EditorViewModel::togglePlateLocked(int plateIndex)
{
  if (!projectService_)
    return;
  // v5.16 (UNDO-03): lock flips enter the undo stack (upstream "lock
  // partplate", PartPlate.cpp:13993).
  const bool current = projectService_->isPlateLocked(plateIndex);
  PlateCommand *cmd = m_undoManager
      ? new PlateCommand(PlateCommand::LockPlate, projectService_, this)
      : nullptr;
  if (projectService_->setPlateLocked(plateIndex, !current))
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
  invalidateSliceResultsForPlate(plateIndex);
  emit stateChanged();
}

// ── v3.0 Phase 17: plate lifecycle completion (PLATE-03/04/05) ──

bool EditorViewModel::clonePlate(int sourceIndex)
{
  if (!projectService_)
    return false;
  // PlateCommand retains only the clone objects while they are absent.
  PlateCommand *cmd = m_undoManager
      ? new PlateCommand(PlateCommand::ClonePlate, projectService_, this)
      : nullptr;
  const bool ok = projectService_->clonePlate(sourceIndex);
  if (ok) {
    if (cmd)
    {
      cmd->setAfterState();
      m_undoManager->push(cmd);
    }
    rebuildObjectEntriesFromService();
    refreshMeshCacheAndFitHint();
    invalidateAllSliceResults();
    emit stateChanged();
  }
  else
  {
    delete cmd;
  }
  return ok;
}

bool EditorViewModel::movePlate(int oldIndex, int newIndex)
{
  if (!projectService_)
    return false;
  // v5.16 (UNDO-03): reorder enters the undo stack (upstream "move plate",
  // PartPlate.cpp:14033); undo swaps the before/after plate-list snapshots.
  PlateCommand *cmd = m_undoManager
      ? new PlateCommand(PlateCommand::MovePlate, projectService_, this)
      : nullptr;
  const bool ok = projectService_->movePlate(oldIndex, newIndex);
  if (ok) {
    if (cmd)
    {
      cmd->setAfterState();
      m_undoManager->push(cmd);
    }
    invalidateAllSliceResults();
    // A reorder reflows the member objects onto their new plate slots, so
    // the resident mesh blob (which freezes the plate-normalization shift) and
    // the per-batch tables must be re-paired with the transform channel --
    // exactly what the undo path (rebuildAndNotify) already does. Without it
    // the viewport kept the pre-move blob next to post-move transforms: the
    // moved plate's objects rendered off their plate and the canvas turned
    // the out-of-bed red.
    rebuildObjectEntriesFromService();
    refreshMeshCacheAndFitHint();
    emit stateChanged();
  }
  else
  {
    delete cmd;
  }
  return ok;
}

bool EditorViewModel::setPlatePrintable(int plateIndex, bool printable)
{
  if (!projectService_)
    return false;
  // v5.16 (UNDO-03): printable flips enter the undo stack (part of the
  // plate-op snapshot coverage; the service-side per-plate flag is scalar
  // state carried inside the plate-list snapshot).
  PlateCommand *cmd = m_undoManager
      ? new PlateCommand(PlateCommand::SetPrintable, projectService_, this)
      : nullptr;
  const bool ok = projectService_->setPlatePrintable(plateIndex, printable);
  if (ok) {
    if (cmd)
    {
      cmd->setAfterState();
      m_undoManager->push(cmd);
    }
    invalidateSliceResultsForPlate(plateIndex);
    emit stateChanged();
  }
  else
  {
    delete cmd;
  }
  return ok;
}

bool EditorViewModel::isPlatePrintable(int plateIndex) const
{
  return projectService_ ? projectService_->isPlatePrintable(plateIndex) : false;
}

int EditorViewModel::contextPlateObjectCount() const
{
  if (!projectService_ || m_contextPlateIndex < 0
      || m_contextPlateIndex >= projectService_->plateCount())
    return 0;
  return projectService_->plateObjectIndices(m_contextPlateIndex).size();
}

bool EditorViewModel::hasAnyModelObjects() const
{
  return projectService_ && projectService_->modelCount() > 0;
}

// Phase 110 (FMAP-03): mode-only write path for the FilamentGroupPopup.
// Delegates to ProjectService::setPlateFilamentMapMode; the clamp at
// PartPlate::setFilamentMapMode(int) (R-02 / FP-04) guards the int boundary.
bool EditorViewModel::setPlateFilamentMapMode(int plateIndex, int mode)
{
  if (!projectService_)
    return false;
  const bool ok = projectService_->setPlateFilamentMapMode(plateIndex, mode);
  if (ok) {
    invalidateSliceResultsForPlate(plateIndex);
    emit stateChanged();
  }
  return ok;
}

int EditorViewModel::plateFilamentMapMode(int plateIndex) const
{
  return projectService_ ? projectService_->plateFilamentMapMode(plateIndex)
                         : int(OWzx::FilamentMapMode::fmmAutoForFlush);
}

// ── Multi-nozzle batch A: per-plate nozzle/volume filament maps ────────────
// (PlateFilamentMapCommand lives in EditorViewModelInternal.h — both this TU
// and EditorMultiNozzleSurface.cpp push it.)

bool EditorViewModel::setPlateFilamentNozzleMap(int plateIndex, const QList<int> &maps)
{
  if (!projectService_)
    return false;
  const QList<int> before = projectService_->plateFilamentNozzleMap(plateIndex);
  const QList<int> after = maps;
  if (!projectService_->setPlateFilamentNozzleMap(plateIndex, after))
    return false;
  if (m_undoManager)
  {
    const QPointer<ProjectService> project(projectService_);
    m_undoManager->push(new PlateFilamentMapCommand(
        QObject::tr("修改喷头映射"),
        [project, plateIndex, before, after](bool forward) {
          if (!project)
            return;
          project->setPlateFilamentNozzleMap(plateIndex, forward ? after : before);
        }));
  }
  invalidateSliceResultsForPlate(plateIndex);
  emit stateChanged();
  return true;
}

bool EditorViewModel::setPlateFilamentVolumeMap(int plateIndex, const QList<int> &maps)
{
  if (!projectService_)
    return false;
  const QList<int> before = projectService_->plateFilamentVolumeMap(plateIndex);
  const QList<int> after = maps;
  if (!projectService_->setPlateFilamentVolumeMap(plateIndex, after))
    return false;
  if (m_undoManager)
  {
    const QPointer<ProjectService> project(projectService_);
    m_undoManager->push(new PlateFilamentMapCommand(
        QObject::tr("修改喷头流量类型映射"),
        [project, plateIndex, before, after](bool forward) {
          if (!project)
            return;
          project->setPlateFilamentVolumeMap(plateIndex, forward ? after : before);
        }));
  }
  invalidateSliceResultsForPlate(plateIndex);
  emit stateChanged();
  return true;
}

QList<int> EditorViewModel::plateFilamentNozzleMap(int plateIndex) const
{
  return projectService_ ? projectService_->plateFilamentNozzleMap(plateIndex)
                         : QList<int>();
}

QList<int> EditorViewModel::plateFilamentVolumeMap(int plateIndex) const
{
  return projectService_ ? projectService_->plateFilamentVolumeMap(plateIndex)
                         : QList<int>();
}

bool EditorViewModel::multiNozzleProfileActive() const
{
  if (!configViewModel_)
    return false;
  return OWzx::MultiNozzleService::isMultiNozzle(multiNozzleProfileFromConfig());
}

OWzx::MultiNozzleProfile EditorViewModel::multiNozzleProfileFromConfig() const
{
  // Resolve the printer capabilities through the same full-config resolution
  // SliceService uses (SliceConfigBuilder::makeResolvedPlateConfig with no
  // plate override = the merged preset resolution), then read the nozzle
  // inventory from it. An unresolvable config degrades to the single-Standard
  // default profile (multiNozzle=false).
  if (!configViewModel_)
    return {};
  try
  {
    const Slic3r::DynamicPrintConfig resolved =
        OWzx::SliceConfigBuilder::makeResolvedPlateConfig(
            configViewModel_->mergedConfigValues(), nullptr);
    return OWzx::MultiNozzleService::profileFromConfig(resolved);
  }
  catch (...)
  {
    return {};
  }
}

bool EditorViewModel::autoAssignPlateFilaments(int plateIndex)
{
  if (!projectService_ || !configViewModel_)
    return false;
  const OWzx::MultiNozzleProfile profile = multiNozzleProfileFromConfig();
  const int filamentCount = configViewModel_->filamentSlotCount();
  if (filamentCount <= 0)
    return false;

  const std::vector<OWzx::FilamentRequirement> requirements =
      projectService_->filamentRequirementsForPlate(plateIndex);
  const std::vector<int> extruderMap =
      OWzx::MultiNozzleService::autoAssignExtruderMap(profile, requirements,
                                                      filamentCount);
  if (extruderMap.empty())
  {
    statusText_ = tr("自动分配失败：部分耗材没有任何喷头可达");
    emit stateChanged();
    return false;
  }
  const std::vector<int> volumeMap =
      OWzx::MultiNozzleService::autoAssignVolumeMap(profile, extruderMap);
  const std::vector<int> nozzleMap =
      OWzx::MultiNozzleService::autoAssignNozzleMap(profile, extruderMap, volumeMap);

  // One undoable step for the three maps (before-lists restore verbatim).
  const QList<int> beforeMaps = projectService_->plateFilamentMaps(plateIndex);
  const QList<int> beforeNozzle = projectService_->plateFilamentNozzleMap(plateIndex);
  const QList<int> beforeVolume = projectService_->plateFilamentVolumeMap(plateIndex);
  const QList<int> afterMaps(extruderMap.cbegin(), extruderMap.cend());
  const QList<int> afterNozzle(nozzleMap.cbegin(), nozzleMap.cend());
  const QList<int> afterVolume(volumeMap.cbegin(), volumeMap.cend());

  // Keep the plate's current mode; only the three maps change (upstream
  // write-back semantics: the grouping engine rewrites the maps, the mode
  // stays the user's choice).
  const int currentMode = projectService_->plateFilamentMapMode(plateIndex);
  bool ok = projectService_->setPlateFilamentMap(plateIndex, currentMode, afterMaps);
  ok = projectService_->setPlateFilamentNozzleMap(plateIndex, afterNozzle) && ok;
  ok = projectService_->setPlateFilamentVolumeMap(plateIndex, afterVolume) && ok;
  if (!ok)
    return false;
  if (m_undoManager)
  {
    const QPointer<ProjectService> project(projectService_);
    m_undoManager->push(new PlateFilamentMapCommand(
        tr("自动分配喷头"),
        [project, plateIndex, currentMode, beforeMaps, beforeNozzle, beforeVolume,
         afterMaps, afterNozzle, afterVolume](bool forward) {
          if (!project)
            return;
          project->setPlateFilamentMap(plateIndex, currentMode,
                                       forward ? afterMaps : beforeMaps);
          project->setPlateFilamentNozzleMap(plateIndex,
                                             forward ? afterNozzle : beforeNozzle);
          project->setPlateFilamentVolumeMap(plateIndex,
                                             forward ? afterVolume : beforeVolume);
        }));
  }
  statusText_ = tr("已按喷头能力自动分配耗材映射");
  invalidateSliceResultsForPlate(plateIndex);
  // The LeftSidebar badges mirror the new extruder assignment.
  refreshImexParallelZones();
  emit stateChanged();
  return true;
}

QStringList EditorViewModel::validatePlateFilamentAssignment(int plateIndex) const
{
  if (!projectService_ || !configViewModel_)
    return {};
  const OWzx::MultiNozzleProfile profile = multiNozzleProfileFromConfig();
  const QList<int> extruderMap = resolvedPlateExtruders(plateIndex);
  const QList<int> nozzleMap = projectService_->plateFilamentNozzleMap(plateIndex);
  const QList<int> volumeMap = projectService_->plateFilamentVolumeMap(plateIndex);
  return OWzx::MultiNozzleService::validateAssignment(
      profile,
      std::vector<int>(extruderMap.cbegin(), extruderMap.cend()),
      std::vector<int>(nozzleMap.cbegin(), nozzleMap.cend()),
      std::vector<int>(volumeMap.cbegin(), volumeMap.cend()),
      projectService_->filamentRequirementsForPlate(plateIndex));
}

// ── U02 (FGATE): FilamentGroupPopup behavior cluster ────────────────────────

int EditorViewModel::resolvedFilamentMapMode() const
{
  return resolvedPlateFilamentMapMode(currentPlateIndex());
}

int EditorViewModel::resolvedPlateFilamentMapMode(int plateIndex) const
{
  // PartPlate::get_real_filament_map_mode: a concrete
  // per-plate mode returns as-is; the per-plate inherit sentinel (value 4)
  // resolves against the global filament_map_mode. The merged preset config
  // (ConfigViewModel::mergedConfigValues) is the fork's preset_bundle
  // full_config analog; when it carries no key the upstream default
  // AutoForFlush is returned (PrintConfig.cpp:2509).
  const int plateMode = plateFilamentMapMode(plateIndex);
  if (plateMode != int(OWzx::FilamentMapMode::fmmDefault))
    return plateMode;
  if (configViewModel_) {
    const QVariant global = configViewModel_->mergedConfigValues()
        .value(QStringLiteral("filament_map_mode"));
    bool ok = false;
    const int globalMode = global.toInt(&ok);
    // Any CONCRETE global mode resolves (upstream returns the global value
    // verbatim); fmmDefault(4) is the inherit sentinel and must not leak,
    // so the bound is fmmNozzleManual(3).
    if (ok && globalMode >= int(OWzx::FilamentMapMode::fmmAutoForFlush)
            && globalMode <= int(OWzx::FilamentMapMode::fmmNozzleManual))
      return globalMode;
  }
  return int(OWzx::FilamentMapMode::fmmAutoForFlush);
}

bool EditorViewModel::machineSyncReady() const { return m_machineSyncReady; }
void EditorViewModel::setMachineSyncReady(bool on)
{
  if (m_machineSyncReady == on)
    return;
  m_machineSyncReady = on;
  emit machineSyncReadyChanged();
}

bool EditorViewModel::multiNozzleConfigured() const
{
  // should_pop_up (FilamentGroupPopup.cpp:16-23): true when the printer
  // config's nozzle_diameter holds more than one entry. The merged preset
  // config is the fork's full_config analog; the mock presets serialize a
  // single "0.4" scalar, so the honest current answer is false (upstream
  // single-nozzle printers never pop the group popup either).
  if (!configViewModel_)
    return false;
  const QVariant raw = configViewModel_->mergedConfigValues()
      .value(QStringLiteral("nozzle_diameter"));
  if (!raw.isValid())
    return false;
  if (raw.typeId() == QMetaType::QVariantList)
    return raw.toList().size() > 1;
  const QStringList parts = raw.toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
  return parts.size() > 1;
}

bool EditorViewModel::isPlateSliced(int plateIndex) const
{
  // Rail refreshes must not stat a file for every plate. The export and
  // preview actions also check file availability via hasPlateResult().
  return sliceService_ && sliceService_->plateResultSource(plateIndex) != int(SliceService::ResultSource::None);
}

namespace {
QList<QPair<int, int>> wholeObjectInstances(const ProjectService *project, const QList<int> &sources)
{
  QList<QPair<int, int>> rows;
  if (!project) return rows;
  for (int source : sources) {
    if (source < 0 || source >= project->modelCount()) return {};
    const int count = project->objectInstanceCount(source);
    if (count <= 0) return {};
    for (int row = 0; row < count; ++row)
      rows.append({source, row});
  }
  return rows;
}
}

QList<QPair<int, int>> EditorViewModel::selectedPlateMoveInstances() const
{
  if (hasSelectedVolume()) return {};
  if (m_selectedInstanceKeysSet.isEmpty())
    return wholeObjectInstances(projectService_, m_selectedSourceIndices.values());
  QList<QPair<int, int>> rows;
  for (const auto &target : resolveGizmoMoveTargets())
    rows.append({target.sourceIndex, target.instanceIndex});
  return rows;
}

bool EditorViewModel::moveSelectedObjectToPlate(int targetPlateIndex)
{
  return canMoveSelectionToPlate(targetPlateIndex)
      && transferInstancesToPlate(selectedPlateMoveInstances(), targetPlateIndex);
}

bool EditorViewModel::canMoveSelectionToPlate(int targetPlateIndex) const
{
  if (!projectService_ || !projectService_->isPlatePrintable(targetPlateIndex)
      || projectService_->isPlateLocked(targetPlateIndex))
    return false;
  const auto *plates = projectService_->plateListConst();
  bool movable = false;
  for (const auto &[source, row] : selectedPlateMoveInstances()) {
    const int from = plates->findInstance(source, row);
    if (from == targetPlateIndex) continue;
    if (from >= 0 && (projectService_->isPlateLocked(from) || !projectService_->isPlatePrintable(from)))
      return false;
    movable = true;
  }
  return movable;
}

bool EditorViewModel::moveObjectsToPlate(const QList<int> &sourceIndices, int targetPlateIndex)
{
  return transferInstancesToPlate(wholeObjectInstances(projectService_, sourceIndices), targetPlateIndex);
}

bool EditorViewModel::transferInstancesToPlate(const QList<QPair<int, int>> &instances, int targetPlateIndex)
{
  if (!projectService_ || instances.isEmpty()) return false;
  auto command = m_undoManager
      ? std::make_unique<PlateCommand>(PlateCommand::MovePlate, projectService_, this)
      : nullptr;
  QSet<int> affected;
  if (!projectService_->relocateInstancesToPlate(instances, targetPlateIndex, affected))
    return false;
  if (affected.isEmpty()) return true;
  if (command) {
    command->setText(tr("Move objects"));
    command->setAfterState();
    m_undoManager->push(command.release());
  }
  invalidateSliceResultsForPlates(affected.values());
  rebuildObjectEntriesFromService();
  ensureValidObjectSelection(true);
  emit transformChanged();
  emit stateChanged();
  return true;
}

bool EditorViewModel::renameObject(int sourceIndex, const QString &newName)
{
  if (!projectService_ || sourceIndex < 0)
    return false;

  // Upstream rename_item rejects empty input by cancelling the edit
  // (GUI_ObjectList.cpp:6089-6090) and warning on the illegal-filename set
  // (:6092-6095, Plater::has_illegal_filename_characters Plater.cpp:290-298).
  if (newName.isEmpty())
    return false;
  static const QString kIllegalChars = QStringLiteral("<>:/\\|?*\"");
  for (const QChar &c : newName)
  {
    if (kIllegalChars.contains(c))
    {
      statusText_ = tr("名称含非法字符：<>:/\\|?*\"");
      emit stateChanged();
      return false;
    }
  }

  const QString oldName = projectService_->objectNames().value(sourceIndex);
  if (oldName == newName)
    return true;

  projectService_->renameObject(sourceIndex, newName);

  if (m_undoManager)
    m_undoManager->push(new RenameCommand(sourceIndex, oldName, newName, projectService_));

  emit stateChanged();
  return true;
}

bool EditorViewModel::moveObject(int fromSourceIndex, int toSourceIndex)
{
  if (!projectService_ || fromSourceIndex < 0 || toSourceIndex < 0)
    return false;

  // Upstream can_drop confines object drags to one plate
  // (GUI_ObjectList.cpp:1920-1930: from_plate != to_plate -> reject).
  if (projectService_->plateIndexForObject(fromSourceIndex) !=
      projectService_->plateIndexForObject(toSourceIndex))
    return false;
  if (fromSourceIndex == toSourceIndex)
    return true;

  // X6 root-fix: the pre-X6 stub forwarded to the service without undo and
  // without any refresh -- a reorder silently desynced the mesh blob, the
  // object entry cache and the undo history. Upstream OnDrop takes the
  // "Object order changed" snapshot before swapping
  // (GUI_ObjectList.cpp:2005-2035); the Qt equivalent is MoveObjectCommand
  // (its undo/redo walk the same adjacent-step chain back and forth -- see
  // UndoCommands.cpp walkObjectOrder for why steps must be adjacent) plus
  // the same refresh sequence deleteObject uses (rebuild entries + mesh blob
  // + selection revalidation).
  auto *cmd = m_undoManager ? new MoveObjectCommand(fromSourceIndex, toSourceIndex,
                                                    projectService_)
                            : nullptr;
  bool moved = true;
  {
    // Pre-apply as adjacent steps: a single service moveObject(from,to) with
    // |from-to|>1 would reorder model_ (adjacent walk) differently from the
    // parallel arrays (single swap).
    const int delta = fromSourceIndex < toSourceIndex ? 1 : -1;
    for (int id = fromSourceIndex; id != toSourceIndex && moved; id += delta)
      moved = projectService_->moveObject(id, id + delta);
  }
  if (!moved)
  {
    delete cmd;
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }

  if (m_undoManager && cmd)
    m_undoManager->push(cmd);

  rebuildObjectEntriesFromService();
  ensureValidObjectSelection(true);
  refreshMeshCacheAndFitHint();
  statusText_ = tr("已调整对象顺序");
  emitSceneTopologyClusterChanged();
  return true;
}

bool EditorViewModel::toggleObjectPrintableAt(int sourceIndex)
{
  if (!projectService_ || sourceIndex < 0 ||
      sourceIndex >= projectService_->objectNames().size())
    return false;

  // Upstream colPrint click: flip the clicked row's printable flag
  // (GUI_ObjectList.cpp:6826-6828 -- printable =
  // !object(obj_idx)->instances[inst_idx]->printable). The object-level write
  // fans out to every instance of the object (setObjectPrintable), which is
  // the itObject branch of the upstream toggle (:6850-6852).
  const bool current = projectService_->objectPrintable(sourceIndex);
  const bool target = !current;
  const int plateIndex = projectService_->plateIndexForObject(sourceIndex);
  if (!projectService_->setObjectPrintable(sourceIndex, target))
  {
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }

  // Same undo surface as the selection-wide path (P16.8): PrintableCommand,
  // instanceIndex -1 = whole object (UndoCommands.h PrintableCommand).
  if (m_undoManager)
    m_undoManager->push(new PrintableCommand(sourceIndex, -1, current, target,
                                             projectService_));

  if (plateIndex >= 0)
    invalidateSliceResultsForPlate(plateIndex);
  emit stateChanged();
  return true;
}

bool EditorViewModel::objectSelectedBySource(int sourceIndex) const
{
  return sourceIndex >= 0 && m_selectedSourceIndices.contains(sourceIndex);
}

int EditorViewModel::plateBedType(int plateIndex) const
{
  return projectService_ ? projectService_->plateBedType(plateIndex) : 0;
}

bool EditorViewModel::setPlateBedType(int plateIndex, int bedType)
{
  if (!projectService_)
    return false;
  bool ok = projectService_->setPlateBedType(plateIndex, bedType);
  if (ok) {
    invalidateSliceResultsForPlate(plateIndex);
    emit stateChanged();
  }
  return ok;
}

int EditorViewModel::platePrintSequence(int plateIndex) const
{
  return projectService_ ? projectService_->platePrintSequence(plateIndex) : 0;
}

int EditorViewModel::resolvedPlatePrintSequence(int plateIndex) const
{
  const int plateSequence = platePrintSequence(plateIndex);
  if (plateSequence != 0 || !configViewModel_)
    return plateSequence;

  // PartPlate::get_real_print_seq resolves ByDefault through the active print preset.
  const QVariant globalSequence = configViewModel_->mergedConfigValues().value(
      QStringLiteral("print_sequence"));
  // PrintSequence is ByLayer=0, ByObject=1, ByDefault=2 upstream, while
  // the Prepare controls expose ByDefault=0, ByLayer=1, ByObject=2.
  switch (globalSequence.toInt())
  {
  case 0:
    return 1;
  case 1:
    return 2;
  default:
    return 0;
  }
}

bool EditorViewModel::setPlatePrintSequence(int plateIndex, int seq)
{
  if (!projectService_)
    return false;
  const int previous = resolvedPlatePrintSequence(plateIndex);
  const bool ok = projectService_->setPlatePrintSequence(plateIndex, seq);
  if (ok) {
    if (previous != resolvedPlatePrintSequence(plateIndex))
      invalidateSliceResultsForPlate(plateIndex);
    emit stateChanged();
  }
  return ok;
}

int EditorViewModel::plateSpiralMode(int plateIndex) const
{
  return projectService_ ? projectService_->plateSpiralMode(plateIndex) : 0;
}

bool EditorViewModel::setPlateSpiralMode(int plateIndex, int mode)
{
  if (!projectService_)
    return false;
  bool ok = projectService_->setPlateSpiralMode(plateIndex, mode);
  if (ok) {
    invalidateSliceResultsForPlate(plateIndex);
    emit stateChanged();
  }
  return ok;
}

bool EditorViewModel::plateHasCustomSettings(int plateIndex) const
{
  if (!projectService_)
    return false;
  // Upstream has_plate_settings (PartPlate.cpp:1216): the plate counts as
  // customized when any of bed type, print sequence, first/other-layer
  // filament sequences, or spiral mode left its default. Qt sentinels:
  // bedType 0 = btDefault, printSequence 0 = ByDefault, seq choices
  // 0 = Auto, spiralMode 0 = off.
  return projectService_->plateBedType(plateIndex) != 0
      || projectService_->platePrintSequence(plateIndex) != 0
      || projectService_->plateFirstLayerSeqChoice(plateIndex) != 0
      || projectService_->plateOtherLayersSeqChoice(plateIndex) != 0
      || projectService_->plateSpiralMode(plateIndex) != 0;
}

// ── 首层耗材顺序（对齐上游 first_layer_print_sequence）──

int EditorViewModel::plateFirstLayerSeqChoice(int plateIndex) const
{
  return projectService_ ? projectService_->plateFirstLayerSeqChoice(plateIndex) : 0;
}

bool EditorViewModel::setPlateFirstLayerSeqChoice(int plateIndex, int choice)
{
  if (!projectService_)
    return false;
  bool ok = projectService_->setPlateFirstLayerSeqChoice(plateIndex, choice);
  if (ok) {
    invalidateSliceResultsForPlate(plateIndex);
    emit stateChanged();
  }
  return ok;
}

QVariantList EditorViewModel::plateFirstLayerSeqOrder(int plateIndex) const
{
  return projectService_ ? projectService_->plateFirstLayerSeqOrder(plateIndex) : QVariantList();
}

bool EditorViewModel::setPlateFirstLayerSeqOrder(int plateIndex, const QVariantList &order)
{
  if (!projectService_)
    return false;
  bool ok = projectService_->setPlateFirstLayerSeqOrder(plateIndex, order);
  if (ok) {
    invalidateSliceResultsForPlate(plateIndex);
    emit stateChanged();
  }
  return ok;
}

// ── 其他层耗材顺序（对齐上游 other_layers_print_sequence）──

int EditorViewModel::plateOtherLayersSeqChoice(int plateIndex) const
{
  return projectService_ ? projectService_->plateOtherLayersSeqChoice(plateIndex) : 0;
}

bool EditorViewModel::setPlateOtherLayersSeqChoice(int plateIndex, int choice)
{
  if (!projectService_)
    return false;
  bool ok = projectService_->setPlateOtherLayersSeqChoice(plateIndex, choice);
  if (ok) {
    invalidateSliceResultsForPlate(plateIndex);
    emit stateChanged();
  }
  return ok;
}

int EditorViewModel::plateOtherLayersSeqCount(int plateIndex) const
{
  return projectService_ ? projectService_->plateOtherLayersSeqCount(plateIndex) : 0;
}

int EditorViewModel::plateOtherLayersSeqBegin(int plateIndex, int entryIndex) const
{
  return projectService_ ? projectService_->plateOtherLayersSeqBegin(plateIndex, entryIndex) : 2;
}

int EditorViewModel::plateOtherLayersSeqEnd(int plateIndex, int entryIndex) const
{
  return projectService_ ? projectService_->plateOtherLayersSeqEnd(plateIndex, entryIndex) : 100;
}

QVariantList EditorViewModel::plateOtherLayersSeqOrder(int plateIndex, int entryIndex) const
{
  return projectService_ ? projectService_->plateOtherLayersSeqOrder(plateIndex, entryIndex) : QVariantList();
}

bool EditorViewModel::addPlateOtherLayersSeqEntry(int plateIndex, int beginLayer, int endLayer)
{
  if (!projectService_)
    return false;
  bool ok = projectService_->addPlateOtherLayersSeqEntry(plateIndex, beginLayer, endLayer);
  if (ok) {
    invalidateSliceResultsForPlate(plateIndex);
    emit stateChanged();
  }
  return ok;
}

bool EditorViewModel::removePlateOtherLayersSeqEntry(int plateIndex, int entryIndex)
{
  if (!projectService_)
    return false;
  bool ok = projectService_->removePlateOtherLayersSeqEntry(plateIndex, entryIndex);
  if (ok) {
    invalidateSliceResultsForPlate(plateIndex);
    emit stateChanged();
  }
  return ok;
}

bool EditorViewModel::setPlateOtherLayersSeqRange(int plateIndex, int entryIndex, int beginLayer, int endLayer)
{
  if (!projectService_)
    return false;
  bool ok = projectService_->setPlateOtherLayersSeqRange(plateIndex, entryIndex, beginLayer, endLayer);
  if (ok) {
    invalidateSliceResultsForPlate(plateIndex);
    emit stateChanged();
  }
  return ok;
}

bool EditorViewModel::setPlateOtherLayersSeqOrder(int plateIndex, int entryIndex, const QVariantList &order)
{
  if (!projectService_)
    return false;
  bool ok = projectService_->setPlateOtherLayersSeqOrder(plateIndex, entryIndex, order);
  if (ok) {
    invalidateSliceResultsForPlate(plateIndex);
    emit stateChanged();
  }
  return ok;
}

int EditorViewModel::plateExtruderCount(int plateIndex) const
{
  return projectService_ ? projectService_->plateExtruderCount(plateIndex) : 1;
}

QString EditorViewModel::plateThumbnailBase64(int plateIndex) const
{
  return projectService_ ? projectService_->plateThumbnailBase64(plateIndex) : QString();
}

// Phase 156 (CLOS-03): runtime thumbnail WRITE proxy — forwards to
// ProjectService::setPlateThumbnailFromBase64. Called from PreparePage.qml's
// per-plate capture handler so non-current plates persist captured bytes into
// PartPlate::setThumbnail (the gap that forced Phase 151 to ship persisted-only).
bool EditorViewModel::setPlateThumbnailFromBase64(int plateIndex, const QString &base64)
{
  // S1: the service cache write emits nothing itself, so the VM owns the
  // cluster emission -- the property-ized currentPlateThumbnailBase64 /
  // plateIconStates bindings re-evaluate off this plateChanged (this is what
  // replaced PreparePage's dialog.closed/Connections compensation layers).
  // MP-THUMB: the write also bumps plateThumbnailRevision (the reactive
  // carrier the invokable-bound plate cards need -- plateThumbnailBase64()
  // has no QML property dependency of its own).
  if (!projectService_)
    return false;
  const bool ok = projectService_->setPlateThumbnailFromBase64(plateIndex, base64);
  if (ok) {
    ++m_plateThumbnailRevision;
    emit plateThumbnailsChanged();
    emitPlateClusterChanged();
  }
  return ok;
}

bool EditorViewModel::setPlatePickThumbnailFromBase64(int plateIndex, const QString &base64)
{
  // G-04 picking-cache variant -- existed only on ProjectService before S1;
  // PreparePage's variant=1 capture handler called this name on editorVm and
  // got a runtime TypeError on every delivery. MP-THUMB: bumps
  // plateThumbnailRevision like the main variant (the picking write changes
  // the thumbnail family a save persists, so cards re-query too).
  if (!projectService_)
    return false;
  const bool ok = projectService_->setPlatePickThumbnailFromBase64(plateIndex, base64);
  if (ok) {
    ++m_plateThumbnailRevision;
    emit plateThumbnailsChanged();
    emitPlateClusterChanged();
  }
  return ok;
}

void EditorViewModel::centerSelectedObjects()
{
  // P16.10: align the selection to the plate center like upstream
  // Selection::center (Selection.cpp:474-489): translate by
  // (plate_center - selection_bbox_center) on X/Y only — the height (Z) is
  // kept. The old Qt6 behavior reset positions to the origin, which is the
  // plate corner, not the plate center.
  if (!projectService_ || m_selectedSourceIndices.isEmpty())
    return;

  const QVariantMap box = projectService_->selectionWorldBoundingBox(m_selectedSourceIndices.values());
  if (box.isEmpty())
    return;

  const double srcX = 0.5 * (box.value(QStringLiteral("minX")).toDouble()
                             + box.value(QStringLiteral("maxX")).toDouble());
  const double srcZ = 0.5 * (box.value(QStringLiteral("minZ")).toDouble()
                             + box.value(QStringLiteral("maxZ")).toDouble());
  // Plate center origin = printable-area bbox center (upstream
  // PartPlate::get_center_origin, PartPlate.cpp:1881-1889), in GL coords
  // X/Z — same convention as scaleSelectionToFitBed. AXES-ROT: scene Z
  // negates the slic3r bed-center Y.
  const double dstX = double(bedOriginX() + bedWidth() * 0.5f);
  const double dstZ = -double(bedOriginY() + bedDepth() * 0.5f);
  const double dx = dstX - srcX;
  const double dz = dstZ - srcZ;
  if (std::abs(dx) < 1e-9 && std::abs(dz) < 1e-9)
    return;

  struct Before
  {
    int index;
    QVector3D position, rotation, scale;
  };
  QList<Before> before;
  before.reserve(m_selectedSourceIndices.size());
  for (const int index : m_selectedSourceIndices)
    before.append(Before{index, projectService_->objectPosition(index),
                         projectService_->objectRotation(index),
                         projectService_->objectScale(index)});

  for (const Before &entry : before)
  {
    const QVector3D pos = projectService_->objectPosition(entry.index);
    projectService_->setObjectPosition(entry.index,
                                       float(pos.x() + dx), pos.y(),
                                       float(pos.z() + dz));
  }

  // P16.8: Center undo (one snapshot per move, upstream takes a "Move
  // Object" snapshot in do_move).
  if (m_undoManager)
  {
    m_undoManager->beginMacro(tr("Center"));
    for (const Before &entry : before)
    {
      auto *cmd = new TransformCommand(entry.index, entry.position, entry.rotation,
                                       entry.scale, projectService_);
      cmd->setNewTransform(projectService_->objectPosition(entry.index),
                           projectService_->objectRotation(entry.index),
                           projectService_->objectScale(entry.index));
      m_undoManager->push(cmd);
    }
    m_undoManager->endMacro();
  }

  rebuildObjectEntriesFromService();
  // S3: centering is a pure translation transform -- the
  // meshBatchInstanceTransforms channel carries it; the refresh is
  // topology-only by contract.
  invalidateSliceResultsForCurrentPlate();
  emit stateChanged();
}

bool EditorViewModel::fillBedWithCopies()
{
  const int sourceIndex = selectedSourceObjectIndex();
  if (!projectService_ || sourceIndex < 0 || m_pendingArrange)
    return false;
  if (projectService_->objectInstanceCount(sourceIndex) < 1)
    return false;

  const QString printableArea = QStringLiteral("0,0,%1,0,%1,%2,0,%2")
      .arg(m_bedWidth).arg(m_bedDepth);
  // Upstream Plater::fill_bed_with_copies -> FillBedJob(false)
  // (FillBedJob.cpp:208-217): ONE packing run with the plate's other
  // objects fixed; every packed candidate becomes a NEW distinct ModelObject
  // (deep copy named "<name> <seq>" with the arranged transforms) instead
  // of an added instance of the template (that instance variant is the
  // CloneDialog Fill button's fillBedWithInstances).
  auto job = projectService_->prepareFillBedJob(sourceIndex, m_arrangeDistance,
                                                m_arrangeRotation, printableArea,
                                                arrangeWipeTowerContext(),
                                                /*fillWithObjects=*/true);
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
  pending->fillWithObjects = true;
  pending->fillObjectIndex = sourceIndex;
  // The undo must delete exactly the added objects (instance-count
  // bookkeeping cannot remove objects), so the whole mutation rides a
  // single whole-scene snapshot command: the before-state is captured here
  // (pre-dispatch, state untouched) and the after-state once the apply
  // verifies. A stale/failed apply discards the command.
  pending->sceneCmd = m_undoManager
      ? new SceneSnapshotCommand(tr("Fill bed with copies"), projectService_)
      : nullptr;
  return dispatchArrangeJob(std::move(pending));
}

void EditorViewModel::exportSelectedAsStl()
{
  exportSelectedObjects(QString(), false, false);
}

// ---------- slice bridge ----------
int EditorViewModel::sliceProgress() const
{
  if (!sliceService_)
    return 0;
  if (sliceService_->slicing())
    return sliceService_->progress();

  return hasSliceResult() ? sliceService_->progress() : 0;
}

bool EditorViewModel::isSlicing() const { return sliceService_ && sliceService_->slicing(); }

bool EditorViewModel::exportBusy() const { return sliceService_ && sliceService_->exportBusy(); }

// Phase 196 (FEAT-01): expose SliceService::State to QML.
int EditorViewModel::sliceState() const
{
  return sliceService_ ? static_cast<int>(sliceService_->sliceState()) : 0;
}

QString EditorViewModel::sliceStatusLabel() const
{
  if (!sliceService_)
    return QStringLiteral("等待切片");
  if (sliceService_->slicing())
    return sliceService_->statusLabel();
  if (hasSliceResult())
    return sliceService_->statusLabel().isEmpty() ? QStringLiteral("切片完成") : sliceService_->statusLabel();

  return QStringLiteral("等待切片");
}

namespace {
// U14: the slice worker formats durations as "HH:MM:SS"
// (SliceService.cpp formatDurationLabel); parse it back to seconds for the
// avg-speed estimate. QString::toDouble on a colon string silently yielded
// the leading hour digits as "1.0" seconds.
double parseDurationLabelSeconds(const QString &label)
{
  const QStringList parts = label.split(QLatin1Char(':'));
  if (parts.size() != 3)
    return 0.0;
  bool okH = false, okM = false, okS = false;
  const double secs = parts[0].toInt(&okH) * 3600.0
      + parts[1].toInt(&okM) * 60.0
      + parts[2].toInt(&okS);
  return (okH && okM && okS) ? secs : 0.0;
}
} // namespace

QString EditorViewModel::sliceEstimatedTime() const
{
  // U14: read the ACTIVE per-plate record (SliceService::activatePlateResult
  // re-activates it on every plateSelectionChanged) instead of the VM-cached
  // m_sliceEstimatedTime, which kept the LAST-sliced plate's label and went
  // cross-plate stale after a switch. Now exactly parallel to
  // sliceResultCost()/sliceResultWeight(), which already read this record --
  // one per-plate source of truth, no second cache to drift.
  return hasSliceResult() && sliceService_ ? sliceService_->estimatedTimeLabel() : QString{};
}

QString EditorViewModel::sliceOutputPath() const
{
  return hasSliceResult() && sliceService_ ? sliceService_->outputPath() : QString{};
}

QString EditorViewModel::sliceResultWeight() const
{
  return hasSliceResult() && sliceService_ ? sliceService_->resultWeightLabel() : QString{};
}

QString EditorViewModel::sliceResultPlateLabel() const
{
  return hasSliceResult() && sliceService_ ? sliceService_->resultPlateLabel() : QString{};
}

QString EditorViewModel::sliceResultFilament() const
{
  return hasSliceResult() && sliceService_ ? sliceService_->resultFilamentLabel() : QString{};
}

QString EditorViewModel::lastGcodePath() const
{
  // R-P1.E: path of the active slice result, or empty when nothing was
  // sliced yet (the dialog gates on it instead of opening with "").
  return hasSliceResult() && sliceService_ ? sliceService_->outputPath() : QString{};
}

QString EditorViewModel::sliceResultCost() const
{
  return hasSliceResult() && sliceService_ ? sliceService_->resultCostLabel() : QString{};
}

int EditorViewModel::sliceResultLayerCount() const
{
  return hasSliceResult() && sliceService_ ? sliceService_->resultLayerCount() : 0;
}

QString EditorViewModel::modelSizeText() const
{
  const QVector4D dims = measureDimensions(); // Q8(1): selected-set bbox
  if (dims.x() > 0)
    return QStringLiteral("%1 x %2 x %3 mm")
        .arg(dims.x(), 0, 'f', 1)
        .arg(dims.y(), 0, 'f', 1)
        .arg(dims.z(), 0, 'f', 1);
  return {};
}

QString EditorViewModel::avgPrintSpeed() const
{
  // 对齐上游 PrintEstimatedStatistics::modes[].time / filament_length
  if (!hasSliceResult())
    return {};
  // 简化计算：基于总时长和耗材长度估算平均速度
  const double totalSecs = sliceService_
      ? parseDurationLabelSeconds(sliceService_->estimatedTimeLabel()) : 0.0;
  const double totalMm = sliceService_ ? sliceService_->resultTotalFilamentMm() : 0.0;
  if (totalSecs <= 0 || totalMm <= 0)
    return {};
  // mm/min
  const double mmPerMin = (totalMm / 1000.0) / (totalSecs / 60.0);
  return QStringLiteral("%1 mm/s").arg(totalMm / totalSecs, 0, 'f', 1);
}

// ── 预估打印时间（对齐上游 PrintEstimatedStatistics::total_time）
QString EditorViewModel::estimatedPrintTime() const
{
  return sliceService_ ? sliceService_->estimatedTimeLabel() : QStringLiteral("--");
}

// ── 视口告警系统（对齐上游 EWarning / Plater::_set_warning_notification）──

int EditorViewModel::viewportWarning() const { return m_viewportWarning; }

QString EditorViewModel::viewportWarningMessage() const { return m_viewportWarningMessage; }

bool EditorViewModel::hasViewportWarning() const { return m_viewportWarning > 0; }

// ── Q8(2): the ONE real-bed detection track ─────────────────────────────────
// Upstream GLVolumeCollection::check_outside_state (3DScene.cpp:1325) tests
// every volume against the current plate's build volume (bed shape +
// printable_height). Qt6 mirrors that with ONE scan shared by the viewport
// warning banner and the RecenterDialog detection, both reading the real bed
// Q_PROPERTYs (bedWidth/bedDepth/bedOriginX/bedOriginY, synced from the
// printer preset's printable_area by syncBedFromPrinterPreset). The old
// viewportWarning track hardcoded a 220x220/250 mock bed and tested the wrong
// GL axes (objectPosition y is HEIGHT and z is -DEPTH under the AXES-ROT
// mapping), so the two detectors could disagree on the same scene.
//
// Documented limitation: the per-object footprint stays the scale*5 heuristic
// both tracks already agreed on (Phase 236) -- the Q_PROPERTY API carries no
// per-object mesh size; real footprints ride on the S3 meshData rework.

void EditorViewModel::objectBedFootprint(int objectIndex, float *outHalfW, float *outHalfD) const
{
  const QVector3D scl = projectService_->objectScale(objectIndex);
  *outHalfW = scl.x() * 5.0f; // footprint estimate (mock heuristic, shared)
  *outHalfD = scl.z() * 5.0f;
}

EditorViewModel::BedOutsideScan EditorViewModel::scanObjectsAgainstBed(float marginMm) const
{
  BedOutsideScan scan;
  if (!projectService_)
    return scan;

  // Bed rectangle in the slic3r frame the objects live in: objectPosition()
  // reports the GL tuple (x, height, -depth), so slic3r x = pos.x() and
  // slic3r depth y = -pos.z() (AXES-ROT rotation mapping).
  const float bedW = bedWidth();
  const float bedD = bedDepth();
  const float originX = bedOriginX();
  const float originY = bedOriginY();

  const auto *plates = projectService_->plateListConst();
  const int count = projectService_->modelCount();
  for (int i = 0; i < count; ++i) {
    const int instances = projectService_->objectInstanceCountForFrame(i);
    for (int ii = 0; ii < qMax(1, instances); ++ii) {
      const int owner = plates ? plates->findInstance(i, ii) : -1;
      const int plateIndex = owner >= 0 ? owner : projectService_->currentPlateIndex();
      const auto offset = projectService_->plateOrigin(plateIndex);
      const auto box = projectService_->instanceWorldBoundingBox(i, ii);
      const auto pos = instances > 0 ? projectService_->instancePosition(i, ii)
                                    : projectService_->objectPosition(i);
      float halfW = 0.f, halfD = 0.f;
      if (box.isEmpty())
        objectBedFootprint(i, &halfW, &halfD);
      const float absMinX = float(box.value(QStringLiteral("minX"), pos.x() - halfW).toDouble());
      const float absMaxX = float(box.value(QStringLiteral("maxX"), pos.x() + halfW).toDouble());
      const float absMinY = -float(box.value(QStringLiteral("maxZ"), pos.z() + halfD).toDouble());
      const float absMaxY = -float(box.value(QStringLiteral("minZ"), pos.z() - halfD).toDouble());
      if (owner < 0 && instances > 0 && plates &&
          OWzx::PartPlateGridLayout::PlateDock{plates->plateCount(), double(plates->plateWidth()),
                                               double(plates->plateDepth())}
              .fullyParked(absMinX, absMinY, absMaxX, absMaxY, originX, originY))
        continue;
      const float objMinX = absMinX - float(offset.x()), objMaxX = absMaxX - float(offset.x());
      const float objMinY = absMinY - float(offset.y()), objMaxY = absMaxY - float(offset.y());
      bool outside = objMinX < originX - marginMm || objMaxX > originX + bedW + marginMm
          || objMinY < originY - marginMm || objMaxY > originY + bedD + marginMm;
      for (int r = 0; !outside && r + 7 < m_bedExcludeAreas.size(); r += 8) {
        float minX = m_bedExcludeAreas.at(r).toFloat(), maxX = minX;
        float minY = m_bedExcludeAreas.at(r + 1).toFloat(), maxY = minY;
        for (int j = r + 2; j < r + 8; j += 2) {
          const float x = m_bedExcludeAreas.at(j).toFloat(), y = m_bedExcludeAreas.at(j + 1).toFloat();
          minX = qMin(minX, x); maxX = qMax(maxX, x);
          minY = qMin(minY, y); maxY = qMax(maxY, y);
        }
        outside = objMaxX > minX + 0.05f && objMinX < maxX - 0.05f
            && objMaxY > minY + 0.05f && objMinY < maxY - 0.05f;
      }
      if (outside)
        scan.outside.append({i, instances > 0 ? ii : -1, plateIndex,
                             objMinX, objMaxX, objMinY, objMaxY});
    }
  }
  return scan;
}

float EditorViewModel::printableHeightMm() const
{
  // Real print-height source: the merged machine preset's printable_height
  // (seeded by the ConfigOptionModel machine table, refreshed by real
  // presets). Unknown -> 0: the height warning is suppressed instead of
  // inventing a bed height the way the deleted 250 hardcode did.
  if (!configViewModel_)
    return 0.f;
  bool ok = false;
  const float h = configViewModel_->mergedConfigValues()
                      .value(QStringLiteral("printable_height"))
                      .toFloat(&ok);
  return (ok && h > 0.f) ? h : 0.f;
}

bool EditorViewModel::allPlatesSliced() const
{
  if (plateCount() <= 0)
    return false;
  for (int i = 0; i < plateCount(); ++i)
    if (!isPlateSliced(i))
      return false;
  return true;
}

void EditorViewModel::checkViewportWarnings()
{
  const int prevWarning = m_viewportWarning;
  const QString prevMessage = m_viewportWarningMessage;
  m_viewportWarning = 0;
  m_viewportWarningMessage.clear();

  if (!projectService_)
    return;

  constexpr float margin = 5.0f; // 超出容差（与 RecenterDialog 检测共用）
  const BedOutsideScan scan = scanObjectsAgainstBed(margin);

  // 检查打印体积高度（objectPosition y = slic3r z = height）
  const float maxH = printableHeightMm();
  bool beyondHeight = false;
  if (maxH > 0.f)
  {
    const int count = projectService_->modelCount();
    for (int i = 0; i < count; ++i)
    {
      if (projectService_->objectPosition(i).y() > maxH + margin)
      {
        beyondHeight = true;
        break;
      }
    }
  }

  // Per-extruder printable-range check (pin GLCanvas3D.cpp:3758
  // construct_extruder_unprintable_error -> EWarning::Left/RightExtruder-
  // PrintableError, recomputed on every model/transform change in
  // _on_model_change): cached here so the QML-visible banner (PreparePage
  // viewport warning overlay) and extruderRangeWarning share one scan.
  // Scope is the CURRENT plate (pin check_outside_state builds its volume
  // from curr_plate, 3DScene.cpp:1472): switching plates re-derives the
  // banner, exactly like upstream's per-plate slice-ready status.
  QString extruderWarning;
  {
    const QStringList names =
        projectService_->extruderLimitedObjectNamesForPlate(projectService_->currentPlateIndex());
    if (!names.isEmpty())
      extruderWarning = tr("The position or size of the model %1 exceeds the assigned extruder's printable range. "
                           "Please check and adjust the part's position or size to fit the printable range.")
                              .arg(names.join(QStringLiteral(", ")));
  }
  const bool extruderChanged = extruderWarning != m_extruderRangeWarning;
  m_extruderRangeWarning = extruderWarning;

  if (!scan.outside.isEmpty())
  {
    m_viewportWarning = 2; // ObjectClashed (对齐上游)
    QSet<int> objects;
    for (const auto &entry : scan.outside)
      objects.insert(entry.index);
    m_viewportWarningMessage = tr("%1 个对象超出热床范围。请将对象移至热床范围内。").arg(objects.size());
    if (!extruderWarning.isEmpty())
      m_viewportWarningMessage += QLatin1Char('\n') + extruderWarning;
  }
  else if (!extruderWarning.isEmpty())
  {
    m_viewportWarning = 1; // ObjectOutside-class banner (pin EWarning extruder range)
    m_viewportWarningMessage = extruderWarning;
  }
  else if (beyondHeight)
  {
    m_viewportWarning = 1; // ObjectOutside
    m_viewportWarningMessage = tr("对象超过最大打印高度 %.0fmm。").arg(maxH);
  }
  else
  {
    m_viewportWarning = 0;
    m_viewportWarningMessage.clear();
  }
  if (extruderChanged)
    emit sliceReadinessChanged();
  if (m_viewportWarning != prevWarning || m_viewportWarningMessage != prevMessage)
    emit viewportWarningChanged();
}

int EditorViewModel::extruderCount() const
{
  // Q10-4: read the REAL extruder count from the current printer preset.
  // Upstream counts the nozzle_diameter entries -- one per extruder
  // (FilamentGroupPopup.cpp:21-22, full_config.option<ConfigOptionFloats>(
  // "nozzle_diameter")->size()). The previous mock returned a constant <=1,
  // which LeftSidebar.qml seeds its filament slot rows from: a multi-extruder
  // printer preset silently presented a single filament row, and
  // ConfigViewModel::setExtruderCount (the update_multi_material_filament_
  // presets analog) never got a real count to resize the per-slot vector.
  int count = 0;
  if (configViewModel_)
  {
    const QVariant raw = configViewModel_->mergedConfigValues()
        .value(QStringLiteral("nozzle_diameter"));
    if (raw.typeId() == QMetaType::QVariantList)
      count = raw.toList().size();
    else
      count = raw.toString().split(QLatin1Char(','), Qt::SkipEmptyParts).size();
  }
  // Preset data missing (no ConfigViewModel wired yet): keep the historical
  // single-extruder fallback instead of inventing a count.
  if (count <= 0)
    count = hasSliceResult() ? 1 : 0;
  return count;
}

QVariantList EditorViewModel::stalePlateIndices() const
{
  // Phase 52 PREPSB-05: surface the stale-plate set to QML so Preview/Export
  // can show a "stale -- reslice" indicator and disable export of stale results.
  // m_stalePlateKeys is maintained by invalidateSliceResultsForPlate /
  // invalidateAllSliceResults and cleared on a successful reslice.
  QVariantList list;
  if (projectService_ && !m_stalePlateKeys.isEmpty())
    for (int i = 0; i < projectService_->plateCount(); ++i)
      if (m_stalePlateKeys.contains(projectService_->platePrintIndex(i)))
        list.append(i);
  return list;
}

bool EditorViewModel::hasStaleSliceResults() const
{
  // True when any previously-sliced plate result no longer matches current
  // inputs (a preset/scope/option changed after slicing). Kept SEPARATE from
  // canSlice: canSlice = "is there something to slice"; staleness = "is the
  // existing result out of date".
  return !stalePlateIndices().isEmpty();
}

QString EditorViewModel::extruderUsedLength(int extruderId) const
{
  if (!hasSliceResult() || !sliceService_ || !projectService_)
    return QString();
  return sliceService_->plateExtruderLengthLabel(projectService_->currentPlateIndex(), extruderId);
}

QString EditorViewModel::extruderUsedWeight(int extruderId) const
{
  if (!hasSliceResult() || !sliceService_ || !projectService_)
    return QString();
  return sliceService_->plateExtruderWeightLabel(projectService_->currentPlateIndex(), extruderId);
}

bool EditorViewModel::hasSliceResult() const
{
  return projectService_ && hasValidSliceResultForPlate(projectService_->currentPlateIndex());
}

bool EditorViewModel::sliceDispatchReady(bool allowAutomaticSlicing) const
{
  if (!projectService_ || !sliceService_)
    return false;
  const bool blockedBySlice = allowAutomaticSlicing
      ? sliceService_->blocksEditing()
      : sliceService_->slicing();
  return !blockedBySlice
      && !sliceService_->exportBusy() && !m_exporting && !importing() && !arranging()
      && !projectService_->loadInFlight()
      && !projectService_->isSaving() && !projectService_->isExportingProject3mf()
      && !projectService_->isExportingGcode3mf();
}

bool EditorViewModel::sliceDispatchAvailable() const
{
  return sliceDispatchReady(false);
}

bool EditorViewModel::sliceInteractionActive() const
{
  return m_gizmoMoveDragActive || m_gizmoRotateDragActive || m_gizmoScaleDragActive
      || m_variableLayerHeightDragActive;
}

bool EditorViewModel::autoSliceBlocked() const
{
  return !sliceDispatchAvailable() || (m_cadParametricService && m_cadParametricService->busy());
}

bool EditorViewModel::canRequestSlice() const
{
  if (!sliceDispatchReady(/*allowAutomaticSlicing=*/true))
    return false;
  if (projectService_->modelCount() == 0)
    return false;
  if (!projectService_->currentPlateCanSlice())
    return false;
  // The extruder-unprintable block lives in the backend per-plate judgment
  // (ProjectService::isPlateReadyForSlice, reached via currentPlateCanSlice
  // above) — never in this cached banner text, so every entry (single,
  // slice-all, per-plate reslice, SliceService direct) agrees.

  return currentPlateHasPrintableObjects();
}

bool EditorViewModel::canPreview() const
{
  return hasSliceResult();
}

bool EditorViewModel::pendingPreviewAfterSlice() const
{
  return m_pendingPreviewAfterSlice;
}

bool EditorViewModel::previewReusedPreviousGcode() const
{
  return m_previewReusedPreviousGcode;
}

bool EditorViewModel::canExportPlateGCode(int plateIndex) const
{
  return sliceService_ && plateIndex >= 0 && sliceService_->exportBlockReason(plateIndex).isEmpty();
}

bool EditorViewModel::canExportGCode() const
{
  return hasSliceResult() && sliceService_ && projectService_
      && sliceService_->resultPlateIndex() == projectService_->currentPlateIndex()
      && canExportPlateGCode(projectService_->currentPlateIndex());
}

QString EditorViewModel::sliceReadinessReason() const
{
  if (!projectService_)
    return {};
  if (sliceService_ && sliceService_->blocksEditing())
    return QStringLiteral("当前切片任务进行中");
  if (projectService_->loading() || importing())
    return QStringLiteral("模型导入完成后可开始切片");
  if (!sliceDispatchReady(/*allowAutomaticSlicing=*/true))
    return QStringLiteral("当前正在保存、导出或排列，请稍后切片");
  if (projectService_->modelCount() == 0)
    return QStringLiteral("请先导入模型文件");
  if (!currentPlateHasPrintableObjects())
    return QStringLiteral("当前平板没有可切片对象");
  if (!projectService_->extruderLimitedObjectNamesForPlate(projectService_->currentPlateIndex()).isEmpty())
    return QStringLiteral("当前平板有模型超出其耗材的打印范围，无法切片");
  if (!projectService_->currentPlateCanSlice())
    return QStringLiteral("当前平板有模型超出打印范围，无法切片");
  if (sliceService_ && sliceService_->canAdoptAutomaticSlice(currentPlateIndex()))
    return QStringLiteral("后台预切片进行中，点击后将在完成时自动进入预览");
  if (hasSliceResult())
    return (sliceService_ && sliceService_->automaticSlice())
        ? QStringLiteral("当前盘已完成预切片，点击立即查看预览")
        : QStringLiteral("当前盘已完成切片，点击立即查看预览");
  if (plateSliceResultStatus(projectService_->currentPlateIndex()) == SliceResultStale)
    return QStringLiteral("当前平板切片结果已过期，请重新切片");
  return QStringLiteral("当前平板已满足基础切片条件");
}

QString EditorViewModel::previewActionHint() const
{
  if (!projectService_)
    return {};
  if (canPreview())
    return QStringLiteral("可预览当前平板切片结果");
  if (sliceService_ && sliceService_->slicing())
    return QStringLiteral("当前切片任务进行中");
  if (projectService_->loading())
    return QStringLiteral("模型导入完成后可预览");
  if (projectService_->modelCount() == 0)
    return QStringLiteral("请先导入模型文件");
  if (!currentPlateHasPrintableObjects())
    return QStringLiteral("当前平板没有可预览的可打印对象");
  if (plateSliceResultStatus(projectService_->currentPlateIndex()) == SliceResultStale)
    return QStringLiteral("当前平板切片结果已过期，请重新切片");
  return QStringLiteral("当前平板尚未切片");
}

QString EditorViewModel::exportActionHint() const
{
  if (!projectService_)
    return {};
  if (canExportGCode())
    return QStringLiteral("可导出当前平板 G-code");
  if (sliceService_ && sliceService_->slicing())
    return QStringLiteral("当前切片任务进行中");
  if (projectService_->loading())
    return QStringLiteral("模型导入完成后可导出");
  if (hasSliceResult() && sliceService_) {
    const auto reason = sliceService_->exportBlockReason(currentPlateIndex());
    if (!reason.isEmpty())
      return reason;
  }
  if (projectService_->modelCount() == 0)
    return QStringLiteral("请先导入模型文件");
  if (!currentPlateHasPrintableObjects())
    return QStringLiteral("当前平板没有可导出的可打印对象");
  if (plateSliceResultStatus(projectService_->currentPlateIndex()) == SliceResultStale)
    return QStringLiteral("当前平板切片结果已过期，请重新切片");
  if (hasSliceResult() && (!sliceService_ || sliceService_->outputPath().isEmpty()))
    return QStringLiteral("没有可导出的 G-code 输出路径");
  return QStringLiteral("当前平板尚未切片");
}

QString EditorViewModel::sliceActionLabel() const
{
  return QStringLiteral("▶ 开始切片");
}

QString EditorViewModel::sliceActionHint() const
{
  return sliceReadinessReason();
}

int EditorViewModel::plateSliceResultStatus(int plateIndex) const
{
  if (hasValidSliceResultForPlate(plateIndex))
    return SliceResultValid;
  if (projectService_ && m_stalePlateKeys.contains(projectService_->platePrintIndex(plateIndex)))
    return SliceResultStale;
  return SliceResultMissing;
}

// ---------- actions ----------
// v2.4 IO: 项目保存/导出转发到 ProjectService
bool EditorViewModel::saveProjectAs(const QString &filePath) const
{
    if (!projectService_) return false;
    return projectService_->saveProjectAs(filePath);
}

bool EditorViewModel::exportModel(const QString &filePath, const QString &format)
{
    if (!projectService_) return false;
    // U13: the model export no longer freezes the window. The old path ran
    // the whole write inline on the GUI thread (mesh merge + STL/OBJ disk
    // write, or the 3MF zip+XML snapshot) under the U4 busy scope. Now:
    //  - 3MF rides ProjectService::writeProjectSnapshotAsync (the U8
    //    async snapshot engine — same writer as before, still WITHOUT
    //    project bookkeeping), outcome via consumePendingExportSnapshot;
    //  - STL/OBJ run the merge+write on a QtConcurrent worker against a
    //    GUI-thread deep copy of the project model, the same
    //    clone-then-single-ownership-handoff idiom SliceService::startSlice
    //    uses — a concurrent scene edit can never race the export.
    // m_exporting spans the whole flight (U4 contract: flipped BEFORE the
    // remaining GUI-thread stretch so the busy cursor is observable).
    const QString ext = format.toLower();
    if (m_exporting)
    {
      statusText_ = tr("模型导出正在进行中");
      emit stateChanged();
      return false;
    }
    if (ext == QLatin1String("3mf"))
    {
      const QPointer<EditorViewModel> alive(this);
      m_pendingExportSnapshotPath = filePath;
      // FB-R11-02: the export must carry the OWzx plate-state sidecar so a
      // re-open restores plate membership (the plain snapshot writer omits
      // it); bookkeeping stays off — exporting is not a Save-As.
      const bool dispatched = projectService_->export3mfAsync(filePath);
      if (!alive)
        return dispatched;
      if (!dispatched)
      {
        m_pendingExportSnapshotPath.clear();
        statusText_ = projectService_->lastError();
        emit stateChanged();
        return false;
      }
      m_exporting = true;
      statusText_ = tr("正在导出 3MF...");
      emit busyStateChanged();
      if (alive)
        emit stateChanged();
      return true;
    }
    if (ext == QLatin1String("stl") || ext == QLatin1String("obj"))
      return dispatchMeshExport(OWzx::urlToLocalPath(filePath), ext, false, false, true, {}, {});
    statusText_ = tr("不支持的导出格式: %1").arg(format);
    emit stateChanged();
    return false;
}

bool EditorViewModel::exportNewMeshes(const QString &path, const QString &format, bool selectedOnly,
                                      bool separateFiles, std::function<bool()> authorized,
                                      std::function<void(bool, const QStringList &)> done)
{
  return dispatchMeshExport(path, format, selectedOnly, separateFiles, false,
                            std::move(authorized), std::move(done));
}

bool EditorViewModel::dispatchMeshExport(const QString &path, const QString &format, bool selectedOnly,
                                         bool separateFiles, bool allowReplacement, std::function<bool()> authorized,
                                         std::function<void(bool, const QStringList &)> done)
{
  if (!projectService_ || m_exporting || projectService_->loading() || projectService_->isSaving()
      || projectService_->isExportingProject3mf() || projectService_->isExportingGcode3mf())
    return false;
  QList<int> indices;
  if (selectedOnly)
    indices = m_selectedSourceIndices.values();
  else
    for (int i = 0; i < projectService_->modelCount(); ++i)
      indices.append(i);
  OWzx::MeshExportPlan plan;
  if (!OWzx::prepareMeshExport(*projectService_, std::move(indices), path, format, separateFiles,
                               allowReplacement, plan, statusText_)) {
    emit stateChanged();
    return false;
  }
  // Capture the names, selection and geometry before any signal can edit
  // the scene. Only the authorization check runs on the GUI thread later.
  auto snapshot = std::make_shared<Slic3r::Model>(*projectService_->rawModel());
  if (!allowReplacement && !authorized)
    authorized = [] { return true; };
  plan.canPublish = OWzx::ExportDestination::workerGuard(this, std::move(authorized));
  auto *watcher = new QFutureWatcher<OWzx::MeshExportOutcome>(this);
  connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, path, done = std::move(done)] {
    const auto outcome = watcher->result();
    watcher->deleteLater();
    const bool ok = outcome.result == OWzx::MeshExportResult::Written;
    QString error;
    if (outcome.result == OWzx::MeshExportResult::Empty)
      error = tr("没有可导出的网格");
    else if (!ok)
      error = tr("模型导出失败");
    m_exporting = false;
    statusText_ = ok ? tr("模型已导出: %1").arg(QFileInfo(path).fileName()) : error;
    const QPointer<EditorViewModel> alive(this);
    emit busyStateChanged();
    if (!alive)
      return;
    emit modelExportFinished(ok, path, error);
    if (alive)
      emit stateChanged();
    if (alive && done)
      done(ok, outcome.paths);
  }, Qt::QueuedConnection);
  m_exporting = true;
  statusText_ = tr("正在导出 %1...").arg(format.toUpper());
  // A direct observer can close the editor and delete its watcher. Do
  // not start any I/O if the request was retired by either notification.
  const QPointer<EditorViewModel> alive(this);
  emit busyStateChanged();
  if (alive)
    emit stateChanged();
  if (!alive)
    return true;
  watcher->setFuture(QtConcurrent::run([snapshot, plan = std::move(plan)] {
    return OWzx::exportModelMesh(*snapshot, plan);
  }));
  return true;
}

bool EditorViewModel::consumePendingExportSnapshot(bool success, const QString &filePath, const QString &error)
{
  // U13: exact attribution — U8's saving_ single-slot guarantees at most one
  // outstanding snapshot, and m_pendingExportSnapshotPath is only set between
  // a 3MF export dispatch and its delivery, so a path match cannot be a
  // foreign auto-backup completion.
  if (!m_exporting || m_pendingExportSnapshotPath.isEmpty() || filePath != m_pendingExportSnapshotPath)
    return false;
  m_pendingExportSnapshotPath.clear();
  m_exporting = false;
  if (success)
    statusText_ = tr("模型已导出: %1").arg(QFileInfo(filePath).fileName());
  else
    statusText_ = error.isEmpty() ? tr("模型导出失败") : error;
  const QPointer<EditorViewModel> alive(this);
  emit busyStateChanged();
  if (alive)
    emit modelExportFinished(success, filePath, error);
  if (alive)
    emit stateChanged();
  return true;
}

void EditorViewModel::pushSliceConfigToService()
{
  if (!configViewModel_ || !sliceService_)
    return;
  sliceService_->setMergedPresetConfig(configViewModel_->mergedConfigValues());
  // C6/P1: per-slot filament presets + project colours, composed into the
  // per-filament vectors at slice time (upstream full_fff_config).
  sliceService_->setFilamentSlots(configViewModel_->slotFilamentPresetNames(),
                                  configViewModel_->slotFilamentPresetValues(),
                                  configViewModel_->slotFilamentColours());
  // v2.5.3 B4 (混色): the 7 project-level mixed-filament keys ride the same
  // snapshot; buildSlicePrintConfig writes them as engine vectors sized to
  // the slot count (upstream full_fff_config applies project_config).
  sliceService_->setMixedFilamentConfig(configViewModel_->mixedFilamentConfigOverlay());
  // The printer's printable_area takes precedence. Supply the editor's
  // rectangle in millimeters only as a fallback for a missing/invalid bed.
  const float w = bedWidth(), d = bedDepth();
  if (w > 0.f && d > 0.f)
  {
    const QPointF origin(bedOriginX(), bedOriginY());
    sliceService_->setBedShape({origin,
                                origin + QPointF(w, 0),
                                origin + QPointF(w, d),
                                origin + QPointF(0, d)});
  }
  else
  {
    sliceService_->setBedShape({QPointF(0,0), QPointF(220,0), QPointF(220,220), QPointF(0,220)});
  }
}

void EditorViewModel::requestSlice()
{
  requestPlateSlice(currentPlateIndex(), false);
}

bool EditorViewModel::requestPlateSlice(int plateIndex, bool force, bool automatic)
{
  if (automatic) {
    if (plateIndex != currentPlateIndex() || sliceInteractionActive()
        || autoSliceBlocked() || sliceService_->calibrationArmed()
        || hasValidSliceResultForPlate(plateIndex))
      return false;
  } else {
    if (!sliceDispatchReady(/*allowAutomaticSlicing=*/true)
        || plateIndex < 0 || plateIndex >= projectService_->plateCount())
      return false;
    if (!force && sliceService_->canAdoptAutomaticSlice(plateIndex)) {
      if (plateIndex != currentPlateIndex() && !setCurrentPlateIndex(plateIndex))
        return false;
      if (sliceService_->adoptAutomaticSlice(plateIndex)) {
        m_pendingPreviewAfterSlice = true;
        emit sliceReadinessChanged();
        return true;
      }
    }
    if (!force && hasValidSliceResultForPlate(plateIndex)) {
      if (!projectService_->isPlateReadyForSlice(plateIndex)) {
        statusText_ = sliceActionHint();
        emit stateChanged();
        return false;
      }
      if (plateIndex != currentPlateIndex() && !setCurrentPlateIndex(plateIndex))
        return false;
      if (sliceService_->slicing() && sliceService_->automaticSlice())
        sliceService_->detachAutomaticSlice();
      switchToPreview();
      return true;
    }
  }
  // Check busy before restoring CAD geometry or changing the active plate.
  if (!sliceDispatchReady(/*allowAutomaticSlicing=*/!automatic)
      || plateIndex < 0 || plateIndex >= projectService_->plateCount())
    return false;
  const int key = projectService_->platePrintIndex(plateIndex);
  if (m_cadParametricService)
    m_cadParametricService->ensureFinalGeometryActive();

  if (!sliceDispatchReady(/*allowAutomaticSlicing=*/!automatic)
      || projectService_->platePrintIndex(plateIndex) != key
      || !projectService_->isPlateReadyForSlice(plateIndex)
      || (!force && !canRequestSlice()))
  {
    statusText_ = sliceActionHint();
    emit stateChanged();
    return false;
  }
  if (plateIndex != currentPlateIndex() && !setCurrentPlateIndex(plateIndex))
    return false;

  // Inject merged preset config into SliceService before slicing
  // (对齐上游 PresetBundle::full_fff_config → BackgroundSlicingProcess)
  pushSliceConfigToService();

  // Multi-nozzle batch A: pre-slice mixed-nozzle constraint validation (task
  // 2). A violated reachability/nozzle-compatibility constraint is a WARNING,
  // not a gate: the slice still runs (the engine's own unprintable-filament
  // handling decides hard failures), but the user sees why the result may be
  // limited, mirroring the upstream construct_extruder_unprintable_error
  // warning surface.
  if (configViewModel_ && multiNozzleProfileActive())
  {
    const QStringList warnings = validatePlateFilamentAssignment(projectService_->currentPlateIndex());
    if (!warnings.isEmpty())
    {
      statusText_ = tr("混合喷头约束警告：%1").arg(warnings.join(QStringLiteral("; ")));
      emit stateChanged();
    }
  }

  // Phase 239 (ENGN-02): a fresh model slice is not a previous-G-code reuse.
  m_previewReusedPreviousGcode = false;
  if (!sliceDispatchReady(/*allowAutomaticSlicing=*/!automatic) || currentPlateIndex() != plateIndex
      || projectService_->platePrintIndex(plateIndex) != key)
    return false;
  if (automatic)
    sliceService_->startCurrentPlate({}, SliceService::Origin::Automatic);
  else
    sliceService_->startSlice(projectService_->projectName());
  return sliceService_->slicing();
}

void EditorViewModel::cancelSlice()
{
  if (sliceService_)
    sliceService_->cancelSlice();
}

QString EditorViewModel::defaultExportGCodeFileName(int plateIndex) const
{
  return sliceService_ ? sliceService_->defaultExportGCodeFileName(plateIndex) : QStringLiteral("output.gcode");
}
