// SPDX-License-Identifier: GPL-3.0-or-later
// 2026-11-30 (Xadium): File > Open must START in the folder of the tab's file,
// not in whatever directory the process was launched from.
//
// TDD: written before activeDocumentDir() existed, against the rule stated
// above. The seam is pure (a QUrl in, a path out) so no modal dialog has to be
// driven to assert it.
#include <QtTest>
#include <QDir>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QUrl>

#include "src/editor/ActiveDir.h"

class TstActiveDir : public QObject
{
    Q_OBJECT

private slots:
    // The tab's file: the dialog starts in ITS folder.
    void file_backed_document_uses_its_own_folder()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString dir = tmp.path();
        const QString file = dir + QStringLiteral("/notes/todo.txt");
        QDir().mkpath(dir + QStringLiteral("/notes"));

        const QString got = activeDocumentDir(QUrl::fromLocalFile(file),
                                              QStringLiteral("/fallback"));
        QCOMPARE(got, dir + QStringLiteral("/notes"));
    }

    // No document (or an untitled one): keep the caller's old default rather
    // than inventing a path.
    void untitled_or_missing_falls_back()
    {
        const QString fb = QStringLiteral("/var/current");
        QCOMPARE(activeDocumentDir(QUrl(), fb), fb);
        QCOMPARE(activeDocumentDir(QUrl(QStringLiteral("file:///")), fb), fb);
    }

    // A relative-sounding or non-file URL is not a place to browse into.
    void non_local_urls_fall_back()
    {
        const QString fb = QStringLiteral("/var/current");
        QCOMPARE(activeDocumentDir(QUrl(QStringLiteral("https://example.com/a.txt")), fb), fb);
        QCOMPARE(activeDocumentDir(QUrl(QStringLiteral("Untitled")), fb), fb);
    }

    // An already-existing directory URL stays put (the dir IS the answer).
    void directory_urls_resolve_to_themselves()
    {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString got = activeDocumentDir(QUrl::fromLocalFile(tmp.path()),
                                              QStringLiteral("/fallback"));
        QCOMPARE(got, tmp.path());
    }
};

QTEST_APPLESS_MAIN(TstActiveDir)
#include "tst_activedir.moc"
