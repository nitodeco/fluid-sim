#include "refuel.hpp"
#include <cmath>
#include <iomanip>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string_view>
using namespace cryo;
static void print(const Run &run) {
  const auto &s = run.model.state();
  std::cout << s.timeS << ',' << run.status() << ',' << run.inlet.pressureKPa
            << ',' << run.inlet.temperatureK << ',' << run.inlet.valvePct << ','
            << s.pressureKPa << ',' << s.temperatureK << ',' << s.wallK << ','
            << s.fillPct << ',' << s.rateKgS << ',' << s.transferredKg << ','
            << s.remainingKg << ',' << s.liquidKg << ',' << s.vaporKg << ','
            << s.phaseKg << ',' << s.massErrorKg << ',' << s.energyErrorJ
            << '\n';
}
int main(int argc, char **argv) try {
  std::cout << std::setprecision(12);
  std::string_view arg = argc > 1 ? argv[1] : "";
  if (arg == "--help") {
    std::cout << "refuel [CASE] [output_interval_s] > series.csv\nrefuel "
                 "--inventory volume_l absolute_kpa liquid_volume_pct\n";
    return 0;
  }
  if (arg == "--inventory" && argc == 5) {
    Config c;
    c.volumeL = number(argv[2]);
    c.initialKPa = number(argv[3]);
    c.fillPct = number(argv[4]);
    c.targetPct = 99;
    c.limitKPa = 3000;
    Transfer tank(c);
    auto s = tank.state();
    std::cout << "temperature_k,liquid_kg,vapor_kg,total_kg\n"
              << s.temperatureK << ',' << s.liquidKg << ',' << s.vaporKg << ','
              << s.liquidKg + s.vaporKg << '\n';
    return 0;
  }
  if (argc > 3)
    throw std::invalid_argument("See refuel --help");
  Run run(readCase(std::string(arg)));
  double interval = argc == 3 ? number(argv[2]) : 1;
  if (interval < run.scenario.config.stepS || interval > 86400)
    throw std::invalid_argument(
        "Output interval must be between step_s and 86400");
  std::cout
      << "time_s,status,supply_kpa,inlet_k,valve_pct,pressure_kpa,fluid_k,wall_"
         "k,fill_pct,last_step_kg_s,transferred_kg,source_kg,liquid_kg,vapor_"
         "kg,net_evaporation_kg,mass_error_kg,energy_error_j\n";
  print(run);
  for (size_t i = 1;
       run.model.stopped().empty() &&
       run.model.state().timeS + 1e-9 < run.scenario.config.durationS;
       i++) {
    run.until(i * interval);
    print(run);
  }
  if (!std::cout)
    throw std::runtime_error("CSV write failed");
  return run.status().starts_with("outside") ? 2 : 0;
} catch (const std::exception &error) {
  std::cerr << error.what() << '\n';
  return 1;
}
