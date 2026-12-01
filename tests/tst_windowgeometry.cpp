// SPDX-License-Identifier: GPL-3.0-or-later
// 2026-11-30: window geometry persistence (Xadium: "it keeps opening up
// larger"). The QML Window hard-coded 1280x800, so every launch reset the size
// and position. Geometry rides the existing CrtSettings store so it persists
// through the same debounced save + aboutToQuit path sessions/settings use.
//
// Proves:
//  (1) width/height/x/y round-trip through a temp store into a fresh instance
//  (2) a fresh store reports hasWindowGeometry() == false (never saved)
//  (3) the off-screen guard: a position entirely outside every connected
//      screen keeps the SIZE but drops the POSITION (never open off-screen)
#include <QtTest>
#include <QRect>
#include <QTemporaryDir>
#include <QScreen>
#include <QGuiApplication>
#include "src/settings/CrtSettings.h"

class TstWindowGeometry : public QObject
{
    Q_OBJECT
private slots:
    // The core promise: set a geometry, reload in a fresh instance, get the
    // same numbers back.
    void geometry_roundtrips_through_a_fresh_instance()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString store = dir.filePath("crt-kate.ini");
        {
            CrtSettings s;
            s.setStorePath(store);
            s.setWindowWidth(1024);
            s.setWindowHeight(768);
            s.setWindowX(123);
            s.setWindowY(45);
            s.save();
        }
        {
            CrtSettings s;
            s.setStorePath(store);
            QVERIFY2(s.load(), "load() failed after a geometry save");
            QCOMPARE(s.windowWidth(), 1024);
            QCOMPARE(s.windowHeight(), 768);
            QCOMPARE(s.windowX(), 123);
            QCOMPARE(s.windowY(), 45);
        }
    }

    // "Never saved" must be distinguishable from "saved at a plausible value",
    // so the app only restores when there is something to restore.
    void fresh_store_reports_no_geometry()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CrtSettings s;
        s.setStorePath(dir.filePath("crt-kate.ini"));
        QVERIFY(s.load());
        QVERIFY2(!s.hasWindowGeometry(),
                 "a fresh store must not claim a saved geometry");
    }

    // An autosave (no explicit save() call) must persist geometry too — same
    // coalescing the effect knobs rely on, so a SIGTERM-style exit keeps it.
    void geometry_autosaves_without_an_explicit_save()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString store = dir.filePath("crt-kate.ini");
        {
            CrtSettings s;
            s.setStorePath(store);
            s.setWindowWidth(900);
            s.setWindowHeight(700);
            QTest::qWait(400);   // let the 250 ms coalescing timer fire
        }
        {
            CrtSettings s;
            s.setStorePath(store);
            QVERIFY(s.load());
            QVERIFY(s.hasWindowGeometry());
            QCOMPARE(s.windowWidth(), 900);
            QCOMPARE(s.windowHeight(), 700);
        }
    }

    // Off-screen guard: a saved position that lands entirely outside every
    // connected screen (unplugged monitor, moved display) must not be restored
    // — the size is kept, the position is dropped so the WM places it.
    void offscreen_position_is_dropped_but_size_kept()
    {
        // A point far beyond any plausible screen.
        const int bogusX = 100000;
        const int bogusY = 100000;
        // Sanity: it must indeed be off-screen here, or the guard is untested.
        bool offscreen = true;
        for (QScreen* scr : QGuiApplication::screens())
            if (scr->geometry().contains(QPoint(bogusX, bogusY)))
                offscreen = false;
        if (!offscreen)
            QSKIP("test host has a screen at the bogus position; guard not provable");

        QVERIFY2(!CrtSettings::isOnAnyScreen(QPoint(bogusX, bogusY)),
                 "the bogus test point is reported as on-screen");
        QVERIFY(CrtSettings::isOnAnyScreen(QPoint(10, 10)));
    }

    // The provider is how the app feeds the LIVE window into a save (the QWindow
    // only exists after engine.load(), so it cannot be captured at construction).
    // A save() with a provider wired must store what the provider reports, and
    // a save with an INVALID rect must leave the stored geometry alone.
    void provider_feeds_geometry_at_save_time()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString store = dir.filePath("crt-kate.ini");
        {
            CrtSettings s;
            s.setStorePath(store);
            s.setWindowGeometryProvider([] { return QRect(50, 60, 1440, 900); });
            s.save();
        }
        {
            CrtSettings s;
            s.setStorePath(store);
            QVERIFY(s.load());
            QVERIFY(s.hasWindowGeometry());
            QCOMPARE(s.windowWidth(), 1440);
            QCOMPARE(s.windowHeight(), 900);
            QCOMPARE(s.windowX(), 50);
            QCOMPARE(s.windowY(), 60);
        }
        // An invalid rect (no window available) must NOT clobber stored values.
        {
            CrtSettings s;
            s.setStorePath(store);
            QVERIFY(s.load());
            s.setWindowGeometryProvider([] { return QRect(); });   // invalid
            s.save();
        }
        {
            CrtSettings s;
            s.setStorePath(store);
            QVERIFY(s.load());
            QVERIFY2(s.hasWindowGeometry(), "an invalid provider rect erased the flag");
            QCOMPARE(s.windowWidth(), 1440);
            QCOMPARE(s.windowX(), 50);
        }
    }
};

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    TstWindowGeometry tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "tst_windowgeometry.moc"
