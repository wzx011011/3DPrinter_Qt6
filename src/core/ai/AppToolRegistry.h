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
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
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

// GUI-thread only. A false guard permanently revokes this particular call.
// Check it before any deferred side effect, not just before reporting success.
using ToolCallGuard = std::function<bool()>;

class McpToolConfirmation final : public QObject {
  Q_OBJECT
 public:
  void request(QObject *lifetime, const QString &tool, const QString &details,
               std::function<void(bool)> respond);
  // One live presenter must claim the request synchronously during requested().
  Q_INVOKABLE bool claim(const QString &id, QObject *presenter);
  Q_INVOKABLE void answer(const QString &id, bool allow, QObject *presenter);

 signals:
  void requested(const QString &id, const QString &tool, const QString &details);
  void withdrawn(const QString &id);

 private:
  void finish(const QString &id, bool allow);
  QString pendingId_;
  QPointer<QObject> presenter_;
  QMetaObject::Connection presenterExpired_;
  QMetaObject::Connection expired_;
  std::function<void(bool)> respond_;
};

/// UI actions the registry cannot reach from src/core. Implemented by the
/// composition root; null in headless tests. Non-UI-provider methods carry
/// default "unavailable" implementations so headless tests can keep using a
/// bare provider (or none) as new WYSIWYG tools land.
class AppToolUiProvider {
 public:
  virtual ~AppToolUiProvider() = default;
  virtual void ensureEngine(const QString &, std::function<void(const QString &)> done) { done({}); }
  virtual bool openVibeEditor(const QString &, const QString &) { return false; }
  virtual bool switchPage(int position) = 0;
  virtual bool toggleSidebar() = 0;
  virtual int currentPage() const = 0;

  // WYSIWYG extensions (P3/P5) — composition-root actions that live on
  // BackendContext rather than a src/core ViewModel. Default: unavailable.
  // After the document guard and the actual commit, or once on rejection.
  // The path is the committed identity (empty for a new, untitled project).
  using ProjectDone = std::function<void(bool, const QString &)>;
  virtual void newProject(ProjectDone done, ToolCallGuard) { done(false, {}); }
  virtual void openGcodePreview(const QString &, ProjectDone done, ToolCallGuard) { done(false, {}); }
  virtual void openProject(const QString &, ProjectDone done, ToolCallGuard) { done(false, {}); }
  virtual void saveProject(const QString &, ProjectDone done, ToolCallGuard) { done(false, {}); }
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
  bool destructive = false; // Worst-case effect across argument variants.
  std::function<AppToolResult(const QJsonObject &args)> execute;
  // Report the terminal result once on the GUI thread, unless cancelled.
  std::function<void(const QJsonObject &args,
                     std::function<void(AppToolResult)> done, ToolCallGuard guard)>
      asyncHandler;
  bool readOnly = false;
};

class AppToolRegistry final : public QObject {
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

  bool requiresConfirmation(const QString &name, const QJsonObject &args) const;
  // Snapshot only the target of this action. Public details may be displayed,
  // while the returned guard also checks private identity before dispatch.
  ToolCallGuard approvalGuard(const QString &name, const QJsonObject &args, QJsonObject &details) const;
  McpToolConfirmation *externalConfirmation() { return &externalConfirmation_; }

  // Drop raw, disallowed preference arguments before history or UI publication.
  static QJsonObject publicInput(const QString &name, const QJsonObject &args);

  /// MCP tools/list payload: [{name, description, inputSchema}].
  QJsonArray toolDefinitions() const;

  // Trusted invocations after authorization. Transport callers must use
  // requiresConfirmation() or the external request gate below.
  AppToolResult execute(const QString &name, const QJsonObject &args);
  void executeAsync(const QString &name, const QJsonObject &args,
                    std::function<void(AppToolResult)> done, ToolCallGuard guard = {});
  void executeExternal(const QString &name, const QJsonObject &args, QObject *lifetime,
                       std::function<void(AppToolResult)> done);

  /// True when a tool with this name is registered.
  bool hasTool(const QString &name) const;

  const std::vector<AppTool> &tools() const { return tools_; }

  /// Parametric CAD backend wired by the composition root (null in headless
  /// tests); AiViewModel resolves it to subscribe to staging events.
  CadParametricService *cadService() const { return cad_.data(); }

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
  QJsonObject confirmationInput(const QString &name, const QJsonObject &args) const;
  QVariantList targetIdentity(const QString &name) const;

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
  QPointer<CadParametricService> cad_;
  quint64 sceneRevision_ = 0;
  quint64 presetRevision_ = 0;
  quint64 cloudRevision_ = 0;
  quint64 calibrationRevision_ = 0;
  McpToolConfirmation externalConfirmation_;
  std::vector<AppTool> tools_;
};

}  // namespace OWzx
