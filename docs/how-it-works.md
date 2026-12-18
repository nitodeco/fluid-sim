# How it works

- [The host](../src/main.cpp) creates the Vulkan device, allocates buffers, schedules passes and runs the checks.
- [The 3D solver](../shaders/simulation.comp) advances particles at 120 Hz, or in flow-adaptive substeps in the glass tank, transfers momentum to a grid and blends PIC and FLIP velocity updates. [Pressure projection](../shaders/pressure.comp) uses red-black successive over-relaxation with blocked faces.
- [Geometry](../shaders/geometry.glsl) defines the solids used by the collision and rendering passes. [Mechanics](../shaders/mechanics.glsl) updates bodies and secondary droplets.
- [Surface reconstruction](../shaders/surface.comp) filters particle depths and shades the surface with [reflection and refraction](../shaders/optics.glsl), foam and [caustics](../shaders/caustics.glsl).

## Modeling limits

The 3D solver treats liquid as incompressible. It has no thermodynamic gas phase, boiling, condensation or shock propagation. The blast is a prescribed impulse. Secondary droplets do not feed mass or momentum back into the bulk fluid. The rotor has one rotational degree of freedom and falling bodies move vertically.

## Resolution presets

Start with the scene default. The presets set the initial particle budget per occupied cell. The pressure grid stays fixed at **8 cm per cell**, or **6 cm** in the glass tank. More particles improve surface sampling while pressure and small obstacles remain limited by the grid. The glass tank accepts `--light`, `--dense` and `--fine` only, with its own budgets listed in [the glass tank guide](glass-tank.md#resolution-and-time-stepping).

| Preset | Particles per cell |
| --- | ---: |
| `--light` | 8 |
| `--dense` | 80 |
| `--fine` | 160 |
| `--high` | 800 |
| `--ultra` | 8,000 |

The scene defaults range from 48 to 120 particles per cell. Some 3D preset and scene combinations exceed GPU storage or dispatch limits. If the program reports a density error, choose a smaller preset.
