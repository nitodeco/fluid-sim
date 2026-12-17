#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace krka {
constexpr int nx = 2100, nz = 2400, count = nx * nz;
constexpr float dx = 20, dt = .08f;
struct Options {
  std::string file = "build/krka/krka.bin", output;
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
constexpr std::array views = {
    View{16600, 27400, -.05f, .75f, 5.7f}, View{21000, 24000, 0.f, 1.43f, .55f},
    View{36971, 4672, -1.2f, .68f, 31.f},  View{20800, 7870, 2.1f, .57f, 18.f},
    View{15700, 24800, -.3f, .62f, 13.f},  View{16300, 31300, .4f, .55f, 19.f},
    View{9200, 28300, 1.4f, .65f, 6.f},    View{8200, 39000, 1.2f, .55f, 11.f}};
struct Terrain {
  std::vector<Cell> cells;
  std::vector<uint32_t> rgb;
  std::vector<Input> inputs;
  double initial = 0, inflow = 0, inlandArea = 0;
  explicit Terrain(const std::string &path)
      : cells(count), rgb(count), inputs(count) {
    std::ifstream file(path, std::ios::binary);
    std::array<int32_t, 4> header{};
    file.read(reinterpret_cast<char *>(header.data()), sizeof(header));
    if (header != std::array<int32_t, 4>{1, nx, nz, int(dx)})
      throw std::runtime_error("Missing or incompatible Krka survey. Run uv "
                               "run tools/krka.py first.");
    auto read = [&](auto &values) {
      file.read(reinterpret_cast<char *>(values.data()),
                values.size() * sizeof(values.front()));
    };
    read(cells);
    read(rgb);
    read(inputs);
    if (!file || file.peek() != EOF)
      throw std::runtime_error("Incorrect Krka survey length");
    for (int i = 0; i < count; i++) {
      auto c = cells[i];
      auto s = inputs[i];
      if (!std::isfinite(c.bed + c.h + c.u + c.v + s.q + s.marine) || c.h < 0 ||
          c.h > 200 || s.q < 0 || (s.marine != 0 && s.marine != 1))
        throw std::runtime_error("Invalid Krka input");
      initial += c.h * double(dx * dx);
      inflow += s.q;
      inlandArea += (1. - s.marine) * dx * dx;
    }
  }
  void audit(const Cell *state, const float *exchange, double seconds,
             double rain, const std::string &output) const {
    double volume = 0, ocean = 0, maxSpeed = 0, wet = 0;
    for (int i = 0; i < count; i++) {
      auto c = state[i];
      if (!std::isfinite(c.h + c.u + c.v + exchange[4 * i]) || c.h < 0 ||
          exchange[4 * i + 1] != 0 || c.bed != cells[i].bed)
        throw std::runtime_error(
            "Krka invalid state or unstable timestep at cell " +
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
    std::cout << "Krka seconds " << seconds << " source and lateral m3/s "
              << inflow << " rain m3 " << precipitation << " ocean exchange m3 "
              << ocean << " residual m3 " << error << " wet km2 " << wet / 1e6
              << " max speed m/s " << maxSpeed << "\n";
    if (!output.empty()) {
      std::ofstream out(output, std::ios::binary);
      out.write(reinterpret_cast<const char *>(state), sizeof(Cell) * count);
      if (!out)
        throw std::runtime_error("Krka export failed");
    }
  }
};
} // namespace krka
