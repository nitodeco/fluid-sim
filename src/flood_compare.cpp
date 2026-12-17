#include "flood.hpp"
#include "survey.hpp"
#include <charconv>
#include <iomanip>
#include <iostream>

static double number(std::string_view input, double lo, double hi) {
  double value = 0;
  auto end = input.data() + input.size();
  auto parsed = std::from_chars(input.data(), end, value);
  if (parsed.ec != std::errc{} || parsed.ptr != end ||
      !(value >= lo && value <= hi))
    throw std::invalid_argument("Invalid forcing or duration");
  return value;
}
int main(int argc, char **argv) try {
  if (argc != 7)
    throw std::invalid_argument("flood_compare survey.csv seconds storm_mm_h "
                                "inlet_m3_s current_m_s tide_m");
  auto survey = basin::readSurvey(argv[1]);
  double duration = number(argv[2], 1, 86400), rain = number(argv[3], 0, 500),
         flow = number(argv[4], 0, 10000);
  basin::Climate forcing{0, number(argv[5], -2, 2), number(argv[6], 0, 4)};
  basin::Flood storm(survey, forcing, rain, flow),
      control(survey, forcing, 0, flow);
  std::cout << std::setprecision(12)
            << "seconds,rain_m3,additional_storage_m3,additional_ocean_input_"
               "m3,max_depth_increase_m,area_increase_over_10mm_km2,storm_"
               "residual_m3,control_residual_m3\n";
  while (storm.balance().seconds < duration) {
    double seconds = std::min(duration - storm.balance().seconds, 60.);
    storm.advance(seconds);
    control.advance(seconds);
    auto a = storm.balance(), b = control.balance();
    double volume = 0, peak = 0, area = 0;
    for (int i = 0; i < basin::count; i++) {
      double difference = storm.water()[i].h - control.water()[i].h;
      volume += difference * basin::area;
      peak = std::max(peak, difference);
      if (difference > .01)
        area += basin::area;
    }
    double exchange = a.ocean - b.ocean;
    if (!(std::abs(volume - a.rain - exchange) < .01 &&
          std::abs(a.residual) < .01 && std::abs(b.residual) < .01))
      throw std::runtime_error("Storm or control failed water balance");
    std::cout << a.seconds << ',' << a.rain << ',' << volume << ',' << exchange
              << ',' << peak << ',' << area / 1.e6 << ',' << a.residual << ','
              << b.residual << std::endl;
  }
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
