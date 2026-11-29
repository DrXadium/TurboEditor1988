// SPDX-License-Identifier: GPL-3.0-or-later
// 2026-11-27: default-app file opening - the argument rules.
//
// The command line and the hand-off socket both arrive as "tokens", and both
// must answer the same questions: which tokens are files, what do they resolve
// to, and how do the two processes carry them. Keeping that here (pure, no UI,
// no socket) is what lets the rules be tested without launching the editor.
#include <QtTest>
#include <QTemporaryDir>
#include <QFile>
#include <QDir>
#include <QUrl>
#include "src/launch/LaunchArgs.h"

class TstLaunchArgs : public QObject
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

    // A file manager passes plain paths; a relative one must resolve against the
    // caller's working directory, not whatever the process happens to sit in.
    void plain_paths_resolve_against_cwd()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        writeFile(dir, QStringLiteral("a.txt"), QStringLiteral("a"));

        const QVector<QUrl> urls = LaunchArgs::resolveFiles({ QStringLiteral("a.txt") },
                                                            dir.path());
        QCOMPARE(urls.size(), 1);
        QCOMPARE(urls[0].toLocalFile(), dir.path() + QStringLiteral("/a.txt"));
        QVERIFY(urls[0].isLocalFile());
    }

    // %U-style callers send URIs rather than paths.
    void file_url_tokens_are_accepted()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = writeFile(dir, QStringLiteral("x.md"), QStringLiteral("m"));

        const QVector<QUrl> urls = LaunchArgs::resolveFiles(
            { QUrl::fromLocalFile(path).toString() }, QStringLiteral("/nonexistent"));
        QCOMPARE(urls.size(), 1);
        QCOMPARE(urls[0].toLocalFile(), path);
    }

    // The same file named twice must collapse to one tab, and the FIRST
    // position is kept so the command line's order still means something.
    void duplicates_collapse_keeping_first()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        writeFile(dir, QStringLiteral("a.txt"), QStringLiteral("a"));

        const QVector<QUrl> urls = LaunchArgs::resolveFiles(
            { QStringLiteral("a.txt"), QStringLiteral("./a.txt") }, dir.path());
        QCOMPARE(urls.size(), 1);
        QCOMPARE(urls[0].toLocalFile(), dir.path() + QStringLiteral("/a.txt"));
    }

    // Qt and the AppImage runtime both own flags; a bare -- ends the options and
    // makes everything after it a file, even if it starts with a dash.
    // This app defines no options of its own, so there is no "option value" case
    // to allow for - anything dash-prefixed before -- is dropped.
    void option_like_tokens_are_skipped_until_double_dash()
    {
        const QStringList tokens = LaunchArgs::fileTokens(
            { QStringLiteral("-x"), QStringLiteral("--"), QStringLiteral("-a.txt") });
        QCOMPARE(tokens, QStringList{ QStringLiteral("-a.txt") });
    }

    // Spaces and non-ASCII are ordinary in filenames and must not split or mangle.
    void path_with_spaces_and_non_ascii_survives()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString name = QStringLiteral("my notes – ü.txt");
        writeFile(dir, name, QStringLiteral("hello"));

        const QVector<QUrl> urls = LaunchArgs::resolveFiles({ name }, dir.path());
        QCOMPARE(urls.size(), 1);
        QCOMPARE(urls[0].toLocalFile(), dir.path() + QLatin1Char('/') + name);
    }

    // The socket carries one JSON line: the sender's cwd plus its tokens.
    void payload_round_trips_cwd_and_tokens()
    {
        const QString cwd = QStringLiteral("/home/someone/work");
        const QStringList tokens{ QStringLiteral("a.txt"), QStringLiteral("b c.txt") };

        QString gotCwd;
        QStringList gotTokens;
        QVERIFY(LaunchArgs::decode(LaunchArgs::encode(cwd, tokens), &gotCwd, &gotTokens));
        QCOMPARE(gotCwd, cwd);
        QCOMPARE(gotTokens, tokens);
    }

    // Another process writes this payload: it is untrusted input. Junk must be
    // refused rather than half-read.
    void garbage_payload_is_rejected()
    {
        QString cwd;
        QStringList tokens;
        QVERIFY(!LaunchArgs::decode("not json at all", &cwd, &tokens));
        QVERIFY(!LaunchArgs::decode("{}", &cwd, &tokens));          // no "files" key
        QVERIFY(!LaunchArgs::decode(QByteArray(), &cwd, &tokens));  // empty
    }
};

QTEST_MAIN(TstLaunchArgs)
#include "tst_launchargs.moc"
