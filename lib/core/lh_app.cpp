#include "lh_app.h"
#include <ArduinoJson.h>
#include <stdio.h>
#include <string.h>

namespace lh {

static constexpr uint32_t kStillMs = 900, kPendingMs = 5000, kLongMs = 700, kDebounceMs = 25;
static constexpr uint32_t kTouchDebounceMs = 50, kTouchMaxMs = 3000, kJoltMs = 300;
static constexpr uint32_t kAccelSampleMs = 1200, kDistSampleMs = 2500, kSampleGiveUpMs = 8000;
static const char* kModes[] = {"angle", "level", "distance", "phone"};
static const char* kCals[] = {"none", "flip", "six", "distance", "sides", "buttons"};
static constexpr uint32_t kTurnMs = 6000, kAskMs = 60000;
static const char* kSlopes[] = {"deg", "percent", "in_ft", "mm_m"};

const char* modeName(Mode m) { return kModes[m]; }

std::string slopeText(float deg, uint8_t unit, bool withUnit) {
  char b[24];
  float t = tanf(deg / kDeg);
  if (unit != SLOPE_DEG && fabsf(deg) > 80) unit = SLOPE_DEG;  // tan() runs away
  switch (unit) {
    case SLOPE_PERCENT: snprintf(b, sizeof b, withUnit ? "%.1f%%" : "%.1f", t * 100); break;
    case SLOPE_IN_FT: snprintf(b, sizeof b, withUnit ? "%.2f in/ft" : "%.2f", t * 12); break;
    case SLOPE_MM_M: snprintf(b, sizeof b, withUnit ? "%.0f mm/m" : "%.0f", t * 1000); break;
    default: snprintf(b, sizeof b, withUnit ? "%.1f\xB0" : "%.1f", deg);
  }
  // "-0.0" looks like a fault
  if (b[0] == '-' && strspn(b + 1, "0.") == strcspn(b + 1, "%i m\xB0")) return b + 1;
  return b;
}

void turnHalf(Calibration& c) {
  for (int i = 0; i < 2; i++) c.accel.sign[i] = -c.accel.sign[i];
  c.flat.x = -c.flat.x;
  c.flat.y = -c.flat.y;
  for (int i = 0; i < 2; i++) {
    float t = c.edge[i];
    c.edge[i] = c.edge[i + 2];
    c.edge[i + 2] = t;
  }
  uint8_t e = c.edgeDone & 15;
  c.edgeDone = (c.edgeDone & ~15) | ((e << 2 | e >> 2) & 15);
}

// ---------- samples ----------

void App::onAccel(const Vec3& raw, uint32_t ms) {
  now_ = ms;
  float dt = haveUp_ ? (float)(ms - lastAccel_) : 0;
  lastAccel_ = ms;
  imuOk = true;
  Vec3 u = cal.accel.apply(raw);
  float g = u.len();
  if (!haveUp_) {
    up_ = fast_ = u;
    lag_ = Vec3(0, 0, 0);
    haveUp_ = true;
    movedAt_ = ms;
  }
  // For show: glide. The average miss tells a real move from shake and noise, because
  // shake averages out. Real moves speed the glide up, noise does not.
  static const float kSmooth[] = {0.4f, 1, 2};
  float gain = kSmooth[settings.smooth];
  lag_ = lag_ + ((u - up_) - lag_) * (1 - expf(-dt / 120));
  float glide = 800 * gain / (1 + lag_.len() / (0.012f * gain));
  if (glide < 70 * gain) glide = 70 * gain;
  up_ = up_ + (u - up_) * (1 - expf(-dt / glide));

  // For deciding: follow big moves quickly, average once it settles.
  float err = (u - fast_).len();
  float tau = err > 0.05f ? 18 : err > 0.015f ? 62 : 260;
  float k = 1 - expf(-dt / tau);
  fast_ = fast_ + (u - fast_) * k;
  if (err > 0.015f || g < 0.85f || g > 1.15f) movedAt_ = ms;
  if (err > 0.15f) {
    joltAt_ = ms;
    jolted_ = true;
  } else if (ms - joltAt_ > kJoltMs) {
    jolted_ = false;
  }
  bool was = still_;
  still_ = ms - movedAt_ >= kStillMs;
  if (was && !still_) wake();
  if (ms - movedAt_ < 300) {
    stillN_ = 0;
  } else {
    if (stillN_ == 0) stillSum_ = Vec3(0, 0, 0);
    if (stillN_ < 1000) stillSum_ = stillSum_ + u, stillN_++;
  }

  if (calKind_ == CAL_SIDES && !sampling_ && still_ && (calStep_ < 4 || (turning_ && ms - calAt_ > kTurnMs))) {
    int e;
    float t = edgeTilt(rollDeg(fast_), &e);
    if (fabsf(fast_.z) < 0.35f && fabsf(t) < 15 && (calStep_ == 4 || !(sidesSeen_ >> e & 1))) {
      sampling_ = true;
      sampleN_ = 0;
      sampleStart_ = ms;
      sampleSide_ = e;
    }
  }

  if (sampling_ && (calKind_ == CAL_SIX || calKind_ == CAL_FLIP || calKind_ == CAL_SIDES)) {
    if (!still_) {
      sampleN_ = 0;  // start the average again
      if (calKind_ == CAL_SIDES) sampling_ = false;  // it may come down on another side
    } else {
      if (sampleN_ == 0) {
        sumRaw_ = sumUp_ = Vec3(0, 0, 0);
        sampleStart_ = ms;
      }
      sumRaw_ = sumRaw_ + raw;
      sumUp_ = sumUp_ + u;
      sampleN_++;
      if (ms - sampleStart_ >= kAccelSampleMs) finishSample();
    }
  }
}

void App::onDistance(float mm, bool ok, uint32_t ms) {
  now_ = ms;
  tofOk = true;
  if (!ok) return;
  float m = med_.push(mm);
  if (!haveDist_ || fabsf(m - distFilt_) > 60) distFilt_ = m;
  else distFilt_ += (m - distFilt_) * 0.15f;
  haveDist_ = true;
  distAt_ = ms;
  if (sampling_ && calKind_ == CAL_DIST) {
    if (sampleN_ == 0) {
      sumDist_ = 0;
      minDist_ = maxDist_ = mm;
      sampleStart_ = ms;
    }
    sumDist_ += mm;
    if (mm < minDist_) minDist_ = mm;
    if (mm > maxDist_) maxDist_ = mm;
    sampleN_++;
    if (ms - sampleStart_ >= kDistSampleMs) finishSample();
  }
}

void App::compute() {
  Reading r;
  float roll = rollDeg(up_);
  Vec3 u = up_.unit();
  r.upright = haveUp_ && fabsf(u.z) < 0.5f;
  r.fromTable = foldedAngle(roll - zeroRoll_);
  r.bevel = 90 - r.fromTable;
  r.onTable = zeroed_ && r.fromTable < 5;
  r.flat = fabsf(u.z) > 0.7f;
  if (r.flat) {
    // Screen down also works: the calibrated normal is simply reversed.
    Vec3 n = flatZeroed_ ? flatZero_ : cal.flat;
    r.tilt = flatTilt(u, u.z > 0 ? n : n * -1);
  } else {
    int e;
    float t = edgeTilt(roll, &e);
    r.edgeDeg = t - cal.edge[e] - edgeZero_;
  }
  float step = settings.slope == SLOPE_DEG ? 0.1f : 0.05f;
  bool rest = still_ && now_ - movedAt_ > 2500;
  r.showTable = stTable_.update(r.fromTable, 0.1f, rest);
  r.showBevel = 90 - r.showTable;
  r.showX = stX_.update(r.tilt.x, step, rest);
  r.showY = stY_.update(r.tilt.y, step, rest);
  r.showTotal = stTotal_.update(r.tilt.total, step, rest);
  r.showEdge = stEdge_.update(r.edgeDeg, step, rest);
  r.distValid = haveDist_ && now_ - distAt_ < 700;
  r.mm = distFilt_ + cal.distOffset + settings.bodyMm;
  if (r.mm < 0) r.mm = 0;
  live_ = r;

  if (calKind_ == CAL_SIX) {
    rot_ = 0;  // "top edge" must mean the real top edge
  } else if (settings.autoRotate) {
    // Turn the picture only when well past the diagonal, and never while lying flat.
    if (haveUp_ && fabsf(u.z) < 0.8f && fabsf(wrap180(roll - rot_ * 90)) > 55) {
      int e;
      edgeTilt(roll, &e);
      rot_ = e;
    }
  } else {
    rot_ = 0;
  }
}

int App::buttonCorner(Button b, int* side) const {
  if (settings.screwSide < 0) {  // not told yet: along the bottom, A on the left
    *side = 1;
    return b == BTN_A ? 2 : 1;
  }
  *side = (rot_ - settings.screwSide) & 3;
  return (*side + ((b == BTN_A) == settings.aUpper ? 0 : 1)) & 3;
}

void App::pictureTilt(float* x, float* y, bool steady) const {
  const Reading& r = reading();
  *x = steady ? r.showX : r.tilt.x;
  *y = steady ? r.showY : r.tilt.y;
  for (int i = 0; i < rot_; i++) {
    float t = *x;
    *x = *y;
    *y = -t;
  }
}

// Jump straight to the average since the tool came to rest.
void App::settle() {
  if (stillN_ < 20) return;
  up_ = stillSum_ * (1.0f / stillN_);
  lag_ = Vec3(0, 0, 0);
  compute();
}

bool App::dimmed() const {
  return settings.dimAfterS && calKind_ == CAL_NONE && now_ - lastActive_ > settings.dimAfterS * 1000u;
}

// ---------- actions ----------

void App::say(const char* m, uint32_t forMs) {
  snprintf(msg_, sizeof msg_, "%s", m);
  msgUntil_ = now_ + forMs;
}
const char* App::message() const { return msg_[0] && (int32_t)(msgUntil_ - now_) > 0 ? msg_ : ""; }

void App::setMode(Mode m) {
  mode_ = m;
  held_ = false;
  pending_ = P_NONE;
  phonePage2_ = false;
  wake();
}
void App::requestZero() {
  held_ = false;
  pending_ = P_ZERO;
  pendingAt_ = now_;
  wake();
}
void App::clearZero() {
  if (mode_ != MODE_LEVEL) {
    zeroed_ = false;
    zeroRoll_ = 0;
  } else if (live_.flat) {
    flatZeroed_ = false;
  } else {
    edgeZeroed_ = false;
    edgeZero_ = 0;
  }
  held_ = false;
  say("Zero cleared");
}
void App::toggleHold() {
  if (!held_) {
    if (mode_ == MODE_PHONE) return;
    if (mode_ == MODE_DISTANCE && !live_.distValid) return say("Nothing to hold yet");
    if (mode_ == MODE_ANGLE && !live_.upright) return say("Stand it upright first");
    heldReading_ = live_;
  }
  held_ = !held_;
  wake();
}
void App::requestSave() {
  if (mode_ == MODE_PHONE) return;
  pending_ = P_SAVE;
  pendingAt_ = now_;
  wake();
}

void App::save() {
  const Reading& r = reading();
  Record rec;
  rec.id = nextId_++;
  rec.uptime = now_ / 1000;
  rec.time = clockBase_ ? clockBase_ + rec.uptime : 0;
  rec.mode = mode_;
  if (mode_ == MODE_ANGLE) {
    rec.a = r.bevel;
    rec.flags = zeroed_;
  } else if (mode_ == MODE_LEVEL) {
    rec.flags = (r.flat ? 1 : 0) | (zeroed() ? 2 : 0);
    rec.a = r.flat ? r.tilt.x : r.edgeDeg;
    rec.b = r.flat ? r.tilt.y : 0;
  } else {
    rec.a = r.mm;
  }
  if (recs_.size() >= kMaxRecords) recs_.erase(recs_.begin());
  recs_.push_back(rec);
  historyDirty = true;
  histRev_++;
  say("Saved");
}

void App::tick(uint32_t ms) {
  now_ = ms;
  if (haveUp_ && ms - lastAccel_ > 1000) {
    imuOk = haveUp_ = still_ = false;
  }
  for (int i = 0; i < 2; i++) {
    Btn& b = btn_[i];
    if (b.raw != b.down && ms - b.changed >= (settings.touch ? kTouchDebounceMs : kDebounceMs)) {
      b.down = b.raw;
      if (b.down) {
        b.since = ms;
        b.longDone = b.hinted = false;
      } else if (!b.longDone) {
        if (settings.touch && b.hinted) longPress((Button)i);
        else shortPress((Button)i);
      }
    }
    if (b.down && !b.longDone && ms - b.since >= kLongMs) {
      if (!settings.touch) {
        b.longDone = true;
        longPress((Button)i);
      } else if (!b.hinted) {
        // Act when the finger lifts. Steel left against a screw never gets that
        // far, because mute() cancels the press first.
        b.hinted = true;
        if (calKind_ == CAL_NONE)
          say(i == BTN_A ? "Let go to save" : mode_ <= MODE_LEVEL ? "Let go to clear zero" : "Let go to start setup", kTouchMaxMs);
      }
    }
  }
  compute();

  if (pending_ != P_NONE) {
    // Pressing a button nudges the tool, so wait until it has been still again.
    bool needsStill = !held_ && mode_ != MODE_DISTANCE;
    bool settled = still_ && ms - pendingAt_ >= kStillMs;
    const char* bad = nullptr;
    if (!held_ && mode_ == MODE_ANGLE && !live_.upright) bad = "Stand it upright first";
    if (!held_ && mode_ == MODE_DISTANCE && !live_.distValid) bad = "No distance reading";
    if (!imuOk && needsStill) bad = "Motion sensor not found";
    if (bad) {
      pending_ = P_NONE;
      say(bad);
    } else if (!needsStill || settled) {
      Pending p = pending_;
      pending_ = P_NONE;
      if (needsStill) settle();
      if (p == P_ZERO) {
        // Each screen keeps its own zero.
        if (mode_ != MODE_LEVEL) {
          zeroRoll_ = rollDeg(up_);
          zeroed_ = true;  // the screen itself says "Zeroed" while on the table
        } else if (live_.flat) {
          Vec3 n = up_.unit();
          flatZero_ = n.z > 0 ? n : n * -1;
          flatZeroed_ = true;
          say("Zeroed");
        } else {
          edgeZero_ += live_.edgeDeg;
          edgeZeroed_ = true;
          say("Zeroed");
        }
        stTable_ = stX_ = stY_ = stTotal_ = stEdge_ = Steady();
        compute();
      } else {
        save();
      }
    } else if (ms - pendingAt_ > kPendingMs) {
      pending_ = P_NONE;
      say("Keep it still, then try again");
    }
  }

  {
    const Reading& r = reading();
    float slack = settings.tolerance + (hit_ ? 0.05f : 1e-4f);  // no flicker at the limit
    hit_ = settings.targetOn && mode_ == MODE_ANGLE && imuOk && r.upright && !r.onTable &&
           fabsf(r.bevel - settings.target) <= slack;
  }

  // Ask once per power-on where the buttons are, so their labels can sit beside them.
  if (settings.screwSide < 0 && !askedButtons_ && mode_ != MODE_PHONE && calKind_ == CAL_NONE && imuOk) {
    askedButtons_ = true;
    startCal(CAL_BUTTONS);
  }
  if (calKind_ == CAL_BUTTONS && ms - calAt_ > kAskMs) {
    calKind_ = CAL_NONE;
    say("Skipped. It is in the app under Setup", 4000);
  }

  if (sampling_ && calKind_ != CAL_SIDES && sampleN_ == 0 && ms - sampleStart_ > kSampleGiveUpMs) {
    sampling_ = false;
    say(calKind_ == CAL_DIST ? "No distance reading" : "Keep it still, then try again");
  } else if (sampling_ && calKind_ == CAL_DIST && ms - sampleStart_ > kSampleGiveUpMs) {
    sampling_ = false;
    say("Lost the target. Try again");
  }
}

// ---------- buttons ----------

void App::onButton(Button b, bool down, uint32_t ms) {
  btn_[b].key = down;
  updateRaw(b, ms);
}

void App::updateRaw(Button b, uint32_t ms) {
  bool down = btn_[b].key || (settings.touch && pad_[b].down && !pad_[b].muted);
  if (btn_[b].raw != down) {
    btn_[b].raw = down;
    btn_[b].changed = ms;
  }
}

// Drop the press in progress and ignore this screw until nothing touches it.
void App::mute(Button b, uint32_t ms) {
  pad_[b].muted = true;
  if (btn_[b].hinted) msg_[0] = 0;
  btn_[b].longDone = true;
  updateRaw(b, ms);
}

void App::onTouch(Button b, uint32_t raw, uint32_t ms) {
  Pad& p = pad_[b];
  if (!raw) return;
  uint32_t dt = ms - p.last;
  p.last = ms;
  if (p.n < 16) {  // learn the untouched level at power-on
    p.base += (raw - p.base) / ++p.n;
    return;
  }
  p.rise = (raw / p.base - 1) * 100;
  float on = settings.touchLevel, off = on * 0.6f;
  bool was = p.down;
  p.down = p.rise > (was ? off : on);
  if (!p.down) {
    // Follow damp, dust and temperature. Drop quickly when metal is taken away.
    float tau = p.rise < 0 ? 300 : 5000;
    p.base += (raw - p.base) * (dt < tau ? dt / tau : 1);
    p.muted = false;
  } else {
    if (!was) {
      p.since = ms;
      if (jolted_) mute(b, ms);  // snapping onto steel, not a finger
    }
    Button o = b == BTN_A ? BTN_B : BTN_A;
    if (pad_[o].down && !(p.muted && pad_[o].muted)) {
      mute(b, ms);
      mute(o, ms);
    }
    if (ms - p.since > kTouchMaxMs) {
      mute(b, ms);
      p.base = raw;  // whatever is resting on it is the new normal
      p.down = false;
    }
  }
  updateRaw(b, ms);
}

void App::shortPress(Button b) {
  bool wasDim = dimmed();
  wake();
  if (wasDim) return;  // the first press only wakes the screen
  if (calKind_ == CAL_BUTTONS) {
    int e;
    float t = edgeTilt(rollDeg(fast_), &e);
    if (fabsf(fast_.z) > 0.6f || fabsf(t) > 30) return say("Stand it up, buttons on the right");
    settings.screwSide = e;
    settings.aUpper = b == BTN_A;
    settingsDirty = true;
    setRev_++;
    calKind_ = CAL_NONE;
    return say("Got it");
  }
  if (calKind_ != CAL_NONE) return b == BTN_B ? calNext() : calCanSkip() ? calSkip() : calCancel();
  if (b == BTN_A) return setMode((Mode)((mode_ + 1) % MODE_COUNT));
  switch (mode_) {
    case MODE_ANGLE:
    case MODE_LEVEL: return requestZero();
    case MODE_PHONE: phonePage2_ = !phonePage2_; return;
    default: return toggleHold();
  }
}

void App::longPress(Button b) {
  wake();
  if (calKind_ != CAL_NONE) return;
  if (b == BTN_A) return requestSave();
  switch (mode_) {
    case MODE_ANGLE:
    case MODE_LEVEL: return clearZero();
    case MODE_DISTANCE: return startCal(CAL_DIST);
    default: return startCal(CAL_SIDES);
  }
}

// ---------- calibration ----------

int App::calSteps() const {
  return calKind_ == CAL_SIX ? 6 : calKind_ == CAL_SIDES ? 5 : calKind_ == CAL_FLIP ? 2 : 1;
}

float App::calProgress() const {
  if (!sampling_ || sampleN_ == 0) return 0;
  float p = (float)(now_ - sampleStart_) / (calKind_ == CAL_DIST ? kDistSampleMs : kAccelSampleMs);
  return p > 1 ? 1 : p;
}

std::string App::calPrompt() const {
  static const char* six[] = {"Stand it with the RIGHT edge up", "Stand it with the LEFT edge up",
                              "Stand it with the TOP edge up",   "Stand it with the BOTTOM edge up",
                              "Lay it flat, screen UP",          "Lay it flat, screen DOWN"};
  if (calKind_ == CAL_SIX) return six[calStep_];
  if (calKind_ == CAL_BUTTONS) return "Stand it with the buttons on the RIGHT, then touch the UPPER one";
  if (calKind_ == CAL_SIDES) {
    if (calStep_ == 0) return "Stand it on one side, on a flat surface, and let go";
    if (calStep_ < 4) return "Give it a quarter turn clockwise and let go";
    return turning_ ? "Now turn the screen away from you. Look again in 10 seconds"
                    : "Last one: touch Ready, then turn the screen away from you";
  }
  if (calKind_ == CAL_FLIP)
    return calStep_ == 0 ? "Set it on a flat surface, the way you will use it"
                         : "Turn it end for end on the same spot";
  if (calKind_ == CAL_DIST) {
    char b[80];
    if (settings.metric) snprintf(b, sizeof b, "Set it %.0f mm from a flat wall", settings.knownMm);
    else snprintf(b, sizeof b, "Set it %.2f in from a flat wall", settings.knownMm / 25.4f);
    return b;
  }
  return "";
}

void App::startCal(CalKind k) {
  if (k == CAL_NONE) return calCancel();
  if (k == CAL_DIST ? !tofOk : !imuOk)
    return say(k == CAL_DIST ? "Distance sensor not found" : "Motion sensor not found");
  held_ = false;
  pending_ = P_NONE;
  msg_[0] = 0;
  calKind_ = k;
  calStep_ = 0;
  calAt_ = now_;
  sidesSeen_ = 0;
  turning_ = false;
  sampling_ = false;
  if (k == CAL_FLIP || k == CAL_SIDES) mode_ = MODE_LEVEL;
  if (k == CAL_DIST) mode_ = MODE_DISTANCE;
  wake();
}

void App::calCancel() {
  if (calKind_ != CAL_NONE) say("Calibration cancelled. Nothing changed");
  calKind_ = CAL_NONE;
  sampling_ = false;
}

void App::calNext() {
  if (calKind_ == CAL_NONE || calKind_ == CAL_BUTTONS || sampling_ || calAuto() || turning_) return;
  if (calKind_ == CAL_SIDES) {
    turning_ = true;
    calAt_ = now_;
    wake();
    return;
  }
  sampling_ = true;
  sampleN_ = 0;
  sampleStart_ = now_;
  movedAt_ = now_;
  still_ = false;
  msg_[0] = 0;
  wake();
}

void App::calSkip() {
  if (calCanSkip()) finishSides(false);
}

void App::finishSides(bool haveBack) {
  AccelCal a = cal.accel;
  float edge[4];
  if (!solveSides(six_, haveBack ? &six_[4] : nullptr, sampleSide_, &a, edge))
    return failCal("Sides did not match. Not changed");
  cal.accel = a;
  for (int q = 0; q < 4; q++) cal.edge[q] = edge[q];
  cal.edgeDone = 15 | Calibration::kAllSides;
  cal.flat = Vec3(0, 0, 1);  // was measured with the old sensor numbers
  cal.flatDone = false;
  calDirty = true;
  zeroed_ = edgeZeroed_ = flatZeroed_ = false;
  zeroRoll_ = edgeZero_ = 0;
  haveUp_ = false;
  calKind_ = CAL_NONE;
  say("All sides calibrated", 6000);
}

void App::failCal(const char* why) {
  calKind_ = CAL_NONE;
  say(why, 5000);
}

void App::finishSample() {
  sampling_ = false;
  wake();
  if (calKind_ == CAL_DIST) {
    float mean = sumDist_ / sampleN_, off = settings.knownMm - settings.bodyMm - mean;
    if (maxDist_ - minDist_ > 60) return failCal("Reading jumped around. Not changed");
    if (fabsf(off) > 80) return failCal("Too far off. Check the distance");
    cal.distOffset = off;
    cal.distDone = calDirty = true;
    calKind_ = CAL_NONE;
    return say("Distance calibrated");
  }
  float k = 1.0f / sampleN_;
  if (calKind_ == CAL_SIX) {
    six_[calStep_] = sumRaw_ * k;
    if (++calStep_ < 6) return;
    AccelCal a;
    calStep_ = 5;
    if (!solveSixFace(six_, &a)) return failCal("Positions did not match. Not changed");
    // Surface offsets were measured with the old numbers, so they no longer apply.
    cal.accel = a;
    cal.flat = Vec3(0, 0, 1);
    for (float& e : cal.edge) e = 0;
    cal.edgeDone = 0;
    cal.flatDone = false;
    cal.sixDone = calDirty = true;
    zeroed_ = edgeZeroed_ = flatZeroed_ = false;
    zeroRoll_ = edgeZero_ = 0;
    haveUp_ = false;
    calKind_ = CAL_NONE;
    return say("Sensor calibrated");
  }
  if (calKind_ == CAL_SIDES) {
    if (calStep_ == 4) {
      six_[4] = sumRaw_ * k;
      return finishSides(true);
    }
    six_[sampleSide_] = sumRaw_ * k;
    sidesSeen_ |= 1 << sampleSide_;
    calStep_++;
    return;
  }
  Vec3 u = (sumUp_ * k).unit();
  if (calStep_ == 0) {
    flip1_ = u;
    calStep_ = 1;
    return;
  }
  bool flat1 = fabsf(flip1_.z) > 0.7f, flat2 = fabsf(u.z) > 0.7f;
  if (flat1 != flat2) return failCal("Keep the same side down. Not changed");
  if (flat1) {
    if (flip1_.z * u.z < 0) return failCal("Keep the same side down. Not changed");
    Vec3 n = (flip1_ + u).unit();
    if (n.z < 0) n = n * -1;
    if (n.z < cosf(5 / kDeg)) return failCal("More than 5\xB0 off. Not changed");
    cal.flat = n;
    cal.flatDone = true;
    flatZeroed_ = false;
  } else {
    int e1, e2;
    float t1 = edgeTilt(rollDeg(flip1_), &e1), t2 = edgeTilt(rollDeg(u), &e2);
    if (e1 != e2) return failCal("Keep the same side down. Not changed");
    float off = (t1 + t2) / 2;
    if (fabsf(off) > 5) return failCal("More than 5\xB0 off. Not changed");
    cal.edge[e1] = off;
    cal.edgeDone |= 1 << e1;
    edgeZeroed_ = false;
    edgeZero_ = 0;
  }
  calDirty = true;
  calKind_ = CAL_NONE;
  say("Level calibrated");
}

// ---------- history ----------

void App::setClock(uint32_t t) {
  if (t < 1600000000u) return;
  clockBase_ = t - now_ / 1000;
  for (Record& r : recs_)
    if (!r.time && r.id >= firstIdThisBoot_) {
      r.time = clockBase_ + r.uptime;
      historyDirty = true;
      histRev_++;
    }
}

static const char kMagic[4] = {'L', 'H', 'R', '1'};

std::string App::packHistory() const {
  std::string s(kMagic, 4);
  s.append((const char*)&nextId_, 4);
  for (const Record& r : recs_) s.append((const char*)&r, sizeof r);
  return s;
}

bool App::unpackHistory(const std::string& s) {
  if (s.size() < 8 || memcmp(s.data(), kMagic, 4) || (s.size() - 8) % sizeof(Record)) return false;
  size_t n = (s.size() - 8) / sizeof(Record);
  if (n > kMaxRecords) return false;
  recs_.assign(n, Record());
  memcpy(&nextId_, s.data() + 4, 4);
  for (size_t i = 0; i < n; i++) {
    memcpy((void*)&recs_[i], s.data() + 8 + i * sizeof(Record), sizeof(Record));
    recs_[i].label[sizeof recs_[i].label - 1] = 0;
    if (recs_[i].mode >= MODE_PHONE) recs_[i].mode = MODE_ANGLE;
  }
  firstIdThisBoot_ = nextId_;
  return true;
}

// ---------- phone API ----------

static std::string dump(const JsonDocument& d) {
  std::string s;
  serializeJson(d, s);
  return s;
}
static float r2(float v) { return roundf(v * 100) / 100; }

std::string App::settingsJson() const {
  JsonDocument d;
  d["metric"] = settings.metric;
  d["slope"] = kSlopes[settings.slope];
  d["fromTable"] = settings.fromTable;
  d["tolerance"] = r2(settings.tolerance);
  d["target"] = r2(settings.target);
  d["targetOn"] = settings.targetOn;
  d["brightness"] = settings.brightness;
  d["autoRotate"] = settings.autoRotate;
  d["dimAfterS"] = settings.dimAfterS;
  d["narrowBeam"] = settings.narrowBeam;
  d["bodyMm"] = r2(settings.bodyMm);
  d["knownMm"] = r2(settings.knownMm);
  d["phoneSeen"] = settings.phoneSeen;
  d["flip"] = settings.flip;
  d["touch"] = settings.touch;
  d["smooth"] = settings.smooth;
  d["screwSide"] = settings.screwSide;
  d["aUpper"] = settings.aUpper;
  d["touchLevel"] = settings.touchLevel;
  return dump(d);
}

bool App::applySettings(const std::string& json) {
  JsonDocument d;
  if (deserializeJson(d, json) || !d.is<JsonObject>()) return false;
  Settings s = settings;
  bool ok = true;
  auto flag = [&](const char* k, bool& v) {
    if (d[k].isNull()) return;
    if (d[k].is<bool>()) v = d[k]; else ok = false;
  };
  auto num = [&](const char* k, float lo, float hi, auto& v) {
    if (d[k].isNull()) return;
    float f = d[k] | NAN;
    if (f >= lo && f <= hi) v = f; else ok = false;
  };
  flag("metric", s.metric);
  flag("fromTable", s.fromTable);
  flag("targetOn", s.targetOn);
  flag("autoRotate", s.autoRotate);
  flag("narrowBeam", s.narrowBeam);
  flag("phoneSeen", s.phoneSeen);
  flag("flip", s.flip);
  flag("touch", s.touch);
  flag("aUpper", s.aUpper);
  num("smooth", 0, 2, s.smooth);
  num("screwSide", -1, 3, s.screwSide);
  num("touchLevel", 3, 80, s.touchLevel);
  num("tolerance", 0.05f, 5, s.tolerance);
  num("target", 0, 90, s.target);
  num("brightness", 5, 100, s.brightness);
  num("dimAfterS", 0, 3600, s.dimAfterS);
  num("bodyMm", 0, 500, s.bodyMm);
  num("knownMm", 50, 3000, s.knownMm);
  if (!d["slope"].isNull()) {
    const char* v = d["slope"] | "";
    int i = 0;
    while (i < SLOPE_COUNT && strcmp(v, kSlopes[i])) i++;
    if (i < SLOPE_COUNT) s.slope = i; else ok = false;
  }
  if (!ok) return false;
  settings = s;
  settingsDirty = true;
  setRev_++;
  return true;
}

std::string App::stateJson() const {
  JsonDocument d;
  const Reading& r = reading();
  d["mode"] = kModes[mode_];
  d["held"] = held_;
  d["zeroed"] = zeroed();
  d["still"] = still_;
  d["imu"] = imuOk;
  d["tof"] = tofOk;
  d["message"] = message();
  auto a = d["angle"].to<JsonObject>();
  a["upright"] = r.upright;
  a["fromTable"] = r2(r.fromTable);
  a["bevel"] = r2(r.bevel);
  a["showTable"] = r2(r.showTable);
  a["showBevel"] = r2(r.showBevel);
  a["onTable"] = r.onTable;
  a["onTarget"] = onTarget();
  auto l = d["level"].to<JsonObject>();
  l["flat"] = r.flat;
  float px, py;
  pictureTilt(&px, &py);
  l["x"] = r2(px);
  l["y"] = r2(py);
  l["edge"] = r2(r.edgeDeg);
  pictureTilt(&px, &py, true);
  l["showX"] = r2(px);
  l["showY"] = r2(py);
  l["showTotal"] = r2(r.showTotal);
  l["showEdge"] = r2(r.showEdge);
  auto m = d["distance"].to<JsonObject>();
  m["valid"] = r.distValid;
  m["mm"] = roundf(r.mm);
  auto c = d["cal"].to<JsonObject>();
  c["kind"] = kCals[calKind_];
  c["step"] = calStep_ + 1;
  c["steps"] = calSteps();
  c["busy"] = sampling_;
  c["progress"] = r2(calProgress());
  c["prompt"] = calPrompt();
  c["auto"] = calAuto() || turning_;
  c["skip"] = calCanSkip();
  c["sidesDone"] = (bool)(cal.edgeDone & Calibration::kAllSides);
  float lo = cal.edge[0], hi = lo;
  for (float e : cal.edge) lo = fminf(lo, e), hi = fmaxf(hi, e);
  c["sensorOff"] = roundf(hypotf(cal.accel.bias[0], cal.accel.bias[1]) * kDeg * 10) / 10;
  c["caseOff"] = roundf((hi - lo) * 10) / 10;
  c["buttonsDone"] = settings.screwSide >= 0;
  c["sensorDone"] = cal.sixDone;
  c["levelDone"] = cal.flatDone;
  c["distanceDone"] = cal.distDone;
  auto tp = d["touch"].to<JsonArray>();
  for (const Pad& p : pad_) tp.add(roundf(p.rise));
  d["historyRev"] = histRev_;
  d["settingsRev"] = setRev_;
  std::string s = dump(d);
  // The one non-ASCII character in messages is a Latin-1 degree sign; JSON needs UTF-8.
  std::string o;
  for (char ch : s) {
    if (ch == '\xB0') o += "\xC2\xB0";
    else o += ch;
  }
  return o;
}

std::string App::historyJson() const {
  JsonDocument d;
  auto arr = d["records"].to<JsonArray>();
  for (const Record& r : recs_) {
    auto o = arr.add<JsonObject>();
    o["id"] = r.id;
    o["time"] = r.time;
    o["mode"] = kModes[r.mode];
    if (r.mode == MODE_ANGLE) {
      o["bevel"] = r2(r.a);
      o["zeroed"] = (bool)r.flags;
    } else if (r.mode == MODE_LEVEL) {
      o["flat"] = (bool)(r.flags & 1);
      o["zeroed"] = (bool)(r.flags & 2);
      o["x"] = r2(r.a);
      o["y"] = r2(r.b);
    } else {
      o["mm"] = roundf(r.a);
    }
    o["label"] = r.label;
  }
  return dump(d);
}

ApiReply App::handleApi(const std::string& method, const std::string& path, const std::string& body) {
  auto err = [](int code, const char* m) { return ApiReply{code, std::string("{\"error\":\"") + m + "\"}"}; };
  bool get = method == "GET", post = method == "POST";
  if (!get && !post) return err(405, "Method not allowed");
  if (get) {
    if (path == "/api/state") return {200, stateJson()};
    if (path == "/api/settings") return {200, settingsJson()};
    if (path == "/api/history") return {200, historyJson()};
    return err(404, "Not found");
  }
  if (path == "/api/settings") {
    if (!applySettings(body)) return err(400, "Invalid setting");
    wake();
    return {200, settingsJson()};
  }
  JsonDocument d;
  if (deserializeJson(d, body)) return err(400, "Invalid JSON");
  if (path == "/api/clock") {
    setClock(d["time"] | 0u);
    if (!settings.phoneSeen) settings.phoneSeen = settingsDirty = true;
    return {200, "{}"};
  }
  if (path == "/api/history") {
    uint32_t id = d["id"] | 0u;
    if (d["clear"] | false) {
      recs_.clear();
    } else {
      size_t i = 0;
      while (i < recs_.size() && recs_[i].id != id) i++;
      if (i == recs_.size()) return err(404, "No such measurement");
      if (d["delete"] | false) {
        recs_.erase(recs_.begin() + i);
      } else if (d["label"].is<const char*>()) {
        std::string s = d["label"].as<const char*>();
        size_t max = sizeof recs_[i].label - 1;
        if (s.size() > max) {
          while (max && ((uint8_t)s[max] & 0xC0) == 0x80) max--;  // keep UTF-8 whole
          s.resize(max);
        }
        memset(recs_[i].label, 0, sizeof recs_[i].label);
        memcpy(recs_[i].label, s.data(), s.size());
      } else {
        return err(400, "Nothing to do");
      }
    }
    historyDirty = true;
    histRev_++;
    return {200, historyJson()};
  }
  if (path == "/api/command") {
    std::string c = d["command"] | "";
    wake();
    bool busy = calKind_ != CAL_NONE;
    if (c == "calibrate") {
      const char* k = d["kind"] | "";
      int i = 1;
      while (i < CAL_COUNT && strcmp(k, kCals[i])) i++;
      if (i == CAL_COUNT) return err(400, "Unknown calibration");
      startCal((CalKind)i);
    } else if (c == "next") calNext();
    else if (c == "cancel") calCancel();
    else if (c == "skip") calSkip();
    else if (busy) return err(409, "Finish or cancel the calibration first");
    else if (c == "mode") {
      const char* k = d["mode"] | "";
      int i = 0;
      while (i < MODE_COUNT && strcmp(k, kModes[i])) i++;
      if (i == MODE_COUNT) return err(400, "Unknown mode");
      setMode((Mode)i);
    } else if (c == "zero") {
      if (mode_ > MODE_LEVEL) return err(400, "This screen has no zero");
      requestZero();
    } else if (c == "clearZero") clearZero();
    else if (c == "hold") toggleHold();
    else if (c == "save") requestSave();
    else return err(400, "Unknown command");
    return {200, stateJson()};
  }
  return err(404, "Not found");
}

}  // namespace lh
