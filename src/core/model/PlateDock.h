#pragma once

#include "PartPlateGridLayout.h"

namespace OWzx::PartPlateGridLayout {

// Unprintable parking slot (PartPlate.cpp:6069), in slic3r XY.
// A square grid grows a new column on the next plate addition.
struct PlateDock {
  int count;
  double width, depth;

  void origin(double &x, double &y) const
  {
    const int cols = compute_colum_count(count);
    if (cols * cols == count)
      gridOffset(count + cols - 1, count + 1, width, depth, &x, &y);
    else
      gridOffset(count, count, width, depth, &x, &y);
  }

  bool contains(double x, double y) const
  {
    if (count <= 0 || width <= 0 || depth <= 0) return false;
    double dx, dy;
    origin(dx, dy);
    return std::abs(x - dx - width * .5) <= strideX(width) * .5
        && std::abs(y - dy - depth * .5) <= strideY(depth) * .5;
  }

  // Call only for unassigned instances. A large part with its centre in
  // the dock can still straddle a real bed and must retain its warning.
  bool fullyParked(double minX, double minY, double maxX, double maxY,
                   double bedX, double bedY) const
  {
    if (!contains((minX + maxX) * .5, (minY + maxY) * .5)) return false;
    for (int p = 0; p < count; ++p) {
      double dx, dy;
      gridOffset(p, count, width, depth, &dx, &dy);
      if (maxX > bedX + dx && minX < bedX + dx + width &&
          maxY > bedY + dy && minY < bedY + dy + depth)
        return false;
    }
    return true;
  }
};

} // namespace OWzx::PartPlateGridLayout
