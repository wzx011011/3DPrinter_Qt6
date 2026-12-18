#pragma once

// AiViewModel -- OWzx-only AI assistant chat state (decision record:
// docs/ai-control.md). Bridges NativeAiAgentRuntime events into a QML-ready
// message list (user bubbles, streaming assistant text, tool cards,
// permission cards) and forwards user actions back (send / cancel / reset /
// answer permission).
//
// Message entry shape (QVariantMap):
//   kind: "user" | "assistant" | "thinking" | "tool" | "permission" | "error"
//         | "cad_stage"
//   text: user/assistant/error/thinking message text
//   streaming: bool (true while assistantDelta tokens are arriving)
//   collapsed: bool (thinking card folded to a one-line "thought for Xs")
//   startedMs / durationMs: thinking/tool timing for the done-state labels
//   drafting / draftBytes / draftPreview: tool card live argument-draft state
//     (true while the model streams the call's JSON arguments)
//   stageText: tool card execution sub-stage line (e.g. CAD build stages)
//   toolName / toolInput / toolOk / toolSummary : raw tool card fields
//   toolLabel / toolDetail / riskText / readOnly : human-facing presentation
//     fields (Chinese action name, plain-language parameter summary,
//     destructive-consequence sentence, read-only query flag) so QML never
//     shows raw English tool names or JSON to end users
//   toolResult : one-line human-friendly result extracted from the tool's
//     JSON payload (empty when nothing user-relevant to show)
//   callId / pending / granted : permission card fields
//   cad_stage rows (non-intrusive AI CAD staging confirmation, 方案 1):
//     stagedId / stagedState ("pending" | "placed_current" | "placed_new" |
//     "dismissed") plus the CadParametricService::stagedBuildCard payload
//     (name, engine, sizeMm, watertight, fitsBed, thumbnail, buildStepCount,
//     targetPlateIndex). Resolutions patch the row in place via dataChanged.
//
// The transcript lives in AiMessageListModel (QAbstractListModel). Streaming
// token deltas (assistant text, thinking, tool draft progress) update the
// target row in place via dataChanged, so the QtQuick ListView never destroys
// its delegates mid-stream (the old QVariantList reset flung the view to the
// top on every token). The QVariantList "messages" property stays for
// tests/API compatibility and is composed from the same model rows -- single
// source of truth, no mirror.
//
// Streaming rate contract (100%-CPU main-thread freeze fix): a flood of SSE
// tokens must never translate into a flood of QML glyph-shaping passes.
//   - A row whose text is still tiny (< kDeltaSyncFlushChars) takes each
//     token synchronously: shaping a short string is negligible and the first
//     tokens stay instant. Tests pin this per-token contract.
//   - Once a streaming row's text is large, further tokens coalesce into a
//     pending buffer flushed by a 50 ms single-shot timer (~20 Hz ceiling) or
//     at the next turn boundary -- whichever comes first. Flushing is
//     lossless: buffers always land on their still-streaming row before any
//     boundary finalizes it, and stale buffers whose row vanished (reset /
//     history clear) are dropped. messagesChanged is never emitted for token
//     traffic -- row patches only.
//   - toolDraftProgress coalesces the same way (newest absolute payload
//     wins); the first progress event of a card is applied synchronously so
//     the KB counter appears instantly.
//
// QML only renders this state; all logic lives here and in the services.

#include <QAbstractListModel>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include "core/ai/NativeAiAgentRuntime.h"

namespace OWzx {
class CadParametricService;
}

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
    CollapsedRole,
    DurationMsRole,
    DraftingRole,
    DraftBytesRole,
    DraftPreviewRole,
    StageTextRole,
    StagedIdRole,
    StagedStateRole,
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
  // Live activity relay from NativeAiAgentRuntime (phase/text/current round)
  // for the header subtitle and the bottom live activity bar.
  Q_PROPERTY(QString activityPhase READ activityPhase NOTIFY activityChanged)
  Q_PROPERTY(QString activityText READ activityText NOTIFY activityChanged)
  Q_PROPERTY(int turnDepth READ turnDepth NOTIFY activityChanged)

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
  QString activityPhase() const { return service_ ? service_->activityPhase() : QString(); }
  QString activityText() const { return service_ ? service_->activityText() : QString(); }
  int turnDepth() const { return service_ ? service_->turnDepth() : 0; }

  Q_INVOKABLE bool sendMessage(const QString &text);
  Q_INVOKABLE void cancelTurn();
  Q_INVOKABLE void clearHistory();
  Q_INVOKABLE void answerPermission(int callId, bool allow);
  // Staged async CAD builds (方案 1, kind:"cad_stage" cards): place onto the
  // current plate at a non-overlapping free spot (onNewPlate == false) or
  // onto a fresh last plate, then auto-start the build-timeline replay; or
  // dismiss cleanly. Both resolve the card in place via stagedBuildResolved
  // (dataChanged on the row — the buttons/state update without a model reset).
  Q_INVOKABLE bool placeStagedCadModel(const QString &stagedId, bool onNewPlate);
  Q_INVOKABLE void dismissStagedCadModel(const QString &stagedId);
  // Fold/unfold the thinking card at `row` (delegate state lives in the model
  // so ListView recycling never loses it while scrolling).
  Q_INVOKABLE void toggleEntryExpanded(int row);

 signals:
  void messagesChanged();
  void messageCountChanged();
  void suggestionPromptsChanged();
  void activityChanged();
  // busy/available/enabled transitions (turn start/end, runtime ready). The
  // per-token streaming path deliberately does NOT emit this or
  // messagesChanged: those updates go to the model row only so header
  // bindings never churn mid-stream.
  void statusChanged();

 private:
  // CAD staging backend behind the cad_stage cards (resolved through the
  // agent runtime's tool registry; null when the registry/headless host has
  // no parametric CAD service wired).
  OWzx::CadParametricService *cadParametricService() const;
  void appendEntry(const QVariantMap &entry);
  void finalizeStreamingBubble();
  // Collapses the active streaming thinking row (auto-called at every turn
  // boundary: assistant text, tool draft/use, permission, error, finish).
  void finalizeStreamingThinking();
  // Finalize every transient row state (streaming bubble/thinking, drafting
  // tool cards) -- used by turnFinished/chatError so nothing stays stuck.
  void settleStreamingRows();
  // Writes entry back to row and emits dataChanged(EntryRole + roles).
  bool patchEntry(int row, const QVariantMap &entry, const QList<int> &roles);
  // Routes one streaming token into the streaming row at `row`: synchronous
  // patch while the row is small, buffered coalescing once it is large.
  void streamDeltaIntoRow(int row, const QVariantMap &entry, const QString &delta,
                          bool thinking);
  // Lands every pending coalesced buffer on its still-streaming row
  // (dataChanged only, never messagesChanged). Called by the 50 ms flush
  // timer and at the top of every turn boundary, so buffered tokens always
  // arrive before a boundary finalizes the row. Buffers whose target row has
  // vanished (reset / history clear / authoritative replacement) are dropped.
  void flushPendingDeltas();
  void applyDeltaToStreamingRow(const QString &kind, const QString &delta);

  // In-memory cap on a live thinking row's text so huge reasoning traces
  // never slow QML TextEdit layout (the newest tail is what the UI shows).
  static constexpr int kMaxThinkingChars = 16 * 1024;
  // Rows shorter than this flush per token (cheap shaping, instant first
  // tokens -- and the per-token contract pinned by unit tests); longer rows
  // coalesce through the 50 ms timer.
  static constexpr int kDeltaSyncFlushChars = 64;

  OWzx::NativeAiAgentRuntime *service_ = nullptr;
  AiMessageListModel messageModel_;
  bool enabled_ = false;
  QTimer deltaFlushTimer_;
  QString pendingThinkingDelta_;
  QString pendingAssistantDelta_;
  QString pendingDraftId_;
  int pendingDraftBytes_ = -1; // < 0: no draft progress pending
  QString pendingDraftPreview_;
};
