// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVector>

// Default-app file opening (2026-11-27): turn a command line into files, and
// carry those files from a second launch to the running instance.
//
//   fileTokens()    arguments -> file tokens (options dropped, `--` honoured)
//   resolveFiles()  tokens + cwd -> absolute local-file URLs, deduped, in order
//   encode/decode() the one-line JSON the hand-off writes over the socket
//
// Everything here is pure - no UI, no socket, no globals - so the rules are
// testable without launching the editor.
namespace LaunchArgs {

// `arguments` is app.arguments().mid(1). Tokens starting with '-' are dropped
// until a bare "--"; everything after it is a file.
QStringList fileTokens(const QStringList& arguments);

// Resolves each token against `cwd` (relative tokens) or uses it as-is (absolute
// paths and file:// URLs). Duplicates collapse on the canonical path, keeping
// the first position. A token that is not a local file is dropped.
QVector<QUrl> resolveFiles(const QStringList& tokens, const QString& cwd);

// {"cwd":"...","files":["..."]} as one compact JSON object.
QByteArray encode(const QString& cwd, const QStringList& tokens);

// False for malformed input, a missing "files" array, or a payload over 1 MiB.
// The payload comes from another process, so it is never trusted.
bool decode(const QByteArray& payload, QString* cwd, QStringList* tokens);

}   // namespace LaunchArgs
