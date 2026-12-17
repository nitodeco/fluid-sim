#include "basin.hpp"
#include "flood.hpp"
#include <charconv>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string_view>
template <class T> T numeric(std::string_view input) {
  T n{};
  auto end = input.data() + input.size();
  auto parsed = std::from_chars(input.data(), end, n);
  if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(n))
    throw std::invalid_argument("Invalid number");
  return n;
}
int main(int argc, char **argv) try {
  int years = 3000;
  double eventSeconds = 0, storm = 0;
  unsigned seed = 17;
  double supply = 1, discharge = 1150, roughness = .031;
  basin::Climate climate;
  bool mobile = true;
  std::string raster;
  for (int i = 1; i < argc; i++) {
    std::string_view flag = argv[i];
    if (flag == "--help") {
      std::cout
          << "basin [--years 3000] [--seed 17] [--fixed-banks] [--supply 1] "
             "[--discharge 1150] [--manning 0.031] [--rain mm/year] [--current "
             "m/s] [--tide amplitude_m] [--event seconds --storm mm/hour] "
             "[--map final.csv]\n";
      return 0;
    }
    if (flag == "--fixed-banks") {
      mobile = false;
      continue;
    }
    if (++i >= argc)
      throw std::invalid_argument("Missing value");
    if (flag == "--years")
      years = numeric<int>(argv[i]);
    else if (flag == "--seed")
      seed = numeric<unsigned>(argv[i]);
    else if (flag == "--discharge")
      discharge = numeric<double>(argv[i]);
    else if (flag == "--manning")
      roughness = numeric<double>(argv[i]);
    else if (flag == "--supply")
      supply = numeric<double>(argv[i]);
    else if (flag == "--rain")
      climate.rainMmYear = numeric<double>(argv[i]);
    else if (flag == "--current")
      climate.currentMS = numeric<double>(argv[i]);
    else if (flag == "--tide")
      climate.tideM = numeric<double>(argv[i]);
    else if (flag == "--event")
      eventSeconds = numeric<double>(argv[i]);
    else if (flag == "--storm")
      storm = numeric<double>(argv[i]);
    else if (flag == "--map")
      raster = argv[i];
    else
      throw std::invalid_argument("Unknown flag");
  }
  if (years < 1 || years > 10000)
    throw std::invalid_argument("Expected 1 to 10000 years");
  if (eventSeconds < 0 || storm < 0 || storm > 500 ||
      (storm > 0 && eventSeconds == 0))
    throw std::invalid_argument("Use --storm 0..500 with --event seconds");
  basin::Basin model(seed, discharge, roughness, climate);
  std::cout << std::setprecision(12)
            << "year,sinuosity,cumulative_mean_bank_motion_m,new_land_km2,"
               "front_km,external_bulk_m3,export_bulk_m3,balance_error_m3,"
               "reference_normal_depth_m,mean_speed_m_s,net_incision_bulk_m3,"
               "upstream_storage_bulk_m3,cutoffs,flow_m3_s,runoff_m3,signed_"
               "coastal_transport_m3,connected_land_km2,connected_front_km\n";
  for (int i = 1; i <= years * basin::stepsPerYear; i++) {
    model.advance(supply, mobile);
    if (i != 1 && i % (50 * basin::stepsPerYear) &&
        i != years * basin::stepsPerYear)
      continue;
    auto s = model.stats();
    std::cout << s.year << ',' << s.sinuosity << ',' << s.migration << ','
              << s.landKm2 << ',' << s.frontKm << ',' << s.sedimentM3 << ','
              << s.exportM3 << ',' << s.errorM3 << ',' << s.depth << ','
              << s.velocity << ',' << s.incisionM3 << ',' << s.upstreamStorageM3
              << ',' << s.cutoffs << ',' << s.flowM3S << ',' << s.runoffM3
              << ',' << s.coastalTransportM3 << ',' << s.connectedLandKm2 << ','
              << s.connectedFrontKm << std::endl;
    if (!(std::abs(s.errorM3) < .01 && s.sinuosity >= .9999 && s.depth > 0 &&
          std::abs(s.velocity * s.depth * 200 - s.flowM3S) < 1e-6))
      throw std::runtime_error("Invalid hydraulic or sediment balance");
  }
  std::optional<basin::Flood> event;
  if (eventSeconds > 0) {
    event.emplace(model.map(), climate, storm, model.stats().flowM3S,
                  roughness);
    event->advance(eventSeconds);
    auto b = event->balance();
    std::cerr << std::setprecision(12) << "Event seconds " << b.seconds
              << " rainfall m3 " << b.rain << " inlet m3 " << b.inflow
              << " net ocean m3 " << b.ocean << " water residual m3 "
              << b.residual << '\n';
    if (!(std::abs(b.residual) < .01))
      throw std::runtime_error("Event water balance failed");
  }
  if (!raster.empty()) {
    std::ofstream out(raster);
    out << std::setprecision(12)
        << (event ? "east_m,downstream_m,bed_m,depth_m,bed_change_m,speed_m_s,"
                    "vx_m_s,vz_m_s\n"
                  : "east_m,downstream_m,bed_m,estimated_depth_m,bed_change_m,"
                    "activity_index\n");
    int i = 0;
    for (auto v : event ? event->map() : model.map()) {
      out << (i % basin::width + .5) * basin::spacing << ','
          << (i / basin::width + .5) * basin::spacing << ',' << v.elevation
          << ',' << v.depth << ',' << v.change << ',' << v.discharge;
      if (event) {
        auto w = event->water()[i];
        out << ',' << (w.h ? w.mx / w.h : 0) << ',' << (w.h ? w.mz / w.h : 0);
      }
      out << '\n';
      i++;
    }
    if (!out)
      throw std::runtime_error("Map write failed");
  }
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
