layout(std430, binding = 6) buffer Heights { uint heights[]; };
layout(std430, binding = 7) buffer Irradiance { uint flux[]; };

float heightAt(ivec2 cell) {
  cell = clamp(cell, ivec2(1), grid.xz - 2);
  return uintBitsToFloat(heights[cell.x + grid.x * cell.y]);
}
vec2 gradientAt(ivec2 cell) {
  return 0.5 *
         vec2(heightAt(cell + ivec2(1, 0)) - heightAt(cell - ivec2(1, 0)),
              heightAt(cell + ivec2(0, 1)) - heightAt(cell - ivec2(0, 1)));
}
int fluxIndex(ivec2 texel) {
  ivec2 size = grid.xz * texelsPerAxis;
  texel = clamp(texel, ivec2(0), size - 1);
  return texel.x + size.x * texel.y;
}
void traceLight(int id) {
  ivec2 size = grid.xz * raysPerAxis;
  if (id >= size.x * size.y)
    return;
  vec2 source = (vec2(id % size.x, id / size.x) + 0.5) / raysPerAxis;
  ivec2 cell = ivec2(source);
  float depth = heightAt(cell) - (scene == 0 ? 1 : bed(source));
  if (depth <= 0 || any(lessThan(cell, ivec2(1))) ||
      any(greaterThanEqual(cell, grid.xz - 1)))
    return;
  vec2 fraction = fract(source - 0.5);
  ivec2 base = ivec2(floor(source - 0.5));
  float surface =
      mix(mix(heightAt(base), heightAt(base + ivec2(1, 0)), fraction.x),
          mix(heightAt(base + ivec2(0, 1)), heightAt(base + ivec2(1, 1)),
              fraction.x),
          fraction.y);
  depth += clamp(surface - heightAt(cell), -0.8, 0.8);
  if (depth <= 0)
    return;
  vec2 slope =
      mix(mix(gradientAt(base), gradientAt(base + ivec2(1, 0)), fraction.x),
          mix(gradientAt(base + ivec2(0, 1)), gradientAt(base + ivec2(1, 1)),
              fraction.x),
          fraction.y);
  vec3 normal = normalize(vec3(-slope.x, 1, -slope.y));
  vec3 incident = light;
  if (raysPerAxis > 8) {
    vec2 sampleOffset = fract(vec2(id % size.x, id / size.x) *
                              mat2(0.75488, 0.56984, 0.43849, 0.87111)) -
                        0.5;
    incident.xz += sampleOffset * 0.012;
  }
  vec3 ray = refract(-normalize(incident), normal, 1 / refractiveIndex);
  if (ray.y >= -0.1)
    return;
  vec2 landing = (source - ray.xz * depth / ray.y) * texelsPerAxis - 0.5;
  if (any(lessThan(landing, vec2(0))) ||
      any(greaterThanEqual(landing, vec2(grid.xz * texelsPerAxis - 1))))
    return;
  vec2 f = fract(landing);
  int index = fluxIndex(ivec2(landing));
  int stride = grid.x * texelsPerAxis;
  atomicAdd(flux[index], uint(256 * (1 - f.x) * (1 - f.y)));
  atomicAdd(flux[index + 1], uint(256 * f.x * (1 - f.y)));
  atomicAdd(flux[index + stride], uint(256 * (1 - f.x) * f.y));
  atomicAdd(flux[index + stride + 1], uint(256 * f.x * f.y));
}
float caustic(vec2 position) {
  vec2 samplePos = position * texelsPerAxis - 0.5;
  ivec2 base = ivec2(floor(samplePos));
  vec2 f = fract(samplePos);
  float energy = mix(mix(float(flux[fluxIndex(base)]),
                         float(flux[fluxIndex(base + ivec2(1, 0))]), f.x),
                     mix(float(flux[fluxIndex(base + ivec2(0, 1))]),
                         float(flux[fluxIndex(base + ivec2(1, 1))]), f.x),
                     f.y);
  return min(3.0, energy / (256.0 * raysPerAxis * raysPerAxis /
                            (texelsPerAxis * texelsPerAxis)));
}
