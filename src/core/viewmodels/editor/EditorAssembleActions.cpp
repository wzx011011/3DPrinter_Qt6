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

// Scene-revision hook: a topology rebuild invalidates the render-only set the
// same way upstream's scene reload rebuilds GLVolumes visible again.
void EditorViewModel::clearAssembleHiddenVolumes()
{
  if (m_assembleHiddenVolumes.isEmpty())
    return;
  m_assembleHiddenVolumes.clear();
  emit assembleVisibilityChanged();
}
