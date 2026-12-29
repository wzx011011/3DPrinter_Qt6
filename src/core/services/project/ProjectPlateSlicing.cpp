#include "core/services/ProjectService.h"

#include <QSet>
#include <QVector>

#include <boost/container_hash/hash.hpp>

#include <algorithm>
#include <cstring>

namespace
{
  // PLATE-PRINT-LIFECYCLE (batch 2): FNV-1a helpers for the plate geometry
  // fingerprint (ProjectService::plateGeometrySignature).
  constexpr quint64 kFnvOffsetBasis = 0xcbf29ce484222325ULL;
  constexpr quint64 kFnvPrime = 0x00000100000001b3ULL;

  inline void fnvMix(quint64 &h, quint64 value)
  {
    h ^= value;
    h *= kFnvPrime;
  }

  inline void fnvMixDouble(quint64 &h, double value)
  {
    quint64 bits = 0;
    static_assert(sizeof(bits) == sizeof(value), "64-bit double expected");
    std::memcpy(&bits, &value, sizeof(bits));
    fnvMix(h, bits);
  }

  inline void fnvMixString(quint64 &h, const std::string &value)
  {
    fnvMix(h, quint64(value.size()));
    if (!value.empty())
    {
      const auto *first = reinterpret_cast<const unsigned char *>(value.data());
      fnvMix(h, boost::hash_range(first, first + value.size()));
    }
  }
} // namespace

quint64 ProjectService::currentPlateGeometrySignature() const
{
  return plateGeometrySignature(currentPlateIndex());
}

quint64 ProjectService::plateGeometrySignature(int plateIndex) const
{
  // Conservative fingerprint of everything that changes how the plate slices,
  // mirroring upstream PrintObject identity inputs (Print.cpp:1852-1902
  // is_print_object_the_same) plus plate origin, per-plate custom G-codes,
  // per-instance membership, object/volume/instance config timestamps, mesh
  // content bytes, and paint facet-annotation timestamps.
  if (!model_ || plateIndex < 0)
    return 0;

  const QList<int> plateObjectIndices = this->plateObjectIndices(plateIndex);
  const OWzx::PartPlate *plate =
      (m_plateList && plateIndex >= 0 && plateIndex < m_plateList->plateCount())
          ? m_plateList->plate(plateIndex)
          : nullptr;
  const Slic3r::Vec3d origin = plate ? plate->origin() : Slic3r::Vec3d::Zero();
  quint64 h = kFnvOffsetBasis;
  fnvMix(h, quint64(plateIndex));
  fnvMixDouble(h, origin.x());
  fnvMixDouble(h, origin.y());
  fnvMixDouble(h, origin.z());
  // Hash per-plate custom G-code entries (Pause / ToolChange / ColorChange /
  // Custom / Template) so preview tick edits always invalidate the persistent
  // slot and reach Print::apply (upstream PrintApply.cpp:1716-1728).
  if (const auto customIt = model_->plates_custom_gcodes.find(plateIndex);
      customIt != model_->plates_custom_gcodes.end())
  {
    const Slic3r::CustomGCode::Info &info = customIt->second;
    fnvMix(h, quint64(1));
    fnvMix(h, quint64(int(info.mode)));
    fnvMix(h, quint64(info.gcodes.size()));
    for (const Slic3r::CustomGCode::Item &item : info.gcodes)
    {
      fnvMixDouble(h, item.print_z);
      fnvMix(h, quint64(int(item.type)));
      fnvMix(h, quint64(item.extruder));
      fnvMix(h, quint64(item.color.size()));
      for (unsigned char ch : item.color)
        fnvMix(h, quint64(ch));
      fnvMix(h, quint64(item.extra.size()));
      for (unsigned char ch : item.extra)
        fnvMix(h, quint64(ch));
    }
  }
  else
  {
    fnvMix(h, quint64(0));
  }
  fnvMix(h, quint64(plateObjectIndices.size()));
  for (int objectIndex : plateObjectIndices)
  {
    if (objectIndex < 0 || objectIndex >= int(model_->objects.size()))
      continue;
    const Slic3r::ModelObject *obj = model_->objects[size_t(objectIndex)];
    if (!obj)
      continue;
    const bool plateTracksObject = plate && plate->hasObject(objectIndex);
    fnvMix(h, quint64(obj->id().id));
    fnvMixString(h, obj->name);
    fnvMixDouble(h, obj->origin_translation.x());
    fnvMixDouble(h, obj->origin_translation.y());
    fnvMixDouble(h, obj->origin_translation.z());
    fnvMix(h, quint64(obj->volumes.size()));
    fnvMix(h, quint64(obj->instances.size()));
    // AU-3: painted brim ears change slicing (Brim.cpp ear loops) without
    // touching mesh or config timestamps -- hash them like the facet
    // annotations below so edits force a slot rebuild instead of reusing
    // stale G-code.
    fnvMix(h, quint64(obj->brim_points.size()));
    for (const Slic3r::BrimPoint &bp : obj->brim_points)
    {
      fnvMixDouble(h, double(bp.pos.x()));
      fnvMixDouble(h, double(bp.pos.y()));
      fnvMixDouble(h, double(bp.pos.z()));
      fnvMixDouble(h, double(bp.head_front_radius));
    }
    fnvMix(h, quint64(obj->printable ? 1 : 0));
    fnvMix(h, quint64(obj->config.ModelConfig::timestamp()));
    // PrintApply.cpp compares this revision independently of config and
    // ranges. A hit skips cloning, so it must see set(), clear() and undo.
    fnvMix(h, quint64(obj->layer_height_profile.timestamp()));
    fnvMix(h, quint64(obj->layer_config_ranges.size()));
    for (const auto &range : obj->layer_config_ranges)
    {
      fnvMixDouble(h, double(range.first.first));
      fnvMixDouble(h, double(range.first.second));
      fnvMix(h, quint64(range.second.timestamp()));
    }
    for (const Slic3r::ModelVolume *vol : obj->volumes)
    {
      if (!vol)
        continue;
      const auto &its = vol->mesh().its;
      fnvMix(h, quint64(its.vertices.size()));
      fnvMix(h, quint64(its.indices.size()));
      // Hash every byte, including same-size in-place edits. Boost's contiguous
      // byte-range implementation mixes machine words instead of serializing
      // one multiplication per byte. Signatures only live within this process.
      const auto hashBuffer = [&h](const auto &buffer) {
        if (buffer.empty())
          return;
        const auto *first = reinterpret_cast<const unsigned char *>(buffer.data());
        fnvMix(h, boost::hash_range(first, first + buffer.size() * sizeof(buffer.front())));
      };
      hashBuffer(its.vertices);
      hashBuffer(its.indices);
      fnvMix(h, quint64(int(vol->type())));
      fnvMixString(h, vol->material_id());
      fnvMix(h, quint64(vol->extruder_id()));
      fnvMix(h, quint64(vol->config.ModelConfig::timestamp()));
      fnvMix(h, quint64(vol->supported_facets.timestamp()));
      fnvMix(h, quint64(vol->seam_facets.timestamp()));
      fnvMix(h, quint64(vol->mmu_segmentation_facets.timestamp()));
      fnvMix(h, quint64(vol->fuzzy_skin_facets.timestamp()));
      for (int slot = 0; slot < int(Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS); ++slot)
        fnvMix(h, quint64(vol->texture_displacement_facet(slot).timestamp()));
      const auto &layers = vol->texture_displacement_layers;
      fnvMixString(h, Slic3r::texture_displacement_layers_to_json(
                          layers, vol->texture_displacement_options));
      fnvMix(h, quint64(layers.size()));
      for (const auto &layer : layers)
      {
        fnvMix(h, quint64(layer.image_data ? 1 : 0));
        if (layer.image_data)
        {
          fnvMix(h, quint64(layer.image_data->size()));
          hashBuffer(*layer.image_data);
        }
      }
      fnvMix(h, quint64(vol->texture_uv.size()));
      hashBuffer(vol->texture_uv);
      const Slic3r::Transform3d m = vol->get_transformation().get_matrix();
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
          fnvMixDouble(h, m(r, c));
    }
    for (int instIdx = 0; instIdx < int(obj->instances.size()); ++instIdx)
    {
      const Slic3r::ModelInstance *inst = obj->instances[size_t(instIdx)];
      if (!inst)
        continue;
      const Slic3r::Transform3d m = inst->get_transformation().get_matrix();
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
          fnvMixDouble(h, m(r, c));
      const bool onPlate = !plateTracksObject || plate->containsInstance(objectIndex, instIdx);
      fnvMix(h, quint64((inst->printable && onPlate) ? 1 : 0));
    }
  }
  return h;
}

std::unique_ptr<Slic3r::Model> ProjectService::cloneCurrentPlateModel() const
{
  return clonePlateModel(currentPlateIndex());
}

std::unique_ptr<Slic3r::Model> ProjectService::clonePlateModel(int plateIndex) const
{
  if (!model_ || !m_plateList || plateIndex < 0 ||
      plateIndex >= m_plateList->plateCount())
    return {};

  const OWzx::PartPlate *plate = m_plateList->plate(plateIndex);
  // The object-level visibility mirror describes instance zero, which can
  // be disabled or reside on another bed. Check the actual plate members.
  QSet<int> allowedObjectIndices;
  for (const auto &[oi, ii] : plate->objToInstanceSet())
    if (instancePrintable(oi, ii))
      allowedObjectIndices.insert(oi);

  // Record source object indices in cloned order so we can apply per-instance
  // plate membership filtering without erasing instances or disturbing ObjectIDs
  // (upstream PartPlate::update_print_volume_state, PartPlate.cpp:8708-8712).
  QVector<int> clonedSourceIndices;
  clonedSourceIndices.reserve(allowedObjectIndices.size());
  for (int i = 0; i < int(model_->objects.size()); ++i)
  {
    if (allowedObjectIndices.contains(i))
      clonedSourceIndices.append(i);
  }

  auto finalizeClone = [&](std::unique_ptr<Slic3r::Model> cloned) -> std::unique_ptr<Slic3r::Model> {
    if (!cloned)
      return {};
    // Upstream Plater.cpp:17495-17496: Print::apply reads curr_plate_index to
    // resolve plates_custom_gcodes and tool-change extruders for this plate.
    cloned->curr_plate_index = plateIndex;
    if (plate)
    {
      const int count = std::min(int(cloned->objects.size()), int(clonedSourceIndices.size()));
      for (int i = 0; i < count; ++i)
      {
        const int srcObjIdx = clonedSourceIndices[i];
        if (!plate->hasObject(srcObjIdx))
          continue;
        Slic3r::ModelObject *obj = cloned->objects[size_t(i)];
        if (!obj)
          continue;
        for (int instIdx = 0; instIdx < int(obj->instances.size()); ++instIdx)
        {
          if (Slic3r::ModelInstance *inst = obj->instances[size_t(instIdx)])
          {
            if (!plate->containsInstance(srcObjIdx, instIdx))
              inst->printable = false;
          }
        }
      }
    }
    return cloned;
  };

  // Phase B: avoid cloning objects that belong to other plates. ModelVolume
  // already stores its TriangleMesh inside std::shared_ptr<const TriangleMesh>,
  // so copying only the current plate's ModelObjects shares all mesh buffers
  // with O(1) refcount increments, preserves exact ObjectIDs for Print::apply
  // incremental diffing, and skips copying non-plate metadata/annotations.
  if (size_t(allowedObjectIndices.size()) == model_->objects.size())
    return finalizeClone(std::make_unique<Slic3r::Model>(*model_));

  // GUI-thread-only RAII filter guard: temporarily narrow model_->objects to
  // the current plate's printable objects during Slic3r::Model copy construction
  // so Model::assign_copy preserves exact ObjectIDs and m_model parent links
  // while touching zero objects from other plates.
  struct ScopedObjectListFilter
  {
    Slic3r::Model *model;
    Slic3r::ModelObjectPtrs saved;
    ScopedObjectListFilter(Slic3r::Model *m, const QSet<int> &allowed)
        : model(m), saved(std::move(m->objects))
    {
      model->objects.reserve(size_t(allowed.size()));
      for (int i = 0; i < int(saved.size()); ++i)
      {
        if (allowed.contains(i))
          model->objects.push_back(saved[size_t(i)]);
      }
    }
    ~ScopedObjectListFilter()
    {
      model->objects = std::move(saved);
    }
  };

  ScopedObjectListFilter guard(model_, allowedObjectIndices);
  return finalizeClone(std::make_unique<Slic3r::Model>(*model_));
}
