// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QDir>
#include <QFileInfo>
#include <QString>
#include <QUrl>

// The directory a "file not yet chosen" operation should START in: the folder
// of the ACTIVE file-backed document (2026-11-30, Xadium: "when i'm focused on
// a tab and i File > Open it starts navigating at the path the tab document is
// in"). Both File > Open and File > Open as Split passed QDir::currentPath()
// instead - the directory the PROCESS happened to be launched from, which has
// nothing to do with what is on screen.
//
// Pure so it is unit-testable without constructing an EditorTabManager or
// driving a modal file dialog. Returns `fallback` when there is no active
// document or when it is untitled (no path on disk yet), so callers keep their
// previous behaviour as the default.
inline QString activeDocumentDir(const QUrl& activeUrl, const QString& fallback)
{
    if (activeUrl.isEmpty() || !activeUrl.isLocalFile())
        return fallback;
    const QString path = activeUrl.toLocalFile();
    if (path.isEmpty())
        return fallback;
    const QFileInfo fi(path);
    if (fi.filePath().isEmpty() || fi.filePath() == QStringLiteral("/"))
        return fallback;   // no real document behind the URL
    const QString dir = fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
    if (dir.isEmpty())
        return fallback;
    return dir;
}
