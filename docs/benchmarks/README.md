# OWzx Slicer vs OrcaSlicer Performance Benchmark & Comparison Dashboard

> **Interactive Dashboard**: Open [`docs/benchmarks/index.html`](index.html) locally or on GitHub Pages for the zero-CDN interactive comparator (OWzx vs OrcaSlicer `unified_cli`, OWzx 8 progress-bar stages, P1–P5 KPI gains, and Metal showcase gallery).
> 
> **Zero-Fabrication Unified Contract**: Every metric below was **measured directly on this machine** (strictly sequential 1-by-1 execution after closing all background slicer GUIs) comparing OWzx Slicer against **OrcaSlicer `2.5.3`** under **identical `0.4mm / classic / 15%` pinned parameters**, same on-bed STL geometry, and kernel peak RSS via `/usr/bin/time -l` (fastest of `2` runs).

## 1. Measurement Environment

| Field | Value |
|---|---|
| Timestamp (UTC) | `2026-12-02T07:01:45Z` |
| Git Revision | `9c0e923e` (`main`) |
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
| **G-code Preview & Threading** | Coupled CPU tube extrusion + GL canvas thread rebuilds | Dedicated **Qt Quick Render Thread**, `mmap` G-code parser, **32B/seg GPU-instanced preview** (`gcode_instanced`), O(1) UBO LUT recolor | **Shipped (P1)**: 21.6x faster parse, O(1) 7.5 us mode recolor |
| **3D Picking & Fast Import** | Single-threaded STL load + per-volume AABB raycaster | **`mmap` + TBB 64-bucket binary STL loader**, O(1) bed centering & **Parallel Binned-SAH BVH** (6.2 us/ray) | **Shipped (P4)**: 17.06x faster 5M import+expand+BVH, zero hover UI freeze |
| **UI / HiDPI & Cold Startup** | wxWidgets CPU paint + partial WebView | **100% Native GPU-composited QML** + on-demand lazy dialogs (`CxDialogHost`) + native platform monospace font | **Shipped (P3)**: 1206.1 ms cold start to first frame, zero startup warnings |
| **Slicing Engine & Multi-Plate** | Upstream `libslic3r` (`2.5.3`) sequential plate slicing | Upstream `libslic3r` (`v2.5.0` pin `40ecc66f`) + patches `0021`–`0024` (Clipper2 clustering, NEON BVH4, SupportGrid, G-code export) + **30 Hz UI throttle** + **pipelined multi-plate batch** (`startSliceAllPlates`) | **Shipped (P5 + `0021`–`0024`)**: 5/5 sweep vs OrcaSlicer `2.5.3` (1.20x–2.35x faster, lower peak RSS) |

## 4. Unified Apples-to-Apples Head-to-Head (`OWzx-CLI` vs `OrcaSlicer`)

Pinned **`0.4 mm` nozzle / `0.2 mm` layer height / `2` classic walls / `15%` grid infill / `G92 E0`**, identical on-bed STL geometry, fastest of `2` strictly sequential runs via `/usr/bin/time -l`:

### 4A. Cold Model Import Speed & Kernel Peak RSS (`--load` vs `--info`)

| Scenario | OWzx Import | OrcaSlicer Import | Import Speedup | OWzx Peak RSS | Orca Peak RSS | Memory Saved |
|---|---:|---:|---|---:|---:|---|
| **5M Sphere** | 405.1 ms | 7,068 ms (7.07s) | **17.45x faster** (`-94.3%`) | 602.0 MiB | 2724.6 MiB | **-77.9%** (`2122.6 MiB` saved) |
| **2M Sphere** | 262.6 ms | 2,731 ms (2.73s) | **10.40x faster** (`-90.4%`) | 313.5 MiB | 1221.2 MiB | **-74.3%** (`907.7 MiB` saved) |
| **20x100k Grid** | 260.2 ms | 496.4 ms | **1.91x faster** (`-47.6%`) | 309.1 MiB | 573.0 MiB | **-46.1%** (`263.9 MiB` saved) |
| **400k Sphere** | 203.9 ms | 538.4 ms | **2.64x faster** (`-62.1%`) | 123.5 MiB | 294.3 MiB | **-58.0%** (`170.8 MiB` saved) |
| **Overhang Tower** | 228.6 ms | 98.1 ms | `+133.0%` | 136.1 MiB | 107.1 MiB | — |
| **Jumbo 196mm (480 Layers)** | 183.8 ms | 67.0 ms | `+174.3%` | 91.2 MiB | 58.1 MiB | — |
| **Orca Mascot (Real 3MF)** | 615.6 ms | 431.7 ms | `+42.6%` | 173.4 MiB | 130.5 MiB | — |

### 4B. Unified End-to-End CLI Slice (`Import + Slice` under Identical Layers & 0.4mm Profile)

| Scenario | Layers (OWzx / Orca) | OWzx Total (`est. slice`) | OrcaSlicer Total (`est. slice`) | End-to-End Delta | G-code Size (OWzx / Orca) | Peak RSS (OWzx / Orca) |
|---|---|---:|---:|---|---|---|
| **400k Sphere** | `500` / `500` | **745.7 ms** (`~542 ms`) | **1,083 ms (1.08s)** (`~544 ms`) | **-31.1% (1.45x faster)** | 9.13 MB / 8.73 MB | 375.3 MiB / 460.4 MiB |
| **Overhang Tower** | `500` / `500` | **693.3 ms** (`~465 ms`) | **1,631 ms (1.63s)** (`~1,533 ms`) | **-57.5% (2.35x faster)** | 18.68 MB / 16.70 MB | 475.4 MiB / 535.9 MiB |
| **Jumbo 196mm (480 Layers)** | `480` / `480` | **466.3 ms** (`~282 ms`) | **856.1 ms** (`~789 ms`) | **-45.5% (1.84x faster)** | 17.43 MB / 16.18 MB | 337.1 MiB / 495.1 MiB |
| **20x100k Grid** | `180` / `180` | **2,698 ms (2.70s)** (`~2,438 ms`) | **3,238 ms (3.24s)** (`~2,742 ms`) | **-16.7% (1.20x faster)** | 37.65 MB / 35.40 MB | 1002.4 MiB / 1270.2 MiB |
| **Orca Mascot (Real 3MF)** | `276` / `276` | **1,394 ms (1.39s)** (`~778 ms`) | **2,302 ms (2.30s)** (`~1,870 ms`) | **-39.4% (1.65x faster)** | 10.60 MB / 9.65 MB | 403.9 MiB / 447.9 MiB |

## 5. OWzx Full-Pipeline P1–P5 Scorecard (Pre-Opt vs Now)

| KPI | OWzx (Pre-Opt) | OWzx (P1–P5 Now) | Delta vs Pre-Opt | Notes |
|---|---:|---:|---|---|
| **400k Preview Parse** (Slice → Interactive) | 756.0 ms | 35.0 ms | **-95.4% (21.60x faster)** | 32B/seg GPU instancing (`mmap` parser) |
| **400k View-Mode Recolor (avg)** | 5.01 ms | 7.5 us | **-99.9% (501.20x faster)** | O(1) GPU UBO LUT update (zero VBO rebuild) |
| **400k Preview RSS Delta** | 113.5 MiB | 50.4 MiB | **-55.6% (2.25x faster)** | No CPU tube mesh explosion |
| **5M STL Import + Expand + SAH BVH** | 9,944 ms (9.94s) | 583.0 ms | **-94.1% (17.06x faster)** | `mmap` + TBB 64-bucket loader + async SAH BVH |
| **5M Expand RSS Footprint** | 2018.2 MiB | 878.9 MiB | **-56.5% (2.30x faster)** | Zero-copy packed vertex upload |
| **5M Sphere Live Metal Orbit** | — | **58.4 FPS** (p50=0.25 ms, p95=0.31 ms, RSS=1422.0 MiB) | 60 FPS Metal target | `OWZX_AUTO_ORBIT=1` live QRhi Metal viewport |
| **Cold Startup to First Frame** | 5,036 ms *(Win ref)* | 1,206 ms (1.21s) (RSS 370.8 MiB) | Zero QML warnings | Lazy dialogs (`CxDialogHost`) & native platform font |
| **Overhang Tower Preview Parse** | 1,658 ms (1.66s) | 66.0 ms | **-96.0% (25.12x faster)** | 697 layers with supports |
| **20x100k Grid Preview Parse** | 1,801 ms (1.80s) | 76.0 ms | **-95.8% (23.70x faster)** | 20 disjoint shells (2M tris) |
| **4-Plate Batch Slice (`multiplate`)** | — | 4,338 ms (4.34s) / 247.0 ms preview | Pipelined `startSliceAllPlates` | 1,372 layers across 4 plates (`76.1 MB` G-code) |

## 6. OWzx Slicing Progress-Bar Stages Breakdown (`5% → 80%`)

Measured directly from `SliceService::sliceStepTimeline()` across the **8 user-visible bottom progress-bar slicing phases** (`libslic3r` with engine patches `0021`–`0024`):

| Workload | `5%` Mesh (`网格分层`) | `15%` Walls (`内外墙`) | `25%` Infill Reg (`填充区域`) | `35%` Infill Path (`填充路径`) | `50%` Support (`生成支撑`) | `70%` Skirt (`裙边`) | `75%` Optimize (`优化路径`) | `80%` G-code (`生成G-code`) | Total Engine Slice / Preview |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **400k Sphere** | 75 ms (15.0%) | 92 ms (18.4%) | 31 ms (6.2%) | 117 ms (23.4%) | 5 ms (1.0%) | 2 ms (0.4%) | 4 ms (0.8%) | 173 ms (34.7%) | **546.0 ms** / 35.0 ms |
| **Orca Mascot (Real 3MF)** | 73 ms (6.5%) | 174 ms (15.6%) | 37 ms (3.3%) | 319 ms (28.6%) | 12 ms (1.1%) | 0 ms (0.0%) | 45 ms (4.0%) | 455 ms (40.8%) | **1,157 ms (1.16s)** / 56.0 ms |
| **Overhang Tower** | 20 ms (4.7%) | 2 ms (0.5%) | 4 ms (0.9%) | 18 ms (4.3%) | 103 ms (24.4%) | 5 ms (1.2%) | 5 ms (1.2%) | 265 ms (62.8%) | **468.0 ms** / 66.0 ms |
| **Jumbo 196mm (480 Layers)** | 7 ms (0.9%) | 3 ms (0.4%) | 32 ms (4.0%) | 99 ms (12.4%) | 1 ms (0.1%) | 1 ms (0.1%) | 30 ms (3.8%) | 626 ms (78.3%) | **970.0 ms** / 257.0 ms |
| **20x100k Grid** | 385 ms (19.7%) | 323 ms (16.6%) | 149 ms (7.6%) | 379 ms (19.4%) | 23 ms (1.2%) | 44 ms (2.3%) | 8 ms (0.4%) | 639 ms (32.8%) | **2,097 ms (2.10s)** / 76.0 ms |
| **4-Plate Batch (3MF)** | 539 ms (13.1%) | 603 ms (14.6%) | 226 ms (5.5%) | 891 ms (21.6%) | 275 ms (6.7%) | 47 ms (1.1%) | 46 ms (1.1%) | 1,500 ms (36.3%) | **4,338 ms (4.34s)** / 247.0 ms |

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
| **400k Sphere** | 30.0 ms | 0.00 ms | 2.00 ms | 199,082 | 22.0 ms | 1.3 us | 546.0 ms | 35.0 ms | 7.5 us | 100.9 MiB | 383.2 MiB |
| **2M Sphere** | 142.0 ms | 2.00 ms | 10.0 ms | 998,286 | 99.0 ms | 1.9 us | N/A | N/A | N/A | 551.0 MiB | N/A |
| **5M Sphere** | 324.0 ms | 7.00 ms | 26.0 ms | 2,497,614 | 233.0 ms | 6.2 us | N/A | N/A | N/A | 878.9 MiB | N/A |
| **20x100k Grid** | 117.0 ms | 2.00 ms | 9.00 ms | 992,280 | 95.0 ms | 1.5 us | 2,097 ms (2.10s) | 76.0 ms | 7.8 us | 1277.2 MiB | 1584.6 MiB |
| **Overhang Tower** | 45.0 ms | 0.00 ms | 1.00 ms | 115,600 | 14.0 ms | 1.0 us | 468.0 ms | 66.0 ms | 10.0 us | 671.2 MiB | 1152.1 MiB |
| **Jumbo 196mm (480 Layers)** | 6.00 ms | 0.00 ms | 0.00 ms | 20,280 | 2.00 ms | 0.7 us | 970.0 ms | 257.0 ms | 8.8 us | 1152.4 MiB | 2340.8 MiB |
| **Orca Mascot (Real 3MF)** | 439.0 ms | 0.00 ms | 1.00 ms | 128,342 | 14.0 ms | 1.3 us | 1,157 ms (1.16s) | 56.0 ms | 7.7 us | 2362.5 MiB | 2114.6 MiB |
| **4-Plate Batch (3MF)** | 527.0 ms | N/A | N/A | — | N/A | N/A | 4,338 ms (4.34s) | 247.0 ms | N/A | N/A | 2595.5 MiB |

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

