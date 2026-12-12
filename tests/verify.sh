#!/usr/bin/env bash
# End-to-end verification:
#   1. C++ unit + cross-check tests (fast picker vs per-cell reference).
#   2. JS math tests (same canonical rule).
#   3. Real frontend app driven headlessly; contacts exported.
#   4. Native replay of those exact contacts through fast + reference pickers,
#      and a byte-level comparison of the frontend's own picks with native.
#   5. Scripted native-viewer session replayed the same way.
set -euo pipefail
cd "$(dirname "$0")/.."

BUILD=${BUILD:-build}
mkdir -p "$BUILD"
CXX=${CXX:-g++}
CXXFLAGS="-std=c++17 -O2 -Wall -Wextra -I native/include"
CAIRO=$(pkg-config --cflags --libs cairo x11)

echo "== build"
$CXX $CXXFLAGS native/src/core.cpp native/src/fixtures.cpp tests/core_tests.cpp \
    -o "$BUILD/core_tests"
$CXX $CXXFLAGS native/src/core.cpp native/src/fixtures.cpp native/src/json.cpp \
    native/src/viewer.cpp native/src/replay_main.cpp -o "$BUILD/tiltpick-replay"
$CXX $CXXFLAGS native/src/core.cpp native/src/fixtures.cpp native/src/json.cpp \
    native/src/viewer.cpp native/src/viewer_app.cpp $CAIRO -lpng \
    -o "$BUILD/tiltpick-view"

echo "== C++ tests (fast vs reference, canonical rule)"
taskset -c 0 "$BUILD/core_tests"

echo "== JS math tests"
node frontend/test/gridmath.test.mjs

echo "== frontend headless harness (real app code)"
node frontend/test/harness.mjs "$BUILD/frontend_contacts.json"

echo "== native replay of frontend contacts"
"$BUILD/tiltpick-replay" --grid data/sample_sheet.json \
    --json-out "$BUILD/frontend_replay.json" "$BUILD/frontend_contacts.json"

echo "== compare frontend picks with native fast picker"
python3 tools/compare_picks.py "$BUILD/frontend_contacts.json" \
    "$BUILD/frontend_replay.json"

echo "== native viewer scripted session"
"$BUILD/tiltpick-view" --data data --scripted \
    --record "$BUILD/viewer_session.json" >/dev/null
"$BUILD/tiltpick-replay" --grid data/sample_sheet.json \
    --json-out "$BUILD/viewer_replay.json" "$BUILD/viewer_session.json"

echo "== all verification passed"
