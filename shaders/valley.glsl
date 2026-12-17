const int riverScene = 1;
const int damScene = 2;
const float damX = 46;
const float sill = 8;
const float gateHalfWidth = 6;
const float gateLift = 12;
const float damTop = 24;
layout(std430, binding = 10) buffer Landscape {
  uint outflow;
  uint crossings;
  uint closedLeaks;
  uint emissions;
  vec4 body;
  int reaction;
  uint contacts, impulses, impacts;
  uvec2 branches, lateBranches;
  vec4 mist[65536];
  vec2 terrainPixels[];
};
#include "geometry.glsl"
float bend(float x) {
  return 20 + 4.3 * sin((x - damX) * 0.084) * smoothstep(4, 17, abs(x - damX));
}
float riverFloor(float x) {
  return sill + 0.073 * max(0, 42 - x) - 0.081 * max(0, x - 50);
}
float bed(vec2 p) {
  if (scene >= falls)
    return ledge(vec3(p.x, 0, p.y));
  float side = abs(p.y - bend(p.x));
  float width = 5.8 + 1.15 * sin(p.x * 0.17);
  float bank = max(0, side - width);
  float shoal = 0.45 * sin(p.x * 0.48 + p.y * 0.32) * sin(p.y * 0.81);
  float rise = bank * (0.52 + 0.022 * min(bank, 11));
  float natural = rise + shoal +
                  0.78 * sin(p.x * 0.28 + p.y * 0.39) * smoothstep(1, 7, bank);
  if (scene == damScene) {
    float basin = max(0, abs(p.y - 20) - 10);
    natural = mix(1.25 * basin, natural, smoothstep(49, 62, p.x));
  }
  return max(1.2, riverFloor(p.x) + natural);
}
bool passage(vec3 p) {
  return abs(p.z - 20) < gateHalfWidth && p.y < sill + gateOpen * gateLift &&
         gateOpen > 0;
}
