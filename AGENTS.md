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

- **Scene numbers.** `enum class Scene` in `src/main.cpp` and the shaders share numeric values. The named constants live in `shaders/geometry.glsl` and `shaders/valley.glsl`, but `shaders/common.glsl`, `shaders/simulation.comp` and `shaders/caustics.glsl` also compare raw numbers, and checks such as `scene >= falls` rely on the order. Reordering the enum silently swaps scenes; `grep -n "scene" shaders/*` before changing it.
- **Push constants.** `Settings` in `src/main.cpp` mirrors `shaders/settings.glsl` field for field and must stay within 128 bytes.
- **Glass tank code paths.** Shader code for `--fill` sits behind `#ifdef FILL_TANK` and is compiled into separate `-fill` pipelines. Other scenes do not exercise it, so test with `--fill`.
- **Buffer bindings.** Binding `i` is the `i`-th buffer allocated in `src/main.cpp`. Shaders declare bindings in several files (`common.glsl`, `valley.glsl`, `optics.glsl`, `caustics.glsl` and the `.comp` files), so search for `binding =` before adding or reordering a buffer. Sorting swaps the pairs listed in `sortedPairs` (0 and 11, 12 and 14, 16 and 17) between the two descriptor sets.

## Verifying a change

- Offscreen runs write PPM images into the working directory. Run them from `build/release`.
- `./fluid --fill --light --steps 6000` runs the glass tank for 50 simulated seconds and checks that discharge starts no earlier than physically possible, the hydrostatic pressure gradient, the bubble ledger and the water balance. The free-fall check only runs for runs that end between 0.5 and 2.1 s, such as `--steps 240`; sheet thickness is printed, not checked. It exits non-zero when a check fails.
- `--gpu-profile` prints GPU time per pass. Timings are only meaningful on an otherwise idle GPU.
