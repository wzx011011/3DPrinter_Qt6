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

  bool start()
  {
    if (!server_.listen(QHostAddress::LocalHost))
      return false;
    connect(&server_, &QTcpServer::newConnection, this, [this]() {
      QTcpSocket *socket = server_.nextPendingConnection();
      connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() {
        buffer_[socket] += socket->readAll();
        consume(socket);
      });
      connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
    });
    return true;
  }

  QString baseUrl() const
  {
    return QStringLiteral("http://127.0.0.1:%1").arg(server_.serverPort());
  }

  void close()
  {
    server_.close();
    for (auto it = buffer_.begin(); it != buffer_.end(); ++it)
      if (it.key())
        it.key()->abort();
  }

private:
  int headerEnd(const QByteArray &buf) const
  {
    const int split = buf.indexOf("\r\n\r\n");
    return split < 0 ? -1 : split + 4;
  }

  void consume(QTcpSocket *socket)
  {
    const QByteArray &buf = buffer_[socket];
    const int headEnd = headerEnd(buf);
    if (headEnd < 0)
      return;
    const QByteArray head = buf.left(headEnd);
    int contentLength = 0;
    for (const QByteArray &line : head.split('\n')) {
      if (line.toLower().startsWith("content-length:"))
        contentLength = line.mid(15).trimmed().toInt();
    }
    const QByteArray body = buf.mid(headEnd);
    if (body.size() < contentLength)
      return; // wait for the remaining body chunks

    const QList<QByteArray> headLines = head.split('\n');
    const QString requestLine =
        QString::fromLatin1(headLines.value(0)).trimmed();
    const QString path = requestLine.section(' ', 1, 1);
    requestLines.push_back(requestLine);
    requestPaths.push_back(path);
    requestHeads.push_back(head);
    requestBodies.push_back(body);

    bool silent = false;
    for (const QString &candidate : silentPaths)
      if (path.startsWith(candidate))
        silent = true;
    if (silent)
      return; // keep the connection pending: the caller drives the cancel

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
    buffer_.remove(socket);
  }

  QTcpServer server_;
  QHash<QTcpSocket *, QByteArray> buffer_;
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

inline QByteArray multiPartFieldValue(const QByteArray &body, const QByteArray &name)
{
  // Search `name="<name>"` then skip the CRLFCRLF to the value.
  const QByteArray needle = "name=\"" + name + "\"";
  int pos = body.indexOf(needle);
  while (pos >= 0) {
    const int valueStart = body.indexOf("\r\n\r\n", pos);
    if (valueStart < 0)
      return QByteArray();
    const int valueEnd = body.indexOf("\r\n--", valueStart + 4);
    if (valueEnd < 0)
      return QByteArray();
    // A file part has an extra filename= in the disposition; text fields
    // return their raw value, file parts report <file-marker>.
    const QByteArray disposition = body.mid(pos - 60 > 0 ? pos - 60 : 0, 60 + needle.size());
    if (disposition.contains("filename=\""))
      return QByteArray("<file>");
    return body.mid(valueStart + 4, valueEnd - valueStart - 4);
  }
  return QByteArray();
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
