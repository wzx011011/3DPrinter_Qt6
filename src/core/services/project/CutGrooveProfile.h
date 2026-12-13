#pragma once

// Groove validity geometry for the tongue-and-groove cut gate, extracted
// from the upstream gizmo as pure libslic3r math (zero wx / GL / Qt):
//   - the numeric flaps-width fit of upstream has_valid_groove
//     (GLGizmoCut.cpp:3442-3444), and
//   - the per-slot profile segments whose reach into the cut model upstream
//     probes with the selection raycasters (GLGizmoCut.cpp:3487-3503).
// The segment table is the "vertices of the groove used to detection if
// groove is valid" block of GLGizmoCut3D::its_make_groove_plane
// (GLGizmoCut.cpp:874-899) -- the same slot layout the engine
// Cut::perform_with_groove materializes (CutUtils.cpp offset_x factors), so
// the gate and the executed groove can never disagree on the profile.
//
// Living in the service layer (not EditorViewModel) keeps the hasValidGroove
// check invocable from both the VM gate and the execution path with one
// shared implementation.

#include <libslic3r/Point.hpp>

#include <vector>

namespace OWzx::CutGroove {

// One tongue-and-groove profile description. Angles are radians, matching
// the engine Cut::Groove fields; radius is the selection bounding-sphere
// radius (GLGizmoCut.cpp:1997 m_radius = box.radius()).
struct Params
{
  float depth = 0.f;         // Cut::Groove::depth (mm)
  float width = 0.f;         // Cut::Groove::width (mm)
  float flapsAngleRad = 0.f; // Cut::Groove::flaps_angle
  float angleRad = 0.f;      // Cut::Groove::angle
  int count = 1;             // slot count (execution path clamps to 1..100)
  float gap = 0.f;           // slot gap (mm; zero for a single slot)
  float radius = 0.f;        // bounding-sphere radius (mm)
};

// Numeric half of upstream has_valid_groove: the flap widening must fit
// inside the groove width. Mirrors the upstream expression verbatim,
// including the tan(0) -> -inf pass-through.
bool flapsFitInsideWidth(const Params &params);

// The validity segment endpoints, 8 per slot (4 segments as consecutive
// point pairs), in the cut-plane frame: x = in-plane lateral, y = along the
// plane span, z = plane normal. Byte-parity with GLGizmoCut.cpp:892-899.
std::vector<Slic3r::Vec3d> validitySegmentVertices(const Params &params);

} // namespace OWzx::CutGroove
