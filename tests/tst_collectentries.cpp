// SPDX-License-Identifier: GPL-3.0-or-later
// 2026-11-29: untitled persistence - the session entry set must carry a
// fileless buffer that has content, so a relaunch reopens it as an Untitled
// tab. Pristine placeholders (empty url AND empty text) must stay excluded.
//
// TDD: written before collectSessionEntries() exists as a testable function.
#include <QtTest>
#include <QUrl>
#include <QPoint>
#include <QVector>
#include <QStringList>

#include "src/session/SessionCollect.h"   // the pure collectSessionEntries() seam

class TstCollectEntries : public QObject
{
    Q_OBJECT

private slots:
    // A file-backed tab yields a non-empty fileUrl and NO bufferText; a
    // fileless tab WITH content yields an empty fileUrl + its text; a pristine
    // placeholder (empty url, empty text) is skipped entirely.
    void collects_files_untitled_and_skips_pristine_placeholder()
    {
        // Tab order: [fileA, untitled-with-text, pristine placeholder, fileB]
        const QStringList urls{
            QStringLiteral("file:///tmp/a.txt"),
            QString(),                     // untitled with text below
            QString(),                     // pristine placeholder
            QStringLiteral("file:///tmp/b.txt"),
        };
        const QStringList texts{
            QString(),                     // fileA: buffer text not persisted
            QStringLiteral("draft notes"), // untitled carries its text
            QString(),                     // pristine: no text
            QString(),                     // fileB
        };
        const int activeIndex = 1;
        const int count = urls.size();

        auto urlFn  = [&](int i) { return QUrl(urls.at(i)); };
        auto textFn = [&](int i) { return texts.at(i); };
        auto curFn  = [&](int i) { return QPoint(i, i); };  // {column, line}

        const auto entries = collectSessionEntries(count, activeIndex, urlFn, textFn, curFn);

        // pristine placeholder dropped -> 3 entries remain.
        QCOMPARE(entries.size(), 3);

        // entry 0: fileA
        QCOMPARE(entries[0].fileUrl, QUrl(QStringLiteral("file:///tmp/a.txt")));
        QVERIFY(entries[0].bufferText.isEmpty());
        QCOMPARE(entries[0].activeIndex, activeIndex);

        // entry 1: untitled with content
        QVERIFY2(entries[1].fileUrl.isEmpty(), "untitled entry must have no fileUrl");
        QCOMPARE(entries[1].bufferText, QStringLiteral("draft notes"));

        // entry 2: fileB (shifted down after the placeholder was dropped)
        QCOMPARE(entries[2].fileUrl, QUrl(QStringLiteral("file:///tmp/b.txt")));
        QVERIFY(entries[2].bufferText.isEmpty());
    }

    // Every pristine placeholder is skipped - a fresh app with one blank tab
    // collects ZERO entries (so "I closed everything" persists as empty).
    void pristine_only_collects_no_entries()
    {
        auto urlFn  = [](int) { return QUrl(); };
        auto textFn = [](int) { return QString(); };
        auto curFn  = [](int) { return QPoint(); };
        const auto entries = collectSessionEntries(1, 0, urlFn, textFn, curFn);
        QVERIFY2(entries.isEmpty(), "a lone placeholder must collect to zero entries");
    }
};

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    TstCollectEntries tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "tst_collectentries.moc"
