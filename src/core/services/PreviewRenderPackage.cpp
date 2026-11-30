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
#include <QRegularExpression>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace OWzx
{
namespace
{
constexpr float kPi = 3.14159265358979323846f;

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

float parseEstimatedTimeValue(const QString &value)
{
  const QString v = value.trimmed();
  const auto parts = v.split(QLatin1Char(':'));
  if (parts.size() == 3)
    return parts[0].toFloat() * 3600.f + parts[1].toFloat() * 60.f + parts[2].toFloat();
  if (parts.size() == 2)
    return parts[0].toFloat() * 60.f + parts[1].toFloat();
  static const QRegularExpression re(QStringLiteral("(\\d+)h(\\d+)m"));
  const auto m = re.match(v);
  if (m.hasMatch())
    return m.captured(1).toFloat() * 3600.f + m.captured(2).toFloat() * 60.f;
  if (v.endsWith(QLatin1Char('s')))
    return v.left(v.size() - 1).toFloat();
  bool ok = false;
  const float secs = v.toFloat(&ok);
  return ok ? secs : 0.f;
}

bool parseAxis(const QString &line, QChar axis, float &value)
{
  const int n = line.size();
  for (int i = 0; i < n; ++i)
  {
    if (line.at(i) != axis)
      continue;
    if (i > 0 && !line.at(i - 1).isSpace())
      continue;
    int j = i + 1;
    if (j >= n)
      continue;
    const int numStart = j;
    if (line.at(j) == QLatin1Char('+') || line.at(j) == QLatin1Char('-'))
      ++j;
    bool sawDigit = false;
    bool sawDot = false;
    while (j < n)
    {
      const QChar c = line.at(j);
      if (c.isDigit())
        sawDigit = true;
      else if (c == QLatin1Char('.') && !sawDot)
        sawDot = true;
      else
        break;
      ++j;
    }
    if (!sawDigit)
      continue;
    bool ok = false;
    const float v = line.mid(numStart, j - numStart).toFloat(&ok);
    if (!ok)
      continue;
    value = v;
    return true;
  }
  return false;
}

float parseWordFloatValue(const QString &line, QChar axis)
{
  const int n = line.size();
  for (int i = 0; i < n; ++i)
  {
    if (line.at(i) != axis)
      continue;
    if (i > 0 && line.at(i - 1).isLetterOrNumber())
      continue;
    int j = i + 1;
    if (j < n && line.at(j) == QLatin1Char('-'))
      ++j;
    const int numStart = i + 1;
    bool sawDigit = false;
    while (j < n && line.at(j).isDigit())
    {
      sawDigit = true;
      ++j;
    }
    if (!sawDigit)
      continue;
    if (j < n && line.at(j) == QLatin1Char('.'))
    {
      int k = j + 1;
      while (k < n && line.at(k).isDigit())
        ++k;
      if (k > j + 1)
        j = k;
    }
    if (j < n && line.at(j).isLetterOrNumber())
      continue;
    bool ok = false;
    const float v = line.mid(numStart, j - numStart).toFloat(&ok);
    if (ok)
      return v;
  }
  return -1.f;
}

float parseSValue(const QString &line)
{
  return parseWordFloatValue(line, QLatin1Char('S'));
}

float parseFValue(const QString &line)
{
  return parseWordFloatValue(line, QLatin1Char('F'));
}

bool matchTaggedFloat(const QString &line, const QRegularExpression &re, float &value)
{
  const auto m = re.match(line);
  if (!m.hasMatch())
    return false;
  bool ok = false;
  const float v = m.captured(1).toFloat(&ok);
  if (!ok)
    return false;
  value = v;
  return true;
}

float normalizeFanSpeed(float raw)
{
  if (raw < 0.f)
    return 100.f;
  return qBound(0.f, raw / 255.f * 100.f, 100.f);
}

int parseToolToken(const QString &line, int fallback)
{
  static const QRegularExpression re(QStringLiteral("\\bT(\\d+)\\b"),
                                     QRegularExpression::CaseInsensitiveOption);
  const auto m = re.match(line);
  if (!m.hasMatch())
    return fallback;
  bool ok = false;
  const int tool = m.captured(1).toInt(&ok);
  return ok ? tool : fallback;
}

QString parseColorToken(const QString &line)
{
  static const QRegularExpression re(QStringLiteral("#[0-9A-Fa-f]{6}(?:[0-9A-Fa-f]{2})?"));
  const auto m = re.match(line);
  return m.hasMatch() ? m.captured(0) : QString{};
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

void finalizeFilamentTotals(PreviewRenderPackage &pkg,
                            float totalFilamentUsedMm,
                            float diameterMm,
                            float densityGcm3)
{
  if (pkg.segments.empty())
  {
    pkg.filamentUsed = QStringLiteral("--");
    pkg.filamentWeight = QStringLiteral("--");
    pkg.estimatedCost = QStringLiteral("--");
    pkg.totalFilamentGrams = 0.0;
    return;
  }
  pkg.filamentUsed = QStringLiteral("%1 m").arg(totalFilamentUsedMm / 1000.f, 0, 'f', 2);
  const float area = PreviewStyle::filamentCrossAreaMm2(diameterMm);
  const float weightG = totalFilamentUsedMm * area * densityGcm3 * 0.001f;
  pkg.filamentWeight = QStringLiteral("%1 g").arg(weightG, 0, 'f', 1);
  pkg.totalFilamentGrams = weightG;
  pkg.filamentDiameter = diameterMm;
  pkg.filamentDensity = densityGcm3;

  pkg.extruderUsedWeight.clear();
  for (auto it = pkg.extruderUsedLength.constBegin(); it != pkg.extruderUsedLength.constEnd(); ++it)
    pkg.extruderUsedWeight[it.key()] = it.value() * area * densityGcm3 * 0.001;

  double totalCost = 0.0;
  for (auto it = pkg.extruderUsedWeight.constBegin(); it != pkg.extruderUsedWeight.constEnd(); ++it)
  {
    const double pricePerKg = pkg.filamentPrices.value(it.key(), 29.99);
    totalCost += it.value() * pricePerKg * 0.001;
  }
  pkg.estimatedCost = QStringLiteral("$%1").arg(totalCost, 0, 'f', 2);
}

} // namespace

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
const float kToolChangeColor[3]    = {0.373f, 0.914f, 0.537f};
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
  size_t bytes = size_t(sourceLines.size()) * sizeof(PreviewSourceGcodeLine);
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
      || showToolChanges != other.showToolChanges)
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

size_t PreviewRenderPackage::estimatedMemoryBytes() const
{
  size_t bytes = sizeof(PreviewRenderPackage);
  bytes += segments.capacity() * sizeof(PreviewSegment);
  bytes += moveAccumulatedTime.capacity() * sizeof(float);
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

PreviewPackOutput PreviewGeometryBuilder::packSegments(
    const std::vector<PreviewSegment> &segments,
    int moveCount,
    const PreviewPackOptions &options)
{
  PreviewPackOutput out;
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
      case PreviewVT_LayerTime:       v = s.layer_time; break;
      case PreviewVT_LayerTimeLog:    v = s.layer_time > 0.f ? std::log(s.layer_time) : 0.f; break;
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
    p.layer_time = s.layer_time;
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
    else if (mode == PreviewVT_Filament || mode == PreviewVT_Tool)
    {
      PreviewColorRgb tc = PreviewStyle::effectiveExtruderColor(s.extruder_id, options.configuredExtruderColors);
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
        case PreviewVT_LayerTime:    value = s.layer_time; break;
        case PreviewVT_LayerTimeLog: value = s.layer_time > 0.f ? std::log(s.layer_time) : 0.f; break;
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
    const PreviewPackOptions &packOptions)
{
  auto pkg = std::make_shared<PreviewRenderPackage>();
  pkg->sourceGcodePath = gcodePath;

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

  const float filamentDiameter =
      result.filament_diameters.empty() ? PreviewStyle::kDefaultFilamentDiameter
                                        : result.filament_diameters.front();
  const float filamentDensity =
      result.filament_densities.empty() ? PreviewStyle::kDefaultFilamentDensity
                                        : result.filament_densities.front();
  for (size_t i = 0; i < result.filament_costs.size(); ++i)
  {
    if (result.filament_costs[i] > 0.0)
      pkg->filamentPrices[int(i)] = result.filament_costs[i];
  }
  pkg->normalTimeSecs = result.print_statistics.modes[0].time;
  pkg->stealthTimeSecs = result.print_statistics.modes[1].time;
  pkg->prepareTimeSeconds = result.print_statistics.modes[0].prepare_time;
  pkg->prepareTimeCaptured = pkg->prepareTimeSeconds > 0.f;

  const auto pushAccumulatedTime = [&](float dt) {
    const float prev = pkg->moveAccumulatedTime.empty() ? 0.f : pkg->moveAccumulatedTime.back();
    pkg->moveAccumulatedTime.push_back(prev + dt);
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
      pushAccumulatedTime(0.f);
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
      const float dt = mv.time[0];
      const float feedrateMmMin = mv.feedrate * 60.f;
      const float actualSpeed = mv.actual_feedrate > 0.f ? mv.actual_feedrate * 60.f
                                                         : feedrateMmMin;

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

      seg.feedrate = kind == PreviewKindSeam ? 0.f : feedrateMmMin;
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

      pushAccumulatedTime(kind == PreviewKindSeam ? 0.f : dt);
      layerSeconds += kind == PreviewKindSeam ? 0.f : dt;

      if (extruding)
      {
        pkg->featureCount[PreviewStyle::roleLabel(role)] += 1;
        totalFilamentUsed += dE;
        pkg->extruderUsedLength[int(mv.extruder_id)] += dE;
        pkg->roleFilamentLength[role] += dE;
        pkg->filamentSplitLength[PreviewStyle::filamentSplitBucketForRole(role)] += dE;
        if (feedrateMmMin > 0.f)
        {
          feedrateSum += feedrateMmMin;
          ++feedrateCount;
        }
        pkg->roleTimeByIndex[role] += dt;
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
  pkg->extrudeMoveCount = extrudeMoveCount;
  pkg->travelMoveCount = travelMoveCount;
  pkg->toolChangeCount = toolChangeCount;

  finalizeLayerMoveBounds(*pkg);

  if (!pkg->segments.empty() && pkg->layerCount > 0)
  {
    const float *layerTimesData = pkg->layerTimes.constData();
    const int lastLayer = pkg->layerCount - 1;
    for (auto &seg : pkg->segments)
      seg.layer_time = layerTimesData[seg.layer < lastLayer ? seg.layer : lastLayer];
  }

  if (feedrateCount > 0)
    pkg->avgSpeed = QStringLiteral("%1 mm/s").arg(feedrateSum / feedrateCount / 60.0, 0, 'f', 1);
  else
    pkg->avgSpeed = QStringLiteral("--");

  if (!result.print_statistics.flush_per_filament.empty())
  {
    const float area = PreviewStyle::filamentCrossAreaMm2(filamentDiameter);
    if (area > 0.f)
    {
      for (const auto &flush : result.print_statistics.flush_per_filament)
      {
        const float flushMm = float(flush.second) / area;
        pkg->filamentSplitLength[2] += flushMm;
        totalFilamentUsed += flushMm;
        pkg->extruderUsedLength[int(flush.first)] += flushMm;
      }
    }
  }

  finalizeFilamentTotals(*pkg, totalFilamentUsed, filamentDiameter, filamentDensity);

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

  PreviewPackOptions prepack = packOptions;
  prepack.fullColor = true;
  prepack.currentMove = pkg->moveCount;
  prepack.currentTopLayer = qMax(0, pkg->layerCount - 1);
  pkg->prepackedOptions = prepack;
  pkg->prepackedOutput = packSegments(pkg->segments, pkg->moveCount, prepack);

  return pkg;
}

std::shared_ptr<PreviewRenderPackage> PreviewGeometryBuilder::buildFromGCodeFile(
    const QString &filePath,
    const PreviewPackOptions &packOptions)
{
  QFile file(filePath);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
    return {};

  auto pkg = std::make_shared<PreviewRenderPackage>();
  pkg->sourceGcodePath = filePath;
  pkg->segments.reserve(30000);

  auto srcIndex = std::make_shared<PreviewSourceIndex>();
  srcIndex->sourceLines.reserve(1024);

  // Thread-safe static compiled tag regexes (initialized once).
  static const QRegularExpression kFeatureRe(
      QStringLiteral("^;\\s*FEATURE\\s*:\\s*(.+)$"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression kTimeElapsedRe(
      QStringLiteral("TIME_ELAPSED\\s*[:=]\\s*([+-]?(?:\\d+(?:\\.\\d*)?|\\.\\d+))"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression kLineWidthRe(
      QStringLiteral("LINE_WIDTH\\s*[:=]\\s*([+-]?(?:\\d+(?:\\.\\d*)?|\\.\\d+))"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression kWidthRe(
      QStringLiteral("WIDTH\\s*[:=]\\s*([+-]?(?:\\d+(?:\\.\\d*)?|\\.\\d+))"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression kLayerHeightRe(
      QStringLiteral("LAYER_HEIGHT\\s*[:=]\\s*([+-]?(?:\\d+(?:\\.\\d*)?|\\.\\d+))"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression kHeightRe(
      QStringLiteral("HEIGHT\\s*[:=]\\s*([+-]?(?:\\d+(?:\\.\\d*)?|\\.\\d+))"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression kFilamentDiamRe(
      QStringLiteral("filament_diameter\\s*[=:]\\s*(\\d+(?:\\.\\d+)?)"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression kFilamentDensRe(
      QStringLiteral("filament_density\\s*[=:]\\s*(\\d+(?:\\.\\d+)?)"),
      QRegularExpression::CaseInsensitiveOption);
  static const QRegularExpression kFilamentCostRe(
      QStringLiteral("filament_cost\\s*[=:]\\s*([\\d.,\\s]+)"),
      QRegularExpression::CaseInsensitiveOption);

  float x = 0.f;
  float y = 0.f;
  float z = 0.f;
  float e = 0.f;
  int layer = 0;
  int moveIndex = 0;
  QString currentType = QStringLiteral("TRAVEL");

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
  float dwellSeconds = 0.f;
  bool elapsedTagSeen = false;
  float currentWidth = 0.f;
  float currentHeight = 0.f;
  float elapsedTime = 0.f;
  float layerStartElapsed = 0.f;
  float currentLayerTime = 0.f;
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

  auto accumulateRoleTime = [&](const QString &role, float dx, float dy, float dz, float feed) {
    if (feed <= 0.f)
      return;
    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    pkg->roleTimeAccum[role] += dist / feed * 60.0;
  };

  auto appendMarkerSegment = [&](int markerKind, float mx, float my, float mz, int lineNo) {
    PreviewSegment seg;
    seg.x1 = mx;
    seg.y1 = my;
    seg.z1 = mz;
    seg.x2 = mx;
    seg.y2 = my;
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
    seg.layer_time = currentLayerTime;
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
      pkg->kindCounts[markerKind] += 1;
    pkg->featureCount[PreviewStyle::kindFeatureLabel(markerKind)] += 1;
    const float prev = pkg->moveAccumulatedTime.empty() ? 0.f : pkg->moveAccumulatedTime.back();
    pkg->moveAccumulatedTime.push_back(prev);
    ++moveIndex;
  };

  int sourceLineNumber = 0;
  while (!file.atEnd())
  {
    const QString raw = QString::fromUtf8(file.readLine()).trimmed();
    ++sourceLineNumber;
    if (raw.isEmpty())
      continue;

    auto appendSourceLine = [&](int sourceMoveIndex) {
      PreviewSourceGcodeLine line;
      line.lineNumber = sourceLineNumber;
      line.moveIndex = sourceMoveIndex;
      line.text = raw;
      srcIndex->sourceLines.append(line);
    };

    if (raw.startsWith(QLatin1Char(';')))
    {
      appendSourceLine(qMax(0, moveIndex));
      if (raw.startsWith(QStringLiteral("; ")) && raw.contains(QStringLiteral(" = ")))
      {
        const QString body = raw.mid(2);
        const int eq = body.indexOf(QStringLiteral(" = "));
        if (eq > 0)
          srcIndex->fullConfig.insert(body.left(eq).trimmed(), body.mid(eq + 3).trimmed());
      }
      if (raw.startsWith(QStringLiteral(";TYPE:")))
      {
        currentType = raw.mid(6).trimmed();
      }
      else
      {
        const auto featureMatch = kFeatureRe.match(raw);
        if (featureMatch.hasMatch())
          currentType = featureMatch.captured(1).trimmed();
      }

      const QString upperComment = raw.toUpper();
      if (upperComment.contains(QStringLiteral("WIPE_START")))
        wiping = true;
      else if (upperComment.contains(QStringLiteral("WIPE_END")))
        wiping = false;
      if (upperComment.contains(QStringLiteral("FLUSH_START")))
        flushing = true;
      else if (upperComment.contains(QStringLiteral("FLUSH_END")))
        flushing = false;

      auto appendTick = [&](TickType type, const QString &extra = QString{}) {
        TickCode tick;
        tick.tick = qMax(0, layer);
        tick.type = type;
        tick.extruder = parseToolToken(raw, currentExtruder);
        tick.color = parseColorToken(raw);
        tick.extra = extra;
        pkg->tickMarks.append(tick);
      };
      if (upperComment.contains(QStringLiteral("COLOR_CHANGE")))
      {
        appendTick(TickType::ColorChange);
      }
      else if (upperComment.contains(QStringLiteral("PAUSE_PRINT")))
      {
        appendTick(TickType::PausePrint);
      }
      else if (upperComment.contains(QStringLiteral("CUSTOM_GCODE")))
      {
        const int tagPos = upperComment.indexOf(QStringLiteral("CUSTOM_GCODE"));
        QString extra = tagPos >= 0 ? raw.mid(tagPos + int(QStringLiteral("CUSTOM_GCODE").size())).trimmed() : QString{};
        if (extra.startsWith(QLatin1Char(':')))
          extra = extra.mid(1).trimmed();
        appendTick(TickType::CustomGcode, extra);
      }
      else if (upperComment.contains(QStringLiteral("MANUAL_TOOL_CHANGE")))
      {
        appendTick(TickType::ToolChange);
      }

      float taggedValue = 0.f;
      if (matchTaggedFloat(raw, kTimeElapsedRe, taggedValue))
      {
        elapsedTime = taggedValue;
        currentLayerTime = qMax(0.f, elapsedTime - layerStartElapsed);
        elapsedTagSeen = true;
      }
      if (raw.startsWith(QStringLiteral(";WIDTH"), Qt::CaseInsensitive)
          || raw.startsWith(QStringLiteral("; LINE_WIDTH"), Qt::CaseInsensitive))
      {
        if (matchTaggedFloat(raw, kLineWidthRe, taggedValue)
            || matchTaggedFloat(raw, kWidthRe, taggedValue))
        {
          if (taggedValue > 0.f)
            currentWidth = taggedValue;
        }
      }
      if (matchTaggedFloat(raw, kLayerHeightRe, taggedValue)
          || matchTaggedFloat(raw, kHeightRe, taggedValue))
      {
        if (taggedValue > 0.f)
          currentHeight = taggedValue;
      }
      if (raw.contains(QStringLiteral("filament_diameter")))
      {
        const auto m = kFilamentDiamRe.match(raw);
        if (m.hasMatch())
        {
          bool ok = false;
          const float v = m.captured(1).toFloat(&ok);
          if (ok && v > 0.f)
            filamentDiameter = v;
        }
      }
      if (raw.contains(QStringLiteral("filament_density")))
      {
        const auto m = kFilamentDensRe.match(raw);
        if (m.hasMatch())
        {
          bool ok = false;
          const float v = m.captured(1).toFloat(&ok);
          if (ok && v > 0.f)
            filamentDensity = v;
        }
      }
      if (raw.contains(QStringLiteral("filament_cost")))
      {
        const auto m = kFilamentCostRe.match(raw);
        if (m.hasMatch())
        {
          const QStringList prices = m.captured(1).split(QLatin1Char(','), Qt::SkipEmptyParts);
          for (int i = 0; i < prices.size(); ++i)
          {
            bool ok = false;
            const double price = prices.at(i).trimmed().toDouble(&ok);
            if (ok && price > 0.0)
              pkg->filamentPrices[i] = price;
          }
        }
      }
      if (upperComment.contains(QStringLiteral("ESTIMATED PRINTING TIME")))
      {
        const int eq = raw.indexOf(QLatin1Char('='));
        if (eq >= 0)
        {
          const float secs = parseEstimatedTimeValue(raw.mid(eq + 1));
          if (secs > 0.f)
          {
            if (upperComment.contains(QStringLiteral("SILENT MODE")))
              pkg->stealthTimeSecs = secs;
            else if (upperComment.contains(QStringLiteral("NORMAL MODE")))
              pkg->normalTimeSecs = secs;
          }
        }
      }
      continue;
    }

    QString command = raw;
    const int commentPos = command.indexOf(QLatin1Char(';'));
    if (commentPos >= 0)
      command = command.left(commentPos).trimmed();
    if (command.isEmpty())
    {
      appendSourceLine(qMax(0, moveIndex));
      continue;
    }

    const QString upper = command.toUpper();
    appendSourceLine(qMax(0, moveIndex));

    if (upper.startsWith(QStringLiteral("M106")))
    {
      currentFanSpeed = normalizeFanSpeed(parseSValue(upper));
      continue;
    }
    if (upper.startsWith(QStringLiteral("M107")))
    {
      currentFanSpeed = 0.f;
      continue;
    }
    if (upper.startsWith(QStringLiteral("M104")) || upper.startsWith(QStringLiteral("M109")))
    {
      const float temp = parseSValue(upper);
      if (temp >= 0.f)
        currentTemp = temp;
      continue;
    }
    if (upper == QStringLiteral("M82") || upper.startsWith(QStringLiteral("M82 ")))
    {
      relativeExtrusion = false;
      continue;
    }
    if (upper == QStringLiteral("M83") || upper.startsWith(QStringLiteral("M83 ")))
    {
      relativeExtrusion = true;
      continue;
    }
    if (upper == QStringLiteral("G90") || upper.startsWith(QStringLiteral("G90 ")))
    {
      absolutePositioning = true;
      continue;
    }
    if (upper == QStringLiteral("G91") || upper.startsWith(QStringLiteral("G91 ")))
    {
      absolutePositioning = false;
      continue;
    }
    if (upper == QStringLiteral("G4") || upper.startsWith(QStringLiteral("G4 ")))
    {
      float seconds = 0.f;
      const int sIdx = upper.indexOf(QLatin1Char('S'));
      if (sIdx >= 0)
        seconds = upper.mid(sIdx + 1).toFloat();
      if (seconds <= 0.f)
      {
        const int pIdx = upper.indexOf(QLatin1Char('P'));
        if (pIdx >= 0)
          seconds = upper.mid(pIdx + 1).toFloat() / 1000.f;
      }
      if (seconds > 0.f)
        dwellSeconds += seconds;
      continue;
    }
    if (upper.startsWith(QStringLiteral("G92")))
    {
      float resetE = e;
      if (parseAxis(upper, QLatin1Char('E'), resetE))
        e = resetE;
      continue;
    }

    if (upper.startsWith(QLatin1Char('T')) && upper.length() >= 2)
    {
      bool ok = false;
      const int tid = upper.mid(1).section(QLatin1Char(' '), 0, 0).toInt(&ok);
      if (ok && tid >= 0)
      {
        if (tid != currentExtruder)
        {
          ++toolChangeCount;
          appendMarkerSegment(PreviewKindToolChange, x, y, z, sourceLineNumber);
          pkg->toolChangePositions.push_back({moveIndex - 1, tid});
        }
        currentExtruder = tid;
      }
    }

    if (upper.startsWith(QStringLiteral("M204")))
    {
      float val = 0.f;
      if (parseAxis(upper, QLatin1Char('X'), val) && val > 0.f) currentAccel = val;
      else if (parseAxis(upper, QLatin1Char('Y'), val) && val > 0.f) currentAccel = val;
      else if (parseAxis(upper, QLatin1Char('Z'), val) && val > 0.f) currentAccel = val;
      else if (parseAxis(upper, QLatin1Char('E'), val) && val > 0.f) currentAccel = val;
      else if (parseAxis(upper, QLatin1Char('P'), val) && val > 0.f) currentAccel = val;
      else if (parseAxis(upper, QLatin1Char('T'), val) && val > 0.f) currentAccel = val;
      else if (parseAxis(upper, QLatin1Char('S'), val) && val > 0.f) currentAccel = val;
    }
    if (upper.startsWith(QStringLiteral("M220")))
    {
      float val = 0.f;
      if (parseAxis(upper, QLatin1Char('S'), val) && val >= 0.f)
        currentSpeedFactor = val / 100.f;
    }
    if (upper.startsWith(QStringLiteral("M221")))
    {
      float val = 0.f;
      if (parseAxis(upper, QLatin1Char('S'), val) && val >= 0.f)
        currentFlowFactor = val / 100.f;
    }
    if (upper.startsWith(QStringLiteral("M205")))
    {
      float val = 0.f;
      if (parseAxis(upper, QLatin1Char('X'), val) && val > 0.f) currentJerk = val;
      else if (parseAxis(upper, QLatin1Char('Y'), val) && val > 0.f) currentJerk = val;
      else if (parseAxis(upper, QLatin1Char('E'), val) && val > 0.f) currentJerk = val;
    }
    if (upper.startsWith(QStringLiteral("M900")))
    {
      float val = 0.f;
      if (parseAxis(upper, QLatin1Char('K'), val) && val >= 0.f)
        currentPA = val;
    }
    if (upper == QStringLiteral("G10") || upper.startsWith(QStringLiteral("G10 ")))
    {
      appendMarkerSegment(PreviewKindRetract, x, y, z, sourceLineNumber);
      continue;
    }
    if (upper == QStringLiteral("G11") || upper.startsWith(QStringLiteral("G11 ")))
    {
      appendMarkerSegment(PreviewKindUnretract, x, y, z, sourceLineNumber);
      continue;
    }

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

      if (extruding)
      {
        if (!hasPrintLayerZ)
        {
          printLayerZ = nz;
          hasPrintLayerZ = true;
          pkg->layerZs.append(printLayerZ);
        }
        else if (!PreviewStyle::isSameZ(nz, printLayerZ))
        {
          pkg->layerTimes.append(currentLayerTime);
          pkg->maxLayerTime = qMax(pkg->maxLayerTime, currentLayerTime);
          ++layer;
          printLayerZ = nz;
          pkg->layerZs.append(printLayerZ);
          layerStartElapsed = elapsedTime;
          currentLayerTime = 0.f;
        }
      }

      {
        const int currentRole = PreviewStyle::roleForType(currentType);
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
        const float filamentArea = PreviewStyle::filamentCrossAreaMm2(filamentDiameter);
        const float mm3PerMm = extrusionDelta * filamentArea / dist;
        volumetricRate = currentFeedrate / 60.f * mm3PerMm;
      }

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
        accumulateRoleTime(currentType, dx, dy, dz, currentFeedrate);
        const int parsedRole = PreviewStyle::roleForType(currentType);
        pkg->roleFilamentLength[parsedRole] += extrusionDelta;
        if (currentFeedrate > 0.f)
          pkg->roleTimeByIndex[parsedRole] += dist / currentFeedrate * 60.0;
        if (!pkg->prepareTimeCaptured)
        {
          pkg->prepareTimeSeconds = pkg->moveAccumulatedTime.empty() ? 0.f : pkg->moveAccumulatedTime.back();
          pkg->prepareTimeCaptured = true;
        }
      }
      else if (kind == PreviewKindUnretract && flushing)
      {
        totalFilamentUsed += extrusionDelta;
        pkg->extruderUsedLength[currentExtruder] += extrusionDelta;
      }

      if (kind == PreviewKindTravel)
        ++travelMoveCount;
      const int role = extruding ? PreviewStyle::roleForType(currentType) : 0;

      if (extruding)
        pkg->filamentSplitLength[PreviewStyle::filamentSplitBucketForRole(role)] += extrusionDelta;
      else if (kind == PreviewKindUnretract && flushing)
        pkg->filamentSplitLength[2] += extrusionDelta;

      PreviewSegment seg;
      seg.x1 = x;
      seg.y1 = y;
      seg.z1 = z;
      seg.x2 = nx;
      seg.y2 = ny;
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
      seg.height = currentHeight > 0.f ? currentHeight : nz;
      seg.layer_time = currentLayerTime;
      seg.acceleration = currentAccel;
      seg.volumetric_rate = volumetricRate;
      seg.jerk = currentJerk;
      seg.pressure_advance = currentPA;
      seg.actual_speed = currentFeedrate * currentSpeedFactor;
      seg.actual_flow = currentFlowFactor;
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
        const float dt = currentFeedrate > 0.f ? dist / currentFeedrate * 60.f : 0.f;
        const float prev = pkg->moveAccumulatedTime.empty() ? 0.f : pkg->moveAccumulatedTime.back();
        pkg->moveAccumulatedTime.push_back(prev + dt);
      }

      if (extruding)
        pkg->featureCount[PreviewStyle::roleLabel(role)] += 1;
      else
        pkg->featureCount[PreviewStyle::kindFeatureLabel(kind)] += 1;
      if (kind >= 0 && kind < PreviewKindCount)
        pkg->kindCounts[kind] += 1;

      x = nx;
      y = ny;
      z = nz;
      if (hasE)
        e = ne;
      ++moveIndex;
    };

    if (upper == QStringLiteral("G28") || upper.startsWith(QStringLiteral("G28 ")))
    {
      const QStringList tokens = upper.mid(3).split(QLatin1Char(' '), Qt::SkipEmptyParts);
      bool homeX = false, homeY = false, homeZ = false;
      for (const QString &token : tokens)
      {
        if (token.startsWith(QLatin1Char('X'))) homeX = true;
        else if (token.startsWith(QLatin1Char('Y'))) homeY = true;
        else if (token.startsWith(QLatin1Char('Z'))) homeZ = true;
      }
      if (!homeX && !homeY && !homeZ)
        homeX = homeY = homeZ = true;
      const float nx = homeX ? (absolutePositioning ? 0.f : x) : x;
      const float ny = homeY ? (absolutePositioning ? 0.f : y) : y;
      const float nz = homeZ ? (absolutePositioning ? 0.f : z) : z;
      processStraightMove(nx, ny, nz, e, false);
      continue;
    }

    const bool arcCW = upper == QStringLiteral("G2") || upper.startsWith(QStringLiteral("G2 "))
                    || upper == QStringLiteral("G02") || upper.startsWith(QStringLiteral("G02 "));
    const bool arcCCW = upper == QStringLiteral("G3") || upper.startsWith(QStringLiteral("G3 "))
                     || upper == QStringLiteral("G03") || upper.startsWith(QStringLiteral("G03 "));
    if (arcCW || arcCCW)
    {
      const bool clockwise = arcCW;
      float targetX = x, targetY = y;
      float iOffset = 0.f, jOffset = 0.f, radius = 0.f;
      parseAxis(upper, QLatin1Char('X'), targetX);
      parseAxis(upper, QLatin1Char('Y'), targetY);
      parseAxis(upper, QLatin1Char('I'), iOffset);
      parseAxis(upper, QLatin1Char('J'), jOffset);
      parseAxis(upper, QLatin1Char('R'), radius);
      const float lineF = parseFValue(upper);
      if (lineF > 0.f)
        currentFeedrate = lineF;
      float parsedEArc = 0.f;
      const bool hasEArc = parseAxis(upper, QLatin1Char('E'), parsedEArc);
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

    const bool isG0 = upper == QStringLiteral("G0") || upper.startsWith(QStringLiteral("G0 "))
                   || upper == QStringLiteral("G00") || upper.startsWith(QStringLiteral("G00 "));
    const bool isG1 = upper == QStringLiteral("G1") || upper.startsWith(QStringLiteral("G1 "))
                   || upper == QStringLiteral("G01") || upper.startsWith(QStringLiteral("G01 "));
    if (!isG0 && !isG1)
      continue;

    const float lineF = parseFValue(upper);
    if (lineF > 0.f)
      currentFeedrate = lineF;

    float nx = x;
    float ny = y;
    float nz = z;
    float ne = e;
    parseAxis(upper, QLatin1Char('X'), nx);
    parseAxis(upper, QLatin1Char('Y'), ny);
    parseAxis(upper, QLatin1Char('Z'), nz);
    if (!absolutePositioning)
    {
      nx = x + nx;
      ny = y + ny;
      nz = z + nz;
    }

    float parsedE = 0.f;
    const bool hasE = parseAxis(upper, QLatin1Char('E'), parsedE);
    if (hasE)
      ne = relativeExtrusion ? (e + parsedE) : parsedE;

    processStraightMove(nx, ny, nz, ne, hasE);
  }

  pkg->moveCount = moveIndex;
  pkg->layerCount = qMax(1, hasPrintLayerZ ? layer + 1 : 1);
  pkg->dwellSeconds = dwellSeconds;

  if (!pkg->segments.empty() && !elapsedTagSeen)
  {
    const int n = int(pkg->segments.size());
    QVector<float> dist(n), cruise(n), acc(n);
    for (int i = 0; i < n; ++i)
    {
      const auto &sg = pkg->segments[i];
      const float dx = sg.x2 - sg.x1, dy = sg.y2 - sg.y1, dz = sg.z2 - sg.z1;
      dist[i] = std::sqrt(dx * dx + dy * dy + dz * dz);
      cruise[i] = sg.feedrate > 0.f ? sg.feedrate / 60.f : 0.f;
      acc[i] = sg.acceleration > 0.f ? sg.acceleration : 1250.f;
    }
    QVector<float> ve(n);
    float running = 0.f;
    for (int i = n - 1; i >= 0; --i)
    {
      running = std::min(cruise[i],
                         std::sqrt(running * running + 2.f * acc[i] * std::max(dist[i], 0.f)));
      ve[i] = running;
    }
    float ventry = 0.f;
    QVector<float> dt(n, 0.f);
    for (int i = 0; i < n; ++i)
    {
      const float vstart = std::min(ventry, cruise[i]);
      float vend = std::min(ve[i], std::sqrt(vstart * vstart + 2.f * acc[i] * dist[i]));
      if (dist[i] < 1e-6f)
      {
        dt[i] = 0.f;
        ventry = 0.f;
        continue;
      }
      if (vstart * vstart + 2.f * acc[i] * dist[i] < vend * vend)
        vend = std::sqrt(vstart * vstart + 2.f * acc[i] * dist[i]);
      if (vend > 1e-3f && vstart * vstart + 2.f * acc[i] * dist[i] >= vend * vend
          && vstart < cruise[i] + 1e-3f)
      {
        dt[i] = (vend - vstart) / acc[i]
            + std::max(0.f, dist[i] - (vend * vend - vstart * vstart) / (2.f * acc[i])) / vend;
      }
      else
      {
        dt[i] = (vend + vstart) > 1e-3f ? 2.f * dist[i] / (vend + vstart) : 0.f;
      }
      ventry = vend;
    }

    pkg->moveAccumulatedTime.clear();
    pkg->moveAccumulatedTime.reserve(size_t(n));
    float accElapsed = 0.f;
    for (int i = 0; i < n; ++i)
    {
      accElapsed += dt[i];
      pkg->moveAccumulatedTime.push_back(accElapsed);
    }

    pkg->layerTimes.assign(size_t(qMax(1, pkg->layerCount)), 0.f);
    QHash<int, float> layerDt;
    for (int i = 0; i < n; ++i)
    {
      const int li = qBound(0, pkg->segments[i].layer, pkg->layerCount - 1);
      layerDt[li] += dt[i];
    }
    for (int li = 0; li < pkg->layerCount; ++li)
      pkg->layerTimes[li] = layerDt.value(li, 0.f);
    pkg->maxLayerTime = 0.f;
    for (auto it = layerDt.cbegin(); it != layerDt.cend(); ++it)
      pkg->maxLayerTime = std::max(pkg->maxLayerTime, it.value());

    QHash<int, double> roleSeconds;
    for (int i = 0; i < n; ++i)
    {
      const auto &sg = pkg->segments[i];
      if (sg.kind != PreviewKindExtrude)
        continue;
      roleSeconds[sg.role] += dt[i];
    }
    for (auto it = pkg->roleTimeAccum.begin(); it != pkg->roleTimeAccum.end(); ++it)
    {
      const int role = PreviewStyle::roleForType(it.key());
      it.value() = roleSeconds.value(role, 0.0);
    }
  }
  else
  {
    pkg->layerTimes.append(currentLayerTime);
    pkg->maxLayerTime = qMax(pkg->maxLayerTime, currentLayerTime);
  }

  pkg->extrudeMoveCount = extrudeMoveCount;
  pkg->travelMoveCount = travelMoveCount;
  pkg->toolChangeCount = toolChangeCount;
  finalizeLayerMoveBounds(*pkg);

  if (feedrateCount > 0)
    pkg->avgSpeed = QStringLiteral("%1 mm/s").arg(feedrateSum / feedrateCount / 60.0, 0, 'f', 1);
  else
    pkg->avgSpeed = QStringLiteral("--");

  finalizeFilamentTotals(*pkg, totalFilamentUsed, filamentDiameter, filamentDensity);

  if (!pkg->tickMarks.isEmpty())
    std::stable_sort(pkg->tickMarks.begin(), pkg->tickMarks.end());

  pkg->sourceIndex = srcIndex;

  PreviewPackOptions prepack = packOptions;
  prepack.fullColor = true;
  prepack.currentMove = pkg->moveCount;
  prepack.currentTopLayer = qMax(0, pkg->layerCount - 1);
  pkg->prepackedOptions = prepack;
  pkg->prepackedOutput = packSegments(pkg->segments, pkg->moveCount, prepack);

  return pkg;
}

std::shared_ptr<const PreviewSourceIndex> PreviewGeometryBuilder::buildSourceIndex(
    const QString &gcodePath,
    const std::vector<quint32> &directMoveLineIndex,
    const std::shared_ptr<std::atomic_bool> &cancelFlag)
{
  QFile file(gcodePath);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
    return {};

  auto out = std::make_shared<PreviewSourceIndex>();
  out->sourceLines.reserve(1024);

  size_t moveCursor = 0;
  int moveIndexAtLine = 0;
  int sourceLineNumber = 0;
  while (!file.atEnd())
  {
    if (cancelFlag && (sourceLineNumber & 0x3FF) == 0 && cancelFlag->load(std::memory_order_acquire))
      return {};

    const QString raw = QString::fromUtf8(file.readLine()).trimmed();
    ++sourceLineNumber;
    while (moveCursor < directMoveLineIndex.size()
           && directMoveLineIndex[moveCursor] < quint32(sourceLineNumber))
    {
      moveIndexAtLine = int(moveCursor) + 1;
      ++moveCursor;
    }
    if (raw.isEmpty())
      continue;

    PreviewSourceGcodeLine line;
    line.lineNumber = sourceLineNumber;
    line.moveIndex = moveIndexAtLine;
    line.text = raw;
    out->sourceLines.append(line);

    if (raw.startsWith(QStringLiteral("; ")) && raw.contains(QStringLiteral(" = ")))
    {
      const QString body = raw.mid(2);
      const int eq = body.indexOf(QStringLiteral(" = "));
      if (eq > 0)
        out->fullConfig.insert(body.left(eq).trimmed(), body.mid(eq + 3).trimmed());
    }
  }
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

void PlatePreviewCache::insert(const QString &pathKey,
                               int plateResultKey,
                               std::shared_ptr<const PreviewRenderPackage> package)
{
  const QString key = normalizePathKey(pathKey);
  if (key.isEmpty() || !package)
    return;

  std::lock_guard<std::mutex> lock(mutex_);

  if (auto existing = byPath_.find(key); existing != byPath_.end())
    removeEntryLocked(existing.value());

  if (plateResultKey >= 0)
  {
    if (auto oldPlatePath = pathByPlateKey_.find(plateResultKey); oldPlatePath != pathByPlateKey_.end())
    {
      const QString stalePath = oldPlatePath.value();
      pathByPlateKey_.erase(oldPlatePath);
      if (stalePath != key)
      {
        if (auto staleIt = byPath_.find(stalePath); staleIt != byPath_.end())
          removeEntryLocked(staleIt.value());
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
    pathByPlateKey_.insert(plateResultKey, key);
  totalMemoryBytes_ += it->memoryBytes;

  evictIfNeededLocked();
}

PlatePreviewCache::LookupResult PlatePreviewCache::find(const QString &pathKey)
{
  const QString key = normalizePathKey(pathKey);
  if (key.isEmpty())
    return {};

  std::lock_guard<std::mutex> lock(mutex_);
  auto it = byPath_.find(key);
  if (it == byPath_.end())
  {
    ++missCount_;
    return {};
  }

  // Validate disk backing file size/mtime so an external rewrite or post-processor
  // mutation invalidates the cached package automatically.
  const Entry &existing = *it.value();
  if (existing.sourceFileSize >= 0)
  {
    const QFileInfo fi(pathKey);
    if (!fi.exists()
        || fi.size() != existing.sourceFileSize
        || fi.lastModified().toMSecsSinceEpoch() != existing.sourceFileMtimeMs)
    {
      removeEntryLocked(it.value());
      ++missCount_;
      return {};
    }
  }

  ++hitCount_;
  lru_.splice(lru_.begin(), lru_, it.value());
  LookupResult res;
  res.package = it.value()->package;
  res.sourceIndex = it.value()->sourceIndex ? it.value()->sourceIndex : it.value()->package->sourceIndex;
  return res;
}

void PlatePreviewCache::attachSourceIndex(const QString &pathKey,
                                          std::shared_ptr<const PreviewSourceIndex> sourceIndex)
{
  const QString key = normalizePathKey(pathKey);
  if (key.isEmpty() || !sourceIndex)
    return;

  std::lock_guard<std::mutex> lock(mutex_);
  auto it = byPath_.find(key);
  if (it == byPath_.end())
    return;

  Entry &entry = *it.value();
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
  if (auto it = byPath_.find(key); it != byPath_.end())
    removeEntryLocked(it.value());
}

void PlatePreviewCache::removeByPlateKey(int plateResultKey)
{
  if (plateResultKey < 0)
    return;
  std::lock_guard<std::mutex> lock(mutex_);
  auto pkIt = pathByPlateKey_.find(plateResultKey);
  if (pkIt == pathByPlateKey_.end())
    return;
  const QString key = pkIt.value();
  pathByPlateKey_.erase(pkIt);
  if (auto it = byPath_.find(key); it != byPath_.end())
    removeEntryLocked(it.value());
}

void PlatePreviewCache::clear()
{
  std::lock_guard<std::mutex> lock(mutex_);
  lru_.clear();
  byPath_.clear();
  pathByPlateKey_.clear();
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
  {
    auto pkIt = pathByPlateKey_.find(it->plateResultKey);
    if (pkIt != pathByPlateKey_.end() && pkIt.value() == it->key)
      pathByPlateKey_.erase(pkIt);
  }
  byPath_.remove(it->key);
  lru_.erase(it);
}

} // namespace OWzx
