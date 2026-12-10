#pragma once

#include <libslic3r/TriangleMesh.hpp>

#include <QString>
#include <vector>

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

// ── Size dialog support (upstream primitive_size_fields / primitive_size /
//    PrimitiveSizeDialog, GUI_ObjectList.cpp:2511-2568) ────────────────────

// One size-dialog row: a locale-free English label id (QML maps it to the
// translated label; core stays qsTr-free) plus the value the field starts
// from. Label ids: "X", "Y", "Z", "Diameter", "Height", "Inner diameter",
// "Tube diameter" -- the exact upstream field label vocabulary.
struct PrimitiveSizeSpec
{
    std::vector<QString> labelIds;
    std::vector<double> defaults;
};

// Upstream get_size_proportional_to_max_bed_size(0.1): the reference side is
// 0.1 x the largest bed dimension; 20 mm when the bed is unknown
// (maxBedDim <= 0), the established OWzx reference side.
double defaultSideForBed(double maxBedDim);

// Per-type size fields with the bed-proportional defaults
// (GUI_ObjectList.cpp:2511-2526): Cube {X,Y,Z}=side; Cylinder/Cone
// {Diameter,Height}=side; Sphere {Diameter}=side; Disc {Diameter}=side with
// {Height}=0.2; Torus {Inner diameter}=0.75*side, {Tube diameter}=0.25*side.
// Invalid type -> empty spec.
PrimitiveSizeSpec primitiveSizeSpec(int type, double sideMm);

// Overlays the remembered size (space-separated numbers, one per field)
// stored per primitive type. The overlay applies only when the token count
// matches the field count exactly and every token parses to a finite value
// > 0 (upstream apply_saved_primitive_size, :2528-2541); the decimal comma
// is accepted like upstream string_to_double_decimal_point. Returns true
// when the saved string was applied.
bool applySavedPrimitiveSize(PrimitiveSizeSpec &spec, const QString &saved);

// Space-separated serialization for the remembered-size store (the inverse
// of applySavedPrimitiveSize; always decimal point, locale-free).
QString formatSavedPrimitiveSize(const std::vector<double> &values);

// Upstream PrimitiveSizeDialog::on_input_changed ratio math (dialog carries
// the last valid value of every field): with uniform scale on, editing one
// field rescales every other field by edited/lastValid. Returns the full
// new value vector in field order. Non-finite/non-positive newValue or a
// non-positive lastValid baseline yields the input unchanged.
std::vector<double> computeUniformScaledValues(int changedIndex, double newValue,
                                               const std::vector<double> &lastValidValues);

// The create_mesh geometry with an explicit size vector (upstream
// GUI_ObjectList.cpp:2574-2604): Cube consumes {X,Y,Z}, Cylinder/Disc
// {Diameter,Height}, Sphere {Diameter}, Cone {Diameter,Height}, Torus
// {Inner diameter,Tube diameter}. A wrong-count size falls back to the
// built-in 20 mm reference defaults so callers can never build a
// wrong-shape mesh. Returns an empty set for an invalid type; callers must
// validate with isValidType first. Note: indexed_triangle_set is the global
// type from admesh/stl.h, not a Slic3r member.
indexed_triangle_set makeIndexedMesh(int type, const std::vector<double> &size);

// The create_mesh geometry with the built-in default sizes (upstream
// PrimitiveSizeDialog defaults expressed with the shared 20 mm reference
// side: torus inner diameter 0.75 * side / tube diameter 0.25 * side, disc
// height 0.2 mm). Returns an empty set for an invalid type.
indexed_triangle_set makeIndexedMesh(int type);

} // namespace OWzx::Primitives
