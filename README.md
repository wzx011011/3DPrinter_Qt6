<div align="center">

# OWzx Slicer (`3DPrinter_Qt6`)

**Native Qt 6.12 + QML + QRhi Desktop 3D Printing Slicer powered by OrcaSlicer `libslic3r`**  
**基于 `Qt 6.12 + QML + QRhi` 与上游 `OrcaSlicer / libslic3r` 内核打造的高性能桌面 3D 打印切片软件**

[![Qt](https://img.shields.io/badge/Qt-6.12.0-41CD52?logo=qt&logoColor=white)](#build--run--构建与运行)
[![Graphics](https://img.shields.io/badge/QRhi-Metal%20%7C%20D3D11%2FD3D12%20%7C%20Vulkan-0EA5E9)](#architecture--核心架构)
[![Engine](https://img.shields.io/badge/Engine-OrcaSlicer%20v2.5.0%20%2B%2019%20Patches-F59E0B)](#source-truth-migration--源码真值迁移)
[![Benchmarks](https://img.shields.io/badge/Benchmarks-5%2F5%20Sweep%20vs%20OrcaSlicer%202.5.3-10B981)](docs/benchmarks/README.md)
[![Live Dashboard](https://img.shields.io/badge/Dashboard-Interactive%20Pages-8B5CF6)](https://wzx011011.github.io/3DPrinter_Qt6/benchmarks/)

[Showcase](#live-metal-showcase--实机效果展示) ·
[Benchmarks](#performance-vs-orcaslicer-253--核心性能实测) ·
[Architecture](#architecture--核心架构) ·
[Build & Run](#build--run--构建与运行) ·
[Docs](#documentation--项目文档) ·
[Live Dashboard](https://wzx011011.github.io/3DPrinter_Qt6/benchmarks/)

</div>

---

OWzx Slicer pairs upstream **OrcaSlicer `v2.5.0` (`libslic3r`)** slicing accuracy with a **100% native Qt 6.12 QML + QRhi** architecture (`Metal` on macOS, `D3D11 / D3D12` on Windows) and an in-process C++ AI agent (`125` MCP tools).

OWzx Slicer 将上游 **OrcaSlicer `v2.5.0`（`libslic3r`）** 切片精度与 **Qt 6.12 QML + QRhi** 原生 GPU 渲染架构（macOS 原生 `Metal`、Windows 原生 `D3D11 / D3D12`）及进程内原生 C++ AI 助手（`125` 个 MCP 工具）融为一体。

---

## Live Metal Showcase · 实机效果展示

Captured directly from live `OWzxSlicer` (`Release`, `QRhi Metal` on Apple Silicon):

| 5M-Triangle Sphere · QRhi Studio PBR | GPU-Instanced G-code Preview (373k+ segs) | Overhang Tower · Textured PEI Plate |
|---|---|---|
| ![5M Sphere Metal Viewport](docs/assets/showcase/prepare_5m_metal.png) | ![Instanced G-code Preview Metal](docs/assets/showcase/preview_instanced_metal.png) | ![Overhang Tower Metal Viewport](docs/assets/showcase/prepare_tower_metal.png) |
| Chunked GPU cache + frustum culling + Studio PBR & soft ground shadow + spatial LOD1 (`58.4 FPS` orbit, `0.25 ms` p50). | `mmap` parser + **32 B/seg** hardware instancing (`gcode_instanced`) + **O(1)** UBO LUT mode recolor (`7.5 us`). | Native QML workspace + textured K1C PEI plate + parallel Binned-SAH BVH picking (`1.0–6.2 us` p50/ray). |

---

## Performance vs OrcaSlicer 2.5.3 · 核心性能实测

Same-machine, strictly sequential 1-by-1 comparison (`macOS 27.0 arm64`, `Apple M6`, `Release`, identical on-bed geometry and pinned `0.4 mm / 0.2 mm / 2 classic walls / 15% grid` settings):

![OWzx vs OrcaSlicer Unified Parity Comparison](docs/benchmarks/charts/owzx_vs_orca_unified.svg)

| Scenario / 典型场景 | OWzx Slicer | OrcaSlicer `2.5.3` | Speedup / 提速 | Peak Memory / 内存节省 |
|---|---:|---:|---|---|
| **5M-Tri STL Cold Import** (`238 MB`) | **`405.1 ms`** | `7,068 ms` | **17.45x faster** (`-94.3%`) | **`602 MiB`** vs `2,725 MiB` (**`-77.9%`**) |
| **Overhang Tower Slice** (`500L`, Support) | **`693.3 ms`** | `1,631 ms` | **2.35x faster** (`-57.5%`) | **`475 MiB`** vs `536 MiB` (**`-60.5 MiB`**) |
| **Orca Mascot Real 3MF** (`276L`, 30+ parts) | **`1,394 ms`** | `2,302 ms` | **1.65x faster** (`-39.4%`) | **`404 MiB`** vs `448 MiB` (**`-44.0 MiB`**) |
| **20x100k Island Grid** (`2M` tris, `180L`) | **`2,698 ms`** | `3,238 ms` | **1.20x faster** (`-16.7%`) | **`1,002 MiB`** vs `1,270 MiB` (**`-267.8 MiB`**) |

> **Interactive KPIs**: **58.4 FPS** live 5M-triangle Metal orbit (`0.25 ms` p50) · **35.0 ms** G-code preview parse (`21.6x` faster) · **7.5 us** O(1) view-mode recolor (`501x` faster) · **1.21 s** cold start (`0` QML warnings) · **4.34 s** 4-plate pipelined batch slice (`1,372` layers).
>
> Full 7-scenario breakdown, 8 slicing progress stages (`5% → 80%`), P1–P5 before/after scorecard, and one-command reproduction: **[`docs/benchmarks/README.md`](docs/benchmarks/README.md)** · **[Interactive Web Dashboard](https://wzx011011.github.io/3DPrinter_Qt6/benchmarks/)**

---

## Architecture · 核心架构

```mermaid
flowchart LR
  STL["mmap + TBB 64-Bucket Fast STL & 3MF Reader"] --> STORE["Immutable SceneRenderStore Snapshots"]
  STORE --> QRHI["Dedicated QRhi Render Thread (Metal / D3D11 / D3D12)"]
  STORE --> BVH["Parallel Binned-SAH BVH Picking (~1-6 us/ray)"]
  QRHI --> PBR["Chunked GPU Cache + Frustum Instancing + Studio PBR + LOD1"]
  GCODE["mmap G-code Parser -> 32B/seg Instance Buffer"] --> INST["GPU-Instanced Preview + O(1) UBO LUT Recolor"]
  SLICE["OrcaSlicer libslic3r (v2.5.0 + Patches 0021-0024) + Multi-Plate Queue"] --> GCODE
  PBR --> QML["100% Native Qt 6.12 QML UI + In-Process C++ AI Agent (125 MCP Tools)"]
  INST --> QML
```

- **Modern Native GPU Backend (`QRhi` vs OpenGL 3.2)**: Runs natively on **Apple Metal** and **Direct3D 11 / 12** with chunked GPU caching, frustum/backface culling, spatial LOD1, and Studio PBR + soft ground contact shadows.
- **32-Byte Hardware-Instanced Preview**: Streams `mmap` G-code directly into 32 B/seg GPU instances (`gcode_instanced.{vert,frag}`), switching color modes in **`7.5 us`** via a single UBO LUT update with zero VBO rebuilds.
- **Parallel Import & Lock-Free Picking**: `mmap` + TBB 64-bucket binary STL loader (`17.45x` faster on 5M tris, `-77.9%` RAM) with async Binned-SAH BVH picking and `0 ms` hover freeze.
- **Engine-Level Slicing Acceleration (Patches `0021`–`0024`)**: Zero-alloc `CoolingBuffer` / `GCodeProcessor` / post-processing, 4-wide NEON BVH4 + `FastVisBVH` in `SeamPlacer`, Clipper2 sorted-scanbeam fast path + 2D AABB island clustering, separable/O(1) `SupportGridPattern`, and iterative `AABBTreeLines`.
- **In-Process Native C++ AI Agent & MCP**: Pure C++ runtime (`NativeAiAgentRuntime`) exposing **125 WYSIWYG tools** (`AppToolRegistry`) and an optional local MCP HTTP server, paired with a native QtQuick chat sidebar (`ChatSidebar.qml`) — zero Python sidecar or WebEngine overhead.

---

## Build & Run · 构建与运行

### Windows (Canonical Verify & Build)

唯一构建命令（configure + 编译 + 全部测试，输出到 `build/`）：

```powershell
powershell -ExecutionPolicy Bypass -File scripts/auto_verify_with_vcvars.ps1
./build/OWzxSlicer.exe
```

- 不要创建其他构建目录或手拼 CMake 命令，详见 [`.codex/rules/build-rules.md`](.codex/rules/build-rules.md)。
- `BUILD_LIBSLIC3R` 必须保持 `ON`；启动异常可查看 `build/startup_diagnostics.log`。

### macOS Apple Silicon (Development & Benchmarks)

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

macOS 本地验证使用同一个 `build/`。构建全部测试后运行 CTest。

```bash
cmake --build build --parallel
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -E '^VisualRegressionTests$'
```

像素截图基线在 Windows 采集。macOS 上的 QML 冒烟与交互用例仍通过 CTest 运行，原生性能测试命令见 [构建规范](.codex/rules/build-rules.md#macos-apple-silicon-development-verification)。

在已登录的 macOS 图形桌面上，可单独运行涂装截面的 Cocoa + Metal 验收。用例会打开主窗口，检查实际图形后端、活动实例、截面像素、悬停命中和落笔结果。省略 `OWZX_UI_SHOTS_DIR` 可关闭帧存档。

```sh
OWZX_UI_NATIVE_METAL=1 OWZX_UI_SHOTS_DIR="$PWD/build/paint-frames" \
  ./build/QmlInteractiveUiTests paintClippingViewport
```

验收区域为准备页视口中的活动实例和上方的涂装面板。`PreparePaintPanels.qml` 共用支撑、接缝和多耗材的截面控件。`RhiViewport` 按上游 `GLCanvas3D.cpp` 的规则保持首次裁剪方向，点击「设置视角」才重新对齐。`PaintSection` 和 `OverlayPass` 对照 `GLGizmosCommon.cpp` 与 `MeshUtils.cpp` 隔离实例并填充截面。`EditorPaintAndMeasure.cpp` 按 `GLGizmoPainterBase.cpp` 的规则处理拾取和落笔。

同一屏幕位置在 `paint-upper.png` 显示红色阻止区，裁掉上层并落笔后在 `paint-lower.png` 显示绿色强制区，切入实体后在 `paint-section.png` 显示不可涂装的灰色截面。重置后应恢复上层颜色。该用例检查局部像素和模型写入，Windows 整帧基线由 `VisualRegressionTests` 单独验证。

---

## Source-Truth Migration · 源码真值迁移

子模块 [`third_party/OrcaSlicer`](third_party/OrcaSlicer) 钉死在上游 `v2.5.0`（`40ecc66f`）原样，所有 OWzx 兼容与性能优化均通过 [`patches/orcaslicer/`](patches/orcaslicer)（19 个有效补丁）在 CMake configure 期自动应用；前端与服务层严格对照上游源码真值在 Qt 6.12 / QML 中承接。

- 规范：[`AGENTS.md`](AGENTS.md) · [`CLAUDE.md`](CLAUDE.md) · [`.codex/rules/`](.codex/rules)
- 自动化发布：[`.github/workflows/tag-build.yml`](.github/workflows/tag-build.yml)（推送任意 `v*` tag 自动构建 Windows Release 包）

---

## Documentation · 项目文档

| 文档 / Document | 内容 / Scope |
|---|---|
| [Interactive Benchmark Dashboard](https://wzx011011.github.io/3DPrinter_Qt6/benchmarks/) | 在线零 CDN 交互式性能仪表盘（本地：[docs/benchmarks/index.html](docs/benchmarks/index.html)） |
| [docs/benchmarks/README.md](docs/benchmarks/README.md) | 完整 7 场景实测报告、8 阶段耗时拆解、5 张 SVG 图表与复现脚本 |
| [docs/源码对照迁移任务追踪.md](docs/源码对照迁移任务追踪.md) | 各领域现状、未关闭缺陷、功能缺口与待决策项 |
| [docs/上游基线与功能矩阵.md](docs/上游基线与功能矩阵.md) | 上游 pin、19 个引擎补丁清单与模块对照矩阵 |
| [docs/架构说明.md](docs/架构说明.md) | 分层架构、目录组织、服务边界与线程模型 |
| [docs/ai-control.md](docs/ai-control.md) | 原生 C++ AI 引擎、125 个 MCP 工具与本地 HTTP 服务 |
| [docs/services-status.md](docs/services-status.md) · [docs/依赖与协议边界审计.md](docs/依赖与协议边界审计.md) | 真实/Mock 服务状态与外部协议边界审计 |
| [docs/LAN打印机接入.md](docs/LAN打印机接入.md) · [docs/创想云模型库接入.md](docs/创想云模型库接入.md) | 局域网 Moonraker 与创想云接入文档 |
