<div align="center">

# OWzx Slicer (`3DPrinter_Qt6`)

**Native Qt 6.12 + QML + QRhi Desktop 3D Printing Slicer powered by OrcaSlicer `libslic3r`**  
**基于 `Qt 6.12 + QML + QRhi` 与上游 `OrcaSlicer / libslic3r` 内核打造的高性能桌面 3D 打印切片软件**

[![Qt](https://img.shields.io/badge/Qt-6.12.0-41CD52?logo=qt&logoColor=white)](#build--run--构建与运行)
[![Graphics](https://img.shields.io/badge/QRhi-Metal%20%7C%20D3D11-0EA5E9)](#architecture--核心架构)
[![Engine](https://img.shields.io/badge/Engine-OrcaSlicer%20v2.5.3-F59E0B)](#source-truth-migration--源码真值迁移)
[![Benchmarks](https://img.shields.io/badge/Benchmarks-Historical%20measurements-10B981)](docs/benchmarks/README.md)
[![Historical Dashboard](https://img.shields.io/badge/Dashboard-Historical%20data-8B5CF6)](https://wzx011011.github.io/3DPrinter_Qt6/benchmarks/)

[Showcase](#live-metal-showcase--实机效果展示) ·
[Benchmarks](#performance-vs-orcaslicer-253--核心性能实测) ·
[Architecture](#architecture--核心架构) ·
[Build & Run](#build--run--构建与运行) ·
[Docs](#documentation--项目文档) ·
[Historical Dashboard](https://wzx011011.github.io/3DPrinter_Qt6/benchmarks/)

</div>

---

OWzx Slicer pairs upstream **OrcaSlicer `v2.5.3` (`libslic3r`)** slicing accuracy with a **100% native Qt 6.12 QML + QRhi** architecture (`Metal` on macOS, `D3D11` on Windows) and an in-process C++ AI agent (`125` MCP tools).

OWzx Slicer 将上游 **OrcaSlicer `v2.5.3`（`libslic3r`）** 切片精度与 **Qt 6.12 QML + QRhi** 原生 GPU 渲染架构（macOS 原生 `Metal`、Windows 原生 `D3D11`）及进程内原生 C++ AI 助手（`125` 个 MCP 工具）融为一体。

---

## Live Metal Showcase · 实机效果展示

Historical captures from `OWzxSlicer` (`Release`, `QRhi Metal` on Apple Silicon):

| 5M-Triangle Sphere · QRhi Studio PBR | GPU-Instanced G-code Preview (373k+ segs) | Overhang Tower · Textured PEI Plate |
|---|---|---|
| ![5M Sphere Metal Viewport](docs/assets/showcase/prepare_5m_metal.png) | ![Instanced G-code Preview Metal](docs/assets/showcase/preview_instanced_metal.png) | ![Overhang Tower Metal Viewport](docs/assets/showcase/prepare_tower_metal.png) |
| Chunked GPU cache + frustum culling + Studio PBR & soft ground shadow + spatial LOD1. | `mmap` parser + **32 B/seg** hardware instancing (`gcode_instanced`) + **O(1)** UBO LUT mode recolor. | Native QML workspace + textured K1C PEI plate + parallel Binned-SAH BVH picking. |

---

## Performance vs OrcaSlicer 2.5.3 · 核心性能实测

[Historical measurements](docs/benchmarks/README.md) cover import, slicing, preview and rendering. The older comparison used a shared subset of parameters. Effective profiles still need to be reconciled before quoting a same-settings speedup for the current build.

[性能对标说明](docs/performance-comparison.md)区分同机回归、跨产品对比和实机体验。旧报告对应提交 `9c0e923e`。复查发现两端生效的耗材流量、床形和支撑参数存在差异。等效性复验完成前，不将旧倍率用作当前版本的同配置宣传依据。

---

## Architecture · 核心架构

```mermaid
flowchart LR
  STL["mmap + TBB 64-Bucket Fast STL & 3MF Reader"] --> STORE["Immutable SceneRenderStore Snapshots"]
  STORE --> QRHI["Dedicated QRhi Render Thread (Metal / D3D11)"]
  STORE --> BVH["Parallel Binned-SAH BVH Picking"]
  QRHI --> PBR["Chunked GPU Cache + Frustum Instancing + Studio PBR + LOD1"]
  GCODE["mmap G-code Parser -> 32B/seg Instance Buffer"] --> INST["GPU-Instanced Preview + O(1) UBO LUT Recolor"]
  SLICE["OrcaSlicer libslic3r (v2.5.3 + OWzx patches) + Multi-Plate Queue"] --> GCODE
  PBR --> QML["100% Native Qt 6.12 QML UI + In-Process C++ AI Agent (125 MCP Tools)"]
  INST --> QML
```

- **Modern Native GPU Backend (`QRhi` vs OpenGL 3.2)**: Runs natively on **Apple Metal** and **Direct3D 11** with chunked GPU caching, frustum/backface culling, spatial LOD1, and Studio PBR + soft ground contact shadows.
- **32-Byte Hardware-Instanced Preview**: Streams `mmap` G-code directly into 32 B/seg GPU instances (`gcode_instanced.{vert,frag}`), switching color modes via a single UBO LUT update with zero VBO rebuilds.
- **Parallel Import & Lock-Free Picking**: `mmap` + TBB 64-bucket binary STL loader with async Binned-SAH BVH picking.
- **Engine-Level Slicing Acceleration (Patches `0021`–`0024`)**: Zero-alloc `CoolingBuffer` / `GCodeProcessor` / post-processing, 4-wide NEON BVH4 + `FastVisBVH` in `SeamPlacer`, Clipper2 sorted-scanbeam fast path + 2D AABB island clustering, separable/O(1) `SupportGridPattern`, and iterative `AABBTreeLines`.
- **In-Process Native C++ AI Agent & MCP**: Pure C++ runtime (`NativeAiAgentRuntime`) exposing **125 WYSIWYG tools** (`AppToolRegistry`) and an optional local MCP HTTP server, paired with a native QtQuick chat sidebar (`ChatSidebar.qml`) — zero Python sidecar or WebEngine overhead.

---

## Build & Run · 构建与运行

### Windows (Canonical Verify & Build)

先按[Windows 工作流](.github/workflows/tag-build.yml)构建固定版本的 OrcaSlicer 依赖。引擎使用同一前缀内的静态 OpenVDB、Blosc、IlmBase 和 TBB。Windows 发布验证统一输出到 `build/`。

```powershell
powershell -ExecutionPolicy Bypass -File scripts/auto_verify_with_vcvars.ps1
./build/OWzxSlicer.exe
```

- 不要创建其他构建目录或手拼 CMake 命令，详见 [`.codex/rules/build-rules.md`](.codex/rules/build-rules.md)。
- `BUILD_LIBSLIC3R` 必须保持 `ON`；启动异常可查看 `build/startup_diagnostics.log`。

### macOS Apple Silicon (Development & Benchmarks)

引擎需要 Homebrew 的 OpenVDB 和对应 CMake 配置。完整依赖见 [macOS 工作流](.github/workflows/mac-release.yml)。

```bash
git submodule update --init --depth 1 third_party/OrcaSlicer
cmake -G Ninja -B build -DCMAKE_BUILD_TYPE=Release \
  -DDEPS_PREFIX=/opt/homebrew \
  -DVCPKG_INSTALLED_DIR=/path/to/macdeps \
  -DCMAKE_PREFIX_PATH="/opt/homebrew/opt/qt;/opt/homebrew;/path/to/macdeps" \
  -DBUILD_LIBSLIC3R=ON -DBUILD_CLI=ON
cmake --build build --parallel
./build/OWzxSlicer.app/Contents/MacOS/OWzxSlicer
```

完成上述全目标构建后，在同一个 `build/` 上运行 CTest。

```bash
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -E '^VisualRegressionTests$'
```

像素截图基线在 Windows 采集。macOS 上的 QML 冒烟与交互用例仍通过 CTest 运行，原生性能测试命令见 [构建规范](.codex/rules/build-rules.md#macos-apple-silicon-development-verification)。

要在本机生成隔离安装包，使用关闭 QML 热重载的 Release 构建，并运行下列命令。未指定 Apple 签名身份时，脚本使用本地临时签名，不适用于正式分发。

```bash
python3 -B tests/perf/test_mac_bundle.py
bash scripts/package_mac_bundle.sh build
```

打包阶段核对主程序和每个随包 Mach-O 的 arm64 最低系统版本。部分 Homebrew 预编译库要求的系统比主程序新。对[已锁定的版本](scripts/mac_runtime.py)，仅在本机安装的库与待打包库 UUID 一致时，从 Homebrew 官方 GHCR 获取相同版本和修订号的 arm64 Tahoe 构建。需要 Homebrew、curl、nm 和 Apple 命令行工具。按 SHA-256 校验并缓存到 `build/mac-runtime-cache/`，再次打包可离线使用。打包前核对导出符号，并检查签名后的完整依赖和隔离安装结果。找不到兼容构建时停止，需为对应版本补齐依赖。开发程序和 Homebrew 安装保持原样。

确认测试实例、配置和用户工程隔离后，在已登录的 macOS 图形桌面上，可单独运行涂装截面的 Cocoa + Metal 验收。用例会打开主窗口，检查实际图形后端、活动实例、截面像素、悬停命中和落笔结果。省略 `OWZX_UI_SHOTS_DIR` 可关闭帧存档。

```sh
OWZX_UI_NATIVE_METAL=1 OWZX_UI_SHOTS_DIR="$PWD/build/paint-frames" \
  ./build/QmlInteractiveUiTests paintClippingViewport
```

验收区域为准备页视口中的活动实例和上方的涂装面板。`PreparePaintPanels.qml` 共用支撑、接缝和多耗材的截面控件。`RhiViewport` 按上游 `GLCanvas3D.cpp` 的规则保持首次裁剪方向，点击「设置视角」才重新对齐。`PaintSection` 和 `OverlayPass` 对照 `GLGizmosCommon.cpp` 与 `MeshUtils.cpp` 隔离实例并填充截面。`EditorPaintAndMeasure.cpp` 按 `GLGizmoPainterBase.cpp` 的规则处理拾取和落笔。

同一屏幕位置在 `paint-upper.png` 显示红色阻止区，裁掉上层并落笔后在 `paint-lower.png` 显示绿色强制区，切入实体后在 `paint-section.png` 显示不可涂装的灰色截面。重置后应恢复上层颜色。该用例检查局部像素和模型写入，Windows 整帧基线由 `VisualRegressionTests` 单独验证。

### 备份和恢复用户预设

在顶栏选择「导出预设包」，勾选用户创建的打印机、耗材和工艺。可选两种格式。

- **保存预设包** 生成一个 `.orca_bundle` 文件，便于与 OrcaSlicer 交换。自定义床面模型和纹理随包保存。请确保源文件可读，格式为 STL、PNG 或 SVG。已有同名文件时，换名重试。需要保留用户预设之间的继承关系时，请同时勾选父项和子项。只选子项会将有效参数写入该项。内置父预设仍需在接收方安装。
- **导出到文件夹** 保留 OWzx 的 JSON 目录格式。请按下面的步骤使用。

1. 选择一个空文件夹。已有同名文件时，换一个目录重试。
2. 保留整个文件夹，包括 `index.json` 和各分类子目录。仅复制清单无法恢复预设。打印主机地址和凭据不会随打印机预设导出。
3. 在目标用户库选择「导入配置」，打开文件夹里的 `index.json`。程序只读取清单列出的预设。遇到同名用户预设，可逐个或全部选择跳过、覆盖。取消会放弃整批操作，包括之前选择的覆盖。内置预设受保护。

「导入配置」可多选旧版 OWzx 单文件包、OrcaSlicer 单预设 JSON、ZIP、`.orca_printer`、`.orca_filament` 和 `.orca_bundle`。此入口会移除后处理脚本。如需使用，请先审核脚本，再手动添加。需要父预设时，请先安装父预设或一起选中。重名重复项、继承链错误或缺失的自定义床面附件会阻止本批导入。覆盖打印机预设会保留本机的打印主机连接信息。

原生压缩包上限为 128 MiB、4,096 个条目。单个预设 JSON 上限为 4 MiB，包内 JSON 合计上限为 32 MiB，床面附件合计上限为 64 MiB。含自定义床面的打印机请使用附带模型或纹理的原生包。

### CLI (`owzx-cli`)

无头 CLI 默认采用 GUI 首启组合 `Creality K1C 0.4 nozzle`、`0.20mm Standard @Creality K1C` 和 `Generic PLA @K1C-all`。CLI 不读取或修改 GUI 用户预设库。打开 3MF 时会在内存中解析可用的系统和内嵌预设。之后追加 STL 会保留工程配置。

工程里的 `post_process` 不能直接授权执行外部程序。载入 3MF 后，项目配置和内嵌预设携带的后处理命令会被停用，工程自动选中的本地工艺也不会带入脚本。本地预设原值保留。确需后处理时，请审核后在界面重新设置，或显式传入可信的 `--load-settings`。旧目录 JSON 和 INI 导入同样清除后处理脚本。

同一参数按以下顺序覆盖，后者优先。出厂与工程预设 → 3MF 工程参数 → `--load-settings <json>` → 显式参数（如 `--layer_height`、`--wall_loops`）。设置文件使用 JSON 对象，`{}` 表示不覆盖。若参数名拼错或值无法解析，CLI 会在切片和导出前报错。

```bash
# 使用出厂默认预设直接切片
./build/owzx-cli --load model.stl --arrange --slice --output-dir out/

# 依次叠加 3MF 项目、JSON 设置文件与命令行显式参数
./build/owzx-cli --load project.3mf --load-settings overrides.json --layer_height 0.15 --slice --output-dir out/
```

---

## Source-Truth Migration · 源码真值迁移

子模块 [`third_party/OrcaSlicer`](third_party/OrcaSlicer) 钉死在上游 `v2.5.3`（`40c05129`）原样，所有 OWzx 兼容与性能优化均通过 [`patches/orcaslicer/`](patches/orcaslicer)（清单见[上游矩阵](docs/上游基线与功能矩阵.md)）在 CMake configure 期自动应用；前端与服务层严格对照上游源码真值在 Qt 6.12 / QML 中承接。

- [研发入口与七项技能](AGENTS.md) · [证据约定](.agents/skills/evidence.md) · [验证规则](.codex/rules/build-rules.md)
- 自动化发布：[`.github/workflows/tag-build.yml`](.github/workflows/tag-build.yml)（推送任意 `v*` tag 自动构建 Windows Release 包）

---

## Documentation · 项目文档

| 文档 / Document | 内容 / Scope |
|---|---|
| [Interactive Benchmark Dashboard](https://wzx011011.github.io/3DPrinter_Qt6/benchmarks/) | 历史性能仪表盘（本地：[docs/benchmarks/index.html](docs/benchmarks/index.html)） |
| [docs/benchmarks/README.md](docs/benchmarks/README.md) | 历史场景实测、阶段耗时和图表，复测前先阅读对标说明 |
| [docs/源码对照迁移任务追踪.md](docs/源码对照迁移任务追踪.md) | 各领域现状、未关闭缺陷、功能缺口与待决策项 |
| [docs/上游基线与功能矩阵.md](docs/上游基线与功能矩阵.md) | 上游 pin、引擎补丁清单与模块对照矩阵 |
| [docs/架构说明.md](docs/架构说明.md) | 分层架构、目录组织、服务边界与线程模型 |
| [docs/ai-control.md](docs/ai-control.md) | 原生 C++ AI 引擎、125 个 MCP 工具与本地 HTTP 服务 |
| [docs/services-status.md](docs/services-status.md) · [docs/依赖与协议边界审计.md](docs/依赖与协议边界审计.md) | 真实/Mock 服务状态与外部协议边界审计 |
| [docs/LAN打印机接入.md](docs/LAN打印机接入.md) · [docs/创想云模型库接入.md](docs/创想云模型库接入.md) | 局域网 Moonraker 与创想云接入文档 |

---

## License & Acknowledgments · 开源许可与致谢

OWzx Slicer 整体以 **GNU Affero General Public License v3.0 (AGPL-3.0)** 开源发布，完整许可正文见根目录 [LICENSE](LICENSE)。分发本软件或其修改版二进制安装包时，请遵循 AGPL-3.0 条款并提供对应源码与许可声明。

OWzx Slicer is licensed under the **GNU Affero General Public License v3.0 (AGPL-3.0)** — see [LICENSE](LICENSE) for full terms.

### 主要上游与第三方组件声明 · Upstream & Third-Party Components

| 组件 / Component | 许可证 / License | 用途与来源 / Role & Source |
|---|---|---|
| **OrcaSlicer** (`v2.5.3`, pin `40c05129`) | AGPL-3.0 | 切片引擎（`libslic3r`）、工程格式与预设基线（承接自 Bambu Studio / PrusaSlicer / Slic3r），见 `third_party/OrcaSlicer/LICENSE.txt` |
| **Creality Print** | AGPL-3.0 | 局域网设备发现与创想云协议适配参考（见 [docs/依赖与协议边界审计.md](docs/依赖与协议边界审计.md)） |
| **Qt 6** | LGPL-3.0 / GPL-3.0 | 桌面跨平台界面、QML、RHI/Metal 图形抽象层与网络运行时 |
| **OpenCASCADE (OCCT)** | LGPL-2.1 (with OCCT exception) | STEP 工业 CAD 模型导入与三角化 |
| **CGAL** | GPL-3.0 | 3D 网格布尔运算与几何修复 |
| **OpenVDB** | MPL-2.0 | 抽壳与体素几何处理 |
| **meshoptimizer** | MIT | 网格顶点缓存与索引优化，见 `vendor/meshoptimizer/LICENSE.md` |
| **FFmpeg** | LGPL-2.1 / GPL | 摄像头视频流解码 |
