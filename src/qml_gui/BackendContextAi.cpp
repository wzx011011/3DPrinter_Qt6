// BackendContext AI-settings wiring, split out of BackendContext.cpp to keep
// that file under its 1500-line cap (the AI product wiring — photo
// troubleshoot mirror, native runtime config, loopback MCP — lives here).
// See BackendContext.h for the class contract and docs/ai-control.md for the
// decision record.

#include "BackendContext.h"

#include "core/ai/AiCliAdapter.h"
#include "core/ai/McpHttpServer.h"
#include "core/ai/NativeAiAgentRuntime.h"
#include "core/viewmodels/AiViewModel.h"
#include "core/viewmodels/SettingsViewModel.h"

#include "core/viewmodels/Vibe3DViewModel.h"

QObject *BackendContext::vibe3D() const { return vibe3D_; }

void BackendContext::applyAiSettings()
{
  if (!vibe3D_)
    vibe3D_ = new OWzx::Vibe3DViewModel(projectService_, editorViewModel_, sliceService_,
                                      cadParametricService_, this);
  const bool aiEnabled = settingsViewModel_->aiEnabled();
  // The photo-diagnosis service (owned by AiViewModel) always mirrors the
  // configured backend so its capability gate reports honestly even while
  // the assistant is disabled (docs/ai-control.md 打印失败照片排障).
  aiViewModel_->applyPhotoBackendSettings(settingsViewModel_->aiBaseUrl(),
                                          settingsViewModel_->aiApiKey(),
                                          settingsViewModel_->aiModel(),
                                          settingsViewModel_->aiProtocol());
  if (aiEnabled) {
    OWzx::NativeAiAgentRuntime::Config cfg;
    cfg.baseUrl = settingsViewModel_->aiBaseUrl();
    cfg.apiKey = settingsViewModel_->aiApiKey();
    cfg.model = settingsViewModel_->aiModel();
    cfg.protocol = OWzx::aiProtocolFromString(settingsViewModel_->aiProtocol());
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
      postError(QStringLiteral("本地 MCP 控制服务端口被占用（外部客户端暂不可连，内置 AI 助手仍可正常使用）"),
                NotiWarning);
    }
  }

}
