float grain(vec2 p) {
  vec3 v = fract(p.xyx * vec3(0.1031, 0.1030, 0.0973));
  v += dot(v, v.yzx + 33.33);
  return fract((v.x + v.y) * v.z);
}
float noise2(vec2 p) {
  vec2 i = floor(p), f = smoothstep(vec2(0), vec2(1), fract(p));
  return mix(mix(grain(i), grain(i + vec2(1, 0)), f.x),
             mix(grain(i + vec2(0, 1)), grain(i + 1), f.x), f.y);
}
float hillside(vec2 p) {
  float h = bed(p);
  float bank = smoothstep(3, 14, h - riverFloor(p.x));
  float ridge = 10 + 7 * noise2(p * 0.063) + 5 * noise2(p * 0.19);
  float slope = min(h - riverFloor(p.x), ridge);
  float rough =
      2.8 * (noise2(p * 0.44) - 0.5) + 0.75 * (noise2(p * 1.35) - 0.5);
  float cliff = max(1 - smoothstep(-7, 1, p.x), smoothstep(118, 125, p.x));
  float shoulder = smoothstep(2.4, 8.0, slope);
  float rocks = max(0, noise2(p * 0.23) - 0.58);
  return riverFloor(p.x) + mix(slope, ridge, cliff) + max(bank, cliff) * rough +
         shoulder * rocks * 6;
}
vec3 gravel(vec2 p) {
  float grainy = noise2(p * 2.7);
  float gravelLight = 0.36 + 0.38 * noise2(p * 0.71) + 0.46 * grainy;
  return mix(vec3(0.24, 0.20, 0.135), vec3(0.32, 0.36, 0.35),
             noise2(p * 0.22)) *
         gravelLight;
}
vec3 hillColor(vec3 p, vec3 normal) {
  vec2 q = p.xz + vec2(0.73, -0.5) * p.y;
  float detail = noise2(q * 3.1);
  float patches = noise2(q * 0.35);
  float altitude = p.y - riverFloor(p.x);
  float grass = smoothstep(2.8, 5, altitude + patches * 2.5) *
                smoothstep(0.65, 1.0, normal.y + 0.36 * patches) *
                smoothstep(0.2, 0.65, noise2(q * 0.088) + 0.4 * detail);
  vec3 moss = mix(vec3(0.012, 0.055, 0.042), vec3(0.17, 0.24, 0.074),
                  noise2(q * 0.121));
  vec3 stone =
      gravel(q) * (0.32 + 0.55 * patches) * (0.66 + 0.52 * noise2(q * 1.6));
  vec3 base = mix(stone, moss * (0.48 + 0.72 * patches + 0.49 * detail), grass);
  float shade = 0;
  for (int i = 1; i <= 5; i++) {
    vec3 checkPoint = p + keyDirection * (i * i * 0.73);
    shade =
        max(shade, smoothstep(0, 1.3, hillside(checkPoint.xz) - checkPoint.y));
  }
  if (scene == damScene && p.x > 48 && p.x < 60 && abs(p.z - 20) < 19)
    shade = max(shade, smoothstep(-1, 1, damTop - p.y - 2 * (p.x - 48)));
  float endShade = smoothstep(0, 7, min(p.x - 1, 117 - p.x));
  base *= 0.29 + 0.71 * endShade;
  return base *
         (vec3(0.24, 0.32, 0.46) * (0.58 + 0.42 * normal.y) +
          keyRadiance * max(0, dot(normal, keyDirection)) * (1 - 0.8 * shade));
}
vec2 interval(vec3 eye, vec3 direction, vec3 low, vec3 high, out vec3 normal) {
  vec3 inv = 1 / mix(direction, vec3(0.000001),
                     lessThan(abs(direction), vec3(0.000001)));
  vec3 a = (low - eye) * inv, b = (high - eye) * inv;
  vec3 near = min(a, b), far = max(a, b);
  float start = max(near.x, max(near.y, near.z));
  normal = -sign(direction) * step(vec3(start), near);
  return vec2(start, min(far.x, min(far.y, far.z)));
}
void concrete(vec3 eye, vec3 direction, vec3 low, vec3 high, vec3 material,
              inout float depth, inout vec3 color) {
  vec3 normal;
  vec2 hit = interval(eye, direction, low, high, normal);
  if (hit.x > hit.y || hit.x > depth || hit.x < 0)
    return;
  depth = hit.x;
  vec3 p = eye + depth * direction;
  vec2 uv = vec2(p.x + p.z, p.y + p.x);
  float seam = smoothstep(
      0.01, 0.045,
      min(abs(fract(uv.x * 0.25) - 0.5), abs(fract(uv.y * 0.25) - 0.5)));
  color = material * (0.82 + 0.17 * seam + 0.12 * noise2(uv * 3)) *
          (vec3(0.28, 0.36, 0.48) +
           keyRadiance * max(0, dot(normal, keyDirection)));
}
void drawDam(vec3 eye, vec3 direction, inout float depth, inout vec3 color) {
  vec3 boxNormal;
  vec2 bounds =
      interval(eye, direction, vec3(45, 0, 1), vec3(49, 41, 39), boxNormal);
  if (bounds.x > bounds.y || bounds.x > depth)
    return;
  vec3 cement = vec3(0.51, 0.49, 0.43), steel = vec3(0.075, 0.105, 0.135),
       paint = vec3(0.85, 0.19, 0.025);
  float lift = sill + gateOpen * gateLift;
  for (int i = 0; i < 2; i++) {
    float z = i == 0 ? 14 : 26;
    concrete(eye, direction, vec3(damX, 0, i == 0 ? 1 : 26),
             vec3(48, damTop, i == 0 ? 14 : 39), cement, depth, color);
    concrete(eye, direction, vec3(45.65, 7, z - 0.5), vec3(48.5, 26, z + 0.5),
             steel, depth, color);
    concrete(eye, direction, vec3(46.75, lift + 9, z + (i == 0 ? 1 : -1.3)),
             vec3(47.15, lift + 20, z + (i == 0 ? 1.3 : -1)), steel, depth,
             color);
  }
  concrete(eye, direction, vec3(46.5, lift, 14), vec3(47.5, lift + 12, 26),
           paint, depth, color);
  for (int i = 0; i < 4; i++)
    concrete(eye, direction, vec3(46.3, lift + 3 * i, 14),
             vec3(47.8, lift + 3 * i + 0.35, 26), steel, depth, color);
  concrete(eye, direction, vec3(45.7, 24, 1), vec3(48.3, 24.5, 39), cement,
           depth, color);
  concrete(eye, direction, vec3(45.9, 25.5, 13.4), vec3(48.1, 26.8, 26.6),
           steel, depth, color);
}
void footbridge(vec3 eye, vec3 direction, inout float depth, inout vec3 color) {
  vec3 stone = vec3(0.27, 0.26, 0.23), wood = vec3(0.31, 0.135, 0.052),
       iron = vec3(0.038, 0.043, 0.04);
  vec3 normal;
  vec2 bounds =
      interval(eye, direction, vec3(112, 0, 0), vec3(123, 19, 40), normal);
  if (bounds.x > bounds.y || bounds.x > depth)
    return;
  concrete(eye, direction, vec3(113, 0, 0), vec3(122, 10, 6), stone, depth,
           color);
  concrete(eye, direction, vec3(113, 0, 29), vec3(122, 10, 39), stone, depth,
           color);
  concrete(eye, direction, vec3(113, 9, 1), vec3(122, 10, 38), wood, depth,
           color);
  for (int side = 0; side < 2; side++) {
    float x = 113.5 + 8 * side;
    concrete(eye, direction, vec3(x - 0.35, 8.5, 2), vec3(x + 0.35, 9.7, 36),
             iron, depth, color);
    concrete(eye, direction, vec3(x - 0.21, 16, 2), vec3(x + 0.21, 16.5, 36),
             wood, depth, color);
    for (int post = 0; post < 7; post++) {
      float z = 3 + post * 5.25;
      concrete(eye, direction, vec3(x - 0.22, 10, z),
               vec3(x + 0.22, 16.4, z + 0.42), iron, depth, color);
    }
  }
}
vec2 landscape(vec3 eye, vec3 direction) {
  vec3 side;
  vec2 hit =
      interval(eye, direction, vec3(-45, -2, -90), vec3(175, 40, 125), side);
  float depth = 400;
  vec3 color = mix(vec3(0.028, 0.054, 0.082), vec3(0.22, 0.32, 0.39),
                   smoothstep(-1, 0.2, direction.y));
  if (hit.y >= hit.x && hit.y > 0) {
    float t = max(0, hit.x), prev = t;
    for (int i = 0; i < 110 && t <= hit.y; i++) {
      vec3 p = eye + t * direction;
      float gap = p.y - hillside(p.xz);
      if (gap < 0.015) {
        for (int refine = 0; refine < 5; refine++) {
          float mid = 0.5 * (prev + t);
          vec3 q = eye + direction * mid;
          if (q.y > hillside(q.xz))
            prev = mid;
          else
            t = mid;
        }
        depth = t;
        p = eye + depth * direction;
        if (t == hit.x) {
          float layers = noise2(vec2(p.x + p.z, p.y * 5) * 0.25);
          color =
              mix(vec3(0.023, 0.021, 0.019), vec3(0.15, 0.106, 0.074), layers) *
              smoothstep(-3, 6, p.y);
        } else {
          vec2 d = vec2(0.15, 0);
          vec3 normal =
              normalize(vec3(hillside(p.xz - d) - hillside(p.xz + d), 0.3,
                             hillside(p.xz - d.yx) - hillside(p.xz + d.yx)));
          color = hillColor(p, normal);
        }
        break;
      }
      prev = t;
      t += clamp(gap * 0.36, 0.18, 4);
    }
  }

  return vec2(depth, uintBitsToFloat(packUnorm4x8(vec4(color, 0))));
}

ivec2 terrainSize() { return (screen + terrainStride - 1) / terrainStride; }
vec4 terrainSample(ivec2 pixel) {
  ivec2 size = terrainSize();
  pixel = clamp(pixel, ivec2(0), size - 1);
  vec2 packed = terrainPixels[pixel.y * size.x + pixel.x];
  return vec4(unpackUnorm4x8(floatBitsToUint(packed.y)).rgb, packed.x);
}
vec4 backdropAt(ivec2 pos, vec3 eye, vec3 direction) {
  vec2 coord = (vec2(pos) + 0.5) / terrainStride - 0.5;
  ivec2 base = ivec2(floor(coord));
  vec4 result = terrainSample(base);
  if (terrainStride != 1) {
    vec2 f = fract(coord);
    result = mix(
        mix(result, terrainSample(base + ivec2(1, 0)), f.x),
        mix(terrainSample(base + ivec2(0, 1)), terrainSample(base + 1), f.x),
        f.y);
  }
  footbridge(eye, direction, result.w, result.rgb);
  if (scene == damScene)
    drawDam(eye, direction, result.w, result.rgb);
  return result;
}
vec3 streamLight(vec3 p, vec3 normal, vec3 ray, float foam) {
  vec3 refracted = refract(ray, normal, 1 / refractiveIndex);
  float path = clamp((p.y - bed(p.xz)) / max(0.25, -refracted.y), 0.0, 18.0);
  vec2 bottom = p.xz + path * refracted.xz;
  float focus = caustic(bottom);
  vec3 source = gravel(bottom) * (0.26 + 0.23 * focus);
  vec3 body = mix(vec3(0.008, 0.105, 0.145), source,
                  exp(-vec3(8.5, 3.9, 2.45) * path * cellMeters));
  vec3 reflected = reflect(ray, normal);
  float horizon =
      smoothstep(0.08, 0.57, reflected.y + 0.13 * sin(15 * reflected.x));
  vec3 skyLight =
      mix(vec3(0.047, 0.115, 0.085), vec3(0.67, 1.02, 1.28), horizon);
  body *= 0.26 + 0.74 * smoothstep(0, 6, min(p.x - 1, 114 - p.x));
  if (scene == damScene)
    body *= 0.55 + 0.45 * smoothstep(0, 4, abs(p.x - 47));
  float f = fresnel(clamp(dot(normal, -ray), 0, 1), 1 / refractiveIndex);
  return mix(body, skyLight, f) +
         keyRadiance * specularKey(normal, -ray, mix(0.075, 0.32, foam));
}
