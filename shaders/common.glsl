layout(local_size_x = 128) in;
struct Particle {
  vec4 position;
  vec4 velocity;
};

layout(push_constant) uniform Settings {
  ivec4 grid;
  ivec2 screen;
  int pass;
  float angle;
  float cellMeters;
  float absorption;
  float dt;
  float elevation;
  float density, dynamicViscosity, tension, refractiveIndex;
  vec2 mouse;
  float force, zoom;
  int samplesPerCell;
  float simulationSeconds;
  int scene;
  float gateOpen;
  int terrainStride;
  int raysPerAxis, texelsPerAxis;
};

mat3 cameraBasis() {
  vec3 back = vec3(sin(angle) * cos(elevation), sin(elevation),
                   cos(angle) * cos(elevation));
  vec3 right = vec3(cos(angle), 0, -sin(angle));
  return mat3(right, cross(back, right), back);
}
vec3 cameraEye(vec3 back) {
  return vec3(grid.xyz) * vec3(0.5, 0.34, 0.5) +
         back * (scene == 0 ? 7.6 / cellMeters : 131.0);
}
float focalLength() { return 1.48 * screen.y * zoom; }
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
      type == 0u ? 0 : (type == 1u ? 0.0025 / cellMeters : surfaceRadius());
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
#else
layout(std430, binding = 0) buffer Particles { Particle particles[]; };
Particle readParticle(int id) { return particles[id]; }
void writeParticle(int id, Particle particle) { particles[id] = particle; }
#endif
#include "valley.glsl"
