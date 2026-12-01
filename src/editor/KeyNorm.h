// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QKeySequence>
#include <Qt>

// Qt's shortcut matcher treats a keypad press as the same shortcut as its
// plain twin: with NumLock OFF the keypad arrows still move the caret, and
// Ctrl+Num+Left is still Ctrl+Left. QKeySequence equality does NOT - "Left" !=
// "Num+Left" (measured 2026-11-30: raw 16777234 vs 553648146). Anything that
// dispatches a keystroke to an action by sequence must normalize both sides
// the same way, or a keypad key simply never matches anything and the press is
// swallowed by the widget.
//
// This lives here, not on the bridge: the bridge (crt-bridge) and the editor
// (crt-editor) both need it and must not depend on each other, so it is a
// header-only free function both can include.
//
// The bridge hands over a raw key code + a modifier mask (two arguments).
inline QKeySequence normalizeKeySequence(int key, int modifiers)
{
    const int mods =
        static_cast<int>(modifiers) & ~static_cast<int>(Qt::KeypadModifier);
    return QKeySequence(static_cast<Qt::Key>(key) | static_cast<Qt::KeyboardModifiers>(mods));
}

// The same normalization for a sequence Qt already built (the common case): the
// key code and its modifiers are PACKED into one int, so this masks only the
// KeypadModifier bit out - the other modifiers (Ctrl/Shift/Alt) are part of the
// chord and must survive. Passing a packed seq[0] as the "key" argument to the
// function above re-ORs KeypadModifier back in and the match silently fails
// again, so use this one for a QKeySequence.
//
// NOTE: Qt::KeyboardModifierMask does NOT cover KeypadModifier (0x20000000) in
// Qt6 - masking with ~KeyboardModifierMask left a bogus key code (observed:
// want=0x1000003, i.e. Backspace, instead of 0x1000014, Right).
inline int normalizeKey(const QKeySequence& seq)
{
    if (seq.isEmpty())
        return 0;
    // seq[0] is a QKeyCombination; calling int() on it is deprecated in Qt6,
    // so take the int directly and mask in the usual way.
    const int packed = static_cast<int>(seq[0]);
    return packed & ~static_cast<int>(Qt::KeypadModifier);
}
