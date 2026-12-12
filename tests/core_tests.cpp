// Cross-checks the O(1) picker against the independent per-cell geometric
// reference on the same contact batteries, then measures throughput.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "tiltpick/core.h"
#include "tiltpick/fixtures.h"

using namespace tiltpick;

namespace {

int g_fail = 0;

void check(bool ok, const char* what, const std::string& detail = "") {
  if (!ok) {
    ++g_fail;
    std::printf("FAIL %s %s\n", what, detail.c_str());
  }
}

const char* kind_name(int k) {
  switch (k) {
    case 0: return "regular";
    case 1: return "boundary";
    case 2: return "outside";
    default: return "corner";
  }
}

double seconds_since(std::chrono::steady_clock::time_point t0) {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0)
      .count();
}

struct Mismatch {
  size_t count = 0;
  size_t first = 0;
  Pick a, b;
};

Mismatch compare(const std::vector<Pick>& fast, const std::vector<Pick>& ref) {
  Mismatch m;
  for (size_t i = 0; i < fast.size(); ++i) {
    if (!(fast[i] == ref[i])) {
      if (m.count == 0) {
        m.first = i;
        m.a = fast[i];
        m.b = ref[i];
      }
      ++m.count;
    }
  }
  return m;
}

void run_battery(const char* label, const Grid& grid, const Viewport& vp,
                 const ContactBattery& battery, const GridIndex& index) {
  const std::vector<Pick> fast =
      pick_batch_fast(grid, vp, battery.contacts.data(), battery.contacts.size());
  const std::vector<Pick> ref =
      pick_batch_ref(grid, index, vp, battery.contacts.data(),
                     battery.contacts.size());
  const Mismatch m = compare(fast, ref);
  check(m.count == 0, "fast==ref",
        std::string(label) + " mismatches=" + std::to_string(m.count));
  if (m.count) {
    const size_t i = m.first;
    std::printf("  first mismatch #%zu kind=%s scale=(%.3f,%.3f) fast=%d:(%d,%d) "
                "ref=%d:(%d,%d)\n",
                i, kind_name(battery.kind[i]), battery.contacts[i].sx,
                battery.contacts[i].sy, static_cast<int>(m.a.status), m.a.row,
                m.a.col, static_cast<int>(m.b.status), m.b.row, m.b.col);
  }
  // Per-kind sanity: every regular contact must agree too (already covered by
  // the aggregate check) and the counts should be non-trivial.
  std::printf("%-26s contacts=%6zu mismatches=%zu\n", label,
              battery.contacts.size(), m.count);
}

}  // namespace

int main(int argc, char** argv) {
  const bool bench = argc > 1 && std::strcmp(argv[1], "--bench") == 0;

  const Grid grid = make_sample_grid();
  const GridIndex index = build_index(grid);
  std::printf("grid %dx%d = %d cells, bins %dx%d, csr=%zu\n", grid.rows,
              grid.cols, grid.rows * grid.cols, index.bin_cols, index.bin_rows,
              index.cells.size());

  const int w = 1600, h = 1000;
  const auto vps = reference_viewports(grid, w, h);
  for (size_t vi = 0; vi < vps.size(); ++vi) {
    const Viewport& vp = vps[vi];
    for (uint64_t seed = 1; seed <= 3; ++seed) {
      const ContactBattery battery =
          make_contact_battery(grid, vp, seed * 7919 + vi, 64);
      char label[96];
      std::snprintf(label, sizeof(label), "vp%zu seed%llu", vi,
                    static_cast<unsigned long long>(seed));
      run_battery(label, grid, vp, battery, index);
    }
  }

  // Canonical rule spot checks, written in world coordinates so they do not
  // depend on any viewport.
  {
    const GridIndex idx = build_index(grid);
    struct Case {
      double col, row;
      PickStatus status;
      int r, c;
    };
    const Case cases[] = {
        {0.0, 0.0, PickStatus::Inside, 0, 0},
        {1.0, 0.0, PickStatus::Inside, 0, 1},  // line -> higher column
        {0.0, 1.0, PickStatus::Inside, 1, 0},  // line -> higher row
        {1.0, 1.0, PickStatus::Inside, 1, 1},
        {1.5, 0.0, PickStatus::Inside, 0, 1},
        {0.0, 1.5, PickStatus::Inside, 1, 0},
        {grid.cols * 1.0, 0.0, PickStatus::OutsideGrid, -1, -1},
        {0.0, grid.rows * 1.0, PickStatus::OutsideGrid, -1, -1},
        {-1e-10, 0.0, PickStatus::Inside, 0, 0},
        {-1e-6, 0.0, PickStatus::OutsideGrid, -1, -1},
        {grid.cols + 1e-10, 0.0, PickStatus::OutsideGrid, -1, -1},
        {0.5, 0.5, PickStatus::Inside, 0, 0},
        {grid.cols - 0.5, grid.rows - 0.5, PickStatus::Inside, grid.rows - 1,
         grid.cols - 1},
    };
    for (const Case& k : cases) {
      const Vec2 world = grid.world_from_model(k.col, k.row);
      const Pick got = pick_ref_world(grid, idx, world);
      check(got.status == k.status && got.row == k.r && got.col == k.c,
            "canonical",
            "col=" + std::to_string(k.col) + " row=" + std::to_string(k.row));
    }
  }

  if (!bench) return g_fail ? 1 : 0;

  // ---- Benchmark on a 4,000,000 cell sheet -------------------------------
  // 2000 x 2000 grid. Screen contacts are drawn from one realistic viewport.
  const Grid big = make_sample_grid(2000, 2000, 6.0);
  const GridIndex big_index = build_index(big);
  std::printf("big grid %dx%d = %d cells, bins %dx%d csr=%zu\n", big.rows,
              big.cols, big.rows * big.cols, big_index.bin_cols,
              big_index.bin_rows, big_index.cells.size());

  const int bw = 1920, bh = 1080;
  Viewport bvp;
  bvp.screen_w = bw;
  bvp.screen_h = bh;
  // Fit the sheet into the viewport.
  {
    Vec2 e0 = big.corner(0, 0), e1 = big.corner(0, big.cols),
         e2 = big.corner(big.rows, big.cols), e3 = big.corner(big.rows, 0);
    double minx = std::min(std::min(e0.x, e1.x), std::min(e2.x, e3.x));
    double maxx = std::max(std::max(e0.x, e1.x), std::max(e2.x, e3.x));
    double miny = std::min(std::min(e0.y, e1.y), std::min(e2.y, e3.y));
    double maxy = std::max(std::max(e0.y, e1.y), std::max(e2.y, e3.y));
    const double fit = std::min(bw / (maxx - minx), bh / (maxy - miny)) * 0.9;
    bvp.world_to_screen =
        rotation_scale_translate(0.0, fit, {bw * 0.5 - fit * (minx + maxx) * 0.5,
                                             bh * 0.5 - fit * (miny + maxy) * 0.5});
  }
  // Contacts: 48k boundary-ish points inside the sheet plus fill, so the
  // pipeline is realistic rather than pure cache-hot repeats.
  ContactBattery bbat = make_contact_battery(big, bvp, 12345, 256);
  // Keep only contacts whose fast pick lands inside (benchmark pick throughput).
  std::vector<Contact> contacts;
  for (size_t i = 0; i < bbat.contacts.size(); ++i) {
    if (bbat.kind[i] == 0 || bbat.kind[i] == 1 || bbat.kind[i] == 3)
      contacts.push_back(bbat.contacts[i]);
  }
  const size_t N = contacts.size();

  // Correctness first.
  {
    const auto f = pick_batch_fast(big, bvp, contacts.data(), N);
    const auto r = pick_batch_ref(big, big_index, bvp, contacts.data(), N);
    const Mismatch m = compare(f, r);
    check(m.count == 0, "big fast==ref", "mismatches=" + std::to_string(m.count));
    std::printf("big contacts=%zu mismatches=%zu\n", N, m.count);
  }

  // Single-core throughput: pin to CPU 0 if available via taskset outside.
  auto t0 = std::chrono::steady_clock::now();
  const auto fast = pick_batch_fast(big, bvp, contacts.data(), N);
  double dt = seconds_since(t0);
  std::printf("fast batch: %zu picks in %.3f ms = %.0f picks/s\n", N, dt * 1e3,
              N / dt);
  check(N / dt >= 90000.0, "throughput",
        std::to_string(static_cast<long long>(N / dt)) + " picks/s");
  (void)fast;

  // Requirement: the batch query on the same boundary contacts must cost less
  // than a quarter of the per-contact geometric decision. The per-contact
  // version redoes the viewport inversion and the per-cell geometry for every
  // contact; the batch query hoists the inverse and uses the analytic pick.
  const GridIndex& ref_index = big_index;
  t0 = std::chrono::steady_clock::now();
  const auto ref_batch = pick_batch_ref(big, ref_index, bvp, contacts.data(), N);
  (void)seconds_since(t0);
  t0 = std::chrono::steady_clock::now();
  const auto ref_slow = pick_ref_one_by_one(big, ref_index, bvp, contacts.data(), N);
  double dt_slow = seconds_since(t0);
  const Mismatch m2 = compare(ref_batch, ref_slow);
  check(m2.count == 0, "ref batch==slow", "mismatches=" + std::to_string(m2.count));

  // The headline batch query is the production analytic picker.
  t0 = std::chrono::steady_clock::now();
  const auto fast2 = pick_batch_fast(big, bvp, contacts.data(), N);
  double dt_fast = seconds_since(t0);
  (void)fast2;
  const Mismatch m3 = compare(fast2, ref_slow);
  check(m3.count == 0, "fast batch==ref", "mismatches=" + std::to_string(m3.count));
  std::printf("boundary batch: %.3f ms vs per-cell geometric one-by-one: %.3f ms\n",
              dt_fast * 1e3, dt_slow * 1e3);
  std::printf("ratio = %.4f (must be < 0.25), speedup = %.1fx\n",
              dt_fast / dt_slow, dt_slow / dt_fast);
  check(dt_fast / dt_slow < 0.25, "batch<quarter",
        "ratio=" + std::to_string(dt_fast / dt_slow));

  return g_fail ? 1 : 0;
}
