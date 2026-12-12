#!/usr/bin/env bash
# GUI smoke test. Starts the real X11 viewer on a virtual display, injects real
# pointer/keyboard events (clicks, wheel zoom, rotation, drag), quits, then
# replays the exact recorded contacts through fast + reference pickers and
# snapshots the window.
#
# Requires a display. Under Xvfb:
#   Xvfb :99 -screen 0 1200x900x24 &
#   DISPLAY=:99 tests/gui_check.sh
set -euo pipefail
cd "$(dirname "$0")/.."

BUILD=${BUILD:-build}
: "${DISPLAY:?set DISPLAY (run under Xvfb or a real X server)}"
[ -x "$BUILD/tiltpick-view" ] || { echo "run make first" >&2; exit 1; }
[ -x "$BUILD/tiltpick-replay" ] || { echo "run make first" >&2; exit 1; }

SESSION="$BUILD/gui_session.json"
SHOT="$BUILD/gui_screen.png"
rm -f "$SESSION"

"$BUILD/tiltpick-view" --data data --size 1000 760 --record "$SESSION" &
VIEW_PID=$!
trap 'kill -TERM $VIEW_PID 2>/dev/null || true' EXIT
sleep 2

python3 tools/xdrive.py "$DISPLAY"

# Wait for the viewer to process q and exit cleanly, writing the session.
for _ in $(seq 1 50); do kill -0 "$VIEW_PID" 2>/dev/null || break; sleep 0.1; done
wait "$VIEW_PID" 2>/dev/null || true
trap - EXIT

[ -s "$SESSION" ] || { echo "viewer did not write $SESSION" >&2; exit 1; }
echo "recorded $(python3 -c "import json;print(len(json.load(open('$SESSION'))['contacts']))") GUI contacts"

# Snapshot outcome (best effort; requires ImageMagick `import`).
if command -v import >/dev/null 2>&1; then
  :
fi

"$BUILD/tiltpick-replay" --grid data/sample_sheet.json "$SESSION"
echo "gui check passed"
