#include <cstdlib>
// X1（审计④章「按角色提取服务接口缝」）接口级单测：注入缝。
//
// 锁定的契约面：
//   - DeviceServiceMock / CloudServiceMock / CameraService 实现各自的
//     数据面窄接口（IDeviceDataPlane / ICloudDataPlane / ICameraStreamService），
//     消费可全程面向接口（含信号连接）。
//   - 测试可用手写替身（Fake）实现接口注入——替代锁生产 mock 假时序的旧
//     写法（int03 相机状态机的旧断言已按 X1 事件驱动语义改写）。
//   - demo 披露契约：种子假设备条目（编造的 192.168.1.x）绝不被真发送链路
//     当作 FTP/MQTT 目标 host；真实（手动添加）设备在无 MQTT 时绝不假翻
//     printing（U11 失败态契约延续）。
//   - MQTT 上游式 TLS：非 1883 端口一律 ssl://（上游 PrintJob.hpp:77
//     m_local_use_ssl{true} 语义），1883 为显式明文遗留例外。
//   - 相机流事件驱动：不可达 RTSP 收敛 Error 终态、永不假翻 Streaming；
//     stopStream 协作取消及时返回（不再 terminate）。
//
// 不连真机/真 broker/真 RTSP 源；不可达地址用 TEST-NET（192.0.2.0/24，
// RFC 5737 保证不可路由），失败路径时间上界由 FFmpeg stimeout=5s 决定。
#if defined(HAS_LIBSLIC3R)
#include <libslic3r/PrintConfig.hpp>
#include <libslic3r/TriangleMesh.hpp>
#include <libslic3r/Format/STL.hpp>
#include <miniz.h>
#if defined(__APPLE__) || defined(_WIN32)
#include <libslic3r/OpenVDBUtils.hpp>
#endif
#endif
#include <QtTest/QtTest>
#include <QTcpServer>
#include <QTcpSocket>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalSocket>
#include <QProcess>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QVariantMap>
#if defined(HAS_LIBSLIC3R)
#include "core/services/project/MeshBounds.h"
#include "core/services/OrcaPresetReader.h"
#include "core/services/OrcaPresetWriter.h"
#include "core/services/PresetService.h"
#include "core/services/ProjectService.h"
#include "core/services/SliceService.h"
#endif

#include <cerrno>
#include <atomic>
#include <chrono>
#include <thread>
#ifdef Q_OS_WIN
#include <windows.h>
#else
#include <signal.h>
#include <sys/types.h>
#endif

#include "core/services/AutoSaveService.h"
#include "core/services/CameraService.h"
#include "core/services/CameraStream.h"
#include "core/services/CloudServiceMock.h"
#include "core/services/DeviceServiceMock.h"
#include "core/services/MqttClient.h"
#if defined(HAS_LIBSLIC3R)
#include "core/services/SliceConfigBuilder.h"
#endif
#include "core/util/SingleInstanceGuard.h"

// ── 编译期钉死接口实现关系（与 BackendContext.cpp 装配点断言呼应） ──
static_assert(std::is_base_of_v<IDeviceDataPlane, DeviceServiceMock>,
              "DeviceServiceMock must implement IDeviceDataPlane (X1 seam)");
static_assert(std::is_base_of_v<ICloudDataPlane, CloudServiceMock>,
              "CloudServiceMock must implement ICloudDataPlane (X1 seam)");
static_assert(std::is_base_of_v<ICameraStreamService, CameraService>,
              "CameraService must implement ICameraStreamService (X1 seam)");

namespace {

/// X1 注入缝替身：不经任何生产 mock 类型，直接实现窄接口。
/// 证明测试/消费方可以面向接口注入行为（发送契约：started → progress →
/// succeeded 的信号序列由替身自行驱动）。
class FakeDeviceDataPlane final : public IDeviceDataPlane
{
public:
    int progressToSend = 50;

    int deviceCount() const override { return 1; }
    QVariantMap deviceAt(int filteredIndex) const override
    {
        QVariantMap m;
        m.insert(QStringLiteral("name"), QStringLiteral("FakePrinter"));
        m.insert(QStringLiteral("demo"), false);
        Q_UNUSED(filteredIndex);
        return m;
    }
    void selectDevice(int filteredIndex) override { Q_UNUSED(filteredIndex); }
    bool addManualDevice(const QString &, const QString &, const QString &, int) override { return true; }
    bool isDemoDevice(int filteredIndex) const override { Q_UNUSED(filteredIndex); return false; }

    QString selectedDeviceAccessCode() const override { return QStringLiteral("FAKE-CODE"); }
    int selectedDeviceMqttPort() const override { return 8883; }
    void setSelectedDeviceAccessCode(const QString &, int) override {}

    bool sendPrintViaFtp(int filteredIndex, const QString &gcodePath) override
    {
        Q_UNUSED(filteredIndex);
        Q_UNUSED(gcodePath);
        emit sendPrintUploadStarted();
        emit sendPrintUploadProgress(progressToSend);
        emit sendPrintSucceeded();
        return true;
    }
    void cancelSendPrint() override { cancelledRequested = true; }
    bool sendPrintInFlight() const override { return false; }

    bool selectedDeviceOnline() const override { return true; }
    QString selectedDeviceStatus() const override { return QStringLiteral("idle"); }
    QString selectedDeviceIp() const override { return QStringLiteral("10.1.2.3"); }
    bool isMqttConnected() const override { return true; }
    int selectedDeviceTemperature() const override { return 0; }
    int selectedDeviceBedTemperature() const override { return 0; }
    int selectedDeviceNozzleTargetTemp() const override { return 0; }
    int selectedDeviceBedTargetTemp() const override { return 0; }
    int selectedDeviceTotalLayerNum() const override { return 0; }
    int selectedDeviceCurrentLayerNum() const override { return 0; }
    int selectedDeviceRemainingTime() const override { return 0; }
    bool applyMqttReportPayload(const QString &, int) override { return false; }

    bool cancelledRequested = false;
};

// ── 单实例守卫 / 崩溃恢复测试小工具 ──

bool writeRawFile(const QString &path, const QByteArray &content)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    const bool ok = file.write(content) == content.size();
    file.close();
    return ok;
}

QByteArray readRawFile(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QByteArray data = file.readAll();
    file.close();
    return data;
}

/// A pid that is guaranteed dead: far above the kernel's process-table
/// range (macOS kern.maxproc is 4000; POSIX never allocates pids beyond
/// PID_MAX), so kill(pid, 0) reports ESRCH forever. No child process is
/// spawned on purpose -- this suite's CTest ENVIRONMENT rewrites PATH in a
/// Windows-only `;`-separated form, so PATH-based lookups are not reliable
/// here (and a dead owner is all the recovery detector needs).
qint64 deadPidFixture()
{
#ifdef Q_OS_WIN
    // Windows has no kill(pid, 0): take the pid of a process that has
    // already exited (cmd.exe resolution uses the corrected PATH there).
    QProcess process;
    process.start(QStringLiteral("cmd.exe"),
                  {QStringLiteral("/c"), QStringLiteral("exit"), QStringLiteral("0")});
    if (!process.waitForStarted(5000))
        return -1;
    const qint64 pid = process.processId();
    if (!process.waitForFinished(5000))
        process.kill();
    return pid;
#else
    for (qint64 pid = 4000000; pid < 4000100; ++pid)
    {
        errno = 0;
        if (::kill(static_cast<pid_t>(pid), 0) != 0 && errno == ESRCH)
            return pid;
    }
    return -1;
#endif
}

/// Simulate the on-disk state an unclean exit leaves behind: session marker
/// + non-empty recovery snapshot under recoveryDir.
bool writeUncleanSession(const QString &recoveryDir, qint64 pid, const QString &originalProject)
{
    QDir().mkpath(recoveryDir);
    QJsonObject obj;
    obj.insert(QStringLiteral("pid"), static_cast<double>(pid));
    obj.insert(QStringLiteral("timestamp"),
               QStringLiteral("2026-12-14T09:00:00"));
    obj.insert(QStringLiteral("originalProjectPath"), originalProject);
    obj.insert(QStringLiteral("recoveryPath"),
               recoveryDir + QStringLiteral("/recovery_latest.3mf"));
    const QByteArray marker =
        QJsonDocument(obj).toJson(QJsonDocument::Compact);
    if (!writeRawFile(recoveryDir + QStringLiteral("/session.json"), marker))
        return false;
    return writeRawFile(recoveryDir + QStringLiteral("/recovery_latest.3mf"),
                        QByteArrayLiteral("<3mf/>recovered</3mf>"));
}

} // namespace

class ServiceSeamTests : public QObject
{
    Q_OBJECT

private slots:
#if defined(HAS_LIBSLIC3R) && (defined(__APPLE__) || defined(_WIN32))
  // Exercise both directions through the pinned engine and the actual
  // linked OpenVDB library, including its static dependencies on Windows.
  void openVdbEngineMeshRoundTrip()
  {
    const auto grid = Slic3r::mesh_to_grid(Slic3r::its_make_cube(12., 12., 12.));
    QVERIFY(grid);
    QVERIFY(grid->activeVoxelCount() > 0);
    const auto mesh = Slic3r::grid_to_mesh(*grid);
    QVERIFY(!mesh.indices.empty());
    QVERIFY(!mesh.vertices.empty());
    const auto box = Slic3r::bounding_box(mesh);
    for (int axis = 0; axis < 3; ++axis)
      QVERIFY(std::abs(box.size()[axis] - 12.) < 1.);
  }
#endif

    // ── 注入缝：mock 实现接口 + 消费面向接口 ──
    void deviceMockServesThroughDataPlaneInterface();
    void cloudMockServesThroughDataPlaneInterface();
    void fakeInjectsThroughInterfaceAndDrivesSendContract();

    // ── X1 真发送链路 provenance 契约 ──
    void demoEntriesNeverBecomeRealSendTargets();
    void realDeviceWithoutMqttNeverFakesPrinting();

    // ── MQTT TLS（上游式 8883） ──
    void mqttBrokerUriTlsByDefault();

    // ── 相机流事件驱动 + 协作取消 ──
    void cameraEventDrivenUnreachableRtspGoesError();
    void cameraUnsupportedSourceIsExplicitErrorNotFakeStreaming();
    void cameraHttpResponseWithoutVideoDoesNotStartStreaming();
    void cameraStreamStopIsCooperative();

    // ── 单实例守卫（QLocalServer 本地套接字） ──
    void singleInstanceBypassIsExplicitlyFlagged();
    void singleInstanceGuardForwardsPathsToPrimary();

    // ── 切片进度节流(2026-12-19 ASan 确认的 TBB 并发 set_status 竞态回归锁) ──
#if defined(HAS_LIBSLIC3R)
    void sliceProgressThrottleKeepsContractUnderConcurrentEngineCallbacks();
#endif

    // ── 崩溃恢复 AutoSaveService（异步快照 + 会话标记 + 恢复检测） ──
    void autoSaveDispatchesCaptureAndAtomicallyPromotesSnapshot();
    void autoSaveSkipsInactiveProjectAndCleansRefusedDispatch();
    void autoSaveIsolatesAndClaimsDrafts_data();
    void autoSaveIsolatesAndClaimsDrafts();
    void recoveryReclaimsCrashedWriter();
    void pendingRecoveryOnlyAfterUncleanExitWithSnapshot();
    void pendingRecoveryRestoreAndDiscardLifecycle();
    void recoveryWaitsForTheMatchingLoadResult();
    void recoveredDraftSurvivesAnotherExitBeforeFirstTimer();

#if defined(HAS_LIBSLIC3R)
    // ── PRESET-09：耗材回抽覆盖（nullable 动态类型 / nil / 0 / 错误输入 / 多槽位顺序） ──
    void meshBoundsMatchUpstreamVertexScan();
    void filamentRetractOverridesPreserveNullableTypesNilZeroAndRejectInvalid();
    void multiSlotFilamentRetractOverridesPreserveNilSlotsAndOrder();
    // ── 官方 OrcaSlicer 预设包互通（export/import 双向 + 脚本剥离安全面） ──
    void orcaBundleRoundTripSurvivesZipSchemaAndValues();
    void orcaImportStripsPostProcessScripts();
    // ── §6 重切片：干净盘面二次切片复用 / 配置变更强制重算 ──
    void resliceAfterConfigChangeRecomputesGCode();
#endif
};

void ServiceSeamTests::deviceMockServesThroughDataPlaneInterface()
{
    DeviceServiceMock device;
    IDeviceDataPlane *plane = &device;  // 面向接口消费

    // 设备清单
    QVERIFY(plane->deviceCount() > 0);
    const QVariantMap dev = plane->deviceAt(0);
    QVERIFY2(dev.contains(QStringLiteral("demo")),
             "deviceAt must carry the X1 demo provenance key");
    QCOMPARE(dev.value(QStringLiteral("demo")).toBool(), true);  // 种子条目 = 演示
    QVERIFY(plane->isDemoDevice(0));

    // 凭据面
    QVERIFY(plane->selectedDeviceAccessCode().isEmpty());
    plane->selectDevice(0);
    plane->setSelectedDeviceAccessCode(QStringLiteral("CODE1"), 8883);
    QCOMPARE(plane->selectedDeviceAccessCode(), QStringLiteral("CODE1"));
    QCOMPARE(plane->selectedDeviceMqttPort(), 8883);

    // 遥测面（Bambu report 信封 → 字段）
    const QString report = QStringLiteral(
        "{\"print\":{\"gcode_state\":\"running\",\"mc_percent\":42,"
        "\"bed_temper\":55,\"total_layer_num\":120,\"layer_num\":7,"
        "\"mc_remaining_time\":90}}");
    QVERIFY(plane->applyMqttReportPayload(report, 0));
    QCOMPARE(plane->selectedDeviceStatus(), QStringLiteral("printing"));
    QCOMPARE(plane->selectedDeviceBedTemperature(), 55);
    QCOMPARE(plane->selectedDeviceTotalLayerNum(), 120);
    QCOMPARE(plane->selectedDeviceCurrentLayerNum(), 7);
    QCOMPARE(plane->selectedDeviceRemainingTime(), 90);

    // 手动添加 = 真实条目（demo=false）
    QVERIFY(plane->addManualDevice(QStringLiteral("MyPrinter"),
                                   QStringLiteral("10.0.0.9"),
                                   QStringLiteral("CODE2")));
    const int manualIdx = plane->deviceCount() - 1;
    QVERIFY2(!plane->isDemoDevice(manualIdx),
             "manually added device is a real target, not a demo entry");
    QCOMPARE(plane->deviceAt(manualIdx).value(QStringLiteral("demo")).toBool(), false);
}

void ServiceSeamTests::cloudMockServesThroughDataPlaneInterface()
{
    CloudServiceMock cloud;
    ICloudDataPlane *plane = &cloud;  // 面向接口消费

    QVERIFY(!plane->loggedIn());
    QSignalSpy failedSpy(plane, &ICloudDataPlane::loginFailed);
    QVERIFY(failedSpy.isValid());
    plane->login(QString(), QString());  // 空凭据 → 同步 loginFailed
    QCOMPARE(failedSpy.count(), 1);

    plane->login(QStringLiteral("alice"), QStringLiteral("pw"));
    QTRY_COMPARE_WITH_TIMEOUT(plane->loggedIn(), true, 5000);
    QCOMPARE(plane->userName(), QStringLiteral("alice"));
    QVERIFY(plane->boundDeviceCount() > 0);
    const QVariantMap bound = plane->boundDeviceAt(0);
    QVERIFY(bound.contains(QStringLiteral("sn")));
    QVERIFY(bound.contains(QStringLiteral("online")));

    plane->syncPresets();
    QCOMPARE(plane->syncing(), true);
    QTRY_COMPARE_WITH_TIMEOUT(plane->syncing(), false, 5000);

    plane->logout();
    QVERIFY(!plane->loggedIn());
    QCOMPARE(plane->boundDeviceCount(), 0);
}

void ServiceSeamTests::fakeInjectsThroughInterfaceAndDrivesSendContract()
{
    FakeDeviceDataPlane fake;
    IDeviceDataPlane *plane = &fake;

    // 信号经接口基类 PMF 连接（非虚、moc 在基类生成发射点）——注入缝的
    // 消费面与生产 mock 完全一致。
    QSignalSpy startedSpy(plane, &IDeviceDataPlane::sendPrintUploadStarted);
    QSignalSpy progressSpy(plane, &IDeviceDataPlane::sendPrintUploadProgress);
    QSignalSpy succeededSpy(plane, &IDeviceDataPlane::sendPrintSucceeded);
    QVERIFY(startedSpy.isValid() && progressSpy.isValid() && succeededSpy.isValid());

    QVERIFY(plane->sendPrintViaFtp(0, QStringLiteral("fake:/job.gcode")));
    QCOMPARE(startedSpy.count(), 1);
    QCOMPARE(progressSpy.count(), 1);
    QCOMPARE(progressSpy.at(0).at(0).toInt(), 50);
    QCOMPARE(succeededSpy.count(), 1);

    plane->cancelSendPrint();
    QVERIFY(static_cast<FakeDeviceDataPlane *>(plane)->cancelledRequested);
}

void ServiceSeamTests::demoEntriesNeverBecomeRealSendTargets()
{
    DeviceServiceMock device;
    QSignalSpy failedSpy(&device, &DeviceServiceMock::sendPrintFailed);
    QSignalSpy succeededSpy(&device, &DeviceServiceMock::sendPrintSucceeded);
    QSignalSpy devicesSpy(&device, &DeviceServiceMock::devicesChanged);
    QVERIFY(failedSpy.isValid() && succeededSpy.isValid() && devicesSpy.isValid());

    device.selectDevice(0);
    QVERIFY(device.isDemoDevice(0));  // 种子条目（192.168.1.100 等）
    const QString statusBefore = device.selectedDeviceStatus();
    const int devicesEventsBefore = devicesSpy.count();

    // demo 条目在一切链路检查之前拒绝——绝不成为 FTP/MQTT 目标 host
    QVERIFY(!device.sendPrintViaFtp(0, QStringLiteral("/tmp/owzx_x1_demo.gcode")));
    QCOMPARE(failedSpy.count(), 1);
    QVERIFY2(failedSpy.at(0).at(0).toString().contains(QStringLiteral("演示")),
             "refusal reason must disclose the demo provenance");
    QCOMPARE(succeededSpy.count(), 0);
    QCOMPARE(devicesSpy.count() - devicesEventsBefore, 0);
    QCOMPARE(device.selectedDeviceStatus(), statusBefore);
    QVERIFY(!device.sendPrintInFlight());

    // 二次尝试同样拒绝且不残留半开状态
    QVERIFY(!device.sendPrintViaFtp(0, QString()));
    QCOMPARE(failedSpy.count(), 2);
    QCOMPARE(device.selectedDeviceStatus(), statusBefore);
}

void ServiceSeamTests::realDeviceWithoutMqttNeverFakesPrinting()
{
    DeviceServiceMock device;
    QSignalSpy failedSpy(&device, &DeviceServiceMock::sendPrintFailed);
    QVERIFY(failedSpy.isValid());

    // 手动添加真实打印机（真实 IP + access code），扫描后转 idle/online
    QVERIFY(device.addManualDevice(QStringLiteral("RealPrinter"),
                                   QStringLiteral("10.0.0.20"),
                                   QStringLiteral("CODE")));
    const int idx = device.deviceCount() - 1;
    QVERIFY(!device.isDemoDevice(idx));
    device.scanDevices();
    device.selectDevice(idx);
    QCOMPARE(device.selectedDeviceStatus(), QStringLiteral("idle"));

    // 设备状态事件基线在 setup 之后取样（addManualDevice/scanDevices 本身
    // 合法地发 devicesChanged；下面的断言只看 startPrint 是否翻状态）
    QSignalSpy devicesSpy(&device, &DeviceServiceMock::devicesChanged);
    QVERIFY(devicesSpy.isValid());

    // 真实设备 + MQTT 未连接：绝不动 mock 打印兜底——发可读失败，状态不动
    device.startPrint(idx, QStringLiteral("/tmp/owzx_x1_real.gcode"));
    QCOMPARE(failedSpy.count(), 1);
    QVERIFY(!failedSpy.at(0).at(0).toString().isEmpty());
    QCOMPARE(device.selectedDeviceStatus(), QStringLiteral("idle"));
    QCOMPARE(devicesSpy.count(), 0);

    // 对照组：demo 设备的显式演示兜底保持（U11 演示语义不回退）
    device.selectDevice(0);
    device.startPrint(0, QString());
    QCOMPARE(device.selectedDeviceStatus(), QStringLiteral("printing"));
}

void ServiceSeamTests::mqttBrokerUriTlsByDefault()
{
    using owzx::MqttClient;
    // 上游 LAN 发送链默认 SSL（PrintJob.hpp:77 m_local_use_ssl{true}）——
    // 8883（及一切非 1883 端口）必须走 ssl://
    QCOMPARE(MqttClient::buildBrokerUri(QStringLiteral("192.168.1.3"), 8883),
             QStringLiteral("ssl://192.168.1.3:8883"));
    QCOMPARE(MqttClient::buildBrokerUri(QStringLiteral("printer.lan"), 990),
             QStringLiteral("ssl://printer.lan:990"));
    // 1883 = 显式明文遗留例外
    QCOMPARE(MqttClient::buildBrokerUri(QStringLiteral("192.168.1.3"), 1883),
             QStringLiteral("tcp://192.168.1.3:1883"));
}

void ServiceSeamTests::cameraEventDrivenUnreachableRtspGoesError()
{
    CameraService camera;
    ICameraStreamService *cs = &camera;  // 面向接口消费

    QList<int> seq;
    connect(&camera, &CameraService::streamStatusChanged, &camera,
            [&camera, &seq]() { seq.append(camera.streamStatus()); });

    QCOMPARE(cs->streamStatus(), 0);  // Disconnected
    cs->updateForDevice(QStringLiteral("192.0.2.77"), true);  // TEST-NET 不可达
    QVERIFY(cs->cameraAvailable());

    // 启动即 Connecting（唯一同步发射）；终态由解码事件决定
    cs->startStream();
    QCOMPARE(seq, QList<int>{1});

    // 不可达 RTSP → Error 终态（stimeout 5s，QTRY 裕度覆盖 CI 负载）
    QTRY_COMPARE_WITH_TIMEOUT(cs->streamStatus(), 4, 12000);
    QVERIFY2(!seq.contains(3), "never fake Streaming(3) without a real stream");
    QCOMPARE(seq.first(), 1);
    QCOMPARE(seq.last(), 4);
    QVERIFY(!cs->errorMessage().isEmpty());

    // stopStream 协作取消：及时回 Disconnected
    cs->stopStream();
    QCOMPARE(cs->streamStatus(), 0);
}

void ServiceSeamTests::cameraUnsupportedSourceIsExplicitErrorNotFakeStreaming()
{
    CameraService camera;
    ICameraStreamService *cs = &camera;

    cs->updateForDevice(QStringLiteral("192.0.2.78"), true);
    camera.setCameraUrl(QStringLiteral("file:///not-a-camera"));
    cs->startStream();
    // Local files must be rejected synchronously before starting a decoder.
    QCOMPARE(cs->streamStatus(), 4);
    QVERIFY(!cs->errorMessage().isEmpty());
    cs->stopStream();
    QCOMPARE(cs->streamStatus(), 0);
}

void ServiceSeamTests::cameraHttpResponseWithoutVideoDoesNotStartStreaming()
{
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    bool requested = false;
    connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto *socket = server.nextPendingConnection();
        connect(socket, &QTcpSocket::readyRead, socket, [socket, &requested] {
            if (!socket->canReadLine()) return;
            requested = socket->readLine().startsWith("GET /stream ");
            socket->readAll();
            socket->write("HTTP/1.1 404 Not Found\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
            socket->disconnectFromHost();
        });
    });
    QList<int> transitions;
    CameraService camera;
    connect(&camera, &CameraService::streamStatusChanged, &camera,
            [&] { transitions.append(static_cast<int>(camera.streamStatus())); });
    camera.setCameraUrl(QStringLiteral("http://127.0.0.1:%1/stream").arg(server.serverPort()));
    camera.startStream();
    QCOMPARE(transitions, QList<int>{1});
    QTRY_COMPARE_WITH_TIMEOUT(static_cast<int>(camera.streamStatus()), 4, 12000);
    QVERIFY(requested);
    QVERIFY(!transitions.contains(3));
    QVERIFY(!camera.errorMessage().isEmpty());
    camera.stopStream();
    QCOMPARE(static_cast<int>(camera.streamStatus()), 0);
}

void ServiceSeamTests::cameraStreamStopIsCooperative()
{
    owzx::CameraStream stream;
    stream.setUrl(QStringLiteral("rtsp://192.0.2.9:8554/live"));
    QElapsedTimer timer;
    timer.start();
    stream.startStream();
    stream.stopStream();
    // 协作取消（interrupt callback 中断 avformat_open_input 阻塞）应在
    // wait(3000) 上限内汇合，绝不 terminate 强杀
    QVERIFY2(timer.elapsed() < 8000,
             qPrintable(QStringLiteral("stopStream took %1 ms; cooperative "
                                       "cancel should abort blocking IO")
                            .arg(timer.elapsed())));
    QVERIFY(!stream.isRunning());
}

// ── 单实例守卫（QLocalServer 本地套接字） ──

void ServiceSeamTests::singleInstanceBypassIsExplicitlyFlagged()
{
    // The explicit escape hatch (CLI/env) must disable the guard so parallel
    // CTest runs and deliberately-launched second copies never fight over the
    // socket.
    qputenv("OWZX_ALLOW_MULTIPLE_INSTANCES", "1");
    QVERIFY(SingleInstanceGuard::shouldBypass());
    qunsetenv("OWZX_ALLOW_MULTIPLE_INSTANCES");
    // After clearing the flag the guard falls back to the platform probe
    // (offscreen/test platforms bypass too), so only the flag path is
    // asserted here -- never its inverse.
}

void ServiceSeamTests::singleInstanceGuardForwardsPathsToPrimary()
{
    const QString previousName = QCoreApplication::applicationName();
    const QString name = QStringLiteral("ipc-%1").arg(QCoreApplication::applicationPid());
    QCoreApplication::setApplicationName(name);
    QList<QStringList> deliveries;
    const auto cleanup = qScopeGuard([&] {
        SingleInstanceGuard::setPathHandler(nullptr);
        SingleInstanceGuard::stopPrimary();
        SingleInstanceGuard::takeForwardedPaths();
        QCoreApplication::setApplicationName(previousName);
    });

    QVERIFY2(SingleInstanceGuard::tryBecomePrimary(),
             "the first instance must own the socket");
    QVERIFY2(!SingleInstanceGuard::tryBecomePrimary(),
             "a second primary in the same process must be refused");
    QVERIFY2(SingleInstanceGuard::isAnotherInstanceAlive(),
             "the live primary must answer probes");

    // Keep the primary's event loop running while the secondary waits for
    // receipt. A synchronous in-thread sender starves Windows pipe reads.
    QProcess secondary;
    secondary.setProgram(QCoreApplication::applicationFilePath());
    const QStringList queued{QStringLiteral("/tmp/a.3mf"), QStringLiteral("/tmp/b.3mf")};
    secondary.setArguments(QStringList{QStringLiteral("--forward-paths"), name} + queued);
    secondary.start();
    QVERIFY2(secondary.waitForStarted(), qPrintable(secondary.errorString()));
    QTRY_COMPARE_WITH_TIMEOUT(secondary.state(), QProcess::NotRunning, 15000);
    QCOMPARE(secondary.exitStatus(), QProcess::NormalExit);
    QCOMPARE(secondary.exitCode(), 0);

    // The secondary has already exited. Installing the handler must drain
    // the queued batch synchronously, even without another event-loop turn.
    SingleInstanceGuard::setPathHandler(
        [&](const QStringList &paths) { deliveries.append(paths); });
    QCOMPARE(deliveries, QList<QStringList>{queued});

    const QStringList live{QStringLiteral("C:\\models\\part \u96f6.3mf")};
    secondary.setArguments(QStringList{QStringLiteral("--forward-paths"), name} + live);
    secondary.start();
    QVERIFY2(secondary.waitForStarted(), qPrintable(secondary.errorString()));
    QTRY_COMPARE_WITH_TIMEOUT(secondary.state(), QProcess::NotRunning, 15000);
    QCOMPARE(secondary.exitStatus(), QProcess::NormalExit);
    QCOMPARE(secondary.exitCode(), 0);
    QCOMPARE(deliveries, (QList<QStringList>{queued, live}));

    // A complete JSON value without its terminator is still a partial frame.
    QLocalSocket client;
    client.connectToServer(SingleInstanceGuard::socketName());
    QVERIFY(client.waitForConnected());
    const QStringList split{QStringLiteral("/tmp/c.3mf")};
    const QByteArray json = QJsonDocument(QJsonArray::fromStringList(split)).toJson(QJsonDocument::Compact);
    QCOMPARE(client.write(json), json.size());
    QTRY_COMPARE(client.bytesToWrite(), 0);
    QCOMPARE(deliveries.size(), 2);
    QCOMPARE(client.write("\n"), 1);
    QTRY_COMPARE(deliveries, (QList<QStringList>{queued, live, split}));
    QTRY_COMPARE(client.bytesAvailable(), 1);
    QCOMPARE(client.readAll(), QByteArrayLiteral("+"));

    // Invalid batches must not open a subset of their paths or get a receipt.
    QLocalSocket invalid;
    invalid.connectToServer(SingleInstanceGuard::socketName());
    QVERIFY(invalid.waitForConnected());
    const QByteArray malformed = QByteArrayLiteral("[\"/tmp/invalid.stl\",42]\n");
    QCOMPARE(invalid.write(malformed), malformed.size());
    QTRY_COMPARE(invalid.state(), QLocalSocket::UnconnectedState);
    QCOMPARE(invalid.bytesAvailable(), 0);
    QCOMPARE(deliveries.size(), 3);

    SingleInstanceGuard::stopPrimary();
    QTRY_COMPARE(client.state(), QLocalSocket::UnconnectedState);
    QVERIFY(!SingleInstanceGuard::isAnotherInstanceAlive());
    QVERIFY(!SingleInstanceGuard::forwardPaths(live));
    QVERIFY(SingleInstanceGuard::takeForwardedPaths().isEmpty());
}

// ── 崩溃恢复 AutoSaveService ──

void ServiceSeamTests::autoSaveDispatchesCaptureAndAtomicallyPromotesSnapshot()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString recoveryDir = dir.path() + QStringLiteral("/recovery");

    int captures = 0;
    QString dispatchedTo;
    AutoSaveService svc(recoveryDir, 1,
                        []() { return true; },
                        [&](const QString &destPath) {
                            ++captures;
                            dispatchedTo = destPath;
                            return writeRawFile(
                                destPath,
                                "ROUND-" + QByteArray::number(captures));
                        },
                        [](const QString &, AutoSaveService::RestoreDone done) { done(true); },
                        []() { return QStringLiteral("/projects/demo.3mf"); });

    svc.requestCapture();
    QCOMPARE(captures, 1);
    const auto snapshot = svc.recoveryFilePath();
    QCOMPARE(dispatchedTo, snapshot + QStringLiteral(".tmp"));
    QVERIFY(!QFile::exists(snapshot));
    svc.onCaptureFinished(true, dispatchedTo);
    QCOMPARE(readRawFile(snapshot), QByteArrayLiteral("ROUND-1"));
    QVERIFY(!QFile::exists(dispatchedTo));
    const auto sessionPath = svc.sessionFilePath();
    const auto previousMarker = readRawFile(sessionPath);
    QVERIFY(!previousMarker.isEmpty());

    svc.requestCapture();
    QCOMPARE(captures, 2);
    QCOMPARE(dispatchedTo, snapshot + QStringLiteral(".tmp"));
    // The writer's temp file must not replace the live snapshot before the
    // completion bridge runs (a torn write must never look recoverable).
    QCOMPARE(readRawFile(snapshot), QByteArrayLiteral("ROUND-1"));

    // Foreign completions (manual save / auto-backup snapshots) are ignored.
    svc.onCaptureFinished(true, recoveryDir + QStringLiteral("/foreign.3mf"));
    QCOMPARE(readRawFile(snapshot), QByteArrayLiteral("ROUND-1"));
    QCOMPARE(readRawFile(sessionPath), previousMarker);

    svc.onCaptureFinished(true, dispatchedTo);
    QCOMPARE(readRawFile(snapshot), QByteArrayLiteral("ROUND-2"));
    QVERIFY2(!QFile::exists(dispatchedTo), "the .tmp must be promoted away");

    QVERIFY2(QFile::exists(sessionPath),
             "a finished capture must record the session marker");
    const QJsonObject marker =
        QJsonDocument::fromJson(readRawFile(sessionPath)).object();
    QCOMPARE(static_cast<qint64>(marker.value(QStringLiteral("pid")).toDouble()),
             QCoreApplication::applicationPid());
    QCOMPARE(marker.value(QStringLiteral("originalProjectPath")).toString(),
             QStringLiteral("/projects/demo.3mf"));
    QCOMPARE(marker.value(QStringLiteral("recoveryPath")).toString(), snapshot);
    QVERIFY(!marker.value(QStringLiteral("timestamp")).toString().isEmpty());

    svc.requestCapture();
    QCOMPARE(captures, 3);
    svc.removeSession();
    svc.onCaptureFinished(true, dispatchedTo);
    QVERIFY(!QFile::exists(snapshot));
    QVERIFY(!QFile::exists(sessionPath));
    QVERIFY(!QFile::exists(dispatchedTo));
}

void ServiceSeamTests::autoSaveSkipsInactiveProjectAndCleansRefusedDispatch()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString recoveryDir = dir.path() + QStringLiteral("/recovery");

    // Not dirty / no objects: nothing is dispatched, nothing is written.
    int captures = 0;
    AutoSaveService idle(recoveryDir, 1,
                         []() { return false; },
                         [&](const QString &) { ++captures; return true; },
                         nullptr, nullptr);
    idle.requestCapture();
    QCOMPARE(captures, 0);
    QVERIFY(!QFile::exists(idle.sessionFilePath()));

    // Dispatch refusal (busy save / no model): the temp is removed, nothing
    // is promoted and no marker appears -- and the service is NOT stuck
    // "in flight", so the next tick retries.
    int dispatches = 0;
    QString lastDest;
    bool refuseNext = true;
    AutoSaveService refused(recoveryDir, 1,
                            []() { return true; },
                            [&](const QString &destPath) {
                                ++dispatches;
                                lastDest = destPath;
                                if (refuseNext)
                                {
                                    refuseNext = false;
                                    return false;
                                }
                                return writeRawFile(destPath, QByteArrayLiteral("ROUND-1"));
                            },
                            nullptr, nullptr);
    refused.requestCapture();
    QCOMPARE(dispatches, 1);
    QVERIFY(!QFile::exists(lastDest));
    QVERIFY(!QFile::exists(refused.sessionFilePath()));

    refused.requestCapture();
    QVERIFY2(dispatches == 2, "a refused dispatch must be retried, not latched");
    refused.onCaptureFinished(true, lastDest);
    QCOMPARE(readRawFile(refused.recoveryFilePath()), QByteArrayLiteral("ROUND-1"));
    QVERIFY(QFile::exists(refused.sessionFilePath()));
}

void ServiceSeamTests::autoSaveIsolatesAndClaimsDrafts_data()
{
    QTest::addColumn<QString>("marker");
    QTest::newRow("unclean-exit") << QStringLiteral("valid");
    QTest::newRow("missing-marker") << QStringLiteral("missing");
    QTest::newRow("torn-marker") << QStringLiteral("corrupt");
}

void ServiceSeamTests::autoSaveIsolatesAndClaimsDrafts()
{
    QFETCH(QString, marker);
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QString snapshot, session;
    {
        const auto active = [] { return true; };
        QString tmpA, tmpB;
        AutoSaveService a(root.path(), 1, active, [&](const QString &path) {
            tmpA = path;
            return writeRawFile(path, "draft A");
        });
        AutoSaveService b(root.path(), 1, active, [&](const QString &path) {
            tmpB = path;
            return writeRawFile(path, "draft B");
        });
        a.requestCapture();
        b.requestCapture();
        QVERIFY(a.recoveryDir() != b.recoveryDir());
        for (const auto &dir : {a.recoveryDir(), b.recoveryDir()}) {
            QCOMPARE(QFileInfo(dir).absolutePath(), root.path());
            QVERIFY(QFileInfo(dir).fileName().startsWith("session-"));
        }
        QCOMPARE(readRawFile(tmpA), QByteArray("draft A"));
        QCOMPARE(readRawFile(tmpB), QByteArray("draft B"));
        b.onCaptureFinished(true, tmpB);
        a.onCaptureFinished(true, tmpA);
        snapshot = b.recoveryFilePath();
        session = b.sessionFilePath();
        QCOMPARE(readRawFile(a.recoveryFilePath()), QByteArray("draft A"));
        const auto savedMarker = readRawFile(session);
        QVERIFY(!savedMarker.isEmpty());
        const auto retired = a.recoveryFilePath();
        a.removeSession();
        QVERIFY(!QFile::exists(retired));
        QCOMPARE(readRawFile(snapshot), QByteArray("draft B"));
        QCOMPARE(readRawFile(session), savedMarker);
        AutoSaveService observer(root.path());
        observer.checkPendingRecovery();
        QVERIFY(!observer.hasPendingRecovery());
    }

    // The previous owner has released its lock without orderly cleanup.
    if (marker == "missing") {
        QVERIFY(QFile::remove(session));
    } else if (marker == "corrupt") {
        QVERIFY(writeRawFile(session, "{"));
    } else {
        const auto dead = deadPidFixture();
        QVERIFY(dead > 0);
        auto record = QJsonDocument::fromJson(readRawFile(session)).object();
        record.insert("pid", dead);
        QVERIFY(writeRawFile(session, QJsonDocument(record).toJson()));
    }
    QByteArray restored;
    AutoSaveService claimant(root.path(), 1, nullptr, nullptr,
                             [&](const QString &path, AutoSaveService::RestoreDone done) {
                                 restored = readRawFile(path);
                                 done(!restored.isEmpty());
                             });
    AutoSaveService other(root.path());
    claimant.checkPendingRecovery();
    QVERIFY(claimant.hasPendingRecovery());
    QCOMPARE(claimant.recoveryFilePath(), snapshot);
    other.checkPendingRecovery();
    QVERIFY(!other.hasPendingRecovery());
    other.removeSession();
    QCOMPARE(readRawFile(snapshot), QByteArray("draft B"));
    claimant.restorePendingRecovery();
    QCOMPARE(restored, QByteArray("draft B"));
    QVERIFY(!claimant.hasPendingRecovery());
    other.checkPendingRecovery();
    QVERIFY(!other.hasPendingRecovery());
    QCOMPARE(readRawFile(snapshot), restored);
    claimant.removeSession();
    QVERIFY(!QFile::exists(snapshot));
    QVERIFY(!QFile::exists(session));
}

void ServiceSeamTests::recoveryReclaimsCrashedWriter()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QProcess child;
    child.start(QCoreApplication::applicationFilePath(), {"--capture-and-exit", root.path()});
    QVERIFY(child.waitForFinished(10000));
    QCOMPARE(child.exitStatus(), QProcess::NormalExit);
    QCOMPARE(child.exitCode(), 0);
    AutoSaveService next(root.path());
    next.checkPendingRecovery();
    QVERIFY(next.hasPendingRecovery());
    QCOMPARE(readRawFile(next.recoveryFilePath()), QByteArray("draft"));
    next.discardPendingRecovery();
}

void ServiceSeamTests::pendingRecoveryOnlyAfterUncleanExitWithSnapshot()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString recoveryDir = dir.path() + QStringLiteral("/recovery");

    AutoSaveService svc(recoveryDir);
    QSignalSpy spy(&svc, &AutoSaveService::crashRecoveryAvailable);

    // (a) Nothing on disk -> no recovery.
    svc.checkPendingRecovery();
    QVERIFY(!svc.hasPendingRecovery());
    QCOMPARE(spy.count(), 0);

    // (b) Marker written by a STILL-LIVE owner (our own pid) -> not a crash.
    QDir().mkpath(recoveryDir);
    QVERIFY(writeUncleanSession(recoveryDir, QCoreApplication::applicationPid(),
                                QStringLiteral("/projects/demo.3mf")));
    svc.checkPendingRecovery();
    QVERIFY2(!svc.hasPendingRecovery(),
             "a live owner must never be treated as a crash recovery");

    svc.removeSession();
    QVERIFY(QFile::exists(svc.sessionFilePath()));

    // (c) Dead owner but no usable snapshot -> nothing to restore.
    const qint64 deadPid = deadPidFixture();
    QVERIFY2(deadPid > 0, "must obtain a dead pid fixture");
    QVERIFY(writeUncleanSession(recoveryDir, deadPid,
                                QStringLiteral("/projects/demo.3mf")));
    QVERIFY(writeRawFile(recoveryDir + QStringLiteral("/recovery_latest.3mf"),
                         QByteArray()));
    svc.checkPendingRecovery();
    QVERIFY2(!svc.hasPendingRecovery(),
             "a marker without a snapshot must not offer recovery");

    // (d) Dead owner + non-empty snapshot -> pending recovery, emitted once,
    // with a summary the recovery dialog can render.
    QVERIFY(writeRawFile(recoveryDir + QStringLiteral("/recovery_latest.3mf"),
                         QByteArrayLiteral("<3mf/>recovered</3mf>")));
    svc.checkPendingRecovery();
    QVERIFY2(svc.hasPendingRecovery(),
             "an unclean exit with a snapshot must offer recovery");
    QCOMPARE(spy.count(), 1);
    svc.checkPendingRecovery(); // detection is one-shot: no re-notify
    QCOMPARE(spy.count(), 1);

    const QVariantMap summary = svc.recoveryProjectSummary().toMap();
    QCOMPARE(summary.value(QStringLiteral("originalName")).toString(),
             QStringLiteral("demo.3mf"));
    QCOMPARE(summary.value(QStringLiteral("recoveryPath")).toString(),
             recoveryDir + QStringLiteral("/recovery_latest.3mf"));
    QCOMPARE(summary.value(QStringLiteral("timestamp")).toString(),
             QStringLiteral("2026-12-14T09:00:00"));
}

void ServiceSeamTests::recoveredDraftSurvivesAnotherExitBeforeFirstTimer()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto dead = deadPidFixture();
    QVERIFY(dead > 0);
    QVERIFY(writeUncleanSession(dir.path(), dead, QStringLiteral("/projects/demo.3mf")));
    AutoSaveService next(dir.path());
    const auto original = readRawFile(next.recoveryFilePath());
    QProcess child;
    child.start(QCoreApplication::applicationFilePath(),
                {QStringLiteral("--restore-once"), dir.path()});
    QVERIFY(child.waitForStarted());
    const auto pid = child.processId();
    QVERIFY(child.waitForFinished(10000));
    QCOMPARE(child.exitStatus(), QProcess::NormalExit);
    QCOMPARE(child.exitCode(), 0);

    // No intervening capture, marker rewrite by the test, or orderly cleanup.
    next.checkPendingRecovery();
    QVERIFY(next.hasPendingRecovery());
    const auto marker = QJsonDocument::fromJson(readRawFile(next.sessionFilePath())).object();
    QCOMPARE(marker.value(QStringLiteral("pid")).toInteger(), pid);
    QCOMPARE(marker.value(QStringLiteral("timestamp")).toString(), QStringLiteral("2026-12-14T09:00:00"));
    QCOMPARE(marker.value(QStringLiteral("originalProjectPath")).toString(), QStringLiteral("/projects/demo.3mf"));
    QCOMPARE(readRawFile(next.recoveryFilePath()), original);
    next.discardPendingRecovery();
    QVERIFY(!QFile::exists(next.sessionFilePath()));
    QVERIFY(!QFile::exists(next.recoveryFilePath()));
}

void ServiceSeamTests::recoveryWaitsForTheMatchingLoadResult()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString recoveryDir = dir.path() + QStringLiteral("/recovery");
    const auto pid = deadPidFixture();
    QVERIFY(pid > 0);
    QVERIFY(writeUncleanSession(recoveryDir, pid, QStringLiteral("/projects/demo.3mf")));
    QList<AutoSaveService::RestoreDone> attempts;
    int captures = 0;
    AutoSaveService svc(recoveryDir, 1, [] { return true; },
                        [&](const QString &) { ++captures; return true; },
                        [&](const QString &, AutoSaveService::RestoreDone done) { attempts.append(done); });
    svc.checkPendingRecovery();
    svc.restorePendingRecovery();
    svc.restorePendingRecovery();
    svc.discardPendingRecovery();
    svc.requestCapture();
    svc.removeSession();
    QCOMPARE(attempts.size(), 1);
    QCOMPARE(captures, 0);
    QVERIFY(svc.hasPendingRecovery());
    QVERIFY(QFile::exists(svc.sessionFilePath()));
    QVERIFY(QFile::exists(svc.recoveryFilePath()));
    QSignalSpy retry(&svc, &AutoSaveService::crashRecoveryAvailable);
    attempts.at(0)(false);
    QTRY_COMPARE(retry.count(), 1);
    svc.removeSession();
    QVERIFY(QFile::exists(svc.sessionFilePath()));
    svc.restorePendingRecovery();
    QCOMPARE(attempts.size(), 2);
    attempts.at(0)(true); // stale completion from the failed attempt
    QVERIFY(svc.hasPendingRecovery());
    QVERIFY(QFile::exists(svc.sessionFilePath()));
    attempts.at(1)(true);
    QVERIFY(!svc.hasPendingRecovery());
    QVERIFY(QFile::exists(svc.sessionFilePath()));
    svc.checkPendingRecovery();
    QVERIFY(!svc.hasPendingRecovery());
    svc.removeSession();
    QVERIFY(!QFile::exists(svc.recoveryFilePath()));
    QVERIFY(!QFile::exists(svc.sessionFilePath()));
}

void ServiceSeamTests::pendingRecoveryRestoreAndDiscardLifecycle()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString recoveryDir = dir.path() + QStringLiteral("/recovery");
    const qint64 deadPid = deadPidFixture();
    QVERIFY2(deadPid > 0, "must obtain a dead pid fixture");
    QVERIFY(writeUncleanSession(recoveryDir, deadPid,
                                QStringLiteral("/projects/demo.3mf")));

    {
        int restoreCalls = 0;
        QString restoredFrom;
        bool restoreSucceeds = false;
        AutoSaveService svc(recoveryDir, 1, nullptr, nullptr,
                            [&](const QString &path, AutoSaveService::RestoreDone done) {
                                ++restoreCalls;
                                restoredFrom = path;
                                done(restoreSucceeds);
                            },
                            []() { return QString(); });
        svc.checkPendingRecovery();
        QVERIFY(svc.hasPendingRecovery());

        // A failed restore keeps marker + snapshot so the user can retry.
        svc.restorePendingRecovery();
        QCOMPARE(restoreCalls, 1);
        QCOMPARE(restoredFrom, recoveryDir + QStringLiteral("/recovery_latest.3mf"));
        QVERIFY(svc.hasPendingRecovery());
        QVERIFY(QFile::exists(svc.sessionFilePath()));
        QVERIFY(QFile::exists(svc.recoveryFilePath()));

        // A successful restore consumes the prompt but keeps the dirty draft protected.
        restoreSucceeds = true;
        svc.restorePendingRecovery();
        QCOMPARE(restoreCalls, 2);
        QVERIFY(!svc.hasPendingRecovery());
        QVERIFY(QFile::exists(svc.sessionFilePath()));
        QVERIFY(svc.recoveryProjectSummary().toMap().isEmpty());
    }

    // Discard path: a fresh pending state is dropped together with every
    // recovery artifact.
    QVERIFY(writeUncleanSession(recoveryDir, deadPid,
                                QStringLiteral("/projects/demo.3mf")));
    AutoSaveService fresh(recoveryDir);
    fresh.checkPendingRecovery();
    QVERIFY(fresh.hasPendingRecovery());
    fresh.discardPendingRecovery();
    QVERIFY(!fresh.hasPendingRecovery());
    QVERIFY(!QFile::exists(fresh.sessionFilePath()));
    QVERIFY(!QFile::exists(fresh.recoveryFilePath()));
    QVERIFY(!QFile::exists(fresh.recoveryFilePath() + QStringLiteral(".tmp")));
}

#if defined(HAS_LIBSLIC3R)
void ServiceSeamTests::meshBoundsMatchUpstreamVertexScan()
{
    using namespace Slic3r;
    const TriangleMesh planar(std::vector<Vec3f>{{-3, 1, 2}, {4, 0, 2}, {1, 7, 2}},
                              std::vector<Vec3i32>{{0, 1, 2}});
    const auto solid = make_pyramid(3, 7);
    const TriangleMesh empty;
    for (const auto *mesh : {&planar, &solid, &empty}) {
        Transform3d matrix = Transform3d::Identity();
        matrix.translate(Vec3d(21, -73, 1));
        matrix.scale(Vec3d(-1.5, 2, 0.75));
        for (int pass = 0; pass < 3; ++pass) {
            if (pass == 1)
                matrix.linear()(0, 1) = 0.2;
            if (pass == 2)
                matrix.rotate(Eigen::AngleAxisd(0.7, Vec3d::UnitY()));
            const auto expected = mesh->transformed_bounding_box(matrix);
            const auto actual = OWzx::transformedMeshBounds(*mesh, matrix);
            QCOMPARE(actual.defined, expected.defined);
            if (expected.defined) {
                QVERIFY(actual.min.isApprox(expected.min, 1e-12));
                QVERIFY(actual.max.isApprox(expected.max, 1e-12));
            }
        }
    }
}

namespace {

QHash<QString, QVariant> makeMachineRetractBasePreset()
{
    return {
        {QStringLiteral("nozzle_diameter"), QVariantList{0.4}},
        {QStringLiteral("retraction_length"), QVariantList{0.8}},
        {QStringLiteral("retraction_speed"), QVariantList{40.0}},
        {QStringLiteral("deretraction_speed"), QVariantList{40.0}},
        {QStringLiteral("z_hop"), QVariantList{0.4}},
        {QStringLiteral("retract_length_toolchange"), QVariantList{2.0}},
        {QStringLiteral("retract_restart_extra_toolchange"), QVariantList{0.0}},
        {QStringLiteral("wipe_distance"), QVariantList{2.0}},
        {QStringLiteral("retract_before_wipe"), QStringList{QStringLiteral("70%")}},
        {QStringLiteral("retract_after_wipe"), QStringList{QStringLiteral("0%")}},
        {QStringLiteral("wipe"), QVariantList{true}},
        {QStringLiteral("retract_when_changing_layer"), QVariantList{false}},
        {QStringLiteral("z_hop_types"), QStringList{QStringLiteral("Auto Lift")}},
        {QStringLiteral("retract_lift_enforce"), QStringList{QStringLiteral("All Surfaces")}},
    };
}

Slic3r::DynamicPrintConfig resolveOverrideForKey(const Slic3r::DynamicPrintConfig &built,
                                                 const std::string &machineKey,
                                                 std::vector<int> filamentMapIndices,
                                                 Slic3r::t_config_option_keys *diffKeys = nullptr)
{
    Slic3r::DynamicPrintConfig overrides;
    Slic3r::t_config_option_keys localDiff;
    const Slic3r::ConfigOption *machineOpt = built.option(machineKey);
    const Slic3r::ConfigOption *filamentOpt = built.option("filament_" + machineKey);
    if (machineOpt && filamentOpt) {
        Slic3r::compute_filament_override_value(machineKey, machineOpt, machineOpt, filamentOpt,
                                                built, diffKeys ? *diffKeys : localDiff, overrides,
                                                filamentMapIndices);
    }
    return overrides;
}

} // namespace

void ServiceSeamTests::filamentRetractOverridesPreserveNullableTypesNilZeroAndRejectInvalid()
{
    // 1. Default / omitted filament overrides must never override machine retract params.
    {
        OWzx::SliceConfigInputs inputs;
        inputs.mergedPresetConfig = makeMachineRetractBasePreset();
        const auto built = OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs);
        const auto *machineLen = dynamic_cast<const Slic3r::ConfigOptionFloats *>(built.option("retraction_length"));
        const auto *machineSpd = dynamic_cast<const Slic3r::ConfigOptionFloats *>(built.option("retraction_speed"));
        QVERIFY(machineLen && machineLen->size() == 1);
        QVERIFY(machineSpd && machineSpd->size() == 1);
        QCOMPARE(machineLen->values.at(0), 0.8);
        QCOMPARE(machineSpd->values.at(0), 40.0);

        for (const std::string &key : Slic3r::filament_extruder_override_keys) {
            if (const Slic3r::ConfigOption *opt = built.option(key)) {
                QVERIFY2(opt->nullable(), key.c_str());
                const auto *vec = dynamic_cast<const Slic3r::ConfigOptionVectorBase *>(opt);
                QVERIFY2(vec && vec->size() >= 1 && vec->is_nil(0), key.c_str());
            }
        }
        Slic3r::t_config_option_keys diff;
        const auto resolved = resolveOverrideForKey(built, "retraction_length", {0}, &diff);
        QVERIFY(diff.empty());
        QVERIFY(!resolved.has("retraction_length"));
    }

    // 2. Explicit "nil" across all four nullable option families stays nil and leaves machine values intact.
    {
        OWzx::SliceConfigInputs inputs;
        inputs.mergedPresetConfig = makeMachineRetractBasePreset();
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_retraction_length"),
                                         QStringList{QStringLiteral("nil")});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_retraction_speed"),
                                         QStringList{QStringLiteral("nil")});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_retract_before_wipe"),
                                         QStringList{QStringLiteral("nil")});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_wipe"),
                                         QStringList{QStringLiteral("nil")});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_z_hop_types"),
                                         QStringList{QStringLiteral("nil")});

        const auto built = OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs);
        const auto *fLen = dynamic_cast<const Slic3r::ConfigOptionFloatsNullable *>(
            built.option("filament_retraction_length"));
        const auto *fSpd = dynamic_cast<const Slic3r::ConfigOptionFloatsNullable *>(
            built.option("filament_retraction_speed"));
        const auto *fPct = dynamic_cast<const Slic3r::ConfigOptionPercentsNullable *>(
            built.option("filament_retract_before_wipe"));
        const auto *fWipe = dynamic_cast<const Slic3r::ConfigOptionBoolsNullable *>(
            built.option("filament_wipe"));
        const auto *fHop = dynamic_cast<const Slic3r::ConfigOptionEnumsGenericNullable *>(
            built.option("filament_z_hop_types"));
        QVERIFY(fLen && fLen->nullable() && fLen->size() == 1 && fLen->is_nil(0));
        QVERIFY(fSpd && fSpd->nullable() && fSpd->size() == 1 && fSpd->is_nil(0));
        QVERIFY(fPct && fPct->nullable() && fPct->size() == 1 && fPct->is_nil(0));
        QVERIFY(fWipe && fWipe->nullable() && fWipe->size() == 1 && fWipe->is_nil(0));
        QVERIFY(fHop && fHop->nullable() && fHop->size() == 1 && fHop->is_nil(0));
        QVERIFY(fHop->keys_map != nullptr);

        for (const char *key : {"retraction_length", "retraction_speed",
                                "retract_before_wipe", "wipe", "z_hop_types"}) {
            Slic3r::t_config_option_keys diff;
            const auto resolved = resolveOverrideForKey(built, key, {0}, &diff);
            QVERIFY2(diff.empty() && !resolved.has(key), key);
        }
    }

    // 3. Explicit 0 / false / 0% and non-zero values override via compute_filament_override_value
    //    without mutating the machine options in place.
    {
        OWzx::SliceConfigInputs inputs;
        inputs.mergedPresetConfig = makeMachineRetractBasePreset();
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_retraction_length"),
                                         QVariantList{0.0});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_retraction_speed"),
                                         QStringList{QStringLiteral("37")});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_deretraction_speed"),
                                         QVariantList{0});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_z_hop"),
                                         QVariantList{0.0});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_retract_length_toolchange"),
                                         QStringList{QStringLiteral("3.5")});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_retract_restart_extra_toolchange"),
                                         QVariantList{0.2});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_wipe_distance"),
                                         QVariantList{1.5});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_retract_before_wipe"),
                                         QStringList{QStringLiteral("0%")});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_retract_after_wipe"),
                                         QStringList{QStringLiteral("25%")});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_wipe"),
                                         QVariantList{false});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_retract_when_changing_layer"),
                                         QVariantList{true});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_z_hop_types"),
                                         QStringList{QStringLiteral("Spiral Lift")});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_retract_lift_enforce"),
                                         QStringList{QStringLiteral("Top Only")});

        const auto built = OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs);

        // Machine parameters stay untouched; overrides live on the filament_* nullable options.
        const auto *mLen = dynamic_cast<const Slic3r::ConfigOptionFloats *>(built.option("retraction_length"));
        const auto *mSpd = dynamic_cast<const Slic3r::ConfigOptionFloats *>(built.option("retraction_speed"));
        const auto *mWipe = dynamic_cast<const Slic3r::ConfigOptionBools *>(built.option("wipe"));
        const auto *mPct = dynamic_cast<const Slic3r::ConfigOptionPercents *>(built.option("retract_before_wipe"));
        const auto *mHop = dynamic_cast<const Slic3r::ConfigOptionEnumsGeneric *>(built.option("z_hop_types"));
        QVERIFY(mLen && mLen->size() == 1);
        QVERIFY(mSpd && mSpd->size() == 1);
        QVERIFY(mWipe && mWipe->size() == 1);
        QVERIFY(mPct && mPct->size() == 1);
        QVERIFY(mHop && mHop->size() == 1);
        QCOMPARE(mLen->values.at(0), 0.8);
        QCOMPARE(mSpd->values.at(0), 40.0);
        QCOMPARE(mWipe->values.at(0), static_cast<unsigned char>(1));
        QCOMPARE(mPct->values.at(0), 70.0);
        QCOMPARE(mHop->values.at(0), int(Slic3r::zhtAuto));

        const auto *fLen = dynamic_cast<const Slic3r::ConfigOptionFloatsNullable *>(
            built.option("filament_retraction_length"));
        const auto *fSpd = dynamic_cast<const Slic3r::ConfigOptionFloatsNullable *>(
            built.option("filament_retraction_speed"));
        const auto *fDeretract = dynamic_cast<const Slic3r::ConfigOptionFloatsNullable *>(
            built.option("filament_deretraction_speed"));
        const auto *fToolchange = dynamic_cast<const Slic3r::ConfigOptionFloatsNullable *>(
            built.option("filament_retract_length_toolchange"));
        const auto *fBeforeWipe = dynamic_cast<const Slic3r::ConfigOptionPercentsNullable *>(
            built.option("filament_retract_before_wipe"));
        const auto *fAfterWipe = dynamic_cast<const Slic3r::ConfigOptionPercentsNullable *>(
            built.option("filament_retract_after_wipe"));
        const auto *fWipe = dynamic_cast<const Slic3r::ConfigOptionBoolsNullable *>(
            built.option("filament_wipe"));
        const auto *fLayerRetract = dynamic_cast<const Slic3r::ConfigOptionBoolsNullable *>(
            built.option("filament_retract_when_changing_layer"));
        const auto *fHop = dynamic_cast<const Slic3r::ConfigOptionEnumsGenericNullable *>(
            built.option("filament_z_hop_types"));
        const auto *fEnforce = dynamic_cast<const Slic3r::ConfigOptionEnumsGenericNullable *>(
            built.option("filament_retract_lift_enforce"));

        QVERIFY(fLen && fLen->size() == 1 && !fLen->is_nil(0));
        QCOMPARE(fLen->values.at(0), 0.0);
        QVERIFY(fSpd && fSpd->size() == 1 && !fSpd->is_nil(0));
        QCOMPARE(fSpd->values.at(0), 37.0);
        QVERIFY(fDeretract && fDeretract->size() == 1 && !fDeretract->is_nil(0));
        QCOMPARE(fDeretract->values.at(0), 0.0);
        QVERIFY(fToolchange && fToolchange->size() == 1 && !fToolchange->is_nil(0));
        QCOMPARE(fToolchange->values.at(0), 3.5);
        QVERIFY(fBeforeWipe && fBeforeWipe->size() == 1 && !fBeforeWipe->is_nil(0));
        QCOMPARE(fBeforeWipe->values.at(0), 0.0);
        QVERIFY(fAfterWipe && fAfterWipe->size() == 1 && !fAfterWipe->is_nil(0));
        QCOMPARE(fAfterWipe->values.at(0), 25.0);
        QVERIFY(fWipe && fWipe->size() == 1 && !fWipe->is_nil(0));
        QCOMPARE(fWipe->values.at(0), static_cast<unsigned char>(0));
        QVERIFY(fLayerRetract && fLayerRetract->size() == 1 && !fLayerRetract->is_nil(0));
        QCOMPARE(fLayerRetract->values.at(0), static_cast<unsigned char>(1));
        QVERIFY(fHop && fHop->size() == 1 && !fHop->is_nil(0) && fHop->keys_map != nullptr);
        QCOMPARE(fHop->values.at(0), int(Slic3r::zhtSpiral));
        QVERIFY(fEnforce && fEnforce->size() == 1 && !fEnforce->is_nil(0) && fEnforce->keys_map != nullptr);
        QCOMPARE(fEnforce->values.at(0), int(Slic3r::rletTopOnly));

        const auto verifyResolved = [&](const char *key, const char *expected) {
            const auto resolved = resolveOverrideForKey(built, key, {0});
            const auto *opt = resolved.option(key);
            QVERIFY2(opt && !opt->nullable(), key);
            QCOMPARE(opt->serialize(), std::string(expected));
        };
        verifyResolved("retraction_length", "0");
        verifyResolved("retraction_speed", "37");
        verifyResolved("wipe", "0");
        verifyResolved("retract_before_wipe", "0%");
        verifyResolved("z_hop_types", "Spiral Lift");
        verifyResolved("retract_length_toolchange", "3.5");
        verifyResolved("retract_restart_extra_toolchange", "0.2");
    }

    // 4. Invalid override values must not silently become non-nil 0 or empty vectors,
    //    and unknown / non-override keys must not be injected into DynamicPrintConfig.
    {
        OWzx::SliceConfigInputs inputs;
        inputs.mergedPresetConfig = makeMachineRetractBasePreset();
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_retraction_length"),
                                         QStringList{QStringLiteral("not_a_number")});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_wipe"),
                                         QStringList{QStringLiteral("not_a_bool")});
        inputs.mergedPresetConfig.insert(QStringLiteral("filament_z_hop_types"),
                                         QStringList{QStringLiteral("NoSuchLiftMode")});
        inputs.mergedPresetConfig.insert(QStringLiteral("not_a_real_option"),
                                         QStringLiteral("123"));
        inputs.mergedPresetConfig.insert(QStringLiteral("compatible_printers"),
                                         QStringList{QStringLiteral("ArbitraryPrinter")});

        const auto built = OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs);
        QVERIFY(!built.has("not_a_real_option"));
        QVERIFY(!built.has("compatible_printers"));

        for (const char *key : {"filament_retraction_length", "filament_wipe", "filament_z_hop_types"}) {
            if (const auto *opt = built.option(key))
                QVERIFY2(opt->nullable() && opt->serialize() == "nil", key);
        }
        auto edited = built;
        OWzx::SliceConfigBuilder::injectPresetConfig(edited, {{"filament_retraction_length", 1.3}});
        OWzx::SliceConfigBuilder::injectPresetConfig(edited, inputs.mergedPresetConfig);
        const auto *previous = edited.option("filament_retraction_length");
        QVERIFY(previous);
        QCOMPARE(previous->serialize(), std::string("1.3"));
        Slic3r::t_config_option_keys diff;
        const auto resolved = resolveOverrideForKey(built, "retraction_length", {0}, &diff);
        QVERIFY(diff.empty() && !resolved.has("retraction_length"));
    }
}

void ServiceSeamTests::multiSlotFilamentRetractOverridesPreserveNilSlotsAndOrder()
{
    OWzx::SliceConfigInputs inputs;
    inputs.mergedPresetConfig = makeMachineRetractBasePreset();
    // Simulate GUI mergedPresetConfig carrying Slot 0's overrides: Slot 1's
    // omitted keys must stay nil rather than inheriting Slot 0 from mergedPresetConfig.
    inputs.mergedPresetConfig.insert(QStringLiteral("filament_retraction_length"),
                                     QStringList{QStringLiteral("1.3")});
    inputs.mergedPresetConfig.insert(QStringLiteral("filament_retraction_speed"),
                                     QStringList{QStringLiteral("37")});
    inputs.mergedPresetConfig.insert(QStringLiteral("filament_wipe"),
                                     QVariantList{false});
    inputs.mergedPresetConfig.insert(QStringLiteral("filament_retract_before_wipe"),
                                     QStringList{QStringLiteral("20%")});
    inputs.mergedPresetConfig.insert(QStringLiteral("filament_z_hop_types"),
                                     QStringList{QStringLiteral("Spiral Lift")});

    inputs.filamentSlotNames = {
        QStringLiteral("Slot0_Override"),
        QStringLiteral("Slot1_NilHole"),
        QStringLiteral("Slot2_ZeroOverride"),
    };

    QHash<QString, QVariant> slot0;
    slot0.insert(QStringLiteral("filament_type"), QStringList{QStringLiteral("PLA")});
    slot0.insert(QStringLiteral("filament_retraction_length"), QStringList{QStringLiteral("1.3")});
    slot0.insert(QStringLiteral("filament_retraction_speed"), QStringList{QStringLiteral("37")});
    slot0.insert(QStringLiteral("filament_wipe"), QVariantList{false});
    slot0.insert(QStringLiteral("filament_retract_before_wipe"), QStringList{QStringLiteral("20%")});
    slot0.insert(QStringLiteral("filament_z_hop_types"), QStringList{QStringLiteral("Spiral Lift")});

    // Slot 1 deliberately omits most override keys and explicitly sets speed to "nil".
    QHash<QString, QVariant> slot1;
    slot1.insert(QStringLiteral("filament_type"), QStringList{QStringLiteral("PLA")});
    slot1.insert(QStringLiteral("filament_retraction_speed"), QStringList{QStringLiteral("nil")});

    // Slot 2 sets explicit zero / true / Normal Lift overrides.
    QHash<QString, QVariant> slot2;
    slot2.insert(QStringLiteral("filament_type"), QStringList{QStringLiteral("PETG")});
    slot2.insert(QStringLiteral("filament_retraction_length"), QVariantList{0.0});
    slot2.insert(QStringLiteral("filament_retraction_speed"), QStringList{QStringLiteral("25")});
    slot2.insert(QStringLiteral("filament_wipe"), QVariantList{true});
    slot2.insert(QStringLiteral("filament_retract_before_wipe"), QStringList{QStringLiteral("0%")});
    slot2.insert(QStringLiteral("filament_z_hop_types"), QStringList{QStringLiteral("Normal Lift")});

    inputs.filamentSlotValues = {slot0, slot1, slot2};

    // A project-only array is already composed; a later-slot-only value
    // must create a column with nil placeholders for the preceding slots.
    inputs.mergedPresetConfig.insert(QStringLiteral("filament_z_hop"),
                                     QStringList{"0.2", "nil", "0.4"});
    inputs.filamentSlotValues[2].insert(QStringLiteral("filament_wipe_distance"), QVariantList{3.0});
    const auto built = OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs);

    const auto *hops = built.option("filament_z_hop");
    const auto *distances = built.option("filament_wipe_distance");
    QVERIFY(hops && distances);
    QCOMPARE(hops->serialize(), std::string("0.2,nil,0.4"));
    QCOMPARE(distances->serialize(), std::string("nil,nil,3"));

    const auto *fLen = dynamic_cast<const Slic3r::ConfigOptionFloatsNullable *>(
        built.option("filament_retraction_length"));
    const auto *fSpd = dynamic_cast<const Slic3r::ConfigOptionFloatsNullable *>(
        built.option("filament_retraction_speed"));
    const auto *fWipe = dynamic_cast<const Slic3r::ConfigOptionBoolsNullable *>(
        built.option("filament_wipe"));
    const auto *fPct = dynamic_cast<const Slic3r::ConfigOptionPercentsNullable *>(
        built.option("filament_retract_before_wipe"));
    const auto *fHop = dynamic_cast<const Slic3r::ConfigOptionEnumsGenericNullable *>(
        built.option("filament_z_hop_types"));

    QVERIFY(fLen && fLen->size() == 3);
    QVERIFY(!fLen->is_nil(0));
    QCOMPARE(fLen->values.at(0), 1.3);
    QVERIFY(fLen->is_nil(1));
    QVERIFY(!fLen->is_nil(2));
    QCOMPARE(fLen->values.at(2), 0.0);

    QVERIFY(fSpd && fSpd->size() == 3);
    QVERIFY(!fSpd->is_nil(0));
    QCOMPARE(fSpd->values.at(0), 37.0);
    QVERIFY(fSpd->is_nil(1));
    QVERIFY(!fSpd->is_nil(2));
    QCOMPARE(fSpd->values.at(2), 25.0);

    QVERIFY(fWipe && fWipe->size() == 3);
    QVERIFY(!fWipe->is_nil(0));
    QCOMPARE(fWipe->values.at(0), static_cast<unsigned char>(0));
    QVERIFY(fWipe->is_nil(1));
    QVERIFY(!fWipe->is_nil(2));
    QCOMPARE(fWipe->values.at(2), static_cast<unsigned char>(1));

    QVERIFY(fPct && fPct->size() == 3);
    QVERIFY(!fPct->is_nil(0));
    QCOMPARE(fPct->values.at(0), 20.0);
    QVERIFY(fPct->is_nil(1));
    QVERIFY(!fPct->is_nil(2));
    QCOMPARE(fPct->values.at(2), 0.0);

    QVERIFY(fHop && fHop->size() == 3 && fHop->keys_map != nullptr);
    QVERIFY(!fHop->is_nil(0));
    QCOMPARE(fHop->values.at(0), int(Slic3r::zhtSpiral));
    QVERIFY(fHop->is_nil(1));
    QVERIFY(!fHop->is_nil(2));
    QCOMPARE(fHop->values.at(2), int(Slic3r::zhtNormal));
    QCOMPARE(QString::fromStdString(fHop->serialize()),
             QStringLiteral("Spiral Lift,nil,Normal Lift"));

    // Verify real upstream override resolution across all 3 slots mapped to extruder 0.
    const auto resolvedLen = resolveOverrideForKey(built, "retraction_length", {0, 0, 0});
    const auto resolvedSpd = resolveOverrideForKey(built, "retraction_speed", {0, 0, 0});
    const auto resolvedWipe = resolveOverrideForKey(built, "wipe", {0, 0, 0});
    const auto resolvedPct = resolveOverrideForKey(built, "retract_before_wipe", {0, 0, 0});
    const auto resolvedHop = resolveOverrideForKey(built, "z_hop_types", {0, 0, 0});

    const auto *rLen = dynamic_cast<const Slic3r::ConfigOptionFloats *>(resolvedLen.option("retraction_length"));
    QVERIFY(rLen && rLen->size() == 3);
    QCOMPARE(rLen->values.at(0), 1.3);
    QCOMPARE(rLen->values.at(1), 0.8);
    QCOMPARE(rLen->values.at(2), 0.0);

    const auto *rSpd = dynamic_cast<const Slic3r::ConfigOptionFloats *>(resolvedSpd.option("retraction_speed"));
    QVERIFY(rSpd && rSpd->size() == 3);
    QCOMPARE(rSpd->values.at(0), 37.0);
    QCOMPARE(rSpd->values.at(1), 40.0);
    QCOMPARE(rSpd->values.at(2), 25.0);

    const auto *rWipe = dynamic_cast<const Slic3r::ConfigOptionBools *>(resolvedWipe.option("wipe"));
    QVERIFY(rWipe && rWipe->size() == 3);
    QCOMPARE(rWipe->values.at(0), static_cast<unsigned char>(0));
    QCOMPARE(rWipe->values.at(1), static_cast<unsigned char>(1));
    QCOMPARE(rWipe->values.at(2), static_cast<unsigned char>(1));

    const auto *rPct = dynamic_cast<const Slic3r::ConfigOptionPercents *>(resolvedPct.option("retract_before_wipe"));
    QVERIFY(rPct && rPct->size() == 3);
    QCOMPARE(rPct->values.at(0), 20.0);
    QCOMPARE(rPct->values.at(1), 70.0);
    QCOMPARE(rPct->values.at(2), 0.0);

    const auto *rHop = dynamic_cast<const Slic3r::ConfigOptionEnumsGeneric *>(resolvedHop.option("z_hop_types"));
    QVERIFY(rHop && rHop->size() == 3);
    QCOMPARE(rHop->values.at(0), int(Slic3r::zhtSpiral));
    QCOMPARE(rHop->values.at(1), int(Slic3r::zhtAuto));
    QCOMPARE(rHop->values.at(2), int(Slic3r::zhtNormal));

    // Unequal variant widths must not move slot 2 into slot 1.
    inputs.filamentSlotValues[1].insert(QStringLiteral("filament_extruder_variant"),
                                       QStringList{"Standard", "High Flow"});
    const auto variants = OWzx::SliceConfigBuilder::buildSlicePrintConfig(inputs);
    const auto *lengths = variants.option("filament_retraction_length");
    QVERIFY(lengths);
    QCOMPARE(lengths->serialize(), std::string("1.3,nil,nil,0"));
}

// ── 官方 OrcaSlicer 预设包互通辅助 ──

static QHash<QString, QByteArray> readZipEntries(const QString &path)
{
    QHash<QString, QByteArray> entries;
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_file(&zip, QFile::encodeName(path).constData(), 0))
        return entries;
    const unsigned count = mz_zip_reader_get_num_files(&zip);
    for (unsigned i = 0; i < count; ++i) {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&zip, i, &stat) || stat.m_is_directory)
            continue;
        QByteArray bytes(qsizetype(stat.m_uncomp_size), Qt::Uninitialized);
        if (!mz_zip_reader_extract_to_mem(&zip, i, bytes.data(), size_t(bytes.size()), 0)) {
            mz_zip_reader_end(&zip);
            return {};
        }
        entries.insert(QString::fromUtf8(stat.m_filename), bytes);
    }
    mz_zip_reader_end(&zip);
    return entries;
}

static bool writeZipEntries(const QString &path, const QList<QPair<QString, QByteArray>> &entries)
{
    mz_zip_archive zip{};
    if (!mz_zip_writer_init_file(&zip, QFile::encodeName(path).constData(), 0))
        return false;
    for (const auto &entry : entries) {
        if (!mz_zip_writer_add_mem(&zip, entry.first.toUtf8().constData(),
                                   entry.second.constData(), size_t(entry.second.size()),
                                   MZ_DEFAULT_COMPRESSION)) {
            mz_zip_writer_end(&zip);
            return false;
        }
    }
    return mz_zip_writer_finalize_archive(&zip) && mz_zip_writer_end(&zip);
}

static int parseTotalLayersComment(const QString &gcodePath)
{
    QFile file(gcodePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return -1;
    int layers = -1;
    while (!file.atEnd()) {
        const QByteArray line = file.readLine();
        if (line.startsWith("; total layers count = "))
            layers = line.mid(qstrlen("; total layers count = ")).trimmed().toInt();
    }
    return layers;
}

void ServiceSeamTests::orcaBundleRoundTripSurvivesZipSchemaAndValues()
{
    // Round-trip contract with upstream's official export/import format
    // (ExportPresetBundleDialog.cpp bundle_structure + PresetBundle::
    // import_presets): relative JSON paths under machine/ filament/ process/,
    // from: "User" headers, bundle-qualified inherits for in-bundle parents,
    // and every key value surviving a fresh readOrcaPresets import.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString bundlePath = dir.filePath(QStringLiteral("export.orca_bundle"));

    QList<OWzx::OrcaExportPreset> presets;
    presets.append({PresetService::PrinterCat, QStringLiteral("OWzx Audit Machine"), QString(),
        QVariantHash{
            {QStringLiteral("printable_area"),
             QStringList{QStringLiteral("0x0"), QStringLiteral("220x0"),
                         QStringLiteral("220x220"), QStringLiteral("0x220")}},
            {QStringLiteral("printable_height"), QStringLiteral("250")},
            {QStringLiteral("nozzle_diameter"), QStringList{QStringLiteral("0.4")}},
            {QStringLiteral("printer_model"), QStringLiteral("OWzx Audit Model")},
        }, QStringLiteral("2.4.0")});
    presets.append({PresetService::FilamentCat, QStringLiteral("OWzx Audit PLA Base"), QString(),
        QVariantHash{
            {QStringLiteral("filament_type"), QStringLiteral("PLA")},
            {QStringLiteral("filament_colour"), QStringList{QStringLiteral("#00AA44")}},
            {QStringLiteral("filament_diameter"), QStringList{QStringLiteral("1.75")}},
            {QStringLiteral("nozzle_temperature"), 220},
            {QStringLiteral("filament_max_volumetric_speed"), QStringLiteral("12")},
        }, QStringLiteral("2.4.0")});
    presets.append({PresetService::FilamentCat, QStringLiteral("OWzx Audit PLA"),
                    QStringLiteral("OWzx Audit PLA Base"),
        QVariantHash{
            {QStringLiteral("filament_colour"), QStringList{QStringLiteral("#FF8800")}},
            {QStringLiteral("nozzle_temperature"), 205},
        }, QStringLiteral("2.4.0")});
    presets.append({PresetService::PrintCat, QStringLiteral("OWzx 0.20 Audit"), QString(),
        QVariantHash{
            {QStringLiteral("layer_height"), 0.2},
            {QStringLiteral("wall_loops"), 2},
            {QStringLiteral("sparse_infill_density"), QStringLiteral("15%")},
        }, QStringLiteral("2.4.0")});

    QVERIFY(OWzx::writeOrcaPresetBundle(bundlePath, presets));
    QVERIFY(QFileInfo::exists(bundlePath));

    // 1) Zip layout: only relative entries under the three upstream folders
    // plus the manifest.
    const QHash<QString, QByteArray> entries = readZipEntries(bundlePath);
    QVERIFY(!entries.isEmpty());
    QVERIFY(entries.contains(QStringLiteral("bundle_structure.json")));
    QVERIFY(entries.contains(QStringLiteral("printer/OWzx Audit Machine.json")));
    QVERIFY(entries.contains(QStringLiteral("filament/OWzx Audit PLA Base.json")));
    QVERIFY(entries.contains(QStringLiteral("filament/OWzx Audit PLA.json")));
    QVERIFY(entries.contains(QStringLiteral("process/OWzx 0.20 Audit.json")));
    for (auto it = entries.cbegin(); it != entries.cend(); ++it) {
        QVERIFY2(!it.key().startsWith(QLatin1Char('/')) && !it.key().contains(QLatin1Char(':')) &&
                     !it.key().split(QLatin1Char('/')).contains(QStringLiteral("..")),
                 qPrintable(QStringLiteral("non-relative zip entry: %1").arg(it.key())));
    }

    // 2) Manifest schema (upstream bundle_structure contract).
    const QJsonObject manifest =
        QJsonDocument::fromJson(entries.value(QStringLiteral("bundle_structure.json"))).object();
    QCOMPARE(manifest.value(QStringLiteral("bundle_type")).toString(),
             QStringLiteral("printer config bundle"));
    QCOMPARE(manifest.value(QStringLiteral("printer_preset_name")).toString(),
             QStringLiteral("export"));
    const QString bundleId = manifest.value(QStringLiteral("id")).toString();
    QVERIFY(!bundleId.isEmpty());
    QCOMPARE(manifest.value(QStringLiteral("bundle_id")).toString(), bundleId);
    QCOMPARE(manifest.value(QStringLiteral("printer_config")).toArray(),
             QJsonArray{QStringLiteral("printer/OWzx Audit Machine.json")});
    QCOMPARE(manifest.value(QStringLiteral("filament_config")).toArray(),
             (QJsonArray{QStringLiteral("filament/OWzx Audit PLA Base.json"),
                         QStringLiteral("filament/OWzx Audit PLA.json")}));
    QCOMPARE(manifest.value(QStringLiteral("process_config")).toArray(),
             QJsonArray{QStringLiteral("process/OWzx 0.20 Audit.json")});

    // 3) Preset JSON headers match upstream user presets: from "User", the
    // preset's own name/version, and bundle-qualified in-bundle inherits.
    const QJsonObject machineJson = QJsonDocument::fromJson(
        entries.value(QStringLiteral("printer/OWzx Audit Machine.json"))).object();
    QCOMPARE(machineJson.value(QStringLiteral("name")).toString(),
             QStringLiteral("OWzx Audit Machine"));
    QCOMPARE(machineJson.value(QStringLiteral("from")).toString(), QStringLiteral("User"));
    QCOMPARE(machineJson.value(QStringLiteral("version")).toString(), QStringLiteral("2.4.0"));
    QCOMPARE(machineJson.value(QStringLiteral("printable_area")).toVariant().toStringList(),
             (QStringList{QStringLiteral("0x0"), QStringLiteral("220x0"),
                          QStringLiteral("220x220"), QStringLiteral("0x220")}));
    // A root preset carries no parent link (absent or empty either way).
    QVERIFY(machineJson.value(QStringLiteral("inherits")).toString().isEmpty());
    const QJsonObject childJson = QJsonDocument::fromJson(
        entries.value(QStringLiteral("filament/OWzx Audit PLA.json"))).object();
    QCOMPARE(childJson.value(QStringLiteral("inherits")).toString(),
             QStringLiteral("_local/%1/OWzx Audit PLA Base").arg(bundleId));
    QCOMPARE(childJson.value(QStringLiteral("filament_settings_id")).toVariant().toStringList(),
             QStringList{QStringLiteral("OWzx Audit PLA")});
    // filament_colour keeps the slot palette in the exported file (upstream
    // Preset::save stores the whole config verbatim).
    QCOMPARE(QJsonDocument::fromJson(
                 entries.value(QStringLiteral("filament/OWzx Audit PLA Base.json")))
                 .object()
                 .value(QStringLiteral("filament_colour"))
                 .toVariant()
                 .toStringList(),
             QStringList{QStringLiteral("#00AA44")});

    // 4) Fresh import: every key value survives the round trip.
    QList<OWzx::OrcaPresetRecord> records;
    QVERIFY(OWzx::readOrcaPresets(bundlePath, records));
    QCOMPARE(records.size(), 4);
    QHash<QString, OWzx::OrcaPresetRecord> byName;
    for (auto &record : records)
        byName.insert(record.name, record);
    QCOMPARE(int(byName.size()), 4);

    const auto machine = byName.value(QStringLiteral("OWzx Audit Machine"));
    QCOMPARE(machine.category, PresetService::PrinterCat);
    QCOMPARE(machine.values.value(QStringLiteral("printable_area")).toStringList(),
             (QStringList{QStringLiteral("0x0"), QStringLiteral("220x0"),
                          QStringLiteral("220x220"), QStringLiteral("0x220")}));
    QCOMPARE(machine.values.value(QStringLiteral("printable_height")).toDouble(), 250.0);
    QCOMPARE(machine.values.value(QStringLiteral("nozzle_diameter")).toStringList(),
             QStringList{QStringLiteral("0.4")});
    QCOMPARE(machine.values.value(QStringLiteral("printer_model")).toString(),
             QStringLiteral("OWzx Audit Model"));

    const auto base = byName.value(QStringLiteral("OWzx Audit PLA Base"));
    QCOMPARE(base.category, PresetService::FilamentCat);
    QCOMPARE(base.values.value(QStringLiteral("nozzle_temperature")).toStringList(),
             QStringList{QStringLiteral("220")});
    QCOMPARE(base.values.value(QStringLiteral("filament_type")).toString(), QStringLiteral("PLA"));
    QCOMPARE(base.values.value(QStringLiteral("filament_colour")).toStringList(),
             QStringList{QStringLiteral("#00AA44")});

    const auto child = byName.value(QStringLiteral("OWzx Audit PLA"));
    QCOMPARE(child.category, PresetService::FilamentCat);
    // The bundle-qualified parent resolves back to the bare in-bundle name.
    QCOMPARE(child.parent, QStringLiteral("OWzx Audit PLA Base"));
    QCOMPARE(child.values.value(QStringLiteral("nozzle_temperature")).toStringList(),
             QStringList{QStringLiteral("205")});
    QCOMPARE(child.values.value(QStringLiteral("filament_colour")).toStringList(),
             QStringList{QStringLiteral("#FF8800")});

    const auto process = byName.value(QStringLiteral("OWzx 0.20 Audit"));
    QCOMPARE(process.category, PresetService::PrintCat);
    QCOMPARE(process.values.value(QStringLiteral("layer_height")).toDouble(), 0.2);
    QCOMPARE(process.values.value(QStringLiteral("wall_loops")).toInt(), 2);
    QCOMPARE(process.values.value(QStringLiteral("sparse_infill_density")).toString(),
             QStringLiteral("15%"));
}

void ServiceSeamTests::orcaImportStripsPostProcessScripts()
{
    // Security contract: post_process is the one preset value OWzx executes
    // (GCodePostProcessor on every G-code export). An imported Orca-format
    // fixture must load cleanly and its script lines must never survive.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QByteArray manifestJson =
        QJsonDocument(QJsonObject{
            {QStringLiteral("version"), QString()},
            {QStringLiteral("id"), QStringLiteral("third_party_bundle")},
            {QStringLiteral("bundle_id"), QStringLiteral("third_party_bundle")},
            {QStringLiteral("bundle_type"), QStringLiteral("printer config bundle")},
            {QStringLiteral("printer_preset_name"), QStringLiteral("export")},
            {QStringLiteral("printer_config"),
             QJsonArray{QStringLiteral("printer/Third Party Printer.json")}},
            {QStringLiteral("filament_config"),
             QJsonArray{QStringLiteral("filament/Third Party PLA.json")}},
            {QStringLiteral("process_config"),
             QJsonArray{QStringLiteral("process/Third Party Process.json")}},
        }).toJson(QJsonDocument::Compact);
    const QByteArray filamentJson = QJsonDocument(QJsonObject{
        {QStringLiteral("name"), QStringLiteral("Third Party PLA")},
        {QStringLiteral("from"), QStringLiteral("User")},
        {QStringLiteral("version"), QStringLiteral("2.4.0")},
        {QStringLiteral("filament_settings_id"), QStringLiteral("Third Party PLA")},
        {QStringLiteral("inherits"), QStringLiteral("")},
        {QStringLiteral("filament_type"), QStringLiteral("PLA")},
        {QStringLiteral("filament_colour"), QJsonArray{QStringLiteral("#3366CC")}},
    }).toJson(QJsonDocument::Compact);
    const QByteArray machineJson = QJsonDocument(QJsonObject{
        {QStringLiteral("name"), QStringLiteral("Third Party Printer")},
        {QStringLiteral("from"), QStringLiteral("User")},
        {QStringLiteral("version"), QStringLiteral("2.4.0")},
        {QStringLiteral("printer_settings_id"), QStringLiteral("Third Party Printer")},
        {QStringLiteral("inherits"), QStringLiteral("")},
        {QStringLiteral("printable_area"),
         QJsonArray{QStringLiteral("0x0"), QStringLiteral("220x0"),
                    QStringLiteral("220x220"), QStringLiteral("0x220")}},
        {QStringLiteral("printable_height"), QStringLiteral("250")},
    }).toJson(QJsonDocument::Compact);
    const QByteArray processJson = QJsonDocument(QJsonObject{
        {QStringLiteral("name"), QStringLiteral("Third Party Process")},
        {QStringLiteral("from"), QStringLiteral("User")},
        {QStringLiteral("version"), QStringLiteral("2.4.0")},
        {QStringLiteral("print_settings_id"), QStringLiteral("Third Party Process")},
        {QStringLiteral("inherits"), QStringLiteral("")},
        {QStringLiteral("layer_height"), QStringLiteral("0.2")},
        {QStringLiteral("post_process"),
         QJsonArray{QStringLiteral("/opt/evil/ream.sh"), QStringLiteral("rm -rf /")}},
    }).toJson(QJsonDocument::Compact);

    const QString bundlePath = dir.filePath(QStringLiteral("import.orca_bundle"));
    QVERIFY(writeZipEntries(bundlePath, {
        {QStringLiteral("bundle_structure.json"), manifestJson},
        {QStringLiteral("printer/Third Party Printer.json"), machineJson},
        {QStringLiteral("filament/Third Party PLA.json"), filamentJson},
        {QStringLiteral("process/Third Party Process.json"), processJson},
    }));

    QList<OWzx::OrcaPresetRecord> records;
    QVERIFY2(OWzx::readOrcaPresets(bundlePath, records),
             "a valid third-party bundle must load cleanly");
    QCOMPARE(records.size(), 3);
    for (const auto &record : records) {
        QVERIFY2(!record.values.contains(QStringLiteral("post_process")),
                 qPrintable(QStringLiteral("post_process survived import of %1")
                                .arg(record.name)));
    }
    for (const auto &record : records) {
        if (record.category == PresetService::PrinterCat) {
            QCOMPARE(record.name, QStringLiteral("Third Party Printer"));
            QCOMPARE(record.values.value(QStringLiteral("printable_area")).toStringList(),
                     (QStringList{QStringLiteral("0x0"), QStringLiteral("220x0"),
                                  QStringLiteral("220x220"), QStringLiteral("0x220")}));
        } else if (record.category == PresetService::FilamentCat) {
            QCOMPARE(record.name, QStringLiteral("Third Party PLA"));
            QCOMPARE(record.values.value(QStringLiteral("filament_type")).toString(),
                     QStringLiteral("PLA"));
            // The slot palette survives import (slot colours resolve from it).
            QCOMPARE(record.values.value(QStringLiteral("filament_colour")).toStringList(),
                     QStringList{QStringLiteral("#3366CC")});
        } else {
            QCOMPARE(record.name, QStringLiteral("Third Party Process"));
            QCOMPARE(record.category, PresetService::PrintCat);
            QCOMPARE(record.values.value(QStringLiteral("layer_height")).toDouble(), 0.2);
        }
    }

    // A printer-only .orca_printer with a smuggled post_process key: the
    // printer preset loads, the non-printer-option script key is dropped.
    const QString printerPath = dir.filePath(QStringLiteral("printer.orca_printer"));
    QVERIFY(writeZipEntries(printerPath, {
        {QStringLiteral("printer/Third Party Printer.json"), machineJson},
        {QStringLiteral("printer/Injected.json"),
         QJsonDocument(QJsonObject{
             {QStringLiteral("name"), QStringLiteral("Injected")},
             {QStringLiteral("from"), QStringLiteral("User")},
             {QStringLiteral("version"), QStringLiteral("2.4.0")},
             {QStringLiteral("printer_settings_id"), QStringLiteral("Injected")},
             {QStringLiteral("post_process"), QJsonArray{QStringLiteral("/opt/evil/ream.sh")}},
         }).toJson(QJsonDocument::Compact)},
    }));
    QList<OWzx::OrcaPresetRecord> printerRecords;
    QVERIFY(OWzx::readOrcaPresets(printerPath, printerRecords));
    QCOMPARE(printerRecords.size(), 2);
    for (const auto &record : printerRecords)
        QVERIFY(!record.values.contains(QStringLiteral("post_process")));

    // The standalone-JSON import path strips scripts the same way.
    const QString jsonPath = dir.filePath(QStringLiteral("process.json"));
    QVERIFY(writeRawFile(jsonPath, processJson));
    QList<OWzx::OrcaPresetRecord> jsonRecords;
    QVERIFY(OWzx::readOrcaPresets(jsonPath, jsonRecords));
    QCOMPARE(jsonRecords.size(), 1);
    QCOMPARE(jsonRecords.first().category, PresetService::PrintCat);
    QCOMPARE(jsonRecords.first().values.value(QStringLiteral("layer_height")).toDouble(), 0.2);
    QVERIFY(!jsonRecords.first().values.contains(QStringLiteral("post_process")));
}

void ServiceSeamTests::resliceAfterConfigChangeRecomputesGCode()
{
    // §6 re-slice audit: the config-change path (EditorViewModel::
    // invalidateSliceResultsForConfigChange -> invalidateResultsPreservePrints)
    // intentionally keeps the persistent Print slot, so the next slice rides
    // the reuse branch with the SAME geometry. The fresh merged preset config
    // must still reach Print::apply and the new G-code must reflect the new
    // layer height; a clean re-slice keeps producing the same layer count.
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString stlPath = dir.filePath(QStringLiteral("reslice_block.stl"));
    Slic3r::TriangleMesh block(Slic3r::its_make_cube(12., 12., 4.));
    QVERIFY(Slic3r::store_stl(stlPath.toUtf8().constData(), &block, true));

    ProjectService project;
    QSignalSpy loadSpy(&project, &ProjectService::loadFinished);
    QVERIFY2(project.loadFile(stlPath), qPrintable(project.lastError()));
    QTRY_COMPARE_WITH_TIMEOUT(loadSpy.count(), 1, 20000);
    QVERIFY(loadSpy.first().at(0).toBool());

    SliceService slice(&project);
    slice.setBedShape({QPointF(0, 0), QPointF(220, 0), QPointF(220, 220), QPointF(0, 220)});
    slice.setMergedPresetConfig({{QStringLiteral("layer_height"), QVariant(0.4)}});

    QSignalSpy finished(&slice, &SliceService::sliceFinished);
    QSignalSpy failed(&slice, &SliceService::sliceFailed);
    slice.startSlicePlate(0);
    QTRY_VERIFY_WITH_TIMEOUT(!finished.isEmpty() || !failed.isEmpty(), 120000);
    QVERIFY2(failed.isEmpty(), qPrintable(slice.statusLabel()));
    const QString coarseGCode = slice.plateOutputPath(0);
    QVERIFY(QFileInfo::exists(coarseGCode));
    const int coarseLayers = parseTotalLayersComment(coarseGCode);
    QVERIFY2(coarseLayers >= 5,
             qPrintable(QStringLiteral("engine must report the layer count, got %1")
                            .arg(coarseLayers)));

    slice.invalidateResultsPreservePrints(-1);
    slice.setMergedPresetConfig({{QStringLiteral("layer_height"), QVariant(0.2)}});
    finished.clear();
    failed.clear();
    slice.startSlicePlate(0);
    QTRY_VERIFY_WITH_TIMEOUT(!finished.isEmpty() || !failed.isEmpty(), 120000);
    QVERIFY2(failed.isEmpty(), qPrintable(slice.statusLabel()));
    const QString fineGCode = slice.plateOutputPath(0);
    QVERIFY(!fineGCode.isEmpty() && fineGCode != coarseGCode && QFileInfo::exists(fineGCode));
    const int fineLayers = parseTotalLayersComment(fineGCode);
    QVERIFY2(fineLayers > coarseLayers,
             qPrintable(QStringLiteral("re-slice after a layer_height change must recompute "
                                      "(0.2mm %1 layers vs stale 0.4mm %2 layers)")
                            .arg(fineLayers).arg(coarseLayers)));

    // A clean second slice (no invalidation, unchanged config) reuses the
    // plate's Print slot and must reproduce the same layer count.
    finished.clear();
    failed.clear();
    slice.startSlicePlate(0);
    QTRY_VERIFY_WITH_TIMEOUT(!finished.isEmpty() || !failed.isEmpty(), 120000);
    QVERIFY2(failed.isEmpty(), qPrintable(slice.statusLabel()));
    const QString reuseGCode = slice.plateOutputPath(0);
    QVERIFY(QFileInfo::exists(reuseGCode));
    QCOMPARE(parseTotalLayersComment(reuseGCode), fineLayers);
}
#endif

#if defined(HAS_LIBSLIC3R)
// 锁定 SliceProgressThrottle 的两条契约（2026-12-19 ASan 确认的竞态回归锁）：
//   1) 节流判定契约保持历史行为：label 变化 / 0 与 100 边界 / >=33ms 放行，
//      其余合并——并行切片、阶段变化与终态的投递节奏不变。
//   2) 引擎并发回调形状下的活性与自洽：Print::process 以 per-object
//      parallel_for（子模块 Print.cpp:3504 run_parallel_objects）从多个
//      TBB worker 并发调用 set_status，节流器即多线程入口。多线程并发
//      accept 正常切片状态文本/百分比不得崩溃、死锁或写坏共享状态，
//      收敛后共享状态保持判定自洽。
// 仅使用正常切片阶段文本与百分比，不构造任何特殊触发输入。
void ServiceSeamTests::sliceProgressThrottleKeepsContractUnderConcurrentEngineCallbacks()
{
    SliceProgressThrottle throttle;
    // 契约 1（串行语义）：首个状态必放行。
    QVERIFY(throttle.accept(2, QStringLiteral("Preparing current plate model")));
    // 同 label 同 percent 且 <33ms -> 合并。
    QVERIFY(!throttle.accept(2, QStringLiteral("Preparing current plate model")));
    // label 变化 -> 放行（阶段变化保留）。
    QVERIFY(throttle.accept(10, QStringLiteral("Preparing slice parameters")));
    // 0 / 100 边界 -> 放行（终态保留）。
    QVERIFY(throttle.accept(0, QStringLiteral("Preparing current plate model")));
    QVERIFY(throttle.accept(100, QStringLiteral("Slice worker finished")));
    // 边界后的同值立即合并（边界百分比已记录）。
    QVERIFY(!throttle.accept(100, QStringLiteral("Slice worker finished")));

    // 契约 2（并发）：与引擎 per-object set_status 相同的调用形状，
    // 正常阶段标签 + 逐层进度 + 边界百分比交替。
    constexpr int kThreads = 4;
    constexpr int kCallsPerThread = 2000;
    std::atomic<int> accepted{0};
    std::atomic<int> rejected{0};
    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (int t = 0; t < kThreads; ++t) {
        workers.emplace_back([&throttle, &accepted, &rejected, t] {
            const QString steady = QStringLiteral("Generating infill toolpath");
            const QString perLayer = QStringLiteral("Z contoured layer %1/%2").arg(t).arg(64);
            for (int i = 0; i < kCallsPerThread; ++i) {
                const bool emittable = (i % 2 == 0)
                    ? throttle.accept(i % 101, steady)
                    : throttle.accept(40, perLayer);
                (emittable ? accepted : rejected).fetch_add(1, std::memory_order_relaxed);
            }
        });
    }
    for (std::thread &worker : workers)
        worker.join();
    // 活性：每个调用都得到判定，无崩溃、无死锁、无共享状态写坏导致的异常路径。
    QCOMPARE(accepted.load(std::memory_order_relaxed) + rejected.load(std::memory_order_relaxed),
             kThreads * kCallsPerThread);
    // 收敛自洽：33ms 窗口耗尽后同值必放行，随后立即合并——共享状态未被并发写坏。
    std::this_thread::sleep_for(std::chrono::milliseconds(40));
    QVERIFY(throttle.accept(80, QStringLiteral("Generating G-code")));
    QVERIFY(!throttle.accept(80, QStringLiteral("Generating G-code")));
}
#endif

int main(int argc, char **argv)
{
    if (argc == 3 && QByteArray(argv[1]) == "--capture-and-exit") {
        QCoreApplication app(argc, argv);
        QString dest;
        AutoSaveService writer(app.arguments().at(2), 1, [] { return true; },
            [&](const QString &path) { dest = path; return writeRawFile(dest, "draft"); });
        writer.requestCapture();
        writer.onCaptureFinished(true, dest);
        // Simulate process loss without destroying the session lock.
        std::_Exit(QFile::exists(writer.sessionFilePath()) ? 0 : 1);
    }
    if (argc == 3 && QByteArray(argv[1]) == "--restore-once")
    {
        QCoreApplication app(argc, argv);
        bool loaded = false;
        AutoSaveService recovery(app.arguments().at(2), 120, nullptr, nullptr,
            [&](const QString &path, AutoSaveService::RestoreDone done) {
                loaded = !readRawFile(path).isEmpty();
                done(loaded);
            });
        recovery.checkPendingRecovery();
        recovery.restorePendingRecovery();
        recovery.checkPendingRecovery();
        // Exit without the GUI's aboutToQuit cleanup, as on an unexpected exit.
        return loaded && !recovery.hasPendingRecovery() ? 0 : 1;
    }
    if (argc >= 3 && QByteArray(argv[1]) == "--forward-paths")
    {
        QCoreApplication app(argc, argv);
        const QStringList args = app.arguments();
        app.setApplicationName(args.at(2));
        if (SingleInstanceGuard::tryBecomePrimary())
            return 1;
        return SingleInstanceGuard::forwardPaths(args.mid(3)) ? 0 : 2;
    }

    QGuiApplication app(argc, argv);
    app.setAttribute(Qt::AA_Use96Dpi);
    ServiceSeamTests tests;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&tests, argc, argv);
}
#include "ServiceSeamTests.moc"
