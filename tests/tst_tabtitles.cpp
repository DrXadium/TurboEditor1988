// SPDX-License-Identifier: GPL-3.0-or-later
// 2026-11-27: the unsaved marker on a tab.
//
// Xadium: "if a file is unsaved after alteration we need an * after its filename
// in the tab". A tab's title is the only place the strip has room to say it, so
// syncTabs() decorates the name. The catch: syncTabs() only re-ran on edits while
// a document had NO url, so a saved file's tab never refreshed at all - which is
// why nothing showed unsaved state before.
//
// TDD: written before syncTabs() appends the marker and before modifiedChanged
// is connected.
#include <QtTest>
#include <QApplication>
#include <QTemporaryDir>
#include <QFile>
#include <QUrl>
#include <QStringList>

#include <ktexteditor/document.h>
#include <ktexteditor/view.h>

#include "src/editor/EditorTabManager.h"

class TstTabTitles : public QObject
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

    // The title of the tab for `index`, as last reported by tabsChanged.
    static QString titleAt(const QStringList& titles, int index)
    {
        return index >= 0 && index < titles.size() ? titles[index] : QString();
    }

private slots:
    void initTestCase()
    {
        if (qgetenv("QT_QPA_PLATFORM").isEmpty())
            qputenv("QT_QPA_PLATFORM", "offscreen");
    }

    void clean_document_has_no_star()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeFile(dir, QStringLiteral("notes.txt"),
                                       QStringLiteral("hello\n"));

        EditorTabManager m;
        QStringList titles;
        connect(&m, &EditorTabManager::tabsChanged, this,
                [&titles](const QStringList& t, int) { titles = t; });

        m.openFile(QUrl::fromLocalFile(path));
        QCOMPARE(titleAt(titles, m.activeIndex()), QStringLiteral("notes.txt"));
    }

    // The feature: an edit marks the tab.
    void modified_document_gets_a_star()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeFile(dir, QStringLiteral("notes.txt"),
                                       QStringLiteral("hello\n"));

        EditorTabManager m;
        QStringList titles;
        connect(&m, &EditorTabManager::tabsChanged, this,
                [&titles](const QStringList& t, int) { titles = t; });
        m.openFile(QUrl::fromLocalFile(path));

        KTextEditor::Document* doc = m.documents().at(m.activeIndex());
        doc->insertText(KTextEditor::Cursor(0, 0), QStringLiteral("x"));
        QVERIFY2(doc->isModified(), "the test's edit did not mark the document modified");

        QCOMPARE(titleAt(titles, m.activeIndex()), QStringLiteral("notes.txt*"));
    }

    // Saving is the other half: the marker must go away.
    void saving_clears_the_star()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeFile(dir, QStringLiteral("notes.txt"),
                                       QStringLiteral("hello\n"));

        EditorTabManager m;
        QStringList titles;
        connect(&m, &EditorTabManager::tabsChanged, this,
                [&titles](const QStringList& t, int) { titles = t; });
        m.openFile(QUrl::fromLocalFile(path));

        KTextEditor::Document* doc = m.documents().at(m.activeIndex());
        doc->insertText(KTextEditor::Cursor(0, 0), QStringLiteral("x"));
        QCOMPARE(titleAt(titles, m.activeIndex()), QStringLiteral("notes.txt*"));

        QVERIFY(doc->save());
        QVERIFY(!doc->isModified());
        QCOMPARE(titleAt(titles, m.activeIndex()), QStringLiteral("notes.txt"));
    }

    // Untitled documents are named after their first line; they get the marker on
    // the same rule, or a typed-but-unsaved buffer would look saved.
    void untitled_document_typed_gets_a_star()
    {
        EditorTabManager m;
        QStringList titles;
        connect(&m, &EditorTabManager::tabsChanged, this,
                [&titles](const QStringList& t, int) { titles = t; });
        m.newDocument();

        KTextEditor::Document* doc = m.documents().at(m.activeIndex());
        doc->insertText(KTextEditor::Cursor(0, 0), QStringLiteral("draft"));
        QVERIFY(doc->isModified());

        QCOMPARE(titleAt(titles, m.activeIndex()), QStringLiteral("draft*"));
    }
};

QTEST_MAIN(TstTabTitles)
#include "tst_tabtitles.moc"
