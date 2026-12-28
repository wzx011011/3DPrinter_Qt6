// Regression coverage for the shared tool boundary. All model responses are
// injected. CAD cases exercise generation on macOS and sandbox refusal elsewhere.
#include <QtTest>
#include <QDirIterator>
#include <QImage>
#include <QScopeGuard>
#include <QHostAddress>
#include <QSemaphore>
#include <QTcpSocket>
#include <QThreadPool>

#include "IsolatedTestProfile.h"
#include "core/ai/AppToolRegistry.h"
#include "core/ai/McpHttpServer.h"
#include "core/ai/NativeAiAgentRuntime.h"
#include "core/ai/PhotoDiagnosisService.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/services/UndoRedoManager.h"
#include "core/viewmodels/AiViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/HomeViewModel.h"
#include "core/viewmodels/MonitorViewModel.h"
#include "core/viewmodels/SettingsViewModel.h"

namespace {
using namespace OWzx;
using Runtime = NativeAiAgentRuntime;

QByteArray json(const QJsonObject &object) {
  return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

const QString boxScript = QStringLiteral(
    "from build123d import *\nPARAMS = {'w': 20.0}\nRESULT = Box(PARAMS['w'],10,10)\n");
const QString marker = QStringLiteral("REV02-fictional-secret-77");
const QString getPreference = QStringLiteral("get_preference");
const QString setPreference = QStringLiteral("set_preference");
const QString resetPreference = QStringLiteral("reset_preferences");

#ifndef Q_OS_MACOS
const QString savedBoxId = QStringLiteral("saved-box");

void verifySandboxRefusal(const QJsonObject &result) {
  QVERIFY(!result.value("ok").toBool(true));
  QCOMPARE(result.value("engine").toString(), QStringLiteral("build123d"));
  QCOMPARE(result.value("errorType").toString(), QStringLiteral("environment_error"));
  const auto error = result.value("error").toString();
  QVERIFY2(error.contains(QStringLiteral("OS-enforced CAD sandbox unavailable"))
               && error.contains(QStringLiteral("model geometry is unchanged")),
           qPrintable(error));
  QCOMPARE(result.value("stderr").toString(), error);
  QVERIFY(!result.contains("stlPath"));
  QVERIFY(!result.contains("stepPath"));
}

int restoreBoxMetadata(CadParametricService &cad, int objectIndex, const QString &name) {
  // Records from a different machine can be loaded without re-running scripts.
  const QJsonObject record{{"cadId", savedBoxId}, {"objectIndex", objectIndex},
                           {"name", name}, {"script", boxScript},
                           {"params", QJsonObject{{"w", 20}}}};
  return cad.restoreRecordsFromJson(json({{"records", QJsonArray{record}}}));
}
#endif

struct Model {
  QList<QByteArray> responses;
  QList<QByteArray> requests;
  int nextId = 0;

  void attach(Runtime &runtime, AiApiProtocol protocol = AiApiProtocol::OpenAi) {
    Runtime::Config config;
    config.baseUrl = QStringLiteral("https://model.invalid/v1");
    config.apiKey = QStringLiteral("fictional-transport-key");
    config.protocol = protocol;
    runtime.configure(config);
    runtime.setRequestSenderForTest([this](const QUrl &, const auto &, const QByteArray &body,
                                           Runtime::ChunkCallback chunk, Runtime::FinishedCallback finish)
                                       -> Runtime::AbortCallback {
      requests.append(body);
      if (responses.isEmpty())
        return {}; // Deliberately leave this request outstanding.
      const auto response = responses.takeFirst();
      chunk(response);
      finish(200, {});
      return {};
    });
  }

  void tool(const QString &name, const QJsonObject &input) {
    const QJsonObject fn{{"name", name}, {"arguments", QString::fromUtf8(json(input))}};
    const QJsonObject call{{"index", 0}, {"id", QString::number(++nextId)},
                           {"type", "function"}, {"function", fn}};
    const QJsonObject delta{{"tool_calls", QJsonArray{call}}};
    const QJsonObject choice{{"delta", delta}, {"finish_reason", "tool_calls"}};
    responses.append("data: " + json({{"choices", QJsonArray{choice}}}) + "\n\ndata: [DONE]\n\n");
  }

  void finalText() {
    responses.append(R"({"choices":[{"message":{"content":"done"},"finish_reason":"stop"}]})");
  }
};

struct SettingsFixture {
  SettingsViewModel settings;
  AppToolRegistry registry{nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &settings};
  SettingsFixture() {
    settings.setAiEnabled(true);
    settings.setAiBaseUrl("https://test.invalid/v1?key=" + marker);
    settings.setAiApiKey(marker);
    settings.setAiModel(marker);
    settings.setObjectName(marker);
    settings.setProperty("localOnly", marker);
    settings.setDeveloperMode(true);
    settings.setAutoUpload(true);
    QSettings().setValue("aiControl/token", marker);
  }
};

QJsonObject definition(const AppToolRegistry &registry, const QString &name) {
  for (const auto &value : registry.toolDefinitions())
    if (value.toObject().value("name") == name)
      return value.toObject();
  return {};
}

} // namespace

class AiToolSafetyTests final : public QObject {
  Q_OBJECT
 private slots:
  void initTestCase() {
    static QTemporaryDir profile;
    QVERIFY(installIsolatedTestProfile(profile));
  }

  void preferenceAccessIsExplicit() {
    SettingsFixture f;
    const QStringList forbidden{
        "aiApiKey", "aiControlToken", "aiBaseUrl", "aiProtocol", "aiModel", "aiPort", "aiEnabled",
        "aiEndpointValid", "aiProtocolIsCli", "deviceBackend", "cloudBackend", "autoUpload",
        "developerMode", "logLevel", "objectName", "localOnly", "aiApiKey ", "AIAPIKEY",
        "themeIndex" + QString(QChar::Null) + marker, marker};
    QVERIFY(!json({{"tools", f.registry.toolDefinitions()}}).contains(marker.toUtf8()));
    for (const auto &name : forbidden) {
      const auto read = f.registry.execute(getPreference, {{"name", name}});
      const auto write = f.registry.execute(setPreference, {{"name", name}, {"value", false}});
      QVERIFY2(!read.ok && !write.ok, qPrintable(name));
      QVERIFY(!json(read.toJson()).contains(marker.toUtf8()));
      QVERIFY(!json(write.toJson()).contains(marker.toUtf8()));
    }
    QVERIFY(f.settings.aiEnabled());
    QCOMPARE(f.settings.aiApiKey(), marker);
    QCOMPARE(f.settings.aiControlToken(), marker);
    QCOMPARE(f.settings.property("localOnly").toString(), marker);
    QCOMPARE(f.settings.objectName(), marker);
    QSettings().remove("aiControl/token");
    QVERIFY(!f.registry.execute(getPreference, {{"name", "aiControlToken"}}).ok);
    QVERIFY(!QSettings().contains("aiControl/token")); // A denied getter must not even generate it.
    QVERIFY(f.registry.execute(getPreference, {{"name", "language"}}).ok);
    QVERIFY(!f.registry.execute(setPreference, {{"name", "language"}, {"value", "English"}}).ok);

    QVERIFY(f.registry.execute(setPreference, {{"name", "themeIndex"}, {"value", "0"}}).ok);
    QCOMPARE(f.settings.themeIndex(), 0);
    QVERIFY(f.registry.execute(setPreference, {{"name", "units"}, {"value", 1}}).ok);
    QCOMPARE(f.registry.execute(getPreference, {{"name", "units"}}).data.value("value").toInt(), 1);
    QVERIFY(f.registry.execute(setPreference, {{"name", "autoSave"}, {"value", "false"}}).ok);
    QVERIFY(!f.settings.autoSave());
    QVERIFY(f.registry.execute(setPreference, {{"name", "cameraOrbitMultiplier"}, {"value", 1.25}}).ok);
    QCOMPARE(f.settings.cameraOrbitMultiplier(), 1.25);
    const QJsonArray invalid{true, 1.4, 2, -1, QJsonValue(QJsonValue::Null), QJsonArray{}, QJsonObject{}, marker};
    for (const auto &value : invalid)
      QVERIFY(!f.registry.execute(setPreference, {{"name", "themeIndex"}, {"value", value}}).ok);
    QCOMPARE(f.settings.themeIndex(), 0);
    QVERIFY(!f.registry.execute(setPreference, {{"name", "autoSaveInterval"}, {"value", 36000}}).ok);
    QVERIFY(!f.registry.execute(setPreference, {{"name", "autoSave"}, {"value", "off"}}).ok);
    QVERIFY(!f.registry.execute(setPreference, {{"name", "autoSave"}}).ok);
    QVERIFY(!f.registry.execute(setPreference, {{"name", "autoSave"}, {"value", true}, {"extra", marker}}).ok);
    QVERIFY(!f.settings.autoSave());
    QVERIFY(!f.registry.execute(resetPreference, {{"name", "aiBaseUrl"}}).ok);
    QVERIFY(f.registry.execute(resetPreference, {}).ok);
    QVERIFY(f.settings.autoSave());
    QCOMPARE(f.settings.themeIndex(), 1);
    QCOMPARE(f.settings.units(), 0);
    QVERIFY(f.settings.aiEnabled());
    QCOMPARE(f.settings.aiApiKey(), marker);
    QCOMPARE(f.settings.aiModel(), marker);
    QVERIFY(f.settings.aiBaseUrl().contains(marker));
    QVERIFY(f.settings.developerMode());
    QVERIFY(f.settings.autoUpload());

    SettingsViewModel factory;
    factory.resetPreferences();
    const auto enumNames = [](const QJsonObject &tool) {
      return tool.value("inputSchema").toObject().value("properties").toObject()
          .value("name").toObject().value("enum").toArray();
    };
    const auto reads = enumNames(definition(f.registry, getPreference));
    const auto writes = enumNames(definition(f.registry, setPreference));
    QVERIFY(reads.contains("language") && !writes.contains("language"));
    QVERIFY(writes.contains("themeIndex"));
    for (const auto &key : forbidden)
      QVERIFY(!reads.contains(key) && !writes.contains(key));
    for (const auto &value : writes) {
      const auto key = value.toString().toLatin1();
      QVERIFY(reads.contains(value));
      QCOMPARE(f.settings.property(key.constData()), factory.property(key.constData()));
    }
  }

  void preferenceCallsNeverReachCardsOrHistory_data() {
    QTest::addColumn<bool>("anthropic");
    QTest::newRow("OpenAI SSE") << false;
    QTest::newRow("Anthropic JSON") << true;
  }

  void preferenceCallsNeverReachCardsOrHistory() {
    QFETCH(bool, anthropic);
    SettingsFixture f;
    Model model;
    Runtime runtime(&f.registry);
    model.attach(runtime, anthropic ? AiApiProtocol::Anthropic : AiApiProtocol::OpenAi);
    AiViewModel vm(&runtime);
    QSignalSpy started(&runtime, &Runtime::toolUseStarted);
    QSignalSpy finished(&runtime, &Runtime::toolUseFinished);
    QSignalSpy drafts(&runtime, &Runtime::toolDraftProgress);
    QSignalSpy errors(&runtime, &Runtime::chatError);
    const auto call = [&](const QString &name, const QJsonObject &input) {
      if (!anthropic) {
        model.tool(name, input);
        return;
      }
      const QJsonObject block{{"type", "tool_use"}, {"id", QString::number(model.responses.size() + 1)},
                              {"name", name}, {"input", input}};
      model.responses.append(json({{"content", QJsonArray{block}}, {"stop_reason", "tool_use"}}));
    };
    call(getPreference, {{"name", "aiApiKey"}});
    call(getPreference, {{"name", "aiControlToken"}});
    call(getPreference, {{"name", "localOnly"}});
    call(setPreference, {{"name", "aiApiKey"}, {"value", marker + "-write"}});
    call(setPreference, {{"name", "themeIndex"}, {"value", marker}});
    call(getPreference, {{"name", marker}});
    call(setPreference, {{"name", "themeIndex"}, {"value", 0}});
    for (int i = 0; i < 2; ++i) {
      if (anthropic)
        model.responses.append(R"({"content":[{"type":"text","text":"done"}],"stop_reason":"end_turn"})");
      else
        model.finalText();
    }
    QVERIFY(runtime.sendMessage("check settings"));
    QVERIFY(!runtime.busy());
    QVERIFY(runtime.sendMessage("check history"));
    QVERIFY(errors.isEmpty());
    QCOMPARE(finished.size(), 7);
    QCOMPARE(started.size(), 7);
    QCOMPARE(model.requests.size(), 9);
    QCOMPARE(f.settings.themeIndex(), 0);
    QCOMPARE(f.settings.aiApiKey(), marker);
    for (int i = 0; i < finished.size(); ++i) {
      QCOMPARE(finished[i][1].toBool(), i == 6);
      QVERIFY(!finished[i][2].toString().contains(marker));
      if (i < 6)
        QVERIFY(started[i][2].toJsonObject().isEmpty());
    }
    if (!anthropic)
      QVERIFY(!drafts.isEmpty());
    for (const auto &draft : drafts)
      QVERIFY(draft[3].toString().isEmpty());
    QVERIFY(!vm.messages().isEmpty());
    const auto transcript = QJsonDocument::fromVariant(vm.messages()).toJson();
    QVERIFY(transcript.contains("themeIndex"));
    QVERIFY(!transcript.contains(marker.toUtf8()));
    QVERIFY(!transcript.contains("aiApiKey"));
    for (const auto &body : model.requests) {
      QVERIFY(!body.contains(marker.toUtf8()));
      QVERIFY(!body.contains("aiApiKey"));
      QVERIFY(!body.contains("aiControlToken"));
    }
  }

  void readOnlyAndDestructiveAreIndependent() {
    SettingsViewModel settings;
    MonitorViewModel monitor(nullptr, nullptr, nullptr);
    AppToolRegistry registry(nullptr, nullptr, nullptr, nullptr, nullptr, &monitor, nullptr, &settings);
    const auto check = [&](const QString &name, bool readOnly, bool destructive) {
      const auto annotations = definition(registry, name).value("annotations").toObject();
      QVERIFY2(annotations.value("readOnlyHint") == readOnly, qPrintable(name));
      QVERIFY2(annotations.value("destructiveHint") == destructive, qPrintable(name));
    };
    for (const auto *name : {"get_scene", "get_slice_status", "get_preference", "list_config_keys",
                             "get_selection", "get_device_status", "cad_get_parametric_info"})
      check(name, true, false);
    for (const auto *name : {"load_model", "set_config_value", "set_preference", "cancel_slice",
                             "slice_plate", "slice_all_plates", "switch_page", "undo",
                             "select_plate", "get_device_files", "cad_build_parametric", "cad_update_params"})
      check(name, false, false);
    for (const auto *name : {"new_project", "open_project", "save_project", "export_model",
                             "export_objects_stl", "export_gcode", "delete_object", "clear_project", "print_control",
                             "send_print", "reset_preferences", "save_preset"}) {
      check(name, false, true);
      QVERIFY(registry.requiresConfirmation(name, {}));
    }
    QVERIFY(!registry.requiresConfirmation("print_control", {{"action", "pause"}}));
    QVERIFY(!registry.requiresConfirmation("print_control", {{"action", "resume"}}));
    QVERIFY(registry.requiresConfirmation("print_control", {{"action", "stop"}}));
    QVERIFY(registry.requiresConfirmation("device_lan_control", {{"action", "move"}}));
    QVERIFY(!registry.requiresConfirmation("cancel_slice", {}));
  }

  void externalApprovalRequiresALivePresenter() {
    McpToolConfirmation gate;
    QObject requestOwner, observer;
    QSignalSpy observed(&gate, &McpToolConfirmation::requested);
    int replies = 0;
    auto denied = [&](bool allow) { ++replies; QVERIFY(!allow); };
    gate.request(&requestOwner, "Save", {}, denied);
    QCOMPARE(observed.size(), 1);
    QCOMPARE(replies, 1);
    {
      QObject presenter;
      connect(&gate, &McpToolConfirmation::requested, &presenter, [&](const QString &id) {
        QVERIFY(gate.claim(id, &presenter));
        QVERIFY(!gate.claim(id, &observer));
        gate.answer(id, true, &observer);
      });
      gate.request(&requestOwner, "Save", {}, denied);
      QCOMPARE(replies, 1);
    }
    QCOMPARE(replies, 2);
    gate.answer(observed.last().first().toString(), true, &observer);
    QCOMPARE(replies, 2);
  }

  void externalApprovalIsSingleUseAndBoundToRequest() {
    SettingsFixture f;
    f.settings.setThemeIndex(0);
    auto *gate = f.registry.externalConfirmation();
    int completions = 0;
    bool success = false;
    auto done = [&](AppToolResult result) { ++completions; success = result.ok; };
    QObject lifetime;
    f.registry.executeExternal(resetPreference, {}, &lifetime, done);
    QCOMPARE(completions, 1);
    QVERIFY(!success);
    QCOMPARE(f.settings.themeIndex(), 0);
    QObject presenter;
    connect(gate, &McpToolConfirmation::requested, &presenter, [&](const QString &id) {
      QVERIFY(gate->claim(id, &presenter));
    });
    QSignalSpy requested(gate, &McpToolConfirmation::requested);
    QSignalSpy withdrawn(gate, &McpToolConfirmation::withdrawn);
    {
      QObject cancelled;
      f.registry.executeExternal(resetPreference, {}, &cancelled, done);
      QCOMPARE(requested.size(), 1);
      QCOMPARE(completions, 1);
      gate->answer("spoof", true, &presenter);
      QCOMPARE(f.settings.themeIndex(), 0);
    }
    QCOMPARE(withdrawn.size(), 1);
    f.registry.executeExternal(resetPreference, {}, &lifetime, done);
    QCOMPARE(requested.size(), 2);
    gate->answer(requested.first().first().toString(), true, &presenter);
    QCOMPARE(completions, 1);
    QCOMPARE(f.settings.themeIndex(), 0);
    gate->answer(requested.last().first().toString(), false, &presenter);
    QCOMPARE(completions, 2);
    QVERIFY(!success);
    f.registry.executeExternal(resetPreference, {}, &lifetime, done);
    const auto id = requested.last().first().toString();
    gate->answer(id, true, &presenter);
    QVERIFY(success);
    QCOMPARE(f.settings.themeIndex(), 1);
    f.settings.setThemeIndex(0);
    gate->answer(id, true, &presenter);
    QCOMPARE(f.settings.themeIndex(), 0);
    QCOMPARE(completions, 3);
    QVERIFY(f.settings.aiEnabled());
    QCOMPARE(f.settings.aiApiKey(), marker);
  }

  void nativePermissionIsBoundToTheScene() {
    ProjectService project;
    SettingsViewModel settings;
    AppToolRegistry registry(&project, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &settings);
    Model model;
    Runtime runtime(&registry);
    model.attach(runtime);
    QSignalSpy permissions(&runtime, &Runtime::permissionRequested);
    QSignalSpy results(&runtime, &Runtime::toolUseFinished);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    model.tool("export_objects_stl", {{"path", directory.path()}, {"separateFiles", true}});
    model.finalText();
    QVERIFY(runtime.sendMessage("export"));
    QCOMPARE(permissions.size(), 1);
    const auto details = permissions.first()[2].toJsonObject();
    QCOMPARE(details.value("path").toString(), directory.path());
    QVERIFY(details.value("fileNames").toString().contains(".stl"));
    QCOMPARE(details.value("overwrite"), QJsonValue(false));
    QVERIFY(project.addPlate());
    runtime.answerPermission(permissions.first().first().toInt(), true);
    QCOMPARE(results.size(), 1);
    QVERIFY(!results.first()[1].toBool());
    const auto result = QJsonDocument::fromJson(results.first()[2].toByteArray()).object();
    QCOMPARE(result.value("error").toString(), QStringLiteral("Confirmation target changed"));
    QVERIFY(!runtime.busy());
    QVERIFY(QDir(directory.path()).isEmpty());

    settings.setThemeIndex(0);
    model.tool(resetPreference, {});
    QVERIFY(runtime.sendMessage("resetPreference"));
    QCOMPARE(permissions.size(), 2);
    runtime.cancelTurn();
    runtime.answerPermission(permissions.last().first().toInt(), true);
    QCOMPARE(settings.themeIndex(), 0);
    model.tool(resetPreference, {});
    model.finalText();
    QVERIFY(runtime.sendMessage("resetPreference again"));
    QCOMPARE(permissions.size(), 3);
    runtime.answerPermission(permissions.last().first().toInt(), true);
    QCOMPARE(settings.themeIndex(), 1);
    QVERIFY(!runtime.busy());
  }

  void pendingProjectCallsCannotOutliveTheTurn() {
    struct Host final : AppToolUiProvider {
      bool switchPage(int) override { return false; }
      bool toggleSidebar() override { return false; }
      int currentPage() const override { return 0; }
      void newProject(ProjectDone done, ToolCallGuard guard) override {
        pending = std::move(done);
        active = std::move(guard);
      }
      ProjectDone pending;
      ToolCallGuard active;
    } host;
    ProjectService project;
    MonitorViewModel monitor(nullptr, nullptr, nullptr);
    AppToolRegistry registry(&project, nullptr, nullptr, nullptr, &host, &monitor);
    Model model;
    auto runtime = std::make_unique<Runtime>(&registry);
    model.attach(*runtime);
    QSignalSpy permissions(runtime.get(), &Runtime::permissionRequested);
    QSignalSpy finished(runtime.get(), &Runtime::toolUseFinished);
    // Also reject external approval after the same project changed.
    QObject owner;
    auto *gate = registry.externalConfirmation();
    QObject presenter;
    connect(gate, &McpToolConfirmation::requested, &presenter, [&](const QString &id) {
      QVERIFY(gate->claim(id, &presenter));
    });
    QSignalSpy requested(gate, &McpToolConfirmation::requested);
    bool denied = false;
    registry.executeExternal("new_project", {}, &owner, [&](AppToolResult result) { denied = !result.ok; });
    QCOMPARE(requested.size(), 1);
    QVERIFY(project.addPlate());
    gate->answer(requested.first().first().toString(), true, &presenter);
    QVERIFY(denied);
    QVERIFY(!host.pending);

    const auto dispatch = [&] {
      model.tool("new_project", {});
      QVERIFY(runtime->sendMessage("new"));
      QVERIFY(!permissions.isEmpty());
      // Periodic printer telemetry must not revoke a project approval.
      emit monitor.selectedDeviceChanged();
      runtime->answerPermission(permissions.takeLast().first().toInt(), true);
      QVERIFY(host.pending && host.active && host.active());
      QVERIFY(runtime->busy());
    };

    dispatch();
    runtime->cancelTurn();
    auto late = std::move(host.pending);
    auto cancelled = std::move(host.active);
    QVERIFY(!cancelled());
    dispatch();
    late(true, {});
    QVERIFY(!cancelled());
    QVERIFY(finished.isEmpty());
    QVERIFY(runtime->busy());
    model.finalText();
    host.pending(true, {});
    QVERIFY(!host.active());
    QCOMPARE(finished.size(), 1);
    QVERIFY(finished.first()[1].toBool());
    QVERIFY(!runtime->busy());

    dispatch();
    runtime.reset();
    QVERIFY(!host.active());
    host.pending(true, {});
    QCOMPARE(finished.size(), 1);
  }

  void staleTransportCannotDispatchTools() {
    SettingsFixture f;
    f.settings.setThemeIndex(0);
    Runtime::ChunkCallback chunk;
    Runtime::FinishedCallback finish;
    Model model;
    model.tool(setPreference, {{"name", "themeIndex"}, {"value", 1}});
    auto runtime = std::make_unique<Runtime>(&f.registry);
    model.attach(*runtime);
    runtime->setRequestSenderForTest([&](const auto &, const auto &, const auto &,
                                         Runtime::ChunkCallback c, Runtime::FinishedCallback done) {
      chunk = std::move(c);
      finish = std::move(done);
      return Runtime::AbortCallback{};
    });
    QVERIFY(runtime->sendMessage("pending"));
    const auto oldChunk = chunk;
    const auto oldFinish = finish;
    runtime->cancelTurn();
    QVERIFY(runtime->sendMessage("next"));
    oldChunk(model.responses.first());
    oldFinish(200, {});
    QVERIFY(runtime->busy());
    QCOMPARE(f.settings.themeIndex(), 0);
    runtime.reset();
    chunk(model.responses.first());
    finish(200, {});
    QCOMPARE(f.settings.themeIndex(), 0);
  }

  void cadWorkerOwnsScratchUntilExit() {
    auto cad = std::make_unique<CadParametricService>();
    int calls = 0;
    CadBuildResult result;
    QThread *deliveryThread = nullptr;
    const auto launch = [&] {
      cad->executeScriptAsync(boxScript, "box", {}, 0.005, 0.1, false, "build123d",
          [&](const CadBuildResult &build) {
            ++calls;
            deliveryThread = QThread::currentThread();
            result = build;
          });
    };
#ifndef Q_OS_MACOS
    // Copy the path without retaining an extra owner of the temporary folder.
    const QDir root(cad->retainArtifacts()->path());
    QVERIFY(root.exists());
    const auto syncResult = cad->executeScript(boxScript, "box");
    verifySandboxRefusal(syncResult.toJson());
#endif
    launch();
    QCOMPARE(calls, 0);
    auto *pool = QThreadPool::globalInstance();
    QVERIFY(pool->waitForDone(90000));
    QCOMPARE(calls, 0);
    QCoreApplication::sendPostedEvents();
    QCOMPARE(calls, 1);
    QCOMPARE(deliveryThread, cad->thread());
#ifdef Q_OS_MACOS
    QVERIFY2(result.ok, qPrintable(result.error));
    QVERIFY(QFileInfo::exists(result.stlPath));
    QDir root = QFileInfo(result.stlPath).dir();
    QVERIFY(root.cdUp());
    QVERIFY(root.dirName().startsWith("owzx_cad_"));
    const auto id = cad->registerRecord(result, boxScript, 0, -1);
#else
    verifySandboxRefusal(result.toJson());
    QCOMPARE(result.error, syncResult.error);
    {
      QDirIterator artifacts(root.absolutePath(), QDir::Files | QDir::Hidden | QDir::System,
                             QDirIterator::Subdirectories);
      QVERIFY(!artifacts.hasNext());
    }
    QCOMPARE(restoreBoxMetadata(*cad, -1, QStringLiteral("box")), 1);
    const auto id = savedBoxId;
#endif

    // Queue both kinds of build behind a barrier. The service must go away
    // immediately, while its known scratch root survives until both jobs exit.
    const int originalLimit = pool->maxThreadCount();
    pool->setMaxThreadCount(1);
    const auto entered = std::make_shared<QSemaphore>();
    const auto release = std::make_shared<QSemaphore>();
    const auto restore = qScopeGuard([&] {
      release->release();
      pool->setMaxThreadCount(originalLimit);
    });
    pool->start([entered, release] {
      entered->release();
      release->acquire();
    });
    QVERIFY(entered->tryAcquire(1, 10000));
    launch();
    cad->requestAsyncParamUpdate(id, {{"w", 30}});
    QVERIFY(cad->busy());
    cad.reset();
    QVERIFY(root.exists());
    release->release();
    QVERIFY(pool->waitForDone(90000));
    QCoreApplication::sendPostedEvents();
    QCOMPARE(calls, 1);
    QVERIFY(!root.exists());
  }

  void cadParamDeliveryRechecksDirectSignals() {
    CadParametricService cad;
    CadBuildResult seed;
    seed.name = "box";
    seed.params = {{"w", 20}};
    const auto id = cad.registerRecord(seed, boxScript, 0, -1);
    const auto invalid = cad.registerRecord(seed, "RESULT = (", 0, -1);
    QSignalSpy completed(&cad, &CadParametricService::asyncBuildCompleted);
    QSignalSpy failed(&cad, &CadParametricService::asyncBuildFailed);
#ifndef Q_OS_MACOS
    const auto expectedFailure = cad.executeScript(boxScript, "box");
    verifySandboxRefusal(expectedFailure.toJson());
    QSignalSpy errorChanged(&cad, &CadParametricService::lastErrorChanged);
#endif
    const auto update = [&](const QString &record) {
      cad.requestAsyncParamUpdate(record, {{"w", 32}});
      QVERIFY(cad.busy());
      QVERIFY(QThreadPool::globalInstance()->waitForDone(90000));
      QCoreApplication::sendPostedEvents();
      QVERIFY(!cad.busy());
    };
    auto connection = connect(&cad, &CadParametricService::busyChanged, &cad, [&] {
      if (!cad.busy())
        cad.cancelAsyncUpdate();
    });
    update(id);
    QVERIFY(completed.isEmpty());
    QVERIFY(failed.isEmpty());
#ifndef Q_OS_MACOS
    QVERIFY(cad.lastError().isEmpty());
    QVERIFY(errorChanged.isEmpty());
#endif
    disconnect(connection);

    // Cancel during error notification. On macOS also exercise clearing the
    // error after a successful build.
    connection = connect(&cad, &CadParametricService::lastErrorChanged, &cad,
                         &CadParametricService::cancelAsyncUpdate);
    update(invalid);
    QVERIFY(!cad.lastError().isEmpty());
    QVERIFY(failed.isEmpty());
    update(id);
#ifdef Q_OS_MACOS
    QVERIFY(cad.lastError().isEmpty());
#else
    QCOMPARE(cad.lastError(), expectedFailure.error);
    QCOMPARE(errorChanged.size(), 2);
    QVERIFY(failed.isEmpty());
#endif
    QVERIFY(completed.isEmpty());
    disconnect(connection);

    update(id);
#ifdef Q_OS_MACOS
    QCOMPARE(completed.size(), 1);
    const auto result = qvariant_cast<CadBuildResult>(completed.first()[1]);
    QVERIFY(result.ok);
    QCOMPARE(result.cadId, id);
    QCOMPARE(result.params.value("w").toDouble(), 32.0);
    QVERIFY(failed.isEmpty());
#else
    QVERIFY(completed.isEmpty());
    QCOMPARE(failed.size(), 1);
    QCOMPARE(failed.first()[0].toString(), id);
    QCOMPARE(failed.first()[1].toString(), expectedFailure.error);
    QCOMPARE(errorChanged.size(), 3);
    const auto record = cad.recordByCadId(id);
    QVERIFY(record);
    QCOMPARE(record->revision, 1);
    QCOMPARE(record->params.value("w").toDouble(), 20.0);
#endif

    auto doomed = std::make_unique<CadParametricService>();
    const auto doomedId = doomed->registerRecord(seed, boxScript, 0, -1);
    connect(doomed.get(), &CadParametricService::busyChanged, this, [&] { doomed.reset(); });
    doomed->requestAsyncParamUpdate(doomedId, {{"w", 42}});
    QVERIFY(!doomed);
  }

  void lateCadCompletionsCannotCommit() {
    ProjectService project;
    SliceService slice(&project);
    UndoRedoManager undo;
    CadParametricService cad(&project);
    EditorViewModel editor(&project, &slice);
    editor.setUndoRedoManager(&undo);
    editor.bindCadParametricService(&cad);
    AppToolRegistry registry(&project, &slice, nullptr, &editor, nullptr, nullptr, nullptr,
                             nullptr, nullptr, nullptr, nullptr, nullptr, &cad);
    Model model;
    Runtime runtime(&registry);
    model.attach(runtime);
    AiViewModel vm(&runtime);
    QSignalSpy staged(&cad, &CadParametricService::buildStaged);
    QSignalSpy finished(&runtime, &Runtime::toolUseFinished);
    if (!project.plateCount())
      QVERIFY(project.addPlate());
    const QJsonObject build{
        {"script", boxScript},
        {"plateIndex", 0}, {"name", "Generated box"}};
    const auto dispatch = [&](const QString &tool, const QJsonObject &args) {
      model.tool(tool, args);
      return runtime.sendMessage("run") && runtime.busy() && model.responses.isEmpty();
    };
    // Complete the real worker without pumping GUI events. The commit is
    // now queued on cad; exercise the gap before its delivery deterministically.
    const auto waitWorker = [] { return QThreadPool::globalInstance()->waitForDone(90000); };
    const auto deliver = [] { QCoreApplication::sendPostedEvents(); };

    QVERIFY(dispatch("cad_build_parametric", build));
    QVERIFY(waitWorker());
    vm.cancelTurn();
    QVERIFY(!runtime.busy());
    QVERIFY(runtime.sendMessage("hold the next request"));
    QVERIFY(runtime.busy());
    const auto requestsBeforeStaleCompletion = model.requests.size();
    deliver();
    QVERIFY(runtime.busy());
    QCOMPARE(model.requests.size(), requestsBeforeStaleCompletion);
    QCOMPARE(project.modelCount(), 0);
    QCOMPARE(cad.recordCount(), 0);
    QCOMPARE(cad.stagedBuildCount(), 0);
    QCOMPARE(undo.stack()->count(), 0);
    QVERIFY(finished.isEmpty());
    runtime.cancelTurn();

    QVERIFY(dispatch("cad_build_parametric", build));
    model.finalText();
    QTRY_VERIFY_WITH_TIMEOUT(!runtime.busy(), 90000);
    QCOMPARE(finished.size(), 1);
#ifdef Q_OS_MACOS
    QVERIFY2(finished.first()[1].toBool(), qPrintable(finished.first()[2].toString()));
#else
    QVERIFY(!finished.first()[1].toBool());
    verifySandboxRefusal(QJsonDocument::fromJson(finished.first()[2].toString().toUtf8()).object());
    QCOMPARE(project.modelCount(), 0);
    QCOMPARE(cad.recordCount(), 0);
    QCOMPARE(cad.stagedBuildCount(), 0);
    QCOMPARE(undo.stack()->count(), 0);

    QVERIFY(editor.addPrimitiveToPlate(0, {20.0, 10.0, 10.0}, true));
    QCOMPARE(restoreBoxMetadata(cad, 0, project.objectNames().value(0)), 1);
#endif
    QCOMPARE(project.modelCount(), 1);
    const auto record = cad.recordForObject(0);
    QVERIFY(record);
    QCOMPARE(undo.stack()->count(), 1);
    cad.ensureFinalGeometryActive();
    const auto original = project.objectLocalBoundingBoxSize(0);
    QVERIFY(qAbs(original.x() - 20) < 0.05);
#ifndef Q_OS_MACOS
    const auto originalMesh = project.volumeMeshTriangleMesh(0, 0);
    QVERIFY(originalMesh);
#endif

    QVERIFY(dispatch("cad_build_parametric", build));
    runtime.stop();
    QVERIFY(waitWorker());
    deliver();
    QVERIFY(staged.isEmpty());
    QCOMPARE(cad.stagedBuildCount(), 0);
    QCOMPARE(undo.stack()->count(), 1);
    for (const auto &row : vm.messages())
      QVERIFY(row.toMap().value("kind").toString() != "cad_stage");

    const QJsonObject update{{"cadId", record->cadId}, {"params", QJsonObject{{"w", 40}}}};
    QVERIFY(dispatch("cad_update_params", update));
    runtime.cancelTurn();
    QVERIFY(waitWorker());
    deliver();
    QCOMPARE(finished.size(), 1);
    QCOMPARE(project.objectLocalBoundingBoxSize(0), original);
    QCOMPARE(undo.stack()->count(), 1);
    QCOMPARE(undo.stack()->index(), 1);
    const auto unchanged = cad.recordForObject(0);
    QVERIFY(unchanged);
    QCOMPARE(unchanged->revision, record->revision);
    QCOMPARE(unchanged->params, record->params);

    QVERIFY(dispatch("cad_update_params", update));
    model.finalText();
    QTRY_VERIFY_WITH_TIMEOUT(!runtime.busy(), 90000);
    QCOMPARE(finished.size(), 2);
#ifdef Q_OS_MACOS
    QVERIFY2(finished.last()[1].toBool(), qPrintable(finished.last()[2].toString()));
    QCOMPARE(undo.stack()->count(), 2);
    QVERIFY(qAbs(project.objectLocalBoundingBoxSize(0).x() - 40) < 0.05);
    undo.undo();
    QCOMPARE(project.objectLocalBoundingBoxSize(0), original);
#else
    QVERIFY(!finished.last()[1].toBool());
    const auto refused = QJsonDocument::fromJson(finished.last()[2].toString().toUtf8()).object();
    verifySandboxRefusal(refused);
    QCOMPARE(refused.value("cadId").toString(), record->cadId);
    QCOMPARE(project.modelCount(), 1);
    QCOMPARE(project.objectLocalBoundingBoxSize(0), original);
    QCOMPARE(project.volumeMeshTriangleMesh(0, 0), originalMesh);
    QCOMPARE(undo.stack()->count(), 1);
    QCOMPARE(undo.stack()->index(), 1);
    const auto afterRefusal = cad.recordForObject(0);
    QVERIFY(afterRefusal);
    QCOMPARE(afterRefusal->revision, record->revision);
    QCOMPARE(afterRefusal->params, record->params);
#endif

    QVERIFY(dispatch("cad_build_parametric", build));
    model.finalText();
    QTRY_VERIFY_WITH_TIMEOUT(!runtime.busy(), 90000);
#ifdef Q_OS_MACOS
    QCOMPARE(staged.size(), 1);
    QCOMPARE(cad.stagedBuildCount(), 1);
    QVERIFY(cad.dismissStagedBuild(staged.first().first().toString()));

    QVERIFY(dispatch("cad_build_parametric", build));
#else
    QCOMPARE(finished.size(), 3);
    QVERIFY(!finished.last()[1].toBool());
    verifySandboxRefusal(QJsonDocument::fromJson(finished.last()[2].toString().toUtf8()).object());
    QVERIFY(staged.isEmpty());
    QCOMPARE(cad.stagedBuildCount(), 0);
    QCOMPARE(project.volumeMeshTriangleMesh(0, 0), originalMesh);
    QCOMPARE(undo.stack()->count(), 1);

    // The async update checks the document epoch before publishing even a
    // refusal. Confirm stale delivery after the old target is gone.
    QVERIFY(dispatch("cad_update_params", update));
    QVERIFY(waitWorker());
    QCOMPARE(finished.size(), 3);
#endif
    model.finalText();
    const auto epoch = cad.projectEpoch();
    project.clearProject();
    undo.clear();
    QVERIFY(cad.projectEpoch() != epoch);
    QTRY_VERIFY_WITH_TIMEOUT(!runtime.busy(), 90000);
    QCOMPARE(finished.size(), 4);
    QVERIFY(!finished.last()[1].toBool());
    QCOMPARE(project.modelCount(), 0);
    QCOMPARE(cad.recordCount(), 0);
    QCOMPARE(cad.stagedBuildCount(), 0);
    QCOMPARE(undo.stack()->count(), 0);
#ifdef Q_OS_MACOS
    QCOMPARE(staged.size(), 1);
#else
    const auto stale = QJsonDocument::fromJson(finished.last()[2].toString().toUtf8()).object();
    QVERIFY2(stale.value("error").toString().contains(
                 QStringLiteral("the stale result was discarded")),
             qPrintable(finished.last()[2].toString()));
    QVERIFY(staged.isEmpty());
#endif
  }

  void rc07McpAndToolHardening() {
    SettingsFixture f;
    MonitorViewModel monitor(nullptr, nullptr, nullptr);
    HomeViewModel home(nullptr);
    AppToolRegistry fullRegistry{nullptr, nullptr, nullptr, nullptr, nullptr,
                                 &monitor, nullptr, &f.settings, nullptr,
                                 nullptr, &home};
    // Security-sensitive tools must all be registered and require user approval.
    for (const auto &name : {QStringLiteral("export_gcode"), QStringLiteral("add_device_manual"),
                             QStringLiteral("cloud_login"), QStringLiteral("bind_cloud_device")}) {
      const auto def = definition(fullRegistry, name);
      QVERIFY2(!def.isEmpty(), qPrintable(name));
      QVERIFY2(def.value(QStringLiteral("annotations")).toObject()
                   .value(QStringLiteral("destructiveHint")).toBool(),
               qPrintable(name));
      QVERIFY2(fullRegistry.requiresConfirmation(name, {}), qPrintable(name));
    }
    const auto sendRaw = [](quint16 port, const QByteArray &req) {
      QTcpSocket sock;
      sock.connectToHost(QHostAddress::LocalHost, port);
      if (!sock.waitForConnected(2000))
        return QByteArray();
      sock.write(req);
      sock.flush();
      QByteArray resp;
      // The client and server share an event loop. A single event pass can
      // deliver both the reply and the close, with no future readyRead signal.
      const bool complete = QTest::qWaitFor([&] {
        if (sock.bytesAvailable() > 0)
          resp += sock.readAll();
        return resp.contains("\r\n\r\n");
      }, 2000);
      return complete ? resp : QByteArray();
    };
    McpHttpServer server(&fullRegistry);
    QVERIFY(server.start(0, QStringLiteral("tok-rc07")));
    const quint16 port = server.port();
    QVERIFY(port > 0);
    const QByteArray evilHost = "POST /mcp HTTP/1.1\r\nHost: localhost.attacker.com:"
        + QByteArray::number(port)
        + "\r\nAuthorization: Bearer tok-rc07\r\nContent-Type: application/json\r\nContent-Length: 2\r\n\r\n{}";
    QVERIFY(sendRaw(port, evilHost).startsWith("HTTP/1.1 403"));
    const QByteArray evilOrigin = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:"
        + QByteArray::number(port)
        + "\r\nOrigin: http://127.0.0.1.attacker.com\r\nAuthorization: Bearer tok-rc07\r\nContent-Type: application/json\r\nContent-Length: 2\r\n\r\n{}";
    QVERIFY(sendRaw(port, evilOrigin).startsWith("HTTP/1.1 403"));
    const QByteArray huge = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:"
        + QByteArray::number(port)
        + "\r\nAuthorization: Bearer tok-rc07\r\nContent-Length: 9000000\r\n\r\n{}";
    QVERIFY(sendRaw(port, huge).startsWith("HTTP/1.1 413"));
    server.stop();
  }

  void photoDiagnosisOpenAiPayloadFormat() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photoPath = dir.filePath(QStringLiteral("sample.png"));
    QImage img(64, 64, QImage::Format_RGB32);
    img.fill(Qt::gray);
    QVERIFY(img.save(photoPath, "PNG"));

    PhotoDiagnosisService svc;
    const QVariantMap prep = svc.preparePhoto(photoPath);
    QVERIFY2(prep.value(QStringLiteral("ok")).toBool(),
             qPrintable(prep.value(QStringLiteral("error")).toString()));

    QByteArray capturedBody;
    svc.setRequestSenderForTest(
        [&capturedBody](const QUrl &, const auto &, const QByteArray &body,
                        PhotoDiagnosisService::ChunkCallback chunk,
                        PhotoDiagnosisService::FinishedCallback finish)
            -> PhotoDiagnosisService::AbortCallback {
          capturedBody = body;
          chunk(QByteArrayLiteral(
              "{\"choices\":[{\"message\":{\"content\":\"{\\\"summary\\\":\\\"ok\\\","
              "\\\"confidence\\\":\\\"low\\\",\\\"image_findings\\\":[],"
              "\\\"needs_more_data\\\":[],\\\"parameter_changes\\\":[],"
              "\\\"limits\\\":[]}\"},\"finish_reason\":\"stop\"}]}"));
          finish(200, {});
          return {};
        });

    PhotoDiagnosisService::Config openAiCfg;
    openAiCfg.baseUrl = QStringLiteral("https://model.invalid/v1");
    openAiCfg.apiKey = QStringLiteral("test-key");
    openAiCfg.model = QStringLiteral("gpt-4o");
    openAiCfg.protocol = AiApiProtocol::OpenAi;
    svc.configure(openAiCfg);
    QVERIFY(svc.submitDiagnosis(QStringLiteral("corner warp")));

    const QJsonObject openAiRoot = QJsonDocument::fromJson(capturedBody).object();
    const QJsonArray openAiMsgs = openAiRoot.value(QStringLiteral("messages")).toArray();
    QCOMPARE(openAiMsgs.size(), 2);
    const QJsonArray userContent = openAiMsgs.at(1).toObject().value(QStringLiteral("content")).toArray();
    QVERIFY(!userContent.isEmpty());
    const QJsonObject imgPart = userContent.at(0).toObject();
    QCOMPARE(imgPart.value(QStringLiteral("type")).toString(), QStringLiteral("image_url"));
    const QString dataUrl = imgPart.value(QStringLiteral("image_url")).toObject()
                                .value(QStringLiteral("url")).toString();
    QVERIFY(dataUrl.startsWith(QStringLiteral("data:image/jpeg;base64,")));

    capturedBody.clear();
    svc.setRequestSenderForTest(
        [&capturedBody](const QUrl &, const auto &, const QByteArray &body,
                        PhotoDiagnosisService::ChunkCallback chunk,
                        PhotoDiagnosisService::FinishedCallback finish)
            -> PhotoDiagnosisService::AbortCallback {
          capturedBody = body;
          chunk(QByteArrayLiteral(
              "{\"content\":[{\"type\":\"text\",\"text\":\"{\\\"summary\\\":\\\"ok\\\","
              "\\\"confidence\\\":\\\"low\\\",\\\"image_findings\\\":[],"
              "\\\"needs_more_data\\\":[],\\\"parameter_changes\\\":[],"
              "\\\"limits\\\":[]}\"}],\"stop_reason\":\"end_turn\"}"));
          finish(200, {});
          return {};
        });
    PhotoDiagnosisService::Config anthropicCfg = openAiCfg;
    anthropicCfg.protocol = AiApiProtocol::Anthropic;
    svc.configure(anthropicCfg);
    QVERIFY(svc.submitDiagnosis(QStringLiteral("corner warp")));

    const QJsonObject anthropicRoot = QJsonDocument::fromJson(capturedBody).object();
    const QJsonArray anthropicMsgs = anthropicRoot.value(QStringLiteral("messages")).toArray();
    QCOMPARE(anthropicMsgs.size(), 1);
    const QJsonObject anthropicImg =
        anthropicMsgs.at(0).toObject().value(QStringLiteral("content")).toArray().at(0).toObject();
    QCOMPARE(anthropicImg.value(QStringLiteral("type")).toString(), QStringLiteral("image"));
    QCOMPARE(anthropicImg.value(QStringLiteral("source")).toObject().value(QStringLiteral("type")).toString(),
             QStringLiteral("base64"));
  }

  void sseTruncatedToolJsonFailsClosed() {
    AnthropicSseParser anth;
    anth.feed("event: content_block_start\n"
              "data: {\"type\":\"content_block_start\",\"index\":0,"
              "\"content_block\":{\"type\":\"tool_use\",\"id\":\"t1\",\"name\":\"save_project\",\"input\":{}}}\n\n"
              "event: content_block_delta\n"
              "data: {\"type\":\"content_block_delta\",\"index\":0,"
              "\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{\\\"path\\\":\\\"/tmp/a\"}}\n\n");
    const SseTurnParseResult anthRes = anth.finalize();
    QVERIFY(anthRes.hasError);
    QCOMPARE(anthRes.diagnostic, QStringLiteral("invalid_tool_call"));
    QVERIFY(anthRes.toolCalls.isEmpty());

    OpenAiSseParser oai;
    oai.feed("data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"c1\","
             "\"function\":{\"name\":\"save_project\",\"arguments\":\"{\\\"path\\\":\\\"/tmp/a\"}}]},"
             "\"finish_reason\":\"length\"}]}\n\n"
             "data: [DONE]\n\n");
    const SseTurnParseResult oaiRes = oai.finalize();
    QVERIFY(oaiRes.hasError);
    QCOMPARE(oaiRes.diagnostic, QStringLiteral("invalid_tool_call"));
    QVERIFY(oaiRes.toolCalls.isEmpty());

    OpenAiSseParser overflow;
    overflow.feed(QByteArray(17 * 1024 * 1024, 'x'));
    const SseTurnParseResult overflowRes = overflow.finalize();
    QVERIFY(overflowRes.hasError);
  }
};

QTEST_MAIN(AiToolSafetyTests)
#include "AiToolSafetyTests.moc"
