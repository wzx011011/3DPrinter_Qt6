// BackendContext AI-settings wiring, split out of BackendContext.cpp to keep
// that file under its 1500-line cap (the AI product wiring — photo
// troubleshoot mirror, native runtime config, loopback MCP — lives here).
// See BackendContext.h for the class contract and docs/ai-control.md for the
// decision record.

#include "BackendContext.h"

#include "core/ai/AiCliAdapter.h"
#include "core/services/CadParametricService.h"
#include "core/services/VehicleReview.h"
#include "core/services/doctor/SliceDoctorController.h"
#include "core/ai/McpHttpServer.h"
#include "core/ai/NativeAiAgentRuntime.h"
#include "core/viewmodels/AiViewModel.h"
#include "core/viewmodels/LocalAiViewModel.h"
#include "core/viewmodels/SettingsViewModel.h"

#include "core/viewmodels/MultiViewViewModel.h"
#include "core/viewmodels/Vibe3DViewModel.h"

QObject *BackendContext::localAi() const { return localAi_; }
QObject *BackendContext::multiView() const { return multiView_; }
QObject *BackendContext::vibe3D() const { return vibe3D_; }

void BackendContext::ensureEngine(const QString &engine, std::function<void(const QString &)> done)
{
  localAi_->ensureEngine(engine, std::move(done));
}

bool BackendContext::openVibeEditor(const QString &mode, const QString &prompt)
{
  return vibe3D_ && vibe3D_->openFromChat(mode, prompt);
}

void BackendContext::initAiServices()
{
  aiRegistry_ = new OWzx::AppToolRegistry(
      projectService_, sliceService_, configViewModel_, editorViewModel_, this,
      monitorViewModel_, previewViewModel_, settingsViewModel_, projectViewModel_,
      calibrationViewModel_, homeViewModel_, amsMaterialsViewModel_, cadParametricService_);
  aiMcp_ = new OWzx::McpHttpServer(aiRegistry_, this);
  localAi_ = new OWzx::LocalAiViewModel(cadParametricService_->resolveRunnerScriptPath(), this);
  connect(localAi_, &OWzx::LocalAiViewModel::endpointChanged, this, &BackendContext::applyAiSettings);
  connect(this, &BackendContext::languageChanged, localAi_, &OWzx::LocalAiViewModel::changed);
  aiRuntime_ = new OWzx::NativeAiAgentRuntime(aiRegistry_, this);
  aiViewModel_ = new AiViewModel(aiRuntime_, nullptr, this);
  // Keep the slice doctor wired to the same assistant across provider changes.
  OWzx::SliceDoctorController::attach(sliceService_, projectService_,
                                      configViewModel_, aiViewModel_, this);
  connect(this, &BackendContext::languageChanged, aiViewModel_, &AiViewModel::suggestionPromptsChanged);
  // Preferences drive start/stop; re-apply on every settings change so the
  // sidebar reacts immediately to enable/key/model/port edits.
  connect(settingsViewModel_, &SettingsViewModel::settingsChanged, this,
          &BackendContext::applyAiSettings);
  applyAiSettings();
}

void BackendContext::applyAiSettings()
{
  if (!vibe3D_) {
    multiView_ = new OWzx::MultiViewViewModel(projectService_, editorViewModel_, this);
    vibe3D_ = new OWzx::Vibe3DViewModel(projectService_, editorViewModel_, sliceService_,
                                      cadParametricService_, this);
    vibe3D_->setEngineSetup(localAi_);
  }
  const bool aiEnabled = settingsViewModel_->aiEnabled();
  const bool local = settingsViewModel_->aiLocal();
  localAi_->select(aiEnabled && local ? settingsViewModel_->aiLocalModel() : QString());

  // No cloud credentials or vision fallback for the local text-only model.
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.localOllama = local;
  cfg.baseUrl = local ? localAi_->endpoint() : settingsViewModel_->aiBaseUrl();
  cfg.apiKey = local ? QString() : settingsViewModel_->aiApiKey();
  cfg.model = local ? settingsViewModel_->aiLocalModel() : settingsViewModel_->aiModel();
  cfg.protocol = local ? OWzx::AiApiProtocol::OpenAi
                       : OWzx::aiProtocolFromString(settingsViewModel_->aiProtocol());
  aiViewModel_->applyPhotoBackendSettings(local ? QString() : cfg.baseUrl, cfg.apiKey,
                                          cfg.model, local ? QStringLiteral("openai")
                                                           : settingsViewModel_->aiProtocol());
  const bool vehicleMax = aiEnabled && cfg.protocol == OWzx::AiApiProtocol::CliCodex &&
                          cfg.model == QLatin1String(OWzx::VehicleFit::reviewModel);
  multiView_->configureReview(vehicleMax, vehicleMax ? cfg.baseUrl : QString());
  if (aiEnabled) {
    aiRuntime_->configure(cfg);
    vibe3D_->configure(cfg);
  } else {
    vibe3D_->configure({});
  }

  if (aiControlActive_ != aiEnabled) {
    aiControlActive_ = aiEnabled;
    emit stateChanged();
  }

  if (!aiEnabled || !aiRuntime_->configured()) {
    aiRuntime_->stop();
    aiMcp_->stop();
    aiViewModel_->setEnabled(false);
    return;
  }

  // start() emits runtimeReady synchronously. Reopen the conversation
  // first so the ready notification belongs to the newly enabled session.
  aiViewModel_->setEnabled(true);
  if (!aiRuntime_->start()) {
    aiRuntime_->stop();
    aiMcp_->stop();
    aiViewModel_->setEnabled(false);
    return;
  }

  // Loopback MCP server for optional external clients (Claude Code / Cursor).
  // Non-fatal if the port is already occupied: in-app chat runs in-process.
  if (!aiMcp_->isActive()) {
    if (!aiMcp_->start(quint16(settingsViewModel_->aiPort()),
                       settingsViewModel_->aiControlToken())) {
      postError(tr("本地 MCP 控制服务端口被占用（外部客户端暂不可连，内置 AI 助手仍可正常使用）"),
                NotiWarning);
    }
  }

}
