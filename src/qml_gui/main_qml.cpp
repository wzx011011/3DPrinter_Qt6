#include "core/util/UiSettings.h"
#include <QtGui/qevent.h>
#include <QGuiApplication>
#include <QQmlApplicationEngine>
#include <QQmlAbstractUrlInterceptor>
#include <QQmlContext>
#include <QCommandLineOption>
#include <QCommandLineParser>
#include <QLibrary>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QSettings>
#include <QTextStream>
#include <QDateTime>
#include "core/util/DiagnosticPaths.h"
#include <QDir>
#include <QStringList>
#include <QVector>
#include <QtQml/qqml.h>
#ifdef QT_QML_DEBUG
// QML hot reload (qmlpreview): arms the QML debug service before the engine
// is created. No Qt header includes qqmldebug.h transitively.
#include <QtQml/qqmldebug.h>
#endif
#include <functional>
#include <memory>
#include "qml_gui/Renderer/RhiBackendSelector.h"
#include "qml_gui/Renderer/RhiViewport.h"
#include "core/model/ConfigOptionFilterProxy.h"
#include "core/debug/CrashHandlerWin.h"
#include "core/debug/CrashHandlerMac.h"
#include "core/util/SingleInstanceGuard.h"

#ifdef Q_OS_WIN
#include <windows.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

enum DwmWindowCornerPreference
{
  DwmwcpDefault = 0,
  DwmwcpDoNotRound = 1,
  DwmwcpRound = 2,
  DwmwcpRoundSmall = 3
};

static void enableWindowShadowAndRoundedCorner(QWindow *window)
{
  if (window == nullptr)
  {
    return;
  }

  const HWND hwnd = reinterpret_cast<HWND>(window->winId());
  if (hwnd == nullptr)
  {
    return;
  }

  BOOL compositionEnabled = FALSE;
  if (SUCCEEDED(DwmIsCompositionEnabled(&compositionEnabled)) && compositionEnabled)
  {
    // Use margins {0,0,0,0} to avoid DWM glass effect making the window transparent.
    // Rounded corners are provided by DWMWA_WINDOW_CORNER_PREFERENCE below.
    const MARGINS margins = {0, 0, 0, 0};
    DwmExtendFrameIntoClientArea(hwnd, &margins);

    const DwmWindowCornerPreference pref = DwmwcpRound;
    DwmSetWindowAttribute(hwnd,
                          DWMWA_WINDOW_CORNER_PREFERENCE,
                          &pref,
                          sizeof(pref));
  }
}
#endif

#include "BackendContext.h"
#include "qml_gui/CameraImageProvider.h"
#include "core/viewmodels/EditorViewModel.h" // B5-B thumbnail provider typing
#include "qml_gui/TextureThumbnailProvider.h" // B5-B texture layer thumbnails

static void appendStartupLog(const QString &line)
{
  static const QString path = [] {
    const QString dir = OWzx::diagnosticDirectory();
    QDir().mkpath(dir);
    return QDir(dir).filePath(QStringLiteral("startup_diagnostics.log"));
  }();
  QFile file(path);
  if (!file.open(QIODevice::Append | QIODevice::Text))
  {
    return;
  }
  QTextStream out(&file);
  out << QDateTime::currentDateTime().toString(Qt::ISODateWithMs)
      << " " << line << "\n";
}

namespace
{
// Incoming file paths — from QFileOpenEvent (macOS Finder/Dock) and from a
// secondary single-instance launch — funnel through handleIncomingPaths().
// Paths that arrive before the BackendContext exists are queued here and
// drained once it does; paths arriving while the app is running open
// directly and raise the main window.
QStringList g_fileOpenPendingPaths;
BackendContext *g_fileOpenBackend = nullptr;
QQuickWindow *g_rootWindow = nullptr;

void openPathsOnBackend(BackendContext *backend, const QStringList &paths)
{
  for (const QString &path : paths)
  {
    if (path.endsWith(QStringLiteral(".gcode"), Qt::CaseInsensitive))
      backend->openExternalGcode(path);
    else
      backend->topbarImportModel(path);
  }
}

void raiseMainWindow()
{
  if (!g_rootWindow)
    return;
  g_rootWindow->raise();
  g_rootWindow->requestActivate();
}

void handleIncomingPaths(const QStringList &paths)
{
  if (paths.isEmpty())
    return;
  if (g_fileOpenBackend)
  {
    openPathsOnBackend(g_fileOpenBackend, paths);
    raiseMainWindow();
    return;
  }
  g_fileOpenPendingPaths.append(paths);
}
} // namespace

// Single-instance guard + macOS QFileOpenEvent forwarding: subclass
// QGuiApplication to intercept QFileOpenEvent before the QML engine loads.
class OwzxGuiApplication : public QGuiApplication
{
public:
  using QGuiApplication::QGuiApplication;
  bool event(QEvent *e) override
  {
    if (e && e->type() == QEvent::FileOpen)
    {
      const QFileOpenEvent *openEvent = static_cast<const QFileOpenEvent *>(e);
      QString path = openEvent->file();
      if (path.isEmpty() && openEvent->url().isLocalFile())
        path = openEvent->url().toLocalFile();
      else if (path.isEmpty())
        path = openEvent->url().path();
      if (!path.isEmpty())
        handleIncomingPaths(QStringList{path});
      return true;
    }
    return QGuiApplication::event(e);
  }
};

struct StartupOpenRequest
{
  QString page;
  QStringList dialogs;
  QStringList modelPaths;
  // U5: bare (flagless) argv entries = document paths. This is the
  // upstream-aligned, user-facing file-open surface: Windows "Open With" /
  // double-click launches `OWzxSlicer.exe <file>`. Upstream collects the same
  // positional list into m_input_files (OrcaSlicer.cpp:7446 read_cli) and
  // hands it to the GUI as GUI_InitParams::input_files
  // (OrcaSlicer.cpp:1409-1425). Kept separate from the FIXTURE-04 test flags
  // below -- never fused with them.
  QStringList positionalPaths;
  bool skipFirstRun = false;
  // --qml-dev: load the QML tree from the source checkout instead of the
  // compiled-in resources. UI iterations then need no rcc/TU/link pass --
  // edit a .qml, relaunch. Falls back to qrc when the source layout is not
  // next to the exe (installed / CI builds).
  bool qmlDev = false;
};

struct StartupPageRoute
{
  QStringList aliases;
  int page = 0;
};

struct StartupDialogRoute
{
  QStringList aliases;
  std::function<void(BackendContext &)> open;
};

static QString normalizeStartupToken(QString token)
{
  token = token.trimmed().toLower();
  token.replace(QLatin1Char('_'), QLatin1Char('-'));
  return token;
}

static bool routeMatches(const QStringList &aliases, const QString &value)
{
  const QString normalized = normalizeStartupToken(value);
  for (const QString &alias : aliases)
  {
    if (normalizeStartupToken(alias) == normalized)
      return true;
  }
  return false;
}

static QVector<StartupPageRoute> startupPageRoutes()
{
  using Tab = BackendContext::TabPosition;
  return {
      {{QStringLiteral("home")}, static_cast<int>(Tab::tpHome)},
      {{QStringLiteral("prepare"), QStringLiteral("3d"), QStringLiteral("editor"), QStringLiteral("plater")},
       static_cast<int>(Tab::tp3DEditor)},
      {{QStringLiteral("preview")}, static_cast<int>(Tab::tpPreview)},
      {{QStringLiteral("device"), QStringLiteral("monitor")}, static_cast<int>(Tab::tpDevice)},
      {{QStringLiteral("multi-device"), QStringLiteral("multi")}, static_cast<int>(Tab::tpMultiDevice)},
      {{QStringLiteral("project")}, static_cast<int>(Tab::tpProject)},
      {{QStringLiteral("calibration"), QStringLiteral("calibrate")}, static_cast<int>(Tab::tpCalibration)},
  };
}

static QVector<StartupDialogRoute> startupDialogRoutes()
{
  return {
      {{QStringLiteral("settings:printer"), QStringLiteral("printer-settings")},
       [](BackendContext &backend) { backend.forwardSettingsRequest(QStringLiteral("printer")); }},
      {{QStringLiteral("settings:filament"), QStringLiteral("settings:material"),
        QStringLiteral("filament-settings"), QStringLiteral("material-settings")},
       [](BackendContext &backend) { backend.forwardSettingsRequest(QStringLiteral("filament")); }},
      {{QStringLiteral("settings:process"), QStringLiteral("settings:print"),
        QStringLiteral("process-settings"), QStringLiteral("print-settings")},
       [](BackendContext &backend) { backend.forwardSettingsRequest(QStringLiteral("process")); }},
      {{QStringLiteral("config-wizard"), QStringLiteral("wizard")},
       [](BackendContext &backend) { backend.showConfigWizard(); }},
      {{QStringLiteral("preferences"), QStringLiteral("settings"), QStringLiteral("prefs")},
       [](BackendContext &backend) { backend.showPreferencesDialog(); }},
      {{QStringLiteral("bed-shape"), QStringLiteral("bed")},
       [](BackendContext &backend) { backend.showBedShapeDialog(); }},
      {{QStringLiteral("ams-settings"), QStringLiteral("ams")},
       [](BackendContext &backend) { backend.showAMSSettingsDialog(); }},
      {{QStringLiteral("firmware")},
       [](BackendContext &backend) { backend.showFirmwareDialog(); }},
      {{QStringLiteral("wipe-tower")},
       [](BackendContext &backend) { backend.showWipeTowerDialog(); }},
      {{QStringLiteral("print-host")},
       [](BackendContext &backend) { backend.showPrintHostDialog(); }},
      {{QStringLiteral("plugin-manager"), QStringLiteral("plugins")},
       [](BackendContext &backend) { backend.showPluginManagerDialog(); }},
      {{QStringLiteral("lite-mode"), QStringLiteral("enable-lite-mode")},
       [](BackendContext &backend) { backend.showEnableLiteModeDialog(); }},
  };
}

// FIXTURE-04 (anti-feature): the 4 QCommandLineOption flags parsed below
// (--open-page, --open-dialog, --load-model, --skip-first-run) are OWzx-only
// test-evidence plumbing. Upstream OrcaSlicer has NO equivalent argv surface;
// upstream argv is CLI-only (--load / --slice / positional at OrcaSlicer.cpp:7183).
// U5 carve-out: the POSITIONAL (flagless) entries are the one upstream-aligned,
// user-facing surface -- Windows file association / double-click passes the
// document path as a bare argument. They are parsed alongside (never fused
// with) the test flags and share the FIXTURE-02 readiness gate.
// These flags exist so external screenshot capture can reach a target GUI state
// without simulated clicks, and they are gated on objectCreated +
// QQuickWindow::frameSwapped (FIXTURE-02) so screenshots are deterministic.
// They MUST NOT be promoted to a user-facing deep-link product feature. See
// tests/data/fixture_recipes.md for the canonical argv combos and
// REQUIREMENTS.md (WS3 Out of Scope) for the anti-feature contract.
static StartupOpenRequest parseStartupOpenRequest(QCoreApplication &app)
{
  QCommandLineParser parser;
  parser.setApplicationDescription(QStringLiteral("OWzx Slicer GUI"));
  parser.addHelpOption();
  parser.addVersionOption();

  QCommandLineOption openPageOption(
      QStringLiteral("open-page"),
      QStringLiteral("Open a top-level page after QML startup."),
      QStringLiteral("page"));
  QCommandLineOption openDialogOption(
      QStringLiteral("open-dialog"),
      QStringLiteral("Open a dialog after QML startup. Can be specified multiple times."),
      QStringLiteral("dialog"));
  QCommandLineOption loadModelOption(
      QStringLiteral("load-model"),
      QStringLiteral("Load a model file after QML startup. Can be specified multiple times."),
      QStringLiteral("path"));
  QCommandLineOption skipFirstRunOption(
      QStringLiteral("skip-first-run"),
      QStringLiteral("Mark the first-run config wizard complete for this startup."));
  QCommandLineOption qmlDevOption(
      QStringLiteral("qml-dev"),
      QStringLiteral("Load QML from the source tree instead of embedded resources "
                     "(UI iteration without rebuild; falls back to qrc when the "
                     "source layout is unavailable)."));
  QCommandLineOption allowMultipleInstancesOption(
      QStringLiteral("allow-multiple-instances"),
      QStringLiteral("Allow multiple instances (disables the single-instance guard)."));

  parser.addOption(openPageOption);
  parser.addOption(openDialogOption);
  parser.addOption(loadModelOption);
  parser.addOption(skipFirstRunOption);
  parser.addOption(qmlDevOption);
  parser.addOption(allowMultipleInstancesOption);
  parser.process(app);

  StartupOpenRequest request;
  request.page = parser.value(openPageOption);
  request.dialogs = parser.values(openDialogOption);
  request.modelPaths = parser.values(loadModelOption);
  // U5: QCommandLineParser leaves non-option argv in positionalArguments(),
  // so document paths coexist with every test flag above (e.g.
  // `--open-page prepare C:\model.3mf` keeps both semantics intact).
  request.positionalPaths = parser.positionalArguments();
  request.skipFirstRun = parser.isSet(skipFirstRunOption);
  request.qmlDev = parser.isSet(qmlDevOption);
  return request;
}

// FIXTURE-02: applies the parsed startup open-page / load-model / open-dialog
// requests directly against the backend. The readiness gate (rootObjects check
// + QQuickWindow::frameSwapped one-shot) lives at the call site in main(),
// where the QQmlApplicationEngine is in scope. This function only runs after
// the gate has fired, so the QML scene graph has rendered at least one frame
// and screenshots are deterministic. The previous zero-delay timer trick fired
// on the next event-loop iteration, before the first frame was guaranteed.
static void applyStartupOpenRequests(const StartupOpenRequest &request,
                                     BackendContext &backend)
{
  if (!request.page.isEmpty())
  {
    bool handled = false;
    for (const StartupPageRoute &route : startupPageRoutes())
    {
      if (routeMatches(route.aliases, request.page))
      {
        backend.requestSelectTab(route.page);
        appendStartupLog(QStringLiteral("Startup open-page handled: %1").arg(request.page));
        handled = true;
        break;
      }
    }
    if (!handled)
      appendStartupLog(QStringLiteral("Startup open-page ignored: %1").arg(request.page));
  }

  for (const QString &modelPath : request.modelPaths)
  {
    const bool loaded = backend.topbarImportModel(modelPath);
    appendStartupLog(QStringLiteral("Startup load-model %1: %2")
                         .arg(loaded ? QStringLiteral("handled") : QStringLiteral("failed"),
                              modelPath));
  }

  // U5: positional document paths. Dispatch mirrors the open-model dialog
  // (main.qml onAccepted) and upstream: .gcode opens as a preview-only
  // project (is_gcode_file = ".gcode" suffix, utils.cpp:1080; the
  // Plater::load_gcode behavior via openExternalGcode, GAP-6), everything
  // else imports as a model file through the same topbarImportModel path as
  // --load-model (.3mf/.stl/...). Unrecognized paths fail gracefully and land
  // in the startup log -- they can never abort startup.
  for (const QString &modelPath : request.positionalPaths)
  {
    const bool loaded =
        modelPath.endsWith(QStringLiteral(".gcode"), Qt::CaseInsensitive)
            ? backend.openExternalGcode(modelPath)
            : backend.topbarImportModel(modelPath);
    appendStartupLog(QStringLiteral("Startup positional file %1: %2")
                         .arg(loaded ? QStringLiteral("handled") : QStringLiteral("failed"),
                              modelPath));
  }

  for (const QString &dialog : request.dialogs)
  {
    bool handled = false;
    for (const StartupDialogRoute &route : startupDialogRoutes())
    {
      if (routeMatches(route.aliases, dialog))
      {
        route.open(backend);
        appendStartupLog(QStringLiteral("Startup open-dialog handled: %1").arg(dialog));
        handled = true;
        break;
      }
    }
    if (!handled)
      appendStartupLog(QStringLiteral("Startup open-dialog ignored: %1").arg(dialog));
  }
}

// Phase 171/173 (P1/P3) + S8: the thin QSettings facade lives in
// UiSettingsStore.h now — it is the OWzx module's `appSettings` QML_SINGLETON
// (engine-created; main() never touches it pre-load, so no include here).

int main(int argc, char *argv[])
{
#ifdef Q_OS_MACOS
  // An installed-bundle acceptance run must never fall back to the user's
  // CFPreferences domain, even when HOME alone is ignored by macOS.
  const bool isolated = qEnvironmentVariableIsSet("OWZX_ISOLATED_HOME");
  const QString profile = qEnvironmentVariable("OWZX_ISOLATED_HOME");
  if (isolated) {
    if (!QDir::isAbsolutePath(profile) || !QFileInfo(profile).isDir()
        || profile != QFileInfo(profile).canonicalFilePath()
        || profile != QDir::homePath() || profile != qEnvironmentVariable("HOME")
        || profile != qEnvironmentVariable("CFFIXED_USER_HOME")) {
      qCritical("Invalid isolated home");
      return 2;
    }
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, profile + "/config");
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, profile + "/system");
    QStandardPaths::setTestModeEnabled(true);
    qputenv("OWZX_ALLOW_MULTIPLE_INSTANCES", "1");
  }
#endif
#if defined(OWZX_WEBENGINE_ENABLED) && OWZX_WEBENGINE_ENABLED
  // WebEngine quick module init MUST run before QGuiApplication (it sets
  // Qt::AA_ShareOpenGLContexts so Chromium's GPU context can share with the
  // scene graph). Resolved dynamically for optional Creality Cloud panels;
  // AI chat is pure native QtQuick and does not depend on WebEngine.
  if (!qEnvironmentVariableIsSet("OWZX_DISABLE_WEBENGINE")) {
    QLibrary webEngineQuick(QStringLiteral("Qt6WebEngineQuick"));
#ifdef Q_OS_MACOS
    // Use dyld's executable-relative framework path before QGuiApplication
    // exists. A bare library name cannot resolve an installed .framework.
    webEngineQuick.setFileName(QStringLiteral(
        "@executable_path/../Frameworks/QtWebEngineQuick.framework/Versions/A/QtWebEngineQuick"));
    if (!webEngineQuick.load())
      webEngineQuick.setFileName(QStringLiteral("QtWebEngineQuick"));
#endif
    if (webEngineQuick.load()) {
      using WebEngineInit = void (*)();
#if defined(Q_OS_WIN)
      const QString kInitMangled =
          QStringLiteral("?initialize@QtWebEngineQuick@@YAXXZ");
#else
      const QString kInitMangled =
          QStringLiteral("_ZN16QtWebEngineQuick10initializeEv");
#endif
      if (auto *init = reinterpret_cast<WebEngineInit>(
              webEngineQuick.resolve(kInitMangled.toUtf8().constData())))
        init();
      else
        qWarning("Qt6WebEngineQuick loaded but initialize() export '%s' not "
                 "resolved -- WebEngine init skipped; check the mangled name "
                 "against this Qt version",
                 kInitMangled.toUtf8().constData());
    }
  }
#endif

  if (!qEnvironmentVariableIsSet("OWZX_RHI_RENDERER"))
    qputenv("OWZX_RHI_RENDERER", "auto");

  // Qt 6.10 routed window update requests through QDxgiVSyncService: when a
  // window maps to a DXGI output, QWindowsWindow::requestUpdate() registers a
  // vsync callback and stops the platform timer fallback, so update requests
  // are ONLY delivered from QDxgiVSyncThread (which loops on
  // IDXGIOutput::WaitForVBlank and fires the callback on success). On the
  // 2026-09-12 stack (AMD amdxx64, driver 32.0.12033.1030, Win11 build 26200)
  // WaitForVBlank returned in <=1 ms or failed, and that thread then just
  // msleeped -- the callback never fired. Result: the Quick render thread
  // blocked forever in QWaitCondition::wait and nothing was presented after
  // the first frames (input kept being processed invisibly; only
  // resize/expose forced a frame). Reproduced 100% at launch back then and
  // verified via cdb render-thread stacks.
  // M2.5/G3 RETIREMENT (2026-10-13, Qt 6.12.0): the pinned
  // QT_D3D_NO_VBLANK_THREAD=1 (Qt's own escape hatch, read once when the
  // service is constructed) is REMOVED after a verified retirement trial.
  // Upstream did NOT change the mechanism: qtbase qdxgivsyncservice.cpp's
  // run() loop is byte-identical across v6.10.0/v6.11.0/v6.12.0 (the
  // "<=1 ms or FAILED(hr) -> msleep, no callback" branch still stands); only
  // registration-side hardening landed (swapInterval-0 skip, destroyed-prune).
  // On the current stack (driver 32.0.31036.15) WaitForVBlank genuinely
  // blocks until vblank again, so the callback path delivers updates:
  // trial ran 3+ launches with no env var set -- --open-page
  // prepare/--load-model/preview all presented continuously (screenshots
  // differ over time after the frameSwapped-gated deep link), and cdb showed
  // the QDxgiVSyncThread parked in dxgi!CDXGIOutput::WaitForVBlank with the
  // render thread healthy (no dead QWaitCondition::wait). ROLLBACK PLAN: if
  // the stall reappears (driver update, new machine, or a Qt point release),
  // restore the pin:
  //   if (!qEnvironmentVariableIsSet("QT_D3D_NO_VBLANK_THREAD"))
  //     qputenv("QT_D3D_NO_VBLANK_THREAD", "1");
  // (must run before QGuiApplication; a user-set value is respected). The
  // env var itself is still honored by Qt 6.12, so
  // QT_D3D_NO_VBLANK_THREAD=1 OWzxSlicer.exe remains a user-side escape
  // hatch without a rebuild. Re-verify on every 6.12 point release.

  // Phase 105 (D3D12-01): forward OWZX_D3D12_DEBUG to Qt's QSG RHI debug
  // mechanism so the LIVE QQuickRhiItem render path emits GPU validation
  // output for Phase 106 triage. This MUST run BEFORE QGuiApplication
  // construction because Qt Quick reads QSG_RHI_DEBUG during QGuiApplication
  // startup (it configures the scene-graph RHI backend init). The crash
  // (0xc0000005) fires in RhiViewportRenderer.cpp:282-298 (beginPass-after-
  // resourceUpdate on the live D3D12 render path), NOT at the probe
  // QRhi::create, so the probe-path enableDebugLayer alone is insufficient.
  // QSG_RHI_DEBUG covers the live render path (DL-03 option a). Fully env-
  // gated (DL-04 / Pitfall 5): when OWZX_D3D12_DEBUG is unset, no QSG_RHI_DEBUG
  // leak into the default OWzxSlicer.exe build.
  if (qEnvironmentVariableIsSet("OWZX_D3D12_DEBUG"))
    qputenv("QSG_RHI_DEBUG", "1");

  // OWZX-PERF (2026-11-09): Qt picks the gui-thread ("basic") scene-graph
  // render loop on this macOS setup, serializing QML bindings, input delivery
  // and viewport rendering on one thread — measurable frame pacing loss
  // against OrcaSlicer's dedicated paint loop at multi-million-vertex scenes.
  // OWZX_THREADED_LOOP=1 opts into the threaded scene graph loop (QQuickRhiItem
  // renders on the render thread there); opt-in so Windows behavior and the
  // canonical gate stay untouched until the ablation numbers are in.
  if (qEnvironmentVariable("OWZX_THREADED_LOOP") == "1")
    qputenv("QSG_RENDER_LOOP", "threaded");

  // RhiBackendSelector owns D3D11-first / D3D12 explicit opt-in policy.
  // D3D12 is NOT the default because it crashes at QQuickWindow swapchain
  // init on AMD hardware (v5.7 Phase 211 finding on an APU; re-confirmed on
  // a discrete RX 7800 XT under Qt 6.12.0 — M2.5/G3 retest, 2026-10-13).
  // OWZX_RHI_RENDERER=d3d12 is a triage opt-in, not a verified production
  // path.
  const RhiBackendSelection rhiSelection = selectRhiBackendFromEnvironment();

  if (rhiSelection.useSoftwareWarp) {
    qputenv("QSG_RHI_PREFER_SOFTWARE_RENDERER", "1");
    appendStartupLog(QStringLiteral("Using QRhi D3D11 WARP software adapter"));
  }
  if (rhiSelection.canUseRhi) {
    QQuickWindow::setGraphicsApi(rhiSelection.selectedGraphicsApi);
  }

  // Enable QML debugging output for diagnostics
  // qml.debug=true keeps console.log visible in the diagnostics file (the
  // rules string replaces defaults, so it must be listed explicitly).
  qputenv("QT_LOGGING_RULES",
          "qt.qml.binding=true;qt.qml.connections=true;qml.debug=true");

  // Phase 173 (P3): UI scale. QT_SCALE_FACTOR must be set before the
  // QGuiApplication is constructed, so read it straight from the same
  // "OWzx/UI" settings store the command palette writes to. Values outside
  // [0.5, 3.0] are ignored (falls back to the system default 1.0).
  {
    auto uiScale = OWzx::uiSettings();
    bool scaleOk = false;
    const double scaleValue =
        uiScale.value(QStringLiteral("ui/scaleFactor")).toDouble(&scaleOk);
    if (scaleOk && scaleValue >= 0.5 && scaleValue <= 3.0
        && !qFuzzyCompare(scaleValue, 1.0)) {
      qputenv("QT_SCALE_FACTOR", QString::number(scaleValue).toUtf8());
      appendStartupLog(QStringLiteral("QT_SCALE_FACTOR=%1").arg(scaleValue));
    }
  }

  // Redirect all Qt messages to diagnostic log file
  if (qEnvironmentVariableIsSet("QML_DEBUG_LOG")) {
    qInstallMessageHandler([](QtMsgType type, const QMessageLogContext &ctx, const QString &msg) {
      appendStartupLog(QString("[%1] %2: %3")
        .arg(type == QtWarningMsg ? "WRN" : type == QtCriticalMsg ? "CRI" : type == QtDebugMsg ? "DBG" : "INF",
             ctx.category ? ctx.category : "",
             msg));
    });
  }

  OwzxGuiApplication app(argc, argv);
  app.setOrganizationName(QStringLiteral("OWzx"));
  app.setApplicationName(QStringLiteral("OWzxSlicer"));
#ifdef Q_OS_MACOS
  if (isolated) {
    const auto prefix = profile + '/';
    for (const auto &location : {QSettings().fileName(), OWzx::uiSettings().fileName(),
                                 QStandardPaths::writableLocation(QStandardPaths::AppDataLocation),
                                 QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation),
                                 QStandardPaths::writableLocation(QStandardPaths::CacheLocation),
                                 OWzx::diagnosticDirectory()}) {
      if (!QDir::cleanPath(location).startsWith(prefix)) {
        qCritical() << "Refusing to use a non-isolated path" << location;
        return 2;
      }
    }
  }
#endif

  // ctl-4 (upstream Label.cpp:22,99-100): upstream privately installs
  // "HarmonyOS Sans SC" via AddPrivateFont and builds every Head_/Body_
  // system font on that family, so the whole UI renders in it. Load the
  // bundled TTFs into QFontDatabase BEFORE the QML engine starts and install
  // the family as the application font, so every QML Text item without an
  // explicit font.family inherits it instead of falling back to Segoe UI.
  // The family name must stay in sync with the Theme.fontFamily token.
  // If the resources are missing (addApplicationFont returns -1) fall back
  // to Microsoft YaHei, which is CJK-safe on Windows.
  {
    const int regularFontId = QFontDatabase::addApplicationFont(
        QStringLiteral(":/qml/assets/fonts/HarmonyOS_Sans_SC_Regular.ttf"));
    const int boldFontId = QFontDatabase::addApplicationFont(
        QStringLiteral(":/qml/assets/fonts/HarmonyOS_Sans_SC_Bold.ttf"));
    QString uiFontFamily = QStringLiteral("HarmonyOS Sans SC");
    if (regularFontId < 0 && boldFontId < 0)
      uiFontFamily = QStringLiteral("Microsoft YaHei");
    QFont uiFont(uiFontFamily);
    uiFont.setStyleStrategy(QFont::PreferAntialias);
    app.setFont(uiFont);
    appendStartupLog(QStringLiteral("UI font family: %1 (regular id %2, bold id %3)")
                         .arg(uiFontFamily).arg(regularFontId).arg(boldFontId));
  }

#ifdef Q_OS_WIN
  // WIN-AI-ORPHAN (crash-safe child containment): this process hosts the AI
  // sidecar tree (python agent.py -> claude.exe/node.exe) via QProcess. If
  // the app dies -- especially on a crash -- the QProcess children survive
  // as orphans; an orphaned SDK client then reconnects to the NEXT app
  // instance's loopback MCP server (fixed aiPort) and its stale-session
  // churn races the server during startup (observed 2026-09-13..15 as
  // delayed Qt6Core!QObjectPrivate::removeConnection heap corruption ~60s
  // after every launch, escalating 6/6 once the first orphan existed).
  // Putting THIS process into a kill-on-close job object makes every child
  // inherit membership, so the whole tree is reaped by the kernel on any
  // exit path -- clean quit, taskkill, or crash. Nested jobs (Win8+) are
  // legal, so an outer harness job does not break this.
  {
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
      JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit = {};
      limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
      if (SetInformationJobObject(job, JobObjectExtendedLimitInformation,
                                  &limit, sizeof(limit))) {
        if (!AssignProcessToJobObject(job, GetCurrentProcess()))
          CloseHandle(job);  // keep no live handle when assignment failed
      } else {
        CloseHandle(job);
      }
      // Deliberately leak the job handle on success: it is closed by the
      // kernel when this process exits, which is exactly the trigger for
      // KILL_ON_JOB_CLOSE.
    }
  }
#endif

  const StartupOpenRequest startupOpenRequest = parseStartupOpenRequest(app);

  // Single-instance guard: a second user instance forwards its positional
  // file paths to the primary instance over the local socket (JSON array)
  // and exits 0 after receipt. The primary opens them through the regular
  // file-open path and raises its window. Runs right after argv parsing so
  // the forwarded paths are the parser's real positional arguments (option
  // values never masquerade as documents). Bypassed by
  // --allow-multiple-instances, OWZX_ALLOW_MULTIPLE_INSTANCES=1 and
  // offscreen/test mode so parallel CTest runs never interfere.
  if (!SingleInstanceGuard::shouldBypass() && !SingleInstanceGuard::tryBecomePrimary())
  {
    if (SingleInstanceGuard::forwardPaths(startupOpenRequest.positionalPaths))
      return 0;
    appendStartupLog(QStringLiteral("Primary instance did not confirm file path receipt"));
    return 1;
  }

#ifdef Q_OS_WIN
  const QString dumpDir = OWzx::diagnosticDirectory() + QStringLiteral("/crash_dumps");
  QDir().mkpath(dumpDir);
  appendStartupLog(QStringLiteral("Crash dump dir prepared: %1").arg(dumpDir));
  // Windows-only crash handler (CrashHandlerWin is built under if(WIN32) in
  // CMakeLists); other platforms get no in-process handler for now.
  CrashHandlerWin::install(dumpDir);
  appendStartupLog(QStringLiteral("Crash handler install requested"));
#endif
#if defined(Q_OS_MAC)
  // macOS crash handler (CrashHandlerMac is built under NOT(WIN32) in
  // CMakeLists): installs SIGSEGV/SIGABRT/SIGBUS/SIGILL/SIGFPE handlers.
  CrashHandlerMac::install();
  appendStartupLog(QStringLiteral("macOS crash handler installed"));
#endif
  if (rhiSelection.enabled)
    appendStartupLog(QStringLiteral("QRhi backend selection: %1").arg(rhiSelection.diagnostics()));

  // Register the single QRhi-backed GLViewport type into the OWzx module.
  // Hardware D3D11/Metal/OpenGL and D3D11 WARP software fallback all run
  // through RhiViewport with zero parallel QPainter viewport path.
  qmlRegisterType<RhiViewport>("OWzx", 1, 0, "GLViewport");

  // Per-page C++ filter proxies for the params UIs (LeftSidebar pages and
  // SettingsDialog lists) are declared in place from QML. Stays a runtime
  // registration: the class is also used by core-internal C++ (ConfigViewModel,
  // ConfigOptionModel) so it cannot move into the module target (would invert
  // the owzx_qml -> owzx_app_core dependency).
  qmlRegisterType<ConfigOptionFilterProxy>("OWzx", 1, 0, "ConfigOptionFilterProxy");

  // Intentionally leak the engine to skip late Qt teardown hazards seen in
  // VisualRegressionTests. The OS reclaims all memory on process exit.
  auto *engine = new QQmlApplicationEngine;

  // S8: the owzx_qml module is NO_PLUGIN — its generated C++ type
  // registration (backend / appSettings singletons, enums) lives in a static
  // initializer that the linker drops from the static archive because nothing
  // references it. Referencing the entry point forces the TU in and runs the
  // registration before any engine loads QML. (Pure-QML module members need
  // no registration — they resolve from the embedded qmldir.)
  extern void qml_register_types_OWzx();
  qml_register_types_OWzx();

  // OWzx (2026-11-11, macOS bundle): the owzx_qml module is NO_PLUGIN with
  // OUTPUT_DIRECTORY <build>/OWzx — the engine resolves the module's qmldir
  // from that DISK directory (import paths include the build dir in the dev
  // layout). Inside a .app bundle the exe sits at Contents/MacOS/, so add
  // the sibling qml/ deployment dir (package_mac_bundle.sh copies the module
  // tree there); on a bare dev layout the path simply doesn't exist and the
  // default resolution continues.
  {
    // OWzx (macOS bundle): the OWzx module tree AND the Qt QML plugin tree
    // deploy beside the executable (Contents/MacOS/qml + qtqml, written by
    // scripts/package_mac_bundle.sh). qt.conf's Qml2Imports relative paths
    // proved unreliable here; engine->addImportPath before any load works.
    const QString appDir = QCoreApplication::applicationDirPath();
    const QString owzxQmlDir = appDir + QStringLiteral("/qml");
    const QString qtQmlDir = appDir + QStringLiteral("/qtqml");
    if (QFileInfo::exists(owzxQmlDir))
      engine->addImportPath(owzxQmlDir);
    if (QFileInfo::exists(qtQmlDir))
      engine->addImportPath(qtQmlDir);
    if (QFileInfo::exists(owzxQmlDir))
      qInfo("[BUNDLE-QML] import paths added (OWzx module + Qt QML plugins)");
#ifdef Q_OS_MACOS
    // Dev build layout: MACOSX_BUNDLE places the binary at
    // <build>/OWzxSlicer.app/Contents/MacOS/OWzxSlicer while qt_add_qml_module
    // writes the OWzx module to <build>/OWzx/qmldir.
    const QString buildRootDir = QDir::cleanPath(appDir + QStringLiteral("/../../.."));
    if (QFileInfo::exists(buildRootDir + QStringLiteral("/OWzx/qmldir")))
      engine->addImportPath(buildRootDir);
#endif
  }

  // S8 (2026-10-14): the four ROOT CONTEXT PROPERTIES are gone. `Backend` is
  // the OWzx module's QML_SINGLETON (QML_ELEMENT-marked BackendContext in
  // owzx_qml); the engine creates the one shared instance on first access, so
  // main() fetches it BEFORE loading main.qml — the persisted startup-page
  // preference (Phase 241/PAGE-04, upstream app_config "show_home_page" /
  // "default_page") and the two former-bool-context-property flags below must
  // land before the StackLayout's first binding evaluation.
  // `appSettings` (UiSettingsStore, Phase 171/P1) is likewise engine-created;
  // nothing in main() reads it pre-load.
  // Dev-only QML source override (docs/ui-reference/restoration-map.md §5
  // loop): set OWZX_DEV_QML_DIR=<src/qml_gui absolute path> to redirect every
  // qrc:/qml/... load to the source tree, so QML edits only need an app
  // restart instead of the rcc+link rebuild cycle. Never set in production;
  // pair with QML_DISABLE_DISK_CACHE=1 so the qrc-keyed qmlc cache cannot
  // serve stale bytecode across qrc/file swaps. The interceptor instance is
  // intentionally leaked, matching the engine's leak-on-purpose lifetime.
  const QString devQmlDir = qEnvironmentVariable("OWZX_DEV_QML_DIR");
  if (!devQmlDir.isEmpty())
  {
    class DevQmlSourceInterceptor : public QQmlAbstractUrlInterceptor
    {
    public:
      explicit DevQmlSourceInterceptor(QString baseDir) : baseDir_(std::move(baseDir)) {}
      QUrl intercept(const QUrl &url, DataType type) override
      {
        Q_UNUSED(type);
        if (url.scheme() != QLatin1String("qrc"))
          return url;
        const QString path = url.path();
        // S8: the QML module tree lives at :/qml/OWzx/<subdir>/<File>.qml in
        // the resource system; the source checkout has no OWzx/ segment, so
        // strip it in addition to the /qml prefix. Non-module trees
        // (:/qml/assets, :/qml/data, :/web/chat) keep the old 1:1 mapping.
        const QString modulePrefix = QLatin1String("/qml/OWzx/");
        if (path.startsWith(modulePrefix))
          return QUrl::fromLocalFile(baseDir_ + path.mid(modulePrefix.size() - 1));
        const QString prefix = QLatin1String("/qml/");
        if (!path.startsWith(prefix))
          return url;
        return QUrl::fromLocalFile(baseDir_ + path.mid(prefix.size() - 1));
      }
    private:
      QString baseDir_;
    };
    engine->addUrlInterceptor(new DevQmlSourceInterceptor(QDir::fromNativeSeparators(devQmlDir)));
    appendStartupLog(QStringLiteral("dev QML source override active: %1").arg(devQmlDir));
  }
  QObject::connect(engine, &QQmlEngine::warnings, engine,
                   [](const QList<QQmlError> &warnings)
                   {
                     for (const QQmlError &error : warnings)
                     {
                       appendStartupLog(QStringLiteral("[QML WARNING] %1").arg(error.toString()));
                     }
                   });
  QObject::connect(engine, &QQmlApplicationEngine::objectCreationFailed, engine, []()
                   {
                     appendStartupLog(QStringLiteral("QML object creation failed"));
                     QCoreApplication::exit(-1); }, Qt::QueuedConnection);

  auto *backend = engine->singletonInstance<BackendContext *>("OWzx", "Backend");
  appendStartupLog(QStringLiteral("backend module singleton acquired"));
  // FileOpen (macOS) paths that arrived before the QML window finished
  // initializing, and file paths forwarded by a secondary single-instance
  // launch, all funnel through handleIncomingPaths: install the handler
  // (which flushes anything the guard queued) and then drain the pre-backend
  // queue through the same path.
  g_fileOpenBackend = backend;
  SingleInstanceGuard::setPathHandler([](const QStringList &paths) {
    handleIncomingPaths(paths);
    for (const QString &path : paths)
      appendStartupLog(QStringLiteral("Forwarded file open handled: %1").arg(path));
  });
  if (backend && !g_fileOpenPendingPaths.isEmpty())
  {
    const QStringList pending = g_fileOpenPendingPaths;
    g_fileOpenPendingPaths.clear();
    openPathsOnBackend(backend, pending);
    for (const QString &path : pending)
      appendStartupLog(QStringLiteral("FileOpen event handled: %1").arg(path));
  }
  backend->applyStartupPagePreference();
  backend->setStartupSkipFirstRun(startupOpenRequest.skipFirstRun);
  // layout-1: the removed StatusBar used to surface backend.latencyBrief
  // unconditionally at the window bottom. That debug data is env-gated:
  // main.qml renders a tiny bottom-right latency overlay only when
  // backend.debugOverlayVisible is true (QML_DEBUG_LOG or OWZX_DEBUG_OVERLAY
  // set).
  backend->setDebugOverlayVisible(qEnvironmentVariableIsSet("QML_DEBUG_LOG")
                                  || qEnvironmentVariableIsSet("OWZX_DEBUG_OVERLAY"));
  // The main window is frameless + maximized by default (declared directly in
  // main.qml) for screenshot parity with OrcaSlicer. No context-property toggle
  // is exposed — the frameless shell is always on.

  // v2.6 CAM-03：注册摄像头图像提供者（image://camera/live），供 MonitorPage 实时视频显示
  // provider 归 engine 所有，engine 在进程退出时被故意 leak（见上方注释），故不手动释放。
  engine->addImageProvider(QStringLiteral("camera"),
                           new CameraImageProvider(backend->cameraService()));

  // B5-B：纹理置换层缩略图提供者（image://texturethumb/<obj>_<vol>_<layer>），
  // UV 编辑器与层列表从 C++ 侧按需解码 PNG，字节不穿 QML 绑定。
  engine->addImageProvider(QStringLiteral("texturethumb"),
                           new TextureThumbnailProvider(
                               static_cast<EditorViewModel *>(backend->editorViewModel())));

  appendStartupLog(QStringLiteral("calling engine->load(main.qml)"));
  // --qml-dev: load from the source checkout (dev UI iteration, no rebuild).
  // The tree must sit one level up from the exe (build/ -> src/qml_gui).
  // S8: `import OWzx` module resolution is unaffected by file-vs-qrc loading
  // — the engine resolves the module from the resource qmldir (:/qml/OWzx/)
  // regardless of where the root document came from.
  //
  // Phase 5 (Qt 6.12 modernization, 2026-10-23): the production path loads
  // the root document through the compiled module URI (loadFromModule) --
  // string-typed qrc URLs can silently keep loading a stale/partial tree,
  // while the module route fails loudly when the qmlcachegen registration
  // is missing, and it keeps qmllint/qmlcachegen/engine on one module
  // identity.
  if (startupOpenRequest.qmlDev)
  {
    const QString devMainQml = QCoreApplication::applicationDirPath()
                               + QStringLiteral("/../src/qml_gui/main.qml");
    if (QFileInfo::exists(devMainQml))
    {
      const QUrl devUrl = QUrl::fromLocalFile(QDir::cleanPath(devMainQml));
      // Filesystem QML reads its own qmldir/components -- keep the resource
      // import path too so OWzx-registered types and the conf stay available.
      appendStartupLog(QStringLiteral("qml-dev: loading %1").arg(devUrl.toString()));
      engine->load(devUrl);
    }
    else
    {
      appendStartupLog(QStringLiteral("qml-dev: %1 not found, falling back to module load")
                           .arg(devMainQml));
      engine->loadFromModule(QStringLiteral("OWzx"), QStringLiteral("Main"));
    }
  }
  else
  {
    engine->loadFromModule(QStringLiteral("OWzx"), QStringLiteral("Main"));
  }
  appendStartupLog(QStringLiteral("engine->load returned"));

  // Retranslate all QML qsTr() after language switch
  QObject::connect(backend, &BackendContext::languageChanged,
                   engine, &QQmlApplicationEngine::retranslate);

  if (engine->rootObjects().isEmpty())
  {
    appendStartupLog(QStringLiteral("rootObjects is empty, exiting with -1"));
    return -1;
  }

  // Bind the main window for the live path-forwarding funnel (a secondary
  // single-instance launch or a Finder/Dock drop arriving while running
  // raises/activates it), then raise it as the freshly launched primary.
  if (auto *rootWindow = qobject_cast<QQuickWindow *>(engine->rootObjects().value(0)))
  {
    g_rootWindow = rootWindow;
    rootWindow->raise();
    rootWindow->requestActivate();
  }

  // FIXTURE-02: gate argv fixture application on BOTH (a) the QML object tree
  // being built (guaranteed by the rootObjects().isEmpty() check above, since
  // engine->load() is synchronous) AND (b) the first QQuickWindow::frameSwapped
  // signal (the scene graph has rendered at least one frame). The previous
  // zero-delay timer trick ran on the next event-loop iteration, before a frame
  // was guaranteed, so external screenshot capture could catch a blank/partial
  // window. The gate fires EXACTLY ONCE on the first frameSwapped (one-shot
  // connection: disconnect in the handler). If the root object is not a
  // QQuickWindow (defensive - shouldn't happen for main.qml), apply immediately
  // with a startup-log warning so the fixture plumbing degrades gracefully
  // instead of hanging forever. The empty-request case skips the gate entirely.
  if (!startupOpenRequest.page.isEmpty()
      || !startupOpenRequest.dialogs.isEmpty()
      || !startupOpenRequest.modelPaths.isEmpty()
      || !startupOpenRequest.positionalPaths.isEmpty())
  {
    auto *rootWindow = qobject_cast<QQuickWindow *>(engine->rootObjects().value(0));
    if (rootWindow)
    {
      // FIXTURE-02 one-shot gate. With QueuedConnection every frameSwapped
      // that lands while an earlier handler copy still sits in the event
      // queue posts ANOTHER copy, all capturing the same state. The previous
      // pattern (disconnect + delete a heap-allocated Connection inside the
      // first copy) was use-after-free + double-free whenever two copies got
      // queued: the second copy ran right after the first one returned and
      // dereferenced the freed Connection. The first copy runs the model
      // import synchronously (~30ms), so --load-model made the window for
      // that second queued copy near-certain — the long-standing
      // "crash right after Startup load-model handled". A shared fired-flag
      // makes every copy after the first a no-op and needs no
      // connection-object lifetime management; the connection simply lives
      // as long as the window, and later swaps cost one branch.
      const auto gateFired = std::make_shared<bool>(false);
      QObject::connect(
          rootWindow, &QQuickWindow::frameSwapped, rootWindow,
          [backend, startupOpenRequest, gateFired]() {
            if (*gateFired)
              return;
            *gateFired = true;
            applyStartupOpenRequests(startupOpenRequest, *backend);
          },
          Qt::QueuedConnection);
    }
    else
    {
      appendStartupLog(QStringLiteral("FIXTURE-02: root object is not a QQuickWindow; applying startup requests immediately (degraded mode)"));
      applyStartupOpenRequests(startupOpenRequest, *backend);
    }
  }

#ifdef Q_OS_WIN
  if (qEnvironmentVariableIsSet("OWZX_FRAMELESS"))
  {
    if (auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().first()))
    {
      enableWindowShadowAndRoundedCorner(window);
    }
  }
#endif

  appendStartupLog(QStringLiteral("entering app.exec() event loop"));
  return app.exec();
}

// (No Q_OBJECT classes remain in this TU since S8 moved UiSettingsStore into
// the OWzx module — the former #include "main_qml.moc" is gone.)
