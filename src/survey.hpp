#pragma once
#include "basin.hpp"
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <string>
namespace basin {
inline std::vector<Sample> readSurvey(const std::string &path) {
  std::ifstream input(path);
  std::string header;
  std::getline(input, header);
  if (header !=
      "east_m,downstream_m,bed_m,estimated_depth_m,bed_change_m,activity_index")
    throw std::runtime_error("Expected a basin --map morphology survey");
  std::vector<Sample> cells(count);
  for (int i = 0; i < count; i++) {
    struct {
      double elevation, depth, change, discharge;
    } cell;
    double east, down;
    char a, b, c, d, e;
    if (!(input >> east >> a >> down >> b >> cell.elevation >> c >>
          cell.depth >> d >> cell.change >> e >> cell.discharge) ||
        a != ',' || b != ',' || c != ',' || d != ',' || e != ',' ||
        east != (i % width + .5) * spacing ||
        down != (i / width + .5) * spacing ||
        !std::isfinite(cell.elevation + cell.depth + cell.change +
                       cell.discharge) ||
        std::abs(cell.elevation) > 10000 || cell.depth > 10000 ||
        std::abs(cell.change) > 10000 || cell.discharge > 10000 ||
        cell.depth < 0 || cell.discharge < 0)
      throw std::runtime_error("Invalid survey values or incompatible grid");
    cells[i] = {float(cell.elevation), float(cell.depth), float(cell.change),
                float(cell.discharge)};
  }
  input >> std::ws;
  if (!input.eof())
    throw std::runtime_error("Unexpected extra survey cells");
  return cells;
}
} // namespace basin
