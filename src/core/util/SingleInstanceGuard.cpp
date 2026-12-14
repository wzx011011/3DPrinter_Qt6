#include "SingleInstanceGuard.h"

#include <QCoreApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QLocalServer>
#include <QLocalSocket>

#include <memory>

namespace SingleInstanceGuard
{
namespace
{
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

void consumeForwardedPaths(const QByteArray &raw)
{
  const QJsonDocument doc = QJsonDocument::fromJson(raw);
  if (!doc.isArray())
    return;
  QStringList paths;
  for (const QJsonValue &item : doc.array())
  {
    if (item.isString())
      paths.append(item.toString());
  }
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
      // Shared buffer: the readyRead/disconnected lambdas must outlive the
      // loop iteration that created them.
      const auto buffer = std::make_shared<QByteArray>();
      QObject::connect(client, &QLocalSocket::readyRead, client,
                       [client, buffer]() { buffer->append(client->readAll()); });
      QObject::connect(client, &QLocalSocket::disconnected, client,
                       [client, buffer]() {
                         buffer->append(client->readAll());
                         consumeForwardedPaths(*buffer);
                         client->deleteLater();
                       });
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
}

void forwardPaths(const QStringList &paths)
{
  QLocalSocket socket;
  socket.connectToServer(socketName());
  if (!socket.waitForConnected(500))
    return;
  QJsonArray array;
  for (const QString &path : paths)
    array << path;
  socket.write(QJsonDocument(array).toJson());
  socket.flush();
  // Flush the payload before the secondary exits: disconnectFromServer()
  // writes out buffered bytes first, but wait for the close handshake so the
  // primary always sees the whole JSON array.
  socket.disconnectFromServer();
  if (socket.state() != QLocalSocket::UnconnectedState)
    socket.waitForDisconnected(500);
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
