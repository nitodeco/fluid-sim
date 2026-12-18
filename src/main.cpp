#include <charconv>
#include <cstdio>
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

// Shaders compare scenes by these values.
enum class Scene {
  Tank,
  Dam,
  Waterfall,
  Turbine,
  Blast,
  Drop,
  Pipes,
  Cage,
  Fill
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
           : settings.scene == Scene::Dam ? "dam.ppm"
           : settled                      ? "settled.ppm"
           : isOil                        ? "oil.ppm"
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
// Glass tank controls set from the command line.
struct TankOptions {
  double courant = 1.;
  int steps = 0;
};
TankOptions tankOptions;
Scene run(GLFWwindow *window, std::string_view mode, int samples, Scene scene,
          float gate) {
  const bool record = mode == "--fill-video";
  const bool fill = scene == Scene::Fill;
  const bool lab = scene >= Scene::Waterfall;
  const int experiment = int(scene) - int(Scene::Waterfall);
  Settings settings;
  if (samples == 0)
    samples = fill  ? 64
              : lab ? (fallingBody(scene) || scene == Scene::Blast ? 48 : 80)
              : scene == Scene::Tank ? 100
                                     : 120;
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
  const bool valley = scene == Scene::Dam;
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
      : valley ? 7040
               : baseCount / 8;
  const int count = volumeCells * samples;
  Scene nextScene = scene;
  bool initialize = true;
  Settings cachedView;
  constexpr int stepRate = 120;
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
            << " particles" << std::endl;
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
  size_t particleBytes =
      count * (settings.packed() ? sizeof(PackedParticle) : sizeof(Particle));
  const auto limits = gpu.getProperties().limits;
  if (particleBytes > limits.maxStorageBufferRange ||
      unsigned(count + 127) / 128 > limits.maxComputeWorkGroupCount[0])
    throw std::runtime_error(
        "Density exceeds GPU limits. Select a smaller preset.");
  constexpr int cellsPerSortBlock = 1024;
  const int sortBlocks =
      (cellCount + cellsPerSortBlock - 1) / cellsPerSortBlock;
  const int bedCells = settings.grid[0] * settings.grid[2];
  const int lightTexels =
      bedCells * settings.texelsPerAxis * settings.texelsPerAxis;
  const int lightRays = bedCells * settings.raysPerAxis * settings.raysPerAxis;
  std::vector<BufferAllocation> buffers;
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
               fill ? ((2 * bubbleVoxelsPerCellCube + 1) * cellCount) * 4 : 16),
      allocate(*device, gpu, fill ? pixelCount * 4 : 16)};
  for (auto &buffer : particleBuffers)
    buffers.push_back(std::move(buffer));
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
      for (auto [first, second] : sortedPairs)
        if (parity == 1 && (i == first || i == second))
          source = i == first ? second : first;
      DescriptorBufferInfo info(*buffers[source].buffer, 0, VK_WHOLE_SIZE);
      device->updateDescriptorSets(
          WriteDescriptorSet(sets[parity], i, 0, 1, type, nullptr, &info), {});
    }
  unsigned parity = 0;
  auto simulation = loadPipeline(*device, *pipelineLayout,
                                 fill                ? "/simulation-fill.spv"
                                 : settings.packed() ? "/simulation-packed.spv"
                                                     : "/simulation.spv");
  auto pressure = loadPipeline(*device, *pipelineLayout,
                               fill ? "/pressure-fill.spv" : "/pressure.spv");
  auto rendering = loadPipeline(*device, *pipelineLayout,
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
  bool spaceHeld = false;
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
                         : mode == "--sample" ? 3
                         : profile            ? 180
                         : mode == "--settle" ? 300
                         : gateCycle          ? 120
                                              : 30;
  while (window ? !glfwWindowShouldClose(window) && (!smoke || steps < 12) &&
                      (!profile || steps < frameLimit * stepsPerFrame) &&
                      (!replay || steps < 10 * stepRate)
                : steps < (fill && tankOptions.steps
                               ? tankOptions.steps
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
          settings.zoom + cameraStep * (glfwGetKey(window, GLFW_KEY_EQUAL) -
                                        glfwGetKey(window, GLFW_KEY_MINUS)),
          .7f, 1.9f);
      if (replay) {
        float seconds = steps * settings.dt;
        settings.mouseX = 0.24f * std::sin(seconds * 2);
        settings.mouseY = 0.11f;
        settings.force = seconds > 1 ? 1 : 0;
        settings.angle = 0.46f + seconds * 0.32f;
      }
      if (glfwGetKey(window, GLFW_KEY_F1) || glfwGetKey(window, GLFW_KEY_T))
        nextScene = Scene::Tank;
      if (glfwGetKey(window, GLFW_KEY_F3) || glfwGetKey(window, GLFW_KEY_D))
        nextScene = Scene::Dam;
      for (int index = 0; index < int(Scene::Fill) - int(Scene::Waterfall);
           ++index)
        if (glfwGetKey(window, GLFW_KEY_F5 + index))
          nextScene = Scene(int(Scene::Waterfall) + index);
      if (glfwGetKey(window, GLFW_KEY_G))
        nextScene = Scene::Fill;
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
        settings.gateOpen = gate;
        steps = 0;
        parity = 0;
        reset(*device, *buffers[0].memory, *buffers[1].memory, dense, settings);
      }
      settings.angle += 1.4f * cameraStep *
                        (glfwGetKey(window, GLFW_KEY_RIGHT) -
                         glfwGetKey(window, GLFW_KEY_LEFT));
      settings.elevation = std::clamp(
          settings.elevation + 1.1f * cameraStep *
                                   (glfwGetKey(window, GLFW_KEY_UP) -
                                    glfwGetKey(window, GLFW_KEY_DOWN)),
          0.1f, 1.45f);
      if (glfwGetKey(window, GLFW_KEY_1)) {
        settings.material = water;
        settings.absorption = 1;
      }
      if (glfwGetKey(window, GLFW_KEY_2)) {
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
            "F1 Tank | F3 Dam | {}{}",
            scene == Scene::Dam
                ? std::format("Gate {:.0f}% [ ] adjust C/O close/open | ",
                              100 * settings.gateOpen)
                : "",
            title);
        if (lab)
          title = std::format("{} | {:.0f} FPS | R replay | Space pause | "
                              "Arrows orbit | +/- zoom",
                              labNames[experiment], titleFrames / seconds);
        title += " | F5 Falls F6 Turbine F7 Blast F8 Drop F9 Pipes F10 Cage";
        if (fill)
          title = std::format("Glass tank | {:.1f} s | {:.0f} FPS | Space "
                              "pause | R empty tank | Arrows orbit",
                              steps * settings.dt, titleFrames / seconds);
        glfwSetWindowTitle(window, title.c_str());
        titleStart = frameStart;
        titleFrames = 0;
      }
      titleFrames++;
    }
    auto cmd = frames[slot];
    auto &ready = acquired[slot];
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
    if (initialize) {
      if (fill)
        settings.grid[3] = count;
      dispatch(9, lab ? std::max(count, mistSlots) : count);
      initialize = false;
      // Dense substeps gather particles for the next substep as they move.
      if (dense) {
        dispatch(16, cellCount);
        if (fill)
          settings.grid[3] = 1;
        else
          dispatch(1, count);
      }
    }
    auto now = std::chrono::steady_clock::now();
    accumulated =
        paused ? 0
               : std::min(
                     8. * settings.dt,
                     accumulated +
                         std::chrono::duration<double>(now - previous).count());
    previous = now;
    int stepCount =
        !timed && !smoke ? int(accumulated / settings.dt) : stepsPerFrame;
    if (!timed && !smoke) {
      if (settings.packed() && !fill)
        stepCount = std::min(stepCount, stepsPerFrame);
      accumulated -= stepCount * settings.dt;
    }
    if (fill && tankOptions.steps)
      stepCount = std::min(stepCount, tankOptions.steps - steps);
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
    if (stepCount > 0 && (!fill || !steps ||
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
    if (!fill || !tankOptions.steps || steps >= tankOptions.steps) {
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
    if (fill && !tankOptions.steps && timings.size() >= 600) {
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
    if (tankOptions.steps && fill)
      std::cout << steps << " steps, one rendered frame in " << elapsed
                << " s\n";
    else
      std::cout << steps << " steps, " << timings.size() << " frames, "
                << timings.size() / elapsed << " fps, p95 "
                << timings[timings.size() * 95 / 100] << " ms, "
                << steps * settings.dt / elapsed << "x real time\n";
  }
  if (!window) {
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
          (!gateCycle && ((gate == 0 && (crossed || exited)) ||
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
            ((mode == "--settle" || record || tankOptions.steps >= 6000) &&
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
double number(std::string_view input) {
  double value;
  auto end = input.data() + input.size();
  auto parsed = std::from_chars(input.data(), end, value);
  if (parsed.ec != std::errc{} || parsed.ptr != end || !std::isfinite(value))
    throw std::invalid_argument("Invalid number: " + std::string(input));
  return value;
}
int main(int argc, char **argv) try {
  int samples = 0;
  Scene scene = Scene::Tank;
  float gate = 0;
  std::string_view mode;
  for (int i = 1; i < argc; i++) {
    const std::string_view arg = argv[i];
    if (arg == "--help") {
      std::cout
          << "fluid [--tank | --fill | --dam] [--gate 0..100]\n"
             "  F1 --tank, F3 --dam.\n"
             "  G --fill  Glass tank with an overhead inlet and overflow pipe. "
             "--fill-video emits 50 s of 60 fps BGRA. --courant C caps "
             "particle travel per substep in cells (default 1). --steps N "
             "advances N steps and renders one frame.\n"
             "  F5 --waterfall, F6 --turbine, F7 --blast, F8 --drop, F9 "
             "--pipes, F10 --cage. R restarts.\n"
             "  Default particles per cell: tank 100, dam 120.\n"
             "  --light 8, --dense 80, --fine 160, --high 800, --ultra 8000.\n"
             "  High and ultra prioritize density over frame rate.\n"
             "  --sample renders three frames offscreen. --benchmark renders "
             "thirty.\n"
             "  --gpu-profile renders thirty, or 3,000 with --fill, and prints "
             "GPU time per pass.\n";
      return 0;
    }
    if (arg == "--steps") {
      if (++i >= argc)
        throw std::runtime_error("Missing simulation option");
      double v = number(argv[i]);
      if (!(v >= 1 && v == std::floor(v) && v <= 10000000))
        throw std::runtime_error("Invalid steps");
      tankOptions.steps = int(v);
    } else if (arg == "--courant") {
      if (++i >= argc)
        throw std::runtime_error("Missing Courant number");
      tankOptions.courant = number(argv[i]);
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
  if (scene == Scene::Fill && tankOptions.steps) {
    if (mode == "--fill-video")
      throw std::runtime_error("Use --fill-video without --steps");
    mode = "--sample";
  }
  if (mode == "--fill-video" && scene != Scene::Fill)
    throw std::runtime_error("Use --fill-video with --fill");
  if (mode == "--fill-video") {
    std::cout.rdbuf(std::cerr.rdbuf());
    run(nullptr, mode, samples, scene, gate);
    return std::fflush(stdout) == 0 ? 0 : 1;
  }
  if (mode == "--gate-cycle")
    scene = Scene::Dam;
  if (mode == "--sample" || mode == "--gate-cycle" || mode == "--benchmark" ||
      mode == "--breakdown" || mode == "--gpu-profile" || mode == "--oil" ||
      mode == "--settle") {
    run(nullptr, mode, samples, scene, gate);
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
    Scene selected = run(window, mode, samples, scene, gate);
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
