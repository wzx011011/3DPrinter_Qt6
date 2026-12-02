# OWzx Slicer vs OrcaSlicer Performance Benchmark & Comparison Dashboard

> **Interactive Dashboard**: Open [`docs/benchmarks/index.html`](index.html) locally or on GitHub Pages for the zero-CDN interactive comparator (OWzx vs OrcaSlicer `unified_cli`, OWzx 8 progress-bar stages, P1–P5 KPI gains, and Metal showcase gallery).
> 
> **Zero-Fabrication Unified Contract**: Every metric below was **measured directly on this machine** (strictly sequential 1-by-1 execution after closing all background slicer GUIs) comparing OWzx Slicer against **OrcaSlicer `2.5.3`** under **identical `0.4mm / classic / 15%` pinned parameters**, same on-bed STL geometry, and kernel peak RSS via `/usr/bin/time -l` (fastest of `2` runs).

## 1. Measurement Environment

| Field | Value |
|---|---|
| Timestamp (UTC) | `2026-12-02T02:59:41Z` |
| Git Revision | `2ba6075b` (`main`) |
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
| **Graphics API & Mesh Pipeline** | OpenGL 3.2 Core (deprecated on macOS; higher driver overhead on Windows) | **QRhi Native** (`Metal` / `D3D11` & `D3D12` / `Vulkan`), per-chunk GPU cache, frustum-culled hardware instancing, Studio PBR & soft ground shadow, interactive spatial LOD1 | **Shipped (P2)**: 58.4 FPS 5M-triangle Metal orbit, 0.25 ms p50 frame pacing |
| **G-code Preview & Threading** | Coupled CPU tube extrusion + GL canvas thread rebuilds | Dedicated **Qt Quick Render Thread**, `mmap` G-code parser, **32B/seg GPU-instanced preview** (`gcode_instanced`), O(1) UBO LUT recolor | **Shipped (P1)**: 21.6x faster parse, O(1) 8.0 us mode recolor |
| **3D Picking & Fast Import** | Single-threaded STL load + per-volume AABB raycaster | **`mmap` + TBB 64-bucket binary STL loader**, O(1) bed centering & **Parallel Binned-SAH BVH** (3.1 us/ray) | **Shipped (P4)**: 15.09x faster 5M import+expand+BVH, zero hover UI freeze |
| **UI / HiDPI & Cold Startup** | wxWidgets CPU paint + partial WebView | **100% Native GPU-composited QML** + on-demand lazy dialogs (`CxDialogHost`) + native platform monospace font | **Shipped (P3)**: 1206.1 ms cold start to first frame, zero startup warnings |
| **Slicing Engine & Multi-Plate** | Upstream `libslic3r` (`2.5.3`) sequential plate slicing | Upstream `libslic3r` (`2.4.0-dev` base) + **30 Hz UI throttle** + **pipelined multi-plate batch** (`startSliceAllPlates`) | **Shipped (P5)**: Next target `80% G-code` formatting speedup |

## 4. Unified Apples-to-Apples Head-to-Head (`OWzx-CLI` vs `OrcaSlicer`)

Pinned **`0.4 mm` nozzle / `0.2 mm` layer height / `2` classic walls / `15%` grid infill / `G92 E0`**, identical on-bed STL geometry, fastest of `2` strictly sequential runs via `/usr/bin/time -l`:

### 4A. Cold Model Import Speed & Kernel Peak RSS (`--load` vs `--info`)

| Scenario | OWzx Import | OrcaSlicer Import | Import Speedup | OWzx Peak RSS | Orca Peak RSS | Memory Saved |
|---|---:|---:|---|---:|---:|---|
| **5M Sphere** | 399.5 ms | 7,155 ms (7.15s) | **17.91x faster** (`-94.4%`) | 575.4 MiB | 2356.7 MiB | **-75.6%** (`1781.3 MiB` saved) |
| **2M Sphere** | 279.5 ms | 2,697 ms (2.70s) | **9.65x faster** (`-89.6%`) | 316.6 MiB | 1221.1 MiB | **-74.1%** (`904.5 MiB` saved) |
| **20x100k Grid** | 270.8 ms | 491.0 ms | **1.81x faster** (`-44.8%`) | 306.7 MiB | 573.1 MiB | **-46.5%** (`266.4 MiB` saved) |
| **400k Sphere** | 219.9 ms | 570.6 ms | **2.59x faster** (`-61.5%`) | 123.4 MiB | 296.3 MiB | **-58.4%** (`172.9 MiB` saved) |
| **Overhang Tower** | 244.7 ms | 116.0 ms | `+110.9%` | 136.8 MiB | 107.0 MiB | — |
| **Jumbo 196mm (480 Layers)** | 203.0 ms | 64.2 ms | `+216.2%` | 89.5 MiB | 58.1 MiB | — |
| **Orca Mascot (Real 3MF)** | 634.2 ms | 449.9 ms | `+41.0%` | 173.2 MiB | 130.6 MiB | — |

### 4B. Unified End-to-End CLI Slice (`Import + Slice` under Identical Layers & 0.4mm Profile)

| Scenario | Layers (OWzx / Orca) | OWzx Total (`est. slice`) | OrcaSlicer Total (`est. slice`) | End-to-End Delta | G-code Size (OWzx / Orca) | Peak RSS (OWzx / Orca) |
|---|---|---:|---:|---|---|---|
| **400k Sphere** | `500` / `500` | **750.1 ms** (`~530 ms`) | **1,021 ms (1.02s)** (`~450 ms`) | **-26.5% (1.36x faster)** | 9.13 MB / 8.73 MB | 384.5 MiB / 462.5 MiB |
| **Overhang Tower** | `500` / `500` | **939.8 ms** (`~695 ms`) | **1,437 ms (1.44s)** (`~1,321 ms`) | **-34.6% (1.53x faster)** | 18.67 MB / 16.70 MB | 515.2 MiB / 534.8 MiB |
| **Jumbo 196mm (480 Layers)** | `480` / `480` | **503.4 ms** (`~300 ms`) | **763.1 ms** (`~699 ms`) | **-34.0% (1.52x faster)** | 17.43 MB / 16.18 MB | 381.3 MiB / 495.3 MiB |
| **20x100k Grid** | `180` / `180` | **3,035 ms (3.03s)** (`~2,764 ms`) | **2,932 ms (2.93s)** (`~2,441 ms`) | +3.5% | 37.65 MB / 35.40 MB | 1267.7 MiB / 1283.8 MiB |
| **Orca Mascot (Real 3MF)** | `276` / `276` | **1,403 ms (1.40s)** (`~768 ms`) | **2,084 ms (2.08s)** (`~1,635 ms`) | **-32.7% (1.49x faster)** | 10.60 MB / 9.65 MB | 427.4 MiB / 443.9 MiB |

## 5. OWzx Full-Pipeline P1–P5 Scorecard (Pre-Opt vs Now)

| KPI | OWzx (Pre-Opt) | OWzx (P1–P5 Now) | Delta vs Pre-Opt | Notes |
|---|---:|---:|---|---|
| **400k Preview Parse** (Slice → Interactive) | 756.0 ms | 35.0 ms | **-95.4% (21.60x faster)** | 32B/seg GPU instancing (`mmap` parser) |
| **400k View-Mode Recolor (avg)** | 5.01 ms | 8.0 us | **-99.8% (501.20x faster)** | O(1) GPU UBO LUT update (zero VBO rebuild) |
| **400k Preview RSS Delta** | 113.5 MiB | 50.7 MiB | **-55.3% (2.24x faster)** | No CPU tube mesh explosion |
| **5M STL Import + Expand + SAH BVH** | 9,944 ms (9.94s) | 659.0 ms | **-93.4% (15.09x faster)** | `mmap` + TBB 64-bucket loader + async SAH BVH |
| **5M Expand RSS Footprint** | 2018.2 MiB | 896.7 MiB | **-55.6% (2.25x faster)** | Zero-copy packed vertex upload |
| **5M Sphere Live Metal Orbit** | — | **58.4 FPS** (p50=0.25 ms, p95=0.31 ms, RSS=1422.0 MiB) | 60 FPS Metal target | `OWZX_AUTO_ORBIT=1` live QRhi Metal viewport |
| **Cold Startup to First Frame** | 5,036 ms *(Win ref)* | 1,206 ms (1.21s) (RSS 370.8 MiB) | Zero QML warnings | Lazy dialogs (`CxDialogHost`) & native platform font |
| **Overhang Tower Preview Parse** | 1,658 ms (1.66s) | 66.0 ms | **-96.0% (25.12x faster)** | 697 layers with supports |
| **20x100k Grid Preview Parse** | 1,801 ms (1.80s) | 76.0 ms | **-95.8% (23.70x faster)** | 20 disjoint shells (2M tris) |
| **4-Plate Batch Slice (`multiplate`)** | — | 4,839 ms (4.84s) / 239.0 ms preview | Pipelined `startSliceAllPlates` | 1,372 layers across 4 plates (`76.1 MB` G-code) |

## 6. OWzx Slicing Progress-Bar Stages Breakdown (`5% → 80%`)

Measured directly from `SliceService::sliceStepTimeline()` across the **8 user-visible bottom progress-bar slicing phases** (`libslic3r`), isolating **`80% Generating G-code` (`46%–89%` of slice time)** as the primary target for future engine optimization:

| Workload | `5%` Mesh (`网格分层`) | `15%` Walls (`内外墙`) | `25%` Infill Reg (`填充区域`) | `35%` Infill Path (`填充路径`) | `50%` Support (`生成支撑`) | `70%` Skirt (`裙边`) | `75%` Optimize (`优化路径`) | `80%` G-code (`生成G-code`) | Total Engine Slice / Preview |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **400k Sphere** | 73 ms (14.2%) | 86 ms (16.7%) | 33 ms (6.4%) | 108 ms (21.0%) | 6 ms (1.2%) | 2 ms (0.4%) | 3 ms (0.6%) | 203 ms (39.5%) | **557.0 ms** / 35.0 ms |
| **Orca Mascot (Real 3MF)** | 70 ms (6.1%) | 171 ms (14.8%) | 36 ms (3.1%) | 316 ms (27.3%) | 13 ms (1.1%) | 1 ms (0.1%) | 40 ms (3.5%) | 510 ms (44.1%) | **1,195 ms (1.20s)** / 55.0 ms |
| **Overhang Tower** | 19 ms (3.2%) | 3 ms (0.5%) | 3 ms (0.5%) | 14 ms (2.3%) | 238 ms (39.5%) | 6 ms (1.0%) | 4 ms (0.7%) | 316 ms (52.4%) | **647.0 ms** / 66.0 ms |
| **Jumbo 196mm (480 Layers)** | 6 ms (0.6%) | 3 ms (0.3%) | 42 ms (4.2%) | 77 ms (7.8%) | 1 ms (0.1%) | 1 ms (0.1%) | 27 ms (2.7%) | 835 ms (84.2%) | **1,153 ms (1.15s)** / 285.0 ms |
| **20x100k Grid** | 383 ms (17.8%) | 306 ms (14.2%) | 332 ms (15.4%) | 347 ms (16.1%) | 33 ms (1.5%) | 56 ms (2.6%) | 11 ms (0.5%) | 687 ms (31.9%) | **2,301 ms (2.30s)** / 76.0 ms |
| **4-Plate Batch (3MF)** | 534 ms (11.5%) | 551 ms (11.9%) | 433 ms (9.3%) | 802 ms (17.3%) | 481 ms (10.4%) | 66 ms (1.4%) | 46 ms (1.0%) | 1,725 ms (37.2%) | **4,839 ms (4.84s)** / 239.0 ms |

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
| **400k Sphere** | 34.0 ms | 1.00 ms | 2.00 ms | 199,082 | 23.0 ms | 2.0 us | 557.0 ms | 35.0 ms | 8.0 us | 101.5 MiB | 399.6 MiB |
| **2M Sphere** | 156.0 ms | 2.00 ms | 12.0 ms | 998,286 | 100.0 ms | 3.1 us | N/A | N/A | N/A | 560.8 MiB | N/A |
| **5M Sphere** | 373.0 ms | 7.00 ms | 24.0 ms | 2,497,614 | 262.0 ms | 3.1 us | N/A | N/A | N/A | 896.7 MiB | N/A |
| **20x100k Grid** | 160.0 ms | 2.00 ms | 10.0 ms | 992,280 | 92.0 ms | 1.9 us | 2,301 ms (2.30s) | 76.0 ms | 8.2 us | 1170.4 MiB | 1664.1 MiB |
| **Overhang Tower** | 45.0 ms | 0.00 ms | 1.00 ms | 115,600 | 13.0 ms | 1.0 us | 647.0 ms | 66.0 ms | 9.5 us | 781.5 MiB | 1253.8 MiB |
| **Jumbo 196mm (480 Layers)** | 6.00 ms | 0.00 ms | 0.00 ms | 20,280 | 2.00 ms | 0.7 us | 1,153 ms (1.15s) | 285.0 ms | 8.7 us | 1230.2 MiB | 1981.1 MiB |
| **Orca Mascot (Real 3MF)** | 438.0 ms | 0.00 ms | 1.00 ms | 128,342 | 14.0 ms | 1.2 us | 1,195 ms (1.20s) | 55.0 ms | 9.3 us | 2032.5 MiB | 2197.1 MiB |
| **4-Plate Batch (3MF)** | 531.0 ms | N/A | N/A | — | N/A | N/A | 4,839 ms (4.84s) | 239.0 ms | N/A | N/A | 2676.5 MiB |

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

