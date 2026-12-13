#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QMap>
#include <QPointF>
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

#include "core/rendering/TickCodeTypes.h"

namespace Slic3r
{
struct GCodeProcessorResult;
}

namespace OWzx
{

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
  float baseR = 0.f, baseG = 0.f, baseB = 0.f;
  float feedrate = 0.f;
  float fan_speed = 0.f;
  float temperature = 0.f;
  float width = 0.f;
  float height = 0.f;
  float layer_time = 0.f;
  float acceleration = 0.f;
  float volumetric_rate = 0.f;
  float jerk = 0.f;
  float pressure_advance = 0.f;
  float actual_speed = 0.f;
  float actual_flow = 0.f;
  int extruder_id = 0;
  int layer = 0;
  int move = 0;
  bool isTravel = false;
  int role = 0;
  int kind = 0;
  int gcodeLine = -1;
};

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

// Compact 16-byte line descriptor backed by PreviewSourceIndex::textArena
// (zero per-line heap allocations on parse; decoded lazily for the 53-row window).
struct PreviewSourceLineSpan
{
  int lineNumber = 0;
  int moveIndex = -1;
  quint32 offset = 0;
  quint32 length = 0;
};

struct PreviewSourceIndex
{
  QByteArray textArena;
  std::vector<PreviewSourceLineSpan> lineSpans;
  QVector<PreviewSourceGcodeLine> sourceLines;
  QVariantMap fullConfig;

  int lineCount() const
  {
    return !lineSpans.empty() ? int(lineSpans.size()) : sourceLines.size();
  }
  bool isEmpty() const { return lineCount() == 0; }
  int lineNumberAt(int idx) const
  {
    return !lineSpans.empty() ? lineSpans[size_t(idx)].lineNumber : sourceLines[idx].lineNumber;
  }
  int moveIndexAt(int idx) const
  {
    return !lineSpans.empty() ? lineSpans[size_t(idx)].moveIndex : sourceLines[idx].moveIndex;
  }
  QString lineTextAt(int idx) const
  {
    if (!lineSpans.empty()) {
      const auto &s = lineSpans[size_t(idx)];
      return QString::fromUtf8(textArena.constData() + s.offset, int(s.length));
    }
    return sourceLines[idx].text;
  }

  size_t estimatedMemoryBytes() const;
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
extern const float kTravelExtrudeColor[3];
extern const float kTravelRetractColor[3];

int roleForType(const QString &type);
const QString &roleLabel(int role);
const float *kindBaseColor(int kind);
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
  quint64 resultId = 0;
  int plateResultKey = -1;

  std::vector<PreviewSegment> segments;
  std::vector<float> moveAccumulatedTime;
  QVector<int> layerFirstMove;
  QVector<int> layerLastMove;
  int lastPrintingMoveIndex = -1;

  int layerCount = 0;
  int moveCount = 0;
  int extrudeMoveCount = 0;
  int travelMoveCount = 0;
  int toolChangeCount = 0;
  std::array<int, PreviewKindCount> kindCounts{};
  QHash<QString, int> featureCount;

  QVector<float> layerTimes;
  QVector<float> layerZs;
  float maxLayerTime = 0.f;
  QVector<PreviewToolChangePos> toolChangePositions;

  float actualSpeedMin = std::numeric_limits<float>::max();
  float actualSpeedMax = 0.f;

  QMap<int, double> extruderUsedLength;
  QMap<int, double> extruderUsedWeight;
  QMap<int, int> extruderSegmentCounts;
  QHash<int, double> roleFilamentLength;
  QHash<int, double> roleTimeByIndex;
  QHash<QString, double> roleTimeAccum;
  std::array<double, 4> filamentSplitLength{};
  float filamentDiameter = PreviewStyle::kDefaultFilamentDiameter;
  float filamentDensity = PreviewStyle::kDefaultFilamentDensity;
  double totalFilamentGrams = 0.0;
  float normalTimeSecs = 0.f;
  float stealthTimeSecs = 0.f;
  float dwellSeconds = 0.f;
  float prepareTimeSeconds = 0.f;
  bool prepareTimeCaptured = false;
  QMap<int, double> filamentPrices;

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
  std::vector<quint32> directMoveLineIndex;

  size_t estimatedMemoryBytes() const;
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
      const std::vector<PreviewSegment> &segments,
      const PreviewPackOptions &options);

  static std::shared_ptr<PreviewRenderPackage> buildFromProcessorResult(
      const Slic3r::GCodeProcessorResult &result,
      const QString &gcodePath,
      const PreviewPackOptions &packOptions = defaultPrepackOptions(),
      const PreviewBedContext &bed = PreviewBedContext{});

  static std::shared_ptr<PreviewRenderPackage> buildFromGCodeFile(
      const QString &filePath,
      const PreviewPackOptions &packOptions = defaultPrepackOptions());

  static std::shared_ptr<const PreviewSourceIndex> buildSourceIndex(
      const QString &gcodePath,
      const std::vector<quint32> &directMoveLineIndex,
      const std::shared_ptr<std::atomic_bool> &cancelFlag = {});

  static PreviewPackOutput packSegments(
      const std::vector<PreviewSegment> &segments,
      int moveCount,
      const PreviewPackOptions &options);
};

// Thread-safe per-plate LRU cache of immutable PreviewRenderPackages with an
// explicit memory budget. Preserves the active entry even if it alone exceeds
// the budget, and allows attaching asynchronously scanned source-line indices
// onto cached packages without mutating any shared package instance in place.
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

  void insert(const QString &pathKey,
              int plateResultKey,
              std::shared_ptr<const PreviewRenderPackage> package);

  LookupResult find(const QString &pathKey);
  bool contains(const QString &pathKey) const;

  void attachSourceIndex(const QString &pathKey,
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
    qint64 sourceFileSize = -1;
    qint64 sourceFileMtimeMs = -1;
  };

  void evictIfNeededLocked();
  void removeEntryLocked(std::list<Entry>::iterator it);

  mutable std::mutex mutex_;
  size_t maxMemoryBytes_ = kDefaultMaxMemoryBytes;
  int maxEntries_ = kDefaultMaxEntries;
  size_t totalMemoryBytes_ = 0;
  qint64 hitCount_ = 0;
  qint64 missCount_ = 0;
  std::list<Entry> lru_;
  QHash<QString, std::list<Entry>::iterator> byPath_;
  QHash<int, QString> pathByPlateKey_;
};

} // namespace OWzx
