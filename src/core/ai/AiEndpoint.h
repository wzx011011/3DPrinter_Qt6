#pragma once

#include <QUrl>

namespace OWzx {
inline QUrl aiEndpoint(const QString &address)
{
  const QUrl url(address.trimmed(), QUrl::StrictMode);
  if (!url.isValid() || url.host().isEmpty() || url.authority().contains(QLatin1Char('@'))
      || url.hasFragment() || (url.scheme() != QStringLiteral("http") && url.scheme() != QStringLiteral("https")))
    return {};
  return url;
}

// An API key belongs to one HTTP origin. Normalize default ports, but never
// share it across hosts, protocols or services on different loopback ports.
inline QString aiOrigin(const QString &address)
{
  const QUrl url(aiEndpoint(address));
  if (!url.isValid())
    return {};
  QUrl origin;
  origin.setScheme(url.scheme());
  origin.setHost(url.host());
  origin.setPort(url.port(url.scheme() == "https" ? 443 : 80));
  return origin.toString(QUrl::FullyEncoded);
}

} // namespace OWzx
