// Shared grid/viewport math for the browser frontend. Mirrors
// native/include/tiltpick/core.h exactly: same half-open, +U/+V boundary rule,
// same 1e-9 cell-unit snap epsilon. Keep the two in sync; tests/oracle checks
// them against the native reference.

export const SNAP_EPS = 1e-9;

export const Orientation = Object.freeze({
  INSIDE: 'inside',
  OUTSIDE: 'outside',
  DEGENERATE: 'degenerate',
});

export function snapEps(x) {
  const n = Math.round(x);
  if (Math.abs(x - n) <= SNAP_EPS) return n;
  return x;
}

// Point-in-quad via the same local-frame solve the native reference uses.
export function worldToModel(grid, wx, wy) {
  const { origin, u, v } = grid;
  const det = u[0] * v[1] - u[1] * v[0];
  if (det === 0) return null;
  const px = wx - origin[0];
  const py = wy - origin[1];
  const inv = 1 / det;
  return {
    col: (px * v[1] - py * v[0]) * inv,
    row: (u[0] * py - u[1] * px) * inv,
  };
}

export function modelToWorld(grid, col, row) {
  const { origin, u, v } = grid;
  return [origin[0] + col * u[0] + row * v[0], origin[1] + col * u[1] + row * v[1]];
}

// Screen -> world using the exact affine the frontend recorded.
export function applyAffine(m, x, y) {
  return { x: m.a * x + m.b * y + m.c, y: m.d * x + m.e * y + m.f };
}

export function invertAffine(m) {
  const det = m.a * m.e - m.b * m.d;
  const inv = 1 / det;
  return {
    a: m.e * inv,
    b: -m.b * inv,
    c: -(m.e * inv * m.c - m.b * inv * m.f),
    d: -m.d * inv,
    e: m.a * inv,
    f: -(-m.d * inv * m.c + m.a * inv * m.f),
  };
}

// The canonical pick. Returns {status, row, col}. Status is one of the
// Orientation values; row/col are -1 when not inside.
export function pickFast(grid, viewport, sx, sy) {
  if (!grid || grid.rows <= 0 || grid.cols <= 0) {
    return { status: Orientation.DEGENERATE, row: -1, col: -1 };
  }
  const det = grid.u[0] * grid.v[1] - grid.u[1] * grid.v[0];
  if (det === 0) return { status: Orientation.DEGENERATE, row: -1, col: -1 };
  const s2w = invertAffine(viewport.world_to_screen);
  const w = applyAffine(s2w, sx, sy);
  const m = worldToModel(grid, w.x, w.y);
  const col = snapEps(m.col);
  const row = snapEps(m.row);
  const cf = Math.floor(col);
  const rf = Math.floor(row);
  if (!Number.isFinite(cf) || !Number.isFinite(rf) ||
      cf < 0 || cf >= grid.cols || rf < 0 || rf >= grid.rows) {
    return { status: Orientation.OUTSIDE, row: -1, col: -1 };
  }
  return { status: Orientation.INSIDE, row: rf, col: cf };
}

// Per-cell reference containment. Solves the point in this cell's own local
// frame from its own vertices (independent of the global inverse), then applies
// the canonical snap + half-open rule. Mirrors native point_in_cell_snapped.
export function pointInCell(grid, row, col, wx, wy) {
  const q00 = modelToWorld(grid, col, row);
  const q10 = modelToWorld(grid, col + 1, row);
  const q01 = modelToWorld(grid, col, row + 1);
  const eux = q10[0] - q00[0], euy = q10[1] - q00[1];
  const evx = q01[0] - q00[0], evy = q01[1] - q00[1];
  const det = eux * evy - euy * evx;
  if (det === 0) return false;
  const px = wx - q00[0], py = wy - q00[1];
  const cLocal = (px * evy - py * evx) / det;
  const rLocal = (eux * py - euy * px) / det;
  const c = snapEps(col + cLocal);
  const r = snapEps(row + rLocal);
  return c >= col && c < col + 1 && r >= row && r < row + 1;
}

// Builds a world->screen affine from a camera state: rotate about a world
// centre, scale, then translate so the centre lands at (cx, cy) in screen px.
export function cameraAffine(cam) {
  const cs = Math.cos(cam.yaw) * cam.zoom;
  const sn = Math.sin(cam.yaw) * cam.zoom;
  const a = cs, b = -sn, d = sn, e = cs;
  return {
    a, b, d, e,
    c: cam.cx - (a * cam.center[0] + b * cam.center[1]),
    f: cam.cy - (d * cam.center[0] + e * cam.center[1]),
  };
}

export function affineEquals(p, q, eps = 1e-12) {
  return Math.abs(p.a - q.a) <= eps && Math.abs(p.b - q.b) <= eps &&
         Math.abs(p.c - q.c) <= eps && Math.abs(p.d - q.d) <= eps &&
         Math.abs(p.e - q.e) <= eps && Math.abs(p.f - q.f) <= eps;
}
