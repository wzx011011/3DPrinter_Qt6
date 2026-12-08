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
QVector<ArrangeSignatureEntry> captureArrangeSignature(const Slic3r::Model &model)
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
      const Slic3r::Vec3d off = inst->get_offset();
      entries.append(ArrangeSignatureEntry{static_cast<int>(oi), static_cast<int>(ii),
                                                  static_cast<long long>(off.x()),
                                                  static_cast<long long>(off.y()),
                                                  inst->get_rotation(Slic3r::Z)});
    }
  }
  return entries;
}

bool arrangeSignatureMatches(const ArrangeJob &job, const Slic3r::Model &model,
                             const PartPlateList *plateList)
{
  if (captureArrangeSignature(model) != job.signature)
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

Slic3r::ModelInstance *resolveInstance(Slic3r::Model &model, const ArrangeItemId &id)
{
  if (id.objectIndex < 0 || static_cast<size_t>(id.objectIndex) >= model.objects.size())
    return nullptr;
  Slic3r::ModelObject *obj = model.objects[size_t(id.objectIndex)];
  if (!obj || id.instanceIndex < 0
      || static_cast<size_t>(id.instanceIndex) >= obj->instances.size())
    return nullptr;
  return obj->instances[size_t(id.instanceIndex)];
}

void fillArrangeSignatureMeta(ArrangeJob &job, const PartPlateList *plateList)
{
  job.signaturePlateCount = plateList ? plateList->plateCount() : 0;
  job.signaturePlateWidthMm = plateList ? plateList->plateWidth() : 0;
  job.signaturePlateDepthMm = plateList ? plateList->plateDepth() : 0;
  job.signaturePlateLocked.clear();
  for (int i = 0; i < job.signaturePlateCount; ++i)
  {
    const PartPlate *plate = plateList->plate(i);
    job.signaturePlateLocked.append((plate && plate->isLocked()) ? 1 : 0);
  }
}

namespace {

// Temporary worker model from captured sources: volumes share the live
// meshes (one prototype copy per source volume via add_volume(const
// ModelVolume&) semantics -- actually created here once per volume from
// the shared pointer through the copy constructor path below), instances
// carry the captured matrices. The live model is never read or mutated.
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
      // Prototype volume sharing the captured immutable mesh, then the
      // captured matrix/config applied on top.
      Slic3r::Model scratch;
      Slic3r::ModelObject *scratchObj = scratch.add_object();
      if (!scratchObj)
        continue;
      Slic3r::ModelVolume *proto = scratchObj->add_volume(Slic3r::TriangleMesh(*sv.mesh), sv.type, false);
      if (!proto)
        continue;
      proto->set_transformation(Slic3r::Geometry::Transformation(sv.volumeMatrix));
      proto->config.assign_config(sv.config);
      Slic3r::ModelVolume *vol = obj->add_volume(*proto);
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

QVector<QByteArray> captureTempObjectSnapshots(const Slic3r::Model &model)
{
  QVector<QByteArray> out;
  out.reserve(int(model.objects.size()));
  for (const Slic3r::ModelObject *obj : model.objects)
    out.append(obj ? captureArrangeObjectSnapshot(*obj) : QByteArray{});
  return out;
}

// Snapshot input read back from a temporary plate list + model pair (the
// after-state): plate metadata via the same field reads as the GUI capture;
// per-object transforms via the syncObjectMetadataMirrors GL mapping.
ArrangeSnapshotInput snapshotInputFromTemp(const Slic3r::Model &model, const PartPlateList &plateList,
                                          const ArrangeSnapshotInput &base)
{
  ArrangeSnapshotInput input = base;
  input.plates.clear();
  const int count = plateList.plateCount();
  input.currentPlateIndex = plateList.currentPlateIndex();
  for (int i = 0; i < count; ++i)
  {
    const PartPlate *p = plateList.plate(i);
    ArrangePlateMeta meta;
    if (!p)
    {
      input.plates.append(meta);
      continue;
    }
    meta.present = true;
    meta.name = QString::fromStdString(p->name());
    meta.locked = p->isLocked();
    meta.printable = p->isPrintable();
    meta.bedType = p->bedType();
    meta.printSequence = p->printSequence();
    meta.spiralMode = p->spiralMode();
    meta.firstLayerSeqChoice = p->firstLayerSeqChoice();
    for (int v : p->firstLayerSeqOrder())
      meta.firstLayerSeqOrder.append(v);
    meta.otherLayersSeqChoice = p->otherLayersSeqChoice();
    for (const auto &e : p->otherLayersSeqEntries())
      meta.otherEntries.append({e.beginLayer, e.endLayer, QList<int>(e.extruderOrder.begin(), e.extruderOrder.end())});
    for (int v : p->filamentMaps())
      meta.filamentMaps.append(v);
    meta.filamentMapMode = int(p->filamentMapMode());
    for (const auto &pair : p->objToInstanceSet())
      meta.members.append(pair);
    for (const std::string &k : p->config().keys())
    {
      const Slic3r::ConfigOption *opt = p->config().option(k);
      meta.configSerialized.append({QString::fromStdString(k),
                                    QString::fromStdString(opt ? opt->serialize() : std::string())});
    }
    input.plates.append(meta);
  }
  // Refresh per-object transform entries from the temp instances (front
  // instance, GL mapping identical to syncObjectMetadataMirrors).
  for (ArrangeSnapshotObjectMeta &e : input.objects)
  {
    if (e.index < 0 || size_t(e.index) >= model.objects.size())
      continue;
    const Slic3r::ModelObject *obj = model.objects[size_t(e.index)];
    if (!obj || obj->instances.empty() || !obj->instances.front())
      continue;
    const auto *inst = obj->instances.front();
    const auto off = inst->get_offset();
    e.pos = QVector3D(float(off.x()), float(off.z()), float(-off.y()));
    const auto rot = inst->get_rotation();
    e.rot = QVector3D(qRadiansToDegrees(float(rot.x())), qRadiansToDegrees(float(rot.y())),
                      qRadiansToDegrees(float(rot.z())));
    const auto sc = inst->get_scaling_factor();
    e.scl = QVector3D(float(sc.x()), float(sc.y()), float(sc.z()));
    e.printable = inst->printable;
    int foundPlate = -1;
    for (int pi = 0; pi < input.plates.size() && foundPlate < 0; ++pi)
      for (const auto &pair : input.plates[size_t(pi)].members)
        if (pair.first == e.index)
          foundPlate = pi;
    e.plateIndex = foundPlate;
  }
  return input;
}

std::unique_ptr<PartPlateList> buildTempPlateList(const ArrangeSnapshotInput &input, Slic3r::Model &model)
{
  auto list = std::make_unique<PartPlateList>();
  list->setModel(&model);
  for (const ArrangePlateMeta &meta : input.plates)
  {
    PartPlate *plate = list->createPlate();
    if (!plate)
      continue;
    if (!meta.present)
      continue;
    plate->setName(meta.name.toStdString());
    plate->setLocked(meta.locked);
    plate->setPrintable(meta.printable);
    plate->setBedType(meta.bedType);
    plate->setPrintSequence(meta.printSequence);
    plate->setSpiralMode(meta.spiralMode);
    plate->setFirstLayerSeqChoice(meta.firstLayerSeqChoice);
    plate->setFirstLayerSeqOrder(std::vector<int>(meta.firstLayerSeqOrder.begin(), meta.firstLayerSeqOrder.end()));
    plate->setOtherLayersSeqChoice(meta.otherLayersSeqChoice);
    std::vector<OWzx::LayerSeqEntry> entries;
    for (const auto &e : meta.otherEntries)
      entries.push_back(OWzx::LayerSeqEntry{e.beginLayer, e.endLayer, std::vector<int>(e.order.begin(), e.order.end())});
    plate->setOtherLayersSeqEntries(entries);
    plate->setFilamentMaps(std::vector<int>(meta.filamentMaps.begin(), meta.filamentMaps.end()));
    plate->setFilamentMapMode(FilamentMapMode(meta.filamentMapMode));
    for (const auto &pair : meta.members)
      plate->addInstance(pair.first, pair.second);
    for (const auto &kv : meta.configSerialized)
    {
      try {
        plate->config().set_deserialize_strict(kv.first.toStdString(), kv.second.toStdString(), false);
      } catch (...) {}
    }
  }
  list->setCurrentPlateIndex(input.currentPlateIndex);
  return list;
}

} // namespace

ArrangeOutcome computeArrangeJob(const std::shared_ptr<ArrangeJob> &job,
                                 const std::shared_ptr<std::atomic_bool> &cancel)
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
    // Temporary model from captured shared handles: polygon extraction,
    // bounds scans and snapshot serialization all run here on the worker.
    Slic3r::Model tempModel = buildTempArrangeModel(job->sources);
    const bool wantSnap = job->wantSnapshots;
    if (wantSnap)
      outcome.beforeSnapshot = serializeArrangeSnapshot(job->snapshotInput,
                                                        captureTempObjectSnapshots(tempModel));

    // Single-object centering fast path (worker-side extents scan).
    if (job->centerPossible && job->kind == ArrangeJob::Kind::Arrange)
    {
      Slic3r::ModelObject *obj = tempModel.objects.empty() ? nullptr : tempModel.objects[0];
      Slic3r::ModelInstance *inst = (obj && !obj->instances.empty()) ? obj->instances[0] : nullptr;
      if (obj && inst)
      {
        size_t totalVerts = 0;
        Slic3r::BoundingBoxf3 bounds;
        const Slic3r::Transform3d instMatNoOffset = inst->get_matrix_no_offset();
        for (const Slic3r::ModelVolume *vol : obj->volumes)
        {
          if (!vol || !vol->is_model_part())
            continue;
          const Slic3r::TriangleMesh &mesh = vol->mesh();
          if (mesh.empty())
            continue;
          totalVerts += mesh.its.vertices.size();
          const Slic3r::Transform3d matrix = instMatNoOffset * vol->get_matrix();
          if (matrix.linear().isDiagonal(0.0))
          {
            const auto &stats = mesh.stats();
            const Slic3r::Vec3d a = matrix * stats.min.cast<double>();
            const Slic3r::Vec3d b = matrix * stats.max.cast<double>();
            bounds.merge(Slic3r::BoundingBoxf3(a.cwiseMin(b), a.cwiseMax(b)));
          }
          else
          {
            bounds.merge(mesh.transformed_bounding_box(matrix));
          }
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
          job->centerItem = ArrangeItemId{0, 0};
          outcome.computed = true;
          if (wantSnap)
          {
            // Apply the center placement to the temp instance so the
            // after-snapshot matches the live apply result.
            const Slic3r::Vec2d world(scale_(job->centerWorldX), scale_(job->centerWorldY));
            inst->apply_arrange_result(world, job->centerRotationZ);
            auto tempList = buildTempPlateList(job->snapshotInput, tempModel);
            tempList->rebuildPlatesAfterArrangement(true, true);
            outcome.afterSnapshot = serializeArrangeSnapshot(
                snapshotInputFromTemp(tempModel, *tempList, job->snapshotInput),
                captureTempObjectSnapshots(tempModel));
          }
          return outcome;
        }
      }
    }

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
            return ArrangeItemId{src.objectIndex, ii};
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
      arrangeInput = allInput;
      for (size_t i = 0; i < allInput.size(); ++i)
        arrangeIds.append(idAt(i));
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

    if (wantSnap && outcome.computed && !(cancel && cancel->load()))
    {
      // Replay the placements onto the temporary model + plate list so the
      // after-snapshot matches what the live apply will commit.
      auto tempList = buildTempPlateList(job->snapshotInput, tempModel);
      if (tempList)
      {
        tempList->setPlateSize(job->plateWidthMm, job->plateDepthMm, 0);
        if (job->kind == ArrangeJob::Kind::FillBed)
        {
          const Slic3r::Vec2crd plateShift(scale_(job->plateShiftX), scale_(job->plateShiftY));
          const auto toWorld = [&plateShift](const Slic3r::arrangement::ArrangePolygon &ap) {
            return Slic3r::Vec2crd(ap.translation.x() + plateShift.x(),
                                   ap.translation.y() + plateShift.y()).cast<double>();
          };
          for (size_t i = 0; i < job->existingCount && i < outcome.packed.size(); ++i)
          {
            if (outcome.packed[i].bed_idx != 0)
              continue;
            if (auto *inst = resolveInstance(tempModel, arrangeIds[size_t(i)]))
              inst->apply_arrange_result(toWorld(outcome.packed[i]), outcome.packed[i].rotation);
          }
          Slic3r::ModelObject *templObj =
              (job->fillObjectIndex >= 0 && size_t(job->fillObjectIndex) < tempModel.objects.size())
              ? tempModel.objects[size_t(job->fillObjectIndex)] : nullptr;
          if (templObj && !templObj->instances.empty())
          {
            const Slic3r::ModelInstance *templateInstance = templObj->instances.front();
            for (size_t i = job->existingCount; i < outcome.packed.size(); ++i)
            {
              if (outcome.packed[i].bed_idx != 0)
                continue;
              Slic3r::ModelInstance *inst = templObj->add_instance(*templateInstance);
              if (inst)
                inst->apply_arrange_result(toWorld(outcome.packed[i]), outcome.packed[i].rotation);
            }
            if (PartPlate *plate = tempList->plate(job->fillPlateIndex))
              for (int ii = 0; ii < int(templObj->instances.size()); ++ii)
                plate->addInstance(job->fillObjectIndex, ii);
          }
        }
        else if (job->infiniteBed)
        {
          for (size_t i = 0; i < outcome.packed.size(); ++i)
          {
            if (outcome.packed[i].bed_idx < 0)
              continue;
            if (auto *inst = resolveInstance(tempModel, i < arrangeIds.size() ? arrangeIds[i] : ArrangeItemId{}))
              inst->apply_arrange_result(outcome.packed[i].translation.cast<double>(), outcome.packed[i].rotation);
          }
        }
        else
        {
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
          while (tempList->plateCount() <= maxBedIdx
                 && tempList->plateCount() < OWzx::kMaxPlateCount)
            tempList->createPlate();
          if (onlyPlateIndex >= 0 && tempList->plateCount() != plateCountBefore)
          {
            const int newCount = tempList->plateCount();
            const double w = tempList->plateWidth();
            const double d = tempList->plateDepth();
            if (w > 0 && d > 0)
            {
              for (int oldIdx = 0; oldIdx < plateCountBefore; ++oldIdx)
              {
                double oldX = 0.0, oldY = 0.0, newX = 0.0, newY = 0.0;
                PartPlateGridLayout::gridOffset(oldIdx, plateCountBefore, w, d, &oldX, &oldY);
                PartPlateGridLayout::gridOffset(oldIdx, newCount, w, d, &newX, &newY);
                const double dx = newX - oldX;
                const double dy = newY - oldY;
                if (std::abs(dx) < 1e-6 || std::abs(dy) < 1e-6)
                {
                  if (std::abs(dx) < 1e-6 && std::abs(dy) < 1e-6)
                    continue;
                }
                const QList<int> objects = tempList->objectIndicesOnPlate(oldIdx);
                for (int objIdx : objects)
                {
                  Slic3r::ModelObject *o =
                      (objIdx >= 0 && size_t(objIdx) < tempModel.objects.size())
                      ? tempModel.objects[size_t(objIdx)] : nullptr;
                  if (!o)
                    continue;
                  for (Slic3r::ModelInstance *inst : o->instances)
                  {
                    const Slic3r::Vec3d off = inst->get_offset();
                    inst->set_offset(Slic3r::Vec3d(off.x() + dx, off.y() + dy, off.z()));
                  }
                }
              }
            }
          }
          bool allPlaced = true;
          const int plateCapacity = tempList->plateCount();
          for (size_t i = 0; i < outcome.packed.size(); ++i)
          {
            const auto &ap = outcome.packed[i];
            int bed = ap.bed_idx;
            if (bed < 0)
            {
              if (tempList->plateCount() < OWzx::kMaxPlateCount)
              {
                tempList->createPlate();
                bed = tempList->plateCount() - 1;
              }
              else
              {
                allPlaced = false;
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
            PartPlateGridLayout::gridOffset(targetPlate, plateCapacity,
                                            tempList->plateWidth(), tempList->plateDepth(),
                                            &offX, &offY);
            Slic3r::Vec2crd world(ap.translation.x() + scale_(offX),
                                  ap.translation.y() + scale_(offY));
            if (ap.bed_idx < 0)
              world = Slic3r::Vec2crd(job->bedBb.min.x() + scale_(6.0),
                                      job->bedBb.min.y() + scale_(6.0));
            if (auto *inst = resolveInstance(tempModel, i < arrangeIds.size() ? arrangeIds[i] : ArrangeItemId{}))
              inst->apply_arrange_result(world.cast<double>(), ap.rotation);
          }
          if (allPlaced)
            tempList->rebuildPlatesAfterArrangement(true, onlyPlateIndex < 0);
        }
        outcome.afterSnapshot = serializeArrangeSnapshot(
            snapshotInputFromTemp(tempModel, *tempList, job->snapshotInput),
            captureTempObjectSnapshots(tempModel));
      }
    }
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

