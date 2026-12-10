// PlateFillBedService.cpp — the FillBed lane of ProjectService
// (prepareFillBedJob + its apply step), split out of PlateLayoutService.cpp
// to keep that file within the PHASE-E-SIZE bound. The packing runs on the
// worker (computeArrangeJob, ArrangeCompute.cpp); this file only prepares
// the job inputs on the GUI thread and materializes the outcome:
//   - fillWithObjects == false: upstream FillBedJob(true) -- added instances
//     of the template object;
//   - fillWithObjects == true: upstream FillBedJob(false)
//     (FillBedJob.cpp:208-217) -- NEW distinct ModelObjects named
//     "<name> <itemid>" with the arranged transforms (fillBedWithCopies).

// X3 (ObjectList::boolean combine): the CSGMesh headers pull oneTBB, whose
// profiling.h uses `emit` as an identifier - Qt's empty `emit` macro (defined
// by ProjectService.h -> QObject and every Qt header after it) breaks it
// (C2059 inside tbb/profiling.h). Include the TBB-touching headers BEFORE any
// Qt-bearing header (same discipline as PlateLayoutService.cpp).
#include <libslic3r/Point.hpp>
#include <libslic3r/CSGMesh/ModelToCSGMesh.hpp>
#include <libslic3r/CSGMesh/PerformCSGMeshBooleans.hpp>

#include "core/services/ProjectService.h"
#include "core/services/project/ProjectServiceInternal.h"
#include "core/services/project/ArrangeJob.h"
#include "core/model/PartPlateList.h"

#include <QVariantMap>

#include <libslic3r/ModelArrange.hpp>

#include <string>

using namespace OWzx::ProjectInternal;

OWzx::ArrangeApplyResult ProjectService::applyFillBedArrangeJob(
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

  Slic3r::ModelObject *object =
      OWzx::findObjectByStableId(*model_, job->fillObjectStableId);
  int fillObjectIndex = job->fillObjectIndex;
  if (!object && job->fillObjectStableId == 0 && fillObjectIndex >= 0
      && static_cast<size_t>(fillObjectIndex) < model_->objects.size())
    object = model_->objects[size_t(fillObjectIndex)];
  if (!object)
    return {Status::Stale, 0};
  if (job->fillObjectStableId != 0)
  {
    fillObjectIndex = -1;
    for (int i = 0; i < int(model_->objects.size()); ++i)
      if (model_->objects[size_t(i)] == object)
      {
        fillObjectIndex = i;
        break;
      }
    if (fillObjectIndex < 0)
      return {Status::Stale, 0};
  }
  if (!object || object->instances.empty())
    return {Status::Stale, 0};
  const Slic3r::Vec2crd plateShift(scale_(job->plateShiftX), scale_(job->plateShiftY));
  // NOTE: materialize Vec2d explicitly -- returning
  // Vec2crd(...).cast<double>() from a deduced-return lambda yields a
  // dangling Eigen expression (the temporary dies at the return), which
  // silently read back as (0,0).
  const auto toWorld = [&plateShift](const Slic3r::arrangement::ArrangePolygon &ap) -> Slic3r::Vec2d {
    return Slic3r::Vec2d(double(ap.translation.x() + plateShift.x()),
                         double(ap.translation.y() + plateShift.y()));
  };
  if (outcome.packed.size() < job->existingCount || job->itemIds.size() < job->existingCount)
    return {Status::Failed, 0};
  for (size_t i = 0; i < job->existingCount; ++i)
  {
    if (outcome.packed[i].bed_idx != 0)
      continue;
    Slic3r::ModelInstance *instance = OWzx::resolveInstance(*model_, job->itemIds[size_t(i)]);
    if (!instance)
      return {Status::Stale, 0};
    instance->apply_arrange_result(toWorld(outcome.packed[i]), outcome.packed[i].rotation);
  }

  // Instances are heap objects; the pointer survives add_instance growth.
  const Slic3r::ModelInstance *templateInstance = object->instances.front();
  OWzx::ArrangeApplyResult fillResult;
  fillResult.status = Status::Applied;
  int added = 0;
  if (job->fillWithObjects)
  {
    // Upstream FillBedJob(false) apply (FillBedJob.cpp:208-217): every
    // packed candidate becomes a NEW distinct ModelObject -- deep copy of
    // the template (model.add_object), named "<name> <itemid>", with all
    // of its instances placed onto the packed slot. The packing is
    // identical to the instance mode; only this materialization differs.
    for (size_t i = job->existingCount; i < outcome.packed.size(); ++i)
    {
      if (outcome.packed[i].bed_idx != 0)
        continue;
      Slic3r::ModelObject *newObj = model_->add_object(*object);
      if (!newObj)
        continue;
      newObj->name = object->name + " " + std::to_string(outcome.packed[i].itemid);
      for (Slic3r::ModelInstance *newInstance : newObj->instances)
      {
        if (newInstance)
          newInstance->apply_arrange_result(toWorld(outcome.packed[i]),
                                            outcome.packed[i].rotation);
      }
      fillResult.addedObjectIndices.append(int(model_->objects.size()) - 1);
      ++added;
    }
    if (added > 0)
    {
      // S5: converged mirror rebuild covers the appended objects.
      syncObjectMetadataMirrors();
      modelCount_ = objectNames_.size();
      if (m_plateList)
      {
        OWzx::PartPlate *plate = m_plateList->plate(job->fillPlateIndex);
        if (plate)
        {
          for (int newIdx : fillResult.addedObjectIndices)
          {
            const Slic3r::ModelObject *newObj = model_->objects[size_t(newIdx)];
            for (size_t ii = 0; newObj && ii < newObj->instances.size(); ++ii)
              plate->addInstance(newIdx, int(ii));
          }
        }
        emit plateDataLoaded(m_plateList->plateCount());
      }
      syncTransformsFromModel();
      emit projectChanged();
    }
    lastError_.clear();
    fillResult.addedCount = added;
    return fillResult;
  }
  for (size_t i = job->existingCount; i < outcome.packed.size(); ++i)
  {
    if (outcome.packed[i].bed_idx != 0)
      continue;
    Slic3r::ModelInstance *instance = object->add_instance(*templateInstance);
    instance->apply_arrange_result(toWorld(outcome.packed[i]), outcome.packed[i].rotation);
    ++added;
  }
  if (added > 0)
  {
    object->invalidate_bounding_box();
    if (m_plateList)
    {
      OWzx::PartPlate *plate = m_plateList->plate(job->fillPlateIndex);
      if (plate)
        for (int instanceIndex = 0; instanceIndex < int(object->instances.size()); ++instanceIndex)
          plate->addInstance(fillObjectIndex, instanceIndex);
      emit plateDataLoaded(m_plateList->plateCount());
    }
    syncTransformsFromModel();
    emit projectChanged();
  }
  lastError_.clear();
  return {Status::Applied, added};
}


std::shared_ptr<OWzx::ArrangeJob> ProjectService::prepareFillBedJob(
    int objectIndex, float spacing, bool allowRotation, const QString &printableArea,
    const QVariantMap &wipeTowerContext, bool fillWithObjects)
{
  auto job = std::make_shared<OWzx::ArrangeJob>();
  job->kind = OWzx::ArrangeJob::Kind::FillBed;
  job->fillWithObjects = fillWithObjects;
  job->fillObjectIndex = objectIndex;
  job->fillObjectStableId = (model_ && size_t(objectIndex) < model_->objects.size()
                             && model_->objects[size_t(objectIndex)])
      ? quint64(model_->objects[size_t(objectIndex)]->id().id)
      : quint64(0);
  if (!model_ || objectIndex < 0 || size_t(objectIndex) >= model_->objects.size())
  {
    job->failCode = -1;
    return job;
  }
  Slic3r::ModelObject *object = model_->objects[size_t(objectIndex)];
  if (!object || object->instances.empty())
  {
    job->failCode = -1;
    return job;
  }

  Slic3r::Points bedShape;
  const auto coords = printableArea.split(QLatin1Char(','));
  for (int i = 0; i + 1 < coords.size(); i += 2)
  {
    bool okX = false, okY = false;
    const coord_t x = static_cast<coord_t>(scale_(coords[i].trimmed().toDouble(&okX)));
    const coord_t y = static_cast<coord_t>(scale_(coords[i + 1].trimmed().toDouble(&okY)));
    if (okX && okY)
      bedShape.emplace_back(x, y);
  }
  // Shared extruder-area bed (pin FillBedJob via get_shrink_bedpts).
  if (m_plateList && m_plateList->hasExtruderPrintVolumes())
  {
    const Slic3r::Polygon shared = m_plateList->sharedPrintablePolygon();
    if (!shared.points.empty())
    {
      bedShape.clear();
      for (const Slic3r::Point &pt : shared.points)
        bedShape.push_back(pt);
    }
  }
  job->printableHeightMm = m_plateList ? m_plateList->printableHeight() : 0.0;
  if (bedShape.size() < 3)
  {
    job->failCode = -1;
    return job;
  }
  job->bedBb = Slic3r::BoundingBox(bedShape);
  job->hasBedShape = true;

  try
  {
    // The plate that holds the template instance is the plate being filled
    // (cheap value check; polygon extraction moves to the worker).
    const Slic3r::Vec2d templateOffset = object->instances.front()->get_offset().head<2>();
    const int plateIdx = m_plateList
        ? m_plateList->computePlateIndex(templateOffset.x(), templateOffset.y()) : 0;
    if (m_plateList && plateIdx >= 0 && plateIdx < m_plateList->plateCount()
        && m_plateList->plate(plateIdx)->isLocked())
    {
      job->failCode = 0;
      return job;
    }
    job->fillPlateIndex = plateIdx;
    double offX = 0.0, offY = 0.0;
    if (m_plateList && plateIdx >= 0 && plateIdx < m_plateList->plateCount())
      OWzx::PartPlateGridLayout::gridOffset(plateIdx, m_plateList->plateCount(),
                                            m_plateList->plateWidth(), m_plateList->plateDepth(),
                                            &offX, &offY);
    job->plateShiftX = offX;
    job->plateShiftY = offY;

    Slic3r::ArrangeParams params;
    params.min_obj_distance = static_cast<coord_t>(scale_(spacing));
    params.allow_rotations = allowRotation;
    params.parallel = false;
    params.progressind = [](unsigned, std::string) {};
    job->params = params;

    job->signature = OWzx::captureArrangeSignature(*model_, m_plateList.get(), *job);
    job->signatureObjectIds = OWzx::captureArrangeObjectSequence(*model_);
    OWzx::fillArrangeSignatureMeta(*job, m_plateList.get());
    job->sources = captureArrangeSources(*model_);
    job->instancePlateInfo = captureArrangeInstancePlateInfo(*model_, m_plateList.get());
    job->snapshotInput = captureArrangeSnapshotInput();
    job->plateCountBefore = m_plateList ? m_plateList->plateCount() : 1;
    appendArrangeExcludeAreas(m_plateList.get(), job->fixed);
    appendArrangeWipeTowers(m_plateList.get(), model_, wipeTowerContext, job->fixed);
    job->valid = true;
    return job;
  }
  catch (const std::exception &e)
  {
    lastError_ = QString::fromLatin1(e.what());
    job->failCode = -1;
    return job;
  }
}

