#pragma once

#include "core/services/VibePartEdit.h"

namespace OWzx {
struct ContactSamples {
  static constexpr int resolution = 144;
  struct Region {
    size_t sibling;
    Contact joint;
  };
  std::vector<Region> original, candidate;
  bool incomplete = false;
};
ContactSamples sampleContacts(const PartTarget &, const Slic3r::TriangleMesh &candidate);
}
