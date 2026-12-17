#pragma once
#include "basin.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace basin {
struct Water {
  double h = 0, mx = 0, mz = 0;
};
struct EventBalance {
  double seconds = 0, rain = 0, inflow = 0, ocean = 0, residual = 0;
};
class Flood {
  static constexpr double gravity = 9.81;
  int nx, nz, shore;
  double dx, rainRate, flow, manning, initialVolume;
  Climate climate;
  std::vector<Sample> surface;
  std::vector<Water> state, next;
  EventBalance budget;
  double volume() const {
    long double sum = 0;
    for (auto w : state)
      sum += w.h;
    return double(sum) * dx * dx;
  }
  static double inverse(double depth) {
    return depth > 1.e-7 ? 1. / depth : 0.;
  }
  // Hydrostatic reconstruction with local Lax-Friedrichs flux. Subtract the
  // cell's own hydrostatic pressure on each face so a level lake stays at rest.
  void face(int left, int right, bool alongZ, double ratio, double sea) {
    bool exterior = left < 0 || right < 0;
    int inside = left < 0 ? right : left;
    bool open = exterior && inside / nx >= shore;
    double a = surface[left < 0 ? inside : left].elevation,
           b = surface[right < 0 ? inside : right].elevation;
    Water l = state[left < 0 ? inside : left],
          r = state[right < 0 ? inside : right];
    if (exterior) {
      auto &ghost = left < 0 ? l : r;
      if (open) {
        double h = std::max(0., sea - a);
        ghost = {h, h * climate.currentMS, 0};
      } else if (alongZ)
        ghost.mz *= -1;
      else
        ghost.mx *= -1;
    }
    if (l.h == 0 && r.h == 0)
      return;
    double crest = std::max(a, b);
    double hl = std::max(0., l.h + (a - crest)),
           hr = std::max(0., r.h + (b - crest));
    double ul = l.mx * inverse(l.h), vl = l.mz * inverse(l.h),
           ur = r.mx * inverse(r.h), vr = r.mz * inverse(r.h);
    double un = alongZ ? vl : ul, vn = alongZ ? vr : ur;
    double wave = std::max(std::abs(un) + std::sqrt(gravity * hl),
                           std::abs(vn) + std::sqrt(gravity * hr));
    double outgoing = .5 * ratio * hl * (un + wave),
           incoming = .5 * ratio * hr * (vn - wave);
    double mass = outgoing + incoming;
    double mx = outgoing * ul + incoming * ur,
           mz = outgoing * vl + incoming * vr;
    double pressure = .25 * gravity * ratio * (hl * hl - hr * hr);
    if (left >= 0) {
      auto &w = next[left];
      w.h -= mass;
      w.mx -= mx;
      w.mz -= mz;
      (alongZ ? w.mz : w.mx) += pressure;
    }
    if (right >= 0) {
      auto &w = next[right];
      w.h += mass;
      w.mx += mx;
      w.mz += mz;
      (alongZ ? w.mz : w.mx) += pressure;
    }
    if (open)
      budget.ocean += (left < 0 ? mass : -mass) * dx * dx;
  }

public:
  Flood(const std::vector<Sample> &terrain, Climate forcing, double stormMmHour,
        double inlet, double roughness = .031, int columns = width,
        int lines = rows, int shoreRow = coast, double spacingM = spacing)
      : nx(columns), nz(lines), shore(shoreRow), dx(spacingM),
        rainRate(stormMmHour / 3600000.), flow(inlet), manning(roughness),
        climate(forcing), surface(terrain), state(terrain.size()),
        next(terrain.size()) {
    if (!(nx >= 5 && nz > 0 && shore >= 0 && shore <= nz && dx > 0 &&
          terrain.size() == size_t(nx) * nz && stormMmHour >= 0 &&
          stormMmHour <= 500 && inlet >= 0))
      throw std::invalid_argument(
          "Invalid flood domain or storm (0..500 mm/h)");
    for (int i = 0; i < nx * nz; i++) {
      auto &v = surface[i];
      double h = i / nx >= shore ? std::max(0., -double(v.elevation)) : v.depth;
      state[i] = {h, i / nx >= shore ? h * climate.currentMS : 0., 0};
      v.depth = float(h);
      v.discharge = float(std::abs(state[i].mx) * inverse(h));
    }
    initialVolume = volume();
  }
  void advance(double duration) {
    if (!(duration >= 0 && std::isfinite(duration)))
      throw std::invalid_argument("Invalid event duration");
    double end = budget.seconds + duration;
    while (budget.seconds < end) {
      double speed =
          std::abs(climate.currentMS) + std::sqrt(gravity * climate.tideM);
      for (auto w : state)
        speed = std::max(speed, std::max(std::abs(w.mx), std::abs(w.mz)) *
                                        inverse(w.h) +
                                    std::sqrt(gravity * w.h));
      double dt =
          std::min({end - budget.seconds, 1., .22 * dx / std::max(.01, speed)});
      double sea = climate.tideM *
                   std::sin(6.283185307179586 * (budget.seconds + .5 * dt) /
                            (12.4206 * 3600));
      next = state;
      for (int z = 0; z < nz; z++) {
        int row = z * nx;
        face(-1, row, false, dt / dx, sea);
        for (int x = 0; x < nx; x++) {
          int i = row + x;
          face(i, x == nx - 1 ? -1 : i + 1, false, dt / dx, sea);
          if (z == 0)
            face(-1, i, true, dt / dx, sea);
          face(i, z == nz - 1 ? -1 : i + nx, true, dt / dx, sea);
        }
      }
      int inletCells = std::clamp(int(std::round(250. / dx)), 1, nx);
      for (int k = 0; k < inletCells; k++)
        next[(nx - inletCells + 1) / 2 + k].h +=
            flow * dt / (dx * dx * inletCells);
      budget.inflow += flow * dt;
      budget.rain += rainRate * dt * dx * dx * nx * shore;
      for (int i = 0; i < nx * nz; i++) {
        auto &w = next[i];
        if (i < shore * nx)
          w.h += rainRate * dt;
        if (!(w.h >= 0 && std::isfinite(w.h + w.mx + w.mz)))
          throw std::runtime_error("Invalid flood state");
        if (w.h <= 1.e-7) {
          w.mx = 0;
          w.mz = 0;
        } else {
          double friction = 1. + dt * gravity * manning * manning *
                                     std::sqrt(w.mx * w.mx + w.mz * w.mz) /
                                     (w.h * w.h * std::cbrt(w.h));
          w.mx /= friction;
          w.mz /= friction;
        }
      }
      state.swap(next);
      budget.seconds += dt;
    }
    budget.residual =
        volume() - initialVolume - budget.inflow - budget.rain - budget.ocean;
    for (int i = 0; i < nx * nz; i++) {
      auto w = state[i];
      surface[i].depth = float(w.h);
      surface[i].discharge =
          float(std::sqrt(w.mx * w.mx + w.mz * w.mz) * inverse(w.h));
    }
  }
  const auto &map() const { return surface; }
  const auto &balance() const { return budget; }
  const auto &water() const { return state; }
};
} // namespace basin
