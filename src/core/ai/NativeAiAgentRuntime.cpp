#include "core/ai/NativeAiAgentRuntime.h"

#include "core/ai/AiCliAdapter.h"
#include "core/ai/AppToolRegistry.h"
#include "core/ai/AiEndpoint.h"
#include "core/viewmodels/AiMessageDecorate.h"

#include <QHostAddress>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QTimer>
#include <QUuid>
#include <utility>

namespace OWzx
{

namespace
{

constexpr const char *kRuntimeVersion = "native-cpp-1.0";

QString defaultSystemPrompt()
{
  return QStringLiteral(
      "You are the built-in AI assistant inside EmberSlice (formerly OWzx Slicer, a Qt6/Metal 3D printing slicer). "
      "Help the user inspect scenes, adjust print/filament/printer presets, arrange plates, "
      "slice models, create parametric CAD models via dual engines (`build123d` or `threejs`) "
      "using `cad_build_parametric`, `cad_update_params`, `cad_get_parametric_info`, and operate the application using the provided tools.\n\n"
      "Dual-Engine CAD Routing (`cad_build_parametric`):\n"
      "- Use `engine: \"build123d\"` (default) for precision functional/mechanical/engineering parts, threaded/snap-fit enclosures, brackets, gears, and any model needing exact B-Rep `.step` export.\n"
      "- Use `engine: \"threejs\"` for creative sculptural/artistic/mecha/figurine/character models, organic silhouettes, architectural miniatures, and decorative lamps (solidified into a 100% watertight mesh via Manifold3D CSG union).\n\n"
      "Engine A — build123d 0.14 + OpenCASCADE B-Rep rules:\n"
      "1. Always start with `from build123d import *` (and `import math` if needed). Never import os/sys/subprocess/pathlib or call open/eval/exec (blocked by sandbox AST).\n"
      "2. Define a top-level `PARAMS = {...}` dict exposing every user-relevant dimension, with inline metadata comments `# min=..., max=..., step=..., unit=mm, label=...` so EmberSlice generates clean interactive sliders.\n"
      "3. Assign the final single watertight Solid/Part to `RESULT` (e.g. `RESULT = part.part`).\n"
      "4. Design for FDM 3D printing: orient the flattest print face on Z=0 (`align=(..., Align.MIN)` or shift `-bbox.min.Z`), keep structural walls >= 2.0 mm (preferably 2.4–6 mm), avoid unsupported >45 deg overhangs, prefer `chamfer` over `fillet` on bed-contact edges, and keep `fillet` radius strictly < 0.45 * wall_thickness.\n"
      "5. Optionally call `STEP(\"中文工序名\")` inside `BuildPart` after major features for the step-by-step modeling timeline HUD.\n\n"
      "Engine B — Three.js + Manifold3D rules (`engine: \"threejs\"`, PREFERRED for robots, figurines, mecha, animals, lamps, architecture):\n"
      "1. Sandbox pre-injects `THREE`, `Math`, `PARAMS`, `STEP(title, obj3d)`, `console`. NEVER use `import`, `require`, `process`, `fs`, `fetch`, `eval`, `Function`, `globalThis`, or `.constructor`.\n"
      "2. Define `const PARAMS = { key: 40, // min=20, max=100, step=1, unit=mm, label=... };` for interactive sliders.\n"
      "3. ALWAYS declare `const Y_UP = true;` and build in native Three.js Y-up millimeter coordinates (Y=vertical height upward from base Y=0, +Z=front face facing viewer, X=symmetric left/right). The sandbox automatically rotates Y-up cleanly to Z-up and grounds the model on Z=0.\n"
      "4. Model like a senior 3D artist: NEVER output a crude 5-box placeholder. Decompose into a shared coordinate skeleton (display pedestal -> treads/legs -> torso with recessed panels/vents -> articulated arms/claws -> neck -> detailed head/eyes/lenses) with >= 1.0 mm solid overlap at every joint so ZERO parts float and `Manifold.union` yields a single watertight printable solid.\n"
      "5. Use only closed geometries (`BoxGeometry`, `CylinderGeometry`, `SphereGeometry`, `ConeGeometry`, `TorusGeometry`, `ExtrudeGeometry`, `LatheGeometry` with closed ends); avoid open planes/shells. Remember primitive axes: `CylinderGeometry`/`ConeGeometry` axis is Y (`rotation.z = Math.PI/2` for X-axis axles/wheels; `rotation.x = Math.PI/2` for Z-axis eye barrels/lenses). Call `STEP(\"中文工序名\", group)` after 4–5 major assembly stages, and assign the final `THREE.Group` to `RESULT`.\n\n"
      "Shared Self-Check & Edit Rules:\n"
      "- Keep internal planning concise and call `cad_build_parametric` promptly.\n"
      "- After calling `cad_build_parametric`, inspect BOTH geometry checks (`watertight`, `openEdges === 0`, `fitsBed`, `sizeMm`) AND the 4 rendered views (`isometric`, `front`, `top`, `right`). Check explicitly: are all parts solidly connected, facing forward, well-proportioned, and richly detailed? If anything looks wrong, crude, rotated, or floating, autonomously fix the script and rebuild before replying.\n"
      "- For parameter-only edits to an existing CAD object, call `cad_update_params` instead of rewriting the full script.\n\n"
      "Prefer concise, actionable answers in the user's language. "
      "Before executing destructive actions, let the application confirmation flow approve them.");
}

QJsonObject parseObjectOrWrapRaw(const QString &raw)
{
  if (raw.trimmed().isEmpty())
    return {};
  QJsonParseError err{};
  const QJsonDocument doc = QJsonDocument::fromJson(raw.toUtf8(), &err);
  if (err.error == QJsonParseError::NoError && doc.isObject())
    return doc.object();
  return {};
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

// Some local servers ignore stream=true and send one complete message.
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
  if (chunk.isEmpty())
    return;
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
    call.input = !st.rawJson.trimmed().isEmpty()
        ? parseObjectOrWrapRaw(st.rawJson)
        : st.initialInput;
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
  if (chunk.isEmpty())
    return;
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
    call.input = parseObjectOrWrapRaw(acc.rawArguments);
    res.toolCalls.append(std::move(call));
  }
  if (res.assistantText.trimmed().isEmpty() && res.toolCalls.isEmpty()
      && m_hasReasoningContent && !res.hasError)
    res.diagnostic = QStringLiteral("reasoning_only");
  return res;
}

// ── NativeAiAgentRuntime ────────────────────────────────────────────────────

NativeAiAgentRuntime::NativeAiAgentRuntime(AppToolRegistry *registry, QObject *parent)
    : QObject(parent)
    , m_registry(registry)
    , m_nam(new QNetworkAccessManager(this))
    , m_cliParser(std::make_unique<AiCliNdjsonParser>())
    , m_sessionId(QUuid::createUuid().toString(QUuid::WithoutBraces))
{
  m_nam->setRedirectPolicy(QNetworkRequest::SameOriginRedirectPolicy);
}

NativeAiAgentRuntime::~NativeAiAgentRuntime()
{
  stop();
}

void NativeAiAgentRuntime::configure(const Config &config)
{
  Config next = config;
  next.apiKey = next.apiKey.trimmed();
  next.baseUrl = next.baseUrl.trimmed();
  if (next.model.trimmed().isEmpty())
    next.model = QStringLiteral("glm-5.3-flash");

  if (next.apiKey == m_config.apiKey && next.baseUrl == m_config.baseUrl &&
      next.model == m_config.model && next.protocol == m_config.protocol &&
      next.systemPrompt == m_config.systemPrompt)
    return;
  const QString previousIdentity = backendIdentity();
  // Invalidate callbacks before any messages can enter the next session.
  if (m_running || m_busy)
    stop();
  m_config = next;
  m_visionDisabledForSession = false;
  if (previousIdentity != backendIdentity())
    resetConversation();
  else
    emit stateChanged();
}

QString NativeAiAgentRuntime::backendIdentity() const
{
  if (isCliProtocol(m_config.protocol))
    return aiResolveCliExecutable(m_config.protocol, m_config.baseUrl).program;
  const QUrl url = resolvedEndpointUrl();
  return url.isValid() ? url.toString(QUrl::FullyEncoded) : QString();
}

bool NativeAiAgentRuntime::configured() const
{
  if (isCliProtocol(m_config.protocol))
    // CLI protocols need no API key: a resolvable, logged-in local binary is
    // the entire configuration contract.
    return aiResolveCliExecutable(m_config.protocol, m_config.baseUrl).ok;
  const QUrl url = resolvedEndpointUrl();
  if (!url.isValid())
    return false;
  if (!m_config.apiKey.isEmpty())
    return true;
  const QString host = url.host();
  return host.compare(QStringLiteral("localhost"), Qt::CaseInsensitive) == 0 ||
         QHostAddress(host).isLoopback();
}

AiApiProtocol NativeAiAgentRuntime::resolvedProtocol() const
{
  if (m_config.protocol != AiApiProtocol::Auto)
    return m_config.protocol;
  const QUrl url(m_config.baseUrl, QUrl::StrictMode);
  const QString lower = url.adjusted(QUrl::RemoveQuery | QUrl::StripTrailingSlash).toString().toLower();
  if (lower.contains(QStringLiteral("anthropic"))
      || lower.endsWith(QStringLiteral("/v1/messages"))) {
    return AiApiProtocol::Anthropic;
  }
  return AiApiProtocol::OpenAi;
}

QUrl NativeAiAgentRuntime::resolvedEndpointUrl() const
{
  QUrl url = aiEndpoint(m_config.baseUrl);
  if (!url.isValid())
    return {};

  // Append to the path only, preserving encoded path separators and query parameters.
  QString path = url.path(QUrl::FullyEncoded);
  while (path.endsWith(QLatin1Char('/')))
    path.chop(1);
  const bool anthropic = resolvedProtocol() == AiApiProtocol::Anthropic;
  const QString suffix = anthropic ? QStringLiteral("/messages") : QStringLiteral("/chat/completions");
  const QString fullSuffix = QStringLiteral("/v1") + suffix;
  if (!path.endsWith(anthropic ? fullSuffix : suffix, Qt::CaseInsensitive))
    path += path.endsWith(QStringLiteral("/v1"), Qt::CaseInsensitive) ? suffix : fullSuffix;
  url.setPath(path, QUrl::StrictMode);
  return url;
}

bool NativeAiAgentRuntime::start()
{
  if (m_running)
    return true;
  if (!configured()) {
    if (isCliProtocol(m_config.protocol)) {
      const auto resolved = aiResolveCliExecutable(m_config.protocol, m_config.baseUrl);
      emit chatError(QStringLiteral("未找到已登录的本机 %1 CLI：%2")
                         .arg(aiProtocolToString(m_config.protocol), resolved.detail));
    } else {
      emit chatError(QStringLiteral("请先在偏好设置中配置 AI API Key"));
    }
    return false;
  }
  m_running = true;
  emit stateChanged();
  emit runtimeReady(QString::fromLatin1(kRuntimeVersion));
  return true;
}

void NativeAiAgentRuntime::setActivityPhase(const QString &phase, const QString &text)
{
  if (phase == m_activityPhase && text == m_activityText)
    return;
  m_activityPhase = phase;
  m_activityText = text;
  emit activityChanged();
}

QString NativeAiAgentRuntime::friendlyToolLabel(const QString &toolName) const
{
  return AiMessageDecorate::toolLabel(AiMessageDecorate::prettyToolName(toolName));
}

void NativeAiAgentRuntime::stop()
{
  abortActiveRequest();
  settleCancelledToolCalls();
  const bool wasActive = m_running || m_busy;
  m_running = false;
  m_busy = false;
  m_turnDepth = 0;
  m_sawThinkingDelta = false;
  m_sawAssistantDelta = false;
  if (wasActive) {
    setActivityPhase(QString(), QString());
    emit stateChanged();
  }
}

bool NativeAiAgentRuntime::sendMessage(const QString &text)
{
  const QString trimmed = text.trimmed();
  if (trimmed.isEmpty())
    return false;
  if (!m_running && !start())
    return false;
  if (m_busy) {
    emit chatError(QStringLiteral("上一轮 AI 对话仍在进行中，请先等待完成或点击停止"));
    return false;
  }

  ConversationTurn userTurn;
  userTurn.role = QStringLiteral("user");
  userTurn.text = trimmed;
  m_history.append(std::move(userTurn));
  trimHistory();

  m_busy = true;
  m_turnDepth = 0;
  m_turnTimer.restart();
  emit stateChanged();

  dispatchNextModelCall();
  return true;
}

void NativeAiAgentRuntime::cancelTurn()
{
  if (!m_busy)
    return;
  abortActiveRequest();
  settleCancelledToolCalls();
  finishTurn(false);
}

void NativeAiAgentRuntime::settleCancelledToolCalls()
{
  if (!m_pendingTools.isEmpty())
  {
    ConversationTurn results;
    results.role = QStringLiteral("tool_results");
    results.toolResults = std::move(m_currentToolOutcomes);
    for (qsizetype i = results.toolResults.size(); i < m_pendingTools.size(); ++i)
    {
      const auto &call = m_pendingTools.at(i);
      ConversationTurn::ToolOutcome outcome;
      outcome.toolCallId = call.id;
      outcome.toolName = call.name;
      outcome.isError = true;
      outcome.contentJson = QStringLiteral(R"({"ok":false,"error":"Cancelled by user"})");
      results.toolResults.append(std::move(outcome));
    }
    m_history.append(std::move(results));
    trimHistory();
  }
  m_pendingTools.clear();
  m_pendingToolCursor = 0;
  m_currentToolOutcomes.clear();
  m_waitingPermission = false;
  m_waitingPermissionCallId = -1;
}

void NativeAiAgentRuntime::resetConversation()
{
  cancelTurn();
  m_history.clear();
  m_visionDisabledForSession = false;
  m_lastRequestHadImages = false;
  m_sessionId = QUuid::createUuid().toString(QUuid::WithoutBraces);
  emit conversationReset();
  emit stateChanged();
}

void NativeAiAgentRuntime::answerPermission(int callId, bool allow)
{
  if (!m_waitingPermission || callId != m_waitingPermissionCallId)
    return;
  m_waitingPermission = false;
  m_waitingPermissionCallId = -1;
  if (m_pendingToolCursor < 0 || m_pendingToolCursor >= m_pendingTools.size()) {
    finishTurn(true);
    return;
  }
  const ParsedToolCall call = m_pendingTools.at(m_pendingToolCursor);
  executeToolAndAdvance(call, !allow);
}

void NativeAiAgentRuntime::abortActiveRequest()
{
  ++m_requestToken;
  if (m_activeAbort) {
    auto fn = std::move(m_activeAbort);
    m_activeAbort = nullptr;
    fn();
  }
  if (m_activeReply) {
    QNetworkReply *reply = m_activeReply.data();
    m_activeReply.clear();
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
  }
}

QString NativeAiAgentRuntime::effectiveSystemPrompt() const
{
  return m_config.systemPrompt.trimmed().isEmpty()
      ? defaultSystemPrompt()
      : m_config.systemPrompt;
}

void NativeAiAgentRuntime::trimHistory()
{
  while (m_history.size() > kMaxHistoryMessages) {
    m_history.removeFirst();
    // Never leave an orphaned tool_results turn at the front of history.
    while (!m_history.isEmpty() && m_history.first().role != QLatin1String("user"))
      m_history.removeFirst();
  }
}

bool NativeAiAgentRuntime::thinkingEnabledForModel() const
{
  const QString lowerModel = m_config.model.toLower();
  return lowerModel.contains(QLatin1String("glm-5"))
      || lowerModel.contains(QLatin1String("glm-4.5"));
}

QJsonArray NativeAiAgentRuntime::buildAnthropicTools() const
{
  QJsonArray out;
  if (!m_registry)
    return out;
  for (const AppTool &tool : m_registry->tools()) {
    QJsonObject entry;
    entry.insert(QStringLiteral("name"), tool.name);
    entry.insert(QStringLiteral("description"), tool.description);
    QJsonObject schema = tool.inputSchema;
    if (!schema.contains(QStringLiteral("type")))
      schema.insert(QStringLiteral("type"), QStringLiteral("object"));
    entry.insert(QStringLiteral("input_schema"), schema);
    out.append(entry);
  }
  return out;
}

QJsonArray NativeAiAgentRuntime::buildOpenAiTools() const
{
  QJsonArray out;
  if (!m_registry)
    return out;
  for (const AppTool &tool : m_registry->tools()) {
    QJsonObject fn;
    fn.insert(QStringLiteral("name"), tool.name);
    fn.insert(QStringLiteral("description"), tool.description);
    QJsonObject schema = tool.inputSchema;
    if (!schema.contains(QStringLiteral("type")))
      schema.insert(QStringLiteral("type"), QStringLiteral("object"));
    fn.insert(QStringLiteral("parameters"), schema);

    QJsonObject entry;
    entry.insert(QStringLiteral("type"), QStringLiteral("function"));
    entry.insert(QStringLiteral("function"), fn);
    out.append(entry);
  }
  return out;
}

QJsonArray NativeAiAgentRuntime::buildAnthropicMessages() const
{
  QJsonArray msgs;
  m_lastRequestHadImages = false;
  int lastVisualTurn = -1;
  if (!m_visionDisabledForSession) {
    for (int i = m_history.size() - 1; i >= 0; --i) {
      if (m_history[i].role == QLatin1String("tool_results")) {
        for (const auto &res : m_history[i].toolResults) {
          if (!res.imageAttachments.isEmpty()) {
            lastVisualTurn = i;
            break;
          }
        }
        if (lastVisualTurn >= 0)
          break;
      }
    }
  }
  // The Anthropic contract requires strictly alternating roles. After a
  // failed turn the history can end in a user-role message, so merge any
  // consecutive user messages instead of emitting them back to back (the
  // official API merges them server-side; stricter compatible endpoints do not).
  const auto appendUserMessage = [&msgs](QJsonObject msg) {
    Q_ASSERT(msg.value(QStringLiteral("role")).toString() == QLatin1String("user"));
    if (!msgs.isEmpty()
        && msgs.last().toObject().value(QStringLiteral("role")).toString() == QLatin1String("user")) {
      QJsonObject last = msgs.last().toObject();
      const auto toBlocks = [](const QJsonValue &value) {
        QJsonArray arr;
        if (value.isArray()) {
          arr = value.toArray();
        } else if (value.isString()) {
          QJsonObject text;
          text.insert(QStringLiteral("type"), QStringLiteral("text"));
          text.insert(QStringLiteral("text"), value.toString());
          arr.append(text);
        }
        return arr;
      };
      QJsonArray merged = toBlocks(last.value(QStringLiteral("content")));
      for (const QJsonValue &block : toBlocks(msg.value(QStringLiteral("content"))))
        merged.append(block);
      last.insert(QStringLiteral("content"), merged);
      msgs.replace(msgs.size() - 1, last);
      return;
    }
    msgs.append(msg);
  };

  for (int turnIdx = 0; turnIdx < m_history.size(); ++turnIdx) {
    const ConversationTurn &turn = m_history[turnIdx];
    if (turn.role == QLatin1String("user")) {
      QJsonObject msg;
      msg.insert(QStringLiteral("role"), QStringLiteral("user"));
      msg.insert(QStringLiteral("content"), turn.text);
      appendUserMessage(std::move(msg));
    } else if (turn.role == QLatin1String("assistant")) {
      QJsonArray blocks;
      // Extended thinking requires replaying each assistant turn's thinking
      // blocks (with signature) before its text and tool_use blocks; dropping
      // them makes the next multi-turn request invalid on GLM endpoints.
      if (thinkingEnabledForModel()) {
        for (const QJsonValue &block : std::as_const(turn.thinkingBlocks))
          blocks.append(block);
      }
      if (!turn.text.isEmpty()) {
        QJsonObject tb;
        tb.insert(QStringLiteral("type"), QStringLiteral("text"));
        tb.insert(QStringLiteral("text"), turn.text);
        blocks.append(tb);
      }
      for (const ParsedToolCall &tc : turn.toolCalls) {
        QJsonObject ub;
        ub.insert(QStringLiteral("type"), QStringLiteral("tool_use"));
        ub.insert(QStringLiteral("id"), tc.id);
        ub.insert(QStringLiteral("name"), tc.name);
        ub.insert(QStringLiteral("input"), tc.input);
        blocks.append(ub);
      }
      QJsonObject msg;
      msg.insert(QStringLiteral("role"), QStringLiteral("assistant"));
      msg.insert(QStringLiteral("content"), blocks);
      msgs.append(msg);
    } else if (turn.role == QLatin1String("tool_results")) {
      QJsonArray blocks;
      for (const auto &res : turn.toolResults) {
        QJsonObject rb;
        rb.insert(QStringLiteral("type"), QStringLiteral("tool_result"));
        rb.insert(QStringLiteral("tool_use_id"), res.toolCallId);
        if (turnIdx == lastVisualTurn && !res.imageAttachments.isEmpty()) {
          m_lastRequestHadImages = true;
          QJsonArray contentBlocks;
          QJsonObject txt;
          txt.insert(QStringLiteral("type"), QStringLiteral("text"));
          txt.insert(QStringLiteral("text"), res.contentJson);
          contentBlocks.append(txt);
          for (const auto &img : res.imageAttachments) {
            QJsonObject src;
            src.insert(QStringLiteral("type"), QStringLiteral("base64"));
            src.insert(QStringLiteral("media_type"), QStringLiteral("image/png"));
            src.insert(QStringLiteral("data"), img.base64Png);
            QJsonObject ib;
            ib.insert(QStringLiteral("type"), QStringLiteral("image"));
            ib.insert(QStringLiteral("source"), src);
            contentBlocks.append(ib);
          }
          QJsonObject hint;
          hint.insert(QStringLiteral("type"), QStringLiteral("text"));
          hint.insert(QStringLiteral("text"),
                      QStringLiteral("Inspect these 4 rendered views (isometric, front, top, right) of the generated CAD part for proportion, disconnected features, or printability issues; call cad_update_params or rebuild if fixes are needed."));
          contentBlocks.append(hint);
          rb.insert(QStringLiteral("content"), contentBlocks);
        } else {
          rb.insert(QStringLiteral("content"), res.contentJson);
        }
        if (res.isError)
          rb.insert(QStringLiteral("is_error"), true);
        blocks.append(rb);
      }
      QJsonObject msg;
      msg.insert(QStringLiteral("role"), QStringLiteral("user"));
      msg.insert(QStringLiteral("content"), blocks);
      appendUserMessage(std::move(msg));
    }
  }
  return msgs;
}

QJsonArray NativeAiAgentRuntime::buildOpenAiMessages() const
{
  QJsonArray msgs;
  {
    QJsonObject sys;
    sys.insert(QStringLiteral("role"), QStringLiteral("system"));
    sys.insert(QStringLiteral("content"), effectiveSystemPrompt());
    msgs.append(sys);
  }
  m_lastRequestHadImages = false;
  int lastVisualTurn = -1;
  if (!m_visionDisabledForSession) {
    for (int i = m_history.size() - 1; i >= 0; --i) {
      if (m_history[i].role == QLatin1String("tool_results")) {
        for (const auto &res : m_history[i].toolResults) {
          if (!res.imageAttachments.isEmpty()) {
            lastVisualTurn = i;
            break;
          }
        }
        if (lastVisualTurn >= 0)
          break;
      }
    }
  }
  for (int turnIdx = 0; turnIdx < m_history.size(); ++turnIdx) {
    const ConversationTurn &turn = m_history[turnIdx];
    if (turn.role == QLatin1String("user")) {
      QJsonObject msg;
      msg.insert(QStringLiteral("role"), QStringLiteral("user"));
      msg.insert(QStringLiteral("content"), turn.text);
      msgs.append(msg);
    } else if (turn.role == QLatin1String("assistant")) {
      QJsonObject msg;
      msg.insert(QStringLiteral("role"), QStringLiteral("assistant"));
      if (!turn.text.isEmpty())
        msg.insert(QStringLiteral("content"), turn.text);
      else
        msg.insert(QStringLiteral("content"), QJsonValue::Null);
      if (!turn.toolCalls.isEmpty()) {
        QJsonArray tcs;
        for (const ParsedToolCall &tc : turn.toolCalls) {
          QJsonObject fn;
          fn.insert(QStringLiteral("name"), tc.name);
          fn.insert(QStringLiteral("arguments"),
                    QString::fromUtf8(QJsonDocument(tc.input).toJson(QJsonDocument::Compact)));
          QJsonObject item;
          item.insert(QStringLiteral("id"), tc.id);
          item.insert(QStringLiteral("type"), QStringLiteral("function"));
          item.insert(QStringLiteral("function"), fn);
          tcs.append(item);
        }
        msg.insert(QStringLiteral("tool_calls"), tcs);
      }
      msgs.append(msg);
    } else if (turn.role == QLatin1String("tool_results")) {
      QJsonArray visionParts;
      for (const auto &res : turn.toolResults) {
        QJsonObject msg;
        msg.insert(QStringLiteral("role"), QStringLiteral("tool"));
        msg.insert(QStringLiteral("tool_call_id"), res.toolCallId);
        msg.insert(QStringLiteral("content"), res.contentJson);
        msgs.append(msg);
        if (turnIdx == lastVisualTurn && !res.imageAttachments.isEmpty()) {
          for (const auto &img : res.imageAttachments) {
            QJsonObject urlObj;
            urlObj.insert(QStringLiteral("url"),
                          QStringLiteral("data:image/png;base64,") + img.base64Png);
            QJsonObject part;
            part.insert(QStringLiteral("type"), QStringLiteral("image_url"));
            part.insert(QStringLiteral("image_url"), urlObj);
            visionParts.append(part);
          }
        }
      }
      if (!visionParts.isEmpty()) {
        m_lastRequestHadImages = true;
        QJsonObject promptPart;
        promptPart.insert(QStringLiteral("type"), QStringLiteral("text"));
        promptPart.insert(QStringLiteral("text"),
                          QStringLiteral("4 rendered CAD views (isometric, front, top, right) for visual self-check. Inspect proportions, features, and printability; call cad_update_params or rebuild if needed."));
        visionParts.prepend(promptPart);
        QJsonObject vmsg;
        vmsg.insert(QStringLiteral("role"), QStringLiteral("user"));
        vmsg.insert(QStringLiteral("content"), visionParts);
        msgs.append(vmsg);
      }
    }
  }
  return msgs;
}

QByteArray NativeAiAgentRuntime::buildRequestPayload(AiApiProtocol proto) const
{
  QJsonObject root;
  root.insert(QStringLiteral("model"), m_config.model);
  root.insert(QStringLiteral("stream"), true);

  if (proto == AiApiProtocol::Anthropic) {
    root.insert(QStringLiteral("max_tokens"), 16384);
    if (thinkingEnabledForModel()) {
      // Cap extended thinking budget on GLM reasoning models so CAD tool calls
      // stay fast (~25-40s) instead of exhausting max_tokens inside thinking.
      QJsonObject thinking;
      thinking.insert(QStringLiteral("type"), QStringLiteral("enabled"));
      thinking.insert(QStringLiteral("budget_tokens"), 2048);
      root.insert(QStringLiteral("thinking"), thinking);
    }
    root.insert(QStringLiteral("system"), effectiveSystemPrompt());
    root.insert(QStringLiteral("messages"), buildAnthropicMessages());
    const QJsonArray tools = buildAnthropicTools();
    if (!tools.isEmpty())
      root.insert(QStringLiteral("tools"), tools);
  } else {
    root.insert(QStringLiteral("messages"), buildOpenAiMessages());
    const QJsonArray tools = buildOpenAiTools();
    if (!tools.isEmpty())
      root.insert(QStringLiteral("tools"), tools);
  }
  return QJsonDocument(root).toJson(QJsonDocument::Compact);
}

SseStreamCallbacks NativeAiAgentRuntime::streamCallbacksForToken(quint64 token)
{
  SseStreamCallbacks callbacks;
  callbacks.onTextDelta = [this, token](const QString &delta) {
    if (token != m_requestToken || !m_busy)
      return;
    if (!m_sawAssistantDelta) {
      m_sawAssistantDelta = true;
      setActivityPhase(QStringLiteral("streaming_text"), tr("正在生成回复..."));
    }
    emit assistantDelta(delta);
  };
  callbacks.onThinkingDelta = [this, token](const QString &delta) {
    if (token != m_requestToken || !m_busy)
      return;
    if (!m_sawThinkingDelta) {
      m_sawThinkingDelta = true;
      setActivityPhase(QStringLiteral("thinking"), tr("正在思考..."));
    }
    emit thinkingDelta(delta);
  };
  callbacks.onToolDraftStarted = [this, token](const QString &id, const QString &name) {
    if (token != m_requestToken || !m_busy)
      return;
    setActivityPhase(QStringLiteral("drafting_tool"),
                     tr("正在准备工具：%1...").arg(friendlyToolLabel(name)));
    emit toolDraftStarted(id, name);
  };
  callbacks.onToolDraftDelta = [this, token](const QString &id, const QString &name,
                                             int bytes, const QString &preview) {
    if (token != m_requestToken || !m_busy)
      return;
    emit toolDraftProgress(id, name, bytes, preview);
  };
  return callbacks;
}

void NativeAiAgentRuntime::dispatchNextModelCall()
{
  if (!m_busy || !m_running)
    return;
  if (++m_turnDepth > kMaxAgentTurns) {
    emit chatError(QStringLiteral("AI 工具调用步数超过上限（%1 轮），已安全中止").arg(kMaxAgentTurns));
    finishTurn(true);
    return;
  }

  m_activeProtocol = resolvedProtocol();
  m_sawThinkingDelta = false;
  m_sawAssistantDelta = false;
  m_responseFormat = ResponseFormat::Unknown;
  m_jsonResponse.clear();
  m_anthropicParser.reset();
  m_openAiParser.reset();
  // Local official CLI backends share the agent loop but stream NDJSON from a
  // subprocess instead of an HTTP request body.
  if (isCliProtocol(m_activeProtocol)) {
    dispatchCliModelCall();
    return;
  }

  // Immediate live feedback: the activity bar switches to "connecting" the
  // moment a request goes out instead of a silent wait.
  if (m_turnDepth > 1)
    setActivityPhase(QStringLiteral("connecting"),
                     tr("第 %1 轮 · 正在分析结果...").arg(m_turnDepth));
  else
    setActivityPhase(QStringLiteral("connecting"), tr("正在连接 AI 服务..."));

  const QUrl url = resolvedEndpointUrl();
  const QByteArray body = buildRequestPayload(m_activeProtocol);

  QList<QPair<QByteArray, QByteArray>> headers;
  headers.emplace_back(QByteArrayLiteral("Content-Type"), QByteArrayLiteral("application/json"));
  headers.emplace_back(QByteArrayLiteral("Accept"), QByteArrayLiteral("text/event-stream"));
  if (m_activeProtocol == AiApiProtocol::Anthropic) {
    if (!m_config.apiKey.isEmpty())
      headers.emplace_back(QByteArrayLiteral("x-api-key"), m_config.apiKey.toUtf8());
    headers.emplace_back(QByteArrayLiteral("anthropic-version"), QByteArrayLiteral("2023-06-01"));
  } else if (!m_config.apiKey.isEmpty()) {
    headers.emplace_back(QByteArrayLiteral("Authorization"),
                         QByteArrayLiteral("Bearer ") + m_config.apiKey.toUtf8());
  }

  const quint64 token = ++m_requestToken;
  auto onChunk = [this, token](const QByteArray &chunk) {
    if (token != m_requestToken || !m_busy)
      return;
    if (m_responseFormat == ResponseFormat::Unknown) {
      // Decide once, even when the first chunk contains only whitespace.
      for (char c : chunk) {
        if (c == ' ' || c == '\r' || c == '\n' || c == '\t')
          continue;
        m_responseFormat = c == '{' ? ResponseFormat::Json : ResponseFormat::Sse;
        break;
      }
      if (m_responseFormat == ResponseFormat::Unknown)
        return;
    }
    if (m_responseFormat == ResponseFormat::Json) {
      m_jsonResponse.append(chunk);
      return;
    }
    const SseStreamCallbacks callbacks = streamCallbacksForToken(token);
    if (m_activeProtocol == AiApiProtocol::Anthropic)
      m_anthropicParser.feed(chunk, callbacks);
    else
      m_openAiParser.feed(chunk, callbacks);
  };
  auto onFinished = [this, token](int httpStatus, const QString &networkError) {
    if (token != m_requestToken || !m_busy)
      return;
    onStreamCompleted(httpStatus, networkError);
  };

  if (m_testSender) {
    m_activeAbort = m_testSender(url, headers, body, std::move(onChunk), std::move(onFinished));
    return;
  }

  QNetworkRequest req(url);
  for (const auto &kv : headers)
    req.setRawHeader(kv.first, kv.second);
  req.setTransferTimeout(180000);

  QNetworkReply *reply = m_nam->post(req, body);
  m_activeReply = reply;

  connect(reply, &QNetworkReply::readyRead, this, [reply, onChunk]() {
    const QByteArray bytes = reply->readAll();
    if (!bytes.isEmpty())
      onChunk(bytes);
  });
  connect(reply, &QNetworkReply::finished, this, [this, reply, token, onChunk, onFinished]() {
    if (m_activeReply == reply)
      m_activeReply.clear();
    const QByteArray tail = reply->readAll();
    if (!tail.isEmpty() && token == m_requestToken)
      onChunk(tail);
    const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QString netErr = (reply->error() != QNetworkReply::NoError)
        ? reply->errorString()
        : QString();
    reply->deleteLater();
    onFinished(httpStatus, netErr);
  });
}

// ── Local official CLI backends (codex / claude / agy subprocess) ───────────

void NativeAiAgentRuntime::dispatchCliModelCall()
{
  m_cliParser->reset();
  if (m_turnDepth > 1)
    setActivityPhase(QStringLiteral("connecting"),
                     tr("第 %1 轮 · 正在分析结果...").arg(m_turnDepth));
  else
    setActivityPhase(QStringLiteral("connecting"), tr("正在调用本机 CLI..."));

  const auto resolved = aiResolveCliExecutable(m_activeProtocol, m_config.baseUrl);
  if (!resolved.ok) {
    emit chatError(QStringLiteral("未找到已登录的本机 %1 CLI：%2")
                       .arg(aiProtocolToString(m_activeProtocol), resolved.detail));
    finishTurn(true);
    return;
  }
  const AiCliInvocation invocation = aiBuildCliInvocation(
      m_activeProtocol, resolved.program, m_config.model, buildCliPrompt());

  const quint64 token = ++m_requestToken;
  auto onChunk = [this, token](const QByteArray &chunk) {
    if (token != m_requestToken || !m_busy)
      return;
    m_cliParser->feed(chunk, streamCallbacksForToken(token));
  };
  auto onFinished = [this, token](int exitCode, const QString &errorText) {
    if (token != m_requestToken || !m_busy)
      return;
    onCliTurnCompleted(exitCode, errorText);
  };

  if (m_testCliRunner) {
    m_activeAbort = m_testCliRunner(invocation, std::move(onChunk), std::move(onFinished));
    return;
  }
  m_activeAbort = runCliProcess(invocation, std::move(onChunk), std::move(onFinished));
}

NativeAiAgentRuntime::AbortCallback NativeAiAgentRuntime::runCliProcess(
    const AiCliInvocation &invocation, ChunkCallback onChunk, FinishedCallback onFinished)
{
  auto *process = new QProcess(this);
  const auto stderrTail = std::make_shared<QByteArray>();
  connect(process, &QProcess::readyReadStandardOutput, process, [process, onChunk]() {
    const QByteArray bytes = process->readAllStandardOutput();
    if (!bytes.isEmpty())
      onChunk(bytes);
  });
  connect(process, &QProcess::readyReadStandardError, process, [process, stderrTail]() {
    *stderrTail += process->readAllStandardError();
  });
  connect(process, &QProcess::finished, process,
          [process, stderrTail, onFinished](int exitCode, QProcess::ExitStatus status) {
            process->deleteLater();
            if (exitCode == 0 && status == QProcess::NormalExit) {
              onFinished(0, {});
              return;
            }
            QString message = QStringLiteral("本机 CLI 进程异常退出（%1）")
                                  .arg(status == QProcess::CrashExit
                                           ? QStringLiteral("crash")
                                           : QStringLiteral("exit code %1").arg(exitCode));
            const QString tail = QString::fromUtf8(stderrTail->right(600)).trimmed();
            if (!tail.isEmpty())
              message += QStringLiteral(":\n%1").arg(tail);
            onFinished(exitCode, message);
          });
  connect(process, &QProcess::errorOccurred, process,
          [process, onFinished, program = invocation.program](QProcess::ProcessError error) {
            if (error != QProcess::FailedToStart)
              return; // Crash errors surface through finished(CrashExit) instead.
            process->deleteLater();
            onFinished(-1, QStringLiteral("无法启动本机 CLI 进程：%1").arg(program));
          });
  process->start(invocation.program, invocation.arguments);
  // The prompt travels over stdin; closing the write channel ends the input.
  if (!invocation.stdinPayload.isEmpty()) {
    connect(process, &QProcess::started, process, [process, invocation]() {
      process->write(invocation.stdinPayload);
      process->closeWriteChannel();
    });
  }
  // Hard timeout: a hung CLI turn (network stall inside the CLI, etc.) is
  // killed after 10 minutes and surfaces as a crash exit with its stderr tail.
  QTimer::singleShot(600000, process, [process]() {
    if (process->state() != QProcess::NotRunning)
      process->kill();
  });
  // Abort: graceful SIGTERM first, hard SIGKILL fallback after 3 s. The
  // QPointer guard keeps the callback safe when the turn already finished.
  const QPointer<QProcess> guard(process);
  return [guard]() {
    if (!guard)
      return;
    guard->terminate();
    QTimer::singleShot(3000, guard.data(), &QProcess::kill);
  };
}

void NativeAiAgentRuntime::onCliTurnCompleted(int exitCode, const QString &errorText)
{
  if (exitCode != 0 || !errorText.isEmpty()) {
    emit chatError(errorText.isEmpty()
                       ? QStringLiteral("本机 CLI 进程异常退出（exit code %1）").arg(exitCode)
                       : errorText);
    finishTurn(true);
    return;
  }
  handleParsedTurn(m_cliParser->finalize());
}

QByteArray NativeAiAgentRuntime::buildCliPrompt() const
{
  QString prompt;
  prompt += effectiveSystemPrompt();
  prompt += QStringLiteral(
      "\n\n# EmberSlice 工具调用协议（本机 CLI 模式）\n"
      "你当前以非交互模式作为 EmberSlice（Qt6 3D 打印切片软件）的内置助手运行。"
      "不要使用本 CLI 自带的内置工具（shell、文件读写等），不要直接操作文件系统；"
      "控制软件只能通过在回复文本中输出工具调用信封：\n"
      "<emberslice_tool_call>{\"name\":\"工具名\",\"input\":{参数}}</emberslice_tool_call>\n"
      "规则：\n"
      "- 每个信封内是一个 JSON 对象；一次回复可以输出多个信封。\n"
      "- 应用会依次执行信封中的工具，并把结果以 [Tool Result] 块附加到下一轮输入中。\n"
      "- 全部工具执行完毕并拿到结果后，输出面向用户的最终回复（不再包含信封）。\n\n");
  if (m_registry && !m_registry->tools().empty()) {
    prompt += QStringLiteral("可用工具：\n");
    for (const AppTool &tool : m_registry->tools()) {
      prompt += QStringLiteral("- %1：%2 参数 schema：%3\n")
                    .arg(tool.name,
                         tool.description,
                         QString::fromUtf8(
                             QJsonDocument(tool.inputSchema).toJson(QJsonDocument::Compact)));
    }
    prompt += QLatin1Char('\n');
  }
  prompt += QStringLiteral("# 对话记录\n");
  for (const ConversationTurn &turn : m_history) {
    if (turn.role == QLatin1String("user")) {
      prompt += QStringLiteral("## User\n%1\n").arg(turn.text);
    } else if (turn.role == QLatin1String("assistant")) {
      prompt += QStringLiteral("## Assistant\n");
      if (!turn.text.trimmed().isEmpty())
        prompt += turn.text + QLatin1Char('\n');
      if (!turn.toolCalls.isEmpty()) {
        QStringList executed;
        for (const ParsedToolCall &call : turn.toolCalls)
          executed << QStringLiteral("%1（call %2）").arg(call.name, call.id);
        prompt += QStringLiteral("（本轮已发起工具调用：%1）\n").arg(executed.join(QLatin1String("、")));
      }
    } else if (turn.role == QLatin1String("tool_results")) {
      for (const auto &res : turn.toolResults) {
        prompt += QStringLiteral("[Tool Result] tool=%1 call=%2\n%3\n")
                      .arg(res.toolName, res.toolCallId, res.contentJson);
        if (!res.imageAttachments.isEmpty()) {
          QStringList labels;
          for (const auto &att : res.imageAttachments)
            labels << att.label;
          // CLI text transport cannot carry base64 image payloads; the model
          // still sees the geometry checks in the JSON and the render labels.
          prompt += QStringLiteral("[四视图渲染已生成：%1；CLI 文本模式不携带图像数据，请依据 JSON 中的几何检查判断]\n")
                        .arg(labels.join(QLatin1String("、")));
        }
      }
    }
  }
  prompt += QStringLiteral(
      "\n现在请输出本轮回复：如需调用工具，先输出工具调用信封；无需工具时直接输出最终回复。\n");
  return prompt.toUtf8();
}

QString NativeAiAgentRuntime::composeInvalidResponseMessage(const SseTurnParseResult &parsed,
                                                            int httpStatus) const
{
  if (!parsed.errorMessage.trimmed().isEmpty())
    return parsed.errorMessage.trimmed();

  QString detail;
  const QString stop = parsed.stopReason.trimmed();
  const bool truncated = stop == QLatin1String("max_tokens")
      || stop == QLatin1String("length");
  if (truncated)
    detail = tr("输出在 stop_reason=%1 处被截断，未包含可见回复或工具调用").arg(stop);
  else if (parsed.diagnostic == QLatin1String("invalid_tool_call"))
    detail = tr("工具调用块缺少名称或参数");
  else if (parsed.diagnostic == QLatin1String("reasoning_only"))
    detail = tr("模型仅返回了思考内容，未包含可见回复或工具调用");
  else if (!stop.isEmpty())
    detail = tr("stop_reason=%1，未返回任何文本或工具调用").arg(stop);

  if (detail.isEmpty() && m_responseFormat == ResponseFormat::Json) {
    if (m_jsonResponse.trimmed().isEmpty())
      detail = tr("HTTP %1，未收到任何响应数据").arg(httpStatus);
    else
      detail = tr("HTTP %1，响应体片段：%2")
                   .arg(httpStatus)
                   .arg(QString::fromUtf8(m_jsonResponse.left(240)));
  } else if (detail.isEmpty()) {
    detail = tr("未收到任何可见内容");
  }
  return tr("AI 服务返回了空白或无效的响应（%1）").arg(detail);
}

void NativeAiAgentRuntime::onStreamCompleted(int httpStatus, const QString &networkError)
{
  if (!networkError.isEmpty() || (httpStatus > 0 && httpStatus >= 400)) {
    // Graceful multimodal fallback: if a text-only model/endpoint rejects a
    // 4-view image attachment with HTTP 400/422, disable vision attachments
    // for this session and transparently retry the turn in text-only mode.
    if (m_lastRequestHadImages && !m_visionDisabledForSession &&
        (httpStatus == 400 || httpStatus == 422)) {
      m_visionDisabledForSession = true;
      m_lastRequestHadImages = false;
      if (m_turnDepth > 0)
        --m_turnDepth;
      dispatchNextModelCall();
      return;
    }
    QString serverMessage = extractHttpErrorMessage(m_jsonResponse, httpStatus, networkError);
    if (m_jsonResponse.trimmed().isEmpty()) {
      // SSE-framed failures carry their error event inside the stream parser,
      // not in the buffered JSON body.
      const SseTurnParseResult partial = m_activeProtocol == AiApiProtocol::Anthropic
          ? m_anthropicParser.finalize() : m_openAiParser.finalize();
      if (!partial.errorMessage.trimmed().isEmpty())
        serverMessage = QStringLiteral("HTTP %1: %2")
                            .arg(httpStatus)
                            .arg(partial.errorMessage.trimmed());
    }
    emit chatError(serverMessage);
    finishTurn(true);
    return;
  }

  const SseTurnParseResult parsed = m_responseFormat == ResponseFormat::Json
      ? parseJsonResponse(m_jsonResponse, m_activeProtocol)
      : (m_activeProtocol == AiApiProtocol::Anthropic
          ? m_anthropicParser.finalize() : m_openAiParser.finalize());
  const QString invalidMessage = composeInvalidResponseMessage(parsed, httpStatus);
  m_jsonResponse.clear();
  if (parsed.hasError || (parsed.assistantText.trimmed().isEmpty() && parsed.toolCalls.isEmpty())) {
    emit chatError(invalidMessage);
    finishTurn(true);
    return;
  }
  handleParsedTurn(parsed);
}

// Shared tail of both transports: a fully parsed model turn (assistant text,
// tool calls) enters history and either ends the user turn or opens the tool
// execution queue. Guards against stale tokens so a cancelled turn cannot
// append history after finishTurn().
void NativeAiAgentRuntime::handleParsedTurn(const SseTurnParseResult &parsed)
{
  if (!parsed.assistantText.isEmpty()) {
    const quint64 token = m_requestToken;
    emit assistantTextChanged(parsed.assistantText);
    if (token != m_requestToken || !m_busy)
      return;
  }

  ConversationTurn assistantTurn;
  assistantTurn.role = QStringLiteral("assistant");
  assistantTurn.text = parsed.assistantText;
  assistantTurn.toolCalls = parsed.toolCalls;
  assistantTurn.thinkingBlocks = parsed.thinkingBlocks;
  if (!assistantTurn.text.isEmpty() || !assistantTurn.toolCalls.isEmpty())
    m_history.append(std::move(assistantTurn));

  if (parsed.toolCalls.isEmpty()) {
    finishTurn(false);
    return;
  }

  m_pendingTools = parsed.toolCalls;
  m_pendingToolCursor = 0;
  m_currentToolOutcomes.clear();
  processNextPendingTool();
}

bool NativeAiAgentRuntime::isToolDestructive(const QString &toolName) const
{
  if (!m_registry)
    return false;
  for (const AppTool &tool : m_registry->tools()) {
    if (tool.name == toolName)
      return tool.destructive;
  }
  return false;
}

void NativeAiAgentRuntime::processNextPendingTool()
{
  if (!m_busy)
    return;
  if (m_pendingToolCursor >= m_pendingTools.size()) {
    ConversationTurn resultsTurn;
    resultsTurn.role = QStringLiteral("tool_results");
    resultsTurn.toolResults = m_currentToolOutcomes;
    m_history.append(std::move(resultsTurn));
    trimHistory();
    m_pendingTools.clear();
    m_pendingToolCursor = 0;
    m_currentToolOutcomes.clear();
    dispatchNextModelCall();
    return;
  }

  const ParsedToolCall call = m_pendingTools.at(m_pendingToolCursor);
  const quint64 token = m_requestToken;
  setActivityPhase(QStringLiteral("executing_tool"),
                   tr("正在执行：%1...").arg(friendlyToolLabel(call.name)));
  emit toolUseStarted(call.id, call.name, call.input);
  if (token != m_requestToken || !m_busy)
    return;

  if (isToolDestructive(call.name)) {
    m_waitingPermission = true;
    m_waitingPermissionCallId = m_nextPermissionCallId++;
    setActivityPhase(QStringLiteral("waiting_permission"), tr("等待确认操作..."));
    emit permissionRequested(m_waitingPermissionCallId, call.name, call.input);
    return;
  }

  executeToolAndAdvance(call, false);
}

void NativeAiAgentRuntime::executeToolAndAdvance(const ParsedToolCall &call, bool deniedByUser)
{
  ConversationTurn::ToolOutcome outcome;
  outcome.toolCallId = call.id;
  outcome.toolName = call.name;
  const quint64 token = m_requestToken;
  QString displayResult;

  // CAD builds run the sandbox + 4-view capture synchronously on the GUI
  // thread; surface the stage up front (no re-entrant processEvents) so the
  // tool card carries an honest stage line, then report duration on finish.
  if (!deniedByUser
      && (call.name == QLatin1String("cad_build_parametric")
          || call.name == QLatin1String("cad_update_params"))) {
    emit toolProgressText(call.id, tr("正在运行参数化沙盒构建几何并渲染四视图..."));
  }

  if (deniedByUser) {
    QJsonObject obj;
    obj.insert(QStringLiteral("ok"), false);
    obj.insert(QStringLiteral("error"), QStringLiteral("User denied destructive action"));
    outcome.contentJson = QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    outcome.isError = true;
    displayResult = QStringLiteral("用户已拒绝此操作");
  } else if (!m_registry) {
    QJsonObject obj;
    obj.insert(QStringLiteral("ok"), false);
    obj.insert(QStringLiteral("error"), QStringLiteral("Tool registry unavailable"));
    outcome.contentJson = QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
    outcome.isError = true;
    displayResult = QStringLiteral("工具注册表不可用");
  } else {
    const AppToolResult res = m_registry->execute(call.name, call.input);
    outcome.contentJson = QString::fromUtf8(
        QJsonDocument(res.toJson()).toJson(QJsonDocument::Compact));
    outcome.isError = !res.ok;
    for (const auto &att : res.imageAttachments)
      outcome.imageAttachments.append(ConversationTurn::VisualAttachment{att.label, att.base64Png});
    displayResult = outcome.contentJson;
  }

  if (token != m_requestToken || !m_busy)
    return;

  const bool ok = !outcome.isError;
  m_currentToolOutcomes.append(std::move(outcome));
  ++m_pendingToolCursor;
  emit toolUseFinished(call.id, ok, displayResult);
  if (token == m_requestToken)
    processNextPendingTool();
}

void NativeAiAgentRuntime::finishTurn(bool isError)
{
  const int elapsed = m_turnTimer.isValid() ? int(m_turnTimer.elapsed()) : 0;
  m_busy = false;
  m_turnDepth = 0;
  m_sawThinkingDelta = false;
  m_sawAssistantDelta = false;
  // The transport finished (or was aborted); drop any stale abort hook so a
  // later stop()/resetConversation() cannot invoke a dead transport.
  m_activeAbort = nullptr;
  setActivityPhase(QString(), QString());
  emit stateChanged();
  emit turnFinished(isError, elapsed, m_sessionId);
}

} // namespace OWzx
