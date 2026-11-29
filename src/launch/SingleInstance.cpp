// SPDX-License-Identifier: GPL-3.0-or-later
#include "src/launch/SingleInstance.h"
#include "src/launch/LaunchArgs.h"

#include <QLocalServer>
#include <QLocalSocket>
#include <QStandardPaths>
#include <QString>
#include <memory>
#include <unistd.h>          // getuid()

namespace {

// Another process writes this payload: bound it so a hostile or broken sender
// cannot make the editor buffer a gigabyte.
constexpr int kMaxPayloadBytes = 1024 * 1024;

}   // namespace

QString SingleInstance::socketName()
{
    // A literal, not AppIdentity::displayName(): the socket name must survive a
    // rename, or an updating app would leave its running self unreachable.
    return QStringLiteral("turboeditor1988-%1").arg(::getuid());
}

SingleInstance::SingleInstance(const QString& name, QObject* parent)
    : QObject(parent), m_name(name)
{
}

bool SingleInstance::listen()
{
    if (m_server)
        return true;

    m_server = new QLocalServer(this);
    // User-only: the payload names files to open, and another account has no
    // business writing to this socket.
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    connect(m_server, &QLocalServer::newConnection, this, &SingleInstance::onNewConnection);

    if (!m_server->listen(m_name)) {
        // A killed instance leaves its socket file behind and the next launch
        // would refuse to start. Clearing the stale file and retrying once keeps
        // a crashed editor from making the app unlaunchable.
        QLocalServer::removeServer(m_name);
        if (!m_server->listen(m_name)) {
            delete m_server;
            m_server = nullptr;
            return false;
        }
    }
    return true;
}

void SingleInstance::onNewConnection()
{
    while (QLocalSocket* socket = m_server->nextPendingConnection()) {
        auto buffer = std::make_shared<QByteArray>();

        connect(socket, &QLocalSocket::readyRead, socket, [socket, buffer]() {
            if (buffer->size() > kMaxPayloadBytes)
                return;
            buffer->append(socket->readAll());
            if (buffer->size() > kMaxPayloadBytes)
                buffer->clear();        // poisoned: treat the whole payload as junk
        });

        // The sender writes and closes, so the close is the end of the message.
        connect(socket, &QLocalSocket::disconnected, this,
                [this, socket, buffer]() {
                    if (!buffer->isEmpty() && buffer->size() <= kMaxPayloadBytes) {
                        QString cwd;
                        QStringList tokens;
                        if (LaunchArgs::decode(*buffer, &cwd, &tokens) && !tokens.isEmpty())
                            emit openRequested(tokens, cwd);
                    }
                    socket->deleteLater();
                });
    }
}

bool SingleInstance::sendToRunningInstance(const QString& cwd,
                                           const QStringList& tokens,
                                           int timeoutMs)
{
    if (tokens.isEmpty())
        return false;

    QLocalSocket socket;
    socket.connectToServer(m_name);
    if (!socket.waitForConnected(timeoutMs))
        return false;                   // nothing listening: we are the first

    socket.write(LaunchArgs::encode(cwd, tokens));
    socket.waitForBytesWritten(timeoutMs);
    socket.disconnectFromServer();
    if (socket.state() != QLocalSocket::UnconnectedState)
        socket.waitForDisconnected(timeoutMs);
    return true;
}
