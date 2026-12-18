#pragma once

// AiSseParsers — incremental Server-Sent-Events / JSON response parsers for
// the AI assistant transports, extracted verbatim from
// NativeAiAgentRuntime.{h,cpp} so the runtime stays a lean multi-turn agent
// state machine. NativeAiAgentRuntime.h includes this header, so every
// existing caller keeps seeing ParsedToolCall, SseTurnParseResult,
// SseStreamCallbacks, AnthropicSseParser and OpenAiSseParser unchanged.

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>

#include <functional>

namespace OWzx
{

enum class AiApiProtocol
{
  Auto = 0,
  Anthropic = 1,
  OpenAi = 2,
  // Local official CLI subprocess backends (no API key; binary resolution and
  // documented non-interactive streaming args live in AiCliAdapter).
  CliCodex = 3,
  CliClaude = 4,
  CliAgy = 5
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

// Some local servers ignore stream=true and send one complete message.
SseTurnParseResult parseJsonResponse(const QByteArray &body, AiApiProtocol protocol);

// Best-effort human-readable message from an HTTP error response body.
QString extractHttpErrorMessage(const QByteArray &rawBody, int httpStatus,
                                const QString &fallback);

} // namespace OWzx
