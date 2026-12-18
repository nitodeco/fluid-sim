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
| G | `--fill` | [Fill an empty glass tank](docs/glass-tank.md) until the water drains through the high pipe. |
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

The flagship scene fills an empty glass tank from a 155.52 L/s waterfall until the level reaches a pipe 0.918 m above the floor and the tank drains. Air entrained by the plunging sheet rises as individually rendered bubbles. Run it with `./build/release/fluid --fill`; [docs/glass-tank.md](docs/glass-tank.md) describes the solver, bubbles, rendering and its checks.

## Tests

The tests render offscreen and need a Vulkan device, so they run locally rather than in CI.

```sh
ctest --test-dir build/release --output-on-failure
```

[docs/testing.md](docs/testing.md) lists what the tests cover and the diagnostic and profiling modes.

## Documentation

- [Glass tank](docs/glass-tank.md): solver, bubbles, rendering and validation for `--fill`.
- [How it works](docs/how-it-works.md): source layout, resolution presets and modeling limits.
- [Tests and profiling](docs/testing.md): regression suite, diagnostics and performance measurement.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md).

## License

[MIT](LICENSE). External dependencies retain their own licenses.
