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
  basin::Basin evolving, locked, other(33), stagnant(17, 100, .08);
  require(evolving.channel().empty() && evolving.stats().landKm2 == 0,
          "Initial channel or delta");
  for (int i = 0; i < basin::coast * basin::width; i++)
    require(evolving.map()[i].depth ==
                    std::max(0.f, -evolving.map()[i].elevation) &&
                evolving.map()[i].change == 0,
            "Initial inundation");
  evolving.advance();
  locked.advance(1, false);
  other.advance();
  stagnant.advance(0, false);
  auto start = evolving.stats();
  require(start.sinuosity > 1 && start.sinuosity < 1.05,
          "Implausible initial route");
  require(std::abs(start.velocity * start.depth * .8 * 250 - 1150) < 1e-8,
          "Continuity");
  require(other.stats().sinuosity != start.sinuosity,
          "Terrain did not affect routing");
  require(stagnant.stats().sedimentM3 == 0, "Unrequested sediment supply");
  require(std::abs(stagnant.stats().errorM3) < 1e-5,
          "Unbalanced low discharge run");
  for (int i = 1; i < 100; i++) {
    evolving.advance();
    locked.advance(1, false);
  }
  auto fixed = locked.stats(), result = evolving.stats();
  require(fixed.sinuosity == start.sinuosity && fixed.migration == 0 &&
              result.migration > 0 && result.sinuosity != fixed.sinuosity,
          "Bank motion");
  require(result.landKm2 > 0 && result.incisionM3 > 0,
          "No deposition or incision");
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
