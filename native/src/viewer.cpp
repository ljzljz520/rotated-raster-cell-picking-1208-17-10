#include "tiltpick/viewer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

#include "tiltpick/json.h"

namespace tiltpick {

bool HeatRaster::load_pgm(const std::string& path, std::string* error) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    if (error) *error = "cannot open " + path;
    return false;
  }
  std::string magic;
  int maxval = 0;
  f >> magic >> width >> height >> maxval;
  if (magic != "P5" || width <= 0 || height <= 0 || maxval <= 0 || maxval > 65535) {
    if (error) *error = "bad PGM header in " + path;
    return false;
  }
  f.get();  // single whitespace after maxval
  const size_t n = static_cast<size_t>(width) * height;
  samples.resize(n);
  if (maxval > 255) {
    std::vector<unsigned char> bytes(n * 2);
    f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!f) {
      if (error) *error = "short PGM data";
      return false;
    }
    for (size_t i = 0; i < n; ++i) {
      samples[i] = static_cast<uint16_t>((bytes[2 * i] << 8) | bytes[2 * i + 1]);
    }
  } else {
    std::vector<unsigned char> bytes(n);
    f.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(n));
    if (!f) {
      if (error) *error = "short PGM data";
      return false;
    }
    for (size_t i = 0; i < n; ++i) samples[i] = static_cast<uint16_t>(bytes[i] * 257);
  }
  return true;
}

double HeatRaster::at(int x, int y) const {
  if (samples.empty()) return 0.0;
  x = std::max(0, std::min(width - 1, x));
  y = std::max(0, std::min(height - 1, y));
  return samples[static_cast<size_t>(y) * width + x] / 65535.0;
}

bool load_sample_asset(const std::string& json_path, SampleAsset* out,
                       std::string* error) {
  std::string err;
  const jsonlite::ValuePtr root = jsonlite::parse_file(json_path, &err);
  if (!root || !root->is_object()) {
    if (error) *error = "parse " + json_path + ": " + err;
    return false;
  }
  const jsonlite::ValuePtr g = root->get("grid");
  if (!g) {
    if (error) *error = "missing grid";
    return false;
  }
  out->grid.rows = g->integer("rows");
  out->grid.cols = g->integer("cols");
  const jsonlite::ValuePtr origin = g->get("origin");
  const jsonlite::ValuePtr u = g->get("u");
  const jsonlite::ValuePtr v = g->get("v");
  if (!origin || !u || !v || origin->size() < 2 || u->size() < 2 || v->size() < 2) {
    if (error) *error = "bad grid vectors";
    return false;
  }
  out->grid.origin = {origin->at(0)->number, origin->at(1)->number};
  out->grid.u = {u->at(0)->number, u->at(1)->number};
  out->grid.v = {v->at(0)->number, v->at(1)->number};

  // Resolve the image path relative to the JSON file.
  std::string dir = json_path;
  const size_t slash = dir.find_last_of('/');
  dir = slash == std::string::npos ? "." : dir.substr(0, slash);
  out->image_path = dir + "/" + root->str("image", "sample_sheet.png");
  const jsonlite::ValuePtr ipx = root->get("image_px");
  if (ipx) {
    out->image_w = ipx->integer("w");
    out->image_h = ipx->integer("h");
  }
  const jsonlite::ValuePtr w2i = root->get("world_to_image_px");
  if (w2i) {
    out->world_to_image.a = w2i->num("a", 1.0);
    out->world_to_image.b = w2i->num("b", 0.0);
    out->world_to_image.c = w2i->num("c", 0.0);
    out->world_to_image.d = w2i->num("d", 0.0);
    out->world_to_image.e = w2i->num("e", 1.0);
    out->world_to_image.f = w2i->num("f", 0.0);
  }

  // Optional heat raster is named explicitly in the JSON.
  std::string heat_path = dir + "/" + root->str("heat", "");
  if (heat_path == dir + "/") heat_path = dir + "/sample_heat.pgm";
  std::string heat_err;
  if (!out->heat.load_pgm(heat_path, &heat_err)) {
    // Heat is optional; the viewer still works with just the scan.
    std::fprintf(stderr, "note: %s\n", heat_err.c_str());
  } else {
    out->heat.rows = out->grid.rows;
    out->heat.cols = out->grid.cols;
  }
  return true;
}

Affine Camera::world_to_screen() const {
  // Rotate about the sheet centre, scale, then translate it to screen centre.
  const Affine rot = rotation_scale_translate(yaw, zoom, {0, 0});
  const Vec2 c = apply(rot, center);
  Affine m = rot;
  m.c = screen_w * 0.5 - c.x;
  m.f = screen_h * 0.5 - c.y;
  return m;
}

bool write_session_json(const std::string& path, const Session& session,
                        std::string* error) {
  std::ofstream f(path, std::ios::binary);
  if (!f) {
    if (error) *error = "cannot write " + path;
    return false;
  }
  f << "{\n  \"contacts\": [\n";
  for (size_t i = 0; i < session.contacts.size(); ++i) {
    const RecordedContact& c = session.contacts[i];
    const Viewport& vp = session.viewports[i];
    const Affine& m = vp.world_to_screen;
    char buf[512];
    std::snprintf(buf, sizeof(buf),
                  "    {\"seq\": %llu, \"sx\": %.17g, \"sy\": %.17g, "
                  "\"down_sx\": %.17g, \"down_sy\": %.17g, \"dragging\": %s, "
                  "\"viewport\": {\"a\": %.17g, \"b\": %.17g, \"c\": %.17g, "
                  "\"d\": %.17g, \"e\": %.17g, \"f\": %.17g, \"w\": %d, \"h\": %d}}%s\n",
                  static_cast<unsigned long long>(c.seq), c.sx, c.sy, c.down_sx,
                  c.down_sy, c.dragging ? "true" : "false", m.a, m.b, m.c, m.d,
                  m.e, m.f, vp.screen_w, vp.screen_h,
                  i + 1 == session.contacts.size() ? "" : ",");
    f << buf;
  }
  f << "  ]\n}\n";
  return static_cast<bool>(f);
}

}  // namespace tiltpick
