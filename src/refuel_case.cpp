#include "refuel.hpp"
#include <charconv>
#include <cmath>
#include <fstream>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>

namespace cryo {
double number(std::string_view input) {
  double value;
  auto end = input.data() + input.size();
  auto parsed = std::from_chars(input.data(), end, value);
  if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(value))
    throw std::invalid_argument("Invalid number: " + std::string(input));
  return value;
}
static const std::map<std::string, double Config::*> fields = {
    {"volume_l", &Config::volumeL},
    {"source_kg", &Config::sourceKg},
    {"supply_kpa", &Config::supplyKPa},
    {"inlet_k", &Config::inletK},
    {"initial_kpa", &Config::initialKPa},
    {"fill_pct", &Config::fillPct},
    {"wall_k", &Config::wallK},
    {"capacity_j_k", &Config::capacityJK},
    {"conductance_w_k", &Config::conductanceWK},
    {"heat_w", &Config::heatW},
    {"line_w", &Config::lineW},
    {"area_mm2", &Config::areaMM2},
    {"valve_pct", &Config::valvePct},
    {"target_pct", &Config::targetPct},
    {"limit_kpa", &Config::limitKPa},
    {"duration_s", &Config::durationS},
    {"step_s", &Config::stepS}};
Case readCase(const std::string &path) {
  Case run;
  if (path.empty())
    return run;
  std::ifstream file(path);
  if (!file)
    throw std::runtime_error("Cannot open " + path);
  std::set<std::string> seen;
  size_t lineNumber = 0;
  try {
    for (std::string line; std::getline(file, line);) {
      ++lineNumber;
      line = line.substr(0, line.find('#'));
      line.erase(line.find_last_not_of(" \t\r") + 1);
      if (line.empty())
        continue;
      auto sep = line.find('=');
      if (sep == std::string::npos)
        throw std::runtime_error("Expected key=value");
      auto key = line.substr(0, sep), arg = line.substr(sep + 1);
      if (key == "command") {
        auto next = [&]() {
          auto comma = arg.find(',');
          if (comma == std::string::npos)
            throw std::runtime_error(
                "Expected command=time_s,supply_kpa,inlet_k,valve_pct");
          double result = number(arg.substr(0, comma));
          arg.erase(0, comma + 1);
          return result;
        };
        Boundary cmd{next(), next(), next(), number(arg)};
        if (cmd.timeS < 0 || cmd.temperatureK > 123.5 ||
            (!run.commands.empty() && cmd.timeS <= run.commands.back().timeS) ||
            cmd.pressureKPa < nitrogen(cmd.temperatureK).pressure * .001 ||
            cmd.pressureKPa > 3000 || cmd.valvePct < 0 || cmd.valvePct > 100)
          throw std::runtime_error("Invalid command or time order");
        run.commands.push_back(cmd);
      } else {
        if (!fields.contains(key) || !seen.insert(key).second)
          throw std::runtime_error("Unknown or repeated field " + key);
        run.config.*fields.at(key) = number(arg);
      }
    }
    if (file.bad())
      throw std::runtime_error("Read failure");
    run.config.validate();
    if (!run.commands.empty() &&
        run.commands.back().timeS >= run.config.durationS)
      throw std::runtime_error("Command outside run duration");
  } catch (const std::exception &e) {
    throw std::runtime_error(path + ":" + std::to_string(lineNumber) + ": " +
                             e.what());
  }
  return run;
}
Run::Run(Case spec)
    : scenario(std::move(spec)), model(scenario.config),
      inlet{0, scenario.config.supplyKPa, scenario.config.inletK,
            scenario.config.valvePct} {
  apply();
}
void Run::apply() {
  while (cursor < scenario.commands.size() &&
         scenario.commands[cursor].timeS <= model.state().timeS + 1e-9)
    inlet = scenario.commands[cursor++];
}
void Run::until(double end) {
  const auto &c = scenario.config;
  end = std::min(end, c.durationS);
  while (model.stopped().empty() && model.state().timeS + 1e-9 < end) {
    double next = cursor < scenario.commands.size()
                      ? std::min(end, scenario.commands[cursor].timeS)
                      : end;
    model.advance(std::min(c.stepS, next - model.state().timeS), inlet);
    apply();
  }
}
std::string Run::status() const {
  if (!model.stopped().empty())
    return model.stopped();
  if (model.state().timeS + 1e-9 >= scenario.config.durationS)
    return "duration";
  if (!inlet.valvePct)
    return "closed";
  if (inlet.pressureKPa <= model.state().pressureKPa)
    return "stalled";
  return "flowing";
}
} // namespace cryo
