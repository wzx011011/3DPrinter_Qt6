#include "core/services/project/ArrangeJob.h"

#include "core/model/PartPlateList.h"

#include <libslic3r/Model.hpp>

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
  if (job->centerSingle)
  {
    outcome.computed = true;
    return outcome;
  }
  try
  {
    Slic3r::arrangement::ArrangeParams params = job->params;
    if (job->kind == ArrangeJob::Kind::FillBed)
    {
      // FillBedJob::process on_packed: stop as soon as a candidate spills
      // onto a second bed (the plate is full).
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
  }
  if (cancel && cancel->load())
    outcome.cancelled = true;
  return outcome;
}

}  // namespace OWzx (outer)
