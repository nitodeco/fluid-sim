// Anisotropic surface kernels (Yu & Turk 2013). The covariance of particle
// positions over a 3 x 3 x 3 cell neighbourhood sets the principal axes. Its
// singular values become semi-axes, the smallest clamped to a quarter of the
// largest, and the kernel keeps the volume of the isotropic sphere. Sparse
// neighbourhoods keep the sphere.
const float minimumNeighbours = 24.;
const float axisRatioLimit = 4.;

void symmetricEigen(mat3 matrix, out vec3 values, out mat3 vectors) {
  vectors = mat3(1);
  for (int sweep = 0; sweep < 5; sweep++)
    for (int pair = 0; pair < 3; pair++) {
      int p = pair == 2 ? 1 : 0, q = pair == 0 ? 1 : 2;
      float off = matrix[q][p];
      if (abs(off) < 1e-9)
        continue;
      float theta = .5 * (matrix[q][q] - matrix[p][p]) / off;
      float t = sign(theta) / (abs(theta) + sqrt(theta * theta + 1.));
      if (theta == 0.)
        t = 1.;
      float c = inversesqrt(t * t + 1.), s = t * c;
      mat3 rotation = mat3(1);
      rotation[p][p] = c;
      rotation[q][q] = c;
      rotation[q][p] = s;
      rotation[p][q] = -s;
      matrix = transpose(rotation) * matrix * rotation;
      vectors = vectors * rotation;
    }
  values = vec3(matrix[0][0], matrix[1][1], matrix[2][2]);
}

void buildKernel(int id) {
  if (id >= grid.x * grid.y * grid.z)
    return;
  ellipsoids[id] = uvec4(0);
  if (moments[id * 3].w == 0)
    return;
  ivec3 cell = ivec3(id % grid.x, id / grid.x % grid.y, id / (grid.x * grid.y));
  float count = 0;
  vec3 first = vec3(0);
  mat3 second = mat3(0);
  for (int dz = -1; dz <= 1; dz++)
    for (int dy = -1; dy <= 1; dy++)
      for (int dx = -1; dx <= 1; dx++) {
        ivec3 neighbour = cell + ivec3(dx, dy, dz);
        if (any(lessThan(neighbour, ivec3(0))) ||
            any(greaterThanEqual(neighbour, grid.xyz)))
          continue;
        int index = neighbour.x + grid.x * (neighbour.y + grid.y * neighbour.z);
        ivec4 a = moments[index * 3];
        if (a.w == 0)
          continue;
        ivec4 b = moments[index * 3 + 1], c = moments[index * 3 + 2];
        vec3 offset = vec3(dx, dy, dz), local = vec3(a.xyz) / momentScale;
        mat3 squares =
            mat3(b.x, b.w, c.x, b.w, b.y, c.y, c.x, c.y, b.z) / momentScale;
        first += local + a.w * offset;
        second += squares + outerProduct(offset, local) +
                  outerProduct(local, offset) +
                  a.w * outerProduct(offset, offset);
        count += a.w;
      }
  if (count < minimumNeighbours)
    return;
  vec3 mean = first / count;
  mat3 covariance = second / count - outerProduct(mean, mean);
  vec3 values;
  mat3 axes;
  symmetricEigen(covariance, values, axes);
  vec3 spread = sqrt(max(values, vec3(1e-6)));
  float longest = max(spread.x, max(spread.y, spread.z));
  spread = max(spread, vec3(longest / axisRatioLimit));
  spread /= pow(spread.x * spread.y * spread.z, 1. / 3.);
  mat3 shape =
      axes *
      mat3(1. / (spread.x * spread.x), 0, 0, 0, 1. / (spread.y * spread.y), 0,
           0, 0, 1. / (spread.z * spread.z)) *
      transpose(axes);
  ellipsoids[id] =
      uvec4(packHalf2x16(vec2(shape[0][0], shape[0][1])),
            packHalf2x16(vec2(shape[0][2], shape[1][1])),
            packHalf2x16(vec2(shape[1][2], shape[2][2])),
            floatBitsToUint(max(spread.x, max(spread.y, spread.z))));
}

// Ray-traces one particle's ellipsoid into the depth buffer. Returns false
// when the cell has no anisotropic kernel.
bool splatEllipsoid(vec3 particle, float worldRadius, uint foam, vec3 eye,
                    vec3 right, vec3 up, vec3 back, float focal, vec2 center) {
  ivec3 cell = ivec3(particle);
  uvec4 record = ellipsoids[cell.x + grid.x * (cell.y + grid.y * cell.z)];
  if (record.w == 0u)
    return false;
  vec2 a = unpackHalf2x16(record.x), b = unpackHalf2x16(record.y),
       c = unpackHalf2x16(record.z);
  mat3 shape = mat3(a.x, a.y, b.x, a.y, b.y, c.x, b.x, c.x, c.y) /
               (worldRadius * worldRadius);
  vec3 rel = particle - eye;
  float z = -dot(rel, back);
  vec2 point = center + vec2(dot(rel, right), -dot(rel, up)) * focal / z;
  mat3 cover = inverse(shape);
  vec3 extent = sqrt(max(vec3(dot(right, cover * right), dot(up, cover * up),
                              dot(back, cover * back)),
                         vec3(0)));
  vec2 slope = abs(point - center) / focal;
  vec2 bound = focal * (extent.xy + slope * extent.z) / max(z - extent.z, .1);
  ivec2 low = max(ivec2(ceil(point - bound - .5)), ivec2(0));
  ivec2 high = min(ivec2(floor(point + bound - .5)), screen - 1);
  vec3 origin = -rel, shapedOrigin = shape * origin;
  float originTerm = dot(origin, shapedOrigin) - 1.;
  for (int y = low.y; y <= high.y; y++)
    for (int x = low.x; x <= high.x; x++) {
      vec2 uv = (vec2(x, y) + .5 - center) / focal;
      vec3 direction = right * uv.x - up * uv.y - back;
      vec3 shapedDirection = shape * direction;
      float quadratic = dot(direction, shapedDirection);
      float linear = dot(origin, shapedDirection);
      float discriminant = linear * linear - quadratic * originTerm;
      if (discriminant <= 0.)
        continue;
      float depth = (-linear - sqrt(discriminant)) / quadratic;
      int pixel = y * screen.x + x;
      uint packedDepth = (floatBitsToUint(depth) & 0xffffff00u) | foam;
      if (packedDepth < pixels[pixel].depth)
        atomicMin(pixels[pixel].depth, packedDepth);
    }
  return true;
}
