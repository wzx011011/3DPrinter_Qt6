#pragma once

#include "core/model/SliceOutputChecks.h"
#include "core/services/SliceService.h"

#include <QElapsedTimer>
#include <QMap>
#include <QString>
#include <QVector>

#include <libslic3r/MultiNozzleUtils.hpp>

#include <memory>
#include <mutex>
#include <optional>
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

/// Batch 4A (slice_info): one per-filament row of the .gcode.3mf
/// `Metadata/slice_info.config` <filament/> list. Mirrors the
/// Slic3r::FilamentInfo subset the upstream writer serializes
/// (bbs_3mf.cpp _add_slice_info_config_file_to_archive):
/// id (0-based extruder, writer emits id+1), tray_info_idx, type, color,
/// used_m / used_g and the per-consumable usage flags.
struct SliceFilamentUsage
{
  int id = 0;              // 0-based extruder slot
  QString type;            // filament_type[id] (upstream get_filament_type)
  QString color;           // filament_colour[id]
  QString filamentId;      // filament_settings_id/filament_ids (tray_info_idx)
  double usedM = 0.0;      // used filament length (mm)
  double usedG = 0.0;      // used filament weight (g)
  bool usedForObject = false;
  bool usedForSupport = false;
  // Multi-nozzle batch A (upstream PlateData::parse_filament_info,
  // bbs_3mf.cpp:746-776): the logical nozzle(s) the filament uses, deduped +
  // sorted; the (matching-key rounded) nozzle diameter of the first nozzle
  // and the resolved per-filament volume-type string ("Hybrid" when the
  // filament spans mixed volume types). Empty type string = unset, the
  // slice_info writer then falls back to the per-extruder config value.
  QVector<int> groupIds;
  double nozzleDiameter = 0.0;
  QString nozzleVolumeType;
};

/// Batch 4A (slice_info): a SliceWarning POD mirror. GCodeProcessor.hpp is a
/// heavy include, so the capture keeps a plain value record and the export
/// converts into the real Slic3r::GCodeProcessorResult::SliceWarning.
struct SliceExportWarning
{
  QString msg;
  int level = 0;
  QString errorCode;   // upstream SliceWarning::error_code is a string
};

/// Batch 4A (slice_info): per-plate slice metadata captured BY VALUE in the
/// slice worker (Print + GCodeProcessorResult are both alive there) and
/// consumed at .gcode.3mf export time to populate PlateData the same way
/// upstream PartPlateList::store_to_3mf_structure + Plater::export_3mf do
/// (PartPlate.cpp:8466-8510, Plater.cpp:20640-20655). Plain value types only
/// cross the worker boundary (Frozen Decision 1); no Slic3r reference type.
struct PlateSliceExportInfo : SliceOutputChecks
{
  bool valid = false;
  /// print_statistics.modes[Normal].time (seconds) -> `prediction`.
  double predictionSeconds = 0.0;
  /// Print::print_statistics().total_weight (g) -> `weight`.
  double weightGrams = 0.0;
  /// GCodeProcessorResult::initial_layer_time (seconds) -> `first_layer_time`.
  double firstLayerTimeSeconds = 0.0;
  /// Print::is_support_used() -> `support_used`.
  bool supportUsed = false;
  /// GCodeProcessorResult::label_object_enabled -> `label_object_enabled`.
  bool labelObjectEnabled = false;
  /// printer_model config value (CP-DIALECT: CP presets carry the model id
  /// directly; upstream reads the vendor catalog model_id, which is empty
  /// for non-vendor printers, so the raw value is the honest superset).
  QString printerModelId;
  /// Actually-used extruder slots with per-slot stats (NOT just slot 0).
  QVector<SliceFilamentUsage> filaments;
  QVector<SliceExportWarning> warnings;
  /// layer_filaments: filament sequence -> [startLayer, endLayer] ranges,
  /// <layer_filament_lists> source. Captured in a deterministic (sorted)
  /// order so exports are byte-stable.
  QVector<QPair<QVector<int>, QVector<QPair<int, int>>>> layerFilaments;
  /// Resolved-config `post_process` script lines (batch 4A): consumed by the
  /// G-code export worker to run scripts on the exported file (upstream
  /// BackgroundSlicingProcess::finalize_gcode). Captured here because the
  /// export worker may not touch the GUI-owned persistent Print.
  QStringList postProcessScripts;
  /// SLIC3R_* env snapshot for post-processing scripts (key -> serialized
  /// config value, mirrors DynamicPrintConfig::setenv_, Config.cpp:811).
  /// Captured only when post_process is non-empty.
  QHash<QString, QString> postProcessEnv;

  // ── Multi-nozzle batch A: nozzle grouping capture ──────────────────────
  /// One used logical nozzle of the plate (upstream MultiNozzleUtils::NozzleInfo
  /// subset, captured as plain values for QML/ViewModel consumption). groupId
  /// is 0-based; extruderId is the 0-based logical extruder (upstream stores
  /// 0-based in NozzleInfo and emits +1 at the XML boundary).
  struct SliceNozzleInfo
  {
    int groupId = -1;
    int extruderId = -1;
    double diameter = 0.0;
    int volumeType = 0;
  };
  /// Used nozzle list from the slice grouping result (upstream
  /// nozzle_group_result->get_used_nozzles_in_extruder()). Empty for a
  /// single-nozzle print without a grouping result.
  QVector<SliceNozzleInfo> nozzles;
  /// Upstream enable_filament_dynamic_map: whether the grouping used the
  /// dynamic (per-layer regroup) selector.
  bool enableFilamentDynamicMap = false;
  /// The engine's layer-aware grouping result, captured by value exactly like
  /// upstream PlateData::parse_filament_info (bbs_3mf.cpp:780-784). Populated
  /// whenever the engine produced a LayeredNozzleGroupResult (including the
  /// static single-nozzle result), so the .gcode.3mf writer emits the
  /// upstream <nozzle> tags instead of the compatibility fallback.
  std::optional<Slic3r::MultiNozzleUtils::LayeredNozzleGroupResult> nozzleGroupResult;
  /// Authoritative post-slice filament maps (Print::get_filament_map_mode /
  /// get_filament_maps, incl. the auto-mode write-back). Consumed by the
  /// .gcode.3mf payload fill exactly like upstream store_to_3mf_structure
  /// (PartPlate.cpp:8527 plate_data_item->filament_maps).
  int filamentMapMode = int(OWzx::FilamentMapMode::fmmDefault);
  QVector<int> filamentMaps;
  struct MixedFilament
  {
    std::string type;
    std::string color;
    std::string components;  // Original comma-separated, 1-based physical IDs.
  };
  /// Keyed by the 0-based virtual slot seen in layer tools before expansion.
  /// Membership and slice-time metadata share one immutable plate snapshot.
  QMap<int, MixedFilament> usedMixedFilaments;
};

class SliceArtifactExtractor
{
public:
  static QString stepKeyForEngineText(const std::string &rawText);
  static QString formatDurationLabel(double seconds);
  static QString exportBlockReason(const SliceOutputChecks &checks);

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

  /// Batch 4A (slice_info): per-plate slice_info.config capture. Must run in
  /// the slice worker where Print + GCodeProcessorResult are both alive.
  static PlateSliceExportInfo extractSliceInfo(
      const Slic3r::Print &print,
      const Slic3r::GCodeProcessorResult &processorResult);

  /// Batch 4A (gcode thumbnails): the single QImage -> ThumbnailData RGBA8
  /// conversion (same byte layout the project 3MF writer uses). `source`
  /// must be Format_RGBA8888-convertible; null/empty source yields an
  /// invalid (empty) ThumbnailData the engine's writer skips.
  static Slic3r::ThumbnailData thumbnailDataFromImage(const QImage &source);
  /// Batch 4A (gcode thumbnails): satisfies the engine's
  /// ThumbnailsGeneratorCallback from the plate's rendered thumbnail by
  /// scaling it (smooth transform) to each requested WxH and converting.
  /// Thread-safe: the caller owns `source` and the worker thread only reads.
  static Slic3r::ThumbnailsList thumbnailsFromImage(
      const QImage &source, const std::vector<Slic3r::Vec2d> &sizes);
};

} // namespace OWzx
