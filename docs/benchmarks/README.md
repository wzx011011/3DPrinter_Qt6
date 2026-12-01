# OWzx Slicer vs OrcaSlicer Performance Benchmark & Comparison Dashboard

> **Interactive Dashboard**: Open [`docs/benchmarks/index.html`](index.html) locally or on GitHub Pages for the zero-CDN interactive comparator (OWzx vs OrcaSlicer `unified_cli`, OWzx 8 progress-bar stages, P1–P5 KPI gains, and Metal showcase gallery).
> 
> **Zero-Fabrication Unified Contract**: Every metric below was **measured directly on this machine** (strictly sequential 1-by-1 execution after closing all background slicer GUIs) comparing OWzx Slicer against **OrcaSlicer `2.5.3`** under **identical `0.4mm / classic / 15%` pinned parameters**, same on-bed STL geometry, and kernel peak RSS via `/usr/bin/time -l` (fastest of `2` runs).

## 1. Measurement Environment

| Field | Value |
|---|---|
| Timestamp (UTC) | `2026-12-01T17:08:42Z` |
| Git Revision | `bbac8213` (`main`) |
| OS / Arch | macOS 27.0 (`arm64`) |
| CPU | Apple M6 (12 logical cores) |
| Memory / GPU | 16.0 GB RAM / Apple M6 |
| OWzx Build | `Release` |
| Isolation Mode | `strict_sequential_1_by_1` |
| OrcaSlicer (欧卡) | `2.5.3` (`/Applications/OrcaSlicer.app/Contents/MacOS/OrcaSlicer`) |

## 2. Representative 7-Scenario Benchmark Suite

| Key | Scenario / Model | Source | Scale & Stress Profile | Covered Pipeline & Slicing Stages |
|---|---|---|---|---|
| `400k` | **400k Sphere** (`bench_sphere_400k.stl`) | Deterministic generator | 400k tris, Ø100 mm baseline (**500 layers** on-bed @ 0.2mm) | Cold Import, All 8 stages (`5%`–`80%`), Preview Parse & O(1) Recolor |
| `orca_real` | **Orca Mascot** (`OrcaSliced.3mf`, 3.0 MB) | **Upstream OrcaSlicer repo** | Real multi-part, multi-extruder organic curves (`30+` parts, **276 layers**) | `15% Walls`, `25%/35% Infill`, `70% Skirt`, `80% G-code` |
| `tower` | **Overhang Tower** (`bench_overhang_tower.stl`) | Deterministic generator | 230,400 tris, 200 stepped overhang bridges (`enable_support=1`, **500 layers**) | **`50% Generating support`** + `80% Generating G-code` |
| `jumbo` | **Jumbo 196mm Block** (`bench_jumbo_200mm.stl`) | Deterministic generator | `196×196×96 mm` full-bed volume (**480 layers** @ 0.2mm) | `25%/35% Infill`, `70% Skirt & brim`, **`80% Generating G-code`** |
| `grid` | **20x100k Island Grid** (`bench_grid_20x100k.stl`) | Deterministic generator | 20 disjoint `100k` shells (`2M` tris, **180 layers** on-bed) | `5% Slicing mesh`, `15% Walls`, `75% Optimize`, SAH BVH |
| `2m` / `5m` | **2M & 5M Ultra-Dense Spheres** | Deterministic generator | `2M` tris (`96 MB`) & `5M` tris (`238 MB` STL) | `mmap`+TBB STL load, chunked GPU instancing, 60 FPS Metal orbit |
| `multiplate` | **4-Plate Batch** (`bench_multiplate_4x.3mf`) | Built & exported by `PerfBench` | Plate 0 `400k` + Plate 1 `tower` + Plate 2 `OrcaSliced` + Plate 3 `grid` (`1,372` layers) | `startSliceAllPlates` pipelined batch slicing + 4-plate preview load |

## 3. Architecture Advantage Matrix (OWzx vs OrcaSlicer)

| Capability | OrcaSlicer (`wxWidgets + OpenGL 3.2`) | OWzx Slicer (`Qt 6.12 + QML + QRhi`) | Shipped Status (P1–P5) |
|---|---|---|---|
| **Graphics API & Mesh Pipeline** | OpenGL 3.2 Core (deprecated on macOS; higher driver overhead on Windows) | **QRhi Native** (`Metal` / `D3D11` & `D3D12` / `Vulkan`), per-chunk GPU cache, frustum-culled hardware instancing, Studio PBR & soft ground shadow, interactive spatial LOD1 | **Shipped (P2)**: 56.1 FPS 5M-triangle Metal orbit, 0.25 ms p50 frame pacing |
| **G-code Preview & Threading** | Coupled CPU tube extrusion + GL canvas thread rebuilds | Dedicated **Qt Quick Render Thread**, `mmap` G-code parser, **32B/seg GPU-instanced preview** (`gcode_instanced`), O(1) UBO LUT recolor | **Shipped (P1)**: 21.6x faster parse, O(1) 16.2 us mode recolor |
| **3D Picking & Fast Import** | Single-threaded STL load + per-volume AABB raycaster | **`mmap` + TBB 64-bucket binary STL loader**, O(1) bed centering & **Parallel Binned-SAH BVH** (3.7 us/ray) | **Shipped (P4)**: 13.08x faster 5M import+expand+BVH, zero hover UI freeze |
| **UI / HiDPI & Cold Startup** | wxWidgets CPU paint + partial WebView | **100% Native GPU-composited QML** + on-demand lazy dialogs (`CxDialogHost`) + native platform monospace font | **Shipped (P3)**: 1266.8 ms cold start to first frame, zero startup warnings |
| **Slicing Engine & Multi-Plate** | Upstream `libslic3r` (`2.5.3`) sequential plate slicing | Upstream `libslic3r` (`2.4.0-dev` base) + **30 Hz UI throttle** + **pipelined multi-plate batch** (`startSliceAllPlates`) | **Shipped (P5)**: Next target `80% G-code` formatting speedup |

## 4. Unified Apples-to-Apples Head-to-Head (`OWzx-CLI` vs `OrcaSlicer`)

Pinned **`0.4 mm` nozzle / `0.2 mm` layer height / `2` classic walls / `15%` grid infill / `G92 E0`**, identical on-bed STL geometry, fastest of `2` strictly sequential runs via `/usr/bin/time -l`:

### 4A. Cold Model Import Speed & Kernel Peak RSS (`--load` vs `--info`)

| Scenario | OWzx Import | OrcaSlicer Import | Import Speedup | OWzx Peak RSS | Orca Peak RSS | Memory Saved |
|---|---:|---:|---|---:|---:|---|
| **5M Sphere** | 400.4 ms | 7,629 ms (7.63s) | **19.05x faster** (`-94.8%`) | 579.6 MiB | 2284.0 MiB | **-74.6%** (`1704.4 MiB` saved) |
| **2M Sphere** | 268.1 ms | 2,881 ms (2.88s) | **10.75x faster** (`-90.7%`) | 317.5 MiB | 1145.7 MiB | **-72.3%** (`828.2 MiB` saved) |
| **20x100k Grid** | 263.6 ms | 499.6 ms | **1.90x faster** (`-47.2%`) | 307.4 MiB | 573.0 MiB | **-46.4%** (`265.6 MiB` saved) |
| **400k Sphere** | 214.4 ms | 567.0 ms | **2.64x faster** (`-62.2%`) | 120.2 MiB | 294.3 MiB | **-59.2%** (`174.1 MiB` saved) |
| **Overhang Tower** | 243.9 ms | 114.3 ms | `+113.4%` | 137.0 MiB | 107.1 MiB | — |
| **Jumbo 196mm (480 Layers)** | 219.1 ms | 60.9 ms | `+259.8%` | 88.1 MiB | 58.1 MiB | — |
| **Orca Mascot (Real 3MF)** | 649.0 ms | 454.8 ms | `+42.7%` | 174.7 MiB | 130.8 MiB | — |

### 4B. Unified End-to-End CLI Slice (`Import + Slice` under Identical Layers & 0.4mm Profile)

| Scenario | Layers (OWzx / Orca) | OWzx Total (`est. slice`) | OrcaSlicer Total (`est. slice`) | End-to-End Delta | G-code Size (OWzx / Orca) | Peak RSS (OWzx / Orca) |
|---|---|---:|---:|---|---|---|
| **400k Sphere** | `500` / `500` | **800.7 ms** (`~586 ms`) | **1,074 ms (1.07s)** (`~507 ms`) | **-25.4% (1.34x faster)** | 9.13 MB / 8.73 MB | 387.5 MiB / 463.9 MiB |
| **Overhang Tower** | `500` / `500` | **1,613 ms (1.61s)** (`~1,370 ms`) | **1,488 ms (1.49s)** (`~1,374 ms`) | +8.4% | 18.68 MB / 16.70 MB | 534.1 MiB / 535.1 MiB |
| **Jumbo 196mm (480 Layers)** | `480` / `480` | **936.1 ms** (`~717 ms`) | **810.5 ms** (`~750 ms`) | +15.5% | 17.43 MB / 16.18 MB | 498.2 MiB / 495.0 MiB |
| **20x100k Grid** | `180` / `180` | **3,310 ms (3.31s)** (`~3,047 ms`) | **3,081 ms (3.08s)** (`~2,581 ms`) | +7.4% | 37.65 MB / 35.40 MB | 1273.4 MiB / 1232.5 MiB |
| **Orca Mascot (Real 3MF)** | `276` / `276` | **2,373 ms (2.37s)** (`~1,724 ms`) | **2,144 ms (2.14s)** (`~1,690 ms`) | +10.7% | 10.60 MB / 9.65 MB | 467.2 MiB / 446.9 MiB |

## 5. OWzx Full-Pipeline P1–P5 Scorecard (Pre-Opt vs Now)

| KPI | OWzx (Pre-Opt) | OWzx (P1–P5 Now) | Delta vs Pre-Opt | Notes |
|---|---:|---:|---|---|
| **400k Preview Parse** (Slice → Interactive) | 756.0 ms | 35.0 ms | **-95.4% (21.60x faster)** | 32B/seg GPU instancing (`mmap` parser) |
| **400k View-Mode Recolor (avg)** | 5.01 ms | 16.2 us | **-99.7% (310.02x faster)** | O(1) GPU UBO LUT update (zero VBO rebuild) |
| **400k Preview RSS Delta** | 113.5 MiB | 6.9 MiB | **-93.9% (16.47x faster)** | No CPU tube mesh explosion |
| **5M STL Import + Expand + SAH BVH** | 9,944 ms (9.94s) | 760.0 ms | **-92.4% (13.08x faster)** | `mmap` + TBB 64-bucket loader + async SAH BVH |
| **5M Expand RSS Footprint** | 2018.2 MiB | 767.9 MiB | **-62.0% (2.63x faster)** | Zero-copy packed vertex upload |
| **5M Sphere Live Metal Orbit** | — | **56.1 FPS** (p50=0.25 ms, p95=1.69 ms, RSS=849.4 MiB) | 60 FPS Metal target | `OWZX_AUTO_ORBIT=1` live QRhi Metal viewport |
| **Cold Startup to First Frame** | 5,036 ms *(Win ref)* | 1,267 ms (1.27s) (RSS 376.0 MiB) | Zero QML warnings | Lazy dialogs (`CxDialogHost`) & native platform font |
| **Overhang Tower Preview Parse** | 1,658 ms (1.66s) | 68.0 ms | **-95.9% (24.38x faster)** | 697 layers with supports |
| **20x100k Grid Preview Parse** | 1,801 ms (1.80s) | 76.0 ms | **-95.8% (23.70x faster)** | 20 disjoint shells (2M tris) |
| **4-Plate Batch Slice (`multiplate`)** | — | 6,501 ms (6.50s) / 242.0 ms preview | Pipelined `startSliceAllPlates` | 1,372 layers across 4 plates (`76.1 MB` G-code) |

## 6. OWzx Slicing Progress-Bar Stages Breakdown (`5% → 80%`)

Measured directly from `SliceService::sliceStepTimeline()` across the **8 user-visible bottom progress-bar slicing phases** (`libslic3r`), isolating **`80% Generating G-code` (`46%–89%` of slice time)** as the primary target for future engine optimization:

| Workload | `5%` Mesh (`网格分层`) | `15%` Walls (`内外墙`) | `25%` Infill Reg (`填充区域`) | `35%` Infill Path (`填充路径`) | `50%` Support (`生成支撑`) | `70%` Skirt (`裙边`) | `75%` Optimize (`优化路径`) | `80%` G-code (`生成G-code`) | Total Engine Slice / Preview |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **400k Sphere** | 78 ms (14.5%) | 87 ms (16.2%) | 34 ms (6.3%) | 89 ms (16.5%) | 8 ms (1.5%) | 2 ms (0.4%) | 4 ms (0.7%) | 236 ms (43.9%) | **583.0 ms** / 35.0 ms |
| **Orca Mascot (Real 3MF)** | 75 ms (3.6%) | 163 ms (7.9%) | 38 ms (1.8%) | 334 ms (16.2%) | 13 ms (0.6%) | 1 ms (0.0%) | 46 ms (2.2%) | 1,391 ms (67.5%) | **2,097 ms (2.10s)** / 60.0 ms |
| **Overhang Tower** | 19 ms (1.5%) | 3 ms (0.2%) | 3 ms (0.2%) | 16 ms (1.2%) | 254 ms (19.6%) | 6 ms (0.5%) | 5 ms (0.4%) | 990 ms (76.4%) | **1,341 ms (1.34s)** / 68.0 ms |
| **Jumbo 196mm (480 Layers)** | 8 ms (0.5%) | 2 ms (0.1%) | 41 ms (2.7%) | 76 ms (5.0%) | 1 ms (0.1%) | 1 ms (0.1%) | 29 ms (1.9%) | 1,350 ms (89.5%) | **1,670 ms (1.67s)** / 296.0 ms |
| **20x100k Grid** | 398 ms (17.3%) | 310 ms (13.5%) | 336 ms (14.6%) | 364 ms (15.8%) | 32 ms (1.4%) | 57 ms (2.5%) | 13 ms (0.6%) | 788 ms (34.3%) | **2,452 ms (2.45s)** / 76.0 ms |
| **4-Plate Batch (3MF)** | 552 ms (8.8%) | 560 ms (8.9%) | 406 ms (6.5%) | 767 ms (12.2%) | 498 ms (7.9%) | 71 ms (1.1%) | 52 ms (0.8%) | 3,385 ms (53.8%) | **6,501 ms (6.50s)** / 242.0 ms |

## 7. Visual Charts

### OWzx Slicer vs OrcaSlicer Unified Parity Comparison
![OWzx vs OrcaSlicer Unified](charts/owzx_vs_orca_unified.svg)

### Pipeline Stage Latency Breakdown
![Pipeline Stages](charts/pipeline_stages.svg)

### Large-Model Scaling (400k -> 2M -> 5M Triangles)
![Large Model Scaling](charts/large_model_scaling.svg)

### Slicing Engine Step Profile (`gcode_export` & `support` Bottlenecks)
![Slice Step Profile](charts/slice_step_profile.svg)

### P1–P5 Optimization Progress Tracker
![Optimization Tracker](charts/optimization_tracker.svg)

## 8. Detailed Per-Tier Measurements (`PerfBench`)

| Model Tier | Load | TLV Pack | Scene Expand | Vertices | BVH Build | Pick p50 | Slice | Preview Parse | Mode Recolor | RSS After Expand | RSS Peak Preview |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **400k Sphere** | 31.0 ms | 1.00 ms | 2.00 ms | 199,082 | 22.0 ms | 1.3 us | 583.0 ms | 35.0 ms | 16.2 us | 101.2 MiB | 455.5 MiB |
| **2M Sphere** | 149.0 ms | 4.00 ms | 10.0 ms | 998,286 | 96.0 ms | 2.9 us | N/A | N/A | N/A | 514.2 MiB | N/A |
| **5M Sphere** | 481.0 ms | 7.00 ms | 27.0 ms | 2,497,614 | 252.0 ms | 3.7 us | N/A | N/A | N/A | 767.9 MiB | N/A |
| **20x100k Grid** | 177.0 ms | 2.00 ms | 10.0 ms | 992,280 | 91.0 ms | 1.9 us | 2,452 ms (2.45s) | 76.0 ms | 7.8 us | 1149.3 MiB | 1539.8 MiB |
| **Overhang Tower** | 42.0 ms | 0.00 ms | 1.00 ms | 115,600 | 13.0 ms | 1.0 us | 1,341 ms (1.34s) | 68.0 ms | 9.5 us | 733.3 MiB | 1129.2 MiB |
| **Jumbo 196mm (480 Layers)** | 4.00 ms | 0.00 ms | 0.00 ms | 20,280 | 2.00 ms | 0.8 us | 1,670 ms (1.67s) | 296.0 ms | 8.8 us | 1105.6 MiB | 2032.6 MiB |
| **Orca Mascot (Real 3MF)** | 472.0 ms | 0.00 ms | 1.00 ms | 128,342 | 15.0 ms | 1.3 us | 2,097 ms (2.10s) | 60.0 ms | 25.0 us | 1995.2 MiB | 1851.6 MiB |
| **4-Plate Batch (3MF)** | 562.0 ms | N/A | N/A | — | N/A | N/A | 6,501 ms (6.50s) | 242.0 ms | N/A | N/A | 1475.4 MiB |

## 9. How to Reproduce (OWzx Slicer vs OrcaSlicer)

### macOS
```bash
cmake --build build --target PerfBench owzx-cli OWzxSlicer --parallel 8
python3 scripts/perf/run_benchmark_dashboard.py \
  --baseline docs/benchmarks/baseline_pre_opt.json \
  --with-render --with-startup \
  --owzx-cli build/owzx-cli \
  --orca-bin /Applications/OrcaSlicer.app/Contents/MacOS/OrcaSlicer
```

### Windows (PowerShell)
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts/auto_verify_with_vcvars.ps1
python scripts/perf/run_benchmark_dashboard.py `
  --baseline docs/benchmarks/baseline_pre_opt.json `
  --with-render --with-startup `
  --owzx-cli "build\owzx-cli.exe" `
  --orca-bin "C:\Program Files\OrcaSlicer\orca-slicer.exe"
```

### Methodology & Unified Parity Contract
1. **Strict 1-by-1 Sequential Isolation**: All background slicer GUIs (`OrcaSlicer`, `OWzxSlicer`, etc.) are closed prior to running; each measurement executes sequentially with cool-down delays (`min` of repeats).
2. **Unified Geometry & 0.4mm Profile**: Binary STLs with negative Z (`400k`, `grid`) are copied to temp and shifted so `min_z = 0` without altering repo artifacts; both `owzx-cli` and `OrcaSlicer` load the exact same files and pinned `0.4 mm / 0.2 mm / classic / 15% grid / G92 E0` settings (`enable_support=1` on `tower`, `independent_support_layer_height=0`), guaranteeing exact layer-count parity (`400k`: 500L, `tower`: 500L, `jumbo`: 480L, `grid`: 180L, `orca_real`: 276L).
3. **Unbiased Wall-Clock & Kernel RSS**: Instead of Orca's 8 KB block-buffered `--logfile` timestamps (which distort sub-stage latencies), Head-to-Head tables time full CLI processes via monotonic clock + macOS `/usr/bin/time -l` kernel `maximum resident set size`, reporting both cold import (`--load` vs `--info`), end-to-end slice, and `est. slice = total - import`.
4. **No Cross-Format Crash Triggers**: Multi-plate `bench_multiplate_4x.3mf` is measured natively in `PerfBench` (`startSliceAllPlates`) and is not sent to OrcaSlicer CLI (prevents upstream `SIGSEGV -11` macOS crash popups).

