// SPDX-License-Identifier: GPL-3.0-or-later
#include "QuitConfirmModal.h"
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

QuitConfirmModal::QuitConfirmModal(QWidget* parent)
    : TvModal(parent)
{
    setTitle(tr("Unsaved changes"));
    setObjectName(QStringLiteral("quitConfirmModal"));

    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("quitConfirmBody"));
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    auto* text = new QLabel;
    text->setObjectName(QStringLiteral("tvQuitConfirmText"));
    text->setTextFormat(Qt::PlainText);
    text->setWordWrap(true);
    // BLACK ink on the grey house panel (same as AboutModal).
    text->setStyleSheet(QStringLiteral("color: #000000; background: transparent;"));
    text->setText(tr("You have unsaved changes.\n\n"
                     "Save them before closing?"));
    layout->addWidget(text);
    layout->addStretch();

    setBody(body);

    // Kate order: Save, Don't Save, Cancel. Buttons lay out right-to-left from
    // the bottom-right corner, so added LAST ends up rightmost (Cancel on the
    // far right, Save on the left) - matching the usual dialog arrangement.
    addButton(tr("Cancel"), CancelRole);
    addButton(tr("Don't Save"), DiscardRole);
    addButton(tr("Save"), SaveRole);
}

QuitConfirmModal::QuitChoice QuitConfirmModal::choiceForRole(int role)
{
    switch (role) {
    case SaveRole:
        return Save;
    case DiscardRole:
        return Discard;
    default:
        return Cancel;   // unknown / dismissed -> abort the quit
    }
}

bool QuitConfirmModal::anyModified(const QList<bool>& modifiedFlags)
{
    for (bool m : modifiedFlags)
        if (m)
            return true;
    return false;
}
