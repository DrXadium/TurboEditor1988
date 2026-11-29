// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "TvModal.h"
#include <QList>

// Close/exit confirmation (2026-11-29, Xadium): closing a modified file or
// quitting with unsaved changes must prompt Save / Don't Save / Cancel, Kate
// behaviour. A TvModal subclass like AboutModal - the body and three plates are
// owned by the dialog and composited into the CRT texture.
class QuitConfirmModal : public TvModal
{
    Q_OBJECT
public:
    // The three outcomes the funnel switches on. The button ROLES are distinct
    // TvModal roles; choiceForRole() maps any role (or an unknown one) to one of
    // these, defaulting to Cancel - the safe choice that aborts the quit.
    enum QuitChoice { Save, Discard, Cancel };

    // Distinct button roles. TvModal::Accept/Reject are taken (they close the
    // modal); these are custom roles that also close it but report back which.
    static constexpr int SaveRole = 100;
    static constexpr int DiscardRole = 101;
    static constexpr int CancelRole = 102;

    explicit QuitConfirmModal(QWidget* parent = nullptr);

    // Role -> choice. An unknown role (dismissed without a button) -> Cancel.
    static QuitChoice choiceForRole(int role);

    // The "should I prompt?" predicate: true when at least one tab is modified.
    // The funnel calls this before showing the dialog - no modified tabs means
    // quit proceeds with no prompt.
    static bool anyModified(const QList<bool>& modifiedFlags);
};
