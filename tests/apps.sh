#!/usr/bin/env bash
# Real-application test for qtwm under Xvfb: terminals and GTK apps.
# Each installed app is launched under qtwm and checked; apps that aren't installed are skipped.
#
# Needs: Xvfb xdotool xprop xwininfo wmctrl dbus-run-session (ImageMagick's `import` optional, for screenshots).
# Apps it knows: xterm xfce4-terminal gnome-terminal konsole alacritty mousepad thunar zenity
#
# Usage: tests/apps.sh [path/to/qtwm] [display-number] [app ...]
#   tests/apps.sh                              all installed apps on :58
#   tests/apps.sh ./build/qtwm 58 xterm konsole only those two
#
# Safe to run from your normal desktop: it uses its own X display and its own D-Bus session, and pins
# every toolkit to X11, so nothing opens on (or hands off to) the desktop you're working in.
set -u

QTWM=${1:-./build/qtwm}
DNUM=${2:-58}
shift 2 2>/dev/null || shift $#
APPS=("$@")
[ ${#APPS[@]} -eq 0 ] && APPS=(xterm xfce4-terminal gnome-terminal konsole alacritty mousepad thunar zenity)

# Re-run inside a private D-Bus session: without it, GNOME Terminal, Thunar and friends hand the request
# to copies already running on your desktop's session bus and the window opens there instead.
if [ -z "${QTWM_APPS_INNER:-}" ]; then
    command -v dbus-run-session >/dev/null || { echo "missing tool: dbus-run-session"; exit 2; }
    QTWM_APPS_INNER=1 exec dbus-run-session -- "$0" "$QTWM" "$DNUM" "${APPS[@]}" 2> >(grep -v '^dbus-daemon\[' >&2)
fi

export DISPLAY=:$DNUM
unset WAYLAND_DISPLAY
export XDG_SESSION_TYPE=x11 GDK_BACKEND=x11 QT_QPA_PLATFORM=xcb MOZ_ENABLE_WAYLAND=0 ELECTRON_OZONE_PLATFORM_HINT=x11
export NO_AT_BRIDGE=1 SHELL=${SHELL:-/bin/bash}
case "${LANG:-}" in *UTF-8*|*utf8*) ;; *) export LANG=C.UTF-8 LC_ALL=C.UTF-8 ;; esac

LOG=$(mktemp /tmp/qtwm-apps.XXXXXX.log)
OUT=$(mktemp -d /tmp/qtwm-apps.XXXXXX)

# Throwaway app settings: apps start from defaults every run (no session-restore prompts, remembered
# window sizes or open files), and your own config is never read or written.
for d in config data cache state; do mkdir -p "$OUT/xdg/$d"; done
export XDG_CONFIG_HOME="$OUT/xdg/config" XDG_DATA_HOME="$OUT/xdg/data" XDG_CACHE_HOME="$OUT/xdg/cache" XDG_STATE_HOME="$OUT/xdg/state"
PASS=0
FAIL=0
PIDS=()

ok()    { echo "PASS  $1"; PASS=$((PASS + 1)); }
bad()   { echo "FAIL  $1"; FAIL=$((FAIL + 1)); }
check() { if eval "$2"; then ok "$1"; else bad "$1"; fi; }
info()  { echo "INFO  $1"; }
cleanup() { for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null; done; wait 2>/dev/null; }
trap cleanup EXIT

for t in Xvfb xdpyinfo xdotool xprop xwininfo wmctrl; do
    command -v "$t" >/dev/null || { echo "missing tool: $t"; exit 2; }
done
[ -x "$QTWM" ] || { echo "qtwm binary not found at $QTWM (build first)"; exit 2; }

waitfor() { local i; for ((i = 0; i < $2 * 5; i++)); do eval "$1" && return 0; sleep 0.2; done; return 1; }

Xvfb "$DISPLAY" -screen 0 1280x800x24 >/dev/null 2>&1 & PIDS+=($!)
waitfor "xdpyinfo >/dev/null 2>&1" 10 || { echo "Xvfb did not start on $DISPLAY"; exit 2; }
QTWM_LOG=$LOG "$QTWM" >/dev/null 2>&1 & PIDS+=($!)
waitfor "wmctrl -m >/dev/null 2>&1" 15 || { echo "qtwm did not start"; exit 2; }

# Helpers. Window ids are kept in xprop's hex form.
active()   { xprop -root _NET_ACTIVE_WINDOW 2>/dev/null | awk '{print $NF}'; }
frame_of() { xwininfo -id "$1" -tree 2>/dev/null | awk '/Parent window id:/ {print $4}'; }
geom()     { xwininfo -id "$1" 2>/dev/null | awk '/Absolute upper-left X/{x=$NF} /Absolute upper-left Y/{y=$NF} /Width:/{w=$NF} /Height:/{h=$NF} END{print w, h, x, y}'; }
center()   { geom "$1" | awk '{print int($3 + $1/2), int($4 + $2/2)}'; }
incw()     { xprop -id "$1" WM_NORMAL_HINTS 2>/dev/null | awk '/resize increment/ {print $(NF-2)}'; }
logline()  { grep "manage $1 " "$LOG" | tail -1; }
managed()  { xprop -root _NET_CLIENT_LIST 2>/dev/null | grep -qi "$1"; }
shot()     { command -v import >/dev/null && import -window root "$OUT/$1.png"; }
summary()  { logline "$1" | sed -E 's/.*class=([^ ]+) title=("[^"]*").* bare=([01]).* transient=([^ ]+).* types=([^ ]+).*-> frame ([^ ]+).*/class=\1 title=\2 bare=\3 transient=\4 types=\5 frame=\6/'; }

# Start a command and wait for a new active window; echoes its id, or nothing.
# Runs inside $(...), so the app's pid goes to $OUT/NAME.pid; adopt() adds it to PIDS for cleanup.
launch() {
    local name=$1 before a i; shift
    before=$(active)
    "$@" >"$OUT/$name.out" 2>&1 &
    echo $! > "$OUT/$name.pid"
    for ((i = 0; i < 60; i++)); do
        sleep 0.25; a=$(active)
        if [ "$a" != "$before" ] && [ "$a" != "0x0" ]; then sleep 1; active; return; fi
    done
}
adopt() { PIDS+=($(cat "$OUT/$1.pid")); }

# ---- Terminals ----------------------------------------------------------------
test_terminal() {
    local name=$1; shift
    local C F W H X Y W0 H0 X0 Y0 CW0 CW1 IW typed
    C=$(launch "$name" "$@"); adopt "$name"
    [ -n "$C" ] || { bad "$name: window appeared (see $OUT/$name.out)"; return; }
    F=$(frame_of "$C")
    info "$name: $(summary "$C")"

    typed="$OUT/typed-$name"
    xdotool type --delay 15 "echo ok > $typed"; xdotool key Return
    check "$name: keyboard input reaches the shell" "waitfor '[ -f $typed ]' 5"

    if logline "$C" | grep -q 'bare=1'; then
        info "$name: draws its own title bar, edge-resize check skipped"
    else
        read -r W H X Y <<< "$(geom "$F")"
        read -r CW0 _ _ _ <<< "$(geom "$C")"
        IW=$(incw "$C")
        xdotool mousemove $((X + W - 3)) $((Y + H / 2)) mousedown 1 mousemove $((X + W + 40)) $((Y + H / 2)) sleep 0.2 mousemove $((X + W + 97)) $((Y + H / 2)) sleep 0.3 mouseup 1
        sleep 0.8
        read -r CW1 _ _ _ <<< "$(geom "$C")"
        if [ -n "$IW" ] && [ "$IW" -gt 1 ]; then
            check "$name: right-edge drag resizes in ${IW} px steps ($CW0 -> $CW1)" "[ $CW1 -gt $CW0 ] && [ \$(( ($CW1 - $CW0) % $IW )) -eq 0 ]"
        else
            check "$name: right-edge drag resizes ($CW0 -> $CW1)" "[ $CW1 -gt $CW0 ]"
        fi
    fi

    read -r W0 H0 X0 Y0 <<< "$(geom "$F")"
    xdotool key super+Up; sleep 0.8
    check "$name: Super+Up maximizes" "xprop -id $C _NET_WM_STATE | grep -q MAXIMIZED_VERT"
    xdotool key super+Up; sleep 0.8
    check "$name: Super+Up restores the same geometry" "[ \"\$(geom $F)\" = \"$W0 $H0 $X0 $Y0\" ]"
    shot "$name"

    xdotool key alt+F4
    check "$name: Alt+F4 closes it" "waitfor '! managed $C' 5"
}

# ---- GTK apps -----------------------------------------------------------------
test_mousepad() {
    local M MF D px py dx dy X Y
    M=$(launch mousepad mousepad); adopt mousepad
    [ -n "$M" ] || { bad "mousepad: window appeared"; return; }
    MF=$(frame_of "$M")
    info "mousepad: $(summary "$M")"
    xdotool type --delay 15 "hello from qtwm"; sleep 0.5
    check "mousepad: typing reaches the editor (title shows unsaved *)" "xprop -id $M _NET_WM_NAME 2>/dev/null | grep -q '\\*'"

    xdotool key alt+F4; sleep 1.5
    D=$(active)
    if [ "$D" = "$M" ] || [ "$D" = "0x0" ]; then bad "mousepad: save-changes dialog appeared on close"; return; fi
    info "mousepad dialog: $(summary "$D")"
    check "mousepad: dialog is transient for the editor" "xprop -id $D WM_TRANSIENT_FOR | grep -qi $M"
    read -r px py <<< "$(center "$MF")"
    read -r dx dy <<< "$(center "$(frame_of "$D")")"
    check "mousepad: dialog centered over the editor (editor $px,$py dialog $dx,$dy)" "[ \$(( (px-dx)*(px-dx) + (py-dy)*(py-dy) )) -lt 400 ]"
    shot mousepad-dialog
    read -r X Y <<< "$(geom "$MF" | awk '{print $3 + 40, $4 + $2 - 40}')"
    xdotool mousemove "$X" "$Y" click 1; sleep 0.6
    check "mousepad: modal dialog keeps focus when the editor is clicked" "[ \"\$(active)\" = $D ]"
    xdotool key Escape; sleep 0.8
    check "mousepad: focus returns to the editor after the dialog closes" "[ \"\$(active)\" = $M ]"
    kill "$(cat "$OUT/mousepad.pid")" 2>/dev/null
}

test_thunar() {
    local T
    T=$(launch thunar thunar /usr); adopt thunar
    [ -n "$T" ] || { bad "thunar: window appeared"; return; }
    info "thunar: $(summary "$T")"
    xdotool key super+Down; sleep 0.8
    check "thunar: Super+Down minimizes" "xprop -id $T _NET_WM_STATE | grep -q HIDDEN"
    xdotool keydown alt key Tab keyup alt; sleep 0.8
    check "thunar: Alt+Tab restores it" "[ \"\$(active)\" = $T ] && ! xprop -id $T _NET_WM_STATE | grep -q HIDDEN"
    shot thunar
    xdotool key alt+F4
    check "thunar: Alt+F4 closes it" "waitfor '! managed $T' 5"
}

test_zenity() {
    local Z Q zp qp rc
    Z=$(launch zenity-file zenity --file-selection --title="Pick a file"); adopt zenity-file
    zp=$(cat "$OUT/zenity-file.pid")
    [ -n "$Z" ] || { bad "zenity: file chooser appeared"; return; }
    info "zenity file chooser: $(summary "$Z")"
    shot zenity-file
    xdotool key Escape
    check "zenity: file chooser has keyboard focus (Escape cancels it)" "waitfor '! kill -0 $zp 2>/dev/null' 5"

    # Through sh so the exit code lands in a file: the dialog isn't a child of this shell.
    Q=$(launch zenity-question sh -c "zenity --question --text='Does qtwm handle this?'; echo \$? > $OUT/zenity-question.rc")
    adopt zenity-question
    qp=$(cat "$OUT/zenity-question.pid")
    [ -n "$Q" ] || { bad "zenity: question dialog appeared"; return; }
    info "zenity question: $(summary "$Q")"
    xdotool key Return
    waitfor "[ -s $OUT/zenity-question.rc ]" 5
    rc=$(cat "$OUT/zenity-question.rc" 2>/dev/null || echo none)
    check "zenity: question dialog answered from the keyboard (rc=$rc)" "[ '$rc' = 0 ] || [ '$rc' = 1 ]"
}

# GNOME Terminal: use a private server so it can't attach to one on another display. Sets GT_CMD.
gnome_terminal_cmd() {
    local srv bin
    for srv in /usr/libexec/gnome-terminal-server /usr/lib/gnome-terminal/gnome-terminal-server; do
        [ -x "$srv" ] && break
    done
    [ -x "$srv" ] || return 1
    "$srv" --app-id org.qtwm.AppsTest >"$OUT/gnome-terminal-server.out" 2>&1 & PIDS+=($!)
    sleep 1.5
    # Some sandboxes break the Python launcher; the compiled one takes the same arguments.
    bin=gnome-terminal; command -v gnome-terminal.real >/dev/null && bin=gnome-terminal.real
    GT_CMD="$bin --app-id org.qtwm.AppsTest --wait"
}

info "qtwm $("$QTWM" --version | awk '{print $2}') on $DISPLAY, log $LOG"
for app in "${APPS[@]}"; do
    if ! command -v "$app" >/dev/null; then echo "SKIP  $app (not installed)"; continue; fi
    case "$app" in
        xterm)          test_terminal xterm xterm -bg "#10161e" -fg "#9ad" ;;
        xfce4-terminal) test_terminal xfce4-terminal xfce4-terminal --disable-server ;;
        gnome-terminal) gnome_terminal_cmd || { echo "SKIP  gnome-terminal (server not found)"; continue; }
                        test_terminal gnome-terminal $GT_CMD ;;
        konsole)        test_terminal konsole konsole --nofork ;;
        alacritty)      test_terminal alacritty alacritty ;;
        mousepad)       test_mousepad ;;
        thunar)         test_thunar ;;
        zenity)         test_zenity ;;
        *)              echo "SKIP  $app (no test for it)" ;;
    esac
done

echo
echo "$PASS passed, $FAIL failed. Log: $LOG"
command -v import >/dev/null && echo "Screenshots and app output: $OUT"
[ "$FAIL" -eq 0 ]
