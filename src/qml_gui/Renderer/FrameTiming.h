#pragma once

#include <QDebug>
#include <QElapsedTimer>
#include <algorithm>
#include <numeric>
#include <optional>
#include <vector>

namespace OWzx {

// One producer per measurement. A window counts intervals between swaps.
// A viewport samples the CPU duration of its own completed render calls.
struct FrameTiming {
  bool modelSeen = false;

  struct Summary {
    int frames;
    double elapsedMs, p50, p95, maximum, sum;
  };

  std::optional<Summary> record(qint64 nowNs, std::optional<qint64> durationNs = std::nullopt)
  {
    if (!m_previous) {
      m_start = nowNs - durationNs.value_or(0);
      m_previous = m_start;
      if (!durationNs)
        return std::nullopt; // No interval until the second swap.
    }
    m_samples.push_back(durationNs.value_or(nowNs - *m_previous) / 1.e6);
    m_previous = nowNs;
    const auto elapsed = nowNs - m_start;
    if (elapsed < 1000000000)
      return std::nullopt;
    std::sort(m_samples.begin(), m_samples.end());
    const int n = int(m_samples.size());
    const Summary result{n, elapsed / 1.e6, m_samples[(n - 1) / 2],
                         m_samples[(95 * n - 1) / 100], m_samples.back(),
                         std::accumulate(m_samples.begin(), m_samples.end(), 0.)};
    m_samples.clear();
    m_start = nowNs;
    return result;
  }

  void swapped()
  {
    if (auto s = record(m_clock.nsecsElapsed()))
      qInfo() << "[SWAP-STATS] frames" << s->frames << "elapsed_ms" << s->elapsedMs
              << "p50_ms" << s->p50 << "p95_ms" << s->p95 << "max_ms" << s->maximum;
  }

  void beginRender() { m_begin = m_clock.nsecsElapsed(); }
  void endRender()
  {
    const auto now = m_clock.nsecsElapsed();
    if (auto s = record(now, now - m_begin))
      qInfo() << "[FRAME-STATS] frames" << s->frames << "p50_ms" << s->p50
              << "p95_ms" << s->p95 << "max_ms" << s->maximum
              << "render_ms_sum" << s->sum << "elapsed_ms" << s->elapsedMs;
  }

  FrameTiming() { m_clock.start(); }

private:
  QElapsedTimer m_clock;
  std::optional<qint64> m_previous;
  qint64 m_start = 0, m_begin = 0;
  std::vector<double> m_samples;
};

} // namespace OWzx
