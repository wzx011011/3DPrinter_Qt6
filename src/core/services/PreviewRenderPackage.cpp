// Include libslic3r headers BEFORE Qt to avoid Qt's `emit` macro colliding
// with parameter names inside libslic3r headers.
#include <libslic3r/CustomGCode.hpp>
#include <libslic3r/ExtrusionEntity.hpp>
#include <libslic3r/GCode/GCodeProcessor.hpp>

#include "PreviewRenderPackage.h"

#include <QColor>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <cfloat>
#include <charconv>
#include <climits>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>

namespace OWzx
{
namespace
{
constexpr float kPi = 3.14159265358979323846f;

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

// GCodeProcessor::store_move_vertex assigns the startup sequence and the
// first marked layer to layer 0. A prime line can be at a different Z from
// that layer. Locate the standalone tag in the mapped bytes before inferring
// layer heights, so no startup moves need to be discarded or renumbered.
size_t firstPrintLayerOffset(std::string_view gcode)
{
  constexpr std::string_view tag = ";LAYER_CHANGE";
  size_t pos = gcode.find(tag);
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
  return 0; // No markers: infer layers from the very first extrusion.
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

constexpr float kLegacyExtruderColors[][3] = {
    {0.95f, 0.55f, 0.22f},
    {0.22f, 0.55f, 0.87f},
    {0.30f, 0.69f, 0.46f},
    {0.61f, 0.35f, 0.71f},
    {0.91f, 0.30f, 0.24f},
    {0.10f, 0.74f, 0.61f},
    {0.95f, 0.77f, 0.06f},
    {0.91f, 0.12f, 0.55f},
};
constexpr int kLegacyExtruderColorCount = 8;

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

// Upstream BuildVolume::all_paths_inside (BuildVolume.cpp:532) for the Qt
// package: a valid extrusion move (Extrude, role != erCustom, non-zero
// width/height -- the same move_valid predicate) must lie inside the build
// volume. Axis-aligned rectangular beds short-circuit on the extrusion
// bounding box (upstream Rectangle branch, ignore_bottom = true); any other
// bed shape tests each valid move's endpoint against the bed polygon
// (upstream Circle/Convex/Custom branches). maxPrintHeightMm == 0 keeps the
// z bound unbounded, matching upstream m_max_print_height == 0. No valid
// moves -> contained (upstream !m_paths_bounding_box.defined short-circuit,
// GCodeViewer.cpp:1688).
bool toolpathsContainedInBed(const Slic3r::GCodeProcessorResult &result,
                             const PreviewBedContext &bed)
{
  if (bed.polygonMm.isEmpty())
    return true;
  constexpr double kBedEpsilon = 3e-4; // upstream BedEpsilon = 3 * EPSILON (mm)

  const auto moveValid = [](const Slic3r::GCodeProcessorResult::MoveVertex &m) {
    return m.type == Slic3r::EMoveType::Extrude
        && m.extrusion_role != Slic3r::erCustom
        && m.width != 0.f && m.height != 0.f;
  };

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
  bool isRectangle = true;
  for (const QPointF &p : bed.polygonMm)
  {
    const bool onX = std::abs(double(p.x()) - polyMinX) <= kBedEpsilon
                  || std::abs(double(p.x()) - polyMaxX) <= kBedEpsilon;
    const bool onY = std::abs(double(p.y()) - polyMinY) <= kBedEpsilon
                  || std::abs(double(p.y()) - polyMaxY) <= kBedEpsilon;
    if (!(onX && onY))
    {
      isRectangle = false;
      break;
    }
  }

  if (isRectangle)
  {
    // Rectangle branch: bbox corners vs the inflated build volume. The
    // bottom (min z) is never a rejection reason (ignore_bottom = true).
    float bMinX = FLT_MAX, bMinY = FLT_MAX, bMaxX = -FLT_MAX, bMaxY = -FLT_MAX;
    float bMaxZ = -FLT_MAX;
    bool hasValid = false;
    for (const Slic3r::GCodeProcessorResult::MoveVertex &mv : result.moves)
    {
      if (!moveValid(mv))
        continue;
      hasValid = true;
      bMinX = std::min(bMinX, mv.position.x());
      bMinY = std::min(bMinY, mv.position.y());
      bMaxX = std::max(bMaxX, mv.position.x());
      bMaxY = std::max(bMaxY, mv.position.y());
      bMaxZ = std::max(bMaxZ, mv.position.z());
    }
    if (!hasValid)
      return true;
    if (bMinX < polyMinX - kBedEpsilon || bMaxX > polyMaxX + kBedEpsilon
        || bMinY < polyMinY - kBedEpsilon || bMaxY > polyMaxY + kBedEpsilon)
      return false;
    if (bed.maxPrintHeightMm > 0.0
        && double(bMaxZ) > bed.maxPrintHeightMm + kBedEpsilon)
      return false;
    return true;
  }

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
    if (!moveValid(mv))
      continue;
    if (!insidePolygon(double(mv.position.x()), double(mv.position.y()))
        || double(mv.position.z()) > zLimit)
      return false;
  }
  // Every valid move is inside (or there were none): contained, matching the
  // upstream !m_paths_bounding_box.defined short-circuit for the empty case.
  return true;
}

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
      (pkg.normalTimeSecs > 0.f ? pkg.stealthTimeSecs : pkg.normalTimeSecs) = seconds;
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
  for (auto &segment : pkg.segments)
  {
    const int index = qBound(0, segment.layer, pkg.layerCount - 1);
    segment.layer_time = pkg.layerTimes.at(index);
    if (!pkg.layerTimesStealth.isEmpty())
      segment.layer_time_stealth = pkg.layerTimesStealth.at(index);
  }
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

float normalizeFanSpeed(float raw)
{
  if (raw < 0.f)
    return 100.f;
  return qBound(0.f, raw / 255.f * 100.f, 100.f);
}

int parseToolTokenAscii(std::string_view line, int fallback)
{
  for (size_t i = 0; i + 1 < line.size(); ++i)
  {
    if (asciiUpper(line[i]) != 'T')
      continue;
    if (i > 0 && (isAsciiAlnum(line[i - 1]) || line[i - 1] == '_'))
      continue;
    size_t j = i + 1;
    if (!isAsciiDigit(line[j]))
      continue;
    while (j < line.size() && isAsciiDigit(line[j]))
      ++j;
    if (j < line.size() && (isAsciiAlnum(line[j]) || line[j] == '_'))
      continue;
    int tool = fallback;
    if (fastParseInt(line.substr(i + 1, j - i - 1), tool))
      return tool;
  }
  return fallback;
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

void finalizeLayerMoveBounds(PreviewRenderPackage &pkg)
{
  pkg.layerFirstMove.clear();
  pkg.layerLastMove.clear();
  pkg.lastPrintingMoveIndex = -1;
  if (pkg.layerCount <= 0 || pkg.segments.empty())
    return;
  pkg.layerFirstMove.resize(pkg.layerCount, -1);
  pkg.layerLastMove.resize(pkg.layerCount, -1);
  const int count = static_cast<int>(pkg.segments.size());
  for (int i = 0; i < count; ++i)
  {
    const int layer = pkg.segments[i].layer;
    if (layer < 0 || layer >= pkg.layerCount)
      continue;
    if (pkg.layerFirstMove[layer] < 0)
      pkg.layerFirstMove[layer] = i;
    pkg.layerLastMove[layer] = i;
  }
  for (int i = count - 1; i >= 0; --i)
  {
    if (pkg.segments[i].kind != PreviewKindTravel)
    {
      pkg.lastPrintingMoveIndex = i;
      break;
    }
  }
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

// ColorPrint band tables from the package ticks (upstream ObjectHelper
// palette + Layers::contains_colorprint_options). Runs after the tick list
// and per-extruder usage are final: the palette is [extruder colors][one
// entry per ColorChange, ascending][gray], and pause/custom/template layers
// record the whole-layer gray gate.
void finalizeColorPrintBands(PreviewRenderPackage &pkg)
{
  pkg.colorPrintBands.clear();
  pkg.colorPrintOptionLayers.clear();
  int maxExtruderId = -1;
  for (auto it = pkg.extruderUsedLength.constBegin(); it != pkg.extruderUsedLength.constEnd(); ++it)
    maxExtruderId = qMax(maxExtruderId, it.key());
  pkg.colorPrintExtruderCount = maxExtruderId + 1;

  for (const TickCode &tick : pkg.tickMarks)
  {
    switch (tick.type)
    {
      case TickType::ColorChange:
      {
        const QColor c(tick.color);
        pkg.colorPrintBands.append(c.isValid()
            ? tick.color
            : QStringLiteral("#0B2C7A")); // upstream Default_Colors[0]
        break;
      }
      case TickType::PausePrint:
      case TickType::CustomGcode:
      case TickType::Template:
        if (!pkg.colorPrintOptionLayers.contains(tick.tick))
          pkg.colorPrintOptionLayers.append(tick.tick);
        break;
      default:
        break;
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

inline float segmentScalarForMode(const PreviewSegment &s, int mode)
{
  switch (mode)
  {
    case PreviewVT_Height:          return s.height;
    case PreviewVT_Width:           return s.width;
    case PreviewVT_Speed:           return s.feedrate;
    case PreviewVT_Acceleration:    return s.acceleration;
    case PreviewVT_Flow:            return s.volumetric_rate;
    case PreviewVT_LayerTime:       return s.layer_time;
    case PreviewVT_LayerTimeLog:    return s.layer_time > 0.f ? std::log(s.layer_time) : 0.f;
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
                             const PreviewPackOptions &options)
{
  if (options.stealthTime && !pkg.layerTimesStealth.isEmpty()
      && s.layer_time_stealth > 0.f)
    return s.layer_time_stealth;
  return s.layer_time;
}

void finalizePackageMetrics(PreviewRenderPackage &pkg)
{
  pkg.defaultModeMinValues.fill(FLT_MAX);
  pkg.defaultModeMaxValues.fill(-FLT_MAX);
  pkg.hasPrecomputedModeRanges = true;
  pkg.hasSceneBounds = false;
  pkg.extruderSegmentCounts.clear();

  if (pkg.segments.empty())
    return;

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

  static constexpr int kScalarModes[] = {
      PreviewVT_Speed, PreviewVT_Height, PreviewVT_Width, PreviewVT_Flow,
      PreviewVT_LayerTime, PreviewVT_LayerTimeLog, PreviewVT_FanSpeed,
      PreviewVT_Temperature, PreviewVT_ActualSpeed, PreviewVT_Acceleration,
      PreviewVT_Jerk, PreviewVT_ActualFlow, PreviewVT_PressureAdvance
  };

  for (const auto &s : pkg.segments)
  {
    pkg.extruderSegmentCounts[s.extruder_id] += 1;
    includeScenePt(s.x1, s.z1, -s.y1, allMinX, allMinY, allMinZ, allMaxX, allMaxY, allMaxZ, hasAnyBounds);
    includeScenePt(s.x2, s.z2, -s.y2, allMinX, allMinY, allMinZ, allMaxX, allMaxY, allMaxZ, hasAnyBounds);

    if (!isDefaultVisibleKind(s.kind))
      continue;

    includeScenePt(s.x1, s.z1, -s.y1, minX, minY, minZ, maxX, maxY, maxZ, hasDefaultBounds);
    includeScenePt(s.x2, s.z2, -s.y2, minX, minY, minZ, maxX, maxY, maxZ, hasDefaultBounds);

    for (const int m : kScalarModes)
    {
      const float v = segmentScalarForMode(s, m);
      if (v < pkg.defaultModeMinValues[size_t(m)])
        pkg.defaultModeMinValues[size_t(m)] = v;
      if (v > pkg.defaultModeMaxValues[size_t(m)])
        pkg.defaultModeMaxValues[size_t(m)] = v;
    }
  }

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

const float kTravelColor[3]        = {0.219f, 0.282f, 0.609f};
const float kRetractColor[3]       = {0.803f, 0.135f, 0.839f};
const float kUnretractColor[3]     = {0.287f, 0.679f, 0.810f};
const float kSeamColor[3]          = {0.900f, 0.900f, 0.900f};
// Batch 3A: aligned with upstream DEFAULT_OPTIONS_COLORS ToolChanges
// {193, 190, 99} (libvgcode ViewerImpl.cpp:349) -- the previous green value
// was a transcription drift against the upstream palette the other kinds
// already follow.
const float kToolChangeColor[3]    = {0.757f, 0.745f, 0.388f};
const float kWipeColor[3]          = {1.000f, 1.000f, 0.000f};
const float kTravelExtrudeColor[3] = {0.112f, 0.422f, 0.103f};
const float kTravelRetractColor[3] = {0.505f, 0.064f, 0.028f};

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
  return kPi * (diameterMm * 0.5f) * (diameterMm * 0.5f);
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

PreviewColorRgb effectiveExtruderColor(int extruderId, const QStringList &configured)
{
  if (extruderId >= 0 && extruderId < configured.size())
  {
    const QColor c(configured.at(extruderId));
    if (c.isValid())
      return {float(c.redF()), float(c.greenF()), float(c.blueF())};
  }
  const int idx = ((extruderId % kLegacyExtruderColorCount) + kLegacyExtruderColorCount) % kLegacyExtruderColorCount;
  const auto &tc = kLegacyExtruderColors[idx];
  return {tc[0], tc[1], tc[2]};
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

size_t PreviewSourceIndex::estimatedMemoryBytes() const
{
  size_t bytes = size_t(textArena.capacity())
      + lineSpans.capacity() * sizeof(PreviewSourceLineSpan)
      + size_t(sourceLines.size()) * sizeof(PreviewSourceGcodeLine);
  for (const auto &line : sourceLines)
    bytes += size_t(line.text.size()) * sizeof(QChar);
  bytes += size_t(fullConfig.size()) * 96;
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

// ── ColorPrint (upstream EViewType::ColorPrint) band resolution ────────────
//
// Ported from LibVGCodeWrapper.cpp ObjectHelper (color_print_color_id /
// color_change_color_id / tool_change_color_id / m600_color_id) and
// ViewerImpl::get_vertex_color: band 0..extruderCount-1 selects the extruder
// color, the following bands are the ascending ColorChange colors, and the
// last band is the gray DUMMY_COLOR (pause / custom gcode / option layers).
// All tick extruders here are 0-based (upstream Item::extruder is 1-based).

namespace
{

// Band id of the ColorChange tick at tickMarks[idx]: extruderCount + the
// number of ColorChange ticks before it (upstream m600_color_id).
int colorPrintM600BandId(const PreviewRenderPackage &pkg, int idx)
{
  int shift = 0;
  for (int i = idx - 1; i >= 0; --i)
  {
    if (pkg.tickMarks[i].type == TickType::ColorChange)
      ++shift;
  }
  return pkg.colorPrintExtruderCount + shift;
}

// Upstream color_change_color_id: does the ColorChange at idx apply to the
// segment's extruder? Single-extruder plates apply always; multi-extruder
// applies when a preceding ToolChange switched to this ColorChange's
// extruder (or the ColorChange sits on the segment's own extruder).
int colorPrintChangeBandForExtruder(const PreviewRenderPackage &pkg, int idx, int extruderId)
{
  const QList<TickCode> &ticks = pkg.tickMarks;
  if (pkg.colorPrintExtruderCount <= 1)
    return colorPrintM600BandId(pkg, idx);
  const int changeExtruder = qMax(0, ticks[idx].extruder);
  bool sawToolChange = false;
  for (int i = idx - 1; i >= 0; --i)
  {
    if (ticks[i].type != TickType::ToolChange)
      continue;
    sawToolChange = true;
    if (qMax(0, ticks[i].extruder) == changeExtruder)
      return colorPrintM600BandId(pkg, idx);
    break; // upstream inspects only the nearest preceding ToolChange
  }
  if (!sawToolChange && changeExtruder == qMax(0, extruderId))
    return colorPrintM600BandId(pkg, idx);
  return -1;
}

// Upstream tool_change_color_id: the band after a ToolChange tick is the
// nearest preceding ColorChange of the switched-to extruder, else the plain
// extruder color of that extruder.
int colorPrintToolChangeBand(const PreviewRenderPackage &pkg, int idx, int extruderId)
{
  const QList<TickCode> &ticks = pkg.tickMarks;
  const int targetExtruder = qBound(0, ticks[idx].extruder, pkg.colorPrintExtruderCount - 1);
  for (int i = idx - 1; i >= 0; --i)
  {
    if (ticks[i].type == TickType::ColorChange
        && qMax(0, ticks[i].extruder) == targetExtruder)
      return colorPrintM600BandId(pkg, i);
  }
  return qBound(0, targetExtruder, qMax(0, pkg.colorPrintExtruderCount - 1));
}

} // namespace

int PreviewRenderPackage::colorPrintBandIdFor(int layer, int extruderId) const
{
  if (!hasColorPrintBands())
    return -1;
  const int grayId = colorPrintBandCount() - 1;
  // Layers carrying pause / custom-gcode options render the gray DUMMY
  // (upstream Layers::contains_colorprint_options -> get_vertex_color).
  if (colorPrintOptionLayers.contains(layer))
    return grayId;

  const int n = tickMarks.size();
  // First tick at (or after) this layer: ticks are sorted by layer index.
  int lo = 0;
  int hi = n;
  while (lo < hi)
  {
    const int mid = lo + ((hi - lo) >> 1);
    if (tickMarks[mid].tick < layer)
      lo = mid + 1;
    else
      hi = mid;
  }

  if (lo < n && tickMarks[lo].tick == layer)
  {
    switch (tickMarks[lo].type)
    {
      case TickType::PausePrint:
      case TickType::CustomGcode:
      case TickType::Template:
        return grayId;
      case TickType::ColorChange:
      {
        const int band = colorPrintChangeBandForExtruder(*this, lo, extruderId);
        if (band >= 0)
          return band;
        break;
      }
      case TickType::ToolChange:
        return colorPrintToolChangeBand(*this, lo, extruderId);
      default:
        break;
    }
  }

  // Walk backward through the items strictly below this layer: the nearest
  // applicable ColorChange or ToolChange defines the band (upstream
  // lower_bound(print_z + EPSILON) decrement walk).
  for (int i = qMin(lo, n) - 1; i >= 0; --i)
  {
    const TickType type = tickMarks[i].type;
    if (type == TickType::ColorChange)
    {
      const int band = colorPrintChangeBandForExtruder(*this, i, extruderId);
      if (band >= 0)
        return band;
    }
    else if (type == TickType::ToolChange)
    {
      return colorPrintToolChangeBand(*this, i, extruderId);
    }
  }
  return qBound(0, qMax(0, extruderId), qMax(0, colorPrintExtruderCount - 1));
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

size_t PreviewRenderPackage::estimatedMemoryBytes() const
{
  size_t bytes = sizeof(PreviewRenderPackage);
  bytes += segments.capacity() * sizeof(PreviewSegment);
  bytes += (moveAccumulatedTime.capacity() + moveAccumulatedTimeStealth.capacity()) * sizeof(float);
  bytes += size_t(layerTimesStealth.size()) * sizeof(float);
  bytes += size_t(layerFirstMove.size() + layerLastMove.size()) * sizeof(int);
  bytes += size_t(layerTimes.size() + layerZs.size()) * sizeof(float);
  bytes += size_t(prepackedOutput.gcv1Data.size());
  bytes += directMoveLineIndex.capacity() * sizeof(quint32);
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

  const bool defaultKindsOnly = !options.showTravelMoves
      && !options.showRetractMoves
      && !options.showUnretractMoves
      && !options.showWipeMoves
      && options.showSeamMarks
      && options.showToolChanges;
  // The precomputed ranges hold the NORMAL time dataset; the stealth
  // dataset re-scans (upstream re-colors on set_time_mode,
  // ViewerImpl.cpp:1530-1536).
  const bool stealthOverrides = options.stealthTime && !pkg.layerTimesStealth.isEmpty()
      && (mode == PreviewVT_LayerTime || mode == PreviewVT_LayerTimeLog);
  if (pkg.hasPrecomputedModeRanges && defaultKindsOnly && !stealthOverrides)
  {
    return {pkg.defaultModeMinValues[size_t(mode)],
            pkg.defaultModeMaxValues[size_t(mode)]};
  }

  float minV = FLT_MAX;
  float maxV = -FLT_MAX;
  for (const auto &s : pkg.segments)
  {
    if (!isSegmentVisibleForOptions(s, options))
      continue;
    float v;
    if (mode == PreviewVT_LayerTime)
      v = segmentLayerTimeScalar(s, pkg, options);
    else if (mode == PreviewVT_LayerTimeLog)
    {
      v = segmentLayerTimeScalar(s, pkg, options);
      v = v > 0.f ? std::log(v) : 0.f;
    }
    else
      v = segmentScalarForMode(s, mode);
    if (v < minV) minV = v;
    if (v > maxV) maxV = v;
  }
  return {minV, maxV};
}

float PreviewGeometryBuilder::segmentLayerTime(
    const PreviewSegment &s, const PreviewRenderPackage &pkg, const PreviewPackOptions &options)
{
  return segmentLayerTimeScalar(s, pkg, options);
}

bool PreviewGeometryBuilder::hasAnyVisibleSegment(
    const std::vector<PreviewSegment> &segments,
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
  const std::vector<PreviewSegment> &segments = pkg.segments;
  const int moveCount = pkg.moveCount;
  if (segments.empty())
    return out;

  const int mode = options.viewMode;
  std::vector<int> visibleIndices;
  visibleIndices.reserve(segments.size());
  for (int i = 0; i < int(segments.size()); ++i)
  {
    const auto &s = segments[i];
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
    if (visible && mode == PreviewVT_Filament && s.kind != PreviewKindToolChange)
      visible = options.extruderVisibility.value(s.extruder_id, true);
    if (visible)
      visibleIndices.push_back(i);
  }

  if (visibleIndices.empty())
    return out;

  const int count = int(visibleIndices.size());

  float minV = FLT_MAX;
  float maxV = -FLT_MAX;
  for (const int idx : visibleIndices)
  {
    const auto &s = segments[idx];
    float v = 0.f;
    switch (mode)
    {
      case PreviewVT_Height:          v = s.height; break;
      case PreviewVT_Width:           v = s.width; break;
      case PreviewVT_Speed:           v = s.feedrate; break;
      case PreviewVT_Acceleration:    v = s.acceleration; break;
      case PreviewVT_Flow:            v = s.volumetric_rate; break;
      case PreviewVT_LayerTime:       v = segmentLayerTimeScalar(s, pkg, options); break;
      case PreviewVT_LayerTimeLog:
      {
        v = segmentLayerTimeScalar(s, pkg, options);
        v = v > 0.f ? std::log(v) : 0.f;
        break;
      }
      case PreviewVT_FanSpeed:        v = qMax(0.f, s.fan_speed); break;
      case PreviewVT_Temperature:     v = s.temperature; break;
      case PreviewVT_ActualSpeed:     v = s.actual_speed; break;
      case PreviewVT_Jerk:            v = s.jerk; break;
      case PreviewVT_ActualFlow:      v = s.actual_flow; break;
      case PreviewVT_PressureAdvance: v = s.pressure_advance; break;
      default: continue;
    }
    if (v < minV) minV = v;
    if (v > maxV) maxV = v;
  }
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
  // ColorPrint (upstream EViewType::ColorPrint) band recolor per segment
  // (ViewerImpl get_vertex_color). Summary shares the ColorPrint coloring
  // exactly (ViewerImpl.cpp:1811-1818: both cases read color_id).
  const bool colorPrintBands = (mode == PreviewVT_Filament || mode == PreviewVT_Summary)
      && pkg.hasColorPrintBands();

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
    p.layer_time = useStealthTime && s.layer_time_stealth > 0.f
        ? s.layer_time_stealth : s.layer_time;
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

    if (mode == PreviewVT_LineType)
    {
      if (topLayerGray && !dimmed)
      {
        p.r = 64.0f / 255.0f;
        p.g = 64.0f / 255.0f;
        p.b = 64.0f / 255.0f;
      }
      else
      {
        p.r = s.baseR;
        p.g = s.baseG;
        p.b = s.baseB;
      }
    }
    else if (mode == PreviewVT_Filament || mode == PreviewVT_Tool || mode == PreviewVT_Summary)
    {
      // ColorPrint / Summary color by the ColorPrint bands with the clean
      // extruder-color fallback (upstream ObjectHelper color_id without
      // custom gcodes = min(extruders - 1, extruder_id)); Tool colors by
      // the plain extruder palette only (ViewerImpl.cpp:1797-1803).
      PreviewColorRgb tc;
      if (colorPrintBands && s.kind != PreviewKindToolChange && mode != PreviewVT_Tool)
        tc = pkg.colorPrintBandColor(pkg.colorPrintBandIdFor(s.layer, s.extruder_id),
                                     options.configuredExtruderColors);
      else
        tc = PreviewStyle::effectiveExtruderColor(s.extruder_id, options.configuredExtruderColors);
      if (topLayerGray && !dimmed)
      {
        tc.r = 64.0f / 255.0f;
        tc.g = 64.0f / 255.0f;
        tc.b = 64.0f / 255.0f;
      }
      p.r = tc.r;
      p.g = tc.g;
      p.b = tc.b;
    }
    else if (mode == PreviewVT_ActualSpeed || mode == PreviewVT_Jerk
             || mode == PreviewVT_ActualFlow || mode == PreviewVT_PressureAdvance)
    {
      float value = 0.f;
      switch (mode)
      {
        case PreviewVT_ActualSpeed:     value = s.actual_speed; break;
        case PreviewVT_Jerk:            value = s.jerk; break;
        case PreviewVT_ActualFlow:      value = s.actual_flow; break;
        case PreviewVT_PressureAdvance: value = s.pressure_advance; break;
        default: break;
      }
      PreviewColorRgb c = PreviewStyle::valueToGradient(value, minV, maxV);
      if (topLayerGray && !dimmed)
      {
        c.r = 64.0f / 255.0f;
        c.g = 64.0f / 255.0f;
        c.b = 64.0f / 255.0f;
      }
      p.r = c.r;
      p.g = c.g;
      p.b = c.b;
    }
    else if (mode == PreviewVT_FilamentId)
    {
      p.r = qBound(0, s.extruder_id * 32, 255) / 255.0f;
      p.g = qBound(0, s.role * 12, 255) / 255.0f;
      p.b = p.r;
    }
    else
    {
      float value = 0.f;
      switch (mode)
      {
        case PreviewVT_Height:       value = s.height; break;
        case PreviewVT_Width:        value = s.width; break;
        case PreviewVT_Speed:        value = s.feedrate; break;
        case PreviewVT_Acceleration: value = s.acceleration; break;
        case PreviewVT_Flow:         value = s.volumetric_rate; break;
        case PreviewVT_LayerTime:    value = segmentLayerTimeScalar(s, pkg, options); break;
        case PreviewVT_LayerTimeLog:
        {
          value = segmentLayerTimeScalar(s, pkg, options);
          value = value > 0.f ? std::log(value) : 0.f;
          break;
        }
        case PreviewVT_FanSpeed:     value = qMax(0.f, s.fan_speed); break;
        case PreviewVT_Temperature:  value = s.temperature; break;
        default: break;
      }
      const PreviewColorRgb c = PreviewStyle::valueToGradient(value, minV, maxV);
      p.r = c.r;
      p.g = c.g;
      p.b = c.b;
    }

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
  pkg->sourceGcodePath = gcodePath;
  // Upstream contained_in_bed (BuildVolume::all_paths_inside -> GCodeViewer
  // m_contained_in_bed): computed here off the raw moves while the package
  // is built off-thread; the VM exposes it for the conflict banner gate.
  pkg->toolpathsContainedInBed = toolpathsContainedInBed(result, bed);
  // Ghost-shell raft offset (upstream load_shells "adjust shells' z if raft
  // is present", GCodeViewer.cpp:3146-3155): carried on the package so the
  // renderer never touches slice-engine types.
  pkg->shellZOffsetMm = float(bed.shellZOffsetMm);

  pkg->segments.reserve(result.moves.size());
  pkg->moveAccumulatedTime.reserve(result.moves.size());
  pkg->directMoveLineIndex.reserve(result.moves.size());

  int layer = 0;
  int moveIndex = 0;
  float prevX = 0.f, prevY = 0.f, prevZ = 0.f;
  float printLayerZ = 0.f;
  bool hasPrintLayerZ = false;
  int extrudeMoveCount = 0;
  int travelMoveCount = 0;
  int toolChangeCount = 0;
  double feedrateSum = 0.0;
  int feedrateCount = 0;
  float totalFilamentUsed = 0.f;
  int lastExtruderId = 0;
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

  const auto pushAccumulatedTime = [&](float dtNormal, float dtStealth) {
    const float prev = pkg->moveAccumulatedTime.empty() ? 0.f : pkg->moveAccumulatedTime.back();
    pkg->moveAccumulatedTime.push_back(prev + dtNormal);
    if (hasStealthData)
    {
      const float prevStealth = pkg->moveAccumulatedTimeStealth.empty()
          ? 0.f : pkg->moveAccumulatedTimeStealth.back();
      pkg->moveAccumulatedTimeStealth.push_back(prevStealth + dtStealth);
    }
  };

  for (const Slic3r::GCodeProcessorResult::MoveVertex &mv : result.moves)
  {
    if (mv.internal_only)
      continue;

    const float x = mv.position.x();
    const float y = mv.position.y();
    const float z = mv.position.z();

    if (int(mv.extruder_id) != lastExtruderId)
    {
      ++toolChangeCount;
      PreviewSegment tickSeg;
      tickSeg.x1 = prevX;
      tickSeg.y1 = prevY;
      tickSeg.z1 = prevZ;
      tickSeg.x2 = prevX;
      tickSeg.y2 = prevY;
      tickSeg.z2 = prevZ + PreviewStyle::kMarkerTickHeight;
      const float *tkc = PreviewStyle::kindBaseColor(PreviewKindToolChange);
      tickSeg.baseR = tkc[0];
      tickSeg.baseG = tkc[1];
      tickSeg.baseB = tkc[2];
      tickSeg.extruder_id = int(mv.extruder_id);
      tickSeg.layer = layer;
      tickSeg.move = moveIndex;
      tickSeg.isTravel = true;
      tickSeg.role = 0;
      tickSeg.kind = PreviewKindToolChange;
      tickSeg.gcodeLine = 0;
      pkg->segments.push_back(tickSeg);
      pkg->kindCounts[PreviewKindToolChange] += 1;
      pkg->featureCount[PreviewStyle::kindFeatureLabel(PreviewKindToolChange)] += 1;
      pushAccumulatedTime(0.f, 0.f);
      ++moveIndex;
      pkg->toolChangePositions.push_back({moveIndex - 1, int(mv.extruder_id)});
      lastExtruderId = int(mv.extruder_id);
    }

    const int kind = kindForMoveType(mv.type);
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
      }

      PreviewSegment seg;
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

      if (extruding)
      {
        seg.baseR = PreviewStyle::kRoleColors[role][0];
        seg.baseG = PreviewStyle::kRoleColors[role][1];
        seg.baseB = PreviewStyle::kRoleColors[role][2];
      }
      else
      {
        const float *kc = PreviewStyle::kindBaseColor(kind);
        seg.baseR = kc[0];
        seg.baseG = kc[1];
        seg.baseB = kc[2];
        if (kind == PreviewKindTravel)
        {
          if (dE < 0.f)
          {
            seg.baseR = PreviewStyle::kTravelRetractColor[0];
            seg.baseG = PreviewStyle::kTravelRetractColor[1];
            seg.baseB = PreviewStyle::kTravelRetractColor[2];
          }
          else if (dE > 0.f)
          {
            seg.baseR = PreviewStyle::kTravelExtrudeColor[0];
            seg.baseG = PreviewStyle::kTravelExtrudeColor[1];
            seg.baseB = PreviewStyle::kTravelExtrudeColor[2];
          }
        }
      }

      seg.feedrate = kind == PreviewKindSeam ? 0.f : feedrateMmSec;
      seg.fan_speed = mv.fan_speed;
      seg.temperature = mv.temperature;
      seg.width = mv.width;
      seg.height = mv.height;
      seg.layer_time = 0.f;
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
      seg.role = role;
      seg.kind = kind;
      seg.gcodeLine = int(mv.gcode_id);
      pkg->segments.push_back(seg);
      if (seg.actual_speed < pkg->actualSpeedMin)
        pkg->actualSpeedMin = seg.actual_speed;
      if (seg.actual_speed > pkg->actualSpeedMax)
        pkg->actualSpeedMax = seg.actual_speed;

      const float moveDt = kind == PreviewKindSeam ? 0.f : dt;
      pushAccumulatedTime(moveDt, kind == PreviewKindSeam ? 0.f : dtStealth);
      layerSeconds += moveDt;
      if (hasStealthData)
        layerSecondsStealth += kind == PreviewKindSeam ? 0.f : dtStealth;

      if (extruding)
      {
        pkg->featureCount[PreviewStyle::roleLabel(role)] += 1;
        totalFilamentUsed += dE;
        pkg->extruderUsedLength[int(mv.extruder_id)] += dE;
        pkg->roleFilamentLength[role] += dE;
        pkg->filamentSplitLength[PreviewStyle::filamentSplitBucketForRole(role)] += dE;
        pkg->filamentSplitLengthByExtruder[int(mv.extruder_id)]
            [PreviewStyle::filamentSplitBucketForRole(role)] += dE;
        if (feedrateMmSec > 0.f)
        {
          feedrateSum += feedrateMmSec;
          ++feedrateCount;
        }
        pkg->roleTimeByIndex[role] += dt;
        if (hasStealthData)
          pkg->roleTimeByIndexStealth[role] += dtStealth;
        pkg->roleTimeAccum[PreviewStyle::roleLabel(role)] += dt;
        ++extrudeMoveCount;
      }
      else
      {
        pkg->featureCount[PreviewStyle::kindFeatureLabel(kind)] += 1;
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
  pkg->toolChangeCount = toolChangeCount;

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

  finalizeLayerMoveBounds(*pkg);

  if (!pkg->segments.empty() && pkg->layerCount > 0)
  {
    const float *layerTimesData = pkg->layerTimes.constData();
    const int lastLayer = pkg->layerCount - 1;
    for (auto &seg : pkg->segments)
      seg.layer_time = layerTimesData[seg.layer < lastLayer ? seg.layer : lastLayer];
    if (!pkg->layerTimesStealth.isEmpty())
    {
      const float *stealthData = pkg->layerTimesStealth.constData();
      for (auto &seg : pkg->segments)
        seg.layer_time_stealth = stealthData[seg.layer < lastLayer ? seg.layer : lastLayer];
    }
  }

  if (feedrateCount > 0)
    pkg->avgSpeed = QStringLiteral("%1 mm/s").arg(feedrateSum / feedrateCount, 0, 'f', 1);
  else
    pkg->avgSpeed = QStringLiteral("--");

  if (!result.print_statistics.flush_per_filament.empty())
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
  finalizeColorPrintBands(*pkg);

  for (const Slic3r::CustomGCode::Item &item : result.custom_gcode_per_print_z)
  {
    int layerIdx = -1;
    for (int i = 0; i < pkg->layerZs.size(); ++i)
    {
      if (PreviewStyle::isSameZ(pkg->layerZs[i], float(item.print_z)))
      {
        layerIdx = i;
        break;
      }
    }
    if (layerIdx < 0)
    {
      for (int i = 0; i < pkg->layerZs.size(); ++i)
      {
        if (pkg->layerZs[i] >= float(item.print_z) - 0.0001f)
        {
          layerIdx = i;
          break;
        }
      }
    }
    if (layerIdx < 0)
      continue;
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
  if (!pkg->tickMarks.isEmpty())
    std::stable_sort(pkg->tickMarks.begin(), pkg->tickMarks.end());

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
  finalizePackageMetrics(*pkg);

  return pkg;
}

std::shared_ptr<PreviewRenderPackage> PreviewGeometryBuilder::buildFromGCodeFile(
    const QString &filePath,
    const PreviewPackOptions &packOptions,
    QPointF plateOriginMm)
{
  QFile file(filePath);
  if (!file.open(QIODevice::ReadOnly))
    return {};

  const qint64 fileSize = file.size();
  uchar *mappedPtr = nullptr;
  QByteArray fallbackBuf;
  const char *dataPtr = nullptr;
  size_t dataLen = 0;

  if (fileSize > 0)
  {
    mappedPtr = file.map(0, fileSize);
    if (mappedPtr)
    {
      dataPtr = reinterpret_cast<const char *>(mappedPtr);
      dataLen = size_t(fileSize);
    }
    else
    {
      fallbackBuf = file.readAll();
      dataPtr = fallbackBuf.constData();
      dataLen = size_t(fallbackBuf.size());
    }
  }

  auto pkg = std::make_shared<PreviewRenderPackage>();
  pkg->sourceGcodePath = filePath;
  const size_t firstPrintLayer = dataLen ? firstPrintLayerOffset({dataPtr, dataLen}) : 0;
  const size_t estMoves = std::max<size_t>(1024, dataLen / 34);
  pkg->segments.reserve(estMoves);
  pkg->moveAccumulatedTime.reserve(estMoves);

  auto srcIndex = std::make_shared<PreviewSourceIndex>();
  srcIndex->textArena.reserve(int(std::min<size_t>(dataLen, size_t(INT_MAX / 2))));
  srcIndex->lineSpans.reserve(std::max<size_t>(1024, dataLen / 24));

  float x = 0.f;
  float y = 0.f;
  float z = 0.f;
  float e = 0.f;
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
  int toolChangeCount = 0;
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

  // Comment markers (COLOR_CHANGE / PAUSE_PRINT / CUSTOM_GCODE /
  // MANUAL_TOOL_CHANGE) sit at a layer boundary: the tick belongs to the
  // NEXT layer that actually prints (upstream custom_gcode_per_print_z
  // print_z = the z printing continues at with the new state). Queue them
  // here and attach at the next layer advance (or EOF, keeping the last
  // layer) so a marker placed before layer N's moves lands on layer N.
  QList<TickCode> pendingTicks;
  const auto flushPendingTicks = [&]() {
    for (TickCode queued : pendingTicks)
    {
      queued.tick = qMax(0, layer);
      pkg->tickMarks.append(queued);
    }
    pendingTicks.clear();
  };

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
    const float *kc = PreviewStyle::kindBaseColor(markerKind);
    seg.baseR = kc[0];
    seg.baseG = kc[1];
    seg.baseB = kc[2];
    seg.feedrate = 0.f;
    seg.fan_speed = currentFanSpeed;
    seg.temperature = currentTemp;
    seg.width = currentWidth;
    seg.height = currentHeight;
    seg.layer_time = 0.f; // filled after parsing footer and elapsed-time anchors
    seg.acceleration = 0.f;
    seg.extruder_id = currentExtruder;
    seg.layer = layer;
    seg.move = moveIndex;
    seg.isTravel = true;
    seg.role = 0;
    seg.kind = markerKind;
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
  size_t cursor = 0;
  while (cursor < dataLen)
  {
    const void *nlPtr = std::memchr(dataPtr + cursor, '\n', dataLen - cursor);
    const size_t lineEnd = nlPtr ? size_t(static_cast<const char *>(nlPtr) - dataPtr) : dataLen;
    const std::string_view raw = trimAscii(std::string_view(dataPtr + cursor, lineEnd - cursor));
    cursor = nlPtr ? (lineEnd + 1) : dataLen;
    ++sourceLineNumber;
    if (raw.empty())
      continue;

    auto appendSourceLine = [&](int sourceMoveIndex) {
      const quint32 off = quint32(srcIndex->textArena.size());
      srcIndex->textArena.append(raw.data(), int(raw.size()));
      srcIndex->lineSpans.push_back({sourceLineNumber, sourceMoveIndex, off, quint32(raw.size())});
    };

    if (raw[0] == ';')
    {
      appendSourceLine(qMax(0, moveIndex));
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

        auto appendTick = [&](TickType type, const QString &extra = QString{}) {
          TickCode tick;
          tick.tick = -1; // resolved at the next layer advance (flushPendingTicks)
          tick.type = type;
          tick.extruder = parseToolTokenAscii(raw, currentExtruder);
          tick.color = parseColorTokenAscii(raw);
          tick.extra = extra;
          pendingTicks.append(tick);
        };
        if (ifindAscii(raw, "COLOR_CHANGE") != std::string_view::npos)
        {
          appendTick(TickType::ColorChange);
        }
        else if (ifindAscii(raw, "PAUSE_PRINT") != std::string_view::npos)
        {
          appendTick(TickType::PausePrint);
        }
        else if (const size_t tagPos = ifindAscii(raw, "CUSTOM_GCODE"); tagPos != std::string_view::npos)
        {
          std::string_view extraSv = trimAscii(raw.substr(tagPos + 12));
          if (!extraSv.empty() && extraSv.front() == ':')
            extraSv = trimAscii(extraSv.substr(1));
          appendTick(TickType::CustomGcode, QString::fromUtf8(extraSv.data(), int(extraSv.size())));
        }
        else if (ifindAscii(raw, "MANUAL_TOOL_CHANGE") != std::string_view::npos)
        {
          appendTick(TickType::ToolChange);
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
    {
      appendSourceLine(qMax(0, moveIndex));
      continue;
    }

    appendSourceLine(qMax(0, moveIndex));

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

    if (c0 == 'T' && command.size() >= 2)
    {
      size_t sp = 1;
      while (sp < command.size() && !isAsciiSpace(command[sp]))
        ++sp;
      int tid = -1;
      if (fastParseInt(command.substr(1, sp - 1), tid) && tid >= 0)
      {
        if (tid != currentExtruder)
        {
          ++toolChangeCount;
          appendMarkerSegment(PreviewKindToolChange, x, y, z, sourceLineNumber);
          pkg->toolChangePositions.push_back({moveIndex - 1, tid});
        }
        currentExtruder = tid;
      }
      continue;
    }

    if (c0 != 'G')
      continue;

    const auto processStraightMove = [&](float nx, float ny, float nz, float ne, bool hasE) {
      const float extrusionDelta = hasE ? ne - e : 0.f;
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
      const bool extruding = (kind == PreviewKindExtrude) && extrusionDelta > 0.00001f;

      if (extruding && lineEnd >= firstPrintLayer)
      {
        if (!hasPrintLayerZ)
        {
          printLayerZ = nz;
          hasPrintLayerZ = true;
          pkg->layerZs.append(printLayerZ);
          flushPendingTicks();
          // First layer: the Z of the first extrusion is a usable layer
          // height stand-in when the file tags no ;HEIGHT:.
          derivedLayerHeight = nz > 0.f ? nz : 0.f;
        }
        else if (!PreviewStyle::isSameZ(nz, printLayerZ))
        {
          ++layer;
          flushPendingTicks();
          // Derive the layer height from the Z step (z - previous layer top)
          // when the file carries no ;HEIGHT: comment.
          derivedLayerHeight = qMax(0.f, nz - printLayerZ);
          printLayerZ = nz;
          pkg->layerZs.append(printLayerZ);
        }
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
        pkg->extruderUsedLength[currentExtruder] += extrusionDelta;
        extrudeRoleCounts[size_t(role)] += 1;
        extrudeRoleFilamentArr[size_t(role)] += extrusionDelta;
        if (role == 0 && (customRoles.empty() || customRoles.back().second != currentUnknownRoleName))
          customRoles.emplace_back(pkg->segments.size(), currentUnknownRoleName);
        pkg->filamentSplitLength[PreviewStyle::filamentSplitBucketForRole(role)] += extrusionDelta;
        pkg->filamentSplitLengthByExtruder[currentExtruder]
            [PreviewStyle::filamentSplitBucketForRole(role)] += extrusionDelta;
      }
      else
      {
        if (kind == PreviewKindUnretract && flushing)
        {
          totalFilamentUsed += extrusionDelta;
          pkg->extruderUsedLength[currentExtruder] += extrusionDelta;
          pkg->filamentSplitLength[2] += extrusionDelta;
          pkg->filamentSplitLengthByExtruder[currentExtruder][2] += extrusionDelta;
        }
        if (kind >= 0 && kind < PreviewKindCount)
          kindFeatureCounts[size_t(kind)] += 1;
      }

      if (kind == PreviewKindTravel)
        ++travelMoveCount;

      PreviewSegment seg;
      seg.x1 = x + offsetX;
      seg.y1 = y + offsetY;
      seg.z1 = z;
      seg.x2 = nx + offsetX;
      seg.y2 = ny + offsetY;
      seg.z2 = nz;
      if (extruding)
      {
        seg.baseR = PreviewStyle::kRoleColors[role][0];
        seg.baseG = PreviewStyle::kRoleColors[role][1];
        seg.baseB = PreviewStyle::kRoleColors[role][2];
      }
      else
      {
        const float *kc = PreviewStyle::kindBaseColor(kind);
        seg.baseR = kc[0];
        seg.baseG = kc[1];
        seg.baseB = kc[2];
        if (kind == PreviewKindTravel)
        {
          if (extrusionDelta < 0.f)
          {
            seg.baseR = PreviewStyle::kTravelRetractColor[0];
            seg.baseG = PreviewStyle::kTravelRetractColor[1];
            seg.baseB = PreviewStyle::kTravelRetractColor[2];
          }
          else if (extrusionDelta > 0.f)
          {
            seg.baseR = PreviewStyle::kTravelExtrudeColor[0];
            seg.baseG = PreviewStyle::kTravelExtrudeColor[1];
            seg.baseB = PreviewStyle::kTravelExtrudeColor[2];
          }
        }
      }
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
      seg.layer_time = 0.f; // filled after parsing footer and elapsed-time anchors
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
      seg.role = role;
      seg.kind = kind;
      seg.gcodeLine = sourceLineNumber;
      pkg->segments.push_back(seg);
      if (seg.actual_speed < pkg->actualSpeedMin)
        pkg->actualSpeedMin = seg.actual_speed;
      if (seg.actual_speed > pkg->actualSpeedMax)
        pkg->actualSpeedMax = seg.actual_speed;

      {
        const float dt = currentFeedrate > 0.f ? dist / currentFeedrate : 0.f;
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
    int gcode = -1;
    if (!fastParseInt(command.substr(1, verbEnd - 1), gcode))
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

      if (!absolutePositioning)
      {
        nx = x + nx;
        ny = y + ny;
        nz = z + nz;
      }
      const float ne = seenE ? (relativeExtrusion ? (e + parsedE) : parsedE) : e;
      processStraightMove(nx, ny, nz, ne, seenE);
      continue;
    }

    if (gcode == 90) { absolutePositioning = true; continue; }
    if (gcode == 91) { absolutePositioning = false; continue; }
    if (gcode == 92)
    {
      float resetE = e;
      if (parseAxisAscii(command, 'E', resetE))
        e = resetE;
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
      const float nx = homeX ? (absolutePositioning ? 0.f : x) : x;
      const float ny = homeY ? (absolutePositioning ? 0.f : y) : y;
      const float nz = homeZ ? (absolutePositioning ? 0.f : z) : z;
      processStraightMove(nx, ny, nz, e, false);
      continue;
    }

    if (gcode == 2 || gcode == 3)
    {
      const bool clockwise = (gcode == 2);
      float targetX = x, targetY = y;
      float iOffset = 0.f, jOffset = 0.f, radius = 0.f;
      parseAxisAscii(command, 'X', targetX);
      parseAxisAscii(command, 'Y', targetY);
      parseAxisAscii(command, 'I', iOffset);
      parseAxisAscii(command, 'J', jOffset);
      parseAxisAscii(command, 'R', radius);
      const float lineF = parseFValueAscii(command);
      if (lineF > 0.f)
        currentFeedrate = lineF / 60.f; // F word is mm/min -> mm/s
      float parsedEArc = 0.f;
      const bool hasEArc = parseAxisAscii(command, 'E', parsedEArc);
      const float arcE = hasEArc ? (relativeExtrusion ? parsedEArc : parsedEArc - e) : 0.f;

      float centerX = x + iOffset;
      float centerY = y + jOffset;
      float startAngle = std::atan2(y - centerY, x - centerX);
      float endAngle = std::atan2(targetY - centerY, targetX - centerX);
      if (iOffset == 0.f && jOffset == 0.f)
      {
        const float mx = (x + targetX) * 0.5f;
        const float my = (y + targetY) * 0.5f;
        const float chordDx = targetX - x;
        const float chordDy = targetY - y;
        const float chordLen = std::sqrt(chordDx * chordDx + chordDy * chordDy);
        if (chordLen < 1e-6f)
          continue;
        const float h2 = radius * radius - chordLen * chordLen * 0.25f;
        const float h = std::sqrt(std::max(0.f, h2));
        const float side = clockwise ? 1.f : -1.f;
        centerX = mx + side * h * chordDy / chordLen;
        centerY = my - side * h * chordDx / chordLen;
        startAngle = std::atan2(y - centerY, x - centerX);
        endAngle = std::atan2(targetY - centerY, targetX - centerX);
      }
      float sweep = endAngle - startAngle;
      if (clockwise && sweep > 0.f)
        sweep -= 2.f * kPi;
      else if (!clockwise && sweep < 0.f)
        sweep += 2.f * kPi;

      const float arcRadius = std::sqrt((x - centerX) * (x - centerX)
                                        + (y - centerY) * (y - centerY));
      const int chordCount = qBound(8, int(std::abs(sweep) * arcRadius / 0.5f) + 1, 128);
      for (int chord = 1; chord <= chordCount; ++chord)
      {
        const float angle = startAngle + sweep * float(chord) / float(chordCount);
        const float chordX = centerX + arcRadius * std::cos(angle);
        const float chordY = centerY + arcRadius * std::sin(angle);
        const float chordE = e + arcE * float(chord) / float(chordCount);
        processStraightMove(chordX, chordY, z, chordE, hasEArc);
      }
      continue;
    }
  }

  if (mappedPtr)
    file.unmap(mappedPtr);
  file.close();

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
    std::vector<float> dist(size_t(n), 0.f);
    std::vector<float> cruise(size_t(n), 0.f);
    std::vector<float> acc(size_t(n), 0.f);
    for (int i = 0; i < n; ++i)
    {
      const auto &sg = pkg->segments[size_t(i)];
      const float dx = sg.x2 - sg.x1, dy = sg.y2 - sg.y1, dz = sg.z2 - sg.z1;
      dist[size_t(i)] = std::sqrt(dx * dx + dy * dy + dz * dz);
      cruise[size_t(i)] = sg.feedrate > 0.f ? sg.feedrate : 0.f; // already mm/s
      acc[size_t(i)] = sg.acceleration > 0.f ? sg.acceleration : 1250.f;
    }
    std::vector<float> ve(size_t(n), 0.f);
    float running = 0.f;
    for (int i = n - 1; i >= 0; --i)
    {
      running = std::min(cruise[size_t(i)],
                         std::sqrt(running * running + 2.f * acc[size_t(i)] * std::max(dist[size_t(i)], 0.f)));
      ve[size_t(i)] = running;
    }
    float ventry = 0.f;
    std::vector<float> dt(size_t(n), 0.f);
    for (int i = 0; i < n; ++i)
    {
      const float vstart = std::min(ventry, cruise[size_t(i)]);
      float vend = std::min(ve[size_t(i)], std::sqrt(vstart * vstart + 2.f * acc[size_t(i)] * dist[size_t(i)]));
      if (dist[size_t(i)] < 1e-6f)
      {
        dt[size_t(i)] = 0.f;
        ventry = 0.f;
        continue;
      }
      if (vstart * vstart + 2.f * acc[size_t(i)] * dist[size_t(i)] < vend * vend)
        vend = std::sqrt(vstart * vstart + 2.f * acc[size_t(i)] * dist[size_t(i)]);
      if (vend > 1e-3f && vstart * vstart + 2.f * acc[size_t(i)] * dist[size_t(i)] >= vend * vend
          && vstart < cruise[size_t(i)] + 1e-3f)
      {
        dt[size_t(i)] = (vend - vstart) / acc[size_t(i)]
            + std::max(0.f, dist[size_t(i)] - (vend * vend - vstart * vstart) / (2.f * acc[size_t(i)])) / vend;
      }
      else
      {
        dt[size_t(i)] = (vend + vstart) > 1e-3f ? 2.f * dist[size_t(i)] / (vend + vstart) : 0.f;
      }
      ventry = vend;
    }

    pkg->moveAccumulatedTime.clear();
    pkg->moveAccumulatedTime.reserve(size_t(n));
    float accElapsed = 0.f;
    for (int i = 0; i < n; ++i)
    {
      accElapsed += dt[size_t(i)];
      pkg->moveAccumulatedTime.push_back(accElapsed);
    }
  }
  finalizeExternalTime(*pkg, dwells, timedMoves, customRoles);

  pkg->extrudeMoveCount = extrudeMoveCount;
  pkg->travelMoveCount = travelMoveCount;
  pkg->toolChangeCount = toolChangeCount;
  // Trailing markers (after the last layer advance) attach to the last
  // printed layer.
  flushPendingTicks();
  finalizeLayerMoveBounds(*pkg);

  if (feedrateCount > 0)
    pkg->avgSpeed = QStringLiteral("%1 mm/s").arg(feedrateSum / feedrateCount, 0, 'f', 1);
  else
    pkg->avgSpeed = QStringLiteral("--");

  finalizeFilamentTotals(*pkg, totalFilamentUsed, filamentDiameter, filamentDensity);
  finalizeColorPrintBands(*pkg);

  if (!pkg->tickMarks.isEmpty())
    std::stable_sort(pkg->tickMarks.begin(), pkg->tickMarks.end());

  pkg->sourceIndex = srcIndex;

  PreviewPackOptions prepack = packOptions;
  prepack.fullColor = true;
  prepack.currentMove = pkg->moveCount;
  prepack.currentTopLayer = qMax(0, pkg->layerCount - 1);
  pkg->prepackedOptions = prepack;
  finalizePackageMetrics(*pkg);

  return pkg;
}

std::shared_ptr<const PreviewSourceIndex> PreviewGeometryBuilder::buildSourceIndex(
    const QString &gcodePath,
    const std::vector<quint32> &directMoveLineIndex,
    const std::shared_ptr<std::atomic_bool> &cancelFlag)
{
  QFile file(gcodePath);
  if (!file.open(QIODevice::ReadOnly))
    return {};

  const qint64 fileSize = file.size();
  uchar *mappedPtr = nullptr;
  QByteArray fallbackBuf;
  const char *dataPtr = nullptr;
  size_t dataLen = 0;

  if (fileSize > 0)
  {
    mappedPtr = file.map(0, fileSize);
    if (mappedPtr)
    {
      dataPtr = reinterpret_cast<const char *>(mappedPtr);
      dataLen = size_t(fileSize);
    }
    else
    {
      fallbackBuf = file.readAll();
      dataPtr = fallbackBuf.constData();
      dataLen = size_t(fallbackBuf.size());
    }
  }

  auto out = std::make_shared<PreviewSourceIndex>();
  out->textArena.reserve(int(std::min<size_t>(dataLen, size_t(INT_MAX / 2))));
  out->lineSpans.reserve(std::max<size_t>(1024, dataLen / 24));

  size_t moveCursor = 0;
  int moveIndexAtLine = 0;
  int sourceLineNumber = 0;
  size_t cursor = 0;
  while (cursor < dataLen)
  {
    if (cancelFlag && (sourceLineNumber & 0x3FF) == 0 && cancelFlag->load(std::memory_order_acquire))
    {
      if (mappedPtr)
        file.unmap(mappedPtr);
      return {};
    }

    const void *nlPtr = std::memchr(dataPtr + cursor, '\n', dataLen - cursor);
    const size_t lineEnd = nlPtr ? size_t(static_cast<const char *>(nlPtr) - dataPtr) : dataLen;
    const std::string_view raw = trimAscii(std::string_view(dataPtr + cursor, lineEnd - cursor));
    cursor = nlPtr ? (lineEnd + 1) : dataLen;

    ++sourceLineNumber;
    while (moveCursor < directMoveLineIndex.size()
           && directMoveLineIndex[moveCursor] < quint32(sourceLineNumber))
    {
      moveIndexAtLine = int(moveCursor) + 1;
      ++moveCursor;
    }
    if (raw.empty())
      continue;

    const quint32 off = quint32(out->textArena.size());
    out->textArena.append(raw.data(), int(raw.size()));
    out->lineSpans.push_back({sourceLineNumber, moveIndexAtLine, off, quint32(raw.size())});

    if (raw.size() > 4 && raw[0] == ';' && raw[1] == ' ')
    {
      const std::string_view body = raw.substr(2);
      const size_t eq = body.find(" = ");
      if (eq > 0 && eq != std::string_view::npos)
      {
        const std::string_view k = trimAscii(body.substr(0, eq));
        const std::string_view v = trimAscii(body.substr(eq + 3));
        out->fullConfig.insert(
            QString::fromUtf8(k.data(), int(k.size())),
            QString::fromUtf8(v.data(), int(v.size())));
      }
    }
  }
  if (mappedPtr)
    file.unmap(mappedPtr);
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

void PlatePreviewCache::insert(const QString &pathKey,
                               int plateResultKey,
                               std::shared_ptr<const PreviewRenderPackage> package)
{
  const QString key = normalizePathKey(pathKey);
  if (key.isEmpty() || !package)
    return;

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
  const QFileInfo fi(pathKey);
  if (fi.exists() && fi.isFile())
  {
    entry.sourceFileSize = fi.size();
    entry.sourceFileMtimeMs = fi.lastModified().toMSecsSinceEpoch();
  }
  entry.package = std::move(package);

  lru_.push_front(std::move(entry));
  auto it = lru_.begin();
  byPath_.insert(key, it);
  if (plateResultKey >= 0)
    byPlateKey_.insert(plateResultKey, it);
  totalMemoryBytes_ += it->memoryBytes;

  evictIfNeededLocked();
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

  // Validate disk backing file size/mtime so an external rewrite or post-processor
  // mutation invalidates the cached package automatically.
  const Entry &existing = *it;
  if (existing.sourceFileSize >= 0)
  {
    const QFileInfo fi(pathKey);
    if (!fi.exists()
        || fi.size() != existing.sourceFileSize
        || fi.lastModified().toMSecsSinceEpoch() != existing.sourceFileMtimeMs)
    {
      removeEntryLocked(it);
      ++missCount_;
      return {};
    }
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
  if (existing.sourceFileSize >= 0)
  {
    const QFileInfo fi(pathKey);
    if (!fi.exists()
        || fi.size() != existing.sourceFileSize
        || fi.lastModified().toMSecsSinceEpoch() != existing.sourceFileMtimeMs)
      return false;
  }
  return true;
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
  const size_t oldSrcBytes = entry.sourceIndex ? entry.sourceIndex->estimatedMemoryBytes() : 0;
  const size_t newSrcBytes = sourceIndex->estimatedMemoryBytes();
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
  while (lru_.size() > 1 && (int(lru_.size()) > maxEntries_ || totalMemoryBytes_ > maxMemoryBytes_))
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
