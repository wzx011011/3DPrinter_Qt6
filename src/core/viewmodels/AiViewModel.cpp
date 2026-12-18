// AiViewModel implementation -- see AiViewModel.h for the contract.

#include "AiViewModel.h"

#include "AiMessageDecorate.h"

#include "core/ai/AppToolRegistry.h"
#include "core/services/CadParametricService.h"

#include <QDateTime>

AiMessageListModel::AiMessageListModel(QObject *parent) : QAbstractListModel(parent) {}

int AiMessageListModel::rowCount(const QModelIndex &parent) const {
  return parent.isValid() ? 0 : entries_.size();
}

QVariant AiMessageListModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || index.row() < 0 || index.row() >= entries_.size())
    return {};
  const QVariantMap &entry = entries_.at(index.row());
  switch (role) {
    case EntryRole: return entry;
    case KindRole: return entry.value(QStringLiteral("kind"));
    case TextRole: return entry.value(QStringLiteral("text"));
    case StreamingRole: return entry.value(QStringLiteral("streaming"));
    case ToolNameRole: return entry.value(QStringLiteral("toolName"));
    case ToolLabelRole: return entry.value(QStringLiteral("toolLabel"));
    case ToolDetailRole: return entry.value(QStringLiteral("toolDetail"));
    case ToolResultRole: return entry.value(QStringLiteral("toolResult"));
    case ToolOkRole: return entry.value(QStringLiteral("toolOk"));
    case RiskTextRole: return entry.value(QStringLiteral("riskText"));
    case ReadOnlyRole: return entry.value(QStringLiteral("readOnly"));
    case CallIdRole: return entry.value(QStringLiteral("callId"));
    case PendingRole: return entry.value(QStringLiteral("pending"));
    case GrantedRole: return entry.value(QStringLiteral("granted"));
    case CollapsedRole: return entry.value(QStringLiteral("collapsed"));
    case DurationMsRole: return entry.value(QStringLiteral("durationMs"));
    case DraftingRole: return entry.value(QStringLiteral("drafting"));
    case DraftBytesRole: return entry.value(QStringLiteral("draftBytes"));
    case DraftPreviewRole: return entry.value(QStringLiteral("draftPreview"));
    case StageTextRole: return entry.value(QStringLiteral("stageText"));
    case StagedIdRole: return entry.value(QStringLiteral("stagedId"));
    case StagedStateRole: return entry.value(QStringLiteral("stagedState"));
    default: return {};
  }
}

QHash<int, QByteArray> AiMessageListModel::roleNames() const {
  return {
      {EntryRole, "entry"},
      {KindRole, "kind"},
      {TextRole, "text"},
      {StreamingRole, "streaming"},
      {ToolNameRole, "toolName"},
      {ToolLabelRole, "toolLabel"},
      {ToolDetailRole, "toolDetail"},
      {ToolResultRole, "toolResult"},
      {ToolOkRole, "toolOk"},
      {RiskTextRole, "riskText"},
      {ReadOnlyRole, "readOnly"},
      {CallIdRole, "callId"},
      {PendingRole, "pending"},
      {GrantedRole, "granted"},
      {CollapsedRole, "collapsed"},
      {DurationMsRole, "durationMs"},
      {DraftingRole, "drafting"},
      {DraftBytesRole, "draftBytes"},
      {DraftPreviewRole, "draftPreview"},
      {StageTextRole, "stageText"},
      {StagedIdRole, "stagedId"},
      {StagedStateRole, "stagedState"},
  };
}

QVariantMap AiMessageListModel::entryAt(int row) const {
  return (row >= 0 && row < entries_.size()) ? entries_.at(row) : QVariantMap();
}

void AiMessageListModel::resetEntries(const QList<QVariantMap> &entries) {
  beginResetModel();
  entries_ = entries;
  endResetModel();
  emit countChanged();
}

void AiMessageListModel::appendEntry(QVariantMap entry) {
  const int row = entries_.size();
  beginInsertRows(QModelIndex(), row, row);
  entries_.append(std::move(entry));
  endInsertRows();
  emit countChanged();
  while (entries_.size() > kMaxEntries) {
    beginRemoveRows(QModelIndex(), 0, 0);
    entries_.removeFirst();
    endRemoveRows();
  }
}

bool AiMessageListModel::updateEntry(int row, const QVariantMap &entry,
                                     const QList<int> &roles) {
  if (row < 0 || row >= entries_.size())
    return false;
  entries_[row] = entry;
  const QModelIndex modelIndex = index(row);
  emit dataChanged(modelIndex, modelIndex, roles);
  return true;
}

AiViewModel::AiViewModel(OWzx::NativeAiAgentRuntime *service, QObject *parent)
    : QObject(parent), service_(service) {
  connect(&messageModel_, &AiMessageListModel::countChanged,
          this, &AiViewModel::messageCountChanged);
  // Streaming coalescing clock: ~20 Hz ceiling on large-row token patches.
  deltaFlushTimer_.setSingleShot(true);
  deltaFlushTimer_.setInterval(50);
  connect(&deltaFlushTimer_, &QTimer::timeout, this, &AiViewModel::flushPendingDeltas);
  if (!service_)
    return;

  connect(service_, &OWzx::NativeAiAgentRuntime::runtimeReady, this,
          [this](const QString &version) {
            // Avoid stacking duplicate ready banners on settings re-apply.
            if (messageModel_.count() > 0) {
              emit statusChanged();
              return;
            }
            QVariantMap entry;
            entry.insert(QStringLiteral("kind"), QStringLiteral("assistant"));
            entry.insert(QStringLiteral("streaming"), false);
            entry.insert(QStringLiteral("text"),
                         QStringLiteral("AI 助手已就绪（%1）").arg(version));
            appendEntry(entry);
          });

  connect(service_, &OWzx::NativeAiAgentRuntime::assistantDelta, this,
          [this](const QString &delta) {
            if (delta.isEmpty())
              return;
            const int last = messageModel_.count() - 1;
            if (last >= 0) {
              QVariantMap entry = messageModel_.entryAt(last);
              if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("assistant")
                  && entry.value(QStringLiteral("streaming")).toBool()) {
                // dataChanged on the existing row ONLY -- never a
                // reset/insert, which would rebuild every ListView delegate
                // and fling the chat view back to the top on each token.
                streamDeltaIntoRow(last, entry, delta, /*thinking=*/false);
                return;
              }
            }
            // First visible reply token of the turn: flush the coalesced
            // reasoning tail onto its row and fold the card BEFORE the bubble
            // opens (the finalize helper flushes coalesced buffers first, so
            // buffered tokens land on their rows before any state flips).
            // Running this per token would flush the assistant buffer on
            // every delta and defeat the 50 ms coalescing — one dataChanged
            // per token is the streaming CPU freeze this contract fixes.
            finalizeStreamingThinking();
            // First token of the turn: create the streaming bubble instantly
            // (0 ms time-to-first-token).
            QVariantMap entry;
            entry.insert(QStringLiteral("kind"), QStringLiteral("assistant"));
            entry.insert(QStringLiteral("streaming"), true);
            entry.insert(QStringLiteral("text"), delta);
            appendEntry(entry);
          });

  // Live reasoning: stream thinking deltas into ONE row via dataChanged only
  // (same flicker-free contract as the assistant bubble). The card
  // auto-collapses at the next turn boundary via finalizeStreamingThinking.
  connect(service_, &OWzx::NativeAiAgentRuntime::thinkingDelta, this,
          [this](const QString &delta) {
            if (delta.isEmpty())
              return;
            const int last = messageModel_.count() - 1;
            if (last >= 0) {
              QVariantMap entry = messageModel_.entryAt(last);
              if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("thinking")
                  && entry.value(QStringLiteral("streaming")).toBool()) {
                streamDeltaIntoRow(last, entry, delta, /*thinking=*/true);
                return;
              }
            }
            // First token of a reasoning phase: open the card instantly.
            QVariantMap entry;
            entry.insert(QStringLiteral("kind"), QStringLiteral("thinking"));
            entry.insert(QStringLiteral("streaming"), true);
            entry.insert(QStringLiteral("collapsed"), false);
            entry.insert(QStringLiteral("startedMs"),
                         QDateTime::currentMSecsSinceEpoch());
            entry.insert(QStringLiteral("text"), delta);
            appendEntry(entry);
          });

  connect(service_, &OWzx::NativeAiAgentRuntime::assistantTextChanged, this,
          [this](const QString &text) {
            // Authoritative full text supersedes any buffered tokens; land
            // them first so nothing races ahead of the replacement.
            flushPendingDeltas();
            const int last = messageModel_.count() - 1;
            if (last >= 0) {
              QVariantMap entry = messageModel_.entryAt(last);
              if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("assistant")
                  && entry.value(QStringLiteral("streaming")).toBool()) {
                entry.insert(QStringLiteral("text"), text);
                entry.insert(QStringLiteral("streaming"), false);
                patchEntry(last, entry,
                           {AiMessageListModel::EntryRole, AiMessageListModel::TextRole,
                            AiMessageListModel::StreamingRole});
                // Once-per-turn boundary: refresh the compat QVariantList.
                emit messagesChanged();
                return;
              }
            }
            QVariantMap entry;
            entry.insert(QStringLiteral("kind"), QStringLiteral("assistant"));
            entry.insert(QStringLiteral("streaming"), false);
            entry.insert(QStringLiteral("text"), text);
            appendEntry(entry);
          });

  // Live tool-call drafting: the model name arrives while its JSON arguments
  // are still streaming. Open a decorated card immediately (friendly Chinese
  // title) so the 10-30s CAD-script generation wait is never a blank gap.
  connect(service_, &OWzx::NativeAiAgentRuntime::toolDraftStarted, this,
          [this](const QString &id, const QString &name) {
            finalizeStreamingThinking();
            finalizeStreamingBubble();
            QVariantMap entry;
            entry.insert(QStringLiteral("kind"), QStringLiteral("tool"));
            entry.insert(QStringLiteral("id"), id);
            entry.insert(QStringLiteral("streaming"), false);
            entry.insert(QStringLiteral("drafting"), true);
            entry.insert(QStringLiteral("draftBytes"), 0);
            entry.insert(QStringLiteral("draftPreview"), QString());
            entry.insert(QStringLiteral("startedMs"), QDateTime::currentMSecsSinceEpoch());
            entry = OWzx::AiMessageDecorate::decorateToolEntry(std::move(entry), name,
                                                               QJsonObject{});
            appendEntry(entry);
          });

  // Draft progress: throttled upstream, and coalesced here on top so an
  // extreme partial-JSON flood still only reaches QML at ~20 Hz. The first
  // event of a card applies synchronously (instant KB counter); later events
  // keep only the newest absolute payload via the shared flush timer.
  connect(service_, &OWzx::NativeAiAgentRuntime::toolDraftProgress, this,
          [this](const QString &id, const QString &name, int bytes, const QString &preview) {
            Q_UNUSED(name);
            for (int i = messageModel_.count() - 1; i >= 0; --i) {
              QVariantMap entry = messageModel_.entryAt(i);
              if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("tool")
                  && entry.value(QStringLiteral("id")).toString() == id
                  && entry.value(QStringLiteral("drafting")).toBool()) {
                if (entry.value(QStringLiteral("draftBytes")).toInt() == 0) {
                  entry.insert(QStringLiteral("draftBytes"), bytes);
                  entry.insert(QStringLiteral("draftPreview"), preview);
                  patchEntry(i, entry,
                             {AiMessageListModel::EntryRole, AiMessageListModel::DraftBytesRole,
                              AiMessageListModel::DraftPreviewRole});
                } else {
                  pendingDraftId_ = id;
                  pendingDraftBytes_ = bytes;
                  pendingDraftPreview_ = preview;
                  if (!deltaFlushTimer_.isActive())
                    deltaFlushTimer_.start();
                }
                return;
              }
            }
          });

  // Tool execution stage line (e.g. CAD sandbox build -> 4-view capture).
  connect(service_, &OWzx::NativeAiAgentRuntime::toolProgressText, this,
          [this](const QString &id, const QString &stageText) {
            for (int i = messageModel_.count() - 1; i >= 0; --i) {
              QVariantMap entry = messageModel_.entryAt(i);
              if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("tool")
                  && entry.value(QStringLiteral("id")).toString() == id) {
                entry.insert(QStringLiteral("stageText"), stageText);
                patchEntry(i, entry,
                           {AiMessageListModel::EntryRole, AiMessageListModel::StageTextRole});
                return;
              }
            }
          });

  connect(service_, &OWzx::NativeAiAgentRuntime::toolUseStarted, this,
          [this](const QString &id, const QString &name, const QJsonObject &input) {
            finalizeStreamingThinking();
            finalizeStreamingBubble();
            // Upgrade a streamed draft card IN PLACE (same call id): the row
            // already exists from toolDraftStarted, so the card count never
            // duplicates and the user watches draft -> execute in one card.
            for (int i = messageModel_.count() - 1; i >= 0; --i) {
              QVariantMap entry = messageModel_.entryAt(i);
              if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("tool")
                  && entry.value(QStringLiteral("id")).toString() == id
                  && entry.value(QStringLiteral("drafting")).toBool()) {
                entry.insert(QStringLiteral("drafting"), false);
                entry.insert(QStringLiteral("draftPreview"), QString());
                entry = OWzx::AiMessageDecorate::decorateToolEntry(std::move(entry), name,
                                                                   input);
                patchEntry(i, entry,
                           {AiMessageListModel::EntryRole, AiMessageListModel::DraftingRole,
                            AiMessageListModel::DraftPreviewRole,
                            AiMessageListModel::ToolNameRole,
                            AiMessageListModel::ToolLabelRole,
                            AiMessageListModel::ToolDetailRole,
                            AiMessageListModel::ToolResultRole,
                            AiMessageListModel::ToolOkRole,
                            AiMessageListModel::RiskTextRole,
                            AiMessageListModel::ReadOnlyRole});
                emit messagesChanged();
                return;
              }
            }
            QVariantMap entry;
            entry.insert(QStringLiteral("kind"), QStringLiteral("tool"));
            entry.insert(QStringLiteral("id"), id);
            entry.insert(QStringLiteral("streaming"), false);
            entry.insert(QStringLiteral("drafting"), false);
            entry.insert(QStringLiteral("startedMs"), QDateTime::currentMSecsSinceEpoch());
            entry = OWzx::AiMessageDecorate::decorateToolEntry(std::move(entry), name, input);
            appendEntry(entry);
          });

  connect(service_, &OWzx::NativeAiAgentRuntime::toolUseFinished, this,
          [this](const QString &id, bool ok, const QString &summary) {
            for (int i = messageModel_.count() - 1; i >= 0; --i) {
              QVariantMap entry = messageModel_.entryAt(i);
              if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("tool")
                  && entry.value(QStringLiteral("id")).toString() == id) {
                const qint64 started = entry.value(QStringLiteral("startedMs")).toLongLong();
                entry.insert(QStringLiteral("drafting"), false);
                entry.insert(QStringLiteral("stageText"), QString());
                entry.insert(QStringLiteral("toolOk"), ok);
                entry.insert(QStringLiteral("toolSummary"), summary.left(200));
                entry.insert(QStringLiteral("toolResult"),
                             OWzx::AiMessageDecorate::friendlyResult(ok, summary));
                entry.insert(QStringLiteral("durationMs"),
                             started > 0
                                 ? QDateTime::currentMSecsSinceEpoch() - started
                                 : 0);
                patchEntry(i, entry,
                           {AiMessageListModel::EntryRole, AiMessageListModel::DraftingRole,
                            AiMessageListModel::StageTextRole,
                            AiMessageListModel::ToolOkRole,
                            AiMessageListModel::ToolResultRole,
                            AiMessageListModel::DurationMsRole});
                break;
              }
            }
            emit messagesChanged();
          });

  connect(service_, &OWzx::NativeAiAgentRuntime::permissionRequested, this,
          [this](int callId, const QString &tool, const QJsonObject &input) {
            finalizeStreamingThinking();
            finalizeStreamingBubble();
            QVariantMap entry;
            entry.insert(QStringLiteral("kind"), QStringLiteral("permission"));
            entry.insert(QStringLiteral("callId"), callId);
            entry.insert(QStringLiteral("pending"), true);
            entry = OWzx::AiMessageDecorate::decorateToolEntry(std::move(entry), tool, input);
            appendEntry(entry);
          });

  connect(service_, &OWzx::NativeAiAgentRuntime::turnFinished, this,
          [this](bool isError, int durationMs, const QString &) {
            settleStreamingRows();
            if (isError) {
              QVariantMap entry;
              entry.insert(QStringLiteral("kind"), QStringLiteral("error"));
              entry.insert(QStringLiteral("text"),
                           QStringLiteral("本轮对话异常结束（%1 ms），可重试或检查网络与配置")
                               .arg(durationMs));
              appendEntry(entry);
            }
            emit messagesChanged();
          });

  connect(service_, &OWzx::NativeAiAgentRuntime::chatError, this,
          [this](const QString &message) {
            settleStreamingRows();
            QVariantMap entry;
            entry.insert(QStringLiteral("kind"), QStringLiteral("error"));
            entry.insert(QStringLiteral("text"), message);
            appendEntry(entry);
          });

  connect(service_, &OWzx::NativeAiAgentRuntime::conversationReset, this, [this] {
    // Land (or drop) any buffered tokens before the wipe so they can never
    // leak into the next turn's rows.
    flushPendingDeltas();
    messageModel_.resetEntries({});
    emit messagesChanged();
  });
  connect(service_, &OWzx::NativeAiAgentRuntime::stateChanged,
          this, &AiViewModel::statusChanged);
  // Live activity (phase/text/round) relays straight to QML for the header
  // subtitle and bottom activity bar.
  connect(service_, &OWzx::NativeAiAgentRuntime::activityChanged,
          this, &AiViewModel::activityChanged);

  // ── Staged async CAD builds (方案 1, smart placement confirmation) ────────
  // The CAD sandbox finished while the target plate already had models: the
  // runtime path staged the build (the plate, selection and camera stay
  // untouched) and AiViewModel inserts a kind:"cad_stage" confirmation card
  // with three actions (place here / new plate / dismiss).
  if (OWzx::CadParametricService *cad = cadParametricService()) {
    connect(cad, &OWzx::CadParametricService::buildStaged, this,
            [this](const QString &stagedId, const QVariantMap &card) {
              finalizeStreamingThinking();
              finalizeStreamingBubble();
              QVariantMap entry = card;
              entry.insert(QStringLiteral("kind"), QStringLiteral("cad_stage"));
              entry.insert(QStringLiteral("stagedId"), stagedId);
              entry.insert(QStringLiteral("stagedState"), QStringLiteral("pending"));
              appendEntry(entry);
            });
    connect(cad, &OWzx::CadParametricService::stagedBuildResolved, this,
            [this](const QString &stagedId, const QString &resolution) {
              // In-place row patch: the card flips its buttons to a resolved
              // state line via dataChanged, never a model reset.
              for (int i = messageModel_.count() - 1; i >= 0; --i) {
                QVariantMap entry = messageModel_.entryAt(i);
                if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("cad_stage")
                    && entry.value(QStringLiteral("stagedId")).toString() == stagedId) {
                  entry.insert(QStringLiteral("stagedState"), resolution);
                  patchEntry(i, entry,
                             {AiMessageListModel::EntryRole,
                              AiMessageListModel::StagedIdRole,
                              AiMessageListModel::StagedStateRole});
                  break;
                }
              }
              emit messagesChanged();
            });
  }
}

OWzx::CadParametricService *AiViewModel::cadParametricService() const {
  return service_ && service_->registry() ? service_->registry()->cadService()
                                          : nullptr;
}

QVariantList AiViewModel::messages() const {
  QVariantList out;
  out.reserve(messageModel_.count());
  for (int i = 0; i < messageModel_.count(); ++i)
    out.append(messageModel_.entryAt(i));
  return out;
}

QVariantList AiViewModel::suggestionPrompts() const {
  return QVariantList{
      tr("帮我建一个卡在 28 mm 桌边的耳机挂钩，宽 35 mm、带防滑挡唇与圆角，底部平放免支撑打印"),
      tr("帮我建一个 2×1 Gridfinity 风格桌面收纳盒，总高 35 mm、带可调隔板与圆角内壁"),
      tr("查看当前打印板上的模型和关键切片参数"),
      tr("把层高改为 0.16 mm、填充密度 20% 并开启树状支撑"),
      tr("自动排版当前打印板并执行切片"),
      tr("检查当前模型的悬垂与强度风险并给出参数建议"),
  };
}

bool AiViewModel::busy() const { return service_ && service_->busy(); }

bool AiViewModel::available() const { return service_ && service_->running(); }

void AiViewModel::setEnabled(bool enabled) {
  if (enabled_ == enabled)
    return;
  enabled_ = enabled;
  emit statusChanged();
}

bool AiViewModel::sendMessage(const QString &text) {
  const QString trimmed = text.trimmed();
  if (trimmed.isEmpty() || !enabled_ || !available() || busy())
    return false;
  QVariantMap entry;
  entry.insert(QStringLiteral("kind"), QStringLiteral("user"));
  entry.insert(QStringLiteral("text"), trimmed);
  appendEntry(entry);
  return service_->sendMessage(trimmed);
}

void AiViewModel::cancelTurn() {
  flushPendingDeltas();
  if (service_)
    service_->cancelTurn();
}

void AiViewModel::clearHistory() {
  flushPendingDeltas();
  if (service_)
    service_->resetConversation();
}

void AiViewModel::answerPermission(int callId, bool allow) {
  for (int i = messageModel_.count() - 1; i >= 0; --i) {
    QVariantMap entry = messageModel_.entryAt(i);
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("permission")
        && entry.value(QStringLiteral("callId")).toInt() == callId
        && entry.value(QStringLiteral("pending")).toBool()) {
      entry.insert(QStringLiteral("pending"), false);
      entry.insert(QStringLiteral("granted"), allow);
      patchEntry(i, entry,
                 {AiMessageListModel::EntryRole, AiMessageListModel::PendingRole,
                  AiMessageListModel::GrantedRole});
      break;
    }
  }
  emit messagesChanged();
  if (service_)
    service_->answerPermission(callId, allow);
}

bool AiViewModel::placeStagedCadModel(const QString &stagedId, bool onNewPlate) {
  OWzx::CadParametricService *cad = cadParametricService();
  if (!cad || stagedId.isEmpty())
    return false;
  // The service emits stagedBuildResolved("placed_current" / "placed_new")
  // synchronously on success, which patches the cad_stage card in place.
  return cad->placeStagedBuild(stagedId, onNewPlate);
}

void AiViewModel::dismissStagedCadModel(const QString &stagedId) {
  OWzx::CadParametricService *cad = cadParametricService();
  if (!cad || stagedId.isEmpty())
    return;
  cad->dismissStagedBuild(stagedId);
}

void AiViewModel::appendEntry(const QVariantMap &entry) {
  messageModel_.appendEntry(entry);
  emit messagesChanged();
}

void AiViewModel::finalizeStreamingBubble() {
  // Buffered tokens land on the still-streaming row before the flag flips.
  flushPendingDeltas();
  const int last = messageModel_.count() - 1;
  if (last < 0)
    return;
  QVariantMap entry = messageModel_.entryAt(last);
  if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("assistant")
      && entry.value(QStringLiteral("streaming")).toBool()) {
    entry.insert(QStringLiteral("streaming"), false);
    patchEntry(last, entry,
               {AiMessageListModel::EntryRole, AiMessageListModel::StreamingRole});
  }
}

void AiViewModel::finalizeStreamingThinking() {
  // Buffered tokens land on the still-streaming row before the flag flips.
  flushPendingDeltas();
  // The active streaming thinking row is always the newest "thinking" row;
  // collapse it to a quiet "thought for Xs" line at every turn boundary.
  for (int i = messageModel_.count() - 1; i >= 0; --i) {
    QVariantMap entry = messageModel_.entryAt(i);
    if (entry.value(QStringLiteral("kind")).toString() != QLatin1String("thinking"))
      continue;
    if (!entry.value(QStringLiteral("streaming")).toBool())
      return;
    const qint64 started = entry.value(QStringLiteral("startedMs")).toLongLong();
    entry.insert(QStringLiteral("streaming"), false);
    entry.insert(QStringLiteral("collapsed"), true);
    entry.insert(QStringLiteral("durationMs"),
                 started > 0 ? QDateTime::currentMSecsSinceEpoch() - started : 0);
    patchEntry(i, entry,
               {AiMessageListModel::EntryRole, AiMessageListModel::StreamingRole,
                AiMessageListModel::CollapsedRole, AiMessageListModel::DurationMsRole});
    return;
  }
}

void AiViewModel::settleStreamingRows() {
  finalizeStreamingBubble();
  finalizeStreamingThinking();
  // Close any tool card left mid-draft (aborted/errored turn) so no card
  // stays stuck in the pulsing "drafting" state forever. Also finalize cards
  // that were started but whose async completion never arrived (e.g. the CAD
  // sandbox was still running when the turn was cancelled): without this
  // they would render "running" forever.
  for (int i = messageModel_.count() - 1; i >= 0; --i) {
    QVariantMap entry = messageModel_.entryAt(i);
    if (entry.value(QStringLiteral("kind")).toString() != QLatin1String("tool"))
      continue;
    const qint64 started = entry.value(QStringLiteral("startedMs")).toLongLong();
    const bool drafting = entry.value(QStringLiteral("drafting")).toBool();
    const bool finished = entry.contains(QStringLiteral("toolOk"));
    if (!drafting && finished)
      continue;
    if (drafting) {
      entry.insert(QStringLiteral("drafting"), false);
      entry.insert(QStringLiteral("draftPreview"), QString());
    } else if (!finished) {
      // Started but never finished: the turn ended under it (cancelled).
      entry.insert(QStringLiteral("toolOk"), false);
      entry.insert(QStringLiteral("toolResult"), QStringLiteral("已取消"));
    }
    entry.insert(QStringLiteral("stageText"), QString());
    entry.insert(QStringLiteral("durationMs"),
                 started > 0 ? QDateTime::currentMSecsSinceEpoch() - started : 0);
    patchEntry(i, entry,
               {AiMessageListModel::EntryRole, AiMessageListModel::DraftingRole,
                AiMessageListModel::DraftPreviewRole, AiMessageListModel::StageTextRole,
                AiMessageListModel::ToolOkRole, AiMessageListModel::ToolResultRole,
                AiMessageListModel::DurationMsRole});
  }
}

void AiViewModel::toggleEntryExpanded(int row) {
  if (row < 0 || row >= messageModel_.count())
    return;
  QVariantMap entry = messageModel_.entryAt(row);
  if (entry.value(QStringLiteral("kind")).toString() != QLatin1String("thinking"))
    return;
  entry.insert(QStringLiteral("collapsed"),
               !entry.value(QStringLiteral("collapsed")).toBool());
  patchEntry(row, entry,
             {AiMessageListModel::EntryRole, AiMessageListModel::CollapsedRole});
}

bool AiViewModel::patchEntry(int row, const QVariantMap &entry, const QList<int> &roles) {
  QList<int> changedRoles = roles;
  if (!changedRoles.contains(AiMessageListModel::EntryRole))
    changedRoles.append(AiMessageListModel::EntryRole);
  return messageModel_.updateEntry(row, entry, changedRoles);
}

void AiViewModel::streamDeltaIntoRow(int row, const QVariantMap &entry,
                                     const QString &delta, bool thinking) {
  QString text = entry.value(QStringLiteral("text")).toString();
  if (text.size() < kDeltaSyncFlushChars) {
    // Small row: shaping a short string is negligible, so keep the per-token
    // update contract (pinned by unit tests) and instant token latency.
    text += delta;
    if (thinking && text.size() > kMaxThinkingChars)
      text = text.right(kMaxThinkingChars);
    QVariantMap patched = entry;
    patched.insert(QStringLiteral("text"), text);
    patchEntry(row, patched,
               {AiMessageListModel::EntryRole, AiMessageListModel::TextRole});
    return;
  }
  // Large row: buffer and coalesce to a ~20 Hz dataChanged ceiling. Applying
  // every token synchronously made CoreText/HarfBuzz re-shape a multi-KB CJK
  // document hundreds of times per second (the 100%-CPU streaming freeze).
  if (thinking)
    pendingThinkingDelta_ += delta;
  else
    pendingAssistantDelta_ += delta;
  if (!deltaFlushTimer_.isActive())
    deltaFlushTimer_.start();
}

void AiViewModel::applyDeltaToStreamingRow(const QString &kind, const QString &delta) {
  const int last = messageModel_.count() - 1;
  if (last < 0)
    return;
  QVariantMap entry = messageModel_.entryAt(last);
  if (entry.value(QStringLiteral("kind")).toString() != kind
      || !entry.value(QStringLiteral("streaming")).toBool())
    return; // row finalized / wiped meanwhile: drop the buffered tail
  QString text = entry.value(QStringLiteral("text")).toString() + delta;
  if (kind == QLatin1String("thinking") && text.size() > kMaxThinkingChars)
    text = text.right(kMaxThinkingChars);
  entry.insert(QStringLiteral("text"), text);
  patchEntry(last, entry,
             {AiMessageListModel::EntryRole, AiMessageListModel::TextRole});
}

void AiViewModel::flushPendingDeltas() {
  if (deltaFlushTimer_.isActive())
    deltaFlushTimer_.stop();
  if (!pendingThinkingDelta_.isEmpty()) {
    const QString delta = std::move(pendingThinkingDelta_);
    pendingThinkingDelta_.clear();
    applyDeltaToStreamingRow(QStringLiteral("thinking"), delta);
  }
  if (!pendingAssistantDelta_.isEmpty()) {
    const QString delta = std::move(pendingAssistantDelta_);
    pendingAssistantDelta_.clear();
    applyDeltaToStreamingRow(QStringLiteral("assistant"), delta);
  }
  if (pendingDraftBytes_ >= 0) {
    const QString id = std::move(pendingDraftId_);
    const int bytes = pendingDraftBytes_;
    const QString preview = std::move(pendingDraftPreview_);
    pendingDraftBytes_ = -1;
    pendingDraftId_.clear();
    pendingDraftPreview_.clear();
    for (int i = messageModel_.count() - 1; i >= 0; --i) {
      QVariantMap entry = messageModel_.entryAt(i);
      if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("tool")
          && entry.value(QStringLiteral("id")).toString() == id
          && entry.value(QStringLiteral("drafting")).toBool()) {
        entry.insert(QStringLiteral("draftBytes"), bytes);
        entry.insert(QStringLiteral("draftPreview"), preview);
        patchEntry(i, entry,
                   {AiMessageListModel::EntryRole, AiMessageListModel::DraftBytesRole,
                    AiMessageListModel::DraftPreviewRole});
        break;
      }
    }
  }
}
