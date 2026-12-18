#pragma once

// AiSystemPrompt — standalone prompt-building helpers for the AI assistant
// (extracted verbatim from NativeAiAgentRuntime.cpp so the runtime stays a
// lean multi-turn agent state machine).

#include <QString>

namespace OWzx
{

// Dual-engine (build123d B-Rep / threejs + Manifold3D) CAD authoring rules and
// slicer operating prompt used whenever the user has not configured a custom
// system prompt (NativeAiAgentRuntime::effectiveSystemPrompt).
QString defaultSystemPrompt();

// Static <emberslice_tool_call> envelope protocol preamble prepended by
// NativeAiAgentRuntime::buildCliPrompt for every local official CLI backend
// (codex / claude / agy non-interactive runs).
QString cliToolEnvelopeProtocol();

} // namespace OWzx
