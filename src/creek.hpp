#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace creek {
constexpr int width = 1586, height = 992;
constexpr size_t bytes = width * height * 4;
constexpr size_t plainBytes = 1254 * 1254 * 4;
inline void load(bool plain, uint32_t *pixels) {
  if (plain) {
    std::ifstream input(SHADER_DIR "/alluvium.rgba", std::ios::binary);
    if (!input.read(reinterpret_cast<char *>(pixels), plainBytes))
      throw std::runtime_error("Missing sediment texture");
    return;
  }
  std::ifstream file(SHADER_DIR "/ravine.rgba", std::ios::binary);
  if (!file.read(reinterpret_cast<char *>(pixels), bytes))
    throw std::runtime_error("Missing ravine environment");
  for (int y = 0; y < height; y++) {
    auto row = pixels + y * width;
    auto open = [row](int x) {
      uint32_t c = row[x];
      return (c & 255) + ((c >> 8) & 255) + ((c >> 16) & 255) < 42;
    };
    int center =
        int(width * (.5f - .066f * std::clamp((.55f - float(y) / height) / .25f,
                                              0.f, 1.f)));
    if (y < height * .28 || !open(center))
      continue;
    int left = center, right = center;
    while (left > 0 && open(left - 1))
      left--;
    while (right < width - 1 && open(right + 1))
      right++;
    for (int x = left; x <= right; x++)
      row[x] &= 0xffffff;
  }
}
inline void check(const float *flow, const float *bed, const float *change,
                  int cells, float spacing, float seconds) {
  double removed = 0, deposited = 0, mobile = 0, exported = 0;
  double waterChange = 0, boundary = 0;
  int wet = 0;
  for (int i = 0; i < cells; i++) {
    auto w = flow + 4 * i, b = bed + 4 * i, s = change + 4 * i;
    if (!(w[0] >= 0 && w[0] < 10 && std::isfinite(w[1] + w[2]) && w[3] >= 0 &&
          w[3] <= 1 && s[1] >= 0 && s[2] >= 0 &&
          std::isfinite(s[0] + s[1] + s[2] + s[3])))
      throw std::runtime_error("Invalid creek state");
    wet += w[0] > .02;
    removed += std::max(-s[0], 0.f);
    deposited += std::max(s[0], 0.f);
    mobile += s[1];
    exported += s[2];
    waterChange += double(w[0]) - b[1];
    boundary += s[3];
  }
  double area = spacing * spacing, kg = area * 2650;
  double error = deposited + mobile + exported - removed;
  std::cout << "Creek " << wet << " wet cells, water residual "
            << (waterChange - boundary) * area << " m3\nSand (kg) eroded "
            << removed * kg << " deposited " << deposited * kg << " mobile "
            << mobile * kg << " outlet " << exported * kg << " residual "
            << error * kg << "\n";
  if (!wet || removed <= 0 || mobile <= 0 || std::abs(error) > 1e-4 * removed ||
      std::abs(waterChange - boundary) * area > .08 ||
      (seconds > 1 && (deposited <= 0 || exported <= 0)))
    throw std::runtime_error("Creek conservation check failed");
}
} // namespace creek
