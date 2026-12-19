#pragma once

// AppToolRegistry — OWzx-only AI control surface (decision record:
// docs/ai-control.md).
//
// Exposes the application's user-visible AND internal operations as
// JSON-schema'd tools so an AI agent (embedded Claude Agent SDK sidecar over
// MCP, or any other MCP client) can drive the whole slicer: scene objects,
// presets/config, slicing, UI navigation, undo/redo.
//
// Design constraints:
//   - Pure C++ layer under src/core/ai; NO qml_gui headers here. UI actions go
//     through the AppToolUiProvider interface, implemented by the composition
//     root (BackendContext). Headless tests pass nullptr and UI tools report
//     unavailable.
//   - All execute() handlers MUST run on the GUI thread (they touch QObject
//     services and models). Transports (MCP server) dispatch accordingly.
//   - Every tool is a thin wrapper over an EXISTING ViewModel/Service API —
//     no parallel business logic.

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

#include "core/services/CadParametricService.h"

class ProjectService;
class SliceService;
class ConfigViewModel;
class EditorViewModel;
class MonitorViewModel;
class PreviewViewModel;
class SettingsViewModel;
class ProjectViewModel;
class CalibrationViewModel;
class HomeViewModel;
class AmsMaterialsViewModel;

namespace OWzx {

/// UI actions the registry cannot reach from src/core. Implemented by the
/// composition root; null in headless tests. Non-UI-provider methods carry
/// default "unavailable" implementations so headless tests can keep using a
/// bare provider (or none) as new WYSIWYG tools land.
class AppToolUiProvider {
 public:
  virtual ~AppToolUiProvider() = default;
  virtual bool switchPage(int position) = 0;
  virtual bool toggleSidebar() = 0;
  virtual int currentPage() const = 0;

  // WYSIWYG extensions (P3/P5) — composition-root actions that live on
  // BackendContext rather than a src/core ViewModel. Default: unavailable.
  virtual bool newProject() { return false; }
  virtual bool openProject(const QString &path) { Q_UNUSED(path); return false; }
  virtual bool importConfigs(const QString &path) { Q_UNUSED(path); return false; }
  virtual QVariantMap systemInfo() const { return {}; }
  virtual void checkUpdates() {}
  virtual QVariantList notificationStack() const { return {}; }
  virtual void dismissNotificationById(int id) { Q_UNUSED(id); }
  virtual bool importDownloadedModel(const QString &path) { Q_UNUSED(path); return false; }

  // Reserved 4-view offscreen RHI capture contract for multimodal VLM
  // geometric self-inspection (isometric / front / top / right). Default
  // returns unavailable honestly in headless / unimplemented hosts.
  virtual CadQuadViewSnapshot captureCadQuadViews(int objectIndex,
                                                    int imageSizePx = 512) {
    Q_UNUSED(imageSizePx);
    CadQuadViewSnapshot snap;
    snap.objectIndex = objectIndex;
    snap.unavailableReason = QStringLiteral(
        "4-view offscreen RHI capture is not wired in this UI/headless context");
    return snap;
  }
};

struct AppToolResult {
  struct ImageAttachment {
    QString label;
    QString base64Png;
  };

  bool ok = true;
  QJsonObject data;
  QString error;
  QList<ImageAttachment> imageAttachments;

  static AppToolResult success(QJsonObject data = {}) {
    AppToolResult r;
    r.data = std::move(data);
    return r;
  }
  static AppToolResult failure(const QString &error) {
    AppToolResult r;
    r.ok = false;
    r.error = error;
    return r;
  }

  QJsonObject toJson() const {
    QJsonObject out = data;
    out.insert(QStringLiteral("ok"), ok);
    if (!ok)
      out.insert(QStringLiteral("error"), error);
    return out;
  }
};

struct AppTool {
  QString name;
  QString description;
  QJsonObject inputSchema;  // JSON Schema "object" describing arguments.
  bool destructive = false; // transport shows a confirmation card first
  std::function<AppToolResult(const QJsonObject &args)> execute;
  /// Optional non-blocking twin of execute(): when set, executeAsync()
  /// prefers it over the synchronous path. Called on the GUI thread; must
  /// invoke `done` exactly once — either synchronously (validation failures)
  /// or later from the GUI thread after its background work completes.
  /// NativeAiAgentRuntime uses this so slow tools (CAD sandbox subprocess)
  /// never freeze the GUI thread; McpHttpServer keeps calling the
  /// synchronous execute() unchanged.
  std::function<void(const QJsonObject &args,
                     std::function<void(AppToolResult)> done)>
      asyncHandler;
};

class AppToolRegistry final {
 public:
  AppToolRegistry(ProjectService *project, SliceService *slice,
                  ConfigViewModel *config, EditorViewModel *editor,
                  AppToolUiProvider *ui = nullptr,
                  MonitorViewModel *monitor = nullptr,
                  PreviewViewModel *preview = nullptr,
                  SettingsViewModel *settings = nullptr,
                  ProjectViewModel *projectVm = nullptr,
                  CalibrationViewModel *calibration = nullptr,
                  HomeViewModel *home = nullptr,
                  AmsMaterialsViewModel *ams = nullptr,
                  CadParametricService *cad = nullptr);
  ~AppToolRegistry();

  /// Liveness anchor for in-flight async tool completions: ~AppToolRegistry
  /// flips it false so a CAD sandbox finishing after the registry died is
  /// dropped instead of touching freed members (the inner completion runs on
  /// the GUI thread via the service hop; the check is ordered before any
  /// member access).
  std::shared_ptr<std::atomic_bool> registryAliveFlag() const { return alive_; }

  /// MCP tools/list payload: [{name, description, inputSchema}].
  QJsonArray toolDefinitions() const;

  /// Runs one tool by name. GUI thread only. Unknown name / bad args -> failure.
  AppToolResult execute(const QString &name, const QJsonObject &args);

  /// Non-blocking dispatch used by NativeAiAgentRuntime: prefers the tool's
  /// asyncHandler (background work off the GUI thread, `done` invoked once
  /// back on the GUI thread) and falls back to the synchronous execute()
  /// (inline `done`) for every tool without one — 100% backward compatible
  /// with the MCP transport, which keeps calling execute() directly.
  /// GUI thread only.
  void executeAsync(const QString &name, const QJsonObject &args,
                    std::function<void(AppToolResult)> done);

  /// True when a tool with this name is registered.
  bool hasTool(const QString &name) const;

  const std::vector<AppTool> &tools() const { return tools_; }

  /// Parametric CAD backend wired by the composition root (null in headless
  /// tests); AiViewModel resolves it to subscribe to staging events.
  CadParametricService *cadService() const { return cad_; }

  /// Config backend wired by the composition root (null only in exotic
  /// headless constructions); AiViewModel resolves it for the slice-doctor
  /// transaction (tier resolution + atomic preset batch writes).
  ConfigViewModel *configService() const { return config_; }

 private:
  void buildTools();

  // Domain registration units — member implementations split across
  // AiSceneTools.cpp, AiPresetSliceTools.cpp and AiCadTools.cpp (with shared
  // helpers in AiToolHelpers.h). Each method registers one contiguous run of
  // the historical buildTools() sequence; buildTools() calls them in that
  // exact order so tools_ (and the MCP tools/list payload) keeps its original
  // tool ordering.
  void registerSceneQueryTools();
  void registerSliceStatusTool();
  void registerObjectInfoTool();
  void registerConfigQueryTool();
  void registerSceneActionTools();
  void registerConfigTools();
  void registerSliceJobTools();
  void registerAppShellTools();
  void registerMeshEditTools();
  void registerPresetManageTools();
  void registerPreviewTools();
  void registerProjectFileTools();
  void registerExternalGcodeTool();
  void registerMonitorTools();
  void registerCalibrationTools();
  void registerPreferenceTools();
  void registerNotificationTools();
  void registerCloudTools();
  void registerSystemTools();
  void registerCadTools();
  void registerClearProjectTool();

  ProjectService *project_ = nullptr;
  SliceService *slice_ = nullptr;
  ConfigViewModel *config_ = nullptr;
  EditorViewModel *editor_ = nullptr;
  AppToolUiProvider *ui_ = nullptr;
  MonitorViewModel *monitor_ = nullptr;
  PreviewViewModel *preview_ = nullptr;
  SettingsViewModel *settings_ = nullptr;
  ProjectViewModel *projectVm_ = nullptr;
  CalibrationViewModel *calibration_ = nullptr;
  HomeViewModel *home_ = nullptr;
  AmsMaterialsViewModel *ams_ = nullptr;
  CadParametricService *cad_ = nullptr;
  std::shared_ptr<std::atomic_bool> alive_ = std::make_shared<std::atomic_bool>(true);
  std::vector<AppTool> tools_;
};

}  // namespace OWzx
