const int falls = 4, turbine = 5, blast = 6, dropScene = 7, pipes = 8,
          cageScene = 9, fillScene = 10;
bool fallingBody() { return scene == dropScene || scene == cageScene; }
const int mistSlots = 32768;
const vec3 hub = vec3(36, 17, 16);
float boxDistance(vec3 q, vec3 halfSize) {
  vec3 d = abs(q) - halfSize;
  return length(max(d, 0)) + min(0., max(d.x, max(d.y, d.z)));
}
float ledge(vec3 p) {
  if (scene == falls && p.x < 21)
    return 34.;
  if (scene == turbine && p.x < 20)
    return 32.;
  return 1.;
}
vec2 sector(vec2 p, float angle) {
  float c = cos(angle), s = sin(angle);
  vec2 q = mat2(c, -s, s, c) * p;
  if (q.x < 0.)
    q = -q;
  if (abs(q.y) > q.x)
    q = sign(q.y) * vec2(q.y, -q.x);
  return q.y > .41421356 * q.x    ? vec2(q.x + q.y, q.y - q.x) * .70710678
         : q.y < -.41421356 * q.x ? vec2(q.x - q.y, q.y + q.x) * .70710678
                                  : q;
}
float rotor(vec3 p) {
  vec3 q = p - hub;
  vec2 r = sector(q.xy, body.x);
  float shaft = max(length(q.xy) - 2.4, abs(q.z) - 14.);
  float blade = boxDistance(vec3(r.x - 7., r.y + .17 * (r.x - 7.), q.z),
                            vec3(5.5, .72, 8));
  return min(shaft, blade);
}
float casting(vec3 p) {
  vec3 q = p - vec3(36, body.z, 16);
  if (scene == cageScene) {
    q = abs(q);
    vec3 ribs = abs(q - vec3(7, 5, 7));
    float bars =
        min(min(max(ribs.x, ribs.y), max(ribs.y, ribs.z)), max(ribs.x, ribs.z));
    float uprights = max(q.y - 5., min(max(q.x, ribs.z), max(q.z, ribs.x)));
    return max(max(max(q.x, q.z) - 7., q.y - 5.), min(bars, uprights)) - .98;
  }
  vec2 spoke = sector(q.xz, 0.);
  float ring = length(vec2(length(q.xz) - 9., q.y)) - 1.75;
  float arms =
      boxDistance(vec3(spoke.x - 5., q.y, spoke.y), vec3(4., 1.1, .95));
  float bore = max(abs(length(q.xz) - 2.5) - 1., abs(q.y) - 2.6);
  return min(ring, min(arms, bore));
}
vec2 pipeCenter(float x, float branch) {
  float t = clamp((x - 10.) / 33., 0., 1.);
  return vec2(37. - .37 * x + 1.6 * sin(6.283185 * t),
              16. + branch * 7.4 * sin(3.141593 * t));
}
float pipeGap(vec3 p) {
  return 3.9 - length(p.yz - pipeCenter(p.x, p.z >= 16. ? 1. : -1.));
}
float chute(vec3 p) {
  float floorY = 12. - .55 * (p.x - 49.);
  float side = abs(p.z - 16. - 4. * sin((p.x - 49.) * .19));
  return max(max(45. - p.x, p.x - 66.),
             max(max(side - 7., floorY - 1. - p.y),
                 min(p.y - floorY, max(6. - side, p.y - floorY - 6.))));
}
float bore(vec3 p) {
  return length(p.yz - vec2(21.8 - .55 * (p.x - 44.), 12.)) - 5.5;
}
float plumbing(vec3 p) {
  float pipe = max(abs(bore(p) - .55) - .55, abs(p.x - 49.) - 5.);
  float nozzle = boxDistance(p - vec3(5.5, 35., 12.), vec3(4.5, 1., 8.5));
  float riser = boxDistance(p - vec3(2., 31., 12.), vec3(.95, 3.8, 7.8));
  return min(pipe, min(nozzle, riser));
}
float geometry(vec3 p) {
  if (scene == fillScene) {
    float wall = max(max(abs(p.x - 44.65) - .65, p.y - 28.), -bore(p));
    return min(wall, plumbing(p));
  }
  if (scene == falls || scene == turbine) {
    float rock = min(max(p.x - (scene == falls ? 21. : 20.),
                         p.y - (scene == falls ? 34. : 32.)),
                     max(max(p.x - 20., 8. - abs(p.z - 16.)), p.y - 39.));
    return scene == falls ? rock : min(rock, rotor(p));
  }
  if (fallingBody())
    return casting(p);
  if (scene == pipes)
    return min(max(abs(pipeGap(p) + .7) - .7, p.x - 48.), chute(p));
  return 100.;
}
vec3 solidNormal(vec3 p) {
  vec2 e = vec2(.035, 0);
  vec3 g = vec3(geometry(p + e.xyy) - geometry(p - e.xyy),
                geometry(p + e.yxy) - geometry(p - e.yxy),
                geometry(p + e.yyx) - geometry(p - e.yyx));
  return length(g) > .0001 ? normalize(g) : vec3(0, 1, 0);
}
vec3 boundaryVelocity(vec3 p) {
  if (scene == fillScene && p.y == 34. && p.x >= 7. && p.x < 10. &&
      abs(p.z - 12.) < 8.)
    return vec3(0, -12.5, 0);
  if (scene == turbine && p.x > 21.)
    return body.y * vec3(hub.y - p.y, p.x - hub.x, 0);
  if (fallingBody())
    return vec3(0, body.w, 0);
  return vec3(0);
}
