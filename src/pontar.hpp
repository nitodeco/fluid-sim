#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace pontar {
constexpr int nx = 2560, nz = 1600, count = nx * nz;
constexpr float dx = 2, dt = 1.f / 60;
struct Options {
  std::string output;
  int view = 0, steps = 0;
};
struct Cell {
  float bed, h, u, v;
};
struct Input {
  float q, marine;
};
struct View {
  float x, z, angle, elevation, zoom;
};
struct Terrain {
  std::vector<Cell> cells;
  std::vector<uint32_t> rgb;
  std::vector<Input> inputs;
  double initial = 0, inflow = 0, inlandArea = 0;
  std::array<View, 8> views;
  Terrain(unsigned seed, double discharge);
  void audit(const Cell *state, const float *exchange, double seconds,
             double rain, const std::string &output) const {
    double volume = 0, ocean = 0, maxSpeed = 0, wet = 0;
    for (int i = 0; i < count; i++) {
      auto c = state[i];
      if (!std::isfinite(c.h + c.u + c.v + exchange[4 * i]) || c.h < 0 ||
          exchange[4 * i + 1] != 0 || c.bed != cells[i].bed)
        throw std::runtime_error(
            "Pontar invalid state or unstable timestep at cell " +
            std::to_string(i));
      volume += (double(c.h) + exchange[4 * i + 2]) * double(dx * dx);
      ocean += exchange[4 * i] * double(dx * dx);
      maxSpeed = std::max(maxSpeed, std::hypot(double(c.u), double(c.v)));
      if (c.h > .05f)
        wet += dx * dx;
    }
    double incoming = seconds * inflow,
           precipitation = seconds * rain / 3600000. * inlandArea;
    double error = volume - initial - ocean - incoming - precipitation;
    if (!std::isfinite(error) ||
        std::abs(error) >
            std::max(.1, 1e-5 * (incoming + precipitation + std::abs(ocean))))
      throw std::runtime_error("Pontar water budget failed");
    std::cout << "Pontar seconds " << seconds << " inlet m3/s " << inflow
              << " rain m3 " << precipitation << " ocean exchange m3 " << ocean
              << " residual m3 " << error << " wet km2 " << wet / 1e6
              << " max speed m/s " << maxSpeed << "\n";
    if (!output.empty()) {
      std::ofstream out(output, std::ios::binary);
      out.write(reinterpret_cast<const char *>(state), sizeof(Cell) * count);
      if (!out)
        throw std::runtime_error("Pontar export failed");
    }
  }
};
} // namespace pontar
