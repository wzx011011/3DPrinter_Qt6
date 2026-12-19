#pragma once

// SlicePreflight - independent deterministic pre-slice health check.
//
// A pure C++17 value module: no Qt, no libslic3r, no I/O, no time, no
// randomness. The caller snapshots the plate (world-space triangle meshes,
// bed at z=0, +Z up) and the resolved print configuration into plain value
// types, and gets back a fixed-order list of findings. The same inputs always
// produce byte-identical output, so it can run on a worker thread or be
// re-run on every plate change.
//
// Severity model mirrors the upstream rules it is grounded in:
//   Error   - a constraint upstream refuses to slice on (hard, e.g.
//             Slic3r::validate(FullPrintConfig) and Print::validate), or a
//             physical impossibility of the same rank.
//   Warning - strong risk that depends on machine/material context
//             (upstream GUI warnings and dialogs).
//   Advice  - heuristic quality suggestion derived from actual geometry
//             evidence; the slicer would still accept the job.
//   Unknown - the inputs needed to decide were not provided. Never guessed;
//             the finding names what was missing ("insufficient input =>
//             unknown").
//
// Upstream ground truth (pin 40c05129, working tree):
//   - Hard config validation: src/libslic3r/PrintConfig.cpp
//     Slic3r::validate(const FullPrintConfig&, bool) (~line 12442).
//   - Hard object/width validation: src/libslic3r/Print.cpp
//     Print::validate (~line 2068), validate_extrusion_width lambda
//     (~line 2635) and the layer-height/nozzle rule (~line 2740).
//   - GUI (non-blocking) layer-height dialogs:
//     src/slic3r/GUI/ConfigManipulation.cpp check_layer_height (~line 295),
//     check_filament_max_volumetric_speed (~line 200).
//   - Volumetric speed clamp: src/libslic3r/GCode.cpp
//     get_outer_wall_volumetric_speed (~line 758-780).
//   - Flow volume formula: src/libslic3r/Flow.cpp Flow::mm3_per_mm
//     (~line 226): rectangle with semicircular ends, h*(w - h*(1 - PI/4));
//     bridges use the circle area PI*w^2/4.
//   - Support threshold semantics:
//     src/libslic3r/Support/SupportMaterial.cpp (~line 1614-1619): a
//     downward face needs support when its slope from horizontal is below
//     support_threshold_angle (+1 deg inclusive, capped at 89); 0 means
//     automatic detection (tree supports fall back to 30 deg,
//     TreeSupport.cpp:769/3761).
//   - Line width percents resolve over nozzle_diameter
//     (PrintConfig.cpp def->ratio_over, e.g. line 2709).
//   - MAX_LINE_WIDTH_MULTIPLIER = 5 (libslic3r.h:78).
//
// Findings carry a stable `id` (never renamed, safe to key UI/i18n on),
// named metrics with stable names, and up to N deterministic world-space
// sample points so the integration layer can draw evidence markers. Human
// text is English with locale-independent number formatting; the UI layer
// may localize per-id while keeping the metrics authoritative.

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace OWzx::SlicePreflight {

struct Vec3
{
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
};

// Extrusion width as stored upstream (coFloatOrPercent): mm, or percent of
// nozzle diameter (e.g. value=120, percent=true for "120%"). A value of 0
// means "auto" upstream and is always accepted.
struct Width
{
  double value = 0.0;
  bool percent = false;
};

// World-space triangle soup in millimeters. Faces are (vertices[t[i]],
// vertices[t[i+1]], vertices[t[i+2]]) with outward orientation expected;
// orientation only affects which faces read as downward-facing.
struct PreflightMesh
{
  std::vector<Vec3> vertices;
  std::vector<int32_t> triangles; // size must be a multiple of 3
};

struct PreflightObject
{
  std::string name; // caller-provided identity, not echoed into findings
  PreflightMesh mesh;
};

// One extrusion role's flow inputs. Widths are optional; a role whose inputs
// are absent is reported Unknown instead of guessed. Speeds must already be
// absolute mm/s (resolve percent-of-speed upstream before snapshotting).
struct RoleFlow
{
  std::optional<Width> lineWidth;
  std::optional<double> speedMmS;
  std::optional<double> flowRatio; // role flow ratio, e.g. outer_wall_flow_ratio
};

struct ConfigSnapshot
{
  // Process / quality.
  std::optional<double> layerHeightMm;          // layer_height
  std::optional<double> initialLayerHeightMm;   // initial_layer_print_height
  std::optional<std::vector<double>> minLayerHeightsMm; // machine, per extruder
  std::optional<std::vector<double>> maxLayerHeightsMm; // machine, per extruder

  // Machine / material.
  std::optional<std::vector<double>> nozzleDiametersMm;
  std::optional<std::vector<double>> filamentDiametersMm;
  std::optional<std::vector<double>> filamentFlowRatios;         // used slots
  std::optional<std::vector<double>> filamentMaxVolumetricSpeeds; // mm^3/s per used slot

  // Per-role flows (hard width rules + volumetric advisory).
  RoleFlow outerWall;
  RoleFlow innerWall;
  RoleFlow sparseInfill;
  RoleFlow solidInfill; // internal_solid_infill
  RoleFlow topSurface;
  RoleFlow initialLayer; // initial_layer_line_width / first_layer_speed / first_layer_flow_ratio
  RoleFlow bridge;      // bridge_line_width / bridge_speed / bridge_flow
  RoleFlow support;     // support_line_width; assessed only when supports are on

  std::optional<bool> thickBridges;         // thick_bridges
  std::optional<bool> thickInternalBridges; // thick_internal_bridges
  std::optional<double> bridgeFlowRatio;    // bridge_flow (hard: > 0)
  std::optional<double> internalBridgeFlowRatio; // internal_bridge_flow

  // Support context for the overhang finding.
  std::optional<bool> enableSupport;
  std::optional<double> supportThresholdAngleDeg; // 0 = automatic upstream
  std::optional<bool> supportOnBuildPlateOnly;
  std::optional<bool> spiralMode; // spiral vase cannot carry supports

  // Bed adhesion context.
  std::optional<double> brimWidthMm;
  std::optional<int> raftLayers;

  // Build volume.
  std::optional<double> printableHeightMm;
  std::optional<std::vector<Vec3>> printableAreaPolygonMm; // XY outline, z ignored
};

// Heuristic thresholds with documented defaults. They only affect Advisory /
// Warning findings; hard (Error) rules use upstream constants verbatim.
struct Thresholds
{
  double bedContactBandMm = 0.05;    // faces fully within zmin+band rest on the bed
  double bridgeSlopeDeg = 10.0;      // downward faces flatter than this are bridge candidates
  double bridgeSpanMm = 10.0;        // unsupported flat span above this is a long bridge
  double thinWallWidthFactor = 0.5;  // thickness < factor * reference width -> thin wall
  double footprintAreaMm2 = 25.0;    // bed contact area below this -> adhesion risk
  double tipOverRatio = 8.0;         // height / min footprint extent above this -> tip-over risk
  double autoSupportThresholdDeg = 30.0; // assumed when support_threshold_angle is 0/missing
  std::size_t maxSamplePointsPerFinding = 16;
  std::size_t maxThicknessProbes = 256;
  std::size_t maxBridgeClusters = 8;
};

enum class Severity { Unknown, Advice, Warning, Error };

struct Finding
{
  const char* id = "";            // stable identifier, never localized
  Severity severity = Severity::Unknown;
  std::string summary;            // stable short English title
  std::string detail;             // readable sentence(s) with parameter values
  std::vector<std::pair<const char*, double>> metrics; // stable metric names
  std::vector<Vec3> samplePoints; // world-space mm evidence, capped, deterministic
  int objectIndex = -1;           // -1 for plate-level / config findings

  bool operator==(const Finding &other) const;
  bool operator!=(const Finding &other) const { return !(*this == other); }
};

struct Report
{
  std::vector<Finding> findings; // deterministic order (see .cpp emission order)
  bool hasBlocking = false;      // at least one Severity::Error finding

  bool operator==(const Report &other) const;
  bool operator!=(const Report &other) const { return !(*this == other); }
};

// Stable finding identifiers.
namespace FindingId {
inline constexpr const char* layerHeightInvalid = "config.layer_height_invalid";
inline constexpr const char* initialLayerHeightInvalid = "config.initial_layer_height_invalid";
inline constexpr const char* nozzleDiameterInvalid = "config.nozzle_diameter_invalid";
inline constexpr const char* filamentDiameterInvalid = "config.filament_diameter_invalid";
inline constexpr const char* filamentFlowRatioNonPositive = "config.filament_flow_ratio_nonpositive";
inline constexpr const char* bridgeFlowNonPositive = "config.bridge_flow_nonpositive";
inline constexpr const char* internalBridgeFlowNonPositive = "config.internal_bridge_flow_nonpositive";
inline constexpr const char* layerHeightExceedsNozzle = "config.layer_height_exceeds_nozzle";
inline constexpr const char* layerHeightOutsideMachineLimits = "config.layer_height_outside_machine_limits";
inline constexpr const char* lineWidthBelowLayerHeight = "config.line_width_below_layer_height";
inline constexpr const char* lineWidthTooLarge = "config.line_width_too_large";
inline constexpr const char* bridgeLineWidthInvalid = "config.bridge_line_width_invalid";
inline constexpr const char* roleRateExceedsMaxVolumetricSpeed = "flow.role_rate_exceeds_max_volumetric_speed";
inline constexpr const char* maxVolumetricSpeedBelowFloor = "flow.max_volumetric_speed_below_floor";
inline constexpr const char* unsupportedOverhang = "geometry.unsupported_overhang";
inline constexpr const char* longBridge = "geometry.long_bridge";
inline constexpr const char* thinWall = "geometry.thin_wall";
inline constexpr const char* footprintSmall = "geometry.first_layer_footprint_small";
inline constexpr const char* tipOverRisk = "geometry.tip_over_risk";
inline constexpr const char* exceedsPrintableHeight = "geometry.exceeds_printable_height";
inline constexpr const char* outsidePrintableArea = "geometry.outside_printable_area";
inline constexpr const char* invalidMesh = "mesh.invalid_geometry";
}

// Run every check over the plate snapshot. Deterministic: identical inputs
// yield identical findings in identical order. Never throws; malformed
// meshes or non-finite inputs surface as findings (usually Unknown), not
// exceptions. An empty plate returns an empty report — upstream
// Print::validate early-returns before any check for m_objects.empty()
// (Print.cpp:2081), so no config findings are produced either.
Report run(const std::vector<PreflightObject> &objects,
           const ConfigSnapshot &config,
           const Thresholds &thresholds = Thresholds{});

} // namespace OWzx::SlicePreflight
