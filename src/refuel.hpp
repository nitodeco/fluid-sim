#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace cryo {
struct Config {
  double volumeL = 216, sourceKg = 205, supplyKPa = 520, inletK = 80,
         initialKPa = 155, fillPct = 5, wallK = 128, capacityJK = 4500,
         conductanceWK = 9, heatW = 4, lineW = 6, areaMM2 = 7, valvePct = 75,
         targetPct = 90, limitKPa = 700, durationS = 1200, stepS = .05;
  void validate() const;
};
struct Boundary {
  double timeS, pressureKPa, temperatureK, valvePct;
  double measuredKgS = -1;
};
struct Case {
  Config config;
  std::vector<Boundary> commands;
};
Case readCase(const std::string &path);
struct State {
  double timeS, pressureKPa, temperatureK, wallK, liquidKg, vaporKg, fillPct,
      remainingKg, rateKgS, transferredKg, phaseKg, massErrorKg, energyErrorJ;
};
struct Properties {
  double pressure, liquidDensity, vaporDensity, liquidEnergy, vaporEnergy;
};
Properties nitrogen(double temperature);
double saturationK(double pressureKPa);
struct Inventory {
  double liquidKg, vaporKg, fillPct, temperatureK;
};
Inventory inventory(double volumeL, double pressureKPa, double totalKg);
class Transfer {
  Config config;
  double startMass, startEnergy, energy, supplied = 0;
  State now{};
  std::string stop;
  void integrate(double seconds, Boundary inlet);

public:
  explicit Transfer(const Config &);
  void advance(double seconds, Boundary inlet);
  const State &state() const { return now; }
  const std::string &stopped() const { return stop; }
  std::string status() const;
};
double number(std::string_view);
struct Run {
  Case scenario;
  Transfer model;
  Boundary inlet;
  size_t cursor = 0;
  explicit Run(Case spec);
  void apply();
  void until(double end);
  std::string status() const;
};
} // namespace cryo
