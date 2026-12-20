#include "core/services/ProjectService.h"

#include <libslic3r/Model.hpp>

#include <cstring>
#include <optional>
#include <utility>

// The comparison is local to a document. Runtime selection, preview state,
// allocation addresses and edit timestamps are not document values.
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

void mixBytes(quint64 &h, const void *data, size_t size)
{
  fnvMix(h, size);
  const auto *bytes = static_cast<const unsigned char *>(data);
  while (size >= sizeof(quint64))
  {
    quint64 word;
    std::memcpy(&word, bytes, sizeof(word));
    fnvMix(h, word);
    bytes += sizeof(word);
    size -= sizeof(word);
  }
  for (size_t i = 0; i < size; ++i)
    fnvMix(h, bytes[i]);
}

void mixString(quint64 &h, const std::string &str)
{
  fnvMix(h, str.size());
  for (unsigned char c : str)
    fnvMix(h, c);
}

template<class Config>
void mixConfig(quint64 &h, const Config &cfg)
{
  const auto keys = cfg.keys();
  fnvMix(h, keys.size());
  for (const std::string &key : keys)
  {
    mixString(h, key);
    if (const auto *opt = cfg.option(key))
      mixString(h, opt->serialize());
  }
}

// Only document settings belong here. Selection, bed geometry, derived
// membership, thumbnails and slice status must not make a project dirty.
quint64 plateSettings(const OWzx::PartPlate &plate)
{
  quint64 h = kFnvOffsetBasis;
  const auto mixOrder = [&h](const std::vector<int> &order) {
    fnvMix(h, order.size());
    for (int value : order)
      fnvMix(h, value);
  };
  mixString(h, plate.name());
  fnvMix(h, plate.isLocked());
  fnvMix(h, plate.isPrintable());
  fnvMix(h, plate.bedType());
  fnvMix(h, plate.printSequence());
  fnvMix(h, plate.spiralMode());
  fnvMix(h, plate.firstLayerSeqChoice());
  mixOrder(plate.firstLayerSeqOrder());
  fnvMix(h, plate.otherLayersSeqChoice());
  fnvMix(h, plate.otherLayersSeqEntries().size());
  for (const auto &entry : plate.otherLayersSeqEntries())
  {
    fnvMix(h, entry.beginLayer);
    fnvMix(h, entry.endLayer);
    mixOrder(entry.extruderOrder);
  }
  fnvMix(h, quint64(plate.filamentMapMode()));
  mixOrder(plate.filamentMaps());
  // Includes nozzle/volume maps and IDEX settings stored only in config.
  mixConfig(h, plate.config());
  return h;
}

std::optional<quint64> plateMetadataFingerprint(const OWzx::PartPlateList *plates)
{
  if (!plates || plates->plateCount() == 0)
    return std::nullopt;
  static const quint64 pristine = plateSettings(OWzx::PartPlate{0});
  quint64 h = kFnvOffsetBasis;
  fnvMix(h, plates->plateCount());
  for (int i = 0; i < plates->plateCount(); ++i)
  {
    const auto settings = plateSettings(*plates->plate(i));
    if (plates->plateCount() == 1 && settings == pristine)
      return std::nullopt;
    fnvMix(h, settings);
  }
  return h;
}

void mixPlateCodes(quint64 &h, const Slic3r::Model &model)
{
  // The BBS archive addresses instructions by plate position. Selection
  // (curr_plate_index) is independent of these ordered, per-plate lists.
  size_t populated = 0;
  for (const auto &[plate, info] : model.plates_custom_gcodes)
  {
    if (info.gcodes.empty())
      continue; // Removing the last tick is equivalent to an untouched plate.
    ++populated;
    fnvMix(h, plate);
    fnvMix(h, info.mode);
    fnvMix(h, info.gcodes.size());
    for (const auto &item : info.gcodes)
    {
      fnvMixDouble(h, item.print_z);
      fnvMix(h, item.type);
      fnvMix(h, item.extruder);
      mixString(h, item.color);
      mixString(h, item.extra);
    }
  }
  if (populated)
    fnvMix(h, populated);
}

// Stream the fields of texture_displacement_layers_to_json directly. A UV
// chart may contain a large override table; materializing a JSON tree and
// dumping it on every stroke would copy and format the entire table.
// The exporter regenerates path_in_3mf. preview_adjust is session-only.
void mixTextureLayer(quint64 &h, const Slic3r::TextureDisplacementLayer &layer)
{
  fnvMix(h, layer.slot);
  mixString(h, layer.name);
  mixString(h, layer.path);
  fnvMixDouble(h, layer.depth_mm);
  fnvMixDouble(h, layer.tiling_scale);
  fnvMixDouble(h, layer.rotation_deg);
  fnvMixDouble(h, layer.offset.x());
  fnvMixDouble(h, layer.offset.y());
  fnvMix(h, layer.invert);
  fnvMixDouble(h, layer.midlevel);
  fnvMixDouble(h, layer.smoothing);
  fnvMix(h, layer.edge_smoothing);
  fnvMixDouble(h, layer.edge_smoothing_amount);
  fnvMix(h, layer.auto_connect_islands);
  fnvMix(h, layer.tile_enabled);
  fnvMix(h, quint64(layer.tile_method));
  fnvMix(h, quint64(layer.projection_method));
  fnvMix(h, quint64(layer.blend_mode));
  fnvMix(h, layer.color_enabled);
  fnvMixDouble(h, layer.lscm_seam_angle_deg);
  fnvMixDouble(h, layer.island_padding_mm);
  for (int i = 0; i < 3; ++i)
  {
    fnvMixDouble(h, layer.view_project_right[i]);
    fnvMixDouble(h, layer.view_project_up[i]);
  }
  fnvMix(h, layer.view_project_projective);
  for (float value : layer.view_project_matrix)
    fnvMixDouble(h, value);
  fnvMix(h, layer.lscm_seam_edges.size());
  for (const auto &[a, b] : layer.lscm_seam_edges)
  {
    fnvMix(h, a);
    fnvMix(h, b);
  }
  fnvMix(h, layer.islands.size());
  for (const auto &island : layer.islands)
  {
    fnvMixDouble(h, island.offset.x());
    fnvMixDouble(h, island.offset.y());
    fnvMixDouble(h, island.rotation_deg);
    fnvMixDouble(h, island.scale);
  }
  fnvMix(h, layer.island_groups.size());
  for (int group : layer.island_groups)
    fnvMix(h, group);
  fnvMix(h, layer.lscm_uv_overrides.size());
  for (const auto &[key, uv] : layer.lscm_uv_overrides)
  {
    fnvMix(h, key);
    fnvMixDouble(h, uv.x());
    fnvMixDouble(h, uv.y());
  }
}

quint64 facetDigest(const Slic3r::FacetsAnnotation &ann)
{
  quint64 h = kFnvOffsetBasis;
  const auto &data = ann.get_data();
  fnvMix(h, data.triangles_to_split.size());
  for (const auto &t : data.triangles_to_split)
  {
    fnvMix(h, t.triangle_idx);
    fnvMix(h, t.bitstream_start_idx);
  }
  // used_states is derived and may still hold stale values after reset().
  fnvMix(h, data.bitstream.size());
  quint64 word = 0;
  int bits = 0;
  for (bool b : data.bitstream)
  {
    if (b)
      word |= quint64(1) << bits;
    if (++bits == 64)
    {
      fnvMix(h, word);
      word = 0;
      bits = 0;
    }
  }
  if (bits > 0)
    fnvMix(h, word);
  return h;
}

}  // namespace

// Owned by one ProjectService. Revisions are cache invalidators only. A
// restored annotation gets a fresh timestamp but hashes to the same value.
// Mesh and PNG data are replaced wholesale (ModelVolume::set_mesh and
// TextureDisplacement.cpp's decoded texture cache use the same contract).
// Weak ownership prevents both pointer reuse hits and retaining deleted data.
struct ProjectService::FingerprintCache
{
  struct Revision {
    quint64 timestamp = 0;
    size_t triangles = 0;
    quint64 digest = 0;
    bool seen = false;
  };
  struct Allocation {
    std::weak_ptr<const void> owner;
    quint64 digest = 0;
    bool seen = false;
  };
  QHash<quint64, Revision> revisions;
  QHash<const void *, Allocation> allocations;

  template<class T, class Digest>
  quint64 versioned(const T &value, Digest compute, size_t triangles = 0)
  {
    if (value.empty())
      return 0;
    const auto timestamp = quint64(value.timestamp());
    if (!value.id().valid() || !timestamp)
      return compute(value);
    auto &entry = revisions[quint64(value.id().id)];
    if (entry.timestamp != timestamp || entry.triangles != triangles)
    {
      entry.digest = compute(value);
      entry.timestamp = timestamp;
      entry.triangles = triangles;
    }
    entry.seen = true;
    return entry.digest;
  }

  template<class T, class Digest>
  quint64 immutable(const std::shared_ptr<T> &ptr, Digest compute)
  {
    if (!ptr)
      return 0;
    auto &entry = allocations[ptr.get()];
    if (entry.owner.expired())
    {
      entry.owner = ptr;
      entry.digest = compute(*ptr);
    }
    entry.seen = true;
    return entry.digest;
  }

  void prune()
  {
    const auto unseen = [](auto it) { return !std::exchange(it.value().seen, false); };
    revisions.removeIf(unseen);
    allocations.removeIf(unseen);
  }

  void mixVolume(quint64 &h, const Slic3r::ModelVolume &vol)
  {
    // set_triangle_from_string() can append a mapping without touch().
    const auto mixFacets = [&](const Slic3r::FacetsAnnotation &annotation) {
      fnvMix(h, versioned(annotation, facetDigest, annotation.get_data().triangles_to_split.size()));
    };
    mixFacets(vol.supported_facets);
    mixFacets(vol.seam_facets);
    mixFacets(vol.mmu_segmentation_facets);
    mixFacets(vol.fuzzy_skin_facets);
    for (size_t slot = 0; slot < Slic3r::TEXTURE_DISPLACEMENT_MAX_LAYERS; ++slot)
      mixFacets(vol.texture_displacement_facet(int(slot)));

    // Match add_texture_displacement: options require a nonempty stack.
    const auto &layers = vol.texture_displacement_layers;
    fnvMix(h, layers.size());
    if (!layers.empty())
    {
      // The engine serializes these scalar options in the same order for
      // undo. serialize() is non-const because the reader also uses it.
      auto options = vol.texture_displacement_options;
      auto fields = [&h](auto... values) { (fnvMixDouble(h, double(values)), ...); };
      options.serialize(fields);
      for (const auto &layer : layers)
      {
        mixTextureLayer(h, layer);
        fnvMix(h, immutable(layer.image_data, [](const auto &image) {
          quint64 digest = kFnvOffsetBasis;
          mixBytes(digest, image.data(), image.size());
          return digest;
        }));
      }
    }
    fnvMix(h, immutable(vol.mesh_ptr(), [](const auto &mesh) {
      quint64 digest = kFnvOffsetBasis;
      const auto &its = mesh.its;
      mixBytes(digest, its.vertices.data(), its.vertices.size() * sizeof(its.vertices.front()));
      mixBytes(digest, its.indices.data(), its.indices.size() * sizeof(its.indices.front()));
      return digest;
    }));
  }
};

bool ProjectService::hasPlateEdits() const
{
  if (model_)
    for (const auto &[plate, info] : model_->plates_custom_gcodes)
      if (!info.gcodes.empty())
        return true;
  return (m_plateList && m_plateList->plateCount() > 1)
      || plateMetadataFingerprint(m_plateList.get()).has_value();
}

quint64 ProjectService::projectStateFingerprint() const
{
  quint64 h = kFnvOffsetBasis;
  if (const auto plates = plateMetadataFingerprint(m_plateList.get()))
    fnvMix(h, *plates);
  if (model_)
    mixPlateCodes(h, *model_);
  if (!model_ || model_->objects.empty())
  {
    m_fingerprintCache.reset();
    return h;
  }
  if (!m_fingerprintCache)
    m_fingerprintCache = std::make_shared<FingerprintCache>();
  auto &cache = *m_fingerprintCache;

  quint64 effectiveObjects = 0;
  for (const Slic3r::ModelObject *obj : model_->objects)
    if (obj && !obj->volumes.empty())
      ++effectiveObjects;
  if (effectiveObjects)
    fnvMix(h, effectiveObjects);

  for (size_t index = 0; index < model_->objects.size(); ++index)
  {
    const auto *obj = model_->objects[index];
    if (!obj || obj->volumes.empty())
      continue;  // scaffold default object: carries no sliceable state
    // Undo may revive an object under a fresh live ID to reject stale jobs.
    fnvMix(h, undoObjectId(int(index)));
    mixString(h, obj->name);
    fnvMix(h, quint64(obj->volumes.size()));
    fnvMix(h, quint64(obj->instances.size()));
    fnvMix(h, quint64(obj->printable ? 1 : 0));
    fnvMix(h, quint64(obj->auto_drop));
    mixConfig(h, obj->config);
    fnvMix(h, cache.versioned(obj->layer_height_profile, [](const auto &profile) {
      quint64 digest = kFnvOffsetBasis;
      const auto data = profile.get();
      mixBytes(digest, data.data(), data.size() * sizeof(data.front()));
      return digest;
    }));
    fnvMix(h, quint64(obj->layer_config_ranges.size()));
    for (const auto &range : obj->layer_config_ranges)
    {
      fnvMixDouble(h, double(range.first.first));
      fnvMixDouble(h, double(range.first.second));
      mixConfig(h, range.second);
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
      mixString(h, vol->name);
      fnvMix(h, quint64(int(vol->type())));
      if (vol->is_model_part())
        fnvMix(h, vol->source.preserve_local_frame);
      fnvMix(h, quint64(vol->extruder_id()));
      mixConfig(h, vol->config);
      cache.mixVolume(h, *vol);
      const Slic3r::Transform3d vm = vol->get_transformation().get_matrix();
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
          fnvMixDouble(h, vm(r, c));
    }
    for (auto *inst : obj->instances)
    {
      if (!inst)
        continue;
      const Slic3r::Transform3d m = inst->get_transformation().get_matrix();
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
          fnvMixDouble(h, m(r, c));
      fnvMix(h, quint64(inst->printable ? 1 : 0));
      // The 3MF <assemble> block exists only for explicitly placed instances.
      // A missing pose follows the print transform, even if a previous pose
      // happens to have identical coordinates. Explosion is a view setting.
      const bool assembled = inst->is_assemble_initialized();
      fnvMix(h, assembled);
      if (assembled)
      {
        const auto &pose = inst->get_assemble_transformation().get_matrix();
        const auto offset = inst->get_offset_to_assembly();
        for (int r = 0; r < 3; ++r)
        {
          for (int c = 0; c < 4; ++c)
            fnvMixDouble(h, pose(r, c));
          fnvMixDouble(h, offset(r));
        }
      }
    }
  }
  cache.prune();
  return h;
}
