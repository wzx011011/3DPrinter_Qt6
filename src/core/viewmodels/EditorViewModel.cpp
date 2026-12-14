#include "core/viewmodels/editor/EditorViewModelInternal.h"
#include "core/viewmodels/editor/EditorDomainViewModels.h"
#include "core/services/project/CutContourSelection.h" // 5.2 B6: dtor complete type
#include "core/services/TextureDisplacementService.h"  // B5-A: dtor complete type
using namespace OWzx::EditorInternal;


void EditorViewModel::rebuildAfterArrangeUndo()
{
  rebuildObjectEntriesFromService();
  ensureValidObjectSelection(true);
  refreshMeshCacheAndFitHint();
  emit stateChanged();
}

void EditorViewModel::invalidateSliceResultsForPlates(const QList<int> &plateIndices)
{
  for (int plateIndex : plateIndices)
    invalidateSliceResultsForPlate(plateIndex);
}

void EditorViewModel::invalidateSliceResultsForCurrentPlate()
{
  const int plateIdx = projectService_ ? projectService_->currentPlateIndex() : -1;
  invalidateSliceResultsForPlate(plateIdx);
}

void EditorViewModel::invalidateSliceResultsForPlate(int plateIndex)
{
  if (plateIndex < 0)
    return;

  // Phase 239 (ENGN-02): invalidation must also drop the previous-G-code
  // reuse -- a stale result may not keep feeding the preview from the old
  // file (same invalidation set as slicing itself).
  if (m_previewReusedPreviousGcode
      && projectService_ && plateIndex == projectService_->currentPlateIndex())
  {
    m_previewReusedPreviousGcode = false;
  }

  const bool hadKnownResult = m_slicedPlateIndices.remove(plateIndex)
      || (sliceService_ && sliceService_->hasPlateResult(plateIndex))
      || m_sliceResultPlateIndex == plateIndex;
  if (hadKnownResult)
    m_stalePlateIndices.insert(plateIndex);

  if (sliceService_)
    sliceService_->removePlateResult(plateIndex);

  if (m_sliceResultPlateIndex == plateIndex)
  {
    m_sliceResultPlateIndex = -1;
  }
}

void EditorViewModel::invalidateAllSliceResults()
{
  // Phase 239 (ENGN-02): the reuse flag belongs to the invalidation set --
  // every path that marks results stale must also clear it.
  m_previewReusedPreviousGcode = false;

  QSet<int> knownPlates = m_slicedPlateIndices;
  if (sliceService_ && sliceService_->resultPlateIndex() >= 0)
    knownPlates.insert(sliceService_->resultPlateIndex());
  if (m_sliceResultPlateIndex >= 0)
    knownPlates.insert(m_sliceResultPlateIndex);

  for (int plateIndex : knownPlates)
  {
    if (plateIndex >= 0)
      m_stalePlateIndices.insert(plateIndex);
  }

  m_slicedPlateIndices.clear();
  // MP9-followup: a full invalidation is a fresh slate for the rail badges.
  m_failedPlateIndices.clear();
  m_sliceResultPlateIndex = -1;
  if (sliceService_)
    sliceService_->clearResults();
}

void EditorViewModel::invalidateSliceResultsForConfigChange(int targetPlateIndex)
{
  if (targetPlateIndex >= 0)
  {
    invalidateSliceResultsForPlate(targetPlateIndex);
    return;
  }

  m_previewReusedPreviousGcode = false;
  QSet<int> knownPlates = m_slicedPlateIndices;
  if (sliceService_ && sliceService_->resultPlateIndex() >= 0)
    knownPlates.insert(sliceService_->resultPlateIndex());
  if (m_sliceResultPlateIndex >= 0)
    knownPlates.insert(m_sliceResultPlateIndex);
  for (int plateIndex : knownPlates)
  {
    if (plateIndex >= 0)
      m_stalePlateIndices.insert(plateIndex);
  }
  m_slicedPlateIndices.clear();
  m_failedPlateIndices.clear();
  m_sliceResultPlateIndex = -1;
  if (sliceService_)
    sliceService_->invalidateResultsPreservePrints(-1);
}

QVariantMap EditorViewModel::arrangeWipeTowerContext() const
{
  // Review P1-5: wipe-tower arrange obstacle parameters from the GLOBAL
  // merged preset config (upstream ArrangeJob.cpp:284-287 reads the preset
  // bundle). Merged values may arrive as native QVariants or as serialized
  // strings, so every read normalizes explicitly.
  if (!configViewModel_)
    return {};
  const auto merged = configViewModel_->mergedConfigValues();
  const auto asBool = [](const QVariant &value) {
    if (value.typeId() == QMetaType::Type::Bool)
      return value.toBool();
    const QString text = value.toString().trimmed().toLower();
    return text == QLatin1String("1") || text == QLatin1String("true")
        || text == QLatin1String("yes");
  };
  const auto asFloat = [](const QVariant &value, float fallback) {
    bool ok = false;
    const float parsed = value.toFloat(&ok);
    return ok ? parsed : fallback;
  };
  const auto asInt = [](const QVariant &value, int fallback) {
    bool ok = false;
    const int parsed = value.toInt(&ok);
    return ok ? parsed : fallback;
  };

  QVariantMap context;
  context.insert(QStringLiteral("enable_prime_tower"),
                 asBool(merged.value(QStringLiteral("enable_prime_tower"))));
  context.insert(QStringLiteral("timelapse_type"),
                 asInt(merged.value(QStringLiteral("timelapse_type")), 0));
  context.insert(QStringLiteral("allow_multi_materials_on_same_plate"),
                 asBool(merged.value(QStringLiteral("allow_multi_materials_on_same_plate"))));
  context.insert(QStringLiteral("prime_tower_width"),
                 asFloat(merged.value(QStringLiteral("prime_tower_width")), 60.0f));
  context.insert(QStringLiteral("prime_volume"),
                 asFloat(merged.value(QStringLiteral("prime_volume")), 0.0f));
  context.insert(QStringLiteral("prime_tower_brim_width"),
                 asFloat(merged.value(QStringLiteral("prime_tower_brim_width")), 0.0f));
  // Per-plate tower positions stay raw (string "x,x,..." or list) -- the
  // service extracts the entry for each plate's virtual bed index.
  context.insert(QStringLiteral("wipe_tower_x"),
                 merged.value(QStringLiteral("wipe_tower_x")));
  context.insert(QStringLiteral("wipe_tower_y"),
                 merged.value(QStringLiteral("wipe_tower_y")));
  // WIPE-TOWER-BEDTEMP-GATE: per-extruder first-layer bed temps (upstream
  // coInts "bed_temp", one value per filament), parsed into a list so the
  // service can group extruders by bed temperature exactly like upstream
  // bedTemp2extruderIds (ArrangeJob.cpp:308-319).
  const QVariant bedTemps = merged.value(QStringLiteral("bed_temp"));
  if (bedTemps.typeId() == QMetaType::Type::QString) {
    QVariantList temps;
    const QStringList parts = bedTemps.toString().split(QLatin1Char(','),
                                                        Qt::SkipEmptyParts);
    for (const QString &part : parts) {
      bool ok = false;
      const int v = part.trimmed().toInt(&ok);
      if (ok)
        temps.append(v);
    }
    context.insert(QStringLiteral("extruderBedTemps"), temps);
  } else if (bedTemps.typeId() == QMetaType::Type::QVariantList) {
    context.insert(QStringLiteral("extruderBedTemps"), bedTemps);
  }
  return context;
}

void EditorViewModel::setSceneRenderStore(OWzx::SceneRenderStore *store)
{
  if (!store)
    return;
  const auto existingSnap = m_sceneRenderStore ? m_sceneRenderStore->sceneSnapshot() : nullptr;
  m_sceneRenderStore = store;
  if (existingSnap && !existingSnap->isEmpty()) {
    auto copy = std::make_shared<OWzx::SceneSnapshot>(*existingSnap);
    m_sceneRenderStore->publishSceneSnapshot(std::move(copy));
  }
  refreshPaintClipAnchor();
}

void EditorViewModel::syncSceneRenderStoreTransforms()
{
  if (!m_sceneRenderStore || !projectService_)
    return;
  m_sceneRenderStore->updateSceneTransforms(projectService_->meshBatchInstanceTransforms());
  refreshPaintClipAnchor();
}

int EditorViewModel::paintInstanceIndex(int source) const
{
  if (source < 0)
    return -1;
  if (source == m_primarySelectedSourceIndex && m_primaryInstanceIndex >= 0 &&
      m_selectedInstanceKeysSet.contains(
          QStringLiteral("%1:%2").arg(source).arg(m_primaryInstanceIndex)))
    return m_primaryInstanceIndex;
  if (source == m_contextSourceObjectIndex && m_contextInstanceIndex >= 0)
    return m_contextInstanceIndex;
  return 0;
}

void EditorViewModel::refreshPaintClipAnchor()
{
  QVector4D anchor;
  const int source = m_primarySelectedSourceIndex;
  if (projectService_ && m_paintClippingPosition > 0.0 && source >= 0) {
    const int instance = paintInstanceIndex(source);
    const QVariantMap bounds = projectService_->instanceWorldBoundingBox(source, instance);
    if (!bounds.isEmpty()) {
      const double dx = bounds.value(QStringLiteral("maxX")).toDouble() -
                        bounds.value(QStringLiteral("minX")).toDouble();
      const double dy = bounds.value(QStringLiteral("maxY")).toDouble() -
                        bounds.value(QStringLiteral("minY")).toDouble();
      const double dz = bounds.value(QStringLiteral("maxZ")).toDouble() -
                        bounds.value(QStringLiteral("minZ")).toDouble();
      const auto snapshot = m_sceneRenderStore ? m_sceneRenderStore->sceneSnapshot() : nullptr;
      const QVector3D shift = snapshot ? snapshot->plateShift : QVector3D();
      const QVector3D origin = projectService_->instancePosition(source, instance) + shift;
      anchor = QVector4D(origin, float(0.5 * std::sqrt(dx * dx + dy * dy + dz * dz)));
    }
  }

  if (anchor != m_paintClipAnchor) {
    m_paintClipAnchor = anchor;
    emit paintClipAnchorChanged();
  }
}

void EditorViewModel::refreshMeshCacheAndFitHint()
{
  // Build immutable SceneSnapshot backed by ProjectService's MeshBufferPool
  // (zero MDS3 QByteArray serialization, O(1) MeshChunk reuse for unchanged
  // volumes and multi-instance duplicates).
  std::shared_ptr<OWzx::SceneSnapshot> snapshot =
      projectService_ ? projectService_->buildSceneSnapshot()
                      : std::make_shared<OWzx::SceneSnapshot>();

  const auto notifyBatchCaches = qScopeGuard([this] {
    emit sceneTopologyChanged();
    emit transformChanged();
  });

  const int batchCount = snapshot ? int(snapshot->batches.size()) : 0;
  m_cachedMeshBatchSourceObjectIndices.clear();
  m_cachedMeshBatchVolumeIndices.clear();
  m_cachedMeshBatchInstanceIndices.clear();
  m_cachedMeshBatchVolumeTypes.clear();
  m_cachedMeshBatchExtruderIds.clear();
  m_cachedMeshBatchPrintableFlags.clear();
  m_cachedMeshBatchSourceObjectIndices.reserve(batchCount);
  m_cachedMeshBatchVolumeIndices.reserve(batchCount);
  m_cachedMeshBatchInstanceIndices.reserve(batchCount);
  m_cachedMeshBatchVolumeTypes.reserve(batchCount);
  m_cachedMeshBatchExtruderIds.reserve(batchCount);
  m_cachedMeshBatchPrintableFlags.reserve(batchCount);
  if (snapshot)
  {
    for (const OWzx::SceneBatchSnapshot &batch : snapshot->batches)
    {
      m_cachedMeshBatchSourceObjectIndices.append(batch.sourceObjectIndex);
      m_cachedMeshBatchVolumeIndices.append(batch.volumeIndex);
      m_cachedMeshBatchInstanceIndices.append(batch.instanceIndex);
      m_cachedMeshBatchVolumeTypes.append(batch.volumeType);
      m_cachedMeshBatchExtruderIds.append(batch.extruderId);
      m_cachedMeshBatchPrintableFlags.append(batch.printable ? 1 : 0);
    }
  }

  m_fitHint = (snapshot && snapshot->hasWorldBounds)
      ? fitHintFromBounds(snapshot->worldBounds)
      : QVector4D();
  m_measureDimensionsDirty = true;
  simplifyPreviewCancel();

  if (m_sceneRenderStore)
    m_sceneRenderStore->publishSceneSnapshot(std::move(snapshot));

  checkViewportWarnings();

  if (m_activeCanvasType == 2)
  {
    refreshAssembleViewDataPool();
    m_assembleViewDataPool.update(AssembleViewDataID::ModelObjectsInfo);
  }
}

QVector4D EditorViewModel::fitHint() const
{
  // Derive live whole-plate fit box directly from the active SceneSnapshot's
  // per-batch local bounds composed through the live transform channel (O(batches)).
  const auto snapshot = m_sceneRenderStore ? m_sceneRenderStore->sceneSnapshot() : nullptr;
  if (snapshot && !snapshot->batches.isEmpty() && projectService_)
  {
    const QList<QMatrix4x4> transforms = projectService_->meshBatchInstanceTransforms();
    if (transforms.size() == snapshot->batches.size())
    {
      bool valid = false;
      PrepareSceneData::ModelBounds world{};
      for (int i = 0; i < transforms.size(); ++i)
      {
        const OWzx::SceneBatchSnapshot &batch = snapshot->batches.at(i);
        if (!batch.chunk || batch.chunk->isEmpty())
          continue;
        const PrepareSceneData::ModelBounds batchWorld =
            OWzx::SceneSnapshot::transformBounds(batch.chunk->localBounds, transforms.at(i));
        if (!valid)
        {
          world = batchWorld;
          valid = true;
        }
        else
        {
          world.minX = std::min(world.minX, batchWorld.minX);
          world.minY = std::min(world.minY, batchWorld.minY);
          world.minZ = std::min(world.minZ, batchWorld.minZ);
          world.maxX = std::max(world.maxX, batchWorld.maxX);
          world.maxY = std::max(world.maxY, batchWorld.maxY);
          world.maxZ = std::max(world.maxZ, batchWorld.maxZ);
        }
      }
      if (valid)
        return fitHintFromBounds(world);
    }
  }
  return m_fitHint;
}

QVector4D EditorViewModel::measureDimensions() const
{
  if (m_measureDimensionsDirty)
  {
    m_measureDimensionsDirty = false;
    m_measureDimensions = computeSelectedMeasureDimensions();
  }
  return m_measureDimensions;
}

QVector4D EditorViewModel::computeSelectedMeasureDimensions() const
{
  const auto snapshot = m_sceneRenderStore ? m_sceneRenderStore->sceneSnapshot() : nullptr;
  if (m_selectedSourceIndices.isEmpty() || !snapshot || snapshot->isEmpty())
    return QVector4D();

  const QMap<int, PrepareSceneData::ModelBounds> bounds =
      collectSourceObjectBoundsFromSnapshot(
          *snapshot,
          projectService_ ? projectService_->meshBatchInstanceTransforms()
                          : QList<QMatrix4x4>());
  bool valid = false;
  float minX = 0.f, minY = 0.f, minZ = 0.f;
  float maxX = 0.f, maxY = 0.f, maxZ = 0.f;
  for (int sourceIndex : m_selectedSourceIndices)
  {
    const auto it = bounds.constFind(sourceIndex);
    if (it == bounds.constEnd())
      continue; // selected object without a renderable batch (e.g. empty)
    if (!valid)
    {
      minX = it->minX; minY = it->minY; minZ = it->minZ;
      maxX = it->maxX; maxY = it->maxY; maxZ = it->maxZ;
      valid = true;
    }
    else
    {
      minX = std::min(minX, it->minX); minY = std::min(minY, it->minY); minZ = std::min(minZ, it->minZ);
      maxX = std::max(maxX, it->maxX); maxY = std::max(maxY, it->maxY); maxZ = std::max(maxZ, it->maxZ);
    }
  }
  if (!valid)
    return QVector4D();
  const float dx = maxX - minX;
  const float dy = maxY - minY;
  const float dz = maxZ - minZ;
  return QVector4D(dx, dy, dz, dx * dy * dz);
}

// ── Object manipulation (对齐上游 ObjectManipulation) ──────────────────────

void EditorViewModel::rebuildObjectEntriesFromService()
{
  // 5.2 batch 3: a topology rebuild invalidates the assemble hidden-volume
  // set (pure render state; upstream scene reloads rebuild GLVolumes visible
  // again). Called for every add/delete/duplicate/import/cut-restore path.
  clearAssembleHiddenVolumes();
  m_objects.clear();
  if (!projectService_)
    return;

  const QStringList names = projectService_->objectNames();
  for (int i = 0; i < names.size(); ++i)
    m_objects.append({names[i], projectService_->objectPrintable(i)});
}

void EditorViewModel::ensureValidObjectSelection(bool preferFirstVisible)
{
  simplifyPreviewCancel();
  const QList<int> visibleIndices = visibleObjectIndices();
  QSet<int> visibleSet;
  visibleSet.reserve(visibleIndices.size());
  for (int sourceIndex : visibleIndices)
    visibleSet.insert(sourceIndex);

  QSet<int> filteredSelection;
  filteredSelection.reserve(m_selectedSourceIndices.size());
  for (int sourceIndex : m_selectedSourceIndices)
  {
    if (visibleSet.contains(sourceIndex))
      filteredSelection.insert(sourceIndex);
  }
  m_selectedSourceIndices = filteredSelection;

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

  for (int sourceIndex : visibleIndices)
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

QList<int> EditorViewModel::baseVisibleObjectIndices() const
{
  if (!projectService_)
    return {};

  if (m_showAllObjects)
  {
    QList<int> all;
    all.reserve(m_objects.size());
    for (int i = 0; i < m_objects.size(); ++i)
      all.append(i);
    return all;
  }

  const QList<int> plateIndices = projectService_->currentPlateObjectIndices();
  if (!plateIndices.isEmpty())
    return plateIndices;

  QList<int> all;
  all.reserve(m_objects.size());
  for (int i = 0; i < m_objects.size(); ++i)
    all.append(i);
  return all;
}

QList<int> EditorViewModel::visibleObjectIndices() const
{
  const QList<int> baseIndices = baseVisibleObjectIndices();
  if (baseIndices.isEmpty() || m_collapsedGroupKeys.isEmpty())
    return baseIndices;

  QList<int> filtered;
  filtered.reserve(baseIndices.size());
  QSet<QString> emittedCollapsedGroups;
  for (int sourceIndex : baseIndices)
  {
    const QString groupKey = sourceObjectGroupKey(sourceIndex);
    if (!m_collapsedGroupKeys.contains(groupKey))
    {
      filtered.append(sourceIndex);
      continue;
    }

    if (!emittedCollapsedGroups.contains(groupKey))
    {
      filtered.append(sourceIndex);
      emittedCollapsedGroups.insert(groupKey);
    }
  }
  return filtered;
}

bool EditorViewModel::currentPlateHasPrintableObjects() const
{
  if (!projectService_)
    return false;

  const QList<int> objectIndices = projectService_->currentPlateObjectIndices();
  for (int objectIndex : objectIndices)
  {
    if (projectService_->objectPrintable(objectIndex))
      return true;
  }

  return false;
}

bool EditorViewModel::hasValidSliceResultForPlate(int plateIndex) const
{
  if (!sliceService_ || !projectService_ || plateIndex < 0 || sliceService_->slicing())
    return false;
  return m_slicedPlateIndices.contains(plateIndex)
      && sliceService_->hasPlateResult(plateIndex)
      && !m_stalePlateIndices.contains(plateIndex);
}

int EditorViewModel::mapFilteredToSourceIndex(int filteredIndex) const
{
  const QList<int> indices = visibleObjectIndices();
  if (filteredIndex < 0 || filteredIndex >= indices.size())
    return -1;
  return indices[filteredIndex];
}

// ── Undo/Redo integration (对齐上游 UndoRedo 框架) ──────────────────────────

void EditorViewModel::setConfigViewModel(ConfigViewModel *vm)
{
  configViewModel_ = vm;
  // Phase 222 (FIL-COLOUR): once the ConfigViewModel (and its PresetService)
  // is wired, sync the active filament colours so the MMU gizmo and renderer
  // reflect the configured filaments immediately.
  syncFilamentColours();
  // v5.15 (BEDTEX): apply the selected printer preset's printable_area +
  // bed_texture to the viewport bed (mirrors upstream set_bed_shape on
  // preset selection), and keep following later preset switches.
  syncBedFromPrinterPreset();
  if (configViewModel_) {
    connect(configViewModel_, &ConfigViewModel::stateChanged, this, [this]() {
      syncBedFromPrinterPreset();
    });
  }
}

namespace {

// Typed per-extruder print-volume snapshot from the merged preset values
// (pin Plater::set_bed_shape inputs: printable_area + printable_height +
// extruder_printable_area groups + extruder_printable_height nullable
// floats). Area entries arrive as preset-JSON strings ("xXy,xXy,..." per
// group) or nested point lists; both flatten through flatPointCoords.
struct ExtruderPrintSnapshot
{
  std::vector<Slic3r::Pointfs> areas;
  std::vector<double> heights;
  std::vector<Slic3r::Vec2d> bedShape;
  double printableHeight = 0.0;
};

ExtruderPrintSnapshot captureExtruderPrintSnapshot(const QHash<QString, QVariant> &merged)
{
  ExtruderPrintSnapshot snap;
  {
    const QList<float> coords = owzx::flatPointCoords(merged.value(QStringLiteral("printable_area")));
    for (int i = 0; i + 1 < coords.size(); i += 2)
      snap.bedShape.emplace_back(double(coords[i]), double(coords[i + 1]));
  }
  snap.printableHeight = merged.value(QStringLiteral("printable_height")).toDouble();
  const QVariantList groups = merged.value(QStringLiteral("extruder_printable_area")).toList();
  for (const QVariant &entry : groups)
  {
    QStringList tokens;
    const auto appendText = [&tokens](const QString &text) {
      for (const QString &part : text.split(QLatin1Char(','), Qt::SkipEmptyParts))
        tokens.append(part);
    };
    if (entry.typeId() == QMetaType::QVariantList)
      for (const QVariant &sub : entry.toList())
        appendText(sub.toString());
    else
      appendText(entry.toString());
    const QList<float> coords = owzx::flatPointCoords(QVariant(tokens));
    Slic3r::Pointfs group;
    for (int i = 0; i + 1 < coords.size(); i += 2)
      group.emplace_back(double(coords[i]), double(coords[i + 1]));
    if (group.size() >= 3)
      snap.areas.push_back(std::move(group));
  }
  for (const QVariant &entry : merged.value(QStringLiteral("extruder_printable_height")).toList())
  {
    bool ok = false;
    const double v = entry.toString().toDouble(&ok);
    snap.heights.push_back(ok ? v : std::numeric_limits<double>::quiet_NaN());
  }
  return snap;
}

bool extruderSnapshotValuesEqual(const std::vector<double> &a, const std::vector<double> &b)
{
  if (a.size() != b.size())
    return false;
  for (size_t i = 0; i < a.size(); ++i)
    if (!(a[i] == b[i] || (std::isnan(a[i]) && std::isnan(b[i]))))
      return false;
  return true;
}

} // namespace

bool EditorViewModel::syncExtruderPrintSnapshot()
{
  if (!configViewModel_ || !projectService_)
    return false;
  const ExtruderPrintSnapshot snap = captureExtruderPrintSnapshot(configViewModel_->mergedConfigValues());
  const bool same = snap.areas == m_syncedExtruderAreas
      && snap.bedShape == m_syncedPrintableArea
      && extruderSnapshotValuesEqual(snap.heights, m_syncedExtruderHeights)
      && (snap.printableHeight == m_syncedPrintableHeight
          || (std::isnan(snap.printableHeight) && std::isnan(m_syncedPrintableHeight)));
  if (same)
    return false;
  m_syncedExtruderAreas = snap.areas;
  m_syncedExtruderHeights = snap.heights;
  m_syncedPrintableArea = snap.bedShape;
  m_syncedPrintableHeight = snap.printableHeight;
  projectService_->setExtruderPrintVolumes(snap.areas, snap.heights, snap.bedShape,
                                            snap.printableHeight);
  {
    const QVariantList fm = configViewModel_->mergedConfigValues()
                                .value(QStringLiteral("filament_map")).toList();
    std::vector<int> fmap;
    fmap.reserve(fm.size());
    for (const QVariant &v : fm)
      fmap.push_back(v.toInt());
    const int mode = configViewModel_->mergedConfigValues()
                         .value(QStringLiteral("filament_map_mode"), 0).toInt();
    projectService_->setGlobalFilamentMap(fmap, mode, configViewModel_->bedTypeTexturesActive());
  }
  return true;
}

QVariantList EditorViewModel::extruderPrintableAreas() const
{
  QVariantList out;
  out.reserve(int(m_syncedExtruderAreas.size()));
  for (const Slic3r::Pointfs &group : m_syncedExtruderAreas)
  {
    QVariantList flat;
    flat.reserve(int(group.size()) * 2);
    for (const Slic3r::Vec2d &p : group)
    {
      flat.append(double(p.x()));
      flat.append(double(p.y()));
    }
    out.append(std::move(flat));
  }
  return out;
}

QVariantList EditorViewModel::extruderPrintableHeights() const
{
  QVariantList out;
  out.reserve(int(m_syncedExtruderHeights.size()));
  for (double h : m_syncedExtruderHeights)
  {
    const double sanitized =
        (std::isfinite(h) && h > 0.0) ? h : m_syncedPrintableHeight;
    out.append(sanitized);
  }
  return out;
}

void EditorViewModel::syncBedFromPrinterPreset()
{
  if (!configViewModel_)
    return;

  // Only re-apply full bed geometry when the printer preset changes -- stateChanged
  // also fires for unrelated option edits. Still refresh bed_exclude_area on
  // same-preset edits so user adjustments take effect immediately.
  const QString preset = configViewModel_->currentPrinterPreset();
  if (preset == m_bedSyncedPreset) {
    QVariantList excludeFlat;
    const QList<float> coords = owzx::flatPointCoords(configViewModel_->mergedConfigValues()
        .value(QStringLiteral("bed_exclude_area")));
    excludeFlat.reserve(coords.size());
    for (float coord : coords)
      excludeFlat.append(double(coord));
    const int usable = (excludeFlat.size() / 8) * 8;
    if (usable != excludeFlat.size())
      excludeFlat.resize(usable);
    if (excludeFlat != m_bedExcludeAreas) {
      m_bedExcludeAreas = excludeFlat;
      if (projectService_)
        projectService_->setBedExcludeAreas(m_bedExcludeAreas);
      emit bedShapeChanged();
      emit stateChanged();
    }
    if (syncExtruderPrintSnapshot()) {
      emit bedShapeChanged();
      emit stateChanged();
    }
    // Multi-nozzle batch B: preset edits reshape the parallel zone layout;
    // B2 (v2.5.3): the collision-volume prism overlay follows too.
    refreshImexParallelZones();
    refreshCollisionVolumes();
    return;
  }
  m_bedSyncedPreset = preset;

  // printable_area: polygon of "XxY" points. Use the bounding box as the
  // viewport bed rect (upstream BedShape::Type::RECT / bounding_box()).
  {
    const QList<float> coords = owzx::flatPointCoords(configViewModel_->mergedConfigValues()
        .value(QStringLiteral("printable_area")));
    if (coords.size() >= 8 && (coords.size() % 2) == 0) {
      float minX = std::numeric_limits<float>::max();
      float minY = std::numeric_limits<float>::max();
      float maxX = std::numeric_limits<float>::lowest();
      float maxY = std::numeric_limits<float>::lowest();
      for (int i = 0; i + 1 < coords.size(); i += 2) {
        minX = std::min(minX, coords[i]); maxX = std::max(maxX, coords[i]);
        minY = std::min(minY, coords[i + 1]); maxY = std::max(maxY, coords[i + 1]);
      }
      if (maxX > minX && maxY > minY) {
        setBedOriginX(minX);
        setBedOriginY(minY);
        setBedWidth(maxX - minX);
        setBedDepth(maxY - minY);
        setBedShapeType(0);
      }
    }
  }

  // v5.16 (EXCLAREA): bed_exclude_area polygons (upstream coPoints,
  // Plater.cpp:8169 -> PartPlate::set_shapes). Same "XxY" point
  // serialization as printable_area; kept FLAT — upstream groups every 4
  // consecutive points into one rectangle (init_exclude_bounding_box).
  {
    QVariantList excludeFlat;
    const QList<float> coords = owzx::flatPointCoords(configViewModel_->mergedConfigValues()
        .value(QStringLiteral("bed_exclude_area")));
    excludeFlat.reserve(coords.size());
    for (float coord : coords)
      excludeFlat.append(double(coord));
    // Trailing points that cannot complete a rectangle are dropped
    // (mirrors the strict index % 4 grouping upstream); a lone sentinel
    // point ("0x0" — Creality presets ship it to mean "no zones") is not a
    // rectangle at all and stays empty.
    const int usable = (excludeFlat.size() / 8) * 8;
    if (usable != excludeFlat.size())
      excludeFlat.resize(usable);
    m_bedExcludeAreas = excludeFlat;
    if (projectService_)
      projectService_->setBedExcludeAreas(m_bedExcludeAreas);
  }

  // v5.16 (HTLIMIT): extruder_clearance_height_to_rod/_to_lid
  // (Plater.cpp:8151-8152). Zero when the preset layer does not carry the
  // keys — the renderer keeps the limit geometry hidden in that case.
  m_bedHeightToRod = float(configViewModel_->mergedConfigValues()
      .value(QStringLiteral("extruder_clearance_height_to_rod"), 0.0).toDouble());
  m_bedHeightToLid = float(configViewModel_->mergedConfigValues()
      .value(QStringLiteral("extruder_clearance_height_to_lid"), 0.0).toDouble());

  // Bed texture image: bed_custom_texture overrides the machine_model asset
  // (upstream Plater.cpp:12996 priority — custom wins when non-empty), and
  // the BBL bed-type texture system replaces both when active (the printer
  // bed_texture is only consulted for non-BBL vendors, Tab.cpp:1817).
  QString texture = configViewModel_->mergedConfigValues()
      .value(QStringLiteral("bed_custom_texture")).toString();
  if (texture.isEmpty() || !QFileInfo::exists(texture))
    texture = configViewModel_->bedTextureFile();
  const QUrl url = texture.isEmpty() ? QUrl() : QUrl::fromLocalFile(texture);
  if (url != m_bedTextureUrl)
    m_bedTextureUrl = url;

  // v5.16 (BEDMODEL): bed_model STL triangle stream (upstream Bed3D::
  // render_model). Rebuilt whenever the printer preset changes.
  m_bedModelMeshData = loadBedModelMesh(configViewModel_->bedModelFile());
  // U02 (BEDSHAPE-DLG): mirror the model path so the BedShapeDialog Model
  // group seeds from the same source as the viewport mesh.
  {
    const QString modelFile = configViewModel_->bedModelFile();
    const QUrl modelUrl = modelFile.isEmpty() ? QUrl() : QUrl::fromLocalFile(modelFile);
    if (modelUrl != m_bedModelUrl)
      m_bedModelUrl = modelUrl;
  }

  // v5.16 (BEDTYPE-TEX): BBL gates + shared asset dir.
  m_bedTypeTexturesActive = configViewModel_->bedTypeTexturesActive();
  m_bedCaliLinesActive = configViewModel_->bedCaliLinesActive();
  m_bedTypeImagesDir = configViewModel_->bedTypeImagesDir();

  syncExtruderPrintSnapshot();
  // Multi-nozzle batch B: a preset switch re-derives the parallel surface
  // (roster, effective mode, zone layout); B2 (v2.5.3): the collision-volume
  // prism overlay re-resolves for the new printer profile.
  refreshImexParallelZones();
  refreshCollisionVolumes();
  emit bedShapeChanged();
  emit stateChanged();
}

QUrl EditorViewModel::bedTextureUrl() const { return m_bedTextureUrl; }
QUrl EditorViewModel::bedModelUrl() const { return m_bedModelUrl; }

int EditorViewModel::currentPlateBedType() const
{
  return plateBedType(currentPlateIndex());
}

QStringList EditorViewModel::bedTypeLabels() const
{
  // Q11-④: the single bed-type label source, indexed by the libslic3r
  // BedType enum (third_party PrintConfig.hpp:404-412: btDefault=0,
  // btPC=1, btEP=2, btPEI=3, btPTE=4, btPCT=5, btSuperTack=6; btCount=7 is
  // a sentinel — the plate's curr_bed_type is a ConfigOptionEnum<BedType>
  // whose serialize() indexes the 6-entry names array without a runtime
  // bounds check, so nothing outside [0, btCount) may be written).
  // Names follow the s_keys_map_BedType / enum_labels semantics
  // (PrintConfig.cpp:506-514: btPC=Cool Plate, btEP=Engineering Plate,
  // btPEI=High Temp Plate, btPTE=Textured PEI, btPCT=Textured Cool,
  // btSuperTack=Supertack). QML combos must render this list — no local
  // copies (the previous hand tables were misaligned with this order and
  // offered a fabricated 8th "自定义" value that serialized out of bounds).
  return {
      tr("跟随全局"),        // btDefault — inherit the project/preset default
      tr("PC 冷感板"),       // btPC — Cool Plate
      tr("工程板"),          // btEP — Engineering Plate
      tr("光滑高温 PEI"),    // btPEI — Smooth High Temp Plate
      tr("纹理 PEI"),        // btPTE — Textured PEI Plate
      tr("纹理冷感板"),      // btPCT — Textured Cool Plate
      tr("Supertack"),       // btSuperTack
  };
}

QByteArray EditorViewModel::loadBedModelMesh(const QString &stlPath) const
{
  // v5.16 (BEDMODEL): loads the printer frame STL and packs a triangle
  // stream in scene coordinates (x, height=z_stl, depth=y_stl — the same
  // slic3r->GL mapping ProjectService::meshData applies). Offsets stay
  // renderer-side (upstream Bed3D::update_model_offset shifts by the plate
  // position and -0.44 on Z).
  if (stlPath.isEmpty())
    return {};
  Slic3r::TriangleMesh mesh;
  if (!mesh.ReadSTLFile(stlPath.toStdString().c_str()))
    return {};
  const auto &its = mesh.its;
  if (its.indices.empty())
    return {};
  const quint32 vertexCount = quint32(its.indices.size() * 3);
  if (vertexCount > 20u * 1000u * 1000u)
    return {};
  QByteArray bytes(int(4 + vertexCount * 3 * 4), Qt::Uninitialized);
  char *out = bytes.data();
  std::memcpy(out, &vertexCount, 4);
  out += 4;
  for (const auto &face : its.indices) {
    for (int k = 0; k < 3; ++k) {
      const Slic3r::Vec3f &v = its.vertices[size_t(face(k))];
      // AXES-ROT 2026-10-10: GL.z = -stl.y（旋转而非镜像，与 meshData 一致）
      const float coords[3] = {v.x(), v.z(), -v.y()};
      std::memcpy(out, coords, 12);
      out += 12;
    }
  }
  return bytes;
}

bool EditorViewModel::setFilamentColourForSlot(int slot, const QString &colour)
{
  // F1 (R1C-10): persist onto the slot's filament preset, then refresh the
  // ProjectService active-colour mirror so extrudersColors()/swatches and
  // the painted MMU faces pick the new colour up.
  if (!configViewModel_)
    return false;
  const bool ok = configViewModel_->setFilamentColourForSlot(slot, colour);
  if (!ok)
    return false;
  syncFilamentColours();
  emit paintDataChanged();
  emit stateChanged();
  return true;
}

void EditorViewModel::syncFilamentColours()
{
  // Phase 222 (FIL-COLOUR): read the active filament colours from
  // PresetService (via ConfigViewModel) and push them into
  // ProjectService so plateFilamentColours()/filamentCount() return the
  // configured filament set instead of the plate-config fallback (which is
  // almost always empty). The ConfigViewModel must expose presetService();
  // if not yet wired, this is a no-op.
  if (!configViewModel_ || !projectService_)
    return;
  // C6: the plater's filament slots (project colours), not every loaded
  // filament preset in the library.
  projectService_->setActiveFilamentColours(configViewModel_->slotFilamentColours());
}

// setUndoRedoManager lives in EditorPlateCoordinator.cpp (PHASE-E-SIZE; the
// undo-history wiring sits next to the plate-map commands it manages).

void EditorViewModel::setActiveCanvasType(int type)
{
  if (m_activeCanvasType == type)
    return;
  m_activeCanvasType = type;
  if (m_activeCanvasType == 2)
  {
    refreshAssembleViewDataPool();
    m_assembleViewDataPool.update(AssembleViewDataID::ModelObjectsInfo);
  }
  else
  {
    m_assembleViewDataPool.update(AssembleViewDataID::None);
  }
  emit selectionChanged();
  emit transformChanged();
}

void EditorViewModel::setExplosionRatio(float ratio)
{
  // Phase 91 (ASMEXPLODE-01): mirror upstream m_explosion_ratio
  // (GLCanvas3D.hpp:596, default 1.0). NOTIFY transformChanged (S1) drives
  // the QML slider readout AND the RhiViewport explosionRatio re-render (the
  // renderer copies m_explosionRatio in synchronize() and re-uploads with the
  // new per-volume offset on every change).
  if (qFuzzyCompare(m_explosionRatio, ratio) || !std::isfinite(ratio))
    return;
  m_explosionRatio = ratio;
  emitTransformEdited();
}

void EditorViewModel::resetExplosionRatio()
{
  // Phase 91 (ASMEXPLODE-01): mirror upstream reset_explosion_ratio()
  // (GLCanvas3D.hpp:770-771). No-op when already at default 1.0.
  if (qFuzzyCompare(m_explosionRatio, 1.0f))
    return;
  m_explosionRatio = 1.0f;
  emitTransformEdited();
}

bool EditorViewModel::isAssemblyMeasureActivable() const
{
  // Phase 92 (ASMMEASURE-01): Assembly measurement gizmo activability. Mirrors
  // upstream GLGizmoAssembly::on_is_activable()
  // (third_party/OrcaSlicer/src/slic3r/GUI/Gizmos/GLGizmoAssembly.cpp:53-68):
  //   abs(get_explosion_ratio() - 1.0f) < 1e-2 && selection.volumes_count() >= 2
  // The gizmo is only meaningful on AssembleView (m_activeCanvasType == 2).
  // m_selectedSourceIndices is the per-object selection set; the renderer
  // treats each source object's first volume batch as the measured AABB.
  return m_activeCanvasType == 2
      && std::abs(m_explosionRatio - 1.0f) < 1e-2f
      && m_selectedSourceIndices.size() >= 2;
}

void EditorViewModel::refreshAssembleViewDataPool()
{
  const auto snapshot = m_sceneRenderStore ? m_sceneRenderStore->sceneSnapshot() : nullptr;
  const QMap<int, PrepareSceneData::ModelBounds> all =
      (snapshot && !snapshot->isEmpty())
          ? collectSourceObjectBoundsFromSnapshot(
                *snapshot,
                projectService_ ? projectService_->meshBatchInstanceTransforms()
                                : QList<QMatrix4x4>())
          : QMap<int, PrepareSceneData::ModelBounds>();
  QList<AssembleViewObjectInfo> objects;
  objects.reserve(all.size());
  for (auto it = all.constBegin(); it != all.constEnd(); ++it)
  {
    AssembleViewObjectInfo info;
    info.sourceObjectIndex = it.key();
    info.bounds = it.value();
    objects.append(info);
  }
  // The minimal-port seam: pre-fill the resource before the pool's update()
  // marks it valid (AssembleViewModelObjectsInfo::on_update is a no-op).
  m_assembleViewDataPool.model_objects_info_for_refresh()->setObjects(std::move(objects));
}

int EditorViewModel::assembleViewDataPoolObjectCountForTest() const
{
  // Phase 93 (ASMROUTE-02): test accessor. Returns 0 when the pool's
  // ModelObjectsInfo is not valid — which is itself the isolation assertion
  // (Prepare/Preview leave the pool released).
  if (const AssembleViewModelObjectsInfo *info = m_assembleViewDataPool.model_objects_info())
    return info->objects().size();
  return 0;
}

bool EditorViewModel::activateAssemblyMeasureGizmo()
{
  // Phase 92 (ASMMEASURE-01): mirror upstream GLGizmoAssembly activation
  // (Ctrl+Y, ONLY_ASSEMBLY mode; GLGizmoAssembly.cpp:45-51). Guarded by the
  // activability rule so a stale Ctrl+Y (e.g. while exploded or <2 volumes)
  // is a no-op. Returns success so QML can branch on the result.
  if (!isAssemblyMeasureActivable())
    return false;
  if (m_assemblyMeasureGizmoActive)
    return true;
  m_assemblyMeasureGizmoActive = true;
  // S1: gizmo activation state is selection-plane state (the readouts derive
  // from the picked features + selection).
  emitSelectionClusterChanged();
  return true;
}

void EditorViewModel::deactivateAssemblyMeasureGizmo()
{
  // Phase 92 (ASMMEASURE-01): mirror upstream GLGizmoBase deactivation.
  if (!m_assemblyMeasureGizmoActive)
    return;
  m_assemblyMeasureGizmoActive = false;
  // S1: see activateAssemblyMeasureGizmo.
  emitSelectionClusterChanged();
}

QList<int> EditorViewModel::assemblyMeasureSelectedSourceIndices() const
{
  // Phase 92 (ASMMEASURE-02): the first two selected source indices, fed to the
  // RhiViewport overlay (assemblyMeasureSelectedA/B) so the renderer knows which
  // two volumes to annotate. Order follows the QSet iteration order; the
  // measurement is symmetric so order does not affect the distance/angle.
  QList<int> result;
  result.reserve(2);
  for (int idx : m_selectedSourceIndices)
  {
    if (result.size() >= 2)
      break;
    result.append(idx);
  }
  return result;
}

QString EditorViewModel::assemblyMeasureDistanceText() const
{
  // X3: the readout truth is the picked-feature flow (upstream GLGizmoMeasure
  // two-click measure via MeasureEngine::measureFeatures =
  // Measure::get_measurement): direct distance when the feature pair has one,
  // else the perpendicular distance. With no picked features there is NO
  // readout — the Phase 92 AABB-center approximation is retired (see
  // AssemblyMeasureGeometry.h; the AABB centers only anchor the renderer's
  // dimension leader line now).
  if (!m_assemblyMeasureGizmoActive)
    return {};
  if (m_measureReadout.valid)
  {
    if (m_measureReadout.hasDirectDistance)
      return AssemblyMeasureGeometry::formatDistance(m_measureReadout.directDistance);
    if (m_measureReadout.hasPerpendicularDistance)
      return AssemblyMeasureGeometry::formatDistance(m_measureReadout.perpendicularDistance);
  }
  return {};
}

QString EditorViewModel::assemblyMeasureAngleText() const
{
  // X3: real feature-to-feature angle from the picked-feature flow
  // (Measure::AngleAndEdges via MeasureEngine). No picked features -> no
  // readout. The Phase 92 longest-AABB-axis angle is retired: a world AABB
  // loses object rotation, so that value was structurally confined to
  // 0 deg / 90.000 deg regardless of the true geometry.
  if (!m_assemblyMeasureGizmoActive)
    return {};
  if (m_measureReadout.valid && m_measureReadout.hasAngle)
    return AssemblyMeasureGeometry::formatAngle(m_measureReadout.angleDeg);
  return {};
}

QVector3D EditorViewModel::assemblyMeasureDistanceXyz() const
{
  // X3: per-axis XYZ delta from the picked-feature readout
  // (Measure::MeasurementResult.distance_xyz). No picked features -> zero
  // vector (the QML binds on length/validity of the other readouts).
  if (!m_assemblyMeasureGizmoActive)
    return {};
  if (m_measureReadout.valid && m_measureReadout.hasDistanceXyz)
    return m_measureReadout.distanceXyz;
  return {};
}

QString EditorViewModel::assemblyMeasurePlaneText() const
{
  // X3: the Phase 92 "plane count = selected volumes" approximation is
  // retired. The text now counts PICKED FEATURES in the two-click flow (the
  // stashed "from" feature + the current hover), mirroring the upstream
  // selection counter. No QML consumer currently binds this property (it
  // stays declared per the QmlUiAuditTests lock); without libslic3r the
  // count falls back to 0.
  if (!m_assemblyMeasureGizmoActive)
    return {};
  int picked = 0;
  if (m_measureFromFeatureValid)
    ++picked;
  if (m_measureHoverFeatureKind != 0)
    ++picked;
  // "选中 N 平面" — emit as \uXXXX escapes (ASCII-only source per AGENTS.md).
  return QString::fromUtf8(u8"\u9009\u4e2d ") + QString::number(picked)
         + QString::fromUtf8(u8" \u5e73\u9762");
}

// Phase 114 (MEASURE-03): real feature-picking measurement readout text
// getters (ME-04). Each formats to upstream precision (3 decimals + unit/
// glyph, mirroring GLGizmoMeasure.cpp:24 format_double + the
// ClipboardAngle/ClipboardDistance* rows at GLGizmoMeasure.cpp:1996,2009,
// 2022,2031). Empty when no valid readout is cached (the valid gate is
// measureReadoutValid()).
QString EditorViewModel::measureAngleText() const
{
  if (!m_measureReadout.valid || !m_measureReadout.hasAngle)
    return {};
  // Upstream format_double(rad2deg(angle)) + degree glyph
  // (GLGizmoMeasure.cpp:1996).
  return QString::number(m_measureReadout.angleDeg, 'f', 3) +
         QString::fromUtf8(u8"\u00b0");
}

QString EditorViewModel::measurePerpendicularDistanceText() const
{
  if (!m_measureReadout.valid || !m_measureReadout.hasPerpendicularDistance)
    return {};
  // Upstream "Perpendicular distance" row (distance_infinite,
  // GLGizmoMeasure.cpp:2009): value + " mm".
  return QString::number(m_measureReadout.perpendicularDistance, 'f', 3) +
         QStringLiteral(" mm");
}
// the cleanup. Defined here (not = default in the header) so the compiler
// does NOT instantiate the deleter at the header's point of incomplete type.
EditorViewModel::~EditorViewModel()
{
  // AU-1 review: cancel and detach instead of joining. The worker touches
  // only job copies + the shared cancel flag (never this object or
  // ProjectService), and the stopcondition lets it abandon the pack at the
  // next nester checkpoint; destroying the watcher merely stops observing
  // the future, so teardown never waits on a nesting run. The job/cancel
  // shared_ptrs captured by the worker keep the copies alive until it exits.
  if (m_pendingArrange && m_pendingArrange->cancel)
    m_pendingArrange->cancel->store(true);
  if (m_arrangeWatcher)
  {
    disconnect(m_arrangeWatcher, nullptr, this, nullptr);
    delete m_arrangeWatcher;
    m_arrangeWatcher = nullptr;
  }
}

namespace
{
  // Identity of the render batches the mesh blob is built from: model object
  // count plus the object/volume/instance tuple of every batch, in blob order.
  // Two equal signatures mean the resident blob still pairs with the live
  // model; a different one means the scene topology moved.
  QList<int> renderBatchSignature(const ProjectService *service)
  {
    QList<int> signature;
    if (!service)
      return signature;
    const ProjectService::MeshBatchRenderTables tables = service->meshBatchRenderTables();
    signature.reserve(1 + tables.sourceObjectIndices.size() * 3);
    signature.append(service->modelCount());
    for (int i = 0; i < tables.sourceObjectIndices.size(); ++i)
    {
      signature.append(tables.sourceObjectIndices.at(i));
      signature.append(tables.volumeIndices.at(i));
      signature.append(tables.instanceIndices.at(i));
    }
    return signature;
  }
}
void EditorViewModel::undo()
{
  if (m_undoManager)
  {
    const QList<int> signatureBefore = renderBatchSignature(projectService_);
    m_undoManager->undo();
    // Commands that add / remove / reorder objects or instances (clone, add,
    // move, snapshot restore, instance count ...) act on the service directly
    // and do not re-produce the mesh blob; without this the resident blob and
    // the live per-batch channel disagree in batch count and the renderer
    // draws nothing. Pure transform undo keeps the signature and stays on the
    // transform channel (S3 contract), so it never re-freezes the plate shift.
    if (renderBatchSignature(projectService_) != signatureBefore)
      rebuildAndNotify();
    else
      syncSceneRenderStoreTransforms();
    // v5.16 (CIRC-01): upstream invalidates slicing on any undo (TakeSnapshot
    // restore marks plates dirty) while keeping persistent Print slots so
    // Print::apply can incrementally diff unchanged objects.
    invalidateSliceResultsForConfigChange(-1);
  }
}

void EditorViewModel::redo()
{
  if (m_undoManager)
  {
    const QList<int> signatureBefore = renderBatchSignature(projectService_);
    m_undoManager->redo();
    if (renderBatchSignature(projectService_) != signatureBefore)
      rebuildAndNotify();
    else
      syncSceneRenderStoreTransforms();
    invalidateSliceResultsForConfigChange(-1);
  }
}

void EditorViewModel::clearUndoStack()
{
  if (m_undoManager)
    m_undoManager->clear();
}

bool EditorViewModel::canUndo() const
{
  return m_undoManager ? m_undoManager->canUndo() : false;
}

bool EditorViewModel::canRedo() const
{
  return m_undoManager ? m_undoManager->canRedo() : false;
}

void EditorViewModel::restoreSelection(const QSet<int> &sourceIndices, int primaryIndex)
{
  simplifyPreviewCancel();
  m_selectedSourceIndices = sourceIndices;
  m_primarySelectedSourceIndex = primaryIndex;
  // Clear volume selection when restoring object-level selection
  m_selectedVolumeObjectSourceIndex = -1;
  m_selectedVolumeIndices.clear();
  m_selectedVolumeIndex = -1;
  ensureValidObjectSelection(false);
  // S1: selection edits fan the transform cluster too -- the
        // manipulation panel re-reads the new selection's transform.
        emitSelectionClusterChanged();
}

void EditorViewModel::rebuildAndNotify()
{
  rebuildObjectEntriesFromService();
  ensureValidObjectSelection(true);
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  // Cut-connector pins are scene state: after any structural rebuild (the
  // SceneSnapshotCommand undo/redo of a Cut restoring the pinned object,
  // loads, deletes) the cached pin-marker blob and the count property must
  // re-read the restored object exactly like upstream's Cut gizmo
  // re-reading mo->cut_connectors on data_changed (GLGizmoCut.cpp:479...).
  // Without this an undo leaves stale/empty markers and a stale
  // advancedCutConnectorCount until the user re-selects.
  rebuildAdvancedCutConnectorMarkers();
  emit cutToolChanged();
  emit stateChanged();
}

EditorViewModel::EditorViewModel(ProjectService *projectService, SliceService *sliceService, QObject *parent)
    : QObject(parent), projectService_(projectService), sliceService_(sliceService)
{
  // X6: the scene-tree bridge is created once per VM (sceneTreeModel is a
  // CONSTANT property). It subscribes to the S1 clusters itself; nothing else
  // re-creates it on load/unload (the model rebuilds its node tree off
  // topology/plate signals instead).
  m_ownedSceneRenderStore = new OWzx::SceneRenderStore(this);
  m_sceneRenderStore = m_ownedSceneRenderStore;
  m_sceneTreeModel = new SceneTreeModel(this, projectService_, this);
  m_sceneSelectionVm = new OWzx::SceneSelectionViewModel(this, this);
  m_transformGizmoVm = new OWzx::TransformGizmoViewModel(this, this);
  m_plateVm = new OWzx::PlateViewModel(this, this);
  m_meshToolVm = new OWzx::MeshToolViewModel(this, this);

  connect(this, &EditorViewModel::stateChanged, this, [this]()
          {
            m_measureDimensionsDirty = true;
            emit workspaceStatusChanged();
            emit sliceReadinessChanged();
            emit historyAndClipboardChanged();
          });
  connect(this, &EditorViewModel::transformChanged, this, [this]()
          {
            m_measureDimensionsDirty = true;
            syncSceneRenderStoreTransforms();
          });

  // Viewport warning scan (upstream check_outside_state): triggered only by
  // geometry, transform, plate, or bed changes -- never by unrelated tool setters.
  connect(this, &EditorViewModel::sceneTopologyChanged, this, [this]()
          { checkViewportWarnings(); });
  connect(this, &EditorViewModel::transformChanged, this, [this]()
          { checkViewportWarnings(); });
  connect(this, &EditorViewModel::plateChanged, this, [this]()
          { checkViewportWarnings(); });
  connect(this, &EditorViewModel::bedShapeChanged, this, [this]()
          { checkViewportWarnings(); });

  // S1: the projectChanged relay maps a service-level model mutation onto
  // the cluster fanout (any field may have changed). Drag frames never reach
  // this relay: the gizmo drag paths suppress the per-frame projectChanged
  // spray (QSignalBlocker around the transform writes; see
  // applyGizmoMoveDelta) and the single move-end emission arrives through
  // the TransformCommand push instead.
  connect(projectService_, &ProjectService::projectChanged, this, [this]()
          {
        simplifyPreviewCancel();
        statusText_ = QStringLiteral("已更新项目对象");
        // Phase 220 (HOLLOW-REFRESH): a project change can alter the selected
        // object's drain holes. Guarded by try-catch + a valid-selection check
        // because projectChanged fires mid-load (model half-constructed) where
        // objectDrainHoles could touch an invalid object index.
        try {
          if (primarySelectedSourceIndex(this) >= 0) {
            rebuildHollowMarkerData();
            emit hollowDataChanged();
          }
        } catch (...) { /* model mid-mutation: skip this refresh */ }
        emitSceneTopologyClusterChanged(); });

  // S1: a plate switch re-derives BOTH the plate view (currentPlateIndex /
  // activePlateObjectIndices) and the selection (ensureValidObjectSelection
  // mutates the selected set silently), so the relay emits the plate and the
  // selection clusters together.
  connect(projectService_, &ProjectService::gcode3mfExportFinished, this,
          &EditorViewModel::onGcode3mfExportFinished);
  connect(projectService_, &ProjectService::project3mfExportFinished, this,
          &EditorViewModel::onProject3mfExportFinished);

  connect(projectService_, &ProjectService::plateSelectionChanged, this, [this]()
          {
        if (sliceService_ && projectService_)
          sliceService_->activatePlateResult(projectService_->currentPlateIndex());
        ensureValidObjectSelection(true);
        // Phase 220: plate switch changes the selected object set, so the
        // hollow markers must be rebuilt for the new plate's object.
        try {
          if (primarySelectedSourceIndex(this) >= 0) {
            rebuildHollowMarkerData();
            emit hollowDataChanged();
          }
        } catch (...) { /* skip on half-constructed model */ }
        emitPlateClusterChanged();
        // S1: plateSelectionChanged IS the switch -- the narrow signal rides
        // with the plate cluster so the QML per-switch hooks fire.
        emit currentPlateIndexChanged();
        // Multi-nozzle batch B: the parallel surface (effective mode + zone
        // layout) is per-plate; a switch re-derives it. B2 (v2.5.3): the
        // collision-volume prism overlay is per-plate too.
        refreshImexParallelZones();
        refreshCollisionVolumes();
        emitSelectionClusterChanged(); });

  connect(sliceService_, &SliceService::slicingChanged, this, [this]()
          {
    if (sliceService_->slicing())
    {
      m_sliceResultPlateIndex = -1;
      m_sequentialClearanceOutline.clear();
      m_sequentialClearanceFill.clear();
      m_sequentialHeightFill.clear();
      // P15.11: the payload being replaced is stale, so a drag in progress
      // must not restore it at drag end (the next debounced tick repaints the
      // live preview streams).
      m_validationClearanceOutline.clear();
      m_validationClearanceFill.clear();
      m_validationClearanceHeightFill.clear();
      emit sequentialClearanceChanged();
    }
        statusText_ = sliceService_->slicing() ? QStringLiteral("切片中...") : QStringLiteral("切片完成");
        emit stateChanged(); });

  connect(sliceService_, &SliceService::progressChanged, this, [this]()
          {
            emit sliceProgressChanged();
            emit sliceReadinessChanged();
          });
  connect(sliceService_, &SliceService::progressUpdated, this, [this](int percent, const QString &label)
          {
        statusText_ = QStringLiteral("%1... %2%").arg(label).arg(percent);
        emit workspaceStatusChanged();
        emit sliceReadinessChanged();
        emit sliceProgressChanged(); });
  connect(sliceService_, &SliceService::sliceFailed, this, [this](const QString &message)
          {
      m_sliceResultPlateIndex = -1;
      m_sliceAllQueue.clear();
      m_slicingAll = false;
      m_parallelSliceAllActive = false;
      // FB-R7-09: deterministic failure signal for the print dialog's
      // on-demand slice (replaces the stateChanged polling that raced).
      emit sliceFailed(message);
      // Phase 239 (ENGN-01): a failed auto-reslice/reuse must not strand the
      // pending preview switch (upstream stays on the plater with the error
      // notification visible).
      m_pendingPreviewAfterSlice = false;
      m_previewReusedPreviousGcode = false;
      // MP9-followup: latch the persistent failure badge onto the plate the
      // failed slice belonged to (upstream SLICE_FAILED clears only on a
      // successful re-slice).
      if (m_activeSlicePlateIndex >= 0
          && !m_failedPlateIndices.contains(m_activeSlicePlateIndex)) {
        m_failedPlateIndices.insert(m_activeSlicePlateIndex);
        emit plateChanged();
      }
        statusText_ = message;
        emit stateChanged(); });
  // MP9 (dev plan 多盘 2026-10-20): the Select Plate rail's per-plate
  // badges (slicing spinner / sliced check) ride the plate cluster
  // carrier -- slice start/stop changes the current plate's badge state.
  connect(sliceService_, &SliceService::sliceStateChanged, this, [this]()
          {
            emit plateChanged();
            // MP9-followup: progress resets to 0 on state transitions so the
            // rail's percentage does not linger at the old run's value.
            emit sliceProgressChanged();
          });
  // U14: the duration label stays in SliceService's per-plate record (the
  // worker fills estimatedTimeLabel_ before this signal); the VM no longer
  // keeps its own copy. sliceEstimatedTime() reads the active record.
  connect(sliceService_, &SliceService::sliceFinished, this, [this](const QString &)
          {
      m_sliceResultPlateIndex = sliceService_ ? sliceService_->resultPlateIndex() : -1;
    // Track per-plate slice state
    if (m_sliceResultPlateIndex >= 0) {
      m_slicedPlateIndices.insert(m_sliceResultPlateIndex);
      m_stalePlateIndices.remove(m_sliceResultPlateIndex);
      // MP9-followup: success clears the plate's persistent failure badge.
      if (m_failedPlateIndices.remove(m_sliceResultPlateIndex))
        emit plateChanged();
      // MP9: the rail's SLICED badge appears now.
      emit plateChanged();
    }
    if (m_parallelSliceAllActive)
    {
      // Final completion/activation is driven by sliceAllCompleted once every
      // concurrent plate has settled on the GUI thread.
    }
    else if (m_slicingAll && !m_sliceAllQueue.isEmpty())
    {
      statusText_ = QStringLiteral("切片完成，继续下一平板...");
      emit stateChanged();
      continueSliceAllQueue();
    }
    else if (m_slicingAll)
    {
      m_slicingAll = false;
      statusText_ = QStringLiteral("全部平板切片完成");
      emit stateChanged();
    }
    else
    {
      statusText_ = QStringLiteral("切片完成");
      emit stateChanged();
    }
    // G-03: hand the fresh G-code to the print flow (PrintDialog continues
    // into SelectMachineDialog without demanding a prior manual slice).
    {
      const QString gcodePath = sliceService_ ? sliceService_->outputPath() : QString{};
      if (!gcodePath.isEmpty() && !m_parallelSliceAllActive)
        emit printSliceReady(gcodePath);
    }
    // Phase 239 (ENGN-01/02): complete the pending page switch that
    // switchToPreview() armed before kicking the reslice / previous-G-code
    // reuse (upstream reload_print lands in preview once the background
    // process completes). Emitted LAST so every result state above is
    // already consistent when the page flips.
    if (m_pendingPreviewAfterSlice && !m_parallelSliceAllActive)
    {
      m_pendingPreviewAfterSlice = false;
      emit previewRequested();
    } });
  connect(sliceService_, &SliceService::plateSliceFailed, this,
          [this](int failedPlateIndex, const QString &errorText)
          {
            if (failedPlateIndex >= 0 && !m_failedPlateIndices.contains(failedPlateIndex)) {
              m_failedPlateIndices.insert(failedPlateIndex);
              emit plateChanged();
            }
            if (!errorText.isEmpty()) {
              statusText_ = errorText;
              emit workspaceStatusChanged();
            }
          });
  connect(sliceService_, &SliceService::sliceAllCompleted, this,
          [this](int succeededCount, int failedCount)
          {
            m_parallelSliceAllActive = false;
            m_slicingAll = false;
            statusText_ = (failedCount == 0)
                ? QStringLiteral("全部平板切片完成")
                : QStringLiteral("全部平板切片完成（成功 %1，失败 %2）")
                      .arg(succeededCount).arg(failedCount);
            emit stateChanged();
            emit plateChanged();
            if (succeededCount > 0) {
              const QString gcodePath = sliceService_ ? sliceService_->outputPath() : QString{};
              if (!gcodePath.isEmpty())
                emit printSliceReady(gcodePath);
              if (m_pendingPreviewAfterSlice) {
                m_pendingPreviewAfterSlice = false;
                emit previewRequested();
              }
            }
          });
  // Phase 100 (WTREAD-01): deliver the captured-by-value wipe-tower geometry
  // (from Print::wipe_tower_data(), read in the SliceService worker) to the
  // six wipeTower* Q_PROPERTYs above. The slot applies the has_wipe_tower()
  // gate (WTREAD-02): single-material slices keep showWipeTower=false and do
  // not push placeholder dims as "real" geometry.
  connect(sliceService_, &SliceService::wipeTowerGeometryReady,
          this, &EditorViewModel::onWipeTowerGeometryReady);
  // Phase 108 (FMAP-01): deliver the captured-by-value filament-map auto-
  // recommendation (from Print::get_filament_maps(), read in the SliceService
  // worker) to the three auto* Q_PROPERTYs above. The slot applies the valid
  // gate (mirrors WTREAD-02): when result.valid is false, hasAutoFilamentMap
  // stays false and no stale map leaks to the Phase 110 UI.
  connect(sliceService_, &SliceService::filamentMapReady,
          this, &EditorViewModel::onFilamentMapReady);
  connect(sliceService_, &SliceService::sequentialPrintClearanceReady,
          this, &EditorViewModel::onSequentialPrintClearanceReady);
  // P15.11: 150 ms debounce for the drag-time clearance preview. Each
  // applyGizmo*Delta restarts the timer; the timeout dispatches the
  // value-only compute on QtConcurrent (upstream recomputes per mouse move,
  // GLCanvas3D.cpp:4248, debounced here to bound the hull rebuild rate).
  m_dragClearanceTimer = new QTimer(this);
  m_dragClearanceTimer->setSingleShot(true);
  m_dragClearanceTimer->setInterval(150);
  connect(m_dragClearanceTimer, &QTimer::timeout,
          this, &EditorViewModel::dispatchDragSequentialClearanceCompute);
  connect(projectService_, &ProjectService::loadProgressUpdated, this, [this](int progress, const QString &stageText)
          {
    if (projectService_->loading())
      statusText_ = QStringLiteral("%1... %2%").arg(stageText).arg(progress);
    emit stateChanged(); });
  connect(projectService_, &ProjectService::loadingChanged, this, [this]()
          {
    // S1: the busy flags (loading/loadProgress) re-evaluate off the busy
    // cluster now; the umbrella stays for the transition consumers.
    emit busyStateChanged();
    if (!projectService_->loading())
      emit stateChanged(); });
  connect(projectService_, &ProjectService::loadFinished, this, [this](bool success, const QString &message)
          {
            if (success)
    {
    m_collapsedGroupKeys.clear();
    m_collapsedObjectSourceIndices.clear();
      // Phase 237 (VIEW-04): upstream post-load cleanup for model imports —
      // zero-volume objects are removed first (Model::
      // removed_objects_with_zero_volume, Plater.cpp:4231-4233), then the
      // saved-unit inference runs (Plater.cpp:4237-4253). Both are gated on
      // !is_project_file upstream; OWzx marks loadFile-driven imports with
      // m_pendingLoadIsModelImport (project opens route through loadProject).
      const bool wasModelImport = m_pendingLoadIsModelImport;
      m_pendingLoadIsModelImport = false;
      if (wasModelImport && projectService_)
      {
        const int removedZeroVolume = projectService_->removeObjectsWithZeroVolume();
        if (removedZeroVolume > 0)
          emit zeroVolumeObjectsRemoved(removedZeroVolume);
      }
      rebuildObjectEntriesFromService();
      ensureValidObjectSelection(true);
      statusText_ = QStringLiteral("已加载 %1 个模型，%2 个平板").arg(m_objects.size()).arg(projectService_->plateCount());
      refreshMeshCacheAndFitHint();
      // Phase 236 (DLG-03): after a successful .obj import, collect the mtl
      // diffuse colors and offer the extruder mapping (upstream
      // ObjImportColorDialog). Only multi-color files raise the prompt — a
      // missing .mtl or a single color imports silently.
      if (!m_pendingObjCheckPath.isEmpty() && projectService_)
      {
        const QStringList colors = projectService_->objMtlColors(m_pendingObjCheckPath);
        const int newObjectIndex = projectService_->modelCount() - 1;
        if (colors.size() > 1 && newObjectIndex >= m_preLoadModelCount)
        {
          QVariantList colorVariants;
          colorVariants.reserve(colors.size());
          for (const QString &color : colors)
            colorVariants.append(color);
          m_pendingObjColors = colorVariants;
          m_pendingObjObjectIndex = newObjectIndex;
          QString objectName;
          const QStringList names = projectService_->objectNames();
          if (newObjectIndex >= 0 && newObjectIndex < names.size())
            objectName = names.at(newObjectIndex);
          emit objColorMappingRequested(objectName);
        }
        m_pendingObjCheckPath.clear();
      }
      else
      {
        m_pendingObjCheckPath.clear();
      }
      // Phase 237 (VIEW-04): saved-unit inference for the freshly imported
      // objects (upstream checks the whole loaded-file model and prompts
      // once per file, Plater.cpp:4237-4253; meters is checked before
      // imperial, which loadedObjectUnitHint mirrors). FB-R7-01: a plain
      // import into a non-empty project now MERGES into the scene instead
      // of replacing it, so the objects belonging to the file just loaded
      // start at the pre-load count; on the replace path every current
      // object belongs to the file. Only the first tripping object is
      // surfaced — the confirm dialog applies per object.
      if (wasModelImport && projectService_)
      {
        const QStringList names = projectService_->objectNames();
        const int modelCount = projectService_->modelCount();
        const int firstImportedObject = projectService_->lastImportMergedIntoScene()
            ? qMax(0, m_preLoadModelCount) : 0;
        for (int i = firstImportedObject; i < modelCount; ++i)
        {
          const int unitHint = projectService_->loadedObjectUnitHint(i);
          if (unitHint != 0)
          {
            emit unitConversionPromptRequested(
                i, unitHint, i < names.size() ? names.at(i) : QString());
            break;
          }
        }
      }
    }
    else
    {
      statusText_ = message;
      m_selectedSourceIndices.clear();
      m_primarySelectedSourceIndex = -1;
      m_selectedVolumeObjectSourceIndex = -1;
      m_selectedVolumeIndices.clear();
      m_selectedVolumeIndex = -1;
      m_fitHint = QVector4D();
      if (m_sceneRenderStore)
        m_sceneRenderStore->clearSceneSnapshot();
      m_cachedMeshBatchSourceObjectIndices.clear();
    }
    // S1: a load replaces the whole scene (mesh blob, batch tables,
    // selection, plate views) -- cluster fanout, not the bare umbrella. A
    // load also (re)sets the current plate to the service's default, so the
    // narrow switch signal rides along.
    emit currentPlateIndexChanged();
    emitSceneTopologyClusterChanged(); });

  // U13: archive-import continuation. importArchiveEntries used to spin
  // QCoreApplication::processEvents() between entries (up to 10s busy-wait
  // with full user-input reentrancy mid-import). The sequence now rides the
  // service's own terminal signal: this connection is registered AFTER the
  // loadFinished handler above, so each entry's post-load rebuild runs
  // before the next entry is dispatched. Success and plain failures advance
  // the queue; a user cancel stops the sequence (upstream load_files returns
  // on cancel instead of loading the remaining files).
  connect(projectService_, &ProjectService::loadFinished, this,
          [this](bool success, const QString &message)
          {
            Q_UNUSED(message)
            if (!m_archiveImportActive)
              return;
            if (success)
              ++m_archiveImportedCount;
            else if (projectService_->lastLoadWasCanceled())
            {
              // User cancelled this entry's load: stop the sequence instead
              // of dispatching the remaining entries (upstream load_files
              // returns on cancel), then allow a fresh import to start.
              finishArchiveImportSequence();
              return;
            }
            startNextArchiveImport();
          });

  // Restore bed shape from QSettings (对齐上游 bed_shape persistence)
  {
    QSettings s;
    m_bedWidth = s.value(QStringLiteral("bed/width"), 220.0f).toFloat();
    m_bedDepth = s.value(QStringLiteral("bed/depth"), 220.0f).toFloat();
    m_bedMaxHeight = s.value(QStringLiteral("bed/maxHeight"), 300.0f).toFloat();
    m_bedOriginX = s.value(QStringLiteral("bed/originX"), 0.0f).toFloat();
    m_bedOriginY = s.value(QStringLiteral("bed/originY"), 0.0f).toFloat();
    m_bedShapeType = s.value(QStringLiteral("bed/shapeType"), 0).toInt();
    m_bedDiameter = s.value(QStringLiteral("bed/diameter"), 220.0f).toFloat();
  }
  // FB-R2-06: single bed source -- every bed edit (preset sync, BedShapeDialog,
  // restore) reaches the project service's plate geometry through this one hook.
  connect(this, &EditorViewModel::bedShapeChanged, this,
          [this]() { syncProjectBedSize(); });
  syncProjectBedSize();
}
void EditorViewModel::syncProjectBedSize()
{
  // Circle / custom beds keep the previous plate footprint (the viewport is
  // driven by bedDiameter / the imported outline; the fork has no polygon
  // plate mesh -- registered delta, unchanged).
  if (!projectService_ || m_bedShapeType != 0)
    return;
  projectService_->setBedSize(int(std::lround(m_bedWidth)),
                              int(std::lround(m_bedDepth)));
}

// ── S1 (2026-10-15): cluster emission helpers ──────────────────────────────
// The emission matrix documented in the signals block. Every helper still
// emits the stateChanged umbrella: during the S1 transition the umbrella is
// the compatibility carrier for consumers that have not migrated to the
// cluster signals yet (BackendContext shell gates, status bindings). Only
// the per-frame gizmo drag path (applyGizmo*Delta with an active drag) emits
// a bare transformChanged() -- that suppression is the cure for the audit's
// "every drag frame re-delivers the whole page" disease.

void EditorViewModel::emitTransformEdited()
{
  emit transformChanged();
  emit stateChanged();
}

void EditorViewModel::emitSelectionClusterChanged()
{
  emit selectionChanged();
  // The manipulation panel / measure readouts re-read the (possibly new)
  // selection's transform, so a selection edit also refreshes the transform
  // channel consumers.
  emit transformChanged();
  if (m_activePaintKind >= 0)
    emit paintDataChanged();
  emit stateChanged();
}

void EditorViewModel::emitPlateClusterChanged()
{
  emit plateChanged();
  emit stateChanged();
}

void EditorViewModel::emitSceneTopologyClusterChanged()
{
  emit sceneTopologyChanged();
  // A topology change re-shapes every downstream view: the transform channel
  // gains/loses batches, the selection may be revalidated by the caller, the
  // plate object lists change. Fan out to all clusters + the umbrella.
  emit transformChanged();
  emit selectionChanged();
  emit plateChanged();
  emit stateChanged();
}

void EditorViewModel::emitPaintClusterChanged()
{
  // S1: the paint/flatten-gizmo config plane. paintDataChanged is the
  // pre-existing named carrier (paintOverlayData/extrudersColors et al.);
  // the re-pointed brush/MMU/flatten properties ride it now too.
  emit paintDataChanged();
  emit stateChanged();
}


QString EditorViewModel::projectName() const { return projectService_ ? projectService_->projectName() : QString(); }
int EditorViewModel::modelCount() const { return projectService_ ? projectService_->modelCount() : 0; }
int EditorViewModel::plateCount() const { return projectService_ ? projectService_->plateCount() : 0; }
int EditorViewModel::maxPlateCount() const { return OWzx::kMaxPlateCount; }
int EditorViewModel::currentPlateIndex() const { return projectService_ ? projectService_->currentPlateIndex() : 0; }
QVariantList EditorViewModel::activePlateObjectIndices() const
{
  QVariantList indices;
  if (!projectService_)
    return indices;

  const QList<int> plateIndices = projectService_->currentPlateObjectIndices();
  indices.reserve(plateIndices.size());
  for (int objectIndex : plateIndices)
    indices.append(objectIndex);
  return indices;
}

QVariantList EditorViewModel::meshBatchSourceObjectIndices() const
{
  QVariantList indices;
  indices.reserve(m_cachedMeshBatchSourceObjectIndices.size());
  for (int objectIndex : m_cachedMeshBatchSourceObjectIndices)
    indices.append(objectIndex);
  return indices;
}

QVariantList EditorViewModel::meshBatchVolumeIndices() const
{
  QVariantList indices;
  indices.reserve(m_cachedMeshBatchVolumeIndices.size());
  for (int volumeIndex : m_cachedMeshBatchVolumeIndices)
    indices.append(volumeIndex);
  return indices;
}

QVariantList EditorViewModel::meshBatchInstanceIndices() const
{
  QVariantList indices;
  indices.reserve(m_cachedMeshBatchInstanceIndices.size());
  for (const int instanceIndex : m_cachedMeshBatchInstanceIndices)
    indices.append(instanceIndex);
  return indices;
}

// P15.1/15.2 (COLOR): per-batch render-channel metadata, parallel to
// meshBatchSourceObjectIndices.
QVariantList EditorViewModel::meshBatchVolumeTypes() const
{
  QVariantList values;
  values.reserve(m_cachedMeshBatchVolumeTypes.size());
  for (const int type : m_cachedMeshBatchVolumeTypes)
    values.append(type);
  return values;
}

QVariantList EditorViewModel::meshBatchExtruderIds() const
{
  QVariantList values;
  values.reserve(m_cachedMeshBatchExtruderIds.size());
  for (const int id : m_cachedMeshBatchExtruderIds)
    values.append(id);
  return values;
}

QVariantList EditorViewModel::meshBatchPrintableFlags() const
{
  QVariantList values;
  values.reserve(m_cachedMeshBatchPrintableFlags.size());
  for (const int flag : m_cachedMeshBatchPrintableFlags)
    values.append(flag);
  return values;
}

// Phase 138 (ASM-01): per-source-object assemble offset list (GL X,Y,Z). One
// entry per source object index, matching meshBatchSourceObjectIndices ordering.
// Read via ProjectService::assembleOffset (ModelInstance::m_assemble_transformation
// offset, Model.hpp:1289). Consumed by RhiViewport on CanvasAssembleView.
QVariantList EditorViewModel::assembleOffsets() const
{
  QVariantList offsets;
  if (!projectService_)
    return offsets;
  offsets.reserve(m_cachedMeshBatchSourceObjectIndices.size());
  for (int objectIndex : m_cachedMeshBatchSourceObjectIndices)
    offsets.append(QVariant::fromValue(projectService_->assembleOffset(objectIndex)));
  return offsets;
}
// Phase 141 (DEBT-04): per-source-object assemble rotation/scale lists, parallel
// to assembleOffsets. The renderer composes the full transform in buildModelVertices
// so Rotate/Scale gizmo drags reflect in the live render (v4.8 tech debt closure).
QVariantList EditorViewModel::assembleRotations() const
{
  QVariantList rotations;
  if (!projectService_)
    return rotations;
  rotations.reserve(m_cachedMeshBatchSourceObjectIndices.size());
  for (int objectIndex : m_cachedMeshBatchSourceObjectIndices)
    rotations.append(QVariant::fromValue(projectService_->assembleRotation(objectIndex)));
  return rotations;
}
QVariantList EditorViewModel::assembleScales() const
{
  QVariantList scales;
  if (!projectService_)
    return scales;
  scales.reserve(m_cachedMeshBatchSourceObjectIndices.size());
  for (int objectIndex : m_cachedMeshBatchSourceObjectIndices)
    scales.append(QVariant::fromValue(projectService_->assembleScale(objectIndex)));
  return scales;
}
// S3 (2026-10-14): per-batch instance->world transform channel (one QMatrix4x4
// per blob batch, ProjectService::meshBatchInstanceTransforms). Deliberately
// LAZY -- every read composes from the live model state, so the S1
// transformChanged cluster emission (drag frames / emitTransformEdited /
// relay fan-out) re-evaluating the QML binding IS the transform-path refresh;
// refreshMeshCacheAndFitHint stays out of the transform family by
// construction (S3 contract narrowing).
QVariantList EditorViewModel::meshBatchInstanceTransforms() const
{
  QVariantList out;
  if (!projectService_)
    return out;
  const QList<QMatrix4x4> transforms = projectService_->meshBatchInstanceTransforms();
  out.reserve(transforms.size());
  for (const QMatrix4x4 &transform : transforms)
    out.append(QVariant::fromValue(transform));
  return out;
}

// ── S1 plate cluster: property-ized probes ─────────────────────────────────
// The audit's 板级探针属性化: the per-plate {locked, custom, name} states the
// GL icon column renders, composed live from the service exactly like the
// S3 lazy transform channel. Before this property, PreparePage kept a
// plateIconStatesCache rebuilt by a Connections-onStateChanged full re-query
// plus per-dialog dialog.closed reconnects -- both compensation layers are
// deleted; a plateChanged emission (service projectChanged relay or the VM
// write paths) re-evaluates the binding.
QVariantList EditorViewModel::plateIconStates() const
{
  QVariantList states;
  if (!projectService_)
    return states;
  const int count = projectService_->plateCount();
  states.reserve(count);
  for (int i = 0; i < count; ++i)
  {
    QVariantMap state;
    state.insert(QStringLiteral("locked"), isPlateLocked(i));
    state.insert(QStringLiteral("custom"), plateHasCustomSettings(i));
    state.insert(QStringLiteral("name"), plateName(i));
    states.append(state);
  }
  return states;
}

// MP9 (dev plan 多盘 2026-10-20): the Select Plate rail's per-plate entries.
// The upstream ImGui rail drives itself from the per-plate slice state
// machine (SliceState + thumbnail textures); the Qt side reads the same
// facts from the plate cluster (PartPlate thumbnails via
// plateThumbnailBase64, m_slicedPlateIndices via isPlateSliced, the busy
// slice from SliceService::slicing on the current plate).
QVariantList EditorViewModel::plateRailModel() const
{
  QVariantList model;
  if (!projectService_)
    return model;
  const int count = projectService_->plateCount();
  model.reserve(count);
  const bool slicing = sliceService_ && sliceService_->slicing();
  for (int i = 0; i < count; ++i)
  {
    QVariantMap entry;
    entry.insert(QStringLiteral("index"), i);
    entry.insert(QStringLiteral("name"), plateName(i));
    entry.insert(QStringLiteral("locked"), isPlateLocked(i));
    entry.insert(QStringLiteral("sliced"), isPlateSliced(i));
    entry.insert(QStringLiteral("failed"), m_failedPlateIndices.contains(i));
    entry.insert(QStringLiteral("objectCount"), plateObjectCount(i));
    entry.insert(QStringLiteral("current"), i == projectService_->currentPlateIndex());
    entry.insert(QStringLiteral("slicing"),
                 slicing && i == projectService_->currentPlateIndex());
    entry.insert(QStringLiteral("thumb"), plateThumbnailBase64(i));
    model.append(entry);
  }
  return model;
}

// PreviewPage plate-card thumbnail, property-ized with the same carrier.
// Before S1 the page kept a manual refreshPlateThumb() re-invoked from a
// Connections-onStateChanged handler -- the Q_INVOKABLE-in-a-binding gap the
// audit calls out. Thumbnail cache writes emit plateChanged (see the
// setPlate*ThumbnailFromBase64 write paths), as does a plate switch.
QString EditorViewModel::currentPlateThumbnailBase64() const
{
  return projectService_
      ? projectService_->plateThumbnailBase64(projectService_->currentPlateIndex())
      : QString();
}

QObject *EditorViewModel::sceneSelectionViewModel() const { return m_sceneSelectionVm; }
QObject *EditorViewModel::transformGizmoViewModel() const { return m_transformGizmoVm; }
QObject *EditorViewModel::plateViewModel() const { return m_plateVm; }
QObject *EditorViewModel::meshToolViewModel() const { return m_meshToolVm; }
