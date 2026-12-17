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
Basin::Basin(uint32_t seed, double dischargeM3S, double manning)
    : initial(count), bed(count), deposit(count), visits(count), scar(count),
      diffusion(count), field(count), state(seed), discharge(dischargeM3S),
      roughness(manning) {
  if (!(discharge >= 100 && discharge <= 5000 && roughness >= .015 &&
        roughness <= .08))
    throw std::invalid_argument("Invalid discharge or Manning coefficient");
  if (!seed)
    throw std::invalid_argument("Terrain seed must be nonzero");
  // Isotropic roughness on a planar slope. No channel or coastline mask.
  for (int scale : {64, 32, 16, 8, 4, 2}) {
    int stride = width / scale + 2;
    std::vector<double> values(stride * (rows / scale + 2));
    for (double &v : values)
      v = (random() - .5) * .045 * std::pow(scale, .74);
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
    initial[i] = initial[i] * std::min(1., std::abs(coast - z) / 16.) +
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
        double trial =
            cost[x + dx] + std::max(0., rise) * 3. + .013 * std::abs(dx);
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
  for (int n = 0; n < 36; n++) {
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
constexpr int parcels = 64;
constexpr double weightNew = .08;
static double fractionOfFlow(double visits) {
  return visits * weightNew / parcels;
}
void Basin::transport(double bulk) {

  int mouth = int(course.back().x / spacing);
  for (int i = coast * width; i < count; i++)
    visits[i] *= 1. - weightNew;
  constexpr int dx[] = {0, 1, 1, 1, 0, -1, -1, -1};
  constexpr int dz[] = {1, 1, 0, -1, -1, -1, 0, 1};
  for (int n = 0; n < parcels; n++) {
    int x = mouth + int(random() * 5) - 2, z = coast, side = 0;
    Point heading = Point{random() - .5, 1.};
    double remaining = bulk / parcels;
    while (true) {
      int index = z * width + x;
      double depth = std::max(0., -bed[index]);
      double flux = fractionOfFlow(visits[index]);
      // Invert the wide-channel Manning relation, including marine backwater.
      // Split local transport capacity between the parcels crossing this cell.
      double q = flux * discharge / spacing;
      double normal = std::pow(q * roughness / std::sqrt(.00055), .6);
      double hydraulicDepth = std::max({.02, normal, depth});
      double shear =
          roughness * roughness * q * q / std::pow(hydraulicDepth, 7. / 3.);
      double shields = skinFraction * shear / (relativeDensity * sandSize);
      double equilibrium =
          bedload(shields, spacing) / std::max(1., parcels * flux);
      double amount =
          std::max(-deposit[index] * area, (remaining - equilibrium) * .16);
      deposit[index] += amount / area;
      bed[index] += amount / area;
      remaining -= amount;
      visits[index] += 1;
      if (depth > 2. && deposit[index] < .001 && remaining < 1.e-6) {
        // The offshore plume has reached open water. Settle the residual
        // locally.
        deposit[index] += remaining / area;
        bed[index] += remaining / area;
        remaining = 0;
        break;
      }
      if (z >= rows - 1 || x <= 0 || x >= width - 1)
        break;
      int best = 0;
      double score = 0;
      for (int d = 0; d < 8; d++) {
        if (dz[d] < 0 || (dz[d] == 0 && dx[d] * side < 0))
          continue;
        Point v{double(dx[d]), double(dz[d])};
        int dest = index + width * dz[d] + dx[d];
        double momentum = dot(v, heading) / norm(v);
        double elevation = bed[dest];
        // Include the previous step's free surface so a busy distributary
        // raises head and can spill into an adjacent low channel.
        double head = (std::max(0., elevation + field[dest].depth) -
                       std::max(0., bed[index] + field[index].depth)) /
                      norm(v);
        double confinement = std::max(0., 1. - depth);

        double weight =
            std::exp(std::clamp(
                (1.7 + 1.35 * confinement) * momentum - 3.8 * head +
                    .06 * dz[d] +
                    .38 * confinement *
                        std::min(1., fractionOfFlow(visits[dest]) / .1),
                -10., 10.)) /
            norm(v);
        score += weight;
        if (random() * score < weight)
          best = d;
      }
      x += dx[best];
      z += dz[best];
      side = dz[best] ? 0 : dx[best];
      heading = heading * .64 + Point{double(dx[best]), double(dz[best])} *
                                    (best % 2 ? .25456 : .36);
    }
    loss += remaining;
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
    for (int z = std::max(0, cz - 6); z <= std::min(coast - 1, cz + 6); z++)
      for (int x = std::max(0, cx - 6); x <= std::min(width - 1, cx + 6); x++) {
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
void Basin::advance(double supply, bool mobile) {
  if (!(supply >= 0 && supply <= 10))
    throw std::invalid_argument("Invalid supply");
  if (course.empty())
    route();
  years += yearStep;
  if (mobile && depth > 0)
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
  double shields = skinFraction * depth * slope / (relativeDensity * sandSize);
  double transportLimit = bedload(shields, channelWidth);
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
    if (!v.discharge)
      v.depth = float(std::max(h, -bed[i]));
  }
  transport(std::max(0., available - used));
  for (int i = coast * width; i < count; i++) {
    double q = fractionOfFlow(visits[i]) * discharge / spacing;
    double normal = q > 0 ? std::pow(q * roughness / std::sqrt(.00055), .6) : 0;
    field[i] = {float(bed[i]), float(std::max(normal, -bed[i])),
                float(deposit[i]), float(fractionOfFlow(visits[i]))};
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
          volume + loss - delivery - eroded,
          depth,
          velocity,
          eroded,
          cutoffs};
}
} // namespace basin
