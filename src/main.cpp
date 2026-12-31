// Level Head for the Waveshare ESP32-S3-LCD-1.3
#include <Arduino_GFX_Library.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <VL53L1X.h>
#include <Wire.h>
#include <esp_ota_ops.h>
#include "board.h"
#include "lh_ui.h"
#include "qmi8658.h"
#include "shared.h"

lh::App app;
SemaphoreHandle_t appLock;

static Arduino_DataBus* bus = new Arduino_ESP32SPI(PIN_LCD_DC, PIN_LCD_CS, PIN_LCD_SCLK, PIN_LCD_MOSI, GFX_NOT_DEFINED);
// The driver chip has 320 rows and this panel uses the first 240.
static Arduino_GFX* lcd = new Arduino_ST7789(bus, PIN_LCD_RST, 0, true, 240, 240, 0, 0, 0, 80);
static uint16_t *frame, *turned;

static Qmi8658 imu;
static bool imuUp = false;
static VL53L1X tof;
static bool tofUp = false, tofNarrow = false;
static uint32_t imuRetry = 0, tofRetry = 0, tofSeen = 0, saveAt = 0;
static Preferences prefs;

// Keep a new version only once it has proved it runs (see loop). Until then the
// bootloader goes back to the old one on the next restart.
extern "C" bool verifyRollbackLater() { return true; }

static constexpr uint32_t kCalMagic = 0x4C484332;  // change if Calibration changes shape

static void loadAll() {
  prefs.begin("levelhead");
  String s = prefs.getString("settings", "");
  if (s.length()) app.applySettings(s.c_str());
  struct { uint32_t magic; lh::Calibration c; } blob;
  bool have = prefs.getBytesLength("cal") == sizeof blob && prefs.getBytes("cal", &blob, sizeof blob) == sizeof blob;
  if (have && blob.magic == kCalMagic) {
    app.cal = blob.c;
  } else {
    // Version 0.1 called the opposite edge the top. This also sets the starting
    // guess for how the motion sensor sits, until sensor setup measures it.
    if (have && blob.magic == 0x4C484331) app.cal = blob.c;
    lh::turnHalf(app.cal);
  }
  if (LittleFS.begin(true, "/littlefs", 5, "spiffs")) {
    File f = LittleFS.open("/history.bin");
    if (f) {
      std::string h(f.size(), 0);
      f.read((uint8_t*)&h[0], h.size());
      if (!app.unpackHistory(h)) Serial.println("history: file not usable, starting empty");
    }
  } else {
    Serial.println("history: storage not available");
  }
  app.settingsDirty = app.calDirty = app.historyDirty = false;
  app.start();
}

static void saveChanges() {
  bool s, c, h;
  std::string settings, hist;
  struct { uint32_t magic; lh::Calibration c; } blob;
  {
    Lock l;
    s = app.settingsDirty, c = app.calDirty, h = app.historyDirty;
    if (!s && !c && !h) { saveAt = 0; return; }
    if (!saveAt) { saveAt = millis() + 1000; return; }  // let a burst of changes finish
    if ((int32_t)(millis() - saveAt) < 0) return;
    saveAt = 0;
    app.settingsDirty = app.calDirty = app.historyDirty = false;
    if (s) settings = app.settingsJson();
    if (h) hist = app.packHistory();
    blob.magic = kCalMagic;
    blob.c = app.cal;
  }
  bool ok = true;
  if (s) ok &= prefs.putString("settings", settings.c_str()) > 0;
  if (c) ok &= prefs.putBytes("cal", &blob, sizeof blob) == sizeof blob;
  if (h) {
    File f = LittleFS.open("/history.new", "w");
    bool wrote = f && f.write((const uint8_t*)hist.data(), hist.size()) == hist.size();
    if (f) f.close();
    ok &= wrote && LittleFS.rename("/history.new", "/history.bin");
  }
  if (!ok) {
    Lock l;
    app.say("Could not save to memory");
  }
}

static bool startTof() {
  tof.setBus(&Wire1);
  tof.setTimeout(100);
  if (!tof.init()) return false;
  tof.setDistanceMode(VL53L1X::Long);
  tof.setMeasurementTimingBudget(100000);
  tofNarrow = app.settings.narrowBeam;
  tof.setROISize(tofNarrow ? 8 : 16, tofNarrow ? 8 : 16);
  tof.startContinuous(100);
  tofSeen = millis();
  return true;
}

static void readSensors(uint32_t now) {
  if (imuUp) {
    lh::Vec3 g;
    int r = imu.sample(&g);
    if (r > 0) {
      Lock l;
      app.onAccel(g, now);
    } else if (r < 0) {
      imuUp = false;
    }
  } else if ((int32_t)(now - imuRetry) >= 0) {
    imuRetry = now + 2000;
    imuUp = imu.begin(Wire);
    if (!imuUp) Serial.println("motion sensor: not found");
  }

  if (tofUp) {
    if (tofNarrow != app.settings.narrowBeam) {
      tof.stopContinuous();
      tofUp = startTof();
    } else if (tof.dataReady() && tof.last_status == 0) {
      uint16_t mm = tof.read(false);
      if (tof.last_status == 0) {
        tofSeen = now;
        Lock l;
        app.onDistance(mm, tof.ranging_data.range_status == VL53L1X::RangeValid, now);
      }
    }
    if (now - tofSeen > 1500) {
      tofUp = false;
      Serial.println("distance sensor: stopped answering");
      Lock l;
      app.tofOk = false;
    }
  } else if ((int32_t)(now - tofRetry) >= 0) {
    tofRetry = now + 3000;
    tofUp = startTof();
    if (!tofUp) Serial.println("distance sensor: not found (check SDA=IO1, SCL=IO2, 3V3, GND)");
  }
}

// Call with appLock held.
static void readButtons(uint32_t now) {
  static int8_t wasTouch = -1;
  static uint32_t lastTouch = 0;
  bool touch = app.settings.touch, a = false, b = false;
  if (touch != wasTouch) {
    wasTouch = touch;
    if (!touch) {
      pinMode(PIN_BTN_A, INPUT_PULLUP);
      pinMode(PIN_BTN_B, INPUT_PULLUP);
      delay(1);
    }
  }
  if (!touch) {
    a = digitalRead(PIN_BTN_A) == LOW;
    b = digitalRead(PIN_BTN_B) == LOW;
  } else if (now - lastTouch >= 10) {
    lastTouch = now;
    app.onTouch(lh::BTN_A, touchRead(PIN_BTN_A), now);
    app.onTouch(lh::BTN_B, touchRead(PIN_BTN_B), now);
  }
  app.onButton(lh::BTN_A, a, now);
  app.onButton(lh::BTN_B, b, now);
}

static void draw() {
  static uint8_t shownLight = 255;
  int turns;
  uint8_t light;
  {
    Lock l;
    lh::Canvas c(frame);
    lh::drawScreen(c, app);
    turns = (app.screenRotation() + PANEL_QUARTER_TURNS + (app.settings.flip ? 2 : 0)) % 4;
    light = app.dimmed() ? 4 : app.settings.brightness;
    if (turns) c.rotated(turns, turned);
  }
  lcd->draw16bitRGBBitmap(0, 0, turns ? turned : frame, 240, 240);
  if (light != shownLight) {
    ledcWrite(PIN_LCD_BL, light * 1023 / 100);
    shownLight = light;
  }
}

// The screen has its own task, so sending a picture never holds up the sensors or buttons.
static void drawTask(void*) {
  TickType_t next = xTaskGetTickCount();
  while (true) {
    draw();
    vTaskDelay(pdMS_TO_TICKS(5));
    vTaskDelayUntil(&next, pdMS_TO_TICKS(40));
  }
}

void setup() {
  Serial.begin(115200);
  Serial.println("\nLevel Head " LH_VERSION);
  appLock = xSemaphoreCreateMutex();

  frame = (uint16_t*)ps_malloc(240 * 240 * 2);
  turned = (uint16_t*)ps_malloc(240 * 240 * 2);
  if (!frame || !turned) {
    Serial.println("PSRAM not found. Is this the right board?");
    while (true) delay(1000);
  }
  lcd->begin(40000000);
  lcd->fillScreen(0);
  ledcAttach(PIN_LCD_BL, 5000, 10);

  loadAll();
  Wire.begin(PIN_IMU_SDA, PIN_IMU_SCL, 400000);
  Wire1.begin(PIN_TOF_SDA, PIN_TOF_SCL, 400000);
  Wire.setTimeOut(20);
  Wire1.setTimeOut(20);
  netBegin();
  if (xTaskCreatePinnedToCore(drawTask, "screen", 8192, nullptr, 1, nullptr, 0) != pdPASS)
    Serial.println("screen task did not start");
}

void loop() {
  uint32_t now = millis();
  readSensors(now);
  {
    Lock l;
    readButtons(now);
    app.tick(now);
  }
  saveChanges();
  netLoop();
  static bool confirmed = false;
  if (!confirmed && now > 10000 && netReady()) {
    confirmed = true;
    esp_ota_mark_app_valid_cancel_rollback();
  }
  delay(2);
}
