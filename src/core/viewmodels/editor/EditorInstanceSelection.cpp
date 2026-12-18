// EditorViewModel TU split (PHASE-E-SIZE: EditorSceneSelection.cpp stays
// <= 2000 lines) -- one cohesive domain: the INSTANCE-scoped selection
// state (PER-INSTANCE-SEL). The tree-instance key set, the derived
// selectedInstanceIndex property, the instance (de)selection writers and
// the source-index instance-count read the viewport bridge calls.
#include "core/viewmodels/editor/EditorViewModelInternal.h"

#include <algorithm>

int EditorViewModel::objectInstanceCountForSource(int sourceIndex) const
{
  return (projectService_ && sourceIndex >= 0)
             ? projectService_->objectInstanceCount(sourceIndex) : 0;
}

QStringList EditorViewModel::selectedInstanceKeys() const
{
  QStringList out = m_selectedInstanceKeysSet.values();
  std::sort(out.begin(), out.end());
  return out;
}

// ── PER-INSTANCE-SEL ────────────────────────────────────────────────────────
// The instance row of selectedSourceObjectIndex the selection targets.
// Derived from the tree-instance selection state (m_primarySelectedSourceIndex
// + m_primaryInstanceIndex + the m_selectedInstanceKeysSet trust chain
// paintInstanceIndex already uses) so every instance-scoped selection writer
// feeds this property automatically, and any selection edit that drops the
// primary instance scope reads back as -1 (object level).
int EditorViewModel::selectedInstanceIndex() const
{
  if (m_primarySelectedSourceIndex < 0 || m_primaryInstanceIndex < 0)
    return -1;
  if (!m_selectedInstanceKeysSet.contains(
          QStringLiteral("%1:%2").arg(m_primarySelectedSourceIndex)
              .arg(m_primaryInstanceIndex)))
    return -1;
  return m_primaryInstanceIndex;
}

void EditorViewModel::setSelectedInstanceIndex(int instanceIndex)
{
  const int src = m_primarySelectedSourceIndex;
  const bool valid = instanceIndex >= 0 && src >= 0 && projectService_
      && instanceIndex < projectService_->objectInstanceCount(src);
  const int resolved = valid ? instanceIndex : -1;
  if (resolved == selectedInstanceIndex())
    return;
  if (resolved >= 0)
  {
    // Mirror selectInstanceBySource: the instance row rides the object
    // selection, and the volume scope is disjoint with the instance scope.
    simplifyPreviewCancel();
    m_selectedSourceIndices.clear();
    m_selectedSourceIndices.insert(src);
    m_primarySelectedSourceIndex = src;
    m_selectedVolumeObjectSourceIndex = -1;
    m_selectedVolumeIndices.clear();
    m_selectedVolumeIndex = -1;
    m_selectedInstanceKeysSet.clear();
    m_selectedInstanceKeysSet.insert(
        QStringLiteral("%1:%2").arg(src).arg(resolved));
    m_primaryInstanceIndex = resolved;
  }
  else
  {
    // Object-level scope: the object selection stays, the instance scope
    // (and its tree-instance highlight) drops.
    m_selectedInstanceKeysSet.clear();
    m_primaryInstanceIndex = -1;
  }
  emitSelectionClusterChanged();
}

void EditorViewModel::selectInstanceBySource(int sourceObjectIndex, int instanceIndex)
{
  if (sourceObjectIndex < 0 || instanceIndex < 0)
    return;
  simplifyPreviewCancel();
  m_selectedSourceIndices.clear();
  m_selectedSourceIndices.insert(sourceObjectIndex);
  m_primarySelectedSourceIndex = sourceObjectIndex;
  m_selectedVolumeObjectSourceIndex = -1;
  m_selectedVolumeIndices.clear();
  m_selectedVolumeIndex = -1;
  m_selectedInstanceKeysSet.clear();
  m_selectedInstanceKeysSet.insert(QStringLiteral("%1:%2").arg(sourceObjectIndex).arg(instanceIndex));
  m_primaryInstanceIndex = instanceIndex;
  emitSelectionClusterChanged();
}

void EditorViewModel::toggleInstanceSelectionBySource(int sourceObjectIndex, int instanceIndex)
{
  if (sourceObjectIndex < 0 || instanceIndex < 0)
    return;
  simplifyPreviewCancel();
  const QString key = QStringLiteral("%1:%2").arg(sourceObjectIndex).arg(instanceIndex);
  if (m_selectedInstanceKeysSet.contains(key))
  {
    m_selectedInstanceKeysSet.remove(key);
  }
  else
  {
    m_selectedInstanceKeysSet.insert(key);
  }
  if (m_primaryInstanceIndex < 0)
    m_primaryInstanceIndex = instanceIndex;
  if (!m_selectedInstanceKeysSet.isEmpty())
  {
    m_selectedSourceIndices.clear();
    for (const QString &k : m_selectedInstanceKeysSet)
      m_selectedSourceIndices.insert(k.split(QLatin1Char(':')).at(0).toInt());
    m_primarySelectedSourceIndex = sourceObjectIndex;
    m_selectedVolumeObjectSourceIndex = -1;
    m_selectedVolumeIndices.clear();
    m_selectedVolumeIndex = -1;
  }
  else
  {
    m_selectedSourceIndices.clear();
    m_primarySelectedSourceIndex = -1;
  }
  emitSelectionClusterChanged();
}

void EditorViewModel::selectInstance(int filteredObjectIndex, int instanceIndex)
{
  const int src = mapFilteredToSourceIndex(filteredObjectIndex);
  if (src >= 0)
    selectInstanceBySource(src, instanceIndex);
}

