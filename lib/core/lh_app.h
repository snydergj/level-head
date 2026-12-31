// Everything Level Head does apart from talking to the hardware. The board code
// in src/ feeds it samples and button states; the phone app talks to handleApi().
#pragma once
#include <string>
#include <vector>
#include "lh_math.h"

namespace lh {

enum Mode : uint8_t { MODE_ANGLE, MODE_LEVEL, MODE_DISTANCE, MODE_PHONE, MODE_COUNT };
enum SlopeUnit : uint8_t { SLOPE_DEG, SLOPE_PERCENT, SLOPE_IN_FT, SLOPE_MM_M, SLOPE_COUNT };
enum CalKind : uint8_t { CAL_NONE, CAL_FLIP, CAL_SIX, CAL_DIST, CAL_SIDES, CAL_BUTTONS, CAL_COUNT };
enum Button : uint8_t { BTN_A, BTN_B };

struct Settings {
  bool metric = false;
  uint8_t slope = SLOPE_DEG;
  bool fromTable = false;  // false: 0 = blade square to the table. true: 90 = square
  float tolerance = 0.2f;  // degrees
  float target = 45;       // always stored as bevel from square
  bool targetOn = false;
  uint8_t brightness = 80;  // percent
  bool autoRotate = true;
  uint16_t dimAfterS = 180;  // 0 = never
  bool narrowBeam = false;
  float bodyMm = 0;        // added to distances, to measure from the back of a case
  float knownMm = 304.8f;  // distance used for distance calibration
  bool phoneSeen = false;  // a phone has opened the app at least once
  bool flip = false;       // turn the picture half way round
  bool touch = true;       // buttons are touch screws, not push buttons
  uint8_t smooth = 1;      // 0 quick, 1 normal, 2 very steady
  int8_t screwSide = -1;   // quarter turn at which the buttons are right of the screen, -1 = not known
  bool aUpper = true;      // in that position, button A is the upper one
  uint8_t touchLevel = 15;  // percent rise that counts as a finger
};

struct Calibration {
  AccelCal accel;
  Vec3 flat = Vec3(0, 0, 1);
  float edge[4] = {0, 0, 0, 0};
  float distOffset = 0;
  bool sixDone = false, flatDone = false, distDone = false;
  uint8_t edgeDone = 0;  // bit per edge, and kAllSides once side setup is done
  static constexpr uint8_t kAllSides = 16;
};

// Same tool, with the opposite edge called "top".
void turnHalf(Calibration& c);

struct Record {
  uint32_t id = 0;
  uint32_t time = 0;    // unix seconds, 0 = clock not known
  uint32_t uptime = 0;  // seconds since power on
  uint8_t mode = 0;
  uint8_t flags = 0;    // angle: 1 = was zeroed. level: 1 = lying flat, 2 = zero set
  float a = 0, b = 0;   // angle: bevel. level: x and y, or tilt. distance: mm
  char label[32] = {0};
};

struct Reading {
  // angle
  bool upright = false;
  float fromTable = 0, bevel = 0;
  bool onTable = false;  // zeroed and still lying on the surface it was zeroed on
  // level
  bool flat = false;
  FlatTilt tilt = {0, 0, 0};
  float edgeDeg = 0;
  // the same angles as steady text, so the last digit does not flicker
  float showTable = 0, showBevel = 0, showX = 0, showY = 0, showTotal = 0, showEdge = 0;
  // distance
  bool distValid = false;
  float mm = 0;
};

struct NetInfo {
  std::string ssid, pass, apIp, staIp;
  int phones = 0;  // devices joined to the tool's own Wi-Fi right now
  // A phone on the tool's own Wi-Fi cannot open the shop network address, so never offer it that one.
  bool useOwn() const { return staIp.empty() || phones > 0; }
  const std::string& address() const { return useOwn() ? apIp : staIp; }
};

struct ApiReply {
  int status = 200;
  std::string body;
};

class App {
 public:
  static constexpr size_t kMaxRecords = 200;

  Settings settings;
  Calibration cal;
  NetInfo net;
  bool imuOk = false, tofOk = false;
  // Set when something must be written to flash; the board code clears them.
  bool settingsDirty = false, calDirty = false, historyDirty = false;

  void onAccel(const Vec3& raw, uint32_t ms);
  void onDistance(float mm, bool ok, uint32_t ms);
  void onButton(Button b, bool down, uint32_t ms);
  // Raw touch reading, which goes up when a finger is on the screw.
  void onTouch(Button b, uint32_t raw, uint32_t ms);
  void tick(uint32_t ms);
  // Call once after settings are loaded. The board has no buttons of its own, so
  // until a phone has connected, start on the Wi-Fi code where no button is needed.
  void start() { if (!settings.phoneSeen) mode_ = MODE_PHONE; }
  // A phone joined the tool's Wi-Fi: move on to the code that opens the app.
  void phoneJoined() { if (mode_ == MODE_PHONE) phonePage2_ = true; }

  ApiReply handleApi(const std::string& method, const std::string& path, const std::string& body);

  Mode mode() const { return mode_; }
  void setMode(Mode m);
  void requestZero();
  void clearZero();
  void toggleHold();
  void requestSave();
  void startCal(CalKind k);
  void calNext();
  void calCancel();

  const Reading& reading() const { return held_ ? heldReading_ : live_; }
  bool held() const { return held_; }
  // Whether the screen now showing has its own zero set.
  bool zeroed() const { return mode_ != MODE_LEVEL ? zeroed_ : reading().flat ? flatZeroed_ : edgeZeroed_; }
  bool still() const { return still_; }
  bool onTarget() const { return hit_; }
  float targetDelta() const { return reading().bevel - settings.target; }
  int screenRotation() const { return rot_; }
  // Tilt in the directions of the picture, however it is turned.
  void pictureTilt(float* x, float* y, bool steady = false) const;
  bool phonePageTwo() const { return phonePage2_; }
  bool dimmed() const;

  CalKind calKind() const { return calKind_; }
  int calStep() const { return calStep_; }
  int calSteps() const;
  bool calBusy() const { return sampling_; }
  float calProgress() const;
  std::string calPrompt() const;
  bool calAuto() const { return calKind_ == CAL_SIDES && calStep_ < 4; }  // no button needed
  bool calCanSkip() const { return calKind_ == CAL_SIDES && calStep_ == 4 && !turning_; }
  void calSkip();
  // Which corner of the picture a button is next to: 0 top right, 1 bottom right,
  // 2 bottom left, 3 top left. side: 0 right, 1 bottom, 2 left, 3 top of the picture.
  int buttonCorner(Button b, int* side) const;
  const char* message() const;
  void say(const char* m, uint32_t forMs = 2500);  // short notice on the tool and the phone

  const std::vector<Record>& records() const { return recs_; }
  std::string settingsJson() const;
  bool applySettings(const std::string& json);
  std::string packHistory() const;
  bool unpackHistory(const std::string& blob);
  void setClock(uint32_t unixSeconds);

 private:
  enum Pending : uint8_t { P_NONE, P_ZERO, P_SAVE };
  void compute();
  void settle();
  void finishSides(bool haveBack);
  void wake() { lastActive_ = now_; }
  void save();
  void updateRaw(Button b, uint32_t ms);
  void mute(Button b, uint32_t ms);
  void shortPress(Button b);
  void longPress(Button b);
  void finishSample();
  void failCal(const char* why);
  std::string stateJson() const;
  std::string historyJson() const;

  uint32_t now_ = 0, lastActive_ = 0;
  Mode mode_ = MODE_ANGLE;
  Vec3 up_ = Vec3(0, 1, 0);      // smoothed, for show
  Vec3 fast_ = Vec3(0, 1, 0);    // quick, to tell whether the tool is being moved
  Vec3 lag_, stillSum_;
  int stillN_ = 0;
  bool haveUp_ = false, still_ = false;
  uint32_t lastAccel_ = 0, movedAt_ = 0, joltAt_ = 0;
  bool jolted_ = false;
  float zeroRoll_ = 0;
  bool zeroed_ = false;
  float edgeZero_ = 0;
  Vec3 flatZero_;
  bool edgeZeroed_ = false, flatZeroed_ = false, hit_ = false, askedButtons_ = false;
  Steady stTable_, stX_, stY_, stTotal_, stEdge_;
  int rot_ = 0;
  Reading live_, heldReading_;
  bool held_ = false, phonePage2_ = false;

  Median5 med_;
  float distFilt_ = 0;
  bool haveDist_ = false;
  uint32_t distAt_ = 0;

  Pending pending_ = P_NONE;
  uint32_t pendingAt_ = 0;

  struct Pad { float base = 0, rise = 0; int n = 0; bool down = false, muted = false; uint32_t since = 0, last = 0; } pad_[2];
  struct Btn { bool key = false, raw = false, down = false, longDone = false, hinted = false; uint32_t changed = 0, since = 0; } btn_[2];

  CalKind calKind_ = CAL_NONE;
  int calStep_ = 0;
  bool sampling_ = false;
  uint32_t sampleStart_ = 0;
  int sampleN_ = 0;
  Vec3 sumRaw_, sumUp_;
  double sumDist_ = 0;
  float minDist_ = 0, maxDist_ = 0;
  Vec3 six_[6], flip1_;
  uint8_t sidesSeen_ = 0;
  int sampleSide_ = 0;
  bool turning_ = false;
  uint32_t calAt_ = 0;

  char msg_[64] = {0};
  uint32_t msgUntil_ = 0;

  std::vector<Record> recs_;
  uint32_t nextId_ = 1, histRev_ = 0, setRev_ = 0;
  uint32_t clockBase_ = 0;  // unix time at uptime 0
  uint32_t firstIdThisBoot_ = 1;
};

const char* modeName(Mode m);
// Text for a slope given in degrees, in the chosen unit. ASCII, except the degree sign (\xB0).
std::string slopeText(float deg, uint8_t unit, bool withUnit);

}  // namespace lh
