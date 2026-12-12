#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "tiltpick/core.h"

namespace tiltpick {

// Loads a 16-bit PGM written by tools/gen_heatmap.cpp.
struct HeatRaster {
  int width = 0;
  int height = 0;
  int rows = 0;  // grid rows the raster spans
  int cols = 0;
  std::vector<uint16_t> samples;  // row-major, width*height

  bool load_pgm(const std::string& path, std::string* error);
  double at(int x, int y) const;
};

struct SampleAsset {
  Grid grid;
  std::string image_path;   // resolved path to the scan PNG
  int image_w = 0, image_h = 0;
  Affine world_to_image;    // world -> scan pixel
  HeatRaster heat;
};

// Parses data/sample_sheet.json plus the sibling PNG/PGM.
bool load_sample_asset(const std::string& json_path, SampleAsset* out,
                       std::string* error);

// Interactive state. World coordinates are the model sheet's own units.
struct Camera {
  double yaw = 0.0;        // radians, rotation about the sheet centre
  double zoom = 1.0;       // screen pixels per world unit
  Vec2 center;             // world point shown at the screen centre
  int screen_w = 0;
  int screen_h = 0;

  Affine world_to_screen() const;
};

// Records every real contact together with the viewport affine that was live
// at the moment of the click, so a replay reproduces the same answer exactly.
struct RecordedContact {
  double sx = 0.0, sy = 0.0;
  double down_sx = 0.0, down_sy = 0.0;
  bool dragging = false;
  uint64_t seq = 0;
};

struct Session {
  std::vector<RecordedContact> contacts;
  std::vector<Viewport> viewports;  // parallel to contacts
};

// Writes {"viewports":[...],"contacts":[...]} in the exact numeric form the
// native replayer consumes.
bool write_session_json(const std::string& path, const Session& session,
                        std::string* error);

}  // namespace tiltpick
