void seedExperiment(int id, bool inlet) {
  vec3 r = samplePoint(identities[id] + 1u);
  vec3 pos = vec3(1.25, 1.25, 1.25) + r * vec3(69.5, 10, 29.5);
  vec3 speed = vec3(0);
  if (scene == falls || scene == turbine) {
    if (inlet || id < 900 * samplesPerCell) {
      pos = vec3(1.3 + r.x * (inlet ? 2. : 18.),
                 (scene == falls ? 34.3 : 32.3) + r.y * 3.4, 9.3 + 13.4 * r.z);
      speed.x = scene == falls ? 18. : 38.;
    } else {
      pos = vec3(22. + 47. * r.x, 1.3 + r.y * (scene == falls ? 4.7 : 3.7),
                 1.3 + 29.4 * r.z);
      speed.x = 5.;
    }
  } else if (scene == pipes) {
    float x = 1.5 + r.x * (inlet ? 2. : 45.);
    float radius = 3.45 * sqrt(r.y);
    float angle = 12.56637 * r.z;
    pos = vec3(x, pipeCenter(x, r.z > .5 ? 1. : -1.) +
                      radius * vec2(cos(angle), sin(angle)));
    speed = vec3(33, -12.21, 0);
  }
  writeParticle(id, Particle(vec4(pos, surfaceRadius()), vec4(speed, 0)));
}
void solidContact(vec3 p, inout vec3 pos, inout vec3 velocity) {
  if (scene == fillScene && pos.x >= 44. && pos.x < 54. && p.x < 54. &&
      (p.x >= 44. || bore(pos) < -.16)) {
    vec2 center = vec2(21.8 - .55 * (pos.x - 44.), 12.);
    vec2 radial = pos.yz - center;
    if (length(radial) > 5.34) {
      vec2 axis = normalize(radial);
      vec3 normal = normalize(vec3(.55 * axis.x, axis));
      pos.yz = center + 5.34 * axis;
      velocity -= max(0., dot(velocity, normal)) * normal;
    }
    return;
  }
  if (scene == fillScene && pos.x < 42. && pos.y < 33.)
    return;
  if (fallingBody() && (abs(pos.y - body.z) > (scene == cageScene ? 6.3 : 3.) ||
                        abs(pos.x - 36.) > 11.2 || abs(pos.z - 16.) > 11.2))
    return;
  if (scene == turbine && pos.x > 21. &&
      (pos.x > 50. || abs(pos.y - 17.) > 14.))
    return;
  float gap = geometry(pos);
  if (gap >= .16)
    return;
  vec3 n = solidNormal(pos);
  if (scene == pipes && p.x < 48. && pos.x < 48. && pipeGap(p) > 0. &&
      pipeGap(pos) < -.7)
    n = -n;
  pos += n * (.16 - gap);
  float change = max(0., dot(boundaryVelocity(pos) - velocity, n));
  velocity += change * n;
  if (change > .1) {
    atomicAdd(contacts, 1u);
    if (scene == turbine && pos.x > 21.) {
      vec2 arm = pos.xy - hub.xy;
      atomicAdd(reaction, int(round(change * (arm.y * n.x - arm.x * n.y) * 64. /
                                    samplesPerCell)));
    }
    if (fallingBody())
      atomicAdd(reaction, int(round(-change * n.y * 256. / samplesPerCell)));
  }
}
void advanceBody() {
  if (scene == turbine) {
    body.y = clamp((body.y + float(reaction) / (64. * 42000.)) * exp(-.55 * dt),
                   -5., 5.);
    body.x += dt * body.y;
  }
  if (fallingBody()) {
    body.w =
        clamp(body.w - 9.81 * dt / cellMeters +
                  float(reaction) / (256. * (scene == cageScene ? 920. : 740.)),
              -85., 65.);
    body.z += dt * body.w;
    float stopHeight = scene == cageScene ? 7.2 : 3.8;
    if (body.z < stopHeight) {
      body.z = stopHeight;
      body.w = abs(body.w) * .09;
    }
  }
  reaction = 0;
}
// Secondary tracers sample breakup without duplicating bulk water mass.
// Surface creation costs sigma * area / mass = 6 sigma / (rho d).
void emitSpray(int id, vec3 point, float lostSpeedSquared) {
  vec3 r = samplePoint(identities[id] +
                       uint(round(simulationSeconds / dt)) * 2654435761u);
  float diameter = .00005 * pow(36., r.z);
  float available = lostSpeedSquared - 12. * tension / (density * diameter);
  if (available <= 0.)
    return;
  point.y = max(point.y, 1.3);
  for (int n = 0;
       n < 3 && cells[indexOf(ivec3(point))].weights.w > samplesPerCell / 2;
       n++)
    point.y += .45;
  if (cells[indexOf(ivec3(point))].weights.w > samplesPerCell / 2)
    return;
  float angle = 6.283185 * r.x;
  vec3 direction = normalize(vec3(cos(angle), .45 + 1.6 * r.y, sin(angle)));
  float speed = sqrt(available) * .48 / cellMeters;
  if (atomicAdd(branches.y, 1u) >= uint(mistSlots))
    return;
  uint slot = atomicAdd(impacts, 1u) % uint(mistSlots);
  mist[slot * 2] = vec4(point, 1.6);
  mist[slot * 2 + 1] = vec4(direction * speed, diameter);
  if (diameter < .00026)
    atomicAdd(lateBranches.x, 1u);
}
void advanceMist(int id) {
  if (id == 0 && scene == fillScene)
    branches.y = 0u;
  if (id == 0)
    advanceBody();
  if (id >= mistSlots)
    return;
  vec4 point = mist[2 * id], motion = mist[2 * id + 1];
  if (point.w > 0.) {
    vec3 wind = vec3(3. + sin(point.z * .83 + simulationSeconds * 3.), 6.,
                     1.4 * cos(point.x));
    if (scene == fillScene)
      wind = vec3(0);
    // Schiller-Naumann drag. Integrate the relaxation analytically so fine
    // aerosol remains stable when its response time is shorter than dt.
    const float airViscosity = 1.81e-5, airDensity = 1.2;
    float diameter = motion.w;
    float re = airDensity * length(wind - motion.xyz) * cellMeters * diameter /
               airViscosity;
    float drag = 18. * airViscosity * (1. + .15 * pow(re, .687)) /
                 (density * diameter * diameter);
    if (scene == fillScene && re >= 1000.)
      drag = .75 * .44 * airDensity * length(motion.xyz) * cellMeters /
             (density * diameter);
    vec3 terminal = wind - vec3(0, 9.81 / (cellMeters * drag), 0);
    vec3 incoming = motion.xyz;
    motion.xyz = mix(terminal, motion.xyz, exp(-dt * drag));
    if (scene == fillScene)
      point.xyz += terminal * dt + (incoming - motion.xyz) / drag;
    else
      point.xyz += dt * motion.xyz;
    point.w -= dt;
    if (scene == fillScene && (point.x < 1. || point.z < 1. || point.z > 23. ||
                               geometry(point.xyz) < 0.))
      point.w = 0.;
    if (point.y < 1. ||
        cells[indexOf(ivec3(point.xyz))].weights.w > samplesPerCell / 2)
      point.w = 0.;
  } else if (scene != fillScene) {
    uint tick = uint(round(simulationSeconds / dt));
    uint source = (uint(id) * 2654435761u + tick * 9049u) % uint(grid.w);
    Particle parent = readParticle(int(source));
    if (parent.velocity.w > .25 && parent.position.w > 0. &&
        parent.position.y > 2.) {
      vec3 origin = parent.position.xyz;
      if (scene == falls && (origin.y > 12. || origin.x > 58.))
        return;
      if (scene == pipes && origin.x < 48.)
        return;
      if (scene == blast && simulationSeconds < .42)
        return;
      for (int k = 0; k < 4 && cells[indexOf(ivec3(origin))].weights.w >
                                   samplesPerCell / 3;
           k++)
        origin.y += .75;
      if (cells[indexOf(ivec3(origin))].weights.w > samplesPerCell / 3)
        return;
      vec3 r = samplePoint(uint(id) + tick * mistSlots + 1u);
      point = vec4(origin, .32 + .97 * r.y);
      motion =
          vec4(.19 * parent.velocity.xyz +
                   vec3(28. * (r.x - .5), 12. + r.y * 23., 28. * (r.z - .5)),
               0.000035 * pow(32., r.z));
      atomicAdd(emissions, 1u);
    }
  }
  mist[2 * id] = point;
  mist[2 * id + 1] = motion;
}
