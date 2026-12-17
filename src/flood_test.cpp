#include "flood.hpp"
#include <iostream>
using namespace basin;
static void check(bool valid, const char *failure) {
  if (!valid)
    throw std::runtime_error(failure);
}
int main() try {
  constexpr int n = 101, lines = 6;
  std::vector<Sample> terrain(n * lines);
  for (int i = 0; i < n * lines; i++) {
    float bed = (i % n - 70) * .125f;
    terrain[i] = {bed, std::max(0.f, -bed), 0, 0};
  }
  Flood lake(terrain, {}, 0, 0, .031, n, lines, lines, 1);
  lake.advance(4);
  for (int i = 0; i < n * lines; i++) {
    auto w = lake.water()[i];
    check(w.h == terrain[i].depth && w.mx == 0 && w.mz == 0, "Lake at rest");
  }
  std::fill(terrain.begin(), terrain.end(), Sample{});
  Flood rain(terrain, {}, 36, 0, .031, n, lines, lines, 1);
  rain.advance(100);
  check(std::abs(rain.balance().rain - .606) < 1e-10 &&
            std::abs(rain.balance().residual) < 1e-10,
        "Rain budget");
  for (auto w : rain.water())
    check(std::abs(w.h - .001) < 1e-12, "Uniform rain");
  for (int i = 0; i < n * lines; i++)
    terrain[i].depth = i % n < 50 ? 1 : 0;
  Flood dam(terrain, {}, 0, 0, 0, n, lines, lines, 1);
  dam.advance(5);
  check(std::abs(dam.balance().residual) < 1e-10 && dam.water()[60].h > 0 &&
            dam.water()[60].mx > 0,
        "Dam break");
  check(std::abs(dam.water()[50].h - 4. / 9.) < .05, "Ritter fan at dam");
  std::fill(terrain.begin(), terrain.end(), Sample{-2, 2, 0, 0});
  Flood tide(terrain, {0, .3, 1}, 0, .25, .031, n, lines, 2, 10);
  tide.advance(60);
  auto b = tide.balance();
  check(b.inflow == 15 && std::abs(b.ocean) > .01 &&
            std::abs(b.residual) < 1e-7,
        "Marine exchange");
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
