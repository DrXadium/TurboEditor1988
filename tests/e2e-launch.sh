#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# 2026-11-27: end-to-end check for default-app file opening.
#
# main.cpp has no unit harness, so this drives the real binary in an isolated
# config AND runtime dir (its own socket, so it can never reach the editor you
# have open) and reads what it reports through CRT_KATE_OPENFILES_PROBE.
#
# Three promises, in the order the user asked for them:
#   1. a file on the command line is ADDED to the restored session
#   2. a file already in the session is SWITCHED TO, not duplicated
#   3. a second launch hands its file to the running instance
#
# usage: e2e-launch.sh <path-to-turbo-kate>
set -uo pipefail

BIN=${1:?usage: e2e-launch.sh <path-to-turbo-kate>}
BIN=$(readlink -f "$BIN")
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

export QT_QPA_PLATFORM=offscreen
export XDG_CONFIG_HOME="$WORK/cfg"
export XDG_RUNTIME_DIR="$WORK/run"
mkdir -p "$XDG_RUNTIME_DIR" "$XDG_CONFIG_HOME/CRT-Kate/sessions" "$WORK/docs"
chmod 700 "$XDG_RUNTIME_DIR"

KEEP="$WORK/docs/keep.html"
A="$WORK/docs/a.html"
B="$WORK/docs/b.html"
printf '<html>keep</html>\n' > "$KEEP"
printf '<html>a</html>\n'    > "$A"
printf '<html>b</html>\n'    > "$B"

fail() { echo "FAIL: $1"; exit 1; }

# The restored session: exactly one file, keep.html.
seed_session() {
    cat > "$XDG_CONFIG_HOME/CRT-Kate/sessions/last.json" <<EOF
{"entries":[{"fileUrl":"file://$KEEP","line":0,"column":0,"activeIndex":0}]}
EOF
    printf 'last' > "$XDG_CONFIG_HOME/CRT-Kate/sessions/last-session"
}

probe_run() {   # $1 = delay ms, rest = app args; echoes the probe output
    local delayms=$1; shift
    local out="$WORK/probe.txt"
    rm -f "$out"
    CRT_KATE_OPENFILES_PROBE="$out" CRT_KATE_OPENFILES_DELAY="$delayms" \
        timeout 30 "$BIN" "$@" >/dev/null 2>&1
    cat "$out" 2>/dev/null
}

# ---- 1. command line + session restore -------------------------------------
seed_session
OUT=$(probe_run 1200 "$A")
[ -n "$OUT" ] || fail "cold start: the probe wrote nothing (app did not run?)"
grep -qF "keep.html" <<<"$OUT" || fail "cold start: the restored session was not restored"
grep -qF "a.html"    <<<"$OUT" || fail "cold start: the command-line file was not opened"
echo "PASS: cold start adds the file to the restored session"

# ---- 2. already open -> switch, never duplicate ----------------------------
seed_session
OUT=$(probe_run 1200 "$KEEP")
[ -n "$OUT" ] || fail "already-open: the probe wrote nothing"
COUNT=$(grep -cF "keep.html" <<<"$OUT")
[ "$COUNT" = "1" ] || fail "already-open: keep.html appears $COUNT times (want 1)"
echo "PASS: a file already in the session is switched to, not duplicated"

# ---- 3. hand-off to the running instance ----------------------------------
seed_session
OUT="$WORK/probe2.txt"
rm -f "$OUT"
CRT_KATE_OPENFILES_PROBE="$OUT" CRT_KATE_OPENFILES_DELAY=6000 \
    "$BIN" >/dev/null 2>&1 &
PRIMARY=$!
sleep 3
# Second launch: must deliver and exit on its own, quickly.
timeout 10 "$BIN" "$B" >/dev/null 2>&1
SECOND=$?
[ "$SECOND" = "0" ] || fail "hand-off: the second launch exited $SECOND (want 0 - it should deliver and leave)"
# The short-lived process must NOT have rewritten the session on its way out: if
# aboutToQuit ran there, last.json would now describe its (empty) tab set and the
# next launch would restore nothing. Checked BEFORE the primary quits.
grep -qF "keep.html" "$XDG_CONFIG_HOME/CRT-Kate/sessions/last.json" \
    || fail "hand-off: the second launch overwrote the session on exit"
echo "PASS: the hand-off launch leaves the session untouched"
wait "$PRIMARY" 2>/dev/null
RES=$(cat "$OUT" 2>/dev/null)
[ -n "$RES" ] || fail "hand-off: the primary wrote no probe output"
grep -qF "b.html" <<<"$RES" || fail "hand-off: the running instance never received b.html"
echo "PASS: hand-off reaches the running window"

echo "ALL PASS"
