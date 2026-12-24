// AiViewModel implementation -- see AiViewModel.h for the contract.

#include "AiViewModel.h"

#include "AiMessageDecorate.h"

#include "core/ai/AppToolRegistry.h"
#include "core/ai/PhotoDiagnosisService.h"
#include "core/ai/AiCliAdapter.h"
#include "core/services/CadParametricService.h"
#include "core/services/doctor/DoctorConfigTransaction.h"
#include "core/viewmodels/SliceDoctorViewModel.h"
#include "core/viewmodels/ConfigViewModel.h"

#include <QDateTime>
#include <QHash>
#include <QSet>

#include <algorithm>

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

AiViewModel::AiViewModel(OWzx::NativeAiAgentRuntime *service,
                         OWzx::PhotoDiagnosisService *photoService, QObject *parent)
    : QObject(parent), service_(service) {
  // No injected backend (production composition root): the view model owns
  // its photo service as a child QObject — BackendContext never touches it.
  if (photoService) {
    photoService_ = photoService;
  } else {
    ownedPhotoService_ = new OWzx::PhotoDiagnosisService(this);
    photoService_ = ownedPhotoService_;
  }
  // 切片医生离线报告存储（自持；SliceDoctorController 经本视图模型发布）。
  doctorStore_ = new OWzx::SliceDoctorViewModel(this);
  connect(&messageModel_, &AiMessageListModel::countChanged,
          this, &AiViewModel::messageCountChanged);
  // Streaming coalescing clock: ~20 Hz ceiling on large-row token patches.
  deltaFlushTimer_.setSingleShot(true);
  deltaFlushTimer_.setInterval(50);
  connect(&deltaFlushTimer_, &QTimer::timeout, this, &AiViewModel::flushPendingDeltas);
  if (!service_)
    return;

  connect(service_, &OWzx::NativeAiAgentRuntime::configurationChanged, this, [this] {
    clearReferenceImages();
    emit referenceDestinationChanged();
  });
  connect(service_, &OWzx::NativeAiAgentRuntime::runtimeReady, this,
          [this](const QString &version) {
            if (conversationClosed_)
              return; // 迟到回调：对话已随 AI 关闭被清除，不得污染
            // Keep the local task suggestions visible until the first prompt.
            if (service_->localOllama() || messageModel_.count() > 0) {
              emit statusChanged();
              return;
            }
            QVariantMap entry;
            entry.insert(QStringLiteral("kind"), QStringLiteral("assistant"));
            entry.insert(QStringLiteral("streaming"), false);
            entry.insert(QStringLiteral("text"),
                         tr("AI 助手已就绪（%1）").arg(version));
            appendEntry(entry);
          });

  connect(service_, &OWzx::NativeAiAgentRuntime::assistantDelta, this,
          [this](const QString &delta) {
            if (conversationClosed_)
              return; // 迟到回调：流式 token 不得在清除后重建行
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
            if (conversationClosed_)
              return; // 迟到回调：清除后不得新建工具草稿卡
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
            if (conversationClosed_)
              return; // 迟到回调：清除后不得新建/复活工具卡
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
            if (conversationClosed_)
              return; // 迟到回调：清除后不得新建权限卡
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
            if (conversationClosed_)
              return; // 迟到回调：清除后不得补写错误行
            if (isError && !service_->localOllama()) {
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
            if (conversationClosed_)
              return; // 迟到回调：清除后不得补写错误行
            settleStreamingRows();
            QVariantMap entry;
            entry.insert(QStringLiteral("kind"), QStringLiteral("error"));
            entry.insert(QStringLiteral("text"), message);
            appendEntry(entry);
          });

  connect(service_, &OWzx::NativeAiAgentRuntime::conversationReset, this, [this] {
    clearReferenceImages();
    // Land (or drop) any buffered tokens before the wipe so they can never
    // leak into the next turn's rows.
    flushPendingDeltas();
    messageModel_.resetEntries({});
    // A wiped transcript takes the photo flow's target rows with it: abort an
    // in-flight diagnosis instead of letting its late result patch nothing.
    if (photoService_)
      photoService_->cancelDiagnosis();
    emit messagesChanged();
  });
  connect(service_, &OWzx::NativeAiAgentRuntime::stateChanged,
          this, &AiViewModel::statusChanged);
  // Per-request deep-thinking control (docs/ai-control.md): model/protocol
  // reconfiguration may flip the capability class, so the composer control
  // (enabled / unsupported label) must refresh.
  connect(service_, &OWzx::NativeAiAgentRuntime::thinkingPolicyChanged,
          this, &AiViewModel::thinkingPolicyChanged);
  // Live activity (phase/text/round) relays straight to QML for the header
  // subtitle and bottom activity bar.
  connect(service_, &OWzx::NativeAiAgentRuntime::activityChanged,
          this, &AiViewModel::activityChanged);

  // ── Staged async CAD builds (方案 1, smart placement confirmation) ────────
  // The CAD sandbox finished while the target plate already had models: the
  // runtime path staged the build (the plate, selection and camera stay
  // untouched) and AiViewModel inserts a kind:"cad_stage" confirmation card
  // with three actions (original plate / new plate / dismiss).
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
    connect(cad, &OWzx::CadParametricService::stagedTargetChanged, this,
            [this](const QString &stagedId, int index) {
              const int row = rowOfCard(QStringLiteral("cad_stage"), QStringLiteral("stagedId"), stagedId);
              if (row < 0)
                return;
              auto entry = messageModel_.entryAt(row);
              entry.insert(QStringLiteral("targetPlateIndex"), index);
              patchEntry(row, entry, {AiMessageListModel::EntryRole});
              emit messagesChanged();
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

  // ── 打印失败照片排障 (photo troubleshoot, informed submission) ────────────
  // The service owns the request; this view model owns the transcript cards:
  // photo_consent (disclosure + confirmation), photo_diagnosis (structured
  // result) and the slice_doctor card gating every proposed parameter change.
  if (photoService_) {
    connect(photoService_, &OWzx::PhotoDiagnosisService::diagnosisFinished,
            this, &AiViewModel::onPhotoDiagnosisFinished);
    connect(photoService_, &OWzx::PhotoDiagnosisService::diagnosisFailed,
            this, &AiViewModel::onPhotoDiagnosisFailed);
  }
}

OWzx::CadParametricService *AiViewModel::cadParametricService() const {
  return service_ && service_->registry() ? service_->registry()->cadService()
                                          : nullptr;
}

ConfigViewModel *AiViewModel::doctorConfigViewModel() const {
  return service_ && service_->registry() ? service_->registry()->configService()
                                          : nullptr;
}

void AiViewModel::applyPhotoBackendSettings(const QString &baseUrl,
                                            const QString &apiKey,
                                            const QString &model,
                                            const QString &protocol) {
  if (!photoService_)
    return;
  OWzx::PhotoDiagnosisService::Config cfg;
  cfg.baseUrl = baseUrl;
  cfg.apiKey = apiKey;
  cfg.model = model;
  cfg.protocol = OWzx::aiProtocolFromString(protocol);
  photoService_->configure(cfg);
}

QObject *AiViewModel::sliceDoctorReports() const {
  return doctorStore_;
}

void AiViewModel::resetSliceDoctorReports() {
  // 结构性生命周期（新建/打开工程）调用；普通切片开场的 clear 信号不会
  // 到达这里（控制器按 slicing 状态过滤），在途结果由 epoch 失效。
  if (doctorStore_)
    doctorStore_->clearReports();
}

void AiViewModel::publishSliceDoctorReport(const QVariantMap &card) {
  // 离线报告不是对话行：直接落到自持的医生存储，不受对话生命周期影响
  // （聊天流式中的到站也无需延迟——存储与转录彻底解耦）。
  if (doctorStore_)
    doctorStore_->appendReport(card);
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
  if (enabled_ == enabled) {
    if (!enabled && !conversationClosed_) {
      // Repeated disable passes still owe a closed, empty conversation
      // (e.g. settings re-apply before the first enable ever ran).
      conversationClosed_ = true;
      clearConversation();
    }
    return;
  }
  enabled_ = enabled;
  conversationClosed_ = !enabled;
  if (!enabled)
    clearConversation(); // 关闭 AI 即关闭并清除对话
  emit statusChanged();
}

void AiViewModel::clearConversation() {
  clearReferenceImages();
  // Land (or drop) any buffered tokens, abort the in-flight photo analysis
  // (its rows belong to the wiped conversation) and wipe the transcript.
  flushPendingDeltas();
  messageModel_.resetEntries({});
  if (photoService_)
    photoService_->cancelDiagnosis();
  emit messagesChanged();
}

QString AiViewModel::thinkingChoice() const {
  if (!service_)
    return QStringLiteral("auto");
  switch (service_->thinkingChoice()) {
    case OWzx::NativeAiAgentRuntime::ThinkingChoice::Enabled:
      return QStringLiteral("deep");
    case OWzx::NativeAiAgentRuntime::ThinkingChoice::Disabled:
      return QStringLiteral("fast");
    case OWzx::NativeAiAgentRuntime::ThinkingChoice::ModelDefault:
      break;
  }
  return QStringLiteral("auto");
}

void AiViewModel::setThinkingChoice(const QString &choice) {
  if (!service_)
    return;
  using Choice = OWzx::NativeAiAgentRuntime::ThinkingChoice;
  Choice next = Choice::ModelDefault;
  if (choice == QLatin1String("deep"))
    next = Choice::Enabled;
  else if (choice == QLatin1String("fast"))
    next = Choice::Disabled;
  if (service_->thinkingChoice() == next)
    return;
  service_->setThinkingChoice(next);
  emit thinkingChoiceChanged();
}

bool AiViewModel::thinkingSupported() const {
  return service_ && service_->thinkingCapability() !=
                         OWzx::NativeAiAgentRuntime::ThinkingCapability::Unsupported;
}

bool AiViewModel::sendMessage(const QString &text) { return submit(text, false); }

bool AiViewModel::sendLocalCad(const QString &text) {
  return service_ && service_->localOllama() && service_->registry() && submit(text, true);
}

bool AiViewModel::submit(const QString &text, bool localCad) {
  if (referenceLoading_ || !referenceAttachments_.isEmpty() || !referenceError_.isEmpty())
    return false;
  const QString trimmed = text.trimmed();
  if (trimmed.isEmpty() || !enabled_ || !available() || busy())
    return false;
  QVariantMap entry;
  entry.insert(QStringLiteral("kind"), QStringLiteral("user"));
  entry.insert(QStringLiteral("text"), trimmed);
  appendEntry(entry);
  return localCad ? service_->sendLocalCad(trimmed) : service_->sendMessage(trimmed);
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

// ── 打印失败照片排障 (photo troubleshoot) ─────────────────────────────────────

bool AiViewModel::photoTroubleshootCapable() const {
  return photoService_ && enabled_
      && photoService_->capability()
             == OWzx::PhotoDiagnosisService::Capability::VisionReady;
}

int AiViewModel::rowOfCard(const QString &kind, const QString &idKey,
                           const QString &id) const {
  if (id.isEmpty())
    return -1;
  for (int i = messageModel_.count() - 1; i >= 0; --i) {
    const QVariantMap entry = messageModel_.entryAt(i);
    if (entry.value(QStringLiteral("kind")).toString() == kind
        && entry.value(idKey).toString() == id)
      return i;
  }
  return -1;
}

QVariantMap AiViewModel::preparePhotoDiagnosis(const QString &localFilePath) {
  QVariantMap out;
  out.insert(QStringLiteral("ok"), false);
  // Guards stay silent on the transcript while a chat turn is streaming:
  // appending rows mid-stream would split the streaming assistant bubble
  // (its in-place delta updates scan from the LAST row). The QML entry is
  // hidden while busy(), so these paths are unreachable through the UI.
  if (!photoService_) {
    out.insert(QStringLiteral("error"), tr("照片排障功能在本环境不可用。"));
    return out;
  }
  if (!enabled_ || !available()) {
    out.insert(QStringLiteral("error"), tr("请先启用并就绪 AI 助手，再使用照片排障。"));
    return out;
  }
  if (busy()) {
    out.insert(QStringLiteral("error"), tr("AI 正在回复，请等待当前轮结束后再提交照片。"));
    return out;
  }
  if (photoService_->busy()) {
    out.insert(QStringLiteral("error"), tr("已有照片分析在进行中，请稍候。"));
    return out;
  }
  if (photoService_->capability()
      != OWzx::PhotoDiagnosisService::Capability::VisionReady) {
    const QString reason = photoService_->capabilityMessage();
    QVariantMap entry;
    entry.insert(QStringLiteral("kind"), QStringLiteral("error"));
    entry.insert(QStringLiteral("text"), reason);
    appendEntry(entry);
    out.insert(QStringLiteral("error"), reason);
    return out;
  }

  const QVariantMap prep = photoService_->preparePhoto(localFilePath);
  if (!prep.value(QStringLiteral("ok")).toBool()) {
    QVariantMap entry;
    entry.insert(QStringLiteral("kind"), QStringLiteral("error"));
    entry.insert(QStringLiteral("text"),
                 prep.value(QStringLiteral("error")).toString());
    appendEntry(entry);
    out.insert(QStringLiteral("error"),
               prep.value(QStringLiteral("error")).toString());
    return out;
  }

  // Only one pending consent card may exist: preparing a new photo withdraws
  // the previous one (its prepared payload was never submitted).
  for (int i = messageModel_.count() - 1; i >= 0; --i) {
    QVariantMap entry = messageModel_.entryAt(i);
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("photo_consent")
        && entry.value(QStringLiteral("state")).toString() == QLatin1String("pending")) {
      entry.insert(QStringLiteral("state"), QStringLiteral("cancelled"));
      patchEntry(i, entry, {AiMessageListModel::EntryRole});
      break;
    }
  }

  const QString consentId =
      QStringLiteral("photo-consent-%1").arg(++m_nextPhotoCardId);
  QVariantMap entry;
  entry.insert(QStringLiteral("kind"), QStringLiteral("photo_consent"));
  entry.insert(QStringLiteral("consentId"), consentId);
  entry.insert(QStringLiteral("state"), QStringLiteral("pending"));
  entry.insert(QStringLiteral("fileName"),
               prep.value(QStringLiteral("fileName")).toString());
  entry.insert(QStringLiteral("widthPx"),
               prep.value(QStringLiteral("widthPx")).toInt());
  entry.insert(QStringLiteral("heightPx"),
               prep.value(QStringLiteral("heightPx")).toInt());
  entry.insert(QStringLiteral("sentWidthPx"),
               prep.value(QStringLiteral("sentWidthPx")).toInt());
  entry.insert(QStringLiteral("sentHeightPx"),
               prep.value(QStringLiteral("sentHeightPx")).toInt());
  entry.insert(QStringLiteral("payloadBytes"),
               prep.value(QStringLiteral("payloadBytes")).toInt());
  entry.insert(QStringLiteral("previewUrl"),
               prep.value(QStringLiteral("previewUrl")).toString());
  entry.insert(QStringLiteral("targetHost"), photoService_->endpointHost());
  appendEntry(entry);
  out.insert(QStringLiteral("ok"), true);
  out.insert(QStringLiteral("consentId"), consentId);
  return out;
}

bool AiViewModel::confirmPhotoDiagnosis(const QString &consentId, const QString &note) {
  if (!photoService_)
    return false;
  const int row = rowOfCard(QStringLiteral("photo_consent"),
                            QStringLiteral("consentId"), consentId);
  if (row < 0)
    return false;
  QVariantMap consent = messageModel_.entryAt(row);
  if (consent.value(QStringLiteral("state")).toString() != QLatin1String("pending"))
    return false;
  // Same streaming guard as prepare: the diagnosis card is a NEW transcript
  // row, so it must never appear while an assistant bubble is streaming.
  if (busy() || photoService_->busy())
    return false;
  if (!photoService_->hasPreparedPhoto()) {
    // The prepared payload was replaced/cleared after this consent was
    // opened: refuse instead of submitting something the card never showed.
    consent.insert(QStringLiteral("state"), QStringLiteral("cancelled"));
    patchEntry(row, consent, {AiMessageListModel::EntryRole});
    QVariantMap entry;
    entry.insert(QStringLiteral("kind"), QStringLiteral("error"));
    entry.insert(QStringLiteral("text"), tr("照片已失效，请重新选择图片。"));
    appendEntry(entry);
    return false;
  }

  consent.insert(QStringLiteral("state"), QStringLiteral("submitted"));
  patchEntry(row, consent, {AiMessageListModel::EntryRole});

  const QString diagId = QStringLiteral("photo-diag-%1").arg(++m_nextPhotoCardId);
  QVariantMap entry;
  entry.insert(QStringLiteral("kind"), QStringLiteral("photo_diagnosis"));
  entry.insert(QStringLiteral("diagId"), diagId);
  entry.insert(QStringLiteral("state"), QStringLiteral("analyzing"));
  entry.insert(QStringLiteral("fileName"),
               consent.value(QStringLiteral("fileName")).toString());
  entry.insert(QStringLiteral("previewUrl"),
               consent.value(QStringLiteral("previewUrl")).toString());
  entry.insert(QStringLiteral("sentWidthPx"),
               consent.value(QStringLiteral("sentWidthPx")).toInt());
  entry.insert(QStringLiteral("sentHeightPx"),
               consent.value(QStringLiteral("sentHeightPx")).toInt());
  entry.insert(QStringLiteral("payloadBytes"),
               consent.value(QStringLiteral("payloadBytes")).toInt());
  const QString trimmedNote = note.trimmed().left(500);
  entry.insert(QStringLiteral("note"), trimmedNote);
  appendEntry(entry);
  return photoService_->submitDiagnosis(trimmedNote);
}

void AiViewModel::cancelPhotoConsent(const QString &consentId) {
  const int row = rowOfCard(QStringLiteral("photo_consent"),
                            QStringLiteral("consentId"), consentId);
  if (row < 0)
    return;
  QVariantMap entry = messageModel_.entryAt(row);
  if (entry.value(QStringLiteral("state")).toString() != QLatin1String("pending"))
    return;
  entry.insert(QStringLiteral("state"), QStringLiteral("cancelled"));
  patchEntry(row, entry, {AiMessageListModel::EntryRole});
  emit messagesChanged();
}

void AiViewModel::cancelPhotoDiagnosis(const QString &diagId) {
  const int row = rowOfCard(QStringLiteral("photo_diagnosis"),
                            QStringLiteral("diagId"), diagId);
  if (row < 0)
    return;
  QVariantMap entry = messageModel_.entryAt(row);
  if (entry.value(QStringLiteral("state")).toString() != QLatin1String("analyzing"))
    return;
  if (photoService_)
    photoService_->cancelDiagnosis(); // failure signal settles the card
}

void AiViewModel::retryPhotoDiagnosis(const QString &diagId) {
  const int row = rowOfCard(QStringLiteral("photo_diagnosis"),
                            QStringLiteral("diagId"), diagId);
  if (row < 0 || !photoService_ || photoService_->busy())
    return;
  QVariantMap entry = messageModel_.entryAt(row);
  if (entry.value(QStringLiteral("state")).toString() != QLatin1String("failed")
      || !entry.value(QStringLiteral("retryable")).toBool())
    return;
  entry.insert(QStringLiteral("state"), QStringLiteral("analyzing"));
  entry.insert(QStringLiteral("errorKind"), QString());
  entry.insert(QStringLiteral("errorMessage"), QString());
  entry.insert(QStringLiteral("retryable"), false);
  patchEntry(row, entry, {AiMessageListModel::EntryRole});
  // Every synchronous refusal path below emits diagnosisFailed, which
  // settles this row; there is no silent-failure branch left.
  photoService_->submitDiagnosis(
      entry.value(QStringLiteral("note")).toString());
}

void AiViewModel::setDoctorChangeChecked(const QString &doctorId, int index, bool checked) {
  const int row = rowOfCard(QStringLiteral("slice_doctor"),
                            QStringLiteral("doctorId"), doctorId);
  if (row < 0 || index < 0)
    return;
  QVariantMap entry = messageModel_.entryAt(row);
  QVariantList changes = entry.value(QStringLiteral("changes")).toList();
  if (index >= changes.size())
    return;
  QVariantMap change = changes.at(index).toMap();
  change.insert(QStringLiteral("checked"), checked);
  changes.replace(index, change);
  entry.insert(QStringLiteral("changes"), changes);
  patchEntry(row, entry, {AiMessageListModel::EntryRole});
}

namespace {
// Caller-facing per-row text for one transaction outcome. Kept next to
// applyDoctorChanges so the kind strings and the localized sentences stay
// in one place.
QString doctorRowResultText(const OWzx::Doctor::DoctorRowResult &result) {
  if (result.ok) {
    const QString value =
        result.appliedValue.isEmpty() ? result.liveValue : result.appliedValue;
    QString text = AiViewModel::tr("已应用：%1").arg(value);
    if (!result.warning.isEmpty())
      text += AiViewModel::tr("；注意：%1").arg(result.warning);
    return text;
  }
  if (result.errorKind == QLatin1String("unknown_key"))
    return AiViewModel::tr("未知参数键，已拒绝：%1").arg(result.key);
  if (result.errorKind == QLatin1String("batch_refused"))
    return AiViewModel::tr("本批存在无效或已过期的行，整批未应用");
  if (result.errorKind == QLatin1String("readonly_key"))
    return AiViewModel::tr("只读参数，无法修改：%1").arg(result.key);
  if (result.errorKind == QLatin1String("unverified"))
    return AiViewModel::tr("无法重验当前值（缺少基线），整批未应用");
  if (result.errorKind == QLatin1String("stale_baseline"))
    return AiViewModel::tr("参数当前值已变为 %1，建议已过期，整批未应用")
        .arg(result.liveValue);
  if (result.errorKind == QLatin1String("invalid_value"))
    return AiViewModel::tr("建议值无法写入该参数，整批未应用：%1").arg(result.key);
  return AiViewModel::tr("写入失败，已整批回滚：%1")
      .arg(result.message.isEmpty() ? result.key : result.message);
}
} // namespace

bool AiViewModel::applyDoctorChanges(const QString &doctorId, const QVariantList &indices) {
  const int row = rowOfCard(QStringLiteral("slice_doctor"),
                            QStringLiteral("doctorId"), doctorId);
  if (row < 0 || indices.isEmpty())
    return false;
  QVariantMap entry = messageModel_.entryAt(row);
  if (entry.value(QStringLiteral("state")).toString() != QLatin1String("pending"))
    return false;
  ConfigViewModel *config = doctorConfigViewModel();
  if (!config)
    return false;

  QVariantList changes = entry.value(QStringLiteral("changes")).toList();
  // Transaction input = the SELECTED, not-yet-applied rows only (an applied
  // row is never re-applied; duplicate indices collapse).
  QVector<OWzx::Doctor::DoctorChange> batch;
  QSet<int> selected;
  for (const QVariant &indexVariant : indices) {
    const int index = indexVariant.toInt();
    if (index < 0 || index >= changes.size() || selected.contains(index))
      continue;
    selected.insert(index);
    const QVariantMap change = changes.at(index).toMap();
    if (change.value(QStringLiteral("applied")).toBool())
      continue;
    OWzx::Doctor::DoctorChange item;
    item.index = index;
    item.key = change.value(QStringLiteral("key")).toString();
    item.suggested = change.value(QStringLiteral("suggested")).toString();
    item.baseline = change.value(QStringLiteral("baseline")).toString();
    batch.append(item);
  }
  if (batch.isEmpty())
    return false;

  const OWzx::Doctor::DoctorConfigTransaction transaction(*config);
  const OWzx::Doctor::DoctorBatchPlan plan = transaction.plan(batch);
  QVector<OWzx::Doctor::DoctorRowResult> results;
  bool allApplied = false;
  if (!plan.ok) {
    // 重验上下文拒绝：整批未写。Even context-clean rows are NOT applied
    // when the batch carries an invalid/expired row — they get the batch
    // refusal instead of a success mark.
    results = plan.rows;
    for (OWzx::Doctor::DoctorRowResult &r : results) {
      if (r.ok) {
        r.ok = false;
        r.stage = QStringLiteral("context");
        r.errorKind = QStringLiteral("batch_refused");
      }
    }
  } else {
    results = transaction.commit(plan);
    allApplied = std::all_of(results.cbegin(), results.cend(),
                             [](const OWzx::Doctor::DoctorRowResult &r) {
                               return r.ok;
                             });
  }

  for (const OWzx::Doctor::DoctorRowResult &result : results) {
    if (result.index < 0 || result.index >= changes.size())
      continue;
    QVariantMap change = changes.at(result.index).toMap();
    change.insert(QStringLiteral("applied"), result.ok);
    // Structured, locale-free outcome for callers that must assert/route on
    // the kind (QML localizes the human text from it).
    change.insert(QStringLiteral("errorKind"),
                  result.ok ? QStringLiteral("applied") : result.errorKind);
    change.insert(QStringLiteral("resultText"), doctorRowResultText(result));
    changes.replace(result.index, change);
  }
  entry.insert(QStringLiteral("changes"), changes);
  if (allApplied) {
    entry.insert(QStringLiteral("state"), QStringLiteral("applied"));
    // Single-step undo payload: the pre-batch effective values (typed) and
    // the read-back applied values (undo baselines).
    QVariantList appliedRows;
    appliedRows.reserve(results.size());
    for (const OWzx::Doctor::DoctorRowResult &r : results) {
      appliedRows.append(QVariantMap{
          {QStringLiteral("key"), r.key},
          {QStringLiteral("tier"), r.tier},
          {QStringLiteral("value"), r.appliedValue}});
    }
    entry.insert(QStringLiteral("undo"),
                 QVariantMap{{QStringLiteral("before"), plan.beforeValues},
                             {QStringLiteral("applied"), appliedRows}});
  } else if (plan.ok) {
    // Planned but the commit refused (and rolled back): nothing changed.
    entry.insert(QStringLiteral("state"), QStringLiteral("failed"));
  } else {
    entry.insert(QStringLiteral("state"), QStringLiteral("pending"));
  }
  patchEntry(row, entry, {AiMessageListModel::EntryRole});
  emit messagesChanged();
  return allApplied;
}

bool AiViewModel::undoDoctorChanges(const QString &doctorId) {
  const int row = rowOfCard(QStringLiteral("slice_doctor"),
                            QStringLiteral("doctorId"), doctorId);
  if (row < 0)
    return false;
  QVariantMap entry = messageModel_.entryAt(row);
  if (entry.value(QStringLiteral("state")).toString() != QLatin1String("applied"))
    return false;
  const QVariantMap undo = entry.value(QStringLiteral("undo")).toMap();
  ConfigViewModel *config = doctorConfigViewModel();
  if (undo.isEmpty() || !config)
    return false;

  const QVariantList beforeRows = undo.value(QStringLiteral("before")).toList();
  QHash<QString, QVariant> beforeByKey;
  for (const QVariant &beforeVariant : beforeRows) {
    const QVariantMap before = beforeVariant.toMap();
    beforeByKey.insert(before.value(QStringLiteral("key")).toString(),
                       before.value(QStringLiteral("value")));
  }
  // Undo = the same transaction with targets/values swapped: the applied
  // values are the baselines (they must STILL be live), the pre-batch
  // values are the writes.
  QVector<OWzx::Doctor::DoctorChange> batch;
  for (const QVariant &appliedVariant :
       undo.value(QStringLiteral("applied")).toList()) {
    const QVariantMap appliedRow = appliedVariant.toMap();
    OWzx::Doctor::DoctorChange item;
    item.index = batch.size();
    item.key = appliedRow.value(QStringLiteral("key")).toString();
    item.suggested = OWzx::Doctor::DoctorConfigTransaction::canonicalValue(
        beforeByKey.value(item.key));
    item.baseline = appliedRow.value(QStringLiteral("value")).toString();
    if (item.key.isEmpty() || item.baseline.isEmpty())
      return false; // malformed payload: refuse rather than write partially
    batch.append(item);
  }

  const OWzx::Doctor::DoctorConfigTransaction transaction(*config);
  const OWzx::Doctor::DoctorBatchPlan plan = transaction.plan(batch);
  QVariantList changes = entry.value(QStringLiteral("changes")).toList();
  bool allReverted = false;
  QVector<OWzx::Doctor::DoctorRowResult> results;
  if (!plan.ok) {
    // 应用后参数又被修改：拒绝整批撤销，保持已应用值不动。
    results = plan.rows;
    for (const OWzx::Doctor::DoctorRowResult &r : results) {
      for (int i = 0; i < changes.size(); ++i) {
        QVariantMap change = changes.at(i).toMap();
        if (change.value(QStringLiteral("key")).toString() != r.key
            || !change.value(QStringLiteral("applied")).toBool())
          continue;
        change.insert(QStringLiteral("errorKind"),
                      QStringLiteral("undo_refused"));
        change.insert(QStringLiteral("resultText"),
                      doctorRowResultText(r) + QStringLiteral("；")
                          + tr("撤销已拒绝，参数保持不变"));
        changes.replace(i, change);
        break;
      }
    }
  } else {
    results = transaction.commit(plan);
    allReverted = std::all_of(results.cbegin(), results.cend(),
                              [](const OWzx::Doctor::DoctorRowResult &r) {
                                return r.ok;
                              });
    for (const OWzx::Doctor::DoctorRowResult &r : results) {
      for (int i = 0; i < changes.size(); ++i) {
        QVariantMap change = changes.at(i).toMap();
        if (change.value(QStringLiteral("key")).toString() != r.key)
          continue;
        if (r.ok) {
          change.insert(QStringLiteral("applied"), false);
          change.insert(QStringLiteral("errorKind"),
                        QStringLiteral("reverted"));
          // Fresh baseline = the restored value (read back), so the card
          // can be re-applied later without a stale-baseline refusal.
          change.insert(QStringLiteral("baseline"), r.appliedValue);
          change.insert(QStringLiteral("resultText"),
                        tr("已撤销，恢复为 %1").arg(r.appliedValue));
        } else {
          change.insert(QStringLiteral("errorKind"),
                        QStringLiteral("undo_refused"));
          change.insert(QStringLiteral("resultText"),
                        tr("撤销失败：%1").arg(doctorRowResultText(r)));
        }
        changes.replace(i, change);
        break;
      }
    }
  }
  entry.insert(QStringLiteral("changes"), changes);
  if (allReverted) {
    entry.insert(QStringLiteral("state"), QStringLiteral("pending"));
    entry.insert(QStringLiteral("undo"), QVariantMap());
  }
  patchEntry(row, entry, {AiMessageListModel::EntryRole});
  emit messagesChanged();
  return allReverted;
}

void AiViewModel::dismissDoctorChanges(const QString &doctorId) {
  const int row = rowOfCard(QStringLiteral("slice_doctor"),
                            QStringLiteral("doctorId"), doctorId);
  if (row < 0)
    return;
  QVariantMap entry = messageModel_.entryAt(row);
  if (entry.value(QStringLiteral("state")).toString() != QLatin1String("pending"))
    return;
  entry.insert(QStringLiteral("state"), QStringLiteral("dismissed"));
  patchEntry(row, entry, {AiMessageListModel::EntryRole});
  emit messagesChanged();
}



void AiViewModel::onPhotoDiagnosisFinished(const QVariantMap &result) {
  // Settle the newest analyzing card; a result without its row (transcript
  // cleared mid-flight) is stale and dropped, never appended.
  int row = -1;
  QVariantMap entry;
  for (int i = messageModel_.count() - 1; i >= 0; --i) {
    QVariantMap candidate = messageModel_.entryAt(i);
    if (candidate.value(QStringLiteral("kind")).toString() == QLatin1String("photo_diagnosis")
        && candidate.value(QStringLiteral("state")).toString() == QLatin1String("analyzing")) {
      row = i;
      entry = candidate;
      break;
    }
  }
  if (row < 0)
    return;
  entry.insert(QStringLiteral("result"), result);
  entry.insert(QStringLiteral("state"), QStringLiteral("done"));
  patchEntry(row, entry, {AiMessageListModel::EntryRole});

  // Proposed parameter changes NEVER apply themselves: they open the
  // 切片医生 confirmation card, which the user resolves explicitly. Each
  // row is grounded NOW in the live config (tier + canonical effective
  // value): the card shows the authoritative current value, and the apply
  // transaction re-validates against this baseline (卡片过期检测).
  const QVariantList proposed =
      result.value(QStringLiteral("parameterChanges")).toList();
  if (proposed.isEmpty())
    return;
  ConfigViewModel *config = doctorConfigViewModel();
  QVariantList changes;
  QSet<QString> seenKeys;
  for (const QVariant &item : proposed) {
    QVariantMap change = item.toMap();
    const QString key = change.value(QStringLiteral("key")).toString().trimmed();
    // Key-less rows were already dropped by the service; duplicate keys
    // would double-write one option, so only the first proposal survives.
    if (key.isEmpty() || seenKeys.contains(key))
      continue;
    seenKeys.insert(key);
    change.insert(QStringLiteral("key"), key);
    QString tier;
    QString live;
    if (config) {
      tier = OWzx::Doctor::DoctorConfigTransaction::tierForKey(*config, key);
      if (!tier.isEmpty()) {
        live = OWzx::Doctor::DoctorConfigTransaction::canonicalValue(
            config->effectiveTierValue(tier, key));
      }
    }
    change.insert(QStringLiteral("tier"), tier);
    change.insert(QStringLiteral("baseline"), live);
    if (!live.isEmpty())
      change.insert(QStringLiteral("current"), live);
    change.insert(QStringLiteral("checked"), true);
    change.insert(QStringLiteral("applied"), false);
    change.insert(QStringLiteral("resultText"), QString());
    changes.append(change);
  }
  if (changes.isEmpty())
    return;
  QVariantMap doctor;
  doctor.insert(QStringLiteral("kind"), QStringLiteral("slice_doctor"));
  doctor.insert(QStringLiteral("doctorId"),
                QStringLiteral("slice-doctor-%1").arg(++m_nextDoctorCardId));
  doctor.insert(QStringLiteral("state"), QStringLiteral("pending"));
  doctor.insert(QStringLiteral("summary"),
                result.value(QStringLiteral("summary")).toString());
  doctor.insert(QStringLiteral("changes"), changes);
  appendEntry(doctor);
}

void AiViewModel::onPhotoDiagnosisFailed(const QVariantMap &failure) {
  int row = -1;
  QVariantMap entry;
  for (int i = messageModel_.count() - 1; i >= 0; --i) {
    QVariantMap candidate = messageModel_.entryAt(i);
    if (candidate.value(QStringLiteral("kind")).toString() == QLatin1String("photo_diagnosis")
        && candidate.value(QStringLiteral("state")).toString() == QLatin1String("analyzing")) {
      row = i;
      entry = candidate;
      break;
    }
  }
  if (row < 0)
    return;
  const QString kind = failure.value(QStringLiteral("kind")).toString();
  entry.insert(QStringLiteral("state"),
               kind == QLatin1String("cancelled") ? QStringLiteral("cancelled")
                                                  : QStringLiteral("failed"));
  entry.insert(QStringLiteral("errorKind"), kind);
  entry.insert(QStringLiteral("errorMessage"),
               failure.value(QStringLiteral("message")).toString());
  entry.insert(QStringLiteral("retryable"),
               failure.value(QStringLiteral("retryable")).toBool());
  patchEntry(row, entry, {AiMessageListModel::EntryRole});
  if (kind == QLatin1String("vision_rejected"))
    // Capability dropped mid-session: refresh the entry-gate binding.
    emit statusChanged();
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
