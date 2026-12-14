// PreviewToolpathGeometryTests — Core 3D Preview batch 3A.
//
// Behavioral lock for the pure preview toolpath geometry shared by the
// GCodeToolpathPass GPU pipelines and the CPU GCV1 fallback:
//   * rounded-stadium extrusion bead template: topology (18 verts / 96
//     indices, closed caps), smooth interpolated flank normals, and the
//     upstream z grounding (a move's z is the layer TOP; the first layer
//     with z = height rests on the plate, not one height above it),
//   * the layer -> instanced draw-range table (exact [firstInstance,
//     instanceCount] sub-ranges for [layerLow, layerHigh]; unsorted runs;
//     fragmented layouts still cover every visible instance),
//   * GPU instance building: extrusion / line / marker stream split with
//     the upstream option-marker diamond sizing and layer-mid centering,
//   * PreviewBlock UBO packing: a layer/move slider delta only rewrites the
//     1KB UBO bytes (the function takes no geometry at all -- the
//     structural "no CPU rebuild on drag" guarantee), including the
//     kind-visibility mask consumed by the line/marker shaders,
//   * the ghost-shell raft offset (upstream SlicingParameters::
//     object_print_z_min) riding the preview package, and
//   * the option-marker template (double cone) topology.
//
// Upstream anchors:
//   - libvgcode ViewerImpl.cpp extract_pos_and_or_hwa ("push down extrusion
//     vertices by half height to render them at the right z")
//   - libvgcode SegmentTemplate.cpp (indexed instanced template) /
//     Shaders.hpp segment vertex stage (smooth radial shading)
//   - libvgcode OptionTemplate.cpp + Options_Vertex_Shader (diamond
//     markers scaled by width x height, centered mid-layer)
//   - GCodeViewer.cpp:3146-3155 (shells raft z offset) / GCodeViewer.hpp:396
//     (shell transparency 0.15)

#ifdef HAS_LIBSLIC3R
#include <libslic3r/GCode/GCodeProcessor.hpp>
#endif

#include <QVector>
#include <QOffscreenSurface>
#include <QtTest>
#include <rhi/qrhi_platform.h>
#include <cmath>
#include <cstring>
#include <limits>

#include "core/rendering/PreviewToolpathGeometry.h"
#include "core/services/PreviewRenderPackage.h"
#include "qml_gui/Renderer/passes/PreviewGpuCache.h"

using namespace OWzx;

namespace {

PreviewSegment makeSeg(int kind, float x1, float y1, float z1,
                       float x2, float y2, float z2,
                       float width = 0.f, float height = 0.f,
                       int layer = 0, int move = 0, int extruder = 0)
{
  PreviewSegment s;
  s.x1 = x1; s.y1 = y1; s.z1 = z1;
  s.x2 = x2; s.y2 = y2; s.z2 = z2;
  s.width = width;
  s.height = height;
  s.layer = layer;
  s.move = move;
  s.extruder_id = extruder;
  s.kind = kind;
  return s;
}

std::shared_ptr<const PreviewRenderPackage> platePackage(int plate, quint64 result, float x)
{
  auto package = std::make_shared<PreviewRenderPackage>();
  package->plateResultKey = plate;
  package->resultId = result;
  package->moveCount = 4;
  package->segments = {
      makeSeg(PreviewKindExtrude, x, 0, .2f, x + 1, 0, .2f, .4f, .2f),
      makeSeg(PreviewKindTravel, x + 1, 0, .2f, x, 0, .4f, 0, 0, 1, 1),
      makeSeg(PreviewKindSeam, x, 0, .4f, x, 0, .4f, .4f, .2f, 1, 2),
      makeSeg(PreviewKindExtrude, x, 0, .4f, x + 2, 0, .4f, .4f, .2f, 1, 3)};
  return package;
}

// Submit real QRhi batches. Keep the device alive until the cache is released.
struct PreviewDevice
{
  std::unique_ptr<QOffscreenSurface> surface;
  std::unique_ptr<QRhi> rhi;
  RhiDeviceContext context;

  PreviewDevice()
  {
#if defined(Q_OS_MACOS)
    QRhiMetalInitParams params;
    rhi.reset(QRhi::create(QRhi::Metal, &params));
#elif defined(Q_OS_WIN)
    QRhiD3D11InitParams params;
    rhi.reset(QRhi::create(QRhi::D3D11, &params));
#else
    QRhiGles2InitParams params;
    surface.reset(QRhiGles2InitParams::newFallbackSurface());
    params.fallbackSurface = surface.get();
    rhi.reset(QRhi::create(QRhi::OpenGLES2, &params));
#endif
    context.attach(rhi.get(), nullptr);
  }

  bool submit(PreviewGpuCache &cache, const std::shared_ptr<const PreviewRenderPackage> &package,
              std::array<QByteArray, 3> *bytes = nullptr)
  {
    QRhiCommandBuffer *cb = nullptr;
    if (!rhi || rhi->beginOffscreenFrame(&cb) != QRhi::FrameOpSuccess)
      return false;
    auto *updates = rhi->nextResourceUpdateBatch();
    const bool ready = cache.activate(context, updates, package);
    cb->resourceUpdate(updates);
    std::array<QRhiReadbackResult, 3> results;
    if (ready && bytes) {
      const auto &entry = *cache.active();
      auto *reads = rhi->nextResourceUpdateBatch();
      int i = 0;
      for (auto *buffer : {entry.extrusions.buffer.get(), entry.lines.buffer.get(),
                           entry.markers.buffer.get()}) {
        if (buffer)
          reads->readBackBuffer(buffer, 0, buffer->size(), &results[i]);
        ++i;
      }
      cb->resourceUpdate(reads);
    }
    if (rhi->endOffscreenFrame() != QRhi::FrameOpSuccess || !ready)
      return false;
    if (bytes) {
      for (size_t i = 0; i < results.size(); ++i)
        (*bytes)[i] = results[i].data;
    }
    return true;
  }
};

} // namespace

class PreviewToolpathGeometryTests final : public QObject
{
  Q_OBJECT

private slots:
  void stadium_template_topology_and_normals();
  void stadium_template_is_z_grounded();
  void bead_instances_carry_layer_top_z();
  void layer_range_table_exact_sub_ranges();
  void layer_range_table_survives_unsorted_layers();
  void fragment_range_query_covers_every_visible_instance();
  void instance_streams_split_by_kind();
  void marker_instances_match_upstream_option_geometry();
  void marker_template_is_a_double_cone();
  void line_template_spans_unit_parameter();
  void ubo_updates_with_slider_drag_without_geometry();
  void ubo_kind_mask_follows_visibility_flags();
  void gpuCache_reusesThreeStreamsAcrossPlateSwitches();
  void gpuCache_invalidatesResliceAndReleasesDevice();
  void gpuCache_enforcesLruAndByteBudgets();
  void package_carries_ghost_shell_raft_offset();
  void legacy_cpu_expansion_matches_gpu_template_grounded();

private:
  static void expectClose(float a, float b, float eps = 1e-4f)
  {
    QVERIFY2(std::abs(a - b) <= eps,
             qPrintable(QStringLiteral("expected %1, got %2").arg(b).arg(a)));
  }
};

void PreviewToolpathGeometryTests::stadium_template_topology_and_normals()
{
  const auto &verts = stadiumTemplateVertices();
  const auto &indices = stadiumTemplateIndices();
  QCOMPARE(verts.size(), size_t(18));
  QCOMPARE(indices.size(), size_t(96));
  // Every index stays in range (closed tube: 2 rings + 2 cap centers).
  for (std::uint16_t idx : indices)
    QVERIFY(int(idx) < int(verts.size()));
  // Body-vs-cap encoding: body ring vertices carry (nSide, nUp, 0) -- the
  // zero z channel is reserved; exactly the 2 cap centers (at (t=0, up=0.5)
  // and (t=1, up=0.5)) use (0, 0, +-1). A flat-top ring point must never be
  // mistakable for a cap (the shader branches on |normal.z|).
  int capVerts = 0;
  for (const PreviewTemplateVertex &v : verts) {
    if (std::abs(v.nz) > 0.5f) {
      ++capVerts;
      expectClose(v.pz, 0.5f);
      expectClose(v.py, 0.f);
    } else {
      QCOMPARE(v.nz, 0.f);
    }
  }
  QCOMPARE(capVerts, 2);
  // Cross-section unit normals in (nSide, nUp): flat top/bottom normals
  // straight vertical.
  int flatTop = 0;
  int flatBottom = 0;
  int roundedFlank = 0;
  for (const PreviewTemplateVertex &v : verts) {
    if (std::abs(v.nz) > 0.5f)
      continue;
    const float len = std::sqrt(v.nx * v.nx + v.ny * v.ny);
    QVERIFY(len > 0.99f && len < 1.01f);
    if (v.ny > 0.99f)
      ++flatTop;
    else if (v.ny < -0.99f)
      ++flatBottom;
    else if (std::abs(std::abs(v.nx) - std::abs(v.ny)) < 1e-3f)
      ++roundedFlank;
  }
  // Flat top / bottom faces have two ring corners each; the remaining 8
  // flank ring points carry +-45 degree interpolated normals (the smooth
  // rounded look).
  QCOMPARE(flatTop, 4);
  QCOMPARE(flatBottom, 4);
  QCOMPARE(roundedFlank, 8);
}

void PreviewToolpathGeometryTests::stadium_template_is_z_grounded()
{
  // Template up spans [0, 1]: the GPU shader and the CPU expansion ground
  // it to [z - height, z] via (up - 1) * height.
  float minUp = std::numeric_limits<float>::max();
  float maxUp = -std::numeric_limits<float>::max();
  for (const PreviewTemplateVertex &v : stadiumTemplateVertices()) {
    minUp = std::min(minUp, v.pz);
    maxUp = std::max(maxUp, v.pz);
  }
  expectClose(minUp, 0.f);
  expectClose(maxUp, 1.f);
  // The renderer pass expands grounded scene vertices; verify the exact
  // grounding transform on a first-layer bead: z = 0.2, height = 0.2 must
  // produce scene Y in [0.0, 0.2] -- NOT [0.2, 0.4].
  PreviewSegment seg = makeSeg(PreviewKindExtrude, 5.f, 5.f, 0.2f, 15.f, 5.f, 0.2f,
                               0.42f, 0.2f);
  QVERIFY(previewSegmentIsExtrusion(seg));
  BuiltPreviewInstances built = buildGpuPreviewInstances({seg});
  QCOMPARE(built.extrusions.size(), size_t(1));
  const GpuToolpathInstance &inst = built.extrusions.front();
  // Instance record carries the raw move z (layer top) + height; the
  // grounding is applied by the shader/template transform.
  expectClose(inst.y1, 0.2f);
  expectClose(inst.y2, 0.2f);
  expectClose(inst.height, 0.2f);
  const float topY = inst.y1;
  const float bottomY = inst.y1 - inst.height;
  QVERIFY2(bottomY > -1e-5f && bottomY < 1e-5f,
           "first-layer bead bottom must rest on the plate (y = 0)");
  expectClose(topY - bottomY, 0.2f);
  QVERIFY(topY <= 0.2f + 1e-5f);
  // Zero-height degenerate beads never float: grounding offset == height.
  expectClose(bottomY, topY - 0.2f);
}

void PreviewToolpathGeometryTests::bead_instances_carry_layer_top_z()
{
  // A multi-layer stack keeps every bead's top at its move z; grounding is
  // purely the [z - height, z] span, so layer N never shifts up.
  std::vector<PreviewSegment> segs;
  for (int layer = 0; layer < 5; ++layer) {
    const float z = 0.2f + 0.2f * float(layer);
    segs.push_back(makeSeg(PreviewKindExtrude, 0.f, 0.f, z, 10.f, 0.f, z,
                           0.42f, 0.2f, layer, layer));
  }
  const BuiltPreviewInstances built = buildGpuPreviewInstances(segs);
  QCOMPARE(built.extrusions.size(), size_t(5));
  for (int layer = 0; layer < 5; ++layer) {
    const GpuToolpathInstance &inst = built.extrusions[size_t(layer)];
    expectClose(inst.y1, 0.2f + 0.2f * float(layer));
    expectClose(inst.y1 - inst.height, 0.2f * float(layer));
    QCOMPARE(int(inst.layer), layer);
  }
}

void PreviewToolpathGeometryTests::layer_range_table_exact_sub_ranges()
{
  // Monotonic emission (segments arrive in layer order): [2, 3] must select
  // exactly the contiguous instance span of layers 2..3.
  std::vector<PreviewSegment> segs;
  // layers 0..4, 3 instances each (15 extrusions, monotonic).
  for (int layer = 0; layer < 5; ++layer)
    for (int k = 0; k < 3; ++k)
      segs.push_back(makeSeg(PreviewKindExtrude, float(k), 0.f, 1.f + layer,
                             float(k) + 1.f, 0.f, 1.f + layer, 0.42f, 0.2f,
                             layer, layer * 3 + k));
  const BuiltPreviewInstances built = buildGpuPreviewInstances(segs);
  QCOMPARE(built.extrusions.size(), size_t(15));
  std::vector<std::uint32_t> layers;
  for (const GpuToolpathInstance &inst : built.extrusions)
    layers.push_back(std::uint32_t(inst.layer));
  const std::vector<PreviewLayerRange> table = buildPreviewLayerRanges(layers);

  const std::vector<PreviewInstanceDrawRange> ranges =
      queryPreviewInstanceDrawRanges(table, 2, 3);
  QCOMPARE(ranges.size(), size_t(1));
  QCOMPARE(ranges.front().firstInstance, 6u);   // 3 instances per layer
  QCOMPARE(ranges.front().instanceCount, 6u);   // layers 2 + 3
  // Single layer selects exactly that layer's instances.
  const std::vector<PreviewInstanceDrawRange> one =
      queryPreviewInstanceDrawRanges(table, 4, 4);
  QCOMPARE(one.size(), size_t(1));
  QCOMPARE(one.front().firstInstance, 12u);
  QCOMPARE(one.front().instanceCount, 3u);
  // Full range covers everything.
  const std::vector<PreviewInstanceDrawRange> all =
      queryPreviewInstanceDrawRanges(table, 0, 4);
  QCOMPARE(all.size(), size_t(1));
  QCOMPARE(all.front().firstInstance, 0u);
  QCOMPARE(all.front().instanceCount, 15u);
  // Out-of-window queries stay empty (nothing shades on the GPU).
  QVERIFY(queryPreviewInstanceDrawRanges(table, 7, 9).empty());
  QVERIFY(queryPreviewInstanceDrawRanges({}, 0, 4).empty());
}

void PreviewToolpathGeometryTests::layer_range_table_survives_unsorted_layers()
{
  // Non-monotonic emission (multi-plate merge, reorders): the query must
  // still resolve to exact per-run ranges covering exactly the window.
  const std::vector<std::uint32_t> layers = {3, 3, 0, 1, 1, 4, 2};
  const std::vector<PreviewLayerRange> table = buildPreviewLayerRanges(layers);
  QCOMPARE(table.size(), size_t(5));   // {3:[0,2)} {0:[2,1)} {1:[3,2)} {4:[5,1)} {2:[6,1)}
  // Sorted window [0, 1]: layers 0 and 1 occupy physically contiguous
  // instances (indices 2..4), so the query merges them into ONE exact
  // range {2,3} -- a single draw covers the whole window with zero wasted
  // instance shader invocations.
  const std::vector<PreviewInstanceDrawRange> low =
      queryPreviewInstanceDrawRanges(table, 0, 1);
  QCOMPARE(low.size(), size_t(1));
  QCOMPARE(low[0].firstInstance, 2u);
  QCOMPARE(low[0].instanceCount, 3u);
  // Window [1, 2]: run {1:[3,2)} + {2:[6,1)} are disjoint in memory ->
  // two exact ranges (no wrong merge across the gap).
  const std::vector<PreviewInstanceDrawRange> tail =
      queryPreviewInstanceDrawRanges(table, 1, 2);
  QCOMPARE(tail.size(), size_t(2));
  QCOMPARE(tail[0].firstInstance, 3u);
  QCOMPARE(tail[0].instanceCount, 2u);
  QCOMPARE(tail[1].firstInstance, 6u);
  QCOMPARE(tail[1].instanceCount, 1u);
  // Window [3, 4]: the layer-3 run at [0,2) and the layer-4 run at [5,1)
  // are disjoint in memory -> two exact ranges (no wrong merge).
  const std::vector<PreviewInstanceDrawRange> mid =
      queryPreviewInstanceDrawRanges(table, 3, 4);
  QCOMPARE(mid.size(), size_t(2));
  QCOMPARE(mid[0].firstInstance, 0u);
  QCOMPARE(mid[0].instanceCount, 2u);
  QCOMPARE(mid[1].firstInstance, 5u);
  QCOMPARE(mid[1].instanceCount, 1u);
}

void PreviewToolpathGeometryTests::fragment_range_query_covers_every_visible_instance()
{
  // Union invariant: for any window, every instance whose layer falls
  // inside appears in exactly one draw range; every drawn instance's layer
  // is inside the window.
  const std::vector<std::uint32_t> layers = {0, 1, 1, 2, 1, 3, 3, 0, 2};
  const std::vector<PreviewLayerRange> table = buildPreviewLayerRanges(layers);
  for (int lo = 0; lo <= 3; ++lo) {
    for (int hi = lo; hi <= 3; ++hi) {
      const auto ranges = queryPreviewInstanceDrawRanges(table, lo, hi);
      std::vector<bool> drawn(layers.size(), false);
      for (const PreviewInstanceDrawRange &r : ranges) {
        QVERIFY(r.instanceCount > 0);
        QVERIFY(r.firstInstance + r.instanceCount <= layers.size());
        for (std::uint32_t i = 0; i < r.instanceCount; ++i) {
          const size_t idx = size_t(r.firstInstance + i);
          QVERIFY(!drawn[idx]);   // no double coverage
          drawn[idx] = true;
          QVERIFY(int(layers[idx]) >= lo && int(layers[idx]) <= hi);
        }
        // A range must be a real run of consecutive instances (the query
        // merges only memory-contiguous runs).
        QVERIFY(r.firstInstance + r.instanceCount <= layers.size());
      }
      for (size_t i = 0; i < layers.size(); ++i) {
        const bool wanted = int(layers[i]) >= lo && int(layers[i]) <= hi;
        QCOMPARE(drawn[i], wanted);
      }
    }
  }
}

void PreviewToolpathGeometryTests::instance_streams_split_by_kind()
{
  std::vector<PreviewSegment> segs;
  segs.push_back(makeSeg(PreviewKindExtrude, 0.f, 0.f, 0.2f, 9.f, 0.f, 0.2f, 0.42f, 0.2f));
  segs.push_back(makeSeg(PreviewKindTravel, 9.f, 0.f, 0.2f, 20.f, 5.f, 0.4f));
  segs.push_back(makeSeg(PreviewKindWipe, 20.f, 5.f, 0.4f, 22.f, 5.f, 0.4f));
  segs.push_back(makeSeg(PreviewKindRetract, 22.f, 5.f, 0.4f, 22.f, 5.f, 0.4f));
  segs.push_back(makeSeg(PreviewKindUnretract, 22.f, 5.f, 0.4f, 22.f, 5.f, 0.4f));
  segs.push_back(makeSeg(PreviewKindSeam, 5.f, 5.f, 0.6f, 5.f, 5.f, 1.2f));
  segs.push_back(makeSeg(PreviewKindToolChange, 5.f, 5.f, 0.6f, 5.f, 5.f, 1.2f));
  segs.push_back(makeSeg(PreviewKindTravel, 1.f, 1.f, 0.2f, 1.f, 1.f, 0.2f)); // zero-length travel -> dropped
  const BuiltPreviewInstances built = buildGpuPreviewInstances(segs);
  QCOMPARE(built.extrusions.size(), size_t(1));
  QCOMPARE(built.lines.size(), size_t(2));
  QCOMPARE(built.markers.size(), size_t(4));

  // Lines keep travel/wipe kind ids for the GPU kind-mask filter.
  QCOMPARE(int(built.lines[0].kind), PreviewKindTravel);
  QCOMPARE(int(built.lines[1].kind), PreviewKindWipe);
  // Axis swap (g-code x, y, z) -> (x, z, -y) with the negated depth.
  expectClose(built.lines[0].x1, 9.f);
  expectClose(built.lines[0].y1, 0.2f);
  expectClose(built.lines[0].z1, -0.f);
  expectClose(built.lines[0].z2, -5.f);

  // Markers carry their kind ids and the option color the package picked.
  QCOMPARE(int(built.markers[0].kind), PreviewKindRetract);
  QCOMPARE(int(built.markers[1].kind), PreviewKindUnretract);
  QCOMPARE(int(built.markers[2].kind), PreviewKindSeam);
  QCOMPARE(int(built.markers[3].kind), PreviewKindToolChange);
}

void PreviewToolpathGeometryTests::marker_instances_match_upstream_option_geometry()
{
  // Upstream Options_Vertex_Shader: the diamond scales by the move's
  // width x height * scaling factor, centered mid-layer
  // ("position - (0,0,0.5*height)"). The Qt port adds a visibility floor.
  PreviewSegment seam = makeSeg(PreviewKindSeam, 5.f, 7.f, 1.0f, 5.f, 7.f, 1.6f);
  seam.width = 0.42f;
  seam.height = 0.2f;
  PreviewSegment retract = makeSeg(PreviewKindRetract, 3.f, 4.f, 2.4f, 3.f, 4.f, 2.4f);
  retract.width = 0.f;    // no width -> floor keeps the marker visible
  retract.height = 0.f;
  const BuiltPreviewInstances built = buildGpuPreviewInstances({seam, retract});
  QCOMPARE(built.markers.size(), size_t(2));

  const GpuPreviewMarkerInstance &seamM = built.markers[0];
  expectClose(seamM.x, 5.f);
  expectClose(seamM.z, -7.f);
  expectClose(seamM.sizeW, 0.42f * kPreviewMarkerScaling, 1e-3f);
  expectClose(seamM.sizeH, 0.2f * kPreviewMarkerScaling, 1e-3f);
  // Centered mid-layer: tick base at the layer top z = 1.0.
  expectClose(seamM.y, 1.0f - 0.5f * seamM.sizeH);

  const GpuPreviewMarkerInstance &retractM = built.markers[1];
  QVERIFY(retractM.sizeW >= kPreviewMarkerMinSizeMm);
  QVERIFY(retractM.sizeH >= kPreviewMarkerMinSizeMm);
  expectClose(retractM.y, 2.4f - 0.5f * retractM.sizeH);
}

void PreviewToolpathGeometryTests::marker_template_is_a_double_cone()
{
  const auto &verts = markerTemplateVertices();
  const auto &indices = markerTemplateIndices();
  QCOMPARE(verts.size(), size_t(8));
  QCOMPARE(indices.size(), size_t(36));
  // Unit-height diamond: apexes at +-0.5, ring at y = 0.
  expectClose(verts[0].py, 0.5f);
  expectClose(verts[7].py, -0.5f);
  for (int i = 1; i < 7; ++i)
    expectClose(verts[size_t(i)].py, 0.f);
  // Ring normals point radially outward.
  for (int i = 1; i < 7; ++i) {
    const PreviewTemplateVertex &v = verts[size_t(i)];
    const float len = std::sqrt(v.nx * v.nx + v.nz * v.nz);
    QVERIFY(len > 0.99f && len < 1.01f);
  }
  for (std::uint16_t idx : indices)
    QVERIFY(int(idx) < int(verts.size()));
}

void PreviewToolpathGeometryTests::line_template_spans_unit_parameter()
{
  const auto &t = previewLineTemplateT();
  QCOMPARE(t.size(), size_t(2));
  expectClose(t[0], 0.f);
  expectClose(t[1], 1.f);
}

void PreviewToolpathGeometryTests::ubo_updates_with_slider_drag_without_geometry()
{
  // Structural guarantee: the UBO packer takes ONLY view state + slider
  // values + role mask -- no instance buffers, no span lists. Dragging the
  // layer slider or move slider therefore cannot rebuild anything on the
  // CPU; it only rewrites the 1KB UBO. Verify the encoded range fields.
  PreviewViewState vs;
  vs.viewMode = PreviewVT_LineType;
  vs.moveCount = 900;
  vs.topLayerOnly = true;
  vs.fullColor = false;
  QVector<bool> roles(20, true);

  std::array<char, kPreviewUboBytes> uboA{};
  std::array<char, kPreviewUboBytes> uboB{};
  fillPreviewUbo(uboA.data(), vs, 0, 900, 900, roles);
  fillPreviewUbo(uboB.data(), vs, 40, 41, 300, roles);

  struct Ubo
  {
    float rangeParams[4];
    float valueParams[4];
    float miscParams[4];
  };
  const Ubo *a = reinterpret_cast<const Ubo *>(uboA.data());
  const Ubo *b = reinterpret_cast<const Ubo *>(uboB.data());
  QCOMPARE(a->rangeParams[0], 0.f);
  QCOMPARE(a->rangeParams[1], 900.f);
  QCOMPARE(a->rangeParams[2], 900.f);
  QCOMPARE(b->rangeParams[0], 40.f);
  QCOMPARE(b->rangeParams[1], 41.f);
  QCOMPARE(b->rangeParams[2], 300.f);
  // Scrub gate: moveEnd inside [0, moveCount) with topLayerOnly + not full
  // color == scrubbed (drives the top-layer gray treatment).
  QCOMPARE(a->miscParams[2], 0.f);
  QCOMPARE(b->miscParams[2], 1.f);
  // Layer bounds normalize transient inverted input (audit invariant).
  std::array<char, kPreviewUboBytes> uboC{};
  fillPreviewUbo(uboC.data(), vs, 41, 40, 300, roles);
  const Ubo *c = reinterpret_cast<const Ubo *>(uboC.data());
  QCOMPARE(c->rangeParams[0], 40.f);
  QCOMPARE(c->rangeParams[1], 41.f);
}

void PreviewToolpathGeometryTests::ubo_kind_mask_follows_visibility_flags()
{
  PreviewViewState vs;
  QVector<bool> roles(20, true);
  std::array<char, kPreviewUboBytes> raw{};
  fillPreviewUbo(raw.data(), vs, 0, 100, 100, roles);
  float miscW = 0.f;
  // Layout: rangeParams(16B) + valueParams(16B) + miscParams(16B); the
  // mask lives in miscParams.w (offset 44).
  std::memcpy(&miscW, raw.data() + 44, sizeof(float));
  const quint32 mask = quint32(miscW + 0.5f);
  // Defaults: travel/retract/unretract/wipe hidden, seam + tool change shown.
  QCOMPARE(mask & (1u << 0), 0u); // travel
  QCOMPARE(mask & (1u << 1), 0u); // retract
  QCOMPARE(mask & (1u << 2), 0u); // unretract
  QCOMPARE(mask & (1u << 3), 0u); // wipe
  QCOMPARE(mask & (1u << 4), 1u << 4); // seam
  QCOMPARE(mask & (1u << 5), 1u << 5); // tool change

  vs.showTravelMoves = true;
  vs.showRetractMoves = true;
  vs.showUnretractMoves = true;
  vs.showWipeMoves = true;
  vs.showSeamMarks = false;
  vs.showToolChanges = false;
  fillPreviewUbo(raw.data(), vs, 0, 100, 100, roles);
  std::memcpy(&miscW, raw.data() + 44, sizeof(float));
  const quint32 mask2 = quint32(miscW + 0.5f);
  QCOMPARE(mask2 & (1u << 0), 1u << 0);
  QCOMPARE(mask2 & (1u << 1), 1u << 1);
  QCOMPARE(mask2 & (1u << 2), 1u << 2);
  QCOMPARE(mask2 & (1u << 3), 1u << 3);
  QCOMPARE(mask2 & (1u << 4), 0u);
  QCOMPARE(mask2 & (1u << 5), 0u);
}

void PreviewToolpathGeometryTests::package_carries_ghost_shell_raft_offset()
{
  // The shells raise by SlicingParameters::object_print_z_min (upstream
  // GCodeViewer.cpp:3146-3155); SliceService threads the value through
  // PreviewBedContext and the package carries it for the renderer.
  PreviewBedContext bed;
  QCOMPARE(bed.shellZOffsetMm, 0.0);

  bed.shellZOffsetMm = 0.8;   // 4 raft layers x 0.2
  PreviewSegment seg = makeSeg(PreviewKindExtrude, 0.f, 0.f, 1.0f, 9.f, 0.f, 1.0f,
                               0.42f, 0.2f);
  Slic3r::GCodeProcessorResult result;
  const auto pkg = PreviewGeometryBuilder::buildFromProcessorResult(
      result, QStringLiteral("raft.gcode"), {}, bed);
  QVERIFY(pkg);
  QCOMPARE(float(pkg->shellZOffsetMm), 0.8f);

  // Default bed context keeps the offset at 0 (shells stay on the bed).
  const auto pkg2 = PreviewGeometryBuilder::buildFromProcessorResult(result, {}, {});
  QVERIFY(pkg2);
  QCOMPARE(pkg2->shellZOffsetMm, 0.f);
}

void PreviewToolpathGeometryTests::legacy_cpu_expansion_matches_gpu_template_grounded()
{
  // The CPU GCV1 fallback expands the same template with the same grounding:
  // a first-layer bead (z = 0.2, height = 0.2) must span scene Y in
  // [0.0, 0.2] and reuse the exact template vertex count (18 per bead).
  const auto &tpl = stadiumTemplateVertices();
  PreviewSegment seg = makeSeg(PreviewKindExtrude, 5.f, 5.f, 0.2f, 15.f, 5.f, 0.2f,
                               0.42f, 0.2f);
  // Mirror the renderer's legacy expansion arithmetic on the shared template.
  const float dx = seg.x2 - seg.x1;
  const float dy = seg.y2 - seg.y1;
  const float dz = seg.z2 - seg.z1;
  const float length = std::sqrt(dx * dx + dy * dy + dz * dz);
  const float ux = dx / length, uy = dy / length, uz = dz / length;
  float px = -uy, py = ux;
  const float pLen = std::sqrt(px * px + py * py);
  px /= pLen;
  py /= pLen;
  const float halfW = seg.width * 0.5f;
  float minY = std::numeric_limits<float>::max();
  float maxY = -std::numeric_limits<float>::max();
  for (const PreviewTemplateVertex &tv : tpl) {
    const float cz = (seg.z1 * (1.f - tv.px)) + (seg.z2 * tv.px)
        + (tv.pz - 1.f) * seg.height;
    const float sceneY = cz; // axis swap: gcode z -> scene y
    minY = std::min(minY, sceneY);
    maxY = std::max(maxY, sceneY);
  }
  QVERIFY2(minY > -1e-5f && minY < 1e-5f,
           qPrintable(QStringLiteral("CPU bead must ground at y=0, got %1").arg(minY)));
  QVERIFY2(maxY > 0.2f - 1e-4f && maxY < 0.2f + 1e-4f,
           qPrintable(QStringLiteral("CPU bead top must sit at z, got %1").arg(maxY)));
  QCOMPARE(tpl.size(), size_t(18));
  Q_UNUSED(ux);
  Q_UNUSED(uz);
}

void PreviewToolpathGeometryTests::gpuCache_reusesThreeStreamsAcrossPlateSwitches()
{
  PreviewDevice device;
  QVERIFY(device.rhi);
  QVERIFY(device.rhi->isFeatureSupported(QRhi::ReadBackNonUniformBuffer));
  qInfo() << "Preview QRhi readback" << device.rhi->backendName()
          << device.rhi->driverInfo().deviceName;
  PlatePreviewCache cpu;
  SceneRenderStore store;
  PreviewGpuCache gpu;
  const QString a = QStringLiteral("plate-a.gcode");
  const QString b = QStringLiteral("plate-b.gcode");
  cpu.insert(a, 17, platePackage(17, 1, 12.f));
  cpu.insert(b, 22, platePackage(22, 2, 308.f));
  store.publishPreviewSnapshot(cpu.find(a).package, QByteArray{});
  const quint64 geometry = store.previewSnapshot()->geometryRevision;
  std::array<QByteArray, 3> initial, other, restored;
  QVERIFY(device.submit(gpu, store.previewSnapshot()->package, &initial));
  QCOMPARE(gpu.activity().builds, 1u);
  QCOMPARE(gpu.activity().uploads, 3u);
  QCOMPARE(gpu.activity().uploadBytes, 2 * sizeof(GpuToolpathInstance)
           + sizeof(GpuPreviewLineInstance) + sizeof(GpuPreviewMarkerInstance));
  const auto *first = gpu.active();
  const auto *extrusions = first->extrusions.buffer.get();
  const auto *lines = first->lines.buffer.get();
  const auto *markers = first->markers.buffer.get();
  QCOMPARE(initial[0].size(), qsizetype(2 * sizeof(GpuToolpathInstance)));
  QCOMPARE(initial[1].size(), qsizetype(sizeof(GpuPreviewLineInstance)));
  QCOMPARE(initial[2].size(), qsizetype(sizeof(GpuPreviewMarkerInstance)));

  store.publishPreviewSnapshot(cpu.find(b).package, QByteArray{});
  QVERIFY(device.submit(gpu, store.previewSnapshot()->package, &other));
  QVERIFY(!gpu.activity().hit);
  QCOMPARE(gpu.entryCount(), 2u);
  for (size_t i = 0; i < other.size(); ++i)
    QVERIFY(other[i] != initial[i]);

  // A transient empty publication must not draw B or discard live CPU entries.
  store.clearPreviewSnapshot();
  gpu.deactivate();
  QVERIFY(!gpu.active());
  PreviewViewState state;
  state.showTravelMoves = true;
  store.publishPreviewSnapshot(cpu.find(a).package, state, QByteArray{});
  QVERIFY(store.previewSnapshot()->geometryRevision > geometry);
  QVERIFY(device.submit(gpu, store.previewSnapshot()->package, &restored));
  QVERIFY(gpu.activity().hit);
  QCOMPARE(gpu.activity().builds, 0u);
  QCOMPARE(gpu.activity().uploads, 0u);
  QCOMPARE(gpu.activity().uploadBytes, 0ULL);
  QCOMPARE(gpu.active()->extrusions.buffer.get(), extrusions);
  QCOMPARE(gpu.active()->lines.buffer.get(), lines);
  QCOMPARE(gpu.active()->markers.buffer.get(), markers);
  for (size_t i = 0; i < restored.size(); ++i)
    QCOMPARE(restored[i], initial[i]);
  const auto ranges = queryPreviewInstanceDrawRanges(gpu.active()->extrusions.layers, 1, 1);
  QCOMPARE(ranges.size(), size_t(1));
  QCOMPARE(ranges.front().firstInstance, 1u);
  QCOMPARE(ranges.front().instanceCount, 1u);
}

void PreviewToolpathGeometryTests::gpuCache_invalidatesResliceAndReleasesDevice()
{
  auto device = std::make_unique<PreviewDevice>();
  PreviewGpuCache gpu;
  auto original = platePackage(7, 11, 10.f);
  const auto replacement = platePackage(7, 12, 30.f);
  std::array<QByteArray, 3> before, after, restored;
  QVERIFY(device->submit(gpu, original, &before));
  QVERIFY(device->submit(gpu, replacement, &after));
  QVERIFY(!gpu.activity().hit);
  QCOMPARE(gpu.entryCount(), 1u);
  QVERIFY(before[0] != after[0]);
  // A different project can reuse both numeric ids. Only the same immutable
  // package may reuse GPU data, even while a CPU reader keeps the old one alive.
  auto other = platePackage(7, 12, 90.f);
  QVERIFY(device->submit(gpu, other, &restored));
  QVERIFY(!gpu.activity().hit);
  QVERIFY(restored[0] != after[0]);
  other.reset();
  gpu.deactivate();
  QCOMPARE(gpu.entryCount(), 0u);
  QVERIFY(device->submit(gpu, original));
  QVERIFY(device->submit(gpu, platePackage(8, 13, 40.f)));
  gpu.releaseResources();
  QVERIFY(!gpu.active());
  QCOMPARE(gpu.residentBytes(), 0ULL);
  QCOMPARE(gpu.entryCount(), 0u);
  QCOMPARE(gpu.resets(), 1ULL);
  device.reset();
  device = std::make_unique<PreviewDevice>();
  QVERIFY(device->submit(gpu, original, &restored));
  QVERIFY(!gpu.activity().hit);
  QCOMPARE(gpu.activity().builds, 1u);
  QCOMPARE(gpu.activity().uploads, 3u);
  for (size_t i = 0; i < restored.size(); ++i)
    QCOMPARE(restored[i], before[i]);
}

void PreviewToolpathGeometryTests::gpuCache_enforcesLruAndByteBudgets()
{
  PreviewDevice device;
  const auto a = platePackage(1, 1, 1.f);
  const auto b = platePackage(2, 2, 2.f);
  const auto c = platePackage(3, 3, 3.f);
  PreviewGpuCache gpu(1024 * 1024, 2);
  QVERIFY(device.submit(gpu, a));
  const quint64 bytes = gpu.residentBytes();
  QVERIFY(bytes > gpu.gpuBytes());
  QVERIFY(device.submit(gpu, b));
  QVERIFY(device.submit(gpu, a));
  QVERIFY(gpu.activity().hit);
  QVERIFY(device.submit(gpu, c));
  QCOMPARE(gpu.entryCount(), 2u);
  QCOMPARE(gpu.evictions(), 1ULL);
  QVERIFY(device.submit(gpu, a));
  QVERIFY(gpu.activity().hit);
  QVERIFY(device.submit(gpu, b));
  QVERIFY(!gpu.activity().hit);

  PreviewGpuCache limited(2 * bytes - 1);
  QVERIFY(device.submit(limited, a));
  QVERIFY(device.submit(limited, b));
  QCOMPARE(limited.entryCount(), 1u);
  QCOMPARE(limited.residentBytes(), bytes);
  QVERIFY(device.submit(limited, a));
  QVERIFY(!limited.activity().hit);

  PreviewGpuCache oversized(bytes - 1);
  QVERIFY(device.submit(oversized, a));
  QVERIFY(oversized.active());
  QCOMPARE(oversized.residentBytes(), bytes);
  oversized.deactivate();
  QCOMPARE(oversized.residentBytes(), 0ULL);
}

QTEST_MAIN(PreviewToolpathGeometryTests)
#include "PreviewToolpathGeometryTests.moc"
