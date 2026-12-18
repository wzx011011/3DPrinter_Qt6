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

#include "AiToolHelpers.h"

namespace OWzx {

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
  buildTools();
}

QJsonArray AppToolRegistry::toolDefinitions() const {
  QJsonArray defs;
  for (const AppTool &tool : tools_) {
    QJsonObject d;
    d.insert(QStringLiteral("name"), tool.name);
    d.insert(QStringLiteral("description"), tool.description);
    d.insert(QStringLiteral("inputSchema"), tool.inputSchema);
    // MCP-standard annotations: the sidecar auto-allows read-only tools and
    // only routes destructive ones to the user confirmation card.
    QJsonObject annotations;
    annotations.insert(QStringLiteral("readOnlyHint"), !tool.destructive);
    annotations.insert(QStringLiteral("destructiveHint"), tool.destructive);
    d.insert(QStringLiteral("annotations"), annotations);
    defs.append(d);
  }
  return defs;
}

AppToolRegistry::~AppToolRegistry() {
  alive_->store(false, std::memory_order_release);
}

AppToolResult AppToolRegistry::execute(const QString &name, const QJsonObject &args) {
  for (const AppTool &tool : tools_) {
    if (tool.name == name)
      return tool.execute(args);
  }
  return AppToolResult::failure(
      QStringLiteral("Unknown tool: %1").arg(name));
}

void AppToolRegistry::executeAsync(const QString &name, const QJsonObject &args,
                                   std::function<void(AppToolResult)> done) {
  if (!done)
    return;
  for (const AppTool &tool : tools_) {
    if (tool.name != name)
      continue;
    if (tool.asyncHandler) {
      tool.asyncHandler(args, std::move(done));
      return;
    }
    // Sync fallback: complete inline, exactly like execute() (same GUI-thread
    // stack the MCP transport uses) so every pre-existing sync tool keeps its
    // old behavior under the async dispatch.
    done(execute(name, args));
    return;
  }
  done(AppToolResult::failure(QStringLiteral("Unknown tool: %1").arg(name)));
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
}

}  // namespace OWzx
