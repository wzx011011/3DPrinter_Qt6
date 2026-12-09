#include "core/services/project/PrimitiveGeometry.h"

#include <algorithm>
#include <cmath>

namespace OWzx::Primitives {

namespace {
// Reference side length shared by both creation entry points. Upstream asks
// the size dialog for a bed-proportional side
// (get_size_proportional_to_max_bed_size(0.1)); porting that dialog is a
// separate alignment task, so until it lands every primitive uses the
// established 20 mm reference side and the upstream per-type proportions
// (torus 0.75/0.25 side split, disc height 0.2 mm).
constexpr double kDefaultSideMm = 20.0;
// Upstream Disc default height (GUI_ObjectList.cpp:2519: {_L("Height"), 0.2}).
constexpr double kDefaultDiscHeightMm = 0.2;
} // namespace

const char *displayName(int type)
{
    switch (type)
    {
    case int(Type::Cube): return "Cube";
    case int(Type::Sphere): return "Sphere";
    case int(Type::Cylinder): return "Cylinder";
    case int(Type::Cone): return "Cone";
    case int(Type::Torus): return "Torus";
    case int(Type::Disc): return "Disc";
    default: return nullptr;
    }
}

double angleStepForRadius(double radius)
{
    const double step = 2.0 * std::acos(1.0 - std::min(1.0, 0.002 / radius));
    return std::clamp(step, 2.0 * M_PI / 720.0, 2.0 * M_PI / 16.0);
}

indexed_triangle_set makeIndexedMesh(int type)
{
    const double radius = 0.5 * kDefaultSideMm;
    switch (type)
    {
    case int(Type::Cube):
        return Slic3r::its_make_cube(kDefaultSideMm, kDefaultSideMm, kDefaultSideMm);
    case int(Type::Sphere):
        return Slic3r::its_make_sphere(radius, angleStepForRadius(radius));
    case int(Type::Cylinder):
        return Slic3r::its_make_cylinder(radius, kDefaultSideMm, angleStepForRadius(radius));
    case int(Type::Cone):
        return Slic3r::its_make_cone(radius, kDefaultSideMm, angleStepForRadius(radius));
    case int(Type::Torus): {
        // Upstream Torus fields (GUI_ObjectList.cpp:2520-2522, :2598-2602):
        // inner diameter = 0.75 * side, tube diameter = 0.25 * side, and
        // radius = 0.5 * inner diameter + tube radius.
        const double tubeRadius = 0.5 * 0.25 * kDefaultSideMm;
        const double ringRadius = 0.5 * 0.75 * kDefaultSideMm + tubeRadius;
        return Slic3r::its_make_torus(ringRadius, tubeRadius,
                                      angleStepForRadius(ringRadius + tubeRadius),
                                      angleStepForRadius(tubeRadius));
    }
    case int(Type::Disc):
        // Upstream builds Disc through the Cylinder branch of create_mesh
        // (GUI_ObjectList.cpp:2587-2589) with the Disc default fields
        // (diameter = side, height = 0.2 mm).
        return Slic3r::its_make_cylinder(radius, kDefaultDiscHeightMm, angleStepForRadius(radius));
    default:
        return {};
    }
}

} // namespace OWzx::Primitives
