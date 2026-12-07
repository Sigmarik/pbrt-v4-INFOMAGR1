# pbrt-v4 for INFOMAGR: Usage and Development Guide

## 1. What this repository is

- **Base:** an unmodified fork of [pbrt-v4](https://github.com/mmp/pbrt-v4) (Pharr, Jakob & Humphreys, *Physically Based Rendering*, 4th ed.).
  - `origin`: `Sigmarik/pbrt-v4-INFOMAGR1`
  - `upstream`: `mmp/pbrt-v4`
- **Branches:** `master` mirrors upstream. `dev/bvh` is the working branch and is currently identical to `master`, so no course code has been written yet.
- **Goal (inferred from the repo and branch names):** a project for INFOMAGR (*Advanced Graphics*) about **BVH acceleration structures**. You implement or improve ray/scene intersection in pbrt's CPU renderer, then measure the result: build time, traversal cost and render time.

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

```powershell
git checkout dev/bvh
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

## 5. Developing a new or modified BVH

### Option A: modify `BVHAggregate` in place
This is the simplest option for experiments such as a different SAH binning, a different leaf size, node layout or traversal order. Edit `buildRecursive`, `flattenBVH`, `Intersect` and `IntersectP` in `aggregates.cpp`. Keep the upstream version reachable on `master` so you can compare against it.

### Option B: add a new aggregate type (recommended for an assignment)
This lets you switch between the original and your version from the scene file or the command line, which makes side-by-side benchmarks easy.

1. **Declare it** in `src/pbrt/cpu/aggregates.h`:
   ```cpp
   class MyBVHAggregate {
     public:
       static MyBVHAggregate *Create(std::vector<Primitive> prims,
                                     const ParameterDictionary &parameters);
       Bounds3f Bounds() const;
       pstd::optional<ShapeIntersection> Intersect(const Ray &ray, Float tMax) const;
       bool IntersectP(const Ray &ray, Float tMax) const;
     private:
       std::vector<Primitive> primitives;
       // your nodes ...
   };
   ```
   You can also put it in new files such as `src/pbrt/cpu/mybvh.h/.cpp`. In that case, add both files to the `PBRT_SOURCE` and `PBRT_HEADERS` lists in `CMakeLists.txt`, next to `src/pbrt/cpu/aggregates.cpp` (~l.593 and ~l.600).
2. **Register it in the tagged pointer** in `src/pbrt/cpu/primitive.h`:
   ```cpp
   class MyBVHAggregate;   // forward declaration
   class Primitive : public TaggedPointer<SimplePrimitive, GeometricPrimitive,
       TransformedPrimitive, AnimatedPrimitive, BVHAggregate, KdTreeAggregate,
       MyBVHAggregate> { ... };
   ```
   Make sure `primitive.cpp` includes the header that defines it, so the dispatch lambdas compile.
3. **Hook it into the factory** in `CreateAccelerator` at the end of `aggregates.cpp`:
   ```cpp
   else if (name == "mybvh")
       accel = MyBVHAggregate::Create(std::move(prims), parameters);
   ```
4. **Add statistics** in the same style as the existing BVH, so `--stats` reports them:
   ```cpp
   STAT_COUNTER("MyBVH/Leaf nodes", myLeafNodes);
   STAT_PIXEL_COUNTER("MyBVH/Nodes visited", myNodesVisited);
   STAT_MEMORY_COUNTER("Memory/MyBVH", myTreeBytes);
   ```
5. **Select it** in a scene with `Accelerator "mybvh"`. To test against many scenes without editing them, add a temporary command-line override in `src/pbrt/cmd/pbrt.cpp` and `options.h`, or keep small wrapper `.pbrt` files that set `Accelerator` and then `Include` the original scene's world block.

### Things to respect in an aggregate
- `Intersect(ray, tMax)` must return the **closest** hit with `t < tMax`. Shrink `tMax` as hits are found.
- `IntersectP` is for shadow rays and may return at the **first** hit.
- Precompute `invDir` and `dirIsNeg` once per ray. pbrt's `Bounds3::IntersectP(o, tMax, invDir, dirIsNeg)` is a robust slab test that you can reuse.
- Build time is measured too. pbrt builds in parallel using `ParallelFor` and `ThreadLocal<Allocator>`. Follow that pattern or document why your build is serial.
- Instancing: `TransformedPrimitive` wraps a nested aggregate, so your BVH can end up as **both** a top-level and a bottom-level structure. Make sure `Bounds()` is correct.
- Data-layout tricks such as 32-byte nodes and children stored next to each other live in `LinearBVHNode`, which is aligned to 32 bytes. Cache behaviour shows up directly in render time.

### Tests
Add a test, for example in `src/pbrt/cpu/aggregates_test.cpp` (and add it to `PBRT_TEST_SOURCE` in `CMakeLists.txt`). A good test builds both `BVHAggregate` and your aggregate over random triangles or spheres, shoots many random rays, and checks that the hit `t` values match. Run:

```powershell
.\build\Release\pbrt_test.exe --test-filter "*BVH*"
```

`integrators_test.cpp` shows how to build primitives and an aggregate by hand.

## 6. Benchmarking workflow

1. Pick 3–5 scenes from `pbrt-v4-scenes` with different characteristics: a few big meshes (`killeroos`, `dragon`), many instances (`landscape`, `ecosys`) and a scene with large and small triangles mixed together (`sanmiguel`, `bistro`).
2. Use the same build, `--seed`, `--spp` and `--nthreads` for every configuration.
3. Record from `--stats`: BVH build time, nodes, memory, *nodes visited per pixel* and total render time. Run each configuration several times and report the median.
4. Check correctness with `imgtool diff` against the `"bvh" "sah"` reference.
5. Use `--pixelstats` to make traversal heat maps for the report.

## 7. Git workflow

- Do the work on `dev/bvh` or feature branches off it. Keep `master` equal to upstream.
- Pull in upstream fixes:
  ```powershell
  git fetch upstream
  ```
  ```powershell
  git checkout master; git merge upstream/master; git checkout dev/bvh; git merge master
  ```
- Never commit build folders or rendered images. `*build*/` is already ignored. Add `*.exr` and `*.png` outputs to `.gitignore` if you render inside the repo.

## 8. References
- PBRT 4th ed., Chapter 7 "Primitives and Intersection Acceleration": https://pbr-book.org/4ed/Primitives_and_Intersection_Acceleration
- Upstream README in this repo (`README.md`): general build notes, GPU build and scene-file conventions.
- pbrt-v4 scene file format: https://pbrt.org/fileformat-v4
