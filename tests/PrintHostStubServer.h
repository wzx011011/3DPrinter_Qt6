#pragma once

// 5.2 Print Host batch B: the loopback HTTP stub shared by
// PrintHostServiceTests and the QmlInteractiveUiTests window tests. Zero
// external network: QTcpServer on LocalHost with a random port, canned
// per-route responses, full request recording, and "silent" routes that
// never answer (the upload-cancel driver).
//
// NOTE: deliberately NOT a Q_OBJECT -- the class only needs a QObject
// identity for connect() contexts, and a plain subclass keeps this header
// free of moc plumbing for every including TU.
#include <QHash>
#include <QHostAddress>
#include <QList>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QString>
#include <QStringList>

// A loopback HTTP stub: no external network. Routes map "METHOD path" to a
// canned response; paths listed in silentPaths never get an answer (the
// upload-cancel test drives an in-flight POST against them). Every request
// line, header block and body is recorded for assertions.
class StubHttpServer : public QObject
{
public:
  struct Response
  {
    int status = 200;
    QByteArray body;
  };

  QHash<QString, Response> routes; // "GET /api/version" -> response
  QStringList silentPaths;         // never answered
  QStringList requestLines;        // full "METHOD path HTTP/1.1" line
  QStringList requestPaths;        // the path token only
  QList<QByteArray> requestHeads;
  QList<QByteArray> requestBodies;
  bool respondedToUpload = false;

  StubHttpServer()
  {
    connect(&server_, &QTcpServer::newConnection, &server_, [this]() {
      auto *socket = server_.nextPendingConnection();
      if (!socket)
        return;
      // Request state belongs to the connection. The server can destroy a
      // still-connected socket, which may emit disconnected during teardown.
      connect(socket, &QTcpSocket::readyRead, &server_,
              [this, socket, request = QByteArray(), complete = false]() mutable {
                const QByteArray chunk = socket->readAll();
                if (complete)
                  return;
                request += chunk;
                complete = consume(socket, request);
                if (complete)
                  request.clear();
              });
      connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
    });
  }

  bool start()
  {
    return server_.listen(QHostAddress::LocalHost);
  }

  QString baseUrl() const
  {
    return QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort());
  }

  void close()
  {
    server_.close();
    // Pending requests with no bytes yet are also owned by the server.
    QList<QPointer<QTcpSocket>> sockets;
    for (auto *socket : server_.findChildren<QTcpSocket *>(Qt::FindDirectChildrenOnly))
      sockets.push_back(socket);
    for (const auto &socket : sockets) {
      if (socket)
        socket->abort();
    }
  }

private:
  int headerEnd(const QByteArray &buf) const
  {
    const int split = buf.indexOf("\r\n\r\n");
    return split < 0 ? -1 : split + 4;
  }

  bool consume(QTcpSocket *socket, const QByteArray &buf)
  {
    const int headEnd = headerEnd(buf);
    if (headEnd < 0)
      return false;
    const QByteArray head = buf.left(headEnd);
    int contentLength = 0;
    for (const QByteArray &line : head.split('\n')) {
      if (line.toLower().startsWith("content-length:"))
        contentLength = line.mid(15).trimmed().toInt();
    }
    if (buf.size() - headEnd < contentLength)
      return false; // wait for the remaining body chunks

    const QList<QByteArray> headLines = head.split('\n');
    const QString requestLine =
        QString::fromLatin1(headLines.value(0)).trimmed();
    const QString path = requestLine.section(' ', 1, 1);
    requestLines.push_back(requestLine);
    requestPaths.push_back(path);
    requestHeads.push_back(head);
    requestBodies.push_back(buf.mid(headEnd));

    bool silent = false;
    for (const QString &candidate : silentPaths)
      if (path.startsWith(candidate))
        silent = true;
    if (silent)
      return true; // keep the connection pending: the caller drives the cancel

    const QString routeKey = requestLine.section(' ', 0, 0) + QLatin1Char(' ') + path;
    Response response = routes.value(routeKey, Response{200, QByteArray("{}")});
    QByteArray payload = response.body;
    QByteArray out;
    out += "HTTP/1.1 " + QByteArray::number(response.status) + " OK\r\n";
    out += "Content-Type: application/json\r\n";
    out += "Content-Length: " + QByteArray::number(payload.size()) + "\r\n";
    out += "Connection: close\r\n\r\n";
    out += payload;
    socket->write(out);
    socket->disconnectFromHost();
    respondedToUpload = true;
    return true;
  }

  QTcpServer server_;
};

namespace
{

// Multipart helpers: extract a text field value / check the file part from
// the recorded raw body.
inline QString multiPartBoundary(const QByteArray &head)
{
  for (const QByteArray &line : head.split('\n')) {
    if (line.toLower().startsWith("content-type:")) {
      const QString value = QString::fromLatin1(line.mid(14));
      const int eq = value.indexOf("boundary=");
      if (eq >= 0)
        return value.mid(eq + 9).trimmed();
    }
  }
  return QString();
}

inline QByteArray multiPartPartBody(const QByteArray &body, const QByteArray &name)
{
  const QByteArray needle = "name=\"" + name + "\"";
  const int pos = body.indexOf(needle);
  if (pos < 0)
    return QByteArray();
  const int valueStart = body.indexOf("\r\n\r\n", pos);
  if (valueStart < 0)
    return QByteArray();
  const int valueEnd = body.indexOf("\r\n--", valueStart + 4);
  if (valueEnd < 0)
    return QByteArray();
  return body.mid(valueStart + 4, valueEnd - valueStart - 4);
}

inline QByteArray multiPartFieldValue(const QByteArray &body, const QByteArray &name)
{
  // Search `name="<name>"` then inspect the complete part headers up to
  // CRLFCRLF so `filename="..."` (which follows `name="..."`) is detected.
  const QByteArray needle = "name=\"" + name + "\"";
  const int pos = body.indexOf(needle);
  if (pos < 0)
    return QByteArray();
  const int valueStart = body.indexOf("\r\n\r\n", pos);
  if (valueStart < 0)
    return QByteArray();
  const int valueEnd = body.indexOf("\r\n--", valueStart + 4);
  if (valueEnd < 0)
    return QByteArray();
  const int prevBoundary = body.lastIndexOf("\r\n--", pos);
  const int headerStart = prevBoundary >= 0 ? prevBoundary + 2 : 0;
  const QByteArray partHeaders = body.mid(headerStart, valueStart - headerStart);
  if (partHeaders.contains("filename=\""))
    return QByteArray("<file>");
  return body.mid(valueStart + 4, valueEnd - valueStart - 4);
}

inline bool multiPartHasFilePart(const QByteArray &body, const QByteArray &fieldName,
                          const QString &filename)
{
  const QByteArray needle = "name=\"" + fieldName + "\"; filename=\"" + filename.toUtf8() + "\"";
  return body.contains(needle);
}

inline bool checkPathIn(const QStringList &paths, const QString &path)
{
  return paths.contains(path);
}

} // namespace
