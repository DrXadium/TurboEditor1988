// SPDX-License-Identifier: GPL-3.0-or-later
// Quit-save (2026-11-29, Xadium): choosing Save in the close prompt opened
// Kate's own Qt save dialog - no Places column, none of this app's recents -
// instead of the Turbo Vision dock that File > Save As uses. Both paths now run
// one command, and this file pins its decision logic: the prompt supplies the
// path, the command saves the ACTIVE document there, and a cancelled prompt
// changes nothing at all.
//
// TDD: written before src/editor/SaveAsFlow.h exists.
#include <QtTest>
#include <QApplication>
#include <QTemporaryDir>
#include <QDir>
#include <QFile>
#include <QUrl>

#include <ktexteditor/document.h>

#include "src/editor/EditorTabManager.h"
#include "src/editor/SaveAsFlow.h"

class TstSaveAsFlow : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        if (qgetenv("QT_QPA_PLATFORM").isEmpty())
            qputenv("QT_QPA_PLATFORM", "offscreen");
    }

    // The quit path with an untitled, modified buffer: the prompt's path must
    // become the document's file and the bytes must reach the disk.
    void saves_the_active_document_to_the_prompted_path()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString target = dir.path() + QStringLiteral("/out.txt");

        EditorTabManager tabs;
        KTextEditor::Document* doc = tabs.activeDocument();
        QVERIFY(doc);
        doc->setText(QStringLiteral("hello"));

        const QString saved = SaveAsFlow::saveActiveAs(tabs, [&target] { return target; });

        QCOMPARE(saved, target);
        QCOMPARE(doc->url().toLocalFile(), target);
        QVERIFY2(!doc->isModified(), "a saved buffer must come back clean");
        QFile f(target);
        QVERIFY(f.open(QIODevice::ReadOnly));
        // KTextEditor terminates the file with the buffer's EOL on save, so the
        // check is on the content, not on an exact byte count.
        const QString onDisk = QString::fromUtf8(f.readAll());
        QVERIFY2(onDisk.startsWith(QStringLiteral("hello")),
                 qPrintable(QStringLiteral("written bytes: %1").arg(onDisk)));
    }

    // Cancel (the dialog's Cancel plate, or Escape): the user must stay in the
    // app with their text, so nothing is written and nothing is renamed.
    void cancel_writes_nothing_and_keeps_the_buffer_modified()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        EditorTabManager tabs;
        KTextEditor::Document* doc = tabs.activeDocument();
        QVERIFY(doc);
        doc->setText(QStringLiteral("keep me"));

        const QString saved = SaveAsFlow::saveActiveAs(tabs, [] { return QString(); });

        QVERIFY2(saved.isEmpty(), "a cancelled prompt must report no path");
        QVERIFY2(doc->url().isEmpty(), "cancel must not give the buffer a file name");
        QVERIFY2(doc->isModified(), "cancel must not clear the modified mark");
        QCOMPARE(doc->text(), QStringLiteral("keep me"));
        QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 0);
    }
};

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    TstSaveAsFlow tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "tst_saveasflow.moc"
