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
  vec2 mouse;
  float force, zoom;
  int samplesPerCell;
  float simulationSeconds;
  int scene;
  float gateOpen;
  int refreshLandscape;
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
#include "valley.glsl"
