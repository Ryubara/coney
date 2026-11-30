# Engine: how Coney works

This section describes Coney's own code: how its parts fit together, why they are shaped as they are, and the port
notes that say where a part stands against the original. It never says what the original does. That is the
[research pages](../research/overview.md), which these pages link to for each behaviour they port, and the
[guides](../guides/how-we-work.md) say how the work is done.

## What belongs here

- How a part of Coney works and why: the game loop, how the modes own their state, how input, saves and the world are
  kept apart from the platform.
- Port notes: for a behaviour ported from the original, which function of Coney does it, which stand-ins remain and what
  each waits for.
- Nothing about the original's own behaviour. A plan belongs in issues, except the design of a part's next steps
  where the maintainers ask for it on the part's page ([the rule](../guides/writing-docs.md#engine-pages)).

Add each page to this one; the rules for writing a page, and how they are checked, are in
[Writing these docs](../guides/writing-docs.md#engine-pages).

| Page | Subsystem |
| --- | --- |
| [Camera](camera.md) | The follow, locked, path, rail, fixed, third-person, death and win cameras, the blends, the shake and slow motion (`src/camera/`, the camera bindings in `src/scripting/`) |
| [Combat](combat.md) | The player's attacks, grabs, blocks, meters and reactions (`src/combat/`, the fighter in `src/human/`) |
| [Mesh and texture formats](asset-formats.md) | Coney's own mesh and texture data, the store that holds them by id, and their conversion from librw (`src/graphics/`, `src/platform/asset_convert.h`) |
| [Renderer](renderer.md) | How Coney draws, and the design for its frame rates, backend, lighting, anti-aliasing, presets and performance (`src/platform/`, `src/graphics/`) |
| [Renderer performance](renderer-performance.md) | The renderer design's benchmark, the baseline measured with it and the frame-time budgets (`src/platform/`, `python/src/coney_tools/perf_*.py`) |
| [Renderer pictures](renderer-pictures.md) | How the renderer design compares draw streams and pictures: the draw-stream hash, the scenes, the disc frames, the gates and the measured tolerances (`tests/pictures/`, `python/src/coney_tools/picture_*.py`) |
| [Anti-aliasing, scaling and HDR](renderer-scaling.md) | The renderer design's anti-aliasing, render scale, upscaler tiers and HDR output |
| [Simulation and drawing threads](render-threads.md) | The renderer design's plan to run the simulation on a thread of its own and draw from a snapshot each step publishes (`src/core/`, `src/platform/`) |
| [Crowd rules](crowd-rules.md) | What Coney does past the original's 60 humans: the scan tokens, the lists of humans, and the limits kept or planned (`src/core/crowd_limits.*`) |
| [GPU renderer](gpu-renderer.md) | The renderer on SDL3's GPU API: `--renderer gpu`, its device, window and present modes, and librw opened for data only (`src/platform/gpu_presenter.*`, `src/core/renderer_choice.*`) |
| [Beyond the original](beyond-the-original.md) | Every deliberate way Coney differs from the PS2 build (the limits it lifts, the picture and sound past both builds, the Xbox features, multiplayer, mods and tools), with the option that switches each, kept by `docs check` |
