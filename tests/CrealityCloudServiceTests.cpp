#include "core/services/CloudHttpClient.h"
#include "core/services/CloudServiceMock.h"
#include "core/services/CrealityAuthService.h"
#include "core/services/CrealityCloudService.h"
#include "core/services/LanDeviceProbe.h"
#include "core/services/ModelDownloadService.h"
#include "core/services/ModelLibraryBridge.h"

#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QSettings>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QtTest>

#include <type_traits>

/// Loopback OAuth token-endpoint stub: answers one POST
/// /api/cxy/account/v2/oauthLogin with a canned envelope (upstream
/// HttpServer.cpp:930-941 shape: result.token / result.user_info.nickName /
/// result.userId). Records the received body for request-shape assertions.
class OAuthTokenStub : public QObject
{
  Q_OBJECT
public:
  QByteArray lastBody;
  bool failMode = false;

  bool start()
  {
    if (!server_.listen(QHostAddress::LocalHost))
      return false;
    connect(&server_, &QTcpServer::newConnection, this, [this]() {
      QTcpSocket *socket = server_.nextPendingConnection();
      connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer = QByteArray{}]() mutable {
        buffer += socket->readAll();
        const int splitPos = buffer.indexOf("\r\n\r\n");
        if (splitPos == -1)
          return;
        // Extract the request body via Content-Length.
        const QByteArray head = buffer.left(splitPos + 4);
        int contentLength = 0;
        for (const QByteArray &line : head.split('\n')) {
          if (line.toLower().startsWith("content-length:"))
            contentLength = line.mid(15).trimmed().toInt();
        }
        const QByteArray body = buffer.mid(splitPos + 4);
        if (body.size() < contentLength)
          return; // wait for the rest
        lastBody = body;
        const char *payload = failMode
                                  ? "{\"code\":401,\"message\":\"bad code\"}"
                                  : "{\"code\":0,\"result\":{\"token\":\"tok-123\","
                                    "\"user_info\":{\"nickName\":\"创想用户\",\"avatar\":"
                                    "\"http://x/a.png\"},\"userId\":\"u-42\"}}";
        const QByteArray response = QByteArray("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: ")
                                    + QByteArray::number(static_cast<qlonglong>(qstrlen(payload)))
                                    + "\r\nConnection: close\r\n\r\n" + payload;
        emit replying();
        socket->write(response);
        socket->disconnectFromHost();
        buffer.clear();
      });
      connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
    });
    return true;
  }
  int port() const { return server_.serverPort(); }

signals:
  void replying();

private:
  QTcpServer server_;
};

class CrealityCloudServiceTests : public QObject
{
  Q_OBJECT

  QTemporaryDir settingsDir_;

  /// Redirect QSettings into the temp dir BEFORE any service touches
  /// QSettings() (identity persistence must never pollute the developer's
  /// real ~/.config/OWzx store from a test run).
  void isolateSettings()
  {
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settingsDir_.path());
    QCoreApplication::setOrganizationName(QStringLiteral("OWzx"));
    QCoreApplication::setApplicationName(QStringLiteral("CrealityCloudServiceTests"));
  }

private slots:
  void initTestCase()
  {
    QVERIFY(settingsDir_.isValid());
    isolateSettings();
  }

  /// Runs before EVERY test function: drop any identity a previous test
  /// persisted, so restoreIdentity() always starts from a clean store.
  void init()
  {
    QSettings s;
    s.remove(QStringLiteral("Cloud/Creality"));
    s.sync();
  }

  // ── X1 seam: the real backend satisfies the narrow interface ─────────
  void seamInterfaceContract()
  {
    static_assert(std::is_base_of_v<ICloudDataPlane, CrealityCloudService>,
                  "CrealityCloudService must implement the X1 ICloudDataPlane seam");
    static_assert(std::is_base_of_v<ICloudDataPlane, CloudServiceMock>,
                  "CloudServiceMock must implement the X1 ICloudDataPlane seam");
  }

  // OAuthCallbackServer captures the code and bounces 302 using ephemeral port.
  void callbackServerCapturesCode()
  {
    OAuthCallbackServer server;
    QSignalSpy codeSpy(&server, &OAuthCallbackServer::codeReceived);
    QVERIFY(server.start(0));
    QVERIFY(server.listening());
    const quint16 port = server.serverPort();
    QVERIFY(port > 0);

    QTcpSocket socket;
    QEventLoop loop;
    QTimer::singleShot(3000, &loop, &QEventLoop::quit);
    QObject::connect(&server, &OAuthCallbackServer::codeReceived, &loop, &QEventLoop::quit);
    QObject::connect(&server, &OAuthCallbackServer::errorOccurred, &loop, &QEventLoop::quit);
    socket.connectToHost(QHostAddress::LocalHost, port);
    QVERIFY(socket.waitForConnected(2000));
    socket.write(QByteArray("GET /login?code=abc123&result_url=https%3A%2F%2Fx HTTP/1.1\r\n"
                            "Host: localhost:")
                 + QByteArray::number(port) + "\r\n\r\n");
    loop.exec();
    // The 302 is written before codeReceived is emitted but arrives
    // asynchronously -- wait for it with a bounded readyRead loop.
    QEventLoop respLoop;
    QTimer::singleShot(2000, &respLoop, &QEventLoop::quit);
    QObject::connect(&socket, &QTcpSocket::readyRead, &respLoop, &QEventLoop::quit);
    QObject::connect(&socket, &QTcpSocket::disconnected, &respLoop, &QEventLoop::quit);
    while (socket.bytesAvailable() == 0
           && socket.state() == QAbstractSocket::ConnectedState)
        respLoop.exec();
    const QByteArray response = socket.readAll();

    QCOMPARE(codeSpy.count(), 1);
    QCOMPARE(codeSpy.first().first().toString(), QStringLiteral("abc123"));
    QVERIFY(response.startsWith("HTTP/1.1 302"));
    QVERIFY(response.contains("Location: "));
    server.stop();
    QVERIFY(!server.listening());
  }

  void callbackServerHandlesSplitRequestAndIsSingleUse()
  {
    // C12 (review 2026-11-03): a request line split across TCP segments must
    // still yield the code, and the listener stops after the first code so a
    // second (forged) /login?code= finds nobody listening.
    OAuthCallbackServer server;
    QSignalSpy codeSpy(&server, &OAuthCallbackServer::codeReceived);
    QVERIFY(server.start(0));
    const quint16 port = server.serverPort();
    QVERIFY(port > 0);

    QTcpSocket socket;
    QEventLoop loop;
    QTimer::singleShot(3000, &loop, &QEventLoop::quit);
    QObject::connect(&server, &OAuthCallbackServer::codeReceived, &loop, &QEventLoop::quit);
    QObject::connect(&server, &OAuthCallbackServer::errorOccurred, &loop, &QEventLoop::quit);
    socket.connectToHost(QHostAddress::LocalHost, port);
    QVERIFY(socket.waitForConnected(2000));
    socket.write("GET /login?co");
    socket.flush();
    QTest::qWait(150);
    socket.write("de=split42 HTTP/1.1\r\nHost: localhost\r\n\r\n");
    loop.exec();
    QCOMPARE(codeSpy.count(), 1);
    QCOMPARE(codeSpy.first().first().toString(), QStringLiteral("split42"));
    QVERIFY(!server.listening());

    QTcpSocket second;
    second.connectToHost(QHostAddress::LocalHost, port);
    second.waitForConnected(500);
    if (second.state() == QAbstractSocket::ConnectedState) {
        second.write("GET /login?code=second42 HTTP/1.1\r\nHost: localhost\r\n\r\n");
        QTest::qWait(200);
        second.disconnectFromHost();
    }
    QCOMPARE(codeSpy.count(), 1);
    QCOMPARE(server.listening(), false);
  }

  void callbackServerRejectsNonLoginPath()
  {
    OAuthCallbackServer server;
    QSignalSpy codeSpy(&server, &OAuthCallbackServer::codeReceived);
    QVERIFY(server.start(0));
    const quint16 port = server.serverPort();
    QVERIFY(port > 0);

    QTcpSocket socket;
    QEventLoop loop;
    QTimer::singleShot(1500, &loop, &QEventLoop::quit);
    QObject::connect(&socket, &QTcpSocket::readyRead, &loop, &QEventLoop::quit);
    socket.connectToHost(QHostAddress::LocalHost, port);
    QVERIFY(socket.waitForConnected(2000));
    socket.write("GET /other HTTP/1.1\r\nHost: localhost\r\n\r\n");
    loop.exec();
    QVERIFY(socket.readAll().startsWith("HTTP/1.1 404"));
    QCOMPARE(codeSpy.count(), 0);
    server.stop();
  }

  // ── Full OAuth exchange against the loopback token stub ──────────────
  void cancelDuringExchangeAndRetry()
  {
    OAuthTokenStub stub;
    QVERIFY(stub.start());
    CrealityAuthService auth;
    auth.setCallbackPortOverride(15898);
    auth.setTokenUrlOverride(QStringLiteral("http://127.0.0.1:%1/token").arg(stub.port()));
    QSignalSpy success(&auth, &CrealityAuthService::loginSucceeded);
    QSignalSpy failures(&auth, &CrealityAuthService::loginFailed);
    auto *manager = auth.findChild<QNetworkAccessManager *>();
    QVERIFY(manager);
    QSignalSpy responses(manager, &QNetworkAccessManager::finished);
    connect(&stub, &OAuthTokenStub::replying, &auth, [&] {
      auth.cancelLogin();
      auth.beginLogin();
    }, Qt::SingleShotConnection);
    auth.beginLogin();
    for (int attempt = 1; attempt <= 2; ++attempt) {
      QVERIFY(auth.loginInProgress());
      QTcpSocket socket;
      socket.connectToHost(QHostAddress::LocalHost, 15898);
      QVERIFY(socket.waitForConnected(2000));
      socket.write("GET /login?code=good-code HTTP/1.1\r\nHost: localhost\r\n\r\n");
      QTRY_COMPARE_WITH_TIMEOUT(responses.size(), attempt, 2000);
      QCOMPARE(auth.loggedIn(), attempt == 2);
      QCOMPARE(CrealityAuthService().loggedIn(), attempt == 2);
      QCOMPARE(success.size(), attempt - 1);
      QVERIFY(failures.isEmpty());
    }
  }

  void authServiceExchangeSucceeds()
  {
    OAuthTokenStub stub;
    QVERIFY(stub.start());

    CrealityAuthService auth;
    auth.setCallbackPortOverride(15898);
    auth.setTokenUrlOverride(QStringLiteral("http://127.0.0.1:%1/api/cxy/account/v2/oauthLogin")
                                 .arg(stub.port()));
    QVERIFY(!auth.loggedIn());

    QSignalSpy successSpy(&auth, &CrealityAuthService::loginSucceeded);
    QSignalSpy identitySpy(&auth, &CrealityAuthService::identityChanged);
    QSignalSpy failedSpy(&auth, &CrealityAuthService::loginFailed);

    auth.beginLogin();
    QVERIFY(auth.loginInProgress());

    // Simulate the remote oauth page bouncing to our loopback listener.
    QTcpSocket socket;
    QEventLoop loop;
    QTimer::singleShot(3000, &loop, &QEventLoop::quit);
    connect(&auth, &CrealityAuthService::loginSucceeded, &loop, &QEventLoop::quit);
    connect(&auth, &CrealityAuthService::loginFailed, &loop, &QEventLoop::quit);
    socket.connectToHost(QHostAddress::LocalHost, 15898);
    QVERIFY(socket.waitForConnected(2000));
    socket.write("GET /login?code=good-code HTTP/1.1\r\nHost: localhost:15898\r\n\r\n");
    loop.exec();

    QVERIFY(failedSpy.isEmpty());
    QCOMPARE(successSpy.count(), 1);
    QVERIFY(identitySpy.count() >= 1);
    QVERIFY(auth.loggedIn());
    QCOMPARE(auth.userName(), QStringLiteral("创想用户"));
    QCOMPARE(auth.userId(), QStringLiteral("u-42"));
    QCOMPARE(auth.token(), QStringLiteral("tok-123"));
    QVERIFY(!auth.loginInProgress()); // flow finished (server stopped)

    // Request shape sent to the token endpoint (upstream HttpServer.cpp:866+).
    const QJsonDocument sent = QJsonDocument::fromJson(stub.lastBody);
    QCOMPARE(sent.object().value("code").toString(), QStringLiteral("good-code"));
    QVERIFY(!sent.object().value("clientId").toString().isEmpty());
    QVERIFY(sent.object().value("redirecturi").toString()
                .contains(QStringLiteral("back_url=http://localhost:15898/login")));

    // Identity persisted for the next launch (isolated settings store).
    QSettings check;
    check.beginGroup(QStringLiteral("Cloud/Creality"));
    QCOMPARE(check.value(QStringLiteral("token")).toString(), QStringLiteral("tok-123"));
    check.endGroup();
  }

  void authServiceExchangeFailurePath()
  {
    OAuthTokenStub stub;
    stub.failMode = true;
    QVERIFY(stub.start());

    CrealityAuthService auth;
    auth.setCallbackPortOverride(15897);
    auth.setTokenUrlOverride(QStringLiteral("http://127.0.0.1:%1/api/cxy/account/v2/oauthLogin")
                                 .arg(stub.port()));

    QSignalSpy successSpy(&auth, &CrealityAuthService::loginSucceeded);
    QSignalSpy failedSpy(&auth, &CrealityAuthService::loginFailed);

    auth.beginLogin();
    QTcpSocket socket;
    QEventLoop loop;
    QTimer::singleShot(3000, &loop, &QEventLoop::quit);
    connect(&auth, &CrealityAuthService::loginSucceeded, &loop, &QEventLoop::quit);
    connect(&auth, &CrealityAuthService::loginFailed, &loop, &QEventLoop::quit);
    socket.connectToHost(QHostAddress::LocalHost, 15897);
    QVERIFY(socket.waitForConnected(2000));
    socket.write("GET /login?code=bad HTTP/1.1\r\nHost: localhost:15897\r\n\r\n");
    loop.exec();

    QCOMPARE(failedSpy.count(), 1);
    QCOMPARE(successSpy.count(), 0);
    QVERIFY(!auth.loggedIn());
  }

  void authServiceInvalidateAndRestore()
  {
    CrealityAuthService auth;
    auth.setCallbackPortOverride(15896);
    // Pre-seed identity through the real exchange path.
    {
      OAuthTokenStub stub;
      QVERIFY(stub.start());
      auth.setTokenUrlOverride(QStringLiteral("http://127.0.0.1:%1/oauthLogin").arg(stub.port()));
      auth.beginLogin();
      QTcpSocket socket;
      QEventLoop loop;
      QTimer::singleShot(3000, &loop, &QEventLoop::quit);
      connect(&auth, &CrealityAuthService::loginSucceeded, &loop, &QEventLoop::quit);
      connect(&auth, &CrealityAuthService::loginFailed, &loop, &QEventLoop::quit);
      socket.connectToHost(QHostAddress::LocalHost, 15896);
      QVERIFY(socket.waitForConnected(2000));
      socket.write("GET /login?code=k HTTP/1.1\r\nHost: localhost\r\n\r\n");
      loop.exec();
      QVERIFY(auth.loggedIn());
    }
    // Upstream code==4 path: token dropped, account facts kept.
    auth.invalidate();
    QVERIFY(!auth.loggedIn());
    QCOMPARE(auth.userName(), QStringLiteral("创想用户"));
    // A fresh instance restores the persisted (tokenless) identity.
    CrealityAuthService second;
    QVERIFY(!second.loggedIn());
    // logout clears everything.
    second.invalidate();
  }

  // ── CrealityCloudService honesty contract ────────────────────────────
  void cloudServiceHonesty()
  {
    CrealityAuthService auth;
    auth.setCallbackPortOverride(15895);
    CrealityCloudService service(&auth);

    // Account face before login.
    QVERIFY(!service.loggedIn());
    // Password login is not supported — fails with guidance, no fake success.
    QSignalSpy failedSpy(&service, &ICloudDataPlane::loginFailed);
    service.login(QStringLiteral("a@b.c"), QStringLiteral("pw"));
    QCOMPARE(failedSpy.count(), 1);

    // Device face honest-empty: no fabricated bound devices.
    QCOMPARE(service.boundDeviceCount(), 0);
    QVERIFY(service.boundDeviceAt(0).isEmpty());
    service.bindDevice(QStringLiteral("K1"), QStringLiteral("123456"));
    QCOMPARE(service.boundDeviceCount(), 0);

    // Sync face honest-idle.
    QVERIFY(!service.syncing());
    service.syncPresets();
    QVERIFY(!service.syncing());
  }

  void cloudServiceDelegatesAccountFace()
  {
    OAuthTokenStub stub;
    QVERIFY(stub.start());
    CrealityAuthService auth;
    auth.setCallbackPortOverride(15894);
    auth.setTokenUrlOverride(QStringLiteral("http://127.0.0.1:%1/oauthLogin").arg(stub.port()));
    CrealityCloudService service(&auth);

    QSignalSpy stateSpy(&service, &ICloudDataPlane::loginStateChanged);
    auth.beginLogin();
    QTcpSocket socket;
    QEventLoop loop;
    QTimer::singleShot(3000, &loop, &QEventLoop::quit);
    connect(&auth, &CrealityAuthService::loginSucceeded, &loop, &QEventLoop::quit);
    connect(&auth, &CrealityAuthService::loginFailed, &loop, &QEventLoop::quit);
    socket.connectToHost(QHostAddress::LocalHost, 15894);
    QVERIFY(socket.waitForConnected(2000));
    socket.write("GET /login?code=z HTTP/1.1\r\nHost: localhost\r\n\r\n");
    loop.exec();

    QVERIFY(service.loggedIn());
    QCOMPARE(service.userName(), QStringLiteral("创想用户"));
    QVERIFY(stateSpy.count() >= 1);

    service.logout();
    QVERIFY(!service.loggedIn());
  }

  void urlWhitelistRejectsBypassAndUnsafeSchemes()
  {
    CrealityAuthService auth;
    ModelDownloadService downloads;
    ModelLibraryBridge bridge(&auth, &downloads);

    // Trusted library URLs
    QVERIFY(bridge.isTrustedLibraryUrl(QUrl(QStringLiteral("https://cp.crealitycloud.cn/model"))));
    QVERIFY(bridge.isTrustedLibraryUrl(QUrl(QStringLiteral("https://www.crealitycloud.com/detail"))));
    QVERIFY(bridge.isTrustedLibraryUrl(QUrl(QStringLiteral("https://creality.com/login"))));
    QVERIFY(bridge.isTrustedLibraryUrl(QUrl(QStringLiteral("http://localhost:15888/login?code=1"))));
    QVERIFY(bridge.isTrustedLibraryUrl(QUrl(QStringLiteral("http://127.0.0.1:8080/test"))));

    // Domain suffix / query / fragment / userinfo / unsafe scheme bypasses
    QVERIFY(!bridge.isTrustedLibraryUrl(QUrl(QStringLiteral("https://evilcreality.com/"))));
    QVERIFY(!bridge.isTrustedLibraryUrl(QUrl(QStringLiteral("https://attacker-crealitycloud.cn/"))));
    QVERIFY(!bridge.isTrustedLibraryUrl(QUrl(QStringLiteral("https://evil.com?creality.com"))));
    QVERIFY(!bridge.isTrustedLibraryUrl(QUrl(QStringLiteral("https://evil.com#creality.com"))));
    QVERIFY(!bridge.isTrustedLibraryUrl(QUrl(QStringLiteral("https://evil.com@creality.com/"))));
    QVERIFY(!bridge.isTrustedLibraryUrl(QUrl(QStringLiteral("file:///etc/passwd"))));
    QVERIFY(!bridge.isTrustedLibraryUrl(QUrl(QStringLiteral("javascript:alert(1)"))));
    QVERIFY(!bridge.isTrustedLibraryUrl(QUrl(QStringLiteral("data:text/html,<script>alert(1)</script>"))));

    // External URL safety check (linkType 403)
    QVERIFY(bridge.isSafeExternalUrl(QUrl(QStringLiteral("https://example.com/help"))));
    QVERIFY(!bridge.isSafeExternalUrl(QUrl(QStringLiteral("file:///etc/passwd"))));
    QVERIFY(!bridge.isSafeExternalUrl(QUrl(QStringLiteral("javascript:alert(1)"))));

    // CrealityAuthService login and third-party OAuth domain boundaries
    QVERIFY(auth.isAllowedLoginUrl(QUrl(QStringLiteral("https://www.creality.com/login"))));
    QVERIFY(auth.isAllowedLoginUrl(QUrl(QStringLiteral("http://localhost:15888/login?code=abc"))));
    QVERIFY(!auth.isAllowedLoginUrl(QUrl(QStringLiteral("http://localhost:15888/other"))));
    QVERIFY(!auth.isAllowedLoginUrl(QUrl(QStringLiteral("https://evilcreality.com/login"))));
    QVERIFY(!auth.isAllowedLoginUrl(QUrl(QStringLiteral("https://evil.com?creality.com"))));
    QVERIFY(!auth.isAllowedLoginUrl(QUrl(QStringLiteral("javascript:alert(1)"))));

    QVERIFY(auth.isThirdPartyOAuthUrl(QUrl(QStringLiteral("https://accounts.google.com/o/oauth2/auth"))));
    QVERIFY(auth.isThirdPartyOAuthUrl(QUrl(QStringLiteral("https://open.weixin.qq.com/connect/qrconnect"))));
    QVERIFY(auth.isThirdPartyOAuthUrl(QUrl(QStringLiteral("https://appleid.apple.com/auth/authorize"))));
    QVERIFY(!auth.isThirdPartyOAuthUrl(QUrl(QStringLiteral("https://google.com.evil.com/"))));
    QVERIFY(!auth.isThirdPartyOAuthUrl(QUrl(QStringLiteral("https://weixin-phish.example/"))));
    QVERIFY(!auth.isThirdPartyOAuthUrl(QUrl(QStringLiteral("javascript:alert(1)"))));
  }

  void bridgeRejectsUnsafeExternalUrlAndPathTraversalImport()
  {
    QTemporaryDir outerDir;
    QVERIFY(outerDir.isValid());
    const QString rootPath = outerDir.filePath(QStringLiteral("downloads"));
    QVERIFY(QDir().mkpath(rootPath));

    const QString secretPath = outerDir.filePath(QStringLiteral("secret.3mf"));
    {
      QFile secret(secretPath);
      QVERIFY(secret.open(QIODevice::WriteOnly));
      secret.write("secret");
    }
    const QString validPath = rootPath + QStringLiteral("/ok.3mf");
    {
      QFile ok(validPath);
      QVERIFY(ok.open(QIODevice::WriteOnly));
      ok.write("ok");
    }

    CrealityAuthService auth;
    ModelDownloadService downloads;
    downloads.setDownloadRoot(rootPath);
    ModelLibraryBridge bridge(&auth, &downloads);

    QSignalSpy browserSpy(&bridge, &ModelLibraryBridge::openInSystemBrowser);
    QSignalSpy importProjectSpy(&bridge, &ModelLibraryBridge::importProjectRequested);
    QSignalSpy importModelsSpy(&bridge, &ModelLibraryBridge::importModelFilesRequested);

    // Unsafe linkType 403 URLs must be rejected before openInSystemBrowser.
    bridge.postMessage(QStringLiteral(
        "{\"action\":\"toNative\",\"message\":{\"linkType\":403,\"linkUrl\":{\"url\":\"file:///etc/passwd\"}}}"));
    bridge.postMessage(QStringLiteral(
        "{\"action\":\"toNative\",\"message\":{\"linkType\":403,\"linkUrl\":{\"url\":\"javascript:alert(1)\"}}}"));
    QCOMPARE(browserSpy.count(), 0);

    // Path traversal / outside-root 3mf_download_import must be rejected.
    const QString traversalPath = rootPath + QStringLiteral("/../secret.3mf");
    bridge.postMessage(QStringLiteral(
        "{\"action\":\"toNative\",\"message\":{\"command\":\"3mf_download_import\",\"path\":\"%1\"}}")
                           .arg(traversalPath));
    bridge.postMessage(QStringLiteral(
        "{\"action\":\"toNative\",\"message\":{\"command\":\"3mf_download_import\",\"path\":\"%1\"}}")
                           .arg(secretPath));
    QCOMPARE(importProjectSpy.count(), 0);

#ifndef Q_OS_WIN
    // Symlink inside downloadRoot pointing outside must be rejected.
    const QString escapingLink = rootPath + QStringLiteral("/escape.3mf");
    QVERIFY(QFile::link(secretPath, escapingLink));
    bridge.postMessage(QStringLiteral(
        "{\"action\":\"toNative\",\"message\":{\"command\":\"3mf_download_import\",\"path\":\"%1\"}}")
                           .arg(escapingLink));
    QCOMPARE(importProjectSpy.count(), 0);
#endif

    // Mixed valid + outside path in models_download_import must be rejected.
    bridge.postMessage(QStringLiteral(
        "{\"action\":\"toNative\",\"message\":{\"command\":\"models_download_import\",\"paths\":[\"%1\",\"%2\"]}}")
                           .arg(validPath, secretPath));
    QCOMPARE(importModelsSpy.count(), 0);

    // Legitimate file strictly inside downloadRoot is accepted.
    bridge.postMessage(QStringLiteral(
        "{\"action\":\"toNative\",\"message\":{\"command\":\"3mf_download_import\",\"path\":\"%1\"}}")
                           .arg(validPath));
    QCOMPARE(importProjectSpy.count(), 1);
    QCOMPARE(importProjectSpy.first().first().toString(), QFileInfo(validPath).canonicalFilePath());
  }

  void externalNamSurvivesLanProbeAndCloudHttpClientDestruction()
  {
    QPointer<QNetworkAccessManager> externalNam(new QNetworkAccessManager());
    {
      LanDeviceProbe probe(externalNam.data());
      CloudHttpClient client(externalNam.data());
      Q_UNUSED(probe);
      Q_UNUSED(client);
    }
    QCoreApplication::processEvents();
    QVERIFY2(!externalNam.isNull(),
             "External QNetworkAccessManager must not be deleted by LanDeviceProbe/CloudHttpClient");
    delete externalNam.data();
  }
};

QTEST_MAIN(CrealityCloudServiceTests)
#include "CrealityCloudServiceTests.moc"
