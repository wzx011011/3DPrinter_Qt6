#pragma once

#include <cmath>

namespace OWzx {

// Maximum number of plates, mirroring upstream MAX_PLATE_COUNT (PartPlate.hpp:36).
inline constexpr int kMaxPlateCount = 36;

// Compute the grid column count for a given plate count.
// Source truth: third_party/OrcaSlicer/src/slic3r/GUI/PartPlate.hpp:38-50.
inline int compute_colum_count(int count)
{
  const float value = std::sqrt(static_cast<float>(count));
  const float round_value = std::round(value);
  return (value > round_value) ? static_cast<int>(round_value) + 1
                               : static_cast<int>(round_value);
}

// Single source of the plate-grid layout formula shared by PartPlateList
// and PrepareSceneData without pulling libslic3r into pure-geometry tests.
namespace PartPlateGridLayout {

inline constexpr double kLogicalPartPlateGap = 1.0 / 5.0;

inline double strideX(double plateWidthMm)
{
  return plateWidthMm * (1.0 + kLogicalPartPlateGap);
}

inline double strideY(double plateDepthMm)
{
  return plateDepthMm * (1.0 + kLogicalPartPlateGap);
}

// Upstream compute_shape_position (PartPlate.cpp:3206): plate index ->
// (col * strideX, -row * strideY).
inline void gridOffset(int plateIndex, int plateCount,
                       double plateWidthMm, double plateDepthMm,
                       double *outOffsetX, double *outOffsetY)
{
  const int count = plateCount > 0 ? plateCount : 1;
  const int index = plateIndex > 0 ? plateIndex : 0;
  const int cols = compute_colum_count(count);
  const double sx = strideX(plateWidthMm);
  const double sy = strideY(plateDepthMm);
  if (outOffsetX)
    *outOffsetX = static_cast<double>(index % cols) * sx;
  if (outOffsetY)
    *outOffsetY = -static_cast<double>(index / cols) * sy;
}

}  // namespace PartPlateGridLayout

}  // namespace OWzx
