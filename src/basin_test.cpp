#include "basin.hpp"
#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
static void require(bool valid, const char *reason) {
  if (!valid)
    throw std::runtime_error(reason);
}
int main() try {
  basin::Basin evolving, locked, other(33), stagnant(17, 100, .015), reversed;
  require(evolving.channel().empty() && evolving.stats().landKm2 == 0,
          "Initial channel or delta");
  for (int i = 0; i < basin::coast * basin::width; i++)
    require(evolving.map()[i].depth ==
                    std::max(0.f, -evolving.map()[i].elevation) &&
                evolving.map()[i].change == 0,
            "Initial inundation");
  evolving.advance();
  reversed.advance(1, true, true);
  locked.advance(1, false);
  other.advance();
  stagnant.advance(0, false);
  auto start = evolving.stats();
  require(start.sinuosity > 1 && start.sinuosity < 1.05,
          "Implausible initial route");
  require(std::abs(start.velocity * start.depth * .8 * 250 - 1150) < 1e-8,
          "Continuity");
  const double sectionArea = 200 * start.depth;
  const double wettedPerimeter = 150 + 2 * std::hypot(50., start.depth);
  const auto &course = evolving.channel();
  double distance = 0;
  for (size_t i = 1; i < course.size(); ++i)
    distance += std::hypot(course[i].x - course[i - 1].x,
                           course[i].z - course[i - 1].z);
  const double manningFlow = sectionArea *
                             std::pow(sectionArea / wettedPerimeter, 2. / 3.) *
                             std::sqrt(27.5 / distance) / .031;
  require(std::abs(manningFlow - 1150) < 1e-6, "Normal flow residual");
  require(other.stats().sinuosity != start.sinuosity,
          "Terrain did not affect routing");
  require(stagnant.stats().sedimentM3 == 0, "Unrequested sediment supply");
  require(std::abs(stagnant.stats().errorM3) < 1e-5,
          "Unbalanced low discharge run");
  require(stagnant.stats().incisionM3 == 0 && stagnant.stats().landKm2 == 0,
          "Sediment moved below threshold without supply");
  stagnant.advance(1);
  auto blocked = stagnant.stats();
  require(blocked.upstreamStorageM3 == blocked.sedimentM3 &&
              blocked.migration == 0 && blocked.landKm2 == 0 &&
              std::abs(blocked.errorM3) < 1e-6,
          "Supply bypassed entrainment threshold");
  {
    basin::Basin control, east(17, 1150, .031, {950, .75, .8}),
        west(17, 1150, .031, {950, -.75, .8}), tide(17, 1150, .031, {0, 0, .8});
    double peak = 0, trough = 1e6;
    for (int k = 0; k < basin::stepsPerYear; k++) {
      east.advance();
      west.advance();
      tide.advance();
      auto flow = east.stats().flowM3S;
      peak = std::max(peak, flow);
      trough = std::min(trough, flow);
      control.advance();
    }
    double difference = 0;
    for (int i = basin::coast * basin::width; i < basin::count; i++)
      difference += std::abs(tide.map()[i].change - control.map()[i].change) *
                    basin::area;
    require(difference > 1 && std::abs(tide.stats().errorM3) < 1e-5,
            "Tidal redistribution");
    auto e = east.stats(), w = west.stats();
    require(std::abs(e.runoffM3 - 332500000) < 1e-5 && peak > trough &&
                trough > 1150,
            "Seasonal runoff budget");
    require(e.coastalTransportM3 > 0 && w.coastalTransportM3 < 0 &&
                std::abs(e.errorM3) < 1e-5 && std::abs(w.errorM3) < 1e-5,
            "Alongshore transport");
  }
  basin::Basin pulse;
  pulse.advance(10);
  auto loaded = pulse.stats();
  require(loaded.upstreamStorageM3 > 0 && loaded.incisionM3 == 0,
          "Excess feed incised an unformed channel");
  pulse.advance(0);
  auto released = pulse.stats();
  require(released.upstreamStorageM3 < loaded.upstreamStorageM3 &&
              released.sedimentM3 == loaded.sedimentM3 &&
              released.migration == 0 && std::abs(released.errorM3) < 1e-5,
          "Stored pulse did not drain conservatively");
  double maxStage = start.depth;
  for (int i = 1; i < 50 * basin::stepsPerYear; i++) {
    evolving.advance();
    locked.advance(1, false);
    reversed.advance(1, true, true);
    maxStage = std::max(maxStage, evolving.stats().depth);
  }
  for (int i = basin::coast * basin::width; i < basin::count; i++) {
    const auto &sample = evolving.map()[i];
    require(std::abs(sample.change - reversed.map()[i].change) < 1e-5,
            "Parcel exchange depends on order");
    require(sample.change >= 0 && sample.elevation <= maxStage + 1e-5,
            "Invalid mobile bed or deposition above inlet head");
  }
  auto fixed = locked.stats(), result = evolving.stats();
  require(fixed.sinuosity == start.sinuosity && fixed.migration == 0 &&
              result.migration > 0 && result.sinuosity != fixed.sinuosity,
          "Bank motion");
  require(result.landKm2 > 0 && result.incisionM3 > 0,
          "No deposition or incision");
  require(result.connectedLandKm2 > 0 &&
              result.connectedLandKm2 <= result.landKm2 &&
              result.connectedFrontKm > 0 &&
              result.connectedFrontKm <= result.frontKm,
          "Connected land measurement");
  double mass = 0;
  for (const auto &cell : evolving.map()) {
    require(std::isfinite(cell.elevation) && cell.depth >= 0 &&
                cell.discharge >= 0,
            "Nonphysical field");
    mass += cell.change * basin::area;
  }
  require(std::abs(mass + result.exportM3 - result.sedimentM3) < 1. &&
              std::abs(result.errorM3) < 1e-3,
          "Bulk volume balance");
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
