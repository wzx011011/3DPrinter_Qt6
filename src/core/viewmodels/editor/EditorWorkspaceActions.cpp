#include "core/services/MultipartPrompt.h"
#include <QDir>
#include <QStandardPaths>
#include <utility>
#include "core/util/LocalPath.h"
#include "core/viewmodels/editor/EditorViewModelInternal.h"
#include "core/services/CadParametricService.h"

using namespace OWzx::EditorInternal;


bool EditorViewModel::loadFile(const QString &filePath)
{
  // Accepts a local path or the file:// URL string a QML dialog hands over.
  const QString localPath = OWzx::urlToLocalPath(filePath);
  const bool started = projectService_->loadFileForEditor(localPath);
  if (started)
  {
    // Import is transactional. Keep the live selection, geometry and slice
    // available until the service actually adopts the candidate.
    m_pendingLoadIsModelImport = true;
    m_preLoadModelCount = projectService_->modelCount();
    statusText_ = QStringLiteral("正在加载...");
  }
  else
  {
    statusText_ = projectService_->lastError();
  }
  emit stateChanged();
  return started;
}

// Phase 237 (VIEW-04): unit-inference proxy + conversion application.
// Detection: ProjectService::loadedObjectUnitHint (ported upstream
// thresholds, Model.cpp:763-815). Application: the existing
// ProjectService::convertObjectUnits path (ModelObject::convert_units),
// which is the OWzx equivalent of upstream convert_from_meters(true) /
// convert_from_imperial_units(true) (Plater.cpp:4244/4252).
int EditorViewModel::loadedObjectUnitHint(int objectIndex) const
{
  return projectService_ ? projectService_->loadedObjectUnitHint(objectIndex) : 0;
}

bool EditorViewModel::applyUnitConversion(int objectIndex, int conversionType)
{
  if (!projectService_)
    return false;
  const bool ok = projectService_->convertObjectUnits(objectIndex, conversionType);
  if (ok)
  {
    // Mirror convertSelectedObjectUnits' post-conditions: rebuild the object
    // entries + scene caches, drop the stale slice results.
    rebuildObjectEntriesFromService();
    refreshMeshCacheAndFitHint();
    invalidateSliceResultsForCurrentPlate();
    // F8: convertObjectUnits swaps in a NEW ModelObject (scaled geometry).
    // RhiViewport re-uploads only via the meshData Q_PROPERTY binding, whose
    // NOTIFY is sceneTopologyChanged -- stateChanged alone left the stale
    // mesh batch rendering and the info-toast dims never re-evaluated.
    emit sceneTopologyChanged();
    // The info toast reads selectedObjectInfoText (NOTIFY selectionChanged);
    // its dims memo rebuilds on the next read after the refresh above.
    emit selectionChanged();
    statusText_ = tr("Units converted");
  }
  else
  {
    statusText_ = projectService_->lastError();
  }
  emit stateChanged();
  return ok;
}

// Phase 237 (VIEW-06): uniform scale-to-fit for the selection. Port of the
// upstream rectangle branch (Selection.cpp:1449-1462): the printable volume
// is the bed rectangle extended to bedMaxHeight; the selection bbox gets a
// +0.02 mm guard; s = min(pv.x/box.x, pv.y/box.y, pv.z/box.z); after the
// uniform scale the selection is re-centered on the bed and dropped so
// min z sits on the plate (upstream fit lambda, Selection.cpp:1421-1447 —
// "center selection on print bed" + offset.z = -bbox.min.z).
double EditorViewModel::scaleSelectionToFitBed()
{
  if (!projectService_ || m_selectedSourceIndices.isEmpty())
    return 0.0;

  const QVariantMap box = projectService_->selectionWorldBoundingBox(m_selectedSourceIndices.values());
  if (box.isEmpty())
    return 0.0;

  // Printable volume in GL coords: X = [originX, originX + bedWidth],
  // Z (GL y) = [originY, originY + bedDepth], Y (GL z) = [0, bedMaxHeight].
  const float pvX = bedWidth();
  const float pvY = bedDepth();
  const float pvZ = bedMaxHeight();
  // +0.02mm guard (Selection.cpp:1453-1454).
  const double boxX = box.value(QStringLiteral("maxX")).toDouble() - box.value(QStringLiteral("minX")).toDouble() + 0.02;
  const double boxY = box.value(QStringLiteral("maxZ")).toDouble() - box.value(QStringLiteral("minZ")).toDouble() + 0.02;
  const double boxZ = box.value(QStringLiteral("maxY")).toDouble() - box.value(QStringLiteral("minY")).toDouble() + 0.02;
  const double sx = boxX > 0.0 ? double(pvX) / boxX : 0.0;
  const double sy = boxY > 0.0 ? double(pvY) / boxY : 0.0;
  const double sz = boxZ > 0.0 ? double(pvZ) / boxZ : 0.0;
  if (sx <= 0.0 || sy <= 0.0 || sz <= 0.0)
    return 0.0;
  const double s = std::min(sx, std::min(sy, sz));
  if (s <= 0.0 || std::abs(s - 1.0) < 1e-9)
    return 0.0;

  // Capture pre-transform state for the undo macro (upstream takes one
  // "Scale To Fit" snapshot, Selection.cpp:1425).
  struct ObjectBefore
  {
    int index;
    QVector3D position;
    QVector3D rotation;
    QVector3D scale;
  };
  QList<ObjectBefore> before;
  before.reserve(m_selectedSourceIndices.size());
  for (const int index : m_selectedSourceIndices)
    before.append(ObjectBefore{index, projectService_->objectPosition(index),
                               projectService_->objectRotation(index),
                               projectService_->objectScale(index)});

  // Uniform scale (multiply every scale component; upstream scales the
  // instance scaling vector by s * Vec3d::Ones()).
  for (const ObjectBefore &entry : before)
  {
    const QVector3D scale = projectService_->objectScale(entry.index);
    projectService_->setObjectScale(entry.index,
                                    float(scale.x() * s), float(scale.y() * s), float(scale.z() * s));
  }

  // Re-center the scaled selection on the bed center, then drop min height
  // to the plate (upstream translate(print_volume.center() - bbox.center())
  // with offset.z = -bbox.min.z).
  const QVariantMap scaledBox = projectService_->selectionWorldBoundingBox(m_selectedSourceIndices.values());
  if (!scaledBox.isEmpty())
  {
    const double centerX = 0.5 * (scaledBox.value(QStringLiteral("minX")).toDouble()
                                  + scaledBox.value(QStringLiteral("maxX")).toDouble());
    const double centerZ = 0.5 * (scaledBox.value(QStringLiteral("minZ")).toDouble()
                                  + scaledBox.value(QStringLiteral("maxZ")).toDouble());
    const double minY = scaledBox.value(QStringLiteral("minY")).toDouble();
    const double targetX = double(bedOriginX() + bedWidth() * 0.5f);
    // AXES-ROT: scene Z negates the slic3r bed-center Y.
    const double targetZ = -double(bedOriginY() + bedDepth() * 0.5f);
    for (const ObjectBefore &entry : before)
    {
      const QVector3D pos = projectService_->objectPosition(entry.index);
      projectService_->setObjectPosition(entry.index,
                                          float(pos.x() + (targetX - centerX)),
                                          float(pos.y() - minY),
                                          float(pos.z() + (targetZ - centerZ)));
    }
  }

  if (m_undoManager)
  {
    m_undoManager->beginMacro(tr("Scale To Fit"));
    for (const ObjectBefore &entry : before)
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
  // S3: scale-to-fit is a pure scale transform -- the
  // meshBatchInstanceTransforms channel carries it; the refresh is
  // topology-only by contract.
  invalidateSliceResultsForCurrentPlate();
  statusText_ = tr("Selection scaled to fit (x%1)").arg(s, 0, 'f', 3);
  emit stateChanged();
  return s;
}

// Phase 237 (VIEW-06) + AU-gcode3mf: export sliced G-code as *.gcode.3mf
// (upstream Plater::export_gcode_3mf, Plater.cpp:19612). Single-plate and
// all-plates (PLATE_ALL_IDX) share the async service dispatch; the write
// runs on the service worker from a GUI-thread payload snapshot and the
// terminal outcome lands in onGcode3mfExportFinished.
bool EditorViewModel::dispatchGcode3mfExport(int plateIndex, const QString &targetPath)
{
  if (!projectService_ || !sliceService_ || m_gcode3mfExporting
      || sliceService_->slicing() || sliceService_->exportBusy())
    return false;
  QString localPath = OWzx::urlToLocalPath(targetPath);
  if (localPath.isEmpty())
    return false;
  // A native Save dialog confirms only the exact path it returned.
  // Reconfirm if adding the sliced archive suffix exposes another file.
  if (!localPath.endsWith(QStringLiteral(".3mf"), Qt::CaseInsensitive)) {
    localPath += localPath.endsWith(QStringLiteral(".gcode"), Qt::CaseInsensitive)
                   ? QStringLiteral(".3mf") : QStringLiteral(".gcode.3mf");
    const QFileInfo finalTarget(localPath);
    if (finalTarget.exists() || finalTarget.isSymLink()) {
      emit gcode3mfOverwriteRequested(plateIndex, localPath);
      return false;
    }
  }

  QMap<int, QString> gcodeByPlate;
  if (plateIndex >= 0)
  {
    if (!canExportGCode())
    {
      statusText_ = exportActionHint();
      emit stateChanged();
      return false;
    }
    gcodeByPlate.insert(plateIndex, sliceService_->plateOutputPath(plateIndex));
  }
  else
  {
    for (int i = 0; i < plateCount(); ++i)
    {
      const QString path = sliceService_->plateOutputPath(i);
      if (!path.isEmpty() && QFileInfo::exists(path))
        gcodeByPlate.insert(i, path);
    }
    if (gcodeByPlate.isEmpty())
    {
      statusText_ = exportActionHint();
      emit stateChanged();
      return false;
    }
  }
  // Batch 4A (slice_info): the per-plate capture made in the slice worker
  // feeds Metadata/slice_info.config (upstream store_to_3mf_structure reads
  // the same slice-result stats at export time).
  const QMap<int, OWzx::PlateSliceExportInfo> sliceInfoByPlate =
      sliceService_->plateSliceInfos();
  std::vector<std::shared_ptr<const OWzx::SliceOutput>> outputs;
  for (const auto &path : std::as_const(gcodeByPlate))
    if (auto output = sliceService_->retainOutput(path))
      outputs.push_back(std::move(output));
  if (!projectService_->exportGcode3mfAsync(plateIndex, localPath, gcodeByPlate,
                                            sliceInfoByPlate, std::move(outputs)))
  {
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  m_gcode3mfExporting = true;
  emit gcode3mfExportingChanged();
  statusText_ = tr("Exporting sliced file: %1").arg(QFileInfo(localPath).fileName());
  emit stateChanged();
  return true;
}

bool EditorViewModel::requestExportGcode3mf(const QString &targetPath)
{
  return dispatchGcode3mfExport(currentPlateIndex(), targetPath);
}

bool EditorViewModel::requestExportGcode3mfAll(const QString &targetPath)
{
  return dispatchGcode3mfExport(-2 /*PLATE_ALL_IDX*/, targetPath);
}

void EditorViewModel::cancelExportGcode3mf()
{
  if (projectService_)
    projectService_->cancelGcode3mfExport();
}


// AU-gcode3mf follow-up: ordinary project 3MF pure export (upstream
// Plater::export_3mf_copy). Async via the service snapshot/worker; project
// identity, dirty baseline and recents are untouched by construction.
bool EditorViewModel::requestExportProject3mfCopy(const QString &targetPath)
{
  if (!projectService_ || m_project3mfExporting || m_gcode3mfExporting)
    return false;
  if (projectService_->modelCount() == 0)
  {
    statusText_ = exportActionHint();
    emit stateChanged();
    return false;
  }
  QString localPath = OWzx::urlToLocalPath(targetPath);
  if (localPath.isEmpty())
    return false;
  if (!localPath.endsWith(QStringLiteral(".3mf"), Qt::CaseInsensitive))
    localPath += QStringLiteral(".3mf");
  if (!projectService_->exportProject3mfCopyAsync(localPath))
  {
    statusText_ = projectService_->lastError();
    emit stateChanged();
    return false;
  }
  m_project3mfExporting = true;
  emit project3mfExportingChanged();
  statusText_ = tr("Exporting project 3MF: %1").arg(QFileInfo(localPath).fileName());
  emit stateChanged();
  return true;
}

void EditorViewModel::cancelExportProject3mf()
{
  if (projectService_)
    projectService_->cancelProject3mfExport();
}

void EditorViewModel::onProject3mfExportFinished(bool success, const QString &filePath,
                                                 const QString &error)
{
  m_project3mfExporting = false;
  emit project3mfExportingChanged();
  statusText_ = success
      ? tr("Project 3MF exported: %1").arg(QFileInfo(filePath).fileName())
      : (error.isEmpty() ? projectService_->lastError() : error);
  emit stateChanged();
}

void EditorViewModel::onGcode3mfExportFinished(bool success, const QString &filePath,
                                               const QString &error)
{
  m_gcode3mfExporting = false;
  emit gcode3mfExportingChanged();
  statusText_ = success
      ? tr("Sliced file exported: %1").arg(QFileInfo(filePath).fileName())
      : (error.isEmpty() ? projectService_->lastError() : error);
  emit stateChanged();
}

int EditorViewModel::checkObjectsOutsideBed()
{
  // Phase 236 (DLG-03): RecenterDialog input (upstream
  // Plater::check_outside_state feeds the outside-bed warning dialog).
  // Q8(2): runs the SAME real-bed scan as checkViewportWarnings
  // (scanObjectsAgainstBed) -- one detection track, no second opinion.
  m_objectsOutsideBed.clear();
  if (!projectService_)
    return 0;

  const BedOutsideScan scan = scanObjectsAgainstBed(5.0f); // tolerance shared with the warning banner
  const QStringList names = projectService_->objectNames();
  QSet<int> listed;
  for (const BedOutsideScan::Entry &entry : scan.outside)
  {
    if (entry.index >= names.size() || listed.contains(entry.index))
      continue;
    listed.insert(entry.index);
    QVariantMap map;
    map.insert(QStringLiteral("index"), entry.index);
    map.insert(QStringLiteral("name"), names.at(entry.index));
    m_objectsOutsideBed.append(map);
  }
  emit stateChanged();
  return m_objectsOutsideBed.size();
}

int EditorViewModel::recenterObjectsOutsideBed()
{
  // Phase 236 (DLG-03): RecenterDialog confirm action. Clamps each outside
  // object's footprint into the printable rectangle (keeps the height).
  // Q8(2): same footprint helper + the same bed Q_PROPERTYs as the detection
  // scan, and the clamp now moves the real bed-plane axes (slic3r x / depth
  // = -GL z) instead of the old (x, height) pair.
  if (!projectService_)
    return 0;
  const float bedW = bedWidth();
  const float bedD = bedDepth();
  const float originX = bedOriginX();
  const float originY = bedOriginY();
  constexpr float margin = 5.0f;

  int moved = 0;
  const auto outsideEntries = scanObjectsAgainstBed(margin).outside;
  QSet<int> changedPlates;
  for (const auto &entry : outsideEntries)
  {
    const auto pos = entry.instance >= 0 ? projectService_->instancePosition(entry.index, entry.instance)
                                         : projectService_->objectPosition(entry.index);
    const float halfW = (entry.maxX - entry.minX) / 2.f;
    const float halfD = (entry.maxY - entry.minY) / 2.f;
    const float x = (entry.maxX + entry.minX) / 2.f;
    const float y = (entry.maxY + entry.minY) / 2.f;
    const float lowX = originX + margin + halfW;
    const float highX = originX + bedW - margin - halfW;
    const float lowY = originY + margin + halfD;
    const float highY = originY + bedD - margin - halfD;
    float newX = highX > lowX ? qBound(lowX, x, highX)
                              : originX + bedW * 0.5f;
    float newY = highY > lowY ? qBound(lowY, y, highY)
                              : originY + bedD * 0.5f;

    auto overlapsExclude = [&](float cx, float cy) -> bool {
      const int rectCount = m_bedExcludeAreas.size() / 8;
      for (int r = 0; r < rectCount; ++r)
      {
        const int base = r * 8;
        float exMinX = m_bedExcludeAreas.at(base).toFloat();
        float exMinY = m_bedExcludeAreas.at(base + 1).toFloat();
        float exMaxX = exMinX, exMaxY = exMinY;
        for (int k = 1; k < 4; ++k)
        {
          const float px = m_bedExcludeAreas.at(base + k * 2).toFloat();
          const float py = m_bedExcludeAreas.at(base + k * 2 + 1).toFloat();
          exMinX = std::min(exMinX, px);
          exMaxX = std::max(exMaxX, px);
          exMinY = std::min(exMinY, py);
          exMaxY = std::max(exMaxY, py);
        }
        if (cx + halfW > exMinX + 0.05f && cx - halfW < exMaxX - 0.05f &&
            cy + halfD > exMinY + 0.05f && cy - halfD < exMaxY - 0.05f)
          return true;
      }
      return false;
    };
    if (overlapsExclude(newX, newY))
    {
      const int rectCount = m_bedExcludeAreas.size() / 8;
      float bestDistSq = std::numeric_limits<float>::max();
      float bestX = originX + bedW * 0.5f;
      float bestY = originY + bedD * 0.5f;
      for (int r = 0; r < rectCount; ++r)
      {
        const int base = r * 8;
        float exMinX = m_bedExcludeAreas.at(base).toFloat();
        float exMinY = m_bedExcludeAreas.at(base + 1).toFloat();
        float exMaxX = exMinX, exMaxY = exMinY;
        for (int k = 1; k < 4; ++k)
        {
          const float px = m_bedExcludeAreas.at(base + k * 2).toFloat();
          const float py = m_bedExcludeAreas.at(base + k * 2 + 1).toFloat();
          exMinX = std::min(exMinX, px);
          exMaxX = std::max(exMaxX, px);
          exMinY = std::min(exMinY, py);
          exMaxY = std::max(exMaxY, py);
        }
        const float cand[4][2] = {
            {exMaxX + halfW + 1.0f, newY},
            {exMinX - halfW - 1.0f, newY},
            {newX, exMaxY + halfD + 1.0f},
            {newX, exMinY - halfD - 1.0f}};
        for (const auto &c : cand)
        {
          if (c[0] >= lowX && c[0] <= highX && c[1] >= lowY && c[1] <= highY &&
              !overlapsExclude(c[0], c[1]))
          {
            const float dSq = (c[0] - newX) * (c[0] - newX) + (c[1] - newY) * (c[1] - newY);
            if (dSq < bestDistSq)
            {
              bestDistSq = dSq;
              bestX = c[0];
              bestY = c[1];
            }
          }
        }
      }
      newX = bestX;
      newY = bestY;
    }

    const float targetX = pos.x() + newX - x;
    const float targetZ = pos.z() - (newY - y);
    const bool applied = entry.instance >= 0
        ? projectService_->setInstancePosition(entry.index, entry.instance, targetX, pos.y(), targetZ)
        : projectService_->setObjectPosition(entry.index, targetX, pos.y(), targetZ);
    if (applied) {
      ++moved;
      changedPlates.insert(entry.plate);
    }
  }
  if (moved > 0)
  {
    projectService_->syncTransformsFromModel();
    for (int plate : changedPlates)
      invalidateSliceResultsForPlate(plate);
    checkObjectsOutsideBed(); // refresh the property (emits stateChanged)
  }
  return moved;
}

QStringList EditorViewModel::listArchiveEntries(const QString &archivePath) const
{
  return projectService_ ? projectService_->listArchiveEntries(OWzx::urlToLocalPath(archivePath))
                         : QStringList();
}

bool EditorViewModel::importArchiveEntries(const QString &archivePath, const QStringList &entries)
{
  // Phase 236 (DLG-03): FileArchiveDialog confirm — extract each checked
  // entry into a temp directory and run the normal loadFile() path.
  // loadFile() parses on a worker under HAS_LIBSLIC3R, so the extracted
  // files must outlive this call: the per-import temp dir disables
  // auto-remove and relies on OS temp cleanup.
  //
  // U13: the entries are no longer sequenced by a processEvents busy-wait
  // (up to 10s of reentrant GUI pumping per entry). The queue rides the
  // service's loadFinished signal instead: startNextArchiveImport()
  // dispatches one entry, the constructor-registered continuation
  // (registered after the main loadFinished handler, so post-load rebuild
  // runs first) counts the outcome and dispatches the next. The old return
  // value counted entries whose load had merely STARTED — the delivered
  // archiveImportFinished count now reflects actual load outcomes.
  const QString localArchivePath = OWzx::urlToLocalPath(archivePath);
  if (!projectService_ || localArchivePath.isEmpty() || entries.isEmpty())
    return false;
  if (m_archiveImportActive)
  {
    statusText_ = tr("压缩包导入正在进行中");
    emit stateChanged();
    return false;
  }
  // AU-grouping: a multi-entry archive with no .3mf/.amf member takes the
  // upstream ask_multi path (Plater::load_files over the extracted set):
  // extract everything first, then let the QML decision drive one grouped
  // import. Temp dirs are intentionally leaked (async readers may still
  // hold them; the OS reclaims /tmp).
  {
    bool hasProjectFile = false;
    bool hasStepFile = false;
    for (const QString &entry : entries)
    {
      const QString suffix = QFileInfo(entry).suffix().toLower();
      if (suffix == QStringLiteral("3mf") || suffix == QStringLiteral("amf"))
        hasProjectFile = true;
      if (suffix == QStringLiteral("step") || suffix == QStringLiteral("stp"))
        hasStepFile = true;
    }
    // STEP entries keep the sequential flow: their StepMeshDialog prompt
    // fires during the per-entry load (cancel stops the sequence), which a
    // pre-extraction grouping decision would break. Grouping applies to
    // STEP-free multi-entry archives only (recorded boundary).
    if (entries.size() > 1 && !hasProjectFile && !hasStepFile)
    {
      QStringList extractedPaths;
      for (const QString &entry : entries)
      {
        QTemporaryDir tempDir(QDir::temp().filePath(QStringLiteral("owzx-archive-XXXXXX")));
        tempDir.setAutoRemove(false);
        if (!tempDir.isValid())
          continue;
        const QString extracted =
            projectService_->extractArchiveEntry(localArchivePath, entry, tempDir.path());
        if (!extracted.isEmpty())
          extractedPaths.append(extracted);
      }
      if (!extractedPaths.isEmpty())
      {
        emit importGroupingRequested(extractedPaths);
        return true;
      }
    }
  }
  m_archiveImportActive = true;
  m_archiveImportArchivePath = localArchivePath;
  m_archiveImportPendingEntries = entries;
  m_archiveImportTotalCount = entries.size();
  m_archiveImportedCount = 0;
  emit stateChanged();
  startNextArchiveImport();
  return true;
}

void EditorViewModel::startNextArchiveImport()
{
  while (!m_archiveImportPendingEntries.isEmpty())
  {
    const QString entry = m_archiveImportPendingEntries.takeFirst();
    QTemporaryDir tempDir(QDir::temp().filePath(QStringLiteral("owzx-archive-XXXXXX")));
    tempDir.setAutoRemove(false); // async load reads the files after return
    if (!tempDir.isValid())
      continue;
    const QString extracted = projectService_->extractArchiveEntry(m_archiveImportArchivePath, entry, tempDir.path());
    if (extracted.isEmpty())
      continue;
    if (loadFile(extracted))
      return; // async load in flight; the loadFinished continuation re-enters here
    // Synchronous rejection (service busy / missing file): nothing is in
    // flight to wait for, so move on to the next entry.
  }
  finishArchiveImportSequence();
}

void EditorViewModel::finishArchiveImportSequence()
{
  const int imported = m_archiveImportedCount;
  const int requested = m_archiveImportTotalCount;
  m_archiveImportActive = false;
  m_archiveImportArchivePath.clear();
  m_archiveImportPendingEntries.clear();
  m_archiveImportTotalCount = 0;
  m_archiveImportedCount = 0;
  if (imported > 0)
    statusText_ = tr("已从压缩包导入 %1 个模型").arg(imported);
  // imported == 0: the failing entry's loadFinished delivery already put
  // the real reason into statusText_; do not overwrite it here.
  emit archiveImportFinished(imported, requested);
  emit stateChanged();
}

void EditorViewModel::clearWorkspace()
{
  cancelAssemblyDrag(false);
  if (projectService_)
    projectService_->clearProject();
  if (sliceService_)
    sliceService_->clearResults();

  // 新建/清空工作区时清除撤销栈（对齐上游 UndoRedo::reset）
  clearUndoStack();

  m_objects.clear();
  m_selectedSourceIndices.clear();
  m_collapsedGroupKeys.clear();
  m_collapsedObjectSourceIndices.clear();
  m_primarySelectedSourceIndex = -1;
  m_selectedVolumeObjectSourceIndex = -1;
  m_selectedVolumeIndices.clear();
  m_selectedVolumeIndex = -1;
  m_stalePlateKeys.clear();
  m_failedPlateKeys.clear();
  m_pendingPreviewAfterSlice = false;
  m_previewReusedPreviousGcode = false;
  m_slicingAll = false;
  m_fitHint = QVector4D();
  if (m_sceneRenderStore)
    m_sceneRenderStore->clearSceneSnapshot();
  m_cachedMeshBatchSourceObjectIndices.clear();
  statusText_ = QStringLiteral("已新建项目");
  // S1: ProjectService::clearProject emits NOTHING -- this local emission is
  // the only carrier. A cleared workspace replaces the whole scene (mesh
  // blob, batch tables, selection, plate list, current plate), so the switch
  // signal + the full cluster fan-out.
  emit currentPlateIndexChanged();
  emitSceneTopologyClusterChanged();
  emit paintDataChanged();
}

void EditorViewModel::refreshAfterLoad()
{
  cancelAssemblyDrag(false);
  m_collapsedGroupKeys.clear();
  m_collapsedObjectSourceIndices.clear();
  m_selectedVolumeObjectSourceIndex = -1;
  m_selectedVolumeIndices.clear();
  m_selectedVolumeIndex = -1;
  m_fitHint = QVector4D();
  if (m_sceneRenderStore)
    m_sceneRenderStore->clearSceneSnapshot();
  m_cachedMeshBatchSourceObjectIndices.clear();
  m_stalePlateKeys.clear();
  m_failedPlateKeys.clear();
  m_pendingPreviewAfterSlice = false;
  m_previewReusedPreviousGcode = false;
  if (sliceService_)
    sliceService_->clearResults();
  rebuildObjectEntriesFromService();
  statusText_ = QStringLiteral("项目已加载");
  emit stateChanged();
}

void EditorViewModel::refreshAfterExternalSceneChange()
{
  // Same refresh sequence the in-VM mutation flows run (duplicateSelectedObjects):
  // entry list rebuild -> mesh cache -> current-plate slice staleness -> state.
  // Selection is NOT cleared (the external actor may select next via tools).
  rebuildObjectEntriesFromService();
  refreshMeshCacheAndFitHint();
  invalidateSliceResultsForCurrentPlate();
  emit stateChanged();
}

bool EditorViewModel::eligibleForSliceAll(int index) const
{
  return !isPlateLocked(index) && projectService_->isPlatePrintable(index)
      && plateObjectCount(index) > 0 && projectService_->isPlateReadyForSlice(index);
}

bool EditorViewModel::canSliceAll() const
{
  if (!sliceDispatchReady(/*allowAutomaticSlicing=*/true))
    return false;
  for (int i = 0; i < projectService_->plateCount(); ++i)
    if (eligibleForSliceAll(i))
      return true;
  return false;
}

bool EditorViewModel::requestSliceAll()
{
  if (!sliceDispatchReady(/*allowAutomaticSlicing=*/true))
    return false;
  if (m_cadParametricService)
    m_cadParametricService->ensureFinalGeometryActive();
  if (!sliceDispatchReady(/*allowAutomaticSlicing=*/true))
    return false;

  QList<int> plates;
  for (int i = 0; i < projectService_->plateCount(); ++i) {
    if (eligibleForSliceAll(i))
      plates.append(i);
  }
  if (plates.isEmpty())
    return false;

  // Slice All always applies the service's reuse policy. A locked or empty
  // second plate must not turn it into an explicit single-plate reslice.
  if (plates.size() == 1) {
    if (!projectService_->setCurrentPlateIndex(plates.first()))
      return false;
    emit sliceAllAdvanced(plates.first());
  } else if (!plates.contains(currentPlateIndex())
             && !hasValidSliceResultForPlate(currentPlateIndex())) {
    if (!projectService_->setCurrentPlateIndex(plates.first()))
      return false;
    emit sliceAllAdvanced(plates.first());
  }
  if (!sliceDispatchReady(/*allowAutomaticSlicing=*/true))
    return false;
  pushSliceConfigToService();
  m_previewReusedPreviousGcode = false;
  m_pendingPreviewAfterSlice = true;
  m_slicingAll = true;
  if (sliceService_->startSliceAllPlates(plates))
    return true;
  m_slicingAll = false;
  m_pendingPreviewAfterSlice = false;
  return false;
}

namespace {
const QString lastGCodeDirectoryKey = QStringLiteral("export/lastGCodeDirectory");
}

QString EditorViewModel::gcodeExportIdentity(int plateIndex) const
{
  if (!projectService_ || !sliceService_)
    return {};
  if (plateIndex == -2) {
    QStringList results;
    for (int index = 0; index < plateCount(); ++index) {
      // Sliced 3MF includes cached results even for locked plates. Plain
      // batch export also depends on each plate's current eligibility.
      const auto identity = gcodeExportIdentity(index);
      if (!identity.isEmpty()) {
        const bool eligible = !projectService_->isPlateLocked(index)
                              && projectService_->isPlatePrintable(index);
        results.append(identity + (eligible ? QStringLiteral(":1") : QStringLiteral(":0")));
      }
    }
    return results.join(QLatin1Char('|'));
  }
  const int target = plateIndex == -1 ? currentPlateIndex() : plateIndex;
  if (target < 0 || target >= plateCount())
    return {};
  const int printIndex = projectService_->platePrintIndex(target);
  const quint64 resultId = sliceService_->plateResultId(target);
  if (printIndex < 0 || !resultId)
    return {};
  // The position is part of the suggested filename. A reorder can change it
  // while the same plate and its published result are still valid.
  return QStringLiteral("%1:%2:%3").arg(target).arg(printIndex).arg(resultId);
}

QString EditorViewModel::gcodeExportValidationError(const QString &identity, int plateIndex) const
{
  if (identity.isEmpty() || identity != gcodeExportIdentity(plateIndex))
    return tr("打印盘或切片结果已更改，请重新导出。");
  return {};
}

// Only an accepted Save dialog expresses a directory preference. Send-to-host
// also exports a plate, but its temporary file must never seed user dialogs.
void EditorViewModel::rememberGCodeDialogSelection(const QUrl &file)
{
  const QFileInfo selected(file.toLocalFile());
  if (selected.isAbsolute() && !selected.fileName().isEmpty())
    QSettings().setValue(lastGCodeDirectoryKey, selected.absolutePath());
}

QUrl EditorViewModel::defaultExportGCodeUrl(int plateIndex, bool slicedProject) const
{
  // Plater::export_gcode supplies a directory and a template basename separately.
  const QFileInfo output(defaultExportGCodeFileName(plateIndex));
  QString name = output.fileName();
  if (slicedProject)
    name = output.completeBaseName() + QStringLiteral(".gcode.3mf");

  auto writableDirectory = [](const QString &path) {
    const QFileInfo dir(path);
    return dir.isAbsolute() && dir.isDir() && dir.isWritable();
  };
  QString directory = QSettings().value(lastGCodeDirectoryKey).toString();
  if (!writableDirectory(directory) && projectService_) {
    const QString project = projectService_->currentProjectPath();
    const QString source = project.isEmpty() ? projectService_->sourceFilePath() : project;
    if (!source.isEmpty())
      directory = QFileInfo(source).absolutePath();
  }
  if (!writableDirectory(directory))
    directory = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
  if (!writableDirectory(directory))
    directory = QDir::homePath();
  return QUrl::fromLocalFile(QDir(directory).filePath(name));
}

bool EditorViewModel::requestExportGCode(const QString &targetPath)
{
  if (!sliceService_)
    return false;
  if (!canExportGCode())
  {
    statusText_ = exportActionHint();
    emit stateChanged();
    return false;
  }
  const QString localPath = OWzx::urlToLocalPath(targetPath);
  if (sliceService_->exportGCodeToPath(localPath))
    return true;
  statusText_ = sliceService_->statusLabel();
  emit statusTextChanged();
  return false;
}

void EditorViewModel::requestExportPlateGCode(int plateIndex)
{
  if (!canExportPlateGCode(plateIndex))
  {
    statusText_ = sliceService_ ? sliceService_->exportBlockReason(plateIndex) : exportActionHint();
    emit stateChanged();
    return;
  }
  emit plateGCodeExportRequested(plateIndex);
}

bool EditorViewModel::exportPlateGCodeToPath(int plateIndex, const QString &targetPath)
{
  if (!sliceService_ || plateIndex < 0)
    return false;
  if (!canExportPlateGCode(plateIndex))
  {
    statusText_ = sliceService_ ? sliceService_->exportBlockReason(plateIndex) : exportActionHint();
    emit stateChanged();
    return false;
  }
  const QString localPath = OWzx::urlToLocalPath(targetPath);
  if (sliceService_->exportPlateGCodeToPath(plateIndex, localPath))
    return true;
  statusText_ = sliceService_->statusLabel();
  emit statusTextChanged();
  return false;
}

bool EditorViewModel::requestExportAllGCode(const QString &directoryPath, const QString &baseName,
                                             const QStringList &approvedPaths)
{
  if (!sliceService_)
    return false;
  if (sliceService_->slicing())
  {
    statusText_ = exportActionHint();
    emit stateChanged();
    return false;
  }

  const QString localPath = OWzx::urlToLocalPath(directoryPath);
  if (sliceService_->exportAllPlateGCodeToDirectory(localPath, baseName, approvedPaths))
    return true;
  statusText_ = sliceService_->statusLabel();
  emit statusTextChanged();
  return false;
}

// --- Arrange settings (对齐上游 ArrangeSettings) ---
float EditorViewModel::arrangeDistance() const { return m_arrangeDistance; }
void EditorViewModel::setArrangeDistance(float v)
{
  if (!qFuzzyCompare(m_arrangeDistance, v))
  {
    m_arrangeDistance = v;
    emit arrangeOptionsChanged();
  }
}
bool EditorViewModel::arrangeRotation() const { return m_arrangeRotation; }
void EditorViewModel::setArrangeRotation(bool v)
{
  if (m_arrangeRotation != v)
  {
    m_arrangeRotation = v;
    emit arrangeOptionsChanged();
  }
}
bool EditorViewModel::arrangeAlignY() const { return m_arrangeAlignY; }
void EditorViewModel::setArrangeAlignY(bool v)
{
  if (m_arrangeAlignY != v)
  {
    m_arrangeAlignY = v;
    emit arrangeOptionsChanged();
  }
}
bool EditorViewModel::arrangeMultiMaterial() const { return m_arrangeMultiMaterial; }
void EditorViewModel::setArrangeMultiMaterial(bool v)
{
  if (m_arrangeMultiMaterial != v)
  {
    m_arrangeMultiMaterial = v;
    emit arrangeOptionsChanged();
  }
}
bool EditorViewModel::arrangeAvoidCalibration() const { return m_arrangeAvoidCalibration; }
void EditorViewModel::setArrangeAvoidCalibration(bool v)
{
  if (m_arrangeAvoidCalibration != v)
  {
    m_arrangeAvoidCalibration = v;
    emit arrangeOptionsChanged();
  }
}
void EditorViewModel::resetArrangeSettings()
{
  m_arrangeDistance = 0.f;
  m_arrangeRotation = false;
  m_arrangeAlignY = false;
  m_arrangeMultiMaterial = true;
  m_arrangeAvoidCalibration = true;
  emit stateChanged();
}

// --- AU-1: background arrangement dispatch/apply -------------------------
// The nesting core (libslic3r arrangement::arrange) used to run inline on
// the GUI thread inside arrangeObjects. The split mirrors upstream's
// background ArrangeJob shape adapted to QtConcurrent: prepare captures
// polygon copies + a full-model signature on this thread, the worker packs
// the copies (polling the shared cancel flag via stopcondition), and
// applyArrangeJob re-verifies the signature before mutating anything — a
// model edited/deleted-from during the run discards the stale result.

void EditorViewModel::setArranging(bool value)
{
  if (m_arranging == value)
    return;
  m_arranging = value;
  emit arrangeProgressChanged();
  emit busyStateChanged();
  emit stateChanged();
}

void EditorViewModel::cancelLoad()
{
  if (projectService_ && loading())
    projectService_->cancelLoad();
}

int EditorViewModel::arrangeProgress() const
{
  return m_arranging && m_arrangeWatcher ? qBound(0, m_arrangeWatcher->progressValue(), 99) : 0;
}

void EditorViewModel::cancelArrange()
{
  if (m_pendingArrange && m_pendingArrange->cancel)
    m_pendingArrange->cancel->store(true);
}

QList<ArrangeUndoCommand::Entry> EditorViewModel::captureArrangeEntries(ProjectService *svc)
{
  QList<ArrangeUndoCommand::Entry> entries;
  if (!svc || !svc->rawModel())
    return entries;
  const Slic3r::Model &model = *svc->rawModel();
  for (int oi = 0; oi < int(model.objects.size()); ++oi)
  {
    const Slic3r::ModelObject *obj = model.objects[size_t(oi)];
    if (!obj)
      continue;
    for (int ii = 0; ii < int(obj->instances.size()); ++ii)
      entries.append({oi, ii, svc->objectInstanceMatrixAt(oi, ii), svc->undoObjectId(oi)});
  }
  return entries;
}

bool EditorViewModel::dispatchArrangeJob(std::unique_ptr<PendingArrange> pending)
{
  if (!pending || !pending->job || m_pendingArrange)
  {
    if (pending)
    {
      delete pending->arrangeCmd;
      delete pending->sceneCmd;
    }
    return false;
  }
  pending->cancel = std::make_shared<std::atomic_bool>(false);
  // The worker only computes placements from the job's captured inputs;
  // undo state is the lightweight ArrangeUndoCommand captured at dispatch
  // (transforms + plate metas, no snapshot bytes on either thread).
  if (!m_arrangeWatcher)
  {
    m_arrangeWatcher = new QFutureWatcher<OWzx::ArrangeOutcome>(this);
    connect(m_arrangeWatcher, &QFutureWatcherBase::progressValueChanged, this, &EditorViewModel::arrangeProgressChanged);
    connect(m_arrangeWatcher, &QFutureWatcher<OWzx::ArrangeOutcome>::finished, this,
            &EditorViewModel::onArrangeFinished);
  }
  const std::shared_ptr<OWzx::ArrangeJob> job = pending->job;
  const std::shared_ptr<std::atomic_bool> cancel = pending->cancel;
  m_pendingArrange = std::move(pending);
  m_arrangeWatcher->setFuture(QtConcurrent::run([job, cancel](QPromise<OWzx::ArrangeOutcome> &promise) {
    promise.setProgressRange(0, 100);
    promise.addResult(OWzx::computeArrangeJob(job, cancel, [&promise](int value) {
      promise.setProgressValue(value);
    }));
  }));
  setArranging(true);
  return true;
}

void EditorViewModel::onArrangeFinished()
{
  if (!m_arrangeWatcher)
    return;
  // Atomic completion (pin ArrangeJob::finalize order): capture THIS
  // flight's outcome before any signal emission, consume the flight
  // slot silently, apply + push undo from the stable post-apply state,
  // and only then publish busy=false. A direct-connected listener on
  // busyStateChanged may re-dispatch from that final emission; by then
  // the outcome is attributed, the layout applied and the undo pushed,
  // so the new flight snapshots the finished state. (Reading result()
  // after setArranging(false) let such a listener replace the shared
  // watcher future and hijack this flight's outcome.)
  const OWzx::ArrangeOutcome outcome = m_arrangeWatcher->result();
  std::unique_ptr<PendingArrange> pending = std::move(m_pendingArrange);
  m_pendingArrange.reset();
  if (!pending)
    return;

  const auto discardCmds = [&pending]() {
    delete pending->arrangeCmd;
    pending->arrangeCmd = nullptr;
    delete pending->sceneCmd;
    pending->sceneCmd = nullptr;
  };

  if (outcome.cancelled || (pending->cancel && pending->cancel->load()))
  {
    discardCmds();
    statusText_ = tr("Arrangement cancelled");
  }
  else if (!outcome.computed)
  {
    discardCmds();
    statusText_ = outcome.error.isEmpty() ? tr("Arrangement failed") : outcome.error;
  }
  else
  {
    const OWzx::ArrangeApplyResult applied = projectService_->applyArrangeJob(pending->job, outcome);
    using Status = OWzx::ArrangeApplyStatus;
    if (applied.status == Status::Stale)
    {
      discardCmds();
      statusText_ = tr("Model changed while arranging — arrangement discarded");
    }
    else if (applied.status == Status::Failed || applied.status == Status::Cancelled)
    {
      discardCmds();
      statusText_ = tr("Arrangement failed");
    }
    else
    {
      // Applied or Partial (partial = some items unplaced at the plate cap;
      // transforms sync either way, but only a full apply pushes the undo
      // macro — the legacy synchronous path's observable semantics).
      projectService_->syncTransformsFromModel();
      refreshMeshCacheAndFitHint();
      if (pending->fillBed && pending->fillWithObjects)
      {
        // fillBedWithCopies: the apply added NEW distinct objects; the VM's
        // object entry list must rebuild and the undo carrier is the
        // whole-scene snapshot command (undo deletes the added objects and
        // restores the layout; redo reproduces the filled state exactly).
        rebuildObjectEntriesFromService();
        if (applied.addedCount > 0 && pending->sceneCmd)
        {
          pending->sceneCmd->setAfterState();
          if (m_undoManager)
            m_undoManager->push(pending->sceneCmd);
          else
            delete pending->sceneCmd;
          pending->sceneCmd = nullptr;
          invalidateSliceResultsForPlate(pending->job->fillPlateIndex);
          statusText_ = tr("已填充 %1 个副本").arg(applied.addedCount);
        }
        else
        {
          delete pending->sceneCmd;
          pending->sceneCmd = nullptr;
          statusText_ = tr("No free space left on the plate for another copy");
        }
      }
      else if (pending->fillBed)
      {
        // Same lightweight undo as arrange: entries cover every instance
        // (fill copies added AND other existing instances the packing may
        // have moved), with count adjustment in ArrangeUndoCommand::apply.
        const QList<ArrangeUndoCommand::Entry> afterEntries = captureArrangeEntries(projectService_);
        bool changed = applied.addedCount > 0;
        if (!changed && pending->arrangeCmd)
        {
          const QList<ArrangeUndoCommand::Entry> &before = pending->arrangeCmd->beforeEntries();
          if (before.size() != afterEntries.size())
            changed = true;
          else
            for (size_t i = 0; i < before.size() && !changed; ++i)
              changed = before[i].stableId != afterEntries[int(i)].stableId
              || before[i].objectIndex != afterEntries[int(i)].objectIndex
                  || before[i].instanceIndex != afterEntries[int(i)].instanceIndex
                  || before[i].matrix != afterEntries[int(i)].matrix;
        }
        if (pending->arrangeCmd && changed)
        {
          const OWzx::ArrangeSnapshotInput afterInput = projectService_->captureArrangeSnapshotInput();
          pending->arrangeCmd->setAfter(afterEntries, afterInput.plates,
                                        afterInput.currentPlateIndex);
          if (m_undoManager)
            m_undoManager->push(pending->arrangeCmd);
          else
            delete pending->arrangeCmd;
          pending->arrangeCmd = nullptr;
        }
        else
        {
          discardCmds();
          statusText_ = tr("No free space left on the plate for another copy");
        }
        // Invalidate the plate the fill actually targeted (its template may
        // live on a non-current plate), not whichever plate is current now.
        if (changed)
          invalidateSliceResultsForPlate(pending->job->fillPlateIndex);
      }
      else
      {
        if (applied.status == Status::Applied && m_undoManager && pending->arrangeCmd)
        {
          const OWzx::ArrangeSnapshotInput afterInput = projectService_->captureArrangeSnapshotInput();
          pending->arrangeCmd->setAfter(captureArrangeEntries(projectService_),
                                        afterInput.plates, afterInput.currentPlateIndex);
          m_undoManager->push(pending->arrangeCmd);
          pending->arrangeCmd = nullptr;
        }
        else
        {
          delete pending->arrangeCmd;
          pending->arrangeCmd = nullptr;
        }
        if (pending->plateIndex >= 0)
          invalidateSliceResultsForPlate(pending->plateIndex);
        else
          invalidateAllSliceResults();
      }
    }
  }
  // Single publication point: busy=false (busyStateChanged + stateChanged)
  // fires only now that apply/undo/invalidation reached a stable state.
  setArranging(false);
}

void EditorViewModel::arrangeAllObjects()
{
  if (!projectService_ || m_pendingArrange)
    return;
  const float spacing = (m_arrangeDistance > 0.f) ? m_arrangeDistance : 6.0f;
  QString printableArea;
  if (configViewModel_)
  {
    const auto merged = configViewModel_->mergedConfigValues();
    printableArea = owzx::flatPointCoordsString(merged.value(QStringLiteral("printable_area")));
  }
  auto job = projectService_->prepareArrangeJob(spacing, m_arrangeRotation, m_arrangeAlignY,
                                                printableArea, arrangeWipeTowerContext(), -1);
  if (!job || !job->valid)
    return;
  // InfiniteBed jobs (no printable area) dispatch through the same
  // snapshot/compute/apply split — user-triggered runs never fall back to
  // a synchronous GUI-thread run.
  auto pending = std::make_unique<PendingArrange>();
  pending->job = std::move(job);
  pending->plateIndex = -1;
  if (m_undoManager)
  {
    for (int index = 0; index < projectService_->objectNames().size(); ++index)
      pending->before.append(PendingArrange::BeforeEntry{
          index, projectService_->objectPosition(index),
          projectService_->objectRotation(index), projectService_->objectScale(index)});
    pending->arrangeCmd = new ArrangeUndoCommand(
        captureArrangeEntries(projectService_), pending->job->snapshotInput.plates,
        pending->job->snapshotInput.currentPlateIndex, projectService_, this);
  }
  dispatchArrangeJob(std::move(pending));
}

bool EditorViewModel::arrangePlate(int plateIndex)
{
  if (!projectService_ || m_pendingArrange || plateIndex < 0 || plateIndex >= plateCount())
    return false;
  const float spacing = (m_arrangeDistance > 0.f) ? m_arrangeDistance : 6.0f;
  QString printableArea;
  if (configViewModel_)
    printableArea = owzx::flatPointCoordsString(
        configViewModel_->mergedConfigValues().value(QStringLiteral("printable_area")));
  auto job = projectService_->prepareArrangeJob(spacing, m_arrangeRotation, m_arrangeAlignY,
                                                printableArea, arrangeWipeTowerContext(), plateIndex);
  if (!job || !job->valid)
    return false;
  auto pending = std::make_unique<PendingArrange>();
  pending->job = std::move(job);
  pending->plateIndex = plateIndex;
  if (m_undoManager)
  {
    for (int index = 0; index < projectService_->objectNames().size(); ++index)
      pending->before.append(PendingArrange::BeforeEntry{
          index, projectService_->objectPosition(index),
          projectService_->objectRotation(index), projectService_->objectScale(index)});
    pending->arrangeCmd = new ArrangeUndoCommand(
        captureArrangeEntries(projectService_), pending->job->snapshotInput.plates,
        pending->job->snapshotInput.currentPlateIndex, projectService_, this);
  }
  return dispatchArrangeJob(std::move(pending));
}

bool EditorViewModel::canActivateGizmo(int gizmoMode) const
{
  if (!projectService_)
    return false;
  if (m_activeCanvasType == 2)
    return gizmoMode >= 0 && gizmoMode < 31 && (availableGizmoMask() & (1 << gizmoMode));

  const bool hasSingleObject = !hasSelectedVolume() && m_selectedSourceIndices.size() == 1;

  switch (gizmoMode)
  {
  case 0: // Move: upstream GLGizmoMove3D::on_is_activable allows any non-empty selection.
    return hasSingleObject
        || (m_activeCanvasType != 2 && !hasSelectedVolume() && !m_selectedSourceIndices.isEmpty());
  case 1: // Rotate
  case 2: // Scale
  case 5: // Cut
    return hasSingleObject;
  case 4: // Flatten
    return hasSingleObject && (m_selectedInstanceKeysSet.size() == 1
        || (m_selectedInstanceKeysSet.isEmpty()
            && objectInstanceCountForSource(selectedSourceObjectIndex()) == 1));
  case 9: // Simplify
    return hasSingleObject || hasSelectedVolume();
  case 3: // Measure
    return projectService_->modelCount() > 0;
  case 22: // Texture displacement uses the painter gate outside Assemble.
    return m_activeCanvasType != 2 && kViewportTrianglePickingAvailable && hasSingleObject;
  case 6: // Support paint
  case 7: // Seam paint
    return kViewportTrianglePickingAvailable && hasSingleObject;
  case 21: // BrimEars (AU-3): upstream GLGizmoBrimEars activates on a single
           // selected object (single full instance, painter-family gate).
    return hasSingleObject;
  case 23: // Variable layer height (object-level editor)
    return hasSingleObject;
  case 20: // FuzzySkin (P3): upstream painter-family activation gate — FFF +
           // single full instance (GLGizmoPainterBase.cpp:1098-1102
           // is_single_full_instance). The ported config channel needs no
           // facet picking, so the paint-stack constant is deliberately NOT
           // required here.
    return hasSingleObject;
  case 11: // Drill
    return kCgalMeshBooleanAvailable && hasSingleObject;
  case 12: // Emboss
  case 16: // Text
    return hasSingleObject || embossEditingExistingVolume();
  case 17: // SVG
    return hasSingleObject || hasSelectedVolume();
  case 13: // Mesh Boolean
    return kCgalMeshBooleanAvailable && !hasSelectedVolume() && m_selectedSourceIndices.size() == 2;
  // Phase 143 (VDB-03): Hollow gizmo is now reachable. Phase 142 linked OpenVDB
  // (refuting the v4.x "unavailable" premise); the EditorViewModel Q_PROPERTY
  // scaffolding (hollowEnabled/hollowOffset/hollowQuality/hollowClosingDistance/
  // hollowHoleRadius/hollowHoleHeight at EditorViewModel.h:326-340) already exists.
  // The full SLA print path (VDB-06: produce hollowed G-code) is deferred to a
  // future v5.1+ SLA sub-milestone — it requires wiring SLAPrint from scratch
  // (no SLAPrint integration exists in SliceService, no SLA presets bundled).
  // The Hollow bit flips on whenever exactly one object is selected so the gizmo
  // button + panel are reachable; SLA-only enforcement will follow when SLAPrint
  // lands.
  case 8: // Hollow
    return hasSingleObject;
  case 10: // MMU segmentation — core paint path complete (Phase 123); the
           // gizmo is reachable whenever a single object is selected, matching
           // the Support/Seam paint gizmos. The single-material honest notice
           // (mmuExtruderCount<=1) is handled in the QML panel.
    return hasSingleObject;
  case 15: // Face detector — panel + angle param exist; detectFlatFaces is a
           // stub but the gizmo should be reachable so the UI is visible.
    return hasSingleObject;
  case 18: // SLA supports
    return false;
  default:
    return false;
  }
}

QString EditorViewModel::gizmoStatusText(int gizmoMode) const
{
  if (!projectService_)
    return QStringLiteral("Backend unavailable");

  if (canActivateGizmo(gizmoMode))
    return QStringLiteral("Ready");

  switch (gizmoMode)
  {
  case 0:
  case 1:
  case 2:
  case 4:
  case 5:
  case 9:
  case 12:
  case 16:
  case 17:
    return QStringLiteral("Requires one selected object");
  case 6:
  case 7:
    return QStringLiteral("Requires one selected object");
  case 22: // Texture displacement
  case 20: // FuzzySkin (P3) — same painter-family selection gate.
  case 21: // BrimEars (AU-3) — same single-object gate.
  case 23: // Variable layer height
    return QStringLiteral("Requires one selected object");
  case 11:
    // Phase 137: CGAL MeshBoolean is now available; gate on selection instead.
    return QStringLiteral("Requires two selected objects");
  case 3:
    return QStringLiteral("Requires a loaded model");
  case 13:
    // Phase 137: CGAL MeshBoolean is now available; gate on selection instead.
    return QStringLiteral("Requires two selected objects");
  case 8:
    // Phase 143 (VDB-03): Hollow gizmo is now reachable (OpenVDB linked in
    // Phase 142). The full SLA slice path is a v5.1+ follow-up — see case 8
    // in availableGizmoMask above.
    return QString();
  case 18:
    return QStringLiteral("Blocked: requires SLA print path (v5.1+)");
  case 10:
  case 15:
    return QStringLiteral("Not yet backed by a real Qt workflow");
  default:
    return QStringLiteral("Unsupported tool");
  }
}

// ── P3: FuzzySkin gizmo backend — per-object fuzzy_skin config channel ──────
// Port of the upstream GLGizmoFuzzySkin config interactions
// (Gizmos/GLGizmoFuzzySkin.cpp:326-359). The reads mirror
// effective_fuzzy_skin_state (:328-330): an object override wins, otherwise
// the global print preset decides. The single write is the gizmo's
// "Enable painted fuzzy skin for this object" link (:350-354), which lands
// fuzzy_skin=None ("Painted only") on the object config. The facet-painting
// half of the upstream gizmo (:367-413) is not ported (dev plan §6 P3
// config-only scope); isFuzzySkinPainted therefore reports the REAL
// annotation and stays false until a 3MF with painted fuzzy skin loads.

bool EditorViewModel::fuzzySkinHasObjectOverride(int objectIndex) const
{
  if (!projectService_)
    return false;
  // Upstream obj_cfg.option("fuzzy_skin") != nullptr (:328): the scoped
  // read returns the fallback (invalid QVariant) when the object config
  // holds no override, and the value when it does.
  return projectService_->scopedOptionValue(objectIndex, -1,
                                            QStringLiteral("fuzzy_skin"),
                                            QVariant())
      .isValid();
}

int EditorViewModel::fuzzySkinObjectOverrideMode(int objectIndex) const
{
  if (!projectService_)
    return -1;
  return fuzzySkinStateFromVariant(projectService_->scopedOptionValue(
      objectIndex, -1, QStringLiteral("fuzzy_skin"), QVariant()));
}

int EditorViewModel::fuzzySkinEffectiveMode(int objectIndex) const
{
  if (!projectService_)
    return -1;
  if (fuzzySkinHasObjectOverride(objectIndex))
    return fuzzySkinObjectOverrideMode(objectIndex);
  // No override -> the global print preset's fuzzy_skin decides (upstream
  // glb_cfg = preset_bundle->prints.get_edited_preset().config, :327/:330).
  // mergedConfigValues() is that edited-preset value surface (ConfigViewModel
  // globalOptionValues_, ConfigViewModel.cpp:3088).
  if (configViewModel_)
  {
    const int resolved = fuzzySkinStateFromVariant(
        configViewModel_->mergedConfigValues().value(QStringLiteral("fuzzy_skin")));
    if (resolved >= 0)
      return resolved;
  }
  // Standalone consumers (no ConfigViewModel wired) or a merged surface
  // without the key: an un-edited upstream print preset carries the
  // print_config_def default — Disabled_fuzzy (PrintConfig.cpp:3917) — which
  // is exactly what glb_cfg resolves to before any user edit. Read the real
  // default instead of guessing.
  if (const auto *def = Slic3r::print_config_def.get("fuzzy_skin"))
    return def->default_value.get()->getInt();
  return -1;
}

bool EditorViewModel::isFuzzySkinPainted(int objectIndex) const
{
  if (!projectService_ || !projectService_->rawModel() || objectIndex < 0
      || size_t(objectIndex) >= projectService_->rawModel()->objects.size())
    return false;
  const Slic3r::ModelObject *mo =
      projectService_->rawModel()->objects[size_t(objectIndex)];
  if (!mo)
    return false;
  // Upstream ModelObject::is_fuzzy_skin_painted (Model.hpp:1032): the
  // painted state lives on the part volumes' fuzzy_skin_facets annotation.
  for (const Slic3r::ModelVolume *mv : mo->volumes)
    if (mv && mv->is_model_part() && !mv->fuzzy_skin_facets.empty())
      return true;
  return false;
}

bool EditorViewModel::enableFuzzySkinOnObject(int objectIndex)
{
  if (!projectService_)
    return false;
  if (objectIndex < 0 || objectIndex >= projectService_->objectNames().size())
  {
    statusText_ = tr("Select one object to enable painted fuzzy skin");
    emit stateChanged();
    return false;
  }
  // Upstream :350-354: new_conf = obj_cfg keeps every other override intact,
  // set_key_value swaps only fuzzy_skin. setScopedOptionValue at
  // volumeIndex -1 targets the object config (scopedConfigForWrite,
  // ProjectService.cpp:244-261) and rewrites only this key — same contract.
  // "Painted only" is print_config_def enum_labels[0] == FuzzySkinType::None
  // (PrintConfig.cpp:3911), so the label write reproduces the upstream
  // ConfigOptionEnum<FuzzySkinType>(FuzzySkinType::None) exactly.
  const bool ok = projectService_->setScopedOptionValue(
      objectIndex, -1, QStringLiteral("fuzzy_skin"),
      QStringLiteral("Painted only"));
  if (ok)
  {
    // Upstream update_model_object posts a background re-slice after a
    // config-affecting gizmo write (:384); the Qt object-settings writes
    // take the same invalidate pair (applyObjectSettings path).
    invalidateSliceResultsForCurrentPlate();
    statusText_ = tr("Painted fuzzy skin enabled for this object");
  }
  else
  {
    statusText_ = projectService_->lastError();
  }
  emit stateChanged();
  return ok;
}

void EditorViewModel::switchToPreview()
{
  // Phase 239 (ENGN-01/02), ported from upstream Plater::priv::
  // set_current_panel's do_reslice (Plater.cpp:6165-6234):
  //  - result VALID  -> reload the previous G-code instead of reslicing
  //    (upstream BackgroundSlicingProcess::process_fff finished() branch,
  //    BackgroundSlicingProcess.cpp:199-221) and land in preview when the
  //    parse finishes;
  //  - result STALE  -> auto-reslice the current plate and land in preview on
  //    sliceFinished (upstream q->reslice());
  //  - result MISSING or slicing impossible (empty plate / loading / already
  //    slicing) -> honest no-op with the readiness hint (upstream's
  //    !current_has_print_instances branch resets toolpaths and does not
  //    switch).
  const int plateIdx = projectService_ ? projectService_->currentPlateIndex() : -1;

  if (canPreview() && plateIdx >= 0)
  {
    if (sliceService_)
    {
      const QString previousPath = sliceService_->plateOutputPath(plateIdx);
      if (!previousPath.isEmpty() && QFileInfo::exists(previousPath))
      {
        // Upstream BackgroundSlicingProcess.cpp:229-252: if the plate's
        // pre-packed PreviewRenderPackage is already hot in the LRU cache,
        // switch directly without evicting the cache or re-parsing G-code.
        if (sliceService_->hasCachedPreviewPackage(previousPath))
        {
          sliceService_->activatePlateResult(plateIdx);
          m_previewReusedPreviousGcode = true;
          statusText_ = tr("已就绪，正在进入预览...");
          emit stateChanged();
          emit previewRequested();
          return;
        }
        if (sliceService_->loadGCodeFromPrevious(previousPath))
        {
          m_pendingPreviewAfterSlice = true;
          m_previewReusedPreviousGcode = true;
          statusText_ = tr("正在复用上一次切片结果进入预览...");
          emit stateChanged();
          return;
        }
      }
    }
    // Reuse could not start (e.g. already parsing): keep the manual flow.
    emit previewRequested();
    return;
  }

  if (plateIdx >= 0 && m_stalePlateKeys.contains(projectService_->platePrintIndex(plateIdx)) && canRequestSlice())
  {
    m_pendingPreviewAfterSlice = true;
    m_previewReusedPreviousGcode = false;
    statusText_ = tr("切片结果已过期，正在重新切片并切换到预览...");
    emit stateChanged();
    requestSlice();
    return;
  }

  statusText_ = previewActionHint();
  emit stateChanged();
}

// ── Bed shape (对齐上游 BedShapeDialog / bed_shape config) ──────────────────

float EditorViewModel::bedWidth() const { return m_bedWidth; }
void EditorViewModel::setBedWidth(float v)
{
  v = qBound(10.0f, v, 2000.0f);
  if (qFuzzyCompare(m_bedWidth, v)) return;
  m_bedWidth = v;
  QSettings s; s.setValue(QStringLiteral("bed/width"), v);
  invalidateAllSliceResults();
  emit bedShapeChanged();
  emit stateChanged();
}

float EditorViewModel::bedDepth() const { return m_bedDepth; }
void EditorViewModel::setBedDepth(float v)
{
  v = qBound(10.0f, v, 2000.0f);
  if (qFuzzyCompare(m_bedDepth, v)) return;
  m_bedDepth = v;
  QSettings s; s.setValue(QStringLiteral("bed/depth"), v);
  invalidateAllSliceResults();
  emit bedShapeChanged();
  emit stateChanged();
}

float EditorViewModel::bedMaxHeight() const { return m_bedMaxHeight; }
void EditorViewModel::setBedMaxHeight(float v)
{
  v = qBound(1.0f, v, 5000.0f);
  if (qFuzzyCompare(m_bedMaxHeight, v)) return;
  m_bedMaxHeight = v;
  QSettings s; s.setValue(QStringLiteral("bed/maxHeight"), v);
  invalidateAllSliceResults();
  emit bedShapeChanged();
  emit stateChanged();
}

float EditorViewModel::bedOriginX() const { return m_bedOriginX; }
void EditorViewModel::setBedOriginX(float v)
{
  if (qFuzzyCompare(m_bedOriginX, v)) return;
  m_bedOriginX = v;
  QSettings s; s.setValue(QStringLiteral("bed/originX"), v);
  invalidateAllSliceResults();
  emit bedShapeChanged();
  emit stateChanged();
}

float EditorViewModel::bedOriginY() const { return m_bedOriginY; }
void EditorViewModel::setBedOriginY(float v)
{
  if (qFuzzyCompare(m_bedOriginY, v)) return;
  m_bedOriginY = v;
  QSettings s; s.setValue(QStringLiteral("bed/originY"), v);
  invalidateAllSliceResults();
  emit bedShapeChanged();
  emit stateChanged();
}

int EditorViewModel::bedShapeType() const { return m_bedShapeType; }
void EditorViewModel::setBedShapeType(int v)
{
  v = qBound(0, v, 2);
  if (m_bedShapeType == v) return;
  m_bedShapeType = v;
  QSettings s; s.setValue(QStringLiteral("bed/shapeType"), v);
  invalidateAllSliceResults();
  emit bedShapeChanged();
  emit stateChanged();
}

float EditorViewModel::bedDiameter() const { return m_bedDiameter; }
void EditorViewModel::setBedDiameter(float v)
{
  v = qBound(1.0f, v, 2000.0f);
  if (qFuzzyCompare(m_bedDiameter, v)) return;
  m_bedDiameter = v;
  QSettings s; s.setValue(QStringLiteral("bed/diameter"), v);
  invalidateAllSliceResults();
  emit bedShapeChanged();
  emit stateChanged();
}

// ── U02 (BEDSHAPE-COMMIT): BedShapeDialog OK path ───────────────────────────

void EditorViewModel::commitBedShape(double widthMm, double depthMm,
                                     double originXMm, double originYMm,
                                     double diameterMm, int shapeType,
                                     double maxHeightMm)
{
  // Upstream Tab.cpp:7856-7862 (BedShapeDialog OK): load_key_value(
  // "printable_area", shape) + update_changed_ui() + on_presets_changed().
  // Fork routing: the bed_* setters are the bed_shape analog (viewport bed +
  // QSettings persistence — the round-trip ViewModelSmokeTests::
  // appSettingsAndEditorBedShapePersistDeterministically locks); each setter
  // refreshes via bedShapeChanged + stateChanged and invalidates slice
  // results, which is the fork's update_changed_ui equivalent.
  setBedWidth(float(widthMm));
  setBedDepth(float(depthMm));
  setBedOriginX(float(originXMm));
  setBedOriginY(float(originYMm));
  setBedShapeType(shapeType);
  setBedDiameter(float(diameterMm));
  setBedMaxHeight(float(maxHeightMm));
  // printable_area write-back analog: the rectangle footprint lands in the
  // plate-list geometry (ProjectService::setBedSize, driven by the
  // bedShapeChanged hook -> syncProjectBedSize), which ProjectService embeds
  // as printable_area on project save and arrange reads as its bed bbox.
  // Circle/custom shapes keep the previous plate footprint.
  syncProjectBedSize();
  emit stateChanged();
}

QVariantList EditorViewModel::bedShapeProjectionFromStl(const QString &stlPath) const
{
  // U02 (BEDSHAPE-STL): geometry half of upstream BedShapePanel::load_stl
  // (BedShapeDialog.cpp:549-593) — read the STL, project every vertex onto
  // the XY plane, return one outline polygon in millimeters. Upstream unions
  // the projected facets via ClipperUtils and takes the single expolygon's
  // contour, rejecting files with several disjoint areas; this port takes
  // the 2D convex hull of the projected vertices (always one CCW contour —
  // the disjoint-area error branch is not reproduced, registered delta).
  QVariantList out;
  if (stlPath.isEmpty() || !QFileInfo::exists(stlPath))
    return out;
  Slic3r::TriangleMesh mesh;
  if (!mesh.ReadSTLFile(stlPath.toStdString().c_str()))
    return out;
  const auto &its = mesh.its;
  if (its.vertices.size() < 3)
    return out;

  std::vector<std::pair<double, double>> pts;
  pts.reserve(its.vertices.size());
  for (const auto &v : its.vertices)
    pts.emplace_back(double(v.x()), double(v.y()));
  std::sort(pts.begin(), pts.end());
  pts.erase(std::unique(pts.begin(), pts.end()), pts.end());
  if (pts.size() < 3)
    return out;

  const auto cross = [](const std::pair<double, double> &o,
                        const std::pair<double, double> &a,
                        const std::pair<double, double> &b) {
    return (a.first - o.first) * (b.second - o.second)
         - (a.second - o.second) * (b.first - o.first);
  };
  // Andrew monotone chain, counterclockwise (upstream
  // polygon.make_counter_clockwise, BedShapeDialog.cpp:585).
  std::vector<std::pair<double, double>> hull(2 * pts.size());
  size_t k = 0;
  for (size_t i = 0; i < pts.size(); ++i)
  {
    while (k >= 2 && cross(hull[k - 2], hull[k - 1], pts[i]) <= 0) --k;
    hull[k++] = pts[i];
  }
  for (size_t i = pts.size() - 1, t = k + 1; i > 0; --i)
  {
    while (k >= t && cross(hull[k - 2], hull[k - 1], pts[i - 1]) <= 0) --k;
    hull[k++] = pts[i - 1];
  }
  hull.resize(k - 1); // last point repeats the first

  out.reserve(int(hull.size() * 2));
  for (const auto &p : hull)
  {
    out.append(p.first);
    out.append(p.second);
  }
  return out;
}

bool EditorViewModel::fileExists(const QString &path) const
{
  // U02 (BEDSHAPE-DLG): existence probe for the Texture/Model groups'
  // missing-file red state (upstream #E14747 branch, BedShapeDialog.cpp:
  // 334-341/:427-434). Accepts a local path or a file URL.
  if (path.isEmpty())
    return false;
  const QString local = OWzx::urlToLocalPath(path);
  return QFileInfo::exists(local);
}

bool EditorViewModel::bedAssetExists(const QString &kind, const QString &path) const
{
  // U02b: direct probe first, then the vendor-asset fallback by file name —
  // the same resolution the bed render chain applies (bed-shape sync:
  // bed_custom_texture falls back to bedTextureFile() when the raw value
  // does not exist), so a seeded profile name is not "missing".
  if (fileExists(path))
    return true;
  if (configViewModel_ == nullptr)
    return false;
  const QString resolved = (kind == QStringLiteral("model"))
      ? configViewModel_->bedModelFile()
      : configViewModel_->bedTextureFile();
  if (resolved.isEmpty())
    return false;
  const QString local = OWzx::urlToLocalPath(path);
  return QFileInfo(resolved).fileName() == QFileInfo(local).fileName();
}

// ── Phase 100 (WTREAD-01): wipe-tower geometry readback from SliceService ──
//
// onWipeTowerGeometryReady applies the has_wipe_tower() gate (WTREAD-02): when
// geometry.valid is false (single-material / enable_prime_tower off), the
// renderer must show no wipe-tower — m_showWipeTower is forced to false and
// the dim members are left untouched so no placeholder 10/10/50/100/25 box is
// pushed as "real" geometry. When geometry.valid is true, the real dims from
// Print::wipe_tower_data() (captured by value in the SliceService worker,
// Frozen Decision 1) overwrite the placeholder defaults.
void EditorViewModel::onWipeTowerGeometryReady(const WipeTowerGeometry &geometry)
{
  if (geometry.valid) {
    m_wipeTowerWidth = geometry.width;
    m_wipeTowerDepth = geometry.depth;
    m_wipeTowerHeight = geometry.height;
    m_wipeTowerX = geometry.x;
    m_wipeTowerZ = geometry.z;
    m_showWipeTower = true;
    // Phase 109 (WTMESH-01/02): mirror the Option B real-mesh readback. The
    // worker populates hasRealMesh + meshVertices ONLY when the engine
    // produced wipe_tower_mesh_data (multi-material post-slice); otherwise
    // hasRealMesh stays false and the renderer takes the Option A fallback.
    // The mesh vertices are flattened XYZ triples (libslic3r world frame);
    // the getter converts to QVariantList for the QML binding.
    m_wipeTowerHasRealMesh = geometry.hasRealMesh;
    m_wipeTowerMeshVertices = geometry.meshVertices;
  } else {
    // WTREAD-02 gate: do NOT overwrite width/depth/height/x/z with placeholder
    // values. They are irrelevant while show=false; leaving them at their
    // prior values guarantees no placeholder box leaks as "real" geometry.
    m_showWipeTower = false;
    // Phase 109 (WTMESH-02): force Option A on the invalid path so a stale
    // real-mesh from a prior multi-material slice cannot leak through a
    // single-material re-slice. The renderer's hasRealMesh gate is only
    // meaningful while showWipeTower is true, but clearing it here keeps the
    // invariant tight: invalid readback => pure Option A state.
    m_wipeTowerHasRealMesh = false;
    m_wipeTowerMeshVertices.clear();
  }
  emit wipeTowerGeometryChanged();
}

bool EditorViewModel::showWipeTower() const { return m_showWipeTower; }
float EditorViewModel::wipeTowerWidth() const { return m_wipeTowerWidth; }
float EditorViewModel::wipeTowerDepth() const { return m_wipeTowerDepth; }
float EditorViewModel::wipeTowerHeight() const { return m_wipeTowerHeight; }
float EditorViewModel::wipeTowerX() const { return m_wipeTowerX; }
float EditorViewModel::wipeTowerZ() const { return m_wipeTowerZ; }
bool EditorViewModel::wipeTowerHasRealMesh() const { return m_wipeTowerHasRealMesh; }
QVariantList EditorViewModel::wipeTowerMeshVertices() const
{
  QVariantList out;
  out.reserve(int(m_wipeTowerMeshVertices.size()));
  for (float v : m_wipeTowerMeshVertices)
    out.append(v);
  return out;
}

// ── Phase 108 (FMAP-01): filament-map auto-recommendation readback ──
//
// onFilamentMapReady applies the valid gate (mirrors the WTREAD-02 gate on
// onWipeTowerGeometryReady): when result.valid is false (user picked Manual,
// so the engine computed no auto-map at Print.cpp:2484-2491 -- the
// mode < fmmManual branch did not fire), m_hasAutoFilamentMap is forced to
// false and the maps/mode members are left untouched so no stale map leaks to
// the Phase 110 UI. When result.valid is true, the real auto recommendation
// from Print::get_filament_maps() (captured by value in the SliceService
// worker, Frozen Decision 1) overwrites the defaults.
void EditorViewModel::onFilamentMapReady(const FilamentMapResult &result)
{
  if (result.valid) {
    m_autoFilamentMapMode = static_cast<int>(result.mode);
    QVariantList maps;
    maps.reserve(static_cast<int>(result.maps.size()));
    for (const int id : result.maps)
      maps.append(id);
    m_autoFilamentMaps = std::move(maps);
    m_hasAutoFilamentMap = true;
  } else {
    // FMAP-01 gate: do NOT overwrite maps/mode with placeholder values. They
    // are irrelevant while hasAuto=false; leaving them at their prior values
    // guarantees no stale map leaks as a "fresh" recommendation.
    m_hasAutoFilamentMap = false;
  }
  emit filamentMapChanged();
}

bool EditorViewModel::hasAutoFilamentMap() const { return m_hasAutoFilamentMap; }
int EditorViewModel::autoFilamentMapMode() const { return m_autoFilamentMapMode; }
QVariantList EditorViewModel::autoFilamentMaps() const { return m_autoFilamentMaps; }

QObject *EditorViewModel::stepMeshPrompt() const
{
  return projectService_ ? projectService_->stepMeshPrompt() : nullptr;
}

QObject *EditorViewModel::multipartPrompt() const
{
  return projectService_ ? static_cast<QObject *>(projectService_->multipartPrompt()) : nullptr;
}
