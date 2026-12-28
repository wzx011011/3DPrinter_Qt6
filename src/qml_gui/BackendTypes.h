#pragma once

#include <QtQml/qqmlregistration.h>
#include "core/model/ConfigOptionFilterProxy.h"
#include "core/rendering/SceneRenderStore.h"
#include "core/services/AppSettingsService.h"
#include "core/services/CadParametricService.h"
#include "core/services/CrealityAuthService.h"
#include "core/services/ModelDownloadService.h"
#include "core/services/ModelLibraryBridge.h"
#include "core/services/PluginService.h"
#include "core/services/PresetService.h"
#include "core/services/SliceService.h"
#include "core/viewmodels/AiViewModel.h"
#include "core/viewmodels/AmsMaterialsViewModel.h"
#include "core/viewmodels/CalibrationViewModel.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/HomeViewModel.h"
#include "core/viewmodels/LocalAiViewModel.h"
#include "core/viewmodels/MonitorViewModel.h"
#include "core/viewmodels/MultiMachineViewModel.h"
#include "core/viewmodels/MultiViewViewModel.h"
#include "core/viewmodels/PreviewViewModel.h"
#include "core/viewmodels/ProjectViewModel.h"
#include "core/viewmodels/SettingsViewModel.h"
#include "core/viewmodels/Vibe3DViewModel.h"
#include "qml_gui/NotificationViewModel.h"
#include "qml_gui/Renderer/RhiViewport.h"
#include "qml_gui/ThemeViewModel.h"

// Keep core types free of QML annotations. Only the viewport and filter proxy
// can be constructed from QML. Backend owns all the objects exposed by pointer.
namespace OWzx::QmlTypes {
struct RhiViewportType {
  Q_GADGET
  QML_FOREIGN(RhiViewport)
  QML_NAMED_ELEMENT(GLViewport)
};
struct ConfigOptionFilterProxyType {
  Q_GADGET
  QML_FOREIGN(ConfigOptionFilterProxy)
  QML_NAMED_ELEMENT(ConfigOptionFilterProxy)
};
} // namespace OWzx::QmlTypes
