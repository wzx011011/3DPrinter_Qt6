#include "core/services/ProjectService.h"

#include <libslic3r/Model.hpp>

#include <cstring>
#include <optional>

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

}  // namespace

bool ProjectService::hasPlateEdits() const
{
  return (m_plateList && m_plateList->plateCount() > 1)
      || plateMetadataFingerprint(m_plateList.get()).has_value();
}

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
  quint64 h = kFnvOffsetBasis;
  if (const auto plates = plateMetadataFingerprint(m_plateList.get()))
    fnvMix(h, *plates);
  if (!model_ || model_->objects.empty())
    return h;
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
  // AU-dirty review: full mesh-content digest with identity caching. A
  // sampled hash missed same-count interior edits (coordinator repro via
  // replaceVolume/set_mesh); hashing every vertex per dirty-check would
  // rescan multi-million-triangle meshes on each drag frame. The digest is
  // therefore cached per volume and recomputed only when the mesh
  // allocation itself changes (set_mesh always installs a fresh
  // TriangleMesh; the cache holds a shared_ptr so its address cannot be
  // recycled into a different mesh while cached).
  QSet<quint64> seenVolumes;
  const auto mixMeshDigest = [this, &seenVolumes](const Slic3r::ModelVolume *vol) -> quint64 {
    const std::shared_ptr<const Slic3r::TriangleMesh> meshPtr = vol->mesh_ptr();
    const indexed_triangle_set &its = meshPtr->its;
    const quint64 volId = quint64(vol->id().id);
    seenVolumes.insert(volId);
    const auto cached = m_meshDigestCache.constFind(volId);
    if (cached != m_meshDigestCache.constEnd() && cached->mesh.get() == meshPtr.get()
        && cached->mesh->its.vertices.size() == its.vertices.size()
        && cached->mesh->its.indices.size() == its.indices.size())
      return cached->digest;
    quint64 d = kFnvOffsetBasis;
    const auto mixBytes = [&d](const void *bytes, size_t count) {
      const unsigned char *p = static_cast<const unsigned char *>(bytes);
      size_t i = 0;
      for (; i + 8 <= count; i += 8)
      {
        quint64 word = 0;
        std::memcpy(&word, p + i, 8);
        d ^= word;
        d *= kFnvPrime;
      }
      for (; i < count; ++i)
      {
        d ^= quint64(p[i]);
        d *= kFnvPrime;
      }
    };
    fnvMix(d, quint64(its.vertices.size()));
    fnvMix(d, quint64(its.indices.size()));
    if (!its.vertices.empty())
      mixBytes(its.vertices.data(), its.vertices.size() * sizeof(its.vertices.front()));
    if (!its.indices.empty())
      mixBytes(its.indices.data(), its.indices.size() * sizeof(its.indices.front()));
    m_meshDigestCache.insert(volId, MeshDigestEntry{meshPtr, d});
    return d;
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
    mixString(h, obj->name);
    fnvMix(h, quint64(obj->volumes.size()));
    fnvMix(h, quint64(obj->instances.size()));
    fnvMix(h, quint64(obj->printable ? 1 : 0));
    fnvMix(h, quint64(obj->auto_drop));
    mixConfig(h, obj->config);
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
      fnvMix(h, quint64(vol->extruder_id()));
      mixConfig(h, vol->config);
      mixFacets(vol->supported_facets);
      mixFacets(vol->seam_facets);
      mixFacets(vol->mmu_segmentation_facets);
      const Slic3r::Transform3d vm = vol->get_transformation().get_matrix();
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
          fnvMixDouble(h, vm(r, c));
      fnvMix(h, mixMeshDigest(vol));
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
  for (auto it = m_meshDigestCache.begin(); it != m_meshDigestCache.end();)
  {
    if (!seenVolumes.contains(it.key()))
      it = m_meshDigestCache.erase(it);
    else
      ++it;
  }
  return h;
}
