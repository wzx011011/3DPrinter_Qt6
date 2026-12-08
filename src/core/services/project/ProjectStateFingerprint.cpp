#include "core/services/ProjectService.h"

#include <libslic3r/Model.hpp>

#include <cstring>

// AU-dirty: light whole-project state fingerprint backing ProjectViewModel's
// derived dirty state. Extracted from ProjectModelStore.cpp (file-size
// gate); value-based (no timestamps) so undo to the saved state reproduces
// the saved fingerprint exactly. Empty/scaffold objects carry no weight.
namespace {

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

}  // namespace

quint64 ProjectService::projectStateFingerprint() const
{
  // AU-dirty: value-based fingerprint (no timestamps — undo restores values
  // but not timestamps, so timestamp mixing would never return to baseline).
  if (!model_ || model_->objects.empty())
    return kFnvOffsetBasis;
  quint64 h = kFnvOffsetBasis;
  {
    quint64 effectiveObjects = 0;
    for (const Slic3r::ModelObject *obj : model_->objects)
      if (obj && !obj->volumes.empty())
        ++effectiveObjects;
    fnvMix(h, effectiveObjects);
  }
  const auto mixConfig = [&h](const auto &cfg) {
    fnvMix(h, quint64(cfg.keys().size()));
    for (const std::string &key : cfg.keys())
    {
      for (unsigned char c : key)
        fnvMix(h, quint64(c));
      const Slic3r::ConfigOption *opt = cfg.option(key);
      if (!opt)
        continue;
      const std::string serialized = opt->serialize();
      fnvMix(h, quint64(serialized.size()));
      for (unsigned char c : serialized)
        fnvMix(h, quint64(c));
    }
  };
  const auto mixFacets = [&h](const Slic3r::FacetsAnnotation &ann) {
    fnvMix(h, quint64(ann.empty() ? 0 : 1));
    if (ann.empty())
      return;
    const auto &data = ann.get_data();
    fnvMix(h, quint64(data.triangles_to_split.size()));
    quint64 idSum = 0;
    for (const auto &t : data.triangles_to_split)
      idSum += quint64(t.triangle_idx) + 1;
    fnvMix(h, idSum);
    fnvMix(h, quint64(data.bitstream.size()));
    if (!data.bitstream.empty())
    {
      fnvMix(h, quint64(data.bitstream.front() ? 1 : 0));
      fnvMix(h, quint64(data.bitstream.back() ? 1 : 0));
    }
  };
  for (const Slic3r::ModelObject *obj : model_->objects)
  {
    if (!obj || obj->volumes.empty())
      continue;  // scaffold default object: carries no sliceable state
    fnvMix(h, quint64(obj->id().id));
    fnvMix(h, quint64(obj->volumes.size()));
    fnvMix(h, quint64(obj->instances.size()));
    fnvMix(h, quint64(obj->printable ? 1 : 0));
    mixConfig(obj->config);
    fnvMix(h, quint64(obj->layer_config_ranges.size()));
    for (const auto &range : obj->layer_config_ranges)
    {
      fnvMixDouble(h, double(range.first.first));
      fnvMixDouble(h, double(range.first.second));
      mixConfig(range.second);
    }
    fnvMix(h, quint64(obj->brim_points.size()));
    for (const Slic3r::BrimPoint &bp : obj->brim_points)
    {
      fnvMixDouble(h, double(bp.pos.x()));
      fnvMixDouble(h, double(bp.pos.y()));
      fnvMixDouble(h, double(bp.pos.z()));
      fnvMixDouble(h, double(bp.head_front_radius));
    }
    fnvMix(h, quint64(obj->sla_drain_holes.size()));
    for (const Slic3r::ModelVolume *vol : obj->volumes)
    {
      if (!vol)
        continue;
      fnvMix(h, quint64(vol->id().id));
      fnvMix(h, quint64(int(vol->type())));
      fnvMix(h, quint64(vol->extruder_id()));
      mixConfig(vol->config);
      mixFacets(vol->supported_facets);
      mixFacets(vol->seam_facets);
      mixFacets(vol->mmu_segmentation_facets);
      const Slic3r::Transform3d vm = vol->get_transformation().get_matrix();
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
          fnvMixDouble(h, vm(r, c));
      const auto &its = vol->mesh().its;
      fnvMix(h, quint64(its.vertices.size()));
      fnvMix(h, quint64(its.indices.size()));
    }
    for (const Slic3r::ModelInstance *inst : obj->instances)
    {
      if (!inst)
        continue;
      const Slic3r::Transform3d m = inst->get_transformation().get_matrix();
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
          fnvMixDouble(h, m(r, c));
      fnvMix(h, quint64(inst->printable ? 1 : 0));
    }
  }
  return h;
}
