# Agent guide

Read [README.md](README.md) for what the project does and how to build it, and [CONTRIBUTING.md](CONTRIBUTING.md) for the checks every change must pass. This file only adds what an agent needs to work safely.

## Quality gate

```sh
cmake --build build/release
ctest --test-dir build/release --output-on-failure
clang-format --dry-run --Werror src/*.cpp shaders/*.comp shaders/*.glsl
git diff --check
```

The build compiles every shader with `glslc` and validates it with `spirv-val`, so shader errors surface as build failures. Run the binary with `DYLD_FALLBACK_LIBRARY_PATH=$(brew --prefix)/lib` outside CTest.

## Things that are easy to break

- **Scene numbers.** `enum class Scene` in `src/main.cpp` and the constants in `shaders/geometry.glsl` and `shaders/valley.glsl` share numeric values. Reordering one without the other silently swaps scenes.
- **Push constants.** `Settings` in `src/main.cpp` mirrors `shaders/settings.glsl` field for field and must stay within 128 bytes.
- **Glass tank code paths.** Shader code for `--fill` sits behind `#ifdef FILL_TANK` and is compiled into separate `-fill` pipelines. Other scenes do not exercise it, so test with `--fill`.
- **Buffer bindings.** Binding numbers in `shaders/common.glsl` match the order of the buffers allocated in `src/main.cpp`.

## Verifying a change

- Offscreen runs write PPM images into the working directory. Run them from `build/release`.
- `./fluid --fill --light --steps 6000` runs the glass tank for 50 simulated seconds and checks free fall, sheet thickness, discharge, hydrostatic pressure, the bubble ledger and the water balance. It exits non-zero when a check fails.
- `--gpu-profile` prints GPU time per pass. Timings are only meaningful on an otherwise idle GPU.
