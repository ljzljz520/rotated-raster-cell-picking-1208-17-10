// Headless harness for the real frontend modules. Builds a minimal DOM/canvas
// shim, imports app.js unmodified, drives genuine pointer-style contacts
// through the public window.tiltpick API, and writes the exported contact set
// so tests/verify_frontend_native.sh can replay it through the native pickers.
//
// Usage: node frontend/test/harness.mjs [out.json]
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const here = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(here, '../..');
const outPath = process.argv[2] || path.join(here, 'frontend_contacts.json');

// ---------------------------------------------------------------- DOM shim
class ClassList {
  constructor() { this.set = new Set(); }
  add(...c) { c.forEach((x) => this.set.add(x)); }
  remove(...c) { c.forEach((x) => this.set.delete(x)); }
  contains(c) { return this.set.has(c); }
  toggle(c) { this.set.has(c) ? this.set.delete(c) : this.set.add(c); }
}

class El {
  constructor(tag) {
    this.tagName = tag.toUpperCase();
    this.children = [];
    this.style = {};
    this.dataset = {};
    this.classList = new ClassList();
    this._listeners = {};
    this.value = '';
    this.textContent = '';
    this.checked = false;
    this.disabled = false;
    this.width = 900;
    this.height = 720;
    this._rect = { left: 0, top: 0, width: 900, height: 720 };
  }
  addEventListener(type, fn) { (this._listeners[type] ||= []).push(fn); }
  removeEventListener(type, fn) {
    const a = this._listeners[type] || [];
    const i = a.indexOf(fn);
    if (i >= 0) a.splice(i, 1);
  }
  dispatch(type, ev = {}) {
    (this._listeners[type] || []).forEach((fn) => fn({ type, preventDefault() {}, ...ev }));
  }
  getBoundingClientRect() { return this._rect; }
  setPointerCapture() {}
  releasePointerCapture() {}
  click() { this.dispatch('click'); }
  appendChild(c) { this.children.push(c); return c; }
  setAttribute(k, v) { this[k] = v; }
  getContext() { return ctx2d; }
}

// A canvas 2D context that records nothing but supports the call sequence app.js
// uses. drawImage/fill/stroke are no-ops in headless mode.
const ctx2d = new Proxy({
  canvas: null,
  setTransform() {}, save() {}, restore() {}, clearRect() {}, fillRect() {},
  beginPath() {}, moveTo() {}, lineTo() {}, closePath() {}, arc() {}, fill() {},
  stroke() {}, drawImage() {}, fillText() {}, measureText: () => ({ width: 0 }),
}, { get(t, k) { return k in t ? t[k] : () => {}; }, set(t, k, v) { t[k] = v; return true; } });

const elements = new Map();
function el(id) {
  if (!elements.has(id)) {
    const e = new El(id === 'stage' ? 'canvas' : 'div');
    e.id = id;
    elements.set(id, e);
  }
  return elements.get(id);
}

const document = {
  // Lazily create any id the app asks for, mirroring a static page that has all
  // of them.
  getElementById: (id) => el(id),
  createElement: (tag) => new El(tag),
  body: new El('body'),
};

// Range inputs start at their HTML defaults; checkboxes as authored.
el('yaw').value = '0';
el('zoom').value = '1';
el('heatOn').checked = true;
el('gridOn').checked = false;
el('autoCheck').checked = true;

// ---------------------------------------------------------------- fetch/img
class FakeImage {
  constructor() { this.naturalWidth = 250; this.naturalHeight = 300; }
  set src(v) { this._src = v; queueMicrotask(() => this.onload && this.onload()); }
  get src() { return this._src; }
}

globalThis.window = globalThis;
globalThis.document = document;
globalThis.Image = FakeImage;
globalThis.devicePixelRatio = 1;
globalThis.URL.createObjectURL = () => 'blob:fake';
globalThis.URL.revokeObjectURL = () => {};
globalThis.fetch = async (url) => {
  const p = path.join(root, url.replace(/^\.\.\//, ''));
  const text = fs.readFileSync(p, 'utf8');
  return { ok: true, json: async () => JSON.parse(text), text: async () => text };
};
globalThis.addEventListener = () => {};
globalThis.Blob = class { constructor(parts) { this.parts = parts; } };

// ---------------------------------------------------------------- load app
await import(path.join(root, 'frontend/app.js'));
const tp = window.tiltpick;

// Wait for boot() to finish loading the sheet and images.
for (let i = 0; i < 200 && !tp.ready; i++) await new Promise((r) => setTimeout(r, 10));
if (!tp.ready) throw new Error('frontend never became ready');

// ---------------------------------------------------------------- drive it
// Reproduce a realistic interaction: several camera states, each with a batch
// of contacts at cell centres, exact cell edges, and points outside the sheet.
const sheet = JSON.parse(fs.readFileSync(path.join(root, 'data/sample_sheet.json'), 'utf8'));
const { grid } = sheet;

function setCamera(yawDeg, zoomMul, ox = 0, oy = 0) {
  tp.fitSheet();
  const base = tp.camera();
  tp.setCamera({
    yaw: (yawDeg * Math.PI) / 180,
    zoom: base.zoom * zoomMul,
    center: [base.center[0] + ox * base.zoom, base.center[1] + oy * base.zoom],
  });
}

// model -> screen through the live viewport.
function screenOf(col, row) {
  const { world_to_screen: m } = tp.viewport();
  const u = grid.u, v = grid.v, o = grid.origin;
  const wx = o[0] + col * u[0] + row * v[0];
  const wy = o[1] + col * u[1] + row * v[1];
  // Match the canvas resolution the app uses (CSS px * dpr).
  return { x: m.a * wx + m.b * wy + m.c, y: m.d * wx + m.e * wy + m.f };
}

let seed = 424242;
const rnd = () => ((seed = (seed * 1103515245 + 12345) & 0x7fffffff) / 0x7fffffff);

const configs = [
  { yaw: 0, zoom: 1.0, ox: 0, oy: 0 },
  { yaw: 27, zoom: 1.0, ox: 0, oy: 0 },
  { yaw: -63, zoom: 2.4, ox: 0.15, oy: -0.1 },
  { yaw: 155, zoom: 0.4, ox: 0, oy: 0 },
  { yaw: 8, zoom: 6.0, ox: -0.2, oy: 0.25 },
];

let recorded = 0;
for (const cfg of configs) {
  setCamera(cfg.yaw, cfg.zoom, cfg.ox, cfg.oy);
  const { w, h } = tp.viewport();

  // Contacts at random cell centres.
  for (let n = 0; n < 120; n++) {
    const col = Math.floor(rnd() * grid.cols);
    const row = Math.floor(rnd() * grid.rows);
    const s = screenOf(col + 0.5, row + 0.5);
    if (s.x >= 0 && s.x < w && s.y >= 0 && s.y < h) {
      tp.recordAt(s.x, s.y, false, s);
      recorded++;
    }
  }
  // Contacts exactly on cell edges (the boundary rule).
  for (let n = 0; n < 120; n++) {
    const col = Math.floor(rnd() * (grid.cols - 1));
    const row = Math.floor(rnd() * (grid.rows - 1));
    const t = 0.1 + 0.8 * rnd();
    const edge = n % 4;
    let c = col + t, r = row + t;
    if (edge === 0) c = col;
    else if (edge === 1) c = col + 1;
    else if (edge === 2) r = row;
    else r = row + 1;
    const s = screenOf(c, r);
    if (s.x >= 0 && s.x < w && s.y >= 0 && s.y < h) {
      tp.recordAt(s.x, s.y, false, s);
      recorded++;
    }
  }
  // A few clearly-outside contacts.
  for (let n = 0; n < 12; n++) {
    tp.recordAt(-30 - n * 7, -20 - n * 11, false, null);
    recorded++;
  }
}

const payload = tp.exportPayload();
fs.writeFileSync(outPath, JSON.stringify({ ...payload, note: 'headless harness' }, null, 1));

const inside = payload.contacts.filter((c) => c.fast.status === 'inside').length;
const empty = payload.contacts.length - inside;
const checkBad = payload.contacts.filter((c) => c.check === false).length;
console.log(`recorded=${recorded} exported=${payload.contacts.length} inside=${inside} empty=${empty} per-cell-check-failures=${checkBad}`);
fs.writeFileSync(outPath.replace(/\.json$/, '.stats.json'), JSON.stringify({ recorded, inside, empty, checkBad }));

if (checkBad > 0) {
  console.error('per-cell self-check failures present');
  process.exit(1);
}
