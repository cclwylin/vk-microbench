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

## Fixed workloads for simulator captures

The [P0 plan](plan.md) has 10 topics. The runner prints **95 commands**
by default. Add `--run` to execute each in a separate process and save a
JSON manifest per case. Use a fresh output directory for each run.

```sh
python3 tools/p0.py
python3 tools/p0.py --id 3 --id 4 --run --out command-traces
python3 tools/p0.py --run --out captures
python3 tools/p0.py --run --verify --out checks
```

The runner uses `./build/vk-microbench` unless given `--bin PATH`. It requires
Python 3.8+ and the full sweep needs support for 256 local invocations and
4× MSAA. `--max-kib` sets both the pointer chase sweep ceiling and stream
buffer size. The default is 16384 KiB. Lower this for quick smoke tests.
The runner neither starts a simulator nor records a GPU trace by itself.
Capture the Vulkan calls with your usual tool. Cycle counts come from the
simulator.

| Plan | Example CLI after `./build/vk-microbench` | What stays fixed |
|---|---|---|
| 01–02 | `--test overlap --frames 4 --iterations 32` | Per-frame draw and dispatch, see below |
| 03 | `--test command --op draw-min --commands 16` | One triangle per command |
| 04 | `--test command --op dispatch-split --commands 4 --groups 64` | 64 groups in total |
| 05 | `--test stage --op ps --iterations 32` | 256² render target for VS and PS |
| 06 | `--test fma --chains 4 --iterations 64` | 64 scalar FP32 FMAs per invocation |
| 07 | `--test stage --op cs --local-size 128 --groups 32` | 4096 invocations in the local-size sweep |
| 08 | `--test memory --op chase --kib 64 --steps 16383` | One active thread and one dependent chain |
| 09 | `--test memory --op copy --kib 1024 --requests 4` | Same buffer bytes across request counts |
| 10 | `--test pixel --no-sweep --fixed-passes 1 --width 256 --height 256 --layers 4` | Four fullscreen draws without calibration |

### Recording and verification

- `command`, `stage`, `fma`, and `memory` submit one workload without queries,
  warmup or automatic repeats. Their JSON includes the zero-based
  `workload_submit` index. An input upload, when needed, comes before it.
  `--verify` adds a readback submit after compute work and checks every
  output against a CPU reference. Leave it off for clean captures. A failure
  returns nonzero. The manifest's `verified` is null when unchecked.
- For the original triangle, pixel, and texel tests, add `--fixed-passes N`
  to record exactly N passes per selected configuration. Each pass has
  one draw except pixel, which has one draw per layer. JSON includes
  `draw_calls` and `work_per_pass` and omits measured rates and times.
  Without this flag the original timed sweep remains the default.
- Command operations are `empty` (N empty primary buffers in one submit),
  `draw-zero`, `dispatch-zero`, `draw-min`, `dispatch-min`, `draw-split`,
  and `dispatch-split`. Zero-sized commands can disappear in a driver.
  Minimal dispatches use a single invocation. Split commands partition
  4096 quads or the chosen number of workgroups into equal disjoint pieces.
  The minimal compute shader stores its invocation index plus one.
- Stage `vs` sends the grid's arithmetic result through a varying to a
  passthrough PS. Stage `ps` draws one fullscreen triangle. Stage `cs` runs a
  scalar FMA chain with one output per invocation. VS and PS use a vector
  multiply/add/fract loop. Compare slopes within a stage, and inspect ISA
  before comparing instructions across stages.
- Compute defaults to 64 groups of 64 threads. `--chains` selects 1, 2, 4 or
  8 independent accumulators and must divide the total `--iterations`.
  Loop overhead and the final reduction vary. FP validation allows a
  tolerance for contraction and rounding.
- Memory sizes are powers of two, 4–131072 KiB, subject to device limits.
  Chase uses one deterministic cycle through all 32-bit words, starting
  at index 0. By default it follows word count minus one links. Choose a
  smaller `--steps` on slow simulators or devices with watchdogs.
  `read`, `write` and `copy` issue 1, 4 or 16 words per thread per loop
  iteration. Lanes access adjacent words. Each thread handles 64 words
  or a smaller whole-group share in small buffers. Read writes one checksum
  per thread. The manifest counts these bytes separately from input reads.
  These are shader payload bytes. Use counters for cache and DRAM traffic.

### Analyze simulator issue intervals

Export the [plan's CSV fields](plan.md#4-counter-與結果格式) in a common cycle
domain. Include one row per continuous issue interval, with end exclusive.
The optional `batch_cycles` column must be consistent per run. If omitted,
the corresponding output stays blank. Use VS, PS or CS for `stage`.

```sh
python3 tools/overlap_cycles.py issue.csv > overlap.csv
python3 tools/overlap_cycles.py --serial control.csv > control-overlap.csv
```

The output has nine rows per adjacent frame pair. Overlapping intervals on
different cores count once per cycle. Same-core overlap uses the union of
per-core intersections. Missing stage activity yields N/A for the ratio.
`--serial` rejects reversed or overlapping frame order.

### Tests

```sh
cmake -S . -B build -DVK_MICROBENCH_DEVICE_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

Device tests need an executing Vulkan implementation and Python 3.8+.
Leave the option off for CPU-only interval and CSV tests. For synchronization
checks enable `VK_LAYER_KHRONOS_validation` and set
`VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT`.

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
