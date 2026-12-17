#pragma once
#include "font.hpp"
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
  void label(int col, int row, std::string_view text, int color = 0) {
    for (unsigned char letter : text) {
      if (col >= 106)
        break;
      auto glyph = bitmap::glyph(letter);
      if (glyph)
        frame.glyphs[row * 106 + col] = glyph | (uint64_t(color) << 40);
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
