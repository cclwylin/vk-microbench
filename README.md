# vk-microbench

Vulkan 1.0 offscreen micro-benchmarks. The default sweep measures three rates:

- **triangle rate** (Mtri/s): tiny triangles on a grid, trivial shaders,
  no depth/blend. Sweep: topology `list` (3 verts/tri) vs `strip`
  (1 vert/tri), triangle size 1/2/4/8/16 px.
- **pixel fill rate** (Gpix/s): fullscreen-triangle overdraw, trivial FS.
  Sweep: RGBA8, RGBA16F, MSAA4, depth on, blend on.
- **texel fill rate** (Gtexel/s): fullscreen quad, FS does N fixed-step
  `textureLod` per pixel. Sweep: nearest, linear, texture 256/1024/4096.

The three rate tests use GPU timestamp queries around the draws. Draw count
is auto-calibrated to ~200 ms per repeat, with the median of 5 repeats
reported. Workload per pass is fixed and reported, so a recording
(PVRCarbon / MTKCarbon / RenderDoc / gfxreconstruct) of one pass is a
clean single-unit workload for a simulator.

The separate [cross-frame overlap test](#cross-frame-overlap) creates a
fixed batch of graphics and compute work for simulator traces.

## Build

Needs Vulkan headers + loader only (SPIR-V is embedded; GLSL sources in
`shaders/`, regenerate with `./regen_shaders.sh` if you change them).

```sh
cmake -B build && cmake --build build
# or compile the single translation unit:
g++ -O2 -std=c++17 main.cpp -lvulkan -o vk-microbench
```

Debian/Ubuntu: `sudo apt install libvulkan-dev glslang-tools mesa-vulkan-drivers`
(the last gives Lavapipe software Vulkan for smoke-testing without a GPU).

## Run

```sh
./vk-microbench                       # full default sweep
./vk-microbench --test triangle       # one test, swept
./vk-microbench --test pixel --no-sweep --width 3840 --height 2160 --msaa 4
./vk-microbench --test texel --no-sweep --samples 32 --tex-size 4096 --filter linear --aniso 16
./vk-microbench --list-devices
./vk-microbench --json results.json
```

## Cross-frame overlap

Capture the entire run, including every queue submit. There is no swapchain
or present. A logical frame here is one primary command buffer in one
`vkQueueSubmit`, with its own color image and compute output buffer.

```sh
./vk-microbench --test overlap --frames 4 --iterations 32
./vk-microbench --test overlap --frames 4 --iterations 32 --overlap-mode serial
./vk-microbench --test overlap --frames 4 --iterations 32 --cs-order before
```

- `trace` (default) records all frames first, submits them to **one** graphics
  and compute queue, then waits once at the end. Each frame draws a 64×64
  grid of quads (24,576 vertices) into a 256×256 RGBA8 target and dispatches
  1,024 groups of 64 compute invocations. VS, PS (fragment), and CS all run a
  dependent arithmetic loop. CS is independent of the draw.
- `serial` inserts an all-commands execution barrier at each frame boundary.
  Everything else is identical. For a given CS order, compare against the
  matching serial capture. Both modes run exactly one batch, with no warmup,
  queries, shader clocks, logging atomics, or counter readback. `--json` saves
  a workload manifest with an empty results array.
- `--frames` selects 2–8 frames (default 2). `--iterations` selects 1–4096
  loop iterations per invocation (default 128). `--cs-order before|after`
  changes command order within each frame (default after). It does not
  impose an execution dependency. Rate-test dimensions and calibration
  flags do not affect this workload.

In the simulator, compare active cycles for each stage of frame N with each
stage of N+1. For example, count cycles in which PS(N) and VS(N+1) both
issue instructions. Serial captures should have zero cross-frame hits.
Compare total batch cycles separately. Overlap can occur without a speedup.
See [simulator baselines](plan.md) for suggested counters and controls.

### Optional shader clock sampling

`--test overlap --overlap-mode clock --json overlap.json` runs instrumented
shaders. It requires `VK_KHR_shader_clock`, device-scope clocks, and vertex
and fragment storage writes and atomics. It first warms both paths, then
alternates the order of serial and independent batches for each repeat.
The test fails if the serialized control is out of order.

Each stage logs roughly one invocation in 32. For every adjacent frame pair,
the test merges overlapping samples per stage, retaining gaps. The 3×3
matrix uses rows for frame N and columns for frame N+1. Each cell reports
the median intersection duration divided by the shorter sampled duration,
as a percentage, and the number of nonzero pairs. JSON includes all pair
percentages in repeat then frame order and merged `[begin,end)` intervals
for the first measured independent batch, in relative device clock ticks.
Sample windows include stalls and can miss short overlaps. Use simulator
issue counters to establish simultaneous instruction issue.

The interval math can be tested without a Vulkan device.

```sh
g++ -std=c++17 tests/overlap_intervals.cpp -o test-intervals && ./test-intervals
```

## Reading the numbers

- Triangle rate at 1-2 px with `strip` approaches geometry/setup limit;
  as size grows it becomes raster/fill limited. `list` vs `strip` gap
  shows vertex-processing cost.
- Pixel fill: RGBA8 vs RGBA16F shows ROP vs bandwidth; MSAA4 counts
  samples; depth/blend variants show those units' cost. On tile-based
  GPUs the RT stays in tile memory, so numbers can exceed DRAM-bound
  expectations - that is the point of isolating the unit.
- Texel: nearest vs linear shows filtering cost; 256 vs 4096 texture
  probes cache residency. Addresses advance by a fixed step, so
  the sampler can issue requests before previous samples return.

Caveats: trivial shaders mean the shader core is mostly idle by design.
Clock throttling on mobile parts will show up across repeats; use
`--target-ms` shorter and watch repeat spread if that matters.
