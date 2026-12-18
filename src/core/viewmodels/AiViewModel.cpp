// AiViewModel implementation -- see AiViewModel.h for the contract.

#include "AiViewModel.h"

#include "AiMessageDecorate.h"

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
                // Per-token update: dataChanged on the existing row ONLY. A
                // reset/insert here would rebuild every ListView delegate
                // and fling the chat view back to the top on each token.
                entry.insert(QStringLiteral("text"),
                             entry.value(QStringLiteral("text")).toString() + delta);
                patchEntry(last, entry,
                           {AiMessageListModel::EntryRole, AiMessageListModel::TextRole});
                return;
              }
            }
            QVariantMap entry;
            entry.insert(QStringLiteral("kind"), QStringLiteral("assistant"));
            entry.insert(QStringLiteral("streaming"), true);
            entry.insert(QStringLiteral("text"), delta);
            appendEntry(entry);
          });

  connect(service_, &OWzx::NativeAiAgentRuntime::assistantTextChanged, this,
          [this](const QString &text) {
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

  connect(service_, &OWzx::NativeAiAgentRuntime::toolUseStarted, this,
          [this](const QString &id, const QString &name, const QJsonObject &input) {
            finalizeStreamingBubble();
            QVariantMap entry;
            entry.insert(QStringLiteral("kind"), QStringLiteral("tool"));
            entry.insert(QStringLiteral("id"), id);
            entry = OWzx::AiMessageDecorate::decorateToolEntry(std::move(entry), name, input);
            appendEntry(entry);
          });

  connect(service_, &OWzx::NativeAiAgentRuntime::toolUseFinished, this,
          [this](const QString &id, bool ok, const QString &summary) {
            for (int i = messageModel_.count() - 1; i >= 0; --i) {
              QVariantMap entry = messageModel_.entryAt(i);
              if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("tool")
                  && entry.value(QStringLiteral("id")).toString() == id) {
                entry.insert(QStringLiteral("toolOk"), ok);
                entry.insert(QStringLiteral("toolSummary"), summary.left(200));
                entry.insert(QStringLiteral("toolResult"),
                             OWzx::AiMessageDecorate::friendlyResult(ok, summary));
                patchEntry(i, entry,
                           {AiMessageListModel::EntryRole, AiMessageListModel::ToolOkRole,
                            AiMessageListModel::ToolResultRole});
                break;
              }
            }
            emit messagesChanged();
          });

  connect(service_, &OWzx::NativeAiAgentRuntime::permissionRequested, this,
          [this](int callId, const QString &tool, const QJsonObject &input) {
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
            finalizeStreamingBubble();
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
            finalizeStreamingBubble();
            QVariantMap entry;
            entry.insert(QStringLiteral("kind"), QStringLiteral("error"));
            entry.insert(QStringLiteral("text"), message);
            appendEntry(entry);
          });

  connect(service_, &OWzx::NativeAiAgentRuntime::conversationReset, this, [this] {
    messageModel_.resetEntries({});
    emit messagesChanged();
  });
  connect(service_, &OWzx::NativeAiAgentRuntime::stateChanged,
          this, &AiViewModel::statusChanged);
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
  if (service_)
    service_->cancelTurn();
}

void AiViewModel::clearHistory() {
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

void AiViewModel::appendEntry(const QVariantMap &entry) {
  messageModel_.appendEntry(entry);
  emit messagesChanged();
}

void AiViewModel::finalizeStreamingBubble() {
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

bool AiViewModel::patchEntry(int row, const QVariantMap &entry, const QList<int> &roles) {
  QList<int> changedRoles = roles;
  if (!changedRoles.contains(AiMessageListModel::EntryRole))
    changedRoles.append(AiMessageListModel::EntryRole);
  return messageModel_.updateEntry(row, entry, changedRoles);
}
