#pragma once

// NativeAiAgentRuntime — Pure C++ in-process AI agent runtime for OWzx Slicer.
// Replaces the retired Python/Claude-Agent-SDK sidecar process with direct
// QNetworkAccessManager HTTP/2 + SSE streaming against Anthropic-compatible
// (Claude, Zhipu GLM Anthropic endpoint) and OpenAI-compatible endpoints, and
// direct in-process tool execution against OWzx::AppToolRegistry on the GUI thread.

#include <QByteArray>
#include <QElapsedTimer>
#include <QHash>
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

class QNetworkAccessManager;
class QNetworkReply;

namespace OWzx
{

class AppToolRegistry;

enum class AiApiProtocol
{
  Auto = 0,
  Anthropic = 1,
  OpenAi = 2
};

struct ParsedToolCall
{
  QString id;
  QString name;
  QString rawArguments;
  QJsonObject input;
};

struct SseTurnParseResult
{
  QString assistantText;
  QList<ParsedToolCall> toolCalls;
  QString stopReason;
  QString errorMessage;
  // Non-localized machine reason for an empty/invalid turn ("reasoning_only",
  // "invalid_tool_call"); the runtime maps it to a translated diagnostic.
  QString diagnostic;
  // Anthropic thinking/redacted_thinking blocks in stream order. Extended
  // thinking requires replaying them inside assistant history messages.
  QJsonArray thinkingBlocks;
  bool hasError = false;
};

// Optional incremental stream hooks beyond plain text deltas. The runtime
// wires them to Qt signals for the live activity experience (thinking
// preview, tool-argument drafting progress). Existing callers keep passing a
// bare text-delta lambda to the original feed() overload.
struct SseStreamCallbacks
{
  std::function<void(const QString &delta)> onTextDelta;
  std::function<void(const QString &delta)> onThinkingDelta;
  // A tool call's name arrived and its JSON arguments start streaming.
  std::function<void(const QString &id, const QString &name)> onToolDraftStarted;
  // Throttled draft progress: accumulated UTF-8 argument bytes plus a short
  // tail preview of the partial JSON (~last 240 chars).
  std::function<void(const QString &id, const QString &name, int totalBytes,
                     const QString &tailPreview)> onToolDraftDelta;
};

// Incremental Server-Sent Events parser for Anthropic Messages API
// (/v1/messages with stream=true). Handles arbitrary byte-chunk boundaries,
// text_delta streaming, and input_json_delta tool-use accumulation.
class AnthropicSseParser final
{
public:
  using TextDeltaCallback = std::function<void(const QString &delta)>;

  void reset();
  void feed(const QByteArray &chunk, const TextDeltaCallback &onTextDelta = {});
  void feed(const QByteArray &chunk, const SseStreamCallbacks &callbacks);
  SseTurnParseResult finalize();

private:
  void processEventBlock(const QByteArray &block, const SseStreamCallbacks &callbacks);
  void handleDataJson(const QString &eventType, const QJsonObject &obj,
                      const SseStreamCallbacks &callbacks);

  struct BlockState
  {
    QString type; // "text", "tool_use", "thinking" or "redacted_thinking"
    QString id;
    QString name;
    QString rawJson;
    QJsonObject initialInput;
    QString thinking;
    QString signature;
    QString redactedData;
    // Tool-argument draft throttling state (input_json_delta events).
    int draftBytes = 0;
    int draftBytesEmitted = 0;
  };

  // Creates an implicit "thinking" block for providers that emit thinking
  // deltas without a preceding content_block_start frame.
  BlockState &ensureThinkingBlock(int index);

  QByteArray m_buffer;
  QHash<int, BlockState> m_blocks;
  QList<int> m_toolBlockOrder;
  QList<int> m_thinkingBlockOrder;
  QString m_assistantText;
  QString m_stopReason;
  QString m_errorMessage;
  bool m_hasError = false;
};

// Incremental Server-Sent Events parser for OpenAI Chat Completions API
// (/v1/chat/completions with stream=true). Handles arbitrary byte-chunk
// boundaries, delta.content streaming, and indexed delta.tool_calls reassembly.
class OpenAiSseParser final
{
public:
  using TextDeltaCallback = std::function<void(const QString &delta)>;

  void reset();
  void feed(const QByteArray &chunk, const TextDeltaCallback &onTextDelta = {});
  void feed(const QByteArray &chunk, const SseStreamCallbacks &callbacks);
  SseTurnParseResult finalize();

private:
  void processLine(const QByteArray &line, const SseStreamCallbacks &callbacks);

  struct ToolAccum
  {
    QString id;
    QString name;
    QString rawArguments;
    // Tool-argument draft throttling state (delta.tool_calls events).
    bool draftStarted = false;
    int draftBytes = 0;
    int draftBytesEmitted = 0;
  };

  QByteArray m_buffer;
  QHash<int, ToolAccum> m_tools;
  QList<int> m_toolOrder;
  QString m_assistantText;
  QString m_finishReason;
  QString m_errorMessage;
  bool m_hasError = false;
  bool m_hasReasoningContent = false;
};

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
  };

  // Optional transport hook for deterministic unit tests (bypasses real network).
  // Returns an optional abort callback invoked on cancelTurn()/stop().
  using ChunkCallback = std::function<void(const QByteArray &chunk)>;
  using FinishedCallback = std::function<void(int httpStatus, const QString &networkError)>;
  using AbortCallback = std::function<void()>;
  using RequestSender = std::function<AbortCallback(
      const QUrl &url,
      const QList<QPair<QByteArray, QByteArray>> &headers,
      const QByteArray &body,
      ChunkCallback onChunk,
      FinishedCallback onFinished)>;

  explicit NativeAiAgentRuntime(AppToolRegistry *registry, QObject *parent = nullptr);
  ~NativeAiAgentRuntime() override;

  void setRegistry(AppToolRegistry *registry) { m_registry = registry; }
  void setRequestSenderForTest(RequestSender sender) { m_testSender = std::move(sender); }

  void configure(const Config &config);
  AiApiProtocol resolvedProtocol() const;
  QUrl resolvedEndpointUrl() const;

  bool running() const { return m_running; }
  bool busy() const { return m_busy; }
  bool configured() const;
  int historySize() const { return m_history.size(); }
  QString activityPhase() const { return m_activityPhase; }
  QString activityText() const { return m_activityText; }
  int turnDepth() const { return m_turnDepth; }

public slots:
  bool start();
  void stop();
  bool sendMessage(const QString &text);
  void cancelTurn();
  void resetConversation();
  void answerPermission(int callId, bool allow);

signals:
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

private:
  struct ConversationTurn
  {
    QString role; // "user" | "assistant" | "tool_results"
    QString text;
    QList<ParsedToolCall> toolCalls;
    // Anthropic thinking blocks produced with this assistant turn; replayed
    // while extended thinking is enabled so multi-turn tool loops stay valid.
    QJsonArray thinkingBlocks;
    struct VisualAttachment
    {
      QString label;
      QString base64Png;
    };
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

  void dispatchNextModelCall();
  QByteArray buildRequestPayload(AiApiProtocol proto) const;
  // GLM reasoning models always emit thinking blocks; extended thinking is
  // enabled for them and their thinking blocks must be replayed in history.
  bool thinkingEnabledForModel() const;
  QJsonArray buildAnthropicTools() const;
  QJsonArray buildOpenAiTools() const;
  QJsonArray buildAnthropicMessages() const;
  QJsonArray buildOpenAiMessages() const;
  QString effectiveSystemPrompt() const;
  QString composeInvalidResponseMessage(const SseTurnParseResult &parsed,
                                        int httpStatus) const;
  void trimHistory();
  void onStreamCompleted(int httpStatus, const QString &networkError);
  void processNextPendingTool();
  void executeToolAndAdvance(const ParsedToolCall &call, bool deniedByUser);
  void finishTurn(bool isError);
  void abortActiveRequest();
  void settleCancelledToolCalls();
  bool isToolDestructive(const QString &toolName) const;
  // Activity phase store; dedupes consecutive identical phases before
  // emitting activityChanged so QML bindings stay quiet during a turn.
  void setActivityPhase(const QString &phase, const QString &text);
  QString friendlyToolLabel(const QString &toolName) const;

  AppToolRegistry *m_registry = nullptr;
  QNetworkAccessManager *m_nam = nullptr;
  RequestSender m_testSender;
  Config m_config;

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
  AbortCallback m_activeTestAbort;
  enum class ResponseFormat { Unknown, Sse, Json };
  ResponseFormat m_responseFormat = ResponseFormat::Unknown;
  QByteArray m_jsonResponse;
  AnthropicSseParser m_anthropicParser;
  OpenAiSseParser m_openAiParser;
  AiApiProtocol m_activeProtocol = AiApiProtocol::Anthropic;

  QList<ConversationTurn> m_history;

  // Pending tool-call queue for the current model step.
  QList<ParsedToolCall> m_pendingTools;
  int m_pendingToolCursor = 0;
  QList<ConversationTurn::ToolOutcome> m_currentToolOutcomes;
  bool m_waitingPermission = false;
  int m_waitingPermissionCallId = -1;
  bool m_visionDisabledForSession = false;
  mutable bool m_lastRequestHadImages = false;
};

} // namespace OWzx
