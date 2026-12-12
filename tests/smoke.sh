#!/usr/bin/env bash
# Headless smoke test for qtwm's window handling under Xvfb.
# Needs: Xvfb xterm xdotool xprop xwininfo wmctrl (tint2 optional, for the panel check).
# Usage: tests/smoke.sh [path/to/qtwm] [display-number]
set -u

QTWM=${1:-./build/qtwm}
DNUM=${2:-57}
export DISPLAY=:$DNUM
LOG=$(mktemp /tmp/qtwm-smoke.XXXXXX.log)
SHOTS=$(mktemp -d /tmp/qtwm-smoke-shots.XXXXXX)
PASS=0
FAIL=0
PIDS=()

ok()   { echo "PASS  $1"; PASS=$((PASS + 1)); }
bad()  { echo "FAIL  $1"; FAIL=$((FAIL + 1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
cleanup() { for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null; done; wait 2>/dev/null; }
trap cleanup EXIT

for t in Xvfb xdpyinfo xterm xdotool xprop xwininfo wmctrl; do
    command -v "$t" >/dev/null || { echo "missing tool: $t"; exit 2; }
done
[ -x "$QTWM" ] || { echo "qtwm binary not found at $QTWM (build first)"; exit 2; }

# Wait up to $2 seconds for a command to succeed.
waitfor() { local i; for ((i = 0; i < $2 * 5; i++)); do eval "$1" && return 0; sleep 0.2; done; return 1; }

Xvfb "$DISPLAY" -noreset -screen 0 1280x800x24 >/dev/null 2>&1 & PIDS+=($!)
waitfor "xdpyinfo >/dev/null 2>&1" 10 || { echo "Xvfb did not start on $DISPLAY"; exit 2; }
QTWM_LOG=$LOG QTWM_SHOTS=$SHOTS QTWM_TERMINAL="xterm -T launched -e sleep 600" "$QTWM" >/dev/null 2>&1 & WMPID=$!; PIDS+=($WMPID)
waitfor "wmctrl -m >/dev/null 2>&1" 15

# Helpers: window id by title, a property's value, active window, whether a window is viewable.
wid()     { timeout 10 xdotool search --sync --limit 1 --name "^$1\$" 2>/dev/null | head -1; }
prop()    { xprop -id "$1" "$2" 2>/dev/null; }
rootprop(){ xprop -root "$1" 2>/dev/null; }
active()  { printf '%d' "$(rootprop _NET_ACTIVE_WINDOW | awk '{print $NF}')" 2>/dev/null; }
viewable(){ xwininfo -id "$1" 2>/dev/null | grep -q 'Map State: IsViewable'; }
wmstate() { prop "$1" WM_STATE | awk '/window state/ {print $3}'; }
width()   { xwininfo -id "$1" | awk '/Width:/ {print $2}'; }

check "qtwm is running and EWMH-detectable" "wmctrl -m | grep -q 'Name: qtwm'"
check "qtwm owns the WM_S0 manager selection" "grep -q 'WM_S0 selection owned' $LOG"
check "desktop background pixmap is published (_XROOTPMAP_ID)" "rootprop _XROOTPMAP_ID | grep -q 'pixmap id # 0x'"

xterm -T one -geometry 70x16+60+60 -e sleep 600 & PIDS+=($!)
ONE=$(wid one); sleep 0.6
[ -n "$ONE" ] || { bad "first xterm appeared"; exit 1; }
xterm -T two -geometry 70x16+300+200 -e sleep 600 & PIDS+=($!)
TWO=$(wid two); sleep 0.6
[ -n "$TWO" ] || { bad "second xterm appeared"; exit 1; }

check "both xterms managed (_NET_CLIENT_LIST)" "[ \$(rootprop _NET_CLIENT_LIST | grep -o 0x | wc -l) -ge 2 ]"
check "_NET_CLIENT_LIST_STACKING published" "rootprop _NET_CLIENT_LIST_STACKING | grep -q 0x"
check "WM_STATE is Normal on a new window" "[ \"\$(wmstate $TWO)\" = Normal ]"
check "newest window is active" "[ \$(active) -eq $TWO ]"
check "_NET_WM_STATE_FOCUSED on the active window" "prop $TWO _NET_WM_STATE | grep -q FOCUSED"
check "size hints read (xterm resize steps)" "grep -q 'title=\"one\".*inc=[2-9][0-9]*x[1-9]' $LOG"

# Minimize through the ICCCM request an app's minimize button sends.
xdotool windowminimize "$TWO"; sleep 0.6
check "minimize: WM_STATE Iconic" "[ \"\$(wmstate $TWO)\" = Iconic ]"
check "minimize: _NET_WM_STATE_HIDDEN set" "prop $TWO _NET_WM_STATE | grep -q HIDDEN"
check "minimize: client unmapped" "! viewable $TWO"
check "minimize: focus fell back to the other window" "[ \$(active) -eq $ONE ]"
check "minimize: still in _NET_CLIENT_LIST" "rootprop _NET_CLIENT_LIST | grep -qi \$(printf '0x%x' $TWO)"

wmctrl -i -a "$TWO"; sleep 0.6
check "restore via _NET_ACTIVE_WINDOW" "[ \"\$(wmstate $TWO)\" = Normal ] && viewable $TWO && [ \$(active) -eq $TWO ]"

# Keyboard.
xdotool key super+Up; sleep 0.5
check "Super+Up maximizes" "prop $TWO _NET_WM_STATE | grep -q MAXIMIZED_VERT"
xdotool key super+Up; sleep 0.5
check "Super+Up again restores" "! prop $TWO _NET_WM_STATE | grep -q MAXIMIZED"
xdotool key super+Left; sleep 0.5
check "Super+Left snaps to half the screen" "grep -q 'snap 0x.* left' $LOG"
xdotool key super+Down; sleep 0.5
check "Super+Down unsnaps (does not minimize)" "[ \"\$(wmstate $TWO)\" = Normal ]"
xdotool key super+f; sleep 0.5
check "Super+F goes fullscreen" "prop $TWO _NET_WM_STATE | grep -q FULLSCREEN"
xdotool key super+Down; sleep 0.5
check "Super+Down leaves fullscreen" "! prop $TWO _NET_WM_STATE | grep -q FULLSCREEN"

xdotool keydown alt key Tab keyup alt; sleep 0.6
check "Alt+Tab switches to the previous window" "[ \$(active) -eq $ONE ]"
xdotool keydown alt key Tab keyup alt; sleep 0.6
check "Alt+Tab again switches back" "[ \$(active) -eq $TWO ]"

xdotool key super+Return; sleep 1.5
check "Super+Return starts a terminal" "xdotool search --name '^launched\$' >/dev/null"

# Size hints on resize requests: xterm's width must stay base + n*inc, so +3 px rounds back down.
xdotool windowsize "$ONE" 503 212; sleep 0.5
W1=$(width "$ONE")
check "ConfigureRequest resizes the client" "[ \"$W1\" -ne 424 ]"
xdotool windowsize "$ONE" $((W1 + 3)) 212; sleep 0.5
check "ConfigureRequest honors resize steps" "[ \$(width $ONE) -eq $W1 ]"
wmctrl -i -r "$ONE" -e 0,-1,-1,$((W1 + 63)),-1; sleep 0.5
W2=$(width "$ONE")
check "_NET_MOVERESIZE_WINDOW resizes in whole steps" "[ $W2 -gt $W1 ] && [ \$(( (W2 - W1) % 6 )) -eq 0 ]"

# Panel struts, if tint2 is available.
if command -v tint2 >/dev/null; then
    tint2 >/dev/null 2>&1 & PIDS+=($!); sleep 2
    check "panel strut shrinks _NET_WORKAREA" "! rootprop _NET_WORKAREA | grep -q '0, 0, 1280, 800\$'"
else
    echo "SKIP  panel strut (tint2 not installed)"
fi

# Screenshots: Print is the whole screen, Alt+Print the active window with its frame.
pngsize() { od -An -tu1 -j16 -N8 "$1" | awk '{printf "%dx%d", $1*16777216+$2*65536+$3*256+$4, $5*16777216+$6*65536+$7*256+$8}'; }
xdotool key Print
shotsize() { local f; f=$(ls $SHOTS/$1 2>/dev/null | head -1); [ -n "$f" ] && pngsize "$f"; }
check "Print saves a screenshot of the whole screen" "waitfor '[ \"\$(shotsize \"qtwm-*[0-9].png\")\" = 1280x800 ]' 5"
wmctrl -i -a "$ONE"; sleep 0.4
FW=$(xwininfo -id "$(xwininfo -id "$ONE" -tree | awk '/Parent window id:/ {print $4}')" | awk '/Width:/{w=$2} /Height:/{h=$2} END{print w "x" h}')
xdotool key alt+Print
check "Alt+Print saves the active window with its frame ($FW)" "waitfor '[ \"\$(shotsize \"*-xterm.png\")\" = $FW ]' 5"

# Close.
wmctrl -i -a "$ONE"; sleep 0.4
xdotool key alt+F4; sleep 0.8
check "Alt+F4 closes the active window" "! xdotool search --name '^one\$' >/dev/null"

# Save set: killing qtwm leaves clients running and back on the root window.
kill "$WMPID"; sleep 0.8
check "clients survive a qtwm exit" "xdotool search --name '^two\$' >/dev/null"

echo
rm -rf -- "$SHOTS"
echo "$PASS passed, $FAIL failed. Log: $LOG"
[ "$FAIL" -eq 0 ]
