const vec3 keyDirection = normalize(light);
const vec3 keyRadiance = vec3(1.0, 0.94, 0.84);

float fresnel(float cosIncident, float eta) {
  float sinTransmitted2 = eta * eta * (1 - cosIncident * cosIncident);
  if (sinTransmitted2 >= 1)
    return 1;
  float cosTransmitted = sqrt(1 - sinTransmitted2);
  vec2 incident = vec2(eta, 1) * cosIncident;
  vec2 transmitted = vec2(1, eta) * cosTransmitted;
  vec2 ratio = (incident - transmitted) / (incident + transmitted);
  return 0.5 * dot(ratio, ratio);
}

float softbox(vec3 ray, vec3 axis, vec2 size) {
  vec3 right = normalize(cross(vec3(0, 1, 0), axis));
  vec3 up = cross(axis, right);
  vec2 p = abs(vec2(dot(ray, right), dot(ray, up))) / size;
  float depth = dot(ray, axis);
  return smoothstep(-0.22, 0.68, depth - max(p.x, p.y));
}
vec3 sky(vec3 ray) {
  float horizon = exp(-5 * abs(ray.y));
  vec3 radiance =
      mix(vec3(0.024, 0.045, 0.083), vec3(0.055, 0.094, 0.14), horizon);
  radiance += vec3(1.35, 1.65, 1.87) *
              softbox(ray, normalize(vec3(-0.22, 0.56, -1)), vec2(0.74, 0.092));
  radiance += vec3(1.7, 2.4, 3.4) *
              softbox(ray, normalize(vec3(1, 0.45, -0.15)), vec2(0.12, 0.85));
  radiance += vec3(3.0, 2.8, 2.5) *
              softbox(ray, normalize(vec3(-1, 0.62, 0.15)), vec2(0.2, 0.7));
  return radiance;
}
vec3 floorLight(vec2 point) {
  vec2 centered = point - 0.5 * grid.xz;
  vec2 edge = abs(centered) - 0.5 * grid.xz + 1;
  float border = max(edge.x, edge.y);
  float occlusion = border < 18 ? shadow(point) : 0;
  if (border > 0) {
    float pool = exp(-0.0007 * dot(centered, centered));
    vec3 studio = vec3(0.004, 0.007, 0.014) + vec3(0.045, 0.084, 0.136) * pool;
    studio *= 1 - 0.65 * exp(-border * 0.55);
    studio *= 1 - occlusion * vec3(0.86, 0.75, 0.53);
    return studio;
  }
  vec2 seam = abs(fract(centered * cellMeters / 0.4) - 0.5);
  float grout = smoothstep(0.475, 0.5, max(seam.x, seam.y));
  vec3 porcelain = mix(vec3(0.42, 0.50, 0.54), vec3(0.18, 0.255, 0.29), grout);
  float focus = caustic(point);
  vec3 direct =
      keyRadiance * (1 - occlusion) + vec3(0.74, 0.94, 1.0) * focus * 0.72;
  return porcelain * (vec3(0.07, 0.115, 0.17) + direct) *
         mix(0.55, 1.0, smoothstep(0, 1.4, -border));
}
vec3 environment(vec3 origin, vec3 ray) {
  if (ray.y >= -0.001)
    return sky(ray);
  float distanceToFloor = max(0.0, (1 - origin.y) / ray.y);
  vec2 point = origin.xz + ray.xz * distanceToFloor;
  vec3 radiance = mix(floorLight(point), vec3(0.012, 0.022, 0.04),
                      smoothstep(42, 180, length(point - 0.5 * grid.xz)));
  return mix(radiance, sky(ray), smoothstep(-0.12, 0, ray.y));
}
float specularKey(vec3 normal, vec3 view, float roughness) {
  float nl = max(0.0, dot(normal, keyDirection));
  if (nl <= 0)
    return 0;
  vec3 halfway = normalize(view + keyDirection);
  float nv = max(0.001, dot(normal, view));
  float nh = max(0.0, dot(normal, halfway));
  float a2 = roughness * roughness;
  float denominator = nh * nh * (a2 - 1) + 1;
  float distribution = a2 / (3.141593 * denominator * denominator);
  float visibility = 0.5 / (nl * sqrt(nv * nv * (1 - a2) + a2) +
                            nv * sqrt(nl * nl * (1 - a2) + a2));
  return nl * distribution * visibility *
         fresnel(clamp(dot(halfway, view), 0, 1), 1 / refractiveIndex);
}
vec3 displayColor(vec3 radiance) {
  vec3 x = max(radiance, vec3(0));
  vec3 mapped = x * (2.51 * x + 0.03) / (x * (2.43 * x + 0.59) + 0.14);
  return pow(clamp(mapped, 0, 1), vec3(1 / 2.2));
}

layout(std430, binding = 9) buffer OpticalGrid { uint occupancy[]; };
float densityAt(int cell) {
  return min(1.0, float(occupancy[cell]) / samplesPerCell);
}
float fill(vec3 p) {
  vec3 coord = clamp(p - 0.5, vec3(0), vec3(grid.xyz) - 1.001);
  ivec3 cell = ivec3(coord);
  int stride = grid.x * grid.y;
  int i = cell.x + cell.y * grid.x + cell.z * stride;
  vec3 f = fract(coord);
  return mix(mix(mix(densityAt(i), densityAt(i + 1), f.x),
                 mix(densityAt(i + grid.x), densityAt(i + grid.x + 1), f.x),
                 f.y),
             mix(mix(densityAt(i + stride), densityAt(i + stride + 1), f.x),
                 mix(densityAt(i + stride + grid.x),
                     densityAt(i + stride + grid.x + 1), f.x),
                 f.y),
             f.z);
}
vec3 foamLight(vec3 world, vec3 normal, float detail) {
  float shade = 0.48 * fill(world + keyDirection * 1.1) +
                0.32 * fill(world + keyDirection * 2.7) +
                0.20 * fill(world + keyDirection * 5.0);
  float wrapped = clamp(0.73 * dot(normal, keyDirection) + 0.27, 0, 1);
  vec3 skylight = vec3(0.085, 0.16, 0.24) * (0.65 + 0.35 * normal.y);
  return (skylight + keyRadiance * wrapped * exp(-2.2 * shade)) *
         (0.78 + 0.44 * detail);
}

vec3 tankNormal(vec3 p, vec3 normal) {
  vec2 centered = p.xz - 0.5 * grid.xz;
  vec2 gap = 0.5 * grid.xz - 1 - abs(centered);
  vec2 axis =
      gap.x < gap.y ? vec2(sign(centered.x), 0) : vec2(0, sign(centered.y));
  vec3 wall = vec3(axis.x, 0, axis.y);
  float contact = 1 - smoothstep(0.26, 0.78, min(gap.x, gap.y));
  return normalize(
      mix(normal, wall, contact * smoothstep(0.24, 0.72, dot(wall, normal))));
}

vec3 attenuate(vec3 source, float path, float lighting) {
  vec3 extinction = absorption > 1 ? vec3(0.11, 0.39, 1.0) * absorption
                                   : vec3(1.63, 0.62, 0.32);
  vec3 scatter =
      absorption > 1 ? vec3(0.18, 0.042, 0.003) : vec3(0.002, 0.045, 0.085);
  return mix(scatter * lighting, source,
             exp(-extinction * (path * cellMeters)));
}
vec3 outgoing(vec3 p, vec3 ray, vec3 outward) {
  float reflectance = fresnel(clamp(dot(ray, outward), 0, 1), refractiveIndex);
  vec3 bounce = reflect(ray, outward);
  float path = bounce.y < -0.001 ? clamp((1 - p.y) / bounce.y, 0, 45) : 14;
  vec3 reflected = attenuate(environment(p, bounce), path, 0.65);
  if (reflectance >= 1)
    return reflected;
  vec3 through = refract(ray, -outward, refractiveIndex);
  return mix(environment(p, through), reflected, reflectance);
}
vec3 transmit(vec3 entry, vec3 ray, vec3 normal, bool detached) {
  if (detached) {
    // The second intersection of a sphere follows directly from its entry
    // normal.
    vec3 outward = reflect(normal, ray);
    vec3 exitRay = refract(ray, -outward, refractiveIndex);
    return environment(entry, exitRay);
  }
  vec3 p = clamp(entry, vec3(1.001), vec3(grid.xyz) - 1.001);
  vec3 plane = mix(vec3(1), vec3(grid.xyz) - 1, greaterThan(ray, vec3(0)));
  vec3 travel = abs(plane - p) / max(abs(ray), vec3(0.00001));
  float path = min(travel.x, min(travel.y, travel.z));
  vec3 outward = sign(ray) * step(travel, vec3(path));
  bool floorHit = outward.y < 0;
  // Locate the first liquid-to-air crossing, including gaps below a crest.
  const float iso = 0.25;
  float stride = clamp(path / 12, 0.5, 1.4);
  float previous = 0;
  for (int stepIndex = 1; stepIndex <= 56; stepIndex++) {
    float t = stride * stepIndex;
    if (t >= path)
      break;
    if (fill(p + ray * t) < iso) {
      for (int refinement = 0; refinement < 4; refinement++) {
        float mid = 0.5 * (previous + t);
        if (fill(p + ray * mid) < iso)
          t = mid;
        else
          previous = mid;
      }
      path = t;
      vec3 point = p + ray * t;
      vec3 d = vec3(0.65, 0, 0);
      vec3 gradient = vec3(fill(point - d.xyz) - fill(point + d.xyz),
                           fill(point - d.yxz) - fill(point + d.yxz),
                           fill(point - d.yzx) - fill(point + d.yzx));
      outward = dot(gradient, ray) > 0.001 ? normalize(gradient) : ray;
      floorHit = false;
      break;
    }
    previous = t;
  }
  vec3 hit = p + path * ray;
  vec3 source =
      floorHit ? floorLight(hit.xz) : outgoing(hit, ray, normalize(outward));
  float lighting = 0.48 + 0.52 * max(0.0, dot(keyDirection, normal));
  return attenuate(source, path, lighting);
}
