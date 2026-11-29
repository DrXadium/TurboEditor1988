// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QObject>
#include <QString>
#include <QStringList>

class QLocalServer;

// Default-app file opening (2026-11-27): one editor, many launches.
//
// Double-clicking a file must put a tab in the window that is already open, not
// start a second editor. The first instance listens on a per-user local socket;
// a later launch connects, writes its files, and exits.
//
// The socket name is independent of the display name on purpose: renaming the
// app must not orphan a running instance, and the test constructor takes an
// explicit name so tests never touch the real user socket.
class SingleInstance : public QObject
{
    Q_OBJECT
public:
    explicit SingleInstance(const QString& name = SingleInstance::socketName(),
                            QObject* parent = nullptr);

    // "turboeditor1988-<uid>" - stable across renames, per-user already because
    // QStandardPaths::RuntimeLocation is, and the uid also keeps two users on one
    // machine apart.
    static QString socketName();

    // True when a running instance accepted the payload: the caller must exit
    // without touching the session. False when nothing was listening, in which
    // case the caller becomes the listening instance.
    bool sendToRunningInstance(const QString& cwd, const QStringList& tokens,
                               int timeoutMs = 400);

    // True when this process is now the instance receiving hand-offs.
    bool listen();

signals:
    // `tokens` are the sender's file tokens; `senderCwd` is the directory they
    // were written in, so relative paths resolve against the sender, not us.
    void openRequested(const QStringList& tokens, const QString& senderCwd);

private:
    void onNewConnection();

    QString m_name;
    QLocalServer* m_server = nullptr;
};
