# vk-microbench

Vulkan 1.0 micro-benchmark for three hardware-unit rates, each isolated:

- **triangle rate** (Mtri/s): tiny triangles on a grid, trivial shaders,
  no depth/blend. Sweep: topology `list` (3 verts/tri) vs `strip`
  (1 vert/tri), triangle size 1/2/4/8/16 px.
- **pixel fill rate** (Gpix/s): fullscreen-triangle overdraw, trivial FS.
  Sweep: RGBA8, RGBA16F, MSAA4, depth on, blend on.
- **texel fill rate** (Gtexel/s): fullscreen quad, FS does N dependent
  `textureLod` per pixel. Sweep: nearest, linear, texture 256/1024/4096.

Method: offscreen render target, no present; GPU timestamp queries around
the draws; draw count auto-calibrated to ~200 ms per repeat; median of
5 repeats. Workload per pass is fixed and reported, so a recording
(PVRCarbon / MTKCarbon / RenderDoc / gfxreconstruct) of one pass is a
clean single-unit workload for a simulator.

## Build

Needs Vulkan headers + loader only (SPIR-V is embedded; GLSL sources in
`shaders/`, regenerate with `./regen_shaders.sh` if you change them).

```sh
cmake -B build && cmake --build build
# or single file:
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

## Reading the numbers

- Triangle rate at 1-2 px with `strip` approaches geometry/setup limit;
  as size grows it becomes raster/fill limited. `list` vs `strip` gap
  shows vertex-processing cost.
- Pixel fill: RGBA8 vs RGBA16F shows ROP vs bandwidth; MSAA4 counts
  samples; depth/blend variants show those units' cost. On tile-based
  GPUs the RT stays in tile memory, so numbers can exceed DRAM-bound
  expectations - that is the point of isolating the unit.
- Texel: nearest vs linear shows filtering cost; 256 vs 4096 texture
  shows cache residency. Samples are dependent (address chains), so
  this measures sustained throughput, not just issue rate.

Caveats: trivial shaders mean the shader core is mostly idle by design.
Clock throttling on mobile parts will show up across repeats; use
`--target-ms` shorter and watch repeat spread if that matters.
