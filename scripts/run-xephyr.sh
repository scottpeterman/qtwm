#!/bin/bash
# Run qtwm nested in a Xephyr window on your current desktop: the safe way to develop.
# Starts Xephyr only if the display isn't already up, and always restarts qtwm,
# so rerunning this after a rebuild picks up the new binary.
#
# Usage: scripts/run-xephyr.sh [display] [WxH]     defaults: :5 1280x800
DISP="${1:-:5}"
SIZE="${2:-1280x800}"
HERE="$(cd "$(dirname "$0")/.." && pwd)"
export DISPLAY="$DISP"

if ! xdpyinfo >/dev/null 2>&1; then
    Xephyr "$DISP" -screen "$SIZE" &
    until xdpyinfo >/dev/null 2>&1; do sleep 0.2; done
fi

pkill -x qtwm
sleep 0.3
QTWM_LOG="${QTWM_LOG-$HOME/qtwm.log}" "$HERE/build/qtwm" &
sleep 1
xterm -bg "#10161e" -fg "#9ad" &
echo "qtwm running on $DISP (log: ${QTWM_LOG-$HOME/qtwm.log})"
