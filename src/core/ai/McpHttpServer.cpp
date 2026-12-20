// McpHttpServer implementation — MCP Streamable HTTP subset on loopback.
// See McpHttpServer.h for the protocol/security contract.

#include "McpHttpServer.h"

#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QThread>
#include <QTimer>
#include <QUrl>

namespace OWzx {
namespace {
constexpr const char *kServerName = "owzx-slicer";
constexpr const char *kServerVersion = "1.0";
constexpr const char *kDefaultProtocolVersion = "2025-06-18";
constexpr int kMaxRequestBytes = 4 * 1024 * 1024;  // 4 MiB request cap

QByteArray statusText(int code) {
  switch (code) {
    case 200: return "OK";
    case 202: return "Accepted";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 413: return "Payload Too Large";
    default: return "Error";
  }
}

QString headerValue(const QByteArray &headers, const char *name) {
  // Case-insensitive single-value header lookup over raw "k: v\r\n" lines.
  const QByteArray needle = QByteArray(name).toLower() + ':';
  const QList<QByteArray> lines = headers.split('\n');
  for (const QByteArray &raw : lines) {
    QByteArray line = raw.trimmed();
    if (line.toLower().startsWith(needle)) {
      return QString::fromLatin1(line.mid(int(needle.size())).trimmed());
    }
  }
  return QString();
}
}  // namespace

McpHttpServer::McpHttpServer(AppToolRegistry *registry, QObject *parent)
    : QObject(parent), registry_(registry) {
  if (registry_)
    connect(registry_, &QObject::destroyed, this, [this] {
      registry_ = nullptr;
      stop();
    });
  connect(&server_, &QTcpServer::newConnection, this,
          &McpHttpServer::onNewConnection);
}

bool McpHttpServer::start(quint16 port, const QString &token) {
  stop();
  if (!registry_ || token.isEmpty())
    return false;
  token_ = token;
  // F1: scripted relaunches (smoke.ps1 kills the old instance then starts a
  // new one ~600ms later) can reach here while the previous process is still
  // tearing its listener down, and the first listen() fails with
  // "address in use" -> the "AI MCP 服务器启动失败（端口被占用？）" toast.
  // A short backoff covers that teardown race; QTcpServer has no
  // SO_REUSEADDR control, and a busy port from a LIVE instance must keep
  // failing (that race is what the toast is for).
  for (int attempt = 0; attempt < 5; ++attempt) {
    if (server_.listen(QHostAddress::LocalHost, port))
    {
      emit started();
      return true;
    }
    QThread::msleep(150);
  }
  return false;
}

void McpHttpServer::stop() {
  const bool wasListening = server_.isListening();
  server_.close();
  // Closing the listener alone leaves authenticated requests alive.
  for (auto *socket : server_.findChildren<QTcpSocket *>(QString(), Qt::FindDirectChildrenOnly))
    socket->abort();
  token_.clear();
  if (wasListening)
    emit stopped();
}

void McpHttpServer::onNewConnection() {
  while (server_.hasPendingConnections()) {
    QTcpSocket *socket = server_.nextPendingConnection();
    connect(socket, &QTcpSocket::readyRead, this,
            [this, socket]() { onSocketReadyRead(socket); });
    connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
    // R-P1.K: a partial request whose body never completes used to pin the
    // socket forever (local processes could exhaust handles). Reap idle
    // connections after 30s; every readyRead restarts the timer.
    auto *idle = new QTimer(socket);
    idle->setSingleShot(true);
    idle->setInterval(30 * 1000);
    connect(idle, &QTimer::timeout, socket, &QTcpSocket::disconnectFromHost);
    idle->start();
  }
}

void McpHttpServer::onSocketReadyRead(QTcpSocket *socket) {
  if (QTimer *idle = socket->findChild<QTimer *>())
    idle->start();
  // One request per connection (Connection: close) — accumulate until the
  // full body per Content-Length is available, then dispatch.
  QByteArray buf = socket->property("buf").toByteArray();
  buf += socket->readAll();
  if (buf.size() > kMaxRequestBytes) {
    sendHttpResponse(socket, 413, {});
    socket->disconnectFromHost();
    return;
  }
  const int headerEnd = buf.indexOf("\r\n\r\n");
  if (headerEnd < 0) {
    if (buf.size() > 32 * 1024) {  // header section alone is oversized
      sendHttpResponse(socket, 400, {});
      socket->disconnectFromHost();
    } else {
      socket->setProperty("buf", buf);
    }
    return;
  }
  const QByteArray headers = buf.left(headerEnd);
  const QByteArray body = buf.mid(headerEnd + 4);

  bool ok = false;
  const int contentLength = headerValue(headers, "Content-Length").toInt(&ok);
  if (!ok || contentLength < 0) {
    // R-P1.K: a malformed Content-Length is a bad request -- reject it
    // instead of waiting forever for a body that was never promised.
    sendHttpResponse(socket, 400, {});
    socket->disconnectFromHost();
    return;
  }
  if (contentLength > kMaxRequestBytes) {
    sendHttpResponse(socket, 413, {});
    socket->disconnectFromHost();
    return;
  }
  if (body.size() < contentLength) {
    socket->setProperty("buf", buf);  // wait for the rest (idle timer reaps)
    return;
  }
  // Consume exactly once, including while waiting for an asynchronous answer.
  disconnect(socket, &QTcpSocket::readyRead, this, nullptr);
  socket->setProperty("buf", QVariant());
  const QPointer<QTcpSocket> client(socket);
  if (handleRequest(socket, headers, body.left(contentLength)) && client)
    client->disconnectFromHost();
}

bool McpHttpServer::handleRequest(QTcpSocket *socket, const QByteArray &headers,
                                  const QByteArray &body) {
  const QList<QByteArray> requestLine = headers.split('\r').first().split(' ');
  if (requestLine.size() < 2) {
    sendHttpResponse(socket, 400, {});
    return true;
  }
  const QByteArray httpMethod = requestLine.at(0).trimmed();
  const QByteArray path = requestLine.at(1).trimmed();

  // DNS-rebinding guard: Host must be loopback; Origin, when present, too.
  const QString host = headerValue(headers, "Host").trimmed();
  const QString origin = headerValue(headers, "Origin").trimmed();
  const auto isLoopbackHost = [](const QString &value) {
    if (value.isEmpty())
      return false;
    QString name;
    QString port;
    if (value.startsWith(QLatin1Char('['))) {
      const int close = value.indexOf(QLatin1Char(']'));
      if (close < 0)
        return false;
      name = value.left(close + 1);
      if (close + 1 < value.size()) {
        if (value.at(close + 1) != QLatin1Char(':'))
          return false;
        port = value.mid(close + 2);
      }
    } else {
      const int colon = value.indexOf(QLatin1Char(':'));
      if (colon >= 0) {
        if (value.indexOf(QLatin1Char(':'), colon + 1) >= 0)
          return false;
        name = value.left(colon);
        port = value.mid(colon + 1);
      } else {
        name = value;
      }
    }
    if (!port.isEmpty()) {
      bool portOk = false;
      const int p = port.toInt(&portOk);
      if (!portOk || p < 1 || p > 65535)
        return false;
    }
    const QString lower = name.toLower();
    return lower == QLatin1String("127.0.0.1") ||
           lower == QLatin1String("localhost") ||
           lower == QLatin1String("[::1]");
  };
  const bool hostOk = isLoopbackHost(host);
  bool originOk = origin.isEmpty();
  if (!originOk) {
    const QUrl originUrl(origin, QUrl::StrictMode);
    const QString oHost = originUrl.host().toLower();
    originOk = originUrl.isValid() && originUrl.scheme() == QLatin1String("http")
        && (oHost == QLatin1String("127.0.0.1") || oHost == QLatin1String("localhost")
            || oHost == QLatin1String("::1"));
  }
  if (!hostOk || !originOk) {
    sendHttpResponse(socket, 403, {});
    return true;
  }

  if (httpMethod != "POST") {
    sendHttpResponse(socket, 405, {});
    return true;
  }
  if (path != "/mcp") {
    sendHttpResponse(socket, 404, {});
    return true;
  }
  const QString auth = headerValue(headers, "Authorization");
  if (auth != QStringLiteral("Bearer ") + token_) {
    sendHttpResponse(socket, 401, {});
    return true;
  }

  const QJsonDocument doc = QJsonDocument::fromJson(body);
  if (!doc.isObject()) {
    sendHttpResponse(socket, 400, {});
    return true;
  }

  const QJsonObject request = doc.object();
  const QString method = request.value(QStringLiteral("method")).toString();

  const auto params = request.value(QStringLiteral("params")).toObject();
  // MCP notifications (no "id") get no response body.
  if (!request.contains(QStringLiteral("id"))) {
    if (method == QLatin1String("notifications/cancelled")) {
      const auto id = params.value(QStringLiteral("requestId"));
      for (auto *pending : server_.findChildren<QTcpSocket *>(QString(), Qt::FindDirectChildrenOnly)) {
        if (pending->property("mcpRequestId").isValid()
            && pending->property("mcpRequestId").value<QJsonValue>() == id)
          pending->abort();
      }
    }
    emit requestLogged(method == QLatin1String("notifications/cancelled")
                           ? method : QStringLiteral("notification"), QString(), true);
    sendHttpResponse(socket, 202, {});
    return true;
  }

  if (method == QLatin1String("tools/call")) {
    const auto name = params.value(QStringLiteral("name")).toString();
    const auto args = params.value(QStringLiteral("arguments"));
    const auto id = request.value(QStringLiteral("id"));
    // This transport has no MCP session id. Keep an outstanding request id
    // unambiguous so notifications/cancelled cannot cancel multiple clients.
    const auto inUse = [&] {
      for (auto *other : server_.findChildren<QTcpSocket *>(QString(), Qt::FindDirectChildrenOnly))
        if (other->property("mcpRequestId").value<QJsonValue>() == id)
          return true;
      return false;
    };
    if (registry_ && registry_->hasTool(name) && (args.isUndefined() || args.isObject())
        && (id.isDouble() || id.isString()) && !inUse()) {
      // The request, independent of the transport's JSON-RPC id, owns both
      // the single-use approval and the asynchronous commit guard.
      auto *lifetime = new QObject(socket);
      socket->setProperty("mcpRequestId", QVariant::fromValue(id));
      connect(socket, &QTcpSocket::disconnected, lifetime, [socket, lifetime] {
        socket->setProperty("mcpRequestId", QVariant());
        delete lifetime;
      });
      if (auto *timeout = socket->findChild<QTimer *>())
        timeout->start(120000);
      registry_->executeExternal(name, args.toObject(), lifetime,
          [server = QPointer(this), socket = QPointer(socket), id, name](const AppToolResult &result) {
            if (!server || !socket || socket->state() != QAbstractSocket::ConnectedState)
              return;
            socket->setProperty("mcpRequestId", QVariant());
            const auto data = QJsonDocument(result.toJson()).toJson(QJsonDocument::Compact);
            const QJsonObject item{{QStringLiteral("type"), QStringLiteral("text")},
                                   {QStringLiteral("text"), QString::fromUtf8(data)}};
            const QJsonObject payload{{QStringLiteral("content"), QJsonArray{item}},
                                      {QStringLiteral("isError"), !result.ok}};
            const QJsonObject response{{QStringLiteral("jsonrpc"), QStringLiteral("2.0")},
                                       {QStringLiteral("id"), id}, {QStringLiteral("result"), payload}};
            sendHttpResponse(socket, 200, QJsonDocument(response).toJson(QJsonDocument::Compact));
            socket->disconnectFromHost();
            if (server)
              emit server->requestLogged(QStringLiteral("tools/call"), name, result.ok);
          });
      return false;
    }
  }

  bool isError = false;
  int errorCode = 0;
  QString errorMessage;
  const QJsonObject payload =
      dispatch(request, &isError, &errorCode, &errorMessage);
  QJsonObject response;
  response.insert(QStringLiteral("jsonrpc"), QStringLiteral("2.0"));
  response.insert(QStringLiteral("id"), request.value(QStringLiteral("id")));
  if (isError) {
    QJsonObject err;
    err.insert(QStringLiteral("code"), errorCode);
    err.insert(QStringLiteral("message"), errorMessage);
    response.insert(QStringLiteral("error"), err);
  } else {
    response.insert(QStringLiteral("result"), payload);
  }
  sendHttpResponse(socket, 200,
                   QJsonDocument(response).toJson(QJsonDocument::Compact));
  return true;
}

QJsonObject McpHttpServer::dispatch(const QJsonObject &request, bool *isError,
                                    int *errorCode, QString *errorMessage) {
  *isError = false;
  const QString method = request.value(QStringLiteral("method")).toString();
  const QJsonObject params = request.value(QStringLiteral("params")).toObject();

  if (method == QStringLiteral("initialize")) {
    QString protocol =
        params.value(QStringLiteral("protocolVersion")).toString();
    if (protocol.isEmpty())
      protocol = QString::fromLatin1(kDefaultProtocolVersion);
    QJsonObject result;
    result.insert(QStringLiteral("protocolVersion"), protocol);
    QJsonObject capsTools;
    capsTools.insert(QStringLiteral("listChanged"), false);
    QJsonObject caps;
    caps.insert(QStringLiteral("tools"), capsTools);
    result.insert(QStringLiteral("capabilities"), caps);
    QJsonObject info;
    info.insert(QStringLiteral("name"), QString::fromLatin1(kServerName));
    info.insert(QStringLiteral("version"), QString::fromLatin1(kServerVersion));
    result.insert(QStringLiteral("serverInfo"), info);
    emit requestLogged(method, QString(), true);
    return result;
  }

  if (method == QStringLiteral("tools/list")) {
    QJsonObject result;
    result.insert(QStringLiteral("tools"), registry_->toolDefinitions());
    emit requestLogged(method, QString(), true);
    return result;
  }

  if (method == QStringLiteral("tools/call")) {
    *isError = true;
    *errorCode = -32602;
    *errorMessage = QStringLiteral("Invalid tool or arguments");
    emit requestLogged(method, QString(), false);
    return {};
  }

  if (method == QStringLiteral("ping")) {
    emit requestLogged(method, QString(), true);
    return {};
  }

  *isError = true;
  *errorCode = -32601;  // Method not found
  *errorMessage = QStringLiteral("Method not supported");
  emit requestLogged(QStringLiteral("unknown"), QString(), false);
  return {};
}

void McpHttpServer::sendHttpResponse(QTcpSocket *socket, int status,
                                     const QByteArray &body) {
  QByteArray head;
  head += "HTTP/1.1 " + QByteArray::number(status) + " " + statusText(status) + "\r\n";
  head += "Content-Type: application/json\r\n";
  head += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
  head += "Connection: close\r\n\r\n";
  socket->write(head + body);
}

}  // namespace OWzx
