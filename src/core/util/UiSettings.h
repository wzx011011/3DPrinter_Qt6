#pragma once

#include <QSettings>

namespace OWzx
{
// Keep pre-application scale, QML and editor preferences in the same store.
// The two-argument constructor would force native settings even in isolated runs.
inline QSettings uiSettings()
{
  return QSettings(QSettings::defaultFormat(), QSettings::UserScope,
                   QStringLiteral("OWzx"), QStringLiteral("UI"));
}
} // namespace OWzx
