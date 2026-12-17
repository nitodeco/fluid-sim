vec3 column(int id) {
  vec4 w = water[id];
  return vec3(w.x + bottom[id].x, w.x, w.w);
}
vec3 surface(vec2 p, out vec2 slope) {
  vec2 q =
      clamp(p / cellMeters + origin() - .5, vec2(0), vec2(grid.xz) - 1.001);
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
float dune(vec2 p) {
  float warp = noise2(p * .39) + .48 * noise2(p * 1.41);
  return .8 + .13 * noise2(p * 4.) + .036 * sin(p.y * 8. + warp * 8.) +
         .16 * warp;
}
void shade(int id) {
  vec2 uv = (vec2(id % screen.x, id / screen.x) + .5) / vec2(screen) - .5;
  vec3 eye = camera(), ray = normalize(viewRay(uv));
  vec3 sky =
      mix(vec3(.78, .89, .98), vec3(.18, .47, .86), smoothstep(.0, .48, ray.y));
  float t = eye.y / max(.001, -ray.y);
  vec2 slope;
  for (int k = 0; k < 5; k++) {
    float h = surface(eye.xz + ray.xz * t, slope).x;
    t = mix(t, (eye.y - h) / max(.001, -ray.y), .77);
  }
  vec2 p = eye.xz + ray.xz * t;
  vec3 w = surface(p, slope);
  vec3 sun = normalize(vec3(-.4, .51, -1));
  float sand = dune(p);
  vec3 normal = normalize(vec3(-slope.x, 1, -slope.y));
  vec3 beach =
      vec3(.86, .65, .39) * sand * (.48 + .85 * max(0., dot(normal, sun)));
  vec3 color = beach * mix(.49, 1., smoothstep(.1, 1.18, w.x));
  if (w.y > .002) {
    float time = simulationSeconds;
    vec2 r = p + vec2(.31, -.71) * time;
    vec2 warp = vec2(noise2(.59 * r), noise2(.77 * r + 16.));
    float chop = noise2(1.63 * r + warp);
    vec2 waves = p + .38 * warp;
    vec2 micro = vec2(sin(dot(waves, vec2(1.4, 2.7)) - 4. * time),
                      cos(dot(waves, vec2(-.87, 3.8)) - 4.9 * time));
    micro += .67 * vec2(sin(6. * waves.x + 4. * chop + 5. * p.y - 6. * time),
                        cos(8. * waves.y + 3. * chop + 3. * p.x - 8. * time));
    micro += .52 * vec2(noise2(r * 4.), noise2(4. * r + 32.)) - .26;
    slope += .052 * micro * (1. - smoothstep(80., 225., t));
    normal = normalize(vec3(-slope.x, 1, -slope.y));
    vec3 reflected = reflect(ray, normal);
    float fresnel =
        .021 + .979 * pow(1. - clamp(dot(-ray, normal), 0., 1.), 5.);
    vec3 refracted = refract(ray, normal, .75);
    vec2 bedPoint = p + refracted.xz * w.y / (-refracted.y);
    vec2 bedSlope;
    vec3 sampleBed = surface(bedPoint, bedSlope);
    float path = max(0., w.x - sampleBed.x + sampleBed.y) / (-refracted.y);
    float caustic = noise2(bedPoint * 1.25 + warp * 1.8) - .48;
    vec3 transmission = exp(-vec3(.73, .32, .27) * path);
    vec3 sea =
        mix(vec3(.004, .064, .125), vec3(.012, .43, .39), exp(-.30 * path));
    vec3 sandLight = vec3(.83, .68, .39) * dune(bedPoint) *
                     (.72 + .32 * exp(-190. * caustic * caustic));
    vec3 light = mix(sea, sandLight, transmission);
    float glint = max(0., dot(reflected, sun));
    vec3 env = mix(sky, vec3(.17, .48, .86), smoothstep(.1, .85, reflected.y));
    light =
        mix(light, env, fresnel) +
        vec3(1., .89, .71) * (.125 * pow(glint, 95.) + 2. * pow(glint, 1600.));
    float bubbles = noise2(r * 4. + warp * 2.);
    float streak = noise2(p * .95 + warp * 2. + time * .23);
    float foam = smoothstep(.0, .32, w.z) *
                 smoothstep(.22, 1.22,
                            w.z + .68 * (streak - .5) + .52 * (bubbles - .5) +
                                .42 * (chop - .5));
    color =
        mix(color, mix(light, vec3(.87, .94, .96) * (.77 + .3 * bubbles), foam),
            smoothstep(.002, .12, w.y));
  }
  vec2 extent = vec2(abs(p.x), -p.y) / (cellMeters * origin());
  float edge = max(extent.x, extent.y);
  vec3 farColor = mix(vec3(.105, .27, .39), sky, smoothstep(-.19, .015, ray.y));
  color = mix(color, farColor, smoothstep(.73, 1., edge));
  color = mix(color, sky, .23 * smoothstep(85., 350., t));
  rgba[id] = packUnorm4x8(vec4(sqrt(max(color.bgr, vec3(0))), 1));
}
