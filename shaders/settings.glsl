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
  int calm;
  vec2 target;
  float offshore;
  int emissionBatch;
};

mat3 cameraBasis() {
  vec3 back = vec3(sin(angle) * cos(elevation), sin(elevation),
                   cos(angle) * cos(elevation));
  vec3 right = vec3(cos(angle), 0, -sin(angle));
  return mat3(right, cross(back, right), back);
}
