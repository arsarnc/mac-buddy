#!/bin/bash
# Save a PNG of every page on the board.
# Works with the Mac Buddy app (saves to ~/Pictures/Mac Buddy/) or the Python sender
# run.sh (saves to ESP32-Screen/screenshots/). Whichever owns the USB port takes the pictures.
cd "$(dirname "$0")"
if pgrep -x MacBuddy >/dev/null; then
  DIR="$HOME/Pictures/Mac Buddy"; PROC=(-x MacBuddy)
else
  DIR=../screenshots; PROC=(-f mac_monitor.py)
fi
DONE="$DIR/.done"
mkdir -p "$DIR" && rm -f "$DONE"
if ! pkill -USR1 "${PROC[@]}"; then
  echo "Nothing is sending to the board. Open the Mac Buddy app (or run $(pwd)/run.sh) first."
  exit 1
fi
echo "Capturing all pages..."
for _ in $(seq 1 300); do
  if [ -f "$DONE" ]; then
    cat "$DONE"; echo; rm -f "$DONE"
    exit 0
  fi
  sleep 1
done
echo "Timed out waiting for the screenshots."
exit 1
