// Entrained air in the glass tank, carried as Lagrangian parcels. Each parcel
// stands for `count` bubbles of one diameter. Bubbles follow the resolved
// liquid velocity plus their terminal rise speed; their response time
// (d^2 / 36 nu, under a millisecond) is far shorter than a step. Buoyancy does
// not feed back into the liquid, and the void fraction stays below a few
// percent in this scene.
//
// Entrainment starts above the plunge onset speed of 0.9 m/s measured for
// planar jets (Wang, Bertola & Chanson). Air enters along the impact line,
// so the rate per unit width is q_air = K (V - Ve), independent of sheet
// thickness. K = 4.6 mm matches an air-water ratio near 0.3 for a 12 mm
// planar jet at 4 m/s, the order reported by Cummings & Chanson (1997); it is
// an estimate, not a fit to this geometry. Dividing by the sheet's water flux
// per unit width gives the air per unit water volume, released as each
// plunging parcel decelerates from V to Ve.
const float onsetSpeed = .9;
const float entrainmentLengthM = .0046;
// The nozzle releases 15 cells/s through a 3-cell slot.
float sheetFluxPerWidth() { return 45. * cellMeters * cellMeters; }
const float parcelAirM3 = 5e-7;
// Surfaced bubbles burst after an exponentially distributed time. The mean
// depends strongly on surfactants; 0.8 s is typical of tap water.
const float meanBurstSeconds = .8;

float bubbleRiseSpeed(float diameter) {
  // Contaminated small bubbles behave like rigid spheres (Schiller-Naumann).
  // Larger ones follow Mendelson's wave analogy.
  float nu = dynamicViscosity / density,
        rise = 9.81 * diameter * diameter / (18. * nu);
  for (int k = 0; k < 4; k++) {
    float re = rise * diameter / nu;
    rise = 9.81 * diameter * diameter / (18. * nu * (1. + .15 * pow(re, .687)));
  }
  float wave = sqrt(2. * tension / (density * diameter) + 4.905 * diameter);
  return min(rise, wave);
}

void entrainAir(int id, vec3 pos, vec3 incoming, vec3 velocity, int occupancy,
                bool spray) {
  float plunge = -incoming.y * cellMeters;
  float slowed = (velocity.y - incoming.y) * cellMeters;
  if (spray || plunge <= onsetSpeed || slowed <= 0. ||
      occupancy * 4 < samplesPerCell * 3 || pos.x >= 43.)
    return;
  float waterM3 = pow(cellMeters, 3.) / samplesPerCell;
  float airM3 = entrainmentLengthM / sheetFluxPerWidth() *
                min(slowed, plunge - onsetSpeed) * waterM3;
  uint step = uint(round(simulationSeconds * 720.));
  vec3 r = samplePoint(identities[id] * 2654435761u + step * 40503u + 7u);
  // Release whole parcels with probability air / parcel volume, so the
  // expected entrained volume is exact.
  if (r.x * parcelAirM3 >= airM3)
    return;
  atomicAdd(bubbleLedger.emittedParcels, 1u);
  uint slot = atomicAdd(bubbleLedger.head, 1u) % uint(bubbleSlots);
  if (bubbles[slot].point.w != 0.) {
    atomicAdd(bubbleLedger.droppedParcels, 1u);
    return;
  }
  // Log-normal sizes around a 2 mm median, 0.3 to 8 mm.
  vec2 gauss = vec2(sqrt(-2. * log(max(r.y, 1e-6))) * cos(6.283185 * r.z));
  float diameter = clamp(.002 * exp(.6 * gauss.x), .0003, .008);
  float count = parcelAirM3 / (.5235988 * diameter * diameter * diameter);
  bubbles[slot].point = vec4(pos, 1e-4);
  bubbles[slot].shape = vec4(diameter, count, 0, 0);
  atomicAdd(bubbleLedger.liveParcels, 1u);
}

float liquidFill(vec3 pos) {
  return float(cells[indexOf(ivec3(pos))].weights.w) / samplesPerCell;
}

void advanceBubble(int id) {
  if (id >= bubbleSlots)
    return;
  vec4 point = bubbles[id].point, shape = bubbles[id].shape;
  if (point.w == 0.)
    return;
  mat3 unusedGradient;
  vec3 unusedChange;
  vec3 liquid = gatherStaggered(point.xyz, unusedGradient, unusedChange);
  float rise = bubbleRiseSpeed(shape.x) / cellMeters;
  bool escaped = point.x < 1.2 || point.x > 43.8 || point.z < 1.2 ||
                 point.z > 22.8 || point.y < 1.2;
  if (point.w > 0.) {
    point.xyz += dt * (liquid + vec3(0, rise, 0));
    point.y = max(point.y, 1.25);
    point.w += dt;
    if (liquidFill(point.xyz) < .5) {
      // Surfaced: draw the burst time and float with the surface current.
      vec3 r = samplePoint(uint(id) * 747796405u + floatBitsToUint(point.x));
      point.w = -meanBurstSeconds * -log(max(r.x, 1e-6));
      atomicAdd(bubbleLedger.surfacedParcels, 1u);
    }
  } else {
    point.xz += dt * liquid.xz;
    // Stay at the top of the liquid column as the level moves.
    if (liquidFill(point.xyz - vec3(0, 1, 0)) < .5)
      point.y -= dt * rise;
    else if (liquidFill(point.xyz) > .5)
      point.y += dt * rise;
    point.w = min(point.w + dt, 0.);
  }
  if (point.w == 0. || escaped) {
    point = vec4(0);
    atomicAdd(bubbleLedger.burstParcels, 1u);
    atomicAdd(bubbleLedger.liveParcels, uint(-1));
  }
  bubbles[id].point = point;
}
