// SPDX-License-Identifier: GPL-3.0-or-later
#include "ContentBridge.h"
#include "src/editor/KeyNorm.h"
#include "src/shell/ShellWindow.h"
#include "src/shell/FKeyStatusBar.h"
#include "src/shell/TvLineEdit.h"
#include <QPainter>
#include <QLayout>
#include <QMenu>
#include <QFontMetrics>
#include <QMouseEvent>
#include <QMenuBar>
#include "../shell/MenuBar.h"
#include <QKeyEvent>
#include <QApplication>
#include <QDateTime>
#include <QFile>
#include <QAction>

ContentBridge::ContentBridge(QObject* parent) : QObject(parent) {}

void ContentBridge::setShellWindow(ShellWindow* shell)
{
    m_shell = shell;
    if (m_shell) {
        // Offscreen: the shell is rendered into frames, never mapped to a
        // real window (the visible window is the QML CRT scene).
        m_shell->setAttribute(Qt::WA_DontShowOnScreen);
        m_shell->ensurePolished();
        // Show BEFORE marking offscreen: a child's showEvent (TvFileDock
        // claims the keyboard, TvModal's Show filter claims it) only fires if
        // the parent window already exists. Production never called
        // shell.show() before this, so dock->show() delivered no Show event,
        // the keyboard was never claimed, and every keystroke leaked to the
        // editor behind the dialog (the 2026-11-21 live report: no caret, and
        // Backspace edited the document). Tests already show() first; doing
        // it here makes the order a guarantee of the bridge, not a caller
        // convention.
        m_shell->show();
        // Create the platform window WITHOUT mapping it. QMenuBar's popup
        // path (QMenuBarPrivate::popupAction) reads
        // window()->windowHandle()->screen() when a menu opens; on a shell
        // that was never shown, windowHandle() is null and clicking a menu
        // SIGSEGV'd (null QWindow). winId() forces the unmapped handle so
        // screen() resolves, while WA_DontShowOnScreen keeps it off-screen.
        m_shell->winId();
    }
}

void ContentBridge::update()
{
    if (!m_shell)
        return;
    if (m_shell->layout())
        m_shell->layout()->activate();
    const QSize sz = m_shell->size();
    if (sz.isEmpty())
        return;

    QImage frame(sz, QImage::Format_RGB32);
    frame.fill(Qt::black);
    QPainter painter(&frame);
    m_shell->render(&painter);   // the spec's QWidget::render fallback path

    // Composite registered popups (menus) on top, at their position relative to
    // the shell, so they're part of the texture the CRT samples.
    for (QWidget* popup : std::as_const(m_popups)) {
        if (!popup || !popup->isVisible())
            continue;
        // Popups are top-level (not shell children), so convert from global
        // coordinates via the shell's own top-level position.
        const QPoint rel = popup->pos() - m_shell->pos();
        painter.save();
        painter.translate(rel);
        // Spec 6/8: hard black drop shadow, offset (+2 cols, +1 row):
        // 2 cells wide along the right edge starting one row below the top,
        // 1 row tall along the bottom edge starting 2 cells right of the left
        // edge. Popups are composited here, so the shadow is drawn into the
        // same pass (a widget cannot paint outside its own rect).
        if (popup->inherits("QMenu")) {
            const QFontMetrics fm(popup->font());
            const int cellH = fm.height();
            const int cellW = qMax(1, fm.horizontalAdvance(QLatin1Char('M')));
            const int pw = popup->width();
            const int ph = popup->height();
            painter.fillRect(QRect(pw, cellH, 2 * cellW, ph), Qt::black);
            painter.fillRect(QRect(2 * cellW, ph, pw, cellH), Qt::black);
        }
        popup->render(&painter);
        painter.restore();
    }
    painter.end();

    m_frame = frame;
    ++m_frameSerial;
    emit frameChanged();
}

void ContentBridge::registerPopup(QWidget* popup)
{
    if (!popup || m_popups.contains(popup))
        return;

    // Wayland has no soft-disable for popup grabbing: a QMenu whose transient
    // parent has no native surface (our shell is WA_DontShowOnScreen) fails to
    // map as a grabbing popup, so isVisible() reverts to false once events are
    // dispatched and the visibility guard above would skip compositing it.
    // Force the popup into the spec's non-native-menu fallback (policy 2 in the
    // design spec, "render menus as non-native widgets"): it never maps to a
    // native window, stays visible, and QWidget::render() captures it reliably
    // on every platform. The menu is drawn only into the composited CRT texture,
    // never as a stray native window above the scene.
    //
    // QMenu-ONLY: an exec()'d modal dialog (SettingsDialog, QMessageBox) needs
    // a real window to receive input; WA_DontShowOnScreen would leave it visible
    // but uninteractable. Native top-level windows map fine on Wayland and stay
    // isVisible() after show, so they composite without hardening.
    if (auto* menu = qobject_cast<QMenu*>(popup)) {
        // Spec 7: while this dropdown is open the status line shows the
        // highlighted item's hint; closing restores the F-key row.
        connect(menu, &QMenu::hovered, this, [this](QAction* a) {
            if (!a) {
                setStatusHint(QString());
                return;
            }
            const QString hint = a->statusTip().isEmpty()
                ? a->text().remove(QLatin1Char('&'))
                : a->statusTip();
            setStatusHint(hint);
        });
        connect(menu, &QMenu::aboutToHide, this, [this] { setStatusHint(QString()); });
        if (!menu->testAttribute(Qt::WA_DontShowOnScreen))
            menu->setAttribute(Qt::WA_DontShowOnScreen);
        if (!menu->isVisible())
            menu->show();
    }

    m_popups.append(popup);
}

void ContentBridge::unregisterPopup(QWidget* popup)
{
    m_popups.removeAll(popup);
    if (m_popups.isEmpty())
        setStatusHint(QString());
}

void ContentBridge::setStatusHint(const QString& hint)
{
    if (!m_shell)
        return;
    if (auto* bar = m_shell->fkeyStatusBar()) {
        if (hint.isEmpty())
            bar->clearContextHint();
        else
            bar->setContextHint(hint);
    }
}

void ContentBridge::resizeShell(int w, int h)
{
    if (m_shell && w > 0 && h > 0 && m_shell->size() != QSize(w, h))
        m_shell->resize(w, h);
}

void ContentBridge::setCloseHandler(CloseHandler handler)
{
    m_closeHandler = std::move(handler);
}

bool ContentBridge::confirmClose()
{
    // No funnel installed (early boot / a dev run): allow the close rather than
    // trap the window. Otherwise defer to the Save/Don't Save/Cancel decision.
    if (!m_closeHandler)
        return true;
    return m_closeHandler();
}

void ContentBridge::forwardMouseEvent(int type, int button, int buttons,
                                      int modifiers, double x, double y)
{
    if (!m_shell)
        return;
    // x,y arrive in SHELL-local coords (== QML-local, 1:1). Resolve the child
    // under the point, then convert to THAT child's local frame — a child
    // widget's mousePressEvent hit-tests in its own coordinates, not the
    // shell's. (Posting at the shell makes QMainWindow::event() swallow it, so
    // we must send to the child with child-local coords + matching global.)
    const QPoint shellLocal{int(x), int(y)};
    // QML's MouseArea only ever emits press/release pairs - Qt's own
    // MouseButtonDblClick synthesis never runs for these synthesized events, so
    // widgets that act on a double-click (the file dock's ".." row, see
    // TvFileDock::mouseDoubleClickEvent) never saw one. Synthesize it here:
    // the second press on the SAME spot within the double-click interval
    // becomes DblClick, the same rule Qt applies to real input.
    QEvent::Type effectiveType = static_cast<QEvent::Type>(type);
    if (effectiveType == QEvent::MouseButtonPress) {
        const int interval = QApplication::doubleClickInterval();
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const bool isDouble = m_lastPressPos == shellLocal
                              && (now - m_lastPressMs) <= interval
                              && m_lastPressTarget == m_shell->childAt(shellLocal);
        m_lastPressPos = shellLocal;
        m_lastPressMs = now;
        m_lastPressTarget = m_shell->childAt(shellLocal);
        if (isDouble)
            effectiveType = QEvent::MouseButtonDblClick;
    }
    // Popups are top-level windows, not shell children, so childAt() can never
    // reach them. Resolve visible popups FIRST: a move over an open dropdown
    // must land in the popup (QMenu's hover highlight + the spec-7 status
    // hint depend on it).
    QWidget* target = popupAt(shellLocal);
    const QPoint shellGlobal = m_shell->mapToGlobal(shellLocal);
    // A press that MISSES an open popup must still reach the popup: QMenu hides
    // itself when it receives a press outside its rect. This app synthesizes
    // mouse events rather than relying on the popup's mouse grab, so without
    // this the dropdown stayed open when the user clicked the editor.
    // Popup-dismiss + dev-aid branches still key off the ORIGINAL type (a
    // synthesized DblClick behaves as the press it came from there too).
    if (effectiveType == QEvent::MouseButtonPress) {
        for (QWidget* popup : std::as_const(m_popups)) {
            if (!popup || !popup->isVisible())
                continue;
            const QPoint inPopup = popup->mapFromGlobal(shellGlobal);
            if (popup->rect().contains(inPopup))
                continue;               // inside: handled as a normal target
            // A click that landed INSIDE a child popup must never dismiss that
            // child's ANCESTOR. The recents submenu hangs outside the parent
            // File menu's rect, so a press on a recents row is "outside" the
            // File menu but inside its submenu. Sending the File menu a dismiss
            // press hides it - and hides the submenu with it (its child) - before
            // the RELEASE reaches the row, so the action never fires (measured
            // live: press hit=menuFileRecentFiles, release hit=KateViewInternal).
            // A popup that owns the resolved target belongs to the same menu
            // chain and must stay up. Qt's isAncestorOf() does NOT link these
            // popups (measured: submenu->parentWidget()==File menu but
            // FileMenu->isAncestorOf(submenu)==0), so walk the parent chain.
            if (target) {
                bool ownsTarget = false;
                for (QWidget* w = target; w; w = w->parentWidget())
                    if (w == popup) { ownsTarget = true; break; }
                if (ownsTarget)
                    continue;
            }
            auto* ev = new QMouseEvent(QEvent::MouseButtonPress, QPointF(inPopup),
                                       QPointF(shellGlobal),
                                       static_cast<Qt::MouseButton>(button),
                                       static_cast<Qt::MouseButtons>(buttons),
                                       static_cast<Qt::KeyboardModifiers>(modifiers));
            QApplication::sendEvent(popup, ev);
            delete ev;
            update();
            // Fall through: the SAME click also goes to whatever is under the
            // cursor, so a click that dismisses the menu still places the caret
            // in the editor (and clicking another title switches menus). The
            // popup is hidden by now, so target resolution skips it.
            break;
        }
    }
    // Resolve the widget under the point ONCE. (An earlier version assigned
    // `target` here and then tested `!target` for the right-click branch, so
    // inside the editor - where childAt is never null - the branch could not
    // run and right-click did nothing.)
    QWidget* hit = target ? target : m_shell->childAt(shellLocal);
    // Editor right-click opens the shell's BorlandMenu context menu. Qt's
    // native context-menu path never runs here: the shell is never mapped and
    // these events are synthesized, so no QContextMenuEvent is ever produced.
    // Raised directly, the same way the menu bar is driven. A press that landed
    // in an open popup is left alone so dropdown dismissal still works.
    if (effectiveType == QEvent::MouseButtonPress
        && static_cast<Qt::MouseButton>(button) == Qt::RightButton
        && !target
        && m_shell->isEditorArea(hit)) {
        // Ask the shell for the word under the pointer so the spell section
        // can be built (the resolver is installed by the composition root).
        m_shell->showEditorContextMenu(shellLocal, m_shell->spellWordAt(shellLocal));
        update();
        return;
    }
    target = hit ? hit : m_shell;
    // Dev aid (unset in normal runs): CRT_KATE_MOUSELOG=<file> records what a
    // forwarded press resolved to and where focus went. A click that "does
    // nothing" is almost always a hit-test disagreement, and the shell is never
    // mapped so there is no other way to see it.
    if (effectiveType == QEvent::MouseButtonPress
        || effectiveType == QEvent::MouseButtonRelease) {
        const QByteArray logPath = qgetenv("CRT_KATE_MOUSELOG");
        if (!logPath.isEmpty()) {
            if (QFile f(QString::fromLocal8Bit(logPath));
                f.open(QIODevice::Append | QIODevice::Text)) {
                // QApplication::focusWidget() is null for a window that was
                // never activated (the shell is WA_DontShowOnScreen), so report
                // the shell's own focus child - that is what keyTarget() uses.
                const QWidget* focused = m_shell->focusWidget();
                f.write(QStringLiteral("%1 shell=%2,%3 button=%4 buttons=%5 hit=%6 focus=%7\n")
                            .arg(effectiveType == QEvent::MouseButtonPress
                                     ? QStringLiteral("press")
                                     : effectiveType == QEvent::MouseButtonDblClick
                                           ? QStringLiteral("dblclick")
                                           : QStringLiteral("release"))
                            .arg(shellLocal.x()).arg(shellLocal.y())
                            .arg(button).arg(buttons)
                            .arg(hit ? (hit->objectName().isEmpty()
                                            ? QString::fromLatin1(hit->metaObject()->className())
                                            : hit->objectName())
                                     : QStringLiteral("<null>"))
                            .arg(focused ? (focused->objectName().isEmpty()
                                                ? QString::fromLatin1(focused->metaObject()->className())
                                                : focused->objectName())
                                         : QStringLiteral("<null>"))
                            .toUtf8());
            }
        }
    }
    // Convert through GLOBAL, never mapFrom(parent, pos): a popup is a top-level
    // window that merely happens to have a parent widget. QWidget::mapFrom walks
    // the parent chain subtracting each pos(), so for a status-bar dropdown
    // (parented to StatusSelectors, far from the origin) every event arrived
    // offset by the parent's position - no row was ever hit, which is why only
    // status-bar popups lost their hover highlight. Menu-bar menus are parented
    // at the origin, so the same bug was invisible there.
    const QPoint local = target->mapFromGlobal(shellGlobal);
    const QPoint global = target->mapToGlobal(local);
    auto* ev = new QMouseEvent(effectiveType,
                               QPointF(local), QPointF(global),
                               static_cast<Qt::MouseButton>(button),
                               static_cast<Qt::MouseButtons>(buttons),
                               static_cast<Qt::KeyboardModifiers>(modifiers));
    QApplication::sendEvent(target, ev);
    delete ev;
    // A press also moves keyboard focus to the widget under the cursor - the
    // synthesized click does not run Qt's automatic focus-on-click, so without
    // this, clicking from the menu into the editor left keys going to whatever
    // held focus before. A synthesized DblClick moves focus too (it IS a press
    // in the user's gesture).
    if (effectiveType == QEvent::MouseButtonPress
        || effectiveType == QEvent::MouseButtonDblClick) {
        for (QWidget* w2 = target; w2; w2 = w2->parentWidget()) {
            if (w2->focusPolicy() & Qt::ClickFocus) {
                w2->setFocus(Qt::MouseFocusReason);
                break;
            }
        }
        // Which pane did this press land in? The active-pane pivot: the shell
        // re-points minimap/status/fold to the focused pane (Task 6). A tab
        // click never reaches here (it is not a press into a pane).
        if (m_shell)
            m_shell->notePressInWidget(target);
    }
    update();   // re-render now so the click shows without waiting the 33ms tick
}

void ContentBridge::forwardKeyEvent(int type, int key, int modifiers,
                                    const QString& text)
{
    if (!m_shell)
        return;
    // An open popup owns the keyboard: its own key handler walks the list with
    // the arrows, pages with PageUp/PageDown, and commits with Return. Keys used
    // to go to keyFocusWidget() unconditionally, so with a dropdown open the
    // arrows still moved the editor's caret behind it.
    QWidget* target = keyTarget();
    if (!target)
        return;
    const auto evType = static_cast<QEvent::Type>(type);

    // Dev aid (unset in normal runs): CRT_KATE_MOUSELOG also records where each
    // keystroke went. "I cannot type in X" is either a key-target problem or a
    // widget problem, and this tells them apart.
    {
        const QByteArray logPath = qgetenv("CRT_KATE_MOUSELOG");
        if (!logPath.isEmpty()) {
            if (QFile f(QString::fromLocal8Bit(logPath));
                f.open(QIODevice::Append | QIODevice::Text)) {
                const bool owned = m_shell->keyboardIsOwned();
                const QWidget* owner = m_shell->keyboardOwner();
                const bool ownerHidden = owner && owner->isHidden();
                const bool ownerVisible = owner && owner->isVisible();
                const bool targetIsTv = qobject_cast<TvLineEdit*>(target);
                const bool targetIsVisible = target->isVisible();
                const bool targetIsHidden = target->isHidden();
                const bool targetHoldsKeyFocus = targetIsTv
                    && static_cast<const TvLineEdit*>(target)->holdsKeyFocus();
                f.write(QStringLiteral("key type=%1 target=%2 text=%3 owned=%4 owner=%5 ownerHidden=%6 ownerVisible=%7 targetTv=%8 targetVisible=%9 targetHidden=%10 holdsKeyFocus=%11\n")
                            .arg(type)
                            .arg(target->objectName().isEmpty()
                                     ? QString::fromLatin1(target->metaObject()->className())
                                     : target->objectName())
                            .arg(text)
                            .arg(owned)
                            .arg(owner ? (owner->objectName().isEmpty()
                                              ? QString::fromLatin1(owner->metaObject()->className())
                                              : owner->objectName())
                                       : QStringLiteral("<null>"))
                            .arg(ownerHidden)
                            .arg(ownerVisible)
                            .arg(targetIsTv)
                            .arg(targetIsVisible)
                            .arg(targetIsHidden)
                            .arg(targetHoldsKeyFocus)
                            .toUtf8());
            }
        }
    }
    // Alt+<letter> is the classic menu mnemonic (Turbo Vision and Kate both
    // open File on Alt+F). Qt's own implementation lives in QMenuBar and needs
    // an ACTIVE window; this shell is WA_DontShowOnScreen, so Qt's shortcut map
    // never runs and the bar never sees the key. Perform the popup here, on the
    // same path every other keystroke already takes. Xadium 2026-11-23.
    if (evType == QEvent::KeyPress
        && static_cast<Qt::KeyboardModifiers>(modifiers) == Qt::AltModifier
        && key >= Qt::Key_A && key <= Qt::Key_Z
        && !m_shell->keyboardIsOwned()) {
        if (auto* bar = qobject_cast<MenuBar*>(m_shell->menuBar())) {
            if (bar->openMenuByMnemonic(QChar(QLatin1Char('A' + (key - Qt::Key_A))))) {
                update();
                return;
            }
        }
    }
    auto* ev = new QKeyEvent(evType, static_cast<Qt::Key>(key),
                             static_cast<Qt::KeyboardModifiers>(modifiers), text);

    QApplication::sendEvent(target, ev);
    delete ev;

    // A dock or modal that owns the keyboard keeps the WHOLE keystroke. Without
    // this the event was also offered to the menu's actions and to the editor's
    // action collection, so with File > Open on screen Ctrl+S saved the
    // document, Ctrl+X cut it and Ctrl+F opened Find behind the dialog. The
    // owner's own widgets (line edits, lists) have already handled the key
    // above; nothing else may see it.
    if (m_shell->keyboardIsOwned()) {
        update();       // the field repaint must reach the CRT texture
        return;
    }

    // With no active window Qt's shortcut map never runs, so dispatch the
    // matching action directly. The menu's own actions win (Ctrl+X/C/V, F5...);
    // otherwise the editor's action collection, then the focused widget's
    // actions get their turn. That last step is what makes arrow keys,
    // Backspace and Delete work at all: KTextEditor binds them to bare-key
    // QAction shortcuts, and its key handler only types text. Modifier chords
    // carry an empty `text`, so this must not be gated on non-empty text.
    //
    // EXACTLY ONE of these may run per keystroke. Several chords are bound on
    // BOTH sides - Ctrl+V is Edit>Paste AND Kate's edit_paste - and when both
    // were allowed to fire, one Ctrl+V pasted twice: "PORT=8100" became
    // "PORT=8100PORT=8100" (Xadium 2026-11-30). Measured: the app action alone
    // pastes one copy, Kate's action alone pastes one copy, so a chord bound
    // on both must stop at the menu's own action.
    //
    // SKIPPED for a popup: while a dropdown is open the keystroke belongs to it
    // (otherwise Ctrl+A inside a menu would also reach the editor's Select All).
    if (evType == QEvent::KeyPress && !qobject_cast<QMenu*>(target)) {
        const QKeySequence seq = normalizedSequence(key, modifiers);
        const bool menuFired = dispatchShortcut(key, modifiers);
        const bool editorFired = menuFired ? false : m_shell->triggerEditorShortcut(seq);
        if (!menuFired && !editorFired)
            dispatchFocusedShortcut(target, key, modifiers);
    }
    update();
}

QWidget* ContentBridge::keyTarget() const
{
    for (QWidget* p : m_popups)
        if (p && p->isVisible())
            return p;
    return m_shell ? m_shell->keyFocusWidget() : nullptr;
}

QWidget* ContentBridge::popupAt(const QPoint& shellLocal) const
{
    if (!m_shell)
        return nullptr;
    const QPoint g = m_shell->mapToGlobal(shellLocal);
    // Collect every visible popup whose rect contains the point. A submenu can
    // overlap its parent dropdown (the recents submenu opens over the lower
    // band of the File menu), so "first match" would hand the click to the
    // PARENT and the row would never fire. Return the INNERMOST: a candidate
    // that some other candidate claims as its parent is the parent - skip it
    // and let the child (the submenu) take the point.
    QWidget* parentHit = nullptr;
    QWidget* childHit = nullptr;
    for (QWidget* p : m_popups) {
        if (!p || !p->isVisible())
            continue;
        if (!p->rect().contains(p->mapFromGlobal(g)))
            continue;
        if (!parentHit)
            parentHit = p;
        // Is p the parent of another visible candidate that also contains g?
        for (QWidget* q : m_popups) {
            if (!q || q == p || !q->isVisible())
                continue;
            if (q->parent() == p || q->parentWidget() == p) {
                if (q->rect().contains(q->mapFromGlobal(g))) {
                    childHit = q;   // the submenu over its parent wins
                    break;
                }
            }
        }
        if (childHit)
            break;
    }
    return childHit ? childHit : parentHit;
}

void ContentBridge::forwardWheelEvent(int dx, int dy, int buttons, int modifiers,
                                      double x, double y)
{
    if (!m_shell)
        return;
    const QPoint shellLocal{int(x), int(y)};
    QWidget* target = popupAt(shellLocal);
    if (!target)
        target = m_shell->childAt(shellLocal);
    if (!target)
        target = m_shell;
    const QPoint local = target->mapFrom(m_shell, shellLocal);
    const QPoint global = target->mapToGlobal(local);
    QWheelEvent ev(QPointF(local), QPointF(global), QPoint(0, 0), QPoint(dx, dy),
                   static_cast<Qt::MouseButtons>(buttons),
                   static_cast<Qt::KeyboardModifiers>(modifiers),
                   Qt::NoScrollPhase, false);
    QApplication::sendEvent(target, &ev);
    update();
}

// QShortcutMap only fires when the key's owning window is ACTIVE and a widget
// holds focus. Neither is true here: the shell is never mapped, so during a
// real keypress QApplication::activeWindow() is null and no QAction shortcut
// ever matches. Fall back to finding the action ourselves.
//
// Qt's own matcher accepts a keypad press as the same shortcut as its plain
// twin - the keypad arrow keys (NumLock OFF) still move the caret, Ctrl+Num+Left
// still does Ctrl+Left. QKeySequence equality does NOT: "Left" != "Num+Left"
// (raw 16777234 vs 553648146). Dropping KeypadModifier before comparing is
// therefore the same normalization Qt applies, and without it Kate's
// move_cursor_left (bound as plain "Left") never matched - Xadium 2026-11-30.
QKeySequence ContentBridge::normalizedSequence(int key, int modifiers)
{
    return normalizeKeySequence(key, modifiers);
}

bool ContentBridge::dispatchShortcut(int key, int modifiers)
{
    if (!m_shell)
        return false;
    MenuBar* mb = qobject_cast<MenuBar*>(m_shell->menuBar());
    if (!mb)
        return false;
    const QKeySequence seq = normalizedSequence(key, modifiers);
    for (QAction* a : mb->findChildren<QAction*>()) {
        if (!a || a->shortcut().isEmpty() || !a->isEnabled())
            continue;
        if (a->shortcut() == seq) {
            a->trigger();
            update();
            return true;
        }
    }
    return false;
}

// Qt resolves a key to an action by walking the widget hierarchy from the focus
// widget upward, and only while the window is ACTIVE. The shell never is, so
// this is the same walk done by hand. Widget-level actions (addAction()) and
// actions owned by a child object (KTextEditor keeps its set in a
// KActionCollection, a child of the view) both count.
bool ContentBridge::dispatchFocusedShortcut(QWidget* target, int key, int modifiers)
{
    if (!target || !m_shell)
        return false;
    const QKeySequence seq = normalizedSequence(key, modifiers);
    // Stop BELOW the shell: its actions belong to the menu, which
    // dispatchShortcut() has already had its say on, and scanning the whole
    // window here would also reach the other tabs' views.
    for (QWidget* w = target; w && w != m_shell; w = w->parentWidget()) {
        QList<QAction*> candidates = w->actions();
        candidates += w->findChildren<QAction*>();
        for (QAction* a : std::as_const(candidates)) {
            if (!a || !a->isEnabled())
                continue;
            if (a->shortcuts().contains(seq)) {
                a->trigger();
                return true;
            }
        }
    }
    return false;
}

void ContentBridge::setSourceItem(QQuickItem* item)
{
    if (m_sourceItem == item)
        return;
    m_sourceItem = item;
    emit sourceItemChanged();
}

QImage BridgeImageProvider::requestImage(const QString& id, QSize* size,
                                         const QSize& requestedSize)
{
    QImage img = m_bridge ? m_bridge->frame() : QImage();
    if (size)
        *size = img.size();
    if (requestedSize.isValid() && !img.isNull())
        img = img.scaled(requestedSize, Qt::IgnoreAspectRatio);
    return img;
}