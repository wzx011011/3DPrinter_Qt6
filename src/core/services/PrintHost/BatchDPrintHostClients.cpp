// 5.2 Print Host batch D: the UltiMaker / Flashforge / ElegooLink /
// SimplyPrint / 3DPrinterOS client implementations, closing the 17/17
// upstream host parity. Every branch cites the pinned upstream <Host>.cpp
// line it mirrors.
#include "core/services/PrintHost/BatchDPrintHostClients.h"

#include <QAuthenticator>
#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <QHttpMultiPart>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QSslConfiguration>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>
#include <QUuid>
#include <QtWebSockets/QWebSocket>

namespace OWzx
{
namespace
{

// Http::url_encode (curl_easy_escape semantics), the batch-C helper.
QString batchDUrlEncode(const QString &value)
{
  return QString::fromLatin1(QUrl::toPercentEncoding(value.toUtf8()));
}

// The bare console/websocket host (the batch-C lanBareHost answer to the
// upstream raw-print_host TCPConsole / websocket resolver).
QString batchDBareHost(const QString &hostUrl)
{
  const QUrl url = QUrl(hostUrl.trimmed());
  if (!url.host().isEmpty())
    return url.host();
  return hostUrl.trimmed();
}

// Http::get_host_header_value (ElegooLink.cpp:363 / :825): the Host header
// value of the configured URL -- the host with an explicit port kept.
QString batchDHostHeaderValue(const QString &hostUrl)
{
  const QUrl url = QUrl(hostUrl.trimmed());
  if (url.host().isEmpty())
    return hostUrl.trimmed();
  QString value = url.host();
  if (url.port() != -1)
    value += QLatin1Char(':') + QString::number(url.port());
  return value;
}

// (:84 / MKS.cpp:84 / Duet.cpp:85) the shared on_complete failure text.
QString batchDUnknownErrorMessage()
{
  return QObject::tr("Unknown error occurred");
}

// The Qt answer to http.auth_digest (Ultimaker.cpp:123 / the PrusaLink
// digest branch): Qt computes the RFC2617 response when the NAM raises
// authenticationRequired and the credentials ride the handed
// QAuthenticator. Scope credentials strictly to the target origin (scheme,
// host, effective port) so a shared NAM never leaks credentials to other
// hosts.
void connectBatchDDigestAuth(QNetworkAccessManager *nam, QObject *context,
                             const QUrl &targetUrl,
                             const QString &user, const QString &password)
{
  const QString targetScheme = targetUrl.scheme().toLower();
  const QString targetHost = targetUrl.host().toLower();
  const int targetPort = targetUrl.port(targetScheme == QLatin1String("https") ? 443 : 80);
  QObject::connect(nam, &QNetworkAccessManager::authenticationRequired, context,
                   [targetScheme, targetHost, targetPort, user, password](
                       QNetworkReply *reply, QAuthenticator *authenticator) {
                     if (!reply)
                       return;
                     const QUrl replyUrl = reply->url();
                     const QString replyScheme = replyUrl.scheme().toLower();
                     const int replyPort =
                         replyUrl.port(replyScheme == QLatin1String("https") ? 443 : 80);
                     if (replyScheme != targetScheme
                         || replyUrl.host().compare(targetHost, Qt::CaseInsensitive) != 0
                         || replyPort != targetPort) {
                       return;
                     }
                     authenticator->setUser(user);
                     authenticator->setPassword(password);
                   });
}

// bbl_calc_md5 (ElegooLink.cpp:815 / :978): the streaming MD5 over the
// source file, lowercase hex.
QString batchDFileMd5(const QString &path, bool *ok)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    if (ok)
      *ok = false;
    return QString();
  }
  QCryptographicHash hash(QCryptographicHash::Md5);
  while (!file.atEnd())
    hash.addData(file.read(65536));
  if (ok)
    *ok = true;
  return QString::fromLatin1(hash.result().toHex());
}

// A generic async GET with extra raw headers (the shared requestGet carries
// no header parameter; the CC2 probe and the SimplyPrint TokenInfo call
// ride this). Same outcome split as requestGet.
void batchDGet(QNetworkAccessManager *nam, const QUrl &url,
               const QList<std::pair<QByteArray, QByteArray>> &headers,
               const std::function<void(bool ok, unsigned status,
                                        const QByteArray &body,
                                        const QString &error)> &onDone)
{
  if (nam == nullptr || !onDone)
    return;
  QNetworkRequest request(url);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::NoLessSafeRedirectPolicy);
  request.setTransferTimeout(30000);
  for (const auto &header : headers)
    request.setRawHeader(header.first, header.second);
  QNetworkReply *reply = nam->get(request);
  QObject::connect(reply, &QNetworkReply::finished, reply, [reply, onDone] {
    reply->deleteLater();
    const QVariant statusAttr = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
    const unsigned status = statusAttr.isValid() ? unsigned(statusAttr.toUInt()) : 0u;
    const QByteArray body = reply->readAll();
    if (status >= 400) {
      onDone(false, status, body,
             formatPrintHostError(status, QString::fromUtf8(body), reply->error(),
                                  reply->errorString()));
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

// A generic async raw-body POST (the Flashforge /detail JSON probe, the
// UltiMaker dsf machine/code start, the 3DPrinterOS send_form). Same
// outcome split as batchDGet.
void batchDPost(QNetworkAccessManager *nam, const QUrl &url,
                const QByteArray &contentType, const QByteArray &body,
                const std::function<void(bool ok, unsigned status,
                                         const QByteArray &body,
                                         const QString &error)> &onDone)
{
  if (nam == nullptr || !onDone)
    return;
  QNetworkRequest request(url);
  request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                       QNetworkRequest::NoLessSafeRedirectPolicy);
  request.setTransferTimeout(30000);
  request.setHeader(QNetworkRequest::ContentTypeHeader,
                    contentType.isEmpty() ? QByteArrayLiteral("application/x-www-form-urlencoded") : contentType);
  auto *device = new QBuffer();
  device->setData(body);
  device->open(QIODevice::ReadOnly);
  QNetworkReply *reply = nam->post(request, device);
  device->setParent(reply); // the reply deletes the body device
  QObject::connect(reply, &QNetworkReply::finished, reply, [reply, onDone] {
    reply->deleteLater();
    const QVariant statusAttr = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
    const unsigned status = statusAttr.isValid() ? unsigned(statusAttr.toUInt()) : 0u;
    const QByteArray replyBody = reply->readAll();
    if (status >= 400) {
      onDone(false, status, replyBody,
             formatPrintHostError(status, QString::fromUtf8(replyBody), reply->error(),
                                  reply->errorString()));
      return;
    }
    if (status == 0 && reply->error() != QNetworkReply::NoError) {
      onDone(false, 0, replyBody,
             formatPrintHostError(0, QString(), reply->error(), reply->errorString()));
      return;
    }
    onDone(true, status, replyBody, QString());
  });
}

// try_parse_json_int (Flashforge.cpp:135-165): int / bool / numeric string,
// read leniently because firmware sends numbers as strings.
bool batchDJsonInt(const QJsonValue &value, int *out)
{
  if (value.isDouble()) {
    *out = int(value.toDouble());
    return true;
  }
  if (value.isBool()) {
    *out = value.toBool() ? 1 : 0;
    return true;
  }
  if (value.isString()) {
    bool parsed = false;
    const int converted = value.toString().trimmed().toInt(&parsed);
    if (parsed) {
      *out = converted;
      return true;
    }
  }
  return false;
}

// validate_local_api_response (Flashforge.cpp:167-199): a JSON object whose
// "code"/"err" field is absent or zero. A non-zero code formats through the
// dedicated error text with the message/msg field.
bool batchDValidateFlashforgeBody(const QByteArray &body, QString *error)
{
  const QJsonDocument doc = QJsonDocument::fromJson(body);
  if (!doc.isObject()) {
    if (error)
      *error = QObject::tr("Flashforge returned an invalid JSON response.");
    return false;
  }
  const QJsonObject root = doc.object();
  int resultCode = 0;
  bool hasCode = false;
  if (root.contains(QLatin1String("code")))
    hasCode = batchDJsonInt(root.value(QLatin1String("code")), &resultCode);
  if (!hasCode && root.contains(QLatin1String("err")))
    hasCode = batchDJsonInt(root.value(QLatin1String("err")), &resultCode);
  if (hasCode && resultCode != 0) {
    QString message = root.value(QLatin1String("message")).toString();
    if (message.isEmpty())
      message = root.value(QLatin1String("msg")).toString();
    if (message.isEmpty())
      message = QObject::tr("Request failed");
    if (error)
      *error =
          QObject::tr("Flashforge local API error %1: %2").arg(resultCode).arg(message);
    return false;
  }
  return true;
}

// sanitize_flashforge_filename (Flashforge.cpp:201-220): the basename with
// every character outside the FlashPrint-accepted set replaced by '_'. The
// local-API mode additionally accepts every printable char except
// <>[]:/\|?*".
QString batchDSanitizeFlashforgeName(const QString &filename,
                                     const QString &fallbackExtension, bool localApi)
{
  QString basename = QFileInfo(filename).fileName();
  if (basename.isEmpty()) {
    basename = QStringLiteral("print");
    if (!fallbackExtension.isEmpty())
      basename += fallbackExtension;
  }
  const QString forbidden = QStringLiteral("<>[]:/\\|?*\"");
  for (QChar &ch : basename) {
    const bool asciiAlnum = (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z')
        || (ch >= 'a' && ch <= 'z');
    const bool localAllowed = localApi && ch.unicode() >= 0x20 && !forbidden.contains(ch);
    if (!asciiAlnum && !localAllowed && ch != '.' && ch != '_' && ch != '-')
      ch = QLatin1Char('_');
  }
  return basename;
}

// The telnet-like TCPConsole (TCPConsole.hpp set_defaults: newline "\n",
// done string "ok", connect timeout 5s, write/read timeouts 10s), shared by
// the Flashforge serial branch. The Flashforge command texts carry their
// own "\r\n" (SerialMessage controlCommand :60-68), so the newline is
// appended like upstream transmit_next_command does (TCPConsole.cpp:45-49).
// Command entries wait for the "ok" line, Data entries stream straight on
// (handle_write :125-131), and a per-entry pre-send delay stands in for the
// upstream set_tcp_queue_delay pause (Flashforge.cpp:491).
class FlashforgeTcpConsole final : public QObject
{
public:
  struct Entry
  {
    QByteArray payload;
    bool waitForOk = true;
    bool appendNewline = true;
    int delayMs = 0;
  };

  FlashforgeTcpConsole(const QString &host, const QString &port,
                       const QVector<Entry> &entries,
                       const std::function<void(bool, const QString &)> &onDone)
      : m_entries(entries)
      , m_onDone(onDone)
  {
    m_socket = new QTcpSocket(this);
    m_deadline = new QTimer(this);
    m_deadline->setSingleShot(true);
    connect(m_deadline, &QTimer::timeout, this, [this] {
      finish(false, QStringLiteral("connection timed out"));
    });
    connect(m_socket, &QTcpSocket::connected, this, [this] {
      m_deadline->start(kCommandTimeoutMs);
      transmitNext();
    });
    connect(m_socket, &QTcpSocket::errorOccurred, this,
            [this](QAbstractSocket::SocketError error) {
              if (error == QAbstractSocket::RemoteHostClosedError && m_queueDone)
                return;
              finish(false, m_socket->errorString());
            });
    connect(m_socket, &QTcpSocket::readyRead, this, [this] {
      // Each waiting line gets its own read deadline.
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
    if (m_settled)
      return;
    if (m_index >= m_entries.size()) {
      m_queueDone = true;
      finish(true, QString());
      return;
    }
    const Entry entry = m_entries.at(m_index++);
    if (entry.delayMs > 0) {
      m_deadline->start(kCommandTimeoutMs + entry.delayMs);
      QTimer::singleShot(entry.delayMs, this, [this, entry] {
        if (m_settled)
          return;
        transmitEntry(entry);
      });
      return;
    }
    transmitEntry(entry);
  }

  void transmitEntry(const Entry &entry)
  {
    if (m_settled)
      return;
    m_waitingForOk = entry.waitForOk;
    m_buffer.clear();
    if (entry.appendNewline)
      m_socket->write(entry.payload + '\n');
    else
      m_socket->write(entry.payload);
    if (!entry.waitForOk) {
      // Data entries do not wait for the done line (TCPConsole.cpp:128-130).
      transmitNext();
      return;
    }
  }

  void consumeLines()
  {
    if (m_settled || !m_waitingForOk)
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
      // Firmware status lines precede the ok (TCPConsole.cpp:102-107).
    }
  }

  void finish(bool ok, const QString &error)
  {
    if (m_settled)
      return;
    m_settled = true;
    m_socket->abort();
    m_onDone(ok, error);
    deleteLater();
  }

  static constexpr int kConnectTimeoutMs = 5000;  // m_connect_timeout
  static constexpr int kCommandTimeoutMs = 10000; // m_write/read_timeout

  QTcpSocket *m_socket = nullptr;
  QTimer *m_deadline = nullptr;
  QByteArray m_buffer;
  QVector<Entry> m_entries;
  int m_index = 0;
  bool m_waitingForOk = false;
  bool m_queueDone = false;
  bool m_settled = false;
  std::function<void(bool, const QString &)> m_onDone;
};

} // namespace

// ── UltiMaker ──────────────────────────────────────────────────────────────

namespace
{

// get_test_ok_msg (:105-108) / get_test_failed_msg (:110-115).
QString ultiMakerTestOkMessage()
{
  return QObject::tr("Connection to UltiMaker works correctly.");
}
QString ultiMakerTestFailedMessage(const QString &msg)
{
  return QObject::tr("Could not connect to UltiMaker: %1").arg(msg);
}
// The test_auth texts (:333 / :341 / :346).
QString ultiMakerWaitingMessage()
{
  return QObject::tr("Authentication credentials are waiting for approval. "
                     "Please approve access via the dialog box on the "
                     "printer's screen.");
}
QString ultiMakerInvalidCredentialsMessage()
{
  return QObject::tr("Invalid authentication credentials");
}
QString ultiMakerNoCredentialsMessage()
{
  return QObject::tr("Error: No authentication credentials found!");
}
// The dedicated connect-failure texts (:549 / :552, shared with Duet).
QString ultiMakerWrongPasswordMessage()
{
  return QObject::tr("Wrong password");
}
QString ultiMakerNoResourcesMessage()
{
  return QObject::tr("Could not get resources to create a new connection");
}

} // namespace

void UltiMakerHostClient::applyAuth(QNetworkRequest *, QSslConfiguration *) const
{
  // set_auth (:120-124) is the digest handshake over the NAM signal; the
  // request itself never carries the credentials.
}

QObject *UltiMakerHostClient::wireDigestAuth(QNetworkAccessManager *nam,
                                             PrintHostUploadHandle *handle) const
{
  if (m_config.user.isEmpty())
    return nullptr;
  auto *authContext = new QObject(nam);
  const QUrl targetUrl(makeHostUrl(m_config.url, QString()));
  connectBatchDDigestAuth(nam, authContext, targetUrl, m_config.user, m_config.password);
  if (handle) {
    // The upload session ends when the handle dies: retire early.
    QObject::connect(handle, &QObject::destroyed, authContext,
                     [authContext] { authContext->deleteLater(); });
  }
  return authContext;
}

void UltiMakerHostClient::runAuthChain(
    QNetworkAccessManager *nam,
    const std::function<void(bool, const QString &)> &onDone) const
{
  // test_auth (:315-349): no credentials -> the bare error; otherwise the
  // auth/check poll decides waiting/invalid, and "authorized" is confirmed
  // by the auth/verify answer ("\"ok\"" prefix or the ok message object).
  if (m_config.user.isEmpty() || m_config.password.isEmpty()) {
    // has_auth_creds (:127-130).
    onDone(false, ultiMakerNoCredentialsMessage());
    return;
  }
  const QUrl checkUrl(QUrl(makeHostUrl(
      m_config.url, QStringLiteral("api/v1/auth/check/") + m_config.user)));
  requestGet(nam, checkUrl,
             [this, nam, onDone](bool ok, unsigned /*status*/, const QByteArray &body,
                                 const QString &error) {
               if (!ok) {
                 // auth_status on_error (:195-198): the transport text
                 // carries; a completed answer keeps the invalid verdict.
                 onDone(false, error.isEmpty() ? ultiMakerInvalidCredentialsMessage()
                                               : error);
                 return;
               }
               const QString text = QString::fromUtf8(body);
               if (text == QStringLiteral("{\"message\": \"unknown\"}")) {
                 // auth_status "waiting" -> the approval prompt (:331-334).
                 onDone(false, ultiMakerWaitingMessage());
                 return;
               }
               if (text != QStringLiteral("{\"message\": \"authorized\"}")) {
                 onDone(false, ultiMakerInvalidCredentialsMessage());
                 return;
               }
               // is_authorized (:133-178).
               const QUrl verifyUrl(
                   QUrl(makeHostUrl(m_config.url, QStringLiteral("api/v1/auth/verify"))));
               requestGet(nam, verifyUrl,
                          [onDone](bool verifyOk, unsigned /*status*/,
                                   const QByteArray &verifyBody,
                                   const QString &verifyError) {
                            if (!verifyOk) {
                              onDone(false, verifyError);
                              return;
                            }
                            const QString verifyText = QString::fromUtf8(verifyBody);
                            const bool authorized =
                                verifyText.startsWith(QLatin1String("\"ok\""))
                                || verifyText == QLatin1String("{\"message\": \"ok\"}");
                            onDone(authorized,
                                   authorized ? QString()
                                              : ultiMakerInvalidCredentialsMessage());
                          },
                          /*handle=*/nullptr);
             },
             /*handle=*/nullptr);
}

void UltiMakerHostClient::runTest(QNetworkAccessManager *nam,
                                  PrintHostUploadHandle *handle,
                                  std::function<void(const PrintHostTestOutcome &)> onDone) const
{
  QPointer<QObject> testAuthContext = handle ? nullptr : wireDigestAuth(nam, handle);
  if (handle)
    wireDigestAuth(nam, handle);
  // test (:53-102): GET api/v1/system/variant; the body must be the quoted
  // "Ultimaker 3*" variant or the exact S5 string (:84). The auth chain
  // runs regardless, and its verdict wins the message (upstream overwrites
  // msg when test_auth fails, :98-99).
  const QUrl url(QUrl(makeHostUrl(m_config.url, QStringLiteral("api/v1/system/variant"))));
  requestGet(nam, url,
             [this, nam, onDone, testAuthContext](bool ok, unsigned /*status*/,
                                                  const QByteArray &body,
                                                  const QString &error) {
               QString variantError;
               if (!ok) {
                 variantError = error;
               } else {
                 const QString text = QString::fromUtf8(body);
                 const bool valid = text.startsWith(QLatin1String("\"Ultimaker 3"))
                     || text == QLatin1String("\"Ultimaker S5\"");
                 if (!valid)
                   variantError = QString::fromUtf8(body);
               }
               runAuthChain(nam,
                            [onDone, variantError, testAuthContext](
                                bool authOk, const QString &authError) {
                              if (testAuthContext)
                                testAuthContext->deleteLater();
                              if (!authOk) {
                                if (onDone)
                                  onDone({false, ultiMakerTestFailedMessage(authError)});
                                return;
                              }
                              if (!variantError.isEmpty()) {
                                if (onDone)
                                  onDone({false, ultiMakerTestFailedMessage(variantError)});
                                return;
                              }
                              if (onDone)
                                onDone({true, ultiMakerTestOkMessage()});
                            });
             },
             handle);
}

void UltiMakerHostClient::connectToPrinter(
    QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
    const std::function<void(ConnectionType, const QString &)> &onDone) const
{
  // connect (:516-563): GET api/v1/printer/status with the digest auth; the
  // body err code decides (0 -> rrf, 1 -> wrong password, 2 -> no
  // resources, other -> unknown). A transport or HTTP failure retries the
  // same probe once for the DSF branch (:528-539); its failure is final.
  const QUrl url(QUrl(makeHostUrl(m_config.url, QStringLiteral("api/v1/printer/status"))));
  requestGet(nam, url,
             [this, nam, handle, onDone, url](bool ok, unsigned /*status*/,
                                         const QByteArray &body,
                                         const QString & /*error*/) {
               if (ok) {
                 switch (printHostErrCodeFromBody(body)) {
                 case 0:
                   onDone(ConnectionType::Rrf, QString());
                   return;
                 case 1:
                   onDone(ConnectionType::Error, ultiMakerWrongPasswordMessage());
                   return;
                 case 2:
                   onDone(ConnectionType::Error, ultiMakerNoResourcesMessage());
                   return;
                 default:
                   onDone(ConnectionType::Error, batchDUnknownErrorMessage());
                   return;
                 }
               }
               // The DSF retry probe (:529-539): the same connect URL. A
               // cancel during the aborted first probe skips the retry (the
               // upload continuation routes the cancelled handle).
               if (handle && handle->isCancelled()) {
                 onDone(ConnectionType::Error, QString());
                 return;
               }
               requestGet(nam, url,
                          [onDone](bool dsfOk, unsigned /*status*/,
                                   const QByteArray & /*dsfBody*/,
                                   const QString &dsfError) {
                            if (dsfOk)
                              onDone(ConnectionType::Dsf, QString());
                            else
                              onDone(ConnectionType::Error, dsfError);
                          },
                          handle);
             },
             handle);
}

void UltiMakerHostClient::disconnectFromPrinter(QNetworkAccessManager *nam,
                                                ConnectionType type) const
{
  // disconnect (:565-580): rr_disconnect, rrf only; failures are logged and
  // ignored upstream. The upstream base-url concatenation quirk
  // ("%1%rr_disconnect" against an /api/v1 base) is normalized through
  // makeHostUrl, same as the Duet port.
  if (type != ConnectionType::Rrf)
    return;
  const QUrl url(QUrl(makeHostUrl(m_config.url, QStringLiteral("rr_disconnect"))));
  requestGet(nam, url, [](bool, unsigned, const QByteArray &, const QString &) {},
             /*handle=*/nullptr);
}

void UltiMakerHostClient::startPrint(
    QNetworkAccessManager *nam, const QString &filename, ConnectionType type,
    const std::function<void(bool, const QString &)> &onDone) const
{
  // start_print (:635-664): dsf -> POST machine/code with the M32 body,
  // rrf -> GET rr_gcode with the M32 query. Any completed request is a
  // success (:657-661).
  if (type == ConnectionType::Dsf) {
    batchDPost(nam, QUrl(makeHostUrl(m_config.url, QStringLiteral("machine/code"))),
               QByteArray(),
               QStringLiteral("M32 \"0:/gcodes/%1\"").arg(filename).toUtf8(),
               [onDone](bool ok, unsigned /*status*/, const QByteArray & /*body*/,
                        const QString &error) {
                 if (onDone)
                   onDone(ok, ok ? QString() : error);
               });
    return;
  }
  const QString query = QStringLiteral("rr_gcode?gcode=M32%20%220:/gcodes/")
      + batchDUrlEncode(filename) + QLatin1String("%22");
  requestGet(nam, QUrl(makeHostUrl(m_config.url, query)),
             [onDone](bool ok, unsigned /*status*/, const QByteArray & /*body*/,
                      const QString &error) {
               if (onDone)
                 onDone(ok, ok ? QString() : error);
             },
             /*handle=*/nullptr);
}

PrintHostUploadHandle *UltiMakerHostClient::upload(QNetworkAccessManager *nam,
                                                   const PrintHostUploadRequest &req,
                                                   const PrintHostUploadCallbacks &callbacks) const
{
  auto *handle = new PrintHostUploadHandle();
  const auto session = std::make_shared<PrintHostUploadSession>(handle, callbacks);
  wireDigestAuth(nam, handle);
  const QString targetPath =
      req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath;

  // upload (:447-514): the connect stage, then the rrf print_job POST or
  // the dsf machine-file PUT, the StartPrint post action, and the rrf
  // disconnect (:511).
  connectToPrinter(nam, handle,
                   [this, nam, req, handle, callbacks, session,
                    targetPath](ConnectionType type, const QString &error) {
                     if (session->isSettled())
                       return;
                     if (handle->isCancelled()) {
                       session->fireCancelled();
                       return;
                     }
                     if (type == ConnectionType::Error) {
                       // (:458-463) the raw connect message.
                       session->fireError(error);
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
                       session->fireError(
                           QObject::tr("Cannot open source file: %1").arg(path));
                       return;
                     }
                     const bool dsf = type == ConnectionType::Dsf;
                     const bool wantStart = (req.postAction & PostActionStartPrint) != 0;
                     // The settled-stage continuation: the start-print post
                     // action (:488-494), then the rrf disconnect (:511).
                     const auto afterUpload = [this, nam, handle, session, targetPath,
                                               type, wantStart]() {
                       if (session->isSettled())
                         return;
                       if (handle->isCancelled()) {
                         session->fireCancelled();
                         return;
                       }
                       if (!wantStart) {
                         disconnectFromPrinter(nam, type);
                         session->fireFinished();
                         return;
                       }
                       startPrint(nam, targetPath, type,
                                  [this, nam, handle, session,
                                   type](bool ok, const QString &startError) {
                                    if (session->isSettled())
                                      return;
                                    disconnectFromPrinter(nam, type);
                                    if (handle->isCancelled() && !ok) {
                                      // A cancel during the start stage
                                      // surfaces as the transport failure.
                                      session->fireCancelled();
                                      return;
                                    }
                                    if (ok)
                                      session->fireFinished();
                                    else
                                      session->fireError(startError);
                                  });
                     };

                     if (dsf) {
                       // get_upload_url (:588-591): PUT
                       // machine/file/gcodes/<url-encoded path>; the 201
                       // gate (:483).
                       const QUrl putUrl(QUrl(makeHostUrl(
                           m_config.url,
                           QStringLiteral("machine/file/gcodes/")
                               + batchDUrlEncode(targetPath))));
                       requestSendBody(
                           nam, putUrl, PrintHostBodyVerb::Put, sourceFile, {}, handle,
                           callbacks,
                           [](unsigned status, const QByteArray & /*body*/) {
                             return status == 201 ? QString() : batchDUnknownErrorMessage();
                           },
                           [afterUpload](unsigned /*status*/, const QByteArray & /*body*/) {
                             afterUpload();
                           });
                       return;
                     }

                     // get_upload_url (:593): POST api/v1/print_job with
                     // the jobname field and the file part (:476-477); the
                     // body err code gate (:483).
                     auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
                     QHttpPart jobnamePart;
                     jobnamePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                                           QStringLiteral("form-data; name=\"jobname\""));
                     jobnamePart.setBody(targetPath.toUtf8());
                     multiPart->append(jobnamePart);
                     QHttpPart filePart;
                     filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                                        QStringLiteral(
                                            "form-data; name=\"file\"; filename=\"%1\"")
                                            .arg(targetPath));
                     filePart.setBodyDevice(sourceFile);
                     sourceFile->setParent(multiPart);
                     multiPart->append(filePart);

                     requestPostMultiPartWithReply(
                         nam,
                         QUrl(makeHostUrl(m_config.url, QStringLiteral("api/v1/print_job"))),
                         multiPart, handle, callbacks,
                         [handle, session, afterUpload](unsigned /*status*/,
                                                        const QByteArray &body) {
                           if (session->isSettled())
                             return;
                           if (handle->isCancelled()) {
                             session->fireCancelled();
                             return;
                           }
                           if (printHostErrCodeFromBody(body) != 0) {
                             session->fireError(batchDUnknownErrorMessage());
                             return;
                           }
                           afterUpload();
                         });
                   });
  return handle;
}

// ── Flashforge ─────────────────────────────────────────────────────────────

namespace
{

// get_test_ok_msg (:366-371) / get_test_failed_msg (:373-379): the branch
// key is the serial-number + check-code pair.
QString flashforgeLocalOkMessage()
{
  return QObject::tr("Connected to Flashforge local API successfully.");
}
QString flashforgeSerialOkMessage()
{
  return QObject::tr("Serial connection to Flashforge is working correctly.");
}
QString flashforgeLocalFailedMessage(const QString &msg)
{
  return QObject::tr("Could not connect to Flashforge local API: %1").arg(msg);
}
QString flashforgeSerialFailedMessage(const QString &msg)
{
  return QObject::tr("Could not connect to Flashforge via serial: %1").arg(msg);
}

} // namespace

bool FlashforgeHostClient::localApiMode() const
{
  // test/upload (:349 / :430): the local API branch needs BOTH the serial
  // number and the check code (printhost_apikey).
  return !serialNumber().isEmpty() && !m_config.apiKey.isEmpty();
}

void FlashforgeHostClient::applyAuth(QNetworkRequest *, QSslConfiguration *) const
{
  // The local API annotates the upload request with its header-based auth
  // inside uploadLocalApi (the uploadGcode call :621-631); the detail probe
  // and the serial console wire no shared headers.
}

void FlashforgeHostClient::runConsole(
    const QString &consoleHost, const QString &port, const QStringList &commands,
    const QList<bool> &waitForOk, const QList<int> &delayBeforeEntryMs,
    const std::function<void(bool, const QString &)> &onDone) const
{
  QVector<QByteArray> payloads;
  payloads.reserve(commands.size());
  for (const QString &cmd : commands)
    payloads.push_back(cmd.toUtf8());
  runConsoleBytes(consoleHost, port, payloads, waitForOk, {}, delayBeforeEntryMs, onDone);
}

void FlashforgeHostClient::runConsoleBytes(
    const QString &consoleHost, const QString &port,
    const QVector<QByteArray> &payloads, const QList<bool> &waitForOk,
    const QList<bool> &appendNewline, const QList<int> &delayBeforeEntryMs,
    const std::function<void(bool, const QString &)> &onDone) const
{
  QVector<FlashforgeTcpConsole::Entry> entries;
  entries.reserve(payloads.size());
  for (int i = 0; i < payloads.size(); ++i) {
    FlashforgeTcpConsole::Entry entry;
    entry.payload = payloads.at(i);
    entry.waitForOk = i < waitForOk.size() ? waitForOk.at(i) : true;
    entry.appendNewline = i < appendNewline.size() ? appendNewline.at(i) : true;
    entry.delayMs = i < delayBeforeEntryMs.size() ? delayBeforeEntryMs.at(i) : 0;
    entries.push_back(entry);
  }
  new FlashforgeTcpConsole(consoleHost, port, entries, onDone);
}

void FlashforgeHostClient::consoleConnect(
    const QString &consoleHost, const QString &port,
    const std::function<void(bool, const QString &)> &onDone) const
{
  // connect (:382-409): M601 S1 (control), M115 (device info), the flavor
  // command -- the Qt pipeline carries no gcode_flavor, so the legacy M650
  // default applies (:390-397) -- and M119 (status).
  runConsole(consoleHost, port,
             { QStringLiteral("~M601 S1\r\n"), QStringLiteral("~M115\r\n"),
               QStringLiteral("~M650\r\n"), QStringLiteral("~M119\r\n") },
             {}, {},
             [onDone](bool ok, const QString &error) {
               onDone(ok, ok ? QString() : error);
             });
}

void FlashforgeHostClient::runTest(QNetworkAccessManager *nam,
                                   PrintHostUploadHandle * /*handle*/,
                                   std::function<void(const PrintHostTestOutcome &)> onDone) const
{
  if (!localApiMode()) {
    // test (:352-363): the ~M601 S1 console probe; no HTTP.
    runConsole(batchDBareHost(m_config.url), consolePort(),
               { QStringLiteral("~M601 S1\r\n") }, {}, {},
               [onDone](bool ok, const QString &error) {
                 if (onDone)
                   onDone({ok, ok ? flashforgeSerialOkMessage()
                                  : flashforgeSerialFailedMessage(error)});
               });
    return;
  }
  // test_local_api (:512-516): POST detail with the serial/checkCode body.
  const QJsonObject body{
    { "serialNumber", serialNumber() },
    { "checkCode", m_config.apiKey },
  };
  const QUrl url(QUrl(QStringLiteral("http://%1:%2/detail")
                          .arg(batchDBareHost(m_config.url), localApiPort())));
  batchDPost(nam, url, "application/json",
             QJsonDocument(body).toJson(QJsonDocument::Compact),
             [onDone](bool ok, unsigned /*status*/, const QByteArray &body,
                      const QString &error) {
               if (!ok) {
                 if (onDone)
                   onDone({false, flashforgeLocalFailedMessage(error)});
                 return;
               }
               QString validateError;
               if (!batchDValidateFlashforgeBody(body, &validateError)) {
                 if (onDone)
                   onDone({false, flashforgeLocalFailedMessage(validateError)});
                 return;
               }
               if (onDone)
                 onDone({true, flashforgeLocalOkMessage()});
             });
}

void FlashforgeHostClient::uploadLocalApi(
    QNetworkAccessManager *nam, const PrintHostUploadRequest &req,
    PrintHostUploadHandle *handle, const PrintHostUploadCallbacks &callbacks,
    const std::shared_ptr<PrintHostUploadSession> &session) const
{
  // upload_local_api (:594-656): POST uploadGcode with the header
  // annotation and the gcodeFile multipart part. The Qt pipeline carries no
  // extended_info, so the calibration / timelapse / material-station flags
  // keep the false defaults and materialMappings stays the base64 "[]"
  // (Flashforge.cpp:598-601 / :604-631).
  const QString sourceSuffix = QFileInfo(req.sourcePath).suffix();
  const QString fallbackExtension =
      sourceSuffix.isEmpty()
          ? (req.use3mf ? QStringLiteral(".3mf") : QStringLiteral(".gcode"))
          : QLatin1Char('.') + sourceSuffix;
  const QString filename = batchDSanitizeFlashforgeName(
      req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath, fallbackExtension,
      /*localApi=*/true);

  auto *sourceFile = new QFile(req.sourcePath);
  if (!sourceFile->open(QIODevice::ReadOnly)) {
    const QString path = req.sourcePath;
    delete sourceFile;
    session->fireError(QObject::tr("Cannot open source file: %1").arg(path));
    return;
  }
  auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
  QHttpPart filePart;
  filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                     QStringLiteral("form-data; name=\"gcodeFile\"; filename=\"%1\"")
                         .arg(filename));
  filePart.setBodyDevice(sourceFile);
  sourceFile->setParent(multiPart);
  multiPart->append(filePart);

  QList<std::pair<QByteArray, QByteArray>> headers;
  headers.push_back({ "serialNumber", serialNumber().toUtf8() });
  headers.push_back({ "checkCode", m_config.apiKey.toUtf8() });
  headers.push_back({ "fileSize", QByteArray::number(QFileInfo(req.sourcePath).size()) });
  headers.push_back({ "printNow",
                      (req.postAction & PostActionStartPrint) ? "true" : "false" });
  headers.push_back({ "levelingBeforePrint", "false" });
  headers.push_back({ "flowCalibration", "false" });
  headers.push_back({ "firstLayerInspection", "false" });
  headers.push_back({ "timeLapseVideo", "false" });
  headers.push_back({ "useMatlStation", "false" });
  headers.push_back({ "gcodeToolCnt", QByteArray() });
  headers.push_back({ "materialMappings", QByteArrayLiteral("W10=") }); // base64 "[]"

  const QUrl url(QUrl(QStringLiteral("http://%1:%2/uploadGcode")
                          .arg(batchDBareHost(m_config.url), localApiPort())));
  requestPostMultiPartWithReply(
      nam, url, multiPart, handle, callbacks,
      [handle, session](unsigned /*status*/, const QByteArray &body) {
        if (session->isSettled())
          return;
        if (handle->isCancelled()) {
          session->fireCancelled();
          return;
        }
        // on_complete (:633-642): the local-API body gate.
        QString validateError;
        if (!batchDValidateFlashforgeBody(body, &validateError)) {
          session->fireError(validateError);
          return;
        }
        session->fireFinished();
      },
      headers);
}

void FlashforgeHostClient::uploadSerial(
    QNetworkAccessManager * /*nam*/, const PrintHostUploadRequest &req,
    PrintHostUploadHandle *handle,
    const std::shared_ptr<PrintHostUploadSession> &session) const
{
  // upload (:428-510) serial branch: connect (its result is discarded
  // upstream, :440), then the M28 + data chunks + M29 console run with the
  // 3s pre-save pause (:491), then the M23 start (:411-426).
  const QString consoleHost = batchDBareHost(m_config.url);
  const QString port = consolePort();
  const QString sourceSuffix = QFileInfo(req.sourcePath).suffix();
  const QString fallbackExtension =
      sourceSuffix.isEmpty() ? QStringLiteral(".gcode") : QLatin1Char('.') + sourceSuffix;
  const QString filename = batchDSanitizeFlashforgeName(
      req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath, fallbackExtension,
      /*localApi=*/false);
  const bool wantStart = (req.postAction & PostActionStartPrint) != 0;

  if (req.sourcePath.isEmpty()) {
    session->fireError(QObject::tr("Upload source file is missing."));
    return;
  }
  QFile sourceFile(req.sourcePath);
  if (!sourceFile.open(QIODevice::ReadOnly)) {
    session->fireError(QObject::tr("Cannot open source file: %1").arg(req.sourcePath));
    return;
  }
  // The gcode bytes stream as 4096-byte Data entries (:470-477).
  const QByteArray gcode = sourceFile.readAll();
  sourceFile.close();

  consoleConnect(consoleHost, port,
                 [this, handle, session, consoleHost, port, filename,
                  gcode, wantStart](bool /*connectOk*/, const QString & /*connectError*/) {
                   if (session->isSettled())
                     return;
                   if (handle->isCancelled()) {
                     session->fireCancelled();
                     return;
                   }
                   QVector<QByteArray> payloads;
                   QList<bool> waitForOk;
                   QList<bool> appendNewline;
                   QList<int> delays;
                   // ~M28 <size> 0:/user/<name> waits for ok (:463-466).
                   payloads.push_back(QStringLiteral("~M28 %1 0:/user/%2")
                                          .arg(gcode.size())
                                          .arg(filename)
                                          .toUtf8());
                   waitForOk.push_back(true);
                   appendNewline.push_back(true);
                   delays.push_back(0);
                   for (int bytePos = 0; bytePos < gcode.size(); bytePos += 4096) {
                     payloads.push_back(
                         gcode.mid(bytePos, qMin(4096, gcode.size() - bytePos)));
                     waitForOk.push_back(false);
                     appendNewline.push_back(false);
                     delays.push_back(0);
                   }
                   // The 3s firmware pause, then ~M29 waits (:491-496).
                   payloads.push_back(QByteArrayLiteral("~M29\r\n"));
                   waitForOk.push_back(true);
                   appendNewline.push_back(true);
                   delays.push_back(3000);

                   runConsoleBytes(consoleHost, port, payloads, waitForOk,
                                   appendNewline, delays,
                              [this, handle, session, consoleHost, port, filename,
                               wantStart](bool ok, const QString &error) {
                                if (session->isSettled())
                                  return;
                                if (handle->isCancelled()) {
                                  session->fireCancelled();
                                  return;
                                }
                                if (!ok) {
                                  // (:485-488) the console error text.
                                  session->fireError(error);
                                  return;
                                }
                                if (!wantStart) {
                                  session->fireFinished();
                                  return;
                                }
                                // start_print (:411-426): the M23 console.
                                // Upstream startPrintCommand carries no
                                // trailing CRLF (Flashforge.cpp:415) -- the
                                // TCPConsole newline is appended on send.
                                runConsole(consoleHost, port,
                                           { QStringLiteral("~M23 0:/user/%1")
                                                 .arg(filename) },
                                           {}, {},
                                           [session](bool startOk,
                                                     const QString &startError) {
                                             if (startOk)
                                               session->fireFinished();
                                             else
                                               session->fireError(startError);
                                           });
                              });
                 });
}

PrintHostUploadHandle *FlashforgeHostClient::upload(QNetworkAccessManager *nam,
                                                    const PrintHostUploadRequest &req,
                                                    const PrintHostUploadCallbacks &callbacks) const
{
  auto *handle = new PrintHostUploadHandle();
  const auto session = std::make_shared<PrintHostUploadSession>(handle, callbacks);
  if (localApiMode())
    uploadLocalApi(nam, req, handle, callbacks, session);
  else
    uploadSerial(nam, req, handle, session);
  return handle;
}

// ── ElegooLink ─────────────────────────────────────────────────────────────

namespace
{

constexpr int kElegooChunkSize = 1048576; // MAX_UPLOAD_PACKAGE_LENGTH (:54)

// get_test_ok_msg (:607-610) / get_test_failed_msg (:612-615).
QString elegooTestOkMessage()
{
  return QObject::tr("Connection to ElegooLink is working correctly.");
}
QString elegooTestFailedMessage(const QString &msg)
{
  return QObject::tr("Could not connect to ElegooLink: %1").arg(msg);
}

// parse_cc2_response (:153-189): the error_code gate plus the optional
// system_info.sn read. A non-zero code formats "<message> (<code>)".
bool elegooParseCc2Response(const QByteArray &body, QString *error,
                            QString *serialNumber)
{
  const QJsonDocument doc = QJsonDocument::fromJson(body);
  if (!doc.isObject()) {
    if (error)
      *error = QObject::tr("Error parsing response");
    return false;
  }
  const QJsonObject root = doc.object();
  int errorCode = -1;
  batchDJsonInt(root.value(QLatin1String("error_code")), &errorCode);
  if (errorCode != 0) {
    QString message = root.value(QLatin1String("message")).toString();
    if (message.isEmpty())
      message = QObject::tr("Printer returned an error");
    if (error)
      *error = QStringLiteral("%1 (%2)").arg(message).arg(errorCode);
    return false;
  }
  if (serialNumber != nullptr) {
    const QJsonObject systemInfo =
        root.value(QLatin1String("system_info")).toObject();
    const QString sn = systemInfo.value(QLatin1String("sn")).toString();
    if (sn.isEmpty()) {
      if (error)
        *error = QObject::tr("Missing printer serial number in response");
      return false;
    }
    *serialNumber = sn;
  }
  return true;
}

// classify_printer_model (:136-146): "Elegoo Centauri*" with a trailing
// '2' is the CC2; the other Centauri models are CC; anything else Other.
ElegooLinkHostClient::PrinterKind elegooClassifyModel(const QString &model)
{
  if (!model.startsWith(QLatin1String("Elegoo Centauri")))
    return ElegooLinkHostClient::PrinterKind::Other;
  int last = -1;
  for (int i = model.size() - 1; i >= 0; --i) {
    if (!QStringLiteral(" \t\r\n").contains(model.at(i))) {
      last = i;
      break;
    }
  }
  if (last >= 0 && model.at(last) == QLatin1Char('2'))
    return ElegooLinkHostClient::PrinterKind::Cc2;
  return ElegooLinkHostClient::PrinterKind::Cc;
}

// The SDCP WebSocket start-print chain (checkResult :1232-1308 + print
// :1095-1230): connect to ws://<host>:3030/websocket, poll Cmd 0 until the
// status stops reporting the 8 (check-file) bit, send Cmd 128, and the Ack
// decides. Every terminal routes through the shared session.
class ElegooStartSession final : public QObject
{
public:
  ElegooStartSession(const QString &bareHost, const QString &port,
                     const QString &filename, PrintHostUploadHandle *handle,
                     const std::shared_ptr<PrintHostUploadSession> &session)
      : m_filename(filename)
      , m_handle(handle)
      , m_session(session)
  {
    if (m_handle) {
      connect(m_handle, &PrintHostUploadHandle::cancelled, this,
              &ElegooStartSession::cancel);
      if (m_handle->isCancelled()) {
        cancel();
        return;
      }
    }
    // The check window (60s, :1296) plus the start window (30s, :1218).
    m_deadline = new QTimer(this);
    m_deadline->setSingleShot(true);
    m_deadline->start(90000);
    connect(m_deadline, &QTimer::timeout, this, [this] {
      fail(QObject::tr("Start print timeout"));
    });
    m_socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    connect(m_socket, &QWebSocket::connected, this, [this] { sendStatusQuery(); });
    connect(m_socket, &QWebSocket::textMessageReceived, this,
            &ElegooStartSession::onTextMessage);
    connect(m_socket, &QWebSocket::errorOccurred, this,
            [this](QAbstractSocket::SocketError) {
              if (!m_commandSent)
                fail(m_socket->errorString());
            });
    m_socket->open(QUrl(QStringLiteral("ws://%1:%2/websocket").arg(bareHost, port)));
  }

private:
  static QString newRequestId()
  {
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
  }

  void sendJson(const QJsonObject &obj)
  {
    if (!m_socket)
      return;
    m_socket->sendTextMessage(
        QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact)));
  }

  // checkResult (:1246-1259): the Cmd 0 status poll.
  void sendStatusQuery()
  {
    if (m_session->isSettled()) {
      deleteLater();
      return;
    }
    QJsonObject data;
    data.insert(QLatin1String("Cmd"), 0);
    data.insert(QLatin1String("Data"), QJsonObject());
    data.insert(QLatin1String("RequestID"), newRequestId());
    data.insert(QLatin1String("MainboardID"), QString());
    data.insert(QLatin1String("TimeStamp"), QDateTime::currentMSecsSinceEpoch());
    data.insert(QLatin1String("From"), 1);
    QJsonObject root;
    root.insert(QLatin1String("Id"), QString());
    root.insert(QLatin1String("Data"), data);
    sendJson(root);
  }

  // print (:1121-1137): Cmd 128 over /local/<filename>; the calibration /
  // platform / timelapse switches keep the 0 defaults (extended_info is
  // not carried in the Qt pipeline).
  void sendStartCommand()
  {
    if (m_session->isSettled()) {
      deleteLater();
      return;
    }
    QJsonObject params;
    params.insert(QLatin1String("Filename"),
                  QStringLiteral("/local/") + m_filename);
    params.insert(QLatin1String("StartLayer"), 0);
    params.insert(QLatin1String("Calibration_switch"), 0);
    params.insert(QLatin1String("PrintPlatformType"), 0);
    params.insert(QLatin1String("Tlp_Switch"), 0);
    QJsonObject data;
    data.insert(QLatin1String("Cmd"), 128);
    data.insert(QLatin1String("Data"), params);
    data.insert(QLatin1String("RequestID"), newRequestId());
    data.insert(QLatin1String("MainboardID"), QString());
    data.insert(QLatin1String("TimeStamp"), QDateTime::currentMSecsSinceEpoch());
    data.insert(QLatin1String("From"), 1);
    QJsonObject root;
    root.insert(QLatin1String("Id"), QString());
    root.insert(QLatin1String("Data"), data);
    sendJson(root);
    m_commandSent = true;
  }

  void onTextMessage(const QString &message)
  {
    if (m_session->isSettled()) {
      deleteLater();
      return;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(message.toUtf8());
    if (!doc.isObject())
      return; // unreadable frame: keep reading
    const QJsonObject root = doc.object();
    if (root.value(QLatin1String("Data")).isObject()) {
      const QJsonObject data = root.value(QLatin1String("Data")).toObject();
      if (data.value(QLatin1String("Cmd")).toInt(-1) != 128)
        return; // some other command reply: keep reading
      // The start-print ack (:1164-1222).
      if (!data.value(QLatin1String("Data")).isObject()
          || !data.value(QLatin1String("Data")).toObject().contains(
              QLatin1String("Ack"))) {
        fail(QObject::tr("Error code not found"));
        return;
      }
      const int ack =
          data.value(QLatin1String("Data")).toObject().value(QLatin1String("Ack")).toInt(-1);
      if (ack == 0) {
        succeed();
        return;
      }
      fail(elegooAckErrorMessage(ack));
      return;
    }
    if (root.value(QLatin1String("Status")).isObject()) {
      const QJsonArray currentStatus = root.value(QLatin1String("Status"))
                                           .toObject()
                                           .value(QLatin1String("CurrentStatus"))
                                           .toArray();
      bool checkingFile = false;
      for (const QJsonValue &item : currentStatus)
        if (item.toInt(0) == 8)
          checkingFile = true; // 8 is the check-file status: re-ask (:1284-1290)
      if (checkingFile)
        QTimer::singleShot(1000, this, &ElegooStartSession::sendStatusQuery);
      else
        sendStartCommand();
    }
  }

  // The ack map (:1178-1213), with the code suffix from :1213.
  static QString elegooAckErrorMessage(int ack)
  {
    QString message;
    switch (ack) {
    case 1:
      message = QObject::tr("The printer is busy, please check the device "
                            "page for the file and try to start printing "
                            "again.");
      break;
    case 2:
      message = QObject::tr("The file is lost, please check and try again.");
      break;
    case 3:
      message =
          QObject::tr("The file is corrupted, please check and try again.");
      break;
    case 4:
    case 5:
    case 6:
      message = QObject::tr("Transmission abnormality, please check and try "
                            "again.");
      break;
    case 7:
      message = QObject::tr("The file does not match the printer, please "
                            "check and try again.");
      break;
    default:
      message = QObject::tr("Unknown error");
      break;
    }
    return message + QLatin1Char(' ') + QObject::tr("Error code: %1").arg(ack);
  }

  void cancel()
  {
    if (m_session->isSettled()) {
      deleteLater();
      return;
    }
    if (m_deadline)
      m_deadline->stop();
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

  QString m_filename;
  QPointer<PrintHostUploadHandle> m_handle;
  std::shared_ptr<PrintHostUploadSession> m_session;
  QPointer<QWebSocket> m_socket;
  QTimer *m_deadline = nullptr;
  bool m_commandSent = false;
};

} // namespace

ElegooLinkHostClient::PrinterKind ElegooLinkHostClient::printerKind() const
{
  return elegooClassifyModel(printerModel());
}

QString ElegooLinkHostClient::cc2Token() const
{
  // get_cc2_token (:148-151): the access code, "123456" when unset.
  return m_config.apiKey.isEmpty() ? QStringLiteral("123456") : m_config.apiKey;
}

void ElegooLinkHostClient::applyAuth(QNetworkRequest *request,
                                     QSslConfiguration * /*ssl*/) const
{
  // set_auth (the inherited OctoPrint X-Api-Key); the CC2 branch sends only
  // the X-Token header (elegoo_cc2_test wires no set_auth upstream).
  if (printerKind() != PrinterKind::Cc2 && !m_config.apiKey.isEmpty())
    request->setRawHeader("X-Api-Key", m_config.apiKey.toUtf8());
}

void ElegooLinkHostClient::runOctoProbe(
    QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
    const std::function<void(bool, const QString &)> &onDone) const
{
  // OctoPrint::test (:207-260) with the ElegooLink validate_version_text
  // override (:723-726) that always passes: a JSON answer carrying "api"
  // is a success.
  const QUrl url = QUrl(makeHostUrl(m_config.url, QStringLiteral("api/version")));
  requestGet(nam, url,
             [onDone](bool ok, unsigned /*status*/, const QByteArray &body,
                      const QString &error) {
               if (!ok) {
                 onDone(false, error);
                 return;
               }
               const QJsonDocument doc = QJsonDocument::fromJson(body);
               if (!doc.isObject()) {
                 onDone(false, QObject::tr("Could not parse server response."));
                 return;
               }
               if (!doc.object().contains(QLatin1String("api"))) {
                 onDone(false, QString());
                 return;
               }
               onDone(true, QString());
             },
             handle);
}

void ElegooLinkHostClient::octoUpload(
    QNetworkAccessManager *nam, const PrintHostUploadRequest &req,
    PrintHostUploadHandle *handle, const PrintHostUploadCallbacks &callbacks,
    const std::shared_ptr<PrintHostUploadSession> &session) const
{
  // upload_after_test_with_host (:660-662) -> the OctoPrint post_inner
  // (:1083-1140): POST api/files/local with the print / path / file fields.
  // The StartPrint action rides the print field (:1142-1145).
  const QString filename =
      QFileInfo(req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath)
          .fileName();
  QString parentPath;
  if (!req.uploadPath.isEmpty()) {
    parentPath = QFileInfo(req.uploadPath).dir().path();
    if (parentPath == QLatin1String("."))
      parentPath.clear();
  }
  auto *sourceFile = new QFile(req.sourcePath);
  if (!sourceFile->open(QIODevice::ReadOnly)) {
    const QString path = req.sourcePath;
    delete sourceFile;
    session->fireError(QObject::tr("Cannot open source file: %1").arg(path));
    return;
  }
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
  sourceFile->setParent(multiPart);
  multiPart->append(filePart);

  requestPostMultiPart(
      nam, QUrl(makeHostUrl(m_config.url, QStringLiteral("api/files/local"))),
      multiPart, handle, callbacks);
}

void ElegooLinkHostClient::runSdcpProbe(
    QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
    const std::function<void(bool, const QString &)> &onDone) const
{
  // elegoo_test (:428-464): the root GET must mention ELEGOO (any case,
  // :445-452); a miss is the dedicated not-detected text.
  const QUrl url = QUrl(makeHostUrl(m_config.url, QString()));
  requestGet(nam, url,
             [onDone](bool ok, unsigned /*status*/, const QByteArray &body,
                      const QString &error) {
               if (!ok) {
                 onDone(false, error);
                 return;
               }
               if (!QString::fromUtf8(body).contains(QLatin1String("ELEGOO"),
                                                     Qt::CaseInsensitive)) {
                 onDone(false, QObject::tr("ElegooLink not detected"));
                 return;
               }
               onDone(true, QString());
             },
             handle);
}

void ElegooLinkHostClient::runCc2Probe(
    QNetworkAccessManager *nam, PrintHostUploadHandle * /*handle*/,
    const std::function<void(bool, const QString &)> &onDone) const
{
  // elegoo_cc2_test (:486-524): the system/info token probe (X-Token rides
  // BOTH the query and the header, :401-404 / :494-495).
  const QString token = cc2Token();
  const QUrl url(QUrl(makeHostUrl(
      m_config.url,
      QStringLiteral("system/info?X-Token=") + batchDUrlEncode(token))));
  batchDGet(nam, url,
            { { "X-Token", token.toUtf8() }, { "Accept", "application/json" } },
            [onDone](bool ok, unsigned /*status*/, const QByteArray &body,
                     const QString &error) {
              if (!ok) {
                onDone(false, error);
                return;
              }
              QString parseError;
              QString serialNumber;
              if (!elegooParseCc2Response(body, &parseError, &serialNumber)) {
                // The parse-failure shape of the CC2 probe (:510-512): an
                // unreadable answer names the device-not-detected text.
                if (parseError == QObject::tr("Error parsing response"))
                  parseError = QObject::tr("CC2 device not detected");
                onDone(false, parseError);
                return;
              }
              // persist_sn (:119-128): the SN cache / AppConfig side is not
              // part of the Qt service layer; the probe verdict alone
              // decides.
              onDone(true, QString());
            });
}

void ElegooLinkHostClient::runTest(QNetworkAccessManager *nam,
                                   PrintHostUploadHandle *handle,
                                   std::function<void(const PrintHostTestOutcome &)> onDone) const
{
  // test (:465-484): Other probes OctoPrint first and falls back to SDCP
  // (keeping the OctoPrint error on a double failure); CC probes SDCP;
  // CC2 probes the token info.
  const PrinterKind kind = printerKind();
  if (kind == PrinterKind::Cc2) {
    runCc2Probe(nam, handle,
                [onDone](bool ok, const QString &error) {
                  if (onDone)
                    onDone({ok, ok ? elegooTestOkMessage()
                                   : elegooTestFailedMessage(error)});
                });
    return;
  }
  if (kind == PrinterKind::Cc) {
    runSdcpProbe(nam, handle,
                 [onDone](bool ok, const QString &error) {
                   if (onDone)
                     onDone({ok, ok ? elegooTestOkMessage()
                                    : elegooTestFailedMessage(error)});
                 });
    return;
  }
  runOctoProbe(nam, handle,
               [this, nam, handle, onDone](bool octoOk, const QString &octoError) {
                 if (octoOk) {
                   if (onDone)
                     onDone({true, elegooTestOkMessage()});
                   return;
                 }
                 // (:470-477) the SDCP fallback; the OctoPrint error stays
                 // when the fallback also fails (:473-474).
                 runSdcpProbe(nam, handle,
                              [onDone, octoError](bool sdcpOk,
                                                  const QString & /*error*/) {
                                if (onDone)
                                  onDone({sdcpOk,
                                          sdcpOk ? elegooTestOkMessage()
                                                 : elegooTestFailedMessage(octoError)});
                              });
               });
}

void ElegooLinkHostClient::sdcpUpload(
    QNetworkAccessManager *nam, const PrintHostUploadRequest &req,
    PrintHostUploadHandle *handle, const PrintHostUploadCallbacks &callbacks,
    const std::shared_ptr<PrintHostUploadSession> &session) const
{
  // loopUpload (:797-890): the 1MB chunked multipart POST
  // uploadFile/upload (Check/S-File-MD5/Offset/Uuid/TotalSize/File,
  // :734-739), then the WebSocket start print (:854-888).
  const QString filename =
      QFileInfo(req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath)
          .fileName();
  bool md5Ok = false;
  const QString md5 = batchDFileMd5(req.sourcePath, &md5Ok);
  const QString uuid = QUuid::createUuid().toString(QUuid::WithoutBraces);
  QFile sizeFile(req.sourcePath);
  if (!md5Ok || !sizeFile.open(QIODevice::ReadOnly)) {
    session->fireError(
        QObject::tr("Cannot open source file: %1").arg(req.sourcePath));
    return;
  }
  const qint64 size = sizeFile.size();
  sizeFile.close();

  const int packageCount = int((size + kElegooChunkSize - 1) / kElegooChunkSize);
  const QUrl url(QUrl(makeHostUrl(m_config.url, QStringLiteral("uploadFile/upload"))));

  // The recursive chunk chain; one POST per 1MB package (:833-851). Capture
  // a weak_ptr inside the closure so no self-reference cycle retains
  // callbacks/SliceOutput after any terminal branch.
  auto uploadChunk = std::make_shared<std::function<void(int)>>();
  std::weak_ptr<std::function<void(int)>> weakUploadChunk = uploadChunk;
  *uploadChunk =
      [this, nam, req, handle, session, callbacks, filename, md5, uuid, size,
       packageCount, url, weakUploadChunk](int index) {
        if (session->isSettled())
          return;
        if (handle->isCancelled()) {
          session->fireCancelled();
          return;
        }
        if (index >= packageCount) {
          // (:853-888) the upload is complete; the StartPrint action rides
          // the WebSocket chain.
          if ((req.postAction & PostActionStartPrint) == 0) {
            session->fireFinished();
            return;
          }
          startPrintViaWebSocket(filename, handle, session);
          return;
        }
        QFile chunkFile(req.sourcePath);
        if (!chunkFile.open(QIODevice::ReadOnly)) {
          session->fireError(
              QObject::tr("Cannot open source file: %1").arg(req.sourcePath));
          return;
        }
        const qint64 offset = qint64(kElegooChunkSize) * index;
        chunkFile.seek(offset);
        const QByteArray chunk = chunkFile.read(kElegooChunkSize);
        chunkFile.close();

        auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
        const auto addField = [multiPart](const char *name, const QByteArray &value) {
          QHttpPart part;
          part.setHeader(QNetworkRequest::ContentDispositionHeader,
                         QStringLiteral("form-data; name=\"%1\"").arg(QLatin1String(name)));
          part.setBody(value);
          multiPart->append(part);
        };
        addField("Check", "1");
        addField("S-File-MD5", md5.toUtf8());
        addField("Offset", QByteArray::number(offset));
        addField("Uuid", uuid.toUtf8());
        addField("TotalSize", QByteArray::number(size));
        QHttpPart filePart;
        filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                           QStringLiteral("form-data; name=\"File\"; filename=\"%1\"")
                               .arg(filename));
        filePart.setBody(chunk);
        multiPart->append(filePart);

        // on_progress (:775-789) mapped to the global file span.
        PrintHostUploadCallbacks chunkCallbacks = callbacks;
        const int chunkIndex = index;
        chunkCallbacks.onProgress = [callbacks, size, chunkIndex](int percent) {
          if (!callbacks.onProgress)
            return;
          callbacks.onProgress(
              qMin(100, int((qint64(kElegooChunkSize) * chunkIndex
                             + qint64(kElegooChunkSize) * percent / 100)
                                * 100 / size)));
        };

        const auto nextUploadChunk = weakUploadChunk.lock();
        requestPostMultiPartWithReply(
            nam, url, multiPart, handle, chunkCallbacks,
            [handle, session, nextUploadChunk, index](unsigned status,
                                                      const QByteArray &body) {
              if (session->isSettled())
                return;
              if (handle->isCancelled()) {
                session->fireCancelled();
                return;
              }
              if (status != 200) {
                // (:766-768) the completed non-200 answer.
                session->fireError(formatPrintHostError(
                    status, QString::fromUtf8(body), QNetworkReply::NoError, QString()));
                return;
              }
              // on_complete (:740-765): the "000000" code gate with the
              // messages listing.
              const QJsonDocument doc = QJsonDocument::fromJson(body);
              const QString code =
                  doc.object().value(QLatin1String("code")).toString();
              if (code == QLatin1String("000000")) {
                if (nextUploadChunk)
                  (*nextUploadChunk)(index + 1);
                return;
              }
              QString errorText = QObject::tr("Error code: %1\n").arg(code);
              const QJsonArray messages =
                  doc.object().value(QLatin1String("messages")).toArray();
              for (const QJsonValue &message : messages) {
                const QJsonObject item = message.toObject();
                errorText += item.value(QLatin1String("field")).toString()
                    + QLatin1Char(':')
                    + item.value(QLatin1String("message")).toString()
                    + QLatin1Char('\n');
              }
              session->fireError(errorText);
            });
      };
  (*uploadChunk)(0);
}

void ElegooLinkHostClient::cc2Upload(
    QNetworkAccessManager *nam, const PrintHostUploadRequest &req,
    PrintHostUploadHandle *handle, const PrintHostUploadCallbacks &callbacks,
    const std::shared_ptr<PrintHostUploadSession> &session) const
{
  // loopUploadCC2 (:967-1030): the PUT chunk upload with the octet-stream
  // headers (:925-935); start print is not supported for the CC2
  // (:1025-1026), so the post action ends the session.
  const QString filename =
      QFileInfo(req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath)
          .fileName();
  const QString token = cc2Token();
  const QString hostHeader = batchDHostHeaderValue(m_config.url);
  bool md5Ok = false;
  const QString md5 = batchDFileMd5(req.sourcePath, &md5Ok);
  QFile sizeFile(req.sourcePath);
  if (!md5Ok) {
    // (:994-997) the checksum gate.
    session->fireError(QObject::tr("Failed to calculate file checksum."));
    return;
  }
  if (!sizeFile.open(QIODevice::ReadOnly)) {
    session->fireError(
        QObject::tr("Cannot open source file: %1").arg(req.sourcePath));
    return;
  }
  const qint64 size = sizeFile.size();
  sizeFile.close();
  if (size <= 0) {
    // (:989-992) the empty-file gate.
    session->fireError(QObject::tr("The file is empty or could not be read."));
    return;
  }

  const int packageCount = int((size + kElegooChunkSize - 1) / kElegooChunkSize);
  const QUrl url(QUrl(makeHostUrl(m_config.url, QStringLiteral("upload"))));

  // The chunk chain: a shared index counter plus a weak self-reference so
  // no cycle retains callbacks/SliceOutput after any terminal branch.
  auto nextIndex = std::make_shared<int>(0);
  auto uploadNext = std::make_shared<std::function<void()>>();
  std::weak_ptr<std::function<void()>> weakUploadNext = uploadNext;
  *uploadNext = [this, nam, req, handle, session, callbacks, filename, token,
                 hostHeader, md5, size, packageCount, url, nextIndex,
                 weakUploadNext]() {
    const int index = *nextIndex;
    if (session->isSettled())
      return;
    if (handle->isCancelled()) {
      session->fireCancelled();
      return;
    }
    if (index >= packageCount) {
      // (:1025-1026) no start print for the CC2.
      session->fireFinished();
      return;
    }
    QFile chunkFile(req.sourcePath);
    if (!chunkFile.open(QIODevice::ReadOnly)) {
      session->fireError(
          QObject::tr("Cannot open source file: %1").arg(req.sourcePath));
      return;
    }
    const qint64 offset = qint64(kElegooChunkSize) * index;
    chunkFile.seek(offset);
    const QByteArray chunk = chunkFile.read(kElegooChunkSize);
    chunkFile.close();
    const qint64 endOffset = offset + chunk.size() - 1;
    const QString range =
        QStringLiteral("bytes %1-%2/%3").arg(offset).arg(endOffset).arg(size);

    QList<std::pair<QByteArray, QByteArray>> headers;
    headers.push_back({ "Accept", "application/json" });
    headers.push_back({ "Content-Type", "application/octet-stream" });
    headers.push_back({ "Content-Range", range.toUtf8() });
    headers.push_back({ "X-File-Name", filename.toUtf8() });
    headers.push_back({ "X-File-MD5", md5.toUtf8() });
    headers.push_back({ "X-Token", token.toUtf8() });
    if (!hostHeader.isEmpty())
      headers.push_back({ "Host", hostHeader.toUtf8() });

    auto *device = new QBuffer();
    device->setData(chunk);
    device->open(QIODevice::ReadOnly);

    // on_progress (:952-958) mapped to the global file span.
    PrintHostUploadCallbacks chunkCallbacks = callbacks;
    chunkCallbacks.onProgress = [callbacks, size, index](int percent) {
      if (!callbacks.onProgress)
        return;
      callbacks.onProgress(
          qMin(100, int((qint64(kElegooChunkSize) * index
                         + qint64(kElegooChunkSize) * percent / 100)
                            * 100 / size)));
    };

    const auto nextUpload = weakUploadNext.lock();
    requestSendBody(
        nam, url, PrintHostBodyVerb::Put, device, headers, handle, chunkCallbacks,
        [](unsigned /*status*/, const QByteArray &body) {
          // on_complete (:936-944): the CC2 error_code gate.
          QString parseError;
          if (!elegooParseCc2Response(body, &parseError, nullptr))
            return parseError.isEmpty() ? QObject::tr("CC2 upload failed")
                                        : parseError;
          return QString();
        },
        [nextIndex, nextUpload](unsigned /*status*/, const QByteArray & /*body*/) {
          ++(*nextIndex);
          if (nextUpload)
            (*nextUpload)();
      });
  };
  (*uploadNext)();
}

void ElegooLinkHostClient::startPrintViaWebSocket(
    const QString &filename, PrintHostUploadHandle *handle,
    const std::shared_ptr<PrintHostUploadSession> &session) const
{
  // loopUpload (:854-888): the WebSocket chain on port 3030 (/websocket).
  new ElegooStartSession(batchDBareHost(m_config.url), webSocketPort(), filename,
                         handle, session);
}

PrintHostUploadHandle *ElegooLinkHostClient::upload(QNetworkAccessManager *nam,
                                                    const PrintHostUploadRequest &req,
                                                    const PrintHostUploadCallbacks &callbacks) const
{
  auto *handle = new PrintHostUploadHandle();
  const auto session = std::make_shared<PrintHostUploadSession>(handle, callbacks);
  const PrinterKind kind = printerKind();

  // upload_inner_with_host (:655-721): the probe gate decides the upload
  // branch (Other = OctoPrint first with the SDCP fallback, CC = SDCP,
  // CC2 = the token PUT path).
  const auto routeProbe =
      [this, nam, handle](const std::function<void(bool, const QString &)> &onDone) {
        const PrinterKind probeKind = printerKind();
        if (probeKind == PrinterKind::Cc2)
          runCc2Probe(nam, handle, onDone);
        else if (probeKind == PrinterKind::Cc)
          runSdcpProbe(nam, handle, onDone);
        else
          runOctoProbe(nam, handle, onDone);
      };

  routeProbe([this, nam, req, handle, callbacks, session,
              kind](bool probeOk, const QString &probeError) {
    if (session->isSettled())
      return;
    if (handle->isCancelled()) {
      session->fireCancelled();
      return;
    }
    if (kind == PrinterKind::Cc2) {
      if (!probeOk) {
        session->fireError(elegooTestFailedMessage(probeError));
        return;
      }
      cc2Upload(nam, req, handle, callbacks, session);
      return;
    }
    if (kind == PrinterKind::Cc) {
      if (!probeOk) {
        session->fireError(elegooTestFailedMessage(probeError));
        return;
      }
      sdcpUpload(nam, req, handle, callbacks, session);
      return;
    }
    // Other: a passing OctoPrint probe routes to the OctoPrint upload
    // (:660-662); the failure falls back to the SDCP chain (:664-720).
    if (probeOk) {
      octoUpload(nam, req, handle, callbacks, session);
      return;
    }
    runSdcpProbe(nam, handle,
                 [this, nam, req, handle, callbacks, session,
                  probeError](bool sdcpOk, const QString & /*error*/) {
                   if (session->isSettled())
                     return;
                   if (handle->isCancelled()) {
                     session->fireCancelled();
                     return;
                   }
                   if (!sdcpOk) {
                     // (:690-693) the OctoPrint error stays.
                     session->fireError(elegooTestFailedMessage(probeError));
                     return;
                   }
                   sdcpUpload(nam, req, handle, callbacks, session);
                 });
  });
  return handle;
}

// ── SimplyPrint ────────────────────────────────────────────────────────────

namespace
{

// MAX_SINGLE_UPLOAD_FILE_SIZE (:65): a single POST carries at most 100MB.
constexpr qint64 kSimplyPrintMaxSingleUpload = 100000000;
// The chunk stride (:377): the 100MB cap minus the 1MB headroom.
constexpr qint64 kSimplyPrintChunkStride = kSimplyPrintMaxSingleUpload - 1000000;

// get_test_ok_msg (:199) / get_test_failed_msg (:201-204, the reason
// truncated to 256 chars like upstream's msg.Truncate(256)).
QString simplyPrintTestOkMessage()
{
  return QObject::tr("Connected to SimplyPrint successfully!");
}
QString simplyPrintTestFailedMessage(const QString &msg)
{
  QString reason = msg;
  if (reason.length() > 256)
    reason.truncate(256);
  return QObject::tr("Could not connect to SimplyPrint: %1").arg(reason);
}

} // namespace

void SimplyPrintHostClient::applyAuth(QNetworkRequest *request,
                                      QSslConfiguration * /*ssl*/) const
{
  // set_auth (:114): Authorization: Bearer <access token>.
  if (!m_config.apiKey.isEmpty())
    request->setRawHeader("Authorization", "Bearer " + m_config.apiKey.toUtf8());
}

void SimplyPrintHostClient::openImportUrl(const QUrl &url) const
{
  // (:350-359) the post-upload import step: the external browser in
  // production (should_open_in_external_browser / wxLaunchDefaultBrowser).
  QDesktopServices::openUrl(url);
}

void SimplyPrintHostClient::runTest(QNetworkAccessManager *nam,
                                    PrintHostUploadHandle *handle,
                                    std::function<void(const PrintHostTestOutcome &)> onDone) const
{
  // test (:282-303): no linked token -> the bare failure; otherwise GET
  // oauth2/TokenInfo with the Bearer header, the JSON accept hint and the
  // plugin user agent (:224 / :289-292). The upstream 401-refresh flow
  // needs the OAuth refresh token, which the Qt pipeline does not carry --
  // a 401 surfaces as the plain failure.
  if (m_config.apiKey.isEmpty()) {
    if (onDone)
      onDone({false, simplyPrintTestFailedMessage(QString())});
    return;
  }
  // The Bearer token rides the header list here (batchDGet bypasses the
  // shared applyAuth plumbing, which the upload stages do use).
  QList<std::pair<QByteArray, QByteArray>> tokenHeaders;
  tokenHeaders.push_back({ "Accept", "application/json" });
  tokenHeaders.push_back({ "User-Agent", "SimplyPrint Orca Plugin" });
  tokenHeaders.push_back({ "Authorization", "Bearer " + m_config.apiKey.toUtf8() });
  batchDGet(nam, QUrl(apiBaseUrl() + QStringLiteral("/oauth2/TokenInfo")),
            tokenHeaders,
            [onDone](bool ok, unsigned /*status*/, const QByteArray & /*body*/,
                     const QString &error) {
              if (onDone)
                onDone({ok, ok ? simplyPrintTestOkMessage()
                               : simplyPrintTestFailedMessage(error)});
            });
}

void SimplyPrintHostClient::tempUpload(
    QNetworkAccessManager *nam, const PrintHostUploadRequest &req,
    const QString &chunkId, PrintHostUploadHandle *handle,
    const PrintHostUploadCallbacks &callbacks,
    const std::shared_ptr<PrintHostUploadSession> &session) const
{
  // do_temp_upload (:305-369): the TempUpload multipart (the file part, or
  // the chunkId field when a chunk upload completes), then the uuid parse
  // and the panel import open (:329-359).
  const QString filename =
      QFileInfo(req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath)
          .fileName();
  auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
  if (chunkId.isEmpty()) {
    auto *sourceFile = new QFile(req.sourcePath);
    if (!sourceFile->open(QIODevice::ReadOnly)) {
      const QString path = req.sourcePath;
      delete sourceFile;
      session->fireError(QObject::tr("Cannot open source file: %1").arg(path));
      return;
    }
    QHttpPart filePart;
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QStringLiteral("form-data; name=\"file\"; filename=\"%1\"")
                           .arg(filename));
    filePart.setBodyDevice(sourceFile);
    sourceFile->setParent(multiPart);
    multiPart->append(filePart);
  } else {
    QHttpPart chunkPart;
    chunkPart.setHeader(QNetworkRequest::ContentDispositionHeader,
                        QStringLiteral("form-data; name=\"chunkId\""));
    chunkPart.setBody(chunkId.toUtf8());
    multiPart->append(chunkPart);
  }

  requestPostMultiPartWithReply(
      nam, QUrl(homeBaseUrl() + QStringLiteral("/api/files/TempUpload")),
      multiPart, handle, callbacks,
      [this, req, handle, session, filename](unsigned /*status*/,
                                             const QByteArray &body) {
        if (session->isSettled())
          return;
        if (handle->isCancelled()) {
          session->fireCancelled();
          return;
        }
        // on_complete (:329-345): the uuid parse; a missing uuid is the
        // bare unknown error.
        const QJsonDocument doc = QJsonDocument::fromJson(body);
        const QString uuid =
            doc.object().value(QLatin1String("uuid")).toString();
        if (uuid.isEmpty()) {
          session->fireError(QObject::tr("Unknown error"));
          return;
        }
        // (:346-359) the panel import URL; the QueuePrint action opens it.
        const QUrl importUrl(QUrl(
            homeBaseUrl() + QStringLiteral("/panel?import=")
            + batchDUrlEncode(QStringLiteral("tmp:") + uuid)
            + QStringLiteral("&filename=") + batchDUrlEncode(filename)));
        if ((req.postAction & PostActionQueuePrint) != 0)
          openImportUrl(importUrl);
        session->fireFinished();
      });
}

void SimplyPrintHostClient::chunkUpload(
    QNetworkAccessManager *nam, const PrintHostUploadRequest &req,
    const QString &filename, qint64 fileSize, PrintHostUploadHandle *handle,
    const PrintHostUploadCallbacks &callbacks,
    const std::shared_ptr<PrintHostUploadSession> &session) const
{
  // do_chunk_upload (:371-502): the ChunkReceive chain (the first chunk
  // names the file, later chunks carry the returned id), then the final
  // TempUpload with the chunkId.
  const int chunkAmount =
      int((fileSize + kSimplyPrintChunkStride - 1) / kSimplyPrintChunkStride);
  auto nextIndex = std::make_shared<int>(0);
  auto chunkId = std::make_shared<QString>();
  auto uploadNext = std::make_shared<std::function<void()>>();
  std::weak_ptr<std::function<void()>> weakUploadNext = uploadNext;
  *uploadNext = [this, nam, req, handle, session, callbacks, filename, fileSize,
                 chunkAmount, nextIndex, chunkId, weakUploadNext]() {
    const int index = *nextIndex;
    if (session->isSettled())
      return;
    if (handle->isCancelled()) {
      session->fireCancelled();
      return;
    }
    if (index >= chunkAmount) {
      // (:493-501) the chunk set is complete: finish through the TempUpload.
      tempUpload(nam, req, *chunkId, handle, callbacks, session);
      return;
    }
    // The per-chunk query (:421-435).
    QString query = QStringLiteral("i=%1&temp=true").arg(index);
    if (index == 0) {
      query += QStringLiteral("&filename=") + batchDUrlEncode(filename)
          + QStringLiteral("&chunks=") + QString::number(chunkAmount)
          + QStringLiteral("&totalsize=") + QString::number(fileSize);
    } else {
      query += QStringLiteral("&id=") + batchDUrlEncode(*chunkId);
    }
    QFile chunkFile(req.sourcePath);
    if (!chunkFile.open(QIODevice::ReadOnly)) {
      session->fireError(
          QObject::tr("Cannot open source file: %1").arg(req.sourcePath));
      return;
    }
    const qint64 offset = qint64(kSimplyPrintChunkStride) * index;
    chunkFile.seek(offset);
    const QByteArray chunk = chunkFile.read(kSimplyPrintChunkStride);
    chunkFile.close();

    auto *multiPart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
    QHttpPart filePart;
    filePart.setHeader(QNetworkRequest::ContentDispositionHeader,
                       QStringLiteral("form-data; name=\"file\"; filename=\"%1\"")
                           .arg(filename));
    filePart.setBody(chunk);
    multiPart->append(filePart);

    PrintHostUploadCallbacks chunkCallbacks = callbacks;
    const auto nextUpload = weakUploadNext.lock();
    requestPostMultiPartWithReply(
        nam, QUrl(apiBaseUrl() + QStringLiteral("/0/files/ChunkReceive?")
                  + query),
        multiPart, handle, chunkCallbacks,
        [handle, session, nextIndex, chunkId, nextUpload](unsigned /*status*/,
                                                          const QByteArray &body) {
          if (session->isSettled())
            return;
          if (handle->isCancelled()) {
            session->fireCancelled();
            return;
          }
          if (*nextIndex == 0) {
            // (:458-477) the first chunk returns the id + delete token.
            const QJsonDocument doc = QJsonDocument::fromJson(body);
            const QJsonObject root = doc.object();
            const QString id = root.value(QLatin1String("id")).toString();
            const QString deleteToken =
                root.value(QLatin1String("delete_token")).toString();
            if (id.isEmpty() || deleteToken.isEmpty()) {
              session->fireError(QObject::tr("Unknown error"));
              return;
            }
            *chunkId = id;
          }
          ++(*nextIndex);
          if (nextUpload)
            (*nextUpload)();
        });
  };
  (*uploadNext)();
}

PrintHostUploadHandle *SimplyPrintHostClient::upload(QNetworkAccessManager *nam,
                                                     const PrintHostUploadRequest &req,
                                                     const PrintHostUploadCallbacks &callbacks) const
{
  auto *handle = new PrintHostUploadHandle();
  const auto session = std::make_shared<PrintHostUploadSession>(handle, callbacks);
  if (m_config.apiKey.isEmpty()) {
    // upload (:506-510): the unlinked-account failure.
    session->fireError(
        QObject::tr("SimplyPrint account not linked. Go to Connect options "
                    "to set it up."));
    return handle;
  }
  const QString filename =
      QFileInfo(req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath)
          .fileName();
  QFile sizeFile(req.sourcePath);
  if (!sizeFile.open(QIODevice::ReadOnly)) {
    session->fireError(
        QObject::tr("Cannot open source file: %1").arg(req.sourcePath));
    return handle;
  }
  const qint64 fileSize = sizeFile.size();
  sizeFile.close();

  if (fileSize > kSimplyPrintMaxSingleUpload) {
    // (:513-515) the >100MB chunk path.
    chunkUpload(nam, req, filename, fileSize, handle, callbacks, session);
  } else {
    // (:517-519) the normal single-POST path.
    tempUpload(nam, req, QString(), handle, callbacks, session);
  }
  return handle;
}

// ── 3DPrinterOS ────────────────────────────────────────────────────────────

namespace
{

// get_test_ok_msg (:367-374) / get_test_failed_msg (:376-379).
QString printerOsTestOkMessage()
{
  return QObject::tr("Connection to 3DPrinterOS cloud works correctly.");
}
QString printerOsTestFailedMessage(const QString &msg)
{
  return QObject::tr("Error session check: %1\n\n").arg(msg);
}

// The send_form JSON verdict (:643-657): a transport failure or an
// unparseable answer reads as result=false with the message text.
bool printerOsParseVerdict(const QByteArray &body, const QString &transportError,
                           bool *result, QString *message)
{
  if (!transportError.isEmpty()) {
    *result = false;
    *message = transportError;
    return true;
  }
  const QJsonDocument doc = QJsonDocument::fromJson(body);
  if (!doc.isObject()) {
    *result = false;
    *message = QObject::tr("Could not parse server response.");
    return true;
  }
  const QJsonObject root = doc.object();
  *result = root.value(QLatin1String("result")).toBool(false);
  *message = root.value(QLatin1String("message")).toString();
  return true;
}

} // namespace

QUrl ThreeDPrinterOSHostClient::makeUrl(const QString &path) const
{
  // make_url (:536-547): an explicit scheme is kept (a trailing slash on
  // the base is tolerated), anything else gets https://.
  const QString trimmedBase = m_config.url.trimmed();
  if (trimmedBase.startsWith(QLatin1String("http://"))
      || trimmedBase.startsWith(QLatin1String("https://"))) {
    if (trimmedBase.endsWith(QLatin1Char('/')))
      return QUrl(trimmedBase + path);
    return QUrl(trimmedBase + QLatin1Char('/') + path);
  }
  return QUrl(QStringLiteral("https://") + trimmedBase + QLatin1Char('/') + path);
}

void ThreeDPrinterOSHostClient::applyAuth(QNetworkRequest *, QSslConfiguration *) const
{
  // The session key rides the form bodies (:460-464 / :574 / :662-681); no
  // auth headers.
}

void ThreeDPrinterOSHostClient::postForm(
    QNetworkAccessManager *nam, const QString &path, const QString &body,
    const std::function<void(bool ok, const QByteArray &body,
                             const QString &error)> &onDone,
    PrintHostUploadHandle *handle) const
{
  // send_form (:629-658): the raw-body POST; the outcome split rides the
  // shared formatting. Q_UNUSED(handle): the form posts are probes, the
  // upload cancel routing happens on the multipart stage.
  Q_UNUSED(handle);
  batchDPost(nam, makeUrl(path), QByteArray(), body.toUtf8(),
             [onDone](bool ok, unsigned /*status*/, const QByteArray &body,
                      const QString &error) {
               onDone(ok, body, ok ? QString() : error);
             });
}

void ThreeDPrinterOSHostClient::checkSession(
    QNetworkAccessManager *nam, PrintHostUploadHandle *handle,
    const std::function<void(bool, const QString &)> &onDone) const
{
  // check_session (:573-590): the session form post; the verdict decides.
  postForm(nam, QStringLiteral("apiglobal/check_session"),
           QStringLiteral("session=") + m_config.apiKey,
           [onDone](bool ok, const QByteArray &body, const QString &error) {
             bool result = false;
             QString message;
             printerOsParseVerdict(body, ok ? QString() : error, &result, &message);
             onDone(result, result ? QString() : message);
           },
           handle);
}

void ThreeDPrinterOSHostClient::openExternalUrl(const QUrl &url) const
{
  // (:517-520) the quickprint browser open.
  QDesktopServices::openUrl(url);
}

void ThreeDPrinterOSHostClient::runTest(QNetworkAccessManager *nam,
                                        PrintHostUploadHandle *handle,
                                        std::function<void(const PrintHostTestOutcome &)> onDone) const
{
  // test (:328-331): the check_session verdict. The "Logged in as user"
  // suffix (:370-373) needs the session e-mail, which the Qt pipeline does
  // not carry.
  checkSession(nam, handle,
               [onDone](bool ok, const QString &error) {
                 if (onDone)
                   onDone({ok, ok ? printerOsTestOkMessage()
                                  : printerOsTestFailedMessage(error)});
               });
}

PrintHostUploadHandle *ThreeDPrinterOSHostClient::upload(QNetworkAccessManager *nam,
                                                         const PrintHostUploadRequest &req,
                                                         const PrintHostUploadCallbacks &callbacks) const
{
  auto *handle = new PrintHostUploadHandle();
  const auto session = std::make_shared<PrintHostUploadSession>(handle, callbacks);
  const QString filename =
      QFileInfo(req.uploadPath.isEmpty() ? req.sourcePath : req.uploadPath)
          .fileName();

  // upload (:381-524): the check_session gate (:388-392), the cloud
  // lookups (:394-417), the apiglobal/upload multipart (:452-492), the
  // file_update (:494-506) and the quickprint post action (:517-520).
  checkSession(nam, handle,
               [this, nam, req, handle, session, callbacks,
                filename](bool ok, const QString &error) {
                 if (session->isSettled())
                   return;
                 if (handle->isCancelled()) {
                   session->fireCancelled();
                   return;
                 }
                 if (!ok) {
                   // (:388-392) the raw check message.
                   session->fireError(error);
                   return;
                 }
                 // get_cloud_printer_types (:666-673): the preset-name query
                 // stays empty (the Qt pipeline carries no printer_model),
                 // so the first listed type feeds the file_update ptype.
                 postForm(nam, QStringLiteral("apiglobal/get_printer_types"),
                          QStringLiteral("session=") + m_config.apiKey,
                          [this, nam, req, handle, session, callbacks,
                           filename](bool /*typesOk*/, const QByteArray &typesBody,
                                     const QString &typesError) {
                            if (session->isSettled())
                              return;
                            QString printerTypeId;
                            const QJsonDocument typesDoc =
                                QJsonDocument::fromJson(typesBody);
                            const QJsonArray types =
                                typesDoc.object()
                                    .value(QLatin1String("message"))
                                    .toArray();
                            if (!types.isEmpty())
                              printerTypeId =
                                  types.first().toObject()
                                      .value(QLatin1String("id"))
                                      .toString();

                            if (req.sourcePath.isEmpty()) {
                              session->fireError(
                                  QObject::tr("Upload source file is missing."));
                              return;
                            }
                            auto *sourceFile = new QFile(req.sourcePath);
                            if (!sourceFile->open(QIODevice::ReadOnly)) {
                              const QString path = req.sourcePath;
                              delete sourceFile;
                              session->fireError(
                                  QObject::tr("Cannot open source file: %1")
                                      .arg(path));
                              return;
                            }
                            // The upload form (:460-471): session,
                            // upload_type_id 7, the software name, zip
                            // false, the file part. The project fields
                            // (:466-471) stay unset -- the Qt pipeline has
                            // no upload-options dialog yet.
                            auto *multiPart =
                                new QHttpMultiPart(QHttpMultiPart::FormDataType);
                            const auto addField =
                                [multiPart](const char *name, const QByteArray &value) {
                                  QHttpPart part;
                                  part.setHeader(
                                      QNetworkRequest::ContentDispositionHeader,
                                      QStringLiteral("form-data; name=\"%1\"")
                                          .arg(QLatin1String(name)));
                                  part.setBody(value);
                                  multiPart->append(part);
                                };
                            addField("session", m_config.apiKey.toUtf8());
                            addField("upload_type_id", "7");
                            addField("upload_soft_name", "OrcaSlicer");
                            addField("zip", "false");
                            QHttpPart filePart;
                            filePart.setHeader(
                                QNetworkRequest::ContentDispositionHeader,
                                QStringLiteral(
                                    "form-data; name=\"file\"; filename=\"%1\"")
                                    .arg(filename));
                            filePart.setBodyDevice(sourceFile);
                            sourceFile->setParent(multiPart);
                            multiPart->append(filePart);

                            requestPostMultiPartWithReply(
                                nam,
                                QUrl(makeUrl(QStringLiteral("apiglobal/upload"))),
                                multiPart, handle, callbacks,
                                [this, nam, req, handle, session, printerTypeId,
                                 typesError](unsigned /*status*/,
                                             const QByteArray &body) {
                                  if (session->isSettled())
                                    return;
                                  if (handle->isCancelled()) {
                                    session->fireCancelled();
                                    return;
                                  }
                                  bool result = false;
                                  QString message;
                                  printerOsParseVerdict(body, QString(), &result,
                                                        &message);
                                  if (!result) {
                                    // (:497-499) the server message.
                                    session->fireError(message);
                                    return;
                                  }
                                  const QString fileId =
                                      QJsonDocument::fromJson(body)
                                          .object()
                                          .value(QLatin1String("message"))
                                          .toObject()
                                          .value(QLatin1String("file_id"))
                                          .toString();
                                  if (fileId.isEmpty()) {
                                    // (:501-504) the missing file_id.
                                    session->fireError(
                                        QObject::tr("Error during file upload"));
                                    return;
                                  }
                                  // update_file (:675-682): fire-and-forget
                                  // (:505-516 -- a failed update is only
                                  // logged upstream). The body is built by
                                  // concatenation exactly like upstream --
                                  // multi-arg QString::arg would replace
                                  // only the first %2 occurrence.
                                  const QString updateBody =
                                      QStringLiteral("session=") + m_config.apiKey
                                      + QStringLiteral("&updates[") + fileId
                                      + QStringLiteral("][ptype]=") + printerTypeId
                                      + QStringLiteral("&updates[") + fileId
                                      + QStringLiteral("][gtype]=OrcaSlicer")
                                      + QStringLiteral("&updates[") + fileId
                                      + QStringLiteral("][zip]=false");
                                  postForm(nam,
                                           QStringLiteral("apiglobal/file_update"),
                                           updateBody,
                                           [](bool, const QByteArray &,
                                              const QString &) {},
                                           nullptr);
                                  // (:517-520) the quickprint browser open
                                  // for the non-3mf StartPrint action.
                                  if ((req.postAction & PostActionStartPrint) != 0
                                      && !req.use3mf)
                                    openExternalUrl(QUrl(makeUrl(
                                        QStringLiteral("quickprint?file_id=")
                                        + fileId)));
                                  session->fireFinished();
                                });
                          },
                          handle);
               });
  return handle;
}

} // namespace OWzx







