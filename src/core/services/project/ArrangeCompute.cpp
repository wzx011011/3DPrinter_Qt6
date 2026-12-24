#include "core/services/project/MeshBounds.h"
#include "core/services/project/ArrangeJob.h"

#include "core/model/PartPlateList.h"

#include <libslic3r/ClipperUtils.hpp>
#include <QDebug>
#include <libslic3r/Model.hpp>
#include <libslic3r/ModelArrange.hpp>

#include <map>

// AU-1: arrangement signature capture/verification and the worker-side
// nesting compute. Extracted from PlateLayoutService.cpp so the layout
// service stays under its size gate; everything here touches only job
// copies and read-only model/plate snapshots.
namespace OWzx {

// AU-1: full-model signature for stale-result rejection. Captured at prepare
// (after the plate-size sync the legacy code performed inline) and
// re-verified at apply; any offset/rotation/membership change meanwhile —
// user edit, deletion, reload — makes the computed layout stale.
namespace {

std::array<double, 16> transformToArray(const Slic3r::Transform3d &m)
{
  std::array<double, 16> out{};
  for (int row = 0; row < 4; ++row)
    for (int col = 0; col < 4; ++col)
      out[size_t(row * 4 + col)] = m.matrix()(row, col);
  return out;
}

// Inclusion rule mirrored from the worker split: Arrange includes every
// instance except other plates' (plate-scoped runs); FillBed includes
// the fill plate's instances (existing prefix + fixed obstacles).
bool signatureIncludesInstance(int plateIndex, const ArrangeJob &job)
{
  if (job.kind == ArrangeJob::Kind::FillBed)
    return plateIndex == job.fillPlateIndex;
  if (job.onlyPlateIndex >= 0)
    return plateIndex == job.onlyPlateIndex;
  return true;
}

} // namespace

QVector<ArrangeSignatureEntry> captureArrangeSignature(const Slic3r::Model &model,
                                                       const PartPlateList *plateList,
                                                       const ArrangeJob &job)
{
  QVector<ArrangeSignatureEntry> entries;
  for (size_t oi = 0; oi < model.objects.size(); ++oi)
  {
    const Slic3r::ModelObject *obj = model.objects[oi];
    if (!obj)
      continue;
    for (size_t ii = 0; ii < obj->instances.size(); ++ii)
    {
      const Slic3r::ModelInstance *inst = obj->instances[ii];
      if (!inst)
        continue;
      int plateIdx = 0;
      if (plateList)
      {
        const Slic3r::Vec2d off = inst->get_offset().head<2>();
        plateIdx = plateList->computePlateIndex(off.x(), off.y());
      }
      if (!signatureIncludesInstance(plateIdx, job))
        continue;
      ArrangeSignatureEntry e;
      e.stableId = quint64(obj->id().id);
      e.instanceIndex = int(ii);
      e.plateIndex = plateIdx;
      e.printable = inst->printable;
      e.matrix = transformToArray(inst->get_matrix());
      for (const Slic3r::ModelVolume *vol : obj->volumes)
      {
        if (!vol)
          continue;
        ArrangeSignatureVolume sv;
        sv.mesh = static_cast<const void *>(vol->mesh_ptr().get());
        sv.matrix = transformToArray(vol->get_matrix());
        sv.type = int(vol->type());
        e.volumes.append(sv);
      }
      entries.append(e);
    }
  }
  return entries;
}

bool arrangeSignatureMatches(const ArrangeJob &job, const Slic3r::Model &model,
                             const PartPlateList *plateList)
{
  // Full identity sequence first: any object deletion/reorder anywhere
  // (including dock objects with no plate membership, whose removal no
  // membership entry can see) stales the run before any index-based
  // resolution is trusted.
  if (captureArrangeObjectSequence(model) != job.signatureObjectIds)
    return false;
  {
    const std::vector<Slic3r::Pointfs> liveAreas =
        plateList ? plateList->extruderAreas() : std::vector<Slic3r::Pointfs>{};
    const std::vector<double> liveHeights =
        plateList ? plateList->extruderHeights() : std::vector<double>{};
    if (liveAreas != job.signatureExtruderAreas || liveHeights != job.signatureExtruderHeights)
      return false;
  }
  if (captureArrangeSignature(model, plateList, job) != job.signature)
    return false;
  const int liveCount = plateList ? plateList->plateCount() : 0;
  if (liveCount != job.signaturePlateCount)
    return false;
  if (plateList)
  {
    if (plateList->plateWidth() != job.signaturePlateWidthMm
        || plateList->plateDepth() != job.signaturePlateDepthMm)
      return false;
    for (int i = 0; i < liveCount; ++i)
    {
      const PartPlate *plate = plateList->plate(i);
      const char locked = (plate && plate->isLocked()) ? 1 : 0;
      if (locked != job.signaturePlateLocked.value(i, 0))
        return false;
    }
    if (int(job.signaturePlateMembers.size()) != liveCount)
      return false;
    for (int i = 0; i < liveCount; ++i)
    {
      const PartPlate *plate = plateList->plate(i);
      QList<std::pair<int, int>> live;
      if (plate)
        for (const auto &pair : plate->objToInstanceSet())
          live.append(pair);
      if (live != job.signaturePlateMembers[size_t(i)])
        return false;
    }
  }
  return true;
}

std::map<const Slic3r::ModelInstance *, ArrangeItemId> buildInstanceIdMap(
    const Slic3r::Model &model)
{
  std::map<const Slic3r::ModelInstance *, ArrangeItemId> map;
  for (size_t oi = 0; oi < model.objects.size(); ++oi)
  {
    const Slic3r::ModelObject *obj = model.objects[oi];
    if (!obj)
      continue;
    for (size_t ii = 0; ii < obj->instances.size(); ++ii)
      map.emplace(obj->instances[ii],
                  ArrangeItemId{static_cast<int>(oi), static_cast<int>(ii)});
  }
  return map;
}

Slic3r::ModelObject *findObjectByStableId(Slic3r::Model &model, quint64 stableId)
{
  if (stableId == 0)
    return nullptr;
  for (Slic3r::ModelObject *obj : model.objects)
    if (obj && quint64(obj->id().id) == stableId)
      return obj;
  return nullptr;
}

QVector<quint64> captureArrangeObjectSequence(const Slic3r::Model &model)
{
  QVector<quint64> ids;
  ids.reserve(int(model.objects.size()));
  for (const Slic3r::ModelObject *obj : model.objects)
    ids.append(obj ? quint64(obj->id().id) : quint64(0));
  return ids;
}

Slic3r::ModelInstance *resolveInstance(Slic3r::Model &model, const ArrangeItemId &id)
{
  Slic3r::ModelObject *obj = nullptr;
  if (id.stableId != 0)
  {
    // Identity resolution (pin captures instance pointers): an object
    // deleted since dispatch resolves to nothing (stale), never to the
    // object that shifted into its old index.
    obj = findObjectByStableId(model, id.stableId);
    if (!obj)
      return nullptr;
  }
  else
  {
    if (id.objectIndex < 0 || static_cast<size_t>(id.objectIndex) >= model.objects.size())
      return nullptr;
    obj = model.objects[size_t(id.objectIndex)];
  }
  if (!obj || id.instanceIndex < 0
      || static_cast<size_t>(id.instanceIndex) >= obj->instances.size())
    return nullptr;
  return obj->instances[size_t(id.instanceIndex)];
}

void fillArrangeSignatureMeta(ArrangeJob &job, const PartPlateList *plateList)
{
  job.signatureExtruderAreas = plateList ? plateList->extruderAreas() : std::vector<Slic3r::Pointfs>{};
  job.signatureExtruderHeights = plateList ? plateList->extruderHeights() : std::vector<double>{};
  job.signaturePlateCount = plateList ? plateList->plateCount() : 0;
  job.signaturePlateWidthMm = plateList ? plateList->plateWidth() : 0;
  job.signaturePlateDepthMm = plateList ? plateList->plateDepth() : 0;
  job.signaturePlateLocked.clear();
  job.signaturePlateMembers.clear();
  for (int i = 0; i < job.signaturePlateCount; ++i)
  {
    const PartPlate *plate = plateList->plate(i);
    job.signaturePlateLocked.append((plate && plate->isLocked()) ? 1 : 0);
    QList<std::pair<int, int>> members;
    if (plate)
      for (const auto &pair : plate->objToInstanceSet())
        members.append(pair);
    job.signaturePlateMembers.append(members);
  }
}

// Temporary worker model from captured sources: volumes share the captured
// immutable meshes (and any ready 3D convex hulls) through the patch-0025
// shared-mesh add_volume overload -- no mesh copies and no synchronous
// qhull. A volume whose hull was deferred at capture defers here too, so
// the polygon extraction keeps reading the raw mesh directly
// (mesh_for_extents). Instances carry the captured matrices. The live
// model is never read or mutated.
//
// Regression note (load_ms, 2026-12-14): the former prototype-volume
// construction deep-copied every mesh through the ModelVolume(const
// TriangleMesh&) ctor, which runs calculate_convex_hull() (synchronous
// full-mesh qhull) per volume -- the load-completion auto-arrange on a
// 400k/2m import re-hulled the whole mesh on the load path (~477ms /
// ~2.8s load_ms vs ~21ms/~110ms anchors). Sharing the hull (or deferring)
// keeps the worker extents on the hull/raw-mesh projection path with zero
// qhull.
Slic3r::Model buildTempArrangeModel(const QVector<ArrangeSourceObject> &sources)
{
  Slic3r::Model model;
  for (const ArrangeSourceObject &src : sources)
  {
    Slic3r::ModelObject *obj = model.add_object();
    if (!obj)
      continue;
    obj->name = src.name;
    obj->config.assign_config(src.config);
    for (const ArrangeSourceVolume &sv : src.volumes)
    {
      if (!sv.mesh)
        continue;
      Slic3r::ModelVolume *vol = obj->add_volume(sv.mesh, sv.hull, sv.type);
      if (!vol)
        continue;
      vol->set_transformation(Slic3r::Geometry::Transformation(sv.volumeMatrix));
      vol->config.assign_config(sv.config);
    }
    for (size_t ii = 0; ii < src.instanceMatrices.size(); ++ii)
    {
      Slic3r::ModelInstance *inst = obj->add_instance();
      if (!inst)
        continue;
      inst->set_transformation(Slic3r::Geometry::Transformation(src.instanceMatrices[ii]));
      inst->printable = ii < src.instancePrintable.size() ? src.instancePrintable[ii] != 0 : true;
    }
  }
  return model;
}


namespace {

// Item height (mm) for the printable-height gate. ArrangePolygon.height
// comes from the instance convex-hull bbox, which is empty (0) on the
// worker temp model; instance_bounding_box (raw bbox transformed) is
// always defined and needs no mesh traversal.
double arrangeItemHeightMm(const Slic3r::ModelObject *obj,
                           const Slic3r::ModelInstance *inst,
                           double fallback)
{
  if (obj && inst)
  {
    const Slic3r::BoundingBoxf3 bb = obj->instance_bounding_box(*inst);
    if (bb.defined && bb.size().z() > 0.0)
      return bb.size().z();
  }
  return fallback;
}

} // namespace

ArrangeOutcome computeArrangeJob(const std::shared_ptr<ArrangeJob> &job,
                                 const std::shared_ptr<std::atomic_bool> &cancel,
                                 const std::function<void(int)> &progress)
{
  ArrangeOutcome outcome;
  if (!job || !job->valid)
    return outcome;
  if (cancel && cancel->load())
  {
    outcome.cancelled = true;
    return outcome;
  }
  try
  {
    // Single-object centering fast path FIRST, straight from the captured
    // sources: a plain single-model import (the load-completion auto
    // arrange) never materializes the temporary model at all. The scan
    // reads the shared immutable meshes only (same extents math as the
    // temp-model form this replaces; the temp model is built below only
    // when the fast path does not take the run).
    if (job->centerPossible && job->kind == ArrangeJob::Kind::Arrange
        && !job->sources.isEmpty())
    {
      const ArrangeSourceObject &src = job->sources.front();
      if (!src.instanceMatrices.isEmpty() && !src.volumes.isEmpty())
      {
        // Transformation::get_matrix_no_offset semantics for the captured
        // instance matrix: the translation offset zeroed out.
        Slic3r::Transform3d instMatNoOffset = src.instanceMatrices.front();
        instMatNoOffset.translation().setZero();
        size_t totalVerts = 0;
        Slic3r::BoundingBoxf3 bounds;
        for (const ArrangeSourceVolume &sv : src.volumes)
        {
          if (!sv.mesh || sv.type != Slic3r::ModelVolumeType::MODEL_PART)
            continue;
          const Slic3r::TriangleMesh &mesh = *sv.mesh;
          if (mesh.empty())
            continue;
          totalVerts += mesh.its.vertices.size();
          const Slic3r::Transform3d matrix = instMatNoOffset * sv.volumeMatrix;
          bounds.merge(OWzx::transformedMeshBounds(mesh, matrix));
        }
        const double bedW = unscale_(job->bedBb.size().x());
        const double bedD = unscale_(job->bedBb.size().y());
        if (bounds.defined && totalVerts > 50000
            && bounds.size().x() <= bedW && bounds.size().y() <= bedD)
        {
          double offX = 0.0, offY = 0.0;
          PartPlateGridLayout::gridOffset(0, std::max(1, job->plateCountBefore),
                                          job->plateWidthMm, job->plateDepthMm, &offX, &offY);
          job->centerSingle = true;
          job->centerWorldX = unscale_(job->bedBb.center().x()) - bounds.center().x() + offX;
          job->centerWorldY = unscale_(job->bedBb.center().y()) - bounds.center().y() + offY;
          job->centerItem = ArrangeItemId{0, 0,
                                          job->sources.empty() ? quint64(0) : job->sources.front().stableId};
          outcome.computed = true;
          return outcome;
        }
      }
    }

    // Temporary model from captured shared handles: polygon extraction,
    // bounds scans and snapshot serialization all run here on the worker.
    Slic3r::Model tempModel = buildTempArrangeModel(job->sources);

    // Polygon extraction + virtualize/split on the temporary model,
    // mirroring the former GUI-side prepare exactly (same traversal order
    // and per-instance captured plate metadata).
    Slic3r::ModelInstancePtrs tempInstances;
    Slic3r::arrangement::ArrangePolygons allInput = Slic3r::get_arrange_polys(tempModel, tempInstances);
    Slic3r::ArrangePolygons arrangeInput;
    Slic3r::ArrangePolygons fixedObstacles = job->fixed;
    QVector<ArrangeItemId> arrangeIds;
    const auto idAt = [&job](size_t flatIndex) {
      // Map flat instance cursor to (objectIndex, instanceIndex) via sources.
      size_t seen = 0;
      for (const ArrangeSourceObject &src : job->sources)
        for (int ii = 0; ii < int(src.instanceMatrices.size()); ++ii)
        {
          if (seen == flatIndex)
            return ArrangeItemId{src.objectIndex, ii, src.stableId};
          ++seen;
        }
      return ArrangeItemId{};
    };

    if (job->kind == ArrangeJob::Kind::FillBed)
    {
      const Slic3r::Vec2crd plateShift(scale_(job->plateShiftX), scale_(job->plateShiftY));
      double fixedArea = 0.0;
      size_t flat = 0;
      for (size_t oi = 0; oi < tempModel.objects.size(); ++oi)
      {
        Slic3r::ModelObject *obj = tempModel.objects[oi];
        if (!obj)
          continue;
        for (size_t ii = 0; ii < obj->instances.size(); ++ii, ++flat)
        {
          if (flat >= allInput.size())
            break;
          const ArrangeInstancePlateInfo &info =
              flat < job->instancePlateInfo.size() ? job->instancePlateInfo[flat]
                                                   : ArrangeInstancePlateInfo{};
          if (info.plateIndex != job->fillPlateIndex)
            continue;
          auto ap = allInput[flat];
          ap.translation -= plateShift;
          bool isTemplateExisting = false;
          {
            const ArrangeSourceObject &src = job->sources[oi];
            const bool printable = ii < src.instancePrintable.size() ? src.instancePrintable[ii] != 0 : true;
            isTemplateExisting = int(oi) == job->fillObjectIndex && printable;
          }
          if (isTemplateExisting)
          {
            ++ap.priority;
            arrangeInput.emplace_back(ap);
            arrangeIds.append(idAt(flat));
          }
          else
          {
            ap.bed_idx = 0;
            fixedArea += ap.poly.area();
            fixedObstacles.emplace_back(ap);
          }
        }
      }
      if (arrangeInput.empty())
      {
        outcome.hasFillFailCode = true;
        outcome.fillFailCode = 0;
        return outcome;
      }
      const Slic3r::ExPolygon &templatePoly = arrangeInput.front().poly;
      const double footprint =
          (Slic3r::offset_ex(templatePoly, float(job->params.min_obj_distance) / 2.f).empty()
               ? templatePoly
               : Slic3r::offset_ex(templatePoly, float(job->params.min_obj_distance) / 2.f).front())
              .area();
      if (footprint <= 0.0)
      {
        outcome.hasFillFailCode = true;
        outcome.fillFailCode = 0;
        return outcome;
      }
      const double bedArea = double(job->bedBb.size().x()) * double(job->bedBb.size().y());
      const double freeArea = bedArea - fixedArea - double(arrangeInput.size()) * footprint;
      const int candidates = std::clamp(int(freeArea / footprint), 0, 200);
      if (candidates == 0)
      {
        outcome.hasFillFailCode = true;
        outcome.fillFailCode = 0;
        return outcome;
      }
      job->existingCount = arrangeInput.size();
      for (int k = 0; k < candidates; ++k)
      {
        auto ap = arrangeInput.front();
        ap.priority = 0;
        ap.bed_idx = OWzx::kMaxPlateCount;
        ap.itemid = -1;
        arrangeInput.emplace_back(ap);
      }
    }
    else if (job->infiniteBed)
    {
      for (size_t i = 0; i < allInput.size(); ++i)
      {
        if (job->printableHeightMm > 0.0
            && arrangeItemHeightMm(tempInstances[i] ? tempInstances[i]->get_object() : nullptr,
                                   i < tempInstances.size() ? tempInstances[i] : nullptr,
                                   allInput[i].height) > job->printableHeightMm)
          continue; // check_unprintable height gate (see main path)
        arrangeInput.emplace_back(allInput[i]);
        arrangeIds.append(idAt(i));
      }
    }
    else
    {
      size_t flat = 0;
      for (size_t oi = 0; oi < tempModel.objects.size(); ++oi)
      {
        Slic3r::ModelObject *obj = tempModel.objects[oi];
        if (!obj)
          continue;
        for (size_t ii = 0; ii < obj->instances.size(); ++ii, ++flat)
        {
          if (flat >= allInput.size())
            break;
          const ArrangeInstancePlateInfo &info =
              flat < job->instancePlateInfo.size() ? job->instancePlateInfo[flat]
                                                   : ArrangeInstancePlateInfo{};
          if (job->onlyPlateIndex >= 0 && info.plateIndex != job->onlyPlateIndex)
            continue;
          auto ap = allInput[flat];
          ap.translation -= Slic3r::Vec2crd(scale_(info.gridOffX), scale_(info.gridOffY));
          if (info.locked)
            fixedObstacles.emplace_back(ap);
          else if (job->printableHeightMm > 0.0
                   && arrangeItemHeightMm(obj,
                                          flat < tempInstances.size() ? tempInstances[flat] : nullptr,
                                          ap.height) > job->printableHeightMm)
          {
            // Pin ArrangeJob::check_unprintable: items taller than the
            // shared printable_height are not arranged (keep transform).
          }
          else
          {
            arrangeInput.emplace_back(ap);
            arrangeIds.append(idAt(flat));
          }
        }
      }
      if (arrangeInput.empty())
      {
        outcome.nothingMovable = true;
        return outcome;
      }
    }

    job->input = arrangeInput;
    job->fixed = fixedObstacles;
    job->itemIds = arrangeIds;

    Slic3r::arrangement::ArrangeParams params = job->params;
    if (progress && !job->input.empty()) {
      params.progressind = [progress, total = job->input.size()](unsigned finished, const std::string &) {
        // Reserve completion for the GUI-thread signature check and commit.
        progress(int(std::min<size_t>(99, size_t(finished) * 100 / total)));
      };
    }
    if (job->kind == ArrangeJob::Kind::FillBed)
    {
      bool stop = false;
      params.stopcondition = [&stop, cancel]() {
        return stop || (cancel && cancel->load());
      };
      params.on_packed = [&stop](const Slic3r::arrangement::ArrangePolygon &ap) {
        stop = ap.bed_idx > 0 && ap.priority == 0;
      };
      Slic3r::arrangement::arrange(job->input, job->fixed, job->bedBb, params);
    }
    else if (job->infiniteBed)
    {
      params.stopcondition = [cancel]() { return cancel && cancel->load(); };
      Slic3r::arrangement::InfiniteBed bed;
      Slic3r::arrangement::arrange(job->input, job->fixed, bed, params);
    }
    else
    {
      params.stopcondition = [cancel]() { return cancel && cancel->load(); };
      Slic3r::arrangement::arrange(job->input, job->fixed, job->bedBb, params);
    }
    outcome.packed = job->input;
    outcome.computed = true;

  }
  catch (const std::exception &e)
  {
    outcome.error = QString::fromLatin1(e.what());
    outcome.computed = false;
  }
  if (cancel && cancel->load())
    outcome.cancelled = true;
  return outcome;
}

} // namespace OWzx (outer)

