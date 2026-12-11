#!/bin/bash
# Launch browsers inside a qtwm session with their own profiles, so they can't hand off
# to copies already running on another desktop ("Opening in existing browser session").
# Usage: tests/browsers.sh [chrome] [firefox]   (no args = both)

LOGDIR="$HOME/qtwm-logs"
mkdir -p "$LOGDIR" "$HOME/chrome-qtwm" "$HOME/ff-qtwm"

want="${*:-chrome firefox}"

for b in $want; do
    case "$b" in
        chrome)
            google-chrome --user-data-dir="$HOME/chrome-qtwm" --no-first-run > "$LOGDIR/chrome.log" 2>&1 &
            echo "chrome pid $! -> $LOGDIR/chrome.log"
            ;;
        firefox)
            # Snap Firefox can't reach hidden dot-folders in $HOME or the real /tmp, so use ~/ff-qtwm.
            firefox --new-instance --profile "$HOME/ff-qtwm" > "$LOGDIR/firefox.log" 2>&1 &
            echo "firefox pid $! -> $LOGDIR/firefox.log"
            ;;
        *)
            echo "unknown browser: $b (use chrome or firefox)"
            ;;
    esac
done
