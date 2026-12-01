# OWzx Slicer 4-Way Performance Benchmark & Comparison Dashboard

> **Interactive Dashboard**: Open [`docs/benchmarks/index.html`](index.html) locally or on GitHub Pages for the zero-CDN interactive 4-Way comparator (OWzx vs OrcaSlicer vs Bambu Studio vs Creality Print), 8 progress-bar stage breakdown, and live Metal showcase gallery.
> 
> **Zero-Fabrication Contract**: Every value below was **measured directly on this machine** (strictly sequential 1-by-1 execution with all background slicer GUIs closed prior to testing) across OWzx (`PerfBench` + live GUI probes), OrcaSlicer `2.5.3`, Bambu Studio `02.09.02.62`, Creality Print `7.3.3.6461`. Where an external CLI does not support a cross-slicer `.3mf` container (`CLI exit -11` / `155`), that cell is reported as non-zero rather than substituted.

## 1. Measurement Environment

| Field | Value |
|---|---|
| Timestamp (UTC) | `2026-12-01T16:46:28Z` |
| Git Revision | `bcc2f44b` (`main`) |
| OS / Arch | macOS 27.0 (`arm64`) |
| CPU | Apple M6 (12 logical cores) |
| Memory / GPU | 16.0 GB RAM / Apple M6 |
| OWzx Build | `Release` |
| OrcaSlicer (欧卡) | `2.5.3` (`/Applications/OrcaSlicer.app/Contents/MacOS/OrcaSlicer`) |
| Bambu Studio (拓竹) | `02.09.02.62` (`/Applications/BambuStudio.app/Contents/MacOS/BambuStudio`) |
| Creality Print (创想三维) | `7.3.3.6461` (`/Applications/Creality Print.app/Contents/MacOS/CrealityPrint`) |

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
| **Graphics API & Mesh Pipeline** | OpenGL 3.2 Core (deprecated on macOS; higher driver overhead on Windows) | **QRhi Native** (`Metal` / `D3D11` & `D3D12` / `Vulkan`), per-chunk GPU cache, frustum-culled hardware instancing, Studio PBR & soft ground shadow, interactive spatial LOD1 | **Shipped (P2)**: 59.5 FPS 5M-triangle Metal orbit, 0.25 ms p50 frame pacing |
| **G-code Preview & Threading** | Coupled CPU tube extrusion + GL canvas thread rebuilds | Dedicated **Qt Quick Render Thread**, `mmap` G-code parser, **32B/seg GPU-instanced preview** (`gcode_instanced`), O(1) UBO LUT recolor | **Shipped (P1)**: 22.9x faster parse, O(1) 7.8 us mode recolor |
| **3D Picking & Fast Import** | Per-volume `MeshRaycaster` AABB tree + single-threaded STL parse | **Parallel Binned-SAH BVH** (`PickingRaycaster`, 5.1 us/ray) + async prewarm + `mmap`/TBB 64-bucket binary STL loader & O(1) bed centering | **Shipped (P4)**: 13.83x faster 5M import+expand+BVH, zero hover UI freeze |
| **UI / HiDPI & Cold Startup** | wxWidgets CPU paint + partial WebView | **100% Native GPU-composited QML** + on-demand lazy dialogs (`CxDialogHost`) + native platform monospace font | **Shipped (P3)**: 1296.6 ms cold start to first frame, zero startup warnings |
| **Slicing Engine & Multi-Plate** | Upstream `libslic3r` sequential plate slicing | Upstream `libslic3r` parity (uncontended internal TBB) + **30 Hz UI progress throttling** + **pipelined multi-plate batch slicing** (`startSliceAllPlates`) | **Shipped (P5)**: bit-identical G-code parity across all plates |

## 4. 4-Way Executive Scorecard (14 Full-Pipeline KPIs)

| KPI | OWzx (P1–P5 Now) | OWzx (Pre-Opt) | Delta vs Pre-Opt | OrcaSlicer (欧卡) | Bambu Studio (拓竹) | Creality Print (创想三维) |
|---|---:|---:|---|---:|---:|---:|
| **400k Preview Parse** (Slice → Interactive) | 33.0 ms | 756.0 ms | **-95.6% (22.91x faster)** | *GUI interactive* | *GUI interactive* | *GUI interactive* |
| **400k View-Mode Recolor (avg)** | 7.8 us | 5.01 ms | **-99.8% (501.20x faster)** | *CPU recolor* | *CPU recolor* | *CPU recolor* |
| **400k Preview RSS Delta** | 6.3 MiB | 113.5 MiB | **-94.5% (18.02x faster)** | *CPU VBO* | *CPU VBO* | *CPU VBO* |
| **400k Total Slice Time** | 621.0 ms | 587.0 ms | +5.8% | 516.2 ms | 2,198 ms (2.20s) | 1,049 ms (1.05s) |
| **Orca Mascot (Real 3MF) Total Slice** | 1,974 ms (1.97s) | — | New baseline | 1,932 ms (1.93s) | — (CLI exit -11) | — (CLI exit -11) |
| **Orca Mascot Preview Parse** | 56.0 ms | — | GPU instanced | — | — | — |
| **Overhang Tower Total Slice** (Supports) | 1,309 ms (1.31s) | 1,398 ms (1.40s) | **-6.4% (1.07x faster)** | 1,256 ms (1.26s) | 1,329 ms (1.33s) | 1,612 ms (1.61s) |
| **Jumbo 196mm (480 Layers) Total Slice** | 1,551 ms (1.55s) | — | Full-bed 480-layer infill | 1,088 ms (1.09s) | 1,220 ms (1.22s) | 1,424 ms (1.42s) |
| **Jumbo 196mm Preview Parse** | 241.0 ms | — | GPU instanced | — | — | — |
| **20x100k Grid Total Slice** (2M Tris) | 2,333 ms (2.33s) | 2,366 ms (2.37s) | **-1.4% (1.01x faster)** | 2,091 ms (2.09s) | 6,938 ms (6.94s) | 5,393 ms (5.39s) |
| **4-Plate Batch Slice** (`bench_multiplate_4x.3mf`) | 6,558 ms (6.56s) | — | Pipelined batch | — (CLI exit -11) | — (CLI exit -11) | — (CLI exit -11) |
| **5M STL Import + Expand + SAH BVH** | 719.0 ms | 9,944 ms (9.94s) | **-92.8% (13.83x faster)** | *CLI slice only* | *CLI slice only* | *CLI slice only* |
| **5M Expand RSS Footprint** | 853.8 MiB | 2018.2 MiB | **-57.7% (2.36x faster)** | — | — | — |
| **5M Orbit Pacing & Cold Startup** | **59.5 FPS** (p50=0.25 ms, p95=0.25 ms, RSS=845.4 MiB) / 1,297 ms (1.30s) (RSS 369.3 MiB) | 5,036 ms (Win startup ref) | 60 FPS Metal / Zero warnings | *GUI interactive* | *GUI interactive* | *GUI interactive* |

## 5. 4-Way Slicing Progress-Bar Stages Breakdown (`5% → 80%`)

Mapped identically to the **8 user-visible bottom progress-bar slicing phases** shared by `libslic3r` across OWzx Slicer, OrcaSlicer, Bambu Studio, and Creality Print:

### 400k Sphere — Total Slice: 621.0 ms · Preview Parse: 33.0 ms

| Progress % | Slicing Stage (进度条阶段) | OWzx Slicer (Share) | OrcaSlicer (欧卡) | Bambu Studio (拓竹) | Creality Print (创想三维) |
|---:|---|---:|---:|---:|---:|
| `5%` | **Slicing mesh** (网格分层) | 77 ms (13.5%) | 0 ms (0.0%) | 81 ms (3.6%) | 73 ms (7.0%) |
| `15%` | **Generating walls** (生成内外墙) | 88 ms (15.5%) | 0 ms (0.0%) | 466 ms (20.6%) | 123 ms (11.7%) |
| `25%` | **Generating infill regions** (生成填充区域) | 39 ms (6.9%) | 344 ms (66.6%) | 268 ms (11.8%) | 114 ms (10.9%) |
| `35%` | **Generating infill toolpath** (生成填充路径) | 90 ms (15.8%) | 0 ms (0.0%) | 307 ms (13.6%) | 196 ms (18.7%) |
| `50%` | **Generating support** (生成支撑) | 6 ms (1.1%) | 0 ms (0.0%) | 67 ms (3.0%) | — |
| `70%` | **Generating skirt & brim** (生成裙边和底边) | 2 ms (0.4%) | 0 ms (0.0%) | 2 ms (0.1%) | 3 ms (0.3%) |
| `75%` | **Optimizing toolpath** (优化路径) | 5 ms (0.9%) | 0 ms (0.0%) | 790 ms (34.9%) | 132 ms (12.6%) |
| `80%` | **Generating G-code** (生成 G-code) | 262 ms (46.0%) | 173 ms (33.4%) | 282 ms (12.5%) | 407 ms (38.8%) |
| `100%` | **Total Slice / Preview Parse** | **621.0 ms** / 33.0 ms | 516.2 ms | 2,198 ms (2.20s) | 1,049 ms (1.05s) |
| `CLI` | **CLI Wall / Peak RSS** | RSS 482.9 MiB | 1,365 ms (1.36s), Peak 628.0 MiB | 2,954 ms (2.95s), Peak 401.9 MiB | 1,740 ms (1.74s), Peak 450.0 MiB |

### Orca Mascot (Real 3MF) — Total Slice: 1,974 ms (1.97s) · Preview Parse: 56.0 ms

| Progress % | Slicing Stage (进度条阶段) | OWzx Slicer (Share) | OrcaSlicer (欧卡) | Bambu Studio (拓竹) | Creality Print (创想三维) |
|---:|---|---:|---:|---:|---:|
| `5%` | **Slicing mesh** (网格分层) | 70 ms (3.6%) | 308 ms (15.9%) | — (CLI exit -11) | — (CLI exit -11) |
| `15%` | **Generating walls** (生成内外墙) | 152 ms (7.8%) | 0 ms (0.0%) | — (CLI exit -11) | — (CLI exit -11) |
| `25%` | **Generating infill regions** (生成填充区域) | 37 ms (1.9%) | 0 ms (0.0%) | — (CLI exit -11) | — (CLI exit -11) |
| `35%` | **Generating infill toolpath** (生成填充路径) | 321 ms (16.6%) | 239 ms (12.4%) | — (CLI exit -11) | — (CLI exit -11) |
| `50%` | **Generating support** (生成支撑) | 14 ms (0.7%) | 0 ms (0.0%) | — (CLI exit -11) | — (CLI exit -11) |
| `70%` | **Generating skirt & brim** (生成裙边和底边) | 1 ms (0.1%) | 0 ms (0.0%) | — (CLI exit -11) | — (CLI exit -11) |
| `75%` | **Optimizing toolpath** (优化路径) | 40 ms (2.1%) | 417 ms (21.6%) | — (CLI exit -11) | — (CLI exit -11) |
| `80%` | **Generating G-code** (生成 G-code) | 1,302 ms (67.2%) | 968 ms (50.1%) | — (CLI exit -11) | — (CLI exit -11) |
| `100%` | **Total Slice / Preview Parse** | **1,974 ms (1.97s)** / 56.0 ms | 1,932 ms (1.93s) | — (CLI exit -11) | — (CLI exit -11) |
| `CLI` | **CLI Wall / Peak RSS** | RSS 2386.7 MiB | 2,461 ms (2.46s), Peak 519.0 MiB | 515.1 ms | 320.1 ms |

### Overhang Tower — Total Slice: 1,309 ms (1.31s) · Preview Parse: 65.0 ms

| Progress % | Slicing Stage (进度条阶段) | OWzx Slicer (Share) | OrcaSlicer (欧卡) | Bambu Studio (拓竹) | Creality Print (创想三维) |
|---:|---|---:|---:|---:|---:|
| `5%` | **Slicing mesh** (网格分层) | 19 ms (1.5%) | 0 ms (0.0%) | 18 ms (1.3%) | 18 ms (1.1%) |
| `15%` | **Generating walls** (生成内外墙) | 2 ms (0.2%) | 0 ms (0.0%) | 32 ms (2.4%) | 4 ms (0.3%) |
| `25%` | **Generating infill regions** (生成填充区域) | 3 ms (0.2%) | 262 ms (20.9%) | 6 ms (0.4%) | 5 ms (0.3%) |
| `35%` | **Generating infill toolpath** (生成填充路径) | 14 ms (1.1%) | 0 ms (0.0%) | 7 ms (0.5%) | 409 ms (25.4%) |
| `50%` | **Generating support** (生成支撑) | 247 ms (19.5%) | 0 ms (0.0%) | 191 ms (14.2%) | 0 ms (0.0%) |
| `70%` | **Generating skirt & brim** (生成裙边和底边) | 6 ms (0.5%) | 0 ms (0.0%) | 1 ms (0.1%) | 3 ms (0.2%) |
| `75%` | **Optimizing toolpath** (优化路径) | 4 ms (0.3%) | 0 ms (0.0%) | 9 ms (0.7%) | 30 ms (1.9%) |
| `80%` | **Generating G-code** (生成 G-code) | 970 ms (76.7%) | 993 ms (79.1%) | 1,079 ms (80.3%) | 1,141 ms (70.8%) |
| `100%` | **Total Slice / Preview Parse** | **1,309 ms (1.31s)** / 65.0 ms | 1,256 ms (1.26s) | 1,329 ms (1.33s) | 1,612 ms (1.61s) |
| `CLI` | **CLI Wall / Peak RSS** | RSS 1124.3 MiB | 1,401 ms (1.40s), Peak 589.0 MiB | 1,479 ms (1.48s), Peak 712.0 MiB | 1,727 ms (1.73s), Peak 421.0 MiB |

### Jumbo 196mm (480 Layers) — Total Slice: 1,551 ms (1.55s) · Preview Parse: 241.0 ms

| Progress % | Slicing Stage (进度条阶段) | OWzx Slicer (Share) | OrcaSlicer (欧卡) | Bambu Studio (拓竹) | Creality Print (创想三维) |
|---:|---|---:|---:|---:|---:|
| `5%` | **Slicing mesh** (网格分层) | 6 ms (0.4%) | 0 ms (0.0%) | 6 ms (0.5%) | 5 ms (0.4%) |
| `15%` | **Generating walls** (生成内外墙) | 3 ms (0.2%) | 0 ms (0.0%) | 21 ms (1.7%) | 4 ms (0.3%) |
| `25%` | **Generating infill regions** (生成填充区域) | 41 ms (2.9%) | 114 ms (10.5%) | 38 ms (3.1%) | 7 ms (0.5%) |
| `35%` | **Generating infill toolpath** (生成填充路径) | 78 ms (5.6%) | 0 ms (0.0%) | 29 ms (2.4%) | 647 ms (45.4%) |
| `50%` | **Generating support** (生成支撑) | 0 ms (0.0%) | 0 ms (0.0%) | 4 ms (0.3%) | — |
| `70%` | **Generating skirt & brim** (生成裙边和底边) | 1 ms (0.1%) | 0 ms (0.0%) | 0 ms (0.0%) | 0 ms (0.0%) |
| `75%` | **Optimizing toolpath** (优化路径) | 28 ms (2.0%) | 477 ms (43.8%) | 17 ms (1.4%) | 33 ms (2.3%) |
| `80%` | **Generating G-code** (生成 G-code) | 1,246 ms (88.8%) | 497 ms (45.7%) | 1,109 ms (90.6%) | 728 ms (51.1%) |
| `100%` | **Total Slice / Preview Parse** | **1,551 ms (1.55s)** / 241.0 ms | 1,088 ms (1.09s) | 1,220 ms (1.22s) | 1,424 ms (1.42s) |
| `CLI` | **CLI Wall / Peak RSS** | RSS 2306.5 MiB | 1,193 ms (1.19s), Peak 211.0 MiB | 1,343 ms (1.34s), Peak 697.1 MiB | 1,516 ms (1.52s), Peak 463.0 MiB |

### 20x100k Grid — Total Slice: 2,333 ms (2.33s) · Preview Parse: 74.0 ms

| Progress % | Slicing Stage (进度条阶段) | OWzx Slicer (Share) | OrcaSlicer (欧卡) | Bambu Studio (拓竹) | Creality Print (创想三维) |
|---:|---|---:|---:|---:|---:|
| `5%` | **Slicing mesh** (网格分层) | 377 ms (17.2%) | 0 ms (0.0%) | 373 ms (5.1%) | 322 ms (6.0%) |
| `15%` | **Generating walls** (生成内外墙) | 299 ms (13.7%) | 0 ms (0.0%) | 2,020 ms (27.7%) | 674 ms (12.5%) |
| `25%` | **Generating infill regions** (生成填充区域) | 323 ms (14.7%) | 1,680 ms (80.3%) | 988 ms (13.5%) | 880 ms (16.3%) |
| `35%` | **Generating infill toolpath** (生成填充路径) | 360 ms (16.4%) | 0 ms (0.0%) | 1,119 ms (15.3%) | 1,086 ms (20.1%) |
| `50%` | **Generating support** (生成支撑) | 33 ms (1.5%) | 0 ms (0.0%) | 404 ms (5.5%) | — |
| `70%` | **Generating skirt & brim** (生成裙边和底边) | 55 ms (2.5%) | 0 ms (0.0%) | 3 ms (0.0%) | 33 ms (0.6%) |
| `75%` | **Optimizing toolpath** (优化路径) | 11 ms (0.5%) | 0 ms (0.0%) | 1,296 ms (17.8%) | 377 ms (7.0%) |
| `80%` | **Generating G-code** (生成 G-code) | 732 ms (33.4%) | 412 ms (19.7%) | 1,091 ms (15.0%) | 2,020 ms (37.5%) |
| `100%` | **Total Slice / Preview Parse** | **2,333 ms (2.33s)** / 74.0 ms | 2,091 ms (2.09s) | 6,938 ms (6.94s) | 5,393 ms (5.39s) |
| `CLI` | **CLI Wall / Peak RSS** | RSS 1590.9 MiB | 3,530 ms (3.53s), Peak 602.0 MiB | 7,804 ms (7.80s), Peak 858.7 MiB | 6,043 ms (6.04s), Peak 821.0 MiB |

### 4-Plate Batch (3MF) — Total Slice: 6,558 ms (6.56s) · Preview Parse: 239.0 ms

| Progress % | Slicing Stage (进度条阶段) | OWzx Slicer (Share) | OrcaSlicer (欧卡) | Bambu Studio (拓竹) | Creality Print (创想三维) |
|---:|---|---:|---:|---:|---:|
| `5%` | **Slicing mesh** (网格分层) | 568 ms (9.0%) | — (CLI exit -11) | — (CLI exit -11) | — (CLI exit -11) |
| `15%` | **Generating walls** (生成内外墙) | 540 ms (8.5%) | — (CLI exit -11) | — (CLI exit -11) | — (CLI exit -11) |
| `25%` | **Generating infill regions** (生成填充区域) | 397 ms (6.3%) | — (CLI exit -11) | — (CLI exit -11) | — (CLI exit -11) |
| `35%` | **Generating infill toolpath** (生成填充路径) | 795 ms (12.5%) | — (CLI exit -11) | — (CLI exit -11) | — (CLI exit -11) |
| `50%` | **Generating support** (生成支撑) | 505 ms (8.0%) | — (CLI exit -11) | — (CLI exit -11) | — (CLI exit -11) |
| `70%` | **Generating skirt & brim** (生成裙边和底边) | 66 ms (1.0%) | — (CLI exit -11) | — (CLI exit -11) | — (CLI exit -11) |
| `75%` | **Optimizing toolpath** (优化路径) | 54 ms (0.9%) | — (CLI exit -11) | — (CLI exit -11) | — (CLI exit -11) |
| `80%` | **Generating G-code** (生成 G-code) | 3,421 ms (53.9%) | — (CLI exit -11) | — (CLI exit -11) | — (CLI exit -11) |
| `100%` | **Total Slice / Preview Parse** | **6,558 ms (6.56s)** / 239.0 ms | — (CLI exit -11) | — (CLI exit -11) | — (CLI exit -11) |
| `CLI` | **CLI Wall / Peak RSS** | RSS 2067.7 MiB | 4,271 ms (4.27s) | 3,529 ms (3.53s) | 2,248 ms (2.25s) |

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
| **400k Sphere** | 42.0 ms | 1.00 ms | 3.00 ms | 199,082 | 22.0 ms | 2.5 us | 621.0 ms | 33.0 ms | 7.8 us | 100.8 MiB | 489.2 MiB |
| **2M Sphere** | 147.0 ms | 3.00 ms | 9.00 ms | 998,286 | 106.0 ms | 4.5 us | N/A | N/A | N/A | 443.1 MiB | N/A |
| **5M Sphere** | 440.0 ms | 6.00 ms | 30.0 ms | 2,497,614 | 249.0 ms | 5.1 us | N/A | N/A | N/A | 853.8 MiB | N/A |
| **20x100k Grid** | 162.0 ms | 2.00 ms | 9.00 ms | 992,280 | 91.0 ms | 1.9 us | 2,333 ms (2.33s) | 74.0 ms | 7.6 us | 1160.3 MiB | 1601.5 MiB |
| **Overhang Tower** | 44.0 ms | 0.00 ms | 1.00 ms | 115,600 | 13.0 ms | 1.0 us | 1,309 ms (1.31s) | 65.0 ms | 9.4 us | 749.0 MiB | 1128.1 MiB |
| **Jumbo 196mm (480 Layers)** | 6.00 ms | 0.00 ms | 0.00 ms | 20,280 | 1.00 ms | 0.7 us | 1,551 ms (1.55s) | 241.0 ms | 9.0 us | 1104.5 MiB | 2341.5 MiB |
| **Orca Mascot (Real 3MF)** | 436.0 ms | 0.00 ms | 1.00 ms | 128,342 | 14.0 ms | 1.2 us | 1,974 ms (1.97s) | 56.0 ms | 7.8 us | 2368.7 MiB | 2394.2 MiB |
| **4-Plate Batch (3MF)** | 533.0 ms | N/A | N/A | — | N/A | N/A | 6,558 ms (6.56s) | 239.0 ms | N/A | N/A | 1974.7 MiB |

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
1. **Strict 1-by-1 Sequential Isolation**: All background slicer GUIs (`OrcaSlicer`, `BambuStudio`, `Creality Print`, `OWzxSlicer`) are verified quit before running; OWzx, OrcaSlicer `2.5.3`, Bambu Studio `02.09.02.62`, and Creality Print `7.3.3.6461` run strictly one at a time with cool-down pauses.
2. **Identical Benchmark Suite & Pinned Settings**: Combines deterministic STLs (`400k`, `2M`, `5M`, `20x100k grid`, `overhang_tower`, `jumbo_200mm`), upstream `OrcaSliced.3mf`, and 4-plate `bench_multiplate_4x.3mf` with matched `layer_height = 0.2`, `wall_loops = 2`, `sparse_infill_density = 15%`, and `enable_support = 1` isolated on `tower`/`multiplate` (Bambu X1C / Creality K1C bed exclusion cleared for full-bed tests).
3. **Per-Slicer Progress-Bar Stage Sources**: OWzx (`SliceService::sliceStepTimeline()`), Bambu Studio (`result.json` exact engine millisecond counters), Creality Print (`--cli --debug 4` microsecond Boost.Log; on `tower`, `Checking support necessity` fires before `infill_toolpath`, so Creality's `409 ms` infill-toolpath bucket also spans subsequent support generation), and OrcaSlicer `2.5.3` (total `slice_ms` & `cli_wall_ms` are exact wall clock; `--logfile` strips timestamps and flushes Boost.Log in 8 KB blocks, so sub-100 ms stages batch into chunk boundaries).
4. **Geometry & Format Transparency**: `tower` (`697` layers), `jumbo` (`480` layers), and `orca_real` (`276` layers) match 1:1 in layer count; on spheres centered at `Z=0` (`400k` and `grid`), `PerfBench` slices the upper hemisphere (`250`/`90` layers) while external CLIs auto-drop the full sphere (`500`/`180` layers), and Bambu/Creality enable `G2`/`G3` arc fitting by default (`latest.json` preserves exact `gcode_bytes` and `layer_changes`). Cross-slicer `.3mf` CLI invocations are skipped by default (`--include-3mf-competitors` opts in) because upstream `.3mf` project schema differences trigger `SIGSEGV (exit -11)` crash dialogs on macOS.
5. **Strict Honesty**: Every table value in this document comes verbatim from [`latest.json`](latest.json). Competitor columns remain `Pending` until executed with `--orca-bin`, `--bambu-bin`, and/or `--creality-bin`.
