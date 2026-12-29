#include "GCodeToolpathPass.h"
#include "PreviewExtrusionTemplate.h"
#include "../RhiViewportRenderer.h"
#include "../RhiViewport.h"
#include "core/rendering/AssemblyMeasureGeometry.h"
#include "core/rendering/GizmoCenter.h"
#include "core/rendering/GizmoGeometry.h"
#include "core/rendering/GizmoMath.h"
#include "core/services/PreviewRenderPackage.h"

#include <QDebug>
#include <QElapsedTimer>
#include <QThreadPool>
#include <atomic>
#include <QFile>
#include <QHash>
#include <QPainter>
#include <QQuaternion>
#include <QSvgRenderer>
#include <QVector2D>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>
#include <tuple>

namespace {
bool rhiPreviewPerfEnabled()
{
  static const bool enabled = qEnvironmentVariableIsSet("OWZX_RHI_PREVIEW_PERF");
  return enabled;
}

constexpr quint32 kPreviewUboBytes = OWzx::kPreviewUboBytes;

// Batch 3A: the extrusion template is the shared rounded-stadium tube
// (core PreviewToolpathGeometry), consumed by both the GPU instanced path
// and the CPU prism fallback expansion below.
using ExtrusionTemplate = std::array<OWzx::PreviewTemplateVertex, 18>;
using ExtrusionTemplateIndices = std::array<std::uint16_t, 96>;
using MarkerTemplate = std::array<OWzx::PreviewTemplateVertex, 8>;
using MarkerTemplateIndices = std::array<std::uint16_t, 36>;
using LineTemplate = std::array<float, 2>;
constexpr quint32 kExtrusionTemplateVertexCount =
    quint32(std::tuple_size<ExtrusionTemplate>::value);
constexpr quint32 kExtrusionTemplateIndexCount =
    quint32(std::tuple_size<ExtrusionTemplateIndices>::value);
constexpr quint32 kLineTemplateVertexCount =
    quint32(std::tuple_size<LineTemplate>::value);
constexpr quint32 kMarkerTemplateVertexCount =
    quint32(std::tuple_size<MarkerTemplate>::value);
constexpr quint32 kMarkerTemplateIndexCount =
    quint32(std::tuple_size<MarkerTemplateIndices>::value);
} // namespace

void RhiViewportRenderer::resetPreviewGpuState(bool keepCpuStaging)
{
  m_previewSegmentBuffer.reset();
  m_previewSegmentBufferBytes = 0;
  m_previewNormalBuffer.reset();
  m_previewNormalBufferBytes = 0;
  m_previewSegmentBufferUploaded = false;
  if (keepCpuStaging)
    m_previewGpuCache.releaseResources();
  else
    m_previewGpuCache.deactivate();
  m_previewUniformDirty = true;
  // P17.7: sequential-range cap buffer.
  m_previewCapBuffer.reset();
  m_previewCapBufferBytes = 0;
  m_previewCapVertexCount = 0;
  m_previewCapVertices.clear();
  m_previewCapMoveEnd = -1;
  m_conflictPlaneFillBuffer.reset();
  m_conflictPlaneFillBufferBytes = 0;
  m_conflictPlaneFillVertexCount = 0;
  m_conflictPlaneLineBuffer.reset();
  m_conflictPlaneLineBufferBytes = 0;
  m_conflictPlaneLineVertexCount = 0;
  m_conflictPlaneBufferUploaded = false;
  m_previewLastUploadMs = -1;
  m_previewLastFrameMs = -1;
  m_previewFirstFrameMs = -1;
  m_previewFirstFrameDone = false;
  // S2: the reset destroyed the segment + cap GPU buffers — re-arm their
  // registry channels so the next frame re-stages them (the old code relied
  // on the preview branch re-checking the flags every frame).
  m_prepareScene.markDirty(PrepareSceneData::DirtyPreviewSegment
                           | PrepareSceneData::DirtyPreviewCap
                           | PrepareSceneData::DirtyToolMarker);

  if (!keepCpuStaging) {
    m_previewInstancedMode = false;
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
      // Batch 3A: rounded-stadium bead template expanded on CPU (the legacy
      // GCV1 fallback path). One source of truth with the GPU instanced
      // path: the same 18-vertex template, the same z grounding (a move's z
      // is the layer TOP -- the bead spans [z - height, z], so the first
      // layer rests on the build plate instead of floating one height above
      // it), and the same smooth interpolated cross-section normals.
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

      const quint32 spanStart = quint32(m_previewVertices.size());
      const float r = seg[i].r, g = seg[i].g, bb = seg[i].b;
      const auto gv = [&](float gx, float gy, float gz) {
        Vertex v;
        v.x = gx;
        v.y = gz;  // axis swap: GCode z -> scene y
        v.z = -gy; // AXES-ROT: GCode y -> scene z is a NEGATED swap (the
                   // line/marker path negates too).
        v.r = r;
        v.g = g;
        v.b = bb;
        v.a = 1.0f;
        return v;
      };

      const auto &tpl = OWzx::stadiumTemplateVertices();
      const float normScaleW = std::max(seg[i].width, 0.01f);
      const float normScaleH = std::max(h, 0.005f);
      for (const OWzx::PreviewTemplateVertex &tv : tpl)
      {
        // Template -> GCode space, grounded: up == 1 at the move z (layer
        // top), up == 0 one height below.
        const float cx = (seg[i].x1 * (1.f - tv.px)) + (seg[i].x2 * tv.px);
        const float cy = (seg[i].y1 * (1.f - tv.px)) + (seg[i].y2 * tv.px);
        const float cz = (seg[i].z1 * (1.f - tv.px)) + (seg[i].z2 * tv.px)
            + (tv.pz - 1.f) * h;
        const float vx = cx + px * (tv.py * halfW);
        const float vy = cy + py * (tv.py * halfW);
        Vertex vert = gv(vx, vy, cz);
        m_previewVertices.append(vert);

        // Cross-section normal, inverse-transposed through the bead scale
        // exactly like the instanced vertex shader; caps point along the
        // segment direction. Body encoding: (nSide, nUp, 0) -- the zero z
        // channel separates body vertices from cap vertices.
        QVector3D nWorld;
        if (std::abs(tv.nz) > 0.5f)
        {
          nWorld = QVector3D(ux, uy, uz) * tv.nz;
        } else
        {
          QVector2D sn(tv.nx / normScaleW, tv.ny / normScaleH);
          const float snLen = sn.length();
          sn = snLen > 1e-5f ? sn / snLen : QVector2D(0.f, 1.f);
          nWorld = QVector3D(px * sn.x() + 0.f, py * sn.x() + 0.f, sn.y());
        }
        // Axis swap the normal into scene space (same negated swap as the
        // position).
        m_previewNormals.append(nWorld.x());
        m_previewNormals.append(nWorld.z());
        m_previewNormals.append(-nWorld.y());
      }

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

namespace OWzx
{

// A task owns CPU data only. It can finish after cache teardown or a QRhi
// reset. The render thread is the sole consumer and never waits for it.
struct PreviewGpuCache::Staging
{
  std::weak_ptr<const PreviewRenderPackage> source;
  PreviewUpload instances;
  PreviewUploadTargets targets;
  std::atomic_bool ready{false};
  std::atomic_bool cancelled{false};
  bool valid = false;
  QElapsedTimer requested;
  qint64 buildUs = 0;

  void build()
  {
    QElapsedTimer timer;
    if (requested.isValid())
      timer.start();
    try {
      if (auto package = source.lock(); package && !cancelled.load()) {
        instances = buildPreviewUpload(*package, cancelled, targets);
        if (cancelled.load())
          return;
        valid = true;
      }
    } catch (...) {
      qWarning("[RHI] Preview instance preparation failed");
    }
    if (timer.isValid())
      buildUs = timer.nsecsElapsed() / 1000;
    ready.store(true, std::memory_order_release);
  }
};

quint64 PreviewGpuCache::gpuBytes() const
{
  quint64 bytes = 0;
  for (const Entry &entry : entries_)
    bytes += entry.gpuBytes();
  return bytes;
}

quint64 PreviewGpuCache::residentBytes() const
{
  quint64 bytes = 0;
  for (const Entry &entry : entries_)
    bytes += entry.residentBytes();
  return bytes;
}

void PreviewGpuCache::deactivate()
{
  if (pending_)
    pending_->cancelled.store(true);
  pending_.reset();
  pendingBuffers_ = {};
  active_ = false;
  activity_ = {};
  for (auto it = entries_.begin(); it != entries_.end();) {
    if (it->source.expired() || it->residentBytes() > maxBytes_) {
      it = entries_.erase(it);
      ++evictions_;
    } else {
      ++it;
    }
  }
}

void PreviewGpuCache::releaseResources()
{
  if (pending_)
    pending_->cancelled.store(true);
  pending_.reset();
  pendingBuffers_ = {};
  entries_.clear();
  failedSource_.reset();
  failedResult_ = 0;
  active_ = false;
  activity_ = {};
  device_ = nullptr;
  ++resets_;
}

void PreviewGpuCache::makeRoom(quint64 required)
{
  quint64 retained = residentBytes();
  while (!entries_.empty() && (entries_.size() >= maxEntries_ || required + retained > maxBytes_)) {
    retained -= entries_.back().residentBytes();
    entries_.pop_back();
    ++evictions_;
  }
}

void PreviewGpuCache::prepareDestinations(const PreviewRenderPackage &package)
{
  if (device_->backend() != QRhi::Metal || !device_->isFeatureSupported(QRhi::Compute))
    return;

  // Allocate only once the previous worker has drained. The package counts
  // exclude degenerate moves, while the source and time tables retain them.
  const auto &kinds = package.kindCounts;
  const qint64 markers = qint64(kinds[PreviewKindRetract]) + kinds[PreviewKindUnretract]
      + kinds[PreviewKindToolChange] + kinds[PreviewKindSeam];
  if (markers < 0 || quint64(package.beadCount) + package.lineCount + markers > package.segments.size())
    return;
  const quint64 beadBytes = quint64(package.beadCount) * sizeof(GpuToolpathInstance);
  const quint64 lineBytes = quint64(package.lineCount) * sizeof(GpuPreviewLineInstance);
  const quint64 markerBytes = quint64(markers) * sizeof(GpuPreviewMarkerInstance);
  makeRoom(beadBytes + lineBytes + markerBytes);
  const auto map = [&](Stream &stream, PreviewUploadTarget &target, quint64 bytes) {
    if (!bytes || bytes > std::numeric_limits<quint32>::max())
      return;
    auto buffer = RhiDeviceContext::createImmutableGeometry(device_, QRhiBuffer::VertexBuffer, quint32(bytes));
    if (auto lease = RhiDeviceContext::initialWriteMapping(buffer.get())) {
      target = {std::move(lease), quint32(bytes)};
      stream.buffer = std::move(buffer);
    }
  };
  map(pendingBuffers_.extrusions, pending_->targets.extrusions, beadBytes);
  map(pendingBuffers_.lines, pending_->targets.lines, lineBytes);
  map(pendingBuffers_.markers, pending_->targets.markers, markerBytes);
}

bool PreviewGpuCache::activate(const RhiDeviceContext &device, QRhiResourceUpdateBatch *updates,
                               const std::shared_ptr<const PreviewRenderPackage> &package)
{
  if (device_ && device_ != device.rhi())
    releaseResources();
  if (!package || !device.isValid() || !updates) {
    deactivate();
    return false;
  }
  if (failedSource_.lock() == package && failedResult_ == package->resultId)
    return false;
  if (active_ && active()->source.lock() == package) {
    activity_ = {};
    activity_.hit = true;
    return true;
  }
  if (active_ || (pending_ && pending_->source.lock() != package))
    deactivate();
  failedSource_.reset();
  failedResult_ = 0;
  device_ = device.rhi();

  for (auto it = entries_.begin(); it != entries_.end();) {
    if (it->plate == package->plateResultKey && it->result == package->resultId
        && it->source.lock() == package) {
      entries_.splice(entries_.begin(), entries_, it);
      active_ = true;
      activity_.hit = true;
      return true;
    }
    // A reader may still hold an earlier result for this plate. The CPU
    // cache has already replaced it. External files have no plate key.
    if (it->source.expired() || (it->plate >= 0 && it->plate == package->plateResultKey)) {
      it = entries_.erase(it);
      ++evictions_;
    } else {
      ++it;
    }
  }

  const bool measure = rhiPreviewPerfEnabled();
  if (!pending_) {
    pending_ = std::make_shared<Staging>();
    pending_->source = package;
    if (measure)
      pending_->requested.start();
  }
  if (!pending_->ready.load(std::memory_order_acquire)) {
    // One build per viewport, even under rapid plate changes. Superseding
    // the request drops the old staging as soon as its worker returns.
    if (building_.expired()) {
      prepareDestinations(*package);
      building_ = pending_;
      QThreadPool::globalInstance()->start([job = building_] {
        if (auto current = job.lock())
          current->build();
      });
    }
    return false;
  }
  auto staged = std::move(pending_);
  Entry entry = std::move(pendingBuffers_);
  if (!staged->valid) {
    failedSource_ = package;
    failedResult_ = package->resultId;
    return false;
  }
  QElapsedTimer timer;
  if (measure) {
    activity_.stagingUs = staged->requested.nsecsElapsed() / 1000;
    activity_.buildUs = staged->buildUs;
    timer.start();
  }
  ++activity_.builds;
  auto &built = staged->instances;
  entry.source = package;
  entry.plate = package->plateResultKey;
  entry.result = package->resultId;
  const auto describe = [](Stream &stream, PreviewUploadStream &data) {
    stream.count = data.count;
    if (!data.writtenDirectly)
      stream.buffer.reset();
    stream.bytes = stream.buffer ? stream.buffer->size() : quint32(data.bytes.size());
    stream.layers = std::move(data.layers);
  };
  describe(entry.extrusions, built.extrusions);
  describe(entry.lines, built.lines);
  describe(entry.markers, built.markers);

  // Evict before allocating. Keep the active job drawable even if it alone
  // exceeds the budget. No pending upload may refer to a discarded buffer.
  makeRoom(entry.residentBytes());

  // Create the complete set before recording any updates. On allocation
  // pressure, discard inactive entries and retry once with the same staging.
  const auto allocate = [&]() {
    for (Stream *stream : {&entry.extrusions, &entry.lines, &entry.markers}) {
      if (!stream->bytes || stream->buffer)
        continue;
      stream->buffer = RhiDeviceContext::createImmutableGeometry(
          device.rhi(), QRhiBuffer::VertexBuffer, stream->bytes);
      if (!stream->buffer)
        return false;
    }
    return true;
  };
  if (!allocate()) {
    if (entries_.empty()) {
      failedSource_ = package;
      failedResult_ = package->resultId;
      return false;
    }
    evictions_ += entries_.size();
    entries_.clear();
    if (!allocate()) {
      failedSource_ = package;
      failedResult_ = package->resultId;
      return false;
    }
  }

  const auto upload = [&](const Stream &stream, PreviewUploadStream &instances) {
    if (!stream.buffer)
      return;
    if (instances.writtenDirectly)
      activity_.directBytes += stream.bytes;
    else
      updates->uploadStaticBuffer(stream.buffer.get(), std::move(instances.bytes));
    ++activity_.uploads;
    activity_.uploadBytes += stream.bytes;
  };
  upload(entry.extrusions, built.extrusions);
  upload(entry.lines, built.lines);
  upload(entry.markers, built.markers);
  if (measure)
    activity_.enqueueUs += timer.nsecsElapsed() / 1000;
  entries_.push_front(std::move(entry));
  active_ = true;
  return true;
}

} // namespace OWzx

bool RhiViewportRenderer::uploadPreviewInstancedBuffers(QRhiResourceUpdateBatch *updates)
{
  if (!updates || !rhi())
    return false;

  if (!m_previewTemplateUploaded)
  {
    const auto bead = OWzx::previewExtrusionTemplateForUpload(rhi()->backend());
    if (!ensureBuffer(m_previewTemplateBuffer, bead.vertexBytes, m_previewTemplateBufferBytes,
                      QRhiBuffer::VertexBuffer))
      return false;
    if (!ensureBuffer(m_previewTemplateIndexBuffer, bead.indexBytes,
                      m_previewTemplateIndexBytes, QRhiBuffer::IndexBuffer))
      return false;
    updates->uploadStaticBuffer(m_previewTemplateBuffer.get(), 0, bead.vertexBytes, bead.vertices);
    updates->uploadStaticBuffer(m_previewTemplateIndexBuffer.get(), 0, bead.indexBytes, bead.indices);

    const auto &markerVerts = OWzx::markerTemplateVertices();
    const auto &markerIndices = OWzx::markerTemplateIndices();
    const quint32 markerVertBytes =
        quint32(markerVerts.size() * sizeof(OWzx::PreviewTemplateVertex));
    const quint32 markerIndexBytes = quint32(markerIndices.size() * sizeof(std::uint16_t));
    if (!ensureBuffer(m_previewMarkerTemplateBuffer, markerVertBytes,
                      m_previewMarkerTemplateBufferBytes, QRhiBuffer::VertexBuffer))
      return false;
    if (!ensureBuffer(m_previewMarkerTemplateIndexBuffer, markerIndexBytes,
                      m_previewMarkerTemplateIndexBytes, QRhiBuffer::IndexBuffer))
      return false;
    updates->uploadStaticBuffer(m_previewMarkerTemplateBuffer.get(), 0, markerVertBytes,
                                markerVerts.data());
    updates->uploadStaticBuffer(m_previewMarkerTemplateIndexBuffer.get(), 0, markerIndexBytes,
                                markerIndices.data());

    const auto &lineT = OWzx::previewLineTemplateT();
    const quint32 lineTBytes = quint32(lineT.size() * sizeof(float));
    if (!ensureBuffer(m_previewLineTemplateBuffer, lineTBytes,
                      m_previewLineTemplateBufferBytes, QRhiBuffer::VertexBuffer))
      return false;
    updates->uploadStaticBuffer(m_previewLineTemplateBuffer.get(), 0, lineTBytes,
                                lineT.data());
    m_previewTemplateUploaded = true;
  }

  if (m_previewGpuCache.active())
    return true;
  const bool ready = m_previewSnapshot
      && m_previewGpuCache.activate(m_deviceContext, updates, m_previewSnapshot->package);
  if (m_previewGpuCache.pending())
    update();
  return ready;
}

bool RhiViewportRenderer::updatePreviewUniformBuffer(QRhiResourceUpdateBatch *updates)
{
  if (!updates || !rhi() || !ensurePreviewInstancedPipeline())
    return false;
  if (!m_previewUniformBuffer || !m_previewSnapshot)
    return false;

  std::array<char, kPreviewUboBytes> raw;
  OWzx::fillPreviewUbo(raw.data(), m_previewSnapshot->viewState, m_layerMin,
                      m_layerMax, m_moveEnd, m_roleVisibility, renderTarget()->pixelSize().height());

  updates->updateDynamicBuffer(m_previewUniformBuffer.get(), 0, kPreviewUboBytes, raw.data());
  m_previewUniformDirty = false;
  return true;
}

namespace {
// Shared pipeline assembly for the three instanced preview pipelines
// (extrusion beads, travel/wipe lines, option markers). All bind the same
// {camera, PreviewBlock} pair (m_previewInstancedSrb), depth-test + write,
// opaque.
bool buildPreviewInstancedPipeline(int sampleCount,
                                   QRhiRenderPassDescriptor *renderPassDescriptor,
                                   QRhiShaderResourceBindings *srb,
                                   QRhiGraphicsPipeline &pipeline,
                                   const QShader &vertexShader,
                                   const QShader &fragmentShader,
                                   QRhiGraphicsPipeline::Topology topology,
                                   const QRhiVertexInputLayout &inputLayout,
                                   QRhiGraphicsPipeline::CullMode cullMode = QRhiGraphicsPipeline::None)
{
  pipeline.setSampleCount(sampleCount);
  pipeline.setTopology(topology);
  pipeline.setCullMode(cullMode);
  pipeline.setShaderStages({
      QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
      QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
  });
  pipeline.setShaderResourceBindings(srb);
  pipeline.setVertexInputLayout(inputLayout);
  pipeline.setRenderPassDescriptor(renderPassDescriptor);
  pipeline.setDepthTest(true);
  pipeline.setDepthWrite(true);
  pipeline.setTargetBlends({});
  return pipeline.create();
}
} // namespace

QRhiVertexInputLayout OWzx::previewExtrusionInputLayout()
{
  QRhiVertexInputLayout layout;
  layout.setBindings({
      QRhiVertexInputBinding(sizeof(OWzx::PreviewTemplateVertex), QRhiVertexInputBinding::PerVertex),
      QRhiVertexInputBinding(sizeof(GpuToolpathInstance), QRhiVertexInputBinding::PerInstance),
  });
  layout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, offsetof(OWzx::PreviewTemplateVertex, px)),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float3, offsetof(OWzx::PreviewTemplateVertex, nx)),
      QRhiVertexInputAttribute(1, 2, QRhiVertexInputAttribute::Float4, offsetof(GpuToolpathInstance, x1)),
      QRhiVertexInputAttribute(1, 3, QRhiVertexInputAttribute::Float4, offsetof(GpuToolpathInstance, x2)),
      QRhiVertexInputAttribute(1, 4, QRhiVertexInputAttribute::Float4, offsetof(GpuToolpathInstance, layer)),
      QRhiVertexInputAttribute(1, 5, QRhiVertexInputAttribute::Float4, offsetof(GpuToolpathInstance, feedrate)),
      QRhiVertexInputAttribute(1, 6, QRhiVertexInputAttribute::Float4, offsetof(GpuToolpathInstance, acceleration)),
      QRhiVertexInputAttribute(1, 7, QRhiVertexInputAttribute::Float4, offsetof(GpuToolpathInstance, actualSpeed)),
  });
  return layout;
}

bool RhiViewportRenderer::ensurePreviewInstancedPipeline()
{
  if (m_previewInstancedPipeline)
    return true;
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr)
    return false;
  // On a fresh device the camera upload runs after pass preparation.
  // Create its binding now so this first frame also gets a valid preview UBO.
  if (!m_cameraUniformBuffer && !ensurePipelines())
    return false;

  if (!ensureBuffer(m_previewUniformBuffer, kPreviewUboBytes, m_previewUniformBufferBytes,
                    QRhiBuffer::UniformBuffer)) {
    return false;
  }

  if (!m_previewInstancedSrb) {
    m_previewInstancedSrb.reset(rhi()->newShaderResourceBindings());
    m_previewInstancedSrb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(
            0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
            m_cameraUniformBuffer.get()),
        QRhiShaderResourceBinding::uniformBuffer(
            1, QRhiShaderResourceBinding::VertexStage,
            m_previewUniformBuffer.get()),
    });
    if (!m_previewInstancedSrb->create()) {
      m_previewInstancedSrb.reset();
      return false;
    }
  }

  const QShader vertexShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/gcode_instanced.vert.qsb"));
  const QShader fragmentShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/gcode_instanced.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
    return false;

  m_renderPassDescriptor = renderTarget()->renderPassDescriptor();
  m_previewInstancedPipeline.reset(rhi()->newGraphicsPipeline());
  // stadiumTemplateIndices() defines closed solid beads with uniform CW
  // inward winding; after uploadCameraUniform()'s clip-Y flip, outward faces
  // are CCW/front and interior faces are back, so Back culls half the tris.
  if (!buildPreviewInstancedPipeline(renderTarget()->sampleCount(),
                                     m_renderPassDescriptor, m_previewInstancedSrb.get(),
                                     *m_previewInstancedPipeline, vertexShader,
                                     fragmentShader, QRhiGraphicsPipeline::Triangles,
                                     OWzx::previewExtrusionInputLayout(),
                                     QRhiGraphicsPipeline::Back)) {
    m_previewInstancedPipeline.reset();
    return false;
  }
  return true;
}

// Batch 3A: GPU-filtered travel/wipe line pipeline. Lines topology with a
// 2-vertex {t} template and a 64-byte per-instance record.
QRhiVertexInputLayout OWzx::previewLineInputLayout()
{
  QRhiVertexInputLayout layout;
  layout.setBindings({
      QRhiVertexInputBinding(sizeof(float), QRhiVertexInputBinding::PerVertex),
      QRhiVertexInputBinding(sizeof(GpuPreviewLineInstance), QRhiVertexInputBinding::PerInstance),
  });
  layout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float, 0),
      QRhiVertexInputAttribute(1, 1, QRhiVertexInputAttribute::Float4, offsetof(GpuPreviewLineInstance, x1)),
      QRhiVertexInputAttribute(1, 2, QRhiVertexInputAttribute::Float4, offsetof(GpuPreviewLineInstance, x2)),
      QRhiVertexInputAttribute(1, 3, QRhiVertexInputAttribute::Float4, offsetof(GpuPreviewLineInstance, feedrate)),
      QRhiVertexInputAttribute(1, 4, QRhiVertexInputAttribute::Float4, offsetof(GpuPreviewLineInstance, layer)),
  });
  return layout;
}

bool RhiViewportRenderer::ensurePreviewLinePipeline()
{
  if (m_previewLineInstancedPipeline)
    return true;
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr
      || !m_cameraUniformBuffer || !m_previewInstancedSrb)
    return false;

  const QShader vertexShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/gcode_lines.vert.qsb"));
  const QShader fragmentShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/gcode_lines.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
    return false;

  m_renderPassDescriptor = renderTarget()->renderPassDescriptor();
  m_previewLineInstancedPipeline.reset(rhi()->newGraphicsPipeline());
  if (!buildPreviewInstancedPipeline(renderTarget()->sampleCount(),
                                     m_renderPassDescriptor, m_previewInstancedSrb.get(),
                                     *m_previewLineInstancedPipeline, vertexShader,
                                     fragmentShader, QRhiGraphicsPipeline::Lines,
                                     OWzx::previewLineInputLayout())) {
    m_previewLineInstancedPipeline.reset();
    return false;
  }
  return true;
}

// Batch 3A: GPU-instanced option-marker pipeline (retract / unretract /
// seam / tool-change diamonds, upstream OptionTemplate).
QRhiVertexInputLayout OWzx::previewMarkerInputLayout()
{
  QRhiVertexInputLayout layout;
  layout.setBindings({
      QRhiVertexInputBinding(sizeof(OWzx::PreviewTemplateVertex), QRhiVertexInputBinding::PerVertex),
      QRhiVertexInputBinding(sizeof(GpuPreviewMarkerInstance), QRhiVertexInputBinding::PerInstance),
  });
  layout.setAttributes({
      QRhiVertexInputAttribute(0, 0, QRhiVertexInputAttribute::Float3, offsetof(OWzx::PreviewTemplateVertex, px)),
      QRhiVertexInputAttribute(0, 1, QRhiVertexInputAttribute::Float3, offsetof(OWzx::PreviewTemplateVertex, nx)),
      QRhiVertexInputAttribute(1, 2, QRhiVertexInputAttribute::Float4, offsetof(GpuPreviewMarkerInstance, x)),
      QRhiVertexInputAttribute(1, 3, QRhiVertexInputAttribute::Float4, offsetof(GpuPreviewMarkerInstance, baseR)),
      QRhiVertexInputAttribute(1, 4, QRhiVertexInputAttribute::Float4, offsetof(GpuPreviewMarkerInstance, move)),
  });
  return layout;
}

bool RhiViewportRenderer::ensurePreviewMarkerPipeline()
{
  if (m_previewMarkerInstancedPipeline)
    return true;
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr
      || !m_cameraUniformBuffer || !m_previewInstancedSrb)
    return false;

  const QShader vertexShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/gcode_markers.vert.qsb"));
  const QShader fragmentShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/gcode_markers.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
    return false;

  m_renderPassDescriptor = renderTarget()->renderPassDescriptor();
  m_previewMarkerInstancedPipeline.reset(rhi()->newGraphicsPipeline());
  if (!buildPreviewInstancedPipeline(renderTarget()->sampleCount(),
                                     m_renderPassDescriptor, m_previewInstancedSrb.get(),
                                     *m_previewMarkerInstancedPipeline, vertexShader,
                                     fragmentShader, QRhiGraphicsPipeline::Triangles,
                                     OWzx::previewMarkerInputLayout())) {
    m_previewMarkerInstancedPipeline.reset();
    return false;
  }
  return true;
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
  if (m_moveEnd <= 0)
    return;

  if (m_previewInstancedMode && m_previewSnapshot && m_previewSnapshot->package)
  {
    const auto *it = OWzx::previewCapSegment(*m_previewSnapshot->package, m_moveEnd);
    if (!it || !OWzx::previewSegmentIsExtrusion(*it))
      return;
    const float sx1 = it->x1, sy1 = it->z1, sz1 = -it->y1;
    const float sx2 = it->x2, sy2 = it->z2, sz2 = -it->y2;
    const float dx = sx2 - sx1, dz = sz2 - sz1;
    const float xzLen = std::sqrt(dx * dx + dz * dz);
    if (xzLen < 1e-6f)
      return;
    const float px = dz / xzLen;
    const float pz = -dx / xzLen;
    const float halfW = it->width > 0.01f ? it->width * 0.5f : 0.15f;
    const float h = it->height > 0.005f ? it->height : 0.2f;
    // Batch 3A z grounding: the move z is the layer TOP, so the cap spans
    // [z - height, z] like the stadium bead it closes.
    const Vertex c0{sx2 - px * halfW, sy2,     sz2 - pz * halfW, 0.18f, 0.18f, 0.18f, 1.0f};
    const Vertex c1{sx2 + px * halfW, sy2,     sz2 + pz * halfW, 0.18f, 0.18f, 0.18f, 1.0f};
    const Vertex c2{c1.x,             sy2 - h, c1.z,             0.18f, 0.18f, 0.18f, 1.0f};
    const Vertex c3{c0.x,             sy2 - h, c0.z,             0.18f, 0.18f, 0.18f, 1.0f};
    m_previewCapVertices = {c0, c1, c2, c0, c2, c3};
    return;
  }

  if (m_moveEnd >= m_previewDrawSpans.size())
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

// Phase 238 (PREV-02) + batch 4A: tool marker -- the realistic hotend
// silhouette at the current sequential-view position (upstream
// GCodeViewer::SequentialView::Marker::render GCodeViewer.cpp:306-330).
// Position/visibility come from the RhiViewport markerX/Y/Z/showMarker
// properties (driven by PreviewViewModel::updateToolPositionData during
// playback); the G-code (x,y,z) convention maps to scene (x,z,y) like the
// preview segments (AXES-ROT). TRANSFORM-ONLY update contract: the static
// nozzle mesh (GizmoGeometry::buildNozzleMarkerVertices, built once at the
// origin) uploads exactly once per device; every playback tick / scrub only
// writes the 16-byte NozzleBlock offset UBO -- zero CPU vertex rebuilds and
// zero static-buffer uploads on move.
bool RhiViewportRenderer::uploadToolMarkerBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  // Both draw paths check visibility. Retain the uploaded mesh across toggles.
  if (!m_showMarker)
    return true;

  if (m_toolMarkerVertexCount == 0)
  {
    // ONE static upload of the origin-built nozzle mesh (vertex + parallel
    // lit normals). Never re-runs on a position change -- only after a
    // device/scene resource rebuild resets the count.
    QVector<GizmoVertex> verts;
    QVector<float> normals;
    GizmoGeometry::buildNozzleMarkerVertices(verts, normals);
    if (verts.isEmpty())
      return false;
    const quint32 vertexBytes = quint32(verts.size()) * sizeof(GizmoVertex);
    const quint32 normalBytes = quint32(normals.size()) * sizeof(float);
    if (!ensureBuffer(m_toolMarkerBuffer, vertexBytes, m_toolMarkerBufferBytes,
                      QRhiBuffer::VertexBuffer))
      return false;
    if (!ensureBuffer(m_nozzleNormalBuffer, normalBytes, m_nozzleNormalBufferBytes,
                      QRhiBuffer::VertexBuffer))
      return false;
    updates->uploadStaticBuffer(m_toolMarkerBuffer.get(), 0, vertexBytes,
                                verts.constData());
    updates->uploadStaticBuffer(m_nozzleNormalBuffer.get(), 0, normalBytes,
                                normals.constData());
    m_toolMarkerVertexCount = quint32(verts.size());
  }

  // Transform-only move: refresh the NozzleBlock offset when synchronize()
  // saw a position change. marker props carry gcode (x, y=depth, z=up);
  // scene = (x, z, -y) -- AXES-ROT rotation mapping.
  if (m_nozzleOffsetDirty)
  {
    if (!ensureDynamicBuffer(m_nozzleUniformBuffer, 256, m_nozzleUniformBufferBytes,
                             QRhiBuffer::UniformBuffer))
      return false;
    const float offset[4] = {m_markerX, m_markerZ, -m_markerY, 0.f};
    updates->updateDynamicBuffer(m_nozzleUniformBuffer.get(), 0, sizeof(offset),
                                 offset);
    m_nozzleOffsetDirty = false;
  }
  return true;
}

// Batch 4A: lit pipeline for the nozzle mesh (nozzle_marker.vert +
// model_lit.frag). Translucent blend / depth-test-on / depth-write-off so
// the toolpath stays visible under the marker, matching the translucent
// fill pipeline settings the old marker drew through.
bool RhiViewportRenderer::ensureNozzlePipeline()
{
  if (m_nozzlePipeline && m_nozzleSrb)
    return true;
  if (m_pipelineFailed || rhi() == nullptr || renderTarget() == nullptr
      || m_cameraUniformBuffer == nullptr)
    return false;

  const QShader vertexShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/nozzle_marker.vert.qsb"));
  const QShader fragmentShader = loadShader(
      QStringLiteral(":/rhi_viewport/shaders/model_lit.frag.qsb"));
  if (!vertexShader.isValid() || !fragmentShader.isValid())
    return false;

  if (!m_nozzleUniformBuffer
      && !ensureDynamicBuffer(m_nozzleUniformBuffer, 256, m_nozzleUniformBufferBytes,
                              QRhiBuffer::UniformBuffer))
    return false;

  if (!m_nozzleSrb)
  {
    // Binding 0 = shared camera UBO (both stages, like model_lit); binding 1
    // = the per-frame NozzleBlock offset (vertex stage only).
    m_nozzleSrb.reset(rhi()->newShaderResourceBindings());
    m_nozzleSrb->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(
            0,
            QRhiShaderResourceBinding::VertexStage
                | QRhiShaderResourceBinding::FragmentStage,
            m_cameraUniformBuffer.get()),
        QRhiShaderResourceBinding::uniformBuffer(
            1, QRhiShaderResourceBinding::VertexStage, m_nozzleUniformBuffer.get()),
    });
    if (!m_nozzleSrb->create()) {
      m_nozzleSrb.reset();
      return false;
    }
  }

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
  m_nozzlePipeline.reset(rhi()->newGraphicsPipeline());
  m_nozzlePipeline->setSampleCount(renderTarget()->sampleCount());
  m_nozzlePipeline->setTopology(QRhiGraphicsPipeline::Triangles);
  m_nozzlePipeline->setShaderStages({
      QRhiShaderStage(QRhiShaderStage::Vertex, vertexShader),
      QRhiShaderStage(QRhiShaderStage::Fragment, fragmentShader),
  });
  m_nozzlePipeline->setShaderResourceBindings(m_nozzleSrb.get());
  m_nozzlePipeline->setVertexInputLayout(inputLayout);
  m_nozzlePipeline->setRenderPassDescriptor(m_renderPassDescriptor);
  // Translucent marker semantics (matches m_translucentFillPipeline):
  // depth test keeps the marker behind nearer toolpath beads, depth writes
  // stay off so it never occludes later draws, blending carries alpha 0.55.
  m_nozzlePipeline->setDepthTest(true);
  m_nozzlePipeline->setDepthWrite(false);
  QRhiGraphicsPipeline::TargetBlend blend;
  blend.enable = true;
  blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
  blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
  blend.srcAlpha = QRhiGraphicsPipeline::One;
  blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
  m_nozzlePipeline->setTargetBlends({blend});
  if (!m_nozzlePipeline->create()) {
    m_nozzlePipeline.reset();
    return false;
  }
  return true;
}

bool RhiViewportRenderer::uploadConflictPlaneBuffer(QRhiResourceUpdateBatch *updates)
{
  if (updates == nullptr || rhi() == nullptr)
    return false;
  if (m_conflictPlaneBufferUploaded)
    return true;
  if (!m_conflictActive)
  {
    m_conflictPlaneBufferUploaded = true;
    m_conflictPlaneFillVertexCount = 0;
    m_conflictPlaneLineVertexCount = 0;
    return true;
  }

  float minX = m_prepareScene.bedOriginX();
  float maxX = minX + m_prepareScene.bedWidth();
  float minZ = m_prepareScene.bedOriginY();
  float maxZ = minZ + m_prepareScene.bedDepth();
  if (m_previewSnapshot && m_previewSnapshot->package && m_previewSnapshot->package->hasSceneBounds)
  {
    const auto &pkg = *m_previewSnapshot->package;
    minX = pkg.sceneMinX - 4.0f;
    maxX = pkg.sceneMaxX + 4.0f;
    minZ = pkg.sceneMinZ - 4.0f;
    maxZ = pkg.sceneMaxZ + 4.0f;
  }
  const float y = m_conflictHeightMm;

  const GizmoVertex fillVerts[6] = {
      {minX, y, minZ, 0.95f, 0.22f, 0.22f, 0.22f},
      {maxX, y, minZ, 0.95f, 0.22f, 0.22f, 0.22f},
      {maxX, y, maxZ, 0.95f, 0.22f, 0.22f, 0.22f},
      {minX, y, minZ, 0.95f, 0.22f, 0.22f, 0.22f},
      {maxX, y, maxZ, 0.95f, 0.22f, 0.22f, 0.22f},
      {minX, y, maxZ, 0.95f, 0.22f, 0.22f, 0.22f},
  };
  const GizmoVertex lineVerts[8] = {
      {minX, y, minZ, 1.0f, 0.28f, 0.28f, 0.90f},
      {maxX, y, minZ, 1.0f, 0.28f, 0.28f, 0.90f},
      {maxX, y, minZ, 1.0f, 0.28f, 0.28f, 0.90f},
      {maxX, y, maxZ, 1.0f, 0.28f, 0.28f, 0.90f},
      {maxX, y, maxZ, 1.0f, 0.28f, 0.28f, 0.90f},
      {minX, y, maxZ, 1.0f, 0.28f, 0.28f, 0.90f},
      {minX, y, maxZ, 1.0f, 0.28f, 0.28f, 0.90f},
      {minX, y, minZ, 1.0f, 0.28f, 0.28f, 0.90f},
  };

  const quint32 fillBytes = quint32(sizeof(fillVerts));
  const quint32 lineBytes = quint32(sizeof(lineVerts));
  if (!ensureBuffer(m_conflictPlaneFillBuffer, fillBytes, m_conflictPlaneFillBufferBytes,
                    QRhiBuffer::VertexBuffer))
    return false;
  if (!ensureBuffer(m_conflictPlaneLineBuffer, lineBytes, m_conflictPlaneLineBufferBytes,
                    QRhiBuffer::VertexBuffer))
    return false;

  updates->uploadStaticBuffer(m_conflictPlaneFillBuffer.get(), 0, fillBytes, fillVerts);
  updates->uploadStaticBuffer(m_conflictPlaneLineBuffer.get(), 0, lineBytes, lineVerts);
  m_conflictPlaneFillVertexCount = 6;
  m_conflictPlaneLineVertexCount = 8;
  m_conflictPlaneBufferUploaded = true;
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
      if (m_renderer.m_previewInstancedMode) {
        // A resize or DPR change can leave both the camera aspect and the
        // toolpath snapshot unchanged. Only the lighting footprint changes.
        const int height = m_renderer.renderTarget()->pixelSize().height();
        if (height != m_targetHeightPx) {
          m_targetHeightPx = height;
          m_renderer.m_previewUniformDirty = true;
        }
        if ((channels & PrepareSceneData::DirtyPreviewSegment)
            || !m_renderer.m_previewGpuCache.active()
            || !m_renderer.m_previewTemplateUploaded
            || m_renderer.m_previewUniformDirty) {
          const bool bufsOk = m_renderer.uploadPreviewInstancedBuffers(updates);
          const bool uboOk = !m_renderer.m_previewUniformDirty
              || m_renderer.updatePreviewUniformBuffer(updates);
          if (bufsOk && uboOk)
            handled |= PrepareSceneData::DirtyPreviewSegment;
        } else {
          handled |= PrepareSceneData::DirtyPreviewSegment;
        }
      } else if (channels & PrepareSceneData::DirtyPreviewSegment) {
        if (m_renderer.m_previewSegmentBufferUploaded || m_renderer.m_previewVertices.isEmpty()) {
          handled |= PrepareSceneData::DirtyPreviewSegment;
        } else if (m_renderer.uploadPreviewSegmentBuffer(updates)) {
          m_renderer.m_previewSegmentBufferUploaded = true;
          handled |= PrepareSceneData::DirtyPreviewSegment;
        }
      }
      if ((channels & PrepareSceneData::DirtyToolMarker)
          && m_renderer.uploadToolMarkerBuffer(updates)
          && m_renderer.uploadConflictPlaneBuffer(updates)) {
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

    if (m_renderer.m_previewInstancedMode) {
      const auto &cache = m_renderer.m_previewGpuCache;
      const auto *entry = cache.active();
      if (!entry || !m_renderer.m_previewTemplateUploaded || m_renderer.m_previewUniformDirty)
        return;
      const int layerLow = std::min(m_renderer.m_layerMin, m_renderer.m_layerMax);
      const int layerHigh = std::max(m_renderer.m_layerMin, m_renderer.m_layerMax);
      bool drewInstances = false;
      // The pass removes hidden runs up front. The shader checks exact move,
      // role, kind and filament masks within the remaining ranges.
      const auto drawStream = [&](size_t streamIndex, const PreviewGpuCache::Stream &stream,
                                  QRhiGraphicsPipeline *pipeline, QRhiBuffer *vertices,
                                  QRhiBuffer *indices, quint32 templateCount, quint32 stride) {
        auto &passes = m_renderer.m_previewPasses;
        const auto &ranges = passes.ranges(streamIndex);
        if (ranges.empty())
          return;
        Q_ASSERT(templateCount == PreviewPassBudget::cost[streamIndex]);
        const auto bind = [&] {
          m_renderer.setPipeline(cb, pipeline, m_renderer.m_previewInstancedSrb.get());
        };
        bind();
        for (const auto &range : ranges) {
          quint32 first = range.firstInstance;
          quint32 left = range.instanceCount;
          while (left) {
            const quint32 n = passes.take(left, templateCount);
            if (!n) {
              cb->endPass();
              auto *next = passes.resume();
              cb->beginPass(next, Qt::transparent, {1.0f, 0});
              m_renderer.resetPassBindings();
              bind();
              const QSize size = next->pixelSize();
              cb->setViewport({0, 0, float(size.width()), float(size.height())});
              continue;
            }
            const QRhiCommandBuffer::VertexInput bindings[2] = {
                {vertices, 0}, {stream.buffer.get(), first * stride}};
            cb->setVertexInput(0, 2, bindings, indices, 0, QRhiCommandBuffer::IndexUInt16);
            if (indices)
              cb->drawIndexed(templateCount, n);
            else
              cb->draw(templateCount, n);
            first += n;
            left -= n;
          }
        }
        drewInstances = true;
        m_renderer.setSrb(cb, m_renderer.m_srb.get());
      };
      if (entry->extrusions.buffer && m_renderer.ensurePreviewInstancedPipeline())
        drawStream(0, entry->extrusions, m_renderer.m_previewInstancedPipeline.get(),
                   m_renderer.m_previewTemplateBuffer.get(),
                   m_renderer.m_previewTemplateIndexBuffer.get(),
                   kExtrusionTemplateIndexCount, sizeof(GpuToolpathInstance));
      if (entry->lines.buffer && m_renderer.ensurePreviewLinePipeline())
        drawStream(1, entry->lines, m_renderer.m_previewLineInstancedPipeline.get(),
                   m_renderer.m_previewLineTemplateBuffer.get(), nullptr,
                   kLineTemplateVertexCount, sizeof(GpuPreviewLineInstance));
      if (entry->markers.buffer && m_renderer.ensurePreviewMarkerPipeline())
        drawStream(2, entry->markers, m_renderer.m_previewMarkerInstancedPipeline.get(),
                   m_renderer.m_previewMarkerTemplateBuffer.get(),
                   m_renderer.m_previewMarkerTemplateIndexBuffer.get(),
                   kMarkerTemplateIndexCount, sizeof(GpuPreviewMarkerInstance));

      if (m_renderer.m_previewCapBuffer && m_renderer.m_previewCapVertexCount > 0
          && previewCapVisible(*m_renderer.m_previewSnapshot, m_renderer.m_moveEnd,
                               layerLow, layerHigh, m_renderer.m_roleVisibility)) {
        m_renderer.setPipeline(cb, m_renderer.m_translucentFillPipeline.get(), m_renderer.m_srb.get());
        const QRhiCommandBuffer::VertexInput capBinding(m_renderer.m_previewCapBuffer.get(), 0);
        cb->setVertexInput(0, 1, &capBinding);
        cb->draw(m_renderer.m_previewCapVertexCount);
      }

      if (m_renderer.m_showMarker && m_renderer.m_toolMarkerVertexCount > 0
          && m_renderer.ensureNozzlePipeline()) {
        // Batch 4A: the lit nozzle draws through its own SRB (camera UBO +
        // NozzleBlock offset) -- the position lives in the UBO, not in the
        // vertex data, so this draw never rebuilds or re-uploads geometry.
        m_renderer.setPipeline(cb, m_renderer.m_nozzlePipeline.get(),
                               m_renderer.m_nozzleSrb.get());
        const QRhiCommandBuffer::VertexInput nozzleBindings[2] = {
            QRhiCommandBuffer::VertexInput(m_renderer.m_toolMarkerBuffer.get(), 0),
            QRhiCommandBuffer::VertexInput(m_renderer.m_nozzleNormalBuffer.get(), 0),
        };
        cb->setVertexInput(0, 2, nozzleBindings);
        cb->draw(m_renderer.m_toolMarkerVertexCount);
      }

      if (m_renderer.m_conflictActive && m_renderer.m_conflictPlaneFillBuffer
          && m_renderer.m_conflictPlaneFillVertexCount > 0) {
        m_renderer.setPipeline(cb, m_renderer.m_translucentFillPipeline.get(), m_renderer.m_srb.get());
        const QRhiCommandBuffer::VertexInput conflictFillBinding(m_renderer.m_conflictPlaneFillBuffer.get(), 0);
        cb->setVertexInput(0, 1, &conflictFillBinding);
        cb->draw(m_renderer.m_conflictPlaneFillVertexCount);
      }
      if (m_renderer.m_conflictActive && m_renderer.m_conflictPlaneLineBuffer
          && m_renderer.m_conflictPlaneLineVertexCount > 0) {
        m_renderer.setPipeline(cb, m_renderer.m_translucentLinePipeline.get(), m_renderer.m_srb.get());
        const QRhiCommandBuffer::VertexInput conflictLineBinding(m_renderer.m_conflictPlaneLineBuffer.get(), 0);
        cb->setVertexInput(0, 1, &conflictLineBinding);
        cb->draw(m_renderer.m_conflictPlaneLineVertexCount);
      }

      m_renderer.m_previewLastFrameMs = m_renderer.m_previewFrameTimer.elapsed();
      if (drewInstances && !m_renderer.m_previewFirstFrameDone) {
        m_renderer.m_previewFirstFrameMs = m_renderer.m_previewLastFrameMs;
        m_renderer.m_previewFirstFrameDone = true;
        if (rhiPreviewPerfEnabled()) {
          const auto &activity = cache.activity();
          qInfo("[RHI-PERF] preview cache plate=%d result=%llu geometry=%llu scene=%lld "
                "hit=%d builds=%u uploads=%u uploadBytes=%llu residentBytes=%llu entries=%u "
                "evictions=%llu resets=%llu gpuBytes=%llu buildUs=%lld enqueueUs=%lld stagingUs=%lld directBytes=%llu",
                entry->plate, entry->result, m_renderer.m_previewSnapshot->geometryRevision,
                frame.sceneGeneration, int(activity.hit), activity.builds, activity.uploads,
                activity.uploadBytes, cache.residentBytes(), cache.entryCount(), cache.evictions(),
                cache.resets(), cache.gpuBytes(), activity.buildUs, activity.enqueueUs,
                activity.stagingUs, activity.directBytes);
        }
        if (rhiPreviewPerfEnabled() && m_renderer.m_viewportItem)
          QMetaObject::invokeMethod(m_renderer.m_viewportItem.data(), "previewToolpathFramePresented",
                                    Qt::QueuedConnection, Q_ARG(quint64, quint64(frame.sceneGeneration)),
                                    Q_ARG(int, entry->plate), Q_ARG(quint64, entry->result));
      }
      if (rhiPreviewPerfEnabled()) {
        qInfo("[RHI-PERF] preview instanced frame=%lldms first=%lldms instances=%u lines=%u",
              m_renderer.m_previewLastFrameMs, m_renderer.m_previewFirstFrameMs,
              entry->extrusions.count, entry->lines.count);
      }
      return;
    }

    bool drewSegments = false;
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
          drewSegments = true;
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

    if (m_renderer.m_showMarker && m_renderer.m_toolMarkerVertexCount > 0
        && m_renderer.ensureNozzlePipeline()) {
      // Batch 4A: non-instanced fallback path — same transform-only nozzle
      // draw as the instanced path above.
      m_renderer.setPipeline(cb, m_renderer.m_nozzlePipeline.get(),
                             m_renderer.m_nozzleSrb.get());
      const QRhiCommandBuffer::VertexInput nozzleBindings[2] = {
          QRhiCommandBuffer::VertexInput(m_renderer.m_toolMarkerBuffer.get(), 0),
          QRhiCommandBuffer::VertexInput(m_renderer.m_nozzleNormalBuffer.get(), 0),
      };
      cb->setVertexInput(0, 2, nozzleBindings);
      cb->draw(m_renderer.m_toolMarkerVertexCount);
    }

    if (m_renderer.m_conflictActive && m_renderer.m_conflictPlaneFillBuffer
        && m_renderer.m_conflictPlaneFillVertexCount > 0) {
      m_renderer.setPipeline(cb, m_renderer.m_translucentFillPipeline.get());
      const QRhiCommandBuffer::VertexInput conflictFillBinding(m_renderer.m_conflictPlaneFillBuffer.get(), 0);
      cb->setVertexInput(0, 1, &conflictFillBinding);
      cb->draw(m_renderer.m_conflictPlaneFillVertexCount);
    }
    if (m_renderer.m_conflictActive && m_renderer.m_conflictPlaneLineBuffer
        && m_renderer.m_conflictPlaneLineVertexCount > 0) {
      m_renderer.setPipeline(cb, m_renderer.m_translucentLinePipeline.get());
      const QRhiCommandBuffer::VertexInput conflictLineBinding(m_renderer.m_conflictPlaneLineBuffer.get(), 0);
      cb->setVertexInput(0, 1, &conflictLineBinding);
      cb->draw(m_renderer.m_conflictPlaneLineVertexCount);
    }

    m_renderer.m_previewLastFrameMs = m_renderer.m_previewFrameTimer.elapsed();
    if (drewSegments && !m_renderer.m_previewFirstFrameDone) {
      m_renderer.m_previewFirstFrameMs = m_renderer.m_previewLastFrameMs;
      m_renderer.m_previewFirstFrameDone = true;
      if (rhiPreviewPerfEnabled() && m_renderer.m_viewportItem) {
        const auto *package = m_renderer.m_previewSnapshot ? m_renderer.m_previewSnapshot->package.get() : nullptr;
        QMetaObject::invokeMethod(m_renderer.m_viewportItem.data(), "previewToolpathFramePresented",
                                  Qt::QueuedConnection, Q_ARG(quint64, quint64(frame.sceneGeneration)),
                                  Q_ARG(int, package ? package->plateResultKey : -1),
                                  Q_ARG(quint64, package ? package->resultId : 0));
      }
    }
    if (rhiPreviewPerfEnabled()) {
      qInfo("[RHI-PERF] preview frame=%lldms first=%lldms upload=%lldms segments=%u",
            m_renderer.m_previewLastFrameMs, m_renderer.m_previewFirstFrameMs,
            m_renderer.m_previewLastUploadMs, m_renderer.m_previewSegmentVertexCount / 2);
    }
  }

private:
  RhiViewportRenderer &m_renderer;
  int m_targetHeightPx = 0;
};

std::unique_ptr<IRenderPass> createGCodeToolpathPass(RhiViewportRenderer &renderer)
{
  return std::make_unique<GCodeToolpathPass>(renderer);
}

} // namespace OWzx
