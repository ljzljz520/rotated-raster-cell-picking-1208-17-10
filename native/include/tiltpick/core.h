#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace tiltpick {

struct Vec2 {
  double x = 0.0;
  double y = 0.0;
};

// x' = a*x + b*y + c,  y' = d*x + e*y + f
struct Affine {
  double a = 1.0, b = 0.0, c = 0.0;
  double d = 0.0, e = 1.0, f = 0.0;
};

inline double cross(Vec2 a, Vec2 b) { return a.x * b.y - a.y * b.x; }
inline Vec2 sub(Vec2 a, Vec2 b) { return {a.x - b.x, a.y - b.y}; }
inline Vec2 add(Vec2 a, Vec2 b) { return {a.x + b.x, a.y + b.y}; }
inline Vec2 mul(Vec2 a, double s) { return {a.x * s, a.y * s}; }
inline double length(Vec2 a) { return std::sqrt(a.x * a.x + a.y * a.y); }

Vec2 apply(const Affine& m, Vec2 p);
Affine invert(const Affine& m);              // m must be non-degenerate
Affine compose(const Affine& outer, const Affine& inner);
Affine affine_from_basis(Vec2 origin, Vec2 u, Vec2 v);

// Rotation (radians) about the origin, then uniform scale, then translate.
Affine rotation_scale_translate(double radians, double scale, Vec2 translation);

// Canonical grid: cell (r,c) is the convex quad
//   O + c*U + r*V, O + (c+1)*U + r*V,
//   O + (c+1)*U + (r+1)*V, O + c*U + (r+1)*V
// The sheet may be sheared; only a non-zero cross(U,V) is required.
struct Grid {
  int rows = 0;
  int cols = 0;
  Vec2 origin;  // world position of the (0,0) corner
  Vec2 u;       // world vector for +1 column
  Vec2 v;       // world vector for +1 row

  double det() const { return cross(u, v); }
  bool valid() const { return rows > 0 && cols > 0 && det() != 0.0; }
  Vec2 corner(int row, int col) const {
    return {origin.x + col * u.x + row * v.x,
            origin.y + col * u.y + row * v.y};
  }
  Vec2 world_from_model(double col, double row) const {
    return {origin.x + col * u.x + row * v.x,
            origin.y + col * u.y + row * v.y};
  }
};

// World -> device-pixel viewport affine. The frontend records exactly these
// six doubles for every contact and the native side consumes them unchanged.
struct Viewport {
  Affine world_to_screen;
  int screen_w = 0;
  int screen_h = 0;
};

enum class PickStatus : uint8_t {
  Inside = 0,
  OutsideGrid = 1,
  Degenerate = 2,
};

struct Pick {
  PickStatus status = PickStatus::OutsideGrid;
  int row = -1;
  int col = -1;

  bool operator==(const Pick& o) const {
    return status == o.status && row == o.row && col == o.col;
  }
};

// Boundary rule (also encoded in the sample test sheet):
//   * A point within 1e-9 cell units of a grid line is snapped onto that line.
//   * Every grid line therefore belongs to the cell on its +U / +V side
//     (higher column / higher row).
//   * Coordinates are half-open: [c, c+1) x [r, r+1).
//   * The outer high edges (col == cols, row == rows) belong to no cell.
// Consequently points within the snap halo just outside the low edges still
// select cell 0; everything further outside the grid returns OutsideGrid.
constexpr double kSnapEps = 1e-9;

// Snaps to the nearest integer when within kSnapEps, otherwise returns x.
double snap_eps(double x);

// World -> continuous model coordinates (col, row).
bool world_to_model(const Grid& grid, Vec2 world, double* col, double* row);

// Canonical integer cell for exact / snapped model coordinates. Does not
// perform bounds checking.
void model_to_cell(const Grid& grid, double col, double row, int* r, int* c);

// O(1) pick: invert the viewport affine and the grid basis analytically.
Pick pick_fast(const Grid& grid, const Viewport& vp, double sx, double sy);

// Per-cell geometric pick. The index is a uniform world-space bin grid whose
// CSR lists hold every cell whose bounding box overlaps the bin. No inverse
// grid basis is used anywhere in the decision; each candidate cell is tested
// as a convex polygon with cross products. Ties use the same canonical rule.
struct GridIndex {
  Vec2 bounds_min;
  Vec2 bounds_max;
  double bin_w = 1.0;
  double bin_h = 1.0;
  double pad = 0.0;  // world-space halo covering the snap epsilon
  int bin_cols = 0;
  int bin_rows = 0;
  std::vector<uint32_t> offsets;  // size bin_cols*bin_rows + 1
  std::vector<uint32_t> cells;    // row-major cell ids: row * cols + col
};

GridIndex build_index(const Grid& grid, double bin_target = 0.0);

Pick pick_ref_world(const Grid& grid, const GridIndex& index, Vec2 world);

Pick pick_ref(const Grid& grid, const GridIndex& index, const Viewport& vp,
              double sx, double sy);

struct Contact {
  double sx = 0.0;
  double sy = 0.0;
};

// Batch versions reuse precomputed transforms/index state.
std::vector<Pick> pick_batch_fast(const Grid& grid, const Viewport& vp,
                                  const Contact* contacts, size_t count);
std::vector<Pick> pick_batch_ref(const Grid& grid, const GridIndex& index,
                                 const Viewport& vp, const Contact* contacts,
                                 size_t count);

// Per-contact geometric version: rebuilds the viewport inversion and runs the
// per-cell geometric test for every contact. This is the baseline the batch
// query must beat by 4x.
std::vector<Pick> pick_ref_one_by_one(const Grid& grid, const GridIndex& index,
                                      const Viewport& vp,
                                      const Contact* contacts, size_t count);

}  // namespace tiltpick
