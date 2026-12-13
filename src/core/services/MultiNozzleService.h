#pragma once

// MultiNozzleService — core helper for multi-nozzle / mixed-nozzle printers.
//
// Source truth: third_party/OrcaSlicer/src/libslic3r/MultiNozzleUtils.hpp
// (NozzleInfo / NozzleGroupInfo / LayeredNozzleGroupResult — the ENGINE-side
// grouping that runs inside Print::process) plus the printer-config side of
// PrintConfig.cpp (extruder_max_nozzle_count, extruder_type,
// nozzle_volume_type, extruder_nozzle_stats, extruder_printable_height/area).
//
// This service is the INPUT/CONFIG dialect layer: it inspects a resolved
// printer config, reports per-extruder nozzle capabilities, produces
// plate-level filament assignment maps (filament_maps / filament_nozzle_map /
// filament_volume_map) for the auto and manual modes, and validates a mixed-
// nozzle assignment against reachability + compatibility before a slice. The
// engine's own grouping (ToolOrdering::get_recommended_filament_maps) remains
// authoritative at slice time; the maps produced here seed it (manual modes)
// or mirror its plate-level result (auto modes).

#include <QSizeF>
#include <QString>
#include <QStringList>

#include <libslic3r/Point.hpp>
#include <libslic3r/PrintConfig.hpp>

#include <vector>

namespace OWzx
{

/// Capability metadata for one logical extruder (task 2 contract: extruderId,
/// diameter, volumeType, maxNozzleCount, printableArea, printableHeight).
struct NozzleCapability
{
  int extruderId = 1;       // 1-based logical extruder id
  double diameter = 0.0;    // nozzle_diameter[extruderId-1] (mm)
  int volumeType = int(Slic3r::NozzleVolumeType::nvtStandard);  // nozzle_volume_type[extruderId-1]
  int maxNozzleCount = 1;   // extruder_max_nozzle_count[extruderId-1]
  double printableHeight = 0.0;  // extruder_printable_height[extruderId-1]; <= 0 = unlimited
  bool hasPrintableArea = false; // extruder_printable_area group is non-degenerate
  Slic3r::Pointfs printableArea; // raw (unscaled, corner-origin) area polygon
};

/// Full printer snapshot used by assignment + validation.
struct MultiNozzleProfile
{
  int extruderCount = 1;
  std::vector<NozzleCapability> extruders;  // sized extruderCount
  /// Any of: >1 extruder, a nozzle cluster (maxNozzleCount > 1), distinct
  /// nozzle diameters, distinct volume types or a Hybrid (nvtHybrid) extruder.
  bool multiNozzle = false;
  bool mixedDiameters = false;
  bool hasNozzleCluster = false;
};

/// Per-filament assignment constraint gathered from the objects/volumes that
/// use the filament. Height/footprint mirror the reachability inputs upstream
/// feeds the grouping engine (Print::get_physical_unprintable_filaments /
/// get_geometric_unprintable_filaments) at the dialect layer.
struct FilamentRequirement
{
  int filamentId = 0;             // 0-based filament slot
  double requiredHeight = 0.0;    // tallest object using this filament (mm); 0 = none
  double requiredDiameter = 0.0;  // nozzle diameter the filament needs (mm); 0 = any
  int preferredVolumeType = -1;   // NozzleVolumeType the filament needs; -1 = any
  double minX = 0.0;              // bed-local footprint bounds (mm)
  double minY = 0.0;
  double maxX = 0.0;
  double maxY = 0.0;
  bool hasFootprint = false;
};

class MultiNozzleService
{
 public:
  /// Snapshot from a RESOLVED printer config (buildSlicePrintConfig output or
  /// the merged preset): per-extruder diameters, volume types, max nozzle
  /// counts (extruder_nozzle_stats parsed per upstream
  /// get_extruder_nozzle_stats, PrintConfig.cpp:954) and per-extruder
  /// print volumes. Missing keys degrade to single-Standard-extruder defaults.
  static MultiNozzleProfile profileFromConfig(const Slic3r::DynamicPrintConfig &config);

  /// Multi-nozzle / mixed-nozzle detection (task 2): >1 extruder, a nozzle
  /// cluster (maxNozzleCount > 1), distinct nozzle diameters, distinct volume
  /// types or a Hybrid (nvtHybrid) extruder. Mirrors the profile.multiNozzle
  /// flag computed by profileFromConfig.
  static bool isMultiNozzle(const MultiNozzleProfile &profile)
  {
    return profile.multiNozzle;
  }

  /// Manual-override/clamp helper: clamps every 1-based entry into
  /// [1, extruderCount] and sizes the map to filamentCount with the upstream
  /// "slot i -> extruder min(i+1, extruderCount)" default when short.
  static std::vector<int> clampExtruderMap(const MultiNozzleProfile &profile,
                                           const std::vector<int> &extruderMap,
                                           int filamentCount);

  /// Auto-assignment (mode-agnostic core): assigns every filament to a
  /// physical extruder that can reach it, minimizing toolchanges. Deterministic:
  ///  1. filaments with exactly one feasible extruder are pinned first;
  ///  2. every remaining filament joins the ALREADY MOST-USED feasible
  ///     extruder (grouping filaments together is what minimizes toolchanges),
  ///     tie-broken by the lowest extruder id.
  /// Returns a 1-based extruder map; an empty result means some filament has
  /// no feasible extruder at all (caller surfaces the validation warnings).
  static std::vector<int> autoAssignExtruderMap(
      const MultiNozzleProfile &profile,
      const std::vector<FilamentRequirement> &requirements,
      int filamentCount);

  /// Auto nozzle-group map for a given extruder assignment: filament i gets
  /// the 0-based group id of the first nozzle on its extruder that satisfies
  /// the filament's volume-type preference (upstream LayeredNozzleGroupResult
  /// group ids are 0-based over the full nozzle list, but the single-nozzle-
  /// per-extruder fleet — every current CP/OWzx profile — keeps group ==
  /// extruder-1). Returns an empty vector when extruderMap is empty.
  static std::vector<int> autoAssignNozzleMap(
      const MultiNozzleProfile &profile,
      const std::vector<int> &extruderMap,
      const std::vector<int> &volumeMap);

  /// Auto per-filament volume map for a given extruder assignment: each
  /// filament inherits its extruder's nozzle_volume_type, with the Hybrid
  /// marker resolved to Standard (upstream PartPlate::on_filament_added,
  /// PartPlate.cpp:5950-5956: never store nvtHybrid per filament).
  static std::vector<int> autoAssignVolumeMap(
      const MultiNozzleProfile &profile,
      const std::vector<int> &extruderMap);

  /// Mixed-nozzle constraint validation before a slice. Returns one warning
  /// per violated constraint (empty = assignment is printable): extruder-map
  /// shape/range, height reachability, footprint vs per-extruder printable
  /// area, nozzle-diameter compatibility, volume-type compatibility and
  /// nozzle-group validity.
  static QStringList validateAssignment(
      const MultiNozzleProfile &profile,
      const std::vector<int> &extruderMap,
      const std::vector<int> &nozzleMap,
      const std::vector<int> &volumeMap,
      const std::vector<FilamentRequirement> &requirements);

 private:
  /// True when the extruder can physically print the filament requirement.
  static bool extruderSatisfies(const NozzleCapability &extruder,
                                const FilamentRequirement &requirement);
  /// True when the bed-local footprint fits the extruder's printable area
  /// (point-in-polygon over the area corners + bbox fallback).
  static bool footprintInsideArea(const FilamentRequirement &requirement,
                                  const NozzleCapability &extruder);
};

}  // namespace OWzx
