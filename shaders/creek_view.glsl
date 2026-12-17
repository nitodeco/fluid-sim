vec4 plate(vec2 uv) {
  ivec2 texel = ivec2(clamp(uv, vec2(0), vec2(.99999)) * vec2(1586, 992));
  return unpackUnorm4x8(background[texel.x + 1586 * texel.y]);
}
vec4 column(int i) {
  vec4 w = water[i];
  return vec4(bed(i) + w.x, w.x, w.w, sand[i].x);
}
vec4 surface(vec2 p) {
  vec2 a =
      clamp((p + origin) / cellMeters - .5, vec2(0), vec2(grid.xz) - 1.001);
  int i = at(ivec2(a));
  vec2 f = fract(a);
  return mix(mix(column(i), column(i + 1), f.x),
             mix(column(i + grid.x), column(i + grid.x + 1), f.x), f.y);
}
void advect(int i) {
  vec4 t = tracers[i];
  vec4 w = water[nearest(t.xy)];
  vec2 v = velocity(w);
  t.xy += offshore * v;
  t.z = mix(t.z, w.w, clamp(7. * offshore, 0., 1.));
  if (offshore > 0. &&
      (t.y < .3 || t.y > 64. || w.x < .012 ||
       hash(vec2(i % 16384, i / 16384) + floor(simulationSeconds * 60.)) <
           offshore * .14)) {
    vec2 seed = vec2(i % 16384, i / 16384) + simulationSeconds;
    t.xy = vec2(7.4 * (hash(seed + 18.) - .5), mix(1., 63.9, hash(seed + 13.)));
    t.z = 0.;
  }
  tracers[i] = t;
  if (t.z < .06 || t.y <= 2.)
    return;
  vec2 uv = project(t.xy);
  uv.y -= 1.65 * (bed(nearest(t.xy)) + w.x - grade * t.y) / t.y;
  vec2 pixel = (.5 + (uv - .5) * zoom) * screen;
  if (any(lessThan(pixel, vec2(0))) ||
      any(greaterThanEqual(pixel, vec2(screen))))
    return;
  ivec2 pos = ivec2(pixel);
  atomicAdd(spray[pos.y * screen.x + pos.x], uint(t.z * (32. + 200. * t.w)));
}
float fractal(vec2 p) {
  return .52 * noise(p) + .27 * noise(p * 2.15 + 7.) + .135 * noise(p * 4.3) +
         .075 * noise(p * 9.1);
}
vec3 environment(vec3 r) {
  vec2 uv = vec2(.5 + atan(r.x, r.z) * .38, .242 - r.y * .53);
  uv.x = abs(fract(uv.x * .5) * 2. - 1.);
  vec3 sky =
      mix(vec3(.69, .81, .94), vec3(.29, .49, .76), smoothstep(.2, .8, r.y));
  vec3 canyon = plate(vec2(uv.x, clamp(uv.y, .001, .278))).rgb;
  return mix(canyon * canyon, sky, smoothstep(.35, .68, r.y));
}
vec3 stone(vec2 p, float h, vec3 n) {
  p.y += 1.17 * h;
  p.x += .22 * h;
  float mottling = fractal(p * 6.);
  float grit = noise(p * 120.);
  float fissure = smoothstep(
      .012, .065, abs(fractal(p * vec2(1.7, 7.) + mottling * .65) - .37));
  vec3 tint = mix(vec3(.054, .059, .068), vec3(.22, .19, .16),
                  smoothstep(.27, .75, mottling));
  vec3 sun = normalize(vec3(-.69, .55, .44));
  vec2 tc = p * vec2(.45, .65) + mottling * .06;
  vec3 basalt = plate(vec2(.8, .32) + .064 * sin(tc * 3.14)).rgb;
  tint = mix(tint, basalt * basalt, .69);
  return tint * (.63 + .37 * fissure) * (.56 + .78 * grit) *
         (.22 + .95 * smoothstep(.01, .27, h)) *
         (vec3(.38, .47, .65) + vec3(1.12, .96, .78) * max(0., dot(n, sun)));
}
void shade(int i) {
  vec2 uv = (vec2(i % screen.x, i / screen.x) + .5) / screen;
  vec2 view = .5 + (uv - .5) / zoom;
  vec4 photo = plate(view);
  if (photo.a > .5) {
    image[i] = packUnorm4x8(vec4(photo.bgr, 1));
    return;
  }
  vec2 p = toWorld(view);
  float z = min(63.8, p.y);
  vec2 axis = vec2((view.x - .5) / 1.03, 1.);
  float slope = (view.y - .243) / 1.65;
  float cameraHeight = 3.45 / 1.65;
  z = max(1., .51 * z);
  float prev = z;
  for (int k = 0; k < 92; k++) {
    float gap = cameraHeight - (slope - grade) * z - surface(axis * z).x;
    if (gap <= 0. || z >= 63.8)
      break;
    prev = z;
    z = min(63.8, z + max(.018, min(.35 * gap / max(.15, slope), .28)));
  }
  for (int k = 0; k < 6; k++) {
    float m = .5 * (prev + z);
    if (cameraHeight - (slope - grade) * m > surface(axis * m).x)
      prev = m;
    else
      z = m;
  }
  p = z * axis;
  vec4 sampleWater = surface(p);
  float h = sampleWater.x - grade * z;
  float depth = sampleWater.y;
  float footprint = max(cellMeters * .72, z / 850.);
  vec2 dx = vec2(footprint, 0);
  vec2 grad = vec2(surface(p + dx).x - surface(p - dx).x,
                   surface(p + dx.yx).x - surface(p - dx.yx).x) /
              (2. * footprint);
  vec3 ray = normalize(vec3(axis.x, grade - slope, 1.));
  vec3 normal = normalize(vec3(-grad.x, 1., -grad.y));
  vec3 dry = stone(p, h, normal);
  float shade = 1.;
  for (int j = 1; j <= 6; j++) {
    float offset = .055 * j * j;
    float height = surface(p + vec2(-.76, .66) * offset).x;
    shade = min(shade,
                1. - .73 * smoothstep(.0, .11 + offset * .24,
                                      height - sampleWater.x - offset * .38));
  }
  dry *= shade;
  vec3 rgb = dry;
  if (depth > .002) {
    int index = nearest(p);
    vec2 flow = velocity(water[index]);
    float seconds = simulationSeconds;
    float phase = fract(seconds * 1.9);
    vec2 drift = vec2(.22 * flow.x, -.77 + .34 * flow.y);
    vec2 a = p - drift * (phase - .5) / 1.9;
    vec2 b = p - drift * (fract(phase + .5) - .5) / 1.9;
    float blend = abs(phase * 2. - 1.);
    vec2 warp = vec2(noise(p * 1.4), noise(p * 2.5 + 3.));
    a += .16 * warp;
    b += .16 * warp;
    float ripple =
        mix(fractal(a * vec2(13., 24.)), fractal(b * vec2(13., 24.)), blend);
    float crosswave = mix(noise(a * vec2(27., 14.) + 8.),
                          noise(b * vec2(27., 14.) + 8.), blend);
    float grainy = noise(p * 130. + seconds * 6.);
    float aeration = sampleWater.z;
    float rough =
        .33 + .43 * aeration + .25 * smoothstep(.15, .55, length(grad));
    vec2 ridges = vec2(fractal(3.9 * a + warp), fractal(4.3 * a + 17.));
    ridges = mix(ridges, vec2(fractal(3.9 * b + warp), fractal(4.3 * b + 17.)),
                 blend);
    grad += .39 * (ridges - .5);
    grad *= .91;
    grad += rough * (vec2(crosswave, ripple) - .5) + .08 * (grainy - .5);
    normal = normalize(vec3(-grad.x, 1., -grad.y));
    vec3 reflected = reflect(ray, normal);
    vec3 transmitted = refract(ray, normal, 1. / 1.333);
    float lengthM = min(3., depth / max(.18, -transmitted.y));
    vec2 bottom = p + transmitted.xz * lengthM;
    float load = clamp(sand[index].y / max(.01, depth) * 115., 0., 1.);
    vec3 extinction = vec3(3.9, 1.22, .96) + vec3(.8, 1.15, 1.75) * load;
    vec3 through = exp(-extinction * (lengthM + depth));
    vec3 gravel = mix(vec3(.038, .044, .048), vec3(.35, .254, .14),
                      fractal(bottom * 4.)) *
                  (.34 + .67 * noise(bottom * 76.));
    vec3 volume = mix(vec3(.004, .048, .077), vec3(.08, .067, .042), load) *
                  (.65 + .4 * ripple);
    vec3 body = mix(volume, gravel, through);
    float cosine = clamp(dot(normal, -ray), 0., 1.);
    float f = .02037 + .97963 * pow(1. - cosine, 5.);
    vec3 reflectedSky = environment(reflected);
    reflectedSky =
        .5 * reflectedSky +
        .25 * (environment(normalize(reflected + vec3(.11, .055, 0))) +
               environment(normalize(reflected - vec3(.11, .055, 0))));
    reflectedSky = mix(reflectedSky, vec3(.35, .52, .7), .06);
    float undercut = smoothstep(0., .32, depth);
    vec3 waterColor = mix(body, reflectedSky * vec3(.7, .82, .98), f) *
                      mix(.23, 1., undercut);
    waterColor *= .39 + .61 * shade;
    float glare =
        pow(max(0., dot(reflected, normalize(vec3(-.28, .41, 1.)))), 420.);
    waterColor += vec3(1., .89, .71) * glare * .42;
    float streak = mix(fractal(a * vec2(5., 2.) + warp),
                       fractal(b * vec2(5., 2.) + warp), blend);
    float pattern = 1.48 * (ripple - .5) + .93 * (streak - .5) +
                    .59 * (grainy - .5) + .72 * (ridges.x - .5);
    float wash =
        clamp(1.59 * aeration + .19 * smoothstep(.09, .6, length(grad)) +
                  .24 * (1. - undercut),
              0., 1.1);
    wash *= .65 + .78 * streak;
    float foam =
        smoothstep(.17, .95, wash + pattern) * smoothstep(.015, .23, wash);
    foam = mix(foam, .82, .16 * wash);
    foam += min(.75, float(spray[i]) * .0016 * min(1., z * z * .007));
    vec3 white = vec3(.74, .85, 1.) * (.46 + .5 * ripple + .29 * grainy) *
                 (.55 + .45 * shade);
    waterColor = mix(waterColor, white, clamp(foam, 0., 1.));
    waterColor *= .64 + .36 * smoothstep(.0, 1.3, 4. - abs(p.x));
    rgb = mix(dry, waterColor, smoothstep(.002, .032, depth));
  }
  if (calm != 0) {
    float amount = 1. - exp(-abs(sampleWater.w) * 600.);
    rgb = mix(rgb,
              sampleWater.w < 0. ? vec3(.97, .09, .015) : vec3(.03, .78, .49),
              amount * .94);
  }
  rgb = mix(rgb, vec3(.39, .5, .65), .23 * smoothstep(12., 64., z));
  image[i] = packUnorm4x8(vec4(sqrt(clamp(rgb.bgr, 0., 1.)), 1));
}
