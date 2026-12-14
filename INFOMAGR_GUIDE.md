# pbrt-v4 for INFOMAGR: Usage and Development Guide

## 1. What this repository is

- **Base:** an unmodified fork of [pbrt-v4](https://github.com/mmp/pbrt-v4) (Pharr, Jakob & Humphreys, *Physically Based Rendering*, 4th ed.)

pbrt already has a full BVH implementation, so it serves as the baseline and the test harness:

| Where | What |
|---|---|
| `src/pbrt/cpu/aggregates.h/.cpp` | `BVHAggregate` (SAH / HLBVH / Middle / EqualCounts builds, flattened `LinearBVHNode` traversal) and `KdTreeAggregate`. **This is where most of the work goes.** |
| `src/pbrt/cpu/primitive.h/.cpp` | `Primitive` is a `TaggedPointer` over all primitive and aggregate types. Calls to `Intersect`, `IntersectP` and `Bounds` are dispatched statically, with no virtual functions. |
| `src/pbrt/scene.cpp` (`BasicScene::CreateAggregate`, ~l.1352) | Turns the parsed shapes into primitives and calls `CreateAccelerator(name, prims, params)`. |
| `src/pbrt/cpu/render.cpp` | Entry point of the CPU renderer. It builds the aggregate and runs the integrator. |
| `src/pbrt/cpu/integrators.*` | The integrators (`path`, `volpath`, `bdpt`, …). They only call `aggregate.Intersect/IntersectP`. |
| `src/pbrt/shapes.*` | Triangle, bilinear patch, sphere, curve and other intersection routines that run at the leaves. |
| `src/pbrt/util/stats.h` | Stats macros (`STAT_COUNTER`, `STAT_PIXEL_COUNTER`, `STAT_RATIO`, `STAT_MEMORY_COUNTER`). |
| `src/pbrt/cpu/integrators_test.cpp` | Existing tests that build a `BVHAggregate` by hand. Use it as a template for your own tests. |
| `src/pbrt/gpu/`, `src/pbrt/wavefront/` | GPU path, which uses OptiX's own BVH, not yours. You can ignore it for BVH work. |
| `src/ext/` | Third-party code as git submodules. Do not edit. |

## 2. Getting the code

```powershell
git clone --recursive https://github.com/Sigmarik/pbrt-v4-INFOMAGR1.git
```

If you cloned without `--recursive`, or after you pull changes to submodules:

```powershell
git submodule update --init --recursive
```

You will also want test scenes:

```powershell
git clone https://github.com/mmp/pbrt-v4-scenes.git ..\pbrt-v4-scenes
```

## 3. Building (Windows, this machine)

Requirements: CMake (installed at `C:\Program Files\CMake`), Visual Studio with the *Desktop development with C++* workload (installed), and Git. Leave GPU support off. It needs OptiX and is not relevant to CPU BVH work.

Configure once. The `.gitignore` already ignores any `*build*/` folder:

```powershell
cmake -S . -B build -DPBRT_USE_PREGENERATED_RGB_TO_SPECTRUM_TABLES=ON
```

Build in Release for timing, and in RelWithDebInfo or Debug for debugging:

```powershell
cmake --build build --config Release --parallel
```

The executables land in `build\Release\`:

- `pbrt.exe`: the renderer
- `pbrt_test.exe`: unit tests (GoogleTest)
- `imgtool.exe`: image diff, convert and inspect
- `plytool.exe`: PLY mesh utilities

You can also open `build\PBRT-V4.sln` in Visual Studio, set `pbrt_exe` as the startup project and put scene arguments under *Debugging → Command Arguments*.

Useful CMake options (`-D…=ON/OFF`):

- `PBRT_BUILD_NATIVE_EXECUTABLE` (default ON): compiles with `-march=native` or the AVX equivalent. Keep it ON for benchmarks.
- `PBRT_FLOAT_AS_DOUBLE`: use 64-bit floats.
- `PBRT_DBG_LOGGING`: very verbose debug logging.

> **Note:** the `Primitive` dispatch generates a lot of template code, so the first build takes several minutes. After that, rebuilds only recompile what changed, and editing `aggregates.cpp` is quick.

## 4. Running

```powershell
.\build\Release\pbrt.exe ..\pbrt-v4-scenes\killeroos\killeroo-simple.pbrt --outfile out.exr --stats
```
You can also render every scene used in the report using `render_everything.ipynb` and run it using python. Don't forget to also install necessary pip packages for it to work correctly.

Flags that matter most when benchmarking:

| Flag | Purpose |
|---|---|
| `--stats` | Prints statistics at the end: **BVH interior/leaf nodes, primitives per leaf, BVH memory, nodes visited per pixel**, ray counts and timings. This is your main measuring tool. |
| `--pixelstats` | Writes per-pixel statistic images. `BVH/Nodes visited` is a `STAT_PIXEL_COUNTER`, so you get a traversal-cost heat map for free. |
| `--spp <n>` / `--quick` | Lower sample counts for fast iteration. |
| `--nthreads 1` | Deterministic, single-threaded runs for profiling and debugging. |
| `--seed <n>` | Fixed RNG seed for reproducible comparisons. |
| `--outfile <f>` | Output image (`.exr`, `.png`, …). |
| `--pixel x,y` / `--cropwindow` | Render a single pixel or a sub-region, which is handy when debugging traversal. |
| `--log-level verbose` | Prints build timings and other details. |

### Choosing the accelerator from a scene file

Put the `Accelerator` directive in the scene **before `WorldBegin`**:

```
Accelerator "bvh"
    "string splitmethod" "sah"      # "sah" | "hlbvh" | "middle" | "equal"
    "integer maxnodeprims" 4

# or
Accelerator "kdtree"
    "integer intersectcost" 5 "integer traversalcost" 1
    "float emptybonus" 0.5 "integer maxprims" 1 "integer maxdepth" -1
```

The default is `"bvh"` with SAH and `maxnodeprims 4`.

### Comparing images

```powershell
.\build\Release\imgtool.exe diff --reference baseline.exr out.exr
```

Use this to check that a new BVH produces **the same image** as the reference BVH. Intersection results must not change; only speed should.

## 85 References
- PBRT 4th ed., Chapter 7 "Primitives and Intersection Acceleration": https://pbr-book.org/4ed/Primitives_and_Intersection_Acceleration
- Upstream README in this repo (`README.md`): general build notes, GPU build and scene-file conventions.
- pbrt-v4 scene file format: https://pbrt.org/fileformat-v4
