#pragma once

#include <QString>
#include <QStringList>
#include <functional>

namespace SingleInstanceGuard
{
// CLI flag / env / offscreen/test bypass: when true the single-instance
// guard is disabled so parallel CTest runs never interfere.
bool shouldBypass();

// Socket name (QLocalServer server name / QLocalSocket::connectToServer
// server name). Keyed on the application identity.
QString socketName();

// Probe: true when another live instance owns the socket.
bool isAnotherInstanceAlive();

// Become the primary instance (listen on the socket). Returns false when
// another instance already owns it. Stale socket files are removed ONLY
// after the probe above confirmed no live primary answers on them.
bool tryBecomePrimary();

// Stop listening (primary shutdown / test cleanup). The socket file is
// unlinked by the server.
void stopPrimary();

// Secondary process only, before entering its event loop. True means the
// primary acknowledged receipt. Opening/importing the files happens separately.
bool forwardPaths(const QStringList &paths);

// Paths received by the primary from a secondary, drained by the primary.
QStringList takeForwardedPaths();

// Primary: handler invoked on the GUI thread whenever a secondary instance
// forwards paths while the primary is running. Paths that arrive before the
// handler is installed stay queued and are flushed through the handler the
// moment it is installed (a null handler keeps them queued for
// takeForwardedPaths()).
void setPathHandler(const std::function<void(const QStringList &)> &handler);
} // namespace SingleInstanceGuard
