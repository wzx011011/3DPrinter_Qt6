// X3 (ObjectList::boolean combine): the CSGMesh headers pull oneTBB, whose
// profiling.h uses `emit` as an identifier - Qt's empty `emit` macro (defined
// by ProjectService.h -> QObject and every Qt header after it) breaks it
// (C2059 inside tbb/profiling.h). This file cannot use the CameraStream.cpp-
// style `#undef emit` (it writes `emit projectChanged()` throughout), so the
// TBB-touching headers are included BEFORE any Qt-bearing header instead.
#include <libslic3r/Point.hpp>                          // Transform3f/Eigen aliases
#include <libslic3r/CSGMesh/ModelToCSGMesh.hpp>        // X3: model_to_csgmesh
#include <libslic3r/CSGMesh/PerformCSGMeshBooleans.hpp> // X3: mcut CSG union

#include "core/services/project/MeshBounds.h"
#include "core/services/ProjectService.h"
#include "core/services/project/ArrangeJob.h"
#include <libslic3r/ClipperUtils.hpp>        // AU-3: union_ex/diff_ex for first-layer slice
#include <libslic3r/MultiPoint.hpp>          // AU-3: _douglas_peucker decimation
#include <libslic3r/TriangleMeshSlicer.hpp>  // AU-3: slice_mesh_ex first-layer contours
#include "core/services/project/ProjectServiceInternal.h"
#include "core/rendering/SceneRenderStore.h"
#include "core/services/StepMeshPrompt.h"

#include "core/util/PrintableArea.h"  // owzx::flatPointCoords (MP8 bed geometry parse)

#include "core/services/PresetService.h"  // G-13: project-embedded presets

#include <QFileInfo>
#include <QFile>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QElapsedTimer>
#include <QDebug>
#include <QVariant>
#include <QSet>
#include <QRegularExpression>
#include <QTextStream>
#include <QTemporaryDir>
#include <QUrl>
#include <QTemporaryFile>
#include <QDataStream>
#include <QImage>
#include <QPainter>
#include <QBuffer>
#include <QThread>
#include <algorithm>
#include <map>
#include <QMetaObject>
#include <QPointer>
#include <QCoreApplication>
#include <QDateTime>
#include <QtConcurrent/QtConcurrentRun>
#include <limits>
#include <cstdint>
#include <set>
#include <unordered_set>
#include <QtMath>
#include <cmath>

#include <libslic3r/Model.hpp>
#include <libslic3r/Preset.hpp>  // G-13: project-embedded presets
#include <libslic3r/Utils.hpp>
#include <libslic3r/TriangleMesh.hpp>
#include <libslic3r/TriangleMeshDeal.hpp>
#include <libslic3r/TriangleSelector.hpp>
#include <libslic3r/QuadricEdgeCollapse.hpp>
#include <libslic3r/Format/3mf.hpp>
#include <libslic3r/Format/bbs_3mf.hpp>
#include <libslic3r/Format/DRC.hpp>
#include <libslic3r/Format/STL.hpp>
#include <libslic3r/PrintConfig.hpp>
#include <libslic3r/Emboss.hpp>
#include <libslic3r/TextConfiguration.hpp>
#include <libslic3r/Orient.hpp>
#include <libslic3r/ModelArrange.hpp>
#include <libslic3r/Arrange.hpp>
#include <libslic3r/ClipperUtils.hpp>
#include <libslic3r/GCode/WipeTower.hpp>
#include <libslic3r/TriangleMeshSlicer.hpp>
#include <libslic3r/MeshBoolean.hpp>
#include <libslic3r/Geometry.hpp>
#include <libslic3r/CutUtils.hpp>
#include <libslic3r/Semver.hpp>
#include <libslic3r/SLA/Hollowing.hpp>   // Phase HOLLOW: sla::DrainHole for hollow gizmo
#include <libslic3r/miniz_extension.hpp>  // Phase 97: open_zip_reader/close_zip_reader for thumbnail extraction
#include <cstring> // memcpy

// Phase 97 (THUMBRT-01): forward declaration -- the definition (with full
// root-cause writeup) is below near qimageToThumbnailData. The model-load
// read blocks (loadFile/loadProject) call it before the definition site.

using namespace OWzx::ProjectInternal;

QStringList ProjectService::objectNames() const
{
  return objectNames_;
}

QStringList ProjectService::plateNames() const
{
  QStringList names;
  if (!m_plateList)
    return names;
  for (int i = 0; i < m_plateList->plateCount(); ++i) {
    const OWzx::PartPlate *p = m_plateList->plate(i);
    names << QString::fromStdString(p ? p->name() : std::string());
  }
  return names;
}

QString ProjectService::objectModuleName(int index) const
{
  if (index < 0 || index >= objectModuleNames_.size())
    return {};
  return objectModuleNames_[index];
}

bool ProjectService::setCurrentPlateIndex(int index)
{
  if (!m_plateList || index < 0 || index >= m_plateList->plateCount())
    return false;
  if (m_plateList->currentPlateIndex() == index)
    return true;
  m_plateList->setCurrentPlateIndex(index);
  emit plateSelectionChanged();
  return true;
}

// MP6 (dev plan 多盘 2026-10-20): upstream moves every plate's instances
// with the plate whenever the grid reflows (update_all_plates_pos_and_size
// with_instance_move=true, PartPlate.cpp:5141-5161; the Orca reflow
// reload_all_objects note at :4684-4686). The Qt6 membership sets already
// travel with the plates (erase+reindex), but the OBJECTS' world positions
// are the visual and decode truth -- without this shift a deleted middle
// plate leaves its successors' models floating at stale grid slots, and any
// later position-decoded rebuild (arrange / membership pass) would re-home
// them onto the wrong plates. Positions are (x, height, z=slic3r Y) -- the
// same convention the delete-plate dock teleport uses.
void ProjectService::shiftObjectsForPlateReflow(
    int oldCount, const QList<int> &oldToNewPlateIndex)
{
  if (!m_plateList || oldToNewPlateIndex.size() != oldCount)
    return;
  const int newCount = m_plateList->plateCount();
  const double w = m_plateList->plateWidth();
  const double d = m_plateList->plateDepth();
  if (w <= 0.0 || d <= 0.0)
    return;
  for (int oldIdx = 0; oldIdx < oldCount; ++oldIdx) {
    const int newIdx = oldToNewPlateIndex.value(oldIdx, -1);
    if (newIdx < 0 || newIdx >= newCount || newIdx == oldIdx)
      continue;
    double oldX = 0.0, oldY = 0.0, newX = 0.0, newY = 0.0;
    OWzx::PartPlateGridLayout::gridOffset(oldIdx, oldCount, w, d, &oldX, &oldY);
    OWzx::PartPlateGridLayout::gridOffset(newIdx, newCount, w, d, &newX, &newY);
    const float dx = float(newX - oldX);
    const float dy = float(newY - oldY);
    if (std::abs(dx) < 1e-6f && std::abs(dy) < 1e-6f)
      continue;
    // Read AFTER the list update -- the membership sets already sit at the
    // new indexes, so this plate's members are the survivors to move.
    // gridOffset Y is the slic3r-space row stride while objectPosition()
    // reports GL coords (slic3r.y = -GL.z, setObjectPosition), so the row
    // delta NEGATES on the way into the GL z slot.
    const QList<int> objects = m_plateList->objectIndicesOnPlate(newIdx);
    for (int objIdx : objects) {
      const QVector3D pos = objectPosition(objIdx);
      setObjectPosition(objIdx, pos.x() + dx, pos.y(), pos.z() - dy);
    }
  }
}

bool ProjectService::addPlate()
{
  if (loading_ || !m_plateList)
    return false;

  const int oldCount = m_plateList->plateCount();
  OWzx::PartPlate *p = m_plateList->createPlate();
  if (!p)
    return false;  // kMaxPlateCount reached
  // MP6: appending a plate can flip the sudoku column count (e.g. 4 -> 5
  // plates re-wraps the grid); every surviving plate keeps its index but
  // its slot may move -- shift the member objects with it.
  QList<int> identity;
  identity.reserve(oldCount);
  for (int k = 0; k < oldCount; ++k)
    identity.append(k);
  shiftObjectsForPlateReflow(oldCount, identity);
  // GAP-7 (upstream PartPlate.cpp:3581): new plates are UNNAMED -- upstream
  // leaves m_name empty and the UI falls back to a positional label. The Qt6
  // consumers already do that (PreparePage plate card shows "Plate N +
  // Untitled"; the JSON save falls back for display; the 3MF writes an empty
  // plate_name like upstream store_to_3mf_structure).
  // The rename action (renamePlate / the plate-name dialog) still names it.

  emit projectChanged();
  emit plateDataLoaded(m_plateList->plateCount());
  return true;
}

bool ProjectService::deletePlate(int plateIndex)
{
  if (loading_ || !m_plateList)
    return false;

  const int prevCurrent = m_plateList->currentPlateIndex();
  // PLATE-PRINT-LIFECYCLE (batch 2): capture the stable print identity BEFORE
  // removal so identity-keyed stores (SliceService persistent Print slot and
  // per-plate result) can release their entries; identities are never reused.
  const int removedPrintIndex = platePrintIndex(plateIndex);
  // PLATE-DELETE-DOCK (GAP-2): capture the dying plate's memberships so the
  // orphaned objects can be moved to the upstream unprintable dock slot
  // (PartPlate.cpp:3761 teleport + :3810 move_instances_to) after the plate
  // leaves the list.
  std::set<std::pair<int, int>> orphanedInstances;
  if (const OWzx::PartPlate *dying = m_plateList->plate(plateIndex))
    orphanedInstances = dying->objToInstanceSet();
  if (!m_plateList->deletePlate(plateIndex))
    return false;  // refuses last plate / invalid index

  // MP6: plates after the deleted one slide down an index (and the column
  // count may re-wrap) -- shift their member objects to the new slots so
  // world positions keep matching the plates they belong to.
  {
    const int oldCount = m_plateList->plateCount() + 1;
    QList<int> remap;
    remap.reserve(oldCount);
    for (int k = 0; k < oldCount; ++k)
      remap.append(k < plateIndex ? k : (k == plateIndex ? -1 : k - 1));
    shiftObjectsForPlateReflow(oldCount, remap);
  }

  // Physically move each fully-orphaned object to the dock slot one grid
  // position past the last plate (upstream compute_origin_for_unprintable,
  // PartPlate.cpp:3196-3202) so later rebuildPlateMembership /
  // rebuildPlatesAfterArrangement passes cannot silently reabsorb it.
  // Per-instance orphans whose object still has another plate membership are
  // left untouched (Qt6 moves whole objects).
  if (!orphanedInstances.empty())
  {
    const Slic3r::Vec3d dock =
        m_plateList->computeOrigin(m_plateList->plateCount(),
                                   m_plateList->plateCols());
    std::set<int> dockedObjects;
    for (const auto &key : orphanedInstances)
    {
      const int objIdx = key.first;
      if (dockedObjects.count(objIdx) > 0)
        continue;
      dockedObjects.insert(objIdx);
      if (plateIndexForObject(objIdx) >= 0)
        continue;  // another instance of the object still lives on a plate
      // GL(X,Z,Y) -> slic3r(X,Y,Z): GL.y carries the slic3r z (keep 0).
      setObjectPosition(objIdx, float(dock.x()), 0.0f, float(dock.y()));
    }
  }

  if (removedPrintIndex >= 0)
    emit plateRemoved(removedPrintIndex);
  emit projectChanged();
  emit plateDataLoaded(m_plateList->plateCount());
  if (m_plateList->currentPlateIndex() != prevCurrent)
    emit plateSelectionChanged();
  return true;
}

bool ProjectService::renamePlate(int plateIndex, const QString &newName)
{
  if (loading_ || !m_plateList)
    return false;
  if (!m_plateList->renamePlate(plateIndex, newName.toStdString()))
    return false;
  emit projectChanged();
  return true;
}

bool ProjectService::removeAllOnPlate(int plateIndex)
{
  if (loading_ || !m_plateList)
    return false;
  if (plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return false;

  const QList<int> objs = m_plateList->objectIndicesOnPlate(plateIndex);
  if (objs.isEmpty())
    return true;

  // Delete objects in reverse order to keep indices stable
  QList<int> sorted = objs;
  std::sort(sorted.begin(), sorted.end(), std::greater<int>());
  for (int objIdx : sorted)
    deleteObject(objIdx);

  return true;
}

bool ProjectService::isPlateLocked(int plateIndex) const
{
  if (!m_plateList)
    return false;
  const OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  return p ? p->isLocked() : false;
}

bool ProjectService::setPlateLocked(int plateIndex, bool locked)
{
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return false;
  m_plateList->setPlateLocked(plateIndex, locked);
  emit projectChanged();
  return true;
}

// ── v3.0 Phase 17: plate lifecycle completion (PLATE-03/04/05) ──────────

bool ProjectService::isPlatePrintable(int plateIndex) const
{
  if (!m_plateList) return false;
  const OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  return p ? p->isPrintable() : false;
}

bool ProjectService::setPlatePrintable(int plateIndex, bool printable)
{
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return false;
  m_plateList->setPlatePrintable(plateIndex, printable);
  emit projectChanged();
  return true;
}

// ── Plate print-volume geometry (PLATE-PRINT-LIFECYCLE batch 1) ────────────

void ProjectService::attachPlateInstanceBounds()
{
  if (!m_plateList)
    return;
  // Upstream PartPlateList derives instance world bounds from m_model inside
  // notify_instance_update (PartPlate.cpp:4198-4250,
  // ModelObject::instance_bounding_box). Qt6 injects the same source so
  // PartPlateList stays free of the Model type; this service owns model_,
  // and resetForProject preserves the provider when the model changes.
  m_plateList->setInstanceBoundsFn(
      [this](int objectIndex, int instanceIndex) -> Slic3r::BoundingBoxf3 {
        if (!model_ || objectIndex < 0 ||
            size_t(objectIndex) >= model_->objects.size())
          return Slic3r::BoundingBoxf3();
        const Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
        if (!obj || instanceIndex < 0 ||
            instanceIndex >= int(obj->instances.size()))
          return Slic3r::BoundingBoxf3();
        return OWzx::instanceWorldBounds(*obj, size_t(instanceIndex));
      });
}

int ProjectService::plateIndexAtPoint(double x, double y) const
{
  if (!m_plateList)
    return -1;
  // Bed-plane point (z=0): the plate bounding box is built from shape points
  // at z=0 (upstream calc_bounding_boxes, PartPlate.cpp:349-356), so the
  // upstream point test only holds on the bed plane.
  const OWzx::PartPlateList::InstanceHit hit =
      m_plateList->findInstanceAt(Slic3r::Vec3d(x, y, 0.0));
  return hit.plateIndex;
}

int ProjectService::platePrintIndex(int plateIndex) const
{
  const OWzx::PartPlate *p = m_plateList ? m_plateList->plate(plateIndex) : nullptr;
  return p ? p->printIndex() : -1;
}

int ProjectService::plateIndexForPrintIndex(int printIndex) const
{
  if (!m_plateList || printIndex < 0)
    return -1;
  for (int plateIndex = 0; plateIndex < m_plateList->plateCount(); ++plateIndex) {
    const OWzx::PartPlate *p = m_plateList->plate(plateIndex);
    if (p && p->printIndex() == printIndex)
      return plateIndex;
  }
  return -1;
}

bool ProjectService::isPlateReadyForSlice(int plateIndex) const
{
  if (!m_plateList) return false;
  const OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  if (!p || !p->canSlice())
    return false;
  // Pin model_fits is per-plate (GLCanvas3D.cpp:3790/3797): all entries share this.
  return extruderLimitedObjectNamesForPlate(plateIndex).isEmpty();
}

bool ProjectService::currentPlateCanSlice() const
{
  return isPlateReadyForSlice(currentPlateIndex());
}

// B3 all-plates aggregate readiness bridges (PartPlate.cpp:4989-5044).
bool ProjectService::isAllSliceResultsValid() const
{
  return m_plateList && m_plateList->isAllSliceResultsValid();
}

bool ProjectService::isAllSliceResultsReadyForPrint() const
{
  return m_plateList && m_plateList->isAllSliceResultsReadyForPrint();
}

bool ProjectService::isAllSliceResultReadyForExport() const
{
  return m_plateList && m_plateList->isAllSliceResultReadyForExport();
}

void ProjectService::setPlateSliceResultValid(int plateIndex, bool valid)
{
  if (!m_plateList) return;
  OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  if (p) p->setSliceResultValid(valid);
}

void ProjectService::setPlateToolpathOutside(int plateIndex, bool outside)
{
  if (!m_plateList) return;
  OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  if (p) p->setToolpathOutside(outside);
}

void ProjectService::setAllSliceResultsValid(bool valid)
{
  if (!m_plateList) return;
  for (int i = 0; i < m_plateList->plateCount(); ++i) {
    OWzx::PartPlate *p = m_plateList->plate(i);
    if (p) p->setSliceResultValid(valid);
  }
}

// v3.2 Phase 31 (FMAP-03, Manual mode) + v4.5 Phase 107 (FMAP-02): per-plate
// filament->extruder mapping. `mode` is the widened 4-value FilamentMapMode
// (cast to int for the Q_INVOKABLE boundary; QML/Phase 110 popup will pass the
// enum-named constants). The int overload on PartPlate::setFilamentMapMode
// accepts the raw value here.
bool ProjectService::setPlateFilamentMap(int plateIndex, int mode, const QList<int>& maps)
{
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return false;
  OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  if (!p) return false;
  std::vector<int> vmaps(maps.begin(), maps.end());
  p->setFilamentMapMode(mode);
  p->setFilamentMaps(vmaps);
  // Mirror upstream PartPlate::set_filament_map_mode/maps (PartPlate.cpp:5790-5816)
  // into the plate's DynamicPrintConfig so slicing and persistence see the same truth.
  if (p->filamentMapMode() == OWzx::FilamentMapMode::fmmDefault)
    p->config().erase("filament_map_mode");
  else
    p->config().set_key_value(
        "filament_map_mode",
        new Slic3r::ConfigOptionEnum<Slic3r::FilamentMapMode>(
            static_cast<Slic3r::FilamentMapMode>(int(p->filamentMapMode()))));
  if (vmaps.empty())
    p->config().erase("filament_map");
  else
    p->config().set_key_value("filament_map", new Slic3r::ConfigOptionInts(vmaps));
  emit projectChanged();
  return true;
}

// Phase 110 (FMAP-03): mode-only write path. Reuses the existing plate-write
// plumbing by reading the current maps and delegating to setPlateFilamentMap.
// The clamp at PartPlate::setFilamentMapMode(int) (R-02 / FP-04) guards the
// int boundary, so out-of-range modes resolve to fmmDefault before the write.
bool ProjectService::setPlateFilamentMapMode(int plateIndex, int mode)
{
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return false;
  const OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  if (!p) return false;
  // Preserve the existing per-extruder map; only the mode changes.
  QList<int> currentMaps;
  const std::vector<int> &v = p->filamentMaps();
  for (int m : v) currentMaps.append(m);
  return setPlateFilamentMap(plateIndex, mode, currentMaps);
}

int ProjectService::plateFilamentMapMode(int plateIndex) const
{
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return int(OWzx::FilamentMapMode::fmmAutoForFlush);  // default Auto
  const OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  return p ? int(p->filamentMapMode())
           : int(OWzx::FilamentMapMode::fmmAutoForFlush);
}

QList<int> ProjectService::plateFilamentMaps(int plateIndex) const
{
  QList<int> result;
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return result;
  const OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  if (!p) return result;
  const std::vector<int> &v = p->filamentMaps();
  for (int m : v) result.append(m);
  return result;
}

// Multi-nozzle batch A: per-filament nozzle/volume map plumbing. The storage
// is the plate's DynamicPrintConfig (PartPlate stores both maps there, upstream
// PartPlate.cpp:5861-5896), so the setters delegate to PartPlate and only add
// the service boundary: plate-index validation + projectChanged emission for
// dirty tracking. An empty list clears the key (upstream clear_filament_*).
// ── IDEX/IQEX parallel print mode (multi-nozzle batch B) ───────────────────
// Upstream PartPlate::set_imex_mode (PartPlate.cpp:487-497): the per-plate
// mode writes into the plate's DynamicPrintConfig ("primary"/empty erases the
// key so the process preset's value survives the merge) and invalidates the
// plate's slice result (update_slice_result_valid_state(false)) — the active
// mode changes the zone layout, placement checks and the emitted G-code.
bool ProjectService::setPlateImexMode(int plateIndex, const QString &mode)
{
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return false;
  OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  if (!p) return false;
  const std::string trimmed = mode.trimmed().toStdString();
  p->setImexMode(trimmed);
  p->setSliceResultValid(false);
  emit projectChanged();
  return true;
}

QString ProjectService::plateImexMode(int plateIndex) const
{
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return QStringLiteral("primary");
  const OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  return p ? QString::fromStdString(p->imexMode()) : QStringLiteral("primary");
}

bool ProjectService::setPlateImexHeadFilamentMap(int plateIndex, const QString &map)
{
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return false;
  OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  if (!p) return false;
  p->setImexHeadFilamentMap(map.trimmed().toStdString());
  p->setSliceResultValid(false);
  emit projectChanged();
  return true;
}

QString ProjectService::plateImexHeadFilamentMap(int plateIndex) const
{
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return {};
  const OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  return p ? QString::fromStdString(p->imexHeadFilamentMap()) : QString();
}

bool ProjectService::setPlateFilamentNozzleMap(int plateIndex, const QList<int>& maps)
{
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return false;
  OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  if (!p) return false;
  p->setFilamentNozzleMap(std::vector<int>(maps.begin(), maps.end()));
  emit projectChanged();
  return true;
}

bool ProjectService::setPlateFilamentVolumeMap(int plateIndex, const QList<int>& maps)
{
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return false;
  OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  if (!p) return false;
  p->setFilamentVolumeMap(std::vector<int>(maps.begin(), maps.end()));
  emit projectChanged();
  return true;
}

QList<int> ProjectService::plateFilamentNozzleMap(int plateIndex) const
{
  QList<int> result;
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return result;
  const OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  if (!p) return result;
  for (int m : p->filamentNozzleMap()) result.append(m);
  return result;
}

QList<int> ProjectService::plateFilamentVolumeMap(int plateIndex) const
{
  QList<int> result;
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return result;
  const OWzx::PartPlate *p = m_plateList->plate(plateIndex);
  if (!p) return result;
  for (int m : p->filamentVolumeMap()) result.append(m);
  return result;
}

QStringList ProjectService::plateFilamentColours() const
{
  // Phase 222 (FIL-COLOUR): prefer the active filament colours synced from
  // PresetService (setActiveFilamentColours). These come from the loaded
  // filament presets' default_filament_colour, which is where the user's
  // actual filament colours live (the plate-local config rarely carries
  // filament_colour). Falls back to the plate config, then a single default.
  if (!m_activeFilamentColours.isEmpty())
    return m_activeFilamentColours;
  const Slic3r::DynamicPrintConfig *cfg = plateDynamicConfig(currentPlateIndex());
  if (cfg) {
    const auto *opt = cfg->option<Slic3r::ConfigOptionStrings>("filament_colour");
    if (opt) {
      QStringList colours;
      colours.reserve(int(opt->values.size()));
      for (const std::string &c : opt->values)
        colours.append(QString::fromStdString(c));
      if (!colours.isEmpty())
        return colours;
    }
  }
  return QStringList{QStringLiteral("#F2754E")};
}

int ProjectService::filamentCount() const
{
  // Phase 222: prefer the active filament colour list length.
  if (!m_activeFilamentColours.isEmpty())
    return m_activeFilamentColours.size();
  const Slic3r::DynamicPrintConfig *cfg = plateDynamicConfig(currentPlateIndex());
  if (cfg) {
    if (const auto *opt = cfg->option<Slic3r::ConfigOptionStrings>("filament_colour"))
      return int(opt->values.size());
  }
  return 1;
}

// ── Hollow / drain hole editing (对齐上游 ModelObject::sla_drain_holes) ──────
// Drain holes are stored mesh-local on ModelObject (libslic3r/Model.hpp:384),
// typed sla::DrainHoles = vector<DrainHole{pos, normal, radius, height}>.
// 3MF persistence is handled upstream (Format/3mf.cpp). Qt6 only reads/
// writes the in-memory member; saving the project serializes automatically.

int ProjectService::objectDrainHoleCount(int objectIndex) const
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)])
    return 0;
  return int(model_->objects[size_t(objectIndex)]->sla_drain_holes.size());
}

QVariantList ProjectService::objectDrainHoles(int objectIndex) const
{
  QVariantList holes;
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)])
    return holes;
  const Slic3r::sla::DrainHoles &dh = model_->objects[size_t(objectIndex)]->sla_drain_holes;
  holes.reserve(int(dh.size()));
  for (const Slic3r::sla::DrainHole &h : dh) {
    QVariantMap m;
    m.insert(QStringLiteral("px"), h.pos.x());
    m.insert(QStringLiteral("py"), h.pos.y());
    m.insert(QStringLiteral("pz"), h.pos.z());
    m.insert(QStringLiteral("nx"), h.normal.x());
    m.insert(QStringLiteral("ny"), h.normal.y());
    m.insert(QStringLiteral("nz"), h.normal.z());
    m.insert(QStringLiteral("radius"), h.radius);
    m.insert(QStringLiteral("height"), h.height);
    holes.append(m);
  }
  return holes;
}

bool ProjectService::appendObjectDrainHole(int objectIndex, float px, float py, float pz,
                                               float nx, float ny, float nz,
                                               float radius, float height)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("Invalid hollow target");
    return false;
  }
  // Normalize the hole normal (upstream DrainHole expects a unit normal).
  float nlen = std::sqrt(nx * nx + ny * ny + nz * nz);
  if (nlen < 1e-6f) {
    lastError_ = tr("Hole normal is degenerate");
    return false;
  }
  nx /= nlen; ny /= nlen; nz /= nlen;
  Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
  obj->sla_drain_holes.emplace_back(
      Slic3r::Vec3f(px, py, pz), Slic3r::Vec3f(nx, ny, nz), radius, height);
  lastError_.clear();
  emit projectChanged();
  return true;
}

bool ProjectService::clearObjectDrainHoles(int objectIndex)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size()
      || !model_->objects[size_t(objectIndex)]) {
    lastError_ = tr("Invalid hollow target");
    return false;
  }
  Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
  obj->sla_drain_holes.clear();
  lastError_.clear();
  emit projectChanged();
  return true;
}

bool ProjectService::movePlate(int oldIndex, int newIndex)
{
  if (loading_ || !m_plateList) return false;
  const int prevCurrent = m_plateList->currentPlateIndex();
  const int count = m_plateList->plateCount();
  // MP6: the reorder map the index shift produces (mirrors the in-between
  // element shifts PartPlateList::movePlate performs).
  QList<int> remap;
  remap.reserve(count);
  for (int k = 0; k < count; ++k) {
    if (k == oldIndex) remap.append(newIndex);
    else if (oldIndex < newIndex && k > oldIndex && k <= newIndex) remap.append(k - 1);
    else if (oldIndex > newIndex && k >= newIndex && k < oldIndex) remap.append(k + 1);
    else remap.append(k);
  }
  if (!m_plateList->movePlate(oldIndex, newIndex)) return false;
  shiftObjectsForPlateReflow(count, remap);
  emit projectChanged();
  emit plateDataLoaded(m_plateList->plateCount());
  if (m_plateList->currentPlateIndex() != prevCurrent)
    emit plateSelectionChanged();
  return true;
}

bool ProjectService::clonePlate(int sourceIndex)
{
  // D-06: deep copy including ModelObjects (upstream duplicate_plate).
  if (loading_ || !m_plateList) return false;
  if (sourceIndex < 0 || sourceIndex >= m_plateList->plateCount()) return false;

  const OWzx::PartPlate *src = m_plateList->plate(sourceIndex);
  if (!src) return false;

  // Create the destination plate.
  const int oldCount = m_plateList->plateCount();
  OWzx::PartPlate *dst = m_plateList->createPlate();
  if (!dst) return false;  // kMaxPlateCount reached
  {
    QList<int> identity;
    identity.reserve(oldCount);
    for (int k = 0; k < oldCount; ++k)
      identity.append(k);
    shiftObjectsForPlateReflow(oldCount, identity);
  }
  // Re-fetch src after createPlate/reflow; compute the exact plate-to-plate
  // world delta (upstream PartPlateList::duplicate_plate, PartPlate.cpp:6674).
  src = m_plateList->plate(sourceIndex);
  const Slic3r::Vec3d plateDelta =
      (src && dst) ? Slic3r::Vec3d(dst->origin() - src->origin())
                   : Slic3r::Vec3d(0.0, 0.0, 0.0);

  // Copy plate metadata from source.
  std::string newName = src->name();
  if (newName.empty()) newName = "Plate";
  newName += " (copy)";
  dst->setName(newName);
  dst->setLocked(src->isLocked());
  dst->setPrintable(src->isPrintable());
  dst->setBedType(src->bedType());
  dst->setPrintSequence(src->printSequence());
  dst->setSpiralMode(src->spiralMode());
  dst->setFirstLayerSeqChoice(src->firstLayerSeqChoice());
  dst->setFirstLayerSeqOrder(src->firstLayerSeqOrder());
  dst->setOtherLayersSeqChoice(src->otherLayersSeqChoice());
  dst->setOtherLayersSeqEntries(src->otherLayersSeqEntries());
  dst->config() = src->config();

  // Deep-copy the objects onto the destination plate. Reuse duplicateObject to
  // clone the ModelObject + parallel-array metadata. duplicateObject's two
  // branches differ: the HAS branch appends a new ModelObject (no plate
  // membership set), while the mock branch INSERTS at sourceIndex+1 (shifting
  // higher indices up) AND adds the new object to currentPlate(). To make the
  // mock branch target dst (not whatever current happens to be), temporarily
  // switch current to dst for the duration of the loop. Iterate source indices
  // DESCENDING so the mock branch's index-shift doesn't invalidate unprocessed
  // lower indices. (HAS appends to the end, so descending is a no-op there but
  // harmless.) After each duplicate, dst->addInstance(dupIdx, 0) ensures the
  // HAS path assigns membership (the mock path already added it via the
  // currentPlate() route; the std::set membership dedupes the duplicate pair).
  const int savedCurrent = m_plateList->currentPlateIndex();
  m_plateList->setCurrentPlateIndex(dst->plateIndex());
  QList<int> srcObjs = m_plateList->objectIndicesOnPlate(sourceIndex);
  std::sort(srcObjs.begin(), srcObjs.end(), std::greater<int>());
  for (int srcObjIdx : srcObjs) {
    const int modelCountBefore = int(model_ ? model_->objects.size() : 0);
    const int dupIdx = duplicateObject(srcObjIdx);  // returns new object index
    int resolvedDupIdx = dupIdx;
    if (resolvedDupIdx < 0) {
      // Fallback: derive new index from model object-count growth.
      const int modelCountAfter = int(model_ ? model_->objects.size() : 0);
      if (modelCountAfter > modelCountBefore)
        resolvedDupIdx = modelCountAfter - 1;
    }
    if (resolvedDupIdx >= 0) {
      dst->addInstance(resolvedDupIdx, 0);
      if (std::abs(plateDelta.x()) > 1e-6 || std::abs(plateDelta.y()) > 1e-6) {
        const QVector3D pos = objectPosition(resolvedDupIdx);
        setObjectPosition(resolvedDupIdx,
                          pos.x() + float(plateDelta.x()),
                          pos.y(),
                          pos.z() - float(plateDelta.y()));
      }
    }
  }
  m_plateList->setCurrentPlateIndex(savedCurrent);

  emit projectChanged();
  emit plateDataLoaded(m_plateList->plateCount());
  return true;
}

QList<int> ProjectService::plateObjectIndices(int plateIndex) const
{
  if (!m_plateList)
    return {};
  return m_plateList->objectIndicesOnPlate(plateIndex);
}

Slic3r::Vec3d ProjectService::plateOrigin(int plateIndex) const
{
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return Slic3r::Vec3d::Zero();
  if (const OWzx::PartPlate *plate = m_plateList->plate(plateIndex))
    return plate->origin();
  return Slic3r::Vec3d::Zero();
}

QList<int> ProjectService::currentPlateObjectIndices() const
{
  if (!m_plateList)
    return {};
  return m_plateList->objectIndicesOnPlate(m_plateList->currentPlateIndex());
}

int ProjectService::plateObjectCount(int index) const
{
  if (!m_plateList || index < 0 || index >= m_plateList->plateCount())
    return 0;
  return m_plateList->objectIndicesOnPlate(index).size();
}

int ProjectService::plateIndexForObject(int objectIndex) const
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size())
    return -1;
  if (!m_plateList)
    return -1;
  const int found = m_plateList->plateIndexForObject(objectIndex);
  if (found >= 0)
    return found;
  // Preserve previous single-plate fallback behavior: an unassigned object on a
  // single-plate project is considered to be on plate 0.
  if (m_plateList->plateCount() == 1)
    return 0;
  return -1;
}

void ProjectService::setObjectPlateForIndex(int objectIndex, int plateIndex)
{
  if (objectIndex < 0 || objectIndex >= objectNames_.size())
    return;
  if (!m_plateList || plateIndex < 0 || plateIndex >= m_plateList->plateCount())
    return;

  // Remove the object from every plate it currently belongs to (whole-object move,
  // preserving the previous per-object semantics). Instance-level model: erase all
  // (obj, inst) pairs for this object across all plates.
  for (int i = 0; i < m_plateList->plateCount(); ++i) {
    OWzx::PartPlate *p = m_plateList->plate(i);
    if (!p)
      continue;
    // Collect then erase (cannot mutate set while iterating it).
    std::vector<std::pair<int, int>> toErase;
    for (const auto &pair : p->objToInstanceSet())
      if (pair.first == objectIndex)
        toErase.push_back(pair);
    for (const auto &pair : toErase)
      p->removeInstance(pair.first, pair.second);
  }

  // Add all instances of the object to the target plate.
  OWzx::PartPlate *target = m_plateList->plate(plateIndex);
  if (target)
  {
    const int instCount =
        (model_ && size_t(objectIndex) < model_->objects.size() && model_->objects[size_t(objectIndex)])
            ? std::max(1, int(model_->objects[size_t(objectIndex)]->instances.size()))
            : 1;
    for (int ii = 0; ii < instCount; ++ii)
      target->addInstance(objectIndex, ii);
  }

  emit projectChanged();
  emit plateDataLoaded(m_plateList->plateCount());
}

bool ProjectService::reassignPlateByPosition(int objectIndex)
{
  if (!m_plateList || !model_ || m_plateList->plateCount() <= 1)
    return false;
  if (m_plateList->plateWidth() <= 0 || m_plateList->plateDepth() <= 0)
    return false;
  if (objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  const Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
  if (!obj)
    return false;
  const int plateCount = m_plateList->plateCount();
  bool changed = false;
  for (size_t inst = 0; inst < obj->instances.size(); ++inst)
  {
    const Slic3r::BoundingBoxf3 box = obj->instance_bounding_box(inst, false);
    if (!box.defined)
      continue;
    const Slic3r::Vec3d c = box.center();
    // Grid slot decode with the SAME stride/dead-zone-free formula the arrange
    // and load paths use (PartPlateList::computePlateIndex).
    const int target = m_plateList->computePlateIndex(c.x(), c.y());
    if (target < 0 || target >= plateCount)
      continue;  // docked / gap / past the cap: keep the current owner
    int current = -1;
    for (int i = 0; i < plateCount; ++i)
    {
      const OWzx::PartPlate *p = m_plateList->plate(i);
      if (p && p->containsInstance(objectIndex, int(inst)))
      {
        current = i;
        break;
      }
    }
    if (current == target)
      continue;
    OWzx::PartPlate *dst = m_plateList->plate(target);
    OWzx::PartPlate *src = current >= 0 ? m_plateList->plate(current) : nullptr;
    if (!dst || dst->isLocked() || !dst->isPrintable())
      continue;
    if (src && (src->isLocked() || !src->isPrintable()))
      continue;
    if (src)
      src->removeInstance(objectIndex, int(inst));
    dst->addInstance(objectIndex, int(inst));
    changed = true;
  }
  if (changed)
  {
    emit projectChanged();
    emit plateDataLoaded(m_plateList->plateCount());
  }
  return changed;
}

bool ProjectService::orientObject(int objectIndex)
{
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
    return false;
  auto *obj = model_->objects[size_t(objectIndex)];
  if (!obj)
    return false;
  try
  {
    // Upstream applies the computed orientation to every ModelInstance
    // (OrientJob::get_orient_mesh setter -> instance->rotate() +
    // ensure_on_bed, OrientJob.cpp:295-299). The ModelObject overload of
    // orient() rotates the *volumes* instead, which bakes the pose into the
    // mesh: the instance rotation shown in the sidebar and tracked by
    // TransformCommand never changes, so Ctrl+Z could not restore it (and
    // after an earlier instance rotation, undo left the object tilted).
    for (Slic3r::ModelInstance *instance : obj->instances)
      Slic3r::orientation::orient(instance);
    obj->invalidate_bounding_box();
    obj->ensure_on_bed();
    return true;
  }
  catch (const std::exception &e)
  {
    qDebug() << "orient failed for object" << objectIndex << ":" << e.what();
    return false;
  }
}

namespace {
// PLATE-PRINT-LIFECYCLE (batch 5): wipe-tower min-depth table lookup, ported
// verbatim from PartPlate::estimate_wipe_tower_size (PartPlate.cpp:1701-1734)
// over WipeTower::min_depth_per_height ({100mm->20mm, 250mm->40mm}).
float wipeTowerMinDepthForHeight(float maxHeight)
{
  float minDepth = 0.f;
  auto iter = Slic3r::WipeTower::min_depth_per_height.begin();
  while (iter != Slic3r::WipeTower::min_depth_per_height.end())
  {
    const auto curr = *iter;
    // Tower height below the first table entry uses that entry's min depth.
    if (curr.first >= maxHeight)
    {
      minDepth = curr.second;
      break;
    }
    ++iter;
    // Last entry reached: use its min depth.
    if (iter == Slic3r::WipeTower::min_depth_per_height.end())
    {
      minDepth = curr.second;
      break;
    }
    // Between two entries: linear interpolation.
    const auto next = *iter;
    if (next.first > maxHeight)
    {
      const float heightDiff = next.first - curr.first;
      const float depthDiff = next.second - curr.second;
      minDepth = curr.second + (maxHeight - curr.first) / heightDiff * depthDiff;
      break;
    }
  }
  return minDepth;
}

// Distinct extruder ids used by the plate's member volumes (the core of
// upstream PartPlate::get_extruders, PartPlate.cpp:1355+ -- volume extruder
// ids, no custom-gcode plates in the Qt6 model).
std::set<int> collectPlateExtruders(const Slic3r::Model *model, const OWzx::PartPlate *plate)
{
  std::set<int> ids;
  if (!model || !plate)
    return ids;
  for (const auto &pr : plate->objToInstanceSet())
  {
    if (pr.first < 0 || size_t(pr.first) >= model->objects.size())
      continue;
    const auto *obj = model->objects[size_t(pr.first)];
    if (!obj)
      continue;
    for (const auto *vol : obj->volumes)
    {
      if (!vol)
        continue;
      // ModelConfig::option is the plain pointer accessor (not a template).
      const auto *extOpt = static_cast<const Slic3r::ConfigOptionInt *>(
          vol->config.option("extruder"));
      const int ext = extOpt ? int(extOpt->getInt()) : 0;
      ids.emplace(ext > 0 ? ext : 1);
    }
  }
  return ids;
}

// Upstream ArrangeJob.cpp:296-304: a tower is needed when SOME OBJECT uses
// more than one extruder (multi-color part / painted support material).
bool plateHasMultiExtruderObject(const Slic3r::Model *model,
                                 const OWzx::PartPlate *plate)
{
  if (!model || !plate)
    return false;
  for (const auto &pr : plate->objToInstanceSet())
  {
    if (pr.first < 0 || size_t(pr.first) >= model->objects.size())
      continue;
    const auto *obj = model->objects[size_t(pr.first)];
    if (!obj)
      continue;
    std::set<int> ids;
    for (const auto *vol : obj->volumes)
    {
      if (!vol)
        continue;
      const auto *extOpt = static_cast<const Slic3r::ConfigOptionInt *>(
          vol->config.option("extruder"));
      const int ext = extOpt ? int(extOpt->getInt()) : 0;
      ids.emplace(ext > 0 ? ext : 1);
      if (ids.size() > 1)
        return true;
    }
  }
  return false;
}

// Upstream PartPlateList::preprocess_exclude_areas (PartPlate.cpp:4586-4623):
// the raw config-space exclude points are grouped into 4-point rectangles and
// each rectangle becomes one virtual ArrangePolygon PER plate (bed_idx = j).
// Shared with PlateFillBedService.cpp: declared in ProjectServiceInternal.h.
} // namespace (wipe-tower min-depth helpers)

namespace OWzx::ProjectInternal {
void appendArrangeExcludeAreas(const OWzx::PartPlateList *plateList,
                               Slic3r::arrangement::ArrangePolygons &unselected)
{
  if (!plateList)
    return;
  const auto &raw = plateList->excludeAreas();
  const int plateCount = plateList->plateCount();
  // Review P3: a non-multiple-of-4 tail cannot form a rectangle -- upstream
  // asserts on the grouping; warn and skip the tail instead.
  if (raw.size() % 4 != 0)
    qWarning("[Arrange] bed_exclude_area point count %lld is not a multiple "
             "of 4; dropping the trailing %lld points",
             static_cast<long long>(raw.size()),
             static_cast<long long>(raw.size() % 4));
  for (size_t i = 0; i + 3 < raw.size(); i += 4)
  {
    double minX = raw[i].x(), minY = raw[i].y();
    double maxX = minX, maxY = minY;
    for (size_t k = 1; k < 4; ++k)
    {
      minX = std::min(minX, raw[i + k].x());
      maxX = std::max(maxX, raw[i + k].x());
      minY = std::min(minY, raw[i + k].y());
      maxY = std::max(maxY, raw[i + k].y());
    }
    const Slic3r::Polygon rect({
        {Slic3r::scaled(minX), Slic3r::scaled(minY)},
        {Slic3r::scaled(maxX), Slic3r::scaled(minY)},
        {Slic3r::scaled(maxX), Slic3r::scaled(maxY)},
        {Slic3r::scaled(minX), Slic3r::scaled(maxY)}});
    for (int j = 0; j < plateCount; ++j)
    {
      Slic3r::arrangement::ArrangePolygon ap;
      ap.poly.contour = rect;
      ap.translation = Slic3r::Vec2crd(0, 0);
      ap.rotation = 0.0f;
      ap.is_virt_object = true;
      ap.bed_idx = j;
      ap.height = 1;
      ap.name = "ExcludedRegion" + std::to_string(i / 4);
      unselected.emplace_back(std::move(ap));
    }
  }
}

// WIPE-TOWER-BEDTEMP-GATE: upstream groups extruder ids by the filament
// bed temperature (ArrangeJob.cpp:308-319 bedTemp2extruderIds). Qt6 reads
// the per-extruder temps from the merged "bed_temp" coInts handed in via
// the wipe-tower context; an extruder beyond the vector falls back to the
// first entry (upstream ConfigOptionVector::get_at semantics).
int extruderBedTemp(const QVariantMap &towerContext, int extruderId)
{
  const QVariantList temps = towerContext.value(
      QStringLiteral("extruderBedTemps")).toList();
  if (temps.isEmpty())
    return 0;  // no data -> caller treats all extruders as same-temp
  const int idx = extruderId - 1;
  return temps.value(idx >= 0 && idx < temps.size() ? idx : 0).toInt();
}

// Upstream ArrangeJob::prepare_wipe_tower + PartPlate::estimate_wipe_tower_polygon
// (ArrangeJob.cpp:279-359, PartPlate.cpp:1739-1777): per UNLOCKED plate, when
// the prime tower is enabled, sequence print is by-layer, and the tower is
// needed -- smooth timelapse, some object with multiple extruders, or
// allow_multi_materials_on_same_plate with several extruders on the plate
// (a single-extruder tower has zero depth upstream) -- emit a fixed
// wipe-tower rectangle at wipe_tower_x/y clamped inside the plate, inflated
// by the tower brim. Review P1-5: the tower parameters come from the GLOBAL
// merged preset config handed in by the view model (upstream reads
// preset_bundle, not the per-plate config -- the Qt6 plate config never
// carries these keys in real flows). The allow_multi branch
// groups the plate's extruders by their configured bed temperature
// (extruderBedTemps from the context) exactly like upstream
// bedTemp2extruderIds.
float towerContextFloat(const QVariantMap &ctx, const char *key, float fallback)
{
  const QVariant value = ctx.value(QLatin1String(key));
  if (!value.isValid())
    return fallback;
  bool ok = false;
  const float parsed = value.toFloat(&ok);
  return ok ? parsed : fallback;
}

QVariant towerContextPerPlate(const QVariantMap &ctx, const char *key, int bedid)
{
  const QVariant value = ctx.value(QLatin1String(key));
  if (!value.isValid())
    return {};
  if (value.typeId() == QMetaType::Type::QVariantList) {
    const QVariantList list = value.toList();
    return list.isEmpty() ? QVariant()
                          : list.value(size_t(bedid) < list.size() ? bedid : 0);
  }
  if (value.typeId() == QMetaType::Type::QString) {
    const QStringList parts = value.toString().split(QLatin1Char(','),
                                                     Qt::SkipEmptyParts);
    if (parts.isEmpty())
      return {};
    const int idx = (bedid >= 0 && bedid < parts.size()) ? bedid : 0;
    return parts.value(idx).trimmed();
  }
  return value;  // a plain per-plate scalar
}

// WIPE-TOWER-BEDTEMP-GATE: the per-plate "does this plate need the tower"
// decision, extracted so the truth table is unit-testable through the
// arrangeWipeTowerNeededForPlate test seam.
bool wipeTowerNeededForPlate(const OWzx::PartPlate *pl,
                             const Slic3r::Model *model,
                             const QVariantMap &towerContext)
{
  // Upstream ArrangeJob.cpp:287: sequential print suppresses the tower on
  // every path (the enable_prime_tower hard gate is checked by the caller).
  if (pl->printSequence() != 0)  // 0 = by layer
    return false;
  // Upstream ArrangeJob.cpp:292: smooth timelapse always needs the tower.
  if (towerContext.value(QStringLiteral("timelapse_type")).toInt()
          == int(Slic3r::TimelapseType::tlSmooth))
    return true;
  // Upstream ArrangeJob.cpp:296-304: some OBJECT carries multiple extruders
  // (multi-color part / painted supports) -- independent of allow_multi.
  if (plateHasMultiExtruderObject(model, pl))
    return true;
  // Upstream ArrangeJob.cpp:308-319: with allow_multi_materials_on_same_plate
  // the tower is needed when several extruders SHARE one bed temperature
  // (extruderBedTemps grouping; no data = conservative same-temp assumption).
  if (!towerContext.value(QStringLiteral("allow_multi_materials_on_same_plate")).toBool())
    return false;
  const std::set<int> extruders = collectPlateExtruders(model, pl);
  if (extruders.size() <= 1)
    return false;
  std::map<int, int> bedTempExtruderCount;
  for (int ext : extruders)
    ++bedTempExtruderCount[extruderBedTemp(towerContext, ext)];
  for (const auto &kv : bedTempExtruderCount) {
    if (kv.second > 1)
      return true;
  }
  return false;
}

void appendArrangeWipeTowers(const OWzx::PartPlateList *plateList,
                             const Slic3r::Model *model,
                             const QVariantMap &towerContext,
                             Slic3r::arrangement::ArrangePolygons &unselected)
{
  constexpr float kWipeTowerMargin = 1.f;  // libslic3r.h:88 WIPE_TOWER_MARGIN
  if (!plateList || !model || towerContext.isEmpty())
    return;
  // Upstream ArrangeJob.cpp:286-287: an explicitly disabled prime tower
  // means NO tower, regardless of the other gates.
  const bool towerEnabled =
      towerContext.value(QStringLiteral("enable_prime_tower")).toBool();
  if (!towerEnabled)
    return;
  const bool smoothTimelapse =
      towerContext.value(QStringLiteral("timelapse_type")).toInt()
          == int(Slic3r::TimelapseType::tlSmooth);
  const float towerWidth = towerContextFloat(towerContext, "prime_tower_width", 60.f);
  const double primeVolume = towerContextFloat(towerContext, "prime_volume", 0.f);
  const float towerBrim = towerContextFloat(towerContext, "prime_tower_brim_width", 0.f);
  const int plateCount = plateList->plateCount();
  int bedidUnlock = 0;
  for (int bedid = 0; bedid < plateCount; ++bedid)
  {
    const OWzx::PartPlate *pl = plateList->plate(bedid);
    if (!pl || pl->isLocked())
      continue;  // locked beds keep their items fixed and get no virtual bed
    const bool needTower = wipeTowerNeededForPlate(pl, model, towerContext);
    if (needTower)
    {
      const QVariant xValue = towerContextPerPlate(towerContext, "wipe_tower_x", bedid);
      const QVariant yValue = towerContextPerPlate(towerContext, "wipe_tower_y", bedid);
      bool okX = false, okY = false;
      const float x0 = xValue.toFloat(&okX);
      const float y0 = yValue.toFloat(&okY);
      if (okX && okY)
      {
        // Max member-object height (bounding_box_exact, upstream object loop).
        const std::set<int> extruders = collectPlateExtruders(model, pl);
        double maxHeight = 0.0;
        for (const auto &pr : pl->objToInstanceSet())
        {
          if (pr.first < 0 || size_t(pr.first) >= model->objects.size())
            continue;
          const auto *obj = model->objects[size_t(pr.first)];
          if (!obj)
            continue;
          maxHeight = std::max(obj->bounding_box_exact().size().z(), maxHeight);
        }
        double depth = extruders.size() <= 1 ? 0.0 : double(primeVolume);
        if (smoothTimelapse || depth > 1e-6)  // upstream EPSILON
          depth = std::max<double>(wipeTowerMinDepthForHeight(float(maxHeight)), depth);
        const float margin = kWipeTowerMargin + towerBrim;
        // Upstream clamps with plate_width - w - margin - brim; a degenerate
        // (negative) range means the tower cannot fit -- keep the margin
        // edge like the upstream formula would.
        const float x = std::clamp(x0, margin,
                                   std::max(margin, float(pl->width()) - towerWidth - margin - towerBrim));
        const float y = std::clamp(y0, margin,
                                   std::max(margin, float(pl->depth()) - float(depth) - margin - towerBrim));
        Slic3r::arrangement::ArrangePolygon ap;
        ap.poly.contour = Slic3r::Polygon({
            {Slic3r::scaled(x - towerBrim), Slic3r::scaled(y - towerBrim)},
            {Slic3r::scaled(x + towerWidth + towerBrim), Slic3r::scaled(y - towerBrim)},
            {Slic3r::scaled(x + towerWidth + towerBrim), Slic3r::scaled(y + float(depth) + towerBrim)},
            {Slic3r::scaled(x - towerBrim), Slic3r::scaled(y + float(depth) + towerBrim)}});
        ap.bed_idx = bedidUnlock;
        ap.setter = nullptr;  // do not move the wipe tower
        ap.translation = Slic3r::Vec2crd(0, 0);
        ap.name = "WipeTower";
        ap.is_virt_object = true;
        ap.is_wipe_tower = true;
        unselected.emplace_back(std::move(ap));
      }
    }
    ++bedidUnlock;
  }
}
} // namespace OWzx::ProjectInternal

bool ProjectService::arrangeWipeTowerNeededForPlate(
    int plateIndex, const QVariantMap &wipeTowerContext) const
{
  if (!m_plateList || !model_ || plateIndex < 0
      || plateIndex >= m_plateList->plateCount()
      || wipeTowerContext.value(QStringLiteral("enable_prime_tower")).toBool() == false)
    return false;
  return wipeTowerNeededForPlate(m_plateList->plate(plateIndex), model_,
                                 wipeTowerContext);
}

void ProjectService::setBedSize(int width, int depth)
{
  if (width <= 0 || depth <= 0)
    return;
  m_bedWidthMm = width;
  m_bedDepthMm = depth;
  m_bedSizeKnown = true;
  // Keep the plate list's grid geometry on the very same footprint, otherwise
  // plate N is placed on a stride the renderer (which draws the preset bed)
  // does not use. Height is preserved (printable_height is not the bed rect).
  if (m_plateList)
    m_plateList->setPlateSize(width, depth, m_plateList->plateHeight());
}
QString ProjectService::bedPrintableAreaString() const
{
  if (m_plateList && owzx::isValidPrintableArea(m_plateList->printableAreaPoints())) {
    const auto &points = m_plateList->printableAreaPoints();
    // An explicit bed resize supersedes a differently sized preset.
    const auto size = Slic3r::get_extents(points).size().eval();
    if (std::lround(size.x()) == m_bedWidthMm && std::lround(size.y()) == m_bedDepthMm)
      return owzx::formatPrintableArea(points);
  }
  return QStringLiteral("0,0,%1,0,%1,%2,0,%2").arg(m_bedWidthMm).arg(m_bedDepthMm);
}

void ProjectService::setExtruderPrintVolumes(std::vector<Slic3r::Pointfs> areas,
                                             std::vector<double> heights,
                                             std::vector<Slic3r::Vec2d> bedShape,
                                             double printableHeight)
{
  if (m_plateList)
    m_plateList->setPrintVolumeSnapshot(std::move(bedShape), printableHeight,
                                        std::move(areas), std::move(heights));
}

bool ProjectService::hasExtruderPrintVolumes() const
{
  return m_plateList && m_plateList->hasExtruderPrintVolumes();
}

namespace {

// Cached stats-bbox corners (O(8)); avoids vertex iteration.
Slic3r::BoundingBoxf3 transformedVolumeBoundingBox(const Slic3r::ModelVolume *vol,
                                                   const Slic3r::Transform3d &trafo)
{
  const Slic3r::BoundingBoxf3 &bb = vol->mesh_for_extents().bounding_box();
  Slic3r::BoundingBoxf3 out;
  for (int i = 0; i < 8; ++i) {
    const Slic3r::Vec3d c((i & 1) ? bb.max.x() : bb.min.x(), (i & 2) ? bb.max.y() : bb.min.y(), (i & 4) ? bb.max.z() : bb.min.z());
    out.merge(trafo * c);
  }
  return out;
}
} // namespace

QVector<bool> ProjectService::extruderInsideForInstance(int objectIndex, int instanceIndex) const
{
  QVector<bool> out;
  if (!m_plateList || !m_plateList->hasExtruderPrintVolumes() || !model_) return out;
  if (objectIndex < 0 || size_t(objectIndex) >= model_->objects.size() || instanceIndex < 0) return out;
  const Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
  if (!obj || size_t(instanceIndex) >= obj->instances.size()) return out;
  const Slic3r::ModelInstance *inst = obj->instances[size_t(instanceIndex)];
  if (!inst) return out;
  Slic3r::BoundingBoxf3 local;
  { const Slic3r::Transform3d instMatrix = inst->get_transformation().get_matrix();
    for (const Slic3r::ModelVolume *vol : obj->volumes)
      if (vol && vol->is_model_part()) local.merge(transformedVolumeBoundingBox(vol, instMatrix * vol->get_matrix())); }
  const Slic3r::Vec2d off = inst->get_offset().head<2>();
  const int plateIdx = m_plateList->computePlateIndex(off.x(), off.y());
  if (plateIdx >= 0) { const auto o = m_plateList->computeOrigin(plateIdx, m_plateList->plateCols()); local = Slic3r::BoundingBoxf3(local.min + Slic3r::Vec3d(-o.x(), -o.y(), 0), local.max + Slic3r::Vec3d(-o.x(), -o.y(), 0)); }
  std::vector<bool> inside;
  m_plateList->buildVolume().check_volume_bbox_state_with_extruder_areas(local, inside);
  // Reconcile AABB-phantom entries with the exact hull check.
  { const Slic3r::Transform3d instMatrix = inst->get_transformation().get_matrix();
    for (size_t e = 0; e < inside.size(); ++e) {
      if (inside[e]) continue;
      bool allExact = true;
      for (const Slic3r::ModelVolume *vol : obj->volumes) {
        if (!vol || !vol->is_model_part()) continue;
        Slic3r::Transform3d trafo = instMatrix * vol->get_matrix();
        if (plateIdx >= 0) { const auto o = m_plateList->computeOrigin(plateIdx, m_plateList->plateCols()); trafo.translate(Slic3r::Vec3d(-o.x(), -o.y(), 0.0)); }
        if (!OWzx::ProjectInternal::volumeInsideExtruderExact(m_plateList->buildVolume(), vol, trafo, int(e))) { allExact = false; break; }
      }
      if (allExact) inside[e] = true;
    }
  }
  out.reserve(int(inside.size())); for (bool b : inside) out.append(b); return out;
}

QStringList ProjectService::extruderLimitedObjectNames() const { return extruderLimitedObjectNamesForPlate(-1); }

QStringList ProjectService::extruderLimitedObjectNamesForPlate(int plateFilter) const
{
  QStringList names;
  if (!m_plateList || !model_) return names;
  const auto &areas = m_plateList->extruderAreas();
  const auto &heights = m_plateList->extruderHeights();
  const int areaCount = int(areas.size());
  const int heightCount = int(heights.size());
  if (areaCount == 0 && heightCount <= 1) return names;
  const Slic3r::BuildVolume &buildVolume = m_plateList->buildVolume();
  for (int oi = 0; oi < int(model_->objects.size()); ++oi)
  {
    const Slic3r::ModelObject *obj = model_->objects[size_t(oi)];
    if (!obj)
      continue;
    bool limited = false;
    for (int ii = 0; ii < int(obj->instances.size()) && !limited; ++ii)
    {
      const Slic3r::ModelInstance *inst = obj->instances[size_t(ii)];
      if (!inst)
        continue;
      const Slic3r::Transform3d instMatrix = inst->get_transformation().get_matrix();
      const Slic3r::Vec2d off = inst->get_offset().head<2>();
      const int plateIdx = m_plateList->computePlateIndex(off.x(), off.y());
      // Dock instances count to the current plate (pin curr_plate).
      if (plateFilter >= 0 && (plateIdx >= 0 ? plateIdx : m_plateList->currentPlateIndex()) != plateFilter)
        continue;
      Slic3r::Vec3d plateShift(0.0, 0.0, 0.0);
      if (plateIdx >= 0)
      {
        const Slic3r::Vec3d origin = m_plateList->computeOrigin(plateIdx, m_plateList->plateCols());
        plateShift = Slic3r::Vec3d(-origin.x(), -origin.y(), 0.0);
      }
      for (const Slic3r::ModelVolume *vol : obj->volumes)
      {
        if (!vol || !vol->is_model_part() || vol->is_modifier())
          continue;
        const std::vector<int> filaments = vol->get_extruders();
        if (filaments.empty())
          continue;
        std::vector<int> physical;
        for (int f : filaments)
          for (int e : physicalExtrudersForFilament(plateIdx >= 0 ? plateIdx : plateFilter, f))
            if (std::find(physical.begin(), physical.end(), e) == physical.end())
              physical.push_back(e);
        if (physical.empty())
          continue;
        Slic3r::BoundingBoxf3 local =
            transformedVolumeBoundingBox(vol, instMatrix * vol->get_matrix());
        local = Slic3r::BoundingBoxf3(local.min + plateShift, local.max + plateShift);
        std::vector<bool> insideMask;
        if (areaCount > 0)
          buildVolume.check_volume_bbox_state_with_extruder_areas(local, insideMask);
        for (int e : physical)
        {
          if (e < 0)
            continue;
          bool insideE = e >= int(insideMask.size()) || insideMask[size_t(e)];
          if (!insideE && areaCount > 0)
          {
            Slic3r::Transform3d trafo = instMatrix * vol->get_matrix();
            trafo.translate(Slic3r::Vec3d(plateShift.x(), plateShift.y(), 0.0));
            insideE = OWzx::ProjectInternal::volumeInsideExtruderExact(buildVolume, vol, trafo, e);
          }
          if (!insideE)
          {
            limited = true;
            break;
          }
          if (e < heightCount)
          {
            const double h = heights[size_t(e)];
            if (std::isfinite(h) && h > 0.0 && local.max.z() > h + 1e-9)
            {
              limited = true;
              break;
            }
          }
        }
        if (limited)
          break;
      }
    }
    if (limited)
      names.append(objectNames_.value(oi, QString::fromStdString(obj->name)));
  }
  return names;
}



namespace OWzx::ProjectInternal {

// Value-only capture for the arrange worker: shared immutable mesh handles
// plus per-volume/instance matrices and configs. No geometry traversal --
// polygon extraction (get_arrange_polys) happens on the worker's temporary
// model built from these sources, so the GUI thread never walks meshes.
// Shared with PlateFillBedService.cpp (the FillBed lane) -- declared in
// ProjectServiceInternal.h.
QVector<OWzx::ArrangeSourceObject> captureArrangeSources(const Slic3r::Model &model)
{
  QVector<OWzx::ArrangeSourceObject> sources;
  sources.reserve(int(model.objects.size()));
  for (int oi = 0; oi < int(model.objects.size()); ++oi)
  {
    const Slic3r::ModelObject *obj = model.objects[size_t(oi)];
    OWzx::ArrangeSourceObject src;
    src.objectIndex = oi;
    if (!obj)
    {
      sources.append(src);
      continue;
    }
    src.stableId = quint64(obj->id().id);
    src.name = obj->name;
    src.config.assign_config(obj->config);
    src.volumes.reserve(int(obj->volumes.size()));
    for (const Slic3r::ModelVolume *vol : obj->volumes)
    {
      OWzx::ArrangeSourceVolume sv;
      if (vol)
      {
        sv.mesh = vol->mesh_ptr();
        // Ready 3D hull handle only (patch 0025): null while deferred, so
        // this capture never triggers the lazy qhull -- deferred volumes
        // keep the worker on the raw-mesh 2D projection path.
        sv.hull = vol->get_convex_hull_shared_ptr_if_ready();
        sv.type = vol->type();
        sv.volumeMatrix = vol->get_matrix();
        sv.config.assign_config(vol->config);
      }
      src.volumes.append(sv);
    }
    src.instanceMatrices.reserve(int(obj->instances.size()));
    src.instancePrintable.reserve(int(obj->instances.size()));
    for (const Slic3r::ModelInstance *inst : obj->instances)
    {
      src.instanceMatrices.append(inst ? inst->get_matrix() : Slic3r::Transform3d::Identity());
      src.instancePrintable.append(inst && inst->printable ? char(1) : char(0));
    }
    sources.append(src);
  }
  return sources;
}

// Per-instance plate assignment in model traversal order (objects outer,
// instances inner) -- the same order get_arrange_polys emits polygons.
QVector<OWzx::ArrangeInstancePlateInfo> captureArrangeInstancePlateInfo(
    const Slic3r::Model &model, const OWzx::PartPlateList *plateList)
{
  QVector<OWzx::ArrangeInstancePlateInfo> infos;
  for (const Slic3r::ModelObject *obj : model.objects)
  {
    if (!obj)
      continue;
    for (const Slic3r::ModelInstance *inst : obj->instances)
    {
      OWzx::ArrangeInstancePlateInfo info;
      if (inst && plateList)
      {
        const Slic3r::Vec2d offset = inst->get_offset().head<2>();
        info.plateIndex = plateList->computePlateIndex(offset.x(), offset.y());
        if (info.plateIndex >= 0 && info.plateIndex < plateList->plateCount()
            && plateList->plate(info.plateIndex))
        {
          info.locked = plateList->plate(info.plateIndex)->isLocked();
          OWzx::PartPlateGridLayout::gridOffset(info.plateIndex, plateList->plateCount(),
                                                plateList->plateWidth(), plateList->plateDepth(),
                                                &info.gridOffX, &info.gridOffY);
        }
      }
      infos.append(info);
    }
  }
  return infos;
}

} // namespace OWzx::ProjectInternal

std::shared_ptr<OWzx::ArrangeJob> ProjectService::prepareArrangeJob(
    float spacing, bool allowRotation, bool alignY, const QString &printableArea,
    const QVariantMap &wipeTowerContext, int onlyPlateIndex)
{
  auto job = std::make_shared<OWzx::ArrangeJob>();
  job->kind = OWzx::ArrangeJob::Kind::Arrange;
  job->onlyPlateIndex = onlyPlateIndex;
  if (!model_ || model_->objects.empty())
    return job;

  // Preserve the upstream all-locked contract: no instance may be moved
  // when every existing plate is locked.
  if (m_plateList && m_plateList->plateCount() > 0)
  {
    bool allLocked = true;
    for (int i = 0; i < m_plateList->plateCount(); ++i)
    {
      const OWzx::PartPlate *plate = m_plateList->plate(i);
      if (!plate || !plate->isLocked())
      {
        allLocked = false;
        break;
      }
    }
    if (allLocked)
      return job;
  }

  try
  {
    Slic3r::ArrangeParams params;
    params.min_obj_distance = static_cast<coord_t>(scale_(spacing));
    params.allow_rotations = allowRotation;
    params.align_to_y_axis = alignY;
    params.parallel = false; // Run synchronously in Qt thread
    params.progressind = [](unsigned, std::string) {}; // Suppress console output
    job->params = params;

    Slic3r::Points bed_shape;
    if (!printableArea.isEmpty())
    {
      // Parse "x1,y1;x2,y2;..." or "x1,y1,x2,y2,..." format
      const auto coords = printableArea.split(QLatin1Char(','));
      for (int i = 0; i + 1 < coords.size(); i += 2)
      {
        bool okX = false, okY = false;
        const coord_t x = static_cast<coord_t>(scale_(coords[i].trimmed().toDouble(&okX)));
        const coord_t y = static_cast<coord_t>(scale_(coords[i + 1].trimmed().toDouble(&okY)));
        if (okX && okY)
          bed_shape.emplace_back(x, y);
      }
    }

    // Value-only capture (this used to also extract arrange polygons and
    // run the single-object bounds scan here -- measured at ~1.5-4.8s of
    // main-thread time on 400k/2m models, dominated by the undo snapshot;
    // polygon extraction now happens on the worker's temporary model).
    job->sources = captureArrangeSources(*model_);
    job->instancePlateInfo = captureArrangeInstancePlateInfo(*model_, m_plateList.get());
    job->snapshotInput = captureArrangeSnapshotInput();
    job->plateCountBefore = m_plateList ? m_plateList->plateCount() : 1;

    // Pin get_bed_shape(use_share=true): when the preset carries
    // per-extruder printable areas, arrange/fill pack into their shared
    // intersection, not the full printable_area. Empty intersection
    // (disjoint areas) falls back to the printable_area polygon.
    if (m_plateList && m_plateList->hasExtruderPrintVolumes())
    {
      const Slic3r::Polygon shared = m_plateList->sharedPrintablePolygon();
      if (!shared.points.empty())
      {
        bed_shape.clear();
        for (const Slic3r::Point &pt : shared.points)
          bed_shape.push_back(pt);
      }
    }
    job->printableHeightMm = m_plateList ? m_plateList->printableHeight() : 0.0;

    if (bed_shape.size() < 3)
    {
      // InfiniteBed fallback: whole model, no plate grid (the worker
      // packs against InfiniteBed from the captured sources). Signature
      // must still be captured here -- apply re-verifies it.
      job->signature = OWzx::captureArrangeSignature(*model_, m_plateList.get(), *job);
    job->signatureObjectIds = OWzx::captureArrangeObjectSequence(*model_);
      OWzx::fillArrangeSignatureMeta(*job, m_plateList.get());
      job->legacySync = true;
      job->infiniteBed = true;
      job->valid = true;
      return job;
    }

    Slic3r::BoundingBox bed_bb(bed_shape);
    job->bedBb = bed_bb;
    job->hasBedShape = true;
    if (m_plateList)
    {
      const double width_mm = unscale_(bed_bb.size().x());
      const double depth_mm = unscale_(bed_bb.size().y());
      job->plateWidthMm = static_cast<int>(std::lround(width_mm));
      job->plateDepthMm = static_cast<int>(std::lround(depth_mm));
      m_plateList->setModel(model_);  // backref for rebuildPlatesAfterArrangement
      m_plateList->setPlateSize(job->plateWidthMm, job->plateDepthMm, 0);
    }
    // Signature AFTER the plate-size sync above: fillArrangeSignatureMeta
    // records plate width/depth, and apply re-verifies them -- capturing
    // earlier would stamp the pre-sync size and self-stale every apply.
    job->signature = OWzx::captureArrangeSignature(*model_, m_plateList.get(), *job);
    job->signatureObjectIds = OWzx::captureArrangeObjectSequence(*model_);
    OWzx::fillArrangeSignatureMeta(*job, m_plateList.get());

    // Single-object centering preconditions (cheap value checks only; the
    // extents scan itself runs on the worker).
    job->centerPossible =
        onlyPlateIndex < 0 && !allowRotation && !alignY && wipeTowerContext.isEmpty()
        && model_->objects.size() == 1 && model_->objects[0] != nullptr
        && model_->objects[0]->instances.size() == 1
        && model_->objects[0]->instances[0] != nullptr
        && (!m_plateList || m_plateList->excludeAreas().empty())
        && (!m_plateList || m_plateList->plateCount() <= 1)
        && (!m_plateList || m_plateList->plateCount() == 0
            || !m_plateList->plate(0) || !m_plateList->plate(0)->isLocked());
    if (job->centerPossible)
      job->centerRotationZ = model_->objects[0]->instances[0]->get_rotation(Slic3r::Z);

    // Fixed obstacles that need no geometry traversal (exclude areas and
    // wipe towers are value polygons) stay GUI-side; locked-instance
    // polys are split out on the worker from the captured sources.
    appendArrangeExcludeAreas(m_plateList.get(), job->fixed);
    appendArrangeWipeTowers(m_plateList.get(), model_, wipeTowerContext, job->fixed);
    job->valid = true;
    return job;
  }
  catch (const std::exception &e)
  {
    qWarning() << "[DBGB22] arrange prepare failed:" << e.what();
    job->valid = false;
    return job;
  }
}

OWzx::ArrangeApplyResult ProjectService::applyArrangeJob(
    const std::shared_ptr<OWzx::ArrangeJob> &job, const OWzx::ArrangeOutcome &outcome)
{
  using Status = OWzx::ArrangeApplyStatus;
  if (!job || !job->valid)
    return {Status::Failed, 0};
  if (outcome.cancelled)
    return {Status::Cancelled, 0};
  if (!model_)
    return {Status::Failed, 0};
  if (!outcome.computed)
    return {Status::Failed, 0};
  if (!OWzx::arrangeSignatureMatches(*job, *model_, m_plateList.get()))
    return {Status::Stale, 0};

  if (job->kind == OWzx::ArrangeJob::Kind::FillBed)
    return applyFillBedArrangeJob(job, outcome);
  if (job->infiniteBed)
  {
    // Legacy InfiniteBed semantics: translations are world coordinates as
    // packed (no grid offset, no plate creation/rebuild). Unfit items
    // (bed_idx < 0) keep their original transform — the tolerant outcome.
    bool allPlaced = true;
    for (qsizetype i = 0; i < outcome.packed.size(); ++i)
    {
      const auto &ap = outcome.packed[size_t(i)];
      if (ap.bed_idx < 0)
      {
        allPlaced = false;
        continue;
      }
      Slic3r::ModelInstance *instance = OWzx::resolveInstance(
          *model_, i < job->itemIds.size() ? job->itemIds[size_t(i)] : OWzx::ArrangeItemId{});
      if (!instance)
        return {Status::Stale, 0};
      instance->apply_arrange_result(ap.translation.cast<double>(), ap.rotation);
    }
    return {allPlaced ? Status::Applied : Status::Partial, 0};
  }

  if (job->centerSingle)
  {
    Slic3r::ModelInstance *instance = OWzx::resolveInstance(*model_, job->centerItem);
    if (!instance)
      return {Status::Stale, 0};
    const Slic3r::Vec2d world(scale_(job->centerWorldX), scale_(job->centerWorldY));
    instance->apply_arrange_result(world, job->centerRotationZ);
    if (m_plateList)
    {
      m_plateList->rebuildPlatesAfterArrangement(/*exceptLocked=*/true,
                                                 /*recyclePlates=*/true);
      emit plateDataLoaded(m_plateList->plateCount());
    }
    return {Status::Applied, 0};
  }

  // Create the plates the nester actually used (upstream
  // postprocess_bed_index_for_selected's create_plate loop,
  // PartPlate.cpp:5832-5878).
  // Virtual bed N -> real plate. All-plates arrange: bed N is plate N.
  // Plate-scoped arrange: bed 0 is the chosen plate and the overflow beds
  // 1..N become NEW plates appended after the existing ones, so no other
  // plate's objects are disturbed.
  const int plateCountBefore = job->plateCountBefore;
  const int onlyPlateIndex = job->onlyPlateIndex;
  const auto plateOfBed = [&](int bed) {
    if (onlyPlateIndex < 0)
      return bed;
    return bed == 0 ? onlyPlateIndex : plateCountBefore + bed - 1;
  };
  int maxBedIdx = 0;
  for (const auto &ap : outcome.packed)
    maxBedIdx = std::max(maxBedIdx, plateOfBed(std::max(ap.bed_idx, 0)));
  if (m_plateList)
    while (m_plateList->plateCount() <= maxBedIdx
           && m_plateList->plateCount() < OWzx::kMaxPlateCount)
      m_plateList->createPlate();
  if (onlyPlateIndex >= 0 && m_plateList
      && m_plateList->plateCount() != plateCountBefore)
  {
    // Appending plates can re-wrap the grid (sudoku column count); the
    // untouched plates keep their index but their slot may move.
    QList<int> identity;
    identity.reserve(plateCountBefore);
    for (int k = 0; k < plateCountBefore; ++k)
      identity.append(k);
    shiftObjectsForPlateReflow(plateCountBefore, identity);
  }
  const int plateCapacity = m_plateList ? m_plateList->plateCount() : 1;
  const double plateW = m_plateList ? m_plateList->plateWidth() : 0.0;
  const double plateD = m_plateList ? m_plateList->plateDepth() : 0.0;

  bool allPlaced = true;
  for (qsizetype i = 0; i < outcome.packed.size(); ++i)
  {
    const auto &ap = outcome.packed[size_t(i)];
    int bed = ap.bed_idx;
    if (bed < 0)
    {
      // BIN_ID_UNFIT: park on a fresh plate at the corner (upstream
      // gives an oversized item its own plate).
      if (m_plateList && m_plateList->plateCount() < OWzx::kMaxPlateCount)
      {
        m_plateList->createPlate();
        bed = m_plateList->plateCount() - 1;
      }
      else
      {
        allPlaced = false;  // cap exhausted: keep the original transform
        continue;
      }
    }
    const int targetPlate = (ap.bed_idx < 0) ? bed : plateOfBed(bed);
    if (targetPlate >= plateCapacity)
    {
      allPlaced = false;
      continue;
    }
    double offX = 0.0, offY = 0.0;
    OWzx::PartPlateGridLayout::gridOffset(targetPlate, plateCapacity, plateW, plateD,
                                          &offX, &offY);
    Slic3r::Vec2crd world(ap.translation.x() + scale_(offX),
                          ap.translation.y() + scale_(offY));
    if (ap.bed_idx < 0)
    {
      world = Slic3r::Vec2crd(job->bedBb.min.x() + scale_(6.0),
                              job->bedBb.min.y() + scale_(6.0));
    }
    Slic3r::ModelInstance *instance = OWzx::resolveInstance(
        *model_, i < job->itemIds.size() ? job->itemIds[size_t(i)] : OWzx::ArrangeItemId{});
    if (!instance)
      return {Status::Stale, 0};
    instance->apply_arrange_result(world.cast<double>(), ap.rotation);
  }
  if (m_plateList && allPlaced)
  {
    // A plate-scoped arrange must not delete other plates (empty or not).
    m_plateList->rebuildPlatesAfterArrangement(/*exceptLocked=*/true,
                                               /*recyclePlates=*/onlyPlateIndex < 0);
    emit plateDataLoaded(m_plateList->plateCount());
  }
  return {allPlaced ? Status::Applied : Status::Partial, 0};
}

bool ProjectService::arrangeObjects(float spacing, bool allowRotation, bool alignY,
                                    const QString &printableArea,
                                    const QVariantMap &wipeTowerContext,
                                    int onlyPlateIndex)
{
  auto job = prepareArrangeJob(spacing, allowRotation, alignY, printableArea,
                               wipeTowerContext, onlyPlateIndex);
  if (!job || !job->valid)
    return false;
  // Synchronous wrapper used by the load path (ProjectIOService runs it on
  // its load worker, so ordering with thumbnail restore is preserved
  // without ever blocking the GUI thread). InfiniteBed jobs take the same
  // snapshot/compute/apply route instead of the old in-place call.
  const OWzx::ArrangeOutcome outcome = OWzx::computeArrangeJob(job, nullptr);
  if (!outcome.computed)
  {
    qDebug() << "arrange failed:" << outcome.error.toStdString();
    return false;
  }
  return applyArrangeJob(job, outcome).status == OWzx::ArrangeApplyStatus::Applied;
}

int ProjectService::fillBedWithInstances(int objectIndex, float spacing, bool allowRotation,
                                         const QString &printableArea,
                                         const QVariantMap &wipeTowerContext)
{
  auto job = prepareFillBedJob(objectIndex, spacing, allowRotation, printableArea,
                               wipeTowerContext);
  if (!job || !job->valid)
    return job ? job->failCode : -1;
  const OWzx::ArrangeOutcome outcome = OWzx::computeArrangeJob(job, nullptr);
  if (outcome.cancelled)
    return job->failCode;
  if (!outcome.computed)
  {
    lastError_ = outcome.error;
    return -1;
  }
  const OWzx::ArrangeApplyResult applied = applyArrangeJob(job, outcome);
  if (applied.status == OWzx::ArrangeApplyStatus::Stale
      || applied.status == OWzx::ArrangeApplyStatus::Failed)
    return -1;
  return applied.addedCount;
}


QVariantMap ProjectService::selectionWorldBoundingBox(const QList<int> &objectIndices) const
{
  QVariantMap box;
  if (!model_)
    return box;

  bool valid = false;
  double minX = 0, minY = 0, minZ = 0, maxX = 0, maxY = 0, maxZ = 0;
  for (const int objectIndex : objectIndices)
  {
    if (objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
      continue;
    const auto *obj = model_->objects[size_t(objectIndex)];
    if (!obj || obj->instances.empty())
      continue;
    for (size_t instanceIdx = 0; instanceIdx < obj->instances.size(); ++instanceIdx)
    {
      const Slic3r::BoundingBoxf3 instanceBox = OWzx::instanceWorldBounds(*obj, instanceIdx);
      if (!instanceBox.defined)
        continue;
      // slic3r Z-up -> GL Y-up swap: GL.x = sx, GL.y = sz, GL.z = -sy
      // (AXES-ROT rotation mapping). The negation swaps the Y extremes, so
      // the GL z interval takes -max.y() as its minimum.
      const double glMin[3] = {instanceBox.min.x(), instanceBox.min.z(), -instanceBox.max.y()};
      const double glMax[3] = {instanceBox.max.x(), instanceBox.max.z(), -instanceBox.min.y()};
      if (!valid)
      {
        minX = glMin[0]; minY = glMin[1]; minZ = glMin[2];
        maxX = glMax[0]; maxY = glMax[1]; maxZ = glMax[2];
        valid = true;
      }
      else
      {
        minX = std::min(minX, glMin[0]); minY = std::min(minY, glMin[1]); minZ = std::min(minZ, glMin[2]);
        maxX = std::max(maxX, glMax[0]); maxY = std::max(maxY, glMax[1]); maxZ = std::max(maxZ, glMax[2]);
      }
    }
  }
  if (valid)
  {
    box.insert(QStringLiteral("minX"), minX);
    box.insert(QStringLiteral("minY"), minY);
    box.insert(QStringLiteral("minZ"), minZ);
    box.insert(QStringLiteral("maxX"), maxX);
    box.insert(QStringLiteral("maxY"), maxY);
    box.insert(QStringLiteral("maxZ"), maxZ);
  }
  return box;
}

// Phase 237 (VIEW-06): export the plate's sliced G-code + the plate 3MF
// block into one *.gcode.3mf zip (upstream Plater::export_gcode_3mf,
// Plater.cpp:11499-11573 -> export_3mf(... WithGcode ...); the G-code entry
// follows the upstream GCODE_FILE_FORMAT "Metadata/plate_%1%.gcode"
// (bbs_3mf.hpp:22, writer at bbs_3mf.cpp:7729-7791)). The 3MF payload is
// produced by the shared storeProject3mf writer into a temp file, then every
// entry is copied into the destination archive and the G-code entry is
// appended.
