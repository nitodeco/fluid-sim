# Fluid Sim

An interactive C++23 fluid simulator that uses Vulkan compute shaders for water physics and rendering. CPU models cover long-term river evolution and liquid nitrogen transfer. Drive a turbine with a water jet, release a dam, drop a cage into a tank, or explore a coastal bay.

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

Runtime requires a Vulkan 1.2 driver with compute subgroup arithmetic, ballot and shuffle support. MoltenVK provides Vulkan over Metal on macOS. Other platforms are unverified. Offscreen rendering tests also need a Vulkan device. The transfer CLI can be built separately.

## Scenes

Switch scenes with the function keys or pass one scene flag at launch. On some Mac keyboards, hold **Fn** while pressing a function key.

| Key | Flag | What to try |
| --- | --- | --- |
| F1 | `--tank` | Watch a column collapse, rebound and settle. Switch to silicone oil and restart. |
| G | `--fill` | [Fill an empty glass tank](#glass-tank) until the water drains through the high pipe. |
| F2 | `--river` | Follow the continuous flow through the valley. Outgoing particles recycle at the inlet. |
| F3 | `--dam` | Start with `--dam --gate 25` for a quarter-open gate. |
| F4 | `--bay` | Pan along the shoreline as waves flood and expose sand. |
| F5 | `--waterfall` | Inspect airborne droplets above the impact pool. |
| F6 | `--turbine` | Watch water pressure and blade impacts turn the rotor from rest. |
| F7 | `--blast` | Replay a submerged expansion impulse and the resulting plume. |
| F8 | `--drop` | Drop a spoked wheel and watch it resurface. |
| F9 | `--pipes` | Trace flow through a fork, a junction and an open chute. The cutaway is visual only. |
| F10 | `--cage` | Watch water pass through an open frame as it sinks. |
| F11 | `--refuel` | [Monitor a liquid nitrogen transfer](#liquid-nitrogen-transfer) or load a schedule with `--case FILE`. |
| F12 | `--creek` | Inspect shallow flow and sediment in a 16 × 64 m channel with a fixed rocky backdrop. |
| | `--pontar` | [Explore a tidal river and fortified port](#pontar-estuary). |
| M | `--meander` | [Explore the floodplain and delta](#river-evolution) over thousands of years. |

| Control | Action |
| --- | --- |
| Arrow keys | Orbit and change elevation |
| `=` / `-` | Zoom in / out |
| Hold left / right mouse button | Apply opposite forces at the pointer |
| `1` / `2` | Water / silicone oil in 3D scenes |
| `[` / `]` | Lower / raise the dam gate |
| `C` / `O` | Close / open the dam gate |
| `I`, `J`, `K`, `L` | Pan in the bay |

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

`--settle` renders all 50 seconds, reports the last ten seconds separately and checks particle balance, leakage and storage drift. Runs of at least 2 s also compare the falling sheet with the analytic free-fall speed and print its thickness against continuity. Full 50 s runs report steady discharge and fit the hydrostatic pressure gradient over the last two seconds. `--steps` renders only the final frame to `fill.ppm`. Video export writes 3,000 frames at a fixed simulation cadence. Use the benchmark from `--settle` to measure rendering speed.

## Pontar estuary

Run `./build/release/fluid --pontar` for an original interpretation of the Pontar between Velen and Novigrad. The 5.12 × 3.2 km terrain is generated locally. It contains no game assets. Use **1–8** to change viewpoints, **I J K L** to pan and **V** to inspect speed. View 2 covers the estuary.

```sh
./build/release/fluid --pontar --inlet 320 --storm 36 --current 0.4 --tide 0.8
./build/release/fluid --pontar --view 2 --steps 600 --export-state pontar.bin
```

The GPU solves depth-averaged shallow water on 2 m cells at 60 steps per simulated second. The eastern inlet supplies 240 m³/s by default (range 0–1200). The open sea accepts a signed southward current in m/s and a 12.4206-hour tide with amplitude in metres. Storm intensity is net inland rainfall in mm/h. All three default to zero. Change `--seed` to vary the landscape.

The starting water level slopes inland. The initial velocity estimate distributes discharge by depth and tapers toward the sea. Allow the flow to adjust before interpreting results. The channels, quays and buildings are fixed terrain. Use `--meander` for evolving banks and sediment transport. Ripples, foam and the coastal water colour transition are shading effects.

`--steps` renders the final state to `pontar.ppm` and checks stability and water balance. The optional binary export contains 1600 rows from north to south, each with 2560 cells from west to east. Each cell stores four native float32 values in order, bed elevation (m), depth (m), east velocity (m/s) and south velocity (m/s). For a 20-second flyover, pipe `--pontar --tour` to an encoder as 1280 × 800 BGRA at 30 fps.

## River evolution

Run `./build/release/fluid --meander` to start on a gently sloping, rough floodplain. Use `--years 3000` to advance before opening the view. Pan with **I J K L**, zoom with **+ / −**, change sediment supply with **[ / ]** and hold **E** for cumulative erosion (orange) and deposition (teal). **W** freezes bed evolution and moves passive tracers at the estimated reference flow speed. The sand texture affects color only.

The CPU solver uses 50 m cells across a 19.2 km wide domain with 50 km of floodplain and 24 km of receiving sea. Each step represents a quarter year. These commands produce a time series, a final survey and a control with bank motion disabled.

```sh
./build/release/basin --seed 17 --years 3000 --map survey.csv > history.csv
./build/release/basin --seed 17 --years 3000 --fixed-banks > control.csv
python3 tools/basin_sensitivity.py build/release --years 100
```

The sensitivity check repeats the same forcing with a half-year step, an eighth-year step, 25 m terrain cells and 256 sediment parcels, changing one setting per run. It keeps the channel centerline sampling near 100 m. Changing the grid or timestep also changes the sampled parcel paths. Repeat with other seeds before drawing conclusions.

For seed 17 at year 100, the cumulative mean bank motion was 50.33 m at half-year steps, 38.84 m at quarter-year steps and 38.82 m at eighth-year steps. At quarter-year steps, refining the terrain from 50 m to 25 m changed bank motion to 36.57 m and new land from 4.695 to 4.602 km². These short runs test numerical sensitivity. They do not establish convergence over millennia.

### Rain, tides and coastal flow

All forcing defaults to zero. This example uses a synthetic climate and saves the evolved bed for repeatable flood experiments.

```sh
./build/release/basin --years 3000 --rain 950 --current 0.45 --tide 0.8 --map survey.csv > history.csv
inlet=$(tail -n 1 history.csv | cut -d, -f14)
./build/release/fluid --meander --survey survey.csv --inlet "$inlet" --storm 36 --current 0.45 --tide 0.8
./build/release/flood_compare survey.csv 600 36 "$inlet" 0.45 0.8 > impact.csv
```

- **Annual rainfall** (`--rain`, mm/year) adds seasonal runoff from a separate 1,000 km² catchment. A fixed 35% becomes runoff. A sinusoidal seasonal factor with amplitude 0.7 distributes the annual total across quarters. Discharge includes this volume during the active 9% of each period.
- **Alongshore current** (`--current`, signed m/s toward increasing east coordinate) deflects submerged sediment paths. Above the entrainment threshold it also moves previously deposited sand. Signed coastal transport sums transfers across all cell faces, so a grain crossing multiple faces counts repeatedly. Export counts only loss across the domain boundary.
- **Tide** (`--tide`, amplitude in metres) samples a sinusoidal range across sediment paths and eight phases for coastal bedload. Storm mode instead applies a 12.4206-hour sinusoid at open marine boundaries.
- **Storm** (`--storm`, net mm/h after losses) applies uniform rain directly to the inland grid. Press **F** during morphology to start an independent flood on the current bed with zero local rain. Press **F** again to discard that event and resume bed evolution. A loaded survey supports events only. Hold **V** to see speed from dark blue at rest through teal at 1.5 m/s to gold at 3 m/s or more.

Storm mode solves two-dimensional shallow-water flow using [hydrostatic reconstruction](https://perso.math.u-pem.fr/bouchut.francois/publications/hydroproj.pdf), local Lax–Friedrichs fluxes, adaptive timesteps and semi-implicit Manning drag. It starts with inland water at rest, the sea at mean level and a prescribed marine current. A source at the upstream boundary adds water without prescribed momentum. The first minutes include adjustment to these initial conditions. The bed stays fixed throughout the event.

`flood_compare` runs the same initial survey and marine boundaries twice, with and without local rain. Arguments are survey, seconds, rain rate, inlet discharge, current and tide amplitude. The CSV measures the depth difference at each cell before reporting its maximum and the area exceeding a 10 mm increase. For a velocity survey, use `basin --years 100 --event 600 --storm 36 --map flood.csv`. To record speed, add `--flood-video` to the viewer command and pipe the 600 raw 1280×800 BGRA frames to a video encoder at 30 fps. Each frame advances one simulated second.

### Interpreting the river model

- A least-cost path across the seeded terrain initializes one channel. The inlet and mouth stay fixed. A [curvature model with upstream memory](https://agupubs.onlinelibrary.wiley.com/doi/abs/10.1029/WR020i011p01659) moves the banks and nearby bends can cut through. The migration rate and resistance are empirical. The model assumes a 250 m wide trapezoid and a reach-average Manning flow of 1,150 m³/s at roughness 0.031. The reported normal depth describes this reference section.
- The model applies a Meyer-Peter–Müller bedload estimate for 1.8 mm sand during 9% of each year. Supply defaults to 47,000 m³ of solids per year. Bulk volumes include 38% pore space. Incoming sediment above transport capacity waits upstream. Channel incision, bank fill, offshore deposits, upstream storage and export enter the balance.
- The delta uses 64 stochastic paths per step with directional persistence and estimated water-surface gradients. Paths share the available mobile bed and transport capacity. Deposition space is bounded using a flood head of one reference depth above sea level, reduced along each path by estimated friction. Paths cross cell faces at continuous angles but always progress seaward. Waves and coupled backwater are omitted. Delta growth cannot shift the upstream mouth.
- Sinuosity is centerline length divided by endpoint distance. New land counts initially submerged cells raised above mean sea level, including cells flooded during discharge. The front includes offshore bars. The connected front follows only newly exposed cells sharing edges back to the original coastline. The survey uses incision below initial terrain as an inland depth estimate and normal flow or marine inundation offshore. Its activity index is a cross-channel weight inland and a smoothed parcel visitation fraction offshore.
- The GPU tracers sample reference flow within the channel. Increasing their count changes visualization only. The long-term model omits transient inundation. Both river models omit three-dimensional turbulence. Its results support numerical experiments. Predicting a particular river would require measurements, calibration and independent validation.

## Liquid nitrogen transfer

Use this module to audit a ground test, replay measured inflow or explore a pressure-driven fill after line chilldown and vent closure. **The forward model missed all four high-fill endpoints in the published comparison below.** Use it to investigate modeling assumptions. It has no demonstrated predictive accuracy for hardware sizing, operating limits, orbital transfer or other propellants.

![Vulkan transfer monitor showing a schematic receiver, pressure and fill history](docs/refuel.jpg)

Run `./build/release/fluid --case examples/stall.case`. The warm wall raises receiver pressure until flow stalls. At 140 simulated seconds a scripted pressure change restarts flow. Hold **[ / ]** for valve opening, **Up / Down** for supply pressure and **− / =** for playback speed. **Space** pauses and **R** resets. The next scheduled command replaces any manual pressure and valve settings. Supply shows remaining mass as a fraction of initial load. Receiver shows liquid volume fraction. Both tank outlines are schematic.

### Analyze a test without Vulkan

The full build includes `refuel`. For a CPU-only build and sample analysis, run these commands from the repository root.

```sh
cmake -S . -B build/cpu -G Ninja -DFLUID_GPU=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build/cpu
ctest --test-dir build/cpu --output-on-failure
./build/cpu/refuel --audit 216 examples/measurements.csv
./build/cpu/refuel --inventory 216 155 5
./build/cpu/refuel --replay examples/receiver.case examples/load_cells.csv
./build/cpu/refuel --replay examples/receiver.case examples/replay.csv
./build/cpu/refuel examples/transfer.case 1 > build/transfer.csv
python3 tools/cryote.py build/cpu/refuel
```

All examples except [cryote2.csv](examples/cryote2.csv) are synthetic. Use the exact CSV headers shown in the examples, numeric fields, increasing times in seconds and **absolute kPa**.

- **Audit** takes tank volume in liters and [synchronized tank measurements](examples/measurements.csv). Use tared fluid masses in kg. The last row shows a 6.76 kg source loss and a 6.66 kg receiver gain. The 0.10 kg difference could include line inventory, venting, sensor error or timing offsets. Check sensor uncertainties before interpreting it. Pressure and mass also yield an equilibrium fill estimate. A physically inconsistent phase split stops the audit.
- **Inventory** takes liters, absolute kPa and liquid volume percent. It returns saturation temperature and both phase masses for pure nitrogen in equilibrium.
- **Replay** uses a [receiver case](examples/receiver.case) without commands. Set the initial state independently. Start at zero seconds. Supply inlet pressure and temperature at the receiver and set line heat to zero for measurements at that location. Each row sets conditions for the next interval. Use either [mass flow in kg/s](examples/replay.csv) or [receiver load cell readings in kg](examples/load_cells.csv). Only differences in load readings drive the model. This requires a closed vent, no other flows and nondecreasing measurements. Inspect and preprocess noisy or drifting readings before replay. Both examples transfer 4 kg. Replay bypasses the valve law and reports predicted minus measured receiver pressure without adjusting the state to match. Standard error shows the unweighted mean absolute error excluding time zero.
- **Forward run** uses [transfer.case](examples/transfer.case) and a CSV output interval in seconds. Use a multiple of the integration step to avoid splitting steps at output times. Stop reasons include target fill, receiver pressure limit, source depletion and duration. An equilibrium-domain exit returns code 2 with the last valid state. Input errors return 1. Check the exit code before using partial output.

### Model and evidence

Case files use unspaced `key=value` lines. Omitted values use [Config defaults](src/refuel.hpp). Repeat `command=time_s,supply_kpa,inlet_k,valve_pct` in chronological order. Between commands the finite donor maintains the specified inlet conditions. Effective flow area equals `area_mm2` (including discharge coefficient) times fractional opening. Mass flow equals this area in m² times the square root of twice liquid density times positive pressure difference in Pa. Reverse flow is blocked.

The CPU solver balances mass and internal energy in a rigid tank. It solves for a common saturation temperature and phase masses at fixed volume. Inflow adds enthalpy and `line_w` while flowing. The wall stores heat according to `capacity_j_k`, receives `heat_w` and exchanges heat through `conductance_w_k`. Positive net evaporation means vapor mass increased. Mass and energy residuals check numerical conservation only. The solver subdivides steps near large state changes and stop events. Reduce `step_s` and check convergence for each study.

The tables use [CoolProp nitrogen properties](https://coolprop.org/fluid_properties/fluids/Nitrogen.html) at 0.25 K spacing. The saturated receiver spans 65–125 K. The liquid inlet spans 65–123.5 K from saturation to 3000 kPa, with 17 pressure samples per temperature. Regenerate both tables with CoolProp 8.0.0 using `python3 tools/nitrogen.py > src/nitrogen.inc`. The script also writes `src/inlet.inc`.

[CRYOTE-2 Tables 2 and 3](https://ntrs.nasa.gov/citations/20230010153) supply nine ground-test rows. The comparison script requires Python 3.10+. Using the 216 L cold volume, reported starting pressure and summed phase masses reconstructs initial fill with 0.046 percentage points mean absolute difference. Those quantities share assumptions, so this checks consistency only.

The forward comparison uses mean inlet pressure and median temperature in place of time histories, the reported injector areas with a discharge coefficient of 0.8, default wall properties and zero external heat. Across the nine rows the mean absolute endpoint errors are **41.10 percentage points in fill, 120.60 kPa in pressure and 7.94 K in wall temperature**. A constant inlet boundary can stall flow prematurely. The single equilibrium state omits vapor stratification, spray condensation kinetics and boiling regimes. It also assumes a continuously wetted pickup and omits microgravity interface motion, noncondensable gas, line chilldown and vent dynamics.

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
clang-format --dry-run --Werror src/*.cpp src/*.hpp shaders/*.comp shaders/*.glsl
git diff --check
```

## License

[MIT](LICENSE). External dependencies retain their own licenses.
