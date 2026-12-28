#pragma once

// NativeAiAgentRuntime — Pure C++ in-process AI agent runtime for OWzx Slicer.
// Replaces the retired Python/Claude-Agent-SDK sidecar process with direct
// QNetworkAccessManager HTTP/2 + SSE streaming against Anthropic-compatible
// (Claude, Zhipu GLM Anthropic endpoint) and OpenAI-compatible endpoints, and
// direct in-process tool execution against OWzx::AppToolRegistry on the GUI
// thread. Local official CLI backends (Codex / Claude Code / Antigravity,
// non-interactive streaming JSON subprocesses) share the same tool loop via
// AiCliAdapter.

#include <QByteArray>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPair>
#include <QPointer>
#include <QString>
#include <QUrl>

#include <functional>
#include <memory>

// SSE/JSON response parsers and their shared value types (AiApiProtocol,
// ParsedToolCall, SseTurnParseResult, SseStreamCallbacks, AnthropicSseParser,
// OpenAiSseParser). This umbrella include keeps every existing caller of this
// header compiling unchanged after the AiSseParsers module split.
#include "core/ai/AiSseParsers.h"

class QNetworkAccessManager;
class QNetworkReply;
class QProcess;
class QTemporaryDir;

namespace OWzx
{

class AppToolRegistry;
struct AppToolResult;
class AiCliNdjsonParser;
struct AiCliInvocation;

class NativeAiAgentRuntime final : public QObject
{
  Q_OBJECT
  Q_PROPERTY(bool running READ running NOTIFY stateChanged)
  Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
  // Live turn activity for the chat sidebar: machine phase ("connecting",
  // "thinking", "drafting_tool", "executing_tool", "streaming_text",
  // "waiting_permission", "" when idle), a translated human-readable line
  // for the bottom activity bar, and the current agent-loop round.
  Q_PROPERTY(QString activityPhase READ activityPhase NOTIFY activityChanged)
  Q_PROPERTY(QString activityText READ activityText NOTIFY activityChanged)
  Q_PROPERTY(int turnDepth READ turnDepth NOTIFY activityChanged)

public:
  static constexpr int kMaxAgentTurns = 24;
  static constexpr int kMaxHistoryMessages = 40;

  struct Config
  {
    QString baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
    QString apiKey;
    QString model = QStringLiteral("glm-5.3-flash");
    AiApiProtocol protocol = AiApiProtocol::Auto;
    QString systemPrompt;
    bool localOllama = false;
  };

  // Optional transport hooks for deterministic unit tests (bypass real network
  // / real subprocesses). Each returns an optional abort callback invoked on
  // cancelTurn()/stop().
  using ChunkCallback = std::function<void(const QByteArray &chunk)>;
  using FinishedCallback = std::function<void(int exitCode, const QString &errorText)>;
  using AbortCallback = std::function<void()>;
  using RequestSender = std::function<AbortCallback(
      const QUrl &url,
      const QList<QPair<QByteArray, QByteArray>> &headers,
      const QByteArray &body,
      ChunkCallback onChunk,
      FinishedCallback onFinished)>;
  // CLI transport hook: runs the resolved local CLI binary non-interactively
  // (prompt via stdinPayload, NDJSON stream on stdout). exitCode 0 with an
  // empty errorText means a clean process exit.
  using CliProcessRunner = std::function<AbortCallback(
      const AiCliInvocation &invocation,
      ChunkCallback onChunk,
      FinishedCallback onFinished)>;

  explicit NativeAiAgentRuntime(AppToolRegistry *registry, QObject *parent = nullptr);
  ~NativeAiAgentRuntime() override;

  void setRegistry(AppToolRegistry *registry);
  AppToolRegistry *registry() const;
  void setRequestSenderForTest(RequestSender sender) { m_testSender = std::move(sender); }
  void setCliProcessRunnerForTest(CliProcessRunner runner) { m_testCliRunner = std::move(runner); }

  void configure(const Config &config);
  AiApiProtocol resolvedProtocol() const;
  QUrl resolvedEndpointUrl() const;

  // ── Per-request deep-thinking control (docs/ai-control.md) ─────────────
  // User-facing per-request choice. ModelDefault keeps the established
  // per-family behavior (GLM Flash stays fast, Anthropic extended-thinking
  // models keep the capped budget); Enabled/Disabled override it for every
  // model call of the next user turn. The sticky value is captured at
  // sendMessage() time, so a change made mid-turn never rewrites an
  // in-flight agent loop.
  enum class ThinkingChoice { ModelDefault, Enabled, Disabled };
  // Model-side capability class driving payload policy, replay policy and
  // the UI state:
  //   Toggle      - Zhipu GLM reasoning families on the Anthropic-compatible
  //                 endpoint: an explicit {"type":"enabled"/"disabled"} flag
  //                 works, budget_tokens is ignored by their proxy.
  //   Budgeted    - Anthropic extended-thinking models: budget_tokens
  //                 honored.
  //   Unsupported - plain models, OpenAI-compatible chat completions (no
  //                 thinking wire config in this runtime) and local CLI
  //                 backends (the CLI owns its reasoning behavior): every
  //                 request-side thinking control is a no-op there and the
  //                 UI must show the explicit unsupported state.
  enum class ThinkingCapability { Unsupported, Toggle, Budgeted };
  static ThinkingCapability thinkingCapabilityForModel(const QString &model);
  ThinkingCapability thinkingCapability() const;
  ThinkingChoice thinkingChoice() const;
  void setThinkingChoice(ThinkingChoice choice);

  bool running() const { return m_running; }
  bool busy() const { return m_busy; }
  bool configured() const;
  int historySize() const { return m_history.size(); }
  QString activityPhase() const { return m_activityPhase; }
  QString activityText() const { return m_activityText; }
  int turnDepth() const { return m_turnDepth; }

  struct VisualAttachment
  {
    QString label;
    QString base64Png;
  };
  // Only the first HTTP call receives these images. Never store them in history.
  bool sendVisualMessage(const QString &text, const QList<VisualAttachment> &images);

  QString referenceDestination() const;
  bool sendReferenceMessage(const QString &text, const QList<VisualAttachment> &images);

public slots:
  bool start();
  void stop();
  bool sendMessage(const QString &text);
  bool sendLocalCad(const QString &text);
  bool localOllama() const { return m_config.localOllama; }
  void cancelTurn();
  void resetConversation();
  void answerPermission(int callId, bool allow);

signals:
  void configurationChanged();
  void stateChanged();
  void conversationReset();
  void runtimeReady(const QString &versionInfo);
  void assistantDelta(const QString &delta);
  void assistantTextChanged(const QString &text);
  void thinkingDelta(const QString &delta);
  void toolDraftStarted(const QString &id, const QString &name);
  void toolDraftProgress(const QString &id, const QString &name, int bytesReceived,
                         const QString &preview);
  void toolProgressText(const QString &id, const QString &stageText);
  void toolUseStarted(const QString &id, const QString &name, const QJsonObject &input);
  void toolUseFinished(const QString &id, bool ok, const QString &summary);
  void permissionRequested(int callId, const QString &tool, const QJsonObject &input);
  void turnFinished(bool isError, int durationMs, const QString &sessionId);
  void chatError(const QString &message);
  void activityChanged();
  // Model/protocol reconfigured: the deep-thinking capability class may have
  // changed, so the chat composer must refresh its control state (enabled /
  // unsupported, per-choice labels).
  void thinkingPolicyChanged();

private:
  struct ConversationTurn
  {
    QString role; // "user" | "assistant" | "tool_results"
    QString text;
    QList<ParsedToolCall> toolCalls;
    // Anthropic thinking blocks produced with this assistant turn; replayed
    // while extended thinking is enabled so multi-turn tool loops stay valid.
    QJsonArray thinkingBlocks;
    struct ToolOutcome
    {
      QString toolCallId;
      QString toolName;
      QString contentJson;
      bool isError = false;
      QList<VisualAttachment> imageAttachments;
    };
    QList<ToolOutcome> toolResults;
  };

  bool beginMessage(const QString &text, const QList<VisualAttachment> &images, bool localCad = false, bool reference = false);
  QByteArray localRequest() const;
  void dispatchNextModelCall(const QList<VisualAttachment> &images = {});
  void dispatchCliModelCall();
  void startCliInvocation(const AiCliInvocation &invocation);
  QByteArray buildReferenceCliPrompt(QList<VisualAttachment> &images) const;
  QList<VisualAttachment> latestTurnToolImages() const;
  // Local CLI backends: serializes the system prompt, the EmberSlice tool
  // envelope contract (tool catalog) and the conversation transcript into one
  // prompt; the model answers with text and/or <emberslice_tool_call> blocks.
  QByteArray buildCliPrompt(bool hasAttachedImages = false) const;
  AbortCallback runCliProcess(const AiCliInvocation &invocation,
                              ChunkCallback onChunk, FinishedCallback onFinished);
  void onCliTurnCompleted(int exitCode, const QString &errorText);
  // Shared tail of both transports once a model turn has been fully parsed
  // (assistant text + tool calls): history append, tool queue and next hop.
  void handleParsedTurn(const SseTurnParseResult &parsed);
  // Per-turn stream hook set (token-guarded) shared by the SSE and CLI
  // parsers so thinking/text/tool-draft signals behave identically.
  SseStreamCallbacks streamCallbacksForToken(quint64 token);
  QByteArray buildRequestPayload(AiApiProtocol proto, const QList<VisualAttachment> &images) const;
  // Internal wire policy for Anthropic-protocol requests, derived from the
  // public capability class and the per-request choice (see above). Enabled
  // = send a thinking config (budget only on Budgeted models) and replay
  // prior thinking blocks; Disabled = suppress thinking and never replay;
  // Omit = no "thinking" key and no replay.
  enum class ThinkingMode { Omit, Disabled, Enabled };
  ThinkingMode thinkingModeForModel() const;
  // True when this request must replay stored assistant thinking blocks:
  // Budgeted models with thinking Enabled (Anthropic requires the echo for
  // its multi-turn tool loop; the GLM proxy regenerates reasoning fresh,
  // and providers reject or ignore blocks while thinking is off).
  bool thinkingReplayActive() const;
  QJsonArray buildAnthropicTools() const;
  QJsonArray buildOpenAiTools() const;
  int latestVisualToolTurn() const;
  QJsonArray buildAnthropicMessages(qsizetype &promptIndex) const;
  QJsonArray buildOpenAiMessages(qsizetype &promptIndex) const;
  QString effectiveSystemPrompt() const;
  // Backend identity used to decide whether a reconfigure invalidates the
  // conversation: HTTP endpoint URL, or the resolved CLI program path.
  QString backendIdentity() const;
  QString composeInvalidResponseMessage(const SseTurnParseResult &parsed,
                                        int httpStatus) const;
  void trimHistory();
  void onStreamCompleted(int httpStatus, const QString &networkError);
  void processNextPendingTool();
  void executeToolAndAdvance(const ParsedToolCall &call, bool deniedByUser);
  // GUI-thread tail of one executed tool (shared by the synchronous inline
  // path and the asynchronous CAD-sandbox completion): append the outcome,
  // advance the cursor and hop to the next pending tool. Token-guarded.
  void completeToolExecution(const ParsedToolCall &call, const AppToolResult &res,
                             const QString &displayResultOverride = {});
  void finishTurn(bool isError);
  void abortActiveRequest();
  void settleCancelledToolCalls();
  // Activity phase store; dedupes consecutive identical phases before
  // emitting activityChanged so QML bindings stay quiet during a turn.
  void setActivityPhase(const QString &phase, const QString &text);
  QString friendlyToolLabel(const QString &toolName) const;

  QPointer<AppToolRegistry> m_registry;
  QNetworkAccessManager *m_nam = nullptr;
  QNetworkAccessManager *m_localNam = nullptr;
  QString m_localTool;
  bool m_localCad = false;
  RequestSender m_testSender;
  CliProcessRunner m_testCliRunner;
  Config m_config;
  // Only for the active CAD turn. The history holds text, never source pixels.
  QList<VisualAttachment> m_referenceImages;
  // Sticky per-request deep-thinking choice (chat composer control, see
  // ThinkingChoice above); ModelDefault preserves the per-family defaults.
  ThinkingChoice m_thinkingChoice = ThinkingChoice::ModelDefault;
  // m_thinkingChoice captured at sendMessage() time; governs every model
  // call of that user turn (agent rounds share one request policy).
  ThinkingChoice m_activeThinkingChoice = ThinkingChoice::ModelDefault;

  bool m_running = false;
  bool m_busy = false;
  quint64 m_requestToken = 0;
  int m_turnDepth = 0;
  int m_nextPermissionCallId = 1;
  QString m_sessionId;
  QElapsedTimer m_turnTimer;
  QString m_activityPhase;
  QString m_activityText;
  // First-delta guards so each phase transition happens exactly once per
  // model call (thinking/text phases are level-based, not edge-based).
  bool m_sawThinkingDelta = false;
  bool m_sawAssistantDelta = false;

  QPointer<QNetworkReply> m_activeReply;
  // Abort hook of the active transport (HTTP test sender or CLI subprocess).
  AbortCallback m_activeAbort;
  enum class ResponseFormat { Unknown, Sse, Json };
  ResponseFormat m_responseFormat = ResponseFormat::Unknown;
  QByteArray m_jsonResponse;
  bool m_responseOverflow = false;
  AnthropicSseParser m_anthropicParser;
  OpenAiSseParser m_openAiParser;
  AiApiProtocol m_activeProtocol = AiApiProtocol::Anthropic;
  // CLI protocol parser (NDJSON); owned via unique_ptr so the header keeps a
  // forward declaration only (AiCliAdapter.h includes this header).
  std::unique_ptr<AiCliNdjsonParser> m_cliParser;
  std::shared_ptr<QTemporaryDir> m_cliDirectory;

  QList<ConversationTurn> m_history;

  // Pending tool-call queue for the current model step.
  QList<ParsedToolCall> m_pendingTools;
  int m_pendingToolCursor = 0;
  QList<ConversationTurn::ToolOutcome> m_currentToolOutcomes;
  std::function<bool()> m_permissionCurrent;
  bool m_waitingPermission = false;
  int m_waitingPermissionCallId = -1;
  bool m_visionDisabledForSession = false;
  mutable bool m_lastRequestHadImages = false;
};

} // namespace OWzx
