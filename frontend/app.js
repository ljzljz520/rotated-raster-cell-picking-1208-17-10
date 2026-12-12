import {
  Orientation, SNAP_EPS, applyAffine, cameraAffine, invertAffine, pickFast,
  pointInCell, worldToModel, modelToWorld,
} from './gridmath.js';

const DATA_URL = '../data/sample_sheet.json';
const IMAGE_BASE = '../data/';

const canvas = document.getElementById('stage');
const ctx = canvas.getContext('2d');
const readout = document.getElementById('readout');
const pickEl = document.getElementById('pick');
const countEl = document.getElementById('count');
const insideEl = document.getElementById('inside');
const emptyEl = document.getElementById('empty');
const checkEl = document.getElementById('check');
const exportBtn = document.getElementById('export');
const yawEl = document.getElementById('yaw');
const yawOut = document.getElementById('yawOut');
const zoomEl = document.getElementById('zoom');
const zoomOut = document.getElementById('zoomOut');
const heatOn = document.getElementById('heatOn');
const gridOn = document.getElementById('gridOn');
const autoCheck = document.getElementById('autoCheck');

let sheet = null;
let scanImg = null;
let heatImg = null;

const state = {
  cam: { yaw: 0, zoom: 1, center: [0, 0], cx: 0, cy: 0 },
  baseZoom: 1,
  dpr: 1,
  contacts: [],
  stats: { inside: 0, empty: 0, checkOk: 0, checkBad: 0 },
  hover: null,
  dragging: false,
  last: null,
  downs: null,
  shift: false,
};

function resize() {
  const rect = canvas.getBoundingClientRect();
  state.dpr = Math.max(1, Math.min(2, window.devicePixelRatio || 1));
  canvas.width = Math.round(rect.width * state.dpr);
  canvas.height = Math.round(rect.height * state.dpr);
  state.cam.cx = canvas.width / 2;
  state.cam.cy = canvas.height / 2;
  draw();
}

function viewport() {
  return {
    world_to_screen: cameraAffine(state.cam),
    w: canvas.width,
    h: canvas.height,
  };
}

function sheetCorners() {
  const { rows, cols } = sheet.grid;
  return [
    modelToWorld(sheet.grid, 0, 0),
    modelToWorld(sheet.grid, cols, 0),
    modelToWorld(sheet.grid, cols, rows),
    modelToWorld(sheet.grid, 0, rows),
  ];
}

function fitSheet() {
  const c = sheetCorners();
  let minx = Infinity, miny = Infinity, maxx = -Infinity, maxy = -Infinity;
  for (const [x, y] of c) {
    minx = Math.min(minx, x); maxx = Math.max(maxx, x);
    miny = Math.min(miny, y); maxy = Math.max(maxy, y);
  }
  state.cam.center = [(minx + maxx) / 2, (miny + maxy) / 2];
  const rect = canvas.getBoundingClientRect();
  state.baseZoom = Math.min(rect.width / (maxx - minx), rect.height / (maxy - miny)) * 0.92;
  state.cam.zoom = state.baseZoom * state.dpr;
  state.cam.yaw = 0;
  syncControls();
}

function syncControls() {
  yawEl.value = String(Math.round((state.cam.yaw * 180) / Math.PI));
  yawOut.textContent = `${yawEl.value}°`;
  const pct = Math.round((state.cam.zoom / state.baseZoom / state.dpr) * 100);
  zoomEl.value = String(Math.max(5, Math.min(400, pct)) / 100);
  zoomOut.textContent = `${pct}%`;
}

// ---------------------------------------------------------------- rendering

function draw() {
  if (!sheet) return;
  const { grid } = sheet;
  ctx.setTransform(1, 0, 0, 1, 0, 0);
  ctx.clearRect(0, 0, canvas.width, canvas.height);
  ctx.fillStyle = '#0e1014';
  ctx.fillRect(0, 0, canvas.width, canvas.height);

  const m = cameraAffine(state.cam);
  const corners = sheetCorners();

  // Paper.
  ctx.beginPath();
  corners.forEach(([x, y], i) => {
    const p = applyAffine(m, x, y);
    if (i === 0) ctx.moveTo(p.x, p.y); else ctx.lineTo(p.x, p.y);
  });
  ctx.closePath();
  ctx.fillStyle = '#f4f1e8';
  ctx.fill();

  // Scan. Draw the image into the sheet quad using the image->world matrix.
  if (scanImg) {
    drawImageInSheet(m, scanImg, sheet.world_to_image_px, sheet.image_px);
  }

  // Heat raster, also in grid space (row/col spans the whole sheet).
  if (heatOn.checked && heatImg) {
    const gi = {
      origin: grid.origin,
      // heat raster (col,row) -> world is the same grid basis.
      u: grid.u,
      v: grid.v,
      rows: grid.rows,
      cols: grid.cols,
    };
    // The heat image maps pixel (0..w, 0..h) onto model (0..cols, 0..rows).
    const pxToModel = {
      a: grid.cols / heatImg.naturalWidth, b: 0, c: 0,
      d: 0, e: grid.rows / heatImg.naturalHeight, f: 0,
    };
    drawHeat(m, heatImg, pxToModel);
  }

  // Vector grid outline.
  if (gridOn.checked) drawGrid(m, grid);

  // Hover cell outline.
  if (state.hover && state.hover.status === Orientation.INSIDE) {
    drawCell(m, grid, state.hover.row, state.hover.col, 'rgba(255,207,61,0.25)',
             'rgba(255,207,61,0.95)', 2);
  }

  // Sheet outline.
  ctx.beginPath();
  corners.forEach(([x, y], i) => {
    const p = applyAffine(m, x, y);
    if (i === 0) ctx.moveTo(p.x, p.y); else ctx.lineTo(p.x, p.y);
  });
  ctx.closePath();
  ctx.strokeStyle = 'rgba(255,255,255,0.55)';
  ctx.lineWidth = 1.5;
  ctx.stroke();

  // Fiducial markers at the four corners.
  const fid = sheet.fiducials || corners;
  ctx.strokeStyle = 'rgba(220,40,30,0.9)';
  ctx.lineWidth = 2;
  fid.forEach(([x, y], i) => {
    const p = applyAffine(m, x, y);
    const r = 10;
    ctx.beginPath();
    ctx.arc(p.x, p.y, r, 0, Math.PI * 2);
    ctx.moveTo(p.x - r * 1.6, p.y - r * 1.6);
    ctx.lineTo(p.x + r * 1.6, p.y + r * 1.6);
    ctx.moveTo(p.x + r * 1.6, p.y - r * 1.6);
    ctx.lineTo(p.x - r * 1.6, p.y + r * 1.6);
    ctx.stroke();
    ctx.fillStyle = 'rgba(220,40,30,0.95)';
    ctx.font = 'bold 14px sans-serif';
    ctx.fillText(`C${i}`, p.x + r * 1.9, p.y - r * 1.4);
  });
}

// Draws `img` so its pixel rectangle is mapped through the sheet's
// image-pixel->world transform and the current world->screen affine.
function drawImageInSheet(m, img, worldToImage, imagePx) {
  const w = imagePx?.w || img.naturalWidth;
  const h = imagePx?.h || img.naturalHeight;
  // Compose: image px -> world -> screen.
  const imgToWorld = {
    a: 1 / worldToImage.a, b: 0, c: -worldToImage.c / worldToImage.a,
    d: 0, e: 1 / worldToImage.e, f: -worldToImage.f / worldToImage.e,
  };
  // screen = m * imgToWorld
  const a = m.a * imgToWorld.a + m.b * imgToWorld.d;
  const b = m.a * imgToWorld.b + m.b * imgToWorld.e;
  const c = m.a * imgToWorld.c + m.b * imgToWorld.f + m.c;
  const d = m.d * imgToWorld.a + m.e * imgToWorld.d;
  const e = m.d * imgToWorld.b + m.e * imgToWorld.e;
  const f = m.d * imgToWorld.c + m.e * imgToWorld.f + m.f;
  ctx.save();
  ctx.imageSmoothingEnabled = true;
  ctx.imageSmoothingQuality = 'high';
  ctx.setTransform(a, d, b, e, c, f);
  ctx.drawImage(img, 0, 0, w, h);
  ctx.restore();
}

function drawHeat(m, img, pxToModel) {
  // model (col,row) -> world via the grid basis, then viewport.
  const { grid } = sheet;
  const modelToWorldM = {
    a: grid.u[0], b: grid.v[0], c: grid.origin[0],
    d: grid.u[1], e: grid.v[1], f: grid.origin[1],
  };
  const combined = compose(m, compose(modelToWorldM, pxToModel));
  ctx.save();
  ctx.globalAlpha = 0.62;
  ctx.imageSmoothingEnabled = true;
  ctx.setTransform(combined.a, combined.d, combined.b, combined.e, combined.c, combined.f);
  ctx.drawImage(img, 0, 0, img.naturalWidth, img.naturalHeight);
  ctx.restore();
}

function compose(o, i) {
  return {
    a: o.a * i.a + o.b * i.d,
    b: o.a * i.b + o.b * i.e,
    c: o.a * i.c + o.b * i.f + o.c,
    d: o.d * i.a + o.e * i.d,
    e: o.d * i.b + o.e * i.e,
    f: o.d * i.c + o.e * i.f + o.f,
  };
}

function drawGrid(m, grid) {
  ctx.save();
  ctx.strokeStyle = 'rgba(40,120,200,0.55)';
  ctx.lineWidth = 1;
  const step = 50;
  for (let c = 0; c <= grid.cols; c += step) {
    strokeLine(m, modelToWorld(grid, c, 0), modelToWorld(grid, c, grid.rows));
  }
  for (let r = 0; r <= grid.rows; r += step) {
    strokeLine(m, modelToWorld(grid, 0, r), modelToWorld(grid, grid.cols, r));
  }
  ctx.restore();
}

function strokeLine(m, a, b) {
  const p = applyAffine(m, a[0], a[1]);
  const q = applyAffine(m, b[0], b[1]);
  ctx.beginPath();
  ctx.moveTo(p.x, p.y);
  ctx.lineTo(q.x, q.y);
  ctx.stroke();
}

function drawCell(m, grid, row, col, fill, stroke, width) {
  const q = [
    modelToWorld(grid, col, row),
    modelToWorld(grid, col + 1, row),
    modelToWorld(grid, col + 1, row + 1),
    modelToWorld(grid, col, row + 1),
  ];
  ctx.beginPath();
  q.forEach(([x, y], i) => {
    const p = applyAffine(m, x, y);
    if (i === 0) ctx.moveTo(p.x, p.y); else ctx.lineTo(p.x, p.y);
  });
  ctx.closePath();
  ctx.fillStyle = fill;
  ctx.fill();
  ctx.strokeStyle = stroke;
  ctx.lineWidth = width;
  ctx.stroke();
}

// ---------------------------------------------------------------- picking

function canvasPoint(ev) {
  const r = canvas.getBoundingClientRect();
  return {
    x: (ev.clientX - r.left) * (canvas.width / r.width),
    y: (ev.clientY - r.top) * (canvas.height / r.height),
  };
}

function doPick(sx, sy) {
  return pickFast(sheet.grid, viewport(), sx, sy);
}

function showPick(res) {
  if (res.status === Orientation.INSIDE) {
    pickEl.textContent = `row ${res.row}  ·  col ${res.col}`;
    readout.textContent = `row ${res.row}, col ${res.col}`;
  } else if (res.status === Orientation.OUTSIDE) {
    pickEl.textContent = 'outside grid';
    readout.textContent = 'outside grid — no cell';
  } else {
    pickEl.textContent = 'degenerate transform';
    readout.textContent = 'degenerate transform';
  }
}

function recordContact(sx, sy, dragging, down) {
  const vp = viewport();
  const res = pickFast(sheet.grid, vp, sx, sy);
  const contact = {
    seq: state.contacts.length + 1,
    sx, sy,
    down_sx: down ? down.x : sx,
    down_sy: down ? down.y : sy,
    dragging: !!dragging,
    fast: { status: res.status, row: res.row, col: res.col },
    viewport: {
      a: vp.world_to_screen.a, b: vp.world_to_screen.b, c: vp.world_to_screen.c,
      d: vp.world_to_screen.d, e: vp.world_to_screen.e, f: vp.world_to_screen.f,
      w: vp.w, h: vp.h,
    },
  };

  if (res.status === Orientation.INSIDE) state.stats.inside++;
  else state.stats.empty++;

  if (autoCheck.checked) {
    // Independent per-cell check: invert the recorded viewport, find the model
    // coordinate, then verify the chosen cell's polygon actually contains it.
    const inv = invertAffine(vp.world_to_screen);
    const w = applyAffine(inv, sx, sy);
    let ok;
    if (res.status === Orientation.INSIDE) {
      ok = pointInCell(sheet.grid, res.row, res.col, w.x, w.y);
    } else {
      // Outside: no cell in the 3x3 model neighbourhood may contain it.
      const md = worldToModel(sheet.grid, w.x, w.y);
      const cr = Math.floor(md.col + 0.5), rr = Math.floor(md.row + 0.5);
      ok = true;
      for (let r = rr - 1; r <= rr + 1 && ok; r++) {
        for (let c = cr - 1; c <= cr + 1 && ok; c++) {
          if (r < 0 || c < 0 || r >= sheet.grid.rows || c >= sheet.grid.cols) continue;
          if (pointInCell(sheet.grid, r, c, w.x, w.y)) ok = false;
        }
      }
    }
    contact.check = ok;
    if (ok) state.stats.checkOk++; else state.stats.checkBad++;
  }

  state.contacts.push(contact);
  updateStats();
  return contact;
}

function updateStats() {
  countEl.textContent = String(state.contacts.length);
  insideEl.textContent = String(state.stats.inside);
  emptyEl.textContent = String(state.stats.empty);
  exportBtn.disabled = state.contacts.length === 0;
  if (!autoCheck.checked) {
    checkEl.textContent = `${state.contacts.length} contacts recorded (checks off)`;
    checkEl.className = 'checkout';
  } else if (state.stats.checkBad === 0) {
    checkEl.textContent = `all ${state.stats.checkOk} contacts pass per-cell check`;
    checkEl.className = 'checkout';
  } else {
    checkEl.textContent = `${state.stats.checkBad} / ${state.contacts.length} fail per-cell check`;
    checkEl.className = 'checkout bad';
  }
}

function exportContacts() {
  const payload = {
    note: 'tiltpick frontend export: real contacts with exact viewport affine',
    grid: {
      rows: sheet.grid.rows, cols: sheet.grid.cols,
      origin: sheet.grid.origin, u: sheet.grid.u, v: sheet.grid.v,
    },
    contacts: state.contacts.map((c) => ({
      seq: c.seq, sx: c.sx, sy: c.sy,
      down_sx: c.down_sx, down_sy: c.down_sy, dragging: c.dragging,
      fast: c.fast,
      check: c.check,
      viewport: c.viewport,
    })),
  };
  const blob = new Blob([JSON.stringify(payload, null, 2)], { type: 'application/json' });
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = `tiltpick-contacts-${Date.now()}.json`;
  a.click();
  URL.revokeObjectURL(url);
}

// ---------------------------------------------------------------- input

canvas.addEventListener('pointerdown', (ev) => {
  const p = canvasPoint(ev);
  state.dragging = true;
  state.downs = p;
  state.last = p;
  canvas.setPointerCapture(ev.pointerId);
});

canvas.addEventListener('pointermove', (ev) => {
  const p = canvasPoint(ev);
  if (state.dragging && state.last) {
    const dx = p.x - state.last.x, dy = p.y - state.last.y;
    if (Math.hypot(dx, dy) > 0.5) {
      // Pan: move camera centre against the screen delta in world units.
      const inv = invertAffine(cameraAffine(state.cam));
      const a = applyAffine(inv, state.last.x, state.last.y);
      const b = applyAffine(inv, p.x, p.y);
      state.cam.center[0] += a.x - b.x;
      state.cam.center[1] += a.y - b.y;
      state.last = p;
      draw();
    }
  }
  state.hover = doPick(p.x, p.y);
  showPick(state.hover);
  draw();
});

canvas.addEventListener('pointerup', (ev) => {
  const p = canvasPoint(ev);
  const down = state.downs;
  state.dragging = false;
  const moved = down ? Math.hypot(p.x - down.x, p.y - down.y) : 0;
  const isDrag = moved >= 3;
  const c = recordContact(p.x, p.y, isDrag, down);
  showPick(c.fast);
  draw();
  state.downs = null;
  state.last = null;
});

canvas.addEventListener('wheel', (ev) => {
  ev.preventDefault();
  if (ev.shiftKey) {
    state.cam.yaw += (ev.deltaY > 0 ? 1 : -1) * (Math.PI / 36);
  } else {
    const factor = Math.exp(-ev.deltaY * 0.0015);
    // Zoom about the cursor.
    const r = canvas.getBoundingClientRect();
    const sx = (ev.clientX - r.left) * (canvas.width / r.width);
    const sy = (ev.clientY - r.top) * (canvas.height / r.height);
    const inv = invertAffine(cameraAffine(state.cam));
    const before = applyAffine(inv, sx, sy);
    state.cam.zoom *= factor;
    const after = applyAffine(invertAffine(cameraAffine(state.cam)), sx, sy);
    state.cam.center[0] += before.x - after.x;
    state.cam.center[1] += before.y - after.y;
  }
  syncControls();
  draw();
}, { passive: false });

yawEl.addEventListener('input', () => {
  state.cam.yaw = (Number(yawEl.value) * Math.PI) / 180;
  yawOut.textContent = `${yawEl.value}°`;
  draw();
});

zoomEl.addEventListener('input', () => {
  state.cam.zoom = state.baseZoom * state.dpr * Number(zoomEl.value);
  zoomOut.textContent = `${Math.round(Number(zoomEl.value) * 100)}%`;
  draw();
});

heatOn.addEventListener('change', draw);
gridOn.addEventListener('change', draw);
autoCheck.addEventListener('change', updateStats);
exportBtn.addEventListener('click', exportContacts);
document.getElementById('fit').addEventListener('click', () => {
  fitSheet();
  draw();
});
document.getElementById('reset').addEventListener('click', () => {
  state.contacts = [];
  state.stats = { inside: 0, empty: 0, checkOk: 0, checkBad: 0 };
  updateStats();
  fitSheet();
  draw();
});
document.getElementById('clear').addEventListener('click', () => {
  state.contacts = [];
  state.stats = { inside: 0, empty: 0, checkOk: 0, checkBad: 0 };
  updateStats();
  draw();
});

// Expose a tiny API for headless harnesses (node + jsdom, or the browser
// console) so contacts can be driven without a real pointer device.
window.tiltpick = {
  ready: false,
  viewport,
  pickAt: (sx, sy) => doPick(sx, sy),
  recordAt: (sx, sy, dragging = false, down = null) => recordContact(sx, sy, dragging, down),
  setCamera: (cam) => { Object.assign(state.cam, cam); syncControls(); draw(); },
  camera: () => ({ ...state.cam }),
  exportPayload: () => ({
    grid: {
      rows: sheet.grid.rows, cols: sheet.grid.cols,
      origin: sheet.grid.origin, u: sheet.grid.u, v: sheet.grid.v,
    },
    contacts: state.contacts.map((c) => ({ ...c })),
  }),
  contacts: () => state.contacts,
  fitSheet,
};

// ---------------------------------------------------------------- boot

async function boot() {
  const res = await fetch(DATA_URL);
  sheet = await res.json();
  scanImg = await loadImage(IMAGE_BASE + sheet.image);
  const heatPath = sheet.heat || sheet.image.replace(/\.[^.]+$/, '.png');
  heatImg = await loadImage(IMAGE_BASE + heatPath).catch(() => null);

  window.addEventListener('resize', resize);
  resize();
  fitSheet();
  draw();
  window.tiltpick.ready = true;
}

function loadImage(src) {
  return new Promise((resolve, reject) => {
    const img = new Image();
    img.onload = () => resolve(img);
    img.onerror = () => reject(new Error(`failed to load ${src}`));
    img.src = src;
  });
}

boot().catch((err) => {
  console.error(err);
  readout.textContent = String(err.message || err);
});

// Re-export a couple of helpers used by tests.
export { SNAP_EPS, pickFast, pointInCell };
