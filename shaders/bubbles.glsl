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

float liquidFill(vec3 pos) {
  return float(cells[indexOf(ivec3(pos))].weights.w) / samplesPerCell;
}

// Height of the pool surface beside the sheet, from the columns three cells
// to either side; the sheet fills its own column up to the nozzle. Only a
// surface within two cells of the particle counts. Returns -1 otherwise.
float poolSurface(vec3 pos) {
  float surface = 1e9;
  for (int side = -1; side <= 1; side += 2) {
    float column = clamp(pos.x + 3. * side, 2., 42.);
    float level = -1.;
    for (int k = -2; k <= 2; k++) {
      vec3 probe = vec3(column, floor(pos.y) + k + .5, pos.z);
      float fill = liquidFill(probe);
      if (probe.y < 1. || liquidFill(probe - vec3(0, 1, 0)) < .5)
        continue;
      if (fill < .5 && liquidFill(probe + vec3(0, 1, 0)) < .5) {
        level = probe.y - .5 + fill;
        break;
      }
    }
    if (level < 0.)
      return -1.;
    surface = min(surface, level);
  }
  return surface;
}

void entrainAir(int id, vec3 pos, vec3 incoming, vec3 velocity, bool spray) {
  float plunge = -incoming.y * cellMeters;
  if (spray || plunge <= onsetSpeed || pos.x >= 43.)
    return;
  // Air enters only where the sheet crosses the pool surface, once per
  // crossing, at the impact speed. Deceleration deeper in the pool entrains
  // nothing.
  float surface = poolSurface(pos);
  if (surface < 0. || pos.y <= surface || pos.y + velocity.y * dt > surface)
    return;
  float waterM3 = pow(cellMeters, 3.) / samplesPerCell;
  float airM3 = entrainmentLengthM / sheetFluxPerWidth() *
                (plunge - onsetSpeed) * waterM3;
  uint step = uint(round(simulationSeconds * 720.));
  uint seed = identities[id] * 2654435761u + step * 40503u + 7u;
  // Release whole parcels: the integer part of air / parcel volume plus one
  // more with the fractional probability, so the expected volume is exact.
  float expected = airM3 / parcelAirM3;
  int parcels = int(expected) + int(samplePoint(seed).x < fract(expected));
  for (int parcel = 0; parcel < parcels; parcel++) {
    vec3 r = samplePoint(seed + uint(parcel + 1) * 97u);
    atomicAdd(bubbleLedger.emittedParcels, 1u);
    // The ring may still hold long-lived bubbles; try a few slots.
    uint slot = 0u;
    bool placed = false;
    for (int attempt = 0; attempt < 4 && !placed; attempt++) {
      slot = atomicAdd(bubbleLedger.head, 1u) % uint(bubbleSlots);
      placed = bubbles[slot].point.w == 0.;
    }
    if (!placed) {
      atomicAdd(bubbleLedger.droppedParcels, 1u);
      continue;
    }
    // Measured plunging-jet bubble sizes are log-normal with a median near
    // 2 mm by count. Parcels hold equal air, so they sample the
    // volume-weighted distribution, whose median is larger by
    // exp(3 sigma^2). Sizes run from 0.3 to 20 mm.
    const float countMedianM = .002, sizeSpread = .6;
    float gauss = sqrt(-2. * log(max(r.y, 1e-6))) * cos(6.283185 * r.z);
    float diameter = clamp(
        countMedianM * exp(3. * sizeSpread * sizeSpread + sizeSpread * gauss),
        .0003, .02);
    float count = parcelAirM3 / (.5235988 * diameter * diameter * diameter);
    bubbles[slot].point = vec4(pos + (r - .5) * .2, 1e-4);
    bubbles[slot].shape = vec4(diameter, count, 0, 0);
    atomicAdd(bubbleLedger.liveParcels, 1u);
  }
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
    // A bubble surfaces once it rises past the liquid in the top cell of its
    // column. Cells beside walls and the floor hold fewer particles, so a
    // liquid cell above means the bubble is still submerged.
    if (liquidFill(point.xyz + vec3(0, 1, 0)) < .5 &&
        fract(point.y) >= min(liquidFill(point.xyz), 1.)) {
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
  if (point.w > 0.)
    atomicAdd(bubbleOpticalDepth[bubbleAirOffset() + indexOf(ivec3(point.xyz))],
              uint(airFractionScale * parcelAirM3 / pow(cellMeters, 3.) + .5));
  bubbles[id].point = point;
}
