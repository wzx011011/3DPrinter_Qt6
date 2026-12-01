<div align="center">

# OWzx Slicer (`3DPrinter_Qt6`)

**Modern Qt 6.12 + QML + QRhi Desktop 3D Printing Slicer powered by upstream OrcaSlicer `libslic3r`**  
**基于 `Qt 6.12 + QML + QRhi` 与上游 `OrcaSlicer / libslic3r` 内核打造的原生高性能桌面 3D 打印切片软件**

[![Qt](https://img.shields.io/badge/Qt-6.12.0-41CD52?logo=qt&logoColor=white)](#build--run--构建与运行)
[![Graphics](https://img.shields.io/badge/QRhi-Metal%20%7C%20D3D11%2FD3D12%20%7C%20Vulkan-0EA5E9)](#architecture-p1p5--核心架构)
[![Engine](https://img.shields.io/badge/Engine-OrcaSlicer%20libslic3r-F59E0B)](#source-truth-migration--源码真值迁移)
[![Platform](https://img.shields.io/badge/Platform-Windows%20%7C%20macOS%20Apple%20Silicon-6366F1)](#build--run--构建与运行)
[![Benchmarks](https://img.shields.io/badge/Benchmarks-P1--P5%20Verified-10B981)](docs/benchmarks/README.md)

[Live Metal Showcase](#live-metal-showcase--metal-实机效果展示) ·
[Performance Scorecard](#performance-scorecard-p1p5--p1p5-性能实测对比) ·
[Interactive Dashboard](docs/benchmarks/index.html) ·
[Architecture](#architecture-p1p5--核心架构) ·
[Build & Run](#build--run--构建与运行) ·
[Documentation](#documentation--项目文档)

</div>

---

OWzx Slicer pairs upstream **OrcaSlicer `libslic3r`** slicing accuracy (pin-for-pin G-code parity) with a modern **100% native Qt 6.12 QML + QRhi** architecture (`Metal` on macOS, `D3D11` / `D3D12` on Windows, `Vulkan` on Linux) — eliminating `wxWidgets + OpenGL 3.2` driver bottlenecks, heavy WebViews, and CPU-bound geometry inflation.

OWzx Slicer 将上游 **OrcaSlicer `libslic3r`** 引擎的切片真值能力与 **Qt 6.12 QML + QRhi** 原生硬件加速架构深度融合（macOS 上运行原生 `Metal`，Windows 上运行原生 `D3D11 / D3D12`），彻底摆脱传统 `wxWidgets + OpenGL 3.2` 的渲染线程阻塞、高分屏开销与 CPU 几何膨胀问题。

---

## Live Metal Showcase · Metal 实机效果展示

Captured directly from live `OWzxSlicer` (`Release`, `QRhi Metal` backend on Apple Silicon) after completing **P1–P5**:

| 5M-Triangle Sphere · QRhi Studio PBR | GPU-Instanced G-code Preview (373k+ segs) | Overhang Tower · Textured K1C PEI Plate |
|---|---|---|
| ![5M Sphere Metal Viewport](docs/assets/showcase/prepare_5m_metal.png) | ![Instanced G-code Preview Metal](docs/assets/showcase/preview_instanced_metal.png) | ![Overhang Tower Metal Viewport](docs/assets/showcase/prepare_tower_metal.png) |
| Chunked GPU cache + frustum-culled instancing + Studio PBR & soft ground shadow + spatial LOD1 (`57.1 FPS` orbit, `0.25 ms` p50). | `mmap` parser + **32 B/seg** hardware instancing (`gcode_instanced`) + **O(1)** UBO LUT view-mode recolor (`8.6 us` avg). | Native QML workspace + Creality K1C PEI plate + parallel Binned-SAH BVH 3D picking (`0.9 us`–`5.9 us` p50/ray). |

---

## Performance Scorecard (P1–P5) · P1–P5 性能实测对比

Measured on **`macOS 27.0 arm64` (`Apple M6`, 12 logical cores, 16.0 GB RAM, `Release` build `2dd5a2d3`)** comparing pre-optimization baseline ([`baseline_pre_opt.json`](docs/benchmarks/baseline_pre_opt.json)) against current P1–P5 ([`latest.json`](docs/benchmarks/latest.json)):

> **Zero Fabrication Policy · 真实数据声明**: Every value below comes verbatim from runnable `PerfBench` and live GUI probes (`--with-startup --with-render`). Open **[`docs/benchmarks/index.html`](docs/benchmarks/index.html)** locally (zero-CDN standalone HTML) for an interactive tier comparator and slice profiler, or view **[`docs/benchmarks/README.md`](docs/benchmarks/README.md)** for full details.

| Metric / KPI (实测指标) | Baseline (Pre-Opt) | Current P1–P5 | Measured Gain (提升幅度) | Key Optimization Phase |
|---|---:|---:|---|---|
| **400k G-code Preview Parse** (Slice → Interactive) | `756.0 ms` | **`38.0 ms`** | **-95.0% (`19.89x faster`)** | **P1**: `mmap` G-code parser + lazy GPU packing |
| **400k View-Mode Recolor** (Avg across modes) | `5.01 ms` | **`8.6 us`** | **-99.8% (`501.20x faster`)** | **P1**: 32 B/seg GPU instancing + O(1) UBO LUT |
| **400k Preview RSS Memory Delta** | `113.5 MiB` | **`58.1 MiB`** | **-48.8% RSS delta** | **P1**: Compact instanced GPU buffers (`342.3 MiB` peak vs `551.1 MiB`) |
| **20x100k Grid Preview Parse** | `1,801 ms` | **`97.0 ms`** | **-94.6% (`18.57x faster`)** | **P1**: Zero CPU tube extrusion |
| **Overhang Tower Preview Parse** | `1,658 ms` | **`81.0 ms`** | **-95.1% (`20.47x faster`)** | **P1**: Direct layer-range GPU draw |
| **5M STL Import + Scene Expand + SAH BVH** | `9,944 ms` (`9.94s`) | **`706.0 ms`** | **-92.9% (`14.08x faster`)** | **P4**: `mmap`+TBB 64-bucket STL loader + O(1) bed center + parallel BVH |
| **5M Expand RSS Footprint** (`mem_after_expand_mib`) | `2,018.2 MiB` | **`531.9 MiB`** | **-73.6% (`1.49 GiB` saved)** | **P2 + P4**: Shared chunked buffers & flat indexing |
| **5M Sphere Live Metal Orbit** (`OWZX_AUTO_ORBIT=1`) | — | **`57.1 FPS`** | **`p50=0.25 ms`, `p95=1.50 ms`, `RSS=911.9 MiB`** | **P2**: Per-chunk GPU cache, frustum culling, instancing & spatial LOD1 |
| **Cold Startup to First Frame** (`--open-page home`) | `5,036 ms` *(Win Qt 6.12 ref)* | **`640.6 ms`** | **`idle RSS 344.3 MiB`, `0` QML warnings** | **P3**: On-demand lazy `CxDialogHost` + native platform monospace font |
| **G-code Output Parity & Multi-Plate Slicing** | `10,532,209 B` (`400k`) | **`10,532,209 B`** (`400k`) | **100% bit-identical parity** (`grid`: `24,534,438 B`, `tower`: `21,139,481 B`) | **P5**: 30 Hz UI progress throttling + **pipelined multi-plate batch slicing** (uncontended internal TBB engine + concurrent preview-package build) |

<details>
<summary><strong>Visual Benchmark Charts (SVG) · 点击展开全部 4 张实测性能对比图表</strong></summary>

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
  STORE --> BVH["Parallel Binned-SAH BVH Picking (async prewarm, ~0.001-0.006 ms/ray)"]
  QRHI --> PBR["P2: Chunked GPU Cache + Frustum Instancing + Studio PBR + Spatial LOD1"]
  GCODE["P1: mmap G-code Parser -> 32B/seg Instance Buffer"] --> INST["GPU-Instanced Preview + O(1) UBO LUT Recolor"]
  SLICE["P5: Upstream libslic3r (Internal TBB) + 30Hz Throttle + Pipelined Multi-Plate Queue"] --> GCODE
  PBR --> QML["P3: 100% Native GPU-Composited QML UI (On-Demand CxDialogHost)"]
  INST --> QML
```

### Advantage Matrix vs Legacy Desktop Slicers · 相对传统架构的核心优势

- **Native Modern GPU Backends (QRhi vs OpenGL 3.2)**: Runs on **Apple Metal** (macOS) and **Direct3D 11 / 12** (Windows) via Qt 6.12 `QRhi`, enabling true hardware instancing (`drawIndexedInstanced`), indirect-style frustum culling, spatial LOD1 during camera drag, and Studio PBR shading with soft ground contact shadows.
- **32-Byte Hardware-Instanced Toolpath Preview (P1)**: Instead of CPU-expanding millions of extrusion tubes into gigabyte vertex buffers, OWzx streams `mmap` G-code into compact 32-byte per-segment GPU instances (`gcode_instanced.{vert,frag}`). Switching between line-type, speed, volumetric flow, and layer-height color modes updates a single Uniform Buffer Object in **~8.6 us**.
- **Lock-Free Render Separation + Fast SAH BVH (P4)**: Heavy STL parsing runs via memory-mapped parallel TBB buckets (`BinaryStlFastReader`), bed centering completes in O(1) from precomputed extents, and Binned-SAH BVH (`PickingRaycaster`) builds asynchronously off the UI thread with `0 ms` hover freeze.
- **Zero-Warning Lazy QML Shell (P3)**: Secondary dialogs mount lazily on demand via `CxDialogHost`, cutting startup allocations and delivering a `640.6 ms` cold start with zero startup QML/font/color warnings.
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

### Reproduce Benchmarks & Dashboard · 复现性能实测与对比看板

```bash
# Build benchmark harness and run PerfBench + live cold-startup + 5M Metal orbit probes:
cmake --build build --target PerfBench OWzxSlicer --parallel $(sysctl -n hw.ncpu)
python3 scripts/perf/run_benchmark_dashboard.py \
  --models-dir build/perf_models \
  --perfbench build/PerfBench \
  --out-dir docs/benchmarks \
  --baseline docs/benchmarks/baseline_pre_opt.json \
  --with-startup \
  --with-render

# Optional: compare head-to-head against a local OrcaSlicer installation on the same host:
python3 scripts/perf/run_benchmark_dashboard.py \
  --orca-bin /Applications/OrcaSlicer.app/Contents/MacOS/OrcaSlicer
```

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
| [docs/benchmarks/index.html](docs/benchmarks/index.html) | **交互式零 CDN 性能仪表盘**（Before vs After 对比器、切片步骤画像、Metal 实机画廊） |
| [docs/benchmarks/README.md](docs/benchmarks/README.md) | **性能架构与实测对比看板**（含 4 张 SVG 图表与 OrcaSlicer 同机对比复现脚本） |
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
