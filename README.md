# tiltpick — tilted-sheet heat/scan inspector

A native viewer (X11 + Cairo) for a scanned paper grid with a heat raster laid
over it. The sheet can be rotated to any angle and zoomed to any level; clicking
anywhere reports the original **row / column** of the cell under the cursor,
with a boundary convention that never drifts between zoom levels. A companion
browser frontend records the *actual* contacts and the exact viewport affine at
click time and can hand them straight to the native picker for verification.

```
┌──────────── native viewer ────────────┐   ┌────────── browser frontend ──────────┐
│ scan PNG + heat PGM, both grid-space  │   │ canvas, same grid + heat             │
│ pan / rotate / zoom                   │   │ records {sx,sy,viewport affine}      │
│ click → row, col                      │   │ export → tiltpick-replay             │
└───────────────────────────────────────┘   └──────────────────────────────────────┘
                     shared rule + math, cross-checked by tests/verify.sh
```

## What is here

| Path | Purpose |
| --- | --- |
| `native/include/tiltpick/core.h`, `native/src/core.cpp` | Grid, affine, canonical boundary rule, analytic (O(1)) picker, per-cell geometric reference + spatial index |
| `native/src/fixtures.cpp` | Sample sheet geometry and deterministic contact batteries |
| `native/src/viewer.cpp`, `viewer_app.cpp` | Native X11/Cairo viewer, camera, session recorder |
| `native/src/replay_main.cpp` | `tiltpick-replay`: replays a recorded session through both pickers |
| `tools/gen_sample_assets.cpp` | Generates the corner-marked scan PNG + `sample_sheet.json` |
| `tools/gen_heatmap.cpp` | Generates the grid-space heat raster (PGM for native, PNG for web) |
| `frontend/` | Browser viewer (`index.html`, `app.js`, `gridmath.js`) |
| `tests/core_tests.cpp` | Fast-vs-reference cross-check + throughput benchmark |
| `tests/verify.sh` | End-to-end verification |
| `tests/gui_check.sh`, `tools/xdrive.py` | Real-input GUI smoke test under Xvfb |
| `data/` | The bundled sample sheet, heat raster, and fixture JSON |

## Build

```sh
make            # viewer, replayer, tests, generators
make data       # regenerate data/ from the generators (deterministic)
make tests      # cross-check + benchmark (pinned to one core)
make view       # run the native viewer, saving build/session.json
make verify     # full pipeline
```

Dependencies: a C++17 compiler, `libX11`, `cairo`, `libpng`. The frontend and
the headless harness need only Node 18+.

## The canonical boundary rule

Every cell is the quad `O + c·U + r·V`. Cell `(r,c)` owns the half-open region
`[c, c+1) × [r, r+1)` in grid coordinates:

* a contact within `1e-9` cell units of a grid line is snapped onto it;
* every grid line belongs to the cell on its **+U / +V** side (higher column /
  higher row);
* the outer high edges (`col == cols`, `row == rows`) belong to no cell and pick
  as **outside grid**.

So a point exactly on the line between columns 3 and 4 is column 4, at every
zoom level, because the decision is made on snapped grid coordinates, not on
accumulated screen transforms. Pick order in the UI follows
`model = inverse(viewport) · inverse(grid_basis) · contact`, with the epsilon snap
applied once to the grid coordinates.

The same constants and formula are duplicated in `frontend/gridmath.js` and are
asserted against each other by the test suite.

## Picking

**Fast path** (`pick_fast`, `pick_batch_fast`): invert the viewport affine once,
then invert the grid basis analytically and floor. O(1), no spatial structure,
no float drift across zoom levels.

**Reference path** (`pick_ref`): a CSR spatial index over world-space bins; for
each candidate cell the point is solved in *that cell's own* local frame and
tested for half-open containment. It never shares the fast path's global inverse.
Ties inside the epsilon halo resolve to the highest cell id, matching +U/+V
ownership.

`tiltpick-replay` runs every recorded contact through both, using the recorded
viewport affine verbatim, and reports per-contact agreement including the
empty-selection (outside) cases.

## Sample sheet and fixtures

`data/sample_sheet.png` is a 600 × 500 grid, sheared 7° and rotated 23°, with
four labelled corner fiducials (`C0`–`C3`) drawn on the exact sheet corners.
`data/sample_sheet.json` carries the grid basis, the fiducials, and ~4,000
edge contacts whose expected cell (or `null` for the outer high edge) follows the
rule above.

## Verification

`tests/verify.sh` builds everything and checks, on one core:

1. `core_tests`: the analytic picker and the per-cell reference agree on every
   contact across seven viewports × three seeds (≈ 21k contacts each), plus the
   canonical edge cases;
2. the frontend math matches the same canonical cases;
3. the **real** frontend app code is driven headlessly through 930 contacts
   (centres, exact edges, outside), each also checked in-page against the
   per-cell reference;
4. those 930 contacts are replayed natively through fast and reference pickers,
   and the frontend's own picks are compared with the native fast picker
   (0 mismatches);
5. a scripted native-viewer session is replayed the same way.

`tests/gui_check.sh` (under Xvfb) launches the real X11 window, injects real
clicks, wheel zoom, rotation and a drag with XTest, quits, and replays the
captured session.

### Performance (`make tests`, single core, 4,000,000 cells)

The benchmark builds a 2000 × 2000 sheet, picks ~82k contacts, and measures:

* analytic batch: hundreds of millions of picks/s (requirement: ≥ 90,000/s);
* the same contacts through the per-cell geometric version, one contact at a
  time: the batch is well under 25 % of that cost (requirement: < 25 %).

## Browser frontend

```sh
python3 tools/serve.py 8000       # then open /frontend/index.html
```

Drag to pan, wheel to zoom (Shift+wheel or R/E to rotate), click to pick. Every
click is stored with its screen coordinates and the exact world→screen affine
that was live; **Export contacts** writes a JSON that `tiltpick-replay` consumes
unchanged. Each click is also verified in-page against the per-cell reference.

## Screenshots

`docs/viewer-overview.png`, `docs/viewer-zoomed.png` — the native viewer at two
zoom/rotation states (captured under Xvfb).
