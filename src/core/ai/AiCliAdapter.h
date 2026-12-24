#pragma once

// AiCliAdapter — OWzx-only AI assistant local official-CLI backend
// (docs/ai-control.md, "本机官方 CLI 模式").
//
// Lets NativeAiAgentRuntime run against the user's locally installed,
// user-authenticated official CLIs — Codex (`codex exec --json`), Claude Code
// (`claude -p --output-format stream-json --verbose`) and Antigravity
// (`agy -p --output-format stream-json`) — using ONLY their documented public
// non-interactive streaming JSON interfaces. No API keys, no token scraping,
// no undocumented local services.
//
// This file stays a pure helper layer: no QObject, no network, no process
// spawning (NativeAiAgentRuntime owns the QProcess). It provides:
//   1. Protocol string <-> enum mapping (SettingsViewModel persisted values:
//      "auto" | "anthropic" | "openai" | "codex-cli" | "claude-cli" | "agy-cli").
//   2. Clean executable resolution (custom path override -> QStandardPaths ->
//      common Homebrew / user-local fallback dirs).
//   3. Documented CLI argument construction per protocol.
//   4. AiCliNdjsonParser — incremental NDJSON parser feeding the SAME
//      SseStreamCallbacks as the HTTP parsers, so ChatSidebar's 4-layer live
//      UI (thinking card / tool draft card / streaming text / activity bar)
//      works with zero QML changes. Includes the deterministic
//      <emberslice_tool_call> envelope extraction so CLI turns reach the
//      exact same AppToolRegistry + permission-gate pipeline as HTTP turns.

#include <QByteArray>
#include <QHash>
#include <QNetworkProxy>
#include <QProcessEnvironment>
#include <QPromise>
#include <QString>
#include <QStringList>

#include "core/ai/NativeAiAgentRuntime.h"

class QTemporaryDir;

namespace OWzx {

// ── Protocol mapping (SettingsViewModel persisted strings) ──────────────────

QString aiProtocolToString(AiApiProtocol protocol);
// Unknown strings map to Auto (never a CLI protocol) so a stale settings file
// can never silently spawn processes.
AiApiProtocol aiProtocolFromString(const QString &value);
bool isKnownProtocolString(const QString &value);
bool isCliProtocol(AiApiProtocol protocol);
bool isCliProtocolString(const QString &value);

// ── Executable resolution ───────────────────────────────────────────────────

struct AiCliResolvedExecutable
{
  bool ok = false;
  QString program; // absolute executable path when ok
  QString detail;  // honest search summary for diagnostics when !ok
};

// Resolves the local CLI binary for `protocol`. A non-empty `customPath`
// (Config.baseUrl doubles as the executable override for CLI protocols) must
// point at an existing executable file; otherwise QStandardPaths is probed,
// then the common Homebrew / system / user-local directories.
AiCliResolvedExecutable aiResolveCliExecutable(AiApiProtocol protocol,
                                               const QString &customPath);

// ── Documented invocation construction ──────────────────────────────────────

struct AiCliInvocation
{
  AiApiProtocol protocol = AiApiProtocol::Auto;
  QString program;         // resolved executable path
  QStringList arguments;   // documented public non-interactive flags only
  QByteArray stdinPayload; // prompt written to stdin, then channel closed
  QString workingDirectory; // private for reference calls, inherited for text calls
};

AiCliInvocation aiBuildCliInvocation(AiApiProtocol protocol, const QString &program,
                                     const QString &model, const QByteArray &prompt);

// Keep the directory lease separate so a runner can retain a copy of the
// invocation for diagnostics without retaining files after the request.
struct AiCliReferenceRequest
{
  AiCliInvocation invocation;
  std::shared_ptr<QTemporaryDir> directory;
};

void aiPrepareCodexReference(QPromise<AiCliReferenceRequest> &job,
                            AiCliInvocation invocation,
                            const QList<NativeAiAgentRuntime::VisualAttachment> &images);

// ── CLI subprocess environment (system proxy bridging) ──────────────────────

// Formats a system proxy as a proxy-env URL: "http://[user:pass@]host:port"
// for HTTP proxies, "socks5://[user:pass@]host:port" for SOCKS5. Returns an
// empty string for NoProxy / unusable proxies (empty host, port 0). Pure, so
// unit tests can verify the formatting without touching system proxy settings.
QString aiFormatProxyUrl(const QNetworkProxy &proxy);

// Returns `baseEnv` plus proxy variables derived from the OS system proxy.
// When launched from Finder / the dock (not a shell), a .app bundle inherits
// no shell profile, so HTTP(S)_PROXY never reach Go/Node CLIs even while a
// system proxy is active. Variables already present in `baseEnv` always win —
// they are never overridden.
QProcessEnvironment aiBuildCliProcessEnvironment(const QProcessEnvironment &baseEnv);

// ── Incremental NDJSON parser (all three CLI dialects) ──────────────────────

// Handles arbitrary chunk boundaries and every documented event shape:
//   - codex exec --json: item.started/updated/completed (reasoning,
//     agent_message), turn.completed, turn.failed, error.
//   - claude / agy stream-json: assistant message content blocks (thinking /
//     text), optional stream_event content_block_delta frames, result final
//     text, error frames.
//   - Graceful fallback: plain non-JSON output lines before any JSON event
//     are collected as assistant text and streamed via onTextDelta.
// On finalize() the deterministic EmberSlice tool envelope
// (<emberslice_tool_call>{...}</emberslice_tool_call>) is extracted from the
// accumulated assistant text into standard ParsedToolCall entries and stripped
// from the user-visible text. Envelope text is also held back from live text
// deltas while it is still a possible opening marker, so the raw envelope
// never flashes in the chat bubble.
class AiCliNdjsonParser final
{
public:
  void reset(bool codexReference = false);
  void feed(const QByteArray &chunk, const SseStreamCallbacks &callbacks);
  SseTurnParseResult finalize();

private:
  void processLine(const QByteArray &line, const SseStreamCallbacks &callbacks);
  void handleClaudeEvent(const QJsonObject &obj, const SseStreamCallbacks &callbacks);
  void handleCodexEvent(const QJsonObject &obj, const SseStreamCallbacks &callbacks);
  void handleAgyEvent(const QJsonObject &obj, const SseStreamCallbacks &callbacks);
  void handleStreamEvent(const QJsonObject &event, const SseStreamCallbacks &callbacks);
  // Text gate: buffers streamed text, extracts complete envelopes, releases
  // everything that cannot be a partial opening marker, and appends released
  // text to m_assistantText (emitting onTextDelta when callbacks allow).
  void emitText(const QString &text, const SseStreamCallbacks &callbacks);
  void drainPendingText(const SseStreamCallbacks &callbacks);
  void releaseText(const QString &text, const SseStreamCallbacks &callbacks);
  void recordEnvelopeToolCall(const QString &body);
  void emitThinking(const QString &delta, const SseStreamCallbacks &callbacks);

  static int trailingPartialMarkerLength(const QString &text);

  QByteArray m_buffer;
  QString m_assistantText;
  QString m_pendingText;
  QString m_thinking;
  QString m_stopReason;
  QString m_errorMessage;
  QList<ParsedToolCall> m_envelopeToolCalls;
  // Codex item diff-emit state: item id -> characters already streamed, so
  // re-emitted item.completed / growing item.updated frames produce only the
  // new suffix.
  QHash<QString, int> m_itemEmittedChars;
  bool m_sawJsonEvent = false;
  bool m_codexReference = false;
  bool m_codexTurnStarted = false;
  bool m_hasError = false;
  int m_nextEnvelopeCallId = 1;
};

} // namespace OWzx
