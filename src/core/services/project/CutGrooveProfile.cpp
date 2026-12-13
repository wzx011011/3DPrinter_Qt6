#include "core/services/project/CutGrooveProfile.h"

#include <libslic3r/libslic3r.h>

#include <cmath>
#include <algorithm>

namespace OWzx::CutGroove {

bool flapsFitInsideWidth(const Params &params)
{
    // GLGizmoCut.cpp:3442-3444 verbatim:
    //   const float flaps_width = -2.f * m_groove.depth / tan(m_groove.flaps_angle);
    //   if (flaps_width > m_groove.width) return false;
    const float flaps_width = -2.f * params.depth / std::tan(params.flapsAngleRad);
    return flaps_width <= params.width;
}

std::vector<Slic3r::Vec3d> validitySegmentVertices(const Params &params)
{
    // its_make_groove_plane prefix (GLGizmoCut.cpp:839-872), the shared
    // slot layout math, kept in the upstream order and naming.
    const float flap_taper_width = Slic3r::is_approx(params.flapsAngleRad, 0.f)
        ? params.depth
        : (params.depth / std::sin(params.flapsAngleRad));
    const float total_flap_taper_width = 2.f * flap_taper_width * std::cos(params.flapsAngleRad);

    const float slot_neck_half_width  = 0.5f * (params.width);
    const float slot_mouth_half_width = 0.5f * (params.width + total_flap_taper_width);

    const float cut_plane_radius = 1.5f * params.radius;
    const float cut_plane_length = 1.5f * cut_plane_radius;

    // plane_half_width (x extent) feeds only the rendered mesh, not the
    // validity table, so it is not computed here.
    const float plane_half_height = 0.5f * cut_plane_length;  // y

    const float slot_half_depth = 0.5f * params.depth; // z
    const float slot_front_z    = slot_half_depth;
    const float slot_back_z     = -slot_half_depth;

    const float flap_taper_offset = plane_half_height * std::tan(params.angleRad);

    const float slot_mouth_outer_x = slot_mouth_half_width + flap_taper_offset;
    const float slot_neck_outer_x  = slot_neck_half_width + flap_taper_offset;
    const float slot_outer_x_max   = std::max(slot_neck_outer_x, slot_mouth_outer_x);

    const float slot_neck_inner_x  = slot_neck_half_width - flap_taper_offset;
    const float slot_mouth_inner_x = slot_mouth_half_width - flap_taper_offset;

    const int   groove_count = std::max(1, params.count);
    const float groove_gap   = params.gap;

    std::vector<Slic3r::Vec3d> vertices;
    vertices.reserve(size_t(8) * size_t(groove_count));
    for (int i = 0; i < groove_count; ++i)
    {
        // GLGizmoCut.cpp:882-888: symmetric slot spreading.
        const float groove_offset_factor_start = -.5f * ((groove_count - 1));
        const float groove_offset_factor       = groove_offset_factor_start + i;
        const float offset_x = groove_offset_factor * (groove_gap + (2 * slot_outer_x_max));

        // Vertices of the groove used to detect if the groove is valid
        // (not used in the mesh) -- GLGizmoCut.cpp:891-899 verbatim order;
        // consecutive point pairs are the probed segments.
        vertices.emplace_back(Slic3r::Vec3f(-slot_neck_outer_x + offset_x, -plane_half_height, slot_front_z).cast<double>());
        vertices.emplace_back(Slic3r::Vec3f(-slot_mouth_inner_x + offset_x, plane_half_height, slot_front_z).cast<double>());
        vertices.emplace_back(Slic3r::Vec3f(-slot_mouth_outer_x + offset_x, -plane_half_height, slot_back_z).cast<double>());
        vertices.emplace_back(Slic3r::Vec3f(-slot_neck_outer_x + offset_x, plane_half_height, slot_back_z).cast<double>());
        vertices.emplace_back(Slic3r::Vec3f(slot_neck_outer_x + offset_x, -plane_half_height, slot_front_z).cast<double>());
        vertices.emplace_back(Slic3r::Vec3f(slot_mouth_inner_x + offset_x, plane_half_height, slot_front_z).cast<double>());
        vertices.emplace_back(Slic3r::Vec3f(slot_mouth_outer_x + offset_x, -plane_half_height, slot_back_z).cast<double>());
        vertices.emplace_back(Slic3r::Vec3f(slot_neck_outer_x + offset_x, plane_half_height, slot_back_z).cast<double>());
    }
    return vertices;
}

} // namespace OWzx::CutGroove
