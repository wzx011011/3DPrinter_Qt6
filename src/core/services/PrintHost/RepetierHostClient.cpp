// 5.2 Print Host batch B (D1): Repetier-Server client implementation.
// Every branch cites the upstream Repetier.cpp line it mirrors.
#include "core/services/PrintHost/RepetierHostClient.h"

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
#include <QUrlQuery>

namespace OWzx
{
namespace
{

// get_test_ok_msg (:107-110) / get_test_failed_msg (:112-118).
QString repetierTestOkMessage()
{
  return QObject::tr("Connection to Repetier is working correctly.");
}

QString repetierTestFailedMessage(const QString &msg)
{
  return QObject::tr("Could not connect to Repetier: %1\n\n"
                     "Note: Repetier version 0.90.0 or higher is required.")
      .arg(msg);
}

// The three HostNetworkError texts (Repetier.cpp:269 / :276 / :289) -- the
// roster fetch failures carry the same wording with the offending body.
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

void RepetierHostClient::applyAuth(QNetworkRequest *request,
                                   QSslConfiguration * /*ssl*/) const
{
  // set_auth (:185-192): X-Api-Key; the CA file rides the shared helpers.
  if (!m_config.apiKey.isEmpty())
    request->setRawHeader("X-Api-Key", m_config.apiKey.toUtf8());
}

void RepetierHostClient::runTest(QNetworkAccessManager *nam,
                                 PrintHostUploadHandle *handle,
                                 std::function<void(const PrintHostTestOutcome &)> onDone) const
{
  // test (:62-105): GET printer/info; "software" == "Repetier-Server" when
  // present, otherwise "name" must start with "Repetier" (validate_repetier
  // :46-58 -- rebranding-safe; a missing name still validates).
  const QUrl url = QUrl(makeHostUrl(m_config.url, QStringLiteral("printer/info")));
  requestGet(nam, url,
             [onDone](bool ok, unsigned /*status*/, const QByteArray &body,
                      const QString &error) {
               if (!ok) {
                 if (onDone)
                   onDone({false, repetierTestFailedMessage(error)});
                 return;
               }
               const QJsonDocument doc = QJsonDocument::fromJson(body);
               if (!doc.isObject()) {
                 if (onDone)
                   onDone({false, repetierTestFailedMessage(
                                       QObject::tr("Could not parse server response."))});
                 return;
               }
               const QJsonObject root = doc.object();
               const QString soft = root.value(QLatin1String("software")).toString();
               const QString name = root.value(QLatin1String("name")).toString();
               bool valid;
               QString mismatchSubject;
               if (!soft.isEmpty()) {
                 valid = soft == QLatin1String("Repetier-Server");
                 mismatchSubject = soft;
               } else {
                 valid = name.isEmpty() || name.startsWith(QLatin1String("Repetier"));
                 mismatchSubject = name.isEmpty() ? QStringLiteral("Repetier") : name;
               }
               if (!valid) {
                 // (:94) mismatch names the offending field.
                 if (onDone)
                   onDone({false, repetierTestFailedMessage(
                                       QObject::tr("Mismatched type of print host: %1")
                                           .arg(mismatchSubject))});
                 return;
               }
               if (onDone)
                 onDone({true, repetierTestOkMessage()});
             },
             handle);
}

void RepetierHostClient::fetchPrinters(QNetworkAccessManager *nam,
                                       std::function<void(const QStringList &, const QString &)> onDone) const
{
  // get_printers (:249-295): GET printer/list -> data[].slug, with the
  // three-stage error semantics (non-200 / parse failure / "error" field /
  // enumeration failure).
  const QUrl url = QUrl(makeHostUrl(m_config.url, QStringLiteral("printer/list")));
  requestGet(nam, url,
             [onDone](bool ok, unsigned status, const QByteArray &body,
                      const QString &error) {
               if (!ok) {
                 // Upstream get_printers (:261-264 on_error only logs; the
                 // failure text comes from the on_complete throw :269) -- a
                 // non-200 HTTP answer carries the HTTP-status wording, a
                 // transport failure keeps the format_error text.
                 if (onDone)
                   onDone({}, status >= 400
                                   ? rosterHttpStatusError(status, QString::fromUtf8(body))
                                   : error);
                 return;
               }
               const QJsonDocument doc = QJsonDocument::fromJson(body);
               if (!doc.isObject()) {
                 if (onDone)
                   onDone({}, rosterParseError(QString::fromUtf8(body)));
                 return;
               }
               const QJsonObject root = doc.object();
               const QJsonValue errorValue = root.value(QLatin1String("error"));
               if (errorValue.isString()) {
                 // (:279-281) the body's error field propagates verbatim.
                 if (onDone)
                   onDone({}, errorValue.toString());
                 return;
               }
               const QJsonValue dataValue = root.value(QLatin1String("data"));
               if (!dataValue.isArray()) {
                 if (onDone)
                   onDone({}, rosterEnumerationError(QString::fromUtf8(body)));
                 return;
               }
               QStringList printers;
               for (const QJsonValue &entry : dataValue.toArray()) {
                 const QString slug = entry.toObject().value(QLatin1String("slug")).toString();
                 if (!slug.isEmpty())
                   printers.push_back(slug);
               }
               if (onDone)
                 onDone(printers, QString());
             },
             /*handle=*/nullptr);
}

void RepetierHostClient::fetchGroups(QNetworkAccessManager *nam,
                                     std::function<void(const QStringList &, const QString &)> onDone) const
{
  // get_groups (:207-247): GET printer/api/{port} with the form parameter
  // a=listModelGroups -> groupNames[], "#" renamed to "Default".
  QUrl url(makeHostUrl(m_config.url,
                       QStringLiteral("printer/api/%1").arg(m_config.port)));
  QUrlQuery query(url);
  query.addQueryItem(QStringLiteral("a"), QStringLiteral("listModelGroups"));
  url.setQuery(query);
  requestGet(nam, url,
             [onDone](bool ok, unsigned /*status*/, const QByteArray &body,
                      const QString &error) {
               if (!ok) {
                 if (onDone)
                   onDone({}, error);
                 return;
               }
               const QJsonDocument doc = QJsonDocument::fromJson(body);
               const QJsonValue names =
                   doc.object().value(QLatin1String("groupNames"));
               QStringList groups;
               if (names.isArray()) {
                 for (const QJsonValue &entry : names.toArray()) {
                   const QString group = entry.toString();
                   // (:230-237) the bare "#" entry is the Default group.
                   groups.push_back(group == QLatin1String("#")
                                        ? QObject::tr("Default")
                                        : group);
                 }
               }
               if (onDone)
                 onDone(groups, QString());
             },
             /*handle=*/nullptr);
}

PrintHostUploadHandle *RepetierHostClient::upload(QNetworkAccessManager *nam,
                                                  const PrintHostUploadRequest &req,
                                                  const PrintHostUploadCallbacks &callbacks) const
{
  auto *handle = new PrintHostUploadHandle();
  auto sharedCallbacks = std::make_shared<PrintHostUploadCallbacks>(callbacks);
  const QString filename =
      QFileInfo(req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath).fileName();

  // Stage 1: pre-test (:127-131).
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

    // Stage 2: StartPrint -> printer/job/{port}, else printer/model/{port}
    // (:135-137).
    const QString endpoint =
        (req.postAction & PostActionStartPrint)
            ? QStringLiteral("printer/job/%1").arg(m_config.port)
            : QStringLiteral("printer/model/%1").arg(m_config.port);
    auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);

    // group (only when non-empty and not the Default group, :151-153).
    if (!req.group.isEmpty() && req.group != QLatin1String("Default")) {
      QHttpPart groupPart;
      groupPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                          QStringLiteral("form-data; name=\"group\""));
      groupPart.setBody(req.group.toUtf8());
      multiPart->append(groupPart);
    }
    if ((req.postAction & PostActionStartPrint) != 0) {
      // StartPrint carries the job name + autostart (:155-158).
      QHttpPart namePart;
      namePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                         QStringLiteral("form-data; name=\"name\""));
      namePart.setBody(filename.toUtf8());
      multiPart->append(namePart);
      QHttpPart autostartPart;
      autostartPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                              QStringLiteral("form-data; name=\"autostart\""));
      autostartPart.setBody("true");
      multiPart->append(autostartPart);
    }
    QHttpPart aPart;
    aPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                    QStringLiteral("form-data; name=\"a\""));
    aPart.setBody("upload");
    multiPart->append(aPart);

    // The file part's field name is "filename" (:160-161).
    QHttpPart filePart;
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QStringLiteral("form-data; name=\"filename\"; filename=\"%1\"")
                           .arg(filename));
    filePart.setBodyDevice(sourceFile);
    sourceFile->setParent(multiPart);
    multiPart->append(filePart);

    requestPostMultiPart(nam, QUrl(makeHostUrl(m_config.url, endpoint)),
                         multiPart, handle, *sharedCallbacks);
  });
  return handle;
}

} // namespace OWzx
