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
//     UBO bytes (the function takes no geometry at all -- the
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

#include <QImage>
#include <QTemporaryFile>
#include <QVector>
#include <QOffscreenSurface>
#include <QtTest>
#include <rhi/qrhi_platform.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

#include "IsolatedTestProfile.h"
#include "core/rendering/PreviewToolpathGeometry.h"
#include "core/services/PreviewRenderPackage.h"
#include "core/viewmodels/PreviewViewModel.h"
#include "qml_gui/Renderer/passes/PreviewGpuCache.h"
#include "qml_gui/Renderer/passes/TextureDisplacementPipeline.h"
#include "qml_gui/Renderer/passes/MetalPreviewPasses.h"
#include "qml_gui/Renderer/passes/PreviewExtrusionTemplate.h"
#include "qml_gui/Renderer/passes/GCodeToolpathPass.h"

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
  package->beadCount = 2;
  package->lineCount = 1;
  package->kindCounts[PreviewKindSeam] = 1;
  package->segments = {
      makeSeg(PreviewKindExtrude, x, 0, .2f, x + 1, 0, .2f, .4f, .2f),
      makeSeg(PreviewKindTravel, x + 1, 0, .2f, x, 0, .4f, 0, 0, 1, 1),
      makeSeg(PreviewKindSeam, x, 0, .4f, x, 0, .4f, .4f, .2f, 1, 2),
      makeSeg(PreviewKindExtrude, x, 0, .4f, x + 2, 0, .4f, .4f, .2f, 1, 3)};
  return package;
}

std::shared_ptr<PreviewRenderPackage> parsePlate(const QByteArray &gcode)
{
  QTemporaryFile file;
  if (!file.open() || file.write(gcode) != gcode.size())
    return {};
  file.close();
  return PreviewGeometryBuilder::buildFromGCodeFile(file.fileName());
}

// The same layer series feeds the instance ABI and shader readback tests.
struct ColorLayers
{
  QByteArray gcode = "G90\nM83\n;TYPE:Inner wall\n;WIDTH:0.42\n;HEIGHT:0.20\n";
  QVector<int> expected; // -1 denotes the current tool palette

  void add(int rgb, const QByteArray &event = {})
  {
    expected.append(rgb);
    gcode += event + "G1 X0 Z" + QByteArray::number(0.2 * expected.size(), 'f', 2)
        + " F3000\nG1 X4 E1 F1200\nG1 X7 F1800\n";
  }

  void changes(int count, bool options)
  {
    add(-1);
    if (options) {
      add(0x404040, ";PAUSE_PRINT\n");
      add(-1);
    }
    int current = -1;
    for (int i = 1; i <= count; ++i) {
      // Include both endpoints and odd RGB codes above 2^23.
      current = i == 1 ? 0xf00023 : i == 23 ? 0 : i == 24 ? 0xffffff : 0x810000 + 17 * i;
      add(current, ";COLOR_CHANGE,T0,#" + QByteArray::number(current, 16).rightJustified(6, '0') + "\n");
      if (options && (i == 1 || i == 23 || i == 24 || i == count)) {
        add(0x404040, ";PAUSE_PRINT\n");
        add(current);
      }
    }
    if (options) {
      add(0x404040, ";CUSTOM_GCODE: M117 Test\n");
      add(current);
    }
  }
};

// Every move owns a separate column. An absent CPU row must leave that
// column transparent, including when an opaque black filament is visible.
void comparePreviewColors(const QRhiReadbackResult &result, const QByteArray &packed,
                          int mode, int moveCount, int moveEnd)
{
  const QSize size = result.pixelSize;
  const QImage image(reinterpret_cast<const uchar *>(result.data.constData()),
                     size.width(), size.height(), QImage::Format_RGBA8888);
  QVector<QColor> expected(moveCount, QColor(Qt::transparent));
  int count = 0;
  std::memcpy(&count, packed.constData() + 4, sizeof(count));
  QCOMPARE(packed.size(), 8 + count * qsizetype(sizeof(PreviewPackedSegment)));
  for (int i = 0; i < count; ++i) {
    PreviewPackedSegment row;
    std::memcpy(&row, packed.constData() + 8 + i * sizeof(row), sizeof(row));
    QVERIFY(row.move >= 0 && row.move < moveCount);
    if (row.move < moveEnd)
      expected[row.move] = QColor::fromRgbF(row.r, row.g, row.b);
  }
  for (int move = 0; move < moveCount; ++move) {
    QColor pixel(Qt::transparent);
    for (int y = 0; y < size.height(); ++y) {
      const auto sample = image.pixelColor(4 * move + 2, y);
      if (sample.alpha())
        pixel = sample;
    }
    const auto &want = expected[move];
    const int tolerance = mode == PreviewVT_Filament || mode == PreviewVT_Tool
        || mode == PreviewVT_Summary ? 0 : 1;
    QVERIFY2(pixel.alpha() == want.alpha() && qAbs(pixel.red() - want.red()) <= tolerance
                 && qAbs(pixel.green() - want.green()) <= tolerance
                 && qAbs(pixel.blue() - want.blue()) <= tolerance,
             qPrintable(QStringLiteral("mode %1 move %2 GPU %3 CPU %4")
                 .arg(mode).arg(move).arg(pixel.name(QColor::HexArgb), want.name(QColor::HexArgb))));
  }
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
    bool ready = false;
    const bool settled = QTest::qWaitFor([&] {
      ready = submitFrame(cache, package, bytes);
      return ready || !cache.pending();
    }, 30000);
    return settled && ready;
  }

  bool submitFrame(PreviewGpuCache &cache, const std::shared_ptr<const PreviewRenderPackage> &package,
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
  void initTestCase() { QVERIFY(installIsolatedTestProfile(profile_)); }
  void stadium_template_topology_and_normals();
  void metalTemplate_preservesOrderedCornersAndSeparatesEdges();
  void stadium_template_is_z_grounded();
  void bead_instances_carry_layer_top_z();
  void layer_range_table_exact_sub_ranges();
  void layer_range_table_survives_unsorted_layers();
  void playbackRangeCullsOnlyHiddenInstances();
  void fragment_range_query_covers_every_visible_instance();
  void instance_streams_split_by_kind();
  void marker_instances_match_upstream_option_geometry();
  void marker_template_is_a_double_cone();
  void line_template_spans_unit_parameter();
  void ubo_updates_with_slider_drag_without_geometry();
  void ubo_kind_mask_follows_visibility_flags();
  void toolPalette_preservesEveryToolAndVisibilityAcrossSnapshots();
  void viewModel_scrubAndFilterOnlyChangeViewState();
  void colorPrint_transmitsAllLayers_data();
  void colorPrint_transmitsAllLayers();
  void gpuShaders_matchCpuColorsAndVisibility_data();
  void gpuShaders_matchCpuColorsAndVisibility();
  void gpuSceneSurface_data();
  void gpuSceneSurface();
  void gpuBeadLighting_filtersDenseProfiles_data();
  void gpuBeadLighting_filtersDenseProfiles();
  void metalPasses_preserveColorAndDepth();
  void gpuCache_reusesThreeStreamsAcrossPlateSwitches_data();
  void gpuCache_reusesThreeStreamsAcrossPlateSwitches();
  void gpuCache_invalidatesResliceAndReleasesDevice();
  void gpuCache_enforcesLruAndByteBudgets();
  void gpuCache_stagingIsDeferredAndRequestBound();
  void gpuCache_ninePlateRotationAndOversizedJob();
  void package_carries_ghost_shell_raft_offset();
  void processorPackageChecksInternalMovesAgainstBed();
  void legacy_cpu_expansion_matches_gpu_template_grounded();

private:
  QTemporaryDir profile_;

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

void PreviewToolpathGeometryTests::metalTemplate_preservesOrderedCornersAndSeparatesEdges()
{
  const auto &src = stadiumTemplateVertices();
  const auto &logical = stadiumTemplateIndices();
  const auto metal = previewExtrusionTemplateForUpload(QRhi::Metal);
  QCOMPARE(metal.vertexBytes, quint32(31 * sizeof(PreviewTemplateVertex)));
  QCOMPARE(metal.indexBytes, quint32(96 * sizeof(std::uint16_t)));
  const auto count = metal.vertexBytes / sizeof(PreviewTemplateVertex);
  std::array<bool, 31> used{};
  for (size_t j = 0; j < logical.size(); ++j) {
    const auto physical = metal.indices[j];
    QVERIFY(physical < count);
    QVERIFY(logical[j] < src.size());
    used[physical] = true;
    QCOMPARE(std::memcmp(&metal.vertices[physical], &src[logical[j]], sizeof(PreviewTemplateVertex)), 0);
  }
  QVERIFY(std::all_of(used.begin(), used.end(), [](bool value) { return value; }));

  int edges = 0;
  int both = 0;
  for (size_t a = 0; a < logical.size(); a += 3) {
    int neighbors = 0;
    for (size_t b = 0; b < logical.size(); b += 3) {
      if (a == b)
        continue;
      int common = 0;
      int shared = 0;
      for (size_t i = a; i < a + 3; ++i) {
        for (size_t j = b; j < b + 3; ++j) {
          common += logical[i] == logical[j];
          shared += metal.indices[i] == metal.indices[j];
        }
      }
      if (common != 2)
        continue;
      ++neighbors;
      QVERIFY2(shared < 2, "a Metal triangle pair still shares a complete indexed edge");
      if (a < b) {
        ++edges;
        both += shared == 0;
      }
    }
    QCOMPARE(neighbors, 3);
  }
  QCOMPARE(edges, 48);
  QCOMPARE(both, 6);
  // The alternate 31-entry layout splits 42 single-end and 6 double-end edges.
  // Verify the actual physical order, independently of the face-copy declaration.
  constexpr std::array<std::uint16_t, 96> expected{{
      0, 1, 24, 0, 9, 8, 1, 19, 25, 1, 10, 9,
      19, 3, 11, 19, 26, 10, 3, 4, 27, 3, 12, 26,
      20, 5, 28, 4, 13, 12, 5, 21, 14, 5, 29, 13,
      6, 7, 22, 6, 15, 29, 7, 18, 8, 7, 23, 15,
      30, 1, 18, 17, 23, 9, 16, 2, 1, 17, 24, 10,
      30, 3, 2, 17, 25, 26, 16, 20, 3, 17, 11, 12,
      30, 5, 4, 17, 27, 28, 16, 6, 5, 17, 13, 14,
      30, 7, 21, 17, 29, 22, 16, 0, 7, 17, 15, 8,
  }};
  for (size_t j = 0; j < expected.size(); ++j)
    QCOMPARE(metal.indices[j], expected[j]);
  const QRhi::Implementation otherBackends[] = {
      QRhi::Null, QRhi::Vulkan, QRhi::OpenGLES2, QRhi::D3D11,
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
      QRhi::D3D12,
#endif
  };
  for (auto backend : otherBackends) {
    const auto original = previewExtrusionTemplateForUpload(backend);
    QCOMPARE(original.vertices, src.data());
    QCOMPARE(original.indices, logical.data());
    QCOMPARE(original.vertexBytes, quint32(432));
    QCOMPARE(original.indexBytes, quint32(192));
  }
  const auto again = previewExtrusionTemplateForUpload(QRhi::Metal);
  QCOMPARE(again.vertices, metal.vertices);
  QCOMPARE(again.indices, metal.indices);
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

void PreviewToolpathGeometryTests::playbackRangeCullsOnlyHiddenInstances()
{
  PreviewRenderPackage pkg;
  for (int k = 0; k < 256; ++k)
    pkg.segments.push_back(makeSeg(PreviewKindExtrude, float(k), 0.f, 1.f, float(k + 1),
                                   0.f, 1.f, .42f, .2f, k / 64, k));
  pkg.kindCounts[PreviewKindExtrude] = 256;
  std::atomic_bool cancelled{false};
  auto upload = buildPreviewUpload(pkg, cancelled);
  const auto &stream = upload.extrusions;
  QCOMPARE(stream.count, 256u);
  QVERIFY(stream.bytes.capacity() < stream.bytes.size() * 1.1);

  // A stale estimate must not truncate the last instance or expose a tail.
  // Exercise the writer on every backend, including those without native maps.
  const quint32 bytes = quint32(stream.bytes.size());
  for (quint32 capacity : {bytes - 1, bytes, bytes + 1}) {
    auto storage = std::shared_ptr<char>(new char[capacity + 2], std::default_delete<char[]>());
    std::memset(storage.get(), '#', capacity + 2);
    PreviewUploadTargets targets;
    targets.extrusions = {std::shared_ptr<char>(storage, storage.get() + 1), capacity};
    cancelled.store(true);
    QCOMPARE(buildPreviewUpload(pkg, cancelled, targets).extrusions.count, 0u);
    QCOMPARE(storage.get()[1], '#');
    cancelled.store(false);
    const auto result = buildPreviewUpload(pkg, cancelled, targets);
    const auto &out = result.extrusions;
    QCOMPARE(out.count, stream.count);
    QCOMPARE(out.writtenDirectly, capacity == bytes);
    QCOMPARE(out.layers.size(), stream.layers.size());
    if (out.writtenDirectly) {
      QVERIFY(out.bytes.isEmpty());
      QCOMPARE(QByteArray(storage.get() + 1, bytes), stream.bytes);
    } else {
      QCOMPARE(out.bytes, stream.bytes);
    }
    QCOMPARE(storage.get()[0], '#');
    QCOMPARE(storage.get()[capacity + 1], '#');
  }
  QVERIFY(queryPreviewInstanceDrawRanges(stream.layers, 0, 3, 0).empty());
  const auto prefix = queryPreviewInstanceDrawRanges(stream.layers, 0, 3, 65);
  QCOMPARE(prefix.size(), size_t(1));
  QCOMPARE(prefix.front().firstInstance, 0u);
  QCOMPARE(prefix.front().instanceCount, 65u);
  const auto single = queryPreviewInstanceDrawRanges(stream.layers, 1, 2, 65);
  QCOMPARE(single.size(), size_t(1));
  QCOMPARE(single.front().firstInstance, 64u);
  QCOMPARE(single.front().instanceCount, 1u);

  // Synthetic markers, arcs and merged plates need not advance one move per instance.
  for (int k = 0; k < 256; ++k)
    pkg.segments[k].move = k < 128 ? k / 3 : (255 - k) * 2;
  upload = buildPreviewUpload(pkg, cancelled);
  for (int end = 1; end <= 256; ++end) {
    const auto ranges = queryPreviewInstanceDrawRanges(stream.layers, 0, 3, end);
    for (unsigned k = 0; k < 256; ++k)
      if (pkg.segments[k].move < end)
        QVERIFY(std::any_of(ranges.begin(), ranges.end(), [k](const auto &r) {
          return r.firstInstance <= k && k < r.firstInstance + r.instanceCount;
        }));
  }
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
  // The UBO packer takes no instance buffers or span lists. Dragging the
  // layer slider or move slider therefore cannot rebuild anything on the
  // CPU; it only rewrites the UBO. Verify the encoded range fields.
  PreviewViewState vs;
  vs.viewMode = PreviewVT_LineType;
  vs.moveCount = 900;
  vs.topLayerOnly = true;
  vs.fullColor = false;
  QVector<bool> roles(20, true);

  std::array<char, kPreviewUboBytes> uboA{};
  std::array<char, kPreviewUboBytes> uboB{};
  fillPreviewUbo(uboA.data(), vs, 0, 900, 900, roles, 720);
  fillPreviewUbo(uboB.data(), vs, 40, 41, 300, roles, 720);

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
  fillPreviewUbo(uboC.data(), vs, 41, 40, 300, roles, 720);
  const Ubo *c = reinterpret_cast<const Ubo *>(uboC.data());
  QCOMPARE(c->rangeParams[0], 40.f);
  QCOMPARE(c->rangeParams[1], 41.f);
}

void PreviewToolpathGeometryTests::ubo_kind_mask_follows_visibility_flags()
{
  PreviewViewState vs;
  QVector<bool> roles(20, true);
  std::array<char, kPreviewUboBytes> raw{};
  fillPreviewUbo(raw.data(), vs, 0, 100, 100, roles, 720);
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
  fillPreviewUbo(raw.data(), vs, 0, 100, 100, roles, 720);
  std::memcpy(&miscW, raw.data() + 44, sizeof(float));
  const quint32 mask2 = quint32(miscW + 0.5f);
  QCOMPARE(mask2 & (1u << 0), 1u << 0);
  QCOMPARE(mask2 & (1u << 1), 1u << 1);
  QCOMPARE(mask2 & (1u << 2), 1u << 2);
  QCOMPARE(mask2 & (1u << 3), 1u << 3);
  QCOMPARE(mask2 & (1u << 4), 0u);
  QCOMPARE(mask2 & (1u << 5), 0u);
}

void PreviewToolpathGeometryTests::toolPalette_preservesEveryToolAndVisibilityAcrossSnapshots()
{
  QStringList colors;
  QMap<int, bool> visible;
  for (int tool = 0; tool <= 254; ++tool)
  {
    colors.append(QColor(tool, 255 - tool, (tool * 79) % 256).name());
    visible.insert(tool, (tool & 16) == 0);
  }
  colors[33].clear(); // A gap in the slot list must not renumber later tools.
  visible[32] = false;
  visible[254] = false;
  PreviewViewState state;
  state.viewMode = PreviewVT_Filament;
  state.configureTools(colors, visible);
  SceneRenderStore store;
  auto package = std::make_shared<PreviewRenderPackage>();
  package->segments = {
      makeSeg(PreviewKindTravel, 0, 0, 0, 1, 1, .2f),
      makeSeg(PreviewKindExtrude, 1, 1, .2f, 2, 1, .2f, .4f, .2f, 1, 1, 32),
      makeSeg(PreviewKindExtrude, 2, 1, .4f, 3, 1, .4f, .4f, .2f, 2, 2, 32)};
  package->moveCount = 3;
  store.publishPreviewSnapshot(package, state);
  const auto first = store.previewSnapshot();
  QVERIFY(!previewCapVisible(*first, 2, 0, 2, {}));
  const auto verify = [](const PreviewViewState &state, const QStringList &palette,
                         const QMap<int, bool> &visibility) {
    std::array<char, kPreviewUboBytes> raw{};
    fillPreviewUbo(raw.data(), state, 0, 10, 42, {}, 720);
    // PreviewBlock: 3 parameter vectors, 20 roles, 10 stops, extraParams, two line colors.
    constexpr size_t toolOffset = (3 + 20 + 10 + 1 + 2) * 16;
    QVERIFY(raw.size() >= toolOffset + 255 * 16);
    for (int tool = 0; tool <= 254; ++tool)
    {
      std::array<float, 4> rgba;
      std::memcpy(rgba.data(), raw.data() + toolOffset + tool * 16, sizeof(rgba));
      const auto expected = PreviewStyle::effectiveExtruderColor(tool, palette);
      QCOMPARE(rgba[0], expected.r);
      QCOMPARE(rgba[1], expected.g);
      QCOMPARE(rgba[2], expected.b);
      QCOMPARE(rgba[3], visibility.value(tool, true) ? 1.f : 0.f);
    }
  };
  verify(first->viewState, colors, visible);
  state.currentMove = 2;
  state.configureTools(colors, visible);
  store.updatePreviewViewState(state);
  QCOMPARE(&store.previewSnapshot()->viewState.toolColors(), &first->viewState.toolColors());
  const auto initialColors = colors;
  const auto initialVisibility = visible;
  colors[16] = QStringLiteral("#f01149");
  visible[32] = true;
  visible[0] = false;
  state.configureTools(colors, visible);
  store.updatePreviewViewState(state);
  QCOMPARE(store.previewSnapshot()->geometryRevision, first->geometryRevision);
  QVERIFY(previewCapVisible(*store.previewSnapshot(), 2, 0, 2, {}));
  QVERIFY(!previewCapVisible(*store.previewSnapshot(), 2, 2, 2, {}));
  QVERIFY(!previewCapVisible(*store.previewSnapshot(), 2, 0, 2, {false}));
  QVERIFY(!previewCapVisible(*store.previewSnapshot(), 1, 0, 2, {}));
  QVERIFY(!previewCapVisible(*store.previewSnapshot(), 3, 0, 2, {}));
  verify(store.previewSnapshot()->viewState, colors, visible);
  verify(first->viewState, initialColors, initialVisibility);
  state.configureTools({}, {});
  verify(state, {}, {});
}

void PreviewToolpathGeometryTests::viewModel_scrubAndFilterOnlyChangeViewState()
{
  QStringList colors(255, QString{});
  colors[0] = QStringLiteral("#103050");
  colors[32] = QStringLiteral("#ff0831");
  colors[254] = QStringLiteral("#09ee87");
  const QByteArray input = "; filament_colour = " + colors.join(';').toUtf8()
      + "\nM83\n;WIDTH:0.42\n;HEIGHT:0.20\nT32\nG1 Z0.2 F1800\nG1 X4 E1\n"
        "T254\nG1 Z0.4\nG1 X8 E1\n;COLOR_CHANGE,T254,#1100ff\nG1 Z0.6\nG1 X12 E1\n";
  QTemporaryFile file;
  QVERIFY(file.open());
  QCOMPARE(file.write(input), input.size());
  file.close();
  SceneRenderStore store;
  PreviewViewModel preview(nullptr, nullptr);
  preview.setSceneRenderStore(&store);
  preview.setViewModeIndex(PreviewViewModel::VT_Filament);
  QVERIFY(preview.loadGCodeForPreview(file.fileName()));
  const auto first = store.previewSnapshot();
  QVERIFY(first && first->package);
  const auto &rgba = first->viewState.toolColors();
  for (int tool : {0, 32, 254}) {
    const auto &c = rgba[size_t(tool)];
    QCOMPARE(QColor::fromRgbF(c[0], c[1], c[2]).name(), colors.at(tool));
    QCOMPARE(c[3], 1.f);
  }
  preview.setLayerRange(0, 1);
  preview.setCurrentMove(4);
  QCOMPARE(&store.previewSnapshot()->viewState.toolColors(), &rgba);
  preview.toggleExtruderVisibility(32);
  preview.toggleExtruderVisibility(254);
  const auto hidden = store.previewSnapshot();
  QCOMPARE(hidden->geometryRevision, first->geometryRevision);
  QCOMPARE(hidden->package.get(), first->package.get());
  QCOMPARE(hidden->viewState.toolColors()[0][3], 1.f);
  QCOMPARE(hidden->viewState.toolColors()[32][3], 0.f);
  QCOMPARE(hidden->viewState.toolColors()[254][3], 0.f);
  preview.toggleExtruderVisibility(254);
  preview.setViewModeIndex(PreviewViewModel::VT_Summary);
  QCOMPARE(store.previewSnapshot()->geometryRevision, first->geometryRevision);
  QCOMPARE(store.previewSnapshot()->viewState.toolColors()[254][3], 1.f);
  QCOMPARE(hidden->viewState.toolColors()[254][3], 0.f);
}

void PreviewToolpathGeometryTests::colorPrint_transmitsAllLayers_data()
{
  QTest::addColumn<int>("changes");
  QTest::addColumn<bool>("options");
  QTest::newRow("plain") << 0 << false;
  QTest::newRow("option-only") << 0 << true;
  for (int count : {1, 23, 24, 25, 300, 301})
    QTest::newRow(qPrintable(QString::number(count))) << count << true;
}

void PreviewToolpathGeometryTests::colorPrint_transmitsAllLayers()
{
  QFETCH(int, changes);
  QFETCH(bool, options);
  ColorLayers layers;
  layers.changes(changes, options);
  const auto package = parsePlate(layers.gcode);
  QVERIFY(package);
  QCOMPARE(package->colorPrintBands.size(), changes);
  QCOMPARE(package->layerCount, layers.expected.size());
  const auto streams = buildGpuPreviewInstances(*package);
  std::atomic_bool cancelled{false};
  const auto upload = buildPreviewUpload(*package, cancelled);
  const auto compareUpload = [](const auto &expected, const auto &packed) {
    QCOMPARE(packed.count, expected.size());
    QCOMPARE(packed.bytes, QByteArray::fromRawData(reinterpret_cast<const char *>(expected.data()),
                                                  expected.size() * sizeof(expected.front())));
    const auto layers = buildPreviewLayerRanges(expected);
    QCOMPARE(packed.layers.size(), layers.size());
    for (size_t i = 0; i < layers.size(); ++i) {
      QCOMPARE(packed.layers[i].layer, layers[i].layer);
      QCOMPARE(packed.layers[i].firstInstance, layers[i].firstInstance);
      QCOMPARE(packed.layers[i].instanceCount, layers[i].instanceCount);
    }
  };
  compareUpload(streams.extrusions, upload.extrusions);
  compareUpload(streams.lines, upload.lines);
  compareUpload(streams.markers, upload.markers);
  cancelled = true;
  QVERIFY(buildPreviewUpload(*package, cancelled).extrusions.bytes.isEmpty());
  QCOMPARE(streams.extrusions.size(), size_t(package->layerCount));
  QVERIFY(!streams.lines.empty());
  const auto verify = [&](const auto &stream) {
    for (const auto &instance : stream) {
      const int layer = int(instance.layer);
      QVERIFY(layer >= 0 && layer < layers.expected.size());
      const int rgb = layers.expected[layer];
      QCOMPARE(instance.extruderId, 0.f);
      QCOMPARE(instance.colorPrint, rgb < 0 ? 0.f : -float(rgb + 1));
    }
  };
  verify(streams.extrusions);
  verify(streams.lines);
  for (int mode : {PreviewVT_Filament, PreviewVT_Summary, PreviewVT_Tool}) {
    PreviewPackOptions opt;
    opt.viewMode = mode;
    opt.configuredExtruderColors = {QStringLiteral("#a72490")};
    const auto bytes = PreviewGeometryBuilder::packSegments(*package, opt).gcv1Data;
    QCOMPARE(bytes.size(), 8 + package->layerCount * qsizetype(sizeof(PreviewPackedSegment)));
    for (int i = 0; i < package->layerCount; ++i) {
      PreviewPackedSegment cpu;
      std::memcpy(&cpu, bytes.constData() + 8 + i * sizeof(cpu), sizeof(cpu));
      QCOMPARE(cpu.layer, i);
      const int rgb = layers.expected[i];
      const auto expected = QColor::fromRgb(mode == PreviewVT_Tool || rgb < 0 ? 0xa72490 : rgb);
      QCOMPARE(QColor::fromRgbF(cpu.r, cpu.g, cpu.b).rgb(), expected.rgb());
    }
  }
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

void PreviewToolpathGeometryTests::processorPackageChecksInternalMovesAgainstBed()
{
  Slic3r::GCodeProcessorResult result;
  result.moves.resize(32769);
  for (auto &move : result.moves)
    move.internal_only = true;

  auto &first = result.moves.front();
  first.type = Slic3r::EMoveType::Extrude;
  first.extrusion_role = Slic3r::erExternalPerimeter;
  first.position = Slic3r::Vec3f(10.f, 15.f, 0.2f);
  first.width = 0.45f;
  first.height = 0.2f;
  first.delta_extruder = 1.f;
  first.gcode_id = 17;
  first.internal_only = false;
  first.time[0] = 2.f;
  auto &internal = result.moves[result.moves.size() / 2];
  internal = first;
  internal.internal_only = true;
  internal.position.x() = 31.f;
  auto &last = result.moves.back();
  last = first;
  last.position = Slic3r::Vec3f(20.f, 15.f, 0.4f);
  last.extruder_id = 1;
  last.gcode_id = 123;
  last.time[0] = 3.f;

  PreviewBedContext bed;
  bed.polygonMm = {{0, 0}, {30, 0}, {30, 30}, {0, 30}};
  bed.maxPrintHeightMm = 1.0;
  const auto outside = PreviewGeometryBuilder::buildFromProcessorResult(result, {}, {}, bed);
  QVERIFY(!outside->toolpathsContainedInBed);
  QVERIFY(!toolpathsContainedInBed(result, bed));
  QCOMPARE(outside->moveCount, 3);
  QCOMPARE(outside->layerCount, 2);
  QCOMPARE(outside->directMoveLineIndex, (QVector<quint32>{17, 123, 123}));
  QCOMPARE(outside->moveAccumulatedTime, (std::vector<float>{2.f, 2.f, 5.f}));
  QCOMPARE(outside->segments[1].kind, quint8(PreviewKindToolChange));
  QCOMPARE(outside->segments[2].x1, 10.f);
  QCOMPARE(outside->segments[2].x2, 20.f);

  internal.position.x() = 30.0001f;
  const auto inside = PreviewGeometryBuilder::buildFromProcessorResult(result, {}, {}, bed);
  QVERIFY(inside->toolpathsContainedInBed);
  QVERIFY(toolpathsContainedInBed(result, bed));

  bed.maxPrintHeightMm = 0.3;
  const auto above = PreviewGeometryBuilder::buildFromProcessorResult(result, {}, {}, bed);
  QVERIFY(!above->toolpathsContainedInBed);
  QVERIFY(!toolpathsContainedInBed(result, bed));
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

void PreviewToolpathGeometryTests::gpuShaders_matchCpuColorsAndVisibility_data()
{
  QTest::addColumn<int>("changes");
  QTest::newRow("pause-only") << 0;
  for (int count : {1, 23, 24, 25, 300})
    QTest::newRow(qPrintable(QString::number(count))) << count;
  QTest::newRow("301-plus-two-on-T254") << 303;
}

void PreviewToolpathGeometryTests::gpuShaders_matchCpuColorsAndVisibility()
{
  QFETCH(int, changes);
  ColorLayers layers;
  const bool sameLayer = changes > 300;
  if (changes == 0) {
    layers.add(-1);
    layers.add(0x404040, ";PAUSE_PRINT\n");
    layers.add(-1);
  } else {
    layers.changes(sameLayer ? changes - 2 : changes, true);
  }
  for (int id : {15, 16, 31, 32, 63, 254}) {
    layers.gcode += "T" + QByteArray::number(id) + "\n";
    layers.add(-1);
    layers.gcode += ";TYPE:Outer wall\nG1 X8 E1\nG1 X7 E1\n;TYPE:Inner wall\n"
                    "M204 S600\nM205 X7\nM220 S75\n;WIPE_START\nG1 X9 F2400\n;WIPE_END\n"
                    "G1 E-0.5 F1500\nG1 E0.5\nM204 S1200\nM205 X10\nM220 S100\n";
  }
  if (sameLayer) {
    layers.add(0xffeedd, ";COLOR_CHANGE,T254,#012345\n;COLOR_CHANGE,T254,#FFEEDD\n");
    layers.add(0x404040, ";CUSTOM_GCODE: M117 Test\n");
    layers.add(0xffeedd);
  }
  const auto plateA = parsePlate(layers.gcode);
  const auto plateB = parsePlate(layers.gcode.replace(";COLOR_CHANGE", ";NO_CHANGE")
      .replace(";PAUSE_PRINT", ";NO_PAUSE").replace(";CUSTOM_GCODE", ";NO_CUSTOM"));
  QVERIFY(plateA && plateB);
  QCOMPARE(plateA->moveCount, plateB->moveCount);
  QVERIFY(plateA->hasColorPrintBands());
  QCOMPARE(plateA->colorPrintBands.size(), changes);
  QVERIFY(!plateB->hasColorPrintBands());
  // Verify literal values independently before comparing both live pipelines.
  const auto original = buildGpuPreviewInstances(*plateA);
  QCOMPARE(plateA->beadCount, original.extrusions.size());
  QCOMPARE(plateA->lineCount, original.lines.size());
  QVERIFY(!original.extrusions.empty());
  for (const auto &bead : original.extrusions) {
    QVERIFY(bead.layer >= 0 && int(bead.layer) < layers.expected.size());
    const int rgb = layers.expected.at(int(bead.layer));
    QCOMPARE(bead.colorPrint, rgb < 0 ? bead.extruderId : -float(rgb + 1));
  }
  plateA->plateResultKey = 7;
  plateB->plateResultKey = 8;
  for (const auto &plate : {plateA, plateB}) {
    QCOMPARE(plate->layerCount, layers.expected.size());
    for (int id : {0, 15, 16, 31, 32, 63, 254})
      QVERIFY(plate->extruderUsedLength.contains(id));
    for (int kind : {PreviewKindTravel, PreviewKindWipe, PreviewKindRetract,
                     PreviewKindUnretract, PreviewKindSeam, PreviewKindToolChange})
      QVERIFY(plate->kindCounts[size_t(kind)] > 0);

    // Spread the parsed moves over disjoint four-pixel intervals. The probe
    // changes only positions and marker sizes, preserving all color and filter inputs.
    for (auto &s : plate->segments) {
      s.x1 = float(4 * s.move) + (previewSegmentIsMarker(s) ? 2.f : 0.5f);
      s.x2 = float(4 * s.move) + 3.5f;
      s.y1 = s.y2 = 0.f;
      s.z1 = s.z2 = 0.f;
      if (previewSegmentIsMarker(s)) {
        s.width = 4.f;
        s.height = 0.5f;
      }
    }
  }
  auto package = plateA;
  const QSize size(4 * package->moveCount, 9);
  PreviewDevice device;
  QVERIFY(device.rhi);
  auto *rhi = device.rhi.get();
  qInfo() << "Preview shader readback" << rhi->backendName() << rhi->driverInfo().deviceName;
  PreviewGpuCache cache;
  QVERIFY(device.submit(cache, package));
  const auto *initialBuffer = cache.active()->extrusions.buffer.get();
  std::unique_ptr<QRhiTexture> texture(rhi->newTexture(QRhiTexture::RGBA8, size, 1,
      QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
  QVERIFY(texture->create());
  std::unique_ptr<QRhiRenderPassDescriptor> pass;
  std::unique_ptr<QRhiTextureRenderTarget> target(rhi->newTextureRenderTarget(
      QRhiTextureRenderTargetDescription(QRhiColorAttachment(texture.get()))));
  pass.reset(target->newCompatibleRenderPassDescriptor());
  target->setRenderPassDescriptor(pass.get());
  QVERIFY(target->create());

  std::unique_ptr<QRhiBuffer> camera, uniform;
  quint32 cameraBytes = 0, previewBytes = 0;
  QVERIFY(device.context.ensureBuffer(camera, 256, cameraBytes, QRhiBuffer::UniformBuffer));
  QVERIFY(device.context.ensureBuffer(uniform, kPreviewUboBytes, previewBytes, QRhiBuffer::UniformBuffer));
  std::unique_ptr<QRhiShaderResourceBindings> srb(rhi->newShaderResourceBindings());
  srb->setBindings({
      QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage, camera.get()),
      QRhiShaderResourceBinding::uniformBuffer(1, QRhiShaderResourceBinding::VertexStage, uniform.get())});
  QVERIFY(srb->create());

  // Read vColor before lighting using the production unlit fragment shader.
  // Each pair of template vertices samples one full instance as a line.
  const std::array<PreviewTemplateVertex, 2> bead{{{0, 0, 1, 0, 1, 0}, {1, 0, 1, 0, 1, 0}}};
  const std::array<PreviewTemplateVertex, 2> marker{{{-0.5f, 0, 0, 0, 1, 0}, {0.5f, 0, 0, 0, 1, 0}}};
  const auto &line = previewLineTemplateT();
  struct Probe {
    QString shader;
    QRhiVertexInputLayout layout;
    PreviewGpuCache::Stream PreviewGpuCache::Entry::*stream;
    const void *vertices;
    quint32 bytes;
    std::unique_ptr<QRhiBuffer> buffer;
    std::unique_ptr<QRhiGraphicsPipeline> pipeline;
  };
  Probe probes[] = {
      {QStringLiteral("gcode_instanced"), previewExtrusionInputLayout(), &PreviewGpuCache::Entry::extrusions,
       bead.data(), sizeof(bead), {}, {}},
      {QStringLiteral("gcode_lines"), previewLineInputLayout(), &PreviewGpuCache::Entry::lines,
       line.data(), sizeof(line), {}, {}},
      {QStringLiteral("gcode_markers"), previewMarkerInputLayout(), &PreviewGpuCache::Entry::markers,
       marker.data(), sizeof(marker), {}, {}}};
  const QShader fragment = device.context.loadShader(QStringLiteral(":/rhi_viewport/shaders/gcode_lines.frag.qsb"));
  QVERIFY2(fragment.isValid(), "PreviewToolpathGeometryTests requires owzx_viewport_shaders");
  for (auto &probe : probes) {
    QVERIFY((cache.active()->*probe.stream).buffer);
    quint32 bytes = 0;
    QVERIFY(device.context.ensureBuffer(probe.buffer, probe.bytes, bytes, QRhiBuffer::VertexBuffer));
    const auto vertex = device.context.loadShader(
        QStringLiteral(":/rhi_viewport/shaders/%1.vert.qsb").arg(probe.shader));
    QVERIFY(vertex.isValid());
    probe.pipeline.reset(rhi->newGraphicsPipeline());
    probe.pipeline->setTopology(QRhiGraphicsPipeline::Lines);
    probe.pipeline->setShaderStages({{QRhiShaderStage::Vertex, vertex}, {QRhiShaderStage::Fragment, fragment}});
    probe.pipeline->setShaderResourceBindings(srb.get());
    probe.pipeline->setVertexInputLayout(probe.layout);
    probe.pipeline->setRenderPassDescriptor(pass.get());
    QVERIFY2(probe.pipeline->create(), qPrintable(probe.shader));
  }
  QMatrix4x4 mvp = rhi->clipSpaceCorrMatrix();
  mvp.ortho(0.f, float(size.width()), -1.f, 1.f, -10.f, 10.f);
  QMatrix4x4 view;
  view.translate(0, 0, -5);
  std::array<float, 64> cameraData{};
  std::copy_n(mvp.constData(), 16, cameraData.data());
  std::copy_n(view.constData(), 16, cameraData.data() + 20);

  PreviewPackOptions opt;
  opt.showTravelMoves = opt.showWipeMoves = opt.showRetractMoves = opt.showUnretractMoves = true;
  for (int id = 0; id <= 254; ++id)
    opt.configuredExtruderColors << QColor(id, 255 - id, (id * 73) % 256).name();
  PreviewViewState state;
  bool first = true;
  const auto check = [&](int mode, int moveEnd) {
    opt.viewMode = mode;
    const auto cpu = PreviewGeometryBuilder::packSegments(*package, opt);
    QVERIFY(cpu.gcv1Data.size() > 8);
    state.viewMode = mode;
    state.minValue = cpu.minValue;
    state.maxValue = cpu.maxValue;
    state.moveCount = package->moveCount;
    state.fullColor = opt.fullColor;
    state.currentTopLayer = opt.currentTopLayer;
    state.dimPreviousLayers = opt.dimPreviousLayers;
    state.showTravelMoves = opt.showTravelMoves;
    state.showWipeMoves = opt.showWipeMoves;
    state.showRetractMoves = opt.showRetractMoves;
    state.showUnretractMoves = opt.showUnretractMoves;
    state.showSeamMarks = opt.showSeamMarks;
    state.showToolChanges = opt.showToolChanges;
    state.configureTools(opt.configuredExtruderColors, opt.extruderVisibility);
    std::array<char, kPreviewUboBytes> raw;
    fillPreviewUbo(raw.data(), state, 0, package->layerCount - 1, moveEnd, {}, size.height());

    QRhiCommandBuffer *cb = nullptr;
    QCOMPARE(rhi->beginOffscreenFrame(&cb), QRhi::FrameOpSuccess);
    auto *updates = rhi->nextResourceUpdateBatch();
    if (first) {
      for (const auto &probe : probes)
        updates->uploadStaticBuffer(probe.buffer.get(), 0, probe.bytes, probe.vertices);
      first = false;
    }
    updates->updateDynamicBuffer(camera.get(), 0, sizeof(cameraData), cameraData.data());
    updates->updateDynamicBuffer(uniform.get(), 0, quint32(raw.size()), raw.data());
    cb->beginPass(target.get(), Qt::transparent, {1.f, 0}, updates);
    for (const auto &probe : probes) {
      cb->setGraphicsPipeline(probe.pipeline.get());
      cb->setShaderResources(srb.get());
      cb->setViewport({0, 0, float(size.width()), float(size.height())});
      const auto &stream = cache.active()->*probe.stream;
      const QRhiCommandBuffer::VertexInput inputs[] = {{probe.buffer.get(), 0}, {stream.buffer.get(), 0}};
      cb->setVertexInput(0, 2, inputs);
      cb->draw(2, stream.count);
    }
    QRhiReadbackResult result;
    auto *reads = rhi->nextResourceUpdateBatch();
    reads->readBackTexture(QRhiReadbackDescription(texture.get()), &result);
    cb->endPass(reads);
    QCOMPARE(rhi->endOffscreenFrame(), QRhi::FrameOpSuccess);
    QCOMPARE(result.pixelSize, size);
    QCOMPARE(result.data.size(), size.width() * size.height() * 4);
    comparePreviewColors(result, cpu.gcv1Data, mode, package->moveCount, moveEnd);
  };
  for (int mode = 0; mode < PreviewVT_ModeCount; ++mode)
    check(mode, package->moveCount);
  package = plateB;
  QVERIFY(device.submit(cache, package));
  QVERIFY(!cache.activity().hit);
  auto paletteA = opt.configuredExtruderColors;
  opt.configuredExtruderColors[0] = QStringLiteral("#f025c0");
  opt.configuredExtruderColors[254] = QStringLiteral("#08ff04");
  check(PreviewVT_Filament, package->moveCount);
  package = plateA;
  QVERIFY(device.submit(cache, package));
  QVERIFY(cache.activity().hit);
  QCOMPARE(cache.activity().uploads, 0u);
  QCOMPARE(cache.activity().builds, 0u);
  opt.configuredExtruderColors = paletteA;
  check(PreviewVT_Filament, package->moveCount);

  opt.extruderVisibility = {{0, false}, {16, false}, {31, false}, {63, false}, {254, false}};
  for (int mode : {PreviewVT_Filament, PreviewVT_Tool, PreviewVT_Summary})
    check(mode, package->moveCount);
  opt.configuredExtruderColors[32] = QStringLiteral("#0c14fe");
  check(PreviewVT_Filament, package->moveCount);
  opt.showTravelMoves = opt.showRetractMoves = opt.showToolChanges = false;
  opt.extruderVisibility = {{32, false}};
  check(PreviewVT_Filament, package->moveCount);
  opt.showTravelMoves = opt.showRetractMoves = opt.showToolChanges = true;
  opt.showWipeMoves = opt.showUnretractMoves = opt.showSeamMarks = false;
  check(PreviewVT_Filament, package->moveCount);
  opt.fullColor = false;
  opt.currentMove = package->moveCount - 1;
  opt.currentTopLayer = package->layerCount - 1;
  check(PreviewVT_Summary, opt.currentMove);
  opt.dimPreviousLayers = true;
  check(PreviewVT_Tool, opt.currentMove);
  QCOMPARE(cache.active()->extrusions.buffer.get(), initialBuffer);
}

void PreviewToolpathGeometryTests::gpuSceneSurface_data()
{
  QTest::addColumn<QString>("shader");
  QTest::newRow("msaa-volume-edge") << QStringLiteral("model_p3");
  QTest::newRow("world-parallax") << QStringLiteral("texture_displacement_shaded");
  QTest::newRow("model_lit-ggx") << QStringLiteral("model_lit");
  for (const char *name : {"model_lit", "model_p3", "model_p3i", "texture_displacement_uvcheck",
                           "texture_displacement_shaded", "bold_line", "ground_shadow",
                           "gcode_markers", "model_instanced", "bed_texture"})
    QTest::newRow(name) << QString::fromLatin1(name);
}

void PreviewToolpathGeometryTests::gpuSceneSurface()
{
  QFETCH(QString, shader);
  PreviewDevice device;
  auto *rhi = device.rhi.get();
  QVERIFY(rhi);
#ifdef Q_OS_MACOS
  QCOMPARE(rhi->backend(), QRhi::Metal);
  QVERIFY(rhi->supportedSampleCounts().contains(4));
#endif
  const bool edge = QByteArray(QTest::currentDataTag()) == "msaa-volume-edge";
  const bool bed = shader == "bed_texture";
  const bool parallax = QByteArray(QTest::currentDataTag()) == "world-parallax";
  const bool gloss = QByteArray(QTest::currentDataTag()) == "model_lit-ggx";
  const bool marker = shader == "gcode_markers";
  const bool mirror = shader == "model_instanced";
  const bool shadow = shader == "ground_shadow";
  const bool grid = shader == "bold_line";
  const bool lit = shader == "model_lit";
  const bool indexed = shader == "model_p3i";
  const bool relief = shader.endsWith("shaded");
  const bool checker = shader.endsWith("uvcheck");
  const bool surface = checker || relief;
  const QSize size(64, 64);
  const int samples = rhi->supportedSampleCounts().contains(4) ? 4 : 1;
  std::unique_ptr<QRhiTexture> image(rhi->newTexture(QRhiTexture::RGBA8, size, 1,
      QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
  std::unique_ptr<QRhiRenderBuffer> msaa, depth(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, size, samples));
  QVERIFY(image->create() && depth->create());
  QRhiColorAttachment attachment(image.get());
  if (samples > 1) {
    msaa.reset(rhi->newRenderBuffer(QRhiRenderBuffer::Color, size, samples, {}, QRhiTexture::RGBA8));
    QVERIFY(msaa->create());
    attachment = QRhiColorAttachment(msaa.get());
    attachment.setResolveTexture(image.get());
  }
  std::unique_ptr<QRhiRenderPassDescriptor> pass;
  std::unique_ptr<QRhiTextureRenderTarget> target(rhi->newTextureRenderTarget({attachment, depth.get()}));
  pass.reset(target->newCompatibleRenderPassDescriptor());
  target->setRenderPassDescriptor(pass.get());
  QVERIFY(target->create());

  using A = QRhiVertexInputAttribute;
  QRhiVertexInputLayout layout;
  QVector<float> data;
  for (int corner : {0, 1, 2, 2, 1, 3}) {
    const float u = float(corner & 1), v = float(corner >> 1);
    if (gloss) {
      // At the centre the interpolated normal bisects key light and view.
      // Render the same arc three pixels wide and then fully resolved.
      const auto half = (QVector3D(-.42f,.62f,.66f).normalized() + QVector3D(0,0,1)).normalized();
      const auto tangent = QVector3D::crossProduct(half, QVector3D(0,1,0)).normalized();
      const auto n = (half + tangent * (2*u-1)).normalized();
      data << (2*u-1) << (2*v-1) << -1.f << 0.f << 0.f << 0.f << 1.f
           << n.x() << n.y() << n.z();
    } else if (marker) {
      // Hold the probe coverage fixed while changing the physical diameter
      // in PreviewBlock. Opposing normals expose under-resolved facet contrast.
      data << (2*u-1) << (2*v-1) << 0.f << (2*u-1) << 0.f << .3f
           << 0.f << 0.f << -1.f << 1.f << .6f << .6f << .6f << 0.f
           << 0.f << 2.f << 0.f << 1.f;
    } else if (mirror) {
      data << (2*u-1) << (2*v-1) << -1.f << .95f << 0.f << .31225f
           << -1.f << 0.f << 0.f << 0.f << 0.f << 1.f << 0.f << 0.f
           << 0.f << 0.f << 1.f << 0.f << 0.f << 0.f << 0.f << 1.f
           << .45f << .45f << .45f << 1.f << 0.f << 0.f << 0.f << 0.f;
    } else if (bed) {
      // More texels per pixel than the anisotropic tap budget, with zero
      // minor-axis derivative. Sampling only level zero aliases these stripes.
      data << (2*u-1) << (2*v-1) << -1.f << (32*u + .5f/64) << 0.f;
    } else if (shadow) {
      data << (2*u-1) << (2*v-1) << -1.f << u << v << (1.f/64);
    } else if (grid) {
      // One endpoint is on the eye plane (W=0). The visible portion starts at X=0.
      data << -1.f << .25f << 0.f << 1.f << .25f << -2.f << u << (2*v-1)
           << 1.f << 1.f << 1.f << 1.f << 10.f;
    } else {
      data << (edge && u > 0 ? 1.f/128 : 2*u-1) << (2*v-1) << -1.f;
      if (surface)
        data << u << v << 1.f;
      else
        data << .45f << .45f << .45f << 1.f;
      if (lit)
        data << .95f << 0.f << .31225f;
    }
  }
  layout.setBindings({{quint32(data.size() / 6 * sizeof(float))}});
  if (marker)
    layout.setAttributes({{0,0,A::Float3,0}, {0,1,A::Float3,12}, {0,2,A::Float4,24},
                          {0,3,A::Float4,40}, {0,4,A::Float4,56}});
  else if (mirror)
    layout.setAttributes({{0,0,A::Float3,0}, {0,7,A::Float3,12}, {0,1,A::Float4,24},
                          {0,2,A::Float4,40}, {0,3,A::Float4,56}, {0,4,A::Float4,72},
                          {0,5,A::Float4,88}, {0,6,A::Float4,104}});
  else if (bed)
    layout.setAttributes({{0,0,A::Float3,0}, {0,1,A::Float2,12}});
  else if (shadow)
    layout.setAttributes({{0,0,A::Float3,0}, {0,1,A::Float3,12}});
  else if (grid)
    layout.setAttributes({{0,0,A::Float3,0}, {0,1,A::Float3,12}, {0,2,A::Float2,24},
                          {0,3,A::Float4,32}, {0,4,A::Float,48}});
  else if (surface)
    layout.setAttributes({{0,0,A::Float3,0}, {0,1,A::Float2,12}, {0,2,A::Float,20}});
  else if (lit)
    layout.setAttributes({{0,0,A::Float3,0}, {0,1,A::Float4,12}, {0,2,A::Float3,28}});
  else
    layout.setAttributes({{0,0,A::Float3,0}, {0,1,A::Float4,12}});
  std::unique_ptr<QRhiBuffer> vb(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                                data.size() * sizeof(float)));
  auto uniform = [&](int bytes) {
    return std::unique_ptr<QRhiBuffer>(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, bytes));
  };
  auto camera = uniform(256), params = uniform(kPreviewUboBytes), palette = uniform(1040);
  QVERIFY(vb->create() && camera->create() && params->create() && palette->create());
  const QSize textureSize = parallax ? QSize(16, 16) : QSize(1, 1);
  const auto mipFlags = QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips;
  std::unique_ptr<QRhiTexture> height(rhi->newTexture(QRhiTexture::R8, textureSize, 1, mipFlags));
  std::unique_ptr<QRhiTexture> color(rhi->newTexture(QRhiTexture::RGBA8, (shadow || bed) ? size : textureSize, 1, mipFlags));
  std::unique_ptr<QRhiSampler> sampler(rhi->newSampler(QRhiSampler::Linear, QRhiSampler::Linear,
      QRhiSampler::Linear, QRhiSampler::Repeat, QRhiSampler::Repeat));
  using B = QRhiShaderResourceBinding;
  const auto both = B::VertexStage | B::FragmentStage;
  std::unique_ptr<QRhiShaderResourceBindings> bindings(rhi->newShaderResourceBindings());
  if (relief) {
    QVERIFY(height->create() && color->create() && sampler->create());
    bindDisplacementSurface(*bindings, camera.get(), params.get(), height.get(), palette.get(),
                            color.get(), sampler.get());
  } else if (shadow || bed) {
    QVERIFY(color->create() && sampler->create());
    bindings->setBindings({B::uniformBuffer(0, B::VertexStage, camera.get()),
                           B::sampledTexture(1, B::FragmentStage, color.get(), sampler.get())});
  } else if (grid || checker || indexed || marker) {
    bindings->setBindings({B::uniformBuffer(0, both, camera.get()), B::uniformBuffer(1, both, params.get())});
  } else {
    bindings->setBindings({B::uniformBuffer(0, both, camera.get())});
  }
  QVERIFY(bindings->create());
  std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
  pipeline->setSampleCount(samples);
  if (surface)
    configureDisplacementDepth(*pipeline);
  pipeline->setVertexInputLayout(layout);
  const QString path = QStringLiteral(":/rhi_viewport/shaders/") + shader;
  pipeline->setShaderStages({{QRhiShaderStage::Vertex, device.context.loadShader(path + ".vert.qsb")},
                             {QRhiShaderStage::Fragment, device.context.loadShader(path + ".frag.qsb")}});
  pipeline->setShaderResourceBindings(bindings.get());
  pipeline->setRenderPassDescriptor(pass.get());
  QVERIFY(pipeline->create());

  for (int iteration = 0; iteration < 2; ++iteration) {
    QMatrix4x4 projection, view;
    if (grid)
      projection.frustum(-1, 1, -1, 1, 1, 10);
    else
      projection.ortho(-1, 1, -1, 1, 0, 2);
    QMatrix4x4 flip;
    flip.scale(1, iteration ? -1 : 1, 1);
    if (parallax) {
      // Keep the centre point fixed while orbiting in opposite directions.
      view.translate(0, 0, -1);
      view.rotate(iteration ? -30.f : 30.f, 0, 1, 0);
      view.translate(0, 0, 1);
    }
    const auto mvp = flip * rhi->clipSpaceCorrMatrix() * projection * view;
    std::array<float,64> cameraData{};
    std::array<float,kPreviewUboBytes / sizeof(float)> block{};
    std::copy_n(mvp.constData(), 16, cameraData.data());
    std::copy_n(view.constData(), 16, cameraData.data() + 20);
    cameraData[36] = -1;
    if (edge) {
      // The rightmost covered sample is inside the volume, but its pixel
      // centre lies beyond both the mesh and the clipping plane.
      cameraData[48] = 1;
      cameraData[51] = -1.f/128;
    }
    if (marker) {
      block[2] = 1;
      block[11] = 2; // Retract
      block[33*4+1] = iteration ? 64 : 4;
    }
    if (indexed)
      std::copy_n(view.constData(), 16, block.data());
    if (grid)
      block = {64,64,1,.5f,rhi->isClipDepthZeroToOne() ? 0.f : -1.f};
    if (surface) {
      block[11] = 1;
      block[19] = iteration ? 8 : 128;
      if (parallax) {
        block[11] = 0;
        block[12] = .4f;
        block[13] = block[15] = 1;
        block[20] = block[21] = 16;
      }
    }
    QRhiCommandBuffer *cb = nullptr;
    QCOMPARE(rhi->beginOffscreenFrame(&cb), QRhi::FrameOpSuccess);
    auto *updates = rhi->nextResourceUpdateBatch();
    if (!iteration)
      updates->uploadStaticBuffer(vb.get(), data.constData());
    updates->updateDynamicBuffer(camera.get(), 0, sizeof(cameraData), cameraData.data());
    updates->updateDynamicBuffer(params.get(), 0, sizeof(block), block.data());
    if (bed) {
      QImage stripes(size, QImage::Format_RGBA8888);
      for (int y = 0; y < 64; ++y)
        for (int x = 0; x < 64; ++x)
          stripes.setPixelColor(x, y, x % 2 ? Qt::black : Qt::white);
      updates->uploadTexture(color.get(), stripes);
      updates->generateMips(color.get());
    }
    if (shadow) {
      QImage mask(size, QImage::Format_RGBA8888);
      mask.fill(Qt::red);
      for (int y = 32; y < 64; ++y)
        for (int x = 0; x < 64; ++x)
          mask.setPixelColor(x, y, Qt::green);
      updates->uploadTexture(color.get(), mask);
      updates->generateMips(color.get());
    }
    if (relief) {
      QImage h(textureSize, QImage::Format_Grayscale8), c(textureSize, QImage::Format_RGBA8888);
      h.fill(parallax ? 255 : 0);
      c.fill(Qt::red);
      if (parallax) {
        for (int y = 0; y < 16; ++y)
          for (int x = 0; x < 8; ++x)
            c.setPixelColor(x, y, Qt::green);
      }
      updates->uploadTexture(height.get(), h);
      updates->uploadTexture(color.get(), c);
      updates->generateMips(height.get());
      updates->generateMips(color.get());
      std::array<float,260> colors{};
      colors[0] = 1;
      colors[5] = 1;
      colors[256] = parallax ? 2.f : float(iteration);
      updates->updateDynamicBuffer(palette.get(), 0, sizeof(colors), colors.data());
    }
    // The overlay coincides with the base depth exactly.
    cb->beginPass(target.get(), Qt::transparent, {parallax ? 1.f : .5f, 0}, updates);
    cb->setGraphicsPipeline(pipeline.get());
    cb->setShaderResources(bindings.get());
    const float span = gloss ? (iteration ? 63.f : 3.f) : 64.f;
    cb->setViewport({0,0,span,64});
    const QRhiCommandBuffer::VertexInput input(vb.get(), 0);
    cb->setVertexInput(0, 1, &input);
    cb->draw(6);
    QRhiReadbackResult read;
    auto *reads = rhi->nextResourceUpdateBatch();
    reads->readBackTexture(QRhiReadbackDescription(image.get()), &read);
    cb->endPass(reads);
    QCOMPARE(rhi->endOffscreenFrame(), QRhi::FrameOpSuccess);
    QCOMPARE(read.data.size(), 64*64*4);
    QImage pixels(reinterpret_cast<const uchar *>(read.data.constData()), 64, 64, QImage::Format_RGBA8888);
    if (edge) {
      const auto fringe = pixels.pixelColor(32, 27);
      qInfo() << rhi->backendName() << "clip edge" << samples << fringe;
      QCOMPARE(pixels.pixelColor(31, 27).alpha(), 255);
      if (samples == 4)
        QVERIFY(fringe.alpha() > 0 && fringe.alpha() < 255);
      QCOMPARE(pixels.pixelColor(33, 27).alpha(), 0);
      continue;
    }
    if (parallax) {
      // At the shell top the ray moves by ±0.4*tan(30°) in world X.
      const auto hit = pixels.pixelColor(32, 32);
      qInfo() << rhi->backendName() << "parallax" << iteration << hit;
      QCOMPARE(hit.alpha(), 255);
      QVERIFY(iteration ? hit.green() > hit.red() + 80 : hit.red() > hit.green() + 80);
      continue;
    }
    if (gloss) {
      const int peak = pixels.pixelColor(int(span)/2, 12).red();
      qInfo() << rhi->backendName() << "GGX width/peak" << span << peak;
      QVERIFY(iteration ? peak > 40 : (peak > 5 && peak < 32));
      continue;
    }
    if (shadow) {
      const int top = pixels.pixelColor(32, 12).alpha();
      const int bottom = pixels.pixelColor(32, 51).alpha();
      qInfo() << rhi->backendName() << shader << iteration << top << bottom;
      QVERIFY(std::max(top, bottom) >= 110 && std::min(top, bottom) == 0);
      QCOMPARE(top > bottom, rhi->isYUpInFramebuffer() != bool(iteration));
      const int y = top > bottom ? 12 : 51;
      QVERIFY(pixels.pixelColor(0, y).alpha() < 20);
      QVERIFY(pixels.pixelColor(63, y).alpha() < 20);
      continue;
    }
    int low = 255, high = 0, covered = 0;
    for (int y = 0; y < 64; ++y) {
      for (int x = 0; x < 64; ++x) {
        const QColor pixel = pixels.pixelColor(x,y);
        if (grid && pixel.alpha() > 16) {
          QVERIFY(x >= 31 && x <= 49);
          ++covered;
        } else if (!grid && y == 27 && x >= 4 && x < 60) {
          QCOMPARE(pixel.alpha(), 255);
          low = std::min(low, pixel.red());
          high = std::max(high, pixel.red());
        }
      }
    }
    qInfo() << rhi->backendName() << samples << shader << iteration << low << high << covered;
    if (grid) {
      QVERIFY(covered >= 12 && covered <= 50);
    } else if (marker) {
      if (iteration)
        QVERIFY(high - low > 30);
      else
        QVERIFY(low >= 129 && high <= 131);
    } else if (checker && iteration) {
      QVERIFY(high - low > 100);
    } else {
      QVERIFY(high - low <= 2);
      QVERIFY(low > 30);
      if (bed)
        QVERIFY(low >= 126 && high <= 129);
      if (checker)
        QVERIFY(low >= 103 && high <= 107);
      if (relief) {
        QVERIFY(low > 115);
        QVERIFY(iteration ? pixels.pixelColor(32,32).green() < 10 : pixels.pixelColor(32,32).green() > 115);
      }
    }
  }
}

void PreviewToolpathGeometryTests::gpuBeadLighting_filtersDenseProfiles_data()
{
  QTest::addColumn<bool>("top");
  QTest::newRow("wall-ortho") << false;
  QTest::newRow("top-perspective") << true;
}

void PreviewToolpathGeometryTests::gpuBeadLighting_filtersDenseProfiles()
{
  QFETCH(bool, top);
  // Parallel passes viewed head-on. At constant role and orientation the
  // low-pass result should vary only slowly with the perspective view ray.
  // Use binary-exact dimensions to avoid real gaps between adjacent beads.
  constexpr int count = 151;
  constexpr float width = 0.5f, height = 0.25f;
  const float spacing = top ? width : height;
  auto package = std::make_shared<PreviewRenderPackage>();
  package->resultId = 1;
  package->plateResultKey = 0;
  package->moveCount = count;
  package->layerCount = top ? 1 : count;
  for (int i = 0; i < count; ++i) {
    const float y = top ? (i - count / 2) * width : 0.f;
    const float z = top ? height : (i + 1) * height;
    const float x = i % 2 ? -40.f : 40.f;
    auto segment = makeSeg(PreviewKindExtrude, x, y, z, -x, y, z, width, height, top ? 0 : i, i);
    segment.role = 4;
    package->segments.push_back(segment);
  }

  PreviewDevice device;
  auto *rhi = device.rhi.get();
  QVERIFY(rhi);
  PreviewGpuCache cache;
  QVERIFY(device.submit(cache, package));
  const auto &stream = cache.active()->extrusions;
  QCOMPARE(stream.count, quint32(count));
  const auto mesh = previewExtrusionTemplateForUpload(rhi->backend());
  const QSize size(64, 64);
  const int samples = rhi->supportedSampleCounts().contains(4) ? 4 : 1;
  std::unique_ptr<QRhiTexture> image(rhi->newTexture(QRhiTexture::RGBA8, size, 1,
      QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
  std::unique_ptr<QRhiRenderBuffer> msaa, depth(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, size, samples));
  QVERIFY(image->create() && depth->create());
  QRhiColorAttachment attachment(image.get());
  if (samples > 1) {
    msaa.reset(rhi->newRenderBuffer(QRhiRenderBuffer::Color, size, samples, {}, QRhiTexture::RGBA8));
    QVERIFY(msaa->create());
    attachment = QRhiColorAttachment(msaa.get());
    attachment.setResolveTexture(image.get());
  }
  std::unique_ptr<QRhiRenderPassDescriptor> pass;
  std::unique_ptr<QRhiTextureRenderTarget> target(rhi->newTextureRenderTarget({attachment, depth.get()}));
  pass.reset(target->newCompatibleRenderPassDescriptor());
  target->setRenderPassDescriptor(pass.get());
  QVERIFY(target->create());

  auto vertices = RhiDeviceContext::createImmutableGeometry(rhi, QRhiBuffer::VertexBuffer, mesh.vertexBytes);
  auto indices = RhiDeviceContext::createImmutableGeometry(rhi, QRhiBuffer::IndexBuffer, mesh.indexBytes);
  QVERIFY(vertices && indices);
  if (rhi->backend() == QRhi::Metal && rhi->isFeatureSupported(QRhi::Compute)) {
    QCOMPARE(vertices->nativeBuffer().slotCount, 1);
    QCOMPARE(indices->nativeBuffer().slotCount, 1);
  }
  std::unique_ptr<QRhiBuffer> camera(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, 256));
  std::unique_ptr<QRhiBuffer> uniform(rhi->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, kPreviewUboBytes));
  QVERIFY(camera->create() && uniform->create());
  std::unique_ptr<QRhiShaderResourceBindings> bindings(rhi->newShaderResourceBindings());
  bindings->setBindings({
      QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage
          | QRhiShaderResourceBinding::FragmentStage, camera.get()),
      QRhiShaderResourceBinding::uniformBuffer(1, QRhiShaderResourceBinding::VertexStage, uniform.get())});
  QVERIFY(bindings->create());
  std::unique_ptr<QRhiGraphicsPipeline> pipeline(rhi->newGraphicsPipeline());
  pipeline->setSampleCount(samples);
  pipeline->setDepthTest(true);
  pipeline->setDepthWrite(true);
  pipeline->setCullMode(QRhiGraphicsPipeline::Back);
  pipeline->setVertexInputLayout(previewExtrusionInputLayout());
  pipeline->setShaderStages({
      {QRhiShaderStage::Vertex, device.context.loadShader(QStringLiteral(":/rhi_viewport/shaders/gcode_instanced.vert.qsb"))},
      {QRhiShaderStage::Fragment, device.context.loadShader(QStringLiteral(":/rhi_viewport/shaders/gcode_instanced.frag.qsb"))}});
  pipeline->setShaderResourceBindings(bindings.get());
  pipeline->setRenderPassDescriptor(pass.get());
  QVERIFY(pipeline->create());

  QMatrix4x4 view;
  if (top)
    view.lookAt({0, 80, 0}, {0, 0, 0}, {0, 0, -1});
  else
    view.translate(0, -0.5f * count * height, -80);
  std::array<char, kPreviewUboBytes> raw;
  fillPreviewUbo(raw.data(), PreviewViewState{}, 0, count - 1, count, {}, size.height());
  for (bool close : {false, true}) {
    // Incommensurate sampling at 0.55 px per bead, then zoom to 16 px.
    const float halfSpan = (close ? 2.f : 58.5f) * spacing;
    QMatrix4x4 projection;
    if (top) {
      const float h = halfSpan / 80.f;
      projection.frustum(-h, h, -h, h, 1.f, 200.f);
    } else {
      projection.ortho(-halfSpan, halfSpan, -halfSpan, halfSpan, 1.f, 200.f);
    }
    QMatrix4x4 flip;
    flip.scale(1, -1, 1);
    const auto mvp = flip * rhi->clipSpaceCorrMatrix() * projection * view;
    std::array<float, 64> data{};
    std::copy_n(mvp.constData(), 16, data.data());
    std::copy_n(view.constData(), 16, data.data() + 20);
    data[36] = -1.f; // No print-volume tint.
    QRhiCommandBuffer *cb = nullptr;
    QCOMPARE(rhi->beginOffscreenFrame(&cb), QRhi::FrameOpSuccess);
    auto *updates = rhi->nextResourceUpdateBatch();
    if (!close) {
      const auto initialize = [&](QRhiBuffer *buffer, const void *source, quint32 bytes) {
        if (auto lease = RhiDeviceContext::initialWriteMapping(buffer))
          std::memcpy(lease.get(), source, bytes);
        else
          updates->uploadStaticBuffer(buffer, source);
      };
      initialize(vertices.get(), mesh.vertices, mesh.vertexBytes);
      initialize(indices.get(), mesh.indices, mesh.indexBytes);
      updates->updateDynamicBuffer(uniform.get(), 0, kPreviewUboBytes, raw.data());
    }
    updates->updateDynamicBuffer(camera.get(), 0, sizeof(data), data.data());
    cb->beginPass(target.get(), Qt::transparent, {1, 0}, updates);
    cb->setGraphicsPipeline(pipeline.get());
    cb->setShaderResources(bindings.get());
    cb->setViewport({0, 0, float(size.width()), float(size.height())});
    const QRhiCommandBuffer::VertexInput inputs[] = {{vertices.get(), 0}, {stream.buffer.get(), 0}};
    cb->setVertexInput(0, 2, inputs, indices.get(), 0, QRhiCommandBuffer::IndexUInt16);
    cb->drawIndexed(mesh.indexBytes / sizeof(std::uint16_t), stream.count);
    QRhiReadbackResult read;
    auto *reads = rhi->nextResourceUpdateBatch();
    reads->readBackTexture(QRhiReadbackDescription(image.get()), &read);
    cb->endPass(reads);
    QCOMPARE(rhi->endOffscreenFrame(), QRhi::FrameOpSuccess);
    QCOMPARE(read.pixelSize, size);
    QCOMPARE(read.data.size(), size.width() * size.height() * 4);
    const QImage pixels(reinterpret_cast<const uchar *>(read.data.constData()),
                        size.width(), size.height(), QImage::Format_RGBA8888);
    int minRed = 255, maxRed = 0, maxStep = 0;
    for (int y = 8; y < size.height() - 8; ++y) {
      const auto pixel = pixels.pixelColor(32, y);
      QCOMPARE(pixel.alpha(), 255);
      QVERIFY(pixel.red() > pixel.green());
      minRed = std::min(minRed, pixel.red());
      maxRed = std::max(maxRed, pixel.red());
      maxStep = std::max(maxStep, std::abs(pixel.red() - pixels.pixelColor(32, y - 1).red()));
    }
    const QString metrics = QStringLiteral("%1x MSAA, red range %2..%3, max adjacent step %4")
        .arg(samples).arg(minRed).arg(maxRed).arg(maxStep);
    if (close)
      QVERIFY2(maxRed - minRed > 10, qPrintable(metrics));
    else
      QVERIFY2(maxStep <= 3, qPrintable(metrics)); // Perspective gradient plus RGBA8 rounding.
  }
}

void PreviewToolpathGeometryTests::metalPasses_preserveColorAndDepth()
{
  // Exercise exact boundaries and a fragmented mixed-stream tail everywhere.
  PreviewPassBudget budget;
  QCOMPARE(budget.take(62501, 96), 62500u);
  QCOMPARE(budget.take(1, 2), 0u);
  budget.restart();
  QCOMPARE(budget.take(62499, 96), 62499u);
  QCOMPARE(budget.take(15, 2), 15u);
  QCOMPARE(budget.take(2, 36), 1u);
  QCOMPARE(budget.take(1, 36), 0u);
#ifdef Q_OS_MACOS
  // A near red left half, a farther green full screen, then a blue back
  // plane. If either intermediate color or depth is discarded the pixels
  // fail. Use the same renderbuffer formats as the Quick auto target.
  for (int generation = 0; generation < 2; ++generation) {
    PreviewDevice dev;
    auto *rhi = dev.rhi.get();
    QVERIFY(rhi);
    QCOMPARE(rhi->backend(), QRhi::Metal);
    MetalPreviewPasses passes;
    PreviewGpuCache::Entry entry;
    entry.extrusions.count = 1'200'000;
    entry.extrusions.layers = {{0, 0, 62'500, 0}, {1, 62'500, 337'500, 62'500}, {2, 400'000, 800'000, 400'000}};
    for (int side : {32, 64}) {
      QSize size(side, side);
      std::unique_ptr<QRhiTexture> output(rhi->newTexture(QRhiTexture::RGBA8, size, 1,
          QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
      std::unique_ptr<QRhiRenderBuffer> color(rhi->newRenderBuffer(
          QRhiRenderBuffer::Color, size, 4, {}, QRhiTexture::RGBA8));
      std::unique_ptr<QRhiRenderBuffer> depth(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, size, 4));
      QVERIFY(output->create() && color->create() && depth->create());
      QRhiColorAttachment attachment(color.get());
      attachment.setResolveTexture(output.get());
      std::unique_ptr<QRhiRenderPassDescriptor> rp;
      std::unique_ptr<QRhiTextureRenderTarget> base(rhi->newTextureRenderTarget({attachment, depth.get()}));
      rp.reset(base->newCompatibleRenderPassDescriptor());
      base->setRenderPassDescriptor(rp.get());
      QVERIFY(base->create());
      QCOMPARE(base->sampleCount(), 4);
      entry.lines.layers = entry.markers.layers = {{0, 0, 2, 0}};
      entry.lines.count = entry.markers.count = 2;
      PreviewViewState view;
      view.showTravelMoves = view.showWipeMoves = view.showRetractMoves = false;
      view.showUnretractMoves = view.showSeamMarks = view.showToolChanges = false;
      const auto prepare = [&](int end) {
        return passes.prepare(rhi, base.get(), output.get(), depth.get(), &entry, 0, 2, end, &view);
      };
      QCOMPARE(prepare(11), static_cast<QRhiRenderTarget *>(base.get()));
      QCOMPARE(passes.ranges(0).size(), size_t(1));
      QCOMPARE(passes.ranges(0).front().instanceCount, 11u);
      QVERIFY(passes.ranges(1).empty() && passes.ranges(2).empty());
      view.showTravelMoves = view.showSeamMarks = true;
      QVERIFY(prepare(11));
      QVERIFY(!passes.ranges(1).empty() && !passes.ranges(2).empty());
      QVERIFY(prepare(0));
      QVERIFY(passes.ranges(0).empty() && passes.ranges(1).empty() && passes.ranges(2).empty());
      entry.lines.layers.clear();
      entry.markers.layers.clear();
      entry.lines.count = entry.markers.count = 0;
      QCOMPARE(passes.prepare(rhi, base.get(), output.get(), depth.get(), &entry, 0, 0),
               static_cast<QRhiRenderTarget *>(base.get()));
      auto *target = passes.prepare(rhi, base.get(), output.get(), depth.get(), &entry, 0, 2);
      QVERIFY(target && target != base.get());
      QCOMPARE(target->sampleCount(), 4);
      QCOMPARE(passes.prepare(rhi, base.get(), output.get(), depth.get(), &entry, 0, 1), target);
      QVERIFY(passes.split());
      QCOMPARE(passes.take(400000, 96), 62500u);
      QCOMPARE(passes.prepare(rhi, base.get(), output.get(), depth.get(), &entry, 0, 2), target);
      const float vertices[][7] = {
        {-1,-1,.2f,1,0,0,1}, {3,-1,.2f,1,0,0,1}, {-1,3,.2f,1,0,0,1},
        {-1,-1,.5f,0,1,0,1}, {3,-1,.5f,0,1,0,1}, {-1,3,.5f,0,1,0,1},
        {-1,-1,.8f,0,0,1,1}, {3,-1,.8f,0,0,1,1}, {-1,3,.8f,0,0,1,1}
      };
      std::unique_ptr<QRhiBuffer> vb(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, sizeof(vertices)));
      std::unique_ptr<QRhiBuffer> ub(rhi->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::UniformBuffer, 64));
      QVERIFY(vb->create() && ub->create());
      std::unique_ptr<QRhiShaderResourceBindings> srb(rhi->newShaderResourceBindings());
      srb->setBindings({QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage, ub.get())});
      QVERIFY(srb->create());
      QRhiVertexInputLayout layout;
      layout.setBindings({{28}});
      layout.setAttributes({{0, 0, QRhiVertexInputAttribute::Float3, 0},
                            {0, 1, QRhiVertexInputAttribute::Float4, 12}});
      std::unique_ptr<QRhiGraphicsPipeline> ps(rhi->newGraphicsPipeline());
      ps->setSampleCount(4);
      ps->setDepthTest(true);
      ps->setDepthWrite(true);
      ps->setDepthOp(QRhiGraphicsPipeline::Less);
      ps->setShaderStages({
        {QRhiShaderStage::Vertex, dev.context.loadShader(QStringLiteral(":/rhi_viewport/shaders/rhi_viewport.vert.qsb"))},
        {QRhiShaderStage::Fragment, dev.context.loadShader(QStringLiteral(":/rhi_viewport/shaders/rhi_viewport.frag.qsb"))}});
      ps->setShaderResourceBindings(srb.get());
      ps->setVertexInputLayout(layout);
      ps->setRenderPassDescriptor(rp.get());
      QVERIFY(ps->create());
      QRhiCommandBuffer *cb = nullptr;
      QCOMPARE(rhi->beginOffscreenFrame(&cb), QRhi::FrameOpSuccess);
      auto *updates = rhi->nextResourceUpdateBatch();
      const QMatrix4x4 identity;
      updates->uploadStaticBuffer(vb.get(), vertices);
      updates->uploadStaticBuffer(ub.get(), identity.constData());
      QRhiReadbackResult read;
      const QRhiCommandBuffer::VertexInput binding(vb.get(), 0);
      for (int i = 0; i < 20; ++i) {
        if (i) target = passes.resume();
        cb->beginPass(target, Qt::black, {1, 0}, i ? nullptr : updates);
        cb->setGraphicsPipeline(ps.get());
        cb->setShaderResources(srb.get());
        cb->setViewport({0, 0, float(i ? side : side / 2), float(side)});
        cb->setVertexInput(0, 1, &binding);
        cb->draw(3, 1, 3 * qMin(i, 2));
        const auto n = passes.take(1200000 - i * 62500, 96);
        if (i != 19) {
          cb->endPass();
        } else {
          auto *reads = rhi->nextResourceUpdateBatch();
          reads->readBackTexture(QRhiReadbackDescription(output.get()), &read);
          cb->endPass(reads);
        }
        QCOMPARE(n, i == 19 ? 12500u : 62500u);
      }
      QCOMPARE(rhi->endOffscreenFrame(), QRhi::FrameOpSuccess);
      QCOMPARE(read.pixelSize, size);
      QCOMPARE(read.data.size(), side * side * 4);
      QImage img(reinterpret_cast<const uchar *>(read.data.constData()), side, side, QImage::Format_RGBA8888);
      QCOMPARE(img.pixelColor(side / 4, side / 2), QColor(Qt::red));
      QCOMPARE(img.pixelColor(side * 3 / 4, side / 2), QColor(Qt::green));
      QCOMPARE(passes.prepare(rhi, base.get(), output.get(), depth.get(), nullptr, 0, 0),
               static_cast<QRhiRenderTarget *>(base.get()));
      QVERIFY(!passes.split());
    }
  }
#endif
}

void PreviewToolpathGeometryTests::gpuCache_reusesThreeStreamsAcrossPlateSwitches_data()
{
  QTest::addColumn<bool>("deferRead");
  QTest::newRow("read-before-switch") << false;
  QTest::newRow("first-read-after-switch") << true;
}

void PreviewToolpathGeometryTests::gpuCache_reusesThreeStreamsAcrossPlateSwitches()
{
  QFETCH(bool, deferRead);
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
  const std::atomic_bool cancelled{false};
  const auto initial = buildPreviewUpload(*store.previewSnapshot()->package, cancelled);
  std::array<QByteArray, 3> original, other, restored;
  // A cache entry can be published without any stream having been bound yet.
  // Leave its first use until A is reactivated after B.
  QVERIFY(device.submit(gpu, store.previewSnapshot()->package, deferRead ? nullptr : &original));
  QCOMPARE(gpu.activity().builds, 1u);
  QCOMPARE(gpu.activity().uploads, 3u);
  QCOMPARE(gpu.activity().uploadBytes, 2 * sizeof(GpuToolpathInstance)
           + sizeof(GpuPreviewLineInstance) + sizeof(GpuPreviewMarkerInstance));
#if defined(Q_OS_MACOS) && defined(__aarch64__)
  QCOMPARE(gpu.activity().directBytes, gpu.activity().uploadBytes);
#else
  if (device.rhi->backend() != QRhi::Metal)
    QCOMPARE(gpu.activity().directBytes, 0ULL);
#endif
  const auto *first = gpu.active();
  auto *extrusions = first->extrusions.buffer.get();
  auto *lines = first->lines.buffer.get();
  auto *markers = first->markers.buffer.get();
  for (auto *buffer : {extrusions, lines, markers}) {
    QVERIFY(buffer);
    QCOMPARE(buffer->type(), QRhiBuffer::Immutable);
    QVERIFY(buffer->usage().testFlag(QRhiBuffer::VertexBuffer));
  }
  QCOMPARE(initial.extrusions.bytes.size(), qsizetype(2 * sizeof(GpuToolpathInstance)));
  QCOMPARE(initial.lines.bytes.size(), qsizetype(sizeof(GpuPreviewLineInstance)));
  QCOMPARE(initial.markers.bytes.size(), qsizetype(sizeof(GpuPreviewMarkerInstance)));

  store.publishPreviewSnapshot(cpu.find(b).package, QByteArray{});
  QVERIFY(device.submit(gpu, store.previewSnapshot()->package, &other));
  QVERIFY(!gpu.activity().hit);
  QCOMPARE(gpu.entryCount(), 2u);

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
  QCOMPARE(restored[0], initial.extrusions.bytes);
  QCOMPARE(restored[1], initial.lines.bytes);
  QCOMPARE(restored[2], initial.markers.bytes);
  for (size_t i = 0; i < restored.size(); ++i) {
    if (!deferRead)
      QCOMPARE(restored[i], original[i]);
    QVERIFY(restored[i] != other[i]);
  }
  // Metal's nativeBuffer() may flush pending updates for slotted buffers.
  // Inspect the slot count only after the actual QRhi readback.
  if (device.rhi->backend() == QRhi::Metal && device.rhi->isFeatureSupported(QRhi::Compute)) {
    for (auto *buffer : {extrusions, lines, markers})
      QCOMPARE(buffer->nativeBuffer().slotCount, 1);
  }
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

void PreviewToolpathGeometryTests::gpuCache_stagingIsDeferredAndRequestBound()
{
  auto device = std::make_unique<PreviewDevice>();
  QVERIFY(device->rhi);
  PreviewGpuCache gpu;
  const auto a = platePackage(7, 11, 10.f);
  const auto b = platePackage(7, 11, 50.f);
  // Identical numeric ids in two documents. The first batch must not
  // synchronously build, enqueue or expose data from the abandoned A.
  QVERIFY(!device->submitFrame(gpu, a));
  QVERIFY(gpu.pending());
  QVERIFY(!gpu.active());
  QCOMPARE(gpu.activity().uploads, 0u);
  QVERIFY(!device->submitFrame(gpu, b));
  QVERIFY(gpu.pending());
  std::array<QByteArray, 3> bytes;
  QVERIFY(device->submit(gpu, b, &bytes));
  QVERIFY(!gpu.pending());
  QCOMPARE(gpu.active()->source.lock(), b);
  QCOMPARE(gpu.activity().uploads, 3u);
  QCOMPARE(gpu.entryCount(), 1u);
  GpuToolpathInstance first;
  QVERIFY(bytes[0].size() >= qsizetype(sizeof(first)));
  std::memcpy(&first, bytes[0].constData(), sizeof(first));
  QCOMPARE(first.x1, 50.f);

  QVERIFY(!device->submitFrame(gpu, a));
  gpu.deactivate();
  QVERIFY(!gpu.pending());
  QVERIFY(!gpu.active());
  QVERIFY(!device->submitFrame(gpu, a));
  gpu.releaseResources();
  QVERIFY(!gpu.pending());
  QCOMPARE(gpu.residentBytes(), 0ULL);
  device.reset();
  device = std::make_unique<PreviewDevice>();
  std::array<QByteArray, 3> recovered;
  QVERIFY(device->submit(gpu, b, &recovered));
  QCOMPARE(gpu.activity().uploads, 3u);
  for (size_t i = 0; i < bytes.size(); ++i)
    QCOMPARE(recovered[i], bytes[i]);
}

void PreviewToolpathGeometryTests::gpuCache_ninePlateRotationAndOversizedJob()
{
  PreviewDevice device;
  QVERIFY(device.rhi);
  PreviewGpuCache cache;
  std::array<std::shared_ptr<const PreviewRenderPackage>, 9> plates;
  for (int i = 0; i < 9; ++i)
    plates[i] = platePackage(i, quint64(i + 1), float(10 * i));
  for (int round = 0; round < 2; ++round) {
    for (const auto &plate : plates) {
      QVERIFY(device.submit(cache, plate));
      QVERIFY(!cache.activity().hit);
      QCOMPARE(cache.active()->source.lock(), plate);
      QCOMPARE(cache.activity().uploads, 3u);
      QVERIFY(cache.entryCount() <= 8u);
    }
  }
  QCOMPARE(cache.evictions(), 10ULL);
  const auto one = cache.residentBytes() / 8;
  auto large = std::make_shared<PreviewRenderPackage>();
  large->plateResultKey = 10;
  large->resultId = 11;
  const int moves = qMax(4096, qEnvironmentVariableIntValue("OWZX_PREVIEW_STRESS_MOVES"));
  large->segments.reserve(size_t(moves));
  for (int i = 0; i < moves; ++i) {
    const auto x = float(i % 100);
    large->segments.push_back(makeSeg(PreviewKindExtrude, x, 0, .2f, x + 1, 0, .2f,
                                      .4f, .2f, i / 1000, i));
  }
  large->moveCount = moves;
  large->kindCounts[PreviewKindExtrude] = moves;
  large->beadCount = moves;
  const quint64 payload = quint64(moves) * sizeof(GpuToolpathInstance);
  PreviewGpuCache limited(payload > 256ULL * 1024 * 1024 ? 256ULL * 1024 * 1024 : one * 2);
  QVERIFY(device.submit(limited, plates[0]));
  QVERIFY(device.submit(limited, large));
  QCOMPARE(limited.entryCount(), 1u);
  QCOMPARE(limited.active()->extrusions.count, quint32(moves));
  QCOMPARE(limited.gpuBytes(), payload);
  QCOMPARE(limited.activity().uploadBytes, payload);
#if defined(Q_OS_MACOS) && defined(__aarch64__)
  QCOMPARE(limited.activity().directBytes, payload);
#endif
  qInfo() << "oversized preview" << moves << "moves" << limited.gpuBytes() << "GPU bytes"
          << limited.activity().buildUs << "build_us" << limited.activity().stagingUs << "staging_us"
          << limited.activity().enqueueUs << "enqueue_us"
          << limited.activity().directBytes << "direct bytes";
  limited.deactivate();
  QVERIFY(!limited.active());
  QCOMPARE(limited.residentBytes(), 0ULL);
  QCOMPARE(limited.entryCount(), 0u);
}

QTEST_MAIN(PreviewToolpathGeometryTests)
#include "PreviewToolpathGeometryTests.moc"
