// EditorCloneActions.cpp — the CloneDialog flow plus the primitive-size
// dialog helpers of EditorViewModel (5.2 batch 2), split out of
// EditorObjectActions.cpp to keep that file within the PHASE-E-SIZE bound.
//
// Clone lane (upstream Plater::clone_selection -> CloneDialog): every Clone
// entry routes through requestCloneDialog; the OK path duplicates the
// selection N times inside one "Selection-clone" undo macro with the
// optional auto-arrange riding the same macro.
//
// Size lane (upstream ObjectList::primitive_size +
// PrimitiveSizeDialog): the per-type field rows, the uniform-scale ratio
// math, the enable_primitive_size_dialog preference and the remembered-size
// store all live here so the QML dialog stays presentation-only.

#include "core/viewmodels/editor/EditorViewModelInternal.h"

#include "core/util/LocalPath.h"
#include "core/services/project/PrimitiveGeometry.h"

#include <QSettings>

using OWzx::EditorInternal::SyncBusyScope;

// ── CloneDialog flow (upstream Plater::clone_selection -> CloneDialog) ─────

int EditorViewModel::cloneSelectionCount() const
{
  // Upstream clone_selection guards on the selection size before showing
  // the dialog (Plater.cpp:22528-22535).
  return int(m_selectedSourceIndices.size());
}

void EditorViewModel::requestCloneDialog()
{
  if (!canDuplicateSelectedObjects())
    return;
  emit cloneDialogRequested();
}

bool EditorViewModel::cloneAutoArrangePreferred() const
{
  // Upstream AppConfig.cpp:512-513 defaults auto_arrange to true; without
  // an attached settings service (plain tests) the default applies.
  return m_appSettings ? m_appSettings->cloneAutoArrange() : true;
}

void EditorViewModel::setCloneAutoArrangePreferred(bool preferred)
{
  if (m_appSettings)
    m_appSettings->setCloneAutoArrange(preferred);
}

bool EditorViewModel::cloneSelectedObjects(int copies, bool autoArrange)
{
  if (!canDuplicateSelectedObjects() || !projectService_)
    return false;
  if (copies < 1)
    return false;
  // Upstream CloneDialog SpinInput spans 1..1000 (CloneDialog.cpp:42).
  copies = std::min(copies, 1000);

  // Every selected source (ascending, like duplicateSelectedObjects).
  QList<int> selected = m_selectedSourceIndices.values();
  std::sort(selected.begin(), selected.end());

  // Pre-clone transforms for the follow-up arrange's undo entries.
  struct Before
  {
    int index;
    QVector3D position, rotation, scale;
  };
  QList<Before> before;
  for (int index = 0; index < projectService_->objectNames().size(); ++index)
    before.append(Before{index, projectService_->objectPosition(index),
                         projectService_->objectRotation(index),
                         projectService_->objectScale(index)});

  // N clone rounds over the selection (mutations first, commands pushed
  // after -- the same order as duplicateSelectedObjects, because
  // CloneCommand records bookkeeping rather than performing the clone).
  bool anySuccess = false;
  QList<QPair<int, int>> allClones;   // ascending clone order
  QList<QPair<int, int>> lastRoundClones;
  for (int round = 0; round < copies; ++round)
  {
    QList<QPair<int, int>> roundClones;
    for (int srcIdx : selected)
    {
      const int newIdx = projectService_->duplicateObject(srcIdx);
      if (newIdx < 0)
        continue;
      anySuccess = true;
      roundClones.append({srcIdx, newIdx});
    }
    allClones.append(roundClones);
    if (!roundClones.isEmpty())
      lastRoundClones = roundClones;
  }
  if (!anySuccess)
  {
    emit stateChanged();
    return false;
  }

  // One undo macro like upstream's single take_snapshot("Selection-clone")
  // (CloneDialog.cpp:68): clone commands ride first, the follow-up
  // arrange's position changes ride as TransformCommand entries in the SAME
  // macro, so a single Undo reverts clone + layout. CloneCommands are
  // pushed in ascending clone order, so the reverse-order macro undo
  // deletes the highest clone index first (index shifts stay sound) and
  // redo recreates the clones before the transforms re-apply.
  if (m_undoManager)
    m_undoManager->beginMacro(tr("Selection-clone"));
  for (const auto &pair : allClones)
  {
    if (m_undoManager)
      m_undoManager->push(new CloneCommand(pair.first, pair.second, projectService_));
  }
  if (autoArrange)
  {
    // Same synchronous arrange lane as setSelectedInstanceCount.
    const QString printableArea = QStringLiteral("0,0,%1,0,%1,%2,0,%2")
        .arg(m_bedWidth).arg(m_bedDepth);
    const SyncBusyScope busy(this, &EditorViewModel::m_arranging);
    projectService_->arrangeObjects(m_arrangeDistance, m_arrangeRotation,
                                    m_arrangeAlignY, printableArea,
                                    arrangeWipeTowerContext());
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
      if (m_undoManager)
        m_undoManager->push(cmd);
    }
  }
  if (m_undoManager)
    m_undoManager->endMacro();

  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  // Upstream keeps the pasted selection: select the last round's clones.
  m_selectedSourceIndices.clear();
  for (const auto &pair : lastRoundClones)
    m_selectedSourceIndices.insert(pair.second);
  m_primarySelectedSourceIndex =
      lastRoundClones.isEmpty() ? -1 : lastRoundClones.first().second;
  ensureValidObjectSelection(false);
  emitSelectionClusterChanged();
  statusText_ = tr("已克隆 %1 份").arg(copies);
  // Persist the checkbox like upstream CloneDialog reads app_config.
  setCloneAutoArrangePreferred(autoArrange);
  emit stateChanged();
  return true;
}

bool EditorViewModel::addPrimitiveToPlate(int type, const QVariantList &size, bool undoable)
{
  if (!projectService_)
    return false;

  // Upstream load_shape_object takes the "Add Primitive" snapshot after the
  // size dialog confirms and BEFORE the model is touched
  // (GUI_ObjectList.cpp:2734). The plate variant grows the object list, so
  // it rides the whole-scene snapshot command (the same fidelity as Cut).
  auto *cmd = (undoable && m_undoManager)
      ? new SceneSnapshotCommand(tr("Add Primitive"), projectService_)
      : nullptr;
  const int newIdx = projectService_->addPrimitiveToPlate(
      type, OWzx::EditorInternal::variantListToSizes(size));
  if (newIdx < 0)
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
  statusText_ = tr("已添加原始体");
  emit stateChanged();
  return true;
}

// ── Size-dialog support (upstream primitive_size_fields / primitive_size) ──

void EditorViewModel::setAppSettingsService(AppSettingsService *settings)
{
  m_appSettings = settings;
}

QVariantList EditorViewModel::primitiveSizeFields(int type) const
{
  // Bed-proportional defaults (0.1 x the largest bed dimension) overlaid by
  // the remembered size for this primitive type; one {labelId, value} pair
  // per dialog row. QML maps the English label ids to translated labels.
  QVariantList rows;
  const double side = OWzx::Primitives::defaultSideForBed(
      double(std::max(m_bedWidth, m_bedDepth)));
  OWzx::Primitives::PrimitiveSizeSpec spec = OWzx::Primitives::primitiveSizeSpec(type, side);
  if (m_appSettings)
    OWzx::Primitives::applySavedPrimitiveSize(spec, m_appSettings->primitiveSize(type));
  for (size_t i = 0; i < spec.labelIds.size() && i < spec.defaults.size(); ++i)
  {
    QVariantMap row;
    row.insert(QStringLiteral("labelId"), spec.labelIds[i]);
    row.insert(QStringLiteral("value"), spec.defaults[i]);
    rows.append(row);
  }
  return rows;
}

QVariantList EditorViewModel::computeUniformScaledPrimitiveSize(int changedIndex, double newValue,
                                                                const QVariantList &lastValidValues) const
{
  return OWzx::EditorInternal::sizesToVariantList(
      OWzx::Primitives::computeUniformScaledValues(changedIndex, newValue,
                                                   OWzx::EditorInternal::variantListToSizes(lastValidValues)));
}

bool EditorViewModel::primitiveSizeDialogEnabled() const
{
  // Upstream AppConfig.cpp:708-709 defaults enable_primitive_size_dialog to
  // true; without an attached settings service (plain tests) the default
  // applies unchanged.
  return m_appSettings ? m_appSettings->primitiveSizeDialogEnabled() : true;
}

void EditorViewModel::setPrimitiveSizeDialogEnabled(bool enabled)
{
  if (m_appSettings)
    m_appSettings->setPrimitiveSizeDialogEnabled(enabled);
}

void EditorViewModel::savePrimitiveSizeDefault(int type, const QVariantList &values)
{
  if (!m_appSettings)
    return;
  m_appSettings->setPrimitiveSize(
      type, OWzx::Primitives::formatSavedPrimitiveSize(
                OWzx::EditorInternal::variantListToSizes(values)));
}

bool EditorViewModel::addPrimitiveToContextPlate(int type, const QVariantList &size, bool undoable)
{
  if (!projectService_ || m_contextPlateIndex < 0 || m_contextPlateIndex >= plateCount()
      || !projectService_->setCurrentPlateIndex(m_contextPlateIndex))
    return false;
  return addPrimitiveToPlate(type, size, undoable);
}

