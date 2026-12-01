<div align="center">

# OWzx Slicer (`3DPrinter_Qt6`)

**Modern Qt 6.12 + QML + QRhi Desktop 3D Printing Slicer powered by upstream OrcaSlicer `libslic3r`**  
**基于 `Qt 6.12 + QML + QRhi` 与上游 `OrcaSlicer / libslic3r` 内核打造的原生高性能桌面 3D 打印切片软件**

[![Qt](https://img.shields.io/badge/Qt-6.12.0-41CD52?logo=qt&logoColor=white)](#build--run--构建与运行)
[![Graphics](https://img.shields.io/badge/QRhi-Metal%20%7C%20D3D11%2FD3D12%20%7C%20Vulkan-0EA5E9)](#architecture-p1p5--核心架构)
[![Engine](https://img.shields.io/badge/Engine-OrcaSlicer%20libslic3r-F59E0B)](#source-truth-migration--源码真值迁移)
[![Platform](https://img.shields.io/badge/Platform-Windows%20%7C%20macOS%20Apple%20Silicon-6366F1)](#build--run--构建与运行)
[![Benchmarks](https://img.shields.io/badge/Benchmarks-7--Scenario%204--Way%20Verified-10B981)](docs/benchmarks/README.md)

[Live Metal Showcase](#live-metal-showcase--metal-实机效果展示) ·
[7-Scenario Benchmark Suite](#representative-7-scenario-benchmark-suite--7-大代表测试场景) ·
[4-Way Scorecard](#performance-scorecard-p1p5--四方对比总览-14-项核心指标) ·
[8 Slicing Progress Stages](#slicing-progress-bar-stages-comparison-5--80--切片进度条-8-大阶段四方对比) ·
[Interactive Dashboard](docs/benchmarks/index.html) ·
[Build & Run](#build--run--构建与运行)

</div>

---

OWzx Slicer pairs upstream **OrcaSlicer `libslic3r`** slicing accuracy (pin-for-pin G-code parity) with a modern **100% native Qt 6.12 QML + QRhi** architecture (`Metal` on macOS, `D3D11` / `D3D12` on Windows, `Vulkan` on Linux) — built to benchmark transparently head-to-head against **OrcaSlicer（欧卡）**, **Bambu Studio（拓竹）**, and **Creality Print（创想三维）** across every stage from STL/3MF import and 8 bottom progress-bar slicing phases (`5%` → `80%`) to GPU-instanced preview.

OWzx Slicer 将上游 **OrcaSlicer `libslic3r`** 引擎的切片真值能力与 **Qt 6.12 QML + QRhi** 原生硬件加速架构深度融合（macOS 上运行原生 `Metal`，Windows 上运行原生 `D3D11 / D3D12`），并提供与 **OrcaSlicer（欧卡）**、**Bambu Studio（拓竹）**、**Creality Print（创想三维开源项目）** 同机对照的全链路与**进度条 8 大切片阶段**实测看板。

---

## Live Metal Showcase · Metal 实机效果展示

Captured directly from live `OWzxSlicer` (`Release`, `QRhi Metal` backend on Apple Silicon) after completing **P1–P5**:

| 5M-Triangle Sphere · QRhi Studio PBR | GPU-Instanced G-code Preview (373k+ segs) | Overhang Tower · Textured K1C PEI Plate |
|---|---|---|
| ![5M Sphere Metal Viewport](docs/assets/showcase/prepare_5m_metal.png) | ![Instanced G-code Preview Metal](docs/assets/showcase/preview_instanced_metal.png) | ![Overhang Tower Metal Viewport](docs/assets/showcase/prepare_tower_metal.png) |
| Chunked GPU cache + frustum-culled instancing + Studio PBR & soft ground shadow + spatial LOD1 (`59.5 FPS` orbit, `0.25 ms` p50). | `mmap` parser + **32 B/seg** hardware instancing (`gcode_instanced`) + **O(1)** UBO LUT mode recolor (`7.6 us`–`9.4 us`). | Native QML workspace + Creality K1C PEI plate + parallel Binned-SAH BVH 3D picking (`0.7 us`–`5.1 us` p50/ray). |

---

## Representative 7-Scenario Benchmark Suite · 7 大代表测试场景

To cover every stage of the desktop slicing pipeline — ultra-high triangle counts, heavy supports, oversized full-bed infill, multi-island toolpath jumps, real multi-extruder `.3mf`, and multi-plate batch scheduling — [`PerfBench`](tests/PerfBench.cpp) and [`run_benchmark_dashboard.py`](scripts/perf/run_benchmark_dashboard.py) test these **7 standardized scenarios**:

| Key | Model / Scenario | Source | Scale & Workload Characteristics | Key Progress-Bar & Pipeline Focus |
|---|---|---|---|---|
| `400k` | **400k Sphere** (`bench_sphere_400k.stl`) | [`gen_benchmark_models.py`](scripts/perf/gen_benchmark_models.py) | 400k tris, Ø100 mm balanced baseline (Pre-Opt delta anchor) | All 8 progress stages (`5%`–`80%`) + Preview Parse + Mode Recolor |
| `orca_real` | **Orca Mascot** (`OrcaSliced.3mf`, `3.0 MB`) | **Upstream OrcaSlicer repo** | Real multi-part (`30+` parts), 3-extruder `3MF`, `276` layers | `15% Walls`, `25%/35% Infill toolpath`, `75% Optimize`, `80% G-code` |
| `tower` | **Overhang Tower** (`bench_overhang_tower.stl`) | [`gen_benchmark_models.py`](scripts/perf/gen_benchmark_models.py) | 230,400 tris, 200 overhanging levels (`enable_support=true`, `697` layers) | **`50% Generating support`** + `80% Generating G-code` |
| `jumbo` | **Jumbo 196mm Block** (`bench_jumbo_200mm.stl`) | [`gen_benchmark_models.py`](scripts/perf/gen_benchmark_models.py) | `196×196×96 mm` full-bed stepped block (`480` layers, **`76.8 MB` G-code**) | `25%/35% Infill`, `70% Skirt`, `80% Generating G-code`, 480-layer Preview |
| `grid` | **20x100k Island Grid** (`bench_grid_20x100k.stl`) | [`gen_benchmark_models.py`](scripts/perf/gen_benchmark_models.py) | 20 disjoint `100k` shells across full bed (`2M` tris) | `5% Slicing mesh`, `15% Walls`, `75% Optimize`, SAH BVH picking |
| `5m` | **5M Ultra-Dense Sphere** (`bench_sphere_5m.stl`) | [`gen_benchmark_models.py`](scripts/perf/gen_benchmark_models.py) | `5M` tris (`238 MB` binary STL) | `mmap`+TBB STL load, chunked GPU cache & LOD1 (`59.5 FPS` Metal orbit) |
| `multiplate` | **4-Plate Batch** (`bench_multiplate_4x.3mf`) | Exported by [`PerfBench`](tests/PerfBench.cpp) | Plate 0 `400k` + Plate 1 `tower` + Plate 2 `OrcaSliced` + Plate 3 `grid` (`1,372` layers) | `SliceService::startSliceAllPlates` pipelined batch + 4-plate preview |

---

## Performance Scorecard (P1–P5) · 四方对比总览（14 项核心指标）

Measured live on **`macOS 27.0 arm64` (`Apple M6`, 12 logical cores, 16.0 GB RAM, `Release`)** comparing OWzx Pre-Opt ([`baseline_pre_opt.json`](docs/benchmarks/baseline_pre_opt.json)) vs OWzx P1–P5 ([`latest.json`](docs/benchmarks/latest.json)) alongside **strictly sequential 1-by-1 CLI runs** of **OrcaSlicer `2.5.3`（欧卡）**, **Bambu Studio `02.09.02.62`（拓竹）**, and **Creality Print `7.3.3.6461`（创想三维）** on the exact same machine:

> **Zero Fabrication Policy · 同机逐个实测原则**: All background slicer GUIs were closed prior to benchmarking and each binary ran strictly one at a time (`strict_sequential_1_by_1`) under matched `0.20mm / 2 walls / 15% infill` parameters. Every metric below comes verbatim from [`latest.json`](docs/benchmarks/latest.json) and [`docs/benchmarks/README.md`](docs/benchmarks/README.md). External slicers report pure engine slicing time (`slice_ms`; full `cli_wall_ms` including process boot is also recorded in [`latest.json`](docs/benchmarks/latest.json)), while cross-slicer `.3mf` cases where an external CLI exits with `SIGSEGV (exit -11)` remain marked explicitly rather than substituted.

| KPI / 实测指标 | OWzx (Pre-Opt) | OWzx (P1–P5 Now) | OWzx Gain (提升) | OrcaSlicer (欧卡 `2.5.3`) | Bambu Studio (拓竹 `02.09`) | Creality Print (创想三维 `7.3.3`) |
|---|---:|---:|---|---:|---:|---:|
| **400k Preview Parse** (Slice → Interactive) | `756.0 ms` | **`33.0 ms`** | **-95.6% (`22.91x faster`)** | *GUI interactive* | *GUI interactive* | *GUI interactive* |
| **400k View-Mode Recolor (avg)** | `5.01 ms` | **`7.8 us`** | **-99.8%** (`O(1)` UBO LUT) | *CPU recolor* | *CPU recolor* | *CPU recolor* |
| **400k Preview RSS Delta** | `113.5 MiB` | **`6.3 MiB`** | **-94.5% RSS delta** (`489.2 MiB` peak) | *CPU VBO* | *CPU VBO* | *CPU VBO* |
| **400k Total Slice Time** | `587.0 ms` | **`621.0 ms`** | `10,532,209 B` G-code parity | **`516.2 ms`** (`CLI 1,365 ms`) | `2,198 ms` (`CLI 2,954 ms`) | `1,049 ms` (`CLI 1,740 ms`) |
| **Orca Mascot (Real 3MF) Total Slice** | — | **`1,974 ms`** (`1.97s`) | Preview parse **`56.0 ms`** | **`1,932 ms`** (`CLI 2,461 ms`) | `— (CLI exit -11)` | `— (CLI exit -11)` |
| **Overhang Tower Total Slice** (`enable_support`) | `1,398 ms` | **`1,309 ms`** (`1.31s`) | Preview parse **`65.0 ms`** (`-96.1%` vs `1,658 ms`) | **`1,256 ms`** (`CLI 1,401 ms`) | `1,329 ms` (`CLI 1,479 ms`) | `1,612 ms` (`CLI 1,727 ms`) |
| **Jumbo 196mm (480 Layers) Total Slice** | — | **`1,551 ms`** (`1.55s`) | Preview parse **`241.0 ms`** (`76.77 MB` G-code) | **`1,088 ms`** (`CLI 1,193 ms`) | `1,220 ms` (`CLI 1,343 ms`) | `1,424 ms` (`CLI 1,516 ms`) |
| **20x100k Grid Total Slice** (`2M` tris) | `2,366 ms` | **`2,333 ms`** (`2.33s`) | Preview parse **`74.0 ms`** (`-95.9%` vs `1,801 ms`) | **`2,091 ms`** (`CLI 3,530 ms`) | `6,938 ms` (`CLI 7,804 ms`) | `5,393 ms` (`CLI 6,043 ms`) |
| **4-Plate Batch Slice** (`bench_multiplate_4x.3mf`) | — | **`6,558 ms`** (`6.56s`) | Pipelined batch (`239.0 ms` 4-plate preview) | `— (CLI exit -11)` | `— (CLI exit -11)` | `— (CLI exit -11)` |
| **5M STL Import + Expand + SAH BVH** | `9,944 ms` (`9.94s`) | **`719.0 ms`** | **-92.8% (`13.83x faster`)** | *CLI slice only* | *CLI slice only* | *CLI slice only* |
| **5M Expand RSS Footprint** | `2,018.2 MiB` | **`853.8 MiB`** | **-57.7%** (`1.14 GiB` saved) | — | — | — |
| **5M Sphere Live Metal Orbit** (`OWZX_AUTO_ORBIT=1`) | — | **`59.5 FPS`** | **`p50=0.25 ms`, `p95=0.25 ms`, `max=0.99 ms`** | *GUI interactive* | *GUI interactive* | *GUI interactive* |
| **Cold Startup to First Frame** (`--open-page home`) | `5,036 ms` *(Win ref)* | **`1,296.6 ms`** (`1.30s`) | **`idle RSS 369.3 MiB`, `0` QML warnings** | *GUI interactive* | *GUI interactive* | *GUI interactive* |
| **Normalized G-code Output Parity** | Bit-identical | **Bit-identical** | `400k`: `10,532,209 B` · `grid`: `24,534,438 B` · `tower`: `21,139,481 B` | Reference baseline | Upstream sibling (`G2`/`G3`) | Upstream sibling (`G2`/`G3`) |

---

## Slicing Progress-Bar Stages Comparison (`5% → 80%`) · 切片进度条 8 大阶段四方对比

Mapped 1:1 to the exact **8 user-visible bottom progress-bar slicing phases** (`libslic3r::PrintBase::set_status`) shared across OWzx Slicer, OrcaSlicer, Bambu Studio, and Creality Print (`5% Slicing mesh` → `15% Generating walls` → `25% Generating infill regions` → `35% Generating infill toolpath` → `50% Generating support` → `70% Generating skirt & brim` → `75% Optimizing toolpath` → `80% Generating G-code`):

![4-Way Slicing Progress-Bar Stages](docs/benchmarks/charts/slicing_stages_4way.svg)

| Workload / Slicer | `5%` Slicing Mesh (网格分层) | `15%` Generating Walls (内外墙) | `25%` Infill Regions (填充区域) | `35%` Infill Toolpath (填充路径) | `50%` Support (支撑) | `70%` Skirt & Brim (裙边底边) | `75%` Optimize (路径优化) | `80%` Generating G-code (生成G-code) | Engine Slice / Preview Parse |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **400k · OWzx** | `77 ms` (13.5%) | `88 ms` (15.5%) | `39 ms` (6.9%) | `90 ms` (15.8%) | `6 ms` (1.1%) | `2 ms` (0.4%) | `5 ms` (0.9%) | `262 ms` (46.0%) | **`621 ms`** / **`33 ms`** |
| **400k · OrcaSlicer `2.5.3`** | `0 ms`* | `0 ms`* | `344 ms` (66.6%)* | `0 ms`* | `0 ms`* | `0 ms`* | `0 ms`* | `173 ms` (33.4%) | **`516.2 ms`** (`CLI 1,365 ms`) |
| **400k · Bambu Studio `02.09`** | `81 ms` (3.6%) | `466 ms` (20.6%) | `268 ms` (11.8%) | `307 ms` (13.6%) | `67 ms` (3.0%) | `2 ms` (0.1%) | `790 ms` (34.9%) | `282 ms` (12.5%) | **`2,198 ms`** (`CLI 2,954 ms`) |
| **400k · Creality Print `7.3.3`** | `73 ms` (7.0%) | `123 ms` (11.7%) | `114 ms` (10.9%) | `196 ms` (18.7%) | `—` | `3 ms` (0.3%) | `132 ms` (12.6%) | `407 ms` (38.8%) | **`1,049 ms`** (`CLI 1,740 ms`) |
| **Tower · OWzx** | `19 ms` (1.5%) | `2 ms` (0.2%) | `3 ms` (0.2%) | `14 ms` (1.1%) | **`247 ms` (19.5%)** | `6 ms` (0.5%) | `4 ms` (0.3%) | `970 ms` (76.7%) | **`1,309 ms`** / **`65 ms`** |
| **Tower · OrcaSlicer `2.5.3`** | `0 ms`* | `0 ms`* | `262 ms` (20.9%)* | `0 ms`* | `0 ms`* | `0 ms`* | `0 ms`* | `993 ms` (79.1%) | **`1,256 ms`** (`CLI 1,401 ms`) |
| **Tower · Bambu Studio `02.09`** | `18 ms` (1.3%) | `32 ms` (2.4%) | `6 ms` (0.4%) | `7 ms` (0.5%) | **`191 ms` (14.2%)** | `1 ms` (0.1%) | `9 ms` (0.7%) | `1,079 ms` (80.3%) | **`1,329 ms`** (`CLI 1,479 ms`) |
| **Tower · Creality Print `7.3.3`** | `18 ms` (1.1%) | `4 ms` (0.3%) | `5 ms` (0.3%) | `409 ms` (25.4%)† | `0 ms`† | `3 ms` (0.2%) | `30 ms` (1.9%) | `1,141 ms` (70.8%) | **`1,612 ms`** (`CLI 1,727 ms`) |
| **Jumbo (480L) · OWzx** | `6 ms` (0.4%) | `3 ms` (0.2%) | `41 ms` (2.9%) | `78 ms` (5.6%) | `0 ms` (0.0%) | `1 ms` (0.1%) | `28 ms` (2.0%) | **`1,246 ms` (88.8%)** | **`1,551 ms`** / **`241 ms`** |
| **Jumbo (480L) · OrcaSlicer `2.5.3`** | `0 ms`* | `0 ms`* | `114 ms` (10.5%)* | `0 ms`* | `0 ms`* | `0 ms`* | `477 ms` (43.8%)* | `497 ms` (45.7%) | **`1,088 ms`** (`CLI 1,193 ms`) |
| **Jumbo (480L) · Bambu Studio `02.09`** | `6 ms` (0.5%) | `21 ms` (1.7%) | `38 ms` (3.1%) | `29 ms` (2.4%) | `4 ms` (0.3%) | `0 ms` (0.0%) | `17 ms` (1.4%) | `1,109 ms` (90.6%) | **`1,220 ms`** (`CLI 1,343 ms`) |
| **Jumbo (480L) · Creality Print `7.3.3`** | `5 ms` (0.4%) | `4 ms` (0.3%) | `7 ms` (0.5%) | `647 ms` (45.4%) | `—` | `0 ms` (0.0%) | `33 ms` (2.3%) | `728 ms` (51.1%) | **`1,424 ms`** (`CLI 1,516 ms`) |
| **20x100k Grid · OWzx** | **`377 ms` (17.2%)** | `299 ms` (13.7%) | `323 ms` (14.7%) | `360 ms` (16.4%) | `33 ms` (1.5%) | `55 ms` (2.5%) | `11 ms` (0.5%) | `732 ms` (33.4%) | **`2,333 ms`** / **`74 ms`** |
| **20x100k Grid · OrcaSlicer `2.5.3`** | `0 ms`* | `0 ms`* | `1,680 ms` (80.3%)* | `0 ms`* | `0 ms`* | `0 ms`* | `0 ms`* | `412 ms` (19.7%) | **`2,091 ms`** (`CLI 3,530 ms`) |
| **20x100k Grid · Bambu Studio `02.09`** | `373 ms` (5.1%) | `2,020 ms` (27.7%) | `988 ms` (13.5%) | `1,119 ms` (15.3%) | `404 ms` (5.5%) | `3 ms` (0.0%) | `1,296 ms` (17.8%) | `1,091 ms` (15.0%) | **`6,938 ms`** (`CLI 7,804 ms`) |
| **20x100k Grid · Creality Print `7.3.3`** | `322 ms` (6.0%) | `674 ms` (12.5%) | `880 ms` (16.3%) | `1,086 ms` (20.1%) | `—` | `33 ms` (0.6%) | `377 ms` (7.0%) | `2,020 ms` (37.5%) | **`5,393 ms`** (`CLI 6,043 ms`) |
| **OWzx · Orca Mascot (3MF)** | `70 ms` (3.6%) | `152 ms` (7.8%) | `37 ms` (1.9%) | `321 ms` (16.6%) | `14 ms` (0.7%) | `1 ms` (0.1%) | `40 ms` (2.1%) | `1,302 ms` (67.2%) | **`1,974 ms`** / **`56 ms`** *(Orca `1,932 ms`)* |
| **OWzx · 4-Plate Batch (3MF)** | `568 ms` (9.0%) | `540 ms` (8.5%) | `397 ms` (6.3%) | `795 ms` (12.5%) | `505 ms` (8.0%) | `66 ms` (1.0%) | `54 ms` (0.9%) | `3,421 ms` (53.9%) | **`6,558 ms`** / **`239 ms`** *(External CLI `-11`)* |

> *Notes / 实测口径说明*:  
> `*` OrcaSlicer `2.5.3` strips Boost.Log timestamps under `--logfile` and flushes in 8 KB blocks, so sub-stages flush in coarse chunks while total engine `slice_ms` & `cli_wall_ms` are exact wall clock. Bambu Studio uses exact `result.json` engine ms counters; Creality Print uses microsecond Boost.Log timestamps (`†` on `tower`, Creality logs `Generating support` immediately before `infill_toolpath`, so support + infill path time merges into the `409 ms` bucket).  
> `tower` (`697` layers), `jumbo` (`480` layers), and `orca_real` (`276` layers) match 1:1 in layer count; on `Z=0`-centered spheres (`400k`, `grid`), `PerfBench` slices the upper hemisphere (`250`/`90` layers) while external CLIs auto-drop the full sphere (`500`/`180` layers), and Bambu/Creality enable `G2`/`G3` arc fitting by default.  
> Open **[`docs/benchmarks/README.md`](docs/benchmarks/README.md#5-4-way-slicing-progress-bar-stages-breakdown-5--80)** for all 6 per-workload tables + CLI Peak RSS, or open **[`docs/benchmarks/index.html`](docs/benchmarks/index.html)** for interactive bilingual switching!

<details>
<summary><strong>Visual Benchmark Charts (SVG) · 点击展开全部 4 张详细 Pipeline 与 Scaling 图表</strong></summary>

#### P1–P5 Optimization Tracker
![P1-P5 Optimization Tracker](docs/benchmarks/charts/optimization_tracker.svg)

#### Pipeline Stage Latency Breakdown
![Pipeline Stage Latency Breakdown](docs/benchmarks/charts/pipeline_stages.svg)

#### Large-Model Scaling (400k → 2M → 5M Triangles)
![Large-Model Scaling](docs/benchmarks/charts/large_model_scaling.svg)

#### Slicing Engine Step Profile (`slice_steps_ms`)
![Slice Engine Step Profile](docs/benchmarks/charts/slice_step_profile.svg)

</details>

---

## Architecture (P1–P5) · 核心架构

```mermaid
flowchart LR
  STL["mmap + TBB 64-Bucket Fast STL & 3MF Reader"] --> STORE["Immutable SceneRenderStore Snapshots"]
  STORE --> QRHI["Dedicated QRhi Render Thread (Metal / D3D11 / D3D12 / Vulkan)"]
  STORE --> BVH["Parallel Binned-SAH BVH Picking (async prewarm, ~0.001-0.004 ms/ray)"]
  QRHI --> PBR["P2: Chunked GPU Cache + Frustum Instancing + Studio PBR + Spatial LOD1"]
  GCODE["P1: mmap G-code Parser -> 32B/seg Instance Buffer"] --> INST["GPU-Instanced Preview + O(1) UBO LUT Recolor"]
  SLICE["P5: Upstream libslic3r (Internal TBB) + 30Hz Throttle + Pipelined Multi-Plate Queue"] --> GCODE
  PBR --> QML["P3: 100% Native GPU-Composited QML UI (On-Demand CxDialogHost)"]
  INST --> QML
```

### Advantage Matrix vs Legacy Desktop Slicers · 相对传统架构的核心优势

- **Native Modern GPU Backends (QRhi vs OpenGL 3.2)**: Runs on **Apple Metal** (macOS) and **Direct3D 11 / 12** (Windows) via Qt 6.12 `QRhi`, enabling true hardware instancing (`drawIndexedInstanced`), frustum culling, spatial LOD1 during camera drag (`59.5 FPS` on 5M tris, `0.25 ms` p50), and Studio PBR shading with soft ground contact shadows.
- **32-Byte Hardware-Instanced Toolpath Preview (P1)**: Instead of CPU-expanding millions of extrusion tubes into gigabyte vertex buffers, OWzx streams `mmap` G-code into compact 32-byte per-segment GPU instances (`gcode_instanced.{vert,frag}`). Switching between line-type, speed, volumetric flow, and layer-height color modes updates a single Uniform Buffer Object in **~7.6–9.4 us**.
- **Lock-Free Render Separation + Fast SAH BVH (P4)**: Heavy STL parsing runs via memory-mapped parallel TBB buckets (`BinaryStlFastReader`), bed centering completes in O(1) from precomputed extents, and Binned-SAH BVH (`PickingRaycaster`) builds asynchronously off the UI thread with `0 ms` hover freeze.
- **Zero-Warning Lazy QML Shell (P3)**: Secondary dialogs mount lazily on demand via `CxDialogHost`, cutting startup allocations and delivering a `1,296.6 ms` cold start (`369.3 MiB` idle RSS) with zero startup QML/font/color warnings.
- **Pipelined Multi-Plate Batch Slicing with Exact G-code Parity (P5)**: `SliceService::startSliceAllPlates` serializes only the non-reentrant `libslic3r` engine critical section (so each plate uses all CPU cores via internal TBB without touching global static state races), overlaps post-slice `PreviewRenderPackage` construction concurrently in a 2-worker pipeline, throttles UI progress updates to `30 Hz`, and preserves exact upstream `libslic3r` G-code bytes (`tools/gcode_compare.py`).

---

## Build & Run · 构建与运行

### Windows (Canonical Verify & Build)

唯一构建命令（configure + 编译 + 全部测试，输出到 `build/`）：

```powershell
powershell -ExecutionPolicy Bypass -File scripts/auto_verify_with_vcvars.ps1
```

运行 GUI / Run:

```powershell
./build/OWzxSlicer.exe
```

- 不要使用其他构建目录或自行拼 cmake 命令，详见 [`.codex/rules/build-rules.md`](.codex/rules/build-rules.md)（或 [`.claude/rules/build-rules.md`](.claude/rules/build-rules.md)）。
- `BUILD_LIBSLIC3R` 必须为 `ON`；关闭时 configure 直接失败，避免生成能启动但不能导入、切片的程序。
- 环境：Visual Studio 的 MSVC 与 Ninja（脚本经 `vcvars` 自动定位）、Qt 6.12.0（`.deps/Qt6.12`）；OrcaSlicer 依赖包与 vcpkg 依赖的路径由构建脚本解析。
- 启动失败时先看 `build/startup_diagnostics.log`。

### macOS Apple Silicon (Development & Benchmarks)

官方交付与 CI 平台仍为 Windows；本机 macOS 可用 Homebrew（Qt 6.12、CGAL 6、OCCT 7.9、Boost、OpenCV、OpenVDB、FFmpeg、libpaho-mqtt 等）+ 本地 `libnoise` 前缀在唯一构建目录 `build/` 中完成开发构建与测试：

```bash
git submodule update --init --depth 1 third_party/OrcaSlicer
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release \
  -DDEPS_PREFIX=/opt/homebrew \
  -DVCPKG_INSTALLED_DIR=/path/to/macdeps \
  -DCMAKE_PREFIX_PATH="/opt/homebrew/opt/qt;/opt/homebrew;/path/to/macdeps" \
  -DBUILD_LIBSLIC3R=ON -DBUILD_CLI=ON
cmake --build build --target OWzxSlicer -j $(sysctl -n hw.ncpu)
./build/OWzxSlicer.app/Contents/MacOS/OWzxSlicer
```

### Reproduce 4-Way Benchmarks & Dashboard · 一键复现四方性能实测（欧卡 / 拓竹 / 创想三维）

```bash
# 1. Build benchmark harness & GUI and run all 7 OWzx scenarios + live probes:
cmake --build build --target PerfBench OWzxSlicer --parallel $(sysctl -n hw.ncpu)
python3 scripts/perf/run_benchmark_dashboard.py \
  --models-dir build/perf_models \
  --perfbench build/PerfBench \
  --out-dir docs/benchmarks \
  --baseline docs/benchmarks/baseline_pre_opt.json \
  --with-startup --with-render

# 2. Populate live 4-way & 8 progress-stage comparison against OrcaSlicer, Bambu Studio, and Creality Print:
python3 scripts/perf/run_benchmark_dashboard.py \
  --baseline docs/benchmarks/baseline_pre_opt.json \
  --with-startup --with-render \
  --orca-bin /Applications/OrcaSlicer.app/Contents/MacOS/OrcaSlicer \
  --bambu-bin /Applications/BambuStudio.app/Contents/MacOS/BambuStudio \
  --creality-bin "/Applications/Creality Print.app/Contents/MacOS/CrealityPrint"
```

*(On Windows PowerShell, pass `--orca-bin "C:\Program Files\OrcaSlicer\orca-slicer.exe"`, `--bambu-bin "C:\Program Files\Bambu Studio\bambu-studio.exe"`, and `--creality-bin "C:\Program Files\Creality\Creality Print 6.0\CrealityPrint.exe"`.)*

---

## Source-Truth Migration · 开发方式

本仓库按"上游源码真值迁移"推进：先在 `third_party/OrcaSlicer` 找到对应的上游实现，再在 `src/` 中承接，不自行设计新的产品行为。

- 规则：[`AGENTS.md`](AGENTS.md)、[`CLAUDE.md`](CLAUDE.md)、[`.codex/rules/`](.codex/rules)、[`.claude/rules/`](.claude/rules)
- 继续下一个迁移任务：`/migrating-source-truth`（追加 `all` 为连续批量模式）
- 只读差距分析：`/analyzing-source-truth-gap <task-or-feature>`

---

## Documentation · 项目文档

| 文档 / Document | 内容 / Scope |
|---|---|
| [docs/benchmarks/index.html](docs/benchmarks/index.html) | **交互式零 CDN 4-Way 性能仪表盘**（四方进度条 8 阶段对比、7 大场景切换、Metal 实机画廊） |
| [docs/benchmarks/README.md](docs/benchmarks/README.md) | **性能架构与四方实测对比看板**（含 5 张 SVG 图表与欧卡/拓竹/创想三维同机复现脚本） |
| [docs/源码对照迁移任务追踪.md](docs/源码对照迁移任务追踪.md) | 各领域现状、未关闭缺陷、功能缺口、待决策事项 |
| [docs/架构说明.md](docs/架构说明.md) | 分层、目录、服务、线程、测试 |
| [docs/上游基线与功能矩阵.md](docs/上游基线与功能矩阵.md) | 上游 pin、引擎补丁、上游模块与 Qt 模块对照 |
| [docs/services-status.md](docs/services-status.md) | 各服务是真实实现还是 Mock，以及替换条件 |
| [docs/依赖与协议边界审计.md](docs/依赖与协议边界审计.md) | 外部依赖与协议边界、阻塞登记、解除决策 |
| [docs/LAN打印机接入.md](docs/LAN打印机接入.md)、[docs/创想云模型库接入.md](docs/创想云模型库接入.md)、[docs/ai-control.md](docs/ai-control.md) | 项目自有功能的设计与实现 |
| [docs/qt612-upgrade-notes.md](docs/qt612-upgrade-notes.md)、[docs/perf-baseline.md](docs/perf-baseline.md) | Qt 6.12 升级记录；性能基线 |
| [i18n/workflow.md](i18n/workflow.md) | 翻译流程 |

---

## CI / Release · 自动构建与发布

[`.github/workflows/tag-build.yml`](.github/workflows/tag-build.yml)：推送任意 tag（或在 Actions 页面手动触发）时，在 `windows-2022` 上构建 OrcaSlicer 依赖和 Paho MQTT（带缓存），以 `BUILD_LIBSLIC3R=ON` 编译 `OWzxSlicer`，用 `windeployqt` 打包为 `OWzxSlicer-<tag>-windows.zip`，并创建 GitHub Release。

```powershell
git tag v0.1.1
git push origin v0.1.1
```
