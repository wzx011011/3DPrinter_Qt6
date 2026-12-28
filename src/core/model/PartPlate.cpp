// PartPlate implementation.
// Source truth: third_party/OrcaSlicer/src/slic3r/GUI/PartPlate.hpp:77-557.
// Most accessors are inline in the header (pure value object); only the
// derived membership query, the legacy filament-map migration predicate and
// the print-volume geometry need a definition file.

#include "PartPlate.h"

#include <cmath>

namespace OWzx {

namespace {
// Upstream BuildVolume::BedEpsilon (GUI/BuildVolume.hpp:90) = 3 * EPSILON
// (libslic3r.h:52, EPSILON = 1e-4). Mirrored locally because BuildVolume.hpp
// is a GUI-layer header the core model must not include.
constexpr double kBedEpsilon = 3.0 * 1e-4;
}  // namespace

PlateSpiralMode PartPlate::spiralModeFromConfig(const Slic3r::DynamicPrintConfig &config)
{
  const auto *option = config.option<Slic3r::ConfigOptionBool>("spiral_mode");
  if (!option)
    return PlateSpiralMode::Default;
  return option->value ? PlateSpiralMode::On : PlateSpiralMode::Off;
}

void PartPlate::setSpiralMode(int mode)
{
  if (mode == int(PlateSpiralMode::Default))
    m_config.erase("spiral_mode");
  else if (mode == int(PlateSpiralMode::On) || mode == int(PlateSpiralMode::Off))
    m_config.option<Slic3r::ConfigOptionBool>("spiral_mode", true)->value = mode == int(PlateSpiralMode::On);
}

bool PartPlate::hasObject(int objIdx) const {
  // An object is on this plate if ANY of its instances is in the membership set.
  // The set is keyed by (objectIndex, instanceIndex) pairs.
  for (const auto& pair : m_obj_to_instance_set) {
    if (pair.first == objIdx) {
      return true;
    }
  }
  return false;
}


const Slic3r::BoundingBoxf3& PartPlate::boundingBox() const {
  // Lazy rebuild mirrors upstream calc_bounding_boxes (PartPlate.cpp:349-356):
  // the box merges the shape points at z=0. Without a custom shape the plate
  // prints on the default rectangle centered on the plate origin (upstream
  // set_shape translates the centered bed shape by the plate grid position,
  // PartPlate.cpp:2609-2611, so the origin is the plate center).
  if (m_bounding_box_dirty) {
    m_bounding_box = Slic3r::BoundingBoxf3();
    if (!m_shape.empty()) {
      for (const Slic3r::Vec2d& p : m_shape) {
        m_bounding_box.merge(Slic3r::Vec3d(p(0), p(1), 0.0));
      }
    } else {
      const double hw = 0.5 * static_cast<double>(m_width);
      const double hd = 0.5 * static_cast<double>(m_depth);
      m_bounding_box.merge(m_origin + Slic3r::Vec3d(-hw, -hd, 0.0));
      m_bounding_box.merge(m_origin + Slic3r::Vec3d(hw, -hd, 0.0));
      m_bounding_box.merge(m_origin + Slic3r::Vec3d(hw, hd, 0.0));
      m_bounding_box.merge(m_origin + Slic3r::Vec3d(-hw, hd, 0.0));
    }
    m_bounding_box_dirty = false;
  }
  return m_bounding_box;
}

bool PartPlate::contains(const Slic3r::BoundingBoxf3& box) const {
  // Upstream PartPlate::contains(const BoundingBoxf3&) (PartPlate.cpp:2704-
  // 2714): full containment in the print volume; objects may protrude below
  // the bed (min z -> -1e10) up to +1e3, and the footprint is widened by
  // BedEpsilon on X/Y.
  Slic3r::BoundingBoxf3 print_volume(
      Slic3r::Vec3d(boundingBox().min(0), boundingBox().min(1), 0.0),
      Slic3r::Vec3d(boundingBox().max(0), boundingBox().max(1), 1e3));
  print_volume.min(2) = -1e10;
  print_volume.min(0) -= kBedEpsilon;
  print_volume.min(1) -= kBedEpsilon;
  print_volume.max(0) += kBedEpsilon;
  print_volume.max(1) += kBedEpsilon;
  return print_volume.contains(box);
}

bool PartPlate::intersects(const Slic3r::BoundingBoxf3& box) const {
  // Upstream PartPlate::intersects(const BoundingBoxf3&) (PartPlate.cpp:2716-
  // 2725): the same print volume with an overlap test.
  Slic3r::BoundingBoxf3 print_volume(
      Slic3r::Vec3d(boundingBox().min(0), boundingBox().min(1), 0.0),
      Slic3r::Vec3d(boundingBox().max(0), boundingBox().max(1), 1e3));
  print_volume.min(2) = -1e10;
  print_volume.min(0) -= kBedEpsilon;
  print_volume.min(1) -= kBedEpsilon;
  print_volume.max(0) += kBedEpsilon;
  print_volume.max(1) += kBedEpsilon;
  return print_volume.intersects(box);
}

std::pair<int, int> PartPlate::findInstance(
    const Slic3r::Vec3d& point,
    const std::function<Slic3r::BoundingBoxf3(int objectIndex,
                                              int instanceIndex)>& instanceBounds)
    const {
  if (!instanceBounds) return {-1, -1};
  for (const auto& key : m_obj_to_instance_set) {
    const Slic3r::BoundingBoxf3 box = instanceBounds(key.first, key.second);
    if (box.defined && box.contains(point)) return key;
  }
  return {-1, -1};
}


FilamentMapMode migrateLegacyFilamentMapMode(int legacyRawInt) {
  // Phase 111 (FMAP-04 / Phase 107 REVIEW R-01): the FM-03 legacy raw-int ->
  // widened-enum migration predicate. Factored out of ProjectService's two
  // read sites (loadFile ~646, loadProject ~5526) so the legacy branch is unit-
  // testable in isolation -- R-01 observed the round-trip test always took the
  // trusted coEnum branch (the write side produces typed values), so the legacy
  // discriminator (the actual headline FMAP-02 fix) had NO runtime coverage.
  //
  // Pre-v4.5 Qt6 files wrote filament_map_mode as a raw int (0=Auto, 1=Manual)
  // via the old 2-value enum. After the Phase 107 widening, raw 1 MUST map to
  // fmmManual (2) -- NOT the new fmmAutoForMatch (1) -- so a pre-v4.5 "Manual"
  // plate stays Manual after reload. See PartPlate.h for the contract.
  if (legacyRawInt == 0)
    return FilamentMapMode::fmmAutoForFlush;
  if (legacyRawInt == 1)
    return FilamentMapMode::fmmManual;
  return FilamentMapMode::fmmDefault;
}

// ── Per-filament nozzle/volume maps (multi-nozzle batch A) ─────────────────
// Upstream truth: PartPlate.cpp:5861-5896 (get/set accessors, m_config
// storage), :397-408 (get_real_filament_volume_maps), :5917-5931
// (set_filament_count), :5936-5961 (on_filament_added), :5970-5992
// (on_filament_deleted). Every helper below mirrors the upstream body it
// cites; the upstream m_config.option<ConfigOptionInts>(key, true) pattern is
// kept verbatim so the created option carries the def-registered coInts type.

std::vector<int> PartPlate::filamentNozzleMap() const {
  static const std::string kKey = "filament_nozzle_map";
  if (m_config.has(kKey))
    return m_config.option<Slic3r::ConfigOptionInts>(kKey)->values;
  return {};
}

void PartPlate::setFilamentNozzleMap(const std::vector<int>& maps) {
  m_config.option<Slic3r::ConfigOptionInts>("filament_nozzle_map", true)->values = maps;
}

void PartPlate::clearFilamentNozzleMap() {
  if (m_config.has("filament_nozzle_map"))
    m_config.erase("filament_nozzle_map");
}

std::vector<int> PartPlate::filamentVolumeMap() const {
  static const std::string kKey = "filament_volume_map";
  if (m_config.has(kKey))
    return m_config.option<Slic3r::ConfigOptionInts>(kKey)->values;
  return {};
}

void PartPlate::setFilamentVolumeMap(const std::vector<int>& maps) {
  m_config.option<Slic3r::ConfigOptionInts>("filament_volume_map", true)->values = maps;
}

void PartPlate::clearFilamentVolumeMap() {
  if (m_config.has("filament_volume_map"))
    m_config.erase("filament_volume_map");
}

// ── IDEX/IQEX parallel print mode (multi-nozzle batch B) ───────────────────
// Upstream truth: PartPlate.cpp:457-505. get_imex_mode returns the plate's
// stored mode or kImexPrimaryMode when the key is absent/empty; set_imex_mode
// erases the key on Primary/empty (so the process preset's value survives the
// config merge) and stores a ConfigOptionString otherwise. reset_imex_mode is
// the unconditional erase. The engine's 3MF writer/reader handle both keys
// from/to plate->config (bbs_3mf.cpp:8517-8530 write, :4676-4683 read), so
// this storage round-trips without fork-side format work.
namespace {
constexpr const char *kImexParallelModeKey = "imex_parallel_mode";
constexpr const char *kImexHeadFilamentMapKey = "imex_head_filament_map";
// Upstream kImexPrimaryMode (IMEXHelpers.hpp:25).
constexpr const char *kImexPrimaryModeLocal = "primary";
}  // namespace

std::string PartPlate::imexMode() const {
  if (m_config.has(kImexParallelModeKey)) {
    const auto *opt = m_config.option<Slic3r::ConfigOptionString>(kImexParallelModeKey);
    if (opt && !opt->value.empty())
      return opt->value;
  }
  return kImexPrimaryModeLocal;
}

void PartPlate::setImexMode(const std::string &mode) {
  if (mode.empty() || mode == kImexPrimaryModeLocal) {
    if (m_config.has(kImexParallelModeKey))
      m_config.erase(kImexParallelModeKey);
  } else {
    m_config.set_key_value(kImexParallelModeKey,
                           new Slic3r::ConfigOptionString(mode));
  }
}

void PartPlate::resetImexMode() {
  if (m_config.has(kImexParallelModeKey))
    m_config.erase(kImexParallelModeKey);
}

std::string PartPlate::imexHeadFilamentMap() const {
  if (m_config.has(kImexHeadFilamentMapKey)) {
    const auto *opt = m_config.option<Slic3r::ConfigOptionString>(kImexHeadFilamentMapKey);
    if (opt)
      return opt->value;
  }
  return {};
}

void PartPlate::setImexHeadFilamentMap(const std::string &map) {
  if (map.empty()) {
    if (m_config.has(kImexHeadFilamentMapKey))
      m_config.erase(kImexHeadFilamentMapKey);
  } else {
    m_config.set_key_value(kImexHeadFilamentMapKey,
                           new Slic3r::ConfigOptionString(map));
  }
}

std::vector<int> PartPlate::realFilamentVolumeMap(
    const Slic3r::DynamicConfig& globalConfig, bool* useGlobalParam) const {
  // Upstream PartPlate::get_real_filament_volume_maps (PartPlate.cpp:397-408):
  // plate map first; a set-but-EMPTY plate map still wins (the !maps.empty()
  // gate is on the RETURNED value, not on "the key exists").
  std::vector<int> maps = filamentVolumeMap();
  if (!maps.empty()) {
    if (useGlobalParam)
      *useGlobalParam = false;
    return maps;
  }
  const auto* globalMaps =
      globalConfig.option<Slic3r::ConfigOptionInts>("filament_volume_map");
  if (useGlobalParam)
    *useGlobalParam = true;
  return globalMaps ? globalMaps->values : std::vector<int>{};
}

void PartPlate::resizeFilamentMaps(int filamentCount) {
  // Upstream PartPlate::set_filament_count (PartPlate.cpp:5917-5931). Only
  // keys that exist are resized; fill values mirror upstream exactly.
  if (filamentCount < 0)
    return;
  if (m_config.has("filament_map")) {
    auto& maps = m_config.option<Slic3r::ConfigOptionInts>("filament_map")->values;
    maps.resize(size_t(filamentCount), 1);
  }
  if (m_config.has("filament_nozzle_map")) {
    auto& maps = m_config.option<Slic3r::ConfigOptionInts>("filament_nozzle_map")->values;
    maps.resize(size_t(filamentCount), 0);
  }
  if (m_config.has("filament_volume_map")) {
    auto& maps = m_config.option<Slic3r::ConfigOptionInts>("filament_volume_map")->values;
    maps.resize(size_t(filamentCount),
                static_cast<int>(Slic3r::NozzleVolumeType::nvtStandard));
  }
}

void PartPlate::eraseFilamentSlot(int filamentId) {
  // Upstream PartPlate::on_filament_deleted (PartPlate.cpp:5970-5992): erase
  // at the 0-based filament id, guarded per map (the upstream guard exists
  // because the per-plate maps can be out of sync with the global filament
  // count; erasing at/past end() is an out-of-bounds memmove).
  if (filamentId < 0)
    return;
  if (m_config.has("filament_map")) {
    auto& maps = m_config.option<Slic3r::ConfigOptionInts>("filament_map")->values;
    if (filamentId < int(maps.size()))
      maps.erase(maps.begin() + filamentId);
  }
  if (m_config.has("filament_nozzle_map")) {
    auto& maps = m_config.option<Slic3r::ConfigOptionInts>("filament_nozzle_map")->values;
    if (filamentId < int(maps.size()))
      maps.erase(maps.begin() + filamentId);
  }
  if (m_config.has("filament_volume_map")) {
    auto& maps = m_config.option<Slic3r::ConfigOptionInts>("filament_volume_map")->values;
    if (filamentId < int(maps.size()))
      maps.erase(maps.begin() + filamentId);
  }
}

void PartPlate::appendFilamentSlot(int newVolumeType) {
  // Upstream PartPlate::on_filament_added (PartPlate.cpp:5936-5961). The
  // upstream never stores the Hybrid marker as a per-filament volume value:
  // on a Hybrid extruder each filament still prints with a concrete flow, so
  // a Hybrid seed falls back to Standard (PartPlate.cpp:5952-5955).
  if (newVolumeType == static_cast<int>(Slic3r::NozzleVolumeType::nvtHybrid))
    newVolumeType = static_cast<int>(Slic3r::NozzleVolumeType::nvtStandard);
  if (m_config.has("filament_map")) {
    m_config.option<Slic3r::ConfigOptionInts>("filament_map")->values.push_back(1);
  }
  if (m_config.has("filament_nozzle_map")) {
    m_config.option<Slic3r::ConfigOptionInts>("filament_nozzle_map")->values.push_back(0);
  }
  if (m_config.has("filament_volume_map")) {
    m_config.option<Slic3r::ConfigOptionInts>("filament_volume_map")->values.push_back(
        newVolumeType);
  }
}

}  // namespace OWzx
