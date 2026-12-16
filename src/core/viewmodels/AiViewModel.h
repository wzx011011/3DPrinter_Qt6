#pragma once

// AiViewModel -- OWzx-only AI assistant chat state (decision record:
// docs/ai-control.md). Bridges NativeAiAgentRuntime events into a QML-ready
// message list (user bubbles, streaming assistant text, tool cards,
// permission cards) and forwards user actions back (send / cancel / reset /
// answer permission).
//
// Message entry shape (QVariantMap):
//   kind: "user" | "assistant" | "tool" | "permission" | "error"
//   text: user/assistant/error message text
//   streaming: bool (true while assistantDelta tokens are arriving)
//   toolName / toolInput / toolOk / toolSummary : raw tool card fields
//   toolLabel / toolDetail / riskText / readOnly : human-facing presentation
//     fields (Chinese action name, plain-language parameter summary,
//     destructive-consequence sentence, read-only query flag) so QML never
//     shows raw English tool names or JSON to end users
//   toolResult : one-line human-friendly result extracted from the tool's
//     JSON payload (empty when nothing user-relevant to show)
//   callId / pending / granted : permission card fields
// QML only renders this state; all logic lives here and in the services.

#include <QJsonObject>
#include <QObject>
#include <QVariantList>

#include "core/ai/NativeAiAgentRuntime.h"

class AiViewModel final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantList messages READ messages NOTIFY messagesChanged)
  Q_PROPERTY(QVariantList suggestionPrompts READ suggestionPrompts NOTIFY suggestionPromptsChanged)
  Q_PROPERTY(bool busy READ busy NOTIFY messagesChanged)
  Q_PROPERTY(bool available READ available NOTIFY messagesChanged)
  Q_PROPERTY(bool enabled READ enabled NOTIFY messagesChanged)
  Q_PROPERTY(bool installed READ installed CONSTANT)

 public:
  explicit AiViewModel(OWzx::NativeAiAgentRuntime *service, QObject *parent = nullptr);

  QVariantList messages() const;
  QVariantList suggestionPrompts() const;
  bool busy() const;
  bool available() const;
  bool enabled() const { return enabled_; }
  bool installed() const { return true; }
  void setEnabled(bool enabled);

  Q_INVOKABLE bool sendMessage(const QString &text);
  Q_INVOKABLE void cancelTurn();
  Q_INVOKABLE void clearHistory();
  Q_INVOKABLE void answerPermission(int callId, bool allow);

 signals:
  void messagesChanged();
  void suggestionPromptsChanged();

 private:
  void appendEntry(const QVariantMap &entry);
  void finalizeStreamingBubble();

  OWzx::NativeAiAgentRuntime *service_ = nullptr;
  QVariantList messages_;
  bool enabled_ = false;
};
