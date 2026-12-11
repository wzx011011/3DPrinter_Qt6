#pragma once

#include "core/services/SliceService.h"

#include <QElapsedTimer>
#include <QString>

#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace Slic3r
{
class Print;
struct GCodeProcessorResult;
}

namespace OWzx
{

inline constexpr const char *kStepTimelineDoneKey = "done";

// Thread-safe per-activation step profiler shared with Print::set_status_callback.
struct StepTimelineRecorder
{
  QElapsedTimer timer;
  std::shared_ptr<std::vector<SliceStepTiming>> sink;
  std::mutex mutex;

  explicit StepTimelineRecorder(std::shared_ptr<std::vector<SliceStepTiming>> timelineSink);
  void record(const QString &key, const QString &text, int percent);
};

struct SliceResultSummary
{
  QString estimatedTimeLabel;
  QString stealthTimeLabel;
  QString resultWeightLabel;
  QString resultFilamentLabel;
  QString resultCostLabel;
  int layerCount = 0;
  double wipeTowerWeightG = 0.0;
  double flushWeightG = 0.0;
  int totalToolchanges = 0;
  QVector<double> perExtruderLengthMm;
  QVector<double> perExtruderWeightG;
};

class SliceArtifactExtractor
{
public:
  static QString stepKeyForEngineText(const std::string &rawText);
  static QString formatDurationLabel(double seconds);

  static SequentialPrintClearance packSequentialClearance(
      const Slic3r::Polygons &collision,
      const std::vector<std::pair<Slic3r::Polygon, float>> &height);

  static WipeTowerGeometry extractWipeTowerGeometry(
      const Slic3r::Print &print,
      int targetPlateIndex);

  static FilamentMapResult extractFilamentMap(const Slic3r::Print &print);

  static SliceResultSummary extractResultSummary(
      const Slic3r::Print &print,
      const Slic3r::GCodeProcessorResult &processorResult);
};

} // namespace OWzx
