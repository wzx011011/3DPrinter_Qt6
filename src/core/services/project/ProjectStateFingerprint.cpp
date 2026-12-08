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
  // AU-dirty v2: value-based fingerprint (no timestamps — undo restores
  // values but not timestamps). Covers everything serialization carries:
  // object/volume names, config values (serialized), layer ranges, facet
  // annotation bitstreams (full), drain holes (full tuples), brim points,
  // instance/volume transforms, and mesh identity (counts + sampled
  // vertex/index bytes — full vertex hashing is slice-time cost, reserved
  // to plateGeometrySignature). A same-count mesh swap changes sampled
  // bytes and/or volume identity with overwhelming probability; all
  // in-app mesh replacements additionally mint new volume ids.
  if (!model_ || model_->objects.empty())
    return kFnvOffsetBasis;
  quint64 h = kFnvOffsetBasis;
  const auto mixString = [&h](const std::string &str) {
    fnvMix(h, quint64(str.size()));
    for (unsigned char c : str)
      fnvMix(h, quint64(c));
  };
  const auto mixConfig = [&h, &mixString](const auto &cfg) {
    fnvMix(h, quint64(cfg.keys().size()));
    for (const std::string &key : cfg.keys())
    {
      mixString(key);
      const Slic3r::ConfigOption *opt = cfg.option(key);
      if (!opt)
        continue;
      mixString(opt->serialize());
    }
  };
  const auto mixFacets = [&h](const Slic3r::FacetsAnnotation &ann) {
    fnvMix(h, quint64(ann.empty() ? 0 : 1));
    if (ann.empty())
      return;
    const auto &data = ann.get_data();
    fnvMix(h, quint64(data.triangles_to_split.size()));
    for (const auto &t : data.triangles_to_split)
    {
      fnvMix(h, quint64(t.triangle_idx));
      fnvMix(h, quint64(t.bitstream_start_idx));
    }
    // Full bitstream hash, packed 64 bits per mix.
    quint64 word = 0;
    int bits = 0;
    for (bool b : data.bitstream)
    {
      if (b)
        word |= (quint64(1) << bits);
      if (++bits == 64)
      {
        fnvMix(h, word);
        word = 0;
        bits = 0;
      }
    }
    if (bits > 0)
      fnvMix(h, word);
  };
  const auto mixMeshSample = [&h](const indexed_triangle_set &its) {
    fnvMix(h, quint64(its.vertices.size()));
    fnvMix(h, quint64(its.indices.size()));
    if (its.vertices.empty())
      return;
    const auto mixVert = [&h](const Slic3r::Vec3f &v) {
      fnvMixDouble(h, double(v.x()));
      fnvMixDouble(h, double(v.y()));
      fnvMixDouble(h, double(v.z()));
    };
    const size_t nv = its.vertices.size();
    const size_t head = std::min<size_t>(nv, 64);
    for (size_t i = 0; i < head; ++i)
      mixVert(its.vertices[i]);
    if (nv > 128)
    {
      const size_t mid = nv / 2;
      for (size_t i = mid; i < std::min(nv, mid + 64); ++i)
        mixVert(its.vertices[i]);
      for (size_t i = nv - 64; i < nv; ++i)
        mixVert(its.vertices[i]);
    }
    if (!its.indices.empty())
    {
      const size_t stride = std::max<size_t>(1, its.indices.size() / 4096);
      for (size_t i = 0; i < its.indices.size(); i += stride)
      {
        fnvMix(h, quint64(its.indices[i].x()));
        fnvMix(h, quint64(its.indices[i].y()));
        fnvMix(h, quint64(its.indices[i].z()));
      }
    }
  };

  quint64 effectiveObjects = 0;
  for (const Slic3r::ModelObject *obj : model_->objects)
    if (obj && !obj->volumes.empty())
      ++effectiveObjects;
  fnvMix(h, effectiveObjects);

  for (const Slic3r::ModelObject *obj : model_->objects)
  {
    if (!obj || obj->volumes.empty())
      continue;  // scaffold default object: carries no sliceable state
    fnvMix(h, quint64(obj->id().id));
    mixString(obj->name);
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
    for (const Slic3r::sla::DrainHole &dh : obj->sla_drain_holes)
    {
      fnvMixDouble(h, double(dh.pos.x()));
      fnvMixDouble(h, double(dh.pos.y()));
      fnvMixDouble(h, double(dh.pos.z()));
      fnvMixDouble(h, double(dh.normal.x()));
      fnvMixDouble(h, double(dh.normal.y()));
      fnvMixDouble(h, double(dh.normal.z()));
      fnvMixDouble(h, double(dh.radius));
      fnvMixDouble(h, double(dh.height));
    }
    for (const Slic3r::ModelVolume *vol : obj->volumes)
    {
      if (!vol)
        continue;
      fnvMix(h, quint64(vol->id().id));
      mixString(vol->name);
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
      mixMeshSample(vol->mesh().its);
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
