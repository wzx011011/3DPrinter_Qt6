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
//
// The transcript lives in AiMessageListModel (QAbstractListModel). Streaming
// token deltas update the streaming assistant row in place via dataChanged,
// so the QtQuick ListView never destroys its delegates mid-stream (the old
// QVariantList reset flung the view to the top on every token). The
// QVariantList "messages" property stays for tests/API compatibility and is
// composed from the same model rows -- single source of truth, no mirror.
//
// QML only renders this state; all logic lives here and in the services.

#include <QAbstractListModel>
#include <QJsonObject>
#include <QObject>
#include <QVariantList>
#include <QVariantMap>

#include "core/ai/NativeAiAgentRuntime.h"

// QAbstractListModel view of the chat transcript. One QVariantMap entry per
// row, exposed as role "entry" plus flat per-field roles so delegate
// bindings stay clean and cheap. Structural changes use insert/remove/reset;
// streaming token deltas are dataChanged-only row updates -- never a model
// reset, which would rebuild every delegate while the user reads.
class AiMessageListModel final : public QAbstractListModel {
  Q_OBJECT
  Q_PROPERTY(int count READ count NOTIFY countChanged)

 public:
  enum Role {
    EntryRole = Qt::UserRole + 1,
    KindRole,
    TextRole,
    StreamingRole,
    ToolNameRole,
    ToolLabelRole,
    ToolDetailRole,
    ToolResultRole,
    ToolOkRole,
    RiskTextRole,
    ReadOnlyRole,
    CallIdRole,
    PendingRole,
    GrantedRole,
  };
  Q_ENUM(Role)

  explicit AiMessageListModel(QObject *parent = nullptr);

  int rowCount(const QModelIndex &parent = QModelIndex()) const override;
  QVariant data(const QModelIndex &index, int role) const override;
  QHash<int, QByteArray> roleNames() const override;

  int count() const { return entries_.size(); }
  QVariantMap entryAt(int row) const;

  void resetEntries(const QList<QVariantMap> &entries);
  void appendEntry(QVariantMap entry);
  bool updateEntry(int row, const QVariantMap &entry, const QList<int> &roles);

 signals:
  void countChanged();

 private:
  // Transcript ring cap: oldest rows fall off past this (was AiViewModel's
  // QVariantList cap before the list moved into this model).
  static constexpr int kMaxEntries = 200;

  QList<QVariantMap> entries_;
};

class AiViewModel final : public QObject {
  Q_OBJECT
  Q_PROPERTY(QVariantList messages READ messages NOTIFY messagesChanged)
  Q_PROPERTY(QAbstractListModel *messageModel READ messageModel CONSTANT)
  Q_PROPERTY(int messageCount READ messageCount NOTIFY messageCountChanged)
  Q_PROPERTY(QVariantList suggestionPrompts READ suggestionPrompts NOTIFY suggestionPromptsChanged)
  Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
  Q_PROPERTY(bool available READ available NOTIFY statusChanged)
  Q_PROPERTY(bool enabled READ enabled NOTIFY statusChanged)
  Q_PROPERTY(bool installed READ installed CONSTANT)

 public:
  explicit AiViewModel(OWzx::NativeAiAgentRuntime *service, QObject *parent = nullptr);

  QVariantList messages() const;
  QAbstractListModel *messageModel() const {
    return const_cast<AiMessageListModel *>(&messageModel_);
  }
  int messageCount() const { return messageModel_.count(); }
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
  void messageCountChanged();
  void suggestionPromptsChanged();
  // busy/available/enabled transitions (turn start/end, runtime ready). The
  // per-token streaming path deliberately does NOT emit this or
  // messagesChanged: those updates go to the model row only so header
  // bindings never churn mid-stream.
  void statusChanged();

 private:
  void appendEntry(const QVariantMap &entry);
  void finalizeStreamingBubble();
  // Writes entry back to row and emits dataChanged(EntryRole + roles).
  bool patchEntry(int row, const QVariantMap &entry, const QList<int> &roles);

  OWzx::NativeAiAgentRuntime *service_ = nullptr;
  AiMessageListModel messageModel_;
  bool enabled_ = false;
};
