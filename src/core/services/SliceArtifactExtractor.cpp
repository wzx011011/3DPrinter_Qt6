// Include libslic3r headers BEFORE Qt to avoid Qt's `emit` macro colliding
// with libslic3r headers.
#include <libslic3r/GCode/GCodeProcessor.hpp>
#include <libslic3r/Print.hpp>
#include <libslic3r/PrintConfig.hpp>

#include "SliceArtifactExtractor.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

namespace OWzx
{
namespace
{
template <typename PolygonLike>
void appendPolygonOutline(const PolygonLike &polygon, std::vector<float> &out, float y)
{
  if (polygon.points.size() < 2)
    return;
  for (size_t i = 0; i < polygon.points.size(); ++i)
  {
    const auto &a = polygon.points[i];
    const auto &b = polygon.points[(i + 1) % polygon.points.size()];
    // AXES-ROT: scene Z negates the slic3r depth axis.
    out.push_back(float(Slic3r::unscaled<double>(a.x())));
    out.push_back(y);
    out.push_back(-float(Slic3r::unscaled<double>(a.y())));
    out.push_back(float(Slic3r::unscaled<double>(b.x())));
    out.push_back(y);
    out.push_back(-float(Slic3r::unscaled<double>(b.y())));
  }
}

template <typename PolygonLike>
void appendPolygonFan(const PolygonLike &polygon, std::vector<float> &out, float y)
{
  if (polygon.points.size() < 3)
    return;
  const auto &origin = polygon.points.front();
  for (size_t i = 1; i + 1 < polygon.points.size(); ++i)
  {
    const auto &a = polygon.points[i];
    const auto &b = polygon.points[i + 1];
    for (const auto *point : {&origin, &a, &b})
    {
      out.push_back(float(Slic3r::unscaled<double>(point->x())));
      out.push_back(y);
      out.push_back(-float(Slic3r::unscaled<double>(point->y())));
    }
  }
}
} // namespace

StepTimelineRecorder::StepTimelineRecorder(std::shared_ptr<std::vector<SliceStepTiming>> timelineSink)
    : sink(std::move(timelineSink))
{
  timer.start();
}

void StepTimelineRecorder::record(const QString &key, const QString &text, int percent)
{
  std::lock_guard<std::mutex> lock(mutex);
  for (SliceStepTiming &entry : *sink)
  {
    if (entry.key == key)
    {
      ++entry.count;
      return;
    }
  }
  sink->push_back(SliceStepTiming{key, text, percent, timer.elapsed(), 1});
}

QString SliceArtifactExtractor::stepKeyForEngineText(const std::string &rawText)
{
  const QString text = QString::fromUtf8(rawText.c_str());
  static const std::vector<std::pair<const char *, const char *>> kPrefixRules = {
      {"Slicing mesh", "mesh_slicing"},
      {"Generating walls", "perimeters"},
      {"Generating infill regions", "infill_regions"},
      {"Generating infill toolpath", "infill_toolpath"},
      {"Z contouring", "z_contouring"},
      {"Z contoured layer", "z_contouring"},
      {"Detect overhangs for auto-lift", "overhang_lift"},
      {"Checking support necessity", "support"},
      {"Support:", "support"},
      {"Generating support", "support"},
      {"Optimizing toolpath", "path_optimization"},
      {"Generating skirt & brim", "skirt_brim"},
      {"Generating G-code", "gcode_export"},
      {"Exporting G-code", "gcode_export"},
  };
  for (const auto &rule : kPrefixRules)
  {
    if (text.startsWith(QLatin1String(rule.first)))
      return QLatin1String(rule.second);
  }
  QString sanitized;
  sanitized.reserve(qMin<qsizetype>(text.size(), 48));
  for (const QChar ch : text.left(48))
  {
    const ushort u = ch.unicode();
    if ((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9'))
      sanitized.append(ch.toLower());
    else if (!sanitized.endsWith(QLatin1Char('_')))
      sanitized.append(QLatin1Char('_'));
  }
  while (sanitized.endsWith(QLatin1Char('_')))
    sanitized.chop(1);
  return QStringLiteral("unknown_") + sanitized;
}

QString SliceArtifactExtractor::formatDurationLabel(double seconds)
{
  const qint64 totalSeconds = std::max<qint64>(0, qRound64(seconds));
  const qint64 hours = totalSeconds / 3600;
  const qint64 minutes = (totalSeconds % 3600) / 60;
  const qint64 secs = totalSeconds % 60;
  return QStringLiteral("%1:%2:%3")
      .arg(hours, 2, 10, QChar('0'))
      .arg(minutes, 2, 10, QChar('0'))
      .arg(secs, 2, 10, QChar('0'));
}

SequentialPrintClearance SliceArtifactExtractor::packSequentialClearance(
    const Slic3r::Polygons &collision,
    const std::vector<std::pair<Slic3r::Polygon, float>> &height)
{
  SequentialPrintClearance out;
  for (const auto &polygon : collision)
  {
    appendPolygonOutline(polygon, out.collisionOutline, 0.025f);
    appendPolygonFan(polygon, out.collisionFill, 0.0125f);
  }
  for (const auto &entry : height)
    appendPolygonFan(entry.first, out.heightFill, entry.second);
  out.valid = !out.collisionOutline.empty() || !out.heightFill.empty();
  return out;
}

WipeTowerGeometry SliceArtifactExtractor::extractWipeTowerGeometry(
    const Slic3r::Print &print,
    int targetPlateIndex)
{
  WipeTowerGeometry out{};
  if (!print.has_wipe_tower())
    return out;

  const Slic3r::WipeTowerData &wtData = print.wipe_tower_data();
  const Slic3r::PrintConfig &printConfig = print.config();
  const Slic3r::Vec3d plateOrigin = print.get_plate_origin();
  const int plateIndex = targetPlateIndex >= 0 ? targetPlateIndex : 0;
  const float towerX = float(printConfig.wipe_tower_x.get_at(plateIndex) + plateOrigin(0));
  const float towerY = float(printConfig.wipe_tower_y.get_at(plateIndex) + plateOrigin(1));
  const float bodyWidth = wtData.width > 0.f
      ? wtData.width
      : float(printConfig.prime_tower_width.value);
  const float bodyDepth = wtData.depth;
  const float brimWidth = wtData.brim_width;

  out.valid = true;
  out.width = bodyWidth + 2.0f * brimWidth;
  out.depth = bodyDepth + 2.0f * brimWidth;
  out.height = wtData.height;
  out.brimWidth = brimWidth;
  out.ribOffsetX = wtData.rib_offset.x();
  out.ribOffsetY = wtData.rib_offset.y();
  out.x = towerX + bodyWidth * 0.5f;
  out.z = towerY + bodyDepth * 0.5f;
  out.hasRealMesh = false;

  if (wtData.wipe_tower_mesh_data.has_value())
  {
    const auto &meshData = *wtData.wipe_tower_mesh_data;
    Slic3r::TriangleMesh merged = meshData.real_wipe_tower_mesh;
    if (!meshData.real_brim_mesh.empty())
      merged.merge(meshData.real_brim_mesh);
    if (!merged.empty() && !merged.its.indices.empty())
    {
      const double rotDeg = printConfig.wipe_tower_rotation_angle.value;
      if (std::abs(rotDeg) > 1e-6)
        merged.rotate_z(float(Slic3r::Geometry::deg2rad(rotDeg)));
      merged.translate(towerX, towerY, 0.f);
      const auto &verts = merged.its.vertices;
      const auto &indices = merged.its.indices;
      out.meshVertices.reserve(indices.size() * 9);
      for (const stl_triangle_vertex_indices &tri : indices)
      {
        for (int k = 0; k < 3; ++k)
        {
          const int vi = tri(k);
          if (vi < 0 || size_t(vi) >= verts.size())
            continue;
          const stl_vertex &v = verts[size_t(vi)];
          out.meshVertices.push_back(v.x());
          out.meshVertices.push_back(v.y());
          out.meshVertices.push_back(v.z());
        }
      }
      out.hasRealMesh = (out.meshVertices.size() >= 9 && (out.meshVertices.size() % 9 == 0));
    }
  }
  return out;
}

FilamentMapResult SliceArtifactExtractor::extractFilamentMap(const Slic3r::Print &print)
{
  FilamentMapResult out{};
  const Slic3r::FilamentMapMode mode = print.get_filament_map_mode();
  const std::vector<int> maps = print.get_filament_maps();
  // Upstream Print.cpp:2484-2491: auto-recommendation only runs when the
  // resolved mode is < fmmManual; Manual mode leaves valid=false.
  if (mode < Slic3r::fmmManual && !maps.empty())
  {
    out.valid = true;
    out.mode = static_cast<OWzx::FilamentMapMode>(int(mode));
    out.maps = maps;
  }
  return out;
}

SliceResultSummary SliceArtifactExtractor::extractResultSummary(
    const Slic3r::Print &print,
    const Slic3r::GCodeProcessorResult &processorResult)
{
  SliceResultSummary out;
  out.estimatedTimeLabel = formatDurationLabel(processorResult.print_statistics.modes[0].time);
  const double stealthSecs = processorResult.print_statistics.modes[1].time;
  if (stealthSecs > 0.0)
    out.stealthTimeLabel = formatDurationLabel(stealthSecs);

  const auto &printStats = print.print_statistics();
  if (printStats.total_weight > 0.0)
    out.resultWeightLabel = QStringLiteral("%1 g").arg(QString::number(printStats.total_weight, 'f', 2));
  if (printStats.total_used_filament > 0.0)
    out.resultFilamentLabel = QStringLiteral("%1 m").arg(QString::number(printStats.total_used_filament / 1000.0, 'f', 2));

  // Count distinct extruded Z layers across the plate instead of summing
  // PrintObject::total_layer_count() (which multiplied by N objects on a plate).
  int layerCount = 0;
  {
    float lastLayerZ = -1e9f;
    for (const Slic3r::GCodeProcessorResult::MoveVertex &mv : processorResult.moves)
    {
      if (mv.type != Slic3r::EMoveType::Extrude || mv.width <= 0.f || mv.height <= 0.f)
        continue;
      const float z = mv.position.z();
      if (layerCount == 0 || std::abs(z - lastLayerZ) > 1e-3f)
      {
        ++layerCount;
        lastLayerZ = z;
      }
    }
    if (layerCount == 0)
    {
      for (const Slic3r::PrintObject *obj : print.objects())
        layerCount = std::max(layerCount, static_cast<int>(obj->total_layer_count()));
    }
  }
  out.layerCount = layerCount;

  if (printStats.total_cost > 0.0)
    out.resultCostLabel = QStringLiteral("$%1").arg(QString::number(printStats.total_cost, 'f', 2));

  out.totalToolchanges = printStats.total_toolchanges;
  out.wipeTowerWeightG = printStats.total_wipe_tower_filament;

  // Per-extruder length (mm) and weight (g) from print_statistics + filament
  // diameters/densities (upstream PrintStatistics::filament_stats +
  // GCodeProcessorResult::PrintEstimatedStatistics).
  const auto &diameters = print.config().filament_diameter.values;
  const auto &densities = print.config().filament_density.values;
  size_t maxSlot = 0;
  for (const auto &kv : printStats.filament_stats)
    maxSlot = std::max(maxSlot, kv.first + 1);
  for (const auto &kv : processorResult.print_statistics.total_volumes_per_extruder)
    maxSlot = std::max(maxSlot, size_t(kv.first) + 1);
  if (maxSlot > 0)
  {
    out.perExtruderLengthMm.fill(0.0, int(maxSlot));
    out.perExtruderWeightG.fill(0.0, int(maxSlot));
    for (const auto &kv : printStats.filament_stats)
    {
      const size_t id = kv.first;
      const double lengthMm = kv.second;
      out.perExtruderLengthMm[int(id)] = lengthMm;
      const double diam = (id < diameters.size() && diameters[id] > 0.0)
          ? diameters[id]
          : (!diameters.empty() && diameters.front() > 0.0 ? diameters.front() : 1.75);
      const double dens = (id < densities.size() && densities[id] > 0.0)
          ? densities[id]
          : (!densities.empty() && densities.front() > 0.0 ? densities.front() : 1.24);
      const double areaMm2 = 0.25 * 3.14159265358979323846 * diam * diam;
      out.perExtruderWeightG[int(id)] = (lengthMm * areaMm2 / 1000.0) * dens;
    }
    for (const auto &kv : processorResult.print_statistics.total_volumes_per_extruder)
    {
      const size_t id = kv.first;
      if (out.perExtruderLengthMm[int(id)] <= 0.0 && kv.second > 0.0)
      {
        const double diam = (id < diameters.size() && diameters[id] > 0.0)
            ? diameters[id]
            : (!diameters.empty() && diameters.front() > 0.0 ? diameters.front() : 1.75);
        const double dens = (id < densities.size() && densities[id] > 0.0)
            ? densities[id]
            : (!densities.empty() && densities.front() > 0.0 ? densities.front() : 1.24);
        const double areaMm2 = 0.25 * 3.14159265358979323846 * diam * diam;
        out.perExtruderLengthMm[int(id)] = kv.second / std::max(1e-6, areaMm2);
        out.perExtruderWeightG[int(id)] = (kv.second / 1000.0) * dens;
      }
    }
  }
  double totalFlushMm3 = 0.0;
  for (const auto &kv : processorResult.print_statistics.flush_per_filament)
  {
    const size_t id = kv.first;
    const double dens = (id < densities.size() && densities[id] > 0.0)
        ? densities[id]
        : (!densities.empty() && densities.front() > 0.0 ? densities.front() : 1.24);
    totalFlushMm3 += (kv.second / 1000.0) * dens;
  }
  out.flushWeightG = totalFlushMm3;

  return out;
}

} // namespace OWzx
