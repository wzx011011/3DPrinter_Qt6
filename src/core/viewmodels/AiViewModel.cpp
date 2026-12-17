// AiViewModel implementation -- see AiViewModel.h for the contract.

#include "AiViewModel.h"

#include "AiMessageDecorate.h"

AiViewModel::AiViewModel(OWzx::NativeAiAgentRuntime *service, QObject *parent)
    : QObject(parent), service_(service) {
  if (!service_)
    return;

  connect(service_, &OWzx::NativeAiAgentRuntime::runtimeReady, this,
          [this](const QString &version) {
            // Avoid stacking duplicate ready banners on settings re-apply.
            if (!messages_.isEmpty()) {
              emit messagesChanged();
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
            if (!messages_.isEmpty()) {
              QVariantMap last = messages_.last().toMap();
              if (last.value(QStringLiteral("kind")).toString() == QLatin1String("assistant")
                  && last.value(QStringLiteral("streaming")).toBool()) {
                last.insert(QStringLiteral("text"),
                            last.value(QStringLiteral("text")).toString() + delta);
                messages_[messages_.size() - 1] = last;
                emit messagesChanged();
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
            if (!messages_.isEmpty()) {
              QVariantMap last = messages_.last().toMap();
              if (last.value(QStringLiteral("kind")).toString() == QLatin1String("assistant")
                  && last.value(QStringLiteral("streaming")).toBool()) {
                last.insert(QStringLiteral("text"), text);
                last.insert(QStringLiteral("streaming"), false);
                messages_[messages_.size() - 1] = last;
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
            for (int i = messages_.size() - 1; i >= 0; --i) {
              QVariantMap entry = messages_.at(i).toMap();
              if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("tool")
                  && entry.value(QStringLiteral("id")).toString() == id) {
                entry.insert(QStringLiteral("toolOk"), ok);
                entry.insert(QStringLiteral("toolSummary"), summary.left(200));
                entry.insert(QStringLiteral("toolResult"),
                             OWzx::AiMessageDecorate::friendlyResult(ok, summary));
                messages_[i] = entry;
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
    messages_.clear();
    emit messagesChanged();
  });
  connect(service_, &OWzx::NativeAiAgentRuntime::stateChanged, this,
          &AiViewModel::messagesChanged);
}

QVariantList AiViewModel::messages() const { return messages_; }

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
  emit messagesChanged();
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
  for (int i = messages_.size() - 1; i >= 0; --i) {
    QVariantMap entry = messages_.at(i).toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("permission")
        && entry.value(QStringLiteral("callId")).toInt() == callId
        && entry.value(QStringLiteral("pending")).toBool()) {
      entry.insert(QStringLiteral("pending"), false);
      entry.insert(QStringLiteral("granted"), allow);
      messages_[i] = entry;
      break;
    }
  }
  emit messagesChanged();
  if (service_)
    service_->answerPermission(callId, allow);
}

void AiViewModel::appendEntry(const QVariantMap &entry) {
  messages_.append(entry);
  while (messages_.size() > 200)
    messages_.removeFirst();
  emit messagesChanged();
}

void AiViewModel::finalizeStreamingBubble() {
  if (messages_.isEmpty())
    return;
  QVariantMap last = messages_.last().toMap();
  if (last.value(QStringLiteral("kind")).toString() == QLatin1String("assistant")
      && last.value(QStringLiteral("streaming")).toBool()) {
    last.insert(QStringLiteral("streaming"), false);
    messages_[messages_.size() - 1] = last;
  }
}
