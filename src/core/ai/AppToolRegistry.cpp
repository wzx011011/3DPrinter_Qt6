// AppToolRegistry implementation — OWzx-only AI control surface.
// See AppToolRegistry.h for the design contract. This unit keeps the registry
// lifecycle: construction, MCP tools/list payload (toolDefinitions), lookup/
// dispatch (execute / hasTool) and the buildTools() plan that calls the domain
// registration units AiSceneTools.cpp / AiPresetSliceTools.cpp /
// AiCadTools.cpp. The call order below reproduces the historical single-file
// registration sequence exactly — tools_ order is part of the observable MCP
// tools/list contract. Every tool wraps an existing ViewModel/Service API;
// nothing here re-implements business logic.

#include "AppToolRegistry.h"
#include "AiToolPolicy.h"

#include "core/services/ProjectService.h"
#include "core/util/LocalPath.h"
#include "core/viewmodels/AiMessageDecorate.h"
#include "core/viewmodels/CalibrationViewModel.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/HomeViewModel.h"
#include "core/viewmodels/MonitorViewModel.h"
#include "core/viewmodels/ProjectViewModel.h"

#include <QFileInfo>
#include <QJsonDocument>
#include <QSet>
#include <QUuid>
#include <memory>
#include <utility>

namespace OWzx {

void McpToolConfirmation::request(QObject *lifetime, const QString &tool,
                                  const QString &details, std::function<void(bool)> respond) {
  if (!lifetime || respond_) {
    respond(false);
    return;
  }
  const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
  pendingId_ = id;
  respond_ = std::move(respond);
  expired_ = connect(lifetime, &QObject::destroyed, this, [this, id] {
    finish(id, false);
  });
  // A connected observer is not necessarily a visible dialog. In particular
  // a hidden QML window must neither preempt another shell nor strand a call.
  QPointer<McpToolConfirmation> alive(this);
  emit requested(id, tool, details);
  if (alive && pendingId_ == id && !presenter_)
    finish(id, false);
}

bool McpToolConfirmation::claim(const QString &id, QObject *presenter) {
  if (!presenter || !respond_ || pendingId_ != id || presenter_)
    return false;
  presenter_ = presenter;
  presenterExpired_ = connect(presenter, &QObject::destroyed, this, [this, id] {
    finish(id, false);
  });
  return true;
}

void McpToolConfirmation::answer(const QString &id, bool allow, QObject *presenter) {
  if (presenter && presenter == presenter_)
    finish(id, allow);
}

void McpToolConfirmation::finish(const QString &id, bool allow) {
  if (!respond_ || id != pendingId_)
    return;
  disconnect(expired_);
  disconnect(presenterExpired_);
  presenter_.clear();
  auto respond = std::exchange(respond_, {});
  pendingId_.clear();
  emit withdrawn(id);
  respond(allow);
}

AppToolRegistry::AppToolRegistry(ProjectService *project, SliceService *slice,
                                 ConfigViewModel *config, EditorViewModel *editor,
                                 AppToolUiProvider *ui,
                                 MonitorViewModel *monitor,
                                 PreviewViewModel *preview,
                                 SettingsViewModel *settings,
                                 ProjectViewModel *projectVm,
                                 CalibrationViewModel *calibration,
                                 HomeViewModel *home,
                                 AmsMaterialsViewModel *ams,
                                 CadParametricService *cad)
    : project_(project), slice_(slice), config_(config), editor_(editor), ui_(ui),
      monitor_(monitor), preview_(preview), settings_(settings),
      projectVm_(projectVm), calibration_(calibration), home_(home), ams_(ams),
      cad_(cad) {
  // Invalidate approvals when the same indices could identify other targets.
  const auto changed = [this] { ++sceneRevision_; };
  if (project_) {
    connect(project_, &ProjectService::projectChanged, this, changed);
    connect(project_, &ProjectService::plateSelectionChanged, this, changed);
  }
  if (projectVm_)
    connect(projectVm_, &ProjectViewModel::projectChanged, this, changed);
  if (editor_)
    connect(editor_, &EditorViewModel::selectionChanged, this, changed);
  if (config_)
    connect(config_, &ConfigViewModel::presetLabelsChanged, this, [this] { ++presetRevision_; });
  if (home_)
    connect(home_, &HomeViewModel::cloudStateChanged, this, [this] { ++cloudRevision_; });
  if (calibration_) {
    const auto calibrationChanged = [this] { ++calibrationRevision_; };
    connect(calibration_, &CalibrationViewModel::historyChanged, this, calibrationChanged);
    connect(calibration_, &CalibrationViewModel::calibrationParamsChanged, this, calibrationChanged);
  }
  buildTools();
}

QJsonArray AppToolRegistry::toolDefinitions() const {
  QJsonArray defs;
  for (const AppTool &tool : tools_) {
    QJsonObject d;
    d.insert(QStringLiteral("name"), tool.name);
    d.insert(QStringLiteral("description"), tool.description);
    d.insert(QStringLiteral("inputSchema"), tool.inputSchema);
    QJsonObject annotations;
    annotations.insert(QStringLiteral("readOnlyHint"), tool.readOnly);
    annotations.insert(QStringLiteral("destructiveHint"), tool.destructive);
    d.insert(QStringLiteral("annotations"), annotations);
    defs.append(d);
  }
  return defs;
}

bool AppToolRegistry::requiresConfirmation(const QString &name, const QJsonObject &args) const {
  // MCP advertises the highest risk. The two reversible actions do not stop a job.
  if (name == QLatin1String("print_control")) {
    const auto action = args.value(QStringLiteral("action")).toString();
    return action != QLatin1String("pause") && action != QLatin1String("resume");
  }
  for (const auto &tool : tools_) {
    if (tool.name == name)
      return tool.destructive || name == QLatin1String("device_lan_control");
  }
  return false;
}

namespace {
bool targetsPrinter(const QString &name) {
  return name == QLatin1String("print_control") || name == QLatin1String("device_lan_control")
      || name == QLatin1String("send_print") || name == QLatin1String("print_device_file")
      || name == QLatin1String("delete_device_file");
}
} // namespace

QVariantList AppToolRegistry::targetIdentity(const QString &name) const {
  // Routine telemetry also emits selectedDeviceChanged. Compare identities
  // directly so a progress poll cannot invalidate unrelated approvals.
  if (monitor_ && targetsPrinter(name))
    return {monitor_->selectedDeviceIndex(), monitor_->selectedDeviceSerial(), monitor_->selectedDeviceIp()};
  if (name == QLatin1String("reset_preferences"))
    return {};
  if (name == QLatin1String("cloud_logout") || name == QLatin1String("unbind_cloud_device"))
    return {cloudRevision_};
  if (name == QLatin1String("delete_calibration_entry") || name == QLatin1String("reset_calibration_params"))
    return {calibrationRevision_};
  if (name == QLatin1String("save_calibration_to_preset"))
    return {calibrationRevision_, presetRevision_};
  if (name == QLatin1String("save_preset") || name == QLatin1String("delete_preset"))
    return {presetRevision_};
  return {sceneRevision_};
}

ToolCallGuard AppToolRegistry::approvalGuard(const QString &name, const QJsonObject &args,
                                              QJsonObject &details) const {
  details = confirmationInput(name, args);
  return [self = QPointer(this), name, args, details, identity = targetIdentity(name)] {
    return self && identity == self->targetIdentity(name) && details == self->confirmationInput(name, args);
  };
}

QJsonObject AppToolRegistry::confirmationInput(const QString &name, const QJsonObject &args) const {
  // Only declared parameters belong in a question. In particular, never
  // display or interpret a caller-supplied assertion of prior authorization.
  QJsonObject details;
  for (const auto &tool : tools_) {
    if (tool.name != name)
      continue;
    const auto properties = tool.inputSchema.value(QStringLiteral("properties")).toObject();
    for (auto it = properties.begin(); it != properties.end(); ++it)
      if (args.contains(it.key()))
        details.insert(it.key(), args.value(it.key()));
    break;
  }
  if (project_ && (name == QLatin1String("new_project") || name == QLatin1String("open_project")
                   || name == QLatin1String("open_gcode_preview")
                   || name == QLatin1String("save_project") || name == QLatin1String("clear_project"))) {
    const auto path = projectVm_ ? projectVm_->currentProjectPath() : project_->currentProjectPath();
    details.insert(QStringLiteral("currentProject"), path);
    if (name == QLatin1String("save_project") && details.value(QStringLiteral("path")).toString().isEmpty())
      details.insert(QStringLiteral("path"), path);
  }
  const auto path = urlToLocalPath(details.value(QStringLiteral("path")).toString());
  if (!path.isEmpty())
    details.insert(QStringLiteral("path"), QFileInfo(path).absoluteFilePath());
  if (name == QLatin1String("export_model") || name == QLatin1String("export_objects_stl")) {
    details.insert(QStringLiteral("overwrite"), false);
    if (details.value(QStringLiteral("separateFiles")).toBool()) {
      const auto suffix = details.value(QStringLiteral("drcFormat")).toBool() ? "drc" : "stl";
      details.insert(QStringLiteral("fileNames"),
                     QStringLiteral("<object>.%1, <object>(1).%1, ...").arg(QLatin1String(suffix)));
    }
  }
  if (monitor_ && targetsPrinter(name)) {
    details.insert(QStringLiteral("device"), monitor_->selectedDeviceName());
    if (name == QLatin1String("print_control"))
      details.insert(QStringLiteral("task"), monitor_->selectedDeviceTaskName());
  }
  if (config_ && name == QLatin1String("save_preset"))
    details.insert(QStringLiteral("preset"), config_->currentPreset());
  if (config_ && name == QLatin1String("save_calibration_to_preset"))
    details.insert(QStringLiteral("preset"), config_->currentFilamentPreset());
  return publicInput(name, details);
}

void AppToolRegistry::executeExternal(const QString &name, const QJsonObject &args, QObject *lifetime,
                                     std::function<void(AppToolResult)> done) {
  if (!lifetime || !done)
    return;
  const ToolCallGuard active = [self = QPointer(this), request = QPointer(lifetime)] {
    return self && request;
  };
  if (!requiresConfirmation(name, args)) {
    executeAsync(name, args, std::move(done), active);
    return;
  }

  QJsonObject details;
  const auto current = approvalGuard(name, args, details);
  const auto input = details.toVariantMap();
  QString summary = AiMessageDecorate::toolDetail(name, input);
  if (summary.isEmpty() && !details.isEmpty())
    summary = QString::fromUtf8(QJsonDocument(details).toJson(QJsonDocument::Indented));
  const auto risk = AiMessageDecorate::riskText(name, input);
  if (!risk.isEmpty())
    summary += QLatin1Char('\n') + risk;
  externalConfirmation_.request(lifetime, AiMessageDecorate::toolLabel(name), summary.trimmed(),
      [this, name, args, current, active, done = std::move(done)](bool allow) {
        if (!active())
          return;
        if (!allow || !current()) {
          done(AppToolResult::failure(QStringLiteral("User confirmation denied, unavailable or stale")));
          return;
        }
        executeAsync(name, args, done, active);
      });
}

AppToolResult AppToolRegistry::execute(const QString &name, const QJsonObject &args) {
  for (const AppTool &tool : tools_) {
    if (tool.name == name)
      return tool.execute(args);
  }
  return AppToolResult::failure(QStringLiteral("Unknown tool"));
}

void AppToolRegistry::executeAsync(const QString &name, const QJsonObject &args,
                                   std::function<void(AppToolResult)> done, ToolCallGuard guard) {
  if (!done || (guard && !guard()))
    return;
  for (const AppTool &tool : tools_) {
    if (tool.name != name)
      continue;
    const QPointer<AppToolRegistry> self(this);
    if (!tool.asyncHandler) {
      auto result = tool.execute(args);
      if (self && (!guard || guard()))
        done(std::move(result));
      return;
    }
    // Both copies of the guard and all copies of the callback refer to one
    // call. Close it before delivery, including during synchronous reentry.
    auto pending = std::make_shared<std::function<void(AppToolResult)>>(std::move(done));
    ToolCallGuard active = [self, pending, guard = std::move(guard)] {
      return self && *pending && (!guard || guard());
    };
    auto finish = [active, pending](AppToolResult result) {
      if (active())
        std::exchange(*pending, {})(std::move(result));
    };
    tool.asyncHandler(args, std::move(finish), std::move(active));
    return;
  }
  done(AppToolResult::failure(QStringLiteral("Unknown tool")));
}

bool AppToolRegistry::hasTool(const QString &name) const {
  for (const AppTool &tool : tools_) {
    if (tool.name == name)
      return true;
  }
  return false;
}

void AppToolRegistry::buildTools() {
  // Domain units each register one contiguous run of the original sequence;
  // the call order IS the original tool order (MCP tools/list contract).
  registerSceneQueryTools();    // get_app_state, get_scene, get_plate_info
  registerSliceStatusTool();    // get_slice_status
  registerObjectInfoTool();     // get_object_info
  registerConfigQueryTool();    // list_config_keys
  registerSceneActionTools();   // load_model .. move_objects_to_plate
  registerConfigTools();        // set_config_value, select_preset
  registerSliceJobTools();      // slice_plate .. export_gcode
  registerAppShellTools();      // switch_page .. save_project
  registerMeshEditTools();      // get_selection .. reload_from_disk
  registerPresetManageTools();  // get_presets .. set_plate_settings
  registerPreviewTools();       // get_preview_state .. toggle_preview_visibility
  registerProjectFileTools();   // new_project .. export_objects_stl
  registerExternalGcodeTool();  // open_gcode_preview
  registerMonitorTools();       // get_devices .. ams_set_active_slot
  registerCalibrationTools();   // get_calibration_items .. reset_calibration_params
  registerPreferenceTools();    // get_preference .. reset_preferences
  registerNotificationTools();  // get_notifications, dismiss_notification
  registerCloudTools();         // get_cloud_state .. sync_cloud_presets
  registerSystemTools();        // import_downloaded_model, get_system_info
  registerCadTools();           // cad_build_parametric .. cad_get_parametric_info
  registerClearProjectTool();   // clear_project

  static const QSet<QString> destructiveActions = {
      "save_preset", "save_calibration_to_preset", "print_control"};
  for (auto &tool : tools_) {
    tool.destructive = tool.destructive || destructiveActions.contains(tool.name);
    tool.readOnly = !tool.destructive && AiToolPolicy::isQuery(tool.name);
  }
}

}  // namespace OWzx
