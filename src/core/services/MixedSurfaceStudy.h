#pragma once

#include <QList>
#include <memory>
#include <array>

namespace Slic3r {
class Model;
class ModelVolume;
class TriangleMesh;
class TriangleSelector;
}
namespace OWzx::MixedSurface {
// Slot numbers in paint and recipes are one-based. Slot zero leaves the
// volume's virtual recipe in charge of the Z stack.
struct Recipe {
  int slot;
  QList<int> tools, weights;
  double nozzle, height;
};
struct Surface {
  std::shared_ptr<const Slic3r::TriangleMesh> mesh;
  std::array<double,9> matrix{};
  bool operator==(const Surface &other) const { return mesh == other.mesh && matrix == other.matrix; }
};
Surface capture(const Slic3r::ModelVolume &part, const Recipe &recipe);
struct Plan {
  std::unique_ptr<Slic3r::TriangleSelector> paint;
  double pitch = 0, areaXY = 0, areaZ = 0;
  int cycles = 0;
};
Plan plan(const Surface &input, const Recipe &recipe);
Plan plan(const Slic3r::ModelVolume &part, const Recipe &recipe);
std::unique_ptr<Slic3r::Model> coupon(const Recipe &recipe, bool hybrid);
}
