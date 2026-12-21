#include "FilamentLedger.h"
// Include libslic3r headers BEFORE Qt to avoid Qt's `emit` macro colliding
// with libslic3r headers.
#include <libslic3r/GCode/GCodeProcessor.hpp>
#include <libslic3r/BeltTransform.hpp>
#include <libslic3r/Print.hpp>
#include <libslic3r/PrintConfig.hpp>
#include <libslic3r/GCode/ThumbnailData.hpp>

#include "SliceArtifactExtractor.h"

#include <QImage>

#include <libslic3r/LocalesUtils.hpp>  // string_to_double_decimal_point

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <set>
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

// GCodeViewer.cpp:1428-1530, 1676-1703. Machine Z is belt travel, so
// testing the raw vertices against a Cartesian bed gives false failures.
// Reconstruct the designed-view bounds without building viewer geometry.
bool beltPathsInside(const Slic3r::Print &print, const Slic3r::GCodeProcessorResult &result)
{
  using namespace Slic3r;
  auto inverse = BeltTransformPipeline::build_gcode_back_transform(print.config());
  inverse.translate(Vec3d(0., 0., -double(result.belt_z_origin)));
  BoundingBoxf3 model, bed, paths;
  const Vec3d origin = print.get_plate_origin();
  for (const auto &point : print.config().printable_area.values) {
    bed.merge(Vec3d(point.x() + origin.x(), point.y() + origin.y(), 0.));
    bed.merge(Vec3d(point.x() + origin.x(), point.y() + origin.y(), print.config().printable_height.value));
  }
  if (!bed.defined)
    return true;
  bed.offset(1.);
  const bool anchor = !inverse.matrix().isApprox(Transform3d::Identity().matrix());
  if (anchor)
    for (const auto *object : print.objects())
      for (const auto *instance : object->model_object()->instances)
        model.merge(object->model_object()->instance_bounding_box(*instance));

  // Align the body to the model's minimum corner. Support-only prints
  // fall back to all extrusions above the prime layer. Clipping Y removes
  // stray purge moves only when at least half the samples remain.
  struct Anchor {
    BoundingBoxf3 full, clipped;
    size_t count = 0, kept = 0;
    void add(const Vec3d &point, const BoundingBoxf3 &model)
    {
      full.merge(point);
      ++count;
      if (point.y() >= model.min.y() - 10. && point.y() <= model.max.y() + 10.) {
        clipped.merge(point);
        ++kept;
      }
    }
  } body, all;
  for (const auto &move : result.moves) {
    if (move.type != EMoveType::Extrude)
      continue;
    const auto role = move.extrusion_role;
    const Vec3d point = inverse * move.position.cast<double>();
    if (role != erNone && role != erCustom)
      paths.merge(point);
    if (!model.defined || move.layer_id < 1)
      continue;
    all.add(point, model);
    if (role != erSupportMaterial && role != erSupportMaterialInterface && role != erSupportTransition
        && role != erSkirt && role != erBrim && role != erWipeTower)
      body.add(point, model);
  }
  if (!paths.defined)
    return true;
  const auto &reference = body.count ? body : all;
  if (reference.count) {
    const auto &box = 2 * reference.kept >= reference.count ? reference.clipped : reference.full;
    paths.translate(model.min - box.min);
  }
  return bed.contains(paths.min) && bed.contains(paths.max);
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
  // Match libslic3r get_time_dhms() in the exported G-code, including at minute boundaries.
  if (!std::isfinite(seconds) || seconds >= static_cast<double>(std::numeric_limits<qint64>::max()))
    return {};
  const auto totalSeconds = static_cast<qint64>(std::max(0.0, seconds));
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
  const auto &config = print.config();
  const auto positive = [](const auto &column, size_t id, double fallback) {
    const auto &values = column.values;
    if (id < values.size() && values[id] > 0.)
      return double(values[id]);
    return !values.empty() && values.front() > 0. ? double(values.front()) : fallback;
  };
  const auto ledger = filamentLedger(processorResult.print_statistics,
      [&](size_t id) { return positive(config.filament_diameter, id, 1.75); },
      [&](size_t id) { return positive(config.filament_density, id, 1.24); });
  if (!ledger.empty()) {
    const int count = int(ledger.rbegin()->first + 1);
    out.perExtruderLengthMm.fill(0., count);
    out.perExtruderWeightG.fill(0., count);
    for (const auto &[id, row] : ledger) {
      out.perExtruderLengthMm[int(id)] = row.lengthMm;
      out.perExtruderWeightG[int(id)] = row.grams;
      out.flushWeightG += row.splitGrams[2];
      out.wipeTowerWeightG += row.splitGrams[3];
    }
  }
  return out;
}

Slic3r::ThumbnailData SliceArtifactExtractor::thumbnailDataFromImage(const QImage &source)
{
  Slic3r::ThumbnailData td;  // width=0/height=0/pixels empty (is_valid()==false)
  if (source.isNull())
    return td;
  // Qt's first scanline is the top row. The 3MF and G-code encoders treat
  // ThumbnailData as an OpenGL readback and reverse its rows when encoding.
  const QImage rgba = source.convertToFormat(QImage::Format_RGBA8888);
  const int w = rgba.width();
  const int h = rgba.height();
  if (w <= 0 || h <= 0)
    return td;
  td.width = static_cast<unsigned int>(w);
  td.height = static_cast<unsigned int>(h);
  td.pixels.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
  for (int y = 0; y < h; ++y)
  {
    const uchar *src = rgba.constScanLine(h - 1 - y);
    uchar *dst = td.pixels.data() + static_cast<size_t>(y) * w * 4;
    std::memcpy(dst, src, static_cast<size_t>(w) * 4);
  }
  return td;
}

Slic3r::ThumbnailsList SliceArtifactExtractor::thumbnailsFromImage(
    const QImage &source, const std::vector<Slic3r::Vec2d> &sizes)
{
  Slic3r::ThumbnailsList out;
  if (source.isNull() || sizes.empty())
    return out;
  out.reserve(sizes.size());
  for (const Slic3r::Vec2d &size : sizes)
  {
    const int w = int(std::lround(size.x()));
    const int h = int(std::lround(size.y()));
    if (w <= 0 || h <= 0)
      continue;
    // Qt::SmoothTransformation is the quality match for the upstream 3D-scene
    // offscreen renders (no nearest-neighbor aliasing in the packed PNGs).
    const QImage scaled = source.scaled(w, h, Qt::IgnoreAspectRatio,
                                        Qt::SmoothTransformation);
    out.push_back(thumbnailDataFromImage(scaled));
  }
  return out;
}

QString SliceArtifactExtractor::exportBlockReason(const SliceOutputChecks &checks)
{
  if (checks.gcodeCheckErrorCode & (1 << 11))
    return QObject::tr("Printed mass exceeds the printer limit (machine_max_printed_mass)");
  if (checks.toolpathOutside || (checks.gcodeCheckErrorCode & 0xf))
    return QObject::tr("G-code exceeds the printable area or height");
  if (checks.filamentConflict)
    return QObject::tr("The first-layer filament is incompatible with the selected bed");
  if (checks.gcodeCheckErrorCode)
    return QObject::tr("G-code check failed (code %1)").arg(checks.gcodeCheckErrorCode);
  return {};
}

PlateSliceExportInfo SliceArtifactExtractor::extractSliceInfo(
    const Slic3r::Print &print,
    const Slic3r::GCodeProcessorResult &processorResult)
{
  PlateSliceExportInfo info;
  info.valid = true;

  // prediction: upstream PartPlate.cpp:8468-8470 — (int) modes[Normal].time.
  info.predictionSeconds = double(processorResult.print_statistics.modes[0].time);
  // weight: upstream PartPlate.cpp:8485-8489 — print_statistics.total_weight
  // formatted "%.2f" by the writer side; fall back to the per-filament sum
  // (previous-gcode loads never have a live Print total, mirror of the
  // PrintEstimatedStatistics weight path).
  const Slic3r::PrintStatistics &printStats = print.print_statistics();
  info.weightGrams = printStats.total_weight;
  info.firstLayerTimeSeconds = double(processorResult.initial_layer_time);
  // support_used / label_object_enabled / toolpath_outside: upstream
  // PartPlate.cpp:8472,8475,8490.
  info.supportUsed = print.is_support_used();
  info.labelObjectEnabled = processorResult.label_object_enabled;
  info.toolpathOutside = processorResult.toolpath_outside;
  if (print.config().belt_printer.value && processorResult.belt_tilt_angle > 0.f)
    info.toolpathOutside |= !beltPathsInside(print, processorResult);
  info.gcodeCheckErrorCode = processorResult.gcode_check_result.error_code;
  info.filamentConflict = !processorResult.filament_printable_reuslt.conflict_filament.empty();
  info.printerModelId = QString::fromStdString(print.config().printer_model.value);

  // Per-filament rows. Usage volumes come from
  // print_statistics.total_volumes_per_extruder exactly like upstream
  // PlateData::parse_filament_info (bbs_3mf.cpp:729); type/color/tray id are
  // resolved from the print config like upstream Plater::export_3mf
  // (Plater.cpp:20640-20655). used_m/used_g use the upstream koef/section-area
  // math so the numbers match what other slicers write.
  const auto &diameters = processorResult.filament_diameters;
  const auto &densities = processorResult.filament_densities;
  const std::vector<std::string> &filaTypes = print.config().filament_type.values;
  const std::vector<std::string> &filaColors = print.config().filament_colour.values;
  // PartPlate.cpp:8595-8615. Only ToolOrdering knows which virtual slots
  // reached a layer. Capture their rows before this Print can be reused.
  const auto &usedMixed = processorResult.used_mixed_filaments.empty()
      ? print.get_slice_used_mixed_filaments() : processorResult.used_mixed_filaments;
  const auto &components = print.config().filament_mixed_components.values;
  for (unsigned int fid : usedMixed)
  {
    auto &mixed = info.usedMixedFilaments[int(fid)];
    if (fid < filaTypes.size())
      mixed.type = filaTypes[fid];
    if (fid < filaColors.size())
      mixed.color = filaColors[fid];
    if (fid < components.size())
      mixed.components = components[fid];
  }

  const Slic3r::ConfigOptionStrings *filaIds =
      print.full_print_config().opt<Slic3r::ConfigOptionStrings>("filament_settings_id");
  const Slic3r::ConfigOptionStrings *trayIds =
      print.full_print_config().opt<Slic3r::ConfigOptionStrings>("filament_ids");

  auto usedFilamentFromVolume = [&diameters, &densities](double volume, int extruderId) {
    constexpr double koef = 0.001;
    const double diam = (extruderId >= 0 && extruderId < int(diameters.size()))
                            ? diameters[size_t(extruderId)] : 1.75;
    const double dens = (extruderId >= 0 && extruderId < int(densities.size()))
                            ? densities[size_t(extruderId)] : 1.24;
    const double sectionArea = PI * (0.5 * diam) * (0.5 * diam);
    const double usedM = sectionArea < EPSILON ? 0.0 : koef * volume / sectionArea;
    const double usedG = volume * dens * koef;
    return std::pair<double, double>{usedM, usedG};
  };

  for (const auto &it : processorResult.print_statistics.total_volumes_per_extruder)
  {
    SliceFilamentUsage usage;
    usage.id = it.first;
    const auto [usedM, usedG] = usedFilamentFromVolume(it.second, usage.id);
    usage.usedM = usedM;
    usage.usedG = usedG;

    auto modelVolumeIt =
        processorResult.print_statistics.model_volumes_per_extruder.find(it.first);
    auto supportVolumeIt =
        processorResult.print_statistics.support_volumes_per_extruder.find(it.first);
    usage.usedForObject =
        modelVolumeIt != processorResult.print_statistics.model_volumes_per_extruder.end()
        && modelVolumeIt->second > EPSILON;
    usage.usedForSupport =
        supportVolumeIt != processorResult.print_statistics.support_volumes_per_extruder.end()
        && supportVolumeIt->second > EPSILON;

    const size_t slot = size_t(usage.id);
    if (slot < filaTypes.size())
      usage.type = QString::fromStdString(filaTypes[slot]);
    if (usage.type.isEmpty())
      usage.type = QStringLiteral("Unknown");
    if (slot < filaColors.size() && !filaColors[slot].empty())
      usage.color = QString::fromStdString(filaColors[slot]);
    if (usage.color.isEmpty())
      usage.color = QStringLiteral("#FFFFFF");
    if (trayIds && slot < trayIds->values.size())
      usage.filamentId = QString::fromStdString(trayIds->values[slot]);
    else if (filaIds && slot < filaIds->values.size())
      usage.filamentId = QString::fromStdString(filaIds->values[slot]);

    info.filaments.append(usage);
  }

  // ── Multi-nozzle batch A: nozzle grouping capture (upstream
  // PlateData::parse_filament_info, bbs_3mf.cpp:746-784). The engine stores
  // its per-filament→nozzle grouping on the GCodeProcessorResult
  // (GCode.cpp:3068), so the capture stamps each filament's logical nozzle
  // assignment and carries the layer-aware result for the .gcode.3mf writer.
  if (processorResult.nozzle_group_result)
  {
    const Slic3r::MultiNozzleUtils::NozzleGroupResultBase &groupResult =
        *processorResult.nozzle_group_result;
    for (SliceFilamentUsage &usage : info.filaments)
    {
      const std::vector<Slic3r::MultiNozzleUtils::NozzleInfo> nozzlesForFilament =
          groupResult.get_nozzles_for_filament(usage.id);
      if (nozzlesForFilament.empty())
        continue;
      std::set<int> groupIds;
      std::set<double> diameters;
      std::set<Slic3r::NozzleVolumeType> volumeTypes;
      for (const Slic3r::MultiNozzleUtils::NozzleInfo &nozzle : nozzlesForFilament)
      {
        groupIds.insert(nozzle.group_id);
        diameters.insert(Slic3r::string_to_double_decimal_point(nozzle.diameter));
        volumeTypes.insert(nozzle.volume_type);
      }
      for (int group : groupIds)
        usage.groupIds.append(group);
      if (!diameters.empty())
        usage.nozzleDiameter = *diameters.begin();
      if (volumeTypes.size() > 1)
        usage.nozzleVolumeType =
            QString::fromStdString(Slic3r::get_nozzle_volume_type_string(Slic3r::nvtHybrid));
      else if (!volumeTypes.empty())
        usage.nozzleVolumeType = QString::fromStdString(
            Slic3r::get_nozzle_volume_type_string(*volumeTypes.begin()));
    }

    // Used nozzle list (plain-value capture for QML/ViewModel consumption).
    for (const Slic3r::MultiNozzleUtils::NozzleInfo &usedNozzle :
         groupResult.get_used_nozzles_in_extruder())
    {
      PlateSliceExportInfo::SliceNozzleInfo captured;
      captured.groupId = usedNozzle.group_id;
      captured.extruderId = usedNozzle.extruder_id;
      captured.diameter = Slic3r::string_to_double_decimal_point(usedNozzle.diameter);
      captured.volumeType = int(usedNozzle.volume_type);
      info.nozzles.append(captured);
    }
    info.enableFilamentDynamicMap = groupResult.is_support_dynamic_nozzle_map();

    // Carry the layer-aware result by value (upstream bbs_3mf.cpp:780-784);
    // a device-side StaticNozzleGroupResult loaded from a 3mf is not
    // re-serialized, mirroring the upstream dynamic_pointer_cast gate.
    if (auto layered = std::dynamic_pointer_cast<Slic3r::MultiNozzleUtils::LayeredNozzleGroupResult>(
            processorResult.nozzle_group_result))
    {
      info.nozzleGroupResult = *layered;
    }
  }

  // Authoritative post-slice filament maps (upstream store_to_3mf_structure
  // PartPlate.cpp:8527 plate_data_item->filament_maps = get_filament_maps(),
  // including the auto-mode engine write-back).
  info.filamentMapMode = int(print.get_filament_map_mode());
  {
    const std::vector<int> maps = print.get_filament_maps();
    info.filamentMaps.reserve(int(maps.size()));
    for (int m : maps)
      info.filamentMaps.append(m);
  }

  // Weight fallback: a G-code loaded from a previous file carries the per-slot
  // volumes but no Print statistics, so derive the total from the rows.
  if (info.weightGrams <= 0.0)
  {
    for (const SliceFilamentUsage &usage : info.filaments)
      info.weightGrams += usage.usedG;
  }

  for (const Slic3r::GCodeProcessorResult::SliceWarning &warning :
       processorResult.warnings)
  {
    info.warnings.append(SliceExportWarning{
        QString::fromStdString(warning.msg), warning.level,
        QString::fromStdString(warning.error_code)});
  }

  // layer_filaments: filament sequence -> layer ranges. Sorted by first range
  // start for byte-stable exports (upstream iterates the unordered_map).
  using LayerFilaments =
      std::unordered_map<std::vector<unsigned int>,
                         std::vector<std::pair<int, int>>,
                         Slic3r::GCodeProcessorResult::FilamentSequenceHash>;
  const LayerFilaments &layerFilaments = processorResult.layer_filaments;
  for (const auto &entry : layerFilaments)
  {
    QVector<int> sequence;
    sequence.reserve(int(entry.first.size()));
    for (unsigned int id : entry.first)
      sequence.append(int(id));
    QVector<QPair<int, int>> ranges;
    ranges.reserve(int(entry.second.size()));
    for (const auto &range : entry.second)
      ranges.append({range.first, range.second});
    info.layerFilaments.append({sequence, ranges});
  }
  std::sort(info.layerFilaments.begin(), info.layerFilaments.end(),
            [](const auto &a, const auto &b) {
              return a.first < b.first;
            });

  // post_process snapshot (batch 4A): the export worker may not touch the
  // GUI-owned persistent Print, so carry the script list + the SLIC3R_* env
  // the scripts observe (mirrors DynamicPrintConfig::setenv_, Config.cpp:811)
  // out of the worker. Only captured when scripts are configured, so the
  // common no-scripts export skips the config walk entirely.
  const Slic3r::ConfigOptionStrings *postProcess =
      print.full_print_config().opt<Slic3r::ConfigOptionStrings>("post_process");
  if (postProcess && !postProcess->values.empty())
  {
    for (const std::string &line : postProcess->values)
      info.postProcessScripts.append(QString::fromStdString(line));
    for (const std::string &key : print.full_print_config().keys())
    {
      QString envName = QStringLiteral("SLIC3R_") + QString::fromStdString(key);
      envName = envName.toUpper();
      info.postProcessEnv.insert(
          envName,
          QString::fromStdString(print.full_print_config().opt_serialize(key)));
    }
    info.postProcessEnv.insert(QStringLiteral("SLIC3R_PP_HOST"),
                               QStringLiteral("File"));
  }

  return info;
}

} // namespace OWzx
