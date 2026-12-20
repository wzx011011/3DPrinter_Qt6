#pragma once

#include <array>
#include <cmath>
#include <map>
#include <cstddef>

namespace OWzx {

// Invert the exact float area used for each E move in GCodeProcessor::process_G1.
// Keep the accumulated volume and the subsequent division in double precision.
inline float processorFilamentArea(float diameter)
{
  const float radius = diameter * .5f;
  return 3.14159265358979323846f * (radius * radius);
}

// The processor reports mm³ for *all* five maps. Its total already contains
// both the tower and the flush. Neither is an increment to that total.
struct FilamentUse {
  double lengthMm = 0.;
  double grams = 0.;
  std::array<double, 4> splitMm{}; // model, supports, flush, tower
  std::array<double, 4> splitGrams{};
};

template<class Statistics, class Diameter, class Density>
std::map<size_t, FilamentUse> filamentLedger(const Statistics &stats,
                                            Diameter diameter, Density density)
{
  std::map<size_t, FilamentUse> rows;
  const auto add = [&](const auto &volumes, size_t category) {
    for (const auto &[id, volume] : volumes) {
      if (!(volume > 0.) || !std::isfinite(volume) || id >= 255)
        continue;
      auto &row = rows[id];
      const double area = processorFilamentArea(float(diameter(id)));
      const double grams = volume * density(id) / 1000.;
      if (!(area > 0.) || !std::isfinite(area) || !std::isfinite(grams) || grams < 0.)
        continue;
      if (category == row.splitMm.size()) {
        row.lengthMm = volume / area;
        row.grams = grams;
      } else {
        row.splitMm[category] = volume / area;
        row.splitGrams[category] = grams;
      }
    }
  };
  add(stats.model_volumes_per_extruder, 0);
  add(stats.support_volumes_per_extruder, 1);
  add(stats.flush_per_filament, 2);
  add(stats.wipe_tower_volumes_per_extruder, 3);
  add(stats.total_volumes_per_extruder, 4);
  for (auto &[id, row] : rows) {
    if (row.lengthMm > 0.)
      continue;
    for (size_t i = 0; i < row.splitMm.size(); ++i) {
      row.lengthMm += row.splitMm[i];
      row.grams += row.splitGrams[i];
    }
  }
  return rows;
}
}
