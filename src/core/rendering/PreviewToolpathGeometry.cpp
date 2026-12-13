// Core 3D G-code preview toolpath geometry (batch 3A).
// Pure data transforms consumed by RhiViewportRenderer's GCodeToolpathPass
// and unit-tested in PreviewToolpathGeometryTests. Upstream anchors:
//   * stadium bead + z grounding: libvgcode ViewerImpl.cpp
//     extract_pos_and_or_hwa ("push down extrusion vertices by half height")
//     and SegmentTemplate/Shaders.hpp segment vertex stage,
//   * marker diamond: libvgcode OptionTemplate::init (init(16) at
//     ViewerImpl.cpp:887) + Options_Vertex_Shader scaling,
//   * UBO semantics: the Qt PreviewBlock layout shared by every preview
//     shader (gcode_instanced / gcode_lines / gcode_markers).

#include "core/rendering/PreviewToolpathGeometry.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <numeric>

namespace OWzx
{

namespace
{

// Flat-top half extent of the stadium cross-section, in the [-1, 1] side
// range. Upstream's stadium flat width is (width - height) of a full width;
// for the typical ~0.42/0.2 mm bead that is +-0.52 of the half width -- the
// 0.55 below keeps the template static while matching that proportion.
constexpr float kStadiumFlatHalf = 0.55f;
// Flank normal slope: 45-degree rounded flank interpolation.
constexpr float kFlankNx = 0.70710678f;

constexpr float kSqrtHalf = 0.70710678f;

// One cross-section ring point (side, up in [0,1], normal in the ring plane).
struct RingPoint
{
  float side;
  float up;
  float nSide;
  float nUp;
};

// 8-point rounded-stadium ring: flat top, rounded upper-right / right /
// lower-right flanks, flat bottom, mirrored left flank. CCW around the tube.
constexpr std::array<RingPoint, 8> kStadiumRing{{
    { kStadiumFlatHalf, 1.00f,  0.0f,      1.0f      }, // top-right corner
    { 1.00f,            0.75f,  kFlankNx,  kFlankNx  }, // upper-right flank
    { 1.00f,            0.25f,  kFlankNx, -kFlankNx  }, // lower-right flank
    { kStadiumFlatHalf, 0.00f,  0.0f,     -1.0f      }, // bottom-right corner
    {-kStadiumFlatHalf, 0.00f,  0.0f,     -1.0f      }, // bottom-left corner
    {-1.00f,            0.25f, -kFlankNx, -kFlankNx  }, // lower-left flank
    {-1.00f,            0.75f, -kFlankNx,  kFlankNx  }, // upper-left flank
    {-kStadiumFlatHalf, 1.00f,  0.0f,      1.0f      }, // top-left corner
}};

void appendStadiumRing(std::array<PreviewTemplateVertex, 18> &verts, int ringBase, float t)
{
  for (int i = 0; i < 8; ++i)
  {
    PreviewTemplateVertex &v = verts[size_t(ringBase + i)];
    v.px = t;
    v.py = kStadiumRing[size_t(i)].side;
    v.pz = kStadiumRing[size_t(i)].up;
    // Body normal encoding: (nSide, nUp, 0) in the (perp, up, forward) tube
    // frame -- the zero z channel is what separates body vertices from the
    // cap vertices (which carry (0, 0, +-1)), so the shader branch on
    // |normal.z| can never misroute a flat-top/bottom ring point.
    v.nx = kStadiumRing[size_t(i)].nSide;
    v.ny = kStadiumRing[size_t(i)].nUp;
    v.nz = 0.f;
  }
}

} // namespace

const std::array<PreviewTemplateVertex, 18> &stadiumTemplateVertices()
{
  // Layout: 0..7 start ring (t=0), 8..15 end ring (t=1),
  // 16 start cap center, 17 end cap center.
  static const std::array<PreviewTemplateVertex, 18> kVerts = [] {
    std::array<PreviewTemplateVertex, 18> v{};
    appendStadiumRing(v, 0, 0.f);
    appendStadiumRing(v, 8, 1.f);
    PreviewTemplateVertex &startCenter = v[16];
    startCenter = PreviewTemplateVertex{0.f, 0.f, 0.5f, 0.f, 0.f, -1.f};
    PreviewTemplateVertex &endCenter = v[17];
    endCenter = PreviewTemplateVertex{1.f, 0.f, 0.5f, 0.f, 0.f, 1.f};
    return v;
  }();
  return kVerts;
}

const std::array<std::uint16_t, 96> &stadiumTemplateIndices()
{
  // 8 body quads (ring i -> ring i+1, start ring -> end ring) plus the two
  // 8-triangle cap fans. Winding is irrelevant (the lit preview pipelines
  // disable culling and flip normals toward the viewer).
  static const std::array<std::uint16_t, 96> kIndices = [] {
    std::array<std::uint16_t, 96> idx{};
    size_t n = 0;
    for (int i = 0; i < 8; ++i)
    {
      const int j = (i + 1) % 8;
      const std::uint16_t s0 = std::uint16_t(i);
      const std::uint16_t s1 = std::uint16_t(j);
      const std::uint16_t e0 = std::uint16_t(8 + i);
      const std::uint16_t e1 = std::uint16_t(8 + j);
      idx[n++] = s0; idx[n++] = s1; idx[n++] = e1;
      idx[n++] = s0; idx[n++] = e1; idx[n++] = e0;
    }
    for (int i = 0; i < 8; ++i)
    {
      const int j = (i + 1) % 8;
      idx[n++] = 16; idx[n++] = std::uint16_t(j); idx[n++] = std::uint16_t(i);
      idx[n++] = 17; idx[n++] = std::uint16_t(8 + i); idx[n++] = std::uint16_t(8 + j);
    }
    return idx;
  }();
  return kIndices;
}

const std::array<PreviewTemplateVertex, 8> &markerTemplateVertices()
{
  // Upstream OptionTemplate geometry at resolution 6: double cone with unit
  // radius ring at y=0 and apexes at y=+-0.5; ring normals point outward
  // radially, apex normals straight up/down.
  static const std::array<PreviewTemplateVertex, 8> kVerts = [] {
    std::array<PreviewTemplateVertex, 8> v{};
    const float step = 6.28318530718f / 6.f;
    for (int i = 0; i < 6; ++i)
    {
      const float angle = float(i) * step;
      const float cx = 0.5f * std::cos(angle);
      const float cz = 0.5f * std::sin(angle);
      PreviewTemplateVertex &p = v[size_t(1 + i)];
      p.px = cx;
      p.py = 0.f;
      p.pz = cz;
      const float len = std::sqrt(cx * cx + cz * cz);
      p.nx = len > 1e-6f ? cx / len : 1.f;
      p.ny = 0.f;
      p.nz = len > 1e-6f ? cz / len : 0.f;
    }
    v[0] = PreviewTemplateVertex{0.f,  0.5f, 0.f, 0.f,  1.f, 0.f}; // top apex
    v[7] = PreviewTemplateVertex{0.f, -0.5f, 0.f, 0.f, -1.f, 0.f}; // bottom apex
    return v;
  }();
  return kVerts;
}

const std::array<std::uint16_t, 36> &markerTemplateIndices()
{
  static const std::array<std::uint16_t, 36> kIndices = [] {
    std::array<std::uint16_t, 36> idx{};
    size_t n = 0;
    for (int i = 0; i < 6; ++i)
    {
      const int j = (i + 1) % 6;
      idx[n++] = 0; idx[n++] = std::uint16_t(1 + i); idx[n++] = std::uint16_t(1 + j);
      idx[n++] = 7; idx[n++] = std::uint16_t(1 + j); idx[n++] = std::uint16_t(1 + i);
    }
    return idx;
  }();
  return kIndices;
}

const std::array<float, 2> &previewLineTemplateT()
{
  static const std::array<float, 2> kT = {{0.f, 1.f}};
  return kT;
}

bool previewSegmentIsExtrusion(const PreviewSegment &seg)
{
  const float dx = seg.x2 - seg.x1;
  const float dy = seg.y2 - seg.y1;
  const float dz = seg.z2 - seg.z1;
  const float lengthSq = dx * dx + dy * dy + dz * dz;
  return seg.kind == PreviewKindExtrude
      && lengthSq > 1e-9f && seg.width > 0.01f && seg.height > 0.005f;
}

bool previewSegmentIsLine(const PreviewSegment &seg)
{
  if (previewSegmentIsExtrusion(seg))
    return false;
  if (seg.kind != PreviewKindTravel && seg.kind != PreviewKindWipe)
    return false;
  const float dx = seg.x2 - seg.x1;
  const float dy = seg.y2 - seg.y1;
  const float dz = seg.z2 - seg.z1;
  return dx * dx + dy * dy + dz * dz > 1e-9f;
}

bool previewSegmentIsMarker(const PreviewSegment &seg)
{
  return seg.kind == PreviewKindRetract || seg.kind == PreviewKindUnretract
      || seg.kind == PreviewKindSeam || seg.kind == PreviewKindToolChange;
}

BuiltPreviewInstances buildGpuPreviewInstances(
    const PreviewRenderPackage &pkg)
{
  BuiltPreviewInstances out = buildGpuPreviewInstances(pkg.segments);
  const bool bands = pkg.hasColorPrintBands();
  const bool stealth = !pkg.layerTimesStealth.isEmpty();
  if (!bands && !stealth)
    return out;
  for (GpuToolpathInstance &inst : out.extrusions)
  {
    if (bands)
    {
      const int layer = int(inst.layer + 0.5f);
      const int extruder = int(inst.extruderId + 0.5f);
      inst.reserved0 = float(pkg.colorPrintBandIdFor(layer, extruder));
    }
    if (stealth)
    {
      const int layer = qBound(0, int(inst.layer + 0.5f), pkg.layerTimesStealth.size() - 1);
      inst.reserved1 = pkg.layerTimesStealth[layer];
    }
  }
  return out;
}

BuiltPreviewInstances buildGpuPreviewInstances(
    const std::vector<PreviewSegment> &segments)
{
  BuiltPreviewInstances out;
  out.extrusions.reserve(segments.size());
  out.lines.reserve(segments.size() / 4);
  out.markers.reserve(segments.size() / 16);

  for (const PreviewSegment &seg : segments)
  {
    if (previewSegmentIsExtrusion(seg))
    {
      GpuToolpathInstance inst;
      inst.x1 = seg.x1;
      inst.y1 = seg.z1;   // g-code z -> scene y (layer top)
      inst.z1 = -seg.y1;  // AXES-ROT: g-code depth negates
      inst.width = seg.width;
      inst.x2 = seg.x2;
      inst.y2 = seg.z2;
      inst.z2 = -seg.y2;
      inst.height = seg.height;
      inst.layer = float(seg.layer);
      inst.move = float(seg.move);
      inst.role = float(seg.role);
      inst.extruderId = float(seg.extruder_id);
      inst.feedrate = seg.feedrate;
      inst.fanSpeed = seg.fan_speed;
      inst.temperature = seg.temperature;
      inst.layerTime = seg.layer_time;
      inst.acceleration = seg.acceleration;
      inst.volumetricRate = seg.volumetric_rate;
      inst.jerk = seg.jerk;
      inst.pressureAdvance = seg.pressure_advance;
      inst.actualSpeed = seg.actual_speed;
      inst.actualFlow = seg.actual_flow;
      out.extrusions.push_back(inst);
      continue;
    }

    if (previewSegmentIsMarker(seg))
    {
      GpuPreviewMarkerInstance m;
      m.x = seg.x1;
      // Upstream centers the diamond in the layer: offset = z - height/2
      // (Options_Vertex_Shader "position - (0,0,0.5*height)"). The marker
      // tick base sits at the layer top, so the center lands mid-layer.
      m.sizeH = std::max(seg.height * kPreviewMarkerScaling, kPreviewMarkerMinSizeMm);
      m.y = seg.z1 - kPreviewBeadGrounding * m.sizeH;
      m.z = -seg.y1;
      m.sizeW = std::max(seg.width * kPreviewMarkerScaling, kPreviewMarkerMinSizeMm);
      m.baseR = seg.baseR;
      m.baseG = seg.baseG;
      m.baseB = seg.baseB;
      m.layer = float(seg.layer);
      m.move = float(seg.move);
      m.kind = float(seg.kind);
      m.extruderId = float(seg.extruder_id);
      out.markers.push_back(m);
      continue;
    }

    if (previewSegmentIsLine(seg))
    {
      GpuPreviewLineInstance l;
      l.x1 = seg.x1;
      l.y1 = seg.z1;
      l.z1 = -seg.y1;
      l.kind = float(seg.kind);
      l.x2 = seg.x2;
      l.y2 = seg.z2;
      l.z2 = -seg.y2;
      l.extruderId = float(seg.extruder_id);
      l.baseR = seg.baseR;
      l.baseG = seg.baseG;
      l.baseB = seg.baseB;
      l.role = float(seg.role);
      l.layer = float(seg.layer);
      l.move = float(seg.move);
      out.lines.push_back(l);
    }
    // Everything else (zero-length travels, no-op kinds) drops: it drew an
    // invisible degenerate line before and stays invisible now.
  }
  return out;
}

std::vector<PreviewLayerRange> buildPreviewLayerRanges(
    const std::uint32_t *layers, std::size_t count)
{
  std::vector<PreviewLayerRange> runs;
  if (layers == nullptr || count == 0)
    return runs;
  runs.reserve(64);
  std::uint32_t currentLayer = layers[0];
  PreviewLayerRange run;
  run.layer = int(layers[0]);
  run.firstInstance = 0;
  run.instanceCount = 1;
  for (std::size_t i = 1; i < count; ++i)
  {
    if (layers[i] == currentLayer)
    {
      ++run.instanceCount;
      continue;
    }
    runs.push_back(run);
    currentLayer = layers[i];
    run = PreviewLayerRange{int(layers[i]), std::uint32_t(i), 1};
  }
  runs.push_back(run);
  return runs;
}

std::vector<PreviewLayerRange> buildPreviewLayerRanges(
    const std::vector<std::uint32_t> &layers)
{
  return buildPreviewLayerRanges(layers.data(), layers.size());
}

std::vector<PreviewLayerRange> buildPreviewLayerRanges(
    const std::vector<GpuToolpathInstance> &instances)
{
  std::vector<std::uint32_t> layers(instances.size());
  std::transform(instances.cbegin(), instances.cend(), layers.begin(),
                 [](const GpuToolpathInstance &inst) {
                   return std::uint32_t(std::max(0.f, inst.layer));
                 });
  return buildPreviewLayerRanges(layers.data(), layers.size());
}

std::vector<PreviewLayerRange> buildPreviewLayerRanges(
    const std::vector<GpuPreviewLineInstance> &instances)
{
  std::vector<std::uint32_t> layers(instances.size());
  std::transform(instances.cbegin(), instances.cend(), layers.begin(),
                 [](const GpuPreviewLineInstance &inst) {
                   return std::uint32_t(std::max(0.f, inst.layer));
                 });
  return buildPreviewLayerRanges(layers.data(), layers.size());
}

std::vector<PreviewLayerRange> buildPreviewLayerRanges(
    const std::vector<GpuPreviewMarkerInstance> &instances)
{
  std::vector<std::uint32_t> layers(instances.size());
  std::transform(instances.cbegin(), instances.cend(), layers.begin(),
                 [](const GpuPreviewMarkerInstance &inst) {
                   return std::uint32_t(std::max(0.f, inst.layer));
                 });
  return buildPreviewLayerRanges(layers.data(), layers.size());
}

std::vector<PreviewInstanceDrawRange> queryPreviewInstanceDrawRanges(
    const std::vector<PreviewLayerRange> &table, int layerLow, int layerHigh)
{
  std::vector<PreviewInstanceDrawRange> ranges;
  if (table.empty() || layerLow > layerHigh)
    return ranges;

  std::vector<const PreviewLayerRange *> visible;
  visible.reserve(table.size());
  for (const PreviewLayerRange &run : table)
  {
    if (run.layer >= layerLow && run.layer <= layerHigh)
      visible.push_back(&run);
  }
  if (visible.empty())
    return ranges;

  // Sort by instance start so memory-contiguous runs merge into one exact
  // [firstInstance, instanceCount] sub-range (the monotonic emission case);
  // fragmented layouts draw a handful of exact ranges instead.
  std::sort(visible.begin(), visible.end(),
            [](const PreviewLayerRange *a, const PreviewLayerRange *b) {
              return a->firstInstance < b->firstInstance;
            });

  PreviewInstanceDrawRange current{visible.front()->firstInstance,
                                   visible.front()->instanceCount};
  for (size_t i = 1; i < visible.size(); ++i)
  {
    const PreviewLayerRange *run = visible[i];
    if (run->firstInstance == current.firstInstance + current.instanceCount)
    {
      current.instanceCount += run->instanceCount;
      continue;
    }
    ranges.push_back(current);
    current = PreviewInstanceDrawRange{run->firstInstance, run->instanceCount};
  }
  ranges.push_back(current);
  return ranges;
}

std::uint32_t previewKindVisibilityMask(const PreviewViewState &vs)
{
  std::uint32_t mask = 0;
  if (vs.showTravelMoves)   mask |= 1u << 0;
  if (vs.showRetractMoves)  mask |= 1u << 1;
  if (vs.showUnretractMoves) mask |= 1u << 2;
  if (vs.showWipeMoves)     mask |= 1u << 3;
  if (vs.showSeamMarks)     mask |= 1u << 4;
  if (vs.showToolChanges)   mask |= 1u << 5;
  return mask;
}

void fillPreviewUbo(char *dstBytes, const PreviewViewState &vs,
                    int layerMin, int layerMax, int moveEnd,
                    const QVector<bool> &roleVisibility)
{
  // Layout must stay in lock-step with the PreviewBlock declaration in
  // gcode_instanced.vert / gcode_lines.vert / gcode_markers.vert:
  //   rangeParams, valueParams, miscParams, roleColors[20], rangeColors[10],
  //   extruderColors[16], extraParams, colorPrintBands[24] -- all vec4,
  //   std140, 1184 bytes total. gcode_lines.vert / gcode_markers.vert only
  //   declare the head (through extruderColors); the ColorPrint tail is
  //   gcode_instanced-only and appended so the shared head bytes never move.
  struct PreviewUboCpu
  {
    float rangeParams[4];
    float valueParams[4];
    float miscParams[4];
    float roleColors[20][4];
    float rangeColors[10][4];
    float extruderColors[16][4];
    float extraParams[4];
    float colorPrintBands[24][4];
  };
  static_assert(sizeof(PreviewUboCpu) == 1184, "Preview UBO payload drifted");
  static_assert(kPreviewUboBytes >= sizeof(PreviewUboCpu),
                "UBO bytes must cover the payload");

  std::array<char, kPreviewUboBytes> raw{};
  auto *ubo = reinterpret_cast<PreviewUboCpu *>(raw.data());

  const int layerLow = std::min(layerMin, layerMax);
  const int layerHigh = std::max(layerMin, layerMax);
  const bool isScrubbed = !vs.fullColor && vs.topLayerOnly
      && moveEnd >= 0 && moveEnd < vs.moveCount;

  ubo->rangeParams[0] = float(layerLow);
  ubo->rangeParams[1] = float(layerHigh);
  ubo->rangeParams[2] = float(moveEnd);
  ubo->rangeParams[3] = float(vs.viewMode);

  ubo->valueParams[0] = (vs.minValue < FLT_MAX * 0.5f) ? vs.minValue : 0.0f;
  ubo->valueParams[1] = (vs.maxValue > -FLT_MAX * 0.5f) ? vs.maxValue : 0.0f;
  ubo->valueParams[2] = vs.topLayerOnly ? 1.0f : 0.0f;
  ubo->valueParams[3] = vs.dimPreviousLayers ? 1.0f : 0.0f;

  ubo->miscParams[0] = float(vs.currentTopLayer);
  ubo->miscParams[1] = vs.fullColor ? 1.0f : 0.0f;
  ubo->miscParams[2] = isScrubbed ? 1.0f : 0.0f;
  ubo->miscParams[3] = float(previewKindVisibilityMask(vs));

  for (int r = 0; r < PreviewStyle::kRoleCount; ++r)
  {
    ubo->roleColors[r][0] = PreviewStyle::kRoleColors[r][0];
    ubo->roleColors[r][1] = PreviewStyle::kRoleColors[r][1];
    ubo->roleColors[r][2] = PreviewStyle::kRoleColors[r][2];
    ubo->roleColors[r][3] = (r < roleVisibility.size())
        ? (roleVisibility[r] ? 1.0f : 0.0f)
        : 1.0f;
  }
  for (int k = 0; k < PreviewStyle::kRangeColorCount; ++k)
  {
    ubo->rangeColors[k][0] = PreviewStyle::kRangeColors[k][0];
    ubo->rangeColors[k][1] = PreviewStyle::kRangeColors[k][1];
    ubo->rangeColors[k][2] = PreviewStyle::kRangeColors[k][2];
    ubo->rangeColors[k][3] = 1.0f;
  }
  for (int e = 0; e < 16; ++e)
  {
    ubo->extruderColors[e][0] = vs.extruderColors[size_t(e)][0];
    ubo->extruderColors[e][1] = vs.extruderColors[size_t(e)][1];
    ubo->extruderColors[e][2] = vs.extruderColors[size_t(e)][2];
    ubo->extruderColors[e][3] = vs.extruderColors[size_t(e)][3];
  }

  ubo->extraParams[0] = vs.stealthTime ? 1.0f : 0.0f;
  ubo->extraParams[1] = float(vs.colorPrintBandBase);
  ubo->extraParams[2] = float(vs.colorPrintBandCount);
  ubo->extraParams[3] = vs.colorPrintBandCount > 0 ? 1.0f : 0.0f;
  for (int b = 0; b < 24; ++b)
  {
    ubo->colorPrintBands[b][0] = vs.colorPrintBands[size_t(b)][0];
    ubo->colorPrintBands[b][1] = vs.colorPrintBands[size_t(b)][1];
    ubo->colorPrintBands[b][2] = vs.colorPrintBands[size_t(b)][2];
    ubo->colorPrintBands[b][3] = vs.colorPrintBands[size_t(b)][3];
  }

  std::memcpy(dstBytes, raw.data(), kPreviewUboBytes);
}

} // namespace OWzx
