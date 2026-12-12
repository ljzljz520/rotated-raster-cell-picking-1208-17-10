#include "tiltpick/core.h"

#include <algorithm>
#include <climits>

namespace tiltpick {

Vec2 apply(const Affine& m, Vec2 p) {
  return {m.a * p.x + m.b * p.y + m.c, m.d * p.x + m.e * p.y + m.f};
}

Affine invert(const Affine& m) {
  const double det = m.a * m.e - m.b * m.d;
  const double inv = 1.0 / det;
  Affine r;
  r.a = m.e * inv;
  r.b = -m.b * inv;
  r.d = -m.d * inv;
  r.e = m.a * inv;
  r.c = -(r.a * m.c + r.b * m.f);
  r.f = -(r.d * m.c + r.e * m.f);
  return r;
}

Affine compose(const Affine& outer, const Affine& inner) {
  Affine r;
  r.a = outer.a * inner.a + outer.b * inner.d;
  r.b = outer.a * inner.b + outer.b * inner.e;
  r.c = outer.a * inner.c + outer.b * inner.f + outer.c;
  r.d = outer.d * inner.a + outer.e * inner.d;
  r.e = outer.d * inner.b + outer.e * inner.e;
  r.f = outer.d * inner.c + outer.e * inner.f + outer.f;
  return r;
}

Affine affine_from_basis(Vec2 origin, Vec2 u, Vec2 v) {
  return {u.x, v.x, origin.x, u.y, v.y, origin.y};
}

Affine rotation_scale_translate(double radians, double scale, Vec2 t) {
  const double cs = std::cos(radians) * scale;
  const double sn = std::sin(radians) * scale;
  return {cs, -sn, t.x, sn, cs, t.y};
}

double snap_eps(double x) {
  const double n = std::nearbyint(x);
  if (std::fabs(x - n) <= kSnapEps) return n;
  return x;
}

bool world_to_model(const Grid& grid, Vec2 world, double* col, double* row) {
  const double det = grid.det();
  if (det == 0.0) return false;
  const Vec2 p = sub(world, grid.origin);
  const double inv = 1.0 / det;
  // Solving p = col*u + row*v with Cramer's rule in fixed determinant order.
  *col = (p.x * grid.v.y - p.y * grid.v.x) * inv;
  *row = (grid.u.x * p.y - grid.u.y * p.x) * inv;
  return true;
}

void model_to_cell(const Grid& grid, double col, double row, int* r, int* c) {
  (void)grid;
  // Half-open [c, c+1) x [r, r+1): the +U/+V edge belongs to the next cell.
  const double c_f = std::floor(snap_eps(col));
  const double r_f = std::floor(snap_eps(row));
  *c = static_cast<int>(c_f);
  *r = static_cast<int>(r_f);
}

Pick pick_fast(const Grid& grid, const Viewport& vp, double sx, double sy) {
  Pick p;
  if (!grid.valid()) {
    p.status = PickStatus::Degenerate;
    return p;
  }
  const Affine screen_to_world = invert(vp.world_to_screen);
  const Vec2 world = apply(screen_to_world, {sx, sy});
  double col = 0.0, row = 0.0;
  if (!world_to_model(grid, world, &col, &row)) {
    p.status = PickStatus::Degenerate;
    return p;
  }
  int r = 0, c = 0;
  model_to_cell(grid, col, row, &r, &c);
  if (c < 0 || c >= grid.cols || r < 0 || r >= grid.rows) {
    p.status = PickStatus::OutsideGrid;
    return p;
  }
  p.status = PickStatus::Inside;
  p.row = r;
  p.col = c;
  return p;
}

namespace {

struct Bounds {
  Vec2 lo;
  Vec2 hi;
};

Bounds cell_bounds(const Grid& grid, int r, int c) {
  const Vec2 p0 = grid.corner(r, c);
  const Vec2 p1 = grid.corner(r, c + 1);
  const Vec2 p2 = grid.corner(r + 1, c + 1);
  const Vec2 p3 = grid.corner(r + 1, c);
  Bounds b;
  b.lo.x = std::min(std::min(p0.x, p1.x), std::min(p2.x, p3.x));
  b.lo.y = std::min(std::min(p0.y, p1.y), std::min(p2.y, p3.y));
  b.hi.x = std::max(std::max(p0.x, p1.x), std::max(p2.x, p3.x));
  b.hi.y = std::max(std::max(p0.y, p1.y), std::max(p2.y, p3.y));
  return b;
}

int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

// Reference containment: solve the point in this cell's own local frame using
// that cell's own vertices, then classify with the canonical half-open rule.
// Deliberately does not share the fast path's precomputed global inverse.
bool point_in_cell_snapped(const Grid& grid, int r, int c, Vec2 w) {
  const Vec2 q00 = grid.corner(r, c);
  const Vec2 q10 = grid.corner(r, c + 1);
  const Vec2 q01 = grid.corner(r + 1, c);
  const Vec2 eu = sub(q10, q00);
  const Vec2 ev = sub(q01, q00);
  const double det = cross(eu, ev);
  if (det == 0.0) return false;
  const Vec2 p = sub(w, q00);
  const double col = snap_eps(c + cross(p, ev) / det);
  const double row = snap_eps(r + cross(eu, p) / det);
  return col >= static_cast<double>(c) && col < static_cast<double>(c + 1) &&
         row >= static_cast<double>(r) && row < static_cast<double>(r + 1);
}

double snap_pad(const Grid& grid) {
  return kSnapEps * (length(grid.u) + length(grid.v)) * 8.0 + 1e-12;
}

Bounds padded_bounds(const Grid& grid, double pad) {
  const Vec2 c0 = grid.corner(0, 0);
  const Vec2 c1 = grid.corner(0, grid.cols);
  const Vec2 c2 = grid.corner(grid.rows, grid.cols);
  const Vec2 c3 = grid.corner(grid.rows, 0);
  Bounds b;
  b.lo = {std::min(std::min(c0.x, c1.x), std::min(c2.x, c3.x)) - pad,
          std::min(std::min(c0.y, c1.y), std::min(c2.y, c3.y)) - pad};
  b.hi = {std::max(std::max(c0.x, c1.x), std::max(c2.x, c3.x)) + pad,
          std::max(std::max(c0.y, c1.y), std::max(c2.y, c3.y)) + pad};
  return b;
}

}  // namespace

GridIndex build_index(const Grid& grid, double bin_target) {
  GridIndex idx;
  if (!grid.valid()) return idx;
  idx.pad = snap_pad(grid);
  const Bounds bnd = padded_bounds(grid, idx.pad);
  idx.bounds_min = bnd.lo;
  idx.bounds_max = bnd.hi;

  const double span_x = std::max(bnd.hi.x - bnd.lo.x, 1e-12);
  const double span_y = std::max(bnd.hi.y - bnd.lo.y, 1e-12);
  // Aim for bins holding roughly a 4x4 patch of cell bounding boxes.
  const double cell_count =
      std::max(1.0, static_cast<double>(grid.rows) * grid.cols);
  const double bins_wanted =
      bin_target > 0.0 ? bin_target : std::max(1.0, cell_count / 16.0);
  double nx = std::ceil(std::sqrt(bins_wanted * span_x / span_y));
  nx = std::max(1.0, std::min(nx, 4096.0));
  double ny = std::max(1.0, std::ceil(bins_wanted / nx));
  ny = std::min(ny, 4096.0);
  idx.bin_w = span_x / nx;
  idx.bin_h = span_y / ny;
  idx.bin_cols = std::max(1, static_cast<int>(std::ceil(span_x / idx.bin_w)) + 1);
  idx.bin_rows = std::max(1, static_cast<int>(std::ceil(span_y / idx.bin_h)) + 1);

  const size_t nbins =
      static_cast<size_t>(idx.bin_cols) * static_cast<size_t>(idx.bin_rows);
  std::vector<uint32_t> counts(nbins, 0);

  auto bin_range = [&](const Bounds& b, int* x0, int* x1, int* y0, int* y1) {
    *x0 = clampi(static_cast<int>(std::floor((b.lo.x - bnd.lo.x) / idx.bin_w)),
                 0, idx.bin_cols - 1);
    *x1 = clampi(static_cast<int>(std::floor((b.hi.x - bnd.lo.x) / idx.bin_w)),
                 0, idx.bin_cols - 1);
    *y0 = clampi(static_cast<int>(std::floor((b.lo.y - bnd.lo.y) / idx.bin_h)),
                 0, idx.bin_rows - 1);
    *y1 = clampi(static_cast<int>(std::floor((b.hi.y - bnd.lo.y) / idx.bin_h)),
                 0, idx.bin_rows - 1);
  };

  for (int r = 0; r < grid.rows; ++r)
    for (int c = 0; c < grid.cols; ++c) {
      int x0, x1, y0, y1;
      bin_range(cell_bounds(grid, r, c), &x0, &x1, &y0, &y1);
      for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x)
          counts[static_cast<size_t>(y) * idx.bin_cols + x]++;
    }

  idx.offsets.assign(nbins + 1, 0);
  for (size_t i = 0; i < nbins; ++i) idx.offsets[i + 1] = idx.offsets[i] + counts[i];
  idx.cells.assign(idx.offsets[nbins], 0);
  std::vector<uint32_t> cursor(idx.offsets.begin(), idx.offsets.end() - 1);
  for (int r = 0; r < grid.rows; ++r)
    for (int c = 0; c < grid.cols; ++c) {
      int x0, x1, y0, y1;
      bin_range(cell_bounds(grid, r, c), &x0, &x1, &y0, &y1);
      const uint32_t id = static_cast<uint32_t>(r) * grid.cols + c;
      for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x)
          idx.cells[cursor[static_cast<size_t>(y) * idx.bin_cols + x]++] = id;
    }
  return idx;
}


Pick pick_ref_world(const Grid& grid, const GridIndex& index, Vec2 w) {
  Pick p;
  if (!grid.valid()) {
    p.status = PickStatus::Degenerate;
    return p;
  }
  if (w.x < index.bounds_min.x || w.x > index.bounds_max.x ||
      w.y < index.bounds_min.y || w.y > index.bounds_max.y) {
    p.status = PickStatus::OutsideGrid;
    return p;
  }
  const int bx = clampi(static_cast<int>(std::floor((w.x - index.bounds_min.x) / index.bin_w)),
                        0, index.bin_cols - 1);
  const int by = clampi(static_cast<int>(std::floor((w.y - index.bounds_min.y) / index.bin_h)),
                        0, index.bin_rows - 1);
  // A point can sit exactly on a bin boundary while its owning cell, whose
  // bounding box was bucketed by its own extent, landed on the other side.
  // Search the 3x3 neighbourhood; that makes the reference independent of bin
  // assignment at the cost of a few extra cell tests.
  uint32_t best = 0;
  bool found = false;
  for (int y = std::max(0, by - 1); y <= std::min(index.bin_rows - 1, by + 1); ++y) {
    for (int x = std::max(0, bx - 1); x <= std::min(index.bin_cols - 1, bx + 1); ++x) {
      const size_t bin = static_cast<size_t>(y) * index.bin_cols + x;
      for (uint32_t k = index.offsets[bin]; k < index.offsets[bin + 1]; ++k) {
        const uint32_t id = index.cells[k];
        const int r = static_cast<int>(id / static_cast<uint32_t>(grid.cols));
        const int c = static_cast<int>(id % static_cast<uint32_t>(grid.cols));
        if (!point_in_cell_snapped(grid, r, c, w)) continue;
        if (!found || id > best) best = id;
        found = true;
      }
    }
  }
  if (!found) {
    p.status = PickStatus::OutsideGrid;
    return p;
  }
  p.status = PickStatus::Inside;
  p.row = static_cast<int>(best / static_cast<uint32_t>(grid.cols));
  p.col = static_cast<int>(best % static_cast<uint32_t>(grid.cols));
  return p;
}

Pick pick_ref(const Grid& grid, const GridIndex& index, const Viewport& vp,
              double sx, double sy) {
  const Affine s2w = invert(vp.world_to_screen);
  return pick_ref_world(grid, index, apply(s2w, {sx, sy}));
}

std::vector<Pick> pick_batch_fast(const Grid& grid, const Viewport& vp,
                                  const Contact* contacts, size_t count) {
  std::vector<Pick> out(count);
  const double det = grid.det();
  if (det == 0.0 || !grid.valid()) {
    for (auto& p : out) p.status = PickStatus::Degenerate;
    return out;
  }
  const Affine s2w = invert(vp.world_to_screen);
  const double inv_det = 1.0 / det;
  for (size_t i = 0; i < count; ++i) {
    const double wx = s2w.a * contacts[i].sx + s2w.b * contacts[i].sy + s2w.c;
    const double wy = s2w.d * contacts[i].sx + s2w.e * contacts[i].sy + s2w.f;
    const double px = wx - grid.origin.x;
    const double py = wy - grid.origin.y;
    const double col = snap_eps((px * grid.v.y - py * grid.v.x) * inv_det);
    const double row = snap_eps((grid.u.x * py - grid.u.y * px) * inv_det);
    const double cf = std::floor(col);
    const double rf = std::floor(row);
    Pick& p = out[i];
    if (cf < 0.0 || cf >= grid.cols || rf < 0.0 || rf >= grid.rows) {
      p.status = PickStatus::OutsideGrid;
      continue;
    }
    p.status = PickStatus::Inside;
    p.col = static_cast<int>(cf);
    p.row = static_cast<int>(rf);
  }
  return out;
}

std::vector<Pick> pick_batch_ref(const Grid& grid, const GridIndex& index,
                                 const Viewport& vp, const Contact* contacts,
                                 size_t count) {
  std::vector<Pick> out(count);
  const Affine s2w = invert(vp.world_to_screen);
  for (size_t i = 0; i < count; ++i) {
    const Vec2 w = apply(s2w, {contacts[i].sx, contacts[i].sy});
    out[i] = pick_ref_world(grid, index, w);
  }
  return out;
}

std::vector<Pick> pick_ref_one_by_one(const Grid& grid, const GridIndex& index,
                                      const Viewport& vp,
                                      const Contact* contacts, size_t count) {
  std::vector<Pick> out(count);
  for (size_t i = 0; i < count; ++i)
    out[i] = pick_ref(grid, index, vp, contacts[i].sx, contacts[i].sy);
  return out;
}

}  // namespace tiltpick
