#pragma once

#include <QObject>
#include <memory>

#include "core/services/PrintHostPrinterList.h"
#include "core/services/AutoSaveService.h"
#include "core/services/PrintHost/PrintHostUploadQueue.h" // 5.2 batch B
#include <QTimer>
#include <QtQml/QtQml>
#include <QColor>
#include <QTranslator>
#include <QElapsedTimer>
class QNetworkAccessManager;
#include <QHash>
#include <QVariant>
#include <QVariantMap>
#include <QVariantList>
#include <QVector>
#include <QQueue>
#include <QDateTime>
#include <QSettings>
#include <QUrl>

#include "core/ai/AppToolRegistry.h"

class SliceService;
class PresetService;
namespace OWzx { struct PresetImport; }
class DeviceServiceMock;
class ProjectService;
class NetworkService;
class CalibrationService;
class CameraService;
class AppSettingsService;
class PluginService;
// X1: 数据面窄接口（声明随各服务头文件；此处仅前置声明供访问器签名）
class IDeviceDataPlane;
class ICloudDataPlane;
class ICameraStreamService;

class EditorViewModel;
class PreviewViewModel;
class MonitorViewModel;
class ConfigViewModel;
class HomeViewModel;
class SettingsViewModel;
class ProjectViewModel;
class CalibrationViewModel;
class MultiMachineViewModel;
class AmsMaterialsViewModel;
class AiViewModel;
namespace OWzx {
class UpdateCheckService;
class Vibe3DViewModel;
class LocalAiViewModel;
}
namespace OWzx {
class McpHttpServer;
class NativeAiAgentRuntime;
class SceneRenderStore;
class NotificationViewModel;
class ThemeViewModel;
}

/// Notification severity exposed to QML.
enum NotificationLevel {
  NotiInfo = 0,           ///< Informational notification.
  NotiSuccess = 1,        ///< Successful completion.
  NotiWarning = 2,        ///< Warning notification.
  NotiError = 3,          ///< Error notification.
  NotiSeriousWarning = 4, ///< High-priority warning.
  NotiHint = 5,           ///< Hint or did-you-know notification.
  NotiPrintInfo = 6, ///< Print notification.
  NotiPrintInfoShort = 7, ///< Print notification.
  NotiProgress = 8, ///< Progress notification.
  NotiSlicingProgress = 9 ///< Slicing progress notification.
};

/// Notification type values aligned with upstream NotificationManager.
enum NotificationType {
  NotiTypeCustom = 0,
  NotiTypeExportFinished = 1,
  NotiTypeSlicingProgress = 2,
  NotiTypeSlicingError = 3,
  NotiTypeSlicingWarning = 4,
  NotiTypeValidateError = 5,
  NotiTypeValidateWarning = 6,
  NotiTypePlaterError = 7,
  NotiTypePlaterWarning = 8,
  NotiTypeProgressBar = 9,
  NotiTypeDidYouKnowHint = 10,
  NotiTypeExportOngoing = 11,
  NotiTypeArrangeOngoing = 12,
  NotiTypeUpdatedItemsInfo = 13,
  NotiTypeObjectInfo = 14,
  NotiTypeProgressIndicator = 15,
};

/// Hint data exposed to QML notification surfaces.
struct HintData {
  QString id;
  QString text;
  int weight = 1;
  QString hypertext;           ///< Hyperlink target text.
  QString followText;          ///< Text shown after the hyperlink.
  QString documentationLink;   ///< Documentation URL.
  QString callbackType;        ///< link / settings / preferences
  QString callbackTarget;      ///< URL or settings key.
};

class BackendContext : public QObject, public OWzx::AppToolUiProvider
{
  Q_OBJECT
  // S8 (2026-10-14): the composition root is the OWzx QML module's `backend`
  // singleton (formerly a root context property). The engine creates the one
  // shared instance on first access; main() fetches it via
  // QQmlEngine::singletonInstance BEFORE loading main.qml (startup-page
  // preference and the two bool flags below must land pre-load).
  QML_SINGLETON
  QML_NAMED_ELEMENT(Backend)
  Q_PROPERTY(QObject *editorViewModel READ editorViewModel CONSTANT)
  Q_PROPERTY(QObject *previewViewModel READ previewViewModel CONSTANT)
  Q_PROPERTY(QObject *sceneRenderStore READ sceneRenderStore CONSTANT)
  Q_PROPERTY(QObject *notificationViewModel READ notificationViewModel CONSTANT)
  Q_PROPERTY(QObject *themeViewModel READ themeViewModel CONSTANT)
  Q_PROPERTY(QObject *monitorViewModel READ monitorViewModel CONSTANT)
  Q_PROPERTY(QObject *configViewModel READ configViewModel CONSTANT)
  Q_PROPERTY(QObject *homeViewModel READ homeViewModel CONSTANT)
  Q_PROPERTY(QObject *settingsViewModel READ settingsViewModel CONSTANT)
  Q_PROPERTY(QObject *projectViewModel READ projectViewModel CONSTANT)
  Q_PROPERTY(QObject *calibrationViewModel READ calibrationViewModel CONSTANT)
  Q_PROPERTY(QObject *multiMachineViewModel READ multiMachineViewModel CONSTANT)
  // Phase 199 (WIZ-01): expose the preset data service to QML so the
  // ConfigWizard can enumerate vendors / printer models / materials /
  // bed surfaces via Q_INVOKABLE. Returned as QObject* to avoid pulling
  // the PresetService header into every QML-facing include.
  Q_PROPERTY(QObject *presetService READ presetService CONSTANT)
  // Phase 239 (ENGN-03): expose the slice engine service the same way the
  // other services are exposed (QObject* CONSTANT). Lets QML/tests observe
  // the engine-level validateWarning / export signals directly.
  Q_PROPERTY(QObject *sliceService READ sliceService CONSTANT)
  // Phase 201 (v5.6 AMS Architecture Cleanup): typed viewmodel for
  // AMSSettingsDialog (disconnected by default -- zero fabricated spools).
  Q_PROPERTY(QObject *amsMaterialsViewModel READ amsMaterialsViewModel CONSTANT)
  // Phase 202 (v5.6 Plugin Manager UI Real Backend): service for
  // PluginManagerDialog. Owns the on-disk-discovered plugin registry +
  // persisted enable/install state. install/update honestly report "not
  // wired" (no real download source); uninstall removes the real directory.
  Q_PROPERTY(QObject *pluginService READ pluginService CONSTANT)
  Q_PROPERTY(QObject *appSettings READ appSettings CONSTANT)
  // feature/cloud-model-library (M2): cloud data-plane backend kind —
  // "creality" (production default: real Creality Cloud OAuth backend) or
  // "mock" (debug seam only, OWZX_ALLOW_MOCK_BACKEND). QML reads it to
  // switch the Home login/bind entries and to gate honest disclosures.
  Q_PROPERTY(QString cloudBackendKind READ cloudBackendKind CONSTANT)
  // feature/lan-printers：设备数据面后端类型（"mock"|"moonraker"），
  // 监控页用它切换披露与发现入口。
  Q_PROPERTY(QString deviceBackendKind READ deviceBackendKind CONSTANT)
  // feature/cloud-model-library (M3): model-library webview JS bridge
  // (CXSWGroupInterface protocol). The panel registers it on its WebChannel
  // via attachModelLibraryChannel().
  Q_PROPERTY(QObject *modelLibraryBridge READ modelLibraryBridge CONSTANT)
  // feature/cloud-model-library (M4): downloader behind the mall's
  // 3mf_download_start / models_download_start commands. The QML progress
  // dialog binds it directly.
  Q_PROPERTY(QObject *modelDownloadService READ modelDownloadService CONSTANT)
  // Creality account service (OAuth identity + loopback callback server).
  // Always present; Q_PROPERTY is QObject* like the other services. The
  // login web dialog and the model-library panel read it.
  Q_PROPERTY(QObject *crealityAuthService READ crealityAuthService CONSTANT)
  // AI assistant (OWzx-only, docs/ai-control.md): pure C++ NativeAiAgentRuntime
  // plus optional loopback MCP server for external clients.
  Q_PROPERTY(QObject *vibe3D READ vibe3D CONSTANT)
  Q_PROPERTY(QObject *localAi READ localAi CONSTANT)
  Q_PROPERTY(QObject *aiViewModel READ aiViewModel CONSTANT)
  Q_PROPERTY(QObject *mcpConfirmation READ mcpConfirmation CONSTANT)
  Q_PROPERTY(QObject *cadParametricService READ cadParametricService CONSTANT)
  Q_PROPERTY(bool aiControlActive READ aiControlActive NOTIFY stateChanged)
  // True when QtWebEngineQuick was enabled at build time (OWZX_ENABLE_WEBENGINE)
  // and not disabled at runtime via OWZX_DISABLE_WEBENGINE.
  Q_PROPERTY(bool webEngineEnabled READ webEngineEnabled CONSTANT)
  // Zero-fake-data purge (2026-12): the demo/mock backend selection is a
  // debug seam (OWZX_ALLOW_MOCK_BACKEND set). Production UI (Preferences
  // 设备后端 row) hides the mock option when this is false.
  Q_PROPERTY(bool mockBackendAllowed READ mockBackendAllowed CONSTANT)
  Q_PROPERTY(bool visualCompareMode READ visualCompareMode CONSTANT)
  // S8 (2026-10-14): the two former ROOT CONTEXT PROPERTIES
  // (startupSkipFirstRun / debugOverlayVisible) ride the backend module
  // singleton now. main() sets both right after construction, before the QML
  // engine loads, so they are CONSTANT from QML's point of view.
  Q_PROPERTY(bool startupSkipFirstRun READ startupSkipFirstRun CONSTANT)
  Q_PROPERTY(bool debugOverlayVisible READ debugOverlayVisible CONSTANT)
  // Phase 51: shell-level action gate properties (SHELL-03) - forward to EditorViewModel/PreviewViewModel.
  Q_PROPERTY(bool canImport READ canImport NOTIFY stateChanged)
  Q_PROPERTY(bool canSlice READ canSlice NOTIFY stateChanged)
  Q_PROPERTY(bool isSlicing READ isSlicing NOTIFY stateChanged)
  Q_PROPERTY(bool canExport READ canExport NOTIFY stateChanged)
  Q_PROPERTY(bool canSave READ canSave NOTIFY stateChanged)
  Q_PROPERTY(bool canUndo READ canUndo NOTIFY stateChanged)
  Q_PROPERTY(bool canRedo READ canRedo NOTIFY stateChanged)
  Q_PROPERTY(bool isBusy READ isBusy NOTIFY stateChanged)
  /// U4: aggregate "a long operation is in flight" predicate driving the
  /// application busy cursor. Covers all four long-operation families --
  /// slicing (slice worker), importing (load worker + the synchronous
  /// drag-drop file parse), arranging (Slic3r::arrangement run) and exporting
  /// (G-code export worker + the synchronous 3mf/model writes) -- plus any
  /// beginBusyWork()/endBusyWork() scope opened by C++ or QML. The busy
  /// override cursor is applied/removed at this single transition point
  /// (updateGuiBusyCursor), so every success / failure / cancel / early-return
  /// path restores the cursor by construction: they all flip the underlying
  /// state back, and the state flip is what removes the cursor.
  Q_PROPERTY(bool guiBusy READ guiBusy NOTIFY stateChanged)
  // U11: send-print（FTP+MQTT 真发送链路）桥接属性。真实 gcode 上传在途时
  // printSendUploadActive 为真、printSendUploadProgress 为其 0-100 百分比；
  // PrintDialog 发送页仪表以它们为真相源（替代本地演示动画），终态经
  // printSendFinished 通知。失败/取消的 toast 由服务信号桥（见 ctor）。
  Q_PROPERTY(bool printSendUploadActive READ printSendUploadActive NOTIFY printSendUploadChanged)
  Q_PROPERTY(int printSendUploadProgress READ printSendUploadProgress NOTIFY printSendUploadChanged)
  // Phase 51: state-dependent blocked-reason labels (mirror sliceActionLabel pattern).
  Q_PROPERTY(QString exportActionLabel READ exportActionLabel NOTIFY stateChanged)
  Q_PROPERTY(QString exportActionHint READ exportActionHint NOTIFY stateChanged)
  Q_PROPERTY(QString saveActionLabel READ saveActionLabel NOTIFY stateChanged)
  Q_PROPERTY(QString saveActionHint READ saveActionHint NOTIFY stateChanged)
  Q_PROPERTY(int currentPage READ currentPage NOTIFY currentPageChanged)
  // Runtime Qt version string (qVersion(), e.g. "6.12.0") for user-visible
  // surfaces (HomePage version footnote). CONSTANT — fixed for the process.
  Q_PROPERTY(QString qtVersion READ qtVersion CONSTANT)
  Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
  Q_PROPERTY(QString lastErrorMessage READ lastErrorMessage NOTIFY errorChanged)
  Q_PROPERTY(int lastErrorSeverity READ lastErrorSeverity NOTIFY errorChanged)
  Q_PROPERTY(QString lastErrorTitle READ lastErrorTitle NOTIFY errorChanged)
  Q_PROPERTY(int pendingNotificationCount READ pendingNotificationCount NOTIFY errorChanged)
  // Phase 240 (NOTI-01): stacked notification surface. Upstream
  // NotificationManager renders every live PopNotification at once
  // (NotificationManager.cpp:2531-2554 render_notifications), importance
  // ordered (NotificationManager.cpp:2633-2639 sort_notifications). This list
  // mirrors it for QML: index 0 is the MOST important entry (top of the
  // stack), matching upstream ErrorNotificationLevel at the "Top most
  // position" (NotificationManager.hpp:158-180).
  Q_PROPERTY(QString dailyTipText READ currentHintText NOTIFY dailyTipChanged)
  Q_PROPERTY(QString dailyTipFollowText READ currentHintFollowText NOTIFY dailyTipChanged)
  Q_PROPERTY(QString dailyTipHypertext READ currentHintHypertext NOTIFY dailyTipChanged)
  Q_PROPERTY(bool dailyTipHasDocumentation READ currentHintHasDocumentationLink NOTIFY dailyTipChanged)
  Q_PROPERTY(int dailyTipIndex READ currentHintIndex NOTIFY dailyTipChanged)
  Q_PROPERTY(int dailyTipCount READ hintCount CONSTANT)
  Q_PROPERTY(QVariantList notificationStack READ notificationStack NOTIFY errorChanged)
  /// Progress value for the currently displayed notification.
  Q_PROPERTY(int currentNotificationProgress READ currentNotificationProgress NOTIFY errorChanged)
  Q_PROPERTY(bool currentNotificationHasProgress READ currentNotificationHasProgress NOTIFY errorChanged)
  Q_PROPERTY(bool currentNotificationPersistent READ currentNotificationPersistent NOTIFY errorChanged)
  Q_PROPERTY(int currentNotificationType READ currentNotificationType NOTIFY errorChanged)
  Q_PROPERTY(bool currentNotificationShowExport READ currentNotificationShowExport NOTIFY errorChanged)
  Q_PROPERTY(bool currentNotificationShowPreview READ currentNotificationShowPreview NOTIFY errorChanged)
  /// Notification state exposed to QML.
  Q_PROPERTY(int historyCount READ historyCount NOTIFY historyChanged)
  Q_PROPERTY(int unreadHistoryCount READ unreadHistoryCount NOTIFY historyChanged)
  /// NOTI-02: the full history list for the NotificationCenter ListView, most
  /// important first (importance stable sort, see archiveNotification). A
  /// QVariantList (same pattern as notificationStack) re-creates the delegates
  /// on every historyChanged so reordered/edited rows rebind; the previous
  /// count + index-accessor model went stale when the cap-100 list reordered
  /// or trimmed without a count change.
  Q_PROPERTY(QVariantList notificationHistory READ notificationHistory NOTIFY historyChanged)
  Q_PROPERTY(bool notificationsEnabled READ notificationsEnabled WRITE setNotificationsEnabled NOTIFY settingsChanged)
  Q_PROPERTY(bool hintsEnabled READ hintsEnabled WRITE setHintsEnabled NOTIFY settingsChanged)
  Q_PROPERTY(int autoDismissSec READ autoDismissSec WRITE setAutoDismissSec NOTIFY settingsChanged)
  Q_PROPERTY(bool showProgressNotifications READ showProgressNotifications WRITE setShowProgressNotifications NOTIFY settingsChanged)
  Q_PROPERTY(QString latencyBrief READ latencyBrief NOTIFY latencyChanged)
  Q_PROPERTY(QString lastLatencyOperation READ lastLatencyOperation NOTIFY latencyChanged)
  Q_PROPERTY(int lastLatencyMs READ lastLatencyMs NOTIFY latencyChanged)
  // Theme surface exposed to QML (S6). The four legacy Backend palette
  // properties (bgColor/surfaceColor/sidebarColor/borderColor backed by the
  // private kThemes 3-tier dark table) are gone: the shell now reads the
  // Theme.qml tokens like every other surface, and those tokens hang off
  // themeTokens below. (UI scaling is not a QML-readable property:
  // QT_SCALE_FACTOR is consumed at QGuiApplication construction, so the
  // preference persists the pre-launch ui/scaleFactor key instead — see
  // applyUiScale.)
  //   qmlTheme    — "dark" | "light", the projection of ThemeState.
  //   themeTokens — the ThemeTokens palette for the active theme, keyed by
  //                 the Theme.qml token names; every Theme.* conditional
  //                 binding re-evaluates through themeChanged.
  Q_PROPERTY(QString qmlTheme READ qmlTheme NOTIFY themeChanged)
  Q_PROPERTY(QVariantMap themeTokens READ themeTokens NOTIFY themeChanged)
  /// Display title derived from project name/path state.
  Q_PROPERTY(QString displayProjectTitle READ displayProjectTitle NOTIFY displayProjectTitleChanged)
  /// Whether the first-run configuration wizard has completed.
  Q_PROPERTY(bool configWizardCompleted READ configWizardCompleted WRITE setConfigWizardCompleted NOTIFY configWizardCompletedChanged)
  // U04 (EnableLiteModeDialog): persisted G-code preview lite-mode flag
  // (fork-only QSettings key "gcode_preview_lite_mode" — the pinned upstream
  // has no EnableLiteModeDialog). The dialog reads it
  // back on completion and writes it through the setter before accepting.
  // Preview-side application is deferred (PreviewPage is a protected zone).
  Q_PROPERTY(bool gcodePreviewLiteMode READ gcodePreviewLiteMode WRITE setGcodePreviewLiteMode NOTIFY gcodePreviewLiteModeChanged)
  // TabPosition enum values are mirrored as integer properties for QML.
  // Q_ENUM can be fragile through context-property access in Qt 6.10.
  // Keep integer aliases so QML can compare page ids without enum lookup issues.
  // Aligned with upstream MainFrame tab ids.
  Q_PROPERTY(int tpHome READ tpHome CONSTANT)
  Q_PROPERTY(int tp3DEditor READ tp3DEditor CONSTANT)
  Q_PROPERTY(int tpPreview READ tpPreview CONSTANT)
  Q_PROPERTY(int tpDevice READ tpDevice CONSTANT)
  Q_PROPERTY(int tpMultiDevice READ tpMultiDevice CONSTANT)
  Q_PROPERTY(int tpProject READ tpProject CONSTANT)
  Q_PROPERTY(int tpCalibration READ tpCalibration CONSTANT)
  Q_PROPERTY(int tpPlaceholder1 READ tpPlaceholder1 CONSTANT)
  Q_PROPERTY(int tpDebug READ tpDebug CONSTANT)
  Q_PROPERTY(int tpPreferences READ tpPreferences CONSTANT)
  Q_PROPERTY(int tpPlaceholder2 READ tpPlaceholder2 CONSTANT)
  // Phase 3: ViewMode ids mirror Plater canvas modes.
  // Upstream-aligned QML API.
  Q_PROPERTY(int vmView3D READ vmView3D CONSTANT)
  Q_PROPERTY(int vmPreview READ vmPreview CONSTANT)
  Q_PROPERTY(int vmAssembleView READ vmAssembleView CONSTANT)
  /// Current Plater view mode derived from page and canvas state.
  Q_PROPERTY(int currentViewMode READ currentViewMode NOTIFY currentViewModeChanged)

  // Phase 4: persisted sidebar state mirrors upstream collapsed-sidebar behavior.
  // Sidebar state is persisted under the owzx/sidebar QSettings namespace.
  Q_PROPERTY(bool sidebarCollapsed READ sidebarCollapsed NOTIFY sidebarCollapsedChanged)
  Q_PROPERTY(int sidebarWidth READ sidebarWidth NOTIFY sidebarWidthChanged)
  Q_PROPERTY(int sidebarDockArea READ sidebarDockArea NOTIFY sidebarDockAreaChanged)
  // QML-facing constant accessors.
  Q_PROPERTY(int sidebarMinWidth READ sidebarMinWidth CONSTANT)
  Q_PROPERTY(int sidebarMaxWidth READ sidebarMaxWidth CONSTANT)
  Q_PROPERTY(int sdaLeft READ sdaLeft CONSTANT)
  Q_PROPERTY(int sdaRight READ sdaRight CONSTANT)

  // D1: NotificationLevel enum values mirrored as integer properties for QML
  // (same pattern as TabPosition/ViewMode above; QML passes Backend.noti*,
  // never bare integers).
  Q_PROPERTY(int notiInfo READ notiInfo CONSTANT)
  Q_PROPERTY(int notiSuccess READ notiSuccess CONSTANT)
  Q_PROPERTY(int notiWarning READ notiWarning CONSTANT)
  Q_PROPERTY(int notiError READ notiError CONSTANT)
  Q_PROPERTY(int notiSeriousWarning READ notiSeriousWarning CONSTANT)

public:
  /// TabPosition mirrors upstream MainFrame tab ids.
  /// OWzx renames monitor and reserves auxiliary/debug pages as placeholders.
  /// Navigation requests follow upstream Notebook tab selection semantics.
  enum class TabPosition
  {
    tpHome = 0,
    tp3DEditor = 1,
    tpPreview = 2,
    tpDevice = 3,         // upstream: tpMonitor; OWzx rename (CONTEXT.md D-ARCH-02)
    tpMultiDevice = 4,
    tpProject = 5,
    tpCalibration = 6,
    tpPlaceholder1 = 7,   // upstream: tpAuxiliary; reserved for future use
    tpDebug = tpPlaceholder1, // reserved/debug slot; no page route is mounted
    tpPreferences = 8,    // upstream PreferencesDialog, hosted as a Qt page
    tpPlaceholder2 = tpPlaceholder1, // compatibility alias for the former debug slot
  };
  Q_ENUM(TabPosition)

  /// Plater canvas mode exposed to QML.
  /// Values follow upstream view3D / preview / assemble_view canvas modes.
  /// AssembleView remains out of scope for this milestone.
  enum class ViewMode
  {
    View3D = 0, ///< Prepare 3D canvas.
    Preview = 1, ///< G-code preview canvas.
    AssembleView = 2, ///< Assemble canvas placeholder.
  };
  Q_ENUM(ViewMode)

  /// Sidebar dock area exposed for persisted Prepare sidebar placement.
  /// Left is the upstream default; right docking is retained for persistence.
  /// Dragging between dock areas is out of scope for this milestone.
  enum class SidebarDockArea
  {
    Left = 0,
    Right = 1,
  };
  Q_ENUM(SidebarDockArea)

  // QML-friendly accessors returning the enum value as int (Q_PROPERTY constants)
  int tpHome() const { return static_cast<int>(TabPosition::tpHome); }
  int tp3DEditor() const { return static_cast<int>(TabPosition::tp3DEditor); }
  int tpPreview() const { return static_cast<int>(TabPosition::tpPreview); }
  int tpDevice() const { return static_cast<int>(TabPosition::tpDevice); }
  int tpMultiDevice() const { return static_cast<int>(TabPosition::tpMultiDevice); }
  int tpProject() const { return static_cast<int>(TabPosition::tpProject); }
  int tpCalibration() const { return static_cast<int>(TabPosition::tpCalibration); }
  int tpPlaceholder1() const { return static_cast<int>(TabPosition::tpPlaceholder1); }
  int tpDebug() const { return static_cast<int>(TabPosition::tpDebug); }
  int tpPreferences() const { return static_cast<int>(TabPosition::tpPreferences); }
  int tpPlaceholder2() const { return tpPlaceholder1(); }

  // QML-friendly ViewMode accessors (Q_PROPERTY constants)
  int vmView3D() const { return static_cast<int>(ViewMode::View3D); }
  int vmPreview() const { return static_cast<int>(ViewMode::Preview); }
  int vmAssembleView() const { return static_cast<int>(ViewMode::AssembleView); }
  int currentViewMode() const { return static_cast<int>(currentViewMode_); }

  // Phase 90 (ASMROUTE-01): Plater-level canvas-type routing helper.
  // Mirrors upstream get_current_canvas3D()->get_canvas_type()
  // (GLCanvas3D.hpp:509-513 ECanvasType). The ViewMode enum is the routing
  // anchor: View3D<->CanvasView3D(0), Preview<->CanvasPreview(1),
  // AssembleView<->CanvasAssembleView(2). Exposed as an int (matching
  // RhiViewport::CanvasType values) so EditorViewModel can branch selection /
  // gizmo / undo-redo routing on the active canvas without a layering
  // dependency on RhiViewport.h.
  int currentCanvasType() const { return static_cast<int>(currentViewMode_); }

  // Phase 4: Sidebar Dockable accessors
  bool sidebarCollapsed() const { return sidebarCollapsed_; }
  int sidebarWidth() const { return sidebarWidth_; }
  int sidebarDockArea() const { return static_cast<int>(sidebarDockArea_); }
  int sidebarMinWidth() const { return kSidebarMinWidth; }
  int sidebarMaxWidth() const { return kSidebarMaxWidth; }
  int sdaLeft() const { return static_cast<int>(SidebarDockArea::Left); }
  int sdaRight() const { return static_cast<int>(SidebarDockArea::Right); }

  explicit BackendContext(QObject *parent = nullptr);
  /// Review P1-2: the slice worker dereferences projectService_ while
  /// ~SliceService joins it. Qt deletes children in creation order, which
  /// would destroy ProjectService (created first) BEFORE SliceService
  /// (created second) and leave the joined worker touching a dangling
  /// service. Deleting the slice service explicitly first closes that
  /// window by construction.
  ~BackendContext() override;

  QObject *editorViewModel() const;
  QObject *previewViewModel() const;
  QObject *sceneRenderStore() const;
  QObject *notificationViewModel() const;
  QObject *themeViewModel() const;
  OWzx::SceneRenderStore *sceneRenderStorePtr() const { return sceneRenderStore_; }
  QObject *monitorViewModel() const;
  QObject *configViewModel() const;
  QObject *homeViewModel() const;
  QObject *settingsViewModel() const;
  QObject *projectViewModel() const;
  QObject *calibrationViewModel() const;
  QObject *multiMachineViewModel() const;
  QObject *amsMaterialsViewModel() const;
  /// Plugin registry (on-disk discovery) + persisted enable/install state
  /// (Phase 202; zero-fake-data purge 2026-12).
  QObject *pluginService() const;
  /// Phase 199 (WIZ-01): preset data service for ConfigWizard enumeration.
  QObject *presetService() const;
  QObject *sliceService() const;
  QObject *appSettings() const;
  // feature/cloud-model-library (M2): backend-kind + Creality OAuth service.
  QString cloudBackendKind() const { return cloudBackendKind_; }
  QString deviceBackendKind() const { return deviceBackendKind_; }
  QObject *crealityAuthService() const;
  QObject *modelLibraryBridge() const;
  QObject *modelDownloadService() const;
  /// WebView UA for the Creality web surfaces (model library panel +
  /// login dialog share one profile identity).
  Q_INVOKABLE QString crealityWebViewUserAgent() const;
  /// qwebchannel.js source for the model-library panel shim (sync XHR to
  /// qrc is unreliable from QML; QFile in C++ is not).
  Q_INVOKABLE QString qwebchannelScript() const;
  /// Native-download landing directory (AppSettings.modelDownloadPath) and
  /// the post-download import: 3mf → open-project, models → import-model.
  Q_INVOKABLE QString modelDownloadDirectory() const;
  Q_INVOKABLE bool importDownloadedFile(const QString &path);
  /// M3: register the bridge object on the panel's QML WebChannel
  /// (attachAiChatChannel pattern).
  Q_INVOKABLE void attachModelLibraryChannel(QObject *channel);
  /// Camera image provider used by Monitor preview surfaces.
  CameraService *cameraService() const { return cameraService_; }
  // ── X1: 数据面窄接口访问器（注入缝的装配点出口）──
  // mock 与未来真实现共同实现接口；消费方/测试面向接口而非具体 mock 类，
  // 后端替换 = 改构造函数这一处装配。mock→真的替换不再依赖原位改写。
  /// 设备清单/凭据/任务发送/遥测（X1 数据面）
  IDeviceDataPlane *deviceDataPlane() const;
  /// 云账号/云绑定设备/云同步（X1 数据面）
  ICloudDataPlane *cloudDataPlane() const;
  /// 相机流状态/帧供应（X1 数据面）
  ICameraStreamService *cameraStreamService() const;
  bool visualCompareMode() const;
  // S8: former root context properties (see Q_PROPERTY block above).
  bool startupSkipFirstRun() const { return startupSkipFirstRun_; }
  void setStartupSkipFirstRun(bool v) { startupSkipFirstRun_ = v; }
  bool debugOverlayVisible() const { return debugOverlayVisible_; }
  void setDebugOverlayVisible(bool v) { debugOverlayVisible_ = v; }

  // AI assistant (OWzx-only, docs/ai-control.md)
  QObject *vibe3D() const;
  QObject *localAi() const;
  QObject *aiViewModel() const;
  QObject *mcpConfirmation() const { return aiRegistry_ ? aiRegistry_->externalConfirmation() : nullptr; }
  QObject *cadParametricService() const;
  bool aiControlActive() const { return aiControlActive_; }
  bool webEngineEnabled() const;
  /// Debug seam gate (OWZX_ALLOW_MOCK_BACKEND, see MockBackendGate.h).
  bool mockBackendAllowed() const;
  /// (Re)applies the AI preferences: configures/starts the in-process native
  /// AI agent runtime and optional loopback MCP server.
  void applyAiSettings();
  // ── OWzx::AppToolUiProvider (drives the registry's UI tools) ─────────────
  bool switchPage(int position) override;
  bool toggleSidebar() override;
  void ensureEngine(const QString &engine, std::function<void(const QString &)> done) override;
  bool openVibeEditor(const QString &mode, const QString &prompt) override;
  int currentPage() const;  // also implements AppToolUiProvider::currentPage
  // WYSIWYG provider extensions (P3/P5) — forward to the existing
  // topbar/dialog entry points so AI tools share the UI's exact flows.
  // systemInfo()/notificationStack()/dismissNotificationById() already exist
  // below with matching signatures and override the interface implicitly.
  void newProject(ProjectDone done, OWzx::ToolCallGuard guard) override;
  void openProject(const QString &path, ProjectDone done, OWzx::ToolCallGuard guard) override;
  void openGcodePreview(const QString &path, ProjectDone done, OWzx::ToolCallGuard guard) override;
  void saveProject(const QString &path, ProjectDone done, OWzx::ToolCallGuard guard) override;
  Q_INVOKABLE bool claimProjectTool(const QString &id, QObject *owner);
  Q_INVOKABLE bool projectToolAuthorized(const QString &id) const;
  Q_INVOKABLE void resolveProjectTool(const QString &id, bool approved);
  Q_INVOKABLE bool saveBeforeProjectTool(const QString &id, const QString &filePath);
  bool importConfigs(const QString &path) override { return topbarImportConfigs(path); }
  void checkUpdates() override;
  // The tool promises an import onto the current plate. It cannot open a
  // different document through the library's GUI-only project path.
  bool importDownloadedModel(const QString &path) override { return importGeometry(path); }
  QString qtVersion() const { return QString::fromLatin1(qVersion()); }
  QString appVersion() const;
  // Phase 51: shell action gates (forward to EditorViewModel/PreviewViewModel)
  bool canImport() const;
  bool canSlice() const;
  bool isSlicing() const;
  bool canExport() const;
  bool canSave() const;
  bool canUndo() const;
  bool canRedo() const;
  bool isBusy() const;
  /// U4: see the guiBusy Q_PROPERTY. True while any long-operation family is
  /// in flight or a busy-work scope is open.
  bool guiBusy() const;
  /// U4: open a busy-work scope (reference counted). The application busy
  /// cursor is applied while at least one scope is open OR the state-driven
  /// long-operation families report activity. QML-side entry point for
  /// shell operations. Asynchronous calls close the scope on completion.
  Q_INVOKABLE void beginBusyWork();
  /// U4: close one busy-work scope opened by beginBusyWork(). Degenerate
  /// calls (no open scope) are a no-op, so a finally-clause cannot underflow.
  Q_INVOKABLE void endBusyWork();
  QString exportActionLabel() const;
  QString exportActionHint() const;
  QString saveActionLabel() const;
  QString saveActionHint() const;
  /// Set current Plater canvas mode and emit currentViewModeChanged.
  void setCurrentViewMode(int mode);
  /// S6: "dark" | "light" projection of the shared ThemeState (see the
  /// qmlTheme Q_PROPERTY).
  QString qmlTheme() const;
  /// S6: the active ThemeTokens palette as a name->QColor map (see the
  /// themeTokens Q_PROPERTY). Rebuilt per theme flip.
  QVariantMap themeTokens() const;
  QString displayProjectTitle() const;

  Q_INVOKABLE void setCurrentPage(int page);
  /// Request a top-level tab change.
  /// Emits tabSelectRequested before updating currentPage.
  /// Invalid tab positions are rejected with a warning.
  Q_INVOKABLE void requestSelectTab(int position);
  /// GAP-6: File > Open G-code (upstream Plater::load_gcode,
  /// Plater.cpp:10037-10058): an externally sliced .gcode opens as a NEW
  /// project in a preview-only context -- the workspace is cleared and the
  /// Preview page consumes the file through PreviewViewModel's parser.
  /// Returns true when accepted. The old project stays intact until the
  /// asynchronous read succeeds and the input and project are revalidated.
  Q_INVOKABLE bool openExternalGcode(const QString &filePath);
  /// Request a Plater canvas view-mode change.
  /// Emits viewModeChangeRequested before updating currentViewMode.
  Q_INVOKABLE void requestChangeViewMode(int mode);
  /// S6: the single QML entry point for theme changes (Theme.setTheme and
  /// the topbar/palette toggles all land here). Validates "dark"/"light",
  /// persists the single storage key ("themeIndex" — the same key
  /// SettingsViewModel owns; the former parallel "ui/theme" key is retired),
  /// and lets the one dispatch point run: setThemeIndex -> themeIndexChanged
  /// -> applyTheme -> ThemeState + themeChanged.
  Q_INVOKABLE void requestTheme(const QString &name);
  // Phase 4: dockable sidebar state aligns with upstream collapsed sidebar behavior.
  Q_INVOKABLE void requestToggleSidebar();           ///< Toggle sidebar collapsed state.
  /// GAP-7/AU-dirty: remember-the-choice persistence for the dirty-project
  /// guard (upstream Plater::close_with_confirm stores "save_project_choise"
  /// yes/no in app config). Tri-state: 0 = ask every time, 1 = always save
  /// first, 2 = always discard. The legacy bool key migrates to 2.
  Q_INVOKABLE int dirtyProjectChoice() const;
  Q_INVOKABLE void setDirtyProjectChoice(int choice);
  /// Preset-guard choice: 0 ask, 1 keep, 2 discard, 3 open the save dialog.
  Q_INVOKABLE int presetGuardChoice() const;
  Q_INVOKABLE void setPresetGuardChoice(int choice);
  Q_INVOKABLE bool dirtyProjectDiscardRemembered() const;
  Q_INVOKABLE void setDirtyProjectDiscardRemembered(bool remembered);
  Q_INVOKABLE void requestSetSidebarCollapsed(bool c);  ///< Set persisted sidebar collapsed state.
  Q_INVOKABLE void requestSetSidebarWidth(int w);       ///< Set persisted sidebar width clamped to [min,max].
  Q_INVOKABLE void requestSetSidebarDockArea(int area); ///< Set persisted sidebar dock area.
  /// Restore the default window/sidebar layout used by a fresh application.
  Q_INVOKABLE void resetWindowLayout();
  /// U1 severity contract: severity is a NotificationLevel (see the enum
  /// above). QML callers MUST pass the Backend.noti* aliases (notiInfo,
  /// notiSuccess, notiWarning, notiError, notiSeriousWarning), never bare
  /// integers. Failure paths MUST NOT pass NotiSuccess(1) — severity 1 renders
  /// a green success toast (ErrorToast.qml); ErrorBanner.qml gates on
  /// NotiWarning(2) (lastErrorSeverity === Backend.notiWarning). Hard failures
  /// post NotiError; retryable/transient blocks post NotiWarning; successes
  /// post NotiSuccess.
  Q_INVOKABLE void postError(const QString &message, int severity = NotiInfo);
  Q_INVOKABLE void postNotification(const QString &message, const QString &title = {}, int severity = NotiInfo);
  /// U11: 中止在途的 send-print FTP 上传（PrintDialog 发送页取消按钮）。
  /// 无在途任务时 no-op；取消终态经 printSendFinished(false, "") 通知，
  /// 失败终态经 printSendFinished(false, reason) —— 空错误串即用户取消，
  /// 对话据此回 prepare 页而不弹失败面板。
  Q_INVOKABLE void cancelPrintSend();
  bool printSendUploadActive() const { return m_printSendUploadActive; }
  int printSendUploadProgress() const { return m_printSendUploadProgress; }
  Q_INVOKABLE void clearError();
  Q_INVOKABLE void dismissNotification();
  /// Phase 240 (NOTI-01): dismiss one stacked notification by its id (the
  /// QML toast delegates call this from their per-entry close button /
  /// auto-dismiss timer). Upstream equivalent: PopNotification::close().
  Q_INVOKABLE void dismissNotificationById(int id);
  Q_INVOKABLE void confirmNotificationById(int id);
  Q_INVOKABLE void cancelNotificationById(int id);
  /// U3: the progress-notification cancel button (upstream
  /// SlicingProgressNotification::on_cancel_button,
  /// SlicingProgressNotification.cpp:161-170, wired to
  /// background_process.stop() at Plater.cpp:13599-13606). Dispatches by
  /// entry type to the owning service's cancel -- NotiTypeSlicingProgress
  /// -> SliceService::cancelSlice, NotiTypeExportOngoing ->
  /// SliceService::cancelExport, NotiTypeProgressBar (3MF import) ->
  /// ProjectService::cancelLoad -- then flips the entry to its
  /// "cancelling" feedback text; the service worker reports the terminal
  /// state through its own signal, which retires the entry. A stale entry
  /// (service already idle) is dismissed outright, mirroring upstream's
  /// callback-false -> SP_NO_SLICING transition.
  Q_INVOKABLE void cancelNotificationAction(int id);
  /// Upstream render_hypertext (NotificationManager.cpp:734-753): clicking a
  /// notification's trailing hypertext runs its callback and closes the pop.
  /// The Qt mock has no navigation targets, so activation acknowledges and
  /// closes exactly the clicked entry.
  Q_INVOKABLE void activateNotificationHypertext(int id);

  /// Convenience notification helpers aligned with upstream NotificationManager.
  Q_INVOKABLE void postSlicingProgress(int percent, const QString &stage = {});
  Q_INVOKABLE void postSlicingComplete(); ///< Post slicing-complete notification.
  Q_INVOKABLE void postExportFinished(const QString &filePath);
  Q_INVOKABLE void postExportOngoing(const QString &stage = {});
  /// U3: 3MF import progress toast (upstream ProgressBarNotification,
  /// NotificationManager.hpp:107 "Progress bar with cancel button"). Fed
  /// from ProjectService::loadProgressUpdated -- before U3 the load
  /// worker emitted progress only into EditorViewModel::statusText, which
  /// the removed StatusBar used to render, so large imports looked like a
  /// frozen GUI. Dedup-updates the live NotiTypeProgressBar entry.
  Q_INVOKABLE void postImportProgress(int percent, const QString &stage = {});
  Q_INVOKABLE void postPlaterWarning(const QString &message);
  Q_INVOKABLE void postPlaterError(const QString &message);
  Q_INVOKABLE void postValidateError(const QString &message);
  Q_INVOKABLE void postValidateWarning(const QString &message, const QString &source = {});
  Q_INVOKABLE void postArrangeOngoing(int percent);

  /// Post a hint notification aligned with upstream DidYouKnowHint behavior.
  Q_INVOKABLE void postHint();
  Q_INVOKABLE void nextHint();
  Q_INVOKABLE void prevHint();
  /// Phase 241 (PAGE-01): advance the hint cursor WITHOUT posting a
  /// notification — the HomePage Daily Tips card drives the same hint
  /// database (hints.json, upstream DailyTips/MarkdownTip) through this
  /// entry point. Emits dailyTipChanged.
  Q_INVOKABLE void showDailyTip();
  Q_INVOKABLE int hintCount() const;
  Q_INVOKABLE int currentHintIndex() const;
  Q_INVOKABLE QString currentHintText() const;
  Q_INVOKABLE QString currentHintHypertext() const;
  Q_INVOKABLE QString currentHintFollowText() const;
  /// Show the current hint documentation link.
  Q_INVOKABLE bool openHintDocumentation() const;
  /// Upstream-aligned QML API.
  Q_INVOKABLE bool currentHintHasDocumentationLink() const;

  /// Phase 241 (PAGE-04): apply the persisted startup-page preference
  /// (showHomePage + defaultPage, upstream app_config "show_home_page" /
  /// "default_page") to currentPage. Called once from main_qml.cpp after
  /// BackendContext construction, before QML loads.
  Q_INVOKABLE void applyStartupPagePreference();
  /// Phase 241 (PAGE-04): write one project backup into the app-data backup
  /// directory (upstream backup_switch "Auto-Backup ... for restoring from
  /// the occasional crash", Preferences.cpp:1179 — OWzx delta: periodic
  /// save-on-change backup at minute granularity instead of the upstream
  /// seconds-level crash timer). Returns the backup file path, or an empty
  /// string when there is nothing to back up / the save failed.
  Q_INVOKABLE QString triggerProjectBackup();

  /// Open the Preferences modal dialog (upstream hosts Preferences as a
  /// menu-opened dialog, not a workflow tab). Replaces the former H3
  /// openSettings() page navigation, removed with the page in 2026-10-19.
  Q_INVOKABLE void showPreferencesDialog();
  // Phase 52 PREPSB-02: forward sidebar settings request (interim no-op log;
  // Phase 56 wires the independent dialog). category: "printer"/"filament"/"process".
  Q_INVOKABLE void forwardSettingsRequest(const QString &category);
  /// Upstream-aligned QML API.
  Q_INVOKABLE void showConfigWizard();
  /// Pack sanitized startup diagnostics, crash logs/dumps and a generated
  /// system_summary.txt into destZipPath (returns true on success).
  Q_INVOKABLE bool exportDiagnosticLogs(const QString &destZipPath);
  /// Request a QML-owned dialog or workflow surface.
  Q_INVOKABLE void showBedShapeDialog();
  /// Request a QML-owned dialog or workflow surface.
  Q_INVOKABLE void showEditGCodeDialog(const QString &key = {}, const QString &value = {});
  /// Request a QML-owned dialog or workflow surface.
  Q_INVOKABLE void showAMSSettingsDialog();
  /// Request a QML-owned dialog or workflow surface.
  Q_INVOKABLE void showFirmwareDialog();
  /// Upstream-aligned QML API.
  Q_INVOKABLE void showWipeTowerDialog();
  /// Request a QML-owned dialog or workflow surface.
  Q_INVOKABLE void showPrintHostDialog();
  /// Open the plugin manager dialog (Phase 202: backed by pluginService_).
  Q_INVOKABLE void showPluginManagerDialog();
  /// Show lite-mode dialog placeholder until QML implements EnableLiteModeDialog.
  Q_INVOKABLE void showEnableLiteModeDialog();
  /// Phase 236 (DLG-01): request the Export Preset Bundle dialog
  /// (File > Export Preset Bundle, upstream ExportPresetBundleDialog).
  Q_INVOKABLE void showExportPresetBundleDialog();
  /// Phase 236 (DLG-03): request the system information dialog
  /// (Help menu, upstream SysInfoDialog).
  Q_INVOKABLE void showSysInfoDialog();
  /// Phase 236 (DLG-03): runtime environment dump for SysInfoDialog —
  /// compile-time constants, graphics API / surface format / GL strings
  /// (when a context is current), and key configuration paths.
  Q_INVOKABLE QVariantMap systemInfo() const;
  bool configWizardCompleted() const;
  void setConfigWizardCompleted(bool completed);
  /// U04: persisted G-code preview lite-mode flag (QSettings key
  /// "gcode_preview_lite_mode"; consumed by EnableLiteModeDialog).
  bool gcodePreviewLiteMode() const;
  void setGcodePreviewLiteMode(bool enabled);
  Q_INVOKABLE bool topbarNewProject();
  /// Preset guard for new-project (pin check_and_keep_current_preset_changes):
  /// returns "none" | "keep" applied | "discard" applied | "save" handled.
  /// keep=true keeps edits; discard reverts all tiers; save persists tiers.
  Q_INVOKABLE QString applyNewProjectPresetChoice(const QString &choice,
                                                 const QVariantMap &keysByTier = {});
  /// A replacement must explicitly target the selected writable user preset.
  Q_INVOKABLE QString applyNewProjectPresetSaveAsSelected(const QVariantMap &namesByTier,
                                                         const QVariantMap &keysByTier,
                                                         const QStringList &overwriteTiers = {});
  Q_INVOKABLE QStringList modifiedPresetTiers() const;
  Q_INVOKABLE bool presetsModified() const;
  /// Local path of a dialog pick -- the one QML-facing URL decoder. QML
  /// `url` values expose no toLocalFile(), and decoding in QML (regex,
  /// substring) is fragile and platform-dependent. A file url is decoded
  /// with QUrl::toLocalFile() (CJK, spaces and '%' intact on every
  /// platform); a url that is not a file is handed back as its string.
  Q_INVOKABLE QString urlToLocalPath(const QUrl &url) const;
  /// Start file panels inside the acceptance profile when isolation is enabled.
  Q_INVOKABLE void applyIsolatedDialogFolder(QObject *dialog) const;
  Q_INVOKABLE bool requestDesktopFile(const QString &filePath);
  Q_INVOKABLE bool topbarOpenProject(const QString &filePath);
  Q_INVOKABLE bool topbarImportModel(const QString &filePath);
  Q_INVOKABLE bool importGeometry(const QString &filePath);
  /// Phase 237 (VIEW-02): Import Configs entry (upstream MainFrame::
  /// load_config_file, MainFrame.cpp:3204-3247). Loads a .json preset bundle
  /// through PresetService::importBundle and posts an import-result
  /// notification. Returns true when at least one preset was imported.
  Q_INVOKABLE bool topbarImportConfigs(const QString &filePath);
  Q_INVOKABLE void beginPresetImport(const QVariantList &urls);
  Q_INVOKABLE void resolvePresetImport(const QString &decision);
  Q_INVOKABLE quint64 presetsFingerprintOf() const;
  Q_INVOKABLE bool topbarSaveProject();
  Q_INVOKABLE bool topbarSaveProjectAs(const QString &filePath);
  Q_INVOKABLE bool topbarExportModel(const QString &filePath);
  Q_INVOKABLE int beginLatency(const QString &operation, const QString &detail = QString());
  Q_INVOKABLE void endLatency(int token);
  Q_INVOKABLE void recordLatency(const QString &operation, int elapsedMs, const QString &detail = QString());
  Q_INVOKABLE void resetLatency();

  // ── Dead-control elimination: real behaviors for the former placeholder
  // menu items / buttons (upstream MainFrame help menu + NetworkTestDialog +
  // PrintHostDialog test). ──
  /// Upstream Help > Check for Update (MainFrame.cpp:2950-2953,
  /// check_new_version_sf(true, 1)) and the startup probe
  /// (GUI_App.cpp:1145-1152, check_new_version_sf()): both entries drive the
  /// shared OWzx::UpdateCheckService release query; the composed result
  /// posts a notification and emits updateCheckFinished.
  Q_INVOKABLE void checkForUpdates();
  void scheduleStartupUpdateCheck();
  /// True while the shared release query is in flight (drives busy state on
  /// the Help item and the Preferences "check now" button).
  Q_PROPERTY(bool updateCheckRunning READ updateCheckRunning NOTIFY updateCheckRunningChanged)
  bool updateCheckRunning() const;
  /// Upstream Help > Show Configuration Folder (MainFrame.cpp:2146,
  /// desktop_open_datadir_folder): opens the writable AppData folder.
  Q_INVOKABLE bool openConfigFolder();
  /// Upstream NetworkTestDialog connectivity probe: DNS resolve + HTTPS GET
  /// latency. Emits networkTestFinished.
  Q_INVOKABLE void runNetworkTest();
  /// 5.2 Print Host batch B: upstream PrintHost::test routed by host type.
  /// Implemented hosts (OctoPrint / Repetier / Obico) run the real per-host
  /// validation through the async core clients; an unimplemented host type
  /// reports an honest not-implemented failure (never a fake validation).
  /// Emits printHostTestFinished(ok, message) with the upstream
  /// get_test_ok_msg / get_test_failed_msg text.
  Q_INVOKABLE void testPrintHost(const QString &hostType, const QString &hostUrl,
                                 const QString &apiKey = {},
                                 const QString &user = {},
                                 const QString &password = {},
                                 const QString &caFile = {});
  /// WP10 / 5.2 batch B: refresh the `printhost_port` printer roster. The
  /// injected provider (test hook) wins; otherwise the real host client
  /// answers (Repetier printer/list slugs, Obico "name [id]" rows) and the
  /// result is normalized per upstream Choice::set_values. The former
  /// local-device roster mock is retired (the batch B anti-revival lock
  /// enforces that). Emits printHostPrintersRefreshed(list, error).
  Q_INVOKABLE void refreshPrintHostPrinters(const QString &hostType, const QString &hostUrl,
                                            const QString &apiKey = {},
                                            const QString &user = {},
                                            const QString &password = {},
                                            const QString &caFile = {});
  /// Test / future-host injection point: replace the default roster source.
  void setPrintHostPrinterListProvider(PrintHostPrinterList::Provider provider);
  /// 5.2 batch B: Repetier model groups for the SendToHostDialog dropdown
  /// (upstream PrintHost::get_groups). Emits printHostGroupsFetched.
  Q_INVOKABLE void fetchPrintHostGroups(const QString &hostType, const QString &hostUrl,
                                        const QString &apiKey, const QString &port,
                                        const QString &caFile);
  /// ── 5.2 batch B: the upload queue projection ──
  /// Queue rows for PrintHostQueueDialog (id / progress / status / host /
  /// sizeBytes / filename / error / cancellable).
  Q_PROPERTY(QVariantList printHostJobs READ printHostJobs NOTIFY printHostJobsChanged)
  QVariantList printHostJobs() const;
  /// Enqueue one upload (upstream Plater::send_gcode_legacy -> PrintHostJob
  /// -> PrintHostJobQueue). jobSpec keys: hostType (config string or display
  /// label), hostUrl, apiKey, user, password, caFile, port, sourcePath,
  /// uploadPath, group, postAction (0 none / 1 start print / 4 queue),
  /// plateIndex, use3mf, removeSource, switchToDeviceTab. Returns the job id.
  Q_INVOKABLE int printHostEnqueue(const QVariantMap &jobSpec);
  Q_INVOKABLE void cancelPrintHostJob(int jobId);
  bool hasActivePrintHostJobs() const;
  /// Upstream PrintHostSendDialog recent-prefix memory (AppConfig
  /// "recent/upload_path" -> AppSettingsService).
  Q_INVOKABLE QString recentUploadPathPrefix() const;
  Q_INVOKABLE void setRecentUploadPathPrefix(const QString &prefix);
  /// The "Switch to Device tab after upload." persistence (AppConfig
  /// "open_device_tab_post_upload").
  Q_INVOKABLE bool openDeviceTabPostUpload() const;
  Q_INVOKABLE void setOpenDeviceTabPostUpload(bool enabled);
  /// 5.2 Print Host batch A: read-only projection of the core
  /// PrintHostCapabilities table -- all 17 rows in upstream
  /// Slic3r::PrintHostType order, each {configValue, label, browse, cloud,
  /// login, multiPrinter, canTest, defaultUrl, webuiHidden, caDisabled,
  /// apiKeyHidden, userPasswordSupported, implemented}. The dialog's
  /// hardcoded capability literals moved here (single source of truth).
  Q_INVOKABLE QVariantList printHostCapabilityTable() const;
  /// 5.2 Print Host batch A: the capability map for one host_type config
  /// value (same shape as one table row); an unknown value resolves to the
  /// engine default host type (htOctoPrint).
  Q_INVOKABLE QVariantMap printHostCapabilities(const QString &configValue) const;

  QString lastErrorMessage() const;
  int lastErrorSeverity() const;
  QString lastErrorTitle() const;
  int notiInfo() const;
  int notiSuccess() const;
  int notiWarning() const;
  int notiError() const;
  int notiSeriousWarning() const;
  int pendingNotificationCount() const;
  int currentNotificationProgress() const;
  bool currentNotificationHasProgress() const;
  bool currentNotificationPersistent() const;
  int currentNotificationType() const;
  bool currentNotificationShowExport() const;
  bool currentNotificationShowPreview() const;
  /// Notification state changed.
  Q_INVOKABLE int historyCount() const;
  Q_INVOKABLE int unreadHistoryCount() const;
  /// NOTI-02: drop one history row (upstream every notification owns a close
  /// button, NotificationManager.cpp:861-864 PopNotification::close()).
  Q_INVOKABLE void removeHistoryById(int id);
  QVariantList notificationHistory() const;
  Q_INVOKABLE void clearHistory();
  Q_INVOKABLE void markHistoryRead();
  /// Phase 240 (NOTI-01): the visible notification stack, most important
  /// first (see the notificationStack Q_PROPERTY). Each element is a
  /// QVariantMap: id/message/title/severity/type/persistent/hasProgress/
  /// cancellable/progressValue/repeatCount/showExportButton/
  /// showPreviewButton/hypertext.
  QVariantList notificationStack() const;
  /// Phase 240 (NOTI-01): number of simultaneously visible notifications.
  int visibleNotificationCount() const { return m_activeNotifications.size(); }
  bool notificationsEnabled() const { return m_notificationsEnabled; }
  void setNotificationsEnabled(bool v);
  bool hintsEnabled() const { return m_hintsEnabled; }
  Q_INVOKABLE void setHintsEnabled(bool v);
  // Crash recovery (AutoSaveService): pending recovery from a prior
  // unclean exit.
  Q_INVOKABLE bool hasPendingRecovery() const;
  Q_INVOKABLE QVariant recoveryProjectSummary() const;
  Q_INVOKABLE void restorePendingRecovery();
  Q_INVOKABLE void discardPendingRecovery();
  int autoDismissSec() const { return m_autoDismissSec; }
  void setAutoDismissSec(int sec);
  bool showProgressNotifications() const { return m_showProgressNotifications; }
  void setShowProgressNotifications(bool v);
  QString latencyBrief() const;
  QString lastLatencyOperation() const;
  int lastLatencyMs() const;

signals:
  void presetImportConflict(const QString &name);
  void presetImportFinished(int count);
  void desktopDocumentRequested(const QString &path, bool gcode);
  /// Crash recovery available (pending recovery detected at startup).
  void crashRecoveryAvailable();
  /// GAP-7: emitted when the remembered dirty-guard choice flips.
  void dirtyProjectDiscardRememberedChanged();
  /// AU-dirty: terminal outcome of the async project save (forwarded from
  /// ProjectService::saveFinished) so the QML guard flow can continue the
  /// pending close/new/open action on success and abort on failure.
  void projectSaveFinished(bool success, const QString &filePath, const QString &error);
  void projectImportChoiceRequested(const QString &path);
  void projectToolRequested(const QString &id, const QString &action, const QString &path, bool replace);
  /// AU-grouping: multi-file import awaits the grouping decision in QML
  /// (upstream ask_multi). Emitted instead of importing directly.
  void importGroupingRequested(const QStringList &filePaths);

  void currentPageChanged();
  /// Phase 51 SHELL-03: bulk shell-state refresh signal for action gates + labels.
  void stateChanged();
  /// Phase 241 (PAGE-01): the hint cursor moved (showDailyTip / nextHint /
  /// prevHint). The HomePage Daily Tips card rebinds on this signal.
  void dailyTipChanged();
  /// Emitted when a tab selection is requested.
  /// Current Plater view mode derived from page and canvas state.
  void tabSelectRequested(int position);
  /// Upstream-aligned QML API.
  void viewModeChangeRequested(int mode);
  /// Emitted when the Plater view mode changes.
  void currentViewModeChanged();
  // Phase 4: dockable sidebar state changed.
  void sidebarCollapsedChanged();
  void sidebarWidthChanged();
  void sidebarDockAreaChanged();
  void errorChanged();
  void latencyChanged();
  void themeChanged();
  void languageChanged();
  void displayProjectTitleChanged();
  void historyChanged();
  void settingsChanged();
  void configWizardCompletedChanged();
  /// U04: the persisted lite-mode flag flipped (EnableLiteModeDialog).
  void gcodePreviewLiteModeChanged();
  void showConfigWizardRequested();
  /// Phase 52 PREPSB-02 + Phase 56: request to open an independent
  /// settings dialog for a category ("printer" / "filament" / "process").
  /// BackendContext::forwardSettingsRequest() calls setActivePresetTier(category)
  /// FIRST, then emits this signal. QML side connects to show the dialog.
  void settingsRequested(const QString &category);
  void showBedShapeDialogRequested();
  /// feature/cloud-model-library (M4): a cloud model download started —
  /// main.qml opens the progress dialog (upstream CloudDownloadProgressDialog
  /// per-download-modal parity).
  void showCloudDownloadDialogRequested();
  /// LAN 收尾#4：设备文件列表就绪（桥自设备服务 deviceFilesReady）。
  void lanDeviceFilesReady(const QVariantList &files);
  void showEditGCodeDialogRequested(const QString &key, const QString &value);
  void showAMSSettingsDialogRequested();
  void showPreferencesDialogRequested();
  void showFirmwareDialogRequested();
  void showWipeTowerDialogRequested();
  void showPrintHostDialogRequested();
  void showPluginManagerDialogRequested();
  void showEnableLiteModeDialogRequested();
  /// Phase 236 (DLG-01): open the Export Preset Bundle dialog.
  void showExportPresetBundleDialogRequested();
  /// Phase 236 (DLG-03): open the system information dialog.
  void showSysInfoDialogRequested();
  /// Phase 236 (DLG-03): objects landed outside the bed after a load/drop —
  /// open the RecenterDialog (upstream outside-bed prompt).
  void recenterPromptRequested();
  /// Phase 237 (VIEW-04): a freshly imported object tripped the upstream
  /// saved-unit heuristic — the shell opens the unit-conversion confirm.
  /// unitHint: 1 = meters (x1000), 2 = imperial (x25.4).
  void unitConversionPromptRequested(int objectIndex, int unitHint, const QString &objectName);
  void exportGCodeRequested();
  /// Dead-control elimination: result of checkForUpdates (GitHub latest
  /// release vs the running version). ok=false carries the failure reason.
  void updateCheckFinished(bool ok, bool updateAvailable, const QString &message);
  /// Dead-control elimination: NetworkTestDialog probe result.
  void networkTestFinished(bool dnsOk, bool online, int latencyMs, const QString &detail);
  /// Dead-control elimination: PrintHostDialog connection test result.
  void printHostTestFinished(bool ok, const QString &detail);
  // 5.2 batch B: queue / roster / groups signal surface.
  void printHostJobEnqueued(int id, const QString &filename, const QString &host,
                            qint64 sizeBytes);
  void printHostJobProgress(int id, int percent);
  void printHostJobCancelled(int id);
  void printHostJobFailed(int id, const QString &message);
  void printHostJobFinished(int id, bool switchToDeviceTab);
  void printHostJobsChanged();
  void printHostGroupsFetched(QStringList groups, QString error);
  /// WP10: the printhost_port roster refresh finished. `printers` carries
  /// the normalized candidates (leading "" when non-empty); `error` is
  /// empty on success, otherwise the provider failure text and `printers`
  /// stays empty (the existing candidates must not be overwritten).
  void printHostPrintersRefreshed(const QStringList &printers, const QString &error);
  void updateCheckRunningChanged();
  // U11: send-print（FTP+MQTT）桥接信号。
  /// printSendUploadActive / printSendUploadProgress 任一变化。
  void printSendUploadChanged();
  /// 真发送终态：success=true 打印机已接受任务；success=false 且 error 非空
  /// = 失败（error 为可读原因，toast 已由服务信号桥发布）；success=false 且
  /// error 为空 = 用户取消在途上传。
  void printSendFinished(bool success, const QString &error);

private:
  /// Crash-recovery (AutoSaveService) construction: periodic async snapshot,
  /// pending-recovery detection, clean-exit cleanup. Implemented in
  /// BackendRecoveryDiagnostics.cpp.
  void initCrashRecovery();
  /// Release update check wiring: the shared OWzx::UpdateCheckService, the
  /// channel provider from the settings VM, result composition, and the
  /// startup probe gated by the startup check switch. Implemented in
  /// BackendContextUpdate.cpp.
  void initUpdateChecks();
  bool resetWorkspaceForNewProject(bool showEditor);
  bool projectCommandReady() const;
  bool openProjectDocument(const QString &filePath, const AutoSaveService::RestoreDone &recoveryDone,
                           ProjectDone done = {}, OWzx::ToolCallGuard guard = {});
  enum class SaveMode { Current, SaveAs, Create, Replace };
  bool dispatchProjectSave(const QString &path, SaveMode mode, ProjectDone done = {},
                           OWzx::ToolCallGuard guard = {});
  bool openGuardedGcode(const QString &filePath, OWzx::ToolCallGuard authorized,
                        ProjectDone done = {});
  void requestProjectTool(const QString &action, const QString &path, ProjectDone done,
                          OWzx::ToolCallGuard guard);
  struct PendingProjectTool {
    QString id;
    QString action;
    QString path;
    bool replace;
    ProjectDone done;
    OWzx::ToolCallGuard authorized;
    QMetaObject::Connection owner;
  };
  std::unique_ptr<PendingProjectTool> pendingProjectTool_;
  bool changingProject_ = false;
  ProjectDone pendingSaveDone_;
  void prepareProjectPresetSnapshot();
  /// WP10: the printhost_port roster source (see refreshPrintHostPrinters).
  /// Empty = the default local-device-roster mock.
  PrintHostPrinterList::Provider m_printHostPrinterListProvider;
  // 5.2 batch B: the upload queue (owned; the NAM lives inside) -- full
  // type via core/services/PrintHost/PrintHostUploadQueue.h.
  std::unique_ptr<OWzx::PrintHostUploadQueue> m_printHostUploadQueue;
  /// Lazy queue construction + one-time signal forwarding.
  OWzx::PrintHostUploadQueue *printHostQueue();
  /// U4: the busy-cursor manager. guiBusyNow() recomputes the aggregate; when
  /// it flips, updateGuiBusyCursor() applies (or removes) exactly one
  /// QGuiApplication override cursor at this single point. No other code in
  /// the codebase touches the override cursor.
  //@{
  bool guiBusyNow() const;
  void updateGuiBusyCursor();
  bool guiBusyActive_ = false; ///< Override cursor currently applied.
  int busyWorkDepth_ = 0;      ///< Open beginBusyWork() scopes.
  //@}
  /// Shared async helper state for the host / network probes (the update
  /// check runs through OWzx::UpdateCheckService with its own manager).
  QNetworkAccessManager *probeNam_ = nullptr;
  QNetworkAccessManager *probeNam();
  int networkTestGen_ = 0;
  /// The single real release query shared by the startup probe, Help menu,
  /// Preferences "check now" and the AI tools (owned).
  OWzx::UpdateCheckService *updateCheckService_ = nullptr;
  CalibrationService *calibrationService_ = nullptr;
  SliceService *sliceService_ = nullptr;
  void advancePresetImport();
  void finishPresetImport(int count);
  bool presetImportActive_ = false;
  std::shared_ptr<OWzx::PresetImport> presetImport_;
  QStringList presetConflicts_;
  QString awaitingPreset_;
  QSet<QString> approvedPresetNames_;
  QString importLabel_;
  PresetService *presetService_ = nullptr;
  /// feature/lan-printers L2：Device/Backend 装配开关
  /// （"mock"=调试缝，仅 OWZX_ALLOW_MOCK_BACKEND 时可选 | "moonraker"=局域网
  /// 真打印机，生产默认），照抄 Cloud/Backend 先例。
  IDeviceDataPlane *deviceService_ = nullptr;
  int m_lastNozzleCount = 0;  ///< P6: grow-only slot rider fires on nozzle-count changes
  /// 生产默认与装配点一致（moonraker）；调试缝下可被遗留持久化值切到
  /// "mock"（见 MockBackendGate.h）。
  QString deviceBackendKind_ = QStringLiteral("moonraker");
  // U11: send-print（FTP+MQTT）桥接状态——printSendUpload* 属性的存储。
  bool m_printSendUploadActive = false;
  int m_printSendUploadProgress = 0;
  ProjectService *projectService_ = nullptr;
  NetworkService *networkService_ = nullptr;
  /// Upstream-aligned QML API.
  CameraService *cameraService_ = nullptr;
  /// X1: 云数据面成员（此前为构造函数局部变量；入成员以支撑接口访问器）。
  /// feature/cloud-model-library (M2): holds CloudServiceMock (debug seam
  /// only) or CrealityCloudService (production default) per the
  /// Cloud/Backend settings toggle + MockBackendGate.
  class ICloudDataPlane *cloudService_ = nullptr;
  QString cloudBackendKind_ = QStringLiteral("creality");
  class CrealityAuthService *crealityAuthService_ = nullptr;
  class ModelLibraryBridge *modelLibraryBridge_ = nullptr;
  class ModelDownloadService *modelDownloadService_ = nullptr;
  /// v2.8 W3: application-level persisted settings, including bed size.
  AppSettingsService *appSettings_ = nullptr;
  /// Phase 202 (v5.6 Plugin Manager UI Real Backend): plugin registry +
  /// persisted install/enable state. Mock data; installPlugin is a state flip.
  PluginService *pluginService_ = nullptr;

  // AI assistant (OWzx-only, docs/ai-control.md)
  /// CadParametricService: build123d/OpenCASCADE parametric CAD backend.
  OWzx::CadParametricService *cadParametricService_ = nullptr;
  /// AppToolRegistry: whole-app tool surface over the VMs/services above.
  void initAiServices();
  OWzx::AppToolRegistry *aiRegistry_ = nullptr;
  /// Loopback MCP server exposing the registry for external MCP clients.
  OWzx::McpHttpServer *aiMcp_ = nullptr;
  /// Pure C++ in-process AI agent runtime (HTTP/2 SSE + direct tool dispatch).
  OWzx::NativeAiAgentRuntime *aiRuntime_ = nullptr;
  // The photo-troubleshoot backend is owned by AiViewModel (created there
  // and mirrored by applyAiSettings) — no member here anymore.
  OWzx::Vibe3DViewModel *vibe3D_ = nullptr;
  OWzx::LocalAiViewModel *localAi_ = nullptr;
  AiViewModel *aiViewModel_ = nullptr;
  bool aiControlActive_ = false;


  OWzx::SceneRenderStore *sceneRenderStore_ = nullptr;
  OWzx::NotificationViewModel *notificationViewModel_ = nullptr;
  OWzx::ThemeViewModel *themeViewModel_ = nullptr;
  EditorViewModel *editorViewModel_ = nullptr;
  PreviewViewModel *previewViewModel_ = nullptr;
  MonitorViewModel *monitorViewModel_ = nullptr;
  ConfigViewModel *configViewModel_ = nullptr;
  HomeViewModel *homeViewModel_ = nullptr;
  SettingsViewModel *settingsViewModel_ = nullptr;
  ProjectViewModel *projectViewModel_ = nullptr;
  // AU-dirty review: fingerprints captured at async-save dispatch; applied
  // as the saved baseline only on saveFinished success.
  quint64 m_pendingSaveModelFingerprint = 0;
  quint64 m_pendingSavePresetsFingerprint = 0;
  bool m_hasPendingSaveBaseline = false;
  CalibrationViewModel *calibrationViewModel_ = nullptr;
  MultiMachineViewModel *multiMachineViewModel_ = nullptr;
  AmsMaterialsViewModel *amsMaterialsViewModel_ = nullptr;
  // Crash recovery (AutoSaveService): pending recovery from a prior
  // unclean exit.
  AutoSaveService *autoSaveService_ = nullptr;

  bool visualCompareMode_ = false;
  // S8: former root context properties (fixed before QML engine load).
  bool startupSkipFirstRun_ = false;
  bool debugOverlayVisible_ = false;
  int currentPage_ = 1;
  /// Phase 3: current Plater view mode. Default is View3D.
  ViewMode currentViewMode_ = ViewMode::View3D;
  // Phase 4: dockable sidebar state is loaded from QSettings and saved by setters.
  // Phase 164 (SW-01, v5.2): bumped version + unbroken the 7-layer 392px lock —
  // min/max are now real bounds (was min==max==392, which made the
  // DockableSidebar drag handle a visible no-op per Panels-UI-REVIEW). Default
  // [300, 520]. R8 (docs/ui-reference/restoration-map.md): the default is
  // restored to 392 -- the upstream-measured sidebar width (392px incl. the
  // 18px scrollbar gutter, sampled from upstream_prepare.png). Version 5
  // migrates persisted pre-R8 widths to the new default once.
  static constexpr int kSidebarSettingsVersion = 5; ///< Width persistence contract version.
  static constexpr int kSidebarMinWidth = 300;
  static constexpr int kSidebarMaxWidth = 520;
  static constexpr int kSidebarDefaultWidth = 392;
  bool sidebarCollapsed_ = false;
  int m_lastSelectedObjectsInfoCount = 0;  ///< GAP-7 multi-select notification dedupe.
  int sidebarWidth_ = kSidebarDefaultWidth;
  SidebarDockArea sidebarDockArea_ = SidebarDockArea::Left;
  QString lastErrorMessage_;
  QString lastErrorTitle_;
  int lastErrorSeverity_ = -1;

  struct NotificationEntry
  {
    /// Phase 240 (NOTI-01): unique id so a stacked toast delegate can dismiss
    /// exactly its own entry (mirrors upstream NotificationIDProvider ids,
    /// NotificationManager.hpp:302-322).
    int id = 0;
    /// Phase 240 (NOTI-01): duplicate-compression counter. Upstream keeps a
    /// per-type counter on UpdatedItemsInfoNotification (m_types_and_counts,
    /// NotificationManager.hpp:818) and escalates repeated texts by updating
    /// the existing entry instead of pushing a new one (activate_existing,
    /// NotificationManager.cpp:2643-2675). repeatCount >= 2 makes the UI show
    /// an "xN" escalation badge.
    int repeatCount = 1;
    QString message;
    QString title;
    QString validationSource;
    int severity = 0;                 ///< NotificationLevel
    int type = NotiTypeCustom;         ///< NotificationType
    bool persistent = false; ///< Persistent notifications stay visible until dismissed.
    int progressValue = 0; ///< Progress percentage from 0 to 100.
    int progressMin = 0;
    int progressMax = 100;
  bool hasProgress = false; ///< Whether the notification carries progress.
  /// U3: the notification carries an upstream-style cancel button
  /// (SlicingProgressNotification "has cancel button" in SP_PROGRESS,
  /// SlicingProgressNotification.hpp:18; ProgressBarNotification "Progress
  /// bar with cancel button", NotificationManager.hpp:107). Clicking it
  /// routes through cancelNotificationAction() to the owning service's
  /// cancel (SliceService::cancelSlice/cancelExport,
  /// ProjectService::cancelLoad) -- the services always had the flag
  /// paths, this flag is what makes them reachable from QML.
  bool cancellable = false;
  bool requiresConfirm = false; ///< Whether the notification requires confirmation.
    int confirmAction = 0; ///< Confirmation action identifier.
    QDateTime timestamp; ///< Notification creation timestamp.
    /// Upstream-aligned QML API.
    bool showExportButton = false;
    bool showPreviewButton = false;
    /// Trailing clickable link text (upstream NotificationData.hypertext,
    /// rendered by render_hypertext, NotificationManager.cpp:734-753; e.g.
    /// the ValidateError "Jump to [object]/(option)" link pushed at :1997).
    QString hypertext;
    /// Upstream-aligned QML API.
    bool hintHasNext = false;
    bool hintHasPrev = false;
    int hintIndex = -1;
  };
  // Phase 240 (NOTI-01): the visible stack. Upstream keeps every live
  // notification in m_pop_notifications (NotificationManager.hpp:303) and
  // renders them all at once; the previous Qt6 single-slot queue showed only
  // one at a time. Entries beyond kMaxVisibleNotifications park in
  // m_notificationQueue until a slot frees (screen-space bound, same reason
  // upstream clamps the ImGui stack to the canvas height).
  static constexpr int kMaxVisibleNotifications = 6;
  QVector<NotificationEntry> m_activeNotifications;
  int m_nextNotificationId = 1;
  QQueue<NotificationEntry> m_notificationQueue;
  NotificationEntry m_currentNotification; ///< Newest entry (compat view for the legacy single-toast API).
  QVector<NotificationEntry> m_notificationHistory; ///< Dismissed notification history.
  int m_unreadHistoryCount = 0;
  void showNextNotification();
  /// Phase 240 (NOTI-01): single push path for every post* helper. Performs
  /// duplicate compression across visible and queued entries. Queued
  /// updates retain FIFO position. Visible changes and queue size changes
  /// notify errorChanged, while archival notifies historyChanged.
  void pushNotificationEntry(NotificationEntry entry, bool dedupByTypeOnly);
  /// Phase 240 (NOTI-01): upstream NotificationLevel ordering
  /// (NotificationManager.hpp:158-180) projected onto the Qt NotiLevel enum:
  /// progress < hint < regular < printInfo < printInfoShort < important
  /// (persistent) < warning < seriousWarning < error. Higher = more
  /// important = rendered closer to the top of the stack.
  static int notificationImportanceRank(const NotificationEntry &e);
  /// Phase 240 (NOTI-01): sync m_currentNotification + lastError* to the
  /// newest active entry (insertion order, NOT importance order) so the
  /// legacy single-toast getters keep their "last post wins" meaning.
  void syncCurrentNotificationFromStack();
  /// Phase 240 (NOTI-01): move one entry into the history ring (cap 100,
  /// same as before) + unread counter.
  void archiveNotification(const NotificationEntry &entry);
  /// U3: retire visible and queued entries of one notification type
  /// (archived like a manual dismiss before filling a free slot). The terminal
  /// signals of the background services call this for their progress
  /// entries -- sliceFailed/exportFinished/exportFailed/loadFinished --
  /// because a persistent progress toast is otherwise only replaced by the
  /// same-type dedup of postSlicingComplete and would linger forever on
  /// every failure/cancel path.
  void retireNotificationType(int type);
  /// Update the active notification progress value.
  Q_INVOKABLE void updateNotificationProgress(int value);
  /// Confirm the active notification.
  Q_INVOKABLE void confirmCurrentNotification();
  /// Cancel the active notification.
  Q_INVOKABLE void cancelCurrentNotification();

  // Appearance state.
  QTranslator *m_translator = nullptr;
  // S6: the legacy m_bgColor/m_surfaceColor/m_sidebarColor/m_borderColor
  // members (fed by the kThemes table) are gone — the theme truth is the
  // ThemeTokens palette reached through ThemeState (RhiViewport.h); Backend
  // exposes it to QML as the themeTokens map instead of private copies.

  // Notification preferences.
  bool m_notificationsEnabled = true;
  bool m_hintsEnabled = true;
  int m_autoDismissSec = 5; ///< Default auto-dismiss timeout for non-persistent notifications.
  bool m_showProgressNotifications = true; ///< Whether progress notifications are shown.

  /// First-run configuration wizard completion flag.
  bool m_configWizardCompleted = false;
  /// U04: persisted G-code preview lite-mode flag ("gcode_preview_lite_mode").
  bool m_gcodePreviewLiteMode = false;

  /// Hint data exposed to QML notification surfaces.
  QVector<HintData> m_hints;
  int m_currentHintIndex = -1;
  QSet<QString> m_displayedHintIds;
  QTimer *m_hintTimer = nullptr; ///< Timer for periodic hint notifications.
  /// Phase 241 (PAGE-04): periodic project backup timer. Interval follows
  /// settingsViewModel autoSaveInterval (minutes); each tick backs up the
  /// dirty project when autoSave is enabled.
  QTimer *m_backupTimer = nullptr;
  void initHintDatabase();
  QString translatedHint(int index) const;
  void refreshLocalizedNotifications(bool navigating);
  void initFallbackHintDatabase();
  int selectNextHint(bool random = true);

  struct PendingLatency
  {
    QString operation;
    QString detail;
    qint64 startMs = 0;
  };

  struct OpLatencyStats
  {
    int count = 0;
    int totalMs = 0;
    int maxMs = 0;
    int lastMs = 0;
    QVector<int> samples;
  };

  QElapsedTimer m_latencyClock;
  int m_latencyNextToken = 1;
  QHash<int, PendingLatency> m_pendingLatencies;
  QHash<QString, OpLatencyStats> m_latencyStats;
  QString m_lastLatencyOperation;
  int m_lastLatencyMs = 0;

  void pushLatencySample(const QString &operation, int elapsedMs, const QString &detail);
  static int percentile95(const QVector<int> &samples);
  /// S6: the single theme dispatch point. Connected to
  /// SettingsViewModel::themeIndexChanged (the merged chain's only runtime
  /// trigger) and called once from the constructor for the startup sync.
  /// Maps the raw stored index onto the two-value theme axis (<=0 dark,
  /// else light — the former 3-tier kThemes palettes are gone), flips
  /// ThemeState (GL surfaces follow), and emits themeChanged (QML token
  /// bindings re-evaluate). Persists nothing: storage is SettingsViewModel's
  /// "themeIndex" key, written by its own apply path or requestTheme.
  void applyTheme(int idx);
  void applyLanguage(int idx);
  void applyFontSize(int size);
  /// Persists the UI-scale preset to the pre-launch "ui/scaleFactor" key of
  /// the dedicated "OWzx/UI" store — the same key main() maps onto
  /// QT_SCALE_FACTOR before QGuiApplication is constructed (main_qml.cpp),
  /// so the change takes effect at next startup.
  void applyUiScale(int idx);
};
