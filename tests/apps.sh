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
# Every run writes a results folder, ~/qtwm-logs/apps-DATE-TIME (or $QTWM_APPS_OUT), and points
# ~/qtwm-logs/apps-latest at it:
#   report.md     summary per app, then one record per problem: what was checked, the window's
#                 properties and geometry, the desktop's client list, qtwm's log since that app's
#                 test started, the app's own output, and a screenshot (problem-N.png)
#   run.log       the PASS / FAIL / WARN lines as printed
#   qtwm.log      qtwm's own log (QTWM_LOG), qtwm.stderr its output
#   NAME.out      each app's output; NAME.png the screenshots taken along the way
#
# Besides each app's own checks, every app is checked for: qtwm still running (if it died, it's
# restarted so the rest of the apps still run), its window listed, Normal, on screen and placed in
# its frame where _NET_FRAME_EXTENTS says, the app not dying on a signal, and new Qt warnings or X
# errors in qtwm's log or crash and X error lines in the app's output (those are WARN, not FAIL).
#
# Safe to run from your normal desktop: it uses its own X display and its own D-Bus session, and pins
# every toolkit to X11, so nothing opens on (or hands off to) the desktop you're working in.
set -u

QTWM=${1:-./build/qtwm}
DNUM=${2:-58}
shift 2 2>/dev/null || shift $#
APPS=("$@")
[ ${#APPS[@]} -eq 0 ] && APPS=(xterm xfce4-terminal gnome-terminal konsole alacritty mousepad thunar zenity)

# The test display and X11-only toolkits. This must come before the D-Bus re-exec below: the private
# bus daemon, and every service it starts on an app's behalf (the desktop portal that shows GTK4 file
# choosers, GNOME Terminal's server), takes its environment from here. Set afterwards, those services
# would still see your desktop's DISPLAY and Wayland socket and open their windows there.
export DISPLAY=:$DNUM
unset WAYLAND_DISPLAY
export XDG_SESSION_TYPE=x11 GDK_BACKEND=x11 QT_QPA_PLATFORM=xcb MOZ_ENABLE_WAYLAND=0 ELECTRON_OZONE_PLATFORM_HINT=x11
export NO_AT_BRIDGE=1 SHELL=${SHELL:-/bin/bash}
case "${LANG:-}" in *UTF-8*|*utf8*) ;; *) export LANG=C.UTF-8 LC_ALL=C.UTF-8 ;; esac
# Apps show their own file choosers and dialogs instead of asking the desktop portal to (GTK4 and
# GTK3 respectively), so the windows under test are the app's own.
export GDK_DEBUG=no-portals GTK_USE_PORTAL=0

# Re-run inside a private D-Bus session: without it, GNOME Terminal, Thunar and friends hand the request
# to copies already running on your desktop's session bus and the window opens there instead.
if [ -z "${QTWM_APPS_INNER:-}" ]; then
    command -v dbus-run-session >/dev/null || { echo "missing tool: dbus-run-session"; exit 2; }
    QTWM_APPS_INNER=1 exec dbus-run-session -- "$0" "$QTWM" "$DNUM" "${APPS[@]}" 2> >(grep -v '^dbus-daemon\[' >&2)
fi


for t in Xvfb xdpyinfo xdotool xprop xwininfo wmctrl; do
    command -v "$t" >/dev/null || { echo "missing tool: $t"; exit 2; }
done
[ -x "$QTWM" ] || { echo "qtwm binary not found at $QTWM (build first)"; exit 2; }

# ---- Results folder -----------------------------------------------------------
if [ -n "${QTWM_APPS_OUT:-}" ]; then
    OUT=$QTWM_APPS_OUT
else
    OUT="$HOME/qtwm-logs/apps-$(date +%Y%m%d-%H%M%S)"
fi
mkdir -p "$OUT" || { echo "cannot create $OUT"; exit 2; }
OUT=$(cd "$OUT" && pwd)
[ -z "${QTWM_APPS_OUT:-}" ] && ln -sfn "$OUT" "$HOME/qtwm-logs/apps-latest"
LOG="$OUT/qtwm.log"
REPORT="$OUT/report.md"
PROBS="$OUT/.problems.md"
: > "$LOG"; : > "$PROBS"; : > "$OUT/run.log"

# Throwaway app settings: apps start from defaults every run (no session-restore prompts, remembered
# window sizes or open files), and your own config is never read or written.
XDGTMP=$(mktemp -d /tmp/qtwm-apps-xdg.XXXXXX)
for d in config data cache state; do mkdir -p "$XDGTMP/$d"; done
export XDG_CONFIG_HOME="$XDGTMP/config" XDG_DATA_HOME="$XDGTMP/data" XDG_CACHE_HOME="$XDGTMP/cache" XDG_STATE_HOME="$XDGTMP/state"
# Sessions without a login manager (startx, sandboxes) may have no runtime dir; Qt warns about it.
if [ -z "${XDG_RUNTIME_DIR:-}" ]; then mkdir -m 700 "$XDGTMP/runtime"; export XDG_RUNTIME_DIR="$XDGTMP/runtime"; fi

PASS=0 FAIL=0 WARN=0 NPROB=0
PIDS=()
QTWM_PID=
STARTED=$(date '+%Y-%m-%d %H:%M:%S')
declare -A A_PASS A_FAIL A_WARN A_VER
TESTED=()
CUR_APP=setup MARK=0 APP_T0=
WATCH=()   # label id pairs: windows a problem record describes
NAMES=()   # launch names (NAME.out / .pid / .rc) belonging to the current app

# ---- Results -------------------------------------------------------------------
say()  { echo "$*"; echo "$*" >> "$OUT/run.log"; }
tally() { local -n arr=$1; arr[$CUR_APP]=$(( ${arr[$CUR_APP]:-0} + 1 )); }
ok()   { say "PASS  $1"; PASS=$((PASS + 1)); tally A_PASS; }
bad()  { problem FAIL "$1" "${2:-}"; say "FAIL  $1  [problem $NPROB in report.md]"; FAIL=$((FAIL + 1)); tally A_FAIL; }
warn() { problem WARN "$1" "${2:-}"; say "WARN  $1  [problem $NPROB in report.md]"; WARN=$((WARN + 1)); tally A_WARN; }
check() { if eval "$2"; then ok "$1"; else bad "$1" "condition: $2"; fi; }
info() { say "INFO  $1"; }

waitfor() { local i; for ((i = 0; i < $2 * 5; i++)); do eval "$1" && return 0; sleep 0.2; done; return 1; }

# Helpers. Window ids are kept in xprop's hex form, which is also how qtwm's log writes them.
active()   { xprop -root _NET_ACTIVE_WINDOW 2>/dev/null | awk '{print $NF}'; }
frame_of() { xwininfo -id "$1" -tree 2>/dev/null | awk '/Parent window id:/ {print $4}'; }
geom()     { xwininfo -id "$1" 2>/dev/null | awk '/Absolute upper-left X/{x=$NF} /Absolute upper-left Y/{y=$NF} /Width:/{w=$NF} /Height:/{h=$NF} END{print w, h, x, y}'; }
center()   { geom "$1" | awk '{print int($3 + $1/2), int($4 + $2/2)}'; }
incw()     { xprop -id "$1" WM_NORMAL_HINTS 2>/dev/null | awk '/resize increment/ {print $(NF-2)}'; }
logline()  { grep "manage $1 " "$LOG" | tail -1; }
managed()  { xprop -root _NET_CLIENT_LIST 2>/dev/null | grep -qi "$1"; }
shot()     { command -v import >/dev/null && timeout 10 import -window root "$OUT/$1.png" 2>/dev/null; }
summary()  { logline "$1" | sed -E 's/.*class=([^ ]+) title=("[^"]*").* bare=([01]).* transient=([^ ]+).* types=([^ ]+).*-> frame ([^ ]+).*/class=\1 title=\2 bare=\3 transient=\4 types=\5 frame=\6/'; }
wdesc()    { xprop -id "$1" WM_CLASS _NET_WM_NAME 2>/dev/null | awk -F' = ' '/^WM_CLASS/{c=$2} /^_NET_WM_NAME/{t=$2} END{printf "%s %s", c, t}'; }
ids()      { grep -o '0x[0-9a-fA-F]*'; }
sigdesc()  { [ "$1" -gt 128 ] 2>/dev/null && echo " (signal $(kill -l $(($1 - 128)) 2>/dev/null || echo $(($1 - 128))))"; }
pkgver()   {
    local path pkg
    path=$(readlink -f "$(command -v "$1")" 2>/dev/null) || return
    pkg=$(dpkg-query -S "$path" 2>/dev/null | head -1 | cut -d: -f1)
    [ -n "$pkg" ] && dpkg-query -W -f '${Package} ${Version}' "$pkg" 2>/dev/null
}

watch() { [ -n "$2" ] && WATCH+=("$1" "$2"); }

window_block() {
    local label=$1 w=$2 f
    echo "### $label $w"
    echo
    if ! xwininfo -id "$w" >/dev/null 2>&1; then echo "The window no longer exists."; echo; return; fi
    f=$(frame_of "$w")
    echo '```'
    xprop -id "$w" WM_CLASS _NET_WM_NAME WM_NAME _NET_WM_PID WM_STATE _NET_WM_STATE _NET_WM_WINDOW_TYPE \
        WM_TRANSIENT_FOR WM_PROTOCOLS WM_HINTS WM_NORMAL_HINTS _MOTIF_WM_HINTS _NET_FRAME_EXTENTS _NET_WM_ALLOWED_ACTIONS 2>&1
    echo "map state:       $(xwininfo -id "$w" 2>/dev/null | awk '/Map State:/ {print $3}')"
    echo "client geom:     $(geom "$w")   (width height x y)"
    echo "parent (frame):  $f   geom $(geom "$f")"
    echo '```'
    echo
}

desktop_block() {
    local a w
    a=$(active)
    echo "### Desktop"
    echo
    echo '```'
    echo "active window: $a $(wdesc "$a")"
    echo "work area:     $(xprop -root _NET_WORKAREA 2>/dev/null | awk -F' = ' '{print $2}')"
    echo "clients, bottom to top:"
    for w in $(xprop -root _NET_CLIENT_LIST_STACKING 2>/dev/null | ids); do
        echo "  $w $(wdesc "$w") $(xprop -id "$w" _NET_WM_STATE 2>/dev/null | awk -F' = ' '{print $2}')"
    done
    echo '```'
    echo
}

# One record per FAIL or WARN, appended to the report as it happens.
problem() {
    local kind=$1 title=$2 detail=$3 i n st
    NPROB=$((NPROB + 1))
    {
        echo "## $NPROB. $kind: $title"
        echo
        echo "- App: $CUR_APP (its test started at $APP_T0, qtwm.log line $((MARK + 1)))"
        echo "- Time: $(date +%T)"
        if kill -0 "$QTWM_PID" 2>/dev/null; then st="running, pid $QTWM_PID"; else st="NOT running"; fi
        echo "- qtwm: $st"
        for n in "${NAMES[@]}"; do
            if [ -s "$OUT/$n.rc" ]; then st="exited, status $(cat "$OUT/$n.rc")$(sigdesc "$(cat "$OUT/$n.rc")")"
            elif kill -0 "$(cat "$OUT/$n.pid" 2>/dev/null)" 2>/dev/null; then st="running, pid $(cat "$OUT/$n.pid")"
            else st="not running"; fi
            echo "- Process $n: $st"
        done
        echo
        if [ -n "$detail" ]; then echo '```'; echo "$detail"; echo '```'; echo; fi
        for ((i = 0; i < ${#WATCH[@]}; i += 2)); do window_block "${WATCH[i]}" "${WATCH[i + 1]}"; done
        desktop_block
        echo "### qtwm.log since the $CUR_APP test started (last 60 lines)"
        echo
        echo '```'
        tail -n +$((MARK + 1)) "$LOG" | tail -60
        echo '```'
        echo
        for n in "${NAMES[@]}"; do
            [ -s "$OUT/$n.out" ] || continue
            echo "### $n output (last 20 lines of $n.out)"
            echo
            echo '```'
            tail -20 "$OUT/$n.out"
            echo '```'
            echo
        done
        if [ "$kind" = FAIL ] && shot "problem-$NPROB"; then echo "Screenshot: problem-$NPROB.png"; echo; fi
    } >> "$PROBS"
}

write_report() {
    local a
    {
        echo "# qtwm app test report"
        echo
        echo "- Started: $STARTED, finished $(date +%T)"
        echo "- qtwm: $("$QTWM" --version 2>/dev/null | awk '{print $2}') ($QTWM), Qt $(pkgver_lib)"
        echo "- System: $(uname -srm), display $DISPLAY 1280x800"
        echo "- Result: $PASS passed, $FAIL failed, $WARN warnings"
        echo
        echo "| App | Package | Pass | Fail | Warn |"
        echo "|---|---|---|---|---|"
        for a in "${TESTED[@]}"; do
            echo "| $a | ${A_VER[$a]:-} | ${A_PASS[$a]:-0} | ${A_FAIL[$a]:-0} | ${A_WARN[$a]:-0} |"
        done
        echo
        if [ "$NPROB" -eq 0 ]; then echo "No problems."; else echo "# Problems"; echo; cat "$PROBS"; fi
    } > "$REPORT"
    rm -f "$PROBS"
}
pkgver_lib() {
    local lib pkg
    lib=$(ldd "$QTWM" 2>/dev/null | awk '/libQt6Core/ {print $3}')
    pkg=$(dpkg-query -S "$(readlink -f "$lib")" 2>/dev/null | head -1 | cut -d: -f1)
    [ -n "$pkg" ] && dpkg-query -W -f '${Version}' "$pkg" 2>/dev/null
}

cleanup() {
    for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null; done
    wait 2>/dev/null
    write_report
    case "$XDGTMP" in /tmp/qtwm-apps-xdg.*) rm -rf -- "$XDGTMP" ;; esac
}
trap cleanup EXIT
trap 'exit 130' INT TERM

# ---- X server and qtwm ---------------------------------------------------------
start_qtwm() {
    QTWM_LOG=$LOG "$QTWM" >>"$OUT/qtwm.stderr" 2>&1 &
    QTWM_PID=$!
    PIDS+=("$QTWM_PID")
    waitfor "wmctrl -m >/dev/null 2>&1" 15
}

Xvfb "$DISPLAY" -noreset -screen 0 1280x800x24 >/dev/null 2>&1 & PIDS+=($!)
waitfor "xdpyinfo >/dev/null 2>&1" 10 || { echo "Xvfb did not start on $DISPLAY"; exit 2; }
start_qtwm || { echo "qtwm did not start, see $LOG and $OUT/qtwm.stderr"; exit 2; }

# Start a command and wait for a new active window; echoes its id, or nothing.
# Runs inside $(...), so the app's pid goes to $OUT/NAME.pid and, once it exits, its exit status to
# $OUT/NAME.rc; adopt() adds the pid to PIDS for cleanup and NAME to the current app's processes.
launch() {
    local name=$1 before a i; shift
    before=$(active)
    rm -f "$OUT/$name.pid" "$OUT/$name.rc"
    { "$@" >"$OUT/$name.out" 2>&1 & echo $! > "$OUT/$name.pid"; wait $!; echo $? > "$OUT/$name.rc"; } </dev/null >/dev/null 2>&1 &
    for ((i = 0; i < 60; i++)); do
        sleep 0.25; a=$(active)
        if [ "$a" != "$before" ] && [ "$a" != "0x0" ]; then sleep 1; active; return; fi
    done
}
adopt() {
    waitfor "[ -s '$OUT/$1.pid' ]" 2
    PIDS+=($(cat "$OUT/$1.pid" 2>/dev/null))
    NAMES+=("$1")
}
nowindow() {
    local n hint=
    for n in "${NAMES[@]}"; do
        [ "$(cat "$OUT/$n.rc" 2>/dev/null)" = 0 ] && hint+=$'\n'"$n exited normally (status 0) without ever showing a window on $DISPLAY: its window most likely opened on another display, e.g. through a desktop portal or a copy of the app that was already running."
    done
    bad "$1: window appeared" "no new active window within 15 s of starting: $2$hint"
}

# Checks every managed window gets: listed, Normal, on screen, client placed where its extents say.
framed() {
    local n=$1 c=$2 f rw rh fw fh fx fy cw ch cx cy l r t b
    check "$n: listed in _NET_CLIENT_LIST" "managed $c"
    check "$n: WM_STATE is Normal" "xprop -id $c WM_STATE 2>/dev/null | grep -q 'window state: Normal'"
    f=$(frame_of "$c")
    read -r rw rh <<< "$(xwininfo -root | awk '/Width:/{w=$NF} /Height:/{h=$NF} END{print w, h}')"
    read -r fw fh fx fy <<< "$(geom "$f")"
    read -r cw ch cx cy <<< "$(geom "$c")"
    : "${fw:=0}" "${fh:=0}" "${fx:=-1}" "${fy:=-1}" "${cw:=0}" "${ch:=0}" "${cx:=-1}" "${cy:=-1}"
    check "$n: frame is on screen (${fw}x${fh}+$fx+$fy on ${rw}x${rh})" \
        "[ $fx -ge 0 ] && [ $fy -ge 0 ] && [ $((fx + fw)) -le $rw ] && [ $((fy + fh)) -le $rh ]"
    read -r l r t b <<< "$(xprop -id "$c" _NET_FRAME_EXTENTS 2>/dev/null | awk -F' = ' '/=/ {print $2}' | tr -d ,)"
    if [ -z "${b:-}" ]; then
        bad "$n: _NET_FRAME_EXTENTS is set" "xprop -id $c _NET_FRAME_EXTENTS: $(xprop -id "$c" _NET_FRAME_EXTENTS 2>&1)"
    else
        check "$n: client sits in its frame per _NET_FRAME_EXTENTS $l,$r,$t,$b (client ${cw}x${ch}+$cx+$cy)" \
            "[ $cx -eq $((fx + l)) ] && [ $cy -eq $((fy + t)) ] && [ $fw -eq $((cw + l + r)) ] && [ $fh -eq $((ch + t + b)) ]"
    fi
}

begin_app() {
    CUR_APP=$1 MARK=$(wc -l < "$LOG") APP_T0=$(date +%T) WATCH=() NAMES=()
    TESTED+=("$1")
    A_VER[$1]=$(pkgver "$1")
    say ""
    say "---- $1 ${A_VER[$1]:+(${A_VER[$1]})}"
}

CRASH_RE='Segmentation fault|core dumped|Aborted|X Error|BadWindow|BadMatch|BadDrawable|BadAccess|BadValue|Gdk-ERROR|Gdk-CRITICAL|Gtk-CRITICAL|GLib-CRITICAL|qt\.qpa\.xcb'

# After each app: qtwm still alive, nothing new and alarming in qtwm's log or the app's output.
end_app() {
    local rc n lines
    sleep 1
    if ! kill -0 "$QTWM_PID" 2>/dev/null; then
        wait "$QTWM_PID"; rc=$?
        bad "$CUR_APP: qtwm kept running" "qtwm exited with status $rc$(sigdesc $rc); last lines of qtwm.stderr:
$(tail -15 "$OUT/qtwm.stderr")"
        info "restarting qtwm for the remaining apps"
        start_qtwm || { say "qtwm did not restart, stopping"; exit 1; }
    fi
    lines=$(tail -n +$((MARK + 1)) "$LOG" | grep -E ' qt: | WARNING ')
    [ -n "$lines" ] && warn "$CUR_APP: qtwm logged Qt warnings or X errors" "$(head -20 <<< "$lines")"
    for n in "${NAMES[@]}"; do
        rc=$(cat "$OUT/$n.rc" 2>/dev/null)
        # Crash signals only (ILL TRAP ABRT BUS FPE SEGV). Not KILL or TERM: gnome-terminal --wait exits
        # with its shell's status, and closing the window kills the shell.
        case "$rc" in
            132|133|134|135|136|139) bad "$n: did not crash" "$n exited with status $rc$(sigdesc "$rc")" ;;
        esac
        lines=$(grep -E "$CRASH_RE" "$OUT/$n.out" 2>/dev/null | head -20)
        [ -n "$lines" ] && warn "$n: printed crash or X error lines" "$lines"
    done
    return 0
}

# ---- Terminals ----------------------------------------------------------------
test_terminal() {
    local name=$1; shift
    local C F W H X Y W0 H0 X0 Y0 CW0 CW1 IW typed
    C=$(launch "$name" "$@"); adopt "$name"
    [ -n "$C" ] || { nowindow "$name" "$*"; return; }
    watch "$name" "$C"
    F=$(frame_of "$C")
    info "$name: $(summary "$C")"
    framed "$name" "$C"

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
    check "$name: Super+Up restores the same geometry ($W0 $H0 $X0 $Y0)" "[ \"\$(geom $F)\" = \"$W0 $H0 $X0 $Y0\" ]"
    shot "$name"

    xdotool key alt+F4
    check "$name: Alt+F4 closes it" "waitfor '! managed $C' 5"
}

# ---- GTK apps -----------------------------------------------------------------
test_mousepad() {
    local M MF D px py dx dy X Y
    M=$(launch mousepad mousepad); adopt mousepad
    [ -n "$M" ] || { nowindow mousepad mousepad; return; }
    watch mousepad "$M"
    MF=$(frame_of "$M")
    info "mousepad: $(summary "$M")"
    framed mousepad "$M"
    xdotool type --delay 15 "hello from qtwm"; sleep 0.5
    check "mousepad: typing reaches the editor (title shows unsaved *)" "xprop -id $M _NET_WM_NAME 2>/dev/null | grep -q '\\*'"

    xdotool key alt+F4; sleep 1.5
    D=$(active)
    if [ "$D" = "$M" ] || [ "$D" = "0x0" ]; then bad "mousepad: save-changes dialog appeared on close" "active window after Alt+F4 is $D"; return; fi
    watch "mousepad dialog" "$D"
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
    [ -n "$T" ] || { nowindow thunar "thunar /usr"; return; }
    watch thunar "$T"
    info "thunar: $(summary "$T")"
    framed thunar "$T"
    xdotool key super+Down; sleep 0.8
    check "thunar: Super+Down minimizes" "xprop -id $T _NET_WM_STATE | grep -q HIDDEN"
    xdotool keydown alt key Tab keyup alt; sleep 0.8
    check "thunar: Alt+Tab restores it" "[ \"\$(active)\" = $T ] && ! xprop -id $T _NET_WM_STATE | grep -q HIDDEN"
    shot thunar
    xdotool key alt+F4
    check "thunar: Alt+F4 closes it" "waitfor '! managed $T' 5"
}

test_zenity() {
    local Z Q zp rc
    Z=$(launch zenity-file zenity --file-selection --title="Pick a file"); adopt zenity-file
    zp=$(cat "$OUT/zenity-file.pid")
    [ -n "$Z" ] || { nowindow zenity "zenity --file-selection"; return; }
    watch "zenity file chooser" "$Z"
    info "zenity file chooser: $(summary "$Z")"
    framed "zenity file chooser" "$Z"
    shot zenity-file
    xdotool key Escape
    check "zenity: file chooser has keyboard focus (Escape cancels it)" "waitfor '! kill -0 $zp 2>/dev/null' 5"

    # Through sh so the exit code lands in a file: the dialog isn't a child of this shell.
    Q=$(launch zenity-question sh -c "zenity --question --text='Does qtwm handle this?'; echo \$? > $OUT/zenity-question.answer")
    adopt zenity-question
    [ -n "$Q" ] || { nowindow zenity "zenity --question"; return; }
    watch "zenity question" "$Q"
    info "zenity question: $(summary "$Q")"
    xdotool key Return
    waitfor "[ -s $OUT/zenity-question.answer ]" 5
    rc=$(cat "$OUT/zenity-question.answer" 2>/dev/null || echo none)
    check "zenity: question dialog answered from the keyboard (rc=$rc)" "[ '$rc' = 0 ] || [ '$rc' = 1 ]"
}

# GNOME Terminal: use a private server so it can't attach to one on another display. Sets GT_CMD.
gnome_terminal_cmd() {
    local srv bin
    for srv in /usr/libexec/gnome-terminal-server /usr/lib/gnome-terminal/gnome-terminal-server; do
        [ -x "$srv" ] && break
    done
    [ -x "$srv" ] || return 1
    "$srv" --app-id org.qtwm.AppsTest >"$OUT/gnome-terminal-server.out" 2>&1 &
    PIDS+=($!); echo $! > "$OUT/gnome-terminal-server.pid"; NAMES+=(gnome-terminal-server)
    sleep 1.5
    # Some sandboxes break the Python launcher; the compiled one takes the same arguments.
    bin=gnome-terminal; command -v gnome-terminal.real >/dev/null && bin=gnome-terminal.real
    GT_CMD="$bin --app-id org.qtwm.AppsTest --wait"
}

info "qtwm $("$QTWM" --version | awk '{print $2}') on $DISPLAY, results in $OUT"
for app in "${APPS[@]}"; do
    if ! command -v "$app" >/dev/null; then say "SKIP  $app (not installed)"; continue; fi
    case "$app" in
        xterm|xfce4-terminal|gnome-terminal|konsole|alacritty|mousepad|thunar|zenity) begin_app "$app" ;;
        *) say "SKIP  $app (no test for it)"; continue ;;
    esac
    case "$app" in
        xterm)          test_terminal xterm xterm -bg "#10161e" -fg "#9ad" ;;
        xfce4-terminal) test_terminal xfce4-terminal xfce4-terminal --disable-server ;;
        gnome-terminal) if gnome_terminal_cmd; then test_terminal gnome-terminal $GT_CMD
                        else bad "gnome-terminal: gnome-terminal-server found" "looked in /usr/libexec and /usr/lib/gnome-terminal"; fi ;;
        konsole)        test_terminal konsole konsole --nofork ;;
        alacritty)      test_terminal alacritty alacritty ;;
        mousepad)       test_mousepad ;;
        thunar)         test_thunar ;;
        zenity)         test_zenity ;;
    esac
    end_app
done

say ""
say "$PASS passed, $FAIL failed, $WARN warnings."
say "Report: $REPORT"
[ "$FAIL" -eq 0 ]
