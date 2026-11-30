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
  const float bodyWidth = float(printConfig.prime_tower_width.value);
  const float bodyDepth = wtData.depth;
  const float brimWidth = wtData.brim_width;

  out.valid = true;
  out.width = bodyWidth + 2.0f * brimWidth;
  out.depth = bodyDepth + 2.0f * brimWidth;
  out.height = wtData.height;
  out.brimWidth = brimWidth;
  out.x = towerX + bodyWidth * 0.5f;
  out.z = towerY + bodyDepth * 0.5f;
  out.hasRealMesh = false;
  return out;
}

FilamentMapResult SliceArtifactExtractor::extractFilamentMap(const Slic3r::Print &print)
{
  Q_UNUSED(print);
  FilamentMapResult out{};
  out.valid = false;
  return out;
}

SliceResultSummary SliceArtifactExtractor::extractResultSummary(
    const Slic3r::Print &print,
    const Slic3r::GCodeProcessorResult &processorResult)
{
  SliceResultSummary out;
  out.estimatedTimeLabel = formatDurationLabel(processorResult.print_statistics.modes[0].time);

  const auto &printStats = print.print_statistics();
  if (printStats.total_weight > 0.0)
    out.resultWeightLabel = QStringLiteral("%1 g").arg(QString::number(printStats.total_weight, 'f', 2));
  if (printStats.total_used_filament > 0.0)
    out.resultFilamentLabel = QStringLiteral("%1 m").arg(QString::number(printStats.total_used_filament / 1000.0, 'f', 2));

  int layerCount = 0;
  for (const Slic3r::PrintObject *obj : print.objects())
    layerCount += static_cast<int>(obj->total_layer_count());
  out.layerCount = layerCount;

  if (printStats.total_cost > 0.0)
    out.resultCostLabel = QStringLiteral("$%1").arg(QString::number(printStats.total_cost, 'f', 2));

  return out;
}

} // namespace OWzx
