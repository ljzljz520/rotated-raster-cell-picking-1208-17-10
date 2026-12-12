// Procedural heat raster in grid (row/col) space, written as a 16-bit PGM.
// The viewer overlays it on the scanned sheet; because it is defined in grid
// coordinates it rotates with the sheet and stays registered at every view.
//
// Usage: gen_heatmap <rows> <cols> <out.pgm>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <png.h>
#include <string>
#include <vector>

namespace {

// Deterministic value noise, sum of a few octaves, plus a couple of hot spots.
double hash2(int x, int y, int seed) {
  unsigned h = static_cast<unsigned>(x) * 374761393u +
               static_cast<unsigned>(y) * 668265263u +
               static_cast<unsigned>(seed) * 2246822519u;
  h = (h ^ (h >> 13)) * 1274126177u;
  h ^= h >> 16;
  return (h & 0xFFFFFF) / static_cast<double>(0xFFFFFF);
}

double smooth(double t) { return t * t * (3.0 - 2.0 * t); }

double value_noise(double x, double y, int seed) {
  const int xi = static_cast<int>(std::floor(x)), yi = static_cast<int>(std::floor(y));
  const double fx = smooth(x - xi), fy = smooth(y - yi);
  const double a = hash2(xi, yi, seed), b = hash2(xi + 1, yi, seed);
  const double c = hash2(xi, yi + 1, seed), d = hash2(xi + 1, yi + 1, seed);
  return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy;
}

double field(double u, double v) {
  double val = 0.0;
  double amp = 0.6, freq = 1.6;
  for (int o = 0; o < 4; ++o) {
    val += amp * value_noise(u * freq, v * freq, 11 + o);
    freq *= 2.1;
    amp *= 0.45;
  }
  const double spots[4][3] = {{0.24, 0.32, 0.42}, {0.73, 0.42, 0.50},
                              {0.47, 0.80, 0.38}, {0.86, 0.82, 0.30}};
  for (auto& s : spots) {
    const double dx = (u - s[0]) * 1.5, dy = (v - s[1]);
    val += s[2] * std::exp(-(dx * dx + dy * dy) / 0.012);
  }
  val += 0.25 * std::exp(-std::pow((u - v * 0.8 - 0.08), 2) / 0.006);
  return val;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 4) {
    std::fprintf(stderr, "usage: %s <rows> <cols> <out.pgm> [hz]\n", argv[0]);
    return 2;
  }
  const int rows = std::atoi(argv[1]);
  const int cols = std::atoi(argv[2]);
  const int hz = argc > 4 ? std::atoi(argv[4]) : 2;
  if (rows <= 0 || cols <= 0 || hz <= 0) return 2;

  const int th = std::max(4, rows / hz), tw = std::max(4, cols / hz);
  std::vector<uint16_t> img(static_cast<size_t>(th) * tw);
  double lo = 1e300, hi = -1e300;
  std::vector<double> f(static_cast<size_t>(th) * tw);
  for (int y = 0; y < th; ++y) {
    for (int x = 0; x < tw; ++x) {
      const double u = (x + 0.5) / tw, v = (y + 0.5) / th;
      double val = field(u, v);
      f[static_cast<size_t>(y) * tw + x] = val;
      lo = std::min(lo, val);
      hi = std::max(hi, val);
    }
  }
  const double span = hi > lo ? hi - lo : 1.0;
  for (size_t i = 0; i < f.size(); ++i)
    img[i] = static_cast<uint16_t>(((f[i] - lo) / span) * 65535.0);

  FILE* fp = std::fopen(argv[3], "wb");
  if (!fp) { std::perror("open"); return 1; }
  std::fprintf(fp, "P5\n%d %d\n65535\n", tw, th);
  // PGM 16-bit samples are big-endian.
  std::vector<unsigned char> bytes(img.size() * 2);
  for (size_t i = 0; i < img.size(); ++i) {
    bytes[2 * i] = static_cast<unsigned char>(img[i] >> 8);
    bytes[2 * i + 1] = static_cast<unsigned char>(img[i] & 0xFF);
  }
  std::fwrite(bytes.data(), 1, bytes.size(), fp);
  std::fclose(fp);
  std::printf("wrote %s (%dx%d, range %.4f..%.4f)\n", argv[3], tw, th, lo, hi);

  // Colour PNG companion for the browser frontend (same intensity ramp as the
  // native overlay, alpha baked in for direct canvas compositing).
  std::string png_path = argv[3];
  const size_t dot = png_path.find_last_of('.');
  png_path = (dot == std::string::npos ? png_path : png_path.substr(0, dot)) + ".png";
  png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
  png_infop info = png_create_info_struct(png);
  FILE* pf = std::fopen(png_path.c_str(), "wb");
  if (png && info && pf) {
    if (!setjmp(png_jmpbuf(png))) {
      png_init_io(png, pf);
      png_set_IHDR(png, info, tw, th, 8, PNG_COLOR_TYPE_RGBA, PNG_INTERLACE_NONE,
                   PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
      png_write_info(png, info);
      std::vector<unsigned char> rgba(static_cast<size_t>(tw) * th * 4);
      for (size_t i = 0; i < img.size(); ++i) {
        const double t = img[i] / 65535.0;
        const double r = std::min(1.0, std::max(0.0, 1.55 * t - 0.35));
        const double gch = std::min(1.0, std::max(0.0, 1.9 * t - 0.75));
        const double b = std::min(1.0, std::max(0.0, 1.4 - 1.6 * t));
        const double a = 0.10 + 0.72 * t;
        rgba[i * 4 + 0] = static_cast<unsigned char>(r * 255);
        rgba[i * 4 + 1] = static_cast<unsigned char>(gch * 255);
        rgba[i * 4 + 2] = static_cast<unsigned char>(b * 255);
        rgba[i * 4 + 3] = static_cast<unsigned char>(a * 255);
      }
      std::vector<png_bytep> rows(th);
      for (int y = 0; y < th; ++y)
        rows[y] = rgba.data() + static_cast<size_t>(y) * tw * 4;
      png_write_image(png, rows.data());
      png_write_end(png, nullptr);
      std::printf("wrote %s (%dx%d)\n", png_path.c_str(), tw, th);
    }
    std::fclose(pf);
  }
  png_destroy_write_struct(&png, &info);
  return 0;
}
