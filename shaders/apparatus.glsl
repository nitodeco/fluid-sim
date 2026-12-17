float visibleSolid(vec3 p) {
  float d = geometry(p);
  if (scene == pipes && p.x < 48.) {
    vec2 delta = p.yz - pipeCenter(p.x, p.z >= 16. ? 1. : -1.);
    float cut = dot(delta, vec2(.88, .475));
    float band = abs(mod(p.x + 4., 8.) - 4.) - .34;
    d = max(d, min(cut, band));
  }
  return d;
}
vec2 apparatus(vec3 eye, vec3 direction) {
  vec3 side;
  vec2 bounds = interval(eye, direction, vec3(1), vec3(71, 50, 31), side);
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
        if (scene == dropScene || scene == turbine && p.x > 21.)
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
