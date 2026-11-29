// SPDX-License-Identifier: GPL-3.0-or-later
// 2026-11-27: default-app file opening - the hand-off socket.
//
// A second launch must reach the running editor. The payload arrives from
// ANOTHER PROCESS, so it is treated as untrusted: bounded in size, parsed with a
// strict decoder, and ignored entirely when it does not parse.
//
// TDD: written before SingleInstance exists.
#include <QtTest>
#include <QCoreApplication>
#include <QLocalServer>
#include <QLocalSocket>
#include <QSignalSpy>
#include <QFile>
#include <QDir>
#include <QElapsedTimer>

#include "src/launch/SingleInstance.h"
#include "src/launch/LaunchArgs.h"

class TstSingleInstance : public QObject
{
    Q_OBJECT

    // Every test gets its own socket name: a test must never hand a file to the
    // developer's running editor, and two tests must never see each other.
    static QString uniqueName(const char* tag)
    {
        return QStringLiteral("tst-si-%1-%2")
            .arg(QCoreApplication::applicationPid())
            .arg(QString::fromLatin1(tag));
    }

private slots:
    // The whole point: a second launch's files reach the first instance.
    void handoff_reaches_the_listener()
    {
        SingleInstance server(uniqueName("reach"));
        QVERIFY(server.listen());

        QSignalSpy spy(&server, &SingleInstance::openRequested);
        SingleInstance client(uniqueName("reach"));
        QVERIFY(client.sendToRunningInstance(QStringLiteral("/work"),
                                             { QStringLiteral("a.txt") }));
        QVERIFY(spy.wait(2000));

        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.first().at(0).toStringList(), QStringList{ QStringLiteral("a.txt") });
        QCOMPARE(spy.first().at(1).toString(), QStringLiteral("/work"));
    }

    void send_fails_when_nothing_is_listening()
    {
        SingleInstance client(uniqueName("nobody"));
        QVERIFY(!client.sendToRunningInstance(QStringLiteral("/work"),
                                              { QStringLiteral("a.txt") }, 150));
    }

    // Junk from another process must not kill the editor, and must not stop the
    // next (real) hand-off.
    void garbage_payload_is_ignored_and_listener_survives()
    {
        const QString name = uniqueName("garbage");
        SingleInstance server(name);
        QVERIFY(server.listen());
        QSignalSpy spy(&server, &SingleInstance::openRequested);

        {
            QLocalSocket raw;
            raw.connectToServer(name);
            QVERIFY(raw.waitForConnected(2000));
            raw.write("this is not json\n");
            QVERIFY(raw.waitForBytesWritten(2000));
            raw.disconnectFromServer();
        }
        QTest::qWait(300);
        QCOMPARE(spy.count(), 0);

        SingleInstance client(name);
        QVERIFY(client.sendToRunningInstance(QStringLiteral("/work"),
                                             { QStringLiteral("b.txt") }));
        QVERIFY(spy.wait(2000));
        QCOMPARE(spy.count(), 1);
    }

    // 2 MiB of junk: the decoder's size bound must reject it without buffering a
    // copy, and the listener must still work afterwards.
    void oversized_payload_is_ignored()
    {
        const QString name = uniqueName("oversize");
        SingleInstance server(name);
        QVERIFY(server.listen());
        QSignalSpy spy(&server, &SingleInstance::openRequested);

        {
            QLocalSocket raw;
            raw.connectToServer(name);
            QVERIFY(raw.waitForConnected(2000));
            const QByteArray blob(2 * 1024 * 1024, 'x');
            raw.write(blob);
            raw.waitForBytesWritten(3000);
            raw.disconnectFromServer();
        }
        QTest::qWait(500);
        QCOMPARE(spy.count(), 0);

        SingleInstance client(name);
        QVERIFY(client.sendToRunningInstance(QStringLiteral("/work"),
                                             { QStringLiteral("c.txt") }));
        QVERIFY(spy.wait(2000));
        QCOMPARE(spy.count(), 1);
    }

    // Two file-manager double-clicks in a row: both arrive, in order.
    void two_handoffs_arrive_in_order()
    {
        const QString name = uniqueName("sequence");
        SingleInstance server(name);
        QVERIFY(server.listen());
        QSignalSpy spy(&server, &SingleInstance::openRequested);

        SingleInstance client(name);
        QVERIFY(client.sendToRunningInstance(QStringLiteral("/work"),
                                             { QStringLiteral("a.txt") }));
        QVERIFY(spy.wait(2000));
        QVERIFY(client.sendToRunningInstance(QStringLiteral("/work"),
                                             { QStringLiteral("b.txt") }));
        QVERIFY(spy.wait(2000));

        QCOMPARE(spy.count(), 2);
        QCOMPARE(spy.at(0).at(0).toStringList(), QStringList{ QStringLiteral("a.txt") });
        QCOMPARE(spy.at(1).at(0).toStringList(), QStringList{ QStringLiteral("b.txt") });
    }

    // A previous instance that was killed leaves its socket file behind. The next
    // launch must take over instead of refusing to start.
    void stale_socket_file_is_recovered()
    {
        const QString name = uniqueName("stale");
        const QString path = QDir(QStandardPaths::writableLocation(
                                      QStandardPaths::RuntimeLocation))
                                 .filePath(name);
        QFile stale(path);
        QVERIFY(stale.open(QIODevice::WriteOnly));
        stale.write("not a socket");
        stale.close();

        SingleInstance server(name);
        QVERIFY2(server.listen(), "listen() refused a stale socket file");
    }

    // ...but a socket somebody ANSWERS must not be cleared. Clicking the app icon
    // while the editor is open starts a second process; if that one takes the
    // socket, the window the user is actually looking at stops receiving files.
    void listen_does_not_steal_a_live_socket()
    {
        const QString name = uniqueName("steal");
        SingleInstance first(name);
        QVERIFY(first.listen());
        QSignalSpy spy(&first, &SingleInstance::openRequested);

        SingleInstance second(name);
        QVERIFY2(!second.listen(),
                 "a second instance took the socket from the running one");

        // The live instance must still be the one receiving hand-offs.
        SingleInstance client(name);
        QVERIFY(client.sendToRunningInstance(QStringLiteral("/work"),
                                             { QStringLiteral("a.txt") }));
        QVERIFY(spy.wait(2000));
        QCOMPARE(spy.count(), 1);
    }
};

QTEST_GUILESS_MAIN(TstSingleInstance)
#include "tst_singleinstance.moc"
