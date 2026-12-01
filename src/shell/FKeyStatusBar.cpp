// SPDX-License-Identifier: GPL-3.0-or-later
#include "FKeyStatusBar.h"
#include <QLabel>
#include <QPainter>
#include <QRegularExpression>

namespace {
// Turbo Vision status line rich text: key names red (#AA0000), words black.
// The status text is a fixed ASCII literal, so no HTML escaping is needed.
QString tvRich(const QString& text)
{
    static const QRegularExpression keyRe(
        QStringLiteral("\\b(F\\d{1,2}|Ctrl\\+?[A-Za-z0-9]+)\\b"));
    QString html;
    int last = 0;
    auto it = keyRe.globalMatch(text);
    while (it.hasNext()) {
        const auto m = it.next();
        html += QStringLiteral("<span style=\"color:#000000;\">")
              + text.mid(last, m.capturedStart() - last) + QStringLiteral("</span>");
        html += QStringLiteral("<span style=\"color:#AA0000;\">")
              + m.captured() + QStringLiteral("</span>");
        last = m.capturedEnd();
    }
    html += QStringLiteral("<span style=\"color:#000000;\">")
          + text.mid(last) + QStringLiteral("</span>");
    return html;
}
const QColor kBarGray(0xAA, 0xAA, 0xAA);
} // namespace

FKeyStatusBar::FKeyStatusBar(QWidget* parent) : QStatusBar(parent)
{
    setObjectName("fkeyStatusBar");
    setAutoFillBackground(false);   // paintEvent draws the gray bar itself
    // Spec 7: flat solid gray row across the full width — no resize grip
    // (its default blue handle broke the flat fill at the right edge).
    setSizeGripEnabled(false);
    // Seed a zeroed count line so the bar is never blank; the composition
    // root overwrites it with real counts.
    setCounts(0, 0);
}

void FKeyStatusBar::ensureLabel()
{
    QLabel* lab = findChild<QLabel*>(QStringLiteral("fkeyLabel"));
    if (lab)
        return;
    lab = new QLabel(this);
    lab->setObjectName(QStringLiteral("fkeyLabel"));
    lab->setTextFormat(Qt::RichText);
    lab->setAutoFillBackground(false);
    lab->setAttribute(Qt::WA_TranslucentBackground, true);
    // Transparent label background: the app-wide QWidget rule gives labels
    // a window-blue base that would otherwise paint over the gray bar.
    lab->setStyleSheet(QStringLiteral("QLabel { background: transparent; }"));
    // Left margin so the line's first ink sits near column 12 (spec 7: x≈8..24),
    // not flush against the window edge.
    lab->setContentsMargins(12, 0, 0, 0);
    // The stretch-1 slot is far wider than the line: without a left alignment
    // the count would float centered, not start at column 12.
    lab->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    // The hint may be an arbitrarily long file path. A QLabel's default
    // minimumSizeHint is as wide as its TEXT, QStatusBar sizes its row from
    // that, and the WINDOW's minimum width then follows the row - so a long
    // path made the shell unable to shrink below the path's width, squeezing
    // the editor (reported 2026-11-29: minimum width 270 -> 1590). Decouple the
    // label's minimum from its content: it may be as narrow as the bar gives it
    // (it still gets the whole stretch-1 slot to paint in), so the text is
    // displayed - clipped when the row is short - but never forces a wider
    // window. Wrapping is off (one line, as the status bar has always been).
    lab->setWordWrap(false);
    lab->setMinimumWidth(0);
    lab->setMaximumWidth(QWIDGETSIZE_MAX);   // no fixed cap: take the slot
    lab->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    addWidget(lab, 1);
}

void FKeyStatusBar::refreshLabel()
{
    ensureLabel();
    QLabel* lab = findChild<QLabel*>(QStringLiteral("fkeyLabel"));
    if (!lab)
        return;
    const QString text = displayedText();
    // The count line arrives as explicit rich HTML (labels black, values
    // red); tvRich() would re-wrap it and only knows how to RED key names.
    // The context hint is plain text and still needs that treatment - and it
    // is the first USER-SUPPLIED string this label renders (a file path since
    // 2026-11-29), so it is escaped first: a path may contain &, < or >, which
    // the rich-text engine would otherwise read as an entity or markup.
    //
    // ...except it may not fit. The label's minimum is deliberately decoupled
    // from its content (see ensureLabel()), so a path wider than the row is
    // cut mid-character by the paint, which reads as an accident. ELIDE
    // instead: elidedText() marks the cut with an ellipsis, so the line ends
    // "…Cressida-OMA.txt" and the truncation is visibly deliberate. The
    // substitution happens BEFORE escaping, so the markup tvRich() builds is
    // never cut (a severed <span> would not render). width = contents rect
    // minus the 12px left margin the label carries, i.e. the exact span it
    // paints into; <= 0 means the bar has not been laid out yet, so the full
    // text goes out and the next resize re-elides (see resizeEvent()).
    QString shown = text;
    if (!text.startsWith(QLatin1Char('<'))) {
        const int avail = lab->contentsRect().width() - lab->contentsMargins().left();
        if (avail > 0) {
            const QFontMetrics fm(lab->font());
            if (fm.horizontalAdvance(shown) > avail)
                shown = fm.elidedText(shown, Qt::ElideRight, avail);
        }
    }
    lab->setText(shown.startsWith(QLatin1Char('<')) ? shown : tvRich(shown.toHtmlEscaped()));
}

// Elision is a function of the width, so a resize has to recompute it:
// widening the bar must bring the whole path back, narrowing must re-cut it.
// No loop guard is needed: setText() on the child label does not resize this
// bar (it only relayouts the child), so this cannot re-enter itself.
void FKeyStatusBar::resizeEvent(QResizeEvent* ev)
{
    QStatusBar::resizeEvent(ev);
    refreshLabel();
}

// The count line, exactly as the spec pins it: black label, red value, two
// spaces between the two pairs (echoing the old F-key rhythm).
QString FKeyStatusBar::countLine(qint64 words, qint64 chars)
{
    const QString black = QStringLiteral("<span style=\"color:#000000;\">");
    const QString red = QStringLiteral("<span style=\"color:#AA0000;\">");
    const QString close = QStringLiteral("</span>");
    return black + QObject::tr("Word Count:") + close + QLatin1Char(' ') + red
           + QString::number(words) + close + QStringLiteral("  ") + black
           + QObject::tr("Character Count:") + close + QLatin1Char(' ') + red
           + QString::number(chars) + close;
}

// Words = maximal runs of non-whitespace. Counting \S+ runs (rather than
// splitting on a single separator) is what makes tabs, CRLF and repeated blank
// lines behave, and an all-whitespace document yields zero runs -> 0 words.
qint64 FKeyStatusBar::wordCount(const QString& text)
{
    static const QRegularExpression wordRe(QStringLiteral("\\S+"));
    qint64 n = 0;
    auto it = wordRe.globalMatch(text);
    while (it.hasNext()) {
        it.next();
        ++n;
    }
    return n;
}

void FKeyStatusBar::setCounts(qint64 words, qint64 chars)
{
    m_text = countLine(words, chars);
    refreshLabel();
}

// The four indicators sit on the right of the row, after the F-key label.
// Added as a status-bar widget with stretch 0 so the F-key label (stretch 1)
// keeps the leftover space and elides first on narrow windows.
void FKeyStatusBar::setStatusSelectors(QWidget* selectors)
{
    if (m_selectors == selectors)
        return;
    if (m_selectors)
        removeWidget(m_selectors);
    m_selectors = selectors;
    if (m_selectors) {
        m_selectors->show();   // offscreen render skips hidden children
        addWidget(m_selectors, 0);
    }
}

// Spec 7: while a dropdown is open the status line is REPLACED by a context
// hint for the highlighted item: "F1" red, " Help " black, a black "│", then
// the hint text in black.
void FKeyStatusBar::setContextHint(const QString& hint)
{
    m_hintActive = true;
    m_hint = QStringLiteral("F1 Help \u2502 ") + hint;
    // While the hint is up the four indicators step aside (they share the same
    // real estate and the hint replaces the whole row's content, spec 7).
    if (m_selectors)
        m_selectors->hide();
    refreshLabel();
}

void FKeyStatusBar::clearContextHint()
{
    if (!m_hintActive)
        return;
    m_hintActive = false;
    m_hint.clear();
    if (m_selectors)
        m_selectors->show();
    refreshLabel();
}

// Explicitly fill the status bar TV light-gray (palette alone was being
// overridden by the app-wide window-blue QWidget rule).
void FKeyStatusBar::paintEvent(QPaintEvent* ev)
{
    QPainter p(this);
    p.fillRect(rect(), kBarGray);
    QStatusBar::paintEvent(ev);
}
