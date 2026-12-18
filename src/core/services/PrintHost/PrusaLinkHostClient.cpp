// 5.2 Print Host batch C: PrusaLink / PrusaConnect client implementation.
// Every branch cites the upstream OctoPrint.cpp PrusaLink / PrusaConnect
// block line it mirrors.
#include "core/services/PrintHost/PrusaLinkHostClient.h"

#include <QAuthenticator>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSslConfiguration>
#include <QUrl>

namespace OWzx
{
namespace
{

// NOTE: like the Moonraker texts, the PrusaLink / PrusaConnect messages are
// not yet in the i18n catalogs (catalogs are off-limits for this batch), so
// they stay plain literals instead of untranslated QObject::tr() strings
// (i18n_audit --strict); the catalog resync flips them to tr().
QString prusaLinkTestOkMessage()
{
  return QStringLiteral("Connection to PrusaLink is working correctly.");
}

QString prusaLinkTestFailedMessage(const QString &msg)
{
  return QStringLiteral("Could not connect to PrusaLink: %1").arg(msg);
}

QString prusaConnectTestOkMessage()
{
  return QStringLiteral("Connection to Prusa Connect is working correctly.");
}

QString prusaConnectTestFailedMessage(const QString &msg)
{
  return QStringLiteral("Could not connect to Prusa Connect: %1").arg(msg);
}

// escape_path_by_element (OctoPrint.cpp:125-135): percent-encode every path
// element separately and re-join with literal slashes (curl_easy_escape
// keeps the RFC unreserved set, same as QUrl::toPercentEncoding's default).
QString escapePathByElement(const QString &path)
{
  // escape_path_by_element (:125-135) climbs the parent chain until the
  // filesystem root, so an ABSOLUTE target yields a RELATIVE element chain
  // ("/a/b.gcode" -> "a/b.gcode"): the leading empty segment is dropped.
  QStringList elements = path.split(QLatin1Char('/'), Qt::KeepEmptyParts);
  if (!elements.isEmpty() && elements.first().isEmpty())
    elements.removeFirst();
  QStringList encoded;
  encoded.reserve(elements.size());
  for (const QString &element : elements) {
    if (element.isEmpty())
      encoded.push_back(QString());
    else
      encoded.push_back(
          QString::fromLatin1(QUrl::toPercentEncoding(element.toUtf8())));
  }
  return encoded.join(QLatin1Char('/'));
}

// The Qt answer to http.auth_digest (:597): Qt computes the RFC2617 digest
// when the NAM raises authenticationRequired and the credentials ride the
// handed QAuthenticator. `context` scopes the connection to one session so
// the shared NAM is not wired permanently.
void connectDigestAuth(QNetworkAccessManager *nam, QObject *context,
                       const QString &user, const QString &password)
{
  QObject::connect(nam, &QNetworkAccessManager::authenticationRequired, context,
                   [user, password](QNetworkReply *, QAuthenticator *authenticator) {
                     authenticator->setUser(user);
                     authenticator->setPassword(password);
                   });
}

} // namespace

bool PrusaLinkHostClient::validateVersionText(const QString &versionText) const
{
  // (:585-588): an ABSENT text fails (unlike the OctoPrint base :513-516
  // which validates absent texts); present texts must name PrusaLink or
  // OctoPrint.
  return !versionText.isEmpty()
      && (versionText.startsWith(QLatin1String("PrusaLink"))
          || versionText.startsWith(QLatin1String("OctoPrint")));
}

QString PrusaLinkHostClient::testOkMessage() const
{
  return prusaLinkTestOkMessage();
}

QString PrusaLinkHostClient::testFailedMessage(const QString &msg) const
{
  return prusaLinkTestFailedMessage(msg);
}

void PrusaLinkHostClient::applyAuth(QNetworkRequest *request,
                                    QSslConfiguration * /*ssl*/) const
{
  // set_auth (:590-604) keyed by printhost_authorization_type: key+password
  // -> X-Api-Key (:594), user+password -> HTTP digest (:597). The Qt
  // pipeline carries no explicit combo here, so the credential pair decides
  // (a user names the digest mode; otherwise a key rides the header),
  // mirroring which fields the upstream dialog exposes per mode.
  if (!m_config.apiKey.isEmpty() && m_config.user.isEmpty())
    request->setRawHeader("X-Api-Key", m_config.apiKey.toUtf8());
}

QList<std::pair<QByteArray, QByteArray>> PrusaLinkHostClient::uploadRequestHeaders() const
{
  return {};
}

void PrusaLinkHostClient::runTest(QNetworkAccessManager *nam,
                                  PrintHostUploadHandle *handle,
                                  std::function<void(const PrintHostTestOutcome &)> onDone) const
{
  // The public test (:634-687): the method probe is the same GET, the
  // upload-by-put result is simply dropped.
  testWithMethodCheck(nam, handle,
                      [onDone](bool ok, const QString &message, bool /*usePut*/) {
                        if (onDone)
                          onDone({ok, message});
                      });
}

void PrusaLinkHostClient::testWithMethodCheck(
    QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
    const std::function<void(bool ok, const QString &message, bool usePut)> &onDone) const
{
  // The digest wiring (:597) needs the NAM's authenticationRequired
  // signal; scope it to the upload handle, or to a nam-owned one-off
  // context for the plain test (which has no handle).
  if (!m_config.user.isEmpty()) {
    auto *authContext = new QObject();
    authContext->setParent(nam); // dies with the manager at the latest
    connectDigestAuth(nam, authContext, m_config.user, m_config.password);
    if (handle) {
      // The upload session ends when the handle dies: retire early.
      QObject::connect(handle, &QObject::destroyed, authContext,
                       [authContext] { authContext->deleteLater(); });
    }
  }
  const QUrl url = QUrl(makeHostUrl(m_config.url, QStringLiteral("api/version")));
  requestGet(nam, url,
             [this, onDone](bool ok, unsigned /*status*/, const QByteArray &body,
                            const QString &error) {
               if (!ok) {
                 // (:810-814) format_error through the failed message.
                 if (onDone)
                   onDone(false, testFailedMessage(error), false);
                 return;
               }
               const QJsonDocument doc = QJsonDocument::fromJson(body);
               if (!doc.isObject()) {
                 // read_json throw (:847-850).
                 if (onDone)
                   onDone(false, testFailedMessage(
                                     QObject::tr("Could not parse server response.")),
                          false);
                 return;
               }
               const QJsonObject root = doc.object();
               if (!root.contains(QLatin1String("api"))) {
                 // (:823-826) the missing "api" key fails without a reason
                 // text.
                 if (onDone)
                   onDone(false, testFailedMessage(QString()), false);
                 return;
               }
               const QString text = root.value(QLatin1String("text")).toString();
               if (!validateVersionText(text)) {
                 // (:828-834) mismatch names the offending text, falling
                 // back to "OctoPrint" (:668) and pinning use_put false.
                 if (onDone)
                   onDone(false,
                          testFailedMessage(
                              QObject::tr("Mismatched type of print host: %1")
                                  .arg(text.isEmpty() ? QStringLiteral("OctoPrint")
                                                      : text)),
                          false);
                 return;
               }
               // capabilities.upload-by-put (:836-844): an absent
               // capability keeps the POST path.
               bool usePut = false;
               const QJsonObject capabilities =
                   root.value(QLatin1String("capabilities")).toObject();
               if (capabilities.contains(QLatin1String("upload-by-put")))
                 usePut = capabilities.value(QLatin1String("upload-by-put")).toBool();
               if (onDone)
                 onDone(true, testOkMessage(), usePut);
             },
             handle);
}

void PrusaLinkHostClient::appendPostActionFields(QHttpMultiPart *multiPart,
                                                 unsigned postAction) const
{
  // set_http_post_header_args (:1142-1145): the exact "true"/"false"
  // strings (PrusaLink treats any other value as true).
  QHttpPart printPart;
  printPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                      QStringLiteral("form-data; name=\"print\""));
  printPart.setBody((postAction & PostActionStartPrint) ? "true" : "false");
  multiPart->append(printPart);
}

PrintHostUploadHandle *PrusaLinkHostClient::upload(QNetworkAccessManager *nam,
                                                   const PrintHostUploadRequest &req,
                                                   const PrintHostUploadCallbacks &callbacks) const
{
  auto *handle = new PrintHostUploadHandle();
  const auto session = std::make_shared<PrintHostUploadSession>(handle, callbacks);
  // upload_inner_with_host (:978-1032): the pre-test decides POST vs PUT;
  // the storage default is /local (the Qt pipeline carries no storage
  // picker yet, :995-996).
  const QString filename = QFileInfo(req.uploadPath.isEmpty()
                                         ? req.sourcePath
                                         : req.uploadPath).fileName();
  const QString targetPath =
      req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath;
  // upload_parent_path (the boost parent of a bare filename is EMPTY, not
  // Qt's "."), OctoPrint.cpp:983/1088.
  QString parentPath;
  if (!req.uploadPath.isEmpty()) {
    parentPath = QFileInfo(req.uploadPath).dir().path();
    if (parentPath == QLatin1String("."))
      parentPath.clear();
  }

  testWithMethodCheck(nam, handle,
                      [this, nam, req, handle, callbacks, session, filename,
                       targetPath, parentPath](bool ok, const QString &message,
                                               bool usePut) {
                        if (session->isSettled())
                          return;
                        if (handle->isCancelled()) {
                          // A cancel during the probe.
                          session->fireCancelled();
                          return;
                        }
                        if (!ok) {
                          session->fireError(message);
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
                          session->fireError(QObject::tr("Cannot open source file: %1")
                                                 .arg(path));
                          return;
                        }

                        if (usePut) {
                          // put_inner (:1034-1082): PUT
                          // api/v1/files/local/<escaped target path> with
                          // the raw file body; the Print-After-Upload
                          // header must be the exact "?1" (any other
                          // string at PrusaLink side meant true, :1050-1053).
                          QList<std::pair<QByteArray, QByteArray>> headers;
                          headers.push_back({ "Content-Type", "text/x.gcode" });
                          headers.push_back({ "Overwrite", "?1" });
                          if ((req.postAction & PostActionStartPrint) != 0)
                            headers.push_back({ "Print-After-Upload", "?1" });
                          const QUrl url(
                              makeHostUrl(m_config.url, QStringLiteral("api/v1/files/local"))
                              + QLatin1Char('/') + escapePathByElement(targetPath));
                          requestSendBody(nam, url, PrintHostBodyVerb::Put, sourceFile,
                                          headers, handle, callbacks,
                                          [](unsigned, const QByteArray &) {
                                            // on_complete (:1057-1062): no
                                            // err-code gate on the PUT path.
                                            return QString();
                                          });
                          return;
                        }

                        // post_inner (:1083-1140): POST api/files/local
                        // with print, path, then the file part.
                        auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
                        appendPostActionFields(multiPart, req.postAction);
                        QHttpPart pathPart;
                        pathPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                                           QStringLiteral("form-data; name=\"path\""));
                        pathPart.setBody(parentPath.toUtf8());
                        multiPart->append(pathPart);
                        QHttpPart filePart;
                        filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                                           QStringLiteral(
                                               "form-data; name=\"file\"; filename=\"%1\"")
                                               .arg(filename));
                        filePart.setBodyDevice(sourceFile);
                        sourceFile->setParent(multiPart);
                        multiPart->append(filePart);

                        const QUrl postUrl(
                            makeHostUrl(m_config.url, QStringLiteral("api/files/local")));
                        requestPostMultiPart(nam, postUrl, multiPart, handle,
                                             callbacks, uploadRequestHeaders());
                      });
  return handle;
}

// ── PrusaConnect ───────────────────────────────────────────────────────────

void PrusaConnectHostClient::appendPostActionFields(QHttpMultiPart *multiPart,
                                                    unsigned postAction) const
{
  // set_http_post_header_args (:1152-1165): NO "print" field -- the
  // language hint rides the request and the action is the exact "True"
  // strings (StartPrint -> to_print, QueuePrint -> to_queue).
  QHttpPart printPart;
  printPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                      QStringLiteral("form-data; name=\"to_print\""));
  printPart.setBody("True");
  QHttpPart queuePart;
  queuePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                      QStringLiteral("form-data; name=\"to_queue\""));
  queuePart.setBody("True");
  if ((postAction & PostActionStartPrint) != 0)
    multiPart->append(printPart);
  else if ((postAction & PostActionQueuePrint) != 0)
    multiPart->append(queuePart);
}

QList<std::pair<QByteArray, QByteArray>> PrusaConnectHostClient::uploadRequestHeaders() const
{
  // (:1154-1157): the two-letter language hint for the accept message.
  return { { "Accept-Language", QLocale::system().name().left(2).toUtf8() } };
}

QString PrusaConnectHostClient::testOkMessage() const
{
  return prusaConnectTestOkMessage();
}

QString PrusaConnectHostClient::testFailedMessage(const QString &msg) const
{
  return prusaConnectTestFailedMessage(msg);
}

} // namespace OWzx
