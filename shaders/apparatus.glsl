float visibleSolid(vec3 p) {
  if (scene == fillScene)
    return plumbing(p);
  float d = geometry(p);
  if (scene == pipes && p.x < 48.) {
    vec2 delta = p.yz - pipeCenter(p.x, p.z >= 16. ? 1. : -1.);
    float cut = dot(delta, vec2(.88, .475));
    float band = abs(mod(p.x + 4., 8.) - 4.) - .34;
    d = max(d, min(cut, band));
  }
  return d;
}
vec3 glassTank(vec3 eye, vec3 ray, float limit, vec3 color) {
  vec3 normal;
  vec3 low = vec3(1), high = vec3(44, 28, 23);
  vec2 hit = interval(eye, ray, low, high, normal);
  if (hit.y <= hit.x || hit.x > limit)
    return color;
  for (int j = 1; j >= 0; j--) {
    vec3 p = eye + ray * hit[j];
    if (hit[j] > limit + .2 || (p.x > 43.99 && bore(p) < 0.))
      continue;
    vec3 d = min(p - low, high - p);
    float edge = max(min(d.x, d.y), min(d.z, max(d.x, d.y)));
    bool rim = p.y > 27.99;
    if (rim && edge > .25)
      continue;
    vec3 n = d.x < d.y && d.x < d.z ? vec3(1, 0, 0)
             : d.z < d.y            ? vec3(0, 0, 1)
                                    : vec3(0, 1, 0);
    float f = .04 + .96 * pow(1. - abs(dot(normalize(ray), n)), 5.);
    vec3 shine = vec3(.54, .78, .93) * (.28 + .72 * smoothstep(1., 28., p.y));
    color = mix(color * vec3(.97, .994, 1.), shine, f * .73);
    color =
        mix(color, vec3(.45, .82, .87), .8 * (1. - smoothstep(.06, .17, edge)));
  }
  return color;
}
vec2 apparatus(vec3 eye, vec3 direction) {
  vec3 side;
  vec2 bounds = interval(
      eye, direction, vec3(1),
      scene == fillScene ? vec3(grid.xyz) - 1. : vec3(71, 50, 31), side);
  float depth = 400.;
  vec3 color = mix(vec3(.021, .036, .061), vec3(.16, .23, .32),
                   smoothstep(-.8, .34, direction.y));
  if (direction.y < 0.) {
    float ground = (1. - eye.y) / direction.y;
    vec3 base = eye + direction * ground;
    if (ground > 0. && ground < 400.) {
      depth = ground;
      float edge = max(abs(base.x - 36.) - 35., abs(base.z - 16.) - 15.);
      color = sand(base.xz) * (.42 + .35 * smoothstep(-1., 1., edge));
      color *= 1. - .75 * smoothstep(0., 45., edge);
      color = mix(color, vec3(.16, .23, .32), smoothstep(70., 250., edge));
      if (scene == fillScene) {
        vec2 lines = abs(fract(base.xz / 6.) - .5);
        color = vec3(.13, .185, .23) *
                (.8 + .2 * smoothstep(.0, .018, min(lines.x, lines.y)));
        color *= 1. - .6 * smoothstep(10., 70., edge);
      }
      if (edge < 12. && scene != blast) {
        float visibility = 1.;
        for (int i = 1; i <= 16; i++) {
          vec3 samplePoint = base + keyDirection * (2.5 * i);
          if (samplePoint.x > 1. && samplePoint.z > 1. && samplePoint.z < 31.)
            visibility =
                min(visibility, smoothstep(.0, 2.4, geometry(samplePoint)));
        }
        color *= .54 + .46 * visibility;
      }
    }
  }
  float t = max(0., bounds.x);
  if (scene != blast && t < bounds.y) {
    for (int step = 0; step < 110 && t < min(bounds.y, depth); step++) {
      vec3 p = eye + direction * t;
      float gap = visibleSolid(p);
      if (gap < .035) {
        depth = t;
        vec3 n = solidNormal(p);
        if (step == 0)
          n = side;
        vec3 base = vec3(.11, .23, .31);
        if (scene == fillScene)
          base = vec3(.18, .28, .37) * (.58 + .42 * abs(n.y)) +
                 vec3(.38, .47, .54) *
                     pow(abs(dot(n, normalize(vec3(.1, .76, .65)))), 18.);
        if (fallingBody() || scene == turbine && p.x > 21.)
          base = vec3(.82, .31, .065);
        if (scene == falls || scene == turbine && p.x < 21.)
          base = sand(p.xz + p.y) * .71;
        if (scene == pipes && abs(mod(p.x + 4., 8.) - 4.) < .36)
          base = vec3(.93, .42, .09);
        color = base * (.32 + .93 * max(0., dot(n, keyDirection))) +
                vec3(.81, .87, 1.) * .56 *
                    pow(max(0., dot(reflect(normalize(direction), n),
                                    keyDirection)),
                        34.);
        break;
      }
      t += max(.035, gap * (scene == pipes ? .38 : .73));
    }
  }
  return vec2(depth, uintBitsToFloat(packUnorm4x8(vec4(color, 0))));
}
