// Just enough of the QMI8658 to read gravity.
#pragma once
#include <Wire.h>
#include "board.h"
#include "lh_math.h"

class Qmi8658 {
 public:
  bool begin(TwoWire& w) {
    w_ = &w;
    for (uint8_t a : {IMU_ADDR, IMU_ADDR_ALT}) {
      addr_ = a;
      uint8_t id = 0;
      if (!read(0x00, &id, 1) || id != 0x05) continue;
      return write(0x02, 0x40)      // CTRL1: auto-increment, little endian
             && write(0x08, 0x00)   // CTRL7: sensors off while configuring
             && write(0x03, 0x05)   // CTRL2: +-2 g, 250 Hz
             && write(0x06, 0x01)   // CTRL5: accelerometer low-pass, 2.66% of the rate (about 7 Hz)
             && write(0x08, 0x01);  // CTRL7: accelerometer on
    }
    return false;
  }
  // 1 = new sample, 0 = nothing new, -1 = sensor not answering
  int sample(lh::Vec3* g) {
    uint8_t s, b[6];
    if (!read(0x2E, &s, 1)) return -1;
    if (!(s & 1)) return 0;
    if (!read(0x35, b, 6)) return -1;
    auto v = [&](int i) { return (int16_t)(b[i] | b[i + 1] << 8) / 16384.0f; };
    *g = lh::Vec3(v(0), v(2), v(4));
    return 1;
  }

 private:
  bool write(uint8_t reg, uint8_t v) {
    w_->beginTransmission(addr_);
    w_->write(reg);
    w_->write(v);
    return w_->endTransmission() == 0;
  }
  bool read(uint8_t reg, uint8_t* out, uint8_t n) {
    w_->beginTransmission(addr_);
    w_->write(reg);
    if (w_->endTransmission(false) != 0 || w_->requestFrom(addr_, n) != n) return false;
    for (int i = 0; i < n; i++) out[i] = w_->read();
    return true;
  }
  TwoWire* w_ = nullptr;
  uint8_t addr_ = 0;
};
