#include "flood.hpp"
#include <cmath>
#include <iostream>
#include <limits>
using namespace basin;
static void check(bool valid, const char *failure) {
  if (!valid)
    throw std::runtime_error(failure);
}
template <typename Fn>
static void checkThrowsInvalid(Fn &&fn, const char *msg) {
  try {
    fn();
  } catch (const std::invalid_argument &) {
    return;
  }
  throw std::runtime_error(msg);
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

  // Domain edge cases: nz == 1 (closed & open), minimum odd nx == 5, shore ==
  // 0, advance(0)
  {
    std::vector<Sample> row1(5, Sample{-1.5f, 1.5f, 0, 0});
    Flood open1d(row1, {0, .2, .5}, 20, 0, .031, 5, 1, 0, 10);
    open1d.advance(0);
    check(open1d.balance().seconds == 0 &&
              std::abs(open1d.balance().residual) < 1e-12,
          "Zero duration advance");
    open1d.advance(10);
    check(open1d.balance().rain == 0 && std::abs(open1d.balance().ocean) > 0 &&
              std::abs(open1d.balance().residual) < 1e-9,
          "1-row open ocean balance");

    std::vector<Sample> closed1d(5, Sample{0.f, 0.f, 0, 0});
    Flood land1d(closed1d, {}, 36, 5, .031, 5, 1, 1, 10);
    land1d.advance(10);
    check(std::abs(land1d.balance().inflow - 50.) < 1e-12 &&
              std::abs(land1d.balance().rain - .05) < 1e-12 &&
              land1d.balance().ocean == 0 &&
              std::abs(land1d.balance().residual) < 1e-9,
          "1-row closed land balance");

    std::vector<Sample> allOcean(15 * 8, Sample{-3.f, 3.f, 0, 0});
    Flood openAll(allOcean, {0, .4, .6}, 50, 0, .031, 15, 8, 0, 20);
    openAll.advance(15);
    check(openAll.balance().rain == 0 &&
              std::abs(openAll.balance().ocean) > 0 &&
              std::abs(openAll.balance().residual) < 1e-7,
          "All-ocean shore=0 balance");

    checkThrowsInvalid(
        [&]() { Flood bad(closed1d, {}, -1, 0, .031, 5, 1, 1, 10); },
        "Negative storm rejected");
    checkThrowsInvalid(
        [&]() {
          Flood bad(std::vector<Sample>(4), {}, 0, 0, .031, 4, 1, 1, 10);
        },
        "nx < 5 rejected");
    checkThrowsInvalid([&]() { land1d.advance(-1); },
                       "Negative duration rejected");
    checkThrowsInvalid(
        [&]() { land1d.advance(std::numeric_limits<double>::quiet_NaN()); },
        "NaN duration rejected");
  }

  // Multi-band parallel large domain (256x240 = 61,440 cells): lake at rest,
  // realistic sloped valley + river + coast storm/control balances,
  // determinism, and split vs combined advance equivalence.
  {
    constexpr int lnx = 256, lnz = 240, lshore = 160;
    constexpr double ldx = 50.0, larea = ldx * ldx;
    std::vector<Sample> basinMap(size_t(lnx) * lnz);
    for (int z = 0; z < lnz; z++) {
      double center = 128.0 + 18.0 * std::sin(z * 0.05);
      for (int x = 0; x < lnx; x++) {
        size_t i = size_t(z) * lnx + x;
        if (z < lshore) {
          double slope = (lshore - z) * 0.03;
          double dist = std::abs(x - center);
          double bed = slope + std::min(4.0, dist * 0.08);
          double depth = dist < 4.5 ? std::max(0.0, 2.5 - dist * 0.4) : 0.0;
          if (dist < 4.5)
            bed = slope - 1.5;
          basinMap[i] = {float(bed), float(depth), 0.f, 0.f};
        } else {
          double shelf = -0.5 - (z - lshore) * 0.15;
          basinMap[i] = {float(shelf), 0.f, 0.f, 0.f};
        }
      }
    }

    // Large parallel lake at rest across multiple row bands
    std::vector<Sample> bigLake(size_t(lnx) * lnz);
    for (int z = 0; z < lnz; z++) {
      for (int x = 0; x < lnx; x++) {
        float bed = float((x - 180) * 0.04 + (z - 120) * 0.03);
        bigLake[size_t(z) * lnx + x] = {bed, std::max(0.f, -bed), 0.f, 0.f};
      }
    }
    Flood parallelLake(bigLake, {}, 0, 0, .031, lnx, lnz, lnz, ldx);
    parallelLake.advance(10);
    for (size_t i = 0; i < bigLake.size(); i++) {
      auto w = parallelLake.water()[i];
      check(w.h == bigLake[i].depth && w.mx == 0 && w.mz == 0,
            "Parallel lake at rest");
    }

    // Large storm vs control balances + map/water consistency + determinism
    Climate forcing{0, 0.45, 0.8};
    Flood stormA(basinMap, forcing, 36, 1150, .031, lnx, lnz, lshore, ldx);
    Flood stormB(basinMap, forcing, 36, 1150, .031, lnx, lnz, lshore, ldx);
    Flood ctrl(basinMap, forcing, 0, 1150, .031, lnx, lnz, lshore, ldx);
    stormA.advance(30);
    stormB.advance(12);
    stormB.advance(18);
    ctrl.advance(30);

    auto ba = stormA.balance(), bb = stormB.balance(), bc = ctrl.balance();
    check(std::abs(ba.residual) < 1e-4 && std::abs(bb.residual) < 1e-4 &&
              std::abs(bc.residual) < 1e-4,
          "Parallel storm/control residual");
    check(std::abs(ba.seconds - 30.) < 1e-12 &&
              std::abs(bb.seconds - 30.) < 1e-12 &&
              std::abs(ba.inflow - 34500.) < 1e-9 &&
              std::abs(ba.rain - 36. / 3600000. * 30. * larea * lnx * lshore) <
                  1e-6,
          "Parallel storm forcing totals");

    long double dVol = 0;
    const auto &wa = stormA.water();
    const auto &wb = stormB.water();
    const auto &wc = ctrl.water();
    const auto &ma = stormA.map();
    for (size_t i = 0; i < wa.size(); i++) {
      check(wa[i].h >= 0 && std::isfinite(wa[i].h + wa[i].mx + wa[i].mz),
            "Parallel storm finite");
      check(wc[i].h >= 0 && std::isfinite(wc[i].h + wc[i].mx + wc[i].mz),
            "Parallel control finite");
      check(ma[i].depth == float(wa[i].h), "Map depth synced with water");
      double expectedSpd =
          wa[i].h > 1e-7
              ? std::sqrt(wa[i].mx * wa[i].mx + wa[i].mz * wa[i].mz) / wa[i].h
              : 0.;
      check(std::abs(ma[i].discharge - float(expectedSpd)) <= 1e-5f,
            "Map speed synced with water");
      // Split advance clamps one intermediate dt at t=12s when CFL dt < 1s
      check(std::abs(wa[i].h - wb[i].h) < 1e-2, "Split CFL advance close");
      dVol += (wa[i].h - wc[i].h) * larea;
    }
    double dOcean = ba.ocean - bc.ocean;
    check(std::abs(double(dVol) - ba.rain - dOcean) < 1e-4,
          "Parallel storm vs control differential balance");

    // Exact split advance equivalence when dt == 1.0s (shallower domain)
    std::vector<Sample> shallow = basinMap;
    for (auto &s : shallow)
      s.elevation = std::max(s.elevation, -6.f);
    Flood splitOne(shallow, forcing, 36, 1150, .031, lnx, lnz, lshore, ldx);
    Flood splitTwo(shallow, forcing, 36, 1150, .031, lnx, lnz, lshore, ldx);
    splitOne.advance(12);
    splitTwo.advance(5);
    splitTwo.advance(7);
    for (size_t i = 0; i < shallow.size(); i++) {
      auto u = splitOne.water()[i], v = splitTwo.water()[i];
      check(u.h == v.h && u.mx == v.mx && u.mz == v.mz,
            "Exact split advance equivalence");
    }

    // Verify deterministic parallel results across identical runs
    Flood stormC(basinMap, forcing, 36, 1150, .031, lnx, lnz, lshore, ldx);
    stormC.advance(30);
    auto bc2 = stormC.balance();
    check(ba.ocean == bc2.ocean && ba.residual == bc2.residual,
          "Parallel balance determinism");
    for (size_t i = 0; i < wa.size(); i++) {
      auto w2 = stormC.water()[i];
      check(wa[i].h == w2.h && wa[i].mx == w2.mx && wa[i].mz == w2.mz,
            "Parallel state determinism");
    }
  }
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
