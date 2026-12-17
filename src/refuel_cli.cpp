#include "refuel.hpp"
#include <array>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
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
template <size_t N>
static std::array<double, N> parseRow(const std::string &line) {
  std::array<double, N> sample{};
  std::string_view remaining = line;
  for (auto &value : sample) {
    auto comma = remaining.find(',');
    if ((comma == remaining.npos) != (&value == &sample.back()))
      throw std::invalid_argument("Wrong column count");
    value = number(remaining.substr(0, comma));
    if (comma != remaining.npos)
      remaining.remove_prefix(comma + 1);
  }

  return sample;
}
static void replay(const std::string &spec, const std::string &path) {
  auto scenario = readCase(spec);
  if (!scenario.commands.empty())
    throw std::invalid_argument(
        "Replay requires a case without valve commands");
  Run run(scenario);
  std::ifstream input(path);
  if (!input)
    throw std::runtime_error("Cannot open " + path);
  std::string line;
  size_t count = 0;
  double prior = -1, absoluteError = 0, priorMass = 0;
  bool loadCells = false;
  while (std::getline(input, line)) {
    if (line.ends_with('\r'))
      line.pop_back();
    if (++count == 1) {
      loadCells = line == "time_s,inlet_kpa,inlet_k,receiver_kg,receiver_kpa";
      if (!loadCells &&
          line != "time_s,inlet_kpa,inlet_k,flow_kg_s,receiver_kpa")
        throw std::invalid_argument(
            "Expected time_s,inlet_kpa,inlet_k,flow_kg_s,receiver_kpa");
      std::cout << "time_s,measured_kpa,predicted_kpa,error_kpa,fill_pct,wall_"
                   "k,transferred_kg,mass_error_kg,energy_error_j\n";
      continue;
    }
    try {
      auto [time, pressure, temperature, reading, observed] = parseRow<5>(line);
      if ((count == 2 && time != 0) || time <= prior ||
          time > scenario.config.durationS ||
          pressure < nitrogen(temperature).pressure * .001 ||
          temperature > 123.5 || pressure > 3000 || reading < 0 ||
          (!loadCells && reading > 1000) || observed <= 0)
        throw std::invalid_argument(
            "Invalid time, pressure, flow or inlet phase");
      if (loadCells && count > 2) {
        if (reading < priorMass)
          throw std::invalid_argument(
              "Receiver mass decreased during no-vent fill");
        run.inlet.measuredKgS = (reading - priorMass) / (time - prior);
      }
      run.until(time);
      auto &state = run.model.state();
      if (std::abs(time - state.timeS) > 1e-8 ||
          run.status().starts_with("outside"))
        throw std::runtime_error("Replay stopped early: " + run.status() +
                                 " at " + std::to_string(state.timeS) + " s");
      double error = state.pressureKPa - observed;
      if (count > 2)
        absoluteError += std::abs(error);
      std::cout << time << ',' << observed << ',' << state.pressureKPa << ','
                << error << ',' << state.fillPct << ',' << state.wallK << ','
                << state.transferredKg << ',' << state.massErrorKg << ','
                << state.energyErrorJ << '\n';
      run.inlet = {time, pressure, temperature, 100, loadCells ? 0 : reading};
      priorMass = reading;
      prior = time;
    } catch (const std::exception &e) {
      throw std::runtime_error(path + ":" + std::to_string(count) + ": " +
                               e.what());
    }
  }
  if (count < 3 || input.bad() || !std::cout)
    throw std::runtime_error("Need at least two measurements and valid I/O");
  std::cerr << "Pressure MAE excluding initial sample (kPa): "
            << absoluteError / (count - 2) << '\n';
}
static void audit(double volume, const std::string &path) {
  std::ifstream input(path);
  if (!input)
    throw std::runtime_error("Cannot open " + path);
  std::string line;
  size_t count = 0;
  double prior = -1, initial = 0, sourceStart = 0, lastMass = 0;
  while (std::getline(input, line)) {
    if (line.ends_with('\r'))
      line.pop_back();
    if (++count == 1) {
      if (line != "time_s,pressure_kpa,receiver_kg,source_kg")
        throw std::invalid_argument(
            "Expected time_s,pressure_kpa,receiver_kg,source_kg");
      std::cout
          << "time_s,pressure_kpa,saturation_k,liquid_kg,vapor_kg,fill_pct,"
             "received_kg,source_loss_kg,imbalance_kg,net_rate_kg_s\n";
      continue;
    }
    try {
      auto sample = parseRow<4>(line);
      auto [time, pressure, mass, source] = sample;
      if (time < 0 || time <= prior || source < 0)
        throw std::invalid_argument("Invalid timestamp or mass");
      if (count == 2) {
        initial = mass;
        sourceStart = source;
      }
      auto r = inventory(volume, pressure, mass);
      std::cout << time << ',' << pressure << ',' << r.temperatureK << ','
                << r.liquidKg << ',' << r.vaporKg << ',' << r.fillPct << ','
                << mass - initial << ',' << sourceStart - source << ','
                << (sourceStart - source) - (mass - initial) << ',';
      if (count > 2)
        std::cout << (mass - lastMass) / (time - prior);
      std::cout << '\n';
      prior = time;
      lastMass = mass;
    } catch (const std::exception &e) {
      throw std::runtime_error(path + ":" + std::to_string(count) + ": " +
                               e.what());
    }
  }
  if (count < 2 || input.bad() || !std::cout)
    throw std::runtime_error("Missing telemetry or I/O error");
}
int main(int argc, char **argv) try {
  std::cout << std::setprecision(12);
  std::string_view arg = argc > 1 ? argv[1] : "";
  if (arg == "--help") {
    std::cout << "refuel [CASE] [output_interval_s] > series.csv\nrefuel "
                 "--inventory volume_l absolute_kpa liquid_volume_pct\nrefuel "
                 "--replay CASE replay.csv\nrefuel --audit volume_l "
                 "measurements.csv\n";
    return 0;
  }
  if (arg == "--replay" && argc == 4) {
    replay(argv[2], argv[3]);
    return 0;
  }
  if (arg == "--audit" && argc == 4) {
    audit(number(argv[2]), argv[3]);
    return 0;
  }
  if (arg == "--inventory" && argc == 5) {
    double volume = number(argv[2]) * .001,
           temperature = saturationK(number(argv[3])),
           fraction = number(argv[4]) * .01;
    if (volume <= 0 || volume > 100 || fraction < 0 || fraction > 1)
      throw std::invalid_argument("Invalid volume or fill");
    auto fluid = nitrogen(temperature);
    double liquid = volume * fraction * fluid.liquidDensity,
           vapor = volume * (1 - fraction) * fluid.vaporDensity;
    std::cout << "temperature_k,liquid_kg,vapor_kg,total_kg\n"
              << temperature << ',' << liquid << ',' << vapor << ','
              << liquid + vapor << '\n';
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
