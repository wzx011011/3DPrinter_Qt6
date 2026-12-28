// 5.2 Print Host batch C: the plain-LAN REST host implementations.
// Every branch cites the upstream <Host>.cpp line it mirrors.
#include "core/services/PrintHost/LanRestPrintHostClients.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QSet>
#include <QSslConfiguration>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <QtWebSockets/QWebSocket>

namespace OWzx
{
namespace
{

// The host-specific texts ride the shared "QObject" tr context (same as the
// batch-B OctoPrint / Repetier / Obico hosts) and live in the i18n catalogs.
// Strings that ALREADY exist in the catalogs ("Mismatched type of print
// host: %1", "Could not parse server response.", "Upload source file is
// missing.", "Cannot open source file: %1") are used through QObject::tr.

// ── AstroBox messages ──────────────────────────────────────────────────────
// get_test_ok_msg (:85-88) / get_test_failed_msg (:90-96, with the Note
// suffix and the blank separator line).
QString astroBoxTestOkMessage()
{
  return QObject::tr("Connection to AstroBox is working correctly.");
}
QString astroBoxTestFailedMessage(const QString &msg)
{
  return QObject::tr("Could not connect to AstroBox: %1\n\n"
                     "Note: AstroBox version 1.1.0 or higher is required.")
      .arg(msg);
}

// ── CrealityPrint messages ─────────────────────────────────────────────────
// get_test_ok_msg (:89) / get_test_failed_msg (:91-94, the reason truncated
// to 256 chars like upstream's msg.Truncate(256)).
QString crealityTestOkMessage()
{
  return QObject::tr("Connected to CrealityPrint successfully!");
}
QString crealityTestFailedMessage(const QString &msg)
{
  QString reason = msg;
  if (reason.length() > 256)
    reason.truncate(256);
  return QObject::tr("Could not connect to CrealityPrint: %1").arg(reason);
}

// ── MKS messages ───────────────────────────────────────────────────────────
// get_test_ok_msg (:52-55) / get_test_failed_msg (:57-62).
QString mksTestOkMessage()
{
  return QObject::tr("Connection to MKS is working correctly.");
}
QString mksTestFailedMessage(const QString &msg)
{
  return QObject::tr("Could not connect to MKS: %1").arg(msg);
}
// (:84, shared with Duet / FlashAir) the on_complete failure text.
QString unknownErrorMessage()
{
  return QObject::tr("Unknown error occurred");
}

// ── ESP3D messages ─────────────────────────────────────────────────────────
// get_test_ok_msg (:53) / get_test_failed_msg (:55-58).
QString esp3dTestOkMessage()
{
  return QObject::tr("Connection to ESP3D is working correctly.");
}
QString esp3dTestFailedMessage(const QString &msg)
{
  return QObject::tr("Could not connect to ESP3D: %1").arg(msg);
}

// ── FlashAir messages ──────────────────────────────────────────────────────
// get_test_ok_msg (:64-67) / get_test_failed_msg (:69-75, single "\n"
// separator before the Note).
QString flashAirTestOkMessage()
{
  return QObject::tr("Connection to FlashAir is working correctly and upload is enabled.");
}
QString flashAirTestFailedMessage(const QString &msg)
{
  return QObject::tr("Could not connect to FlashAir: %1\n"
                     "Note: FlashAir with firmware 2.00.02 or newer and "
                     "activated upload function is required.")
      .arg(msg);
}
// (:56) the upload-disabled test answer.
QString flashAirUploadDisabledMessage()
{
  return QObject::tr("Upload not enabled on FlashAir card.");
}

// Http::url_encode (curl_easy_escape semantics).
QString lanUrlEncode(const QString &value)
{
  return QString::fromLatin1(QUrl::toPercentEncoding(value.toUtf8()));
}

// The bare console/websocket host (upstream passes print_host raw into the
// TCPConsole / websocket resolver, which assumes a scheme-less host; the
// Qt pipeline carries full URLs, so the scheme+port prefix is stripped).
QString lanBareHost(const QString &hostUrl)
{
  const QUrl url = QUrl(hostUrl.trimmed());
  if (!url.host().isEmpty())
    return url.host();
  return hostUrl.trimmed();
}

// upload_path.parent_path() (the boost parent of a bare filename is the
// EMPTY string, not Qt's "."): the path fields and UPDIR values would carry
// a spurious "." for root uploads otherwise.
QString lanParentPath(const QString &uploadPath)
{
  if (uploadPath.isEmpty())
    return QString();
  const QString parent = QFileInfo(uploadPath).dir().path();
  return parent == QLatin1String(".") ? QString() : parent;
}

// cfs_capable_models (:479-497) + model_supports_multi_color (:499-502).
bool crealityModelSupportsMultiColor(const QString &model)
{
  static const QSet<QString> kCfsCapableModels = {
    QStringLiteral("F008"), // K2 Plus
    QStringLiteral("F012"), // K2 Pro
    QStringLiteral("F016"), // K2 SE
    QStringLiteral("F021"), // K2
    QStringLiteral("F022"), // SPARKX i7
    QStringLiteral("K1"),
    QStringLiteral("K1 Max"),
    QStringLiteral("K1 Max_CFS-C"),
    QStringLiteral("K1 SE"),
    QStringLiteral("K1 SE_CFS-C"),
    QStringLiteral("K1C"),
    QStringLiteral("K1C_CFS-C"),
    QStringLiteral("K1_CFS-C"),
  };
  return kCfsCapableModels.contains(model);
}

// stores_gcode_in_usr_data (:446-466): the model table whose firmware keeps
// gcodes under /usr/data.
bool crealityStoresGcodeInUsrData(const QString &model)
{
  static const QSet<QString> kUsrDataModels = {
    QStringLiteral("F001"), // Ender-3 V3 series
    QStringLiteral("F002"), // Ender-3 V3 Plus
    QStringLiteral("F003"), // CR-10 SE
    QStringLiteral("F004"), // Ender-5 Max
    QStringLiteral("F005"), // Ender-3 V3 KE
    QStringLiteral("F016"), // K2 SE
    QStringLiteral("Ender-3 V2 Neo"),
    QStringLiteral("K1"),
    QStringLiteral("K1 Max"),
    QStringLiteral("K1 Max_CFS-C"),
    QStringLiteral("K1 SE"),
    QStringLiteral("K1 SE_CFS-C"),
    QStringLiteral("K1C"),
    QStringLiteral("K1C_CFS-C"),
    QStringLiteral("K1_CFS-C"),
  };
  return kUsrDataModels.contains(model);
}

} // namespace

// ── AstroBox ───────────────────────────────────────────────────────────────

void AstroBoxHostClient::applyAuth(QNetworkRequest *request,
                                   QSslConfiguration * /*ssl*/) const
{
  // set_auth (:154-161): X-Api-Key; the CA file rides the shared helpers.
  if (!m_config.apiKey.isEmpty())
    request->setRawHeader("X-Api-Key", m_config.apiKey.toUtf8());
}

void AstroBoxHostClient::runTest(QNetworkAccessManager *nam,
                                 PrintHostUploadHandle *handle,
                                 std::function<void(const PrintHostTestOutcome &)> onDone) const
{
  // test (:37-83): GET api/version; the "api" key must exist (:64-67) and a
  // PRESENT "text" must start with "AstroBox" (:149-152 -- an absent text
  // still validates, like the OctoPrint base).
  const QUrl url = QUrl(makeHostUrl(m_config.url, QStringLiteral("api/version")));
  requestGet(nam, url,
             [onDone](bool ok, unsigned /*status*/, const QByteArray &body,
                      const QString &error) {
               if (!ok) {
                 if (onDone)
                   onDone({false, astroBoxTestFailedMessage(error)});
                 return;
               }
               const QJsonDocument doc = QJsonDocument::fromJson(body);
               if (!doc.isObject()) {
                 // read_json throw (:75-78).
                 if (onDone)
                   onDone({false, astroBoxTestFailedMessage(
                                       QObject::tr("Could not parse server response."))});
                 return;
               }
               const QJsonObject root = doc.object();
               if (!root.contains(QLatin1String("api"))) {
                 // (:64-67) the missing key fails without a reason text.
                 if (onDone)
                   onDone({false, astroBoxTestFailedMessage(QString())});
                 return;
               }
               const QString text = root.value(QLatin1String("text")).toString();
               if (!text.isEmpty() && !text.startsWith(QLatin1String("AstroBox"))) {
                 // (:69-74) mismatch, absent text falls back to "AstroBox".
                 if (onDone)
                   onDone({false, astroBoxTestFailedMessage(
                                       QObject::tr("Mismatched type of print host: %1")
                                           .arg(text.isEmpty()
                                                    ? QStringLiteral("AstroBox")
                                                    : text))});
                 return;
               }
               if (onDone)
                 onDone({true, astroBoxTestOkMessage()});
             },
             handle);
}

PrintHostUploadHandle *AstroBoxHostClient::upload(QNetworkAccessManager *nam,
                                                  const PrintHostUploadRequest &req,
                                                  const PrintHostUploadCallbacks &callbacks) const
{
  auto *handle = new PrintHostUploadHandle();
  const auto session = std::make_shared<PrintHostUploadSession>(handle, callbacks);
  const QString filename =
      QFileInfo(req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath).fileName();
  const QString parentPath = lanParentPath(req.uploadPath);

  runUploadPretest(nam, req, handle, session,
                   [this, nam, req, handle, callbacks, session, filename,
                    parentPath](QFile *sourceFile) {
    // upload (:113-127): POST api/files/local with print, path, then the
    // file part.
    auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    QHttpPart printPart;
    printPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                        QStringLiteral("form-data; name=\"print\""));
    printPart.setBody((req.postAction & PostActionStartPrint) ? "true" : "false");
    multiPart->append(printPart);
    QHttpPart pathPart;
    pathPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QStringLiteral("form-data; name=\"path\""));
    pathPart.setBody(parentPath.toUtf8());
    multiPart->append(pathPart);
    QHttpPart filePart;
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QStringLiteral("form-data; name=\"file\"; filename=\"%1\"")
                           .arg(filename));
    filePart.setBodyDevice(sourceFile);
    sourceFile->setParent(multiPart);
    multiPart->append(filePart);

    requestPostMultiPart(nam,
                         QUrl(makeHostUrl(m_config.url, QStringLiteral("api/files/local"))),
                         multiPart, handle, callbacks);
  });
  return handle;
}

// ── CrealityPrint ──────────────────────────────────────────────────────────

QString CrealityPrintHostClient::safeFilename(const QString &filename)
{
  // safe_filename (:220-226).
  QString safe = filename;
  safe.replace(QLatin1Char(' '), QLatin1Char('_'));
  return safe;
}

bool CrealityPrintHostClient::modelSupportsMultiColor(const QString &model)
{
  return crealityModelSupportsMultiColor(model);
}

void CrealityPrintHostClient::applyAuth(QNetworkRequest *request,
                                        QSslConfiguration * /*ssl*/) const
{
  // set_auth (:81-87): Authorization: Bearer <apikey>.
  if (!m_config.apiKey.isEmpty())
    request->setRawHeader("Authorization", "Bearer " + m_config.apiKey.toUtf8());
}

void CrealityPrintHostClient::runTest(QNetworkAccessManager *nam,
                                      PrintHostUploadHandle *handle,
                                      std::function<void(const PrintHostTestOutcome &)> onDone) const
{
  // probe_info (:101-143): GET info; the transport answer decides
  // (:112-118 -- a completed request is a success even when the body is
  // not JSON, :127-129 only logs). A present "model" is cached.
  const QUrl url = QUrl(makeHostUrl(m_config.url, QStringLiteral("info")));
  requestGet(nam, url,
             [this, onDone](bool ok, unsigned /*status*/, const QByteArray &body,
                            const QString &error) {
               if (!ok) {
                 if (onDone)
                   onDone({false, crealityTestFailedMessage(error)});
                 return;
               }
               const QJsonDocument doc = QJsonDocument::fromJson(body);
               if (doc.isObject()) {
                 const QString model =
                     doc.object().value(QLatin1String("model")).toString();
                 if (!model.isEmpty())
                   m_model = model;
               }
               if (onDone)
                 onDone({true, crealityTestOkMessage()});
             },
             handle);
}

namespace
{

// The WebSocket start-print chain (start_print :672-717): connect to
// ws://<host>:9999, ask reqGcodeFile until the upload is listed (files_reply
// 3s, files_retry 500ms, WsSettings :66-76), fall back to the board-specific
// /printer_data/gcodes path, send the start command, close. Every terminal
// routes through the shared session (exactly one fire).
class CrealityPrintStartSession final : public QObject
{
public:
  CrealityPrintStartSession(const QString &bareHost, const QString &port,
                            const QString &model, const QString &remotePath,
                            PrintHostUploadHandle *handle,
                            const std::shared_ptr<PrintHostUploadSession> &session)
      : QObject(nullptr)
      , m_bareHost(bareHost)
      , m_port(port)
      , m_model(model)
      , m_remotePath(remotePath)
      , m_multiColor(crealityModelSupportsMultiColor(model))
      , m_handle(handle)
      , m_session(session)
  {
    if (m_handle) {
      connect(m_handle, &PrintHostUploadHandle::cancelled, this,
              &CrealityPrintStartSession::cancel);
    }
    // The connect window (:69, 5s) plus the overall reply deadline
    // (WsSettings reply :70, 10s) bound the whole chain.
    m_deadline = new QTimer(this);
    m_deadline->setSingleShot(true);
    m_deadline->start(15000);
    connect(m_deadline, &QTimer::timeout, this, [this] {
      fail(formatPrintHostError(0, QString(), QNetworkReply::TimeoutError,
                                QStringLiteral("timeout")));
    });
    // The re-ask driver (:406-435): the printer may answer before it has
    // indexed the upload, so the list query repeats every files_retry until
    // the files_reply deadline, then the fallback path wins.
    m_retry = new QTimer(this);
    m_retry->setSingleShot(true);
    connect(m_retry, &QTimer::timeout, this, &CrealityPrintStartSession::onRetry);
  }

  void start()
  {
    if (m_session->isSettled()) {
      deleteLater();
      return;
    }
    if (m_handle && m_handle->isCancelled()) {
      cancel();
      return;
    }
    m_socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    connect(m_socket, &QWebSocket::connected, this,
            &CrealityPrintStartSession::queryFiles);
    connect(m_socket, &QWebSocket::textMessageReceived, this,
            &CrealityPrintStartSession::onTextMessage);
    // errorOccurred carries the handshake / transport failures; a close
    // after the command was sent is NOT a failure (:697-705, K1-family
    // firmware closes right after accepting).
    connect(m_socket, &QWebSocket::errorOccurred, this,
            [this](QAbstractSocket::SocketError) {
              if (!m_commandSent)
                fail(m_socket->errorString());
            });
    connect(m_socket, &QWebSocket::disconnected, this, [this] {
      if (m_commandSent)
        succeed();
    });
    m_socket->open(QUrl(QStringLiteral("ws://%1:%2/").arg(m_bareHost, m_port)));
  }

private:
  // The reqGcodeFile ask + the timer-driven re-ask loop (:406-435).
  void queryFiles()
  {
    if (m_session->isSettled()) {
      deleteLater();
      return;
    }
    if (!m_askedAt.isValid())
      m_askedAt.start();
    sendJson({ { "method", "get" }, { "params", QJsonObject{ { "reqGcodeFile", 1 } } } });
    m_retry->start(kFilesRetryMs);
  }

  void onRetry()
  {
    if (m_session->isSettled()) {
      deleteLater();
      return;
    }
    if (m_askedAt.elapsed() < kFilesReplyMs)
      queryFiles(); // the printer answered before it indexed the upload
    else
      sendStartCommand(QString()); // the files_reply deadline: fallback wins
  }

  void onTextMessage(const QString &message)
  {
    if (m_session->isSettled()) {
      deleteLater();
      return;
    }
    if (message.contains(QLatin1String("heart_beat"))) {
      // (:305-309) K1 heartbeats must be acked or the printer closes the
      // connection.
      m_socket->sendTextMessage(QStringLiteral("ok"));
      return;
    }
    if (m_commandSent) {
      // The best-effort read after a plain start (:697-705): any reply (or
      // the printer's close) completes the session.
      succeed();
      return;
    }
    if (!message.contains(QLatin1String("retGcodeFileInfo")))
      return; // some other status update: keep reading (:310-313)
    const QString path = listedGcodePath(message, m_remotePath);
    if (!path.isEmpty()) {
      m_retry->stop();
      sendStartCommand(path);
    }
    // An unreadable or not-yet-listing answer keeps the re-ask loop going
    // until the files_reply deadline (the retry timer owns the fallback).
  }

  void sendStartCommand(const QString &listedPath)
  {
    // start_print (:681-686): the listed path wins; the fallback is the
    // board-specific root + /printer_data/gcodes/ + basename.
    QString gcodePath = listedPath;
    if (gcodePath.isEmpty()) {
      const QString dataRoot = crealityStoresGcodeInUsrData(m_model)
                                   ? QStringLiteral("/usr/data")
                                   : QStringLiteral("/mnt/UDISK");
      const QString base = m_remotePath.section(QLatin1Char('/'), -1, -1,
                                                QString::SectionSkipEmpty);
      gcodePath = dataRoot + QStringLiteral("/printer_data/gcodes/") + base;
    }
    // start_print_commands (:663-668): a start without a colorMatch mapping
    // sends the single opGcodeFile command (multi-color adds enableSelfTest
    // -- always 0 for the Qt pipeline, which carries no slot mapping).
    QJsonObject params;
    params.insert(QLatin1String("opGcodeFile"),
                  QStringLiteral("printprt:") + gcodePath);
    if (m_multiColor)
      params.insert(QLatin1String("enableSelfTest"), 0);
    sendJson({ { "method", "set" }, { "params", params } });
    m_commandSent = true;
    m_retry->stop();
    // The single-command branch reads best-effort and IGNORES the outcome
    // (:697-705 -- even the upstream timeout path returns success because
    // ws_send() delivered the command): a short bounded window stands in
    // for the best-effort read, then the session completes.
    QTimer::singleShot(kPostCommandMs, this, &CrealityPrintStartSession::succeed);
  }

  void sendJson(const QJsonObject &obj)
  {
    m_socket->sendTextMessage(
        QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)));
  }

  void cancel()
  {
    if (m_session->isSettled()) {
      deleteLater();
      return;
    }
    if (m_deadline)
      m_deadline->stop();
    if (m_retry)
      m_retry->stop();
    if (m_socket)
      m_socket->close();
    m_session->fireCancelled();
    deleteLater();
  }

  void succeed()
  {
    if (m_session->isSettled()) {
      deleteLater();
      return;
    }
    if (m_socket)
      m_socket->close();
    m_session->fireFinished();
    deleteLater();
  }

  void fail(const QString &error)
  {
    if (m_session->isSettled()) {
      deleteLater();
      return;
    }
    if (m_socket)
      m_socket->close();
    m_session->fireError(error);
    deleteLater();
  }

  // listed_gcode_path (:363-393): K2 firmware answers retGcodeFileInfo2 (a
  // list of {path}), K1 answers retGcodeFileInfo (fileInfo
  // "folder:name:size;..." entries). Empty when the reply is unreadable or
  // lists no matching file.
  static QString listedGcodePath(const QString &replyText, const QString &remotePath)
  {
    const QJsonDocument doc = QJsonDocument::fromJson(replyText.toUtf8());
    if (!doc.isObject())
      return QString();
    const QString underGcodes =
        QStringLiteral("/printer_data/gcodes/") + remotePath;
    const QJsonObject root = doc.object();
    const QJsonValue files = root.value(QLatin1String("retGcodeFileInfo2"));
    if (files.isArray()) {
      for (const QJsonValue &entry : files.toArray()) {
        const QString path = entry.toObject().value(QLatin1String("path")).toString();
        if (path.endsWith(underGcodes))
          return path;
      }
      return QString();
    }
    const QJsonValue info = root.value(QLatin1String("retGcodeFileInfo"));
    if (!info.isObject())
      return QString();
    const QString fileInfo =
        info.toObject().value(QLatin1String("fileInfo")).toString();
    if (fileInfo.isEmpty())
      return QString();
    const QString name = remotePath.section(QLatin1Char('/'), -1, -1,
                                            QString::SectionSkipEmpty);
    const QString field = QLatin1Char(':') + name + QLatin1Char(':');
    for (int at = fileInfo.indexOf(field); at >= 0;
         at = fileInfo.indexOf(field, at + 1)) {
      const int entry = fileInfo.lastIndexOf(QLatin1Char(';'), at);
      const int begin = entry < 0 ? 0 : entry + 1;
      const QString path = fileInfo.mid(begin, at - begin) + QLatin1Char('/') + name;
      if (path.endsWith(underGcodes))
        return path;
    }
    return QString();
  }

  static constexpr int kFilesReplyMs = 3000; // WsSettings files_reply (:71)
  static constexpr int kFilesRetryMs = 500;  // WsSettings files_retry (:72)
  static constexpr int kPostCommandMs = 500; // the best-effort read window

  QString m_bareHost;
  QString m_port;
  QString m_model;
  QString m_remotePath;
  bool m_multiColor = false;
  QPointer<PrintHostUploadHandle> m_handle;
  std::shared_ptr<PrintHostUploadSession> m_session;
  QPointer<QWebSocket> m_socket;
  QTimer *m_deadline = nullptr;
  QTimer *m_retry = nullptr;
  QElapsedTimer m_askedAt;
  bool m_commandSent = false;
};

} // namespace

void CrealityPrintHostClient::startPrintViaWebSocket(
    const QString &remotePath, PrintHostUploadHandle *handle,
    const std::shared_ptr<PrintHostUploadSession> &session) const
{
  // query_model (:468-475): the cached model decides the CFS capability;
  // when the probe never filled it the model stays empty -> single color.
  auto *chain = new CrealityPrintStartSession(lanBareHost(m_config.url),
                                              webSocketPort(), m_model, remotePath,
                                              handle, session);
  chain->start();
}

PrintHostUploadHandle *CrealityPrintHostClient::upload(QNetworkAccessManager *nam,
                                                       const PrintHostUploadRequest &req,
                                                       const PrintHostUploadCallbacks &callbacks) const
{
  auto *handle = new PrintHostUploadHandle();
  const auto session = std::make_shared<PrintHostUploadSession>(handle, callbacks);
  const QString targetName =
      QFileInfo(req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath).fileName();
  const QString parentPath = lanParentPath(req.uploadPath);

  runUploadPretest(nam, req, handle, session,
                   [this, nam, req, handle, callbacks, session, targetName,
                    parentPath](QFile *sourceFile) {
    // upload (:151-173): POST upload/<url-encoded safe name>; the safe name
    // replaces spaces (:161-163). Multi-color models get no folder (the
    // file stays right under printer_data/gcodes, :166-172); the Qt
    // pipeline carries no slot mapping, so the colorMatch list stays empty
    // and the start rides the single-command branch either way.
    const QString safeName = safeFilename(targetName);
    const bool multiColor = modelSupportsMultiColor(m_model);
    const QString remotePath =
        (multiColor || parentPath.isEmpty())
            ? safeName
            : parentPath + QLatin1Char('/') + safeName;
    auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    if (!multiColor) {
      QHttpPart pathPart;
      pathPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                         QStringLiteral("form-data; name=\"path\""));
      pathPart.setBody(parentPath.toUtf8());
      multiPart->append(pathPart);
    }
    QHttpPart filePart;
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QStringLiteral("form-data; name=\"file\"; filename=\"%1\"")
                           .arg(safeName));
    filePart.setBodyDevice(sourceFile);
    sourceFile->setParent(multiPart);
    multiPart->append(filePart);

    // on_complete (:175-184): the StartPrint action rides the WebSocket
    // chain, not the upload request.
    requestPostMultiPartWithReply(
        nam,
        QUrl(makeHostUrl(m_config.url,
                         QStringLiteral("upload/") + lanUrlEncode(safeName))),
        multiPart, handle, callbacks,
        [this, req, handle, session, remotePath](unsigned /*status*/,
                                                 const QByteArray & /*body*/) {
          if (session->isSettled())
            return;
          if (handle->isCancelled()) {
            session->fireCancelled();
            return;
          }
          if ((req.postAction & PostActionStartPrint) == 0) {
            session->fireFinished();
            return;
          }
          startPrintViaWebSocket(remotePath, handle, session);
        });
  });
  return handle;
}

// ── MKS ────────────────────────────────────────────────────────────────────

namespace
{

// The async Qt answer to Utils/TCPConsole (TCPConsole.hpp set_defaults:
// newline "\n", done string "ok", connect timeout 5s, write/read timeouts
// 10s): send each command, wait for a line equal to "ok" (case-insensitive,
// trimmed, TCPConsole.cpp handle_read :114-137), then the next command.
class MksTcpConsole final : public QObject
{
public:
  MksTcpConsole(const QString &host, const QString &port,
                const QStringList &commands,
                const std::function<void(bool, const QString &)> &onDone)
      : m_commands(commands)
      , m_onDone(onDone)
  {
    m_socket = new QTcpSocket(this);
    m_deadline = new QTimer(this);
    m_deadline->setSingleShot(true);
    connect(m_deadline, &QTimer::timeout, this, [this] {
      finish(false, QStringLiteral("connection timed out"));
    });
    connect(m_socket, &QTcpSocket::connected, this, [this] {
      // The per-command read deadline (m_read_timeout, 10s).
      m_deadline->start(kCommandTimeoutMs);
      transmitNext();
    });
    connect(m_socket, &QTcpSocket::errorOccurred, this,
            [this](QAbstractSocket::SocketError error) {
              if (error == QAbstractSocket::RemoteHostClosedError
                  && m_queueDone)
                return;
              finish(false, m_socket->errorString());
            });
    connect(m_socket, &QTcpSocket::readyRead, this, [this] {
      // Each waiting line gets its own read deadline (TCPConsole wait
      // deadline :126 set_deadline_in(m_read_timeout)).
      m_deadline->start(kCommandTimeoutMs);
      m_buffer += m_socket->readAll();
      consumeLines();
    });
    m_deadline->start(kConnectTimeoutMs);
    m_socket->connectToHost(host, port.toUShort());
  }

private:
  void transmitNext()
  {
    if (m_sessionSettled)
      return;
    if (m_index >= m_commands.size()) {
      m_queueDone = true;
      finish(true, QString());
      return;
    }
    const QByteArray line = m_commands.at(m_index++).toUtf8() + '\n';
    m_buffer.clear();
    m_socket->write(line);
  }

  void consumeLines()
  {
    if (m_sessionSettled)
      return;
    int newline;
    while ((newline = m_buffer.indexOf('\n')) >= 0) {
      const QByteArray lineBytes = m_buffer.left(newline);
      m_buffer.remove(0, newline + 1);
      const QString line = QString::fromUtf8(lineBytes).trimmed().toLower();
      if (line == QLatin1String("ok")) {
        transmitNext();
        return;
      }
      // Any other line keeps the console waiting (TCPConsole.cpp
      // wait_next_line :126-128 -- firmware status lines precede the ok).
    }
  }

  void finish(bool ok, const QString &error)
  {
    if (m_sessionSettled)
      return;
    m_sessionSettled = true;
    m_socket->abort();
    m_onDone(ok, error);
    deleteLater();
  }

  static constexpr int kConnectTimeoutMs = 5000;  // m_connect_timeout
  static constexpr int kCommandTimeoutMs = 10000; // m_write/read_timeout

  QTcpSocket *m_socket = nullptr;
  QTimer *m_deadline = nullptr;
  QByteArray m_buffer;
  QStringList m_commands;
  int m_index = 0;
  bool m_queueDone = false;
  bool m_sessionSettled = false;
  std::function<void(bool, const QString &)> m_onDone;
};

} // namespace

void MksHostClient::applyAuth(QNetworkRequest *, QSslConfiguration *) const {}

void MksHostClient::runConsoleCommands(
    const QStringList &commands,
    const std::function<void(bool, const QString &)> &onDone) const
{
  // TCPConsole(m_host, m_console_port) (:41 / :127): the bare host and the
  // hardcoded console port.
  new MksTcpConsole(lanBareHost(m_config.url), consolePort(), commands, onDone);
}

void MksHostClient::runTest(QNetworkAccessManager * /*nam*/,
                            PrintHostUploadHandle * /*handle*/,
                            std::function<void(const PrintHostTestOutcome &)> onDone) const
{
  // test (:39-50): the M105 probe over the telnet-like console; no HTTP.
  runConsoleCommands({ QStringLiteral("M105") },
                     [onDone](bool ok, const QString &error) {
                       if (onDone)
                         onDone({ok, ok ? mksTestOkMessage()
                                        : mksTestFailedMessage(error)});
                     });
}

PrintHostUploadHandle *MksHostClient::upload(QNetworkAccessManager *nam,
                                             const PrintHostUploadRequest &req,
                                             const PrintHostUploadCallbacks &callbacks) const
{
  auto *handle = new PrintHostUploadHandle();
  const auto session = std::make_shared<PrintHostUploadSession>(handle, callbacks);
  // upload (:64-111): NO pre-test -- MKS goes straight to the HTTP POST.
  if (req.sourcePath.isEmpty()) {
    session->fireError(QObject::tr("Upload source file is missing."));
    return handle;
  }
  auto *sourceFile = new QFile(req.sourcePath);
  if (!sourceFile->open(QIODevice::ReadOnly)) {
    const QString path = req.sourcePath;
    delete sourceFile;
    session->fireError(QObject::tr("Cannot open source file: %1").arg(path));
    return handle;
  }
  const QString targetPath =
      req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath;

  // get_upload_url (:113-118): http://<host>/upload?X-Filename=<url-encoded
  // target path>; the file content rides as the raw body (:76).
  const QUrl url(makeHostUrl(m_config.url,
                             QStringLiteral("upload?X-Filename=")
                                 + lanUrlEncode(targetPath)));

  requestSendBody(nam, url, PrintHostBodyVerb::Post, sourceFile, {}, handle,
                  callbacks,
                  [](unsigned /*status*/, const QByteArray &body) {
                    // on_complete (:81-86): the body err code gate; a
                    // non-zero err is the bare "Unknown error occurred".
                    return printHostErrCodeFromBody(body) != 0 ? unknownErrorMessage()
                                                               : QString();
                  },
                  [this, req, handle, session, targetPath](unsigned /*status*/,
                                                           const QByteArray & /*body*/) {
                    if (session->isSettled())
                      return;
                    if (handle->isCancelled()) {
                      session->fireCancelled();
                      return;
                    }
                    if ((req.postAction & PostActionStartPrint) == 0) {
                      session->fireFinished();
                      return;
                    }
                    // start_print (:120-139): the firmware ignores gcode
                    // commands right after the upload, so the upstream
                    // sleeps 1500 ms on the calling thread -- the Qt port
                    // waits asynchronously (the core rule forbids blocking
                    // the main thread), then M23 <path> + M24. The console
                    // endpoint values resolve now so the pending timer
                    // touches no client member.
                    const QString consoleHost = lanBareHost(m_config.url);
                    const QString consolePortValue = consolePort();
                    QTimer::singleShot(1500, nullptr,
                                       [handle, session, consoleHost, consolePortValue,
                                        targetPath]() {
                                         if (session->isSettled())
                                           return;
                                         if (handle->isCancelled()) {
                                           session->fireCancelled();
                                           return;
                                         }
                                         new MksTcpConsole(
                                             consoleHost, consolePortValue,
                                             { QStringLiteral("M23 ") + targetPath,
                                               QStringLiteral("M24") },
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

// ── ESP3D ──────────────────────────────────────────────────────────────────

void Esp3dHostClient::applyAuth(QNetworkRequest *request, QSslConfiguration *) const
{
  // ESP3D upload (:66) sets Connection: keep-alive.
  if (request)
    request->setRawHeader("Connection", "keep-alive");
}

QUrl Esp3dHostClient::commandUrl(const QString &value) const
{
  // format_command (:164-167): http://<host>/command?plain=<url-encoded
  // value>; the query rides the URL string like the upstream format.
  return QUrl(makeHostUrl(m_config.url,
                          QStringLiteral("command?plain=") + lanUrlEncode(value)));
}

QString Esp3dHostClient::shortName(const QString &filename)
{
  // get_short_name (:145-162): the 8.3 filename ESP3D requires.
  const QFileInfo info(filename);
  QString stem = info.completeBaseName().left(8);
  QString extension = info.suffix().left(3);
  if (extension.isEmpty())
    return stem;
  return stem + QLatin1Char('.') + extension;
}

void Esp3dHostClient::runTest(QNetworkAccessManager *nam,
                              PrintHostUploadHandle *handle,
                              std::function<void(const PrintHostTestOutcome &)> onDone) const
{
  // test (:35-51): GET /command?plain=M105; ANY completed HTTP answer is a
  // success (:40-44), failures carry format_error (:45-49).
  requestGet(nam, commandUrl(QStringLiteral("M105")),
             [onDone](bool ok, unsigned /*status*/, const QByteArray & /*body*/,
                      const QString &error) {
               if (onDone)
                 onDone({ok, ok ? esp3dTestOkMessage()
                                : esp3dTestFailedMessage(error)});
             },
             handle);
}

PrintHostUploadHandle *Esp3dHostClient::upload(QNetworkAccessManager *nam,
                                               const PrintHostUploadRequest &req,
                                               const PrintHostUploadCallbacks &callbacks) const
{
  auto *handle = new PrintHostUploadHandle();
  const auto session = std::make_shared<PrintHostUploadSession>(handle, callbacks);
  // upload (:60-100): no pre-test; the file rides the 8.3 short name.
  if (req.sourcePath.isEmpty()) {
    session->fireError(QObject::tr("Upload source file is missing."));
    return handle;
  }
  auto *sourceFile = new QFile(req.sourcePath);
  if (!sourceFile->open(QIODevice::ReadOnly)) {
    const QString path = req.sourcePath;
    delete sourceFile;
    session->fireError(QObject::tr("Cannot open source file: %1").arg(path));
    return handle;
  }
  const QString targetName =
      QFileInfo(req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath).fileName();
  const QString name = shortName(targetName);

  auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
  QHttpPart filePart;
  filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                     QStringLiteral("form-data; name=\"file\"; filename=\"%1\"")
                         .arg(name));
  filePart.setBodyDevice(sourceFile);
  sourceFile->setParent(multiPart);
  multiPart->append(filePart);

  // upload (:65-67): POST /upload_serial with the keep-alive header.
  requestPostMultiPartWithReply(
      nam, QUrl(makeHostUrl(m_config.url, QStringLiteral("upload_serial"))),
      multiPart, handle, callbacks,
      [this, nam, req, handle, session, name](unsigned /*status*/,
                                              const QByteArray & /*body*/) {
        if (session->isSettled())
          return;
        if (handle->isCancelled()) {
          session->fireCancelled();
          return;
        }
        if ((req.postAction & PostActionStartPrint) == 0) {
          session->fireFinished();
          return;
        }
        // start_print (:102-142): the firmware is busy with the SD
        // transfer after the upload, so the upstream sleeps 1500 ms -- the
        // Qt port waits asynchronously -- then M23 <short name> and M24,
        // each via GET /command?plain=... .
        QTimer::singleShot(1500, nullptr, [this, nam, handle, session, name] {
          if (session->isSettled())
            return;
          if (handle->isCancelled()) {
            session->fireCancelled();
            return;
          }
          requestGet(nam, commandUrl(QStringLiteral("M23 ") + name),
                     [this, nam, handle, session](bool ok, unsigned /*status*/,
                                                  const QByteArray & /*body*/,
                                                  const QString &error) {
                       if (session->isSettled())
                         return;
                       if (handle->isCancelled()) {
                         session->fireCancelled();
                         return;
                       }
                       if (!ok) {
                         // (:117-121): the M23 failure carries the raw
                         // transport text, not a format_error body.
                         session->fireError(error);
                         return;
                       }
                       requestGet(nam, commandUrl(QStringLiteral("M24")),
                                  [session](bool m24ok, unsigned /*status*/,
                                            const QByteArray & /*body*/,
                                            const QString &m24Error) {
                                    // (:127-138) the M24 answer decides.
                                    if (m24ok)
                                      session->fireFinished();
                                    else
                                      session->fireError(m24Error);
                                  },
                                  /*handle=*/nullptr);
                     },
                     /*handle=*/nullptr);
        });
      });
  return handle;
}

// ── FlashAir ───────────────────────────────────────────────────────────────

void FlashAirHostClient::applyAuth(QNetworkRequest *, QSslConfiguration *) const {}

void FlashAirHostClient::runTest(QNetworkAccessManager *nam,
                                 PrintHostUploadHandle *handle,
                                 std::function<void(const PrintHostTestOutcome &)> onDone) const
{
  // test (:33-62): GET command.cgi?op=118; the body must START with "1"
  // (:54), anything else is the upload-disabled failure (:55-57).
  const QUrl url(
      QUrl(makeHostUrl(m_config.url, QStringLiteral("command.cgi?op=118"))));
  requestGet(nam, url,
             [onDone](bool ok, unsigned /*status*/, const QByteArray &body,
                      const QString &error) {
               if (!ok) {
                 if (onDone)
                   onDone({false, flashAirTestFailedMessage(error)});
                 return;
               }
               const QString text = QString::fromUtf8(body);
               if (!text.startsWith(QLatin1Char('1'))) {
                 if (onDone)
                   onDone({false, flashAirTestFailedMessage(
                                       flashAirUploadDisabledMessage())});
                 return;
               }
               if (onDone)
                 onDone({true, flashAirTestOkMessage()});
             },
             handle);
}

PrintHostUploadHandle *FlashAirHostClient::upload(QNetworkAccessManager *nam,
                                                  const PrintHostUploadRequest &req,
                                                  const PrintHostUploadCallbacks &callbacks) const
{
  auto *handle = new PrintHostUploadHandle();
  const auto session = std::make_shared<PrintHostUploadSession>(handle, callbacks);
  const QString targetName =
      QFileInfo(req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath).fileName();

  // timestamp_str (:178-191): the packed FAT time, printed "%#x" (lowercase
  // hex with the 0x prefix).
  const QDateTime now = QDateTime::currentDateTime();
  const qint64 yearsSince1980 = qMax<qint64>(0, now.date().year() - 1980);
  const unsigned long fatTime =
      (static_cast<unsigned long>(yearsSince1980) << 25)
      | (static_cast<unsigned long>(now.date().month()) << 21)
      | (static_cast<unsigned long>(now.date().day()) << 16)
      | (static_cast<unsigned long>(now.time().hour()) << 11)
      | (static_cast<unsigned long>(now.time().minute()) << 5)
      | static_cast<unsigned long>(now.time().second() >> 1);
  const QString fatTimeHex =
      QStringLiteral("0x") + QString::number(fatTime, 16);

  // strDest (:91-95): the upload dir with a guaranteed leading slash (root
  // uploads land at "/" -- a bare filename's parent is the root).
  QString strDest = lanParentPath(req.uploadPath);
  if (!strDest.startsWith(QLatin1Char('/')))
    strDest.prepend(QLatin1Char('/'));

  // The three-stage chain (:108-173): WRITEPROTECT+FTIME prepare, UPDIR dir
  // select, then the multipart upload -- every completed answer must carry
  // "SUCCESS" (:117 / :138 / :154), a missing one is the bare "Unknown
  // error occurred".
  const auto checkSuccess = [](const QByteArray &body) {
    return QString::fromUtf8(body).contains(QLatin1String("SUCCESS"),
                                            Qt::CaseInsensitive)
               ? QString()
               : unknownErrorMessage();
  };

  // Stage 1: the pre-test (:84-87 -- FlashAir's own test gates the upload).
  runTest(nam, handle,
          [this, nam, req, handle, callbacks, session, targetName, strDest,
           fatTimeHex, checkSuccess](const PrintHostTestOutcome &outcome) {
            if (session->isSettled())
              return;
            if (handle->isCancelled()) {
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

            const QUrl prepareUrl(QUrl(
                makeHostUrl(m_config.url,
                            QStringLiteral("upload.cgi?WRITEPROTECT=ON&FTIME=")
                                + fatTimeHex)));
            requestGet(nam, prepareUrl,
                       [this, nam, req, handle, callbacks, session, targetName,
                        strDest, checkSuccess](bool ok, unsigned /*status*/,
                                               const QByteArray &body,
                                               const QString &error) {
                         if (session->isSettled())
                           return;
                         if (handle->isCancelled()) {
                           session->fireCancelled();
                           return;
                         }
                         // (:110-124) transport failure -> format_error; a
                         // completed answer without SUCCESS -> the bare
                         // unknown-error text.
                         if (!ok) {
                           session->fireError(error);
                           return;
                         }
                         const QString failed = checkSuccess(body);
                         if (!failed.isEmpty()) {
                           session->fireError(failed);
                           return;
                         }
                         // Stage 2: the dir select (:130-144); encode each
                         // path segment while preserving leading/inner slashes.
                         QString encodedDest;
                         const QStringList segments =
                             strDest.split(QLatin1Char('/'), Qt::KeepEmptyParts);
                         for (int i = 0; i < segments.size(); ++i) {
                           if (i > 0)
                             encodedDest += QLatin1Char('/');
                           if (!segments.at(i).isEmpty())
                             encodedDest += lanUrlEncode(segments.at(i));
                         }
                         const QUrl dirUrl(QUrl(
                             makeHostUrl(m_config.url,
                                         QStringLiteral("upload.cgi?UPDIR=") + encodedDest)));
                         requestGet(nam, dirUrl,
                                    [this, nam, req, handle, callbacks, session,
                                     targetName, checkSuccess](bool dirOk,
                                                               unsigned /*status*/,
                                                               const QByteArray &dirBody,
                                                               const QString &dirError) {
                                      if (session->isSettled())
                                        return;
                                      if (handle->isCancelled()) {
                                        session->fireCancelled();
                                        return;
                                      }
                                      if (!dirOk) {
                                        session->fireError(dirError);
                                        return;
                                      }
                                      const QString dirFailed = checkSuccess(dirBody);
                                      if (!dirFailed.isEmpty()) {
                                        session->fireError(dirFailed);
                                        return;
                                      }
                                      // Stage 3: the multipart upload
                                      // (:150-159); the SUCCESS-less answer
                                      // surfaces through the continuation.
                                      auto *sourceFile = new QFile(req.sourcePath);
                                      if (!sourceFile->open(QIODevice::ReadOnly)) {
                                        const QString path = req.sourcePath;
                                        delete sourceFile;
                                        session->fireError(
                                            QObject::tr("Cannot open source file: %1")
                                                .arg(path));
                                        return;
                                      }
                                      auto *multiPart =
                                          new QHttpMultiPart(QHttpMultiPart::FormDataType);
                                      QHttpPart filePart;
                                      filePart.setHeader(
                                          QNetworkRequest::ContentDispositionHeader,
                                          QStringLiteral(
                                              "form-data; name=\"file\"; filename=\"%1\"")
                                              .arg(targetName));
                                      filePart.setBodyDevice(sourceFile);
                                      sourceFile->setParent(multiPart);
                                      multiPart->append(filePart);
                                      requestPostMultiPartWithReply(
                                          nam,
                                          QUrl(makeHostUrl(m_config.url,
                                                           QStringLiteral("upload.cgi"))),
                                          multiPart, handle, callbacks,
                                          [session, checkSuccess](unsigned /*status*/,
                                                                  const QByteArray &body) {
                                            if (session->isSettled())
                                              return;
                                            const QString failed = checkSuccess(body);
                                            if (!failed.isEmpty())
                                              session->fireError(failed);
                                            else
                                              session->fireFinished();
                                          });
                                    },
                                    handle);
                       },
                       handle);
          });
  return handle;
}

} // namespace OWzx
