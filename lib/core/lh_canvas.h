// A small 240x240 drawing surface with smooth edges and text.
#pragma once
#include <stdint.h>

namespace lh {

struct Glyph { uint8_t code; uint32_t offset; uint8_t w, h; int8_t x, y; uint8_t advance; };
struct Font { const uint8_t* bits; const Glyph* glyphs; uint8_t count, cap; };

constexpr uint16_t rgb(uint32_t c) {
  return ((c >> 8) & 0xF800) | ((c >> 5) & 0x07E0) | ((c >> 3) & 0x001F);
}

class Canvas {
 public:
  static constexpr int W = 240, H = 240;
  explicit Canvas(uint16_t* buf) : px_(buf) {}
  uint16_t* data() { return px_; }

  void clear(uint16_t c);
  void rect(int x, int y, int w, int h, uint16_t c);
  void disc(float cx, float cy, float r, uint16_t c);
  // Part of a ring. Angles in degrees, 0 = right, 90 = up.
  void arc(float cx, float cy, float r, float thick, float from, float to, uint16_t c);
  void line(float x0, float y0, float x1, float y1, float thick, uint16_t c);
  void capsule(float x0, float x1, float y, float r, uint16_t c) { line(x0, y, x1, y, r * 2, c); }

  // y is the baseline. align: 0 left, 1 centre, 2 right. Returns the width.
  int text(int x, int y, const char* s, const Font& f, uint16_t c, int align = 0);
  static int width(const char* s, const Font& f);
  // Word wrap, centred on x. Returns the baseline after the last line.
  int wrap(int x, int y, int maxW, int lineH, const char* s, const Font& f, uint16_t c);

  // Copy into out, turned so the picture is upright when the device is rolled
  // clockwise by quarter * 90 degrees.
  void rotated(int quarter, uint16_t* out) const;

 private:
  void blend(int x, int y, uint16_t c, float a);
  uint16_t* px_;
};

}  // namespace lh
