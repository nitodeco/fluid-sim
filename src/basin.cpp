#include "basin.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
namespace basin {
static Point operator+(Point a, Point b) { return {a.x + b.x, a.z + b.z}; }
static Point operator-(Point a, Point b) { return {a.x - b.x, a.z - b.z}; }
static Point operator*(Point a, double f) { return {a.x * f, a.z * f}; }
static double dot(Point a, Point b) { return a.x * b.x + a.z * b.z; }
static double norm(Point a) { return std::sqrt(dot(a, a)); }
static double length(const std::vector<Point> &points) {
  double sum = 0;
  for (size_t i = 1; i < points.size(); i++)
    sum += norm(points[i] - points[i - 1]);
  return sum;
}
static std::vector<Point> resample(const std::vector<Point> &points) {
  double step = length(points);
  step /= std::ceil(step / 100.);
  std::vector<Point> result{points.front()};
  double left = step;
  for (size_t i = 1; i < points.size(); i++) {
    auto d = points[i] - points[i - 1];
    double l = norm(d);
    while (left < l) {
      result.push_back(points[i - 1] + d * (left / l));
      left += step;
    }
    left -= l;
  }
  if (norm(result.back() - points.back()) < step * .25)
    result.pop_back();
  result.push_back(points.back());
  return result;
}
double Basin::random() {
  state ^= state << 13;
  state ^= state >> 17;
  state ^= state << 5;
  return double(state) / 4294967296.;
}
Basin::Basin(uint32_t seed, double dischargeM3S, double manning,
             Climate forcing)
    : initial(count), bed(count), deposit(count), visits(count), scar(count),
      diffusion(count), capacity(count), friction(count), climate(forcing),
      baseFlow(dischargeM3S), crossings(count), field(count), state(seed),
      discharge(dischargeM3S), roughness(manning) {
  if (!(discharge >= 100 && discharge <= 5000 && roughness >= .015 &&
        roughness <= .08))
    throw std::invalid_argument("Invalid discharge or Manning coefficient");
  if (!(climate.rainMmYear >= 0 && climate.rainMmYear <= 5000 &&
        std::abs(climate.currentMS) <= 2 && climate.tideM >= 0 &&
        climate.tideM <= 4))
    throw std::invalid_argument("Expected rain 0..5000 mm/year, current -2..2 "
                                "m/s, tide amplitude 0..4 m");
  if (!seed)
    throw std::invalid_argument("Terrain seed must be nonzero");
  // Isotropic roughness on a planar slope. No channel or coastline mask.
  for (int nativeScale : {64, 32, 16, 8, 4, 2}) {
    int scale = nativeScale * refinement;
    int stride = width / scale + 2;
    std::vector<double> values(stride * (rows / scale + 2));
    for (double &v : values)
      v = (random() - .5) * .045 * std::pow(nativeScale, .74);
    for (int z = 0; z < rows; z++)
      for (int x = 0; x < width; x++) {
        int a = (z / scale) * stride + x / scale;
        double u = double(x % scale) / scale, v = double(z % scale) / scale;
        initial[z * width + x] += std::lerp(
            std::lerp(values[a], values[a + 1], u),
            std::lerp(values[a + stride], values[a + stride + 1], u), v);
      }
  }
  for (int i = 0; i < count; i++) {
    int z = i / width;
    initial[i] =
        initial[i] * std::min(1., std::abs(coast - z) / (16. * refinement)) +
        (coast - z - .5) * spacing * (z < coast ? .00055 : .00068);
  }
  bed = initial;
  raster();
}
// Minimum cumulative excavation and travel cost across successive floodplain
// sections.
void Basin::route() {
  std::vector<int> parent(width * coast);
  std::array<double, width> cost{}, next{};
  cost.fill(1e20);
  cost[width / 2] = 0;
  for (int z = 1; z < coast; z++) {
    for (int x = 0; x < width; x++) {
      double best = 1e30;
      int index = z * width + x;
      for (int dx = -1; dx <= 1; dx++) {
        if (x + dx < 0 || x + dx >= width)
          continue;
        double rise = initial[index] - initial[index - width + dx];
        double trial = cost[x + dx] + std::max(0., rise) * 3. +
                       .013 / refinement * std::abs(dx);
        if (trial < best) {
          best = trial;
          parent[index] = x + dx;
        }
      }
      next[x] = best;
    }
    cost = next;
  }
  int x = int(std::min_element(cost.begin(), cost.end()) - cost.begin());
  course.resize(coast);
  for (int z = coast - 1; z >= 0; z--) {
    course[z] = {(x + .5) * spacing, (z + .5) * spacing};
    if (z > 0)
      x = parent[z * width + x];
  }
  for (int n = 0; n < 36 * refinement * refinement; n++) {
    auto copy = course;
    for (int j = 1; j < coast - 1; j++)
      course[j] = copy[j] * .5 + (copy[j - 1] + copy[j + 1]) * .25;
  }
  course = resample(course);
}
constexpr double channelWidth = 250.;
void Basin::migrate() {
  auto before = course;
  double memory = 0;
  double sinuosity = length(course) / (spacing * coast);
  for (size_t j = 1; j + 1 < course.size(); j++) {
    Point d = before[j + 1] - before[j - 1];
    double segment = .5 * norm(d);
    Point normal = {d.z / (2 * segment), -d.x / (2 * segment)};
    double curvature =
        dot(before[j + 1] + before[j - 1] - before[j] * 2., normal) /
        (segment * segment);
    // Curvature-induced bank erosion with exponential upstream memory.
    double bend = channelWidth * curvature;
    double nominal = bend / (1. + 9 * bend * bend);
    memory = std::lerp(nominal, memory, std::exp(-segment / 850.));
    double taper = std::clamp(
        std::min(before[j].z, coast * spacing - before[j].z) / 2500., 0., 1.);
    int bank = int(before[j].x / spacing) + width * int(before[j].z / spacing);
    double resistance =
        std::clamp(1. + 1.45 * (initial[bank] -
                                (coast - bank / width - .5) * spacing * .00055),
                   .55, 1.8);
    double shift = yearStep * 26. * taper * velocity / (1.35 * resistance) *
                   (nominal - 2.5 * memory) / std::pow(sinuosity, 1.5);
    Point candidate = before[j] + normal * shift;
    if (candidate.x < channelWidth ||
        candidate.x > (width - 1) * spacing - channelWidth || candidate.z < 0 ||
        candidate.z > (coast - .5) * spacing)
      continue;
    course[j] = candidate;
    motion += std::abs(shift) / course.size();
  }
  for (size_t j = 0; j + 12 < course.size(); j++)
    for (size_t k = j + 12; k < course.size(); k++) {
      Point d = course[k] - course[j];
      if (dot(d, d) < channelWidth * channelWidth) {
        course.erase(course.begin() + j + 1, course.begin() + k);
        ++cutoffs;
        break;
      }
    }
  course = resample(course);
}
constexpr double sandSize = .0018, relativeDensity = 1.65, skinFraction = .35;
constexpr double activeSeconds = 365.25 * 86400 * .09 * yearStep;
static double bedload(double shields, double span) {
  double excess = std::max(0., shields - .047);
  return 8. *
         std::sqrt(relativeDensity * 9.81 * sandSize * sandSize * sandSize) *
         excess * std::sqrt(excess) * span * activeSeconds / (1. - porosity);
}
void Basin::transport(double bulk, bool reverseExchange) {
  const double weightNew = -std::expm1(std::log(.92) * yearStep / .5);
  const double persistence = std::pow(.64, spacing / 50.);
  std::fill(crossings.begin() + coast * width, crossings.end(), 0);
  constexpr double tau = 6.283185307179586;
  auto seaLevel = [&](int n) {
    return climate.tideM * std::sin(tau * (n + .5) / parcels);
  };
  // Integrate streamline segments through cell faces. A segment's residence
  // length controls its share of the sediment adaptation distance.
  for (int n = 0; n < parcels; n++) {
    auto &path = paths[n];
    path.clear();
    double sea = seaLevel(n);
    double x = (course.back().x + (random() - .5) * channelWidth) / spacing;
    double z = coast;
    Point direction = course.back() - course[course.size() - 2];
    direction = direction * (1. / norm(direction));
    while (true) {
      int col = int(x), row = int(z);
      if (col <= 0 || col >= width - 1 || row >= rows - 1)
        break;
      int i = row * width + col;
      auto stage = [&](int j) {
        return std::max(sea, bed[j] + double(field[j].depth));
      };
      double h = std::max(.05, stage(i) - bed[i]);
      double jet = std::max(0., visits[i] * discharge / (spacing * h));
      double speed = std::max(.15, jet);
      double current =
          climate.currentMS * std::clamp((sea - bed[i]) / .75, 0., 1.);
      // Pressure acceleration over one cell transit, drag-limited to the
      // gravity wave speed. The ambient current acts only in marine water.
      double c = std::sqrt(9.81 * h);
      double lateral =
          std::clamp(4.905 * (stage(i - 1) - stage(i + 1)) / speed, -c, c);
      double forward =
          std::clamp(9.81 * (stage(i) - stage(i + width)) / speed, -c, c);
      double noise = (random() + random() + random() - 1.5) *
                     std::sqrt(double(refinement));
      Point target{current + lateral + noise * speed,
                   std::max(.1, speed + forward)};
      target = target * (1. / norm(target));
      direction = direction * persistence + target * (1. - persistence);
      direction.z = std::max(.08, direction.z);
      direction = direction * (1. / norm(direction));
      double endX = x + direction.x, endZ = z + direction.z;
      // A unit step crosses at most one face per axis.
      double tx = direction.x > 0   ? (col + 1 - x) / direction.x
                  : direction.x < 0 ? (col - x) / direction.x
                                    : 2.;
      double tz = (row + 1 - z) / direction.z;
      auto append = [&](int cell, double distance) {
        if (distance <= 0)
          return;
        if (!path.empty() && path.back().index == cell)
          path.back().distance += distance * spacing;
        else {
          path.push_back({cell, distance * spacing});
          crossings[cell]++;
        }
      };
      append(i, std::min({1., tx, tz}));
      int side = direction.x > 0 ? 1 : -1;
      if (tx < tz)
        append(i + side, std::min(tz, 1.) - tx);
      else
        append(i + width, std::min(tx, 1.) - tz);
      append(i + width + side, 1. - std::max(tx, tz));
      x = endX;
      z = endZ;
    }
  }
  // Estimate capacity once per cell from time-averaged unit discharge.
  // Partition both capacity and erodible stock among the actual crossings.
  for (int i = coast * width; i < count; i++) {
    visits[i] = std::lerp(visits[i], double(crossings[i]) / parcels,
                          years == yearStep ? 1. : weightNew);
    if (!crossings[i])
      continue;
    double q = visits[i] * discharge / spacing;
    double normal = std::pow(q * roughness / std::sqrt(.00055), .6);
    double h = std::max({.02, normal, -bed[i]});
    double shear = roughness * roughness * q * q / std::pow(h, 7. / 3.);
    double shields = skinFraction * shear / (relativeDensity * sandSize);
    friction[i] = shear / h;
    capacity[i] = bedload(shields, spacing) / crossings[i];
  }
  for (int n = 0; n < parcels; n++) {
    double remaining = bulk / parcels;
    // Bound accommodation by inlet flood head less integrated Manning losses.
    // Once head is exhausted only submerged accommodation is available.
    int parcel = reverseExchange ? parcels - 1 - n : n;
    double sea = seaLevel(parcel);
    double stage = std::max(depth, sea);
    for (auto [i, distance] : paths[parcel]) {
      stage = std::max(sea, stage - friction[i] * distance);
      double adjustment = -std::expm1(std::log(.84) * distance / 50.);
      double room = std::max(0., stage - bed[i]);
      double amount = std::clamp((remaining - capacity[i]) * adjustment,
                                 -deposit[i] * area / crossings[i],
                                 room * area / crossings[i]);
      diffusion[i] += amount / area;
      remaining -= amount;
    }
    loss += remaining;
  }
  for (int i = coast * width; i < count; i++) {
    deposit[i] = std::max(0., deposit[i] + diffusion[i]);
    diffusion[i] = 0;
    bed[i] = initial[i] + deposit[i];
  }
  // Conservative alongshore bedload integrated over eight tidal phases.
  // Limit each donor by available mobile sediment and each receiver by
  // accommodation, including only phases when the connecting face is wet.
  if (climate.currentMS != 0) {
    int side = climate.currentMS > 0 ? 1 : -1;
    constexpr int phases = 8;
    for (int i = coast * width; i < count; i++) {
      if (deposit[i] <= 0)
        continue;
      int j = i + side;
      bool edge = i / width != j / width;
      double sill = edge ? bed[i] : std::max(bed[i], bed[j]);
      double volume = 0;
      for (int k = 0; k < phases; k++) {
        double h = climate.tideM * std::sin(tau * (k + .5) / phases) - sill;
        if (h <= 0)
          continue;
        double u = climate.currentMS * std::min(1., h / .75);
        double theta = skinFraction * roughness * roughness * u * u /
                       (std::cbrt(h) * relativeDensity * sandSize);
        volume += std::min(h * area, bedload(theta, spacing) / .09) / phases;
      }
      double moved = std::min(deposit[i] * area, volume);
      diffusion[i] -= moved / area;
      littoral += side * moved;
      if (edge)
        loss += moved;
      else
        diffusion[j] += moved / area;
    }
    for (int i = coast * width; i < count; i++) {
      deposit[i] = std::max(0., deposit[i] + diffusion[i]);
      bed[i] = initial[i] + deposit[i];
      diffusion[i] = 0;
    }
  }
  // Pairwise downslope transport of the mobile layer. Closed lateral edges.
  constexpr double diffusivity = 50.;
  constexpr double factor = diffusivity * yearStep / area;
  static_assert(4 * factor < 1);
  for (int i = coast * width; i < count; i++) {
    if (deposit[i] <= 0)
      continue;
    double outgoing = 0;
    for (int neighbor : {i - 1, i + 1, i - width, i + width}) {
      if (neighbor < coast * width || neighbor >= count ||
          (neighbor == i - 1 && i % width == 0) ||
          (neighbor == i + 1 && i % width == width - 1))
        continue;
      double move = factor * std::clamp(bed[i] - bed[neighbor], 0., deposit[i]);
      diffusion[neighbor] += move;
      outgoing += move;
    }
    diffusion[i] -= outgoing;
  }
  for (int i = coast * width; i < count; i++) {
    deposit[i] += diffusion[i];
    diffusion[i] = 0;
    bed[i] = initial[i] + deposit[i];
  }
}
void Basin::raster() {
  if (course.empty()) {
    for (int i = 0; i < count; i++)
      field[i] = {float(initial[i]), float(std::max(0., -initial[i])), 0, 0};
  } else
    std::fill_n(field.begin(), width * coast, Sample{});
  if (course.empty())
    return;

  for (size_t j = 1; j < course.size(); j++) {
    Point p = course[j - 1], d = course[j] - p;
    double square = dot(d, d);
    int cx = int(p.x / spacing), cz = int(p.z / spacing);
    for (int z = std::max(0, cz - 6 * refinement);
         z <= std::min(coast - 1, cz + 6 * refinement); z++)
      for (int x = std::max(0, cx - 6 * refinement);
           x <= std::min(width - 1, cx + 6 * refinement); x++) {
        Point v = Point{(x + .5) * spacing, (z + .5) * spacing} - p;
        double distance = norm(v - d * std::clamp(dot(v, d) / square, 0., 1.));
        double ratio = distance / (.5 * channelWidth);
        if (ratio >= 1.)
          continue;
        int i = z * width + x;
        double h = depth * std::min(1., (1. - ratio) * 2.5);
        auto &sample = field[i];
        if (h <= sample.depth)
          continue;
        sample.depth = float(h);
        sample.discharge = float(1. - ratio * ratio);
      }
  }
}
void Basin::advance(double supply, bool mobile, bool reverseExchange) {
  if (!(supply >= 0 && supply <= 10))
    throw std::invalid_argument("Invalid supply");
  if (course.empty())
    route();
  // Integrate a seasonal climatology over the step. The incremental upstream
  // catchment drains during the same competent-flow period as the base flood.
  constexpr double catchmentM2 = 1.e9, runoffRatio = .35,
                   tau = 6.283185307179586;
  double season =
      yearStep +
      .7 * (std::sin(tau * (years + yearStep)) - std::sin(tau * years)) / tau;
  double rainVolume =
      climate.rainMmYear * .001 * catchmentM2 * runoffRatio * season;
  runoff += rainVolume;
  discharge = baseFlow + rainVolume / activeSeconds;
  years += yearStep;
  if (mobile && transportLimit > 0 &&
      std::any_of(scar.begin(), scar.begin() + coast * width,
                  [](double h) { return h > 0; }))
    migrate();
  // Trapezoidal bankfull section, 60% flat bed, normal flow in SI.
  double slope = .00055 * spacing * coast / length(course);
  double lo = 0, hi = 50;
  for (int k = 0; k < 40; k++) {
    double h = (lo + hi) * .5;
    double section = .8 * channelWidth * h;
    double radius =
        section / (.6 * channelWidth + 2 * std::hypot(h, .2 * channelWidth));
    if (section * std::pow(radius, 2. / 3.) * std::sqrt(slope) / roughness <
        discharge)
      lo = h;
    else
      hi = h;
  }
  depth = (lo + hi) * .5;
  velocity = discharge / (.8 * channelWidth * depth);
  raster();
  // Apply the signed bank cut and point-bar fill to the sediment ledger.
  double cut = 0, fill = 0;
  for (int i = 0; i < coast * width; i++) {
    double difference = field[i].depth - scar[i];
    if (difference > 0)
      cut += difference;
    else
      fill -= difference;
  }
  double feed = supply * yearStep * 47000. / (1. - porosity);
  delivery += feed;
  // Limit net channel incision by the excess annual bedload capacity.
  double shields =
      skinFraction *
      (.8 * channelWidth * depth /
       (.6 * channelWidth + 2 * std::hypot(depth, .2 * channelWidth))) *
      slope / (relativeDensity * sandSize);
  transportLimit = bedload(shields, channelWidth);
  // Upstream supply above reach capacity stays at the inlet until it can move.
  stored += feed;
  feed = std::min(stored, transportLimit);
  stored -= feed;
  double cutFraction =
      cut > 0 ? std::clamp((transportLimit + fill * area - feed) / (cut * area),
                           0., 1.)
              : 1.;
  cut *= cutFraction;
  double available = cut * area + feed;
  double fraction = fill > 0 ? std::min(1., available / (fill * area)) : 1.;
  double used = fill * area * fraction;

  for (int i = 0; i < coast * width; i++) {
    auto &v = field[i];
    double h = v.depth;
    h = std::lerp(scar[i], h, h < scar[i] ? fraction : cutFraction);
    scar[i] = h;
    bed[i] = initial[i] - h;
    v.elevation = float(bed[i]);
    v.change = -float(h);
    v.depth = float(std::max(h, -bed[i]));
  }
  transport(std::max(0., available - used), reverseExchange);
  for (int i = coast * width; i < count; i++) {
    double q = visits[i] * discharge / spacing;
    double normal = q > 0 ? std::pow(q * roughness / std::sqrt(.00055), .6) : 0;
    field[i] = {float(bed[i]), float(std::max(normal, -bed[i])),
                float(deposit[i]), float(visits[i])};
  }
}
double Basin::cycles() const {
  return course.empty() ? 0
                        : yearStep * 365.25 * 86400 * velocity / length(course);
}
Stats Basin::stats() const {
  double volume = 0, land = 0, front = 0;
  for (int i = width * coast; i < count; i++) {
    volume += deposit[i] * area;
    if (initial[i] <= 0 && bed[i] > 0) {
      land += area;
      front = std::max(front, (i / width - coast + 1) * spacing);
    }
  }
  // Separate shore-connected accretion from offshore bars and islands.
  std::vector<unsigned char> seen(count - width * coast);
  std::vector<int> connected;
  double attachedFront = 0;
  auto visit = [&](int i) {
    if (i < width * coast || i >= count || seen[i - width * coast] ||
        bed[i] <= 0 || initial[i] > 0)
      return;
    seen[i - width * coast] = 1;
    connected.push_back(i);
    attachedFront = std::max(attachedFront, (i / width - coast + 1) * spacing);
  };
  for (int x = 0; x < width; x++)
    visit(width * coast + x);
  for (size_t k = 0; k < connected.size(); k++) {
    int i = connected[k];
    if (i % width)
      visit(i - 1);
    if (i % width < width - 1)
      visit(i + 1);
    visit(i - width);
    visit(i + width);
  }
  double eroded = 0;
  for (int i = 0; i < coast * width; i++)
    eroded += (initial[i] - bed[i]) * area;
  return {years,
          course.empty()
              ? 0
              : length(course) / norm(course.back() - course.front()),
          motion,
          land / 1e6,
          front / 1000.,
          delivery,
          loss,
          volume + loss + stored - delivery - eroded,
          depth,
          velocity,
          eroded,
          stored,
          cutoffs,
          discharge,
          runoff,
          littoral,
          connected.size() * area / 1.e6,
          attachedFront / 1000.};
}
} // namespace basin
