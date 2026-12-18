# Contributing

This guide is for people and AI agents changing Fluid Sim. Build instructions are in the [README](README.md#build-on-macos).

## Requirements

- macOS on Apple Silicon with the Homebrew packages listed in the README.
- A Vulkan device through MoltenVK. The tests render offscreen, so they need a GPU and run locally rather than in CI.
- clang-format 23. Install it with `pipx install clang-format==23.1.5` or `brew install clang-format`. The style is set in [.clang-format](.clang-format). If `clang-format` resolves to a version manager shim that fails, call the installed binary by its full path.

## Before opening a pull request

Run these from the repository root. All must pass.

```sh
cmake --build build/release
ctest --test-dir build/release --output-on-failure
clang-format --dry-run --Werror src/*.cpp shaders/*.comp shaders/*.glsl
git diff --check
```

CI builds the project on Linux with GCC (Debian trixie), so it also catches code that only Apple Clang accepts. It validates every shader with `spirv-val`, checks formatting and runs `fluid --help`. It cannot run the GPU tests, so include your local CTest result in the pull request.

## What to include

- **Physics change:** a reproducible scene command and a numerical check, such as a balance, a residual or a comparison with an analytic value.
- **Rendering change:** a before-and-after capture from the same view.
- **Performance claim:** the GPU, build type, preset, frame times and simulation speed. Other GPU work on the machine skews timings, so measure on an idle GPU.

## Code conventions

- The host program is [src/main.cpp](src/main.cpp). Shaders live in [shaders/](shaders) and are compiled and validated by the build.
- The `Scene` enum in `main.cpp` and the scene constants in [shaders/geometry.glsl](shaders/geometry.glsl) and [shaders/valley.glsl](shaders/valley.glsl) must stay in step. The shaders compare scene numbers directly.
- Push constants are mirrored by `Settings` in `main.cpp` and [shaders/settings.glsl](shaders/settings.glsl). Change both together and keep the struct within 128 bytes.
- Comment only what the code cannot say itself, such as the physical model behind a constant and its source.
