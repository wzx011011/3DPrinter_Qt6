#pragma once

#include <libslic3r/PrintConfig.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>
#include <stdexcept>

namespace OWzx
{
// PresetBundle::update_multi_material_filament_presets, for the final slice
// config. The caller supplies the slot count used by filament_colour.
inline void ensureFilamentFlushConfig(Slic3r::DynamicPrintConfig &config, int slotCount)
{
  if (slotCount <= 0)
    return;

  using Slic3r::ConfigOptionFloats;
  const auto count = static_cast<std::size_t>(slotCount);
  const auto *diameters = config.option<ConfigOptionFloats>("nozzle_diameter");
  const std::size_t heads = diameters && !diameters->values.empty() ? diameters->values.size() : 1;
  if (count > MAXIMUM_EXTRUDER_NUMBER || heads > MAXIMUM_EXTRUDER_NUMBER)
    throw std::invalid_argument("Too many filaments or nozzles for the flush matrix");
  auto &normal = config.option<ConfigOptionFloats>("flush_multiplier", true)->values;
  const std::size_t oldHeads = std::max<std::size_t>(1, normal.size());

  // GCode uses the active mode's multiplier length as the number of heads.
  // Preserve existing multipliers and use Orca's neutral factor for new heads.
  for (const char *key : {"flush_multiplier", "flush_multiplier_fast"})
  {
    auto &multipliers = config.option<ConfigOptionFloats>(key, true)->values;
    if (multipliers.empty())
      multipliers = Slic3r::print_config_def.get(key)->get_default_value<ConfigOptionFloats>()->values;
    multipliers.resize(heads, 1.0);
  }

  auto &volumes = config.option<ConfigOptionFloats>("flush_volumes_vector", true)->values;
  const auto &defaults = Slic3r::print_config_def.get("flush_volumes_vector")
                             ->get_default_value<ConfigOptionFloats>()->values;
  const auto previousSize = volumes.size();
  volumes.resize(2 * count);
  for (std::size_t i = previousSize; i < volumes.size(); ++i)
    volumes[i] = i < 2 ? defaults[i] : volumes[i % 2];

  // A missing matrix must be derived from the actual load/unload volumes.
  // Creating the option first would introduce PrintConfig's four-slot matrix.
  auto *matrix = config.option<ConfigOptionFloats>("flush_volumes_matrix");
  const auto stride = count * count;
  if (matrix && matrix->values.size() == stride * heads)
    return;

  const auto oldSize = matrix ? matrix->values.size() : 0;
  const auto oldCount = static_cast<std::size_t>(std::sqrt(oldSize / oldHeads));
  const auto oldStride = oldCount * oldCount;
  const bool validLayout = oldStride * oldHeads == oldSize;
  std::vector<double> result(stride * heads);
  for (std::size_t head = 0; head < heads; ++head)
    for (std::size_t from = 0; from < count; ++from)
      for (std::size_t to = 0; to < count; ++to)
      {
        const bool keep = validLayout && head < oldHeads && from < oldCount && to < oldCount;
        result[head * stride + from * count + to] =
            keep ? matrix->values[head * oldStride + from * oldCount + to]
                 : (from == to ? 0.0 : volumes[2 * from] + volumes[2 * to + 1]);
      }
  if (!matrix)
    matrix = config.option<ConfigOptionFloats>("flush_volumes_matrix", true);
  matrix->values.swap(result);
}
} // namespace OWzx
