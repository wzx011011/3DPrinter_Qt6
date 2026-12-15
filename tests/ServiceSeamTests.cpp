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
#if defined(HAS_LIBSLIC3R) && (defined(__APPLE__) || defined(_WIN32))
#include <libslic3r/OpenVDBUtils.hpp>
#endif
#include <QtTest/QtTest>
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

#include <cerrno>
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
    void cameraNonRtspSourceIsExplicitErrorNotFakeStreaming();
    void cameraStreamStopIsCooperative();

    // ── 单实例守卫（QLocalServer 本地套接字） ──
    void singleInstanceBypassIsExplicitlyFlagged();
    void singleInstanceGuardForwardsPathsToPrimary();

    // ── 崩溃恢复 AutoSaveService（异步快照 + 会话标记 + 恢复检测） ──
    void autoSaveDispatchesCaptureAndAtomicallyPromotesSnapshot();
    void autoSaveSkipsInactiveProjectAndCleansRefusedDispatch();
    void pendingRecoveryOnlyAfterUncleanExitWithSnapshot();
    void pendingRecoveryRestoreAndDiscardLifecycle();
    void recoveryWaitsForTheMatchingLoadResult();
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

void ServiceSeamTests::cameraNonRtspSourceIsExplicitErrorNotFakeStreaming()
{
    CameraService camera;
    ICameraStreamService *cs = &camera;

    cs->updateForDevice(QStringLiteral("192.0.2.78"), true);
    camera.setCameraUrl(QStringLiteral("http://not-rtsp.example/stream"));
    cs->startStream();
    // 非 RTSP 源（真实相机后端未接入的形态）→ 显式错误披露，绝不"直播中"
    QCOMPARE(cs->streamStatus(), 4);
    QVERIFY(!cs->errorMessage().isEmpty());
    cs->stopStream();
    QCOMPARE(cs->streamStatus(), 0);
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

    // An earlier round's snapshot already exists: promotion must OVERWRITE
    // it (QFile::rename refuses to clobber; rename(2)/MoveFileEx do not).
    QDir().mkpath(recoveryDir);
    QVERIFY(writeRawFile(recoveryDir + QStringLiteral("/recovery_latest.3mf"),
                         QByteArrayLiteral("STALE")));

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
    QCOMPARE(dispatchedTo, recoveryDir + QStringLiteral("/recovery_latest.3mf.tmp"));
    // The writer's temp file must not replace the live snapshot before the
    // completion bridge runs (a torn write must never look recoverable).
    QCOMPARE(readRawFile(recoveryDir + QStringLiteral("/recovery_latest.3mf")),
             QByteArrayLiteral("STALE"));

    // Foreign completions (manual save / auto-backup snapshots) are ignored.
    svc.onCaptureFinished(true, recoveryDir + QStringLiteral("/foreign.3mf"));
    QCOMPARE(readRawFile(recoveryDir + QStringLiteral("/recovery_latest.3mf")),
             QByteArrayLiteral("STALE"));

    svc.onCaptureFinished(true, dispatchedTo);
    QCOMPARE(readRawFile(recoveryDir + QStringLiteral("/recovery_latest.3mf")),
             QByteArrayLiteral("ROUND-1"));
    QVERIFY2(!QFile::exists(dispatchedTo), "the .tmp must be promoted away");

    const QString sessionPath = recoveryDir + QStringLiteral("/session.json");
    QVERIFY2(QFile::exists(sessionPath),
             "a finished capture must record the session marker");
    const QJsonObject marker =
        QJsonDocument::fromJson(readRawFile(sessionPath)).object();
    QCOMPARE(static_cast<qint64>(marker.value(QStringLiteral("pid")).toDouble()),
             QCoreApplication::applicationPid());
    QCOMPARE(marker.value(QStringLiteral("originalProjectPath")).toString(),
             QStringLiteral("/projects/demo.3mf"));
    QCOMPARE(marker.value(QStringLiteral("recoveryPath")).toString(),
             recoveryDir + QStringLiteral("/recovery_latest.3mf"));
    QVERIFY(!marker.value(QStringLiteral("timestamp")).toString().isEmpty());

    // A second round must succeed over an existing snapshot + marker.
    svc.requestCapture();
    QCOMPARE(captures, 2);
    svc.onCaptureFinished(true, dispatchedTo);
    QCOMPARE(readRawFile(recoveryDir + QStringLiteral("/recovery_latest.3mf")),
             QByteArrayLiteral("ROUND-2"));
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
    QVERIFY(!QFile::exists(recoveryDir + QStringLiteral("/session.json")));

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
    QVERIFY(!QFile::exists(recoveryDir + QStringLiteral("/session.json")));

    refused.requestCapture();
    QVERIFY2(dispatches == 2, "a refused dispatch must be retried, not latched");
    refused.onCaptureFinished(true, lastDest);
    QCOMPARE(readRawFile(recoveryDir + QStringLiteral("/recovery_latest.3mf")),
             QByteArrayLiteral("ROUND-1"));
    QVERIFY(QFile::exists(recoveryDir + QStringLiteral("/session.json")));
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

    // A successful restore clears the pending state and drops the marker (the
    // project stays untitled/dirty: the user chooses where to save).
    restoreSucceeds = true;
    svc.restorePendingRecovery();
    QCOMPARE(restoreCalls, 2);
    QVERIFY(!svc.hasPendingRecovery());
    QVERIFY(!QFile::exists(svc.sessionFilePath()));
    QVERIFY(svc.recoveryProjectSummary().toMap().isEmpty());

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

int main(int argc, char **argv)
{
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
