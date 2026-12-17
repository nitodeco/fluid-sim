layout(local_size_x = 128) in;
struct Particle {
  vec4 position;
  vec4 velocity;
};
layout(std430, binding = 0) buffer Particles { Particle particles[]; };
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
};
