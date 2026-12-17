#include "refuel_display.hpp"
#include <cmath>
#include <iostream>
#include <stdexcept>
using namespace cryo;
void require(bool condition, const char *message) {
  if (!condition)
    throw std::runtime_error(message);
}
int main(int argc, char **argv) try {
  require(argc == 3, "Missing cases");
  require(std::abs(saturationK(101.325) - 77.355) < .002,
          "Normal boiling point");
  require(std::abs(nitrogen(77.355).liquidDensity - 806.1) < .25, "Density");
  Run baseline(readCase(argv[1]));
  baseline.until(4);
  require(baseline.model.state().transferredKg == 0 &&
              baseline.model.state().pressureKPa > 155,
          "Closed valve heat transfer");
  baseline.until(240);
  auto held = baseline.model.state().transferredKg;
  baseline.until(280);
  require(held == baseline.model.state().transferredKg, "Schedule");
  baseline.until(1200);
  auto result = baseline.model.state();
  require(baseline.status() == "target" &&
              std::abs(result.massErrorKg) < 1e-8 &&
              std::abs(result.energyErrorJ) < 1e-3,
          "Mass or energy balance");
  auto fine = baseline.scenario;
  fine.config.stepS *= .5;
  Run refined(fine);
  refined.until(1200);
  require(std::abs(refined.model.state().timeS - result.timeS) < .1 &&
              std::abs(refined.model.state().pressureKPa - result.pressureKPa) <
                  .02,
          "Step convergence");
  Run stall(readCase(argv[2]));
  stall.until(80);
  require(stall.status() == "stalled", "Expected stall");
  stall.until(180);
  require(stall.model.state().rateKgS > 0, "Expected recovery");
  auto initial = inventory(216, 155, 9.92);
  require(std::abs(initial.fillPct - 5.0008) < .0001 &&
              std::abs(initial.liquidKg + initial.vaporKg - 9.92) < 1e-10,
          "Inventory inversion");
  Panel fast(baseline.scenario), slow(baseline.scenario);
  fast.advance(10);
  slow.speed = 5;
  for (int frame = 0; frame < 2400; frame++)
    slow.advance(1. / 60);
  require(std::abs(fast.run.model.state().transferredKg -
                   slow.run.model.state().transferredKg) < 1e-8,
          "Playback cadence");
  Case small;
  small.config.volumeL = .1;
  small.config.targetPct = 6;
  small.config.areaMM2 = 100;
  Run quick(small);
  quick.until(1);
  require(quick.status() == "target" && quick.model.state().fillPct < 6.001,
          "Target overshoot");
  Case test;
  test.config.sourceKg = .001;
  Run depleted(test);
  depleted.until(1);
  require(depleted.status() == "depleted" &&
              depleted.model.state().remainingKg < 1e-9,
          "Source limit");
  test = Case{};
  test.config.limitKPa = 155.03;
  test.config.valvePct = 0;
  Run trip(test);
  trip.until(1);
  require(trip.status() == "pressure_limit", "Pressure limit");
  test = Case{};
  test.config.inletK = 120;
  try {
    Run invalid(test);
  } catch (const std::invalid_argument &) {
    return 0;
  }
  throw std::runtime_error("Accepted gaseous inlet");
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
