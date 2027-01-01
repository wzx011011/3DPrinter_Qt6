#include "FilamentLedger.h"
// Include libslic3r headers BEFORE Qt to avoid Qt's `emit` macro colliding
// with parameter names inside libslic3r headers.
#include <libslic3r/Config.hpp>
#include <libslic3r/CustomGCode.hpp>
#include <libslic3r/ExtrusionEntity.hpp>
#include <libslic3r/GCode/GCodeProcessor.hpp>
#include <libslic3r/LocalesUtils.hpp>
#include <libslic3r/PrintConfig.hpp>
#include <tbb/blocked_range.h>
#include <tbb/parallel_for.h>
#include <tbb/parallel_reduce.h>

#include "PreviewRenderPackage.h"
#include "core/util/ScratchVector.h"
#include "Slic3rEngineMutex.h"

#include <QColor>
#include "ExportDestination.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QScopedValueRollback>

#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <cstdint>
#include <fcntl.h>
#include <io.h>
#endif

#include <algorithm>
#include <cfloat>
#include <charconv>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstring>
#include <iterator>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace OWzx
{
namespace
{
constexpr float kPi = 3.14159265358979323846f;
// GCodeProcessor::process_T accepts only physical ids 0..254.
constexpr int kToolIdLimit = 255;

inline bool isAsciiSpace(char c)
{
  return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

inline bool isAsciiDigit(char c)
{
  return c >= '0' && c <= '9';
}

inline bool isAsciiAlnum(char c)
{
  return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

inline char asciiUpper(char c)
{
  return (c >= 'a' && c <= 'z') ? char(c - ('a' - 'A')) : c;
}

inline std::string_view trimAscii(std::string_view sv)
{
  size_t b = 0;
  size_t e = sv.size();
  while (b < e && isAsciiSpace(sv[b]))
    ++b;
  while (e > b && isAsciiSpace(sv[e - 1]))
    --e;
  return sv.substr(b, e - b);
}

size_t standaloneTagOffset(std::string_view gcode, std::string_view tag, size_t from = 0)
{
  size_t pos = gcode.find(tag, from);
  while (pos != std::string_view::npos)
  {
    const size_t prev = gcode.rfind('\n', pos);
    const size_t start = prev == std::string_view::npos ? 0 : prev + 1;
    const size_t end = gcode.find('\n', pos);
    if (trimAscii(gcode.substr(start, end - start)) == tag)
      return pos;
    if (end == std::string_view::npos)
      break;
    pos = gcode.find(tag, end + 1);
  }
  return std::string_view::npos;
}

// GCodeProcessor::store_move_vertex assigns the startup sequence and the
// first marked layer to layer 0. A prime line can be at a different Z from
// that layer. Locate the standalone tag in the source bytes before inferring
// layer heights, so no startup moves need to be discarded or renumbered.
size_t firstPrintLayerOffset(std::string_view gcode)
{
  const size_t pos = standaloneTagOffset(gcode, ";LAYER_CHANGE");
  return pos == std::string_view::npos ? 0 : pos;
}

bool istartsWithAscii(std::string_view s, std::string_view prefix)
{
  if (s.size() < prefix.size())
    return false;
  for (size_t i = 0; i < prefix.size(); ++i)
  {
    if (asciiUpper(s[i]) != asciiUpper(prefix[i]))
      return false;
  }
  return true;
}

bool iequalsAscii(std::string_view a, std::string_view b)
{
  if (a.size() != b.size())
    return false;
  for (size_t i = 0; i < a.size(); ++i)
  {
    if (asciiUpper(a[i]) != asciiUpper(b[i]))
      return false;
  }
  return true;
}

size_t ifindAscii(std::string_view haystack, std::string_view needle)
{
  if (needle.empty())
    return 0;
  if (haystack.size() < needle.size())
    return std::string_view::npos;
  const char firstU = asciiUpper(needle[0]);
  const size_t limit = haystack.size() - needle.size();
  for (size_t i = 0; i <= limit; ++i)
  {
    if (asciiUpper(haystack[i]) != firstU)
      continue;
    bool match = true;
    for (size_t j = 1; j < needle.size(); ++j)
    {
      if (asciiUpper(haystack[i + j]) != asciiUpper(needle[j]))
      {
        match = false;
        break;
      }
    }
    if (match)
      return i;
  }
  return std::string_view::npos;
}

bool fastParseFloat(std::string_view sv, float &out)
{
  sv = trimAscii(sv);
  if (sv.empty())
    return false;
  size_t idx = 0;
  const size_t n = sv.size();
  bool neg = false;
  if (sv[idx] == '+')
    ++idx;
  else if (sv[idx] == '-')
  {
    neg = true;
    ++idx;
  }
  if (idx >= n)
    return false;

  double val = 0.0;
  bool sawDigit = false;
  while (idx < n && isAsciiDigit(sv[idx]))
  {
    val = val * 10.0 + double(sv[idx] - '0');
    sawDigit = true;
    ++idx;
  }
  if (idx < n && sv[idx] == '.')
  {
    ++idx;
    double scale = 0.1;
    while (idx < n && isAsciiDigit(sv[idx]))
    {
      val += double(sv[idx] - '0') * scale;
      scale *= 0.1;
      sawDigit = true;
      ++idx;
    }
  }
  if (!sawDigit)
    return false;

  if (idx < n && (sv[idx] == 'e' || sv[idx] == 'E'))
  {
    float fallback = 0.f;
    const auto res = std::from_chars(sv.data(), sv.data() + sv.size(), fallback);
    if (res.ec != std::errc() || res.ptr != sv.data() + sv.size())
      return false;
    out = fallback;
    return true;
  }
  if (idx != n)
    return false;
  out = float(neg ? -val : val);
  return true;
}

bool fastParseDouble(std::string_view sv, double &out)
{
  float f = 0.f;
  sv = trimAscii(sv);
  if (sv.empty())
    return false;
  double v = 0.0;
  const auto res = std::from_chars(sv.data(), sv.data() + sv.size(), v);
  if (res.ec == std::errc() && res.ptr == sv.data() + sv.size())
  {
    out = v;
    return true;
  }
  if (fastParseFloat(sv, f))
  {
    out = double(f);
    return true;
  }
  return false;
}

bool fastParseInt(std::string_view sv, int &out)
{
  sv = trimAscii(sv);
  if (sv.empty())
    return false;
  int v = 0;
  const auto res = std::from_chars(sv.data(), sv.data() + sv.size(), v);
  if (res.ec != std::errc() || res.ptr != sv.data() + sv.size())
    return false;
  out = v;
  return true;
}

bool fastParseFloatPrefix(const char *p, const char *end, float &out, const char *&outEnd)
{
  if (p >= end)
    return false;
  const char *start = p;
  bool neg = false;
  if (*p == '+')
    ++p;
  else if (*p == '-')
  {
    neg = true;
    ++p;
  }
  double val = 0.0;
  bool sawDigit = false;
  while (p < end && isAsciiDigit(*p))
  {
    val = val * 10.0 + double(*p - '0');
    sawDigit = true;
    ++p;
  }
  if (p < end && *p == '.')
  {
    ++p;
    double scale = 0.1;
    while (p < end && isAsciiDigit(*p))
    {
      val += double(*p - '0') * scale;
      scale *= 0.1;
      sawDigit = true;
      ++p;
    }
  }
  if (!sawDigit)
    return false;
  if (p < end && (*p == 'e' || *p == 'E'))
  {
    float f = 0.f;
    const auto res = std::from_chars(start, end, f);
    if (res.ec != std::errc())
      return false;
    out = f;
    outEnd = res.ptr;
    return true;
  }
  out = float(neg ? -val : val);
  outEnd = p;
  return true;
}

struct RoleMapEntry
{
  const char *name;
  int role;
};

constexpr RoleMapEntry kRoleMap[] = {
    {"Inner wall",              1},
    {"Outer wall",              2},
    {"Overhang wall",           3},
    {"Sparse infill",           4},
    {"Internal solid infill",   5},
    {"Top surface",             6},
    {"Ironing",                 7},
    {"Bridge",                  8},
    {"Gap infill",              9},
    {"Skirt",                  10},
    {"Support",                11},
    {"Support interface",      12},
    {"Prime tower",            13},
    {"Custom",                 14},
    {"Bottom surface",         15},
    {"Internal Bridge",        16},
    {"Brim",                   17},
    {"Support transition",     18},
    {"Multiple",               19},
};

PreviewColorRgb lerpColor(const float a[3], const float b[3], float t)
{
  return {a[0] + t * (b[0] - a[0]),
          a[1] + t * (b[1] - a[1]),
          a[2] + t * (b[2] - a[2])};
}

int canonicalRoleFromExtrusionRole(Slic3r::ExtrusionRole role)
{
  switch (role)
  {
    case Slic3r::erNone:                     return 0;
    case Slic3r::erPerimeter:                return 1;
    case Slic3r::erExternalPerimeter:        return 2;
    case Slic3r::erOverhangPerimeter:        return 3;
    case Slic3r::erInternalInfill:           return 4;
    case Slic3r::erSolidInfill:              return 5;
    case Slic3r::erTopSolidInfill:           return 6;
    case Slic3r::erBottomSurface:            return 15;
    case Slic3r::erIroning:                  return 7;
    case Slic3r::erBridgeInfill:             return 8;
    case Slic3r::erInternalBridgeInfill:     return 16;
    case Slic3r::erGapFill:                  return 9;
    case Slic3r::erSkirt:                    return 10;
    case Slic3r::erBrim:                     return 17;
    case Slic3r::erSupportMaterial:          return 11;
    case Slic3r::erSupportMaterialInterface: return 12;
    case Slic3r::erSupportTransition:        return 18;
    case Slic3r::erWipeTower:                return 13;
    case Slic3r::erCustom:                   return 14;
    case Slic3r::erMixed:                    return 19;
    default:                                 return 0;
  }
}

int kindForMoveType(Slic3r::EMoveType type)
{
  switch (type)
  {
    case Slic3r::EMoveType::Extrude:   return PreviewKindExtrude;
    case Slic3r::EMoveType::Travel:    return PreviewKindTravel;
    case Slic3r::EMoveType::Wipe:      return PreviewKindWipe;
    case Slic3r::EMoveType::Retract:   return PreviewKindRetract;
    case Slic3r::EMoveType::Unretract: return PreviewKindUnretract;
    case Slic3r::EMoveType::Seam:      return PreviewKindSeam;
    default:                           return -1;
  }
}

using ProcessorMove = Slic3r::GCodeProcessorResult::MoveVertex;

bool isBedPathMove(const ProcessorMove &move)
{
  return move.type == Slic3r::EMoveType::Extrude
      && move.extrusion_role != Slic3r::erCustom
      && move.width != 0.f && move.height != 0.f;
}

constexpr double kBedEpsilon = 3e-4; // upstream BedEpsilon = 3 * EPSILON (mm)

struct RectangularBed
{
  double minX = 0, minY = 0, maxX = 0, maxY = 0;
};

std::optional<RectangularBed> rectangularBed(const PreviewBedContext &bed)
{
  // Rectangle fast path: every polygon vertex sits on the bbox border pair
  // for both axes.
  double polyMinX = 0, polyMinY = 0, polyMaxX = 0, polyMaxY = 0;
  bool first = true;
  for (const QPointF &p : bed.polygonMm)
  {
    if (first)
    {
      polyMinX = polyMaxX = double(p.x());
      polyMinY = polyMaxY = double(p.y());
      first = false;
      continue;
    }
    polyMinX = std::min(polyMinX, double(p.x()));
    polyMaxX = std::max(polyMaxX, double(p.x()));
    polyMinY = std::min(polyMinY, double(p.y()));
    polyMaxY = std::max(polyMaxY, double(p.y()));
  }
  for (const QPointF &p : bed.polygonMm)
  {
    const bool onX = std::abs(double(p.x()) - polyMinX) <= kBedEpsilon
                  || std::abs(double(p.x()) - polyMaxX) <= kBedEpsilon;
    const bool onY = std::abs(double(p.y()) - polyMinY) <= kBedEpsilon
                  || std::abs(double(p.y()) - polyMaxY) <= kBedEpsilon;
    if (!(onX && onY))
      return std::nullopt;
  }
  return RectangularBed{polyMinX, polyMinY, polyMaxX, polyMaxY};
}

// Upstream BuildVolume::all_paths_inside (BuildVolume.cpp:532). Include
// internal interpolation vertices in the extrusion bounds, and ignore min Z.
struct ExtrusionBounds
{
  float minX = FLT_MAX, minY = FLT_MAX, maxX = -FLT_MAX, maxY = -FLT_MAX;
  float maxZ = -FLT_MAX;
  bool hasValid = false;

  void include(const ProcessorMove &move)
  {
    if (!isBedPathMove(move))
      return;
    hasValid = true;
    minX = std::min(minX, move.position.x());
    minY = std::min(minY, move.position.y());
    maxX = std::max(maxX, move.position.x());
    maxY = std::max(maxY, move.position.y());
    maxZ = std::max(maxZ, move.position.z());
  }

  void merge(const ExtrusionBounds &other)
  {
    minX = std::min(minX, other.minX);
    minY = std::min(minY, other.minY);
    maxX = std::max(maxX, other.maxX);
    maxY = std::max(maxY, other.maxY);
    maxZ = std::max(maxZ, other.maxZ);
    hasValid |= other.hasValid;
  }

  bool inside(const RectangularBed &bed, double maxHeight) const
  {
    return !hasValid
        || !(minX < bed.minX - kBedEpsilon || maxX > bed.maxX + kBedEpsilon
             || minY < bed.minY - kBedEpsilon || maxY > bed.maxY + kBedEpsilon
             || (maxHeight > 0.0 && double(maxZ) > maxHeight + kBedEpsilon));
  }
};

bool toolpathsContainedInPolygon(const Slic3r::GCodeProcessorResult &result,
                                 const PreviewBedContext &bed)
{
  // General polygon branch: even-odd containment per valid move endpoint,
  // plus the printable-height cap when one is configured.
  const auto insidePolygon = [&](double px, double py) {
    bool inside = false;
    const int n = bed.polygonMm.size();
    for (int i = 0, j = n - 1; i < n; j = i++)
    {
      const double xi = double(bed.polygonMm[i].x());
      const double yi = double(bed.polygonMm[i].y());
      const double xj = double(bed.polygonMm[j].x());
      const double yj = double(bed.polygonMm[j].y());
      if ((yi > py) != (yj > py)
          && px < (xj - xi) * (py - yi) / (yj - yi) + xi)
        inside = !inside;
    }
    return inside;
  };
  const double zLimit = bed.maxPrintHeightMm > 0.0
                            ? bed.maxPrintHeightMm + kBedEpsilon
                            : std::numeric_limits<double>::max();
  for (const Slic3r::GCodeProcessorResult::MoveVertex &mv : result.moves)
  {
    if (!isBedPathMove(mv))
      continue;
    if (!insidePolygon(double(mv.position.x()), double(mv.position.y()))
        || double(mv.position.z()) > zLimit)
      return false;
  }
  // Every valid move is inside (or there were none): contained, matching the
  // upstream !m_paths_bounding_box.defined short-circuit for the empty case.
  return true;
}

struct PreviewMoveScan
{
  size_t capacity = 0;
  ExtrusionBounds bounds;
};

// The capacity scan already visits every move. Compute rectangular bed bounds
// in that scan to avoid a second read of the raw MoveVertex array.
template<bool CheckBounds>
PreviewMoveScan scanPreviewMoves(const Slic3r::GCodeProcessorResult &result, size_t grain)
{
  const auto &moves = result.moves;
  tbb::task_group_context context(tbb::task_group_context::isolated);
  return tbb::parallel_reduce(tbb::blocked_range<size_t>(0, moves.size(), grain), PreviewMoveScan{},
      [&](const tbb::blocked_range<size_t> &range, PreviewMoveScan scan) {
        int tool = range.begin() ? moves[range.begin() - 1].extruder_id : 0;
        for (size_t i = range.begin(); i != range.end(); ++i) {
          const auto &move = moves[i];
          scan.capacity += !move.internal_only;
          scan.capacity += tool != move.extruder_id;
          tool = move.extruder_id;
          if constexpr (CheckBounds)
            scan.bounds.include(move);
        }
        return scan;
      }, [](PreviewMoveScan left, const PreviewMoveScan &right) {
        left.capacity += right.capacity;
        if constexpr (CheckBounds)
          left.bounds.merge(right.bounds);
        return left;
      }, context);
}

} // namespace

bool toolpathsContainedInBed(const Slic3r::GCodeProcessorResult &result,
                             const PreviewBedContext &bed)
{
  if (bed.polygonMm.isEmpty())
    return true;
  const auto rectangle = rectangularBed(bed);
  if (!rectangle)
    return toolpathsContainedInPolygon(result, bed);
  ExtrusionBounds bounds;
  for (const ProcessorMove &move : result.moves)
    bounds.include(move);
  return bounds.inside(*rectangle, bed.maxPrintHeightMm);
}

namespace
{

int classifyMoveKind(float dE, bool xyMoved, bool zMoved, bool wiping)
{
  if (wiping)
    return PreviewKindWipe;
  if (dE < 0.f)
    return xyMoved || zMoved ? PreviewKindTravel : PreviewKindRetract;
  if (dE > 0.f)
  {
    if (!xyMoved)
      return zMoved ? PreviewKindTravel : PreviewKindUnretract;
    return PreviewKindExtrude;
  }
  return xyMoved || zMoved ? PreviewKindTravel : -1;
}

// Even the 1.4x silent fallback must fit the integer display clock.
constexpr float kMaxPreviewSeconds = float(INT_MAX / 2);

float parseEstimatedTimeValueAscii(std::string_view value)
{
  auto v = trimAscii(value);
  if (v.empty())
    return 0.f;
  // Accept a complete clock, or Utils.hpp::get_time_dhms with or without
  // the whitespace between fields. Do not accept a valid-looking prefix.
  double total = 0.;
  if (v.find(':') != std::string_view::npos)
  {
    int fields = 0;
    while (true)
    {
      const size_t end = v.find(':');
      float n = 0.f;
      if (++fields > 3 || !fastParseFloat(v.substr(0, end), n) || n < 0.f
          || (fields > 1 && n >= 60.f))
        return 0.f;
      total = total * 60. + n;
      if (end == std::string_view::npos)
        break;
      v.remove_prefix(end + 1);
    }
  }
  else
  {
    int lastUnit = INT_MAX;
    while (!v.empty())
    {
      size_t end = 0;
      while (end < v.size() && (isAsciiDigit(v[end]) || v[end] == '.'))
        ++end;
      float n = 0.f;
      if (!fastParseFloat(v.substr(0, end), n))
        return 0.f;
      v = trimAscii(v.substr(end));
      if (v.empty() && lastUnit == INT_MAX)
        return n <= kMaxPreviewSeconds ? n : 0.f;
      if (v.empty())
        return 0.f;
      const char unit = asciiUpper(v.front());
      const int scale = unit == 'D' ? 86400 : unit == 'H' ? 3600 : unit == 'M' ? 60 : unit == 'S' ? 1 : 0;
      if (!scale || scale >= lastUnit)
        return 0.f;
      lastUnit = scale;
      total += n * double(scale);
      v = trimAscii(v.substr(1));
    }
  }
  return total > 0. && total <= kMaxPreviewSeconds ? float(total) : 0.f;
}

void readPrintTimeComment(std::string_view line, PreviewRenderPackage &pkg)
{
  // GCodeProcessor.cpp:1406-1413. First-layer estimates and the model-only
  // duration on a BBL line must never replace the entire job duration.
  if (istartsWithAscii(line, "estimated printing time"))
  {
    const auto eq = line.find('=');
    if (eq == std::string_view::npos)
      return;
    const auto tag = trimAscii(line.substr(0, eq));
    const float seconds = parseEstimatedTimeValueAscii(line.substr(eq + 1));
    if (seconds <= 0.f)
      return;
    if (iequalsAscii(tag, "estimated printing time (normal mode)"))
      pkg.normalTimeSecs = seconds;
    else if (iequalsAscii(tag, "estimated printing time (silent mode)"))
      pkg.stealthTimeSecs = seconds;
  }
  else if (istartsWithAscii(line, "model printing time:"))
  {
    constexpr std::string_view tag = "; total estimated time:";
    const size_t pos = ifindAscii(line, tag);
    if (pos == std::string_view::npos)
      return;
    const float seconds = parseEstimatedTimeValueAscii(line.substr(pos + tag.size()));
    // BBL emits the same tag in normal, then silent order.
    if (seconds > 0.f)
      (pkg.normalTimeSecs > 0.f && pkg.stealthTimeSecs <= 0.f ? pkg.stealthTimeSecs : pkg.normalTimeSecs) = seconds;
  }
}

// Text G-code provides job totals, not GCodeProcessor's per-move clocks.
// Allocate the remaining duration by the estimated motion times; retain
// pauses at their actual positions. The native processor path never uses this.
void finalizeExternalTime(PreviewRenderPackage &pkg, const std::vector<std::pair<size_t, float>> &dwells,
                          size_t timedMoves, const std::vector<std::pair<size_t, QString>> &customRoles)
{
  auto &clock = pkg.moveAccumulatedTime;
  if (clock.empty() || pkg.layerCount <= 0 || clock.size() != pkg.segments.size())
    return;
  const double motion = clock.back();
  if (!std::isfinite(motion) || motion < 0. || motion + pkg.dwellSeconds > kMaxPreviewSeconds)
  {
    clock.clear();
    return;
  }
  if (pkg.normalTimeSecs <= 0.f)
    pkg.normalTimeSecs = float(motion + pkg.dwellSeconds);

  // A declared total already includes G4. A trailing G4 belongs to the
  // final position, without adding geometry, layers or a fictitious move.
  const auto fill = [&](float total, std::vector<float> &times, QVector<float> &layers, float &maxTime) {
    const bool normal = &times == &clock;
    const double moving = std::max(0., double(total) - pkg.dwellSeconds);
    // A normal-mode footer can include an untagged ending sequence. Use
    // only that tail to reconcile the total with known TIME_ELAPSED marks.
    const double anchor = normal && timedMoves && timedMoves < clock.size()
                          && clock[timedMoves - 1] <= moving ? clock[timedMoves - 1] : 0.;
    const double scale = motion > anchor ? (moving - anchor) / (motion - anchor) : 0.;
    times.resize(clock.size());
    layers.fill(0.f, pkg.layerCount);
    std::array<double, PreviewStyle::kRoleCount> roleSeconds{};
    auto custom = customRoles.cbegin();
    auto pause = dwells.cbegin();
    double paused = 0.;
    double previousMotion = 0.;
    float previous = 0.f;
    for (size_t i = 0; i < clock.size(); ++i)
    {
      while (pause != dwells.cend() && pause->first <= i)
        paused += (pause++)->second;
      const double position = clock[i] <= anchor ? clock[i] : anchor + (clock[i] - anchor) * scale;
      const float now = i + 1 == clock.size() ? total : std::min(total, float(position + paused));
      times[i] = now;
      const auto &segment = pkg.segments[i];
      layers[qBound(0, segment.layer, pkg.layerCount - 1)] += now - previous;
      // Use the same calibrated interval as the slider, before adding G4.
      if (segment.kind == PreviewKindExtrude)
      {
        const double dt = std::max(0., position - previousMotion);
        roleSeconds[size_t(segment.role)] += dt;
        if (normal && !pkg.prepareTimeCaptured)
        {
          pkg.prepareTimeSeconds = std::min(total, float(previousMotion + paused));
          pkg.prepareTimeCaptured = true;
        }
        if (normal && segment.role == 0 && custom != customRoles.cend() && dt > 0.)
        {
          while (custom + 1 != customRoles.cend() && (custom + 1)->first <= i)
            ++custom;
          pkg.roleTimeAccum[custom->second] += dt;
        }
      }
      previousMotion = position;
      previous = now;
    }
    maxTime = *std::max_element(layers.cbegin(), layers.cend());
    auto &byIndex = normal ? pkg.roleTimeByIndex : pkg.roleTimeByIndexStealth;
    for (int role = 0; role < PreviewStyle::kRoleCount; ++role)
    {
      const double seconds = roleSeconds[size_t(role)];
      if (seconds <= 0.)
        continue;
      byIndex.insert(role, seconds);
      if (normal && role > 0)
        pkg.roleTimeAccum[PreviewStyle::roleLabel(role)] += seconds;
    }
  };

  // Both modes use the original motion weights. Compute silent first, then
  // reuse the original buffer for normal mode (no duplicate normal table).
  if (pkg.stealthTimeSecs > 0.f)
    fill(pkg.stealthTimeSecs, pkg.moveAccumulatedTimeStealth, pkg.layerTimesStealth, pkg.maxLayerTimeStealth);
  fill(pkg.normalTimeSecs, clock, pkg.layerTimes, pkg.maxLayerTime);
}

bool parseAxisAscii(std::string_view line, char axis, float &value)
{
  const size_t n = line.size();
  const char axisU = asciiUpper(axis);
  for (size_t i = 0; i < n; ++i)
  {
    if (asciiUpper(line[i]) != axisU)
      continue;
    if (i > 0 && !isAsciiSpace(line[i - 1]))
      continue;
    size_t j = i + 1;
    if (j >= n)
      continue;
    const size_t numStart = j;
    if (line[j] == '+' || line[j] == '-')
      ++j;
    bool sawDigit = false;
    bool sawDot = false;
    while (j < n)
    {
      const char c = line[j];
      if (isAsciiDigit(c))
        sawDigit = true;
      else if (c == '.' && !sawDot)
        sawDot = true;
      else
        break;
      ++j;
    }
    if (!sawDigit)
      continue;
    if (j < n && (line[j] == 'e' || line[j] == 'E'))
    {
      size_t k = j + 1;
      if (k < n && (line[k] == '+' || line[k] == '-'))
        ++k;
      size_t expDigits = k;
      while (k < n && isAsciiDigit(line[k]))
        ++k;
      if (k > expDigits)
        j = k;
    }
    float v = 0.f;
    if (!fastParseFloat(line.substr(numStart, j - numStart), v))
      continue;
    value = v;
    return true;
  }
  return false;
}

float parseWordFloatValueAscii(std::string_view line, char axis)
{
  const size_t n = line.size();
  const char axisU = asciiUpper(axis);
  for (size_t i = 0; i < n; ++i)
  {
    if (asciiUpper(line[i]) != axisU)
      continue;
    if (i > 0 && isAsciiAlnum(line[i - 1]))
      continue;
    size_t j = i + 1;
    if (j < n && line[j] == '-')
      ++j;
    const size_t numStart = i + 1;
    bool sawDigit = false;
    while (j < n && isAsciiDigit(line[j]))
    {
      sawDigit = true;
      ++j;
    }
    if (!sawDigit)
      continue;
    if (j < n && line[j] == '.')
    {
      size_t k = j + 1;
      while (k < n && isAsciiDigit(line[k]))
        ++k;
      if (k > j + 1)
        j = k;
    }
    if (j < n && isAsciiAlnum(line[j]))
      continue;
    float v = 0.f;
    if (fastParseFloat(line.substr(numStart, j - numStart), v))
      return v;
  }
  return -1.f;
}

inline float parseSValueAscii(std::string_view line)
{
  return parseWordFloatValueAscii(line, 'S');
}

inline float parseFValueAscii(std::string_view line)
{
  return parseWordFloatValueAscii(line, 'F');
}

bool matchTaggedFloatAscii(std::string_view line, std::string_view tag, float &value)
{
  size_t pos = ifindAscii(line, tag);
  while (pos != std::string_view::npos)
  {
    size_t j = pos + tag.size();
    while (j < line.size() && isAsciiSpace(line[j]))
      ++j;
    if (j < line.size() && (line[j] == ':' || line[j] == '='))
    {
      ++j;
      while (j < line.size() && isAsciiSpace(line[j]))
        ++j;
      if (j < line.size())
      {
        const char *numStart = line.data() + j;
        const char *lineEnd = line.data() + line.size();
        const char *p = numStart;
        if (*p == '+' || *p == '-')
          ++p;
        bool sawDigit = false;
        while (p < lineEnd && isAsciiDigit(*p))
        {
          sawDigit = true;
          ++p;
        }
        if (p < lineEnd && *p == '.')
        {
          const char *afterDot = p + 1;
          while (afterDot < lineEnd && isAsciiDigit(*afterDot))
          {
            sawDigit = true;
            ++afterDot;
          }
          if (sawDigit)
            p = afterDot;
        }
        if (sawDigit)
        {
          float v = 0.f;
          if (fastParseFloat(std::string_view(numStart, size_t(p - numStart)), v))
          {
            value = v;
            return true;
          }
        }
      }
    }
    const size_t next = ifindAscii(line.substr(pos + 1), tag);
    pos = (next == std::string_view::npos) ? std::string_view::npos : (pos + 1 + next);
  }
  return false;
}

bool parseNamedParamAscii(std::string_view line, std::string_view key, float &out)
{
  // Match whitespace-delimited `KEY = <float>` parameters (e.g. Klipper
  // SET_VELOCITY_LIMIT ACCEL=3000 SQUARE_CORNER_VELOCITY=6) without matching
  // longer identifiers such as ACCEL_TO_DECEL or MAX_ACCEL.
  if (key.empty() || line.size() < key.size() + 2)
    return false;
  size_t pos = ifindAscii(line, key);
  while (pos != std::string_view::npos)
  {
    const bool boundaryBefore = pos > 0 && isAsciiSpace(line[pos - 1]);
    size_t j = pos + key.size();
    while (j < line.size() && isAsciiSpace(line[j]))
      ++j;
    if (boundaryBefore && j < line.size() && line[j] == '=')
    {
      ++j;
      while (j < line.size() && isAsciiSpace(line[j]))
        ++j;
      if (j < line.size())
      {
        const char *numEnd = nullptr;
        float parsed = 0.f;
        if (fastParseFloatPrefix(line.data() + j, line.data() + line.size(), parsed, numEnd)
            && std::isfinite(parsed)
            && (numEnd == line.data() + line.size() || isAsciiSpace(*numEnd)))
        {
          out = parsed;
          return true;
        }
      }
    }
    const size_t next = ifindAscii(line.substr(pos + 1), key);
    pos = (next == std::string_view::npos) ? std::string_view::npos : (pos + 1 + next);
  }
  return false;
}

float normalizeFanSpeed(float raw)
{
  if (raw < 0.f)
    return 100.f;
  return qBound(0.f, raw / 255.f * 100.f, 100.f);
}

// Orca writes one diameter per physical slot, even when the nozzle count
// differs. A loose diameter comment in a third-party file can instead be a
// single shared value. Trust only a complete header/config block, including
// the footer used by non-BBL printers (GCode.cpp::append_full_config).
int externalToolLimit(std::string_view file)
{
  const auto blockLimit = [&](std::string_view start, std::string_view end) {
    const size_t begin = standaloneTagOffset(file, start);
    if (begin == std::string_view::npos)
      return 0;
    const size_t finish = standaloneTagOffset(file, end, begin + start.size());
    if (finish == std::string_view::npos)
      return 0;
    auto block = file.substr(begin + start.size(), finish - begin - start.size());
    while (!block.empty())
    {
      const size_t newline = block.find('\n');
      auto line = trimAscii(block.substr(0, newline));
      block.remove_prefix(newline == std::string_view::npos ? block.size() : newline + 1);
      if (line.empty() || line.front() != ';')
        continue;
      line = trimAscii(line.substr(1));
      const size_t sep = line.find_first_of(":=");
      if (sep == std::string_view::npos || trimAscii(line.substr(0, sep)) != "filament_diameter")
        continue;
      auto values = line.substr(sep + 1);
      int count = 0;
      for (;;)
      {
        const size_t comma = values.find(',');
        double diameter = 0.;
        if (!fastParseDouble(values.substr(0, comma), diameter)
            || !std::isfinite(diameter) || diameter <= 0.)
          return 0;
        if (++count == kToolIdLimit || comma == std::string_view::npos)
          return count;
        values.remove_prefix(comma + 1);
      }
    }
    return 0;
  };
  if (const int limit = blockLimit("; HEADER_BLOCK_START", "; HEADER_BLOCK_END"))
    return limit;
  if (const int limit = blockLimit("; CONFIG_BLOCK_START", "; CONFIG_BLOCK_END"))
    return limit;
  return kToolIdLimit;
}

int parseToolId(std::string_view token)
{
  int id = -1;
  if (token.size() < 2 || asciiUpper(token.front()) != 'T' || !isAsciiDigit(token[1])
      || !fastParseInt(token.substr(1), id) || id >= kToolIdLimit)
    return -1;
  return id;
}

QString parseColorTokenAscii(std::string_view line)
{
  auto isHex = [](char c) {
    return isAsciiDigit(c) || (c >= 'A' && c <= 'F') || (c >= 'a' && c <= 'f');
  };
  for (size_t i = 0; i + 6 < line.size(); ++i)
  {
    if (line[i] != '#')
      continue;
    size_t hexCount = 0;
    while (i + 1 + hexCount < line.size() && hexCount < 8 && isHex(line[i + 1 + hexCount]))
      ++hexCount;
    if (hexCount == 8 || hexCount == 6)
      return QString::fromLatin1(line.data() + i, int(1 + hexCount));
    if (hexCount >= 6)
      return QString::fromLatin1(line.data() + i, 7);
  }
  return {};
}

int roleForTypeAscii(std::string_view type)
{
  const std::string_view t = trimAscii(type);
  if (t.empty())
    return 0;
  for (const auto &entry : kRoleMap)
  {
    if (t == std::string_view(entry.name))
      return entry.role;
  }
  return 0;
}

// Per-extruder conversion (upstream get_used_filament_from_volume,
// GCodeViewer.cpp:3556-3561: each extruder's own diameter/density -- slot 0
// values must never blanket the other slots).
void finalizeFilamentTotals(PreviewRenderPackage &pkg,
                            float totalFilamentUsedMm,
                            float diameterMm,
                            float densityGcm3)
{
  pkg.filamentDiameter = diameterMm;
  pkg.filamentDensity = densityGcm3;
  if (pkg.segments.empty())
  {
    pkg.filamentUsed = QStringLiteral("--");
    pkg.filamentWeight = QStringLiteral("--");
    pkg.estimatedCost = QStringLiteral("--");
    pkg.totalFilamentGrams = 0.0;
    return;
  }
  pkg.filamentUsed = QStringLiteral("%1 m").arg(totalFilamentUsedMm / 1000.f, 0, 'f', 2);

  // Per-extruder conversion (upstream get_used_filament_from_volume,
  // GCodeViewer.cpp:3556-3561: each extruder's own diameter/density -- slot 0
  // values must never blanket the other slots).
  pkg.extruderUsedWeight.clear();
  double totalGrams = 0.0;
  for (auto it = pkg.extruderUsedLength.constBegin(); it != pkg.extruderUsedLength.constEnd(); ++it)
  {
    const float area = PreviewStyle::filamentCrossAreaMm2(pkg.slotDiameterMm(it.key()));
    const double grams = it.value() * area * pkg.slotDensityGcm3(it.key()) * 0.001;
    pkg.extruderUsedWeight[it.key()] = grams;
    totalGrams += grams;
  }
  pkg.totalFilamentGrams = totalGrams;
  pkg.filamentWeight = QStringLiteral("%1 g").arg(totalGrams, 0, 'f', 1);

  double totalCost = 0.0;
  for (auto it = pkg.extruderUsedWeight.constBegin(); it != pkg.extruderUsedWeight.constEnd(); ++it)
    totalCost += it.value() * pkg.slotPricePerKg(it.key()) * 0.001;
  pkg.estimatedCost = QStringLiteral("$%1").arg(totalCost, 0, 'f', 2);
}

// Called only after all events and segment counts are available. Tool colors
// are keyed by the actual filament id, including gaps and travel-only tools.
void finalizeColorPrintBands(PreviewRenderPackage &pkg)
{
  if (!pkg.extruderSegmentCounts.isEmpty())
    pkg.colorPrintExtruderCount = pkg.extruderSegmentCounts.lastKey() + 1;
  if (!pkg.extruderUsedLength.isEmpty())
    pkg.colorPrintExtruderCount = qMax(pkg.colorPrintExtruderCount, pkg.extruderUsedLength.lastKey() + 1);

  if (pkg.tickMarks.isEmpty())
    return;
  if (!std::is_sorted(pkg.tickMarks.cbegin(), pkg.tickMarks.cend()))
    std::stable_sort(pkg.tickMarks.begin(), pkg.tickMarks.end());

  for (const TickCode &tick : std::as_const(pkg.tickMarks))
  {
    if (tick.type == TickType::ColorChange)
    {
      // GCodeProcessor keeps a color per tool. Switching away and back
      // restores that tool's latest change, even after a pause.
      if (pkg.colorPrintChangesByTool.size() <= tick.extruder)
        pkg.colorPrintChangesByTool.resize(tick.extruder + 1);
      const int bandId = pkg.colorPrintExtruderCount + int(pkg.colorPrintBands.size());
      pkg.colorPrintChangesByTool[tick.extruder].append({tick.tick, bandId});
      pkg.colorPrintBands.append(QColor::isValidColorName(tick.color)
          ? tick.color : QStringLiteral("#0B2C7A"));
    }
    else if (tick.type == TickType::PausePrint || tick.type == TickType::CustomGcode
             || tick.type == TickType::Template)
    {
      if (pkg.colorPrintOptionLayers.isEmpty() || pkg.colorPrintOptionLayers.back() != tick.tick)
        pkg.colorPrintOptionLayers.append(tick.tick);
    }
  }
}

inline bool isDefaultVisibleKind(int kind)
{
  return kind == PreviewKindExtrude
      || kind == PreviewKindSeam
      || kind == PreviewKindToolChange;
}

inline bool isSegmentVisibleForOptions(const PreviewSegment &s,
                                       const PreviewPackOptions &options)
{
  bool visible = true;
  switch (s.kind)
  {
    case PreviewKindTravel:     visible = options.showTravelMoves;     break;
    case PreviewKindRetract:    visible = options.showRetractMoves;    break;
    case PreviewKindUnretract:  visible = options.showUnretractMoves;  break;
    case PreviewKindWipe:       visible = options.showWipeMoves;       break;
    case PreviewKindSeam:       visible = options.showSeamMarks;       break;
    case PreviewKindToolChange: visible = options.showToolChanges;     break;
    default:                    visible = true;                        break;
  }
  if (visible && options.viewMode == PreviewVT_Filament && s.kind != PreviewKindToolChange)
    visible = options.extruderVisibility.value(s.extruder_id, true);
  return visible;
}

// libvgcode ViewerImpl::get_vertex_color and update_color_ranges use the
// same four exceptions for visible travel and wipe moves.
inline bool isMotionGradient(int mode)
{
  return mode == PreviewVT_Speed || mode == PreviewVT_ActualSpeed
      || mode == PreviewVT_Acceleration || mode == PreviewVT_Jerk;
}

inline bool isScalarViewMode(int mode)
{
  switch (mode)
  {
    case PreviewVT_Height:
    case PreviewVT_Width:
    case PreviewVT_Speed:
    case PreviewVT_Acceleration:
    case PreviewVT_Flow:
    case PreviewVT_LayerTime:
    case PreviewVT_LayerTimeLog:
    case PreviewVT_FanSpeed:
    case PreviewVT_Temperature:
    case PreviewVT_ActualSpeed:
    case PreviewVT_Jerk:
    case PreviewVT_ActualFlow:
    case PreviewVT_PressureAdvance:
      return true;
    default:
      return false;
  }
}

inline float segmentScalarForMode(const PreviewSegment &s, int mode, float layerTime)
{
  switch (mode)
  {
    case PreviewVT_Height:          return s.height;
    case PreviewVT_Width:           return s.width;
    case PreviewVT_Speed:           return s.feedrate;
    case PreviewVT_Acceleration:    return s.acceleration;
    case PreviewVT_Flow:            return s.volumetric_rate;
    case PreviewVT_LayerTime:       return layerTime;
    case PreviewVT_LayerTimeLog:    return layerTime > 0.f ? std::log(layerTime) : 0.f;
    case PreviewVT_FanSpeed:        return std::max(0.f, s.fan_speed);
    case PreviewVT_Temperature:     return s.temperature;
    case PreviewVT_ActualSpeed:     return s.actual_speed;
    case PreviewVT_Jerk:            return s.jerk;
    case PreviewVT_ActualFlow:      return s.actual_flow;
    case PreviewVT_PressureAdvance: return s.pressure_advance;
    default:                        return 0.f;
  }
}

// Layer-time scalar under the active time mode (upstream m_layers
// get_layer_time(time_mode, layer), ViewerImpl set_time_mode). The stealth
// dataset is used only when the package actually carries one.
float segmentLayerTimeScalar(const PreviewSegment &s,
                             const PreviewRenderPackage &pkg,
                             bool useStealthTime)
{
  if (useStealthTime)
  {
    const auto &times = pkg.layerTimesStealth;
    const float seconds = times.at(qBound(0, s.layer, int(times.size()) - 1));
    if (seconds > 0.f)
      return seconds;
  }
  return pkg.normalLayerTime(s.layer);
}

// Consecutive moves normally use the same tool. Resolve each map only
// on a switch, and only if a move actually contributes to that statistic.
// The package is private during parsing; these maps are never shared or
// cleared while accumulating moves.
template<class Value>
struct PerToolTotal
{
  QMap<int, Value> &values;
  Value *current = nullptr;
  int last = -1;

  Value &operator[](int tool)
  {
    if (!current || last != tool) {
      current = &values[tool];
      last = tool;
    }
    return *current;
  }
};

void finalizePackage(PreviewRenderPackage &pkg)
{
  pkg.toolChangeCount = int(pkg.toolChangePositions.size());
  pkg.defaultModeMinValues.fill(FLT_MAX);
  pkg.defaultModeMaxValues.fill(-FLT_MAX);
  pkg.hasPrecomputedModeRanges = true;
  pkg.hasSceneBounds = false;
  pkg.extruderSegmentCounts.clear();

  float minX = FLT_MAX, minY = FLT_MAX, minZ = FLT_MAX;
  float maxX = -FLT_MAX, maxY = -FLT_MAX, maxZ = -FLT_MAX;
  bool hasDefaultBounds = false;

  float allMinX = FLT_MAX, allMinY = FLT_MAX, allMinZ = FLT_MAX;
  float allMaxX = -FLT_MAX, allMaxY = -FLT_MAX, allMaxZ = -FLT_MAX;
  bool hasAnyBounds = false;

  const auto includeScenePt = [](float sx, float sy, float sz,
                                 float &loX, float &loY, float &loZ,
                                 float &hiX, float &hiY, float &hiZ,
                                 bool &flag) {
    if (!std::isfinite(sx) || !std::isfinite(sy) || !std::isfinite(sz))
      return;
    loX = std::min(loX, sx);
    loY = std::min(loY, sy);
    loZ = std::min(loZ, sz);
    hiX = std::max(hiX, sx);
    hiY = std::max(hiY, sy);
    hiZ = std::max(hiZ, sz);
    flag = true;
  };

  const auto includeScalar = [&](int mode, float value) {
    if (value < pkg.defaultModeMinValues[size_t(mode)])
      pkg.defaultModeMinValues[size_t(mode)] = value;
    if (value > pkg.defaultModeMaxValues[size_t(mode)])
      pkg.defaultModeMaxValues[size_t(mode)] = value;
  };
  // One streaming pass over the immutable moves. Do not write a layer
  // clock into every record or walk all the records again for the sliders.
  if (pkg.layerCount > 0 && !pkg.segments.empty()) {
    pkg.layerFirstMove.fill(-1, pkg.layerCount);
    pkg.layerLastMove.fill(-1, pkg.layerCount);
  }
  int *first = pkg.layerFirstMove.data();
  int *last = pkg.layerLastMove.data();
  int runTool = 0, runSize = 0;
  float lastLayerTime = std::numeric_limits<float>::quiet_NaN();
  for (size_t i = 0; i < pkg.segments.size(); ++i)
  {
    const auto &s = pkg.segments[i];
    if (s.extruder_id != runTool) {
      if (runSize)
        pkg.extruderSegmentCounts[runTool] += runSize;
      runTool = s.extruder_id;
      runSize = 0;
    }
    ++runSize;
    if (s.layer >= 0 && s.layer < pkg.layerCount) {
      if (first[s.layer] < 0)
        first[s.layer] = int(i);
      last[s.layer] = int(i);
    }
    if (s.kind != PreviewKindTravel && pkg.layerCount > 0)
      pkg.lastPrintingMoveIndex = int(i);

    if (!isDefaultVisibleKind(s.kind)) {
      pkg.lineCount += s.drawsLine();
      // Fallback bounds are used only when no default-visible point exists.
      if (!hasDefaultBounds) {
        includeScenePt(s.x1, s.z1, -s.y1, allMinX, allMinY, allMinZ, allMaxX, allMaxY, allMaxZ, hasAnyBounds);
        includeScenePt(s.x2, s.z2, -s.y2, allMinX, allMinY, allMinZ, allMaxX, allMaxY, allMaxZ, hasAnyBounds);
      }
      continue;
    }
    includeScenePt(s.x1, s.z1, -s.y1, minX, minY, minZ, maxX, maxY, maxZ, hasDefaultBounds);
    includeScenePt(s.x2, s.z2, -s.y2, minX, minY, minZ, maxX, maxY, maxZ, hasDefaultBounds);

    if (s.kind != PreviewKindExtrude)
      continue;
    pkg.beadCount += s.drawsBead();
    const float seconds = pkg.normalLayerTime(s.layer);
    if (seconds != lastLayerTime) {
      lastLayerTime = seconds;
      includeScalar(PreviewVT_LayerTime, seconds);
      includeScalar(PreviewVT_LayerTimeLog, segmentScalarForMode(s, PreviewVT_LayerTimeLog, seconds));
    }
    // Fixed modes let the compiler fold the scalar dispatch at each call.
    const auto include = [&](int mode) {
      includeScalar(mode, segmentScalarForMode(s, mode, seconds));
    };
    include(PreviewVT_Speed);
    include(PreviewVT_Height);
    include(PreviewVT_Width);
    include(PreviewVT_Flow);
    include(PreviewVT_FanSpeed);
    include(PreviewVT_Temperature);
    include(PreviewVT_ActualSpeed);
    include(PreviewVT_Acceleration);
    include(PreviewVT_Jerk);
    include(PreviewVT_ActualFlow);
    include(PreviewVT_PressureAdvance);
  }
  if (runSize)
    pkg.extruderSegmentCounts[runTool] += runSize;

  if (hasDefaultBounds)
  {
    pkg.sceneMinX = minX; pkg.sceneMinY = minY; pkg.sceneMinZ = minZ;
    pkg.sceneMaxX = maxX; pkg.sceneMaxY = maxY; pkg.sceneMaxZ = maxZ;
    pkg.hasSceneBounds = true;
  }
  else if (hasAnyBounds)
  {
    pkg.sceneMinX = allMinX; pkg.sceneMinY = allMinY; pkg.sceneMinZ = allMinZ;
    pkg.sceneMaxX = allMaxX; pkg.sceneMaxY = allMaxY; pkg.sceneMaxZ = allMaxZ;
    pkg.hasSceneBounds = true;
  }
  finalizeColorPrintBands(pkg);
}

} // namespace

// ── PreviewRenderPackage per-slot accessors ────────────────────────────────
// (out of the anonymous namespace: these are struct member functions)

float PreviewRenderPackage::slotDiameterMm(int extruderId) const
{
  if (extruderId >= 0 && extruderId < filamentDiameters.size())
    return filamentDiameters[int(extruderId)];
  return filamentDiameter;
}

float PreviewRenderPackage::slotDensityGcm3(int extruderId) const
{
  if (extruderId >= 0 && extruderId < filamentDensities.size())
    return filamentDensities[int(extruderId)];
  return filamentDensity;
}

// Upstream cost per extruder slot (GCodeProcessor.cpp:1282-1293): the
// configured price wins per slot -- an explicit 0.0 stays 0.0 (config
// overwrite, GCodeProcessor.cpp:3345) -- and only slots with NO configured
// entry fall back to DEFAULT_FILAMENT_COST (GCodeProcessor.cpp:98).
double PreviewRenderPackage::slotPricePerKg(int extruderId) const
{
  if (filamentPrices.contains(extruderId))
    return filamentPrices.value(extruderId);
  return 29.99; // upstream DEFAULT_FILAMENT_COST
}

namespace PreviewStyle
{

const float kRoleColors[kRoleCount][3] = {
    {230 / 255.f, 179 / 255.f, 179 / 255.f},
    {255 / 255.f, 230 / 255.f,  77 / 255.f},
    {255 / 255.f, 125 / 255.f,  56 / 255.f},
    { 31 / 255.f,  31 / 255.f, 255 / 255.f},
    {176 / 255.f,  48 / 255.f,  41 / 255.f},
    {150 / 255.f,  84 / 255.f, 204 / 255.f},
    {240 / 255.f,  64 / 255.f,  64 / 255.f},
    {255 / 255.f, 140 / 255.f, 105 / 255.f},
    { 77 / 255.f, 128 / 255.f, 186 / 255.f},
    {255 / 255.f, 255 / 255.f, 255 / 255.f},
    {  0 / 255.f, 135 / 255.f, 110 / 255.f},
    {  0 / 255.f, 255 / 255.f,   0 / 255.f},
    {  0 / 255.f, 128 / 255.f,   0 / 255.f},
    {179 / 255.f, 227 / 255.f, 171 / 255.f},
    { 94 / 255.f, 209 / 255.f, 148 / 255.f},
    {102 / 255.f,  92 / 255.f, 199 / 255.f},
    { 77 / 255.f, 128 / 255.f, 186 / 255.f},
    {  0 / 255.f,  59 / 255.f, 110 / 255.f},
    {  0 / 255.f,  64 / 255.f,   0 / 255.f},
    {128 / 255.f, 128 / 255.f, 128 / 255.f},
};

const char *const kRoleLabels[kRoleCount] = {
    "Unknown",
    "Inner wall",
    "Outer wall",
    "Overhang wall",
    "Sparse infill",
    "Internal solid infill",
    "Top surface",
    "Ironing",
    "Bridge",
    "Gap infill",
    "Skirt",
    "Support",
    "Support interface",
    "Prime tower",
    "Custom",
    "Bottom surface",
    "Internal Bridge",
    "Brim",
    "Support transition",
    "Multiple",
};

const float kRangeColors[kRangeColorCount][3] = {
    {0.043f, 0.173f, 0.478f},
    {0.075f, 0.349f, 0.522f},
    {0.110f, 0.533f, 0.569f},
    {0.016f, 0.839f, 0.059f},
    {0.667f, 0.949f, 0.000f},
    {0.988f, 0.976f, 0.012f},
    {0.961f, 0.808f, 0.039f},
    {0.820f, 0.408f, 0.188f},
    {0.761f, 0.322f, 0.235f},
    {0.580f, 0.149f, 0.086f},
};

// libvgcode ViewerImpl::DEFAULT_OPTIONS_COLORS.
const float kTravelColor[3]        = {56.f / 255.f, 72.f / 255.f, 155.f / 255.f};
const float kRetractColor[3]       = {205.f / 255.f, 34.f / 255.f, 214.f / 255.f};
const float kUnretractColor[3]     = {73.f / 255.f, 173.f / 255.f, 207.f / 255.f};
const float kSeamColor[3]          = {230.f / 255.f, 230.f / 255.f, 230.f / 255.f};
const float kToolChangeColor[3]    = {193.f / 255.f, 190.f / 255.f, 99.f / 255.f};
const float kWipeColor[3]          = {1.f, 1.f, 0.f};

int roleForType(const QString &type)
{
  static const QHash<QString, int> roleHash = [] {
    QHash<QString, int> m;
    m.reserve(int(sizeof(kRoleMap) / sizeof(kRoleMap[0])));
    for (const auto &entry : kRoleMap)
      m.insert(QString::fromUtf8(entry.name), entry.role);
    return m;
  }();
  return roleHash.value(type.trimmed(), 0);
}

const QString &roleLabel(int role)
{
  static const QList<QString> labels = [] {
    QList<QString> l;
    l.reserve(kRoleCount);
    for (int i = 0; i < kRoleCount; ++i)
      l.push_back(QString::fromUtf8(kRoleLabels[i]));
    return l;
  }();
  const int safeRole = (role >= 0 && role < kRoleCount) ? role : 0;
  return labels[safeRole];
}

const float *kindBaseColor(int kind)
{
  switch (kind)
  {
    case PreviewKindTravel:     return kTravelColor;
    case PreviewKindRetract:    return kRetractColor;
    case PreviewKindUnretract:  return kUnretractColor;
    case PreviewKindWipe:       return kWipeColor;
    case PreviewKindSeam:       return kSeamColor;
    case PreviewKindToolChange: return kToolChangeColor;
    default:                    return kRoleColors[0];
  }
}

QString kindFeatureLabel(int kind)
{
  switch (kind)
  {
    case PreviewKindTravel:     return QStringLiteral("Travel");
    case PreviewKindRetract:    return QStringLiteral("Retract");
    case PreviewKindUnretract:  return QStringLiteral("Unretract");
    case PreviewKindWipe:       return QStringLiteral("Wipe");
    case PreviewKindSeam:       return QStringLiteral("Seam");
    case PreviewKindToolChange: return QStringLiteral("Tool change");
    default:                    return roleLabel(0);
  }
}

float filamentCrossAreaMm2(float diameterMm)
{
  return OWzx::processorFilamentArea(diameterMm);
}

int filamentSplitBucketForRole(int role)
{
  if (role == 11 || role == 12 || role == 18)
    return 1;
  if (role == 13)
    return 3;
  return 0;
}

PreviewColorRgb valueToGradient(float value, float minV, float maxV)
{
  if (maxV <= minV)
    return lerpColor(kRangeColors[4], kRangeColors[5], 0.5f);
  const float step = (maxV - minV) / float(kRangeColorCount - 1);
  const float globalT = std::max(0.f, value - minV) / step;
  const int lowIdx = qBound(0, int(globalT), kRangeColorCount - 1);
  const int highIdx = qBound(0, lowIdx + 1, kRangeColorCount - 1);
  return lerpColor(kRangeColors[lowIdx], kRangeColors[highIdx], globalT - float(lowIdx));
}

QString colorHex(const PreviewColorRgb &c)
{
  return QStringLiteral("#%1%2%3")
      .arg(qBound(0, int(c.r * 255.f + 0.5f), 255), 2, 16, QLatin1Char('0'))
      .arg(qBound(0, int(c.g * 255.f + 0.5f), 255), 2, 16, QLatin1Char('0'))
      .arg(qBound(0, int(c.b * 255.f + 0.5f), 255), 2, 16, QLatin1Char('0'));
}

bool isSameZ(float a, float b)
{
  return std::fabs(a - b) <= 0.0001f;
}

} // namespace PreviewStyle

void PreviewSourceIndex::reserveRows(size_t rows)
{
  rows_.reserve(rows);
  if (usesWideOffsets())
    offsetHigh_.reserve(rows);
}

void PreviewSourceIndex::appendRow(int lineNumber, int moveIndex, qsizetype offset)
{
  rows_.push_back({lineNumber, moveIndex, quint32(offset)});
  if (usesWideOffsets())
    offsetHigh_.push_back(quint32(quint64(offset) >> 32));
}

QString PreviewSourceIndex::lineTextAt(int idx) const
{
  if (rows_.empty())
    return sourceLines[idx].text;
  // Decode only the rows needed by the source window.
  const size_t row = size_t(idx);
  quint64 offset = rows_[row].offsetLow;
  if (!offsetHigh_.empty())
    offset |= quint64(offsetHigh_[row]) << 32;
  const qsizetype start = qsizetype(offset);
  const qsizetype end = textArena.indexOf('\n', start);
  const auto text = trimAscii({textArena.constData() + start,
                               size_t((end < 0 ? textArena.size() : end) - start)});
  return QString::fromUtf8(text.data(), qsizetype(text.size()));
}

size_t PreviewSourceIndex::estimatedMemoryBytes() const
{
  size_t bytes = size_t(textArena.capacity())
      + rows_.capacity() * sizeof(Row)
      + offsetHigh_.capacity() * sizeof(quint32)
      + size_t(sourceLines.size()) * sizeof(PreviewSourceGcodeLine);
  for (const auto &line : sourceLines)
    bytes += size_t(line.text.size()) * sizeof(QChar);
  bytes += size_t(fullConfig.size()) * 96;
  for (auto it = fullConfig.cbegin(); it != fullConfig.cend(); ++it)
    bytes += size_t(it.key().capacity() + it.value().toString().capacity()) * sizeof(QChar);
  return bytes;
}

bool PreviewPackOptions::matchesStaticRestOptions(const PreviewPackOptions &other) const
{
  if (viewMode != other.viewMode
      || showTravelMoves != other.showTravelMoves
      || showRetractMoves != other.showRetractMoves
      || showUnretractMoves != other.showUnretractMoves
      || showWipeMoves != other.showWipeMoves
      || showSeamMarks != other.showSeamMarks
      || showToolChanges != other.showToolChanges
      || stealthTime != other.stealthTime)
  {
    return false;
  }
  if (viewMode == PreviewVT_Filament || viewMode == PreviewVT_Tool)
  {
    if (configuredExtruderColors != other.configuredExtruderColors)
      return false;
    if (viewMode == PreviewVT_Filament && extruderVisibility != other.extruderVisibility)
      return false;
  }
  return true;
}

int PreviewRenderPackage::colorPrintBandIdFor(int layer, int extruderId) const
{
  if (!hasColorPrintBands())
    return -1;
  if (std::binary_search(colorPrintOptionLayers.cbegin(), colorPrintOptionLayers.cend(), layer))
    return colorPrintBandCount() - 1;

  if (extruderId >= 0 && extruderId < colorPrintChangesByTool.size())
  {
    const auto &changes = colorPrintChangesByTool.at(extruderId);
    const auto next = std::upper_bound(changes.cbegin(), changes.cend(), layer,
        [](int z, const ColorPrintChange &change) { return z < change.layer; });
    if (next != changes.cbegin())
      return std::prev(next)->bandId;
  }
  return extruderId >= 0 && extruderId < colorPrintExtruderCount ? extruderId : -1;
}

PreviewColorRgb PreviewRenderPackage::colorPrintBandColor(int bandId,
                                                          const QStringList &configured) const
{
  const int grayId = colorPrintBandCount() - 1;
  if (bandId < 0)
    return PreviewStyle::effectiveExtruderColor(0, configured);
  if (bandId < colorPrintExtruderCount)
    return PreviewStyle::effectiveExtruderColor(bandId, configured);
  if (bandId >= grayId)
    return {64.f / 255.f, 64.f / 255.f, 64.f / 255.f}; // upstream DUMMY_COLOR
  const QColor c(colorPrintBands.value(bandId - colorPrintExtruderCount));
  if (c.isValid())
    return {float(c.redF()), float(c.greenF()), float(c.blueF())};
  return {64.f / 255.f, 64.f / 255.f, 64.f / 255.f};
}

double PreviewRenderPackage::eventSecondsAt(int move, bool silent) const
{
  const auto it = std::upper_bound(clockOffsets.begin(), clockOffsets.end(), move,
      [](int index, const ClockOffset &offset) { return index < offset.firstMove; });
  if (it == clockOffsets.begin())
    return 0.;
  const auto &offset = *std::prev(it);
  return silent && !moveAccumulatedTimeStealth.empty() ? offset.silent : offset.normal;
}

size_t PreviewRenderPackage::estimatedMemoryBytes() const
{
  size_t bytes = sizeof(PreviewRenderPackage);
  bytes += clockOffsets.capacity() * sizeof(ClockOffset);
  bytes += segments.capacity() * sizeof(PreviewSegment);
  bytes += (moveAccumulatedTime.capacity() + moveAccumulatedTimeStealth.capacity()) * sizeof(float);
  bytes += size_t(layerTimesStealth.capacity()) * sizeof(float);
  bytes += size_t(layerFirstMove.capacity() + layerLastMove.capacity()) * sizeof(int);
  bytes += size_t(layerTimes.capacity() + layerZs.capacity()) * sizeof(float);
  bytes += size_t(colorPrintOptionLayers.capacity()) * sizeof(int);
  bytes += size_t(colorPrintChangesByTool.capacity()) * sizeof(QVector<ColorPrintChange>);
  for (const auto &changes : colorPrintChangesByTool)
    bytes += size_t(changes.capacity()) * sizeof(ColorPrintChange);
  bytes += size_t(colorPrintBands.capacity()) * sizeof(QString);
  bytes += size_t(tickMarks.capacity()) * sizeof(TickCode);
  bytes += size_t(prepackedOutput.gcv1Data.capacity());
  bytes += size_t(directMoveLineIndex.capacity()) * sizeof(quint32);
  bytes += size_t(toolChangePositions.capacity()) * sizeof(toolChangePositions.front());
  if (sourceIndex)
    bytes += sourceIndex->estimatedMemoryBytes();
  return bytes;
}

PreviewPackOptions PreviewGeometryBuilder::defaultPrepackOptions()
{
  PreviewPackOptions opt;
  opt.viewMode = PreviewVT_LineType;
  opt.showTravelMoves = false;
  opt.showRetractMoves = false;
  opt.showUnretractMoves = false;
  opt.showWipeMoves = false;
  opt.showSeamMarks = true;
  opt.showToolChanges = true;
  opt.topLayerOnly = true;
  opt.dimPreviousLayers = false;
  opt.fullColor = true;
  opt.currentMove = -1;
  opt.currentTopLayer = -1;
  return opt;
}

std::pair<float, float> PreviewGeometryBuilder::computeValueRange(
    const PreviewRenderPackage &pkg,
    const PreviewPackOptions &options)
{
  const int mode = options.viewMode;
  if (!isScalarViewMode(mode) || pkg.segments.empty())
    return {FLT_MAX, -FLT_MAX};

  const bool includeTravel = isMotionGradient(mode) && options.showTravelMoves;
  const bool includeWipe = isMotionGradient(mode) && options.showWipeMoves;
  // The precomputed ranges hold the NORMAL time dataset; the stealth
  // dataset re-scans (upstream re-colors on set_time_mode,
  // ViewerImpl.cpp:1530-1536).
  const bool useStealthTime = options.stealthTime && !pkg.layerTimesStealth.isEmpty()
      && (mode == PreviewVT_LayerTime || mode == PreviewVT_LayerTimeLog);
  if (pkg.hasPrecomputedModeRanges && !includeTravel && !includeWipe && !useStealthTime)
  {
    return {pkg.defaultModeMinValues[size_t(mode)],
            pkg.defaultModeMaxValues[size_t(mode)]};
  }

  float minV = FLT_MAX;
  float maxV = -FLT_MAX;
  for (const auto &s : pkg.segments)
  {
    if (s.kind != PreviewKindExtrude && !(includeTravel && s.kind == PreviewKindTravel)
        && !(includeWipe && s.kind == PreviewKindWipe))
      continue;
    const float v = segmentScalarForMode(s, mode, segmentLayerTimeScalar(s, pkg, useStealthTime));
    if (v < minV) minV = v;
    if (v > maxV) maxV = v;
  }
  return {minV, maxV};
}

float PreviewGeometryBuilder::segmentLayerTime(
    const PreviewSegment &s, const PreviewRenderPackage &pkg, const PreviewPackOptions &options)
{
  return segmentLayerTimeScalar(s, pkg, options.stealthTime && !pkg.layerTimesStealth.isEmpty());
}

bool PreviewGeometryBuilder::hasAnyVisibleSegment(
    QSpan<const PreviewSegment> segments,
    const PreviewPackOptions &options)
{
  for (const auto &s : segments)
  {
    if (isSegmentVisibleForOptions(s, options))
      return true;
  }
  return false;
}

PreviewPackOutput PreviewGeometryBuilder::packSegments(
    const PreviewRenderPackage &pkg,
    const PreviewPackOptions &options)
{
  PreviewPackOutput out;
  const auto &segments = pkg.segments;
  const int moveCount = pkg.moveCount;
  if (segments.empty())
    return out;

  const int mode = options.viewMode;
  std::vector<int> visibleIndices;
  visibleIndices.reserve(segments.size());
  for (int i = 0; i < int(segments.size()); ++i)
  {
    if (isSegmentVisibleForOptions(segments[i], options))
      visibleIndices.push_back(i);
  }
  if (visibleIndices.empty())
    return out;

  const int count = int(visibleIndices.size());
  const auto [minV, maxV] = computeValueRange(pkg, options);
  out.minValue = minV;
  out.maxValue = maxV;

  out.gcv1Data.resize(8 + count * int(sizeof(PreviewPackedSegment)));
  std::memcpy(out.gcv1Data.data(), "GCV1", 4);
  std::memcpy(out.gcv1Data.data() + 4, &count, 4);
  auto *packed = reinterpret_cast<PreviewPackedSegment *>(out.gcv1Data.data() + 8);

  const bool isScrubbed = !options.fullColor
      && options.topLayerOnly
      && options.currentMove >= 0
      && options.currentMove < moveCount;
  const int currentTopLayer = options.currentTopLayer;
  const bool useStealthTime = options.stealthTime && !pkg.layerTimesStealth.isEmpty();
  const bool colorPrint = mode == PreviewVT_Filament || mode == PreviewVT_Summary;
  const bool toolPalette = colorPrint || mode == PreviewVT_Tool;
  const bool motionGradient = isMotionGradient(mode);
  const bool scrubNeutral = mode == PreviewVT_LineType || toolPalette
      || mode == PreviewVT_ActualSpeed || mode == PreviewVT_Jerk
      || mode == PreviewVT_ActualFlow || mode == PreviewVT_PressureAdvance;
  int lastLayer = -1;
  int lastTool = -1;
  PreviewColorRgb lastColor;

  for (int i = 0; i < count; ++i)
  {
    const auto &s = segments[visibleIndices[i]];
    auto &p = packed[i];

    p.x1 = s.x1; p.y1 = s.y1; p.z1 = s.z1;
    p.x2 = s.x2; p.y2 = s.y2; p.z2 = s.z2;
    p.feedrate = s.feedrate;
    p.fan_speed = s.fan_speed;
    p.temperature = s.temperature;
    p.width = s.width;
    p.height = s.height;
    p.layer_time = segmentLayerTimeScalar(s, pkg, useStealthTime);
    p.acceleration = s.acceleration;
    p.jerk = s.jerk;
    p.pressure_advance = s.pressure_advance;
    p.actual_speed = s.actual_speed;
    p.actual_flow = s.actual_flow;
    p.extruder_id = s.extruder_id;
    p.layer = s.layer;
    p.move = s.move;
    p.role = s.role;

    const bool topLayerGray = isScrubbed && s.layer != currentTopLayer;
    const bool dimmed = !options.fullColor && options.dimPreviousLayers && topLayerGray && s.layer < currentTopLayer;

    // PathVertex::is_option excludes both travel and wipe. Travel shares
    // the tool/band palette with extrusion, while wipe never does.
    const bool option = s.kind == PreviewKindRetract || s.kind == PreviewKindUnretract
        || s.kind == PreviewKindSeam || s.kind == PreviewKindToolChange;
    PreviewColorRgb color;
    if (topLayerGray && !dimmed && scrubNeutral)
      color = {64.f / 255.f, 64.f / 255.f, 64.f / 255.f};
    else if (option || (s.kind == PreviewKindWipe && !motionGradient)
             || (s.kind == PreviewKindTravel && !motionGradient && !toolPalette
                 && mode != PreviewVT_FilamentId))
    {
      const float *base = PreviewStyle::kindBaseColor(s.kind);
      color = {base[0], base[1], base[2]};
    }
    else if (mode == PreviewVT_LineType)
    {
      const float *base = PreviewStyle::segmentBaseColor(s);
      color = {base[0], base[1], base[2]};
    }
    else if (toolPalette)
    {
      if (s.layer != lastLayer || s.extruder_id != lastTool)
      {
        lastLayer = s.layer;
        lastTool = s.extruder_id;
        const int band = colorPrint ? pkg.colorPrintBandIdFor(lastLayer, lastTool) : -1;
        lastColor = band >= 0
            ? pkg.colorPrintBandColor(band, options.configuredExtruderColors)
            : PreviewStyle::effectiveExtruderColor(lastTool, options.configuredExtruderColors);
      }
      color = lastColor;
    }
    else if (mode == PreviewVT_FilamentId)
    {
      const float id = qBound(0, s.extruder_id * 32, 255) / 255.f;
      color = {id, qBound(0, s.role * 12, 255) / 255.f, id};
    }
    else
    {
      const float value = segmentScalarForMode(s, mode, p.layer_time);
      color = PreviewStyle::valueToGradient(value, minV, maxV);
    }
    p.r = color.r;
    p.g = color.g;
    p.b = color.b;

    if (dimmed)
    {
      p.r *= 0.4f;
      p.g *= 0.4f;
      p.b *= 0.4f;
    }
  }

  return out;
}

std::shared_ptr<PreviewRenderPackage> PreviewGeometryBuilder::buildFromProcessorResult(
    const Slic3r::GCodeProcessorResult &result,
    const QString &gcodePath,
    const PreviewPackOptions &packOptions,
    const PreviewBedContext &bed)
{
  auto pkg = std::make_shared<PreviewRenderPackage>();
  PerToolTotal<double> toolMotionSeconds{pkg->toolMotionSeconds};
  PerToolTotal<double> toolMotionSecondsStealth{pkg->toolMotionSecondsStealth};
  PerToolTotal<double> extruderUsedLength{pkg->extruderUsedLength};
  PerToolTotal<std::array<double, 4>> filamentSplitLengthByExtruder{pkg->filamentSplitLengthByExtruder};
  pkg->sourceGcodePath = gcodePath;
  // Ghost-shell raft offset (upstream load_shells "adjust shells' z if raft
  // is present", GCodeViewer.cpp:3146-3155): carried on the package so the
  // renderer never touches slice-engine types.
  pkg->shellZOffsetMm = float(bed.shellZOffsetMm);

  // Internal speed-interpolation vertices do not produce segments. For
  // large inputs, reserve only for emitted records and possible tool ticks.
  constexpr size_t scanGrain = 16384;
  size_t capacity = result.moves.size();
  if (capacity < scanGrain) {
    pkg->toolpathsContainedInBed = toolpathsContainedInBed(result, bed);
  } else {
    const auto rectangle = bed.polygonMm.isEmpty() ? std::nullopt : rectangularBed(bed);
    if (rectangle) {
      const auto scan = scanPreviewMoves<true>(result, scanGrain);
      capacity = scan.capacity;
      pkg->toolpathsContainedInBed = scan.bounds.inside(*rectangle, bed.maxPrintHeightMm);
    } else {
      if (!bed.polygonMm.isEmpty())
        pkg->toolpathsContainedInBed = toolpathsContainedInPolygon(result, bed);
      capacity = scanPreviewMoves<false>(result, scanGrain).capacity;
    }
  }
  pkg->segments.reserve(capacity);
  pkg->moveAccumulatedTime.reserve(capacity);
  pkg->directMoveLineIndex.reserve(capacity);

  int layer = 0;
  int moveIndex = 0;
  float prevX = 0.f, prevY = 0.f, prevZ = 0.f;
  float printLayerZ = 0.f;
  bool hasPrintLayerZ = false;
  int extrudeMoveCount = 0;
  int travelMoveCount = 0;
  double feedrateSum = 0.0;
  int feedrateCount = 0;
  float totalFilamentUsed = 0.f;
  int lastExtruderId = 0;
  // OptionsZCorrector fixes only the last of several consecutive events.
  // Pair native markers with the next printing move, just like text tags.
  struct EventLayer { Slic3r::CustomGCode::Type type; int layer; int tool; };
  std::vector<EventLayer> eventLayers;
  size_t pendingEvent = 0;
  float layerSeconds = 0.f;
  float layerSecondsStealth = 0.f;

  // Per-extruder-slot configured values (upstream result vectors keep one
  // entry per filament slot; MIN_EXTRUDERS_COUNT slots always exist,
  // GCodeProcessor.cpp:2838-2841).
  pkg->filamentDiameters.clear();
  for (float d : result.filament_diameters)
    pkg->filamentDiameters.append(d > 0.f ? d : PreviewStyle::kDefaultFilamentDiameter);
  pkg->filamentDensities.clear();
  for (float d : result.filament_densities)
    pkg->filamentDensities.append(d > 0.f ? d : PreviewStyle::kDefaultFilamentDensity);
  const float filamentDiameter = !pkg->filamentDiameters.isEmpty()
      ? pkg->filamentDiameters.front() : PreviewStyle::kDefaultFilamentDiameter;
  const float filamentDensity = !pkg->filamentDensities.isEmpty()
      ? pkg->filamentDensities.front() : PreviewStyle::kDefaultFilamentDensity;
  // Every configured slot lands in the map -- an explicit 0.0 price stays
  // 0.0 (upstream config overwrite, GCodeProcessor.cpp:3345; the map keeps
  // only slots the processor exported).
  for (size_t i = 0; i < result.filament_costs.size(); ++i)
    pkg->filamentPrices[int(i)] = result.filament_costs[i];
  pkg->normalTimeSecs = result.print_statistics.modes[0].time;
  pkg->stealthTimeSecs = result.print_statistics.modes[1].time;
  pkg->prepareTimeSeconds = result.print_statistics.modes[0].prepare_time;
  pkg->prepareTimeCaptured = pkg->prepareTimeSeconds > 0.f;
  const bool hasStealthData = result.print_statistics.modes[1].time > 0.f;
  if (hasStealthData)
    pkg->moveAccumulatedTimeStealth.reserve(capacity);

  const auto &stats = result.print_statistics;
  const bool hasFilamentLedger = !stats.total_volumes_per_extruder.empty();

  // Canonical role IDs are dense. Materialize the public maps once,
  // preserving the order of duration and length additions within each role.
  struct RoleStats
  {
    int count = 0;
    double length = 0.;
    double seconds = 0.;
    double silentSeconds = 0.;
  };
  std::array<RoleStats, PreviewStyle::kRoleCount> roles{};
  std::array<int, PreviewKindCount> kindFeatureCounts{};

  // Preserve first-seen insertion order for the QHash-backed legend.
  constexpr int roleCount = PreviewStyle::kRoleCount;
  std::array<int, roleCount + PreviewKindCount> featureOrder{};
  size_t featureCount = 0;
  const auto countKindFeature = [&](int kind) {
    if (kindFeatureCounts[size_t(kind)]++ == 0)
      featureOrder[featureCount++] = roleCount + kind;
  };

  double motion = 0., silentMotion = 0.;
  const auto pushAccumulatedTime = [&](float dtNormal, float dtStealth) {
    motion += dtNormal;
    pkg->moveAccumulatedTime.push_back(float(motion));
    if (hasStealthData) {
      silentMotion += dtStealth;
      pkg->moveAccumulatedTimeStealth.push_back(float(silentMotion));
    }
  };

  double events = 0., silentEvents = 0.;
  for (const Slic3r::GCodeProcessorResult::MoveVertex &mv : result.moves)
  {
    if (mv.internal_only)
      continue;

    const float x = mv.position.x();
    const float y = mv.position.y();
    const float z = mv.position.z();

    if (mv.type == Slic3r::EMoveType::Color_change)
      eventLayers.push_back({Slic3r::CustomGCode::ColorChange, layer, mv.extruder_id});
    else if (mv.type == Slic3r::EMoveType::Pause_Print)
      eventLayers.push_back({Slic3r::CustomGCode::PausePrint, layer, mv.extruder_id});
    else if (mv.type == Slic3r::EMoveType::Custom_GCode)
      eventLayers.push_back({Slic3r::CustomGCode::Custom, layer, mv.extruder_id});

    // A relocated color/pause marker may still carry the previous tool.
    // Only a tool select or an actual path can establish a new tool.
    const int kind = kindForMoveType(mv.type);
    // GCodeViewer counts all non-internal records, including timed seams
    // and tool changes even when the selected extruder stays the same.
    if ((kind < 0 || kind == PreviewKindSeam)
        && (mv.time[0] > 0.f || (hasStealthData && mv.time[1] > 0.f))) {
      events += mv.time[0];
      if (hasStealthData)
        silentEvents += mv.time[1];
      pkg->clockOffsets.push_back({moveIndex, events, silentEvents});
    }
    if (int(mv.extruder_id) != lastExtruderId
        && (mv.type == Slic3r::EMoveType::Tool_change || kind == PreviewKindExtrude
            || kind == PreviewKindTravel || kind == PreviewKindWipe))
    {
      auto &tickSeg = pkg->segments.emplace_back();
      tickSeg.x1 = prevX;
      tickSeg.y1 = prevY;
      tickSeg.z1 = prevZ;
      tickSeg.x2 = prevX;
      tickSeg.y2 = prevY;
      tickSeg.z2 = prevZ + PreviewStyle::kMarkerTickHeight;
      tickSeg.extruder_id = int(mv.extruder_id);
      tickSeg.layer = layer;
      tickSeg.move = moveIndex;
      tickSeg.isTravel = true;
      tickSeg.role = 0;
      tickSeg.kind = PreviewKindToolChange;
      tickSeg.gcodeLine = int(mv.gcode_id);
      pkg->directMoveLineIndex.push_back(quint32(mv.gcode_id));
      pkg->kindCounts[PreviewKindToolChange] += 1;
      countKindFeature(PreviewKindToolChange);
      pushAccumulatedTime(0.f, 0.f);
      ++moveIndex;
      pkg->toolChangePositions.push_back({moveIndex - 1, int(mv.extruder_id)});
      ++pkg->toolSelections[int(mv.extruder_id)];
      lastExtruderId = int(mv.extruder_id);
    }

    if (kind >= 0)
    {
      const float dE = mv.delta_extruder;
      const bool extruding = kind == PreviewKindExtrude && dE > 0.00001f;
      const int role = extruding ? canonicalRoleFromExtrusionRole(mv.extrusion_role) : 0;
      // mm/s storage, upstream MoveVertex::feedrate / actual_feedrate
      // (GCodeProcessor.hpp:245-246).
      const float dt = mv.time[0];
      const float dtStealth = hasStealthData ? mv.time[1] : 0.f;
      const float feedrateMmSec = mv.feedrate;
      const float actualSpeed = mv.actual_feedrate > 0.f ? mv.actual_feedrate : feedrateMmSec;

      if (extruding)
      {
        if (!hasPrintLayerZ)
        {
          printLayerZ = z;
          hasPrintLayerZ = true;
          pkg->layerZs.append(z);
        }
        else if (!PreviewStyle::isSameZ(z, printLayerZ))
        {
          pkg->layerTimes.append(layerSeconds);
          pkg->maxLayerTime = qMax(pkg->maxLayerTime, layerSeconds);
          if (hasStealthData)
          {
            pkg->layerTimesStealth.append(layerSecondsStealth);
            pkg->maxLayerTimeStealth = qMax(pkg->maxLayerTimeStealth, layerSecondsStealth);
            layerSecondsStealth = 0.f;
          }
          ++layer;
          printLayerZ = z;
          pkg->layerZs.append(z);
          layerSeconds = 0.f;
        }
        while (pendingEvent < eventLayers.size())
          eventLayers[pendingEvent++].layer = layer;
      }

      auto &seg = pkg->segments.emplace_back();
      if (kind == PreviewKindSeam)
      {
        seg.x1 = x;
        seg.y1 = y;
        seg.z1 = z;
        seg.x2 = x;
        seg.y2 = y;
        seg.z2 = z + PreviewStyle::kMarkerTickHeight;
      }
      else
      {
        seg.x1 = prevX;
        seg.y1 = prevY;
        seg.z1 = prevZ;
        seg.x2 = x;
        seg.y2 = y;
        seg.z2 = z;
      }

      seg.feedrate = kind == PreviewKindSeam ? 0.f : feedrateMmSec;
      seg.fan_speed = mv.fan_speed;
      seg.temperature = mv.temperature;
      seg.width = mv.width;
      seg.height = mv.height;
      seg.acceleration = mv.acceleration;
      seg.volumetric_rate = extruding ? mv.feedrate * mv.mm3_per_mm : 0.f;
      seg.jerk = mv.jerk;
      seg.pressure_advance = mv.pressure_advance;
      seg.actual_speed = kind == PreviewKindSeam ? 0.f : actualSpeed;
      seg.actual_flow = extruding && mv.feedrate > 0.f && mv.actual_feedrate > 0.f
                            ? mv.actual_feedrate * mv.mm3_per_mm
                            : 0.f;
      seg.extruder_id = int(mv.extruder_id);
      seg.layer = layer;
      seg.move = moveIndex;
      seg.isTravel = (kind == PreviewKindTravel || kind == PreviewKindWipe);
      seg.role = quint8(role);
      seg.kind = quint8(kind);
      seg.gcodeLine = int(mv.gcode_id);
      if (seg.actual_speed < pkg->actualSpeedMin)
        pkg->actualSpeedMin = seg.actual_speed;
      if (seg.actual_speed > pkg->actualSpeedMax)
        pkg->actualSpeedMax = seg.actual_speed;

      const float moveDt = kind == PreviewKindSeam ? 0.f : dt;
      pushAccumulatedTime(moveDt, kind == PreviewKindSeam ? 0.f : dtStealth);
      if (moveDt > 0.f && mv.extruder_id < 255) {
        toolMotionSeconds[int(mv.extruder_id)] += moveDt;
        if (hasStealthData)
          toolMotionSecondsStealth[int(mv.extruder_id)] += dtStealth;
      }
      layerSeconds += moveDt;
      if (hasStealthData)
        layerSecondsStealth += kind == PreviewKindSeam ? 0.f : dtStealth;

      if (extruding)
      {
        auto &roleStats = roles[size_t(role)];
        if (roleStats.count++ == 0)
          featureOrder[featureCount++] = role;
        roleStats.length += dE;
        roleStats.seconds += dt;
        if (hasStealthData)
          roleStats.silentSeconds += dtStealth;

        // A complete processor ledger replaces these per-move estimates.
        if (!hasFilamentLedger)
        {
          const int bucket = PreviewStyle::filamentSplitBucketForRole(role);
          totalFilamentUsed += dE;
          extruderUsedLength[int(mv.extruder_id)] += dE;
          pkg->filamentSplitLength[bucket] += dE;
          filamentSplitLengthByExtruder[int(mv.extruder_id)][bucket] += dE;
        }
        if (feedrateMmSec > 0.f)
        {
          feedrateSum += feedrateMmSec;
          ++feedrateCount;
        }
        ++extrudeMoveCount;
      }
      else
      {
        countKindFeature(kind);
      }
      if (kind >= 0 && kind < PreviewKindCount)
        pkg->kindCounts[kind] += 1;
      if (kind == PreviewKindTravel)
        ++travelMoveCount;

      pkg->directMoveLineIndex.push_back(quint32(mv.gcode_id));
      ++moveIndex;
    }

    prevX = x;
    prevY = y;
    prevZ = z;
  }

  for (size_t i = 0; i < featureCount; ++i)
  {
    const int feature = featureOrder[i];
    if (feature >= roleCount)
    {
      const int kind = feature - roleCount;
      pkg->featureCount[PreviewStyle::kindFeatureLabel(kind)] += kindFeatureCounts[size_t(kind)];
      continue;
    }

    const auto &roleStats = roles[size_t(feature)];
    const auto &label = PreviewStyle::roleLabel(feature);
    pkg->featureCount[label] += roleStats.count;
    pkg->roleFilamentLength.insert(feature, roleStats.length);
    pkg->roleTimeByIndex.insert(feature, roleStats.seconds);
    pkg->roleTimeAccum.insert(label, roleStats.seconds);
    if (hasStealthData)
      pkg->roleTimeByIndexStealth.insert(feature, roleStats.silentSeconds);
  }

  pkg->moveCount = moveIndex;
  pkg->layerCount = qMax(1, hasPrintLayerZ ? layer + 1 : 1);
  pkg->layerTimes.append(layerSeconds);
  pkg->maxLayerTime = qMax(pkg->maxLayerTime, layerSeconds);
  if (hasStealthData)
  {
    // The loop above appended one entry per completed layer; close the table
    // with the final layer's seconds so it stays layerCount-aligned.
    pkg->layerTimesStealth.append(layerSecondsStealth);
    pkg->maxLayerTimeStealth = qMax(pkg->maxLayerTimeStealth, layerSecondsStealth);
    if (pkg->layerTimesStealth.size() < pkg->layerCount)
      pkg->layerTimesStealth.resize(pkg->layerCount);
  }
  pkg->extrudeMoveCount = extrudeMoveCount;
  pkg->travelMoveCount = travelMoveCount;

  // A modes[Silent] total without real per-move silent times (all-zero
  // dataset) must not switch the time tables to zeros -- drop it so the
  // x1.4 heuristic stands in (upstream get_time_modes skips zero modes).
  if (hasStealthData && !pkg->moveAccumulatedTimeStealth.empty()
      && pkg->moveAccumulatedTimeStealth.back() <= 0.f)
  {
    pkg->moveAccumulatedTimeStealth.clear();
    pkg->layerTimesStealth.clear();
    pkg->maxLayerTimeStealth = 0.f;
    pkg->roleTimeByIndexStealth.clear();
  }

  if (feedrateCount > 0)
    pkg->avgSpeed = QStringLiteral("%1 mm/s").arg(feedrateSum / feedrateCount, 0, 'f', 1);
  else
    pkg->avgSpeed = QStringLiteral("--");

  if (hasFilamentLedger) {
    // For engine slices, use precisely the same physical rolls as the G-code
    // footer. Move estimates are only used for incomplete/external streams.
    const auto ledger = filamentLedger(stats,
        [&](size_t id) { return pkg->slotDiameterMm(int(id)); },
        [&](size_t id) { return pkg->slotDensityGcm3(int(id)); });
    for (const auto &[id, row] : ledger) {
      pkg->filamentSplitLengthByExtruder[int(id)] = row.splitMm;
      pkg->extruderUsedLength[int(id)] = row.lengthMm;
      totalFilamentUsed += row.lengthMm;
      for (size_t i = 0; i < row.splitMm.size(); ++i)
        pkg->filamentSplitLength[i] += row.splitMm[i];
    }
  } else if (!stats.flush_per_filament.empty())
  {
    for (const auto &flush : result.print_statistics.flush_per_filament)
    {
      const float area = PreviewStyle::filamentCrossAreaMm2(pkg->slotDiameterMm(int(flush.first)));
      if (area <= 0.f)
        continue;
      const float flushMm = float(flush.second) / area;
      pkg->filamentSplitLength[2] += flushMm;
      pkg->filamentSplitLengthByExtruder[int(flush.first)][2] += flushMm;
      totalFilamentUsed += flushMm;
      pkg->extruderUsedLength[int(flush.first)] += flushMm;
    }
  }

  finalizeFilamentTotals(*pkg, totalFilamentUsed, filamentDiameter, filamentDensity);

  const auto &items = result.custom_gcode_per_print_z;
  const auto &zs = pkg->layerZs;
  // Layers::update also recognizes option vertices without tick metadata.
  if (items.empty())
  {
    for (const auto &event : eventLayers)
    {
      if (event.type == Slic3r::CustomGCode::PausePrint || event.type == Slic3r::CustomGCode::Custom)
      {
        const auto type = event.type == Slic3r::CustomGCode::PausePrint
            ? TickType::PausePrint : TickType::CustomGcode;
        pkg->tickMarks.append({event.layer, type, event.tool, {}, {}});
      }
    }
  }
  const bool paired = eventLayers.size() == items.size()
      && std::equal(eventLayers.begin(), eventLayers.end(), items.begin(),
                    [](const EventLayer &event, const auto &item) {
                      return event.type == item.type && event.tool + 1 == item.extruder;
                    });
  const bool sortedZ = !paired && std::is_sorted(zs.cbegin(), zs.cend());
  for (size_t i = 0; i < items.size(); ++i)
  {
    const auto &item = items[i];
    if (!std::isfinite(item.print_z) || item.extruder < 0 || item.extruder > kToolIdLimit)
      continue;
    int layerIdx = 0;
    if (paired)
      layerIdx = eventLayers[i].layer;
    else
    {
      // Imported results may contain only print_z records. Sequential
      // object printing can restart Z, so preserve exact matches there.
      const float z = float(item.print_z);
      auto pos = zs.cend();
      if (sortedZ)
        pos = std::lower_bound(zs.cbegin(), zs.cend(), z - 0.0001f);
      else
      {
        pos = std::find_if(zs.cbegin(), zs.cend(), [z](float v) { return PreviewStyle::isSameZ(v, z); });
        if (pos == zs.cend())
          pos = std::find_if(zs.cbegin(), zs.cend(), [z](float v) { return v >= z - 0.0001f; });
      }
      if (pos == zs.cend())
        continue;
      layerIdx = int(pos - zs.cbegin());
    }
    TickType type = TickType::CustomGcode;
    switch (item.type)
    {
      case Slic3r::CustomGCode::ColorChange: type = TickType::ColorChange; break;
      case Slic3r::CustomGCode::PausePrint:  type = TickType::PausePrint;  break;
      case Slic3r::CustomGCode::Custom:      type = TickType::CustomGcode; break;
      case Slic3r::CustomGCode::ToolChange:  type = TickType::ToolChange;  break;
      case Slic3r::CustomGCode::Template:    type = TickType::Template;    break;
      default: continue;
    }
    TickCode tick;
    tick.tick = layerIdx;
    tick.type = type;
    tick.extruder = qMax(0, int(item.extruder) - 1);
    tick.color = QString::fromStdString(item.color);
    tick.extra = QString::fromStdString(item.extra);
    pkg->tickMarks.append(tick);
  }

  if (result.conflict_result.has_value())
  {
    pkg->conflictInfo.valid = true;
    pkg->conflictInfo.objName1 = QString::fromStdString(result.conflict_result->_objName1);
    pkg->conflictInfo.objName2 = QString::fromStdString(result.conflict_result->_objName2);
    pkg->conflictInfo.heightMm = float(result.conflict_result->_height);
    int layerIdx = result.conflict_result->layer;
    if (layerIdx < 0 || layerIdx >= pkg->layerCount)
    {
      layerIdx = -1;
      for (int i = 0; i < pkg->layerZs.size(); ++i)
      {
        if (pkg->layerZs[i] >= pkg->conflictInfo.heightMm - 0.001f)
        {
          layerIdx = i;
          break;
        }
      }
      if (layerIdx < 0 && pkg->layerCount > 0)
        layerIdx = pkg->layerCount - 1;
    }
    pkg->conflictInfo.layer = layerIdx;
  }

  PreviewPackOptions prepack = packOptions;
  prepack.fullColor = true;
  prepack.currentMove = pkg->moveCount;
  prepack.currentTopLayer = qMax(0, pkg->layerCount - 1);
  pkg->prepackedOptions = prepack;
  finalizePackage(*pkg);

  return pkg;
}

namespace
{
bool openPreviewInput(QFile &file, const QString &path)
{
#ifdef Q_OS_WIN
  const QFileInfo info(path);
  if (info.isNativePath()) {
    QString native = QDir::toNativeSeparators(info.absoluteFilePath());
    if (!native.startsWith(QLatin1String("\\\\?\\")) && !native.startsWith(QLatin1String("\\\\.\\"))) {
      if (native.startsWith(QLatin1String("\\\\")))
        native = QStringLiteral("\\\\?\\UNC\\") + native.mid(2);
      else
        native.prepend(QStringLiteral("\\\\?\\"));
    }

    // A read-only snapshot must share deletion on Windows. The ordinary
    // QFile open shares reads and writes, but blocks external replacements.
    const HANDLE handle = CreateFileW(
        reinterpret_cast<LPCWSTR>(native.utf16()), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
      return false;
    const int fd = ::_open_osfhandle(reinterpret_cast<std::intptr_t>(handle), _O_RDONLY | _O_BINARY);
    if (fd == -1) {
      CloseHandle(handle);
      return false;
    }
    if (file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle))
      return true;
    ::_close(fd);
    return false;
  }
#endif
  file.setFileName(path);
  return file.open(QIODevice::ReadOnly);
}

// Read once into the source window's own arena. An external writer may
// truncate or replace a file during parsing. Never dereference a file mapping
// past the new EOF, or accept a partially read document.
std::shared_ptr<PreviewSourceIndex> readPreviewText(
    const QString &path, const std::shared_ptr<std::atomic_bool> &cancelFlag)
{
  QFile file;
  if ((cancelFlag && cancelFlag->load()) || !openPreviewInput(file, path))
    return {};
  const qint64 size = file.size();
  if (size < 0 || size > QByteArray::maxSize())
    return {};
  auto index = std::make_shared<PreviewSourceIndex>();
  index->textArena.resizeForOverwrite(size);
  for (qint64 offset = 0; offset < size;)
  {
    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
      return {};
    const qint64 n = file.read(index->textArena.data() + offset,
                               std::min<qint64>(size - offset, 1024 * 1024));
    if (n <= 0)
      return {};
    offset += n;
  }
  file.close();
  return index;
}

// The fallback text parser also reserves space for candidate commands.
struct SourceCounts
{
  size_t lines = 0;
  size_t rows = 0;
  size_t commands = 0;
};

bool countSourceRows(const char *p, const char *end, SourceCounts &counts,
                     const std::shared_ptr<std::atomic_bool> &cancelFlag)
{
  while (p < end)
  {
    if ((counts.lines++ & 4095) == 0 && cancelFlag && cancelFlag->load(std::memory_order_relaxed))
      return false;
    const auto *lf = static_cast<const char *>(std::memchr(p, '\n', size_t(end - p)));
    const char *stop = lf ? lf : end;
    while (p < stop && isAsciiSpace(*p))
      ++p;
    if (p < stop)
    {
      ++counts.rows;
      counts.commands += stop - p >= 2 && *p != ';';
    }
    p = lf ? lf + 1 : end;
  }
  return true;
}

} // namespace

bool PreviewSourceIndex::indexDirectMoves(
    const QVector<quint32> &directMoveLineIndex,
    const std::shared_ptr<std::atomic_bool> &cancelFlag)
{
  struct Part
  {
    Part(const char *start, const char *stop) : begin(start), end(stop) {}
    const char *begin, *end;
    SourceCounts counts;
    size_t rowBase = 0;
    int lineBase = 0;
    qsizetype moveBase = 0;
    QVariantMap config;
    bool complete = false;
  };

  if (directMoveLineIndex.size() > INT_MAX)
    return false;
  const char *data = textArena.constData(), *end = data + textArena.size();
  constexpr size_t chunkBytes = 512 * 1024;
  std::vector<Part> parts;
  // Cut only after LF, including when one comment spans several chunks.
  for (const char *p = data; p < end;)
  {
    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
      return false;
    const char *next = end;
    if (size_t(end - p) > chunkBytes && textArena.size() >= 2 * qsizetype(chunkBytes))
    {
      if (auto *lf = static_cast<const char *>(std::memchr(p + chunkBytes, '\n', size_t(end - p) - chunkBytes)))
        next = lf + 1;
    }
    parts.emplace_back(p, next);
    p = next;
  }

  const auto runParts = [&](auto work) {
    if (parts.size() == 1)
      return work(parts.front());
    tbb::task_group_context context(tbb::task_group_context::isolated);
    tbb::parallel_for(size_t(0), parts.size(), [&](size_t i) {
      parts[i].complete = work(parts[i]);
    }, context);
    return std::all_of(parts.begin(), parts.end(), [](const Part &p) { return p.complete; });
  };
  if (!runParts([&](Part &part) {
        return countSourceRows(part.begin, part.end, part.counts, cancelFlag);
      }))
    return false;

  // Prefix counts give disjoint output ranges. Keep the original forward
  // cursor even when relocated markers produce duplicate or decreasing IDs.
  size_t lines = 0, rows = 0;
  qsizetype move = 0;
  for (Part &part : parts)
  {
    if (part.counts.lines > size_t(INT_MAX) - lines)
      return false;
    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
      return false;
    while (move < directMoveLineIndex.size() && directMoveLineIndex[move] <= lines)
      ++move;
    part.moveBase = move;
    part.lineBase = int(lines);
    part.rowBase = rows;
    lines += part.counts.lines;
    rows += part.counts.rows;
  }
  rows_.resize(rows);
  offsetHigh_.resize(usesWideOffsets() ? rows : 0);
  const bool wide = !offsetHigh_.empty();
  const auto fill = [&](Part &part) {
    qsizetype cursor = part.moveBase;
    int line = part.lineBase;
    size_t row = part.rowBase;
    for (const char *p = part.begin; p < part.end;)
    {
      if ((line & 1023) == 0 && cancelFlag && cancelFlag->load(std::memory_order_relaxed))
        return false;
      const auto *lf = static_cast<const char *>(std::memchr(p, '\n', size_t(part.end - p)));
      const std::string_view raw = trimAscii({p, size_t((lf ? lf : part.end) - p)});
      p = lf ? lf + 1 : part.end;
      ++line;
      if (raw.empty())
        continue;
      while (cursor < directMoveLineIndex.size() && directMoveLineIndex[cursor] < quint32(line))
        ++cursor;
      const size_t offset = size_t(raw.data() - data);
      rows_[row] = {line, int(cursor), quint32(offset)};
      if (wide)
        offsetHigh_[row] = quint32(quint64(offset) >> 32);
      ++row;
      if (raw.size() > 4 && raw[0] == ';' && raw[1] == ' ')
      {
        const auto body = raw.substr(2);
        const size_t eq = body.find(" = ");
        if (eq > 0 && eq != std::string_view::npos)
        {
          const auto k = trimAscii(body.substr(0, eq));
          const auto v = trimAscii(body.substr(eq + 3));
          part.config.insert(QString::fromUtf8(k.data(), qsizetype(k.size())),
                             QString::fromUtf8(v.data(), qsizetype(v.size())));
        }
      }
    }
    return row == part.rowBase + part.counts.rows;
  };
  if (!runParts(fill))
    return false;
  // The last occurrence of a setting wins in file order.
  for (Part &part : parts)
    fullConfig.insert(std::move(part.config));
  return !cancelFlag || !cancelFlag->load(std::memory_order_relaxed);
}

namespace
{
bool isOrcaFamilyProducerComment(std::string_view comment)
{
  // Mirrors upstream GCodeProcessor::Producers and ConfigBase::load_from_gcode_file.
  return comment.find("generated by OrcaSlicer") != std::string_view::npos
      || comment.find("generated by BambuStudio") != std::string_view::npos
      || comment.find("generated by PrusaSlicer") != std::string_view::npos
      || comment.find("generated by SuperSlicer") != std::string_view::npos
      || comment.find("generated by Slic3r") != std::string_view::npos
      || istartsWithAscii(comment, "OrcaSlicer")
      || istartsWithAscii(comment, "BambuStudio");
}

size_t standaloneTagOffsetFromEnd(std::string_view gcode, std::string_view tag)
{
  size_t pos = gcode.rfind(tag);
  while (pos != std::string_view::npos)
  {
    const size_t prev = gcode.rfind('\n', pos);
    const size_t start = prev == std::string_view::npos ? 0 : prev + 1;
    const size_t end = gcode.find('\n', pos);
    if (trimAscii(gcode.substr(start, end - start)) == tag)
      return pos;
    if (start == 0)
      break;
    pos = gcode.rfind(tag, start - 1);
  }
  return std::string_view::npos;
}

bool detectBblTagDialect(std::string_view execSection, const std::string &printerModel)
{
  const bool modelIsBbl = istartsWithAscii(printerModel, "Bambu Lab");
  const size_t headerWindow = std::min<size_t>(execSection.size(), 256 * 1024);
  size_t pos = standaloneTagOffset(execSection.substr(0, headerWindow), "; EXECUTABLE_BLOCK_START");
  if (pos == std::string_view::npos)
    pos = 0;
  const size_t scanLimit = std::min<size_t>(execSection.size(), pos + 256 * 1024);
  while (pos < scanLimit)
  {
    const size_t nl = execSection.find('\n', pos);
    const size_t end = (nl == std::string_view::npos || nl > scanLimit) ? scanLimit : nl;
    const std::string_view line = trimAscii(execSection.substr(pos, end - pos));
    pos = (nl == std::string_view::npos) ? scanLimit : (nl + 1);
    if (line.size() < 6 || line.front() != ';')
      continue;
    if (line.compare(0, 11, "; FEATURE: ") == 0 || line == "; CHANGE_LAYER")
      return true;
    if (line.compare(0, 6, ";TYPE:") == 0 || line == ";LAYER_CHANGE")
      return false;
  }
  return modelIsBbl;
}

struct EmbeddedOrcaConfig
{
  Slic3r::FullPrintConfig config;
  size_t configStart = std::string_view::npos;
  size_t configEnd = std::string_view::npos;
  bool isBblPrinter = false;
};

bool loadEmbeddedOrcaConfig(std::string_view gcode, EmbeddedOrcaConfig &out)
{
  const size_t configStart = standaloneTagOffsetFromEnd(gcode, "; CONFIG_BLOCK_START");
  if (configStart == std::string_view::npos)
    return false;
  const size_t configBodyStart = gcode.find('\n', configStart);
  if (configBodyStart == std::string_view::npos)
    return false;
  const size_t configEnd = standaloneTagOffset(gcode, "; CONFIG_BLOCK_END", configBodyStart + 1);
  if (configEnd == std::string_view::npos || configEnd <= configBodyStart)
    return false;

  // Verify producer header before CONFIG_BLOCK_START (mirrors ConfigBase::load_from_gcode_file).
  bool hasProducer = false;
  size_t cursor = 0;
  size_t nonCommentLines = 0;
  while (cursor < configStart)
  {
    const size_t nl = gcode.find('\n', cursor);
    const size_t lineEnd = (nl == std::string_view::npos || nl > configStart) ? configStart : nl;
    const std::string_view line = trimAscii(gcode.substr(cursor, lineEnd - cursor));
    cursor = (nl == std::string_view::npos) ? configStart : (nl + 1);
    if (line.empty())
      continue;
    if (line.front() == ';')
    {
      if (isOrcaFamilyProducerComment(trimAscii(line.substr(1))))
      {
        hasProducer = true;
        break;
      }
    }
    else if (++nonCommentLines > 64)
    {
      break;
    }
  }
  if (!hasProducer)
    return false;

  Slic3r::CNumericLocalesSetter localesSetter;
  Slic3r::DynamicPrintConfig dynConfig;
  Slic3r::ConfigSubstitutionContext substitutions(
      Slic3r::ForwardCompatibilitySubstitutionRule::EnableSilent);
  size_t keyValuePairs = 0;
  std::string_view block = gcode.substr(configBodyStart + 1, configEnd - (configBodyStart + 1));
  while (!block.empty())
  {
    const size_t nl = block.find('\n');
    const std::string_view rawLine = trimAscii(block.substr(0, nl));
    block.remove_prefix(nl == std::string_view::npos ? block.size() : nl + 1);
    if (rawLine.size() < 4 || rawLine.front() != ';')
      continue;
    const size_t eq = rawLine.find('=');
    if (eq == std::string_view::npos || eq <= 1)
      continue;
    const std::string_view key = trimAscii(rawLine.substr(1, eq - 1));
    const std::string_view value = trimAscii(rawLine.substr(eq + 1));
    if (key.empty())
      continue;
    try
    {
      dynConfig.set_deserialize(std::string(key), std::string(value), substitutions);
      ++keyValuePairs;
    }
    catch (const Slic3r::UnknownOptionException &)
    {
    }
    catch (const std::exception &)
    {
    }
  }
  // Same completeness gate as upstream ConfigBase::load_from_gcode_file:
  // partial/synthetic config snippets stay on the external fallback parser.
  if (keyValuePairs < 80)
    return false;

  dynConfig.handle_legacy_composite();
  out.config.apply(Slic3r::FullPrintConfig::defaults());
  out.config.apply(dynConfig, true);

  // Enforce non-empty vector invariants assumed by GCodeProcessor::apply_config(PrintConfig).
  auto &cfg = out.config;
  if (cfg.filament_diameter.values.empty())
    cfg.filament_diameter.values.push_back(PreviewStyle::kDefaultFilamentDiameter);
  const size_t filamentCount = cfg.filament_diameter.values.size();
  if (cfg.filament_density.values.empty())
    cfg.filament_density.values.push_back(PreviewStyle::kDefaultFilamentDensity);
  if (cfg.filament_cost.values.empty())
    cfg.filament_cost.values.push_back(29.99);
  if (cfg.filament_type.values.empty())
    cfg.filament_type.values.emplace_back("PLA");
  if (cfg.nozzle_temperature_initial_layer.values.empty())
    cfg.nozzle_temperature_initial_layer.values.push_back(200);
  if (cfg.nozzle_temperature.values.empty())
    cfg.nozzle_temperature.values.push_back(200);
  if (cfg.required_nozzle_HRC.values.empty())
    cfg.required_nozzle_HRC.values.push_back(0);
  if (cfg.temperature_vitrification.values.empty())
    cfg.temperature_vitrification.values.push_back(0);
  if (cfg.nozzle_diameter.values.empty())
    cfg.nozzle_diameter.values.push_back(0.4);
  if (cfg.nozzle_volume.values.size() != cfg.nozzle_diameter.values.size())
  {
    const double fillVol = cfg.nozzle_volume.values.empty()
        ? 0.0 : cfg.nozzle_volume.values.front();
    cfg.nozzle_volume.values.resize(cfg.nozzle_diameter.values.size(), fillVol);
  }
  if (cfg.extruder_offset.values.empty())
    cfg.extruder_offset.values.emplace_back(0.0, 0.0);
  const int maxExtruderIdx = int(cfg.extruder_offset.values.size());
  const int defaultMaster = qBound(1, cfg.master_extruder_id.value, maxExtruderIdx);
  if (cfg.filament_map.values.size() < filamentCount)
    cfg.filament_map.values.resize(filamentCount, defaultMaster);
  for (int &mapped : cfg.filament_map.values)
    mapped = qBound(1, mapped, maxExtruderIdx);

  out.configStart = configStart;
  out.configEnd = configEnd;
  out.isBblPrinter = detectBblTagDialect(gcode.substr(0, configStart), cfg.printer_model.value);
  return true;
}

std::shared_ptr<PreviewRenderPackage> tryBuildFromEmbeddedOrcaConfig(
    const QString &filePath,
    const PreviewPackOptions &packOptions,
    QPointF plateOriginMm,
    const std::shared_ptr<PreviewSourceIndex> &srcIndex,
    const std::shared_ptr<std::atomic_bool> &cancelFlag)
{
  const char *dataPtr = srcIndex->textArena.constData();
  const size_t dataLen = size_t(srcIndex->textArena.size());
  if (dataLen == 0 || std::memchr(dataPtr, '\0', dataLen) != nullptr)
    return nullptr;

  const std::string_view gcode(dataPtr, dataLen);
  EmbeddedOrcaConfig embedded;
  if (!loadEmbeddedOrcaConfig(gcode, embedded))
    return nullptr;
  if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
    return nullptr;

  // Skip the trailing config/summary comments unless executable commands follow CONFIG_BLOCK_END.
  size_t execLen = dataLen;
  if (embedded.configEnd < dataLen)
  {
    bool hasExecutableTail = false;
    size_t tailPos = gcode.find('\n', embedded.configEnd);
    while (tailPos != std::string_view::npos && tailPos + 1 < dataLen)
    {
      ++tailPos;
      const size_t nextNl = gcode.find('\n', tailPos);
      const std::string_view tailLine = trimAscii(gcode.substr(
          tailPos, nextNl == std::string_view::npos ? (dataLen - tailPos) : (nextNl - tailPos)));
      if (!tailLine.empty() && tailLine.front() != ';')
      {
        hasExecutableTail = true;
        break;
      }
      tailPos = nextNl;
    }
    if (!hasExecutableTail && embedded.configStart > 0 && dataPtr[embedded.configStart - 1] == '\n')
      execLen = embedded.configStart;
  }

  // Upstream Plater::load_gcode replays OrcaSlicer G-code through GCodeProcessor
  // with the embedded config so cold reopen shares the single timing/kinematic
  // source of truth with fresh slicing (Klipper SET_VELOCITY_LIMIT, firmware
  // planner, machine_load_filament_time, retractions, prepare_time, role times).
  std::shared_ptr<PreviewRenderPackage> pkg;
  try
  {
    std::unique_lock lock(slic3rEngineMutex(), std::defer_lock);
    // A superseded load must be able to exit during a long slice.
    while (!lock.try_lock_for(std::chrono::milliseconds(50)))
      if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
        return nullptr;
    Slic3r::GCodeProcessor processor;
    {
      if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
        return nullptr;

      Slic3r::CNumericLocalesSetter localesSetter;
      QScopedValueRollback<bool> bblGuard(Slic3r::GCodeProcessor::s_IsBBLPrinter, embedded.isBblPrinter);

      processor.reset();
      processor.set_xy_offset(plateOriginMm.x(), plateOriginMm.y());
      processor.initialize(filePath.toStdString());
      processor.initialize_result_moves(Slic3r::GCodeProcessor::Output::Preview);
      processor.apply_config(embedded.config);
      processor.reserve_moves(std::max<size_t>(1024, execLen / 34));

      constexpr size_t kChunkBytes = 512 * 1024;
      // The planner adds speed vertices between commands. Estimate their
      // density once from the first full chunk, before a large vector has
      // to be moved. Bound speculative growth for files with dense headers.
      const auto processChunk = [&](const char *data, size_t length, size_t offset, size_t end) {
        processor.process_buffer(data, length);
        if (offset != 0 || end >= execLen || execLen < 2 * kChunkBytes)
          return;
        const auto &moves = processor.get_result().moves;
        constexpr size_t maxExtraMoves = 1024 * 1024;
        const double projected = double(moves.size()) * double(execLen) / double(end);
        const size_t limit = moves.capacity() + std::min(moves.capacity() * 2, maxExtraMoves);
        if (projected > double(moves.capacity()))
        {
          try
          {
            // Start macros and first-layer moves can be less dense than
            // later toolpaths. Allow 25% headroom inside the same hard cap.
            processor.reserve_moves(size_t(std::min(projected * 1.25, double(limit))));
          }
          catch (const std::bad_alloc &)
          {
            // Speculative only. Keep the existing capacity and grow on demand.
          }
        }
      };
      size_t pos = 0;
      if (embedded.config.gcode_add_line_number.value)
      {
        std::string strippedChunk;
        strippedChunk.reserve(kChunkBytes);
        while (pos < execLen)
        {
          if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
            return nullptr;
          const size_t start = pos;
          strippedChunk.clear();
          while (pos < execLen && strippedChunk.size() < kChunkBytes)
          {
            const void *nl = std::memchr(dataPtr + pos, '\n', execLen - pos);
            const size_t lineEnd = nl ? (size_t(static_cast<const char *>(nl) - dataPtr) + 1) : execLen;
            size_t s = pos;
            while (s < lineEnd && (dataPtr[s] == ' ' || dataPtr[s] == '\t'))
              ++s;
            if (s < lineEnd && (dataPtr[s] == 'N' || dataPtr[s] == 'n'))
            {
              size_t d = s + 1;
              while (d < lineEnd && isAsciiDigit(dataPtr[d]))
                ++d;
              if (d > s + 1 && d < lineEnd && (dataPtr[d] == ' ' || dataPtr[d] == '\t'))
              {
                while (d < lineEnd && (dataPtr[d] == ' ' || dataPtr[d] == '\t'))
                  ++d;
                s = d;
              }
            }
            strippedChunk.append(dataPtr + s, lineEnd - s);
            pos = lineEnd;
          }
          processChunk(strippedChunk.data(), strippedChunk.size(), start, pos);
        }
      }
      else
      {
        while (pos < execLen)
        {
          if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
            return nullptr;
          size_t end = std::min(execLen, pos + kChunkBytes);
          if (end < execLen)
          {
            const void *nl = std::memchr(dataPtr + end, '\n', execLen - end);
            end = nl ? (size_t(static_cast<const char *>(nl) - dataPtr) + 1) : execLen;
          }
          processChunk(dataPtr + pos, end - pos, pos, end);
          pos = end;
        }
      }

      if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
        return nullptr;

      // GCodeProcessor::update_slice_warnings asserts non-empty used filaments
      // in Debug builds. Fall back to the text parser for extrusion-free files.
      const auto &rawMoves = processor.get_result().moves;
      const bool hasExtrusion = std::any_of(rawMoves.cbegin(), rawMoves.cend(),
          [](const Slic3r::GCodeProcessorResult::MoveVertex &mv) {
            return mv.type == Slic3r::EMoveType::Extrude && mv.delta_extruder > 0.f;
          });
      if (!hasExtrusion)
        return nullptr;

      processor.finalize(false);
    }
    lock.unlock();

    if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
      return nullptr;

    pkg = PreviewGeometryBuilder::buildFromProcessorResult(
        processor.get_result(), filePath, packOptions);
  }
  catch (const std::exception &)
  {
    return nullptr;
  }

  if (!pkg || pkg->segments.empty())
    return nullptr;
  if (!srcIndex->indexDirectMoves(pkg->directMoveLineIndex, cancelFlag))
    return nullptr;

  pkg->sourceIndex = srcIndex;
  pkg->directMoveLineIndex.clear();
  pkg->directMoveLineIndex.squeeze();
  return pkg;
}
} // namespace

std::shared_ptr<PreviewRenderPackage> PreviewGeometryBuilder::buildFromGCodeFile(
    const QString &filePath,
    const PreviewPackOptions &packOptions,
    QPointF plateOriginMm,
    const std::shared_ptr<std::atomic_bool> &cancelFlag)
{
  auto srcIndex = readPreviewText(filePath, cancelFlag);
  if (!srcIndex)
    return {};
  if (auto replayed = tryBuildFromEmbeddedOrcaConfig(
          filePath, packOptions, plateOriginMm, srcIndex, cancelFlag))
    return replayed;
  if (cancelFlag && cancelFlag->load(std::memory_order_relaxed))
    return {};
  const char *dataPtr = srcIndex->textArena.constData();
  const size_t dataLen = size_t(srcIndex->textArena.size());

  auto pkg = std::make_shared<PreviewRenderPackage>();
  PerToolTotal<double> toolMotionSeconds{pkg->toolMotionSeconds};
  PerToolTotal<double> extruderUsedLength{pkg->extruderUsedLength};
  PerToolTotal<std::array<double, 4>> filamentSplitLengthByExtruder{pkg->filamentSplitLengthByExtruder};
  pkg->sourceGcodePath = filePath;
  const size_t firstPrintLayer = dataLen ? firstPrintLayerOffset({dataPtr, dataLen}) : 0;
  SourceCounts counts;
  if (!countSourceRows(dataPtr, dataPtr + dataLen, counts, cancelFlag) || counts.lines > INT_MAX)
    return {};
  srcIndex->reserveRows(counts.rows);
  pkg->segments.reserve(counts.commands);
  pkg->moveAccumulatedTime.reserve(counts.commands);

  float x = 0.f;
  float y = 0.f;
  float z = 0.f;
  // Like GCodeProcessor, retain machine coordinates independently of G92.
  // Use double for accumulated E so small chord deltas survive long jobs.
  double e = 0.;
  double originE = 0.;
  float originX = 0.f, originY = 0.f, originZ = 0.f;
  float units = 1.f;
  int layer = 0;
  int moveIndex = 0;
  int currentRole = 0;
  QString currentUnknownRoleName = QStringLiteral("TRAVEL");
  // Keep one name per custom feature run, without enlarging every segment.
  std::vector<std::pair<size_t, QString>> customRoles;

  // Current feedrate in mm/s (the F word is mm/min; converted once at parse
  // so every consumer stays upstream mm/s, GCodeProcessor m_feedrate).
  float currentFeedrate = 0.f;
  float currentFanSpeed = 0.f;
  float currentTemp = 0.f;
  float currentAccel = 0.f;
  float currentSpeedFactor = 1.f;
  float currentFlowFactor = 1.f;
  float currentJerk = 0.f;
  float currentPA = 0.f;
  int currentExtruder = 0;
  bool relativeExtrusion = false;
  bool absolutePositioning = true;
  const auto axisTarget = [&](float start, float origin, float word, bool supplied) {
    return supplied ? (absolutePositioning ? origin : start) + word * units : start;
  };
  const auto extrusionTarget = [&](float word, bool supplied) {
    // G91 applies to all axes, including E even after M82.
    return supplied ? ((!absolutePositioning || relativeExtrusion) ? e : originE)
                          + double(word) * units : e;
  };
  std::vector<std::pair<size_t, float>> dwells;
  size_t timedMoves = 0;
  float currentWidth = 0.f;
  float currentHeight = 0.f;
  // Layer height derived from the Z delta when the file tags no ;HEIGHT:
  // (z of the new layer minus z of the layer below).
  float derivedLayerHeight = 0.f;
  float printLayerZ = 0.f;
  bool hasPrintLayerZ = false;

  float totalFilamentUsed = 0.f;
  float filamentDiameter = PreviewStyle::kDefaultFilamentDiameter;
  float filamentDensity = PreviewStyle::kDefaultFilamentDensity;
  int extrudeMoveCount = 0;
  int travelMoveCount = 0;
  double feedrateSum = 0.0;
  int feedrateCount = 0;

  bool wiping = false;
  bool flushing = false;
  bool seamDetectorActive = false;
  bool seamHasFirstVertex = false;
  float seamFirstX = 0.f, seamFirstY = 0.f, seamFirstZ = 0.f;

  // Flat fixed-size counters flushed to QHash ONCE at end (zero inner-loop QHash/QString allocs).
  std::array<int, PreviewStyle::kRoleCount> extrudeRoleCounts{};
  std::array<double, PreviewStyle::kRoleCount> extrudeRoleFilamentArr{};
  std::array<int, PreviewKindCount> kindFeatureCounts{};

  // The next extrusion resolves a marker even when Z stays the same.
  // Preserve source order for consecutive changes and layer options.
  qsizetype pendingTick = 0;
  const auto flushPendingTicks = [&]() {
    while (pendingTick < pkg->tickMarks.size())
      pkg->tickMarks[pendingTick++].tick = layer;
  };
  int toolLimit = 0;
  const auto fileToolId = [&](std::string_view word) {
    const int id = parseToolId(word);
    if (id <= 0)
      return id;
    if (!toolLimit)
      toolLimit = externalToolLimit({dataPtr, dataLen});
    return id < toolLimit ? id : -1;
  };
  int nextDefaultColor = 0;

  const float filamentArea = PreviewStyle::filamentCrossAreaMm2(filamentDiameter);
  float cachedDiameterForArea = filamentDiameter;
  float cachedArea = filamentArea;
  const auto currentFilamentArea = [&]() {
    if (filamentDiameter != cachedDiameterForArea)
    {
      cachedDiameterForArea = filamentDiameter;
      cachedArea = PreviewStyle::filamentCrossAreaMm2(filamentDiameter);
    }
    return cachedArea;
  };

  // Files store plate-local moves. Like GCodeProcessor::store_move_vertex,
  // translate only emitted vertices so parsing and timing stay machine-local.
  const float offsetX = float(plateOriginMm.x());
  const float offsetY = float(plateOriginMm.y());
  auto appendMarkerSegment = [&](int markerKind, float mx, float my, float mz, int lineNo) {
    PreviewSegment seg;
    seg.x1 = mx + offsetX;
    seg.y1 = my + offsetY;
    seg.z1 = mz;
    seg.x2 = seg.x1;
    seg.y2 = seg.y1;
    seg.z2 = mz + PreviewStyle::kMarkerTickHeight;
    seg.feedrate = 0.f;
    seg.fan_speed = currentFanSpeed;
    seg.temperature = currentTemp;
    seg.width = currentWidth;
    seg.height = currentHeight;
    seg.acceleration = 0.f;
    seg.extruder_id = currentExtruder;
    seg.layer = layer;
    seg.move = moveIndex;
    seg.isTravel = true;
    seg.role = 0;
    seg.kind = quint8(markerKind);
    seg.gcodeLine = lineNo;
    pkg->segments.push_back(seg);
    if (markerKind >= 0 && markerKind < PreviewKindCount)
    {
      pkg->kindCounts[size_t(markerKind)] += 1;
      kindFeatureCounts[size_t(markerKind)] += 1;
    }
    const float prev = pkg->moveAccumulatedTime.empty() ? 0.f : pkg->moveAccumulatedTime.back();
    pkg->moveAccumulatedTime.push_back(prev);
    ++moveIndex;
  };

  int sourceLineNumber = 0;
  const auto selectTool = [&](int id) {
    if (id < 0 || id == currentExtruder)
      return;
    currentExtruder = id;
    appendMarkerSegment(PreviewKindToolChange, x, y, z, sourceLineNumber);
    pkg->toolChangePositions.push_back({moveIndex - 1, id});
    ++pkg->toolSelections[id];
  };
  size_t cursor = 0;
  while (cursor < dataLen)
  {
    if (cancelFlag && (sourceLineNumber & 1023) == 0 && cancelFlag->load(std::memory_order_relaxed))
      return {};
    const void *nlPtr = std::memchr(dataPtr + cursor, '\n', dataLen - cursor);
    const size_t lineEnd = nlPtr ? size_t(static_cast<const char *>(nlPtr) - dataPtr) : dataLen;
    const std::string_view raw = trimAscii(std::string_view(dataPtr + cursor, lineEnd - cursor));
    cursor = nlPtr ? (lineEnd + 1) : dataLen;
    ++sourceLineNumber;
    if (raw.empty())
      continue;

    srcIndex->appendRow(sourceLineNumber, qMax(0, moveIndex), raw.data() - dataPtr);

    if (raw[0] == ';')
    {
      if (raw.size() > 4 && raw[1] == ' ')
      {
        const std::string_view body = raw.substr(2);
        const size_t eq = body.find(" = ");
        if (eq > 0 && eq != std::string_view::npos)
        {
          const std::string_view k = trimAscii(body.substr(0, eq));
          const std::string_view v = trimAscii(body.substr(eq + 3));
          srcIndex->fullConfig.insert(
              QString::fromUtf8(k.data(), int(k.size())),
              QString::fromUtf8(v.data(), int(v.size())));
        }
      }

      if (raw.size() >= 6 && raw.compare(0, 6, ";TYPE:") == 0)
      {
        const std::string_view t = trimAscii(raw.substr(6));
        currentRole = roleForTypeAscii(t);
        if (currentRole == 0)
          currentUnknownRoleName = QString::fromUtf8(t.data(), int(t.size()));
      }
      else if (ifindAscii(raw, "FEATURE") != std::string_view::npos)
      {
        size_t pos = 1;
        while (pos < raw.size() && isAsciiSpace(raw[pos]))
          ++pos;
        if (pos + 7 <= raw.size() && istartsWithAscii(raw.substr(pos), "FEATURE"))
        {
          pos += 7;
          while (pos < raw.size() && isAsciiSpace(raw[pos]))
            ++pos;
          if (pos < raw.size() && raw[pos] == ':')
          {
            const std::string_view t = trimAscii(raw.substr(pos + 1));
            if (!t.empty())
            {
              currentRole = roleForTypeAscii(t);
              if (currentRole == 0)
                currentUnknownRoleName = QString::fromUtf8(t.data(), int(t.size()));
            }
          }
        }
      }

      if (raw.size() >= 9)
      {
        if (ifindAscii(raw, "WIPE_START") != std::string_view::npos)
          wiping = true;
        else if (ifindAscii(raw, "WIPE_END") != std::string_view::npos)
          wiping = false;
        if (ifindAscii(raw, "FLUSH_START") != std::string_view::npos)
          flushing = true;
        else if (ifindAscii(raw, "FLUSH_END") != std::string_view::npos)
          flushing = false;

        // Match standalone reserved tags, never text embedded in config
        // values, comments or a CUSTOM_GCODE payload.
        const auto comment = trimAscii(raw.substr(1));
        const size_t split = comment.find_first_of(",: \t");
        const auto tag = comment.substr(0, split);
        const auto args = split == std::string_view::npos ? std::string_view{}
                                                         : trimAscii(comment.substr(split + 1));
        if (iequalsAscii(tag, "COLOR_CHANGE"))
        {
          const int tool = !args.empty() && asciiUpper(args.front()) == 'T'
              ? fileToolId(args.substr(0, args.find_first_of(", \t"))) : currentExtruder;
          if (tool >= 0)
          {
            QString color = parseColorTokenAscii(args);
            if (color.isEmpty() && args.find(',') == std::string_view::npos)
            {
              // GCodeProcessor::process_tags cycles only missing colors.
              static constexpr const char *defaults[] = {
                  "#0B2C7A", "#1C8891", "#AAF200", "#F5CE0A", "#D16830", "#942616"};
              color = QString::fromLatin1(defaults[nextDefaultColor]);
              nextDefaultColor = (nextDefaultColor + 1) % int(std::size(defaults));
            }
            pkg->tickMarks.append({-1, TickType::ColorChange, tool, color, {}});
          }
        }
        else if (iequalsAscii(tag, "PAUSE_PRINT") || iequalsAscii(tag, "PAUSE_PRINTING"))
          pkg->tickMarks.append({-1, TickType::PausePrint, currentExtruder, {}, {}});
        else if (iequalsAscii(tag, "CUSTOM_GCODE"))
          pkg->tickMarks.append({-1, TickType::CustomGcode, currentExtruder, {},
                                 QString::fromUtf8(args.data(), int(args.size()))});
        else if (iequalsAscii(tag, "MANUAL_TOOL_CHANGE"))
        {
          const int tool = fileToolId(args.substr(0, args.find_first_of(" \t")));
          if (tool >= 0)
          {
            selectTool(tool);
            pkg->tickMarks.append({-1, TickType::ToolChange, tool, {}, {}});
          }
        }
      }

      float taggedValue = 0.f;
      if (ifindAscii(raw, "TIME_ELAPSED") != std::string_view::npos
          && matchTaggedFloatAscii(raw, "TIME_ELAPSED", taggedValue)
          && taggedValue > 0.f && taggedValue <= kMaxPreviewSeconds)
      {
        // TIME_ELAPSED is cumulative. Preserve each known interval, including
        // unequal layers, and estimate only positions between successive tags.
        // Keep the clock motion-only until the final G4 pass below.
        auto &clock = pkg->moveAccumulatedTime;
        const float start = timedMoves ? clock[timedMoves - 1] : 0.f;
        const float end = taggedValue - pkg->dwellSeconds;
        if (clock.size() > timedMoves && end >= start)
        {
          const double duration = clock.back() - start;
          const double scale = duration > 0. ? (end - start) / duration : 0.;
          for (size_t i = timedMoves; i < clock.size(); ++i)
            clock[i] = start + float((clock[i] - start) * scale);
          clock.back() = end;
          timedMoves = clock.size();
          // A pause immediately before this tag belongs to the interval
          // just closed, even if there are more moves after the comment.
          for (auto it = dwells.rbegin(); it != dwells.rend() && it->first == timedMoves; ++it)
            --it->first;
        }
      }
      if (istartsWithAscii(raw, ";WIDTH") || istartsWithAscii(raw, "; LINE_WIDTH"))
      {
        if ((matchTaggedFloatAscii(raw, "LINE_WIDTH", taggedValue)
             || matchTaggedFloatAscii(raw, "WIDTH", taggedValue))
            && taggedValue > 0.f)
        {
          currentWidth = taggedValue;
        }
      }
      if ((ifindAscii(raw, "LAYER_HEIGHT") != std::string_view::npos
           && matchTaggedFloatAscii(raw, "LAYER_HEIGHT", taggedValue))
          || (ifindAscii(raw, "HEIGHT") != std::string_view::npos
              && matchTaggedFloatAscii(raw, "HEIGHT", taggedValue)))
      {
        if (taggedValue > 0.f)
          currentHeight = taggedValue;
      }
      if (raw.find("filament_") != std::string_view::npos)
      {
        // Comma-separated per-slot lists (upstream ConfigOptionFloats): each
        // value lands on its own extruder slot so multi-filament files keep
        // per-slot diameters/densities/prices.
        auto parseSlotList = [&raw](std::string_view tag,
                                    const auto &applySlot) {
          size_t tagPos = ifindAscii(raw, tag);
          while (tagPos != std::string_view::npos)
          {
            // The tag must start a word (comment keys like "; filament_diameter").
            const size_t afterTag = tagPos + tag.size();
            size_t p = afterTag;
            while (p < raw.size() && isAsciiSpace(raw[p]))
              ++p;
            if (p < raw.size() && (raw[p] == '=' || raw[p] == ':'))
            {
              ++p;
              int idx = 0;
              while (p < raw.size())
              {
                while (p < raw.size() && (isAsciiSpace(raw[p]) || raw[p] == ','))
                  ++p;
                size_t start = p;
                bool sawNumeric = false;
                while (p < raw.size()
                       && (isAsciiDigit(raw[p]) || raw[p] == '.' || raw[p] == '-'))
                {
                  sawNumeric = true;
                  ++p;
                }
                if (!sawNumeric)
                  break;
                double value = 0.0;
                if (fastParseDouble(raw.substr(start, p - start), value))
                  applySlot(idx, value);
                ++idx;
              }
              return;
            }
            const size_t next = ifindAscii(raw.substr(tagPos + 1), tag);
            tagPos = (next == std::string_view::npos) ? std::string_view::npos : (tagPos + 1 + next);
          }
        };

        if (raw.find("filament_diameter") != std::string_view::npos)
        {
          parseSlotList("filament_diameter", [&](int idx, double value) {
            if (value > 0.0)
            {
              if (idx == 0)
                filamentDiameter = float(value);
              if (idx >= pkg->filamentDiameters.size())
                pkg->filamentDiameters.resize(idx + 1);
              pkg->filamentDiameters[idx] = float(value);
            }
          });
        }
        if (raw.find("filament_density") != std::string_view::npos)
        {
          parseSlotList("filament_density", [&](int idx, double value) {
            if (value > 0.0)
            {
              if (idx == 0)
                filamentDensity = float(value);
              if (idx >= pkg->filamentDensities.size())
                pkg->filamentDensities.resize(idx + 1);
              pkg->filamentDensities[idx] = float(value);
            }
          });
        }
        if (raw.find("filament_cost") != std::string_view::npos)
        {
          // Explicit prices land verbatim -- 0.0 stays 0.0 (an explicitly
          // free filament must not fall back to DEFAULT_FILAMENT_COST,
          // upstream config overwrite GCodeProcessor.cpp:3345).
          parseSlotList("filament_cost", [&](int idx, double value) {
            pkg->filamentPrices[idx] = value;
          });
        }
      }
      readPrintTimeComment(trimAscii(raw.substr(1)), *pkg);
      continue;
    }

    std::string_view command = raw;
    const size_t commentPos = command.find(';');
    if (commentPos != std::string_view::npos)
      command = trimAscii(command.substr(0, commentPos));
    if (command.empty())
      continue;

    const char c0 = asciiUpper(command[0]);
    if (c0 == 'M')
    {
      if (istartsWithAscii(command, "M106"))
      {
        currentFanSpeed = normalizeFanSpeed(parseSValueAscii(command));
        continue;
      }
      if (istartsWithAscii(command, "M107"))
      {
        currentFanSpeed = 0.f;
        continue;
      }
      if (istartsWithAscii(command, "M104") || istartsWithAscii(command, "M109"))
      {
        const float temp = parseSValueAscii(command);
        if (temp >= 0.f)
          currentTemp = temp;
        continue;
      }
      if (command.size() >= 3 && (command[1] == '8')
          && (command.size() == 3 || isAsciiSpace(command[3])))
      {
        if (command[2] == '2')
        {
          relativeExtrusion = false;
          continue;
        }
        if (command[2] == '3')
        {
          relativeExtrusion = true;
          continue;
        }
      }
      if (istartsWithAscii(command, "M204"))
      {
        float val = 0.f;
        if (parseAxisAscii(command, 'X', val) && val > 0.f) currentAccel = val;
        else if (parseAxisAscii(command, 'Y', val) && val > 0.f) currentAccel = val;
        else if (parseAxisAscii(command, 'Z', val) && val > 0.f) currentAccel = val;
        else if (parseAxisAscii(command, 'E', val) && val > 0.f) currentAccel = val;
        else if (parseAxisAscii(command, 'P', val) && val > 0.f) currentAccel = val;
        else if (parseAxisAscii(command, 'T', val) && val > 0.f) currentAccel = val;
        else if (parseAxisAscii(command, 'S', val) && val > 0.f) currentAccel = val;
        continue;
      }
      if (istartsWithAscii(command, "M220"))
      {
        float val = 0.f;
        if (parseAxisAscii(command, 'S', val) && val >= 0.f)
          currentSpeedFactor = val / 100.f;
        continue;
      }
      if (istartsWithAscii(command, "M221"))
      {
        float val = 0.f;
        if (parseAxisAscii(command, 'S', val) && val >= 0.f)
          currentFlowFactor = val / 100.f;
        continue;
      }
      if (istartsWithAscii(command, "M205"))
      {
        float val = 0.f;
        if (parseAxisAscii(command, 'X', val) && val > 0.f) currentJerk = val;
        else if (parseAxisAscii(command, 'Y', val) && val > 0.f) currentJerk = val;
        else if (parseAxisAscii(command, 'E', val) && val > 0.f) currentJerk = val;
        continue;
      }
      if (istartsWithAscii(command, "M900"))
      {
        float val = 0.f;
        if (parseAxisAscii(command, 'K', val) && val >= 0.f)
          currentPA = val;
        continue;
      }
      continue;
    }

    if (c0 == 'S')
    {
      if (istartsWithAscii(command, "SET_VELOCITY_LIMIT"))
      {
        float val = 0.f;
        if (parseNamedParamAscii(command, "ACCEL", val) && val > 0.f)
          currentAccel = val;
        if (parseNamedParamAscii(command, "SQUARE_CORNER_VELOCITY", val) && val >= 0.f)
          currentJerk = val;
        continue;
      }
      if (istartsWithAscii(command, "SET_PRESSURE_ADVANCE"))
      {
        float val = 0.f;
        if (parseNamedParamAscii(command, "ADVANCE", val) && val >= 0.f)
          currentPA = val;
        continue;
      }
      continue;
    }

    if (c0 == 'T')
    {
      selectTool(fileToolId(command.substr(0, command.find_first_of(" \t"))));
      continue;
    }

    if (c0 != 'G')
      continue;

    const auto processStraightMove = [&](float nx, float ny, float nz, double ne, bool hasE,
                                         float layerZ) {
      const float extrusionDelta = hasE ? float(ne - e) : 0.f;
      const bool xyMoved = (nx != x) || (ny != y);
      const bool zMoved = (nz != z);
      if (!xyMoved && !zMoved && !hasE)
      {
        x = nx;
        y = ny;
        z = nz;
        return;
      }
      const int kind = classifyMoveKind(extrusionDelta, xyMoved, zMoved, wiping);
      if (kind < 0)
      {
        x = nx;
        y = ny;
        z = nz;
        if (hasE)
          e = ne;
        return;
      }
      const bool extruding = (kind == PreviewKindExtrude);

      if (extruding && lineEnd >= firstPrintLayer)
      {
        if (!hasPrintLayerZ)
        {
          printLayerZ = layerZ;
          hasPrintLayerZ = true;
          pkg->layerZs.append(printLayerZ);
          // First layer: the Z of the first extrusion is a usable layer
          // height stand-in when the file tags no ;HEIGHT:.
          derivedLayerHeight = layerZ > 0.f ? layerZ : 0.f;
        }
        else if (!PreviewStyle::isSameZ(layerZ, printLayerZ))
        {
          ++layer;
          // Derive the layer height from the Z step (z - previous layer top)
          // when the file carries no ;HEIGHT: comment.
          derivedLayerHeight = qMax(0.f, layerZ - printLayerZ);
          printLayerZ = layerZ;
          pkg->layerZs.append(printLayerZ);
        }
        flushPendingTicks();
      }

      {
        const bool wallLoopRole = (currentRole == 2 || currentRole == 3);
        if (seamDetectorActive)
        {
          if (kind == PreviewKindExtrude && currentRole == 2)
          {
            if (!seamHasFirstVertex)
            {
              seamFirstX = x;
              seamFirstY = y;
              seamFirstZ = z;
              seamHasFirstVertex = true;
            }
          }
          else if ((kind != PreviewKindExtrude || !wallLoopRole) && seamHasFirstVertex)
          {
            const float sdx = x - seamFirstX;
            const float sdy = y - seamFirstY;
            const float sdz = z - seamFirstZ;
            if (sdx * sdx + sdy * sdy + sdz * sdz < 0.0625f)
            {
              appendMarkerSegment(PreviewKindSeam,
                                  0.5f * (x + seamFirstX),
                                  0.5f * (y + seamFirstY),
                                  0.5f * (z + seamFirstZ),
                                  sourceLineNumber);
            }
            seamDetectorActive = false;
            seamHasFirstVertex = false;
          }
        }
        else if (kind == PreviewKindExtrude && currentRole == 2)
        {
          seamDetectorActive = true;
          seamFirstX = x;
          seamFirstY = y;
          seamFirstZ = z;
          seamHasFirstVertex = true;
        }
      }

      const float dx = nx - x;
      const float dy = ny - y;
      const float dz = nz - z;
      const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
      float volumetricRate = 0.f;
      if (extruding && dist > 0.f && currentFeedrate > 0.f && extrusionDelta > 0.f)
      {
        // Volumetric flow in mm³/s: cross-section (mm²) × speed (mm/s), the
        // upstream PathVertex::volumetric_rate formula.
        const float mm3PerMm = extrusionDelta * currentFilamentArea() / dist;
        volumetricRate = currentFeedrate * mm3PerMm;
      }

      const int role = extruding ? currentRole : 0;
      if (extruding)
      {
        totalFilamentUsed += extrusionDelta;
        ++extrudeMoveCount;
        if (currentFeedrate > 0.f)
        {
          feedrateSum += currentFeedrate;
          ++feedrateCount;
        }
        extruderUsedLength[currentExtruder] += extrusionDelta;
        extrudeRoleCounts[size_t(role)] += 1;
        extrudeRoleFilamentArr[size_t(role)] += extrusionDelta;
        if (role == 0 && (customRoles.empty() || customRoles.back().second != currentUnknownRoleName))
          customRoles.emplace_back(pkg->segments.size(), currentUnknownRoleName);
        const int bucket = PreviewStyle::filamentSplitBucketForRole(role);
        pkg->filamentSplitLength[bucket] += extrusionDelta;
        filamentSplitLengthByExtruder[currentExtruder][bucket] += extrusionDelta;
      }
      else
      {
        if (kind == PreviewKindUnretract && flushing)
        {
          totalFilamentUsed += extrusionDelta;
          extruderUsedLength[currentExtruder] += extrusionDelta;
          pkg->filamentSplitLength[2] += extrusionDelta;
          filamentSplitLengthByExtruder[currentExtruder][2] += extrusionDelta;
        }
        if (kind >= 0 && kind < PreviewKindCount)
          kindFeatureCounts[size_t(kind)] += 1;
      }

      if (kind == PreviewKindTravel)
        ++travelMoveCount;

      auto &seg = pkg->segments.emplace_back();
      seg.x1 = x + offsetX;
      seg.y1 = y + offsetY;
      seg.z1 = z;
      seg.x2 = nx + offsetX;
      seg.y2 = ny + offsetY;
      seg.z2 = nz;
      seg.feedrate = currentFeedrate;
      seg.fan_speed = currentFanSpeed;
      seg.temperature = currentTemp;
      seg.width = currentWidth;
      // Layer height: the tagged ;HEIGHT: value wins; without one the Z step
      // between layer tops is used (never the absolute Z, which would poison
      // the Height gradient with print heights).
      seg.height = currentHeight > 0.f
          ? currentHeight
          : (derivedLayerHeight > 0.f ? derivedLayerHeight : nz);
      seg.acceleration = currentAccel;
      seg.volumetric_rate = volumetricRate;
      seg.jerk = currentJerk;
      seg.pressure_advance = currentPA;
      seg.actual_speed = currentFeedrate * currentSpeedFactor;
      // Actual volumetric flow in mm³/s: commanded flow × the M221 factor
      // (upstream PathVertex::actual_volumetric_rate), not the bare factor.
      seg.actual_flow = volumetricRate * currentFlowFactor;
      seg.extruder_id = currentExtruder;
      seg.layer = layer;
      seg.move = moveIndex;
      seg.isTravel = (kind == PreviewKindTravel || kind == PreviewKindWipe);
      seg.role = quint8(role);
      seg.kind = quint8(kind);
      seg.gcodeLine = sourceLineNumber;
      if (seg.actual_speed < pkg->actualSpeedMin)
        pkg->actualSpeedMin = seg.actual_speed;
      if (seg.actual_speed > pkg->actualSpeedMax)
        pkg->actualSpeedMax = seg.actual_speed;

      {
        const float dt = currentFeedrate > 0.f ? dist / currentFeedrate : 0.f;
        if (dt>0.f && currentExtruder>=0 && currentExtruder<255)
          toolMotionSeconds[currentExtruder] += dt;
        const float prev = pkg->moveAccumulatedTime.empty() ? 0.f : pkg->moveAccumulatedTime.back();
        pkg->moveAccumulatedTime.push_back(prev + dt);
      }

      if (kind >= 0 && kind < PreviewKindCount)
        pkg->kindCounts[size_t(kind)] += 1;

      x = nx;
      y = ny;
      z = nz;
      if (hasE)
        e = ne;
      ++moveIndex;
    };

    // Parse G verb integer code directly (G0/G00/G1/G01/G2/G02/G3/G03/G4/G10/G11/G28/G90/G91/G92).
    size_t verbEnd = 1;
    while (verbEnd < command.size() && isAsciiDigit(command[verbEnd]))
      ++verbEnd;
    if (verbEnd == 1 || (verbEnd < command.size() && !isAsciiSpace(command[verbEnd])))
      continue;
    int gcode = command[1] - '0';
    if (verbEnd > 2 && !fastParseInt(command.substr(1, verbEnd - 1), gcode))
      continue;

    if (gcode == 1 || gcode == 0)
    {
      // Single-pass token scanner for G0/G1 (85-90% of all lines).
      float nx = x;
      float ny = y;
      float nz = z;
      float parsedE = 0.f;
      bool seenX = false, seenY = false, seenZ = false, seenE = false, seenF = false;
      const char *p = command.data() + verbEnd;
      const char *const pEnd = command.data() + command.size();
      while (p < pEnd)
      {
        while (p < pEnd && isAsciiSpace(*p))
          ++p;
        if (p >= pEnd)
          break;
        const char word = asciiUpper(*p);
        ++p;
        if (p < pEnd)
        {
          if ((word == 'X' || word == 'Y' || word == 'Z' || word == 'E')
              && !((*p == '+' || *p == '-' || *p == '.' || isAsciiDigit(*p))))
          {
            while (p < pEnd && !isAsciiSpace(*p))
              ++p;
            continue;
          }
          if (word == 'F')
          {
            const char *tokStart = p;
            if (*tokStart == '-')
              ++p;
            bool sawDigit = false;
            while (p < pEnd && isAsciiDigit(*p))
            {
              sawDigit = true;
              ++p;
            }
            if (p < pEnd && *p == '.')
            {
              const char *afterDot = p + 1;
              while (afterDot < pEnd && isAsciiDigit(*afterDot))
                ++afterDot;
              if (afterDot > p + 1)
                p = afterDot;
            }
            if (sawDigit && p < pEnd && (*p == 'e' || *p == 'E'))
            {
              const char *expStart = p + 1;
              if (expStart < pEnd && (*expStart == '+' || *expStart == '-'))
                ++expStart;
              const char *expEnd = expStart;
              while (expEnd < pEnd && isAsciiDigit(*expEnd))
                ++expEnd;
              if (expEnd > expStart)
                p = expEnd;
            }
            float val = 0.f;
            if (!seenF && sawDigit && (p >= pEnd || !isAsciiAlnum(*p))
                && fastParseFloat(std::string_view(tokStart, size_t(p - tokStart)), val))
            {
              if (val > 0.f)
                currentFeedrate = val / 60.f; // F word is mm/min -> mm/s
              seenF = true;
            }
            while (p < pEnd && !isAsciiSpace(*p))
              ++p;
            continue;
          }
          if (word == 'X' || word == 'Y' || word == 'Z' || word == 'E')
          {
            const char *numStart = p;
            if (*p == '+' || *p == '-')
              ++p;
            bool sawDigit = false;
            bool sawDot = false;
            while (p < pEnd)
            {
              if (isAsciiDigit(*p))
                sawDigit = true;
              else if (*p == '.' && !sawDot)
                sawDot = true;
              else
                break;
              ++p;
            }
            if (sawDigit && p < pEnd && (*p == 'e' || *p == 'E'))
            {
              const char *expStart = p + 1;
              if (expStart < pEnd && (*expStart == '+' || *expStart == '-'))
                ++expStart;
              const char *expEnd = expStart;
              while (expEnd < pEnd && isAsciiDigit(*expEnd))
                ++expEnd;
              if (expEnd > expStart)
                p = expEnd;
            }
            float val = 0.f;
            if (sawDigit && fastParseFloat(std::string_view(numStart, size_t(p - numStart)), val))
            {
              if (word == 'X' && !seenX)      { nx = val; seenX = true; }
              else if (word == 'Y' && !seenY) { ny = val; seenY = true; }
              else if (word == 'Z' && !seenZ) { nz = val; seenZ = true; }
              else if (word == 'E' && !seenE) { parsedE = val; seenE = true; }
            }
            while (p < pEnd && !isAsciiSpace(*p))
              ++p;
            continue;
          }
        }
        while (p < pEnd && !isAsciiSpace(*p))
          ++p;
      }

      nx = axisTarget(x, originX, nx, seenX);
      ny = axisTarget(y, originY, ny, seenY);
      nz = axisTarget(z, originZ, nz, seenZ);
      processStraightMove(nx, ny, nz, extrusionTarget(parsedE, seenE), seenE, nz);
      continue;
    }

    // Upstream scales position words, including E and I/J, but always
    // converts F with MMMIN_TO_MMSEC independently of the length units.
    if (gcode == 20) { units = 25.4f; continue; }
    if (gcode == 21) { units = 1.f; continue; }
    if (gcode == 90) { absolutePositioning = true; continue; }
    if (gcode == 91) { absolutePositioning = false; continue; }
    if (gcode == 92)
    {
      float word = 0.f;
      if (parseAxisAscii(command, 'X', word)) originX = x - word * units;
      if (parseAxisAscii(command, 'Y', word)) originY = y - word * units;
      if (parseAxisAscii(command, 'Z', word)) originZ = z - word * units;
      if (parseAxisAscii(command, 'E', word)) originE = e - double(word) * units;
      if (trimAscii(command.substr(verbEnd)).empty())
      {
        originX = x;
        originY = y;
        originZ = z;
        originE = e;
      }
      continue;
    }
    if (gcode == 10)
    {
      appendMarkerSegment(PreviewKindRetract, x, y, z, sourceLineNumber);
      continue;
    }
    if (gcode == 11)
    {
      appendMarkerSegment(PreviewKindUnretract, x, y, z, sourceLineNumber);
      continue;
    }
    if (gcode == 4)
    {
      float seconds = 0.f;
      parseAxisAscii(command, 'S', seconds);
      if (seconds <= 0.f)
      {
        float ms = 0.f;
        if (parseAxisAscii(command, 'P', ms) && ms > 0.f)
          seconds = ms / 1000.f;
      }
      if (seconds > 0.f && seconds <= kMaxPreviewSeconds - pkg->dwellSeconds)
      {
        // Delay the following move, or the end of the file for a final G4.
        dwells.emplace_back(pkg->segments.size(), seconds);
        pkg->dwellSeconds += seconds;
      }
      continue;
    }
    if (gcode == 28)
    {
      bool homeX = false, homeY = false, homeZ = false;
      const std::string_view rest = trimAscii(command.substr(verbEnd));
      size_t tp = 0;
      while (tp < rest.size())
      {
        while (tp < rest.size() && isAsciiSpace(rest[tp]))
          ++tp;
        if (tp < rest.size())
        {
          const char tc = asciiUpper(rest[tp]);
          if (tc == 'X') homeX = true;
          else if (tc == 'Y') homeY = true;
          else if (tc == 'Z') homeZ = true;
          while (tp < rest.size() && !isAsciiSpace(rest[tp]))
            ++tp;
        }
      }
      if (!homeX && !homeY && !homeZ)
        homeX = homeY = homeZ = true;
      const float nx = axisTarget(x, originX, 0.f, homeX);
      const float ny = axisTarget(y, originY, 0.f, homeY);
      const float nz = axisTarget(z, originZ, 0.f, homeZ);
      processStraightMove(nx, ny, nz, e, false, nz);
      continue;
    }

    if (gcode == 2 || gcode == 3)
    {
      const bool clockwise = (gcode == 2);
      const auto target = [&](char axis, float start, float origin) {
        float word = 0.f;
        const bool supplied = parseAxisAscii(command, axis, word);
        return axisTarget(start, origin, word, supplied);
      };
      const float targetX = target('X', x, originX);
      const float targetY = target('Y', y, originY);
      const float targetZ = target('Z', z, originZ);
      float parsedE = 0.f;
      const bool hasE = parseAxisAscii(command, 'E', parsedE);
      const double targetE = extrusionTarget(parsedE, hasE);
      const float startZ = z;
      const double startE = e;

      float radius = 0.f, iOffset = 0.f, jOffset = 0.f;
      float centerX, centerY;
      if (parseAxisAscii(command, 'R', radius))
      {
        radius *= units;
        const float dx = targetX - x;
        const float dy = targetY - y;
        const float length = std::hypot(dx, dy);
        if (length < 1e-6f || radius == 0.f)
          continue;
        // ArcWelder::arc_center selects the long sweep for a negative R.
        const float h = std::sqrt(std::max(0.f, radius * radius - length * length * 0.25f));
        const float scale = ((radius > 0.f) == clockwise ? h : -h) / length;
        centerX = (x + targetX) * 0.5f + scale * dy;
        centerY = (y + targetY) * 0.5f - scale * dx;
      }
      else
      {
        parseAxisAscii(command, 'I', iOffset);
        parseAxisAscii(command, 'J', jOffset);
        centerX = x + iOffset * units;
        centerY = y + jOffset * units;
      }
      const float arcRadius = std::hypot(x - centerX, y - centerY);
      if (!(arcRadius > 0.f) || !std::isfinite(arcRadius))
        continue;
      const float startAngle = std::atan2(y - centerY, x - centerX);
      float sweep = std::atan2(targetY - centerY, targetX - centerX) - startAngle;
      if (targetX == x && targetY == y)
        sweep = clockwise ? -2.f * kPi : 2.f * kPi;
      else if (clockwise && sweep > 0.f)
        sweep -= 2.f * kPi;
      else if (!clockwise && sweep < 0.f)
        sweep += 2.f * kPi;

      const float arcLength = std::abs(sweep) * arcRadius;
      if (!std::isfinite(arcLength) || std::hypot(arcLength, targetZ - startZ) < 0.001f)
        continue;
      const float lineF = parseFValueAscii(command);
      if (lineF > 0.f)
        currentFeedrate = lineF / 60.f;
      const int chordCount = qMax(8, int(std::min(127.f, arcLength / 0.5f)) + 1);
      // Interpolate from the command start, independent of the last emitted
      // chord. One helical command must not synthesize a layer per chord.
      for (int chord = 1; chord < chordCount; ++chord)
      {
        const double fraction = double(chord) / chordCount;
        const float angle = startAngle + sweep * float(fraction);
        processStraightMove(centerX + arcRadius * std::cos(angle),
                            centerY + arcRadius * std::sin(angle),
                            startZ + (targetZ - startZ) * float(fraction),
                            startE + (targetE - startE) * fraction, hasE, targetZ);
      }
      // Avoid carrying trigonometric or accumulated rounding into the next move.
      processStraightMove(targetX, targetY, targetZ, targetE, hasE, targetZ);
      continue;
    }
  }

  if (cancelFlag && cancelFlag->load())
    return {};

  // Flush flat per-role and per-kind accumulators once.
  for (int r = 0; r < PreviewStyle::kRoleCount; ++r)
  {
    if (extrudeRoleCounts[size_t(r)] > 0)
      pkg->featureCount.insert(PreviewStyle::roleLabel(r), extrudeRoleCounts[size_t(r)]);
    if (extrudeRoleFilamentArr[size_t(r)] > 0.0)
      pkg->roleFilamentLength.insert(r, extrudeRoleFilamentArr[size_t(r)]);
  }
  for (int k = 0; k < PreviewKindCount; ++k)
  {
    if (kindFeatureCounts[size_t(k)] > 0)
      pkg->featureCount[PreviewStyle::kindFeatureLabel(k)] += kindFeatureCounts[size_t(k)];
  }

  pkg->moveCount = moveIndex;
  pkg->layerCount = qMax(1, hasPrintLayerZ ? layer + 1 : 1);

  if (!pkg->segments.empty() && timedMoves == 0)
  {
    const int n = int(pkg->segments.size());
    struct MotionLimits
    {
      float distance;
      float cruise;
      float acceleration;
    };
    ScratchVector<MotionLimits> limits;
    limits.reserve(size_t(n));
    for (int i = 0; i < n; ++i)
    {
      if (cancelFlag && (i & 4095) == 0 && cancelFlag->load(std::memory_order_relaxed))
        return {};
      const auto &sg = pkg->segments[size_t(i)];
      const float dx = sg.x2 - sg.x1, dy = sg.y2 - sg.y1, dz = sg.z2 - sg.z1;
      limits.push_back({std::sqrt(dx * dx + dy * dy + dz * dz),
                        sg.feedrate > 0.f ? sg.feedrate : 0.f,
                        sg.acceleration > 0.f ? sg.acceleration : 1250.f});
    }
    // Each emitted segment already has one clock entry. The forward pass
    // consumes its exit speed before replacing it with cumulative time.
    auto &clock = pkg->moveAccumulatedTime;
    float running = 0.f;
    for (int i = n - 1; i >= 0; --i)
    {
      if (cancelFlag && (i & 4095) == 0 && cancelFlag->load(std::memory_order_relaxed))
        return {};
      const auto [dist, cruise, acc] = limits[size_t(i)];
      running = std::min(cruise, std::sqrt(running * running + 2.f * acc * std::max(dist, 0.f)));
      clock[size_t(i)] = running;
    }
    float ventry = 0.f;
    float accElapsed = 0.f;
    for (int i = 0; i < n; ++i)
    {
      if (cancelFlag && (i & 4095) == 0 && cancelFlag->load(std::memory_order_relaxed))
        return {};
      const auto [dist, cruise, acc] = limits[size_t(i)];
      const float vstart = std::min(ventry, cruise);
      float vend = std::min(clock[size_t(i)], std::sqrt(vstart * vstart + 2.f * acc * dist));
      float dt = 0.f;
      if (dist < 1e-6f)
      {
        ventry = 0.f;
      }
      else
      {
        if (vstart * vstart + 2.f * acc * dist < vend * vend)
          vend = std::sqrt(vstart * vstart + 2.f * acc * dist);
        if (vend > 1e-3f && vstart * vstart + 2.f * acc * dist >= vend * vend
            && vstart < cruise + 1e-3f)
          dt = (vend - vstart) / acc
              + std::max(0.f, dist - (vend * vend - vstart * vstart) / (2.f * acc)) / vend;
        else
          dt = (vend + vstart) > 1e-3f ? 2.f * dist / (vend + vstart) : 0.f;
        ventry = vend;
      }
      accElapsed += dt;
      clock[size_t(i)] = accElapsed;
    }
  }
  if (cancelFlag && cancelFlag->load())
    return {};
  finalizeExternalTime(*pkg, dwells, timedMoves, customRoles);
  if (cancelFlag && cancelFlag->load())
    return {};

  pkg->extrudeMoveCount = extrudeMoveCount;
  pkg->travelMoveCount = travelMoveCount;
  // Trailing markers (after the last layer advance) attach to the last
  // printed layer.
  flushPendingTicks();

  if (feedrateCount > 0)
    pkg->avgSpeed = QStringLiteral("%1 mm/s").arg(feedrateSum / feedrateCount, 0, 'f', 1);
  else
    pkg->avgSpeed = QStringLiteral("--");

  finalizeFilamentTotals(*pkg, totalFilamentUsed, filamentDiameter, filamentDensity);

  pkg->sourceIndex = srcIndex;

  PreviewPackOptions prepack = packOptions;
  prepack.fullColor = true;
  prepack.currentMove = pkg->moveCount;
  prepack.currentTopLayer = qMax(0, pkg->layerCount - 1);
  pkg->prepackedOptions = prepack;
  if (cancelFlag && cancelFlag->load())
    return {};
  finalizePackage(*pkg);
  return cancelFlag && cancelFlag->load() ? nullptr : pkg;
}

std::shared_ptr<const PreviewSourceIndex> PreviewGeometryBuilder::buildSourceIndex(
    const QString &gcodePath,
    const QVector<quint32> &directMoveLineIndex,
    const std::shared_ptr<std::atomic_bool> &cancelFlag)
{
  auto out = readPreviewText(gcodePath, cancelFlag);
  if (!out || !out->indexDirectMoves(directMoveLineIndex, cancelFlag))
    return {};
  return out;
}

// ── PlatePreviewCache ───────────────────────────────────────────────────────

PlatePreviewCache::PlatePreviewCache(size_t maxMemoryBytes, int maxEntries)
    : maxMemoryBytes_(maxMemoryBytes), maxEntries_(qMax(1, maxEntries))
{
}

QString PlatePreviewCache::normalizePathKey(const QString &path)
{
  if (path.isEmpty())
    return {};
  const QFileInfo info(path);
  const QString cleaned = QDir::cleanPath(info.absoluteFilePath());
#ifdef Q_OS_WIN
  return cleaned.toCaseFolded();
#else
  return cleaned;
#endif
}

std::list<PlatePreviewCache::Entry>::iterator PlatePreviewCache::findEntryLocked(
    const QString &key, int plateResultKey)
{
  if (plateResultKey < 0)
    return byPath_.value(key, lru_.end());
  const auto it = byPlateKey_.value(plateResultKey, lru_.end());
  return it != lru_.end() && it->key == key ? it : lru_.end();
}

bool PlatePreviewCache::insert(const QString &pathKey,
                               int plateResultKey,
                               std::shared_ptr<const PreviewRenderPackage> package)
{
  const QString key = normalizePathKey(pathKey);
  if (key.isEmpty() || !package)
    return false;

  std::lock_guard<std::mutex> lock(mutex_);

  if (plateResultKey >= 0) {
    const auto old = byPlateKey_.value(plateResultKey, lru_.end());
    if (old != lru_.end())
      removeEntryLocked(old);
  } else {
    // Standalone entries have no plate identity. Replace only the earlier
    // standalone copy while keeping project-owned copies of the same file.
    for (auto it = byPath_.constFind(key); it != byPath_.constEnd() && it.key() == key; ++it) {
      if (it.value()->plateResultKey < 0) {
        removeEntryLocked(it.value());
        break;
      }
    }
  }

  Entry entry;
  entry.key = key;
  entry.plateResultKey = plateResultKey;
  entry.sourceIndex = package->sourceIndex;
  entry.memoryBytes = package->estimatedMemoryBytes();
  if (entry.memoryBytes > maxMemoryBytes_)
    return false;
  entry.fileVersion = ExportDestination::fileVersion(pathKey);
  entry.package = std::move(package);

  lru_.push_front(std::move(entry));
  auto it = lru_.begin();
  byPath_.insert(key, it);
  if (plateResultKey >= 0)
    byPlateKey_.insert(plateResultKey, it);
  totalMemoryBytes_ += it->memoryBytes;

  evictIfNeededLocked();
  return true;
}

PlatePreviewCache::LookupResult PlatePreviewCache::find(const QString &pathKey, int plateResultKey)
{
  const QString key = normalizePathKey(pathKey);
  if (key.isEmpty())
    return {};

  std::lock_guard<std::mutex> lock(mutex_);
  const auto it = findEntryLocked(key, plateResultKey);
  if (it == lru_.end())
  {
    ++missCount_;
    return {};
  }

  if (it->fileVersion.size >= 0 && !(ExportDestination::fileVersion(pathKey) == it->fileVersion))
  {
    removeEntryLocked(it);
    ++missCount_;
    return {};
  }

  ++hitCount_;
  lru_.splice(lru_.begin(), lru_, it);
  LookupResult res;
  res.package = it->package;
  res.sourceIndex = it->sourceIndex ? it->sourceIndex : it->package->sourceIndex;
  return res;
}

bool PlatePreviewCache::contains(const QString &pathKey) const
{
  const QString key = normalizePathKey(pathKey);
  if (key.isEmpty())
    return false;
  std::lock_guard<std::mutex> lock(mutex_);
  auto it = byPath_.constFind(key);
  if (it == byPath_.constEnd())
    return false;
  const Entry &existing = *it.value();
  if (!existing.package)
    return false;
  return existing.fileVersion.size < 0 || ExportDestination::fileVersion(pathKey) == existing.fileVersion;
}

void PlatePreviewCache::attachSourceIndex(
    const std::shared_ptr<const PreviewRenderPackage> &package,
    std::shared_ptr<const PreviewSourceIndex> sourceIndex)
{
  if (!package || !sourceIndex)
    return;

  const QString key = normalizePathKey(package->sourceGcodePath);
  std::lock_guard<std::mutex> lock(mutex_);
  const auto it = findEntryLocked(key, package->plateResultKey);
  // The async scan can finish after re-slicing to the same output path.
  if (it == lru_.end() || it->package != package)
    return;

  Entry &entry = *it;
  if (entry.fileVersion.size >= 0 && !(ExportDestination::fileVersion(key) == entry.fileVersion))
  {
    removeEntryLocked(it);
    return;
  }
  // An embedded index is part of the immutable package and cannot be
  // replaced or removed from the budget independently.
  if (package->sourceIndex)
    return;
  const size_t oldSrcBytes = entry.sourceIndex ? entry.sourceIndex->estimatedMemoryBytes() : 0;
  const size_t newSrcBytes = sourceIndex->estimatedMemoryBytes();
  // An oversized optional index stays with the active view only. Keep
  // the reusable geometry and avoid evicting every other plate for it.
  if (newSrcBytes > maxMemoryBytes_ - (entry.memoryBytes - oldSrcBytes))
    return;
  entry.sourceIndex = std::move(sourceIndex);
  totalMemoryBytes_ = totalMemoryBytes_ >= oldSrcBytes ? (totalMemoryBytes_ - oldSrcBytes) : 0;
  entry.memoryBytes = entry.memoryBytes >= oldSrcBytes ? (entry.memoryBytes - oldSrcBytes) : 0;
  entry.memoryBytes += newSrcBytes;
  totalMemoryBytes_ += newSrcBytes;

  evictIfNeededLocked();
}

void PlatePreviewCache::removeByPath(const QString &pathKey)
{
  const QString key = normalizePathKey(pathKey);
  if (key.isEmpty())
    return;
  std::lock_guard<std::mutex> lock(mutex_);
  while (byPath_.contains(key))
    removeEntryLocked(byPath_.value(key));
}

void PlatePreviewCache::removeByPlateKey(int plateResultKey)
{
  if (plateResultKey < 0)
    return;
  std::lock_guard<std::mutex> lock(mutex_);
  const auto it = byPlateKey_.value(plateResultKey, lru_.end());
  if (it != lru_.end())
    removeEntryLocked(it);
}

void PlatePreviewCache::clear()
{
  std::lock_guard<std::mutex> lock(mutex_);
  lru_.clear();
  byPath_.clear();
  byPlateKey_.clear();
  totalMemoryBytes_ = 0;
}

void PlatePreviewCache::setMaxMemoryBytes(size_t bytes)
{
  std::lock_guard<std::mutex> lock(mutex_);
  maxMemoryBytes_ = bytes;
  evictIfNeededLocked();
}

void PlatePreviewCache::setMaxEntries(int count)
{
  std::lock_guard<std::mutex> lock(mutex_);
  maxEntries_ = qMax(1, count);
  evictIfNeededLocked();
}

int PlatePreviewCache::entryCount() const
{
  std::lock_guard<std::mutex> lock(mutex_);
  return int(lru_.size());
}

size_t PlatePreviewCache::totalMemoryBytes() const
{
  std::lock_guard<std::mutex> lock(mutex_);
  return totalMemoryBytes_;
}

qint64 PlatePreviewCache::hitCount() const
{
  std::lock_guard<std::mutex> lock(mutex_);
  return hitCount_;
}

qint64 PlatePreviewCache::missCount() const
{
  std::lock_guard<std::mutex> lock(mutex_);
  return missCount_;
}

void PlatePreviewCache::evictIfNeededLocked()
{
  while (!lru_.empty() && (int(lru_.size()) > maxEntries_ || totalMemoryBytes_ > maxMemoryBytes_))
  {
    auto victim = std::prev(lru_.end());
    removeEntryLocked(victim);
  }
}

void PlatePreviewCache::removeEntryLocked(std::list<Entry>::iterator it)
{
  totalMemoryBytes_ = totalMemoryBytes_ >= it->memoryBytes ? (totalMemoryBytes_ - it->memoryBytes) : 0;
  if (it->plateResultKey >= 0)
    byPlateKey_.remove(it->plateResultKey);
  byPath_.remove(it->key, it);
  lru_.erase(it);
}

} // namespace OWzx
