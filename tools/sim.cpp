// Runs the real firmware logic on a PC. Reads commands on stdin, one per line:
//   G x y z     gravity, in sensor axes, from now on
//   D mm        distance target from now on (0 = none)
//   B n ms      press button n (0 = A, 1 = B) for ms
//   T ms        let time pass
//   S file      write the screen as a PPM picture
//   GET path | POST path json     phone API, prints status and body
#include <iostream>
#include <sstream>
#include <fstream>
#include <vector>
#include <random>
#include "lh_ui.h"
using namespace lh;
int main() {
  App app;
  app.settings.touch = false;
  app.settings.screwSide = 0;
  app.net = {"LevelHead-4F2A", "km7r-4tzp", "192.168.4.1", ""};
  std::mt19937 rng(1);
  std::normal_distribution<float> nAcc(0, 0.0006f), nDist(0, 4);
  Vec3 g(0, 1, 0);
  float dist = 600;
  uint32_t t = 0;
  auto run = [&](uint32_t ms) {
    for (uint32_t e = t + ms; t < e;) {
      t += 4;
      if (t % 8 == 0) app.onAccel(g + Vec3(nAcc(rng), nAcc(rng), nAcc(rng)), t);
      if (t % 52 == 0) app.onDistance(dist + nDist(rng), dist > 0, t);
      app.tick(t);
    }
  };
  run(1000);
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream in(line);
    std::string op;
    in >> op;
    if (op == "G") { in >> g.x >> g.y >> g.z; run(1200); }
    else if (op == "P") { int q; in >> q; app.settings.screwSide = q; }
    else if (op == "D") { in >> dist; run(1200); }
    else if (op == "T") { uint32_t ms; in >> ms; run(ms); }
    else if (op == "B") { int n; uint32_t ms; in >> n >> ms; app.onButton((Button)n, true, t); run(ms); app.onButton((Button)n, false, t); run(60); }
    else if (op == "S") {
      std::string f; in >> f;
      std::vector<uint16_t> buf(240 * 240);
      Canvas c(buf.data());
      drawScreen(c, app);
      std::ofstream o(f, std::ios::binary);
      o << "P6 240 240 255\n";
      for (uint16_t p : buf) o.put((p >> 11) * 255 / 31).put(((p >> 5) & 63) * 255 / 63).put((p & 31) * 255 / 31);
    } else if (op == "GET" || op == "POST") {
      std::string path, body;
      in >> path;
      std::getline(in, body);
      ApiReply r = app.handleApi(op, path, body);
      std::cout << r.status << " " << r.body << std::endl;
      continue;
    }
    std::cout << "ok" << std::endl;
  }
}
