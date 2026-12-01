#include "../RhiViewportRenderer.h"
#include "../RhiViewport.h"
#include "core/rendering/AssemblyMeasureGeometry.h"
#include "core/rendering/GizmoCenter.h"
#include "core/rendering/GizmoGeometry.h"
#include "core/rendering/GizmoMath.h"

#include <QDebug>
#ifdef Q_OS_MACOS
#include <malloc/malloc.h>
#endif
#include <QFile>
#include <QHash>
#include <QPainter>
#include <QQuaternion>
#include <QSvgRenderer>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace {
bool rhiPreviewPerfEnabled()
{
  static const bool enabled = qEnvironmentVariableIsSet("OWZX_RHI_PREVIEW_PERF");
  return enabled;
}
} // namespace

void RhiViewportRenderer::resetPreviewGpuState(bool keepCpuStaging)
{
  m_previewSegmentBuffer.reset();
  m_previewSegmentBufferBytes = 0;
  m_previewNormalBuffer.reset();
  m_previewNormalBufferBytes = 0;
  m_previewSegmentBufferUploaded = false;
  // P17.7: sequential-range cap buffer.
  m_previewCapBuffer.reset();
  m_previewCapBufferBytes = 0;
  m_previewCapVertices.clear();
  m_previewCapMoveEnd = -1;
  m_previewLastUploadMs = -1;
  m_previewLastFrameMs = -1;
  m_previewFirstFrameMs = -1;
  m_previewFirstFrameDone = false;
  // S2: the reset destroyed the segment + cap GPU buffers — re-arm their
  // registry channels so the next frame re-stages them (the old code relied
  // on the preview branch re-checking the flags every frame).
  m_prepareScene.markDirty(PrepareSceneData::DirtyPreviewSegment
                           | PrepareSceneData::DirtyPreviewCap);

  if (!keepCpuStaging) {
    m_previewVertices.clear();
    m_previewNormals.clear();
    m_previewDrawSpans.clear();
    m_previewSegmentVertexCount = 0;
    m_previewRangeCacheKey = 0;
    m_cachedPreviewRanges.clear();
  }
}



namespace {
struct GcvPackedSegment
{
  float x1, y1, z1, x2, y2, z2;
  float r, g, b;
  float feedrate, fan_speed, temperature, width, height, layer_time, acceleration;
  float jerk, pressure_advance, actual_speed, actual_flow;  // v5.11: 4 extra fields
  int extruder_id, layer, move;
  int role;  // must match PackedSegment layout exactly (canonical libvgcode index).
};
// Wire-format lock-step guard: PackedSegment and GcvPackedSegment carry the
// identical 96-byte layout (20 floats + 4 ints) so the GCV1 blob memcpy is safe.
static_assert(sizeof(GcvPackedSegment) == 96, "GcvPackedSegment must be 96 bytes (20 floats + 4 ints)");
} // namespace

void RhiViewportRenderer::parsePreviewSegments()
{
  resetPreviewGpuState(false);

  if (m_previewData.size() < 8)
    return;
  if (std::memcmp(m_previewData.constData(), "GCV1", 4) != 0)
    return;

  int count = 0;
  std::memcpy(&count, m_previewData.constData() + 4, 4);
  if (count <= 0)
    return;

  const qsizetype payloadSize = qsizetype(count) * sizeof(GcvPackedSegment);
  if (m_previewData.size() < 8 + payloadSize)
    return;

  const auto *seg = reinterpret_cast<const GcvPackedSegment *>(m_previewData.constData() + 8);
  m_previewVertices.reserve(int(count) * 2);
  m_previewDrawSpans.reserve(int(count));

  for (int i = 0; i < count; ++i)
  {
    // Axis swap: GCode (x, y, z) -> scene (x, z, -y) -- AXES-ROT rotation
    // mapping (scene Z negates the gcode depth axis).
    Vertex a;
    a.x = seg[i].x1;
    a.y = seg[i].z1;
    a.z = -seg[i].y1;
    a.r = seg[i].r;
    a.g = seg[i].g;
    a.b = seg[i].b;
    a.a = 1.0f;

    Vertex b = a;
    b.x = seg[i].x2;
    b.y = seg[i].z2;
    b.z = -seg[i].y2;

    // P17.2: extrusion segments expand into the solid triangular prism
    // (upstream renders each extrusion move as an 8-vertex prism with the
    // move's width x height, GCodeViewer.cpp:817-822 / GCodeViewer.hpp:336);
    // travel/options stay 2-vertex line segments. Zero-length moves (the
    // retract/unretract/seam tick stand-ins) keep the line form.
    const float gdx = seg[i].x2 - seg[i].x1;
    const float gdy = seg[i].y2 - seg[i].y1;
    const float gdz = seg[i].z2 - seg[i].z1;
    const float lengthSq = gdx * gdx + gdy * gdy + gdz * gdz;
    const bool extrusion = lengthSq > 1e-9f && seg[i].width > 0.01f
        && seg[i].height > 0.005f;
    if (extrusion)
    {
      // Prism cross-section: equilateral-ish triangle of the given width in
      // the bed plane, apex up (upstream TriangleBuilder shape). The height
      // offsets the flat base above the layer Z.
      const float length = std::sqrt(lengthSq);
      const float ux = gdx / length;
      const float uy = gdy / length; // GCode y
      const float uz = gdz / length;
      // In-plane perpendicular (bed normal = GCode z): perp = n x dir.
      float px = -uy;
      float py = ux;
      const float pLen = std::sqrt(px * px + py * py);
      if (pLen < 1e-6f)
      {
        px = 1.0f;
        py = 0.0f;
      } else
      {
        px /= pLen;
        py /= pLen;
      }
      const float halfW = seg[i].width * 0.5f;
      const float h = seg[i].height;
      // Cross-section corners in GCode space (base-left, base-right, apex).
      const float bx1 = seg[i].x1 + px * halfW;
      const float by1 = seg[i].y1 + py * halfW;
      const float bx2 = seg[i].x1 - px * halfW;
      const float by2 = seg[i].y1 - py * halfW;
      const float ax1 = seg[i].x1;
      const float ay1 = seg[i].y1;
      const float az1 = seg[i].z1 + h;
      const float bx1e = seg[i].x2 + px * halfW;
      const float by1e = seg[i].y2 + py * halfW;
      const float bx2e = seg[i].x2 - px * halfW;
      const float by2e = seg[i].y2 - py * halfW;
      const float ax2 = seg[i].x2;
      const float ay2 = seg[i].y2;
      const float az2 = seg[i].z2 + h;

      // 8 triangles x 3 vertices: bottom quad (2), top ridge edges (2),
      // both side quads (2+2). Winding chosen for outward normals under the
      // winding-agnostic lit shader (it maxes N and -N terms).
      const quint32 spanStart = quint32(m_previewVertices.size());
      const float r = seg[i].r, g = seg[i].g, bb = seg[i].b;
      const auto tri = [&](const Vertex &v0, const Vertex &v1, const Vertex &v2) {
        m_previewVertices.append(v0);
        m_previewVertices.append(v1);
        m_previewVertices.append(v2);
        // PREVIEW-SOLID: flat per-face normal in scene space for the lit
        // pipeline (the model_lit shader maxes N/-N, so winding sign is
        // irrelevant).
        const QVector3D e1(v1.x - v0.x, v1.y - v0.y, v1.z - v0.z);
        const QVector3D e2(v2.x - v0.x, v2.y - v0.y, v2.z - v0.z);
        QVector3D n = QVector3D::crossProduct(e1, e2);
        const float len = n.length();
        if (len > 1e-9f)
          n /= len;
        else
          n = QVector3D(0.f, 1.f, 0.f);
        for (int k = 0; k < 3; ++k) {
          m_previewNormals.append(n.x());
          m_previewNormals.append(n.y());
          m_previewNormals.append(n.z());
        }
      };
      const auto gv = [&](float gx, float gy, float gz) {
        Vertex v;
        v.x = gx;
        v.y = gz;  // axis swap: GCode z -> scene y
        v.z = -gy; // AXES-ROT: GCode y -> scene z is a NEGATED swap (the
                   // line/marker path negates too). The prism build missed
                   // the sign, mirroring every extrusion solid across z=0:
                   // near-origin fixtures still landed on the bed (visible),
                   // anything placed toward the bed middle rendered mirrored
                   // behind the plate -- invisible.
        v.r = r;
        v.g = g;
        v.b = bb;
        v.a = 1.0f;
        return v;
      };
      const Vertex base1a = gv(bx1, by1, seg[i].z1);
      const Vertex base1b = gv(bx2, by2, seg[i].z1);
      const Vertex apex1 = gv(ax1, ay1, az1);
      const Vertex base2a = gv(bx1e, by1e, seg[i].z2);
      const Vertex base2b = gv(bx2e, by2e, seg[i].z2);
      const Vertex apex2 = gv(ax2, ay2, az2);
      // Bottom face (two triangles).
      tri(base1a, base1b, base2b);
      tri(base1a, base2b, base2a);
      // Left side quad (base1a..base2a .. apex line).
      tri(base1a, base2a, apex2);
      tri(base1a, apex2, apex1);
      // Right side quad.
      tri(base2b, base1b, apex1);
      tri(base2b, apex1, apex2);
      // End caps.
      tri(base1b, base1a, apex1);
      tri(base2a, base2b, apex2);

      const quint32 vertexOffset = spanStart;
      m_previewDrawSpans.append({seg[i].layer, seg[i].move, vertexOffset,
                                 quint32(m_previewVertices.size()) - spanStart,
                                 seg[i].role, true});
      continue;
    }

    m_previewVertices.append(a);
    m_previewVertices.append(b);
    // PREVIEW-SOLID: filler normals keep the parallel buffer index-aligned
    // (line spans render through the unlit line pipeline).
    m_previewNormals.append(0.f);
    m_previewNormals.append(1.f);
    m_previewNormals.append(0.f);
    m_previewNormals.append(0.f);
    m_previewNormals.append(1.f);
    m_previewNormals.append(0.f);

    const quint32 vertexOffset = quint32(m_previewVertices.size() - 2);
    m_previewDrawSpans.append({seg[i].layer, seg[i].move, vertexOffset, 2, seg[i].role, false});
  }

  m_previewSegmentVertexCount = quint32(m_previewVertices.size());

  // Invalidate the draw-range cache: m_previewDrawSpans was just rebuilt, so
  // any cached ranges from a previous span set are stale. The next
  // computePreviewDrawRanges call will repopulate the cache.
  m_previewRangeCacheKey = 0;
  m_cachedPreviewRanges.clear();
}

// P17.7: the sequential-range cap (upstream SequentialRangeCap generation,
// GCodeViewer.cpp:3618-3690) — a quad closing the toolpath tube at the last
// drawn move while the move slider drags. Rebuilt lazily in the render pass
// whenever moveEnd changed; the cap sits at the endpoint of the span whose
// move == moveEnd - 1 and orients along that move direction (Neutral_Color
// dark-gray face like the upstream top_layer_only neutral, GCodeViewer.cpp:750).
void RhiViewportRenderer::rebuildPreviewCap()
{
  m_previewCapVertices.clear();
  // Q3: record the attempted moveEnd up front. rebuildPreviewCap is only
  // reached through the render gate, so "attempted" == "the GPU-side cap
  // state now reflects this moveEnd" -- including the "no cap buildable"
  // outcome, which must settle the gate instead of re-arming forever.
  m_previewCapMoveEnd = m_moveEnd;
  if (m_moveEnd <= 0 || m_moveEnd >= m_previewDrawSpans.size())
    return;
  const PreviewDrawSpan *capSpan = nullptr;
  for (const auto &span : m_previewDrawSpans)
  {
    if (span.move == m_moveEnd - 1)
      capSpan = &span;
    if (span.move >= m_moveEnd)
      break;
  }
  if (capSpan == nullptr || capSpan->vertexCount < 2
      || capSpan->vertexOffset + 1 >= quint32(m_previewVertices.size()))
    return;
  const Vertex &v0 = m_previewVertices.at(capSpan->vertexOffset);
  const Vertex &v1 = m_previewVertices.at(capSpan->vertexOffset + 1);
  // Direction in scene space; half-width across the bed-plane perpendicular.
  float dx = v1.x - v0.x, dy = v1.y - v0.y, dz = v1.z - v0.z;
  const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
  if (len < 1e-6f)
    return;
  dx /= len; dy /= len; dz /= len;
  // perp = dir x sceneUp(0,0,1)
  float px = dy;
  float py = -dx;
  const float plen = std::sqrt(px * px + py * py);
  if (plen < 1e-6f)
    return;
  px /= plen;
  py /= plen;
  const float half = 0.15f; // ~0.3mm cap width matching a typical extrusion
  const Vertex c0{v1.x - px * half, v1.y - py * half, v1.z, 0.18f, 0.18f, 0.18f, 1.0f};
  const Vertex c1{v1.x + px * half, v1.y + py * half, v1.z, 0.18f, 0.18f, 0.18f, 1.0f};
  const Vertex c2{c1.x, c1.y, c1.z - 2.f * half, 0.18f, 0.18f, 0.18f, 1.0f};
  const Vertex c3{c0.x, c0.y, c0.z - 2.f * half, 0.18f, 0.18f, 0.18f, 1.0f};
  m_previewCapVertices = {c0, c1, c2, c0, c2, c3};
}

bool RhiViewportRenderer::uploadPreviewSegmentBuffer(QRhiResourceUpdateBatch *updates)
{
  if (m_previewVertices.isEmpty())
    return false;

  const quint32 byteSize = m_previewSegmentVertexCount * sizeof(Vertex);
  if (!ensureBuffer(m_previewSegmentBuffer, byteSize, m_previewSegmentBufferBytes,
                    QRhiBuffer::VertexBuffer))
    return false;

  updates->uploadStaticBuffer(m_previewSegmentBuffer.get(), 0, byteSize,
                              m_previewVertices.constData());
  // PREVIEW-SOLID: parallel normal buffer for the lit prism pipeline
  // (index-aligned 3 floats per vertex).
  if (m_previewNormals.size() == int(m_previewSegmentVertexCount) * 3) {
    const quint32 normalBytes = m_previewSegmentVertexCount * 3 * sizeof(float);
    if (ensureBuffer(m_previewNormalBuffer, normalBytes, m_previewNormalBufferBytes,
                     QRhiBuffer::VertexBuffer)) {
      updates->uploadStaticBuffer(m_previewNormalBuffer.get(), 0, normalBytes,
                                  m_previewNormals.constData());
    }
  }
  // Phase 27 (PERF-01): capture upload timing.
  m_previewLastUploadMs = 0; // uploadStaticBuffer is deferred; actual timing measured at frame level
  return true;
}

// PREVIEW-SOLID: opaque lit pipeline for the extrusion prisms -- mirrors
// ensureModelLitPipeline's two-binding layout (Vertex + parallel normal3)
// and depth test+write, matching the upstream toolpath volume rendering
// (ViewerImpl render_segments: opaque instanced boxes with gouraud
// lighting, Shaders.hpp:13-143). Falls back to the translucent pipeline
// in the draw loop when the normal buffer is unavailable.
bool RhiViewportRenderer::ensurePreviewLitPipeline()
{
  if (m_previewLitPipeline)
    return true;
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr || m_srb == nullptr)
    return false;

  const QShader vertexShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_lit.vert.qsb"));
  const QShader fragmentShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_lit.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
    return false;

  QRhiVertexInputLayout inputLayout;
  inputLayout.setBindings({
      QRhiVertexInputBinding(sizeof(Vertex)),          // pos3 + color4
      QRhiVertexInputBinding(3 * sizeof(float)),       // normal3 (parallel)
  });
  inputLayout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, offsetof(Vertex, x)),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float4, offsetof(Vertex, r)),
      QRhiVertexInputAttribute(1, 2, QRhiVertexInputAttribute::Float3, 0),
  });

  m_renderPassDescriptor = renderTarget()->renderPassDescriptor();
  m_previewLitPipeline.reset(rhi()->newGraphicsPipeline());
  m_previewLitPipeline->setSampleCount(renderTarget()->sampleCount());
  m_previewLitPipeline->setTopology(QRhiGraphicsPipeline::Triangles);
  m_previewLitPipeline->setShaderStages({
      QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
      QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
  });
  m_previewLitPipeline->setShaderResourceBindings(m_srb.get());
  m_previewLitPipeline->setVertexInputLayout(inputLayout);
  m_previewLitPipeline->setRenderPassDescriptor(m_renderPassDescriptor);
  m_previewLitPipeline->setDepthTest(true);
  m_previewLitPipeline->setDepthWrite(true);
  m_previewLitPipeline->setTargetBlends({});
  if (!m_previewLitPipeline->create()) {
    m_previewLitPipeline.reset();
    return false;
  }
  return true;
}

// Phase 238 (PREV-02): tool marker -- the stylized-arrow nozzle at the
// current sequential-view position (upstream GCodeViewer::SequentialView::
// Marker::render GCodeViewer.cpp:306-330; geometry from Marker::init
// stilized_arrow(16, 1.5, 3.0, 0.8, 3.0) :285-292, white 0.5 alpha, flipped
// so the tip touches the position :295-299). Position/visibility come from
// the RhiViewport markerX/Y/Z/showMarker properties (driven by
// PreviewViewModel::updateToolPositionData during playback); the G-code
// (x,y,z) convention maps to scene (x,z,y) like the preview segments.
bool RhiViewportRenderer::uploadToolMarkerBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  if (m_toolMarkerBufferUploaded)
    return true;
  if (!m_showMarker)
  {
    // Hidden: record as uploaded so the rebuild waits for the next real
    // position/visibility change (synchronize clears the flag).
    m_toolMarkerBufferUploaded = true;
    m_toolMarkerVertexCount = 0;
    return true;
  }

  const QVector<GizmoVertex> marker =
      GizmoGeometry::buildToolMarkerVertices(
          // marker props carry gcode (x, y=depth, z=up); scene = (x, z, -y)
          // -- AXES-ROT rotation mapping.
          QVector3D(m_markerX, m_markerZ, -m_markerY));
  if (marker.isEmpty())
    return false;

  const quint32 byteSize = quint32(marker.size()) * sizeof(GizmoVertex);
  if (!ensureBuffer(m_toolMarkerBuffer, byteSize, m_toolMarkerBufferBytes,
                    QRhiBuffer::VertexBuffer))
    return false;
  updates->uploadStaticBuffer(m_toolMarkerBuffer.get(), 0, byteSize,
                              marker.constData());
  m_toolMarkerVertexCount = quint32(marker.size());
  m_toolMarkerBufferUploaded = true;
  return true;
}

QVector<RhiViewportRenderer::PreviewDrawRange> RhiViewportRenderer::computePreviewDrawRanges() const
{
  // Cache check: this function is called every render frame, but its inputs
  // (layerMin/Max, moveEnd, roleVisibility, span count) change rarely. Reuse
  // the cached result when the input signature matches; the heavy O(N) span
  // traversal below only runs on a real input change.
  const quint64 cacheKey = computePreviewRangeCacheKey();
  if (cacheKey == m_previewRangeCacheKey && !m_cachedPreviewRanges.isEmpty()
      && m_previewRangeCacheKey != 0) {
    return m_cachedPreviewRanges;
  }

  QVector<PreviewDrawRange> ranges;

  const auto logRangeIfChanged = [this](quint32 first, quint32 count, int layerLow, int layerHigh) {
    // Q3: default-off diagnostics (OWZX_RHI_PREVIEW_PERF=1); the delta latch
    // below keys on moveEnd, so during playback this fired once per frame.
    if (!rhiPreviewPerfEnabled())
      return;
    if (m_lastLoggedPreviewFirstVertex == first
        && m_lastLoggedPreviewVertexCount == count
        && m_lastLoggedPreviewLayerLow == layerLow
        && m_lastLoggedPreviewLayerHigh == layerHigh
        && m_lastLoggedPreviewMoveEnd == m_moveEnd)
      return;
    m_lastLoggedPreviewFirstVertex = first;
    m_lastLoggedPreviewVertexCount = count;
    m_lastLoggedPreviewLayerLow = layerLow;
    m_lastLoggedPreviewLayerHigh = layerHigh;
    m_lastLoggedPreviewMoveEnd = m_moveEnd;
    qInfo("[RHI] preview ranges first=%u visibleCount=%u layers=%d..%d moveEnd=%d",
          first,
          count,
          layerLow,
          layerHigh,
          m_moveEnd);
  };

  const int layerLow = std::min(m_layerMin, m_layerMax);
  const int layerHigh = std::max(m_layerMin, m_layerMax);

  if (m_previewDrawSpans.isEmpty()) {
    logRangeIfChanged(0, 0, layerLow, layerHigh);
    m_previewRangeCacheKey = cacheKey;
    m_cachedPreviewRanges = ranges;
    return ranges;
  }
  if (m_moveEnd <= 0) {
    logRangeIfChanged(0, 0, layerLow, layerHigh);
    m_previewRangeCacheKey = cacheKey;
    m_cachedPreviewRanges = ranges;
    return ranges;
  }

  bool hasOpenRange = false;
  PreviewDrawRange openRange;
  quint32 totalVertexCount = 0;

  const auto flushOpenRange = [&]() {
    if (!hasOpenRange)
      return;
    ranges.append(openRange);
    totalVertexCount += openRange.vertexCount;
    hasOpenRange = false;
    openRange = {};
  };

  for (const auto &span : m_previewDrawSpans) {
    bool visible = true;
    if (span.layer < layerLow || span.layer > layerHigh)
      visible = false;
    if (span.move >= m_moveEnd)
      visible = false;
    if (visible && span.role >= 0 && span.role < m_roleVisibility.size())
      visible = m_roleVisibility[span.role];

    if (!visible) {
      flushOpenRange();
      continue;
    }

    // P17.2: spans of different topology never merge — the draw loop picks
    // the pipeline per range.
    if (!hasOpenRange || openRange.triangles != span.triangles) {
      flushOpenRange();
      openRange.firstVertex = span.vertexOffset;
      openRange.vertexCount = span.vertexCount;
      openRange.triangles = span.triangles;
      hasOpenRange = true;
      continue;
    }

    const quint32 expectedNext = openRange.firstVertex + openRange.vertexCount;
    if (span.vertexOffset == expectedNext) {
      openRange.vertexCount += span.vertexCount;
    } else {
      flushOpenRange();
      openRange.firstVertex = span.vertexOffset;
      openRange.vertexCount = span.vertexCount;
      hasOpenRange = true;
    }
  }
  flushOpenRange();

  const quint32 firstVertex = ranges.isEmpty() ? 0 : ranges.first().firstVertex;
  logRangeIfChanged(firstVertex, totalVertexCount, layerLow, layerHigh);

  m_previewRangeCacheKey = cacheKey;
  m_cachedPreviewRanges = ranges;
  return ranges;
}

quint64 RhiViewportRenderer::computePreviewRangeCacheKey() const
{
  // Hash all inputs that affect computePreviewDrawRanges output. A change in
  // any of these must invalidate the cache. Mirrors the visibility predicates
  // in the traversal loop: layer range filter, moveEnd filter, per-role
  // visibility, and the underlying span set itself (count + generation).
  quint64 key = 1469598103934665603ULL;  // FNV-1a 64-bit offset basis
  auto mix = [&key](quint64 v) {
    key ^= v;
    key *= 1099511628211ULL;  // FNV-1a 64-bit prime
  };
  mix(static_cast<quint64>(m_layerMin));
  mix(static_cast<quint64>(m_layerMax));
  mix(static_cast<quint64>(m_moveEnd));
  mix(static_cast<quint64>(m_previewDrawSpans.size()));
  // roleVisibility: pack each bool into the key. QVector<bool> is bit-packed,
  // so iterate explicitly (no direct byte access).
  for (int i = 0; i < m_roleVisibility.size() && i < 32; ++i) {
    if (m_roleVisibility.at(i))
      mix(static_cast<quint64>(1) << i);
  }
  return key;
}


#include "RenderPasses.h"

namespace OWzx
{

class GCodeToolpathPass final : public IRenderPass
{
public:
  explicit GCodeToolpathPass(RhiViewportRenderer &renderer) : m_renderer(renderer) {}

  const char *name() const override { return "GCodeToolpathPass"; }

  quint32 prepare(RhiFrameContext &frame, QRhiResourceUpdateBatch *updates) override
  {
    quint32 handled = 0;
    const quint32 channels = frame.pendingChannels;
    if (frame.canvasType == RhiViewport::CanvasPreview) {
      if (channels & PrepareSceneData::DirtyPreviewSegment) {
        if (m_renderer.m_previewSegmentBufferUploaded || m_renderer.m_previewVertices.isEmpty()) {
          handled |= PrepareSceneData::DirtyPreviewSegment;
        } else if (m_renderer.uploadPreviewSegmentBuffer(updates)) {
          m_renderer.m_previewSegmentBufferUploaded = true;
          handled |= PrepareSceneData::DirtyPreviewSegment;
        }
      }
      if ((channels & PrepareSceneData::DirtyToolMarker)
          && m_renderer.uploadToolMarkerBuffer(updates)) {
        handled |= PrepareSceneData::DirtyToolMarker;
      }
    }
    if (channels & PrepareSceneData::DirtyPreviewCap) {
      if (m_renderer.m_moveEnd <= 0) {
        m_renderer.m_previewCapVertexCount = 0;
        handled |= PrepareSceneData::DirtyPreviewCap;
      } else {
        m_renderer.rebuildPreviewCap();
        if (m_renderer.m_previewCapVertices.isEmpty()) {
          m_renderer.m_previewCapVertexCount = 0;
          handled |= PrepareSceneData::DirtyPreviewCap;
        } else if (m_renderer.ensureBuffer(
                       m_renderer.m_previewCapBuffer,
                       quint32(m_renderer.m_previewCapVertices.size()) * sizeof(RhiViewportRenderer::Vertex),
                       m_renderer.m_previewCapBufferBytes,
                       QRhiBuffer::VertexBuffer)) {
          updates->uploadStaticBuffer(
              m_renderer.m_previewCapBuffer.get(), 0,
              quint32(m_renderer.m_previewCapVertices.size()) * sizeof(RhiViewportRenderer::Vertex),
              m_renderer.m_previewCapVertices.constData());
          m_renderer.m_previewCapVertexCount = quint32(m_renderer.m_previewCapVertices.size());
          handled |= PrepareSceneData::DirtyPreviewCap;
        }
      }
    }
    return handled;
  }

  void render(RhiFrameContext &frame, QRhiCommandBuffer *cb) override
  {
    if (!frame.pipelinesReady || frame.canvasType != RhiViewport::CanvasPreview)
      return;

    if (m_renderer.m_previewSegmentBuffer && m_renderer.m_previewSegmentVertexCount > 0) {
      const QVector<RhiViewportRenderer::PreviewDrawRange> drawRanges =
          m_renderer.computePreviewDrawRanges();
      if (!drawRanges.isEmpty()) {
        const bool litReady = m_renderer.m_modelLitEnabled
            && m_renderer.ensurePreviewLitPipeline()
            && m_renderer.m_previewNormalBuffer;
        const QRhiCommandBuffer::VertexInput segBinding(
            m_renderer.m_previewSegmentBuffer.get(), 0);
        const QRhiCommandBuffer::VertexInput litBindings[2] = {
            QRhiCommandBuffer::VertexInput(m_renderer.m_previewSegmentBuffer.get(), 0),
            QRhiCommandBuffer::VertexInput(m_renderer.m_previewNormalBuffer.get(), 0),
        };
        QRhiGraphicsPipeline *currentPipeline = nullptr;
        for (const RhiViewportRenderer::PreviewDrawRange &range : drawRanges) {
          if (range.vertexCount <= 0)
            continue;
          QRhiGraphicsPipeline *wanted =
              range.triangles
                  ? (litReady ? m_renderer.m_previewLitPipeline.get()
                              : m_renderer.m_translucentFillPipeline.get())
                  : m_renderer.m_linePipeline.get();
          if (wanted != currentPipeline) {
            m_renderer.setPipeline(cb, wanted);
            if (wanted == m_renderer.m_previewLitPipeline.get())
              cb->setVertexInput(0, 2, litBindings);
            else
              cb->setVertexInput(0, 1, &segBinding);
            currentPipeline = wanted;
          }
          cb->draw(range.vertexCount, 1, range.firstVertex);
        }
      }
    }

    if (m_renderer.m_moveEnd > 0 && m_renderer.m_moveEnd < m_renderer.m_previewDrawSpans.size()
        && m_renderer.m_previewCapBuffer && m_renderer.m_previewCapVertexCount > 0) {
      m_renderer.setPipeline(cb, m_renderer.m_translucentFillPipeline.get());
      const QRhiCommandBuffer::VertexInput capBinding(m_renderer.m_previewCapBuffer.get(), 0);
      cb->setVertexInput(0, 1, &capBinding);
      cb->draw(m_renderer.m_previewCapVertexCount);
    }

    if (m_renderer.m_showMarker && m_renderer.m_toolMarkerBuffer
        && m_renderer.m_toolMarkerVertexCount > 0) {
      m_renderer.setPipeline(cb, m_renderer.m_translucentFillPipeline.get());
      const QRhiCommandBuffer::VertexInput markerBinding(m_renderer.m_toolMarkerBuffer.get(), 0);
      cb->setVertexInput(0, 1, &markerBinding);
      cb->draw(m_renderer.m_toolMarkerVertexCount);
    }

    m_renderer.m_previewLastFrameMs = m_renderer.m_previewFrameTimer.elapsed();
    if (!m_renderer.m_previewFirstFrameDone) {
      m_renderer.m_previewFirstFrameMs = m_renderer.m_previewLastFrameMs;
      m_renderer.m_previewFirstFrameDone = true;
    }
    if (rhiPreviewPerfEnabled()) {
      qInfo("[RHI-PERF] preview frame=%lldms first=%lldms upload=%lldms segments=%u",
            m_renderer.m_previewLastFrameMs, m_renderer.m_previewFirstFrameMs,
            m_renderer.m_previewLastUploadMs, m_renderer.m_previewSegmentVertexCount / 2);
    }
  }

private:
  RhiViewportRenderer &m_renderer;
};

std::unique_ptr<IRenderPass> createGCodeToolpathPass(RhiViewportRenderer &renderer)
{
  return std::make_unique<GCodeToolpathPass>(renderer);
}

} // namespace OWzx
