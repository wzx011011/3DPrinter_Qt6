#include "core/ai/AiCliAdapter.h"

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QNetworkProxyFactory>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>

#include <string_view>
#include <utility>

namespace OWzx {

namespace {

constexpr auto kEnvelopeOpen = std::string_view("<emberslice_tool_call>");
constexpr auto kEnvelopeClose = std::string_view("</emberslice_tool_call>");

const QString &envelopeOpen()
{
  static const QString s = QString::fromLatin1(kEnvelopeOpen.data(), int(kEnvelopeOpen.size()));
  return s;
}

const QString &envelopeClose()
{
  static const QString s = QString::fromLatin1(kEnvelopeClose.data(), int(kEnvelopeClose.size()));
  return s;
}

QString cliBinaryName(AiApiProtocol protocol)
{
  if (protocol == AiApiProtocol::CliCodex)
    return QStringLiteral("codex");
  if (protocol == AiApiProtocol::CliClaude)
    return QStringLiteral("claude");
  return QStringLiteral("agy");
}

// Concatenates text content from a string or a typed-parts content array
// (OpenAI Responses / Claude message payload variants).
QString textFromContent(const QJsonValue &content)
{
  if (content.isString())
    return content.toString();
  if (!content.isArray())
    return {};
  QString out;
  for (const QJsonValue &part : content.toArray()) {
    const QJsonObject partObj = part.toObject();
    if (partObj.value(QStringLiteral("type")).toString() == QLatin1String("text"))
      out += partObj.value(QStringLiteral("text")).toString();
  }
  return out;
}

// Shared body of aiFormatProxyUrl: "[user:pass@]host:port" behind `scheme`.
QString formatProxyUrlWithScheme(const QString &scheme, const QNetworkProxy &proxy)
{
  QString url = scheme + QStringLiteral("://");
  const QString user = proxy.user();
  if (!user.isEmpty()) {
    url += QString::fromUtf8(QUrl::toPercentEncoding(user));
    if (!proxy.password().isEmpty())
      url += QLatin1Char(':') + QString::fromUtf8(QUrl::toPercentEncoding(proxy.password()));
    url += QLatin1Char('@');
  }
  url += proxy.hostName().trimmed() + QLatin1Char(':') + QString::number(proxy.port());
  return url;
}

} // namespace

// ── Protocol mapping ────────────────────────────────────────────────────────

QString aiProtocolToString(AiApiProtocol protocol)
{
  switch (protocol) {
  case AiApiProtocol::Anthropic:
    return QStringLiteral("anthropic");
  case AiApiProtocol::OpenAi:
    return QStringLiteral("openai");
  case AiApiProtocol::CliCodex:
    return QStringLiteral("codex-cli");
  case AiApiProtocol::CliClaude:
    return QStringLiteral("claude-cli");
  case AiApiProtocol::CliAgy:
    return QStringLiteral("agy-cli");
  case AiApiProtocol::Auto:
    break;
  }
  return QStringLiteral("auto");
}

AiApiProtocol aiProtocolFromString(const QString &value)
{
  const QString v = value.trimmed();
  if (v == QLatin1String("anthropic"))
    return AiApiProtocol::Anthropic;
  if (v == QLatin1String("openai"))
    return AiApiProtocol::OpenAi;
  if (v == QLatin1String("codex-cli"))
    return AiApiProtocol::CliCodex;
  if (v == QLatin1String("claude-cli"))
    return AiApiProtocol::CliClaude;
  if (v == QLatin1String("agy-cli"))
    return AiApiProtocol::CliAgy;
  return AiApiProtocol::Auto;
}

bool isKnownProtocolString(const QString &value)
{
  return value.trimmed() == aiProtocolToString(aiProtocolFromString(value));
}

bool isCliProtocol(AiApiProtocol protocol)
{
  return protocol == AiApiProtocol::CliCodex || protocol == AiApiProtocol::CliClaude ||
         protocol == AiApiProtocol::CliAgy;
}

bool isCliProtocolString(const QString &value)
{
  return isCliProtocol(aiProtocolFromString(value));
}

// ── Executable resolution ───────────────────────────────────────────────────

AiCliResolvedExecutable aiResolveCliExecutable(AiApiProtocol protocol, const QString &customPath)
{
  AiCliResolvedExecutable out;
  const QString binary = cliBinaryName(protocol);
  const QString custom = customPath.trimmed();
  if (!custom.isEmpty()) {
    const QFileInfo info(custom);
    if (info.isFile() && info.isExecutable()) {
      out.ok = true;
      out.program = info.absoluteFilePath();
      return out;
    }
    out.detail = QStringLiteral("自定义 CLI 路径不是可执行文件：%1").arg(custom);
    return out;
  }
  const QString fromPath = QStandardPaths::findExecutable(binary);
  if (!fromPath.isEmpty()) {
    out.ok = true;
    out.program = fromPath;
    return out;
  }
  const QStringList fallbackDirs = {
      QStringLiteral("/opt/homebrew/bin"),
      QStringLiteral("/usr/local/bin"),
      QDir::home().filePath(QStringLiteral(".local/bin")),
      QStringLiteral("/usr/bin"),
      QStringLiteral("/bin"),
  };
  for (const QString &dir : fallbackDirs) {
    const QFileInfo info(QDir(dir).filePath(binary));
    if (info.isFile() && info.isExecutable()) {
      out.ok = true;
      out.program = info.absoluteFilePath();
      return out;
    }
  }
  out.detail = QStringLiteral("PATH 及常见目录（/opt/homebrew/bin、/usr/local/bin、~/.local/bin）中未找到 %1")
                   .arg(binary);
  return out;
}

// ── Invocation construction ─────────────────────────────────────────────────

AiCliInvocation aiBuildCliInvocation(AiApiProtocol protocol, const QString &program,
                                     const QString &model, const QByteArray &prompt)
{
  AiCliInvocation inv;
  inv.protocol = protocol;
  inv.program = program;
  const QString m = model.trimmed();
  if (protocol == AiApiProtocol::CliCodex) {
    // codex exec --json: non-interactive JSONL stream; "-" reads the prompt
    // from stdin. --skip-git-repo-check keeps exec usable from any app cwd;
    // the sandbox default stays read-only.
    inv.arguments << QStringLiteral("exec")
                  << QStringLiteral("--json")
                  << QStringLiteral("--skip-git-repo-check");
    if (!m.isEmpty())
      inv.arguments << QStringLiteral("-m") << m;
    inv.arguments << QStringLiteral("-");
  } else if (protocol == AiApiProtocol::CliClaude) {
    // claude -p with stream-json: documented non-interactive print mode;
    // --verbose is required by the CLI when --output-format stream-json.
    inv.arguments << QStringLiteral("-p")
                  << QStringLiteral("--output-format") << QStringLiteral("stream-json")
                  << QStringLiteral("--verbose");
    if (!m.isEmpty())
      inv.arguments << QStringLiteral("--model") << m;
  } else if (protocol == AiApiProtocol::CliAgy) {
    // agy takes the prompt as the VALUE of -p, not via stdin: passing
    // ["-p", "--output-format", ...] makes agy read "--output-format" as the
    // prompt and fail immediately ("Error: -p took ... as its prompt"). The
    // prompt therefore travels as the final -p argument and stdin stays empty.
    inv.arguments << QStringLiteral("--output-format") << QStringLiteral("stream-json")
                  << QStringLiteral("--disable-slash-commands");
    if (!m.isEmpty())
      inv.arguments << QStringLiteral("--model") << m;
    inv.arguments << QStringLiteral("-p") << QString::fromUtf8(prompt);
    return inv; // stdinPayload stays empty; skip the shared stdin assignment.
  }
  inv.stdinPayload = prompt;
  return inv;
}

namespace {

// A single typed response avoids asking the model to quote an entire CAD
// script inside an XML envelope, or to call a tool in Codex itself.
constexpr char referenceSchema[] = R"({
  "type":"object","additionalProperties":false,
  "required":["name","engine","title","script","message"],
  "properties":{
    "name":{"type":"string","enum":["cad_build_parametric","reply"]},
    "engine":{"type":"string","enum":["build123d","threejs"]},
    "title":{"type":"string"},
    "script":{"type":"string"},
    "message":{"type":"string"}
  }
})";

bool writePrivateFile(const QString &path, const QByteArray &bytes)
{
  QFile file(path);
  return file.open(QIODevice::WriteOnly | QIODevice::NewOnly, QFile::ReadOwner | QFile::WriteOwner)
      && file.write(bytes) == bytes.size() && file.flush();
}

bool writeReferencePng(const QString &path, const QString &base64)
{
  if (base64.isEmpty() || base64.size() > 12 * 1024 * 1024)
    return false;
  auto png = QByteArray::fromBase64(base64.toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
  // Verify every raster before starting Codex. An unreadable attachment can
  // otherwise be skipped by the CLI while it still submits the prompt.
  QBuffer buffer(&png);
  if (!buffer.open(QIODevice::ReadOnly))
    return false;
  QImageReader reader(&buffer, "png");
  reader.setAutoDetectImageFormat(false);
  const auto size = reader.size();
  return !size.isEmpty() && size.width() <= 4096 && size.height() <= 4096
      && !reader.read().isNull() && writePrivateFile(path, png);
}

SseTurnParseResult parseReferenceAnswer(const QString &text)
{
  const auto obj = QJsonDocument::fromJson(text.toUtf8()).object();
  SseTurnParseResult result;
  result.hasError = true;
  if (obj.size() != 5 || !obj.value("title").isString() || !obj.value("message").isString()
      || !obj.value("script").isString())
    return result;
  const auto engine = obj.value("engine").toString();
  if (engine != "build123d" && engine != "threejs")
    return result;
  const auto name = obj.value("name").toString();
  const auto script = obj.value("script").toString();
  if (name == "cad_build_parametric" && !script.trimmed().isEmpty()) {
    ParsedToolCall call;
    call.id = QStringLiteral("cli_call_1");
    call.name = name;
    call.input = {{"engine", engine}, {"script", script}, {"name", obj.value("title")}};
    result.toolCalls.append(std::move(call));
  } else if (name == "reply" && script.isEmpty()) {
    result.assistantText = obj.value("message").toString().trimmed();
    if (result.assistantText.isEmpty())
      return result;
  } else {
    return result;
  }
  result.hasError = false;
  result.stopReason = QStringLiteral("end_turn");
  return result;
}

} // namespace

void aiPrepareCodexReference(QPromise<AiCliReferenceRequest> &job, AiCliInvocation invocation,
                            const QList<NativeAiAgentRuntime::VisualAttachment> &images)
{
  if (job.isCanceled() || images.isEmpty() || images.size() > 8
      || invocation.protocol != AiApiProtocol::CliCodex
      || invocation.arguments.isEmpty() || invocation.arguments.last() != "-")
    return;
  auto dir = std::make_shared<QTemporaryDir>(QDir::temp().filePath("emberslice-XXXXXX"));
  if (!dir->isValid())
    return;
  invocation.workingDirectory = dir->path();
  const auto schema = dir->filePath("response.json");
  if (!writePrivateFile(schema, QByteArray::fromRawData(referenceSchema, sizeof(referenceSchema) - 1)))
    return;

  auto &args = invocation.arguments;
  args.removeLast();
  const auto resolveEffort = [&invocation]() -> QString {
    const QString env = qEnvironmentVariable("OWZX_CODEX_CAD_EFFORT").trimmed().toLower();
    if (env == QLatin1String("low") || env == QLatin1String("medium")
        || env == QLatin1String("high"))
      return env;
    // Follow-up visual self-check / repair turns default to "medium" for fast
    // multi-round iteration; initial reference turn 1 keeps "high" (matching
    // referenceDestination() and AppToolTests).
    const bool isFollowUp = invocation.stdinPayload.contains("\"previousBuild\":")
                            || invocation.stdinPayload.contains("\"result\":");
    return isFollowUp ? QStringLiteral("medium") : QStringLiteral("high");
  };
  const QString effortArg = QStringLiteral("model_reasoning_effort=\"%1\"").arg(resolveEffort());
  args << "--ignore-user-config" << "--ignore-rules" << "--ephemeral" << "--sandbox" << "read-only"
       << "-c" << "project_doc_max_bytes=0" << "-c" << "mcp_servers={}"
       << "-c" << "web_search=\"disabled\"" << "-c" << effortArg
       << "--enable" << "skip_host_skill_discovery" << "--output-schema" << schema;
  for (const auto feature : {"shell_tool", "unified_exec", "apps", "plugins", "hooks",
                             "multi_agent", "multi_agent_v2", "browser_use", "computer_use",
                             "image_generation", "view_image", "memories", "unified_exec_tty",
                             "shell_snapshot", "code_mode", "workspace_dependencies"})
    args << "--disable" << feature;
  int index = 0;
  for (const auto &image : images) {
    const auto path = dir->filePath(QStringLiteral("image%1.png").arg(++index));
    if (job.isCanceled() || !writeReferencePng(path, image.base64Png))
      return;
    args << "-i" << path;
  }
  args << "-";
  job.addResult(AiCliReferenceRequest{std::move(invocation), std::move(dir)});
}

// ── CLI subprocess environment (system proxy bridging) ──────────────────────

QString aiFormatProxyUrl(const QNetworkProxy &proxy)
{
  const QString host = proxy.hostName().trimmed();
  if (host.isEmpty() || proxy.port() <= 0)
    return {};
  if (proxy.type() == QNetworkProxy::HttpProxy)
    return formatProxyUrlWithScheme(QStringLiteral("http"), proxy);
  if (proxy.type() == QNetworkProxy::Socks5Proxy)
    return formatProxyUrlWithScheme(QStringLiteral("socks5"), proxy);
  return {}; // NoProxy / caching proxies have no env-var representation here.
}

QProcessEnvironment aiBuildCliProcessEnvironment(const QProcessEnvironment &baseEnv)
{
  QProcessEnvironment env = baseEnv;
  const bool hasHttp = env.contains(QStringLiteral("HTTP_PROXY")) ||
                       env.contains(QStringLiteral("http_proxy"));
  const bool hasHttps = env.contains(QStringLiteral("HTTPS_PROXY")) ||
                        env.contains(QStringLiteral("https_proxy"));
  const bool hasAll =
      env.contains(QStringLiteral("ALL_PROXY")) || env.contains(QStringLiteral("all_proxy"));
  if (hasHttp && hasHttps)
    return env; // Shell-provided proxy vars win; never override them.

  // A .app bundle launched from Finder inherits no shell profile, so the OS
  // proxy (System Settings → Network → Proxies) is invisible to Go/Node CLIs.
  const QList<QNetworkProxy> proxies = QNetworkProxyFactory::systemProxyForQuery(
      QNetworkProxyQuery(QUrl(QStringLiteral("https://example.com"))));
  const QString url = proxies.isEmpty() ? QString() : aiFormatProxyUrl(proxies.first());
  if (url.isEmpty())
    return env;
  const QNetworkProxy proxy = proxies.first();
  if (proxy.type() == QNetworkProxy::Socks5Proxy) {
    if (!hasAll) {
      env.insert(QStringLiteral("ALL_PROXY"), url);
      env.insert(QStringLiteral("all_proxy"), url);
    }
    if (!hasHttps) {
      env.insert(QStringLiteral("HTTPS_PROXY"), url);
      env.insert(QStringLiteral("https_proxy"), url);
    }
  } else {
    if (!hasHttp) {
      env.insert(QStringLiteral("HTTP_PROXY"), url);
      env.insert(QStringLiteral("http_proxy"), url);
    }
    if (!hasHttps) {
      env.insert(QStringLiteral("HTTPS_PROXY"), url);
      env.insert(QStringLiteral("https_proxy"), url);
    }
  }
  return env;
}

// ── AiCliNdjsonParser ───────────────────────────────────────────────────────

void AiCliNdjsonParser::reset(bool codexReference)
{
  m_codexReference = codexReference;
  m_codexTurnStarted = false;
  m_buffer.clear();
  m_assistantText.clear();
  m_pendingText.clear();
  m_thinking.clear();
  m_stopReason.clear();
  m_errorMessage.clear();
  m_envelopeToolCalls.clear();
  m_itemEmittedChars.clear();
  m_sawJsonEvent = false;
  m_hasError = false;
  m_nextEnvelopeCallId = 1;
}

void AiCliNdjsonParser::feed(const QByteArray &chunk, const SseStreamCallbacks &callbacks)
{
  constexpr qsizetype kMaxCliBufferBytes = 16 * 1024 * 1024;
  if (chunk.isEmpty() || m_hasError)
    return;
  if (m_buffer.size() + chunk.size() > kMaxCliBufferBytes) {
    m_buffer.clear();
    m_hasError = true;
    m_errorMessage = QStringLiteral("CLI stream buffer exceeded 16 MiB limit");
    return;
  }
  m_buffer.append(chunk);
  m_buffer.replace("\r\n", "\n");
  int nl = -1;
  while ((nl = m_buffer.indexOf('\n')) >= 0) {
    const QByteArray line = m_buffer.left(nl);
    m_buffer.remove(0, nl + 1);
    processLine(line, callbacks);
  }
}

void AiCliNdjsonParser::processLine(const QByteArray &rawLine, const SseStreamCallbacks &callbacks)
{
  QByteArray line = rawLine.trimmed();
  if (line.isEmpty())
    return;
  // Tolerate SSE-framed providers ("data: {...}") on the same NDJSON loop.
  if (line.startsWith("data:"))
    line = line.mid(5).trimmed();
  if (line.isEmpty() || line == "[DONE]")
    return;

  QJsonParseError parseErr{};
  const QJsonDocument doc = QJsonDocument::fromJson(line, &parseErr);
  if (parseErr.error != QJsonParseError::NoError || !doc.isObject()) {
    if (m_codexReference) {
      m_hasError = true;
      return;
    }
    // Graceful fallback: plain human-readable output before any JSON event is
    // collected as assistant text (some CLI builds / error paths print text).
    if (!m_sawJsonEvent) {
      const QString text = QString::fromUtf8(rawLine).trimmed();
      if (!text.isEmpty())
        emitText(text + QLatin1Char('\n'), callbacks);
    }
    return;
  }

  m_sawJsonEvent = true;
  const QJsonObject obj = doc.object();
  const QString type = obj.value(QStringLiteral("type")).toString();

  if (m_codexReference) {
    // Only the last complete answer is authoritative. Never stream a draft
    // script, a reasoning item or a CLI diagnostic into the conversation.
    if (type == "turn.started") {
      if (m_codexTurnStarted)
        m_hasError = true;
      m_codexTurnStarted = true;
    } else if (type == "item.completed" || type == "item.started") {
      const auto item = obj.value("item").toObject();
      const auto kind = item.value("item_type").toString(item.value("type").toString());
      // Codex 0.177 also emits startup notices (e.g. experimental feature
      // notices) as completed error items before turn.started. They do not
      // describe this turn. Still require its own start, answer and completion.
      if (!m_codexTurnStarted && type == "item.completed" && kind == "error")
        return;
      if (!m_codexTurnStarted || !m_stopReason.isEmpty()) {
        m_hasError = true;
        return;
      }
      if (kind == "agent_message" || kind == "message") {
        if (type == "item.completed")
          m_assistantText = item.value("text").toString(textFromContent(item.value("content")));
      } else if (kind != "reasoning") {
        // Reject tool activity even if a different CLI version ignores a flag.
        m_hasError = true;
      }
    } else if (type == "turn.completed") {
      m_stopReason = QStringLiteral("end_turn");
    } else if (type == "error" || type == "turn.failed") {
      m_hasError = true;
    }
    return;
  }

  // AGY dialect: "event"-keyed NDJSON frames (no "type"), e.g.
  // {"event":"result","result":{...}} / {"event":"delta",...}.
  if (type.isEmpty() && obj.contains(QStringLiteral("event"))) {
    handleAgyEvent(obj, callbacks);
    return;
  }

  // Claude / AGY stream-json dialect.
  if (type == QLatin1String("assistant") || type == QLatin1String("stream_event") ||
      type == QLatin1String("result") || type == QLatin1String("user") ||
      type == QLatin1String("system")) {
    handleClaudeEvent(obj, callbacks);
    return;
  }
  // Codex exec --json dialect.
  handleCodexEvent(obj, callbacks);
}

void AiCliNdjsonParser::handleAgyEvent(const QJsonObject &obj, const SseStreamCallbacks &callbacks)
{
  const QString event = obj.value(QStringLiteral("event")).toString();
  if (event == QLatin1String("result")) {
    const QJsonObject res = obj.value(QStringLiteral("result")).toObject();
    const QString error = res.value(QStringLiteral("error")).toString();
    const bool isError =
        res.value(QStringLiteral("status")).toString().compare(QLatin1String("ERROR"),
                                                               Qt::CaseInsensitive) == 0 ||
        !error.isEmpty();
    if (isError) {
      m_hasError = true;
      m_errorMessage = error;
      if (m_errorMessage.isEmpty())
        m_errorMessage = QStringLiteral("AGY CLI turn failed");
      return;
    }
    m_stopReason = QStringLiteral("end_turn");
    // The result carries the final assistant text; only use it when nothing
    // streamed earlier (avoids duplicating delta-emitted text). The envelope
    // gate inside emitText still applies to this final text.
    const QString resp = res.value(QStringLiteral("response")).toString();
    if (!resp.isEmpty() && m_assistantText.trimmed().isEmpty() && m_pendingText.trimmed().isEmpty())
      emitText(resp, callbacks);
    return;
  }
  // Streaming frames ("text" / "delta" / "assistant" / "thinking"). Field
  // spellings vary between agy builds; accept every documented one.
  if (event == QLatin1String("thinking")) {
    QString delta = obj.value(QStringLiteral("thinking")).toString();
    if (delta.isEmpty())
      delta = obj.value(QStringLiteral("text")).toString();
    if (delta.isEmpty())
      delta = obj.value(QStringLiteral("delta")).toString();
    emitThinking(delta, callbacks);
    return;
  }
  if (event == QLatin1String("text") || event == QLatin1String("delta") ||
      event == QLatin1String("assistant")) {
    QString delta = obj.value(QStringLiteral("text")).toString();
    if (delta.isEmpty())
      delta = obj.value(QStringLiteral("delta")).toString();
    const QJsonValue content = obj.value(QStringLiteral("content"));
    if (delta.isEmpty())
      delta = content.isString() ? content.toString() : textFromContent(content);
    emitText(delta, callbacks);
  }
  // Other events (init / tool progress / ping, ...) carry no user output.
}

void AiCliNdjsonParser::handleClaudeEvent(const QJsonObject &obj, const SseStreamCallbacks &callbacks)
{
  const QString type = obj.value(QStringLiteral("type")).toString();
  if (type == QLatin1String("stream_event")) {
    handleStreamEvent(obj.value(QStringLiteral("event")).toObject(), callbacks);
    return;
  }
  if (type == QLatin1String("result")) {
    const QString subtype = obj.value(QStringLiteral("subtype")).toString();
    const bool isError = subtype.startsWith(QLatin1String("error")) ||
                         obj.value(QStringLiteral("is_error")).toBool(false);
    if (isError) {
      m_hasError = true;
      m_errorMessage = obj.value(QStringLiteral("result")).toString();
      const QJsonArray errors = obj.value(QStringLiteral("errors")).toArray();
      if (m_errorMessage.isEmpty() && !errors.isEmpty())
        m_errorMessage = errors.first().toString();
      if (m_errorMessage.isEmpty())
        m_errorMessage = obj.value(QStringLiteral("error")).toString();
      if (m_errorMessage.isEmpty())
        m_errorMessage = QStringLiteral("CLI turn failed (%1)").arg(subtype);
    } else {
      m_stopReason = QStringLiteral("end_turn");
      // The result event carries the final assistant text; only use it when
      // the assistant events already streamed nothing (avoid duplication).
      const QString finalText = obj.value(QStringLiteral("result")).toString();
      if (!finalText.isEmpty() && m_assistantText.trimmed().isEmpty() && m_pendingText.trimmed().isEmpty())
        emitText(finalText, callbacks);
    }
    return;
  }
  // "user" (echoed tool_result) and "system" (init) frames carry no output.
  if (type != QLatin1String("assistant"))
    return;

  const QJsonObject message = obj.value(QStringLiteral("message")).toObject();
  const QString messageId = message.value(QStringLiteral("id")).toString();
  const QJsonArray blocks = message.value(QStringLiteral("content")).toArray();
  // Emit each complete assistant message once (multi-message turns with
  // CLI-internal tool rounds must not repeat text). stream_event frames never
  // occur together with this path in the flag set we pass; if a host mixes
  // them, the stream_event deltas already covered the content and complete
  // frames are skipped via m_sawJsonEvent-level dedupe below.
  if (messageId.isEmpty() || !m_itemEmittedChars.contains(messageId + QLatin1Char('#'))) {
    for (const QJsonValue &blockVal : blocks) {
      const QJsonObject block = blockVal.toObject();
      const QString blockType = block.value(QStringLiteral("type")).toString();
      if (blockType == QLatin1String("text")) {
        emitText(block.value(QStringLiteral("text")).toString(), callbacks);
      } else if (blockType == QLatin1String("thinking")) {
        emitThinking(block.value(QStringLiteral("thinking")).toString(), callbacks);
      }
      // tool_use blocks belong to the CLI's own internal tools (Bash, Read,
      // ...) executed inside the subprocess; EmberSlice control goes through
      // the envelope protocol instead — never mapped to ParsedToolCall.
    }
    if (!messageId.isEmpty())
      m_itemEmittedChars.insert(messageId + QLatin1Char('#'), 1);
  }
}

void AiCliNdjsonParser::handleStreamEvent(const QJsonObject &event, const SseStreamCallbacks &callbacks)
{
  const QString eventType = event.value(QStringLiteral("type")).toString();
  if (eventType != QLatin1String("content_block_delta"))
    return;
  const QJsonObject delta = event.value(QStringLiteral("delta")).toObject();
  const QString deltaType = delta.value(QStringLiteral("type")).toString();
  if (deltaType == QLatin1String("text_delta"))
    emitText(delta.value(QStringLiteral("text")).toString(), callbacks);
  else if (deltaType == QLatin1String("thinking_delta"))
    emitThinking(delta.value(QStringLiteral("thinking")).toString(), callbacks);
}

void AiCliNdjsonParser::handleCodexEvent(const QJsonObject &obj, const SseStreamCallbacks &callbacks)
{
  const QString type = obj.value(QStringLiteral("type")).toString();
  if (type == QLatin1String("item.started") || type == QLatin1String("item.updated") ||
      type == QLatin1String("item.completed")) {
    const QJsonObject item = obj.value(QStringLiteral("item")).toObject();
    const QString itemId = item.value(QStringLiteral("id")).toString();
    QString itemType = item.value(QStringLiteral("item_type")).toString();
    if (itemType.isEmpty())
      itemType = item.value(QStringLiteral("type")).toString();
    if (itemType == QLatin1String("agent_message") || itemType == QLatin1String("message")) {
      QString text = item.value(QStringLiteral("text")).toString();
      if (text.isEmpty())
        text = textFromContent(item.value(QStringLiteral("content")));
      const int already = m_itemEmittedChars.value(itemId, 0);
      if (text.size() > already)
        emitText(text.mid(already), callbacks);
      m_itemEmittedChars.insert(itemId, text.size());
    } else if (itemType == QLatin1String("reasoning")) {
      QString text = item.value(QStringLiteral("text")).toString();
      if (text.isEmpty())
        text = textFromContent(item.value(QStringLiteral("content")));
      const int already = m_itemEmittedChars.value(itemId, 0);
      if (text.size() > already)
        emitThinking(text.mid(already), callbacks);
      m_itemEmittedChars.insert(itemId, text.size());
    } else if (itemType == QLatin1String("error")) {
      m_hasError = true;
      m_errorMessage = item.value(QStringLiteral("message")).toString();
      if (m_errorMessage.isEmpty())
        m_errorMessage = item.value(QStringLiteral("text")).toString();
    }
    // command_execution / file_change / mcp_tool_call / web_search / todo_list
    // items belong to Codex's own internal agent loop — not EmberSlice tools.
    return;
  }
  if (type == QLatin1String("turn.completed")) {
    m_stopReason = QStringLiteral("end_turn");
  } else if (type == QLatin1String("turn.failed")) {
    m_hasError = true;
    m_errorMessage = obj.value(QStringLiteral("error")).toObject()
                         .value(QStringLiteral("message")).toString();
    if (m_errorMessage.isEmpty())
      m_errorMessage = obj.value(QStringLiteral("message")).toString();
    if (m_errorMessage.isEmpty())
      m_errorMessage = QStringLiteral("Codex turn failed");
  } else if (type == QLatin1String("error")) {
    m_hasError = true;
    m_errorMessage = obj.value(QStringLiteral("message")).toString();
    if (m_errorMessage.isEmpty())
      m_errorMessage = obj.value(QStringLiteral("error")).toString();
  } else if (type == QLatin1String("agent_message")) {
    // Legacy top-level frame shape.
    QString text = obj.value(QStringLiteral("message")).toString();
    if (text.isEmpty())
      text = obj.value(QStringLiteral("text")).toString();
    emitText(text, callbacks);
  }
}

int AiCliNdjsonParser::trailingPartialMarkerLength(const QString &text)
{
  const QString &marker = envelopeOpen();
  const int maxCheck = qMin(text.size(), marker.size());
  for (int len = maxCheck; len >= 1; --len) {
    if (text.right(len) == marker.left(len))
      return len;
  }
  return 0;
}

void AiCliNdjsonParser::emitText(const QString &text, const SseStreamCallbacks &callbacks)
{
  if (text.isEmpty())
    return;
  m_pendingText += text;
  drainPendingText(callbacks);
}

void AiCliNdjsonParser::drainPendingText(const SseStreamCallbacks &callbacks)
{
  // 1. Extract every complete envelope; text before it is released, envelope
  //    bodies become tool calls, and everything after the close marker stays
  //    pending for the next round.
  while (true) {
    const int start = m_pendingText.indexOf(envelopeOpen());
    if (start < 0)
      break;
    const int end = m_pendingText.indexOf(envelopeClose(), start);
    if (end < 0) {
      // Opening marker present but not closed yet: hold from its start so the
      // raw envelope never flashes in the chat bubble while streaming.
      releaseText(m_pendingText.left(start), callbacks);
      m_pendingText = m_pendingText.mid(start);
      return;
    }
    releaseText(m_pendingText.left(start), callbacks);
    const int bodyStart = start + envelopeOpen().size();
    recordEnvelopeToolCall(m_pendingText.mid(bodyStart, end - bodyStart));
    m_pendingText.remove(0, end + envelopeClose().size());
  }
  // 2. Hold back a trailing partial opening marker (e.g. "...<emberslice_").
  const int hold = trailingPartialMarkerLength(m_pendingText);
  const int releaseLen = m_pendingText.size() - hold;
  if (releaseLen > 0)
    releaseText(m_pendingText.left(releaseLen), callbacks);
  if (hold > 0)
    m_pendingText = m_pendingText.mid(releaseLen);
  else
    m_pendingText.clear();
}

void AiCliNdjsonParser::releaseText(const QString &text, const SseStreamCallbacks &callbacks)
{
  if (text.isEmpty())
    return;
  m_assistantText += text;
  if (callbacks.onTextDelta)
    callbacks.onTextDelta(text);
}

void AiCliNdjsonParser::recordEnvelopeToolCall(const QString &body)
{
  const QJsonObject obj = QJsonDocument::fromJson(body.trimmed().toUtf8()).object();
  const QString name = obj.value(QStringLiteral("name")).toString().trimmed();
  const auto input = obj.value(QStringLiteral("input"));
  // Never execute a malformed envelope with substituted arguments: only
  // well-formed calls are executed; malformed ones are just stripped.
  if (name.isEmpty() || (!input.isObject() && !input.isUndefined() && !input.isNull()))
    return;
  ParsedToolCall call;
  call.id = QStringLiteral("cli_call_%1").arg(m_nextEnvelopeCallId++);
  call.name = name;
  call.rawArguments = body.trimmed();
  call.input = input.isObject() ? input.toObject() : QJsonObject();
  m_envelopeToolCalls.append(std::move(call));
}

void AiCliNdjsonParser::emitThinking(const QString &delta, const SseStreamCallbacks &callbacks)
{
  if (delta.isEmpty())
    return;
  m_thinking += delta;
  if (callbacks.onThinkingDelta)
    callbacks.onThinkingDelta(delta);
}

SseTurnParseResult AiCliNdjsonParser::finalize()
{
  // Flush a trailing line without a newline terminator (plain-text fallback).
  if (!m_buffer.trimmed().isEmpty()) {
    processLine(m_buffer, {});
    m_buffer.clear();
  }
  if (m_codexReference)
    return parseReferenceAnswer(m_hasError || !m_codexTurnStarted || m_stopReason.isEmpty()
                                    ? QString{} : m_assistantText);
  // Release everything still held by the envelope gate. An unclosed opening
  // marker is malformed model output — surface it honestly at finalize
  // instead of holding it (drainPendingText would keep it buffered forever).
  releaseText(m_pendingText, {});
  m_pendingText.clear();

  SseTurnParseResult res;
  res.assistantText = m_assistantText;
  res.stopReason = m_stopReason;
  res.errorMessage = m_errorMessage;
  res.hasError = m_hasError;
  if (!m_thinking.trimmed().isEmpty()) {
    QJsonObject tb;
    tb.insert(QStringLiteral("type"), QStringLiteral("thinking"));
    tb.insert(QStringLiteral("thinking"), m_thinking);
    res.thinkingBlocks.append(tb);
  }
  res.toolCalls = m_envelopeToolCalls;
  return res;
}

} // namespace OWzx
