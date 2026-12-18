// 5.2 Print Host batch C: Moonraker client implementation.
// Every branch cites the upstream Moonraker.cpp line it mirrors.
#include "core/services/PrintHost/MoonrakerHostClient.h"

#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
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

// get_test_ok_msg (:33-36) / get_test_failed_msg (:38-41, the "%s: %s"
// shape without a Note suffix).
// NOTE: the Moonraker-specific texts are not yet in the i18n catalogs and
// the catalogs are off-limits for this batch, so they stay plain literals
// instead of untranslated QObject::tr() strings (i18n_audit --strict); the
// catalog resync flips them to tr().
QString moonrakerTestOkMessage()
{
  return QStringLiteral("Connection to Moonraker is working correctly.");
}

QString moonrakerTestFailedMessage(const QString &msg)
{
  return QStringLiteral("Could not connect to Moonraker: %1").arg(msg);
}

// (:97) the mis-selected-host hint when result.klippy_state is missing.
QString moonrakerNotMoonrakerMessage()
{
  return QStringLiteral("The host responded but it doesn't look like Moonraker "
                        "(missing result.klippy_state).");
}

// (:103) the parse failure text (upstream carries the exception what()).
QString moonrakerParseFailedMessage()
{
  return QStringLiteral("Could not parse Moonraker server response: parse error");
}

} // namespace

void MoonrakerHostClient::applyAuth(QNetworkRequest *request,
                                    QSslConfiguration * /*ssl*/) const
{
  // set_auth (:53-59): X-Api-Key only when non-empty; keyless hosts rely on
  // Moonraker's trusted_clients. The CA file rides the shared helpers.
  if (!m_config.apiKey.isEmpty())
    request->setRawHeader("X-Api-Key", m_config.apiKey.toUtf8());
}

void MoonrakerHostClient::runTest(QNetworkAccessManager *nam,
                                  PrintHostUploadHandle *handle,
                                  std::function<void(const PrintHostTestOutcome &)> onDone) const
{
  // test (:61-112): GET server/info; the {"result": ...} envelope is healthy
  // as long as result.klippy_state is PRESENT -- the Klippy state itself is
  // only logged upstream (:100) and never gates the test (buddy-fork
  // firmwares legitimately report non-ready states at idle).
  const QUrl url = QUrl(makeHostUrl(m_config.url, QStringLiteral("server/info")));
  requestGet(nam, url,
             [onDone](bool ok, unsigned /*status*/, const QByteArray &body,
                      const QString &error) {
               if (!ok) {
                 if (onDone)
                   onDone({false, moonrakerTestFailedMessage(error)});
                 return;
               }
               const QJsonDocument doc = QJsonDocument::fromJson(body);
               if (!doc.isObject()) {
                 // read_json throw (:101-104).
                 if (onDone)
                   onDone({false, moonrakerTestFailedMessage(
                                       moonrakerParseFailedMessage())});
                 return;
               }
               const QJsonValue klippyState =
                   doc.object().value(QLatin1String("result"))
                       .toObject()
                       .value(QLatin1String("klippy_state"));
               // get_optional result.klippy_state (:91-99): absent -> the
               // mis-selected-host failure (likely an OctoPrint host picked
               // as Moonraker).
               if (!klippyState.isString()) {
                 if (onDone)
                   onDone({false, moonrakerTestFailedMessage(
                                       moonrakerNotMoonrakerMessage())});
                 return;
               }
               if (onDone)
                 onDone({true, moonrakerTestOkMessage()});
             },
             handle);
}

void MoonrakerHostClient::startPrint(
    QNetworkAccessManager *nam, const QString &filename,
    const std::function<void(bool ok, const QString &error)> &onDone) const
{
  // start_print (:175-212): POST printer/print/start with the JSON body
  // {"filename": ...}; property_tree escapes quotes/backslashes and
  // QJsonDocument::Compact produces the equivalent JSON shape. A completed
  // request is a success regardless of the reply body (:197-199).
  QJsonObject bodyRoot;
  bodyRoot.insert(QLatin1String("filename"), filename);
  const QByteArray body = QJsonDocument(bodyRoot).toJson(QJsonDocument::Compact);
  QNetworkRequest request(
      QUrl(makeHostUrl(m_config.url, QStringLiteral("printer/print/start"))));
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::NoLessSafeRedirectPolicy);
  request.setTransferTimeout(30000);
  request.setHeader(QNetworkRequest::ContentTypeHeader,
                    QStringLiteral("application/json"));
  applyAuth(&request, nullptr);
  QString caError;
  if (!applyPrintHostCaFile(&request, m_config.caFile, &caError)) {
    if (onDone)
      onDone(false, caError);
    return;
  }
  QNetworkReply *reply = nam->post(request, body);
  QObject::connect(reply, &QNetworkReply::finished, reply, [reply, onDone] {
    reply->deleteLater();
    const QVariant statusAttr = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
    const unsigned status = statusAttr.isValid() ? unsigned(statusAttr.toUInt()) : 0u;
    const QByteArray replyBody = reply->readAll();
    if (status >= 400) {
      // on_error (:200-205) -> format_error.
      if (onDone)
        onDone(false, formatPrintHostError(status, QString::fromUtf8(replyBody),
                                           reply->error(), reply->errorString()));
      return;
    }
    if (status == 0 && reply->error() != QNetworkReply::NoError) {
      if (onDone)
        onDone(false, formatPrintHostError(0, QString(), reply->error(),
                                           reply->errorString()));
      return;
    }
    if (onDone)
      onDone(true, QString());
  });
}

PrintHostUploadHandle *MoonrakerHostClient::upload(QNetworkAccessManager *nam,
                                                   const PrintHostUploadRequest &req,
                                                   const PrintHostUploadCallbacks &callbacks) const
{
  auto *handle = new PrintHostUploadHandle();
  const auto session = std::make_shared<PrintHostUploadSession>(handle, callbacks);
  const QString filename =
      QFileInfo(req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath).fileName();
  // Moonraker uploads flat into the storage root -- there is no directory
  // form field (Moonraker.cpp:233-238); only the filename rides the
  // request, the reply's item.path then carries the stored location.
  // plateindex: 1-based plate number, only in the .gcode.3mf path
  // (:247-250); servers that don't use it ignore the unknown form field.
  const QString plateIndex =
      (req.use3mf && req.plateIndex > 0) ? QString::number(req.plateIndex) : QString();
  // want_start (:240): the print form flag rides the upload itself
  // (issue #14945) so Moonraker starts the print or queues it.
  const bool wantStart = (req.postAction & PostActionStartPrint) != 0;

  runUploadPretest(nam, req, handle, session,
                   [this, nam, req, handle, callbacks, session, filename,
                    plateIndex, wantStart](QFile *sourceFile) {
    // POST server/files/upload (:261-267): root (always; the storage
    // default is "gcodes"), optional plateindex, print, then the file.
    auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);

    QHttpPart rootPart;
    rootPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QStringLiteral("form-data; name=\"root\""));
    rootPart.setBody("gcodes");
    multiPart->append(rootPart);

    if (!plateIndex.isEmpty()) {
      QHttpPart platePart;
      platePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                          QStringLiteral("form-data; name=\"plateindex\""));
      platePart.setBody(plateIndex.toUtf8());
      multiPart->append(platePart);
    }

    QHttpPart printPart;
    printPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                        QStringLiteral("form-data; name=\"print\""));
    printPart.setBody(wantStart ? "true" : "false");
    multiPart->append(printPart);

    QHttpPart filePart;
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QStringLiteral("form-data; name=\"file\"; filename=\"%1\"")
                           .arg(filename));
    filePart.setBodyDevice(sourceFile);
    sourceFile->setParent(multiPart); // multiPart deletes the file device
    multiPart->append(filePart);

    // on_complete (:268-302): item.path is the confirmed storage-relative
    // path (server-side renaming respected); print_started/print_queued
    // mean Moonraker owns the print and the explicit start must NOT fire
    // (:216-225). A missing item.path or an unparseable body falls back to
    // the original filename (:286-301).
    requestPostMultiPartWithReply(
        nam, QUrl(makeHostUrl(m_config.url, QStringLiteral("server/files/upload"))),
        multiPart, handle, callbacks,
        [this, nam, session, filename, wantStart](unsigned /*status*/,
                                                  const QByteArray &body) {
          if (session->isSettled())
            return;
          QString uploadedPath = filename;
          bool moonrakerStartedPrint = false;
          const QJsonDocument doc = QJsonDocument::fromJson(body);
          if (doc.isObject()) {
            const QJsonObject root = doc.object();
            const QString storedPath =
                root.value(QLatin1String("item")).toObject().value(
                    QLatin1String("path")).toString();
            if (!storedPath.isEmpty())
              uploadedPath = storedPath;
            moonrakerStartedPrint = root.value(QLatin1String("print_started")).toBool()
                || root.value(QLatin1String("print_queued")).toBool();
          }
          // Fallback start (:326-332): only when Moonraker neither started
          // nor queued the print; its error is what the user sees.
          if (!wantStart || uploadedPath.isEmpty() || moonrakerStartedPrint) {
            session->fireFinished();
            return;
          }
          startPrint(nam, uploadedPath,
                     [session](bool ok, const QString &error) {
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
