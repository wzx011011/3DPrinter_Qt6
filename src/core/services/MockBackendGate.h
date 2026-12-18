#pragma once

#include <QtGlobal>

namespace OWzx {

/// Zero-fake-data production contract (2026-12 purge): the demo/mock device
/// and cloud backends exist ONLY for debugging and unit tests. Production
/// builds (this env var unset) ALWAYS assemble the real backends --
/// MoonrakerDeviceService for the device data plane, CrealityCloudService
/// for the cloud data plane -- and ignore any legacy persisted
/// Device/Backend = "mock" / Cloud/Backend = "mock" selection in QSettings.
///
/// Single source of the gate so BackendContext (the only assembly point),
/// SettingsViewModel (the persisted-selection draft) and the unit tests all
/// agree on the semantics.
inline bool mockBackendAllowed()
{
  return qEnvironmentVariableIsSet("OWZX_ALLOW_MOCK_BACKEND");
}

}  // namespace OWzx
