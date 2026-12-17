#pragma once
#include <array>
#include <cstdint>
#include <vector>
namespace basin {
#ifndef BASIN_REFINEMENT
#define BASIN_REFINEMENT 1
#endif
#ifndef BASIN_SUBSTEPS
#define BASIN_SUBSTEPS 2
#endif
#ifndef BASIN_PARCELS
#define BASIN_PARCELS 64
#endif
constexpr int refinement = BASIN_REFINEMENT, stepsPerYear = 2 * BASIN_SUBSTEPS,
              parcels = BASIN_PARCELS;
constexpr int width = 384 * refinement, coast = 1000 * refinement,
              rows = 1480 * refinement;
constexpr double spacing = 50. / refinement, yearStep = 1. / stepsPerYear,
                 area = spacing * spacing, porosity = .38;
constexpr int count = width * rows;
struct Climate {
  double rainMmYear = 0, currentMS = 0, tideM = 0;
};
struct Crossing {
  int index;
  double distance;
};
struct Sample {
  float elevation, depth, change, discharge;
};
struct Point {
  double x, z;
};
struct Stats {
  double year, sinuosity, migration, landKm2, frontKm, sedimentM3, exportM3,
      errorM3, depth, velocity, incisionM3, upstreamStorageM3;
  int cutoffs;
  double flowM3S, runoffM3, coastalTransportM3, connectedLandKm2,
      connectedFrontKm;
};
class Basin {
  std::vector<double> initial, bed, deposit, visits, scar, diffusion, capacity,
      friction;
  std::array<std::vector<Crossing>, parcels> paths;
  Climate climate;
  double baseFlow, runoff = 0, littoral = 0;
  std::vector<int> crossings;
  std::vector<Point> course;
  std::vector<Sample> field;
  uint32_t state;
  double years = 0, delivery = 0, loss = 0, motion = 0, depth = 0, velocity = 0;
  double discharge, roughness, stored = 0, transportLimit = 0;

  int cutoffs = 0;
  double random();
  void route();
  void migrate();
  void transport(double bulk, bool reverseExchange);
  void raster();

public:
  explicit Basin(uint32_t seed = 17, double dischargeM3S = 1150,
                 double manning = .031, Climate forcing = {});
  void advance(double supply = 1., bool mobile = true,
               bool reverseExchange = false);
  double year() const { return years; }
  double cycles() const;
  Stats stats() const;
  const std::vector<Point> &channel() const { return course; }
  const std::vector<Sample> &map() const { return field; }
};
} // namespace basin
