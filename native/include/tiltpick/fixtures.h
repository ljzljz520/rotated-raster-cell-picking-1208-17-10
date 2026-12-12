#pragma once

#include <cstdint>

#include "tiltpick/core.h"

namespace tiltpick {

// The bundled sample sheet. It is a 600 x 500 grid, sheared by 7 degrees and
// turned 23 degrees, with the corner fiducials drawn at the four outer corners
// of cell (0,0), (0,cols-1), (rows-1,cols-1) and (rows-1,0).
struct SampleSheet {
  static constexpr int kRows = 600;
  static constexpr int kCols = 500;
  static constexpr double kShearDeg = 7.0;
  static constexpr double kRotateDeg = 23.0;
  static constexpr double kCellSize = 6.0;
};

Grid make_sample_grid(int rows = SampleSheet::kRows,
                      int cols = SampleSheet::kCols,
                      double cell = SampleSheet::kCellSize,
                      double shear_deg = SampleSheet::kShearDeg,
                      double rotate_deg = SampleSheet::kRotateDeg);

// Deterministic LCG so C++ fixtures and the JS fixtures are identical.
struct Rng {
  uint64_t state;
  explicit Rng(uint64_t seed) : state(seed) {}
  uint32_t next_u32();
  double next_unit();  // [0,1)
  double uniform(double lo, double hi);
};

// Builds a contact battery in *screen* space for a given viewport:
//   * a regular stride lattice covering the viewport,
//   * hits on row/column boundaries and grid corners (the wrapping rule),
//   * points just outside every edge and outside the sheet,
//   * sub-epsilon jitter around boundaries to exercise snapping.
// The same sequence is produced by tools/gen_fixtures.py for the JS side.
struct ContactBattery {
  std::vector<Contact> contacts;
  std::vector<int> kind;  // 0 regular, 1 boundary, 2 outside, 3 corner
};

ContactBattery make_contact_battery(const Grid& grid, const Viewport& vp,
                                    uint64_t seed, int regular_per_axis = 48);

// Sample viewports used by tests: identity-ish, rotated, sheared, strongly
// zoomed in and zoomed out.
std::vector<Viewport> reference_viewports(const Grid& grid, int screen_w,
                                          int screen_h);

}  // namespace tiltpick
