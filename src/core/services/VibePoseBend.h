#pragma once

#include <libslic3r/Point.hpp>
#include <Eigen/Geometry>
#include <optional>

namespace OWzx::PoseInternal {

// Local motion for a free hand whose upper arm shares a surface with the
// torso. The screw carries the wrist rigidly, the sleeve absorbs the bend.
// Coordinates and the measured wrist radius are in object space (mm).
class WristBend {
  using Point = Slic3r::Vec3d;
  using Rotation = Eigen::Quaterniond;

public:
  static std::optional<WristBend> make(const Point &front, const Point &back,
                                       const Point &goal, const Rotation &motion);
  double weight(const Point &p) const;
  Point move(const Point &p) const;
  bool transport(const Point &p, Rotation &rotation) const;
  double radius() const { return thickness; }

private:
  double field(const Point &p, Point *gradient) const;
  Point center, axis, radial, tangent;
  double angle, advance, orbit, thickness, span, lead;
};
}
