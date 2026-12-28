#pragma once

#include <functional>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>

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
public:
    int serverInfoHits = 0;
    int queryHits = 0;
    int webcamsHits = 0;
    bool invalidStatus = false;
    bool holdWebcam = false;
    QPointer<QTcpSocket> webcam;
    void failWebcam() { respond(webcam, "{}", 404); }
    int filesListHits = 0;
    bool arrayFiles = false;
    int uploadHits = 0;
    bool holdUpload = false;
    int startHits = 0;
    std::function<void()> beforeStartReply;
    int pauseHits = 0;
    int resumeHits = 0;
    int cancelHits = 0;

    bool start()
    {
        if (!server_.listen(QHostAddress::LocalHost))
            return false;
        connect(&server_, &QTcpServer::newConnection, this, [this]() {
            QTcpSocket *socket = server_.nextPendingConnection();
            // Keep partial requests with their connection. The server can
            // disconnect pending sockets while destroying its children.
            connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer = QByteArray{}]() mutable {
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
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        });
        return true;
    }
    int port() const { return server_.serverPort(); }

private:
    void respond(QTcpSocket *socket, const QByteArray &payload, int status = 200)
    {
        if (!socket)
            return;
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
            if (invalidStatus) {
                respond(socket, R"({"error":{"message":"not ready"}})");
                return;
            }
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
            if (holdWebcam) {
                webcam = socket;
                return;
            }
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
            if (arrayFiles) {
                respond(socket, R"({"result":[{"path":"jobs/part.gcode","size":128}]})");
                return;
            }
            respond(socket,
                    "{\"result\":{\"files\":[{\"name\":\"benchy.gcode\","
                    "\"size\":2048,\"path\":\"gcodes/benchy.gcode\"}]}}");
            return;
        }
        if (path.startsWith(QStringLiteral("/server/files/upload"))) {
            ++uploadHits;
            if (holdUpload) return;
            respond(socket, "{\"result\":\"ok\"}");
            return;
        }
        if (path.startsWith(QStringLiteral("/printer/print/start"))) {
            ++startHits;
            if (beforeStartReply) beforeStartReply();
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
};
