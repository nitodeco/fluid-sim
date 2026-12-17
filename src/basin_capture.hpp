#pragma once
#include "basin.hpp"
#include "font.hpp"
#include <format>
#include <string_view>
namespace basin {
inline void caption(uint32_t *frame, Stats stats, unsigned seed) {
  constexpr int stride = 1280;
  auto text = [&](int x, int y, int scale, uint32_t color,
                  std::string_view message) {
    for (auto letter : message) {
      uint64_t mask = bitmap::glyph(letter);
      for (int j = 0; j < 7 * scale; j++)
        for (int k = 0; k < 5 * scale; k++)
          if ((mask >> (8 * (k / scale) + j / scale)) & 1)
            frame[(y + j) * stride + x + k] = color;
      x += 6 * scale;
    }
  };
  constexpr uint32_t white = 0xfff0f3f5, cyan = 0xff62e4d7, muted = 0xff93adc1;
  text(50, 74, 2, muted,
       std::format("50 KM FLOODPLAIN   /   TERRAIN SEED {}", seed));
  text(50, 118, 5, white, std::format("YEAR {:04.0f}", stats.year));
  text(815, 128, 2, cyan, "5 MODEL YEARS PER FRAME");
  for (int x = 50; x < 1230; x++)
    for (int y = 193; y < 197; y++)
      frame[y * stride + x] =
          (x - 50) < 1180 * stats.year / 3000 ? cyan : 0xff2a3e4f;
  text(50, 613, 2, muted, "SINUOSITY");
  text(440, 613, 2, muted, "NEW LAND ABOVE MSL");
  text(860, 613, 2, muted, "DELTA FRONT");
  text(50, 655, 4, cyan, std::format("{:.3f}", stats.sinuosity));
  text(440, 655, 4, white, std::format("{:.2f} KM2", stats.landKm2));
  text(860, 655, 4, white, std::format("{:.2f} KM", stats.frontKm));
  text(50, 739, 2, muted,
       "IDEALIZED MORPHODYNAMICS     /     50 M CELLS     /     0.25 YEAR "
       "INCREMENTS");
}
} // namespace basin
