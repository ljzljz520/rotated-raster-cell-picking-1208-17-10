#include "tiltpick/fixtures.h"

#include <algorithm>
#include <cmath>

namespace tiltpick {

uint32_t Rng::next_u32() {
  state = state * 6364136223846793005ULL + 1442695040888963407ULL;
  return static_cast<uint32_t>(state >> 33);
}

double Rng::next_unit() { return next_u32() * (1.0 / 4294967296.0); }

double Rng::uniform(double lo, double hi) { return lo + (hi - lo) * next_unit(); }

Grid make_sample_grid(int rows, int cols, double cell, double shear_deg,
                      double rotate_deg) {
  const double shear = shear_deg * M_PI / 180.0;
  const Vec2 u = {cell, 0.0};
  const Vec2 v = {cell * std::tan(shear), cell};
  const Affine rot = rotation_scale_translate(rotate_deg * M_PI / 180.0, 1.0, {0, 0});

  Grid g;
  g.rows = rows;
  g.cols = cols;
  const Vec2 mid_model = {cols * cell * 0.5, rows * cell * 0.5};
  const Vec2 mid_world = {mid_model.x + mid_model.y * std::tan(shear), mid_model.y};
  const Vec2 center = apply(rot, mid_world);
  g.u = apply(rot, u);
  g.v = apply(rot, v);
  g.origin = {center.x - (cols * cell * 0.5) * g.u.x - (rows * cell * 0.5) * g.v.x,
              center.y - (cols * cell * 0.5) * g.u.y - (rows * cell * 0.5) * g.v.y};
  return g;
}

namespace {

void add_quad(ContactBattery& b, const Grid& g, const Affine& w2s, int r, int c,
              double fr, double fc, int kind) {
  // fr/fc in [0,1] are positions inside the cell; exactly 0 or 1 lands on a
  // grid line. Contacts are stored in screen space, matching what the frontend
  // hands to both pickers.
  double col = c + fc;
  double row = r + fr;
  int rr = 0, cc = 0;
  model_to_cell(g, col, row, &rr, &cc);
  if (rr < 0 || rr >= g.rows || cc < 0 || cc >= g.cols) return;
  const Vec2 s = apply(w2s, g.world_from_model(col, row));
  b.contacts.push_back({s.x, s.y});
  b.kind.push_back(kind);
}

}  // namespace

ContactBattery make_contact_battery(const Grid& grid, const Viewport& vp,
                                    uint64_t seed, int regular_per_axis) {
  ContactBattery out;
  Rng rng(seed);
  const Affine w2s = vp.world_to_screen;

  // 1. Regular lattice: sample the whole viewport in screen space, keep those
  //    whose world point is inside the sheet (checked separately at test time).
  for (int iy = 0; iy < regular_per_axis; ++iy) {
    for (int ix = 0; ix < regular_per_axis; ++ix) {
      const double sx = (vp.screen_w * (ix + 0.5)) / regular_per_axis;
      const double sy = (vp.screen_h * (iy + 0.5)) / regular_per_axis;
      out.contacts.push_back({sx, sy});
      out.kind.push_back(0);
    }
  }

  // 2. Boundary contacts. Choose random cells and place the point exactly on
  //    an edge fraction to verify the wrapping convention.
  const int total = std::min(grid.rows * grid.cols, 20000);
  const int per = std::max(1, total / 4000);
  for (int n = 0; n < total; n += per) {
    const int r = static_cast<int>(rng.next_u32() % static_cast<uint32_t>(grid.rows));
    const int c = static_cast<int>(rng.next_u32() % static_cast<uint32_t>(grid.cols));
    const double t = rng.next_unit();
    // random edge of the cell, then jitter (sub-epsilon and above).
    const int edge = static_cast<int>(rng.next_u32() % 4u);
    double fr = 0.0, fc = 0.0;
    switch (edge) {
      case 0: fc = 0.0; fr = t; break;
      case 1: fc = 1.0; fr = t; break;
      case 2: fr = 0.0; fc = t; break;
      default: fr = 1.0; fc = t; break;
    }
    // Jitter magnitude: occasionally kSnapEps/2, occasionally a real offset.
    // Clearly inside (0.25 eps) or clearly outside (4 eps) the snap halo; exactly
    // at the tolerance is a knife edge where either side is defensible.
    const double jitter = (rng.next_u32() & 1u ? 0.25 : 4.0) * kSnapEps;
    add_quad(out, grid, w2s, r, c, fr + jitter, fc, 1);
    add_quad(out, grid, w2s, r, c, fr, fc + jitter, 1);
    add_quad(out, grid, w2s, r, c, fr - jitter, fc, 1);
    add_quad(out, grid, w2s, r, c, fr, fc - jitter, 1);
  }

  // 3. Corners: exact grid vertices.
  for (int n = 0; n < 400; ++n) {
    const int r = static_cast<int>(rng.next_u32() % static_cast<uint32_t>(grid.rows));
    const int c = static_cast<int>(rng.next_u32() % static_cast<uint32_t>(grid.cols));
    const double fr = (rng.next_u32() & 1u) ? 1.0 : 0.0;
    const double fc = (rng.next_u32() & 1u) ? 1.0 : 0.0;
    add_quad(out, grid, w2s, r, c, fr, fc, 3);
  }

  // 4. Outside: points outside the sheet bounds and just off the low/high edges.
  for (int n = 0; n < 800; ++n) {
    const int edge = static_cast<int>(rng.next_u32() % 4u);
    double col = 0.0, row = 0.0;
    const double margin = (n & 1) ? (5.0 * kSnapEps) : rng.uniform(0.001, 3.0);
    switch (edge) {
      case 0: col = -margin; row = rng.uniform(0, grid.rows); break;
      case 1: col = grid.cols + margin; row = rng.uniform(0, grid.rows); break;
      case 2: row = -margin; col = rng.uniform(0, grid.cols); break;
      default: row = grid.rows + margin; col = rng.uniform(0, grid.cols); break;
    }
    const Vec2 w = grid.world_from_model(col, row);
    const Vec2 s = apply(w2s, w);
    out.contacts.push_back({s.x, s.y});
    out.kind.push_back(2);
  }

  return out;
}

std::vector<Viewport> reference_viewports(const Grid& grid, int screen_w,
                                          int screen_h) {
  std::vector<Viewport> vps;
  // Center the sheet and fit a few different zoom levels / angles.
  Vec2 c = grid.corner(0, 0);
  Vec2 d = grid.corner(grid.rows, grid.cols);
  const Vec2 center = {(c.x + d.x) * 0.5, (c.y + d.y) * 0.5};
  const Vec2 e0 = grid.corner(0, 0), e1 = grid.corner(0, grid.cols),
             e2 = grid.corner(grid.rows, grid.cols), e3 = grid.corner(grid.rows, 0);
  double minx = std::min(std::min(e0.x, e1.x), std::min(e2.x, e3.x));
  double maxx = std::max(std::max(e0.x, e1.x), std::max(e2.x, e3.x));
  double miny = std::min(std::min(e0.y, e1.y), std::min(e2.y, e3.y));
  double maxy = std::max(std::max(e0.y, e1.y), std::max(e2.y, e3.y));
  const double fit = std::min(screen_w / (maxx - minx), screen_h / (maxy - miny));

  struct Spec {
    double angle_deg;
    double zoom;
    double dx, dy;
  };
  const Spec specs[] = {
      {0.0, 0.86, 0.0, 0.0},   {37.0, 0.86, 0.0, 0.0},
      {-19.0, 0.6, 0.1, -0.05}, {90.0, 0.5, 0.0, 0.0},
      {13.0, 3.2, -0.2, 0.15},  {0.0, 0.12, 0.0, 0.0},
      {121.0, 1.7, 0.25, 0.3},
  };
  for (const auto& s : specs) {
    Affine view = rotation_scale_translate(
        s.angle_deg * M_PI / 180.0, fit * s.zoom,
        {screen_w * 0.5 + s.dx * screen_w, screen_h * 0.5 + s.dy * screen_h});
    Vec2 screen_center = apply(view, center);
    Vec2 shifted = {screen_w * 0.5 - screen_center.x + screen_w * 0.5,
                    screen_h * 0.5 - screen_center.y + screen_h * 0.5};
    (void)shifted;
    // Re-anchor so the sheet center maps to the screen center plus offset.
    view.c += (screen_w * 0.5 + s.dx * screen_w) - screen_center.x;
    view.f += (screen_h * 0.5 + s.dy * screen_h) - screen_center.y;
    Viewport vp;
    vp.world_to_screen = view;
    vp.screen_w = screen_w;
    vp.screen_h = screen_h;
    vps.push_back(vp);
  }
  return vps;
}

}  // namespace tiltpick
