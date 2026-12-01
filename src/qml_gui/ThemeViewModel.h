#pragma once

#include <QObject>
#include <QString>
#include <QVariantMap>

class BackendContext;

namespace OWzx
{

// Dedicated ViewModel for application theme tokens, theme switching,
// language, font sizing, and UI scale settings.
class ThemeViewModel : public QObject
{
  Q_OBJECT
  Q_PROPERTY(QString qmlTheme READ qmlTheme NOTIFY themeChanged)
  Q_PROPERTY(QVariantMap themeTokens READ themeTokens NOTIFY themeChanged)
  Q_PROPERTY(QString displayProjectTitle READ displayProjectTitle NOTIFY displayProjectTitleChanged)

public:
  explicit ThemeViewModel(BackendContext *backend, QObject *parent = nullptr);

  QString qmlTheme() const;
  QVariantMap themeTokens() const;
  QString displayProjectTitle() const;

  Q_INVOKABLE void requestTheme(const QString &name);

signals:
  void themeChanged();
  void languageChanged();
  void displayProjectTitleChanged();

private:
  BackendContext *m_backend = nullptr;
};

} // namespace OWzx
