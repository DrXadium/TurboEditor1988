// SPDX-License-Identifier: GPL-3.0-or-later
// 2026-11-29: close/exit confirmation. When any tab is modified, quitting must
// prompt Save / Don't Save / Cancel (Kate behaviour). This pins the decision
// logic: which choice a button role maps to, and the "is anything modified"
// predicate the funnel consults before prompting.
#include <QtTest>
#include <QApplication>
#include <QPushButton>
#include <QSignalSpy>
#include <QString>
#include <QList>

#include "src/shell/QuitConfirmModal.h"

namespace {
// The house modal's plates are QPushButtons; find one by its visible text.
QPushButton* buttonWithText(QWidget* parent, const QString& text)
{
    for (QPushButton* b : parent->findChildren<QPushButton*>())
        if (b->text() == text)
            return b;
    return nullptr;
}
}   // namespace

// A stand-in document for the modified-predicate test: the real predicate walks
// KTextEditor::Document::isModified, but the decision logic only needs a bool
// per tab, so the test drives the modal's choice mapping directly.
class TstQuitConfirm : public QObject
{
    Q_OBJECT

private slots:
    // Three buttons, one per choice, in the Kate order (Save / Don't Save /
    // Cancel). Roles must be distinct and map to the right QuitChoice.
    void three_buttons_map_to_save_discard_cancel()
    {
        QuitConfirmModal m;
        QCOMPARE(m.buttonCount(), 3);
        // Role -> choice mapping is the contract the funnel switches on.
        QCOMPARE(m.choiceForRole(QuitConfirmModal::SaveRole), QuitConfirmModal::Save);
        QCOMPARE(m.choiceForRole(QuitConfirmModal::DiscardRole), QuitConfirmModal::Discard);
        QCOMPARE(m.choiceForRole(QuitConfirmModal::CancelRole), QuitConfirmModal::Cancel);
        // Distinct roles: no two buttons can collide into the same choice.
        QVERIFY(QuitConfirmModal::SaveRole != QuitConfirmModal::DiscardRole);
        QVERIFY(QuitConfirmModal::DiscardRole != QuitConfirmModal::CancelRole);
        QVERIFY(QuitConfirmModal::SaveRole != QuitConfirmModal::CancelRole);
    }

    // An unknown role (e.g. the modal was dismissed without a button) must map
    // to Cancel - the safe default that aborts the quit.
    void unknown_role_defaults_to_cancel()
    {
        QuitConfirmModal m;
        QCOMPARE(m.choiceForRole(999), QuitConfirmModal::Cancel);
        QCOMPARE(m.choiceForRole(-1), QuitConfirmModal::Cancel);
    }

    // The predicate: a quit proceeds without prompting when NOTHING is modified,
    // and prompts when at least one tab is modified.
    void anyModified_is_false_when_all_clean_and_true_when_one_modified()
    {
        QVERIFY(!QuitConfirmModal::anyModified({ false, false, false }));
        QVERIFY(QuitConfirmModal::anyModified({ false, true, false }));
        QVERIFY(QuitConfirmModal::anyModified({ true }));
        QVERIFY(!QuitConfirmModal::anyModified({}));
    }

    // BUG (2026-11-29, Xadium: "no matter what I pick, the dialog vanishes and
    // the app stays open"). TvModal::addButton used to collapse every non-Accept
    // role into reject(), so Save and Don't Save both reported Reject (0) and the
    // funnel read that as Cancel. The contract in TvModal.h says a custom role
    // closes the modal WITH THAT ROLE - pin it.
    void custom_role_button_reports_its_own_role()
    {
        TvModal m;
        m.addButton(QStringLiteral("OK"), TvModal::Accept);
        m.addButton(QStringLiteral("Do It"), 42);
        QSignalSpy spy(&m, &TvModal::finished);

        QPushButton* custom = buttonWithText(&m, QStringLiteral("Do It"));
        QVERIFY2(custom, "custom-role plate not found");
        custom->click();

        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.at(0).at(0).toInt(), 42);
    }

    // Each plate of the real confirm dialog must report a role the funnel maps
    // to the matching choice. This is the exact defect that made Save behave
    // like Cancel.
    void save_discard_and_cancel_plates_report_their_choices()
    {
        struct Case { const char* text; QuitConfirmModal::QuitChoice want; };
        const Case cases[] = {
            { "Save", QuitConfirmModal::Save },
            { "Don't Save", QuitConfirmModal::Discard },
            { "Cancel", QuitConfirmModal::Cancel },
        };
        for (const Case& c : cases) {
            QuitConfirmModal m;
            QSignalSpy spy(&m, &TvModal::finished);
            QPushButton* b = buttonWithText(&m, QString::fromUtf8(c.text));
            QVERIFY2(b, c.text);
            b->click();
            QCOMPARE(spy.count(), 1);
            const int role = spy.at(0).at(0).toInt();
            QVERIFY2(QuitConfirmModal::choiceForRole(role) == c.want, c.text);
        }
    }
};

int main(int argc, char** argv)
{
    QApplication app(argc, argv);   // QuitConfirmModal is a QWidget
    TstQuitConfirm tc;
    return QTest::qExec(&tc, argc, argv);
}
#include "tst_quitconfirm.moc"
