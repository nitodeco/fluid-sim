# Fluid Sim

An interactive C++23 fluid simulator for macOS that uses Vulkan compute shaders for water physics and rendering. Fill a glass tank from a waterfall until it drains through a pipe, drive a turbine with a water jet, release a dam or drop a cage into a tank.

![A waterfall plunges into a glass tank, entraining a bubble plume, while water drains through a pipe on the far side](docs/glass-tank.gif)

The project targets macOS on Apple Silicon. It is a simulation and rendering experiment, not a library or an engineering tool. Other platforms and GPUs are untested.

## Build on macOS

Tested on Apple Silicon with Apple Clang 21 and MoltenVK. Use a recent Xcode Command Line Tools installation and [Homebrew](https://brew.sh/).

```sh
git clone https://github.com/nitodeco/fluid-sim.git
cd fluid-sim
brew install cmake ninja glfw vulkan-headers vulkan-loader molten-vk \
  shaderc spirv-tools vulkan-validationlayers
cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/release
./build/release/fluid --fill
```

Press **Space** to pause, **R** to restart, and **Esc** to quit. Run `./build/release/fluid` without arguments to start in the collapsing tank.

The build requires CMake 3.24+, a C++23 compiler and standard library with `std::format`, GLFW 3.4+, Vulkan headers including Vulkan-Hpp, a Vulkan loader, `glslc` and `spirv-val`. CMake compiles and validates the shaders. The executable loads them from the configured build directory, so rebuild after moving the checkout.

Runtime requires a Vulkan 1.2 driver with compute subgroup arithmetic, ballot and shuffle support. MoltenVK provides Vulkan over Metal on macOS. Other platforms are unverified. Offscreen rendering tests also need a Vulkan device.

## Scenes

![Four simulation frames: the turbine, the split pipe with its front wall cut away, the waterfall and the dam with a partly open gate](docs/scenes.jpg)

Switch scenes with the function keys or pass one scene flag at launch. On some Mac keyboards, hold **Fn** while pressing a function key.

| Key | Flag | What to try |
| --- | --- | --- |
| F1 | `--tank` | Watch a column collapse, rebound and settle. Switch to silicone oil and restart. |
| G | `--fill` | [Fill an empty glass tank](#glass-tank) until the water drains through the high pipe. |
| F3 | `--dam` | Start with `--dam --gate 25` for a quarter-open gate. |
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

## Glass tank

Run `./build/release/fluid --fill`. Press **R** to empty the tank, **Space** to pause or the arrow keys to orbit. The inlet releases a 0.18 × 0.96 m sheet at 0.90 m/s, giving 155.52 L/s. The pipe starts 0.918 m above the floor. Water must reach it before it can drain. Beyond the pipe lip the jet falls under gravity until it reaches the floor grate.

The solver uses 6 cm grid cells and 64 particles per full cell. Use `--light` for 24, `--dense` for 80 or `--fine` for 160. The particle count at startup describes allocated capacity. Emitted particles enter the water balance and vacated slots can be reused.

Each 1/60 s frame runs at least two physics substeps. More substeps are added when the fastest particle of the previous frame would cross more than one cell per substep. Use `--courant C` to change that limit. The nozzle's particle release scales with the substep length, so the inflow stays at 155.52 L/s.

Velocities move between particles and the grid with staggered APIC (Jiang et al. 2015) blended with FLIP. The APIC share relaxes particle velocities toward the grid with a 0.25 s time constant, so numerical damping does not depend on the step length. A ghost-fluid free surface (Enright et al. 2003) places zero pressure at the sub-cell interface estimated from particle fill. Particle density drift relaxes toward rest density within about 0.05 s.

Impacts can emit secondary tracers 50 µm to 1.8 mm across. Their launch depends on kinetic energy loss and surface tension. Gravity and drag in still air control flight. The breakup distribution is approximate. These tracers represent spray for rendering and have no separate mass or feedback into the liquid. The grid cannot resolve individual millimetre-scale interfaces.

Air enters where the sheet crosses the pool surface faster than 0.9 m/s, the onset speed measured for planar plunging jets. Each crossing releases air in proportion to the excess impact speed. That coefficient is an estimate from published planar-jet air-water ratios, not a fit to this tank. Each bubble parcel holds 0.125 mL of air in bubbles of one size, drawn from a log-normal distribution with a 2 mm median by count. Parcels move with the liquid plus their terminal rise speed, from Schiller-Naumann drag or Mendelson's correlation, whichever is lower. Their buoyancy passes to the liquid, which feels gravity reduced by the local void fraction. At the surface they float for an exponentially distributed time averaging 0.8 s before bursting.

Surface particles render as anisotropic ellipsoids (Yu & Turk 2013) shaped by the position covariance of their 3 × 3 × 3 cell neighbourhood. Light refracted into the water follows up to two internal reflections, including total internal reflection at the surface and the glass. Bubbles are drawn individually. Each parcel places its bubbles inside the volume its air fills at the local void fraction. Each bubble reflects light from the rim zone beyond the critical angle for total internal reflection and is transparent at its centre. Light scattered many times inside dense clouds fills the water between bubbles. Bubbles are lit by the key light, shadowed by the water and the bubbles above it. Surfaced parcels float as rafts of individual bubbles.

```sh
./build/release/fluid --fill --settle
./build/release/fluid --fill --steps 240
./build/release/fluid --fill --fill-video | ffmpeg -f rawvideo -pixel_format bgra -video_size 1280x800 -framerate 60 -i - -c:v libx264 -pix_fmt yuv420p glass-tank.mp4
```

`--settle` renders all 50 seconds, reports the last ten seconds separately and checks particle balance, leakage and storage drift. Runs that end between 0.5 and 2.1 s also check the falling sheet against the analytic free-fall speed and print its thickness against continuity. Full 50 s runs report steady discharge and fit the hydrostatic pressure gradient over the last two seconds. `--steps` renders only the final frame to `fill.ppm`. Video export writes 3,000 frames at a fixed simulation cadence. Use the benchmark from `--settle` to measure rendering speed.

## Choosing a resolution

Start with the scene default. The presets set the initial particle budget per occupied cell. The pressure grid stays fixed at **8 cm per cell**, or **6 cm** in the glass tank. More particles improve surface sampling while pressure and small obstacles remain limited by the grid. The glass tank accepts `--light`, `--dense` and `--fine` only, with its own budgets listed under [Glass tank](#glass-tank).

| Preset | Particles per cell |
| --- | ---: |
| `--light` | 8 |
| `--dense` | 80 |
| `--fine` | 160 |
| `--high` | 800 |
| `--ultra` | 8,000 |

The scene defaults range from 48 to 120 particles per cell. Some 3D preset and scene combinations exceed GPU storage or dispatch limits. If the program reports a density error, choose a smaller preset.

## Tests and profiling

Run the regression suite from the repository root. The tests render offscreen and need a Vulkan device, so they run locally rather than in CI. CTest requests the Khronos validation layer and synchronization validation.

```sh
ctest --test-dir build/release --output-on-failure
```

The tests cover pressure residuals, settling, ceiling release, gate leakage, sustained pipe flow, moving solids and spray. They check numerical behavior and rendered output. They do not establish agreement with measured physical experiments.

Run diagnostics from the build directory to keep the generated PPM images there. Offscreen runs overwrite earlier images with the same name.

```sh
cd build/release
./fluid --waterfall --sample
./fluid --tank --benchmark
./fluid --turbine --gpu-profile
./fluid --dam --gate-cycle
```

- `--sample` renders three frames offscreen. `--benchmark` renders 30 and `--settle` renders 300.
- `--gpu-profile` reports GPU time per pass. `--breakdown` measures groups of passes with extra synchronization.
- `--gate-cycle` exercises the dam.
- `--oil` runs an offscreen oil check. For interactive oil, press **2** in a 3D scene.
- In the glass tank, set `FLUID_FALL_PROFILE=1` to print the falling sheet's speed in each cell row against the free-fall speed, and `FLUID_BUBBLE_PROFILE=1` to print submerged bubble air and mean age in horizontal and vertical bands.
- `--smoke` briefly opens a window. `--profile` runs a fixed-step windowed benchmark. `--realtime` replays ten simulated seconds with camera motion and input.

Use one diagnostic mode at a time. Compare **p95 frame time** and **simulated time per wall-clock second** alongside FPS. At 30 fps the frame budget is 33.3 ms. A replay below 1× falls behind real time. Performance varies with scene, resolution, device and competing GPU work.

## How it works

- [The host](src/main.cpp) creates the Vulkan device, allocates buffers, schedules passes and runs the checks.
- [The 3D solver](shaders/simulation.comp) advances particles at 120 Hz, or in flow-adaptive substeps in the glass tank, transfers momentum to a grid and blends PIC and FLIP velocity updates. [Pressure projection](shaders/pressure.comp) uses red-black successive over-relaxation with blocked faces.
- [Geometry](shaders/geometry.glsl) defines the solids used by the collision and rendering passes. [Mechanics](shaders/mechanics.glsl) updates bodies and secondary droplets.
- [Surface reconstruction](shaders/surface.comp) filters particle depths and shades the surface with [reflection and refraction](shaders/optics.glsl), foam and [caustics](shaders/caustics.glsl).

### Modeling limits

The 3D solver treats liquid as incompressible. It has no thermodynamic gas phase, boiling, condensation or shock propagation. The blast is a prescribed impulse. Secondary droplets do not feed mass or momentum back into the bulk fluid. The rotor has one rotational degree of freedom and falling bodies move vertically.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md).

## License

[MIT](LICENSE). External dependencies retain their own licenses.
