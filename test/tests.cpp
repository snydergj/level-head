#include <cstdio>
#include <functional>
#include <random>
#include "lh_app.h"
using namespace lh;

static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #c); } } while (0)
#define NEAR(a, b, tol) do { checks++; float _a = (a), _b = (b); if (!(fabsf(_a - _b) <= (tol))) { fails++; printf("FAIL %s:%d  %s = %.3f, expected %.3f\n", __FILE__, __LINE__, #a, _a, _b); } } while (0)

// Turns true "up" into what an imperfect, rotated chip would report.
struct Rig {
  App app;
  uint32_t t = 0;
  float pad[2] = {30000, 32000};
  Rig() { app.settings.touch = false; app.settings.screwSide = 0; }
  Vec3 up = Vec3(0, 1, 0);
  float dist = 500, noise = 0;
  bool distOk = true, imu = true;
  std::function<Vec3(Vec3)> chip = [](Vec3 v) { return v; };
  std::mt19937 rng{7};
  std::normal_distribution<float> n{0, 1};
  void run(uint32_t ms) {
    for (uint32_t e = t + ms; t < e;) {
      t += 4;
      if (imu && t % 8 == 0) app.onAccel(chip(up) + Vec3(n(rng), n(rng), n(rng)) * noise, t);
      if (t % 52 == 0) app.onDistance(dist, distOk, t);
      if (app.settings.touch && t % 12 == 0)
        for (int i = 0; i < 2; i++) app.onTouch((Button)i, pad[i] * (1 + 0.004f * n(rng)), t);
      app.tick(t);
    }
  }
  void press(Button b, uint32_t ms = 100) { app.onButton(b, true, t); run(ms); app.onButton(b, false, t); run(60); }
  void roll(float deg) { up = Vec3(-sinf(deg / kDeg), cosf(deg / kDeg), 0); run(1500); }
  std::string post(const char* p, const char* b, int want = 200) { auto r = app.handleApi("POST", p, b); CHECK(r.status == want); return r.body; }
};

static void math() {
  NEAR(rollDeg({0, 1, 0}), 0, 0.01);
  NEAR(rollDeg({-1, 0, 0}), 90, 0.01);
  NEAR(foldedAngle(135), 45, 0.01);
  NEAR(foldedAngle(-30), 30, 0.01);
  NEAR(foldedAngle(359), 1, 0.01);
  int w, e;
  inchFraction(25.4f * 23.625f, &w, &e); CHECK(w == 23 && e == 5);
  inchFraction(25.4f * 11.99f, &w, &e); CHECK(w == 12 && e == 0);
  CHECK(slopeText(-0.01f, SLOPE_DEG, true) == "0.0\xB0");
  CHECK(slopeText(-0.01f, SLOPE_IN_FT, true) == "0.00 in/ft");
  CHECK(slopeText(-1.5f, SLOPE_DEG, true) == "-1.5\xB0");
  CHECK(slopeText(45, SLOPE_PERCENT, true) == "100.0%");
  CHECK(slopeText(1.193489f, SLOPE_IN_FT, false) == "0.25");
}

static void bladeAngle() {
  Rig r;
  r.noise = 0.0006f;
  r.roll(3);  // the saw itself is on a sloping floor
  r.press(BTN_B);
  r.run(1500);
  CHECK(r.app.zeroed());
  NEAR(r.app.reading().fromTable, 0, 0.1);
  CHECK(r.app.reading().onTable);
  for (float bevel : {0.f, 22.5f, 30.f, 45.f}) {
    r.roll(3 + 90 - bevel);
    NEAR(r.app.reading().bevel, bevel, 0.1);
    r.roll(3 - 90 + bevel);  // other side of the blade
    NEAR(r.app.reading().bevel, bevel, 0.1);
  }
  r.post("/api/settings", "{\"target\":45,\"targetOn\":true}");
  r.run(20);
  CHECK(r.app.onTarget());
  r.roll(3 + 90 - 44);
  CHECK(!r.app.onTarget());
  // Leaning back a few degrees must barely matter
  float a = 48 / kDeg, lean = 5 / kDeg;
  r.up = Vec3(-sinf(a) * cosf(lean), cosf(a) * cosf(lean), sinf(lean));
  r.run(1500);
  NEAR(r.app.reading().bevel, 45, 0.1);
  r.up = Vec3(0, 0, 1);
  r.run(1500);
  CHECK(!r.app.reading().upright);
  r.press(BTN_B);
  r.run(100);
  CHECK(std::string(r.app.message()) == "Stand it upright first");
  CHECK(r.app.zeroed());
}

static void zeroWaitsForStill() {
  Rig r;
  r.run(1000);
  r.press(BTN_B);
  for (int i = 0; i < 20; i++) { r.up = Vec3(i % 2 ? .2f : -.2f, 1, 0).unit(); r.run(50); }
  CHECK(!r.app.zeroed());
  r.roll(10);
  CHECK(r.app.zeroed());
  NEAR(r.app.reading().fromTable, 0, 0.1);
  r.press(BTN_B, 900);
  CHECK(!r.app.zeroed());
}

static Vec3 tiltBy(float x, float y) { return Vec3(tanf(x / kDeg), tanf(y / kDeg), 1).unit(); }

static void sixFace() {
  Rig r;
  // Chip mounted a quarter turn round, with offsets and gain errors.
  r.chip = [](Vec3 v) { return Vec3(v.y * 1.02f + 0.03f, -v.x * 0.99f - 0.04f, v.z * 1.01f + 0.05f); };
  r.run(500);
  r.post("/api/command", "{\"command\":\"calibrate\",\"kind\":\"six\"}");
  // Each pose is deliberately a couple of degrees off
  Vec3 poses[6] = {{1, .03f, .02f}, {-1, .02f, -.03f}, {.03f, 1, 0}, {-.02f, -1, .03f}, {.03f, .02f, 1}, {.02f, -.03f, -1}};
  for (Vec3 p : poses) {
    CHECK(r.app.calKind() == CAL_SIX);
    r.up = p.unit();
    r.run(1000);
    r.press(BTN_B);
    r.run(2500);
  }
  CHECK(r.app.calKind() == CAL_NONE);
  CHECK(r.app.cal.sixDone && r.app.calDirty);
  r.app.setMode(MODE_LEVEL);
  r.up = tiltBy(1, -2);
  r.run(2000);
  NEAR(r.app.reading().tilt.x, 1, 0.07);
  NEAR(r.app.reading().tilt.y, -2, 0.07);
  r.roll(30);
  NEAR(rollDeg(r.app.cal.accel.apply(r.chip(r.up))), 30, 0.07);
}

static void sixFaceRejectsWrongPose() {
  Rig r;
  r.run(500);
  AccelCal before = r.app.cal.accel;
  r.app.startCal(CAL_SIX);
  Vec3 poses[6] = {{-1, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};  // left and right swapped
  for (Vec3 p : poses) { r.up = p; r.run(1000); r.press(BTN_B); r.run(2500); }
  CHECK(!r.app.cal.sixDone);
  CHECK(r.app.cal.accel.sign[0] == before.sign[0]);
}

static void flipFlat() {
  Rig r;
  r.app.setMode(MODE_LEVEL);
  // Bench slopes 1 degree to the device's right, tool body is off by (0.8, -0.5)
  r.up = tiltBy(0.8f + 1, -0.5f);
  r.run(1500);
  r.app.startCal(CAL_FLIP);
  CHECK(r.app.calKind() == CAL_FLIP);
  r.press(BTN_B); r.run(2500);
  CHECK(r.app.calStep() == 1);
  r.up = tiltBy(0.8f - 1, -0.5f);
  r.run(1500);
  r.press(BTN_B); r.run(2500);
  CHECK(r.app.cal.flatDone);
  r.run(1000);
  NEAR(r.app.reading().tilt.x, -1, 0.05);
  NEAR(r.app.reading().tilt.y, 0, 0.05);
}

static void flipEdge() {
  Rig r;
  r.app.setMode(MODE_LEVEL);
  r.roll(90 + 0.6f + 2);
  r.app.startCal(CAL_FLIP);
  r.app.calNext(); r.run(2500);
  r.roll(90 + 0.6f - 2);
  r.app.calNext(); r.run(2500);
  CHECK(r.app.cal.edgeDone == 2);
  NEAR(r.app.reading().edgeDeg, -2, 0.05);
}

static void calNeedsStill() {
  Rig r;
  r.app.setMode(MODE_LEVEL);
  r.run(500);
  r.app.startCal(CAL_FLIP);
  r.app.calNext();
  for (int i = 0; i < 90; i++) { r.up = Vec3(i % 2 ? .2f : -.2f, 1, 0).unit(); r.run(100); }
  CHECK(!r.app.calBusy());
  CHECK(r.app.calStep() == 0);
  r.press(BTN_A);
  CHECK(r.app.calKind() == CAL_NONE);
  CHECK(r.app.mode() == MODE_LEVEL);  // A cancelled, it did not also change mode
}

static void distance() {
  Rig r;
  r.app.setMode(MODE_DISTANCE);
  r.dist = 320;
  r.run(2000);
  NEAR(r.app.reading().mm, 320, 1);
  r.press(BTN_B, 900);
  CHECK(r.app.calKind() == CAL_DIST);
  r.press(BTN_B); r.run(3500);
  CHECK(r.app.cal.distDone);
  NEAR(r.app.reading().mm, 304.8f, 1);
  r.post("/api/settings", "{\"bodyMm\":60}");
  r.run(100);
  NEAR(r.app.reading().mm, 364.8f, 1);
  r.press(BTN_B);
  CHECK(r.app.held());
  r.dist = 900; r.run(1500);
  NEAR(r.app.reading().mm, 364.8f, 1);
  r.press(BTN_B);
  NEAR(r.app.reading().mm, 944.8f, 1);
  r.distOk = false; r.run(1000);
  CHECK(!r.app.reading().distValid);
  r.press(BTN_A, 900);
  CHECK(r.app.records().empty());
}

static void buttons() {
  Rig r;
  r.run(500);
  // Contact bounce counts as one press
  for (int i = 0; i < 6; i++) { r.app.onButton(BTN_A, i % 2 == 0, r.t); r.run(4); }
  r.app.onButton(BTN_A, true, r.t); r.run(100);
  r.app.onButton(BTN_A, false, r.t); r.run(100);
  CHECK(r.app.mode() == MODE_LEVEL);
  r.press(BTN_A, 900);
  r.run(1500);
  CHECK(r.app.mode() == MODE_LEVEL);
  CHECK(r.app.records().size() == 1);
  // A dimmed screen: first press only wakes it
  r.run(181000);
  CHECK(r.app.dimmed());
  r.press(BTN_A);
  CHECK(!r.app.dimmed());
  CHECK(r.app.mode() == MODE_LEVEL);
}

static void history() {
  Rig r;
  r.run(1000);
  for (int i = 0; i < 205; i++) { r.app.requestSave(); r.run(1100); }
  CHECK(r.app.records().size() == App::kMaxRecords);
  CHECK(r.app.records().front().id == 6);
  CHECK(r.app.records().back().time == 0);
  r.post("/api/clock", "{\"time\":1798556400}");
  uint32_t tm = r.app.records().back().time;
  CHECK(tm > 1798556400u - 700 && tm <= 1798556400u);
  // 31 bytes fit; the accented letter that would be cut in half is dropped
  r.post("/api/history", "{\"id\":205,\"label\":\"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\xC3\xA9\"}");
  CHECK(std::string(r.app.records().back().label) == std::string(30, 'a'));
  r.post("/api/history", "{\"id\":6,\"delete\":true}");
  r.post("/api/history", "{\"id\":6,\"delete\":true}", 404);
  App b;
  CHECK(b.unpackHistory(r.app.packHistory()));
  CHECK(b.records().size() == 199);
  CHECK(!b.unpackHistory("LHR1junk!"));
  CHECK(!b.unpackHistory(""));
  // Records from an earlier power-up must not be given this session's clock
  Rig c;
  c.run(1000); c.app.requestSave(); c.run(1100);
  App d; d.unpackHistory(c.app.packHistory()); d.setClock(1798556400u);
  CHECK(d.records()[0].time == 0);
}

static void api() {
  Rig r;
  r.run(500);
  r.post("/api/settings", "{\"tolerance\":99}", 400);
  r.post("/api/settings", "{\"metric\":\"yes\"}", 400);
  r.post("/api/settings", "{\"metric\":true,\"target\":-1}", 400);
  CHECK(!r.app.settings.metric);  // a bad request changes nothing
  r.post("/api/settings", "not json", 400);
  r.post("/api/settings", "[]", 400);
  r.post("/api/command", "{\"command\":\"explode\"}", 400);
  r.post("/api/command", "{\"command\":\"mode\",\"mode\":\"distance\"}");
  CHECK(r.app.mode() == MODE_DISTANCE);
  r.app.startCal(CAL_DIST);
  r.post("/api/command", "{\"command\":\"mode\",\"mode\":\"level\"}", 409);
  CHECK(r.app.handleApi("GET", "/api/nope", "").status == 404);
  CHECK(r.app.handleApi("DELETE", "/api/state", "").status == 405);
  App s;
  CHECK(s.applySettings(r.app.settingsJson()));
  CHECK(r.app.handleApi("GET", "/api/state", "").body.find("pass") == std::string::npos);
}

static void sensorLoss() {
  Rig r;
  r.run(500);
  CHECK(r.app.imuOk);
  r.imu = false;
  r.run(1500);
  CHECK(!r.app.imuOk);
  r.app.startCal(CAL_SIX);
  CHECK(r.app.calKind() == CAL_NONE);
}

static void rotation() {
  Rig r;
  r.roll(0); CHECK(r.app.screenRotation() == 0);
  r.roll(50); CHECK(r.app.screenRotation() == 0);
  r.roll(80); CHECK(r.app.screenRotation() == 1);
  r.roll(45); CHECK(r.app.screenRotation() == 1);
  r.roll(-90); CHECK(r.app.screenRotation() == 3);
}

static void touch() {
  Rig r;
  r.app.settings.touch = true;
  const float A = r.pad[0], B = r.pad[1];
  auto tap = [&](int i, uint32_t ms) { float o = r.pad[i]; r.pad[i] = o * 1.6f; r.run(ms); r.pad[i] = o; r.run(200); };
  r.run(1000);
  tap(0, 150);
  CHECK(r.app.mode() == MODE_LEVEL);
  tap(1, 150);
  r.run(1500);
  CHECK(r.app.zeroed());
  r.pad[0] = A * 1.6f; r.run(1000);
  CHECK(r.app.records().empty());  // a long touch acts on release
  CHECK(std::string(r.app.message()) == "Let go to save");
  r.pad[0] = A; r.run(1500);
  CHECK(r.app.records().size() == 1);
  CHECK(r.app.mode() == MODE_LEVEL);
  // One screw resting on the saw table: nothing happens, then or when lifted
  r.pad[0] = A * 2.5f; r.run(8000);
  CHECK(r.app.mode() == MODE_LEVEL && r.app.records().size() == 1);
  r.pad[0] = A; r.run(2500);
  CHECK(r.app.mode() == MODE_LEVEL && r.app.records().size() == 1);
  tap(0, 150);
  CHECK(r.app.mode() == MODE_DISTANCE);  // and it works again afterwards
  // Both screws, one a moment before the other
  r.pad[1] = B * 2; r.run(60); r.pad[0] = A * 2; r.run(300); r.pad[1] = B; r.run(100); r.pad[0] = A; r.run(500);
  CHECK(r.app.mode() == MODE_DISTANCE && !r.app.held());
  // Contact that comes with a knock, as when the magnets snap on
  r.up = Vec3(0.5f, 0.8f, 0); r.run(24);
  tap(0, 200);
  CHECK(r.app.mode() == MODE_DISTANCE);
  // Slow drift of 60% over 5 minutes must not press anything
  r.run(1500);
  for (int i = 0; i < 300; i++) { r.pad[0] = A * (1 + 0.002f * i); r.run(1000); }
  CHECK(r.app.mode() == MODE_DISTANCE && r.app.records().size() == 1);
}

static void halfTurn() {
  // The same real tilt must read the same after the edges are renamed
  Rig a, b;
  a.app.cal.edge[1] = 0.7f; a.app.cal.edgeDone = 2; a.app.cal.flat = tiltBy(0.8f, -0.5f);
  b.app.cal = a.app.cal;
  turnHalf(b.app.cal);
  CHECK(b.app.cal.edgeDone == 8);
  a.roll(92); b.roll(92);
  NEAR(a.app.reading().edgeDeg, b.app.reading().edgeDeg, 0.01);
  CHECK(b.app.screenRotation() == 3 && a.app.screenRotation() == 1);
  a.up = b.up = tiltBy(2, 1); a.run(1500); b.run(1500);
  // Both pictures are upright, so both show the bubble in the same real direction
  // (a is a quarter turn one way, b the other, and b's screen is mounted half round)
  float ax, ay, bx, by;
  a.app.pictureTilt(&ax, &ay); b.app.pictureTilt(&bx, &by);
  NEAR(ax, bx, 0.02); NEAR(ay, by, 0.02);
  // Rolled a quarter turn clockwise, the device's top edge points to the picture's right
  NEAR(ax, 1 + 0.5f, 0.03);
  Calibration c = a.app.cal; turnHalf(c); turnHalf(c);
  NEAR(c.edge[1], 0.7f, 0); CHECK(c.accel.sign[0] == a.app.cal.accel.sign[0]);
}

// Gabe's photos: zeroed on the bottom side, the other sides read 1.3, 3.2 and 4.2 off.
// A sensor offset alone explains that, so side setup should remove it.
static Vec3 photoChip(Vec3 v) { return Vec3(v.x + 1.6f / kDeg, v.y + 2.75f / kDeg, v.z); }

static void photos() {
  Rig r;
  r.chip = photoChip;
  r.roll(0); r.app.setMode(MODE_ANGLE); r.press(BTN_B); r.run(2000);
  r.roll(90); r.run(3000); NEAR(r.app.reading().bevel, 1.3f, 0.4);
  r.roll(180); r.run(3000); NEAR(r.app.reading().fromTable, 3.2f, 0.3);
  r.roll(270); r.run(3000); NEAR(r.app.reading().bevel, 4.2f, 0.4);
}

static void sides() {
  Rig r;
  r.chip = photoChip;
  r.noise = 0.0015f;
  const float crooked[4] = {0.4f, -0.3f, 0.6f, 0.1f}, slope = 0.8f;
  auto stand = [&](int q, float s) { r.up = Vec3(0, 0, 1); r.run(300); r.roll(q * 90 + s + crooked[q]); r.run(3000); };
  stand(2, slope);  // may start on any side
  r.app.startCal(CAL_SIDES);
  r.run(3000);
  CHECK(r.app.calStep() == 1);
  r.run(4000);
  CHECK(r.app.calStep() == 1);  // the same side does not count twice
  for (int q : {3, 0, 1}) stand(q, slope);
  CHECK(r.app.calStep() == 4 && r.app.calCanSkip());
  r.press(BTN_B);
  stand(1, -slope);  // faces away, so the counter's slope reads the other way
  r.run(5000);
  CHECK(r.app.calKind() == CAL_NONE);
  CHECK(r.app.cal.edgeDone & Calibration::kAllSides);
  r.app.setMode(MODE_LEVEL);
  for (int q = 0; q < 4; q++) { stand(q, slope); NEAR(r.app.reading().edgeDeg, slope, 0.1); }
  r.app.setMode(MODE_ANGLE);
  stand(0, slope); r.press(BTN_B); r.run(2000);
  stand(1, slope); NEAR(r.app.reading().bevel, 0.7f, 0.15);  // only the crooked print is left
  r.roll(45 + slope + crooked[0]); r.run(3000); NEAR(r.app.reading().bevel, 45, 0.1);
  // Skipping the last step treats the counter as level
  r.app.startCal(CAL_SIDES);
  for (int q = 0; q < 4; q++) stand(q, slope);
  r.press(BTN_A);
  CHECK(r.app.calKind() == CAL_NONE);
  r.app.setMode(MODE_LEVEL);
  stand(2, slope); NEAR(r.app.reading().edgeDeg, 0, 0.1);
  // Cancelling changes nothing
  float before = r.app.cal.edge[1];
  r.app.startCal(CAL_SIDES); r.run(3000); r.press(BTN_A);
  CHECK(r.app.calKind() == CAL_NONE && r.app.cal.edge[1] == before);
}

static void separateZeros() {
  Rig r;
  r.app.setMode(MODE_ANGLE); r.roll(2); r.press(BTN_B); r.run(1500);
  CHECK(r.app.zeroed());
  r.app.setMode(MODE_LEVEL); r.run(1500);
  CHECK(!r.app.zeroed()); NEAR(r.app.reading().edgeDeg, 2, 0.05);
  r.press(BTN_B); r.run(1500);
  CHECK(r.app.zeroed()); NEAR(r.app.reading().edgeDeg, 0, 0.05);
  r.up = tiltBy(1, -2); r.run(4000);
  CHECK(!r.app.zeroed()); NEAR(r.app.reading().tilt.x, 1, 0.05);
  r.press(BTN_B); r.run(1500);
  CHECK(r.app.zeroed()); NEAR(r.app.reading().tilt.total, 0, 0.05);
  for (int i = 0; i < 4; i++) r.press(BTN_A);  // round all the screens and back
  CHECK(r.app.mode() == MODE_LEVEL && r.app.zeroed()); NEAR(r.app.reading().tilt.total, 0, 0.05);
  r.roll(2); r.run(3000); CHECK(r.app.zeroed()); NEAR(r.app.reading().edgeDeg, 0, 0.05);
  r.press(BTN_B, 900); r.run(500);  // clears this one only
  CHECK(!r.app.zeroed()); NEAR(r.app.reading().edgeDeg, 2, 0.05);
  r.app.setMode(MODE_ANGLE); r.run(100);
  CHECK(r.app.zeroed()); NEAR(r.app.reading().fromTable, 0, 0.05);
}

static void smoothing() {
  // Shaky hand: 0.5 degree tremor at 8 Hz plus sensor noise
  Rig r;
  r.noise = 0.003f;
  r.app.setMode(MODE_LEVEL); r.roll(1); r.run(4000);
  float lo = 99, hi = -99, last = r.app.reading().showEdge;
  int changes = 0;
  for (int i = 0; i < 500; i++) {
    float a = (1 + 0.5f * sinf(i * 0.4f)) / kDeg;
    r.up = Vec3(-sinf(a), cosf(a), 0); r.run(8);
    float v = r.app.reading().edgeDeg;
    lo = fminf(lo, v); hi = fmaxf(hi, v);
    if (r.app.reading().showEdge != last) changes++, last = r.app.reading().showEdge;
  }
  printf("shake of 1.0 deg shows as %.2f deg, number changed %d times in 4 s\n", hi - lo, changes);
  CHECK(hi - lo < 0.2f); CHECK(changes <= 4);
  // and a real move still gets there
  float a = 31 / kDeg;
  r.up = Vec3(-sinf(a), cosf(a), 0); r.app.setMode(MODE_ANGLE); r.run(1000);
  printf("1 s after a 30 deg move it reads within %.2f deg\n", fabsf(r.app.reading().fromTable - 31));
  NEAR(r.app.reading().fromTable, 31, 1);
  r.run(2000); NEAR(r.app.reading().fromTable, 31, 0.1);
}

static void buttonLabels() {
  Rig r;
  r.app.settings.screwSide = -1;
  r.roll(90); r.run(500);  // buttons right of the screen is a quarter turn in this device
  CHECK(r.app.calKind() == CAL_BUTTONS);
  r.press(BTN_B);  // the upper one turns out to be B
  CHECK(r.app.settings.screwSide == 1 && !r.app.settings.aUpper && r.app.settingsDirty);
  int side;
  // corner of B, the upper one: goes round clockwise with the tool
  const int want[4] = {0, 1, 2, 3};
  for (int k = 0; k < 4; k++) {
    r.roll(90 + k * 90);
    CHECK(r.app.buttonCorner(BTN_B, &side) == want[k]); CHECK(side == k);
    CHECK(r.app.buttonCorner(BTN_A, &side) == (want[k] + 1) % 4);
  }
  // Not answered: gives up after a minute and does not ask again
  Rig s; s.app.settings.screwSide = -1; s.run(62000);
  CHECK(s.app.calKind() == CAL_NONE && s.app.settings.screwSide == -1);
  s.run(2000); CHECK(s.app.calKind() == CAL_NONE);
}

static void firstStart() {
  Rig r;
  r.app.start();
  r.run(500);
  CHECK(r.app.mode() == MODE_PHONE && !r.app.phonePageTwo());
  r.app.phoneJoined();
  CHECK(r.app.phonePageTwo());
  r.post("/api/clock", "{\"time\":1798556400}");
  CHECK(r.app.settingsDirty);
  App next;
  CHECK(next.applySettings(r.app.settingsJson()));
  next.start();
  CHECK(next.mode() == MODE_ANGLE);
}

static void phoneAddress() {
  NetInfo n;
  n.apIp = "192.168.4.1";
  CHECK(n.address() == "192.168.4.1");
  n.staIp = "10.0.0.7";
  CHECK(n.address() == "10.0.0.7");
  n.phones = 1;  // joined to the tool's own Wi-Fi: the shop address would hang
  CHECK(n.address() == "192.168.4.1");
  n.phones = 0;
  CHECK(n.address() == "10.0.0.7");
}

int main() {
  firstStart(); phoneAddress(); photos(); sides(); separateZeros(); smoothing(); buttonLabels();
  touch(); halfTurn();
  math(); bladeAngle(); zeroWaitsForStill(); sixFace(); sixFaceRejectsWrongPose(); flipFlat(); flipEdge();
  calNeedsStill(); distance(); buttons(); history(); api(); sensorLoss(); rotation();
  printf("%d checks, %d failed\n", checks, fails);
  return fails != 0;
}
