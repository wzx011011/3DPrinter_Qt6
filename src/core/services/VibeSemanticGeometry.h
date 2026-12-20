#pragma once

#include "core/services/VibeSegmentation.h"
#include <libslic3r/TriangleMesh.hpp>

namespace OWzx {
// Kept opaque to view models. The immutable retained mesh and joints refer to
// exactly the source frame for which the visible masks were approved.
struct SemanticGeometry {
  struct Joint {
    Slic3r::Vec3f point, direction;
    float radius;
  };
  PartFrame source;
  Slic3r::TriangleMesh body;
  Slic3r::Vec3f center;
  std::vector<Joint> joints;
  std::vector<Slic3r::Vec3f> protectedPoints;
};

}
