#include "RhiBackendSelector.h"

#include <QByteArray>
#include <QLoggingCategory>

#include <memory>

#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>

namespace {

struct RhiBackendCandidate
{
  QString name;
  QSGRendererInterface::GraphicsApi graphicsApi = QSGRendererInterface::Unknown;
  QRhi::Implementation implementation = QRhi::Null;
};

// The D3D probe owner only compiles where the D3D RHI backends exist; other
// platforms need no init params for OpenGL/Vulkan/Metal probing
// (QRhiInitParams defaults suffice for those backends' create() overloads).
#ifdef Q_OS_WIN
struct RhiProbeOwner
{
  std::unique_ptr<QRhi> rhi;
  QRhiD3D12InitParams d3d12Params;
  QRhiD3D11InitParams d3d11Params;
};
#else
struct RhiProbeOwner
{
  std::unique_ptr<QRhi> rhi;
  QRhiGles2InitParams gles2Params;
};
#endif

QString normalizeRequestedBackend(const QByteArray &value)
{
  const QString requested = QString::fromLocal8Bit(value).trimmed().toLower();
  if (requested == QLatin1String("1")
      || requested == QLatin1String("true")
      || requested == QLatin1String("on")
      || requested == QLatin1String("yes"))
    return QStringLiteral("auto");
  return requested;
}

// Phase 105 (D3D12-01): read the OWZX_D3D12_DEBUG env flag and return true for
// the same truthy values normalizeRequestedBackend accepts ("1"/"true"/"on"/"yes").
// This gates the D3D12 debug layer so Phase 106 can triage the startup
// 0xc0000005 access violation with GPU validation output. The gate is FULLY
// conditional on the env flag (DL-04 / Pitfall 5): when OWZX_D3D12_DEBUG is
// unset, the default OWzxSlicer.exe build behaves identically to pre-Phase-105
// (enableDebugLayer stays false, no perf hit, no release-build leak).
#ifdef Q_OS_WIN
bool d3d12DebugLayerRequested()
{
  if (!qEnvironmentVariableIsSet("OWZX_D3D12_DEBUG"))
    return false;
  const QString value = QString::fromLocal8Bit(qgetenv("OWZX_D3D12_DEBUG")).trimmed().toLower();
  return value == QLatin1String("1")
      || value == QLatin1String("true")
      || value == QLatin1String("on")
      || value == QLatin1String("yes");
}
#endif // Q_OS_WIN

#ifdef Q_OS_WIN
QVector<RhiBackendCandidate> defaultWindowsCandidates()
{
  // D3D11-first: D3D12 crashes at QQuickWindow swapchain init on AMD Radeon
  // hardware — originally confirmed on an integrated APU (AMD Radeon
  // Graphics, driver 32.0.12033.1030, real display, no virtual-display
  // software running) in v5.7 Phase 211, and RE-CONFIRMED under the Qt
  // 6.12.0 switch (M2.5/G3 retest, 2026-10-13) on a DISCRETE AMD Radeon RX
  // 7800 XT (driver 32.0.31036.15, Win11 build 26200): the D3D12 probe
  // (QRhi::create) succeeds and the scene starts rendering, but the
  // QQuickWindow swapchain path dies with 0xC0000005 in Qt6Gui's D3D12
  // backend right after app.exec() (crash handler stack: render thread in
  // Qt6Quick -> Qt6Gui; minidump in build/crash_dumps/). D3D11 is the only
  // safe default; D3D12 remains available via explicit
  // OWZX_RHI_RENDERER=d3d12 as a TRIAGE opt-in (it is NOT verified for
  // production use on any host class at this time). The Phase 208/209/210
  // seam mitigations are retained (correct QRhi-usage improvements) even
  // though the crash is in the swapchain path, not render().
  // Re-verify D3D12 on every 6.12 point release before revisiting.
  return {
      {QStringLiteral("d3d11"), QSGRendererInterface::Direct3D11, QRhi::D3D11},
      {QStringLiteral("d3d12"), QSGRendererInterface::Direct3D12, QRhi::D3D12},
  };
}
#endif // Q_OS_WIN

// Non-Windows candidates: OpenGL first (desktop GL 4.6 on Linux/macOS covers
// what the pipeline needs; the RHI renderer is backend-agnostic shader-wise).
QVector<RhiBackendCandidate> defaultUnixCandidates()
{
  return {
      {QStringLiteral("opengl"), QSGRendererInterface::OpenGLRhi, QRhi::OpenGLES2},
  };
}

QVector<RhiBackendCandidate> candidatesForRequest(const QString &requested, QStringList *failures)
{
#ifdef Q_OS_WIN
  const QVector<RhiBackendCandidate> candidates = defaultWindowsCandidates();
#else
  const QVector<RhiBackendCandidate> candidates = defaultUnixCandidates();
#endif
  if (requested == QLatin1String("auto"))
    return candidates;

  for (const RhiBackendCandidate &candidate : candidates) {
    if (candidate.name == requested)
      return {candidate};
  }

  failures->append(QStringLiteral("unsupported OWZX_RHI_RENDERER value '%1'").arg(requested));
  return {};
}

bool probeBackend(const RhiBackendCandidate &candidate, QString *failure)
{
  RhiProbeOwner owner;
  QRhiInitParams *params = nullptr;

  switch (candidate.implementation) {
#ifdef Q_OS_WIN
    case QRhi::D3D12:
      params = &owner.d3d12Params;
      // Phase 105 (D3D12-01): enable the D3D12 debug layer for the probe path
      // when OWZX_D3D12_DEBUG is set, BEFORE QRhi::create (DL-02). This path
      // only calls QRhi::create (it does not render), so the debug layer here
      // surfaces device/adapter creation validation. The live render-path
      // crash (RhiViewportRenderer.cpp:282-298 beginPass-after-resourceUpdate)
      // is covered by QSG_RHI_DEBUG set in main_qml.cpp before QGuiApplication
      // (DL-03). Fully env-gated (DL-04 / Pitfall 5): default build unchanged.
      if (d3d12DebugLayerRequested()) {
        owner.d3d12Params.enableDebugLayer = true;
        qInfo("D3D12-01: OWZX_D3D12_DEBUG set; enabling D3D12 debug layer on probe path");
      }
      break;
    case QRhi::D3D11:
      params = &owner.d3d11Params;
      break;
#endif
#ifndef Q_OS_WIN
    case QRhi::OpenGLES2:
      params = &owner.gles2Params;
      break;
#endif
    default:
      *failure = QStringLiteral("unsupported QRhi implementation");
      return false;
  }

  owner.rhi.reset(QRhi::create(candidate.implementation, params));
  if (!owner.rhi) {
    *failure = QStringLiteral("QRhi::create failed");
    return false;
  }

  return true;
}

} // namespace

QString RhiBackendSelection::diagnostics() const
{
  QStringList parts;
  parts.append(QStringLiteral("enabled=%1").arg(enabled ? QStringLiteral("true") : QStringLiteral("false")));
  parts.append(QStringLiteral("requested=%1").arg(requested.isEmpty() ? QStringLiteral("<unset>") : requested));
  parts.append(QStringLiteral("selected=%1").arg(selectedBackend.isEmpty() ? QStringLiteral("<none>") : selectedBackend));
  if (useSoftwareWarp)
    parts.append(QStringLiteral("warp=true"));

  QStringList attemptParts;
  for (const RhiBackendAttempt &attempt : attempts) {
    if (attempt.success)
      attemptParts.append(QStringLiteral("%1:ok").arg(attempt.name));
    else
      attemptParts.append(QStringLiteral("%1:failed(%2)").arg(attempt.name, attempt.failureReason));
  }
  if (!attemptParts.isEmpty())
    parts.append(QStringLiteral("attempts=[%1]").arg(attemptParts.join(QStringLiteral(", "))));

  if (!failureReasons.isEmpty())
    parts.append(QStringLiteral("failures=[%1]").arg(failureReasons.join(QStringLiteral("; "))));

  return parts.join(QStringLiteral(" "));
}

RhiBackendSelection selectRhiBackendFromEnvironment()
{
  RhiBackendSelection selection;
  if (!qEnvironmentVariableIsSet("OWZX_RHI_RENDERER"))
    return selection;

  const QByteArray value = qgetenv("OWZX_RHI_RENDERER");
  selection.enabled = true;
  selection.requested = normalizeRequestedBackend(value);
  if (selection.requested.isEmpty()) {
    selection.failureReasons.append(QStringLiteral("OWZX_RHI_RENDERER is set but empty"));
    return selection;
  }

#ifdef Q_OS_MACOS
  // Native Apple Metal on macOS (supports MSL 12 / bed_texture.frag.qsb / 4x MSAA / full QRhi).
  // Allow explicit OWZX_RHI_RENDERER=opengl for diagnostics.
  if (selection.requested == QLatin1String("opengl")
      || selection.requested == QLatin1String("gl")) {
    selection.selectedBackend = QStringLiteral("opengl");
    selection.selectedGraphicsApi = QSGRendererInterface::OpenGLRhi;
  } else {
    selection.selectedBackend = QStringLiteral("metal(auto)");
    selection.selectedGraphicsApi = QSGRendererInterface::MetalRhi;
  }
  selection.canUseRhi = true;
  return selection;
#elif !defined(Q_OS_WIN)
  // OpenGL/Metal QRhi probing requires a live QGuiApplication + platform
  // context; hand selection to QQuickWindow on Unix/Linux.
  selection.selectedBackend = QStringLiteral("opengl(auto)");
  selection.selectedGraphicsApi = QSGRendererInterface::OpenGLRhi;
  selection.canUseRhi = true;
  return selection;
#else
  // Explicit software/WARP request selects D3D11 + WARP via QSG_RHI_PREFER_SOFTWARE_RENDERER=1.
  if (selection.requested == QLatin1String("warp")
      || selection.requested == QLatin1String("software")) {
    selection.selectedBackend = QStringLiteral("d3d11-warp");
    selection.selectedGraphicsApi = QSGRendererInterface::Direct3D11;
    selection.canUseRhi = true;
    selection.useSoftwareWarp = true;
    return selection;
  }

  // Probe hardware D3D backends first; fall back to D3D11 WARP if hardware probes fail.
  const QVector<RhiBackendCandidate> candidates = candidatesForRequest(selection.requested, &selection.failureReasons);
  for (const RhiBackendCandidate &candidate : candidates) {
    RhiBackendAttempt attempt;
    attempt.name = candidate.name;
    attempt.graphicsApi = candidate.graphicsApi;

    QString failure;
    attempt.success = probeBackend(candidate, &failure);
    attempt.failureReason = failure;
    selection.attempts.append(attempt);

    if (attempt.success) {
      selection.selectedBackend = candidate.name;
      selection.selectedGraphicsApi = candidate.graphicsApi;
      selection.canUseRhi = true;
      return selection;
    }

    selection.failureReasons.append(QStringLiteral("%1: %2").arg(candidate.name, failure));
  }

  // Hardware probe failed: fall back to D3D11 WARP software adapter so RhiViewport
  // remains the sole viewport implementation without a legacy QPainter fallback.
  selection.selectedBackend = QStringLiteral("d3d11-warp");
  selection.selectedGraphicsApi = QSGRendererInterface::Direct3D11;
  selection.canUseRhi = true;
  selection.useSoftwareWarp = true;
  return selection;
#endif // Q_OS_WIN
}
