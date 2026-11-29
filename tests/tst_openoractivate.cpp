// SPDX-License-Identifier: GPL-3.0-or-later
// 2026-11-27: default-app file opening - one tab per file, always.
//
// A file can reach the editor by several routes (session restore, File > Open,
// a command-line argument, a hand-off from a second launch). Whichever route it
// takes, it must land in ONE tab: two Documents on one path means two buffers
// that silently overwrite each other.
//
// TDD: written before indexOfFile()/openOrActivate() exist.
#include <QtTest>
#include <QApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <QUrl>

#include <ktexteditor/document.h>
#include <ktexteditor/view.h>

#include "src/editor/EditorTabManager.h"

class TstOpenOrActivate : public QObject
{
    Q_OBJECT

    static QString writeFile(const QTemporaryDir& dir, const QString& name,
                             const QString& body)
    {
        const QString path = dir.path() + QLatin1Char('/') + name;
        QFile f(path);
        if (f.open(QIODevice::WriteOnly))
            f.write(body.toUtf8());
        return path;
    }

private slots:
    void initTestCase()
    {
        if (qgetenv("QT_QPA_PLATFORM").isEmpty())
            qputenv("QT_QPA_PLATFORM", "offscreen");
    }

    // The promise the user made explicit: an already-open file is switched to,
    // not opened again.
    //
    // Every EditorTabManager starts with one untitled document (its constructor
    // calls newDocument()), so counts are compared against that baseline.
    void opening_the_same_file_twice_keeps_one_tab()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeFile(dir, QStringLiteral("a.txt"), QStringLiteral("a\n"));

        EditorTabManager m;
        const int baseline = m.viewCount();
        m.openFile(QUrl::fromLocalFile(path));
        QCOMPARE(m.viewCount(), baseline + 1);
        const int opened = m.activeIndex();

        QVERIFY(m.openOrActivate(QUrl::fromLocalFile(path)));
        QCOMPARE(m.viewCount(), baseline + 1);
        QCOMPARE(m.activeIndex(), opened);
    }

    // Xadium 2026-11-29: "i'm able to just open the same file twice". The two
    // user-facing doors (File > Open and Recent Files) call openFile()
    // directly, which used to append unconditionally. openFile() is the choke
    // point now: the check lives there, so no door can miss it.
    void openFile_twice_leaves_one_tab_and_activates_it()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString a = writeFile(dir, QStringLiteral("a.txt"), QStringLiteral("a\n"));
        const QString b = writeFile(dir, QStringLiteral("b.txt"), QStringLiteral("b\n"));

        EditorTabManager m;
        const int baseline = m.viewCount();
        m.openFile(QUrl::fromLocalFile(a));
        m.openFile(QUrl::fromLocalFile(b));
        QCOMPARE(m.viewCount(), baseline + 2);

        m.openFile(QUrl::fromLocalFile(a));      // the second open of file A
        QCOMPARE(m.viewCount(), baseline + 2);
        QCOMPARE(m.activeIndex(), baseline);     // switched to the tab it already had
        QCOMPARE(m.activeDocument()->url().toLocalFile(), a);
    }

    // One file, one buffer: a symlink names the same file, so its tab is
    // activated rather than a second Document being created on one path.
    void openFile_collapses_a_symlink_of_an_open_file()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeFile(dir, QStringLiteral("a.txt"), QStringLiteral("a\n"));
        const QString link = dir.path() + QStringLiteral("/alias.txt");
        QVERIFY(QFile::link(path, link));

        EditorTabManager m;
        const int baseline = m.viewCount();
        m.openFile(QUrl::fromLocalFile(path));
        m.openFile(QUrl::fromLocalFile(link));

        QCOMPARE(m.viewCount(), baseline + 1);
        QCOMPARE(m.activeDocument()->url().toLocalFile(), path);
    }

    // Activating is not reloading: an already-open file with unsaved edits must
    // come back to the front with the edits intact, not re-read from disk.
    void openFile_on_a_modified_file_keeps_the_edits()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeFile(dir, QStringLiteral("a.txt"), QStringLiteral("on disk\n"));

        EditorTabManager m;
        m.openFile(QUrl::fromLocalFile(path));
        KTextEditor::Document* open = m.activeDocument();
        QVERIFY(open);
        open->setText(QStringLiteral("edited in the buffer"));

        m.openFile(QUrl::fromLocalFile(path));

        QCOMPARE(m.activeDocument(), open);
        QVERIFY2(m.activeDocument()->isModified(), "re-open must not reload the file");
        QCOMPARE(m.activeDocument()->text(), QStringLiteral("edited in the buffer"));
    }

    // The same file reached by another spelling is still the same file: a URI, a
    // path with ./ in it, or a symlink must all find the open tab.
    void same_file_by_three_spellings_matches()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeFile(dir, QStringLiteral("a.txt"), QStringLiteral("a\n"));
        const QString link = dir.path() + QStringLiteral("/alias.txt");
        QVERIFY(QFile::link(path, link));

        EditorTabManager m;
        const int baseline = m.viewCount();
        m.openFile(QUrl::fromLocalFile(path));

        QVERIFY(m.openOrActivate(QUrl::fromLocalFile(path).toString()));   // file:// URI
        QVERIFY(m.openOrActivate(QUrl::fromLocalFile(dir.path() + QStringLiteral("/./a.txt"))));
        QVERIFY(m.openOrActivate(QUrl::fromLocalFile(link)));              // symlink

        QCOMPARE(m.viewCount(), baseline + 1);
    }

    void different_files_get_separate_tabs()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString a = writeFile(dir, QStringLiteral("a.txt"), QStringLiteral("a\n"));
        const QString b = writeFile(dir, QStringLiteral("b.txt"), QStringLiteral("b\n"));

        EditorTabManager m;
        const int baseline = m.viewCount();
        QVERIFY(m.openOrActivate(QUrl::fromLocalFile(a)));
        const int first = m.activeIndex();
        QVERIFY(m.openOrActivate(QUrl::fromLocalFile(b)));

        QCOMPARE(m.viewCount(), baseline + 2);
        QCOMPARE(m.activeIndex(), first + 1);   // the newly opened file is active
    }

    // Switching must be a real activation, not just a lookup.
    void activating_an_already_open_file_switches_to_it()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString a = writeFile(dir, QStringLiteral("a.txt"), QStringLiteral("a\n"));
        const QString b = writeFile(dir, QStringLiteral("b.txt"), QStringLiteral("b\n"));

        EditorTabManager m;
        const int baseline = m.viewCount();
        m.openFile(QUrl::fromLocalFile(a));
        m.openFile(QUrl::fromLocalFile(b));
        QCOMPARE(m.viewCount(), baseline + 2);
        QCOMPARE(m.activeIndex(), baseline + 1);

        QVERIFY(m.openOrActivate(QUrl::fromLocalFile(a)));
        QCOMPARE(m.activeIndex(), baseline);          // back on the first file's tab
        QCOMPARE(m.viewCount(), baseline + 2);
    }

    // An untitled document has an empty URL; it must never be mistaken for a file
    // (that would make the FIRST untitled tab eat every filename).
    void untitled_document_is_never_matched()
    {
        EditorTabManager m;
        m.newDocument();                   // the constructor already made one
        QCOMPARE(m.indexOfFile(QUrl()), -1);
        QCOMPARE(m.indexOfFile(QUrl::fromLocalFile(QStringLiteral("/tmp/a.txt"))), -1);
    }

    void directory_is_refused()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        EditorTabManager m;
        const int baseline = m.viewCount();
        QVERIFY(!m.openOrActivate(QUrl::fromLocalFile(dir.path())));
        QCOMPARE(m.viewCount(), baseline);      // no tab appeared for a directory
    }

    void missing_file_is_refused()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        EditorTabManager m;
        const int baseline = m.viewCount();
        QVERIFY(!m.openOrActivate(
            QUrl::fromLocalFile(dir.path() + QStringLiteral("/nope.txt"))));
        QCOMPARE(m.viewCount(), baseline);
    }

    // Untitled persistence (2026-11-29): a fileless buffer with content is
    // reopened by restoreUntitled() as a CLEAN Untitled tab (no `*`), carrying
    // the exact text that was in the buffer at exit.
    void restoreUntitled_opens_clean_tab_with_text()
    {
        EditorTabManager m;
        const int baseline = m.viewCount();

        m.restoreUntitled(QStringLiteral("line one\nline two"));

        QCOMPARE(m.viewCount(), baseline + 1);
        KTextEditor::Document* doc = m.activeDocument();
        QVERIFY(doc);
        QVERIFY2(doc->url().isEmpty(), "a restored untitled tab must have no file");
        QCOMPARE(doc->text(), QStringLiteral("line one\nline two"));
        QVERIFY2(!doc->isModified(),
                 "a restored untitled buffer opens CLEAN (Kate-style), not modified");
    }

    // An empty restore text still creates a valid (blank) untitled tab - the
    // placeholder the editor always keeps - and never crashes.
    void restoreUntitled_empty_text_still_yields_a_tab()
    {
        EditorTabManager m;
        const int baseline = m.viewCount();
        m.restoreUntitled(QString());
        QCOMPARE(m.viewCount(), baseline + 1);
        QVERIFY(m.activeDocument());
    }
};

QTEST_MAIN(TstOpenOrActivate)
#include "tst_openoractivate.moc"
