// SPDX-License-Identifier: GPL-3.0-or-later
// Task 7: SessionManager contract test.
// Proves: (1) a session with 2 files + per-file cursor + active index survives a
// save/restore round-trip through a FRESH manager instance (i.e. real disk IO);
// (2) lastSession() reflects the saved session; (3) restoring a missing session
// fails cleanly instead of pretending success.
#include <QtTest>
#include <QTemporaryDir>
#include <QUrl>
#include "src/session/SessionManager.h"
#include "src/AppIdentity.h"

class TstSession : public QObject
{
    Q_OBJECT
private slots:
    // Rename guard: the app is now TURBO Kate, but saved sessions must stay
    // where they already are (~/.config/CRT-Kate/sessions). If the default dir
    // follows the new display name, every existing session is orphaned.
    void default_sessions_dir_stays_under_legacy_storage() {
        SessionManager m;
        QVERIFY2(m.sessionsDir().endsWith(QStringLiteral("/CRT-Kate/sessions")),
                 qPrintable(QStringLiteral("sessions dir moved to '%1'").arg(m.sessionsDir())));
        QVERIFY2(m.sessionsDir().contains(AppIdentity::storageDirName()),
                 qPrintable(QStringLiteral("sessions dir '%1' does not use the storage id '%2'")
                                .arg(m.sessionsDir(), AppIdentity::storageDirName())));
    }

    void save_restore_roundtrip_two_files_cursor() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        SessionManager saver;
        saver.setSessionsDir(dir.path());
        saver.setEntries({
            { QUrl::fromLocalFile("/tmp/proj/main.cpp"), 12, 5, 0 },
            { QUrl::fromLocalFile("/tmp/proj/util.h"), 3, 9, 1 },
        });
        saver.saveSession("proj1");

        // Fresh instance: everything must come back off disk.
        SessionManager loader;
        loader.setSessionsDir(dir.path());
        QVERIFY2(loader.restoreSession("proj1"), "restoreSession failed for saved session");
        const auto entries = loader.entries();
        QCOMPARE(entries.size(), 2);
        QCOMPARE(entries[0].fileUrl, QUrl::fromLocalFile("/tmp/proj/main.cpp"));
        QCOMPARE(entries[0].line, 12);
        QCOMPARE(entries[0].column, 5);
        QCOMPARE(entries[0].activeIndex, 0);
        QCOMPARE(entries[1].fileUrl, QUrl::fromLocalFile("/tmp/proj/util.h"));
        QCOMPARE(entries[1].line, 3);
        QCOMPARE(entries[1].column, 9);
        QCOMPARE(entries[1].activeIndex, 1);
        QCOMPARE(loader.lastSession(), QStringLiteral("proj1"));
    }

    // Regression (user report 2026-11-28): "the app keeps restoring
    // fold_demo.html even after I closed it." Root cause: saveSession dumped a
    // FROZEN m_entries that only changed on Session > Save — so every autosave
    // tick re-wrote the same restore-time copy. The fix: a live provider the
    // writer consults at save time, reflecting the tab set as it is RIGHT NOW.
    void save_session_collects_the_live_tab_set_at_write_time() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        SessionManager m;
        m.setSessionsDir(dir.path());
        // The "open files" source starts as fold_demo (what the app restored).
        QStringList openFiles{ QStringLiteral("/tmp/fold_demo.html") };
        m.setEntryProvider([&openFiles]() {
            QVector<SessionManager::Entry> out;
            for (int i = 0; i < openFiles.size(); ++i)
                out.append({ QUrl::fromLocalFile(openFiles[i]), 0, 0, i });
            return out;
        });

        // Simulate the restore-time seed writing the old state.
        m.setEntries(m.collectFromProvider());
        m.saveSession("last");
        QVERIFY(m.restoreSession("last"));
        QCOMPARE(m.entries().size(), 1);

        // The user CLOSES fold_demo and OPENS a different file. No Session > Save
        // happens — only the provider's underlying view changed.
        openFiles.clear();
        openFiles << QStringLiteral("/tmp/real_work.md");

        // The NEXT write must reflect the change (this is the autosave tick and
        // the quit saver both going through the same path).
        m.saveSession("last");
        QVERIFY(m.restoreSession("last"));
        const auto entries = m.entries();
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries[0].fileUrl, QUrl::fromLocalFile("/tmp/real_work.md"));
        QVERIFY2(!entries[0].fileUrl.toString().contains("fold_demo"),
                 "the stale restored file survived a write that should have dropped it");
    }

    // Same path, empty tab set: closing EVERYTHING must persist an empty
    // session, so the next launch does not resurrect files that are gone.
    void save_session_persists_an_empty_tab_set() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SessionManager m;
        m.setSessionsDir(dir.path());
        QStringList openFiles{ QStringLiteral("/tmp/fold_demo.html") };
        m.setEntryProvider([&openFiles]() {
            QVector<SessionManager::Entry> out;
            for (int i = 0; i < openFiles.size(); ++i)
                out.append({ QUrl::fromLocalFile(openFiles[i]), 0, 0, i });
            return out;
        });
        m.setEntries(m.collectFromProvider());
        m.saveSession("last");

        openFiles.clear();                 // the user closed every file
        m.saveSession("last");

        QVERIFY(m.restoreSession("last"));
        QCOMPARE(m.entries().size(), 0);
        QCOMPARE(m.lastSession(), QStringLiteral("last"));
    }

    void restore_missing_session_returns_false() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SessionManager m;
        m.setSessionsDir(dir.path());
        QVERIFY(!m.restoreSession("does-not-exist"));
        QVERIFY(m.entries().isEmpty());
    }

    void sessions_appear_in_directory_listing() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SessionManager m;
        m.setSessionsDir(dir.path());
        m.setEntries({ { QUrl::fromLocalFile("/tmp/a.txt"), 1, 1, 0 } });
        m.saveSession("alpha");
        m.saveSession("beta");
        QVERIFY(m.sessionNames().contains("alpha"));
        QVERIFY(m.sessionNames().contains("beta"));
        QCOMPARE(m.sessionNames().size(), 2);
    }

    // Autosave round (approach A): timestamped snapshots named
    // auto-YYYYMMDD-HHMMSS.json, written on demand with an injectable clock so
    // the filename is deterministic. The snapshot must be a real session -
    // restorable through the normal restore path and visible in sessionNames().
    void take_snapshot_writes_timestamped_auto_file_and_is_restorable() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SessionManager m;
        m.setSessionsDir(dir.path());
        m.setEntries({
            { QUrl::fromLocalFile("/tmp/proj/main.cpp"), 7, 2, 0 },
            { QUrl::fromLocalFile("/tmp/proj/util.h"),   3, 9, 1 },
        });

        // 2026-11-17 09:05:07 local -> auto-20261117-090507.json
        const QDateTime fixed(QDate(2026, 11, 17), QTime(9, 5, 7),
                              QTimeZone::UTC);
        const QString name = m.takeSnapshot(fixed);
        QCOMPARE(name, QStringLiteral("auto-20261117-090507"));
        QVERIFY2(QFile::exists(dir.filePath(name + QStringLiteral(".json"))),
                 "snapshot file missing on disk");

        // A fresh instance restores it like any named session.
        SessionManager fresh;
        fresh.setSessionsDir(dir.path());
        QVERIFY2(fresh.restoreSession(name), "snapshot did not restore");
        const auto entries = fresh.entries();
        QCOMPARE(entries.size(), 2);
        QCOMPARE(entries[0].fileUrl, QUrl::fromLocalFile("/tmp/proj/main.cpp"));
        QCOMPARE(entries[0].line, 7);
        QCOMPARE(entries[1].activeIndex, 1);

        // Listed alongside named sessions (so the UI can show history).
        QVERIFY(fresh.sessionNames().contains(name));
    }

    // Default (no clock argument) uses the current time and still follows the
    // same naming contract.
    void take_snapshot_defaults_to_a_valid_auto_name() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SessionManager m;
        m.setSessionsDir(dir.path());
        m.setEntries({ { QUrl::fromLocalFile("/tmp/a.txt"), 1, 1, 0 } });

        const QString name = m.takeSnapshot();
        QVERIFY2(QRegularExpression(
                     QStringLiteral("^auto-\\d{8}-\\d{6}$")).match(name).hasMatch(),
                 qPrintable(QStringLiteral("bad snapshot name '%1'").arg(name)));
        QVERIFY(QFile::exists(dir.filePath(name + QStringLiteral(".json"))));
    }

    // Autosave round: only the newest 10 auto- snapshots survive; older ones
    // are pruned and NAMED sessions are never touched.
    void auto_snapshots_rotate_keeping_the_newest_10() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SessionManager m;
        m.setSessionsDir(dir.path());
        m.setEntries({ { QUrl::fromLocalFile("/tmp/a.txt"), 1, 1, 0 } });

        // A named session that must survive the rotation.
        m.saveSession("important");
        QVERIFY(QFile::exists(dir.filePath("important.json")));

        // 14 snapshots, one per minute, in order.
        for (int i = 0; i < 14; ++i) {
            const QDateTime at(QDate(2026, 11, 17), QTime(9, 0, 0)
                                           .addSecs(i * 60), QTimeZone::UTC);
            m.takeSnapshot(at);
        }

        const auto autos = QStringList(m.sessionNames())
                               .filter(QRegularExpression(QStringLiteral("^auto-")));
        QCOMPARE(autos.size(), 10);
        QVERIFY2(m.sessionNames().contains("important"),
                 "rotation deleted a named session");

        // Oldest are gone, newest 12/13 survive: 09:00..09:13 written, so
        // 09:00..09:03 must be pruned and 09:13 must remain.
        QVERIFY(!QFile::exists(dir.filePath("auto-20261117-090000.json")));
        QVERIFY(!QFile::exists(dir.filePath("auto-20261117-090300.json")));
        QVERIFY(QFile::exists(dir.filePath("auto-20261117-091200.json")));
        QVERIFY(QFile::exists(dir.filePath("auto-20261117-091300.json")));
    }

    // A snapshot written when the store already holds MORE than the retention
    // limit prunes immediately, so the count is never allowed to drift.
    void rotation_holds_even_when_starting_over_the_limit() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SessionManager m;
        m.setSessionsDir(dir.path());
        m.setEntries({ { QUrl::fromLocalFile("/tmp/a.txt"), 1, 1, 0 } });

        // 13 pre-existing auto- snapshots on disk (as a previous run left them).
        for (int i = 0; i < 13; ++i) {
            const QString n = QStringLiteral("auto-2026010%1-000000").arg(i);
            QFile f(dir.filePath(n + QStringLiteral(".json")));
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("{}");
            f.close();
        }
        const QString name = m.takeSnapshot();
        const auto autos = QStringList(m.sessionNames())
                               .filter(QRegularExpression(QStringLiteral("^auto-")));
        QCOMPARE(autos.size(), 10);
        QVERIFY(autos.contains(name));   // newest survives
    }

    // Untitled persistence (2026-11-29): a fileless buffer with content rides
    // the session entry as `bufferText`, so a relaunch can reopen it as an
    // Untitled tab. Round-trips through real disk IO like every other field.
    void bufferText_roundtrip_for_untitled_buffer() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        SessionManager saver;
        saver.setSessionsDir(dir.path());
        SessionManager::Entry e;
        e.fileUrl = QUrl();               // no file: this is an untitled buffer
        e.bufferText = QStringLiteral("draft\nsecond line");
        e.line = 1;
        e.column = 6;
        e.activeIndex = 0;
        saver.setEntries({ e });
        saver.saveSession("untitled1");

        SessionManager loader;
        loader.setSessionsDir(dir.path());
        QVERIFY2(loader.restoreSession("untitled1"), "restore failed for untitled session");
        const auto entries = loader.entries();
        QCOMPARE(entries.size(), 1);
        QVERIFY2(entries[0].fileUrl.isEmpty(), "untitled entry must have no fileUrl");
        QCOMPARE(entries[0].bufferText, QStringLiteral("draft\nsecond line"));
        QCOMPARE(entries[0].line, 1);
        QCOMPARE(entries[0].column, 6);
    }

    // Backward compatibility: a session file written BEFORE bufferText existed
    // (no key) must restore exactly as before - file fields parse, bufferText
    // comes back empty. Additive field, so old sessions never break.
    void legacy_session_without_bufferText_restores_cleanly() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QFile f(dir.filePath("legacy.json"));
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("{\"entries\":[{\"fileUrl\":\"file:///tmp/old.txt\",\"line\":7,"
                "\"column\":2,\"activeIndex\":0}]}");
        f.close();

        SessionManager m;
        m.setSessionsDir(dir.path());
        QVERIFY2(m.restoreSession("legacy"), "restore failed for legacy session");
        const auto entries = m.entries();
        QCOMPARE(entries.size(), 1);
        QCOMPARE(entries[0].fileUrl, QUrl::fromLocalFile("/tmp/old.txt"));
        QCOMPARE(entries[0].line, 7);
        QCOMPARE(entries[0].column, 2);
        QVERIFY2(entries[0].bufferText.isEmpty(),
                 "a session with no bufferText key must restore bufferText empty");
    }

    // Session ownership (2026-11-29): only the socket-owning instance may write
    // the store. A non-owner (a stray window that failed to listen) must leave
    // the store untouched - takeSnapshot and saveSession both no-op - so it can
    // never clobber the primary's real tab set.
    void non_owner_writes_nothing() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SessionManager m;
        m.setSessionsDir(dir.path());
        m.setSessionOwner(false);          // this instance does NOT own the store
        m.setEntries({ { QUrl::fromLocalFile("/tmp/x.txt"), 1, 1, 0 } });

        // takeSnapshot returns empty (no write) and creates no file.
        const QString snap = m.takeSnapshot(QDateTime(QDate(2026,1,1), QTime(1,0,0)));
        QVERIFY2(snap.isEmpty(), "a non-owner must not write a snapshot");
        QVERIFY2(!QFile::exists(dir.filePath("auto-20260101-010000.json")),
                 "a non-owner must not create a snapshot file");

        // saveSession is a no-op: last-session pointer stays absent.
        m.saveSession("named");
        QVERIFY2(!QFile::exists(dir.filePath("named.json")),
                 "a non-owner must not write a named session");
        QVERIFY2(m.lastSession().isEmpty(),
                 "a non-owner must not move the last-session pointer");
    }

    // The owner (default) writes normally - the gate must not break the primary.
    void owner_writes_normally() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        SessionManager m;
        m.setSessionsDir(dir.path());
        m.setSessionOwner(true);
        m.setEntries({ { QUrl::fromLocalFile("/tmp/x.txt"), 1, 1, 0 } });

        const QString snap = m.takeSnapshot(QDateTime(QDate(2026,1,1), QTime(1,0,0)));
        QVERIFY2(!snap.isEmpty(), "the owner must write a snapshot");
        QVERIFY(QFile::exists(dir.filePath("auto-20260101-010000.json")));
        m.saveSession("named");
        QVERIFY(QFile::exists(dir.filePath("named.json")));
        QCOMPARE(m.lastSession(), QStringLiteral("named"));
    }
};

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    TstSession tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "tst_session.moc"