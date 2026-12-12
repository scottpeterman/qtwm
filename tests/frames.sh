#!/usr/bin/env bash
# Frame screenshots under Xvfb, for checking frame styles and palettes by eye or by pixel compare.
# Needs: Xvfb xterm xdotool xdpyinfo wmctrl ImageMagick (import, montage).
#
# Usage: tests/frames.sh [path/to/qtwm] [display-number] [out-dir] [palette]
#   One run takes two shots of the same two xterms:
#     <out>/<palette>-a.png  "one" inactive, "two" active, both in the default frame style
#     <out>/<palette>-b.png  the same with the pointer over "two"'s first button (hover)
#   palette is passed as QTWM_FRAME_PALETTE (empty: the configured/default palette).
#
# Usage: tests/frames.sh --sheet [path/to/qtwm] [display-number] [out-dir]
#   Every style x palette, cropped to the windows, assembled into <out>/contact-sheet.png
#   (the b shots, so each tile also shows a hovered button).
set -u

SHEET=0
if [ "${1:-}" = "--sheet" ]; then SHEET=1; shift; fi
QTWM=${1:-./build/qtwm}
DNUM=${2:-59}
OUT=${3:-/tmp/qtwm-frames}
PAL=${4:-}
export DISPLAY=:$DNUM
mkdir -p "$OUT"
PIDS=()
cleanup() { for p in "${PIDS[@]}"; do kill "$p" 2>/dev/null; done; wait 2>/dev/null; }
trap cleanup EXIT

for t in Xvfb xdpyinfo xwininfo xterm xdotool wmctrl import montage; do
    command -v "$t" >/dev/null || { echo "missing tool: $t"; exit 2; }
done
[ -x "$QTWM" ] || { echo "qtwm binary not found at $QTWM (build first)"; exit 2; }

waitfor() { local i; for ((i = 0; i < $2 * 5; i++)); do eval "$1" && return 0; sleep 0.2; done; return 1; }
wid() { timeout 10 xdotool search --sync --limit 1 --name "^$1\$" 2>/dev/null | head -1; }

# One X server per shot, so a shot never sees the previous one's windows or settings.
XVFB=
startx_() {
    # A previous server on this display may still be shutting down; xdpyinfo would find it, not ours.
    waitfor "[ ! -e /tmp/.X$DNUM-lock ]" 10 || { echo "display $DISPLAY is in use"; return 1; }
    Xvfb "$DISPLAY" -noreset -screen 0 1280x800x24 >>"$OUT/xvfb.log" 2>&1 & XVFB=$!; PIDS+=($XVFB)
    waitfor "xdpyinfo >/dev/null 2>&1" 10 && kill -0 $XVFB 2>/dev/null || { echo "Xvfb did not start on $DISPLAY"; return 1; }
}
stopx_() { kill $XVFB 2>/dev/null; wait $XVFB 2>/dev/null; }

# Start qtwm with the given style and palette on a fresh server; one retry if it can't connect.
startwm_() {
    local name=$1 style=$2 pal=$3 try
    for try in 1 2; do
        startx_ || return 1
        QTWM_FRAME_STYLE=$style QTWM_FRAME_PALETTE=$pal HOME=$OUT/home QTWM_LOG=$OUT/$name.log "$QTWM" \
            >/dev/null 2>>"$OUT/$name.err" & WM=$!
        waitfor "wmctrl -m >/dev/null 2>&1" 15 && return 0
        echo "qtwm did not start (try $try): $(grep -m1 'qt:' "$OUT/$name.log" 2>/dev/null)"
        kill $WM 2>/dev/null
        stopx_
    done
    return 1
}

# Run qtwm with the given style and palette, open two xterms, take the a/b shots as $1-a.png / $1-b.png.
# $2 style, $3 palette (either may be empty).
shoot() {
    local name=$1 style=$2 pal=$3
    startwm_ "$name" "$style" "$pal" || return 1
    xterm -T one -geometry 60x14+40+60 -e sleep 600 & local x1=$!
    local one; one=$(wid one); sleep 0.5
    xterm -T two -geometry 60x14+560+60 -e sleep 600 & local x2=$!
    local two; two=$(wid two); sleep 0.8
    import -window root "$OUT/$name-a.png"
    # Hover the first button (minimize, or the only one) of "two", from the boxes qtwm logs.
    local hex line fx fy bx by bw bh
    hex=$(printf '0x%x' "$two")
    line=$(grep "buttons $hex " "$OUT/$name.log" | tail -1)
    fx=$(sed -E 's/.* frame=[0-9]+x[0-9]+\+([0-9-]+)\+([0-9-]+).*/\1/' <<<"$line")
    fy=$(sed -E 's/.* frame=[0-9]+x[0-9]+\+([0-9-]+)\+([0-9-]+).*/\2/' <<<"$line")
    local box
    box=$(grep -oE 'minimize=[0-9,]+' <<<"$line" || grep -oE 'close=[0-9,]+' <<<"$line")
    IFS=, read -r bx by bw bh <<<"${box#*=}"
    xdotool mousemove $((fx + bx + bw / 2)) $((fy + by + bh / 2))
    sleep 0.5
    import -window root "$OUT/$name-b.png"
    kill $x1 $x2 2>/dev/null
    kill $WM 2>/dev/null; wait $WM 2>/dev/null
    stopx_
}

mkdir -p "$OUT/home"
if [ $SHEET = 0 ]; then
    shoot "${PAL:-default}" "" "$PAL"
    echo "wrote $OUT/${PAL:-default}-a.png $OUT/${PAL:-default}-b.png"
    exit 0
fi

STYLES=$("$QTWM" --list-styles) || { echo "qtwm --list-styles failed"; exit 2; }
PALETTES=$("$QTWM" --list-palettes) || { echo "qtwm --list-palettes failed"; exit 2; }
TILES=()
for s in $STYLES; do
    for p in $PALETTES; do
        shoot "$s-$p" "$s" "$p" || exit 1
        convert "$OUT/$s-$p-b.png" -crop 1060x560+20+0 +repage "$OUT/tile-$s-$p.png"
        TILES+=(-label "$s / $p" "$OUT/tile-$s-$p.png")
    done
done
montage "${TILES[@]}" -tile "$(echo $PALETTES | wc -w)x" -geometry +6+6 -background '#202428' -fill white \
    "$OUT/contact-sheet.png"
echo "wrote $OUT/contact-sheet.png"
