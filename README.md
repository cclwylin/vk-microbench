# vk-microbench

[Maintainer handover / 維護交接](handover.md) · [Simulator test plan / 測試計畫](plan.md)

Offscreen Vulkan micro-benchmarks. Most workloads use Vulkan 1.0. Selected P1–P5 cases require newer device features. P6 requires ray tracing support. The default sweep measures three rates:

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

Needs Vulkan 1.3 or newer headers and a Vulkan loader (SPIR-V is embedded; GLSL sources in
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

### Headless CI and simulator runs

The executable creates no surface, swapchain or window. On Linux or inside
Docker, provide the Vulkan loader and an executing ICD. Lavapipe works
without a GPU. A hardware ICD also needs access to its device. Neither X11
nor Wayland is required. The following checks use the same executable.

```sh
set -e
unset DISPLAY WAYLAND_DISPLAY WAYLAND_SOCKET
bin=./build/vk-microbench
"$bin" --profile smoke
"$bin" --profile smoke --test pixel --verify --json pixel.json
"$bin" --profile smoke --test stage --op cs --verify --json cs.json
"$bin" --profile smoke --test stage --op vs --vertices 96 --iterations 4
"$bin" --profile smoke --test stage --op ps --width 64 --height 16
"$bin" --profile smoke --test memory --op chase --kib 8 --steps 32 --verify
"$bin" --profile smoke --test overlap --frames 3 --iterations 2 --verify
```

Use the CS command on a compute-only device. Successful execution returns
0, an argument or execution error returns 1, and unsupported optional
presets can return 77. Add `--verify` on supported workloads to require an
output check. Omit it when collecting a clean simulator trace.

The executable's `--profile smoke` supplies small, untimed defaults. Explicit
sizes take precedence in either argument order. With no `--test` it runs
one triangle, one pixel and one texel configuration. Pick one with
`--test` for a single workload. The elapsed time depends on the ICD and
simulator. Smoke rejects clock mode, `--target-ms` and `--repeats`.

| Workload | Smoke defaults | Controls |
|---|---|---|
| Triangle | 64 triangles, 32×32 target | `--triangles`, `--tri-rt` |
| Pixel / texel | 32×32, one layer or one sample per pixel, 32×32 texture | `--width`, `--height`, `--layers` or `--samples`, `--tex-size` |
| Stage VS / PS | 384 vertices on the original VS grid or a 32×32 PS target, one iteration | `--vertices` (3–24576, multiple of 3) or `--width` and `--height`, plus `--iterations` |
| Stage CS / FMA | One 64-thread group, one CS iteration or eight FMAs per thread | `--groups`, `--local-size`, `--iterations` |
| Memory | 4 KiB, 64 dependent loads for chase | `--kib`, `--steps` for chase |
| Overlap | Two frames, one iteration per stage | `--frames`, `--iterations` |
| Command | One command, one group per split dispatch | `--commands`, `--groups` for dispatch-split |

For the three rate tests smoke implies `--no-sweep --fixed-passes 1`.
`--profile full` preserves the original defaults, including the timed
rate sweep on hardware. For full-size **untimed** graphics captures use
`--profile full --test pixel --no-sweep --fixed-passes 1`. Fixed simulator
workloads stay untimed. Explicit native profiles are recorded in JSON.
P1–P6 presets keep their specified sizes and reject native smoke. Use
the Python runners below to select a subset of them.

## Fixed workloads for simulator captures

The P0–P6 catalogs contain **707 fixed cases across 96 topics**. For
multi-frame captures, start with [P4 topic 57](#p4-simulator-workloads)
and compare each 32-frame batch against its serialized control.
For finer sweeps see [lane masks and memory](#optional-lane-and-memory-sweeps)
and [dynamic rendering](#render-pass-and-dynamic-rendering).

### Choosing a capture

Use `--case NAME` on a runner to select exactly one catalog entry, including
its original parameters. The executable's `--case-id` labels a capture.
The runner accepts `--case` with the default full profile and rejects
`--id`, repeated names and unknown cases. Select the optional catalog
with `--boundaries`. Omit `--run` to print the command.

```sh
python3 tools/p0.py --case 05-cs-32 --run --verify --timeout 90 --out cs-check
python3 tools/p2.py --boundaries --case 39-dynamic-khr-16
```

All seven runners accept the same profiles. Counts below are totals across
the runners before device-specific skips, using their default sizes.

| Profile | Cases | Selection |
|---|---:|---|
| `smoke` | 17 | Five P0 checks with 4 KiB memory buffers and two cases per subsequent suite |
| `trace` | 96 | First configuration of each topic, in catalog order |
| `full` (default) | 707 | All fixed configurations, including the 16 MiB P0 memory endpoint |

```sh
# Check outputs on an executing ICD. Enable the validation layer separately.
export VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation
export VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT
for suite in 0 1 2 3 4 5 6; do
  python3 tools/p$suite.py --profile smoke --run --verify --timeout 90 \
    --strict-validation --out smoke || break
done
python3 tools/captures.py smoke > smoke.csv
```

Use a fresh directory per batch. A runner leaves existing manifests intact,
stops on a failed case and removes its incomplete output. `--timeout` limits
each child process in seconds, including startup and verification. There is
no limit by default. It cannot cancel work already queued on a device.
`--strict-validation` also rejects validation warnings. It does not activate
the layer. Exit 77 from the binary indicates missing device support. A runner
fails if all selected cases skip, or if any skip with `--require-all`.

Repeat `--id` to override the profile's default topic list. Smoke selects
its designated case or the first case of an additional topic. For example,
`python3 tools/p0.py --profile smoke --id 8` prints one 4 KiB chase.
For a clean capture, leave out `--verify` and disable validation layers.
The profile name only selects cases. It does not change a workload's
trace/serial mode, record Vulkan calls or measure cycles.

### P0 workloads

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
buffer size. The default is 16384 KiB for full and trace, or 4 KiB for smoke.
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

Every fixed case has the same capture metadata.

| Field | Interpretation |
|---|---|
| `case_id` | Runner filename stem. Direct P1–P6 invocations default to the op. Use `--case-id NAME` for explicit IDs, including direct P0 runs. The index falls back to the filename stem for missing IDs. |
| `device`, `device_uuid`, `driver_version` | Device name, 16-byte device UUID in hex (null if unavailable) and raw vendor-encoded Vulkan driver version |
| `enabled_features`, `enabled_extensions`, `enabled_instance_extensions` | Feature bits and device/instance extensions requested at creation, excluding unused capabilities |
| `spirv_hashes`, `spirv_hash_algorithm` | Sorted unique module fingerprints, including any modules used only for verification. FNV-1a 64 over little-endian SPIR-V bytes identifies drift. Check specialization parameters separately. |
| `queue_family`, `submit_count` | Primary queue family and total successful queue submissions across queues, including setup and readback |
| `workload_submit`, `workload_submits` | Zero-based first workload submit and length. For a multi-configuration rate sweep each result carries its own single-submit index. |

For example, a verified pointer chase has upload 0, workload 1 and readback 2.
The manifest gives `workload_submit=1`, `workload_submits=1` and
`submit_count=3`. Without verification only the first two submits remain.
Compare like-for-like captures with identical device, driver, feature,
shader and workload settings.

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
  Native smoke sets this flag automatically. Full defaults to a timed sweep.
- P0 pixel verification requires `--test pixel --no-sweep --fixed-passes N`
  with RGBA8. It checks every resolved channel with a rounding tolerance
  and saves `image_checksum`. Verification clears the blend destination to
  zero for a defined reference. Clean captures keep the original load op.
- P0 overlap verification compares every frame's RGBA8 image and CS buffer
  to the first frame after the batch, rejects uniform outputs and checks CS
  values are finite and in [0,1]. It stores `image_checksum` and
  `compute_checksum` for frame 0. Both checksums use 32-bit FNV-1a over raw
  bytes. Floating-point contraction and rounding can differ across drivers.
  This is a within-batch sanity check. Use simulator issue data for overlap.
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

For longer runs, select multiple frame distances. The following command
produces 801 rows for 32 frames, with `frame_delta` and `frame_to` appended
to the original columns. The timeline counts distinct frames issuing in each
interval across all stages and cores. The JSON summary reports the peak and
the fraction of cycles with 0, 1, 2 or 3+ active frames. Supply both
`batch_begin_cycle` and `batch_cycles` on the issue trace to include idle
cycles at the edges. Otherwise the window runs from first issue to last
issue end.

```sh
python3 tools/overlap_cycles.py issue.csv --deltas 1,2,4 \
  --timeline active.csv --summary summary.json --completions commands.csv > overlap.csv
```

For issue data alone, omit `--completions`. To measure frame completion,
export one row per workload command from the simulator using this header.

```csv
run_id,frame_id,submit_id,command_buffer_id,command_index,completion_cycle
```

Match all commands to the workload's `command_map`. Use exclusive completion
boundaries in the same cycle domain as the issue trace. The last command
to finish determines each frame's completion. For 32 frames the summary
retains the completion order and reports the 23 gaps from the fifth through
the 28th completion, their mean and their median.

### Index and compare batches

```sh
python3 tools/captures.py captures > index.csv
python3 tools/captures.py captures --baseline previous > changes.csv
python3 tools/captures.py captures --overlap overlap.csv \
  --baseline previous --baseline-overlap previous-overlap.csv > comparison.csv
```

Keep one case per JSON file directly in each directory. Use zero-based frame IDs and set simulator
`run_id` to the manifest's `case_id`. A supplied `workload_submit` CSV column
must agree with the manifest. Duplicate cases, unknown runs, invalid
submit ranges and repeated frame/stage pairs fail the import. The index
includes available checksums, working set sizes, lane counts and atomic
fan-in. It counts pairs with both stages observed, reports how many overlapped and
gives the maximum pair percentage. Missing issue data stays blank. Pair
durations can cover the same cycles and are never summed.

The comparison lists added, removed, changed and unchanged cases with
`changed_fields`. All manifest fields participate. Provide both overlap CSVs
to compare individual pairs and batch cycles. A current CSV alone annotates
the new batch without comparing overlap. A change flags a difference for
review and makes no claim about a performance regression.

### Tests

```sh
cmake -S . -B build -DVK_MICROBENCH_DEVICE_TESTS=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

Device tests need an executing Vulkan implementation and Python 3.8+.
Leave the option off for host-only interval, runner and CSV tests.
Run `ctest --test-dir build -R capture-smoke --output-on-failure` for the
short device check. CI uses Lavapipe with synchronization validation and
checks `./regen_shaders.sh --check` against `shaders.sha256`. The checksum
file tracks the generator, GLSL inputs and embedded headers together.
Regeneration updates it. Review compiler-dependent binary changes before
committing them. For synchronization
checks enable `VK_LAYER_KHRONOS_validation` and set
`VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT`.

## P1 simulator workloads

The [P1 plan](plan.md#p1-執行入口) covers 19 topics with **196 fixed cases**.
The binary owns the catalog. Listing it works without a Vulkan device.
The Python runner uses the same binary for listing and running cases.

```sh
./build/vk-microbench --list-p1
./build/vk-microbench --test p1 --op 28-dependent --json dependent.json
python3 tools/p1.py --id 14 --id 19 --wave-size 16
python3 tools/p1.py --run --out p1-captures
python3 tools/p1.py --run --verify --require-all --out p1-checks
```

| Topics | Cases | What varies |
|---|---:|---|
| 11–14 | 25 | FP16/FP32/INT32 mix, special function chains, live vectors, shared allocation, branch masks |
| 15–20 | 50 | Stride, alignment, working set reuse, page spacing, shared banks, atomic contention, barriers |
| 21–24 | 53 | Primitive topology and size, vertex layout and index reuse, clipping, culling, triangle shape |
| 25–26 | 42 | Depth order, occluder coverage, discard, fragment depth, MRT, format, blend, MSAA |
| 27–29 | 26 | Texture size, filtering, dependent UVs, traversal pattern and mip levels |

Each process submits one workload without warmup, calibration, timestamps
or shader clocks. For simulator captures, omit `--verify` and use the JSON
`workload_submit` index (zero-based) to separate uploads from the workload.
The runner writes manifests to `--out` and refuses to overwrite an existing
manifest. Use an external capture tool and obtain cycles from the simulator.

For functional tests, `--verify` adds readback after the workload. Compute
outputs are checked against CPU references. Graphics checks cover pixel
coverage, attachment values including MSAA resolves, and a grid of texture
samples against a CPU sampler. A successful check sets `verified` to true.
Without readback it is null. Both modes leave `results` empty.

- `--wave-size` sets the logical group for masks and atomic addresses in
  topics 14 and 19 (default 32). It does not set the device subgroup size.
- `11-fp16` requires Vulkan 1.2 with `shaderFloat16`. The binary returns 77
  for an unsupported device. The runner reports the skip and fails on it
  with `--require-all`. No FP32 substitution is made.
- The full set includes a 64 MiB storage buffer, 4096² textures and four
  simultaneous 4× MSAA color attachments. For smaller devices select topics
  with repeated `--id` flags or run individual presets with `--op`.
- Inspect the generated ISA and simulator counters to confirm actual register
  use, branch execution, eviction and hardware instruction selection.

### Optional lane and memory sweeps

`--boundaries` selects a separate matrix in the P1 and P2 runners. It uses
the default full profile and accepts repeated `--id` filters. Commands are
printed unless `--run` is present. Use fresh output directories, including
one per logical wave width. Omit `--verify` for simulator captures.

```sh
python3 tools/p1.py --boundaries --id 14 --wave-size 32 --run --verify --out masks-w32
python3 tools/p1.py --boundaries --id 18 --id 19 --run --verify --out memory-checks
./build/vk-microbench --test p1 --op 14-prefix-7 --wave-size 32 \
  --case-id 14-prefix-7-w32 --json 14-prefix-7-w32.json
./build/vk-microbench --test p1 --op 18-stride31 --verify
./build/vk-microbench --test p1 --op 19-shared-fan-7 --verify
```

| Op | Sweep | How to read the result |
|---|---|---|
| `14-prefix-N` | 0..W, inclusive | The first N lanes in each logical group of W take one 64-step chain, the rest take another. Check ISA for predication and simplification. |
| `18-strideN` | 0..33 words | Each lane sums 32 shared words starting at `lane × N`. Zero is a broadcast control. Compare 15/16/17 and 31/32/33 with bank conflict and replay counters. |
| `19-ssbo-fan-N`, `19-shared-fan-N` | 1..64 lanes | Each N adjacent lanes share a counter. Each run performs 4096 × 32 atomic adds independently of the logical wave size. |

For atomics the SSBO scope spans the dispatch (4096 lanes), while shared
counters restart in each 64-lane workgroup. With N=7 the shared case has
nine full counters and a final one with a single lane. The manifest records
`scope_lanes`, `full_counters_per_scope` and `tail_lanes`. Keep these partial
groups in mind when interpreting serialization.

P1 prints 195 commands at the default width of 32. Sweeping all five
widths for topic 14 once and the memory topics once yields 129 masks,
34 strides and 128 atomic configurations. Eight strides also occur in
the 196 fixed P1 presets. Use distinct case IDs when combining different
widths into one directory.

The existing subgroup controls can be selected directly.

```sh
python3 tools/p3.py --id 46  # shuffle XOR and shared exchange
python3 tools/p4.py --id 63  # ballot compaction and per-lane atomics
python3 tools/p5.py --id 78  # subgroup subtotals and two shared reduction trees
```

Read `subgroup_size` in topic 46 and the ballot/subgroup variants of 63
and 78. It is the device-reported width. Topics 63 and 78 include the
compaction or reduction work around the subgroup operations.

## P2 simulator workloads

The [P2 plan](plan.md#p2-執行入口) adds **82 cases** covering topics 30–40.
The default rate sweep is unchanged. Use a fresh output directory for each run.

```sh
./build/vk-microbench --list-p2
./build/vk-microbench --test p2 --op 32-read-vs --verify --json check.json
python3 tools/p2.py --id 30 --id 34
python3 tools/p2.py --run --out p2-captures
python3 tools/p2.py --run --verify --out p2-checks
```

| ID | Cases | Controlled workload |
|---|---:|---|
| 30 | 9 | Four frames. Balance VS, PS and CS at 8, 32 or 128 iterations, or vary one stage with the others at 32. |
| 31 | 12 | A is compute, B is graphics. Reverse AB/BA in one submit or across adjacent frame submits. Pair ALU/ALU, streaming reads/ALU and streaming reads/texture sampling. |
| 32 | 6 | Compare no barrier, CS to VS or PS execution barriers and ALL_COMMANDS. Two more cases consume CS output in VS or PS with a buffer memory barrier. |
| 33 | 6 | Single queue, two queues in one family, or dedicated compute. Compare independent work with a CS to PS semaphore dependency. |
| 34 | 4 | Eight frame submits using one to four resource slots. Wait on the slot fence only before reuse. |
| 35 | 4 | Draw 32 strips. Rebind the same pipeline, alternate pipelines, alternate descriptor sets or change push constants. |
| 36 | 3 | Dispatch 262144 invocations in 1, 4 or 16 disjoint chunks. Submit a 4×4 draw after the first chunk within the same command buffer. |
| 37 | 4 | Copy 4 MiB on the graphics or a transfer-only queue. Compare independent rendering and PS consumption after a semaphore wait. |
| 38 | 18 | Cluster or distribute 16 right triangles. Vary leg length by −1, 0 or +1 pixel around 16, 32 and 64 pixels. |
| 39 | 13 | CLEAR or LOAD, one or two passes, 1× STORE or 4× STORE/DONT_CARE, plus transient 4× MSAA. Always store the resolve. |
| 40 | 3 | Fill a 256² RGBA8 target with a solid, gradient or deterministic pseudorandom pattern. |

For simulator captures, omit `--verify`. The JSON gives the zero-based first
`workload_submit` and the number of `workload_submits` in host submission order.
Exclude earlier setup and later verification work. Topics 33 and 37 issue
two submits in one logical frame, producer first. Topic 31 uses one submit
per logical frame. No timestamps or clock samples are collected. A simulator
with the relevant models is needed to observe overlap, tiling or compression.

For functional testing, `--verify` compares output buffers and RGBA pixels
with CPU references after the batch drains. Topic 34 checks the final frame
in each slot. Topic 39 checks both untouched and redrawn stripes, using the
resolved image for MSAA. Topic 32 also emits a color checksum. Run with the
Khronos validation layer and synchronization validation as described in
[Tests](#tests).

The runner reports unsupported queue configurations as skips (binary exit 77).
On a single universal queue, four topic 33 cases and two topic 37 cases skip.
Use `--require-all` to fail the run on any skip. Cross-family output buffers use
concurrent sharing. Queue availability alone cannot establish physical engine
concurrency.

### Render pass and dynamic rendering

```sh
python3 tools/p2.py --boundaries --id 39 --run --verify --out rendering-checks
python3 tools/captures.py rendering-checks > rendering.csv
./build/vk-microbench --test p2 --op 39-renderpass-16 --json classic.json
./build/vk-microbench --test p2 --op 39-dynamic-16 --json core.json
./build/vk-microbench --test p2 --op 39-dynamic-khr-16 --json khr.json
```

The 12 cases pair three paths at N = 1, 4, 16 and 64 passes. Compare
paths at a fixed N. All three use the same two shaders, one queue submit,
a 256×256 single-sample RGBA8 attachment and 64 fullscreen draws, each
scissored to a distinct four-column strip. The initial explicit layout
transition, pipeline bind, push constants and viewport are set once.
The first pass clears, subsequent passes load, and every pass stores.
One color attachment barrier separates adjacent passes. Increasing N
also increases load/store and synchronization work.

| Op | Vulkan commands | Requirements |
|---|---|---|
| `39-renderpass-N` | `vkCmdBeginRenderPass` / `vkCmdEndRenderPass` | Traditional render pass and framebuffer |
| `39-dynamic-N` | `vkCmdBeginRendering` / `vkCmdEndRendering` | Vulkan 1.3 and `dynamicRendering` |
| `39-dynamic-khr-N` | `vkCmdBeginRenderingKHR` / `vkCmdEndRenderingKHR` | Vulkan 1.2+, `VK_KHR_dynamic_rendering` and `dynamicRendering` |

An unavailable path returns 77. The runner reports skips and accepts
`--require-all` to require all three paths. Dynamic paths create no render
pass or framebuffer. Both API spellings may reach the same driver code.
`--verify` adds one readback, checks each pixel against the expected
gradient and records `image_checksum`. The `capture-rendering` test compares
checksums and shader hashes across all supported paths. CI requires all
12 via `VK_MICROBENCH_REQUIRE_RENDERING=1`. Compare frontend stalls, tile
traffic and batch cycles on the simulator, excluding setup and readback.

## P3 simulator workloads

The [P3 plan](plan.md#p3-找出跨幀重疊的限制與瓶頸) adds **90 cases**.
Start with the 27 cases from topics 41, 42, 43 and 49. Each process runs a
fixed workload with no GPU timing, calibration or warmup. Capture Vulkan calls
externally. Use the manifest's zero-based `workload_submit` and
`workload_submits` to exclude setup and verification from simulator statistics.

```sh
./build/vk-microbench --list-p3
./build/vk-microbench --test p3 --op 41-ps-precise --json dependency.json
python3 tools/p3.py --id 41 --id 42 --id 43 --id 49 --run --out p3-first
python3 tools/p3.py --run --verify --require-all --out p3-checks
```

| ID | Cases | Controlled workload |
|---|---:|---|
| 41 | 8 | Four frames with draw then dispatch. Next-frame VS or PS reads matching prefilled data with no barrier or execution-only sync, or the preceding CS output with a precise or ALL_COMMANDS buffer barrier. |
| 42 | 7 | Graphics streams 4 MiB in the PS. Compute uses ALU or an independent 4 MiB stream. Compare three solo runs and two serial/overlap pairs. |
| 43 | 4 | Distribute 1048576 updates evenly or place heavy workgroups at the beginning, end or every eighth group ID. Check actual scheduling order. |
| 44 | 6 | Issue 64 draws or dispatches directly, indirectly from prefilled commands, or indirectly from CS-generated commands with a DRAW_INDIRECT dependency. |
| 45 | 4 | Unroll a 256-step integer recurrence by 1, 4, 16 or 64. Compare compiled ISA sizes and fetch stalls. |
| 46 | 6 | Exchange values across a subgroup for 31 rounds with shuffle XOR or shared memory and barriers, using masks 1, 2 and half the subgroup width. |
| 47 | 9 | Interpolate 1, 4 or 8 vec4 values using flat, noperspective or smooth interpolation. Vary clip w at fixed projected positions. |
| 48 | 5 | Bind the same data to 16 descriptors. Select one index or use 4/16 indices with grouped or interleaved lanes. |
| 49 | 8 | One active lane follows 1/2/4/8 disjoint random chains over 64 KiB or 8 MiB, with 32760 dependent loads in total plus the initial heads. |
| 50 | 8 | Cycle through 4, 8, 16 or 32 lines in one nominal cache set or spread across sets. |
| 51 | 3 | Read 1024 unique lines using nominal row-local, alternating-row or multi-bank offsets. |
| 52 | 3 | Alternate reads and writes in bursts of 1/4/16 requests per lane. Read and write 1 MiB each plus a separate checksum output. |
| 53 | 8 | CS storage image or color attachment to PS sampling. Vary the consumer layout and barrier scope. |
| 54 | 4 | Two subpasses sharing an input attachment or two passes using texelFetch. Both store the intermediate RGBA8 or RGBA16F image. |
| 55 | 3 | Fixed 4× MSAA, sample shading off or a minimum fraction of 0.5 or 1.0. |
| 56 | 4 | Preload S8 with all pass, all reject, half-screen or checkerboard masks. Depth is disabled. |

Omit `--verify` for capture. For correctness checks it adds CPU comparisons
after the workload, including the indirect argument buffer, chain endpoints,
every frame in topic 41 and the resolved image in topic 55. Topic 47 allows
one RGBA8 code point of interpolation error. The other P3 image checks are
byte-exact. Verify actual issue overlap, cache events and memory traffic in
the simulator.

Topic 46 requires Vulkan 1.3, full compute subgroups with shuffle support and
a subgroup size of at least 8 dividing 128. Topic 48 uses Vulkan 1.2
nonuniform storage buffer indexing and 17 storage buffer descriptors across
two bindings (one output and a 16-element array). Topic 55 uses 4× MSAA
and requires sampleRateShading for the two enabled cases. Topic 56 needs
S8_UINT stencil with transfer destination support. Unsupported device
features return 77. The runner reports skips and fails on any skip with
`--require-all`.

### P3 address maps

Topics 50 and 51 record every data offset in `offsets_bytes`. Defaults
assume 64-byte lines, a 64-set cache and an 8-bank layout with 8 KiB per
row per bank. The nominal set is `(offset / 64) % 64`, bank is
`(offset / 8192) % 8` and row is `offset / 65536` using integer division.
Check the actual mapping and arrival order in the simulator. Buffer-relative
offsets alone cannot establish physical conflicts.

To override a sequence, provide whitespace-separated decimal byte offsets
relative to the start of the SSBO. They must be unique multiples of 64 in
[65536, 67108864). The first 64 KiB are reserved for the head or offset table.
Supply exactly the case's line count for topic 50 or 1024 offsets for topic 51.
The batch runner reads one `NAME.txt` per selected address case.

```sh
printf '65536 69632 73728 77824\n' > same.txt
./build/vk-microbench --test p3 --op 50-same-4 --offsets same.txt --verify
# With a directory containing the simulator-specific offset files
python3 tools/p3.py --id 50 --id 51 --offsets-dir maps --run --out mapped
```

## P4 simulator workloads

The [P4 plan](plan.md#p4-穩態吞吐跨幀相依與硬體利用率) adds **107 cases**.
List cases without a device, capture one batch, or start with the 32 cases
from topics 57, 58, 61 and 68. Use a fresh output directory each time.

```sh
./build/vk-microbench --list-p4
./build/vk-microbench --test p4 --op 57-ps-free --json ps-heavy.json
python3 tools/p4.py --id 57 --id 58 --id 61 --id 68 --run --out p4-first
python3 tools/p4.py --run --verify --out p4-checks
```

| ID | Cases | Controlled workload |
|---|---:|---|
| 57 | 8 | Run 32 independent frames with balanced or VS/PS/CS-heavy work, with or without serialization between frames. |
| 58 | 12 | CS writes a buffer read by VS or PS 1/2/4 frames later. Compare a barrier before consumption with a producer event and consumer wait. |
| 59 | 6 | Render 16 strips and read each in CS. Batch 1/4/16 draws before dispatching, with precise or ALL_COMMANDS barriers. |
| 60 | 5 | Pack the same 16 frames into 1/4/16 primary command buffers and vary the number of submissions. |
| 61 | 8 | Place 0/4/16/64 of 64 independent updates between an SSBO load and its use over 64 KiB or 8 MiB. Inspect the final ISA for scheduling changes. |
| 62 | 6 | Set workgroup size to within one lane of one or two subgroup widths. |
| 63 | 8 | Compact four selection masks using one atomic per kept value or one per nonempty subgroup with ballot. |
| 64 | 6 | Use or discard the old value of 131072 atomic adds to per-lane, per-group or global counters. |
| 65 | 9 | Read a 16 KiB table through UBO, SSBO or texel buffer with uniform, linear or permuted indices. |
| 66 | 4 | Write 4 MiB exactly once, mapping each 16 logical lanes to 1/4/8/16 words per 64-byte line. |
| 67 | 9 | Apply a five-point stencil with three workgroup shapes and three tile orders. |
| 68 | 4 | Share a nominal 64-byte line across 1/2/4/8 groups. Each of 1024 groups reads one distinct word. |
| 69 | 4 | Pass half the pixels using a preloaded depth plane with half-screen or 16/4/1-pixel checkerboard tiles. |
| 70 | 6 | Vary bursts of 1/4/16 layers per strip at fixed per-pixel order, with alpha blending on or off. |
| 71 | 4 | Compare textureGather with four matching texelFetch calls at adjacent or scattered positions. |
| 72 | 8 | Sample RGBA8, BC1 RGB, ETC2 RGB or ASTC 4×4 with nearest and linear filtering. |

P4 uses no timestamps or calibration. Capture externally without `--verify`.
Count `workload_submits` starting at zero-based `workload_submit` to exclude
setup and readback. For topics 57–60, `command_map` identifies logical frames
even when several share a submission. Submit IDs include uploads, primary
command buffer IDs start at zero within the workload, and command indices
count draws and dispatches from zero within each buffer. Topic 59 also
identifies the strip. Use [issue analysis](#analyze-simulator-issue-intervals)
for multi-frame traces.

Use `--verify` for CPU reference checks after execution. Topic 63 compares
sorted values and topic 64 checks sums per counter to allow atomic reordering.
Topic 70 allows two UNORM steps of RGB blending error and reports a checksum
for comparing bursts on the same device. Topic 72 uses opaque solid 4×4
blocks, including ASTC void-extent blocks. The reference decodes each format
before filtering and allows one UNORM step for linear interpolation. These
patterns cover a subset of the available encodings.

Topic 62 and the ballot variants of 63 need Vulkan 1.1 compute subgroups.
Topic 62 also checks local size limits. The texel variants of 65 require
RGBA32_UINT buffer views. Topic 69 requires D32 uploads. Topic 72 checks
compression, sampling and filter support per case. Unsupported cases exit
with code 77. Add `--require-all` to fail the run on any skip.

## P5 simulator workloads

The [P5 plan](plan.md#p5-跨幀延遲與資料重用) adds **106 fixed cases**.
Start with the 30 cases from topics 73, 74, 77 and 84. Use a fresh output
directory for each run. The Python runner prints the commands unless you
pass `--run`.

```sh
./build/vk-microbench --list-p5
./build/vk-microbench --test p5 --op 74-ps-image-history --json feedback.json
python3 tools/p5.py --id 73 --id 74 --id 77 --id 84 --run --out p5-first
python3 tools/p5.py --id 75 --id 76 --run --out p5-traces
python3 tools/p5.py --run --verify --require-all --out p5-checks
```

| ID | Cases | Controlled workload |
|---|---:|---|
| 73 | 8 | Run 32 uniform frames or spike VS, PS or CS at frame 8. Keep 1,152 iterations per stage across the batch. Compare free and serialized schedules. |
| 74 | 8 | Draw into an image, read it in CS, and consume that history in the next VS or PS for 16 frames. Independently replace either input with a prefilled equivalent. |
| 75 | 6 | Only draw 2, 5 or 8 reads the preceding CS output in PS. Move the barrier from before draw 1 to just before the consumer. |
| 76 | 8 | Two dispatches supply VS and PS for one draw. Vary producer order, work split and the first barrier's position. |
| 77 | 4 | Distribute 4,096 integer updates per group uniformly or assign long loops to a contiguous, even or shuffled half of the lanes. |
| 78 | 6 | Sum 64 or 256 words per group using two shared reduction trees or subgroup subtotals. |
| 79 | 6 | Vary lookahead from 1 to 32 loads while consuming the same 64 values per invocation in order. Inspect the final ISA and spills. |
| 80 | 9 | Transpose a 1024² uint matrix with 8/16/32-wide tiles directly, via shared memory or with one padding column. |
| 81 | 9 | Traverse two disjoint shuffled rings in AAB, ABA or BAA order. Each ring occupies 64 KiB, 512 KiB or 4 MiB. |
| 82 | 4 | Give each invocation its own atomic counter. Vary spacing within the group while covering all 4,096 counters. |
| 83 | 6 | A second CS reads a newly written buffer or an equivalent prefilled copy with the same barrier on the producer output. |
| 84 | 10 | Probe 256 or 4,096 blocks twice. After reading byte offset 0, read at offset 0/4/16/32/64 in the same 128-byte block. |
| 85 | 4 | Draw 256 squares using 16 or 64 bytes of attributes per instance or repeated per vertex. |
| 86 | 6 | Rewrite a 128² rectangle at three offsets. Compare a full render area with one matching the scissor. |
| 87 | 6 | Apply a 4× MSAA mask of 1, 5 or 15 in the pipeline or in PS. Check all four samples individually. |
| 88 | 6 | Fetch 65,536 texels from a 16-layer array or an atlas, selecting layers by block, row or column. |

Capture externally without `--verify`. Use the zero-based `workload_submit`
and `workload_submits` to exclude initialization and readback. All cases
use fixed work without calibration or timestamp queries. For functional
checks, `--verify` compares against CPU results after the batch. Topic 74
always prepares both copies and checks every frame. Topic 87 adds a
verification pass using a multisample sampler without resolving the image.
The subgroup variants of 78 need Vulkan 1.1 compute subgroup arithmetic.
Topic 87 needs sampled 4× RGBA8 color attachments. Unsupported cases return
77 and are reported as skips. Use `--require-all` to fail on any skip.

### Analyze P5 simulator traces

Topics 73–76 add command roles and inputs to `command_map`. An input's
`producer` is its zero-based index in the entire map, or null for setup
data. For topics 81, 83 and 84 use the `phase` on each dispatch to isolate
the second access. The manifest describes the workload. Export issue
intervals and completion events from the simulator.

For topic 73, combine the uniform and spike runs for the **same schedule**
in the [issue and completion CSVs](#analyze-simulator-issue-intervals).
Here the uniform run has `run_id` equal to `uniform`. Include completion
records for both commands of each frame.

```sh
python3 tools/overlap_cycles.py issues73.csv --deltas 1,2,4 --reference uniform \
  --completions commands73.csv --summary spike.json > overlap73.csv
```

The `in_order` list retains frame order. Each frame becomes deliverable
at the maximum completion time through that frame. `in_order_wait_cycles`
measures the delay due to earlier frames. With `--reference`, the tool
aligns both runs at frame 7 and reports signed `delay_vs_reference_cycles`,
`last_delayed_frame` and `still_behind` at the end of the batch.

For topics 75 and 76, add `command_buffer_id` and `command_index` to each
issue row. Match these and the submit and frame IDs to the manifest.

```sh
python3 tools/command_cycles.py p5-traces/75-draw5-late.json issues75.csv > pairs75.csv
python3 tools/command_cycles.py p5-traces/76-vs-first-skew-early.json issues76.csv > pairs76.csv
```

Each row compares one CS with one draw stage. `reads_dispatch` marks a
direct dependency. In topic 75 the extra `before_consumer` row intersects
CS with the union of all preceding PS intervals. Missing identifiers or
unobserved stages yield N/A. Zero overlap requires observed activity on
both sides.

## P6 ray tracing workloads

The [P6 plan](plan.md#p6-ray-tracing) adds **31 fixed cases** for the ray
traversal path. Each trace casts 256×256 rays in one compute dispatch or
one ray pipeline launch. `94-animated` runs eight rounds. All other cases
trace once. Capture externally without `--verify`. The zero-based
`workload_submit` skips uploads and setup builds. The workload always
occupies one submit. Use `--verify` separately to read the results back
and compare each round with its analytic CPU reference.

```sh
./build/vk-microbench --list-p6
./build/vk-microbench --test p6 --op 90-random --json random.json
python3 tools/p6.py --id 89 --id 90 --run --out p6-first
python3 tools/p6.py --run --verify --require-all --out p6-checks
```

| ID | Cases | Controlled workload |
|---|---:|---|
| 89 | 4 | Coherent primary rays against a grid plane of 512 to 524,288 triangles. |
| 90 | 4 | Coherent, jittered-origin, random-direction and bounce-like rays at a fixed scene and ray count. |
| 91 | 4 | Closest-hit vs terminate-on-first-hit traversal, hit-heavy vs quarter-coverage scenes. |
| 92 | 4 | Opaque geometry vs alpha-tested candidates accepted at 75/50/25% density in the ray query loop. |
| 93 | 4 | 1 to 4,096 TLAS instances of one BLAS at a fixed total of 8,192 triangles. |
| 94 | 4 | BLAS/TLAS build, rebuild, single update, and 8 animated update+trace rounds inside the capture window. |
| 95 | 3 | The same scene and rays via compute ray query, the ray pipeline, and the pipeline with an any-hit alpha test. |
| 96 | 4 | Grid, clustered, long-thin and overlapping-triangle layouts at a fixed 8,192 triangles. |

Topics 92 and 95 translate the plane by -1/4096 on X, including the
opaque controls. This keeps rays off shared triangle edges. At 25%, 50%
and 75% density the expected hit counts are 16,185, 32,891 and 49,626.
Verification checks both the hit count and the number of per-ray hit/miss
disagreements against the original tolerance of 16.

Topic 94 rebuilds the existing BLAS and TLAS in `94-rebuild`. Both update
cases refit the BLAS and then the TLAS after moving vertices. The manifest
counts BLAS updates in `updates_in_window` and TLAS updates in
`tlas_updates_in_window`. `dispatches` counts ray queries and
`animation_dispatches` counts vertex updates in the same window.
In verification mode, each animated round writes to its own output range.
A single readback after the workload checks hit distances for all eight rounds.

P6 needs Vulkan 1.2 with `VK_KHR_acceleration_structure` and
`VK_KHR_ray_query`. Topic 95 pipeline cases also need
`VK_KHR_ray_tracing_pipeline`. Unsupported cases return 77. Use
`--require-all` to fail on any skip. Check both Vulkan validation and
synchronization validation alongside the CPU reference. Mesa 26.2.2
Lavapipe provides a software functional check. Verify on the target RT
hardware or simulator before interpreting simulator cycle counts.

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
