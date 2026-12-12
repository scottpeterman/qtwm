#!/usr/bin/env bash
# Frame buttons in every frame style, clicked for real under Xvfb.
# Needs: Xvfb xterm xdotool xprop xwininfo wmctrl ImageMagick (import, compare).
# Usage: tests/buttons.sh [path/to/qtwm] [display-number] [style...]
#
# Per style: hovering a button repaints it; minimize iconifies (wmctrl restores); maximize fills the
# screen and the same button restores the old geometry; double-clicking the frame maximizes and
# restores (a porthole comes back as a porthole); close closes the window.
# Button positions come from qtwm's log ("buttons 0x... frame=WxH+X+Y close=x,y,w,h ...").
set -u

QTWM=${1:-./build/qtwm}
DNUM=${2:-60}
shift 2 2>/dev/null
export DISPLAY=:$DNUM
OUT=$(mktemp -d /tmp/qtwm-buttons.XXXXXX)
PASS=0
FAIL=0
PIDS=()

ok()    { echo "PASS  $1"; PASS=$((PASS + 1)); }
bad()   { echo "FAIL  $1"; FAIL=$((FAIL + 1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
cleanup() { for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null; done; wait 2>/dev/null; }
trap cleanup EXIT

for t in Xvfb xdpyinfo xterm xdotool xprop xwininfo wmctrl import compare; do
    command -v "$t" >/dev/null || { echo "missing tool: $t"; exit 2; }
done
[ -x "$QTWM" ] || { echo "qtwm binary not found at $QTWM (build first)"; exit 2; }

waitfor() { local i; for ((i = 0; i < $2 * 5; i++)); do eval "$1" && return 0; sleep 0.2; done; return 1; }
wmstate() { xprop -id "$1" WM_STATE 2>/dev/null | awk '/window state/ {print $3}'; }
netstate() { xprop -id "$1" _NET_WM_STATE 2>/dev/null; }

STYLES=("$@")
[ ${#STYLES[@]} -gt 0 ] || mapfile -t STYLES < <("$QTWM" --list-styles)

# Latest logged button line for the client: sets FX FY FW FH and BTN_<name>="x,y,w,h" (frame-relative).
LOG=
readbuttons() {
    local line; line=$(grep "buttons $HEX " "$LOG" | tail -1)
    [ -n "$line" ] || return 1
    read -r FW FH FX FY < <(sed -E 's/.* frame=([0-9]+)x([0-9]+)\+([0-9-]+)\+([0-9-]+).*/\1 \2 \3 \4/' <<<"$line")
    BTN_close=$(grep -oE 'close=[0-9,]+' <<<"$line" | cut -d= -f2)
    BTN_minimize=$(grep -oE 'minimize=[0-9,]+' <<<"$line" | cut -d= -f2)
    BTN_maximize=$(grep -oE 'maximize=[0-9,]+' <<<"$line" | cut -d= -f2)
    STYLE_NOW=$(grep -oE 'style=[a-z]+' <<<"$line" | cut -d= -f2)
}
# Absolute center of a button: center <name>  -> CX CY
center() {
    local box="BTN_$1" bx by bw bh
    IFS=, read -r bx by bw bh <<<"${!box}"
    CX=$((FX + bx + bw / 2)); CY=$((FY + by + bh / 2))
}
click() { center "$1"; xdotool mousemove "$CX" "$CY" sleep 0.15 click 1; }
# A point on the frame that moves the window: the title bar, or the upper rim of a square frame.
grabpoint() { GX=$((FX + FW / 2)); if [ "$FW" = "$FH" ]; then GY=$((FY + 40)); else GY=$((FY + 12)); fi; }

for STYLE in "${STYLES[@]}"; do
    echo "== $STYLE"
    waitfor "[ ! -e /tmp/.X$DNUM-lock ]" 10 || { echo "display $DISPLAY is in use"; exit 2; }
    Xvfb "$DISPLAY" -noreset -screen 0 1280x800x24 >/dev/null 2>&1 & XVFB=$!; PIDS+=($XVFB)
    waitfor "xdpyinfo >/dev/null 2>&1" 10 || { echo "Xvfb did not start"; exit 2; }
    LOG=$OUT/$STYLE.log
    QTWM_FRAME_STYLE=$STYLE QTWM_LOG=$LOG HOME=$OUT/home "$QTWM" >/dev/null 2>&1 & WM=$!; PIDS+=($WM)
    waitfor "wmctrl -m >/dev/null 2>&1" 15 || { bad "$STYLE: qtwm started"; kill $XVFB; wait $XVFB; continue; }

    xterm -T btn -geometry 60x14+200+150 -e sleep 600 & XT=$!; PIDS+=($XT)
    W=$(timeout 10 xdotool search --sync --limit 1 --name '^btn$' | head -1)
    HEX=$(printf '0x%x' "$W")
    sleep 0.8
    check "$STYLE: button boxes logged" "readbuttons"
    START="${FW}x${FH}+${FX}+${FY}"

    # Hover: the button repaints when the pointer is over it.
    center close
    xdotool mousemove 5 790; sleep 0.3
    import -window root -crop 20x20+$((CX - 10))+$((CY - 10)) "$OUT/$STYLE-off.png"
    xdotool mousemove "$CX" "$CY"; sleep 0.4
    import -window root -crop 20x20+$((CX - 10))+$((CY - 10)) "$OUT/$STYLE-on.png"
    check "$STYLE: close button lights up on hover" \
        "[ \"\$(compare -metric AE $OUT/$STYLE-off.png $OUT/$STYLE-on.png null: 2>&1)\" -gt 10 ]"
    xdotool mousemove 5 790; sleep 0.2

    if [ -n "$BTN_minimize" ]; then
        click minimize
        check "$STYLE: minimize button iconifies" "waitfor '[ \"\$(wmstate $W)\" = Iconic ]' 3"
        wmctrl -i -a "$W"; sleep 0.6
        check "$STYLE: restored after minimize" "waitfor '[ \"\$(wmstate $W)\" = Normal ]' 3"
    fi

    if [ -n "$BTN_maximize" ]; then
        click maximize
        check "$STYLE: maximize button maximizes" "waitfor 'netstate $W | grep -q MAXIMIZED_VERT' 3"
        sleep 0.4; readbuttons
        check "$STYLE: maximized frame fills the screen (${FW}x${FH}+${FX}+${FY})" "[ \"${FW}x${FH}+${FX}+${FY}\" = 1280x800+0+0 ]"
        click maximize
        check "$STYLE: same button restores" "waitfor '! netstate $W | grep -q MAXIMIZED' 3"
        sleep 0.4; readbuttons
        check "$STYLE: restored to the old geometry ($START)" "[ \"${FW}x${FH}+${FX}+${FY}\" = \"$START\" ]"
    fi

    readbuttons; grabpoint
    xdotool mousemove "$GX" "$GY" sleep 0.15 click --repeat 2 --delay 80 1
    check "$STYLE: double-click maximizes" "waitfor 'netstate $W | grep -q MAXIMIZED_VERT' 3"
    sleep 0.4; readbuttons; grabpoint
    xdotool mousemove "$GX" "$GY" sleep 0.15 click --repeat 2 --delay 80 1
    check "$STYLE: double-click again restores" "waitfor '! netstate $W | grep -q MAXIMIZED' 3"
    sleep 0.4; readbuttons
    check "$STYLE: back in its own style and geometry ($STYLE_NOW ${FW}x${FH}+${FX}+${FY})" \
        "[ \"$STYLE_NOW ${FW}x${FH}+${FX}+${FY}\" = \"$STYLE $START\" ]"

    click close
    check "$STYLE: close button closes the window" "waitfor '! kill -0 $XT 2>/dev/null' 4"

    kill $WM 2>/dev/null; wait $WM 2>/dev/null
    kill $XVFB 2>/dev/null; wait $XVFB 2>/dev/null
done

echo
echo "$PASS passed, $FAIL failed. Logs and crops: $OUT"
[ $FAIL -eq 0 ]
