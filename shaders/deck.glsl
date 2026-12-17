const vec2 ringCenterMeters = vec2(-1.32, 1.89);
const float ringRadius = 0.30;
const float tubeRadius = 0.08;

vec3 deckLight(vec2 point, float border, float occlusion) {
  vec2 p = point * cellMeters;
  float distanceMeters = border * cellMeters;
  vec2 tile = abs(fract(p / vec2(0.60, 0.30)) - 0.5);
  vec2 seam = (0.5 - tile) * vec2(0.60, 0.30);
  float joint = smoothstep(0.0, 0.009, min(seam.x, seam.y));
  vec2 block = floor(p / vec2(0.60, 0.30));
  float variation = fract(52.982 * fract(dot(block, vec2(0.06711, 0.00584))));
  vec3 slate =
      mix(vec3(0.051, 0.074, 0.097), vec3(0.076, 0.105, 0.133), variation);
  vec3 material = slate * (0.63 + 0.37 * joint);
  if (distanceMeters < 0.24) {
    vec2 gap = abs(point) - 0.5 * grid.xz + 1;
    float along = (gap.x > gap.y ? p.y : p.x);
    float slot = abs(fract(along / 0.032) - 0.5);
    float grate = smoothstep(0.12, 0.38, slot);
    float rim = min(distanceMeters - 0.085, 0.225 - distanceMeters);
    material =
        mix(vec3(0.27, 0.33, 0.36), vec3(0.025, 0.04, 0.055) + 0.16 * grate,
            smoothstep(0, 0.012, rim));
    material *= 0.56 + 0.44 * smoothstep(0, 0.012, 0.24 - distanceMeters);
  }
  vec2 fromRing = p - ringCenterMeters;
  float contact = abs(length(fromRing) - ringRadius);
  float castDistance =
      abs(length(fromRing + tubeRadius * keyDirection.xz / keyDirection.y) -
          ringRadius);
  float shade = (1 - 0.65 * exp(-contact * contact * 160)) *
                (0.32 + 0.68 * smoothstep(0.045, 0.135, castDistance));
  if (scene == fillScene)
    shade = 1.;
  float lightPool = exp(-0.066 * dot(p, p));
  vec3 lighting = vec3(0.17, 0.22, 0.32) + keyRadiance * lightPool * shade;
  return material * lighting * (1 - occlusion * vec3(0.8, 0.67, 0.48)) *
         (0.58 + 0.42 * smoothstep(0, 0.08, distanceMeters));
}

vec3 lifeRing(vec2 floorMeters, vec3 ray, float travelMeters, vec3 background) {
  vec3 base = vec3(floorMeters.x - ringCenterMeters.x, -tubeRadius,
                   floorMeters.y - ringCenterMeters.y);
  float distanceBack =
      clamp(dot(base, ray), 0, min(travelMeters, -2 * tubeRadius / ray.y));
  vec3 closest = base - distanceBack * ray;
  if (dot(closest, closest) > 0.15)
    return background;
  float t =
      min(travelMeters, min(-2 * tubeRadius / ray.y, distanceBack + 0.39));
  for (int step = 0; step < 24 && t > 0; step++) {
    vec3 p = base - t * ray;
    float radial = length(p.xz);
    float gap = length(vec2(radial - ringRadius, p.y)) - tubeRadius;
    if (gap < 0.0007) {
      vec2 axis = p.xz / radial;
      vec3 normal = normalize(p - ringRadius * vec3(axis.x, 0, axis.y));
      float band = abs(dot(axis, vec2(0.89, 0.456)));
      float tape =
          1 - smoothstep(0.15, 0.17, min(band, sqrt(max(0, 1 - band * band))));
      vec3 albedo = mix(vec3(0.93, 0.095, 0.012), vec3(0.86, 0.88, 0.85), tape);
      float diffuse = max(0, dot(normal, keyDirection));
      float highlight =
          pow(max(0, dot(reflect(ray, normal), keyDirection)), 38);
      return albedo * (vec3(0.24, 0.28, 0.35) * (0.72 + 0.28 * normal.y) +
                       keyRadiance * diffuse) +
             0.28 * highlight;
    }
    t -= gap;
  }
  return background;
}
