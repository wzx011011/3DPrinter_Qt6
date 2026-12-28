#pragma once
#include <QByteArray>
#include <QJsonObject>
#include <QStringList>
#include <array>

namespace OWzx::MultiView
{
using Views = std::array<QByteArray, 4>;
struct Result {
  QString error;
  QString path;
  QString master;
  QByteArray png;
  QString thumbnail;
};
Result readView(const QString &path);
Result exportTask(const QString &parent, const Views &views);
Result importResult(const QString &folder, const Views &views, const QString &library);
} // namespace OWzx::MultiView
