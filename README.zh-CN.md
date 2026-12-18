<div align="center">

<img src="resources/branding/EmberSlice_1024.png" width="120" height="120" alt="EmberSlice 图标">

# EmberSlice（烬切）

**原生 Qt 6.12 + QRhi（Metal / D3D11）桌面 3D 打印切片软件，内置双引擎 AI 参数化建模沙箱，并对 OrcaSlicer `libslic3r` 拥有经刀路等效校验的切片提速。**

[![Qt](https://img.shields.io/badge/Qt-6.12-D97757?logo=qt&logoColor=white)](#架构)
[![Graphics](https://img.shields.io/badge/QRhi-Metal%20%7C%20D3D11-475569)](#架构)
[![Engine](https://img.shields.io/badge/Slicer%20Core-OrcaSlicer%20v2.5.3%20libslic3r-D97757)](#实测性能)
[![License](https://img.shields.io/badge/License-AGPL--3.0-475569)](#开源许可与致谢)
[![Languages](https://img.shields.io/badge/Languages-6%20·%20zh%20en%20ja%20ko%20de%20fr-D97757)](#为什么选择-emberslice)

[English](README.md) | **简体中文**

[核心优势](#为什么选择-emberslice) ·
[AI 建模](#双引擎-ai-参数化建模与进程内切片代理) ·
[实机展示](#实机效果展示) ·
[实测性能](#实测性能) ·
[核心架构](#架构) ·
[构建运行](#快速开始构建与运行) ·
[开源许可](#开源许可与致谢)

</div>

---

EmberSlice（烬切）以久经验证的 **OrcaSlicer `v2.5.3`（`libslic3r`）** 切片内核为基础——上游钉死在 `40c05129`，并叠加我们自研的补丁系列提速——配以 **100% 原生 Qt 6.12 / QML / QRhi** 前端（macOS 走原生 **Metal**，Windows 走 **D3D11**）、**双引擎 AI 参数化建模沙箱**（build123d + Three.js/Manifold3D），以及带 **125 个所见即所得工具**的**进程内 C++ AI 代理**。不依赖 Python 附属进程、不内嵌浏览器、不经过 OpenGL 兼容层。

本 README 中的每一个数字都可回溯到仓库内留档的实测记录——数据来源、硬件和方法见[实测性能](#实测性能)。

<a id="为什么选择-emberslice"></a>
## 为什么选择 EmberSlice？

### 原生速度与零卡顿 3D 视口

纯 C++ / Qt 6.12 / QML / **QRhi**——没有 WebEngine，没有场景图垫片。macOS 上以原生 **Metal** 渲染；QRhi 层在 Windows 上对接 **D3D11**。

- **硬件实例化刀路预览**：`mmap` 刀路解析器直接写入 **32 字节/段** 的 GPU 实例缓冲，换色只需一次 UBO LUT 更新（O(1)）——零 VBO 重建。
- **分块 GPU 网格缓存**，配合视锥/背面剔除、空间 LOD、Studio PBR 与柔和地面接触阴影。
- **并行 Binned-SAH BVH 拾取**，`mmap` + TBB 64 桶二进制 STL/3MF 导入。
- **大模型表现**（500 万面 STL，安装版 DMG，仅限该机该模型）：导入到几何就绪 **0.586 秒**（三轮中位数），GUI 最长帧间隔 **25 毫秒**（中位数），退出时 RSS 约 **1.6 GiB**——见 [MAC-05](tests/README.md#mac-05-法线模型尺寸和安装版对照)。
- **烬切主题**：陶土橙 `#D97757` 主色贯穿暖炭黑（深色）与暖羊皮白（浅色）双主题，246 枚工具栏/侧栏/激活态图标全部重绘。
- **6 种界面语言**：`zh_CN`、`en`、`ja`、`ko`、`de`、`fr`——全部用户可见文案经六语严格审计（发布门禁 3,925/3,925）。
- **6-DOF 穿越机相机**：支持压弯 Roll 与广角 FOV，经 60 fps Metal 录屏验证。

### 双引擎 AI 参数化建模与进程内切片代理

不离开应用，就能建出切片软件单凭自身建不出的东西：

| | 引擎 A · 精密 | 引擎 B · 有机 |
|---|---|---|
| **技术栈** | `build123d` 0.14 + OpenCASCADE（B-Rep） | `Three.js` + `Manifold3D` WASM CSG（隔离 Node 沙箱） |
| **擅长** | 机械与功能件——支架、外壳、治具 | 手办、机甲、灯具、有机雕塑 |
| **输出** | 精确 `.step` + 水密 `.stl` | 100% 水密 `.stl`（`openEdges = 0`、`nonManifoldEdges = 0`） |
| **安全** | AST 白名单沙箱（禁文件系统/网络/进程访问） | 隔离 Node `vm` 沙箱 |

围绕双引擎的代理闭环：

- **闭环 VLM 自检**：每一步建模都渲染成确定性的四视图离屏图像集，先经视觉模型复核再采纳；HTTP 400/422 端点自动降级为纯文本会话。
- **交互式 `PARAMS` 滑块**：脚本自带滑块模式定义；在侧栏实时调尺寸，模型即时重建。
- **分步时间轴 HUD**：每道工序都可在中央 3D 视口逐步回放（`CadBuildTimelineBar`），切片或重建前自动恢复终态几何体。
- **`.3mf` 持久化**：参数化脚本与参数随工程一同保存（`Metadata/owzx_parametric_cad.json`）。
- **自带模型**：任何 **OpenAI 兼容或 Anthropic 兼容的 HTTP 端点**都能用，内置智谱 GLM、DeepSeek、通义千问、Claude、OpenAI、Gemini、本地 Ollama 的一键预设。仅绑定本机回环的 **MCP HTTP 服务器**（Bearer Token 鉴权）还能让 Claude Code、Cursor 等外部客户端驱动同一套工具注册表。
- **本机官方 CLI 后端——零 API Key**：不走 HTTP 密钥时，代理可以直接驱动本机已登录的官方 CLI——**Codex CLI**（`codex exec --json`）、**Claude Code CLI**（`claude -p --output-format stream-json --verbose`）与 **Antigravity CLI**（`agy -p --output-format stream-json`）——只使用其文档化的公开流式接口。CLI 回合经确定性工具调用封装，与 HTTP 回合抵达完全相同的工具注册表和权限门禁（`AiCliAdapter`）。
- **四层实时过程 UI，极限负载加固**：可折叠的流式思考卡片、带 KB 进度与尾部预览的工具脚本起草卡片、带计时器的底部活动栏，实时呈现每个回合。流式增量经 50 ms 定时器合并（约 20 Hz 上限，每个回合边界无损落盘），终结 O(N²) 字形整形；`DelegateChooser` 单卡片行把每行转录实例化的 QML 对象从 50 个降到 3–16 个（约减 83%）。
- **模块化 AI 技术栈**：SSE 解码（`AiSseParsers`）、CLI 传输（`AiCliAdapter`）、系统提示词（`AiSystemPrompt`）与领域工具单元（`AiSceneTools` / `AiPresetSliceTools` / `AiCadTools`）各自独立；`CadSandboxRunner` + `CadProjectPersistence` 支撑 CAD 闭环，五个单卡片组件（`panels/chat/Ai*.qml`）支撑聊天界面。
- **125 个所见即所得的进程内工具**（`AppToolRegistry`）：选择、变换、排版、预设、切片、导出——破坏性操作必须在聊天里确认。全部在应用进程内运行：无 Python 附属进程，无 WebEngine。

### 多品牌局域网打印与诚实的 Orca 互通

- **上游 17 个 PrintHost 协议中 12 个**具备真实异步客户端：Moonraker/Klipper、OctoPrint、PrusaLink、PrusaConnect、Duet（RRF + DSF）、CrealityPrint、Repetier、Obico、AstroBox、MKS、ESP3D、FlashAir。其余 5 个（UltiMaker、Flashforge、SimplyPrint、ElegooLink、3DPrinterOS）如实标注为尚未实现。
- **通用 Klipper/Moonraker 发现，默认开启**：设备监控页默认进入真实局域网 `moonraker` 模式——mDNS 扫描 + `/server/info` 回退探测，并经 `/server/webcams/list` 自动发现摄像头——与创想局域网协议并存。
- **安全的预设互通**：导入官方 `.orca_bundle` / `.orca_printer` / JSON 预设包时会剥离可执行的 `post_process` 脚本（仅载入文件不会获得执行权），同时保留 `filament_colour` 往返；导出会剥离打印主机凭据。
- **跨卷原子导出**：修复 macOS 上 SMB/exFAT/FAT32 卷 `renamex_np(RENAME_EXCL)` 失败的真实缺陷，已在真实挂载的 SMB 卷上验证。
- **诚实说明**：每个 PrintHost 客户端都经本地回环夹具验证（真实 TCP 服务、Digest 认证、WebSocket 启动链——`PrintHostServiceTests` 24/24）。跨社区打印机的真机验证**仍在推进**，物理打印机固件联调目前属于暂缓项——见[当前状态与路线图](#诚实状态与路线图)。

<a id="实机效果展示"></a>
## 实机效果展示

Release 构建在 QRhi **Metal**（Apple Silicon）上的真实画面，烬切陶土橙主题：

| ![AI 参数化正齿轮与 PARAMS 滑块（Metal）](docs/assets/showcase/emberslice_ai_cad_gear_metal.png)<br>**AI 参数化建模 · 实时 `PARAMS` 滑块** | ![AI 四视图自检缩略图（Metal）](docs/assets/showcase/emberslice_ai_cad_quadview_metal.png)<br>**闭环 VLM 自检 · 四视图缩略图** |
|---|---|
| 一句提示 → OpenCASCADE B-Rep 正齿轮（水密 STL + 精确 STEP），在侧栏拖滑块（齿数、模数、轴孔……）即时重建；聊天内时间轴 HUD 可逐步回放每道工序（图为第 4/4 步）。 | 每步建模都渲染成确定性的四视图离屏图像集，先经视觉模型复核再采纳。 |
| ![AI 参数化耳机挂钩（Metal）](docs/assets/showcase/emberslice_ai_cad_hook_metal.png)<br>**AI 参数化挂钩 · 追问续建（v2）** | ![准备工作台与进程内 AI 助手（Metal）](docs/assets/showcase/emberslice_prepare_ai_metal.png)<br>**准备工作台 · 进程内 AI 助手** |
| 一句追问追加桌面耳机挂钩；拖动暴露出的滑块模式（桌面厚度、挂钩宽度、壁厚、托臂）实时重建。 | 原生 QML 工作台铺在纹理 K1C PEI 板上——助手提供一键切片提示词，背后是 125 个所见即所得的进程内工具（无附属进程、无 WebEngine）。 |

<a id="实测性能"></a>
## 实测性能

与**官方 OrcaSlicer 2.5.3** 的同机双端 CLI 对标——三轮交替串行、无预热，两端切片同一份固定摆放的单盘 3MF（Apple M6、macOS 27.0、16 GiB、Release 构建，2026-12-17，引擎补丁 `0028`/`0029` 合入后）。**只有刀路校验等效的场景才计算倍率**；分轮原始 JSON 留档在文档旁路。

| 场景 | EmberSlice CLI | OrcaSlicer 2.5.3 CLI | 提速 | 刀路等效性 | 峰值内存（Ember / Orca） |
|---|---:|---:|---:|---|---|
| 40 万面球体 · 500 层 | **949.2 ms**（三轮最小） | 1,924.7 ms | **2.03×** | ✅ 334,155 条机器指令 0 差异 | **421** / 576 MiB |
| 悬挑塔 · 500 层含支撑 | **959.5 ms**（三轮最小） | 1,749.3 ms | **1.82×** | ✅ `executable_sequence_equal=True` | **498** / 572 MiB |
| 200 万面网格 · 20 岛屿 · 90 层 | **2,959.6 ms**（中位数） | 3,608.6 ms（中位数） | **1.22×** | ✅ 694,372 = 694,372 条可执行指令（24 处 M73/元信息行不同） | — |

补充单端场景（同机，EmberSlice CLI）：

- **20 壳体拆分 + 支撑**（`--split --enable_support 1`）：4,512.2 ms → **2,482.3 ms**（端到端 1.82×）。
- **500 万面精密模型 + 参数化 CAD 组合 3MF**（75.7 MB，500 层）：28.43 s → **17.81 s**（加载 18.77 s → 10.54 s）。

进程内阶段（PerfBench，三轮中位数）：200 万面加载 **54 ms** · 场景展开 **10 ms** · BVH 射线拾取一致性 **32/32** · 40 万面切片 **497 ms** · 预览解析 **33 ms** · 250 层。发布 QA 门禁复测**零回归**（切片 482 ms、加载 53 ms、展开 9 ms）。

### 方法与诚实说明

- **数据来源**：完整测量边界、分轮数据与验证流程见 [`docs/performance-comparison.md`](docs/performance-comparison.md)（双端 CLI）与 [`docs/perf-baseline.md`](docs/perf-baseline.md)（同机基线）。大模型 GUI 数据来自安装版 DMG 对照，见 [`tests/README.md` · MAC-05](tests/README.md#mac-05-法线模型尺寸和安装版对照)——仅覆盖该机该球体。
- **计数规则**：只有两端都产出可解析 G-code、生效参数等价且指令序列校验通过时才发布倍率。存在差异的场景（如接缝/空移路径）保留耗时但**不给倍率**。
- **历史诚实**：补丁 `0028`/`0029` 落地前（2026-12-15 基线），40 万面球体上 EmberSlice 曾*略慢*于官方 OrcaSlicer（约 0.95×）。上表提速是当前构建的属性，在补丁合入后重新实测。
- **适用范围**：所有数字均为单机（Apple M6）结果。可通过文档化的基准入口复现，不是编造的实验室数字——在你的硬件上会有差异。

<a id="架构"></a>
## 架构

```mermaid
flowchart LR
  subgraph UI["100% 原生 Qt 6.12 QML 界面"]
    PAGES["准备 · 装配 · 预览 · 监控 · 校准"] --> VM["ViewModels（src/core/viewmodels）"]
  end
  subgraph RT["独立 QRhi 渲染线程"]
    RHI["QRhi — macOS Metal / Windows D3D11"] --> GPU["分块 GPU 缓存 · 32 B/段实例化刀路 · Studio PBR · Binned-SAH BVH 拾取"]
  end
  VM -->|"不可变场景快照"| RT
  subgraph CORE["核心服务（src/core）"]
    ENGINE["libslic3r 切片引擎 — OrcaSlicer v2.5.3 + 补丁系列 0021–0029"]
    CAD["双引擎 CAD 沙箱 — build123d（B-Rep）· Three.js + Manifold3D（WASM CSG）"]
    AI["原生 AI 运行时 — 125 个进程内工具 · HTTP + 本机官方 CLI · 回环 MCP 服务器"]
    HOST["PrintHost 与局域网 — 12/17 协议 · mDNS · 摄像头探测"]
    SVC["预设 · 工程 · 导出服务"]
  end
  VM --> CORE
  AI --> CAD
  CAD -->|"STL / STEP / 3MF"| ENGINE
  ENGINE -->|"G-code"| GPU
  HOST -->|"上传 · 开始打印"| SVC
```

关键结构规则由发布门禁的守卫测试强制执行：`src/core` 不反向包含 `src/qml_gui`（反向依赖为 0）；重数据以不可变快照跨越 QML 绑定层，绝不把活网格塞进绑定；渲染线程独占自己的 QRhi 上下文；AI 运行时、CAD 沙箱与打印主机客户端是各自带队列和取消路径的独立子系统。完整分层、线程与服务边界图见 [`docs/架构说明.md`](docs/架构说明.md)。

<a id="快速开始构建与运行"></a>
## 快速开始：构建与运行

唯一构建目录是 `build/`。不要创建其他构建目录或手拼 CMake 命令——规则与平台门禁见 [`.codex/rules/build-rules.md`](.codex/rules/build-rules.md)。

### macOS（Apple Silicon）

上游钉版（`OrcaSlicer v2.5.3` @ `40c05129`）在 CMake configure 期从 [`patches/orcaslicer/`](patches/orcaslicer) 自动应用——保持 `BUILD_LIBSLIC3R=ON`。依赖遵循发布工作流（[`.github/workflows/mac-release.yml`](.github/workflows/mac-release.yml)）：

```sh
git clone --recursive https://github.com/wzx011011/3DPrinter_Qt6.git
cd 3DPrinter_Qt6

brew install cmake ninja qt@6 boost gmp mpfr eigen nlohmann-json libomp opencv openvdb

cmake -S . -B build -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DBUILD_LIBSLIC3R=ON -DLIBSLIC3R_FROM_SOURCE=ON -DBUILD_CLI=ON \
  -DCMAKE_PREFIX_PATH="$(brew --prefix qt@6)"
cmake --build build --parallel

./build/OWzxSlicer.app/Contents/MacOS/OWzxSlicer   # 内部目标名保持兼容
```

在同一个 `build/` 上运行离屏测试门禁：

```sh
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -E '^VisualRegressionTests$'
```

无头 CLI 切片（默认预设与 GUI 首启组合一致——Creality K1C 0.4 喷嘴、0.20 mm Standard、Generic PLA）：

```sh
./build/owzx-cli --load model.stl --arrange --slice --output-dir out/
```

打包自包含 DMG（本地临时签名——**未经**公证，见[当前状态与路线图](#诚实状态与路线图)）：

```sh
python3 -B tests/perf/test_mac_bundle.py
bash scripts/package_mac_bundle.sh build   # → build/EmberSlice-macos-arm64.dmg
```

### Windows

规范的验证与构建路径（引擎使用依赖前缀内的静态 OpenVDB/Blosc/IlmBase/TBB）：

```powershell
powershell -ExecutionPolicy Bypass -File scripts/auto_verify_with_vcvars.ps1
./build/OWzxSlicer.exe
```

说明：Windows 宿主验证目前属于**暂缓**项——见[当前状态与路线图](#诚实状态与路线图)。

### 可选：AI 建模沙箱安装

引擎 B（Three.js + Manifold3D）运行在隔离 Node 沙箱中；引擎 A 需要启动沙箱运行器的解释器能导入 `build123d`：

```sh
scripts/cad/setup_threejs_sandbox.sh          # 将 `three` + `manifold-3d` 安装到 ~/.cache/owzx-threejs-sandbox
python3 -m pip install "build123d>=0.14"      # 引擎 A（OpenCASCADE B-Rep）

# 两个沙箱的冒烟检查（5 + 6 例）：
python3 -m unittest discover -s tests/cad -v
```

性能基准入口的模型夹具：

```sh
python3 scripts/perf/gen_benchmark_models.py build/perf_models
```

<a id="诚实状态与路线图"></a>
## 诚实状态与路线图

**当前已验证可用**（证据链接见 [`docs/源码对照迁移任务追踪.md`](docs/源码对照迁移任务追踪.md)，MAC-77 → MAC-81）：

- 完整离线切片栈：多盘工程、支撑、逐对象设置、高度范围、校准全家桶（回抽 / 压力提前 / 流量 / 输入整形 / 温度塔）、撤销重做、崩溃恢复、工程保存重开、无头 CLI。
- 双引擎 AI 参数化建模，含 VLM 自检、参数滑块、时间轴 HUD 与 `.3mf` 持久化；本机官方 CLI 后端（Codex / Claude Code / Antigravity）与合并流式增量的实时聊天 UI。
- 12/17 PrintHost 协议（回环验证）、通用 Klipper/Moonraker 发现 + 摄像头探测、与 OrcaSlicer 的预设互通、SMB/exFAT 原子导出。
- MAC-81 发布门禁：30/30 CTest 套件（1,417 项 QtTest，0 失败 / 0 跳过）、CAD 沙箱 11/11、六语严格审计 3,925/3,925、PerfBench 零回归、DMG 隔离安装验证（SHA-256 校验的 `EmberSlice-macos-arm64.dmg`，283 个 arm64 Mach-O，离线 CLI 全链路）。

**暂缓 / 已知限制**：

- **Windows 宿主与 D3D11 对等**——QRhi 的 D3D11 后端路径存在，但 Windows 适配、门禁与验收已暂停；像素基线在 Windows 采集，当前构建未重新校验。
- **正式 Apple 签名与公证**——当前 DMG 为临时签名；Gatekeeper 会告警，属预期。公证待付费 Apple Developer 账号。
- **真机打印验证**——PrintHost 客户端已通过回环测试；等待硬件到位后在实体社区打印机上做固件级联调。
- **专有云通道**——Bambu 云/设备绑定、OTA 与 SLA 树脂管线不在范围内；隐藏的入口没有后端支撑，不作为功能宣传。
- 12 个协议之外的局域网协议覆盖；多机任务聚合与批量发送。

<a id="项目文档"></a>
## 项目文档

| 文档 | 内容 |
|---|---|
| [docs/performance-comparison.md](docs/performance-comparison.md) | 测量边界、双端 CLI 方法、原始记录位置 |
| [docs/源码对照迁移任务追踪.md](docs/源码对照迁移任务追踪.md) | 各领域现状、里程碑证据（MAC-77 → MAC-81）、暂缓项 |
| [docs/架构说明.md](docs/架构说明.md) | 分层架构、目录组织、服务边界、线程模型 |
| [docs/ai-control.md](docs/ai-control.md) | 原生 AI 运行时、125 工具注册表、HTTP + 本机 CLI 后端、MCP 服务器、服务商配置 |
| [docs/LAN打印机接入.md](docs/LAN打印机接入.md) | 局域网打印机接入（Moonraker/创想协议、设备发现） |
| [docs/上游基线与功能矩阵.md](docs/上游基线与功能矩阵.md) | 上游钉版、引擎补丁清单、模块对照矩阵 |
| [docs/benchmarks/README.md](docs/benchmarks/README.md) | 历史场景实测与阶段耗时 |

<a id="开源许可与致谢"></a>
## 开源许可与致谢

EmberSlice 以 **GNU Affero General Public License v3.0（AGPL-3.0）** 开源发布——完整许可正文见 [LICENSE](LICENSE)。分发本软件或其修改版二进制安装包时，AGPL-3.0 要求你提供对应源码与许可声明。

### 上游与第三方组件

| 组件 | 许可证 | 用途与来源 |
|---|---|---|
| **OrcaSlicer**（`v2.5.3`，钉版 `40c05129`） | AGPL-3.0 | 切片引擎（`libslic3r`）、工程格式与预设基线（承接自 Bambu Studio / PrusaSlicer / Slic3r）——子模块 `third_party/OrcaSlicer`，经 [`patches/orcaslicer/`](patches/orcaslicer) 打补丁 |
| **Creality Print** | AGPL-3.0 | 局域网设备发现与创想云协议适配参考 |
| **Qt 6** | LGPL-3.0 / GPL-3.0 | 跨平台桌面界面、QML、RHI/Metal 图形抽象层、网络运行时 |
| **OpenCASCADE (OCCT)** | LGPL-2.1（含 OCCT 例外） | STEP CAD 导入与三角化（引擎 A 的 build123d 背后） |
| **build123d**（`0.14`） | Apache-2.0 | 参数化 B-Rep 建模引擎（引擎 A，进程外沙箱） |
| **Three.js** | MIT | 引擎 B 的场景构建（进程外 Node 沙箱） |
| **Manifold3D** | Apache-2.0 | WASM CSG 布尔运算与水密保证（引擎 B） |
| **CGAL** | GPL-3.0 | 3D 网格布尔运算与几何修复 |
| **OpenVDB** | MPL-2.0 | 抽壳与体素几何处理 |
| **meshoptimizer** | MIT | 网格顶点缓存与索引优化（`vendor/meshoptimizer`） |
| **FFmpeg** | LGPL-2.1 / GPL | 摄像头视频流解码 |
