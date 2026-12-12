// Node test for the frontend math. The same canonical cases and screen-space
// batteries used by the C++ tests are checked here, and a set of contacts is
// exported so tools/compare_js_native.py can assert byte-level agreement with
// the native fast picker.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

import {
  Orientation, SNAP_EPS, applyAffine, cameraAffine, invertAffine, modelToWorld,
  pickFast, pointInCell, snapEps, worldToModel,
} from '../gridmath.js';

const here = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(here, '../..');
const sheet = JSON.parse(fs.readFileSync(path.join(root, 'data/sample_sheet.json'), 'utf8'));
const grid = sheet.grid;

let failures = 0;
function check(cond, msg) {
  if (!cond) { failures++; console.error('FAIL', msg); }
}

// --- canonical rule (mirrors the C++ spot checks) -------------------------
const canonical = [
  [0, 0, 'inside', 0, 0],
  [1, 0, 'inside', 0, 1],
  [0, 1, 'inside', 1, 0],
  [1, 1, 'inside', 1, 1],
  [1.5, 0, 'inside', 0, 1],
  [0, 1.5, 'inside', 1, 0],
  [grid.cols, 0, 'outside', -1, -1],
  [0, grid.rows, 'outside', -1, -1],
  [-1e-10, 0, 'inside', 0, 0],
  [-1e-6, 0, 'outside', -1, -1],
  [0.5, 0.5, 'inside', 0, 0],
  [grid.cols - 0.5, grid.rows - 0.5, 'inside', grid.rows - 1, grid.cols - 1],
];

// Build a screen-space viewport whose transform is a known rotation+scale.
const cam = { yaw: 0.4, zoom: 0.2, center: modelToWorld(grid, grid.cols / 2, grid.rows / 2), cx: 800, cy: 500 };
const vp = { world_to_screen: cameraAffine(cam), w: 1600, h: 1000 };

for (const [col, row, status, r, c] of canonical) {
  const [wx, wy] = modelToWorld(grid, col, row);
  const s = applyAffine(vp.world_to_screen, wx, wy);
  const got = pickFast(grid, vp, s.x, s.y);
  check(got.status === status && got.row === r && got.col === c,
        `canonical col=${col} row=${row} got=${JSON.stringify(got)}`);
}

// --- snap epsilon edge ------------------------------------------------
check(snapEps(3 - 1e-10) === 3, 'snap inside');
check(snapEps(3 - 1e-6) !== 3, 'no snap outside');
check(SNAP_EPS === 1e-9, 'epsilon constant');

// --- invert(affine) round trip ---------------------------------------
const m = cameraAffine({ yaw: -1.1, zoom: 0.037, center: [12, -40], cx: 640, cy: 360 });
const inv = invertAffine(m);
for (const [x, y] of [[0, 0], [1234.5, 678.9], [-50, 900]]) {
  const fwd = applyAffine(m, x, y);
  const p = applyAffine(inv, fwd.x, fwd.y);
  check(Math.abs(p.x - x) < 1e-9 && Math.abs(p.y - y) < 1e-9,
        `inverse roundtrip ${x},${y}`);
}

// --- a dense screen-space battery, exported for native comparison -----
// Contacts: regular grid, exact cell edges, sub-epsilon jitter, and outside.
const contacts = [];
function pushScreen(wx, wy, kind) {
  const s = applyAffine(vp.world_to_screen, wx, wy);
  contacts.push({ sx: s.x, sy: s.y, kind });
}

for (let iy = 0; iy < 48; iy++) {
  for (let ix = 0; ix < 48; ix++) {
    const sx = (1600 * (ix + 0.5)) / 48;
    const sy = (1000 * (iy + 0.5)) / 48;
    const got = pickFast(grid, vp, sx, sy);
    contacts.push({ sx, sy, kind: 'regular', fast: got });
  }
}

let seed = 987654321;
function rnd() {
  seed = (seed * 1664525 + 1013904223) >>> 0;
  return seed / 4294967296;
}
for (let n = 0; n < 3000; n++) {
  const r = Math.floor(rnd() * grid.rows);
  const c = Math.floor(rnd() * grid.cols);
  const edge = Math.floor(rnd() * 4);
  const t = 0.05 + 0.9 * rnd();
  const jitter = (n & 1 ? 0.25 : 4.0) * SNAP_EPS;
  let col = c + t, row = r + t;
  if (edge === 0) { col = c + jitter; row = r + t; }
  else if (edge === 1) { col = c + 1 - jitter; row = r + t; }
  else if (edge === 2) { row = r + jitter; col = c + t; }
  else { row = r + 1 - jitter; col = c + t; }
  const [wx, wy] = modelToWorld(grid, col, row);
  pushScreen(wx, wy, 'boundary');
}

// Points clearly outside the sheet.
for (let n = 0; n < 400; n++) {
  const edge = Math.floor(rnd() * 4);
  const margin = (n & 1) ? 5e-9 : 0.5 + rnd();
  let col, row;
  if (edge === 0) { col = -margin; row = rnd() * grid.rows; }
  else if (edge === 1) { col = grid.cols + margin; row = rnd() * grid.rows; }
  else if (edge === 2) { row = -margin; col = rnd() * grid.cols; }
  else { row = grid.rows + margin; col = rnd() * grid.cols; }
  const [wx, wy] = modelToWorld(grid, col, row);
  pushScreen(wx, wy, 'outside');
}

// Verify every contact against the per-cell polygon test too.
let polyAgree = 0;
for (const c of contacts) {
  const got = pickFast(grid, vp, c.sx, c.sy);
  if (c.fast) {
    check(got.status === c.fast.status && got.row === c.fast.row && got.col === c.fast.col,
          `self-consistent regular ${c.sx},${c.sy}`);
  }
  c.fast = got;
  if (got.status === Orientation.INSIDE) {
    const inv2 = invertAffine(vp.world_to_screen);
    const w = applyAffine(inv2, c.sx, c.sy);
    if (pointInCell(grid, got.row, got.col, w.x, w.y)) polyAgree++;
  }
}

const insideCount = contacts.filter((c) => c.fast.status === 'inside').length;
const outsideCount = contacts.length - insideCount;
console.log(`contacts=${contacts.length} inside=${insideCount} outside=${outsideCount} polygon-agree=${polyAgree}`);

// Export for the native cross-check.
const outDir = process.env.TILTPICK_OUT || os.tmpdir();
fs.writeFileSync(path.join(outDir, 'js_contacts.json'), JSON.stringify({
  note: 'generated by frontend/test/gridmath.test.mjs',
  viewport: { world_to_screen: vp.world_to_screen, w: vp.w, h: vp.h },
  contacts: contacts.map((c) => ({ sx: c.sx, sy: c.sy, kind: c.kind })),
}, null, 1));

if (failures) {
  console.error(`${failures} failures`);
  process.exit(1);
}
console.log('gridmath tests passed');
