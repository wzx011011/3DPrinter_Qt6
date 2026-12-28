// 5.2 Print Host batch B: shared client plumbing + the D1 factory.
#include "core/services/PrintHost/PrintHostClient.h"

#include "core/services/PrintHost/OctoPrintHostClient.h"
#include "core/services/PrintHost/RepetierHostClient.h"
#include "core/services/PrintHost/ObicoHostClient.h"
#include "core/services/PrintHost/MoonrakerHostClient.h"
#include "core/services/PrintHost/PrusaLinkHostClient.h"
#include "core/services/PrintHost/DuetHostClient.h"
#include "core/services/PrintHost/LanRestPrintHostClients.h"
#include "core/services/PrintHost/BatchDPrintHostClients.h"

#include <QFile>
#include <QHttpMultiPart>
#include <QIODevice>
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
  emit cancelled();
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

void PrintHostClient::requestPostMultiPart(
    QNetworkAccessManager *nam, const QUrl &url, QHttpMultiPart *multiPart,
    PrintHostUploadHandle *handle, const PrintHostUploadCallbacks &callbacks,
    const QList<std::pair<QByteArray, QByteArray>> &extraRequestHeaders) const
{
  requestPostMultiPartWithReply(nam, url, multiPart, handle, callbacks,
                                /*onCompleted2xx=*/{}, extraRequestHeaders);
}

void PrintHostClient::requestPostMultiPartWithReply(
    QNetworkAccessManager *nam, const QUrl &url, QHttpMultiPart *multiPart,
    PrintHostUploadHandle *handle, const PrintHostUploadCallbacks &callbacks,
    const std::function<void(unsigned, const QByteArray &)> &onCompleted2xx,
    const QList<std::pair<QByteArray, QByteArray>> &extraRequestHeaders) const
{
  if (nam == nullptr || multiPart == nullptr || !handle)
    return;
  QNetworkRequest request(url);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::NoLessSafeRedirectPolicy);
  for (const auto &header : extraRequestHeaders)
    request.setRawHeader(header.first, header.second);
  applyAuth(&request, nullptr);
  QString caError;
  if (!applyPrintHostCaFile(&request, m_config.caFile, &caError)) {
    delete multiPart;
    handle->deleteLater();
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
                   [reply, multiPart, fireCancelled, fireError, fireFinished, handle,
                    onCompleted2xx] {
                     reply->deleteLater();
                     // Deferred reply destruction is too late for removeSource
                     // on Windows. Release the completed upload before settling.
                     for (QFile *source : multiPart->findChildren<QFile *>(Qt::FindDirectChildrenOnly))
                       source->close();
                     if (handle->isCancelled()) {
                       fireCancelled();
                       return;
                     }
                     const QVariant statusAttr =
                         reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
                     const unsigned status =
                         statusAttr.isValid() ? unsigned(statusAttr.toUInt()) : 0u;
                     if (status >= 200 && status < 300) {
                       if (onCompleted2xx) {
                         // The reply-driven continuation owns the session
                         // terminal now (the handle stays alive for the
                         // follow-up stage).
                         const QByteArray body = reply->readAll();
                         onCompleted2xx(status, body);
                         return;
                       }
                       fireFinished();
                       return;
                     }
                     const QString body = QString::fromUtf8(reply->readAll());
                     fireError(formatPrintHostError(status, body, reply->error(),
                                                    reply->errorString()));
                   });
}

// ── Shared raw-body + pretest helpers (batch C clients) ────────────────────

void PrintHostClient::requestSendBody(
    QNetworkAccessManager *nam, const QUrl &url, PrintHostBodyVerb verb,
    QIODevice *body, const QList<std::pair<QByteArray, QByteArray>> &extraHeaders,
    PrintHostUploadHandle *handle, const PrintHostUploadCallbacks &callbacks,
    const std::function<QString(unsigned, const QByteArray &)> &interpret,
    const std::function<void(unsigned, const QByteArray &)> &onCompleted2xx) const
{
  if (nam == nullptr || body == nullptr || !handle || !interpret)
    return;
  QNetworkRequest request(url);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::NoLessSafeRedirectPolicy);
  // Uploads carry no transfer timeout: large files legitimately take
  // longer than any fixed limit (same policy as requestPostMultiPart).
  // Match the existing Qt/libcurl POST default on the wire. A host-specific
  // Content-Type below takes precedence. The device still streams raw bytes.
  if (verb == PrintHostBodyVerb::Post)
    request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/x-www-form-urlencoded"));
  for (const auto &header : extraHeaders)
    request.setRawHeader(header.first, header.second);
  applyAuth(&request, nullptr);
  QString caError;
  if (!applyPrintHostCaFile(&request, m_config.caFile, &caError)) {
    delete body;
    handle->deleteLater();
    if (callbacks.onError)
      callbacks.onError(caError);
    return;
  }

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

  QNetworkReply *reply = verb == PrintHostBodyVerb::Put ? nam->put(request, body)
                                                        : nam->post(request, body);
  body->setParent(reply); // the reply deletes the body device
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
                   [reply, body, fireCancelled, fireError, fireFinished, handle,
                    interpret, onCompleted2xx]() {
                     reply->deleteLater();
                     body->close();
                     if (handle->isCancelled()) {
                       fireCancelled();
                       return;
                     }
                     const QVariant statusAttr =
                         reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
                     const unsigned status =
                         statusAttr.isValid() ? unsigned(statusAttr.toUInt()) : 0u;
                     const QByteArray replyBody = reply->readAll();
                     if (status >= 400) {
                       // The upstream on_error (Http.cpp: transport and
                       // non-2xx answers both land there).
                       fireError(formatPrintHostError(status,
                                                      QString::fromUtf8(replyBody),
                                                      reply->error(),
                                                      reply->errorString()));
                       return;
                     }
                     if (status == 0 && reply->error() != QNetworkReply::NoError) {
                       fireError(formatPrintHostError(0, QString(), reply->error(),
                                                      reply->errorString()));
                       return;
                     }
                     // on_complete: the host-specific err-code interpretation
                     // (empty string = success).
                     const QString interpreted = interpret(status, replyBody);
                     if (!interpreted.isEmpty()) {
                       fireError(interpreted);
                       return;
                     }
                     if (onCompleted2xx) {
                       onCompleted2xx(status, replyBody);
                       return;
                     }
                     fireFinished();
                   });
}

void PrintHostClient::runUploadPretest(
    QNetworkAccessManager *nam, const PrintHostUploadRequest &req,
    PrintHostUploadHandle *handle,
    const std::shared_ptr<PrintHostUploadSession> &session,
    const std::function<void(QFile *sourceFile)> &stageTwo) const
{
  runTest(nam, handle, [this, nam, req, handle, session, stageTwo](
                                       const PrintHostTestOutcome &outcome) {
    if (session->isSettled())
      return;
    if (handle && handle->isCancelled()) {
      // A cancel during the probe: the aborted reply surfaces as a
      // transport failure here; route it to onCancelled, never error.
      session->fireCancelled();
      return;
    }
    if (!outcome.ok) {
      session->fireError(outcome.message);
      return;
    }
    if (req.sourcePath.isEmpty()) {
      session->fireError(QObject::tr("Upload source file is missing."));
      return;
    }
    auto *sourceFile = new QFile(req.sourcePath);
    if (!sourceFile->open(QIODevice::ReadOnly)) {
      const QString path = req.sourcePath;
      delete sourceFile;
      session->fireError(QObject::tr("Cannot open source file: %1").arg(path));
      return;
    }
    stageTwo(sourceFile);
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
  case PrintHostType::Moonraker:
    return std::make_unique<MoonrakerHostClient>(config);
  case PrintHostType::PrusaLink:
    return std::make_unique<PrusaLinkHostClient>(config);
  case PrintHostType::PrusaConnect:
    return std::make_unique<PrusaConnectHostClient>(config);
  case PrintHostType::Duet:
    return std::make_unique<DuetHostClient>(config);
  case PrintHostType::AstroBox:
    return std::make_unique<AstroBoxHostClient>(config);
  case PrintHostType::CrealityPrint:
    return std::make_unique<CrealityPrintHostClient>(config);
  case PrintHostType::MKS:
    return std::make_unique<MksHostClient>(config);
  case PrintHostType::ESP3D:
    return std::make_unique<Esp3dHostClient>(config);
  case PrintHostType::FlashAir:
    return std::make_unique<FlashAirHostClient>(config);
  // 5.2 batch D: the remaining five clients close the 17/17 parity.
  case PrintHostType::UltiMaker:
    return std::make_unique<UltiMakerHostClient>(config);
  case PrintHostType::Flashforge:
    return std::make_unique<FlashforgeHostClient>(config);
  case PrintHostType::SimplyPrint:
    return std::make_unique<SimplyPrintHostClient>(config);
  case PrintHostType::ElegooLink:
    return std::make_unique<ElegooLinkHostClient>(config);
  case PrintHostType::ThreeDPrinterOS:
    return std::make_unique<ThreeDPrinterOSHostClient>(config);
  default:
    // All 17 upstream hosts carry real clients now; the fallback stays for
    // a stray cast (same contract as capabilities()).
    return nullptr;
  }
}

} // namespace OWzx
