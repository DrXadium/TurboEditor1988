// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QString>
#include <QUrl>

#include <functional>

#include "EditorTabManager.h"

// One save-as command for every path that can save a buffer to a NEW file.
//
// The quit funnel used to call EditorTabManager::saveActiveAs(), which is
// KTextEditor's Document::documentSaveAs() - Kate's own Qt dialog, opened as a
// host-themed top-level window with no Places column and none of this app's
// recents. File > Save As used the app's Turbo Vision dock, so the two paths
// drifted apart (Xadium 2026-11-29) and the one nobody re-checked was the one
// the user meets at exit.
//
// Taking the prompt as a parameter keeps the dialog choice with the
// composition root, which owns the shell, the recents and the settings, while
// this function owns the decision: what a chosen path, an empty path and a
// failed save each mean. Keeping the decision here is also what makes it
// testable without driving a modal dialog.
namespace SaveAsFlow {

// Shows the file dialog and returns the chosen path, or an empty string when
// the user cancels. Supplied by the caller; in the app it is the Turbo Vision
// dock.
using PathPrompt = std::function<QString()>;

// Saves the manager's ACTIVE document to the path the prompt returns and
// returns that path. Returns an empty string when the prompt is cancelled (the
// document is left exactly as it was, modified mark included) or when the save
// fails - callers treat both as "nothing was written".
inline QString saveActiveAs(EditorTabManager& tabs, const PathPrompt& prompt)
{
    if (!prompt)
        return QString();
    const QString path = prompt();
    if (path.isEmpty())
        return QString();          // cancelled: the buffer is untouched
    if (!tabs.saveActiveAs(QUrl::fromLocalFile(path)))
        return QString();          // the write failed: report nothing saved
    return path;
}

} // namespace SaveAsFlow
