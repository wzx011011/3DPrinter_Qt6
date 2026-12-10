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
#include <QTemporaryDir>
#include <QtTest>

#include <libslic3r/PrintConfig.hpp>

#include "core/services/PrintHost/PrintHostCapabilities.h"
#include "core/services/PresetService.h"
#include "core/services/ProjectService.h"
#include "core/viewmodels/ConfigViewModel.h"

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
};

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
    // D4: batch A ships every host without a real client.
    QCOMPARE(caps.implemented, false);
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

QTEST_MAIN(PrintHostServiceTests)
#include "PrintHostServiceTests.moc"
