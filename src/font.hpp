#pragma once
#include <cctype>
#include <cstdint>
#include <string_view>
namespace bitmap {
inline constexpr std::string_view chars =
    "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ.-/%+[]:|_";
inline constexpr uint64_t font[] = {
    0x3e4549513e, 0x00407f4200, 0x4649516142, 0x3649494122, 0x107f121418,
    0x3945454527, 0x3049494a3c, 0x0305097101, 0x3649494936, 0x1e29494906,
    0x7e1111117e, 0x364949497f, 0x224141413e, 0x1c2241417f, 0x414949497f,
    0x010909097f, 0x724941413e, 0x7f0808087f, 0x00417f4100, 0x013f414020,
    0x412214087f, 0x404040407f, 0x7f020c027f, 0x7f1008047f, 0x3e4141413e,
    0x060909097f, 0x5e2151413e, 0x462919097f, 0x3249494926, 0x01017f0101,
    0x3f4040403f, 0x1f2040201f, 0x7f2018207f, 0x6314081463, 0x0304780403,
    0x4345495161, 0x0060600000, 0x0808080808, 0x0204081020, 0x6364081363,
    0x08083e0808, 0x0041417f00, 0x007f414100, 0x0036360000, 0x00007f0000,
    0x4040404040};

static_assert(sizeof(font) / sizeof(*font) == chars.size());
inline uint64_t glyph(unsigned char letter) {
  auto index = chars.find(std::toupper(letter));
  return index == chars.npos ? 0 : font[index];
}
} // namespace bitmap
