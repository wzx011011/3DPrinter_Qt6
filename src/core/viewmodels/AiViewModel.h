#pragma once

// AiViewModel -- OWzx-only AI assistant chat state (decision record:
// docs/ai-control.md). Bridges NativeAiAgentRuntime events into a QML-ready
// message list (user bubbles, streaming assistant text, tool cards,
// permission cards) and forwards user actions back (send / cancel / reset /
// answer permission).
//
// Message entry shape (QVariantMap):
//   kind: "user" | "assistant" | "thinking" | "tool" | "permission" | "error"
//         | "cad_stage" | "photo_consent" | "photo_diagnosis" | "slice_doctor"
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
//     "dismissed" | "expired") plus the CadParametricService::stagedBuildCard payload
//     (name, engine, sizeMm, watertight, fitsBed, thumbnail, buildStepCount,
//     targetPlateIndex). Resolutions patch the row in place via dataChanged.
//   photo_consent rows (打印失败照片排障, informed submission):
//     consentId / state ("pending" | "submitted" | "cancelled") + the
//     PhotoDiagnosisService disclosure payload (fileName, widthPx, heightPx,
//     sentWidthPx, sentHeightPx, payloadBytes, previewUrl, targetHost).
//     Confirming submits exactly the disclosed photo; cancelling sends
//     nothing.
//   photo_diagnosis rows (structured vision result):
//     diagId / state ("analyzing" | "done" | "failed" | "cancelled") / note /
//     fileName / previewUrl / errorKind / errorMessage / retryable + the
//     PhotoDiagnosisService result payload under "result" (structured,
//     summary, confidence, imageFindings, moreData, parameterChanges, limits,
//     rawText, model, elapsedMs).
//   slice_doctor rows (切片医生 confirmation card for PROPOSED parameter
//     changes; nothing is written until the user applies them):
//     doctorId / state ("pending" | "applied" | "partial" | "failed" |
//     "dismissed" | "undone" surfaces as "pending" again) / summary /
//     changes (QVariantList of {key, tier, current, suggested, reason,
//     baseline, checked, applied, resultText}). Apply routes the WHOLE
//     accepted batch through DoctorConfigTransaction: explicit confirmation,
//     live-context re-validation (stale baselines refuse the batch), atomic
//     cross-tier commit with rollback, and one-step undo (undoDoctorChanges).
//   (切片医生 Before/After 离线报告不再是对话行：它们由 SliceDoctorController
//     发布到独立的 SliceDoctorViewModel，AI 关闭/对话清除不影响它们——
//     职责拆分见 docs/ai-control.md。)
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
#include <QImage>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

#include "core/ai/NativeAiAgentRuntime.h"

class ConfigViewModel;

namespace OWzx {
class CadParametricService;
class PhotoDiagnosisService;
class SliceDoctorViewModel;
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
  // 切片医生离线报告（职责拆分）：本视图模型自持 SliceDoctorViewModel
  // （子 QObject），独立于 AI 生命周期，关闭 AI/清除对话不影响；QML 侧
  // 经它渲染离线报告。
  Q_PROPERTY(QObject *sliceDoctorReports READ sliceDoctorReports CONSTANT)
  Q_PROPERTY(bool busy READ busy NOTIFY statusChanged)
  Q_PROPERTY(bool available READ available NOTIFY statusChanged)
  Q_PROPERTY(bool referenceCapable READ referenceCapable NOTIFY referenceDestinationChanged)
  Q_PROPERTY(QString referenceDestination READ referenceDestination NOTIFY referenceDestinationChanged)
  Q_PROPERTY(QStringList referenceImages READ referenceImages NOTIFY referencesChanged)
  Q_PROPERTY(QString referenceError READ referenceError NOTIFY referencesChanged)
  Q_PROPERTY(bool referenceLoading READ referenceLoading NOTIFY referencesChanged)
  Q_PROPERTY(bool enabled READ enabled NOTIFY statusChanged)
  Q_PROPERTY(bool installed READ installed CONSTANT)
  // Honest photo-troubleshoot entry gate (打印失败照片排障): true only when a
  // photo service is wired, the assistant is enabled and the configured
  // backend reports VisionReady. The QML entry hides otherwise; prepare
  // refuses with a translated reason for every other state.
  Q_PROPERTY(bool photoTroubleshootCapable READ photoTroubleshootCapable NOTIFY statusChanged)
  // Live activity relay from NativeAiAgentRuntime (phase/text/current round)
  // for the header subtitle and the bottom live activity bar.
  Q_PROPERTY(QString activityPhase READ activityPhase NOTIFY activityChanged)
  Q_PROPERTY(QString activityText READ activityText NOTIFY activityChanged)
  Q_PROPERTY(int turnDepth READ turnDepth NOTIFY activityChanged)
  // Per-request deep-thinking control (docs/ai-control.md): sticky selector
  // applied at every send until changed. String API keeps QML free of magic
  // ints: "auto" = model default (GLM Flash stays fast, Claude keeps the
  // capped budget), "deep" = request thinking, "fast" = skip thinking.
  // Unknown values fall back to "auto".
  Q_PROPERTY(QString thinkingChoice READ thinkingChoice WRITE setThinkingChoice
                 NOTIFY thinkingChoiceChanged)
  // False when the current model/protocol has no request-side thinking
  // control (plain models, OpenAI-compatible endpoints, CLI backends): the
  // composer must render the explicit unsupported state, not a dead toggle.
  Q_PROPERTY(bool thinkingSupported READ thinkingSupported NOTIFY thinkingPolicyChanged)

 public:
  // `photoService` injection is for tests (transport hook). When null the
  // view model creates and owns its own PhotoDiagnosisService (child QObject)
  // — the composition root then never touches the service directly.
  explicit AiViewModel(OWzx::NativeAiAgentRuntime *service,
                       OWzx::PhotoDiagnosisService *photoService = nullptr,
                       QObject *parent = nullptr);

  // Mirrors the configured AI backend into the photo service so its
  // capability gate reports honestly even while the assistant is disabled.
  // `protocol` is the raw settings string ("auto"/"anthropic"/"openai"/...).
  void applyPhotoBackendSettings(const QString &baseUrl, const QString &apiKey,
                                 const QString &model,
                                 const QString &protocol);

  QVariantList messages() const;
  QAbstractListModel *messageModel() const {
    return const_cast<AiMessageListModel *>(&messageModel_);
  }
  QObject *sliceDoctorReports() const;
  // SliceDoctorController 的发布/结构重置入口（离线报告 → 自持存储）。
  void publishSliceDoctorReport(const QVariantMap &card);
  void resetSliceDoctorReports();
  int messageCount() const { return messageModel_.count(); }
  QVariantList suggestionPrompts() const;
  bool busy() const;
  bool available() const;
  bool enabled() const { return enabled_; }
  bool installed() const { return true; }
  bool photoTroubleshootCapable() const;
  void setEnabled(bool enabled);
  QString activityPhase() const { return service_ ? service_->activityPhase() : QString(); }
  QString activityText() const { return service_ ? service_->activityText() : QString(); }
  int turnDepth() const { return service_ ? service_->turnDepth() : 0; }
  QString thinkingChoice() const;
  void setThinkingChoice(const QString &choice);
  bool thinkingSupported() const;

  bool referenceCapable() const { return !referenceDestination().isEmpty(); }
  QString referenceDestination() const;
  QStringList referenceImages() const { return referenceThumbnails_; }
  QString referenceError() const { return referenceError_; }
  bool referenceLoading() const { return referenceLoading_; }
  Q_INVOKABLE bool addReferenceFiles(const QList<QUrl> &urls);
  Q_INVOKABLE bool pasteReferenceImage();
  Q_INVOKABLE void removeReferenceImage(int index);
  Q_INVOKABLE void clearReferenceImages();
  Q_INVOKABLE bool sendReferenceMessage(const QString &text);

  Q_INVOKABLE bool sendMessage(const QString &text);
  Q_INVOKABLE bool sendLocalCad(const QString &text);
private:
  bool submit(const QString &text, bool localCad);
  bool prepareReferences(const QList<QUrl> &urls, const QImage &clipboardImage);
  bool referenceFailure(const QString &message);
  QList<OWzx::NativeAiAgentRuntime::VisualAttachment> referenceAttachments_;
  QStringList referenceThumbnails_;
  QString referenceError_;
  quint64 referenceGeneration_ = 0;
  bool referenceLoading_ = false;
signals:
  void referencesChanged();
  void referenceDestinationChanged();
public:
  Q_INVOKABLE void cancelTurn();
  Q_INVOKABLE void clearHistory();
  Q_INVOKABLE void answerPermission(int callId, bool allow);
  // Staged async CAD builds (方案 1, kind:"cad_stage" cards): place onto the
  // original plate at a non-overlapping free spot (onNewPlate == false) or
  // onto a fresh last plate, then auto-start the build-timeline replay; or
  // dismiss cleanly. Both resolve the card in place via stagedBuildResolved
  // (dataChanged on the row — the buttons/state update without a model reset).
  Q_INVOKABLE bool placeStagedCadModel(const QString &stagedId, bool onNewPlate);
  Q_INVOKABLE void dismissStagedCadModel(const QString &stagedId);
  // Fold/unfold the thinking card at `row` (delegate state lives in the model
  // so ListView recycling never loses it while scrolling).
  Q_INVOKABLE void toggleEntryExpanded(int row);

  // ── 打印失败照片排障 (print-failure photo troubleshoot, informed flow) ────
  // Decodes + downscales the selected image in memory and appends a
  // "photo_consent" card disclosing EXACTLY what a submission would send.
  // Returns {ok, consentId?, error?}; refuses honestly (with a translated
  // reason) when the backend cannot accept photos. Appends nothing while a
  // chat turn is streaming (callers hide the entry when busy()).
  Q_INVOKABLE QVariantMap preparePhotoDiagnosis(const QString &localFilePath);
  // Submits the photo disclosed by the pending consent card: patches the
  // consent row to "submitted", appends an "analyzing" "photo_diagnosis"
  // card and fires the single-shot vision request. False when the consent
  // card is not pending, a request is already running, or a chat turn is
  // streaming (the transcript must not gain rows mid-stream).
  Q_INVOKABLE bool confirmPhotoDiagnosis(const QString &consentId, const QString &note);
  // Withdraws a not-yet-submitted consent card (nothing was ever sent).
  Q_INVOKABLE void cancelPhotoConsent(const QString &consentId);
  // Aborts an in-flight diagnosis request; the card settles to "cancelled".
  Q_INVOKABLE void cancelPhotoDiagnosis(const QString &diagId);
  // Re-runs the same prepared photo after a retryable failure (network/http).
  Q_INVOKABLE void retryPhotoDiagnosis(const QString &diagId);
  // slice_doctor card: checkbox rows keep their state in the model so ListView
  // recycling never loses the user's selection while scrolling.
  Q_INVOKABLE void setDoctorChangeChecked(const QString &doctorId, int index, bool checked);
  // Applies ONLY the given change indices as ONE atomic transaction
  // (DoctorConfigTransaction): the live context is re-validated first — any
  // unknown/readonly key, unverifiable or moved value refuses the WHOLE
  // batch (nothing written, per-row reason text, card stays pending so the
  // user can adjust the selection). On success the batch lands through the
  // settings-UI pipeline (tier-presets edits, unsaved semantics) and the
  // pre-batch values are kept on the card for one-step undo. False when
  // nothing was written.
  Q_INVOKABLE bool applyDoctorChanges(const QString &doctorId, const QVariantList &indices);
  // Single-step undo of the card's last successful apply: restores every
  // key to its pre-batch value through the same atomic transaction. The
  // batch is refused (state stays "applied") when any key moved since the
  // apply — newer manual edits are never stomped. On success the card
  // returns to "pending" with fresh baselines (the proposal can be applied
  // again). False when nothing was reverted.
  Q_INVOKABLE bool undoDoctorChanges(const QString &doctorId);
  // Resolves the card without touching any setting.
  Q_INVOKABLE void dismissDoctorChanges(const QString &doctorId);
  // (切片医生离线报告已拆分到 SliceDoctorViewModel：它们不是对话行，
  // 不随 AI 生命周期清除。报告卡的"请 AI 分析"按钮经 sendMessage 走
  // 普通聊天路径，是唯一显式的 AI 动作。)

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
  // Per-request deep-thinking control (docs/ai-control.md): the sticky
  // choice changed, or the runtime's model/protocol reconfiguration changed
  // the capability class (supported <-> unsupported).
  void thinkingChoiceChanged();
  void thinkingPolicyChanged();

 private:
  // CAD staging backend behind the cad_stage cards (resolved through the
  // agent runtime's tool registry; null when the registry/headless host has
  // no parametric CAD service wired).
  OWzx::CadParametricService *cadParametricService() const;
  // Config backend for the slice-doctor transaction (tier resolution,
  // effective reads, atomic batch writes); null in headless constructions.
  ConfigViewModel *doctorConfigViewModel() const;
  // 对话生命周期契约（docs/ai-control.md）：关闭 AI 即关闭并清除对话。
  // clearConversation 丢弃转录并取消在途照片分析；之后的迟到助手回调
  // （runtimeReady/assistantDelta/tool 卡片/permission/error）被
  // conversationClosed_ 守卫丢弃，不得重新污染转录。离线切片医生报告
  // 走独立的 SliceDoctorViewModel，不经这里、不受清除影响。
  void clearConversation();
  bool conversationClosed() const { return conversationClosed_; }
  // Row lookup for id-carrying cards (photo_consent / photo_diagnosis /
  // slice_doctor); -1 when absent. Matches newest-first like every other
  // transcript scan.
  int rowOfCard(const QString &kind, const QString &idKey, const QString &id) const;
  // PhotoDiagnosisService outcome handlers: settle the analyzing card in
  // place, then open a slice_doctor confirmation card when the model
  // proposed parameter changes.
  void onPhotoDiagnosisFinished(const QVariantMap &result);
  void onPhotoDiagnosisFailed(const QVariantMap &failure);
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
  OWzx::PhotoDiagnosisService *photoService_ = nullptr;
  // Set only when the ctor created the photo service itself (child QObject;
  // lifetime rides the QObject parent chain — never deleted here).
  OWzx::PhotoDiagnosisService *ownedPhotoService_ = nullptr;
  // Stable card ids ("photo-consent-N" / "photo-diag-N" / "slice-doctor-N"
  // / "slice-report-N" — the report id arrives inside the controller's
  // payload; the counter below only guards uniqueness).
  int m_nextPhotoCardId = 0;
  int m_nextDoctorCardId = 0;
  AiMessageListModel messageModel_;
  bool enabled_ = false;
  QTimer deltaFlushTimer_;
  QString pendingThinkingDelta_;
  QString pendingAssistantDelta_;
  QString pendingDraftId_;
  int pendingDraftBytes_ = -1; // < 0: no draft progress pending
  QString pendingDraftPreview_;
  // 关闭 AI 后置位：对话已清除，迟到的助手回调一律丢弃。（追加在类尾，
  // 不改变既有成员的偏移——树上已编译 TU 的内联访问器依赖旧偏移。）
  bool conversationClosed_ = false;
  // 切片医生离线报告存储（自持子对象，见 sliceDoctorReports）。
  OWzx::SliceDoctorViewModel *doctorStore_ = nullptr;
};
