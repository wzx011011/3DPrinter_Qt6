#pragma once

#include <QSet>
#include <QString>

namespace OWzx::AiToolPolicy {

inline bool isQuery(const QString &name) {
  // Fail closed for future registrations. A non-destructive operation can
  // still persist settings, alter the scene, start work or cancel a job.
  static const QSet<QString> queries = {
      "get_app_state", "get_scene", "get_plate_info", "get_slice_status",
      "get_object_info", "list_config_keys", "get_selection", "get_presets",
      "recommend_slice_parameters", "get_current_presets", "compare_presets", "get_scoped_option",
      "get_preview_state", "get_project_files", "get_devices", "get_device_status",
      "get_calibration_items", "get_calibration_history", "get_preference",
      "get_notifications", "get_cloud_state", "get_system_info", "cad_get_parametric_info"};
  return queries.contains(name);
}

} // namespace OWzx::AiToolPolicy
