// 5.2 Print Host batch B (D1): OctoPrint / Klipper client implementation.
// Every branch cites the upstream OctoPrint.cpp line it mirrors.
#include "core/services/PrintHost/OctoPrintHostClient.h"

#include <QDir>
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

// Upstream get_test_ok_msg (:262-265) / get_test_failed_msg (:267-273).
QString octoTestOkMessage()
{
  return QObject::tr("Connection to OctoPrint is working correctly.");
}

QString octoTestFailedMessage(const QString &msg)
{
  return QObject::tr("Could not connect to OctoPrint: %1\n\n"
                     "Note: OctoPrint version 1.1.0 or higher is required.")
      .arg(msg);
}

} // namespace

void OctoPrintHostClient::applyAuth(QNetworkRequest *request,
                                    QSslConfiguration * /*ssl*/) const
{
  // set_auth (OctoPrint.cpp:508-515): the X-Api-Key header; the CA file
  // rides the request SSL configuration via applyPrintHostCaFile in the
  // shared request helpers.
  if (!m_config.apiKey.isEmpty())
    request->setRawHeader("X-Api-Key", m_config.apiKey.toUtf8());
}

void OctoPrintHostClient::runTest(QNetworkAccessManager *nam,
                                  PrintHostUploadHandle *handle,
                                  std::function<void(const PrintHostTestOutcome &)> onDone) const
{
  // test (:207-260): GET api/version; the JSON must carry "api" and its
  // "text" must start with "OctoPrint" when present (validate_version_text,
  // :503-506 -- an ABSENT text still validates).
  const QUrl url = QUrl(makeHostUrl(m_config.url, QStringLiteral("api/version")));
  requestGet(nam, url,
             [this, onDone](bool ok, unsigned status, const QByteArray &body,
                            const QString &error) {
               if (!ok) {
                 if (onDone)
                   onDone({false, octoTestFailedMessage(error)});
                 return;
               }
               const QJsonDocument doc = QJsonDocument::fromJson(body);
               if (!doc.isObject()) {
                 // Parse failure (:244-247).
                 if (onDone)
                   onDone({false, octoTestFailedMessage(
                                       QObject::tr("Could not parse server response."))});
                 return;
               }
               const QJsonObject root = doc.object();
               if (!root.contains(QLatin1String("api"))) {
                 // The "api" key missing fails WITHOUT a reason text
                 // (:233-236 -- msg stays whatever it was, i.e. empty).
                 if (onDone)
                   onDone({false, octoTestFailedMessage(QString())});
                 return;
               }
               const QString text = root.value(QLatin1String("text")).toString();
               if (!text.isEmpty() && !text.startsWith(QLatin1String("OctoPrint"))) {
                 // Mismatched host (:238-242).
                 if (onDone)
                   onDone({false, octoTestFailedMessage(
                                       QObject::tr("Mismatched type of print host: %1")
                                           .arg(text))});
                 return;
               }
               if (onDone)
                 onDone({true, octoTestOkMessage()});
             },
             handle);
}

PrintHostUploadHandle *OctoPrintHostClient::upload(QNetworkAccessManager *nam,
                                                   const PrintHostUploadRequest &req,
                                                   const PrintHostUploadCallbacks &callbacks) const
{
  auto *handle = new PrintHostUploadHandle();
  // The callbacks must outlive the lambdas; share one copy across stages.
  auto sharedCallbacks = std::make_shared<PrintHostUploadCallbacks>(callbacks);
  const QString filename =
      QFileInfo(req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath).fileName();
  // The "path" field is the TARGET directory (upload_path.parent_path(),
  // OctoPrint.cpp:413-414); empty when no target path was requested.
  const QString parentPath =
      req.uploadPath.isEmpty() ? QString() : QFileInfo(req.uploadPath).dir().path();

  // Stage 1: the upstream pre-test (OctoPrint.cpp:418-422) -- failure hands
  // the test message to error_fn and aborts without POSTing.
  runTest(nam, handle, [this, nam, req, sharedCallbacks, handle, filename, parentPath](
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

    // Stage 2: POST api/files/local (OctoPrint.cpp:460-478).
    auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    QHttpPart printPart;
    printPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                        QStringLiteral("form-data; name=\"print\""));
    const bool startPrint = (req.postAction & PostActionStartPrint) != 0;
    printPart.setBody(startPrint ? "true" : "false");
    multiPart->append(printPart);

    QHttpPart pathPart;
    pathPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QStringLiteral("form-data; name=\"path\""));
    pathPart.setBody(parentPath.toUtf8());
    multiPart->append(pathPart);

    // plateindex: 1-based plate number, only when the upload is a
    // .gcode.3mf with a selected plate (ORCA note OctoPrint.cpp:473-477,
    // Plater.cpp:21191-21199).
    if (req.use3mf && req.plateIndex > 0) {
      QHttpPart platePart;
      platePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                          QStringLiteral("form-data; name=\"plateindex\""));
      platePart.setBody(QByteArray::number(req.plateIndex));
      multiPart->append(platePart);
    }

    QHttpPart filePart;
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QStringLiteral("form-data; name=\"file\"; filename=\"%1\"")
                           .arg(filename));
    filePart.setBodyDevice(sourceFile);
    sourceFile->setParent(multiPart); // multiPart deletes the file device
    multiPart->append(filePart);

    requestPostMultiPart(nam, QUrl(makeHostUrl(m_config.url, QStringLiteral("api/files/local"))),
                         multiPart, handle, *sharedCallbacks);
  });
  return handle;
}

} // namespace OWzx
