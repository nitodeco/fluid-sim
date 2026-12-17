#pragma once
#include <array>
#include <cstdint>
#include <vector>
namespace basin {
constexpr int width = 384, coast = 1000, rows = 1480;
constexpr double spacing = 50., yearStep = .5, area = spacing * spacing,
                 porosity = .38;
constexpr int count = width * rows;
struct Sample {
  float elevation, depth, change, discharge;
};
struct Point {
  double x, z;
};
struct Stats {
  double year, sinuosity, migration, landKm2, frontKm, sedimentM3, exportM3,
      errorM3, depth, velocity, incisionM3;
  int cutoffs;
};
class Basin {
  std::vector<double> initial, bed, deposit, visits, scar, diffusion;
  std::vector<Point> course;
  std::vector<Sample> field;
  uint32_t state;
  double years = 0, delivery = 0, loss = 0, motion = 0, depth = 0, velocity = 0;
  double discharge, roughness;

  int cutoffs = 0;
  double random();
  void route();
  void migrate();
  void transport(double bulk);
  void raster();

public:
  explicit Basin(uint32_t seed = 17, double dischargeM3S = 1150,
                 double manning = .031);
  void advance(double supply = 1., bool mobile = true);
  double year() const { return years; }
  double cycles() const;
  Stats stats() const;
  const std::vector<Point> &channel() const { return course; }
  const std::vector<Sample> &map() const { return field; }
};
} // namespace basin
