#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>

class BackendContext;

namespace OWzx
{

// Dedicated ViewModel for the notification stack, notification history,
// slicing/import/export progress toasts, and daily tips/hints.
class NotificationViewModel : public QObject
{
  Q_OBJECT
  Q_PROPERTY(QVariantList notificationStack READ notificationStack NOTIFY errorChanged)
  Q_PROPERTY(int pendingNotificationCount READ pendingNotificationCount NOTIFY errorChanged)
  Q_PROPERTY(QString lastErrorMessage READ lastErrorMessage NOTIFY errorChanged)
  Q_PROPERTY(int lastErrorSeverity READ lastErrorSeverity NOTIFY errorChanged)
  Q_PROPERTY(QString lastErrorTitle READ lastErrorTitle NOTIFY errorChanged)
  Q_PROPERTY(int historyCount READ historyCount NOTIFY historyChanged)
  Q_PROPERTY(int unreadHistoryCount READ unreadHistoryCount NOTIFY historyChanged)
  Q_PROPERTY(QVariantList notificationHistory READ notificationHistory NOTIFY historyChanged)
  Q_PROPERTY(int hintCount READ hintCount CONSTANT)
  Q_PROPERTY(int currentHintIndex READ currentHintIndex NOTIFY dailyTipChanged)
  Q_PROPERTY(QString currentHintText READ currentHintText NOTIFY dailyTipChanged)
  Q_PROPERTY(QString currentHintHypertext READ currentHintHypertext NOTIFY dailyTipChanged)
  Q_PROPERTY(QString currentHintFollowText READ currentHintFollowText NOTIFY dailyTipChanged)
  Q_PROPERTY(bool currentHintHasDocumentationLink READ currentHintHasDocumentationLink NOTIFY dailyTipChanged)

public:
  explicit NotificationViewModel(BackendContext *backend, QObject *parent = nullptr);

  QVariantList notificationStack() const;
  int pendingNotificationCount() const;
  QString lastErrorMessage() const;
  int lastErrorSeverity() const;
  QString lastErrorTitle() const;
  int historyCount() const;
  int unreadHistoryCount() const;
  QVariantList notificationHistory() const;
  int hintCount() const;
  int currentHintIndex() const;
  QString currentHintText() const;
  QString currentHintHypertext() const;
  QString currentHintFollowText() const;
  bool currentHintHasDocumentationLink() const;

  Q_INVOKABLE void postError(const QString &message, int severity = 3);
  Q_INVOKABLE void postNotification(const QString &message, const QString &title = {}, int severity = 0);
  Q_INVOKABLE void dismissNotification();
  Q_INVOKABLE void dismissNotificationById(int id);
  Q_INVOKABLE void clearHistory();
  Q_INVOKABLE void markHistoryRead();
  Q_INVOKABLE void nextHint();
  Q_INVOKABLE void prevHint();
  Q_INVOKABLE bool openHintDocumentation() const;

signals:
  void errorChanged();
  void historyChanged();
  void dailyTipChanged();

private:
  BackendContext *m_backend = nullptr;
};

} // namespace OWzx
