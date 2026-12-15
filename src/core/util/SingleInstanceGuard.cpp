#include "SingleInstanceGuard.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QLocalServer>
#include <QLocalSocket>
#include <QTimer>

namespace SingleInstanceGuard
{
namespace
{
// One newline-terminated JSON array per connection. Bound incomplete
// requests while allowing for escaped paths from a full command line.
constexpr qsizetype maxRequestBytes = 4 * 1024 * 1024;
constexpr int receiptTimeoutMs = 10000;
constexpr char receipt = '+';

bool envFlagIsSet(const char *name, const char *value)
{
  const QString actual = qEnvironmentVariable(name);
  return actual.compare(QLatin1String(value)) == 0;
}

bool isOffscreenOrTest()
{
  if (envFlagIsSet("QT_QPA_PLATFORM", "offscreen"))
    return true;
  if (envFlagIsSet("OWZX_TEST_MODE", "1"))
    return true;
  return false;
}

// Paths received from a secondary instance. Delivered through the installed
// handler immediately; otherwise queued until setPathHandler() /
// takeForwardedPaths() drains them.
QStringList g_forwardedPaths;
std::function<void(const QStringList &)> g_pathHandler;
bool g_newConnectionInstalled = false;

void deliverPaths(const QStringList &paths)
{
  if (paths.isEmpty())
    return;
  if (g_pathHandler)
  {
    g_pathHandler(paths);
    return;
  }
  g_forwardedPaths.append(paths);
}

void receiveRequest(QLocalSocket *client)
{
  if (client->bytesAvailable() > maxRequestBytes)
  {
    client->abort();
    return;
  }
  if (!client->canReadLine())
    return;

  QObject::disconnect(client, &QLocalSocket::readyRead, client, nullptr);
  const QJsonDocument doc = QJsonDocument::fromJson(client->readLine());
  if (!doc.isArray())
  {
    client->abort();
    return;
  }
  QStringList paths;
  for (const QJsonValue &item : doc.array())
  {
    if (!item.isString())
    {
      client->abort();
      return;
    }
    paths.append(item.toString());
  }

  // Acknowledge the full request before a potentially slow model import.
  // The secondary closes the pipe once it has read this byte.
  client->putChar(receipt);
  client->flush();
  deliverPaths(paths);
}

// The listening server outlives every tryBecomePrimary() call: a stack-local
// server would close the socket the moment the guard function returned and
// the primary would silently stop accepting secondaries.
QLocalServer *serverInstance()
{
  static QLocalServer server;
  return &server;
}

void installNewConnectionHandler(QLocalServer *server)
{
  if (g_newConnectionInstalled)
    return;
  g_newConnectionInstalled = true;
  QObject::connect(server, &QLocalServer::newConnection, server, [server]() {
    while (server->hasPendingConnections())
    {
      QLocalSocket *client = server->nextPendingConnection();
      if (!client)
        break;
      QObject::connect(client, &QLocalSocket::disconnected, client, &QObject::deleteLater);
      client->setReadBufferSize(maxRequestBytes + 1);
      QTimer::singleShot(receiptTimeoutMs, client, &QLocalSocket::abort);
      QObject::connect(client, &QLocalSocket::readyRead, client, [client] { receiveRequest(client); });
      receiveRequest(client);
    }
  });
}
} // namespace

bool shouldBypass()
{
  if (envFlagIsSet("OWZX_ALLOW_MULTIPLE_INSTANCES", "1"))
    return true;
  for (const QString &arg : QCoreApplication::arguments())
  {
    if (arg == QStringLiteral("--allow-multiple-instances"))
      return true;
  }
  if (isOffscreenOrTest())
    return true;
  return false;
}

QString socketName()
{
  const QString appName = QCoreApplication::applicationName();
  return QStringLiteral("OWzx-single-instance-%1")
      .arg(appName.isEmpty() ? QStringLiteral("default") : appName);
}

bool isAnotherInstanceAlive()
{
  QLocalSocket probe;
  probe.connectToServer(socketName());
  return probe.waitForConnected(500);
}

bool tryBecomePrimary()
{
  const QString name = socketName();
  QLocalServer *server = serverInstance();
  if (server->isListening())
    return false;
  // Probe first: only remove a stale socket file once we have confirmed no
  // live primary answers on it (a live one makes this a no-op and the
  // caller becomes the secondary).
  if (isAnotherInstanceAlive())
    return false;
  QLocalServer::removeServer(name);
  installNewConnectionHandler(server);
  if (!server->listen(name))
    return false;
  return true;
}

void stopPrimary()
{
  QLocalServer *server = serverInstance();
  if (server->isListening())
    server->close(); // unlinks the socket file
  // close() leaves accepted sockets alive. They can still deliver requests
  // after shutdown and keep the Windows pipe name busy for the next launch.
  for (auto *client : server->findChildren<QLocalSocket *>(Qt::FindDirectChildrenOnly))
    client->abort();
}

bool forwardPaths(const QStringList &paths)
{
  QByteArray request = QJsonDocument(QJsonArray::fromStringList(paths)).toJson(QJsonDocument::Compact);
  request.append('\n');
  if (request.size() > maxRequestBytes)
    return false;

  QLocalSocket socket;
  socket.connectToServer(socketName());
  if (!socket.waitForConnected(500))
    return false;
  if (socket.write(request) != request.size())
    return false;

  // Windows named-pipe writes can still be pending after flush(). Keep the
  // process and socket alive until the primary has consumed the whole frame.
  socket.flush();
  if (!socket.bytesAvailable() && !socket.waitForReadyRead(receiptTimeoutMs))
    return false;
  char reply;
  return socket.getChar(&reply) && reply == receipt;
}

QStringList takeForwardedPaths()
{
  QStringList result;
  result.swap(g_forwardedPaths);
  return result;
}

void setPathHandler(const std::function<void(const QStringList &)> &handler)
{
  g_pathHandler = handler;
  if (!g_pathHandler || g_forwardedPaths.isEmpty())
    return;
  const QStringList queued = takeForwardedPaths();
  g_pathHandler(queued);
}
} // namespace SingleInstanceGuard
