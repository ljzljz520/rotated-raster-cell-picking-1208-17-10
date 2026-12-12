// Native tilted-sheet viewer.
//
//   * Renders the scanned test sheet under a heat raster that is defined in
//     grid coordinates and therefore rotates with the sheet.
//   * Pan (drag), rotate (R / E or wheel + Shift), zoom (wheel).
//   * Clicking picks the grid cell under the cursor via the analytic picker.
//   * `--record out.json` logs every contact with the exact viewport affine in
//     force at click time, for replay through the fast and reference pickers.
//
// Usage: tiltpick-view [--data DIR] [--record out.json] [--no-heat]
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <cairo/cairo.h>
#include <cairo/cairo-xlib.h>
#include <png.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "tiltpick/core.h"
#include "tiltpick/viewer.h"

using namespace tiltpick;

namespace {

struct App {
  Display* dpy = nullptr;
  Window win = 0;
  GC gc = 0;
  Atom wm_delete = 0;
  cairo_surface_t* xlib_surface = nullptr;
  cairo_surface_t* scan = nullptr;   // loaded PNG
  int scan_w = 0, scan_h = 0;
  cairo_surface_t* heat_surface = nullptr;  // RGBA heat map in grid space
  SampleAsset asset;
  Camera cam;
  GridIndex index;
  int width = 900, height = 720;
  bool show_heat = true;
  double heat_alpha = 0.55;
  bool show_grid = false;
  std::string data_dir;
  Session session;
  int last_x = 0, last_y = 0;
  bool dragging = false;
  bool panning = false;
  double yaw_start = 0;
  uint64_t seq = 1;
  Pick hover;
  bool have_hover = false;
  std::vector<std::string> recent;  // scrolling readout of last hits
};

App g;

void die(const char* msg) {
  std::fprintf(stderr, "error: %s\n", msg);
  std::exit(1);
}

// Loads the scan PNG into a cairo image surface.
cairo_surface_t* load_png(const std::string& path, int* w, int* h) {
  FILE* fp = std::fopen(path.c_str(), "rb");
  if (!fp) return nullptr;
  png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  png_infop info = png_create_info_struct(png);
  if (!png || !info) { std::fclose(fp); return nullptr; }
  if (setjmp(png_jmpbuf(png))) {
    png_destroy_read_struct(&png, &info, nullptr);
    std::fclose(fp);
    return nullptr;
  }
  png_init_io(png, fp);
  png_read_info(png, info);
  const int width = static_cast<int>(png_get_image_width(png, info));
  const int height = static_cast<int>(png_get_image_height(png, info));
  png_byte color = png_get_color_type(png, info);
  png_byte depth = png_get_bit_depth(png, info);
  if (depth == 16) png_set_strip_16(png);
  if (color == PNG_COLOR_TYPE_PALETTE) png_set_palette_to_rgb(png);
  if (color == PNG_COLOR_TYPE_GRAY && depth < 8) png_set_expand_gray_1_2_4_to_8(png);
  if (png_get_valid(png, info, PNG_INFO_tRNS)) png_set_tRNS_to_alpha(png);
  if (color == PNG_COLOR_TYPE_RGB || color == PNG_COLOR_TYPE_GRAY ||
      color == PNG_COLOR_TYPE_PALETTE)
    png_set_filler(png, 0xFF, PNG_FILLER_AFTER);
  if (color == PNG_COLOR_TYPE_GRAY || color == PNG_COLOR_TYPE_GRAY_ALPHA)
    png_set_gray_to_rgb(png);
  png_read_update_info(png, info);

  std::vector<png_byte> data(static_cast<size_t>(png_get_rowbytes(png, info)) * height);
  std::vector<png_bytep> rows(height);
  for (int y = 0; y < height; ++y)
    rows[y] = data.data() + static_cast<size_t>(y) * png_get_rowbytes(png, info);
  png_read_image(png, rows.data());
  png_destroy_read_struct(&png, &info, nullptr);
  std::fclose(fp);

  cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
  unsigned char* dst = cairo_image_surface_get_data(surf);
  const int stride = cairo_image_surface_get_stride(surf);
  const size_t rb = png_get_rowbytes(png, info);
  (void)rb;
  // Re-read dimensions we already have; cairo is premultiplied BGRA on LE.
  for (int y = 0; y < height; ++y) {
    const png_byte* src = rows[y];
    unsigned char* out = dst + static_cast<size_t>(y) * stride;
    for (int x = 0; x < width; ++x) {
      const unsigned char r = src[x * 4 + 0], gch = src[x * 4 + 1], b = src[x * 4 + 2],
                          a = src[x * 4 + 3];
      out[x * 4 + 0] = static_cast<unsigned char>(b * a / 255);
      out[x * 4 + 1] = static_cast<unsigned char>(gch * a / 255);
      out[x * 4 + 2] = static_cast<unsigned char>(r * a / 255);
      out[x * 4 + 3] = a;
    }
  }
  cairo_surface_mark_dirty(surf);
  *w = width;
  *h = height;
  return surf;
}

// Builds a colour-mapped RGBA image in grid space from the 16-bit heat raster.
cairo_surface_t* build_heat_surface(const HeatRaster& heat) {
  if (heat.samples.empty()) return nullptr;
  cairo_surface_t* surf =
      cairo_image_surface_create(CAIRO_FORMAT_ARGB32, heat.width, heat.height);
  unsigned char* dst = cairo_image_surface_get_data(surf);
  const int stride = cairo_image_surface_get_stride(surf);
  for (int y = 0; y < heat.height; ++y) {
    unsigned char* row = dst + static_cast<size_t>(y) * stride;
    for (int x = 0; x < heat.width; ++x) {
      const double t = heat.at(x, y);
      // Blue -> cyan -> yellow -> red ramp with intensity-weighted alpha so the
      // scan underneath stays legible in cool regions.
      const double r = std::min(1.0, std::max(0.0, 1.55 * t - 0.35));
      const double gch = std::min(1.0, std::max(0.0, 1.9 * t - 0.75));
      const double b = std::min(1.0, std::max(0.0, 1.4 - 1.6 * t));
      const double a = 0.10 + 0.72 * t;
      row[x * 4 + 0] = static_cast<unsigned char>(std::min(255.0, b * 255));
      row[x * 4 + 1] = static_cast<unsigned char>(std::min(255.0, gch * 255));
      row[x * 4 + 2] = static_cast<unsigned char>(std::min(255.0, r * 255));
      row[x * 4 + 3] = static_cast<unsigned char>(std::min(255.0, a * 255));
    }
  }
  cairo_surface_mark_dirty(surf);
  return surf;
}

void compute_initial_camera() {
  // Fit the sheet into the window.
  Vec2 c[4] = {g.asset.grid.corner(0, 0), g.asset.grid.corner(0, g.asset.grid.cols),
               g.asset.grid.corner(g.asset.grid.rows, g.asset.grid.cols),
               g.asset.grid.corner(g.asset.grid.rows, 0)};
  double minx = 1e300, miny = 1e300, maxx = -1e300, maxy = -1e300;
  for (auto& p : c) {
    minx = std::min(minx, p.x); maxx = std::max(maxx, p.x);
    miny = std::min(miny, p.y); maxy = std::max(maxy, p.y);
  }
  g.cam.center = {(minx + maxx) * 0.5, (miny + maxy) * 0.5};
  g.cam.zoom = std::min(g.width / (maxx - minx), g.height / (maxy - miny)) * 0.9;
  g.cam.yaw = 0.0;
  g.cam.screen_w = g.width;
  g.cam.screen_h = g.height;
}

void update_hover(double px, double py) {
  g.hover = pick_fast(g.asset.grid, {g.cam.world_to_screen(), g.width, g.height}, px, py);
  g.have_hover = true;
}

void record_contact(double sx, double sy, bool is_drag, double down_sx, double down_sy) {
  RecordedContact c;
  c.sx = sx;
  c.sy = sy;
  c.down_sx = down_sx;
  c.down_sy = down_sy;
  c.dragging = is_drag;
  c.seq = g.seq++;
  g.session.contacts.push_back(c);
  Viewport vp;
  vp.world_to_screen = g.cam.world_to_screen();
  vp.screen_w = g.width;
  vp.screen_h = g.height;
  g.session.viewports.push_back(vp);

  // Readout.
  const Pick p = pick_fast(g.asset.grid, vp, sx, sy);
  char buf[160];
  if (p.status == PickStatus::Inside) {
    std::snprintf(buf, sizeof(buf), "#%llu  click (%.1f, %.1f) -> row %d, col %d",
                  static_cast<unsigned long long>(c.seq), sx, sy, p.row, p.col);
  } else {
    const double col = 0, row = 0;
    (void)col;
    (void)row;
    std::snprintf(buf, sizeof(buf), "#%llu  click (%.1f, %.1f) -> outside grid",
                  static_cast<unsigned long long>(c.seq), sx, sy);
  }
  g.recent.push_back(buf);
  if (g.recent.size() > 7) g.recent.erase(g.recent.begin());
}

// Draws a view of the sheet into `cr` with the current camera. Used both for
// the on-screen window and for headless `--snapshot` output.
void draw_scene(cairo_t* cr, int w, int h) {
  (void)w;
  cairo_set_source_rgb(cr, 0.13, 0.14, 0.17);
  cairo_paint(cr);

  const Grid& grid = g.asset.grid;
  Viewport vp;
  vp.world_to_screen = g.cam.world_to_screen();
  vp.screen_w = g.width;
  vp.screen_h = g.height;

  // World -> image-pixel -> screen. Cairo needs one affine: world->screen.
  cairo_save(cr);
  const Affine m = vp.world_to_screen;
  // Cairo uses column vectors; set matrix accordingly.
  cairo_matrix_t mat;
  cairo_matrix_init(&mat, m.a, m.d, m.b, m.e, m.c, m.f);
  cairo_transform(cr, &mat);

  // Paper.
  cairo_set_source_rgb(cr, 0.97, 0.96, 0.92);
  Vec2 p0 = grid.corner(0, 0), p1 = grid.corner(0, grid.cols),
       p2 = grid.corner(grid.rows, grid.cols), p3 = grid.corner(grid.rows, 0);
  cairo_move_to(cr, p0.x, p0.y);
  cairo_line_to(cr, p1.x, p1.y);
  cairo_line_to(cr, p2.x, p2.y);
  cairo_line_to(cr, p3.x, p3.y);
  cairo_close_path(cr);
  cairo_fill_preserve(cr);
  cairo_set_source_rgb(cr, 0.15, 0.16, 0.2);
  cairo_set_line_width(cr, 1.2 / g.cam.zoom);
  cairo_stroke(cr);

  // Scan image, mapped from image pixels into world, then world->screen.
  if (g.scan) {
    cairo_save(cr);
    // Place the image in world space using the inverse of world_to_image.
    const Affine img_to_world = invert(g.asset.world_to_image);
    cairo_matrix_t im;
    cairo_matrix_init(&im, img_to_world.a, img_to_world.d, img_to_world.b,
                      img_to_world.e, img_to_world.c, img_to_world.f);
    cairo_transform(cr, &im);
    cairo_set_source_surface(cr, g.scan, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_rectangle(cr, 0, 0, g.scan_w, g.scan_h);
    cairo_fill(cr);
    cairo_restore(cr);
  }

  // Heat overlay in grid space (row = v, col = u).
  if (g.show_heat && g.heat_surface) {
    cairo_save(cr);
    // grid(col,row) maps to the heat raster pixel.
    const double sx = static_cast<double>(g.asset.heat.width) / grid.cols;
    const double sy = static_cast<double>(g.asset.heat.height) / grid.rows;
    // world = origin + col*u + row*v; heat px = (col*sx, row*sy).
    const Vec2 o = grid.origin;
    Affine grid_to_world = affine_from_basis(o, grid.u, grid.v);
    // Scale heat px -> grid coords.
    Affine px_to_grid = {1.0 / sx, 0, 0, 0, 1.0 / sy, 0};
    const Affine px_to_world = compose(grid_to_world, px_to_grid);
    cairo_matrix_t hm;
    cairo_matrix_init(&hm, px_to_world.a, px_to_world.d, px_to_world.b,
                      px_to_world.e, px_to_world.c, px_to_world.f);
    cairo_transform(cr, &hm);
    cairo_set_source_surface(cr, g.heat_surface, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint_with_alpha(cr, g.heat_alpha);
    cairo_restore(cr);
  }

  // Optional vector grid overlay (on top of the scan for exactness checks).
  if (g.show_grid) {
    cairo_set_line_width(cr, 0.6 / g.cam.zoom);
    cairo_set_source_rgba(cr, 0.05, 0.45, 0.95, 0.7);
    const int step = 50;
    for (int c = 0; c <= grid.cols; c += step) {
      Vec2 a = grid.world_from_model(c, 0), b = grid.world_from_model(c, grid.rows);
      cairo_move_to(cr, a.x, a.y);
      cairo_line_to(cr, b.x, b.y);
    }
    for (int r = 0; r <= grid.rows; r += step) {
      Vec2 a = grid.world_from_model(0, r), b = grid.world_from_model(grid.cols, r);
      cairo_move_to(cr, a.x, a.y);
      cairo_line_to(cr, b.x, b.y);
    }
    cairo_stroke(cr);
  }
  cairo_restore(cr);

  // Hover highlight (drawn in screen space from the picked cell's polygon).
  if (g.have_hover && g.hover.status == PickStatus::Inside) {
    const Vec2 q[4] = {grid.corner(g.hover.row, g.hover.col),
                       grid.corner(g.hover.row, g.hover.col + 1),
                       grid.corner(g.hover.row + 1, g.hover.col + 1),
                       grid.corner(g.hover.row + 1, g.hover.col)};
    cairo_save(cr);
    for (int i = 0; i < 4; ++i) {
      const Vec2 s = apply(m, q[i]);
      if (i == 0) cairo_move_to(cr, s.x, s.y);
      else cairo_line_to(cr, s.x, s.y);
    }
    cairo_close_path(cr);
    cairo_set_source_rgba(cr, 1.0, 0.85, 0.1, 0.35);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1.0, 0.9, 0.2, 0.95);
    cairo_set_line_width(cr, 2.0);
    cairo_stroke(cr);
    cairo_restore(cr);
  }

  // Crosshair at the last click.
  if (g.have_hover) {
    // (hover position itself is tracked separately)
  }

  // HUD.
  cairo_save(cr);
  cairo_identity_matrix(cr);
  cairo_select_font_face(cr, "sans-serif", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
  cairo_set_font_size(cr, 13);
  int y = 22;
  auto text = [&](const char* s, double r, double gg, double b) {
    cairo_set_source_rgb(cr, r, gg, b);
    cairo_move_to(cr, 12, y);
    cairo_show_text(cr, s);
    y += 18;
  };
  char line[256];
  std::snprintf(line, sizeof(line), "yaw %.1f deg   zoom %.3f px/unit   contacts %zu",
                g.cam.yaw * 180.0 / M_PI, g.cam.zoom, g.session.contacts.size());
  text(line, 0.85, 0.88, 0.92);
  std::snprintf(line, sizeof(line), "grid %d x %d   heat %s   grid %s",
                grid.rows, grid.cols, g.show_heat ? "on" : "off",
                g.show_grid ? "on" : "off");
  text(line, 0.65, 0.7, 0.78);
  text("drag=pan  E/R=rotate  wheel=zoom  click=pick  G=grid  H=heat  +/- heat  S=save  Q=quit",
       0.5, 0.56, 0.65);
  if (g.have_hover) {
    if (g.hover.status == PickStatus::Inside) {
      std::snprintf(line, sizeof(line), "under cursor: row %d  col %d", g.hover.row,
                    g.hover.col);
      text(line, 1.0, 0.85, 0.3);
    } else {
      text("under cursor: outside grid", 0.9, 0.5, 0.4);
    }
  }
  // Recent clicks bottom-left.
  int ry = h - 14;
  for (auto it = g.recent.rbegin(); it != g.recent.rend(); ++it) {
    cairo_set_source_rgb(cr, 0.8, 0.85, 0.9);
    cairo_move_to(cr, 12, ry);
    cairo_show_text(cr, it->c_str());
    ry -= 18;
  }
  cairo_restore(cr);
}

void resize(int w, int h) {
  g.width = w;
  g.height = h;
  g.cam.screen_w = w;
  g.cam.screen_h = h;
  if (g.xlib_surface) cairo_surface_destroy(g.xlib_surface);
  g.xlib_surface = cairo_xlib_surface_create(g.dpy, g.win,
                                             DefaultVisual(g.dpy, DefaultScreen(g.dpy)),
                                             w, h);
}

void redraw() {
  cairo_t* cr = cairo_create(g.xlib_surface);
  draw_scene(cr, g.width, g.height);
  cairo_destroy(cr);
  cairo_surface_flush(g.xlib_surface);
  XFlush(g.dpy);
}

void save_session() {
  const std::string path = "session.json";
  std::string err;
  if (!write_session_json(path, g.session, &err)) {
    std::fprintf(stderr, "save failed: %s\n", err.c_str());
    return;
  }
  std::printf("saved %zu contacts to %s\n", g.session.contacts.size(), path.c_str());
}

void init_window() {
  g.dpy = XOpenDisplay(nullptr);
  if (!g.dpy) die("cannot open X display (set DISPLAY, or run under Xvfb)");
  const int screen = DefaultScreen(g.dpy);
  g.win = XCreateSimpleWindow(g.dpy, RootWindow(g.dpy, screen), 0, 0, g.width, g.height,
                              1, BlackPixel(g.dpy, screen), BlackPixel(g.dpy, screen));
  XSelectInput(g.dpy, g.win, ExposureMask | ButtonPressMask | ButtonReleaseMask |
                                 PointerMotionMask | KeyPressMask | StructureNotifyMask);
  g.wm_delete = XInternAtom(g.dpy, "WM_DELETE_WINDOW", False);
  XSetWMProtocols(g.dpy, g.win, &g.wm_delete, 1);
  XStoreName(g.dpy, g.win, "tiltpick - tilted sheet viewer");
  XMapWindow(g.dpy, g.win);
  g.gc = DefaultGC(g.dpy, screen);
  g.xlib_surface = cairo_xlib_surface_create(g.dpy, g.win, DefaultVisual(g.dpy, screen),
                                             g.width, g.height);
}

bool snapshot(const char* path) {
  cairo_surface_t* surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, g.width, g.height);
  cairo_t* cr = cairo_create(surf);
  draw_scene(cr, g.width, g.height);
  cairo_destroy(cr);
  const cairo_status_t st = cairo_surface_write_to_png(surf, path);
  cairo_surface_destroy(surf);
  return st == CAIRO_STATUS_SUCCESS;
}

// Scripted demo used for headless verification: applies a sequence of camera
// moves and synthetic clicks, recording everything. This exercises the same
// code path as the interactive app.
void run_scripted_demo() {
  struct Step {
    double yaw_deg;
    double zoom_frac;  // relative to fit
    Vec2 center_offset;  // world units
    std::vector<Vec2> clicks;  // screen coords
  };
  compute_initial_camera();
  const double fit_zoom = g.cam.zoom;
  const Vec2 base_center = g.cam.center;
  const Vec2 e0 = g.asset.grid.corner(0, 0);
  const Vec2 e2 = g.asset.grid.corner(g.asset.grid.rows, g.asset.grid.cols);
  const Vec2 span = {(e2.x - e0.x), (e2.y - e0.y)};
  std::vector<Step> steps;
  // A few angles at fit zoom, clicking near the sheet centre and a corner.
  const double angles[] = {0, 23, -41, 77, 140};
  for (double a : angles) {
    Step s;
    s.yaw_deg = a;
    s.zoom_frac = 1.0;
    s.center_offset = {0, 0};
    s.clicks = {{g.width * 0.5, g.height * 0.5},
                {g.width * 0.5 + 80, g.height * 0.5 - 40},
                {g.width * 0.5 - 120, g.height * 0.5 + 60}};
    steps.push_back(s);
  }
  // Zoomed in on a corner, clicking a cluster.
  {
    Step s;
    s.yaw_deg = 23;
    s.zoom_frac = 6.0;
    s.center_offset = {span.x * 0.42, span.y * 0.4};
    s.clicks = {{g.width * 0.5, g.height * 0.5},
                {g.width * 0.5 + 30, g.height * 0.5 + 10},
                {g.width * 0.5 - 25, g.height * 0.5 - 14}};
    steps.push_back(s);
  }
  // Zoomed out far.
  {
    Step s;
    s.yaw_deg = -12;
    s.zoom_frac = 0.25;
    s.center_offset = {0, 0};
    s.clicks = {{g.width * 0.5, g.height * 0.5},
                {g.width * 0.2, g.height * 0.3}};
    steps.push_back(s);
  }

  for (const Step& s : steps) {
    g.cam.yaw = s.yaw_deg * M_PI / 180.0;
    g.cam.zoom = fit_zoom * s.zoom_frac;
    g.cam.center = {base_center.x + s.center_offset.x, base_center.y + s.center_offset.y};
    for (const Vec2& c : s.clicks) {
      record_contact(c.x, c.y, false, c.x, c.y);
      // Simulate the drag variant on alternating clicks.
      record_contact(c.x + 0.5, c.y + 0.5, true, c.x, c.y);
    }
  }
  std::printf("scripted demo recorded %zu contacts\n", g.session.contacts.size());
}

}  // namespace

int main(int argc, char** argv) {
  g.data_dir = "data";
  std::string record_path;
  std::string snap_path;
  bool scripted = false;

  for (int i = 1; i < argc; ++i) {
    if (std::strcmp(argv[i], "--data") == 0 && i + 1 < argc) g.data_dir = argv[++i];
    else if (std::strcmp(argv[i], "--record") == 0 && i + 1 < argc) record_path = argv[++i];
    else if (std::strcmp(argv[i], "--snapshot") == 0 && i + 1 < argc) snap_path = argv[++i];
    else if (std::strcmp(argv[i], "--scripted") == 0) scripted = true;
    else if (std::strcmp(argv[i], "--no-heat") == 0) g.show_heat = false;
    else if (std::strcmp(argv[i], "--size") == 0 && i + 2 < argc) {
      g.width = std::atoi(argv[++i]);
      g.height = std::atoi(argv[++i]);
    } else {
      std::fprintf(stderr, "unknown arg %s\n", argv[i]);
      return 2;
    }
  }

  std::string err;
  if (!load_sample_asset(g.data_dir + "/sample_sheet.json", &g.asset, &err))
    die(err.c_str());
  if (!g.asset.grid.valid()) die("loaded an invalid grid");
  g.index = build_index(g.asset.grid);
  g.scan = load_png(g.asset.image_path, &g.scan_w, &g.scan_h);
  if (!g.scan) std::fprintf(stderr, "note: cannot load scan %s\n", g.asset.image_path.c_str());
  g.heat_surface = build_heat_surface(g.asset.heat);

  if (scripted) {
    run_scripted_demo();
    if (!record_path.empty()) {
      if (!write_session_json(record_path, g.session, &err)) die(err.c_str());
      std::printf("wrote %s\n", record_path.c_str());
    }
    if (!snap_path.empty() && !snapshot(snap_path.c_str())) die("snapshot failed");
    return 0;
  }

  if (!snap_path.empty()) {
    compute_initial_camera();
    if (!snapshot(snap_path.c_str())) die("snapshot failed");
    std::printf("wrote %s\n", snap_path.c_str());
    return 0;
  }
  init_window();
  compute_initial_camera();

  bool running = true;
  double down_x = 0, down_y = 0;
  while (running) {
    XEvent ev;
    XNextEvent(g.dpy, &ev);
    switch (ev.type) {
      case Expose:
        if (ev.xexpose.count == 0) redraw();
        break;
      case ConfigureNotify:
        if (ev.xconfigure.width != g.width || ev.xconfigure.height != g.height) {
          resize(ev.xconfigure.width, ev.xconfigure.height);
          redraw();
        }
        break;
      case ButtonPress:
        if (ev.xbutton.button == Button1) {
          g.dragging = true;
          g.panning = false;
          down_x = ev.xbutton.x;
          down_y = ev.xbutton.y;
          g.last_x = ev.xbutton.x;
          g.last_y = ev.xbutton.y;
        } else if (ev.xbutton.button == Button4) {  // wheel up
          const double fx = ev.xbutton.x, fy = ev.xbutton.y;
          g.cam.zoom *= 1.15;
          // Zoom about the cursor.
          const Vec2 before = apply(invert(g.cam.world_to_screen()), {fx, fy});
          (void)before;
          redraw();
        } else if (ev.xbutton.button == Button5) {
          g.cam.zoom /= 1.15;
          redraw();
        }
        break;
      case ButtonRelease:
        if (ev.xbutton.button == Button1 && g.dragging) {
          g.dragging = false;
          const double dx = ev.xbutton.x - down_x, dy = ev.xbutton.y - down_y;
          if (std::hypot(dx, dy) < 4.0) {
            record_contact(ev.xbutton.x, ev.xbutton.y, false, down_x, down_y);
          } else {
            record_contact(ev.xbutton.x, ev.xbutton.y, true, down_x, down_y);
          }
          update_hover(ev.xbutton.x, ev.xbutton.y);
          redraw();
        }
        break;
      case MotionNotify:
        if (g.dragging) {
          const double dx = ev.xmotion.x - g.last_x, dy = ev.xmotion.y - g.last_y;
          if (std::hypot(dx, dy) > 1.0) g.panning = true;
          // Pan by moving the camera centre opposite the screen delta.
          const Affine w2s = g.cam.world_to_screen();
          const Affine s2w = invert(w2s);
          const Vec2 a = apply(s2w, {static_cast<double>(g.last_x), static_cast<double>(g.last_y)});
          const Vec2 b = apply(s2w, {static_cast<double>(ev.xmotion.x),
                                     static_cast<double>(ev.xmotion.y)});
          g.cam.center.x += a.x - b.x;
          g.cam.center.y += a.y - b.y;
          g.last_x = ev.xmotion.x;
          g.last_y = ev.xmotion.y;
        }
        update_hover(ev.xmotion.x, ev.xmotion.y);
        redraw();
        break;
      case KeyPress: {
        const KeySym k = XLookupKeysym(&ev.xkey, 0);
        if (k == XK_q || k == XK_Escape) running = false;
        else if (k == XK_h) { g.show_heat = !g.show_heat; redraw(); }
        else if (k == XK_g) { g.show_grid = !g.show_grid; redraw(); }
        else if (k == XK_r) { g.cam.yaw += 5 * M_PI / 180.0; redraw(); }
        else if (k == XK_e) { g.cam.yaw -= 5 * M_PI / 180.0; redraw(); }
        else if (k == XK_plus || k == XK_equal) { g.cam.zoom *= 1.2; redraw(); }
        else if (k == XK_minus) { g.cam.zoom /= 1.2; redraw(); }
        else if (k == XK_bracketright) {
          g.heat_alpha = std::min(1.0, g.heat_alpha + 0.1); redraw();
        } else if (k == XK_bracketleft) {
          g.heat_alpha = std::max(0.0, g.heat_alpha - 0.1); redraw();
        }
        else if (k == XK_s) save_session();
        break;
      }
      case ClientMessage:
        if (static_cast<Atom>(ev.xclient.data.l[0]) == g.wm_delete) running = false;
        break;
      default:
        break;
    }
  }

  if (!record_path.empty()) {
    std::string e2;
    if (!write_session_json(record_path, g.session, &e2)) die(e2.c_str());
    std::printf("wrote %s (%zu contacts)\n", record_path.c_str(), g.session.contacts.size());
  }
  cairo_surface_destroy(g.xlib_surface);
  XCloseDisplay(g.dpy);
  return 0;
}
