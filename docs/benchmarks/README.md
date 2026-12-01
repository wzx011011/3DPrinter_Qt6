# OWzx Slicer 4-Way Performance Benchmark & Comparison Dashboard

> **Interactive Dashboard**: Open [`docs/benchmarks/index.html`](index.html) locally or on GitHub Pages for the zero-CDN interactive 4-Way comparator (OWzx vs OrcaSlicer vs Bambu Studio vs Creality Print), 8 progress-bar stage breakdown, and live Metal showcase gallery.
> 
> **Zero-Fabrication Contract**: Every OWzx number is **measured directly from runnable binaries** (`PerfBench` + live GUI probes). Competitor cells (`OrcaSlicer` / `Bambu Studio` / `Creality Print`) remain transparently **Pending** until `--orca-bin`, `--bambu-bin`, or `--creality-bin` is executed on a host with those slicers installed.

## 1. Measurement Environment

| Field | Value |
|---|---|
| Timestamp (UTC) | `2026-12-01T16:06:08Z` |
| Git Revision | `a46eda09` (`main`) |
| OS / Arch | macOS 27.0 (`arm64`) |
| CPU | Apple M6 (12 logical cores) |
| Memory / GPU | 16.0 GB RAM / Apple M6 |
| OWzx Build | `Release` |
| OrcaSlicer (欧卡) | *Not installed on this host — pass `--orca-bin` to run same-machine comparison* |
| Bambu Studio (拓竹) | *Not installed on this host — pass `--bambu-bin` to run same-machine comparison* |
| Creality Print (创想三维) | *Not installed on this host — pass `--creality-bin` to run same-machine comparison* |

## 2. Representative 7-Scenario Benchmark Suite

| Key | Scenario / Model | Source | Scale & Stress Profile | Covered Progress-Bar Stages |
|---|---|---|---|---|
| `400k` | **400k Sphere** (`bench_sphere_400k.stl`) | Deterministic generator | 400k tris, Ø100 mm balanced baseline (Pre-Opt delta anchor) | All 8 stages (`5%`–`80%`) + Preview Parse + O(1) Recolor |
| `orca_real` | **Orca Mascot** (`OrcaSliced.3mf`, 3.0 MB) | **Upstream OrcaSlicer repo** | Real multi-part, multi-extruder organic curves (`30+` parts, 3 extruders) | `15% Walls`, `25%/35% Infill`, `70% Skirt`, `80% G-code` |
| `tower` | **Overhang Tower** (`bench_overhang_tower.stl`) | Deterministic generator | 230,400 tris, 200 stepped overhang bridges (`enable_support=true`) | **`50% Generating support`** + `80% Generating G-code` |
| `jumbo` | **Jumbo 196mm Block** (`bench_jumbo_200mm.stl`) | Deterministic generator | `196×196×96 mm` full-bed architectural volume, **480 layers @ 0.2mm** | `25% Infill regions`, `35% Infill toolpath`, `70% Skirt & brim`, `80% G-code` |
| `grid` | **20x100k Island Grid** (`bench_grid_20x100k.stl`) | Deterministic generator | 20 disjoint `100k` shells (`2M` tris spread across full bed) | `5% Slicing mesh`, `15% Walls`, `75% Optimizing toolpath`, SAH BVH |
| `5m` | **5M Ultra-Dense Sphere** (`bench_sphere_5m.stl`) | Deterministic generator | `5M` tris (`238 MB` STL) geometry load, expand, BVH & Metal orbit | `mmap`+TBB STL load, chunked GPU instancing, 60 FPS Metal orbit |
| `multiplate` | **4-Plate Batch** (`bench_multiplate_4x.3mf`) | Built & exported by `PerfBench` | Plate 0 `400k` + Plate 1 `tower` + Plate 2 `OrcaSliced` + Plate 3 `grid` | `startSliceAllPlates` pipelined batch slicing + 4-plate preview load |

## 3. 4-Way Architecture Advantage Matrix

| Capability | OrcaSlicer / Bambu Studio / Creality Print (`wxWidgets + OpenGL 3.2`) | OWzx Slicer (`Qt 6.12 + QML + QRhi`) | Shipped Status (P1–P5) |
|---|---|---|---|
| **Graphics API & Mesh Pipeline** | OpenGL 3.2 Core (deprecated on macOS; higher driver overhead on Windows) | **QRhi Native** (`Metal` / `D3D11` & `D3D12` / `Vulkan`), per-chunk GPU cache, frustum-culled hardware instancing, Studio PBR & soft ground shadow, interactive spatial LOD1 | **Shipped (P2)**: 59.2 FPS 5M-triangle Metal orbit, 0.25 ms p50 frame pacing |
| **G-code Preview & Threading** | Coupled CPU tube extrusion + GL canvas thread rebuilds | Dedicated **Qt Quick Render Thread**, `mmap` G-code parser, **32B/seg GPU-instanced preview** (`gcode_instanced`), O(1) UBO LUT recolor | **Shipped (P1)**: 22.9x faster parse, O(1) 14.1 us mode recolor |
| **3D Picking & Fast Import** | Per-volume `MeshRaycaster` AABB tree + single-threaded STL parse | **Parallel Binned-SAH BVH** (`PickingRaycaster`, 3.2 us/ray) + async prewarm + `mmap`/TBB 64-bucket binary STL loader & O(1) bed centering | **Shipped (P4)**: 15.35x faster 5M import+expand+BVH, zero hover UI freeze |
| **UI / HiDPI & Cold Startup** | wxWidgets CPU paint + partial WebView | **100% Native GPU-composited QML** + on-demand lazy dialogs (`CxDialogHost`) + native platform monospace font | **Shipped (P3)**: 1074.1 ms cold start to first frame, zero startup warnings |
| **Slicing Engine & Multi-Plate** | Upstream `libslic3r` sequential plate slicing | Upstream `libslic3r` parity (uncontended internal TBB) + **30 Hz UI progress throttling** + **pipelined multi-plate batch slicing** (`startSliceAllPlates`) | **Shipped (P5)**: bit-identical G-code parity across all plates |

## 4. 4-Way Executive Scorecard (14 Full-Pipeline KPIs)

| KPI | OWzx (P1–P5 Now) | OWzx (Pre-Opt) | Delta vs Pre-Opt | OrcaSlicer (欧卡) | Bambu Studio (拓竹) | Creality Print (创想三维) |
|---|---:|---:|---|---:|---:|---:|
| **400k Preview Parse** (Slice → Interactive) | 33.0 ms | 756.0 ms | **-95.6% (22.91x faster)** | *GUI interactive* | *GUI interactive* | *GUI interactive* |
| **400k View-Mode Recolor (avg)** | 14.1 us | 5.01 ms | **-99.7% (355.53x faster)** | *CPU recolor* | *CPU recolor* | *CPU recolor* |
| **400k Preview RSS Delta** | 7.0 MiB | 113.5 MiB | **-93.9% (16.29x faster)** | *CPU VBO* | *CPU VBO* | *CPU VBO* |
| **400k Total Slice Time** | 565.0 ms | 587.0 ms | **-3.7% (1.04x faster)** | Pending (`--orca-bin`) | Pending (`--bambu-bin`) | Pending (`--creality-bin`) |
| **Orca Mascot (Real 3MF) Total Slice** | 2,071 ms (2.07s) | — | New baseline | Pending (`--orca-bin`) | Pending (`--bambu-bin`) | Pending (`--creality-bin`) |
| **Orca Mascot Preview Parse** | 64.0 ms | — | GPU instanced | — | — | — |
| **Overhang Tower Total Slice** (Supports) | 1,348 ms (1.35s) | 1,398 ms (1.40s) | **-3.6% (1.04x faster)** | Pending (`--orca-bin`) | Pending (`--bambu-bin`) | Pending (`--creality-bin`) |
| **Jumbo 196mm (480 Layers) Total Slice** | 1,639 ms (1.64s) | — | Full-bed 480-layer infill | Pending (`--orca-bin`) | Pending (`--bambu-bin`) | Pending (`--creality-bin`) |
| **Jumbo 196mm Preview Parse** | 293.0 ms | — | GPU instanced | — | — | — |
| **20x100k Grid Total Slice** (2M Tris) | 2,410 ms (2.41s) | 2,366 ms (2.37s) | +1.9% | Pending (`--orca-bin`) | Pending (`--bambu-bin`) | Pending (`--creality-bin`) |
| **4-Plate Batch Slice** (`bench_multiplate_4x.3mf`) | 6,640 ms (6.64s) | — | Pipelined batch | Pending (`--orca-bin`) | Pending (`--bambu-bin`) | Pending (`--creality-bin`) |
| **5M STL Import + Expand + SAH BVH** | 648.0 ms | 9,944 ms (9.94s) | **-93.5% (15.35x faster)** | Pending (`--orca-bin`) | Pending (`--bambu-bin`) | Pending (`--creality-bin`) |
| **5M Expand RSS Footprint** | 913.1 MiB | 2018.2 MiB | **-54.8% (2.21x faster)** | — | — | — |
| **5M Orbit Pacing & Cold Startup** | **59.2 FPS** (p50=0.25 ms, p95=0.38 ms, RSS=1406.4 MiB) / 1,074 ms (1.07s) (RSS 369.9 MiB) | 5,036 ms (Win startup ref) | 60 FPS Metal / Zero warnings | *GUI interactive* | *GUI interactive* | *GUI interactive* |

## 5. 4-Way Slicing Progress-Bar Stages Breakdown (`5% → 80%`)

Mapped identically to the **8 user-visible bottom progress-bar slicing phases** shared by `libslic3r` across OWzx Slicer, OrcaSlicer, Bambu Studio, and Creality Print:

### 400k Sphere — Total Slice: 565.0 ms · Preview Parse: 33.0 ms

| Progress % | Slicing Stage (进度条阶段) | OWzx Slicer (Share) | OrcaSlicer (欧卡) | Bambu Studio (拓竹) | Creality Print (创想三维) |
|---:|---|---:|---:|---:|---:|
| `5%` | **Slicing mesh** (网格分层) | 70 ms (13.4%) | *Pending* | *Pending* | *Pending* |
| `15%` | **Generating walls** (生成内外墙) | 87 ms (16.6%) | *Pending* | *Pending* | *Pending* |
| `25%` | **Generating infill regions** (生成填充区域) | 35 ms (6.7%) | *Pending* | *Pending* | *Pending* |
| `35%` | **Generating infill toolpath** (生成填充路径) | 94 ms (17.9%) | *Pending* | *Pending* | *Pending* |
| `50%` | **Generating support** (生成支撑) | 4 ms (0.8%) | *Pending* | *Pending* | *Pending* |
| `70%` | **Generating skirt & brim** (生成裙边和底边) | 2 ms (0.4%) | *Pending* | *Pending* | *Pending* |
| `75%` | **Optimizing toolpath** (优化路径) | 3 ms (0.6%) | *Pending* | *Pending* | *Pending* |
| `80%` | **Generating G-code** (生成 G-code) | 229 ms (43.7%) | *Pending* | *Pending* | *Pending* |
| `100%` | **Total Slice / Preview Parse** | **565.0 ms** / 33.0 ms | Pending (`--orca-bin`) | Pending (`--bambu-bin`) | Pending (`--creality-bin`) |

### Orca Mascot (Real 3MF) — Total Slice: 2,071 ms (2.07s) · Preview Parse: 64.0 ms

| Progress % | Slicing Stage (进度条阶段) | OWzx Slicer (Share) | OrcaSlicer (欧卡) | Bambu Studio (拓竹) | Creality Print (创想三维) |
|---:|---|---:|---:|---:|---:|
| `5%` | **Slicing mesh** (网格分层) | 70 ms (3.4%) | *Pending* | *Pending* | *Pending* |
| `15%` | **Generating walls** (生成内外墙) | 157 ms (7.7%) | *Pending* | *Pending* | *Pending* |
| `25%` | **Generating infill regions** (生成填充区域) | 37 ms (1.8%) | *Pending* | *Pending* | *Pending* |
| `35%` | **Generating infill toolpath** (生成填充路径) | 368 ms (18.1%) | *Pending* | *Pending* | *Pending* |
| `50%` | **Generating support** (生成支撑) | 14 ms (0.7%) | *Pending* | *Pending* | *Pending* |
| `70%` | **Generating skirt & brim** (生成裙边和底边) | 1 ms (0.0%) | *Pending* | *Pending* | *Pending* |
| `75%` | **Optimizing toolpath** (优化路径) | 42 ms (2.1%) | *Pending* | *Pending* | *Pending* |
| `80%` | **Generating G-code** (生成 G-code) | 1,342 ms (66.1%) | *Pending* | *Pending* | *Pending* |
| `100%` | **Total Slice / Preview Parse** | **2,071 ms (2.07s)** / 64.0 ms | Pending (`--orca-bin`) | Pending (`--bambu-bin`) | Pending (`--creality-bin`) |

### Overhang Tower — Total Slice: 1,348 ms (1.35s) · Preview Parse: 65.0 ms

| Progress % | Slicing Stage (进度条阶段) | OWzx Slicer (Share) | OrcaSlicer (欧卡) | Bambu Studio (拓竹) | Creality Print (创想三维) |
|---:|---|---:|---:|---:|---:|
| `5%` | **Slicing mesh** (网格分层) | 19 ms (1.5%) | *Pending* | *Pending* | *Pending* |
| `15%` | **Generating walls** (生成内外墙) | 2 ms (0.2%) | *Pending* | *Pending* | *Pending* |
| `25%` | **Generating infill regions** (生成填充区域) | 3 ms (0.2%) | *Pending* | *Pending* | *Pending* |
| `35%` | **Generating infill toolpath** (生成填充路径) | 14 ms (1.1%) | *Pending* | *Pending* | *Pending* |
| `50%` | **Generating support** (生成支撑) | 241 ms (18.5%) | *Pending* | *Pending* | *Pending* |
| `70%` | **Generating skirt & brim** (生成裙边和底边) | 6 ms (0.5%) | *Pending* | *Pending* | *Pending* |
| `75%` | **Optimizing toolpath** (优化路径) | 4 ms (0.3%) | *Pending* | *Pending* | *Pending* |
| `80%` | **Generating G-code** (生成 G-code) | 1,015 ms (77.8%) | *Pending* | *Pending* | *Pending* |
| `100%` | **Total Slice / Preview Parse** | **1,348 ms (1.35s)** / 65.0 ms | Pending (`--orca-bin`) | Pending (`--bambu-bin`) | Pending (`--creality-bin`) |

### Jumbo 196mm (480 Layers) — Total Slice: 1,639 ms (1.64s) · Preview Parse: 293.0 ms

| Progress % | Slicing Stage (进度条阶段) | OWzx Slicer (Share) | OrcaSlicer (欧卡) | Bambu Studio (拓竹) | Creality Print (创想三维) |
|---:|---|---:|---:|---:|---:|
| `5%` | **Slicing mesh** (网格分层) | 6 ms (0.4%) | *Pending* | *Pending* | *Pending* |
| `15%` | **Generating walls** (生成内外墙) | 3 ms (0.2%) | *Pending* | *Pending* | *Pending* |
| `25%` | **Generating infill regions** (生成填充区域) | 43 ms (2.9%) | *Pending* | *Pending* | *Pending* |
| `35%` | **Generating infill toolpath** (生成填充路径) | 76 ms (5.1%) | *Pending* | *Pending* | *Pending* |
| `50%` | **Generating support** (生成支撑) | 1 ms (0.1%) | *Pending* | *Pending* | *Pending* |
| `70%` | **Generating skirt & brim** (生成裙边和底边) | 1 ms (0.1%) | *Pending* | *Pending* | *Pending* |
| `75%` | **Optimizing toolpath** (优化路径) | 27 ms (1.8%) | *Pending* | *Pending* | *Pending* |
| `80%` | **Generating G-code** (生成 G-code) | 1,324 ms (89.4%) | *Pending* | *Pending* | *Pending* |
| `100%` | **Total Slice / Preview Parse** | **1,639 ms (1.64s)** / 293.0 ms | Pending (`--orca-bin`) | Pending (`--bambu-bin`) | Pending (`--creality-bin`) |

### 20x100k Grid — Total Slice: 2,410 ms (2.41s) · Preview Parse: 76.0 ms

| Progress % | Slicing Stage (进度条阶段) | OWzx Slicer (Share) | OrcaSlicer (欧卡) | Bambu Studio (拓竹) | Creality Print (创想三维) |
|---:|---|---:|---:|---:|---:|
| `5%` | **Slicing mesh** (网格分层) | 377 ms (16.7%) | *Pending* | *Pending* | *Pending* |
| `15%` | **Generating walls** (生成内外墙) | 306 ms (13.5%) | *Pending* | *Pending* | *Pending* |
| `25%` | **Generating infill regions** (生成填充区域) | 341 ms (15.1%) | *Pending* | *Pending* | *Pending* |
| `35%` | **Generating infill toolpath** (生成填充路径) | 359 ms (15.9%) | *Pending* | *Pending* | *Pending* |
| `50%` | **Generating support** (生成支撑) | 33 ms (1.5%) | *Pending* | *Pending* | *Pending* |
| `70%` | **Generating skirt & brim** (生成裙边和底边) | 56 ms (2.5%) | *Pending* | *Pending* | *Pending* |
| `75%` | **Optimizing toolpath** (优化路径) | 10 ms (0.4%) | *Pending* | *Pending* | *Pending* |
| `80%` | **Generating G-code** (生成 G-code) | 781 ms (34.5%) | *Pending* | *Pending* | *Pending* |
| `100%` | **Total Slice / Preview Parse** | **2,410 ms (2.41s)** / 76.0 ms | Pending (`--orca-bin`) | Pending (`--bambu-bin`) | Pending (`--creality-bin`) |

### 4-Plate Batch (3MF) — Total Slice: 6,640 ms (6.64s) · Preview Parse: 245.0 ms

| Progress % | Slicing Stage (进度条阶段) | OWzx Slicer (Share) | OrcaSlicer (欧卡) | Bambu Studio (拓竹) | Creality Print (创想三维) |
|---:|---|---:|---:|---:|---:|
| `5%` | **Slicing mesh** (网格分层) | 565 ms (8.8%) | *Pending* | *Pending* | *Pending* |
| `15%` | **Generating walls** (生成内外墙) | 562 ms (8.7%) | *Pending* | *Pending* | *Pending* |
| `25%` | **Generating infill regions** (生成填充区域) | 432 ms (6.7%) | *Pending* | *Pending* | *Pending* |
| `35%` | **Generating infill toolpath** (生成填充路径) | 846 ms (13.2%) | *Pending* | *Pending* | *Pending* |
| `50%` | **Generating support** (生成支撑) | 499 ms (7.8%) | *Pending* | *Pending* | *Pending* |
| `70%` | **Generating skirt & brim** (生成裙边和底边) | 68 ms (1.1%) | *Pending* | *Pending* | *Pending* |
| `75%` | **Optimizing toolpath** (优化路径) | 48 ms (0.7%) | *Pending* | *Pending* | *Pending* |
| `80%` | **Generating G-code** (生成 G-code) | 3,404 ms (53.0%) | *Pending* | *Pending* | *Pending* |
| `100%` | **Total Slice / Preview Parse** | **6,640 ms (6.64s)** / 245.0 ms | Pending (`--orca-bin`) | Pending (`--bambu-bin`) | Pending (`--creality-bin`) |

## 6. Visual Charts

### 4-Way Slicing Progress-Bar Stages (`5% → 80%`)
![4-Way Slicing Stages](charts/slicing_stages_4way.svg)

### Pipeline Stage Latency Breakdown
![Pipeline Stages](charts/pipeline_stages.svg)

### Large-Model Scaling (400k -> 2M -> 5M Triangles)
![Large Model Scaling](charts/large_model_scaling.svg)

### Slicing Engine Step Profile (`gcode_export` & `support` Bottlenecks)
![Slice Step Profile](charts/slice_step_profile.svg)

### P1–P5 Optimization Progress Tracker
![Optimization Tracker](charts/optimization_tracker.svg)

## 7. Detailed Per-Tier Measurements (`PerfBench`)

| Model Tier | Load | TLV Pack | Scene Expand | Vertices | BVH Build | Pick p50 | Slice | Preview Parse | Mode Recolor | RSS After Expand | RSS Peak Preview |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **400k Sphere** | 29.0 ms | 0.00 ms | 2.00 ms | 199,082 | 23.0 ms | 1.1 us | 565.0 ms | 33.0 ms | 14.1 us | 101.0 MiB | 456.1 MiB |
| **2M Sphere** | 143.0 ms | 3.00 ms | 9.00 ms | 998,286 | 107.0 ms | 3.7 us | N/A | N/A | N/A | 514.8 MiB | N/A |
| **5M Sphere** | 373.0 ms | 7.00 ms | 29.0 ms | 2,497,614 | 246.0 ms | 3.2 us | N/A | N/A | N/A | 913.1 MiB | N/A |
| **20x100k Grid** | 141.0 ms | 2.00 ms | 9.00 ms | 992,280 | 88.0 ms | 1.7 us | 2,410 ms (2.41s) | 76.0 ms | 8.5 us | 1277.4 MiB | 1549.5 MiB |
| **Overhang Tower** | 43.0 ms | 0.00 ms | 1.00 ms | 115,600 | 13.0 ms | 0.9 us | 1,348 ms (1.35s) | 65.0 ms | 9.8 us | 750.1 MiB | 1119.8 MiB |
| **Jumbo 196mm (480 Layers)** | 6.00 ms | 0.00 ms | 0.00 ms | 20,280 | 1.00 ms | 0.7 us | 1,639 ms (1.64s) | 293.0 ms | 8.6 us | 1096.2 MiB | 1976.2 MiB |
| **Orca Mascot (Real 3MF)** | 433.0 ms | 0.00 ms | 1.00 ms | 128,342 | 14.0 ms | 1.7 us | 2,071 ms (2.07s) | 64.0 ms | 8.0 us | 1988.7 MiB | 2257.5 MiB |
| **4-Plate Batch (3MF)** | 533.0 ms | N/A | N/A | — | N/A | N/A | 6,640 ms (6.64s) | 245.0 ms | N/A | N/A | 2038.6 MiB |

## 8. How to Reproduce 4-Way Comparison (OWzx vs OrcaSlicer vs Bambu Studio vs Creality Print)

### macOS
```bash
cmake --build build --target PerfBench OWzxSlicer --parallel 8
python3 scripts/perf/run_benchmark_dashboard.py \
  --baseline docs/benchmarks/baseline_pre_opt.json \
  --with-render --with-startup \
  --orca-bin /Applications/OrcaSlicer.app/Contents/MacOS/OrcaSlicer \
  --bambu-bin /Applications/BambuStudio.app/Contents/MacOS/BambuStudio \
  --creality-bin "/Applications/Creality Print.app/Contents/MacOS/CrealityPrint"
```

### Windows (PowerShell)
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/auto_verify_with_vcvars.ps1
python scripts/perf/run_benchmark_dashboard.py `
  --baseline docs/benchmarks/baseline_pre_opt.json `
  --with-render --with-startup `
  --orca-bin "C:\Program Files\OrcaSlicer\orca-slicer.exe" `
  --bambu-bin "C:\Program Files\Bambu Studio\bambu-studio.exe" `
  --creality-bin "C:\Program Files\Creality\Creality Print 6.0\CrealityPrint.exe"
```

### Methodology & Fairness Contract
1. **Identical Benchmark Suite**: Combines deterministic synthetic STLs (`scripts/perf/gen_benchmark_models.py`: `400k`, `2M`, `5M`, `20x100k grid`, `overhang_tower`, `jumbo_200mm`), real multi-extruder `OrcaSliced.3mf` from upstream `third_party/OrcaSlicer`, and shared 4-plate `bench_multiplate_4x.3mf`.
2. **Pinned Slicing Parameters**: `layer_height = 0.2`, automatic line widths (`0`), support enabled on `tower` and `multiplate` to isolate support workloads.
3. **Progress-Bar Stage Alignment**: External slicers run with `--debug 4`; timestamped `set_status` logs are mapped directly to the exact same 8 user-visible progress-bar stages (`5% Slicing mesh` → `80% Generating G-code`) used by OWzx.
4. **Strict Honesty**: Every table value in this document comes verbatim from [`latest.json`](latest.json). Competitor columns remain `Pending` until executed on a host with `--orca-bin`, `--bambu-bin`, and/or `--creality-bin`.
