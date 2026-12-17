#pragma once
#include "refuel.hpp"
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <format>

namespace cryo {
struct Display {
  float remaining, fill, flow, time;
  std::array<uint64_t, 106 * 40> glyphs;
  std::array<std::array<float, 2>, 1024> trace;
};
static_assert(sizeof(Display) == 16 + 106 * 40 * 8 + 8192);
class Panel {
  static constexpr std::string_view chars =
      "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ.-/%+[]:|_";
  static constexpr uint64_t font[] = {
      0x3e4549513e, 0x00407f4200, 0x4649516142, 0x3649494122, 0x107f121418,
      0x3945454527, 0x3049494a3c, 0x0305097101, 0x3649494936, 0x1e29494906,
      0x7e1111117e, 0x364949497f, 0x224141413e, 0x1c2241417f, 0x414949497f,
      0x010909097f, 0x724941413e, 0x7f0808087f, 0x00417f4100, 0x013f414020,
      0x412214087f, 0x404040407f, 0x7f020c027f, 0x7f1008047f, 0x3e4141413e,
      0x060909097f, 0x5e2151413e, 0x462919097f, 0x3249494926, 0x01017f0101,
      0x3f4040403f, 0x1f2040201f, 0x7f2018207f, 0x6314081463, 0x0304780403,
      0x4345495161, 0x0060600000, 0x0808080808, 0x0204081020, 0x6364081363,
      0x08083e0808, 0x0041417f00, 0x007f414100, 0x0036360000, 0x00007f0000,
      0x4040404040};
  void label(int col, int row, std::string_view text, int color = 0) {
    for (unsigned char letter : text) {
      if (col >= 106)
        break;
      auto index = chars.find(std::toupper(letter));
      if (index != chars.npos)
        frame.glyphs[row * 106 + col] = font[index] | (uint64_t(color) << 40);
      ++col;
    }
  }

public:
  Run run;
  Display frame{};
  double speed = 20, clockS = 0;
  explicit Panel(Case spec) : run(std::move(spec)) { refresh(false); }
  void advance(double elapsed) {
    clockS += elapsed * speed;
    double step = run.scenario.config.stepS;
    double span = run.scenario.config.durationS;
    int start = int(run.model.state().timeS * 1023 / span);
    run.until(clockS >= span ? span : std::floor(clockS / step + 1e-9) * step);
    auto &s = run.model.state();
    int last = std::min(1023, int(s.timeS * 1023 / span));
    for (int i = start + 1; i <= last; i++)
      frame.trace[i] = {float(s.pressureKPa / run.scenario.config.limitKPa),
                        float(s.fillPct * .01)};
    frame.time = float(s.timeS);
  }
  void refresh(bool paused) {
    auto &c = run.scenario.config;
    auto &s = run.model.state();
    auto &b = run.inlet;
    frame.remaining = float(s.remainingKg / c.sourceKg);
    frame.fill = float(s.fillPct * .01);
    auto status = run.status();
    frame.flow = status == "flowing" ? float(s.rateKgS) : 0;
    auto index = std::clamp(int(1023 * s.timeS / c.durationS), 0, 1023);
    frame.trace[index] = {float(s.pressureKPa / c.limitKPa), frame.fill};
    frame.glyphs.fill(0);
    label(3, 1, "LN2   /   TRANSFER MONITOR", 1);
    label(41, 1, "T + " + std::format("{:.1f} S", s.timeS));
    label(65, 1, std::format("{:.0f}X", speed), 2);
    label(77, 1, paused ? "PAUSED" : status,
          status == "flowing" || status == "target" ? 1 : 3);
    label(3, 4, "01  SUPPLY", 2);
    label(3, 6, std::format("{:.1f} KPA", b.pressureKPa));
    label(3, 7, std::format("{:.2f} K", b.temperatureK));
    label(3, 9, std::format("{:.2f} KG", s.remainingKg), 1);
    label(3, 10, "REMAINING", 2);
    label(92, 4, "02  RECEIVER", 2);
    label(92, 6, std::format("{:.1f} KPA", s.pressureKPa), 3);
    label(92, 7, std::format("{:.2f} K", s.temperatureK));
    label(92, 9, std::format("{:.2f} KG", s.liquidKg), 1);
    label(92, 10, "LIQUID", 2);
    label(92, 12, std::format("{:.3f} KG", s.vaporKg));
    label(92, 13, "VAPOR", 2);
    label(92, 15, std::format("{:.2f} K", s.wallK));
    label(92, 16, "WALL", 2);
    label(46, 8, "VALVE OPENING", 2);
    label(50, 10, std::format("{:.0f}%", b.valvePct), 1);
    label(47, 17, std::format("{:.4f} KG/S", frame.flow));
    label(45, 19, std::format("{:.2f} KG SENT", s.transferredKg), 1);
    label(22, 23, std::format("{:.1f}% OF LOAD", 100 * frame.remaining));
    label(70, 23, std::format("{:.1f}% FULL", s.fillPct));
    label(3, 26, std::format("PRESSURE   0 - {:.0f} KPA", c.limitKPa), 3);
    label(39, 26, "FILL   0 - 100%", 1);
    label(77, 26, std::format("WINDOW   0 - {:.0f} S", c.durationS), 2);
    label(3, 36,
          "[ ] VALVE   UP/DOWN PRESSURE   -/+ SPEED   SPACE PAUSE   R RESET   "
          "ESC EXIT");
    label(3, 38,
          "SCHEMATIC   /   EQUILIBRIUM MODEL   /   ABSOLUTE PRESSURES   /   "
          "RESEARCH ONLY",
          2);
  }
};
} // namespace cryo
