#pragma once

#include <libslic3r/TriangleMesh.hpp>

namespace OWzx::Primitives {

// Canonical primitive type indices shared by every primitive creation entry
// point (ProjectService::addPrimitive for in-object volumes and
// ProjectService::addPrimitiveToPlate for whole objects). The set and the
// geometry mirror upstream GUI_ObjectList::create_mesh
// (third_party/OrcaSlicer/src/slic3r/GUI/GUI_ObjectList.cpp:2581-2604):
// upstream can build exactly these six shapes, so no seventh (truncated
// cone) type exists here.
enum class Type : int
{
    Cube = 0,
    Sphere = 1,
    Cylinder = 2,
    Cone = 3,
    Torus = 4,
    Disc = 5,
};
inline constexpr int kTypeCount = 6;

// True when type is a valid canonical primitive index.
inline bool isValidType(int type) { return type >= 0 && type < kTypeCount; }

// English primitive name used for in-object volume names; matches the
// type_name strings upstream load_generic_subobject derives the mesh from
// ("Cube", "Sphere", ...). Returns nullptr for an invalid type.
const char *displayName(int type);

// Upstream GUI_ObjectList.cpp:2574-2578 primitive_angle_step: the angle step
// that keeps a circle of this radius within 0.002 mm of the true arc,
// clamped to 16..720 segments.
double angleStepForRadius(double radius);

// The create_mesh geometry with the built-in default sizes (upstream
// PrimitiveSizeDialog defaults expressed with the shared 20 mm reference
// side: torus inner diameter 0.75 * side / tube diameter 0.25 * side, disc
// height 0.2 mm). Returns an empty set for an invalid type; callers must
// validate with isValidType first. Note: indexed_triangle_set is the global
// type from admesh/stl.h, not a Slic3r member.
indexed_triangle_set makeIndexedMesh(int type);

} // namespace OWzx::Primitives
