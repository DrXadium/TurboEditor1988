// SPDX-License-Identifier: GPL-3.0-or-later
// TurboEditor1988 entry: Borland ShellWindow rendered offscreen by ContentBridge
// into the QML CRT scene (EffectChain), which is the visible window —
// CRT effects cover the entire display per the design spec.
#include <QApplication>
#include <QIcon>
#include <QMessageBox>
#include <QMenu>
#include <QMenuBar>
#include <QAction>
#include <QKeySequence>
#include <QEvent>
#include <QKeyEvent>
#include <QInputDialog>
#include <QLineEdit>
#include <QDir>
#include <QFileInfo>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QQuickItem>
#include <QtQuick/qquickitemgrabresult.h>
#include <QTimer>
#include <QProcess>
#include <QUrl>
#include <QPointer>
#include <QFile>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QClipboard>
#include <KTextEditor/View>
#include <memory>
#include <functional>
#include "src/shell/ShellWindow.h"
#include "src/AppIdentity.h"
#include "src/shell/TabStrip.h"
#include "src/shell/TabListMenu.h"
#include "src/shell/MenuBar.h"
#include "src/shell/RightScrollBar.h"
#include "src/shell/Minimap.h"
#include "src/shell/BottomBand.h"
#include "src/shell/EditorPane.h"
#include "src/shell/FKeyStatusBar.h"
#include "src/shell/TvFileDock.h"
#include "src/shell/RecentFilesStore.h"
#include <QStandardPaths>
#include "src/shell/BorlandMenu.h"
#include "src/bridge/ContentBridge.h"
#include "src/editor/EditorTabManager.h"
#include "src/editor/ActiveDir.h"
#include "src/editor/SaveAsFlow.h"
#include "src/editor/StatusSelectors.h"
#include "src/settings/CrtSettings.h"
#include "src/settings/SettingsDialog.h"
#include "src/shell/AboutModal.h"
#include "src/shell/QuitConfirmModal.h"
#include "src/update/UpdateChecker.h"
#include "src/update/UpdateRunner.h"
#include "src/shell/ColorPickerModal.h"
#include "src/editor/SwatchApply.h"
#include "src/shell/HexColorScan.h"
#include "src/editor/FindReplaceDialog.h"
#include "src/editor/GoToLineDialog.h"
#include "src/editor/ReloadDialog.h"
#include "src/shell/TvModal.h"
#include <QPushButton>
#include "src/session/SessionManager.h"
#include "src/autosave/AutosaveService.h"
#include "src/launch/LaunchArgs.h"
#include "src/launch/SingleInstance.h"
#include "src/session/SessionCollect.h"
#include <ktexteditor/view.h>
#include <ktexteditor/document.h>
#include <sonnet/speller.h>
#include <cstdio>
#include <unistd.h>          // _exit(): the hand-off must skip aboutToQuit

int main(int argc, char** argv)
{
    QApplication app(argc, argv);

    // User-facing identity. The on-disk identity is deliberately different
    // (AppIdentity::storageDirName) so saved sessions/settings are not orphaned
    // by the rename - see SessionManager and CrtSettings.
    app.setApplicationName(AppIdentity::displayName());
    app.setApplicationDisplayName(AppIdentity::displayName());
    // Window/taskbar icon: the same 256x256 PNG the .desktop file installs,
    // embedded by CMake so a raw ./build/turbo-kate run wears it too.
    app.setWindowIcon(QIcon(QStringLiteral(":/packaging/turbo-kate.png")));

    // Default-app file opening (2026-11-27): a file manager hands the file over on
    // the command line. Parsed BEFORE any UI is built, because a launch that only
    // delivers files to the instance already running must not pay for a second
    // shell - and must never touch the session on its way out.
    const QStringList launchTokens = LaunchArgs::fileTokens(app.arguments().mid(1));
    SingleInstance instance;
    if (!launchTokens.isEmpty()
        && instance.sendToRunningInstance(QDir::currentPath(), launchTokens)) {
        // The running instance took the files. Exit WITHOUT a session save:
        // aboutToQuit would write this process's empty tab set over the real
        // session, so the next launch would restore nothing. _exit() skips
        // destructors and every quit handler deliberately.
        ::fflush(nullptr);
        ::_exit(0);
    }
    // Nothing was listening (or there was nothing to hand over): become the
    // instance that receives. listen() returns true only when THIS process now
    // owns the socket - i.e. it is the primary. A false return means another
    // instance already owns it (a stray window) or the socket could not be
    // created; in either case this process is NOT the session owner and must
    // never write the store (Defect C: a stray window's autosave clobbering the
    // primary's real tab set). The editor still works either way - a non-owner
    // is a read-only viewer of the restored set.
    const bool isSessionOwner = instance.listen();

    // A hand-off can arrive while the QML scene is still loading (engine.load
    // runs nested event loops). Dropping it would lose a double-click, so
    // requests queue here until applyRequested is installed further down.
    QVector<QUrl> pendingOpenFiles;
    std::function<void(const QVector<QUrl>&)> applyRequested;   // set when ready
    QObject::connect(&instance, &SingleInstance::openRequested, &app,
                     [&pendingOpenFiles, &applyRequested](const QStringList& tokens,
                                                          const QString& senderCwd) {
                         const QVector<QUrl> urls =
                             LaunchArgs::resolveFiles(tokens, senderCwd);
                         if (applyRequested)
                             applyRequested(urls);
                         else
                             pendingOpenFiles += urls;
                     });

    // The Borland chrome, rendered offscreen (never mapped to a real window).
    ShellWindow shell;
    shell.resize(1280, 800);
    // Dev aid (unset in normal runs): CRT_KATE_SIZE=<W>x<H> overrides the
    // window size, so paired captures can verify layout at two sizes (Task 5).
    // Parsed here but applied AFTER engine.load(): the QML Window drives the
    // shell size via ContentBridge::resizeShell, so resizing the widget alone
    // would be overwritten the moment QML syncs.
    int forcedW = 0, forcedH = 0;
    if (const QByteArray sz = qgetenv("CRT_KATE_SIZE"); !sz.isEmpty()) {
        const auto parts = QString::fromUtf8(sz).split(QLatin1Char('x'));
        if (parts.size() == 2) {
            bool okw = false, okh = false;
            const int w = parts.at(0).toInt(&okw);
            const int h = parts.at(1).toInt(&okh);
            if (okw && okh && w > 0 && h > 0) {
                forcedW = w;
                forcedH = h;
            }
        }
    }

    // Composition root: host the KTextEditor tab container below the TabStrip,
    // sync the TabStrip to the documents, and install zoom/tools actions.
    EditorTabManager tabs;
    shell.setEditorWidget(tabs.containerWidget());
    tabs.installActions(&shell);
    // External-change prompts (2026-11-20) are house modals over the shell, so
    // they composite inside the CRT pass like Find and the file dock.
    tabs.setDialogAnchor(&shell);
    // Block commands on the right-click menu (2026-11-20). They go on the
    // shell's BorlandMenu, not Kate's: the shell is never mapped and the bridge
    // synthesizes the press, so View::contextMenuAboutToShow never fires and
    // Kate never builds a menu at all.
    shell.setBlockMenuActions(tabs.contextBlockAction(QStringLiteral("actionCtxCollapseBlock")),
                              tabs.contextBlockAction(QStringLiteral("actionCtxExpandBlock")),
                              tabs.contextBlockAction(QStringLiteral("actionCtxHighlightBlock")),
                              [&tabs] { tabs.refreshBlockMenuState(); });
    // Editor key commands (arrows, Backspace, Delete, PageUp/PageDown...) are
    // QActions in KTextEditor's action collection, which is NOT parented into
    // the widget tree and so is unreachable from the bridge's widget walk.
    // Hand the bridge a way in (crt-shell does not link KTextEditor).
    shell.setEditorShortcutHandler([&tabs](const QKeySequence& seq) {
        return tabs.triggerActiveViewShortcut(seq);
    });
    // Spell section (GUI pass, Task 3). crt-shell never links KTextEditor, so
    // the two document-touching jobs live HERE, in the composition root:
    //   1. resolve the word under a right-click (for the bold headline);
    //   2. perform the replace / ignore the popout asks for.
    //
    // Resolve: map the shell-local click into the view's text position, then
    // grow left/right over letters/apostrophes - the same run Kate's own
    // spellchecker marks.
    shell.setSpellWordResolver([&tabs, &shell](const QPoint& shellLocal) -> SpellWord {
        KTextEditor::View* v = tabs.activeView();
        KTextEditor::Document* d = v ? v->document() : nullptr;
        if (!v || !d)
            return SpellWord();
        const QPoint inView = v->mapFromGlobal(shell.mapToGlobal(shellLocal));
        const KTextEditor::Cursor cur = v->coordinatesToCursor(inView);
        if (!cur.isValid())
            return SpellWord();
        const QString line = d->line(cur.line());
        auto isWordChar = [](QChar c) {
            return c.isLetterOrNumber() || c == QLatin1Char('\'');
        };
        int start = cur.column();
        int end = cur.column();
        while (start > 0 && isWordChar(line.at(start - 1)))
            --start;
        while (end < line.size() && isWordChar(line.at(end)))
            ++end;
        if (start >= end)
            return SpellWord();
        return SpellWord{ line.mid(start, end - start), cur.line(), start, end };
    });
    // A picked suggestion replaces the right-clicked range.
    QObject::connect(&shell, &ShellWindow::spellReplacementRequested, &shell,
                     [&tabs](int line, int startCol, int endCol,
                             const QString& repl) {
                         if (KTextEditor::Document* d = tabs.activeDocument())
                             d->replaceText(KTextEditor::Range(line, startCol,
                                                               line, endCol),
                                            repl);
                     });
    // "Ignore word": Sonnet's own session-only ignore - the word is accepted
    // for THIS run without being written to the user's personal dictionary, so
    // a typo the user waved off does not silently become "correct" later.
    QObject::connect(&shell, &ShellWindow::spellIgnoreRequested, &shell,
                     [](int, int, const QString& word) {
                         Sonnet::Speller sp;
                         sp.addToSession(word);
                     });
    // Bind the painted right/bottom scrollbars to the CURRENT view's real
    // scrollbars. The original bug: the document scrollbar was identified by
    // scanning children for the first vertical one, which latched an empty
    // placeholder (painted bar 0..0 while the view was 0..366). crt-shell does
    // not link KTextEditor, so the view lookup lives here.
    //
    // TWO triggers are needed, not one:
    //  - at construction an empty document has no scroll range and the view
    //    has no real KateScrollBar child yet, so the bind must re-run when the
    //    document's text arrives;
    //  - a tab change swaps which view is current.
    QMetaObject::Connection docTextConn;
    auto wireScrollbars = [&shell, &tabs, &docTextConn]() {
        KTextEditor::View* v = tabs.activeView();
        if (!v) {
            shell.wireScrollbars(nullptr, nullptr);
            return;
        }
        shell.wireScrollbars(v->verticalScrollBar(), v->horizontalScrollBar(),
                             static_cast<QWidget*>(v));
        // Split view (Task 6): pane 1's chrome mirrors ITS OWN view (the
        // secondary view of the split doc), independent of pane 0's active view.
        if (tabs.splitOpen()) {
            if (KTextEditor::View* v1 = tabs.viewForPane(1))
                shell.wirePaneScrollbars(1, v1->verticalScrollBar(),
                                         v1->horizontalScrollBar());
        }
        // Re-bind once the active document grows: that is when the view's real
        // scroll range appears. Reconnecting is idempotent, and wireScrollbars
        // is a no-op when the same scrollbar is already bound.
        if (KTextEditor::Document* d = v->document()) {
            QObject::disconnect(docTextConn);
            docTextConn = QObject::connect(
                d, &KTextEditor::Document::textChanged, &shell,
                [&shell, &tabs]() {
                    if (KTextEditor::View* vv = tabs.activeView())
                        shell.wireScrollbars(vv->verticalScrollBar(),
                                             vv->horizontalScrollBar(),
                                             static_cast<QWidget*>(vv));
                    if (tabs.splitOpen()) {
                        if (KTextEditor::View* v1 = tabs.viewForPane(1))
                            shell.wirePaneScrollbars(1, v1->verticalScrollBar(),
                                                     v1->horizontalScrollBar());
                    }
                });
        }
    };
    wireScrollbars();
    QTimer::singleShot(0, &shell, wireScrollbars);

    // Minimap (2026-11-21): a Kate-style scrollbar minimap beside the editor.
    // The widget is a dumb view - crt-shell does not link KTextEditor - so the
    // composition root feeds it the active document's lines and visible range,
    // and routes its clicks back into the view. Everything is re-pointed when
    // the active view changes: the same "frozen on the first view" bug class
    // the painted scrollbars and the L:C band had.
    QList<QMetaObject::Connection> minimapConns;
    QTimer minimapDebounce;   // Kate also coalesces minimap repaints
    minimapDebounce.setSingleShot(true);
    minimapDebounce.setInterval(300);

    // The view's real vertical bar: verticalScrollBar() can be an empty
    // wrapper in this build while the KateScrollBar child carries the range
    // (handoff trap 7). Same pick rule as wireScrollbars() above.
    auto docVerticalBar = [](KTextEditor::View* v) -> QScrollBar* {
        if (!v)
            return nullptr;
        QScrollBar* accessor = v->verticalScrollBar();
        if (accessor && accessor->maximum() > accessor->minimum())
            return accessor;
        for (QScrollBar* b : v->findChildren<QScrollBar*>())
            if (b->orientation() == Qt::Vertical && b->maximum() > b->minimum())
                return b;
        return accessor;
    };


    // Lines are fed only when the document actually changes (the 300 ms
    // textChanged debounce calls this); the viewport is re-read on every call
    // so the 33 ms sync can follow scrolling without copying the document.
    auto feedMinimapLines = [&shell, &tabs]() {
        Minimap* mini = shell.minimap();
        if (!mini || mini->isHidden())
            return;
        KTextEditor::View* v = tabs.activeView();
        if (!v || !v->document()) {
            mini->setLines(QStringList());
            return;
        }
        KTextEditor::Document* d = v->document();
        QStringList preview;
        const int lineCount = d->lines();
        preview.reserve(lineCount);
        // Red marks (2026-12-01, Xadium: "Minimap should also highlight where
        // find results are located in red text"). The dialog is a dumb-view
        // host too, so the remembered search is repeated here against the
        // document text and its hit LINES are handed over; the widget only
        // paints them. Cleared whenever there is nothing to search for.
        QSet<int> hits;
        const QString pattern = FindReplaceDialog::lastPattern();
        if (!pattern.isEmpty()) {
            const QString text = d->text();
            const FindReplace::Options opts = FindReplaceDialog::lastOptions();
            if (FindReplace::isValid(pattern, opts))
                for (const FindReplace::Hit& hit : FindReplace::findAll(text, pattern, opts))
                    hits.insert(FindReplace::cursorAt(text, hit.offset).line());
        }
        mini->setFindResultLines(hits);
        for (int i = 0; i < lineCount; ++i)
            preview << d->line(i);
        mini->setLines(preview);
    };

    auto refreshMinimap = [&shell, &tabs, &docVerticalBar, &feedMinimapLines]() {
        Minimap* mini = shell.minimap();
        // isHidden(), not isVisible(): the shell is rendered offscreen and is
        // never mapped, so every child reports isVisible() == false even while
        // it paints. isHidden() is the explicit "Show Minimap" switch.
        if (!mini || mini->isHidden())
            return;   // the preview costs a full document copy - stay idle
        KTextEditor::View* v = tabs.activeView();
        if (!v || !v->document()) {
            mini->setLines(QStringList());
            mini->setViewport(0, 0);
            return;
        }
        // Lines only when the document changed (the 33 ms sync must not copy
        // the whole document every frame).
        KTextEditor::Document* d = v->document();
        if (mini->lines().size() != d->lines())
            feedMinimapLines();
        // Viewport: FIRST line from firstDisplayedLine() (it tracks the view's
        // real scroll), visible COUNT from the bar's pageStep (a measured probe
        // showed lastDisplayedLine() returns the last WRITTEN line - it made
        // the thumb ~2.4x too tall - and the KateScrollBar's value() is FROZEN
        // at 0 while the view scrolls, so feeding first from the bar pinned the
        // highlight to the top no matter where the document was). Hybrid: the
        // view knows the position, the bar knows the page size.
        QScrollBar* bar = docVerticalBar(v);
        const int total = d->lines();
        const int first = qBound(0, v->firstDisplayedLine(), qMax(0, total - 1));
        const int page = (bar && bar->pageStep() > 0) ? bar->pageStep()
                                                      : qMax(1, v->visibleLines());
        const int visible = qBound(1, page, total - first);
        mini->setViewport(first, visible);
    };
    auto repointMinimap = [&shell, &tabs, &refreshMinimap, &minimapConns, &minimapDebounce]() {
        for (const QMetaObject::Connection& c : minimapConns)
            QObject::disconnect(c);
        minimapConns.clear();
        Minimap* mini = shell.minimap();
        if (!mini)
            return;
        KTextEditor::View* v = tabs.activeView();
        if (v && v->document())
            minimapConns << QObject::connect(
                v->document(), &KTextEditor::Document::textChanged, mini,
                [&minimapDebounce]() { minimapDebounce.start(); });
        if (v) {
            // The preview's thumb follows the scroll position. Watch every
            // vertical bar on the view: the accessor may be the empty wrapper.
            QList<QScrollBar*> bars = v->findChildren<QScrollBar*>();
            if (QScrollBar* accessor = v->verticalScrollBar())
                bars << accessor;
            for (QScrollBar* b : bars)
                if (b->orientation() == Qt::Vertical)
                    minimapConns << QObject::connect(
                        b, &QScrollBar::valueChanged, mini,
                        [&refreshMinimap](int) { refreshMinimap(); });
        }
        refreshMinimap();
    };
    QObject::connect(&minimapDebounce, &QTimer::timeout, &shell,
                     [&feedMinimapLines, &refreshMinimap] {
                         feedMinimapLines();   // text changed: re-read the document
                         refreshMinimap();
                     });
    QObject::connect(&tabs, &EditorTabManager::activeViewChanged, &shell,
                     [&repointMinimap](KTextEditor::View*) { repointMinimap(); });
    // The active-pane pivot (Task 6): a press inside a pane re-points
    // activeView() to that pane's view, which re-points the minimap/status/fold
    // through activeViewChanged above. Without this link a click in pane 1
    // would move focus but leave the minimap on pane 0's document.
    QObject::connect(&shell, &ShellWindow::activePaneChanged, &tabs,
                     [&tabs](int pane) { tabs.setActivePane(pane); });
    // The split-view wiring (2026-11-21 fix): EditorTabManager opens/closes its
    // secondary view and emits splitChanged, but nothing told the SHELL to show
    // pane 1 - so both menu actions looked like no-ops. On open, install the
    // secondary stack into pane 1 with the split doc's name; on close, collapse.
    QObject::connect(&tabs, &EditorTabManager::splitChanged, &shell,
                     [&shell, &tabs](bool open) {
                         if (open) {
                             KTextEditor::Document* d = tabs.documentForPane(1);
                             QString name = QStringLiteral("untitled");
                             if (d) {
                                 const QString f = d->url().toLocalFile();
                                 name = f.isEmpty() ? d->documentName()
                                                    : QFileInfo(f).fileName();
                                 if (name.isEmpty())
                                     name = QStringLiteral("untitled");
                             }
                             shell.setSplitEditorWidget(tabs.secondaryContainerWidget(), name);
                         } else {
                             shell.clearSplitEditorWidget();
                         }
                     });
    // The pane-1 \u25a0 box tears pane 1 down inside the SHELL; the manager must
    // hear about it, or its split state outlives pane 1 (m_activePane == 1 on a
    // destroyed secondary view -> activeView() null -> every statistic on the
    // status line blank). Xadium 2026-11-23 finding #4.
    QObject::connect(&shell, &ShellWindow::splitCleared, &tabs,
                     [&tabs]() { tabs.closeSplit(); });
    // Colour swatches (2026-11-23): clicking the box after a #rrggbb opens the
    // house "Color" modal seeded with that colour. OK rewrites EXACTLY that
    // token, in one undoable edit; Cancel (or a no-op pick) touches nothing.
    // The modal is a child of the shell, so it composites into the CRT texture
    // and claims the keyboard while it is up - never a window of its own.
    QObject::connect(&tabs, &EditorTabManager::swatchClicked, &shell,
                     [&shell](KTextEditor::View* view, const HexColorToken& token,
                              int line, const QRect&) {
                         if (!view || !view->document())
                             return;
                         QPointer<KTextEditor::View> guard(view);

                         ColorPickerModal modal;
                         modal.setInitialColor(token.color);
                         if (TvModal::exec(&shell, &modal) != int(TvModal::Accept))
                             return;
                         if (!guard)
                             return;
                         applySwatchColor(guard->document(), line, token, modal.pickedColor());
                     });
    QObject::connect(&tabs, &EditorTabManager::tabsChanged, &shell,
                     [&repointMinimap](const QStringList&, int) { repointMinimap(); });
    repointMinimap();

    // Minimap -> editor: the end rows page, the preview jumps to the clicked
    // line, the wheel scrolls. Clicks land on source lines, never on pixels.
    if (Minimap* mini = shell.minimap()) {
        QObject::connect(mini, &Minimap::pageRequested, &shell,
                         [&tabs, &docVerticalBar](int pages) {
                             if (QScrollBar* bar = docVerticalBar(tabs.activeView()))
                                 bar->triggerAction(pages < 0
                                                        ? QAbstractSlider::SliderPageStepSub
                                                        : QAbstractSlider::SliderPageStepAdd);
                         });
        QObject::connect(mini, &Minimap::lineActivated, &shell, [&tabs](int line) {
            if (KTextEditor::View* v = tabs.activeView()) {
                const KTextEditor::Cursor c(qMax(0, line), 0);
                v->setCursorPosition(c);
                v->setScrollPosition(c);
            }
        });
        QObject::connect(mini, &Minimap::scrollLinesRequested, &shell,
                         [&tabs, &refreshMinimap](int lines) {
                             // Scroll the VIEW, not the scrollbar widget. A
                             // measured trace showed bar->setValue() is a no-op
                             // at the document end (value already at maximum)
                             // and does not move the view when Kate owns the
                             // scroll - so the wheel felt dead over the strip.
                             // setScrollPosition() is the same reliable path
                             // lineActivated() already uses.
                             KTextEditor::View* v = tabs.activeView();
                             if (!v)
                                 return;
                             const int cur = v->cursorPosition().line();
                             const int target = qBound(0, cur + lines, v->document()->lines() - 1);
                             v->setCursorPosition(KTextEditor::Cursor(target, 0));
                             v->setScrollPosition(KTextEditor::Cursor(target, 0));
                             refreshMinimap();
                         });
    }
    QObject::connect(&tabs, &EditorTabManager::tabsChanged, &shell,
                     [&shell](const QStringList& titles, int active) {
                         if (TabStrip* strip = shell.tabStrip())
                             strip->setTabs(titles, active);
                         // The document's top border row (╔ ═ name ═ ╗) names
                         // the ACTIVE document, so it tracks the same signal
                         // the tab row does.
                         shell.setEditorTitle(titles.value(active));
                     });
    QObject::connect(shell.tabStrip(), &TabStrip::tabActivated, &tabs,
                     &EditorTabManager::setActiveIndex);
    // Task 21 (mock): the tab row's other controls act on the documents behind
    // it - + opens one, the chip's green square closes that tab, and ▼ lists
    // every open tab in the same dropdown style as the menu bar.
    if (TabStrip* strip = shell.tabStrip()) {
        QObject::connect(strip, &TabStrip::newTabRequested, &tabs,
                         &EditorTabManager::newDocument);
        QObject::connect(strip, &TabStrip::tabClosed, &tabs, &EditorTabManager::closeTab);
        QObject::connect(strip, &TabStrip::tabListRequested, &shell,
                         [&shell, &tabs]() {
            TabStrip* s = shell.tabStrip();
            if (!s)
                return;
            // The tab row publishes titles only, so the full paths for the
            // status-bar hint come from the manager - index-aligned with the
            // titles it emitted through tabsChanged.
            QStringList paths;
            for (KTextEditor::Document* d : tabs.documents())
                paths << (d ? d->url().toLocalFile() : QString());
            QMenu* menu = TabListMenu::build(s, s->titles(), s->activeIndex(), paths);
            const QRect cell = s->tabListRect();
            // popup(), never exec(): the shell is never mapped (WA_DontShowOnScreen),
            // so exec()'s nested event loop blocks the GUI thread forever - the
            // reported "clicking ▼ breaks the layout" was a frozen shell. The
            // bridge composites the popup and drives it with synthesized events,
            // exactly like the menu bar's dropdowns.
            QObject::connect(menu, &QMenu::triggered, &tabs, [&tabs](QAction* a) {
                const int idx = a ? a->data().toInt() : -1;
                if (idx >= 0)
                    tabs.setActiveIndex(idx);
            });
            QObject::connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
            // Drop it from the ▼ cell, below the row - and keep the whole list
            // INSIDE the window. Anchoring the left edge at the cell pushed a
            // 163 px menu off the right edge of a 1280 px window (only 8 px of
            // it could ever be composited), which is why the dropdown looked
            // like it never opened. Right-align to the cell, then clamp.
            const QRect shellRect(shell.mapToGlobal(QPoint(0, 0)), shell.size());
            const QRect cellGlobal(s->mapToGlobal(cell.topLeft()), cell.size());
            menu->popup(TabListMenu::anchoredPos(cellGlobal, menu->sizeHint(), shellRect));
        });
    }
    // The active tab change swaps which KTextEditor::View is current, so the
    // painted scrollbars must re-bind to that view's scrollbars. Without this
    // the right/bottom bars kept pointing at the first tab's scrollbars after
    // a tab switch.
    QObject::connect(&tabs, &EditorTabManager::tabsChanged, &shell,
                     [wireScrollbars](const QStringList&, int) { wireScrollbars(); });
    // Bottom band cursor position "L:C" (spec 6): each pane shows ITS OWN
    // view's cursor, 1-based (Xadium 2026-11-23). The old single connection
    // pointed pane 0's band at the ACTIVE view: with a split open, pane 0
    // echoed pane 1's caret while pane 1's band never moved off 1:1 - the
    // created pane had no position readout at all.
    {
        auto paneBand = [&shell](int pane) -> BottomBand* {
            EditorPane* p = shell.paneWidget(pane);
            return p ? p->bottomBand() : nullptr;
        };
        // Seed both bands whenever the active view/split changes: the manager's
        // signals fire on tab switches and split open/close, and the per-pane
        // feed only reports a caret once it MOVES.
        auto seedBands = [&tabs, paneBand]() {
            for (int i = 0; i < 2; ++i) {
                BottomBand* b = paneBand(i);
                KTextEditor::View* v = tabs.viewForPane(i);
                if (!b || !v)
                    continue;
                const KTextEditor::Cursor c = v->cursorPosition();
                b->setCursorPos(c.line() + 1, c.column() + 1);
            }
        };
        QObject::connect(&tabs, &EditorTabManager::paneCursorPositionChanged,
                         &shell, [paneBand](int pane, int line, int column) {
                             if (BottomBand* b = paneBand(pane))
                                 b->setCursorPos(line + 1, column + 1);
                         });
        QObject::connect(&tabs, &EditorTabManager::activeViewChanged, &shell,
                         [seedBands](KTextEditor::View*) { seedBands(); });
        seedBands();
    }
    // Status-line selectors (spec 2026-11-14): the four F-row indicators -
    // spell language, encoding, doc type, INS/OVR. Hosted on the right of the
    // FKeyStatusBar. Re-pointed at the active view/document on every tab
    // change (activeViewChanged) so none of them freeze on the first view (the
    // L:C band bug class).
    {
        auto* selectors = new StatusSelectors(&shell);
        static Sonnet::Speller speller;   // owns the dictionary list + current lang
        selectors->setSpeller(&speller);
        // The spell popout must speak the SAME dictionary as the status tag,
        // so a word is never correct in one place and misspelled in another.
        shell.setSpellLanguage(speller.language());
        // Point the indicators at the active view/document now and on change.
        auto repoint = [selectors](KTextEditor::View* v) {
            selectors->setView(v);
            selectors->setDocument(v ? v->document() : nullptr);
            if (v && v->viewMode() == KTextEditor::View::NormalModeOverwrite)
                selectors->setOverwrite(true);
            else
                selectors->setOverwrite(false);
        };
        if (KTextEditor::View* v0 = tabs.activeView())
            repoint(v0);
        // Add to the bar AFTER the first repoint: setStatusSelectors lays the
        // widget out at its sizeHint, which depends on the doc's labels. Adding
        // it first (with a null doc) made the bar reserve the tiny placeholder
        // width and never re-measure once the real text arrived.
        if (FKeyStatusBar* fkeys = shell.fkeyStatusBar())
            fkeys->setStatusSelectors(selectors);
        QObject::connect(&tabs, &EditorTabManager::activeViewChanged,
                         selectors, repoint);
        // INS/OVR click toggles the view's overwrite mode (via Kate's Insert
        // action, which the bridge already dispatches - KTextEditor::View has
        // isOverwriteMode() but no setter; the toggle is Kate's Insert action).
        QObject::connect(selectors, &StatusSelectors::overwriteToggled, &tabs,
                         [&tabs](bool) {
                             // Fire Kate's Insert toggle (shortcut Qt::Key_Insert),
                             // which flips isOverwriteMode() on the active view.
                             tabs.triggerActiveViewShortcut(
                                 QKeySequence(Qt::Key_Insert));
                         });
    }
    // Status-line counts (2026-11-19): the left line shows whole-document word
    // and character counts in place of the retired F-key reminder. Counts come
    // from the SAME document text the user sees, so a 16-character file reads
    // 16; the bar only formats them (FKeyStatusBar::wordCount is the one rule).
    {
        FKeyStatusBar* bar = shell.fkeyStatusBar();
        auto refreshCounts = [&tabs, bar]() {
            if (!bar)
                return;
            KTextEditor::View* v = tabs.activeView();
            KTextEditor::Document* d = v ? v->document() : nullptr;
            if (!d) {
                bar->setCounts(0, 0);
                return;
            }
            const QString text = d->text();
            bar->setCounts(FKeyStatusBar::wordCount(text), text.size());
        };
        // Re-scanning a whole document on every keystroke would stutter on a
        // large file, so edits coalesce through a short single-shot timer.
        // Tab switches bypass it: a stale count on the newly active tab would
        // read as the old tab's numbers (the L:C band bug class).
        auto* debounce = new QTimer(&shell);
        debounce->setSingleShot(true);
        debounce->setInterval(120);
        QObject::connect(debounce, &QTimer::timeout, &shell, refreshCounts);
        // The active DOCUMENT changes with the active view; re-bind its
        // textChanged each time so the count follows the tab you are in.
        auto activeDocConn = std::make_shared<QMetaObject::Connection>();
        auto bindActiveDoc = [&tabs, debounce, activeDocConn]() {
            QObject::disconnect(*activeDocConn);
            KTextEditor::View* v = tabs.activeView();
            KTextEditor::Document* d = v ? v->document() : nullptr;
            if (!d)
                return;
            *activeDocConn = QObject::connect(
                d, &KTextEditor::Document::textChanged, debounce,
                [debounce]() { debounce->start(); });
        };
        QObject::connect(&tabs, &EditorTabManager::activeViewChanged, &shell,
                         [refreshCounts, bindActiveDoc, debounce](
                             KTextEditor::View*) {
                             bindActiveDoc();
                             debounce->stop();   // drop the old tab's pending tick
                             refreshCounts();
                         });
        bindActiveDoc();
        refreshCounts();
    }
    // Seed the strip with the initial tab (created by the manager ctor).
    if (TabStrip* strip0 = shell.tabStrip()) {
        strip0->setTabs(QStringList() << QStringLiteral("untitled"), 0);
        shell.setEditorTitle(QStringLiteral("untitled"));
    }

    // Named sessions (Task 7): snapshot open files + cursor on quit, restore
    // the last session at startup (no-op on a fresh install: nothing saved yet).
    SessionManager sessions;
    // Ownership gate (Defect C): a stray instance (listen() failed because a
    // primary already owns the socket) is read-only and must never write the
    // store. The primary (or a lone instance) writes as before.
    sessions.setSessionOwner(isSessionOwner);
    // Collects the current tab set for persistence - shared by the quit
    // snapshot AND the Session > Save menu so both record identical state.
    // Delegates to the tested pure function so the production path and
    // tst_collectentries share one implementation (incl. untitled buffers).
    auto collectEntries = [&tabs]() {
        return collectSessionEntries(
            tabs.viewCount(), tabs.activeIndex(),
            [&tabs](int i) { return tabs.viewFileUrl(i); },
            [&tabs](int i) { return tabs.viewText(i); },
            [&tabs](int i) { return tabs.viewCursorPosition(i); });
    };
    // NOTE: the entry set is now pushed to SessionManager via
    // sessions.setEntryProvider(collectSessionEntries) (see the "Session LIVE
    // source" block below) -- consulted at each write, so there is no
    // quit-time refresh handler here and nothing races the saver's order.
    // Opens a restored entry set (files, active tab, cursor) - shared by the
    // launch-time restore AND the Session > Restore Last menu.
    auto restoreEntries = [&tabs](const QVector<SessionManager::Entry>& entries) {
        if (entries.isEmpty())
            return;
        // Restore the mixed file+untitled set IN ENTRY ORDER so the restored
        // strip matches what was saved (file, untitled, file stays that order).
        // replaceWithFiles cannot interleave, so drive it entry by entry: a file
        // opens via openFile, an untitled buffer via restoreUntitled. The
        // manager starts with one pristine placeholder tab; openFile and
        // restoreUntitled both APPEND, so drop that placeholder first (only when
        // it is still pristine) so entry index i maps to tab index i.
        const int activeEntry = [&entries]() {
            for (int i = 0; i < entries.size(); ++i)
                if (entries[i].activeIndex >= 0 && entries[i].activeIndex < entries.size())
                    return entries[i].activeIndex;
            return 0;
        }();

        // Open every entry in saved order. The manager starts with one pristine
        // placeholder tab (empty url, empty text, not modified), so entries land
        // at indices 1..n behind it. Both openFile and restoreUntitled APPEND,
        // preserving order. Then drop the placeholder: by now it is NOT the last
        // tab, so closeTab(0) removes it for good instead of respawning a fresh
        // one (closeTab only calls newDocument() when the LAST tab goes).
        const bool hadPlaceholder = [&tabs]() {
            if (tabs.viewCount() != 1)
                return false;
            KTextEditor::Document* first = tabs.activeDocument();
            return first && first->url().isEmpty() && first->text().isEmpty()
                   && !first->isModified();
        }();

        for (const auto& e : entries) {
            if (e.fileUrl.isEmpty())
                tabs.restoreUntitled(e.bufferText);
            else
                tabs.openFile(e.fileUrl);
        }

        // Drop the pristine placeholder now that real tabs exist behind it, so
        // entry index i maps to tab index i.
        if (hadPlaceholder && tabs.viewCount() > 1
            && tabs.viewFileUrl(0).isEmpty() && tabs.viewText(0).isEmpty())
            tabs.closeTab(0);

        // Land on the saved active tab and cursor.
        const int want = qBound(0, activeEntry, int(entries.size()) - 1);
        if (want < tabs.viewCount())
            tabs.setActiveIndex(want);
        const auto& wantEntry = entries[qBound(0, activeEntry, int(entries.size()) - 1)];
        if (KTextEditor::View* v = tabs.activeView())
            v->setCursorPosition(
                KTextEditor::Cursor(wantEntry.line, wantEntry.column));
    };
    if (!sessions.lastSession().isEmpty() && sessions.restoreSession(sessions.lastSession()))
        restoreEntries(sessions.entries());

    // Default-app file opening (2026-11-27, user: "so it can become a default
    // app"). One entry point for a requested file, whichever route it took
    // (command line, or a hand-off from a second launch), because the two routes
    // must behave identically: session restored first, then each file added to
    // it - or its tab activated when it is already open. openOrActivate() is the
    // single place that decides, so a file can never land in two tabs.
    //
    // Defined here, before the font-size application below, so a file opened from
    // the command line gets the user's font like every other view (setFontSize
    // only touches views that already exist).
    auto openRequestedFiles = [&tabs, &shell](const QVector<QUrl>& urls) {
        for (const QUrl& url : urls) {
            if (!tabs.openOrActivate(url)) {
                // A path that is gone, or a directory: name it instead of
                // silently doing nothing - the user double-clicked something.
                // Native box, like the settings/recovery warnings above: this is
                // an error the user must read once, not an in-shell interaction.
                QMessageBox::warning(
                    &shell, QObject::tr("Cannot open file"),
                    QObject::tr("%1\n\nIt is not a file that can be opened.")
                        .arg(url.toLocalFile().isEmpty() ? url.toString()
                                                         : url.toLocalFile()));
            }
        }
    };
    // The files this launch was given, applied AFTER the restore above: the
    // session is context worth keeping, and the requested file is added on top.
    openRequestedFiles(LaunchArgs::resolveFiles(launchTokens, QDir::currentPath()));

    // Dev aid (unset in normal runs): CRT_KATE_BLOCKPROBE=1 parks the caret on the
    // first line that OPENS a block and switches the block highlight on, so a
    // capture can prove the red band paints. Same family as CRT_KATE_SYNTAX and
    // CRT_KATE_FILEDLG: a way to reach a state a screenshot cannot click its way
    // into.
    if (qEnvironmentVariableIsSet("CRT_KATE_BLOCKPROBE")) {
        QTimer::singleShot(3000, &app, [&tabs] {
            KTextEditor::View* v = tabs.activeView();
            if (!v || !v->document())
                return;
            for (int line = 0; line < v->document()->lines(); ++line) {
                v->setCursorPosition(KTextEditor::Cursor(line, 0));
                if (tabs.canActOnBlock())
                    break;
            }
            tabs.setBlockHighlight(true);
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_SPLIT=1 opens a split with the
    // ACTIVE document at launch (the picker-free View > Open Document in New
    // View path), so a capture can prove the split chrome - pane titles, the
    // TvSplitHandle divider, the pane1-only close box, per-pane gutter/caret -
    // without a pointer tool or the interactive file picker. Same family as
    // CRT_KATE_BLOCKPROBE and CRT_KATE_FILEDLG. Pair with CRT_KATE_RAWSHOT +
    // CRT_KATE_RAWSHOT_DELAY to grab the composited window after the split opens.
    if (qEnvironmentVariableIsSet("CRT_KATE_SPLIT")) {
        QTimer::singleShot(700, &app, [&tabs] { tabs.openSplitWithActiveDocument(); });
    }

    ContentBridge bridge;
    bridge.setShellWindow(&shell);
    // The spell popout registers itself with the bridge when the section is
    // built (so it composites into the CRT frame like every other menu).
    shell.setSpellPopupHost(&bridge);

    // CRT'd popup menus (Task 9): a QMenu opens as its own native top-level
    // window, which would sit ABOVE the CRT scene. Register it with the bridge
    // so its pixels are composited into the same texture the CRT samples.
    class PopupRegistrar : public QObject {
    public:
        explicit PopupRegistrar(ContentBridge* b, QObject* parent) : QObject(parent), m_b(b) {}
    protected:
        bool eventFilter(QObject* obj, QEvent* ev) override {
            if (auto* menu = qobject_cast<QMenu*>(obj)) {
                if (ev->type() == QEvent::Show)
                    m_b->registerPopup(menu);
                else if (ev->type() == QEvent::Hide)
                    m_b->unregisterPopup(menu);
            }
            return QObject::eventFilter(obj, ev);
        }
    private:
        ContentBridge* m_b;
    };
    auto* registrar = new PopupRegistrar(&bridge, &app);
    app.installEventFilter(registrar);

    // Auto-update (2026-11-27): check GitHub for a newer release once, ~1s
    // after launch, without blocking startup. If one exists it is stashed so
    // Help > About can offer the one-click swap (only from an AppImage run).
    UpdateChecker updateChecker;
    struct AvailableUpdate {
        bool present = false;
        QString version;
        QUrl appImage;
        QUrl sha256;
    };
    auto availableUpdate = std::make_shared<AvailableUpdate>();
    QTimer::singleShot(1000, &app, [&updateChecker]() { updateChecker.check(); });
    QObject::connect(&updateChecker, &UpdateChecker::updateAvailable, &app,
                     [availableUpdate](const QString& v, const QUrl& img,
                                       const QUrl& sha, const QString&) {
                         availableUpdate->present = true;
                         availableUpdate->version = v;
                         availableUpdate->appImage = img;
                         availableUpdate->sha256 = sha;
                     });

    // CRT settings (QSettings-backed single source of truth for effect knobs).
    // Loaded at startup; persisted on quit so the dialog's changes survive restart.
    CrtSettings crtSettings;
    const bool settingsLoaded = crtSettings.load();

    // The file dock's recents (MRU-10). Pinned to the LEGACY storage id for the
    // same reason as the sessions and the settings: a rename must not orphan
    // the user's history.
    const QString recentsIni =
        QStandardPaths::writableLocation(QStandardPaths::ConfigLocation)
        + QLatin1Char('/') + AppIdentity::storageDirName()
        + QStringLiteral("/recents.ini");
    RecentFilesStore recentFiles(recentsIni);

    QObject::connect(&app, &QCoreApplication::aboutToQuit, &crtSettings,
                     [&crtSettings] {
                         crtSettings.restoreDevBrightness();   // don't persist CRT_KATE_BRIGHT
                         crtSettings.save();
                     });
    // Session LIVE source (bug 2026-11-28, Xadium: "keeps restoring
    // fold_demo.html even after I closed it"). Register collectSessionEntries as
    // SessionManager's provider NOW, before any writer fires. The old wiring
    // refreshed m_entries in a SECOND aboutToQuit handler that Qt ran AFTER
    // SessionManager's own saver (connection order), so the saver always saw the
    // restore-time copy; the autosave tick had no provider at all and dumped the
    // same frozen set every cadence. With a provider, saveSession and the quit
    // saver both collect the live tab set at write time -- ordering no longer
    // matters and an empty tab set persists correctly.
    sessions.setEntryProvider(collectEntries);

    // Task 12: apply the editor font size (Turbo Vision default 16px,
    // user-changeable via Settings > Editor/Appearance) to every view, now and
    // whenever it changes. Zoom remains a relative offset on top.
    tabs.setFontSize(crtSettings.fontSize());
    QObject::connect(&crtSettings, &CrtSettings::fontSizeChanged, &tabs,
                     [&tabs, &crtSettings] { tabs.setFontSize(crtSettings.fontSize()); });

    // Automatic .bak backup (user request 2026-11-27): opening a local file
    // writes a sibling `<name>.bak` beside it, gated by Settings > Editor.
    // Applied now (last value the user chose) and re-applied on every change,
    // mirroring the fontSize wiring above.
    tabs.setBackupOnOpen(crtSettings.backupOnOpen());
    QObject::connect(&crtSettings, &CrtSettings::backupOnOpenChanged, &tabs,
                     [&tabs, &crtSettings] { tabs.setBackupOnOpen(crtSettings.backupOnOpen()); });
    // The launch-time session restore above ran before this settings instance
    // existed, so those files opened while the gate was still OFF. Sweep the
    // already-open documents once now that the real value is known.
    tabs.backupOpenFiles();

    // --- Window title + File Operations (user request 2026-11-28) -----------
    // Declared at main() scope ON PURPOSE: menu handlers capture these by
    // reference, and anything declared inside the `if (menuBar)` block below is
    // dead by the time app.exec() runs. That is exactly the bug that crashed
    // File > Open (refreshRecents); do not move these inside the block.
    auto activeFilePath = [&tabs]() -> QString {
        auto* doc = tabs.activeDocument();
        if (!doc || doc->url().isEmpty())
            return {};
        return doc->url().toLocalFile();
    };

    auto updateWindowTitle = [&shell, &crtSettings, activeFilePath] {
        if (!crtSettings.showFullPathInTitle()) {
            shell.setWindowTitle(AppIdentity::displayName());
            return;
        }
        const QString path = activeFilePath();
        shell.setWindowTitle(path.isEmpty() ? AppIdentity::displayName()
                                           : QDir::toNativeSeparators(path));
    };
    updateWindowTitle();
    QObject::connect(&tabs, &EditorTabManager::activeViewChanged, &shell,
                     [updateWindowTitle](KTextEditor::View*) { updateWindowTitle(); });

    // Task 10: wire Kate-option menus (MenuBar builds the structure and the
    // Borland palette; here the actions get their real features). The session
    // collect/restore helpers above are reused so menu, quit and launch paths
    // record/restore identical state.
    if (auto* menuBar = shell.findChild<MenuBar*>()) {
        auto act = [menuBar](const char* name) -> QAction* {
            return menuBar->findChild<QAction*>(QLatin1String(name));
        };
        auto on = [](QAction* a, auto fn) {
            if (a)
                QObject::connect(a, &QAction::triggered, a,
                                 [fn = std::move(fn)](bool) { fn(); });
        };

        // File > Recent Files (2026-11-24): the bar owns the "last five" and the
        // Settings switch; this root feeds it and opens what the user picks.
        //
        // Captured BY VALUE wherever it is handed to a handler: this lambda is
        // declared inside the `if (auto* menuBar = ...)` block, which closes
        // long before `app.exec()`. A `&refreshRecents` capture therefore
        // pointed at a dead stack slot and every caller read garbage through it
        // — SEGV in File > Open as soon as the dialog's deep call stack
        // overwrote that memory (2026-11-28, three cores at 0x41e65b). Copying
        // the closure is safe: menuBar is a heap widget, and recentFiles /
        // crtSettings live in main() for the process lifetime.
        auto refreshRecents = [menuBar, &recentFiles, &crtSettings] {
            menuBar->setRecentFiles(recentFiles.entries());
            menuBar->setRecentFilesVisible(crtSettings.showRecentFiles());
        };
        refreshRecents();
        QObject::connect(menuBar, &MenuBar::recentFileRequested, menuBar,
                         [&tabs, &recentFiles, refreshRecents](const QString& path) {
                             if (path.isEmpty() || !QFileInfo::exists(path))
                                 return;   // a file that moved: nothing to open
                             tabs.openFile(QUrl::fromLocalFile(path));
                             recentFiles.add(path);
                             refreshRecents();
                         });
        // Turning the switch off removes the submenu at once; turning it back on
        // restores it with the current history (the store is untouched).
        QObject::connect(&crtSettings, &CrtSettings::showRecentFilesChanged, menuBar,
                         [refreshRecents]() { refreshRecents(); });

        // File
        on(act("actionFileNew"), [&tabs] { tabs.newDocument(); });
        // File > Open / Save As use the app's OWN Turbo Vision dock, drawn as a
        // child of the shell so it lands inside the CRT texture. A native
        // QFileDialog opens a host-themed top-level window above the CRT scene,
        // which is exactly what the user asked to get rid of.
        on(act("actionFileOpen"), [&shell, &tabs, &recentFiles, refreshRecents] {
            // Start where the OPEN FILE is, not where the process launched
            // (2026-11-30): File > Open used to open in QDir::currentPath().
            const QString start = activeDocumentDir(
                tabs.activeDocument() ? tabs.activeDocument()->url() : QUrl(),
                QDir::currentPath());
            const QString f = TvFileDock::getOpenFileName(
                &shell, QObject::tr("Open File"),
                start, QStringLiteral("All files (*)"),
                recentFiles.entries());
            if (!f.isEmpty()) {
                tabs.openFile(QUrl::fromLocalFile(f));
                recentFiles.add(f);
                refreshRecents();
            }
        });
        // File > Open as Split Document (2026-11-21): pick a file and show it
        // in the RIGHT pane of a new split (max one split; the file also opens
        // as its own tab, so closing the split never closes the document).
        on(act("actionFileOpenAsSplit"),
           [&shell, &tabs, &recentFiles, refreshRecents] {
            const QString f = TvFileDock::getOpenFileName(
                &shell, QObject::tr("Open File as Split"),
                activeDocumentDir(tabs.activeDocument() ? tabs.activeDocument()->url()
                                                        : QUrl(),
                                  QDir::currentPath()),
                QStringLiteral("All files (*)"),
                recentFiles.entries());
            if (!f.isEmpty()) {
                // The file must land in the NEW right pane; pane 0 keeps the
                // document being edited. Plain openFile() would activate the
                // new tab in pane 0 and the split would mirror it into both.
                tabs.openFileAsSplit(QUrl::fromLocalFile(f));
                recentFiles.add(f);
                refreshRecents();
            }
        });
        on(act("actionFileSave"), [&tabs] { tabs.saveActive(); });
        // Save-As is ONE command, shared by the File menu and the quit funnel
        // (Xadium 2026-11-29). The quit path used to call tabs.saveActiveAs(),
        // which is KTextEditor's own Qt dialog - a host-themed window with no
        // Places column and none of this app's recents. Running both paths
        // through this one lambda is what stops them drifting apart again.
        auto saveAsWithDock = [&shell, &tabs, &recentFiles, refreshRecents]() -> bool {
            QString start = QDir::currentPath();
            if (auto* d = tabs.activeDocument())
                if (!d->url().isEmpty())
                    start = QFileInfo(d->url().toLocalFile()).absolutePath();
            const QString saved = SaveAsFlow::saveActiveAs(tabs, [&] {
                return TvFileDock::getSaveFileName(
                    &shell, QObject::tr("Save File As"), start,
                    QStringLiteral("All files (*)"), recentFiles.entries());
            });
            if (saved.isEmpty())
                return false;      // cancelled, or the write failed: nothing saved
            recentFiles.add(saved);
            refreshRecents();
            return true;
        };
        on(act("actionFileSaveAs"), [saveAsWithDock] { saveAsWithDock(); });
        // File > Close (user request 2026-11-28): close the active tab. The
        // manager keeps a fresh empty tab when the last document goes, so the
        // window never ends up with no document at all.
        on(act("actionFileClose"), [&tabs] { tabs.closeTab(tabs.activeIndex()); });

        // File > File Operations (user request 2026-11-28): copy the active
        // file's location, or reveal it in the system file manager. Both rows
        // are disabled while there is no file on disk (see syncFileOps).
        on(act("actionFileCopyLocation"), [activeFilePath] {
            const QString path = activeFilePath();
            if (path.isEmpty())
                return;
            QGuiApplication::clipboard()->setText(QDir::toNativeSeparators(path));
        });
        on(act("actionFileOpenContainingFolder"), [activeFilePath] {
            const QString path = activeFilePath();
            if (path.isEmpty())
                return;
            const QString dir = QFileInfo(path).absolutePath();
            if (!dir.isEmpty())
                QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
        });
        auto syncFileOps = [menuBar, activeFilePath] {
            menuBar->setFileOperationsEnabled(!activeFilePath().isEmpty());
        };
        syncFileOps();
        QObject::connect(&tabs, &EditorTabManager::activeViewChanged, menuBar,
                         [syncFileOps](KTextEditor::View*) { syncFileOps(); });
        QObject::connect(&tabs, &EditorTabManager::tabsChanged, menuBar,
                         [syncFileOps](const QStringList&, int) { syncFileOps(); });
        // The title follows both the setting and the active document.
        QObject::connect(&crtSettings, &CrtSettings::showFullPathInTitleChanged,
                         &shell, [updateWindowTitle] { updateWindowTitle(); });
        QObject::connect(&tabs, &EditorTabManager::tabsChanged, &shell,
                         [updateWindowTitle](const QStringList&, int) {
                             updateWindowTitle();
                         });

        // Close/exit confirmation (2026-11-29, Xadium): every exit path funnels
        // through requestQuit(). If any tab is modified it prompts Save / Don't
        // Save / Cancel; only Save/Discard proceed to an actual quit. Cancel
        // aborts. The quit-save itself is handled by SessionManager's aboutToQuit
        // handler (fires inside QCoreApplication::quit()), but requestQuit also
        // persists explicitly before quitting so a window-close exit cannot skip
        // it (Defect B).
        auto requestQuit = [&shell, &tabs, &sessions, saveAsWithDock]() -> bool {
            // Gather modified state across every tab.
            QList<bool> modified;
            for (KTextEditor::Document* d : tabs.documents())
                modified.append(d && d->isModified());

            if (!QuitConfirmModal::anyModified(modified)) {
                // Nothing unsaved: quit straight through the normal path.
                QCoreApplication::quit();
                return true;
            }

            QuitConfirmModal modal(&shell);
            const int role = TvModal::exec(&shell, &modal);
            switch (QuitConfirmModal::choiceForRole(role)) {
            case QuitConfirmModal::Save: {
                // Save every modified document. Named files save in place;
                // untitled buffers go through Save-As (each one) so nothing is
                // written without Xadium choosing where.
                const auto docs = tabs.documents();
                for (int i = 0; i < docs.size(); ++i) {
                    KTextEditor::Document* d = docs.at(i);
                    if (!d || !d->isModified())
                        continue;
                    if (d->url().isEmpty()) {
                        // Untitled: the SAME Save-As the File menu runs, so the
                        // user gets the app's own dock with its Places column
                        // instead of Kate's Qt dialog. Activate the tab first so
                        // both the start folder and the saved document are the
                        // right ones.
                        tabs.setActiveIndex(i);
                        if (!saveAsWithDock())
                            return false;   // cancelled -> stay open, keep edits
                    } else {
                        tabs.setActiveIndex(i);
                        tabs.saveActive();
                    }
                }
                break;
            }
            case QuitConfirmModal::Discard:
                break;   // drop the edits, proceed to quit
            case QuitConfirmModal::Cancel:
            default:
                return false;   // abort: do not close anything
            }

            // Persist the session + settings explicitly before teardown, then
            // quit through the normal path (aboutToQuit is the safety net).
            if (!sessions.lastSession().isEmpty())
                sessions.saveSession(sessions.lastSession());
            QCoreApplication::quit();
            return true;
        };

        on(act("actionFileExit"), [requestQuit] { requestQuit(); });

        // Window-X close funnels through the SAME decision (2026-11-29,
        // Xadium: both window-close and File>Exit prompt). The QML Window's
        // onClosing calls bridge.confirmClose(); this installs the funnel. It
        // returns true when the app may close (clean buffer, or Save/Discard
        // chosen) and false on Cancel - QML then sets close.accepted=false and
        // the window stays open. requestQuit is copied into the handler so it
        // outlives this block.
        bridge.setCloseHandler([requestQuit]() { return requestQuit(); });

        // Edit: undo / redo. They are enabled from the manager's history signal
        // so a fresh buffer offers them greyed out.
        // MenuBar owns the shortcut text; the root only needs the context, so
        // the combos fire from the unmapped QML window too.
        if (QAction* a = act("actionEditUndo")) {
            on(a, [&tabs] { tabs.undo(); });
            a->setShortcutContext(Qt::ApplicationShortcut);
        }
        if (QAction* a = act("actionEditRedo")) {
            on(a, [&tabs] { tabs.redo(); });
            a->setShortcutContext(Qt::ApplicationShortcut);
        }
        // Captures menuBar by value: the local `act` lambda would dangle once
        // this scope ends, while these connections outlive it.
        const auto syncHistory = [menuBar, &tabs]() {
            if (QAction* u = menuBar->findChild<QAction*>(QStringLiteral("actionEditUndo")))
                u->setEnabled(tabs.canUndo());
            if (QAction* r = menuBar->findChild<QAction*>(QStringLiteral("actionEditRedo")))
                r->setEnabled(tabs.canRedo());
        };
        QObject::connect(&tabs, &EditorTabManager::historyChanged, &shell,
                         [syncHistory](bool, bool) { syncHistory(); });
        QObject::connect(&tabs, &EditorTabManager::tabsChanged, &shell,
                         [syncHistory](const QStringList&, int) { syncHistory(); });
        syncHistory();

        // Edit: standard clipboard block. Shortcuts are bound on the QAction
        // (ApplicationShortcut) so Ctrl+X/C/V work from the QML window too.
        for (auto [name, fn] : { std::pair{ "actionEditCut", &EditorTabManager::cut },
                                 std::pair{ "actionEditCopy", &EditorTabManager::copy },
                                 std::pair{ "actionEditPaste", &EditorTabManager::paste } }) {
            if (QAction* a = act(name)) {
                on(a, [&tabs, fn] { (tabs.*fn)(); });
                a->setShortcutContext(Qt::ApplicationShortcut);
            }
        }
        if (QAction* a = act("actionEditCut"))
            a->setShortcut(QKeySequence::Cut);
        if (QAction* a = act("actionEditCopy"))
            a->setShortcut(QKeySequence::Copy);
        if (QAction* a = act("actionEditPaste"))
            a->setShortcut(QKeySequence::Paste);
        // Select All / Deselect All (2026-11-20): plain menu commands, no
        // shortcut - Kate's Ctrl+A path is not an action we can bind to.
        on(act("actionEditSelectAll"), [&tabs] { tabs.selectAllActive(); });
        on(act("actionEditDeselectAll"), [&tabs] { tabs.deselectActive(); });
        if (qEnvironmentVariableIsSet("CRT_KATE_DIAG")) {
            for (const char* n : { "actionEditCut", "actionEditCopy", "actionEditPaste" }) {
                if (QAction* a = act(n))
                    qWarning("DIAG shortcut %s=%s", n,
                             qPrintable(a->shortcut().toString(QKeySequence::NativeText)));
            }
        }

        // Edit: case/sort tools + on-the-fly spellcheck config toggle
        on(act("actionEditUpper"),
           [&tabs] { tabs.changeCase(EditorTabManager::Upper); });
        on(act("actionEditLower"),
           [&tabs] { tabs.changeCase(EditorTabManager::Lower); });
        on(act("actionEditTitle"),
           [&tabs] { tabs.changeCase(EditorTabManager::Title); });
        on(act("actionEditSort"), [&tabs] { tabs.sortLines(); });
        on(act("actionEditAddEol"), [&tabs, &shell] { tabs.addToLines(true, &shell); });
        on(act("actionEditAddBol"), [&tabs, &shell] { tabs.addToLines(false, &shell); });
        on(act("actionEditRemoveBreaks"), [&tabs] { tabs.removeLineBreaks(); });
        if (QAction* spell = act("actionEditSpellcheck"))
            QObject::connect(spell, &QAction::triggered, spell, [&tabs, spell](bool) {
                if (auto* doc = tabs.activeDocument())
                    doc->setConfigValue(QStringLiteral("on-the-fly-spellcheck"),
                                        spell->isChecked());
            });

        // Search. Find and Replace are house-style modals over the shell, so
        // they composite inside the CRT pass like the file dock.
        on(act("actionSearchFind"), [&tabs, &shell] { tabs.findReplace(&shell, 0); });
        on(act("actionSearchReplace"), [&tabs, &shell] { tabs.findReplace(&shell, 1); });
        on(act("actionSearchFindNext"), [&tabs] { tabs.findNext(); });
        on(act("actionSearchFindPrevious"), [&tabs] { tabs.findPrevious(); });

        // View: zoom + checkable toggles
        // View > Open Document in New View (2026-11-21): a second view of the
        // ACTIVE document (own caret/folds/scroll), so two places show at once.
        on(act("actionViewOpenInNewView"), [&tabs] { tabs.openSplitWithActiveDocument(); });
        on(act("actionViewZoomIn"), [&tabs] { tabs.setZoom(+1); });
        on(act("actionViewZoomOut"), [&tabs] { tabs.setZoom(-1); });
        on(act("actionViewZoomReset"), [&tabs] { tabs.setZoom(0); });
        if (QAction* mm = act("actionViewMinimap"))
            QObject::connect(mm, &QAction::triggered, mm,
                             [&shell, mm, &refreshMinimap, &crtSettings](bool) {
                if (auto* mini = shell.minimap()) {
                    mini->setVisible(mm->isChecked());
                    // Persist so the choice survives a restart (user 2026-11-21).
                    crtSettings.setMinimapVisible(mm->isChecked());
                    // Feed it on the turn it appears: the widget was idle while
                    // hidden, and a deferred feed also lets the row re-layout
                    // to the strip's real width first.
                    if (mm->isChecked())
                        QTimer::singleShot(0, mini, [&refreshMinimap] { refreshMinimap(); });
                }
            });
        // Restore the persisted minimap state at startup: check the action and
        // show the strip if it was on last run, then feed it once. The default
        // (never saved) stays OFF, so a fresh install behaves as before.
        if (crtSettings.minimapVisible())
            if (QAction* mmRestore = act("actionViewMinimap"))
                if (!mmRestore->isChecked())
                    mmRestore->trigger();   // checkable: flips it on + shows the strip
        if (QAction* fold = act("actionViewFoldBar"))
            QObject::connect(fold, &QAction::triggered, fold, [&tabs, fold](bool) {
                // One writer only. This used to call View::setConfigValue, which
                // is NOT safe here: measured, a config write combined with a fold
                // segfaults the app. EditorTabManager drives Kate's own
                // view_folding_markers action instead.
                tabs.setBlockMarkersVisible(fold->isChecked());
            });
        // Block markers are per view (view_folding_markers), so the check must
        // follow the tab on screen or the menu lies after every switch - the
        // same contract actionViewWordWrap honours below. Also keeps the gutter
        // `▶` marks and icon-bar in step with the visible tab.
        if (QAction* foldSync = act("actionViewFoldBar"))
            QObject::connect(&tabs, &EditorTabManager::activeViewChanged, foldSync,
                             [&tabs, foldSync] { foldSync->setChecked(tabs.blockMarkersVisible()); });
        if (QAction* wrap = act("actionViewWordWrap")) {
            QObject::connect(wrap, &QAction::triggered, wrap, [&tabs, wrap](bool) {
                tabs.setWordWrap(wrap->isChecked());
            });
            // Wrap is per view, so the check must follow the tab on screen or
            // the menu lies after every switch.
            QObject::connect(&tabs, &EditorTabManager::activeViewChanged, wrap,
                             [&tabs, wrap] { wrap->setChecked(tabs.wordWrap()); });
        }
        // Nonprintables are per view too (Kate's own actions), so the check
        // follows the tab exactly like Word Wrap above.
        if (QAction* np = act("actionViewNonprintable")) {
            QObject::connect(np, &QAction::triggered, np,
                             [&tabs, np](bool on) { tabs.setNonprintables(on); });
            QObject::connect(&tabs, &EditorTabManager::activeViewChanged, np,
                             [&tabs, np] { np->setChecked(tabs.nonprintablesVisible()); });
        }
        // Coloured Brackets: one app-level toggle (the colouring itself is
        // managed by EditorTabManager for the active view). The check follows
        // the tab like Word Wrap above.
        if (QAction* cb = act("actionViewBrackets")) {
            QObject::connect(cb, &QAction::triggered, cb,
                             [&tabs, cb](bool on) { tabs.setColouredBrackets(on); });
            QObject::connect(&tabs, &EditorTabManager::activeViewChanged, cb,
                             [&tabs, cb] { cb->setChecked(tabs.colouredBrackets()); });
        }
        // Folding ("nesting") commands: Collapse All / Expand All / Toggle Block.
        // A document with no syntax mode has no folding regions (measured: the
        // actions do nothing), so the three items are greyed out rather than
        // offering a command that cannot work. Re-synced on every tab change.
        on(act("actionViewCollapseAll"), [&tabs] { tabs.collapseAll(); });
        on(act("actionViewExpandAll"), [&tabs] { tabs.expandAll(); });
        on(act("actionViewToggleNode"), [&tabs] { tabs.toggleCurrentNode(); });
        {
            const QList<QAction*> foldItems{ act("actionViewCollapseAll"),
                                             act("actionViewExpandAll"),
                                             act("actionViewToggleNode") };
            auto syncFoldable = [&tabs, foldItems] {
                const bool can = tabs.canFold();
                for (QAction* a : foldItems) {
                    if (a)
                        a->setEnabled(can);
                }
            };
            syncFoldable();
            QObject::connect(&tabs, &EditorTabManager::activeViewChanged,
                             &shell, [syncFoldable] { syncFoldable(); });
        }

        // View > Go... : the dialog needs the document's line count for its
        // validator; the jump itself clamps again, so a stale count is safe.
        on(act("actionViewGo"), [&tabs, &shell] {
            const KTextEditor::Document* doc = tabs.activeDocument();
            const int lineCount = doc ? doc->lines() : 1;
            GoToLineDialog dlg(lineCount);
            if (TvModal::exec(&shell, &dlg) == TvModal::Accept)
                tabs.goToLine(dlg.line());
        });

        // Session -> SessionManager (reuses collectSessionEntries/restoreEntries)
        on(act("actionSessionSave"),
           [&shell, &sessions, &collectEntries] {
               bool ok = false;
               const QString name = QInputDialog::getText(
                   &shell, QObject::tr("Save Session"),
                   QObject::tr("Session name:"), QLineEdit::Normal,
                   sessions.lastSession(), &ok);
               if (!ok || name.trimmed().isEmpty())
                   return;
               const auto entries = collectEntries();
               if (!entries.isEmpty())
                   sessions.setEntries(entries);
               sessions.saveSession(name);
           });
        on(act("actionSessionRestore"), [&shell, &sessions, &restoreEntries] {
            const QString name = sessions.lastSession();
            if (!name.isEmpty() && sessions.restoreSession(name))
                restoreEntries(sessions.entries());
        });

        // Settings -> SettingsDialog, on the house-style modal. It is a child of
        // the shell, so it composites inside the CRT pass like the file dock;
        // TvModal::exec runs the local round loop (a native exec() on a
        // WA_DontShowOnScreen shell would never return).
        on(act("actionSettingsConfigure"), [&shell, &crtSettings] {
            SettingsDialog dlg(&crtSettings);
            TvModal::exec(&shell, &dlg);
        });

        // Help. About is a house-style modal child of the shell, not a
        // QMessageBox: a native window would land outside the CRT pass.
        on(act("actionHelpAbout"), [&shell, &app, availableUpdate] {
            AboutModal about;
            if (availableUpdate->present)
                about.setAvailableUpdate(availableUpdate->version,
                                         availableUpdate->appImage,
                                         availableUpdate->sha256);
            // One-click update: download + verify + swap via the detached
            // helper, then close this modal and quit so the helper can replace
            // the running file. The trigger outlives the modal if the user
            // dismisses it mid-download, so guard every callback with QPointer.
            QPointer<AboutModal> guard(&about);
            about.setUpdateTrigger([&app, guard](const QString& img, const QString& sha) {
                auto* runner = new UpdateRunner(&app);
                QObject::connect(runner, &UpdateRunner::failed, &app,
                                 [runner, guard](const QString& why) {
                                     if (guard)
                                         guard->setUpdateError(why);
                                     runner->deleteLater();
                                 });
                QObject::connect(runner, &UpdateRunner::swapAndRestart, &app,
                                 [&app, guard](const QString& helper, const QStringList& args) {
                                     if (!QProcess::startDetached(helper, args)) {
                                         if (guard)
                                             guard->setUpdateError(
                                                 QObject::tr("could not launch the updater"));
                                         return;
                                     }
                                     // TvModal::exec runs a nested QEventLoop, so
                                     // quit() alone would leave the box up and
                                     // the helper waiting on a live PID: close
                                     // the modal first, then quit the app.
                                     if (guard)
                                         guard->accept();
                                     QCoreApplication::quit();
                                 });
                runner->start(QUrl(img), QUrl(sha));
            });
            TvModal::exec(&shell, &about);
        });

        // Turbo Vision function keys (Task 12): the status line claims these,
        // so wire them live as extra shortcuts on the existing actions.
        // F2 Save, F3 Open, F5 Zoom reset; F6 next tab + F10 menu added below.
        auto addFKey = [](QAction* a, const char* key) {
            if (!a)
                return;
            QStringList keys;
            const QKeySequence cur = a->shortcut();
            keys << cur.toString();
            keys << QString::fromLatin1(key);
            QList<QKeySequence> seq;
            for (const QString& k : keys)
                if (!k.isEmpty())
                    seq << QKeySequence(k);
            a->setShortcuts(seq);
        };
        addFKey(act("actionFileSave"), "F2");
        addFKey(act("actionFileOpen"), "F3");
        addFKey(act("actionViewZoomReset"), "F5");
    }

    // F6: next tab (cycle). Wired after the action block (needs shell/tabs).
    {
        auto* nextTab = new QAction(&shell);
        nextTab->setObjectName(QStringLiteral("actionF6Next"));
        nextTab->setShortcut(QKeySequence(QStringLiteral("F6")));
        shell.addAction(nextTab);
        QObject::connect(nextTab, &QAction::triggered, nextTab, [&tabs] {
            const int n = tabs.tabCount();
            if (n > 0)
                tabs.setActiveIndex((tabs.activeIndex() + 1) % n);
        });
    }
    // F10: open the menu bar (first menu), the TV "F10 = Menu" convention.
    {
        auto* menuAct = new QAction(&shell);
        menuAct->setObjectName(QStringLiteral("actionF10Menu"));
        menuAct->setShortcut(QKeySequence(QStringLiteral("F10")));
        shell.addAction(menuAct);
        QObject::connect(menuAct, &QAction::triggered, menuAct, [&shell] {
            if (QMenuBar* mb = shell.menuBar()) {
                const auto tops = mb->actions();
                if (!tops.isEmpty())
                    mb->setActiveAction(tops.first());
                if (QMenu* m = mb->actions().first()->menu())
                    m->popup(mb->mapToGlobal(QPoint(0, mb->height())));
            }
        });
    }

    if (!settingsLoaded) {
        // Deferred-minor fix: a failed load is surfaced, not swallowed —
        // defaults are in effect and a corrupt/unreadable store is named.
        QMessageBox::warning(
            &shell, QObject::tr("Settings not loaded"),
            QObject::tr("The settings store at %1 could not be read.\n"
                         "Defaults are in effect; saving will rewrite the file.")
                .arg(crtSettings.storePath()));
    }

    // Crash recovery (Task 8 / final-review fix): snapshots modified buffers
    // periodically; on launch, if a previous run left recovery files, PROMPT TO
    // RESTORE (spec: "if recovery files are newer than their originals, prompt
    // to restore"): Restore reopens each snapshot's content in a new tab,
    // Discard drops the snapshots.
    AutosaveService autosave;
    // Autosave round (approach A): BOTH halves - the modified-buffer snapshots
    // (recovery) and a timestamped session snapshot (keep-last-10, enforced by
    // SessionManager::takeSnapshot) - at the user's configured cadence. The
    // sink keeps crt-autosave free of a SessionManager dependency.
    autosave.setSessionSink([&sessions]() {
        // Always snapshot, even with zero files open: the provider collects the
        // live tab set, and an empty write is what makes "I closed everything"
        // stick across the next launch (the isEmpty guard kept resurrecting the
        // last non-empty restore forever).
        sessions.takeSnapshot();
    });
    autosave.setIntervalSeconds(crtSettings.autosaveIntervalSeconds());
    autosave.start();
    // Live settings: the Settings dialog writes through crtSettings, and the
    // service follows without a restart (setIntervalSeconds applies to a
    // running timer).
    QObject::connect(&crtSettings, &CrtSettings::autosaveIntervalSecondsChanged,
                     &autosave, [&autosave, &crtSettings]() {
                         autosave.setIntervalSeconds(
                             crtSettings.autosaveIntervalSeconds());
                     });
    if (const auto pending = autosave.pendingRecovery(); !pending.isEmpty()) {
        QStringList names;
        for (const auto& p : pending)
            names << (p.originalUrl.isEmpty() ? p.autosavePath
                                              : p.originalUrl.toLocalFile());
        const auto choice = QMessageBox::question(
            &shell, QObject::tr("Restore unsaved work"),
            QObject::tr("%1 autosave file(s) from a previous session were found:\n\n%2\n\n"
                         "Restore them now?")
                .arg(pending.size())
                .arg(names.join(QLatin1Char('\n'))),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
        for (const auto& p : pending) {
            if (choice == QMessageBox::Yes) {
                const QString content = autosave.recoveryContent(p.id);
                if (!content.isEmpty()) {
                    tabs.newDocument();
                    if (KTextEditor::View* v = tabs.activeView())
                        if (KTextEditor::Document* doc = v->document())
                            doc->setText(content);
                }
                autosave.acceptRecovery(p.id);
            } else {
                autosave.discardRecovery(p.id);
            }
        }
    }

    QQmlApplicationEngine engine;
    // Locate QML at runtime so the binary is not tied to the build tree:
    // 1. CRT_KATE_QML_DIR env override,
    // 2. installed layout (AppImage: <appdir>/../share/crt-kate),
    // 3. build-time source dir (dev builds).
    const QString qmlRoot = []() -> QString {
        const QString env = qEnvironmentVariable("CRT_KATE_QML_DIR");
        if (!env.isEmpty())
            return env;
        const QString installed =
            QDir::cleanPath(QCoreApplication::applicationDirPath()
                            + QStringLiteral("/../share/crt-kate"));
        if (QFileInfo::exists(installed + QStringLiteral("/src/main.qml")))
            return installed;
        return QStringLiteral(CRT_KATE_SOURCE_DIR);
    }();
    engine.addImportPath(qmlRoot); // `import src`
    engine.addImageProvider(QStringLiteral("bridge"),
                             new BridgeImageProvider(&bridge));
    engine.rootContext()->setContextProperty(QStringLiteral("bridge"), &bridge);
    engine.rootContext()->setContextProperty(QStringLiteral("crtSettings"),
                                             &crtSettings);

    // ~30 fps frame feed (spec's approved perf budget for QWidget::render).
    QTimer frameTimer;
    QObject::connect(&frameTimer, &QTimer::timeout, &bridge, &ContentBridge::update);
    frameTimer.start(33);

    // Minimap thumb follows the document on EVERY scroll path (measured
    // 2026-11-21): KateScrollBar::valueChanged only fires when WE call
    // setValue(); when Kate scrolls the view itself (arrow keys, wheel over
    // the editor) the value changes with no signal, so the highlight froze.
    // The frame tick already runs at ~30 fps and is in scope with the feed, so
    // re-read the scroll position here: it is cheap (no document copy when
    // the viewport is unchanged) and catches keyboard, wheel, and drag alike.
    QTimer minimapSync;
    minimapSync.setInterval(33);
    QObject::connect(&minimapSync, &QTimer::timeout, &shell,
                     [&refreshMinimap] { refreshMinimap(); });
    minimapSync.start();

    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed,
                     &app, []() { QCoreApplication::exit(1); },
                     Qt::QueuedConnection);

    // Render the first frame BEFORE the QML Image resolves its provider URL
    // (avoids a null-fetch at frameSerial=0).
    bridge.update();

    engine.load(QUrl::fromLocalFile(qmlRoot + QStringLiteral("/src/main.qml")));
    if (engine.rootObjects().isEmpty())
        return 1;
    // Wire the LIVE window geometry into CrtSettings so every save (the
    // debounced autosave and the aboutToQuit handler above, both of which run
    // after this line) captures the current size/position. Registered here,
    // not earlier, because the QWindow only exists after engine.load() - the
    // provider is a std::function set now and called later, so main()'s
    // declaration order (requestQuit sits before `engine`) stops mattering.
    crtSettings.setWindowGeometryProvider([&engine]() -> QRect {
        if (auto* w = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0)))
            return QRect(w->x(), w->y(), w->width(), w->height());
        return {};   // invalid: save() skips the capture
    });
    // Is the window's reported x/y one the PLATFORM granted, or one it fell
    // back to? Wayland gives a client no way to choose where a toplevel opens
    // (xdg_toplevel has no placement request), so setX/setY before or after
    // show() is ignored and the compositor's own choice - here, the top-left
    // 0,0 - comes back instead. Without this, save() would adopt that 0,0 and
    // 250 ms later the debounced write would overwrite the position the user
    // chose. Registered with the provider, after engine.load(), for the same
    // declaration-order reason: requestQuit sits before `engine`.
    crtSettings.setWindowPositionGuard([&engine, &crtSettings]() -> bool {
        auto* w = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0));
        if (!w)
            return false;
        // Reported top-left while a saved position exists means "not placed":
        // the compositor declined the request. (No saved position = fresh run,
        // so whatever the platform says is the truth and there is nothing to
        // protect.)
        if (!crtSettings.hasWindowGeometry())
            return true;
        return w->x() != 0 || w->y() != 0;
    });
    // The window exists now, so hand-offs can be shown: the same rule as the
    // command line (openRequestedFiles), then bring the window forward so
    // double-clicking a file feels like it landed.
    applyRequested = [openRequestedFiles, &engine](const QVector<QUrl>& urls) {
        openRequestedFiles(urls);
        if (auto* window = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0))) {
            // Wayland may refuse the focus steal; the tab is open and active
            // either way, only the raise is lost.
            window->requestActivate();
            window->raise();
        }
    };
    // Anything that arrived during startup is applied now, in arrival order.
    if (!pendingOpenFiles.isEmpty()) {
        applyRequested(pendingOpenFiles);
        pendingOpenFiles.clear();
    }
    // Restore the last-used window geometry (2026-11-30, Xadium: "it keeps
    // opening up larger"). The QML Window is the real visible window, so its
    // size/position are what get restored; its onWidth/onHeightChanged handlers
    // then push the size down to the bridged shell as usual. Applied BEFORE
    // CRT_KATE_SIZE (below) so a dev probe still wins when both are set.
    if (crtSettings.hasWindowGeometry()) {
        if (auto* rootWin =
                qobject_cast<QQuickWindow*>(engine.rootObjects().value(0))) {
            const QSize sz(qMax(crtSettings.windowWidth(), 320),
                           qMax(crtSettings.windowHeight(), 240));
            const QPoint pos(crtSettings.windowX(), crtSettings.windowY());
            // Off-screen guard: keep the SIZE always, but only restore the
            // POSITION when it lands on a connected screen (an unplugged
            // monitor must not strand the window out of view).
            //
            // Platform note (proven 2026-12-01 against this box's KWin): X11
            // honors this pre-show request; Wayland CANNOT - xdg_toplevel
            // exposes no placement request, so setX/setY is ignored and the
            // compositor chooses. Retrying after map was measured and makes no
            // difference on either platform, so there is deliberately no retry.
            // The position is still requested (X11 needs it) and still saved
            // (CrtSettings::save() refuses to adopt a placement the platform
            // never granted - see setWindowPositionGuard).
            if (CrtSettings::isOnAnyScreen(pos)) {
                rootWin->setX(pos.x());
                rootWin->setY(pos.y());
            }
            rootWin->setWidth(sz.width());
            rootWin->setHeight(sz.height());
        }
    }
    // Apply CRT_KATE_SIZE to the QML window (its onWidth/onHeightChanged
    // handlers push the size down to the bridged shell).
    if (forcedW > 0 && forcedH > 0) {
        if (auto* rootWin =
                qobject_cast<QQuickWindow*>(engine.rootObjects().value(0))) {
            rootWin->setWidth(forcedW);
            rootWin->setHeight(forcedH);
        }
    }

    // Dev aid (unset in normal runs): CRT_KATE_MENU=<title> opens a probe menu
    // over the shell before CRT_KATE_SHOT captures, proving a real popup gets
    // registered + composited into the CRT texture (Task 9 E2E). Opened via a
    // queued timer so the PopupRegistrar's event filter sees its Show event.
    if (const QByteArray menuTitle = qgetenv("CRT_KATE_MENU"); !menuTitle.isEmpty()) {
        QTimer::singleShot(700, &app, [&app, menuTitle]() {
            auto* probe = new QMenu(QString::fromUtf8(menuTitle));
            probe->addAction(QStringLiteral("First action"));
            probe->addAction(QStringLiteral("Second action"));
            probe->addAction(QStringLiteral("Third action"));
            probe->setObjectName(QStringLiteral("crtProbeMenu"));
            probe->move(40, 60);           // over the shell's top-left area
            probe->show();
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_CTXRIGHT=x,y forwards a REAL
    // right-button press through the bridge - the same call a physical click
    // makes - and CRT_KATE_CTXDUMP=<file> writes the resulting menu's action
    // names. The editor context menu is a popup, so shell.grab() never includes
    // it; this is the only way to see what the menu actually carries from
    // outside the process. Added 2026-11-20 after the block commands were wired
    // to Kate's contextMenuAboutToShow, which this app never emits.
    if (const QByteArray ctxAt = qgetenv("CRT_KATE_CTXRIGHT"); !ctxAt.isEmpty()) {
        const QList<QByteArray> parts = ctxAt.split(',');
        if (parts.size() == 2) {
            const int cx = parts[0].toInt();
            const int cy = parts[1].toInt();
            QTimer::singleShot(2500, &app, [&bridge, &shell, cx, cy]() {
                bridge.forwardMouseEvent(QEvent::MouseButtonPress, Qt::RightButton,
                                         Qt::RightButton, Qt::NoModifier, cx, cy);
                QCoreApplication::processEvents();
                auto* menu = shell.findChild<BorlandMenu*>(QStringLiteral("editorContextMenu"));
                QStringList names;
                if (menu) {
                    for (QAction* a : menu->actions())
                        names << (a->isSeparator() ? QStringLiteral("---") : a->objectName());
                }
                const QByteArray dumpPath = qgetenv("CRT_KATE_CTXDUMP");
                if (!dumpPath.isEmpty()) {
                    if (QFile f(QString::fromLocal8Bit(dumpPath));
                        f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
                        const QString line = QStringLiteral("visible=%1 actions=%2\n")
                                                 .arg(menu && menu->isVisible() ? 1 : 0)
                                                 .arg(names.join(QLatin1Char('|')));
                        f.write(line.toUtf8());
                    }
                }
            });
        }
    }

    // Dev aid (unset in normal runs): CRT_KATE_MODAL=about|settings shows the
    // real house-style modal over the shell before CRT_KATE_SHOT captures it.
    // Shown WITHOUT the round loop - exec() would block the capture timer.
    if (const QByteArray which = qgetenv("CRT_KATE_MODAL"); !which.isEmpty()) {
        QTimer::singleShot(700, &app, [&shell, &crtSettings, &tabs, which]() {
            TvModal* modal = nullptr;
            if (which == "about")
                modal = new AboutModal(&shell);
            else if (which == "settings")
                modal = new SettingsDialog(&crtSettings, &shell);
            else if (which == "find" || which == "replace") {
                // Find and Replace, shown WITHOUT the round loop so a capture
                // catches it and a probe can click its plates.
                auto* find = new FindReplaceDialog(&tabs, &shell);
                find->setInitialField(which == "replace" ? 1 : 0);
                find->findField()->setText(QStringLiteral("needle"));
                find->replaceField()->setText(QStringLiteral("pin"));
                modal = find;
            }
            else if (which == "reload") {
                // The File Changed on Disk prompt, shown the way production does
                // it: parented to the shell (TvModal::exec reparents it to its
                // anchor). agi_dialogshots renders it standalone, so this is the
                // only path that proves the restyle inside the real shell.
                // Dev aid only: name a real file so the prompt has something to
                // show. No machine-specific path is baked into the binary (the
                // build must stay portable for release).
                modal = new ReloadDialog(
                    ReloadDialog::Mode::Modified,
                    QStringLiteral("README.md"),
                    &shell);
            }
            else if (which == "goto") {
                // View > Go, shown WITHOUT the round loop so CRT_KATE_SHOT can
                // capture it (verifying the entry field stays one line high).
                auto* go = new GoToLineDialog(9999, &shell);
                go->field()->setText(QStringLiteral("42"));
                modal = go;
            }
            if (!modal)
                return;
            const QSize want = modal->sizeHint();
            modal->resize(want);
            modal->move((shell.width() - want.width()) / 2,
                        (shell.height() - want.height()) / 2);
            modal->show();
            modal->raise();
        });
    }

    // Dev aid (unset in normal runs): opens the REAL dropdown with this title
    // over the shell before a capture, proving the dropdown + drop shadow
    // composite end-to-end and that opening a real menu does not crash (the
    // rev1 menu-click regression). CRT_KATE_VIEWMENU=1 is the historical
    // spelling for View; CRT_KATE_MENUBAR=<title> opens any menu (2026-11-19,
    // used to capture the Edit menu's new line-tools group).
    const QByteArray menubarTitle = qgetenv("CRT_KATE_MENUBAR");
    const bool viewMenuAid = qEnvironmentVariableIsSet("CRT_KATE_VIEWMENU");
    if (viewMenuAid || !menubarTitle.isEmpty()) {
        const QString title = !menubarTitle.isEmpty()
            ? QString::fromUtf8(menubarTitle)
            : QStringLiteral("View");
        QTimer::singleShot(700, &app, [&shell, title]() {
            if (auto* mb = qobject_cast<MenuBar*>(shell.menuBar())) {
                if (QMenu* menu = mb->menu(title)) {
                    // Behave like a real click: mark the bar title selected (so
                    // it paints its green plate) and highlight the first item
                    // (so the dropdown paints its green selection bar).
                    int x = 40;
                    for (QAction* a : mb->actions())
                        if (a->menu() == menu) {
                            mb->setActiveAction(a);
                            x = mb->actionGeometry(a).x();
                            break;
                        }
                    menu->move(shell.pos() + QPoint(x, 60));
                    menu->show();
                    if (!menu->actions().isEmpty())
                        menu->setActiveAction(menu->actions().first());
                }
            }
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_BRIGHT=<0..3> forces the CRT
    // brightness at launch so a capture can reveal the underlying chrome
    // (used with CRT_KATE_SHOT for visual restyle verification).
    if (const QByteArray b = qgetenv("CRT_KATE_BRIGHT"); !b.isEmpty()) {
        bool ok = false;
        const double v = b.toDouble(&ok);
        if (ok)
            crtSettings.applyDevBrightness(v);
    }

    // Dev aid (unset in normal runs): CRT_KATE_RAWSHOT=/tmp/x.png grabs the
    // RAW widget render (the true chrome, no CRT shader) and exits - used for
    // visual restyle verification / pixel proofs against the Turbo Vision spec.
    // CRT_KATE_RAWSHOT_DELAY (ms) lets the grab wait for a text-seeding dev aid
    // (they run at 1200ms); unset keeps the historical 900ms.
    if (const QByteArray raw = qgetenv("CRT_KATE_RAWSHOT"); !raw.isEmpty()) {
        const int rawDelay = qEnvironmentVariableIntValue("CRT_KATE_RAWSHOT_DELAY");
        QTimer::singleShot(rawDelay > 0 ? rawDelay : 900, &app, [&shell, raw, &app]() {
            const QImage img = shell.grab().toImage();
            img.save(QString::fromUtf8(raw));
            QCoreApplication::exit(0);
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_KEY=Ctrl+V types that shortcut
    // into the real app through the QML input path and prints whether the
    // associated QAction fired - the only way to verify QML key forwarding
    // without a pointer tool on the host. CRT_KATE_KEY_ACTION names the action
    // to watch (default actionEditPaste), so any binding can be exercised.
    if (const QByteArray keyArg = qgetenv("CRT_KATE_KEY"); !keyArg.isEmpty()) {
        QTimer::singleShot(1200, &app, [&app, keyArg, &shell, &bridge, &tabs]() {
            const QKeySequence seq = QKeySequence::fromString(QString::fromUtf8(keyArg));
            const int key = seq[0].key();
            const auto mods = static_cast<Qt::KeyboardModifiers>(
                static_cast<int>(seq[0].keyboardModifiers()));
            auto* mb = shell.findChild<MenuBar*>();
            const QByteArray watchArg = qgetenv("CRT_KATE_KEY_ACTION");
            const QString watch = watchArg.isEmpty()
                ? QStringLiteral("actionEditPaste")
                : QString::fromUtf8(watchArg);
            QAction* a = mb ? mb->findChild<QAction*>(watch) : nullptr;
            auto* fired = new bool(false);
            if (a)
                QObject::connect(a, &QAction::triggered, &app,
                                 [fired](bool) { *fired = true; });
            // Snapshot the buffer so the log shows what the key actually did -
            // this is what distinguishes "the action fired" from "the document
            // changed the way the user expects".
            auto docText = [&tabs]() -> QString {
                if (auto* d = tabs.activeDocument())
                    return d->text();
                return QString();
            };
            const QString before = docText();
            if (key != Qt::Key_unknown)
                bridge.forwardKeyEvent(QEvent::KeyPress, key, mods, QString());
            QTimer::singleShot(300, &app, [&app, keyArg, watch, fired, a, before, docText]() {
                const QString after = docText();
                qWarning("DIAG key=%s action=%s fired=%d enabled=%d changed=%d lenBefore=%d lenAfter=%d",
                         qPrintable(QString::fromUtf8(keyArg)), qPrintable(watch),
                         int(*fired), a ? int(a->isEnabled()) : -1,
                         int(before != after), int(before.size()), int(after.size()));
                QCoreApplication::exit(0);
            });
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_RCLICK=1 synthesizes a
    // right-button press at the centre of the editor through the bridge - the
    // SAME call QML makes from onPressed - so the editor context menu can be
    // verified on this host, which has no pointer tool. Combine with
    // CRT_KATE_SHOT to capture the composited window with the menu open.
    if (qEnvironmentVariableIsSet("CRT_KATE_RCLICK")) {
        QTimer::singleShot(1200, &app, [&shell, &bridge]() {
            QWidget* ed = shell.keyFocusWidget();
            if (!ed || ed->width() <= 0 || ed->height() <= 0)
                return;
            const QPoint p = ed->mapTo(&shell, ed->rect().center());
            bridge.forwardMouseEvent(QEvent::MouseButtonPress, Qt::RightButton,
                                     Qt::RightButton, Qt::NoModifier, p.x(), p.y());
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_SPELLHOVER=1 right-clicks a
    // KNOWN misspelled word in the editor, then hovers the headline row, so
    // the spell popout (suggestions / add / ignore) can be captured with
    // CRT_KATE_SHOT. This host has no pointer tool; the bridge IS the input.
    // Without this the context menu opens over an empty line and no section
    // builds (the word must be under the click).
    if (qEnvironmentVariableIsSet("CRT_KATE_SPELLHOVER")) {
        QTimer::singleShot(700, &app, [&app, &shell, &bridge, &tabs]() {
            // Put a misspelled word at the top of the buffer and aim at it.
            if (KTextEditor::View* v = tabs.activeView()) {
                v->document()->setText(QStringLiteral("reibot second line\n"));
                if (KTextEditor::Document* d = v->document())
                    d->setHighlightingMode(QStringLiteral("Plain Text"));
            }
            QTimer::singleShot(300, &app, [&app, &shell, &bridge, &tabs]() {
                // Use the ACTIVE view, not findChild(): findChild can reach a
                // hidden stacked-child view whose cursorToCoordinate is stale.
                KTextEditor::View* v = tabs.activeView();
                if (!v)
                    return;
                // Word is at line 0, column 3 - aim there, not the view centre
                // (the centre maps to an empty line where no spell section builds).
                const QPoint wordView = v->cursorToCoordinate(KTextEditor::Cursor(0, 3));
                if (wordView.x() < 0)
                    return;
                const QPoint p = v->mapTo(&shell, wordView);
                bridge.forwardMouseEvent(QEvent::MouseButtonPress, Qt::RightButton,
                                         Qt::RightButton, Qt::NoModifier, p.x(), p.y());
                // Hover the headline (the menu's first action) to open the popout.
                QTimer::singleShot(300, &app, [&shell, &bridge]() {
                    auto* menu = shell.findChild<BorlandMenu*>(QStringLiteral("editorContextMenu"));
                    if (!menu || !menu->isVisible())
                        return;
                    bridge.registerPopup(menu);
                    QAction* head = nullptr;
                    for (QAction* a : menu->actions())
                        if (a->objectName() == QLatin1String("spellWord"))
                            head = a;
                    if (!head)
                        return;
                    const QPoint hp = menu->pos() - shell.pos()
                                      + menu->actionGeometry(head).center();
                    bridge.forwardMouseEvent(QEvent::MouseMove, Qt::NoButton,
                                             Qt::NoButton, Qt::NoModifier, hp.x(), hp.y());
                });
            });
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_SYNTAX=<mode> seeds a small
    // code sample and switches the active document to that highlighting mode,
    // so CRT_KATE_SHOT captures the Borland syntax palette rendering real
    // tokens (keywords cyan, strings green, comments muted, numbers magenta).
    if (const QByteArray mode = qgetenv("CRT_KATE_SYNTAX"); !mode.isEmpty()) {
        QTimer::singleShot(700, &app, [&app, &tabs, mode]() {
            if (KTextEditor::View* v = tabs.activeView()) {
                KTextEditor::Document* d = v->document();
                d->setText(QStringLiteral(
                    "#include <stdio.h>\n"
                    "// a muted comment\n"
                    "int main(void) {\n"
                    "    const char* s = \"green string\";\n"
                    "    int n = 42;\n"
                    "    if (n > 0) printf(\"%s %d\\n\", s, n);\n"
                    "    return 0;\n"
                    "}\n"));
                d->setHighlightingMode(QString::fromUtf8(mode));
            }
            Q_UNUSED(app);
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_MINIMAP=1 seeds a longer sample
    // document and switches View > Show Minimap on, so CRT_KATE_RAWSHOT /
    // CRT_KATE_SHOT capture the strip with a realistic preview instead of an
    // empty buffer.
    if (qEnvironmentVariableIsSet("CRT_KATE_MINIMAP")) {
        QTimer::singleShot(700, &app, [&app, &tabs, &shell]() {
            if (KTextEditor::View* v = tabs.activeView()) {
                KTextEditor::Document* d = v->document();
                QString sample;
                for (int i = 0; i < 12; ++i) {
                    sample += QStringLiteral(
                                  "#include <stdio.h>\n"
                                  "// a muted comment that runs on for a while\n"
                                  "int main(void) {\n"
                                  "    const char* s = \"green string\";\n"
                                  "    int n = 42;\n"
                                  "    if (n > 0) printf(\"%s %d\\n\", s, n);\n"
                                  "    for (int i = 0; i < n; ++i) n -= i;\n"
                                  "    return 0;\n"
                                  "}\n");
                }
                d->setText(sample);
                d->setHighlightingMode(QStringLiteral("C++"));
            }
            if (auto* mb = shell.findChild<MenuBar*>())
                if (QAction* a = mb->findChild<QAction*>(QStringLiteral("actionViewMinimap")))
                    if (!a->isChecked())
                        a->trigger();   // checkable: trigger() flips it on
            Q_UNUSED(app);
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_PERSIST_SET=1 toggles the
    // minimap on (like a user click) and quits, so the next launch's startup
    // restore can be checked. CRT_KATE_PERSIST_READ=<report.txt> writes the
    // startup state (action checked + widget visible) and quits. Together they
    // prove View > Show Minimap survives a restart (run on a fresh config dir).
    if (qEnvironmentVariableIsSet("CRT_KATE_PERSIST_SET")) {
        QTimer::singleShot(700, &app, [&app, &shell]() {
            if (auto* mb = shell.findChild<MenuBar*>())
                if (QAction* a = mb->findChild<QAction*>(QStringLiteral("actionViewMinimap")))
                    if (!a->isChecked())
                        a->trigger();   // flips on + persists via the wired handler
            QTimer::singleShot(300, &app, [] { QCoreApplication::exit(0); });
        });
    }
    if (const QByteArray readOut = qgetenv("CRT_KATE_PERSIST_READ"); !readOut.isEmpty()) {
        QTimer::singleShot(1100, &app, [&app, &shell, readOut]() {
            QByteArray s;
            if (auto* mb = shell.findChild<MenuBar*>())
                if (QAction* a = mb->findChild<QAction*>(QStringLiteral("actionViewMinimap"))) {
                    s += "actionChecked=" + QByteArray::number(int(a->isChecked())) + " ";
                    s += "checkedLabel=" + QByteArray::number(int(a->isChecked())) + " ";
                }
            if (Minimap* m = shell.minimap())
                s += "widgetHidden=" + QByteArray::number(int(m->isHidden())) + " "
                     + "mmLines=" + QByteArray::number(m->lines().size());
            s += "\n";
            QFile f(QString::fromUtf8(readOut));
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
                f.write(s);
            QCoreApplication::exit(0);
        });
    }


    // Dev aid (unset in normal runs): CRT_KATE_MMPROBE=<report.txt> clicks the
    // minimap through the PRODUCTION input path (ContentBridge::forwardMouseEvent,
    // the same call QML makes) and writes the resulting scroll positions there.
    if (const QByteArray probeOut = qgetenv("CRT_KATE_MMPROBE"); !probeOut.isEmpty()) {
        QTimer::singleShot(700, &app, [&app, &tabs, &shell, &bridge, probeOut]() {
            if (KTextEditor::View* v = tabs.activeView()) {
                QString sample;
                for (int i = 0; i < 300; ++i)
                    sample += QStringLiteral("line %1 of the probe document\n").arg(i * 8);
                v->document()->setText(sample);
            }
            if (auto* mb = shell.findChild<MenuBar*>())
                if (QAction* a = mb->findChild<QAction*>(QStringLiteral("actionViewMinimap")))
                    if (!a->isChecked())
                        a->trigger();
            QTimer::singleShot(600, &app, [&app, &tabs, &shell, &bridge, probeOut]() {
                Minimap* mini = shell.minimap();
                KTextEditor::View* v = tabs.activeView();
                QByteArray report;
                if (mini && v) {
                    report += "before=" + QByteArray::number(v->firstDisplayedLine())
                              + " lines=" + QByteArray::number(mini->lines().size());
                    const QRect body = mini->bodyRect();
                    const QPoint p = mini->mapTo(
                        &shell, QPoint(body.center().x(), body.top() + body.height() * 3 / 4));
                    report += " click=" + QByteArray::number(p.x()) + ","
                              + QByteArray::number(p.y());
                    bridge.forwardMouseEvent(QEvent::MouseButtonPress, Qt::LeftButton,
                                             Qt::LeftButton, Qt::NoModifier, p.x(), p.y());
                    bridge.forwardMouseEvent(QEvent::MouseButtonRelease, Qt::LeftButton,
                                             Qt::NoButton, Qt::NoModifier, p.x(), p.y());
                }
                QTimer::singleShot(300, &app,
                                   [&app, &tabs, &shell, &bridge, report, probeOut]() {
                    QByteArray out = report;
                    KTextEditor::View* v = tabs.activeView();
                    if (v)
                        out += " afterClick=" + QByteArray::number(v->firstDisplayedLine())
                               + " cursor=" + QByteArray::number(v->cursorPosition().line());
                    // ... then the bottom (page-down) button, same input path.
                    if (Minimap* mini = shell.minimap()) {
                        const QPoint q = mini->mapTo(&shell, mini->bottomButtonRect().center());
                        bridge.forwardMouseEvent(QEvent::MouseButtonPress, Qt::LeftButton,
                                                 Qt::LeftButton, Qt::NoModifier, q.x(), q.y());
                        bridge.forwardMouseEvent(QEvent::MouseButtonRelease, Qt::LeftButton,
                                                 Qt::NoButton, Qt::NoModifier, q.x(), q.y());
                    }
                    QTimer::singleShot(300, &app, [&app, &tabs, out, probeOut]() mutable {
                        if (KTextEditor::View* v = tabs.activeView())
                            out += " afterPage=" + QByteArray::number(v->firstDisplayedLine());
                        out += "\n";
                        QFile f(QString::fromUtf8(probeOut));
                        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
                            f.write(out);
                        QCoreApplication::exit(0);
                    });
                });
            });
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_MMTRACK=<report.txt> scrolls the
    // view with the real arrow keys and logs, per step, what the VIEW says the
    // top line is vs what the MINIMAP was fed. Breaks the feed path if the
    // thumb does not follow the document.
    if (const QByteArray trackOut = qgetenv("CRT_KATE_MMTRACK"); !trackOut.isEmpty()) {
        QTimer::singleShot(900, &app, [&app, &tabs, &shell, &bridge, trackOut]() {
            if (KTextEditor::View* v = tabs.activeView()) {
                QString sample;
                for (int i = 0; i < 300; ++i)
                    sample += QStringLiteral("line %1 of the tracked document\n").arg(i * 8);
                v->document()->setText(sample);
            }
            if (auto* mb = shell.findChild<MenuBar*>())
                if (QAction* a = mb->findChild<QAction*>(QStringLiteral("actionViewMinimap")))
                    if (!a->isChecked())
                        a->trigger();

            auto snapshot = [&tabs, &shell]() {
                QByteArray s;
                KTextEditor::View* v = tabs.activeView();
                if (v) {
                    s += "viewTop=" + QByteArray::number(v->firstDisplayedLine())
                         + " viewCursor=" + QByteArray::number(v->cursorPosition().line());
                }
                if (QScrollBar* b = [&tabs]() -> QScrollBar* {
                        KTextEditor::View* vv = tabs.activeView();
                        if (!vv) return nullptr;
                        for (QScrollBar* c : vv->findChildren<QScrollBar*>())
                            if (c->orientation() == Qt::Vertical
                                && c->maximum() > c->minimum())
                                return c;
                        return nullptr;
                    }())
                    s += " bar=" + QByteArray::number(b->value()) + "/"
                         + QByteArray::number(b->maximum())
                         + " page=" + QByteArray::number(b->pageStep());
                if (Minimap* m = shell.minimap())
                    s += " mmFeedTopY=" + QByteArray::number(m->viewportRect().top())
                         + " mmFeedH=" + QByteArray::number(m->viewportRect().height());
                return s;
            };

            // One flat recursive lambda: each step sends arrow keys, snapshots
            // the view-vs-minimap state, then re-invokes itself after a delay.
            // Flat (not nested) so no lambda captures a reference to a local
            // that dies when an outer singleShot lambda returns.
            struct Step {
                std::function<void(int)> run;
            };
            auto step = std::make_shared<Step>();
            step->run = [step, &app, &tabs, snapshot, trackOut](int n) {
                QByteArray label = (n == 0)
                    ? QByteArrayLiteral("step0 (cursor=0, top)")
                    : QByteArrayLiteral("step") + QByteArray::number(n)
                          + (n == 1 ? QByteArrayLiteral(" (bar=mid)")
                                    : QByteArrayLiteral(" (bar=end)"));
                QByteArray line = label + ":" + snapshot() + "\n";
                QFile f(QString::fromUtf8(trackOut));
                if (f.open(QIODevice::Append)) f.write(line);
                if (n >= 2) {            // all three snapshots captured
                    QCoreApplication::exit(0);
                    return;
                }
                // Drive the real scrollbar: n==1 -> mid, n==2 -> end.
                if (KTextEditor::View* v = tabs.activeView()) {
                    for (QScrollBar* b : v->findChildren<QScrollBar*>())
                        if (b->orientation() == Qt::Vertical
                            && b->maximum() > b->minimum()) {
                            const int target = (n == 0) ? b->maximum() / 2
                                                        : b->maximum();
                            b->setValue(target);
                            break;
                        }
                }
                QTimer::singleShot(400, &app, [step, n] { step->run(n + 1); });
            };
            // Reset cursor to top so the bar starts at 0.
            if (KTextEditor::View* v = tabs.activeView())
                v->setCursorPosition(KTextEditor::Cursor(0, 0));
            QTimer::singleShot(500, &app, [step] { step->run(0); });
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_FILEDLG=open|save opens the TV
    // file dock at launch so CRT_KATE_SHOT can capture it composited INSIDE the
    // CRT frame - the proof that the dialog is drawn on the app's own surface
    // rather than in a separate native popup. Non-modal on purpose: the app has
    // to stay alive for the capture.
    if (const QByteArray which = qgetenv("CRT_KATE_FILEDLG"); !which.isEmpty()) {
        const bool save = (which == QByteArrayLiteral("save"));
        QTimer::singleShot(800, &app, [&shell, save, &recentFiles]() {
            TvFileDock::openOn(&shell, save ? TvFileDock::Save : TvFileDock::Open,
                               save ? QObject::tr("Save File As")
                                    : QObject::tr("Open File"),
                               QDir::currentPath(),
                               QStringLiteral("All files (*)"),
                               recentFiles.entries());
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_CLICKPROBE=dockok sends a
    // press+release through the bridge at the dock's OK plate (the old
    // dockhelp target went away with the Help plate, 2026-11-21). This host
    // has no pointer tool; the bridge IS the input, and the values match QML
    // exactly (press buttons=LeftButton, release buttons=NoButton).
    if (const QByteArray what = qgetenv("CRT_KATE_CLICKPROBE"); !what.isEmpty()) {
        QTimer::singleShot(1600, &app, [&app, &shell, &bridge, what]() {
            // Grab AFTER the release: a capture taken before the click proves
            // nothing (that mistake cost a whole round of false "it reverts").
            auto shotAfterRelease = [&shell, &app]() {
                const QByteArray out = qgetenv("CRT_KATE_CLICKSHOT");
                if (out.isEmpty())
                    return;
                QTimer::singleShot(400, &app, [&shell, &app, out]() {
                    shell.grab().save(QString::fromLocal8Bit(out));
                    QCoreApplication::quit();
                });
            };
            // The modal plate: CRT_KATE_MODAL shows a TvModal WITHOUT the round
            // loop, so clicking OK does not hide it and the capture shows the
            // plate's state right after the release.
            if (what == "modalok") {
                auto* modal = shell.findChild<TvModal*>();
                if (!modal)
                    return;
                auto* plate = modal->findChild<QPushButton*>(QStringLiteral("tvModalButton"));
                if (!plate)
                    return;
                const QPoint p = plate->mapTo(&shell, plate->rect().center());
                bridge.forwardMouseEvent(QEvent::MouseButtonPress, Qt::LeftButton,
                                         Qt::LeftButton, Qt::NoModifier, p.x(), p.y());
                QCoreApplication::processEvents();
                bridge.forwardMouseEvent(QEvent::MouseButtonRelease, Qt::LeftButton,
                                         Qt::NoButton, Qt::NoModifier, p.x(), p.y());
                QCoreApplication::processEvents();
                shotAfterRelease();
                return;
            }
            auto* dock = shell.findChild<TvFileDock*>();
            if (!dock)
                return;
            QRect target;
            if (what == "dockok")
                target = dock->okRect();
            else
                return;
            if (target.isNull())
                return;
            const QPoint p = dock->mapTo(&shell, target.center());
            bridge.forwardMouseEvent(QEvent::MouseButtonPress, Qt::LeftButton,
                                     Qt::LeftButton, Qt::NoModifier, p.x(), p.y());
            QCoreApplication::processEvents();
            bridge.forwardMouseEvent(QEvent::MouseButtonRelease, Qt::LeftButton,
                                     Qt::NoButton, Qt::NoModifier, p.x(), p.y());
            QCoreApplication::processEvents();
            shotAfterRelease();
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_TABLIST=1 clicks the ▼ tab-list
    // control through the bridge - the same path a real click takes - so the
    // dropdown can be captured without a pointer. Synthetic XTEST clicks cannot
    // reach the app's Xwayland surface from the relay shell, so this is the only
    // way to see the list open on screen.
    if (qEnvironmentVariableIsSet("CRT_KATE_TABLIST")) {
        QTimer::singleShot(1200, &app, [&shell, &bridge]() {
            TabStrip* s = shell.tabStrip();
            if (!s || s->width() <= 0)
                return;
            const QPoint p = s->mapTo(&shell, s->tabListRect().center());
            bridge.forwardMouseEvent(QEvent::MouseButtonPress, Qt::LeftButton,
                                     Qt::LeftButton, Qt::NoModifier, p.x(), p.y());
            bridge.forwardMouseEvent(QEvent::MouseButtonRelease, Qt::LeftButton,
                                     Qt::NoButton, Qt::NoModifier, p.x(), p.y());
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_STATUSHOVER=1 opens the doc-type
    // dropdown through the bridge (the SAME call QML makes from onPressed) and
    // then hovers a row in it, so the highlight can be captured with
    // CRT_KATE_SHOT. This host has no pointer tool, so this is the only way to
    // see hover behave on the real composited popup.
    if (qEnvironmentVariableIsSet("CRT_KATE_STATUSHOVER")) {
        // Open early enough that the hover lands BEFORE CRT_KATE_SHOT captures
        // (the shot fires at 1500 ms and exits).
        QTimer::singleShot(800, &app, [&app, &shell, &bridge]() {
            auto* sel = shell.findChild<StatusSelectors*>();
            if (!sel)
                return;
            const QPoint p = sel->mapTo(&shell, sel->docTypeCenter());
            bridge.forwardMouseEvent(QEvent::MouseButtonPress, Qt::LeftButton,
                                     Qt::LeftButton, Qt::NoModifier, p.x(), p.y());
            bridge.forwardMouseEvent(QEvent::MouseButtonRelease, Qt::LeftButton,
                                     Qt::NoButton, Qt::NoModifier, p.x(), p.y());
            QTimer::singleShot(300, &app, [&shell, &bridge]() {
                for (QWidget* w : bridge.registeredPopups()) {
                    if (!w || !w->isVisible())
                        continue;
                    // Top-level popup: convert through GLOBAL (mapTo(&shell) would
                    // add the popup's pos AND its parent widget's offsets).
                    const QPoint hp = shell.mapFromGlobal(w->mapToGlobal(QPoint(20, 60)));
                    bridge.forwardMouseEvent(QEvent::MouseMove, Qt::NoButton,
                                             Qt::NoButton, Qt::NoModifier, hp.x(), hp.y());
                    break;
                }
            });
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_SCROLL_PROBE=1 loads a long
    // document, drives the painted right-border bar and reports whether the
    // real KTextEditor view actually scrolled (firstDisplayedLine). This is the
    // only way to tell "signals are connected" apart from "the view scrolls".
    if (qEnvironmentVariableIsSet("CRT_KATE_SCROLL_PROBE")) {
        QTimer::singleShot(1200, &app, [&app, &shell, &tabs]() {
            if (auto* d = tabs.activeDocument()) {
                QStringList lines;
                for (int i = 0; i < 400; ++i)
                    lines << QStringLiteral("line %1").arg(i);
                d->setText(lines.join(QLatin1Char('\n')));
            }
            // No re-wire here on purpose: the probe must measure the SAME
            // wiring path the app uses (wireScrollbars at construction plus
            // on tab change). Re-wiring at probe time would hide a real
            // startup binding bug behind the dev aid.
            QTimer::singleShot(700, &app, [&app, &shell, &tabs]() {
                auto* v = tabs.activeView();
                auto* bar = shell.findChild<RightScrollBar*>(QStringLiteral("rightScrollBar"));
                QStringList bars;
                if (v) {
                    for (QScrollBar* b : v->findChildren<QScrollBar*>())
                        bars << QStringLiteral("%1/%2/%3..%4")
                                    .arg(QString::fromLatin1(b->metaObject()->className()))
                                    .arg(b->orientation() == Qt::Vertical ? "V" : "H")
                                    .arg(b->minimum()).arg(b->maximum());
                }
                const int before = v ? v->firstDisplayedLine() : -1;
                const int barMax = bar ? bar->maximum() : -1;
                if (bar)
                    bar->setValue(barMax / 2);
                QTimer::singleShot(500, &app, [&app, v, bar, before, barMax, bars]() {
                    qWarning("DIAG scroll before=%d after=%d barMax=%d barVal=%d bars=[%s]",
                             before, v ? v->firstDisplayedLine() : -1, barMax,
                             bar ? bar->value() : -1,
                             qPrintable(bars.join(QStringLiteral(", "))));
                    QCoreApplication::exit(0);
                });
            });
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_KEYPROBE=1 drives the SAME
    // bridge call QML makes for each key and reports what it did to the buffer,
    // the cursor and the bottom band. Synthetic XTEST keys cannot reach the
    // app's surface from the relay shell, so this is the only way to reproduce
    // "arrow keys / backspace do nothing" on this host.
    if (qEnvironmentVariableIsSet("CRT_KATE_KEYPROBE")) {
        QTimer::singleShot(1200, &app, [&app, &shell, &bridge, &tabs]() {
            auto* view = tabs.activeView();
            auto* doc = tabs.activeDocument();
            if (doc)
                doc->setText(QStringLiteral("alpha beta\ngamma delta"));
            if (view)
                view->setCursorPosition(KTextEditor::Cursor(0, 0));
            // Count the cursor moves so the report can show whether each key
            // actually moved the caret (and the band followed).
            auto* moved = new int(0);
            if (view)
                QObject::connect(view, &KTextEditor::View::cursorPositionChanged,
                                 &app, [moved](KTextEditor::View*, const KTextEditor::Cursor&) {
                                     ++*moved;
                                 });
            auto* seen = new int(0);
            if (view) {
                class KeyCounter : public QObject
                {
                public:
                    int* n;
                    bool eventFilter(QObject*, QEvent* ev) override
                    {
                        if (ev->type() == QEvent::KeyPress)
                            ++*n;
                        return false;
                    }
                };
                auto* kc = new KeyCounter;
                kc->n = seen;
                view->installEventFilter(kc);
            }
            auto report = [&tabs, &shell, seen, moved](const char* label) {
                auto* v = tabs.activeView();
                const KTextEditor::Cursor c =
                    v ? v->cursorPosition() : KTextEditor::Cursor(-1, -1);
                QString text = tabs.activeDocument() ? tabs.activeDocument()->text()
                                                     : QString();
                text.replace(QLatin1Char('\n'), QLatin1String("\\n"));
                auto* band = shell.bottomBand();
                std::fprintf(stderr,
                             "DIAG keyprobe %-10s cursor=%d:%d band=%s seen=%d moved=%d views=%d active=%d doc=[%s]\n",
                             label, c.line(), c.column(),
                             band ? band->cursorPosText().toUtf8().constData() : "<none>",
                             *seen, *moved, tabs.viewCount(), tabs.activeIndex(),
                             text.toUtf8().constData());
                std::fflush(stderr);
            };
            report("initial");
            // A real user clicks into the editor before typing. The bridge
            // moves focus on a synthesized press, so reproduce that too: the
            // startup state (nothing focused) is not the state the user is in.
            if (view && view->width() > 0 && view->height() > 0) {
                const QPoint p = view->mapTo(&shell, view->rect().center());
                bridge.forwardMouseEvent(QEvent::MouseButtonPress, Qt::LeftButton,
                                         Qt::LeftButton, Qt::NoModifier, p.x(), p.y());
                bridge.forwardMouseEvent(QEvent::MouseButtonRelease, Qt::NoButton,
                                         Qt::NoButton, Qt::NoModifier, p.x(), p.y());
                report("click");
            }
            struct KeyStep {
                int key;
                const char* label;
                const char* text;
            };
            const KeyStep steps[] = {
                { Qt::Key_Right, "Right", "" },
                { Qt::Key_Right, "Right2", "" },
                { Qt::Key_Down, "Down", "" },
                { Qt::Key_End, "End", "" },
                { Qt::Key_Backspace, "Backspace", "\b" },
                { Qt::Key_Delete, "Delete", "" },
                { Qt::Key_Left, "Left", "" },
                { Qt::Key_A, "A", "A" },
            };
            for (const KeyStep& k : steps) {
                bridge.forwardKeyEvent(QEvent::KeyPress, k.key, Qt::NoModifier,
                                       QString::fromUtf8(k.text));
                bridge.forwardKeyEvent(QEvent::KeyRelease, k.key, Qt::NoModifier,
                                       QString::fromUtf8(k.text));
                report(k.label);
            }
            QTimer::singleShot(300, &app, [&app]() { QCoreApplication::exit(0); });
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_SHOT=/tmp/x.png grabs the CRT
    // window after 1.5s and exits - used for headless visual verification.
    // Grabs via QQuickItem::grabToImage() on the EffectChain (full-window item).
    // NOTE: do NOT verify renders with QT_QPA_PLATFORM=offscreen — offscreen has
    // no GL, so Qt Quick falls back to the software backend where ShaderEffect
    // never compiles (status stays Uncompiled) and effects silently don't render.
    // Capture on a real display (DISPLAY/Wayland session) instead.
    if (const QByteArray shot = qgetenv("CRT_KATE_SHOT"); !shot.isEmpty()) {
        QTimer::singleShot(1500, &app, [&engine, shot, &app]() {
            if (auto* root = engine.rootObjects().value(0)) {
                // Grab the actual WINDOW pixels. grabToImage() on the CRT
                // chain item can come back black depending on the scene-graph
                // pass ordering; grabWindow() shows what the user really sees
                // (including composited popups).
                if (auto* win = qobject_cast<QQuickWindow*>(root)) {
                    win->grabWindow().save(QString::fromUtf8(shot));
                    QCoreApplication::exit(0);
                    return;
                }
                QQuickItem *chain = root->findChild<QQuickItem*>(
                    QStringLiteral("crtEffectChain"));
                if (chain) {
                    auto result = chain->grabToImage();
                    if (result) {
                        QObject::connect(result.data(), &QQuickItemGrabResult::ready, &app,
                                         [result, shot, &app]() {
                            result->saveToFile(QString::fromUtf8(shot));
                            QCoreApplication::exit(0);
                        });
                        return;
                    }
                }
            }
            QCoreApplication::exit(0);
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_OPENFILES_PROBE=<path> writes the
    // open tab set - "active=<i>" then one file URL per line - and quits through
    // the normal quit path. Default-app file opening lands in the tab set, and
    // main.cpp has no unit harness, so a scripted launch reads this to prove which
    // tabs a launch produced. CRT_KATE_OPENFILES_DELAY=<ms> waits that long first
    // (a hand-off needs time to arrive). Same family as CRT_KATE_PERSIST_READ.
    if (const QByteArray probeOut = qgetenv("CRT_KATE_OPENFILES_PROBE"); !probeOut.isEmpty()) {
        const int delay = qEnvironmentVariableIntValue("CRT_KATE_OPENFILES_DELAY");
        QTimer::singleShot(delay > 0 ? delay : 1500, &app, [&app, &tabs, probeOut]() {
            QByteArray s = "active=" + QByteArray::number(tabs.activeIndex()) + "\n";
            for (int i = 0; i < tabs.viewCount(); ++i)
                s += tabs.viewFileUrl(i).toString().toUtf8() + "\n";
            QFile f(QString::fromUtf8(probeOut));
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
                f.write(s);
            QCoreApplication::quit();
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_CLOSEPROBE=<report.txt> proves
    // the modified-close path end-to-end (Defect A / Task 6). It marks the
    // active document modified, closes its own QQuickWindow (which routes to
    // onClosing -> bridge.confirmClose() -> the funnel), then waits: if the
    // close funnel is correct the prompt is up and the app is STILL RUNNING
    // (blocked in TvModal::exec's nested loop) - so the report says "alive".
    // A clean close would exit first and the report is never written ("gone").
    // Same family as the other CRT_KATE_* probes; unset in normal runs.
    if (const QByteArray closeOut = qgetenv("CRT_KATE_CLOSEPROBE"); !closeOut.isEmpty()) {
        const int delay = qEnvironmentVariableIntValue("CRT_KATE_CLOSEPROBE_DELAY");
        const QByteArray choiceArg = qgetenv("CRT_KATE_CLOSEPROBE_CHOICE");
        QTimer::singleShot(delay > 0 ? delay : 1500, &app,
                           [&app, &tabs, closeOut, choiceArg, &shell, &engine, &bridge]() {
            if (KTextEditor::Document* d = tabs.activeDocument())
                d->setText(QStringLiteral("modified for close probe"));
            // Click the requested plate WHILE the funnel's nested loop runs -
            // what a real mouse click does. Scheduled BEFORE close() because
            // close() blocks inside the funnel until a plate is chosen. Default
            // "Cancel"; CRT_KATE_CLOSEPROBE_CHOICE picks "Save"/"Don't Save".
            QTimer::singleShot(700, &app, [&shell, choiceArg]() {
                auto* modal = shell.findChild<QuitConfirmModal*>();
                if (!modal)
                    return;   // no prompt: the funnel let the close straight through
                const QString want = QString::fromUtf8(
                    choiceArg.isEmpty() ? "Cancel" : choiceArg.constData());
                for (QPushButton* b : modal->findChildren<QPushButton*>())
                    if (b->text() == want) {
                        b->click();
                        return;
                    }
            });
            // Trigger the exit by either route: the window close (onClosing ->
            // confirmClose) or the File > Exit action. Both must land in the
            // SAME funnel - CRT_KATE_CLOSEPROBE_VIA=exit picks the menu path.
            //
            // The evidence timers are armed BEFORE the trigger: close() blocks
            // inside whatever dialog the funnel opens, so anything scheduled
            // after it would never run (and a Save-As parks the app in the
            // dock's nested loop, where these timers still fire).
            if (const QByteArray shot = qgetenv("CRT_KATE_CLOSEPROBE_SHOT"); !shot.isEmpty())
                QTimer::singleShot(1500, &app, [&bridge, shot] {
                    bridge.frame().save(QString::fromUtf8(shot));
                });
            QTimer::singleShot(1800, &app, [closeOut, &shell]() {
                QFile f(QString::fromUtf8(closeOut));
                if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                    // "alive" = the prompt blocked the close. WHICH dialog is up
                    // is part of the evidence (2026-11-29): the Save-As must be
                    // the app's own dock, a child of the shell, not a native
                    // QFileDialog in a top-level window of its own.
                    const bool dock = shell.findChild<TvFileDock*>() != nullptr;
                    bool nativeDialog = false;
                    for (QWidget* w : QApplication::topLevelWidgets())
                        if (w->isVisible() && w->inherits("QFileDialog"))
                            nativeDialog = true;
                    f.write(QStringLiteral("alive dock=%1 native=%2\n")
                                .arg(dock ? 1 : 0)
                                .arg(nativeDialog ? 1 : 0)
                                .toUtf8());
                    f.close();
                }
                QCoreApplication::exit(0);
            });
            if (qgetenv("CRT_KATE_CLOSEPROBE_VIA") == "exit") {
                auto* mb = shell.findChild<MenuBar*>();
                QAction* exitAction =
                    mb ? mb->findChild<QAction*>(QStringLiteral("actionFileExit")) : nullptr;
                if (exitAction)
                    exitAction->trigger();
            } else if (auto* win = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0))) {
                win->close();   // -> onClosing -> confirmClose() -> funnel
            }
        });
    }

    // Dev aid (unset in normal runs): CRT_KATE_GEOMPROBE=<report.txt> writes the
    // QML window's live width/height/x/y there, then quits through the normal
    // path (aboutToQuit -> CrtSettings::save -> the provider captures the same
    // geometry). Paired with tests/e2e-geometry.sh it proves a relaunch restores
    // the geometry the previous run left behind. Same family as the other
    // CRT_KATE_*_PROBE env vars.
    if (const QByteArray geomOut = qgetenv("CRT_KATE_GEOMPROBE"); !geomOut.isEmpty()) {
        const int delay = qEnvironmentVariableIntValue("CRT_KATE_GEOMPROBE_DELAY");
        QTimer::singleShot(delay > 0 ? delay : 1500, &app, [&app, &engine, geomOut]() {
            QByteArray s;
            if (auto* w = qobject_cast<QQuickWindow*>(engine.rootObjects().value(0)))
                s = QByteArray("w=") + QByteArray::number(w->width())
                    + " h=" + QByteArray::number(w->height())
                    + " x=" + QByteArray::number(w->x())
                    + " y=" + QByteArray::number(w->y());
            QFile f(QString::fromUtf8(geomOut));
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
                f.write(s + '\n');
            QCoreApplication::quit();
        });
    }

    return app.exec();
}