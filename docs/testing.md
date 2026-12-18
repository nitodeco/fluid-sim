# Tests and profiling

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
