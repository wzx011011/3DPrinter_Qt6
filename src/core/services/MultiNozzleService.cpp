#include "MultiNozzleService.h"

#include <QtCore/QStringList>

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <set>

namespace OWzx
{
namespace
{
// ConfigOptionFloatsNullable / IntsNullable read helper: a missing or nil
// entry degrades to `fallback` (upstream nullable semantics: an unset
// extruder_printable_height entry means "same as printable_height", resolved
// by the caller). The const DynamicConfig::option<T>(key) overload takes no
// create flag (Config.hpp:2714) — never pass one.
template <typename OptionT, typename ValueT>
ValueT getAt(const Slic3r::DynamicPrintConfig &config, const char *key,
             size_t index, ValueT fallback)
{
  const auto *opt = config.option<OptionT>(key);
  if (!opt || index >= opt->values.size())
    return fallback;
  return ValueT(opt->values[index]);
}

// Parses extruder_nozzle_stats strings into per-extruder nozzle inventories,
// mirroring upstream get_extruder_nozzle_stats (PrintConfig.cpp:954-989):
// per extruder a "|"-separated list of "<VolumeTypeName>#<count>" tokens;
// malformed tokens are skipped, not fatal.
std::vector<std::map<Slic3r::NozzleVolumeType, int>> parseNozzleStats(
    const std::vector<std::string> &stats)
{
  std::vector<std::map<Slic3r::NozzleVolumeType, int>> out;
  out.reserve(stats.size());
  for (const std::string &entry : stats)
  {
    std::map<Slic3r::NozzleVolumeType, int> counts;
    if (!entry.empty())
    {
      QStringList tokens = QString::fromStdString(entry).split(
          QLatin1Char('|'), Qt::SkipEmptyParts);
      for (const QString &token : tokens)
      {
        const QStringList attr = token.split(QLatin1Char('#'));
        if (attr.size() < 2)
          continue;
        const auto &keysMap = Slic3r::ConfigOptionEnum<Slic3r::NozzleVolumeType>::get_enum_values();
        const auto it = keysMap.find(attr[0].toStdString());
        if (it == keysMap.end())
          continue;
        bool ok = false;
        const int count = attr[1].toInt(&ok);
        if (!ok)
          continue;
        counts[Slic3r::NozzleVolumeType(it->second)] = count;
      }
    }
    out.push_back(std::move(counts));
  }
  return out;
}

constexpr double kDiameterEpsilon = 1e-3;  // nozzle-diameter match tolerance (mm)
}  // namespace

MultiNozzleProfile MultiNozzleService::profileFromConfig(
    const Slic3r::DynamicPrintConfig &config)
{
  MultiNozzleProfile profile;
  int extruderCount = 1;
  if (const auto *diameters = config.option<Slic3r::ConfigOptionFloats>("nozzle_diameter"))
    extruderCount = std::max(1, int(diameters->values.size()));
  profile.extruderCount = extruderCount;

  // printable_height: the global bed height each per-extruder height falls
  // back to (upstream nullable extruder_printable_height semantics).
  double printableHeight = 0.0;
  if (const auto *ph = config.option<Slic3r::ConfigOptionFloat>("printable_height"))
    printableHeight = ph->value;

  std::vector<std::string> rawStats;
  if (const auto *statsOpt =
          config.option<Slic3r::ConfigOptionStrings>("extruder_nozzle_stats"))
    rawStats = statsOpt->values;
  const auto nozzleStats = parseNozzleStats(rawStats);

  profile.extruders.resize(size_t(extruderCount));
  for (int e = 0; e < extruderCount; ++e)
  {
    NozzleCapability &cap = profile.extruders[size_t(e)];
    cap.extruderId = e + 1;
    cap.diameter = getAt<Slic3r::ConfigOptionFloats>(config, "nozzle_diameter", size_t(e), 0.0);
    cap.volumeType = getAt<Slic3r::ConfigOptionEnumsGeneric>(
        config, "nozzle_volume_type", size_t(e), int(Slic3r::NozzleVolumeType::nvtStandard));
    cap.maxNozzleCount = getAt<Slic3r::ConfigOptionIntsNullable>(
        config, "extruder_max_nozzle_count", size_t(e), 1);
    cap.printableHeight = getAt<Slic3r::ConfigOptionFloatsNullable>(
        config, "extruder_printable_height", size_t(e), printableHeight);

    // extruder_printable_area is coPointsGroups (one Vec2ds polygon per
    // extruder, PrintConfig.hpp:1998).
    if (const auto *areas =
            config.option<Slic3r::ConfigOptionPointsGroups>("extruder_printable_area");
        areas && size_t(e) < areas->values.size() && areas->values[size_t(e)].size() >= 3)
    {
      cap.printableArea = areas->values[size_t(e)];
      cap.hasPrintableArea = true;
    }

    // Nozzle clusters: extruder_max_nozzle_count wins; else the parsed
    // inventory count (summed) for this extruder; else 1.
    if (cap.maxNozzleCount <= 1 && size_t(e) < nozzleStats.size())
    {
      int inventory = 0;
      for (const auto &kv : nozzleStats[size_t(e)])
        inventory += kv.second;
      cap.maxNozzleCount = std::max(1, inventory);
    }
    profile.hasNozzleCluster = profile.hasNozzleCluster || cap.maxNozzleCount > 1;
  }

  // Detection (task 2): >1 extruder, a nozzle cluster, distinct diameters,
  // distinct volume types, or any Hybrid (nvtHybrid) extruder.
  profile.multiNozzle = extruderCount > 1 || profile.hasNozzleCluster;
  for (int e = 1; e < extruderCount && !profile.mixedDiameters; ++e)
    profile.mixedDiameters =
        std::abs(profile.extruders[size_t(e)].diameter
                 - profile.extruders[size_t(0)].diameter) > kDiameterEpsilon;
  for (int e = 1; e < extruderCount; ++e)
  {
    if (profile.extruders[size_t(e)].volumeType
        != profile.extruders[size_t(0)].volumeType)
    {
      profile.multiNozzle = true;
      break;
    }
  }
  for (const NozzleCapability &cap : profile.extruders)
    if (cap.volumeType == int(Slic3r::NozzleVolumeType::nvtHybrid))
      profile.multiNozzle = true;

  return profile;
}

std::vector<int> MultiNozzleService::clampExtruderMap(
    const MultiNozzleProfile &profile, const std::vector<int> &extruderMap,
    int filamentCount)
{
  const int extruderCount = std::max(1, profile.extruderCount);
  std::vector<int> out = extruderMap;
  if (filamentCount > 0 && int(out.size()) != filamentCount)
    out.resize(size_t(filamentCount), 0);
  for (int i = 0; i < int(out.size()); ++i)
  {
    if (out[size_t(i)] <= 0)
      out[size_t(i)] = std::min(i + 1, extruderCount);
    out[size_t(i)] = std::clamp(out[size_t(i)], 1, extruderCount);
  }
  return out;
}

bool MultiNozzleService::footprintInsideArea(const FilamentRequirement &requirement,
                                             const NozzleCapability &extruder)
{
  if (!requirement.hasFootprint || !extruder.hasPrintableArea)
    return true;  // nothing to constrain against
  // Cheap bbox rejection first, then a point-in-polygon sweep of the four
  // corners (Slic3r::Polygon::contains on scaled points, Polygon.hpp:73).
  double areaMinX = 1e300, areaMinY = 1e300, areaMaxX = -1e300, areaMaxY = -1e300;
  Slic3r::Polygon polygon;
  polygon.points.reserve(extruder.printableArea.size());
  for (const Slic3r::Vec2d &p : extruder.printableArea)
  {
    areaMinX = std::min(areaMinX, p.x());
    areaMinY = std::min(areaMinY, p.y());
    areaMaxX = std::max(areaMaxX, p.x());
    areaMaxY = std::max(areaMaxY, p.y());
    polygon.points.emplace_back(Slic3r::Point(Slic3r::scaled<coord_t>(p.x()),
                                              Slic3r::scaled<coord_t>(p.y())));
  }
  if (requirement.minX < areaMinX || requirement.minY < areaMinY
      || requirement.maxX > areaMaxX || requirement.maxY > areaMaxY)
    return false;
  auto makeCorner = [](double x, double y) {
    return Slic3r::Point(Slic3r::scaled<coord_t>(x), Slic3r::scaled<coord_t>(y));
  };
  const Slic3r::Point cornerPoints[4] = {
      makeCorner(requirement.minX, requirement.minY),
      makeCorner(requirement.maxX, requirement.minY),
      makeCorner(requirement.maxX, requirement.maxY),
      makeCorner(requirement.minX, requirement.maxY)};
  for (const Slic3r::Point &corner : cornerPoints)
    if (!polygon.contains(corner))
      return false;
  return true;
}

bool MultiNozzleService::extruderSatisfies(const NozzleCapability &extruder,
                                           const FilamentRequirement &requirement)
{
  // Height reachability: the extruder must reach the tallest object using the
  // filament. printableHeight <= 0 means "unlimited/not set".
  if (requirement.requiredHeight > 0.0 && extruder.printableHeight > 0.0
      && requirement.requiredHeight > extruder.printableHeight + 1e-6)
    return false;
  // Nozzle diameter compatibility.
  if (requirement.requiredDiameter > 0.0 && extruder.diameter > 0.0
      && std::abs(requirement.requiredDiameter - extruder.diameter) > kDiameterEpsilon)
    return false;
  // Volume-type compatibility: a Hybrid extruder holds Standard AND High Flow
  // sub-nozzles, so it satisfies any concrete preference; a concrete extruder
  // must match the preference exactly (upstream per-filament slot resolution,
  // PrintConfig.cpp:11925-11926).
  if (requirement.preferredVolumeType >= 0
      && extruder.volumeType != requirement.preferredVolumeType
      && extruder.volumeType != int(Slic3r::NozzleVolumeType::nvtHybrid))
    return false;
  return footprintInsideArea(requirement, extruder);
}

std::vector<int> MultiNozzleService::autoAssignExtruderMap(
    const MultiNozzleProfile &profile,
    const std::vector<FilamentRequirement> &requirements,
    int filamentCount)
{
  if (filamentCount <= 0 || profile.extruders.empty())
    return {};
  const int extruderCount = int(profile.extruders.size());

  // Per-filament feasible-extruder sets (brace init: the paren form is the
  // most-vexing function-declaration parse). A filament slot with NO
  // requirement entry carries no reachability constraint — the upstream
  // reachability inputs only inspect filaments the plate's objects actually
  // use, so an unused (empty) slot is unconstrained and every extruder
  // satisfies it; it must not fail the whole assignment (batch B: the UI
  // auto-assigns on printers with more loaded slots than used filaments).
  std::vector<bool> hasRequirement(size_t(filamentCount), false);
  std::vector<std::vector<int>> feasible{size_t(filamentCount)};
  for (const FilamentRequirement &req : requirements)
  {
    if (req.filamentId < 0 || req.filamentId >= filamentCount)
      continue;
    hasRequirement[size_t(req.filamentId)] = true;
    for (const NozzleCapability &cap : profile.extruders)
      if (extruderSatisfies(cap, req))
        feasible[size_t(req.filamentId)].push_back(cap.extruderId);
  }
  for (int f = 0; f < filamentCount; ++f)
  {
    if (!hasRequirement[size_t(f)])
    {
      feasible[size_t(f)].resize(size_t(extruderCount));
      std::iota(feasible[size_t(f)].begin(), feasible[size_t(f)].end(), 1);
    }
  }

  // Pass 1: pin filaments with exactly one feasible extruder.
  std::vector<int> assignment(size_t(filamentCount), 0);
  std::vector<int> load(size_t(extruderCount), 0);
  for (int f = 0; f < filamentCount; ++f)
  {
    if (feasible[size_t(f)].size() == 1)
    {
      assignment[size_t(f)] = feasible[size_t(f)].front();
      ++load[size_t(assignment[size_t(f)] - 1)];
    }
    else if (feasible[size_t(f)].empty())
    {
      return {};  // infeasible: no extruder can reach this filament
    }
  }

  // Pass 2: every remaining (multi-feasible) filament joins the most-used
  // feasible extruder — grouping filaments onto the same extruder is what
  // minimizes toolchanges. Deterministic tie-break: lowest extruder id.
  for (int f = 0; f < filamentCount; ++f)
  {
    if (assignment[size_t(f)] != 0)
      continue;
    int best = 0, bestLoad = -1;
    for (int extruderId : feasible[size_t(f)])
    {
      const int l = load[size_t(extruderId - 1)];
      if (l > bestLoad)
      {
        bestLoad = l;
        best = extruderId;
      }
    }
    assignment[size_t(f)] = best;
    ++load[size_t(best - 1)];
  }
  return assignment;
}

std::vector<int> MultiNozzleService::autoAssignNozzleMap(
    const MultiNozzleProfile &profile, const std::vector<int> &extruderMap,
    const std::vector<int> &volumeMap)
{
  if (extruderMap.empty() || profile.extruders.empty())
    return {};
  std::vector<int> out(extruderMap.size(), 0);
  // The nozzle list is ordered (upstream build_nozzle_list / NozzleInfo
  // group_id ordering): extruder-major, then volume type. Group id = the
  // index of the extruder's first nozzle satisfying the filament's volume.
  // Group ids stay 0-based over the FULL nozzle list (upstream NozzleInfo
  // group_id semantics, MultiNozzleUtils.hpp:35).
  int runningGroups = 0;
  std::vector<int> extruderBase(size_t(profile.extruders.size()), 0);
  for (size_t e = 0; e < profile.extruders.size(); ++e)
  {
    extruderBase[e] = runningGroups;
    runningGroups += std::max(1, profile.extruders[e].maxNozzleCount);
  }
  for (size_t f = 0; f < extruderMap.size(); ++f)
  {
    const int extruderId = extruderMap[f];
    if (extruderId < 1 || extruderId > int(profile.extruders.size()))
      continue;
    const NozzleCapability &cap = profile.extruders[size_t(extruderId - 1)];
    const int preferred =
        f < volumeMap.size() ? volumeMap[f] : -1;
    // Single-nozzle extruder: the group id is extruder-1 (upstream
    // get_nozzle_group_id in the slice_info writer, bbs_3mf.cpp:8918-8923).
    if (cap.maxNozzleCount <= 1)
    {
      out[f] = extruderId - 1;
      continue;
    }
    // Cluster: base of the extruder's group block; a Hybrid/cluster extruder
    // exposes one group per sub-nozzle — pick the base (the concrete
    // sub-nozzle split is the engine grouping's job at slice time).
    Q_UNUSED(preferred)
    out[f] = extruderBase[size_t(extruderId - 1)];
  }
  return out;
}

std::vector<int> MultiNozzleService::autoAssignVolumeMap(
    const MultiNozzleProfile &profile, const std::vector<int> &extruderMap)
{
  if (extruderMap.empty() || profile.extruders.empty())
    return {};
  std::vector<int> out(extruderMap.size(), int(Slic3r::NozzleVolumeType::nvtStandard));
  for (size_t f = 0; f < extruderMap.size(); ++f)
  {
    const int extruderId = extruderMap[f];
    if (extruderId < 1 || extruderId > int(profile.extruders.size()))
      continue;
    int volumeType = profile.extruders[size_t(extruderId - 1)].volumeType;
    // Never store the Hybrid marker per filament (upstream
    // PartPlate::on_filament_added, PartPlate.cpp:5950-5956).
    if (volumeType == int(Slic3r::NozzleVolumeType::nvtHybrid))
      volumeType = int(Slic3r::NozzleVolumeType::nvtStandard);
    out[f] = volumeType;
  }
  return out;
}

QStringList MultiNozzleService::validateAssignment(
    const MultiNozzleProfile &profile, const std::vector<int> &extruderMap,
    const std::vector<int> &nozzleMap, const std::vector<int> &volumeMap,
    const std::vector<FilamentRequirement> &requirements)
{
  QStringList warnings;
  const int extruderCount = std::max(1, profile.extruders.size() > 0
                                            ? int(profile.extruders.size())
                                            : 1);
  if (extruderMap.empty())
  {
    warnings << QStringLiteral("filament map is empty");
    return warnings;
  }
  for (int f = 0; f < int(extruderMap.size()); ++f)
  {
    const int extruderId = extruderMap[size_t(f)];
    if (extruderId < 1 || extruderId > extruderCount)
    {
      warnings << QStringLiteral("filament %1 maps to unknown extruder %2")
                      .arg(f + 1)
                      .arg(extruderId);
      continue;
    }
    const NozzleCapability &cap = profile.extruders[size_t(extruderId - 1)];
    // Requirement lookup for the slot (empty vector = unconstrained).
    FilamentRequirement req;
    for (const FilamentRequirement &r : requirements)
      if (r.filamentId == f)
      {
        req = r;
        break;
      }
    if (req.requiredHeight > 0.0 && cap.printableHeight > 0.0
        && req.requiredHeight > cap.printableHeight + 1e-6)
      warnings << QStringLiteral(
                       "filament %1 prints to %2 mm but extruder %3 only "
                       "reaches %4 mm")
                      .arg(f + 1)
                      .arg(req.requiredHeight, 0, 'f', 1)
                      .arg(extruderId)
                      .arg(cap.printableHeight, 0, 'f', 1);
    if (!footprintInsideArea(req, cap))
      warnings << QStringLiteral(
                       "filament %1 footprint exceeds extruder %2 printable area")
                      .arg(f + 1)
                      .arg(extruderId);
    if (req.requiredDiameter > 0.0 && cap.diameter > 0.0
        && std::abs(req.requiredDiameter - cap.diameter) > kDiameterEpsilon)
      warnings << QStringLiteral("filament %1 needs a %2 mm nozzle but extruder "
                                 "%3 carries %4 mm")
                      .arg(f + 1)
                      .arg(req.requiredDiameter, 0, 'f', 2)
                      .arg(extruderId)
                      .arg(cap.diameter, 0, 'f', 2);
    if (req.preferredVolumeType >= 0 && cap.volumeType != req.preferredVolumeType
        && cap.volumeType != int(Slic3r::NozzleVolumeType::nvtHybrid))
      warnings << QStringLiteral("filament %1 needs nozzle volume type %2 but "
                                 "extruder %3 is %4")
                      .arg(f + 1)
                      .arg(req.preferredVolumeType)
                      .arg(extruderId)
                      .arg(cap.volumeType);
    // Nozzle-group validity: the 0-based group must exist on the assigned
    // extruder (single-nozzle extruders keep group == extruder-1).
    if (f < nozzleMap.size())
    {
      const int group = nozzleMap[size_t(f)];
      const int minGroup = extruderId - 1;
      const int maxGroup = extruderId - 2 + std::max(1, cap.maxNozzleCount);
      if (group < 0 || group < minGroup || group > maxGroup)
        warnings << QStringLiteral("filament %1 maps to nozzle group %2 which "
                                   "does not belong to extruder %3")
                      .arg(f + 1)
                      .arg(group)
                      .arg(extruderId);
    }
    // Volume-type validity: values must be real NozzleVolumeType ids.
    if (f < volumeMap.size())
    {
      const int v = volumeMap[size_t(f)];
      if (v < 0 || v > int(Slic3r::nvtMaxNozzleVolumeType) || v == int(Slic3r::nvtHybrid))
        warnings << QStringLiteral("filament %1 carries invalid nozzle volume "
                                   "type %2")
                      .arg(f + 1)
                      .arg(v);
    }
  }
  return warnings;
}

}  // namespace OWzx
