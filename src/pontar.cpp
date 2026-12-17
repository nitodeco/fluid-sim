#include "pontar.hpp"

namespace pontar {
namespace {
float smooth(float low, float high, float value) {
  float t = std::clamp((value - low) / (high - low), 0.f, 1.f);
  return t * t * (3 - 2 * t);
}
struct Relief {
  unsigned seed;
  float hash(int x, int z) const {
    unsigned bits =
        seed ^ (unsigned(x) * 0x9e3779b9u) ^ (unsigned(z) * 0x85ebca6bu);
    bits ^= bits >> 16;
    bits *= 0x7feb352du;
    bits ^= bits >> 15;
    bits *= 0x846ca68bu;
    bits ^= bits >> 16;
    return float(bits >> 8) / 8388608.f - 1;
  }
  float noise(float x, float z, float scale) const {
    x /= scale;
    z /= scale;
    int i = int(std::floor(x)), j = int(std::floor(z));
    float a = smooth(0, 1, x - i), b = smooth(0, 1, z - j);
    return std::lerp(std::lerp(hash(i, j), hash(i + 1, j), a),
                     std::lerp(hash(i, j + 1), hash(i + 1, j + 1), a), b);
  }
  float channel(float x) const {
    float run = std::min(x, 5060.f) - 1600;
    return 1630 + smooth(0, 850, std::abs(run)) *
                      (248 * std::sin(run * .0038f) +
                       115 * std::sin(run * .0064f) + 115 * noise(x, 914, 530));
  }
};
uint32_t pigment(float red, float green, float blue, float brightness) {
  auto byte = [&](float value) {
    return uint32_t(std::clamp(value * brightness, 0.f, 255.f));
  };
  return byte(red) | (byte(green) << 8) | (byte(blue) << 16) | 0xff000000u;
}
void port(const Relief &field, float x, float z, float &bed, uint32_t &color,
          float light) {
  float east = x - 1600, south = z - 1140;
  float radius = std::hypot(east, south);
  float angle = std::atan2(south, east);
  float wall = 350 + 21 * std::sin(5 * angle) + 12 * std::cos(9 * angle);
  float hill = 30 * smooth(240, 35, std::hypot(east - 85, south + 80));
  float plaza = 4 + hill + .022f * (380 - radius);
  bed = std::lerp(bed, plaza, smooth(450, 380, radius));
  if (radius < 380) {
    color = pigment(169, 151, 124, light);
    float gate = std::abs(std::sin(3 * angle));
    if (std::abs(radius - wall) < 5 && gate > .065f) {
      bed += 14;
      color = pigment(130, 123, 110, light);
    }
    float bearing = std::round(angle * 6.3661977f) * .15707963f;
    float ring = 350 + 21 * std::sin(5 * bearing) + 12 * std::cos(9 * bearing);
    float tower = std::hypot(east - ring * std::cos(bearing),
                             south - ring * std::sin(bearing));
    if (tower < 10) {
      bed = 4 + .022f * (380 - ring) + 31 - tower;
      color = pigment(78, 79, 86, light);
    }
    if (radius > wall - 18 || radius < 46 || gate * radius < 14)
      return;
    float rotation = std::round(angle / .78539816f) * .78539816f;
    float along = std::cos(rotation) * east + std::sin(rotation) * south;
    float across = std::cos(rotation) * south - std::sin(rotation) * east + 500;
    int row = int(along / 37), lot = int(across / 23);
    float variation = field.hash(row, lot);
    float a = std::abs(along - row * 37 - 18),
          b = std::abs(across - lot * 23 - 11);
    if (a < 13 + 2 * variation && b < 8 && variation > -.9f) {
      bed += 10 + variation * 5 + (8 - b) * .9f;
      if (hill > 26 && a < 9 && b < 6)
        bed += 22;
      color = variation < -.45f
                  ? pigment(77, 81, 89, light)
                  : pigment(158, 72, 48, light + .16f * variation);
    }
  } else if (south > 335 && south < 496 && std::abs(east) < 207) {
    if (south < 404 || (std::abs(std::remainder(east, 58.f)) < 7 &&
                        south < 469 + 24 * std::sin(east * .027f))) {
      bed = 2.2f;
      color = pigment(116, 89, 65, light);
    } else
      bed = std::min(bed, -3.f);
  }
}
} // namespace
Terrain::Terrain(unsigned seed, double discharge)
    : cells(count), rgb(count), inputs(count) {
  Relief field{seed};
  views = {View{1620, 1410, -.8f, .55f, 4.9f},
           View{2560, 1600, 0, 1.45f, .86f},
           View{1570, 1490, -.33f, .34f, 10},
           View{1180, 1760, -1.37f, .47f, 4},
           View{3000, field.channel(3000), 1.25f, .53f, 3.8f},
           View{3930, field.channel(3930), -.9f, .62f, 5},
           View{1800, 2010, .25f, .88f, 5.2f},
           View{1700, 1110, .8f, .51f, 8}};
  for (int column = 0; column < nx; column++) {
    float x = (column + .5f) * dx, center = field.channel(x);
    float slope = (field.channel(x + dx) - field.channel(x - dx)) / (2 * dx);
    float width =
        (125 + 35 * field.noise(x, 320, 405) + 225 * smooth(2500, 950, x)) *
        std::hypot(1.f, slope);
    float stage = .000065f * std::max(0.f, x - 1150);
    double conveyance = 0;
    for (int row = 0; row < nz; row++) {
      int index = row * nx + column;
      float z = (row + .5f) * dx, offset = z - center;
      float large = field.noise(x, z, 458), medium = field.noise(x, z, 127),
            fine = field.noise(x, z, 31), grit = field.noise(x, z, 7);
      float texture = medium + .46f * fine + .21f * grit;
      float shore = x - 730 - 320 * large - 130 * texture;
      float sea = -13 + 16 * smooth(-610, 110, shore) + texture;
      float ridge = smooth(165, 1030, -offset);
      float land = 1.6f + 1.85f * large + 1.1f * texture +
                   ridge * (65 + 48 * large + 16 * texture) +
                   smooth(460, 1180, offset) * (5 + 4 * large);
      float distance = std::abs(offset + 17 * texture) / width;
      float bed = std::lerp(-4.9f + .65f * texture, land,
                            smooth(.29f, 1.19f, distance));
      float shoal = smooth(2820, 1900, x) * smooth(690, 1100, x);
      float bar = field.noise(x, z * 2.7f, 212) + .41f * texture;
      bed += shoal * 8 * smooth(.06f, .87f, bar) * smooth(.12f, .4f, distance);
      bed = std::min(bed + stage, sea + ridge * 85 * smooth(-50, 420, shore) +
                                      smooth(100, 480, shore) * 135);
      float light = 1 + .14f * medium + .13f * fine + .09f * grit +
                    .08f * field.hash(row, column);
      uint32_t color = bed < .55f + grit * .22f ? pigment(193, 167, 122, light)
                       : ridge > .44f + texture * .17f
                           ? pigment(139, 126, 109, light)
                           : pigment(117 + 19 * large, 102 + 13 * large,
                                     73 + 11 * fine, light);
      if (std::abs(x - 1600) < 460 && std::abs(z - 1140) < 510)
        port(field, x, z, bed, color, light);
      float depth = std::max(0.f, stage - bed);
      cells[index] = {bed, depth, 0, 0};
      rgb[index] = color;
      bool marine = shore < 0 && bed < 0;
      inputs[index] = {0, float(marine)};
      initial += depth * double(dx * dx);
      if (!marine)
        inlandArea += dx * dx;
      if (distance < 1 && depth > 0) {
        cells[index].u = std::pow(depth, 2.f / 3);
        conveyance += cells[index].u * depth * dx;
      }
    }
    if (conveyance <= 0)
      throw std::runtime_error("Blocked Pontar section");
    for (int row = 0; row < nz; row++) {
      int index = row * nx + column;
      auto &cell = cells[index];
      cell.u *= -discharge * smooth(600, 1500, x) / conveyance;
      cell.v = slope * cell.u;
      if (column == nx - 1) {
        inputs[index].q = -cell.u * cell.h * dx;
        inflow += inputs[index].q;
      }
    }
  }
}
} // namespace pontar
