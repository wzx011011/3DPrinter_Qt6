<div align="center">

<img src="resources/branding/EmberSlice_1024.png" width="112" height="112" alt="EmberSlice 图标">

# EmberSlice（烬切）

**基于 OrcaSlicer `libslic3r` 的原生 Qt 6.12 桌面 3D 切片软件，集成 Apple Metal / D3D11 渲染、双引擎 AI 参数化 CAD 建模与 Vibe 3D 局部网格编辑。**

[![Qt 6.12](https://img.shields.io/badge/Qt-6.12-D97757?logo=qt&logoColor=white)](#核心架构)
[![QRhi](https://img.shields.io/badge/QRhi-Metal%20%7C%20D3D11-475569)](#核心架构)
[![Core](https://img.shields.io/badge/内核-OrcaSlicer%20v2.5.3%20libslic3r-D97757)](#实测性能)
[![License](https://img.shields.io/badge/协议-AGPL--3.0-475569)](#开源许可与致谢)
[![Languages](https://img.shields.io/badge/多语言-6%20种语言-D97757)](#核心亮点)

[English](README.md) | **简体中文**

[核心亮点](#核心亮点) ·
[实机展示](#实机展示) ·
[实测性能](#实测性能) ·
[核心架构](#核心架构) ·
[构建运行](#快速开始) ·
[参与贡献](CONTRIBUTING.md) ·
[开源许可](#开源许可与致谢)

</div>

---

EmberSlice（烬切）将久经验证的 **OrcaSlicer `v2.5.3`（`libslic3r`）** 切片引擎与 **100% 原生 Qt 6.12 / QML / QRhi** 桌面端结合（macOS 原生 **Metal**，Windows 对接 **D3D11**）。除了流畅的多盘切片与刀路预览，还将**双引擎 AI 参数化 CAD 建模**（`build123d` B-Rep + `Three.js` / `Manifold3D` WASM CSG）、**Vibe 3D 网格直改**（4 节点关节调姿、局部圈选重塑与部件替换）以及内置 **125+ 所见即所得工具的 C++ AI 助手**直接整合进切片工作台。

本页所有性能数据均对应仓库内留档的同机实测与可复现脚本。

<a id="核心亮点"></a>
## 核心亮点

### 1. 原生 Qt 6 + Metal / D3D11 流畅视口
- **硬件实例化刀路预览**：`mmap` 刀路解析直出 **32 字节/段** GPU 实例缓冲，切换着色模式仅更新 UBO LUT（`O(1)`，零 VBO 重建）。
- **大模型与多盘顺滑交互**：`mmap` + TBB 并行 STL/3MF 导入、分块 GPU 网格缓存（视锥/背面剔除 + 空间 LOD + Studio PBR）、Binned-SAH BVH 拾取。Apple Silicon 实测 500 万面 STL（安装版 DMG）导入至几何就绪中位数 **0.586 秒**，GUI 主线程最长停顿 **25 ms**，RSS 约 **1.6 GiB**。
- **完整离线切片工具链**：多盘工程、支撑/接缝/模糊表面/多色涂绘、可变层高曲线、SVG 曲面直拖浮雕、纹理置换、全套校准塔、无头 CLI（`owzx-cli`）、6 种界面语言（`zh_CN`、`en`、`ja`、`ko`、`de`、`fr`）以及烬切深浅双主题。

### 2. 双引擎 AI 参数化建模与灵活模型后端
| | 精密 CAD（引擎 A） | 有机造型（引擎 B） |
|---|---|---|
| **技术栈** | `build123d` 0.14 + OpenCASCADE B-Rep | `Three.js` + `Manifold3D` WASM CSG |
| **适用场景** | 支架、外壳、齿轮、多部件机械结构 | 手办、有机造型、装饰件 |
| **导出格式** | 精确 `.step` + 水密 `.stl` | 100% 水密 `.stl`（`openEdges = 0`） |
| **安全隔离** | 进程外 Python AST 白名单沙箱 | 进程外隔离 Node `vm` 沙箱 |

- **交互式 `PARAMS` 滑块与 `.3mf` 持久化**：暴露的参数可在侧栏本地重算 B-Rep 几何（零额外 AI 请求），支持 3D 视口分步建造时间轴回放（`CadBuildTimelineBar`），参数与脚本随 `.3mf` 工程保存（`Metadata/owzx_parametric_cad.json`）。
- **闭环四视图自检**：每步建模自动离屏渲染四视图供视觉模型核查比例与可打印性。
- **统一聊天入口**支持建模、调整尺寸、移动对象和切片。选中普通网格后，可要求调整手臂、局部重塑、更换部件或根据照片重建配件。Vibe 3D 会带入描述，选定区域或图片后可预览并应用。本地 Qwen 只支持文字，关节可手动标记，或授权兼容视觉模型查看视图。
- **本地模型按需下载（Apple 芯片）**：安装包**不含大模型权重**。在「偏好设置 → AI 助手 → 模型来源 → 本地模型（按需下载）」可选 Qwen2.5-Coder 1.5B（986 MB）或 7B（4.68 GB），无需 API Key；也可切回任意 **OpenAI / Anthropic 兼容端点**、**Ollama**、本机官方 CLI（**Codex** / **Claude Code** / **Antigravity**），或通过仅限本机回环的 **MCP HTTP 服务器**外部接入（见 [MCP 接入指南](docs/mcp-quickstart.md)）。

### 3. Vibe 3D 普通网格直接编辑
网上下载的普通 `.stl` / `.3mf` 没有参数脚本怎么办？从侧栏打开 **Vibe 3D**：
- **4 节点手臂姿态**：依次点击肩、肘、腕与目标点即可弯曲机械臂或手办肢体——通过单闭合肩部截断、关节自适应细分及 CGAL 精确流形/无自交校验保障可打印性。
- **局部圈选重塑**：圈选可见表面进行凸起、内凹、提拉、平滑、扭转或弯曲，仅修改圈内区域，其余网格字节级不变。
- **部件 / 选区替换**：支持整件或圈选局部替换，提供前后并排对比与一步撤销/重做。

### 4. OrcaSlicer 互通与多品牌局域网打印
- **安全预设互导**：兼容官方 `.orca_bundle` / `.orca_printer` / JSON 预设包（导入剥离可执行 `post_process` 脚本，导出剥离主机凭据）。
- **12 / 17 上游 PrintHost 异步客户端**：支持 Moonraker/Klipper、OctoPrint、PrusaLink、PrusaConnect、Duet（RRF/DSF）、CrealityPrint、Repetier、Obico、AstroBox、MKS、ESP3D、FlashAir，默认开启 Klipper/Moonraker mDNS 与摄像头探测。
- **跨卷原子导出**：解决 macOS 下 SMB/exFAT/FAT32 卷独占重命名失败问题。

<a id="实机展示"></a>
## 实机展示

Apple Silicon Release 构建在 QRhi **Metal** 下的真实画面：

| ![履带机器人 6 滑块与四视图核对](docs/assets/showcase/emberslice_robot_parametric_metal.png)<br>**参数化 CAD · 实时滑块与四视图核对** | ![AI 参数化正齿轮与建造时间轴](docs/assets/showcase/emberslice_ai_cad_gear_metal.png)<br>**精密 B-Rep 齿轮 · 分步建造时间轴** |
|---|---|
| 五步构型履带机器人（59,290 面水密 B-Rep），6 个滑块原地重算抬头、歪头、眼角与抬手姿态，支持四视图核对、步骤回放与 STEP 导出。 | 一句话生成 OpenCASCADE B-Rep 正齿轮（STL + STEP），实时拖滑块改齿数/模数/中心孔，并在视口逐步回放建模过程。 |
| ![Vibe 3D 4 节点手臂姿态对比](docs/assets/showcase/emberslice_vibe3d_pose_metal.png)<br>**Vibe 3D · 普通 STL 四节点改姿态** | ![Vibe 3D 局部圈选重塑对比](docs/assets/showcase/emberslice_vibe3d_sculpt_metal.png)<br>**Vibe 3D · 圈选局部重塑** |
| 在普通 STL 上依次标注肩、肘、腕与目标点弯曲机械臂与三指夹爪，通过 CGAL 流形与无自交校验。 | 圈选胸甲 85 个可见面局部凸起 2.5 mm，其余网格原封不动，支持一步应用与撤销。 |
| ![Metal 456 层刀路切片预览](docs/assets/showcase/emberslice_sliced_preview_metal.png)<br>**硬件实例化 Metal 刀路预览** | ![准备工作台与进程内 AI 助手](docs/assets/showcase/emberslice_prepare_ai_metal.png)<br>**准备工作台 · 125+ 所见即所得 AI 工具** |
| 改完直接应用回 Creality K1C 打印盘并实切预览（456 层、213,691 步路径），32 B/段硬件实例化流畅渲染。 | 原生 QML 工作台与纹理 PEI 底板，内置 C++ AI 助手与破坏性操作确认卡。 |

<a id="实测性能"></a>
## 实测性能

### 纯切片内核 · 同机 A/B 对比上游 OrcaSlicer v2.5.3（2026-12-21）

Apple M6（macOS 27.0 / 16 GiB / Release）预热后交替测 6 对，统计 `Print::process()` 中位耗时，四组模型**可执行 G-code 指令 100% 一致**（见[测量方法](docs/performance-comparison.md)与[原始数据](docs/benchmarks/kernel-20261221.json)）：

| 测试模型 | `Print::process()` 中位耗时变化 | 交替对更优 | 可执行指令一致性 |
|---|---:|---:|---|
| 网格支撑悬挑塔 | **-45.39%** | 6 / 6 | 完全一致 |
| 折扇（高表面细节） | **-18.88%** | 6 / 6 | 完全一致 |
| 20 对象多件满盘 | **-15.64%** | 6 / 6 | 完全一致 |
| 40 万面球体 | **-2.32%** | 4 / 6 | 完全一致 |

### 端到端 CLI 与视口阶段

- **双端 CLI 对标**（2026-12-17，同台 Apple M6，三轮交替冷启，含启动到导出退出）：40 万面球体 **949.2 ms** vs. 1,924.7 ms（**2.03×**，421 vs. 576 MiB 峰值内存）；500 层带支撑悬挑塔 **959.5 ms** vs. 1,749.3 ms（**1.82×**，`executable_sequence_equal=True`，498 vs. 572 MiB）。边界条件与复测脚本见 [docs/performance-comparison.md](docs/performance-comparison.md)。
- **进程内 `PerfBench` 中位数**：200 万面 STL 加载 **53 ms** · 场景展开 **9 ms** · BVH 射线拾取一致 **32/32** · 40 万面切片 **482 ms** · 250 层预览解析 **33 ms**。

<a id="核心架构"></a>
## 核心架构

```mermaid
flowchart LR
  subgraph UI["原生 Qt 6.12 / QML 界面（src/qml_gui）"]
    PAGES["准备 · 装配 · 预览 · 监控 · 校准"] --> VM["ViewModels（src/core/viewmodels）"]
  end
  subgraph RT["独立 QRhi 渲染线程"]
    RHI["Metal（macOS）/ D3D11（Windows）"] --> GPU["分块 GPU 缓存 · 32 B/段刀路 · Studio PBR · SAH BVH"]
  end
  VM -->|"不可变快照"| RT
  subgraph CORE["核心服务（src/core）"]
    ENGINE["libslic3r（OrcaSlicer v2.5.3 + patches/）"]
    CAD["CAD 沙箱（build123d · Three.js/Manifold3D）"]
    VIBE["Vibe 3D（关节姿态 · 局部重塑 · 选区替换 · CGAL 校验）"]
    AI["原生 C++ AI 运行时 · 125+ 工具 · MCP 服务器"]
    HOST["PrintHost 与局域网（12/17 协议 · mDNS）"]
  end
  VM --> CORE
  AI --> CAD
  CAD -->|"STL / STEP / 3MF"| ENGINE
  VIBE -->|"水密网格"| ENGINE
  ENGINE -->|"G-code"| GPU
```

`src/core` 严格零反向依赖 `src/qml_gui`；网格重数据不进入 QML 绑定层，仅以不可变快照传递至独立 QRhi 渲染线程；`third_party/OrcaSlicer` 固定在上游 `40c05129`，所有内核加速补丁均清晰维护在 [`patches/orcaslicer/`](patches/orcaslicer)。详见 [`docs/架构说明.md`](docs/架构说明.md)。

### 仓库目录结构

```text
├── src/
│   ├── core/          # 业务服务、ViewModel、libslic3r 桥接、AI 运行时、Vibe 3D、CAD 沙箱
│   ├── qml_gui/       # 原生 Qt 6.12 QML 页面、面板、弹窗、QRhi/Metal/D3D11 渲染与着色器
│   └── cli/           # 无头命令行切片入口 owzx-cli
├── patches/orcaslicer/ # 叠加在 OrcaSlicer v2.5.3 之上的编号内核补丁集
├── third_party/       # OrcaSlicer 子模块（钉版 v2.5.3 / 40c05129）
├── tests/             # 55+ 套 CTest / QtTest（切片、CAD、Vibe 3D、AI 安全、窗口交互）
├── scripts/           # 打包脚本、CAD 沙箱运行器、多语言审计、公开基准套件
├── tools/             # G-code 比对器、qmllint 与样式门禁、渲染微基准
├── packaging/         # Windows Inno Setup 与发布脚本
├── i18n/              # 6 语种 Qt 翻译源文件与工作流
├── resources/         # 品牌资源、混色光谱数据、第三方许可声明
└── docs/              # 架构说明、AI/MCP 文档、性能基准、平台发布指南与实机素材
```

<a id="快速开始"></a>
## 快速开始：构建与运行

### macOS（Apple Silicon）

```sh
git clone --recursive https://github.com/wzx011011/3DPrinter_Qt6.git
cd 3DPrinter_Qt6

brew install cmake ninja qt@6 boost gmp mpfr eigen nlohmann-json libomp opencv openvdb \
  cereal cgal nlopt assimp draco opencascade tbb libpaho-mqtt ffmpeg node
bash scripts/prepare_mac_libnoise.sh

cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_LIBSLIC3R=ON -DLIBSLIC3R_FROM_SOURCE=ON -DBUILD_CLI=ON \
  -DDEPS_PREFIX="$(brew --prefix)" -DVCPKG_INSTALLED_DIR="$PWD/build/mac-libnoise" \
  -DCMAKE_PREFIX_PATH="$(brew --prefix qt@6);$(brew --prefix);$PWD/build/mac-libnoise"
cmake --build build --parallel

./build/OWzxSlicer.app/Contents/MacOS/OWzxSlicer
```

运行离屏测试门禁或无头 CLI 切片：

```sh
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -E '^VisualRegressionTests$'
./build/owzx-cli --load model.stl --arrange --slice --output-dir out/
```

构建本地临签 macOS `.app` / `.dmg`（详见 [docs/macos-release.md](docs/macos-release.md)）：

```sh
python3 -B tests/perf/test_mac_bundle.py
bash scripts/package_mac_bundle.sh --adhoc build
```

### Windows

```powershell
powershell -ExecutionPolicy Bypass -File scripts/auto_verify_with_vcvars.ps1
./build/OWzxSlicer.exe
```

### 可选 CAD 沙箱（手动开发配置）

Apple 芯片 Mac 用户可直接在聊天框提出建模需求。缺少组件时，确认下载 Python 与 build123d、Node.js 与 Three.js 组件或 [TripoSR](docs/vibe-reconstruction.md)，软件会在校验后继续当前任务。开发者也可以手动配置环境。

```sh
scripts/cad/setup_threejs_sandbox.sh          # Three.js + Manifold3D 沙箱（~/.cache/owzx-threejs-sandbox）
python3 -m pip install "build123d>=0.14"      # OpenCASCADE B-Rep 沙箱
python3 -m unittest discover -s tests/cad -v  # 沙箱冒烟测试
```

### 可选四视图车辆拟合

通过「文件 → 导入 → 多视角重建 → 本地汽车模型」打开。**从视图构建**会测量四张透明背景正交立面图，无需加载车辆模板即可构建 120 mm 车身模型（也可显式选择 Zeekr 001 Plus 模板）。两种模式都会比对投影轮廓，输出彩色 GLB 供预览并生成单一体 STL 供摆放切片；详见 [输入与验证指南](docs/Pixal3D多视角重建.md)。

软件内置拟合脚本，如需使用请从仓库根目录为当前用户安装一次可选 Python 3.12 运行时：

```sh
python3.12 -m venv "$HOME/.cache/owzx-vehicle-fit"
"$HOME/.cache/owzx-vehicle-fit/bin/python" -m pip install --only-binary=:all: -r scripts/cad/vehicle_fit/requirements.txt
```

```powershell
py -3.12 -m venv "$HOME/.cache/owzx-vehicle-fit"
& "$HOME/.cache/owzx-vehicle-fit/Scripts/python.exe" -m pip install --only-binary=:all: -r scripts/cad/vehicle_fit/requirements.txt
```

也可以将 `OWZX_VEHICLE_PYTHON` 设为已安装依赖的可信解释器绝对路径。在运行时存在的情况下重新配置 CMake，会额外注册 `VehicleFitTests` 与 `VehiclePanelTests` 套件（Python 3 可用时同时注册 `ThreejsSandboxTests` 与 `CadSandboxTests`）。常规切片不依赖该环境。

## 当前状态与范围边界

- **macOS（Apple Silicon）已就绪**：完整离线切片、多盘零重建预览、双引擎 AI 参数化建模、Vibe 3D 关节姿态/局部重塑/换件、可选按需下载本地 Qwen 1.5B/7B、6 语种界面、无头 CLI，以及完整离屏 CTest 门禁覆盖（含 `ThreejsSandboxTests`，配置可选车辆运行时后同步覆盖 `VehicleFitTests` 与 `VehiclePanelTests`）。
- **推进中 / 暂缓项**：
  - **Windows 宿主验收**：D3D11 视觉与安装流程待 Windows 实机验收；系统级沙箱到位前 Windows 端禁用 CAD 脚本执行（[docs/windows-release.md](docs/windows-release.md)）。
  - **Apple 公证**：当前 macOS 试用 DMG 采用临时签名（首次打开需右键「打开」）。
  - **实体打印机联调**：PrintHost 客户端已完成本地回环协议验证，实体多机型联调持续推进中。
  - **专有云通道**：Bambu 云绑定、OTA 与 SLA 树脂管线不在当前范围内。

## 项目文档

| 文档 | 说明 |
|---|---|
| [CONTRIBUTING.md](CONTRIBUTING.md) | 构建约定、分层边界、测试要求与 PR 检查清单 |
| [docs/架构说明.md](docs/架构说明.md) | 架构分层、线程模型、QRhi 渲染与服务边界 |
| [docs/ai-control.md](docs/ai-control.md) | 原生 AI 运行时、本地模型、125+ 工具与 CAD 沙箱 |
| [docs/mcp-quickstart.md](docs/mcp-quickstart.md) | Claude Code、Cursor 等外部 MCP 客户端接入指南 |
| [docs/vibe-reconstruction.md](docs/vibe-reconstruction.md) | Vibe 3D 可选本地图生模型配置说明 |
| [docs/performance-comparison.md](docs/performance-comparison.md) | 可复现的性能基准方法与分轮数据 |
| [docs/macos-release.md](docs/macos-release.md) · [docs/windows-release.md](docs/windows-release.md) | 平台打包、验证与发布流程 |
| [docs/LAN打印机接入.md](docs/LAN打印机接入.md) | Moonraker / Klipper 与创想局域网打印接入 |
| [docs/上游基线与功能矩阵.md](docs/上游基线与功能矩阵.md) | 上游 OrcaSlicer v2.5.3 钉版、补丁清单与功能对照 |

<a id="license--acknowledgments"></a>
## 开源许可与致谢

EmberSlice 基于 **GNU Affero General Public License v3.0（AGPL-3.0）** 开源发布，详见 [LICENSE](LICENSE) 与 [resources/licenses/THIRD-PARTY.md](resources/licenses/THIRD-PARTY.md)。

| 组件 | 许可证 | 用途 |
|---|---|---|
| **OrcaSlicer**（`v2.5.3`，钉版 `40c05129`） | AGPL-3.0 | 切片核心（`libslic3r`）、3MF 工程与预设基线（承接 Bambu Studio / PrusaSlicer / Slic3r） |
| **Creality Print** | AGPL-3.0 | 局域网发现与创想云协议参考 |
| **Qt 6** | LGPL-3.0 / GPL-3.0 | 桌面 UI、QML、QRhi（Metal / D3D11）与网络层 |
| **OpenCASCADE (OCCT)** | LGPL-2.1（含 OCCT 例外） | STEP 导入与 B-Rep 几何内核 |
| **build123d**（`0.14`） | Apache-2.0 | 参数化 B-Rep 建模引擎（进程外沙箱） |
| **Three.js** & **Manifold3D** | MIT / Apache-2.0 | 有机 CSG 沙箱与水密布尔运算 |
| **CGAL** & **OpenVDB** | GPL-3.0 / MPL-2.0 | 网格布尔、Vibe 3D 流形校验与体素处理 |
| **meshoptimizer** & **FFmpeg** | MIT / LGPL-2.1 | 网格索引优化与摄像头视频流解码 |
