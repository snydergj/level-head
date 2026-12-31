// Angle and distance math. No Arduino code here, so it runs in the PC tests too.
#pragma once
#include <math.h>
#include <stdint.h>

namespace lh {

constexpr float kDeg = 57.29577951f;

struct Vec3 {
  float x = 0, y = 0, z = 0;
  Vec3() {}
  Vec3(float a, float b, float c) : x(a), y(b), z(c) {}
  float operator[](int i) const { return i == 0 ? x : i == 1 ? y : z; }
  Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
  Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
  Vec3 operator*(float k) const { return {x * k, y * k, z * k}; }
  float dot(const Vec3& o) const { return x * o.x + y * o.y + z * o.z; }
  float len() const { return sqrtf(dot(*this)); }
  Vec3 cross(const Vec3& o) const {
    return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x};
  }
  Vec3 unit() const {
    float l = len();
    return l > 1e-6f ? *this * (1.0f / l) : Vec3(0, 0, 1);
  }
};

// Device frame, looking at the screen: +x right, +y towards the top edge, +z out
// of the screen. At rest the accelerometer reads +1 g along "up".

inline float wrap180(float d) {
  while (d > 180) d -= 360;
  while (d <= -180) d += 360;
  return d;
}

// Clockwise rotation of the device in the plane of its screen. 0 = top edge up.
inline float rollDeg(const Vec3& up) { return atan2f(-up.x, up.y) * kDeg; }

// Angle between two flat surfaces, from the change in roll: 0..90.
inline float foldedAngle(float relDeg) {
  float a = fabsf(wrap180(relDeg));
  return a > 90 ? 180 - a : a;
}

// Difference to the nearest quarter turn, and which quarter turn (0..3).
inline float edgeTilt(float roll, int* edge) {
  int q = (int)lroundf(roll / 90.0f);
  if (edge) *edge = ((q % 4) + 4) % 4;
  return roll - q * 90.0f;
}

struct FlatTilt {
  float x, y, total;  // degrees; x > 0 means the right side is high, y > 0 the top
};

// Tilt of the surface under the device, where n is "up" when that surface is level.
inline FlatTilt flatTilt(const Vec3& up, const Vec3& n) {
  Vec3 ex = (Vec3(1, 0, 0) - n * n.x).unit();
  Vec3 ey = n.cross(ex);
  float a = up.dot(ex), b = up.dot(ey), c = up.dot(n);
  return {atan2f(a, c) * kDeg, atan2f(b, c) * kDeg, atan2f(sqrtf(a * a + b * b), c) * kDeg};
}

// Accelerometer calibration: device[i] = sign[i] * (raw[axis[i]] - bias) * scale
struct AccelCal {
  uint8_t axis[3] = {0, 1, 2};
  int8_t sign[3] = {1, 1, 1};
  float bias[3] = {0, 0, 0};   // indexed by device axis
  float scale[3] = {1, 1, 1};  // indexed by device axis
  Vec3 apply(const Vec3& r) const {
    float o[3];
    for (int i = 0; i < 3; i++) o[i] = sign[i] * (r[axis[i]] - bias[i]) * scale[i];
    return {o[0], o[1], o[2]};
  }
};

// Six averages, taken with each device direction pointing up, in this order:
// +x, -x, +y, -y, +z, -z. Works out offset, scale AND how the chip is mounted.
// Being a degree or two off square does not matter: the error is a cosine.
inline bool solveSixFace(const Vec3 r[6], AccelCal* out) {
  AccelCal c;
  bool used[3] = {false, false, false};
  for (int i = 0; i < 3; i++) {
    Vec3 d = (r[2 * i] - r[2 * i + 1]) * 0.5f;
    int k = 0;
    for (int j = 1; j < 3; j++)
      if (fabsf(d[j]) > fabsf(d[k])) k = j;
    float g = fabsf(d[k]);
    if (used[k] || g < 0.9f || g > 1.1f) return false;
    used[k] = true;
    c.axis[i] = k;
    c.sign[i] = d[k] > 0 ? 1 : -1;
    c.bias[i] = (r[2 * i][k] + r[2 * i + 1][k]) * 0.5f;
    if (fabsf(c.bias[i]) > 0.2f) return false;
    c.scale[i] = 1.0f / g;
  }
  // A mirrored result means two poses were swapped.
  Vec3 e[3];
  for (int i = 0; i < 3; i++)
    e[i] = Vec3(c.axis[i] == 0, c.axis[i] == 1, c.axis[i] == 2) * c.sign[i];
  if (e[0].cross(e[1]).dot(e[2]) < 0.5f) return false;
  *out = c;
  return true;
}

// Averages taken with the tool resting on each of its four sides, on one surface.
// raw[q] is the side that is down when the tool is rolled q quarter turns clockwise.
// back is one more reading on side backQ with the screen facing the other way, or
// null to take the surface as level.
//
// The two causes of error come apart here. A sensor offset changes how strongly each
// axis reads gravity when it points straight up and down, which a crooked side does not
// (that is only a cosine). What is left as an angle is the side itself.
inline bool solveSides(const Vec3 raw[4], const Vec3* back, int backQ, AccelCal* cal, float edge[4]) {
  AccelCal c = *cal;
  const int plus[2] = {3, 0}, minus[2] = {1, 2};  // sides on which device +x, +y point up / down
  for (int i = 0; i < 2; i++) {
    float hi = raw[plus[i]][c.axis[i]], lo = raw[minus[i]][c.axis[i]];
    float g = c.sign[i] * (hi - lo) * 0.5f;
    c.bias[i] = (hi + lo) * 0.5f;
    if (g < 0.9f || g > 1.1f || fabsf(c.bias[i]) > 0.2f) return false;
    c.scale[i] = 1 / g;
  }
  float t[4], slope = 0;
  for (int q = 0; q < 4; q++) {
    int e;
    t[q] = edgeTilt(rollDeg(c.apply(raw[q])), &e);
    if (e != q) return false;
  }
  if (back) {
    int e;
    float b = edgeTilt(rollDeg(c.apply(*back)), &e);
    if (e != backQ) return false;
    slope = (t[backQ] - b) / 2;
  }
  for (int q = 0; q < 4; q++)
    if (fabsf(t[q] - slope) > 6) return false;
  for (int q = 0; q < 4; q++) edge[q] = t[q] - slope;
  *cal = c;
  return true;
}

// How far along the vial the bubble sits, 0..1. Gentle in the middle, so that a
// tenth of a degree is a small nudge and not a jump. 5 degrees reaches the end.
inline float bubbleTravel(float deg) {
  float d = fabsf(deg);
  return d >= 5 ? 1 : 1.6f * d / (d + 3);
}

// A number that only moves on when the reading has clearly left the last step.
struct Steady {
  float v = 0;
  float update(float x, float step, bool settled) {
    if (fabsf(x - v) > step * (settled ? 0.6f : 0.75f)) v = roundf(x / step) * step;
    return v;
  }
};

struct Median5 {
  float v[5];
  int n = 0, at = 0;
  void clear() { n = at = 0; }
  float push(float x) {
    v[at] = x;
    at = (at + 1) % 5;
    if (n < 5) n++;
    float s[5];
    for (int i = 0; i < n; i++) {
      int j = i;
      while (j > 0 && s[j - 1] > v[i]) { s[j] = s[j - 1]; j--; }
      s[j] = v[i];
    }
    return s[n / 2];
  }
};

// Nearest 1/8 inch.
inline void inchFraction(float mm, int* whole, int* eighths) {
  long e = lroundf(mm / 25.4f * 8);
  *whole = e / 8;
  *eighths = e % 8;
}

}  // namespace lh
