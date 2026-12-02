<div align="center">

# OWzx Slicer (`3DPrinter_Qt6`)

**Modern Qt 6.12 + QML + QRhi Desktop 3D Printing Slicer powered by upstream OrcaSlicer `libslic3r`**  
**基于 `Qt 6.12 + QML + QRhi` 与上游 `OrcaSlicer / libslic3r` 内核打造的原生高性能桌面 3D 打印切片软件**

[![Qt](https://img.shields.io/badge/Qt-6.12.0-41CD52?logo=qt&logoColor=white)](#build--run--构建与运行)
[![Graphics](https://img.shields.io/badge/QRhi-Metal%20%7C%20D3D11%2FD3D12%20%7C%20Vulkan-0EA5E9)](#architecture-p1p5--核心架构)
[![Engine](https://img.shields.io/badge/Engine-OrcaSlicer%20v2.5.0%20%2B%2019%20Patches-F59E0B)](#source-truth-migration--源码真值迁移)
[![Platform](https://img.shields.io/badge/Platform-Windows%20%7C%20macOS%20Apple%20Silicon-6366F1)](#build--run--构建与运行)
[![Benchmarks](https://img.shields.io/badge/Benchmarks-5%2F5%20Sweep%20vs%20OrcaSlicer%202.5.3-10B981)](docs/benchmarks/README.md)
[![Live Dashboard](https://img.shields.io/badge/Dashboard-Interactive%20Pages-8B5CF6)](https://wzx011011.github.io/3DPrinter_Qt6/benchmarks/)

[Highlights](#key-highlights--核心亮点) ·
[Live Metal Showcase](#live-metal-showcase--metal-实机效果展示) ·
[Unified OWzx vs OrcaSlicer](#unified-owzx-vs-orcaslicer-benchmark--owzx-vs-orcaslicer-统一口径同机实测) ·
[P1–P5 & 8 Slicing Stages](#owzx-p1p5-gains--8-slicing-progress-stages--p1p5-全链路提升与切片-8-阶段拆解) ·
[Architecture](#architecture-p1p5--核心架构) ·
[Build & Run](#build--run--构建与运行) ·
[Live Dashboard](https://wzx011011.github.io/3DPrinter_Qt6/benchmarks/)

</div>

---

OWzx Slicer pairs upstream **OrcaSlicer `v2.5.0` (`libslic3r`)** slicing accuracy with a modern **100% native Qt 6.12 QML + QRhi** architecture (`Metal` on macOS, `D3D11` / `D3D12` on Windows, `Vulkan` on Linux) — benchmarked head-to-head on the exact same machine against **OrcaSlicer `2.5.3`（欧卡）** under unified on-bed geometry, identical pinned `0.4mm` slicing settings, and kernel peak RSS measurement.

OWzx Slicer 将上游 **OrcaSlicer `v2.5.0`（`libslic3r`）** 引擎的切片精度与 **Qt 6.12 QML + QRhi** 原生硬件加速架构深度融合（macOS 原生 `Metal`、Windows 原生 `D3D11 / D3D12`），并与 **OrcaSlicer `2.5.3`（欧卡）** 在**完全统一模型几何、统一 `0.4mm` 切片参数与内核峰值内存口径**下完成同机对照实测。

---

## Key Highlights · 核心亮点

| Dimension / 维度 | Measured Result / 实测表现 | Engineering Foundation / 核心实现 |
|---|---|---|
| **Unified Slicing vs OrcaSlicer `2.5.3`** | **5/5 Full Sweep**: `1.20x–2.35x` faster end-to-end, up to **`3.30x`** pure slice, **`44–268 MiB`** lower peak RSS | Engine patches [`0021`](patches/orcaslicer/0021-perf-gcode-export-pipeline.patch)–[`0024`](patches/orcaslicer/0024-perf-clipper2-bvh4-support-grid-aabblines.patch): zero-alloc G-code pipeline, NEON BVH4 `SeamPlacer`, Clipper2 clustering & scanbeam fast path, `SupportGridPattern` |
| **Ultra-Dense STL Cold Import (`5M` tris)** | **`405.1 ms`** vs `7,068 ms` (**`17.45x` faster**, **`-77.9%`** peak RSS) | `mmap` + TBB 64-bucket parallel binary STL loader (`BinaryStlFastReader`) + fast convex hull |
| **Live 3D Viewport (`5M` tris, Metal)** | **`58.4 FPS`** real-time orbit (`p50 = 0.25 ms`, `p95 = 0.31 ms`) | `QRhi` per-chunk GPU cache, frustum/backface culling, Studio PBR + soft ground shadow, spatial LOD1 |
| **G-code Preview (`400k` / 373k+ segs)** | **`35.0 ms`** parse (**`21.6x`** faster) · **`7.5 us`** O(1) mode recolor (**`501x`** faster) | Dedicated Qt Quick render thread, `mmap` parser, 32 B/seg hardware instancing (`gcode_instanced`), UBO LUT recolor |
| **In-Process Native AI & MCP** | **125 MCP tools**, pure C++ runtime + native QtQuick chat sidebar | Zero Python sidecar / WebEngine overhead ([`docs/ai-control.md`](docs/ai-control.md)) |

---

## Live Metal Showcase · Metal 实机效果展示

Captured directly from live `OWzxSlicer` (`Release`, `QRhi Metal` backend on Apple Silicon) after completing **P1–P5**:

| 5M-Triangle Sphere · QRhi Studio PBR | GPU-Instanced G-code Preview (373k+ segs) | Overhang Tower · Textured K1C PEI Plate |
|---|---|---|
| ![5M Sphere Metal Viewport](docs/assets/showcase/prepare_5m_metal.png) | ![Instanced G-code Preview Metal](docs/assets/showcase/preview_instanced_metal.png) | ![Overhang Tower Metal Viewport](docs/assets/showcase/prepare_tower_metal.png) |
| Chunked GPU cache + frustum-culled instancing + Studio PBR & soft ground shadow + spatial LOD1 (`58.4 FPS` orbit, `0.25 ms` p50). | `mmap` parser + **32 B/seg** hardware instancing (`gcode_instanced`) + **O(1)** UBO LUT mode recolor (`7.5 us`–`10.0 us`). | Native QML workspace + Creality K1C PEI plate + parallel Binned-SAH BVH 3D picking (`0.7 us`–`6.2 us` p50/ray). |

---

## Representative 7-Scenario Benchmark Suite · 7 大代表测试场景

To cover every stage of the desktop slicing pipeline — ultra-high triangle counts, heavy supports, oversized full-bed infill, multi-island toolpath jumps, real multi-extruder `.3mf`, and multi-plate batch scheduling — [`PerfBench`](tests/PerfBench.cpp) and [`run_benchmark_dashboard.py`](scripts/perf/run_benchmark_dashboard.py) test these **7 standardized scenarios**:

| Key | Model / Scenario | Source | Scale & Workload Characteristics | Key Pipeline & Slicing Focus |
|---|---|---|---|---|
| `400k` | **400k Sphere** (`bench_sphere_400k.stl`) | [`gen_benchmark_models.py`](scripts/perf/gen_benchmark_models.py) | 400k tris, Ø100 mm baseline (**500 layers** on-bed @ 0.2mm) | Cold Import, All 8 stages (`5%`–`80%`), Preview Parse & Mode Recolor |
| `orca_real` | **Orca Mascot** (`OrcaSliced.3mf`, `3.0 MB`) | **Upstream OrcaSlicer repo** | Real multi-part (`30+` parts), 3-extruder `3MF` (**276 layers**) | `15% Walls`, `25%/35% Infill`, `75% Optimize`, `80% G-code` |
| `tower` | **Overhang Tower** (`bench_overhang_tower.stl`) | [`gen_benchmark_models.py`](scripts/perf/gen_benchmark_models.py) | 230,400 tris, 200 overhanging levels (`enable_support=1`, **500 layers**) | **`50% Generating support`** + `80% Generating G-code` |
| `jumbo` | **Jumbo 196mm Block** (`bench_jumbo_200mm.stl`) | [`gen_benchmark_models.py`](scripts/perf/gen_benchmark_models.py) | `196×196×96 mm` full-bed stepped block (**480 layers**) | `25%/35% Infill`, `70% Skirt`, **`80% Generating G-code`** |
| `grid` | **20x100k Island Grid** (`bench_grid_20x100k.stl`) | [`gen_benchmark_models.py`](scripts/perf/gen_benchmark_models.py) | 20 disjoint `100k` shells across full bed (`2M` tris, **180 layers**) | `5% Slicing mesh`, `15% Walls`, `25% Infill Reg` (Clipper2), SAH BVH |
| `2m` / `5m` | **2M & 5M Ultra-Dense Spheres** | [`gen_benchmark_models.py`](scripts/perf/gen_benchmark_models.py) | `2M` tris (`96 MB`) & `5M` tris (`238 MB` binary STL) | `mmap`+TBB STL load (**`17.45x faster`** on 5M), chunked GPU cache & LOD1 |
| `multiplate` | **4-Plate Batch** (`bench_multiplate_4x.3mf`) | Exported by [`PerfBench`](tests/PerfBench.cpp) | Plate 0 `400k` + Plate 1 `tower` + Plate 2 `OrcaSliced` + Plate 3 `grid` (`1,372` layers) | `SliceService::startSliceAllPlates` pipelined batch + 4-plate preview |

---

## Unified OWzx vs OrcaSlicer Benchmark · OWzx vs OrcaSlicer 统一口径同机实测

Measured strictly **1-by-1 sequentially** on **`macOS 27.0 arm64` (`Apple M6`, 12 logical cores, 16.0 GB RAM, `Release`)** comparing `build/owzx-cli` against official **OrcaSlicer `2.5.3`** under **identical on-bed STL geometry**, identical pinned **`0.4 mm` nozzle / `0.2 mm` layer height / `2` classic walls / `15%` grid infill / `G92 E0`** config, and macOS `/usr/bin/time -l` kernel peak RSS (fastest of `2` runs, verbatim from [`latest.json`](docs/benchmarks/latest.json)):

![OWzx vs OrcaSlicer Unified Parity Comparison](docs/benchmarks/charts/owzx_vs_orca_unified.svg)

### A. Cold Model Import Speed & Kernel Peak RSS (`--load` vs `--info`)

| Model / 测试模型 | OWzx-CLI Import | OrcaSlicer `2.5.3` Import | Import Speedup (导入提速) | OWzx Peak RSS | Orca Peak RSS | Memory Saved (节省内存) |
|---|---:|---:|---|---:|---:|---|
| **5M Sphere** (`238 MB`) | **`405.1 ms`** | `7,068 ms` (`7.07s`) | **17.45x faster** (`-94.3%`) | **`602.0 MiB`** | `2,724.6 MiB` | **-77.9%** (`2,122.6 MiB` saved) |
| **2M Sphere** (`96 MB`) | **`262.6 ms`** | `2,731 ms` (`2.73s`) | **10.40x faster** (`-90.4%`) | **`313.5 MiB`** | `1,221.2 MiB` | **-74.3%** (`907.7 MiB` saved) |
| **400k Sphere** (`19 MB`) | **`203.9 ms`** | `538.4 ms` | **2.64x faster** (`-62.1%`) | **`123.5 MiB`** | `294.3 MiB` | **-58.0%** (`170.8 MiB` saved) |
| **20x100k Grid** (`2M` tris) | **`260.2 ms`** | `496.4 ms` | **1.91x faster** (`-47.6%`) | **`309.1 MiB`** | `573.0 MiB` | **-46.1%** (`263.9 MiB` saved) |
| **Overhang Tower** (`230k`) | `228.6 ms` *(in-proc `45 ms`)* | `98.1 ms` | Qt CLI boot overhead on tiny STL | `136.1 MiB` | `107.1 MiB` | — |
| **Jumbo 196mm** (`20k`) | `183.8 ms` *(in-proc `6 ms`)* | `67.0 ms` | Qt CLI boot overhead on tiny STL | `91.2 MiB` | `58.1 MiB` | — |
| **Orca Mascot** (`3MF`, 3.0 MB) | `615.6 ms` | `431.7 ms` | `+42.6%` | `173.4 MiB` | `130.5 MiB` | — |

### B. Unified End-to-End CLI Slice (`Import + Slice`, Identical Layers & 0.4mm Profile)

| Scenario / 场景 | Layers (OWzx / Orca) | OWzx Total (`est. slice`) | OrcaSlicer Total (`est. slice`) | End-to-End Delta | G-code Size (OWzx / Orca) | Peak RSS (OWzx / Orca) |
|---|---|---:|---:|---|---|---|
| **400k Sphere** | **`500` / `500`** | **`745.7 ms`** (`~542 ms`) | `1,083 ms` (`~544 ms`) | **-31.1% (`1.45x faster`)** | `9.13 MB` / `8.73 MB` | **`375.3 MiB`** / `460.4 MiB` |
| **Overhang Tower** (`support=1`) | **`500` / `500`** | **`693.3 ms`** (**`~465 ms`**) | `1,631 ms` (`~1,533 ms`) | **-57.5% (`2.35x faster`)** · pure slice **3.30x** | `18.68 MB` / `16.70 MB` | **`475.4 MiB`** / `535.9 MiB` |
| **Jumbo 196mm** | **`480` / `480`** | **`466.3 ms`** (**`~282 ms`**) | `856.1 ms` (`~789 ms`) | **-45.5% (`1.84x faster`)** · pure slice **2.80x** | `17.43 MB` / `16.18 MB` | **`337.1 MiB`** / `495.1 MiB` |
| **20x100k Grid** (`2M` tris) | **`180` / `180`** | **`2,698 ms`** (**`~2,438 ms`**) | `3,238 ms` (`~2,742 ms`) | **-16.7% (`1.20x faster`)** · pure slice **1.12x** | `37.65 MB` / `35.40 MB` | **`1,002.4 MiB`** / `1,270.2 MiB` |
| **Orca Mascot** (`Real 3MF`) | **`276` / `276`** | **`1,394 ms`** (**`~778 ms`**) | `2,302 ms` (`~1,870 ms`) | **-39.4% (`1.65x faster`)** · pure slice **2.40x** | `10.60 MB` / `9.65 MB` | **`403.9 MiB`** / `447.9 MiB` |

> **Why this parity matters**: Once aligned to identical on-bed layers (`500/500`, `480/480`, `180/180`, `276/276`) and identical `0.4 mm` nozzle settings (`est. slice = total - import`, avoiding Orca's 8 KB block-buffered `--logfile` distortion), OWzx **sweeps 5/5 scenarios against OrcaSlicer `2.5.3` on BOTH speed (`1.20x–2.35x faster` end-to-end; up to `3.30x` pure slice on `tower` and `2.80x` on `jumbo`) AND lower peak RSS on every single workload (saving `44–268 MiB` during slicing)**, powered by engine patches `0021`–`0024` (zero-alloc G-code cooling/post-processing/formatting, 4-wide NEON BVH4 + `FastVisBVH` in `SeamPlacer`, Clipper2 sorted-scanbeam fast path + 2D AABB island clustering, separable/O(1) `SupportGridPattern`, and iterative `AABBTreeLines`), while crushing large-model import by **`10.40x–17.45x`** and cutting peak import RAM by **`74%–78%`**.

---

## OWzx P1–P5 Gains & 8 Slicing Progress Stages · P1–P5 全链路提升与切片 8 阶段拆解

### OWzx Full-Pipeline Gains (`baseline_pre_opt.json` → `latest.json`)

| KPI / 实测指标 | OWzx (Pre-Opt) | OWzx (P1–P5 Now) | Gain (提升) | Notes |
|---|---:|---:|---|---|
| **400k Preview Parse** (Slice → Interactive) | `756.0 ms` | **`35.0 ms`** | **-95.4% (`21.60x faster`)** | `mmap` parser + 32B/seg GPU instancing |
| **400k View-Mode Recolor (avg)** | `5.01 ms` | **`7.5 us`** | **-99.9% (`501.20x faster`)** | O(1) GPU UBO LUT update |
| **400k Preview RSS Delta** | `113.5 MiB` | **`50.4 MiB`** | **-55.6% (`2.25x faster`)** | Zero CPU tube mesh explosion |
| **5M STL Import + Expand + SAH BVH** | `9,944 ms` (`9.94s`) | **`583.0 ms`** | **-94.1% (`17.06x faster`)** | `mmap`+TBB 64-bucket loader + async SAH BVH |
| **5M Expand RSS Footprint** | `2,018.2 MiB` | **`878.9 MiB`** | **-56.5%** (`1.11 GiB` saved) | Packed GPU upload |
| **5M Sphere Live Metal Orbit** (`OWZX_AUTO_ORBIT=1`) | — | **`58.4 FPS`** | **`p50=0.25 ms`, `p95=0.31 ms`, `RSS=1,422.0 MiB`** | Native QRhi Metal viewport |
| **Cold Startup to First Frame** (`--open-page home`) | `5,036 ms` *(Win ref)* | **`1,206 ms`** (`1.21s`) | **`idle RSS 370.8 MiB`, `0` QML warnings** | Lazy `CxDialogHost` dialogs |
| **4-Plate Batch Slice** (`bench_multiplate_4x.3mf`) | — | **`4,338 ms`** (`4.34s`) | **`247.0 ms`** 4-plate preview | Pipelined `startSliceAllPlates` (`1,372` layers) |

### OWzx Bottom Progress-Bar Slicing Stages (`5% → 80%`, `SliceService::sliceStepTimeline`)

| Workload | `5%` Mesh (`网格分层`) | `15%` Walls (`内外墙`) | `25%` Infill Reg (`填充区域`) | `35%` Infill Path (`填充路径`) | `50%` Support (`生成支撑`) | `70%` Skirt (`裙边`) | `75%` Optimize (`优化路径`) | `80%` G-code (`生成G-code`) | Engine Slice / Preview |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **400k Sphere** | `75 ms` (15.0%) | `92 ms` (18.4%) | `31 ms` (6.2%) | `117 ms` (23.4%) | `5 ms` (1.0%) | `2 ms` (0.4%) | `4 ms` (0.8%) | **`173 ms` (34.7%)** *(was 236)* | **`546 ms`** / **`35 ms`** |
| **Orca Mascot (3MF)** | `73 ms` (6.5%) | `174 ms` (15.6%) | `37 ms` (3.3%) | `319 ms` (28.6%) | `12 ms` (1.1%) | `0 ms` (0.0%) | `45 ms` (4.0%) | **`455 ms` (40.8%)** *(was 1,391)* | **`1,157 ms`** / **`56 ms`** |
| **Overhang Tower** | `20 ms` (4.7%) | `2 ms` (0.5%) | `4 ms` (0.9%) | `18 ms` (4.3%) | **`103 ms` (24.4%)** *(was 238)* | `5 ms` (1.2%) | `5 ms` (1.2%) | **`265 ms` (62.8%)** *(was 990)* | **`468 ms`** / **`66 ms`** |
| **Jumbo 196mm (480L)** | `7 ms` (0.9%) | `3 ms` (0.4%) | `32 ms` (4.0%) | `99 ms` (12.4%) | `1 ms` (0.1%) | `1 ms` (0.1%) | `30 ms` (3.8%) | **`626 ms` (78.3%)** *(was 1,350)* | **`970 ms`** / **`257 ms`** |
| **20x100k Grid (2M)** | **`385 ms` (19.7%)** | `323 ms` (16.6%) | **`149 ms` (7.6%)** *(was 332)* | `379 ms` (19.4%) | `23 ms` (1.2%) | `44 ms` (2.3%) | `8 ms` (0.4%) | **`639 ms` (32.8%)** *(was 788)* | **`2,097 ms`** / **`76 ms`** |
| **4-Plate Batch (3MF)** | `539 ms` (13.1%) | `603 ms` (14.6%) | **`226 ms` (5.5%)** *(was 433)* | `891 ms` (21.6%) | **`275 ms` (6.7%)** *(was 481)* | `47 ms` (1.1%) | `46 ms` (1.1%) | **`1,500 ms` (36.3%)** *(was 3,385)* | **`4,338 ms`** / **`247 ms`** |

> Open **[`docs/benchmarks/README.md`](docs/benchmarks/README.md)** for the full unified benchmark report, or explore the live zero-CDN interactive dashboard at **[`wzx011011.github.io/3DPrinter_Qt6/benchmarks/`](https://wzx011011.github.io/3DPrinter_Qt6/benchmarks/)** (local: [`docs/benchmarks/index.html`](docs/benchmarks/index.html)).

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

- **Native Modern GPU Backends (QRhi vs OpenGL 3.2)**: Runs on **Apple Metal** (macOS) and **Direct3D 11 / 12** (Windows) via Qt 6.12 `QRhi`, enabling true hardware instancing (`drawIndexedInstanced`), frustum culling, spatial LOD1 during camera drag (`58.4 FPS` on 5M tris, `0.25 ms` p50, `0.31 ms` p95), and Studio PBR shading with soft ground contact shadows.
- **32-Byte Hardware-Instanced Toolpath Preview (P1)**: Instead of CPU-expanding millions of extrusion tubes into gigabyte vertex buffers, OWzx streams `mmap` G-code into compact 32-byte per-segment GPU instances (`gcode_instanced.{vert,frag}`). Switching between line-type, speed, volumetric flow, and layer-height color modes updates a single Uniform Buffer Object in **`7.5–10.0 us`**.
- **Lock-Free Render Separation + Fast SAH BVH (P4)**: Heavy STL parsing runs via memory-mapped parallel TBB buckets (`BinaryStlFastReader`, **`17.45x faster`** than OrcaSlicer `2.5.3` on 5M STL import with **`-77.9%`** peak RAM), bed centering completes in O(1) from precomputed extents, and Binned-SAH BVH (`PickingRaycaster`) builds asynchronously off the UI thread with `0 ms` hover freeze.
- **Zero-Warning Lazy QML Shell (P3)**: Secondary dialogs mount lazily on demand via `CxDialogHost`, cutting startup allocations and delivering a `1,206.1 ms` cold start (`370.8 MiB` idle RSS) with zero startup QML/font/color warnings.
- **Accelerated `libslic3r` Engine + Multi-Plate Batch (P5 + Engine Patches `0021`–`0024`)**: Engine patches `0021`–`0024` (zero-alloc `CoolingBuffer` / `GCodeProcessor` / post-processing / `emit_axis`, 4-wide NEON BVH4 + `FastVisBVH` in `SeamPlacer`, Clipper2 sorted-scanbeam fast path + 2D AABB island clustering, separable/O(1) `SupportGridPattern`, and iterative `AABBTreeLines`) cut `80% G-code` by up to **73%**, `50% Support` by **56.7%**, and `25% Infill Reg` on multi-island scenes by **55.1%**, sweeping **5/5** unified scenarios vs OrcaSlicer `2.5.3` while preserving `SliceService::startSliceAllPlates` pipelined batching (`4,338 ms` / 1,372 layers across 4 plates).
- **In-Process Native C++ AI Agent & Local MCP Server**: Pure C++ agent runtime (`NativeAiAgentRuntime`) with **125 WYSIWYG tools** (`AppToolRegistry`) and an optional local MCP HTTP server, paired with a native QtQuick chat sidebar (`ChatSidebar.qml`) — zero Python sidecar or WebEngine overhead.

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

### Reproduce Unified Benchmarks & Dashboard · 一键复现 OWzx vs OrcaSlicer 统一口径实测

```bash
# Build benchmark harness, CLI & GUI and run unified 1:1 OWzx vs OrcaSlicer comparison:
cmake --build build --target PerfBench owzx-cli OWzxSlicer --parallel $(sysctl -n hw.ncpu)
python3 scripts/perf/run_benchmark_dashboard.py \
  --models-dir build/perf_models \
  --perfbench build/PerfBench \
  --owzx-cli build/owzx-cli \
  --out-dir docs/benchmarks \
  --baseline docs/benchmarks/baseline_pre_opt.json \
  --with-startup --with-render \
  --cli-repeats 2 \
  --orca-bin /Applications/OrcaSlicer.app/Contents/MacOS/OrcaSlicer
```

*(On Windows PowerShell, pass `--owzx-cli "build\owzx-cli.exe"` and `--orca-bin "C:\Program Files\OrcaSlicer\orca-slicer.exe"`.)*

---

## Source-Truth Migration · 源码真值迁移

本仓库按"上游源码真值迁移"推进：子模块 [`third_party/OrcaSlicer`](third_party/OrcaSlicer) 保持钉死在上游 `v2.5.0`（`40ecc66f`）原样，所有 OWzx 兼容与性能优化均以标准补丁系列（[`patches/orcaslicer/`](patches/orcaslicer)，共 19 个有效补丁）在 CMake configure 期自动应用；前端与服务层先在 `third_party/OrcaSlicer` 核对上游行为真值，再在 `src/` 中以 Qt 6.12 / QML 承接。

- 规则：[`AGENTS.md`](AGENTS.md)、[`CLAUDE.md`](CLAUDE.md)、[`.codex/rules/`](.codex/rules)、[`.claude/rules/`](.claude/rules)
- 继续下一个迁移任务：`/migrating-source-truth`（追加 `all` 为连续批量模式）
- 只读差距分析：`/analyzing-source-truth-gap <task-or-feature>`

---

## Documentation · 项目文档

| 文档 / Document | 内容 / Scope |
|---|---|
| [docs/benchmarks/index.html](docs/benchmarks/index.html) | **交互式零 CDN 性能仪表盘**（OWzx vs OrcaSlicer 统一口径导入/切片对比、OWzx 进度条 8 阶段、Metal 画廊） |
| [docs/benchmarks/README.md](docs/benchmarks/README.md) | **性能架构与 OWzx vs OrcaSlicer 统一口径实测报告**（含 5 张 SVG 图表与复现脚本） |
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
