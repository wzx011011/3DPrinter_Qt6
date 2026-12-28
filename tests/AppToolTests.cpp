// AppToolTests — AI control surface regression (OWzx-only, docs/ai-control.md).
//
// Exercises the full headless stack: real ProjectService/SliceService/
// ConfigViewModel/EditorViewModel + AppToolRegistry + McpHttpServer over a
// loopback socket. No GPU, no sidecar, no network beyond 127.0.0.1.
//
// AUTOMOC note (same as ViewModelSmokeTests): the canonical verify script
// re-runs cmake configure after slot edits; for incremental builds delete
// build/AppToolTests_autogen/timestamp.

#include <libslic3r/PrintConfig.hpp>
#include <QtTest>
#include "core/model/ConfigOptionModel.h"
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QImage>
#include <QProcess>
#include <QScopeGuard>
#include <QFile>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QPainter>
#include <QSet>
#include <QSignalSpy>
#include <QCoreApplication>
#include <QMutex>
#include <QSemaphore>
#include <QTemporaryDir>
#include <QTcpSocket>
#include <QTimer>
#include <functional>
#include <atomic>

#include "IsolatedTestProfile.h"
#include "core/ai/AiCliAdapter.h"
#include "core/ai/AppToolRegistry.h"
#include "core/ai/McpHttpServer.h"
#include "core/viewmodels/SettingsViewModel.h"
#include "core/ai/NativeAiAgentRuntime.h"
#include "core/ai/PhotoDiagnosisService.h"
#include "core/debug/CrashHandlerWin.h"
#ifdef Q_OS_WIN
#include "core/debug/CrashHandlerWin_p.h"
#include <thread>
#endif
#include "core/services/CadParametricService.h"
#include "core/services/CadSandboxRunner.h"
#include <libslic3r/TriangleMesh.hpp>
#include "core/services/CadQuadViewRenderer.h"
#include "core/services/CalibrationService.h"
#include "core/services/PresetService.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/services/UndoRedoManager.h"
#include "core/services/doctor/SliceDoctorController.h"
#include "core/viewmodels/SliceDoctorViewModel.h"
#include "core/viewmodels/AiViewModel.h"
#include "core/viewmodels/CalibrationViewModel.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/EditorViewModel.h"
#include "core/viewmodels/ProjectViewModel.h"
#include <QCryptographicHash>

#include <memory>
#include <optional>

namespace {
const QString kStlPath = QDir::cleanPath(
    QStringLiteral(QT_TESTCASE_SOURCEDIR) +
    QStringLiteral("/third_party/OrcaSlicer/resources/profiles/hotend.stl"));
const QString kTestToken = QStringLiteral("app-tool-test-token");

struct HttpResult {
  int status = 0;
  QByteArray body;
};

// Minimal event-loop-driven HTTP/1.1 client for loopback tests. The server
// (QTcpServer) only services connections from the event loop, so blocking
// waitFor* calls on the client socket would starve it — hence QEventLoop.
HttpResult httpPost(quint16 port, const QByteArray &method, const char *path,
                    const QByteArray &body, const QByteArray &authHeader,
                    const QByteArray &hostOverride = {}) {
  HttpResult out;
  QTcpSocket socket;
  QByteArray raw;
  QEventLoop loop;
  QTimer::singleShot(4000, &loop, &QEventLoop::quit);
  QObject::connect(&socket, &QTcpSocket::connected, &loop, [&]() {
    QByteArray req;
    req += method + " " + path + " HTTP/1.1\r\n";
    req += "Host: " +
           (hostOverride.isEmpty()
                ? QByteArray("127.0.0.1:") + QByteArray::number(port)
                : hostOverride) +
           "\r\n";
    req += "Content-Type: application/json\r\n";
    req += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
    if (!authHeader.isEmpty())
      req += "Authorization: " + authHeader + "\r\n";
    req += "Connection: close\r\n\r\n";
    req += body;
    socket.write(req);
  });
  QObject::connect(&socket, &QTcpSocket::readyRead, &loop,
                   [&]() { raw += socket.readAll(); });
  QObject::connect(&socket, &QTcpSocket::disconnected, &loop,
                   &QEventLoop::quit);
  QObject::connect(&socket, &QTcpSocket::errorOccurred, &loop,
                   &QEventLoop::quit);
  socket.connectToHost(QHostAddress::LocalHost, port);
  loop.exec();
  socket.abort();
  const int statusEnd = raw.indexOf(' ');
  if (statusEnd < 0)
    return out;
  out.status = raw.mid(statusEnd + 1, 3).toInt();
  const int bodyStart = raw.indexOf("\r\n\r\n");
  if (bodyStart >= 0)
    out.body = raw.mid(bodyStart + 4);
  return out;
}

QJsonObject jsonRpcRequest(const QString &method, const QJsonObject &params,
                           int id) {
  QJsonObject r;
  r.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
  r.insert(QStringLiteral("id"), id);
  r.insert(QStringLiteral("method"), method);
  r.insert(QStringLiteral("params"), params);
  return r;
}
}  // namespace

class AppToolTests final : public QObject {
  Q_OBJECT

 private slots:
  void initTestCase();
  void cleanupTestCase();
#ifdef Q_OS_WIN
  void concurrentCrashDiagnosticsDoNotWaitForDbgHelp();
#endif

  void toolDefinitionsExposeSchemaForEveryTool();
  void unknownToolAndBadArgsFailCleanly();
  void appStateSceneObjectInfoRoundTrip();
  void configListAndSetValueRoundTrip();
  void sliceRecommendationUsesActivePlateWithoutWriting();
  void transformDuplicateDeleteRoundTrip();
  void plateToolsRoundTrip();
  void sliceGatesRejectInvalidRequests();
  void mcpServerInitializeListAndCall();
  void mcpApprovalAndPreferenceIsolation();
  void mcpServerAuthAndErrorRouting();
  // WYSIWYG (AI-tool-surface expansion): editing bridge, scoped options and
  // presets, plus the headless degradation contract for VM-backed tools.
  void editingToolsRoundTrip();
  void scopedAndPresetToolsRoundTrip();
  void wysiwygGracefulDegradation();
  void calibrationHistoryToolsRoundTrip();
  void modelExportReportsDispatchAndActualResult();
  void projectCommandsWithoutUiPreserveFilesAndState();
  void modelExportsProtectInputsAndRespectSelection();
  // Phase F: Native C++ AI runtime (SSE streaming, in-process tool loop,
  // destructive permission gating, cancellation, AiViewModel delta merging).
  void anthropicSseParserReassemblesChunkedTextAndToolCalls();
  void openAiSseParserReassemblesChunkedTextAndToolCalls();
  // GLM extended-thinking multi-turn contract: thinking blocks are captured,
  // replayed in assistant history, and empty turns surface real diagnostics.
  void anthropicSseParserCapturesThinkingBlocks();
  void anthropicMultiTurnReplaysThinkingBlocksInHistory();
  // Per-request deep-thinking control (docs/ai-control.md): the sticky
  // per-request choice overrides the per-family payload policy, capability
  // classes gate the thinking wire control (protocol/model/CLI), and the
  // AiViewModel string surface stays reactive for the composer control.
  void perRequestThinkingChoiceAndUnsupportedState();
  void anthropicThinkingOnlyTruncationSurfacesStopReason();
  void anthropicMergesConsecutiveUserTurnsAfterFailedTurn();
  void openAiReasoningOnlyTurnSurfacesDiagnostic();
  void jsonResponsesSurfaceStatusSnippetAndKeepThinking();
  void nativeAiRuntimeAllowsKeylessLoopbackOnly();
  void nativeAiRuntimeAcceptsChunkedJson_data();
  void nativeAiRuntimeAcceptsChunkedJson();
  void nativeAiRuntimeExecutesMultiTurnToolLoopInProcess();
  // AiMessageListModel contract: streaming deltas are dataChanged-only
  // in-place row updates (never reset/insert), and finalize clears the
  // streaming flag through dataChanged -- the ChatSidebar ListView relies on
  // this to stay pinned without rebuilding delegates per token.
  void aiMessageModelStreamsDeltasInPlaceWithoutReset();
  // Live process experience: thinking deltas stream into a collapsible row,
  // tool argument drafts open a live card that the finalized tool_use event
  // upgrades IN PLACE (no duplicate card), and the activity phase walks
  // connecting -> thinking -> drafting -> executing -> streaming -> idle.
  void streamingThinkingAndToolDraftLifecycleAnthropic();
  void streamingReasoningAndToolDraftOpenAi();
  void cancelTurnCleansUpDraftingAndThinkingState();
  void nativeAiRuntimeGatesDestructiveToolsOnPermission();
  void nativeAiRuntimeCancelTurnAbortsCleanly();
  // AI Parametric CAD (build123d + OpenCASCADE B-Rep) tests:
  void cadToolsGracefulDegradationWhenUnconfigured();
#ifdef Q_OS_MACOS
  void cadToolsRejectUnsafeScriptsAndReportErrors();
  void cadToolsBuildUpdateUndoRoundTrip();
  void cadBuildTimelineReplayAndSafetyGuards();
#endif
#ifdef Q_OS_WIN
  void cadSandboxRejectsWithoutLaunchingRuntime_data();
  void cadSandboxRejectsWithoutLaunchingRuntime();
#endif
  void cadQuadViewMultimodalContract();
#ifdef Q_OS_MACOS
  void nativeAiRuntimeFallsBackFromVisionToTextOnHttp400();
#endif
  void nativeAiRuntimeReportsRejectedReferenceOnHttp400();
  void cadThreejsEngineSchemaAndSerializationRoundTrip();
  // 本机官方 CLI 后端（codex / claude / agy，docs/ai-control.md）：NDJSON 流解析、
  // 工具信封协议、注入式 CliProcessRunner 多轮执行与取消、免 API Key 配置。
  void cliNdjsonParserCodexClaudeAgy();
  void cliNdjsonParserCodexClaudeAgy_agyEventFrames();
  void cliNdjsonParserCodexClaudeAgy_proxyEnvHelpers();
  void cliBackendMultiTurnToolExecutionAndCancel();
  void cliProtocolConfiguredWithoutApiKey();

  // 方案 1: asynchronous non-blocking CAD execution + smart staging card.
  // The CAD sandbox runs off the GUI thread via executeScriptAsync; an empty
  // target plate auto-imports (staged=false), a busy plate stages a
  // cad_stage confirmation card and resolves it via placeStagedCadModel /
  // dismissStagedCadModel without touching the existing selection.
  void codexReferenceAttachments();
  void referenceDraftLifecycle();
  void referenceCadRoundTrip();
  void nativeAiRuntimeRunsCadBuildAsyncOnEmptyPlate();
  void cadStagingCardPlacementRoundTrip();
  void cadStagingNewPlateAndDismissRoundTrip();
#ifdef Q_OS_MACOS
  // Placed staging records retain their script and can rebuild real geometry.
  void cadStagingCardScriptRebuildRoundTrip();
#endif
  // 真实 3MF 双同名不同网格：保存→重开后每条记录按保存索引各归各位
  // （改名/重名都不串），修改指定 cadId 只动自己的对象。
  void cad3mfDuplicateNamesBindIndependently_data();
  void cad3mfDuplicateNamesBindIndependently();
  // 删除原件后同名替换：记录拒绝重绑、update 拒绝、序列化剔除；
  // restore/清空推进 epoch 使在途异步请求失效。
  void cadDeletedOriginalRejectsSameNameRebind();
  // 打印失败照片排障 (informed photo submission, docs/ai-control.md): local
  // fixture images only, injected sender, zero real network. Request
  // contract + structured diagnosis parse; honest capability/error/cancel
  // paths; consent -> diagnosis -> slice_doctor card round trip incl. the
  // atomic doctor transaction (re-validation, single-step undo, stale and
  // invalid-key refusals).
  void photoDiagnosisRequestContractAndStructuredResult();
  void photoDiagnosisCapabilityAndErrorPaths();
  void photoTroubleshootCardsConsentDoctorApply();

  // 切片医生产品接线 (SliceDoctorController): pre-slice preflight publishes
  // an offline before/after report card grounded in the live config; a
  // config error surfaces as a blocking finding; the audit stage stays
  // quiet without a real slice result (no fabricated reports).
  void sliceDoctorControllerPreflightCard();
  // 对话生命周期契约：关闭 AI 即关闭并清除对话，迟到的助手回调不得污染。
  void aiConversationLifecycleContract();

  // 切片医生竞态与状态修复（独立补丁的行为验证）：真实切片→审计→正确
  // 盘号/resultId；同盘重切时在途审计被取代而非丢弃；失败先于体检完成
  // 仍能发布；清空后重放完成事件时补测切前段。
  void sliceDoctorAuditOnRealSlice();
  void sliceDoctorReSliceSupersedesInFlightAudit();
  void sliceDoctorFailureBeforePreflightPublishes();
  void sliceDoctorBackfillsMissingPreSliceOnCompletion();
  // W3 独立补丁：双盘真实切片任务 — 按盘坐标（盘原点平移）、每盘几何
  // 签名、非当前盘不误判过期、复用不重物化。依赖控制器侧的按盘坐标/
  // 每盘签名改动与 SliceService::activeSlicePlateIndices() 集成后实跑。
  void sliceDoctorTwoPlateTaskCoordinatesAndReuse();

 private:
  void resetSingleModel();
  std::unique_ptr<PresetService> preset_;
  std::unique_ptr<ProjectService> project_;
  std::unique_ptr<SliceService> slice_;
  std::unique_ptr<ConfigViewModel> config_;
  std::unique_ptr<EditorViewModel> editor_;
  std::unique_ptr<UndoRedoManager> undo_;
  std::unique_ptr<OWzx::CadParametricService> cad_;
  std::unique_ptr<OWzx::AppToolRegistry> registry_;
};

#ifdef Q_OS_WIN
void AppToolTests::concurrentCrashDiagnosticsDoNotWaitForDbgHelp() {
  using CrashHandlerWin::detail::DbgHelpGuard;
  QSemaphore finished;
  bool headerOnly = false;
  bool returnedWhileBusy = false;
  std::thread peer;
  {
    DbgHelpGuard owner;
    QVERIFY(owner.acquired());
    {
      DbgHelpGuard nested;
      QVERIFY(nested.nested() && !nested.acquired());
    }
    peer = std::thread([&] {
      DbgHelpGuard other;
      DbgHelpGuard nested;
      headerOnly = !other.nested() && !other.acquired()
                   && nested.nested() && !nested.acquired();
      finished.release();
    });
    returnedWhileBusy = finished.tryAcquire(1, 3000);
  }
  peer.join();
  QVERIFY(returnedWhileBusy);
  QVERIFY(headerOnly);
  DbgHelpGuard next;
  QVERIFY(next.acquired());
}
#endif

void AppToolTests::initTestCase() {
  static QTemporaryDir settingsDir;
  QVERIFY(installIsolatedTestProfile(settingsDir));
  // Q13: this suite used to die with a silent import-period heap corruption
  // (non-blocking yellow in verify since 2026-08-31) because nothing could
  // attribute a crash. Install the same fail-fast/unhandled handlers the app
  // uses so any future crash writes build/crash_dumps/crash_stack.log + a
  // minidump instead of exiting silently. CrashHandlerWin is built under
  // if(WIN32) in CMakeLists (mirrors main_qml.cpp:491).
#ifdef Q_OS_WIN
  CrashHandlerWin::install(QCoreApplication::applicationDirPath() +
                           QStringLiteral("/crash_dumps"));
#endif

  QVERIFY2(QFileInfo::exists(kStlPath),
           qPrintable(QStringLiteral("Test STL not found: %1").arg(kStlPath)));

  preset_ = std::make_unique<PresetService>();
  project_ = std::make_unique<ProjectService>();
  slice_ = std::make_unique<SliceService>(project_.get());
  config_ = std::make_unique<ConfigViewModel>(preset_.get(), project_.get());
  editor_ = std::make_unique<EditorViewModel>(project_.get(), slice_.get());
  // BackendContext injects this in the app; without it delete/duplicate are
  // not undoable and the undo-tool assertions below would be vacuous.
  undo_ = std::make_unique<UndoRedoManager>();
  editor_->setUndoRedoManager(undo_.get());
  cad_ = std::make_unique<OWzx::CadParametricService>(project_.get());
  editor_->bindCadParametricService(cad_.get());
  registry_ = std::make_unique<OWzx::AppToolRegistry>(
      project_.get(), slice_.get(), config_.get(), editor_.get(),
      nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
      cad_.get());

  // Load one real model so the scene/config tools have live state.
  QSignalSpy loadSpy(project_.get(), &ProjectService::loadFinished);
  QVERIFY(project_->loadFile(kStlPath));
  QVERIFY2(loadSpy.isValid(), "loadFinished spy must be valid");
  QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
  QVERIFY(project_->modelCount() >= 1);
}

void AppToolTests::cleanupTestCase() {
  registry_.reset();
  cad_.reset();
  editor_.reset();
  undo_.reset();
  config_.reset();
  slice_.reset();
  project_.reset();
  preset_.reset();
}

void AppToolTests::sliceRecommendationUsesActivePlateWithoutWriting()
{
  PresetService presets;
  ProjectService project;
  SliceService slice(&project);
  ConfigViewModel config(&presets, &project);
  EditorViewModel editor(&project, &slice);
  OWzx::AppToolRegistry registry(&project, &slice, &config, &editor);
  const QString printer = QStringLiteral("Creality K1C 0.4 nozzle");
  const QString abs = QStringLiteral("Generic ABS @K1C-all");
  config.setCurrentPrinterPreset(printer);
  config.setCurrentFilamentPreset(abs);
  QCOMPARE(config.currentPrinterPreset(), printer);
  QCOMPARE(config.currentFilamentPreset(), abs);
  QSignalSpy loaded(&project, &ProjectService::loadFinished);
  QVERIFY(project.loadFile(QStringLiteral(QT_TESTCASE_SOURCEDIR)
                           + QStringLiteral("/tests/test_models/RecommendationLedge.stl")));
  QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 10000);
  QVERIFY(loaded.first().first().toBool());
  QVERIFY(project.setPlateBedType(0, Slic3r::btPTE));
  const auto before = config.mergedConfigValues();
  const auto state = project.projectStateFingerprint();

  QList<OWzx::AppToolResult> results;
  const auto collect = [&](OWzx::AppToolResult result) { results.append(std::move(result)); };
  const QString tool = QStringLiteral("recommend_slice_parameters");
  registry.executeAsync(tool, {{"goal", "overhang"}}, collect);
  QTRY_COMPARE(results.size(), 1);
  QVERIFY2(results.last().ok, qPrintable(results.last().error));
  QVERIFY2(results.last().data.value("status").toString() == QStringLiteral("recommendation"),
           qPrintable(results.last().data.value("reason").toString()));
  const auto geometry = results.last().data.value("geometry").toObject();
  QCOMPARE(geometry.value("overhang_risk"), QJsonValue(true));
  QCOMPARE(geometry.value("contact_insufficient"), QJsonValue(true));
  const auto proposed = results.last().data.value("processSettings").toObject();
  QCOMPARE(proposed.value("enable_support").toString(), QStringLiteral("1"));
  QCOMPARE(proposed.value("brim_type").toString(), QStringLiteral("outer_only"));
  QCOMPARE(results.last().data.value("applied"), QJsonValue(false));
  QCOMPARE(config.mergedConfigValues(), before);
  QCOMPARE(project.projectStateFingerprint(), state);
  QVERIFY(!slice.slicing());

  using Runtime = OWzx::NativeAiAgentRuntime;
  Runtime runtime(&registry);
  Runtime::Config endpoint;
  endpoint.model = QStringLiteral("test-local-model");
  endpoint.localOllama = true;
  endpoint.baseUrl = QStringLiteral("http://127.0.0.1:12432");
  runtime.configure(endpoint);
  QVERIFY(runtime.start());
  Runtime::FinishedCallback finish;
  Runtime::ChunkCallback chunk;
  QJsonObject payload;
  int requests = 0;
  runtime.setRequestSenderForTest([&](auto, auto, auto body, auto data, auto done) {
    ++requests;
    payload = QJsonDocument::fromJson(body).object();
    chunk = std::move(data);
    finish = std::move(done);
    return [] {};
  });
  const auto reply = [&](const QString &message) {
    auto done = std::move(finish);
    chunk(QJsonDocument(QJsonObject{{"done", true},
        {"message", QJsonObject{{"content", message}}}}).toJson());
    done(200, {});
  };
  QSignalSpy permissions(&runtime, &Runtime::permissionRequested);
  QSignalSpy completed(&runtime, &Runtime::toolUseFinished);
  QSignalSpy turn(&runtime, &Runtime::turnFinished);
  QVERIFY(runtime.sendMessage(QStringLiteral("给当前盘推荐处理悬垂的切片参数")));
  const auto actions = payload.value("format").toObject().value("properties").toObject()
      .value("action").toObject().value("enum").toArray();
  QVERIFY(actions.contains(tool));
  reply(QStringLiteral(R"({"action":"recommend_slice_parameters","reply":""})"));
  QTRY_COMPARE(requests, 2);
  reply(QStringLiteral(R"({"goal":"overhang"})"));
  QTRY_COMPARE(completed.size(), 1);
  QVERIFY(completed.first().at(1).toBool());
  const auto toolResult = QJsonDocument::fromJson(completed.first().at(2).toString().toUtf8()).object();
  QCOMPARE(toolResult.value("processSettings").toObject(), proposed);
  QVERIFY(permissions.isEmpty());
  QTRY_COMPARE(requests, 3);
  reply(QStringLiteral(R"({"action":"answer","reply":"建议启用自动支撑和外沿。"})"));
  QTRY_COMPARE(turn.size(), 1);
  QVERIFY(!turn.first().first().toBool());
  QCOMPARE(config.mergedConfigValues(), before);
  QCOMPARE(project.projectStateFingerprint(), state);

  registry.executeAsync(tool, {{"goal", "speed"}, {"overhang_risk", true}}, collect);
  QCOMPARE(results.size(), 2);
  QVERIFY(!results.last().ok);

  QVERIFY(project.addPlate());
  QVERIFY(project.setCurrentPlateIndex(1));
  QVERIFY(project.setPlateBedType(1, Slic3r::btPTE));
  registry.executeAsync(tool, {{"goal", "overhang"}}, collect);
  QTRY_COMPARE(results.size(), 3);
  QCOMPARE(results.last().data.value("status").toString(), QStringLiteral("recommendation"));
  const auto unknown = results.last().data.value("geometry").toObject();
  QVERIFY(unknown.value("overhang_risk").isNull());
  QVERIFY(unknown.value("contact_insufficient").isNull());
  QCOMPARE(results.last().data.value("processSettings").toObject().value("enable_support").toString(),
           QStringLiteral("0"));
}

void AppToolTests::toolDefinitionsExposeSchemaForEveryTool() {
  const QJsonArray defs = registry_->toolDefinitions();
  QVERIFY2(defs.size() >= 20, "expected at least 20 tools exposed");
  QSet<QString> names;
  for (const QJsonValue &v : defs) {
    const QJsonObject d = v.toObject();
    const QString name = d.value(QStringLiteral("name")).toString();
    QVERIFY2(!name.isEmpty(), "every tool must have a name");
    QVERIFY2(!names.contains(name), qPrintable(QStringLiteral("duplicate tool name: %1").arg(name)));
    names.insert(name);
    QVERIFY2(d.value(QStringLiteral("description")).toString().size() > 10,
             "every tool must carry a useful description");
    const QJsonObject schema = d.value(QStringLiteral("inputSchema")).toObject();
    QCOMPARE(schema.value(QStringLiteral("type")).toString(), QStringLiteral("object"));
    QVERIFY2(schema.contains(QStringLiteral("properties")),
             "inputSchema must declare properties");

    // GLM's Anthropic-compatible endpoint rejects union type strings such as
    // "string|number" with API error 1210 (claude.exe forwards our schemas
    // verbatim). Every declared property type must be a concrete JSON-Schema
    // simple type, recursively into nested objects.
    static const QSet<QString> kValidTypes = {
        QStringLiteral("object"), QStringLiteral("string"),
        QStringLiteral("number"), QStringLiteral("integer"),
        QStringLiteral("boolean"), QStringLiteral("array")};
    std::function<void(const QJsonObject &)> checkProps = [&](const QJsonObject &props) {
      for (auto it = props.begin(); it != props.end(); ++it) {
        const QJsonObject p = it.value().toObject();
        const QString t = p.value(QStringLiteral("type")).toString();
        QVERIFY2(!t.contains(QLatin1Char('|')),
                 qPrintable(QStringLiteral("union type in %1.%2: %3").arg(name, it.key(), t)));
        QVERIFY2(kValidTypes.contains(t),
                 qPrintable(QStringLiteral("invalid type in %1.%2: %3").arg(name, it.key(), t)));
        if (t == QLatin1String("object"))
          checkProps(p.value(QStringLiteral("properties")).toObject());
      }
    };
    checkProps(schema.value(QStringLiteral("properties")).toObject());
  }
  // Core coverage: visible + invisible control both present.
  for (const char *expected :
       {"get_app_state", "get_scene", "list_config_keys", "set_config_value",
        "slice_plate", "export_gcode", "switch_page", "undo", "clear_project",
        "select_plate", "create_plate", "delete_plate", "move_objects_to_plate",
        "cad_build_parametric", "cad_update_params", "cad_get_parametric_info"}) {
    QVERIFY2(registry_->hasTool(QString::fromLatin1(expected)),
             qPrintable(QStringLiteral("missing core tool: %1").arg(expected)));
  }
}

void AppToolTests::unknownToolAndBadArgsFailCleanly() {
  const OWzx::AppToolResult r = registry_->execute(
      QStringLiteral("definitely_not_a_tool"), {});
  QVERIFY2(!r.ok, "unknown tool must fail");
  QVERIFY(r.error.contains(QStringLiteral("Unknown tool")));
  QVERIFY(!registry_->hasTool(QStringLiteral("definitely_not_a_tool")));

  // Out-of-range object index on get_object_info.
  const OWzx::AppToolResult bad = registry_->execute(
      QStringLiteral("get_object_info"),
      QJsonObject{{QStringLiteral("index"), 9999}});
  QVERIFY2(!bad.ok, "out-of-range index must fail");
}

void AppToolTests::appStateSceneObjectInfoRoundTrip() {
  const OWzx::AppToolResult state =
      registry_->execute(QStringLiteral("get_app_state"), {});
  QVERIFY2(state.ok, "get_app_state must succeed");
  QVERIFY(state.data.value(QStringLiteral("objectCount")).toInt() >= 1);
  QVERIFY(!state.data.value(QStringLiteral("projectName")).toString().isEmpty());
  QVERIFY(state.data.contains(QStringLiteral("slice")));
  // Headless: no UI provider wired -> currentPage must be absent, and the UI
  // tools must fail with the documented "unavailable" error.
  QVERIFY(!state.data.contains(QStringLiteral("currentPage")));
  const OWzx::AppToolResult page = registry_->execute(
      QStringLiteral("switch_page"),
      QJsonObject{{QStringLiteral("page"), QStringLiteral("prepare")}});
  QVERIFY2(!page.ok, "switch_page must fail without a UI provider");
  QVERIFY(page.error.contains(QStringLiteral("headless")));

  const OWzx::AppToolResult scene =
      registry_->execute(QStringLiteral("get_scene"), {});
  QVERIFY2(scene.ok, "get_scene must succeed");
  const QJsonArray objects = scene.data.value(QStringLiteral("objects")).toArray();
  QVERIFY2(objects.size() >= 1, "scene must list the loaded object");
  const QJsonObject first = objects.at(0).toObject();
  QVERIFY(!first.value(QStringLiteral("name")).toString().isEmpty());
  QVERIFY(first.contains(QStringLiteral("position")));
  QVERIFY(first.contains(QStringLiteral("plateIndex")));
  QVERIFY(first.contains(QStringLiteral("printable")));

  const OWzx::AppToolResult info = registry_->execute(
      QStringLiteral("get_object_info"),
      QJsonObject{{QStringLiteral("index"), 0}});
  QVERIFY2(info.ok, "get_object_info must succeed for index 0");
  QVERIFY(info.data.contains(QStringLiteral("volumes")));
#ifdef HAS_LIBSLIC3R
  QVERIFY(info.data.value(QStringLiteral("triangleCount")).toInt() > 0);
#endif

  const OWzx::AppToolResult plates =
      registry_->execute(QStringLiteral("get_plate_info"), {});
  QVERIFY2(plates.ok, "get_plate_info must succeed");
  const QJsonArray plateArr =
      plates.data.value(QStringLiteral("plates")).toArray();
  QVERIFY2(plateArr.size() >= 1, "at least one plate must exist");
  const QJsonObject plate0 = plateArr.at(0).toObject();
  QVERIFY(plate0.value(QStringLiteral("objectIndices")).toArray().size() >= 1);
  QVERIFY(plate0.contains(QStringLiteral("readyForSlice")));

  const OWzx::AppToolResult sliceStatus =
      registry_->execute(QStringLiteral("get_slice_status"), {});
  QVERIFY2(sliceStatus.ok, "get_slice_status must succeed");
}

void AppToolTests::configListAndSetValueRoundTrip() {
  const OWzx::AppToolResult listing = registry_->execute(
      QStringLiteral("list_config_keys"),
      QJsonObject{{QStringLiteral("filter"), QStringLiteral("wall_loops")}});
  QVERIFY2(listing.ok, "list_config_keys must succeed");
  const QJsonArray keys = listing.data.value(QStringLiteral("keys")).toArray();
  QVERIFY2(keys.size() >= 1,
           "wall_loops must be discoverable via list_config_keys");
  const QJsonObject first = keys.at(0).toObject();
  QVERIFY(!first.value(QStringLiteral("key")).toString().isEmpty());
  QVERIFY(first.contains(QStringLiteral("currentValue")));
  QVERIFY(!first.value(QStringLiteral("tier")).toString().isEmpty());

  // Write through the same pipeline the settings UI uses.
  const OWzx::AppToolResult write = registry_->execute(
      QStringLiteral("set_config_value"),
      QJsonObject{{QStringLiteral("key"), QStringLiteral("wall_loops")},
                  {QStringLiteral("value"), 4}});
  QVERIFY2(write.ok, qPrintable(QStringLiteral("set_config_value failed: %1").arg(write.error)));

  // Read back through list_config_keys.
  const OWzx::AppToolResult after = registry_->execute(
      QStringLiteral("list_config_keys"),
      QJsonObject{{QStringLiteral("filter"), QStringLiteral("wall_loops")}});
  const QJsonValue current = after.data.value(QStringLiteral("keys")).toArray().at(0)
                                 .toObject().value(QStringLiteral("currentValue"));
  const QString asString = current.toString();
  QVERIFY2(asString == QLatin1String("4") ||
               QString::number(current.toInt()) == QLatin1String("4"),
           qPrintable(QStringLiteral("wall_loops should now be 4, got %1")
                          .arg(QString::fromUtf8(QJsonDocument(QJsonArray{current})
                                                     .toJson()))));

  // Unknown key fails with guidance.
  const OWzx::AppToolResult bad = registry_->execute(
      QStringLiteral("set_config_value"),
      QJsonObject{{QStringLiteral("key"), QStringLiteral("not_a_real_key_xyz")},
                  {QStringLiteral("value"), 1}});
  QVERIFY2(!bad.ok, "unknown config key must fail");
  QVERIFY(bad.error.contains(QStringLiteral("list_config_keys")));
}

void AppToolTests::transformDuplicateDeleteRoundTrip() {
  const int countBefore = project_->modelCount();

  const OWzx::AppToolResult dup = registry_->execute(
      QStringLiteral("duplicate_object"),
      QJsonObject{{QStringLiteral("index"), 0}});
  QVERIFY2(dup.ok, "duplicate_object must succeed");
  const int newIndex = dup.data.value(QStringLiteral("newIndex")).toInt();
  QVERIFY(newIndex >= 0);
  QCOMPARE(project_->modelCount(), countBefore + 1);

  const OWzx::AppToolResult moved = registry_->execute(
      QStringLiteral("set_object_transform"),
      QJsonObject{{QStringLiteral("index"), newIndex},
                  {QStringLiteral("position"),
                   QJsonObject{{QStringLiteral("x"), 50.0},
                               {QStringLiteral("y"), 0.0},
                               {QStringLiteral("z"), 50.0}}}});
  QVERIFY2(moved.ok, "set_object_transform must succeed");
  QCOMPARE(moved.data.value(QStringLiteral("position")).toObject()
               .value(QStringLiteral("x")).toDouble(), 50.0);

  const OWzx::AppToolResult sel = registry_->execute(
      QStringLiteral("select_object"),
      QJsonObject{{QStringLiteral("index"), newIndex}});
  QVERIFY2(sel.ok, "select_object must succeed");
  QCOMPARE(sel.data.value(QStringLiteral("selectedSourceIndex")).toInt(),
           newIndex);
  QCOMPARE(editor_->selectedSourceObjectIndex(), newIndex);

  const OWzx::AppToolResult del = registry_->execute(
      QStringLiteral("delete_object"),
      QJsonObject{{QStringLiteral("index"), newIndex}});
  QVERIFY2(del.ok, "delete_object must succeed");
  QCOMPARE(project_->modelCount(), countBefore);

  // The delete went through the undo stack — undo must restore it.
  const OWzx::AppToolResult undo = registry_->execute(QStringLiteral("undo"), {});
  QVERIFY2(undo.ok, "undo must succeed");
  QCOMPARE(project_->modelCount(), countBefore + 1);
  registry_->execute(QStringLiteral("redo"), {});  // restore cleaned state

  const OWzx::AppToolResult arranged = registry_->execute(
      QStringLiteral("arrange_objects"),
      QJsonObject{{QStringLiteral("spacingMm"), 10.0}});
  QVERIFY2(arranged.ok, "arrange_objects must succeed through the bed-shape path");
}

void AppToolTests::plateToolsRoundTrip() {
  // The fixture above never adds plates: loadFile starts with exactly one.
  const int platesBefore = project_->plateCount();
  QCOMPARE(platesBefore, 1);
  const int srcPlate = project_->plateIndexForObject(0);
  QCOMPARE(srcPlate, 0);

  // create_plate appends at the end through the undoable VM flow.
  const OWzx::AppToolResult added =
      registry_->execute(QStringLiteral("create_plate"), {});
  QVERIFY2(added.ok, qPrintable(QStringLiteral("create_plate failed: %1").arg(added.error)));
  const int newPlate = added.data.value(QStringLiteral("plateIndex")).toInt();
  QCOMPARE(newPlate, platesBefore);
  QCOMPARE(project_->plateCount(), platesBefore + 1);

  // select_plate switches the current plate; out-of-range index fails.
  const OWzx::AppToolResult sel = registry_->execute(
      QStringLiteral("select_plate"),
      QJsonObject{{QStringLiteral("plateIndex"), newPlate}});
  QVERIFY2(sel.ok, qPrintable(QStringLiteral("select_plate failed: %1").arg(sel.error)));
  QCOMPARE(project_->currentPlateIndex(), newPlate);
  const OWzx::AppToolResult badSel = registry_->execute(
      QStringLiteral("select_plate"),
      QJsonObject{{QStringLiteral("plateIndex"), 999}});
  QVERIFY2(!badSel.ok, "select_plate must reject out-of-range plates");

  // move_objects_to_plate: membership follows AND the world position is
  // translated by the plate-grid offset delta so the target stays slice-ready.
  const QVector3D posBefore = project_->objectPosition(0);
  const OWzx::AppToolResult move = registry_->execute(
      QStringLiteral("move_objects_to_plate"),
      QJsonObject{{QStringLiteral("indices"), QJsonArray{0}},
                  {QStringLiteral("plateIndex"), newPlate}});
  QVERIFY2(move.ok, qPrintable(QStringLiteral("move_objects_to_plate failed: %1").arg(move.error)));
  QCOMPARE(project_->plateIndexForObject(0), newPlate);
  QCOMPARE(move.data.value(QStringLiteral("movedCount")).toInt(), 1);
  QVERIFY2(project_->isPlateReadyForSlice(newPlate),
           "moved member must leave the target plate slice-ready");
  {
    const OWzx::PartPlateList *plates = project_->plateListConst();
    const int count = project_->plateCount();
    // Same extent priority as the tool: VM bedWidth/bedDepth (renderer grid
    // source), plate-list size only as fallback.
    double w = double(editor_->bedWidth());
    double d = double(editor_->bedDepth());
    if (w <= 0.0) w = double(plates->plateWidth());
    if (d <= 0.0) d = double(plates->plateDepth());
    double sx = 0, sy = 0, dx = 0, dy = 0;
    OWzx::PartPlateGridLayout::gridOffset(srcPlate, count, w, d, &sx, &sy);
    OWzx::PartPlateGridLayout::gridOffset(newPlate, count, w, d, &dx, &dy);
    QVERIFY2((dx - sx) != 0.0 || (dy - sy) != 0.0,
             "plates 0->1 must exercise a non-zero grid delta");
    const QVector3D posAfter = project_->objectPosition(0);
    QVERIFY2(qAbs(posAfter.x() - (posBefore.x() + (dx - sx))) < 0.001,
             "position X must follow the plate-grid offset delta");
    QVERIFY2(qAbs(posAfter.z() - (posBefore.z() + (dy - sy))) < 0.001,
             "position Z must follow the plate-grid offset delta");
  }

  // Idempotent re-move of the same index reports movedCount 0 but stays ok.
  const OWzx::AppToolResult again = registry_->execute(
      QStringLiteral("move_objects_to_plate"),
      QJsonObject{{QStringLiteral("indices"), QJsonArray{0}},
                  {QStringLiteral("plateIndex"), newPlate}});
  QVERIFY2(again.ok, "moving an object already on the target must stay ok");
  QCOMPARE(again.data.value(QStringLiteral("movedCount")).toInt(), 0);

  // Bad gates: empty indices / out-of-range index / out-of-range plate.
  QVERIFY2(!registry_->execute(
               QStringLiteral("move_objects_to_plate"),
               QJsonObject{{QStringLiteral("indices"), QJsonArray{}},
                           {QStringLiteral("plateIndex"), 0}}).ok,
           "empty indices must fail");
  QVERIFY2(!registry_->execute(
               QStringLiteral("move_objects_to_plate"),
               QJsonObject{{QStringLiteral("indices"), QJsonArray{999}},
                           {QStringLiteral("plateIndex"), 0}}).ok,
           "out-of-range index must fail");
  QVERIFY2(!registry_->execute(
               QStringLiteral("move_objects_to_plate"),
               QJsonObject{{QStringLiteral("indices"), QJsonArray{0}},
                           {QStringLiteral("plateIndex"), 999}}).ok,
           "out-of-range plate must fail");

  // Move back so the delete below leaves the fixture's object intact.
  QVERIFY2(registry_->execute(
               QStringLiteral("move_objects_to_plate"),
               QJsonObject{{QStringLiteral("indices"), QJsonArray{0}},
                           {QStringLiteral("plateIndex"), srcPlate}}).ok,
           "move back must succeed");
  QCOMPARE(project_->plateIndexForObject(0), srcPlate);

  // delete_plate removes the extra plate; the last remaining plate is protected.
  const OWzx::AppToolResult del = registry_->execute(
      QStringLiteral("delete_plate"),
      QJsonObject{{QStringLiteral("plateIndex"), newPlate}});
  QVERIFY2(del.ok, qPrintable(QStringLiteral("delete_plate failed: %1").arg(del.error)));
  QCOMPARE(project_->plateCount(), platesBefore);
  const OWzx::AppToolResult delLast = registry_->execute(
      QStringLiteral("delete_plate"),
      QJsonObject{{QStringLiteral("plateIndex"), 0}});
  QVERIFY2(!delLast.ok, "the last remaining plate must not be deletable");
}

void AppToolTests::sliceGatesRejectInvalidRequests() {
  const OWzx::AppToolResult badPlate = registry_->execute(
      QStringLiteral("slice_plate"),
      QJsonObject{{QStringLiteral("plateIndex"), 999}});
  QVERIFY2(!badPlate.ok, "slice_plate must reject out-of-range plate");
  QVERIFY(badPlate.error.contains(QStringLiteral("out of range")));

  const OWzx::AppToolResult noResult = registry_->execute(
      QStringLiteral("export_gcode"),
      QJsonObject{{QStringLiteral("path"), QDir::temp().filePath(QStringLiteral("ai_never.gcode"))},
                  {QStringLiteral("plateIndex"), 0}});
  QVERIFY2(!noResult.ok, "export_gcode must reject a plate without a slice result");

  const OWzx::AppToolResult loadMissing = registry_->execute(
      QStringLiteral("load_model"),
      QJsonObject{{QStringLiteral("path"), QStringLiteral("Z:/no/such/file.stl")}});
  QVERIFY2(!loadMissing.ok, "load_model must reject a missing file");
}

void AppToolTests::mcpServerInitializeListAndCall() {
  OWzx::McpHttpServer server(registry_.get());
  QVERIFY2(server.start(/*port=*/0, kTestToken),
           "server must bind an ephemeral loopback port");
  const quint16 port = server.port();
  QVERIFY(port > 0);

  const QByteArray auth = "Bearer " + kTestToken.toUtf8();

  // initialize handshake
  const HttpResult init = httpPost(
      port, "POST", "/mcp",
      QJsonDocument(jsonRpcRequest(QStringLiteral("initialize"),
                                   QJsonObject{{QStringLiteral("protocolVersion"),
                                                QStringLiteral("2025-06-18")}},
                                   1))
          .toJson(QJsonDocument::Compact),
      auth);
  QCOMPARE(init.status, 200);
  const QJsonObject initBody = QJsonDocument::fromJson(init.body).object();
  QCOMPARE(initBody.value(QStringLiteral("id")).toInt(), 1);
  const QJsonObject initResult = initBody.value(QStringLiteral("result")).toObject();
  QCOMPARE(initResult.value(QStringLiteral("protocolVersion")).toString(),
           QStringLiteral("2025-06-18"));
  QCOMPARE(initResult.value(QStringLiteral("serverInfo")).toObject()
               .value(QStringLiteral("name")).toString(),
           QStringLiteral("owzx-slicer"));
  QVERIFY(initResult.contains(QStringLiteral("capabilities")));

  // notifications (no id) are accepted with 202 and no body
  QJsonObject notif;
  notif.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
  notif.insert(QStringLiteral("method"), QStringLiteral("notifications/initialized"));
  const HttpResult notifRes = httpPost(
      port, "POST", "/mcp",
      QJsonDocument(notif).toJson(QJsonDocument::Compact), auth);
  QCOMPARE(notifRes.status, 202);

  // tools/list mirrors the registry definitions
  const HttpResult list = httpPost(
      port, "POST", "/mcp",
      QJsonDocument(jsonRpcRequest(QStringLiteral("tools/list"), {}, 2))
          .toJson(QJsonDocument::Compact),
      auth);
  QCOMPARE(list.status, 200);
  const QJsonArray listed = QJsonDocument::fromJson(list.body)
                                .object().value(QStringLiteral("result"))
                                .toObject().value(QStringLiteral("tools")).toArray();
  QCOMPARE(listed.size(), registry_->tools().size());

  // tools/call runs a real tool against the live stack
  const HttpResult call = httpPost(
      port, "POST", "/mcp",
      QJsonDocument(jsonRpcRequest(
                        QStringLiteral("tools/call"),
                        QJsonObject{{QStringLiteral("name"), QStringLiteral("get_app_state")},
                                    {QStringLiteral("arguments"), QJsonObject{}}},
                        3))
          .toJson(QJsonDocument::Compact),
      auth);
  QCOMPARE(call.status, 200);
  const QJsonObject callResult = QJsonDocument::fromJson(call.body)
                                     .object().value(QStringLiteral("result")).toObject();
  QCOMPARE(callResult.value(QStringLiteral("isError")).toBool(), false);
  const QString text = callResult.value(QStringLiteral("content")).toArray().at(0)
                           .toObject().value(QStringLiteral("text")).toString();
  const QJsonObject toolPayload = QJsonDocument::fromJson(text.toUtf8()).object();
  QVERIFY2(toolPayload.value(QStringLiteral("ok")).toBool() == true,
           "tool payload envelope must carry ok:true");
  QVERIFY(toolPayload.value(QStringLiteral("objectCount")).toInt() >= 1);
}

void AppToolTests::mcpApprovalAndPreferenceIsolation() {
  ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  const QString secret = QStringLiteral("fixture-mcp-secret-71");
  SettingsViewModel settings;
  settings.setAiBaseUrl(QStringLiteral("https://model.invalid/?q=") + secret);
  settings.setAiApiKey(secret);
  settings.setProperty("privateSetting", secret);
  QSettings().setValue("aiControl/token", secret);

  struct Host final : OWzx::AppToolUiProvider {
    bool switchPage(int) override { return false; }
    bool toggleSidebar() override { return false; }
    int currentPage() const override { return 0; }
    int attempts = 0;
    int commits = 0;
    bool succeed = false;
    QObject delivery;
    void saveProject(const QString &path, ProjectDone done, OWzx::ToolCallGuard guard) override {
      ++attempts;
      QTimer::singleShot(0, &delivery, [this, path, done, guard] {
        if (!guard())
          return;
        if (succeed)
          ++commits;
        done(succeed, path);
      });
    }
  } ui;
  OWzx::AppToolRegistry tools(project_.get(), slice_.get(), config_.get(), editor_.get(),
                             &ui, nullptr, nullptr, &settings);
  OWzx::McpHttpServer server(&tools);
  QVERIFY(server.start(0, kTestToken));
  const auto auth = "Bearer " + kTestToken.toUtf8();
  QSignalSpy log(&server, &OWzx::McpHttpServer::requestLogged);
  const auto call = [&](const QString &name, const QJsonObject &arguments) {
    const auto request = jsonRpcRequest("tools/call", {{"name", name}, {"arguments", arguments}}, 902);
    return httpPost(server.port(), "POST", "/mcp", QJsonDocument(request).toJson(), auth);
  };
  const auto check = [&](const HttpResult &reply, bool ok) {
    QCOMPARE(reply.status, 200);
    QVERIFY(!reply.body.contains(secret.toUtf8()));
    const auto result = QJsonDocument::fromJson(reply.body).object().value("result").toObject();
    QCOMPARE(result.value("isError"), QJsonValue(!ok));
    const auto content = result.value("content").toArray();
    QCOMPARE(content.size(), 1);
    const auto text = content.first().toObject().value("text").toString();
    QCOMPARE(QJsonDocument::fromJson(text.toUtf8()).object().value("ok"), QJsonValue(ok));
  };
  for (const QString &key : QStringList{"aiBaseUrl", "aiApiKey", "aiControlToken", "privateSetting", secret}) {
    check(call("get_preference", {{"name", key}}), false);
    check(call("set_preference", {{"name", key}, {"value", secret + "-attempt"}}), false);
  }
  QCOMPARE(settings.aiApiKey(), secret);
  check(call("set_preference", {{"name", "units"}, {"value", "1"}}), true);
  QCOMPARE(settings.units(), 1);
  check(call("get_preference", {{"name", "units"}}), true);
  check(call("reset_preferences", {{"confirmed", true}}), false);
  QCOMPARE(settings.units(), 1);
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const auto target = directory.filePath("approval.3mf");
  const QJsonObject args{{"path", target}};
  check(call("save_project", args), false);
  QCOMPARE(ui.attempts, 0);
  auto *gate = tools.externalConfirmation();
  QString lastId;
  QString details;
  bool approve = false;
  bool stop = false;
  bool hold = false;
  connect(gate, &OWzx::McpToolConfirmation::requested, &server,
          [&](const QString &id, const QString &, const QString &summary) {
    QVERIFY(gate->claim(id, &server));
    lastId = id;
    details = summary;
    if (hold)
      return;
    QTimer::singleShot(0, &server, [&, id] {
      if (stop)
        server.stop();
      gate->answer(id, approve, &server);
    });
  });
  check(call("save_project", args), false);
  QVERIFY(details.contains(target));
  QVERIFY(!lastId.isEmpty());
  QCOMPARE(ui.attempts, 0);
  approve = true;
  check(call("save_project", args), false); // Terminal failure after approval.
  QCOMPARE(ui.attempts, 1);
  QCOMPARE(ui.commits, 0);
  ui.succeed = true;
  check(call("save_project", args), true);
  QCOMPARE(ui.attempts, 2);
  QCOMPARE(ui.commits, 1);
  gate->answer(lastId, true, &server);
  QCOMPARE(ui.attempts, 2);
  // Hold a real outstanding socket. Neither transport cancellation nor
  // closing the client may leave an executable approval behind.
  hold = true;
  QSignalSpy withdrawn(gate, &OWzx::McpToolConfirmation::withdrawn);
  for (const bool notify : {false, true}) {
    const auto previous = lastId;
    const auto body = QJsonDocument(jsonRpcRequest("tools/call",
        {{"name", "save_project"}, {"arguments", args}}, 903)).toJson();
    QTcpSocket client;
    client.connectToHost(QHostAddress::LocalHost, server.port());
    QTRY_COMPARE(client.state(), QAbstractSocket::ConnectedState);
    client.write("POST /mcp HTTP/1.1\r\nHost: localhost\r\nAuthorization: " + auth
                 + "\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\n\r\n" + body);
    QTRY_VERIFY(lastId != previous);
    if (notify) {
      const QJsonObject cancellation{{"jsonrpc", "2.0"}, {"method", "notifications/cancelled"},
                                     {"params", QJsonObject{{"requestId", 903}}}};
      QCOMPARE(httpPost(server.port(), "POST", "/mcp",
                        QJsonDocument(cancellation).toJson(), auth).status, 202);
    } else {
      client.abort();
    }
    QTRY_COMPARE(withdrawn.size(), 1);
    QCOMPARE(withdrawn.takeFirst().first().toString(), lastId);
    gate->answer(lastId, true, &server);
    QCOMPARE(ui.attempts, 2);
  }
  hold = false;
  stop = true;
  const auto aborted = call("save_project", args);
  QVERIFY(aborted.body.isEmpty());
  QVERIFY(!server.isActive());
  QCOMPARE(ui.attempts, 2);
  QVERIFY(!log.isEmpty());
  for (const auto &row : log)
    for (const auto &value : row)
      QVERIFY(!value.toString().contains(secret));
}

void AppToolTests::mcpServerAuthAndErrorRouting() {
  OWzx::McpHttpServer server(registry_.get());
  QVERIFY(server.start(0, kTestToken));
  const quint16 port = server.port();

  // Wrong token -> 401
  const HttpResult badAuth = httpPost(
      port, "POST", "/mcp",
      QJsonDocument(jsonRpcRequest(QStringLiteral("tools/list"), {}, 9))
          .toJson(QJsonDocument::Compact),
      "Bearer wrong-token");
  QCOMPARE(badAuth.status, 401);

  // Non-POST -> 405
  QCOMPARE(httpPost(port, "GET", "/mcp", {},
                    "Bearer " + kTestToken.toUtf8()).status, 405);
  // Wrong path -> 404
  QCOMPARE(httpPost(port, "POST", "/other", {},
                    "Bearer " + kTestToken.toUtf8()).status, 404);
  // Non-loopback Host header (DNS rebinding) -> 403
  QCOMPARE(httpPost(port, "POST", "/mcp", {},
                    "Bearer " + kTestToken.toUtf8(),
                    /*hostOverride=*/"evil.example.com").status, 403);

  // Unknown JSON-RPC method -> -32601
  const HttpResult badMethod = httpPost(
      port, "POST", "/mcp",
      QJsonDocument(jsonRpcRequest(QStringLiteral("bogus/method"), {}, 10))
          .toJson(QJsonDocument::Compact),
      "Bearer " + kTestToken.toUtf8());
  QCOMPARE(badMethod.status, 200);
  const QJsonObject errBody = QJsonDocument::fromJson(badMethod.body).object();
  QCOMPARE(errBody.value(QStringLiteral("error")).toObject()
               .value(QStringLiteral("code")).toInt(), -32601);

  // Unknown tool name -> -32602 (MCP spec)
  const HttpResult badTool = httpPost(
      port, "POST", "/mcp",
      QJsonDocument(jsonRpcRequest(
                        QStringLiteral("tools/call"),
                        QJsonObject{{QStringLiteral("name"), QStringLiteral("nope")},
                                    {QStringLiteral("arguments"), QJsonObject{}}},
                        11))
          .toJson(QJsonDocument::Compact),
      "Bearer " + kTestToken.toUtf8());
  QCOMPARE(badTool.status, 200);
  QCOMPARE(QJsonDocument::fromJson(badTool.body).object()
               .value(QStringLiteral("error")).toObject()
               .value(QStringLiteral("code")).toInt(), -32602);
}

void AppToolTests::editingToolsRoundTrip() {
  // P1 bridge: primitive creation, selection-driven mesh ops, instances and
  // boolean. All mutations ride the EditorViewModel (undoable) flows.
  const int countBefore = project_->modelCount();

  const OWzx::AppToolResult prim = registry_->execute(
      QStringLiteral("add_primitive"),
      QJsonObject{{QStringLiteral("shape"), 0}});
  QVERIFY2(prim.ok, qPrintable(QStringLiteral("add_primitive failed: %1").arg(prim.error)));
  const int primIdx = prim.data.value(QStringLiteral("objectIndex")).toInt();
  QCOMPARE(project_->modelCount(), countBefore + 1);

  // Select it, then run the selection-driven mesh ops.
  QVERIFY(registry_->execute(QStringLiteral("select_object"),
                             QJsonObject{{QStringLiteral("index"), primIdx}})
              .ok);
  const OWzx::AppToolResult sel = registry_->execute(
      QStringLiteral("get_selection"), {});
  QVERIFY2(sel.ok, qPrintable(QStringLiteral("get_selection failed: %1").arg(sel.error)));
  QCOMPARE(sel.data.value(QStringLiteral("selectedSourceObjectIndex")).toInt(),
           primIdx);
  QVERIFY(sel.data.contains(QStringLiteral("selectedName")));

  QVERIFY(registry_->execute(QStringLiteral("fix_mesh"), {}).ok);
  QVERIFY(registry_->execute(QStringLiteral("mirror_objects"),
                             QJsonObject{{QStringLiteral("axis"), 0}})
              .ok);
  QVERIFY(registry_->execute(QStringLiteral("center_objects"), {}).ok);
  QVERIFY(registry_->execute(QStringLiteral("drop_objects"), {}).ok);

  // Boolean: duplicate the original STL object (index 0) — duplicate_object
  // follows the viewport's selection classifier, which refuses freshly
  // created primitive objects, so the STL one is the honest round-trip
  // target here. boolean_execute with a single selection fails cleanly
  // (the UI requires two selected objects), which we also pin down.
  QVERIFY(registry_->execute(QStringLiteral("select_object"),
                             QJsonObject{{QStringLiteral("index"), 0}})
              .ok);
  QVERIFY(registry_->execute(QStringLiteral("duplicate_object"),
                             QJsonObject{{QStringLiteral("index"), 0}})
              .ok);
  QVERIFY(project_->modelCount() >= countBefore + 2);
  const OWzx::AppToolResult boolean = registry_->execute(
      QStringLiteral("boolean_execute"),
      QJsonObject{{QStringLiteral("operation"), 0}});
  QVERIFY2(!boolean.ok,
           qPrintable(QStringLiteral("boolean with single selection must "
                                    "fail cleanly, got: %1")
                          .arg(boolean.error)));
  QVERIFY(!boolean.error.isEmpty());

  // Instances: 3 copies. set_instances_count goes through the VM's undoable
  // instance flow.
  const OWzx::AppToolResult inst = registry_->execute(
      QStringLiteral("set_instances_count"),
      QJsonObject{{QStringLiteral("count"), 3}});
  QVERIFY2(inst.ok, qPrintable(QStringLiteral("set_instances_count failed: %1").arg(inst.error)));

  // Everything above is undoable: one undo rolls the boolean's side effects
  // (undo granularity is VM-defined; we only assert the stack is non-empty).
  QVERIFY(editor_->canUndo());
}

void AppToolTests::scopedAndPresetToolsRoundTrip() {
  // P2 bridge: per-object config overrides and the preset lifecycle.
  const OWzx::AppToolResult setOpt = registry_->execute(
      QStringLiteral("set_scoped_option"),
      QJsonObject{{QStringLiteral("objectIndex"), 0},
                  {QStringLiteral("volumeIndex"), -1},
                  {QStringLiteral("key"), QStringLiteral("layer_height")},
                  {QStringLiteral("value"), QStringLiteral("0.28")}});
  QVERIFY2(setOpt.ok,
           qPrintable(QStringLiteral("set_scoped_option failed: %1").arg(setOpt.error)));

  const OWzx::AppToolResult getOpt = registry_->execute(
      QStringLiteral("get_scoped_option"),
      QJsonObject{{QStringLiteral("objectIndex"), 0},
                  {QStringLiteral("volumeIndex"), -1},
                  {QStringLiteral("key"), QStringLiteral("layer_height")}});
  QVERIFY2(getOpt.ok,
           qPrintable(QStringLiteral("get_scoped_option failed: %1").arg(getOpt.error)));

  QVERIFY(registry_->execute(QStringLiteral("reset_scoped_option"),
                             QJsonObject{{QStringLiteral("objectIndex"), 0},
                                         {QStringLiteral("volumeIndex"), -1},
                                         {QStringLiteral("key"), QStringLiteral("layer_height")}})
              .ok);

  // Preset discovery must be wired (the select_preset doc-drift fix): the
  // three arrays must exist even if a tier has zero user presets.
  const OWzx::AppToolResult presets =
      registry_->execute(QStringLiteral("get_presets"), {});
  QVERIFY2(presets.ok, qPrintable(QStringLiteral("get_presets failed: %1").arg(presets.error)));
  QVERIFY(presets.data.contains(QStringLiteral("printer")));
  QVERIFY(presets.data.contains(QStringLiteral("filament")));
  QVERIFY(presets.data.contains(QStringLiteral("print")));

  // Preset lifecycle: create a scratch user preset, then delete it again
  // (delete_preset is destructive and shows a confirmation card in the app).
  const OWzx::AppToolResult created = registry_->execute(
      QStringLiteral("create_preset"),
      QJsonObject{{QStringLiteral("kind"), QStringLiteral("print")},
                  {QStringLiteral("name"), QStringLiteral("ai-tool-test-scratch")}});
  QVERIFY2(created.ok,
           qPrintable(QStringLiteral("create_preset failed: %1").arg(created.error)));
  const OWzx::AppToolResult deleted = registry_->execute(
      QStringLiteral("delete_preset"),
      QJsonObject{{QStringLiteral("kind"), QStringLiteral("print")},
                  {QStringLiteral("name"), QStringLiteral("ai-tool-test-scratch")}});
  QVERIFY2(deleted.ok,
           qPrintable(QStringLiteral("delete_preset failed: %1").arg(deleted.error)));

  // Plate settings accept the current plate index implicitly.
  QVERIFY(registry_->execute(QStringLiteral("set_plate_settings"),
                             QJsonObject{{QStringLiteral("spiralMode"), 0}})
              .ok);
}

void AppToolTests::modelExportReportsDispatchAndActualResult() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const auto path = dir.filePath(QStringLiteral("模型 #1 %25.stl"));
  const auto pick = QUrl::fromLocalFile(path).toString(QUrl::FullyEncoded);
  QSignalSpy completed(editor_.get(), &EditorViewModel::modelExportFinished);
  const QJsonObject args{{"path", pick}, {"format", "stl"}};
  QVERIFY(!registry_->execute("export_model", args).ok);
  QList<OWzx::AppToolResult> results;
  registry_->executeAsync("export_model", args, [&](auto r) { results.append(r); });
  QVERIFY(editor_->exporting());
  QVERIFY(results.isEmpty() && completed.isEmpty());
  registry_->executeAsync("export_model", args, [&](auto r) { results.append(r); });
  QCOMPARE(results.size(), 1);
  QVERIFY(!results.takeFirst().ok);
  QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 30000);
  QVERIFY2(completed.first().first().toBool(), qPrintable(completed.first().last().toString()));
  QCOMPARE(completed.first().at(1).toString(), path);
  QCOMPARE(results.size(), 1);
  const auto result = results.first();
  QVERIFY2(result.ok, qPrintable(result.error));
  QCOMPARE(result.data.value("path").toString(), path);
  QCOMPARE(result.data.value("exported"), QJsonValue(true));
  QVERIFY(!result.data.value("pending").toBool());
  QVERIFY(QFileInfo(path).size() > 0);
}

void AppToolTests::projectCommandsWithoutUiPreserveFilesAndState() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const auto a = dir.filePath("A.3mf");
  const auto b = dir.filePath("B.3mf");
  ProjectService project;
  ProjectService second;
  SliceService slice(&project);
  EditorViewModel editor(&project, &slice);
  ProjectViewModel document;
  document.setProjectService(&project);
  OWzx::AppToolRegistry tools(&project, &slice, nullptr, &editor, nullptr, nullptr, nullptr, nullptr, &document);
  QVERIFY(project.addPrimitiveToPlate(0) >= 0);
  QVERIFY(project.saveProjectAs(a));
  document.openProject(a);
  QVERIFY(second.addPrimitiveToPlate(2) >= 0);
  QVERIFY(second.saveProjectAs(b));
  QVERIFY(project.addPrimitiveToPlate(3) >= 0);
  document.markDirty();
  QTRY_VERIFY(document.isDirty());
  const auto before = project.projectStateFingerprint();
  const auto hash = [](const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QCryptographicHash::hash(f.readAll(), QCryptographicHash::Sha256)
                                       : QByteArray{};
  };
  const auto originalA = hash(a);
  const auto originalB = hash(b);
  QVERIFY(!originalA.isEmpty() && !originalB.isEmpty() && originalA != originalB);
  QList<OWzx::AppToolResult> results;
  const auto collect = [&](auto r) { results.append(r); };
  for (const auto &name : {"new_project", "open_project", "save_project", "export_model", "export_objects_stl"})
    QVERIFY2(tools.requiresConfirmation(QString::fromLatin1(name), {}), name);
  tools.executeAsync("open_project", {{"path", b}}, collect);
  tools.executeAsync("save_project", {}, collect);
  tools.executeAsync("save_project", {{"path", b}}, collect);
  tools.executeAsync("new_project", {}, collect);
  QCOMPARE(results.size(), 4);
  for (const auto &r : std::as_const(results))
    QVERIFY(!r.ok);
  QCOMPARE(hash(a), originalA);
  QCOMPARE(hash(b), originalB);
  QCOMPARE(document.currentProjectPath(), a);
  QVERIFY(document.isDirty());
  QCOMPARE(project.projectStateFingerprint(), before);
  QVERIFY(!project.loading() && !project.isSaving());
}

void AppToolTests::modelExportsProtectInputsAndRespectSelection() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  ProjectService scene;
  SliceService slice(&scene);
  EditorViewModel editor(&scene, &slice);
  OWzx::AppToolRegistry tools(&scene, &slice, nullptr, &editor);
  QVERIFY(editor.addPrimitiveToPlate(0));
  QVERIFY(editor.addPrimitiveToPlate(2));
  QVERIFY(editor.selectSourceObject(0));
  QCOMPARE(editor.selectedSourceObjectIndices().size(), 1);
  const auto project = dir.filePath("source.3mf");
  QVERIFY(scene.saveProjectAs(project));
  const auto hash = [](const QString &path) {
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QCryptographicHash::hash(f.readAll(), QCryptographicHash::Sha256)
                                       : QByteArray{};
  };
  const auto original = hash(project);
  QVERIFY(!original.isEmpty());
  const auto stl = dir.filePath("selected.stl");
  QList<OWzx::AppToolResult> results;
  const auto collect = [&](auto r) { results.append(r); };
  const auto submit = [&](const QString &path, const QString &format, bool selected) {
    tools.executeAsync("export_model", {{"path", path}, {"format", format}, {"selectedOnly", selected}}, collect);
  };
  submit(project, "3mf", false);
  submit(stl, "obj", false);
  submit(dir.filePath("partial.3mf"), "3mf", true);
  tools.executeAsync("export_objects_stl", {{"path", stl}, {"drcFormat", true}}, collect);
  tools.executeAsync("export_model", {{"path", stl}, {"format", "stl"}, {"overwrite", true}}, collect);
  QCOMPARE(results.size(), 5);
  for (const auto &r : std::as_const(results))
    QVERIFY(!r.ok);
  results.clear();
  QVERIFY(!QFileInfo::exists(stl));
  QVERIFY(!QFileInfo::exists(dir.filePath("partial.3mf")));
  submit(stl, "stl", true);
  QVERIFY(results.isEmpty());
  QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 30000);
  QVERIFY(results.takeFirst().ok);
  const auto mesh = hash(stl);
  QVERIFY(!mesh.isEmpty());
  ProjectService reopened;
  QSignalSpy loaded(&reopened, &ProjectService::loadFinished);
  QVERIFY(reopened.loadFile(stl));
  QVERIFY(loaded.wait(30000));
  QVERIFY(loaded.first().first().toBool());
  QCOMPARE(reopened.modelCount(), 1);
  QCOMPARE(reopened.objectTriangleCount(0), scene.objectTriangleCount(0));
  QVERIFY(reopened.objectTriangleCount(0) != scene.objectTriangleCount(1));

  SliceService importedSlice(&reopened);
  EditorViewModel imported(&reopened, &importedSlice);
  OWzx::AppToolRegistry importedTools(&reopened, &importedSlice, nullptr, &imported);
  QCOMPARE(reopened.sourceFilePath(), stl);
  importedTools.executeAsync("export_model", {{"path", stl}, {"format", "stl"}}, collect);
  importedTools.executeAsync("export_objects_stl", {{"path", stl}}, collect);
  QCOMPARE(results.size(), 2);
  QVERIFY(!results.takeFirst().ok);
  QVERIFY(!results.takeFirst().ok);
  QCOMPARE(hash(stl), mesh);
  const auto obj = dir.filePath("selected.obj");
  bool active = true;
  tools.executeAsync("export_model", {{"path", obj}, {"format", "obj"}, {"selectedOnly", true}},
                     collect, [&] { return active; });
  QVERIFY(editor.exporting());
  active = false;
  QTRY_VERIFY_WITH_TIMEOUT(!editor.exporting(), 30000);
  QVERIFY(results.isEmpty() && !QFileInfo::exists(obj));
  submit(dir.filePath("absent/out.obj"), "obj", false);
  QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 30000);
  QVERIFY(!results.takeFirst().ok);
  submit(obj, "obj", true);
  QVERIFY(results.isEmpty());
  QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 30000);
  QVERIFY(results.takeFirst().ok);
  ProjectService one;
  QSignalSpy parsed(&one, &ProjectService::loadFinished);
  QVERIFY(one.loadFile(obj));
  QVERIFY(parsed.wait(30000));
  QVERIFY(parsed.first().first().toBool());
  QCOMPARE(one.modelCount(), 1);
  QCOMPARE(one.objectTriangleCount(0), scene.objectTriangleCount(0));

  const auto separate = dir.filePath("separate");
  QVERIFY(QDir().mkpath(separate));
  for (int round = 1; round <= 2; ++round) {
    tools.executeAsync("export_objects_stl", {{"path", separate}, {"separateFiles", true}}, collect);
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 30000);
    const auto result = results.takeFirst();
    QVERIFY2(result.ok, qPrintable(result.error));
    const auto paths = result.data.value("paths").toArray();
    QCOMPARE(paths.size(), 2);
    for (const auto &path : paths)
      QVERIFY(QFileInfo(path.toString()).size() > 0);
    QCOMPARE(QDir(separate).entryList(QDir::Files).size(), 2 * round);
  }
  // The publisher must refuse a name claimed after dispatch, even when
  // a completed private staging file is already waiting to be published.
  for (const auto &format : {QStringLiteral("stl"), QStringLiteral("3mf")}) {
    const auto raced = dir.filePath("raced." + format);
    submit(raced, format, false);
    QVERIFY(results.isEmpty());
    QVERIFY(format == "stl" ? editor.exporting() : scene.isSaving());
    QVERIFY(QFile::copy(format == "stl" ? stl : project, raced));
    const auto protectedBytes = hash(raced);
    QVERIFY(!protectedBytes.isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 30000);
    const auto failed = results.takeFirst();
    QVERIFY(!failed.ok && failed.data.value("paths").toArray().isEmpty());
    QCOMPARE(hash(raced), protectedBytes);
  }
  // Partial batch failure reports only files that were really published.
  const auto batch = dir.filePath("collide");
  QVERIFY(QDir().mkpath(batch));
  const auto input = QDir(batch).filePath(scene.objectNames().at(1) + ".stl");
  tools.executeAsync("export_objects_stl", {{"path", batch}, {"separateFiles", true}}, collect);
  QVERIFY(editor.exporting() && results.isEmpty());
  QVERIFY(QFile::copy(stl, input));
  QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 30000);
  const auto partial = results.takeFirst();
  QVERIFY(!partial.ok);
  const auto paths = partial.data.value("paths").toArray();
  QCOMPARE(paths.size(), 1);
  QVERIFY(paths.first().toString() != input && QFileInfo(paths.first().toString()).size() > 0);
  QCOMPARE(hash(input), mesh);

  editor.clearObjectSelection();
  submit(dir.filePath("empty.obj"), "obj", true);
  QCOMPARE(results.size(), 1);
  QVERIFY(!results.takeFirst().ok);
  QVERIFY(!QFileInfo::exists(dir.filePath("empty.obj")));
  const auto copy = dir.filePath("copy.3mf");
  const auto identity = scene.projectStateFingerprint();
  active = true;
  tools.executeAsync("export_model", {{"path", copy}, {"format", "3mf"}}, collect, [&] { return active; });
  QVERIFY(scene.isSaving());
  active = false;
  QTRY_VERIFY_WITH_TIMEOUT(!scene.isSaving(), 30000);
  QVERIFY(!QFileInfo::exists(copy));
  QVERIFY(results.isEmpty()); // cancelled transport must not receive a late success
  submit(dir.filePath("absent/out.3mf"), "3mf", false);
  QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 30000);
  QVERIFY(!results.takeFirst().ok);
  submit(copy, "3mf", false);
  QVERIFY(results.isEmpty());
  QTRY_COMPARE_WITH_TIMEOUT(results.size(), 1, 30000);
  const auto result = results.takeFirst();
  QVERIFY(result.ok);
  QCOMPARE(result.data.value("path").toString(), copy);
  QCOMPARE(scene.currentProjectPath(), project);
  QCOMPARE(scene.projectStateFingerprint(), identity);
  QCOMPARE(hash(project), original);
  QCOMPARE(hash(stl), mesh);
  QVERIFY(reopened.loadProject(copy));
  QVERIFY(loaded.wait(30000));
  QVERIFY(loaded.last().first().toBool());
  QCOMPARE(reopened.modelCount(), 2);
}

void AppToolTests::wysiwygGracefulDegradation() {
  // Headless fixture injects no Monitor/Preview/Settings/ProjectViewModels:
  // P3/P4/P5 tools backed by them must be absent (not half-registered), and
  // the provider-based tools must fail with a clean error, never crash.
  const int total = static_cast<int>(registry_->tools().size());

  // Count what actually landed in the registry and assert the WYSIWYG
  // expansion brought the documented tool families in.
  QSet<QString> names;
  for (const OWzx::AppTool &t : registry_->tools())
    names.insert(t.name);
  QVERIFY2(total >= 75,
           qPrintable(QStringLiteral("expected >= 75 tools, got %1").arg(total)));
  QVERIFY(names.contains(QStringLiteral("get_selection")));
  QVERIFY(names.contains(QStringLiteral("boolean_execute")));
  QVERIFY(names.contains(QStringLiteral("get_presets")));
  QVERIFY(names.contains(QStringLiteral("set_scoped_option")));
  QVERIFY(names.contains(QStringLiteral("new_project")));
  QVERIFY(names.contains(QStringLiteral("export_model")));
  QVERIFY(names.contains(QStringLiteral("get_notifications")));
  QVERIFY(names.contains(QStringLiteral("get_system_info")));
  // VM-backed families need their VM injected at the composition root;
  // headless must simply not register them.
  QVERIFY(!names.contains(QStringLiteral("get_devices")));
  QVERIFY(!names.contains(QStringLiteral("get_preview_state")));
  QVERIFY(!names.contains(QStringLiteral("get_preference")));
  QVERIFY(!names.contains(QStringLiteral("get_calibration_items")));

  // Provider tools without a provider fail cleanly.
  const OWzx::AppToolResult notif =
      registry_->execute(QStringLiteral("get_notifications"), {});
  QVERIFY2(!notif.ok,
           "get_notifications must fail without a UI provider");
  QVERIFY(!notif.error.isEmpty());
}

void AppToolTests::calibrationHistoryToolsRoundTrip() {
  ScopedTestProfile profile;
  QVERIFY(profile.isValid());
  CalibrationService service;
  CalibrationViewModel vm(&service);
  OWzx::AppToolRegistry tools(project_.get(), slice_.get(), config_.get(),
                              editor_.get(), nullptr, nullptr, nullptr, nullptr,
                              nullptr, &vm);
  const auto load = QStringLiteral("load_calibration_entry");
  const auto remove = QStringLiteral("delete_calibration_entry");
  QVERIFY(!tools.execute(QStringLiteral("save_calibration_result"), {}).ok);
  QVERIFY(service.addHistoryEntry(QStringLiteral("PA"), QStringLiteral("PLA"),
                                  0.037f, 0.4f, QString(), false, QString(),
                                  0.0f, false, QStringLiteral("flow_dynamics")));
  const auto index = QStringLiteral("index");
  for (const auto &args : {QJsonObject{}, QJsonObject{{index, 0.5}},
                           QJsonObject{{index, QStringLiteral("0")}},
                           QJsonObject{{index, 1}}}) {
    QVERIFY(!tools.execute(load, args).ok);
    QVERIFY(!vm.hasCalibrationResult());
    QVERIFY(!tools.execute(remove, args).ok);
    QCOMPARE(vm.historyCount(), 1);
  }
  const QJsonObject first{{index, 0}};
  QVERIFY(tools.execute(load, first).ok);
  QCOMPARE(vm.currentKValue(), 0.037f);
  QVERIFY(tools.execute(remove, first).ok);
  QCOMPARE(vm.historyCount(), 0);
}

void AppToolTests::anthropicSseParserReassemblesChunkedTextAndToolCalls() {
  const QByteArray stream =
      "event: content_block_start\n"
      "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
      "event: content_block_delta\n"
      "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"Hello \"}}\n\n"
      "event: content_block_delta\n"
      "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"OWzx\"}}\n\n"
      "event: content_block_start\n"
      "data: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"tool_use\",\"id\":\"toolu_1\",\"name\":\"get_app_state\",\"input\":{}}}\n\n"
      "event: content_block_delta\n"
      "data: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{\\\"detail\\\":\"}}\n\n"
      "event: content_block_delta\n"
      "data: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"true}\"}}\n\n"
      "event: message_delta\n"
      "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"}}\n\n";

  OWzx::AnthropicSseParser parser;
  QStringList deltas;
  // Feed in tiny 7-byte chunks to stress arbitrary chunk boundaries.
  for (int i = 0; i < stream.size(); i += 7) {
    parser.feed(stream.mid(i, 7), [&](const QString &d) { deltas.append(d); });
  }
  const OWzx::SseTurnParseResult result = parser.finalize();
  QVERIFY(!result.hasError);
  QCOMPARE(result.assistantText, QStringLiteral("Hello OWzx"));
  QCOMPARE(deltas.join(QString()), QStringLiteral("Hello OWzx"));
  QCOMPARE(result.stopReason, QStringLiteral("tool_use"));
  QCOMPARE(result.toolCalls.size(), 1);
  QCOMPARE(result.toolCalls.first().id, QStringLiteral("toolu_1"));
  QCOMPARE(result.toolCalls.first().name, QStringLiteral("get_app_state"));
  QCOMPARE(result.toolCalls.first().input.value(QStringLiteral("detail")).toBool(), true);
}

void AppToolTests::openAiSseParserReassemblesChunkedTextAndToolCalls() {
  const QByteArray stream =
      "data: {\"choices\":[{\"delta\":{\"content\":\"Checking \"},\"finish_reason\":null}]}\n\n"
      "data: {\"choices\":[{\"delta\":{\"content\":\"scene\"},\"finish_reason\":null}]}\n\n"
      "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_42\",\"type\":\"function\",\"function\":{\"name\":\"get_app_state\",\"arguments\":\"{\\\"ver\"}}]},\"finish_reason\":null}]}\n\n"
      "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"bose\\\":1}\"}}]},\"finish_reason\":\"tool_calls\"}]}\n\n"
      "data: [DONE]\n\n";

  OWzx::OpenAiSseParser parser;
  QStringList deltas;
  for (int i = 0; i < stream.size(); i += 9) {
    parser.feed(stream.mid(i, 9), [&](const QString &d) { deltas.append(d); });
  }
  const OWzx::SseTurnParseResult result = parser.finalize();
  QVERIFY(!result.hasError);
  QCOMPARE(result.assistantText, QStringLiteral("Checking scene"));
  QCOMPARE(deltas.join(QString()), QStringLiteral("Checking scene"));
  QCOMPARE(result.stopReason, QStringLiteral("tool_calls"));
  QCOMPARE(result.toolCalls.size(), 1);
  QCOMPARE(result.toolCalls.first().id, QStringLiteral("call_42"));
  QCOMPARE(result.toolCalls.first().name, QStringLiteral("get_app_state"));
  QCOMPARE(result.toolCalls.first().input.value(QStringLiteral("verbose")).toInt(), 1);
}

void AppToolTests::anthropicSseParserCapturesThinkingBlocks() {
  // GLM-5.3-Flash on the Zhipu Anthropic endpoint interleaves a thinking
  // block (thinking_delta + signature_delta), possibly a redacted block,
  // then text and tool_use. Feed in 5-byte chunks to stress boundaries.
  const QByteArray stream =
      "event: content_block_start\n"
      "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\"}}\n\n"
      "event: content_block_delta\n"
      "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"推理A\"}}\n\n"
      "event: content_block_delta\n"
      "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"推理B\"}}\n\n"
      "event: content_block_delta\n"
      "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"signature_delta\",\"signature\":\"sig==1\"}}\n\n"
      "event: content_block_start\n"
      "data: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"redacted_thinking\",\"data\":\"REDACTED-PAYLOAD\"}}\n\n"
      "event: content_block_start\n"
      "data: {\"type\":\"content_block_start\",\"index\":2,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
      "event: content_block_delta\n"
      "data: {\"type\":\"content_block_delta\",\"index\":2,\"delta\":{\"type\":\"text_delta\",\"text\":\"答案\"}}\n\n"
      "event: content_block_start\n"
      "data: {\"type\":\"content_block_start\",\"index\":3,\"content_block\":{\"type\":\"tool_use\",\"id\":\"tu_t\",\"name\":\"get_app_state\",\"input\":{}}}\n\n"
      "event: message_delta\n"
      "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"}}\n\n";

  OWzx::AnthropicSseParser parser;
  for (int i = 0; i < stream.size(); i += 5)
    parser.feed(stream.mid(i, 5));
  const OWzx::SseTurnParseResult result = parser.finalize();
  QVERIFY(!result.hasError);
  QCOMPARE(result.assistantText, QStringLiteral("答案"));
  QCOMPARE(result.toolCalls.size(), 1);
  QCOMPARE(result.thinkingBlocks.size(), 2);
  const QJsonObject thinking = result.thinkingBlocks.at(0).toObject();
  QCOMPARE(thinking.value(QStringLiteral("type")).toString(), QStringLiteral("thinking"));
  QCOMPARE(thinking.value(QStringLiteral("thinking")).toString(), QStringLiteral("推理A推理B"));
  QCOMPARE(thinking.value(QStringLiteral("signature")).toString(), QStringLiteral("sig==1"));
  const QJsonObject redacted = result.thinkingBlocks.at(1).toObject();
  QCOMPARE(redacted.value(QStringLiteral("type")).toString(), QStringLiteral("redacted_thinking"));
  QCOMPARE(redacted.value(QStringLiteral("data")).toString(), QStringLiteral("REDACTED-PAYLOAD"));

  // A thinking-only turn with no visible reply must be flagged for diagnosis.
  OWzx::AnthropicSseParser thinkingOnly;
  thinkingOnly.feed(
      "event: content_block_start\n"
      "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\"}}\n\n"
      "event: content_block_delta\n"
      "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"只想不做\"}}\n\n"
      "event: message_delta\n"
      "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}\n\n");
  const OWzx::SseTurnParseResult emptyTurn = thinkingOnly.finalize();
  QVERIFY(!emptyTurn.hasError);
  QVERIFY(emptyTurn.assistantText.isEmpty());
  QVERIFY(emptyTurn.toolCalls.isEmpty());
  QCOMPARE(emptyTurn.diagnostic, QStringLiteral("reasoning_only"));
  QCOMPARE(emptyTurn.thinkingBlocks.size(), 1);

  // Tolerate providers that stream thinking deltas without a start frame.
  OWzx::AnthropicSseParser headless;
  headless.feed(
      "data: {\"type\":\"content_block_delta\",\"index\":4,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"无起始帧\"}}\n\n");
  const OWzx::SseTurnParseResult headlessTurn = headless.finalize();
  QCOMPARE(headlessTurn.thinkingBlocks.size(), 1);
  QCOMPARE(headlessTurn.thinkingBlocks.at(0).toObject().value(QStringLiteral("thinking")).toString(),
           QStringLiteral("无起始帧"));
}

void AppToolTests::anthropicMultiTurnReplaysThinkingBlocksInHistory() {
  // Canned 3-round Anthropic SSE conversation: turn 1 = thinking + tool_use,
  // turn 2 = thinking + text after tool results, turn 3 = plain text. The
  // SAME payloads run against three model families; only the runtime's
  // thinking-mode payload policy may differ between them. `choice` lets a
  // case exercise the per-request override (ThinkingChoice != ModelDefault).
  using Runtime = OWzx::NativeAiAgentRuntime;
  const auto runConversation = [this](const QString &model, QList<QByteArray> *bodiesOut,
                                      Runtime::ThinkingChoice choice =
                                          Runtime::ThinkingChoice::ModelDefault) -> void {
    OWzx::NativeAiAgentRuntime runtime(registry_.get());
    OWzx::NativeAiAgentRuntime::Config cfg;
    cfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
    cfg.apiKey = QStringLiteral("test-key");
    cfg.model = model;
    runtime.configure(cfg);
    if (choice != Runtime::ThinkingChoice::ModelDefault)
      runtime.setThinkingChoice(choice);
    QVERIFY(runtime.start());

    int round = 0;
    QList<QByteArray> &bodies = *bodiesOut;
    runtime.setRequestSenderForTest(
        [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
            const QByteArray &body,
            OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
            OWzx::NativeAiAgentRuntime::FinishedCallback onFinished)
            -> OWzx::NativeAiAgentRuntime::AbortCallback {
          bodies.append(body);
          const int cur = ++round;
          if (cur == 1) {
            // First turn: thinking, then a tool call (the CAD-build pattern).
            onChunk("event: content_block_start\n"
                    "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\"}}\n\n"
                    "event: content_block_delta\n"
                    "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"先查状态再回答\"}}\n\n"
                    "event: content_block_delta\n"
                    "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"signature_delta\",\"signature\":\"sigZ-ABC\"}}\n\n"
                    "event: content_block_start\n"
                    "data: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"tool_use\",\"id\":\"tu_glm1\",\"name\":\"get_app_state\",\"input\":{}}}\n\n"
                    "event: message_delta\n"
                    "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"}}\n\n");
          } else if (cur == 2) {
            // Second model step: thinking plus the final answer.
            onChunk("event: content_block_start\n"
                    "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\"}}\n\n"
                    "event: content_block_delta\n"
                    "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"工具结果正常\"}}\n\n"
                    "event: content_block_delta\n"
                    "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"signature_delta\",\"signature\":\"sigZ-DEF\"}}\n\n"
                    "event: content_block_start\n"
                    "data: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
                    "event: content_block_delta\n"
                    "data: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"text_delta\",\"text\":\"状态良好\"}}\n\n"
                    "event: message_delta\n"
                    "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}\n\n");
          } else {
            // Follow-up question (the failing scenario): plain text answer.
            onChunk("event: content_block_start\n"
                    "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"可以\"}}\n\n"
                    "event: message_delta\n"
                    "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}\n\n");
          }
          onFinished(200, {});
          return {};
        });

    QSignalSpy done(&runtime, &OWzx::NativeAiAgentRuntime::turnFinished);
    QSignalSpy errors(&runtime, &OWzx::NativeAiAgentRuntime::chatError);

    QVERIFY(runtime.sendMessage(QStringLiteral("查看当前状态")));
    QCOMPARE(round, 2);
    QCOMPARE(done.size(), 1);
    QVERIFY(!done.takeFirst().first().toBool());
    QVERIFY(errors.isEmpty());

    // Follow-up user turn (the reported failure scenario in production).
    QVERIFY(runtime.sendMessage(QStringLiteral("能不能用相同的方法生成一个功夫熊猫")));
    QCOMPARE(round, 3);
    QCOMPARE(done.size(), 1);
    QVERIFY(!done.takeFirst().first().toBool());
    QVERIFY(errors.isEmpty());
  };

  // (a) Anthropic extended-thinking model: capped budget_tokens on every
  // request, plus full thinking-block replay ahead of text/tool_use blocks.
  {
    QList<QByteArray> bodies;
    runConversation(QStringLiteral("claude-sonnet-4-20250514"), &bodies);
    const QByteArray body1 = bodies.at(0);
    QVERIFY(body1.contains("\"budget_tokens\""));
    QVERIFY(body1.contains("\"type\":\"enabled\""));
    // The second request must replay turn-1 thinking (with signature) ahead
    // of its tool_use block, alongside the thinking config and tool_result.
    const QByteArray body2 = bodies.at(1);
    QVERIFY2(body2.contains("sigZ-ABC"),
             "multi-turn request must replay the prior thinking block");
    QVERIFY2(body2.contains("先查状态再回答"),
             "replayed thinking must keep the reasoning text");
    QVERIFY(body2.contains("\"budget_tokens\""));
    QVERIFY(body2.contains("\"tool_result\""));
    QVERIFY2(body2.indexOf("sigZ-ABC") < body2.indexOf("\"tool_use\""),
             "thinking blocks must precede tool_use in the assistant message");
    const QByteArray body3 = bodies.at(2);
    QVERIFY2(body3.contains("sigZ-ABC") && body3.contains("sigZ-DEF"),
             "follow-up turn must still replay both prior thinking blocks");
    QVERIFY(body3.contains("\"budget_tokens\""));
  }

  // (b) Zhipu GLM reasoning model: its Anthropic proxy ignores budget_tokens
  // and unbounded thinking burns the whole max_tokens before any tool call,
  // so the runtime must send an explicit {"type":"disabled"} (no budget) and
  // must NOT replay captured thinking blocks back to the endpoint.
  {
    QList<QByteArray> bodies;
    runConversation(QStringLiteral("glm-5.3-flash"), &bodies);
    const QByteArray body1 = bodies.at(0);
    QVERIFY2(body1.contains("\"thinking\":{\"type\":\"disabled\"}"),
             "GLM requests must explicitly disable thinking");
    QVERIFY(!body1.contains("budget_tokens"));
    const QByteArray body2 = bodies.at(1);
    QVERIFY2(!body2.contains("sigZ-"),
             "GLM must not replay thinking blocks while thinking is disabled");
    QVERIFY(!body2.contains("budget_tokens"));
    QVERIFY(body2.contains("\"tool_result\""));
    const QByteArray body3 = bodies.at(2);
    QVERIFY(!body3.contains("sigZ-"));
    QVERIFY(!body3.contains("budget_tokens"));
    QVERIFY(body3.contains("\"thinking\":{\"type\":\"disabled\"}"));
  }

  // (c) Plain non-thinking model: no "thinking" key, no budget, no replay.
  {
    QList<QByteArray> bodies;
    runConversation(QStringLiteral("text-only-model"), &bodies);
    const QByteArray body1 = bodies.at(0);
    QVERIFY2(!body1.contains("\"thinking\""),
             "plain models must not receive a thinking config");
    QVERIFY(!body1.contains("budget_tokens"));
    QVERIFY(!body1.contains("sigZ-"));
    const QByteArray body2 = bodies.at(1);
    QVERIFY(!body2.contains("\"thinking\""));
    QVERIFY(!body2.contains("budget_tokens"));
    QVERIFY2(!body2.contains("sigZ-"),
             "non-thinking models must not replay thinking blocks");
  }

  // (d) Per-request deep thinking on a GLM reasoning model (the composer
  // "深度" choice over the GLM Flash fast default): every request carries an
  // explicit {"type":"enabled"} flag WITHOUT budget_tokens (the Zhipu proxy
  // ignores budgets), and captured thinking blocks are still never replayed
  // (the proxy regenerates reasoning fresh instead of taking the echo).
  {
    QList<QByteArray> bodies;
    runConversation(QStringLiteral("glm-5.3-flash"), &bodies,
                    Runtime::ThinkingChoice::Enabled);
    const QByteArray body1 = bodies.at(0);
    QVERIFY2(body1.contains("\"thinking\":{\"type\":\"enabled\"}"),
             "an explicit deep-thinking request must enable GLM thinking");
    QVERIFY2(!body1.contains("budget_tokens"),
             "GLM thinking must never carry a budget_tokens field");
    QVERIFY2(body1.contains("\"max_tokens\":16384"),
             "Flash deep keeps the 16384 fast ceiling");
    const QByteArray body2 = bodies.at(1);
    QVERIFY(body2.contains("\"thinking\":{\"type\":\"enabled\"}"));
    QVERIFY(!body2.contains("budget_tokens"));
    QVERIFY(body2.contains("\"tool_result\""));
    QVERIFY2(!body2.contains("sigZ-"),
             "GLM must not replay thinking blocks even when thinking is enabled");
    const QByteArray body3 = bodies.at(2);
    QVERIFY(body3.contains("\"thinking\":{\"type\":\"enabled\"}"));
    QVERIFY(!body3.contains("sigZ-"));
  }

  // (e) Per-request fast answer on a Budgeted model (the composer "快速"
  // choice over the Claude budget default): the "thinking" key is omitted
  // entirely — the Anthropic contract defaults thinking OFF when the key is
  // absent and there is no reliable "disabled" type to send — so prior
  // thinking blocks must NOT be replayed either.
  {
    QList<QByteArray> bodies;
    runConversation(QStringLiteral("claude-sonnet-4-20250514"), &bodies,
                    Runtime::ThinkingChoice::Disabled);
    const QByteArray body1 = bodies.at(0);
    QVERIFY2(!body1.contains("\"thinking\""),
             "a fast-answer request must omit the thinking key on budgeted models");
    QVERIFY(!body1.contains("budget_tokens"));
    const QByteArray body2 = bodies.at(1);
    QVERIFY2(!body2.contains("sigZ-"),
             "disabled thinking must not replay prior thinking blocks");
    QVERIFY(!body2.contains("budget_tokens"));
    QVERIFY(body2.contains("\"tool_result\""));
    const QByteArray body3 = bodies.at(2);
    QVERIFY(!body3.contains("\"thinking\""));
    QVERIFY(!body3.contains("sigZ-"));
  }

  // (f) The verified GLM-5.4 deep modeling tier: an explicit deep choice on
  // a non-flash glm-5.4 lifts max_tokens to 32768 (its proxy spends
  // max_tokens inside unbounded thinking — the 16384 ceiling truncated deep
  // turns at stop_reason=max_tokens), while the thinking flag stays GLM-style
  // (enabled, no budget) and thinking blocks are still never replayed.
  {
    QList<QByteArray> bodies;
    runConversation(QStringLiteral("glm-5.4"), &bodies,
                    Runtime::ThinkingChoice::Enabled);
    const QByteArray body1 = bodies.at(0);
    QVERIFY2(body1.contains("\"max_tokens\":32768"),
             "glm-5.4 deep must lift max_tokens to 32768");
    QVERIFY2(!body1.contains("\"max_tokens\":16384"),
             "the lifted tier must not carry the 16384 ceiling");
    QVERIFY(body1.contains("\"thinking\":{\"type\":\"enabled\"}"));
    QVERIFY(!body1.contains("budget_tokens"));
    const QByteArray body2 = bodies.at(1);
    QVERIFY(body2.contains("\"max_tokens\":32768"));
    QVERIFY(body2.contains("\"tool_result\""));
    QVERIFY(!body2.contains("sigZ-"));
  }

  // (g) GLM-5.4 keeps the 16384 ceiling outside the explicit deep tier: the
  // model default stays disabled/fast and the fast choice stays disabled,
  // both at 16384.
  {
    QList<QByteArray> bodies;
    runConversation(QStringLiteral("glm-5.4"), &bodies);
    const QByteArray body1 = bodies.at(0);
    QVERIFY2(body1.contains("\"max_tokens\":16384"),
             "the glm-5.4 default tier keeps the 16384 ceiling");
    QVERIFY(body1.contains("\"thinking\":{\"type\":\"disabled\"}"));
    const QByteArray body2 = bodies.at(1);
    QVERIFY(body2.contains("\"max_tokens\":16384"));
    QVERIFY(body2.contains("\"thinking\":{\"type\":\"disabled\"}"));
  }
  {
    QList<QByteArray> bodies;
    runConversation(QStringLiteral("glm-5.4"), &bodies,
                    Runtime::ThinkingChoice::Disabled);
    QVERIFY2(bodies.at(0).contains("\"max_tokens\":16384"),
             "the glm-5.4 fast tier keeps the 16384 ceiling");
  }

  // (h) Flash naming never enters the lifted tier even on a glm-5.4 string.
  {
    QList<QByteArray> bodies;
    runConversation(QStringLiteral("glm-5.4-flash"), &bodies,
                    Runtime::ThinkingChoice::Enabled);
    QVERIFY2(bodies.at(0).contains("\"max_tokens\":16384"),
             "a flash variant must keep the 16384 ceiling even when deep");
    QVERIFY(bodies.at(0).contains("\"thinking\":{\"type\":\"enabled\"}"));
  }
}

void AppToolTests::perRequestThinkingChoiceAndUnsupportedState() {
  using Runtime = OWzx::NativeAiAgentRuntime;
  // Capability classification drives the wire policy, the replay policy and
  // the composer's explicit unsupported state. The GLM family list is pinned
  // as-is: glm-4.6 stays Unsupported until its proxy's enabled/disabled
  // behavior is verified against a real endpoint.
  QCOMPARE(Runtime::thinkingCapabilityForModel(QStringLiteral("glm-5.3-flash")),
           Runtime::ThinkingCapability::Toggle);
  QCOMPARE(Runtime::thinkingCapabilityForModel(QStringLiteral("GLM-4.5-Air")),
           Runtime::ThinkingCapability::Toggle);
  QCOMPARE(Runtime::thinkingCapabilityForModel(QStringLiteral("claude-sonnet-4-20250514")),
           Runtime::ThinkingCapability::Budgeted);
  QCOMPARE(Runtime::thinkingCapabilityForModel(QStringLiteral("claude-3-7-sonnet-20250219")),
           Runtime::ThinkingCapability::Budgeted);
  QCOMPARE(Runtime::thinkingCapabilityForModel(QStringLiteral("text-only-model")),
           Runtime::ThinkingCapability::Unsupported);
  QCOMPARE(Runtime::thinkingCapabilityForModel(QStringLiteral("glm-4.6")),
           Runtime::ThinkingCapability::Unsupported);
  QCOMPARE(Runtime::thinkingCapabilityForModel(QString()),
           Runtime::ThinkingCapability::Unsupported);

  // Protocol gating: the thinking wire control exists only on the Anthropic
  // Messages path. An OpenAI-compatible endpoint reports Unsupported and its
  // payload never carries a thinking key, even with an explicit deep choice.
  {
    Runtime runtime(registry_.get());
    Runtime::Config cfg;
    cfg.baseUrl = QStringLiteral("http://localhost:8080/v1");
    cfg.apiKey = QStringLiteral("test-key");
    cfg.model = QStringLiteral("glm-5.3-flash");
    runtime.configure(cfg);
    QVERIFY(runtime.start());
    QCOMPARE(runtime.thinkingCapability(), Runtime::ThinkingCapability::Unsupported);
    QCOMPARE(runtime.thinkingChoice(), Runtime::ThinkingChoice::ModelDefault);
    runtime.setThinkingChoice(Runtime::ThinkingChoice::Enabled);
    QCOMPARE(runtime.thinkingChoice(), Runtime::ThinkingChoice::Enabled);
    QByteArray body;
    int requests = 0;
    runtime.setRequestSenderForTest(
        [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
            const QByteArray &payload, Runtime::ChunkCallback onChunk,
            Runtime::FinishedCallback onFinished) -> Runtime::AbortCallback {
          ++requests;
          body = payload;
          onChunk("data: {\"choices\":[{\"delta\":{\"content\":\"好\"}}]}\n\n");
          onFinished(200, {});
          return {};
        });
    QSignalSpy done(&runtime, &Runtime::turnFinished);
    QSignalSpy errors(&runtime, &Runtime::chatError);
    QVERIFY(runtime.sendMessage(QStringLiteral("状态如何")));
    QCOMPARE(requests, 1);
    QCOMPARE(done.size(), 1);
    QVERIFY(!done.takeFirst().first().toBool());
    QVERIFY(errors.isEmpty());
    QVERIFY2(!body.contains("\"thinking\""),
             "OpenAI-compatible payloads must never carry a thinking key");
  }

  // CLI backends own their reasoning behavior: Unsupported regardless of a
  // thinking-capable model name.
  {
    Runtime runtime(registry_.get());
    Runtime::Config cfg;
    cfg.protocol = OWzx::AiApiProtocol::CliClaude;
    cfg.model = QStringLiteral("claude-sonnet-4-20250514");
    runtime.configure(cfg);
    QCOMPARE(runtime.thinkingCapability(), Runtime::ThinkingCapability::Unsupported);
  }

  // AiViewModel string surface: sticky per-request choice, reactive composer
  // state (thinkingChoiceChanged / thinkingPolicyChanged), and the payload
  // policy the choices drive.
  {
    Runtime runtime(registry_.get());
    Runtime::Config cfg;
    cfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
    cfg.apiKey = QStringLiteral("test-key");
    cfg.model = QStringLiteral("glm-5.3-flash");
    runtime.configure(cfg);
    QVERIFY(runtime.start());
    AiViewModel vm(&runtime);
    vm.setEnabled(true);
    QCOMPARE(vm.thinkingChoice(), QStringLiteral("auto"));
    QCOMPARE(vm.thinkingSupported(), true);
    QSignalSpy choiceChanged(&vm, &AiViewModel::thinkingChoiceChanged);
    QSignalSpy policyChanged(&vm, &AiViewModel::thinkingPolicyChanged);
    vm.setThinkingChoice(QStringLiteral("nonsense"));
    QCOMPARE(vm.thinkingChoice(), QStringLiteral("auto"));
    QCOMPARE(choiceChanged.size(), 0);
    vm.setThinkingChoice(QStringLiteral("deep"));
    QCOMPARE(vm.thinkingChoice(), QStringLiteral("deep"));
    QCOMPARE(runtime.thinkingChoice(), Runtime::ThinkingChoice::Enabled);
    QCOMPARE(choiceChanged.size(), 1);

    QByteArray body;
    int requests = 0;
    const auto respondText = [&body, &requests](const char *replyText) {
      return [&body, &requests, replyText](
                 const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
                 const QByteArray &payload, Runtime::ChunkCallback onChunk,
                 Runtime::FinishedCallback onFinished) -> Runtime::AbortCallback {
        ++requests;
        body = payload;
        onChunk(QStringLiteral("event: content_block_start\n"
                               "data: {\"type\":\"content_block_start\",\"index\":0,"
                               "\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
                               "event: content_block_delta\n"
                               "data: {\"type\":\"content_block_delta\",\"index\":0,"
                               "\"delta\":{\"type\":\"text_delta\",\"text\":\"%1\"}}\n\n"
                               "event: message_delta\n"
                               "data: {\"type\":\"message_delta\","
                               "\"delta\":{\"stop_reason\":\"end_turn\"}}\n\n")
                    .arg(QString::fromLatin1(replyText))
                    .toUtf8());
        onFinished(200, {});
        return {};
      };
    };
    runtime.setRequestSenderForTest(respondText("好"));
    QSignalSpy done(&runtime, &Runtime::turnFinished);
    QSignalSpy errors(&runtime, &Runtime::chatError);

    // (1) GLM × deep (the composer "深度" choice over the GLM Flash fast
    // default): an explicit enabled flag WITHOUT budget_tokens.
    QVERIFY(vm.sendMessage(QStringLiteral("深度问题")));
    QCOMPARE(requests, 1);
    QVERIFY2(body.contains("\"thinking\":{\"type\":\"enabled\"}"),
             "the deep choice must enable GLM thinking");
    QVERIFY2(!body.contains("budget_tokens"),
             "GLM thinking must never carry a budget_tokens field");
    QVERIFY2(body.contains("\"max_tokens\":16384"),
             "Flash deep keeps the 16384 fast ceiling");
    QCOMPARE(done.size(), 1);
    QVERIFY(errors.isEmpty());

    // (2) Budgeted × deep: the same sticky choice on the Claude model keeps
    // the capped budget (QJsonObject serializes keys lexicographically:
    // budget_tokens precedes type inside the thinking object).
    cfg.model = QStringLiteral("claude-sonnet-4-20250514");
    runtime.configure(cfg);
    QCOMPARE(policyChanged.size(), 1);
    QVERIFY(runtime.start());
    body.clear();
    QVERIFY(vm.sendMessage(QStringLiteral("深度思考一下")));
    QCOMPARE(requests, 2);
    QVERIFY2(body.contains("\"thinking\":{\"budget_tokens\":2048"),
             "the deep choice on a budgeted model must keep the budget");
    QVERIFY2(body.contains("\"type\":\"enabled\""),
             "the deep choice on a budgeted model must enable thinking");
    QVERIFY2(body.contains("\"max_tokens\":16384"),
             "budgeted deep keeps the 16384 fast ceiling");
    QCOMPARE(done.size(), 2);
    QVERIFY(errors.isEmpty());

    // (3) Switching the model flips the capability class reactively; an
    // unsupported model ignores the override defensively while the sticky
    // choice itself is preserved.
    cfg.model = QStringLiteral("text-only-model");
    runtime.configure(cfg);
    QVERIFY(runtime.start());
    QCOMPARE(vm.thinkingSupported(), false);
    QCOMPARE(policyChanged.size(), 2);
    body.clear();
    QVERIFY(vm.sendMessage(QStringLiteral("普通问题")));
    QCOMPARE(requests, 3);
    QVERIFY2(!body.contains("\"thinking\""),
             "an unsupported model must not receive a thinking config even when deep is selected");
    QCOMPARE(runtime.thinkingChoice(), Runtime::ThinkingChoice::Enabled);
    QCOMPARE(done.size(), 3);
    QVERIFY(errors.isEmpty());

    // (4) The fast choice on the Budgeted model omits the thinking key
    // entirely (the composer "快速" choice over the Claude budget default).
    cfg.model = QStringLiteral("claude-sonnet-4-20250514");
    runtime.configure(cfg);
    QVERIFY(runtime.start());
    vm.setThinkingChoice(QStringLiteral("fast"));
    QCOMPARE(vm.thinkingChoice(), QStringLiteral("fast"));
    body.clear();
    QVERIFY(vm.sendMessage(QStringLiteral("快问快答")));
    QCOMPARE(requests, 4);
    QVERIFY2(!body.contains("\"thinking\""),
             "the fast choice must omit the thinking key on budgeted models");
    QVERIFY(!body.contains("budget_tokens"));
    QCOMPARE(done.size(), 4);
    QVERIFY(errors.isEmpty());
  }
}

void AppToolTests::anthropicThinkingOnlyTruncationSurfacesStopReason() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  cfg.apiKey = QStringLiteral("test-key");
  cfg.model = QStringLiteral("glm-5.3-flash");
  runtime.configure(cfg);
  QVERIFY(runtime.start());

  runtime.setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
          const QByteArray &,
          OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
          OWzx::NativeAiAgentRuntime::FinishedCallback onFinished)
          -> OWzx::NativeAiAgentRuntime::AbortCallback {
        // GLM spent the whole budget inside thinking and produced no visible
        // reply or tool call: stop_reason=max_tokens with an empty turn.
        onChunk("event: message_start\n"
                "data: {\"type\":\"message_start\",\"message\":{\"id\":\"msg_1\"}}\n\n"
                "event: content_block_start\n"
                "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\"}}\n\n"
                "event: content_block_delta\n"
                "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"长推理\"}}\n\n"
                "event: message_delta\n"
                "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"max_tokens\"}}\n\n");
        onFinished(200, {});
        return {};
      });

  QSignalSpy done(&runtime, &OWzx::NativeAiAgentRuntime::turnFinished);
  QSignalSpy errors(&runtime, &OWzx::NativeAiAgentRuntime::chatError);
  QVERIFY(runtime.sendMessage(QStringLiteral("复杂问题")));
  QCOMPARE(done.size(), 1);
  QVERIFY(done.takeFirst().first().toBool());
  QCOMPARE(errors.size(), 1);
  const QString message = errors.takeFirst().first().toString();
  QVERIFY2(message.contains(QStringLiteral("max_tokens")),
           qPrintable(QStringLiteral("error must surface the stop reason, got: %1").arg(message)));
  QVERIFY(!message.isEmpty());
  // The failed assistant turn must not enter history (no empty blocks).
  QCOMPARE(runtime.historySize(), 1);
}

void AppToolTests::anthropicMergesConsecutiveUserTurnsAfterFailedTurn() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  cfg.apiKey = QStringLiteral("test-key");
  cfg.model = QStringLiteral("glm-5.3-flash");
  runtime.configure(cfg);
  QVERIFY(runtime.start());

  int round = 0;
  QList<QByteArray> bodies;
  runtime.setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
          const QByteArray &body,
          OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
          OWzx::NativeAiAgentRuntime::FinishedCallback onFinished)
          -> OWzx::NativeAiAgentRuntime::AbortCallback {
        bodies.append(body);
        if (++round == 1) {
          // Empty stream: stop_reason only, no content blocks at all.
          onChunk("event: message_delta\n"
                  "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}\n\n");
          onFinished(200, {});
        } else {
          onChunk("event: content_block_start\n"
                  "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"好的\"}}\n\n"
                  "event: message_delta\n"
                  "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}\n\n");
          onFinished(200, {});
        }
        return {};
      });

  QSignalSpy done(&runtime, &OWzx::NativeAiAgentRuntime::turnFinished);
  QSignalSpy errors(&runtime, &OWzx::NativeAiAgentRuntime::chatError);
  QVERIFY(runtime.sendMessage(QStringLiteral("第一次提问")));
  QCOMPARE(done.size(), 1);
  QVERIFY(done.takeFirst().first().toBool());
  QCOMPARE(errors.size(), 1);
  QVERIFY(errors.takeFirst().first().toString().contains(QStringLiteral("end_turn")));

  // The failed turn left a user-role history tail; the follow-up must merge
  // into ONE user message (strict Anthropic-compatible endpoints reject
  // consecutive user messages).
  QVERIFY(runtime.sendMessage(QStringLiteral("第二次提问")));
  QCOMPARE(round, 2);
  const QByteArray body = bodies.at(1);
  int userMessages = 0;
  for (int i = body.indexOf("\"role\":\"user\""); i >= 0;
       i = body.indexOf("\"role\":\"user\"", i + 1))
    ++userMessages;
  QCOMPARE(userMessages, 1);
  QVERIFY(body.contains("第一次提问"));
  QVERIFY(body.contains("第二次提问"));
  QCOMPARE(done.size(), 1);
  QVERIFY(!done.takeFirst().first().toBool());
  QVERIFY(errors.isEmpty());
}

void AppToolTests::openAiReasoningOnlyTurnSurfacesDiagnostic() {
  // Parser level: a reasoning-only stream must flag the empty turn.
  OWzx::OpenAiSseParser parser;
  parser.feed(
      "data: {\"choices\":[{\"delta\":{\"role\":\"assistant\",\"reasoning_content\":\"链式思考\"},\"finish_reason\":null}]}\n\n"
      "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
      "data: [DONE]\n\n");
  const OWzx::SseTurnParseResult result = parser.finalize();
  QVERIFY(!result.hasError);
  QVERIFY(result.assistantText.isEmpty());
  QVERIFY(result.toolCalls.isEmpty());
  QCOMPARE(result.stopReason, QStringLiteral("stop"));
  QCOMPARE(result.diagnostic, QStringLiteral("reasoning_only"));

  // Runtime level: the OpenAI-compatible endpoint path reports the failure.
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("http://localhost:8080/v1");
  cfg.apiKey = QStringLiteral("test-key");
  cfg.model = QStringLiteral("reasoning-model");
  runtime.configure(cfg);
  QCOMPARE(runtime.resolvedProtocol(), OWzx::AiApiProtocol::OpenAi);
  QVERIFY(runtime.start());
  runtime.setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
          const QByteArray &,
          OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
          OWzx::NativeAiAgentRuntime::FinishedCallback onFinished)
          -> OWzx::NativeAiAgentRuntime::AbortCallback {
        onChunk("data: {\"choices\":[{\"delta\":{\"reasoning_content\":\"思考\"},\"finish_reason\":null}]}\n\n"
                "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"stop\"}]}\n\n"
                "data: [DONE]\n\n");
        onFinished(200, {});
        return {};
      });
  QSignalSpy done(&runtime, &OWzx::NativeAiAgentRuntime::turnFinished);
  QSignalSpy errors(&runtime, &OWzx::NativeAiAgentRuntime::chatError);
  QVERIFY(runtime.sendMessage(QStringLiteral("推理-only 回复")));
  QCOMPARE(done.size(), 1);
  QVERIFY(done.takeFirst().first().toBool());
  QCOMPARE(errors.size(), 1);
  QVERIFY(!errors.takeFirst().first().toString().isEmpty());
}

void AppToolTests::jsonResponsesSurfaceStatusSnippetAndKeepThinking() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("http://localhost:8080/v1/messages");
  cfg.apiKey = QStringLiteral("test-key");
  // Thinking replay (step 3 below) requires ThinkingMode::Enabled; glm-5*
  // models map to Disabled and never replay prior thinking blocks — that
  // no-replay contract is covered by
  // anthropicMultiTurnReplaysThinkingBlocksInHistory (b).
  cfg.model = QStringLiteral("claude-sonnet-4-20250514");
  runtime.configure(cfg);
  QVERIFY(runtime.start());

  int round = 0;
  QList<QByteArray> bodies;
  QByteArray response;
  runtime.setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
          const QByteArray &body,
          OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
          OWzx::NativeAiAgentRuntime::FinishedCallback onFinished)
          -> OWzx::NativeAiAgentRuntime::AbortCallback {
        bodies.append(body);
        for (char byte : response)
          onChunk(QByteArray(1, byte));
        onFinished(200, {});
        return {};
      });

  QSignalSpy done(&runtime, &OWzx::NativeAiAgentRuntime::turnFinished);
  QSignalSpy errors(&runtime, &OWzx::NativeAiAgentRuntime::chatError);

  // 1. Non-SSE JSON with thinking + text succeeds and PRESERVES the thinking
  //    block for multi-turn replay.
  response = R"({"type":"message","content":[)"
             R"({"type":"thinking","thinking":"静默推理","signature":"sigJSON"},)"
             R"({"type":"text","text":"收到"}],"stop_reason":"end_turn"})";
  QVERIFY(runtime.sendMessage(QStringLiteral("非流式回复")));
  QCOMPARE(done.size(), 1);
  QVERIFY(!done.takeFirst().first().toBool());
  QVERIFY(errors.isEmpty());

  // 2. Empty non-SSE content must surface HTTP status and a body snippet
  //    instead of the bare generic message.
  response = R"({"marker":"EMPTY_BODY_MARKER","type":"message","content":[]})";
  QVERIFY(runtime.sendMessage(QStringLiteral("空回复")));
  QCOMPARE(done.size(), 1);
  QVERIFY(done.takeFirst().first().toBool());
  QCOMPARE(errors.size(), 1);
  const QString message = errors.takeFirst().first().toString();
  QVERIFY2(message.contains(QStringLiteral("EMPTY_BODY_MARKER")),
           qPrintable(QStringLiteral("error must carry a body snippet, got: %1").arg(message)));
  QVERIFY2(message.contains(QStringLiteral("HTTP 200")),
           qPrintable(QStringLiteral("error must carry the HTTP status, got: %1").arg(message)));

  // 3. The follow-up request must replay the JSON-sourced thinking block.
  response = R"({"type":"message","content":[{"type":"text","text":"继续"}],"stop_reason":"end_turn"})";
  QVERIFY(runtime.sendMessage(QStringLiteral("追问一句")));
  QCOMPARE(bodies.size(), 3);
  QVERIFY2(bodies.at(2).contains("sigJSON"),
           "follow-up request must replay thinking captured from a non-SSE response");
  QCOMPARE(done.size(), 1);
  QVERIFY(!done.takeFirst().first().toBool());

  // 4. A malformed tool_use block (no name) must fail the turn with a
  //    diagnostic rather than executing a substituted call.
  response = R"({"type":"message","content":[{"type":"tool_use","id":"bad","input":{}}],"stop_reason":"tool_use"})";
  QVERIFY(runtime.sendMessage(QStringLiteral("坏工具调用")));
  QCOMPARE(done.size(), 1);
  QVERIFY(done.takeFirst().first().toBool());
  QCOMPARE(errors.size(), 1);
  QVERIFY(!errors.takeFirst().first().toString().isEmpty());
}

void AppToolTests::nativeAiRuntimeAllowsKeylessLoopbackOnly() {
  using Runtime = OWzx::NativeAiAgentRuntime;
  int aborted = 0;
  Runtime runtime(registry_.get());
  const auto *manager = runtime.findChild<QNetworkAccessManager *>();
  QVERIFY(manager);
  QCOMPARE(manager->redirectPolicy(), QNetworkRequest::SameOriginRedirectPolicy);
  QCOMPARE(runtime.resolvedEndpointUrl(), QUrl("https://open.bigmodel.cn/api/anthropic/v1/messages"));
  AiViewModel vm(&runtime);
  Runtime::Config cfg;
  cfg.apiKey = QStringLiteral("  ");
  QList<QPair<QByteArray, QByteArray>> captured;
  int requests = 0;
  QUrl destination;
  QByteArray payload;
  Runtime::ChunkCallback chunk;
  Runtime::FinishedCallback finish;
  runtime.setRequestSenderForTest(
      [&](const QUrl &url, const QList<QPair<QByteArray, QByteArray>> &headers,
          const QByteArray &body, Runtime::ChunkCallback onChunk, Runtime::FinishedCallback onFinished) {
        ++requests;
        captured = headers;
        destination = url;
        payload = body;
        chunk = std::move(onChunk);
        finish = std::move(onFinished);
        return Runtime::AbortCallback([&aborted] { ++aborted; });
      });

  for (const auto *url : {"http://localhost:11434/v1", "https://127.0.0.1:8080",
                          "http://[::1]:8080/v1/messages"}) {
    cfg.baseUrl = QString::fromLatin1(url);
    runtime.configure(cfg);
    QVERIFY(runtime.configured());
    QVERIFY(runtime.start());
    QVERIFY(!vm.sendMessage(QStringLiteral("disabled")));
    vm.setEnabled(true);
    const int before = requests;
    QVERIFY(vm.sendMessage(QStringLiteral("hello")));
    QCOMPARE(requests, before + 1);
    bool version = false;
    for (const auto &header : captured) {
      QVERIFY(header.first.toLower() != "authorization");
      QVERIFY(header.first.toLower() != "x-api-key");
      version |= header.first == "anthropic-version";
    }
    QCOMPARE(version, runtime.resolvedProtocol() == OWzx::AiApiProtocol::Anthropic);
    cfg.baseUrl = QStringLiteral("https://localhost.example.org");
    runtime.configure(cfg);
    QVERIFY(!runtime.running());
    QVERIFY(!runtime.busy());
    QVERIFY(!runtime.configured());
    vm.setEnabled(false);
  }
  for (const auto *url : {"https://localhost@remote.invalid", "https://127.0.0.1.example.org",
                          "https://remote.invalid/://localhost", "file://localhost/test", ""}) {
    cfg.baseUrl = QString::fromLatin1(url);
    runtime.configure(cfg);
    QVERIFY(!runtime.configured());
    QVERIFY(!runtime.start());
    QVERIFY(!runtime.sendMessage(QStringLiteral("no request")));
  }
  cfg.apiKey = QStringLiteral("fake-key");
  for (const auto *url : {"", "file://localhost/test", "https:///missing-host",
                          "http://user@localhost", "http://localhost/#fragment"}) {
    cfg.baseUrl = QString::fromLatin1(url);
    runtime.configure(cfg);
    QVERIFY(!runtime.sendMessage(QStringLiteral("no request")));
  }
  QCOMPARE(requests, 3);

  cfg.baseUrl = QStringLiteral("http://localhost:8080/a/v1");
  runtime.configure(cfg);
  QVERIFY(runtime.sendMessage(QStringLiteral("private-old-turn")));
  const auto oldChunk = chunk;
  const auto oldFinish = finish;
  const int before = aborted;
  QSignalSpy reset(&runtime, &Runtime::conversationReset);
  cfg.baseUrl = QStringLiteral("http://localhost:8080/b/v1?version=1");
  runtime.configure(cfg);
  QCOMPARE(aborted, before + 1);
  QCOMPARE(reset.size(), 1);
  QVERIFY(vm.messages().isEmpty());
  QCOMPARE(runtime.historySize(), 0);
  QVERIFY(runtime.sendMessage(QStringLiteral("new-turn")));
  QCOMPARE(destination, QUrl("http://localhost:8080/b/v1/chat/completions?version=1"));
  QVERIFY(payload.contains("new-turn"));
  QVERIFY(!payload.contains("private-old-turn"));
  QSignalSpy delta(&runtime, &Runtime::assistantDelta);
  oldChunk(R"(data: {"choices":[{"delta":{"content":"stale"}}]})" "\n\n");
  oldFinish(500, QStringLiteral("stale failure"));
  QVERIFY(delta.isEmpty());
  QVERIFY(runtime.busy());
  QCOMPARE(runtime.historySize(), 1);
  runtime.stop();
}

void AppToolTests::nativeAiRuntimeAcceptsChunkedJson_data() {
  QTest::addColumn<bool>("anthropic");
  QTest::newRow("openai-compatible") << false;
  QTest::newRow("anthropic") << true;
}

void AppToolTests::nativeAiRuntimeAcceptsChunkedJson() {
  QFETCH(bool, anthropic);
  using Runtime = OWzx::NativeAiAgentRuntime;
  Runtime runtime(registry_.get());
  Runtime::Config cfg;
  cfg.baseUrl = anthropic ? QStringLiteral("http://localhost:8080/v1/messages")
                          : QStringLiteral("http://localhost:8080/v1");
  runtime.configure(cfg);
  QVERIFY(runtime.start());
  QByteArray response;
  bool streaming = true;
  runtime.setRequestSenderForTest(
      [&](const QUrl &, const auto &, const QByteArray &body, Runtime::ChunkCallback chunk,
          Runtime::FinishedCallback finish) -> Runtime::AbortCallback {
        streaming &= QJsonDocument::fromJson(body).object().value("stream").toBool();
        // No SSE framing or trailing newline. Split even UTF-8 code points.
        for (char byte : response)
          chunk(QByteArray(1, byte));
        finish(200, {});
        return {};
      });
  QSignalSpy text(&runtime, &Runtime::assistantTextChanged);
  QSignalSpy errors(&runtime, &Runtime::chatError);
  QSignalSpy done(&runtime, &Runtime::turnFinished);
  QSignalSpy permission(&runtime, &Runtime::permissionRequested);

  AiViewModel vm(&runtime);
  vm.setEnabled(true);
  response = anthropic
      ? R"({"type":"message","content":[{"type":"text","text":"打印板"}],"stop_reason":"end_turn"})"
      : R"({"choices":[{"message":{"role":"assistant","content":"打印板"},"finish_reason":"stop"}]})";
  QVERIFY(vm.sendMessage(QStringLiteral("status")));
  QVERIFY(!vm.messages().isEmpty());
  const auto bubble = vm.messages().last().toMap();
  QCOMPARE(bubble.value("kind").toString(), QStringLiteral("assistant"));
  QCOMPARE(bubble.value("text").toString(), QStringLiteral("打印板"));
  QVERIFY(!bubble.value("streaming").toBool());
  QCOMPARE(text.size(), 1);
  QCOMPARE(text.first().first().toString(), QStringLiteral("打印板"));
  QCOMPARE(done.size(), 1);
  QVERIFY(!done.takeFirst().first().toBool());
  QVERIFY(errors.isEmpty());

  for (bool providerError : {true, false}) {
    response = providerError ? R"({"type":"error","error":{"message":"offline rejection"}})"
                             : anthropic ? R"({"type":"message","content":[]})"
                                         : R"({"choices":[{"message":{"content":""}}]})";
    QVERIFY(runtime.sendMessage(QStringLiteral("retry")));
    QCOMPARE(done.size(), 1);
    QVERIFY(done.takeFirst().first().toBool());
    QCOMPARE(errors.size(), 1);
    const auto message = errors.takeFirst().first().toString();
    QVERIFY(!message.isEmpty());
    if (providerError)
      QVERIFY(message.contains(QStringLiteral("offline rejection")));
    QCOMPARE(text.size(), 1);
    QVERIFY(!runtime.busy());
  }

  response = anthropic
      ? R"({"type":"message","content":[{"type":"tool_use","id":"del","name":"delete_object","input":{"index":0}}],"stop_reason":"tool_use"})"
      : R"({"choices":[{"message":{"content":null,"tool_calls":[{"id":"del","type":"function","function":{"name":"delete_object","arguments":"{\"index\":0}"}}]},"finish_reason":"tool_calls"}]})";
  QSignalSpy executed(&runtime, &Runtime::toolUseFinished);
  const int before = editor_->objectCount();
  QVERIFY(runtime.sendMessage(QStringLiteral("delete")));
  QVERIFY(streaming);
  QCOMPARE(permission.size(), 1);
  QCOMPARE(permission.first().at(1).toString(), QStringLiteral("delete_object"));
  QCOMPARE(permission.first().at(2).toJsonObject().value("index").toInt(-1), 0);
  QVERIFY(executed.isEmpty());
  QVERIFY(runtime.busy());
  QVERIFY(done.isEmpty());
  runtime.cancelTurn();
  QCOMPARE(editor_->objectCount(), before);
}

void AppToolTests::nativeAiRuntimeExecutesMultiTurnToolLoopInProcess() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  AiViewModel vm(&runtime);
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  cfg.apiKey = QStringLiteral("test-key");
  cfg.model = QStringLiteral("glm-test");
  runtime.configure(cfg);
  QCOMPARE(runtime.resolvedProtocol(), OWzx::AiApiProtocol::Anthropic);
  QVERIFY(runtime.start());
  vm.setEnabled(true);
  QVERIFY(vm.installed());
  QVERIFY(vm.available());

  int round = 0;
  QList<QByteArray> capturedBodies;
  runtime.setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
          const QByteArray &body,
          OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
          OWzx::NativeAiAgentRuntime::FinishedCallback onFinished) -> OWzx::NativeAiAgentRuntime::AbortCallback {
        capturedBodies.append(body);
        const int cur = ++round;
        if (cur == 1) {
          onChunk("event: content_block_start\n"
                  "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"tool_use\",\"id\":\"tu_state\",\"name\":\"get_app_state\",\"input\":{}}}\n\n"
                  "event: message_delta\n"
                  "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"}}\n\n");
          onFinished(200, {});
        } else {
          onChunk("event: content_block_start\n"
                  "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
                  "event: content_block_delta\n"
                  "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"当前打印板\"}}\n\n"
                  "event: content_block_delta\n"
                  "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"状态已获取\"}}\n\n"
                  "event: message_delta\n"
                  "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}\n\n");
          onFinished(200, {});
        }
        return {};
      });

  QSignalSpy toolStarted(&runtime, &OWzx::NativeAiAgentRuntime::toolUseStarted);
  QSignalSpy toolFinished(&runtime, &OWzx::NativeAiAgentRuntime::toolUseFinished);
  QSignalSpy turnFinished(&runtime, &OWzx::NativeAiAgentRuntime::turnFinished);

  QVERIFY(vm.sendMessage(QStringLiteral("查看当前状态")));
  QCOMPARE(round, 2);
  QCOMPARE(toolStarted.size(), 1);
  QCOMPARE(toolFinished.size(), 1);
  QCOMPARE(toolFinished.first().at(1).toBool(), true);
  QCOMPARE(turnFinished.size(), 1);
  QCOMPARE(turnFinished.first().at(0).toBool(), false);
  QVERIFY(!runtime.busy());

  // Second request payload must include the in-process tool_result block.
  QVERIFY(capturedBodies.size() == 2);
  QVERIFY(capturedBodies.at(1).contains("\"tool_result\""));
  QVERIFY(capturedBodies.at(1).contains("\"tu_state\""));

  // AiViewModel must merge streaming deltas into ONE finalized assistant bubble.
  int assistantBubblesWithFinalText = 0;
  for (const QVariant &v : vm.messages()) {
    const QVariantMap m = v.toMap();
    if (m.value(QStringLiteral("kind")).toString() == QLatin1String("assistant")
        && m.value(QStringLiteral("text")).toString() == QStringLiteral("当前打印板状态已获取")) {
      ++assistantBubblesWithFinalText;
      QCOMPARE(m.value(QStringLiteral("streaming")).toBool(), false);
    }
  }
  QCOMPARE(assistantBubblesWithFinalText, 1);
}

void AppToolTests::aiMessageModelStreamsDeltasInPlaceWithoutReset() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  cfg.apiKey = QStringLiteral("test-key");
  cfg.model = QStringLiteral("glm-test");
  runtime.configure(cfg);
  QCOMPARE(runtime.resolvedProtocol(), OWzx::AiApiProtocol::Anthropic);
  QVERIFY(runtime.start());
  AiViewModel vm(&runtime);
  vm.setEnabled(true);

  QAbstractListModel *model = vm.messageModel();
  QVERIFY(model != nullptr);
  QCOMPARE(vm.messageCount(), 0);
  QCOMPARE(model->rowCount(), 0);

  QSignalSpy resetSpy(model, &QAbstractListModel::modelReset);
  QSignalSpy insertSpy(model, &QAbstractListModel::rowsInserted);
  QSignalSpy changedSpy(model, &QAbstractListModel::dataChanged);

  runtime.setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
          const QByteArray &,
          OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
          OWzx::NativeAiAgentRuntime::FinishedCallback onFinished)
          -> OWzx::NativeAiAgentRuntime::AbortCallback {
        const auto textDelta = [](const char *text) {
          return QStringLiteral(
                     "event: content_block_delta\n"
                     "data: {\"type\":\"content_block_delta\",\"index\":0,"
                     "\"delta\":{\"type\":\"text_delta\",\"text\":\"%1\"}}\n\n")
              .arg(QString::fromUtf8(text))
              .toUtf8();
        };
        [&]() {
          onChunk("event: content_block_start\n"
                  "data: {\"type\":\"content_block_start\",\"index\":0,"
                  "\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n");
          onChunk(textDelta("第一段"));
          // First token appends the streaming assistant row (user bubble + 1).
          QCOMPARE(model->rowCount(), 2);
          QCOMPARE(vm.messageCount(), 2);
          QCOMPARE(insertSpy.size(), 2);
          QCOMPARE(resetSpy.size(), 0);
          QCOMPARE(changedSpy.size(), 0);

          // Subsequent tokens must be dataChanged-only: rowCount preserved,
          // no rowsInserted, no modelReset.
          onChunk(textDelta("第二段"));
          QCOMPARE(model->rowCount(), 2);
          QCOMPARE(vm.messageCount(), 2);
          QCOMPARE(resetSpy.size(), 0);
          QCOMPARE(insertSpy.size(), 2);
          QCOMPARE(changedSpy.size(), 1);
          {
            const auto args = changedSpy.last();
            QCOMPARE(qvariant_cast<QModelIndex>(args.at(0)).row(), 1);
            QCOMPARE(qvariant_cast<QModelIndex>(args.at(1)).row(), 1);
            const auto roles = args.at(2).value<QList<int>>();
            QVERIFY(roles.contains(AiMessageListModel::TextRole));
            QVERIFY(roles.contains(AiMessageListModel::EntryRole));
          }
          // The mid-stream text is already readable through the entry role.
          const QVariantMap mid = model->index(1, 0).data(AiMessageListModel::EntryRole).toMap();
          QCOMPARE(mid.value(QStringLiteral("text")).toString(), QStringLiteral("第一段第二段"));
          QVERIFY(mid.value(QStringLiteral("streaming")).toBool());

          onChunk(textDelta("第三段"));
          QCOMPARE(model->rowCount(), 2);
          QCOMPARE(changedSpy.size(), 2);

          onFinished(200, {});
        }();
        return {};
      });

  QVERIFY(vm.sendMessage(QStringLiteral("查看状态")));

  // finalizeStreamingBubble cleared the streaming flag via dataChanged (the
  // assistantTextChanged boundary), still without reset or insert.
  QCOMPARE(resetSpy.size(), 0);
  QCOMPARE(insertSpy.size(), 2);
  QCOMPARE(changedSpy.size(), 3);
  QCOMPARE(model->rowCount(), 2);
  QCOMPARE(vm.messageCount(), 2);
  {
    const auto args = changedSpy.last();
    QCOMPARE(qvariant_cast<QModelIndex>(args.at(0)).row(), 1);
    QCOMPARE(qvariant_cast<QModelIndex>(args.at(1)).row(), 1);
    const auto roles = args.at(2).value<QList<int>>();
    QVERIFY(roles.contains(AiMessageListModel::StreamingRole));
    QVERIFY(roles.contains(AiMessageListModel::TextRole));
  }
  const QModelIndex assistantRow = model->index(1, 0);
  QCOMPARE(assistantRow.data(AiMessageListModel::KindRole).toString(), QStringLiteral("assistant"));
  QCOMPARE(assistantRow.data(AiMessageListModel::TextRole).toString(),
           QStringLiteral("第一段第二段第三段"));
  QCOMPARE(assistantRow.data(AiMessageListModel::StreamingRole).toBool(), false);
  const QVariantMap finalized = assistantRow.data(AiMessageListModel::EntryRole).toMap();
  QVERIFY(!finalized.value(QStringLiteral("streaming")).toBool());

  // The compat QVariantList property stays in sync with the model rows.
  QCOMPARE(vm.messages().size(), 2);
  QCOMPARE(vm.messages().last().toMap().value(QStringLiteral("text")).toString(),
           QStringLiteral("第一段第二段第三段"));

  // finalizeStreamingBubble via the tool boundary (toolUseStarted arrives
  // while a fresh bubble streams): clears streaming through dataChanged,
  // still no reset.
  const int rowsBefore = model->rowCount();
  emit runtime.assistantDelta(QStringLiteral("调用工具前"));
  QCOMPARE(model->rowCount(), rowsBefore + 1);
  QCOMPARE(insertSpy.size(), 3);
  QVERIFY(model->index(rowsBefore, 0).data(AiMessageListModel::StreamingRole).toBool());
  const int changedBefore = changedSpy.size();
  emit runtime.toolUseStarted(QStringLiteral("tu_1"), QStringLiteral("get_app_state"), {});
  QCOMPARE(resetSpy.size(), 0);
  QCOMPARE(changedSpy.size(), changedBefore + 1);
  // The finalize was dataChanged; only the new tool card row was inserted.
  QCOMPARE(insertSpy.size(), 4);
  {
    const auto args = changedSpy.last();
    QCOMPARE(qvariant_cast<QModelIndex>(args.at(0)).row(), rowsBefore);
    QVERIFY(args.at(2).value<QList<int>>().contains(AiMessageListModel::StreamingRole));
  }
  QVERIFY(!model->index(rowsBefore, 0).data(AiMessageListModel::StreamingRole).toBool());
}

void AppToolTests::streamingThinkingAndToolDraftLifecycleAnthropic() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  cfg.apiKey = QStringLiteral("test-key");
  cfg.model = QStringLiteral("glm-5.3-flash");
  runtime.configure(cfg);
  QVERIFY(runtime.start());
  AiViewModel vm(&runtime);
  vm.setEnabled(true);

  QAbstractListModel *model = vm.messageModel();
  QSignalSpy resetSpy(model, &QAbstractListModel::modelReset);

  // Record every distinct activity phase in order for the final contract.
  QStringList phaseLog;
  connect(&runtime, &OWzx::NativeAiAgentRuntime::activityChanged, &runtime,
          [&]() { phaseLog.append(runtime.activityPhase()); });
  QSignalSpy draftStarted(&runtime,
                          &OWzx::NativeAiAgentRuntime::toolDraftStarted);
  QSignalSpy draftProgress(&runtime,
                           &OWzx::NativeAiAgentRuntime::toolDraftProgress);

  int round = 0;
  runtime.setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
          const QByteArray &,
          OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
          OWzx::NativeAiAgentRuntime::FinishedCallback onFinished)
          -> OWzx::NativeAiAgentRuntime::AbortCallback {
        const int cur = ++round;
        if (cur == 1) {
          const QByteArray stream =
              "event: content_block_start\n"
              "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\"}}\n\n"
              "event: content_block_delta\n"
              "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"先想清楚\"}}\n\n"
              "event: content_block_delta\n"
              "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"再动手\"}}\n\n"
              "event: content_block_start\n"
              "data: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"tool_use\",\"id\":\"tu_draft1\",\"name\":\"get_app_state\",\"input\":{}}}\n\n"
              "event: content_block_delta\n"
              "data: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{\\\"detail\\\":\"}}\n\n"
              "event: content_block_delta\n"
              "data: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"true}\"}}\n\n"
              "event: message_delta\n"
              "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"}}\n\n";
          // Feed in 9-byte chunks to stress arbitrary SSE boundaries, and
          // assert the live model state between stages.
          int fed = 0;
          const auto feedUntil = [&](const QByteArray &marker) {
            const int end = stream.indexOf(marker) + marker.size();
            for (; fed < end; fed += 9)
              onChunk(stream.mid(fed, 9));
          };

          [&]() {
            // Stage 1: thinking deltas stream into ONE row via dataChanged.
            feedUntil("thinking\":\"先想清楚\"}");
            QCOMPARE(model->rowCount(), 2); // user + thinking
            QCOMPARE(resetSpy.size(), 0);
            QCOMPARE(runtime.activityPhase(), QStringLiteral("thinking"));
            QCOMPARE(model->index(1, 0).data(AiMessageListModel::KindRole).toString(),
                     QStringLiteral("thinking"));
            QVERIFY(model->index(1, 0).data(AiMessageListModel::StreamingRole).toBool());
            QVERIFY(!model->index(1, 0).data(AiMessageListModel::CollapsedRole).toBool());

            // Stage 2: more thinking appends to the same row (no insert).
            feedUntil("thinking\":\"再动手\"}");
            QCOMPARE(model->rowCount(), 2);
            QCOMPARE(model->index(1, 0).data(AiMessageListModel::TextRole).toString(),
                     QStringLiteral("先想清楚再动手"));

            // Stage 3: the tool_use start frame opens the live drafting card
            // and auto-collapses the thinking row.
            feedUntil("\"name\":\"get_app_state\",\"input\":{}}");
            QCOMPARE(draftStarted.size(), 1);
            QCOMPARE(draftStarted.first().at(0).toString(), QStringLiteral("tu_draft1"));
            QCOMPARE(model->rowCount(), 3); // user + thinking + tool draft
            QCOMPARE(runtime.activityPhase(), QStringLiteral("drafting_tool"));
            QVERIFY(model->index(1, 0).data(AiMessageListModel::KindRole).toString()
                    == QStringLiteral("thinking"));
            QVERIFY(!model->index(1, 0).data(AiMessageListModel::StreamingRole).toBool());
            QVERIFY(model->index(1, 0).data(AiMessageListModel::CollapsedRole).toBool());
            QCOMPARE(model->index(1, 0).data(AiMessageListModel::DurationMsRole).toLongLong() >= 0,
                     true);
            QCOMPARE(model->index(2, 0).data(AiMessageListModel::KindRole).toString(),
                     QStringLiteral("tool"));
            QVERIFY(model->index(2, 0).data(AiMessageListModel::DraftingRole).toBool());
            QCOMPARE(model->index(2, 0).data(AiMessageListModel::DraftBytesRole).toInt(), 0);
            // The friendly Chinese label decorates the draft card immediately.
            QVERIFY2(model->index(2, 0).data(AiMessageListModel::ToolLabelRole).toString()
                         .contains(QStringLiteral("状态")),
                     qPrintable(QStringLiteral("draft card must carry the friendly tool label, got: %1")
                                    .arg(model->index(2, 0)
                                             .data(AiMessageListModel::ToolLabelRole)
                                             .toString())));

            // Stage 4: draft progress. First partial emits (>=0-byte rule);
            // the tiny second partial stays below every threshold, so exactly
            // ONE progress event with 10 accumulated bytes.
            // Include the SSE block terminator: the parser only processes a
            // complete "\n\n"-delimited event, so stopping at the bare marker
            // could leave the block buffered when 9-byte chunking lands just
            // short of the "\n\n" (boundary-dependent, hence flaky here).
            feedUntil("partial_json\":\"{\\\"detail\\\":\"}}\n\n");
            QCOMPARE(draftProgress.size(), 1);
            QCOMPARE(draftProgress.first().at(0).toString(), QStringLiteral("tu_draft1"));
            QCOMPARE(draftProgress.first().at(2).toInt(), 10);
            QVERIFY(!draftProgress.first().at(3).toString().isEmpty());
            QCOMPARE(model->index(2, 0).data(AiMessageListModel::DraftBytesRole).toInt(), 10);

            // Stage 5: tail + stop_reason -> finalize -> tool executes ->
            // round 2 dispatches synchronously inside onFinished below.
            for (; fed < stream.size(); fed += 9)
              onChunk(stream.mid(fed, 9));
          }();
          onFinished(200, {});
          return {};
        }
        // Round 2: streaming text answer after the tool result.
        onChunk("event: content_block_start\n"
                "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
                "event: content_block_delta\n"
                "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"状态良好\"}}\n\n"
                "event: message_delta\n"
                "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}\n\n");
        onFinished(200, {});
        return {};
      });

  QSignalSpy done(&runtime, &OWzx::NativeAiAgentRuntime::turnFinished);
  QSignalSpy errors(&runtime, &OWzx::NativeAiAgentRuntime::chatError);
  QVERIFY(vm.sendMessage(QStringLiteral("查看状态")));
  QVERIFY(!runtime.busy());
  QCOMPARE(round, 2); // the tool executed in-process and round 2 dispatched
  QCOMPARE(done.size(), 1);
  QVERIFY(errors.isEmpty());

  // Phase contract: connecting -> thinking -> drafting_tool -> executing_tool
  // -> connecting(round 2) -> streaming_text -> "" (idle at finish).
  QCOMPARE(phaseLog,
           (QStringList{QStringLiteral("connecting"), QStringLiteral("thinking"),
                        QStringLiteral("drafting_tool"), QStringLiteral("executing_tool"),
                        QStringLiteral("connecting"), QStringLiteral("streaming_text"),
                        QString()}));
  QCOMPARE(runtime.activityPhase(), QString());
  QCOMPARE(runtime.activityText(), QString());
  QCOMPARE(runtime.turnDepth(), 0);
  QCOMPARE(resetSpy.size(), 0); // never reset during the whole turn

  // The tool card was upgraded IN PLACE: exactly one tool row, finished ok.
  int toolRows = 0;
  int thinkingRows = 0;
  for (int i = 0; i < model->rowCount(); ++i) {
    const QString kind = model->index(i, 0).data(AiMessageListModel::KindRole).toString();
    if (kind == QLatin1String("tool")) {
      ++toolRows;
      QVERIFY(!model->index(i, 0).data(AiMessageListModel::DraftingRole).toBool());
      QCOMPARE(model->index(i, 0).data(AiMessageListModel::ToolOkRole).toBool(), true);
      QVERIFY(model->index(i, 0).data(AiMessageListModel::DurationMsRole).toLongLong() >= 0);
      QVERIFY(model->index(i, 0).data(AiMessageListModel::StageTextRole).toString().isEmpty());
    } else if (kind == QLatin1String("thinking")) {
      ++thinkingRows;
      QVERIFY(!model->index(i, 0).data(AiMessageListModel::StreamingRole).toBool());
      QVERIFY(model->index(i, 0).data(AiMessageListModel::CollapsedRole).toBool());
    }
  }
  QCOMPARE(toolRows, 1); // zero duplicate tool cards
  QCOMPARE(thinkingRows, 1);
}

void AppToolTests::streamingReasoningAndToolDraftOpenAi() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("http://127.0.0.1:8080/v1");
  cfg.apiKey = QStringLiteral("test-key");
  cfg.model = QStringLiteral("reasoning-model");
  runtime.configure(cfg);
  QCOMPARE(runtime.resolvedProtocol(), OWzx::AiApiProtocol::OpenAi);
  QVERIFY(runtime.start());
  AiViewModel vm(&runtime);
  vm.setEnabled(true);

  QAbstractListModel *model = vm.messageModel();
  QSignalSpy resetSpy(model, &QAbstractListModel::modelReset);
  QSignalSpy draftStarted(&runtime,
                          &OWzx::NativeAiAgentRuntime::toolDraftStarted);

  int round = 0;
  runtime.setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
          const QByteArray &,
          OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
          OWzx::NativeAiAgentRuntime::FinishedCallback onFinished)
          -> OWzx::NativeAiAgentRuntime::AbortCallback {
        if (++round == 1) {
          // reasoning_content (no id on the tool_calls chunks: synthetic
          // call_idx_0 must be stable from draft through finalized call).
          onChunk("data: {\"choices\":[{\"delta\":{\"role\":\"assistant\",\"reasoning_content\":\"想想\"},\"finish_reason\":null}]}\n\n"
                  "data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"name\":\"get_app_state\",\"arguments\":\"{\\\"detail\\\":\"}}]},\"finish_reason\":null}]}\n\n");
          // Mid-stream assertions live in a void IIFE: QCOMPARE expands to a
          // bare `return;` on failure, illegal in this AbortCallback lambda.
          [&]() {
            QCOMPARE(runtime.activityPhase(), QStringLiteral("drafting_tool"));
            QCOMPARE(draftStarted.size(), 1);
            QCOMPARE(draftStarted.first().at(0).toString(), QStringLiteral("call_idx_0"));
            QCOMPARE(model->rowCount(), 3); // user + thinking + tool draft
            QCOMPARE(model->index(1, 0).data(AiMessageListModel::KindRole).toString(),
                     QStringLiteral("thinking"));
            QCOMPARE(model->index(2, 0).data(AiMessageListModel::DraftingRole).toBool(), true);
          }();
          onChunk("data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"function\":{\"arguments\":\"true}\"}}]},\"finish_reason\":null}]}\n\n"
                  "data: {\"choices\":[{\"delta\":{},\"finish_reason\":\"tool_calls\"}]}\n\n"
                  "data: [DONE]\n\n");
        } else {
          onChunk("data: {\"choices\":[{\"delta\":{\"content\":\"好的\"},\"finish_reason\":null}]}\n\n"
                  "data: [DONE]\n\n");
        }
        onFinished(200, {});
        return {};
      });

  QSignalSpy done(&runtime, &OWzx::NativeAiAgentRuntime::turnFinished);
  QSignalSpy errors(&runtime, &OWzx::NativeAiAgentRuntime::chatError);
  QVERIFY(vm.sendMessage(QStringLiteral("查看状态")));
  QCOMPARE(done.size(), 1);
  QVERIFY(errors.isEmpty());
  QCOMPARE(resetSpy.size(), 0);
  QCOMPARE(runtime.activityPhase(), QString());

  // Identical in-place upgrade contract: one tool row with the synthetic id,
  // finished ok; the reasoning row collapsed; a single assistant bubble.
  int toolRows = 0;
  for (int i = 0; i < model->rowCount(); ++i) {
    const QString kind = model->index(i, 0).data(AiMessageListModel::KindRole).toString();
    if (kind == QLatin1String("tool")) {
      ++toolRows;
      QCOMPARE(model->index(i, 0).data(AiMessageListModel::ToolOkRole).toBool(), true);
      QVERIFY(!model->index(i, 0).data(AiMessageListModel::DraftingRole).toBool());
    } else if (kind == QLatin1String("thinking")) {
      QVERIFY(model->index(i, 0).data(AiMessageListModel::CollapsedRole).toBool());
    } else if (kind == QLatin1String("assistant")) {
      QCOMPARE(model->index(i, 0).data(AiMessageListModel::TextRole).toString(),
               QStringLiteral("好的"));
      QCOMPARE(model->index(i, 0).data(AiMessageListModel::StreamingRole).toBool(), false);
    }
  }
  QCOMPARE(toolRows, 1);
}

void AppToolTests::cancelTurnCleansUpDraftingAndThinkingState() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  cfg.apiKey = QStringLiteral("test-key");
  cfg.model = QStringLiteral("glm-5.3-flash");
  runtime.configure(cfg);
  QVERIFY(runtime.start());
  AiViewModel vm(&runtime);
  vm.setEnabled(true);

  QAbstractListModel *model = vm.messageModel();
  OWzx::NativeAiAgentRuntime::ChunkCallback pendingChunk;
  OWzx::NativeAiAgentRuntime::FinishedCallback pendingFinish;
  runtime.setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
          const QByteArray &,
          OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
          OWzx::NativeAiAgentRuntime::FinishedCallback onFinished)
          -> OWzx::NativeAiAgentRuntime::AbortCallback {
        // Hold the stream mid-draft: thinking done, tool args streaming in,
        // no finish callback yet (network still open).
        onChunk("event: content_block_start\n"
                "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"thinking\",\"thinking\":\"\"}}\n\n"
                "event: content_block_delta\n"
                "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"中断前\"}}\n\n"
                "event: content_block_start\n"
                "data: {\"type\":\"content_block_start\",\"index\":1,\"content_block\":{\"type\":\"tool_use\",\"id\":\"tu_cancel\",\"name\":\"get_app_state\",\"input\":{}}}\n\n"
                "event: content_block_delta\n"
                "data: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{\\\"detail\\\":\"}}\n\n");
        pendingChunk = std::move(onChunk);
        pendingFinish = std::move(onFinished);
        return [&runtime] { QCOMPARE(runtime.busy(), true); };
      });

  QVERIFY(vm.sendMessage(QStringLiteral("取消我")));
  QVERIFY(runtime.busy());
  QCOMPARE(runtime.activityPhase(), QStringLiteral("drafting_tool"));
  QCOMPARE(model->rowCount(), 3);
  // Same lifecycle contract as streamingThinkingAndToolDraftLifecycleAnthropic:
  // the thinking row auto-collapsed and stopped streaming the moment the tool
  // draft opened (row 2 is the live drafting card).
  QVERIFY(model->index(1, 0).data(AiMessageListModel::CollapsedRole).toBool());
  QVERIFY(!model->index(1, 0).data(AiMessageListModel::StreamingRole).toBool());
  QVERIFY(model->index(2, 0).data(AiMessageListModel::DraftingRole).toBool());

  vm.cancelTurn();
  QVERIFY(!runtime.busy());
  QCOMPARE(runtime.activityPhase(), QString());
  QCOMPARE(runtime.activityText(), QString());
  QCOMPARE(runtime.turnDepth(), 0);
  for (int i = 0; i < model->rowCount(); ++i) {
    QVERIFY2(!model->index(i, 0).data(AiMessageListModel::StreamingRole).toBool(),
             qPrintable(QStringLiteral("row %1 stuck streaming after cancel").arg(i)));
    QVERIFY2(!model->index(i, 0).data(AiMessageListModel::DraftingRole).toBool(),
             qPrintable(QStringLiteral("row %1 stuck drafting after cancel").arg(i)));
  }

  // Stale callbacks after the cancel must be inert (token guard).
  pendingChunk(QByteArray("data: {\"type\":\"content_block_delta\",\"index\":1,\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"true}\"}}\n\n"));
  pendingFinish(200, {});
  QCOMPARE(model->rowCount(), 3);
  QVERIFY(!runtime.busy());
}

void AppToolTests::nativeAiRuntimeGatesDestructiveToolsOnPermission() {
  // Ensure one model is on the plate so delete_all (destructive) has observable effect.
  QVERIFY(registry_->execute(QStringLiteral("load_model"),
                             QJsonObject{{QStringLiteral("path"), kStlPath}}).ok);
  const int initialCount = editor_->objectCount();
  QVERIFY(initialCount >= 1);

  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("https://api.openai.com/v1");
  cfg.apiKey = QStringLiteral("test-key");
  cfg.model = QStringLiteral("gpt-test");
  runtime.configure(cfg);
  QCOMPARE(runtime.resolvedProtocol(), OWzx::AiApiProtocol::OpenAi);
  QVERIFY(runtime.start());

  int round = 0;
  QJsonArray followUpMessages;
  runtime.setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
          const QByteArray &body,
          OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
          OWzx::NativeAiAgentRuntime::FinishedCallback onFinished) -> OWzx::NativeAiAgentRuntime::AbortCallback {
        const int cur = ++round;
        if (cur == 6)
          followUpMessages = QJsonDocument::fromJson(body).object().value("messages").toArray();
        if (cur == 1 || cur == 3 || cur == 5) {
          onChunk("data: {\"choices\":[{\"delta\":{\"tool_calls\":[{\"index\":0,\"id\":\"call_del\",\"type\":\"function\",\"function\":{\"name\":\"delete_object\",\"arguments\":\"{\\\"index\\\":0}\"}}]},\"finish_reason\":\"tool_calls\"}]}\n\n"
                  "data: [DONE]\n\n");
          onFinished(200, {});
        } else {
          onChunk("data: {\"choices\":[{\"delta\":{\"content\":\"done\"},\"finish_reason\":\"stop\"}]}\n\n"
                  "data: [DONE]\n\n");
          onFinished(200, {});
        }
        return {};
      });

  QSignalSpy permSpy(&runtime, &OWzx::NativeAiAgentRuntime::permissionRequested);
  QSignalSpy doneSpy(&runtime, &OWzx::NativeAiAgentRuntime::turnFinished);

  // Case 1: User denies destructive action -> objects MUST remain untouched.
  QVERIFY(runtime.sendMessage(QStringLiteral("删除第一个模型")));
  QCOMPARE(permSpy.size(), 1);
  QVERIFY(runtime.busy());
  QCOMPARE(editor_->objectCount(), initialCount);
  const int denyCallId = permSpy.first().at(0).toInt();
  runtime.answerPermission(denyCallId, false);
  QCOMPARE(doneSpy.size(), 1);
  QCOMPARE(editor_->objectCount(), initialCount);

  // Case 2: User allows destructive action -> delete_object executes in-process.
  QVERIFY(runtime.sendMessage(QStringLiteral("再次删除第一个模型")));
  QCOMPARE(permSpy.size(), 2);
  const int allowCallId = permSpy.at(1).at(0).toInt();
  runtime.answerPermission(allowCallId, true);
  QCOMPARE(doneSpy.size(), 2);
  QCOMPARE(editor_->objectCount(), initialCount - 1);

  QVERIFY(runtime.sendMessage(QStringLiteral("清空平板")));
  QCOMPARE(permSpy.size(), 3);
  runtime.cancelTurn();
  QVERIFY(!runtime.busy());
  runtime.answerPermission(permSpy.last().at(0).toInt(), true);
  QCOMPARE(editor_->objectCount(), initialCount - 1);

  QVERIFY(runtime.sendMessage(QStringLiteral("显示当前状态")));
  QVERIFY(followUpMessages.size() >= 3);
  const auto cancelledResult = followUpMessages.at(followUpMessages.size() - 2).toObject();
  QCOMPARE(cancelledResult.value("role").toString(), QStringLiteral("tool"));
  QCOMPARE(cancelledResult.value("tool_call_id").toString(), QStringLiteral("call_del"));
  const auto result = QJsonDocument::fromJson(cancelledResult.value("content").toString().toUtf8());
  QCOMPARE(result.object().value("ok").toBool(true), false);
  QVERIFY(!runtime.busy());
}

void AppToolTests::nativeAiRuntimeCancelTurnAbortsCleanly() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  cfg.apiKey = QStringLiteral("test-key");
  runtime.configure(cfg);
  QVERIFY(runtime.start());

  bool aborted = false;
  runtime.setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
          const QByteArray &,
          OWzx::NativeAiAgentRuntime::ChunkCallback,
          OWzx::NativeAiAgentRuntime::FinishedCallback) -> OWzx::NativeAiAgentRuntime::AbortCallback {
        return [&aborted]() { aborted = true; };
      });

  QSignalSpy doneSpy(&runtime, &OWzx::NativeAiAgentRuntime::turnFinished);
  QVERIFY(runtime.sendMessage(QStringLiteral("长时间思考")));
  QVERIFY(runtime.busy());
  runtime.cancelTurn();
  QVERIFY(aborted);
  QVERIFY(!runtime.busy());
  QCOMPARE(doneSpy.size(), 1);
  QCOMPARE(doneSpy.first().at(0).toBool(), false);
}

void AppToolTests::cadToolsGracefulDegradationWhenUnconfigured() {
  OWzx::AppToolRegistry bare(project_.get(), slice_.get(), config_.get(),
                             editor_.get());
  QVERIFY(bare.hasTool(QStringLiteral("cad_build_parametric")));
  QVERIFY(bare.hasTool(QStringLiteral("cad_update_params")));
  QVERIFY(bare.hasTool(QStringLiteral("cad_get_parametric_info")));

  const OWzx::AppToolResult r1 = bare.execute(
      QStringLiteral("cad_build_parametric"),
      QJsonObject{{QStringLiteral("script"), QStringLiteral("PARAMS = {}\n")}});
  QVERIFY(!r1.ok);
  QVERIFY(r1.error.contains(QStringLiteral("unavailable")));

  const OWzx::AppToolResult r2 = bare.execute(
      QStringLiteral("cad_update_params"),
      QJsonObject{{QStringLiteral("params"), QJsonObject{{QStringLiteral("w"), 10}}}});
  QVERIFY(!r2.ok);
  QVERIFY(r2.error.contains(QStringLiteral("unavailable")));

  const OWzx::AppToolResult r3 = bare.execute(
      QStringLiteral("cad_get_parametric_info"), {});
  QVERIFY(!r3.ok);
  QVERIFY(r3.error.contains(QStringLiteral("unavailable")));
}

#ifdef Q_OS_MACOS
void AppToolTests::cadToolsRejectUnsafeScriptsAndReportErrors() {
  QString envReason;
  QVERIFY2(cad_->isEnvironmentAvailable(&envReason, false), qPrintable(envReason));

  const int countBefore = project_->modelCount();

  // 1. Forbidden imports & sandbox escape gadgets must be blocked by AST before exec.
  const QString unsafeScript = QStringLiteral(
      "import os\n"
      "import subprocess\n"
      "from build123d import *\n"
      "x = open('/etc/passwd').read()\n"
      "y = eval('1+1')\n"
      "z = ().__class__.__bases__\n");
  const OWzx::AppToolResult secRes = registry_->execute(
      QStringLiteral("cad_build_parametric"),
      QJsonObject{{QStringLiteral("script"), unsafeScript},
                  {QStringLiteral("name"), QStringLiteral("UnsafePart")}});
  QVERIFY2(!secRes.ok, "unsafe script must be rejected by AST sandbox");
  QCOMPARE(secRes.data.value(QStringLiteral("errorType")).toString(),
           QStringLiteral("security_violation"));
  QVERIFY(!secRes.data.value(QStringLiteral("securityViolations")).toArray().isEmpty());
  QCOMPARE(project_->modelCount(), countBefore);

  // 2. Syntax error must return structured syntax_error + line number for AI self-repair.
  const OWzx::AppToolResult synRes = registry_->execute(
      QStringLiteral("cad_build_parametric"),
      QJsonObject{{QStringLiteral("script"),
                   QStringLiteral("from build123d import *\ndef bad(:\n  pass\n")}});
  QVERIFY2(!synRes.ok, "syntax error script must fail");
  QCOMPARE(synRes.data.value(QStringLiteral("errorType")).toString(),
           QStringLiteral("syntax_error"));
  QVERIFY(synRes.data.value(QStringLiteral("errorLine")).toInt() > 0);
  QVERIFY(!synRes.data.value(QStringLiteral("stderr")).toString().isEmpty());
  QCOMPARE(project_->modelCount(), countBefore);

  // 3. Timeout circuit breaker must terminate infinite loops cleanly.
  const int origTimeout = cad_->timeoutMs();
  cad_->setTimeoutMs(300);
  const OWzx::AppToolResult timeoutRes = registry_->execute(
      QStringLiteral("cad_build_parametric"),
      QJsonObject{{QStringLiteral("script"),
                   QStringLiteral("from build123d import *\nwhile True:\n  pass\n")}});
  cad_->setTimeoutMs(origTimeout);
  QVERIFY2(!timeoutRes.ok, "infinite loop must hit timeout fuse");
  QCOMPARE(timeoutRes.data.value(QStringLiteral("errorType")).toString(),
           QStringLiteral("timeout"));
  QCOMPARE(project_->modelCount(), countBefore);

  // 4. Runtime / topology errors must include stderr and the source line.
  QVERIFY2(cad_->isEnvironmentAvailable(&envReason, true), qPrintable(envReason));
  const QString badTopo = QStringLiteral(
      "from build123d import *\n"
      "with BuildPart() as p:\n"
      "    Box(10, 10, 10)\n"
      "    fillet(p.edges(), radius=50.0)\n"
      "RESULT = p.part\n");
  const OWzx::AppToolResult topoRes = registry_->execute(
      QStringLiteral("cad_build_parametric"),
      QJsonObject{{QStringLiteral("script"), badTopo}});
  QVERIFY2(!topoRes.ok, "impossible fillet radius must fail");
  QCOMPARE(topoRes.data.value(QStringLiteral("errorType")).toString(),
           QStringLiteral("runtime_error"));
  QVERIFY(topoRes.data.value(QStringLiteral("errorLine")).toInt() > 0);
  QVERIFY(!topoRes.data.value(QStringLiteral("stderr")).toString().isEmpty());
  QCOMPARE(project_->modelCount(), countBefore);
}

void AppToolTests::cadToolsBuildUpdateUndoRoundTrip() {
  QString envReason;
  QVERIFY2(cad_->isEnvironmentAvailable(&envReason, true), qPrintable(envReason));

  const int countBefore = project_->modelCount();
  const QString bracketScript = QStringLiteral(
      "from build123d import *\n"
      "\n"
      "PARAMS = {\n"
      "    'arm_length': 50.0,    # min=20, max=150, step=1, unit=mm, label=Horizontal Arm\n"
      "    'arm_height': 40.0,    # min=20, max=150, step=1, unit=mm, label=Vertical Arm\n"
      "    'width': 25.0,         # min=10, max=100, step=1, unit=mm\n"
      "    'thickness': 5.0,      # min=2, max=20, step=0.5, unit=mm\n"
      "    'hole_diameter': 4.5,  # min=2, max=12, step=0.5, unit=mm\n"
      "    'fillet_radius': 2.0,  # min=0.5, max=6, step=0.5, unit=mm\n"
      "}\n"
      "\n"
      "with BuildPart() as part:\n"
      "    Box(PARAMS['arm_length'], PARAMS['width'], PARAMS['thickness'], align=(Align.MIN, Align.CENTER, Align.MIN))\n"
      "    Box(PARAMS['thickness'], PARAMS['width'], PARAMS['arm_height'], align=(Align.MIN, Align.CENTER, Align.MIN))\n"
      "    fillet(part.edges().filter_by(Axis.Y), radius=PARAMS['fillet_radius'])\n"
      "    with Locations((PARAMS['arm_length'] * 0.65, 0, PARAMS['thickness'])):\n"
      "        Hole(radius=PARAMS['hole_diameter'] / 2.0)\n"
      "    with BuildSketch(Plane.YZ.offset(PARAMS['thickness'])) as sk:\n"
      "        with Locations((0, PARAMS['arm_height'] * 0.65)):\n"
      "            Circle(radius=PARAMS['hole_diameter'] / 2.0)\n"
      "    extrude(amount=-PARAMS['thickness'], mode=Mode.SUBTRACT)\n"
      "\n"
      "RESULT = part.part\n");

  const OWzx::AppToolResult built = registry_->execute(
      QStringLiteral("cad_build_parametric"),
      QJsonObject{{QStringLiteral("script"), bracketScript},
                  {QStringLiteral("name"), QStringLiteral("L型支架")}});
  QVERIFY2(built.ok,
           qPrintable(QStringLiteral("cad_build_parametric failed: %1\n%2")
                          .arg(built.error, built.data.value(QStringLiteral("stderr")).toString())));

  const QString cadId = built.data.value(QStringLiteral("cadId")).toString();
  const int objIdx = built.data.value(QStringLiteral("objectIndex")).toInt(-1);
  QVERIFY(!cadId.isEmpty());
  QCOMPARE(project_->modelCount(), countBefore + 1);
  QVERIFY(objIdx == countBefore);
  QCOMPARE(project_->objectNames().value(objIdx), QStringLiteral("L型支架"));

  const QString stepPath = built.data.value(QStringLiteral("stepPath")).toString();
  const QString stlPath = built.data.value(QStringLiteral("stlPath")).toString();
  QVERIFY2(QFileInfo::exists(stepPath) && QFileInfo(stepPath).size() > 100, "STEP must exist");
  QVERIFY2(QFileInfo::exists(stlPath) && QFileInfo(stlPath).size() > 100, "STL must exist");

  const QJsonObject geo = built.data.value(QStringLiteral("geometry")).toObject();
  QCOMPARE(geo.value(QStringLiteral("watertight")).toBool(), true);
  QCOMPARE(geo.value(QStringLiteral("brepValid")).toBool(), true);
  QCOMPARE(geo.value(QStringLiteral("openEdges")).toInt(-1), 0);
  QCOMPARE(geo.value(QStringLiteral("fitsBed")).toBool(), true);
  QVERIFY(geo.value(QStringLiteral("volumeCm3")).toDouble() > 5.0);
  const QJsonObject sizeMm = geo.value(QStringLiteral("sizeMm")).toObject();
  QVERIFY(qAbs(sizeMm.value(QStringLiteral("x")).toDouble() - 50.0) < 0.05);
  QVERIFY(qAbs(sizeMm.value(QStringLiteral("y")).toDouble() - 25.0) < 0.05);
  QVERIFY(qAbs(sizeMm.value(QStringLiteral("z")).toDouble() - 40.0) < 0.05);

  const QJsonArray schema = built.data.value(QStringLiteral("paramSchema")).toArray();
  QCOMPARE(schema.size(), 6);
  bool foundArmLengthSchema = false;
  for (const QJsonValue &v : schema) {
    const QJsonObject p = v.toObject();
    if (p.value(QStringLiteral("name")).toString() == QLatin1String("arm_length")) {
      foundArmLengthSchema = true;
      QCOMPARE(p.value(QStringLiteral("min")).toDouble(), 20.0);
      QCOMPARE(p.value(QStringLiteral("max")).toDouble(), 150.0);
      QCOMPARE(p.value(QStringLiteral("unit")).toString(), QStringLiteral("mm"));
    }
  }
  QVERIFY(foundArmLengthSchema);

  // Headless visual inspection contract must honestly report unavailable with 4 expected views.
  const QJsonObject vis = built.data.value(QStringLiteral("visualInspection")).toObject();
  QCOMPARE(vis.value(QStringLiteral("available")).toBool(), true);
  QCOMPARE(vis.value(QStringLiteral("views")).toArray().size(), 4);
  QCOMPARE(built.imageAttachments.size(), 4);
  for (const auto &att : built.imageAttachments) {
    const QByteArray png = QByteArray::fromBase64(att.base64Png.toLatin1());
    QVERIFY2(png.size() > 256, "Rendered quad-view PNG must be non-empty");
    QCOMPARE(png.left(4), QByteArray("\x89PNG", 4));
  }
  const QVariantList uris = cad_->quadViewDataUris(cadId);
  QCOMPARE(uris.size(), 4);
  QVERIFY(uris.first().toMap().value(QStringLiteral("dataUri")).toString()
              .startsWith(QStringLiteral("data:image/png;base64,")));

  // Serialization round-trip (used by 3MF Metadata/owzx_parametric_cad.json persistence).
  const QByteArray serialized = cad_->serializeRecordsToJson();
  QVERIFY2(!serialized.isEmpty(), "Serialized parametric CAD JSON must not be empty");
  const int restoredCount = cad_->restoreRecordsFromJson(serialized);
  QCOMPARE(restoredCount, 1);
  const auto restoredRec = cad_->recordByCadId(cadId);
  QVERIFY(restoredRec.has_value());
  QCOMPARE(restoredRec->name, QStringLiteral("L型支架"));
  QCOMPARE(restoredRec->params.value(QStringLiteral("arm_length")).toDouble(), 50.0);
  QCOMPARE(cad_->resolveObjectIndex(*restoredRec), objIdx);

  // Inspect parametric info by cadId.
  const OWzx::AppToolResult info = registry_->execute(
      QStringLiteral("cad_get_parametric_info"),
      QJsonObject{{QStringLiteral("cadId"), cadId}});
  QVERIFY(info.ok);
  QCOMPARE(info.data.value(QStringLiteral("presentInScene")).toBool(), true);
  QCOMPARE(info.data.value(QStringLiteral("objectIndex")).toInt(), objIdx);

  // Close auto-opened timeline so volBefore captures the final mesh before update.
  cad_->closeTimeline(true);
  const quint64 stableIdBefore = project_->objectStableId(objIdx);
  const float volBefore = project_->objectVolume(objIdx);

  // Fast local PARAMS recompute (arm_length 50 -> 80) without touching script.
  const OWzx::AppToolResult updated = registry_->execute(
      QStringLiteral("cad_update_params"),
      QJsonObject{{QStringLiteral("cadId"), cadId},
                  {QStringLiteral("params"), QJsonObject{{QStringLiteral("arm_length"), 80.0}}}});
  QVERIFY2(updated.ok,
           qPrintable(QStringLiteral("cad_update_params failed: %1").arg(updated.error)));
  QCOMPARE(project_->modelCount(), countBefore + 1);
  QCOMPARE(project_->objectStableId(objIdx), stableIdBefore);
  QCOMPARE(updated.data.value(QStringLiteral("revision")).toInt(), 2);
  const QJsonObject updatedSize =
      updated.data.value(QStringLiteral("geometry")).toObject()
          .value(QStringLiteral("sizeMm")).toObject();
  QVERIFY(qAbs(updatedSize.value(QStringLiteral("x")).toDouble() - 80.0) < 0.05);
  const float volAfter = project_->objectVolume(objIdx);
  QVERIFY2(volAfter > volBefore + 1000.0f,
           "Mesh volume in ProjectService must increase after extending arm_length");

  // Undo parameter update -> reverts both mesh volume and PARAMS record to revision 1.
  QVERIFY(registry_->execute(QStringLiteral("undo"), {}).ok);
  const OWzx::AppToolResult infoAfterUndo = registry_->execute(
      QStringLiteral("cad_get_parametric_info"),
      QJsonObject{{QStringLiteral("cadId"), cadId}});
  QVERIFY(infoAfterUndo.ok);
  QCOMPARE(infoAfterUndo.data.value(QStringLiteral("revision")).toInt(), 1);
  QCOMPARE(infoAfterUndo.data.value(QStringLiteral("params")).toObject()
               .value(QStringLiteral("arm_length")).toDouble(), 50.0);
  QVERIFY(qAbs(project_->objectVolume(objIdx) - volBefore) < 50.0f);

  // Redo parameter update -> restores revision 2 and extended volume.
  QVERIFY(registry_->execute(QStringLiteral("redo"), {}).ok);
  const OWzx::AppToolResult infoAfterRedo = registry_->execute(
      QStringLiteral("cad_get_parametric_info"),
      QJsonObject{{QStringLiteral("cadId"), cadId}});
  QVERIFY(infoAfterRedo.ok);
  QCOMPARE(infoAfterRedo.data.value(QStringLiteral("revision")).toInt(), 2);
  QVERIFY(qAbs(project_->objectVolume(objIdx) - volAfter) < 50.0f);

  // Undo twice -> undoes update + undoes initial CAD model import cleanly.
  QVERIFY(registry_->execute(QStringLiteral("undo"), {}).ok);
  QVERIFY(registry_->execute(QStringLiteral("undo"), {}).ok);
  QCOMPARE(project_->modelCount(), countBefore);
  const OWzx::AppToolResult infoAfterDeleteUndo = registry_->execute(
      QStringLiteral("cad_get_parametric_info"),
      QJsonObject{{QStringLiteral("cadId"), cadId}});
  QVERIFY(infoAfterDeleteUndo.ok);
  QCOMPARE(infoAfterDeleteUndo.data.value(QStringLiteral("presentInScene")).toBool(), false);

  // Bed-fit check: a 300mm wide part on a 220x220mm bed must report fitsBed=false and exceedsBedAxes=["x"].
  cad_->setBedDimensions(220.0, 220.0, 250.0);
  const OWzx::CadBuildResult oversized = cad_->executeScript(
      QStringLiteral("from build123d import *\nPARAMS = {'w': 300.0}\nRESULT = Box(PARAMS['w'], 20.0, 10.0)\n"),
      QStringLiteral("OversizedBar"));
  QVERIFY(oversized.ok);
  QVERIFY(!oversized.geometry.fitsBed);
  QVERIFY(oversized.geometry.exceedsBedAxes.contains(QStringLiteral("x")));
}

void AppToolTests::cadBuildTimelineReplayAndSafetyGuards() {
  QString envReason;
  QVERIFY2(cad_->isEnvironmentAvailable(&envReason, true), qPrintable(envReason));

  const int countBefore = project_->modelCount();
  const QString multiStepScript = QStringLiteral(
      "from build123d import *\n"
      "PARAMS = {\n"
      "    'base_r': 22.0,  # min=10, max=40, step=1, unit=mm\n"
      "    'base_h': 8.0,   # min=4, max=20, step=1, unit=mm\n"
      "    'bore_r': 5.0,   # min=2, max=12, step=0.5, unit=mm\n"
      "}\n"
      "with BuildPart() as p:\n"
      "    Cylinder(radius=PARAMS['base_r'], height=PARAMS['base_h'], align=(Align.CENTER, Align.CENTER, Align.MIN))\n"
      "    STEP('拉伸底盘')\n"
      "    with Locations((0, 0, PARAMS['base_h'])):\n"
      "        Cylinder(radius=PARAMS['base_r'] * 0.55, height=6.0, align=(Align.CENTER, Align.CENTER, Align.MIN))\n"
      "    STEP('长出凸台')\n"
      "    Cylinder(radius=PARAMS['bore_r'], height=PARAMS['base_h'] + 8.0, align=(Align.CENTER, Align.CENTER, Align.MIN), mode=Mode.SUBTRACT)\n"
      "    STEP('切除中心孔')\n"
      "RESULT = p.part\n");

  const OWzx::AppToolResult built = registry_->execute(
      QStringLiteral("cad_build_parametric"),
      QJsonObject{{QStringLiteral("script"), multiStepScript},
                  {QStringLiteral("name"), QStringLiteral("TimelineBoss")}});
  QVERIFY2(built.ok, qPrintable(built.error));

  const QString cadId = built.data.value(QStringLiteral("cadId")).toString();
  const int objIdx = built.data.value(QStringLiteral("objectIndex")).toInt(-1);
  QVERIFY(!cadId.isEmpty());
  QVERIFY(objIdx >= countBefore);

  const QJsonArray steps = built.data.value(QStringLiteral("buildSteps")).toArray();
  QCOMPARE(steps.size(), 3);
  QCOMPARE(steps.at(0).toObject().value(QStringLiteral("title")).toString(), QStringLiteral("拉伸底盘"));
  QCOMPARE(steps.at(1).toObject().value(QStringLiteral("title")).toString(), QStringLiteral("长出凸台"));
  QCOMPARE(steps.at(2).toObject().value(QStringLiteral("title")).toString(), QStringLiteral("切除中心孔"));

  // registerRecord auto-starts timeline at step 0.
  QCOMPARE(cad_->timelineVisible(), true);
  QCOMPARE(cad_->activeTimelineCadId(), cadId);
  QCOMPARE(cad_->activeTimelineStep(), 0);
  QCOMPARE(cad_->activeTimelineStepCount(), 3);
  QCOMPARE(cad_->activeTimelineTitle(), QStringLiteral("拉伸底盘"));

  const double finalVolMm3 =
      built.data.value(QStringLiteral("geometry")).toObject().value(QStringLiteral("volumeMm3")).toDouble();
  const double step0VolMm3 =
      steps.at(0).toObject().value(QStringLiteral("volumeCm3")).toDouble() * 1000.0;
  const double step1VolMm3 =
      steps.at(1).toObject().value(QStringLiteral("volumeCm3")).toDouble() * 1000.0;
  QVERIFY(step0VolMm3 > 1000.0);
  QVERIFY(step1VolMm3 > step0VolMm3 + 500.0);
  QVERIFY(finalVolMm3 < step1VolMm3 - 100.0);

  // Scrubbing changes the actual viewport mesh, while the model stays
  // ready for save, recovery, export, slicing and history capture.
  const auto finishedMesh = project_->volumeMeshTriangleMesh(objIdx, 0);
  QVERIFY(finishedMesh);
  const auto renderVolume = [&]() -> double {
    const auto scene = editor_->sceneRenderStore()->sceneSnapshot();
    if (scene) {
      for (const auto &batch : scene->batches)
        if (batch.sourceObjectIndex == objIdx && batch.volumeIndex == 0
            && batch.chunk && batch.chunk->sourceMesh)
          return Slic3r::its_volume(*batch.chunk->sourceMesh);
    }
    return -1.;
  };
  cad_->selectTimelineStep(0);
  QTRY_VERIFY_WITH_TIMEOUT(qAbs(renderVolume() - step0VolMm3) < 120.0, 5000);
  QVERIFY(qAbs(double(project_->objectVolume(objIdx)) - finalVolMm3) < 120.0);
  QCOMPARE(project_->volumeMeshTriangleMesh(objIdx, 0), finishedMesh);

  const int undoCountBefore = undo_->stack()->count();
  // Select step 1 -> updates mesh preview without pushing an Undo entry.
  cad_->selectTimelineStep(1);
  QCOMPARE(cad_->timelinePlaying(), false);
  QCOMPARE(cad_->activeTimelineStep(), 1);
  QCOMPARE(cad_->activeTimelineTitle(), QStringLiteral("长出凸台"));
  QTRY_VERIFY_WITH_TIMEOUT(qAbs(renderVolume() - step1VolMm3) < 120.0, 5000);
  QVERIFY(qAbs(double(project_->objectVolume(objIdx)) - finalVolMm3) < 120.0);
  QCOMPARE(project_->volumeMeshTriangleMesh(objIdx, 0), finishedMesh);
  QCOMPARE(undo_->stack()->count(), undoCountBefore);

  // Select step 0 again, then verify ensureFinalGeometryActive() restores the exact final mesh.
  cad_->selectTimelineStep(0);
  QTRY_VERIFY_WITH_TIMEOUT(qAbs(renderVolume() - step0VolMm3) < 120.0, 5000);
  QVERIFY(qAbs(double(project_->objectVolume(objIdx)) - finalVolMm3) < 120.0);
  QCOMPARE(project_->volumeMeshTriangleMesh(objIdx, 0), finishedMesh);
  QCOMPARE(undo_->stack()->count(), undoCountBefore);

  cad_->ensureFinalGeometryActive();
  QCOMPARE(cad_->timelineVisible(), false);
  QCOMPARE(cad_->activeTimelineStep(), -1);
  QVERIFY(qAbs(renderVolume() - finalVolMm3) < 120.0);
  QVERIFY(qAbs(double(project_->objectVolume(objIdx)) - finalVolMm3) < 120.0);
  QCOMPARE(undo_->stack()->count(), undoCountBefore);

  // Safety guard: scrubbing to step 0 then calling cad_update_params must restore
  // the final mesh BEFORE capturing Undo's beforeMesh snapshot.
  cad_->startTimelineReplay(cadId, false);
  QCOMPARE(cad_->activeTimelineStep(), 0);
  QTRY_VERIFY_WITH_TIMEOUT(qAbs(renderVolume() - step0VolMm3) < 120.0, 5000);
  QVERIFY(qAbs(double(project_->objectVolume(objIdx)) - finalVolMm3) < 120.0);
  QCOMPARE(project_->volumeMeshTriangleMesh(objIdx, 0), finishedMesh);

  const OWzx::AppToolResult updated = registry_->execute(
      QStringLiteral("cad_update_params"),
      QJsonObject{{QStringLiteral("cadId"), cadId},
                  {QStringLiteral("params"), QJsonObject{{QStringLiteral("base_r"), 26.0}}}});
  QVERIFY2(updated.ok, qPrintable(updated.error));
  QCOMPARE(cad_->timelineVisible(), false);
  QVERIFY(project_->objectVolume(objIdx) > float(finalVolMm3) + 1000.0f);

  // Undo must restore finalVolMm3 (not step0VolMm3!).
  QVERIFY(registry_->execute(QStringLiteral("undo"), {}).ok);
  QVERIFY(qAbs(double(project_->objectVolume(objIdx)) - finalVolMm3) < 120.0);

  // Clean up test object via undo twice (update undone, remove import).
  QVERIFY(registry_->execute(QStringLiteral("undo"), {}).ok);
  QCOMPARE(project_->modelCount(), countBefore);
}

#endif

#ifdef Q_OS_WIN
void AppToolTests::cadSandboxRejectsWithoutLaunchingRuntime_data() {
  QTest::addColumn<QString>("engine");
  QTest::addColumn<QString>("script");
  QTest::newRow("build123d")
      << QStringLiteral("build123d")
      << QStringLiteral("from build123d import *\nPARAMS = {}\nRESULT = Box(20, 20, 10)\n");
  QTest::newRow("threejs")
      << QStringLiteral("threejs")
      << QStringLiteral("const PARAMS = {}; const RESULT = new THREE.Mesh("
                        "new THREE.BoxGeometry(20, 20, 10), new THREE.MeshStandardMaterial());");
}

void AppToolTests::cadSandboxRejectsWithoutLaunchingRuntime() {
  QFETCH(QString, engine);
  QFETCH(QString, script);
  QString sandboxReason;
  QVERIFY(!OWzx::CadSandbox::isOsSandboxEnforced(&sandboxReason));
  QVERIFY(!sandboxReason.isEmpty());

  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString probePath = temp.filePath(QStringLiteral("runner.owzx-cad-runtime-probe"));
  QFile runner(probePath);
  QVERIFY(runner.open(QIODevice::WriteOnly | QIODevice::NewOnly));
  runner.close();
  const QString marker = probePath + QStringLiteral(".started");
  const auto executable = QCoreApplication::applicationFilePath();
  const auto previousMarker = qgetenv("OWZX_TEST_CAD_RUNTIME_MARKER");
  QVERIFY(qputenv("OWZX_TEST_CAD_RUNTIME_MARKER", marker.toUtf8()));
  const auto restore = qScopeGuard([&] {
    if (previousMarker.isNull())
      qunsetenv("OWZX_TEST_CAD_RUNTIME_MARKER");
    else
      qputenv("OWZX_TEST_CAD_RUNTIME_MARKER", previousMarker);
  });

  // Check that the probe can start and leave observable evidence, then clear
  // the marker before exercising the production CAD paths.
  QProcess probe;
  probe.start(executable, {probePath});
  QVERIFY2(probe.waitForStarted(), qPrintable(probe.errorString()));
  QVERIFY(probe.waitForFinished());
  QCOMPARE(probe.exitStatus(), QProcess::NormalExit);
  QCOMPARE(probe.exitCode(), 23);
  QVERIFY(QFile::remove(marker));
  QVERIFY(!QFileInfo::exists(marker));

  ProjectService project;
  SliceService slice(&project);
  ConfigViewModel config(preset_.get(), &project);
  UndoRedoManager undo;
  EditorViewModel editor(&project, &slice);
  editor.setUndoRedoManager(&undo);
  OWzx::CadParametricService cad(&project);
  editor.bindCadParametricService(&cad);
  OWzx::AppToolRegistry registry(&project, &slice, &config, &editor,
                                nullptr, nullptr, nullptr, nullptr, nullptr, nullptr,
                                nullptr, nullptr, &cad);
  cad.setPythonExecutable(executable);
  cad.setNodeExecutable(executable);
  cad.setRunnerScriptPath(probePath);
  cad.setThreejsRunnerScriptPath(probePath);
  QCOMPARE(cad.resolvePythonExecutable(), executable);
  QCOMPARE(cad.resolveNodeExecutable(), executable);
  QCOMPARE(cad.resolveRunnerScriptPath(), probePath);
  QCOMPARE(cad.resolveThreejsRunnerScriptPath(), probePath);

  QCOMPARE(project.addPrimitiveToPlate(0, {26.0, 22.0, 14.0}), 0);
  const int modelCount = project.modelCount();
  QCOMPARE(modelCount, 1);
  const auto originalMesh = project.volumeMeshTriangleMesh(0, 0);
  QVERIFY(originalMesh);
  const auto stableId = project.objectStableId(0);
  const auto undoIndex = undo.stack()->index();
  const auto records = cad.serializeRecordsToJson();
  const auto stages = cad.stagedBuildCount();

  const QJsonObject args{{"engine", engine}, {"script", script}, {"name", "Refused box"}};
  const auto verifyRefusal = [&](const OWzx::AppToolResult &result) {
    QVERIFY(!result.ok);
    QCOMPARE(result.data.value("engine").toString(), engine);
    QCOMPARE(result.data.value("errorType").toString(), QStringLiteral("environment_error"));
    QVERIFY2(result.error.contains(QStringLiteral("OS-enforced CAD sandbox unavailable"))
                 && result.error.contains(QStringLiteral("model geometry is unchanged")),
             qPrintable(result.error));
    QVERIFY(result.data.value("stlPath").toString().isEmpty());
    QVERIFY(result.imageAttachments.isEmpty());
    QVERIFY(!QFileInfo::exists(marker));
    QCOMPARE(project.modelCount(), modelCount);
    QCOMPARE(project.objectStableId(0), stableId);
    QCOMPARE(project.volumeMeshTriangleMesh(0, 0), originalMesh);
    QCOMPARE(undo.stack()->index(), undoIndex);
    QCOMPARE(cad.serializeRecordsToJson(), records);
    QCOMPARE(cad.stagedBuildCount(), stages);
  };
  verifyRefusal(registry.execute(QStringLiteral("cad_build_parametric"), args));

  // Deliver the asynchronous result through an owned state so a timeout
  // cannot leave a callback referencing the completed test's stack.
  auto results = std::make_shared<QList<OWzx::AppToolResult>>();
  registry.executeAsync(QStringLiteral("cad_build_parametric"), args,
                          [results](const OWzx::AppToolResult &result) {
                            results->append(result);
                          });
  QVERIFY(results->isEmpty());
  QTRY_COMPARE(results->size(), 1);
  verifyRefusal(results->first());
}
#endif

void AppToolTests::cadQuadViewMultimodalContract() {
  OWzx::CadQuadViewSnapshot snap;
  snap.available = true;
  snap.objectIndex = 0;
  snap.stableId = 42;
  const QByteArray dummyPng("PNG_BYTES");
  for (const char *name : {"isometric", "front", "top", "right"}) {
    OWzx::CadRenderedView view;
    view.viewName = QString::fromLatin1(name);
    view.label = view.viewName;
    view.pngBytes = dummyPng;
    view.base64Png = QString::fromLatin1(dummyPng.toBase64());
    view.width = 512;
    view.height = 512;
    snap.views.append(view);
  }

  const QJsonObject meta = snap.toMetadataJson();
  QCOMPARE(meta.value(QStringLiteral("available")).toBool(), true);
  QCOMPARE(meta.value(QStringLiteral("views")).toArray().size(), 4);

  const QJsonArray anthropicBlocks = snap.toAnthropicImageBlocks();
  QCOMPARE(anthropicBlocks.size(), 4);
  QCOMPARE(anthropicBlocks.first().toObject().value(QStringLiteral("type")).toString(),
           QStringLiteral("image"));
  QCOMPARE(anthropicBlocks.first().toObject().value(QStringLiteral("source")).toObject()
               .value(QStringLiteral("media_type")).toString(),
           QStringLiteral("image/png"));

  const QJsonArray openAiBlocks = snap.toOpenAiImageBlocks();
  QCOMPARE(openAiBlocks.size(), 4);
  QCOMPARE(openAiBlocks.first().toObject().value(QStringLiteral("type")).toString(),
           QStringLiteral("image_url"));
  QVERIFY(openAiBlocks.first().toObject().value(QStringLiteral("image_url")).toObject()
              .value(QStringLiteral("url")).toString()
              .startsWith(QStringLiteral("data:image/png;base64,")));

  // Optional opt-in dump for human visual inspection of real CAD showcase STLs.
  const QString showcaseOut = qEnvironmentVariable("OWZX_CAD_SHOWCASE_OUT").trimmed();
  const QString showcaseStls = qEnvironmentVariable("OWZX_CAD_SHOWCASE_STLS").trimmed();
  if (!showcaseOut.isEmpty() && !showcaseStls.isEmpty()) {
    QDir().mkpath(showcaseOut);
    const QStringList entries = showcaseStls.split(QLatin1Char(';'), Qt::SkipEmptyParts);
    for (const QString &entry : entries) {
      const int eq = entry.indexOf(QLatin1Char('='));
      if (eq <= 0)
        continue;
      const QString prefix = entry.left(eq).trimmed();
      const QString stlPath = entry.mid(eq + 1).trimmed();
      const OWzx::CadQuadViewSnapshot rendered =
          OWzx::renderStlQuadViews(stlPath, 0, 1, 420);
      QVERIFY2(rendered.available, qPrintable(rendered.unavailableReason));
      QCOMPARE(rendered.views.size(), 4);
      for (const auto &v : rendered.views) {
        QFile f(QDir(showcaseOut).filePath(QStringLiteral("%1_%2.png").arg(prefix, v.viewName)));
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(v.pngBytes), qint64(v.pngBytes.size()));
      }
    }
  }
}

#ifdef Q_OS_MACOS
void AppToolTests::nativeAiRuntimeFallsBackFromVisionToTextOnHttp400() {
  QString envReason;
  QVERIFY2(cad_->isEnvironmentAvailable(&envReason, true), qPrintable(envReason));

  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("https://api.openai.com/v1");
  cfg.apiKey = QStringLiteral("test-key");
  cfg.model = QStringLiteral("text-only-coder");
  runtime.configure(cfg);
  QVERIFY(runtime.start());

  int round = 0;
  bool sawImagePayload = false;
  bool retriedWithoutImages = false;
  QString finalAssistantText;
  connect(&runtime, &OWzx::NativeAiAgentRuntime::assistantTextChanged, &runtime,
          [&](const QString &txt) { finalAssistantText = txt; });

  const QString script = QStringLiteral(
      "from build123d import *\n"
      "PARAMS = {'w': 30.0}\n"
      "RESULT = Box(PARAMS['w'], 20.0, 10.0)\n");

  runtime.setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
          const QByteArray &body,
          OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
          OWzx::NativeAiAgentRuntime::FinishedCallback onFinished) -> OWzx::NativeAiAgentRuntime::AbortCallback {
        const int cur = ++round;
        if (cur == 1) {
          QJsonObject args;
          args.insert(QStringLiteral("name"), QStringLiteral("FallbackBox"));
          args.insert(QStringLiteral("script"), script);
          QJsonObject fn;
          fn.insert(QStringLiteral("name"), QStringLiteral("cad_build_parametric"));
          fn.insert(QStringLiteral("arguments"),
                    QString::fromUtf8(QJsonDocument(args).toJson(QJsonDocument::Compact)));
          QJsonObject tc;
          tc.insert(QStringLiteral("index"), 0);
          tc.insert(QStringLiteral("id"), QStringLiteral("call_cad_1"));
          tc.insert(QStringLiteral("type"), QStringLiteral("function"));
          tc.insert(QStringLiteral("function"), fn);
          QJsonObject delta;
          delta.insert(QStringLiteral("tool_calls"), QJsonArray{tc});
          QJsonObject choice;
          choice.insert(QStringLiteral("delta"), delta);
          choice.insert(QStringLiteral("finish_reason"), QStringLiteral("tool_calls"));
          QJsonObject chunkObj;
          chunkObj.insert(QStringLiteral("choices"), QJsonArray{choice});
          onChunk("data: " + QJsonDocument(chunkObj).toJson(QJsonDocument::Compact) + "\n\n"
                  "data: [DONE]\n\n");
          onFinished(200, {});
        } else if (cur == 2) {
          // Simulate a text-only model rejecting image_url with HTTP 400.
          sawImagePayload = body.contains("\"image_url\"");
          onChunk("{\"error\":{\"message\":\"This model does not support image_url inputs\"}}");
          onFinished(400, {});
        } else {
          // Automatic retry MUST strip image_url and succeed in text-only mode.
          retriedWithoutImages = !body.contains("\"image_url\"");
          onChunk("data: {\"choices\":[{\"delta\":{\"content\":\"FallbackBox built cleanly\"},\"finish_reason\":\"stop\"}]}\n\n"
                  "data: [DONE]\n\n");
          onFinished(200, {});
        }
        return {};
      });

  QSignalSpy doneSpy(&runtime, &OWzx::NativeAiAgentRuntime::turnFinished);
  QSignalSpy errSpy(&runtime, &OWzx::NativeAiAgentRuntime::chatError);
  // The fixture plate is busy, so cad_build_parametric lands in Case B
  // staging (方案 1); track the staged id for the cleanup below.
  QSignalSpy stagedSpy(cad_.get(), &OWzx::CadParametricService::buildStaged);

  QVERIFY(runtime.sendMessage(QStringLiteral("Build a 30x20x10 box")));
  // The CAD sandbox runs on the async worker path (executeAsync): the turn
  // settles through the event loop, never inside sendMessage.
  QTRY_COMPARE_WITH_TIMEOUT(doneSpy.size(), 1, 90000);
  QCOMPARE(doneSpy.first().at(0).toBool(), false);
  QCOMPARE(errSpy.size(), 0);
  QCOMPARE(round, 3);
  QVERIFY2(sawImagePayload, "First follow-up turn must attach 4-view images");
  QVERIFY2(retriedWithoutImages, "Fallback retry must strip image_url blocks");
  QCOMPARE(finalAssistantText, QStringLiteral("FallbackBox built cleanly"));

  // Dismiss the staged build so the shared cad_ fixture stays clean for the
  // downstream cadStaging* slots (staged builds persist on the service).
  for (const QVariantList &staged : stagedSpy)
    cad_->dismissStagedBuild(staged.at(0).toString());
  QCOMPARE(cad_->stagedBuildCount(), 0);
}

#endif

void AppToolTests::nativeAiRuntimeReportsRejectedReferenceOnHttp400() {
  // Render the real STL fixture for an explicit reference request. Unlike optional
  // tool images, a user reference must stay attached or fail visibly.
  const auto views = OWzx::renderStlQuadViews(kStlPath, 0, 0, 320);
  QVERIFY(views.available);
  QCOMPARE(views.views.size(), 4);
  QList<OWzx::NativeAiAgentRuntime::VisualAttachment> images;
  for (const auto &view : views.views) {
    QVERIFY(!view.pngBytes.isEmpty());
    images.append({view.label, view.base64Png});
  }

  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("https://api.openai.com/v1");
  cfg.apiKey = QStringLiteral("test-key");
  cfg.model = QStringLiteral("text-only-coder");
  runtime.configure(cfg);
  QVERIFY(runtime.start());

  QList<QByteArray> requests;
  runtime.setRequestSenderForTest([&](auto, auto, const QByteArray &body, auto chunk, auto finish) {
    requests.append(body);
    chunk(R"({"error":{"message":"This model does not support image_url inputs"}})");
    finish(400, {});
    return OWzx::NativeAiAgentRuntime::AbortCallback{};
  });

  QSignalSpy done(&runtime, &OWzx::NativeAiAgentRuntime::turnFinished);
  QSignalSpy errors(&runtime, &OWzx::NativeAiAgentRuntime::chatError);
  QSignalSpy tools(&runtime, &OWzx::NativeAiAgentRuntime::toolUseStarted);
  QVERIFY(runtime.sendReferenceMessage(QStringLiteral("Inspect this model"), images));
  QTRY_COMPARE(done.size(), 1);
  QVERIFY(done.first().first().toBool());
  QCOMPARE(requests.size(), 1);
  for (const auto &image : images)
    QVERIFY(requests.first().contains(image.base64Png.toLatin1()));
  QCOMPARE(errors.size(), 1);
  QVERIFY(errors.first().first().toString().contains(QStringLiteral("image_url")));
  QVERIFY(tools.isEmpty());
}

void AppToolTests::cadThreejsEngineSchemaAndSerializationRoundTrip() {
  // 1. cad_build_parametric schema must advertise engine enum ["build123d", "threejs"].
  const QJsonArray defs = registry_->toolDefinitions();
  QJsonObject cadToolSchema;
  for (const QJsonValue &v : defs) {
    const QJsonObject obj = v.toObject();
    if (obj.value(QStringLiteral("name")).toString() == QLatin1String("cad_build_parametric")) {
      cadToolSchema = obj.value(QStringLiteral("inputSchema")).toObject();
      break;
    }
  }
  const QJsonObject engineProp =
      cadToolSchema.value(QStringLiteral("properties")).toObject()
          .value(QStringLiteral("engine")).toObject();
  QCOMPARE(engineProp.value(QStringLiteral("type")).toString(), QStringLiteral("string"));
  const QJsonArray engineEnum = engineProp.value(QStringLiteral("enum")).toArray();
  QVERIFY(engineEnum.contains(QStringLiteral("build123d")));
  QVERIFY(engineEnum.contains(QStringLiteral("threejs")));

  // 2. Reject unknown engine values cleanly.
  const OWzx::AppToolResult badEngine = registry_->execute(
      QStringLiteral("cad_build_parametric"),
      QJsonObject{{QStringLiteral("engine"), QStringLiteral("blender")},
                  {QStringLiteral("script"), QStringLiteral("const RESULT = null;")}});
  QVERIFY(!badEngine.ok);
  QVERIFY(badEngine.error.contains(QStringLiteral("Unsupported CAD engine")));

  // 3. Serialization round-trip preserves engine="threejs" and defaults legacy JSON to "build123d".
  cad_->clearRecords();
  const int countBefore = project_->modelCount();
  const int stubIdx = editor_->importCadParametricModel(kStlPath, QStringLiteral("ThreejsStub"));
  QVERIFY(stubIdx >= 0);
  const quint64 stubStableId = project_->objectStableId(stubIdx);
  QVERIFY(stubStableId != 0);

  OWzx::CadBuildResult fakeBuild;
  fakeBuild.ok = true;
  fakeBuild.engine = QStringLiteral("threejs");
  fakeBuild.name = QStringLiteral("ThreejsStub");
  fakeBuild.stlPath = kStlPath;
  fakeBuild.params.insert(QStringLiteral("radius"), 12.0);
  fakeBuild.geometry.valid = true;
  fakeBuild.geometry.watertight = true;
  fakeBuild.geometry.fitsBed = true;
  fakeBuild.geometry.sizeMm = QVector3D(24.0f, 24.0f, 30.0f);

  const QString fakeCadId =
      cad_->registerRecord(fakeBuild, QStringLiteral("const PARAMS = { radius: 12 };"),
                           stubStableId, stubIdx);
  const QByteArray serialized = cad_->serializeRecordsToJson();
  const QJsonArray serializedRecords =
      QJsonDocument::fromJson(serialized).object().value(QStringLiteral("records")).toArray();
  QCOMPARE(serializedRecords.size(), 1);
  QCOMPARE(serializedRecords.at(0).toObject().value(QStringLiteral("engine")).toString(),
           QStringLiteral("threejs"));
  QCOMPARE(cad_->restoreRecordsFromJson(serialized), 1);
  const auto restored = cad_->recordByCadId(fakeCadId);
  QVERIFY(restored.has_value());
  QCOMPARE(restored->engine, QStringLiteral("threejs"));

  // Legacy JSON without "engine" field must default to "build123d".
  const QByteArray legacyJson =
      QByteArrayLiteral("{\"version\":1,\"records\":[{\"cadId\":\"legacy01\",\"name\":\"") +
      project_->objectNames().value(stubIdx).toUtf8() +
      QByteArrayLiteral("\",\"objectIndex\":") + QByteArray::number(stubIdx) +
      QByteArrayLiteral(",\"script\":\"RESULT = Box(10,10,10)\",\"params\":{}}]}");
  QCOMPARE(cad_->restoreRecordsFromJson(legacyJson), 1);
  const auto legacyRec = cad_->recordByCadId(QStringLiteral("legacy01"));
  QVERIFY(legacyRec.has_value());
  QCOMPARE(legacyRec->engine, QStringLiteral("build123d"));

  // Clean up stub model.
  cad_->clearRecords();
  QVERIFY(registry_->execute(
      QStringLiteral("delete_object"),
      QJsonObject{{QStringLiteral("index"), stubIdx}}).ok);
  QCOMPARE(project_->modelCount(), countBefore);

#ifdef Q_OS_MACOS
  // 4. Full end-to-end Three.js + Manifold3D execution, update, and undo/redo.
  QString threejsReason;
  QVERIFY2(cad_->isThreejsEnvironmentAvailable(&threejsReason, true), qPrintable(threejsReason));

  const OWzx::AppToolResult secFail = registry_->execute(
      QStringLiteral("cad_build_parametric"),
      QJsonObject{{QStringLiteral("engine"), QStringLiteral("threejs")},
                  {QStringLiteral("script"), QStringLiteral("const x = process.exit(1);")}});
  QVERIFY(!secFail.ok);
  QCOMPARE(secFail.data.value(QStringLiteral("errorType")).toString(),
           QStringLiteral("security_violation"));

  const QString mechaTower = QStringLiteral(
      "const PARAMS = {\n"
      "  base_w: 30.0,  // min=16, max=60, step=1, unit=mm, label=Base Width\n"
      "  tower_h: 24.0, // min=12, max=60, step=1, unit=mm, label=Tower Height\n"
      "};\n"
      "const g = new THREE.Group();\n"
      "const base = new THREE.Mesh(new THREE.BoxGeometry(PARAMS.base_w, 24, 10));\n"
      "base.position.set(0, 0, 5);\n"
      "g.add(base);\n"
      "STEP('底座方台', g);\n"
      "const dome = new THREE.Mesh(new THREE.SphereGeometry(10, 20, 16));\n"
      "dome.position.set(0, 0, PARAMS.tower_h * 0.5);\n"
      "g.add(dome);\n"
      "const spire = new THREE.Mesh(new THREE.CylinderGeometry(3, 5, PARAMS.tower_h, 20));\n"
      "spire.rotation.x = Math.PI / 2;\n"
      "spire.position.set(0, 0, PARAMS.tower_h * 0.5 + 8);\n"
      "g.add(spire);\n"
      "STEP('顶部尖塔', g);\n"
      "const RESULT = g;\n");

  const OWzx::AppToolResult built = registry_->execute(
      QStringLiteral("cad_build_parametric"),
      QJsonObject{{QStringLiteral("engine"), QStringLiteral("threejs")},
                  {QStringLiteral("script"), mechaTower},
                  {QStringLiteral("name"), QStringLiteral("MechaTower")}});
  QVERIFY2(built.ok, qPrintable(built.error));
  QCOMPARE(built.data.value(QStringLiteral("engine")).toString(), QStringLiteral("threejs"));
  QCOMPARE(built.data.value(QStringLiteral("stepPath")).toString(), QString());
  const QString cadId = built.data.value(QStringLiteral("cadId")).toString();
  const int objIdx = built.data.value(QStringLiteral("objectIndex")).toInt(-1);
  QVERIFY(!cadId.isEmpty());
  QVERIFY(objIdx == countBefore);

  const QJsonObject geo = built.data.value(QStringLiteral("geometry")).toObject();
  QCOMPARE(geo.value(QStringLiteral("watertight")).toBool(), true);
  QCOMPARE(geo.value(QStringLiteral("openEdges")).toInt(-1), 0);
  QCOMPARE(geo.value(QStringLiteral("nonManifoldEdges")).toInt(-1), 0);
  QCOMPARE(built.data.value(QStringLiteral("buildSteps")).toArray().size(), 2);

  cad_->closeTimeline(true);
  const float volBefore = project_->objectVolume(objIdx);

  const OWzx::AppToolResult updated = registry_->execute(
      QStringLiteral("cad_update_params"),
      QJsonObject{{QStringLiteral("cadId"), cadId},
                  {QStringLiteral("params"), QJsonObject{{QStringLiteral("base_w"), 48.0}}}});
  QVERIFY2(updated.ok, qPrintable(updated.error));
  QCOMPARE(updated.data.value(QStringLiteral("engine")).toString(), QStringLiteral("threejs"));
  QCOMPARE(updated.data.value(QStringLiteral("revision")).toInt(), 2);
  QVERIFY(project_->objectVolume(objIdx) > volBefore + 1000.0f);

  QVERIFY(registry_->execute(QStringLiteral("undo"), {}).ok);
  QVERIFY(qAbs(project_->objectVolume(objIdx) - volBefore) < 50.0f);
  QVERIFY(registry_->execute(QStringLiteral("redo"), {}).ok);
  QVERIFY(project_->objectVolume(objIdx) > volBefore + 1000.0f);

  QVERIFY(registry_->execute(QStringLiteral("undo"), {}).ok);
  QVERIFY(registry_->execute(QStringLiteral("undo"), {}).ok);
  QCOMPARE(project_->modelCount(), countBefore);
#endif
}

// ── 本机官方 CLI 后端（docs/ai-control.md 本机 CLI 模式）────────────────────

void AppToolTests::cliNdjsonParserCodexClaudeAgy() {
  // Codex exec --json dialect: reasoning + agent_message items, split across
  // chunk boundaries inside one JSON line.
  OWzx::AiCliNdjsonParser codex;
  QString text;
  QString thinking;
  OWzx::SseStreamCallbacks codexCb;
  codexCb.onTextDelta = [&](const QString &d) { text += d; };
  codexCb.onThinkingDelta = [&](const QString &d) { thinking += d; };
  codex.feed("{\"type\":\"thread.started\",\"thread_id\":\"t1\"}\n{\"type\":\"item.com", codexCb);
  codex.feed("pleted\",\"item\":{\"id\":\"i0\",\"item_type\":\"reasoning\",\"text\":\"先检查状态\"}}\n", codexCb);
  codex.feed("{\"type\":\"item.completed\",\"item\":{\"id\":\"i1\",\"item_type\":\"agent_message\",\"text\":\"状态正常\"}}\n"
             "{\"type\":\"turn.completed\"}\n", codexCb);
  const OWzx::SseTurnParseResult codexTurn = codex.finalize();
  QCOMPARE(text, QStringLiteral("状态正常"));
  QCOMPARE(thinking, QStringLiteral("先检查状态"));
  QCOMPARE(codexTurn.assistantText, QStringLiteral("状态正常"));
  QCOMPARE(codexTurn.thinkingBlocks.size(), 1);
  QCOMPARE(codexTurn.thinkingBlocks.at(0).toObject().value(QStringLiteral("thinking")).toString(),
           QStringLiteral("先检查状态"));
  QCOMPARE(codexTurn.stopReason, QStringLiteral("end_turn"));
  QVERIFY(!codexTurn.hasError);
  QVERIFY(codexTurn.toolCalls.isEmpty());

  // Growing item.updated / repeated item.completed frames emit only the suffix.
  OWzx::AiCliNdjsonParser grow;
  QString growText;
  OWzx::SseStreamCallbacks growCb;
  growCb.onTextDelta = [&](const QString &d) { growText += d; };
  grow.feed("{\"type\":\"item.updated\",\"item\":{\"id\":\"m\",\"item_type\":\"agent_message\",\"text\":\"你\"}}\n", growCb);
  grow.feed("{\"type\":\"item.updated\",\"item\":{\"id\":\"m\",\"item_type\":\"agent_message\",\"text\":\"你好呀\"}}\n", growCb);
  grow.feed("{\"type\":\"item.completed\",\"item\":{\"id\":\"m\",\"item_type\":\"agent_message\",\"text\":\"你好呀\"}}\n", growCb);
  const OWzx::SseTurnParseResult growTurn = grow.finalize();
  QCOMPARE(growText, QStringLiteral("你好呀"));
  QCOMPARE(growTurn.assistantText, QStringLiteral("你好呀"));

  // Codex failure frames surface as stream errors.
  OWzx::AiCliNdjsonParser codexFail;
  codexFail.feed("{\"type\":\"turn.failed\",\"error\":{\"message\":\"配额不足\"}}\n", {});
  const OWzx::SseTurnParseResult codexFailTurn = codexFail.finalize();
  QVERIFY(codexFailTurn.hasError);
  QCOMPARE(codexFailTurn.errorMessage, QStringLiteral("配额不足"));

  // Claude Code / AGY stream-json dialect: complete assistant blocks with
  // thinking + text; the result event must not duplicate streamed text.
  OWzx::AiCliNdjsonParser claude;
  QString claudeText;
  QString claudeThinking;
  OWzx::SseStreamCallbacks claudeCb;
  claudeCb.onTextDelta = [&](const QString &d) { claudeText += d; };
  claudeCb.onThinkingDelta = [&](const QString &d) { claudeThinking += d; };
  claude.feed("{\"type\":\"system\",\"subtype\":\"init\",\"session_id\":\"s\"}\n", claudeCb);
  claude.feed("{\"type\":\"assistant\",\"message\":{\"id\":\"msg1\",\"content\":["
              "{\"type\":\"thinking\",\"thinking\":\"先看看场景\"},"
              "{\"type\":\"text\",\"text\":\"场景正常。\"}]}}\n", claudeCb);
  claude.feed("{\"type\":\"user\",\"message\":{\"role\":\"user\",\"content\":[]}}\n", claudeCb);
  claude.feed("{\"type\":\"result\",\"subtype\":\"success\",\"result\":\"场景正常。\"}\n", claudeCb);
  const OWzx::SseTurnParseResult claudeTurn = claude.finalize();
  QCOMPARE(claudeText, QStringLiteral("场景正常。"));
  QCOMPARE(claudeThinking, QStringLiteral("先看看场景"));
  QCOMPARE(claudeTurn.assistantText, QStringLiteral("场景正常。"));
  QCOMPARE(claudeTurn.stopReason, QStringLiteral("end_turn"));
  QVERIFY(!claudeTurn.hasError);

  // AGY fallback: text only via the result event (no assistant frames).
  OWzx::AiCliNdjsonParser agy;
  QString agyText;
  OWzx::SseStreamCallbacks agyCb;
  agyCb.onTextDelta = [&](const QString &d) { agyText += d; };
  agy.feed("{\"type\":\"result\",\"subtype\":\"success\",\"result\":\"一切就绪\"}\n", agyCb);
  const OWzx::SseTurnParseResult agyTurn = agy.finalize();
  QCOMPARE(agyText, QStringLiteral("一切就绪"));
  QCOMPARE(agyTurn.assistantText, QStringLiteral("一切就绪"));

  // Error result subtypes surface as stream errors.
  OWzx::AiCliNdjsonParser resultError;
  resultError.feed("{\"type\":\"result\",\"subtype\":\"error_during_execution\","
                   "\"is_error\":true,\"errors\":[\"权限不足\"]}\n", {});
  const OWzx::SseTurnParseResult resultErrorTurn = resultError.finalize();
  QVERIFY(resultErrorTurn.hasError);
  QCOMPARE(resultErrorTurn.errorMessage, QStringLiteral("权限不足"));

  // Graceful fallback: plain non-JSON output before any JSON event is
  // collected and streamed as assistant text.
  OWzx::AiCliNdjsonParser plain;
  QString plainText;
  OWzx::SseStreamCallbacks plainCb;
  plainCb.onTextDelta = [&](const QString &d) { plainText += d; };
  plain.feed("构建完成\n", plainCb);
  plain.feed("共 3 层\n", plainCb);
  const OWzx::SseTurnParseResult plainTurn = plain.finalize();
  QCOMPARE(plainTurn.assistantText, QStringLiteral("构建完成\n共 3 层\n"));
  QCOMPARE(plainText, QStringLiteral("构建完成\n共 3 层\n"));

  // EmberSlice tool envelope: complete envelopes become tool calls and are
  // stripped from the user-visible text; malformed envelopes are dropped.
  OWzx::AiCliNdjsonParser envelopes;
  QString envelopeText;
  OWzx::SseStreamCallbacks envelopeCb;
  envelopeCb.onTextDelta = [&](const QString &d) { envelopeText += d; };
  envelopes.feed("我来创建。\n"
                 "<emberslice_tool_call>{\"name\":\"cad_build_parametric\",\"input\":{\"script\":\"PARAMS = {}\"}}</emberslice_tool_call>\n"
                 "顺便查一下状态：\n"
                 "<emberslice_tool_call>{\"name\":\"get_app_state\",\"input\":{}}</emberslice_tool_call>\n"
                 "<emberslice_tool_call>{bad json</emberslice_tool_call>\n", envelopeCb);
  const OWzx::SseTurnParseResult envelopeTurn = envelopes.finalize();
  QCOMPARE(envelopeTurn.toolCalls.size(), 2);
  QCOMPARE(envelopeTurn.toolCalls.at(0).name, QStringLiteral("cad_build_parametric"));
  QCOMPARE(envelopeTurn.toolCalls.at(0).input.value(QStringLiteral("script")).toString(),
           QStringLiteral("PARAMS = {}"));
  QCOMPARE(envelopeTurn.toolCalls.at(1).name, QStringLiteral("get_app_state"));
  QVERIFY(!envelopeTurn.toolCalls.at(1).id.isEmpty());
  QVERIFY2(!envelopeTurn.assistantText.contains("emberslice_tool_call"),
           "envelope blocks must be stripped from user-visible text");
  // The stripped envelope leaves its surrounding line structure intact.
  QCOMPARE(envelopeTurn.assistantText.trimmed(),
           QStringLiteral("我来创建。\n\n顺便查一下状态："));
  QVERIFY2(!envelopeText.contains("emberslice"),
           "envelope text must never flash in the live stream either");

  // Envelope streaming gate: a partial opening marker is held back until it
  // is either completed or proven not to be one.
  OWzx::AiCliNdjsonParser gate;
  QString gateText;
  OWzx::SseStreamCallbacks gateCb;
  gateCb.onTextDelta = [&](const QString &d) { gateText += d; };
  gate.feed("先这样<emberslice_", gateCb);
  QVERIFY2(!gateText.contains("<"), "partial marker must be held back");
  gate.feed("tool_call>{\"name\":\"get_app_state\",\"input\":{}}</emberslice_tool_call>完成\n", gateCb);
  QCOMPARE(gateText, QStringLiteral("先这样完成\n"));
  const OWzx::SseTurnParseResult gateTurn = gate.finalize();
  QCOMPARE(gateTurn.toolCalls.size(), 1);
  QCOMPARE(gateTurn.assistantText, QStringLiteral("先这样完成\n"));

  // Documented invocation arguments per protocol (model only when set).
  QStringList expectedArgs;
  const OWzx::AiCliInvocation codexInv = OWzx::aiBuildCliInvocation(
      OWzx::AiApiProtocol::CliCodex, QStringLiteral("/x/codex"),
      QStringLiteral("gpt-6.3-astra"), QByteArray("P"));
  expectedArgs << QStringLiteral("exec") << QStringLiteral("--json")
               << QStringLiteral("--skip-git-repo-check") << QStringLiteral("-m")
               << QStringLiteral("gpt-6.3-astra") << QStringLiteral("-");
  QCOMPARE(codexInv.arguments, expectedArgs);
  QCOMPARE(codexInv.stdinPayload, QByteArray("P"));
  const OWzx::AiCliInvocation claudeInv = OWzx::aiBuildCliInvocation(
      OWzx::AiApiProtocol::CliClaude, QStringLiteral("/x/claude"), {}, {});
  expectedArgs.clear();
  expectedArgs << QStringLiteral("-p") << QStringLiteral("--output-format")
               << QStringLiteral("stream-json") << QStringLiteral("--verbose");
  QCOMPARE(claudeInv.arguments, expectedArgs);
  // agy takes the prompt as the VALUE of -p (not stdin): a bare "-p" would
  // swallow the next flag as its prompt ("Error: -p took ... as its prompt").
  const OWzx::AiCliInvocation agyInv = OWzx::aiBuildCliInvocation(
      OWzx::AiApiProtocol::CliAgy, QStringLiteral("/x/agy"), QStringLiteral("m2"),
      QByteArray("帮我检查场景"));
  expectedArgs.clear();
  expectedArgs << QStringLiteral("--output-format") << QStringLiteral("stream-json")
               << QStringLiteral("--disable-slash-commands") << QStringLiteral("--model")
               << QStringLiteral("m2") << QStringLiteral("-p") << QStringLiteral("帮我检查场景");
  QCOMPARE(agyInv.arguments, expectedArgs);
  QVERIFY2(agyInv.stdinPayload.isEmpty(), "agy prompt travels via -p, stdin stays empty");
  // No model configured: --model is omitted, -p stays the final flag.
  const OWzx::AiCliInvocation agyNoModel = OWzx::aiBuildCliInvocation(
      OWzx::AiApiProtocol::CliAgy, QStringLiteral("/x/agy"), {}, QByteArray("P"));
  expectedArgs.clear();
  expectedArgs << QStringLiteral("--output-format") << QStringLiteral("stream-json")
               << QStringLiteral("--disable-slash-commands") << QStringLiteral("-p")
               << QStringLiteral("P");
  QCOMPARE(agyNoModel.arguments, expectedArgs);
  QVERIFY(agyNoModel.stdinPayload.isEmpty());
}

void AppToolTests::cliNdjsonParserCodexClaudeAgy_agyEventFrames() {
  // AGY "event"-keyed NDJSON dialect (live agy output):
  // {"event":"result","result":{...}} with no "type" key.
  // Success: response text carries an EmberSlice envelope — it must become a
  // tool call and stay out of the user-visible text.
  OWzx::AiCliNdjsonParser ok;
  QString okText;
  OWzx::SseStreamCallbacks okCb;
  okCb.onTextDelta = [&](const QString &d) { okText += d; };
  ok.feed("{\"event\":\"result\",\"result\":{\"conversation_id\":\"c1\",\"status\":\"OK\","
          "\"response\":\"场景正常。\\n"
          "<emberslice_tool_call>{\\\"name\\\":\\\"get_app_state\\\",\\\"input\\\":{}}"
          "</emberslice_tool_call>\"}}\n", okCb);
  const OWzx::SseTurnParseResult okTurn = ok.finalize();
  QCOMPARE(okTurn.toolCalls.size(), 1);
  QCOMPARE(okTurn.toolCalls.at(0).name, QStringLiteral("get_app_state"));
  QCOMPARE(okTurn.assistantText, QStringLiteral("场景正常。\n"));
  QCOMPARE(okTurn.stopReason, QStringLiteral("end_turn"));
  QVERIFY(!okTurn.hasError);
  QVERIFY2(!okText.contains("emberslice"),
           "envelope inside agy response must never flash in the live stream");

  // Streaming deltas first, then the result: no duplicated final text.
  OWzx::AiCliNdjsonParser streamed;
  QString streamText;
  QString streamThinking;
  OWzx::SseStreamCallbacks streamCb;
  streamCb.onTextDelta = [&](const QString &d) { streamText += d; };
  streamCb.onThinkingDelta = [&](const QString &d) { streamThinking += d; };
  streamed.feed("{\"event\":\"delta\",\"delta\":\"逐步\"}\n", streamCb);
  streamed.feed("{\"event\":\"text\",\"text\":\"回答\"}\n", streamCb);
  streamed.feed("{\"event\":\"thinking\",\"thinking\":\"先想一下\"}\n", streamCb);
  streamed.feed("{\"event\":\"assistant\",\"content\":[{\"type\":\"text\","
                "\"text\":\"块内容\"}]}\n", streamCb);
  streamed.feed("{\"event\":\"result\",\"result\":{\"status\":\"OK\","
                "\"response\":\"逐步回答块内容\"}}\n", streamCb);
  const OWzx::SseTurnParseResult streamedTurn = streamed.finalize();
  QCOMPARE(streamText, QStringLiteral("逐步回答块内容"));
  QCOMPARE(streamThinking, QStringLiteral("先想一下"));
  QCOMPARE(streamedTurn.assistantText, QStringLiteral("逐步回答块内容"));
  QCOMPARE(streamedTurn.stopReason, QStringLiteral("end_turn"));
  QVERIFY(!streamedTurn.hasError);

  // Error result: status ERROR + error string surface as stream errors.
  OWzx::AiCliNdjsonParser agyError;
  agyError.feed("{\"event\":\"result\",\"result\":{\"conversation_id\":\"c1\","
                "\"status\":\"ERROR\",\"response\":\"\",\"error\":\"代理连接失败\"}}\n", {});
  const OWzx::SseTurnParseResult agyErrorTurn = agyError.finalize();
  QVERIFY(agyErrorTurn.hasError);
  QCOMPARE(agyErrorTurn.errorMessage, QStringLiteral("代理连接失败"));

  // Lowercase status and missing error string still count as an error.
  OWzx::AiCliNdjsonParser agyError2;
  agyError2.feed("{\"event\":\"result\",\"result\":{\"status\":\"error\"}}\n", {});
  const OWzx::SseTurnParseResult agyError2Turn = agyError2.finalize();
  QVERIFY(agyError2Turn.hasError);
  QCOMPARE(agyError2Turn.errorMessage, QStringLiteral("AGY CLI turn failed"));
}

void AppToolTests::cliNdjsonParserCodexClaudeAgy_proxyEnvHelpers() {
  // aiFormatProxyUrl: HTTP, SOCKS5, credentials, and unusable proxies.
  QCOMPARE(OWzx::aiFormatProxyUrl(
               QNetworkProxy(QNetworkProxy::HttpProxy, QStringLiteral("127.0.0.1"), 7897)),
           QStringLiteral("http://127.0.0.1:7897"));
  QCOMPARE(OWzx::aiFormatProxyUrl(QNetworkProxy(QNetworkProxy::HttpProxy,
                                                QStringLiteral("proxy.corp.example"), 8080,
                                                QStringLiteral("user"), QStringLiteral("p@ss:1"))),
           QStringLiteral("http://user:p%40ss%3A1@proxy.corp.example:8080"));
  QCOMPARE(OWzx::aiFormatProxyUrl(QNetworkProxy(QNetworkProxy::Socks5Proxy,
                                                QStringLiteral("10.0.0.2"), 1080,
                                                QStringLiteral("u"), {})),
           QStringLiteral("socks5://u@10.0.0.2:1080"));
  QVERIFY(OWzx::aiFormatProxyUrl(QNetworkProxy(QNetworkProxy::NoProxy)).isEmpty());
  QVERIFY(OWzx::aiFormatProxyUrl(QNetworkProxy(QNetworkProxy::HttpProxy, {}, 7897)).isEmpty());
  QVERIFY(OWzx::aiFormatProxyUrl(QNetworkProxy(QNetworkProxy::HttpProxy,
                                               QStringLiteral("h"), 0))
              .isEmpty());

  // aiBuildCliProcessEnvironment: shell-provided proxy vars always win, both
  // upper- and lower-case spellings are respected, and everything else passes
  // through untouched. (No assertion exercises the system-proxy query path —
  // that result legitimately depends on the machine's network settings.)
  QProcessEnvironment base;
  base.insert(QStringLiteral("HTTP_PROXY"), QStringLiteral("http://shell-http:1"));
  base.insert(QStringLiteral("HTTPS_PROXY"), QStringLiteral("http://shell-https:2"));
  const auto upper = OWzx::aiBuildCliProcessEnvironment(base);
  QCOMPARE(upper.value(QStringLiteral("HTTP_PROXY")), QStringLiteral("http://shell-http:1"));
  QCOMPARE(upper.value(QStringLiteral("HTTPS_PROXY")), QStringLiteral("http://shell-https:2"));
  QVERIFY(upper == base);
  base.insert(QStringLiteral("http_proxy"), QStringLiteral("http://shell-lower:3"));
  base.insert(QStringLiteral("https_proxy"), QStringLiteral("http://shell-lower-https:4"));
  base.insert(QStringLiteral("ALL_PROXY"), QStringLiteral("socks5://shell-all:5"));
  base.insert(QStringLiteral("PATH"), QStringLiteral("/usr/bin:/bin"));
  const QProcessEnvironment preserved = OWzx::aiBuildCliProcessEnvironment(base);
  QVERIFY(preserved == base);
#ifdef Q_OS_WIN
  // Windows aliases the two spellings. The last insertion wins for both.
  QCOMPARE(preserved.value(QStringLiteral("HTTP_PROXY")), QStringLiteral("http://shell-lower:3"));
  QCOMPARE(preserved.value(QStringLiteral("HTTPS_PROXY")), QStringLiteral("http://shell-lower-https:4"));
  QCOMPARE(preserved.value(QStringLiteral("all_proxy")), QStringLiteral("socks5://shell-all:5"));
#else
  QCOMPARE(preserved.value(QStringLiteral("HTTP_PROXY")), QStringLiteral("http://shell-http:1"));
  QCOMPARE(preserved.value(QStringLiteral("HTTPS_PROXY")), QStringLiteral("http://shell-https:2"));
  QVERIFY(!preserved.contains(QStringLiteral("all_proxy")));
#endif
  QCOMPARE(preserved.value(QStringLiteral("http_proxy")), QStringLiteral("http://shell-lower:3"));
  QCOMPARE(preserved.value(QStringLiteral("https_proxy")),
           QStringLiteral("http://shell-lower-https:4"));
  QCOMPARE(preserved.value(QStringLiteral("ALL_PROXY")), QStringLiteral("socks5://shell-all:5"));
  QCOMPARE(preserved.value(QStringLiteral("PATH")), QStringLiteral("/usr/bin:/bin"));
}

void AppToolTests::cliBackendMultiTurnToolExecutionAndCancel() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  // Resolve a real executable on every platform. Only the transport is injected.
  const QString program = QCoreApplication::applicationFilePath();
  QVERIFY(QFileInfo(program).isExecutable());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.protocol = OWzx::AiApiProtocol::CliClaude;
  cfg.baseUrl = program;
  runtime.configure(cfg);
  QVERIFY(runtime.configured());
  QVERIFY(runtime.start());

  int invocations = 0;
  QList<QByteArray> prompts;
  QSet<QString> programs;
  runtime.setCliProcessRunnerForTest(
      [&](const OWzx::AiCliInvocation &inv,
          OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
          OWzx::NativeAiAgentRuntime::FinishedCallback onFinished)
          -> OWzx::NativeAiAgentRuntime::AbortCallback {
        ++invocations;
        prompts.append(inv.stdinPayload);
        programs.insert(inv.program);
        if (invocations == 1) {
          // Turn 1: thinking + final envelope tool call for a real registry tool.
          onChunk("{\"type\":\"system\",\"subtype\":\"init\"}\n"
                  "{\"type\":\"assistant\",\"message\":{\"id\":\"msg1\",\"content\":["
                  "{\"type\":\"thinking\",\"thinking\":\"先查询场景状态\"},"
                  "{\"type\":\"text\",\"text\":\"我来查看场景。\\n"
                  "<emberslice_tool_call>{\\\"name\\\":\\\"get_app_state\\\",\\\"input\\\":{}}"
                  "</emberslice_tool_call>\"}]}}\n"
                  "{\"type\":\"result\",\"subtype\":\"success\",\"result\":\"我来查看场景。\"}\n");
          onFinished(0, {});
        } else if (invocations == 2) {
          // Turn 2: receives the [Tool Result] block and answers the user.
          onChunk("{\"type\":\"assistant\",\"message\":{\"id\":\"msg2\",\"content\":["
                  "{\"type\":\"text\",\"text\":\"场景检查完成：一切正常。\"}]}}\n"
                  "{\"type\":\"result\",\"subtype\":\"success\",\"result\":\"场景检查完成：一切正常。\"}\n");
          onFinished(0, {});
        }
        return {};
      });

  QSignalSpy done(&runtime, &OWzx::NativeAiAgentRuntime::turnFinished);
  QSignalSpy errors(&runtime, &OWzx::NativeAiAgentRuntime::chatError);
  QSignalSpy toolStarted(&runtime, &OWzx::NativeAiAgentRuntime::toolUseStarted);
  QSignalSpy toolFinished(&runtime, &OWzx::NativeAiAgentRuntime::toolUseFinished);
  QString streamed;
  QObject::connect(&runtime, &OWzx::NativeAiAgentRuntime::assistantDelta,
                   &runtime, [&](const QString &delta) { streamed += delta; });

  QVERIFY(runtime.sendMessage(QStringLiteral("查看当前场景")));
  QCOMPARE(programs, QSet<QString>{program});
  QCOMPARE(invocations, 2);
  QCOMPARE(done.size(), 1);
  QVERIFY(!done.takeFirst().first().toBool());
  QVERIFY(errors.isEmpty());
  QCOMPARE(toolStarted.size(), 1);
  QCOMPARE(toolStarted.first().at(1).toString(), QStringLiteral("get_app_state"));
  QCOMPARE(toolFinished.size(), 1);
  QCOMPARE(toolFinished.first().at(1).toBool(), true);
  QVERIFY2(!streamed.contains("emberslice"),
           "the envelope must never reach the streamed chat bubble");

  // The first prompt carries the envelope contract and the tool catalog.
  QVERIFY2(prompts.at(0).contains("emberslice_tool_call"),
           "prompt must teach the EmberSlice tool envelope");
  QVERIFY2(prompts.at(0).contains("get_app_state"),
           "prompt must list the registry tool catalog");
  QVERIFY2(prompts.at(0).contains("查看当前场景"),
           "prompt must carry the user turn");
  // The second prompt carries the executed tool result.
  QVERIFY2(prompts.at(1).contains("[Tool Result] tool=get_app_state"),
           "tool result must feed the next CLI turn");
  QVERIFY2(prompts.at(1).contains("查看当前场景"),
           "history must persist across CLI turns");

  // Mid-turn cancel: the runner stalls, cancelTurn() aborts the transport and
  // finishes the turn cleanly.
  bool aborted = false;
  runtime.setCliProcessRunnerForTest(
      [&](const OWzx::AiCliInvocation &inv,
          OWzx::NativeAiAgentRuntime::ChunkCallback,
          OWzx::NativeAiAgentRuntime::FinishedCallback)
          -> OWzx::NativeAiAgentRuntime::AbortCallback {
        ++invocations;
        prompts.append(inv.stdinPayload);
        programs.insert(inv.program);
        // No onFinished: the turn stalls until cancelTurn() aborts it.
        return [&aborted]() { aborted = true; };
      });
  QSignalSpy doneSpy(&runtime, &OWzx::NativeAiAgentRuntime::turnFinished);
  QVERIFY(runtime.sendMessage(QStringLiteral("再来一轮")));
  QCOMPARE(invocations, 3);
  QCOMPARE(programs, QSet<QString>{program});
  QVERIFY(runtime.busy());
  runtime.cancelTurn();
  QVERIFY(aborted);
  QVERIFY(!runtime.busy());
  QCOMPARE(doneSpy.size(), 1);
  QCOMPARE(doneSpy.first().at(0).toBool(), false);
  QVERIFY(errors.isEmpty());
}

void AppToolTests::cliProtocolConfiguredWithoutApiKey() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.protocol = OWzx::AiApiProtocol::CliCodex;
  cfg.baseUrl = QCoreApplication::applicationFilePath();
  QVERIFY(QFileInfo(cfg.baseUrl).isExecutable());
  cfg.model = QStringLiteral("gpt-6.3-astra");
  QVERIFY(cfg.apiKey.isEmpty());
  runtime.configure(cfg);
  QVERIFY(runtime.configured());
  QVERIFY(runtime.start());
  QCOMPARE(runtime.resolvedProtocol(), OWzx::AiApiProtocol::CliCodex);

  // A missing binary is honestly not configured and reports a diagnostic.
  QSignalSpy errors(&runtime, &OWzx::NativeAiAgentRuntime::chatError);
  QTemporaryDir emptyDir;
  QVERIFY(emptyDir.isValid());
  cfg.baseUrl = emptyDir.filePath(QStringLiteral("missing-codex.exe"));
  runtime.configure(cfg);
  QVERIFY(!runtime.configured());
  QVERIFY(!runtime.start());
  QCOMPARE(errors.size(), 1);
  QVERIFY(errors.first().first().toString().contains(QStringLiteral("codex-cli")));

  // Protocol string mapping round trip (SettingsViewModel persisted values).
  QCOMPARE(OWzx::aiProtocolToString(OWzx::AiApiProtocol::CliClaude), QStringLiteral("claude-cli"));
  QCOMPARE(OWzx::aiProtocolFromString(QStringLiteral("codex-cli")), OWzx::AiApiProtocol::CliCodex);
  QCOMPARE(OWzx::aiProtocolFromString(QStringLiteral("claude-cli")), OWzx::AiApiProtocol::CliClaude);
  QCOMPARE(OWzx::aiProtocolFromString(QStringLiteral("agy-cli")), OWzx::AiApiProtocol::CliAgy);
  QCOMPARE(OWzx::aiProtocolFromString(QStringLiteral("nonsense")), OWzx::AiApiProtocol::Auto);
  QVERIFY(OWzx::isCliProtocolString(QStringLiteral("agy-cli")));
  QVERIFY(!OWzx::isCliProtocolString(QStringLiteral("anthropic")));
}

// ── 方案 1: async non-blocking CAD execution + smart staging card ────────────

namespace {

// Injects one Anthropic-style model step through the test transport: an
// optional tool_use block, then a plain final-text step.
void feedToolRound(int round, const QByteArray &toolUseJson,
                   OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
                   OWzx::NativeAiAgentRuntime::FinishedCallback onFinished) {
  if (round == 1 && !toolUseJson.isEmpty()) {
    onChunk("event: content_block_start\n"
            "data: {\"type\":\"content_block_start\",\"index\":0,"
            "\"content_block\":{\"type\":\"tool_use\",\"id\":\"tu_stage1\","
            "\"name\":\"cad_build_parametric\",\"input\":" + toolUseJson + "}}\n\n"
            "event: message_delta\n"
            "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"tool_use\"}}\n\n");
  } else {
    onChunk("event: content_block_start\n"
            "data: {\"type\":\"content_block_start\",\"index\":0,"
            "\"content_block\":{\"type\":\"text\",\"text\":\"完成\"}}\n\n"
            "event: message_delta\n"
            "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}\n\n");
  }
  onFinished(200, {});
}

// Bed rectangle (x, slic3r-depth-y) of one object from the GL-frame bbox.
QRectF bedRectOfObject(ProjectService *project, int objectIndex) {
  const QVariantMap box =
      project->instanceWorldBoundingBox(objectIndex, 0, -1);
  if (box.isEmpty())
    return QRectF();
  return QRectF(
      QPointF(box.value(QStringLiteral("minX")).toDouble(),
              -box.value(QStringLiteral("maxZ")).toDouble()),
      QPointF(box.value(QStringLiteral("maxX")).toDouble(),
              -box.value(QStringLiteral("minZ")).toDouble())).normalized();
}

}  // namespace

void AppToolTests::codexReferenceAttachments() {
  using Runtime = OWzx::NativeAiAgentRuntime;
  Runtime runtime(registry_.get());
  Runtime::Config cfg;
  cfg.baseUrl = QCoreApplication::applicationFilePath();
  cfg.protocol = OWzx::AiApiProtocol::CliClaude;
  cfg.model = "gpt-6.3-astra";
  runtime.configure(cfg);
  QVERIFY(runtime.referenceDestination().isEmpty());
  cfg.protocol = OWzx::AiApiProtocol::CliCodex;
  runtime.configure(cfg);
  QVERIFY(runtime.start());
  AiViewModel vm(&runtime);
  vm.setEnabled(true);

  QTemporaryDir dir;
  QList<QUrl> urls;
  for (const auto color : {Qt::blue, Qt::red}) {
    const auto file = dir.filePath(QString("private-%1.png").arg(urls.size()));
    QImage image(50, 65, QImage::Format_RGB32);
    image.fill(color);
    QVERIFY(image.save(file));
    urls.append(QUrl::fromLocalFile(file));
  }
  QList<OWzx::AiCliInvocation> calls;
  QList<QList<QColor>> colors;
  Runtime::ChunkCallback emitChunk;
  Runtime::FinishedCallback finish;
  int aborted = 0;
  runtime.setCliProcessRunnerForTest([&](const OWzx::AiCliInvocation &inv, auto chunk, auto done) {
    calls.append(inv);
    QList<QColor> seen;
    for (int i = 0; i + 1 < inv.arguments.size(); ++i) {
      if (inv.arguments[i] != "-i" && inv.arguments[i] != "--image")
        continue;
      const auto path = inv.arguments[i+1];
      if (QFileInfo(path).absolutePath() != inv.workingDirectory)
        continue;
      const QImage image(path);
      if (!image.isNull())
        seen.append(image.pixelColor(0, 0));
    }
    colors.append(seen);
    emitChunk = std::move(chunk);
    finish = std::move(done);
    return [&] { ++aborted; };
  });
  QSignalSpy done(&runtime, &Runtime::turnFinished);
  QSignalSpy tools(&runtime, &Runtime::toolUseStarted);
  QSignalSpy errors(&runtime, &Runtime::chatError);
  const auto send = [&]() {
    QVERIFY(vm.addReferenceFiles(urls));
    QTRY_COMPARE(vm.referenceImages().size(), 2);
    QVERIFY(vm.sendReferenceMessage("use both references"));
  };
  send();
  QTRY_COMPARE(calls.size(), 1);
  QCOMPARE(colors.first(), QList<QColor>({Qt::blue, Qt::red}));
  const auto &first = calls.first();
  QVERIFY(first.stdinPayload.contains("use both references"));
  QVERIFY(!first.stdinPayload.contains(dir.path().toUtf8()));
  QVERIFY(!first.stdinPayload.contains("data:image/"));
  QVERIFY(!first.workingDirectory.isEmpty());
  QVERIFY(first.arguments.contains("--ephemeral"));
  QVERIFY(first.arguments.contains("read-only"));
  QVERIFY(first.arguments.contains(cfg.model));
  QVERIFY(first.arguments.contains("model_reasoning_effort=\"high\""));
  const auto stale = finish;
  vm.cancelTurn();
  QCOMPARE(aborted, 1);
  QVERIFY(!runtime.busy());
  QTRY_VERIFY(!QFileInfo::exists(first.workingDirectory));

  send();
  QTRY_COMPARE(calls.size(), 2);
  stale(0, {});
  QVERIFY(runtime.busy());
  // Malformed output must not invoke arbitrary app tools or retry as text.
  emitChunk("{\"type\":\"turn.started\"}\n");
  emitChunk("{\"type\":\"item.completed\",\"item\":{\"type\":\"agent_message\","
            "\"text\":\"<emberslice_tool_call>{\\\"name\\\":\\\"undo\\\"}</emberslice_tool_call>\"}}\n"
            "{\"type\":\"turn.completed\"}\n");
  finish(0, {});
  QTRY_VERIFY(!runtime.busy());
  QVERIFY(!errors.isEmpty());
  QVERIFY(tools.isEmpty());
  QCOMPARE(calls.size(), 2);
  QTRY_VERIFY(!QFileInfo::exists(calls[1].workingDirectory));

  // An error inside the turn or an attempt to execute a tool remains fatal,
  // even with a valid-looking final reply.
  for (const QByteArray kind : {"error", "command_execution", "mcp_tool_call"}) {
    OWzx::AiCliNdjsonParser parser;
    parser.reset(true);
    parser.feed(R"({"type":"turn.started"}
{"type":"item.completed","item":{"type":")" + kind + R"("}}
{"type":"item.completed","item":{"type":"agent_message","text":"{\"name\":\"reply\",\"title\":\"\",\"engine\":\"threejs\",\"message\":\"ok\",\"script\":\"\"}"}}
{"type":"turn.completed"}
)", {});
    QVERIFY(parser.finalize().hasError);
  }

  const int prior = done.size();
  QVERIFY(runtime.sendReferenceMessage("bad PNG", {{{}, "bm90LXBuZw=="}}));
  QTRY_VERIFY(done.size() > prior);
  QVERIFY(done.last().first().toBool());
  QCOMPARE(calls.size(), 2);
  QVERIFY(vm.sendMessage("plain text"));
  QTRY_COMPARE(calls.size(), 3);
  QVERIFY(colors.last().isEmpty());
  QVERIFY(calls.last().workingDirectory.isEmpty());
  QVERIFY(!calls.last().stdinPayload.contains(calls.first().workingDirectory.toUtf8()));
  vm.cancelTurn();
}

void AppToolTests::referenceDraftLifecycle() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config config;
  config.baseUrl = QStringLiteral("http://127.0.0.1:8080/v1");
  config.model = "vision";
  runtime.configure(config);
  QVERIFY(runtime.start());
  AiViewModel vm(&runtime);
  vm.setEnabled(true);
  QTemporaryDir dir;
  const QUrl url = QUrl::fromLocalFile(dir.filePath("test.png"));
  QImage image(16, 32, QImage::Format_RGB32);
  image.fill(Qt::green);
  QVERIFY(image.save(url.toLocalFile()));
  QVERIFY(vm.addReferenceFiles({url, url, url, url}));
  QVERIFY(!vm.sendReferenceMessage("wait"));
  QTRY_COMPARE(vm.referenceImages().size(), 4);
  QVERIFY(!vm.addReferenceFiles({url}));
  QVERIFY(!vm.referenceError().isEmpty());
  QVERIFY(!vm.sendReferenceMessage("reject"));
  vm.removeReferenceImage(1);
  QCOMPARE(vm.referenceImages().size(), 3);
  QVERIFY(vm.referenceError().isEmpty());
  QVERIFY(vm.addReferenceFiles({QUrl("https://example.invalid/no.png")}));
  QTRY_VERIFY(!vm.referenceLoading());
  QCOMPARE(vm.referenceImages().size(), 3);
  QVERIFY(!vm.referenceError().isEmpty());
  vm.clearReferenceImages();
  QVERIFY(vm.addReferenceFiles({url}));
  vm.clearHistory();
  QVERIFY(vm.referenceImages().isEmpty());
  QVERIFY(!vm.referenceLoading());
  QVERIFY(vm.addReferenceFiles({url, url}));
  QTRY_COMPARE(vm.referenceImages().size(), 2);
  config.model = "new-vision";
  runtime.configure(config);
  QVERIFY(vm.referenceImages().isEmpty());
  QVERIFY(runtime.start());

  // A response can name a tool even if the provider never saw it advertised.
  // The runtime must reject it before execution or permission UI.
  int calls = 0;
  runtime.setRequestSenderForTest([&](auto, auto, const QByteArray &, auto chunk, auto finish) {
    if (++calls == 1)
      chunk(R"({"choices":[{"message":{"role":"assistant","tool_calls":[{"id":"other","type":"function","function":{"name":"undo","arguments":"{}"}}]},"finish_reason":"tool_calls"}]})");
    else
      chunk(R"({"choices":[{"message":{"role":"assistant","content":"done"},"finish_reason":"stop"}]})");
    finish(200, {});
    return OWzx::NativeAiAgentRuntime::AbortCallback{};
  });
  QSignalSpy finished(&runtime, &OWzx::NativeAiAgentRuntime::toolUseFinished);
  QVERIFY(vm.addReferenceFiles({url}));
  QTRY_COMPARE(vm.referenceImages().size(), 1);
  QVERIFY(vm.sendReferenceMessage("build"));
  QTRY_COMPARE(finished.size(), 1);
  QVERIFY(!finished.first().at(1).toBool());
  QVERIFY(finished.first().at(2).toString().contains("Only CAD creation"));
  QCOMPARE(calls, 2);
  config.localOllama = true;
  runtime.configure(config);
  QVERIFY(!vm.referenceCapable());
  QVERIFY(!vm.sendReferenceMessage("reject"));
}

void AppToolTests::referenceCadRoundTrip() {
#ifdef Q_OS_MACOS
  QString envReason;
  QVERIFY2(cad_->isEnvironmentAvailable(&envReason, true), qPrintable(envReason));
#endif
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  QString path = dir.filePath("input.png");
  QImage original(180, 240, QImage::Format_RGB32);
  original.fill(Qt::red);
  QVERIFY(original.save(path));
  QString script = "from build123d import *\nPARAMS = {\n"
                   "    'width': 28.0,  # min=20, max=50, step=1, unit=mm\n"
                   "}\nRESULT = Box(PARAMS['width'], 20, 12)\n";
  // Optional local replay of a trusted sandbox response and its reference.
  // No personal images, prompts, credentials or provider calls in the gate.
  const QString fixture = qEnvironmentVariable("OWZX_REFERENCE_REPLAY");
  if (!fixture.isEmpty()) {
    path = fixture + ".jpg";
    QFile file(fixture + ".py");
    QVERIFY(file.open(QIODevice::ReadOnly));
    script = QString::fromUtf8(file.readAll());
  }
  const int before = project_->modelCount();
  const int previous = project_->currentPlateIndex();
  QVERIFY(project_->addPlate());
  const int target = project_->plateCount() - 1;
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("http://127.0.0.1:8080/v1/messages");
  cfg.model = "test-vision";
  runtime.configure(cfg);
  QVERIFY(runtime.start());
  AiViewModel vm(&runtime);
  vm.setEnabled(true);
  QList<QJsonObject> requests;
  const auto args = QJsonDocument(QJsonObject{{"script", script}, {"name", "Reference"},
                                              {"plateIndex", target}}).toJson(QJsonDocument::Compact);
  runtime.setRequestSenderForTest([&](auto, auto, const QByteArray &body, auto chunk, auto finish) {
    requests.append(QJsonDocument::fromJson(body).object());
    feedToolRound(requests.size(), args, chunk, finish);
    return OWzx::NativeAiAgentRuntime::AbortCallback{};
  });
  QSignalSpy done(&runtime, &OWzx::NativeAiAgentRuntime::turnFinished);
  QSignalSpy tools(&runtime, &OWzx::NativeAiAgentRuntime::toolUseFinished);
  QVERIFY(vm.addReferenceFiles({QUrl::fromLocalFile(path)}));
  QTRY_VERIFY(!vm.referenceLoading());
  QVERIFY2(vm.referenceImages().size() == 1, qPrintable(vm.referenceError()));
  QVERIFY(vm.sendReferenceMessage("按图建模，保留可调参数"));
  QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 90000);
  QCOMPARE(requests.size(), 2);
  QCOMPARE(tools.size(), 1);
  const QString summary = tools.first().at(2).toString();
  const auto result = QJsonDocument::fromJson(summary.toUtf8()).object();
#ifdef Q_OS_MACOS
  QVERIFY2(result["staged"].toBool(), qPrintable(summary.left(600)));
  QCOMPARE(project_->modelCount(), before);
  const auto id = result["stagedId"].toString();
  const auto stage = cad_->stagedBuild(id);
  QVERIFY(stage && stage->quadView.available);
  QCOMPARE(stage->quadView.views.size(), 4);
  QVERIFY(stage->build.geometry.watertight);
  QVERIFY(stage->build.geometry.fitsBed);
  QVERIFY(!stage->build.params.isEmpty());
#else
  QVERIFY(!tools.first().at(1).toBool());
  QCOMPARE(result["errorType"].toString(), QStringLiteral("environment_error"));
  QVERIFY2(result["error"].toString().contains(QStringLiteral("OS-enforced CAD sandbox unavailable")),
           qPrintable(summary));
  QCOMPARE(project_->modelCount(), before);
  QCOMPARE(project_->plateObjectCount(target), 0);
  QCOMPARE(cad_->stagedBuildCount(), 0);
#endif
  for (const auto &request : std::as_const(requests)) {
    QCOMPARE(request["tools"].toArray().size(), 1);
    const auto content = request["messages"].toArray().first().toObject()["content"].toArray();
    const auto data = content.last().toObject()["source"].toObject()["data"].toString();
    QVERIFY(!QImage::fromData(QByteArray::fromBase64(data.toLatin1())).isNull());
  }
#ifdef Q_OS_MACOS
  if (!fixture.isEmpty()) {
    QTemporaryDir output(QFileInfo(fixture).absolutePath() + "/result-XXXXXX");
    QVERIFY(output.isValid());
    output.setAutoRemove(false);
    QVERIFY(QFile::copy(stage->build.stlPath, output.filePath("model.stl")));
    for (const auto &view : stage->quadView.views) {
      QFile png(output.filePath(view.viewName + ".png"));
      QVERIFY(png.open(QIODevice::WriteOnly));
      QCOMPARE(png.write(view.pngBytes), view.pngBytes.size());
    }
    qInfo() << output.path() << stage->build.params << stage->build.geometry.sizeMm;
  }
  QVERIFY(vm.placeStagedCadModel(id, false));
  QCOMPARE(project_->plateObjectCount(target), 1);
  const auto record = cad_->recordForObject(project_->plateObjectIndices(target).first());
  QVERIFY(record.has_value());
  QCOMPARE(record->params, stage->build.params);
#endif
  QVERIFY(vm.sendMessage("done"));
  QCOMPARE(requests.size(), 3);
  const auto source = requests.first()["messages"].toArray().first().toObject()["content"]
      .toArray().last().toObject()["source"].toObject()["data"].toString();
  QVERIFY(!QJsonDocument(requests.last()).toJson().contains(source.toLatin1()));
#ifdef Q_OS_MACOS
  cad_->ensureFinalGeometryActive();
  QVERIFY(registry_->execute(QStringLiteral("undo"), {}).ok);
#endif
  QCOMPARE(project_->modelCount(), before);
  QVERIFY(project_->setCurrentPlateIndex(previous));
}

// Case A (empty plate) over the real async path: the sandbox runs off the
// GUI thread, the tool imports immediately (staged=false) and the parametric
// record + build-timeline replay start with zero extra clicks.
void AppToolTests::nativeAiRuntimeRunsCadBuildAsyncOnEmptyPlate() {
#ifdef Q_OS_MACOS
  QString envReason;
  QVERIFY2(cad_->isEnvironmentAvailable(&envReason, true), qPrintable(envReason));
#endif

  const int modelCountBefore = project_->modelCount();
  const int plateBefore = project_->currentPlateIndex();
  QVERIFY(project_->addPlate());
  const int targetPlate = project_->plateCount() - 1;
  QCOMPARE(project_->plateObjectCount(targetPlate), 0);

  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  cfg.apiKey = QStringLiteral("test-key");
  cfg.model = QStringLiteral("glm-5.3-flash");
  runtime.configure(cfg);
  QVERIFY(runtime.start());
  AiViewModel vm(&runtime);

  int round = 0;
  runtime.setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
          const QByteArray &,
          OWzx::NativeAiAgentRuntime::ChunkCallback onChunk,
          OWzx::NativeAiAgentRuntime::FinishedCallback onFinished)
          -> OWzx::NativeAiAgentRuntime::AbortCallback {
        feedToolRound(++round,
                      QByteArray("{\"script\":\"from build123d import *\\n"
                                 "RESULT = Box(30.0, 20.0, 10.0)\\n\","
                                 "\"name\":\"AsyncBox\",\"plateIndex\":") +
                          QByteArray::number(targetPlate) + QByteArray("}"),
                      onChunk, onFinished);
        return {};
      });

  QSignalSpy started(&runtime, &OWzx::NativeAiAgentRuntime::toolUseStarted);
  QSignalSpy finished(&runtime, &OWzx::NativeAiAgentRuntime::toolUseFinished);
  QSignalSpy progress(&runtime, &OWzx::NativeAiAgentRuntime::toolProgressText);
  QSignalSpy done(&runtime, &OWzx::NativeAiAgentRuntime::turnFinished);

  QElapsedTimer clock;
  clock.start();
  QVERIFY(runtime.sendMessage(QStringLiteral("在空盘上建一个盒子")));
  const qint64 sendMs = clock.elapsed();
  // Non-blocking contract: sendMessage dispatched the tool and returned
  // while the sandbox still runs on the worker thread (a synchronous
  // GUI-thread build would burn the whole sandbox duration here).
  QVERIFY2(sendMs < 2000,
           qPrintable(QStringLiteral("sendMessage blocked %1 ms on the sandbox "
                                     "(GUI thread froze)").arg(sendMs)));
  QCOMPARE(started.size(), 1);
  QCOMPARE(runtime.busy(), true);
  QVERIFY(done.isEmpty());

  QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 90000);
  QCOMPARE(round, 2);
  QVERIFY(!done.takeFirst().first().toBool());
  QCOMPARE(finished.size(), 1);
  QVERIFY(progress.size() >= 1);  // CAD stage line surfaced up front

  const QString summary = finished.first().at(2).toString();
  const QJsonObject res = QJsonDocument::fromJson(summary.toUtf8()).object();
#ifdef Q_OS_MACOS
  QVERIFY2(res.value(QStringLiteral("ok")).toBool(false),
           qPrintable(summary));
  QCOMPARE(res.value(QStringLiteral("staged")).toBool(true), false);
  const QString cadId = res.value(QStringLiteral("cadId")).toString();
  QVERIFY(!cadId.isEmpty());
  const int objIdx = res.value(QStringLiteral("objectIndex")).toInt(-1);
  QVERIFY(objIdx >= 0);
  QCOMPARE(project_->plateObjectCount(targetPlate), 1);
  QCOMPARE(project_->plateIndexForObject(objIdx), targetPlate);
  // Case A zero-extra-clicks contract: the parametric record is registered
  // against the fresh object (a multi-step build would auto-start the
  // timeline replay via registerRecord; this single-step script has nothing
  // to replay).
  QVERIFY(cad_->recordForObject(objIdx).has_value());
#else
  QVERIFY(!finished.first().at(1).toBool());
  QCOMPARE(res.value(QStringLiteral("errorType")).toString(), QStringLiteral("environment_error"));
  QVERIFY2(res.value(QStringLiteral("error")).toString().contains(
               QStringLiteral("OS-enforced CAD sandbox unavailable")), qPrintable(summary));
  QCOMPARE(project_->plateObjectCount(targetPlate), 0);
#endif
  QCOMPARE(cad_->stagedBuildCount(), 0);
  for (const QVariant &m : vm.messages())
    QVERIFY2(m.toMap().value(QStringLiteral("kind")).toString()
                 != QLatin1String("cad_stage"),
             "empty-plate build must not emit a staging card");

#ifdef Q_OS_MACOS
  cad_->ensureFinalGeometryActive();
  // One undo removes the import (the service-level addPlate above pushed no
  // undo entry); the empty spare plate is left behind harmlessly.
  QVERIFY(registry_->execute(QStringLiteral("undo"), {}).ok);
#endif
  QCOMPARE(project_->modelCount(), modelCountBefore);
  QVERIFY(project_->setCurrentPlateIndex(plateBefore));
}

// Case B round trip: busy plate -> cad_stage card (plate/selection
// untouched) -> placeStagedCadModel(..., false) imports onto a free spot
// without overlapping the existing model and starts the timeline replay.
void AppToolTests::cadStagingCardPlacementRoundTrip() {
  const int modelCountBefore = project_->modelCount();
  const int currentPlate = project_->currentPlateIndex();
  const QList<int> existingOnPlate = project_->plateObjectIndices(currentPlate);
  QVERIFY(existingOnPlate.size() >= 1);
  const int existingIdx = existingOnPlate.first();
  const int selectionBefore = editor_->selectedSourceObjectIndex();

  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  cfg.apiKey = QStringLiteral("test-key");
  runtime.configure(cfg);
  QVERIFY(runtime.start());
  AiViewModel vm(&runtime);

  // Exercise placement and the timeline with distinct, real STL artifacts.
  // The actual CAD generation path is covered separately on macOS.
  const QString firstStepPath = QStringLiteral(QT_TESTCASE_SOURCEDIR)
      + QStringLiteral("/tests/test_models/Block20XY.stl");
  Slic3r::TriangleMesh firstStep;
  QVERIFY(firstStep.ReadSTLFile(firstStepPath.toStdString().c_str()));
  const double firstStepVolume = Slic3r::its_volume(firstStep.its);
  QVERIFY(firstStepVolume > 0.0);
  OWzx::CadBuildResult build;
  build.ok = true;
  build.engine = QStringLiteral("build123d");
  build.name = QStringLiteral("StagedBracket");
  build.stlPath = kStlPath;
  build.geometry.valid = true;
  build.geometry.sizeMm = QVector3D(40.0f, 30.0f, 20.0f);
  build.geometry.watertight = true;
  build.geometry.fitsBed = true;
  for (int s = 0; s < 2; ++s) {
    OWzx::CadBuildStep step;
    step.index = s;
    step.title = s == 0 ? QStringLiteral("拉伸底盘") : QStringLiteral("长出凸台");
    step.stlPath = s == 0 ? firstStepPath : kStlPath;
    build.buildSteps.append(step);
  }

  QSignalSpy stagedSpy(cad_.get(), &OWzx::CadParametricService::buildStaged);
  QSignalSpy resolvedSpy(cad_.get(),
                         &OWzx::CadParametricService::stagedBuildResolved);
  const QString stagedId = cad_->stageBuildResult(build, QStringLiteral("PARAMS = {}"),
                                                  currentPlate);
  QVERIFY(!stagedId.isEmpty());
  QCOMPARE(stagedSpy.size(), 1);
  QCOMPARE(cad_->stagedBuildCount(), 1);
  // The staged snapshot renders straight from the STL so the multimodal VLM
  // self-check works without importing.
  QVERIFY(cad_->stagedBuild(stagedId).has_value());
  QVERIFY(cad_->stagedBuild(stagedId)->quadView.available);

  // Card payload + chat row (pending, untouched plate).
  const QVariantMap card = cad_->stagedBuildCard(stagedId);
  QCOMPARE(card.value(QStringLiteral("name")).toString(), QStringLiteral("StagedBracket"));
  QVERIFY(card.value(QStringLiteral("sizeMm")).toMap()
              .value(QStringLiteral("x")).toDouble() > 0);
  QCOMPARE(card.value(QStringLiteral("watertight")).toBool(), true);
  QVERIFY(!card.value(QStringLiteral("thumbnail")).toString().isEmpty());
  QCOMPARE(project_->modelCount(), modelCountBefore);
  QCOMPARE(editor_->selectedSourceObjectIndex(), selectionBefore);

  int cardRow = -1;
  const QVariantList rows = vm.messages();
  for (int i = 0; i < rows.size(); ++i) {
    const QVariantMap entry = rows.at(i).toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("cad_stage")) {
      cardRow = i;
      QCOMPARE(entry.value(QStringLiteral("stagedId")).toString(), stagedId);
      QCOMPARE(entry.value(QStringLiteral("stagedState")).toString(),
               QStringLiteral("pending"));
    }
  }
  QVERIFY2(cardRow >= 0, "cad_stage card must be inserted into the chat stream");

  // Place on the current plate: no overlap with the existing model.
  QVERIFY(vm.placeStagedCadModel(stagedId, false));
  QCOMPARE(resolvedSpy.size(), 1);
  QCOMPARE(resolvedSpy.first().at(1).toString(), QStringLiteral("placed_current"));
  QCOMPARE(cad_->stagedBuildCount(), 0);
  QCOMPARE(project_->modelCount(), modelCountBefore + 1);
  QCOMPARE(cad_->timelineVisible(), true);

  int newIdx = -1;
  const QStringList names = project_->objectNames();
  for (int i = 0; i < names.size(); ++i) {
    if (names.at(i) == QStringLiteral("StagedBracket"))
      newIdx = i;
  }
  QVERIFY(newIdx >= 0);
  QCOMPARE(project_->plateIndexForObject(newIdx), currentPlate);
  // 暂存放置丢脚本回归：放置后的参数化记录必须携带原始暂存脚本（历史缺陷
  // 在这里把对象名当脚本登记，PARAMS 滑杆与 cad_update_params 全部失效）。
  const auto placedRec = cad_->recordForObject(newIdx);
  QVERIFY(placedRec.has_value());
  QCOMPARE(placedRec->script, QStringLiteral("PARAMS = {}"));
  // Selection follows the freshly placed model; the card flipped in place.
  QCOMPARE(editor_->selectedSourceObjectIndex(), newIdx);
  int resolvedRows = 0;
  for (const QVariant &m : vm.messages()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("cad_stage")) {
      QCOMPARE(entry.value(QStringLiteral("stagedId")).toString(), stagedId);
      QCOMPARE(entry.value(QStringLiteral("stagedState")).toString(),
               QStringLiteral("placed_current"));
      ++resolvedRows;
    }
  }
  QCOMPARE(resolvedRows, 1);

  const QRectF existingRect = bedRectOfObject(project_.get(), existingIdx);
  const QRectF newRect = bedRectOfObject(project_.get(), newIdx);
  QVERIFY2(!existingRect.isEmpty() && !newRect.isEmpty(),
           "both objects must resolve a world bbox");
  QVERIFY2(!newRect.adjusted(-1.9, -1.9, 1.9, 1.9).intersects(existingRect),
           qPrintable(QStringLiteral("placed model overlaps the existing one: "
                                    "new=(%1,%2 %3x%4) existing=(%5,%6 %7x%8)")
                         .arg(newRect.left())
                         .arg(newRect.top())
                         .arg(newRect.width())
                         .arg(newRect.height())
                         .arg(existingRect.left())
                         .arg(existingRect.top())
                         .arg(existingRect.width())
                         .arg(existingRect.height())));

  const auto finalMesh = project_->volumeMeshTriangleMesh(newIdx, 0);
  QVERIFY(finalMesh);
  const double finalVolume = Slic3r::its_volume(finalMesh->its);
  QVERIFY(qAbs(finalVolume - firstStepVolume) > 1.0);
  const auto visibleMeshVolume = [&]() -> double {
    const auto scene = editor_->sceneRenderStore()->sceneSnapshot();
    if (scene) {
      for (const auto &batch : scene->batches) {
        if (batch.sourceObjectIndex == newIdx && batch.volumeIndex == 0
            && batch.chunk && batch.chunk->sourceMesh)
          return Slic3r::its_volume(*batch.chunk->sourceMesh);
      }
    }
    return -1.0;
  };
  const int undoCount = undo_->stack()->count();
  cad_->selectTimelineStep(0);
  QTRY_VERIFY(qAbs(visibleMeshVolume() - firstStepVolume) < 0.1);
  QCOMPARE(project_->volumeMeshTriangleMesh(newIdx, 0), finalMesh);
  QCOMPARE(undo_->stack()->count(), undoCount);

  cad_->ensureFinalGeometryActive();
  QVERIFY(!cad_->timelineVisible());
  QTRY_VERIFY(qAbs(visibleMeshVolume() - finalVolume) < 0.1);
  QCOMPARE(project_->volumeMeshTriangleMesh(newIdx, 0), finalMesh);
  QCOMPARE(undo_->stack()->count(), undoCount);
  QVERIFY(registry_->execute(QStringLiteral("undo"), {}).ok);
  QCOMPARE(project_->modelCount(), modelCountBefore);
}

// Case B alternates: placing onto a fresh plate, dismissing cleanly, and the
// unknown-stagedId failure path.
void AppToolTests::cadStagingNewPlateAndDismissRoundTrip() {
  const int modelCountBefore = project_->modelCount();
  const int plateCountBefore = project_->plateCount();
  const int currentPlate = project_->currentPlateIndex();
  const int objectsOnCurrentBefore = project_->plateObjectCount(currentPlate);

  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  cfg.apiKey = QStringLiteral("test-key");
  runtime.configure(cfg);
  QVERIFY(runtime.start());
  AiViewModel vm(&runtime);

  OWzx::CadBuildResult build;
  build.ok = true;
  build.engine = QStringLiteral("build123d");
  build.name = QStringLiteral("StagedWidget");
  build.stlPath = kStlPath;
  build.geometry.valid = true;
  build.geometry.sizeMm = QVector3D(20.0f, 20.0f, 10.0f);
  build.geometry.watertight = true;
  build.geometry.fitsBed = true;

  QSignalSpy resolvedSpy(cad_.get(),
                         &OWzx::CadParametricService::stagedBuildResolved);

  // ── 新开一盘: appends a plate, switches to it, imports centered there. ────
  const QString stagedId = cad_->stageBuildResult(build, QStringLiteral("PARAMS = {}"),
                                                  currentPlate);
  QVERIFY(!stagedId.isEmpty());
  QVERIFY(vm.placeStagedCadModel(stagedId, true));
  QCOMPARE(resolvedSpy.size(), 1);
  QCOMPARE(resolvedSpy.first().at(1).toString(), QStringLiteral("placed_new"));
  QCOMPARE(project_->plateCount(), plateCountBefore + 1);
  const int lastPlate = project_->plateCount() - 1;
  QCOMPARE(project_->currentPlateIndex(), lastPlate);
  QCOMPARE(project_->plateObjectCount(lastPlate), 1);
  QCOMPARE(project_->plateObjectCount(currentPlate), objectsOnCurrentBefore);
  QCOMPARE(cad_->stagedBuildCount(), 0);
  QVERIFY(registry_->execute(QStringLiteral("undo"), {}).ok);   // import
  QVERIFY(registry_->execute(QStringLiteral("undo"), {}).ok);   // addPlate
  QCOMPARE(project_->plateCount(), plateCountBefore);
  // The undo may leave the current plate pointing anywhere; pin it back so
  // the dismiss assertions below are deterministic.
  QVERIFY(project_->setCurrentPlateIndex(currentPlate));

  // ── 暂不放入: dismisses cleanly without touching any plate. ───────────────
  const QString stagedId2 = cad_->stageBuildResult(build, QStringLiteral("PARAMS = {}"),
                                                   currentPlate);
  QVERIFY(!stagedId2.isEmpty());
  const QVariantList rowsBefore = vm.messages();
  int pendingCards = 0;
  for (const QVariant &m : rowsBefore) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("cad_stage")
        && entry.value(QStringLiteral("stagedId")).toString() == stagedId2) {
      QCOMPARE(entry.value(QStringLiteral("stagedState")).toString(),
               QStringLiteral("pending"));
      ++pendingCards;
    }
  }
  QCOMPARE(pendingCards, 1);
  vm.dismissStagedCadModel(stagedId2);
  QCOMPARE(cad_->stagedBuildCount(), 0);
  QCOMPARE(project_->modelCount(), modelCountBefore);
  QCOMPARE(project_->plateCount(), plateCountBefore);
  QCOMPARE(resolvedSpy.size(), 2);
  QCOMPARE(resolvedSpy.last().at(1).toString(), QStringLiteral("dismissed"));
  int dismissedRows = 0;
  for (const QVariant &m : vm.messages()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("cad_stage")
        && entry.value(QStringLiteral("stagedId")).toString() == stagedId2
        && entry.value(QStringLiteral("stagedState")).toString()
               == QLatin1String("dismissed")) {
      ++dismissedRows;
    }
  }
  QCOMPARE(dismissedRows, 1);

  // Unknown staged ids fail honestly and keep no state behind.
  QVERIFY(!cad_->placeStagedBuild(QStringLiteral("bogus-staged-id"), false));
  QVERIFY(!cad_->dismissStagedBuild(QStringLiteral("bogus-staged-id")));
  QCOMPARE(cad_->stagedBuildCount(), 0);
}

// 暂存后脚本可重建：staged 卡片携带真实 build123d 脚本，放置后记录保留
// 该脚本，cad_update_params 按参数真实重建几何（w 20 -> 45）。
#ifdef Q_OS_MACOS
void AppToolTests::cadStagingCardScriptRebuildRoundTrip() {
  QString envReason;
  QVERIFY2(cad_->isEnvironmentAvailable(&envReason, true), qPrintable(envReason));

  const int modelCountBefore = project_->modelCount();
  const int currentPlate = project_->currentPlateIndex();

  const QString script = QStringLiteral(
      "from build123d import *\n"
      "PARAMS = {'w': 20.0, 'd': 20.0, 'h': 10.0}\n"
      "RESULT = Box(PARAMS['w'], PARAMS['d'], PARAMS['h'])\n");

  const auto build = cad_->executeScript(script, QStringLiteral("可重建盒"));
  QVERIFY2(build.ok, qPrintable(build.error));
  QCOMPARE(build.params.value(QStringLiteral("w")).toDouble(), 20.0);
  const QString stagedId = cad_->stageBuildResult(build, script, currentPlate);
  QVERIFY(!stagedId.isEmpty());
  QVERIFY(cad_->stagedBuild(stagedId)->script == script);
  QVERIFY(cad_->placeStagedBuild(stagedId, false));
  QCOMPARE(cad_->stagedBuildCount(), 0);

  int newIdx = -1;
  const QStringList names = project_->objectNames();
  for (int i = 0; i < names.size(); ++i) {
    if (names.at(i) == QStringLiteral("可重建盒"))
      newIdx = i;
  }
  QVERIFY(newIdx >= 0);

  const auto rec = cad_->recordForObject(newIdx);
  QVERIFY(rec.has_value());
  QCOMPARE(rec->script, script);  // 历史缺陷在这里存的是对象名

  // 用暂存的脚本真实重建：w 20 -> 45，几何必须真的变宽。
  const OWzx::AppToolResult updated = registry_->execute(
      QStringLiteral("cad_update_params"),
      QJsonObject{{QStringLiteral("cadId"), rec->cadId},
                  {QStringLiteral("params"), QJsonObject{{QStringLiteral("w"), 45.0}}}});
  QVERIFY2(updated.ok,
           qPrintable(QStringLiteral("cad_update_params failed: %1").arg(updated.error)));
  const QJsonObject sizeMm = updated.data.value(QStringLiteral("geometry"))
                                 .toObject()
                                 .value(QStringLiteral("sizeMm"))
                                 .toObject();
  QVERIFY(qAbs(sizeMm.value(QStringLiteral("x")).toDouble() - 45.0) < 0.05);

  cad_->ensureFinalGeometryActive();
  QVERIFY(registry_->execute(QStringLiteral("undo"), {}).ok);  // 撤销参数更新
  QVERIFY(registry_->execute(QStringLiteral("undo"), {}).ok);  // 撤销暂存放置导入
  QCOMPARE(project_->modelCount(), modelCountBefore);
  cad_->clearRecords();
}
#endif

// 真实 3MF 双同名不同网格往返：两个同名参数化对象（不同脚本→不同网格）
// 保存后重开，记录按保存索引精确重绑（改名对象名字跟随），修改指定
// cadId 只动自己的对象，另一个的网格与记录原样不动。
void AppToolTests::resetSingleModel() {
  editor_->clearWorkspace();
  QSignalSpy loaded(project_.get(), &ProjectService::loadFinished);
  QVERIFY(project_->loadFile(kStlPath));
  QTRY_COMPARE_WITH_TIMEOUT(loaded.count(), 1, 15000);
  QVERIFY(loaded.first().first().toBool());
  QCOMPARE(project_->modelCount(), 1);
  editor_->clearUndoStack();
}

void AppToolTests::cad3mfDuplicateNamesBindIndependently_data() {
  QTest::addColumn<bool>("renameFirst");
  QTest::newRow("same-name") << false;
  QTest::newRow("renamed") << true;
}

void AppToolTests::cad3mfDuplicateNamesBindIndependently() {
  QFETCH(bool, renameFirst);
  resetSingleModel();
  if (QTest::currentTestFailed())
    return;
#ifdef Q_OS_MACOS
  QString envReason;
  QVERIFY2(cad_->isEnvironmentAvailable(&envReason, true), qPrintable(envReason));
#endif

  const QString dupName = QStringLiteral("同名盒");
  const QString smallScript = QStringLiteral(
      "from build123d import *\n"
      "PARAMS = {'w': 20.0, 'd': 20.0, 'h': 10.0}\n"
      "RESULT = Box(PARAMS['w'], PARAMS['d'], PARAMS['h'])\n");
  const QString bigScript = QStringLiteral(
      "from build123d import *\n"
      "PARAMS = {'w': 40.0, 'd': 30.0, 'h': 15.0}\n"
      "RESULT = Box(PARAMS['w'], PARAMS['d'], PARAMS['h'])\n");

#ifdef Q_OS_MACOS
  const OWzx::AppToolResult builtA = registry_->execute(
      QStringLiteral("cad_build_parametric"),
      QJsonObject{{QStringLiteral("script"), smallScript},
                  {QStringLiteral("name"), dupName}});
  QVERIFY2(builtA.ok,
           qPrintable(QStringLiteral("build A failed: %1\n%2")
                          .arg(builtA.error,
                               builtA.data.value(QStringLiteral("stderr")).toString())));
  const OWzx::AppToolResult builtB = registry_->execute(
      QStringLiteral("cad_build_parametric"),
      QJsonObject{{QStringLiteral("script"), bigScript},
                  {QStringLiteral("name"), dupName}});
  QVERIFY2(builtB.ok, qPrintable(builtB.error));

  const QString cadIdA = builtA.data.value(QStringLiteral("cadId")).toString();
  const QString cadIdB = builtB.data.value(QStringLiteral("cadId")).toString();
  QVERIFY(!cadIdA.isEmpty() && !cadIdB.isEmpty() && cadIdA != cadIdB);
  const int idxA = builtA.data.value(QStringLiteral("objectIndex")).toInt(-1);
  const int idxB = builtB.data.value(QStringLiteral("objectIndex")).toInt(-1);
#else
  const QString cadIdA = QStringLiteral("small-box");
  const QString cadIdB = QStringLiteral("large-box");
  const int idxA = project_->addPrimitiveToPlate(0, {20.0, 20.0, 10.0});
  const int idxB = project_->addPrimitiveToPlate(0, {40.0, 30.0, 15.0});
  QVERIFY(idxA >= 0 && idxB >= 0 && idxA != idxB);
  QVERIFY(project_->renameObject(idxA, dupName));
  QVERIFY(project_->renameObject(idxB, dupName));
  const QJsonArray records{
      QJsonObject{{"cadId", cadIdA}, {"name", dupName}, {"objectIndex", idxA},
                  {"script", smallScript}, {"params", QJsonObject{{"w", 20}, {"d", 20}, {"h", 10}}}},
      QJsonObject{{"cadId", cadIdB}, {"name", dupName}, {"objectIndex", idxB},
                  {"script", bigScript}, {"params", QJsonObject{{"w", 40}, {"d", 30}, {"h", 15}}}}};
  QCOMPARE(cad_->restoreRecordsFromJson(QJsonDocument(QJsonObject{{"records", records}}).toJson()), 2);
#endif
  QVERIFY(idxA >= 0 && idxB >= 0 && idxA != idxB);
  QCOMPARE(project_->objectNames().value(idxA), dupName);
  QCOMPARE(project_->objectNames().value(idxB), dupName);
  QVERIFY(project_->objectVolume(idxB) > project_->objectVolume(idxA) * 2.0f);
  QCOMPARE(cad_->resolveObjectIndex(*cad_->recordByCadId(cadIdA)), idxA);
  QCOMPARE(cad_->resolveObjectIndex(*cad_->recordByCadId(cadIdB)), idxB);

  // 保存前把 A 改名：序列化按 stableId 解析索引，改名不影响写档绑定。
  const QString expectedA = renameFirst ? QStringLiteral("改名盒") : dupName;
  if (renameFirst)
    QVERIFY(project_->renameObject(idxA, expectedA));

  QTemporaryDir projectDir;
  const QString projectPath = projectDir.filePath(QStringLiteral("dup_names.3mf"));
  QVERIFY(project_->saveProject(projectPath));

  QSignalSpy loadSpy(project_.get(), &ProjectService::loadFinished);
  QVERIFY(project_->loadProject(projectPath));
  QTRY_COMPARE_WITH_TIMEOUT(loadSpy.count(), 1, 15000);
  QVERIFY(loadSpy.first().first().toBool());

  // 重开后：两条记录都在，各绑定各自对象（按保存索引，重名不串）。
  const auto restoredA = cad_->recordByCadId(cadIdA);
  const auto restoredB = cad_->recordByCadId(cadIdB);
  QVERIFY(restoredA.has_value());
  QVERIFY(restoredB.has_value());
  QCOMPARE(restoredA->name, expectedA);  // 记录名字跟随对象
  QCOMPARE(restoredB->name, dupName);
  const int rIdxA = cad_->resolveObjectIndex(*restoredA);
  const int rIdxB = cad_->resolveObjectIndex(*restoredB);
  QVERIFY(rIdxA >= 0 && rIdxB >= 0 && rIdxA != rIdxB);
  QCOMPARE(project_->objectNames().value(rIdxA), expectedA);
  QCOMPARE(project_->objectNames().value(rIdxB), dupName);
  QVERIFY2(project_->objectVolume(rIdxB) > project_->objectVolume(rIdxA) * 2.0f,
           "the big box must stay bound to its own (larger) object");

  // 重开后只修改指定 cadId：A 的 w 20 -> 55，B 的网格与记录不得被牵连。
  const float volBBefore = project_->objectVolume(rIdxB);
#ifndef Q_OS_MACOS
  QCOMPARE(restoredA->script, smallScript);
  QCOMPARE(restoredB->script, bigScript);
  const auto meshA = project_->volumeMeshTriangleMesh(rIdxA, 0);
  const auto meshB = project_->volumeMeshTriangleMesh(rIdxB, 0);
  QVERIFY(meshA && meshB && meshA != meshB);
  const auto recordsBefore = cad_->serializeRecordsToJson();
#endif
  const OWzx::AppToolResult updated = registry_->execute(
      QStringLiteral("cad_update_params"),
      QJsonObject{{QStringLiteral("cadId"), cadIdA},
                  {QStringLiteral("params"), QJsonObject{{QStringLiteral("w"), 55.0}}}});
#ifdef Q_OS_MACOS
  QVERIFY2(updated.ok,
           qPrintable(QStringLiteral("cad_update_params failed: %1").arg(updated.error)));
  QCOMPARE(updated.data.value(QStringLiteral("objectIndex")).toInt(-1), rIdxA);
#else
  QVERIFY(!updated.ok);
  QCOMPARE(updated.data.value(QStringLiteral("errorType")).toString(), QStringLiteral("environment_error"));
  QVERIFY2(updated.error.contains(QStringLiteral("OS-enforced CAD sandbox unavailable")),
           qPrintable(updated.error));

  QSignalSpy failed(cad_.get(), &OWzx::CadParametricService::asyncBuildFailed);
  QSignalSpy completed(cad_.get(), &OWzx::CadParametricService::asyncBuildCompleted);
  cad_->requestAsyncParamUpdate(cadIdA, {{QStringLiteral("w"), 55.0}});
  QVERIFY(cad_->busy());
  QTRY_COMPARE(failed.size(), 1);
  QCOMPARE(failed.first().at(0).toString(), cadIdA);
  QVERIFY(failed.first().at(1).toString().contains(QStringLiteral("OS-enforced CAD sandbox unavailable")));
  QVERIFY(!cad_->busy());
  QVERIFY(completed.isEmpty());
  QCOMPARE(project_->volumeMeshTriangleMesh(rIdxA, 0), meshA);
  QCOMPARE(project_->volumeMeshTriangleMesh(rIdxB, 0), meshB);
  QCOMPARE(cad_->serializeRecordsToJson(), recordsBefore);
#endif
  QVERIFY(qAbs(project_->objectVolume(rIdxB) - volBBefore) < 1e-3f);
  const auto recBAfter = cad_->recordByCadId(cadIdB);
  QVERIFY(recBAfter.has_value());
  QCOMPARE(cad_->resolveObjectIndex(*recBAfter), rIdxB);

  resetSingleModel();
}

// 删除原件后同名替换必须拒绝绑定：resolveObjectIndex 只认登记时的
// stableId；cad_update_params 拒绝失效请求；序列化剔除死记录；
// restore/清空推进 projectEpoch 使在途异步结果可被丢弃。
void AppToolTests::cadDeletedOriginalRejectsSameNameRebind() {
  resetSingleModel();
  if (QTest::currentTestFailed())
    return;
  const int modelCountBefore = project_->modelCount();
  QVERIFY(modelCountBefore >= 1);
  const QString origName = project_->objectNames().value(0);
  QVERIFY(!origName.isEmpty());
  const quint64 origSid = project_->undoObjectId(0);
  QVERIFY(origSid != 0);

  // 直接登记一条针对当前对象的参数化记录（沙箱机制已在其他用例覆盖）。
  OWzx::CadBuildResult build;
  build.ok = true;
  build.engine = QStringLiteral("build123d");
  build.name = origName;
  build.stlPath = kStlPath;
  build.geometry.valid = true;
  build.geometry.watertight = true;
  build.geometry.fitsBed = true;
  const QString cadId = cad_->registerRecord(build, QStringLiteral("PARAMS = {}"),
                                             origSid, 0);
  QVERIFY(!cadId.isEmpty());
  QCOMPARE(cad_->resolveObjectIndex(*cad_->recordByCadId(cadId)), 0);

  const auto originalSidecar = cad_->serializeRecordsToJson();
  QVERIFY(!originalSidecar.isEmpty());
  // 删除原件，再导入同名替换（同 STL 自然同名，强制改名以保证语义）。
  QVERIFY(editor_->selectSourceObject(0));
  editor_->deleteSelectedObjects();
  QCOMPARE(project_->modelCount(), modelCountBefore - 1);
  QVERIFY(project_->addFilesToPlate(project_->currentPlateIndex(), {kStlPath}));
  const int replacementIdx = project_->modelCount() - 1;
  QVERIFY(project_->renameObject(replacementIdx, origName));

  // 拒绝绑定：记录不得认领替换对象。
  const auto rec = cad_->recordByCadId(cadId);
  QVERIFY(rec.has_value());
  QCOMPARE(cad_->resolveObjectIndex(*rec), -1);
  QVERIFY(!cad_->recordForObject(replacementIdx).has_value());
  QCOMPARE(cad_->parametricInfoForObject(replacementIdx).isEmpty(), true);

  // 工具层：info 如实报告不在场景中；update 拒绝失效请求。
  const OWzx::AppToolResult info = registry_->execute(
      QStringLiteral("cad_get_parametric_info"),
      QJsonObject{{QStringLiteral("cadId"), cadId}});
  QVERIFY(info.ok);
  QCOMPARE(info.data.value(QStringLiteral("presentInScene")).toBool(true), false);
  const OWzx::AppToolResult update = registry_->execute(
      QStringLiteral("cad_update_params"),
      QJsonObject{{QStringLiteral("cadId"), cadId},
                  {QStringLiteral("params"), QJsonObject{{QStringLiteral("w"), 30.0}}}});
  QVERIFY2(!update.ok, "cad_update_params must reject a deleted-object record");
  QVERIFY(update.error.contains(QStringLiteral("no longer present")));

  // 序列化剔除死记录：删除对象的记录绝不写入 3MF（杜绝错绑入档）。
  QVERIFY(cad_->serializeRecordsToJson().isEmpty());

  QVERIFY(project_->renameObject(replacementIdx, QStringLiteral("unrelated")));
  QSignalSpy unresolved(cad_.get(), &OWzx::CadParametricService::restoreIncomplete);
  QCOMPARE(cad_->restoreRecordsFromJson(originalSidecar), 0);
  QCOMPARE(unresolved.size(), 1);
  QCOMPARE(unresolved.first().first().toInt(), 1);
  QVERIFY(!cad_->recordForObject(replacementIdx).has_value());

  QVERIFY(project_->addPlate());
  const int target = project_->plateCount() - 1;
  const int key = project_->platePrintIndex(target);
  const QString pending = cad_->stageBuildResult(build, QStringLiteral("PARAMS = {}"), target);
  QVERIFY(project_->movePlate(target, 0));
  QCOMPARE(project_->plateIndexForPrintIndex(key), 0);
  QVERIFY(cad_->placeStagedBuild(pending, false));
  QCOMPARE(project_->plateObjectCount(0), 1);
  const QString removed = cad_->stageBuildResult(build, QStringLiteral("PARAMS = {}"), 0);
  QVERIFY(project_->deletePlate(0));
  QVERIFY(project_->addPlate());
  QCOMPARE(project_->plateCount(), target + 1);
  const int count = project_->modelCount();
  QVERIFY(!cad_->placeStagedBuild(removed, false));
  QCOMPARE(project_->modelCount(), count);
  QVERIFY(cad_->dismissStagedBuild(removed));

  // epoch 推进：restore（含空 JSON）与清空都使在途异步结果可被丢弃。
  const quint64 epochBefore = cad_->projectEpoch();
  QCOMPARE(cad_->restoreRecordsFromJson(QByteArrayLiteral("{}")), 0);
  QVERIFY(cad_->projectEpoch() > epochBefore);
  const quint64 epochMid = cad_->projectEpoch();
  const QString staged = cad_->stageBuildResult(build, QStringLiteral("PARAMS = {}"), 0);
  QVERIFY(!staged.isEmpty());
  editor_->clearWorkspace();
  QVERIFY(cad_->projectEpoch() > epochMid);
  QCOMPARE(cad_->stagedBuildCount(), 0);
  QVERIFY(!cad_->placeStagedBuild(staged, false));
  QCOMPARE(project_->modelCount(), 0);

  resetSingleModel();
}

// ── 打印失败照片排障 (photo troubleshoot) ─────────────────────────────────────
// Local fixtures only: a painted synthetic image stands in for a real photo,
// the transport is the injected RequestSender, and no request ever leaves the
// process (OWZX zero-real-network contract for AI tests).

namespace {

// Synthetic "failed print" fixture (deterministic pixels, no real photo).
QImage paintFixturePhoto() {
  QImage img(800, 600, QImage::Format_RGB32);
  img.fill(QColor(210, 200, 180));
  QPainter painter(&img);
  painter.setPen(QPen(QColor(60, 60, 60), 6));
  painter.drawRect(150, 200, 500, 300);
  painter.setBrush(QColor(180, 60, 40));
  painter.drawRect(300, 120, 200, 80);
  painter.setPen(QColor(30, 30, 30));
  painter.drawText(40, 50, QStringLiteral("fixture: first-layer failure"));
  painter.end();
  return img;
}

// Full non-streaming Anthropic-style reply whose single text block carries a
// JSON object built from `diag` (optionally wrapped in markdown fences).
QByteArray cannedAnthropicReply(const QJsonObject &diag, bool fenced) {
  QString text = QString::fromUtf8(QJsonDocument(diag).toJson(QJsonDocument::Compact));
  if (fenced)
    text = QStringLiteral("```json\n") + text + QStringLiteral("\n```\n以上即诊断结果。");
  QJsonArray content;
  QJsonObject textBlock;
  textBlock.insert(QStringLiteral("type"), QStringLiteral("text"));
  textBlock.insert(QStringLiteral("text"), text);
  content.append(textBlock);
  QJsonObject resp;
  resp.insert(QStringLiteral("role"), QStringLiteral("assistant"));
  resp.insert(QStringLiteral("content"), content);
  resp.insert(QStringLiteral("stop_reason"), QStringLiteral("end_turn"));
  return QJsonDocument(resp).toJson(QJsonDocument::Compact);
}

QJsonObject sampleDiagnosis(const QString &paramKey, const QString &suggested) {
  QJsonObject finding;
  finding.insert(QStringLiteral("title"), QStringLiteral("第一层未粘接"));
  finding.insert(QStringLiteral("detail"), QStringLiteral("照片底部边缘可见无附着痕迹与翘起"));
  finding.insert(QStringLiteral("severity"), QStringLiteral("warning"));
  QJsonObject more;
  more.insert(QStringLiteral("question"), QStringLiteral("请提供出问题一层的 G-code 片段"));
  more.insert(QStringLiteral("data_type"), QStringLiteral("gcode"));
  more.insert(QStringLiteral("why"), QStringLiteral("确认首层线宽与速度"));
  QJsonObject change;
  change.insert(QStringLiteral("key"), paramKey);
  change.insert(QStringLiteral("current"), QStringLiteral("2"));
  change.insert(QStringLiteral("suggested"), suggested);
  change.insert(QStringLiteral("reason"), QStringLiteral("增强底部强度"));
  QJsonObject diag;
  diag.insert(QStringLiteral("summary"), QStringLiteral("照片显示首层未粘接，需结合 G-code 确认根因"));
  diag.insert(QStringLiteral("confidence"), QStringLiteral("high"));
  diag.insert(QStringLiteral("image_findings"), QJsonArray{finding});
  diag.insert(QStringLiteral("needs_more_data"), QJsonArray{more});
  diag.insert(QStringLiteral("parameter_changes"), QJsonArray{change});
  diag.insert(QStringLiteral("limits"), QJsonArray{QStringLiteral("无法从照片确认喷嘴温度")});
  return diag;
}

// Two-change variant: one plausible key + one bogus key, for the atomic
// batch-refusal contract (a partially invalid selection writes NOTHING).
QJsonObject sampleDiagnosisMixed(const QString &goodKey, const QString &goodSuggested,
                                 const QString &badKey, const QString &badSuggested) {
  QJsonObject good;
  good.insert(QStringLiteral("key"), goodKey);
  good.insert(QStringLiteral("current"), QStringLiteral("2"));
  good.insert(QStringLiteral("suggested"), goodSuggested);
  good.insert(QStringLiteral("reason"), QStringLiteral("增强底部强度"));
  QJsonObject bad;
  bad.insert(QStringLiteral("key"), badKey);
  bad.insert(QStringLiteral("current"), QString());
  bad.insert(QStringLiteral("suggested"), badSuggested);
  bad.insert(QStringLiteral("reason"), QStringLiteral("臆测的参数"));
  QJsonObject diag;
  diag.insert(QStringLiteral("summary"), QStringLiteral("混合建议"));
  diag.insert(QStringLiteral("confidence"), QStringLiteral("low"));
  diag.insert(QStringLiteral("image_findings"), QJsonArray{});
  diag.insert(QStringLiteral("needs_more_data"), QJsonArray{});
  diag.insert(QStringLiteral("parameter_changes"), QJsonArray{good, bad});
  diag.insert(QStringLiteral("limits"), QJsonArray{});
  return diag;
}

// True when the transcript holds an id-matching card in the wanted state
// (kept comma-free so QTRY macros take the call as a single expression, with
// the standard wrapping parens at the call site).
bool photoCardStateIs(const AiViewModel &vm, const QString &kind,
                      const QString &idKey, const QString &id,
                      const QString &wantState,
                      const QString &extraKey = QString(),
                      const QString &extraWant = QString()) {
  for (const QVariant &m : vm.messages()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() != kind
        || entry.value(idKey).toString() != id
        || entry.value(QStringLiteral("state")).toString() != wantState)
      continue;
    if (!extraKey.isEmpty() && entry.value(extraKey).toString() != extraWant)
      continue;
    return true;
  }
  return false;
}

} // namespace

void AppToolTests::photoDiagnosisRequestContractAndStructuredResult() {
  OWzx::PhotoDiagnosisService svc;
  OWzx::PhotoDiagnosisService::Config cfg;
  cfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  cfg.apiKey = QStringLiteral("test-key");
  cfg.model = QStringLiteral("glm-5.3-flash");
  svc.configure(cfg);
  QCOMPARE(int(svc.capability()),
           int(OWzx::PhotoDiagnosisService::Capability::VisionReady));
  QCOMPARE(svc.endpointHost(), QStringLiteral("open.bigmodel.cn"));

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("fixture_failure.png"));
  QVERIFY(paintFixturePhoto().save(path, "PNG"));

  const QVariantMap prep = svc.preparePhoto(path);
  QVERIFY(prep.value(QStringLiteral("ok")).toBool());
  QCOMPARE(prep.value(QStringLiteral("sentWidthPx")).toInt(), 800); // no downscale <=1024
  QCOMPARE(prep.value(QStringLiteral("sentHeightPx")).toInt(), 600);
  QVERIFY(prep.value(QStringLiteral("payloadBytes")).toInt() > 0);
  QVERIFY(prep.value(QStringLiteral("previewUrl")).toString()
              .startsWith(QLatin1String("data:image/jpeg;base64,")));
  QVERIFY(svc.hasPreparedPhoto());

  QUrl capturedUrl;
  QByteArray capturedBody;
  QList<QPair<QByteArray, QByteArray>> capturedHeaders;
  QByteArray replyBody = cannedAnthropicReply(sampleDiagnosis(QStringLiteral("wall_loops"),
                                                              QStringLiteral("3")),
                                             /*fenced=*/false);
  svc.setRequestSenderForTest(
      [&](const QUrl &url,
          const QList<QPair<QByteArray, QByteArray>> &headers,
          const QByteArray &body,
          std::function<void(const QByteArray &)> onChunk,
          std::function<void(int, const QString &)> onFinished)
          -> std::function<void()> {
        capturedUrl = url;
        capturedHeaders = headers;
        capturedBody = body;
        onChunk(replyBody);
        onFinished(200, {});
        return {};
      });

  QSignalSpy started(&svc, &OWzx::PhotoDiagnosisService::diagnosisStarted);
  QSignalSpy finished(&svc, &OWzx::PhotoDiagnosisService::diagnosisFinished);
  QSignalSpy failed(&svc, &OWzx::PhotoDiagnosisService::diagnosisFailed);
  QVERIFY(svc.submitDiagnosis(QStringLiteral("首层没粘住")));
  QTRY_COMPARE(finished.size(), 1);
  QCOMPARE(started.size(), 1);
  QCOMPARE(failed.size(), 0);

  // Request contract: fixed endpoint, key headers, one user turn carrying
  // the JPEG image block + prompt, no agent tools, non-streaming.
  QVERIFY(capturedUrl.toString().endsWith(QLatin1String("/v1/messages")));
  bool sawApiKey = false;
  bool sawAnthropicVersion = false;
  for (const auto &kv : capturedHeaders) {
    if (kv.first == QByteArrayLiteral("x-api-key"))
      sawApiKey = kv.second == QByteArrayLiteral("test-key");
    if (kv.first == QByteArrayLiteral("anthropic-version"))
      sawAnthropicVersion = true;
  }
  QVERIFY(sawApiKey);
  QVERIFY(sawAnthropicVersion);
  const QJsonObject root = QJsonDocument::fromJson(capturedBody).object();
  QCOMPARE(root.value(QStringLiteral("model")).toString(), QStringLiteral("glm-5.3-flash"));
  QCOMPARE(root.value(QStringLiteral("stream")).toBool(), false);
  QVERIFY(root.value(QStringLiteral("tools")).isUndefined());
  QVERIFY(root.value(QStringLiteral("system")).toString()
              .contains(QLatin1String("needs_more_data")));
  const QJsonArray messages = root.value(QStringLiteral("messages")).toArray();
  QCOMPARE(messages.size(), 1);
  QCOMPARE(messages.at(0).toObject().value(QStringLiteral("role")).toString(),
           QStringLiteral("user"));
  const QJsonArray content = messages.at(0).toObject().value(QStringLiteral("content")).toArray();
  QCOMPARE(content.size(), 2);
  const QJsonObject image = content.at(0).toObject();
  QCOMPARE(image.value(QStringLiteral("type")).toString(), QStringLiteral("image"));
  const QJsonObject src = image.value(QStringLiteral("source")).toObject();
  QCOMPARE(src.value(QStringLiteral("media_type")).toString(), QStringLiteral("image/jpeg"));
  // The embedded base64 must decode to a real image (fixture bytes survive
  // prepare -> payload -> request unchanged).
  QImage decoded;
  QVERIFY(decoded.loadFromData(
      QByteArray::fromBase64(src.value(QStringLiteral("data")).toString().toUtf8()),
      "JPEG"));
  QCOMPARE(decoded.width(), 800);
  QCOMPARE(decoded.height(), 600);
  const QString prompt = content.at(1).toObject().value(QStringLiteral("text")).toString();
  QVERIFY(prompt.contains(QLatin1String("JSON")));
  QVERIFY(prompt.contains(QStringLiteral("首层没粘住")));

  const QVariantMap result = finished.takeFirst().at(0).toMap();
  QCOMPARE(result.value(QStringLiteral("structured")).toBool(), true);
  QCOMPARE(result.value(QStringLiteral("summary")).toString(),
           QStringLiteral("照片显示首层未粘接，需结合 G-code 确认根因"));
  QCOMPARE(result.value(QStringLiteral("confidence")).toString(), QStringLiteral("high"));
  QCOMPARE(result.value(QStringLiteral("model")).toString(), QStringLiteral("glm-5.3-flash"));
  const QVariantList findings = result.value(QStringLiteral("imageFindings")).toList();
  QCOMPARE(findings.size(), 1);
  QCOMPARE(findings.at(0).toMap().value(QStringLiteral("severity")).toString(),
           QStringLiteral("warning"));
  const QVariantList more = result.value(QStringLiteral("moreData")).toList();
  QCOMPARE(more.size(), 1);
  QCOMPARE(more.at(0).toMap().value(QStringLiteral("dataType")).toString(),
           QStringLiteral("gcode"));
  QCOMPARE(more.at(0).toMap().value(QStringLiteral("question")).toString(),
           QStringLiteral("请提供出问题一层的 G-code 片段"));
  const QVariantList changes = result.value(QStringLiteral("parameterChanges")).toList();
  QCOMPARE(changes.size(), 1);
  QCOMPARE(changes.at(0).toMap().value(QStringLiteral("key")).toString(),
           QStringLiteral("wall_loops"));
  QCOMPARE(changes.at(0).toMap().value(QStringLiteral("suggested")).toString(),
           QStringLiteral("3"));
  QCOMPARE(result.value(QStringLiteral("limits")).toList().size(), 1);
  QVERIFY(result.value(QStringLiteral("elapsedMs")).toLongLong() >= 0);

  // Markdown-fenced JSON still parses (the contract forbids fences, models
  // add them anyway).
  replyBody = cannedAnthropicReply(sampleDiagnosis(QStringLiteral("wall_loops"),
                                                   QStringLiteral("4")),
                                   /*fenced=*/true);
  QVERIFY(svc.submitDiagnosis(QString()));
  QTRY_COMPARE(finished.size(), 1);
  const QVariantMap fencedResult = finished.takeFirst().at(0).toMap();
  QCOMPARE(fencedResult.value(QStringLiteral("structured")).toBool(), true);
  QCOMPARE(fencedResult.value(QStringLiteral("parameterChanges")).toList()
               .at(0).toMap().value(QStringLiteral("suggested")).toString(),
           QStringLiteral("4"));

  // Plain prose without any JSON object degrades honestly to rawText.
  QJsonObject plainBlock;
  plainBlock.insert(QStringLiteral("type"), QStringLiteral("text"));
  plainBlock.insert(QStringLiteral("text"), QStringLiteral("这张照片看起来是翘边。"));
  QJsonObject plainResp;
  plainResp.insert(QStringLiteral("content"), QJsonArray{plainBlock});
  replyBody = QJsonDocument(plainResp).toJson(QJsonDocument::Compact);
  QVERIFY(svc.submitDiagnosis(QString()));
  QTRY_COMPARE(finished.size(), 1);
  const QVariantMap rawResult = finished.takeFirst().at(0).toMap();
  QCOMPARE(rawResult.value(QStringLiteral("structured")).toBool(), false);
  QVERIFY(rawResult.value(QStringLiteral("rawText")).toString()
              .contains(QStringLiteral("翘边")));
  QVERIFY(rawResult.value(QStringLiteral("imageFindings")).toList().isEmpty());
  QCOMPARE(failed.size(), 0);
}

void AppToolTests::photoDiagnosisCapabilityAndErrorPaths() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("fixture_failure.png"));
  QVERIFY(paintFixturePhoto().save(path, "PNG"));

  // CLI transports carry text only: refuse BEFORE any request, with an
  // honest capability failure the UI can act on.
  OWzx::PhotoDiagnosisService cliSvc;
  OWzx::PhotoDiagnosisService::Config cliCfg;
  cliCfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  cliCfg.apiKey = QStringLiteral("k");
  cliCfg.protocol = OWzx::aiProtocolFromString(QStringLiteral("codex-cli"));
  cliSvc.configure(cliCfg);
  QCOMPARE(int(cliSvc.capability()),
           int(OWzx::PhotoDiagnosisService::Capability::CliTextOnly));
  QVERIFY(!cliSvc.configured());
  QSignalSpy cliFailed(&cliSvc, &OWzx::PhotoDiagnosisService::diagnosisFailed);
  QVERIFY(!cliSvc.submitDiagnosis(QString()));
  QCOMPARE(cliFailed.size(), 1);
  QCOMPARE(cliFailed.takeFirst().at(0).toMap().value(QStringLiteral("kind")).toString(),
           QStringLiteral("capability"));

  // No key on a non-loopback host is NOT configured: nothing may leave.
  OWzx::PhotoDiagnosisService uncfg;
  OWzx::PhotoDiagnosisService::Config uncfgCfg;
  uncfgCfg.baseUrl = QStringLiteral("https://example.com/api/anthropic");
  uncfg.configure(uncfgCfg);
  QCOMPARE(int(uncfg.capability()),
           int(OWzx::PhotoDiagnosisService::Capability::NotConfigured));
  QSignalSpy uncfgFailed(&uncfg, &OWzx::PhotoDiagnosisService::diagnosisFailed);
  QVERIFY(!uncfg.submitDiagnosis(QString()));
  QCOMPARE(uncfgFailed.size(), 1);
  QCOMPARE(uncfgFailed.takeFirst().at(0).toMap().value(QStringLiteral("kind")).toString(),
           QStringLiteral("capability"));

  // 400 on an image request -> vision_rejected + session flag; the next
  // submit is refused locally without another request.
  OWzx::PhotoDiagnosisService svc;
  OWzx::PhotoDiagnosisService::Config cfg;
  cfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  cfg.apiKey = QStringLiteral("test-key");
  svc.configure(cfg);
  const QVariantMap prep = svc.preparePhoto(path);
  QVERIFY(prep.value(QStringLiteral("ok")).toBool());

  int senderCalls = 0;
  auto refusedSender =
      [&senderCalls](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
                     const QByteArray &,
                     std::function<void(const QByteArray &)> onChunk,
                     std::function<void(int, const QString &)> onFinished)
      -> std::function<void()> {
    ++senderCalls;
    onChunk(QByteArrayLiteral("{\"error\":{\"type\":\"invalid_request_error\","
                              "\"message\":\"image input not supported\"}}"));
    onFinished(400, {});
    return {};
  };
  svc.setRequestSenderForTest(refusedSender);
  QSignalSpy failed(&svc, &OWzx::PhotoDiagnosisService::diagnosisFailed);
  QVERIFY(svc.submitDiagnosis(QString()));
  QCOMPARE(failed.size(), 1);
  QVariantMap failure = failed.takeFirst().at(0).toMap();
  QCOMPARE(failure.value(QStringLiteral("kind")).toString(), QStringLiteral("vision_rejected"));
  QCOMPARE(failure.value(QStringLiteral("httpStatus")).toInt(), 400);
  QCOMPARE(failure.value(QStringLiteral("retryable")).toBool(), false);
  QVERIFY(failure.value(QStringLiteral("message")).toString()
              .contains(QLatin1String("HTTP 400")));
  QCOMPARE(int(svc.capability()),
           int(OWzx::PhotoDiagnosisService::Capability::VisionRejected));
  QVERIFY(!svc.submitDiagnosis(QString()));
  QCOMPARE(senderCalls, 1);
  QCOMPARE(failed.size(), 1);
  QCOMPARE(failed.takeFirst().at(0).toMap().value(QStringLiteral("kind")).toString(),
           QStringLiteral("capability"));
  // A backend reconfiguration is a new session: the flag clears.
  svc.configure(cfg);
  QCOMPARE(int(svc.capability()),
           int(OWzx::PhotoDiagnosisService::Capability::VisionReady));

  // Network failure is retryable.
  svc.setRequestSenderForTest(
      [&senderCalls](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
                     const QByteArray &,
                     std::function<void(const QByteArray &)>,
                     std::function<void(int, const QString &)> onFinished)
          -> std::function<void()> {
        ++senderCalls;
        onFinished(0, QStringLiteral("Connection refused"));
        return {};
      });
  QVERIFY(svc.submitDiagnosis(QString()));
  QCOMPARE(failed.size(), 1);
  failure = failed.takeFirst().at(0).toMap();
  QCOMPARE(failure.value(QStringLiteral("kind")).toString(), QStringLiteral("network"));
  QVERIFY(failure.value(QStringLiteral("message")).toString()
              .contains(QLatin1String("Connection refused")));
  QCOMPARE(failure.value(QStringLiteral("retryable")).toBool(), true);

  // 200 with no usable text -> invalid, retryable.
  svc.setRequestSenderForTest(
      [&senderCalls](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
                     const QByteArray &,
                     std::function<void(const QByteArray &)> onChunk,
                     std::function<void(int, const QString &)> onFinished)
          -> std::function<void()> {
        ++senderCalls;
        onChunk(QByteArrayLiteral("{\"content\":[],\"stop_reason\":\"end_turn\"}"));
        onFinished(200, {});
        return {};
      });
  QVERIFY(svc.submitDiagnosis(QString()));
  QCOMPARE(failed.size(), 1);
  failure = failed.takeFirst().at(0).toMap();
  QCOMPARE(failure.value(QStringLiteral("kind")).toString(), QStringLiteral("invalid"));
  QCOMPARE(failure.value(QStringLiteral("retryable")).toBool(), true);

  // Cancel: the in-flight request aborts; a late transport finish for the
  // stale token must not touch state again.
  std::function<void(int, const QString &)> pendingFinish;
  svc.setRequestSenderForTest(
      [&](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
          const QByteArray &,
          std::function<void(const QByteArray &)>,
          std::function<void(int, const QString &)> onFinished) -> std::function<void()> {
        pendingFinish = onFinished;
        return {};
      });
  QVERIFY(svc.submitDiagnosis(QString()));
  QVERIFY(svc.busy());
  QVERIFY(!svc.submitDiagnosis(QString())); // busy refusal, no extra signal
  QCOMPARE(failed.size(), 0);
  svc.cancelDiagnosis();
  QCOMPARE(failed.size(), 1);
  failure = failed.takeFirst().at(0).toMap();
  QCOMPARE(failure.value(QStringLiteral("kind")).toString(), QStringLiteral("cancelled"));
  QCOMPARE(failure.value(QStringLiteral("retryable")).toBool(), false);
  QVERIFY(!svc.busy());
  pendingFinish(200, {});
  QCOMPARE(failed.size(), 0); // stale finish ignored (cancelled consumed above)
  QCOMPARE(senderCalls, 3);
}

void AppToolTests::photoTroubleshootCardsConsentDoctorApply() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config runtimeCfg;
  runtimeCfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  runtimeCfg.apiKey = QStringLiteral("test-key");
  runtimeCfg.model = QStringLiteral("glm-5.3-flash");
  runtime.configure(runtimeCfg);
  QVERIFY(runtime.start());

  OWzx::PhotoDiagnosisService svc;
  OWzx::PhotoDiagnosisService::Config cfg;
  cfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  cfg.apiKey = QStringLiteral("test-key");
  cfg.model = QStringLiteral("glm-5.3-flash");
  svc.configure(cfg);

  AiViewModel vm(&runtime, &svc);
  vm.setEnabled(true);
  QVERIFY(vm.photoTroubleshootCapable());

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("fixture_failure.png"));
  QVERIFY(paintFixturePhoto().save(path, "PNG"));

  // A pending consent card is replaced, not stacked: preparing a second
  // photo withdraws the first (its payload was never submitted).
  const QVariantMap first = vm.preparePhotoDiagnosis(path);
  QVERIFY(first.value(QStringLiteral("ok")).toBool());
  const QVariantMap second = vm.preparePhotoDiagnosis(path);
  QVERIFY(second.value(QStringLiteral("ok")).toBool());
  QVERIFY(first.value(QStringLiteral("consentId")).toString()
              != second.value(QStringLiteral("consentId")).toString());
  QVariantList msgs = vm.messages();
  int pendingConsents = 0;
  int cancelledConsents = 0;
  QVariantMap pendingConsent;
  for (const QVariant &m : msgs) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() != QLatin1String("photo_consent"))
      continue;
    const QString state = entry.value(QStringLiteral("state")).toString();
    if (state == QLatin1String("pending")) {
      ++pendingConsents;
      pendingConsent = entry;
    } else if (state == QLatin1String("cancelled")) {
      ++cancelledConsents;
    }
  }
  QCOMPARE(pendingConsents, 1);
  QCOMPARE(cancelledConsents, 1);
  QCOMPARE(pendingConsent.value(QStringLiteral("targetHost")).toString(),
           QStringLiteral("open.bigmodel.cn"));
  QVERIFY(pendingConsent.value(QStringLiteral("payloadBytes")).toInt() > 0);
  QVERIFY(pendingConsent.value(QStringLiteral("previewUrl")).toString()
              .startsWith(QLatin1String("data:image/jpeg;base64,")));

  // Structured reply proposing one parameter change (wall_loops 2 -> 3).
  // The doctor card grounds every row in the LIVE config at card-open time
  // and re-validates at apply, so the reviewed value must be set BEFORE the
  // diagnosis lands (a moved value refuses the batch — asserted below).
  const OWzx::AppToolResult baselineWrite = registry_->execute(
      QStringLiteral("set_config_value"),
      QJsonObject{{QStringLiteral("key"), QStringLiteral("wall_loops")},
                  {QStringLiteral("value"), 2}});
  QVERIFY(baselineWrite.ok);
  QByteArray replyBody =
      cannedAnthropicReply(sampleDiagnosis(QStringLiteral("wall_loops"), QStringLiteral("3")),
                           /*fenced=*/false);
  svc.setRequestSenderForTest(
      [&replyBody](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
                   const QByteArray &,
                   std::function<void(const QByteArray &)> onChunk,
                   std::function<void(int, const QString &)> onFinished)
          -> std::function<void()> {
        onChunk(replyBody);
        onFinished(200, {});
        return {};
      });

  const QString consentId = pendingConsent.value(QStringLiteral("consentId")).toString();
  QVERIFY(vm.confirmPhotoDiagnosis(consentId, QStringLiteral("首层翘边")));
  msgs = vm.messages();
  QVariantMap consentRow;
  QVariantMap diagRow;
  for (const QVariant &m : msgs) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("photo_consent")
        && entry.value(QStringLiteral("consentId")).toString() == consentId)
      consentRow = entry;
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("photo_diagnosis"))
      diagRow = entry;
  }
  QCOMPARE(consentRow.value(QStringLiteral("state")).toString(), QStringLiteral("submitted"));
  // The injected sender completes synchronously, so by the time confirm
  // returns the diagnosis row has already settled to "done" (the async
  // real-transport path lands on the same row via the same signal).
  QCOMPARE(diagRow.value(QStringLiteral("state")).toString(), QStringLiteral("done"));
  const QString diagId = diagRow.value(QStringLiteral("diagId")).toString();
  QVERIFY(!diagId.isEmpty());

  QString doneDiagId;
  QVariantMap doneResult;
  QString doctorId;
  QVariantMap doctorRow;
  for (const QVariant &m : vm.messages()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("photo_diagnosis")
        && entry.value(QStringLiteral("diagId")).toString() == diagId
        && entry.value(QStringLiteral("state")).toString() == QLatin1String("done")) {
      doneDiagId = entry.value(QStringLiteral("diagId")).toString();
      doneResult = entry.value(QStringLiteral("result")).toMap();
    }
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("slice_doctor")) {
      doctorId = entry.value(QStringLiteral("doctorId")).toString();
      doctorRow = entry;
    }
  }
  QCOMPARE(doneDiagId, diagId);
  QCOMPARE(doneResult.value(QStringLiteral("structured")).toBool(), true);
  QVERIFY(!doctorId.isEmpty());
  QCOMPARE(doctorRow.value(QStringLiteral("state")).toString(), QStringLiteral("pending"));
  const QVariantList doctorChanges = doctorRow.value(QStringLiteral("changes")).toList();
  QCOMPARE(doctorChanges.size(), 1);
  QCOMPARE(doctorChanges.at(0).toMap().value(QStringLiteral("key")).toString(),
           QStringLiteral("wall_loops"));
  QCOMPARE(doctorChanges.at(0).toMap().value(QStringLiteral("checked")).toBool(), true);

  // The card grounds the row in the live config (the authoritative current
  // value is read from the pipeline, not trusted from the model reply).
  for (const QVariant &m : vm.messages()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("slice_doctor")
        && entry.value(QStringLiteral("doctorId")).toString() == doctorId) {
      const QVariantMap row = entry.value(QStringLiteral("changes")).toList().at(0).toMap();
      QCOMPARE(row.value(QStringLiteral("tier")).toString(), QStringLiteral("print"));
      QCOMPARE(row.value(QStringLiteral("current")).toString(), QStringLiteral("2"));
      QCOMPARE(row.value(QStringLiteral("baseline")).toString(), QStringLiteral("2"));
    }
  }

  // Checkbox state patches the model row and survives the round trip.
  vm.setDoctorChangeChecked(doctorId, 0, false);
  for (const QVariant &m : vm.messages()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("slice_doctor")
        && entry.value(QStringLiteral("doctorId")).toString() == doctorId) {
      QCOMPARE(entry.value(QStringLiteral("changes")).toList()
                   .at(0).toMap().value(QStringLiteral("checked")).toBool(),
               false);
    }
  }
  vm.setDoctorChangeChecked(doctorId, 0, true);

  // Apply = ONE atomic transaction (re-validate -> plan -> all-or-nothing
  // commit through the settings-UI preset pipeline).
  QVERIFY(vm.applyDoctorChanges(doctorId, QVariantList{0}));
  for (const QVariant &m : vm.messages()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("slice_doctor")
        && entry.value(QStringLiteral("doctorId")).toString() == doctorId) {
      QCOMPARE(entry.value(QStringLiteral("state")).toString(), QStringLiteral("applied"));
      const QVariantMap appliedChange =
          entry.value(QStringLiteral("changes")).toList().at(0).toMap();
      QCOMPARE(appliedChange.value(QStringLiteral("applied")).toBool(), true);
      QVERIFY(appliedChange.value(QStringLiteral("resultText")).toString()
                  .contains(QLatin1String("3")));
    }
  }
  // The write went through the real config pipeline (currentValue may be a
  // string or a number; normalize like configListAndSetValueRoundTrip).
  // The filter matches label substrings and vector options serialize
  // currentValue as an array: take the row whose KEY is exactly the option
  // and read its first element for per-extruder vectors.
  const auto readConfigValue = [this](const QString &key) -> QString {
    const OWzx::AppToolResult r = registry_->execute(
        QStringLiteral("list_config_keys"),
        QJsonObject{{QStringLiteral("filter"), key}});
    if (!r.ok)
      return {};
    for (const auto &k : r.data.value(QStringLiteral("keys")).toArray()) {
      const QJsonObject row = k.toObject();
      if (row.value(QStringLiteral("key")).toString() != key)
        continue;
      const QJsonValue value = row.value(QStringLiteral("currentValue"));
      if (value.isArray()) {
        const QJsonArray items = value.toArray();
        if (items.isEmpty())
          return {};
        const QJsonValue first = items.at(0);
        return first.isDouble() ? QString::number(first.toDouble())
                                : first.toString();
      }
      if (value.isDouble())
        return QString::number(value.toDouble());
      return value.toString();
    }
    return {};
  };
  QCOMPARE(readConfigValue(QStringLiteral("wall_loops")), QStringLiteral("3"));
  // A resolved card is closed: applying again is refused, not double-applied.
  QVERIFY(!vm.applyDoctorChanges(doctorId, QVariantList{0}));

  // 单步撤销: one call restores every key of the batch and re-opens the
  // card (fresh baselines), so the same proposal can be re-applied.
  QVERIFY(vm.undoDoctorChanges(doctorId));
  QCOMPARE(readConfigValue(QStringLiteral("wall_loops")), QStringLiteral("2"));
  for (const QVariant &m : vm.messages()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("slice_doctor")
        && entry.value(QStringLiteral("doctorId")).toString() == doctorId) {
      QCOMPARE(entry.value(QStringLiteral("state")).toString(), QStringLiteral("pending"));
      const QVariantMap row = entry.value(QStringLiteral("changes")).toList().at(0).toMap();
      QCOMPARE(row.value(QStringLiteral("applied")).toBool(), false);
      QCOMPARE(row.value(QStringLiteral("baseline")).toString(), QStringLiteral("2"));
    }
  }
  QVERIFY(vm.applyDoctorChanges(doctorId, QVariantList{0}));
  QCOMPARE(readConfigValue(QStringLiteral("wall_loops")), QStringLiteral("3"));
  QVERIFY(vm.undoDoctorChanges(doctorId));
  QCOMPARE(readConfigValue(QStringLiteral("wall_loops")), QStringLiteral("2"));

  // 卡片过期: a value that moved AFTER the card opened refuses the WHOLE
  // batch — nothing is written, the card stays pending with the stale
  // reason on the row.
  registry_->execute(QStringLiteral("set_config_value"),
                     QJsonObject{{QStringLiteral("key"), QStringLiteral("wall_loops")},
                                 {QStringLiteral("value"), 4}});
  QVERIFY(!vm.applyDoctorChanges(doctorId, QVariantList{0}));
  QCOMPARE(readConfigValue(QStringLiteral("wall_loops")), QStringLiteral("4"));
  for (const QVariant &m : vm.messages()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("slice_doctor")
        && entry.value(QStringLiteral("doctorId")).toString() == doctorId) {
      QCOMPARE(entry.value(QStringLiteral("state")).toString(), QStringLiteral("pending"));
      const QVariantMap row = entry.value(QStringLiteral("changes")).toList().at(0).toMap();
      QVERIFY(row.value(QStringLiteral("resultText")).toString()
                  .contains(QLatin1String("4")));
      // Structured, locale-free outcome; the human text carries the live
      // value (asserted above) and is matched with a real UTF-8 literal.
      QCOMPARE(row.value(QStringLiteral("errorKind")).toString(),
               QStringLiteral("stale_baseline"));
      QVERIFY(row.value(QStringLiteral("resultText")).toString()
                  .contains(QStringLiteral("过期")));
    }
  }
  // Once the live value matches the card's baseline again, the batch applies.
  registry_->execute(QStringLiteral("set_config_value"),
                     QJsonObject{{QStringLiteral("key"), QStringLiteral("wall_loops")},
                                 {QStringLiteral("value"), 2}});
  QVERIFY(vm.applyDoctorChanges(doctorId, QVariantList{0}));
  QCOMPARE(readConfigValue(QStringLiteral("wall_loops")), QStringLiteral("3"));
  QVERIFY(vm.undoDoctorChanges(doctorId));
  QCOMPARE(readConfigValue(QStringLiteral("wall_loops")), QStringLiteral("2"));

  // Dismissal never touches settings.
  replyBody = cannedAnthropicReply(
      sampleDiagnosis(QStringLiteral("sparse_infill_density"), QStringLiteral("20%")),
      /*fenced=*/false);
  const QVariantMap third = vm.preparePhotoDiagnosis(path);
  QVERIFY(third.value(QStringLiteral("ok")).toBool());
  QVERIFY(vm.confirmPhotoDiagnosis(
      third.value(QStringLiteral("consentId")).toString(), QString()));
  QString doctorId2;
  const auto pendingDoctorIdExcluding = [&vm](const QString &exclude) -> QString {
    QString id;
    for (const QVariant &m : vm.messages()) {
      const QVariantMap entry = m.toMap();
      if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("slice_doctor")
          && entry.value(QStringLiteral("state")).toString() == QLatin1String("pending")
          && entry.value(QStringLiteral("doctorId")).toString() != exclude)
        id = entry.value(QStringLiteral("doctorId")).toString();
    }
    return id;
  };
  // The wall_loops card stays pending through its undo round-trips, so the
  // wait must target a NEWLY opened card, not "any pending card".
  const bool doctor2Appeared = QTest::qWaitFor(
      [&]() { return !pendingDoctorIdExcluding(doctorId).isEmpty(); }, 5000);
  QVERIFY2(doctor2Appeared,
           qPrintable(QStringLiteral("new pending doctor card did not appear; doctorId=%1, last=%2")
                          .arg(doctorId,
                               pendingDoctorIdExcluding(QStringLiteral("#none#")))));
  doctorId2 = pendingDoctorIdExcluding(doctorId);
  const QString infillValueBefore =
      readConfigValue(QStringLiteral("sparse_infill_density"));
  QVERIFY(!infillValueBefore.isEmpty());
  vm.dismissDoctorChanges(doctorId2);
  for (const QVariant &m : vm.messages()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("slice_doctor")
        && entry.value(QStringLiteral("doctorId")).toString() == doctorId2) {
      QCOMPARE(entry.value(QStringLiteral("state")).toString(), QStringLiteral("dismissed"));
    }
  }
  QCOMPARE(readConfigValue(QStringLiteral("sparse_infill_density")), infillValueBefore);

  // 部分无效输入: a selection mixing a valid and an unknown key refuses as
  // ONE batch — the valid row is NOT written and carries the batch reason.
  replyBody =
      cannedAnthropicReply(sampleDiagnosisMixed(QStringLiteral("wall_loops"),
                                                QStringLiteral("3"),
                                                QStringLiteral("not_a_real_option"),
                                                QStringLiteral("42")),
                           /*fenced=*/false);
  const QVariantMap mixed = vm.preparePhotoDiagnosis(path);
  QVERIFY(mixed.value(QStringLiteral("ok")).toBool());
  QVERIFY(vm.confirmPhotoDiagnosis(
      mixed.value(QStringLiteral("consentId")).toString(), QString()));
  QVERIFY2(QTest::qWaitFor(
               [&]() { return !pendingDoctorIdExcluding(doctorId).isEmpty(); },
               5000),
           "new pending mixed doctor card did not appear");
  const QString doctorIdMixed = pendingDoctorIdExcluding(doctorId);
  QVERIFY(!vm.applyDoctorChanges(doctorIdMixed, QVariantList{0, 1}));
  QCOMPARE(readConfigValue(QStringLiteral("wall_loops")), QStringLiteral("2"));
  for (const QVariant &m : vm.messages()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("slice_doctor")
        && entry.value(QStringLiteral("doctorId")).toString() == doctorIdMixed) {
      QCOMPARE(entry.value(QStringLiteral("state")).toString(), QStringLiteral("pending"));
      const QVariantList mixedChanges = entry.value(QStringLiteral("changes")).toList();
      QCOMPARE(mixedChanges.at(0).toMap().value(QStringLiteral("errorKind"))
                   .toString(), QStringLiteral("batch_refused"));
      QCOMPARE(mixedChanges.at(0).toMap().value(QStringLiteral("applied")).toBool(),
               false);
      QCOMPARE(mixedChanges.at(1).toMap().value(QStringLiteral("errorKind"))
                   .toString(), QStringLiteral("unknown_key"));
    }
  }
  vm.dismissDoctorChanges(doctorIdMixed);

  // Cancel path: a never-finishing request aborts to a cancelled card.
  svc.setRequestSenderForTest(
      [](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
         const QByteArray &,
         std::function<void(const QByteArray &)>,
         std::function<void(int, const QString &)>) -> std::function<void()> {
        return {};
      });
  const QVariantMap fourth = vm.preparePhotoDiagnosis(path);
  QVERIFY(fourth.value(QStringLiteral("ok")).toBool());
  QVERIFY(vm.confirmPhotoDiagnosis(
      fourth.value(QStringLiteral("consentId")).toString(), QString()));
  QString cancelDiagId;
  for (const QVariant &m : vm.messages()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("photo_diagnosis")
        && entry.value(QStringLiteral("state")).toString() == QLatin1String("analyzing"))
      cancelDiagId = entry.value(QStringLiteral("diagId")).toString();
  }
  QVERIFY(!cancelDiagId.isEmpty());
  vm.cancelPhotoDiagnosis(cancelDiagId);
  QTRY_VERIFY_WITH_TIMEOUT((photoCardStateIs(vm, QStringLiteral("photo_diagnosis"),
                                             QStringLiteral("diagId"), cancelDiagId,
                                             QStringLiteral("cancelled"))), 5000);

  // Vision rejection surfaces through the card AND drops the entry gate.
  svc.setRequestSenderForTest(
      [](const QUrl &, const QList<QPair<QByteArray, QByteArray>> &,
         const QByteArray &,
         std::function<void(const QByteArray &)> onChunk,
         std::function<void(int, const QString &)> onFinished) -> std::function<void()> {
        onChunk(QByteArrayLiteral("{\"error\":{\"message\":\"vision unsupported\"}}"));
        onFinished(422, {});
        return {};
      });
  svc.configure(cfg); // fresh session so the request goes out
  const QVariantMap fifth = vm.preparePhotoDiagnosis(path);
  QVERIFY(fifth.value(QStringLiteral("ok")).toBool());
  QVERIFY(vm.confirmPhotoDiagnosis(
      fifth.value(QStringLiteral("consentId")).toString(), QString()));
  // The injected 422 settles INLINE during confirm, so no "analyzing" state
  // survives: identify the diagnosis card this confirm created (newest
  // photo_diagnosis row) and assert its settled state directly.
  QString rejectedDiagId;
  for (const QVariant &m : vm.messages()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("photo_diagnosis"))
      rejectedDiagId = entry.value(QStringLiteral("diagId")).toString();
  }
  QVERIFY(!rejectedDiagId.isEmpty());
  QVERIFY(photoCardStateIs(vm, QStringLiteral("photo_diagnosis"),
                           QStringLiteral("diagId"), rejectedDiagId,
                           QStringLiteral("failed"),
                           QStringLiteral("errorKind"),
                           QStringLiteral("vision_rejected")));
  QVERIFY(!vm.photoTroubleshootCapable());
}

void AppToolTests::aiConversationLifecycleContract() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  cfg.apiKey = QStringLiteral("test-key");
  cfg.model = QStringLiteral("glm-test");
  runtime.configure(cfg);
  QVERIFY(runtime.start());
  AiViewModel vm(&runtime);
  vm.setEnabled(true);
  // runtimeReady fired inside start() before the view model existed; a
  // manual replay proves the append path works while the conversation is
  // open.
  QVERIFY(vm.messages().isEmpty());
  emit runtime.runtimeReady(QStringLiteral("contract-probe"));
  QCOMPARE(vm.messages().size(), 1);

  // 关闭 AI 即关闭并清除对话。
  vm.setEnabled(false);
  QVERIFY(vm.messages().isEmpty());

  // 迟到的助手回调不得污染：banner/assistant delta/error after the close.
  emit runtime.runtimeReady(QStringLiteral("late"));
  emit runtime.assistantDelta(QStringLiteral("迟到"));
  emit runtime.chatError(QStringLiteral("迟到的错误"));
  emit runtime.turnFinished(true, 1, QString());
  QCOMPARE(vm.messages().size(), 0);
  // Re-opening the conversation accepts rows again (fresh session).
  vm.setEnabled(true);
  emit runtime.runtimeReady(QStringLiteral("reopen"));
  QCOMPARE(vm.messages().size(), 1);
}

void AppToolTests::sliceDoctorControllerPreflightCard() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config runtimeCfg;
  runtimeCfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  runtimeCfg.apiKey = QStringLiteral("test-key");
  runtimeCfg.model = QStringLiteral("glm-5.3-flash");
  runtime.configure(runtimeCfg);
  QVERIFY(runtime.start());

  // Null photo service: the view model now owns one (production wiring).
  // 切片医生报告走独立存储（职责拆分）：与 AI 会话生命周期无关。
  AiViewModel vm(&runtime);

  // The filter matches label substrings and vector options serialize
  // currentValue as an array: take the row whose KEY is exactly the option
  // and read its first element for per-extruder vectors.
  const auto readConfigValue = [this](const QString &key) -> QString {
    const OWzx::AppToolResult r = registry_->execute(
        QStringLiteral("list_config_keys"),
        QJsonObject{{QStringLiteral("filter"), key}});
    if (!r.ok)
      return {};
    for (const auto &k : r.data.value(QStringLiteral("keys")).toArray()) {
      const QJsonObject row = k.toObject();
      if (row.value(QStringLiteral("key")).toString() != key)
        continue;
      const QJsonValue value = row.value(QStringLiteral("currentValue"));
      if (value.isArray()) {
        const QJsonArray items = value.toArray();
        if (items.isEmpty())
          return {};
        const QJsonValue first = items.at(0);
        return first.isDouble() ? QString::number(first.toDouble())
                                : first.toString();
      }
      if (value.isDouble())
        return QString::number(value.toDouble());
      return value.toString();
    }
    return {};
  };

  // Deterministic blocking pre-slice finding: layer height just above the
  // configured nozzle (upstream Print::validate hard rule, mirrored by the
  // config.layer_height_exceeds_nozzle finding).
  const double nozzle = readConfigValue(QStringLiteral("nozzle_diameter")).toDouble();
  QVERIFY(nozzle > 0.0);
  const QString originalLayer = readConfigValue(QStringLiteral("layer_height"));
  QVERIFY(!originalLayer.isEmpty());
  const QString excessiveLayer = QString::number(nozzle + 0.02, 'f', 2);
  QVERIFY(registry_->execute(
      QStringLiteral("set_config_value"),
      QJsonObject{{QStringLiteral("key"), QStringLiteral("layer_height")},
                  {QStringLiteral("value"), excessiveLayer}}).ok);

  // Function-scoped parent: the controller must die with the test — a
  // test-object parent would keep it connected to the shared SliceService
  // across tests, firing into dead stack view models.
  QObject controllerScope;
  auto *controller = OWzx::SliceDoctorController::attach(
      slice_.get(), project_.get(), config_.get(), &vm, &controllerScope);
  QVERIFY(controller);
  QSignalSpy published(controller, &OWzx::SliceDoctorController::reportPublished);

  // Manual entry (独立入口): the pre-slice check runs off the GUI thread and
  // publishes the offline report card — no photo, no AI request, no slice.
  QVERIFY(controller->runPreflightNow(project_->currentPlateIndex()));
  QTRY_VERIFY_WITH_TIMEOUT(published.count() > 0, 10000);
  QVariantMap card;
  for (const QVariant &m : vm.sliceDoctorReports()->property("reports").toList()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("slice_report"))
      card = entry;
  }
  QCOMPARE(card.value(QStringLiteral("kind")).toString(), QStringLiteral("slice_report"));
  QVERIFY(!card.value(QStringLiteral("reportId")).toString().isEmpty());
  const QVariantMap before = card.value(QStringLiteral("before")).toMap();
  QCOMPARE(before.value(QStringLiteral("available")).toBool(), true);
  QCOMPARE(before.value(QStringLiteral("hasBlocking")).toBool(), true);
  bool hasLayerFinding = false;
  const QVariantList findings = before.value(QStringLiteral("findings")).toList();
  for (const QVariant &f : findings) {
    if (f.toMap().value(QStringLiteral("id")).toString()
        == QLatin1String("config.layer_height_exceeds_nozzle"))
      hasLayerFinding = true;
  }
  QVERIFY2(hasLayerFinding,
           "the live-config error must surface as a pre-slice finding");
  // The audit section stays honestly absent: no slice result ever existed.
  const QVariantMap after = card.value(QStringLiteral("after")).toMap();
  QCOMPARE(after.value(QStringLiteral("available")).toBool(), false);
  // The explicit-Analyze seed summarizes the executed check.
  QVERIFY(card.value(QStringLiteral("aiPromptSeed")).toString()
              .contains(QStringLiteral("切前体检")));
  QVERIFY(card.value(QStringLiteral("aiPromptSeed")).toString()
              .contains(QLatin1String("layer_height_exceeds_nozzle")));

  // Out-of-range plates are refused instead of fabricating empty reports.
  QVERIFY(!controller->runPreflightNow(999));

  // Fix the config: a fresh manual run re-evaluates and publishes a clean
  // report (cards are immutable snapshots; staleness is per-card).
  QVERIFY(registry_->execute(
      QStringLiteral("set_config_value"),
      QJsonObject{{QStringLiteral("key"), QStringLiteral("layer_height")},
                  {QStringLiteral("value"), originalLayer}}).ok);
  QVERIFY(controller->runPreflightNow(project_->currentPlateIndex()));
  QTRY_VERIFY_WITH_TIMEOUT(published.count() > 1, 10000);
  QVariantMap secondCard;
  int sliceReportCount = 0;
  for (const QVariant &m : vm.sliceDoctorReports()->property("reports").toList()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("slice_report")) {
      secondCard = entry;
      ++sliceReportCount;
    }
  }
  QCOMPARE(sliceReportCount, 2);
  QCOMPARE(secondCard.value(QStringLiteral("before")).toMap()
               .value(QStringLiteral("hasBlocking")).toBool(), false);
  QVERIFY(!secondCard.value(QStringLiteral("reportId")).toString()
              .isEmpty());
  QVERIFY(secondCard.value(QStringLiteral("reportId")).toString()
              != card.value(QStringLiteral("reportId")).toString());

  // Opt-in stage measurement with its own project, independent of the fixture.
  const QString model = qEnvironmentVariable("OWZX_DOCTOR_BENCH_STL");
  if (!model.isEmpty()) {
    ProjectService benchProject;
    SliceService benchSlice(&benchProject);
    QObject scope;
    auto *bench = OWzx::SliceDoctorController::attach(
        &benchSlice, &benchProject, config_.get(), &vm, &scope);
    QVERIFY(bench);
    QSignalSpy loaded(&benchProject, &ProjectService::loadFinished);
    QVERIFY(benchProject.loadFile(model));
    QTRY_VERIFY_WITH_TIMEOUT(!loaded.isEmpty(), 60000);
    QCOMPARE(benchProject.modelCount(), 1);
    QSignalSpy ready(bench, &OWzx::SliceDoctorController::reportPublished);
    QElapsedTimer clock;
    QTimer pulse;
    pulse.setTimerType(Qt::PreciseTimer);
    qint64 last = 0, longest = 0;
    const auto tick = [&] {
      const auto now = clock.nsecsElapsed();
      longest = qMax(longest, now - last);
      last = now;
    };
    connect(&pulse, &QTimer::timeout, &pulse, tick);
    clock.start();
    pulse.start(5);
    QVERIFY(bench->runPreflightNow(benchProject.currentPlateIndex()));
    const qint64 dispatch = clock.nsecsElapsed();
    QVERIFY(ready.wait(120000));
    tick();
    pulse.stop();
    qInfo() << "doctor benchmark" << QFileInfo(model).fileName()
            << "dispatch_ms" << dispatch / 1e6 << "max_pulse_gap_ms" << longest / 1e6
            << "report_ms" << last / 1e6;
  }
}

// ── 切片医生竞态与状态修复：真实切片→审计→正确盘号/resultId ────────────────
void AppToolTests::sliceDoctorAuditOnRealSlice() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config runtimeCfg;
  runtimeCfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  runtimeCfg.apiKey = QStringLiteral("test-key");
  runtimeCfg.model = QStringLiteral("glm-5.3-flash");
  runtime.configure(runtimeCfg);
  QVERIFY(runtime.start());
  // 切片医生报告走独立存储（职责拆分）：与 AI 会话生命周期无关。
  AiViewModel vm(&runtime);

  // Function-scoped parent: the controller must die with the test — a
  // test-object parent would keep it connected to the shared SliceService
  // across tests, firing into dead stack view models.
  QObject controllerScope;
  auto *controller = OWzx::SliceDoctorController::attach(
      slice_.get(), project_.get(), config_.get(), &vm, &controllerScope);
  QVERIFY(controller);
  QSignalSpy published(controller, &OWzx::SliceDoctorController::reportPublished);

  // Real slice of the fixture model: the audit runs on the produced G-code.
  QSignalSpy completed(slice_.get(), &SliceService::plateSliceCompleted);
  slice_->startSlicePlate(project_->currentPlateIndex());
  QTRY_VERIFY_WITH_TIMEOUT(completed.count() > 0, 120000);
  const int plate = project_->currentPlateIndex();
  const quint64 resultId = slice_->plateResultId(plate);
  QVERIFY(resultId != 0);
  const QString outputPath = slice_->plateOutputPath(plate);
  QVERIFY(!outputPath.isEmpty());

  // Exactly one combined card: the preflight and the audit may complete in
  // either order — the first finisher holds until both exist.
  QTRY_VERIFY_WITH_TIMEOUT(published.count() >= 1, 30000);
  QCOMPARE(published.count(), 1);
  QCOMPARE(published.at(0).at(0).toInt(), plate);
  QVariantMap card;
  int reportCards = 0;
  for (const QVariant &m : vm.sliceDoctorReports()->property("reports").toList()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("slice_report")) {
      card = entry;
      ++reportCards;
    }
  }
  QCOMPARE(reportCards, 1);
  QCOMPARE(card.value(QStringLiteral("plateIndex")).toInt(), plate);
  const QVariantMap before = card.value(QStringLiteral("before")).toMap();
  QCOMPARE(before.value(QStringLiteral("available")).toBool(), true);
  const QVariantMap after = card.value(QStringLiteral("after")).toMap();
  QCOMPARE(after.value(QStringLiteral("available")).toBool(), true);
  // The audited section is keyed to THIS result and THIS file.
  QCOMPARE(after.value(QStringLiteral("resultId")).toString(),
           QString::number(resultId));
  QCOMPARE(after.value(QStringLiteral("gcodePath")).toString(), outputPath);
  QVERIFY(after.value(QStringLiteral("layerCount")).toInt() > 0);
  QCOMPARE(after.value(QStringLiteral("stale")).toBool(), false);
}

// ── 同盘重切竞态：在途审计被新 resultId 取代（注入式确定性断言） ────────────
void AppToolTests::sliceDoctorReSliceSupersedesInFlightAudit() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config runtimeCfg;
  runtimeCfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  runtimeCfg.apiKey = QStringLiteral("test-key");
  runtimeCfg.model = QStringLiteral("glm-5.3-flash");
  runtime.configure(runtimeCfg);
  QVERIFY(runtime.start());
  // 切片医生报告走独立存储（职责拆分）：与 AI 会话生命周期无关。
  AiViewModel vm(&runtime);

  // Function-scoped parent: the controller must die with the test — a
  // test-object parent would keep it connected to the shared SliceService
  // across tests, firing into dead stack view models.
  QObject controllerScope;
  auto *controller = OWzx::SliceDoctorController::attach(
      slice_.get(), project_.get(), config_.get(), &vm, &controllerScope);
  QVERIFY(controller);
  QSignalSpy published(controller, &OWzx::SliceDoctorController::reportPublished);

  // Gate the audit worker: call N blocks on gate N and returns a report
  // whose layer count identifies the call (42 / 43). Bounded acquire keeps
  // a failed test from hanging the pool at exit.
  QMutex gateMutex;
  int auditCalls = 0;
  // Heap-anchored gates: the worker outlives the test function when an
  // assert fails early, so the semaphores must not live on the stack; the
  // guard below releases them on EVERY exit path.
  auto gate1 = std::make_shared<QSemaphore>();
  auto gate2 = std::make_shared<QSemaphore>();
  struct GateReleaser {
    QList<std::shared_ptr<QSemaphore>> gates;
    ~GateReleaser() {
      for (const auto &g : gates)
        g->release();
    }
  } gateReleaser{{gate1, gate2}};
  controller->setAuditFunctionForTest(
      [&](const QString &, const OWzx::Doctor::AuditOptions &)
          -> OWzx::Doctor::FileAuditResult {
        QMutexLocker lock(&gateMutex);
        const int call = ++auditCalls;
        lock.unlock();
        const std::shared_ptr<QSemaphore> gate = call == 1 ? gate1 : gate2;
        if (!gate->tryAcquire(1, 60000))
          return {};
        OWzx::Doctor::FileAuditResult result;
        result.ok = true;
        // The audited layer count is derived from real layer markers, so
        // the fixture emits one marker block per layer (42 vs 43).
        QString gcode;
        const int layers = call == 1 ? 42 : 43;
        for (int i = 0; i < layers; ++i)
            gcode += QStringLiteral(";LAYER_CHANGE\n;Z:%1\nG1 X1 Y1 E1\n")
                         .arg(i * 0.2);
        result.report = OWzx::Doctor::GCodeProcessAudit::auditGcodeText(gcode);
        return result;
      });

  const int plate = project_->currentPlateIndex();
  QSignalSpy completed(slice_.get(), &SliceService::plateSliceCompleted);
  slice_->startSlicePlate(plate);
  QTRY_VERIFY_WITH_TIMEOUT(completed.count() > 0, 120000);
  const quint64 firstResultId = slice_->plateResultId(plate);
  QVERIFY(firstResultId != 0);
  // Audit #1 is dispatched and now gated inside the worker.
  QTRY_VERIFY_WITH_TIMEOUT(
      ([&]() { QMutexLocker lock(&gateMutex); return auditCalls == 1; })(),
      30000);
  QVERIFY(published.count() == 0); // gated audit: nothing published yet

  // Re-slice the SAME plate while audit #1 is still in flight: the new
  // completion must supersede it (a second audit is dispatched), not be
  // dropped.
  completed.clear();
  slice_->startSlicePlate(plate);
  QTRY_VERIFY_WITH_TIMEOUT(completed.count() > 0, 120000);
  const quint64 secondResultId = slice_->plateResultId(plate);
  QVERIFY(secondResultId != firstResultId);
  QTRY_VERIFY_WITH_TIMEOUT(
      ([&]() { QMutexLocker lock(&gateMutex); return auditCalls == 2; })(),
      30000);

  // Release the SUPERSEDED audit first: its late completion is dropped
  // through the generation token. The surviving card must be audit #2's
  // (43 layers, second resultId) — the broken behavior would publish #1's.
  gate1->release();
  gate2->release();
  QTRY_VERIFY_WITH_TIMEOUT(published.count() >= 1, 30000);
  QCOMPARE(published.count(), 1);
  QVariantMap card;
  int reportCards = 0;
  for (const QVariant &m : vm.sliceDoctorReports()->property("reports").toList()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("slice_report")) {
      card = entry;
      ++reportCards;
    }
  }
  QCOMPARE(reportCards, 1);
  QCOMPARE(card.value(QStringLiteral("plateIndex")).toInt(), plate);
  const QVariantMap after = card.value(QStringLiteral("after")).toMap();
  QCOMPARE(after.value(QStringLiteral("available")).toBool(), true);
  QCOMPARE(after.value(QStringLiteral("resultId")).toString(),
           QString::number(secondResultId));
  QCOMPARE(after.value(QStringLiteral("layerCount")).toInt(), 43);
  QCOMPARE(after.value(QStringLiteral("stale")).toBool(), false);
}

// ── 失败先于切前体检完成：记录失败说明并在体检落地时发布仅切前卡 ────────────
void AppToolTests::sliceDoctorFailureBeforePreflightPublishes() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config runtimeCfg;
  runtimeCfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  runtimeCfg.apiKey = QStringLiteral("test-key");
  runtimeCfg.model = QStringLiteral("glm-5.3-flash");
  runtime.configure(runtimeCfg);
  QVERIFY(runtime.start());
  // 切片医生报告走独立存储（职责拆分）：与 AI 会话生命周期无关。
  AiViewModel vm(&runtime);

  // Function-scoped parent: the controller must die with the test — a
  // test-object parent would keep it connected to the shared SliceService
  // across tests, firing into dead stack view models.
  QObject controllerScope;
  auto *controller = OWzx::SliceDoctorController::attach(
      slice_.get(), project_.get(), config_.get(), &vm, &controllerScope);
  QVERIFY(controller);
  QSignalSpy published(controller, &OWzx::SliceDoctorController::reportPublished);

  // Gate the preflight worker deterministically (bounded acquire, heap
  // anchored so an early test return cannot leave the worker touching a
  // destroyed stack object).
  auto preflightGate = std::make_shared<QSemaphore>();
  controller->setPreflightFunctionForTest(
      [preflightGate](const std::vector<OWzx::SlicePreflight::PreflightObject> &,
                       const OWzx::SlicePreflight::ConfigSnapshot &)
          -> OWzx::SlicePreflight::Report {
        if (!preflightGate->tryAcquire(1, 60000))
          return {};
        return {};
      });

  // Slice-start stage without a live slice (test hook), then the failure
  // arrives BEFORE the preflight completes: the note is recorded and the
  // publication is held.
  controller->startSliceStartPreflightForTest(project_->currentPlateIndex());
  QVERIFY(QMetaObject::invokeMethod(
      slice_.get(), "plateSliceFailed", Q_ARG(int, project_->currentPlateIndex()),
      Q_ARG(QString, QStringLiteral("注入失败：首层无法生成")),
      Q_ARG(int, project_->platePrintIndex(project_->currentPlateIndex())),
      Q_ARG(quint64, slice_->sliceGeneration())));
  QCOMPARE(published.count(), 0);

  // Landing the preflight into the failed cycle publishes the before-only
  // card with the recorded note.
  preflightGate->release();
  QTRY_VERIFY_WITH_TIMEOUT(published.count() >= 1, 30000);
  QCOMPARE(published.count(), 1);
  QVariantMap card;
  for (const QVariant &m : vm.sliceDoctorReports()->property("reports").toList()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("slice_report"))
      card = entry;
  }
  QCOMPARE(card.value(QStringLiteral("source")).toString(),
           QStringLiteral("slice_start"));
  QCOMPARE(card.value(QStringLiteral("failureNote")).toString(),
           QStringLiteral("注入失败：首层无法生成"));
  QCOMPARE(card.value(QStringLiteral("before")).toMap()
               .value(QStringLiteral("available")).toBool(), true);
  QCOMPARE(card.value(QStringLiteral("after")).toMap()
               .value(QStringLiteral("available")).toBool(), false);
}

// ── 清空后重放完成事件：审计重跑且缺失的切前段被补测 ────────────────────────
void AppToolTests::sliceDoctorBackfillsMissingPreSliceOnCompletion() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config runtimeCfg;
  runtimeCfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  runtimeCfg.apiKey = QStringLiteral("test-key");
  runtimeCfg.model = QStringLiteral("glm-5.3-flash");
  runtime.configure(runtimeCfg);
  QVERIFY(runtime.start());
  // 切片医生报告走独立存储（职责拆分）：与 AI 会话生命周期无关。
  AiViewModel vm(&runtime);

  // Function-scoped parent: the controller must die with the test — a
  // test-object parent would keep it connected to the shared SliceService
  // across tests, firing into dead stack view models.
  QObject controllerScope;
  auto *controller = OWzx::SliceDoctorController::attach(
      slice_.get(), project_.get(), config_.get(), &vm, &controllerScope);
  QVERIFY(controller);
  QSignalSpy published(controller, &OWzx::SliceDoctorController::reportPublished);

  // Cycle 1: real slice → combined card.
  QSignalSpy completed(slice_.get(), &SliceService::plateSliceCompleted);
  const int plate = project_->currentPlateIndex();
  slice_->startSlicePlate(plate);
  QTRY_VERIFY_WITH_TIMEOUT(completed.count() > 0, 120000);
  const quint64 resultId = slice_->plateResultId(plate);
  QVERIFY(resultId != 0);
  const QString outputPath = slice_->plateOutputPath(plate);
  QTRY_VERIFY_WITH_TIMEOUT(published.count() >= 1, 30000);

  // Wipe the doctor's stored reports while idle (the slice result itself
  // stays): stale-state handling, and the pre-slice section is gone.
  vm.resetSliceDoctorReports();
  QCOMPARE(vm.sliceDoctorReports()->property("reportCount").toInt(), 0);
  QCOMPARE(slice_->plateResultId(plate), resultId);
  QCOMPARE(published.count(), 1);

  // Replay the completion for the SAME result: the audit re-runs and the
  // missing pre-slice section is backfilled — combined card, marked as such.
  QVERIFY(QMetaObject::invokeMethod(slice_.get(), "plateSliceCompleted",
                                    Q_ARG(int, plate),
                                    Q_ARG(QString, outputPath)));
  QTRY_VERIFY_WITH_TIMEOUT(published.count() >= 2, 30000);
  QCOMPARE(published.count(), 2);
  QCOMPARE(published.at(1).at(0).toInt(), plate);
  QVariantMap card;
  for (const QVariant &m : vm.sliceDoctorReports()->property("reports").toList()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("slice_report"))
      card = entry;
  }
  QCOMPARE(card.value(QStringLiteral("before")).toMap()
               .value(QStringLiteral("available")).toBool(), true);
  QCOMPARE(card.value(QStringLiteral("before")).toMap()
               .value(QStringLiteral("backfilled")).toBool(), true);
  const QVariantMap after = card.value(QStringLiteral("after")).toMap();
  QCOMPARE(after.value(QStringLiteral("available")).toBool(), true);
  QCOMPARE(after.value(QStringLiteral("resultId")).toString(),
           QString::number(resultId));
  QCOMPARE(after.value(QStringLiteral("gcodePath")).toString(), outputPath);
}

// ── W3 双盘真实切片任务：按盘坐标 / 每盘签名 / 复用不重物化 ────────────────
// 两个真实盘口同批切片：clone 出的第二盘对象位于其盘位的世界坐标；体检
// 必须按盘原点平移（否则整盘读到 printable_area 之外）；每盘 before 段
// 携带各自 plateGeometrySignature 且非当前盘不被误判过期；未改动的盘重切
// 时复用缓存段（preflight 计数不增长 = 无重复物化），审计对新 resultId
// 重跑并按盘归属。
void AppToolTests::sliceDoctorTwoPlateTaskCoordinatesAndReuse() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  OWzx::NativeAiAgentRuntime::Config runtimeCfg;
  runtimeCfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
  runtimeCfg.apiKey = QStringLiteral("test-key");
  runtimeCfg.model = QStringLiteral("glm-5.3-flash");
  runtime.configure(runtimeCfg);
  QVERIFY(runtime.start());
  AiViewModel vm(&runtime);

  // Function-scoped parent: the controller must die with the test — a
  // test-object parent would keep it connected to the shared SliceService
  // across tests, firing into dead stack view models.
  QObject controllerScope;
  auto *controller = OWzx::SliceDoctorController::attach(
      slice_.get(), project_.get(), config_.get(), &vm, &controllerScope);
  QVERIFY(controller);
  QSignalSpy published(controller, &OWzx::SliceDoctorController::reportPublished);

  // Count + pass-through: the REAL module runs (findings stay authoritative
  // for the coordinate assertion below) while the counter observes every
  // materialization+run cycle. Heap-anchored counter: worker lambdas may
  // still execute after this test function exits.
  auto preflightRuns = std::make_shared<std::atomic<int>>(0);
  // One object with two instances. Counting both on either plate would
  // put a sampled vertex outside the local bed even after the origin shift.
  slice_->clearResults();
  const int plate0 = project_->currentPlateIndex();
  QCOMPARE(plate0, 0);
  QVERIFY(project_->addPlate());
  const int plate1 = project_->plateCount() - 1;
  QVERIFY(plate1 > plate0);
  QVERIFY(project_->setCurrentPlateIndex(plate0));
  QCOMPARE(project_->objectInstanceCount(0), 1);
  QVERIFY(project_->setObjectInstanceCount(0, 2));
  auto transform = project_->objectInstanceMatrixAt(0, 0);
  const auto origin = project_->plateOrigin(plate1);
  transform[3] += origin.x();
  transform[7] += origin.y();
  QVERIFY(project_->setObjectInstanceMatrixAt(0, 1, transform));
  auto *plates = project_->plateListMut();
  plates->plate(plate0)->removeInstance(0, 1);
  plates->plate(plate1)->addInstance(0, 1);
  QVERIFY(project_->isPlateReadyForSlice(plate0));
  QVERIFY(project_->isPlateReadyForSlice(plate1));
  QVERIFY(project_->platePrintIndex(plate0) != project_->platePrintIndex(plate1));
  const quint64 sig0 = project_->plateGeometrySignature(plate0);
  const quint64 sig1 = project_->plateGeometrySignature(plate1);
  QVERIFY(sig0 != 0);
  QVERIFY(sig1 != 0);
  QVERIFY(sig0 != sig1);

  // Keep an earlier job alive while the real batch supersedes its snapshot.
  auto gate = std::make_shared<QSemaphore>();
  auto entered = std::make_shared<QSemaphore>();
  controller->setPreflightFunctionForTest([gate, entered](const auto &, const auto &) {
    entered->release();
    gate->tryAcquire(1, 15000);
    return OWzx::SlicePreflight::Report{};
  });
  controller->startSliceStartPreflightForTest(plate0);
  QTRY_VERIFY_WITH_TIMEOUT(entered->available() > 0, 5000);
  controller->setPreflightFunctionForTest(
      [preflightRuns](
          const std::vector<OWzx::SlicePreflight::PreflightObject> &objects,
          const OWzx::SlicePreflight::ConfigSnapshot &config)
          -> OWzx::SlicePreflight::Report {
        preflightRuns->fetch_add(1);
        return OWzx::SlicePreflight::run(objects, config);
      });

  // Batch task over both plates; the current plate stays plate0.
  QSignalSpy completed(slice_.get(), &SliceService::plateSliceCompleted);
  slice_->startSliceAllPlates(QList<int>{plate0, plate1});
  gate->release();
  QTRY_VERIFY_WITH_TIMEOUT(completed.count() >= 2, 240000);
  QTRY_VERIFY_WITH_TIMEOUT(published.count() >= 2, 60000);
  QCOMPARE(published.count(), 2);
  // Both task plates start preflight before either slice finishes.
  QCOMPARE(preflightRuns->load(), 2);

  // Exactly one combined card per task plate.
  QVariantMap card0, card1;
  int reportCards = 0;
  for (const QVariant &m : vm.sliceDoctorReports()->property("reports").toList()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() != QLatin1String("slice_report"))
      continue;
    ++reportCards;
    if (entry.value(QStringLiteral("plateIndex")).toInt() == plate0)
      card0 = entry;
    else if (entry.value(QStringLiteral("plateIndex")).toInt() == plate1)
      card1 = entry;
  }
  QCOMPARE(reportCards, 2);
  QVERIFY(!card0.isEmpty());
  QVERIFY(!card1.isEmpty());
  // The last stage to complete publishes the combined report.
  for (const auto &card : {card0, card1}) {
    const auto source = card.value(QStringLiteral("source")).toString();
    QVERIFY(source == QStringLiteral("audit") || source == QStringLiteral("slice_start"));
    QCOMPARE(card.value(QStringLiteral("before")).toMap()
                 .value(QStringLiteral("backfilled")).toBool(), false);
  }

  // Per-plate capture: each before section carries ITS plate's signature,
  // and a fresh non-current section is NOT marked stale (非当前盘不误判).
  const QVariantMap before0 = card0.value(QStringLiteral("before")).toMap();
  const QVariantMap before1 = card1.value(QStringLiteral("before")).toMap();
  QCOMPARE(before0.value(QStringLiteral("available")).toBool(), true);
  QCOMPARE(before1.value(QStringLiteral("available")).toBool(), true);
  QCOMPARE(before0.value(QStringLiteral("geometrySignature")).toString(),
           QString::number(sig0));
  QCOMPARE(before1.value(QStringLiteral("geometrySignature")).toString(),
           QString::number(sig1));
  QCOMPARE(before0.value(QStringLiteral("stale")).toBool(), false);
  QCOMPARE(before1.value(QStringLiteral("stale")).toBool(), false);

  // 按盘坐标: plate1's object sits at plate1's grid offset in the world
  // frame; against the plate-local printable area it must be INSIDE. A
  // broken origin shift reports plate1's vertices outside the bed.
  const auto hasFinding = [](const QVariantMap &section, const QString &id) {
    for (const QVariant &f : section.value(QStringLiteral("findings")).toList())
      if (f.toMap().value(QStringLiteral("id")).toString() == id)
        return true;
    return false;
  };
  QVERIFY2(!hasFinding(before0, QStringLiteral("geometry.outside_printable_area")),
           "plate0 must not report outside-printable-area findings");
  QVERIFY2(!hasFinding(before1, QStringLiteral("geometry.outside_printable_area")),
           "plate1 must not report outside-printable-area findings (origin shift)");

  // Audit sections are keyed to each plate's own result.
  QCOMPARE(card0.value(QStringLiteral("after")).toMap()
               .value(QStringLiteral("resultId")).toString(),
           QString::number(slice_->plateResultId(plate0)));
  const QVariantMap after1 = card1.value(QStringLiteral("after")).toMap();
  QCOMPARE(after1.value(QStringLiteral("available")).toBool(), true);
  QCOMPARE(after1.value(QStringLiteral("resultId")).toString(),
           QString::number(slice_->plateResultId(plate1)));
  QCOMPARE(after1.value(QStringLiteral("stale")).toBool(), false);

  // Re-slice the unchanged task plate (startSlicePlate switches the current
  // plate to plate1): the fresh captured section must be REUSED — no third
  // preflight run, no re-materialization — while the audit re-runs for the
  // new result and the combined card carries that new resultId.
  completed.clear();
  published.clear();
  slice_->startSlicePlate(plate1);
  QTRY_VERIFY_WITH_TIMEOUT(completed.count() > 0, 120000);
  QTRY_VERIFY_WITH_TIMEOUT(published.count() >= 1, 60000);
  QCOMPARE(published.count(), 1);
  QCOMPARE(preflightRuns->load(), 2); // 复用：无重复物化
  QVariantMap card1b;
  for (const QVariant &m : vm.sliceDoctorReports()->property("reports").toList()) {
    const QVariantMap entry = m.toMap();
    if (entry.value(QStringLiteral("kind")).toString() == QLatin1String("slice_report")
        && entry.value(QStringLiteral("plateIndex")).toInt() == plate1)
      card1b = entry; // keep the LAST (newest) card for plate1
  }
  QVERIFY(!card1b.isEmpty());
  const quint64 newResultId = slice_->plateResultId(plate1);
  QVERIFY(newResultId != 0);
  QCOMPARE(card1b.value(QStringLiteral("after")).toMap()
               .value(QStringLiteral("resultId")).toString(),
           QString::number(newResultId));
  QCOMPARE(card1b.value(QStringLiteral("before")).toMap()
               .value(QStringLiteral("geometrySignature")).toString(),
           QString::number(sig1));
  QCOMPARE(card1b.value(QStringLiteral("before")).toMap()
               .value(QStringLiteral("stale")).toBool(), false);

  // Cleanup: restore the shared fixture (single plate, current plate0, no
  // results) for the tests that follow.
  slice_->clearResults();
  QVERIFY(project_->setCurrentPlateIndex(plate0));
  QVERIFY(project_->setObjectInstanceCount(0, 1));
  QVERIFY(registry_->execute(QStringLiteral("delete_plate"),
                             QJsonObject{{QStringLiteral("plateIndex"), plate1}})
               .ok);
  QCOMPARE(project_->plateCount(), plate1);
  QCOMPARE(project_->currentPlateIndex(), plate0);

  // Keep the real preflight alive while deleting an empty earlier plate.
  // Completion must follow the surviving plate, without a backfill snapshot.
  QVERIFY(project_->addPlate());
  QVERIFY(project_->movePlate(0, 1));
  const int key = project_->platePrintIndex(1);
  QVERIFY(project_->isPlateReadyForSlice(1));
  published.clear();
  completed.clear();
  auto started = std::make_shared<QSemaphore>();
  auto release = std::make_shared<QSemaphore>();
  controller->setPreflightFunctionForTest([started, release](const auto &objects, const auto &config) {
    started->release();
    release->tryAcquire(1, 15000);
    return OWzx::SlicePreflight::run(objects, config);
  });
  slice_->startSlicePlate(1);
  QVERIFY(started->tryAcquire(1, 5000));
  QVERIFY(project_->deletePlate(0));
  QCOMPARE(project_->plateIndexForPrintIndex(key), 0);
  QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 10000);
  release->release();
  QTRY_COMPARE_WITH_TIMEOUT(published.size(), 1, 10000);
  QCOMPARE(started->available(), 0);
  const auto reports = vm.sliceDoctorReports()->property("reports").toList();
  QVERIFY(!reports.isEmpty());
  const auto moved = reports.last().toMap();
  QCOMPARE(moved.value("printIndex").toInt(), key);
  QCOMPARE(moved.value("plateIndex").toInt(), 0);
  QVERIFY(!moved.value("before").toMap().value("backfilled").toBool());
  QCOMPARE(moved.value("after").toMap().value("resultId").toString(),
           QString::number(slice_->plateResultId(0)));
  slice_->clearResults();
}

#ifdef Q_OS_WIN
namespace {
std::optional<int> cadRuntimeProbe(int argc, char **argv) {
  const auto markerPath = QString::fromUtf8(qgetenv("OWZX_TEST_CAD_RUNTIME_MARKER"));
  if (!markerPath.isEmpty()) {
    QFile marker(markerPath);
    return marker.open(QIODevice::WriteOnly | QIODevice::NewOnly) ? 23 : 24;
  }

  // Also detect a launch whose sanitized environment dropped the probe flag.
  for (int i = 1; i < argc; ++i) {
    if (QByteArrayView(argv[i]).endsWith(".owzx-cad-runtime-probe")) {
      QCoreApplication app(argc, argv);
      for (const auto &arg : app.arguments()) {
        if (arg.endsWith(QStringLiteral(".owzx-cad-runtime-probe"))) {
          QFile marker(arg + QStringLiteral(".started"));
          return marker.open(QIODevice::WriteOnly | QIODevice::NewOnly) ? 23 : 24;
        }
      }
      return 24;
    }
  }
  return std::nullopt;
}
}  // namespace

QTEST_MAIN_WRAPPER(AppToolTests,
                   if (const auto code = cadRuntimeProbe(argc, argv)) return *code;
                   QTEST_MAIN_SETUP())
#else
QTEST_MAIN(AppToolTests)
#endif
#include "AppToolTests.moc"
