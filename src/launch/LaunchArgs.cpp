// SPDX-License-Identifier: GPL-3.0-or-later
#include "src/launch/LaunchArgs.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>

namespace {

// Identity for "is this the same file": the canonical path, so symlinks and ./
// spellings collapse; the absolute path is the fallback for a file that does not
// exist yet (canonicalFilePath() is empty then).
QString identityFor(const QString& path)
{
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath();
    return canonical.isEmpty() ? info.absoluteFilePath() : canonical;
}

// Untrusted: another process writes the hand-off payload.
constexpr int kMaxPayloadBytes = 1024 * 1024;

}   // namespace

QStringList LaunchArgs::fileTokens(const QStringList& arguments)
{
    QStringList out;
    bool filesOnly = false;
    for (const QString& token : arguments) {
        if (!filesOnly) {
            if (token == QLatin1String("--")) {
                filesOnly = true;
                continue;
            }
            if (token.startsWith(QLatin1Char('-')))
                continue;
        }
        out << token;
    }
    return out;
}

QVector<QUrl> LaunchArgs::resolveFiles(const QStringList& tokens, const QString& cwd)
{
    QVector<QUrl> out;
    QStringList seen;
    const QDir base(cwd);

    for (const QString& token : tokens) {
        if (token.isEmpty())
            continue;

        QString path;
        if (token.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) {
            const QUrl url(token);
            if (!url.isLocalFile())
                continue;
            path = url.toLocalFile();
        } else {
            // Relative paths belong to the SENDER's directory, which is why cwd
            // travels with the payload instead of being read from our own process.
            path = QDir::isAbsolutePath(token) ? token : base.absoluteFilePath(token);
        }
        if (path.isEmpty())
            continue;

        const QString id = identityFor(path);
        if (id.isEmpty() || seen.contains(id))
            continue;
        seen << id;
        out.append(QUrl::fromLocalFile(QDir::cleanPath(path)));
    }
    return out;
}

QByteArray LaunchArgs::encode(const QString& cwd, const QStringList& tokens)
{
    QJsonArray files;
    for (const QString& token : tokens)
        files.append(token);

    QJsonObject object;
    object.insert(QStringLiteral("cwd"), cwd);
    object.insert(QStringLiteral("files"), files);
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

bool LaunchArgs::decode(const QByteArray& payload, QString* cwd, QStringList* tokens)
{
    if (payload.isEmpty() || payload.size() > kMaxPayloadBytes)
        return false;

    QJsonParseError error{};
    const QJsonDocument doc = QJsonDocument::fromJson(payload, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject())
        return false;

    const QJsonObject object = doc.object();
    const QJsonValue files = object.value(QStringLiteral("files"));
    if (!files.isArray())
        return false;

    QStringList parsed;
    for (const QJsonValue& value : files.toArray()) {
        if (!value.isString())
            return false;
        parsed << value.toString();
    }

    if (cwd)
        *cwd = object.value(QStringLiteral("cwd")).toString();
    if (tokens)
        *tokens = parsed;
    return true;
}
