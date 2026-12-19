#include "core/viewmodels/editor/EditorViewModelInternal.h"

using namespace OWzx::EditorInternal;

QString EditorViewModel::statusText() const { return statusText_; }
int EditorViewModel::loadProgress() const { return projectService_ ? projectService_->loadProgress() : 0; }
bool EditorViewModel::loading() const { return projectService_ ? projectService_->loading() : false; }
bool EditorViewModel::showAllObjects() const { return m_showAllObjects; }
int EditorViewModel::objectOrganizeMode() const { return m_objectOrganizeMode; }
bool EditorViewModel::hasSelection() const
{
  return !m_selectedSourceIndices.isEmpty() || m_selectedVolumeObjectSourceIndex >= 0;
}

bool EditorViewModel::hasSelectedVolume() const
{
  return m_selectedVolumeObjectSourceIndex >= 0 && !m_selectedVolumeIndices.isEmpty();
}

int EditorViewModel::selectedVolumeCount() const
{
  return m_selectedVolumeIndices.size();
}

// Phase 198 (PHASE198): getter for the selectedVolumeIndex Q_PROPERTY. Mirrors
// the private member used by settingsTargetVolumeIndex.
int EditorViewModel::selectedVolumeIndex() const
{
  return m_selectedVolumeIndex;
}

// P15.11 (SIDEBAR-LOCAL-AXES): orientation source for the sidebar transform
// hint arrows. Upstream builds the hint transform as bbox-center translation
// times an orient matrix taken from the selected object's local axes
// (Selection.cpp:2003-2020): instance rotation for a single full object,
// instance * volume rotation for a single-volume / single-modifier
// selection. {0, 0, 0} keeps the world-axis orientation when nothing (or a
// multi-object selection) is active -- matches the manipulator fallback.
QVariantList EditorViewModel::selectedHintLocalRotation() const
{
  QVector3D rotation(0, 0, 0);
  if (!projectService_)
    return {rotation.x(), rotation.y(), rotation.z()};
  if (hasSelectedVolume() && m_selectedVolumeObjectSourceIndex >= 0)
  {
    const int volumeIndex = m_selectedVolumeIndex >= 0
                                ? m_selectedVolumeIndex
                                : (m_selectedVolumeIndices.isEmpty()
                                       ? -1
                                       : *m_selectedVolumeIndices.begin());
    if (m_coordinatesType == 1)
      rotation = projectService_->objectInstanceRotationDegrees(m_selectedVolumeObjectSourceIndex);
    else if (volumeIndex >= 0)
      rotation = projectService_->objectVolumeRotationDegrees(
          m_selectedVolumeObjectSourceIndex, volumeIndex);
  }
  else
  {
    const int objectIndex = primarySelectedSourceIndex(this);
    if (objectIndex >= 0)
      rotation = projectService_->objectInstanceRotationDegrees(objectIndex);
  }
  return {rotation.x(), rotation.y(), rotation.z()};
}

bool EditorViewModel::canOpenSelectionSettings() const
{
  if (m_selectedVolumeObjectSourceIndex >= 0)
    return m_selectedVolumeIndices.size() == 1;

  return m_selectedSourceIndices.size() == 1;
}

bool EditorViewModel::canRenameSelectedObject() const
{
  return projectService_ && !hasSelectedVolume() && m_selectedSourceIndices.size() == 1;
}

bool EditorViewModel::canDuplicateSelectedObjects() const
{
  return projectService_ && !hasSelectedVolume() && !m_selectedSourceIndices.isEmpty();
}

bool EditorViewModel::canDeleteSelection() const
{
  return projectService_ && hasSelection();
}

bool EditorViewModel::canSetSelectionPrintable() const
{
  return projectService_ && !hasSelectedVolume() && !m_selectedSourceIndices.isEmpty();
}

bool EditorViewModel::canTransformSelection() const
{
  return projectService_ && !hasSelectedVolume() && !m_selectedSourceIndices.isEmpty();
}

bool EditorViewModel::canArrangeObjects() const
{
  return projectService_ && projectService_->modelCount() > 0;
}

int EditorViewModel::availableGizmoMask() const
{
  // Phase 90 (ASMROUTE-01): AssembleView-aware gizmo routing. When the active
  // canvas is CanvasAssembleView (m_activeCanvasType == 2), do not advertise
  // the Prepare gizmos (move/rotate/scale/cut/etc.) that have no AssembleView
  // implementation yet. Phase 92 (ASMMEASURE-01) advertises ONLY the Assembly
  // measurement gizmo (GizmoAssemblyMeasure = 19), and only when activable:
  // explosion ratio ~= 1.0 AND >=2 volumes selected. Mirrors upstream
  // GLGizmoAssembly::on_is_activable (GLGizmoAssembly.cpp:53-68) and the
  // gizmos manager + snapshot selection routing on CanvasAssembleView
  // (Plater.cpp:11601,11635). Prepare (CanvasView3D) path below is unchanged.
  //
  // Phase 138 (ASM-01): widen the mask to advertise the ordinary Move/Rotate/
  // Scale gizmos (bits 0/1/2) on AssembleView when exactly one source object is
  // selected. The apply-slots (applyGizmoMoveDelta/Rotate/Scale + begin/end*Drag)
  // route these to the per-instance assemble transform (ModelInstance::
  // m_assemble_transformation, Model.hpp:1280-1294) instead of the Prepare
  // transform, so advertising them here is safe — the Prepare path is untouched.
  if (m_activeCanvasType == 2)
  {
    int assembleMask = 0;
    const bool hasSingleObject = !hasSelectedVolume() && m_selectedSourceIndices.size() == 1;
    if (hasSingleObject)
      assembleMask |= (1 << 0) | (1 << 1) | (1 << 2);  // GizmoMove / Rotate / Scale
    if (isAssemblyMeasureActivable())
      assembleMask |= (1 << 19);  // GizmoAssemblyMeasure
    return assembleMask;
  }

  int mask = 0;
  // Prepare-path enumeration covers every GizmoMode the Prepare canvas
  // advertises. Mode 19 (GizmoAssemblyMeasure) is AssembleView-routed (see
  // the branch above); P3 added mode 20 (GizmoFuzzySkin), AU-3 added mode
  // 21 (GizmoBrimEars) to this path.
  for (int mode = 0; mode <= 23; ++mode)
  {
    if (canActivateGizmo(mode))
      mask |= (1 << mode);
  }
  return mask;
}

QString EditorViewModel::settingsTargetType() const
{
  if (!canOpenSelectionSettings())
    return {};

  return m_selectedVolumeObjectSourceIndex >= 0 ? QStringLiteral("volume")
                                                : QStringLiteral("object");
}

QString EditorViewModel::settingsTargetName() const
{
  if (!projectService_ || !canOpenSelectionSettings())
    return {};

  if (m_selectedVolumeObjectSourceIndex >= 0)
  {
    const int volumeIndex = m_selectedVolumeIndex >= 0 ? m_selectedVolumeIndex : *m_selectedVolumeIndices.begin();
    return projectService_->objectVolumeName(m_selectedVolumeObjectSourceIndex, volumeIndex);
  }

  if (m_primarySelectedSourceIndex >= 0 && m_primarySelectedSourceIndex < m_objects.size())
    return m_objects[m_primarySelectedSourceIndex].name;

  return {};
}

int EditorViewModel::settingsTargetObjectIndex() const
{
  if (!canOpenSelectionSettings())
    return -1;

  return m_selectedVolumeObjectSourceIndex >= 0 ? m_selectedVolumeObjectSourceIndex
                                                : m_primarySelectedSourceIndex;
}

int EditorViewModel::settingsTargetVolumeIndex() const
{
  if (!canOpenSelectionSettings() || m_selectedVolumeObjectSourceIndex < 0)
    return -1;

  return m_selectedVolumeIndex >= 0 ? m_selectedVolumeIndex
                                    : *m_selectedVolumeIndices.begin();
}

void EditorViewModel::onSequentialPrintClearanceReady(const SequentialPrintClearance &clearance)
{
  auto pack = [](const std::vector<float> &values) {
    QByteArray bytes;
    if (!values.empty())
      bytes = QByteArray(reinterpret_cast<const char *>(values.data()),
                         qsizetype(values.size() * sizeof(float)));
    return bytes;
  };
  m_sequentialClearanceOutline = pack(clearance.collisionOutline);
  m_sequentialClearanceFill = pack(clearance.collisionFill);
  m_sequentialHeightFill = pack(clearance.heightFill);
  emit sequentialClearanceChanged();
  emit stateChanged();
}

// ---------- P15.11: drag-time sequential clearance preview ----------
// Upstream GLCanvas3D::update_sequential_clearance (GLCanvas3D.cpp:5190-5388)
// recomputes the clearance hulls per mouse displacement while the resolved
// print sequence is ByObject, and reset_sequential_print_clearance clears the
// overlay at mouse_up (GLCanvas3D.cpp:4698). The Qt port runs the same rules
// on a debounced QtConcurrent worker over value-only captures.

void EditorViewModel::beginDragSequentialClearance()
{
  m_dragClearanceActive = false;
  if (!projectService_ || m_activeCanvasType != 0)
    return;
  // Upstream gate: preview only while the resolved sequence is ByObject
  // (GLCanvas3D.cpp:5192-5195 prints_sequence == ByLayer -> return).
  if (resolvedPlatePrintSequence(currentPlateIndex()) != 2)
    return;
  m_dragClearanceConfig = SequentialClearanceCompute::resolveConfigValues(
      projectService_, currentPlateIndex(),
      configViewModel_ ? configViewModel_->mergedConfigValues() : QHash<QString, QVariant>{},
      double(bedOriginX()), double(bedOriginY()),
      double(bedOriginX() + bedWidth()), double(bedOriginY() + bedDepth()));
  // Hull cache is built ONCE per drag sequence (upstream
  // m_sequential_print_clearance_first_displacement set at LeftDown,
  // GLCanvas3D.cpp:4197) on the GUI thread; per-tick work stays value-only.
  m_dragClearanceHullCache = SequentialClearanceCompute::captureHullCache(projectService_, m_dragClearanceConfig);
  if (!m_dragClearanceHullCache.valid)
    return;
  m_dragClearanceActive = true;
  // Back up the post-validate payload; restored at drag end.
  m_validationClearanceOutline = m_sequentialClearanceOutline;
  m_validationClearanceFill = m_sequentialClearanceFill;
  m_validationClearanceHeightFill = m_sequentialHeightFill;
  m_sequentialClearancePreviewMode = true;
  emit sequentialClearanceChanged();
  // First preview at drag start (upstream paints on the first displacement;
  // painting immediately also covers the pre-move overlap baseline).
  dispatchDragSequentialClearanceCompute();
}

void EditorViewModel::refreshDragSequentialClearance()
{
  if (!m_dragClearanceActive || !m_dragClearanceTimer)
    return;
  m_dragClearanceTimer->start();
}

void EditorViewModel::endDragSequentialClearance()
{
  if (!m_dragClearanceActive && !m_sequentialClearancePreviewMode)
    return;
  m_dragClearanceActive = false;
  // Cancel any in-flight debounced compute (generation-counter gate).
  ++m_dragClearanceGeneration;
  if (m_dragClearanceTimer)
    m_dragClearanceTimer->stop();
  if (!m_sequentialClearancePreviewMode)
    return;
  m_sequentialClearancePreviewMode = false;
  // Restore the pre-drag validation payload (empty backup = cleared overlay).
  m_sequentialClearanceOutline = m_validationClearanceOutline;
  m_sequentialClearanceFill = m_validationClearanceFill;
  m_sequentialHeightFill = m_validationClearanceHeightFill;
  m_validationClearanceOutline.clear();
  m_validationClearanceFill.clear();
  m_validationClearanceHeightFill.clear();
  emit sequentialClearanceChanged();
  emit stateChanged();
}

void EditorViewModel::dispatchDragSequentialClearanceCompute()
{
  if (!m_dragClearanceActive)
    return;
  const auto poses = SequentialClearanceCompute::collectInstancePoses(projectService_);
  const quint64 generation = ++m_dragClearanceGeneration;
  auto *watcher = new QFutureWatcher<SequentialPrintClearance>(this);
  connect(watcher, &QFutureWatcher<SequentialPrintClearance>::finished, this,
          [this, watcher, generation]()
  {
    watcher->deleteLater();
    // Drop stale results (a newer tick superseded this job or the drag ended).
    if (generation != m_dragClearanceGeneration || !m_dragClearanceActive)
      return;
    onSequentialPrintClearanceReady(watcher->result());
  });
  // Value-only capture (Frozen Decision 1 pattern): HullCache / ConfigValues /
  // InstancePose copies, no Slic3r::Model pointer or Print crosses threads.
  watcher->setFuture(QtConcurrent::run(
      [cache = m_dragClearanceHullCache, config = m_dragClearanceConfig, poses]()
  {
    return SequentialClearanceCompute::runCompute(cache, config, poses);
  }));
}

// ---------- object list ----------
int EditorViewModel::objectCount() const { return visibleObjectIndices().size(); }
int EditorViewModel::selectedObjectIndex() const
{
  const QList<int> visibleIndices = visibleObjectIndices();
  for (int i = 0; i < visibleIndices.size(); ++i)
  {
    if (visibleIndices[i] == m_primarySelectedSourceIndex)
      return i;
  }
  return -1;
}

int EditorViewModel::selectedSourceObjectIndex() const
{
  return m_primarySelectedSourceIndex;
}

// P15.11 (MULTICENTER): full multi-selection list for the renderer's union
// bounds (upstream Selection::get_bounding_box covers every selected volume,
// Selection.cpp). Volume selections keep their parent source index in
// m_selectedSourceIndices, so this one list covers both selection kinds.
// Sorted ascending so QML/RHI consumers see a stable order.
QVariantList EditorViewModel::selectedSourceObjectIndices() const
{
  QList<int> indices = m_selectedSourceIndices.values();
  std::sort(indices.begin(), indices.end());
  QVariantList result;
  result.reserve(indices.size());
  for (int index : indices)
    result.append(index);
  return result;
}

int EditorViewModel::selectedObjectCount() const { return m_selectedSourceIndices.size(); }

int EditorViewModel::contextMenuFamily() const
{
  return int(m_contextMenuFamily);
}

int EditorViewModel::contextSourceObjectIndex() const
{
  return m_contextSourceObjectIndex;
}

int EditorViewModel::contextVolumeIndex() const
{
  return m_contextVolumeIndex;
}

int EditorViewModel::contextInstanceIndex() const
{
  return m_contextInstanceIndex;
}

int EditorViewModel::contextPlateIndex() const
{
  return m_contextPlateIndex;
}

void EditorViewModel::clearContextState()
{
  m_contextMenuFamily = ContextMenuNone;
  m_contextSourceObjectIndex = -1;
  m_contextVolumeIndex = -1;
  m_contextInstanceIndex = -1;
  m_contextPlateIndex = -1;
}

int EditorViewModel::synchronizeViewportContext(int targetKind,
                                                 int sourceObjectIndex,
                                                 int volumeIndex,
                                                 int instanceIndex,
                                                 int plateIndex)
{
  clearContextState();
  if (!projectService_)
    return int(m_contextMenuFamily);

  const auto target = static_cast<ViewportContextTarget>(targetKind);
  if (target == ViewportContextTarget::Suppressed)
    return int(m_contextMenuFamily);

  if (target == ViewportContextTarget::Object || target == ViewportContextTarget::Part) {
    const int currentPlate = projectService_->currentPlateIndex();
    // 5.2 batch 3 (upstream Plater.cpp:14245-14256): on the assemble canvas
    // the same hit predicates route into the three assemble menu families,
    // and the prepare-canvas current-plate membership gate is SKIPPED --
    // assemble view renders the whole scene, not just the current plate.
    const bool assembleCanvas = m_activeCanvasType == 2;
    if (!assembleCanvas
        && (sourceObjectIndex < 0 || sourceObjectIndex >= projectService_->modelCount()
            || projectService_->plateIndexForObject(sourceObjectIndex) != currentPlate
            || instanceIndex < 0
            || instanceIndex >= projectService_->objectInstanceCount(sourceObjectIndex))) {
      // S1: clearContextState() touched the context probes -- selection
      // cluster.
      emitSelectionClusterChanged();
      return int(m_contextMenuFamily);
    }
    if (assembleCanvas
        && (sourceObjectIndex < 0 || sourceObjectIndex >= projectService_->modelCount()
            || instanceIndex < 0
            || instanceIndex >= projectService_->objectInstanceCount(sourceObjectIndex))) {
      emitSelectionClusterChanged();
      return int(m_contextMenuFamily);
    }

    if (!m_selectedSourceIndices.contains(sourceObjectIndex)) {
      m_selectedSourceIndices.clear();
      m_selectedSourceIndices.insert(sourceObjectIndex);
    }
    m_primarySelectedSourceIndex = sourceObjectIndex;
    m_contextSourceObjectIndex = sourceObjectIndex;
    m_contextInstanceIndex = instanceIndex;
    m_contextPlateIndex = currentPlate;

    // A plain object with a single ordinary volume is not a "part" selection:
    // the viewport hit classifier reports its only volume as a Part target, but
    // upstream selects the whole object there (the volume row only becomes the
    // selection for multi-volume objects or Text/SVG emboss volumes). Treating
    // it as a volume selection set hasSelectedVolume(), which turned
    // canTransformSelection()/canDuplicateSelectedObjects() false and left
    // Clone / Fix / Simplify / Center / Mirror / Printable / Reload disabled in
    // the object context menu.
    const bool hasPartTarget = target == ViewportContextTarget::Part
        && volumeIndex >= 0
        && volumeIndex < projectService_->objectVolumeCount(sourceObjectIndex)
        && (projectService_->objectVolumeCount(sourceObjectIndex) > 1
            || projectService_->objectVolumeType(sourceObjectIndex, volumeIndex)
                   == int(ProjectVolumeType::TextEmboss)
            || projectService_->objectVolumeType(sourceObjectIndex, volumeIndex)
                   == int(ProjectVolumeType::SvgEmboss));
    if (hasPartTarget) {
      m_selectedVolumeObjectSourceIndex = sourceObjectIndex;
      m_selectedVolumeIndices.clear();
      m_selectedVolumeIndices.insert(volumeIndex);
      m_selectedVolumeIndex = volumeIndex;
      m_contextVolumeIndex = volumeIndex;
      if (assembleCanvas) {
        // Upstream routes every assemble part hit to assemble_part_menu
        // (no Text/SVG special menus on this canvas, Plater.cpp:14252-14254).
        m_contextMenuFamily = ContextMenuAssemblePart;
      } else {
        switch (projectService_->objectVolumeType(sourceObjectIndex, volumeIndex)) {
        case int(ProjectVolumeType::TextEmboss):
          m_contextMenuFamily = ContextMenuText;
          break;
        case int(ProjectVolumeType::SvgEmboss):
          m_contextMenuFamily = ContextMenuSvg;
          break;
        default:
          m_contextMenuFamily = projectService_->objectVolumeCount(sourceObjectIndex) > 1
              ? ContextMenuPart : ContextMenuObject;
          break;
        }
      }
    } else {
      m_selectedVolumeObjectSourceIndex = -1;
      m_selectedVolumeIndices.clear();
      m_selectedVolumeIndex = -1;
      if (assembleCanvas) {
        // Upstream: single full instance/object -> assemble_object_menu,
        // everything else (multi selection) -> assemble_multi_selection_menu.
        m_contextMenuFamily = m_selectedSourceIndices.size() > 1
            ? ContextMenuAssembleMulti : ContextMenuAssembleObject;
      } else {
        m_contextMenuFamily = m_selectedSourceIndices.size() > 1
            ? ContextMenuMulti : ContextMenuObject;
      }
    }
  } else if (target == ViewportContextTarget::Plate) {
    if (plateIndex < 0 || plateIndex >= projectService_->plateCount()
        || !projectService_->setCurrentPlateIndex(plateIndex)) {
      // S1: context probes cleared -- selection cluster (the switch itself
      // already rode the service plateSelectionChanged relay).
      emitSelectionClusterChanged();
      return int(m_contextMenuFamily);
    }
    m_showAllObjects = false;
    m_selectedSourceIndices.clear();
    m_primarySelectedSourceIndex = -1;
    m_selectedVolumeObjectSourceIndex = -1;
    m_selectedVolumeIndices.clear();
    m_selectedVolumeIndex = -1;
    m_contextPlateIndex = plateIndex;
    m_contextMenuFamily = ContextMenuPlate;
    refreshMeshCacheAndFitHint();
  } else if (target == ViewportContextTarget::Empty) {
    m_selectedSourceIndices.clear();
    m_primarySelectedSourceIndex = -1;
    m_selectedVolumeObjectSourceIndex = -1;
    m_selectedVolumeIndices.clear();
    m_selectedVolumeIndex = -1;
    m_contextPlateIndex = projectService_->currentPlateIndex();
    m_contextMenuFamily = ContextMenuDefault;
  } else {
    // S1: unknown target kind -- probes untouched, keep the transition
    // umbrella only.
    emit stateChanged();
    return int(m_contextMenuFamily);
  }

  // S1: every completed sync mutates the context probes and usually the
  // selection -- one selection-cluster emission (fans transformChanged for
  // the manipulation panel).
  emitSelectionClusterChanged();
  return int(m_contextMenuFamily);
}

bool EditorViewModel::contextActionAvailable(const QString &action) const
{
  const QString normalized = action.trimmed();
  const bool hasObject = m_contextSourceObjectIndex >= 0
      && m_selectedSourceIndices.contains(m_contextSourceObjectIndex);
  const bool hasPart = hasObject && m_contextVolumeIndex >= 0
      && m_selectedVolumeObjectSourceIndex == m_contextSourceObjectIndex;
  const bool hasPlate = m_contextPlateIndex >= 0 && m_contextPlateIndex < plateCount();

  if (normalized == QStringLiteral("setInstances")
      || normalized == QStringLiteral("addInstance")
      || normalized == QStringLiteral("removeInstance")
      || normalized == QStringLiteral("fillBedInstances")
      || normalized == QStringLiteral("instanceToObject")) {
    return hasObject && m_contextInstanceIndex >= 0;
  }
  if (normalized == QStringLiteral("splitParts") || normalized == QStringLiteral("replacePart"))
    return hasPart;
  if (normalized == QStringLiteral("delete"))
    return hasObject && canDeleteSelection();
  if (normalized == QStringLiteral("duplicate") || normalized == QStringLiteral("copy"))
    return hasObject && canDuplicateSelectedObjects();
  if (normalized == QStringLiteral("paste"))
    return hasClipboardContent();
  if (normalized == QStringLiteral("repair") || normalized == QStringLiteral("simplify")
      || normalized == QStringLiteral("reload") || normalized == QStringLiteral("orient")
      || normalized == QStringLiteral("mirror") || normalized == QStringLiteral("visibility"))
    return hasObject && canTransformSelection();
  if (normalized == QStringLiteral("drop") || normalized == QStringLiteral("subdivide")
      || normalized == QStringLiteral("convertUnits")
      || normalized == QStringLiteral("copyProcessSettings"))
    return hasObject;
  if (normalized == QStringLiteral("pasteProcessSettings"))
    return hasObject && hasContextProcessSettingsClipboard();
  if (normalized == QStringLiteral("settings"))
    return hasObject && canOpenSelectionSettings();
  if (normalized == QStringLiteral("rename"))
    return hasObject && canRenameSelectedObject();
  if (normalized == QStringLiteral("printable"))
    return hasObject && canSetSelectionPrintable();
  if (normalized == QStringLiteral("textEdit"))
    return m_contextMenuFamily == ContextMenuText;
  if (normalized == QStringLiteral("svgEdit"))
    return m_contextMenuFamily == ContextMenuSvg;
  if (normalized == QStringLiteral("addPrimitive"))
    return projectService_->currentPlateIndex() >= 0;
  // P16.3: menu wiring for the existing two-object boolean backend; the
  // upstream can_mesh_boolean gate (GUI_ObjectList.cpp:3151-3159) adapts to
  // the Qt6 backend contract of exactly two selected objects.
  if (normalized == QStringLiteral("meshBoolean"))
    return m_selectedSourceIndices.size() == 2 && hasObject;
  // X3: part-menu "Mesh boolean" combine — upstream can_mesh_boolean
  // (GUI_ObjectList.cpp:3595-3603) on the context object: multi-volume, or a
  // single splittable volume. The part menu opens for multi-volume objects,
  // so this is actionable exactly where the entry appears.
  if (normalized == QStringLiteral("meshBooleanCombine"))
    return hasObject && m_selectedSourceIndices.size() == 1
        && projectService_->canMeshBoolean(m_contextSourceObjectIndex);
  // P16.4: Change Filament visibility (GUI_Factories.cpp:1879-1961):
  // dropped with <= 1 filament; dropped for a single non-part/modifier
  // volume selection (:1896-1901).
  if (normalized == QStringLiteral("changeFilament"))
  {
    if (!projectService_ || projectService_->filamentCount() <= 1)
      return false;
    if (hasPart && m_selectedSourceIndices.size() <= 1)
    {
      const int volType = projectService_->objectVolumeType(m_contextSourceObjectIndex,
                                                            m_contextVolumeIndex);
      return volType == int(ProjectVolumeType::ModelPart)
          || volType == int(ProjectVolumeType::ParameterModifier);
    }
    return hasObject || hasPart;
  }
  // P16.9: Flush Options shows for a single-object selection on a plate
  // with more than one extruder in use while the prime tower is enabled
  // (GUI_Factories.cpp:944-961).
  if (normalized == QStringLiteral("flushOptions"))
  {
    if (!projectService_ || !hasObject || hasPart || m_selectedSourceIndices.size() != 1)
      return false;
    const int plateIndex = projectService_->plateIndexForObject(m_contextSourceObjectIndex);
    if (plateIndex < 0)
      return false;
    const QVariant primeTower = projectService_->plateConfigValue(
        plateIndex, QStringLiteral("enable_prime_tower"));
    if (!primeTower.isValid() || !primeTower.toBool())
      return false;
    // Distinct extruders in use on the plate: object-level assignment plus
    // per-volume overrides (upstream plate->get_extruders).
    QSet<int> extruders{1};
    for (int objectIndex : projectService_->plateObjectIndices(plateIndex))
    {
      const int objectExtruder = projectService_->scopedOptionValue(
          objectIndex, -1, QStringLiteral("extruder"), QVariant(1)).toInt();
      if (objectExtruder > 0)
        extruders.insert(objectExtruder);
      const int volCount = projectService_->objectVolumeCount(objectIndex);
      for (int v = 0; v < volCount; ++v)
      {
        const int volExtruder = projectService_->volumeExtruderId(objectIndex, v);
        if (volExtruder > 0)
          extruders.insert(volExtruder);
      }
    }
    return extruders.size() > 1;
  }
  // P16.9: Invalidate cut info is only offered when the selection really
  // carries cut info (upstream has_selected_cut_object gate,
  // GUI_Factories.cpp:1201-1213).
  if (normalized == QStringLiteral("invalidateCutInfo"))
    return anySelectedObjectHasCutInfo();
  // P16.2: merge(false) needs one object with more than one part; upstream
  // invokes it from an object OR part selection (GUI_ObjectList.cpp:2792-2810).
  if (normalized == QStringLiteral("mergeToSingle"))
    return hasObject && m_selectedSourceIndices.size() == 1
        && projectService_->objectVolumeCount(m_contextSourceObjectIndex) > 1;
  // P16.5: the add-volume submenu family gates on an object selection like
  // the upstream is_instance_or_object_selected (GUI_Factories.cpp:655).
  if (normalized == QStringLiteral("addVolume"))
    return hasObject;
  if (normalized.startsWith(QStringLiteral("plate"))) {
    if (!hasPlate)
      return false;
    // Upstream plate menu enables: Select All / Delete All / Arrange /
    // Reload All / Auto Rotate need a non-empty current plate
    // (GUI_Factories.cpp:1714-1717, :1732-1735, :1746-1748, :1760,
    // :1771-1773); Select All Plates only needs any object in the model
    // (:1721-1727). The remaining plate entries stay gated on the context
    // plate alone (the add entries upstream are always enabled).
    if (normalized == QStringLiteral("plateSelectAllPlates"))
      return projectService_->modelCount() > 0;
    if (normalized == QStringLiteral("plateSelect")
        || normalized == QStringLiteral("plateClear")
        || normalized == QStringLiteral("plateArrange")
        || normalized == QStringLiteral("plateOrient")
        || normalized == QStringLiteral("plateReload"))
      return contextPlateObjectCount() > 0;
    return true;
  }
  if (normalized == QStringLiteral("export") || normalized == QStringLiteral("splitObjects"))
    return hasObject;
  return hasObject || m_contextMenuFamily == ContextMenuDefault;
}

QString EditorViewModel::objectName(int i) const
{
  const int sourceIndex = mapFilteredToSourceIndex(i);
  return (sourceIndex >= 0 && sourceIndex < m_objects.size()) ? m_objects[sourceIndex].name : QString{};
}

QString EditorViewModel::objectModuleName(int i) const
{
  if (!projectService_)
    return {};

  const int sourceIndex = mapFilteredToSourceIndex(i);
  return sourceIndex >= 0 ? projectService_->objectModuleName(sourceIndex) : QString{};
}

QString EditorViewModel::sourceObjectGroupLabel(int sourceIndex) const
{
  if (sourceIndex < 0)
    return {};

  if (m_objectOrganizeMode == 1)
  {
    const QString moduleName = projectService_ ? projectService_->objectModuleName(sourceIndex) : QString{};
    return moduleName.isEmpty() ? QStringLiteral("默认模块") : moduleName;
  }

  return plateName(projectService_ ? projectService_->plateIndexForObject(sourceIndex) : -1);
}

QString EditorViewModel::sourceObjectGroupKey(int sourceIndex) const
{
  return QStringLiteral("%1:%2").arg(m_objectOrganizeMode).arg(sourceObjectGroupLabel(sourceIndex));
}

QString EditorViewModel::objectGroupLabel(int i) const
{
  const int sourceIndex = mapFilteredToSourceIndex(i);
  return sourceObjectGroupLabel(sourceIndex);
}

int EditorViewModel::objectGroupCount(int i) const
{
  const int sourceIndex = mapFilteredToSourceIndex(i);
  if (sourceIndex < 0)
    return 0;

  const QString groupLabel = sourceObjectGroupLabel(sourceIndex);
  if (groupLabel.isEmpty())
    return 0;

  int count = 0;
  const QList<int> visibleIndices = baseVisibleObjectIndices();
  for (int candidateIndex : visibleIndices)
  {
    if (sourceObjectGroupLabel(candidateIndex) == groupLabel)
      ++count;
  }
  return count;
}

bool EditorViewModel::objectGroupExpanded(int i) const
{
  const int sourceIndex = mapFilteredToSourceIndex(i);
  if (sourceIndex < 0)
    return true;

  return !m_collapsedGroupKeys.contains(sourceObjectGroupKey(sourceIndex));
}

void EditorViewModel::toggleObjectGroupExpanded(int i)
{
  const int sourceIndex = mapFilteredToSourceIndex(i);
  if (sourceIndex < 0)
    return;

  const QString groupKey = sourceObjectGroupKey(sourceIndex);
  if (groupKey.isEmpty())
    return;

  if (m_collapsedGroupKeys.contains(groupKey))
    m_collapsedGroupKeys.remove(groupKey);
  else
    m_collapsedGroupKeys.insert(groupKey);

  ensureValidObjectSelection(true);
  emit stateChanged();
}

bool EditorViewModel::objectExpanded(int i) const
{
  const int sourceIndex = mapFilteredToSourceIndex(i);
  if (sourceIndex < 0)
    return false;

  return !m_collapsedObjectSourceIndices.contains(sourceIndex);
}

void EditorViewModel::toggleObjectExpanded(int i)
{
  const int sourceIndex = mapFilteredToSourceIndex(i);
  if (sourceIndex < 0)
    return;

  if (!projectService_ || projectService_->objectVolumeCount(sourceIndex) <= 0)
    return;

  if (m_collapsedObjectSourceIndices.contains(sourceIndex))
    m_collapsedObjectSourceIndices.remove(sourceIndex);
  else
    m_collapsedObjectSourceIndices.insert(sourceIndex);

  emit stateChanged();
}

int EditorViewModel::objectVolumeCount(int i) const
{
  if (!projectService_)
    return 0;

  const int sourceIndex = mapFilteredToSourceIndex(i);
  return (sourceIndex >= 0 && projectService_) ? projectService_->objectVolumeCount(sourceIndex) : 0;
}

int EditorViewModel::objectInstanceCount(int i) const
{
  if (!projectService_)
    return 0;

  const int sourceIndex = mapFilteredToSourceIndex(i);
  return (sourceIndex >= 0 && projectService_) ? projectService_->objectInstanceCount(sourceIndex) : 0;
}

// PER-INSTANCE-SEL: source-index twin of objectInstanceCount (see the header).

QString EditorViewModel::objectVolumeName(int i, int volumeIndex) const
{
  if (!projectService_)
    return {};

  const int sourceIndex = mapFilteredToSourceIndex(i);
  return sourceIndex >= 0 ? projectService_->objectVolumeName(sourceIndex, volumeIndex) : QString{};
}

QString EditorViewModel::objectVolumeTypeLabel(int i, int volumeIndex) const
{
  if (!projectService_)
    return {};

  const int sourceIndex = mapFilteredToSourceIndex(i);
  return sourceIndex >= 0 ? projectService_->objectVolumeTypeLabel(sourceIndex, volumeIndex) : QString{};
}

bool EditorViewModel::isVolumeSelected(int i, int volumeIndex) const
{
  const int sourceIndex = mapFilteredToSourceIndex(i);
  return sourceIndex >= 0 && sourceIndex == m_selectedVolumeObjectSourceIndex && m_selectedVolumeIndices.contains(volumeIndex);
}

void EditorViewModel::selectVolume(int i, int volumeIndex)
{
  simplifyPreviewCancel();
  const int sourceIndex = mapFilteredToSourceIndex(i);
  if (sourceIndex < 0)
    return;
  if (volumeIndex < 0 || !projectService_ || projectService_->objectVolumeCount(sourceIndex) <= volumeIndex)
    return;

  m_selectedSourceIndices.clear();
  m_selectedSourceIndices.insert(sourceIndex);
  m_primarySelectedSourceIndex = sourceIndex;
  m_selectedVolumeObjectSourceIndex = sourceIndex;
  m_selectedVolumeIndices.clear();
  m_selectedVolumeIndices.insert(volumeIndex);
  m_selectedVolumeIndex = volumeIndex;
  // S1: selection edits fan the transform cluster too -- the
        // manipulation panel re-reads the new selection's transform.
        emitSelectionClusterChanged();
}

void EditorViewModel::toggleVolumeSelection(int i, int volumeIndex)
{
  simplifyPreviewCancel();
  const int sourceIndex = mapFilteredToSourceIndex(i);
  if (sourceIndex < 0)
    return;
  if (volumeIndex < 0 || !projectService_ || projectService_->objectVolumeCount(sourceIndex) <= volumeIndex)
    return;

  if (m_selectedVolumeObjectSourceIndex >= 0 && m_selectedVolumeObjectSourceIndex != sourceIndex)
  {
    selectVolume(i, volumeIndex);
    return;
  }

  if (m_selectedVolumeObjectSourceIndex < 0)
  {
    selectVolume(i, volumeIndex);
    return;
  }

  m_selectedSourceIndices.clear();
  m_selectedSourceIndices.insert(sourceIndex);
  m_primarySelectedSourceIndex = sourceIndex;

  if (m_selectedVolumeIndices.contains(volumeIndex))
  {
    m_selectedVolumeIndices.remove(volumeIndex);
    if (m_selectedVolumeIndex == volumeIndex)
      m_selectedVolumeIndex = m_selectedVolumeIndices.isEmpty() ? -1 : *m_selectedVolumeIndices.begin();

    if (m_selectedVolumeIndices.isEmpty())
      m_selectedVolumeObjectSourceIndex = -1;
  }
  else
  {
    m_selectedVolumeIndices.insert(volumeIndex);
    m_selectedVolumeObjectSourceIndex = sourceIndex;
    m_selectedVolumeIndex = volumeIndex;
  }

  // S1: selection edits fan the transform cluster too -- the
  // manipulation panel re-reads the new selection's transform.
  emitSelectionClusterChanged();
}

bool EditorViewModel::deleteSelectedVolumesBySource()
{
  if (!projectService_ || m_selectedVolumeObjectSourceIndex < 0 || m_selectedVolumeIndices.isEmpty())
    return false;

  QList<int> volumeIndices = m_selectedVolumeIndices.values();
  std::sort(volumeIndices.begin(), volumeIndices.end(), std::greater<int>());
  volumeIndices.erase(std::unique(volumeIndices.begin(), volumeIndices.end()), volumeIndices.end());

  // v5.16 (UNDO-02): capture each volume before its deletion and push the
  // commands onto the undo stack (they were previously bypassed entirely).
  // One command per volume; wrapped in a macro when >1 so a single Ctrl+Z
  // restores the whole selection.
  QList<VolumeDeleteCommand *> pendingCommands;
  int deletedCount = 0;
  for (int volumeIndex : volumeIndices)
  {
    VolumeDeleteCommand *cmd = nullptr;
    if (m_undoManager)
      cmd = new VolumeDeleteCommand(m_selectedVolumeObjectSourceIndex, volumeIndex,
                                    projectService_, this);
    if (!projectService_->deleteObjectVolume(m_selectedVolumeObjectSourceIndex, volumeIndex))
    {
      delete cmd;
      statusText_ = projectService_->lastError();
      emit stateChanged();
      return deletedCount > 0;
    }
    if (cmd)
      pendingCommands.append(cmd);
    ++deletedCount;
  }

  if (m_undoManager && !pendingCommands.isEmpty())
  {
    if (pendingCommands.size() == 1)
    {
      m_undoManager->push(pendingCommands.first());
    }
    else
    {
      m_undoManager->beginMacro(QObject::tr("Delete %1 Volumes").arg(pendingCommands.size()));
      for (VolumeDeleteCommand *cmd : pendingCommands)
        m_undoManager->push(cmd);
      m_undoManager->endMacro();
    }
  }

  m_selectedVolumeObjectSourceIndex = -1;
  m_selectedVolumeIndices.clear();
  m_selectedVolumeIndex = -1;
  rebuildObjectEntriesFromService();
  ensureValidObjectSelection(true);
  refreshMeshCacheAndFitHint();
  statusText_ = deletedCount == 1 ? QStringLiteral("已删除部件")
                                  : QStringLiteral("已删除 %1 个部件").arg(deletedCount);
  emit stateChanged();
  return deletedCount > 0;
}

bool EditorViewModel::changeVolumeType(int newVolumeType)
{
  // Require exactly one volume selected (对齐上游约束：单部件选中时才可转换类型)
  if (!projectService_ || !hasSelectedVolume())
  {
    statusText_ = QStringLiteral("请先选中一个部件");
    emit stateChanged();
    return false;
  }

  const int sourceIndex = m_selectedVolumeObjectSourceIndex;
  if (sourceIndex < 0)
    return false;

  // Upstream set_volume_type takes a "Change part type" snapshot BEFORE the
  // type write (GUI_ObjectList.cpp:6121 take_snapshot); the full-object
  // snapshot carries the volume order too, so the precise-seam group
  // repositioning rides the same undo entry.
  auto *cmd = m_undoManager
      ? new ObjectSnapshotCommand(sourceIndex, tr("Change part type"), projectService_)
      : nullptr;

  if (!projectService_->changeVolumeType(sourceIndex, m_selectedVolumeIndex, newVolumeType))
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
  statusText_ = QStringLiteral("已转换部件类型");
  emit stateChanged();
  return true;
}

bool EditorViewModel::setVolumePreciseSeamSubtype(int subtype)
{
  // Same single-volume precondition as changeVolumeType; the subtype picker
  // is only reachable on Precise Seam selections (upstream hides the submenu
  // otherwise, GUI_Factories.cpp:1477-1507).
  if (!projectService_ || !hasSelectedVolume() || subtype < 5 || subtype > 10)
  {
    statusText_ = QStringLiteral("请先选中一个精确接缝部件");
    emit stateChanged();
    return false;
  }
  const int sourceIndex = m_selectedVolumeObjectSourceIndex;
  if (sourceIndex < 0)
    return false;

  auto *cmd = m_undoManager
      ? new ObjectSnapshotCommand(sourceIndex, tr("Change part type"), projectService_)
      : nullptr;

  if (!projectService_->changeVolumeType(sourceIndex, m_selectedVolumeIndex,
                                         subtype, /*preservePreciseSeamSubtype=*/false))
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
  statusText_ = QStringLiteral("已转换部件类型");
  emit stateChanged();
  return true;
}

int EditorViewModel::volumeExtruderId(int objectIndex, int volumeIndex) const
{
  if (!projectService_)
    return -1;
  const int sourceIndex = mapFilteredToSourceIndex(objectIndex);
  return sourceIndex >= 0 ? projectService_->volumeExtruderId(sourceIndex, volumeIndex) : -1;
}

bool EditorViewModel::setVolumeExtruderId(int objectIndex, int volumeIndex, int extruderId)
{
  if (!projectService_)
  {
    statusText_ = QStringLiteral("无法设置耗材：服务未就绪");
    emit stateChanged();
    return false;
  }

  const int sourceIndex = mapFilteredToSourceIndex(objectIndex);
  if (sourceIndex < 0)
  {
    statusText_ = QStringLiteral("无法设置耗材：对象索引无效");
    emit stateChanged();
    return false;
  }

  if (!projectService_->setVolumeExtruderId(sourceIndex, volumeIndex, extruderId))
  {
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }

  rebuildObjectEntriesFromService();
  statusText_ = QStringLiteral("已设置部件耗材");
  checkViewportWarnings();
  emit stateChanged();
  return true;
}

bool EditorViewModel::addVolumeFromFile(int objectIndex, const QString &filePath, int volumeType)
{
  if (!projectService_)
    return false;
  const int sourceIndex = mapFilteredToSourceIndex(objectIndex);
  if (sourceIndex < 0)
    return false;
  bool ok = projectService_->addVolumeFromFile(sourceIndex, filePath, volumeType);
  if (ok)
  {
    rebuildObjectEntriesFromService();
    emit stateChanged();
  }
  return ok;
}

bool EditorViewModel::addPrimitive(int objectIndex, int primitiveType, int volumeType,
                                   const QVariantList &size, bool undoable)
{
  if (!projectService_)
    return false;
  const int sourceIndex = mapFilteredToSourceIndex(objectIndex);
  if (sourceIndex < 0)
    return false;
  // Upstream load_generic_subobject takes the "Add primitive" snapshot
  // after the size dialog confirms and BEFORE the object is touched
  // (GUI_ObjectList.cpp:2644). Constructing the command here reproduces
  // that ordering: a cancelled dialog never reaches this call, so it
  // leaves no undo entry.
  auto *cmd = (undoable && m_undoManager)
      ? new ObjectSnapshotCommand(sourceIndex, tr("Add primitive"), projectService_)
      : nullptr;
  bool ok = projectService_->addPrimitive(sourceIndex, primitiveType, volumeType,
                                          OWzx::EditorInternal::variantListToSizes(size));
  if (ok)
  {
    if (cmd)
    {
      cmd->setAfterState();
      m_undoManager->push(cmd);
    }
    rebuildObjectEntriesFromService();
    emit stateChanged();
  }
  else
  {
    delete cmd;
  }
  return ok;
}

bool EditorViewModel::addTextVolume(int objectIndex, const QString &text)
{
  if (!projectService_)
    return false;
  const int sourceIndex = mapFilteredToSourceIndex(objectIndex);
  if (sourceIndex < 0)
    return false;
  bool ok = projectService_->addTextVolume(sourceIndex, text);
  if (ok)
  {
    rebuildObjectEntriesFromService();
    emit stateChanged();
  }
  return ok;
}

bool EditorViewModel::addSvgVolume(int objectIndex, const QString &svgFilePath)
{
  if (!projectService_)
    return false;
  const int sourceIndex = mapFilteredToSourceIndex(objectIndex);
  if (sourceIndex < 0)
    return false;
  bool ok = projectService_->addSvgVolume(sourceIndex, svgFilePath);
  if (ok)
  {
    rebuildObjectEntriesFromService();
    emit stateChanged();
  }
  return ok;
}

bool EditorViewModel::isObjectSelected(int i) const
{
  const int sourceIndex = mapFilteredToSourceIndex(i);
  return sourceIndex >= 0 && m_selectedSourceIndices.contains(sourceIndex);
}

bool EditorViewModel::objectPrintable(int i) const
{
  const int sourceIndex = mapFilteredToSourceIndex(i);
  return (sourceIndex >= 0 && sourceIndex < m_objects.size()) && m_objects[sourceIndex].printable;
}

void EditorViewModel::setObjectPrintable(int i, bool printable)
{
  const int sourceIndex = mapFilteredToSourceIndex(i);
  if (sourceIndex < 0 || sourceIndex >= m_objects.size())
    return;

  const int plateIndex = projectService_ ? projectService_->plateIndexForObject(sourceIndex) : -1;
  if (!projectService_ || !projectService_->setObjectPrintable(sourceIndex, printable))
  {
    statusText_ = projectService_ ? projectService_->lastError() : QStringLiteral("服务不可用");
    emit stateChanged();
    return;
  }

  m_objects[sourceIndex].printable = printable;
  invalidateSliceResultsForPlate(plateIndex);
  statusText_ = printable ? QStringLiteral("对象已设为可打印") : QStringLiteral("对象已设为不参与打印");
  emit stateChanged();
}

void EditorViewModel::deleteObject(int i)
{
  clearBrimEarHover();  // AU-3 review: hover ghost must not outlive its object
  const int sourceIndex = mapFilteredToSourceIndex(i);
  if (sourceIndex < 0)
  {
    statusText_ = QStringLiteral("删除失败：对象索引无效");
    emit stateChanged();
    return;
  }

  // Create undo command BEFORE deleting (captures snapshots)
  DeleteObjectsCommand *deleteCmd = nullptr;
  if (m_undoManager)
    deleteCmd = new DeleteObjectsCommand({sourceIndex}, projectService_, this);

  const int plateIndex = projectService_ ? projectService_->plateIndexForObject(sourceIndex) : -1;
  if (projectService_->deleteObject(sourceIndex))
  {
    m_collapsedObjectSourceIndices.clear();
    rebuildObjectEntriesFromService();
    m_selectedSourceIndices.clear();
    ensureValidObjectSelection(true);
    refreshMeshCacheAndFitHint();
    statusText_ = QStringLiteral("已删除对象，剩余 %1 个模型").arg(projectService_->modelCount());

    if (m_undoManager && deleteCmd)
      m_undoManager->push(deleteCmd);

    invalidateSliceResultsForPlate(plateIndex);
    emit stateChanged();
  }
  else
  {
    delete deleteCmd;
    statusText_ = projectService_->lastError();
    emit stateChanged();
  }
}

void EditorViewModel::deleteSelectedObjects()
{
  clearBrimEarHover();  // AU-3 review: see deleteObject
  if (!projectService_)
    return;

  QList<int> sourceIndices = m_selectedSourceIndices.values();
  if (sourceIndices.isEmpty())
  {
    const int sourceIndex = selectedSourceObjectIndex();
    if (sourceIndex >= 0)
      sourceIndices.append(sourceIndex);
  }

  if (sourceIndices.isEmpty())
    return;

  std::sort(sourceIndices.begin(), sourceIndices.end(), std::greater<int>());
  sourceIndices.erase(std::unique(sourceIndices.begin(), sourceIndices.end()), sourceIndices.end());
  QSet<int> affectedPlates;
  for (int sourceIndex : sourceIndices)
  {
    const int plateIndex = projectService_->plateIndexForObject(sourceIndex);
    if (plateIndex >= 0)
      affectedPlates.insert(plateIndex);
  }

  // Create undo command BEFORE deleting (captures snapshots)
  DeleteObjectsCommand *deleteCmd = nullptr;
  if (m_undoManager)
    deleteCmd = new DeleteObjectsCommand(sourceIndices, projectService_, this);

  int deletedCount = 0;
  for (int sourceIndex : sourceIndices)
  {
    if (!projectService_->deleteObject(sourceIndex))
    {
      statusText_ = projectService_->lastError();
      rebuildObjectEntriesFromService();
      ensureValidObjectSelection(true);
      refreshMeshCacheAndFitHint();
      m_selectedVolumeObjectSourceIndex = -1;
      m_selectedVolumeIndices.clear();
      m_selectedVolumeIndex = -1;
      delete deleteCmd;
      emit stateChanged();
      return;
    }
    ++deletedCount;
  }

  m_collapsedObjectSourceIndices.clear();
  rebuildObjectEntriesFromService();
  m_selectedSourceIndices.clear();
  ensureValidObjectSelection(true);
  refreshMeshCacheAndFitHint();
  statusText_ = QStringLiteral("已删除 %1 个对象，剩余 %2 个模型").arg(deletedCount).arg(projectService_->modelCount());

  if (m_undoManager && deleteCmd)
    m_undoManager->push(deleteCmd);

  for (int plateIndex : affectedPlates)
    invalidateSliceResultsForPlate(plateIndex);
  emit stateChanged();
}

void EditorViewModel::selectObject(int i)
{
  const int sourceIndex = mapFilteredToSourceIndex(i);
  if (sourceIndex < 0)
    return;
  // 5.2 batch B4: the pin selection belongs to the previously selected cut
  // object; a new object selection drops it.
  unselectAllCutConnectors();

  if (m_selectedSourceIndices.size() == 1 && m_selectedSourceIndices.contains(sourceIndex) && m_primarySelectedSourceIndex == sourceIndex)
    return;

  simplifyPreviewCancel();
  clearBrimEarHover();  // AU-3 review: hover belongs to the previous selection
  m_selectedSourceIndices.clear();
  m_selectedSourceIndices.insert(sourceIndex);
  m_primarySelectedSourceIndex = sourceIndex;
  m_selectedVolumeObjectSourceIndex = -1;
  m_selectedVolumeIndices.clear();
  m_selectedVolumeIndex = -1;
  if (m_coordinatesType == 2)
    m_coordinatesType = 0;
  // S1: selection edits fan the transform cluster too -- the
  // manipulation panel re-reads the new selection's transform.
  emitSelectionClusterChanged();
}

bool EditorViewModel::selectSourceObject(int sourceIndex)
{
  if (!projectService_ || sourceIndex < 0 || sourceIndex >= m_objects.size())
    return false;
  // 5.2 batch B4: the pin selection belongs to the previously selected cut
  // object; a new object selection drops it.
  unselectAllCutConnectors();

  // Phase 90 (ASMROUTE-01): selection on the AssembleView canvas routes through
  // the same shared ProjectService model (90-CONTEXT.md decision 2 — no
  // separate scene copy). This mirrors upstream Plater.cpp:11601 (snapshot
  // selection routing) and Plater.cpp:11635 (gizmos manager selection on
  // CanvasAssembleView), where the selection state is shared and not
  // duplicated per canvas. Prepare (CanvasView3D) path below is unchanged.
  // (No explicit branch needed here for Phase 90; the comment documents that
  // the shared selection state is the AssembleView routing surface.)

  const QList<int> activePlateObjects = projectService_->currentPlateObjectIndices();
  if (!activePlateObjects.contains(sourceIndex)) {
    if (m_primarySelectedSourceIndex >= 0) {
      m_selectedSourceIndices.clear();
      m_primarySelectedSourceIndex = -1;
      m_selectedVolumeObjectSourceIndex = -1;
      m_selectedVolumeIndices.clear();
      m_selectedVolumeIndex = -1;
      // PER-INSTANCE-SEL: object-level selection resets the instance scope
      // (m_primaryInstanceIndex rides the primary instance key set).
      m_selectedInstanceKeysSet.clear();
      m_primaryInstanceIndex = -1;
      // S1: selection edits fan the transform cluster too -- the
        // manipulation panel re-reads the new selection's transform.
        emitSelectionClusterChanged();
    }
    return false;
  }

  if (m_selectedSourceIndices.size() == 1
      && m_selectedSourceIndices.contains(sourceIndex)
      && m_primarySelectedSourceIndex == sourceIndex)
  {
    // PER-INSTANCE-SEL: re-selecting the already-primary object's row still
    // drops a live instance scope (the early return must not keep a stale
    // instance row targeted next to an object-level selection).
    if (!m_selectedInstanceKeysSet.isEmpty())
    {
      m_selectedInstanceKeysSet.clear();
      m_primaryInstanceIndex = -1;
      emitSelectionClusterChanged();
    }
    return true;
  }

  simplifyPreviewCancel();
  clearBrimEarHover();  // AU-3 review: hover belongs to the previous selection
  m_selectedSourceIndices.clear();
  m_selectedSourceIndices.insert(sourceIndex);
  m_primarySelectedSourceIndex = sourceIndex;
  m_selectedVolumeObjectSourceIndex = -1;
  m_selectedVolumeIndices.clear();
  m_selectedVolumeIndex = -1;
  // PER-INSTANCE-SEL: an object-row selection leaves the previously targeted
  // instance scope behind (the tree highlight would otherwise keep showing a
  // stale instance row next to an object-level selection).
  m_selectedInstanceKeysSet.clear();
  m_primaryInstanceIndex = -1;
  if (m_coordinatesType == 2)
    m_coordinatesType = 0;
  // S1: selection edits fan the transform cluster too -- the
  // manipulation panel re-reads the new selection's transform.
  emitSelectionClusterChanged();
  return true;
}

// 5.2 batch A1 (upstream NotificationManager.cpp:2717-2762 Jump-to):
// exact-name resolution over the project model mirror. First exact match
// wins (upstream resolves ModelObject name -> object id the same way);
// -1 when absent or the name is empty.
int EditorViewModel::sourceIndexForObjectName(const QString &name) const
{
  if (name.isEmpty())
    return -1;
  for (int sourceIndex = 0; sourceIndex < m_objects.size(); ++sourceIndex)
  {
    if (m_objects[sourceIndex].name == name)
      return sourceIndex;
  }
  return -1;
}

// Selects every non-empty name that resolves (both conflicted objects
// upstream -- NotificationManager selects the whole pair); reports whether
// at least one object was selected. Follows the selectAllVisibleObjects
// state shape (multi-selection set + primary + cleared volume selection).
bool EditorViewModel::selectObjectsByNames(const QStringList &names)
{
  QList<int> resolved;
  for (const QString &name : names)
  {
    if (name.isEmpty())
      continue;
    const int sourceIndex = sourceIndexForObjectName(name);
    if (sourceIndex >= 0 && !resolved.contains(sourceIndex))
      resolved.append(sourceIndex);
  }
  if (resolved.isEmpty())
    return false;

  simplifyPreviewCancel();
  clearBrimEarHover();
  m_selectedSourceIndices.clear();
  for (int sourceIndex : resolved)
    m_selectedSourceIndices.insert(sourceIndex);
  m_primarySelectedSourceIndex = resolved.front();
  m_selectedVolumeObjectSourceIndex = -1;
  m_selectedVolumeIndices.clear();
  m_selectedVolumeIndex = -1;
  // PER-INSTANCE-SEL: a name-based (multi-)selection is object-level.
  m_selectedInstanceKeysSet.clear();
  m_primaryInstanceIndex = -1;
  if (m_coordinatesType == 2)
    m_coordinatesType = 0;
  // S1: selection edits fan the transform cluster too -- the
  // manipulation panel re-reads the new selection's transform.
  emitSelectionClusterChanged();
  return true;
}

void EditorViewModel::toggleObjectSelection(int i)
{
  simplifyPreviewCancel();
  const int sourceIndex = mapFilteredToSourceIndex(i);
  if (sourceIndex < 0)
    return;

  if (m_selectedSourceIndices.contains(sourceIndex))
  {
    m_selectedSourceIndices.remove(sourceIndex);
    if (m_primarySelectedSourceIndex == sourceIndex)
      m_primarySelectedSourceIndex = -1;
    if (m_selectedVolumeObjectSourceIndex == sourceIndex)
    {
      m_selectedVolumeObjectSourceIndex = -1;
      m_selectedVolumeIndices.clear();
      m_selectedVolumeIndex = -1;
    }
    // PER-INSTANCE-SEL: toggling leaves object-level scope.
    m_selectedInstanceKeysSet.clear();
    m_primaryInstanceIndex = -1;
    ensureValidObjectSelection(false);
  }
  else
  {
    m_selectedSourceIndices.insert(sourceIndex);
    m_primarySelectedSourceIndex = sourceIndex;
    m_selectedVolumeObjectSourceIndex = -1;
    m_selectedVolumeIndices.clear();
    m_selectedVolumeIndex = -1;
    // PER-INSTANCE-SEL: toggling leaves object-level scope.
    m_selectedInstanceKeysSet.clear();
    m_primaryInstanceIndex = -1;
  }

  // S1: selection edits fan the transform cluster too -- the
        // manipulation panel re-reads the new selection's transform.
        emitSelectionClusterChanged();
}

void EditorViewModel::clearObjectSelection()
{
  simplifyPreviewCancel();
  // 5.2 batch B4: no selected object means no pin selection either.
  unselectAllCutConnectors();
  if (m_selectedSourceIndices.isEmpty() && m_primarySelectedSourceIndex < 0)
    return;

  m_selectedSourceIndices.clear();
  m_selectedInstanceKeysSet.clear();
  // PER-INSTANCE-SEL: the primary instance index rides the key set.
  m_primaryInstanceIndex = -1;
  m_primarySelectedSourceIndex = -1;
  m_selectedVolumeObjectSourceIndex = -1;
  m_selectedVolumeIndices.clear();
  m_selectedVolumeIndex = -1;
  // S1: selection edits fan the transform cluster too -- the
  // manipulation panel re-reads the new selection's transform.
  emitSelectionClusterChanged();
}

// SEL-MODIFIERS-RECT (upstream GLCanvas3D.cpp:4152-4168): Ctrl+click on an
// already selected object removes it from the selection; Ctrl+click on an
// unselected object adds it without disturbing the rest of the selection.
void EditorViewModel::toggleSourceObjectSelection(int sourceIndex)
{
  if (sourceIndex < 0 || sourceIndex >= m_objects.size())
    return;

  simplifyPreviewCancel();
  if (m_selectedSourceIndices.contains(sourceIndex))
  {
    m_selectedSourceIndices.remove(sourceIndex);
    if (m_primarySelectedSourceIndex == sourceIndex)
      m_primarySelectedSourceIndex = -1;
    if (m_selectedVolumeObjectSourceIndex == sourceIndex)
    {
      m_selectedVolumeObjectSourceIndex = -1;
      m_selectedVolumeIndices.clear();
      m_selectedVolumeIndex = -1;
    }
    // PER-INSTANCE-SEL: toggling leaves object-level scope.
    m_selectedInstanceKeysSet.clear();
    m_primaryInstanceIndex = -1;
    ensureValidObjectSelection(false);
  }
  else
  {
    m_selectedSourceIndices.insert(sourceIndex);
    m_primarySelectedSourceIndex = sourceIndex;
    m_selectedVolumeObjectSourceIndex = -1;
    m_selectedVolumeIndices.clear();
    m_selectedVolumeIndex = -1;
    // PER-INSTANCE-SEL: toggling leaves object-level scope.
    m_selectedInstanceKeysSet.clear();
    m_primaryInstanceIndex = -1;
  }

  // S1: selection edits fan the transform cluster too -- the
        // manipulation panel re-reads the new selection's transform.
        emitSelectionClusterChanged();
}

// SEL-MODIFIERS-RECT (upstream GLCanvas3D.cpp:4135 Alt = volume selection
// mode + KBShortcutsDialog.cpp:235): source-index twin of selectVolume() --
// the viewport pick carries (sourceObjectIndex, volumeIndex) directly and has
// no filtered-list row to map through.
// OWzx (2026-11-11, X6 补全)：体行双击 = 缩放到该体的世界坐标包围盒。
// AABB 链 = 体 mesh → 体变换 → 实例变换（与 11608 的快照合并循环同一变换
// 顺序）。世界中心 + 半径走既有 requestFitView(cx,cy,cz,r) 管道。
bool EditorViewModel::zoomToVolume(int sourceIndex, int volumeIndex)
{
  if (!projectService_ || sourceIndex < 0 || volumeIndex < 0)
    return false;
  const Slic3r::Model *model = projectService_->rawModel();
  if (!model || size_t(sourceIndex) >= model->objects.size())
    return false;
  const Slic3r::ModelObject *obj = model->objects[size_t(sourceIndex)];
  if (!obj || size_t(volumeIndex) >= obj->volumes.size())
    return false;
  const Slic3r::ModelVolume *volume = obj->volumes[size_t(volumeIndex)];
  if (!volume)
    return false;
  Slic3r::TriangleMesh volumeMesh(volume->mesh());
  volumeMesh.transform(volume->get_transformation().get_matrix(), true);
  Slic3r::BoundingBoxf3 worldBox = volumeMesh.bounding_box();
  for (const Slic3r::ModelInstance *instance : obj->instances) {
    if (!instance)
      continue;
    Slic3r::TriangleMesh instanceMesh(volumeMesh);
    instanceMesh.transform(instance->get_transformation().get_matrix(), true);
    worldBox.merge(instanceMesh.bounding_box());
  }
  if (worldBox.radius() <= 0.f)
    return false;
  const Slic3r::Vec3d c = worldBox.center();
  m_volumeFitHint = QVector4D(float(c.x()), float(c.y()), float(c.z()),
                              float(worldBox.radius()));
  emit volumeFitHintChanged();
  return true;
  return false;
}

bool EditorViewModel::moveVolume(int sourceObjectIndex, int fromIndex, int toIndex)
{
  if (!projectService_)
    return false;
  return projectService_->moveVolume(sourceObjectIndex, fromIndex, toIndex);
}

bool EditorViewModel::renameVolume(int sourceObjectIndex, int volumeIndex,
                                   const QString &newName)
{
  if (!projectService_)
    return false;
  return projectService_->renameVolume(sourceObjectIndex, volumeIndex, newName);
}

void EditorViewModel::selectVolumeBySource(int sourceIndex, int volumeIndex)
{
  simplifyPreviewCancel();
  if (sourceIndex < 0 || sourceIndex >= m_objects.size())
    return;
  if (volumeIndex < 0 || !projectService_ || projectService_->objectVolumeCount(sourceIndex) <= volumeIndex)
    return;

  m_selectedSourceIndices.clear();
  m_selectedSourceIndices.insert(sourceIndex);
  m_primarySelectedSourceIndex = sourceIndex;
  m_selectedVolumeObjectSourceIndex = sourceIndex;
  m_selectedVolumeIndices.clear();
  m_selectedVolumeIndices.insert(volumeIndex);
  m_selectedVolumeIndex = volumeIndex;
  // PER-INSTANCE-SEL: volume scope is disjoint with the instance scope.
  m_selectedInstanceKeysSet.clear();
  m_primaryInstanceIndex = -1;
  // S1: selection edits fan the transform cluster too -- the
        // manipulation panel re-reads the new selection's transform.
        emitSelectionClusterChanged();
}

// SEL-MODIFIERS-RECT (upstream _update_selection_from_hover,
// GLCanvas3D.cpp:9518-9600): apply a finished rubber-band stroke. The
// viewport owns the projection (which visible objects the screen rect hits);
// this method owns the selection state transition.
void EditorViewModel::selectObjectsInRect(int modifiers, const QRectF &rect,
                                          const QVariantList &containedSourceIndices)
{
  // rect rides along for traceability of the upstream data flow
  // (GLSelectionRectangle); the containment decision itself is the viewport's.
  Q_UNUSED(rect);

  // Upstream reads the live modifiers at release (:9520): Alt turns the
  // rectangle into a deselect stroke (GLCanvas3D.cpp:8676).
  const bool altPressed = (modifiers & int(Qt::AltModifier)) != 0;
  const bool ctrlPressed = (modifiers & int(Qt::ControlModifier)) != 0;

  QList<int> contained;
  for (const QVariant &entry : containedSourceIndices)
  {
    const int sourceIndex = entry.toInt();
    if (sourceIndex >= 0 && sourceIndex < m_objects.size() && !contained.contains(sourceIndex))
      contained.append(sourceIndex);
  }

  simplifyPreviewCancel();
  if (!altPressed)
  {
    // Select stroke: nothing contained clears the selection unless Ctrl is
    // held (:9522-9526). Otherwise Select clears first (:9576-9577) and adds
    // every contained object (:9579-9587) -- Ctrl keeps the previous
    // selection for an additive stroke.
    if (contained.isEmpty())
    {
      if (!ctrlPressed)
        clearObjectSelection();
      return;
    }
    if (!ctrlPressed)
      m_selectedSourceIndices.clear();
    for (int sourceIndex : contained)
      m_selectedSourceIndices.insert(sourceIndex);
    m_primarySelectedSourceIndex = contained.front();
    m_selectedVolumeObjectSourceIndex = -1;
    m_selectedVolumeIndices.clear();
    m_selectedVolumeIndex = -1;
    m_selectedInstanceKeysSet.clear();
    m_primaryInstanceIndex = -1;
    // S1: selection edits fan the transform cluster too -- the
        // manipulation panel re-reads the new selection's transform.
        emitSelectionClusterChanged();
  }
  else
  {
    // Deselect stroke: remove every contained object (:9588-9589); nothing
    // contained leaves the selection untouched.
    if (contained.isEmpty())
      return;
    for (int sourceIndex : contained)
    {
      m_selectedSourceIndices.remove(sourceIndex);
      if (m_primarySelectedSourceIndex == sourceIndex)
        m_primarySelectedSourceIndex = -1;
      if (m_selectedVolumeObjectSourceIndex == sourceIndex)
      {
        m_selectedVolumeObjectSourceIndex = -1;
        m_selectedVolumeIndices.clear();
        m_selectedVolumeIndex = -1;
      }
    }
    m_selectedInstanceKeysSet.clear();
    m_primaryInstanceIndex = -1;
    ensureValidObjectSelection(false);
    // S1: selection edits fan the transform cluster too -- the
        // manipulation panel re-reads the new selection's transform.
        emitSelectionClusterChanged();
  }
}

void EditorViewModel::selectAllVisibleObjects()
{
  simplifyPreviewCancel();
  const QList<int> visibleIndices = visibleObjectIndices();
  if (visibleIndices.isEmpty())
    return;

  m_selectedSourceIndices.clear();
  for (int sourceIndex : visibleIndices)
    m_selectedSourceIndices.insert(sourceIndex);
  m_primarySelectedSourceIndex = visibleIndices.front();
  m_selectedVolumeObjectSourceIndex = -1;
  m_selectedVolumeIndices.clear();
  m_selectedVolumeIndex = -1;
  m_selectedInstanceKeysSet.clear();
  m_primaryInstanceIndex = -1;
  // S1: selection edits fan the transform cluster too -- the
  // manipulation panel re-reads the new selection's transform.
  emitSelectionClusterChanged();
}

void EditorViewModel::setSelectedObjectsPrintable(bool printable)
{
  if (!canSetSelectionPrintable())
    return;

  // P16.8: per-object printable enters the undo stack (upstream
  // set_printable takes a snapshot, Selection.cpp:519 / ObjectList
  // toggle_printable_state take_snapshot GUI_ObjectList.cpp:5830).
  QList<QPair<int, bool>> before; // (sourceIndex, oldPrintable)
  QSet<int> affectedPlates;
  for (int sourceIndex : m_selectedSourceIndices)
  {
    if (sourceIndex >= 0 && sourceIndex < m_objects.size())
    {
      const int plateIndex = projectService_ ? projectService_->plateIndexForObject(sourceIndex) : -1;
      if (!projectService_ || !projectService_->setObjectPrintable(sourceIndex, printable))
      {
        statusText_ = projectService_ ? projectService_->lastError() : QStringLiteral("服务不可用");
        emit stateChanged();
        return;
      }
      before.append({sourceIndex, !printable});
      m_objects[sourceIndex].printable = printable;
      if (plateIndex >= 0)
        affectedPlates.insert(plateIndex);
    }
  }

  if (m_undoManager && !before.isEmpty())
  {
    m_undoManager->beginMacro(tr("Set Printable"));
    for (const auto &entry : before)
      m_undoManager->push(new PrintableCommand(entry.first, -1, entry.second, printable, projectService_));
    m_undoManager->endMacro();
  }

  for (int plateIndex : affectedPlates)
    invalidateSliceResultsForPlate(plateIndex);
  statusText_ = printable ? QStringLiteral("已将所选对象设为可打印") : QStringLiteral("已将所选对象设为不参与打印");
  emit stateChanged();
}

void EditorViewModel::deleteSelection()
{
  // 5.2 batch B4 (upstream GLGizmoCut.cpp:4039-4043 routes the Delete key to
  // delete_selected_connectors while connector editing has a selection):
  // with connector editing on and pins selected, Delete removes the PINS,
  // never the whole 3D object.
  if (m_advCutConnectors && !m_advancedCutSelectedConnectors.isEmpty())
  {
    deleteSelectedCutConnectors();
    return;
  }
  if (hasSelectedVolume())
  {
    deleteSelectedVolumesBySource();
    return;
  }

  if (selectedObjectCount() > 1)
  {
    deleteSelectedObjects();
    return;
  }

  const int index = selectedObjectIndex();
  if (index >= 0)
    deleteObject(index);
}

void EditorViewModel::duplicateSelectedObjects()
{
  if (!canDuplicateSelectedObjects())
    return;

  // 收集所有选中的源索引（按从大到小排列，避免插入导致索引偏移问题）
  QList<int> selected = m_selectedSourceIndices.values();
  std::sort(selected.begin(), selected.end(), std::greater<int>());

  if (selected.isEmpty())
    return;

  // Track clones for undo commands
  QList<QPair<int, int>> clonePairs; // (sourceIndex, clonedIndex)

  // 逐个复制
  bool anySuccess = false;
  for (int srcIdx : selected)
  {
    const int newIdx = projectService_->duplicateObject(srcIdx);
    if (newIdx >= 0)
    {
      anySuccess = true;
      clonePairs.append({srcIdx, newIdx});
    }
  }

  if (anySuccess)
  {
    rebuildObjectEntriesFromService();
    refreshMeshCacheAndFitHint();
    invalidateSliceResultsForCurrentPlate();

    // Push undo commands (in reverse order so undo restores correctly)
    if (m_undoManager)
    {
      if (clonePairs.size() == 1)
      {
        m_undoManager->push(new CloneCommand(clonePairs[0].first, clonePairs[0].second, projectService_));
      }
      else if (clonePairs.size() > 1)
      {
        m_undoManager->beginMacro(QObject::tr("Clone %1 Objects").arg(clonePairs.size()));
        for (int i = clonePairs.size() - 1; i >= 0; --i)
          m_undoManager->push(new CloneCommand(clonePairs[i].first, clonePairs[i].second, projectService_));
        m_undoManager->endMacro();
      }
    }

    emit stateChanged();
  }
}

bool EditorViewModel::hasClipboardContent() const
{
  return !m_clipboard.isEmpty();
}

void EditorViewModel::copySelectedObjects()
{
  if (!canDuplicateSelectedObjects())
    return;

  // 复制选中对象元数据到内部剪贴板（对齐上游 Selection::copy_to_clipboard）
  m_clipboard.clear();
  m_clipboardSnapshots.clear();
  QList<int> sorted = m_selectedSourceIndices.values();
  std::sort(sorted.begin(), sorted.end());
  for (int srcIdx : sorted)
  {
    if (srcIdx >= 0 && srcIdx < m_objects.size())
    {
      m_clipboard.append(m_objects[srcIdx]);
      // v5.16 (UNDO-05): 深拷贝对象为 3MF 快照，粘贴时恢复网格/变换/配置
      // 覆盖（对齐上游 Selection::copy_to_clipboard 的对象深拷贝语义）。
      m_clipboardSnapshots.append(projectService_
                                      ? projectService_->captureFullObjectSnapshot(srcIdx)
                                      : QByteArray());
    }
  }
  emit historyAndClipboardChanged();
}

void EditorViewModel::pasteObjects()
{
  if (!projectService_ || m_clipboard.isEmpty())
    return;
  // 粘贴：对每个剪贴板条目添加新对象（对齐上游 Selection::paste_objects_from_clipboard）
  m_selectedSourceIndices.clear();
  QList<QPair<int, QString>> addedPairs; // (newIndex, name)
  // Paste lands on the current plate; after a delete-all the plate list is
  // reset with current == -1, in which case plate 0 is the (single) target.
  const int currentPlate = projectService_->currentPlateIndex();
  const int pastePlate = currentPlate >= 0 ? currentPlate : 0;

  for (int e = 0; e < m_clipboard.size(); ++e)
  {
    const auto &entry = m_clipboard[e];
    const QByteArray snap = e < m_clipboardSnapshots.size()
                                ? m_clipboardSnapshots[e]
                                : QByteArray();
    int newIdx = -1;
    if (!snap.isEmpty())
    {
      // v5.16 (UNDO-05): 用整对象快照恢复网格/volumes/配置（末端 append），
      // 再对 pos.x + 5mm 平移防重叠（对齐上游 paste 后 find_displacements 思想）。
      newIdx = projectService_->restoreFullObjectSnapshot(snap, -1, entry.name,
                                                          entry.printable, true,
                                                          pastePlate);
      if (newIdx >= 0)
      {
        const QVector3D pos = projectService_->objectPosition(newIdx);
        projectService_->setObjectPosition(newIdx, pos.x() + 5.0f, pos.y(), pos.z());
      }
    }
    if (newIdx < 0)
    {
      // 无快照回退：旧名字路径（mock 模式）
      newIdx = projectService_->addObject(entry.name);
    }
    if (newIdx >= 0)
    {
      m_selectedSourceIndices.insert(newIdx);
      addedPairs.append({newIdx, entry.name});
    }
  }

  // Push undo commands
  if (m_undoManager && !addedPairs.isEmpty())
  {
    if (addedPairs.size() == 1)
    {
      m_undoManager->push(new AddObjectCommand(addedPairs[0].first, addedPairs[0].second, projectService_));
    }
    else
    {
      m_undoManager->beginMacro(QObject::tr("Paste %1 Objects").arg(addedPairs.size()));
      for (const auto &pair : addedPairs)
        m_undoManager->push(new AddObjectCommand(pair.first, pair.second, projectService_));
      m_undoManager->endMacro();
    }
  }

  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  emit stateChanged();
}
