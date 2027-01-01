#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QMap>
#include <QPointF>
#include <QSpan>
#include <QString>
#include <QStringList>
#include <QVariantMap>
#include <QVector>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <list>
#include <memory>
#include <mutex>
#include <vector>

#include "core/model/SliceOutputChecks.h"
#include "core/rendering/TickCodeTypes.h"
#include "engine/LargeArray.hpp"

namespace Slic3r
{
struct GCodeProcessorResult;
}

namespace OWzx
{

class SliceOutput;

// Canonical move-kind classification aligned with upstream GCodeProcessor::EMoveType
// and PreviewViewModel::MoveKind.
enum PreviewMoveKind : int
{
  PreviewKindExtrude = 0,
  PreviewKindTravel = 1,
  PreviewKindRetract = 2,
  PreviewKindUnretract = 3,
  PreviewKindWipe = 4,
  PreviewKindSeam = 5,
  PreviewKindToolChange = 6,
  PreviewKindCount = 7
};

// Canonical preview view-mode indices matching PreviewViewModel::EViewType.
enum PreviewViewMode : int
{
  PreviewVT_LineType = 0,
  PreviewVT_Filament = 1,
  PreviewVT_Speed = 2,
  PreviewVT_Height = 3,
  PreviewVT_Width = 4,
  PreviewVT_Flow = 5,
  PreviewVT_LayerTime = 6,
  PreviewVT_LayerTimeLog = 7,
  PreviewVT_FanSpeed = 8,
  PreviewVT_Temperature = 9,
  PreviewVT_Summary = 10,
  PreviewVT_ActualSpeed = 11,
  PreviewVT_Acceleration = 12,
  PreviewVT_Jerk = 13,
  PreviewVT_ActualFlow = 14,
  PreviewVT_PressureAdvance = 15,
  PreviewVT_Tool = 16,
  PreviewVT_FilamentId = 17,
  PreviewVT_ModeCount = 18
};

// Binary GCV1 segment record consumed by RhiViewportRenderer.
// Must stay byte-identical to GcvPackedSegment (96 bytes: 20 floats + 4 ints).
struct PreviewPackedSegment
{
  float x1;
  float y1;
  float z1;
  float x2;
  float y2;
  float z2;
  float r;
  float g;
  float b;
  float feedrate;
  float fan_speed;
  float temperature;
  float width;
  float height;
  float layer_time;
  float acceleration;
  float jerk;
  float pressure_advance;
  float actual_speed;
  float actual_flow;
  int extruder_id;
  int layer;
  int move;
  int role;
};
static_assert(sizeof(PreviewPackedSegment) == 96,
              "PreviewPackedSegment must be 96 bytes (20 floats + 4 ints, matches GcvPackedSegment)");

struct PreviewColorRgb
{
  float r = 0.f;
  float g = 0.f;
  float b = 0.f;
};

// Parsed preview segment (immutable once packed into a PreviewRenderPackage).
struct PreviewSegment
{
  float x1 = 0.f, y1 = 0.f, z1 = 0.f, x2 = 0.f, y2 = 0.f, z2 = 0.f;
  // feedrate / actual_speed are mm/s (upstream PathVertex::feedrate is mm/s,
  // GCodeProcessor.hpp:245-246) -- never the raw F word (mm/min).
  float feedrate = 0.f;
  float fan_speed = 0.f;
  float temperature = 0.f;
  float width = 0.f;
  float height = 0.f;
  float acceleration = 0.f;
  float volumetric_rate = 0.f;
  float jerk = 0.f;
  float pressure_advance = 0.f;
  float actual_speed = 0.f;
  float actual_flow = 0.f;
  int extruder_id = 0;
  int layer = 0;
  int move = 0;
  int gcodeLine = -1;
  // Canonical role and move-kind IDs are small enums. Keep the move,
  // tool, layer and physical source-line IDs at full width.
  quint8 role = 0;
  quint8 kind = 0;
  bool isTravel = false;

  // Count and emit with the same degeneracy thresholds. Statistics and
  // source navigation still include moves that do not produce geometry.
  bool hasLength() const
  {
    const float dx = x2 - x1, dy = y2 - y1, dz = z2 - z1;
    return dx * dx + dy * dy + dz * dz > 1e-9f;
  }
  bool drawsBead() const
  {
    return kind == PreviewKindExtrude && width > 0.01f && height > 0.005f && hasLength();
  }
  bool drawsLine() const
  {
    return (kind == PreviewKindTravel || kind == PreviewKindWipe) && hasLength();
  }
};
static_assert(sizeof(PreviewSegment) == 88, "PreviewSegment is stored per move");

struct PreviewToolChangePos
{
  int moveIndex = 0;
  int extruderId = 0;
};

// The build-volume snapshot the slice ran against, for the upstream
// `contained_in_bed` toolpath check (BuildVolume::all_paths_inside,
// BuildVolume.cpp:532; consumed by GCodeViewer.cpp:1688
// m_contained_in_bed). Empty polygonMm keeps the check permissive
// (contained = true, e.g. external G-code loads with no bed shape).
struct PreviewBedContext
{
  QVector<QPointF> polygonMm;      // bed shape polygon (slic3r XY, mm)
  double maxPrintHeightMm = 0.0;   // printable_height; 0 = unbounded (upstream m_max_print_height == 0)
  // Raft top z in mm for the ghost-shell offset -- the upstream shells raise
  // (SlicingParameters::object_print_z_min, GCodeViewer.cpp:3146-3155: "adjust
  // shells' z if raft is present"; Slicing.hpp:102 "object_print_z_min is
  // equal to the raft height"). SliceService fills it from the plate's Print
  // objects; 0 (no raft / unknown source) keeps shells on the bed.
  double shellZOffsetMm = 0.0;
};

// Also used by headless slicing without allocating a preview package.
bool toolpathsContainedInBed(const Slic3r::GCodeProcessorResult &result,
                             const PreviewBedContext &bed);

struct PreviewConflictInfo
{
  bool valid = false;
  QString objName1;
  QString objName2;
  float heightMm = 0.f;
  int layer = -1;
};

struct PreviewSourceGcodeLine
{
  int lineNumber = 0;
  int moveIndex = -1;
  QString text;
};

struct PreviewSourceIndex
{
  QByteArray textArena;
  QVector<PreviewSourceGcodeLine> sourceLines;
  QVariantMap fullConfig;

  // Called by the parser after the raw byte snapshot has been read.
  bool indexDirectMoves(const QVector<quint32> &directMoveLineIndex,
                        const std::shared_ptr<std::atomic_bool> &cancelFlag);
  void reserveRows(size_t rows);
  void appendRow(int lineNumber, int moveIndex, qsizetype offset);

  int lineCount() const
  {
    return !rows_.empty() ? int(rows_.size()) : sourceLines.size();
  }
  bool isEmpty() const { return lineCount() == 0; }
  int lineNumberAt(int idx) const
  {
    return !rows_.empty() ? rows_[size_t(idx)].lineNumber : sourceLines[idx].lineNumber;
  }
  int moveIndexAt(int idx) const
  {
    return !rows_.empty() ? rows_[size_t(idx)].moveIndex : sourceLines[idx].moveIndex;
  }
  QString lineTextAt(int idx) const;

  size_t estimatedMemoryBytes() const;

private:
  struct Row
  {
    int lineNumber;
    int moveIndex;
    quint32 offsetLow;
  };

  bool usesWideOffsets() const
  {
    return quint64(textArena.size()) > std::numeric_limits<quint32>::max();
  }

  LargeVector<Row> rows_;
  // Extra offset bits for files at least 4 GiB. Both tables share row indices.
  std::vector<quint32> offsetHigh_;
};

struct PreviewPackOptions
{
  int viewMode = PreviewVT_LineType;
  bool showTravelMoves = false;
  bool showRetractMoves = false;
  bool showUnretractMoves = false;
  bool showWipeMoves = false;
  bool showSeamMarks = true;
  bool showToolChanges = true;
  bool topLayerOnly = true;
  bool dimPreviousLayers = false;
  bool fullColor = true;
  // Quiet/silent time mode (upstream ETimeMode::Silent): switches the layer
  // time dataset used for the LayerTime gradients (ViewerImpl set_time_mode).
  bool stealthTime = false;
  int currentMove = -1;      // < 0 or >= moveCount means parked at full range
  int currentTopLayer = -1;
  QStringList configuredExtruderColors;
  QMap<int, bool> extruderVisibility;

  bool matchesStaticRestOptions(const PreviewPackOptions &other) const;
};

struct PreviewPackOutput
{
  QByteArray gcv1Data;
  float minValue = std::numeric_limits<float>::max();
  float maxValue = -std::numeric_limits<float>::max();
};

// Single-source preview color, role, and filament conversion helpers shared by
// PreviewGeometryBuilder and PreviewViewModel.
namespace PreviewStyle
{
inline constexpr int kRoleCount = 20;
inline constexpr int kRangeColorCount = 10;
inline constexpr float kDefaultFilamentDiameter = 1.75f;
inline constexpr float kDefaultFilamentDensity = 1.24f;
inline constexpr float kMarkerTickHeight = 0.6f;

extern const float kRoleColors[kRoleCount][3];
extern const char *const kRoleLabels[kRoleCount];
extern const float kRangeColors[kRangeColorCount][3];
extern const float kTravelColor[3];
extern const float kRetractColor[3];
extern const float kUnretractColor[3];
extern const float kSeamColor[3];
extern const float kToolChangeColor[3];
extern const float kWipeColor[3];

int roleForType(const QString &type);
const QString &roleLabel(int role);
const float *kindBaseColor(int kind);
// The role and kind fully determine the line-type palette. Keep RGB out
// of the per-move CPU record, including when exporting the toolpath.
inline const float *segmentBaseColor(const PreviewSegment &segment)
{
  return segment.kind == PreviewKindExtrude && segment.role < kRoleCount
      ? kRoleColors[segment.role] : kindBaseColor(segment.kind);
}
QString kindFeatureLabel(int kind);
float filamentCrossAreaMm2(float diameterMm);
int filamentSplitBucketForRole(int role);
PreviewColorRgb valueToGradient(float value, float minV, float maxV);
PreviewColorRgb effectiveExtruderColor(int extruderId, const QStringList &configured);
QString colorHex(const PreviewColorRgb &c);
bool isSameZ(float a, float b);
} // namespace PreviewStyle

// Immutable snapshot produced off the GUI thread by PreviewGeometryBuilder
// (from either Slic3r::GCodeProcessorResult in the slice worker or a .gcode
// file on disk). Shared by reference between PlatePreviewCache and
// PreviewViewModel so plate switches perform zero parsing and zero copying.
struct PreviewRenderPackage
{
  QString sourceGcodePath;
  // Retain internally generated files for lazy source scans. External files stay unowned.
  std::shared_ptr<const SliceOutput> outputOwner;
  quint64 resultId = 0;
  int plateResultKey = -1;

  using Segments = LargeVector<PreviewSegment>;
  Segments segments;
  // Keep motion durations independent of processor events with no physical
  // segment. Several events can precede the same move.
  struct ClockOffset {
    int firstMove;
    double normal;
    double silent;
  };
  std::vector<ClockOffset> clockOffsets;
  double eventSecondsAt(int move, bool silent) const;
  std::vector<float> moveAccumulatedTime;
  // Quiet/silent-mode per-move cumulative time (upstream
  // MoveVertex::time[ETimeMode::Silent]); empty when the source carries no
  // silent dataset (external text G-code falls back to the x1.4 heuristic).
  std::vector<float> moveAccumulatedTimeStealth;
  QVector<int> layerFirstMove;
  QVector<int> layerLastMove;
  int lastPrintingMoveIndex = -1;

  int layerCount = 0;
  int moveCount = 0;
  int extrudeMoveCount = 0;
  int travelMoveCount = 0;
  int toolChangeCount = 0;
  std::array<int, PreviewKindCount> kindCounts{};
  quint32 beadCount = 0;
  quint32 lineCount = 0;
  QHash<QString, int> featureCount;

  QVector<float> layerTimes;
  float normalLayerTime(int layer) const
  {
    return layerTimes.isEmpty() ? 0.f : layerTimes.at(qBound(0, layer, int(layerTimes.size()) - 1));
  }
  QVector<float> layerZs;
  float maxLayerTime = 0.f;
  // Silent-mode per-layer times (upstream m_layers times[Silent]); empty
  // when no silent dataset exists.
  QVector<float> layerTimesStealth;
  float maxLayerTimeStealth = 0.f;
  QVector<PreviewToolChangePos> toolChangePositions;

  float actualSpeedMin = std::numeric_limits<float>::max();
  float actualSpeedMax = 0.f;

  QMap<int, double> extruderUsedLength;
  QMap<int, double> extruderUsedWeight;
  QMap<int, double> toolMotionSeconds, toolMotionSecondsStealth;
  QMap<int, int> toolSelections;
  QMap<int, int> extruderSegmentCounts;
  QHash<int, double> roleFilamentLength;
  QHash<int, double> roleTimeByIndex;
  // Silent-mode per-role seconds (upstream roles times per ETimeMode).
  QHash<int, double> roleTimeByIndexStealth;
  QHash<QString, double> roleTimeAccum;
  std::array<double, 4> filamentSplitLength{};
  // Per-extruder split lengths (Model/Support/Flushed/Tower) so weights use
  // each slot's own density/diameter (upstream model_volumes_per_extruder).
  QMap<int, std::array<double, 4>> filamentSplitLengthByExtruder;
  // Per-extruder-slot configured values (upstream filament_diameters /
  // filament_densities result vectors); slot 0 mirrors the scalar fields.
  QVector<float> filamentDiameters;
  QVector<float> filamentDensities;
  float filamentDiameter = PreviewStyle::kDefaultFilamentDiameter;
  float filamentDensity = PreviewStyle::kDefaultFilamentDensity;
  double totalFilamentGrams = 0.0;
  float normalTimeSecs = 0.f;
  float stealthTimeSecs = 0.f;
  float dwellSeconds = 0.f;
  float prepareTimeSeconds = 0.f;
  bool prepareTimeCaptured = false;
  // Explicit prices per extruder slot (0.0 stays 0.0 -- an explicitly free
  // filament must not be overridden with DEFAULT_FILAMENT_COST, upstream
  // GCodeProcessor.cpp:3345 keeps config zeros). Missing slots default to
  // DEFAULT_FILAMENT_COST at conversion time.
  QMap<int, double> filamentPrices;

  // ColorPrint (upstream EViewType::ColorPrint) color bands: the ascending
  // ColorChange colors carried by the package ticks, and the extruder count
  // that prefixes the band palette (upstream LibVGCodeWrapper ObjectHelper).
  // Band id space: [0, extruderCount) = extruder colors, then one band per
  // ColorChange, and the last index = the gray DUMMY_COLOR (pause/custom).
  QStringList colorPrintBands;
  int colorPrintExtruderCount = 0;
  // Sparse, sorted transitions per physical tool. Multiple changes on one
  // layer retain their input order and share the global band id space.
  struct ColorPrintChange
  {
    int layer;
    int bandId;
  };
  QVector<QVector<ColorPrintChange>> colorPrintChangesByTool;
  // Upstream get_vertex_color: layers carrying pause/custom-gcode options
  // render DUMMY gray in the ColorPrint/Summary views.
  QVector<int> colorPrintOptionLayers;

  QString avgSpeed = QStringLiteral("--");
  QString filamentUsed = QStringLiteral("--");
  QString filamentWeight = QStringLiteral("--");
  QString estimatedCost = QStringLiteral("--");

  QList<TickCode> tickMarks;
  PreviewConflictInfo conflictInfo;
  // Upstream GCodeViewer m_contained_in_bed (GCodeViewer.cpp:1688): true
  // unless a valid extrusion move leaves the build volume. Feeds the
  // PreviewViewModel banner gate (the outside error takes precedence over
  // the conflict warning, GLCanvas3D.cpp:12314-12342).
  bool toolpathsContainedInBed = true;

  // Ghost-shell raft offset in mm (upstream SlicingParameters::
  // object_print_z_min, see PreviewBedContext::shellZOffsetMm). Copied from
  // the bed context into the package so render-side consumers never need the
  // slice engine.
  float shellZOffsetMm = 0.f;

  // Pre-packed GCV1 payload built off-thread for the preferred view options
  // (populated lazily on demand when GPU instancing consumes segments directly).
  PreviewPackOptions prepackedOptions;
  PreviewPackOutput prepackedOutput;

  // Precomputed scene-space bounding box (AXES-ROT: x, z, -y) for O(1) camera fit.
  float sceneMinX = 0.f;
  float sceneMaxX = 0.f;
  float sceneMinY = 0.f;
  float sceneMaxY = 0.f;
  float sceneMinZ = 0.f;
  float sceneMaxZ = 0.f;
  bool hasSceneBounds = false;

  // Precomputed scalar [min, max] per EViewType for default visibility (O(1) mode switch).
  std::array<float, PreviewVT_ModeCount> defaultModeMinValues{};
  std::array<float, PreviewVT_ModeCount> defaultModeMaxValues{};
  bool hasPrecomputedModeRanges = false;

  // Source-line indexing: text parse populates sourceIndex synchronously;
  // direct processor-result builds leave sourceIndex null and populate
  // directMoveLineIndex so an async background scan can fill and cache it.
  std::shared_ptr<const PreviewSourceIndex> sourceIndex;
  QVector<quint32> directMoveLineIndex;

  size_t estimatedMemoryBytes() const;

  /// Per-extruder-slot configured values: the slot tables when populated
  /// (multi-filament), otherwise the scalar fallback.
  float slotDiameterMm(int extruderId) const;
  float slotDensityGcm3(int extruderId) const;
  /// Upstream cost per extruder slot: the configured price wins per slot
  /// (0.0 stays 0.0); only slots with no configured entry fall back to
  /// DEFAULT_FILAMENT_COST (GCodeProcessor.cpp:98).
  double slotPricePerKg(int extruderId) const;

  // An option-only print still needs the final gray entry.
  bool hasColorPrintBands() const
  {
    return !colorPrintBands.isEmpty() || !colorPrintOptionLayers.isEmpty();
  }
  int colorPrintBandCount() const
  {
    return colorPrintExtruderCount + int(colorPrintBands.size()) + 1; // + gray
  }
  /// Resolve the ColorPrint band id for a segment's layer and actual tool.
  /// Returns -1 when the package carries no color bands (callers fall back
  /// to the extruder color).
  int colorPrintBandIdFor(int layer, int extruderId) const;
  /// The color (as float rgb 0..1) of a resolved band id, gray included.
  /// `configured` carries the CONFIGURED extruder colors (QML-independent);
  /// falls back to the legacy cycle like effectiveExtruderColor.
  PreviewColorRgb colorPrintBandColor(int bandId, const QStringList &configured) const;
};

// Pure thread-safe builder with zero Qt GUI / QML dependencies.
class PreviewGeometryBuilder
{
public:
  static PreviewPackOptions defaultPrepackOptions();

  static std::pair<float, float> computeValueRange(
      const PreviewRenderPackage &pkg,
      const PreviewPackOptions &options);

  static bool hasAnyVisibleSegment(
      QSpan<const PreviewSegment> segments,
      const PreviewPackOptions &options);

  static std::shared_ptr<PreviewRenderPackage> buildFromProcessorResult(
      const Slic3r::GCodeProcessorResult &result,
      const QString &gcodePath,
      const PreviewPackOptions &packOptions = defaultPrepackOptions(),
      const PreviewBedContext &bed = PreviewBedContext{});

  static std::shared_ptr<PreviewRenderPackage> buildFromGCodeFile(
      const QString &filePath,
      const PreviewPackOptions &packOptions = defaultPrepackOptions(),
      QPointF plateOriginMm = {},
      const std::shared_ptr<std::atomic_bool> &cancelFlag = {});

  static std::shared_ptr<const PreviewSourceIndex> buildSourceIndex(
      const QString &gcodePath,
      const QVector<quint32> &directMoveLineIndex,
      const std::shared_ptr<std::atomic_bool> &cancelFlag = {});

  // Takes the whole package: the ColorPrint band recolor needs the package's
  // band table + ticks (upstream recolors every vertex CPU-side,
  // ViewerImpl update_colors -> get_vertex_color).
  static PreviewPackOutput packSegments(
      const PreviewRenderPackage &pkg,
      const PreviewPackOptions &options);

  /// Layer-time scalar for the active pack options (normal vs stealth
  /// dataset, upstream m_layers.get_layer_time(time_mode, layer)).
  static float segmentLayerTime(const PreviewSegment &s,
                                const PreviewRenderPackage &pkg,
                                const PreviewPackOptions &options);
};

// Thread-safe per-plate LRU cache of immutable PreviewRenderPackages with an
// explicit memory budget. Oversized packages may be displayed by an active
// consumer, but the cache never pins them after the consumer goes away.
class PlatePreviewCache
{
public:
  struct LookupResult
  {
    std::shared_ptr<const PreviewRenderPackage> package;
    std::shared_ptr<const PreviewSourceIndex> sourceIndex;
  };

  static constexpr size_t kDefaultMaxMemoryBytes = 512ULL * 1024ULL * 1024ULL;
  static constexpr int kDefaultMaxEntries = 8;

  explicit PlatePreviewCache(size_t maxMemoryBytes = kDefaultMaxMemoryBytes,
                             int maxEntries = kDefaultMaxEntries);

  bool insert(const QString &pathKey,
              int plateResultKey,
              std::shared_ptr<const PreviewRenderPackage> package);

  // A single local file may be reused on multiple plates. The geometry
  // already includes that plate's world offset, so playback needs both keys.
  LookupResult find(const QString &pathKey, int plateResultKey = -1);
  bool contains(const QString &pathKey) const;

  void attachSourceIndex(const std::shared_ptr<const PreviewRenderPackage> &package,
                         std::shared_ptr<const PreviewSourceIndex> sourceIndex);

  void removeByPath(const QString &pathKey);
  void removeByPlateKey(int plateResultKey);
  void clear();

  void setMaxMemoryBytes(size_t bytes);
  void setMaxEntries(int count);

  int entryCount() const;
  size_t totalMemoryBytes() const;
  qint64 hitCount() const;
  qint64 missCount() const;

  static QString normalizePathKey(const QString &path);

private:
  struct Entry
  {
    QString key;
    int plateResultKey = -1;
    std::shared_ptr<const PreviewRenderPackage> package;
    std::shared_ptr<const PreviewSourceIndex> sourceIndex;
    size_t memoryBytes = 0;
    SliceFileVersion fileVersion;
  };

  std::list<Entry>::iterator findEntryLocked(const QString &key, int plateResultKey);
  void evictIfNeededLocked();
  void removeEntryLocked(std::list<Entry>::iterator it);

  mutable std::mutex mutex_;
  size_t maxMemoryBytes_ = kDefaultMaxMemoryBytes;
  int maxEntries_ = kDefaultMaxEntries;
  size_t totalMemoryBytes_ = 0;
  qint64 hitCount_ = 0;
  qint64 missCount_ = 0;
  std::list<Entry> lru_;
  QMultiHash<QString, std::list<Entry>::iterator> byPath_;
  QHash<int, std::list<Entry>::iterator> byPlateKey_;
};

} // namespace OWzx
