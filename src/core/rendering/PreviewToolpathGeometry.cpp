#include <stdexcept>
#include <type_traits>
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
  return seg.drawsBead();
}

bool previewSegmentIsLine(const PreviewSegment &seg)
{
  return seg.drawsLine();
}

bool previewSegmentIsMarker(const PreviewSegment &seg)
{
  return seg.kind == PreviewKindRetract || seg.kind == PreviewKindUnretract
      || seg.kind == PreviewKindSeam || seg.kind == PreviewKindToolChange;
}

const PreviewSegment *previewCapSegment(const PreviewRenderPackage &pkg, int moveEnd)
{
  if (moveEnd <= 0 || moveEnd >= pkg.moveCount)
    return nullptr;
  const int move = moveEnd - 1;
  const auto &segments = pkg.segments;
  if (size_t(move) < segments.size() && segments[size_t(move)].move == move)
    return &segments[size_t(move)];
  const auto it = std::lower_bound(segments.begin(), segments.end(), move,
      [](const PreviewSegment &s, int index) { return s.move < index; });
  return it != segments.end() && it->move == move ? &*it : nullptr;
}

bool previewCapVisible(const PreviewPayloadSnapshot &snapshot, int moveEnd,
                       int layerLow, int layerHigh, const QVector<bool> &roleVisibility)
{
  const auto *s = snapshot.package ? previewCapSegment(*snapshot.package, moveEnd) : nullptr;
  if (!s || !previewSegmentIsExtrusion(*s) || s->layer < layerLow || s->layer > layerHigh
      || !roleVisibility.value(s->role, true))
    return false;
  const auto &vs = snapshot.viewState;
  return vs.viewMode != PreviewVT_Filament || s->extruder_id < 0
      || s->extruder_id >= PreviewViewState::kToolCount
      || vs.toolColors()[size_t(s->extruder_id)][3] > 0.5f;
}

namespace
{

// Upstream Color is RGB8. Keep the literal as an integer-valued float,
// never a float bit cast (NaNs and subnormals are not portable attributes).
int packRgb24(float r, float g, float b)
{
  const auto channel = [](float v) { return int(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); };
  return (channel(r) << 16) | (channel(g) << 8) | channel(b);
}

// Resolve once per tool/layer run. Only immutable events are baked into
// the stream. Tool references remain live when the project palette changes.
class ColorPrintResolver
{
public:
  explicit ColorPrintResolver(const PreviewRenderPackage *pkg)
      : package_(pkg && pkg->hasColorPrintBands() ? pkg : nullptr) {}

  float resolve(const PreviewSegment &segment)
  {
    const int tool = segment.extruder_id;
    if (!package_ || tool < 0 || tool >= PreviewViewState::kToolCount)
      return float(tool);
    Entry &entry = last_[size_t(tool)];
    if (entry.layer != segment.layer)
    {
      entry.layer = segment.layer;
      const int band = package_->colorPrintBandIdFor(segment.layer, tool);
      if (band < package_->colorPrintExtruderCount)
        entry.code = float(band < 0 ? tool : band);
      else
      {
        // Includes the actual gray band at count - 1, even for one event.
        const auto color = package_->colorPrintBandColor(band, {});
        entry.code = -float(1 + packRgb24(color.r, color.g, color.b));
      }
    }
    return entry.code;
  }

private:
  struct Entry { int layer = -1; float code = 0.f; };
  std::array<Entry, PreviewViewState::kToolCount> last_;
  const PreviewRenderPackage *package_;
};

struct UploadWriter : PreviewUploadStream {
  char *destination = nullptr;
  quint32 capacity = 0;
  quint32 used = 0;

  void prepare(const PreviewUploadTarget &target, size_t n, size_t stride)
  {
    if (target.data && target.capacity) {
      destination = target.data.get();
      capacity = target.capacity;
    } else if (n <= std::numeric_limits<quint32>::max() / stride) {
      bytes.reserve(qsizetype(n * stride));
    }
  }

  void finish()
  {
    if (destination && used) {
      if (used == capacity)
        writtenDirectly = true;
      else
        bytes = QByteArray(destination, used); // overestimated count
    }
  }

  template<class T>
  void append(const T &instance, int move)
  {
    static_assert(std::is_trivially_copyable_v<T>);
    if (used > std::numeric_limits<quint32>::max() - sizeof(T))
      throw std::length_error("Preview stream exceeds QRhi buffer capacity");
    int layer = int(std::max(0.f, instance.layer));
    if (layers.empty() || layers.back().layer != layer)
      layers.push_back({layer, count, 0, move});
    auto &run = layers.back();
    if (run.moveBase >= 0)
      run.moveBase = std::min(run.moveBase, move < 0 ? -1 : move - int(run.instanceCount));
    ++run.instanceCount;
    ++count;
    if (destination && used + sizeof(T) > capacity) {
      // A stale or synthetic count must never write past a supplied span.
      bytes = QByteArray(destination, used);
      destination = nullptr;
    }
    if (destination)
      std::memcpy(destination + used, &instance, sizeof(T));
    else
      bytes.append(reinterpret_cast<const char *>(&instance), sizeof(T));
    used += sizeof(T);
  }
};
struct UploadWriters { UploadWriter extrusions, lines, markers; };

template<class Output = BuiltPreviewInstances>
Output buildInstances(QSpan<const PreviewSegment> segments, const PreviewRenderPackage *pkg,
                      const std::atomic_bool *cancelled = nullptr,
                      const PreviewUploadTargets &targets = {})
{
  ColorPrintResolver colorPrint(pkg);
  const bool stealth = pkg && !pkg->layerTimesStealth.isEmpty();
  Output out;
  if constexpr (std::is_same_v<Output, UploadWriters>) {
    if (cancelled->load(std::memory_order_relaxed))
      return {};
    // The parser already counted each kind. These are upper bounds because
    // degenerate segments are omitted. Never infer counts from file size.
    const auto count = [&](int kind) { return size_t(std::max(0, pkg->kindCounts[kind])); };
    const auto prepare = [&](UploadWriter &stream, const PreviewUploadTarget &target, size_t n, size_t stride) {
      stream.prepare(target, n <= size_t(segments.size()) ? n : 0, stride);
    };
    prepare(out.extrusions, targets.extrusions, count(PreviewKindExtrude), sizeof(GpuToolpathInstance));
    prepare(out.lines, targets.lines, count(PreviewKindTravel) + count(PreviewKindWipe), sizeof(GpuPreviewLineInstance));
    prepare(out.markers, targets.markers, count(PreviewKindRetract) + count(PreviewKindUnretract)
            + count(PreviewKindSeam) + count(PreviewKindToolChange), sizeof(GpuPreviewMarkerInstance));
  } else {
    out.extrusions.reserve(segments.size());
    out.lines.reserve(segments.size() / 4);
    out.markers.reserve(segments.size() / 16);
  }
  const auto emitInstance = [](auto &stream, const auto &instance, int move) {
    if constexpr (std::is_same_v<Output, UploadWriters>)
      stream.append(instance, move);
    else
      stream.push_back(instance);
  };
  size_t index = 0;

  for (const PreviewSegment &seg : segments)
  {
    if (cancelled && !(index++ & 4095) && cancelled->load(std::memory_order_relaxed))
      return {};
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
      inst.layerTime = pkg ? pkg->normalLayerTime(seg.layer) : 0.f;
      inst.acceleration = seg.acceleration;
      inst.volumetricRate = seg.volumetric_rate;
      inst.jerk = seg.jerk;
      inst.pressureAdvance = seg.pressure_advance;
      inst.actualSpeed = seg.actual_speed;
      inst.actualFlow = seg.actual_flow;
      inst.colorPrint = colorPrint.resolve(seg);
      if (stealth)
        inst.layerTimeStealth = pkg->layerTimesStealth.at(
            qBound(0, seg.layer, int(pkg->layerTimesStealth.size()) - 1));
      emitInstance(out.extrusions, inst, seg.move);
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
      const float *color = PreviewStyle::kindBaseColor(seg.kind);
      m.baseR = color[0];
      m.baseG = color[1];
      m.baseB = color[2];
      m.layer = float(seg.layer);
      m.move = float(seg.move);
      m.kind = float(seg.kind);
      m.extruderId = float(seg.extruder_id);
      emitInstance(out.markers, m, seg.move);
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
      l.feedrate = seg.feedrate;
      l.actualSpeed = seg.actual_speed;
      l.acceleration = seg.acceleration;
      l.jerk = seg.jerk;
      l.role = float(seg.role);
      if (seg.kind == PreviewKindTravel)
        l.colorPrint = colorPrint.resolve(seg);
      l.layer = float(seg.layer);
      l.move = float(seg.move);
      emitInstance(out.lines, l, seg.move);
    }
    // Everything else (zero-length travels, no-op kinds) drops: it drew an
    // invisible degenerate line before and stays invisible now.
  }
  return out;
}

} // namespace

PreviewUpload buildPreviewUpload(const PreviewRenderPackage &pkg, const std::atomic_bool &cancelled,
                                 const PreviewUploadTargets &targets)
{
  auto data = buildInstances<UploadWriters>(pkg.segments, &pkg, &cancelled, targets);
  data.extrusions.finish();
  data.lines.finish();
  data.markers.finish();
  return {std::move(data.extrusions), std::move(data.lines), std::move(data.markers)};
}

BuiltPreviewInstances buildGpuPreviewInstances(const PreviewRenderPackage &pkg)
{
  return buildInstances(pkg.segments, &pkg);
}

BuiltPreviewInstances buildGpuPreviewInstances(const std::vector<PreviewSegment> &segments)
{
  return buildInstances(segments, nullptr);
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
    const std::vector<PreviewLayerRange> &table, int layerLow, int layerHigh, int moveEnd)
{
  std::vector<PreviewInstanceDrawRange> ranges;
  if (moveEnd <= 0 || layerLow > layerHigh)
    return ranges;

  // The upload writer emits consecutive instance runs even for interleaved
  // layers. Preserve submission order and merge only adjacent visible spans.
  // Sparse streams may overdraw within the cursor layer. The shader keeps
  // the exact per-move predicate, including duplicate move IDs.
  for (const auto &run : table)
  {
    if (run.layer < layerLow || run.layer > layerHigh || run.moveBase >= moveEnd)
      continue;
    const auto count = run.moveBase < 0 ? run.instanceCount
        : std::min(run.instanceCount, std::uint32_t(moveEnd - run.moveBase));
    if (!count)
      continue;
    if (!ranges.empty() && ranges.back().firstInstance + ranges.back().instanceCount == run.firstInstance)
      ranges.back().instanceCount += count;
    else
      ranges.push_back({run.firstInstance, count});
  }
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
                    const QVector<bool> &roleVisibility, int targetHeightPx)
{
  // The tool palette follows this std140 prefix in every preview shader.
  struct Header
  {
    float rangeParams[4];
    float valueParams[4];
    float miscParams[4];
    float roleColors[PreviewStyle::kRoleCount][4];
    float rangeColors[PreviewStyle::kRangeColorCount][4];
    float extraParams[4];
    float lineColors[2][4];
  } ubo{};
  static_assert(sizeof(Header) == 576);
  static_assert(sizeof(Header) + sizeof(PreviewViewState::ToolColors) == kPreviewUboBytes);

  const int layerLow = std::min(layerMin, layerMax);
  const int layerHigh = std::max(layerMin, layerMax);
  const bool isScrubbed = !vs.fullColor && vs.topLayerOnly
      && moveEnd >= 0 && moveEnd < vs.moveCount;

  ubo.rangeParams[0] = float(layerLow);
  ubo.rangeParams[1] = float(layerHigh);
  ubo.rangeParams[2] = float(moveEnd);
  ubo.rangeParams[3] = float(vs.viewMode);

  ubo.valueParams[0] = (vs.minValue < FLT_MAX * 0.5f) ? vs.minValue : 0.0f;
  ubo.valueParams[1] = (vs.maxValue > -FLT_MAX * 0.5f) ? vs.maxValue : 0.0f;
  ubo.valueParams[2] = vs.topLayerOnly ? 1.0f : 0.0f;
  ubo.valueParams[3] = vs.dimPreviousLayers ? 1.0f : 0.0f;

  ubo.miscParams[0] = float(vs.currentTopLayer);
  ubo.miscParams[1] = vs.fullColor ? 1.0f : 0.0f;
  ubo.miscParams[2] = isScrubbed ? 1.0f : 0.0f;
  ubo.miscParams[3] = float(previewKindVisibilityMask(vs));

  for (int r = 0; r < PreviewStyle::kRoleCount; ++r)
  {
    ubo.roleColors[r][0] = PreviewStyle::kRoleColors[r][0];
    ubo.roleColors[r][1] = PreviewStyle::kRoleColors[r][1];
    ubo.roleColors[r][2] = PreviewStyle::kRoleColors[r][2];
    ubo.roleColors[r][3] = (r < roleVisibility.size())
        ? (roleVisibility[r] ? 1.0f : 0.0f)
        : 1.0f;
  }
  for (int k = 0; k < PreviewStyle::kRangeColorCount; ++k)
  {
    ubo.rangeColors[k][0] = PreviewStyle::kRangeColors[k][0];
    ubo.rangeColors[k][1] = PreviewStyle::kRangeColors[k][1];
    ubo.rangeColors[k][2] = PreviewStyle::kRangeColors[k][2];
    ubo.rangeColors[k][3] = 1.0f;
  }
  ubo.extraParams[0] = vs.stealthTime ? 1.0f : 0.0f;
  ubo.extraParams[1] = float(targetHeightPx);
  std::copy_n(PreviewStyle::kTravelColor, 3, ubo.lineColors[0]);
  std::copy_n(PreviewStyle::kWipeColor, 3, ubo.lineColors[1]);
  std::memcpy(dstBytes, &ubo, sizeof(ubo));
  const auto &colors = vs.toolColors();
  std::memcpy(dstBytes + sizeof(ubo), colors.data(), sizeof(colors));
}

} // namespace OWzx
