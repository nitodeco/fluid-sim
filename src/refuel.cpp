#include "refuel.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
namespace cryo {
constexpr Properties table[] = {
#include "nitrogen.inc"
};
static_assert(std::size(table) == 241);
Properties nitrogen(double temperature) {
  if (!(temperature >= 65 && temperature <= 125))
    throw std::domain_error("Nitrogen outside 65-125 K property table");
  double index = (temperature - 65) * 4;
  int lo = std::min(int(index), 239);
  auto a = table[lo], b = table[lo + 1];
  double f = index - lo;
  return {std::lerp(a.pressure, b.pressure, f),
          std::lerp(a.liquidDensity, b.liquidDensity, f),
          std::lerp(a.vaporDensity, b.vaporDensity, f),
          std::lerp(a.liquidEnergy, b.liquidEnergy, f),
          std::lerp(a.vaporEnergy, b.vaporEnergy, f)};
}
double saturationK(double pressureKPa) {
  double p = pressureKPa * 1000;
  if (!(p >= table[0].pressure && p <= table[240].pressure))
    throw std::domain_error(
        "Initial pressure outside nitrogen saturation table");
  auto hi = std::lower_bound(
      table + 1, table + 241, p,
      [](Properties row, double pressure) { return row.pressure < pressure; });
  return 65 + .25 * (hi - table - 1 +
                     (p - hi[-1].pressure) / (hi->pressure - hi[-1].pressure));
}
void Config::validate() const {
  saturationK(initialKPa);
  if (!(volumeL >= .1 && volumeL <= 1e5 && sourceKg > 0 && sourceKg <= 1e5 &&
        inletK <= 123.5 && supplyKPa >= nitrogen(inletK).pressure * .001 &&
        supplyKPa <= 3000 && fillPct > 0 && fillPct < targetPct &&
        targetPct <= 99 && wallK >= 65 && wallK <= 350 && capacityJK > 0 &&
        capacityJK <= 1e8 && conductanceWK >= 0 && conductanceWK <= 1e6 &&
        heatW >= 0 && heatW <= 1e6 && lineW >= 0 && lineW <= 1e6 &&
        areaMM2 > 0 && areaMM2 <= 10000 && valvePct >= 0 && valvePct <= 100 &&
        limitKPa > initialKPa && limitKPa <= 3000 && durationS > 0 &&
        durationS <= 86400 && stepS >= .0001 && stepS <= 1 &&
        durationS / stepS <= 2e7 && stepS * conductanceWK <= .2 * capacityJK))
    throw std::invalid_argument(
        "Invalid transfer parameters, inlet phase or step size (see README)");
}
Transfer::Transfer(const Config &c) : config(c) {
  c.validate();
  now.pressureKPa = c.initialKPa;
  now.temperatureK = saturationK(c.initialKPa);
  auto n = nitrogen(now.temperatureK);
  now.wallK = c.wallK;
  now.fillPct = c.fillPct;
  now.remainingKg = c.sourceKg;
  now.liquidKg = n.liquidDensity * c.volumeL * .001 * c.fillPct * .01;
  now.vaporKg = n.vaporDensity * c.volumeL * .001 * (1 - c.fillPct * .01);
  startMass = now.liquidKg + now.vaporKg;
  energy = now.liquidKg * n.liquidEnergy + now.vaporKg * n.vaporEnergy;
  startEnergy = energy + c.capacityJK * c.wallK;
}
struct Phase {
  double liquid, vapor, energy;
};
static Phase split(double mass, double volume, Properties n) {
  double liquid =
      (mass - volume * n.vaporDensity) / (1 - n.vaporDensity / n.liquidDensity);
  return {liquid, mass - liquid,
          liquid * n.liquidEnergy + (mass - liquid) * n.vaporEnergy};
}
Inventory inventory(double volumeL, double pressureKPa, double totalKg) {
  if (!(volumeL > 0 && volumeL <= 1e5 && totalKg > 0))
    throw std::invalid_argument("Invalid tank inventory");
  double temperature = saturationK(pressureKPa);
  auto n = nitrogen(temperature);
  auto phase = split(totalKg, volumeL * .001, n);
  if (phase.liquid < 0 || phase.vapor < 0)
    throw std::domain_error(
        "Mass and pressure inconsistent with a saturated mixture");
  return {phase.liquid, phase.vapor,
          100 * phase.liquid / (n.liquidDensity * volumeL * .001), temperature};
}
struct Liquid {
  double density, enthalpy;
};
static Liquid supply(Boundary inlet) {
  static constexpr Liquid samples[] = {
#include "inlet.inc"
  };
  static_assert(std::size(samples) == 235 * 17);
  double saturation = nitrogen(inlet.temperatureK).pressure;
  double column = std::clamp(16 * (1000 * inlet.pressureKPa - saturation) /
                                 (3e6 - saturation),
                             0., 16.);
  double row = 4 * (inlet.temperatureK - 65);
  int base = std::min(int(row), 233), offset = std::min(int(column), 15);
  auto interpolate = [](Liquid a, Liquid b, double weight) {
    return Liquid{std::lerp(a.density, b.density, weight),
                  std::lerp(a.enthalpy, b.enthalpy, weight)};
  };
  auto at = [&](int index) {
    int i = index * 17 + offset;
    return interpolate(samples[i], samples[i + 1], column - offset);
  };
  return interpolate(at(base), at(base + 1), row - base);
}
void Transfer::advance(double seconds, Boundary inlet) {
  if (!stop.empty())
    return;
  Transfer trial = *this;
  trial.integrate(seconds, inlet);
  if (seconds > 1e-8 &&
      ((!trial.stop.empty() && trial.stop != "depleted") ||
       std::abs(trial.now.temperatureK - now.temperatureK) > .15 ||
       std::abs(trial.now.fillPct - now.fillPct) > .4 ||
       (inlet.measuredKgS < 0 && now.pressureKPa < inlet.pressureKPa &&
        trial.now.pressureKPa > inlet.pressureKPa))) {
    advance(.5 * seconds, inlet);
    advance(.5 * seconds, inlet);
    return;
  }
  *this = std::move(trial);
}
void Transfer::integrate(double seconds, Boundary inlet) {
  if (!stop.empty())
    return;
  auto n = nitrogen(inlet.temperatureK);
  if (!(seconds > 0 && seconds <= config.stepS * 1.000001 &&
        inlet.pressureKPa >= n.pressure * .001 && inlet.pressureKPa <= 3000 &&
        inlet.temperatureK <= 123.5 &&
        (inlet.measuredKgS == -1 ||
         (inlet.measuredKgS >= 0 && inlet.measuredKgS <= 1000)) &&
        inlet.valvePct >= 0 && inlet.valvePct <= 100))
    throw std::invalid_argument("Invalid time step or liquid supply boundary");
  auto &c = config;
  double dp = 1000 * std::max(0., inlet.pressureKPa - now.pressureKPa);
  auto liquid = supply(inlet);
  double rate = inlet.measuredKgS >= 0
                    ? inlet.measuredKgS
                    : c.areaMM2 * 1e-6 * inlet.valvePct * .01 *
                          std::sqrt(2 * liquid.density * dp);
  double dt = rate > 0 ? std::min(seconds, now.remainingKg / rate) : seconds;
  const double volume = c.volumeL * .001;
  // Rigid receiver: inlet enthalpy includes flow work. The line deposits
  // heat only while flowing. Positive wall flux heats the nitrogen.
  double h = liquid.enthalpy;
  double power = rate * h + (rate > 0 ? c.lineW : 0);
  double wallFlux = c.conductanceWK * (now.wallK - now.temperatureK);
  double mass = startMass + now.transferredKg + rate * dt;
  double target = energy + dt * (power + wallFlux);
  // Restrict the energy inversion to the physical two-phase interval.
  double low = 65, high = 125;
  if (mass <= 0 || split(mass, volume, nitrogen(low)).energy > target) {
    stop = "outside_table";
    return;
  }
  for (int i = 0; i < 42; i++) {
    double mid = .5 * (low + high);
    auto state = split(mass, volume, nitrogen(mid));
    if (state.liquid < 0 || state.vapor < 0 || state.energy > target)
      high = mid;
    else
      low = mid;
  }
  double temp = .5 * (low + high);
  auto fluid = nitrogen(temp);
  auto state = split(mass, volume, fluid);
  if (state.liquid <= 0 || state.vapor <= 0 ||
      std::abs(state.energy - target) > 1e-4) {
    stop = "outside_two_phase_domain";
    return;
  }
  now.timeS += dt;
  now.transferredKg += dt * rate;
  now.remainingKg = std::max(0., c.sourceKg - now.transferredKg);
  now.rateKgS = rate;
  now.phaseKg += state.vapor - now.vaporKg;
  now.liquidKg = state.liquid;
  now.vaporKg = state.vapor;
  now.temperatureK = temp;
  now.pressureKPa = fluid.pressure * .001;
  now.fillPct = 100 * state.liquid / (volume * fluid.liquidDensity);
  now.wallK += dt * (c.heatW - wallFlux) / c.capacityJK;
  energy = target;
  supplied += dt * (power + c.heatW);
  now.massErrorKg =
      state.liquid + state.vapor + now.remainingKg - startMass - c.sourceKg;
  now.energyErrorJ =
      state.energy + now.wallK * c.capacityJK - startEnergy - supplied;
  if (now.pressureKPa >= c.limitKPa)
    stop = "pressure_limit";
  else if (now.fillPct >= c.targetPct)
    stop = "target";
  else if (now.remainingKg < 1e-10)
    stop = "depleted";
}
std::string Transfer::status() const {
  if (!stop.empty())
    return stop;
  return now.rateKgS > 0 ? "flowing" : "no_flow";
}
} // namespace cryo
