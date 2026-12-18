// AppToolTests — AI control surface regression (OWzx-only, docs/ai-control.md).
//
// Exercises the full headless stack: real ProjectService/SliceService/
// ConfigViewModel/EditorViewModel + AppToolRegistry + McpHttpServer over a
// loopback socket. No GPU, no sidecar, no network beyond 127.0.0.1.
//
// AUTOMOC note (same as ViewModelSmokeTests): the canonical verify script
// re-runs cmake configure after slot edits; for incremental builds delete
// build/AppToolTests_autogen/timestamp.

#include <QtTest>
#include "core/model/ConfigOptionModel.h"
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QSet>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTcpSocket>
#include <QTimer>
#include <functional>

#include "IsolatedTestProfile.h"
#include "core/ai/AiCliAdapter.h"
#include "core/ai/AppToolRegistry.h"
#include "core/ai/McpHttpServer.h"
#include "core/ai/NativeAiAgentRuntime.h"
#include "core/debug/CrashHandlerWin.h"
#include "core/services/CadParametricService.h"
#include "core/services/CadQuadViewRenderer.h"
#include "core/services/CalibrationService.h"
#include "core/services/PresetService.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#include "core/services/UndoRedoManager.h"
#include "core/viewmodels/AiViewModel.h"
#include "core/viewmodels/CalibrationViewModel.h"
#include "core/viewmodels/ConfigViewModel.h"
#include "core/viewmodels/EditorViewModel.h"

#include <memory>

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

  void toolDefinitionsExposeSchemaForEveryTool();
  void unknownToolAndBadArgsFailCleanly();
  void appStateSceneObjectInfoRoundTrip();
  void configListAndSetValueRoundTrip();
  void transformDuplicateDeleteRoundTrip();
  void plateToolsRoundTrip();
  void sliceGatesRejectInvalidRequests();
  void mcpServerInitializeListAndCall();
  void mcpServerAuthAndErrorRouting();
  // WYSIWYG (AI-tool-surface expansion): editing bridge, scoped options and
  // presets, plus the headless degradation contract for VM-backed tools.
  void editingToolsRoundTrip();
  void scopedAndPresetToolsRoundTrip();
  void wysiwygGracefulDegradation();
  void calibrationHistoryToolsRoundTrip();
  void modelExportReportsDispatchAndActualResult();
  // Phase F: Native C++ AI runtime (SSE streaming, in-process tool loop,
  // destructive permission gating, cancellation, AiViewModel delta merging).
  void anthropicSseParserReassemblesChunkedTextAndToolCalls();
  void openAiSseParserReassemblesChunkedTextAndToolCalls();
  // GLM extended-thinking multi-turn contract: thinking blocks are captured,
  // replayed in assistant history, and empty turns surface real diagnostics.
  void anthropicSseParserCapturesThinkingBlocks();
  void anthropicMultiTurnReplaysThinkingBlocksInHistory();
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
  void cadToolsRejectUnsafeScriptsAndReportErrors();
  void cadToolsBuildUpdateUndoRoundTrip();
  void cadBuildTimelineReplayAndSafetyGuards();
  void cadQuadViewMultimodalContract();
  void nativeAiRuntimeFallsBackFromVisionToTextOnHttp400();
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
  void nativeAiRuntimeRunsCadBuildAsyncOnEmptyPlate();
  void cadStagingCardPlacementRoundTrip();
  void cadStagingNewPlateAndDismissRoundTrip();

 private:
  std::unique_ptr<PresetService> preset_;
  std::unique_ptr<ProjectService> project_;
  std::unique_ptr<SliceService> slice_;
  std::unique_ptr<ConfigViewModel> config_;
  std::unique_ptr<EditorViewModel> editor_;
  std::unique_ptr<UndoRedoManager> undo_;
  std::unique_ptr<OWzx::CadParametricService> cad_;
  std::unique_ptr<OWzx::AppToolRegistry> registry_;
};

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
  const auto result = registry_->execute("export_model", {{"path", pick}, {"format", "stl"}});
  QVERIFY2(result.ok, qPrintable(result.error));
  QCOMPARE(result.data.value("path").toString(), path);
  QVERIFY(result.data.value("accepted").toBool());
  QVERIFY(result.data.value("pending").toBool());
  QCOMPARE(result.data.value("exported"), QJsonValue(false));
  QVERIFY(completed.isEmpty());
  QVERIFY(!registry_->execute("export_model", {{"path", pick}, {"format", "stl"}}).ok);
  QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 30000);
  QVERIFY2(completed.first().first().toBool(), qPrintable(completed.first().last().toString()));
  QCOMPARE(completed.first().at(1).toString(), path);
  QVERIFY(QFileInfo(path).size() > 0);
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
  // thinking-mode payload policy may differ between them.
  const auto runConversation = [this](const QString &model, QList<QByteArray> *bodiesOut) -> void {
    OWzx::NativeAiAgentRuntime runtime(registry_.get());
    OWzx::NativeAiAgentRuntime::Config cfg;
    cfg.baseUrl = QStringLiteral("https://open.bigmodel.cn/api/anthropic");
    cfg.apiKey = QStringLiteral("test-key");
    cfg.model = model;
    runtime.configure(cfg);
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

void AppToolTests::cadToolsRejectUnsafeScriptsAndReportErrors() {
  QString envReason;
  if (!cad_->isEnvironmentAvailable(&envReason, /*probeImport=*/false)) {
    QSKIP(qPrintable(QStringLiteral("Python sandbox interpreter missing: %1").arg(envReason)));
  }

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

  // 4. Runtime / topology error (when build123d is present) must return runtime_error + stderr + line.
  if (cad_->isEnvironmentAvailable(nullptr, /*probeImport=*/true)) {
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
}

void AppToolTests::cadToolsBuildUpdateUndoRoundTrip() {
  QString envReason;
  if (!cad_->isEnvironmentAvailable(&envReason, /*probeImport=*/true)) {
    QSKIP(qPrintable(QStringLiteral("build123d not available in this environment: %1").arg(envReason)));
  }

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
  if (!cad_->isEnvironmentAvailable(nullptr, true))
    QSKIP("build123d venv not available on this host");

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

  QVERIFY(qAbs(double(project_->objectVolume(objIdx)) - step0VolMm3) < 120.0);

  const int undoCountBefore = undo_->stack()->count();
  // Select step 1 -> updates mesh preview without pushing an Undo entry.
  cad_->selectTimelineStep(1);
  QCOMPARE(cad_->timelinePlaying(), false);
  QCOMPARE(cad_->activeTimelineStep(), 1);
  QCOMPARE(cad_->activeTimelineTitle(), QStringLiteral("长出凸台"));
  QVERIFY(qAbs(double(project_->objectVolume(objIdx)) - step1VolMm3) < 120.0);
  QCOMPARE(undo_->stack()->count(), undoCountBefore);

  // Select step 0 again, then verify ensureFinalGeometryActive() restores the exact final mesh.
  cad_->selectTimelineStep(0);
  QVERIFY(qAbs(double(project_->objectVolume(objIdx)) - step0VolMm3) < 120.0);
  QCOMPARE(undo_->stack()->count(), undoCountBefore);

  cad_->ensureFinalGeometryActive();
  QCOMPARE(cad_->timelineVisible(), false);
  QCOMPARE(cad_->activeTimelineStep(), -1);
  QVERIFY(qAbs(double(project_->objectVolume(objIdx)) - finalVolMm3) < 120.0);
  QCOMPARE(undo_->stack()->count(), undoCountBefore);

  // Safety guard: scrubbing to step 0 then calling cad_update_params must restore
  // the final mesh BEFORE capturing Undo's beforeMesh snapshot.
  cad_->startTimelineReplay(cadId, false);
  QCOMPARE(cad_->activeTimelineStep(), 0);
  QVERIFY(qAbs(double(project_->objectVolume(objIdx)) - step0VolMm3) < 120.0);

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

void AppToolTests::nativeAiRuntimeFallsBackFromVisionToTextOnHttp400() {
  QString envReason;
  if (!cad_->isEnvironmentAvailable(&envReason, /*probeImport=*/true)) {
    QSKIP(qPrintable(QStringLiteral("build123d not installed: %1").arg(envReason)));
  }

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

  // 4. Full end-to-end Three.js + Manifold3D execution, update, and undo/redo when available.
  QString threejsReason;
  if (!cad_->isThreejsEnvironmentAvailable(&threejsReason, /*probeModules=*/true)) {
    QSKIP(qPrintable(QStringLiteral("Three.js sandbox unavailable: %1").arg(threejsReason)));
  }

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
  base.insert(QStringLiteral("http_proxy"), QStringLiteral("http://shell-lower:3"));
  base.insert(QStringLiteral("https_proxy"), QStringLiteral("http://shell-lower-https:4"));
  base.insert(QStringLiteral("ALL_PROXY"), QStringLiteral("socks5://shell-all:5"));
  base.insert(QStringLiteral("PATH"), QStringLiteral("/usr/bin:/bin"));
  const QProcessEnvironment preserved = OWzx::aiBuildCliProcessEnvironment(base);
  QCOMPARE(preserved.value(QStringLiteral("HTTP_PROXY")), QStringLiteral("http://shell-http:1"));
  QCOMPARE(preserved.value(QStringLiteral("HTTPS_PROXY")), QStringLiteral("http://shell-https:2"));
  QCOMPARE(preserved.value(QStringLiteral("http_proxy")), QStringLiteral("http://shell-lower:3"));
  QCOMPARE(preserved.value(QStringLiteral("https_proxy")),
           QStringLiteral("http://shell-lower-https:4"));
  QCOMPARE(preserved.value(QStringLiteral("ALL_PROXY")), QStringLiteral("socks5://shell-all:5"));
  QCOMPARE(preserved.value(QStringLiteral("PATH")), QStringLiteral("/usr/bin:/bin"));
  QVERIFY(!preserved.contains(QStringLiteral("all_proxy")));
}

void AppToolTests::cliBackendMultiTurnToolExecutionAndCancel() {
  OWzx::NativeAiAgentRuntime runtime(registry_.get());
  const QString echoBin = QStandardPaths::findExecutable(QStringLiteral("echo"));
  QVERIFY(!echoBin.isEmpty());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.protocol = OWzx::AiApiProtocol::CliClaude;
  cfg.baseUrl = echoBin;  // Config.baseUrl doubles as the CLI path override.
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
  QVERIFY2(!programs.isEmpty() && programs.values().first().contains(QStringLiteral("echo")),
           "the runner must receive the resolved CLI program path");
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
        // No onFinished: the turn stalls until cancelTurn() aborts it.
        return [&aborted]() { aborted = true; };
      });
  QSignalSpy doneSpy(&runtime, &OWzx::NativeAiAgentRuntime::turnFinished);
  QVERIFY(runtime.sendMessage(QStringLiteral("再来一轮")));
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
  const QString echoBin = QStandardPaths::findExecutable(QStringLiteral("echo"));
  QVERIFY(!echoBin.isEmpty());
  OWzx::NativeAiAgentRuntime::Config cfg;
  cfg.protocol = OWzx::AiApiProtocol::CliCodex;
  cfg.baseUrl = echoBin;
  cfg.model = QStringLiteral("gpt-6.3-astra");
  QVERIFY(cfg.apiKey.isEmpty());
  runtime.configure(cfg);
  QVERIFY(runtime.configured());
  QVERIFY(runtime.start());
  QCOMPARE(runtime.resolvedProtocol(), OWzx::AiApiProtocol::CliCodex);

  // A missing binary is honestly not configured and reports a diagnostic.
  QSignalSpy errors(&runtime, &OWzx::NativeAiAgentRuntime::chatError);
  cfg.baseUrl = QStringLiteral("/nonexistent/codex-binary");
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

// Case A (empty plate) over the real async path: the sandbox runs off the
// GUI thread, the tool imports immediately (staged=false) and the parametric
// record + build-timeline replay start with zero extra clicks.
void AppToolTests::nativeAiRuntimeRunsCadBuildAsyncOnEmptyPlate() {
  if (!cad_->isEnvironmentAvailable(nullptr, true))
    QSKIP("build123d venv not available on this host");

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
  QCOMPARE(cad_->stagedBuildCount(), 0);
  for (const QVariant &m : vm.messages())
    QVERIFY2(m.toMap().value(QStringLiteral("kind")).toString()
                 != QLatin1String("cad_stage"),
             "empty-plate build must not emit a staging card");

  cad_->ensureFinalGeometryActive();
  // One undo removes the import (the service-level addPlate above pushed no
  // undo entry); the empty spare plate is left behind harmlessly.
  QVERIFY(registry_->execute(QStringLiteral("undo"), {}).ok);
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

  // Fabricate a finished sandbox build directly from the fixture STL -- the
  // async sandbox mechanics are covered by
  // nativeAiRuntimeRunsCadBuildAsyncOnEmptyPlate.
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
    step.stlPath = kStlPath;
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

  cad_->ensureFinalGeometryActive();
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

QTEST_MAIN(AppToolTests)
#include "AppToolTests.moc"
