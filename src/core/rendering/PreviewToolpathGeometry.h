#pragma once

#include <QVector>
#include <QByteArray>
#include <atomic>

#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <vector>

#include "core/rendering/SceneRenderStore.h"
#include "core/services/PreviewRenderPackage.h"

namespace OWzx
{

// ── Core 3D G-code preview toolpath geometry (batch 3A) ──
// Pure, Qt-GUI-free single source of truth for the GPU instanced preview:
//   * the rounded-stadium extrusion bead template (upstream libvgcode
//     SegmentTemplate + Shaders.hpp segment vertex stage: flat top/bottom,
//     smooth rounded flanks via interpolated cross-section normals, closed
//     start/end caps per instance so corners never show hollow gaps),
//   * the option-marker template (upstream OptionTemplate: a double cone
//     "diamond", ViewerImpl.cpp:887 init(16) rendered at resolution 16 --
//     the Qt port keeps resolution 6 as the compact approximation),
//   * the compact GPU instance records for extrusion beads, non-extrusion
//     lines (Travel / Wipe) and point markers (Retract / Unretract / Seam /
//     ToolChange),
//   * the per-layer contiguous instance range table that turns the layer
//     slider into exact sub-range instanced draws, and
//   * the PreviewBlock UBO packer consumed by every preview shader.
// Everything here is deterministic data transform: no QRhi, no Qt GUI types,
// so the renderer pass and the unit tests share byte-identical inputs.

// Canonical z grounding (upstream ViewerImpl.cpp:1080-1083
// extract_pos_and_or_hwa): "push down extrusion vertices by half height to
// render them at the right z" -- a g-code move's z is the TOP of the layer,
// so a bead spans [z - height, z] and the first layer rests on the plate.
inline constexpr float kPreviewBeadGrounding = 0.5f;  // center = z - height/2

// Marker sizing (upstream Options_Vertex_Shader): the diamond scales by the
// move's width x height times a scaling factor; ORCA pins 0.75 on macOS and
// 1.5 on Windows/Linux for seam visibility. The Qt port uses the macOS value
// on every platform so marker screenspace size is platform-independent.
inline constexpr float kPreviewMarkerScaling = 0.75f;
// Visibility floor on the SCALED size: upstream lets a zero-width move
// collapse the diamond to a degenerate point; the Qt port clamps so retract
// markers on moves that carried no width/height stay visible without
// inflating real 0.2mm-height markers.
inline constexpr float kPreviewMarkerMinSizeMm = 0.1f;

// ── 24-byte template vertex shared by the extrusion and marker templates ──
// Layout must stay byte-identical to the renderer's TemplatePrismVertex
// (position3 + normal3) -- the QRhi vertex attributes read it directly.
struct PreviewTemplateVertex
{
  float px = 0.f, py = 0.f, pz = 0.f;
  float nx = 0.f, ny = 0.f, nz = 0.f;
};
static_assert(sizeof(PreviewTemplateVertex) == 24,
              "PreviewTemplateVertex must be 24 bytes (pos3 + normal3)");

// Rounded-stadium extrusion bead template, INDEXED:
//   * 2 cross-section rings of 8 points (16 verts) + 2 cap centers = 18
//     vertices, 96 uint16 indices (8 body quads + 2 8-triangle cap fans).
//   * Template local frame: x = t in {0,1} along the segment (start -> end),
//     y = side in [-1,1] scaled by half width, z = up in [0,1] scaled by
//     height where up == 1 sits at the move z (layer top) and up == 0 one
//     height BELOW it (grounded, see kPreviewBeadGrounding).
//   * Cross-section: flat top and bottom faces (normals straight up/down)
//     joined by smooth 2-point rounded flanks (normals 45 degrees) -- the
//     interpolated flank normals give the satin rounded-bead shading.
//   * Cap vertices carry forward/backward normals (nz = +-1) so each
//     independently drawn bead is closed at both ends.
const std::array<PreviewTemplateVertex, 18> &stadiumTemplateVertices();
const std::array<std::uint16_t, 96> &stadiumTemplateIndices();

// Option-marker template (upstream OptionTemplate::init): a double cone
// ("diamond") of `resolution` sides, unit height and width, centered on the
// origin. Resolution 6: 8 vertices (2 apexes + 6 ring points), 36 indices
// (12 triangles). Template local frame: x/z = horizontal, y = up.
const std::array<PreviewTemplateVertex, 8> &markerTemplateVertices();
const std::array<std::uint16_t, 36> &markerTemplateIndices();

// ── GPU instance records ──
// Extrusion bead instance: 96 bytes (6 x vec4), scene-space (x, y-up, -y
// depth swapped exactly like the renderer's axis swap). y1/y2 carry the move
// z (layer TOP); the vertex shader grounds the bead to [z - height, z].
struct GpuToolpathInstance
{
  float x1 = 0.f, y1 = 0.f, z1 = 0.f, width = 0.f;
  float x2 = 0.f, y2 = 0.f, z2 = 0.f, height = 0.f;
  float layer = 0.f, move = 0.f, role = 0.f, extruderId = 0.f;
  float feedrate = 0.f, fanSpeed = 0.f, temperature = 0.f, layerTime = 0.f;
  float acceleration = 0.f, volumetricRate = 0.f, jerk = 0.f, pressureAdvance = 0.f;
  // ColorPrint: a nonnegative tool id or -(RGB24+1) for an immutable
  // color change or option layer. Both forms are represented exactly in
  // binary32, including black and white. Event counts never enter the ABI.
  float actualSpeed = 0.f, actualFlow = 0.f, colorPrint = 0.f, layerTimeStealth = 0.f;
};
static_assert(sizeof(GpuToolpathInstance) == 96,
              "GpuToolpathInstance must be 96 bytes (6 x vec4)");

// Non-extrusion line instance (Travel / Wipe), 64 bytes (4 x vec4), scene
// space. The shader filters layer / move / kind / extruder against the
// PreviewBlock UBO -- zero CPU rebuild while dragging the sliders.
struct GpuPreviewLineInstance
{
  float x1 = 0.f, y1 = 0.f, z1 = 0.f, kind = 0.f;
  float x2 = 0.f, y2 = 0.f, z2 = 0.f, extruderId = 0.f;
  float feedrate = 0.f, actualSpeed = 0.f, acceleration = 0.f, jerk = 0.f;
  float layer = 0.f, move = 0.f, colorPrint = 0.f, role = 0.f;
};
static_assert(sizeof(GpuPreviewLineInstance) == 64,
              "GpuPreviewLineInstance must be 64 bytes (4 x vec4)");

// Point-marker instance (Retract / Unretract / Seam / ToolChange), 48 bytes
// (3 x vec4). (x, y, z) is the marker CENTER in scene space -- the layer
// mid-height (z - height/2, upstream options offset), sizeW/sizeH carry the
// upstream width x height x kPreviewMarkerScaling diamond scale.
struct GpuPreviewMarkerInstance
{
  float x = 0.f, y = 0.f, z = 0.f, sizeW = 0.f;
  float baseR = 0.f, baseG = 0.f, baseB = 0.f, layer = 0.f;
  float move = 0.f, kind = 0.f, extruderId = 0.f, sizeH = 0.f;
};
static_assert(sizeof(GpuPreviewMarkerInstance) == 48,
              "GpuPreviewMarkerInstance must be 48 bytes (3 x vec4)");

// Line template: 2 vertices, each a single float t in {0, 1}; position =
// mix(p0, p1, t) inside the line vertex shader.
const std::array<float, 2> &previewLineTemplateT();

struct BuiltPreviewInstances
{
  std::vector<GpuToolpathInstance> extrusions;
  std::vector<GpuPreviewLineInstance> lines;
  std::vector<GpuPreviewMarkerInstance> markers;
};

// Classify a PreviewSegment into the GPU stream it belongs to. Mirrors the
// renderer's extrusion predicate (kind == Extrude && length > epsilon &&
// width > 0.01 && height > 0.005); Travel/Wipe with motion become line
// instances; the point kinds become marker instances; everything else
// (zero-length travels, no-op kinds) is dropped.
bool previewSegmentIsExtrusion(const PreviewSegment &seg);
bool previewSegmentIsLine(const PreviewSegment &seg);
bool previewSegmentIsMarker(const PreviewSegment &seg);

// The separate cursor cap must disappear with its bead, even when the
// user toggles visibility without moving the cursor or rebuilding geometry.
const PreviewSegment *previewCapSegment(const PreviewRenderPackage &pkg, int moveEnd);
bool previewCapVisible(const PreviewPayloadSnapshot &snapshot, int moveEnd,
                       int layerLow, int layerHigh, const QVector<bool> &roleVisibility);

// Build the three GPU instance streams from a parsed preview package's
// segments. Scene-space axis swap (g-code x, y, z) -> (x, z, -y) applied
// exactly like the renderer. Markers center at the layer mid-height with
// upstream marker scaling; floors keep them visible.
// The package overload resolves ColorPrint for extrusion and travel, and
// silent-mode layer times for extrusion. The plain overload uses tool colors.
BuiltPreviewInstances buildGpuPreviewInstances(
    const std::vector<PreviewSegment> &segments);
BuiltPreviewInstances buildGpuPreviewInstances(
    const PreviewRenderPackage &pkg);

// ── Per-layer contiguous instance range table ──
struct PreviewLayerRange
{
  int layer = 0;
  std::uint32_t firstInstance = 0;
  std::uint32_t instanceCount = 0;
  // For instance i within this run, move >= moveBase + i. A negative
  // value disables prefix culling for legacy or non-monotonic input.
  int moveBase = -1;
};

// Optional exclusive, write-once destinations. The owner keeps memory alive
// through cancellation. No device object is accessed by the CPU packer.
struct PreviewUploadTarget {
  std::shared_ptr<char> data;
  quint32 capacity = 0;
};
struct PreviewUploadTargets {
  PreviewUploadTarget extrusions, lines, markers;
};

// Without a matching destination the byte array owns the entire payload.
// Layer runs are built in the same pass in both cases.
struct PreviewUploadStream {
  QByteArray bytes;
  bool writtenDirectly = false;
  std::vector<PreviewLayerRange> layers;
  quint32 count = 0;
};
struct PreviewUpload {
  PreviewUploadStream extrusions, lines, markers;
};
PreviewUpload buildPreviewUpload(const PreviewRenderPackage &pkg, const std::atomic_bool &cancelled,
                                 const PreviewUploadTargets &targets = {});

// Contiguous instanced draw range for one [layerLow, layerHigh] query.
struct PreviewInstanceDrawRange
{
  std::uint32_t firstInstance = 0;
  std::uint32_t instanceCount = 0;
};

// Build the layer -> contiguous-instance-runs table from the per-instance
// layer values. Runs are maximal same-layer instance spans; unsorted input
// is tolerated. Runs remain in instance order, including interleaved layers.
std::vector<PreviewLayerRange> buildPreviewLayerRanges(
    const std::uint32_t *layers, std::size_t count);
std::vector<PreviewLayerRange> buildPreviewLayerRanges(
    const std::vector<std::uint32_t> &layers);
std::vector<PreviewLayerRange> buildPreviewLayerRanges(
    const std::vector<GpuToolpathInstance> &instances);
std::vector<PreviewLayerRange> buildPreviewLayerRanges(
    const std::vector<GpuPreviewLineInstance> &instances);
std::vector<PreviewLayerRange> buildPreviewLayerRanges(
    const std::vector<GpuPreviewMarkerInstance> &instances);

// Merge contiguous runs in the inclusive layer window, in upload order.
// Where available, moveBase conservatively excludes instances at or beyond
// moveEnd. The shader still tests the exact move for sparse or repeated IDs.
std::vector<PreviewInstanceDrawRange> queryPreviewInstanceDrawRanges(
    const std::vector<PreviewLayerRange> &table, int layerLow, int layerHigh,
    int moveEnd = std::numeric_limits<int>::max());

// ── PreviewBlock UBO packing ──
inline constexpr std::uint32_t kPreviewUboBytes =
    (4 + PreviewStyle::kRoleCount + PreviewStyle::kRangeColorCount + 2) * 16
    + sizeof(PreviewViewState::ToolColors);

// Kind-visibility bit mask packed into miscParams.w (bit == PreviewMoveKind - 1):
// bit0 Travel, bit1 Retract, bit2 Unretract, bit3 Wipe, bit4 Seam,
// bit5 ToolChange. Consumed by the line and marker shaders.
std::uint32_t previewKindVisibilityMask(const PreviewViewState &vs);

// Pack the std140 PreviewBlock shared by all three preview shaders. Pure
// function of view state, slider range, role mask and target pixel height.
// Dragging a slider or changing the device pixel ratio re-runs
// exactly this packer into the dynamic UBO -- no geometry, no CPU vertex
// rebuild anywhere in the path.
void fillPreviewUbo(char *dstBytes, const PreviewViewState &vs,
                    int layerMin, int layerMax, int moveEnd,
                    const QVector<bool> &roleVisibility, int targetHeightPx);

} // namespace OWzx
