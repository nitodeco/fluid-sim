layout(local_size_x = 128) in;
struct Particle {
  vec4 position;
  vec4 velocity;
};

#include "settings.glsl"
#ifdef FILL_TANK
#define scene 10
#endif
vec3 cameraEye(vec3 back) {
  if (scene == 10)
    return vec3(34, 15, 12) + back * 82.;
  if (scene >= 4)
    return vec3(36, 20, 16) + back * 105.;
  return vec3(grid.xyz) * vec3(0.5, 0.34, 0.5) +
         back * (scene == 0 ? 7.6 / cellMeters : 131.0);
}
float focalLength() { return 1.48 * screen.y * zoom; }
float sprayRadius() { return (scene == 10 ? .0009 : .0025) / cellMeters; }
float surfaceRadius() { return samplesPerCell > 8 ? 0.31 : 0.57; }

#ifdef PACKED_PARTICLES
layout(std430, binding = 0) buffer Particles { uvec4 packedParticles[]; };
// Three 20-bit fixed-point coordinates (1/8192 cell), two visibility bits,
// three signed velocities and foam fit into one 16-byte record.
Particle readParticle(int id) {
  uvec4 raw = packedParticles[id];
  uvec3 coord = uvec3(raw.x & 0xfffffu, (raw.x >> 20) | ((raw.y & 255u) << 12),
                      (raw.y >> 8) & 0xfffffu);
  uint type = raw.y >> 28;
  float radius =
      type == 0u ? 0 : (type == 1u ? sprayRadius() : surfaceRadius());
  vec4 motion = vec4(unpackSnorm2x16(raw.z), unpackSnorm2x16(raw.w));
  return Particle(vec4(vec3(coord) / 8192, radius),
                  motion * vec4(128, 128, 128, 1));
}
void writeParticle(int id, Particle particle) {
  uvec3 coord = uvec3(round(particle.position.xyz * 8192));
  uint type =
      particle.position.w == 0 ? 0u : (particle.position.w < 0.05 ? 1u : 2u);
  vec4 motion = particle.velocity / vec4(128, 128, 128, 1);
  packedParticles[id] =
      uvec4(coord.x | (coord.y << 20),
            (coord.y >> 12) | (coord.z << 8) | (type << 28),
            packSnorm2x16(motion.xy), packSnorm2x16(motion.zw));
}
layout(std430, binding = 11) buffer SortedParticles {
  uvec4 sortedParticles[];
};
#ifdef FILL_TANK
// APIC affine velocity per particle (Jiang et al. 2015) in one aligned record:
// nine 10-bit signed components relative to a shared half-float scale.
layout(std430, binding = 16) buffer Affine { uvec4 affine[]; };
layout(std430, binding = 17) buffer SortedAffine { uvec4 sortedAffine[]; };
const float affineSteps = 511.;
vec3 unpackTriple(uint word) {
  ivec3 raw = ivec3(word, word >> 10, word >> 20) & 1023;
  return vec3(raw - (raw >> 9) * 1024) / affineSteps;
}
uint packTriple(vec3 values) {
  uvec3 raw = uvec3(ivec3(round(clamp(values, -1., 1.) * affineSteps)) & 1023);
  return raw.x | (raw.y << 10) | (raw.z << 20);
}
mat3 readAffine(int id) {
  uvec4 record = affine[id];
  float scale = unpackHalf2x16(record.w).x;
  return mat3(unpackTriple(record.x), unpackTriple(record.y),
              unpackTriple(record.z)) *
         scale;
}
void writeAffine(int id, mat3 m) {
  float scale = max(max(max(abs(m[0]), abs(m[1])), abs(m[2])).x,
                    max(max(abs(m[0]), abs(m[1])), abs(m[2])).y);
  scale = max(scale, max(max(abs(m[0]), abs(m[1])), abs(m[2])).z);
  float inverse = scale > 0. ? 1. / scale : 0.;
  affine[id] = uvec4(packTriple(m[0] * inverse), packTriple(m[1] * inverse),
                     packTriple(m[2] * inverse), packHalf2x16(vec2(scale, 0)));
}
#endif
// Entrained-air parcels: position and age (negative while floating at the
// surface), then diameter in metres and the bubbles each parcel stands for.
struct Bubble {
  vec4 point;
  vec4 shape;
};
struct BubbleLedger {
  uint head, liveParcels, emittedParcels, droppedParcels;
  uint surfacedParcels, burstParcels, reserved0, reserved1;
};
const int bubbleSlots = 524288;
// Per-cell particle position moments about the cell corner, three records
// per cell: (sum x, sum y, sum z, count), (sum xx, yy, zz, xy), (xz, yz).
layout(std430, binding = 19) buffer Moments { ivec4 moments[]; };
const float momentScale = 1024.;
// Per-cell anisotropic kernel for surface particles: six half-precision
// entries of the unit-volume ellipsoid matrix and its longest semi-axis.
layout(std430, binding = 20) buffer Ellipsoids { uvec4 ellipsoids[]; };
// Bubble shadowing on a grid twice as fine as the cells: optical depth per
// voxel traversal in thousandths, then the key light reaching each voxel,
// then the air fraction per cell.
layout(std430, binding = 21) buffer BubbleOptics { uint bubbleOpticalDepth[]; };
const int bubbleVoxelsPerCell = 2;
ivec3 bubbleVoxels() { return grid.xyz * bubbleVoxelsPerCell; }
int bubbleVoxelCount() {
  ivec3 voxels = bubbleVoxels();
  return voxels.x * voxels.y * voxels.z;
}
// Air volume fraction per cell in millionths. The bubbles of one substep
// deposit it and the next substep's forces read it.
int bubbleAirOffset() { return bubbleVoxelCount() * 2; }
const float airFractionScale = 1e6;
// Air per bubble parcel.
const float parcelAirM3 = 1.25e-7;
// Per pixel: summed projected bubble area in 1/64 pixel in the low half, the
// same weighted by key light in the high half.
layout(std430, binding = 22) buffer BubbleSprites { uint bubbleSprites[]; };
int bubbleVoxel(ivec3 voxel) {
  ivec3 voxels = bubbleVoxels();
  return voxel.x + voxels.x * (voxel.y + voxels.y * voxel.z);
}
layout(std430, binding = 18) buffer Bubbles {
  BubbleLedger bubbleLedger;
  Bubble bubbles[];
};
void copyParticle(int from, int to) {
  sortedParticles[to] = packedParticles[from];
#ifdef FILL_TANK
  sortedAffine[to] = affine[from];
#endif
}
#else
layout(std430, binding = 0) buffer Particles { Particle particles[]; };
layout(std430, binding = 11) buffer SortedParticles {
  Particle sortedParticles[];
};
Particle readParticle(int id) { return particles[id]; }
void writeParticle(int id, Particle particle) { particles[id] = particle; }
void copyParticle(int from, int to) { sortedParticles[to] = particles[from]; }
#endif
// Particles are reordered by cell every frame. The identity follows each
// particle so per-particle randomness stays stable.
layout(std430, binding = 12) buffer Identities { uint identities[]; };
layout(std430, binding = 14) buffer SortedIdentities {
  uint sortedIdentities[];
};
// Dense particle momentum and count per cell, gathered while particles move.
// After the last substep the count is the current occupancy.
layout(std430, binding = 15) buffer Accumulators { ivec4 accumulators[]; };
// Per-cell counts, the rank of every particle within its cell, then the
// totals of each block of cells.
layout(std430, binding = 13) buffer SortWorkspace { uint sortCounts[]; };
// Particles are sorted by cell, so subgroup neighbors usually share a target.
// Every lane of the subgroup must call these in uniform control flow. Each
// group of valid lanes with the same key gets one leader, the lowest lane,
// which receives the group total.
struct Group {
  bool leads;
  uint leader;
  uint rank;
};
Group groupKey(int key, bool valid, inout ivec4 value) {
  Group group = Group(false, 0u, 0u);
  ivec4 own = value;
  bool pending = valid;
  value = ivec4(0);
  for (;;) {
    uvec4 waiting = subgroupBallot(pending);
    if (subgroupBallotBitCount(waiting) == 0u)
      break;
    uint leader = subgroupBallotFindLSB(waiting);
    bool match = pending && key == subgroupShuffle(key, leader);
    ivec4 total = subgroupAdd(match ? own : ivec4(0));
    uint rank = subgroupBallotExclusiveBitCount(subgroupBallot(match));
    if (match) {
      group = Group(gl_SubgroupInvocationID == leader, leader, rank);
      if (group.leads)
        value = total;
    }
    pending = pending && !match;
  }
  return group;
}
uint groupMax(int key, bool valid, uint value) {
  uint result = 0u;
  bool pending = valid;
  for (;;) {
    uvec4 waiting = subgroupBallot(pending);
    if (subgroupBallotBitCount(waiting) == 0u)
      break;
    uint leader = subgroupBallotFindLSB(waiting);
    bool match = pending && key == subgroupShuffle(key, leader);
    uint top = subgroupMax(match ? value : 0u);
    if (match && gl_SubgroupInvocationID == leader)
      result = top;
    pending = pending && !match;
  }
  return result;
}
#include "valley.glsl"
