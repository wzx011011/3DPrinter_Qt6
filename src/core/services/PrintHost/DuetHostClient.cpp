// 5.2 Print Host batch C: Duet client implementation.
// Every branch cites the upstream Duet.cpp line it mirrors.
#include "core/services/PrintHost/DuetHostClient.h"

#include <QDateTime>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSslConfiguration>
#include <QUrl>

namespace OWzx
{
namespace
{

// get_test_ok_msg (:42-45) / get_test_failed_msg (:47-52, "%s: %s" without
// a Note suffix).
QString duetTestOkMessage()
{
  return QObject::tr("Connection to Duet is working correctly.");
}

QString duetTestFailedMessage(const QString &msg)
{
  return QObject::tr("Could not connect to Duet: %1").arg(msg);
}

// The dedicated connect-failure texts (Duet.cpp:148-155, wrapped through
// format_error with status 0 -> the bare text).
QString duetWrongPasswordMessage()
{
  return QObject::tr("Wrong password");
}
QString duetNoResourcesMessage()
{
  return QObject::tr("Could not get resources to create a new connection");
}
// (:85 / MKS.cpp:84 / FlashAir.cpp:120-157) the shared on_complete failure
// text for an err-carrying or SUCCESS-less body.
QString duetUnknownErrorMessage()
{
  return QObject::tr("Unknown error occurred");
}

// timestamp_str (:223-234): local time "time=%Y-%m-%dT%H:%M:%S".
QString duetTimestamp()
{
  return QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss"));
}

// Http::url_encode (curl_easy_escape).
QString duetUrlEncode(const QString &value)
{
  return QString::fromLatin1(QUrl::toPercentEncoding(value.toUtf8()));
}

} // namespace

void DuetHostClient::applyAuth(QNetworkRequest *,
                               QSslConfiguration *) const
{
  // Duet sends no auth headers; the password is the rr_connect query value
  // (Duet.cpp:27-29, get_connect_url :197-208).
}

void DuetHostClient::connectToDuet(
    QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
    const std::function<void(ConnectionType, const QString &)> &onDone) const
{
  // connect (:121-162): GET rr_connect?password=<pw|reprap>&time=...; the
  // body err code decides (0 -> rrf, 1 -> wrong password, 2 -> no
  // resources, other -> unknown). A transport or HTTP failure falls back to
  // the DSF probe GET machine/status; its failure is the final error.
  // get_connect_url (:203-206): the password is url-encoded because it can
  // contain '&' or '#'; the empty password sends "reprap". The query rides
  // the URL string (QUrl keeps the existing percent-encoding), mirroring
  // the raw upstream format string.
  const QString rrfPath = QStringLiteral("rr_connect?password=")
      + duetUrlEncode(m_config.password.isEmpty() ? QStringLiteral("reprap")
                                                  : m_config.password)
      + QLatin1Char('&') + duetTimestamp();
  const QUrl rrfUrl(makeHostUrl(m_config.url, rrfPath));
  requestGet(nam, rrfUrl,
             [this, nam, handle, onDone](bool ok, unsigned /*status*/,
                                         const QByteArray &body,
                                         const QString & /*error*/) {
               if (ok) {
                 const int errCode = printHostErrCodeFromBody(body);
                 switch (errCode) {
                 case 0:
                   onDone(ConnectionType::Rrf, QString());
                   return;
                 case 1:
                   onDone(ConnectionType::Error, duetWrongPasswordMessage());
                   return;
                 case 2:
                   onDone(ConnectionType::Error, duetNoResourcesMessage());
                   return;
                 default:
                   onDone(ConnectionType::Error, duetUnknownErrorMessage());
                   return;
                 }
               }
               // (:127-138) the rrf probe failed -> try the DSF status.
               if (handle && handle->isCancelled()) {
                 onDone(ConnectionType::Error, QString());
                 return;
               }
               const QUrl dsfUrl(
                   QUrl(makeHostUrl(m_config.url, QStringLiteral("machine/status"))));
               requestGet(nam, dsfUrl,
                          [onDone](bool dsfOk, unsigned /*dsfStatus*/,
                                   const QByteArray & /*dsfBody*/,
                                   const QString &dsfError) {
                            if (dsfOk) {
                              onDone(ConnectionType::Dsf, QString());
                              return;
                            }
                            // (:130-133) the DSF failure is the error; the
                            // shared GET plumbing already applied
                            // format_error to it.
                            onDone(ConnectionType::Error, dsfError);
                          },
                          handle);
             },
             handle);
}

void DuetHostClient::disconnectFromDuet(QNetworkAccessManager *nam,
                                        ConnectionType type) const
{
  // disconnect (:164-179): rr_disconnect, rrf only; errors are logged and
  // ignored upstream ("if disconnect is not working Duet will disconnect
  // automatically after some time").
  if (type != ConnectionType::Rrf)
    return;
  const QUrl url(QUrl(makeHostUrl(m_config.url, QStringLiteral("rr_disconnect"))));
  requestGet(nam, url,
             [](bool, unsigned, const QByteArray &, const QString &) {},
             /*handle=*/nullptr);
}

void DuetHostClient::startPrint(
    QNetworkAccessManager *nam, const QString &fullPath, ConnectionType type,
    bool simulationMode,
    const std::function<void(bool, const QString &)> &onDone) const
{
  // start_print (:236-272): rrf -> GET rr_gcode?gcode=M32%20"0:/gcodes/<path>"
  // (M37 P"..." in simulation); dsf -> POST machine/code with the same
  // command as the body. A completed request is a success (:265-268).
  const QString command =
      simulationMode ? QStringLiteral("M37 P\"0:/gcodes/%1\"").arg(fullPath)
                     : QStringLiteral("M32 \"0:/gcodes/%1\"").arg(fullPath);
  if (type == ConnectionType::Dsf) {
    QNetworkRequest request(
        QUrl(makeHostUrl(m_config.url, QStringLiteral("machine/code"))));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(30000);
    applyAuth(&request, nullptr);
    QString caError;
    if (!applyPrintHostCaFile(&request, m_config.caFile, &caError)) {
      if (onDone)
        onDone(false, caError);
      return;
    }
    request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/x-www-form-urlencoded"));
    QNetworkReply *reply = nam->post(request, command.toUtf8());
    QObject::connect(reply, &QNetworkReply::finished, reply, [reply, onDone] {
      reply->deleteLater();
      const QVariant statusAttr =
          reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
      const unsigned status = statusAttr.isValid() ? unsigned(statusAttr.toUInt()) : 0u;
      const QByteArray body = reply->readAll();
      if (status >= 400) {
        if (onDone)
          onDone(false, formatPrintHostError(status, QString::fromUtf8(body),
                                             reply->error(), reply->errorString()));
      } else if (status == 0 && reply->error() != QNetworkReply::NoError) {
        if (onDone)
          onDone(false, formatPrintHostError(0, QString(), reply->error(),
                                             reply->errorString()));
      } else if (onDone) {
        onDone(true, QString());
      }
    });
    return;
  }
  // rrf: the gcode query value carries the command; the filename inside the
  // quotes is url-encoded upstream (:246-250). Upstream curl sent the space
  // as %20 and the quotes raw; QUrl additionally emits %22 for the quotes
  // -- identical after the server-side query decode.
  const QString gcodePath = QStringLiteral("rr_gcode?gcode=")
      + (simulationMode ? QStringLiteral("M37 P%220%3A%2Fgcodes%2F")
                        : QStringLiteral("M32 %220%3A%2Fgcodes%2F"))
      + duetUrlEncode(fullPath) + QStringLiteral("%22");
  const QUrl url(makeHostUrl(m_config.url, gcodePath));
  requestGet(nam, url,
             [onDone](bool ok, unsigned /*status*/, const QByteArray & /*body*/,
                      const QString &error) {
               // on_error (:261-264) -> format_error; on_complete (:265-268)
               // is a success. The shared GET plumbing already applied
               // format_error to the failure text.
               if (onDone)
                 onDone(ok, ok ? QString() : error);
             },
             /*handle=*/nullptr);
}

void DuetHostClient::runTest(QNetworkAccessManager *nam,
                             PrintHostUploadHandle *handle,
                             std::function<void(const PrintHostTestOutcome &)> onDone) const
{
  // test (:34-40): connect then disconnect; the connection type decides.
  connectToDuet(nam, handle,
                [this, nam, onDone](ConnectionType type, const QString &error) {
                  disconnectFromDuet(nam, type);
                  if (onDone)
                    onDone({type != ConnectionType::Error,
                            type != ConnectionType::Error ? duetTestOkMessage()
                                                          : duetTestFailedMessage(error)});
                });
}

PrintHostUploadHandle *DuetHostClient::upload(QNetworkAccessManager *nam,
                                              const PrintHostUploadRequest &req,
                                              const PrintHostUploadCallbacks &callbacks) const
{
  auto *handle = new PrintHostUploadHandle();
  const auto session = std::make_shared<PrintHostUploadSession>(handle, callbacks);
  const QString targetPath =
      req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath;

  connectToDuet(nam, handle,
                [this, nam, req, handle, callbacks, session,
                 targetPath](ConnectionType type, const QString &error) {
                  if (session->isSettled())
                    return;
                  if (handle->isCancelled()) {
                    session->fireCancelled();
                    return;
                  }
                  if (type == ConnectionType::Error) {
                    session->fireError(duetTestFailedMessage(error));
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

                  const bool dsf = type == ConnectionType::Dsf;
                  // get_upload_url (:181-195): dsf PUTs
                  // machine/file/gcodes/<url-encoded full path>, rrf POSTs
                  // rr_upload?name=0:/gcodes/<...>&time=...; both carry the
                  // file content as the raw request body (:73-78).
                  QUrl uploadUrl;
                  if (dsf) {
                    uploadUrl = QUrl(makeHostUrl(
                        m_config.url,
                        QStringLiteral("machine/file/gcodes/") + duetUrlEncode(targetPath)));
                  } else {
                    uploadUrl = QUrl(makeHostUrl(
                        m_config.url,
                        QStringLiteral("rr_upload?name=")
                            + duetUrlEncode(QStringLiteral("0:/gcodes/") + targetPath)
                            + QLatin1Char('&') + duetTimestamp()));
                  }

                  // on_complete (:79-99): rrf reads the body err code, dsf
                  // gates on HTTP 201; a failure formats as the bare
                  // "Unknown error occurred" text (status 0). A settled
                  // upload then drives the post action (:87-99) and the
                  // final disconnect (:116).
                  requestSendBody(
                      nam, uploadUrl, dsf ? PrintHostBodyVerb::Put : PrintHostBodyVerb::Post,
                      sourceFile, {}, handle, callbacks,
                      [dsf](unsigned status, const QByteArray &body) {
                        const int errCode = dsf ? (status == 201 ? 0 : 1)
                                                : printHostErrCodeFromBody(body);
                        return errCode != 0 ? duetUnknownErrorMessage() : QString();
                      },
                      [this, nam, req, handle, session, targetPath,
                       type](unsigned /*status*/, const QByteArray & /*body*/) {
                        if (session->isSettled())
                          return;
                        if (handle->isCancelled()) {
                          session->fireCancelled();
                          return;
                        }
                        // post_action (:87-99): the two Duet actions are
                        // mutually exclusive upstream (== checks).
                        const bool wantStart =
                            (req.postAction & PostActionStartPrint) != 0;
                        const bool wantSimulation =
                            !wantStart
                            && (req.postAction & PostActionStartSimulation) != 0;
                        if (!wantStart && !wantSimulation) {
                          disconnectFromDuet(nam, type);
                          session->fireFinished();
                          return;
                        }
                        startPrint(nam, targetPath, type, wantSimulation,
                                   [this, nam, session, type](bool ok,
                                                              const QString &error) {
                                     if (session->isSettled())
                                       return;
                                     disconnectFromDuet(nam, type);
                                     if (ok)
                                       session->fireFinished();
                                     else
                                       session->fireError(error);
                                   });
                      });
                });
  return handle;
}

} // namespace OWzx
