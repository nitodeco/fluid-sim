vec3 column(int id) {
  vec4 w = water[id];
  return vec3(w.x + bottom[id].x, w.x, w.w);
}
vec3 surface(vec2 p, out vec2 slope) {
  vec2 q = clamp(p / cellMeters + .5 * vec2(grid.xz) - .5, vec2(0),
                 vec2(grid.xz) - 1.001);
  int id = indexOf(ivec2(q));
  vec2 f = fract(q);
  vec3 a = column(id), b = column(id + 1), c = column(id + grid.x),
       d = column(id + grid.x + 1);
  slope = vec2(mix(b.x - a.x, d.x - c.x, f.y), mix(c.x - a.x, d.x - b.x, f.x)) /
          cellMeters;
  return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);
}
float hash(vec2 p) {
  vec3 q = fract(p.xyx * vec3(.1031, .103, .0973));
  q += dot(q, q.yzx + 33.33);
  return fract((q.x + q.y) * q.z);
}
float noise2(vec2 p) {
  vec2 q = floor(p), f = fract(p);
  f = f * f * (3. - 2. * f);
  return mix(mix(hash(q), hash(q + vec2(1, 0)), f.x),
             mix(hash(q + vec2(0, 1)), hash(q + 1.), f.x), f.y);
}
void shade(int id) {
  vec2 uv = (vec2(id % screen.x, id / screen.x) + .5) / vec2(screen) - .5;
  vec3 eye = camera(), ray = normalize(viewRay(uv));
  vec3 sky = vec3(.69, .85, .98);
  float t = eye.y / max(.001, -ray.y);
  vec2 slope;
  for (int k = 0; k < 3; k++) {
    float h = surface(eye.xz + ray.xz * t, slope).x;
    t = (eye.y - h) / max(.001, -ray.y);
  }
  vec2 p = eye.xz + ray.xz * t;
  vec3 w = surface(p, slope);
  vec3 sun = normalize(vec3(-.4, .51, -1));
  float grain = noise2(p * 3.) + .5 * noise2(p * 8.);
  float sand = .86 + .15 * grain + .07 * sin(p.y * 8. + sin(2. * p.x)) +
               .1 * noise2(.26 * p);
  vec3 normal = normalize(vec3(-slope.x, 1, -slope.y));
  vec3 beach =
      vec3(.96, .79, .52) * sand * (.48 + .85 * max(0., dot(normal, sun)));
  vec3 color = beach * mix(.58, 1., smoothstep(.0, .84, w.x));
  if (w.y > .002) {
    float time = simulationSeconds;
    vec2 r = p + vec2(.31, -.71) * time;
    float chop = noise2(.73 * r);
    vec2 micro = vec2(cos(dot(p, vec2(3.1, 4.7)) - 5. * time + 4. * chop),
                      sin(dot(p, vec2(-1.4, 6.3)) - 6. * time + chop * 3.));
    micro += .55 * vec2(sin(r.y * 17. + 3. * chop + r.x * 7.),
                        cos(p.x * 11. + p.y * 13. - 10. * time + 4. * chop));
    slope += .041 * micro * (1. - smoothstep(110., 300., t));
    normal = normalize(vec3(-slope.x, 1, -slope.y));
    vec3 reflected = reflect(ray, normal);
    float fresnel =
        .021 + .979 * pow(1. - clamp(dot(-ray, normal), 0., 1.), 5.);
    vec2 bedPoint = p + refract(ray, normal, .75).xz * w.y;
    float caustic =
        sin(bedPoint.x * 3. + chop * 4.) + sin(bedPoint.y * 5. + chop * 5.);
    vec3 transmission = exp(-vec3(.64, .24, .21) * w.y);
    vec3 sea = mix(vec3(.008, .1, .17), vec3(.018, .39, .39), exp(-.27 * w.y));
    vec3 light = mix(sea, beach * (.88 + .35 * exp(-14. * caustic * caustic)),
                     transmission);
    float glint = max(0., dot(reflected, sun));
    vec3 env = mix(sky, vec3(.17, .48, .86), smoothstep(.1, .85, reflected.y));
    light =
        mix(light, env, fresnel) +
        vec3(1., .89, .71) * (.125 * pow(glint, 95.) + 2. * pow(glint, 1600.));
    float foam =
        smoothstep(.12, .95, w.z + .38 * (grain - .7) + .4 * (chop - .5));
    color = mix(color, mix(light, vec3(.93, .98, 1.), foam),
                smoothstep(.002, .09, w.y));
  }
  color = mix(color, sky, smoothstep(170., 720., t));
  rgba[id] = packUnorm4x8(vec4(sqrt(max(color.bgr, vec3(0))), 1));
}
