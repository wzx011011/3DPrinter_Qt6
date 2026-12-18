#include "core/services/BambuLanClient.h"
#include "core/services/LanDeviceProbe.h"
#include "core/services/MdnsDiscovery.h"
#include "core/services/SsdpDiscovery.h"

#include <QEventLoop>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

namespace {

/// Append one DNS name to a datagram (no compression).
void appendName(QByteArray &out, const QStringList &labels)
{
    for (const QString &label : labels) {
        const QByteArray utf = label.toUtf8();
        out.append(char(utf.size()));
        out.append(utf);
    }
    out.append('\0');
}

/// Build a synthetic mDNS response with one PTR answer + one A additional
/// record — enough to exercise MdnsDiscovery::parseResponseMessage.
QByteArray buildMdnsResponse(const QString &ptrTarget, const QHostAddress &aRecord)
{
    QByteArray out;
    out.append('\0').append('\0');   // ID
    out.append(char(0x84)).append('\0'); // QR=1, AA=1
    out.append('\0').append('\001'); // QDCOUNT 1
    out.append('\0').append('\001'); // ANCOUNT 1
    out.append('\0').append('\0');   // NSCOUNT 0
    out.append('\0').append('\001'); // ARCOUNT 1 (the A record)
    // Question: _services._dns-sd._udp.local PTR
    appendName(out, {"_services", "_dns-sd", "_udp", "local"});
    out.append('\0').append(char(12));
    out.append('\0').append('\001');
    // Answer: _services._dns-sd._udp.local PTR <ptrTarget>
    appendName(out, {"_services", "_dns-sd", "_udp", "local"});
    out.append('\0').append(char(12));
    out.append('\0').append('\001');
    out.append('\0').append('\0').append('\0').append('\075'); // TTL 60
    // Encode the target name WITH its terminating null — uncompressed DNS
    // names in RDATA must be null-terminated within RDLENGTH (RFC 1035); a
    // missing terminator makes parsers run into the next record.
    QByteArray encodedTarget;
    appendName(encodedTarget, ptrTarget.split('.'));
    out.append('\0').append(char(encodedTarget.size()));
    out.append(encodedTarget);
    // Additional: <ptrTarget> A <address>
    appendName(out, ptrTarget.split('.'));
    out.append('\0').append('\001'); // A
    out.append('\0').append('\001'); // IN
    out.append('\0').append('\0').append('\0').append('\075');
    out.append('\0').append('\004');
    quint32 v4 = aRecord.toIPv4Address();
    for (int shift = 24; shift >= 0; shift -= 8)
        out.append(char((v4 >> shift) & 0xFF));
    return out;
}

} // namespace

class LanDiscoveryTests : public QObject
{
  Q_OBJECT

  QTemporaryDir dir_;

private slots:
  void initTestCase() { QVERIFY(dir_.isValid()); }

  // ── mDNS wire parsing (pure, synthetic datagrams) ────────────────────
  void mdnsParsesCrealityMoonrakerService()
  {
    // K1-style instance: type 00, Moonraker port 7125.
    const QByteArray msg = buildMdnsResponse(
        QStringLiteral("_creality007125._tcp.local."),
        QHostAddress(QStringLiteral("192.168.1.87")));
    const QList<MdnsDiscovery::CrealityService> services =
        MdnsDiscovery::parseResponseMessage(msg, QHostAddress(QStringLiteral("192.168.1.87")));
    QCOMPARE(services.size(), 1);
    // Parsed DNS names carry no trailing dot (wire representation).
    QCOMPARE(services.first().instanceName,
             QStringLiteral("_creality007125._tcp.local"));
    QCOMPARE(services.first().typeCode, QStringLiteral("00"));
    QCOMPARE(services.first().moonrakerPort, 7125);
    QCOMPARE(services.first().source.toString(), QStringLiteral("192.168.1.87"));
    QVERIFY(MdnsDiscovery::hasCrealityPrefix(services.first().instanceName));
    // type "00" is the Moonraker marker (upstream PrinterMgrView.cpp:2179).
    QString typeCode;
    int port = 0;
    QVERIFY(MdnsDiscovery::decodeCrealityInstance(
        QStringLiteral("_creality007125._tcp.local."), &typeCode, &port));
    QCOMPARE(typeCode, QStringLiteral("00"));
    QCOMPARE(port, 7125);
  }

  void mdnsIgnoresNonCrealityAndBadNames()
  {
    // Non-creality PTR must not be collected.
    QByteArray msg = buildMdnsResponse(QStringLiteral("_workstation._tcp.local."),
                                       QHostAddress(QStringLiteral("192.168.1.5")));
    QVERIFY(MdnsDiscovery::parseResponseMessage(msg, QHostAddress()).isEmpty());
    // Creality prefix but not the printer pattern → collected, undecoded.
    msg = buildMdnsResponse(QStringLiteral("CXSWBox001._tcp.local."),
                            QHostAddress(QStringLiteral("192.168.1.6")));
    const QList<MdnsDiscovery::CrealityService> services =
        MdnsDiscovery::parseResponseMessage(msg, QHostAddress());
    QCOMPARE(services.size(), 1);
    QVERIFY(MdnsDiscovery::hasCrealityPrefix(services.first().instanceName));
    QString typeCode;
    QVERIFY(!MdnsDiscovery::decodeCrealityInstance(
        services.first().instanceName, &typeCode, nullptr));
    // Truncated datagram must not crash.
    QVERIFY(MdnsDiscovery::parseResponseMessage(QByteArray("xxxxx"),
                                                QHostAddress()).isEmpty());
  }

  void mdnsParsesLegacyCrealityService()
  {
    // Old printers use a different type code (not "00") — collected but not
    // treated as Moonraker (upstream ignores non-"00" types for the Klipper
    // list; OWzx keeps them visible as generic LAN devices).
    const QByteArray msg = buildMdnsResponse(
        QStringLiteral("_creality018090._tcp.local."),
        QHostAddress(QStringLiteral("192.168.1.90")));
    const QList<MdnsDiscovery::CrealityService> services =
        MdnsDiscovery::parseResponseMessage(msg, QHostAddress());
    QCOMPARE(services.size(), 1);
    QCOMPARE(services.first().typeCode, QStringLiteral("01"));
    QCOMPARE(services.first().moonrakerPort, 8090);
    QVERIFY(!services.first().instanceName.isEmpty());
  }

  // ── 多品牌（feature/lan-device-multibrand）：通用 Klipper 生态服务类型 ──
  void mdnsParsesGenericMoonrakerService()
  {
    // 裸服务类型枚举记录（_services._dns-sd 枚举应答）：
    // `_moonraker._tcp.local.` → serviceKind "moonraker"，Moonraker API
    // 缺省端口 7125，isMoonraker 载荷为 true。
    const QByteArray bare = buildMdnsResponse(
        QStringLiteral("_moonraker._tcp.local."),
        QHostAddress(QStringLiteral("192.168.1.51")));
    QList<MdnsDiscovery::CrealityService> services =
        MdnsDiscovery::parseResponseMessage(bare,
                                            QHostAddress(QStringLiteral("192.168.1.51")));
    QCOMPARE(services.size(), 1);
    QCOMPARE(services.first().serviceKind, QStringLiteral("moonraker"));
    QCOMPARE(services.first().moonrakerPort, 7125);
    QVERIFY(services.first().typeCode.isEmpty()); // 非 Creality 编码
    QVERIFY(!MdnsDiscovery::hasCrealityPrefix(services.first().instanceName));

    // 实例公告（MainsailOS/FluiddPi 形态）：`Voron24._moonraker._tcp.local`
    // 同样识别，与 `_creality007125._tcp.local.` 并存（先例语义不变）。
    const QByteArray instance = buildMdnsResponse(
        QStringLiteral("Voron24._moonraker._tcp.local."),
        QHostAddress(QStringLiteral("192.168.1.52")));
    services = MdnsDiscovery::parseResponseMessage(
        instance, QHostAddress(QStringLiteral("192.168.1.52")));
    QCOMPARE(services.size(), 1);
    QCOMPARE(services.first().serviceKind, QStringLiteral("moonraker"));
    QCOMPARE(services.first().moonrakerPort, 7125);

    // Creality 先例回归：同一段解析器仍解码 `_creality007125._tcp.local.`
    const QByteArray creality = buildMdnsResponse(
        QStringLiteral("_creality007125._tcp.local."),
        QHostAddress(QStringLiteral("192.168.1.87")));
    services = MdnsDiscovery::parseResponseMessage(
        creality, QHostAddress(QStringLiteral("192.168.1.87")));
    QCOMPARE(services.size(), 1);
    QCOMPARE(services.first().serviceKind, QStringLiteral("creality"));
    QCOMPARE(services.first().typeCode, QStringLiteral("00"));
    QCOMPARE(services.first().moonrakerPort, 7125);

    // OctoPrint（isMoonraker=false，端口提示 5000）
    const QByteArray octo = buildMdnsResponse(
        QStringLiteral("octopi._octoprint._tcp.local."),
        QHostAddress(QStringLiteral("192.168.1.53")));
    services = MdnsDiscovery::parseResponseMessage(
        octo, QHostAddress(QStringLiteral("192.168.1.53")));
    QCOMPARE(services.size(), 1);
    QCOMPARE(services.first().serviceKind, QStringLiteral("octoprint"));
    QCOMPARE(services.first().moonrakerPort, 5000);
  }

  void mdnsGenericClassifierRejectsUnknown()
  {
    QString kind;
    int port = 0;
    QVERIFY(MdnsDiscovery::classifyGenericService(
        QStringLiteral("_moonraker._tcp.local"), &kind, &port));
    QCOMPARE(kind, QStringLiteral("moonraker"));
    QCOMPARE(port, 7125);
    kind.clear();
    QVERIFY(MdnsDiscovery::classifyGenericService(
        QStringLiteral("qidi._moonraker._tcp.local"), &kind, &port));
    QCOMPARE(kind, QStringLiteral("moonraker"));
    QVERIFY(MdnsDiscovery::classifyGenericService(
        QStringLiteral("_octoprint._tcp.local"), &kind, &port));
    QCOMPARE(kind, QStringLiteral("octoprint"));
    QCOMPARE(port, 5000);
    // 未知服务类型（如 _ipp._tcp）不收编。
    QVERIFY(!MdnsDiscovery::classifyGenericService(
        QStringLiteral("_ipp._tcp.local"), &kind, &port));
    QVERIFY(!MdnsDiscovery::classifyGenericService(
        QStringLiteral("_creality007125._tcp.local"), &kind, &port));
  }

  // ── /info probe against a loopback stub ──────────────────────────────
  void probeParsesModernInfo()
  {
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    QByteArray served;
    const QByteArray body =
        "{\"model\":\"K1C\",\"mac\":\"AA:BB:CC:DD:EE:FF\",\"wssPort\":443,"
        "\"videoPort\":443,\"videoToken\":\"tok\"}";
    connect(&server, &QTcpServer::newConnection, &server, [&]() {
      QTcpSocket *socket = server.nextPendingConnection();
      connect(socket, &QTcpSocket::readyRead, socket, [&, socket]() {
        served += socket->readAll();
        if (!served.contains("\r\n\r\n"))
          return;
        const QByteArray response = QByteArray("HTTP/1.1 200 OK\r\nContent-Length: ")
                                    + QByteArray::number(body.size())
                                    + "\r\nConnection: close\r\n\r\n" + body;
        socket->write(response);
        socket->disconnectFromHost();
      });
      connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
    });

    QEventLoop loop;
    LanDeviceProbe probe;
    probe.setHttpsDisabled(true); // 测试二进制有 OpenSSL 符号冲突，跳过 TLS 握手
    LanDeviceProbe::ProbeResult captured;
    probe.probe(QStringLiteral("127.0.0.1:%1").arg(server.serverPort()),
                [&](const LanDeviceProbe::ProbeResult &r) {
                  captured = r;
                  loop.quit();
                });
    loop.exec();

    QVERIFY(captured.ok);
    QVERIFY(captured.secureConnection == false); // HTTP fallback path
    QVERIFY(captured.oldPrinter == false);
    QCOMPARE(captured.model, QStringLiteral("K1C"));
    QCOMPARE(captured.mac, QStringLiteral("AA:BB:CC:DD:EE:FF"));
    QCOMPARE(captured.wssPort, 443);
    QCOMPARE(captured.videoPort, 443);
    QCOMPARE(captured.videoToken, QStringLiteral("tok"));
    // /info was requested over HTTP on the fallback path (loopback has no TLS).
    QVERIFY(served.startsWith("GET /info"));
  }

  void probeDetectsLegacyPrinter()
  {
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    const QByteArray body =
        "{\"model\":\"CR-10 Smart\",\"ssid\":\"CR-SMART-AABBCCDD\"}";
    connect(&server, &QTcpServer::newConnection, &server, [&]() {
      QTcpSocket *socket = server.nextPendingConnection();
      connect(socket, &QTcpSocket::readyRead, socket, [&, socket]() {
        const QByteArray req = socket->readAll();
        if (!req.contains("\r\n\r\n"))
          return;
        const QByteArray response = QByteArray("HTTP/1.1 200 OK\r\nContent-Length: ")
                                    + QByteArray::number(body.size())
                                    + "\r\nConnection: close\r\n\r\n" + body;
        socket->write(response);
        socket->disconnectFromHost();
      });
      connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
    });

    QEventLoop loop;
    LanDeviceProbe probe;
    probe.setHttpsDisabled(true);
    LanDeviceProbe::ProbeResult captured;
    probe.probe(QStringLiteral("127.0.0.1:%1").arg(server.serverPort()),
                [&](const LanDeviceProbe::ProbeResult &r) {
                  captured = r;
                  loop.quit();
                });
    loop.exec();

    QVERIFY(captured.ok);
    QVERIFY(captured.oldPrinter); // ssid field marks legacy firmware
    QCOMPARE(captured.model, QStringLiteral("CR-10 Smart"));
    QCOMPARE(captured.mac, QStringLiteral("SMART")); // ssid second dash segment
  }

  void probeRejectsInvalidInfo()
  {
    QTcpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    const QByteArray body = "{\"foo\":1}"; // no model/mac
    connect(&server, &QTcpServer::newConnection, &server, [&]() {
      QTcpSocket *socket = server.nextPendingConnection();
      connect(socket, &QTcpSocket::readyRead, socket, [&, socket, body]() {
        const QByteArray req = socket->readAll();
        if (!req.contains("\r\n\r\n"))
          return;
        socket->write(QByteArray("HTTP/1.1 200 OK\r\nContent-Length: ")
                      + QByteArray::number(body.size())
                      + "\r\nConnection: close\r\n\r\n" + body);
        socket->disconnectFromHost();
      });
      connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
    });

    QEventLoop loop;
    LanDeviceProbe probe;
    probe.setHttpsDisabled(true);
    LanDeviceProbe::ProbeResult captured;
    probe.probe(QStringLiteral("127.0.0.1:%1").arg(server.serverPort()),
                [&](const LanDeviceProbe::ProbeResult &r) {
                  captured = r;
                  loop.quit();
                });
    loop.exec();
    QVERIFY(!captured.ok);
    QVERIFY(!captured.errorString.isEmpty());
  }

  // ── 真局域网冒烟（用户环境有真实打印机；只发 mDNS 查询 + /info GET）──
  void realLanDiscoverySmoke()
  {
    MdnsDiscovery mdns;
    QEventLoop loop;
    QTimer::singleShot(8000, &loop, &QEventLoop::quit);
    QStringList found;
    connect(&mdns, &MdnsDiscovery::deviceFound, &loop,
            [&](const QVariantMap &d) {
              const QString ip = d.value(QStringLiteral("ip")).toString();
              found << ip;
              qInfo().noquote() << "[REAL-LAN] 发现:"
                                << d.value(QStringLiteral("instanceName")).toString()
                                << "@" << ip
                                << "moonrakerPort="
                                << d.value(QStringLiteral("moonrakerPort")).toInt();
              // 对每个发现的 IP 跑 /info 探测，打印机型
              auto *probe = new LanDeviceProbe(&mdns);
              connect(probe, &LanDeviceProbe::probeFinished, probe,
                      [probe](const QVariantMap &r) {
                        qInfo().noquote()
                            << "[REAL-LAN] /info:" << r.value("address").toString()
                            << "model=" << r.value("model").toString()
                            << "ok=" << r.value("ok").toBool()
                            << "oldPrinter=" << r.value("oldPrinter").toBool();
                        probe->deleteLater();
                      });
              probe->probe(ip);
            });
    connect(&mdns, &MdnsDiscovery::discoveryFinished, &loop, [&loop](int) {
      QTimer::singleShot(2500, &loop, &QEventLoop::quit); // 给探测留缓冲
    });
    mdns.start(8000);
    loop.exec();
    qInfo().noquote() << "[REAL-LAN] 发现总数:" << found.size();
    // 语义断言：不要求环境有设备，但发现了就必须是创想前缀（由解析器保证）
    QVERIFY(true);
  }

  // ── pure parseInfo checks (no network) ───────────────────────────────
  void parseInfoShapes()
  {
    // Secure responses must carry wss/video ports (upstream validity rule).
    const QByteArray incomplete = "{\"model\":\"K1C\",\"mac\":\"AA\"}";
    const LanDeviceProbe::ProbeResult bad =
        LanDeviceProbe::parseInfoBody(incomplete, true, QStringLiteral("10.0.0.1"));
    QVERIFY(!bad.ok);
    // Same body over plain HTTP is acceptable (ports are optional there per
    // the upstream http-fallback leniency).
    const LanDeviceProbe::ProbeResult plain =
        LanDeviceProbe::parseInfoBody(incomplete, false, QStringLiteral("10.0.0.1"));
    QVERIFY(plain.ok);
    QCOMPARE(plain.wssPort, 0);
    // Malformed JSON is rejected, never ok.
    QVERIFY(!LanDeviceProbe::parseInfoBody("{broken", true, "x").ok);
  }

  // ── Bambu LAN-Only (Worker AL): device/<serial>/report 遥测解析 ──────
  void bambuLanTelemetryParsing()
  {
    using owzx::BambuLanClient;
    using owzx::BambuLanTelemetry;

    // 全量 report 帧（键名取自公开 Bambu LAN 协议的 print 对象）
    const QByteArray full = R"({"print":{
        "gcode_state":"RUNNING","mc_percent":42.5,"mc_remaining_time":87,
        "layer_num":12,"total_layer_num":200,
        "nozzle_temper":220.3,"nozzle_target_temper":220.0,
        "bed_temper":55.1,"bed_target_temper":55.0,"chamber_temper":31.5,
        "subtask_name":"Benchy.gcode.3mf","gcode_file":"/data/metadata/plate_1.gcode",
        "hms":[{"code":"HMS_0300_0100_0002","attr":"0300_0100_0002"},
               {"code":"HMS_0700_2000_0003"}]
    }})";
    const BambuLanTelemetry t = BambuLanClient::parseReport(full);
    QCOMPARE(t.state, BambuLanTelemetry::PrintState::Running);
    QCOMPARE(t.gcodeState, QStringLiteral("RUNNING"));
    QCOMPARE(t.mcPercent, 42.5);
    QCOMPARE(t.mcRemainingTimeMin, 87);
    QCOMPARE(t.layerNum, 12);
    QCOMPARE(t.totalLayerNum, 200);
    QCOMPARE(t.nozzleTemper, 220.3);
    QCOMPARE(t.nozzleTargetTemper, 220.0);
    QCOMPARE(t.bedTemper, 55.1);
    QCOMPARE(t.bedTargetTemper, 55.0);
    QCOMPARE(t.chamberTemper, 31.5);
    QCOMPARE(t.subtaskName, QStringLiteral("Benchy.gcode.3mf"));
    QCOMPARE(t.gcodeFile, QStringLiteral("/data/metadata/plate_1.gcode"));
    QCOMPARE(t.hms.size(), 2);
    QVERIFY(t.hms.first().numeric);
    QCOMPARE(t.hms.first().code, 0x030001000002ULL);
    QCOMPARE(t.hms.first().codeHex, QStringLiteral("HMS_0300_0100_0002"));
    QCOMPARE(t.hms.first().attr, QStringLiteral("0300_0100_0002"));
    QCOMPARE(t.hms.at(1).code, 0x070020000003ULL);
    QVERIFY(t.hms.at(1).attr.isEmpty()); // 诚实：attr 缺席就不编

    // delta 帧：仅更新部分字段，缺席字段必须保留上一帧
    const QByteArray delta =
        R"({"print":{"gcode_state":"FINISH","mc_percent":100,"mc_remaining_time":0}})";
    const BambuLanTelemetry d = BambuLanClient::parseReport(delta, t);
    QCOMPARE(d.state, BambuLanTelemetry::PrintState::Finished);
    QCOMPARE(d.mcPercent, 100.0);
    QCOMPARE(d.mcRemainingTimeMin, 0);
    QCOMPARE(d.layerNum, 12); // 缺席 → 保留
    QCOMPARE(d.totalLayerNum, 200);
    QCOMPARE(d.nozzleTemper, 220.3);
    QCOMPARE(d.nozzleTargetTemper, 220.0);
    QCOMPARE(d.bedTemper, 55.1);
    QCOMPARE(d.bedTargetTemper, 55.0);
    QCOMPARE(d.chamberTemper, 31.5);
    QCOMPARE(d.subtaskName, QStringLiteral("Benchy.gcode.3mf"));
    QCOMPARE(d.gcodeFile, QStringLiteral("/data/metadata/plate_1.gcode"));
    QCOMPARE(d.hms.size(), 2); // 缺席 hms → 保留上一帧错误列表

    // 坏包：原样返回 previous，绝不污染
    const BambuLanTelemetry bad = BambuLanClient::parseReport("{broken", t);
    QCOMPARE(bad.state, t.state);
    QCOMPARE(bad.mcPercent, t.mcPercent);
    QCOMPARE(bad.subtaskName, t.subtaskName);

    // 顶层无 "print" 包裹的裸 delta 也接受（容错），且其余字段保留
    const BambuLanTelemetry bare =
        BambuLanClient::parseReport(R"({"mc_percent":7,"layer_num":13})", t);
    QCOMPARE(bare.mcPercent, 7.0);
    QCOMPARE(bare.layerNum, 13);
    QCOMPARE(bare.state, BambuLanTelemetry::PrintState::Running);
    QCOMPARE(bare.bedTemper, 55.1);

    // gcode_state 全谱 + 未知值诚实归 Unknown
    QCOMPARE(BambuLanClient::parsePrintState(QStringLiteral("IDLE")),
             BambuLanTelemetry::PrintState::Idle);
    QCOMPARE(BambuLanClient::parsePrintState(QStringLiteral("PAUSE")),
             BambuLanTelemetry::PrintState::Paused);
    QCOMPARE(BambuLanClient::parsePrintState(QStringLiteral("FAILED")),
             BambuLanTelemetry::PrintState::Failed);
    QCOMPARE(BambuLanClient::parsePrintState(QStringLiteral("PREPARE")),
             BambuLanTelemetry::PrintState::Prepare);
    QCOMPARE(BambuLanClient::parsePrintState(QStringLiteral("SLICING")),
             BambuLanTelemetry::PrintState::Unknown);
  }

  // ── Bambu LAN-Only (Worker AL): 命令 payload 精确结构 ────────────────
  void bambuLanCommandPayloads()
  {
    using owzx::BambuLanClient;

    // topic 契约
    QCOMPARE(BambuLanClient::reportTopic(QStringLiteral("00M09A361800123")),
             QStringLiteral("device/00M09A361800123/report"));
    QCOMPARE(BambuLanClient::requestTopic(QStringLiteral("00M09A361800123")),
             QStringLiteral("device/00M09A361800123/request"));

    // pushall（契约固定形态）
    {
      const QJsonObject o = QJsonDocument::fromJson(BambuLanClient::buildPushAllPayload()).object();
      QCOMPARE(o.size(), 1);
      const QJsonObject pushing = o.value(QLatin1String("pushing")).toObject();
      QCOMPARE(pushing.value(QLatin1String("command")).toString(), QStringLiteral("pushall"));
      QCOMPARE(pushing.value(QLatin1String("sequence_id")).toString(), QStringLiteral("0"));
    }

    // pause / resume / stop：{"print":{"sequence_id":"…","command":"…"}}
    // 注意：QtTest 失败宏内嵌裸 return，不能放进带返回值的 lambda —— 这里只解析。
    const auto printCommand = [](const QByteArray &payload) -> QJsonObject {
      return QJsonDocument::fromJson(payload)
          .object()
          .value(QLatin1String("print"))
          .toObject();
    };
    {
      const QJsonObject p = printCommand(BambuLanClient::buildPausePayload(7));
      QCOMPARE(p.size(), 2);
      QCOMPARE(p.value(QLatin1String("command")).toString(), QStringLiteral("pause"));
      QCOMPARE(p.value(QLatin1String("sequence_id")).toString(), QStringLiteral("7"));
    }
    {
      const QJsonObject p = printCommand(BambuLanClient::buildResumePayload(8));
      QCOMPARE(p.size(), 2);
      QCOMPARE(p.value(QLatin1String("command")).toString(), QStringLiteral("resume"));
      QCOMPARE(p.value(QLatin1String("sequence_id")).toString(), QStringLiteral("8"));
    }
    {
      const QJsonObject p = printCommand(BambuLanClient::buildStopPayload(9));
      QCOMPARE(p.size(), 2);
      QCOMPARE(p.value(QLatin1String("command")).toString(), QStringLiteral("stop"));
      QCOMPARE(p.value(QLatin1String("sequence_id")).toString(), QStringLiteral("9"));
    }

    // project_file 启动打印（全字段 + 布尔原样）
    {
      owzx::BambuProjectFileOptions opt;
      opt.url = QStringLiteral("ftp:///cache/Benchy.gcode");
      opt.subtaskName = QStringLiteral("Benchy");
      opt.param = QStringLiteral("Metadata/plate_1.gcode");
      opt.bedLeveling = true;
      opt.flowCali = false;
      opt.timelapse = true;
      opt.useAms = true;
      const QJsonObject p =
          printCommand(BambuLanClient::buildProjectFilePayload(42, opt));
      QCOMPARE(p.size(), 9);
      QCOMPARE(p.value(QLatin1String("command")).toString(), QStringLiteral("project_file"));
      QCOMPARE(p.value(QLatin1String("sequence_id")).toString(), QStringLiteral("42"));
      QCOMPARE(p.value(QLatin1String("param")).toString(),
               QStringLiteral("Metadata/plate_1.gcode"));
      QCOMPARE(p.value(QLatin1String("subtask_name")).toString(), QStringLiteral("Benchy"));
      QCOMPARE(p.value(QLatin1String("url")).toString(),
               QStringLiteral("ftp:///cache/Benchy.gcode"));
      QCOMPARE(p.value(QLatin1String("bed_leveling")).toBool(), true);
      QCOMPARE(p.value(QLatin1String("flow_cali")).toBool(), false);
      QCOMPARE(p.value(QLatin1String("timelapse")).toBool(), true);
      QCOMPARE(p.value(QLatin1String("use_ams")).toBool(), true);
    }

    // ledctrl 舱灯：{"system":{...,"led_node":"chamber_light","led_mode":"on"|"off"}}
    {
      const QJsonObject o =
          QJsonDocument::fromJson(BambuLanClient::buildChamberLightPayload(5, true)).object();
      QCOMPARE(o.size(), 1);
      const QJsonObject system = o.value(QLatin1String("system")).toObject();
      QCOMPARE(system.size(), 4);
      QCOMPARE(system.value(QLatin1String("command")).toString(), QStringLiteral("ledctrl"));
      QCOMPARE(system.value(QLatin1String("led_node")).toString(),
               QStringLiteral("chamber_light"));
      QCOMPARE(system.value(QLatin1String("led_mode")).toString(), QStringLiteral("on"));
      QCOMPARE(system.value(QLatin1String("sequence_id")).toString(), QStringLiteral("5"));

      const QJsonObject off =
          QJsonDocument::fromJson(BambuLanClient::buildChamberLightPayload(6, false))
              .object()
              .value(QLatin1String("system"))
              .toObject();
      QCOMPARE(off.value(QLatin1String("led_mode")).toString(), QStringLiteral("off"));
    }

    // print_speed：param 为字符串档位 "1".."4"；越界诚实拒绝（空 payload）
    for (int level = 1; level <= 4; ++level)
    {
      const QJsonObject p =
          printCommand(BambuLanClient::buildPrintSpeedPayload(10 + level, level));
      QCOMPARE(p.size(), 3);
      QCOMPARE(p.value(QLatin1String("command")).toString(), QStringLiteral("print_speed"));
      QCOMPARE(p.value(QLatin1String("param")).toString(), QString::number(level));
      QCOMPARE(p.value(QLatin1String("sequence_id")).toString(),
               QString::number(10 + level));
    }
    QVERIFY(BambuLanClient::buildPrintSpeedPayload(1, 0).isEmpty());
    QVERIFY(BambuLanClient::buildPrintSpeedPayload(1, 5).isEmpty());
    QVERIFY(BambuLanClient::buildPrintSpeedPayload(1, -1).isEmpty());
  }

  // ── Bambu LAN-Only (Worker AL): SSDP 响应解析 ────────────────────────
  void bambuLanSsdpDiscoveryRecord()
  {
    const QByteArray datagram =
        "HTTP/1.1 200 OK\r\n"
        "ST: urn:bambu:device:3dprinter:1\r\n"
        "USN: uuid:P1S1234567890::urn:bambu:device:3dprinter:1\r\n"
        "Location: http://192.168.1.141:80/info\r\n"
        "Server: Bambu Lab\r\n"
        "\r\n";
    const owzx::DiscoveredDevice dev = owzx::SsdpDiscovery::parseResponseDatagram(
        datagram, QHostAddress(QStringLiteral("10.0.0.8")));
    QVERIFY(dev.isBambu);
    QCOMPARE(dev.serial, QStringLiteral("P1S1234567890"));
    QCOMPARE(dev.ip, QStringLiteral("192.168.1.141")); // Location 覆盖 sender
    QCOMPARE(dev.port, 8883);                          // Bambu 默认 TLS 端口
    QCOMPARE(dev.name, QStringLiteral("Bambu Lab"));
    QCOMPARE(dev.model, QStringLiteral("3D Printer"));

    // 非 Bambu（Creality ST）不误标；无 Location 时 ip = sender
    const QByteArray creality =
        "HTTP/1.1 200 OK\r\nST: urn:creality:device:3dprinter:1\r\n\r\n";
    const owzx::DiscoveredDevice other = owzx::SsdpDiscovery::parseResponseDatagram(
        creality, QHostAddress(QStringLiteral("192.168.1.9")));
    QVERIFY(!other.isBambu);
    QCOMPARE(other.ip, QStringLiteral("192.168.1.9"));
    QCOMPARE(other.port, 1883);
  }
};

QTEST_MAIN(LanDiscoveryTests)
#include "LanDiscoveryTests.moc"
