# Fluid Sim

An interactive C++23 fluid simulator that runs physics and rendering in Vulkan compute shaders. Drive a turbine with a water jet, release a dam, drop a cage into a tank, or explore a coastal bay.

![Four simulation frames showing the turbine, coastal bay, tank release and split pipe with its front wall cut away](docs/scenes.jpg)

## Build on macOS

Tested on Apple Silicon with Apple Clang 21 and MoltenVK. Use a recent Xcode Command Line Tools installation and [Homebrew](https://brew.sh/).

```sh
git clone https://github.com/nitodeco/fluid-sim.git
cd fluid-sim
brew install cmake ninja glfw vulkan-headers vulkan-loader molten-vk \
  shaderc spirv-tools vulkan-validationlayers
cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/release
./build/release/fluid --turbine
```

Press **Space** to pause, **R** to restart, and **Esc** to quit. Run `./build/release/fluid` without arguments to start in the tank.

The build requires CMake 3.24+, a C++23 compiler and standard library with `std::format`, GLFW 3.4+, Vulkan headers including Vulkan-Hpp, a Vulkan loader, `glslc` and `spirv-val`. CMake compiles and validates the shaders. The executable loads them from the configured build directory, so rebuild after moving the checkout.

Runtime requires a Vulkan 1.2 driver with compute subgroup arithmetic, ballot and shuffle support. MoltenVK provides Vulkan over Metal on macOS. Other platforms are unverified. Even offscreen tests need a Vulkan device.

## Scenes

Switch scenes with the function keys or pass one scene flag at launch. On some Mac keyboards, hold **Fn** while pressing a function key.

| Key | Flag | What to try |
| --- | --- | --- |
| F1 | `--tank` | Watch a column collapse, rebound and settle. Switch to silicone oil and restart. |
| F2 | `--river` | Follow the continuous flow through the valley. Outgoing particles recycle at the inlet. |
| F3 | `--dam` | Start with `--dam --gate 25` for a quarter-open gate. |
| F4 | `--bay` | Pan along the shoreline as waves flood and expose sand. |
| F5 | `--waterfall` | Inspect airborne droplets above the impact pool. |
| F6 | `--turbine` | Watch water pressure and blade impacts turn the rotor from rest. |
| F7 | `--blast` | Replay a submerged expansion impulse and the resulting plume. |
| F8 | `--drop` | Drop a spoked wheel and watch it resurface. |
| F9 | `--pipes` | Trace flow through a fork, a junction and an open chute. The cutaway is visual only. |
| F10 | `--cage` | Watch water pass through an open frame as it sinks. |

| Control | Action |
| --- | --- |
| Arrow keys | Orbit and change elevation |
| `=` / `-` | Zoom in / out |
| Hold left / right mouse button | Apply opposite forces at the pointer |
| `1` / `2` | Water / silicone oil in 3D scenes |
| `[` / `]` | Lower / raise the dam gate |
| `C` / `O` | Close / open the dam gate |
| `I`, `J`, `K`, `L` | Pan in the bay |

## Choosing a resolution

Start with the scene default. For the 3D scenes, the presets set the initial particle budget per occupied cell. The pressure grid stays fixed at **8 cm per cell**. More particles improve surface sampling while pressure and small obstacles remain limited by the grid.

| Preset | 3D particles per cell | Bay cell width | Bay extent |
| --- | ---: | ---: | ---: |
| `--light` | 8 | 50 cm | 768 × 512 m |
| `--dense` | 80 | 50 cm | 768 × 512 m |
| `--fine` | 160 | 33⅓ cm | 768 × 512 m |
| `--high` | 800 | 25 cm | 768 × 512 m |
| `--ultra` | 8,000 | 25 cm | 1,280 × 512 m |

The bay defaults to `--fine`. The 3D defaults range from 48 to 160 particles per cell. Some 3D preset and scene combinations exceed GPU storage or dispatch limits. If the program reports a density error, choose a smaller preset.

## Tests and profiling

Run the regression suite from the repository root. CTest requests the Khronos validation layer and synchronization validation.

```sh
ctest --test-dir build/release --output-on-failure
```

The tests cover pressure residuals, settling, ceiling release, gate leakage, sustained pipe flow, moving solids, spray, and bay volume conservation. They check numerical behavior and rendered output. They do not establish agreement with measured physical experiments.

Run diagnostics from the build directory to keep the generated PPM images there. Offscreen runs overwrite earlier images with the same name.

```sh
cd build/release
./fluid --waterfall --sample
./fluid --tank --benchmark
./fluid --turbine --gpu-profile
./fluid --dam --gate-cycle
./fluid --bay --ultra --bay-endurance
./fluid --river --realtime
```

- `--sample` renders three frames offscreen. `--benchmark` renders 30 and `--settle` renders 300.
- `--gpu-profile` reports GPU time per pass. `--breakdown` measures groups of passes with extra synchronization.
- `--gate-cycle` exercises the dam. `--bay-rest` checks still water and `--bay-endurance` runs one simulated minute.
- `--oil` runs an offscreen oil check. For interactive oil, press **2** in a 3D scene.
- `--smoke` briefly opens a window. `--profile` runs a fixed-step windowed benchmark. `--realtime` replays ten simulated seconds with camera motion and input.

Use one diagnostic mode at a time. Compare **p95 frame time** and **simulated time per wall-clock second** alongside FPS. At 30 fps the frame budget is 33.3 ms. A replay below 1× falls behind real time. Performance varies with scene, resolution, device and competing GPU work.

## How it works

- [The host](src/main.cpp) creates the Vulkan device, allocates buffers, schedules passes and runs the checks.
- [The 3D solver](shaders/simulation.comp) advances particles at 120 Hz, transfers momentum to a grid and blends PIC and FLIP velocity updates. [Pressure projection](shaders/pressure.comp) uses red-black successive over-relaxation with blocked faces.
- [Geometry](shaders/geometry.glsl) defines the solids used by the collision and rendering passes. [Mechanics](shaders/mechanics.glsl) updates bodies and secondary droplets.
- [Surface reconstruction](shaders/surface.comp) filters particle depths and shades the surface with [reflection and refraction](shaders/optics.glsl), foam and [caustics](shaders/caustics.glsl).
- [The bay solver](shaders/bay.comp) evolves depth and horizontal momentum on a shallow-water grid. [Coastal rendering](shaders/coast.glsl) adds fine surface detail.

### Modeling limits

The 3D solver treats liquid as incompressible. It has no thermodynamic gas phase, boiling, condensation or shock propagation. The blast is a prescribed impulse. Secondary droplets do not feed mass or momentum back into the bulk fluid. The rotor has one rotational degree of freedom and falling bodies move vertically. The bay cannot resolve overturning waves or vertical currents.

## Contributing

For a physics change, include a reproducible scene command and a numerical check. For a rendering change, include a before-and-after capture from the same view. For performance claims, report the GPU, build type, preset, frame times and simulation speed. Run CTest and check formatting before opening a pull request.

```sh
clang-format --dry-run --Werror src/main.cpp shaders/*.comp shaders/*.glsl
git diff --check
```

## License

[MIT](LICENSE). External dependencies retain their own licenses.
