// 5.2 Print Host batch B (D1): Obico client implementation.
// Every branch cites the upstream Obico.cpp line it mirrors.
#include "core/services/PrintHost/ObicoHostClient.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSslConfiguration>
#include <QUrl>

namespace OWzx
{
namespace
{

// get_test_ok_msg (:66) / get_test_failed_msg (:68-71, reason truncated to
// 256 chars).
QString obicoTestOkMessage()
{
  return QObject::tr("Connected to Obico successfully!");
}

QString obicoTestFailedMessage(const QString &msg)
{
  QString reason = msg;
  if (reason.length() > 256)
    reason.truncate(256);
  return QObject::tr("Could not connect to Obico: %1").arg(reason);
}

// The HostNetworkError texts share the Repetier wording (Obico.cpp
// :126/:133-135/:148-150 use the same three formats).
QString rosterHttpStatusError(unsigned status, const QString &body)
{
  return QObject::tr("HTTP status: %1\nMessage body: \"%2\"").arg(status).arg(body);
}
QString rosterParseError(const QString &body)
{
  return QObject::tr("Parsing of host response failed.\nMessage body: \"%1\"").arg(body);
}
QString rosterEnumerationError(const QString &body)
{
  return QObject::tr("Enumeration of host printers failed.\nMessage body: \"%1\"").arg(body);
}

} // namespace

void ObicoHostClient::applyAuth(QNetworkRequest *request,
                                QSslConfiguration * /*ssl*/) const
{
  // set_auth (:52-58): Authorization: Bearer <apikey>.
  if (!m_config.apiKey.isEmpty())
    request->setRawHeader("Authorization", "Bearer " + m_config.apiKey.toUtf8());
}

void ObicoHostClient::runTest(QNetworkAccessManager *nam,
                              PrintHostUploadHandle *handle,
                              std::function<void(const PrintHostTestOutcome &)> onDone) const
{
  // test (:73-107): an EMPTY apikey fails immediately, without any network
  // exchange (:75-77).
  if (m_config.apiKey.trimmed().isEmpty()) {
    if (onDone)
      onDone({false, obicoTestFailedMessage(QString())});
    return;
  }
  const QUrl url = QUrl(makeHostUrl(m_config.url, QStringLiteral("api/v1/version/")));
  requestGet(nam, url,
             [onDone](bool ok, unsigned /*status*/, const QByteArray & /*body*/,
                      const QString &error) {
               // (:93-95) a completed GET is a success; failures carry the
               // format_error text.
               if (onDone)
                 onDone(ok ? PrintHostTestOutcome{true, obicoTestOkMessage()}
                           : PrintHostTestOutcome{false, obicoTestFailedMessage(error)});
             },
             handle);
}

void ObicoHostClient::fetchPrinters(QNetworkAccessManager *nam,
                                    std::function<void(const QStringList &, const QString &)> onDone) const
{
  // get_printers (:109-156): GET api/v1/printers/ -> a root JSON array of
  // {name, id}, formatted "name [id]" (:142-146), with the shared
  // non-200 / parse / error-field / enumeration error semantics.
  const QUrl url = QUrl(makeHostUrl(m_config.url, QStringLiteral("api/v1/printers/")));
  requestGet(nam, url,
             [onDone](bool ok, unsigned status, const QByteArray &body,
                      const QString &error) {
               if (!ok) {
                 if (onDone)
                   onDone({}, status >= 400
                                   ? rosterHttpStatusError(status, QString::fromUtf8(body))
                                   : error);
                 return;
               }
               const QJsonDocument doc = QJsonDocument::fromJson(body);
               if (!doc.isArray()) {
                 // The body may still carry an object with an "error" field
                 // (:137-139).
                 const QJsonObject root = doc.object();
                 const QJsonValue errorValue = root.value(QLatin1String("error"));
                 if (errorValue.isString()) {
                   if (onDone)
                     onDone({}, errorValue.toString());
                   return;
                 }
                 if (onDone)
                   onDone({}, rosterParseError(QString::fromUtf8(body)));
                 return;
               }
               QStringList printers;
               for (const QJsonValue &entry : doc.array()) {
                 const QJsonObject item = entry.toObject();
                 const QString name = item.value(QLatin1String("name")).toString();
                 const QString id = item.value(QLatin1String("id")).toString();
                 printers.push_back(QStringLiteral("%1 [%2]").arg(name, id));
               }
               if (onDone)
                 onDone(printers, QString());
             },
             /*handle=*/nullptr);
}

PrintHostUploadHandle *ObicoHostClient::upload(QNetworkAccessManager *nam,
                                               const PrintHostUploadRequest &req,
                                               const PrintHostUploadCallbacks &callbacks) const
{
  auto *handle = new PrintHostUploadHandle();
  auto sharedCallbacks = std::make_shared<PrintHostUploadCallbacks>(callbacks);
  const QString filename =
      QFileInfo(req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath).fileName();

  // Stage 1: pre-test (:167-171). The empty-apikey short-circuit inside
  // runTest means an unkeyed upload never reaches the network.
  runTest(nam, handle, [this, nam, req, sharedCallbacks, handle, filename](
                           const PrintHostTestOutcome &outcome) {
    if (handle->isCancelled()) {
      sharedCallbacks->onCancelled();
      return;
    }
    if (!outcome.ok) {
      if (sharedCallbacks->onError)
        sharedCallbacks->onError(outcome.message);
      return;
    }
    if (req.sourcePath.isEmpty()) {
      if (sharedCallbacks->onError)
        sharedCallbacks->onError(QObject::tr("Upload source file is missing."));
      return;
    }
    auto *sourceFile = new QFile(req.sourcePath);
    if (!sourceFile->open(QIODevice::ReadOnly)) {
      delete sourceFile;
      if (sharedCallbacks->onError)
        sharedCallbacks->onError(QObject::tr("Cannot open source file: %1")
                                     .arg(req.sourcePath));
      return;
    }

    // Stage 2: POST api/v1/g_code_files/ (:176-182): print, path,
    // printer_id (= printhost_port), filename, then the "file" part.
    auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    const bool startPrint = (req.postAction & PostActionStartPrint) != 0;

    QHttpPart printPart;
    printPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                        QStringLiteral("form-data; name=\"print\""));
    printPart.setBody(startPrint ? "true" : "false");
    multiPart->append(printPart);

    QHttpPart pathPart;
    pathPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QStringLiteral("form-data; name=\"path\""));
    pathPart.setBody(req.uploadPath.isEmpty()
                         ? QByteArray()
                         : QFileInfo(req.uploadPath).dir().path().toUtf8());
    multiPart->append(pathPart);

    QHttpPart printerIdPart;
    printerIdPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                            QStringLiteral("form-data; name=\"printer_id\""));
    printerIdPart.setBody(m_config.port.toUtf8());
    multiPart->append(printerIdPart);

    QHttpPart filenamePart;
    filenamePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                           QStringLiteral("form-data; name=\"filename\""));
    filenamePart.setBody(filename.toUtf8());
    multiPart->append(filenamePart);

    QHttpPart filePart;
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QStringLiteral("form-data; name=\"file\"; filename=\"%1\"")
                           .arg(filename));
    filePart.setBodyDevice(sourceFile);
    sourceFile->setParent(multiPart);
    multiPart->append(filePart);

    requestPostMultiPart(nam, QUrl(makeHostUrl(m_config.url, QStringLiteral("api/v1/g_code_files/"))),
                         multiPart, handle, *sharedCallbacks);
  });
  return handle;
}

} // namespace OWzx
