#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 2026-11-30: end-to-end check for window geometry persistence
# (Xadium: "it keeps opening up larger").
#
# main.cpp has no unit harness, so this drives the real binary in an isolated
# config dir and reads what the CRT_KATE_GEOMPROBE probe reports. Two promises:
#   1. a launch with NO saved geometry opens at the app's default (1280x800)
#   2. after a run quits, a relaunch restores the size/position that run left
#
# usage: e2e-geometry.sh <path-to-turbo-kate>
set -uo pipefail

BIN=${1:?usage: e2e-geometry.sh <path-to-turbo-kate>}
BIN=$(readlink -f "$BIN")
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

export QT_QPA_PLATFORM=offscreen
export XDG_CONFIG_HOME="$WORK/cfg"
export XDG_RUNTIME_DIR="$WORK/run"
mkdir -p "$XDG_RUNTIME_DIR" "$XDG_CONFIG_HOME/CRT-Kate"
chmod 700 "$XDG_RUNTIME_DIR"

fail() { echo "FAIL: $1"; exit 1; }

# Launch, let the GEOMPROBE dump the live window geometry, quit.
geom_run() {   # $1 = delay ms
    local delayms=$1
    local out="$WORK/geom.txt"
    rm -f "$out"
    CRT_KATE_GEOMPROBE="$out" CRT_KATE_GEOMPROBE_DELAY="$delayms" \
        timeout 30 "$BIN" >/dev/null 2>&1
    cat "$out" 2>/dev/null
}

# ---- 1. fresh launch: default size, no saved geometry ----------------------
OUT=$(geom_run 1500)
[ -n "$OUT" ] || fail "fresh start: the probe wrote nothing (app did not run?)"
grep -qE 'w=1280' <<<"$OUT" || fail "fresh start: not the default 1280 wide (got: $OUT)"
grep -qE 'h=800'  <<<"$OUT" || fail "fresh start: not the default 800 tall (got: $OUT)"
echo "PASS: a fresh launch opens at the default 1280x800"

# ---- 2. relaunch restores whatever the previous run left --------------------
# Seed a distinctive geometry into the store (what a resized+moved window would
# have saved), then a fresh launch must restore it.
CFG="$XDG_CONFIG_HOME/CRT-Kate/crt.ini"
mkdir -p "$(dirname "$CFG")"
cat > "$CFG" <<'EOF'
[crt]
hasWindowGeometry=true
windowWidth=1024
windowHeight=700
windowX=111
windowY=222
EOF
OUT=$(geom_run 1500)
[ -n "$OUT" ] || fail "restore: the probe wrote nothing"
grep -qE 'w=1024' <<<"$OUT" || fail "restore: width not restored (got: $OUT)"
grep -qE 'h=700'  <<<"$OUT" || fail "restore: height not restored (got: $OUT)"
echo "PASS: a relaunch restores the saved window size"

# ---- 3. off-screen position is dropped, size kept --------------------------
# A position far beyond any screen must not be restored (the window would open
# out of view); the size still is.
cat > "$CFG" <<'EOF'
[crt]
hasWindowGeometry=true
windowWidth=960
windowHeight=640
windowX=100000
windowY=100000
EOF
OUT=$(geom_run 1500)
[ -n "$OUT" ] || fail "offscreen: the probe wrote nothing"
grep -qE 'w=960' <<<"$OUT" || fail "offscreen: size not kept (got: $OUT)"
# The position must NOT be the off-screen value we seeded (100000); the WM then
# places the window itself (observed x=2 y=2 here), so assert the saved value is
# gone rather than pinning the compositor's choice.
if grep -qE 'x=100000' <<<"$OUT"; then
    fail "offscreen: position was restored (got: $OUT)"
fi
echo "PASS: an off-screen position is dropped but the size is kept"

# ---- 4. a placement the platform REFUSES must not overwrite the store ------
# Wayland gives a client no way to choose where a toplevel opens (xdg_toplevel
# has no placement request), so setX/setY is ignored and the window reports the
# compositor's own choice - typically the top-left 0,0. save() must keep the
# position the user chose instead of persisting that 0,0 over it. The SIZE is
# still updated: every platform honors it.
cat > "$CFG" <<'EOF'
[crt]
hasWindowGeometry=true
windowWidth=1024
windowHeight=700
windowX=111
windowY=222
EOF
geom_run 1500 >/dev/null   # run, then quit: aboutToQuit -> CrtSettings::save()
[ -f "$CFG" ] || fail "refused: the app never wrote the store"
grep -qE '^windowX=111$' "$CFG" \
    || fail "refused: stored windowX was clobbered (got: $(grep windowX "$CFG"))"
grep -qE '^windowY=222$' "$CFG" \
    || fail "refused: stored windowY was clobbered (got: $(grep windowY "$CFG"))"
grep -qE '^hasWindowGeometry=true$' "$CFG" \
    || fail "refused: hasWindowGeometry flag lost"
echo "PASS: a refused placement does not overwrite the stored position"

echo "ALL PASS"
