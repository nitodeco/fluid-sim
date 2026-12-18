#include "basin.hpp"
#include "basin_capture.hpp"
#include "creek.hpp"
#include "flood.hpp"
#include "pontar.hpp"
#include "refuel_display.hpp"
#include "survey.hpp"
#include <cstdio>
#include <cstring>
#include <optional>
#define GLFW_INCLUDE_VULKAN
#include <GLFW/glfw3.h>
#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <format>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <string_view>
#include <vector>
#include <vulkan/vulkan.hpp>

using namespace vk;
constexpr int width = 1280, height = 800;
constexpr int nx = 60, ny = 40, nz = 30;
constexpr int damWidth = 40, damHeight = 65, damDepth = 2 * (nz - 2);
constexpr int baseCount = damWidth * damHeight * damDepth;
constexpr float cellMeters = 0.08f;
constexpr int pressureIterations = 16;
static_assert(nx % 2 == 0);

enum class Scene {
  Tank,
  River,
  Dam,
  Bay,
  Waterfall,
  Turbine,
  Blast,
  Drop,
  Pipes,
  Cage,
  Fill,
  Refuel,
  Creek,
  Meander,
  Pontar
};
constexpr bool fallingBody(Scene scene) {
  return scene == Scene::Drop || scene == Scene::Cage;
}
constexpr std::array labNames = {"waterfall", "turbine", "blast", "drop",
                                 "pipes",     "cage",    "fill"};
constexpr int mistSlots = 32768;
constexpr int bubbleSlots = 524288;
// Must match bubbleVoxelsPerCell in common.glsl.
constexpr int bubbleVoxelsPerCell = 2;
constexpr int bubbleVoxelsPerCellCube =
    bubbleVoxelsPerCell * bubbleVoxelsPerCell * bubbleVoxelsPerCell;
constexpr double bubbleParcelAirM3 = 1.25e-7;
struct BubbleLedger {
  uint32_t head, live, emitted, dropped, surfaced, burst, reserved[2];
};
struct Mechanics {
  uint32_t outlet, gateCrossings, closedLeaks, emissions;
  float angle, omega, height, speed;
  int32_t reaction;
  uint32_t contacts, impulses, impacts;
  uint32_t left, right, lateLeft, lateRight;
};
static_assert(sizeof(Mechanics) == 64);
constexpr int valleyWidth = 120, valleyHeight = 28, valleyDepth = 40;
struct Material {
  float densityKgM3, dynamicViscosityPaS, tensionNm, refractiveIndex;
};
constexpr Material water{998.2f, 0.001002f, 0.0728f, 1.333f};
constexpr Material silicone{977.f, 97.7f, 0.0215f, 1.403f};
struct Settings {
  int grid[4] = {nx, ny, nz, baseCount};
  int screen[2] = {width, height};
  int pass = 0;
  float angle = 0.46f, spacing = cellMeters, absorption = 1, dt = 1.f / 120,
        elevation = 0.39f;
  Material material = water;
  float mouseX = 0, mouseY = 0, force = 0, zoom = 1;
  int samplesPerCell = 8;
  float simulationSeconds = 0;
  Scene scene = Scene::Tank;
  float gateOpen = 0;
  int terrainStride = 1;
  int raysPerAxis = 8, texelsPerAxis = 4;
  int calm = 0;
  float targetX = 0, targetZ = 0, offshore = 0;
  int emissionBatch = 0;
  bool packed() const { return samplesPerCell > 80 || scene == Scene::Fill; }
  int cells() const { return grid[0] * grid[1] * grid[2]; }
};
static_assert(sizeof(Settings) <= 128);
struct GridCell {
  int32_t momentum[4], weights[4];
  float initial[4], velocity[4];
};
static_assert(sizeof(GridCell) == 64);
struct Particle {
  float position[4], velocity[4];
};
struct BufferAllocation {
  UniqueDeviceMemory memory;
  UniqueBuffer buffer;
};
BufferAllocation allocate(Device device, PhysicalDevice gpu, size_t bytes) {
  auto buffer = device.createBufferUnique(
      {{},
       bytes,
       BufferUsageFlagBits::eStorageBuffer | BufferUsageFlagBits::eTransferSrc |
           BufferUsageFlagBits::eTransferDst});
  auto req = device.getBufferMemoryRequirements(*buffer);
  auto props = gpu.getMemoryProperties();
  auto flags = MemoryPropertyFlagBits::eHostVisible |
               MemoryPropertyFlagBits::eHostCoherent;
  for (unsigned i = 0; i < props.memoryTypeCount; i++) {
    if ((req.memoryTypeBits & (1u << i)) &&
        (props.memoryTypes[i].propertyFlags & flags) == flags) {
      auto memory = device.allocateMemoryUnique({req.size, i});
      device.bindBufferMemory(*buffer, *memory, 0);
      return {std::move(memory), std::move(buffer)};
    }
  }
  throw std::runtime_error("No coherent memory");
}
UniquePipeline loadPipeline(Device device, PipelineLayout layout,
                            std::string name) {
  std::ifstream file(SHADER_DIR + name, std::ios::binary | std::ios::ate);
  if (!file)
    throw std::runtime_error("Shader missing: " + name);
  std::vector<uint32_t> code(file.tellg() / 4);
  file.seekg(0);
  file.read(reinterpret_cast<char *>(code.data()), code.size() * 4);
  auto shader =
      device.createShaderModuleUnique({{}, code.size() * 4, code.data()});
  return device
      .createComputePipelineUnique(
          nullptr,
          {{}, {{}, ShaderStageFlagBits::eCompute, *shader, "main"}, layout})
      .value;
}
void reset(Device device, DeviceMemory memory, DeviceMemory gridMemory,
           bool dense, const Settings &settings) {
  auto cells =
      static_cast<GridCell *>(device.mapMemory(gridMemory, 0, VK_WHOLE_SIZE));
  std::fill_n(cells, settings.cells(), GridCell{});
  device.unmapMemory(gridMemory);
  if (settings.scene != Scene::Tank || settings.packed())
    return;
  auto particles =
      static_cast<Particle *>(device.mapMemory(memory, 0, VK_WHOLE_SIZE));
  std::mt19937 engine(42);
  std::uniform_real_distribution<float> jitter(dense ? -0.085 : -0.02,
                                               dense ? 0.085 : 0.02);
  int index = 0;
  const int across = dense ? 4 : 2, deep = dense ? 5 : 2;
  const int columns = damWidth * across / 2, rows = damHeight * across / 2,
            layers = (nz - 2) * deep;
  for (int z = 0; z < layers; z++)
    for (int y = 0; y < rows; y++)
      for (int x = 0; x < columns; x++) {
        const bool exterior = x == 0 || x == columns - 1 || y == 0 ||
                              y == rows - 1 || z == 0 || z == layers - 1;
        particles[index++] = {{1 + (x + 0.5f) / across + jitter(engine),
                               1 + (y + 0.5f) / across + jitter(engine),
                               1 + (z + 0.5f) / deep + jitter(engine),
                               exterior ? (dense ? 0.31f : 0.57f) : 0.f},
                              {}};
      }
  device.unmapMemory(memory);
}
void checkPressure(Device device, DeviceMemory memory, int cellCount) {
  auto cells =
      static_cast<const GridCell *>(device.mapMemory(memory, 0, VK_WHOLE_SIZE));
  double squaredError = 0;
  int activeCells = 0;
  for (int id = 0; id < cellCount; id++) {
    if (cells[id].weights[3] == 0)
      continue;
    double residual = cells[id].velocity[3];
    squaredError += residual * residual;
    activeCells++;
  }
  device.unmapMemory(memory);
  const double rms = std::sqrt(squaredError / activeCells);
  std::cout << "Pressure residual RMS " << rms << " /s\n";
  constexpr double maxResidualPerSecond = 2.0;
  if (!std::isfinite(rms) || rms > maxResidualPerSecond)
    throw std::runtime_error("Invalid pressure residual");
}
// Hydrostatic check for the glass tank. Away from the jet the solved pressure
// should grow by rho g per metre of depth. Pressures are impulses in cell
// units, so p = p_code rho dx^2 / dt. Frames are pooled because the jet keeps
// the tank sloshing.
struct HydrostaticFit {
  double sumY = 0, sumP = 0, sumYY = 0, sumYP = 0;
  int samples = 0;
  void add(Device device, DeviceMemory memory, const Settings &settings,
           double lastDt) {
    auto cells = static_cast<const GridCell *>(
        device.mapMemory(memory, 0, VK_WHOLE_SIZE));
    const auto &[nx, ny, nz, unused] = settings.grid;
    const double toPascal = settings.material.densityKgM3 * settings.spacing *
                            settings.spacing / lastDt;
    for (int z = 8; z <= 16; z++)
      for (int x = 32; x <= 40; x++) {
        int top = 0;
        for (int y = 1; y < ny - 1; y++)
          if (cells[x + nx * (y + ny * z)].weights[3] > 0)
            top = y;
        for (int y = 2; y < top - 2; y++) {
          const double heightM = (y + .5) * settings.spacing;
          const double pascal =
              cells[x + nx * (y + ny * z)].initial[3] * toPascal;
          sumY += heightM;
          sumP += pascal;
          sumYY += heightM * heightM;
          sumYP += heightM * pascal;
          samples++;
        }
      }
    device.unmapMemory(memory);
  }
  void check(double densityKgM3) const {
    if (samples < 1000)
      throw std::runtime_error("Too little water for the hydrostatic check");
    const double gradient =
        (samples * sumYP - sumY * sumP) / (samples * sumYY - sumY * sumY);
    const double expected = -densityKgM3 * 9.81;
    std::cout << "Hydrostatic gradient " << gradient << " Pa/m, expected "
              << expected << " (" << 100 * (gradient / expected - 1)
              << "% error)\n";
    if (std::abs(gradient / expected - 1) > .1)
      throw std::runtime_error("Hydrostatic pressure off by more than 10%");
  }
};
struct PackedParticle {
  uint32_t xy, yz;
  int16_t velocity[4];
};
static_assert(sizeof(PackedParticle) == 16);

Particle readParticle(const void *memory, int index, const Settings &settings) {
  if (!settings.packed())
    return static_cast<const Particle *>(memory)[index];
  const auto &p = static_cast<const PackedParticle *>(memory)[index];
  auto type = p.yz >> 28;
  if (type > 2)
    throw std::runtime_error("Invalid surface flag");
  return {{float(p.xy & 0xfffff) / 8192,
           float((p.xy >> 20) | ((p.yz & 255) << 12)) / 8192,
           float((p.yz >> 8) & 0xfffff) / 8192,
           type == 0   ? 0.f
           : type == 1 ? (settings.scene == Scene::Fill ? .0009f : .0025f) /
                             settings.spacing
                       : 0.31f},
          {p.velocity[0] * (128.f / 32767), p.velocity[1] * (128.f / 32767),
           p.velocity[2] * (128.f / 32767), p.velocity[3] / 32767.f}};
}

void check(Device device, DeviceMemory memory, DeviceMemory image,
           DeviceMemory surface, std::string_view mode,
           const Settings &settings, int expected = -1) {
  const int count = settings.grid[3];
  const void *particles = device.mapMemory(memory, 0, VK_WHOLE_SIZE);
  const bool isOil = mode == "--oil", settled = mode == "--settle";
  int live = 0;
  double fallSpeed = 0;
  int falling = 0;
  int foam = 0, spray = 0;
  float maxSprayRadius = 0, peakHeight = 0;
  std::vector<int> occupancy(settings.cells());
  std::array<std::pair<double, int>, 20> fallProfile{};
  double pipeSpeed = 0, sheetX = 0, sheetXX = 0;
  int pipeParticles = 0;
  double speedSquared = 0;
  double meanX = 0, meanY = 0;
  for (int i = 0; i < count; i++) {
    auto p = readParticle(particles, i, settings);
    if (settings.scene == Scene::Fill && p.position[0] == 0)
      continue;
    ++live;
    if (settings.scene == Scene::Fill && p.position[0] < 14 &&
        p.position[1] > 26 && p.position[1] < 27 && p.velocity[1] < 0) {
      fallSpeed -= p.velocity[1] * settings.spacing;
      sheetX += p.position[0];
      sheetXX += p.position[0] * p.position[0];
      ++falling;
    }
    if (settings.scene == Scene::Fill && p.position[0] > 44.5 &&
        p.position[0] < 53.5) {
      pipeSpeed += p.velocity[0] * settings.spacing;
      ++pipeParticles;
    }
    if (settings.scene == Scene::Fill && p.position[0] < 14 &&
        p.position[1] > 14 && p.position[1] < 34 && p.velocity[1] < 0) {
      auto &[speedSum, members] = fallProfile.at(int(p.position[1]) - 14);
      speedSum -= p.velocity[1] * settings.spacing;
      ++members;
    }
    for (int axis = 0; axis < 3; axis++) {
      if (!(p.position[axis] >= 1 &&
            p.position[axis] <= settings.grid[axis] - 1 &&
            std::isfinite(p.velocity[axis])))
        throw std::runtime_error("Invalid particle");
    }
    if (!(p.velocity[3] >= 0 && p.velocity[3] <= 1))
      throw std::runtime_error("Invalid foam");
    peakHeight = std::max(peakHeight, p.position[1]);
    foam += p.velocity[3] > 0.1f;
    if (p.position[3] > 0 && p.position[3] < 0.3f) {
      spray++;
      maxSprayRadius = std::max(maxSprayRadius, p.position[3]);
    }
    int cell = int(p.position[0]) +
               settings.grid[0] *
                   (int(p.position[1]) + settings.grid[1] * int(p.position[2]));
    occupancy[cell]++;
    for (int axis = 0; axis < 3; axis++)
      speedSquared += p.velocity[axis] * p.velocity[axis];
    meanX += p.position[0] / count;
    meanY += p.position[1] / count;
  }
  device.unmapMemory(memory);
  if (falling) {
    // A free sheet keeps the nozzle's flux per unit width, 0.162 m2/s, so its
    // thickness falls as 1/v. Particles sample the sheet uniformly.
    const double meanX = sheetX / falling;
    const double thicknessM =
        std::sqrt(12 * std::max(0., sheetXX / falling - meanX * meanX)) *
        settings.spacing;
    std::cout << "Sheet velocity at 44 cm drop " << fallSpeed / falling
              << " m/s, thickness " << 100 * thicknessM << " cm (continuity "
              << 100 * .162 / (fallSpeed / falling) << " cm)\n";
  }
  if (pipeParticles)
    std::cout << "Pipe holds " << pipeParticles << " particles at mean "
              << pipeSpeed / pipeParticles << " m/s along x\n";
  if (std::getenv("FLUID_FALL_PROFILE"))
    for (int row = 19; row >= 0; row--) {
      const auto [speedSum, members] = fallProfile.at(row);
      const double dropM = (34. - (row + 14.5)) * settings.spacing;
      if (members)
        std::cout << "fall y " << row + 14 << " drop " << dropM << " m speed "
                  << speedSum / members << " ideal "
                  << std::sqrt(.81 + 2 * 9.81 * dropM) << "\n";
    }
  if (settings.scene == Scene::Fill && settings.simulationSeconds >= .5f &&
      settings.simulationSeconds <= 2.1f) {
    // Particles leave the slot 0.2 cells below the lip at 0.9 m/s and are
    // sampled 6.5 to 7.5 cells further down.
    const double freeFallSpeed =
        std::sqrt(.9 * .9 + 2 * 9.81 * (33.74 - 26.5) * settings.spacing);
    const double departure = fallSpeed / falling / freeFallSpeed - 1;
    std::cout << "Free-fall reference " << freeFallSpeed << " m/s, departure "
              << 100 * departure << "%\n";
    if (!falling || std::abs(departure) > .08)
      throw std::runtime_error(
          "Waterfall departure from free fall exceeds 8 percent");
  }
  if (expected >= 0 && live != expected)
    throw std::runtime_error("Particle budget mismatch");
  const auto filled = std::count_if(occupancy.begin(), occupancy.end(),
                                    [](int amount) { return amount > 0; });
  const double rmsSpeed =
      std::sqrt(speedSquared / std::max(1, live)) * settings.spacing;
  meanX *= double(count) / std::max(1, live);
  meanY *= double(count) / std::max(1, live);
  std::cout << "Filled cells " << filled << " RMS speed " << rmsSpeed
            << " m/s\n";
  auto pixels =
      static_cast<uint32_t *>(device.mapMemory(surface, 0, VK_WHOLE_SIZE));
  int visible = 0;
  for (int i = 0; i < width * height; i++)
    visible += pixels[6 * i] != UINT32_MAX;
  device.unmapMemory(surface);
  auto colors =
      static_cast<unsigned char *>(device.mapMemory(image, 0, VK_WHOLE_SIZE));
  int bright = 0, dark = 0;
  for (int pixel = 0; pixel < width * height; pixel++) {
    const auto green = colors[pixel * 4 + 1];
    bright += green > 160;
    dark += green < 100;
  }
  const std::string prefix =
      settings.samplesPerCell >= 160
          ? std::to_string(settings.samplesPerCell / 80) + "x-"
      : settings.samplesPerCell == 8 ? "light-"
                                     : "";
  std::ofstream output(
      prefix +
          (settings.scene >= Scene::Waterfall
               ? std::string(
                     labNames[int(settings.scene) - int(Scene::Waterfall)]) +
                     ".ppm"
           : settings.scene == Scene::River ? "river.ppm"
           : settings.scene == Scene::Dam   ? "dam.ppm"
           : settled                        ? "settled.ppm"
           : isOil                          ? "oil.ppm"
                                            : "dam-break.ppm"),
      std::ios::binary);
  output << "P6\n" << width << " " << height << "\n255\n";
  for (int i = 0; i < width * height; i++)
    for (int channel = 2; channel >= 0; channel--)
      output.put(colors[4 * i + channel]);
  device.unmapMemory(image);
  std::cout << "Centroid " << meanX << ", " << meanY << " visible pixels "
            << visible << " foam " << foam << " spray " << spray << "\n";
  if (!output || visible < (settings.scene == Scene::Fill ? 200 : 10000) ||
      bright < 1000 || dark < 1000)
    throw std::runtime_error("Missing surface image");
  if (2 * maxSprayRadius * settings.spacing > 0.00501f)
    throw std::runtime_error("Oversized spray");
  if (settings.scene == Scene::Blast && mode == "--benchmark" &&
      peakHeight < 16.f)
    throw std::runtime_error("Missing blast plume");
  if (settings.scene != Scene::Tank || mode == "--sample")
    return;
  if (settled) {
    constexpr double restVolume = baseCount / 8.0;
    constexpr double expectedHeight = restVolume / ((nx - 2) * (nz - 2));
    if (std::abs(meanX - nx * 0.5) > 1 ||
        std::abs(meanY - (1 + expectedHeight * 0.5)) > 0.35 || rmsSpeed > 0.4 ||
        filled < restVolume * 0.9 || filled > restVolume * 1.2)
      throw std::runtime_error("Water failed to settle");
    return;
  }
  if (isOil ? foam != 0 : (foam == 0 || spray == 0))
    throw std::runtime_error("Unexpected spray or foam");
  if (meanX * cellMeters < 1.2 || meanY * cellMeters > 1.2)
    throw std::runtime_error("Dam break check failed");
}
void checkBay(Device device, DeviceMemory water, DeviceMemory bed,
              DeviceMemory image, const Settings &settings) {
  auto state =
      static_cast<const float *>(device.mapMemory(water, 0, VK_WHOLE_SIZE));
  auto terrain =
      static_cast<const float *>(device.mapMemory(bed, 0, VK_WHOLE_SIZE));
  double initial = 0, total = 0, energy = 0;
  int flooded = 0, exposed = 0;
  float peak = 0;
  for (int id = 0; id < settings.cells(); ++id) {
    float h = state[4 * id], mx = state[4 * id + 1], mz = state[4 * id + 2],
          foam = state[4 * id + 3];
    if (!(h >= 0 && h < 30 && foam >= 0 && foam <= 1 && std::isfinite(mx + mz)))
      throw std::runtime_error("Invalid bay state");
    const float startDepth = terrain[2 * id + 1];
    flooded += startDepth == 0 && h > .02f;
    exposed += startDepth > .02f && h < .001f;
    initial += startDepth;
    total += h;
    energy += (mx * mx + mz * mz) / std::max(0.001f, h);
    peak = std::max(peak, h);
  }
  device.unmapMemory(water);
  device.unmapMemory(bed);
  std::cout << "Volume " << total * settings.spacing * settings.spacing
            << " m3, relative drift " << std::abs(total / initial - 1)
            << ", RMS speed " << std::sqrt(energy / total)
            << " m/s, peak depth " << peak << " m\n";
  std::cout << "Newly flooded cells " << flooded << ", exposed cells "
            << exposed << "\n";
  if (settings.simulationSeconds >= 9.f && !settings.calm &&
      (!flooded || !exposed))
    throw std::runtime_error("Shoreline failed to advance and retreat");
  if (!(initial > 0 && std::abs(total / initial - 1) < 0.0001 &&
        (settings.calm ? energy / total < 1e-10 : energy / total > 1e-6)))
    throw std::runtime_error("Bay conservation check failed");
  auto colors = static_cast<const unsigned char *>(
      device.mapMemory(image, 0, VK_WHOLE_SIZE));
  std::ofstream output("bay.ppm", std::ios::binary);
  output << "P6\n" << width << " " << height << "\n255\n";
  int dark = 0, bright = 0;
  for (int i = 0; i < width * height; ++i) {
    dark += colors[4 * i + 1] < 130;
    bright += colors[4 * i + 1] > 165;
    for (int channel = 2; channel >= 0; --channel)
      output.put(colors[4 * i + channel]);
  }
  device.unmapMemory(image);
  if (!output || bright < 1000 || dark < 1000)
    throw std::runtime_error("Invalid bay image");
}
// Glass tank controls set from the command line.
struct TankOptions {
  double courant = 1.;
};
TankOptions tankOptions;
Scene run(GLFWwindow *window, std::string_view mode, int samples, Scene scene,
          float gate, const cryo::Case &transferCase, int startYears,
          unsigned terrainSeed, basin::Climate climate, double storm,
          const std::string &survey, double inlet,
          const pontar::Options &options) {
  const bool estuary = scene == Scene::Pontar;
  const bool meander = scene == Scene::Meander || estuary;
  const bool record = mode == "--tour" || mode == "--timelapse" ||
                      mode == "--flood-video" || mode == "--fill-video";
  const bool stream = scene == Scene::Creek || meander;
  const bool bay = scene == Scene::Bay || stream;
  const bool refuel = scene == Scene::Refuel;
  const bool fill = scene == Scene::Fill;
  const bool lab = scene >= Scene::Waterfall && !refuel && !stream;
  cryo::Panel panel(transferCase);
  const int experiment = int(scene) - int(Scene::Waterfall);
  Settings settings;
  if (meander && samples == 0)
    samples = 800;
  if (samples == 0)
    samples = fill  ? 64
              : lab ? (fallingBody(scene) || scene == Scene::Blast ? 48 : 80)
              : scene == Scene::Tank ? 100
              : scene == Scene::Dam  ? 120
                                     : 160;
  if (fill && samples == 8)
    samples = 24;
  if (fill && samples > 160)
    throw std::runtime_error(
        "Use --fill with --light, default, --fine or --dense");
  const bool dense = samples > 8;
  settings.samplesPerCell = samples;
  settings.raysPerAxis = samples == 8000  ? 80
                         : samples == 800 ? 26
                         : samples == 160 ? 12
                         : samples > 80   ? 10
                                          : 8;
  settings.texelsPerAxis = std::min(settings.raysPerAxis / 2, 16);
  settings.scene = scene;
  settings.gateOpen = gate;
  const bool valley = scene == Scene::River || scene == Scene::Dam;
  const int bayRate = samples >= 800 ? 120 : samples == 160 ? 90 : 60;
  if (bay) {
    settings.calm = mode == "--bay-rest";
    settings.grid[0] = samples == 8000 ? 5120 : 1536 * bayRate / 60;
    settings.grid[1] = 1;
    settings.grid[2] = 1024 * bayRate / 60;
    settings.spacing = 30.f / bayRate;
    settings.offshore = samples == 8000 ? 384.f : 256.f;
    settings.elevation = 0.49f;
    settings.angle = 0.28f;
    settings.samplesPerCell = 0;
  }
  if (stream) {
    settings.grid[0] = samples >= 800  ? 512
                       : samples == 8  ? 128
                       : samples == 80 ? 256
                                       : 384;
    settings.grid[2] = settings.grid[0] * 4;
    settings.spacing = 16.f / settings.grid[0];
    settings.gateOpen = 1;
    settings.samplesPerCell = 4;
  }
  std::optional<basin::Basin> river;
  std::optional<basin::Flood> flood;
  bool eventMode = storm >= 0, eventHeld = false;
  const int parcelCount = samples == 8000  ? 67108864
                          : samples == 8   ? 262144
                          : samples >= 800 ? 33554432
                                           : 4194304;
  std::optional<pontar::Terrain> terrain;
  auto view = [&](size_t k) {
    auto pose = terrain->views.at(k);
    settings.targetX = pose.x;
    settings.targetZ = pose.z;
    settings.angle = pose.angle;
    settings.elevation = pose.elevation;
    settings.zoom = pose.zoom;
  };
  if (estuary) {
    terrain.emplace(terrainSeed, inlet);
    settings.grid[0] = pontar::nx;
    settings.grid[2] = pontar::nz;
    settings.spacing = pontar::dx;
    settings.texelsPerAxis = -1;
    view(options.view);
  } else if (meander) {
    river.emplace(terrainSeed, 1150, .031, climate);
    for (int i = 0; i < basin::stepsPerYear * startYears; i++)
      river->advance();
    settings.grid[0] = basin::width;
    settings.grid[2] = basin::rows;
    settings.spacing = basin::spacing;
    settings.targetX = 9600;
    settings.targetZ = 37000;
    settings.angle = -1.57079633f;
    settings.elevation = 1.3f;
    settings.samplesPerCell = parcelCount;
  }
  if (valley) {
    settings.grid[0] = valleyWidth;
    settings.grid[1] = valleyHeight;
    settings.grid[2] = valleyDepth;
    settings.angle = 0.39f;
    settings.elevation = 0.93f;
  }
  if (lab) {
    settings.grid[0] = 72;
    settings.grid[1] = 52;
    settings.grid[2] = 32;
    settings.angle = scene == Scene::Pipes ? -.16f : .26f;
    settings.elevation = scene == Scene::Pipes ? .79f : .36f;
  }
  if (fill) {
    settings.grid[0] = 80;
    settings.grid[1] = 40;
    settings.grid[2] = 24;
    settings.spacing = .06f;
    settings.angle = .48f;
    settings.elevation = .28f;
  }
  const int cellCount = settings.cells();
  const int pressurePairs =
      fill ? 27 * settings.grid[1] * settings.grid[2] : cellCount / 2;
  const int volumeCells =
      lab ? std::array{7800, 6400, 21000, 21000, 2600, 21000, 26000}[experiment]
      : valley ? (scene == Scene::Dam ? 7040 : 6264)
               : baseCount / 8;
  const int count = refuel ? 1 : bay ? cellCount : volumeCells * samples;
  Scene nextScene = scene;
  bool initialize = true;
  Settings cachedView;
  const int stepRate = estuary   ? 60
                       : meander ? 30
                       : stream  ? 30 * ((7 * settings.grid[0] + 255) / 256)
                       : bay     ? bayRate
                                 : 120;
  const int stepsPerFrame = stepRate / (fill ? 60 : 30);
  const bool smoke = mode == "--smoke", profile = mode == "--profile",
             breakdown = mode == "--breakdown",
             gpuProfile = mode == "--gpu-profile";
  std::vector<const char *> extensions = {
      VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME};
  if (window) {
    uint32_t length = 0;
    auto required = glfwGetRequiredInstanceExtensions(&length);
    if (!required)
      throw std::runtime_error("No Vulkan surface support");
    extensions.insert(extensions.end(), required, required + length);
  }
  ApplicationInfo app("Fluid", 1, nullptr, 0, VK_API_VERSION_1_2);
  auto instance = createInstanceUnique(
      {InstanceCreateFlagBits::eEnumeratePortabilityKHR, &app, {}, extensions});
  UniqueSurfaceKHR surface;
  if (window) {
    VkSurfaceKHR raw;
    if (glfwCreateWindowSurface(*instance, window, nullptr, &raw) != VK_SUCCESS)
      throw std::runtime_error("Surface creation failed");
    surface = UniqueSurfaceKHR(raw, {*instance});
  }
  auto gpu = instance->enumeratePhysicalDevices().at(0);
  auto families = gpu.getQueueFamilyProperties();
  unsigned family = 0;
  while (family < families.size() &&
         (!(families[family].queueFlags & QueueFlagBits::eCompute) ||
          (window && !gpu.getSurfaceSupportKHR(family, *surface))))
    family++;
  if (family == families.size())
    throw std::runtime_error("No compatible compute queue");
  float priority = 1;
  DeviceQueueCreateInfo queueInfo({}, family, 1, &priority);
  std::vector<const char *> deviceExtensions;
  for (auto &ext : gpu.enumerateDeviceExtensionProperties())
    if (std::string_view(ext.extensionName.data()) ==
        "VK_KHR_portability_subset")
      deviceExtensions.push_back("VK_KHR_portability_subset");
  if (window)
    deviceExtensions.push_back(VK_KHR_SWAPCHAIN_EXTENSION_NAME);
  auto device = gpu.createDeviceUnique({{}, queueInfo, {}, deviceExtensions});
  auto queue = device->getQueue(family, 0);
  std::cout << gpu.getProperties().deviceName.data() << " | " << count
            << (refuel    ? " LN2 transfer"
                : meander ? " terrain cells"
                : bay     ? " shallow water cells"
                          : " particles")
            << std::endl;
  settings.grid[3] = count;

  settings.dt = 1.f / stepRate;
  if (mode == "--oil") {
    settings.material = silicone;
    settings.absorption = 3;
  }
  UniqueSwapchainKHR swapchain;
  std::vector<Image> images;
  if (window) {
    auto caps = gpu.getSurfaceCapabilitiesKHR(*surface);
    auto extent = caps.currentExtent;
    if (extent.width == UINT32_MAX)
      extent = Extent2D(width, height);
    settings.screen[0] = extent.width;
    settings.screen[1] = extent.height;
    auto format = gpu.getSurfaceFormatsKHR(*surface).front();
    for (auto candidate : gpu.getSurfaceFormatsKHR(*surface))
      if (candidate.format == Format::eB8G8R8A8Unorm &&
          candidate.colorSpace == ColorSpaceKHR::eSrgbNonlinear)
        format = candidate;
    if (format.format != Format::eB8G8R8A8Unorm &&
        format.format != Format::eB8G8R8A8Srgb)
      throw std::runtime_error("BGRA surface required");
    swapchain = device->createSwapchainKHRUnique(
        {{},
         *surface,
         std::clamp(3u, caps.minImageCount,
                    caps.maxImageCount ? caps.maxImageCount : UINT32_MAX),
         format.format,
         format.colorSpace,
         extent,
         1,
         ImageUsageFlagBits::eTransferDst,
         SharingMode::eExclusive,
         0,
         nullptr,
         caps.currentTransform,
         CompositeAlphaFlagBitsKHR::eOpaque,
         PresentModeKHR::eFifo,
         true});
    images = device->getSwapchainImagesKHR(*swapchain);
  }
  int pixelCount = settings.screen[0] * settings.screen[1];
  size_t particleBytes = count * (bay                 ? 4 * sizeof(float)
                                  : settings.packed() ? sizeof(PackedParticle)
                                                      : sizeof(Particle));
  const auto limits = gpu.getProperties().limits;
  if ((meander && !estuary &&
       size_t(parcelCount) * 8 > limits.maxStorageBufferRange) ||
      particleBytes > limits.maxStorageBufferRange ||
      unsigned((bay ? settings.grid[0] : count) + 127) / 128 >
          limits.maxComputeWorkGroupCount[0] ||
      (bay && unsigned(settings.grid[2]) > limits.maxComputeWorkGroupCount[1]))
    throw std::runtime_error(
        "Density exceeds GPU limits. Select a smaller preset.");
  constexpr int cellsPerSortBlock = 1024;
  const int sortBlocks =
      (cellCount + cellsPerSortBlock - 1) / cellsPerSortBlock;
  const int bedCells = bay ? 0 : settings.grid[0] * settings.grid[2];
  const int lightTexels =
      bedCells * settings.texelsPerAxis * settings.texelsPerAxis;
  const int lightRays = bedCells * settings.raysPerAxis * settings.raysPerAxis;
  std::vector<BufferAllocation> buffers;
  if (refuel) {
    for (size_t bytes : {sizeof(cryo::Display), sizeof(cryo::Display),
                         size_t(4), size_t(pixelCount) * 4})
      buffers.push_back(allocate(*device, gpu, bytes));
  } else if (estuary) {
    size_t n = pontar::count;
    for (size_t bytes :
         {n * 16, n * 16, n * 4, size_t(pixelCount) * 4, n * 8, n * 16})
      buffers.push_back(allocate(*device, gpu, bytes));
    auto upload = [&](int i, const auto &values) {
      auto memory = *buffers[i].memory;
      std::memcpy(device->mapMemory(memory, 0, VK_WHOLE_SIZE), values.data(),
                  values.size() * sizeof(values.front()));
      device->unmapMemory(memory);
    };
    upload(2, terrain->rgb);
    upload(4, terrain->inputs);
  } else if (meander) {
    constexpr size_t mapBytes = (basin::count + 8192) * sizeof(basin::Sample);
    for (size_t bytes :
         {mapBytes, mapBytes, creek::plainBytes, size_t(pixelCount) * 4,
          size_t(basin::count) * 4, size_t(parcelCount) * 8})
      buffers.push_back(allocate(*device, gpu, bytes));
    auto env = *buffers[2].memory;
    creek::load(true, static_cast<uint32_t *>(
                          device->mapMemory(env, 0, VK_WHOLE_SIZE)));
    device->unmapMemory(env);
    if (!eventMode)
      std::cout << parcelCount << " channel tracers\n";
  } else if (bay) {
    for (size_t bytes :
         {size_t(cellCount) * 16, size_t(cellCount) * 16,
          size_t(cellCount) * (stream ? 16 : 8), size_t(pixelCount) * 4})
      buffers.push_back(allocate(*device, gpu, bytes));
    if (stream) {
      for (size_t bytes : {size_t(cellCount) * 16, size_t(cellCount) * 16,
                           (meander ? creek::plainBytes : creek::bytes),
                           size_t(cellCount) * 4 * 16, size_t(pixelCount) * 4})
        buffers.push_back(allocate(*device, gpu, bytes));
      auto env = *buffers[6].memory;
      creek::load(meander, static_cast<uint32_t *>(
                               device->mapMemory(env, 0, VK_WHOLE_SIZE)));
      device->unmapMemory(env);
      std::cout << 4 * cellCount << " advected tracers at " << settings.spacing
                << " m grid spacing\n";
    }
  } else {
    std::array particleBuffers = {
        allocate(*device, gpu, particleBytes),
        allocate(*device, gpu, cellCount * sizeof(GridCell)),
        allocate(*device, gpu, pixelCount * 24),
        allocate(*device, gpu, pixelCount * 4),
        allocate(*device, gpu, cellCount * 16),
        allocate(*device, gpu,
                 (settings.grid[0] + settings.grid[1]) *
                         (settings.grid[2] + settings.grid[1]) *
                         sizeof(uint32_t) +
                     (lab ? pixelCount * sizeof(uint32_t) : 0)),
        allocate(*device, gpu,
                 settings.grid[0] * settings.grid[2] * sizeof(uint32_t)),
        allocate(*device, gpu, lightTexels * sizeof(uint32_t)),
        allocate(*device, gpu, pixelCount * sizeof(uint32_t)),
        allocate(*device, gpu, 2 * cellCount * sizeof(uint32_t)),
        allocate(*device, gpu,
                 sizeof(Mechanics) + mistSlots * 32 +
                     ((valley || lab) ? pixelCount * 8 : 0)),
        allocate(*device, gpu, particleBytes),
        allocate(*device, gpu, count * sizeof(uint32_t)),
        allocate(*device, gpu,
                 (cellCount + count + sortBlocks) * sizeof(uint32_t)),
        allocate(*device, gpu, count * sizeof(uint32_t)),
        allocate(*device, gpu, cellCount * 4 * sizeof(int32_t)),
        allocate(*device, gpu, fill ? count * 4 * sizeof(uint32_t) : 16),
        allocate(*device, gpu, fill ? count * 4 * sizeof(uint32_t) : 16),
        allocate(*device, gpu,
                 sizeof(BubbleLedger) + (fill ? bubbleSlots * 32 : 0)),
        allocate(*device, gpu, fill ? cellCount * 48 : 16),
        allocate(*device, gpu, fill ? cellCount * 16 : 16),
        allocate(*device, gpu,
                 fill ? ((2 * bubbleVoxelsPerCellCube + 1) * cellCount) * 4
                      : 16),
        allocate(*device, gpu, fill ? pixelCount * 4 : 16)};
    for (auto &buffer : particleBuffers)
      buffers.push_back(std::move(buffer));
  }
  // Sorting alternates particle storage between these binding pairs.
  constexpr std::array<std::pair<unsigned, unsigned>, 3> sortedPairs = {
      std::pair{0u, 11u}, std::pair{12u, 14u}, std::pair{16u, 17u}};
  auto type = DescriptorType::eStorageBuffer;
  auto stage = ShaderStageFlagBits::eCompute;
  std::vector<DescriptorSetLayoutBinding> bindings;
  for (unsigned i = 0; i < buffers.size(); i++)
    bindings.emplace_back(i, type, 1, stage);
  auto layout = device->createDescriptorSetLayoutUnique({{}, bindings});
  PushConstantRange range(stage, 0, sizeof(Settings));
  auto pipelineLayout =
      device->createPipelineLayoutUnique({{}, *layout, range});
  DescriptorPoolSize size(type, 2 * buffers.size());
  auto pool = device->createDescriptorPoolUnique({{}, 2, 1, &size});
  const std::array setLayouts = {*layout, *layout};
  auto sets = device->allocateDescriptorSets({*pool, setLayouts});
  for (unsigned parity = 0; parity < sets.size(); parity++)
    for (unsigned i = 0; i < buffers.size(); i++) {
      unsigned source = i;
      if (((bay || refuel) && i < 2) ||
          (stream && !meander && (i == 4 || i == 5)))
        source = i ^ parity;
      if (!bay && !refuel)
        for (auto [first, second] : sortedPairs)
          if (parity == 1 && (i == first || i == second))
            source = i == first ? second : first;
      DescriptorBufferInfo info(*buffers[source].buffer, 0, VK_WHOLE_SIZE);
      device->updateDescriptorSets(
          WriteDescriptorSet(sets[parity], i, 0, 1, type, nullptr, &info), {});
    }
  unsigned parity = 0;
  auto simulation =
      refuel ? loadPipeline(*device, *pipelineLayout, "/refuel.spv")
      : bay  ? loadPipeline(*device, *pipelineLayout,
                            meander  ? "/meander.spv"
                            : stream ? "/creek.spv"
                                     : "/bay.spv")
             : loadPipeline(*device, *pipelineLayout,
                            fill                ? "/simulation-fill.spv"
                            : settings.packed() ? "/simulation-packed.spv"
                                                : "/simulation.spv");
  auto hydraulics = estuary
                        ? loadPipeline(*device, *pipelineLayout, "/pontar.spv")
                        : UniquePipeline{};
  auto pressure = (bay || refuel) ? UniquePipeline{}
                                  : loadPipeline(*device, *pipelineLayout,
                                                 fill ? "/pressure-fill.spv"
                                                      : "/pressure.spv");
  auto rendering =
      (bay || refuel) ? UniquePipeline{}
                      : loadPipeline(*device, *pipelineLayout,
                                     fill                ? "/surface-fill.spv"
                                     : settings.packed() ? "/surface-packed.spv"
                                                         : "/surface.spv");
  auto commands = device->createCommandPoolUnique(
      {CommandPoolCreateFlagBits::eResetCommandBuffer, family});
  constexpr uint32_t slots = 2;
  auto frames = device->allocateCommandBuffers(
      {*commands, CommandBufferLevel::ePrimary, slots});
  std::array<UniqueSemaphore, slots> acquired;
  std::array<UniqueFence, slots> fences;
  for (unsigned i = 0; i < slots; i++) {
    acquired[i] = device->createSemaphoreUnique({});
    fences[i] = device->createFenceUnique({FenceCreateFlagBits::eSignaled});
  }
  unsigned slot = 0;
  std::vector<UniqueSemaphore> finished;
  for (size_t i = 0; i < images.size(); i++)
    finished.push_back(device->createSemaphoreUnique({}));
  constexpr uint32_t maxQueries = 1024;
  auto queries =
      device->createQueryPoolUnique({{}, QueryType::eTimestamp, maxQueries});
  std::vector<std::string> queryLabels;
  std::map<std::string, double> gpuCost;
  if (!bay && !refuel)
    reset(*device, *buffers[0].memory, *buffers[1].memory, dense, settings);
  bool paused = false;
  auto start = std::chrono::steady_clock::now();
  int steps = 0;
  // The tank advances whole display intervals in CFL-limited substeps. The
  // nozzle releases 720 particles per second per unit of sample density,
  // rounded so the cumulative release stays exact.
  const double nozzleParticlesPerSecond = 720. * samples;
  double fillSeconds = 0, emissionTarget = 0;
  uint64_t emittedParticles = 0;
  int consumedSinceSort = 0, fillSubsteps = 0;
  uint32_t steadyStart = 0, exitedAt40 = 0;
  double lastSubstepDt = 1. / 120;
  HydrostaticFit hydrostatic;
  bool spaceHeld = false, waterHeld = false, waterClock = false;
  auto previous = start;
  double accumulated = 0;
  std::vector<double> timings;
  std::array<double, 4> cost{};
  int profiledFrames = 0;

  const bool timed = profile || !window;
  const bool replay = mode == "--realtime";
  auto titleStart = start;
  int titleFrames = 0;
  const bool gateCycle = mode == "--gate-cycle";
  const int frameLimit = fill && (mode == "--settle" || record || gpuProfile)
                             ? 3000
                         : estuary && options.steps  ? options.steps
                         : record                    ? 600
                         : mode == "--bay-endurance" ? 1800
                         : mode == "--sample"        ? 3
                         : profile                   ? 180
                         : mode == "--settle"        ? 300
                         : gateCycle                 ? 120
                                                     : 30;
  while (window ? !glfwWindowShouldClose(window) && (!smoke || steps < 12) &&
                      (!profile || steps < frameLimit * stepsPerFrame) &&
                      (!replay || steps < 10 * stepRate)
                : steps < ((fill || estuary) && options.steps
                               ? options.steps
                               : frameLimit * stepsPerFrame)) {
    auto frameStart = std::chrono::steady_clock::now();
    if (window) {
      if (paused && !timed)
        glfwWaitEventsTimeout(0.03);
      else
        glfwPollEvents();
      double x, y;
      glfwGetCursorPos(window, &x, &y);
      settings.mouseX = float(x / width - 0.5);
      settings.mouseY = float(y / height - 0.5);
      settings.force = glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) -
                       glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_RIGHT);
      float elapsed =
          std::chrono::duration<float>(frameStart - previous).count();
      float cameraStep = std::min(elapsed, 0.05f);
      settings.zoom = std::clamp(
          settings.zoom + (meander ? settings.zoom : 1.f) * cameraStep *
                              (glfwGetKey(window, GLFW_KEY_EQUAL) -
                               glfwGetKey(window, GLFW_KEY_MINUS)),
          bay ? .32f : .7f,
          estuary   ? 160.f
          : meander ? 75.f
          : bay     ? 3.f
                    : 1.9f);
      if (replay) {
        float seconds = steps * settings.dt;
        settings.mouseX = 0.24f * std::sin(seconds * 2);
        settings.mouseY = 0.11f;
        settings.force = seconds > 1 ? 1 : 0;
        settings.angle = 0.46f + seconds * 0.32f;
      }
      if (glfwGetKey(window, GLFW_KEY_F1) || glfwGetKey(window, GLFW_KEY_T))
        nextScene = Scene::Tank;
      if (glfwGetKey(window, GLFW_KEY_F2) ||
          (!meander && glfwGetKey(window, GLFW_KEY_V)))
        nextScene = Scene::River;
      if (glfwGetKey(window, GLFW_KEY_F3) || glfwGetKey(window, GLFW_KEY_D))
        nextScene = Scene::Dam;
      if (glfwGetKey(window, GLFW_KEY_F4) || glfwGetKey(window, GLFW_KEY_B))
        nextScene = Scene::Bay;
      for (int index = 0; index < int(Scene::Fill) - int(Scene::Waterfall);
           ++index)
        if (glfwGetKey(window, GLFW_KEY_F5 + index))
          nextScene = Scene(int(Scene::Waterfall) + index);
      if (glfwGetKey(window, GLFW_KEY_G))
        nextScene = Scene::Fill;
      if (glfwGetKey(window, GLFW_KEY_M))
        nextScene = Scene::Meander;
      if (glfwGetKey(window, GLFW_KEY_F12))
        nextScene = Scene::Creek;
      if (glfwGetKey(window, GLFW_KEY_F11))
        nextScene = Scene::Refuel;
      if (nextScene != scene)
        break;
      if (scene == Scene::Dam) {
        settings.gateOpen =
            std::clamp(settings.gateOpen +
                           cameraStep * 0.55f *
                               (glfwGetKey(window, GLFW_KEY_RIGHT_BRACKET) -
                                glfwGetKey(window, GLFW_KEY_LEFT_BRACKET)),
                       0.f, 1.f);
        if (glfwGetKey(window, GLFW_KEY_C))
          settings.gateOpen = 0;
        if (glfwGetKey(window, GLFW_KEY_O))
          settings.gateOpen = 1;
      }
      if (glfwGetKey(window, GLFW_KEY_ESCAPE))
        break;
      bool spaceDown = glfwGetKey(window, GLFW_KEY_SPACE);
      if (spaceDown && !spaceHeld)
        paused = !paused;
      spaceHeld = spaceDown;
      if (glfwGetKey(window, GLFW_KEY_R)) {
        queue.waitIdle();
        initialize = true;
        if (refuel)
          panel = cryo::Panel(transferCase);
        settings.gateOpen = stream ? 1 : gate;
        steps = 0;
        settings.targetX = meander ? 9600 : 0;
        settings.targetZ = meander ? 37000 : 0;
        if (estuary)
          view(options.view);
        else if (meander) {
          river.emplace(terrainSeed, 1150, .031, climate);
          flood.reset();
        }
        parity = 0;
        if (!bay && !refuel && !stream)
          reset(*device, *buffers[0].memory, *buffers[1].memory, dense,
                settings);
      }
      if (meander && !estuary) {
        bool pressed = glfwGetKey(window, GLFW_KEY_F);
        if (pressed && !eventHeld && survey.empty()) {
          eventMode = !eventMode;
          flood.reset();
          initialize = true;
        }
        eventHeld = pressed;
        bool down = glfwGetKey(window, GLFW_KEY_W);
        if (down && !waterHeld && !eventMode)
          waterClock = !waterClock;
        waterHeld = down;
      }
      if (stream) {
        settings.gateOpen = std::clamp(
            settings.gateOpen +
                cameraStep *
                    (glfwGetKey(window, meander ? GLFW_KEY_RIGHT_BRACKET
                                                : GLFW_KEY_UP) -
                     glfwGetKey(window, meander ? GLFW_KEY_LEFT_BRACKET
                                                : GLFW_KEY_DOWN)),
            .25f, 1.5f);
        settings.calm =
            meander && (eventMode || estuary) && glfwGetKey(window, GLFW_KEY_V)
                ? 2
                : glfwGetKey(window, GLFW_KEY_E);
        settings.zoom = std::clamp(settings.zoom,
                                   estuary   ? .45f
                                   : meander ? .78f
                                             : 1.f,
                                   estuary   ? 160.f
                                   : meander ? 75.f
                                             : 3.f);
      }
      if (refuel) {
        auto &b = panel.run.inlet;
        b.valvePct = std::clamp(
            b.valvePct + cameraStep * 55. *
                             (glfwGetKey(window, GLFW_KEY_RIGHT_BRACKET) -
                              glfwGetKey(window, GLFW_KEY_LEFT_BRACKET)),
            0., 100.);
        b.pressureKPa =
            std::clamp(b.pressureKPa + cameraStep * 150. *
                                           (glfwGetKey(window, GLFW_KEY_UP) -
                                            glfwGetKey(window, GLFW_KEY_DOWN)),
                       cryo::nitrogen(b.temperatureK).pressure * .001, 3000.);
        panel.speed =
            std::clamp(panel.speed + cameraStep * 40. *
                                         (glfwGetKey(window, GLFW_KEY_EQUAL) -
                                          glfwGetKey(window, GLFW_KEY_MINUS)),
                       1., 100.);
      }
      settings.angle += 1.4f * cameraStep *
                        (glfwGetKey(window, GLFW_KEY_RIGHT) -
                         glfwGetKey(window, GLFW_KEY_LEFT));
      settings.elevation = std::clamp(
          settings.elevation + 1.1f * cameraStep *
                                   (glfwGetKey(window, GLFW_KEY_UP) -
                                    glfwGetKey(window, GLFW_KEY_DOWN)),
          estuary   ? .18f
          : meander ? .51f
                    : 0.1f,
          1.45f);
      if (bay) {
        const float distance = (estuary   ? 1500.f
                                : meander ? 14000.f
                                          : 55.f) *
                               cameraStep / settings.zoom;
        const float lateral = distance * (glfwGetKey(window, GLFW_KEY_L) -
                                          glfwGetKey(window, GLFW_KEY_J));
        const float forward = distance * (glfwGetKey(window, GLFW_KEY_I) -
                                          glfwGetKey(window, GLFW_KEY_K));
        const float sine = std::sin(settings.angle),
                    cosine = std::cos(settings.angle);
        const float limit = settings.grid[0] * settings.spacing * .38f;
        settings.targetX =
            std::clamp(settings.targetX + lateral * cosine - forward * sine,
                       meander ? 0.f : -limit,
                       estuary   ? pontar::nx * pontar::dx
                       : meander ? 19200.f
                                 : limit);
        settings.targetZ =
            std::clamp(settings.targetZ - lateral * sine - forward * cosine,
                       meander ? 0.f : -settings.offshore * .76f,
                       estuary   ? pontar::nz * pontar::dx
                       : meander ? 74000.f
                                 : 55.f);
      }
      if (estuary) {
        for (size_t k = 0; k < terrain->views.size(); k++)
          if (glfwGetKey(window, GLFW_KEY_1 + int(k)))
            view(k);
      } else if (glfwGetKey(window, GLFW_KEY_1)) {
        settings.material = water;
        settings.absorption = 1;
      }
      if (!bay && glfwGetKey(window, GLFW_KEY_2)) {
        settings.material = silicone;
        settings.absorption = 3;
      }
    }
    if (window && !timed) {
      double seconds =
          std::chrono::duration<double>(frameStart - titleStart).count();
      if (seconds >= (scene == Scene::Dam ? 0.1 : 0.5)) {
        auto title = std::format(
            "Fluid | {} | {} | Mouse lift/push | Arrows orbit | +/- zoom | R "
            "reset | Space pause",
            settings.absorption == 1 ? "1 Water" : "2 Silicone oil",
            paused ? "Paused"
                   : std::format("{:.0f} FPS", titleFrames / seconds));
        title = std::format(
            "F1 Tank | F2 River | F3 Dam | {}{}",
            scene == Scene::Dam
                ? std::format("Gate {:.0f}% [ ] adjust C/O close/open | ",
                              100 * settings.gateOpen)
                : "",
            title);
        if (bay)
          title = std::format(
              "Bay | {} x {} m | {} | IJKL pan | Mouse disturb | Arrows orbit "
              "| +/- "
              "zoom | R reset | Space pause | F1-F4 scenes",
              settings.grid[0] * settings.spacing,
              settings.grid[2] * settings.spacing,
              paused ? "Paused"
                     : std::format("{:.0f} FPS", titleFrames / seconds));
        else
          title = "B Bay | " + title;
        if (lab)
          title = std::format("{} | {:.0f} FPS | R replay | Space pause | "
                              "Arrows orbit | +/- zoom",
                              labNames[experiment], titleFrames / seconds);
        title += " | F5 Falls F6 Turbine F7 Blast F8 Drop F9 Pipes F10 Cage";
        title += " | F11 Refuel | F12 Creek | M Meander";
        if (fill)
          title = std::format("Glass tank | {:.1f} s | {:.0f} FPS | Space "
                              "pause | R empty tank | Arrows orbit",
                              steps * settings.dt, titleFrames / seconds);
        if (stream)
          title = std::format("Glacial creek | {:.0f} FPS | Inlet {:.0f}% "
                              "Up/Down | Hold E erosion | +/- zoom | R reset",
                              titleFrames / seconds, settings.gateOpen * 100);
        if (estuary)
          title = std::format("Pontar | {:.1f} s | 1-8 viewpoints | IJKL pan | "
                              "arrows orbit | +/- zoom | V speed | Space pause",
                              steps * pontar::dt);
        else if (meander)
          title = std::format("Year {:.1f} | W {} | {:.0f} FPS | Sediment "
                              "{:.0f}% [ ] | Hold E bed "
                              "change | IJKL pan | Arrows orbit | +/- zoom",
                              river->year(),
                              waterClock ? "Reference flow" : "Morphology",
                              titleFrames / seconds, settings.gateOpen * 100);
        if (flood)
          title = std::format("Flood {:.1f} s | Net rain {:.1f} mm/h | Hold V "
                              "speed 0-3 m/s | E bed change",
                              flood->balance().seconds, std::max(0., storm));
        if (refuel)
          title = std::format(
              "Liquid nitrogen | {:.0f} FPS | F1-F10 scenes | R reset",
              titleFrames / seconds);
        glfwSetWindowTitle(window, title.c_str());
        titleStart = frameStart;
        titleFrames = 0;
      }
      titleFrames++;
    }
    auto cmd = frames[slot];
    auto &ready = acquired[slot];
    if (refuel || (meander && !estuary))
      parity = slot;
    auto fence = *fences[slot];
    if (device->waitForFences(fence, true, UINT64_MAX) != Result::eSuccess)
      throw std::runtime_error("Frame wait failed");
    device->resetFences(fence);
    cmd.begin(
        CommandBufferBeginInfo{CommandBufferUsageFlagBits::eOneTimeSubmit});
    cmd.pipelineBarrier(
        PipelineStageFlagBits::eTransfer |
            PipelineStageFlagBits::eComputeShader,
        PipelineStageFlagBits::eTransfer |
            PipelineStageFlagBits::eComputeShader,
        {},
        MemoryBarrier(
            AccessFlagBits::eShaderWrite | AccessFlagBits::eTransferWrite,
            AccessFlagBits::eShaderRead | AccessFlagBits::eShaderWrite |
                AccessFlagBits::eTransferRead | AccessFlagBits::eTransferWrite),
        {}, {});
    cmd.bindDescriptorSets(PipelineBindPoint::eCompute, *pipelineLayout, 0,
                           sets[parity], {});
    std::string currentPipeline = "sim";
    if (gpuProfile) {
      queryLabels.clear();
      cmd.resetQueryPool(*queries, 0, maxQueries);
      cmd.writeTimestamp(PipelineStageFlagBits::eBottomOfPipe, *queries, 0);
    }
    auto splitStart = frameStart;
    auto measure = [&](int section) {
      if (!breakdown)
        return;
      cmd.end();
      queue.submit(SubmitInfo(0, nullptr, nullptr, 1, &cmd), nullptr);
      queue.waitIdle();
      auto splitEnd = std::chrono::steady_clock::now();
      cost[section] +=
          std::chrono::duration<double, std::milli>(splitEnd - splitStart)
              .count();
      splitStart = splitEnd;
      cmd.begin(CommandBufferBeginInfo{});
      cmd.bindDescriptorSets(PipelineBindPoint::eCompute, *pipelineLayout, 0,
                             sets[parity], {});
    };
    auto compute = PipelineStageFlagBits::eComputeShader;
    auto transfer = PipelineStageFlagBits::eTransfer;
    auto dispatch = [&](int pass, int items) {
      settings.pass = pass;
      cmd.pushConstants(*pipelineLayout, stage, 0, sizeof(settings), &settings);
      if (meander && pass == 1)
        cmd.dispatch(1024, items / (128 * 1024), 1);
      else if (meander)
        cmd.dispatch((items + 127) / 128, 1, 1);
      else if (stream && pass == 3)
        cmd.dispatch(settings.grid[0] / 128, settings.grid[2] * 4, 1);
      else if (bay && pass != 2 && pass != 4)
        cmd.dispatch(settings.grid[0] / 128, settings.grid[2], 1);
      else
        cmd.dispatch((items + 127) / 128, 1, 1);
      if (gpuProfile) {
        queryLabels.push_back(currentPipeline + ":" + std::to_string(pass));
        cmd.writeTimestamp(PipelineStageFlagBits::eBottomOfPipe, *queries,
                           queryLabels.size());
      }
      cmd.pipelineBarrier(compute, compute, {},
                          MemoryBarrier(AccessFlagBits::eShaderWrite,
                                        AccessFlagBits::eShaderRead |
                                            AccessFlagBits::eShaderWrite),
                          {}, {});
    };
    cmd.bindPipeline(PipelineBindPoint::eCompute, *simulation);
    if (initialize && !refuel && !meander) {
      if (fill)
        settings.grid[3] = count;
      dispatch(9, lab ? std::max(count, mistSlots) : count);
      if (stream) {
        parity ^= 1;
        cmd.bindDescriptorSets(PipelineBindPoint::eCompute, *pipelineLayout, 0,
                               sets[parity], {});
      }
      initialize = false;
      // Dense substeps gather particles for the next substep as they move.
      if (dense && !bay) {
        dispatch(16, cellCount);
        if (fill)
          settings.grid[3] = 1;
        else
          dispatch(1, count);
      }
    }
    auto now = std::chrono::steady_clock::now();
    accumulated =
        paused
            ? 0
            : std::min(
                  double(stream ? std::max(stepsPerFrame, 8) : 8) * settings.dt,
                  accumulated +
                      std::chrono::duration<double>(now - previous).count());
    previous = now;
    int stepCount =
        !timed && !smoke ? int(accumulated / settings.dt) : stepsPerFrame;
    if (!timed && !smoke) {
      if (meander && !estuary)
        stepCount = std::min(stepCount, 1);
      if (settings.packed() && !meander && !fill)
        stepCount = std::min(stepCount, stepsPerFrame);
      accumulated -= stepCount * settings.dt;
    }
    if (fill && options.steps)
      stepCount = std::min(stepCount, options.steps - steps);
    if (estuary) {
      if (options.steps)
        stepCount = std::min(stepCount, options.steps - steps);
      if (initialize) {
        queue.waitIdle();
        auto memory = *buffers[parity].memory;
        std::memcpy(device->mapMemory(memory, 0, VK_WHOLE_SIZE),
                    terrain->cells.data(),
                    pontar::count * sizeof(pontar::Cell));
        device->unmapMemory(memory);
        memory = *buffers[5].memory;
        std::memset(device->mapMemory(memory, 0, VK_WHOLE_SIZE), 0,
                    pontar::count * 16);
        device->unmapMemory(memory);
        initialize = false;
      }
      cmd.bindPipeline(PipelineBindPoint::eCompute, *hydraulics);
      settings.force = std::max(0., storm) / 3600000.;
      settings.mouseX = 0;
      settings.mouseY = climate.currentMS;
      settings.dt = pontar::dt;
      for (int k = 0; k < stepCount; k++) {
        settings.offshore =
            climate.tideM * std::sin((steps + .5) * pontar::dt * 6.28318530718 /
                                     (12.4206 * 3600));
        dispatch(3, cellCount);
        parity ^= 1;
        cmd.bindDescriptorSets(PipelineBindPoint::eCompute, *pipelineLayout, 0,
                               sets[parity], {});
        ++steps;
      }
      if (record) {
        int frame = steps / stepsPerFrame - 1;
        view(std::array{5, 6, 0, 3}.at(frame / 150));
        float progress = float(frame % 150) / 149 - .5f;
        settings.angle += progress * .28f;
        settings.zoom *= 1 + .15f * progress;
      }
      settings.simulationSeconds = steps * pontar::dt;
      settings.dt = 1.f / stepRate;
      cmd.bindPipeline(PipelineBindPoint::eCompute, *simulation);
      if (window || !options.steps || steps >= options.steps)
        dispatch(2, pixelCount);
    } else if (meander) {
      double turns = 0;
      if (eventMode) {
        if (!flood) {
          if (!survey.empty())
            flood.emplace(basin::readSurvey(survey), climate,
                          std::max(0., storm), inlet);
          else {
            if (river->channel().empty())
              river->advance(settings.gateOpen);
            flood.emplace(river->map(), climate, std::max(0., storm),
                          river->stats().flowM3S);
          }
        }
        if (stepCount)
          flood->advance(stepCount);
      } else
        for (int k = 0; k < stepCount * (record ? 5 * basin::stepsPerYear : 1);
             k++) {
          if (!waterClock || river->channel().empty())
            river->advance(settings.gateOpen);
          turns +=
              river->cycles() *
              (waterClock ? settings.dt / (basin::yearStep * 365.25 * 86400)
                          : 1.);
        }
      steps += stepCount;
      const auto &channel = river->channel();
      if (channel.size() > 8192)
        throw std::runtime_error("Channel exceeds GPU buffer");
      auto memory = *buffers[slot].memory;
      auto map = static_cast<basin::Sample *>(
          device->mapMemory(memory, 0, VK_WHOLE_SIZE));
      std::memcpy(map, flood ? flood->map().data() : river->map().data(),
                  basin::count * sizeof(basin::Sample));
      for (size_t j = 0; j < channel.size(); j++)
        map[basin::count + j] = {float(channel[j].x), float(channel[j].z), 0,
                                 0};
      device->unmapMemory(memory);
      settings.simulationSeconds = river->year();
      settings.terrainStride = int(channel.size());
      settings.offshore = float(turns);
      if (flood && record)
        settings.calm = 2;
      settings.texelsPerAxis = flood ? 0 : 1;
      settings.raysPerAxis = initialize && !channel.empty();
      initialize = channel.empty();
      currentPipeline = "basin";
      dispatch(0, cellCount);
      if (!flood && channel.size() > 1)
        dispatch(1, parcelCount);
      dispatch(2, pixelCount);
    } else if (refuel) {
      steps += stepCount;
      panel.advance(stepCount / double(stepRate));
      panel.refresh(paused);
      auto memory = *buffers[slot].memory;
      std::memcpy(device->mapMemory(memory, 0, sizeof(panel.frame)),
                  &panel.frame, sizeof(panel.frame));
      device->unmapMemory(memory);
      currentPipeline = "refuel";
      dispatch(2, pixelCount);
    } else if (bay) {
      currentPipeline = stream ? "creek" : "bay";
      for (int substep = 0; substep < stepCount; substep++) {
        settings.simulationSeconds = steps * settings.dt;
        dispatch(1, cellCount);
        parity ^= 1;
        cmd.bindDescriptorSets(PipelineBindPoint::eCompute, *pipelineLayout, 0,
                               sets[parity], {});
        ++steps;
      }
      settings.simulationSeconds = steps * settings.dt;
      measure(0);
      if (breakdown)
        cmd.bindPipeline(PipelineBindPoint::eCompute, *simulation);
      if (stream) {
        settings.offshore = stepCount * settings.dt;
        dispatch(4, pixelCount);
        dispatch(3, cellCount * 4);
      }
      dispatch(2, pixelCount);
    } else {
      if (gateCycle)
        settings.gateOpen = steps < stepRate || steps >= 3 * stepRate ? 0.f
                            : steps < 2 * stepRate                    ? 0.25f
                                                                      : 1.f;
      int substepCount = stepCount;
      const double baseDt = settings.dt;
      if (fill && stepCount > 0) {
        const auto *stats = static_cast<const Mechanics *>(
            device->mapMemory(*buffers[10].memory, 0, sizeof(Mechanics)));
        const float peakCellsPerSecond = std::bit_cast<float>(stats->lateRight);
        device->unmapMemory(*buffers[10].memory);
        substepCount =
            std::clamp(int(std::ceil(stepCount * baseDt * peakCellsPerSecond /
                                     tankOptions.courant)),
                       stepCount, 3 * stepCount);
        fillSubsteps += substepCount;
      }
      const int pendingEmission =
          fill ? int(std::ceil(nozzleParticlesPerSecond * stepCount * baseDt)) +
                     substepCount
               : 0;
      // Reuse a sorted pool while the dormant front holds the coming release.
      // New drops consume a separate range of empty slots each step.
      if (stepCount > 0 &&
          (!fill || !steps ||
           consumedSinceSort + pendingEmission > 48 * samples)) {
        consumedSinceSort = 0;
        // Only sort slots that could have received water. Both buffers
        // start empty, so newly exposed slots are safe after a parity swap.
        if (fill)
          settings.grid[3] = int(std::min<uint64_t>(
              count, emittedParticles + 48 * uint64_t(samples)));
        for (int pass : {10, 11, 12, 14, 15, 13})
          dispatch(pass, pass == 10                 ? cellCount
                         : pass == 14               ? 128
                         : pass == 12 || pass == 15 ? sortBlocks * 128
                                                    : settings.grid[3]);
        parity ^= 1;
        cmd.bindDescriptorSets(PipelineBindPoint::eCompute, *pipelineLayout, 0,
                               sets[parity], {});
      }
      for (int substep = 0; substep < substepCount; substep++) {
        if (fill) {
          settings.dt = float(stepCount * baseDt / substepCount);
          lastSubstepDt = settings.dt;
          settings.simulationSeconds = float(fillSeconds);
          emissionTarget += nozzleParticlesPerSecond * settings.dt;
          settings.emissionBatch =
              int(std::llround(emissionTarget) - int64_t(emittedParticles));
          emittedParticles += settings.emissionBatch;
          fillSeconds += settings.dt;
        } else
          settings.simulationSeconds = steps * settings.dt;
        dispatch(0, cellCount);
        if (!dense)
          dispatch(1, count);
        if (dense)
          dispatch(7, cellCount);
        dispatch(2, cellCount);
        dispatch(4, cellCount);
        dispatch(3, cellCount);
        cmd.bindPipeline(PipelineBindPoint::eCompute, *pressure);
        currentPipeline = "pressure";
        for (int i = 0; i < pressureIterations; i++) {
          dispatch(0, pressurePairs);
          dispatch(1, pressurePairs);
        }
        cmd.bindPipeline(PipelineBindPoint::eCompute, *simulation);
        currentPipeline = "sim";
        dispatch(5, cellCount);
        if (dense)
          dispatch(8, cellCount);
        if (fill) {
          settings.terrainStride = consumedSinceSort;
          consumedSinceSort += settings.emissionBatch;
          settings.calm = substep == substepCount - 1;
        }
        dispatch(6, settings.grid[3]);
        if (lab)
          dispatch(17, mistSlots);
        if (fill)
          dispatch(19, bubbleSlots);
        if (!fill)
          steps++;
      }
      if (fill && stepCount > 0) {
        dispatch(18, 1);
        steps += stepCount;
        settings.dt = float(baseDt);
      }
      settings.simulationSeconds = steps * settings.dt;
      if (!fill || !options.steps || steps >= options.steps) {
        const bool moving = (valley || lab) && cachedView.scene == scene &&
                            (settings.angle != cachedView.angle ||
                             settings.elevation != cachedView.elevation ||
                             settings.zoom != cachedView.zoom);
        const bool dynamicSolid = scene == Scene::Turbine || fallingBody(scene);
        settings.terrainStride = dynamicSolid || (lab && moving) ? 2
                                 : moving                        ? 4
                                                                 : 1;
        const bool refreshTerrain =
            dynamicSolid ||
            ((valley || lab) &&
             (moving || cachedView.scene != scene ||
              cachedView.terrainStride != settings.terrainStride));
        cachedView = settings;
        measure(0);
        cmd.bindPipeline(PipelineBindPoint::eCompute, *rendering);
        currentPipeline = "render";
        if (refreshTerrain) {
          int stride = settings.terrainStride;
          dispatch(8, ((settings.screen[0] + stride - 1) / stride) *
                          ((settings.screen[1] + stride - 1) / stride));
        }
        for (int pass = 0; pass < 8; pass++) {
          int items = pass == 1 ? settings.grid[3] : pixelCount;
          if (pass == 0)
            items = std::max(items, lightTexels);
          if (pass == 2)
            items = std::max(items, lightRays);
          dispatch(pass, items);
          if (fill && pass == 0)
            dispatch(12, cellCount);
          if (lab && pass == 1)
            dispatch(9, mistSlots);
          if (fill && pass == 1) {
            dispatch(11, bubbleSlots);
            dispatch(13, bubbleVoxelsPerCellCube * cellCount);
            dispatch(10, bubbleSlots);
          }
          if (breakdown && (pass == 1 || pass == 5)) {
            measure(pass == 1 ? 1 : 2);
            cmd.bindPipeline(PipelineBindPoint::eCompute, *rendering);
          }
        }
      }
    }
    cmd.pipelineBarrier(compute, transfer | PipelineStageFlagBits::eHost, {},
                        MemoryBarrier(AccessFlagBits::eShaderWrite,
                                      AccessFlagBits::eTransferRead |
                                          AccessFlagBits::eHostRead),
                        {}, {});
    if (window) {
      auto index =
          device->acquireNextImageKHR(*swapchain, UINT64_MAX, *ready).value;
      ImageSubresourceRange color(ImageAspectFlagBits::eColor, 0, 1, 0, 1);
      ImageMemoryBarrier barrier(
          {}, {AccessFlagBits::eTransferWrite}, ImageLayout::eUndefined,
          ImageLayout::eTransferDstOptimal, VK_QUEUE_FAMILY_IGNORED,
          VK_QUEUE_FAMILY_IGNORED, images[index], color);
      cmd.pipelineBarrier(transfer, transfer, {}, {}, {}, barrier);
      BufferImageCopy region(
          0, 0, 0, {ImageAspectFlagBits::eColor, 0, 0, 1}, {},
          {unsigned(settings.screen[0]), unsigned(settings.screen[1]), 1});
      cmd.copyBufferToImage(*buffers[3].buffer, images[index],
                            ImageLayout::eTransferDstOptimal, region);
      barrier.oldLayout = barrier.newLayout;
      barrier.newLayout = ImageLayout::ePresentSrcKHR;
      barrier.srcAccessMask = AccessFlagBits::eTransferWrite;
      barrier.dstAccessMask = {};
      cmd.pipelineBarrier(transfer, PipelineStageFlagBits::eBottomOfPipe, {},
                          {}, {}, barrier);
      cmd.end();
      PipelineStageFlags wait = transfer;
      queue.submit(SubmitInfo(*ready, wait, cmd, *finished[index]), fence);
      auto result =
          queue.presentKHR(PresentInfoKHR(*finished[index], *swapchain, index));
      if (result != Result::eSuccess && result != Result::eSuboptimalKHR)
        throw std::runtime_error("Presentation failed");
    } else {
      cmd.end();
      queue.submit(SubmitInfo(0, nullptr, nullptr, 1, &cmd), fence);
    }
    if (record) {
      queue.waitIdle();
      auto memory = *buffers[3].memory;
      auto source = device->mapMemory(memory, 0, VK_WHOLE_SIZE);
      size_t bytes = size_t(pixelCount) * 4;
      std::vector<uint32_t> capture(pixelCount);
      std::memcpy(capture.data(), source, bytes);
      if (flood)
        basin::floodCaption(capture.data(), flood->balance(), climate, storm);
      else if (!estuary && !fill)
        basin::caption(capture.data(), river->stats(), terrainSeed);
      bool written = std::fwrite(capture.data(), 1, bytes, stdout) == bytes;
      device->unmapMemory(memory);
      if (!written)
        throw std::runtime_error("Time-lapse stream write failed");
    }
    if (!window && fill && steps > 5760) {
      queue.waitIdle();
      hydrostatic.add(*device, *buffers[1].memory, settings, lastSubstepDt);
    }
    if (!window && fill && steps > 0 && steps % 600 == 0) {
      queue.waitIdle();
      auto stats = *static_cast<const Mechanics *>(
          device->mapMemory(*buffers[10].memory, 0, sizeof(Mechanics)));
      device->unmapMemory(*buffers[10].memory);
      const auto stored = stats.emissions - stats.outlet;
      if (steps == 4800) {
        steadyStart = stored;
        exitedAt40 = stats.outlet;
      }
      if (steps == 6000) {
        const double particleM3 =
            std::pow(double(settings.spacing), 3) / samples;
        std::cout << "Discharge 40-50 s "
                  << (stats.outlet - exitedAt40) * particleM3 / 10 * 1000
                  << " L/s against inflow "
                  << nozzleParticlesPerSecond * particleM3 * 1000 << " L/s\n";
      }
      if (steps == 6000 &&
          std::abs(double(stored) - steadyStart) > 600 * samples)
        throw std::runtime_error("Tank storage still drifting after overflow");
      std::cout << steps / 120 << "s stored "
                << stored * std::pow(double(settings.spacing), 3) / samples
                << " m3, exited " << stats.outlet << " leaks "
                << stats.closedLeaks << std::endl;
    }
    if (!window && scene == Scene::Tank && mode == "--settle" && steps == 336) {
      queue.waitIdle();
      const void *particles =
          device->mapMemory(*buffers[parity ? 11 : 0].memory, 0, VK_WHOLE_SIZE);
      int pinned = 0;
      for (int i = 0; i < count; i++)
        pinned += readParticle(particles, i, settings).position[1] > ny - 1.11f;
      device->unmapMemory(*buffers[parity ? 11 : 0].memory);
      std::cout << "Ceiling contact after rebound " << pinned << "\n";
      if (pinned > count / 1000)
        throw std::runtime_error("Water stuck to ceiling");
    }
    if (gpuProfile) {
      queue.waitIdle();
      std::vector<uint64_t> stamps(queryLabels.size() + 1);
      if (device->getQueryPoolResults(
              *queries, 0, stamps.size(), stamps.size() * sizeof(uint64_t),
              stamps.data(), sizeof(uint64_t),
              QueryResultFlagBits::e64 | QueryResultFlagBits::eWait) !=
          Result::eSuccess)
        throw std::runtime_error("Timestamp query failed");
      const bool isProfiledFrame = !fill || steps > 5400;
      for (size_t i = 0; isProfiledFrame && i < queryLabels.size(); i++)
        gpuCost[queryLabels[i]] += (stamps[i + 1] - stamps[i]) * 1e-6;
      profiledFrames += isProfiledFrame;
    }
    slot = (slot + 1) % slots;
    if (breakdown)
      queue.waitIdle();
    if (breakdown)
      cost[3] += std::chrono::duration<double, std::milli>(
                     std::chrono::steady_clock::now() - splitStart)
                     .count();
    if (timed || replay)
      timings.push_back(std::chrono::duration<double, std::milli>(
                            std::chrono::steady_clock::now() - frameStart)
                            .count());
  }
  queue.waitIdle();
  if (gpuProfile && !timings.empty()) {
    double total = 0;
    for (const auto &[label, duration] : gpuCost) {
      std::cout << label << " " << duration / profiledFrames << " ms\n";
      total += duration;
    }
    std::cout << "GPU total " << total / profiledFrames << " ms per frame\n";
  }
  if (!timings.empty() && !record) {
    if (breakdown) {
      std::cout << "Split submissions (ms incl. synchronization): physics, "
                   "splat, filter, shading:";
      for (double duration : cost)
        std::cout << " " << duration / timings.size();
      std::cout << "\n";
    }
    if (fill && !options.steps && timings.size() >= 600) {
      double total = 0;
      for (auto it = timings.end() - 600; it != timings.end(); ++it)
        total += *it;
      std::sort(timings.end() - 600, timings.end());
      std::cout << "Final 10 seconds " << 600000 / total << " fps, p95 "
                << timings[timings.size() - 30] << " ms\n";
    }
    std::sort(timings.begin(), timings.end());
    double elapsed =
        std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
            .count();
    if (options.steps && (fill || estuary))
      std::cout << steps << " steps, one rendered frame in " << elapsed
                << " s\n";
    else
      std::cout << steps << " steps, " << timings.size() << " frames, "
                << timings.size() / elapsed << " fps, p95 "
                << timings[timings.size() * 95 / 100] << " ms, "
                << (flood ? flood->balance().seconds
                          : steps * (estuary   ? pontar::dt
                                     : meander ? basin::yearStep
                                               : settings.dt)) /
                       elapsed
                << (meander && !estuary && !flood ? " model years/s\n"
                                                  : "x real time\n");
  }
  if (!window && refuel) {
    auto pixels = static_cast<const unsigned char *>(
        device->mapMemory(*buffers[3].memory, 0, VK_WHOLE_SIZE));
    std::ofstream out("refuel.ppm", std::ios::binary);
    out << "P6\n" << width << " " << height << "\n255\n";
    int bright = 0;
    for (int i = 0; i < pixelCount; i++) {
      bright += pixels[4 * i + 1] > 175;
      for (int channel = 2; channel >= 0; --channel)
        out.put(pixels[4 * i + channel]);
    }
    device->unmapMemory(*buffers[3].memory);
    if (panel.run.status().starts_with("outside"))
      throw std::runtime_error(panel.run.status());
    if (!out || bright < 1000)
      throw std::runtime_error("Missing transfer display");
    const auto &s = panel.run.model.state();
    std::cout << panel.run.status() << " at " << s.timeS << " s, "
              << s.pressureKPa << " kPa, " << s.fillPct << "% fill\n";
  } else if (!window && stream) {
    auto read = [&](unsigned i) {
      return static_cast<const float *>(
          device->mapMemory(*buffers[i].memory, 0, VK_WHOLE_SIZE));
    };
    if (estuary) {
      terrain->audit(reinterpret_cast<const pontar::Cell *>(read(parity)),
                     read(5), steps * double(pontar::dt), std::max(0., storm),
                     options.output);
      device->unmapMemory(*buffers[parity].memory);
      device->unmapMemory(*buffers[5].memory);
    } else if (meander) {
      if (flood) {
        auto b = flood->balance();
        std::cout << "Event seconds " << b.seconds << " rainfall m3 " << b.rain
                  << " net ocean m3 " << b.ocean << " water residual m3 "
                  << b.residual << "\n";
        if (!(std::abs(b.residual) < .01))
          throw std::runtime_error("Event water balance failed");
      }
      auto stats = river->stats();
      if (survey.empty())
        std::cout << "Year " << stats.year << " sinuosity " << stats.sinuosity
                  << " new land " << stats.landKm2 << " km2, sediment residual "
                  << stats.errorM3 << " m3\n";
      if (!(std::abs(stats.errorM3) < .01))
        throw std::runtime_error("Basin conservation failed");
      auto counts = static_cast<const uint32_t *>(
          device->mapMemory(*buffers[4].memory, 0, VK_WHOLE_SIZE));
      uint64_t parcels = 0;
      for (int i = 0; i < cellCount; i++)
        parcels += counts[i];
      device->unmapMemory(*buffers[4].memory);
      if (parcels != (flood ? 0u : unsigned(parcelCount)))
        throw std::runtime_error("Lost tracer parcels");
    } else {
      creek::check(read(parity), read(2), read(4 + parity), cellCount,
                   settings.spacing, steps * settings.dt);
      for (unsigned i : {parity, 2u, 4 + parity})
        device->unmapMemory(*buffers[i].memory);
    }
    auto pixels = reinterpret_cast<const unsigned char *>(read(3));
    std::ofstream out(estuary   ? "pontar.ppm"
                      : meander ? "meander.ppm"
                                : "creek.ppm",
                      std::ios::binary);
    out << "P6\n" << width << " " << height << "\n255\n";
    for (int i = 0; i < pixelCount; i++)
      for (int channel = 2; channel >= 0; channel--)
        out.put(pixels[i * 4 + channel]);
    device->unmapMemory(*buffers[3].memory);
    if (!out)
      throw std::runtime_error("Missing creek image");
  } else if (!window && bay) {
    checkBay(*device, *buffers[parity].memory, *buffers[2].memory,
             *buffers[3].memory, settings);
  } else if (!window) {
    int expected = -1;
    bool invalidFlow = false;
    if (valley) {
      auto counters = static_cast<uint32_t *>(
          device->mapMemory(*buffers[10].memory, 0, 16));
      auto exited = counters[0], crossed = counters[1], leaks = counters[2];
      device->unmapMemory(*buffers[10].memory);
      std::cout << "Outlet " << exited << " gate crossings " << crossed
                << " closed leaks " << leaks << "\n";
      if (leaks || (gateCycle && !crossed) ||
          (scene == Scene::River &&
           (!exited || (mode == "--settle" && exited < uint32_t(count)))) ||
          (scene == Scene::Dam && !gateCycle &&
           ((gate == 0 && (crossed || exited)) ||
            (mode != "--sample" && gate >= 0.1f && !crossed))))
        throw std::runtime_error("Invalid valley flow");
    }
    if (lab) {
      auto stats = *static_cast<const Mechanics *>(
          device->mapMemory(*buffers[10].memory, 0, sizeof(Mechanics)));
      device->unmapMemory(*buffers[10].memory);
      if (fill) {
        expected = int(stats.emissions - stats.outlet);
        std::cout << "Emitted " << stats.emissions << " exited " << stats.outlet
                  << " active " << expected << " first discharge s "
                  << (stats.left ? (stats.left - 1) / 1000. : 0.)
                  << " pipe entries " << stats.gateCrossings
                  << " spray tracers " << stats.impacts << " mist tracers "
                  << stats.lateLeft << "\n";
        const auto ledger = *static_cast<const BubbleLedger *>(
            device->mapMemory(*buffers[18].memory, 0, sizeof(BubbleLedger)));
        device->unmapMemory(*buffers[18].memory);
        const double airM3 = ledger.emitted * bubbleParcelAirM3;
        std::cout << "Entrained air " << airM3 * 1000 << " L ("
                  << airM3 / std::max(1e-9, double(stats.emissions) *
                                                std::pow(settings.spacing, 3) /
                                                samples)
                  << " of inflow) in " << ledger.emitted << " parcels, "
                  << ledger.live << " live, " << ledger.surfaced
                  << " surfaced, " << ledger.burst << " burst, "
                  << ledger.dropped << " dropped for lack of slots\n";
        if (ledger.emitted != ledger.live + ledger.burst + ledger.dropped)
          invalidFlow = true;
        if (std::getenv("FLUID_BUBBLE_PROFILE")) {
          const auto *slots = reinterpret_cast<const float *>(
              static_cast<const char *>(
                  device->mapMemory(*buffers[18].memory, 0, VK_WHOLE_SIZE)) +
              sizeof(BubbleLedger));
          std::array<double, 15> airByX{}, airByY{}, ageByY{};
          std::array<int, 15> countByY{};
          for (int slot = 0; slot < bubbleSlots; slot++) {
            const float *record = slots + slot * 8;
            if (record[3] <= 0)
              continue;
            const int column = std::clamp(int(record[0] / 3), 0, 14);
            const int row = std::clamp(int(record[1] / 2), 0, 14);
            airByX.at(column) += bubbleParcelAirM3 * 1000;
            airByY.at(row) += bubbleParcelAirM3 * 1000;
            ageByY.at(row) += record[3];
            countByY.at(row)++;
          }
          device->unmapMemory(*buffers[18].memory);
          for (int bin = 0; bin < 15; bin++)
            std::cout << "bubbles x " << bin * 3 * settings.spacing << " m "
                      << airByX.at(bin) << " L | y "
                      << bin * 2 * settings.spacing << " m " << airByY.at(bin)
                      << " L mean age "
                      << ageByY.at(bin) / std::max(1, countByY.at(bin))
                      << " s\n";
        }
        std::cout << "Physics substeps " << fillSubsteps << " over "
                  << steps / 120. << " s, mean dt "
                  << 1000. * steps / 120. / std::max(1, fillSubsteps)
                  << " ms, last frame peak speed "
                  << std::bit_cast<float>(stats.lateRight) * settings.spacing
                  << " m/s\n";
        // The mean level reaches the 0.918 m pipe invert after 20.1 s. Waves
        // may spill a crest earlier, but not before 85% of that volume.
        constexpr uint32_t earliestDischargeMs = 17'100;
        if (stats.emissions != emittedParticles || stats.closedLeaks ||
            (steps >= 240 && (!stats.impacts || !stats.lateLeft)) ||
            ((mode == "--settle" || record || options.steps >= 6000) &&
             (!stats.outlet || stats.left < earliestDischargeMs)))
          invalidFlow = true;
      }
      if (!std::isfinite(stats.angle + stats.omega + stats.speed +
                         stats.height))
        throw std::runtime_error("Invalid rigid body state");
      if (settings.simulationSeconds >= .99f) {
        if (scene == Scene::Waterfall &&
            (!stats.impacts || !stats.emissions || !stats.outlet))
          throw std::runtime_error(
              "Missing waterfall impact, mist or drainage");
        if (scene == Scene::Turbine &&
            (!stats.contacts || std::abs(stats.angle) < .01f))
          throw std::runtime_error("Flow failed to drive turbine");
        if (fallingBody(scene) &&
            (!stats.contacts || stats.height >= 19 ||
             stats.height < (scene == Scene::Cage ? 7.19f : 3.79f)))
          throw std::runtime_error("Casting failed to enter water");
        if (scene == Scene::Blast && (!stats.impulses || !stats.emissions))
          throw std::runtime_error("Blast failed to displace water");
        if (scene == Scene::Pipes &&
            (!stats.outlet || !stats.left || !stats.right ||
             (settings.simulationSeconds >= 10.f &&
              (!stats.lateLeft || !stats.lateRight))))
          throw std::runtime_error("Missing branch flow or drainage");
      }
      if (!fill)
        std::cout << "Outlet " << stats.outlet << " branches " << stats.left
                  << " / " << stats.right << " after 8 s " << stats.lateLeft
                  << " / " << stats.lateRight << " mist " << stats.emissions
                  << " contacts " << stats.contacts << " impulses "
                  << stats.impulses << " impacts " << stats.impacts << " rotor "
                  << stats.angle << " rad " << stats.omega << " rad/s body "
                  << stats.height * cellMeters << " m "
                  << stats.speed * cellMeters << " m/s\n";
    }
    if (fill)
      settings.grid[3] = count;
    check(*device, *buffers[parity ? 11 : 0].memory, *buffers[3].memory,
          *buffers[2].memory, mode, settings, expected);
    if (!fill || steps > 1)
      checkPressure(*device, *buffers[1].memory, cellCount);
    if (fill && steps >= 6000)
      hydrostatic.check(settings.material.densityKgM3);
    if (invalidFlow)
      throw std::runtime_error("Invalid fill or drain");
  }
  return nextScene;
}
int main(int argc, char **argv) try {
  int samples = 0, startYears = 0;
  pontar::Options options;
  unsigned terrainSeed = 17;
  basin::Climate climate;
  double storm = -1, inlet = -1;
  std::string survey;
  Scene scene = Scene::Tank;
  float gate = 0;
  std::string_view mode;
  cryo::Case transferCase;
  for (int i = 1; i < argc; i++) {
    const std::string_view arg = argv[i];
    if (arg == "--help") {
      std::cout
          << "fluid [--tank | --fill | --river | --dam | --bay] [--gate "
             "0..100]\n"
             "  G --fill  Glass tank with an overhead inlet and overflow pipe. "
             "--fill-video emits 50 s of 60 fps BGRA. --courant C caps "
             "particle travel per substep in cells (default 1).\n"
             "  --pontar [--view 1..8] [--steps N] [--export-state FILE] "
             "[--inlet m3/s] [--seed N] [--tour]\n"
             "  M --meander [--years N] [--seed N]  50 km alluvial river\n  "
             "--rain mm/year --current m/s --tide amplitude_m [--storm "
             "mm/hour] [--survey FILE --inlet m3/s]\n"
             "  --meander --storm mm/hour --flood-video writes 600 BGRA speed "
             "frames\n"
             "  --meander --timelapse writes 600 raw 1280x800 BGRA frames to "
             "stdout\n"
             "  F12 --creek    Alpine creek with mobile sediment\n"
             "  F11 --refuel [--case FILE]   LN2 transfer monitor\n"
             "  F5 --waterfall, F6 --turbine, F7 --blast, F8 --drop, F9 "
             "--pipes, F10 --cage. R restarts.\n"
             "  Bay grid spacing in metres: 0.5 --light, 1/3 default, 0.25 "
             "--high. --ultra spans 1280 x 512 m at 0.25 m.\n"
             "  --bay-endurance runs a minute of simulated coastal flow.\n"
             "  Default particles per cell: tank 100, river 160, dam 120.\n"
             "  --light 8, --dense 80, --fine 160, --high 800, --ultra 8000.\n"
             "  High and ultra prioritize density over frame rate.\n"
             "  --sample renders three frames offscreen. --benchmark renders "
             "thirty.\n"
             "  --gpu-profile renders thirty and prints GPU time per pass.\n";
      return 0;
    }
    if (arg == "--pontar")
      scene = Scene::Pontar;
    else if (arg == "--export-state" || arg == "--view" || arg == "--steps") {
      if (++i >= argc)
        throw std::runtime_error("Missing simulation option");
      if (arg == "--export-state")
        options.output = argv[i];
      else {
        double v = cryo::number(argv[i]);
        if (!(v >= 1 && v == std::floor(v) &&
              v <= (arg == "--view" ? 8 : 10000000)))
          throw std::runtime_error("Invalid steps or view");
        if (arg == "--view")
          options.view = int(v) - 1;
        else
          options.steps = int(v);
      }
    } else if (arg == "--survey" || arg == "--inlet") {
      if (++i >= argc)
        throw std::runtime_error("Missing flood input");
      if (arg == "--survey")
        survey = argv[i];
      else {
        inlet = cryo::number(argv[i]);
        if (!(inlet >= 0 && inlet <= 10000))
          throw std::runtime_error("Invalid inlet");
      }
    } else if (arg == "--storm") {
      if (++i >= argc)
        throw std::runtime_error("Expected net storm intensity");
      storm = cryo::number(argv[i]);
      if (!(storm >= 0 && storm <= 500))
        throw std::runtime_error("Storm must be 0..500 mm/h");
    } else if (arg == "--rain" || arg == "--current" || arg == "--tide") {
      if (++i >= argc)
        throw std::runtime_error("Missing forcing value");
      double value = cryo::number(argv[i]);
      if (arg == "--rain")
        climate.rainMmYear = value;
      else if (arg == "--current")
        climate.currentMS = value;
      else
        climate.tideM = value;
    } else if (arg == "--years" || arg == "--seed") {
      if (++i >= argc)
        throw std::runtime_error("Expected integer");
      double value = cryo::number(argv[i]);
      if (value != std::floor(value) || value < 0 ||
          value > (arg == "--years" ? 10000. : 4294967295.))
        throw std::runtime_error("Invalid years or seed");
      if (arg == "--years")
        startYears = int(value);
      else
        terrainSeed = unsigned(value);
    } else if (arg == "--meander")
      scene = Scene::Meander;
    else if (arg == "--creek")
      scene = Scene::Creek;
    else if (arg == "--refuel")
      scene = Scene::Refuel;
    else if (arg == "--case") {
      if (++i >= argc)
        throw std::runtime_error("Missing case file");
      transferCase = cryo::readCase(argv[i]);
      scene = Scene::Refuel;
    } else if (arg == "--courant") {
      if (++i >= argc)
        throw std::runtime_error("Missing Courant number");
      tankOptions.courant = cryo::number(argv[i]);
      if (!(tankOptions.courant >= .1 && tankOptions.courant <= 4))
        throw std::runtime_error("Courant number must lie in 0.1..4");
    } else if (arg == "--fill")
      scene = Scene::Fill;
    else if (arg == "--waterfall")
      scene = Scene::Waterfall;
    else if (arg == "--turbine")
      scene = Scene::Turbine;
    else if (arg == "--blast")
      scene = Scene::Blast;
    else if (arg == "--drop")
      scene = Scene::Drop;
    else if (arg == "--cage")
      scene = Scene::Cage;
    else if (arg == "--pipes")
      scene = Scene::Pipes;
    else if (arg == "--bay")
      scene = Scene::Bay;
    else if (arg == "--river")
      scene = Scene::River;
    else if (arg == "--tank")
      scene = Scene::Tank;
    else if (arg == "--dam")
      scene = Scene::Dam;
    else if (arg == "--gate") {
      if (i + 1 == argc)
        throw std::runtime_error("--gate requires a percentage");
      std::string value = argv[++i];
      size_t used;
      gate = std::stof(value, &used) / 100.f;
      if (used != value.size() || !(gate >= 0 && gate <= 1))
        throw std::runtime_error("Expected gate opening from 0 to 100");
    } else if (arg == "--light")
      samples = 8;
    else if (std::string_view(argv[i]) == "--dense")
      samples = 80;
    else if (arg == "--fine")
      samples = 160;
    else if (arg == "--high")
      samples = 800;
    else if (arg == "--ultra")
      samples = 8000;
    else
      mode = argv[i];
  }
  if (!survey.empty() && (storm < 0 || startYears || climate.rainMmYear != 0))
    throw std::runtime_error(
        "Use --survey with --storm and no --years or --rain");
  if (inlet < 0)
    inlet = scene == Scene::Pontar ? 240 : 1150;
  if (scene != Scene::Pontar && inlet != 1150 && survey.empty())
    throw std::runtime_error("Use --inlet 0..10000 with --survey");
  if (scene == Scene::Pontar) {
    if (inlet > 1200 || startYears || climate.rainMmYear || !survey.empty() ||
        std::abs(climate.currentMS) > 2 || climate.tideM < 0 ||
        climate.tideM > 4)
      throw std::runtime_error("Pontar supports --inlet 0..1200, --storm, "
                               "--current and --tide for events");
    if (mode == "--tour" && (options.steps || !options.output.empty()))
      throw std::runtime_error("Use --tour without --steps or --export-state");
    if (options.steps || !options.output.empty())
      mode = "--sample";
  }
  if (storm >= 0 && scene != Scene::Pontar &&
      (scene != Scene::Meander || mode == "--timelapse"))
    throw std::runtime_error(
        "Use --storm with --meander outside timelapse mode");
  if (scene == Scene::Fill && options.steps) {
    if (mode == "--fill-video")
      throw std::runtime_error("Use --fill-video without --steps");
    mode = "--sample";
  }
  if (mode == "--tour" && scene != Scene::Pontar)
    throw std::runtime_error("Use --tour with --pontar");
  if (mode == "--fill-video" && scene != Scene::Fill)
    throw std::runtime_error("Use --fill-video with --fill");
  if (mode == "--tour" || mode == "--flood-video" || mode == "--fill-video") {
    if (mode == "--flood-video" && (scene != Scene::Meander || storm < 0))
      throw std::runtime_error("Use --meander --storm mm/hour --flood-video");
    std::cout.rdbuf(std::cerr.rdbuf());
    run(nullptr, mode, samples, scene, gate, transferCase, startYears,
        terrainSeed, climate, storm, survey, inlet, options);
    return std::fflush(stdout) == 0 ? 0 : 1;
  }
  if (mode == "--timelapse") {
    if (scene != Scene::Meander || startYears)
      throw std::runtime_error("Use --meander --timelapse without --years");
    std::cout.rdbuf(std::cerr.rdbuf());
    run(nullptr, mode, samples, scene, gate, transferCase, 0, terrainSeed,
        climate, storm, survey, inlet, options);
    return std::fflush(stdout) == 0 ? 0 : 1;
  }
  if (mode == "--gate-cycle")
    scene = Scene::Dam;
  if (mode == "--bay-rest" || mode == "--bay-endurance")
    scene = Scene::Bay;
  if (mode == "--bay-endurance" || mode == "--bay-rest" || mode == "--sample" ||
      mode == "--gate-cycle" || mode == "--benchmark" ||
      mode == "--breakdown" || mode == "--gpu-profile" || mode == "--oil" ||
      mode == "--settle") {
    run(nullptr, mode, samples, scene, gate, transferCase, startYears,
        terrainSeed, climate, storm, survey, inlet, options);
    return 0;
  }
  if (!glfwInit())
    throw std::runtime_error("GLFW initialization failed");
  glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  glfwWindowHint(GLFW_RESIZABLE, GLFW_FALSE);
  glfwWindowHint(GLFW_SCALE_FRAMEBUFFER, GLFW_FALSE);
  auto window = glfwCreateWindow(
      width, height,
      "Fluid | Space pause | R reset | Arrows orbit | 1 water | 2 silicone oil",
      nullptr, nullptr);
  if (!window)
    throw std::runtime_error("Window creation failed");
  while (true) {
    Scene selected =
        run(window, mode, samples, scene, gate, transferCase, startYears,
            terrainSeed, climate, storm, survey, inlet, options);
    if (selected == scene)
      break;
    scene = selected;
    gate = 0;
  }
  glfwDestroyWindow(window);
  glfwTerminate();
} catch (const std::exception &error) {
  std::cerr << error.what() << "\n";
  return 1;
}
