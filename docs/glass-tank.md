# Glass tank

Run `./build/release/fluid --fill`. Press **R** to empty the tank, **Space** to pause or the arrow keys to orbit. The inlet releases a 0.18 × 0.96 m sheet at 0.90 m/s, giving 155.52 L/s. The pipe starts 0.918 m above the floor. Water must reach it before it can drain. Beyond the pipe lip the jet falls under gravity until it reaches the floor grate.

## Commands

```sh
./build/release/fluid --fill --settle
./build/release/fluid --fill --steps 240
./build/release/fluid --fill --fill-video | ffmpeg -f rawvideo -pixel_format bgra -video_size 1280x800 -framerate 60 -i - -c:v libx264 -pix_fmt yuv420p glass-tank.mp4
```

`--settle` renders all 50 seconds, reports the last ten seconds separately and checks particle balance, leakage and storage drift. Runs that end between 0.5 and 2.1 s also check the falling sheet against the analytic free-fall speed and print its thickness against continuity. Full 50 s runs report steady discharge and fit the hydrostatic pressure gradient over the last two seconds. `--steps` renders only the final frame to `fill.ppm`. Video export writes 3,000 frames at a fixed simulation cadence. Use the benchmark from `--settle` to measure rendering speed.

## Resolution and time stepping

The solver uses 6 cm grid cells and 64 particles per full cell. Use `--light` for 24, `--dense` for 80 or `--fine` for 160. The particle count at startup describes allocated capacity. Emitted particles enter the water balance and vacated slots can be reused.

Each 1/60 s frame runs at least two physics substeps. More substeps are added when the fastest particle of the previous frame would cross more than one cell per substep. Use `--courant C` to change that limit. The nozzle's particle release scales with the substep length, so the inflow stays at 155.52 L/s.

## Solver

Velocities move between particles and the grid with staggered APIC (Jiang et al. 2015) blended with FLIP. The APIC share relaxes particle velocities toward the grid with a 0.25 s time constant, so numerical damping does not depend on the step length. A ghost-fluid free surface (Enright et al. 2003) places zero pressure at the sub-cell interface estimated from particle fill. Particle density drift relaxes toward rest density within about 0.05 s.

Impacts can emit secondary tracers 50 µm to 1.8 mm across. Their launch depends on kinetic energy loss and surface tension. Gravity and drag in still air control flight. The breakup distribution is approximate. These tracers represent spray for rendering and have no separate mass or feedback into the liquid. The grid cannot resolve individual millimetre-scale interfaces.

## Bubbles

Air enters where the sheet crosses the pool surface faster than 0.9 m/s, the onset speed measured for planar plunging jets. Each crossing releases air in proportion to the excess impact speed. That coefficient is an estimate from published planar-jet air-water ratios, not a fit to this tank. Each bubble parcel holds 0.125 mL of air in bubbles of one size, drawn from a log-normal distribution with a 2 mm median by count. Parcels move with the liquid plus their terminal rise speed, from Schiller-Naumann drag or Mendelson's correlation, whichever is lower. Their buoyancy passes to the liquid, which feels gravity reduced by the local void fraction. At the surface they float for an exponentially distributed time averaging 0.8 s before bursting.

## Rendering

Surface particles render as anisotropic ellipsoids (Yu & Turk 2013) shaped by the position covariance of their 3 × 3 × 3 cell neighbourhood. Light refracted into the water follows up to two internal reflections, including total internal reflection at the surface and the glass. Bubbles are drawn individually. Each parcel places its bubbles inside the volume its air fills at the local void fraction. Each bubble reflects light from the rim zone beyond the critical angle for total internal reflection and is transparent at its centre. Light scattered many times inside dense clouds fills the water between bubbles. Bubbles are lit by the key light, shadowed by the water and the bubbles above it. Surfaced parcels float as rafts of individual bubbles.
