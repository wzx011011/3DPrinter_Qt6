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
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

#include <libslic3r/PrintConfig.hpp>

#include "core/services/PrintHost/PrintHostCapabilities.h"
#include "PrintHostStubServer.h"
#include "core/services/PrintHost/PrintHostClient.h"
#include "core/services/PrintHost/PrintHostUploadQueue.h"
#include "core/services/PrintHost/OctoPrintHostClient.h"
#include "core/services/PrintHost/RepetierHostClient.h"
#include "core/services/PrintHost/ObicoHostClient.h"
#include "core/services/PresetService.h"
#include "core/services/ProjectService.h"
#include "core/viewmodels/ConfigViewModel.h"

#include <QEventLoop>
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
  void repetierGetPrintersRosterAndErrors();
  void repetierUploadFormFields();
  void obicoGetPrintersRosterAndBearerAuth();
  void obicoUploadPrinterIdFromPort();
  void uploadQueueStatesAndRemoveSource();
  void applyPrintHostCaFileLoadsCertificate();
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
    // D1 batch B: exactly OctoPrint / Repetier / Obico have real clients;
    // the other 14 rows stay honest not-implemented rows.
    const bool shouldImplement = type == PrintHostType::OctoPrint
        || type == PrintHostType::Repetier || type == PrintHostType::Obico;
    QCOMPARE(caps.implemented, shouldImplement);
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
                               loop.quit();
                             }});
  loop.exec();
  QVERIFY2(cancelled, "the upload must have reached progress before the cancel");
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QVERIFY(handle.isNull());
  QVERIFY2(!finished, "a cancelled upload must never report finished");
  QVERIFY2(!errored, "a cancelled upload must never report an error");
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
  stub.routes[QStringLiteral("POST /api/files/local")] =
      StubHttpServer::Response{500, QByteArray("nope")};
  const int secondId = queue.enqueue(makeJob(badSource, 500));
  QCOMPARE(secondId, 2);
  QTRY_COMPARE_WITH_TIMEOUT(failedSpy.count(), 1, 10000);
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
  const QStringList bundleCandidates{
      QStringLiteral("/etc/ssl/cert.pem"),
      QStringLiteral("/etc/ssl/certs/ca-certificates.crt"),
      QStringLiteral("/etc/pki/tls/certs/ca-bundle.crt")};
  QList<QSslCertificate> systemCerts;
  QString bundlePath;
  for (const QString &candidate : bundleCandidates) {
    if (QFileInfo::exists(candidate)) {
      systemCerts = QSslCertificate::fromPath(candidate);
      if (!systemCerts.isEmpty()) {
        bundlePath = candidate;
        break;
      }
    }
  }
  if (systemCerts.isEmpty())
    QSKIP("No system CA bundle available on this host");

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString pemPath = tempDir.filePath(QStringLiteral("host-ca.pem"));
  QFile pemFile(pemPath);
  QVERIFY(pemFile.open(QIODevice::WriteOnly));
  pemFile.write(systemCerts.first().toPem());
  pemFile.close();

  QNetworkRequest request(QUrl(QStringLiteral("https://printer.local")));
  QString caError;
  QVERIFY2(applyPrintHostCaFile(&request, pemPath, &caError),
           qPrintable(caError));
  QVERIFY2(!request.sslConfiguration().caCertificates().isEmpty(),
           "the CA certificate must ride the request SSL configuration");
  QVERIFY(caError.isEmpty());

  // A missing file is an error, never a silent pass-through.
  QNetworkRequest plain(QUrl(QStringLiteral("https://printer.local")));
  QString missingError;
  QVERIFY(!applyPrintHostCaFile(&plain, tempDir.filePath(QStringLiteral("missing.pem")),
                                &missingError));
  QVERIFY2(!missingError.isEmpty(), "the CA failure must surface a message");
}

QTEST_MAIN(PrintHostServiceTests)
#include "PrintHostServiceTests.moc"
