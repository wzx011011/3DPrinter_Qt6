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

void EditorViewModel::selectViewportInstance(int source, int row, bool toggle, bool drag)
{
  const int count = objectInstanceCountForSource(source);
  if (row < 0 || row >= count)
    return;

  const bool single = count == 1;
  if (drag && !hasSelectedVolume() &&
      (m_selectedInstanceKeysSet.contains(QStringLiteral("%1:%2").arg(source).arg(row))
       || (m_selectedInstanceKeysSet.isEmpty() && m_selectedSourceIndices.contains(source)
           && (single || m_selectedSourceIndices.size() > 1))))
    return;

  unselectAllCutConnectors();
  clearBrimEarHover();
  if (toggle) {
    // Materialize object scope before toggling one row, including mixed
    // selections of single-instance and multi-instance objects.
    if (m_selectedInstanceKeysSet.isEmpty() && !hasSelectedVolume()) {
      for (int object : std::as_const(m_selectedSourceIndices)) {
        const int rows = objectInstanceCountForSource(object);
        for (int i = 0; i < rows; ++i)
          m_selectedInstanceKeysSet.insert(QStringLiteral("%1:%2").arg(object).arg(i));
      }
    }
    toggleInstanceSelectionBySource(source, row);
  } else if (single) {
    selectSourceObject(source);
  } else {
    selectInstanceBySource(source, row);
  }
}

void EditorViewModel::selectInstanceBySource(int sourceObjectIndex, int instanceIndex)
{
  if (instanceIndex < 0 || instanceIndex >= objectInstanceCountForSource(sourceObjectIndex))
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
  if (instanceIndex < 0 || instanceIndex >= objectInstanceCountForSource(sourceObjectIndex))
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
  m_selectedSourceIndices.clear();
  m_selectedVolumeObjectSourceIndex = -1;
  m_selectedVolumeIndices.clear();
  m_selectedVolumeIndex = -1;
  const bool added = m_selectedInstanceKeysSet.contains(key);
  int firstObject = -1, firstRow = -1;
  for (const QString &k : std::as_const(m_selectedInstanceKeysSet)) {
    const int object = k.section(':', 0, 0).toInt();
    const int row = k.section(':', 1, 1).toInt();
    m_selectedSourceIndices.insert(object);
    if (firstObject < 0 || object < firstObject || (object == firstObject && row < firstRow)) {
      firstObject = object;
      firstRow = row;
    }
  }
  m_primarySelectedSourceIndex = added ? sourceObjectIndex : firstObject;
  m_primaryInstanceIndex = added ? instanceIndex : firstRow;
  emitSelectionClusterChanged();
}

void EditorViewModel::selectInstance(int filteredObjectIndex, int instanceIndex)
{
  const int src = mapFilteredToSourceIndex(filteredObjectIndex);
  if (src >= 0)
    selectInstanceBySource(src, instanceIndex);
}

void EditorViewModel::ensureValidObjectSelection(bool preferFirstVisible)
{
  simplifyPreviewCancel();
  QList<int> visibleIndices = visibleObjectIndices();
  QSet<int> visibleSet;
  visibleSet.reserve(visibleIndices.size());
  for (int sourceIndex : std::as_const(visibleIndices))
    visibleSet.insert(sourceIndex);

  const auto *plates = !preferFirstVisible && m_activeCanvasType == PrepareSceneData::kCanvasView3D
      && projectService_ ? projectService_->plateListConst() : nullptr;
  const auto listCount = visibleIndices.size();
  QSet<int> filteredSelection;
  filteredSelection.reserve(m_selectedSourceIndices.size());
  for (int sourceIndex : m_selectedSourceIndices)
  {
    if (visibleSet.contains(sourceIndex)) {
      filteredSelection.insert(sourceIndex);
    } else if (plates && sourceIndex >= 0 && sourceIndex < m_objects.size()) {
      // Removing other objects from a mixed rectangle must not deselect a
      // parked hit just because the current bed's filtered list omits it.
      const int rows = objectInstanceCountForSource(sourceIndex);
      for (int row = 0; row < rows; ++row) {
        if (plates->findInstance(sourceIndex, row) < 0) {
          filteredSelection.insert(sourceIndex);
          visibleIndices.append(sourceIndex);
          break;
        }
      }
    }
  }
  // Keep the fallback primary stable when only Outside selections survive.
  if (visibleIndices.size() > listCount + 1)
    std::sort(visibleIndices.begin() + listCount, visibleIndices.end());
  m_selectedSourceIndices = filteredSelection;

  // PER-INSTANCE-SEL: prune the tree-instance selection to surviving objects
  // (a deleted/reloaded object's keys must not keep an instance row targeted).
  QSet<QString> prunedInstanceKeys;
  prunedInstanceKeys.reserve(m_selectedInstanceKeysSet.size());
  for (const QString &key : std::as_const(m_selectedInstanceKeysSet))
  {
    const int obj = key.section(QLatin1Char(':'), 0, 0).toInt();
    const int row = key.section(':', 1, 1).toInt();
    if (filteredSelection.contains(obj) && row >= 0 && row < objectInstanceCountForSource(obj))
      prunedInstanceKeys.insert(key);
  }
  m_selectedInstanceKeysSet = prunedInstanceKeys;
  if (m_primaryInstanceIndex >= 0 && m_primarySelectedSourceIndex >= 0
      && !m_selectedInstanceKeysSet.contains(
             QStringLiteral("%1:%2").arg(m_primarySelectedSourceIndex)
                 .arg(m_primaryInstanceIndex)))
    m_primaryInstanceIndex = -1;

  if (visibleIndices.isEmpty())
  {
    m_selectedSourceIndices.clear();
    m_primarySelectedSourceIndex = -1;
    m_selectedVolumeObjectSourceIndex = -1;
    m_selectedVolumeIndices.clear();
    m_selectedVolumeIndex = -1;
    return;
  }

  if (m_selectedSourceIndices.isEmpty())
  {
    if (preferFirstVisible)
    {
      m_primarySelectedSourceIndex = visibleIndices.front();
      m_selectedSourceIndices.insert(m_primarySelectedSourceIndex);
    }
    else
    {
      m_primarySelectedSourceIndex = -1;
    }
    m_selectedVolumeObjectSourceIndex = -1;
    m_selectedVolumeIndices.clear();
    m_selectedVolumeIndex = -1;
    return;
  }

  if (m_selectedSourceIndices.contains(m_primarySelectedSourceIndex))
  {
    if (!m_selectedSourceIndices.contains(m_selectedVolumeObjectSourceIndex))
    {
      m_selectedVolumeObjectSourceIndex = -1;
      m_selectedVolumeIndices.clear();
      m_selectedVolumeIndex = -1;
    }
    return;
  }

  for (int sourceIndex : std::as_const(visibleIndices))
  {
    if (m_selectedSourceIndices.contains(sourceIndex))
    {
      m_primarySelectedSourceIndex = sourceIndex;
      if (!m_selectedSourceIndices.contains(m_selectedVolumeObjectSourceIndex))
      {
        m_selectedVolumeObjectSourceIndex = -1;
        m_selectedVolumeIndices.clear();
        m_selectedVolumeIndex = -1;
      }
      return;
    }
  }

  m_primarySelectedSourceIndex = preferFirstVisible ? visibleIndices.front() : -1;
  if (preferFirstVisible && m_primarySelectedSourceIndex >= 0)
    m_selectedSourceIndices.insert(m_primarySelectedSourceIndex);
  if (!m_selectedSourceIndices.contains(m_selectedVolumeObjectSourceIndex))
  {
    m_selectedVolumeObjectSourceIndex = -1;
    m_selectedVolumeIndices.clear();
    m_selectedVolumeIndex = -1;
  }
}
