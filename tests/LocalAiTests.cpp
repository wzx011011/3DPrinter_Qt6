#include <QtTest>
#include <QtConcurrent>
#include <QTcpServer>
#include <QTcpSocket>
#include "IsolatedTestProfile.h"
#include "core/services/VibeReconstruction.h"
#include "core/ai/AppToolRegistry.h"
#include "core/ai/LocalAiStore.h"
#include "core/ai/NativeAiAgentRuntime.h"
#include "core/ai/OllamaAdapter.h"
#include "core/viewmodels/LocalAiViewModel.h"
#include "core/viewmodels/SettingsViewModel.h"

using namespace OWzx;

class LocalAiTests : public QObject {
  Q_OBJECT
private slots:
  void initTestCase() {
    static QTemporaryDir profile;
    QVERIFY(installIsolatedTestProfile(profile));
  }
  void preferences();
  void sharedModel();
  void localRequests();
  void localTools();
  void engineConsent();
  void cancelEngineVerification();
  void structuredOutput();
  void ranges_data();
  void ranges();
  void catalog();
  void transfer();
};

namespace {
// Tiny loopback registry with controlled responses and resumable byte ranges.
class TestServer : public QTcpServer {
public:
  QByteArray request;
  QByteArray response;
  bool delay = false;

  TestServer()
  {
    connect(this, &QTcpServer::newConnection, this, [this] {
      while (auto *client = nextPendingConnection()) {
        connect(client, &QTcpSocket::disconnected, client, &QObject::deleteLater);
        connect(client, &QTcpSocket::readyRead, client, [this, client, data = QByteArray{}]() mutable {
          data += client->readAll();
          if (!data.contains("\r\n\r\n")) return;
          request = data;
          if (!delay) {
            client->write(response);
            client->disconnectFromHost();
          }
        });
      }
    });
  }

  void tags(const QJsonObject &model)
  {
    const auto data = QJsonDocument(QJsonObject{{"models", QJsonArray{model}}}).toJson();
    response = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Length: " +
               QByteArray::number(data.size()) + "\r\n\r\n" + data;
  }
};
} // namespace

void LocalAiTests::ranges_data()
{
  QTest::addColumn<QByteArray>("range");
  QTest::addColumn<QByteArray>("payload");
  QTest::addColumn<bool>("cancel");
  QTest::addColumn<bool>("success");
  QTest::newRow("resume") << QByteArray("3-7/8") << QByteArray("defgh") << false << true;
  QTest::newRow("wrong-offset") << QByteArray("2-6/8") << QByteArray("defgh") << false << false;
  QTest::newRow("bad-hash") << QByteArray("3-7/8") << QByteArray("defgi") << false << false;
  QTest::newRow("cancel") << QByteArray("3-7/8") << QByteArray("defgh") << true << false;
}

void LocalAiTests::ranges()
{
  QFETCH(QByteArray, range);
  QFETCH(QByteArray, payload);
  QFETCH(bool, cancel);
  QFETCH(bool, success);
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  TestServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.response = "HTTP/1.1 206 Partial Content\r\nConnection: close\r\nContent-Range: bytes "
      + range + "\r\nContent-Length: 5\r\n\r\n" + payload;
  server.delay = cancel;
  const auto hash = QCryptographicHash::hash("abcdefgh", QCryptographicHash::Sha256).toHex();
  LocalAi::Model model{"7b", "{\"config\":{\"digest\":\"sha256:" + hash + "\",\"size\":8},\"layers\":[]}"};
  LocalAi::Paths paths{dir.path(), QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort())), "provided"};
  const auto folder = LocalAi::modelPath(paths.root, model);
  QVERIFY(QDir().mkpath(folder + "/blobs"));
  const auto target = folder + "/blobs/sha256-" + QString::fromLatin1(hash);
  QFile partial(target + ".part");
  QVERIFY(partial.open(QIODevice::WriteOnly));
  QCOMPARE(partial.write("abc"), 3);
  partial.close();
  auto job = QtConcurrent::run(&LocalAi::install, paths, model);
  auto cleanup = qScopeGuard([&] { job.cancel(); job.waitForFinished(); });
  QTRY_VERIFY(server.request.contains("GET /v2/library/qwen2.5-coder/blobs/sha256:" + hash));
  QVERIFY(server.request.toLower().contains("range: bytes=3-7"));
  if (cancel) job.cancel();
  QTRY_VERIFY(job.isFinished());
  QCOMPARE(job.isCanceled(), cancel);
  if (!cancel) QCOMPARE(job.result().isEmpty(), success);
  QCOMPARE(LocalAi::installed(paths.root, model), success);
  QCOMPARE(QFileInfo::exists(target), success);
  if (cancel || range != "3-7/8") {
    QVERIFY(partial.open(QIODevice::ReadOnly));
    QCOMPARE(partial.readAll(), "abc");
  } else {
    QVERIFY(!partial.exists());
  }
}

void LocalAiTests::sharedModel()
{
  QTemporaryDir dir;
  TestServer server;
  QVERIFY(dir.isValid() && server.listen(QHostAddress::LocalHost, 0));
  LocalAiViewModel vm({}, nullptr, dir.path(), server.serverPort());
  const auto qwen = LocalAi::catalog().first();
  QJsonObject row{{"name", qwen.name()}, {"digest", qwen.digest()}};
  server.tags(row);
  vm.select(qwen.name());
  QTRY_VERIFY(vm.ready());
  QVERIFY(server.request.startsWith("GET /api/tags "));
  QVERIFY(!vm.canRemove() && !vm.canDownload());
  QCOMPARE(vm.endpoint(), QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
  row.insert("remote_host", "remote.invalid");
  server.tags(row);
  vm.refresh();
  QTRY_VERIFY(!vm.busy());
  QVERIFY(!vm.ready() && vm.canDownload());
  row.remove("remote_host");
  row.insert("digest", "wrong");
  server.tags(row);
  vm.refresh();
  QTRY_VERIFY(!vm.busy());
  QVERIFY(!vm.ready() && vm.canDownload());
  server.delay = true;
  server.request.clear();
  vm.refresh();
  QTRY_VERIFY(!server.request.isEmpty());
  vm.select({});
  QVERIFY(!vm.busy() && !vm.ready() && !vm.canDownload());
  QVERIFY(QDir(dir.path()).isEmpty());
}

void LocalAiTests::localRequests()
{
  NativeAiAgentRuntime runtime(nullptr);
  NativeAiAgentRuntime::Config config;
  config.model = LocalAi::catalog().first().name();
  config.apiKey = "test-cloud-key";
  config.localOllama = true;
  for (const auto &invalid : {"https://example.org", "http://127.0.0.1:10/v1", "http://127.0.0.1:7?x=y"}) {
    config.baseUrl = invalid;
    runtime.configure(config);
    QVERIFY(!runtime.configured());
  }
  config.baseUrl = "http://127.0.0.1:12345";
  runtime.configure(config);
  QVERIFY(runtime.start());
  QVERIFY(!runtime.sendVisualMessage("image", {{"label", "data"}}));
  QSignalSpy answer(&runtime, &NativeAiAgentRuntime::assistantTextChanged);
  QSignalSpy tool(&runtime, &NativeAiAgentRuntime::toolUseFinished);
  QByteArray sent;
  QUrl target;
  bool aborted = false;
  NativeAiAgentRuntime::FinishedCallback finish;
  NativeAiAgentRuntime::ChunkCallback chunk;
  runtime.setRequestSenderForTest([&](auto url, auto headers, auto body, auto onChunk, auto onFinished) {
    target = url;
    sent = body;
    for (const auto &kv : headers) sent += kv.first + kv.second;
    chunk = std::move(onChunk);
    finish = std::move(onFinished);
    return [&] { aborted = true; };
  });
  QVERIFY(runtime.sendMessage("PLA"));
  QCOMPARE(target.toString(), QStringLiteral("http://127.0.0.1:12345/api/chat"));
  QVERIFY(!sent.contains("test-cloud-key") && !sent.contains("Authorization"));
  QVERIFY(!sent.contains("tools") && sent.contains("PLA"));
  chunk(R"({"done":true,"message":{"content":"hello","tool_calls":[{"name":"delete_plate"}]}})");
  finish(200, {});
  QVERIFY(!runtime.busy());
  QCOMPARE(answer.last().first().toString(), QStringLiteral("hello"));
  QVERIFY(tool.isEmpty());
  const auto count = answer.size();
  QVERIFY(runtime.sendMessage("pending"));
  config.localOllama = false;
  config.baseUrl = "https://example.org";
  runtime.configure(config);
  QVERIFY(aborted && !runtime.busy());
  chunk(R"({"done":true,"message":{"content":"late"}})");
  finish(200, {});
  QCOMPARE(answer.size(), count);
}

void LocalAiTests::localTools()
{
  struct Host : AppToolUiProvider {
    bool switchPage(int) override { return false; }
    bool toggleSidebar() override { return false; }
    int currentPage() const override { return 0; }
    bool openVibeEditor(const QString &mode, const QString &text) override {
      opened = mode;
      description = text;
      return true;
    }
    QString opened, description;
  } host;
  AppToolRegistry tools(nullptr, nullptr, nullptr, nullptr, &host);
  NativeAiAgentRuntime runtime(&tools);
  NativeAiAgentRuntime::Config cfg;
  cfg.model = LocalAi::catalog().last().name();
  cfg.localOllama = true;
  cfg.baseUrl = "http://127.0.0.1:12432";
  runtime.configure(cfg);
  QVERIFY(runtime.start());
  QSignalSpy permissions(&runtime, &NativeAiAgentRuntime::permissionRequested);
  QSignalSpy completed(&runtime, &NativeAiAgentRuntime::toolUseFinished);
  const auto live = qEnvironmentVariable("OWZX_LOCAL_AI_AGENT_TEST");
  if (!live.isEmpty()) {
    cfg.baseUrl = live;
    runtime.configure(cfg);
    QVERIFY(runtime.start());
    QVERIFY(runtime.sendMessage("Open Vibe 3D to change the arm pose of the selected STL."));
    QTRY_VERIFY_WITH_TIMEOUT(!permissions.isEmpty() || !runtime.busy(), 180000);
    QVERIFY(!permissions.isEmpty());
    QCOMPARE(permissions.first()[1].toString(), "open_vibe_editor");
    runtime.answerPermission(permissions.first()[0].toInt(), true);
    QCOMPARE(host.opened, "pose");
    QCOMPARE(host.description, "Open Vibe 3D to change the arm pose of the selected STL.");
    return;
  }
  QJsonObject payload;
  NativeAiAgentRuntime::FinishedCallback finish;
  NativeAiAgentRuntime::ChunkCallback chunk;
  runtime.setRequestSenderForTest([&](auto, auto, auto body, auto data, auto done) {
    payload = QJsonDocument::fromJson(body).object();
    chunk = std::move(data);
    finish = std::move(done);
    return [] {};
  });
  auto reply = [&](const QString &text) {
    auto done = std::move(finish);
    chunk(QJsonDocument(QJsonObject{{"done",true},{"message",QJsonObject{{"content",text}}}}).toJson());
    done(200,{});
  };
  for (bool allow : {false,true}) {
    QVERIFY(runtime.sendMessage("raise arm"));
    const auto choices = payload["format"].toObject()["properties"].toObject()["action"].toObject()["enum"].toArray();
    for (const auto &tool : tools.tools()) QVERIFY(choices.contains(tool.name));
    reply(R"({"action":"open_vibe_editor","reply":""})");
    QVERIFY(payload["format"].toObject()["properties"].toObject().contains("mode"));
    QVERIFY(!payload["format"].toObject()["properties"].toObject().contains("prompt"));
    reply(R"({"mode":"pose"})");
    QCOMPARE(permissions.size(), 1);
    QVERIFY(host.opened.isEmpty());
    runtime.answerPermission(permissions.takeFirst()[0].toInt(), allow);
    QCOMPARE(completed.takeFirst()[1].toBool(), allow);
    QVERIFY(!runtime.busy());
  }
  QCOMPARE(host.opened, "pose");
  QCOMPARE(host.description, "raise arm");
  QVERIFY(runtime.sendMessage("help"));
  reply(R"({"action":"answer","reply":"hello"})");
  QVERIFY(!runtime.busy());
  QVERIFY(runtime.sendMessage("bad args"));
  reply(R"({"action":"open_vibe_editor","reply":""})");
  reply(R"({"mode":"unknown","prompt":"bad","approved":true})");
  QVERIFY(!runtime.busy());
  QVERIFY(permissions.isEmpty());
  QVERIFY(completed.isEmpty());
}

void LocalAiTests::engineConsent()
{
  QTemporaryDir dir;
  LocalAiViewModel local({}, nullptr, dir.path());
  if (!local.engineInstallSupported()) return;
  int calls = 0;
  QString error;
  local.ensureEngine("build123d", [&](QString result) { ++calls; error = result; });
  QTRY_COMPARE(local.pendingEngine(), "build123d");
  QCOMPARE(calls, 0);
  QVERIFY(!local.installingEngine());
  local.answerEngine(false);
  local.answerEngine(true);
  QCOMPARE(calls, 1);
  QVERIFY(!error.isEmpty());
  QVERIFY(local.pendingEngine().isEmpty());
  QVERIFY(QDir(dir.path()).isEmpty());
}

void LocalAiTests::cancelEngineVerification()
{
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  // No network or package installation. Use the production asynchronous
  // completion and sandbox probe with an intentionally missing runner.
  LocalAiViewModel local({}, nullptr, dir.path(), 0,
                         [](LocalAi::Job &job, const QString &) { job.addResult(QString()); });
  if (!local.engineInstallSupported()) return;
  QStringList results;
  local.ensureEngine("build123d", [&](const QString &error) { results.append(error); });
  QTRY_COMPARE(local.pendingEngine(), "build123d");
  bool canceledDuringProbe = false;
  connect(&local, &LocalAiViewModel::cadChanged, &local, [&] {
    if (!local.installingEngine() || !local.checkingCad()) return;
    const bool cancellable = local.busy() && local.canCancel();
    local.answerEngine(false);
    canceledDuringProbe = cancellable && !local.installingEngine() && results.size() == 1;
  });
  local.answerEngine(true);
  QTRY_COMPARE(results.size(), 1);
  QTRY_VERIFY(!local.checkingCad());
  QVERIFY(canceledDuringProbe);
  QCOMPARE(results.size(), 1);
  QCOMPARE(results.first(), LocalAiViewModel::tr("操作已取消"));
  QVERIFY(local.pendingEngine().isEmpty());
  QVERIFY(!local.busy());
}

void LocalAiTests::structuredOutput()
{
  const auto parse = [](QJsonObject args, bool done = true) {
    const auto text = QString::fromUtf8(QJsonDocument(args).toJson());
    const auto json = QJsonDocument(QJsonObject{{"done", done}, {"message", QJsonObject{{"content", text}}}});
    return OllamaAdapter::parse(json.toJson(), true);
  };
  QJsonObject args{{"name", "Box"}, {"script", "RESULT = Box(2,2,2)"}};
  const auto ok = parse(args);
  QVERIFY(!ok.hasError);
  QCOMPARE(ok.toolCalls.size(), 1);
  QCOMPARE(ok.toolCalls.first().name, QStringLiteral("cad_build_parametric"));
  QVERIFY(parse(args, false).hasError);
  args.insert("tool", "send_print");
  QVERIFY(parse(args).hasError && parse(args).toolCalls.isEmpty());
  QVERIFY(parse({{"name", "bad"}}).hasError);
}

void LocalAiTests::preferences()
{
  SettingsViewModel settings;
  QVERIFY(!settings.aiEnabled() && !settings.aiLocal());
  settings.setAiBaseUrl("https://example.org/v1");
  settings.setAiModel("cloud-model");
  settings.setAiApiKey("test-key");
  settings.setAiLocal(true);
  const auto chosen = LocalAi::catalog().last().name();
  settings.setAiLocalModel(chosen);
  settings.applyPreferences();
  SettingsViewModel restored;
  QVERIFY(restored.aiLocal());
  QCOMPARE(restored.aiLocalModel(), chosen);
  restored.setAiLocalModel("../other");
  QCOMPARE(restored.aiLocalModel(), chosen);
  restored.setAiLocal(false);
  QCOMPARE(restored.aiModel(), QStringLiteral("cloud-model"));
  QCOMPARE(restored.aiApiKey(), QStringLiteral("test-key"));
  restored.setAiBaseUrl("https://other.example.org/v1");
  QVERIFY(restored.aiApiKey().isEmpty());
  restored.cancelPreferences();
  QVERIFY(restored.aiLocal());
  QCOMPARE(restored.aiApiKey(), QStringLiteral("test-key"));
}

void LocalAiTests::catalog()
{
  QVERIFY(!LocalAi::find("unknown").valid());
  QCOMPARE(LocalAi::catalog().size(), 2);
  const auto qwen = LocalAi::find("qwen2.5-coder:7b");
  QCOMPARE(qwen.digest(), "dae161e27b0e90dd1856c8bb3209201fd6736d8eb66298e75ed87571486f4364");
  QVERIFY(qwen.bytes() > 4683074048LL);
}

void LocalAiTests::transfer()
{
  // The optional live exercise is deliberately opt-in, with its own private store.
  const auto live = qEnvironmentVariable("OWZX_LOCAL_AI_TEST_DIR");
  if (!live.isEmpty()) {
    QVERIFY(QDir::isAbsolutePath(live));
    if (qEnvironmentVariableIsSet("OWZX_LOCAL_AI_TEST_ENGINES")) {
      auto js = QtConcurrent::run(&LocalAi::installThree, live);
      QTRY_VERIFY_WITH_TIMEOUT(js.isFinished(), 300000);
      QVERIFY2(js.result().isEmpty(), qPrintable(js.result()));
      QVERIFY(QFileInfo(LocalAi::managedNode(live)).isExecutable());
      auto image = QtConcurrent::run(&LocalAi::installReconstruction, live, reconstructionScripts());
      QTRY_VERIFY_WITH_TIMEOUT(image.isFinished(), 1800000);
      QVERIFY2(image.result().isEmpty(), qPrintable(image.result()));
      QVERIFY(QFileInfo(live + "/triposr/venv/bin/python").isExecutable());
      QCOMPARE(QFileInfo(live + "/triposr/runtime/tripo/model.ckpt").size(), 1677246742);
      return;
    }
    const auto model = LocalAi::find(qEnvironmentVariable("OWZX_LOCAL_AI_TEST_MODEL", "qwen2.5-coder:1.5b"));
    QVERIFY(model.valid());
    if (qEnvironmentVariableIsSet("OWZX_LOCAL_AI_TEST_CAD")) {
      auto cad = QtConcurrent::run(&LocalAi::installCad, live);
      QTRY_VERIFY_WITH_TIMEOUT(cad.isFinished(), 900000);
      QVERIFY2(cad.result().isEmpty(), qPrintable(cad.result()));
      QVERIFY(QFileInfo(LocalAi::managedPython(live)).isExecutable());
    }
    LocalAi::Paths paths{live};
    if (!qEnvironmentVariableIsSet("OWZX_LOCAL_AI_TEST_RUNTIME"))
      paths.ollama = LocalAi::executable(live);
    auto install = QtConcurrent::run(&LocalAi::install, paths, model);
    QFutureWatcher<QString> watcher;
    connect(&watcher, &QFutureWatcherBase::progressValueChanged, this,
            [&watcher](int p) { if (p % 25 == 0) qInfo() << p << watcher.progressText(); });
    watcher.setFuture(install);
    QTRY_VERIFY_WITH_TIMEOUT(install.isFinished(), 1200000);
    QVERIFY2(install.result().isEmpty(), qPrintable(install.result()));
    QVERIFY(LocalAi::installed(live, model));
    return;
  }

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const auto model = LocalAi::catalog().first();
  const auto folder = LocalAi::modelPath(dir.path(), model);
  QVERIFY(!LocalAi::installed(dir.path(), model));
  QVERIFY(QDir().mkpath(folder));
  QFile partial(folder + "/unfinished.part");
  QVERIFY(partial.open(QIODevice::WriteOnly));
  partial.close();
  const auto other = LocalAi::modelPath(dir.path(), LocalAi::catalog().last());
  QVERIFY(QDir().mkpath(other));
  const LocalAi::Model invalid{"7b/../models-1.5b", {}};
  QVERIFY(!QtConcurrent::run(&LocalAi::remove, dir.path(), invalid).result().isEmpty());
  auto removed = QtConcurrent::run(&LocalAi::remove, dir.path(), model);
  QVERIFY(removed.result().isEmpty());
  QVERIFY(!QFileInfo::exists(folder));
  QVERIFY(QDir(other).exists());
#ifdef Q_OS_UNIX
  QVERIFY(QFile::link(other, folder));
  QVERIFY(!QtConcurrent::run(&LocalAi::remove, dir.path(), model).result().isEmpty());
  QVERIFY(QDir(other).exists());
#endif
}
QTEST_GUILESS_MAIN(LocalAiTests)
#include "LocalAiTests.moc"
