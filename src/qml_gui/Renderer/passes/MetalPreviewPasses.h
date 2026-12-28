#pragma once

#include "PreviewGpuCache.h"
#include <algorithm>
#include <array>
#include <QDebug>

namespace OWzx {

// One instance is an indexed tube (96), a line (2), or a marker (36).
// Limit the *whole pass*, including fragmented layer ranges, to 500k tubes.
// An M6 ran out of parameter storage at 1.5M tubes in a memoryless pass.
// Keep ample margin for the bed, ghost shells, overlays and other devices.
class PreviewPassBudget final
{
public:
  // Small workloads stay on Quick's memoryless target. Once persistent
  // attachments are needed, 62,500 tubes per batch reduce tile pressure on M6.
  static constexpr quint32 singlePassLimit = 48'000'000;
  static constexpr quint32 limit = 6'000'000;
  static constexpr std::array<quint32, 3> cost{96, 2, 36};

  // Zero means the encoder must end before the next instance can be drawn.
  quint32 take(quint32 requested, quint32 weight)
  {
    const quint32 n = std::min(requested, available / weight);
    available -= n * weight;
    return n;
  }
  void restart() { available = limit; }

private:
  quint32 available = limit;
};

// QQuickRhiItem owns the final color/resolve texture. Keep one render-thread
// working set, never one per plate or layer. No native Metal API is required.
class MetalPreviewPasses final
{
  struct Target {
    std::unique_ptr<QRhiRenderPassDescriptor> descriptor;
    std::unique_ptr<QRhiTextureRenderTarget> target;

    bool create(QRhi *rhi, QRhiRenderPassDescriptor *base,
                QRhiColorAttachment color, QRhiTexture *depth, bool preserve)
    {
      QRhiTextureRenderTarget::Flags flags;
      if (preserve)
        flags = QRhiTextureRenderTarget::PreserveColorContents
              | QRhiTextureRenderTarget::PreserveDepthStencilContents;
      target.reset(rhi->newTextureRenderTarget({color, depth}, flags));
      if (!target) return false;
      descriptor.reset(target->newCompatibleRenderPassDescriptor());
      if (!descriptor || !descriptor->isCompatible(base)) return false;
      target->setRenderPassDescriptor(descriptor.get());
      return target->create();
    }
  };

  struct Surfaces {
    QRhi *device = nullptr;
    quint64 outputId = 0;
    QSize size;
    int samples = 0;
    QRhiTexture::Format format = QRhiTexture::UnknownFormat;
    QRhiTexture::Format depthFormat = QRhiTexture::UnknownFormat;
    std::unique_ptr<QRhiTexture> color, depth;
    Target clear, resume, resolve;

    bool matches(QRhi *rhi, QRhiRenderTarget *base, QRhiTexture *out,
                 QRhiTexture::Format wantedDepth) const
    {
      return device == rhi && outputId == out->globalResourceId()
          && size == out->pixelSize() && samples == base->sampleCount()
          && format == out->format() && depthFormat == wantedDepth
          && clear.descriptor->isCompatible(base->renderPassDescriptor());
    }

    bool create(QRhi *rhi, QRhiRenderTarget *base, QRhiTexture *out,
                QRhiTexture::Format wantedDepth)
    {
      device = rhi;
      outputId = out->globalResourceId();
      size = out->pixelSize();
      samples = base->sampleCount();
      format = out->format();
      depthFormat = wantedDepth;
      auto *rp = base->renderPassDescriptor();
      if (samples > 1) {
        color.reset(rhi->newTexture(format, size, samples, QRhiTexture::RenderTarget));
        if (!color || !color->create()) return false;
      }
      QRhiColorAttachment attachment(color ? color.get() : out);
      depth.reset(rhi->newTexture(depthFormat, size, samples, QRhiTexture::RenderTarget));
      if (!depth || !depth->create()) return false;
      // Intermediate passes must STORE the multisample color, never resolve
      // and discard it. Keep multisample depth for exact occlusion throughout.
      if (!clear.create(rhi, rp, attachment, depth.get(), false)
          || !resume.create(rhi, rp, attachment, depth.get(), true)) return false;
      if (!color) return true;
      attachment.setResolveTexture(out);
      return resolve.create(rhi, rp, attachment, depth.get(), true);
    }
  };

public:
  using Ranges = std::vector<PreviewInstanceDrawRange>;
  const Ranges &ranges(size_t index) const { return visible[index]; }
  bool split() const { return splitting; }

  void release()
  {
    surfaces.reset();
    splitting = false;
    cachedEntry = nullptr;
    cachedSource.reset();
    cachedLow = cachedHigh = 0;
    cachedWork = cachedTotal = 0;
    for (auto &ranges : visible) ranges.clear();
  }

  QRhiRenderTarget *prepare(QRhi *rhi, QRhiRenderTarget *base, QRhiTexture *out,
                            QRhiRenderBuffer *ds, const PreviewGpuCache::Entry *entry,
                            int low, int high, int moveEnd = std::numeric_limits<int>::max(),
                            const PreviewViewState *view = nullptr)
  {
    splitting = false;
    if (!entry) {
      release();
      return base;
    }
    const bool lines = !view || view->showTravelMoves || view->showWipeMoves;
    const bool markers = !view || view->showRetractMoves || view->showUnretractMoves
        || view->showSeamMarks || view->showToolChanges;
    if (entry != cachedEntry || cachedSource.lock() != entry->source.lock()
        || low != cachedLow || high != cachedHigh || moveEnd != cachedMoveEnd
        || lines != cachedLines || markers != cachedMarkers) {
      const PreviewGpuCache::Stream *streams[] = {&entry->extrusions, &entry->lines, &entry->markers};
      quint64 work = 0, total = 0;
      for (size_t i = 0; i < visible.size(); ++i) {
        if ((i == 1 && !lines) || (i == 2 && !markers))
          visible[i].clear();
        else
          visible[i] = queryPreviewInstanceDrawRanges(streams[i]->layers, low, high, moveEnd);
        total += quint64(streams[i]->count) * PreviewPassBudget::cost[i];
        for (const auto &r : visible[i])
          work += quint64(r.instanceCount) * PreviewPassBudget::cost[i];
      }
      cachedEntry = entry;
      cachedSource = entry->source;
      cachedMoveEnd = moveEnd;
      cachedLines = lines;
      cachedMarkers = markers;
      cachedLow = low;
      cachedHigh = high;
      cachedWork = work;
      cachedTotal = total;
    }
    const quint64 work = cachedWork;
    const quint64 total = cachedTotal;
    if (rhi->backend() != QRhi::Metal || total <= PreviewPassBudget::singlePassLimit) {
      surfaces.reset();
      return base;
    }
    if (!out || !ds || out->pixelSize() != base->pixelSize() || out->pixelSize().isEmpty()) {
      release();
      return nullptr;
    }
    auto fmt = ds->backingFormat();
    if (fmt == QRhiTexture::UnknownFormat) fmt = QRhiTexture::D32FS8;
    if (surfaces && !surfaces->matches(rhi, base, out, fmt)) surfaces.reset();
    // Keep the same per-pass budget as the visible range shrinks. Near the
    // rail's lower end, reverting to one memoryless pass can send up to
    // eight batches' worth of geometry through a single encoder.
    if (work <= PreviewPassBudget::limit) return base;
    if (!surfaces) {
      auto next = std::make_unique<Surfaces>();
      if (!next->create(rhi, base, out, fmt)) {
        qCritical() << "Cannot allocate compatible Metal preview attachments"
                    << base->pixelSize() << base->sampleCount() << fmt << out->format();
        return nullptr;
      }
      surfaces = std::move(next);
    }
    splitting = true;
    budget.restart();
    remaining = work;
    resolved = false;
    return surfaces->clear.target.get();
  }

  quint32 take(quint32 requested, quint32 weight)
  {
    if (!splitting) return requested;
    const auto n = budget.take(requested, weight);
    remaining -= quint64(n) * weight;
    return n;
  }

  QRhiRenderTarget *resume()
  {
    budget.restart();
    if (remaining <= PreviewPassBudget::limit && surfaces->color) {
      resolved = true;
      return surfaces->resolve.target.get();
    }
    return surfaces->resume.target.get();
  }

  // Pipeline initialization may have failed before reaching the last
  // batch. Resolve this frame's cleared target instead of exposing old data.
  void resolveIfNeeded(QRhiCommandBuffer *cb)
  {
    if (splitting && surfaces->color && !resolved) {
      cb->beginPass(surfaces->resolve.target.get(), Qt::transparent, {1.0f, 0});
      cb->endPass();
    }
  }

private:
  std::unique_ptr<Surfaces> surfaces;
  std::array<Ranges, 3> visible;
  const PreviewGpuCache::Entry *cachedEntry = nullptr;
  std::weak_ptr<const PreviewRenderPackage> cachedSource;
  int cachedLow = 0, cachedHigh = 0, cachedMoveEnd = 0;
  bool cachedLines = false, cachedMarkers = false;
  quint64 cachedWork = 0, cachedTotal = 0;
  PreviewPassBudget budget;
  quint64 remaining = 0;
  bool splitting = false, resolved = false;
};

} // namespace OWzx
