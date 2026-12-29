#include "lh_canvas.h"
#include <math.h>
#include <string.h>

namespace lh {

void Canvas::blend(int x, int y, uint16_t c, float a) {
  if (a <= 0 || x < 0 || y < 0 || x >= W || y >= H) return;
  uint16_t& p = px_[y * W + x];
  if (a >= 1) { p = c; return; }
  int k = (int)(a * 32), n = 32 - k;
  int r = ((c >> 11) * k + (p >> 11) * n) >> 5;
  int g = (((c >> 5) & 63) * k + ((p >> 5) & 63) * n) >> 5;
  int b = ((c & 31) * k + (p & 31) * n) >> 5;
  p = r << 11 | g << 5 | b;
}

void Canvas::clear(uint16_t c) {
  for (int i = 0; i < W * H; i++) px_[i] = c;
}

void Canvas::rect(int x, int y, int w, int h, uint16_t c) {
  for (int j = y < 0 ? 0 : y; j < y + h && j < H; j++)
    for (int i = x < 0 ? 0 : x; i < x + w && i < W; i++) px_[j * W + i] = c;
}

void Canvas::disc(float cx, float cy, float r, uint16_t c) {
  for (int y = (int)(cy - r - 1); y <= cy + r + 1; y++)
    for (int x = (int)(cx - r - 1); x <= cx + r + 1; x++)
      blend(x, y, c, r + 0.5f - sqrtf((x - cx) * (x - cx) + (y - cy) * (y - cy)));
}

void Canvas::arc(float cx, float cy, float r, float thick, float from, float to, uint16_t c) {
  float o = r + thick / 2, half = thick / 2;
  for (int y = (int)(cy - o - 1); y <= cy + o + 1; y++)
    for (int x = (int)(cx - o - 1); x <= cx + o + 1; x++) {
      float dx = x - cx, dy = cy - y, d2 = dx * dx + dy * dy;
      if (d2 > (o + 1) * (o + 1) || d2 < (r - half - 1) * (r - half - 1)) continue;
      float a = atan2f(dy, dx) * 57.29578f;
      while (a < from) a += 360;
      if (a > to) continue;
      blend(x, y, c, half + 0.5f - fabsf(sqrtf(d2) - r));
    }
}

void Canvas::line(float x0, float y0, float x1, float y1, float thick, uint16_t c) {
  float r = thick / 2, dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy;
  for (int y = (int)(fminf(y0, y1) - r - 1); y <= fmaxf(y0, y1) + r + 1; y++)
    for (int x = (int)(fminf(x0, x1) - r - 1); x <= fmaxf(x0, x1) + r + 1; x++) {
      float t = l2 > 0 ? ((x - x0) * dx + (y - y0) * dy) / l2 : 0;
      t = t < 0 ? 0 : t > 1 ? 1 : t;
      float ex = x - x0 - t * dx, ey = y - y0 - t * dy;
      blend(x, y, c, r + 0.5f - sqrtf(ex * ex + ey * ey));
    }
}

static const Glyph* find(const Font& f, char ch) {
  for (int i = 0; i < f.count; i++)
    if (f.glyphs[i].code == (uint8_t)ch) return &f.glyphs[i];
  return nullptr;
}

int Canvas::width(const char* s, const Font& f) {
  int w = 0;
  for (; *s; s++)
    if (const Glyph* g = find(f, *s)) w += g->advance;
  return w;
}

int Canvas::text(int x, int y, const char* s, const Font& f, uint16_t c, int align) {
  int total = width(s, f);
  x -= align == 1 ? total / 2 : align == 2 ? total : 0;
  for (; *s; s++) {
    const Glyph* g = find(f, *s);
    if (!g) continue;
    const uint8_t* b = f.bits + g->offset;
    for (int i = 0; i < g->w * g->h; i++) {
      int v = i & 1 ? b[i / 2] & 15 : b[i / 2] >> 4;
      if (v) blend(x + g->x + i % g->w, y + g->y + i / g->w, c, v / 15.0f);
    }
    x += g->advance;
  }
  return total;
}

int Canvas::wrap(int x, int y, int maxW, int lineH, const char* s, const Font& f, uint16_t c) {
  char ln[64] = "";
  while (*s) {
    const char* e = s + strcspn(s, " ");
    char tryLn[64];
    size_t have = strlen(ln), word = e - s;
    if (have + word + 2 > sizeof ln) break;
    memcpy(tryLn, ln, have);
    if (have) tryLn[have++] = ' ';
    memcpy(tryLn + have, s, word);
    tryLn[have + word] = 0;
    if (ln[0] && width(tryLn, f) > maxW) {
      text(x, y, ln, f, c, 1);
      y += lineH;
      memcpy(ln, s, word);
      ln[word] = 0;
    } else {
      strcpy(ln, tryLn);
    }
    s = *e ? e + 1 : e;
  }
  if (ln[0]) {
    text(x, y, ln, f, c, 1);
    y += lineH;
  }
  return y;
}

void Canvas::rotated(int q, uint16_t* out) const {
  for (int y = 0; y < H; y++)
    for (int x = 0; x < W; x++) {
      int sx = x, sy = y;
      if (q == 1) { sx = W - 1 - y; sy = x; }        // turn picture counter-clockwise
      else if (q == 2) { sx = W - 1 - x; sy = H - 1 - y; }
      else if (q == 3) { sx = y; sy = H - 1 - x; }
      out[y * W + x] = px_[sy * W + sx];
    }
}

}  // namespace lh
