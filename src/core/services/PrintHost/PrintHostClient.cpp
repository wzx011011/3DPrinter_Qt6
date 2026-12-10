// 5.2 Print Host batch B: shared client plumbing + the D1 factory.
#include "core/services/PrintHost/PrintHostClient.h"

#include "core/services/PrintHost/OctoPrintHostClient.h"
#include "core/services/PrintHost/RepetierHostClient.h"
#include "core/services/PrintHost/ObicoHostClient.h"

#include <QFile>
#include <QHttpMultiPart>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QUrl>

namespace OWzx
{

// ── PrintHostUploadHandle ──────────────────────────────────────────────────

PrintHostUploadHandle::PrintHostUploadHandle(QObject *parent)
    : QObject(parent)
{}

void PrintHostUploadHandle::cancel()
{
  if (m_cancelled.exchange(true))
    return;
  // Abort the active stage's reply; the client's finished handler sees the
  // cancel flag and routes to onCancelled instead of error/finished.
  if (m_reply)
    m_reply->abort();
}

void PrintHostUploadHandle::attachReply(QNetworkReply *reply)
{
  m_reply = reply;
}

// ── Shared helpers ─────────────────────────────────────────────────────────

QString makeHostUrl(const QString &base, const QString &path)
{
  const QString trimmedBase = base.trimmed();
  if (trimmedBase.startsWith(QLatin1String("http://"))
      || trimmedBase.startsWith(QLatin1String("https://"))) {
    if (trimmedBase.endsWith(QLatin1Char('/')))
      return trimmedBase + path;
    return trimmedBase + QLatin1Char('/') + path;
  }
  return QLatin1String("http://") + trimmedBase + QLatin1Char('/') + path;
}

QString formatPrintHostError(unsigned httpStatus, const QString &body,
                             QNetworkReply::NetworkError netErr,
                             const QString &netErrString)
{
  if (httpStatus != 0)
    return QStringLiteral("HTTP %1: %2").arg(httpStatus).arg(body);
  switch (netErr) {
  case QNetworkReply::TimeoutError:
    // PrintHost::timed_out_message (PrintHost.cpp:219-221).
    return QObject::tr("Connection timed out. Please check if the printer and "
                       "computer network are functioning properly, and confirm "
                       "that they are on the same network.");
  case QNetworkReply::HostNotFoundError:
    // curl "Couldn't resolve host name" branch (PrintHost.cpp:222-224).
    return QObject::tr("The Hostname/IP/URL could not be parsed, please check "
                       "it and try again.");
  case QNetworkReply::NetworkError::RemoteHostClosedError:
    // Qt has no distinct reset code; a remote close covers the interrupted
    // transfer class (curl "Connection was reset", PrintHost.cpp:225-227).
    // "Connection was reset" branch (PrintHost.cpp:225-227).
    return QObject::tr("File/data transfer interrupted. Please check the "
                       "printer and network, then try it again.");
  default:
    return netErrString;
  }
}

int printHostErrCodeFromBody(const QByteArray &body)
{
  // PrintHost::get_err_code_from_body: the integer "err" field, 0 when
  // absent, -1 when the body is not valid JSON.
  const QJsonDocument doc = QJsonDocument::fromJson(body);
  if (!doc.isObject())
    return -1;
  const QJsonValue err = doc.object().value(QLatin1String("err"));
  if (!err.isDouble())
    return 0;
  return int(err.toDouble());
}

bool applyPrintHostCaFile(QNetworkRequest *request, const QString &caFile,
                          QString *caError)
{
  if (request == nullptr)
    return false;
  QSslConfiguration ssl = request->sslConfiguration();
  if (ssl.isNull())
    ssl = QSslConfiguration::defaultConfiguration();
  if (caFile.trimmed().isEmpty()) {
    request->setSslConfiguration(ssl);
    return true;
  }
  const QList<QSslCertificate> certs = QSslCertificate::fromPath(caFile);
  QList<QSslCertificate> readable;
  for (const QSslCertificate &cert : certs)
    if (!cert.isNull())
      readable.append(cert);
  if (readable.isEmpty()) {
    if (caError)
      *caError = QObject::tr("Unable to load CA certificate file: %1").arg(caFile);
    return false;
  }
  ssl.setCaCertificates(readable + ssl.caCertificates());
  request->setSslConfiguration(ssl);
  return true;
}

// ── Client base plumbing ───────────────────────────────────────────────────

bool PrintHostClient::implemented() const
{
  return capabilities(type()).implemented;
}

void PrintHostClient::test(QNetworkAccessManager *nam,
                           std::function<void(const PrintHostTestOutcome &)> onDone) const
{
  runTest(nam, /*handle=*/nullptr, std::move(onDone));
}

void PrintHostClient::fetchPrinters(QNetworkAccessManager * /*nam*/,
                                    std::function<void(const QStringList &, const QString &)> onDone) const
{
  if (onDone)
    onDone({}, QObject::tr("This print host does not provide a printer roster."));
}

void PrintHostClient::fetchGroups(QNetworkAccessManager * /*nam*/,
                                  std::function<void(const QStringList &, const QString &)> onDone) const
{
  if (onDone)
    onDone({}, QString());
}

void PrintHostClient::requestGet(
    QNetworkAccessManager *nam, const QUrl &url,
    const std::function<void(bool, unsigned, const QByteArray &, const QString &)> &onDone,
    PrintHostUploadHandle *handle) const
{
  if (nam == nullptr || !onDone)
    return;
  QNetworkRequest request(url);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::NoLessSafeRedirectPolicy);
  // Bounded wait for the probe-class GETs (uploads carry no transfer
  // timeout: large files legitimately take longer than any fixed limit).
  request.setTransferTimeout(30000);
  applyAuth(&request, nullptr);
  QString caError;
  if (!applyPrintHostCaFile(&request, m_config.caFile, &caError)) {
    onDone(false, 0, QByteArray(), caError);
    return;
  }
  QNetworkReply *reply = nam->get(request);
  if (handle)
    handle->attachReply(reply);
  QObject::connect(reply, &QNetworkReply::finished, reply, [reply, onDone] {
    reply->deleteLater();
    const QVariant statusAttr = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
    const unsigned status = statusAttr.isValid() ? unsigned(statusAttr.toUInt()) : 0u;
    const QByteArray body = reply->readAll();
    if (status >= 400) {
      // Upstream Http.cpp:536-538: an HTTP failure carries the body +
      // status into format_error.
      onDone(false, status, body,
             formatPrintHostError(status, QString::fromUtf8(body),
                                  reply->error(), reply->errorString()));
      return;
    }
    if (status == 0 && reply->error() != QNetworkReply::NoError) {
      onDone(false, 0, body,
             formatPrintHostError(0, QString(), reply->error(), reply->errorString()));
      return;
    }
    onDone(true, status, body, QString());
  });
}

void PrintHostClient::requestPostMultiPart(QNetworkAccessManager *nam,
                                           const QUrl &url,
                                           QHttpMultiPart *multiPart,
                                           PrintHostUploadHandle *handle,
                                           const PrintHostUploadCallbacks &callbacks) const
{
  if (nam == nullptr || multiPart == nullptr || !handle)
    return;
  QNetworkRequest request(url);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::NoLessSafeRedirectPolicy);
  applyAuth(&request, nullptr);
  QString caError;
  if (!applyPrintHostCaFile(&request, m_config.caFile, &caError)) {
    delete multiPart;
    if (callbacks.onError)
      callbacks.onError(caError);
    return;
  }
  // QHttpMultiPart supplies the boundary itself; the header just carries it.
  request.setHeader(QNetworkRequest::ContentTypeHeader,
                    QStringLiteral("multipart/form-data; boundary=%1")
                        .arg(QString::fromLatin1(multiPart->boundary())));

  // The callbacks live past the reply (the session may outlive the lambda
  // capture scope), and the terminal branch fires exactly once.
  auto terminal = std::make_shared<std::atomic_bool>(false);
  auto fireCancelled = [handle, callbacks, terminal]() {
    if (terminal->exchange(true))
      return;
    handle->deleteLater();
    if (callbacks.onCancelled)
      callbacks.onCancelled();
  };
  auto fireError = [callbacks, terminal, handle](const QString &error) {
    if (terminal->exchange(true))
      return;
    handle->deleteLater();
    if (callbacks.onError)
      callbacks.onError(error);
  };
  auto fireFinished = [callbacks, terminal, handle]() {
    if (terminal->exchange(true))
      return;
    handle->deleteLater();
    if (callbacks.onFinished)
      callbacks.onFinished();
  };

  QNetworkReply *reply = nam->post(request, multiPart);
  multiPart->setParent(reply);
  handle->attachReply(reply);

  if (callbacks.onProgress) {
    auto lastPercent = std::make_shared<int>(-1);
    QObject::connect(reply, &QNetworkReply::uploadProgress, reply,
                     [callbacks, lastPercent](qint64 sent, qint64 total) {
                       if (total <= 0)
                         return;
                       const int percent =
                           int(qBound<qint64>(qint64(0), sent * 100 / total, qint64(100)));
                       if (percent != *lastPercent) {
                         *lastPercent = percent;
                         callbacks.onProgress(percent);
                       }
                     });
  }
  QObject::connect(reply, &QNetworkReply::finished, reply,
                   [reply, fireCancelled, fireError, fireFinished, handle] {
                     reply->deleteLater();
                     if (handle->isCancelled()) {
                       fireCancelled();
                       return;
                     }
                     const QVariant statusAttr =
                         reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
                     const unsigned status =
                         statusAttr.isValid() ? unsigned(statusAttr.toUInt()) : 0u;
                     if (status >= 200 && status < 300) {
                       fireFinished();
                       return;
                     }
                     const QString body = QString::fromUtf8(reply->readAll());
                     fireError(formatPrintHostError(status, body, reply->error(),
                                                    reply->errorString()));
                   });
}

// ── Factory (PrintHost::get_print_host shape) ──────────────────────────────

std::shared_ptr<PrintHostClient> createPrintHostClient(PrintHostType type,
                                                       const PrintHostConfig &config)
{
  switch (type) {
  case PrintHostType::OctoPrint:
    return std::make_unique<OctoPrintHostClient>(config);
  case PrintHostType::Repetier:
    return std::make_unique<RepetierHostClient>(config);
  case PrintHostType::Obico:
    return std::make_unique<ObicoHostClient>(config);
  default:
    // D1: every other host stays an honest not-implemented row.
    return nullptr;
  }
}

} // namespace OWzx
