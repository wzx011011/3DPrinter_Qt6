// PrintHostServiceTests -- 5.2 Print Host batch A.
//
// Two real-behavior locks:
//   1. printHostCapabilitiesMatchUpstreamVirtuals: the core
//      PrintHostCapabilities table against the LIVE engine
//      Slic3r::print_config_def "host_type" definition (1:1 enum_values
//      strings) plus the per-host virtual overrides the rows encode
//      (Utils/*.hpp is_cloud / has_auto_discovery / is_logged_in /
//      get_post_upload_actions, PhysicalPrinterDialog.cpp :637 multi,
//      :639-699 default URLs, :653-725 visibility branches).
//   2. printHostConfigRoundTripsThroughPrinterPreset: the nine print-host
//      keys persist onto a user printer preset through
//      ConfigViewModel::savePrinterHostConfig, read back through
//      currentPrinterHostConfig, survive disk persistence into a fresh
//      PresetService, and refuse to overwrite a read-only system preset.
//
// No network I/O: the HTTP clients are batch B.
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

#include <libslic3r/PrintConfig.hpp>

#include "core/services/PrintHost/PrintHostCapabilities.h"
#include "PrintHostStubServer.h"
#include "core/services/PrintHost/PrintHostClient.h"
#include "core/services/PrintHost/PrintHostUploadQueue.h"
#include "core/services/PrintHost/OctoPrintHostClient.h"
#include "core/services/PrintHost/RepetierHostClient.h"
#include "core/services/PrintHost/ObicoHostClient.h"
#include "core/services/PrintHost/MoonrakerHostClient.h"
#include "core/services/PrintHost/PrusaLinkHostClient.h"
#include "core/services/PrintHost/DuetHostClient.h"
#include "core/services/PrintHost/LanRestPrintHostClients.h"
#include "core/services/PrintHost/BatchDPrintHostClients.h"
#include "core/services/PresetService.h"
#include "core/services/ProjectService.h"
#include "core/viewmodels/ConfigViewModel.h"

#include <QCryptographicHash>
#include <QEventLoop>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QTimer>

using namespace OWzx;

namespace
{

// The upstream virtual truth, verified header-by-header (see the table
// comment in PrintHostCapabilities.cpp). Keyed by config value so the test
// reads as the upstream fact sheet.
struct ExpectedRow
{
  const char *configValue;
  const char *label;
  bool browse;
  bool cloud;
  bool login;
  bool multiPrinter;
  unsigned postActions;
  PrintHostAuthKind auth;
  const char *defaultUrl;
  bool webuiHidden;
  bool caDisabled;
  bool apiKeyHidden;
  bool userPasswordSupported;
};

const ExpectedRow kExpectedRows[17] = {
    {"prusalink", "PrusaLink", true, false, false, false,
     PostActionStartPrint, PrintHostAuthKind::BasicDigest, "",
     false, false, false, true},
    {"prusaconnect", "PrusaConnect", true, false, false, false,
     PostActionStartPrint | PostActionQueuePrint, PrintHostAuthKind::ApiKeyHeader,
     "https://connect.prusa3d.com", false, false, false, false},
    {"octoprint", "Octo/Klipper", true, false, false, false,
     PostActionStartPrint, PrintHostAuthKind::ApiKeyHeader, "",
     false, false, false, false},
    {"duet", "Duet", false, false, false, false,
     PostActionStartPrint | PostActionStartSimulation, PrintHostAuthKind::ApiKeyHeader,
     "", false, false, false, false},
    {"ultimaker", "UltiMaker", false, false, false, false,
     PostActionStartPrint, PrintHostAuthKind::BasicDigest, "",
     false, true, true, true},
    {"flashair", "FlashAir", false, false, false, false,
     PostActionNone, PrintHostAuthKind::ApiKeyHeader, "",
     false, false, false, false},
    {"astrobox", "AstroBox", true, false, false, false,
     PostActionStartPrint, PrintHostAuthKind::ApiKeyHeader, "",
     false, false, false, false},
    {"repetier", "Repetier", false, false, false, true,
     PostActionStartPrint, PrintHostAuthKind::ApiKeyHeader, "",
     false, false, false, false},
    {"mks", "MKS", false, false, false, false,
     PostActionStartPrint, PrintHostAuthKind::ApiKeyHeader, "",
     false, false, false, false},
    {"esp3d", "ESP3D", false, false, false, false,
     PostActionStartPrint, PrintHostAuthKind::ApiKeyHeader, "",
     false, false, false, false},
    {"crealityprint", "CrealityPrint", true, false, false, false,
     PostActionStartPrint, PrintHostAuthKind::Bearer, "",
     false, false, false, false},
    {"obico", "Obico", false, true, false, true,
     PostActionStartPrint, PrintHostAuthKind::Bearer, "https://app.obico.io",
     false, false, false, false},
    {"flashforge", "Flashforge", true, false, false, false,
     PostActionStartPrint, PrintHostAuthKind::ApiKeyHeader, "",
     false, false, false, false},
    {"simplyprint", "SimplyPrint", false, true, true, false,
     PostActionQueuePrint, PrintHostAuthKind::Bearer,
     "https://simplyprint.io/panel", true, true, true, false},
    {"elegoolink", "Elegoo Link", false, false, false, false,
     PostActionStartPrint, PrintHostAuthKind::ApiKeyHeader, "",
     false, false, false, false},
    {"3dprinteros", "3DPrinterOS", false, true, true, false,
     PostActionNone, PrintHostAuthKind::Bearer,
     "https://cloud.3dprinteros.com", true, false, true, false},
    {"moonraker", "Moonraker (Klipper)", false, false, false, false,
     PostActionStartPrint, PrintHostAuthKind::ApiKeyHeader, "",
     false, false, false, false},
};

} // namespace

class PrintHostServiceTests final : public QObject
{
  Q_OBJECT

private slots:
  void printHostCapabilitiesMatchUpstreamVirtuals();
  void printHostConfigRoundTripsThroughPrinterPreset();
  // 5.2 Print Host batch B: the D1 async clients over a loopback stub.
  void sharedHelpersMatchUpstreamErrorAndUrlSemantics();
  void octoprintTestValidatesApiAndTextFields();
  void octoprintTestReportsHttpErrorWithBody();
  void octoprintUploadMultipartFieldsAuthAndPreTest();
  void octoprintUploadProgressAndCancel();
  void loopbackStubDisconnectsPendingRequestOnDestruction();
  void repetierGetPrintersRosterAndErrors();
  void repetierUploadFormFields();
  void obicoGetPrintersRosterAndBearerAuth();
  void obicoUploadPrinterIdFromPort();
  void uploadQueueStatesAndRemoveSource();
  void applyPrintHostCaFileLoadsCertificate();
  // 5.2 Print Host batch C: the LAN/REST clients over the loopback stubs.
  void moonrakerTestUploadAndJsonStartPrint();
  void prusaLinkPostPutAndAuthModes();
  void prusaConnectToPrintToQueueFields();
  void duetRrfDsfAndSimulationFlows();
  void astroBoxTestAndUploadMultipart();
  void crealityPrintProbeUploadAndWebsocketStart();
  void mksUploadConsoleStartAndCancel();
  void esp3dUploadAndCommandStart();
  void flashAirPrepareDirUploadSequence();
  // 5.2 Print Host batch D: the last five clients close the 17/17 parity.
  void ultiMakerDigestTestUploadAndCancel();
  void flashforgeLocalApiAndSerialConsole();
  void elegooLinkOctoCcAndCc2Paths();
  void simplyPrintTokenInfoAndTempUpload();
  void threeDPrinterOsCheckSessionUploadAndQuickPrint();
  // Batch 1 F1B regressions: Flashforge raw bytes, queue sync-fail safety,
  // and Digest auth isolation across hosts on a shared NAM.
  void flashforgeSerialPreservesRawBytesOver12KB();
  void uploadQueueSyncFailureQueuesNextAndCancelsSafely();
  void digestAuthDoesNotLeakAcrossHostsOnSharedNam();
};

// ── Batch-C loopback stub helpers (local to this TU so the shared
// PrintHostStubServer.h stays untouched) ────────────────────────────────────

// Like StubHttpServer, but routes match by "METHOD pathPrefix" -- the Duet /
// MKS / FlashAir queries carry per-run timestamps and encoded temp paths,
// so exact route keys cannot be precomputed. Unmatched requests answer 404
// (a routing regression fails loudly, unlike the permissive default of the
// shared stub). An optional digest challenge mode emulates the PrusaLink
// HTTP-digest handshake (OctoPrint.cpp:597).
class PrefixHttpServer : public QObject
{
public:
  struct Response
  {
    int status = 200;
    QByteArray body;
  };

  QHash<QString, Response> routes; // "METHOD pathPrefix" -> response
  QStringList silentPaths;         // prefix-matched, never answered
  QStringList requestPaths;
  QList<QByteArray> requestHeads;
  QList<QByteArray> requestBodies;
  bool digestAuth = false; // 401 + Digest challenge until Authorization seen
  bool sawAuthorization = false;

private:
  QSet<QTcpSocket *> recorded_;
public:

  bool start()
  {
    if (!server_.listen(QHostAddress::LocalHost))
      return false;
    connect(&server_, &QTcpServer::newConnection, this, [this]() {
      QTcpSocket *socket = server_.nextPendingConnection();
      connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
        buffer_[socket] += socket->readAll();
        consume(socket);
      });
      connect(socket, &QTcpSocket::disconnected, this, [this, socket]() {
        buffer_.remove(socket);
        recorded_.remove(socket);
        socket->deleteLater();
      });
    });
    return true;
  }

  QString baseUrl() const
  {
    return QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort());
  }

private:
  void consume(QTcpSocket *socket)
  {
    const QByteArray &buf = buffer_[socket];
    const int headEnd = buf.indexOf("\r\n\r\n");
    if (headEnd < 0)
      return;
    const QByteArray head = buf.left(headEnd + 4);
    int contentLength = 0;
    for (const QByteArray &line : head.split('\n')) {
      if (line.toLower().startsWith("content-length:"))
        contentLength = line.mid(15).trimmed().toInt();
    }
    if (buf.mid(headEnd + 4).size() < contentLength)
      return; // wait for the remaining body chunks

    const QString requestLine = QString::fromLatin1(head.split('\n').value(0)).trimmed();
    const QString path = requestLine.section(' ', 1, 1);
    const QString method = requestLine.section(' ', 0, 0);
    if (!recorded_.contains(socket)) {
      // Record once per request: chunked uploads re-enter consume() while
      // the body streams in (the silent routes never clear the buffer).
      recorded_.insert(socket);
      requestPaths.push_back(path);
      requestHeads.push_back(head);
      requestBodies.push_back(buf.mid(headEnd + 4));
      if (head.contains("Authorization:"))
        sawAuthorization = true;
    }

    QByteArray out;
    if (digestAuth && !head.contains("Authorization:")) {
      // A fresh nonce per challenge; Qt's QAuthenticator computes the
      // RFC2617 response for the retry.
      const QString nonce = QString::fromLatin1(
          QCryptographicHash::hash(
              QByteArray::number(QRandomGenerator::global()->generate()), QCryptographicHash::Md5)
              .toHex());
      out = "HTTP/1.1 401 Unauthorized\r\n"
            "WWW-Authenticate: Digest realm=\"wzx-test\", qop=\"auth\", "
            "nonce=\"" + nonce.toLatin1() + "\", opaque=\"deadbeef\"\r\n"
            "Content-Length: 0\r\nConnection: close\r\n\r\n";
      socket->write(out);
      socket->disconnectFromHost();
      buffer_.remove(socket);
      recorded_.remove(socket);
      return;
    }

    for (const QString &candidate : silentPaths)
      if (path.startsWith(candidate))
        return; // keep pending: the caller drives the cancel

    const QString prefix = method + QLatin1Char(' ') + path;
    Response response{404, QByteArray("no such route")};
    for (auto it = routes.constBegin(); it != routes.constEnd(); ++it) {
      if (prefix.startsWith(it.key())) {
        response = it.value();
        break;
      }
    }
    out = "HTTP/1.1 " + QByteArray::number(response.status) + " OK\r\n"
          "Content-Type: application/json\r\n"
          "Content-Length: " + QByteArray::number(response.body.size()) + "\r\n"
          "Connection: close\r\n\r\n" + response.body;
    socket->write(out);
    socket->disconnectFromHost();
    buffer_.remove(socket);
    recorded_.remove(socket);
  }

  QHash<QTcpSocket *, QByteArray> buffer_;
  QTcpServer server_;
};

// The MKS telnet-like console (TCPConsole done string "ok"): echoes "ok"
// for every received command line and records them.
class MksConsoleServer : public QObject
{
public:
  QStringList commands;

  bool start()
  {
    if (!server_.listen(QHostAddress::LocalHost))
      return false;
    connect(&server_, &QTcpServer::newConnection, this, [this]() {
      QTcpSocket *socket = server_.nextPendingConnection();
      sockets_.push_back(socket);
      connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() {
        buffer_[socket] += socket->readAll();
        int newline;
        while ((newline = buffer_[socket].indexOf('\n')) >= 0) {
          commands.push_back(QString::fromUtf8(buffer_[socket].left(newline)));
          buffer_[socket].remove(0, newline + 1);
          socket->write("ok\n");
        }
      });
      connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
    });
    return true;
  }

  quint16 port() const { return server_.serverPort(); }

private:
  QTcpServer server_;
  QList<QTcpSocket *> sockets_;
  QHash<QTcpSocket *, QByteArray> buffer_;
};

// The CrealityPrint WebSocket peer (port 9999 upstream): completes the
// RFC6455 handshake, records client frames, sends text frames.
class WsServer : public QObject
{
public:
  QStringList received;
  std::function<void(QTcpSocket *, const QString &)> onTextFrame;

  bool start()
  {
    if (!server_.listen(QHostAddress::LocalHost))
      return false;
    connect(&server_, &QTcpServer::newConnection, this, [this]() {
      QTcpSocket *socket = server_.nextPendingConnection();
      sockets_.push_back(socket);
      connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
        QByteArray &buf = buffer_[socket];
        buf += socket->readAll();
        if (!handshaken_.value(socket, false)) {
          const int headEnd = buf.indexOf("\r\n\r\n");
          if (headEnd < 0)
            return;
          const QByteArray head = buf.left(headEnd);
          const int keyAt = head.indexOf("Sec-WebSocket-Key: ");
          if (keyAt < 0)
            return;
          const int keyEnd = head.indexOf("\r\n", keyAt);
          const QByteArray key = head.mid(keyAt + int(strlen("Sec-WebSocket-Key: ")),
                                          keyEnd - keyAt - int(strlen("Sec-WebSocket-Key: ")));
          const QByteArray accept =
              QCryptographicHash::hash(
                  key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", QCryptographicHash::Sha1)
                  .toBase64();
          socket->write("HTTP/1.1 101 Switching Protocols\r\n"
                        "Upgrade: websocket\r\nConnection: Upgrade\r\n"
                        "Sec-WebSocket-Accept: " + accept + "\r\n\r\n");
          buf.remove(0, headEnd + 4);
          handshaken_[socket] = true;
        }
        consumeFrames(socket);
      });
      connect(socket, &QTcpSocket::disconnected, this, [this, socket]() {
        sockets_.removeAll(socket);
        handshaken_.remove(socket);
        buffer_.remove(socket);
        socket->deleteLater();
      });
    });
    return true;
  }

  quint16 port() const { return server_.serverPort(); }

  void sendText(QTcpSocket *socket, const QString &text)
  {
    if (!socket)
      return;
    const QByteArray payload = text.toUtf8();
    QByteArray frame;
    frame += char(0x81); // FIN + text
    if (payload.size() < 126) {
      frame += char(payload.size());
    } else {
      frame += char(126);
      const quint16 len = quint16(payload.size());
      frame += char(len >> 8);
      frame += char(len & 0xFF);
    }
    frame += payload;
    socket->write(frame);
  }

  QTcpSocket *lastSocket() const { return sockets_.isEmpty() ? nullptr : sockets_.last(); }

private:
  void consumeFrames(QTcpSocket *socket)
  {
    QByteArray &buf = buffer_[socket];
    for (;;) {
      if (buf.size() < 2)
        return;
      const quint8 byte0 = quint8(buf.at(0));
      const quint8 byte1 = quint8(buf.at(1));
      const bool masked = (byte1 & 0x80) != 0;
      int length = byte1 & 0x7F;
      int offset = 2;
      if (length == 126) {
        if (buf.size() < 4)
          return;
        length = (quint8(buf.at(2)) << 8) | quint8(buf.at(3));
        offset = 4;
      }
      QByteArray mask;
      if (masked) {
        if (buf.size() < offset + 4)
          return;
        mask = buf.mid(offset, 4);
        offset += 4;
      }
      if (buf.size() < offset + length)
        return;
      QByteArray payload = buf.mid(offset, length);
      if (masked)
        for (int i = 0; i < payload.size(); ++i)
          payload[i] = char(payload.at(i) ^ mask.at(i % 4));
      buf.remove(0, offset + length);
      if ((byte0 & 0x0F) == 0x1 && !payload.isEmpty()) {
        const QString text = QString::fromUtf8(payload);
        received.push_back(text);
        if (onTextFrame)
          onTextFrame(socket, text);
      }
    }
  }

  QList<QTcpSocket *> sockets_;
  QHash<QTcpSocket *, bool> handshaken_;
  QHash<QTcpSocket *, QByteArray> buffer_;
  QTcpServer server_;
};

// The MKS client with the loopback console port (upstream hardcodes 8080;
// the protected seam keeps production behavior and lets the test bind a
// random port).
class TestMksHostClient final : public MksHostClient
{
public:
  using MksHostClient::MksHostClient;
  QString consolePortValue;

protected:
  QString consolePort() const override { return consolePortValue; }
};

// The CrealityPrint client with the loopback WebSocket port (upstream
// hardcodes 9999, WsSettings :68).
class TestCrealityPrintHostClient final : public CrealityPrintHostClient
{
public:
  using CrealityPrintHostClient::CrealityPrintHostClient;
  QString wsPortValue = QStringLiteral("9999");

protected:
  QString webSocketPort() const override { return wsPortValue; }
};

// The batch-D clients with the loopback seams (the production defaults keep
// the upstream constants; the seams exist for the stub servers only).
class TestFlashforgeHostClient final : public FlashforgeHostClient
{
public:
  using FlashforgeHostClient::FlashforgeHostClient;
  QString serialNumberValue;
  QString consolePortValue = QStringLiteral("8899");
  QString localApiPortValue = QStringLiteral("8898");

protected:
  QString serialNumber() const override { return serialNumberValue; }
  QString consolePort() const override { return consolePortValue; }
  QString localApiPort() const override { return localApiPortValue; }
};

class TestElegooLinkHostClient final : public ElegooLinkHostClient
{
public:
  using ElegooLinkHostClient::ElegooLinkHostClient;
  QString printerModelValue;
  QString wsPortValue = QStringLiteral("3030");

protected:
  QString printerModel() const override { return printerModelValue; }
  QString webSocketPort() const override { return wsPortValue; }
};

class TestSimplyPrintHostClient final : public SimplyPrintHostClient
{
public:
  using SimplyPrintHostClient::SimplyPrintHostClient;
  QString apiBaseValue;
  QString homeBaseValue;
  mutable QStringList openedUrls;

protected:
  QString apiBaseUrl() const override { return apiBaseValue; }
  QString homeBaseUrl() const override { return homeBaseValue; }
  void openImportUrl(const QUrl &url) const override
  {
    openedUrls.push_back(url.toString());
  }
};

class TestThreeDPrinterOSHostClient final : public ThreeDPrinterOSHostClient
{
public:
  using ThreeDPrinterOSHostClient::ThreeDPrinterOSHostClient;
  mutable QStringList openedUrls;

protected:
  void openExternalUrl(const QUrl &url) const override
  {
    openedUrls.push_back(url.toString());
  }
};

// makeHostUrl / formatPrintHostError / printHostErrCodeFromBody against the
// upstream PrintHost.cpp / OctoPrint.cpp:517-528 semantics.

void PrintHostServiceTests::printHostCapabilitiesMatchUpstreamVirtuals()
{
  // 1:1 against the LIVE engine definition: the table's config strings and
  // labels must equal the host_type def's enum_values / enum_labels in the
  // same order (PrintConfig.cpp:5759-5799), and the enum must carry exactly
  // 17 values.
  const Slic3r::ConfigOptionDef *def = Slic3r::print_config_def.get("host_type");
  QVERIFY2(def != nullptr, "the engine print_config_def must define host_type");
  QCOMPARE(int(def->enum_values.size()), 17);
  QCOMPARE(int(def->enum_labels.size()), 17);

  const QStringList configValues = hostTypeConfigValues();
  QCOMPARE(configValues.size(), 17);
  const QVector<PrintHostCapabilities> &table = allCapabilities();
  QCOMPARE(table.size(), 17);
  for (int i = 0; i < 17; ++i) {
    QCOMPARE(configValues.at(i), QString::fromStdString(def->enum_values[size_t(i)]));
    QCOMPARE(table.at(i).configValue, QString::fromStdString(def->enum_values[size_t(i)]));
    QCOMPARE(table.at(i).displayLabel, QString::fromStdString(def->enum_labels[size_t(i)]));
  }

  // Every row against the verified upstream virtual truth.
  for (const ExpectedRow &expected : kExpectedRows) {
    const PrintHostType type = hostTypeFromConfigValue(QString::fromLatin1(expected.configValue));
    const PrintHostCapabilities &caps = capabilities(type);
    QCOMPARE(caps.configValue, QString::fromLatin1(expected.configValue));
    QCOMPARE(caps.displayLabel, QString::fromLatin1(expected.label));
    QCOMPARE(caps.browse, expected.browse);
    QCOMPARE(caps.cloud, expected.cloud);
    QCOMPARE(caps.login, expected.login);
    QCOMPARE(caps.multiPrinter, expected.multiPrinter);
    QCOMPARE(caps.canTest, true);
    QCOMPARE(unsigned(caps.postActions), expected.postActions);
    QVERIFY(caps.auth == expected.auth);
    QCOMPARE(caps.defaultUrl, QString::fromLatin1(expected.defaultUrl));
    QCOMPARE(caps.webuiHidden, expected.webuiHidden);
    QCOMPARE(caps.caDisabled, expected.caDisabled);
    QCOMPARE(caps.apiKeyHidden, expected.apiKeyHidden);
    QCOMPARE(caps.userPasswordSupported, expected.userPasswordSupported);
    // D1 batch B + batch C + batch D: every one of the 17 hosts carries a
    // real async client now (batch D landed UltiMaker / Flashforge /
    // SimplyPrint / ElegooLink / ThreeDPrinterOS).
    QCOMPARE(caps.implemented, true);
    // Round-trip: config string -> enum -> config string.
    QCOMPARE(configValueForHostType(type), QString::fromLatin1(expected.configValue));
  }

  // multiPrinter is true ONLY for Repetier and Obico (upstream
  // PhysicalPrinterDialog.cpp:637).
  int multiCount = 0;
  for (const PrintHostCapabilities &caps : table) {
    if (caps.multiPrinter) {
      ++multiCount;
      QVERIFY(caps.type == PrintHostType::Repetier || caps.type == PrintHostType::Obico);
    }
  }
  QCOMPARE(multiCount, 2);

  // The batch-D rollout: ALL 17 of the 17 rows carry a real client.
  int implementedCount = 0;
  for (const PrintHostCapabilities &caps : table)
    if (caps.implemented)
      ++implementedCount;
  QCOMPARE(implementedCount, 17);

  // Unknown config strings coerce to the engine default htOctoPrint
  // (PrintConfig.cpp:5800).
  QCOMPARE(hostTypeFromConfigValue(QStringLiteral("no-such-host")), PrintHostType::OctoPrint);
  QCOMPARE(hostTypeFromConfigValue(QString()), PrintHostType::OctoPrint);
}

void PrintHostServiceTests::printHostConfigRoundTripsThroughPrinterPreset()
{
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString scratchDir = tempDir.path();

  const QVariantMap hostValues{
      {QStringLiteral("host_type"), QStringLiteral("repetier")},
      {QStringLiteral("print_host"), QStringLiteral("http://192.168.1.42")},
      {QStringLiteral("print_host_webui"), QStringLiteral("http://192.168.1.42/")},
      {QStringLiteral("printhost_authorization_type"), 0},
      {QStringLiteral("printhost_apikey"), QStringLiteral("key-abc-123")},
      {QStringLiteral("printhost_cafile"), QStringLiteral("/etc/ssl/host.crt")},
      {QStringLiteral("printhost_user"), QStringLiteral("maker")},
      {QStringLiteral("printhost_password"), QStringLiteral("pass-456")},
      {QStringLiteral("printhost_port"), QStringLiteral("prusa-i3")},
  };

  PresetService preset;
  ProjectService project;
  preset.setUserPresetDir(scratchDir);
  ConfigViewModel config(&preset, &project);

  // New user printer preset: the nine keys ride the created preset and the
  // selection moves to it.
  QVERIFY2(config.savePrinterHostConfig(QStringLiteral("HostTest Printer"), hostValues),
           qPrintable(config.lastPresetError()));
  QCOMPARE(config.currentPrinterPreset(), QStringLiteral("HostTest Printer"));

  // Read-back: every value hydrates exactly (host_type normalized to the
  // engine config string, auth index kept).
  {
    const QVariantMap readBack = config.currentPrinterHostConfig();
    for (auto it = hostValues.constBegin(); it != hostValues.constEnd(); ++it)
      QCOMPARE(readBack.value(it.key()), it.value());
  }

  // In-place update on the same user preset: only the host keys change and
  // the read-back follows.
  QVariantMap updated = hostValues;
  updated.insert(QStringLiteral("print_host"), QStringLiteral("http://10.0.0.7"));
  updated.insert(QStringLiteral("printhost_apikey"), QStringLiteral("key-two"));
  QVERIFY2(config.savePrinterHostConfig(QStringLiteral("HostTest Printer"), updated),
           qPrintable(config.lastPresetError()));
  {
    const QVariantMap readBack = config.currentPrinterHostConfig();
    QCOMPARE(readBack.value(QStringLiteral("print_host")).toString(),
             QStringLiteral("http://10.0.0.7"));
    QCOMPARE(readBack.value(QStringLiteral("printhost_apikey")).toString(),
             QStringLiteral("key-two"));
    // The untouched keys survive the in-place save.
    QCOMPARE(readBack.value(QStringLiteral("printhost_port")).toString(),
             QStringLiteral("prusa-i3"));
  }

  // Read-only system preset refusal: the builtin printer preset must not
  // change and the error must surface through lastPresetError.
  const QStringList builtinPrinters = preset.presetNamesForCategory(PresetService::PrinterCat);
  QString readOnlyName;
  for (const QString &name : builtinPrinters) {
    if (preset.isReadOnlyPreset(name)) {
      readOnlyName = name;
      break;
    }
  }
  QVERIFY2(!readOnlyName.isEmpty(), "a read-only builtin printer preset must exist");
  {
    const QHash<QString, QVariant> before = preset.presetValues(readOnlyName);
    QVERIFY(!config.savePrinterHostConfig(readOnlyName, hostValues));
    QVERIFY2(!config.lastPresetError().isEmpty(),
             "the refusal must surface through lastPresetError");
    const QHash<QString, QVariant> after = preset.presetValues(readOnlyName);
    QCOMPARE(after.size(), before.size());
    for (auto it = before.constBegin(); it != before.constEnd(); ++it)
      QVERIFY2(after.contains(it.key()) && after.value(it.key()) == it.value(),
               qPrintable(QStringLiteral("read-only key %1 must not change").arg(it.key())));
  }

  // Unknown host_type is rejected instead of silently coercing.
  QVariantMap badType = hostValues;
  badType.insert(QStringLiteral("host_type"), QStringLiteral("no-such-host"));
  QVERIFY(!config.savePrinterHostConfig(QStringLiteral("HostTest Bad"), badType));
  QVERIFY(!config.lastPresetError().isEmpty());
  QVERIFY(!preset.hasPreset(QStringLiteral("HostTest Bad")));

  // Disk persistence: a fresh service stack reading the same user dir must
  // hydrate the same nine values (the preset file really landed on disk).
  PresetService reopened;
  reopened.setUserPresetDir(scratchDir);
  QVERIFY2(reopened.hasPreset(QStringLiteral("HostTest Printer")),
           "the user preset must persist into the scratch preset dir");
  ConfigViewModel freshConfig(&reopened, &project);
  {
    const QHash<QString, QVariant> persisted =
        reopened.presetValues(QStringLiteral("HostTest Printer"));
    // The persisted state carries the in-place updated keys.
    for (auto it = updated.constBegin(); it != updated.constEnd(); ++it) {
      const QString key = it.key();
      if (key == QLatin1String("printhost_authorization_type")) {
        // Stored in the upstream enum string form ("key"/"user").
        const QVariant stored = persisted.value(key);
        const QString storedText = stored.userType() == QMetaType::Int
                                       ? (stored.toInt() == 1 ? QStringLiteral("user")
                                                              : QStringLiteral("key"))
                                       : stored.toString();
        QVERIFY2(storedText == QStringLiteral("key"),
                 qPrintable(QStringLiteral("auth type stored as %1").arg(storedText)));
        continue;
      }
      QCOMPARE(persisted.value(key).toString(), it.value().toString());
    }
  }
  // And the fresh viewmodel hydrates the same map after selecting the
  // persisted preset.
  freshConfig.setCurrentPrinterPreset(QStringLiteral("HostTest Printer"));
  const QVariantMap freshRead = freshConfig.currentPrinterHostConfig();
  QCOMPARE(freshRead.value(QStringLiteral("print_host")).toString(),
           QStringLiteral("http://10.0.0.7"));
  QCOMPARE(freshRead.value(QStringLiteral("host_type")).toString(),
           QStringLiteral("repetier"));
  QCOMPARE(freshRead.value(QStringLiteral("printhost_port")).toString(),
           QStringLiteral("prusa-i3"));
}

void PrintHostServiceTests::sharedHelpersMatchUpstreamErrorAndUrlSemantics()
{
  QCOMPARE(makeHostUrl(QStringLiteral("http://host:8080"), QStringLiteral("api/version")),
           QStringLiteral("http://host:8080/api/version"));
  QCOMPARE(makeHostUrl(QStringLiteral("http://host:8080/"), QStringLiteral("api/version")),
           QStringLiteral("http://host:8080/api/version"));
  QCOMPARE(makeHostUrl(QStringLiteral("192.168.1.5"), QStringLiteral("x")),
           QStringLiteral("http://192.168.1.5/x"));

  QCOMPARE(formatPrintHostError(500, QStringLiteral("boom"), QNetworkReply::NoError, QString()),
           QStringLiteral("HTTP 500: boom"));
  const QString timeout = formatPrintHostError(0, QString(), QNetworkReply::TimeoutError, QStringLiteral("x"));
  QVERIFY2(timeout.contains(QStringLiteral("timed out")), qPrintable(timeout));
  const QString dns = formatPrintHostError(0, QString(), QNetworkReply::HostNotFoundError, QStringLiteral("x"));
  QVERIFY2(dns.contains(QStringLiteral("Hostname/IP/URL could not be parsed")), qPrintable(dns));
  const QString reset = formatPrintHostError(0, QString(), QNetworkReply::RemoteHostClosedError, QStringLiteral("x"));
  QVERIFY2(reset.contains(QStringLiteral("interrupted")), qPrintable(reset));

  QCOMPARE(printHostErrCodeFromBody(QByteArray("{\"err\": 42}")), 42);
  QCOMPARE(printHostErrCodeFromBody(QByteArray("{\"ok\": true}")), 0);
  QCOMPARE(printHostErrCodeFromBody(QByteArray("not json")), -1);
}

void PrintHostServiceTests::octoprintTestValidatesApiAndTextFields()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  const QString url = stub.baseUrl();
  stub.routes.insert(QStringLiteral("GET /api/version"),
                     StubHttpServer::Response{200, QByteArray("{\"api\": \"1.0\", \"text\": \"OctoPrint 1.9.3\"}")});
  QNetworkAccessManager nam;

  // The happy path: 200 + api key + text starting with OctoPrint.
  {
    OWzx::PrintHostConfig config;
    config.url = url;
    config.apiKey = QStringLiteral("key-1");
    OctoPrintHostClient client(config);
    PrintHostTestOutcome outcome;
    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      outcome = o;
      loop.quit();
    });
    loop.exec();
    QVERIFY(outcome.ok);
    QCOMPARE(outcome.message, QStringLiteral("Connection to OctoPrint is working correctly."));
    QVERIFY(checkPathIn(stub.requestPaths, QStringLiteral("/api/version")));
  }
  // Mismatched text (:238-242).
  {
    stub.routes[QStringLiteral("GET /api/version")] =
        StubHttpServer::Response{200, QByteArray("{\"api\": \"1.0\", \"text\": \"Klipper\"}")};
    OWzx::PrintHostConfig config;
    config.url = url;
    config.apiKey = QStringLiteral("key-1");
    OctoPrintHostClient client(config);
    PrintHostTestOutcome outcome;
    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      outcome = o;
      loop.quit();
    });
    loop.exec();
    QVERIFY(!outcome.ok);
    QVERIFY2(outcome.message.contains(QStringLiteral("Mismatched type of print host: Klipper")),
             qPrintable(outcome.message));
    QVERIFY2(outcome.message.contains(QStringLiteral("Could not connect to OctoPrint")),
             qPrintable(outcome.message));
  }
  // Non-JSON body (:244-247).
  {
    stub.routes[QStringLiteral("GET /api/version")] =
        StubHttpServer::Response{200, QByteArray("this is not json")};
    OWzx::PrintHostConfig config;
    config.url = url;
    OctoPrintHostClient client(config);
    PrintHostTestOutcome outcome;
    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      outcome = o;
      loop.quit();
    });
    loop.exec();
    QVERIFY(!outcome.ok);
    QVERIFY2(outcome.message.contains(QStringLiteral("Could not parse server response.")),
             qPrintable(outcome.message));
  }
  // Missing "api" key: fails without a reason text (:233-236).
  {
    stub.routes[QStringLiteral("GET /api/version")] =
        StubHttpServer::Response{200, QByteArray("{\"text\": \"OctoPrint\"}")};
    OWzx::PrintHostConfig config;
    config.url = url;
    OctoPrintHostClient client(config);
    PrintHostTestOutcome outcome;
    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      outcome = o;
      loop.quit();
    });
    loop.exec();
    QVERIFY(!outcome.ok);
  }
}

void PrintHostServiceTests::octoprintTestReportsHttpErrorWithBody()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  stub.routes.insert(QStringLiteral("GET /api/version"),
                     StubHttpServer::Response{500, QByteArray("server on fire")});
  QNetworkAccessManager nam;
  OWzx::PrintHostConfig config;
  config.url = stub.baseUrl();
  OctoPrintHostClient client(config);
  PrintHostTestOutcome outcome;
  QEventLoop loop;
  QTimer::singleShot(5000, &loop, &QEventLoop::quit);
  client.test(&nam, [&](const PrintHostTestOutcome &o) {
    outcome = o;
    loop.quit();
  });
  loop.exec();
  QVERIFY(!outcome.ok);
  // format_error (PrintHost.cpp:202): "HTTP %u: %s" wrapped in the failed
  // message.
  QVERIFY2(outcome.message.contains(QStringLiteral("HTTP 500: server on fire")),
           qPrintable(outcome.message));
}

void PrintHostServiceTests::octoprintUploadMultipartFieldsAuthAndPreTest()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  const QString url = stub.baseUrl();
  stub.routes.insert(QStringLiteral("GET /api/version"),
                     StubHttpServer::Response{200, QByteArray("{\"api\": \"1.0\", \"text\": \"OctoPrint 1.9.3\"}")});
  stub.routes.insert(QStringLiteral("POST /api/files/local"),
                     StubHttpServer::Response{201, QByteArray("{}")});

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString source = tempDir.filePath(QStringLiteral("job.gcode"));
  QFile sourceFile(source);
  QVERIFY(sourceFile.open(QIODevice::WriteOnly));
  sourceFile.write(QByteArray(2048, 'a'));
  sourceFile.close();

  QNetworkAccessManager nam;
  OWzx::PrintHostConfig config;
  config.url = url;
  config.apiKey = QStringLiteral("up-key");
  OctoPrintHostClient client(config);

  OWzx::PrintHostUploadRequest req;
  req.sourcePath = source;
  req.uploadPath = QDir::temp().filePath(QStringLiteral("up/job.gcode"));
  req.postAction = PostActionStartPrint;
  req.use3mf = true;
  req.plateIndex = 3;

  QPointer<PrintHostUploadHandle> handle;
  QEventLoop loop;
  bool finished = false;
  QString errorText;
  QTimer::singleShot(8000, &loop, &QEventLoop::quit);
  handle = client.upload(&nam, req,
                         PrintHostUploadCallbacks{
                             [](int) {},
                             [&] {
                               finished = true;
                               loop.quit();
                             },
                             [&](const QString &e) {
                               errorText = e;
                               loop.quit();
                             },
                             [] {}});
  loop.exec();
  QVERIFY2(finished, qPrintable(errorText));
  // The terminal callback deleteLater()s the handle: flush the deferred
  // delete before asserting.
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QVERIFY(handle.isNull()); // the handle deletes itself on completion

  // Pre-test order: /api/version FIRST, the POST second (:418-422).
  const int testIdx = stub.requestPaths.indexOf(QStringLiteral("/api/version"));
  const int uploadIdx = stub.requestPaths.indexOf(QStringLiteral("/api/files/local"));
  QVERIFY2(testIdx >= 0 && uploadIdx > testIdx,
           "the upload must pre-test before posting");
  const QByteArray head = stub.requestHeads.at(uploadIdx);
  QVERIFY2(head.contains("X-Api-Key: up-key"), "the POST carries the api key");
  const QByteArray body = stub.requestBodies.at(uploadIdx);
  QCOMPARE(multiPartFieldValue(body, "print"), QByteArray("true"));
  // path = the TARGET parent directory (upload_path.parent_path()).
  QVERIFY2(multiPartFieldValue(body, "path")
               == QDir::temp().filePath(QStringLiteral("up")).toUtf8(),
           qPrintable(QString::fromUtf8(multiPartFieldValue(body, "path"))));
  // plateindex rides only for multi-plate 3mf uploads (1-based value).
  QCOMPARE(multiPartFieldValue(body, "plateindex"), QByteArray("3"));
  // The file part field name is "file" with the target basename.
  QVERIFY2(multiPartHasFilePart(body, "file", QStringLiteral("job.gcode")),
           "the file part must be named 'file'");
  QVERIFY(multiPartFieldValue(body, "print") != QByteArray("<file>"));
}

void PrintHostServiceTests::octoprintUploadProgressAndCancel()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  stub.routes.insert(QStringLiteral("GET /api/version"),
                     StubHttpServer::Response{200, QByteArray("{\"api\": \"1.0\", \"text\": \"OctoPrint\"}")});
  // The POST stays pending: the upload sits in flight until cancelled.
  stub.silentPaths.push_back(QStringLiteral("/api/files/local"));

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString source = tempDir.filePath(QStringLiteral("big.gcode"));
  QFile sourceFile(source);
  QVERIFY(sourceFile.open(QIODevice::WriteOnly));
  sourceFile.write(QByteArray(4 * 1024 * 1024, 'b'));
  sourceFile.close();

  QNetworkAccessManager nam;
  OWzx::PrintHostConfig config;
  config.url = stub.baseUrl();
  OctoPrintHostClient client(config);
  OWzx::PrintHostUploadRequest req;
  req.sourcePath = source;
  req.uploadPath = source;

  QPointer<PrintHostUploadHandle> handle;
  QEventLoop loop;
  int lastPercent = -1;
  bool finished = false;
  bool errored = false;
  bool cancelled = false;
  int cancelledCallbacks = 0;
  auto progressCb = [&](int percent) {
    lastPercent = percent;
    if (percent >= 1 && !cancelled) {
      // Cancel mid-upload; the pending stub never answers.
      cancelled = true;
      if (handle)
        handle->cancel();
    }
  };
  QTimer::singleShot(15000, &loop, &QEventLoop::quit);
  handle = client.upload(&nam, req,
                         PrintHostUploadCallbacks{
                             progressCb,
                             [&] {
                               finished = true;
                               loop.quit();
                             },
                             [&](const QString &) {
                               errored = true;
                               loop.quit();
                             },
                             [&] {
                               ++cancelledCallbacks;
                               loop.quit();
                             }});
  loop.exec();
  QVERIFY2(cancelled, "the upload must have reached progress before the cancel");
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QVERIFY(handle.isNull());
  QCOMPARE(cancelledCallbacks, 1);
  QVERIFY2(!finished, "a cancelled upload must never report finished");
  QVERIFY2(!errored, "a cancelled upload must never report an error");
}

void PrintHostServiceTests::loopbackStubDisconnectsPendingRequestOnDestruction()
{
  QTcpSocket peer;
  peer.setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
  {
    StubHttpServer stub;
    QVERIFY(stub.start());
    stub.silentPaths.push_back(QStringLiteral("/pending"));
    const auto port = quint16(QUrl(stub.baseUrl()).port());
    peer.connectToHost(QHostAddress::LocalHost, port);
    QTRY_COMPARE_WITH_TIMEOUT(peer.state(), QAbstractSocket::ConnectedState, 5000);

    const QByteArray request = "POST /pending HTTP/1.1\r\n"
                               "Host: localhost\r\nContent-Length: 4\r\n\r\ndata";
    QCOMPARE(peer.write(request), qint64(request.size()));
    QTRY_COMPARE_WITH_TIMEOUT(stub.requestPaths, QStringList{QStringLiteral("/pending")}, 5000);
    QCOMPARE(stub.requestBodies, QList<QByteArray>{QByteArray("data")});
    QVERIFY(!stub.respondedToUpload);
    QCOMPARE(peer.state(), QAbstractSocket::ConnectedState);
  } // The server still owns the connected socket when it is destroyed.
  QTRY_COMPARE_WITH_TIMEOUT(peer.state(), QAbstractSocket::UnconnectedState, 5000);
}

void PrintHostServiceTests::repetierGetPrintersRosterAndErrors()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  const QString url = stub.baseUrl();
  QNetworkAccessManager nam;

  // Happy path: data[].slug (:284-287).
  stub.routes.insert(QStringLiteral("GET /printer/list"),
                     StubHttpServer::Response{200,
                                              QByteArray("{\"data\":[{\"slug\":\"prusa-i3\"},{\"slug\":\"voron\"}]}")});
  {
    OWzx::PrintHostConfig config;
    config.url = url;
    config.apiKey = QStringLiteral("r-key");
    RepetierHostClient client(config);
    QStringList roster;
    QString error;
    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    client.fetchPrinters(&nam, [&](const QStringList &r, const QString &e) {
      roster = r;
      error = e;
      loop.quit();
    });
    loop.exec();
    QCOMPARE(error, QString());
    QCOMPARE(roster, (QStringList{QStringLiteral("prusa-i3"), QStringLiteral("voron")}));
    // X-Api-Key auth (Repetier.cpp:187).
    const int idx = stub.requestPaths.indexOf(QStringLiteral("/printer/list"));
    QVERIFY(idx >= 0);
    QVERIFY2(stub.requestHeads.at(idx).contains("X-Api-Key: r-key"),
             "the roster GET carries the api key");
  }
  // The body's error field propagates verbatim (:279-281).
  stub.routes[QStringLiteral("GET /printer/list")] =
      StubHttpServer::Response{200, QByteArray("{\"error\": \"boom\"}")};
  {
    OWzx::PrintHostConfig config;
    config.url = url;
    RepetierHostClient client(config);
    QStringList roster;
    QString error;
    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    client.fetchPrinters(&nam, [&](const QStringList &r, const QString &e) {
      roster = r;
      error = e;
      loop.quit();
    });
    loop.exec();
    QVERIFY(roster.isEmpty());
    QCOMPARE(error, QStringLiteral("boom"));
  }
  // Non-200: the HTTP-status HostNetworkError text (:269).
  stub.routes[QStringLiteral("GET /printer/list")] =
      StubHttpServer::Response{500, QByteArray("down")};
  {
    OWzx::PrintHostConfig config;
    config.url = url;
    RepetierHostClient client(config);
    QStringList roster;
    QString error;
    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    client.fetchPrinters(&nam, [&](const QStringList &r, const QString &e) {
      roster = r;
      error = e;
      loop.quit();
    });
    loop.exec();
    QVERIFY(roster.isEmpty());
    QVERIFY2(error.contains(QStringLiteral("HTTP status: 500")), qPrintable(error));
    QVERIFY2(error.contains(QStringLiteral("down")), qPrintable(error));
  }
  // Bad JSON: the parse error text (:276).
  stub.routes[QStringLiteral("GET /printer/list")] =
      StubHttpServer::Response{200, QByteArray("garbage")};
  {
    OWzx::PrintHostConfig config;
    config.url = url;
    RepetierHostClient client(config);
    QStringList roster;
    QString error;
    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    client.fetchPrinters(&nam, [&](const QStringList &r, const QString &e) {
      roster = r;
      error = e;
      loop.quit();
    });
    loop.exec();
    QVERIFY(roster.isEmpty());
    QVERIFY2(error.contains(QStringLiteral("Parsing of host response failed")),
             qPrintable(error));
  }
  // Groups: a=listModelGroups query + groupNames "#" -> "Default" (:218-237).
  stub.routes.insert(QStringLiteral("GET /printer/api/p1?a=listModelGroups"),
                     StubHttpServer::Response{200,
                                              QByteArray("{\"groupNames\":[\"#\",\"Shop\"]}")});
  {
    OWzx::PrintHostConfig config;
    config.url = url;
    config.apiKey = QStringLiteral("r-key");
    config.port = QStringLiteral("p1");
    RepetierHostClient client(config);
    QStringList groups;
    QString error;
    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    client.fetchGroups(&nam, [&](const QStringList &g, const QString &e) {
      groups = g;
      error = e;
      loop.quit();
    });
    loop.exec();
    QCOMPARE(error, QString());
    QCOMPARE(groups, (QStringList{QObject::tr("Default"), QStringLiteral("Shop")}));
  }
}

void PrintHostServiceTests::repetierUploadFormFields()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  const QString url = stub.baseUrl();
  stub.routes.insert(QStringLiteral("GET /printer/info"),
                     StubHttpServer::Response{200, QByteArray("{\"software\": \"Repetier-Server\"}")});

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString source = tempDir.filePath(QStringLiteral("part.gcode"));
  QFile sourceFile(source);
  QVERIFY(sourceFile.open(QIODevice::WriteOnly));
  sourceFile.write(QByteArray(1024, 'c'));
  sourceFile.close();

  QNetworkAccessManager nam;
  OWzx::PrintHostConfig config;
  config.url = url;
  config.apiKey = QStringLiteral("r-key");
  config.port = QStringLiteral("2");
  RepetierHostClient client(config);

  // Plain upload -> printer/model/{port}, group included, no autostart.
  {
    stub.routes.insert(QStringLiteral("POST /printer/model/2"),
                       StubHttpServer::Response{200, QByteArray("{}")});
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = source;
    req.group = QStringLiteral("Shop");
    req.postAction = PostActionNone;
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(8000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY2(finished, qPrintable(errorText));
    QVERIFY(checkPathIn(stub.requestPaths, QStringLiteral("/printer/model/2")));
    const int idx = stub.requestPaths.indexOf(QStringLiteral("/printer/model/2"));
    const QByteArray body = stub.requestBodies.at(idx);
    QCOMPARE(multiPartFieldValue(body, "a"), QByteArray("upload"));
    QCOMPARE(multiPartFieldValue(body, "group"), QByteArray("Shop"));
    QVERIFY(multiPartFieldValue(body, "autostart").isEmpty());
    QVERIFY2(multiPartHasFilePart(body, "filename", QStringLiteral("part.gcode")),
             "the file part must be named 'filename'");
  }
  // StartPrint -> printer/job/{port} with name + autostart (:135-158); the
  // Default group is dropped (:151-153).
  {
    stub.routes.insert(QStringLiteral("POST /printer/job/2"),
                       StubHttpServer::Response{200, QByteArray("{}")});
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = source;
    req.group = QStringLiteral("Default");
    req.postAction = PostActionStartPrint;
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(8000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY2(finished, qPrintable(errorText));
    QVERIFY(checkPathIn(stub.requestPaths, QStringLiteral("/printer/job/2")));
    const int idx = stub.requestPaths.indexOf(QStringLiteral("/printer/job/2"));
    const QByteArray body = stub.requestBodies.at(idx);
    QCOMPARE(multiPartFieldValue(body, "a"), QByteArray("upload"));
    QCOMPARE(multiPartFieldValue(body, "name"), QByteArray("part.gcode"));
    QCOMPARE(multiPartFieldValue(body, "autostart"), QByteArray("true"));
    QVERIFY(multiPartFieldValue(body, "group").isEmpty());
  }
  // Pre-test failure aborts without POSTing (:127-131).
  {
    stub.routes[QStringLiteral("GET /printer/info")] =
        StubHttpServer::Response{200, QByteArray("{\"software\": \"Cura\"}")};
    const int requestsBefore = stub.requestPaths.size();
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = source;
    QEventLoop loop;
    QString errorText;
    QTimer::singleShot(8000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [] {},
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY2(errorText.contains(QStringLiteral("Mismatched type of print host")),
             qPrintable(errorText));
    // Exactly one new exchange (the pre-test GET); the POST never followed.
    QCOMPARE(stub.requestPaths.size(), requestsBefore + 1);
    QVERIFY(!stub.requestPaths.last().startsWith(QStringLiteral("/printer/model")));
    QVERIFY(!stub.requestPaths.last().startsWith(QStringLiteral("/printer/job")));
  }
}

void PrintHostServiceTests::obicoGetPrintersRosterAndBearerAuth()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  const QString url = stub.baseUrl();
  stub.routes.insert(QStringLiteral("GET /api/v1/printers/"),
                     StubHttpServer::Response{200, QByteArray("[{\"name\": \"Alpha\", \"id\": \"7\"}]")});
  QNetworkAccessManager nam;
  OWzx::PrintHostConfig config;
  config.url = url;
  config.apiKey = QStringLiteral("o-key");
  ObicoHostClient client(config);
  QStringList roster;
  QString error;
  QEventLoop loop;
  QTimer::singleShot(5000, &loop, &QEventLoop::quit);
  client.fetchPrinters(&nam, [&](const QStringList &r, const QString &e) {
    roster = r;
    error = e;
    loop.quit();
  });
  loop.exec();
  QCOMPARE(error, QString());
  QCOMPARE(roster, (QStringList{QStringLiteral("Alpha [7]")}));
  // Bearer auth (Obico.cpp:54).
  const int idx = stub.requestPaths.indexOf(QStringLiteral("/api/v1/printers/"));
  QVERIFY(idx >= 0);
  QVERIFY2(stub.requestHeads.at(idx).contains("Authorization: Bearer o-key"),
           "the roster GET carries the bearer token");
  // The body error field propagates verbatim (:137-139).
  stub.routes[QStringLiteral("GET /api/v1/printers/")] =
      StubHttpServer::Response{200, QByteArray("{\"error\": \"denied\"}")};
  {
    QStringList empty;
    QString rosterError;
    QEventLoop innerLoop;
    QTimer::singleShot(5000, &innerLoop, &QEventLoop::quit);
    client.fetchPrinters(&nam, [&](const QStringList &r, const QString &e) {
      empty = r;
      rosterError = e;
      innerLoop.quit();
    });
    innerLoop.exec();
    QCOMPARE(rosterError, QStringLiteral("denied"));
  }
}

void PrintHostServiceTests::obicoUploadPrinterIdFromPort()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  const QString url = stub.baseUrl();
  stub.routes.insert(QStringLiteral("GET /api/v1/version/"),
                     StubHttpServer::Response{200, QByteArray("{\"version\": \"1\"}")});
  stub.routes.insert(QStringLiteral("POST /api/v1/g_code_files/"),
                     StubHttpServer::Response{201, QByteArray("{}")});

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString source = tempDir.filePath(QStringLiteral("plate.gcode"));
  QFile sourceFile(source);
  QVERIFY(sourceFile.open(QIODevice::WriteOnly));
  sourceFile.write(QByteArray(512, 'd'));
  sourceFile.close();

  QNetworkAccessManager nam;
  OWzx::PrintHostConfig config;
  config.url = url;
  config.apiKey = QStringLiteral("o-key");
  config.port = QStringLiteral("42");
  ObicoHostClient client(config);
  OWzx::PrintHostUploadRequest req;
  req.sourcePath = source;
  req.uploadPath = source;
  req.postAction = PostActionStartPrint;

  QEventLoop loop;
  bool finished = false;
  QString errorText;
  QTimer::singleShot(8000, &loop, &QEventLoop::quit);
  QPointer<PrintHostUploadHandle> handle =
      client.upload(&nam, req,
                    PrintHostUploadCallbacks{
                        [](int) {},
                        [&] {
                          finished = true;
                          loop.quit();
                        },
                        [&](const QString &e) {
                          errorText = e;
                          loop.quit();
                        },
                        [] {}});
  loop.exec();
  QVERIFY2(finished, qPrintable(errorText));
  QVERIFY(checkPathIn(stub.requestPaths, QStringLiteral("/api/v1/version/")));
  QVERIFY(checkPathIn(stub.requestPaths, QStringLiteral("/api/v1/g_code_files/")));
  const int idx = stub.requestPaths.indexOf(QStringLiteral("/api/v1/g_code_files/"));
  const QByteArray body = stub.requestBodies.at(idx);
  QCOMPARE(multiPartFieldValue(body, "print"), QByteArray("true"));
  QCOMPARE(multiPartFieldValue(body, "printer_id"), QByteArray("42"));
  QCOMPARE(multiPartFieldValue(body, "filename"), QByteArray("plate.gcode"));
  QVERIFY2(multiPartHasFilePart(body, "file", QStringLiteral("plate.gcode")),
           "the file part must be named 'file'");

  // The empty-apikey short-circuit (:75-77): no network at all.
  OWzx::PrintHostConfig keyless;
  keyless.url = url;
  ObicoHostClient keylessClient(keyless);
  const int exchangesBefore = stub.requestHeads.size();
  PrintHostTestOutcome outcome;
  QEventLoop innerLoop;
  QTimer::singleShot(3000, &innerLoop, &QEventLoop::quit);
  keylessClient.test(&nam, [&](const PrintHostTestOutcome &o) {
    outcome = o;
    innerLoop.quit();
  });
  innerLoop.exec();
  QVERIFY(!outcome.ok);
  QCOMPARE(stub.requestHeads.size(), exchangesBefore);
}

// The queue: FIFO start order, removeSource cleanup (remove_source),
// queued-cancel immediacy, and the not-implemented honest error.
void PrintHostServiceTests::uploadQueueStatesAndRemoveSource()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  const QString url = stub.baseUrl();
  stub.routes.insert(QStringLiteral("GET /api/version"),
                     StubHttpServer::Response{200, QByteArray("{\"api\": \"1.0\", \"text\": \"OctoPrint\"}")});
  stub.routes.insert(QStringLiteral("POST /api/files/local"),
                     StubHttpServer::Response{201, QByteArray("{}")});

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString goodSource = tempDir.filePath(QStringLiteral("good.gcode"));
  {
    QFile f(goodSource);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(QByteArray(256, 'g'));
  }
  const QString badSource = tempDir.filePath(QStringLiteral("bad.gcode"));
  {
    QFile f(badSource);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(QByteArray(256, 'b'));
  }

  PrintHostUploadQueue queue;
  QSignalSpy finishedSpy(&queue, &PrintHostUploadQueue::jobFinished);
  QSignalSpy failedSpy(&queue, &PrintHostUploadQueue::jobFailed);
  QSignalSpy cancelledSpy(&queue, &PrintHostUploadQueue::jobCancelled);
  // Observe cleanup synchronously, before deferred network reply deletion.
  bool removedAtFinish = false;
  bool removedAtError = false;
  connect(&queue, &PrintHostUploadQueue::jobFinished, this, [&](int id) {
    if (id == 1)
      removedAtFinish = !QFileInfo::exists(goodSource);
  });
  connect(&queue, &PrintHostUploadQueue::jobFailed, this, [&](int id) {
    if (id == 2)
      removedAtError = !QFileInfo::exists(badSource);
  });

  const auto makeJob = [&](const QString &source, int status) {
    OWzx::PrintHostJob job;
    job.hostType = OWzx::PrintHostType::OctoPrint;
    job.config.url = url;
    job.upload.sourcePath = source;
    job.upload.uploadPath = source;
    job.upload.removeSource = true;
    return job;
  };

  // Job 1 succeeds (source deleted), job 2 hits a 500 (source deleted too:
  // the cleanup covers failures as well).
  stub.routes.insert(QStringLiteral("POST /api/files/local"),
                     StubHttpServer::Response{201, QByteArray("{}")});
  qDebug() << "Q2 before enqueue1";
  const int firstId = queue.enqueue(makeJob(goodSource, 201));
  QCOMPARE(firstId, 1);
  // Job 1 must fully settle BEFORE the route flips to 500: the FIFO queue
  // starts the upload inside enqueue and the exchanges complete on the
  // event loop.
  QTRY_COMPARE_WITH_TIMEOUT(finishedSpy.count(), 1, 10000);
  QVERIFY(removedAtFinish);
  stub.routes[QStringLiteral("POST /api/files/local")] =
      StubHttpServer::Response{500, QByteArray("nope")};
  const int secondId = queue.enqueue(makeJob(badSource, 500));
  QCOMPARE(secondId, 2);
  QTRY_COMPARE_WITH_TIMEOUT(failedSpy.count(), 1, 10000);
  QVERIFY(removedAtError);
  QVERIFY2(!QFileInfo::exists(goodSource), "removeSource must delete the finished source");
  qDebug() << "Q9 remove-source ok";
  QVERIFY2(!QFileInfo::exists(badSource), "removeSource must delete the failed source");

  // The FIFO order held: job 1 finished before job 2 failed.
  QCOMPARE(finishedSpy.first().at(0).toInt(), 1);
  QCOMPARE(failedSpy.first().at(0).toInt(), 2);
  QCOMPARE(failedSpy.first().at(1).toString().contains(QStringLiteral("HTTP 500")), true);

  // A queued-not-yet-started job cancels immediately (upstream cancel
  // channel), and the not-implemented host errors honestly.
  stub.routes[QStringLiteral("POST /api/files/local")] =
      StubHttpServer::Response{201, QByteArray("{}")};
  const QString heldSource = tempDir.filePath(QStringLiteral("held.gcode"));
  {
    QFile f(heldSource);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(QByteArray(256, 'h'));
  }
  OWzx::PrintHostJob blockedJob;
  blockedJob.hostType = OWzx::PrintHostType::SimplyPrint; // not implemented
  blockedJob.config.url = url;
  blockedJob.upload.sourcePath = heldSource;
  blockedJob.upload.uploadPath = heldSource;
  const int blockedId = queue.enqueue(blockedJob);
  QTRY_COMPARE_WITH_TIMEOUT(failedSpy.count(), 2, 5000);
  QVERIFY2(failedSpy.last().at(0).toInt() == blockedId,
           "the not-implemented host must fail its job honestly");
  const int heldId = queue.enqueue(makeJob(heldSource, 201)); // queued behind
  queue.cancel(heldId);
  QTRY_COMPARE_WITH_TIMEOUT(cancelledSpy.count(), 1, 5000);
  QCOMPARE(cancelledSpy.first().at(0).toInt(), heldId);
  QTRY_COMPARE_WITH_TIMEOUT(cancelledSpy.count(), 1, 5000);
  QVERIFY2(!queue.hasActiveJobs(), "everything settled");
}

// printhost_cafile -> QSslConfiguration attachment (unit-level; no TLS
// loopback needed).
void PrintHostServiceTests::applyPrintHostCaFileLoadsCertificate()
{
  // Self-signed test CA. The private key was discarded at generation.
  const QByteArray pem = QByteArrayLiteral(
      "-----BEGIN CERTIFICATE-----\n"
      "MIIBfTCCASSgAwIBAgIUBAbzXbzDgcvIx9s+KY667DRxoZswCgYIKoZIzj0EAwIw\n"
      "KzEpMCcGA1UEAwwgT1d6eCBQcmludEhvc3QgdGVzdCBvbmx5LmludmFsaWQwHhcN\n"
      "MjYxMjIwMTc0MzQ3WhcNMzYxMjE3MTc0MzQ3WjArMSkwJwYDVQQDDCBPV3p4IFBy\n"
      "aW50SG9zdCB0ZXN0IG9ubHkuaW52YWxpZDBZMBMGByqGSM49AgEGCCqGSM49AwEH\n"
      "A0IABK/6cX/rjGwwP8qrTmEcsF6D/+igRLSESpMSUdBOWXFid1VC5Uf8xeRnz1mA\n"
      "0J2WH7tboRiTenI4jtQocKwiLlSjJjAkMBIGA1UdEwEB/wQIMAYBAf8CAQAwDgYD\n"
      "VR0PAQH/BAQDAgEGMAoGCCqGSM49BAMCA0cAMEQCIDGSrr4X+0UJz0fYMEA2I5qF\n"
      "2kKhKWnkhxRpm1y+R/oXAiAIbfNotedaRg/BwkGWs8Ty2r2ht+pTpajX0F47I8Xp\n"
      "+A==\n"
      "-----END CERTIFICATE-----\n");
  const QSslCertificate expected(pem, QSsl::Pem);
  QVERIFY(!expected.isNull());

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString pemPath = tempDir.filePath(QStringLiteral("host-ca.pem"));
  QFile pemFile(pemPath);
  QVERIFY(pemFile.open(QIODevice::WriteOnly));
  QCOMPARE(pemFile.write(pem), pem.size());
  pemFile.close();

  QNetworkRequest request(QUrl(QStringLiteral("https://printer.local")));
  auto ssl = QSslConfiguration::defaultConfiguration();
  ssl.setCaCertificates({});
  request.setSslConfiguration(ssl);
  QString caError;
  QVERIFY2(applyPrintHostCaFile(&request, pemPath, &caError),
           qPrintable(caError));
  const auto attached = request.sslConfiguration().caCertificates();
  QCOMPARE(attached.size(), 1);
  QCOMPARE(attached.first().toDer(), expected.toDer());
  QVERIFY(caError.isEmpty());

  // A readable file with invalid PEM must also fail, leaving the request intact.
  QVERIFY(pemFile.open(QIODevice::WriteOnly | QIODevice::Truncate));
  const auto invalid = QByteArrayLiteral("not a certificate\n");
  QCOMPARE(pemFile.write(invalid), invalid.size());
  pemFile.close();
  QVERIFY(!applyPrintHostCaFile(&request, pemPath, &caError));
  QVERIFY(!caError.isEmpty());
  QCOMPARE(request.sslConfiguration().caCertificates(), attached);

  // A missing file is an error, never a silent pass-through.
  QNetworkRequest plain(QUrl(QStringLiteral("https://printer.local")));
  QString missingError;
  QVERIFY(!applyPrintHostCaFile(&plain, tempDir.filePath(QStringLiteral("missing.pem")),
                                &missingError));
  QVERIFY2(!missingError.isEmpty(), "the CA failure must surface a message");
}

// ── Batch-C client tests: real loopback exchanges against the upstream
// request/response shapes ───────────────────────────────────────────────────

void PrintHostServiceTests::moonrakerTestUploadAndJsonStartPrint()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  const QString url = stub.baseUrl();
  stub.routes.insert(QStringLiteral("GET /server/info"),
                     StubHttpServer::Response{200, QByteArray("{\"result\": {\"klippy_state\": \"ready\"}}")});
  stub.routes.insert(QStringLiteral("POST /server/files/upload"),
                     StubHttpServer::Response{201,
                                              QByteArray("{\"item\": {\"path\": \"gcodes/job.gcode\"}, \"print_started\": false, \"print_queued\": false}")});
  stub.routes.insert(QStringLiteral("POST /printer/print/start"),
                     StubHttpServer::Response{200, QByteArray("{}")});

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString source = tempDir.filePath(QStringLiteral("job.gcode"));
  QFile sourceFile(source);
  QVERIFY(sourceFile.open(QIODevice::WriteOnly));
  sourceFile.write(QByteArray(2048, 'm'));
  sourceFile.close();

  QNetworkAccessManager nam;

  // The test: result.klippy_state present -> healthy (Moonraker.cpp:63-99);
  // the optional X-Api-Key rides the probe (:53-59).
  {
    OWzx::PrintHostConfig config;
    config.url = url;
    config.apiKey = QStringLiteral("mk-key");
    MoonrakerHostClient client(config);
    PrintHostTestOutcome outcome;
    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      outcome = o;
      loop.quit();
    });
    loop.exec();
    QVERIFY(outcome.ok);
    QCOMPARE(outcome.message, QStringLiteral("Connection to Moonraker is working correctly."));
    const int idx = stub.requestPaths.indexOf(QStringLiteral("/server/info"));
    QVERIFY(idx >= 0);
    QVERIFY2(stub.requestHeads.at(idx).contains("X-Api-Key: mk-key"),
             "the probe carries the optional api key");
  }
  // A non-Moonraker envelope fails with the mis-selected-host hint (:91-99).
  {
    stub.routes[QStringLiteral("GET /server/info")] =
        StubHttpServer::Response{200, QByteArray("{\"result\": {\"status\": \"ok\"}}")};
    OWzx::PrintHostConfig config;
    config.url = url;
    MoonrakerHostClient client(config);
    PrintHostTestOutcome outcome;
    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      outcome = o;
      loop.quit();
    });
    loop.exec();
    QVERIFY(!outcome.ok);
    QVERIFY2(outcome.message.contains(
                 QStringLiteral("doesn't look like Moonraker")),
             qPrintable(outcome.message));
  }

  // StartPrint upload: root/plateindex/print form fields, then the JSON
  // start POST carrying the confirmed item.path (:214-334).
  {
    stub.routes[QStringLiteral("GET /server/info")] =
        StubHttpServer::Response{200, QByteArray("{\"result\": {\"klippy_state\": \"ready\"}}")};
    OWzx::PrintHostConfig config;
    config.url = url;
    config.apiKey = QStringLiteral("mk-key");
    MoonrakerHostClient client(config);
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = QDir::temp().filePath(QStringLiteral("up/job.gcode"));
    req.postAction = PostActionStartPrint;
    req.use3mf = true;
    req.plateIndex = 2;
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY2(finished, qPrintable(errorText));
    // Stage order: /server/info -> /server/files/upload -> the JSON start
    // POST with the item.path Moonraker confirmed (:283-293, :326-332).
    const int infoIdx = stub.requestPaths.indexOf(QStringLiteral("/server/info"));
    const int uploadIdx =
        stub.requestPaths.indexOf(QStringLiteral("/server/files/upload"));
    const int startIdx =
        stub.requestPaths.indexOf(QStringLiteral("/printer/print/start"));
    QVERIFY(infoIdx >= 0 && uploadIdx > infoIdx && startIdx > uploadIdx);
    const QByteArray body = stub.requestBodies.at(uploadIdx);
    QCOMPARE(multiPartFieldValue(body, "root"), QByteArray("gcodes"));
    QCOMPARE(multiPartFieldValue(body, "print"), QByteArray("true"));
    QCOMPARE(multiPartFieldValue(body, "plateindex"), QByteArray("2"));
    QVERIFY2(multiPartHasFilePart(body, "file", QStringLiteral("job.gcode")),
             "the file part must be named 'file'");
    QVERIFY2(stub.requestHeads.at(startIdx).contains("Content-Type: application/json"),
             "the start POST is the JSON command (:195)");
    QCOMPARE(stub.requestBodies.at(startIdx),
             QByteArray("{\"filename\":\"gcodes/job.gcode\"}"));
  }
  // print_started=true means Moonraker owns the print: NO start POST
  // (:216-225).
  {
    stub.requestPaths.clear();
    stub.requestHeads.clear();
    stub.requestBodies.clear();
    stub.routes[QStringLiteral("POST /server/files/upload")] =
        StubHttpServer::Response{201,
                                 QByteArray("{\"item\": {\"path\": \"job.gcode\"}, \"print_started\": true}")};
    OWzx::PrintHostConfig config;
    config.url = url;
    MoonrakerHostClient client(config);
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = source;
    req.postAction = PostActionStartPrint;
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY2(finished, qPrintable(errorText));
    QCOMPARE(stub.requestPaths.count(QStringLiteral("/printer/print/start")), 0);
  }
  // Plain upload (no action): print=false, no start POST (:266).
  {
    stub.requestPaths.clear();
    stub.requestHeads.clear();
    stub.requestBodies.clear();
    stub.routes[QStringLiteral("POST /server/files/upload")] =
        StubHttpServer::Response{201,
                                 QByteArray("{\"item\": {\"path\": \"job.gcode\"}}")};
    OWzx::PrintHostConfig config;
    config.url = url;
    MoonrakerHostClient client(config);
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = source;
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY2(finished, qPrintable(errorText));
    const int uploadIdx =
        stub.requestPaths.indexOf(QStringLiteral("/server/files/upload"));
    QVERIFY(uploadIdx >= 0);
    QCOMPARE(multiPartFieldValue(stub.requestBodies.at(uploadIdx), "print"),
             QByteArray("false"));
    QCOMPARE(stub.requestPaths.count(QStringLiteral("/printer/print/start")), 0);
  }
  // HTTP failure propagates through format_error (Moonraker.cpp:303-308).
  {
    stub.routes[QStringLiteral("POST /server/files/upload")] =
        StubHttpServer::Response{500, QByteArray("moonraker on fire")};
    OWzx::PrintHostConfig config;
    config.url = url;
    MoonrakerHostClient client(config);
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = source;
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY(!finished);
    QVERIFY2(errorText.contains(QStringLiteral("HTTP 500: moonraker on fire")),
             qPrintable(errorText));
  }
}

void PrintHostServiceTests::prusaLinkPostPutAndAuthModes()
{
  // POST mode (upload-by-put absent -> false, OctoPrint.cpp:836-844) with
  // the X-Api-Key auth (:594).
  {
    StubHttpServer stub;
    QVERIFY(stub.start());
    stub.routes.insert(
        QStringLiteral("GET /api/version"),
        StubHttpServer::Response{200, QByteArray("{\"api\": \"0.1\", \"text\": \"PrusaLink 0.7\"}")});
    stub.routes.insert(QStringLiteral("POST /api/files/local"),
                       StubHttpServer::Response{201, QByteArray("{}")});
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString source = tempDir.filePath(QStringLiteral("job.gcode"));
    QFile sourceFile(source);
    QVERIFY(sourceFile.open(QIODevice::WriteOnly));
    sourceFile.write(QByteArray(512, 'p'));
    sourceFile.close();
    QNetworkAccessManager nam;
    OWzx::PrintHostConfig config;
    config.url = stub.baseUrl();
    config.apiKey = QStringLiteral("pl-key");
    PrusaLinkHostClient client(config);
    PrintHostTestOutcome outcome;
    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      outcome = o;
      loop.quit();
    });
    loop.exec();
    QVERIFY2(outcome.ok, qPrintable(outcome.message));
    QCOMPARE(outcome.message, QStringLiteral("Connection to PrusaLink is working correctly."));
    const int versionIdx = stub.requestPaths.indexOf(QStringLiteral("/api/version"));
    QVERIFY(versionIdx >= 0);
    QVERIFY2(stub.requestHeads.at(versionIdx).contains("X-Api-Key: pl-key"),
             "the probe carries the api key");

    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = QDir::temp().filePath(QStringLiteral("up/job.gcode"));
    req.postAction = PostActionStartPrint;
    QEventLoop uploadLoop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(10000, &uploadLoop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            uploadLoop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            uploadLoop.quit();
                          },
                          [] {}});
    uploadLoop.exec();
    QVERIFY2(finished, qPrintable(errorText));
    const int uploadIdx =
        stub.requestPaths.indexOf(QStringLiteral("/api/files/local"));
    QVERIFY(uploadIdx >= 0);
    QVERIFY2(stub.requestHeads.at(uploadIdx).contains("X-Api-Key: pl-key"),
             "the POST carries the api key");
    const QByteArray body = stub.requestBodies.at(uploadIdx);
    QCOMPARE(multiPartFieldValue(body, "print"), QByteArray("true"));
    QVERIFY2(multiPartHasFilePart(body, "file", QStringLiteral("job.gcode")),
             "the file part must be named 'file'");

    // A mismatched text fails through the PrusaLink failed message
    // (:828-834, fallback subject "OctoPrint" :668).
    stub.routes[QStringLiteral("GET /api/version")] =
        StubHttpServer::Response{200, QByteArray("{\"api\": \"0.1\", \"text\": \"Klipper\"}")};
    PrintHostTestOutcome mismatch;
    QEventLoop mismatchLoop;
    QTimer::singleShot(5000, &mismatchLoop, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      mismatch = o;
      mismatchLoop.quit();
    });
    mismatchLoop.exec();
    QVERIFY(!mismatch.ok);
    QVERIFY2(mismatch.message.contains(
                 QStringLiteral("Mismatched type of print host: Klipper")),
             qPrintable(mismatch.message));
    QVERIFY2(mismatch.message.contains(QStringLiteral("Could not connect to PrusaLink")),
             qPrintable(mismatch.message));
  }
  // PUT mode (capabilities.upload-by-put=true, :836-844) with the raw body
  // and the Print-After-Upload / Overwrite / text-x.gcode headers
  // (:1050-1056).
  {
    PrefixHttpServer stub;
    QVERIFY(stub.start());
    stub.routes.insert(
        QStringLiteral("GET /api/version"),
        PrefixHttpServer::Response{200,
                                   QByteArray("{\"api\": \"0.1\", \"text\": \"PrusaLink 0.7\", \"capabilities\": {\"upload-by-put\": true}}")});
    stub.routes.insert(QStringLiteral("PUT /api/v1/files/local/"),
                       PrefixHttpServer::Response{201, QByteArray("{}")});
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString source = tempDir.filePath(QStringLiteral("job.gcode"));
    QFile sourceFile(source);
    QVERIFY(sourceFile.open(QIODevice::WriteOnly));
    sourceFile.write("PRUSA-PUT-BODY");
    sourceFile.close();
    QNetworkAccessManager nam;
    OWzx::PrintHostConfig config;
    config.url = stub.baseUrl();
    config.apiKey = QStringLiteral("pl-key");
    PrusaLinkHostClient client(config);
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = QDir::temp().filePath(QStringLiteral("up/job.gcode"));
    req.postAction = PostActionStartPrint;
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY2(finished, qPrintable(errorText));
    int found = -1;
    for (int i = 0; i < stub.requestPaths.size(); ++i) {
      if (stub.requestPaths.at(i).startsWith(QStringLiteral("/api/v1/files/local/"))) {
        found = i;
        break;
      }
    }
    QVERIFY2(found >= 0, "the PUT must target api/v1/files/local");
    QVERIFY2(stub.requestPaths.at(found).endsWith(QStringLiteral("/up/job.gcode")),
             qPrintable(stub.requestPaths.at(found)));
    QCOMPARE(stub.requestBodies.at(found), QByteArray("PRUSA-PUT-BODY"));
    QVERIFY2(stub.requestHeads.at(found).contains("Overwrite: ?1"),
             "the PUT carries Overwrite: ?1");
    QVERIFY2(stub.requestHeads.at(found).contains("Print-After-Upload: ?1"),
             "StartPrint rides Print-After-Upload: ?1");
    QVERIFY2(stub.requestHeads.at(found).contains("Content-Type: text/x.gcode"),
             "the PUT body is the raw gcode stream");
  }
  // Digest mode (user+password -> auth_digest, :597): the NAM answers the
  // 401 challenge with the computed RFC2617 response and NO X-Api-Key.
  {
    PrefixHttpServer stub;
    QVERIFY(stub.start());
    stub.digestAuth = true;
    stub.routes.insert(
        QStringLiteral("GET /api/version"),
        PrefixHttpServer::Response{200, QByteArray("{\"api\": \"0.1\", \"text\": \"PrusaLink 0.7\"}")});
    stub.routes.insert(QStringLiteral("POST /api/files/local"),
                       PrefixHttpServer::Response{201, QByteArray("{}")});
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString source = tempDir.filePath(QStringLiteral("job.gcode"));
    QFile sourceFile(source);
    QVERIFY(sourceFile.open(QIODevice::WriteOnly));
    sourceFile.write(QByteArray(64, 'd'));
    sourceFile.close();
    QNetworkAccessManager nam;
    OWzx::PrintHostConfig config;
    config.url = stub.baseUrl();
    config.user = QStringLiteral("maker");
    config.password = QStringLiteral("secret");
    PrusaLinkHostClient client(config);
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = source;
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY2(finished, qPrintable(errorText));
    QVERIFY2(stub.sawAuthorization,
             "the digest handshake must produce an Authorization header");
    for (const QByteArray &head : stub.requestHeads)
      QVERIFY2(!head.contains("X-Api-Key"),
               "digest mode must not leak the api key header");
  }
}

void PrintHostServiceTests::prusaConnectToPrintToQueueFields()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  stub.routes.insert(QStringLiteral("GET /api/version"),
                     StubHttpServer::Response{200, QByteArray("{\"api\": \"0.1\", \"text\": \"PrusaLink 0.7\"}")});
  stub.routes.insert(QStringLiteral("POST /api/files/local"),
                     StubHttpServer::Response{200, QByteArray("{}")});

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString source = tempDir.filePath(QStringLiteral("job.gcode"));
  QFile sourceFile(source);
  QVERIFY(sourceFile.open(QIODevice::WriteOnly));
  sourceFile.write(QByteArray(128, 'c'));
  sourceFile.close();

  QNetworkAccessManager nam;
  OWzx::PrintHostConfig config;
  config.url = stub.baseUrl();
  config.apiKey = QStringLiteral("pc-key");
  PrusaConnectHostClient client(config);

  // The test answers with the PrusaConnect messages (:1167-1175).
  PrintHostTestOutcome outcome;
  QEventLoop loop;
  QTimer::singleShot(5000, &loop, &QEventLoop::quit);
  client.test(&nam, [&](const PrintHostTestOutcome &o) {
    outcome = o;
    loop.quit();
  });
  loop.exec();
  QVERIFY2(outcome.ok, qPrintable(outcome.message));
  QCOMPARE(outcome.message, QStringLiteral("Connection to Prusa Connect is working correctly."));

  // StartPrint -> to_print=True, NO "print" field, Accept-Language header
  // (:1152-1165).
  OWzx::PrintHostUploadRequest req;
  req.sourcePath = source;
  req.uploadPath = source;
  req.postAction = PostActionStartPrint;
  QEventLoop loop2;
  bool finished = false;
  QString errorText;
  QTimer::singleShot(10000, &loop2, &QEventLoop::quit);
  QPointer<PrintHostUploadHandle> handle =
      client.upload(&nam, req,
                    PrintHostUploadCallbacks{
                        [](int) {},
                        [&] {
                          finished = true;
                          loop2.quit();
                        },
                        [&](const QString &e) {
                          errorText = e;
                          loop2.quit();
                        },
                        [] {}});
  loop2.exec();
  QVERIFY2(finished, qPrintable(errorText));
  int uploadIdx = stub.requestPaths.indexOf(QStringLiteral("/api/files/local"));
  QVERIFY(uploadIdx >= 0);
  QByteArray body = stub.requestBodies.at(uploadIdx);
  QCOMPARE(multiPartFieldValue(body, "to_print"), QByteArray("True"));
  QVERIFY(multiPartFieldValue(body, "to_queue").isEmpty());
  QVERIFY(multiPartFieldValue(body, "print").isEmpty());
  QVERIFY2(stub.requestHeads.at(uploadIdx).contains("Accept-Language:"),
           "the upload carries the language hint (:1154-1157)");
  QVERIFY2(stub.requestHeads.at(uploadIdx).contains("X-Api-Key: pc-key"),
           "the PrusaConnect POST carries the api key");

  // QueuePrint -> to_queue=True instead (:1161-1163).
  stub.requestPaths.clear();
  stub.requestHeads.clear();
  stub.requestBodies.clear();
  OWzx::PrintHostUploadRequest queueReq;
  queueReq.sourcePath = source;
  queueReq.uploadPath = source;
  queueReq.postAction = PostActionQueuePrint;
  QEventLoop loop3;
  finished = false;
  QTimer::singleShot(10000, &loop3, &QEventLoop::quit);
  handle =
      client.upload(&nam, queueReq,
                    PrintHostUploadCallbacks{
                        [](int) {},
                        [&] {
                          finished = true;
                          loop3.quit();
                        },
                        [&](const QString &e) {
                          errorText = e;
                          loop3.quit();
                        },
                        [] {}});
  loop3.exec();
  QVERIFY2(finished, qPrintable(errorText));
  uploadIdx = stub.requestPaths.indexOf(QStringLiteral("/api/files/local"));
  QVERIFY(uploadIdx >= 0);
  body = stub.requestBodies.at(uploadIdx);
  QCOMPARE(multiPartFieldValue(body, "to_queue"), QByteArray("True"));
  QVERIFY(multiPartFieldValue(body, "to_print").isEmpty());
}

void PrintHostServiceTests::duetRrfDsfAndSimulationFlows()
{
  // RRF: rr_connect -> rr_upload (raw body) -> rr_gcode M32 -> rr_disconnect
  // (Duet.cpp:54-119, :236-272, :164-179).
  {
    PrefixHttpServer stub;
    QVERIFY(stub.start());
    stub.routes.insert(QStringLiteral("GET /rr_connect?password=reprap"),
                       PrefixHttpServer::Response{200, QByteArray("{\"err\":0}")});
    stub.routes.insert(QStringLiteral("POST /rr_upload?name=0%3A%2Fgcodes%2F"),
                       PrefixHttpServer::Response{200, QByteArray("{\"err\":0}")});
    stub.routes.insert(QStringLiteral("GET /rr_gcode?gcode=M32"),
                       PrefixHttpServer::Response{200, QByteArray("{}")});
    stub.routes.insert(QStringLiteral("GET /rr_disconnect"),
                       PrefixHttpServer::Response{200, QByteArray("{}")});
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString source = tempDir.filePath(QStringLiteral("job.gcode"));
    QFile sourceFile(source);
    QVERIFY(sourceFile.open(QIODevice::WriteOnly));
    sourceFile.write("DUET-RRF-BODY");
    sourceFile.close();
    QNetworkAccessManager nam;
    OWzx::PrintHostConfig config;
    config.url = stub.baseUrl();
    DuetHostClient client(config);
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = QDir::temp().filePath(QStringLiteral("up/job.gcode"));
    req.postAction = PostActionStartPrint;
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY2(finished, qPrintable(errorText));
    // Stage order: connect -> upload -> M32 start -> disconnect.
    int uploadIdx = -1;
    int gcodeIdx = -1;
    for (int i = 0; i < stub.requestPaths.size(); ++i) {
      if (stub.requestPaths.at(i).startsWith(QStringLiteral("/rr_upload?name=")))
        uploadIdx = i;
      else if (stub.requestPaths.at(i).startsWith(QStringLiteral("/rr_gcode?gcode=M32")))
        gcodeIdx = i;
    }
    QVERIFY2(uploadIdx >= 0, "the RRF upload must hit rr_upload");
    QVERIFY2(gcodeIdx > uploadIdx, "the M32 start must follow the upload");
    QVERIFY(stub.requestHeads.at(uploadIdx).toLower().contains("content-type: application/x-www-form-urlencoded"));
    QVERIFY2(stub.requestBodies.at(uploadIdx) == QByteArray("DUET-RRF-BODY"),
             "the rr_upload body is the raw file content (:76)");
    // The M32 gcode query names the target path (:246-250).
    QVERIFY2(stub.requestPaths.at(gcodeIdx).contains(
                 QStringLiteral("%220%3A%2Fgcodes%2F")),
             qPrintable(stub.requestPaths.at(gcodeIdx)));
    // The disconnect is fire-and-forget after the start (:164-179).
    QTRY_VERIFY_WITH_TIMEOUT(stub.requestPaths.contains(QStringLiteral("/rr_disconnect")),
                             5000);
  }
  // StartSimulation -> the M37 P"..." command (:93-99, :246-250).
  {
    PrefixHttpServer stub;
    QVERIFY(stub.start());
    stub.routes.insert(QStringLiteral("GET /rr_connect?password=reprap"),
                       PrefixHttpServer::Response{200, QByteArray("{\"err\":0}")});
    stub.routes.insert(QStringLiteral("POST /rr_upload?name=0%3A%2Fgcodes%2F"),
                       PrefixHttpServer::Response{200, QByteArray("{\"err\":0}")});
    stub.routes.insert(QStringLiteral("GET /rr_gcode?gcode=M37"),
                       PrefixHttpServer::Response{200, QByteArray("{}")});
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString source = tempDir.filePath(QStringLiteral("sim.gcode"));
    QFile sourceFile(source);
    QVERIFY(sourceFile.open(QIODevice::WriteOnly));
    sourceFile.write(QByteArray(64, 's'));
    sourceFile.close();
    QNetworkAccessManager nam;
    OWzx::PrintHostConfig config;
    config.url = stub.baseUrl();
    DuetHostClient client(config);
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = source;
    req.postAction = PostActionStartSimulation;
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY2(finished, qPrintable(errorText));
    bool sawM37 = false;
    for (const QString &path : stub.requestPaths)
      if (path.startsWith(QStringLiteral("/rr_gcode?gcode=M37")))
        sawM37 = true;
    QVERIFY2(sawM37, "the simulation rides the M37 command");
  }
  // Wrong password: the dedicated connect failure text (:147-149).
  {
    PrefixHttpServer stub;
    QVERIFY(stub.start());
    stub.routes.insert(QStringLiteral("GET /rr_connect?password=badpass"),
                       PrefixHttpServer::Response{200, QByteArray("{\"err\":1}")});
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString source = tempDir.filePath(QStringLiteral("job.gcode"));
    QFile sourceFile(source);
    QVERIFY(sourceFile.open(QIODevice::WriteOnly));
    sourceFile.write(QByteArray(32, 'w'));
    sourceFile.close();
    QNetworkAccessManager nam;
    OWzx::PrintHostConfig config;
    config.url = stub.baseUrl();
    config.password = QStringLiteral("badpass");
    DuetHostClient client(config);
    PrintHostTestOutcome outcome;
    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      outcome = o;
      loop.quit();
    });
    loop.exec();
    QVERIFY(!outcome.ok);
    QVERIFY2(outcome.message.contains(QStringLiteral("Wrong password")),
             qPrintable(outcome.message));
    QVERIFY2(outcome.message.contains(QStringLiteral("Could not connect to Duet")),
             qPrintable(outcome.message));
  }
  // DSF fallback: rr_connect fails -> /machine/status -> the PUT upload and
  // the machine/code POST (:127-138, :181-195, :236-260).
  {
    PrefixHttpServer stub;
    QVERIFY(stub.start());
    stub.routes.insert(QStringLiteral("GET /machine/status"),
                       PrefixHttpServer::Response{200, QByteArray("{}")});
    stub.routes.insert(QStringLiteral("PUT /machine/file/gcodes/"),
                       PrefixHttpServer::Response{201, QByteArray("{}")});
    stub.routes.insert(QStringLiteral("POST /machine/code"),
                       PrefixHttpServer::Response{200, QByteArray("{}")});
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString source = tempDir.filePath(QStringLiteral("dsf.gcode"));
    QFile sourceFile(source);
    QVERIFY(sourceFile.open(QIODevice::WriteOnly));
    sourceFile.write("DUET-DSF-BODY");
    sourceFile.close();
    QNetworkAccessManager nam;
    OWzx::PrintHostConfig config;
    config.url = stub.baseUrl();
    DuetHostClient client(config);
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = QDir::temp().filePath(QStringLiteral("up/dsf.gcode"));
    req.postAction = PostActionStartPrint;
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY2(finished, qPrintable(errorText));
    int putIdx = -1;
    int codeIdx = -1;
    for (int i = 0; i < stub.requestPaths.size(); ++i) {
      if (stub.requestPaths.at(i).startsWith(QStringLiteral("/machine/file/gcodes/")))
        putIdx = i;
      else if (stub.requestPaths.at(i).startsWith(QStringLiteral("/machine/code")))
        codeIdx = i;
    }
    QVERIFY2(putIdx >= 0, "the DSF upload must PUT machine/file/gcodes");
    QVERIFY2(codeIdx > putIdx, "the machine/code start must follow the PUT");
    QCOMPARE(stub.requestBodies.at(putIdx), QByteArray("DUET-DSF-BODY"));
    QVERIFY2(stub.requestBodies.at(codeIdx).contains("M32"),
             "the DSF start posts the M32 command");
  }
  // A cancel during the raw-body upload routes to onCancelled, never
  // finished/error.
  {
    PrefixHttpServer stub;
    QVERIFY(stub.start());
    stub.routes.insert(QStringLiteral("GET /rr_connect?password=reprap"),
                       PrefixHttpServer::Response{200, QByteArray("{\"err\":0}")});
    stub.silentPaths.push_back(QStringLiteral("/rr_upload"));
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString source = tempDir.filePath(QStringLiteral("big.gcode"));
    QFile sourceFile(source);
    QVERIFY(sourceFile.open(QIODevice::WriteOnly));
    sourceFile.write(QByteArray(4 * 1024 * 1024, 'b'));
    sourceFile.close();
    QNetworkAccessManager nam;
    OWzx::PrintHostConfig config;
    config.url = stub.baseUrl();
    DuetHostClient client(config);
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = source;
    QPointer<PrintHostUploadHandle> handle;
    QEventLoop loop;
    bool finished = false;
    bool errored = false;
    bool cancelled = false;
    auto progressCb = [&](int percent) {
      if (percent >= 1 && !cancelled) {
        cancelled = true;
        if (handle)
          handle->cancel();
      }
    };
    QTimer::singleShot(15000, &loop, &QEventLoop::quit);
    handle = client.upload(&nam, req,
                           PrintHostUploadCallbacks{
                               progressCb,
                               [&] {
                                 finished = true;
                                 loop.quit();
                               },
                               [&](const QString &) {
                                 errored = true;
                                 loop.quit();
                               },
                               [&] { loop.quit(); }});
    loop.exec();
    QVERIFY2(cancelled, "the upload must reach progress before the cancel");
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(handle.isNull());
    QVERIFY2(!finished, "a cancelled upload must never report finished");
    QVERIFY2(!errored, "a cancelled upload must never report an error");
  }
}

void PrintHostServiceTests::astroBoxTestAndUploadMultipart()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  stub.routes.insert(QStringLiteral("GET /api/version"),
                     StubHttpServer::Response{200, QByteArray("{\"api\": \"1.0\", \"text\": \"AstroBox 1.1.0\"}")});
  stub.routes.insert(QStringLiteral("POST /api/files/local"),
                     StubHttpServer::Response{201, QByteArray("{}")});
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString source = tempDir.filePath(QStringLiteral("job.gcode"));
  QFile sourceFile(source);
  QVERIFY(sourceFile.open(QIODevice::WriteOnly));
  sourceFile.write(QByteArray(256, 'a'));
  sourceFile.close();

  QNetworkAccessManager nam;
  OWzx::PrintHostConfig config;
  config.url = stub.baseUrl();
  config.apiKey = QStringLiteral("ab-key");
  AstroBoxHostClient client(config);

  // The test: AstroBox text + the Note suffix (:85-96, :149-152).
  PrintHostTestOutcome outcome;
  QEventLoop loop;
  QTimer::singleShot(5000, &loop, &QEventLoop::quit);
  client.test(&nam, [&](const PrintHostTestOutcome &o) {
    outcome = o;
    loop.quit();
  });
  loop.exec();
  QVERIFY2(outcome.ok, qPrintable(outcome.message));
  QCOMPARE(outcome.message, QStringLiteral("Connection to AstroBox is working correctly."));

  OWzx::PrintHostUploadRequest req;
  req.sourcePath = source;
  req.uploadPath = QDir::temp().filePath(QStringLiteral("up/job.gcode"));
  req.postAction = PostActionStartPrint;
  QEventLoop loop2;
  bool finished = false;
  QString errorText;
  QTimer::singleShot(10000, &loop2, &QEventLoop::quit);
  QPointer<PrintHostUploadHandle> handle =
      client.upload(&nam, req,
                    PrintHostUploadCallbacks{
                        [](int) {},
                        [&] {
                          finished = true;
                          loop2.quit();
                        },
                        [&](const QString &e) {
                          errorText = e;
                          loop2.quit();
                        },
                        [] {}});
  loop2.exec();
  QVERIFY2(finished, qPrintable(errorText));
  const int idx = stub.requestPaths.indexOf(QStringLiteral("/api/files/local"));
  QVERIFY(idx >= 0);
  QVERIFY2(stub.requestHeads.at(idx).contains("X-Api-Key: ab-key"),
           "the upload carries the X-Api-Key (:154-161)");
  const QByteArray body = stub.requestBodies.at(idx);
  QCOMPARE(multiPartFieldValue(body, "print"), QByteArray("true"));
  QVERIFY2(multiPartHasFilePart(body, "file", QStringLiteral("job.gcode")),
           "the file part must be named 'file'");

  // A mismatched text carries the Note suffix (:90-96).
  stub.routes[QStringLiteral("GET /api/version")] =
      StubHttpServer::Response{200, QByteArray("{\"api\": \"1.0\", \"text\": \"Repetier\"}")};
  PrintHostTestOutcome mismatch;
  QEventLoop loop3;
  QTimer::singleShot(5000, &loop3, &QEventLoop::quit);
  client.test(&nam, [&](const PrintHostTestOutcome &o) {
    mismatch = o;
    loop3.quit();
  });
  loop3.exec();
  QVERIFY(!mismatch.ok);
  QVERIFY2(mismatch.message.contains(
               QStringLiteral("Note: AstroBox version 1.1.0 or higher is required.")),
           qPrintable(mismatch.message));
}

void PrintHostServiceTests::crealityPrintProbeUploadAndWebsocketStart()
{
  StubHttpServer stub;
  stub.routes[QStringLiteral("GET /info")] =
      StubHttpServer::Response{200, QByteArray("{\"model\":\"K1\"}")};
  stub.routes[QStringLiteral("POST /upload/job.gco")] =
      StubHttpServer::Response{200, QByteArray("{}")};
  QVERIFY(stub.start());
  WsServer ws;
  QVERIFY(ws.start());

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString source = tempDir.filePath(QStringLiteral("job.gco"));
  QFile sourceFile(source);
  QVERIFY(sourceFile.open(QIODevice::WriteOnly));
  sourceFile.write(QByteArray(256, 'k'));
  sourceFile.close();

  QNetworkAccessManager nam;

  // Multi-color-capable model (K1 is in both tables): the upload drops the
  // path field (:166-172) and the start command carries enableSelfTest
  // (:663-668).
  {
    OWzx::PrintHostConfig config;
    config.url = stub.baseUrl();
    config.apiKey = QStringLiteral("cp-key");
    TestCrealityPrintHostClient client(config);
    client.wsPortValue = QString::number(ws.port());

    PrintHostTestOutcome outcome;
    QEventLoop loop;
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      outcome = o;
      loop.quit();
    });
    loop.exec();
    QVERIFY2(outcome.ok, qPrintable(outcome.message));
    QCOMPARE(outcome.message, QStringLiteral("Connected to CrealityPrint successfully!"));
    const int infoIdx = stub.requestPaths.indexOf(QStringLiteral("/info"));
    QVERIFY(infoIdx >= 0);
    QVERIFY2(stub.requestHeads.at(infoIdx).contains("Authorization: Bearer cp-key"),
             "the probe carries the Bearer token (:81-87)");

    // Drive the WebSocket handshake reactively while loop2 runs:
    // reqGcodeFile -> heartbeat -> ack "ok" -> K1 file listing -> opGcodeFile -> status ok.
    bool sentHeartBeat = false;
    ws.onTextFrame = [&](QTcpSocket *sock, const QString &text) {
      if (text.contains(QLatin1String("reqGcodeFile")) && !sentHeartBeat) {
        sentHeartBeat = true;
        ws.sendText(sock, QStringLiteral("{\"heart_beat\": 1}"));
      } else if (text == QLatin1String("ok")) {
        ws.sendText(sock,
                    QStringLiteral("{\"retGcodeFileInfo\": {\"fileInfo\": "
                                   "\"/mnt/UDISK/printer_data/gcodes:job.gco:123;\"}}"));
      } else if (text.contains(QLatin1String("opGcodeFile"))) {
        ws.sendText(sock, QStringLiteral("{\"status\": \"ok\"}"));
      }
    };
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = QStringLiteral("job.gco"); // bare name -> /upload/job.gco
    req.postAction = PostActionStartPrint;
    QEventLoop loop2;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(15000, &loop2, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop2.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop2.quit();
                          },
                          [] {}});
    loop2.exec();
    ws.onTextFrame = nullptr;
    QVERIFY2(finished, qPrintable(errorText));
    const int uploadIdx = stub.requestPaths.indexOf(QStringLiteral("/upload/job.gco"));
    QVERIFY2(uploadIdx >= 0, "the upload must hit the /upload endpoint");
    QVERIFY2(stub.requestHeads.at(uploadIdx).contains("Authorization: Bearer cp-key"),
             "the upload carries the Bearer token");
    QVERIFY(multiPartFieldValue(stub.requestBodies.at(uploadIdx), "path").isEmpty());
    QVERIFY2(multiPartHasFilePart(stub.requestBodies.at(uploadIdx), "file",
                                  QStringLiteral("job.gco")),
             "the file part carries the safe name");

    // The WebSocket chain: the reqGcodeFile query, a heartbeat ack, the
    // K1-style list reply, then the start command with the LISTED path.
    QVERIFY(!ws.received.isEmpty());
    QVERIFY2(ws.received.first().contains(QStringLiteral("reqGcodeFile")),
             qPrintable(ws.received.join(QLatin1Char(';'))));
    QVERIFY2(ws.received.contains(QStringLiteral("ok")),
             qPrintable(ws.received.join(QLatin1Char(';'))));
    auto scanForStart = [&ws]() {
      for (const QString &msg : ws.received)
        if (msg.contains(QLatin1String("opGcodeFile")))
          return msg;
      return QString();
    };
    const QString startCommand = scanForStart();
    QVERIFY2(!startCommand.isEmpty(), qPrintable(ws.received.join(QLatin1Char(';'))));
    QVERIFY2(startCommand.contains(
                 QStringLiteral("printprt:/mnt/UDISK/printer_data/gcodes/job.gco")),
             qPrintable(startCommand));
    QVERIFY2(startCommand.contains(QStringLiteral("enableSelfTest")),
             "the K1 model adds enableSelfTest (:664-666)");
  }

  // Single-color path: no model -> the path field returns and the start
  // falls back to /mnt/UDISK when the printer lists nothing (:681-686).
  {
    stub.routes[QStringLiteral("GET /info")] =
        StubHttpServer::Response{200, QByteArray("{}")};
    OWzx::PrintHostConfig config;
    config.url = stub.baseUrl();
    config.apiKey = QStringLiteral("cp-key");
    TestCrealityPrintHostClient client(config);
    client.wsPortValue = QString::number(ws.port());
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = QStringLiteral("job.gco"); // bare name -> empty parent
    req.postAction = PostActionStartPrint;
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(15000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY2(finished, qPrintable(errorText));
    const int uploadIdx = stub.requestPaths.indexOf(QStringLiteral("/upload/job.gco"));
    QVERIFY(uploadIdx >= 0);
    QCOMPARE(multiPartFieldValue(stub.requestBodies.at(uploadIdx), "path"),
             QByteArray("")); // the parent of a bare filename is empty
    // The printer answers with an EMPTY list: the re-ask loop (:404-435)
    // exhausts the files_reply deadline and the start falls back to
    // /mnt/UDISK (:681-686), without enableSelfTest (single color).
    auto scanForStart = [&ws](bool withSelfTest) {
      for (const QString &msg : ws.received) {
        if (!msg.contains(QLatin1String("opGcodeFile")))
          continue;
        if (msg.contains(QLatin1String("enableSelfTest")) != withSelfTest)
          continue;
        return msg;
      }
      return QString();
    };
    QTRY_VERIFY_WITH_TIMEOUT(!scanForStart(false).isEmpty(), 8000);
    const QString startCommand = scanForStart(false);
    QVERIFY2(startCommand.contains(
                 QStringLiteral("printprt:/mnt/UDISK/printer_data/gcodes/job.gco")),
             qPrintable(startCommand));
  }
}

void PrintHostServiceTests::mksUploadConsoleStartAndCancel()
{
  MksConsoleServer console;
  QVERIFY(console.start());
  PrefixHttpServer http;
  QVERIFY(http.start());
  http.routes.insert(QStringLiteral("POST /upload?X-Filename="),
                     PrefixHttpServer::Response{200, QByteArray("{\"err\":0}")});

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString source = tempDir.filePath(QStringLiteral("mks.gco"));
  QFile sourceFile(source);
  QVERIFY(sourceFile.open(QIODevice::WriteOnly));
  sourceFile.write("MKS-RAW-BODY");
  sourceFile.close();

  QNetworkAccessManager nam;
  OWzx::PrintHostConfig config;
  config.url = http.baseUrl();
  TestMksHostClient client(config);
  client.consolePortValue = QString::number(console.port());

  // test(): the M105 console probe (:39-50).
  PrintHostTestOutcome outcome;
  QEventLoop loop0;
  QTimer::singleShot(8000, &loop0, &QEventLoop::quit);
  client.test(&nam, [&](const PrintHostTestOutcome &o) {
    outcome = o;
    loop0.quit();
  });
  loop0.exec();
  QVERIFY2(outcome.ok, qPrintable(outcome.message));
  QCOMPARE(outcome.message, QStringLiteral("Connection to MKS is working correctly."));
  QCOMPARE(console.commands, (QStringList{QStringLiteral("M105")}));

  // StartPrint upload: raw body POST, then the delayed M23 + M24 console
  // sequence (:64-139).
  OWzx::PrintHostUploadRequest req;
  req.sourcePath = source;
  req.uploadPath = QStringLiteral("/gcodes/mks.gco");
  req.postAction = PostActionStartPrint;
  QEventLoop loop;
  bool finished = false;
  QString errorText;
  QTimer::singleShot(15000, &loop, &QEventLoop::quit);
  QPointer<PrintHostUploadHandle> handle =
      client.upload(&nam, req,
                    PrintHostUploadCallbacks{
                        [](int) {},
                        [&] {
                          finished = true;
                          loop.quit();
                        },
                        [&](const QString &e) {
                          errorText = e;
                          loop.quit();
                        },
                        [] {}});
  loop.exec();
  QVERIFY2(finished, qPrintable(errorText));
  int uploadIdx = -1;
  for (int i = 0; i < http.requestPaths.size(); ++i) {
    if (http.requestPaths.at(i).startsWith(QStringLiteral("/upload?X-Filename="))) {
      uploadIdx = i;
      break;
    }
  }
  QVERIFY2(uploadIdx >= 0, "the upload must hit /upload");
  QVERIFY2(http.requestPaths.at(uploadIdx).contains(
               QStringLiteral("X-Filename=%2Fgcodes%2Fmks.gco")),
           qPrintable(http.requestPaths.at(uploadIdx)));
  QCOMPARE(http.requestBodies.at(uploadIdx), QByteArray("MKS-RAW-BODY"));
  QVERIFY2(!http.requestHeads.at(uploadIdx).contains("X-Api-Key"),
           "MKS sends no auth headers");
  QTRY_COMPARE_WITH_TIMEOUT(console.commands.size(), 3, 8000);
  QCOMPARE(console.commands.at(1), QStringLiteral("M23 /gcodes/mks.gco"));
  QCOMPARE(console.commands.at(2), QStringLiteral("M24"));

  // The body err-code gate (:81-86): a non-zero err is the bare unknown
  // error and the console stays silent.
  const int consoleCountBefore = console.commands.size();
  http.routes[QStringLiteral("POST /upload?X-Filename=")] =
      PrefixHttpServer::Response{200, QByteArray("{\"err\":7}")};
  OWzx::PrintHostUploadRequest errReq;
  errReq.sourcePath = source;
  errReq.uploadPath = QStringLiteral("/gcodes/mks.gco");
  QEventLoop loop2;
  bool finished2 = false;
  QString errorText2;
  QTimer::singleShot(10000, &loop2, &QEventLoop::quit);
  handle =
      client.upload(&nam, errReq,
                    PrintHostUploadCallbacks{
                        [](int) {},
                        [&] {
                          finished2 = true;
                          loop2.quit();
                        },
                        [&](const QString &e) {
                          errorText2 = e;
                          loop2.quit();
                        },
                        [] {}});
  loop2.exec();
  QVERIFY(!finished2);
  QCOMPARE(errorText2, QStringLiteral("Unknown error occurred"));
  QCOMPARE(console.commands.size(), consoleCountBefore);

  // A cancel during the raw-body upload routes to onCancelled.
  http.routes[QStringLiteral("POST /upload?X-Filename=")] =
      PrefixHttpServer::Response{200, QByteArray("{\"err\":0}")};
  http.silentPaths.push_back(QStringLiteral("/upload"));
  const QString bigSource = tempDir.filePath(QStringLiteral("big.gcode"));
  QFile bigFile(bigSource);
  QVERIFY(bigFile.open(QIODevice::WriteOnly));
  bigFile.write(QByteArray(4 * 1024 * 1024, 'b'));
  bigFile.close();
  OWzx::PrintHostUploadRequest cancelReq;
  cancelReq.sourcePath = bigSource;
  cancelReq.uploadPath = bigSource;
  QPointer<PrintHostUploadHandle> cancelHandle;
  QEventLoop loop3;
  bool finished3 = false;
  bool errored3 = false;
  bool cancelled3 = false;
  auto progressCb = [&](int percent) {
    if (percent >= 1 && !cancelled3) {
      cancelled3 = true;
      if (cancelHandle)
        cancelHandle->cancel();
    }
  };
  QTimer::singleShot(15000, &loop3, &QEventLoop::quit);
  cancelHandle = client.upload(&nam, cancelReq,
                               PrintHostUploadCallbacks{
                                   progressCb,
                                   [&] {
                                     finished3 = true;
                                     loop3.quit();
                                   },
                                   [&](const QString &) {
                                     errored3 = true;
                                     loop3.quit();
                                   },
                                   [&] { loop3.quit(); }});
  loop3.exec();
  QVERIFY2(cancelled3, "the upload must reach progress before the cancel");
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QVERIFY(cancelHandle.isNull());
  QVERIFY2(!finished3, "a cancelled upload must never report finished");
  QVERIFY2(!errored3, "a cancelled upload must never report an error");
}

void PrintHostServiceTests::esp3dUploadAndCommandStart()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  stub.routes.insert(QStringLiteral("GET /command?plain=M105"),
                     StubHttpServer::Response{200, QByteArray("ok")});
  stub.routes.insert(QStringLiteral("POST /upload_serial"),
                     StubHttpServer::Response{200, QByteArray("{}")});
  stub.routes.insert(QStringLiteral("GET /command?plain=M23%20abcdefgh.gco"),
                     StubHttpServer::Response{200, QByteArray("ok")});
  stub.routes.insert(QStringLiteral("GET /command?plain=M24"),
                     StubHttpServer::Response{200, QByteArray("ok")});

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  // get_short_name (:145-162): stem[:8] + "." + ext[:3].
  const QString source = tempDir.filePath(QStringLiteral("abcdefgh12.gcode"));
  QFile sourceFile(source);
  QVERIFY(sourceFile.open(QIODevice::WriteOnly));
  sourceFile.write("ESP3D-BODY");
  sourceFile.close();

  QNetworkAccessManager nam;
  OWzx::PrintHostConfig config;
  config.url = stub.baseUrl();
  Esp3dHostClient client(config);

  // test(): the M105 probe (:35-51).
  PrintHostTestOutcome outcome;
  QEventLoop loop0;
  QTimer::singleShot(5000, &loop0, &QEventLoop::quit);
  client.test(&nam, [&](const PrintHostTestOutcome &o) {
    outcome = o;
    loop0.quit();
  });
  loop0.exec();
  QVERIFY2(outcome.ok, qPrintable(outcome.message));
  QCOMPARE(outcome.message, QStringLiteral("Connection to ESP3D is working correctly."));

  // StartPrint upload -> the delayed M23 + M24 commands (:60-142).
  OWzx::PrintHostUploadRequest req;
  req.sourcePath = source;
  req.uploadPath = source;
  req.postAction = PostActionStartPrint;
  QEventLoop loop;
  bool finished = false;
  QString errorText;
  QTimer::singleShot(15000, &loop, &QEventLoop::quit);
  QPointer<PrintHostUploadHandle> handle =
      client.upload(&nam, req,
                    PrintHostUploadCallbacks{
                        [](int) {},
                        [&] {
                          finished = true;
                          loop.quit();
                        },
                        [&](const QString &e) {
                          errorText = e;
                          loop.quit();
                        },
                        [] {}});
  loop.exec();
  QVERIFY2(finished, qPrintable(errorText));
  const int uploadIdx = stub.requestPaths.indexOf(QStringLiteral("/upload_serial"));
  const int m23Idx =
      stub.requestPaths.indexOf(QStringLiteral("/command?plain=M23%20abcdefgh.gco"));
  const int m24Idx = stub.requestPaths.indexOf(QStringLiteral("/command?plain=M24"));
  QVERIFY2(uploadIdx >= 0 && m23Idx > uploadIdx && m24Idx > m23Idx,
           "the M23/M24 sequence must follow the upload");
  QVERIFY2(multiPartHasFilePart(stub.requestBodies.at(uploadIdx), "file",
                                QStringLiteral("abcdefgh.gco")),
           "the file part carries the 8.3 short name");
  QVERIFY2(stub.requestHeads.at(uploadIdx).toLower().contains("connection: keep-alive"),
           "the upload sets keep-alive (:66)");
  QVERIFY2(!stub.requestHeads.at(uploadIdx).contains("X-Api-Key"),
           "ESP3D sends no auth headers");
  QVERIFY2(multiPartPartBody(stub.requestBodies.at(uploadIdx), "file")
               == QByteArray("ESP3D-BODY"),
           "the upload body is the file content");
  QCOMPARE(multiPartFieldValue(stub.requestBodies.at(uploadIdx), "file"),
           QByteArray("<file>"));

  // A plain upload (no action) sends no M23/M24 (:70-76).
  stub.requestPaths.clear();
  stub.requestHeads.clear();
  stub.requestBodies.clear();
  OWzx::PrintHostUploadRequest plainReq;
  plainReq.sourcePath = source;
  plainReq.uploadPath = source;
  QEventLoop loop2;
  bool finished2 = false;
  QTimer::singleShot(10000, &loop2, &QEventLoop::quit);
  handle =
      client.upload(&nam, plainReq,
                    PrintHostUploadCallbacks{
                        [](int) {},
                        [&] {
                          finished2 = true;
                          loop2.quit();
                        },
                        [&](const QString &e) {
                          errorText = e;
                          loop2.quit();
                        },
                        [] {}});
  loop2.exec();
  QVERIFY2(finished2, qPrintable(errorText));
  QVERIFY(!stub.requestPaths.contains(QStringLiteral("/command?plain=M24")));

  // The M23 failure surfaces through the failed message (:117-121).
  stub.routes[QStringLiteral("GET /command?plain=M23%20abcdefgh.gco")] =
      StubHttpServer::Response{500, QByteArray("busy")};
  OWzx::PrintHostUploadRequest failReq;
  failReq.sourcePath = source;
  failReq.uploadPath = source;
  failReq.postAction = PostActionStartPrint;
  QEventLoop loop3;
  bool finished3 = false;
  QString errorText3;
  QTimer::singleShot(15000, &loop3, &QEventLoop::quit);
  handle =
      client.upload(&nam, failReq,
                    PrintHostUploadCallbacks{
                        [](int) {},
                        [&] {
                          finished3 = true;
                          loop3.quit();
                        },
                        [&](const QString &e) {
                          errorText3 = e;
                          loop3.quit();
                        },
                        [] {}});
  loop3.exec();
  QVERIFY(!finished3);
  QVERIFY2(!errorText3.isEmpty(), "the M23 failure must surface");
  QVERIFY2(errorText3.contains(QStringLiteral("HTTP 500")), qPrintable(errorText3));
}

void PrintHostServiceTests::flashAirPrepareDirUploadSequence()
{
  PrefixHttpServer stub;
  QVERIFY(stub.start());
  stub.routes.insert(QStringLiteral("GET /command.cgi?op=118"),
                     PrefixHttpServer::Response{200, QByteArray("1")});
  stub.routes.insert(QStringLiteral("GET /upload.cgi?WRITEPROTECT=ON&FTIME=0x"),
                     PrefixHttpServer::Response{200, QByteArray("SUCCESS")});
  stub.routes.insert(QStringLiteral("GET /upload.cgi?UPDIR="),
                     PrefixHttpServer::Response{200, QByteArray("SUCCESS")});
  stub.routes.insert(QStringLiteral("POST /upload.cgi"),
                     PrefixHttpServer::Response{200, QByteArray("SUCCESS")});

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString source = tempDir.filePath(QStringLiteral("job.gcode"));
  QFile sourceFile(source);
  QVERIFY(sourceFile.open(QIODevice::WriteOnly));
  sourceFile.write(QByteArray(128, 'f'));
  sourceFile.close();

  QNetworkAccessManager nam;
  OWzx::PrintHostConfig config;
  config.url = stub.baseUrl();
  FlashAirHostClient client(config);

  // The test: op=118 answering "1" (:33-62).
  PrintHostTestOutcome outcome;
  QEventLoop loop0;
  QTimer::singleShot(5000, &loop0, &QEventLoop::quit);
  client.test(&nam, [&](const PrintHostTestOutcome &o) {
    outcome = o;
    loop0.quit();
  });
  loop0.exec();
  QVERIFY2(outcome.ok, qPrintable(outcome.message));
  QCOMPARE(outcome.message,
           QStringLiteral("Connection to FlashAir is working correctly and upload is enabled."));

  // The upload: prepare -> dir select -> POST, all SUCCESS-gated
  // (:77-176).
  OWzx::PrintHostUploadRequest req;
  req.sourcePath = source;
  req.uploadPath = QDir::temp().filePath(QStringLiteral("fa/job.gcode"));
  QEventLoop loop;
  bool finished = false;
  QString errorText;
  QTimer::singleShot(10000, &loop, &QEventLoop::quit);
  QPointer<PrintHostUploadHandle> handle =
      client.upload(&nam, req,
                    PrintHostUploadCallbacks{
                        [](int) {},
                        [&] {
                          finished = true;
                          loop.quit();
                        },
                        [&](const QString &e) {
                          errorText = e;
                          loop.quit();
                        },
                        [] {}});
  loop.exec();
  QVERIFY2(finished, qPrintable(errorText));
  int prepareIdx = -1;
  int dirIdx = -1;
  int postIdx = -1;
  for (int i = 0; i < stub.requestPaths.size(); ++i) {
    const QString &path = stub.requestPaths.at(i);
    if (path.startsWith(QStringLiteral("/upload.cgi?WRITEPROTECT=ON&FTIME=0x")))
      prepareIdx = i;
    else if (path.startsWith(QStringLiteral("/upload.cgi?UPDIR=")))
      dirIdx = i;
    else if (path.startsWith(QStringLiteral("/upload.cgi")) && stub.requestHeads.at(i).contains("POST"))
      postIdx = i;
  }
  QVERIFY2(prepareIdx >= 0 && dirIdx > prepareIdx && postIdx > dirIdx,
           "the prepare/dir/upload stage order must hold (:108-159)");
  const QString preparePath = stub.requestPaths.at(prepareIdx);
  QVERIFY2(preparePath.contains(QRegularExpression(
               QStringLiteral("FTIME=0x[0-9a-f]+$"))),
           qPrintable(preparePath));
  QVERIFY2(stub.requestPaths.at(dirIdx).endsWith(QStringLiteral("/fa")),
           qPrintable(stub.requestPaths.at(dirIdx)));
  QVERIFY2(multiPartHasFilePart(stub.requestBodies.at(postIdx), "file",
                                QStringLiteral("job.gcode")),
           "the upload carries the file part");

  // A root upload (bare filename) selects "/" (:91-95).
  stub.requestPaths.clear();
  stub.requestHeads.clear();
  stub.requestBodies.clear();
  OWzx::PrintHostUploadRequest rootReq;
  rootReq.sourcePath = source;
  rootReq.uploadPath = QStringLiteral("job.gcode");
  QEventLoop loop2;
  bool finished2 = false;
  QTimer::singleShot(10000, &loop2, &QEventLoop::quit);
  handle =
      client.upload(&nam, rootReq,
                    PrintHostUploadCallbacks{
                        [](int) {},
                        [&] {
                          finished2 = true;
                          loop2.quit();
                        },
                        [&](const QString &e) {
                          errorText = e;
                          loop2.quit();
                        },
                        [] {}});
  loop2.exec();
  QVERIFY2(finished2, qPrintable(errorText));
  bool sawRootDir = false;
  for (const QString &path : stub.requestPaths)
    if (path.startsWith(QStringLiteral("/upload.cgi?UPDIR=/")))
      sawRootDir = true;
  QVERIFY2(sawRootDir, qPrintable(stub.requestPaths.join(QLatin1Char(';'))));

  // The upload-disabled test answer (:54-57).
  stub.routes[QStringLiteral("GET /command.cgi?op=118")] =
      PrefixHttpServer::Response{200, QByteArray("0")};
  PrintHostTestOutcome disabled;
  QEventLoop loop3;
  QTimer::singleShot(5000, &loop3, &QEventLoop::quit);
  client.test(&nam, [&](const PrintHostTestOutcome &o) {
    disabled = o;
    loop3.quit();
  });
  loop3.exec();
  QVERIFY(!disabled.ok);
  QVERIFY2(disabled.message.contains(QStringLiteral("Upload not enabled on FlashAir card.")),
           qPrintable(disabled.message));

  // A SUCCESS-less prepare stage fails with the bare unknown error and no
  // dir select follows (:115-124).
  stub.routes[QStringLiteral("GET /command.cgi?op=118")] =
      PrefixHttpServer::Response{200, QByteArray("1")};
  stub.routes[QStringLiteral("GET /upload.cgi?WRITEPROTECT=ON&FTIME=0x")] =
      PrefixHttpServer::Response{200, QByteArray("WRONG")};
  const int dirCountBefore = stub.requestPaths.size();
  OWzx::PrintHostUploadRequest failReq;
  failReq.sourcePath = source;
  failReq.uploadPath = QStringLiteral("job.gcode");
  QEventLoop loop4;
  bool finished4 = false;
  QString errorText4;
  QTimer::singleShot(10000, &loop4, &QEventLoop::quit);
  handle =
      client.upload(&nam, failReq,
                    PrintHostUploadCallbacks{
                        [](int) {},
                        [&] {
                          finished4 = true;
                          loop4.quit();
                        },
                        [&](const QString &e) {
                          errorText4 = e;
                          loop4.quit();
                        },
                        [] {}});
  loop4.exec();
  QVERIFY(!finished4);
  QCOMPARE(errorText4, QStringLiteral("Unknown error occurred"));
  // Only the pre-test (op=118) and the failed prepare (WRITEPROTECT) ran;
  // neither UPDIR nor multipart upload followed.
  QCOMPARE(stub.requestPaths.size(), dirCountBefore + 2);
  for (int i = dirCountBefore; i < stub.requestPaths.size(); ++i)
    QVERIFY2(!stub.requestPaths.at(i).contains(QStringLiteral("UPDIR=")),
             qPrintable(stub.requestPaths.at(i)));
}

// ── Batch D: UltiMaker ─────────────────────────────────────────────────────

// Qt canonicalizes custom header names on the wire ("serialNumber" ->
// "Serialnumber"), so the raw-head checks compare case-insensitively.
inline bool headContains(const QByteArray &head, const char *needle)
{
  return head.toLower().contains(QByteArray(needle).toLower());
}

void PrintHostServiceTests::ultiMakerDigestTestUploadAndCancel()
{
  PrefixHttpServer stub;
  QVERIFY(stub.start());
  stub.digestAuth = true;
  stub.routes.insert(
      QStringLiteral("GET /api/v1/system/variant"),
      PrefixHttpServer::Response{200, QByteArray("\"Ultimaker S5\"")});
  stub.routes.insert(
      QStringLiteral("GET /api/v1/auth/check/testuser"),
      PrefixHttpServer::Response{200, QByteArray("{\"message\": \"authorized\"}")});
  stub.routes.insert(QStringLiteral("GET /api/v1/auth/verify"),
                     PrefixHttpServer::Response{200, QByteArray("{\"message\": \"ok\"}")});
  stub.routes.insert(QStringLiteral("GET /api/v1/printer/status"),
                     PrefixHttpServer::Response{200, QByteArray("{\"err\": 0}")});
  stub.routes.insert(QStringLiteral("POST /api/v1/print_job"),
                     PrefixHttpServer::Response{200, QByteArray("{}")});
  // The rr_* endpoints sit at the ROOT in real RepRapFirmware; the client
  // normalizes the upstream /api/v1 concatenation quirk the same way the
  // Duet port does.
  stub.routes.insert(QStringLiteral("GET /rr_gcode?gcode="),
                     PrefixHttpServer::Response{200, QByteArray("ok")});
  stub.routes.insert(QStringLiteral("GET /rr_disconnect"),
                     PrefixHttpServer::Response{200, QByteArray("{}")});

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString source = tempDir.filePath(QStringLiteral("um.gcode"));
  QFile sourceFile(source);
  QVERIFY(sourceFile.open(QIODevice::WriteOnly));
  sourceFile.write(QByteArray(64, 'u'));
  sourceFile.close();

  QNetworkAccessManager nam;
  OWzx::PrintHostConfig config;
  config.url = stub.baseUrl();
  config.user = QStringLiteral("testuser");
  config.password = QStringLiteral("secret");
  UltiMakerHostClient client(config);

  // test(): the variant body plus the auth/check + auth/verify chain, all
  // under the digest handshake (:53-102).
  PrintHostTestOutcome outcome;
  QEventLoop loop0;
  QTimer::singleShot(8000, &loop0, &QEventLoop::quit);
  client.test(&nam, [&](const PrintHostTestOutcome &o) {
    outcome = o;
    loop0.quit();
  });
  loop0.exec();
  QVERIFY2(outcome.ok, qPrintable(outcome.message));
  QCOMPARE(outcome.message,
           QStringLiteral("Connection to UltiMaker works correctly."));
  QVERIFY2(stub.sawAuthorization,
           "the digest handshake must produce an Authorization header");
  QVERIFY(stub.requestPaths.contains(QStringLiteral("/api/v1/system/variant")));
  QVERIFY(stub.requestPaths.contains(QStringLiteral("/api/v1/auth/check/testuser")));
  QVERIFY(stub.requestPaths.contains(QStringLiteral("/api/v1/auth/verify")));

  // Invalid credentials: the auth/verify body decides (:335-343).
  stub.routes.insert(QStringLiteral("GET /api/v1/auth/verify"),
                     PrefixHttpServer::Response{200, QByteArray("{\"message\": \"no\"}")});
  {
    PrintHostTestOutcome bad;
    QEventLoop loopBad;
    QTimer::singleShot(8000, &loopBad, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      bad = o;
      loopBad.quit();
    });
    loopBad.exec();
    QVERIFY2(!bad.ok, qPrintable(bad.message));
    QCOMPARE(bad.message,
             QStringLiteral("Could not connect to UltiMaker: Invalid "
                            "authentication credentials"));
  }

  // RRF upload + the StartPrint post action: the print_job POST with the
  // jobname + file fields, the rr_gcode M32 query and the disconnect
  // (:447-514 / :635-664 / :565-580).
  stub.routes.insert(QStringLiteral("GET /api/v1/auth/verify"),
                     PrefixHttpServer::Response{200, QByteArray("{\"message\": \"ok\"}")});
  OWzx::PrintHostUploadRequest req;
  req.sourcePath = source;
  req.uploadPath = QStringLiteral("um.gcode");
  req.postAction = PostActionStartPrint;
  QEventLoop loop;
  bool finished = false;
  QString errorText;
  QTimer::singleShot(15000, &loop, &QEventLoop::quit);
  QPointer<PrintHostUploadHandle> handle =
      client.upload(&nam, req,
                    PrintHostUploadCallbacks{
                        [](int) {},
                        [&] {
                          finished = true;
                          loop.quit();
                        },
                        [&](const QString &e) {
                          errorText = e;
                          loop.quit();
                        },
                        [] {}});
  loop.exec();
  QVERIFY2(finished, qPrintable(errorText));
  const int jobIdx =
      stub.requestPaths.indexOf(QStringLiteral("/api/v1/print_job"));
  QVERIFY2(jobIdx >= 0, "the upload must hit the print_job endpoint");
  QVERIFY2(stub.requestHeads.at(jobIdx).contains("Authorization:"),
           "the upload carries the digest Authorization header");
  QCOMPARE(multiPartFieldValue(stub.requestBodies.at(jobIdx), "jobname"),
           QByteArray("um.gcode"));
  QVERIFY2(multiPartHasFilePart(stub.requestBodies.at(jobIdx), "file",
                                QStringLiteral("um.gcode")),
           "the file part carries the upload path name");
  // The start query and the disconnect ride fire-and-forget GETs that may
  // still be in flight when the session settles: wait for them.
  QString startPath;
  QTRY_VERIFY_WITH_TIMEOUT([&] {
    for (const QString &path : stub.requestPaths) {
      if (path.startsWith(QStringLiteral("/rr_gcode?gcode="))) {
        startPath = path;
        return true;
      }
    }
    return false;
  }(), 5000);
  QVERIFY2(startPath.contains(QLatin1String("M32")), qPrintable(startPath));
  QVERIFY2(startPath.contains(QLatin1String("um.gcode")), qPrintable(startPath));
  QTRY_VERIFY_WITH_TIMEOUT([&] {
    for (const QString &path : stub.requestPaths)
      if (path.startsWith(QStringLiteral("/rr_disconnect")))
        return true;
    return false;
  }(), 5000);

  // The body err-code gate (:483): a non-zero err fails with the bare
  // unknown-error text and no start command follows.
  const int pathsBefore = stub.requestPaths.size();
  stub.routes.insert(QStringLiteral("POST /api/v1/print_job"),
                     PrefixHttpServer::Response{200, QByteArray("{\"err\": 5}")});
  OWzx::PrintHostUploadRequest errReq;
  errReq.sourcePath = source;
  errReq.uploadPath = QStringLiteral("um.gcode");
  QEventLoop loop2;
  bool finished2 = false;
  QString errorText2;
  QTimer::singleShot(10000, &loop2, &QEventLoop::quit);
  handle = client.upload(&nam, errReq,
                         PrintHostUploadCallbacks{
                             [](int) {},
                             [&] {
                               finished2 = true;
                               loop2.quit();
                             },
                             [&](const QString &e) {
                               errorText2 = e;
                               loop2.quit();
                             },
                             [] {}});
  loop2.exec();
  QVERIFY(!finished2);
  QCOMPARE(errorText2, QStringLiteral("Unknown error occurred"));

  // Cancel safety: the silent connect stage never answers, so the cancel
  // aborts the probe and the session reports onCancelled (never
  // finished/error).
  {
    PrefixHttpServer silentStub;
    QVERIFY(silentStub.start());
    silentStub.digestAuth = true;
    silentStub.silentPaths.push_back(QStringLiteral("/api/v1/printer/status"));
    OWzx::PrintHostConfig silentConfig;
    silentConfig.url = silentStub.baseUrl();
    silentConfig.user = QStringLiteral("testuser");
    silentConfig.password = QStringLiteral("secret");
    UltiMakerHostClient silentClient(silentConfig);
    OWzx::PrintHostUploadRequest cancelReq;
    cancelReq.sourcePath = source;
    QEventLoop loop3;
    bool finished3 = false;
    bool errored3 = false;
    bool cancelled3 = false;
    QTimer::singleShot(300, &loop3, [&] {
      if (handle)
        handle->cancel();
    });
    QTimer::singleShot(8000, &loop3, &QEventLoop::quit);
    handle = silentClient.upload(&nam, cancelReq,
                                 PrintHostUploadCallbacks{
                                     [](int) {},
                                     [&] {
                                       finished3 = true;
                                       loop3.quit();
                                     },
                                     [&](const QString &) {
                                       errored3 = true;
                                       loop3.quit();
                                     },
                                     [&] {
                                       cancelled3 = true;
                                       loop3.quit();
                                     }});
    loop3.exec();
    QVERIFY2(cancelled3, "the cancel during the connect stage must win");
    QVERIFY2(!finished3, "a cancelled upload must never report finished");
    QVERIFY2(!errored3, "a cancelled upload must never report an error");
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QVERIFY(handle.isNull());
  }
  Q_UNUSED(pathsBefore);
}

// ── Batch D: Flashforge ────────────────────────────────────────────────────

void PrintHostServiceTests::flashforgeLocalApiAndSerialConsole()
{
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  // The local-API branch (serialNumber + checkCode): the detail probe and
  // the uploadGcode multipart with the header annotation (:512-516 /
  // :594-656).
  {
    PrefixHttpServer http;
    QVERIFY(http.start());
    http.routes.insert(QStringLiteral("POST /detail"),
                       PrefixHttpServer::Response{200, QByteArray("{\"code\": 0}")});
    http.routes.insert(QStringLiteral("POST /uploadGcode"),
                       PrefixHttpServer::Response{200, QByteArray("{\"code\": 0}")});
    const QString source = tempDir.filePath(QStringLiteral("ff.gcode"));
    QFile sourceFile(source);
    QVERIFY(sourceFile.open(QIODevice::WriteOnly));
    sourceFile.write(QByteArray(48, 'f'));
    sourceFile.close();

    QNetworkAccessManager nam;
    OWzx::PrintHostConfig config;
    config.url = QStringLiteral("127.0.0.1");
    config.apiKey = QStringLiteral("check-code");
    TestFlashforgeHostClient client(config);
    client.serialNumberValue = QStringLiteral("SN-9");
    client.localApiPortValue = http.baseUrl().section(QLatin1Char(':'), -1);

    PrintHostTestOutcome outcome;
    QEventLoop loop0;
    QTimer::singleShot(8000, &loop0, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      outcome = o;
      loop0.quit();
    });
    loop0.exec();
    QVERIFY2(outcome.ok, qPrintable(outcome.message));
    QCOMPARE(outcome.message,
             QStringLiteral("Connected to Flashforge local API successfully."));
    QVERIFY(http.requestBodies.first().contains("\"serialNumber\":\"SN-9\""));
    QVERIFY(http.requestBodies.first().contains("\"checkCode\":\"check-code\""));

    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = QStringLiteral("ff print.gcode");
    req.postAction = PostActionStartPrint;
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY2(finished, qPrintable(errorText));
    int uploadIdx = -1;
    for (int i = 0; i < http.requestPaths.size(); ++i) {
      if (http.requestPaths.at(i).startsWith(QStringLiteral("/uploadGcode"))) {
        uploadIdx = i;
        break;
      }
    }
    QVERIFY2(uploadIdx >= 0, "the upload must hit the uploadGcode endpoint");
    const QByteArray head = http.requestHeads.at(uploadIdx);
    QVERIFY2(headContains(head, "serialNumber: SN-9"), head.constData());
    QVERIFY2(headContains(head, "checkCode: check-code"), head.constData());
    QVERIFY2(headContains(head, "printNow: true"), head.constData());
    QVERIFY2(headContains(head, "fileSize: 48"), head.constData());
    QVERIFY2(headContains(head, "materialMappings: W10="), head.constData());
    // The local-API sanitizer keeps spaces (:210-219); the serial sanitizer
    // does not.
    QVERIFY2(multiPartHasFilePart(http.requestBodies.at(uploadIdx), "gcodeFile",
                                  QStringLiteral("ff print.gcode")),
             "the file part carries the local-API sanitized name");

    // The code gate (:183-196): a non-zero code names the error.
    http.routes.insert(QStringLiteral("POST /uploadGcode"),
                       PrefixHttpServer::Response{200,
                                                  QByteArray("{\"code\": 7, \"message\": \"busy\"}")});
    QEventLoop loop2;
    bool finished2 = false;
    QString errorText2;
    QTimer::singleShot(10000, &loop2, &QEventLoop::quit);
    handle = client.upload(&nam, req,
                           PrintHostUploadCallbacks{
                               [](int) {},
                               [&] {
                                 finished2 = true;
                                 loop2.quit();
                               },
                               [&](const QString &e) {
                                 errorText2 = e;
                                 loop2.quit();
                               },
                               [] {}});
    loop2.exec();
    QVERIFY(!finished2);
    QCOMPARE(errorText2, QStringLiteral("Flashforge local API error 7: busy"));
  }

  // The serial branch (no serial number): the ~M601 S1 test probe, then the
  // connect + M28 + chunks + M29 + M23 console chain (:347-364 / :382-510).
  {
    MksConsoleServer console;
    QVERIFY(console.start());
    const QString source = tempDir.filePath(QStringLiteral("ffs.gcode"));
    QFile sourceFile(source);
    QVERIFY(sourceFile.open(QIODevice::WriteOnly));
    // No trailing newline: the raw chunk rides one console line (the stub
    // records per '\n' line).
    sourceFile.write("FF-DATA"); // 7 bytes
    sourceFile.close();

    QNetworkAccessManager nam;
    OWzx::PrintHostConfig config;
    config.url = QStringLiteral("127.0.0.1");
    TestFlashforgeHostClient client(config);
    client.consolePortValue = QString::number(console.port());

    PrintHostTestOutcome outcome;
    QEventLoop loop0;
    QTimer::singleShot(8000, &loop0, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      outcome = o;
      loop0.quit();
    });
    loop0.exec();
    QVERIFY2(outcome.ok, qPrintable(outcome.message));
    QCOMPARE(outcome.message,
             QStringLiteral("Serial connection to Flashforge is working "
                            "correctly."));
    // The command texts carry their own "\r\n" and the console appends the
    // TCPConsole newline, so each probe yields one real line plus one empty
    // echo line on the stub.
    QVERIFY2(!console.commands.isEmpty() && console.commands.first().trimmed()
                 == QStringLiteral("~M601 S1"),
             qPrintable(console.commands.join(QLatin1Char(';'))));

    // StartPrint upload: M28 names the SIZE, the 4096-byte data chunks
    // stream without waiting, the 3s pause precedes M29, then M23 starts
    // (:428-510 / :411-426). Console lines: 4 connect + M28 + chunk + M29
    // + M23 (the "\r\n"-carrying connect/M29 commands each add one empty
    // echo line; M28/M23 are bare upstream); the probe lines from test()
    // are dropped first.
    console.commands.clear();
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = QStringLiteral("ffs.gcode");
    req.postAction = PostActionStartPrint;
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(15000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY2(finished, qPrintable(errorText));
    // 4 connect commands + M28 + raw data chunk (no trailing newline injected)
    // followed immediately by ~M29 + M23. Connect texts and ~M29 carry their
    // own "\r\n" and the console appends "\n", so FF-DATA concatenates directly
    // before ~M29 on the wire.
    QTRY_COMPARE_WITH_TIMEOUT(console.commands.size(), 12, 8000);
    QStringList stripped;
    for (const QString &command : console.commands)
      if (!command.trimmed().isEmpty())
        stripped.push_back(command.trimmed());
    QCOMPARE(stripped.size(), 7);
    QCOMPARE(stripped.mid(4), QStringList({QStringLiteral("~M28 7 0:/user/ffs.gcode"),
                                           QStringLiteral("FF-DATA~M29"),
                                           QStringLiteral("~M23 0:/user/ffs.gcode")}));

    // PostActionNone: no M23 follows the save (:499-500).
    auto nonEmptyCount = [&console]() {
      int count = 0;
      for (const QString &command : console.commands)
        if (!command.trimmed().isEmpty())
          ++count;
      return count;
    };
    const int countBefore = nonEmptyCount();
    OWzx::PrintHostUploadRequest plainReq;
    plainReq.sourcePath = source;
    plainReq.uploadPath = QStringLiteral("ffs.gcode");
    QEventLoop loop2;
    bool finished2 = false;
    QString errorText2;
    QTimer::singleShot(15000, &loop2, &QEventLoop::quit);
    handle = client.upload(&nam, plainReq,
                           PrintHostUploadCallbacks{
                               [](int) {},
                               [&] {
                                 finished2 = true;
                                 loop2.quit();
                               },
                               [&](const QString &e) {
                                 errorText2 = e;
                                 loop2.quit();
                               },
                               [] {}});
    loop2.exec();
    QVERIFY2(finished2, qPrintable(errorText2));
    QTRY_COMPARE_WITH_TIMEOUT(nonEmptyCount(), countBefore + 6, 8000);
    QString lastNonEmpty;
    for (const QString &command : console.commands)
      if (!command.trimmed().isEmpty())
        lastNonEmpty = command.trimmed();
    QCOMPARE(lastNonEmpty, QStringLiteral("FF-DATA~M29"));
  }
}

// ── Batch D: ElegooLink ────────────────────────────────────────────────────

void PrintHostServiceTests::elegooLinkOctoCcAndCc2Paths()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  stub.routes.insert(QStringLiteral("GET /api/version"),
                     StubHttpServer::Response{200,
                                              QByteArray("{\"api\": \"0.1\", \"text\": \"OctoPrint 1.9\"}")});
  stub.routes.insert(QStringLiteral("POST /api/files/local"),
                     StubHttpServer::Response{200, QByteArray("{}")});
  stub.routes.insert(QStringLiteral("GET /"),
                     StubHttpServer::Response{200,
                                              QByteArray("{\"Api\": \"ELEGOO SDCP\"}")});
  stub.routes.insert(QStringLiteral("POST /uploadFile/upload"),
                     StubHttpServer::Response{200, QByteArray("{\"code\": \"000000\"}")});
  stub.routes.insert(QStringLiteral("GET /system/info?X-Token=123456"),
                     StubHttpServer::Response{200,
                                              QByteArray("{\"error_code\": 0, \"system_info\": {\"sn\": \"SN-CC2\"}}")});
  stub.routes.insert(QStringLiteral("PUT /upload"),
                     StubHttpServer::Response{200, QByteArray("{\"error_code\": 0}")});

  WsServer ws;
  QVERIFY(ws.start());

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString source = tempDir.filePath(QStringLiteral("el.gcode"));
  QFile sourceFile(source);
  QVERIFY(sourceFile.open(QIODevice::WriteOnly));
  sourceFile.write(QByteArray(96, 'e'));
  sourceFile.close();
  const QString md5 = QCryptographicHash::hash(QByteArray(96, 'e'),
                                               QCryptographicHash::Md5)
                          .toHex();

  QNetworkAccessManager nam;

  // Other (no model): the OctoPrint probe passes -> the api/files/local
  // upload (:465-471 / :660-662).
  {
    OWzx::PrintHostConfig config;
    config.url = stub.baseUrl();
    config.apiKey = QStringLiteral("el-key");
    TestElegooLinkHostClient client(config);
    PrintHostTestOutcome outcome;
    QEventLoop loop0;
    QTimer::singleShot(8000, &loop0, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      outcome = o;
      loop0.quit();
    });
    loop0.exec();
    QVERIFY2(outcome.ok, qPrintable(outcome.message));
    QCOMPARE(outcome.message,
             QStringLiteral("Connection to ElegooLink is working correctly."));

    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = QStringLiteral("el.gcode");
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY2(finished, qPrintable(errorText));
    const int uploadIdx =
        stub.requestPaths.indexOf(QStringLiteral("/api/files/local"));
    QVERIFY2(uploadIdx >= 0, "the Other branch must ride the OctoPrint upload");
    QVERIFY2(stub.requestHeads.at(uploadIdx).contains("X-Api-Key: el-key"),
             "the OctoPrint branch carries the X-Api-Key");
    QVERIFY(multiPartHasFilePart(stub.requestBodies.at(uploadIdx), "file",
                                 QStringLiteral("el.gcode")));
  }

  // CC: the SDCP root probe, the chunked multipart with the md5/uuid
  // fields, then the WebSocket start (:445-452 / :727-890 / :1095-1230).
  {
    // Full recorder reset: requestPaths alone leaves requestBodies aligned to
    // the previous branch, so body assertions read the OctoPrint upload.
    stub.requestPaths.clear();
    stub.requestHeads.clear();
    stub.requestBodies.clear();
    OWzx::PrintHostConfig config;
    config.url = stub.baseUrl();
    config.apiKey = QStringLiteral("el-key");
    TestElegooLinkHostClient client(config);
    client.printerModelValue = QStringLiteral("Elegoo Centauri Right");
    client.wsPortValue = QString::number(ws.port());

    PrintHostTestOutcome outcome;
    QEventLoop loop0;
    QTimer::singleShot(8000, &loop0, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      outcome = o;
      loop0.quit();
    });
    loop0.exec();
    QVERIFY2(outcome.ok, qPrintable(outcome.message));

    ws.onTextFrame = [&](QTcpSocket *sock, const QString &text) {
      if (text.contains(QLatin1String("\"Cmd\":0")))
        ws.sendText(sock, QStringLiteral("{\"Status\":{\"CurrentStatus\":[0]}}"));
      else if (text.contains(QLatin1String("\"Cmd\":128")))
        ws.sendText(sock, QStringLiteral(
                              "{\"Data\":{\"Cmd\":128,\"Data\":{\"Ack\":0}}}"));
    };
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = QStringLiteral("el.gcode");
    req.postAction = PostActionStartPrint;
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(15000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    ws.onTextFrame = nullptr;
    QVERIFY2(finished, qPrintable(errorText));
    const int chunkIdx =
        stub.requestPaths.indexOf(QStringLiteral("/uploadFile/upload"));
    QVERIFY2(chunkIdx >= 0, "the CC branch must ride the chunked upload");
    QCOMPARE(multiPartFieldValue(stub.requestBodies.at(chunkIdx), "Check"),
             QByteArray("1"));
    QCOMPARE(multiPartFieldValue(stub.requestBodies.at(chunkIdx), "S-File-MD5"),
             md5.toUtf8());
    QCOMPARE(multiPartFieldValue(stub.requestBodies.at(chunkIdx), "Offset"),
             QByteArray("0"));
    QCOMPARE(multiPartFieldValue(stub.requestBodies.at(chunkIdx), "TotalSize"),
             QByteArray("96"));
    QVERIFY2(multiPartHasFilePart(stub.requestBodies.at(chunkIdx), "File",
                                  QStringLiteral("el.gcode")),
             "the File part carries the upload name");
    QVERIFY2(!ws.received.isEmpty(), "the start must open the WebSocket");
    const QString start = ws.received.last();
    QVERIFY2(start.contains(QLatin1String("\"Cmd\":128")), qPrintable(start));
    QVERIFY2(start.contains(QLatin1String("/local/el.gcode")),
             qPrintable(start));
  }

  // CC2: the token probe (default token 123456, :82 / :148-151) and the PUT
  // chunk upload with the octet-stream headers (:892-1030); no start print.
  {
    stub.requestPaths.clear();
    stub.requestHeads.clear();
    stub.requestBodies.clear();
    ws.received.clear();
    OWzx::PrintHostConfig config;
    config.url = stub.baseUrl(); // no apikey -> the default CC2 token
    TestElegooLinkHostClient client(config);
    client.printerModelValue = QStringLiteral("Elegoo Centauri 2");

    PrintHostTestOutcome outcome;
    QEventLoop loop0;
    QTimer::singleShot(8000, &loop0, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      outcome = o;
      loop0.quit();
    });
    loop0.exec();
    QVERIFY2(outcome.ok, qPrintable(outcome.message));
    QVERIFY(stub.requestPaths.contains(
        QStringLiteral("/system/info?X-Token=123456")));

    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = QStringLiteral("el.gcode");
    req.postAction = PostActionStartPrint; // the CC2 drops the start action
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY2(finished, qPrintable(errorText));
    const int putIdx = stub.requestPaths.indexOf(QStringLiteral("/upload"));
    QVERIFY2(putIdx >= 0, "the CC2 branch must PUT the chunk upload");
    const QByteArray head = stub.requestHeads.at(putIdx);
    QVERIFY2(headContains(head, "X-Token: 123456"), head.constData());
    QVERIFY2(headContains(head, "Content-Type: application/octet-stream"),
             head.constData());
    QVERIFY2(headContains(head, "Content-Range: bytes 0-95/96"), head.constData());
    QVERIFY2(headContains(head, "X-File-Md5: " + md5.toUtf8()), head.constData());
    QVERIFY2(headContains(head, "X-File-Name: el.gcode"), head.constData());
    QVERIFY2(stub.requestBodies.at(putIdx) == QByteArray(96, 'e'),
             "the PUT body is the raw chunk");
    QVERIFY2(ws.received.isEmpty(),
             "the CC2 branch must never drive the start WebSocket");
  }
}

// ── Batch D: SimplyPrint ───────────────────────────────────────────────────

void PrintHostServiceTests::simplyPrintTokenInfoAndTempUpload()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  stub.routes.insert(QStringLiteral("GET /oauth2/TokenInfo"),
                     StubHttpServer::Response{200, QByteArray("{\"user\": 7}")});
  stub.routes.insert(QStringLiteral("POST /api/files/TempUpload"),
                     StubHttpServer::Response{200, QByteArray("{\"uuid\": \"u-1\"}")});

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString source = tempDir.filePath(QStringLiteral("sp.gcode"));
  QFile sourceFile(source);
  QVERIFY(sourceFile.open(QIODevice::WriteOnly));
  sourceFile.write(QByteArray(32, 's'));
  sourceFile.close();

  QNetworkAccessManager nam;
  OWzx::PrintHostConfig config;
  config.url = QStringLiteral("https://simplyprint.io");
  config.apiKey = QStringLiteral("sp-token");
  TestSimplyPrintHostClient client(config);
  client.apiBaseValue = stub.baseUrl();
  client.homeBaseValue = stub.baseUrl();

  // test(): the TokenInfo probe with the Bearer header and the plugin user
  // agent (:282-303).
  PrintHostTestOutcome outcome;
  QEventLoop loop0;
  QTimer::singleShot(8000, &loop0, &QEventLoop::quit);
  client.test(&nam, [&](const PrintHostTestOutcome &o) {
    outcome = o;
    loop0.quit();
  });
  loop0.exec();
  QVERIFY2(outcome.ok, qPrintable(outcome.message));
  QCOMPARE(outcome.message,
           QStringLiteral("Connected to SimplyPrint successfully!"));
  const int tokenIdx =
      stub.requestPaths.indexOf(QStringLiteral("/oauth2/TokenInfo"));
  QVERIFY2(tokenIdx >= 0, "the test must probe the TokenInfo endpoint");
  QVERIFY2(stub.requestHeads.at(tokenIdx).contains("Authorization: Bearer sp-token"),
           stub.requestHeads.at(tokenIdx).constData());
  QVERIFY2(stub.requestHeads.at(tokenIdx).contains("User-Agent: SimplyPrint Orca Plugin"),
           stub.requestHeads.at(tokenIdx).constData());

  // The unlinked-account paths (:282-285 / :506-510).
  {
    OWzx::PrintHostConfig bareConfig;
    bareConfig.url = config.url;
    TestSimplyPrintHostClient bare(bareConfig);
    bare.apiBaseValue = stub.baseUrl();
    bare.homeBaseValue = stub.baseUrl();
    PrintHostTestOutcome bareOutcome;
    QEventLoop loopBare;
    QTimer::singleShot(5000, &loopBare, &QEventLoop::quit);
    bare.test(&nam, [&](const PrintHostTestOutcome &o) {
      bareOutcome = o;
      loopBare.quit();
    });
    loopBare.exec();
    QVERIFY(!bareOutcome.ok);

    OWzx::PrintHostUploadRequest bareReq;
    bareReq.sourcePath = source;
    QEventLoop loopBare2;
    bool errored = false;
    QString errorText;
    QTimer::singleShot(5000, &loopBare2, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> bareHandle =
        bare.upload(&nam, bareReq,
                    PrintHostUploadCallbacks{
                        [](int) {},
                        [&] { loopBare2.quit(); },
                        [&](const QString &e) {
                          errored = true;
                          errorText = e;
                          loopBare2.quit();
                        },
                        [] {}});
    loopBare2.exec();
    QVERIFY(errored);
    QCOMPARE(errorText,
             QStringLiteral("SimplyPrint account not linked. Go to Connect "
                            "options to set it up."));
  }

  // The TempUpload path with the QueuePrint import open (:305-369).
  {
    OWzx::PrintHostUploadRequest req;
    req.sourcePath = source;
    req.uploadPath = QStringLiteral("sp.gcode");
    req.postAction = PostActionQueuePrint;
    QEventLoop loop;
    bool finished = false;
    QString errorText;
    QTimer::singleShot(10000, &loop, &QEventLoop::quit);
    QPointer<PrintHostUploadHandle> handle =
        client.upload(&nam, req,
                      PrintHostUploadCallbacks{
                          [](int) {},
                          [&] {
                            finished = true;
                            loop.quit();
                          },
                          [&](const QString &e) {
                            errorText = e;
                            loop.quit();
                          },
                          [] {}});
    loop.exec();
    QVERIFY2(finished, qPrintable(errorText));
    const int uploadIdx =
        stub.requestPaths.indexOf(QStringLiteral("/api/files/TempUpload"));
    QVERIFY2(uploadIdx >= 0, "the upload must hit the TempUpload endpoint");
    QVERIFY2(multiPartHasFilePart(stub.requestBodies.at(uploadIdx), "file",
                                  QStringLiteral("sp.gcode")),
             "the file part carries the upload name");
    QTRY_VERIFY_WITH_TIMEOUT(!client.openedUrls.isEmpty(), 3000);
    const QString importUrl = client.openedUrls.first();
    QVERIFY2(importUrl.contains(QLatin1String("/panel?import=tmp%3Au-1")),
             qPrintable(importUrl));
    QVERIFY2(importUrl.contains(QLatin1String("filename=sp.gcode")),
             qPrintable(importUrl));
  }

  // The 401 surfaces as the plain failure (:298-302).
  {
    stub.routes.insert(QStringLiteral("GET /oauth2/TokenInfo"),
                       StubHttpServer::Response{401, QByteArray("{\"message\": \"expired\"}")});
    PrintHostTestOutcome bad;
    QEventLoop loopBad;
    QTimer::singleShot(5000, &loopBad, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      bad = o;
      loopBad.quit();
    });
    loopBad.exec();
    QVERIFY2(!bad.ok, qPrintable(bad.message));
    QVERIFY2(bad.message.startsWith(
                 QStringLiteral("Could not connect to SimplyPrint: HTTP 401")),
             qPrintable(bad.message));
  }
}

// ── Batch D: 3DPrinterOS ───────────────────────────────────────────────────

void PrintHostServiceTests::threeDPrinterOsCheckSessionUploadAndQuickPrint()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  stub.routes.insert(QStringLiteral("POST /apiglobal/check_session"),
                     StubHttpServer::Response{200, QByteArray("{\"result\": true}")});
  stub.routes.insert(QStringLiteral("POST /apiglobal/get_printer_types"),
                     StubHttpServer::Response{200,
                                              QByteArray("{\"result\": true, \"message\": [{\"description\": \"Ender\", \"id\": \"pt-9\"}]}")});
  stub.routes.insert(QStringLiteral("POST /apiglobal/upload"),
                     StubHttpServer::Response{200,
                                              QByteArray("{\"result\": true, \"message\": {\"file_id\": \"f-77\"}}")});
  stub.routes.insert(QStringLiteral("POST /apiglobal/file_update"),
                     StubHttpServer::Response{200, QByteArray("{\"result\": true}")});

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString source = tempDir.filePath(QStringLiteral("cloud.gcode"));
  QFile sourceFile(source);
  QVERIFY(sourceFile.open(QIODevice::WriteOnly));
  sourceFile.write(QByteArray(24, 'c'));
  sourceFile.close();

  QNetworkAccessManager nam;
  OWzx::PrintHostConfig config;
  config.url = stub.baseUrl();
  config.apiKey = QStringLiteral("sess-key");
  TestThreeDPrinterOSHostClient client(config);

  // test(): the check_session verdict (:328-331 / :573-590).
  PrintHostTestOutcome outcome;
  QEventLoop loop0;
  QTimer::singleShot(8000, &loop0, &QEventLoop::quit);
  client.test(&nam, [&](const PrintHostTestOutcome &o) {
    outcome = o;
    loop0.quit();
  });
  loop0.exec();
  QVERIFY2(outcome.ok, qPrintable(outcome.message));
  QCOMPARE(outcome.message,
           QStringLiteral("Connection to 3DPrinterOS cloud works correctly."));
  int checkIdx = -1;
  for (int i = 0; i < stub.requestPaths.size(); ++i) {
    if (stub.requestPaths.at(i) == QStringLiteral("/apiglobal/check_session")) {
      checkIdx = i;
      break;
    }
  }
  QVERIFY2(checkIdx >= 0, "the test must POST the check_session form");
  QCOMPARE(stub.requestBodies.at(checkIdx), QByteArray("session=sess-key"));

  // The failed session: the server message surfaces (:577-586).
  stub.routes.insert(QStringLiteral("POST /apiglobal/check_session"),
                     StubHttpServer::Response{200,
                                              QByteArray("{\"result\": false, \"message\": \"bad session\"}")});
  {
    PrintHostTestOutcome bad;
    QEventLoop loopBad;
    QTimer::singleShot(5000, &loopBad, &QEventLoop::quit);
    client.test(&nam, [&](const PrintHostTestOutcome &o) {
      bad = o;
      loopBad.quit();
    });
    loopBad.exec();
    QVERIFY2(!bad.ok, qPrintable(bad.message));
    QCOMPARE(bad.message,
             QStringLiteral("Error session check: bad session\n\n"));
  }
  stub.routes.insert(QStringLiteral("POST /apiglobal/check_session"),
                     StubHttpServer::Response{200, QByteArray("{\"result\": true}")});

  // The upload chain: printer types -> apiglobal/upload -> file_update ->
  // the quickprint open (:381-524).
  OWzx::PrintHostUploadRequest req;
  req.sourcePath = source;
  req.uploadPath = QStringLiteral("cloud.gcode");
  req.postAction = PostActionStartPrint;
  QEventLoop loop;
  bool finished = false;
  QString errorText;
  QTimer::singleShot(10000, &loop, &QEventLoop::quit);
  QPointer<PrintHostUploadHandle> handle =
      client.upload(&nam, req,
                    PrintHostUploadCallbacks{
                        [](int) {},
                        [&] {
                          finished = true;
                          loop.quit();
                        },
                        [&](const QString &e) {
                          errorText = e;
                          loop.quit();
                        },
                        [] {}});
  loop.exec();
  QVERIFY2(finished, qPrintable(errorText));
  int uploadIdx = -1;
  int updateIdx = -1;
  for (int i = 0; i < stub.requestPaths.size(); ++i) {
    if (stub.requestPaths.at(i) == QStringLiteral("/apiglobal/upload"))
      uploadIdx = i;
    if (stub.requestPaths.at(i) == QStringLiteral("/apiglobal/file_update"))
      updateIdx = i;
  }
  QVERIFY2(uploadIdx >= 0, "the upload must hit apiglobal/upload");
  QCOMPARE(multiPartFieldValue(stub.requestBodies.at(uploadIdx), "session"),
           QByteArray("sess-key"));
  QCOMPARE(multiPartFieldValue(stub.requestBodies.at(uploadIdx), "upload_type_id"),
           QByteArray("7"));
  QCOMPARE(multiPartFieldValue(stub.requestBodies.at(uploadIdx), "zip"),
           QByteArray("false"));
  QVERIFY2(multiPartHasFilePart(stub.requestBodies.at(uploadIdx), "file",
                                QStringLiteral("cloud.gcode")),
           "the file part carries the upload name");
  // The file_update rides a fire-and-forget POST that may still be in
  // flight when the session settles: wait for it.
  QTRY_VERIFY_WITH_TIMEOUT([&] {
    for (int i = 0; i < stub.requestPaths.size(); ++i)
      if (stub.requestPaths.at(i) == QStringLiteral("/apiglobal/file_update")) {
        updateIdx = i;
        return true;
      }
    return false;
  }(), 5000);
  QVERIFY2(stub.requestBodies.at(updateIdx).contains("session=sess-key"),
           stub.requestBodies.at(updateIdx).constData());
  QVERIFY2(stub.requestBodies.at(updateIdx).contains("updates[f-77][ptype]=pt-9"),
           stub.requestBodies.at(updateIdx).constData());
  QVERIFY2(stub.requestBodies.at(updateIdx).contains("updates[f-77][gtype]=OrcaSlicer"),
           stub.requestBodies.at(updateIdx).constData());
  QTRY_VERIFY_WITH_TIMEOUT(!client.openedUrls.isEmpty(), 3000);
  QCOMPARE(client.openedUrls.first(),
           stub.baseUrl() + QStringLiteral("/quickprint?file_id=f-77"));

  // The failing upload verdict surfaces the server message (:497-499).
  stub.routes.insert(QStringLiteral("POST /apiglobal/upload"),
                     StubHttpServer::Response{200,
                                              QByteArray("{\"result\": false, \"message\": \"quota\"}")});
  QEventLoop loop2;
  bool finished2 = false;
  QString errorText2;
  QTimer::singleShot(10000, &loop2, &QEventLoop::quit);
  handle = client.upload(&nam, req,
                         PrintHostUploadCallbacks{
                             [](int) {},
                             [&] {
                               finished2 = true;
                               loop2.quit();
                             },
                             [&](const QString &e) {
                               errorText2 = e;
                               loop2.quit();
                             },
                             [] {}});
  loop2.exec();
  QVERIFY(!finished2);
  QCOMPARE(errorText2, QStringLiteral("quota"));
}

void PrintHostServiceTests::flashforgeSerialPreservesRawBytesOver12KB()
{
  // Raw byte-recording TCP peer for Flashforge serial upload: replies "ok\n"
  // to command lines (~M601/~M115/~M650/~M119/~M28/~M29) and captures the
  // exact raw bytes transmitted between ~M28 and ~M29.
  QTcpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  QByteArray uploadConnectionBytes;
  int connectionIndex = 0;
  QObject::connect(&server, &QTcpServer::newConnection, &server, [&]() {
    QTcpSocket *socket = server.nextPendingConnection();
    const int connId = ++connectionIndex;
    QObject::connect(socket, &QTcpSocket::readyRead, socket,
                     [socket, connId, &uploadConnectionBytes,
                      inData = false, m28Expected = 0, receivedData = 0,
                      lineBuf = QByteArray{}]() mutable {
                       const QByteArray chunk = socket->readAll();
                       if (connId == 2)
                         uploadConnectionBytes += chunk;
                       lineBuf += chunk;
                       while (!lineBuf.isEmpty()) {
                         if (inData) {
                           const int need = m28Expected - receivedData;
                           const int take = qMin(need, int(lineBuf.size()));
                           receivedData += take;
                           lineBuf.remove(0, take);
                           if (receivedData >= m28Expected)
                             inData = false;
                           continue;
                         }
                         const int nl = lineBuf.indexOf('\n');
                         if (nl < 0)
                           break;
                         const QByteArray line = lineBuf.left(nl).trimmed();
                         lineBuf.remove(0, nl + 1);
                         if (line.startsWith("~M28 ")) {
                           const QList<QByteArray> parts = line.split(' ');
                           if (parts.size() >= 2) {
                             m28Expected = parts.at(1).toInt();
                             receivedData = 0;
                             inData = (m28Expected > 0);
                           }
                         }
                         if (!line.isEmpty())
                           socket->write("ok\n");
                       }
                     });
    QObject::connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
  });

  // Build >12KB G-code containing multi-byte UTF-8 comments spanning multiple
  // 4096-byte chunks.
  QByteArray expectedGcode;
  const QByteArray utf8Line = QByteArray("; UTF-8 comment ")
      + QString::fromUtf8("切片测试模型-中文注释").toUtf8()
      + QByteArray(" G1 X123.456 Y78.901 E0.12345\n");
  while (expectedGcode.size() < 13500)
    expectedGcode += utf8Line;
  QVERIFY(expectedGcode.size() > 12288);

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString source = tempDir.filePath(QStringLiteral("utf8_large.gcode"));
  {
    QFile f(source);
    QVERIFY(f.open(QIODevice::WriteOnly));
    QCOMPARE(f.write(expectedGcode), qint64(expectedGcode.size()));
  }

  QNetworkAccessManager nam;
  OWzx::PrintHostConfig config;
  config.url = QStringLiteral("127.0.0.1");
  TestFlashforgeHostClient client(config);
  client.consolePortValue = QString::number(server.serverPort());

  OWzx::PrintHostUploadRequest req;
  req.sourcePath = source;
  req.uploadPath = QStringLiteral("utf8_large.gcode");
  req.postAction = PostActionNone;

  QEventLoop loop;
  bool finished = false;
  QString errorText;
  QTimer::singleShot(15000, &loop, &QEventLoop::quit);
  client.upload(&nam, req,
                PrintHostUploadCallbacks{
                    [](int) {},
                    [&] {
                      finished = true;
                      loop.quit();
                    },
                    [&](const QString &e) {
                      errorText = e;
                      loop.quit();
                    },
                    [] {}});
  loop.exec();
  QVERIFY2(finished, qPrintable(errorText));

  const QByteArray expectedHeader =
      QByteArray("~M28 ") + QByteArray::number(expectedGcode.size())
      + QByteArray(" 0:/user/utf8_large.gcode\n");
  const QByteArray expectedTrailer = QByteArray("~M29\r\n\n");
  QVERIFY2(uploadConnectionBytes.startsWith(expectedHeader),
           uploadConnectionBytes.left(80).constData());
  QVERIFY2(uploadConnectionBytes.endsWith(expectedTrailer),
           uploadConnectionBytes.right(40).constData());
  const QByteArray actualPayload = uploadConnectionBytes.mid(
      expectedHeader.size(),
      uploadConnectionBytes.size() - expectedHeader.size() - expectedTrailer.size());
  QCOMPARE(actualPayload.size(), expectedGcode.size());
  QCOMPARE(actualPayload, expectedGcode);
}

void PrintHostServiceTests::uploadQueueSyncFailureQueuesNextAndCancelsSafely()
{
  StubHttpServer stub;
  QVERIFY(stub.start());
  stub.routes.insert(QStringLiteral("GET /api/version"),
                     StubHttpServer::Response{200,
                                              QByteArray("{\"api\":\"0.1\",\"text\":\"OctoPrint 1.9\"}")});
  stub.silentPaths.push_back(QStringLiteral("/api/files/local"));

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString source = tempDir.filePath(QStringLiteral("queued.gcode"));
  {
    QFile f(source);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("G1 X10\n");
  }

  QNetworkAccessManager nam;
  PrintHostUploadQueue queue;
  queue.setNetworkAccessManager(&nam);
  QSignalSpy failedSpy(&queue, &PrintHostUploadQueue::jobFailed);
  QSignalSpy cancelledSpy(&queue, &PrintHostUploadQueue::jobCancelled);

  // Case A: standalone sync failure leaves queue idle with no dangling handle.
  PrintHostJob syncFailJob;
  syncFailJob.hostType = PrintHostType::SimplyPrint;
  syncFailJob.config.apiKey = QString();
  syncFailJob.upload.sourcePath = source;
  syncFailJob.upload.uploadPath = QStringLiteral("job1.gcode");

  const int job1 = queue.enqueue(syncFailJob);
  QCOMPARE(failedSpy.count(), 1);
  QCOMPARE(failedSpy.first().first().toInt(), job1);
  QVERIFY(!queue.hasActiveJobs());

  // Case B: jobA (slow) is active while jobB (sync-fail) and jobC (slow) are
  // queued behind it. Cancelling jobA triggers startNext() -> jobB fails
  // synchronously inside upload() -> recursive startNext() starts jobC ->
  // jobB's upload() returns and must NOT overwrite jobC's active handle.
  PrintHostJob slowJob;
  slowJob.hostType = PrintHostType::OctoPrint;
  slowJob.config.url = stub.baseUrl();
  slowJob.config.apiKey = QStringLiteral("key");
  slowJob.upload.sourcePath = source;
  slowJob.upload.uploadPath = QStringLiteral("jobA.gcode");

  PrintHostJob slowJobC = slowJob;
  slowJobC.upload.uploadPath = QStringLiteral("jobC.gcode");

  const int jobA = queue.enqueue(slowJob);
  const int jobB = queue.enqueue(syncFailJob);
  const int jobC = queue.enqueue(slowJobC);

  QTRY_VERIFY_WITH_TIMEOUT(stub.requestPaths.count(QStringLiteral("/api/files/local")) >= 1, 5000);
  queue.cancel(jobA);
  QTRY_COMPARE_WITH_TIMEOUT(cancelledSpy.count(), 1, 5000);
  QCOMPARE(cancelledSpy.first().first().toInt(), jobA);
  QTRY_COMPARE_WITH_TIMEOUT(failedSpy.count(), 2, 5000);
  QCOMPARE(failedSpy.at(1).first().toInt(), jobB);

  // jobC must now be active and genuinely cancellable through m_activeHandle.
  QTRY_VERIFY_WITH_TIMEOUT(stub.requestPaths.count(QStringLiteral("/api/files/local")) >= 2, 5000);
  queue.cancel(jobC);
  QTRY_COMPARE_WITH_TIMEOUT(cancelledSpy.count(), 2, 5000);
  QCOMPARE(cancelledSpy.at(1).first().toInt(), jobC);
  QVERIFY(!queue.hasActiveJobs());
  stub.close();
}

void PrintHostServiceTests::digestAuthDoesNotLeakAcrossHostsOnSharedNam()
{
  // Host A: PrusaLink with Digest auth enabled.
  PrefixHttpServer hostA;
  hostA.digestAuth = true;
  hostA.routes.insert(QStringLiteral("GET /api/version"),
                      {200, QByteArray("{\"api\":\"0.1\",\"text\":\"PrusaLink 0.7\"}")});
  QVERIFY(hostA.start());

  // Host B: Unrelated host returning 401 Digest challenge; records any
  // Authorization header received.
  QTcpServer hostB;
  QVERIFY(hostB.listen(QHostAddress::LocalHost));
  QList<QByteArray> hostBHeads;
  QObject::connect(&hostB, &QTcpServer::newConnection, &hostB, [&]() {
    QTcpSocket *socket = hostB.nextPendingConnection();
    QObject::connect(socket, &QTcpSocket::readyRead, socket,
                     [socket, &hostBHeads, buf = QByteArray{}]() mutable {
                       buf += socket->readAll();
                       const int end = buf.indexOf("\r\n\r\n");
                       if (end < 0)
                         return;
                       hostBHeads.push_back(buf.left(end + 4));
                       buf.clear();
                       socket->write(
                           "HTTP/1.1 401 Unauthorized\r\n"
                           "WWW-Authenticate: Digest realm=\"other-host\", qop=\"auth\", "
                           "nonce=\"deadbeef\", opaque=\"cafebabe\"\r\n"
                           "Content-Length: 0\r\n"
                           "Connection: close\r\n\r\n");
                       socket->disconnectFromHost();
                     });
    QObject::connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
  });

  QNetworkAccessManager sharedNam;
  OWzx::PrintHostConfig config;
  config.url = hostA.baseUrl();
  config.user = QStringLiteral("maker");
  config.password = QStringLiteral("top-secret-pw");
  PrusaLinkHostClient client(config);

  QEventLoop testLoop;
  PrintHostTestOutcome outcome;
  QTimer::singleShot(5000, &testLoop, &QEventLoop::quit);
  client.test(&sharedNam, [&](const PrintHostTestOutcome &o) {
    outcome = o;
    testLoop.quit();
  });
  testLoop.exec();
  QVERIFY2(outcome.ok, qPrintable(outcome.message));
  QCoreApplication::processEvents();

  // Now send a plain GET on the SAME shared NAM to Host B.
  QNetworkRequest reqB(QUrl(QStringLiteral("http://127.0.0.1:%1/probe").arg(hostB.serverPort())));
  QNetworkReply *replyB = sharedNam.get(reqB);
  QEventLoop loopB;
  QTimer::singleShot(5000, &loopB, &QEventLoop::quit);
  QObject::connect(replyB, &QNetworkReply::finished, &loopB, &QEventLoop::quit);
  loopB.exec();
  replyB->deleteLater();

  QVERIFY(!hostBHeads.isEmpty());
  for (const QByteArray &head : hostBHeads) {
    QVERIFY2(!head.toLower().contains("authorization:"),
             "Host A digest credentials must not leak to Host B on shared NAM");
  }
}

QTEST_MAIN(PrintHostServiceTests)
#include "PrintHostServiceTests.moc"

