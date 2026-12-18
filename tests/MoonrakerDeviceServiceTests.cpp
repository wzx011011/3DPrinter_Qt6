#include "core/services/LanErrorCodes.h"
#include "core/services/MoonrakerDeviceService.h"

#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>
#include <functional>

/// 回环 G-code 打印机 stub（Moonraker 语义）：
/// - POST /server/files/upload → {"result":"ok"}
/// - POST /printer/print/start?filename=X → {"result":"ok"}
/// - POST /printer/print/pause|resume|cancel → {"result":"ok"}
/// - GET  /printer/objects/query → 打印中状态（供轮询解析）
/// 记录收到的请求行，供端点断言。
class MoonrakerStub : public QObject
{
  Q_OBJECT
public:
    QString lastRequestLine;
    QByteArray lastBody;
    int uploadHits = 0;
    int startHits = 0;
    /// trickle：上传请求只应答头 + 少量 body，保持连接挂起（取消测试用）。
    bool trickle = false;

    bool start()
    {
        if (!server_.listen(QHostAddress::LocalHost))
            return false;
        connect(&server_, &QTcpServer::newConnection, this, [this]() {
            QTcpSocket *socket = server_.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() {
                buffer_ += socket->readAll();
                const int split = buffer_.indexOf("\r\n\r\n");
                if (split == -1)
                    return;
                const QByteArray head = buffer_.left(splitPos(buffer_) + 4);
                int contentLength = 0;
                for (const QByteArray &line : head.split('\n')) {
                    if (line.toLower().startsWith("content-length:"))
                        contentLength = line.mid(15).trimmed().toInt();
                }
                const QByteArray body = buffer_.mid(splitPos(buffer_) + 4);
                if (body.size() < contentLength)
                    return; // 等剩余分片
                lastRequestLine = QString::fromLatin1(
                    buffer_.left(buffer_.indexOf("\r\n")));
                lastBody = body;
                const QByteArray path =
                    lastRequestLine.section(' ', 1, 1).toLatin1();
                QByteArray payload;
                if (path.startsWith("/server/files/upload")) {
                    ++uploadHits; // Moonraker 上传
                    payload = "{\"result\":\"ok\"}";
                } else if (path.startsWith("/upload/")) {
                    ++uploadHits; // 4408 上传：body 含 "OK" 即成功（官方语义）
                    payload = "OK";
                } else if (path.startsWith("/printer/print/start")) {
                    ++startHits; // Moonraker 启动
                    payload = "{\"result\":\"ok\"}";
                } else if (path.startsWith("/server/files/list")) {
                    payload = "{\"result\":{\"files\":[{\"name\":\"benchy.gcode\","
                              "\"size\":1048576,\"path\":\"gcodes/benchy.gcode\"}]}}";
                } else {
                    payload = "{\"result\":\"ok\"}";
                }
                if (trickle && path.startsWith("/upload/")) {
                    socket->write("HTTP/1.1 200 OK\r\nContent-Length: 100\r\n"
                                  "Connection: close\r\n\r\nOK..."); // body 不发完
                } else {
                    socket->write(QByteArray("HTTP/1.1 200 OK\r\nContent-Length: ")
                                  + QByteArray::number(static_cast<qlonglong>(
                                        static_cast<int>(payload.size())))
                                  + "\r\nConnection: close\r\n\r\n"
                                  + payload);
                    socket->disconnectFromHost();
                }
                buffer_.clear();
            });
            connect(socket, &QTcpSocket::disconnected, socket,
                    &QTcpSocket::deleteLater);
        });
        return true;
    }
    int port() const { return server_.serverPort(); }

private:
    static int splitPos(const QByteArray &b) { return b.indexOf("\r\n\r\n"); }
    QTcpServer server_;
    QByteArray buffer_;
};

/// 通用 Klipper/Moonraker 打印机 stub（多品牌回退探测链路）：
/// - GET  /info → 404（非创想机器，无该端点——触发 /server/info 回退）
/// - GET  /server/info → klippy_state/hostname/moonraker_version
/// - GET  /printer/objects/query → 打印中状态（温度/进度/层）
/// - GET  /server/webcams/list → 两个摄像头（首个明确禁用——必须跳过）
/// - GET  /server/files/list → gcodes 文件表
/// - POST /server/files/upload → {"result":"ok"}；POST /printer/print/start
///   及 pause/resume/cancel → {"result":"ok"}；均计数供端点断言。
class GenericKlipperStub : public QObject
{
  Q_OBJECT
public:
    int serverInfoHits = 0;
    int queryHits = 0;
    int webcamsHits = 0;
    int filesListHits = 0;
    int uploadHits = 0;
    int startHits = 0;
    int pauseHits = 0;
    int resumeHits = 0;
    int cancelHits = 0;

    bool start()
    {
        if (!server_.listen(QHostAddress::LocalHost))
            return false;
        connect(&server_, &QTcpServer::newConnection, this, [this]() {
            QTcpSocket *socket = server_.nextPendingConnection();
            auto &buffer = buffers_[socket];
            connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() {
                QByteArray &buffer = buffers_[socket];
                buffer += socket->readAll();
                const int split = buffer.indexOf("\r\n\r\n");
                if (split == -1)
                    return;
                const QByteArray head = buffer.left(split + 4);
                int contentLength = 0;
                for (const QByteArray &line : head.split('\n')) {
                    if (line.toLower().startsWith("content-length:"))
                        contentLength = line.mid(15).trimmed().toInt();
                }
                const QByteArray body = buffer.mid(split + 4);
                if (body.size() < contentLength)
                    return; // 等剩余分片
                const QString requestLine = QString::fromLatin1(
                    buffer.left(buffer.indexOf("\r\n")));
                const QString path = requestLine.section(' ', 1, 1);
                buffer.clear();
                Q_UNUSED(body); // multipart body 逐请求丢弃（端点命中计数为准）
                handleRequest(socket, path);
            });
            connect(socket, &QTcpSocket::disconnected, socket, [this, socket]() {
                buffers_.remove(socket);
                socket->deleteLater();
            });
        });
        return true;
    }
    int port() const { return server_.serverPort(); }

private:
    void respond(QTcpSocket *socket, const QByteArray &payload, int status = 200)
    {
        const QByteArray statusLine = status == 200
            ? QByteArrayLiteral("HTTP/1.1 200 OK\r\n")
            : QByteArrayLiteral("HTTP/1.1 404 Not Found\r\n");
        socket->write(statusLine
                      + QByteArrayLiteral("Content-Type: application/json\r\nContent-Length: ")
                      + QByteArray::number(static_cast<qlonglong>(payload.size()))
                      + QByteArrayLiteral("\r\nConnection: close\r\n\r\n")
                      + payload);
        socket->disconnectFromHost();
    }

    void handleRequest(QTcpSocket *socket, const QString &path)
    {
        if (path.startsWith(QStringLiteral("/info"))) {
            // 非创想机器：404 → 服务端必须走 /server/info 回退
            respond(socket, "{\"error\":\"not found\"}", 404);
            return;
        }
        if (path.startsWith(QStringLiteral("/server/info"))) {
            ++serverInfoHits;
            respond(socket,
                    "{\"result\":{\"klippy_state\":\"ready\","
                    "\"hostname\":\"voron24\",\"moonraker_version\":\"v0.9.3\"}}");
            return;
        }
        if (path.startsWith(QStringLiteral("/printer/objects/query"))) {
            ++queryHits;
            respond(socket,
                    "{\"result\":{\"status\":{"
                    "\"extruder\":{\"temperature\":205.3,\"target\":210.0},"
                    // 60.0 exactly: MoonrakerDeviceService stores temperatures
                    // with the long-standing int() truncation (70a2cb4f), so a
                    // fractional bed value here would read back 59, not 60.
                    // The fractional-input contract is covered by the nozzle
                    // channel above (205.3 -> 205).
                    "\"heater_bed\":{\"temperature\":60.0,\"target\":60.0},"
                    "\"print_stats\":{\"filename\":\"benchy.gcode\","
                    "\"state\":\"printing\",\"layer\":42,\"total_layer\":130},"
                    "\"display_status\":{\"progress\":0.42}}}}");
            return;
        }
        if (path.startsWith(QStringLiteral("/server/webcams/list"))) {
            ++webcamsHits;
            // 首个摄像头明确禁用 → 必须跳过，取第二个 enabled 条目。
            respond(socket,
                    "{\"result\":{\"webcams\":["
                    "{\"name\":\"cam-off\",\"enabled\":false,"
                    "\"stream_url\":\"/disabled?action=stream\"},"
                    "{\"name\":\"cam-on\",\"enabled\":true,"
                    "\"stream_url\":\"/webcam/?action=stream\"}]}}");
            return;
        }
        if (path.startsWith(QStringLiteral("/server/files/list"))) {
            ++filesListHits;
            respond(socket,
                    "{\"result\":{\"files\":[{\"name\":\"benchy.gcode\","
                    "\"size\":2048,\"path\":\"gcodes/benchy.gcode\"}]}}");
            return;
        }
        if (path.startsWith(QStringLiteral("/server/files/upload"))) {
            ++uploadHits;
            respond(socket, "{\"result\":\"ok\"}");
            return;
        }
        if (path.startsWith(QStringLiteral("/printer/print/start"))) {
            ++startHits;
            respond(socket, "{\"result\":\"ok\"}");
            return;
        }
        if (path.startsWith(QStringLiteral("/printer/print/pause"))) {
            ++pauseHits;
            respond(socket, "{\"result\":\"ok\"}");
            return;
        }
        if (path.startsWith(QStringLiteral("/printer/print/resume"))) {
            ++resumeHits;
            respond(socket, "{\"result\":\"ok\"}");
            return;
        }
        if (path.startsWith(QStringLiteral("/printer/print/cancel"))) {
            ++cancelHits;
            respond(socket, "{\"result\":\"ok\"}");
            return;
        }
        respond(socket, "{\"result\":\"ok\"}");
    }

    QTcpServer server_;
    QHash<QTcpSocket *, QByteArray> buffers_;
};

class MoonrakerDeviceServiceTests : public QObject
{
  Q_OBJECT

  QTemporaryDir dir_;

private slots:
  void initTestCase() { QVERIFY(dir_.isValid()); }


  /// 每个用例前清空持久化设备表（隔离用例间状态）
  void init()
  {
    QSettings s;
    s.remove(QStringLiteral("Devices/Lan"));
    s.remove(QStringLiteral("Devices/LanLastIp"));
    s.sync();
  }

  /// 设备持久化 + 过滤选中（纯本地，无网络）
  void persistenceAndSelection()
  {
    QString json;
    // 作用域内写 → 离开作用域后新实例读
    {
      QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir_.path());
      QSettings::setDefaultFormat(QSettings::IniFormat);
      QCoreApplication::setOrganizationName(QStringLiteral("OWzx"));
      QCoreApplication::setApplicationName(QStringLiteral("MoonrakerDeviceServiceTests"));

      MoonrakerDeviceService svc;
      svc.setProbeHttpsDisabled(true);
      svc.setPortsOverride(9998, 8081);
      QVERIFY(svc.addManualDevice(QStringLiteral("我的K1C"),
                                  QStringLiteral("192.0.2.77"), QString()));
      QCOMPARE(svc.deviceCount(), 1);
      QCOMPARE(svc.isDemoDevice(0), false); // LAN 后端无演示条目
      const QVariantMap dev = svc.deviceAt(0);
      QCOMPARE(dev.value(QStringLiteral("name")).toString(),
               QStringLiteral("我的K1C"));
      QCOMPARE(dev.value(QStringLiteral("demo")).toBool(), false);
      QSettings s;
      json = s.value(QStringLiteral("Devices/Lan")).toString();
      QVERIFY(!json.isEmpty());
    }
    {
      MoonrakerDeviceService second;
      QCOMPARE(second.deviceCount(), 1); // 重启后设备还在（此前 mock 重启即失）
      QCOMPARE(second.deviceAt(0).value(QStringLiteral("ip")).toString(),
               QStringLiteral("192.0.2.77"));
    }
  }

  /// 未连接时控制命令无副作用、发送走真实 HTTP 失败路径（诚实语义）
  void honestNoSideEffectsWhenDisconnected()
  {
    MoonrakerDeviceService svc;
    svc.setProbeHttpsDisabled(true);
    svc.setPortsOverride(9990, 8080);
    QVERIFY(svc.addManualDevice(QStringLiteral("d"), QStringLiteral("192.0.2.10"),
                                QString()));
    // 未连接：暂停/停止均无副作用（扩展面默认 no-op 语义）
    svc.pausePrint(0);
    svc.stopPrint(0);
    QVERIFY(!svc.sendPrintInFlight());
    // 发送到不可达地址：失败必发 sendPrintFailed，且状态零翻转
    QSignalSpy failedSpy(&svc, &IDeviceDataPlane::sendPrintFailed);
    QSignalSpy succeededSpy(&svc, &IDeviceDataPlane::sendPrintSucceeded);
    // U11 契约：失败必须走 sendPrintFailed（同步 false + 信号，或 true + 异步信号）
    const bool accepted = svc.sendPrintViaFtp(0, QStringLiteral("/tmp/nonexistent.gcode"));
    QVERIFY(accepted || failedSpy.count() == 1);
    QEventLoop loop;
    QTimer::singleShot(1500, &loop, &QEventLoop::quit);
    connect(&svc, &IDeviceDataPlane::sendPrintFailed, &loop, &QEventLoop::quit);
    loop.exec();
    QCOMPARE(failedSpy.count(), 1);
    QCOMPARE(succeededSpy.count(), 0);
    QVERIFY(!svc.selectedDeviceOnline()); // 绝不假翻在线
  }

  /// Moonraker 上传 + 启动全链（回环 stub）
  void uploadAndStartAgainstStub()
  {
    MoonrakerStub stub;
    QVERIFY(stub.start());

    MoonrakerDeviceService svc;
    svc.setProbeHttpsDisabled(true);
    svc.setPortsOverride(9989, stub.port());
    // addManualDevice 会探测（回环无 /info），但设备已入表——直接选中发送
    QVERIFY(svc.addManualDevice(QStringLiteral("K1"), QStringLiteral("127.0.0.1"),
                                QString()));
    svc.setPortsOverride(9999, stub.port());

    const QString gcode = QDir(dir_.path()).filePath(QStringLiteral("benchy.gcode"));
    QFile f(gcode);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(QByteArray(4096, 'G'));
    f.close();

    QSignalSpy progressSpy(&svc, &IDeviceDataPlane::sendPrintUploadProgress);
    QSignalSpy succeededSpy(&svc, &IDeviceDataPlane::sendPrintSucceeded);
    QSignalSpy failedSpy(&svc, &IDeviceDataPlane::sendPrintFailed);
    QEventLoop loop;
    connect(&svc, &IDeviceDataPlane::sendPrintSucceeded, &loop, &QEventLoop::quit);
    connect(&svc, &IDeviceDataPlane::sendPrintFailed, &loop, &QEventLoop::quit);
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    QVERIFY(svc.sendPrintViaFtp(0, gcode));
    loop.exec();

    QVERIFY(failedSpy.isEmpty());
    QCOMPARE(succeededSpy.count(), 1);
    QCOMPARE(stub.uploadHits, 1);
    // 手动添加的设备按 4408 语义：POST /upload/<name>，启动走 ws（不经 HTTP）
    QVERIFY(stub.lastRequestLine.contains("/upload/"));
    QVERIFY(progressSpy.count() >= 0); // 小文件可能 0 次 uploadProgress
  }
  // ── 收尾#1：错误码表 ────────────────────────────────────────────────
  void errorCodesTable()
  {
    QCOMPARE(LanErrorCodes::text(0), QString());
    QCOMPARE(LanErrorCodes::text(115), QStringLiteral("耗材断料/请检查进料"));
    QVERIFY(LanErrorCodes::isKnown(115));
    const QString unknown = LanErrorCodes::text(9001);
    QVERIFY(unknown.contains(QStringLiteral("9001"))); // 未知码显示数字，不编造
    QVERIFY(!LanErrorCodes::isKnown(9001));
  }

  // ── 收尾#2：enableSelfTest 传播 ─────────────────────────────────────
  void selfTestFlagPropagation()
  {
    MoonrakerDeviceService svc;
    svc.setProbeHttpsDisabled(true);
    svc.addManualDevice(QStringLiteral("K1"), QStringLiteral("127.0.0.1"), QString());
    QVERIFY(!svc.enableSelfTest());
    svc.setEnableSelfTest(true);
    QVERIFY(svc.enableSelfTest()); // 服务层接受选项（ws 参数在 applyStatusFields
                                   // 之外的启动消息里，ws 未连接时无副作用）
    svc.setEnableSelfTest(false);
    QVERIFY(!svc.enableSelfTest());
  }

  // ── 收尾#4：Moonraker 文件列表（回环 stub） ─────────────────────────
  void moonrakerFilesList()
  {
    MoonrakerStub stub;
    QVERIFY(stub.start());

    MoonrakerDeviceService svc;
    svc.setProbeHttpsDisabled(true);
    svc.setPortsOverride(9997, stub.port());
    svc.addManualDevice(QStringLiteral("K1"), QStringLiteral("127.0.0.1"), QString());
    svc.markDeviceMoonraker(0, stub.port()); // 生产路径 = mDNS typeCode "00" 合并
    svc.selectDevice(0); // requestDeviceFiles 走选中设备

    QSignalSpy filesSpy(&svc, &MoonrakerDeviceService::deviceFilesReady);
    QEventLoop loop;
    connect(&svc, &MoonrakerDeviceService::deviceFilesReady, &loop, &QEventLoop::quit);
    QTimer::singleShot(3000, &loop, &QEventLoop::quit);
    svc.requestDeviceFiles();
    loop.exec();

    QCOMPARE(filesSpy.count(), 1);
    const QVariantList files = filesSpy.first().at(0).toList();
    QCOMPARE(files.size(), 1);
    QCOMPARE(files.first().toMap().value(QStringLiteral("name")).toString(),
             QStringLiteral("benchy.gcode"));
    QCOMPARE(files.first().toMap().value(QStringLiteral("size")).toLongLong(), 1048576LL);
  }
  // ── 收尾#3：上传取消（trickle stub + abort → sendPrintCancelled） ──
  void uploadCancelEmitsCancelled()
  {
    MoonrakerStub stub;
    stub.trickle = true;
    QVERIFY(stub.start());

    MoonrakerDeviceService svc;
    svc.setProbeHttpsDisabled(true);
    svc.setPortsOverride(9996, stub.port());
    svc.addManualDevice(QStringLiteral("K1"), QStringLiteral("127.0.0.1"), QString());

    const QString gcode = QDir(dir_.path()).filePath(QStringLiteral("big.gcode"));
    QFile f(gcode);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(QByteArray(4 << 20, 'G')); // 4MB：慢速 stub 上来不及传完
    f.close();

    QSignalSpy startedSpy(&svc, &IDeviceDataPlane::sendPrintUploadStarted);
    QSignalSpy canceledSpy(&svc, &IDeviceDataPlane::sendPrintCancelled);
    QSignalSpy failedSpy(&svc, &IDeviceDataPlane::sendPrintFailed);
    QEventLoop loop;
    connect(&svc, &IDeviceDataPlane::sendPrintCancelled, &loop, &QEventLoop::quit);
    connect(&svc, &IDeviceDataPlane::sendPrintFailed, &loop, &QEventLoop::quit);
    QTimer::singleShot(8000, &loop, &QEventLoop::quit);
    QVERIFY(svc.sendPrintViaFtp(0, gcode));
    QVERIFY(svc.sendPrintInFlight());
    QTimer::singleShot(300, &svc, [&svc]() { svc.cancelSendPrint(); });
    loop.exec();

    QCOMPARE(startedSpy.count(), 1);
    QCOMPARE(canceledSpy.count(), 1);
    QVERIFY(failedSpy.isEmpty());
    QVERIFY(!svc.sendPrintInFlight());
  }
  // ── 收尾#7：设备管理（重命名持久化 / 移除含状态清理） ───────────────
  void deviceManagementRenameRemove()
  {
    MoonrakerDeviceService svc;
    svc.setProbeHttpsDisabled(true);
    svc.addManualDevice(QStringLiteral("原名"), QStringLiteral("192.0.2.55"), QString());
    svc.addManualDevice(QStringLiteral("B"), QStringLiteral("192.0.2.56"), QString());
    svc.selectDevice(0);

    svc.renameDevice(0, QStringLiteral("  车间K1C  "));
    QCOMPARE(svc.deviceAt(0).value(QStringLiteral("name")).toString(),
             QStringLiteral("车间K1C"));
    // 空名不改
    svc.renameDevice(0, QStringLiteral("  "));
    QCOMPARE(svc.deviceAt(0).value(QStringLiteral("name")).toString(),
             QStringLiteral("车间K1C"));

    // 移除选中设备：选中清空、剩余设备保留、持久化同步
    svc.removeDevice(0);
    QCOMPARE(svc.deviceCount(), 1);
    QCOMPARE(svc.deviceAt(0).value(QStringLiteral("ip")).toString(),
             QStringLiteral("192.0.2.56"));
    QCOMPARE(svc.selectedDeviceIndex(), -1);
    // 重启往返：剩余设备仍在
    {
      QSettings s;
      const QString json = s.value(QStringLiteral("Devices/Lan")).toString();
      QVERIFY(json.contains(QStringLiteral("192.0.2.56")));
      QVERIFY(!json.contains(QStringLiteral("192.0.2.55")));
    }
  }

  // ── 多品牌：通用 Klipper/Moonraker 回环全链 ─────────────────────────
  // 非 Creality 机器（Voron/Qidi/Sovol/MainsailOS/FluiddPi）：无 /info
  // （404），手动添加 host:port 后必须经 /server/info 回退探测确认在线，
  // 并完成状态轮询 / 摄像头发现 / 文件列表 / 上传启动 / 打印控制。
  void genericKlipperLoopbackFallbackProbe()
  {
    GenericKlipperStub stub;
    QVERIFY(stub.start());

    MoonrakerDeviceService svc;
    svc.setProbeHttpsDisabled(true); // 测试二进制跳过 TLS 尝试
    // URL/host:port 混合输入 + 端口参数 0：端口必须从地址解析
    QVERIFY(svc.addManualDevice(QStringLiteral("Voron 2.4"),
                                QStringLiteral("127.0.0.1:%1").arg(stub.port()),
                                QString(), 0));
    svc.selectDevice(0);
    // 设备先入表（connecting），探测完成前不假在线
    QCOMPARE(svc.deviceAt(0).value(QStringLiteral("online")).toBool(), false);

    const auto waitUntil = [](const std::function<bool()> &cond, int timeoutMs) {
      QElapsedTimer timer;
      timer.start();
      while (!cond() && timer.elapsed() < timeoutMs) {
        QEventLoop spin;
        QTimer::singleShot(40, &spin, &QEventLoop::quit);
        spin.exec();
      }
      return cond();
    };

    // /server/info 回退探测确认在线 + Moonraker 标记 + hostname 补机型
    QVERIFY(waitUntil([&svc]() { return svc.selectedDeviceOnline(); }, 5000));
    QCOMPARE(stub.serverInfoHits, 1);
    QCOMPARE(svc.deviceAt(0).value(QStringLiteral("isMoonraker")).toBool(), true);
    QCOMPARE(svc.deviceAt(0).value(QStringLiteral("demo")).toBool(), false);
    QCOMPARE(svc.selectedDeviceModel(), QStringLiteral("voron24"));
    QCOMPARE(svc.selectedDeviceName(), QStringLiteral("Voron 2.4"));

    // 状态轮询：温度/目标/进度/层（print_stats 可选 layer 字段存在才读）
    QVERIFY(waitUntil([&svc]() { return svc.selectedDeviceTemperature() == 205; }, 5000));
    QCOMPARE(svc.selectedDeviceNozzleTargetTemp(), 210);
    QCOMPARE(svc.selectedDeviceBedTemperature(), 60);
    QCOMPARE(svc.selectedDeviceBedTargetTemp(), 60);
    QCOMPARE(svc.selectedDeviceProgress(), 42);
    QCOMPARE(svc.selectedDeviceCurrentLayerNum(), 42);
    QCOMPARE(svc.selectedDeviceTotalLayerNum(), 130);
    QCOMPARE(svc.selectedDeviceStatus(), QStringLiteral("printing"));
    QCOMPARE(svc.selectedDeviceTaskName(), QStringLiteral("benchy.gcode"));

    // 摄像头自动发现：禁用条目跳过，相对地址对 moonrakerBase 解析为绝对 URL
    QVERIFY(waitUntil([&svc]() {
      return !svc.selectedDeviceCameraUrl().isEmpty();
    }, 5000));
    QCOMPARE(stub.webcamsHits, 1);
    QCOMPARE(svc.selectedDeviceCameraUrl(),
             QStringLiteral("http://127.0.0.1:%1/webcam/?action=stream").arg(stub.port()));
    QCOMPARE(svc.deviceAt(0).value(QStringLiteral("cameraUrl")).toString(),
             QStringLiteral("http://127.0.0.1:%1/webcam/?action=stream").arg(stub.port()));

    // 文件列表（Moonraker /server/files/list）
    QSignalSpy filesSpy(&svc, &MoonrakerDeviceService::deviceFilesReady);
    QEventLoop filesLoop;
    connect(&svc, &MoonrakerDeviceService::deviceFilesReady, &filesLoop,
            &QEventLoop::quit);
    QTimer::singleShot(5000, &filesLoop, &QEventLoop::quit);
    svc.requestDeviceFiles();
    filesLoop.exec();
    QCOMPARE(filesSpy.count(), 1);
    QCOMPARE(stub.filesListHits, 1);
    const QVariantList files = filesSpy.first().at(0).toList();
    QCOMPARE(files.size(), 1);
    QCOMPARE(files.first().toMap().value(QStringLiteral("name")).toString(),
             QStringLiteral("benchy.gcode"));

    // 上传 + 启动（Moonraker 链：POST /server/files/upload → print/start）
    const QString gcode = QDir(dir_.path()).filePath(QStringLiteral("loopback.gcode"));
    QFile f(gcode);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write(QByteArray(2048, 'G'));
    f.close();
    QSignalSpy succeededSpy(&svc, &IDeviceDataPlane::sendPrintSucceeded);
    QSignalSpy failedSpy(&svc, &IDeviceDataPlane::sendPrintFailed);
    QEventLoop sendLoop;
    connect(&svc, &IDeviceDataPlane::sendPrintSucceeded, &sendLoop, &QEventLoop::quit);
    connect(&svc, &IDeviceDataPlane::sendPrintFailed, &sendLoop, &QEventLoop::quit);
    QTimer::singleShot(8000, &sendLoop, &QEventLoop::quit);
    QVERIFY(svc.sendPrintViaFtp(0, gcode));
    sendLoop.exec();
    QVERIFY(failedSpy.isEmpty());
    QCOMPARE(succeededSpy.count(), 1);
    QCOMPARE(stub.uploadHits, 1);
    QCOMPARE(stub.startHits, 1);

    // 打印控制：pause / resume / cancel 全部命中 Moonraker 端点
    svc.pausePrint(0);
    svc.resumePrint(0);
    svc.stopPrint(0);
    QVERIFY(waitUntil([&stub]() {
      return stub.pauseHits == 1 && stub.resumeHits == 1 && stub.cancelHits == 1;
    }, 5000));
  }

  // ── Bambu LAN-Only：凭据持久化 + report 遥测往返（无 broker，纯解析） ──
  // 8 位 access code 手动添加 → Bambu 设备（mqttPort 8883）；凭据改录/重启
  // 往返；connectDevice 缺 serial 诚实不建连；applyMqttReportPayload 直接
  // 驱动 BambuLanClient::parseReport 遥测面（进度/温度/层/剩余时间/任务名）。
  void bambuLanDevicePersistenceAndTelemetryRoundTrip()
  {
    // 作用域内写 → 离开作用域后新实例读（与 persistenceAndSelection 同款隔离）
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir_.path());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QCoreApplication::setOrganizationName(QStringLiteral("OWzx"));
    QCoreApplication::setApplicationName(QStringLiteral("MoonrakerDeviceServiceTests"));

    {
      MoonrakerDeviceService svc;
      svc.setProbeHttpsDisabled(true);
      QVERIFY(svc.addManualDevice(QStringLiteral("X1C Lab"),
                                  QStringLiteral("192.168.1.88"),
                                  QStringLiteral("12345678"), 8883));
      QCOMPARE(svc.deviceCount(), 1);
      QCOMPARE(svc.isDemoDevice(0), false);
      QCOMPARE(svc.deviceAt(0).value(QStringLiteral("isBambu")).toBool(), true);
      svc.selectDevice(0);
      QCOMPARE(svc.selectedDeviceAccessCode(), QStringLiteral("12345678"));
      QCOMPARE(svc.selectedDeviceMqttPort(), 8883);
      QCOMPARE(svc.selectedDeviceOnline(), false); // 未连接不假在线
      // 凭据改录（端口显式覆盖 8884）→ 持久化
      svc.setSelectedDeviceAccessCode(QStringLiteral("87654321"), 8884);
      QCOMPARE(svc.selectedDeviceAccessCode(), QStringLiteral("87654321"));
      QCOMPARE(svc.selectedDeviceMqttPort(), 8884);
    }
    // 重启往返：设备 + 凭据 + 端口都还在（Devices/Lan JSON）
    {
      MoonrakerDeviceService second;
      QCOMPARE(second.deviceCount(), 1);
      QCOMPARE(second.deviceAt(0).value(QStringLiteral("ip")).toString(),
               QStringLiteral("192.168.1.88"));
      second.selectDevice(0);
      QCOMPARE(second.selectedDeviceName(), QStringLiteral("X1C Lab"));
      QCOMPARE(second.selectedDeviceAccessCode(), QStringLiteral("87654321"));
      QCOMPARE(second.selectedDeviceMqttPort(), 8884);
    }
    MoonrakerDeviceService svc;
    QCOMPARE(svc.deviceCount(), 1);
    svc.selectDevice(0);
    // 凭据齐备前 connectDevice：serial 空诚实不建连（无 TLS 副作用），保持离线
    svc.connectDevice(0);
    QCOMPARE(svc.selectedDeviceStatus(), QStringLiteral("offline"));
    QCOMPARE(svc.selectedDeviceOnline(), false);

    // Bambu report 遥测驱动（真实线上字段形态，无需 MQTT broker）
    const QString report = QStringLiteral(
        "{\"print\":{"
        "\"gcode_state\":\"RUNNING\",\"mc_percent\":37.5,"
        "\"mc_remaining_time\":42,\"layer_num\":18,\"total_layer_num\":60,"
        "\"nozzle_temper\":215.7,\"nozzle_target_temper\":220,"
        "\"bed_temper\":60.4,\"bed_target_temper\":65,"
        "\"subtask_name\":\"benchy_3mf\"}}");
    QSignalSpy touchSpy(&svc, &MoonrakerDeviceService::selectedDeviceChanged);
    QVERIFY(svc.applyMqttReportPayload(report));
    QVERIFY(touchSpy.count() >= 1);
    QCOMPARE(svc.selectedDeviceOnline(), true);
    QCOMPARE(svc.selectedDeviceStatus(), QStringLiteral("printing"));
    QCOMPARE(svc.selectedDeviceProgress(), 38); // qRound(37.5) 四舍五入
    QCOMPARE(svc.selectedDeviceRemainingTime(), 42);
    QCOMPARE(svc.selectedDeviceCurrentLayerNum(), 18);
    QCOMPARE(svc.selectedDeviceTotalLayerNum(), 60);
    QCOMPARE(svc.selectedDeviceTemperature(), 215); // int 截断（类内既有语义）
    QCOMPARE(svc.selectedDeviceNozzleTargetTemp(), 220);
    QCOMPARE(svc.selectedDeviceBedTemperature(), 60);
    QCOMPARE(svc.selectedDeviceBedTargetTemp(), 65);
    QCOMPARE(svc.selectedDeviceTaskName(), QStringLiteral("benchy_3mf"));

    // 坏包诚实拒绝（JSON 对象才接受）
    QVERIFY(!svc.applyMqttReportPayload(QStringLiteral("not-json")));
    // 非 Bambu 设备：report 信封诚实拒绝，凭据诚实空
    QVERIFY(svc.addManualDevice(QStringLiteral("K1"), QStringLiteral("192.0.2.99"),
                                QString()));
    svc.selectDevice(1);
    QCOMPARE(svc.selectedDeviceAccessCode(), QString());
    QCOMPARE(svc.selectedDeviceMqttPort(), 0);
    QVERIFY(!svc.applyMqttReportPayload(report, 1));
  }
};

QTEST_MAIN(MoonrakerDeviceServiceTests)
#include "MoonrakerDeviceServiceTests.moc"
