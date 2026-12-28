#include "core/ai/AiSseParsers.h"

#include <QJsonDocument>
#include <QUuid>

#include <optional>

namespace OWzx
{

namespace
{

constexpr qsizetype kMaxSseBufferBytes = 16 * 1024 * 1024;

std::optional<QJsonObject> parseObjectOrWrapRaw(const QString &raw)
{
  if (raw.trimmed().isEmpty())
    return QJsonObject{};
  QJsonParseError err{};
  const QJsonDocument doc = QJsonDocument::fromJson(raw.toUtf8(), &err);
  if (err.error == QJsonParseError::NoError && doc.isObject())
    return doc.object();
  return std::nullopt;
}

// Tool-argument draft progress throttling: emit the first chunk immediately,
// then only every kDraftEmitByteInterval accumulated bytes, or at a newline
// after at least kDraftEmitNewlineMinBytes, so streaming a large CAD script
// produces a smooth KB counter without flooding Qt signals per token.
constexpr int kDraftEmitByteInterval = 256;
constexpr int kDraftEmitNewlineMinBytes = 128;
constexpr int kDraftPreviewTailChars = 240;

QString draftTailPreview(const QString &raw)
{
  return raw.length() > kDraftPreviewTailChars ? raw.right(kDraftPreviewTailChars) : raw;
}

} // namespace

// ── AnthropicSseParser ──────────────────────────────────────────────────────

void AnthropicSseParser::reset()
{
  m_buffer.clear();
  m_blocks.clear();
  m_toolBlockOrder.clear();
  m_thinkingBlockOrder.clear();
  m_assistantText.clear();
  m_stopReason.clear();
  m_errorMessage.clear();
  m_hasError = false;
}

void AnthropicSseParser::feed(const QByteArray &chunk, const TextDeltaCallback &onTextDelta)
{
  SseStreamCallbacks callbacks;
  callbacks.onTextDelta = onTextDelta;
  feed(chunk, callbacks);
}

void AnthropicSseParser::feed(const QByteArray &chunk, const SseStreamCallbacks &callbacks)
{
  if (chunk.isEmpty() || m_hasError)
    return;
  if (m_buffer.size() + chunk.size() > kMaxSseBufferBytes) {
    m_buffer.clear();
    m_hasError = true;
    m_errorMessage = QStringLiteral("Anthropic SSE stream buffer exceeded 16 MiB limit");
    return;
  }
  m_buffer.append(chunk);
  // Normalize CRLF to LF for uniform SSE delimiter scanning.
  m_buffer.replace("\r\n", "\n");

  int sep = -1;
  while ((sep = m_buffer.indexOf("\n\n")) >= 0) {
    const QByteArray block = m_buffer.left(sep);
    m_buffer.remove(0, sep + 2);
    if (!block.trimmed().isEmpty())
      processEventBlock(block, callbacks);
  }
}

void AnthropicSseParser::processEventBlock(const QByteArray &block,
                                           const SseStreamCallbacks &callbacks)
{
  QString eventType;
  QByteArray dataPayload;
  const QList<QByteArray> lines = block.split('\n');
  for (const QByteArray &rawLine : lines) {
    if (rawLine.startsWith("event:")) {
      eventType = QString::fromUtf8(rawLine.mid(6).trimmed());
    } else if (rawLine.startsWith("data:")) {
      QByteArray piece = rawLine.mid(5);
      if (piece.startsWith(' '))
        piece.remove(0, 1);
      if (!dataPayload.isEmpty())
        dataPayload.append('\n');
      dataPayload.append(piece);
    }
  }
  if (dataPayload.isEmpty() || dataPayload == "[DONE]")
    return;

  QJsonParseError parseErr{};
  const QJsonDocument doc = QJsonDocument::fromJson(dataPayload, &parseErr);
  if (parseErr.error != QJsonParseError::NoError || !doc.isObject())
    return;
  handleDataJson(eventType, doc.object(), callbacks);
}

AnthropicSseParser::BlockState &AnthropicSseParser::ensureThinkingBlock(int index)
{
  if (!m_blocks.contains(index)) {
    BlockState state;
    state.type = QStringLiteral("thinking");
    m_blocks.insert(index, state);
  }
  if (!m_thinkingBlockOrder.contains(index))
    m_thinkingBlockOrder.append(index);
  return m_blocks[index];
}

void AnthropicSseParser::handleDataJson(const QString &eventType,
                                        const QJsonObject &obj,
                                        const SseStreamCallbacks &callbacks)
{
  const QString type = !eventType.isEmpty()
      ? eventType
      : obj.value(QStringLiteral("type")).toString();

  if (type == QLatin1String("content_block_start")) {
    const int index = obj.value(QStringLiteral("index")).toInt(m_blocks.size());
    const QJsonObject contentBlock = obj.value(QStringLiteral("content_block")).toObject();
    BlockState state;
    state.type = contentBlock.value(QStringLiteral("type")).toString();
    if (state.type == QLatin1String("tool_use")) {
      state.id = contentBlock.value(QStringLiteral("id")).toString();
      state.name = contentBlock.value(QStringLiteral("name")).toString();
      // Pin a stable fallback id now so the live draft card and the finalized
      // tool_use event always share one identity (no duplicate cards in UI).
      if (state.id.isEmpty())
        state.id = QStringLiteral("tool_block_%1").arg(index);
      if (contentBlock.value(QStringLiteral("input")).isObject())
        state.initialInput = contentBlock.value(QStringLiteral("input")).toObject();
      if (!m_toolBlockOrder.contains(index))
        m_toolBlockOrder.append(index);
      // The tool name arrives in this frame: open the live drafting card.
      if (!state.name.isEmpty() && callbacks.onToolDraftStarted)
        callbacks.onToolDraftStarted(state.id, state.name);
    } else if (state.type == QLatin1String("text")) {
      const QString initialText = contentBlock.value(QStringLiteral("text")).toString();
      if (!initialText.isEmpty()) {
        m_assistantText.append(initialText);
        if (callbacks.onTextDelta)
          callbacks.onTextDelta(initialText);
      }
    } else if (state.type == QLatin1String("thinking")) {
      state.thinking = contentBlock.value(QStringLiteral("thinking")).toString();
      if (!m_thinkingBlockOrder.contains(index))
        m_thinkingBlockOrder.append(index);
      if (!state.thinking.isEmpty() && callbacks.onThinkingDelta)
        callbacks.onThinkingDelta(state.thinking);
    } else if (state.type == QLatin1String("redacted_thinking")) {
      state.redactedData = contentBlock.value(QStringLiteral("data")).toString();
      if (!m_thinkingBlockOrder.contains(index))
        m_thinkingBlockOrder.append(index);
    }
    m_blocks.insert(index, std::move(state));
  } else if (type == QLatin1String("content_block_delta")) {
    const int index = obj.value(QStringLiteral("index")).toInt(0);
    const QJsonObject delta = obj.value(QStringLiteral("delta")).toObject();
    const QString deltaType = delta.value(QStringLiteral("type")).toString();
    if (deltaType == QLatin1String("text_delta")) {
      const QString text = delta.value(QStringLiteral("text")).toString();
      if (!text.isEmpty()) {
        m_assistantText.append(text);
        if (callbacks.onTextDelta)
          callbacks.onTextDelta(text);
      }
    } else if (deltaType == QLatin1String("input_json_delta")) {
      const QString partial = delta.value(QStringLiteral("partial_json")).toString();
      if (m_blocks.contains(index)) {
        BlockState &state = m_blocks[index];
        state.rawJson.append(partial);
        if (!partial.isEmpty() && callbacks.onToolDraftDelta && !state.name.isEmpty()) {
          state.draftBytes += partial.toUtf8().size();
          const int pending = state.draftBytes - state.draftBytesEmitted;
          const bool newlineChunk = partial.contains(QLatin1Char('\n'))
              || partial.contains(QLatin1Char('\r'));
          if (state.draftBytesEmitted == 0 || pending >= kDraftEmitByteInterval
              || (newlineChunk && pending >= kDraftEmitNewlineMinBytes)) {
            state.draftBytesEmitted = state.draftBytes;
            callbacks.onToolDraftDelta(state.id, state.name, state.draftBytes,
                                       draftTailPreview(state.rawJson));
          }
        }
      }
    } else if (deltaType == QLatin1String("thinking_delta")) {
      const QString thinking = delta.value(QStringLiteral("thinking")).toString();
      if (!thinking.isEmpty()) {
        ensureThinkingBlock(index).thinking.append(thinking);
        if (callbacks.onThinkingDelta)
          callbacks.onThinkingDelta(thinking);
      }
    } else if (deltaType == QLatin1String("signature_delta")) {
      const QString signature = delta.value(QStringLiteral("signature")).toString();
      if (!signature.isEmpty())
        ensureThinkingBlock(index).signature.append(signature);
    }
  } else if (type == QLatin1String("message_delta")) {
    const QJsonObject delta = obj.value(QStringLiteral("delta")).toObject();
    const QString reason = delta.value(QStringLiteral("stop_reason")).toString();
    if (!reason.isEmpty())
      m_stopReason = reason;
  } else if (type == QLatin1String("error")) {
    m_hasError = true;
    const QJsonObject errObj = obj.value(QStringLiteral("error")).toObject();
    m_errorMessage = errObj.value(QStringLiteral("message")).toString();
    if (m_errorMessage.isEmpty())
      m_errorMessage = QStringLiteral("Anthropic stream error");
  }
}

SseTurnParseResult AnthropicSseParser::finalize()
{
  if (!m_buffer.trimmed().isEmpty()) {
    processEventBlock(m_buffer, {});
    m_buffer.clear();
  }
  SseTurnParseResult res;
  res.assistantText = m_assistantText;
  res.stopReason = m_stopReason;
  res.errorMessage = m_errorMessage;
  res.hasError = m_hasError;
  for (int index : m_thinkingBlockOrder) {
    const BlockState st = m_blocks.value(index);
    QJsonObject tb;
    if (st.type == QLatin1String("redacted_thinking")) {
      if (st.redactedData.isEmpty())
        continue;
      tb.insert(QStringLiteral("type"), QStringLiteral("redacted_thinking"));
      tb.insert(QStringLiteral("data"), st.redactedData);
    } else {
      if (st.thinking.trimmed().isEmpty())
        continue;
      tb.insert(QStringLiteral("type"), QStringLiteral("thinking"));
      tb.insert(QStringLiteral("thinking"), st.thinking);
      if (!st.signature.isEmpty())
        tb.insert(QStringLiteral("signature"), st.signature);
    }
    res.thinkingBlocks.append(tb);
  }
  for (int index : m_toolBlockOrder) {
    const BlockState st = m_blocks.value(index);
    if (st.type != QLatin1String("tool_use") || st.name.isEmpty())
      continue;
    ParsedToolCall call;
    call.id = st.id.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : st.id;
    call.name = st.name;
    call.rawArguments = st.rawJson;
    if (!st.rawJson.trimmed().isEmpty()) {
      const auto parsedInput = parseObjectOrWrapRaw(st.rawJson);
      if (!parsedInput.has_value()) {
        // Never execute a truncated or malformed tool call with empty arguments.
        res.hasError = true;
        res.diagnostic = QStringLiteral("invalid_tool_call");
        res.toolCalls.clear();
        return res;
      }
      call.input = *parsedInput;
    } else {
      call.input = st.initialInput;
    }
    res.toolCalls.append(std::move(call));
  }
  if (res.assistantText.trimmed().isEmpty() && res.toolCalls.isEmpty()
      && !res.thinkingBlocks.isEmpty() && !res.hasError)
    res.diagnostic = QStringLiteral("reasoning_only");
  return res;
}

// ── OpenAiSseParser ─────────────────────────────────────────────────────────

void OpenAiSseParser::reset()
{
  m_buffer.clear();
  m_tools.clear();
  m_toolOrder.clear();
  m_assistantText.clear();
  m_finishReason.clear();
  m_errorMessage.clear();
  m_hasError = false;
  m_hasReasoningContent = false;
}

void OpenAiSseParser::feed(const QByteArray &chunk, const TextDeltaCallback &onTextDelta)
{
  SseStreamCallbacks callbacks;
  callbacks.onTextDelta = onTextDelta;
  feed(chunk, callbacks);
}

void OpenAiSseParser::feed(const QByteArray &chunk, const SseStreamCallbacks &callbacks)
{
  if (chunk.isEmpty() || m_hasError)
    return;
  if (m_buffer.size() + chunk.size() > kMaxSseBufferBytes) {
    m_buffer.clear();
    m_hasError = true;
    m_errorMessage = QStringLiteral("OpenAI SSE stream buffer exceeded 16 MiB limit");
    return;
  }
  m_buffer.append(chunk);
  m_buffer.replace("\r\n", "\n");

  int nl = -1;
  while ((nl = m_buffer.indexOf('\n')) >= 0) {
    const QByteArray line = m_buffer.left(nl);
    m_buffer.remove(0, nl + 1);
    if (!line.trimmed().isEmpty())
      processLine(line, callbacks);
  }
}

void OpenAiSseParser::processLine(const QByteArray &line, const SseStreamCallbacks &callbacks)
{
  if (!line.startsWith("data:"))
    return;
  QByteArray payload = line.mid(5).trimmed();
  if (payload.isEmpty() || payload == "[DONE]")
    return;

  QJsonParseError parseErr{};
  const QJsonDocument doc = QJsonDocument::fromJson(payload, &parseErr);
  if (parseErr.error != QJsonParseError::NoError || !doc.isObject())
    return;

  const QJsonObject root = doc.object();
  if (root.contains(QStringLiteral("error")) && root.value(QStringLiteral("error")).isObject()) {
    m_hasError = true;
    m_errorMessage = root.value(QStringLiteral("error")).toObject()
                         .value(QStringLiteral("message")).toString();
    if (m_errorMessage.isEmpty())
      m_errorMessage = QStringLiteral("OpenAI stream error");
    return;
  }

  const QJsonArray choices = root.value(QStringLiteral("choices")).toArray();
  if (choices.isEmpty())
    return;
  const QJsonObject choice = choices.first().toObject();
  const QString reason = choice.value(QStringLiteral("finish_reason")).toString();
  if (!reason.isEmpty())
    m_finishReason = reason;

  const QJsonObject delta = choice.value(QStringLiteral("delta")).toObject();
  const QString content = delta.value(QStringLiteral("content")).toString();
  if (!content.isEmpty()) {
    m_assistantText.append(content);
    if (callbacks.onTextDelta)
      callbacks.onTextDelta(content);
  }
  // Reasoning models (e.g. GLM OpenAI-compatible endpoint) stream their chain
  // of thought separately under `reasoning_content` (or plain `reasoning` on
  // some providers); track it so reasoning-only turns are diagnosable.
  QString reasoning = delta.value(QStringLiteral("reasoning_content")).toString();
  if (reasoning.isEmpty())
    reasoning = delta.value(QStringLiteral("reasoning")).toString();
  if (!reasoning.isEmpty()) {
    m_hasReasoningContent = true;
    if (callbacks.onThinkingDelta)
      callbacks.onThinkingDelta(reasoning);
  }

  const QJsonArray toolCalls = delta.value(QStringLiteral("tool_calls")).toArray();
  for (const QJsonValue &tcVal : toolCalls) {
    const QJsonObject tc = tcVal.toObject();
    const int idx = tc.value(QStringLiteral("index")).toInt(m_toolOrder.size());
    if (!m_tools.contains(idx))
      m_toolOrder.append(idx);
    ToolAccum &acc = m_tools[idx];
    const QString id = tc.value(QStringLiteral("id")).toString();
    if (!id.isEmpty() && acc.id.isEmpty())
      acc.id = id;
    const QJsonObject fn = tc.value(QStringLiteral("function")).toObject();
    const QString name = fn.value(QStringLiteral("name")).toString();
    if (!name.isEmpty())
      acc.name.append(name);
    const QString args = fn.value(QStringLiteral("arguments")).toString();
    if (!args.isEmpty())
      acc.rawArguments.append(args);

    // The function name just became known: open the live drafting card with a
    // stable synthetic id so the finalized tool_use event upgrades the same
    // card instead of duplicating it.
    if (!acc.draftStarted && !acc.name.isEmpty()) {
      acc.draftStarted = true;
      if (acc.id.isEmpty())
        acc.id = QStringLiteral("call_idx_%1").arg(idx);
      if (callbacks.onToolDraftStarted)
        callbacks.onToolDraftStarted(acc.id, acc.name);
    }
    if (!args.isEmpty() && acc.draftStarted && callbacks.onToolDraftDelta) {
      acc.draftBytes += args.toUtf8().size();
      const int pending = acc.draftBytes - acc.draftBytesEmitted;
      const bool newlineChunk = args.contains(QLatin1Char('\n'))
          || args.contains(QLatin1Char('\r'));
      if (acc.draftBytesEmitted == 0 || pending >= kDraftEmitByteInterval
          || (newlineChunk && pending >= kDraftEmitNewlineMinBytes)) {
        acc.draftBytesEmitted = acc.draftBytes;
        callbacks.onToolDraftDelta(acc.id, acc.name, acc.draftBytes,
                                   draftTailPreview(acc.rawArguments));
      }
    }
  }
}

SseTurnParseResult OpenAiSseParser::finalize()
{
  if (!m_buffer.trimmed().isEmpty()) {
    processLine(m_buffer, {});
    m_buffer.clear();
  }
  SseTurnParseResult res;
  res.assistantText = m_assistantText;
  res.stopReason = m_finishReason;
  res.errorMessage = m_errorMessage;
  res.hasError = m_hasError;
  for (int idx : m_toolOrder) {
    const ToolAccum acc = m_tools.value(idx);
    if (acc.name.isEmpty())
      continue;
    ParsedToolCall call;
    call.id = acc.id.isEmpty() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : acc.id;
    call.name = acc.name;
    call.rawArguments = acc.rawArguments;
    const auto parsedInput = parseObjectOrWrapRaw(acc.rawArguments);
    if (!parsedInput.has_value()) {
      // Never execute a truncated or malformed tool call with empty arguments.
      res.hasError = true;
      res.diagnostic = QStringLiteral("invalid_tool_call");
      res.toolCalls.clear();
      return res;
    }
    call.input = *parsedInput;
    res.toolCalls.append(std::move(call));
  }
  if (res.assistantText.trimmed().isEmpty() && res.toolCalls.isEmpty()
      && m_hasReasoningContent && !res.hasError)
    res.diagnostic = QStringLiteral("reasoning_only");
  return res;
}

// ── Non-streaming JSON fallback ─────────────────────────────────────────────

SseTurnParseResult parseJsonResponse(const QByteArray &body, AiApiProtocol protocol)
{
  SseTurnParseResult result;
  const QJsonObject root = QJsonDocument::fromJson(body).object();
  const auto error = root.value(QStringLiteral("error"));
  if ((!error.isUndefined() && !error.isNull()) || root.value(QStringLiteral("type")) == QLatin1String("error")) {
    result.hasError = true;
    result.errorMessage = error.isString() ? error.toString()
        : error.toObject().value(QStringLiteral("message")).toString();
    return result;
  }

  const bool anthropic = protocol == AiApiProtocol::Anthropic;
  QJsonArray blocks;
  if (anthropic) {
    blocks = root.value(QStringLiteral("content")).toArray();
    result.stopReason = root.value(QStringLiteral("stop_reason")).toString();
  } else {
    const auto choice = root.value(QStringLiteral("choices")).toArray().at(0).toObject();
    const auto message = choice.value(QStringLiteral("message")).toObject();
    result.stopReason = choice.value(QStringLiteral("finish_reason")).toString();
    // Content may arrive as a plain string or as an array of typed parts.
    const auto content = message.value(QStringLiteral("content"));
    if (content.isString())
      result.assistantText = content.toString();
    else if (content.isArray()) {
      for (const auto &part : content.toArray()) {
        const auto partObj = part.toObject();
        if (partObj.value(QStringLiteral("type")).toString() == QLatin1String("text"))
          result.assistantText += partObj.value(QStringLiteral("text")).toString();
      }
    }
    blocks = message.value(QStringLiteral("tool_calls")).toArray();
  }
  for (const auto &value : std::as_const(blocks)) {
    const auto block = value.toObject();
    if (anthropic) {
      const auto type = block.value(QStringLiteral("type")).toString();
      // Preserve reasoning blocks so extended-thinking history stays replayable.
      if (type == QLatin1String("thinking")) {
        const QString thinking = block.value(QStringLiteral("thinking")).toString();
        if (!thinking.isEmpty()) {
          QJsonObject tb;
          tb.insert(QStringLiteral("type"), QStringLiteral("thinking"));
          tb.insert(QStringLiteral("thinking"), thinking);
          const QString signature = block.value(QStringLiteral("signature")).toString();
          if (!signature.isEmpty())
            tb.insert(QStringLiteral("signature"), signature);
          result.thinkingBlocks.append(tb);
        }
        continue;
      }
      if (type == QLatin1String("redacted_thinking")) {
        const QString data = block.value(QStringLiteral("data")).toString();
        if (!data.isEmpty()) {
          QJsonObject tb;
          tb.insert(QStringLiteral("type"), QStringLiteral("redacted_thinking"));
          tb.insert(QStringLiteral("data"), data);
          result.thinkingBlocks.append(tb);
        }
        continue;
      }
      if (type == QLatin1String("text"))
        result.assistantText += block.value(QStringLiteral("text")).toString();
      if (type != QLatin1String("tool_use"))
        continue;
    }
    const auto function = anthropic ? block : block.value(QStringLiteral("function")).toObject();
    ParsedToolCall call;
    call.id = block.value(QStringLiteral("id")).toString();
    if (call.id.isEmpty())
      call.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    call.name = function.value(QStringLiteral("name")).toString();
    auto input = function.value(anthropic ? QStringLiteral("input") : QStringLiteral("arguments"));
    if (!anthropic && input.isString()) {
      call.rawArguments = input.toString();
      const auto args = QJsonDocument::fromJson(call.rawArguments.toUtf8());
      if (args.isObject())
        input = args.object();
    }
    // Never execute a malformed call with silently substituted default arguments.
    if (call.name.trimmed().isEmpty() || !input.isObject()) {
      result.hasError = true;
      result.diagnostic = QStringLiteral("invalid_tool_call");
      return result;
    }
    call.input = input.toObject();
    result.toolCalls.append(std::move(call));
  }
  return result;
}

QString extractHttpErrorMessage(const QByteArray &rawBody, int httpStatus, const QString &fallback)
{
  if (!rawBody.isEmpty()) {
    const QJsonDocument doc = QJsonDocument::fromJson(rawBody);
    if (doc.isObject()) {
      const QJsonObject root = doc.object();
      if (root.value(QStringLiteral("error")).isObject()) {
        const QString msg = root.value(QStringLiteral("error")).toObject()
                                .value(QStringLiteral("message")).toString().trimmed();
        if (!msg.isEmpty())
          return QStringLiteral("HTTP %1: %2").arg(httpStatus).arg(msg);
      }
      const QString msg = root.value(QStringLiteral("message")).toString().trimmed();
      if (!msg.isEmpty())
        return QStringLiteral("HTTP %1: %2").arg(httpStatus).arg(msg);
    }
  }
  if (!fallback.isEmpty())
    return httpStatus > 0 ? QStringLiteral("HTTP %1: %2").arg(httpStatus).arg(fallback) : fallback;
  return QStringLiteral("HTTP %1").arg(httpStatus);
}

} // namespace OWzx
