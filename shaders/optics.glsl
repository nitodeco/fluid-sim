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
#include "deck.glsl"
vec3 floorLight(vec2 point) {
  vec2 centered = point - 0.5 * grid.xz;
  vec2 edge = abs(centered) - 0.5 * grid.xz + 1;
  float border = max(edge.x, edge.y);
  if (scene == fillScene) {
    vec2 uv = point - vec2(22.5, 12.);
    border = max(abs(uv.x) - 21.5, abs(uv.y) - 11.);
    if (point.x > 46. && point.x < 79. && abs(uv.y) < 10.5) {
      float ribs = smoothstep(.15, .26, abs(fract(point.x * 1.35) - .5));
      return mix(vec3(.008, .015, .022), vec3(.13, .185, .21), ribs);
    }
  }
  float occlusion = border < 18 ? shadow(point) : 0;
  if (border > 0)
    return deckLight(centered, border, occlusion);
  vec2 seam = abs(fract(centered * cellMeters / 0.4) - 0.5);
  float grout = smoothstep(0.475, 0.5, max(seam.x, seam.y));
  vec3 porcelain = mix(vec3(0.42, 0.50, 0.54), vec3(0.18, 0.255, 0.29), grout);
  vec2 meters = abs(centered) * cellMeters;
  float lane = min(max(meters.x - 1.80, meters.y - 0.065),
                   max(abs(meters.x - 1.74) - 0.065, meters.y - 0.39));
  if (scene != fillScene)
    porcelain *=
        mix(vec3(0.08, 0.19, 0.33), vec3(1), smoothstep(-0.006, 0.006, lane));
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
  if (scene != fillScene)
    radiance = lifeRing((point - 0.5 * grid.xz) * cellMeters, ray,
                        distanceToFloor * cellMeters, radiance);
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
int opticalCellCount() { return grid.x * grid.y * grid.z; }
void smoothDensity(int id) {
  if (id >= opticalCellCount())
    return;
  ivec3 cell = ivec3(id % grid.x, id / grid.x % grid.y, id / (grid.x * grid.y));
  // A single undersampled cell should not act as an air interface.
  float sum = 0;
  for (int z = -1; z <= 1; z++)
    for (int y = -1; y <= 1; y++)
      for (int x = -1; x <= 1; x++) {
        ivec3 sampleCell = clamp(cell + ivec3(x, y, z), ivec3(1), grid.xyz - 2);
        int index =
            sampleCell.x + grid.x * (sampleCell.y + grid.y * sampleCell.z);
        int weight = (2 - abs(x)) * (2 - abs(y)) * (2 - abs(z));
        sum += weight * min(1.0, float(occupancy[index]) / samplesPerCell);
      }
  occupancy[opticalCellCount() + id] = floatBitsToUint(sum / 64);
}
float densityAt(int cell) {
  return uintBitsToFloat(occupancy[opticalCellCount() + cell]);
}
float fill(vec3 p) {
  vec3 coord = clamp(p - 0.5, vec3(1), vec3(grid.xyz) - 2.001);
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

void resolveWall(inout vec3 point, inout vec3 normal, vec3 ray) {
  vec2 plane = mix(vec2(grid.xz) - 1, vec2(1), greaterThan(ray.xz, vec2(0)));
  if (scene == fillScene) {
    if (point.x > 44.5 || point.y > 28.)
      return;
    if (ray.x < 0.)
      plane.x = 44.;
  }
  vec2 incidence = abs(ray.xz);
  vec2 travel =
      (point.xz - plane) * sign(ray.xz) / max(incidence, vec2(0.00001));
  if (incidence.x < 0.02)
    travel.x = farPlane;
  if (incidence.y < 0.02)
    travel.y = farPlane;
  float distanceToWall = min(travel.x, travel.y);
  if (distanceToWall < -2 || distanceToWall >= farPlane)
    return;
  vec3 wall =
      travel.x < travel.y ? vec3(-sign(ray.x), 0, 0) : vec3(0, 0, -sign(ray.z));
  vec3 contact = point - ray * distanceToWall;
  if (contact.y >= grid.y - 1 || contact.y < 1 ||
      any(lessThan(contact.xz, vec2(0.999))) ||
      any(greaterThan(contact.xz, vec2(grid.xz) - 0.999)))
    return;
  if (scene == fillScene && (contact.y > 28. || contact.x > 44.01 ||
                             (contact.x > 43.99 && bore(contact) < 0.)))
    return;
  vec3 inside = contact - 0.5 * wall;
  float submerged = smoothstep(
      0.14, 0.37, min(fill(inside), fill(inside + vec3(0, 0.65, 0))));
  float aligned = smoothstep(0.24, 0.72, dot(wall, normal));
  float weight =
      max(submerged, aligned * (1 - smoothstep(0.35, 1.5, distanceToWall)));
  normal = normalize(mix(normal, wall, weight));
  point = mix(point, contact, weight);
}

vec3 attenuate(vec3 source, float path, float lighting) {
  vec3 extinction = absorption > 1 ? vec3(0.11, 0.39, 1.0) * absorption
                                   : vec3(1.63, 0.62, 0.32);
  if (scene == fillScene)
    extinction = vec3(.52, .20, .12);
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
// Marches a ray inside the liquid to its first liquid-to-air crossing or the
// domain boundary. Returns the path length and the outward normal.
float marchLiquid(vec3 p, vec3 ray, out vec3 outward, out bool floorHit) {
  vec3 plane = mix(vec3(1), vec3(grid.xyz) - 1, greaterThan(ray, vec3(0)));
  vec3 travel = abs(plane - p) / max(abs(ray), vec3(0.00001));
  float path = min(travel.x, min(travel.y, travel.z));
  outward = sign(ray) * step(travel, vec3(path));
  floorHit = outward.y < 0;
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
      // The tank's glass panes are flat. A pane between water and air
      // refracts like a direct water-air interface, so only its normal is
      // needed; the fill gradient there is a staircase.
      if (scene == fillScene && point.y < 28.) {
        if (point.x > 43.2 && ray.x > 0. && bore(point) > 0.)
          outward = vec3(1, 0, 0);
        else if (point.x < 1.8 && ray.x < 0.)
          outward = vec3(-1, 0, 0);
        else if (point.z < 1.8 && ray.z < 0.)
          outward = vec3(0, 0, -1);
        else if (point.z > 22.2 && ray.z > 0.)
          outward = vec3(0, 0, 1);
      }
      break;
    }
    previous = t;
  }
  return path;
}
vec3 waterExtinction() {
  if (scene == fillScene)
    return vec3(.52, .20, .12);
  return absorption > 1 ? vec3(0.11, 0.39, 1.0) * absorption
                        : vec3(1.63, 0.62, 0.32);
}
vec3 transmit(vec3 entry, vec3 ray, vec3 normal) {
  vec3 p = clamp(entry, vec3(1.001), vec3(grid.xyz) - 1.001);
  float lighting = 0.48 + 0.52 * max(0.0, dot(keyDirection, normal));
  vec3 scatter =
      absorption > 1 ? vec3(0.18, 0.042, 0.003) : vec3(0.002, 0.045, 0.085);
  // Follow light reflected inside the water, including total internal
  // reflection at the free surface and the glass, for up to two bounces.
  vec3 radiance = vec3(0), throughput = vec3(1);
  int bounces = scene == fillScene ? 3 : 1;
  for (int bounce = 0; bounce < bounces; bounce++) {
    vec3 outward;
    bool floorHit;
    float path = marchLiquid(p, ray, outward, floorHit);
    vec3 transmittance = exp(-waterExtinction() * (path * cellMeters));
    radiance += throughput * scatter * lighting * (1. - transmittance);
    throughput *= transmittance;
    vec3 hit = p + path * ray;
    if (floorHit) {
      radiance += throughput * floorLight(hit.xz);
      break;
    }
    outward = normalize(outward);
    float reflectance =
        fresnel(clamp(dot(ray, outward), 0, 1), refractiveIndex);
    if (reflectance < 1.)
      radiance += throughput * (1. - reflectance) *
                  environment(hit, refract(ray, -outward, refractiveIndex));
    vec3 bounceRay = reflect(ray, outward);
    if (bounce == bounces - 1 || reflectance < .05) {
      float floorPath =
          bounceRay.y < -0.001 ? clamp((1 - hit.y) / bounceRay.y, 0, 45) : 14;
      radiance += throughput * reflectance *
                  attenuate(environment(hit, bounceRay), floorPath, .65);
      break;
    }
    throughput *= reflectance;
    ray = bounceRay;
    p = clamp(hit - outward * .35, vec3(1.001), vec3(grid.xyz) - 1.001);
  }
  return radiance;
}
