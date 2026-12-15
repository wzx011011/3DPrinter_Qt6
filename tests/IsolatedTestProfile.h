#pragma once

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>

// Own a fresh application data directory under the test organization.
// Switching the name also isolates QSettings when used inside one suite.
class ScopedTestProfile
{
public:
  ScopedTestProfile()
    : previous_(QCoreApplication::applicationName()),
      profile_(QFileInfo(appData()).absolutePath() + QStringLiteral("/Suite-XXXXXX"))
  {
    if (profile_.isValid())
      QCoreApplication::setApplicationName(QDir(profile_.path()).dirName());
  }
  ~ScopedTestProfile()
  {
    if (QCoreApplication::instance())
      QCoreApplication::setApplicationName(previous_);
  }
  bool isValid() const
  {
    return profile_.isValid() && QDir(appData()) == QDir(profile_.path());
  }

private:
  static QString appData()
  {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
  }
  const QString previous_;
  const QTemporaryDir profile_;
};

// Call once per suite, before constructing the backend. Redirecting the INI
// alone leaves PresetService's JSON files in the real application profile.
inline bool installIsolatedTestProfile(const QTemporaryDir &dir)
{
  if (!dir.isValid())
    return false;
  QSettings::setDefaultFormat(QSettings::IniFormat);
  QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                     dir.filePath(QStringLiteral("settings")));
  QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope,
                     dir.filePath(QStringLiteral("system")));

  QStandardPaths::setTestModeEnabled(true);
  QCoreApplication::setOrganizationName(QStringLiteral("OWzxTests"));
  QCoreApplication::setApplicationName(QStringLiteral("Suite"));
  const QDir probe(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
  if (probe.dirName() != QCoreApplication::applicationName())
    return false;
  const QString parent = QFileInfo(probe.absolutePath()).absolutePath();
  if (!QDir().mkpath(parent))
    return false;
  static const ScopedTestProfile suite;
  return suite.isValid();
}
