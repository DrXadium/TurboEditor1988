// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <QPoint>
#include <QString>
#include <QUrl>
#include <QVector>
#include "src/session/SessionManager.h"

// Builds the session entry set from the live tab set (2026-11-29, untitled
// persistence). Pure so it is unit-testable without constructing an
// EditorTabManager: the composition root (main.cpp) passes the tab count and
// three accessors. Kept out of SessionManager itself so crt-session stays free
// of an editor dependency.
//
// Rules:
//  - A file-backed tab (non-empty url) yields an entry with its cursor and an
//    EMPTY bufferText - the file lives on disk, not in the session.
//  - A fileless tab WITH content yields an entry with an EMPTY fileUrl and its
//    text in bufferText, so a relaunch reopens it as an Untitled tab.
//  - A pristine placeholder (empty url AND empty text) is SKIPPED, so "I closed
//    everything" collects to zero entries and persists as an empty set.
//
// cursorFn returns QPoint{column, line} (EditorTabManager::viewCursorPosition's
// convention); this maps it to the Entry's line/column fields.
template <typename UrlFn, typename TextFn, typename CursorFn>
QVector<SessionManager::Entry> collectSessionEntries(int viewCount, int activeIndex,
                                                     UrlFn&& urlFn, TextFn&& textFn,
                                                     CursorFn&& cursorFn)
{
    QVector<SessionManager::Entry> entries;
    for (int i = 0; i < viewCount; ++i) {
        const QUrl url = urlFn(i);
        if (url.isEmpty()) {
            // Untitled buffer: persist it only when it actually holds content.
            const QString text = textFn(i);
            if (text.isEmpty())
                continue;                      // pristine placeholder
            SessionManager::Entry e;
            e.fileUrl = QUrl();
            e.bufferText = text;
            e.line = 0;
            e.column = 0;
            e.activeIndex = activeIndex;
            entries.append(e);
            continue;
        }
        const QPoint p = cursorFn(i);          // {column, line}
        entries.append({ url, p.y(), p.x(), activeIndex, QString() });
    }
    return entries;
}
