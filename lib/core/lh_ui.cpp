#include "lh_ui.h"
#include <stdio.h>
#include "lh_fonts.h"
#include "qrcodegen.hpp"

namespace lh {

// The yellow-green is the colour of spirit-level fluid. It means "good" and
// nothing else, except inside the vials.
static constexpr uint16_t kBg = rgb(0x0A0E12), kPanel = rgb(0x25303A), kLine = rgb(0x4A5865);
static constexpr uint16_t kText = rgb(0xF4F7F9), kDim = rgb(0x9DADBB), kVial = rgb(0xC6F135);
static constexpr uint16_t kWarn = rgb(0xFF9A3D), kInk = rgb(0x10160A);
static uint16_t kVialOr(uint16_t col) { return col == kInk ? kInk : kVial; }

// What each button does, in the corner next to that button, with a pointer to it.
static void hints(Canvas& c, const App& app, const char* a, const char* b, uint16_t col = kText) {
  for (int i = 0; i < 2; i++) {
    const char* s = i ? b : a;
    if (!s) continue;
    int side, corner = app.buttonCorner(i ? BTN_B : BTN_A, &side);
    bool right = corner < 2, top = corner == 0 || corner == 3;
    int w = Canvas::width(s, kSmall), y = top ? 22 : 232;
    if (side == 0 || side == 2) {  // pointer beside the word
      int x = right ? 236 : 4, d = right ? -1 : 1;
      for (int k = 0; k <= 9; k++) c.rect(x + d * k, y - 7 - k * 6 / 9, 1, 1 + 2 * (k * 6 / 9), kVialOr(col));
      c.text(right ? 222 : 18, y, s, kSmall, col, right ? 2 : 0);
    } else {  // pointer above or below the word
      int x = right ? 236 - w / 2 : 4 + w / 2, tip = top ? 2 : 237, d = top ? 1 : -1;
      for (int k = 0; k <= 7; k++) c.rect(x - k * 8 / 7, tip + d * k, 1 + 2 * (k * 8 / 7), 1, kVialOr(col));
      c.text(x, top ? 27 : 226, s, kSmall, col, 1);
    }
  }
}

static void notice(Canvas& c, const char* title, const char* body) {
  int y = c.wrap(120, 96, 212, 28, title, kText_, kWarn);
  c.wrap(120, y + 6, 212, 23, body, kSmall, kDim);
}

static void drawAngle(Canvas& c, const App& a) {
  const Reading& r = a.reading();
  if (!a.imuOk) return notice(c, "Motion sensor not found", "Restart the tool. If it stays, check the board.");
  if (!r.upright) {
    notice(c, "Stand it upright", "Angles are measured with the screen facing sideways.");
    return hints(c, a, "Next", nullptr);
  }
  bool good = a.onTarget();
  uint16_t fg = good ? kInk : kText, dim = good ? kInk : kDim;
  if (good) c.clear(kVial);

  // Protractor: 0 on the right is the table, straight up is square to it.
  const float cx = 120, cy = 128, rad = 108;
  c.arc(cx, cy, rad, 6, 40, 140, good ? kInk : kPanel);
  // Spread the useful 0-60 degrees of bevel over the visible arc.
  auto at = [](float bevel) { return 140 - fminf(bevel, 60) * (100 / 60.0f); };
  for (int d = 0; d <= 60; d += 15) {
    float t = at(d) / kDeg;
    c.line(cx + cosf(t) * 97, cy - sinf(t) * 97, cx + cosf(t) * 103, cy - sinf(t) * 103, 2, dim);
  }
  if (a.settings.targetOn && !good) {
    float t = at(a.settings.target) / kDeg;
    c.line(cx + cosf(t) * 96, cy - sinf(t) * 96, cx + cosf(t) * 114, cy - sinf(t) * 114, 5, kVial);
  }
  if (!r.onTable) {
    float t = at(r.bevel) / kDeg;
    c.disc(cx + cosf(t) * rad, cy - sinf(t) * rad, 7, good ? kInk : kText);
  }

  bool table = a.settings.fromTable || r.onTable;
  char s[32];
  snprintf(s, sizeof s, "%.1f\xB0", table ? r.showTable : r.showBevel);
  c.text(124, 142, s, kBig, fg, 1);
  c.text(120, 66, a.held() ? "HELD" : table ? "FROM TABLE" : "BLADE BEVEL", kSmall, dim, 1);

  if (r.onTable) {
    c.text(120, 172, "Zeroed", kText_, kVial, 1);
    c.text(120, 196, "Now move it to the blade", kSmall, kDim, 1);
  } else if (good) {
    c.text(120, 172, "On target", kText_, kInk, 1);
  } else if (a.settings.targetOn) {
    float d = a.settings.target - r.showBevel;
    snprintf(s, sizeof s, "%s %.1f\xB0", d > 0 ? "Tilt" : "Back", fabsf(d));
    c.text(120, 172, s, kText_, kVial, 1);
    float shown = a.settings.fromTable ? 90 - a.settings.target : a.settings.target;
    snprintf(s, sizeof s, "Target %.1f\xB0", shown);
    c.text(120, 196, s, kSmall, kDim, 1);
  } else {
    snprintf(s, sizeof s, table ? "Bevel %.1f\xB0" : "%.1f\xB0 from table", table ? r.showBevel : r.showTable);
    c.text(120, 172, s, kText_, kDim, 1);
  }
  if (!a.zeroed() && !good) c.text(120, 196, "Not zeroed", kSmall, kWarn, 1);
  hints(c, a, "Next", "Zero", good ? kInk : kText);
}

static void drawLevel(Canvas& c, const App& a) {
  const Reading& r = a.reading();
  if (!a.imuOk) return notice(c, "Motion sensor not found", "Restart the tool. If it stays, check the board.");
  uint8_t unit = a.settings.slope;
  const char* tag = a.held() ? "HELD" : a.zeroed() ? "Zero set" : nullptr;
  if (r.flat) {
    // Show the tilt the way the picture is turned.
    float x, y, tx, ty;
    a.pictureTilt(&x, &y);
    a.pictureTilt(&tx, &ty, true);
    bool good = r.showTotal < 0.15f;
    const float cx = 120, cy = 74, R = 64;
    c.disc(cx, cy, R, good ? kVial : kPanel);
    float d = sqrtf(x * x + y * y), px = 0, py = 0;
    if (d > 0.001f) {
      float m = bubbleTravel(d) * (R - 18);
      px = x / d * m;
      py = y / d * m;                    // the bubble goes to the high side
    }
    c.arc(cx, cy, 23, 2, 0, 360, good ? kInk : kLine);
    c.disc(cx + px, cy - py, 17, good ? kInk : kVial);
    char s[48];
    c.text(66, 188, slopeText(tx, unit, unit == SLOPE_DEG || unit == SLOPE_PERCENT).c_str(), kMid, kText, 1);
    c.text(174, 188, slopeText(ty, unit, unit == SLOPE_DEG || unit == SLOPE_PERCENT).c_str(), kMid, kText, 1);
    const char* per = unit == SLOPE_IN_FT ? ", in/ft" : unit == SLOPE_MM_M ? ", mm/m" : "";
    snprintf(s, sizeof s, "across%s", per);
    c.text(66, 206, s, kSmall, kDim, 1);
    snprintf(s, sizeof s, "up-down%s", per);
    c.text(174, 206, s, kSmall, kDim, 1);
  } else {
    float e = r.edgeDeg, shown = r.showEdge;  // clockwise roll: the left side is high
    bool good = fabsf(shown) < 0.15f;
    c.capsule(42, 198, 56, 26, good ? kVial : kPanel);
    float m = bubbleTravel(e) * 74 * (e > 0 ? -1 : 1);
    c.capsule(120 + m - 10, 120 + m + 10, 56, 15, good ? kInk : kVial);
    for (int s = -1; s <= 1; s += 2) c.line(120 + s * 31, 32, 120 + s * 31, 80, 2, good ? kInk : kDim);
    std::string big = slopeText(fabsf(shown), unit, unit == SLOPE_DEG);
    c.text(unit == SLOPE_DEG ? 124 : 120, 168, big.c_str(), kBig, kText, 1);
    const char* side = good ? "Level" : e > 0 ? "Left side high" : "Right side high";
    c.text(120, 198, side, kText_, good ? kVial : kDim, 1);
    if (unit != SLOPE_DEG)
      c.text(228, 112, unit == SLOPE_PERCENT ? "%" : unit == SLOPE_IN_FT ? "in/ft" : "mm/m", kSmall, kDim, 2);
  }
  if (tag) c.text(120, 231, tag, kSmall, a.held() ? kWarn : kVial, 1);
  hints(c, a, "Next", "Zero");
}

static void drawDistance(Canvas& c, const App& a) {
  const Reading& r = a.reading();
  if (!a.tofOk) return notice(c, "Distance sensor not found", "Check SDA to IO1, SCL to IO2, 3V3 and GND.");
  char s[32];
  c.text(120, 34, a.held() ? "HELD" : "DISTANCE", kSmall, a.held() ? kWarn : kDim, 1);
  if (!r.distValid) {
    notice(c, "No target", "Aim at a flat, light surface within about 4 m.");
  } else if (r.mm - a.settings.bodyMm < 40) {
    notice(c, "Too close", "It cannot measure closer than 40 mm (1 5/8 in).");
  } else {
    if (a.settings.metric) {
      snprintf(s, sizeof s, "%.0f", r.mm);
      c.text(120, 128, s, kBig, kText, 1);
      c.text(120, 162, "mm", kText_, kDim, 1);
    } else {
      int w, e;
      inchFraction(r.mm, &w, &e);
      int den = 8;
      while (e && e % 2 == 0) { e /= 2; den /= 2; }
      snprintf(s, sizeof s, "%d", w);
      int ww = Canvas::width(s, kBig);
      if (e) {
        char n[12], d[12];
        snprintf(n, sizeof n, "%d", e);
        snprintf(d, sizeof d, "%d", den);
        int x = 120 - (ww + 40) / 2;
        c.text(x, 128, s, kBig, kText);
        c.text(x + ww + 24, 88, n, kMid, kText, 1);
        c.line(x + ww + 12, 94, x + ww + 36, 94, 3, kDim);
        c.text(x + ww + 24, 130, d, kMid, kText, 1);
      } else {
        c.text(120, 128, s, kBig, kText, 1);
      }
      snprintf(s, sizeof s, "inches  (%.0f mm)", r.mm);
      c.text(120, 162, s, kText_, kDim, 1);
    }
    c.text(120, 192, a.settings.metric ? "\xB1 25 mm" : "\xB1 1 in", kSmall, kDim, 1);
  }
  hints(c, a, "Next", a.held() ? "Go" : "Hold");
}

static void drawPhone(Canvas& c, const App& a) {
  bool two = a.phonePageTwo();
  const std::string& ip = a.net.address();
  std::string q = two ? "http://" + ip : "WIFI:T:WPA;S:" + a.net.ssid + ";P:" + a.net.pass + ";;";
  c.text(120, 24, two ? "Open the app" : "Join its Wi-Fi", kSmall, kText, 1);
  static std::string made;  // working out the code is slow, so keep the last one
  static qrcodegen::QrCode qr = qrcodegen::QrCode::encodeText("", qrcodegen::QrCode::Ecc::LOW);
  if (q != made) {
    qr = qrcodegen::QrCode::encodeText(q.c_str(), qrcodegen::QrCode::Ecc::LOW);
    made = q;
  }
  int n = qr.getSize(), k = 132 / (n + 4), side = k * (n + 4), x0 = 120 - side / 2, y0 = 34;
  c.rect(x0, y0, side, side, 0xFFFF);
  for (int y = 0; y < n; y++)
    for (int x = 0; x < n; x++)
      if (qr.getModule(x, y)) c.rect(x0 + (x + 2) * k, y0 + (y + 2) * k, k, k, 0);
  if (two) {
    c.text(120, y0 + side + 20, a.net.useOwn() ? a.net.ssid.c_str() : "On your shop Wi-Fi", kSmall, kDim, 1);
    c.text(120, y0 + side + 42, ip.c_str(), kText_, kVial, 1);
  } else {
    c.text(120, y0 + side + 20, a.net.ssid.c_str(), kSmall, kDim, 1);
    c.text(120, y0 + side + 42, a.net.pass.c_str(), kText_, kVial, 1);
  }
  hints(c, a, "Next", two ? "Wi-Fi" : "App");
}

static void drawCal(Canvas& c, const App& a) {
  char s[48];
  static const char* names[] = {"", "Flat level setup", "Sensor setup", "Distance setup", "Side setup", "Button labels"};
  const char* name = names[a.calKind()];
  if (a.calSteps() > 1) snprintf(s, sizeof s, "%s  %d of %d", name, a.calStep() + 1, a.calSteps());
  else snprintf(s, sizeof s, "%s", name);
  c.text(120, 50, s, kSmall, kDim, 1);
  c.wrap(120, 90, 206, 30, a.calPrompt().c_str(), kText_, kText);
  if (a.calKind() == CAL_SIX && a.calStep() < 4) {
    // Mark the edge that has to point up.
    int e = a.calStep();
    c.rect(e == 0 ? 232 : 0, e == 3 ? 232 : 0, e < 2 ? 8 : 240, e < 2 ? 240 : 8, kVial);
  }
  if (a.calBusy()) {
    c.capsule(40, 200, 184, 5, kPanel);
    c.capsule(40, 40 + 160 * a.calProgress(), 184, 5, kVial);
    c.text(120, 214, "Hold still", kSmall, kVial, 1);
  } else if (a.calKind() == CAL_BUTTONS) {
    // Point at the buttons: they are to the right of the picture.
    for (int y : {28, 212}) c.disc(226, y, y == 28 ? 10 : 6, y == 28 ? kVial : kLine);
  } else {
    hints(c, a, a.calCanSkip() ? "Skip" : "Cancel", a.calKind() == CAL_SIDES && !a.calCanSkip() ? nullptr : "Ready");
  }
}

void drawScreen(Canvas& c, const App& a) {
  c.clear(kBg);
  if (a.calKind() != CAL_NONE) {
    drawCal(c, a);
  } else {
    switch (a.mode()) {
      case MODE_ANGLE: drawAngle(c, a); break;
      case MODE_LEVEL: drawLevel(c, a); break;
      case MODE_DISTANCE: drawDistance(c, a); break;
      default: drawPhone(c, a);
    }
  }
  if (*a.message()) {
    int lines = Canvas::width(a.message(), kText_) > 220 ? 2 : 1;
    int h = 24 + lines * 26;
    c.rect(0, 240 - h, 240, h, kText);
    c.wrap(120, 240 - h + 30, 220, 26, a.message(), kText_, kInk);
  }
}

}  // namespace lh
