// Replays recorded frontend contacts through both the analytic fast picker and
// the per-cell geometric reference, using the viewport affine exactly as
// recorded. Reports, for every contact, whether both agree on the original cell
// number and on empty-selection ("outside grid") cases.
//
// Usage: tiltpick-replay [--grid data/sample_sheet.json] [--verbose]
//                        [--json-out results.json] session.json [more.json ...]
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "tiltpick/core.h"
#include "tiltpick/json.h"
#include "tiltpick/viewer.h"

using namespace tiltpick;

namespace {

struct RecordedPoint {
  double sx = 0, sy = 0;
  std::string label;
  Viewport vp;
};

const char* status_name(PickStatus s) {
  switch (s) {
    case PickStatus::Inside: return "inside";
    case PickStatus::OutsideGrid: return "outside";
    default: return "degenerate";
  }
}

bool read_affine(const jsonlite::ValuePtr& v, Affine* out) {
  if (!v || !v->is_object()) return false;
  out->a = v->num("a", 1.0);
  out->b = v->num("b", 0.0);
  out->c = v->num("c", 0.0);
  out->d = v->num("d", 0.0);
  out->e = v->num("e", 1.0);
  out->f = v->num("f", 0.0);
  return true;
}

bool parse_session(const std::string& path, std::vector<RecordedPoint>* out,
                   std::string* error, Grid* grid_out, bool* have_grid) {
  const jsonlite::ValuePtr root = jsonlite::parse_file(path, error);
  if (!root) return false;
  const jsonlite::ValuePtr contacts = root->get("contacts");
  if (!contacts || !contacts->is_array()) {
    if (error) *error = "missing contacts array";
    return false;
  }
  const jsonlite::ValuePtr jg = root->get("grid");
  if (jg && jg->is_object()) {
    const auto origin = jg->get("origin");
    const auto u = jg->get("u");
    const auto v = jg->get("v");
    if (origin && u && v && origin->size() >= 2 && u->size() >= 2 && v->size() >= 2) {
      grid_out->rows = jg->integer("rows");
      grid_out->cols = jg->integer("cols");
      grid_out->origin = {origin->at(0)->number, origin->at(1)->number};
      grid_out->u = {u->at(0)->number, u->at(1)->number};
      grid_out->v = {v->at(0)->number, v->at(1)->number};
      *have_grid = true;
    }
  }
  Viewport fallback;
  bool have_fallback = false;
  const jsonlite::ValuePtr gv = root->get("viewport");
  if (gv) {
    have_fallback = read_affine(gv->get("world_to_screen"), &fallback.world_to_screen) ||
                    read_affine(gv, &fallback.world_to_screen);
    fallback.screen_w = gv->integer("w", gv->integer("screen_w", 0));
    fallback.screen_h = gv->integer("h", gv->integer("screen_h", 0));
  }
  for (size_t i = 0; i < contacts->size(); ++i) {
    const jsonlite::ValuePtr c = contacts->at(i);
    if (!c || !c->is_object()) continue;
    RecordedPoint p;
    // Accept both {"sx","sy"} and {"screen":[x,y]} shapes.
    if (c->get("sx")) {
      p.sx = c->num("sx");
      p.sy = c->num("sy");
    } else if (const auto scr = c->get("screen"); scr && scr->size() >= 2) {
      p.sx = scr->at(0)->number;
      p.sy = scr->at(1)->number;
    } else {
      continue;
    }
    const jsonlite::ValuePtr vp = c->get("viewport");
    if (vp && read_affine(vp->get("world_to_screen"), &p.vp.world_to_screen)) {
      p.vp.screen_w = vp->integer("w", vp->integer("screen_w", 0));
      p.vp.screen_h = vp->integer("h", vp->integer("screen_h", 0));
    } else if (vp && read_affine(vp, &p.vp.world_to_screen)) {
      p.vp.screen_w = 0;
      p.vp.screen_h = 0;
    } else if (have_fallback) {
      p.vp = fallback;
    } else {
      if (error) *error = "contact " + std::to_string(i) + " has no viewport";
      return false;
    }
    // Preserve the exact recorded doubles; the label is only for reporting.
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%s#%zu", path.c_str(), i);
    p.label = buf;
    out->push_back(p);
  }
  return true;
}

bool load_grid(const std::string& path, Grid* grid, std::string* error) {
  SampleAsset asset;
  if (!load_sample_asset(path, &asset, error)) return false;
  *grid = asset.grid;
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  std::string grid_path = "data/sample_sheet.json";
  std::string json_out;
  bool verbose = false;
  std::vector<std::string> inputs;

  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--grid") == 0 && i + 1 < argc) grid_path = argv[++i];
    else if (std::strcmp(argv[i], "--json-out") == 0 && i + 1 < argc) json_out = argv[++i];
    else if (std::strcmp(argv[i], "--verbose") == 0) verbose = true;
    else inputs.push_back(argv[i]);
  }
  if (inputs.empty()) {
    std::fprintf(stderr,
                 "usage: %s [--grid sample.json] [--verbose] [--json-out out.json] "
                 "session.json [...]\n",
                 argv[0]);
    return 2;
  }

  Grid grid;
  std::string err;
  if (!load_grid(grid_path, &grid, &err)) {
    std::fprintf(stderr, "grid: %s\n", err.c_str());
    return 2;
  }
  GridIndex index = build_index(grid);

  std::vector<RecordedPoint> points;
  bool have_session_grid = false;
  Grid session_grid;
  for (const std::string& in : inputs) {
    size_t before = points.size();
    if (!parse_session(in, &points, &err, &session_grid, &have_session_grid)) {
      std::fprintf(stderr, "%s: %s\n", in.c_str(), err.c_str());
      return 2;
    }
    std::printf("loaded %zu contacts from %s\n", points.size() - before, in.c_str());
  }
  // A session that carries its own grid definition must agree with --grid;
  // otherwise the contact coordinates would be silently reinterpreted.
  if (have_session_grid) {
    const bool same =
        grid.rows == session_grid.rows && grid.cols == session_grid.cols &&
        std::fabs(grid.origin.x - session_grid.origin.x) < 1e-9 &&
        std::fabs(grid.origin.y - session_grid.origin.y) < 1e-9 &&
        std::fabs(grid.u.x - session_grid.u.x) < 1e-12 &&
        std::fabs(grid.v.y - session_grid.v.y) < 1e-12;
    if (!same) {
      std::fprintf(stderr,
                   "warning: session grid %dx%d differs from --grid %dx%d; using "
                   "the session's grid for replay\n",
                   session_grid.rows, session_grid.cols, grid.rows, grid.cols);
      grid = session_grid;
      index = build_index(grid);
    }
  }

  size_t mismatches = 0, empty_fast = 0, empty_ref = 0, inside = 0;
  FILE* jf = nullptr;
  if (!json_out.empty()) {
    jf = std::fopen(json_out.c_str(), "w");
    if (!jf) {
      std::fprintf(stderr, "cannot write %s\n", json_out.c_str());
      return 2;
    }
    std::fprintf(jf, "{\"results\": [\n");
  }

  for (size_t i = 0; i < points.size(); ++i) {
    const RecordedPoint& p = points[i];
    const Pick fast = pick_fast(grid, p.vp, p.sx, p.sy);
    const Pick ref = pick_ref(grid, index, p.vp, p.sx, p.sy);
    const bool match = fast == ref;
    if (!match) ++mismatches;
    if (fast.status == PickStatus::Inside) ++inside; else ++empty_fast;
    if (ref.status != PickStatus::Inside) ++empty_ref;
    if (verbose || !match) {
      std::printf("%s  fast=%s(%d,%d) ref=%s(%d,%d)%s\n", p.label.c_str(),
                  status_name(fast.status), fast.row, fast.col,
                  status_name(ref.status), ref.row, ref.col,
                  match ? "" : "  <-- MISMATCH");
    }
    if (jf) {
      std::fprintf(jf,
                   "  {\"index\": %zu, \"sx\": %.17g, \"sy\": %.17g, "
                   "\"fast\": {\"status\": \"%s\", \"row\": %d, \"col\": %d}, "
                   "\"ref\": {\"status\": \"%s\", \"row\": %d, \"col\": %d}, "
                   "\"match\": %s}%s\n",
                   i, p.sx, p.sy, status_name(fast.status), fast.row, fast.col,
                   status_name(ref.status), ref.row, ref.col,
                   match ? "true" : "false",
                   i + 1 == points.size() ? "" : ",");
    }
  }
  if (jf) {
    std::fprintf(jf, "]}\n");
    std::fclose(jf);
  }

  std::printf("\n%d contacts: %zu inside, %zu empty (fast) / %zu empty (ref), "
              "%zu mismatches\n",
              static_cast<int>(points.size()), inside, empty_fast, empty_ref,
              mismatches);
  return mismatches == 0 ? 0 : 1;
}
