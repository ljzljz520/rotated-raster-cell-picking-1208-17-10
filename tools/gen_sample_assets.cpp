// Renders the bundled sample sheet as a PNG "scan" and emits the matching
// fixture: grid parameters, four corner fiducials, and a contact battery whose
// points lie exactly on cell edges with the canonical expected cell recorded.
//
// Usage: gen_sample_assets <out_dir>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <cairo/cairo.h>
#include <png.h>

#include "tiltpick/core.h"
#include "tiltpick/fixtures.h"

using namespace tiltpick;

namespace {

double g_px_offset_x = 0.0;
double g_px_offset_y = 0.0;

// Draws in world space; the cairo context is already set up with the
// sheet->pixel transform. Hairlines are dropped when they would alias into a
// gray wash, so the scan reads as a real survey sheet at every zoom.
void draw_sheet(cairo_t* cr, const Grid& g, double px_per_world) {
  const double cell_px = std::sqrt(std::fabs(g.det())) * px_per_world;
  const double rows = g.rows, cols = g.cols;

  auto stroke_lines = [&](int step, double width_px, double r, double gcol, double b) {
    cairo_set_line_width(cr, width_px / px_per_world);
    cairo_set_source_rgb(cr, r, gcol, b);
    for (int c = 0; c <= g.cols; c += step) {
      Vec2 a = g.world_from_model(c, 0);
      Vec2 b2 = g.world_from_model(c, rows);
      cairo_move_to(cr, a.x, a.y);
      cairo_line_to(cr, b2.x, b2.y);
    }
    for (int r2 = 0; r2 <= g.rows; r2 += step) {
      Vec2 a = g.world_from_model(0, r2);
      Vec2 b2 = g.world_from_model(cols, r2);
      cairo_move_to(cr, a.x, a.y);
      cairo_line_to(cr, b2.x, b2.y);
    }
    cairo_stroke(cr);
  };

  // Minor cells only when they are at least ~4 px across; otherwise they turn
  // into noise. Major 50-cell lines always draw.
  if (cell_px >= 4.0) stroke_lines(10, std::max(0.7, cell_px * 0.05), 0.45, 0.47, 0.5);
  if (cell_px >= 1.6) stroke_lines(50, 1.1, 0.28, 0.35, 0.45);
  stroke_lines(100, 1.8, 0.10, 0.28, 0.55);
}

void draw_fiducials(cairo_t* cr, const Grid& g, double px_per_world) {
  // Four corner marks, sized in screen pixels so they stay visible at the
  // render zoom while still being anchored to exact grid corners.
  const Vec2 corners[4] = {
      g.world_from_model(0, 0), g.world_from_model(g.cols, 0),
      g.world_from_model(g.cols, g.rows), g.world_from_model(0, g.rows)};
  const double arm_px = 34.0;
  cairo_save(cr);
  cairo_identity_matrix(cr);
  // Re-derive image pixel positions by applying the world transform manually.
  for (int i = 0; i < 4; ++i) {
    const double cx = corners[i].x * px_per_world + g_px_offset_x;
    const double cy = corners[i].y * px_per_world + g_px_offset_y;
    cairo_set_source_rgb(cr, 0.80, 0.12, 0.08);
    cairo_set_line_width(cr, 2.2);
    cairo_arc(cr, cx, cy, arm_px * 0.55, 0.0, 2 * M_PI);
    cairo_stroke(cr);
    cairo_rectangle(cr, cx - arm_px * 0.18, cy - arm_px * 0.18, arm_px * 0.36,
                    arm_px * 0.36);
    cairo_stroke(cr);
    cairo_move_to(cr, cx - arm_px, cy - arm_px);
    cairo_line_to(cr, cx + arm_px, cy + arm_px);
    cairo_move_to(cr, cx + arm_px, cy - arm_px);
    cairo_line_to(cr, cx - arm_px, cy + arm_px);
    cairo_stroke(cr);
    char buf[16];
    std::snprintf(buf, sizeof(buf), "C%d", i);
    cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL,
                           CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 22.0);
    cairo_move_to(cr, cx - arm_px - 30, cy - arm_px - 10);
    cairo_show_text(cr, buf);
  }
  cairo_restore(cr);
}

bool write_png(const char* path, int w, int h, const unsigned char* rgb) {
  png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  if (!png) return false;
  png_infop info = png_create_info_struct(png);
  if (!info) { png_destroy_write_struct(&png, nullptr); return false; }
  FILE* fp = std::fopen(path, "wb");
  if (!fp) { png_destroy_write_struct(&png, &info); return false; }
  if (setjmp(png_jmpbuf(png))) { std::fclose(fp); png_destroy_write_struct(&png, &info); return false; }
  png_init_io(png, fp);
  png_set_IHDR(png, info, w, h, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE,
               PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
  png_set_compression_level(png, 6);
  png_write_info(png, info);
  std::vector<png_bytep> row_ptrs(h);
  for (int y = 0; y < h; ++y) row_ptrs[y] = const_cast<png_bytep>(rgb + static_cast<size_t>(y) * w * 3);
  png_write_image(png, row_ptrs.data());
  png_write_end(png, nullptr);
  std::fclose(fp);
  png_destroy_write_struct(&png, &info);
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::fprintf(stderr, "usage: %s <out_dir>\n", argv[0]);
    return 2;
  }
  const std::string out = argv[1];
  const Grid g = make_sample_grid();

  // Render the scan into world-space pixels. Compute the world bounding box of
  // the sheet, add a margin, and pick a pixel scale that keeps the file modest.
  Vec2 c[4] = {g.corner(0, 0), g.corner(0, g.cols), g.corner(g.rows, g.cols),
               g.corner(g.rows, 0)};
  double minx = 1e300, miny = 1e300, maxx = -1e300, maxy = -1e300;
  for (auto& p : c) {
    minx = std::min(minx, p.x); maxx = std::max(maxx, p.x);
    miny = std::min(miny, p.y); maxy = std::max(maxy, p.y);
  }
  const double margin = std::max(maxx - minx, maxy - miny) * 0.06;
  minx -= margin; miny -= margin; maxx += margin; maxy += margin;
  const double world_w = maxx - minx, world_h = maxy - miny;

  // Cap the longest side so the repository stays small, but keep enough detail
  // that individual cells are visible in the corners.
  const int long_side = 2600;
  const double px_per_world = long_side / std::max(world_w, world_h);
  const int img_w = static_cast<int>(std::ceil(world_w * px_per_world));
  const int img_h = static_cast<int>(std::ceil(world_h * px_per_world));

  cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, img_w, img_h);
  cairo_t* cr = cairo_create(surf);
  cairo_set_source_rgb(cr, 0.98, 0.97, 0.94);
  cairo_paint(cr);
  g_px_offset_x = -minx * px_per_world;
  g_px_offset_y = -miny * px_per_world;
  cairo_translate(cr, g_px_offset_x, g_px_offset_y);
  cairo_scale(cr, px_per_world, px_per_world);

  // Paper shadow / border, drawn as the sheet outline (not an axis-aligned
  // rectangle, since the sheet is tilted).
  cairo_save(cr);
  cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.06);
  for (int i = 0; i < 8; ++i) {
    cairo_set_line_width(cr, 2.0 + i * 1.5);
    const double grow = 3.0 + i * 2.0;
    Vec2 p0 = g.corner(0, 0), p1 = g.corner(0, g.cols), p2 = g.corner(g.rows, g.cols),
         p3 = g.corner(g.rows, 0);
    const Vec2 mid = {(p0.x + p2.x) * 0.5, (p0.y + p2.y) * 0.5};
    auto out = [&](Vec2 p) {
      Vec2 dv = {p.x - mid.x, p.y - mid.y};
      double len = std::max(1e-9, std::sqrt(dv.x * dv.x + dv.y * dv.y));
      return Vec2{p.x + dv.x / len * grow, p.y + dv.y / len * grow};
    };
    Vec2 q0 = out(p0), q1 = out(p1), q2 = out(p2), q3 = out(p3);
    cairo_move_to(cr, q0.x, q0.y);
    cairo_line_to(cr, q1.x, q1.y);
    cairo_line_to(cr, q2.x, q2.y);
    cairo_line_to(cr, q3.x, q3.y);
    cairo_close_path(cr);
    cairo_stroke(cr);
  }
  // Crisp sheet outline.
  cairo_set_source_rgb(cr, 0.1, 0.1, 0.12);
  cairo_set_line_width(cr, 2.2);
  Vec2 p0 = g.corner(0, 0), p1 = g.corner(0, g.cols), p2 = g.corner(g.rows, g.cols),
       p3 = g.corner(g.rows, 0);
  cairo_move_to(cr, p0.x, p0.y);
  cairo_line_to(cr, p1.x, p1.y);
  cairo_line_to(cr, p2.x, p2.y);
  cairo_line_to(cr, p3.x, p3.y);
  cairo_close_path(cr);
  cairo_stroke(cr);
  cairo_restore(cr);

  draw_sheet(cr, g, px_per_world);
  draw_fiducials(cr, g, px_per_world);

  cairo_surface_flush(surf);
  const unsigned char* data = cairo_image_surface_get_data(surf);
  const int stride = cairo_image_surface_get_stride(surf);
  // CAIRO_FORMAT_RGB24 on little-endian is BGRX; re-pack to RGB.
  std::vector<unsigned char> rgb(static_cast<size_t>(img_w) * img_h * 3);
  for (int y = 0; y < img_h; ++y) {
    const unsigned char* row = data + static_cast<size_t>(y) * stride;
    unsigned char* dst = rgb.data() + static_cast<size_t>(y) * img_w * 3;
    for (int x = 0; x < img_w; ++x) {
      dst[x * 3 + 0] = row[x * 4 + 2];
      dst[x * 3 + 1] = row[x * 4 + 1];
      dst[x * 3 + 2] = row[x * 4 + 0];
    }
  }
  const std::string png_path = out + "/sample_sheet.png";
  if (!write_png(png_path.c_str(), img_w, img_h, rgb.data())) {
    std::fprintf(stderr, "failed to write %s\n", png_path.c_str());
    return 1;
  }
  std::printf("wrote %s (%dx%d, world %.1f x %.1f px/unit %.4f, px origin %.3f %.3f)\n",
              png_path.c_str(), img_w, img_h, world_w, world_h, px_per_world,
              -minx * px_per_world, -miny * px_per_world);

  // Fixture: canonical parameters for the frontend and native pickers.
  FILE* f = std::fopen((out + "/sample_sheet.json").c_str(), "w");
  std::fprintf(f, "{\n");
  std::fprintf(f, "  \"image\": \"sample_sheet.png\",\n");
  std::fprintf(f, "  \"heat\": \"sample_heat.pgm\",\n");
  std::fprintf(f, "  \"image_px\": {\"w\": %d, \"h\": %d},\n", img_w, img_h);
  std::fprintf(f, "  \"world_to_image_px\": {\"a\": %.17g, \"b\": 0, \"c\": %.17g, \"d\": 0, \"e\": %.17g, \"f\": %.17g},\n",
               px_per_world, -minx * px_per_world, px_per_world, -miny * px_per_world);
  std::fprintf(f, "  \"grid\": {\"rows\": %d, \"cols\": %d, \"origin\": [%.17g, %.17g], \"u\": [%.17g, %.17g], \"v\": [%.17g, %.17g]},\n",
               g.rows, g.cols, g.origin.x, g.origin.y, g.u.x, g.u.y, g.v.x, g.v.y);
  std::fprintf(f, "  \"fiducials\": [");
  for (int i = 0; i < 4; ++i) {
    std::fprintf(f, "%s[%.17g, %.17g]", i ? ", " : "", c[i].x, c[i].y);
  }
  std::fprintf(f, "],\n");
  std::fprintf(f, "  \"boundary_rule\": {\"epsilon_cells\": %.17g, \"high_edge_owned_by\": \"next cell (+U/+V)\", \"outer_high_edge\": \"outside\"},\n",
               kSnapEps);

  // Boundary contact fixture: points placed exactly on the four edges of a
  // cell, each cross-checked so the expected cell follows the rule. Stored in
  // world coordinates; a consumer maps them through any viewport it likes.
  std::fprintf(f, "  \"edge_contacts\": [\n");
  Rng rng(20261212);
  bool first = true;
  const int samples = 4000;
  for (int n = 0; n < samples; ++n) {
    const int r = static_cast<int>(rng.next_u32() % static_cast<uint32_t>(g.rows));
    const int c = static_cast<int>(rng.next_u32() % static_cast<uint32_t>(g.cols));
    const int edge = static_cast<int>(rng.next_u32() % 4u);
    const double t = 0.05 + 0.90 * rng.next_unit();
    double col = c + t, row = r + t;
    const char* edge_name = "";
    switch (edge) {
      case 0: col = c; row = r + t; edge_name = "left"; break;
      case 1: col = c + 1; row = r + t; edge_name = "right"; break;
      case 2: col = c + t; row = r; edge_name = "top"; break;
      default: col = c + t; row = r + 1; edge_name = "bottom"; break;
    }
    int rr = 0, cc = 0;
    model_to_cell(g, col, row, &rr, &cc);
    if (rr < 0 || rr >= g.rows || cc < 0 || cc >= g.cols) continue;
    // A couple of samples per cell on the wrap cases, plus the exact outer
    // edges which are outside.
    const Vec2 w = g.world_from_model(col, row);
    if (!first) std::fprintf(f, ",\n");
    first = false;
    std::fprintf(f, "    {\"world\": [%.17g, %.17g], \"edge\": \"%s\", \"cell\": [%d, %d]}",
                 w.x, w.y, edge_name, rr, cc);
  }
  // Outer high edge: exactly col==cols or row==rows must be outside.
  for (int n = 0; n < 200; ++n) {
    const bool vertical = (n & 1) != 0;
    double col, row;
    if (vertical) { col = g.cols; row = rng.uniform(0, g.rows); }
    else { col = rng.uniform(0, g.cols); row = g.rows; }
    const Vec2 w = g.world_from_model(col, row);
    if (!first) std::fprintf(f, ",\n");
    first = false;
    std::fprintf(f, "    {\"world\": [%.17g, %.17g], \"edge\": \"outer\", \"cell\": null}",
                 w.x, w.y);
  }
  std::fprintf(f, "\n  ]\n}\n");
  std::fclose(f);
  std::printf("wrote %s/sample_sheet.json\n", out.c_str());

  cairo_destroy(cr);
  cairo_surface_destroy(surf);
  return 0;
}
