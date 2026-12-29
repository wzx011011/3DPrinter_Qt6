# OWzx 性能对标与公开结论

## 2026-12-27 Windows x64 切片复测

Windows 候选基于 `9d9171a0` 和本地改动，引擎基于 `40c05129`。在同一台 Ryzen 7 5800X 上，使用 MSVC x64 Release、Qt 6.12.0，对比加入引擎补丁 0039 至 0043 前后的 `PerfBench`。两版 SHA-256 分别以 `d0735d1d33b14f8e` 和 `8bbb3f53c18d3ef6` 开头。每版先预热一次，再交替先后顺序，各测五轮。每轮用独立进程依次测试球体、网格和悬垂塔。下表列出切片阶段的中位数和范围，单位为毫秒，导入和预览解析单独计时。

| 样件 | 调整前 | 调整后 | 中位耗时减少 | 其中参数应用中位数 |
|---|---:|---:|---:|---:|
| 398,160 面球体 | 1,150（1,147–1,186） | 1,108（1,087–1,148） | 3.7% | 61 → 17 |
| 230,400 面悬垂塔 | 1,447（1,415–1,471） | 1,399（1,395–1,422） | 3.3% | 10 → 10 |
| 1,984,480 面网格 | 5,086（4,737–5,281） | 4,720（4,688–4,799） | 7.2% | 424 → 73 |

网格的旧版参数应用五轮分别为 463、418、428、424、72 毫秒，新版为 73、75、75、72、73 毫秒。未涂色的卷现在直接读取耗材分配，省去构造三角面选择器和拆分颜色网格的工作。旧版偶尔也能跳过该操作。整轮进程峰值工作集中位数由 885 MiB 变为 910 MiB。各项是组合改动的观测值，不能把总差值归给单项优化。

复测时在同一套运行库和模型目录执行 `PerfBench.exe stages`，设置 `QT_QPA_PLATFORM=offscreen`、`PERF_BENCH_TIERS=400k,tower,grid`、`PERF_BENCH_SLICE=1`、`PERF_BENCH_HULL=0`、`OWZX_PERF_LOG=1`，每轮使用独立的临时目录和 `PERF_BENCH_REPORT`。保留临时 G-code，逐行移除分号后的注释、首尾空白及空行，以 LF 分隔计算 SHA-256。含预热的 36 份文件按模型分组后，每组只有一个指令摘要。该检查只覆盖这些样件的打印指令。跨产品 CLI 复测还需要下文的配置回读与刀路检查。

## macOS 窗口交换与渲染耗时

在可用的图形桌面上执行 `scripts/perf/run_benchmark_dashboard.py --with-render`，需要已构建的 GUI 与 `build/perf_models/bench_sphere_5m.stl`。探针使用独立配置，启动准备页并连续旋转约 10 秒。先等渲染器报告模型几何就绪，再丢弃第一个交换统计周期。每个根窗口用 `QQuickWindow::frameSwapped` 记录相邻交换间隔，以保留的间隔总数除以实际秒数。缺少就绪信号或交换周期不足时不给出 FPS。此前按定时器累计渲染次数得到的数值不可与此项比较。

`[FRAME-STATS]` 由各视口在渲染线程分别记录 CPU 侧渲染耗时。`[SWAP-STATS]` 记录窗口交换间隔。报告展示各周期 p50、p95 的均值及最大单次耗时。窗口交换不代表屏幕实际刷新，CPU 计时也无法给出 GPU 执行时间。

## 2026-12-21 集成内核与上游对照

同一台 Apple M6、16 GiB、macOS 27.0，Apple Clang 21 arm64 Release，TBB 线程上限 12。A 为固定的 OrcaSlicer v2.5.3（`40c05129`），仅在 utils.cpp 映射本机 Boost 1.92 变更的两个枚举名。C 链接 `cf308632` 对应构建的实际切片静态库，含 33 个补丁。两端分别使用匹配头文件编译的相同驱动，单料 PLA，0.4 mm 喷嘴，0.2 mm 层高，2 道墙，15% 填充，悬挑塔和折扇使用普通自动网格支撑。

每个模型先预热一对，再以 AC、CA 交替串行测六对，均启动新进程。下表取各自六次 `Print::process()` 的中位数，减少比例为 1 − C/A。计时排除导入、应用配置、校验和 G-code 导出。另见[逐轮记录和哈希](benchmarks/kernel-20261221.json)，数组首项是预热，导出时间单列。机器指令摘要按顺序移除注释、首尾空白和空行后以换行符连接，无末尾换行。

| 模型 | 原版 ms | 集成版 ms | 耗时减少 | 集成版更快 | 每份输出指令数 |
|---|---:|---:|---:|---:|---:|
| 球体 | 444.702 | 434.397 | 2.32% | 4/6 | 597,764 |
| 网格支撑悬挑塔 | 293.860 | 160.472 | 45.39% | 6/6 | 806,646 |
| 20 对象 | 1964.035 | 1656.842 | 15.64% | 6/6 | 1,536,675 |
| Panda 折扇 | 2808.300 | 2278.029 | 18.88% | 6/6 | 859,635 |

56 次切片与导出均成功。逐次核对几何、配置和输出，G-code 仅排除生成时间及两条未启用的混色配置注释后与原版一致。球体六对中有两对更慢，差距较小。其他场景不能套用本表的降幅。

### 折扇差异修复

补丁 `0024` 原先将轮廓分组后独立裁剪和偏移。分组改变了扫描顺序，也删去了影响交点舍入的远处扫描线。修复版恢复统一扫描，按高度归并局部极小值与活动边。新增的轮廓顺序和交点舍入用例均能复现旧版失败。折扇 448 层中移动不同的层数由 14 降至 0。独立的修复前后对照中，悬挑塔导出耗时三批中位数变化为 +4.60%、+1.71%、−0.80%，仍有波动。

[PR #18103 的支撑专项测试](https://github.com/OrcaSlicer/OrcaSlicer/pull/18103#issuecomment-7890791797)只替换三处逻辑，测量的是本地 CLI 全程用时。两组数据的基线与计时范围不同，不能累加。

## 2026-12-17 历史 CLI 对照

2026-12-17 在 Apple M6、macOS 27.0、16 GiB、Release 构建上，合入补丁 `0028`（`FastSeamBVH` 上游 DFS 平局决胜 + 回退 `KDTreeIndirect::visit_nearby_points` 可见性查询 + `AABBTreeIndirect` 隐式 DFS 键平局决胜）与补丁 `0029`（`bbs_3mf.cpp` 单遍顶点/三角形解析 + 稀疏涂色属性向量 + 3MF/拆分延迟凸包 + `Print::process()` 多对象并行 + `Layer::make_fills` 快速路径），以及 OWzx 侧 `PresetService` 并行 JSON 预解析和 `splitObject` 单对象克隆后，在同一台机器上与官方 OrcaSlicer 2.5.3 执行三轮无预热交替串行对标（原始记录位于 `build/mac77final/dual_cli_summary.json` 与 `build/mac77final/grid20_dual_summary.json`）：

| 模型 | OWzx CLI 耗时（ms） | Orca 2.5.3 CLI 耗时（ms） | 峰值内存（OWzx / Orca） | 刀路校验 | Orca / OWzx |
|---|---:|---:|---|---|---:|
| `bench_sphere_400k.3mf`（40 万面，500 层） | **949.2**（min） | 1924.7（min） | **421 MiB** / 576 MiB | 机器指令及 M73 数值序列分别一致，M73 位置不同 | **2.03×** |
| `bench_overhang_tower.3mf`（23 万面，500 层，含支撑） | **959.5**（min） | 1749.3（min） | **498 MiB** / 572 MiB | **等效**（`executable_sequence_equal=True`） | **1.82×** |
| `bench_grid_20x100k` 3MF（198 万面，20 岛屿，90 层） | **2959.6**（中位数 `[2928.7, 2959.6, 3006.9]`） | 3608.6（中位数 `[3550.7, 3608.6, 3638.2]`） | — | 两端各 694,372 条指令，24 处差异未归类 | — |

补充单端复杂场景对比（同机 OWzx CLI）：
- `bench_grid_20x100k.stl --split --enable_support 1`（20 壳体拆分 + 20 对象并行切片 + 支撑）：端到端从 `4512.2 ms` 降至 **`2482.3 ms`**（**1.82×** 提速）。
- 500 万面精密模型 + 参数化 CAD 组合 3MF（`demo4_5m_precision_plus_parametric.3mf`，75.7 MB，500 层）：总耗时从 `28.43 s`（加载 `18.77 s`）降至 **`17.81 s`**（加载 `10.54 s`，缩短 `10.6 s`）。
- 同机三轮 `PerfBench`（`build/mac77final/perf{1,2,3}.json`）中位数：200 万面加载 **`54 ms`**（`[109, 54, 53]`）、场景展开 **`10 ms`**、拾取一致 **`1`**；40 万面切片 **`497 ms`**（`[503, 494, 497]`）、预览解析 **`33 ms`**、`250` 层。

### 历史基线（2026-12-15，补丁 0028/0029 落地前）

2026-12-15 在 Apple M6、macOS 27.0、16 GiB 上使用 Release 构建复验耗材回抽。OWzx CLI 的 SHA-256 以 `232f06989114` 开头，基点为 `898cd125`，包含 PRESET-06 至 PRESET-09 和 CLI-03、CLI-04 的改动。对端为官方 OrcaSlicer 2.5.3。原始记录保存在 `build/perf_out/postpreset12-DG8Sa4/`。按下文两个入口各执行三轮，无人工预热，交替先后顺序，文件缓存自然保留。

| 报告 | 模型 | OWzx CLI 分轮范围（ms） | Orca CLI 分轮范围（ms） | 刀路校验 | Orca / OWzx |
|---|---|---:|---:|---|---:|
| `public.json` | 400k 球 | 2163.35–3130.51 | 2103.34–2194.84 | 等效 | 0.9723× |
| `public.json` | 悬挑塔 | 1094.09–1150.46 | 1906.02–1926.58 | 路径不同 | — |
| `dashboard/latest.json` | 400k 球 | 2015.97–2070.59 | 1928.37–2091.09 | 等效 | 0.9565× |
| `dashboard/latest.json` | 悬挑塔 | 1094.24–1121.48 | 1870.86–1912.23 | 路径不同 | — |

两端显式统一换料脚本与缩略图规格。上传插件选择 `printer_agent` 记入元数据差异，耗材回抽仍参与生效参数比较。修正前两个模型均有 8 项耗材覆盖缺失，首个差异是回抽 0.8 mm、40 mm/s 和 1 mm、45 mm/s。修正后全部 12 对的生效配置一致，球体 6 对的运动指令均一致，OWzx 的最小耗时仍高于官方。悬挑塔 6 对均在第 40,365 行首次出现空移目的地差异，Z=5.2 mm，OWzx 到达 (81.803, 172.549)，官方到达 (78.926, 170.639)。因此保留耗时，不计算悬挑塔速度比。

### 当前配置的接缝对照

在 `dd937aa2` 下用 `OWZX_SEAM_REFERENCE_CLI` 单独构建固定上游的接缝放置与射线查询实现。生产 CLI 和诊断 CLI 各与官方程序对照两轮，第二轮交换启动顺序。两份 3MF 解包后 10 个文件逐字节相同，全部 8 次运行的生效配置指纹一致。原始结果在 `build/perf_out/seam10-QreLDn/{product,reference}.json`。

- 生产 CLI 两轮均在第 40,365 行出现上述差异，运动指令哈希前缀为 `a4a452194844`，官方为 `1651ca6936b3`。
- 诊断 CLI 两轮的可执行指令序列均与官方相同。该实验同时改变了接缝放置和可见性查询实现，能将此样本的差异定位到补丁 0022 涉及的路径，无法单独归因到某个函数。诊断程序不用于倍率比较。

诊断后检查生产 CLI 与 GUI 的二进制哈希，均与实验前一致。

## 修正命令行默认预设前的测量

2026-12-15 在 Apple M6、macOS 27.0、16 GiB、Release 构建上，用 OWzx 与官方 OrcaSlicer 2.5.3 各执行三轮固定单盘 3MF 切片。两个测量入口分别启动新进程、交替先后顺序，无预热，操作系统文件缓存未控制。OWzx CLI 的 SHA-256 以 `82416053f1e4` 开头，OrcaSlicer 以 `3959b9c9b1c0` 开头。原始报告在 `build/perf_out/acceptance-engine-1215/`。测量从提交前的工作树启动，`public.json` 记录基点 `0fe452e2`，源码随后提交为 `c4c96ff7`，两次使用同一组二进制。

| 报告 | 模型 | OWzx CLI 分轮范围（ms） | Orca CLI 分轮范围（ms） | 刀路校验 | Orca / OWzx |
|---|---|---:|---:|---|---:|
| `public.json` | 400k 球 | 1907.63–1932.21 | 1809.87–1850.27 | 等效 | 0.9488× |
| `public.json` | 悬挑塔 | 770.84–779.24 | 1443.81–1455.54 | 路径不同 | — |
| `dashboard/latest.json` | 400k 球 | 1932.83–1952.44 | 1836.61–1975.52 | 等效 | 0.9502× |
| `dashboard/latest.json` | 悬挑塔 | 777.48–799.94 | 1445.90–1489.26 | 路径不同 | — |

两组球体的 OWzx 最小耗时均高于官方。悬挑塔的生效参数一致，墙缝起点与空移路径不同，故不计算倍率。两份报告的 24 次 CLI 切片均产生可解析的 G-code。独立复核了命令日志、输入、每对 707 项有效参数、输出及各表所用统计量。仪表盘 HTML 内嵌数据与 JSON 一致，原生阶段仅保留汇总。仪表盘原生预览使用的工作负载不同于双端 CLI 切片，不能跨表对比层数。

球体两端均为 500 层、42,082.58 mm 耗材，指令序列只在界面进度更新的位置出现差异。悬挑塔同为 500 层、224,196.87 mm 耗材。6 组配对的首处实际运动差异均在第 42,997 行，发生在打印层 Z=4.8 mm 的支撑界面之后。进入相同内墙方形轮廓时，OWzx 从 `X103.587 Y152.413` 起笔，Orca 从 `X103.587 Y103.587` 起笔。两端均使用 `seam_position=aligned`。对照固定上游的接缝放置与可见性射线查询后，差异消失，详见下方诊断。见 [Orca G-code 入口](../third_party/OrcaSlicer/src/libslic3r/GCode.cpp)和 [SeamPlacer](../third_party/OrcaSlicer/src/libslic3r/GCode/SeamPlacer.cpp)。

### 悬挑塔诊断

对照实验保存在 `build/perf_out/acceptance-1215/`。两组各两轮，每轮交换两端运行顺序，独立复核了 8 个 G-code、命令日志、原始模型及 707 项有效配置。两组 3MF 压缩包的哈希不同，解包后 10 项内容逐字节相同。

| 诊断构建 | 观察 |
|---|---|
| `ref.json`，使用固定上游的 SeamPlacer.cpp | G1 为 621,272 条，官方 620,639 条。内墙起点与进度指令仍有差异。 |
| `ref-tree.json`，同时隔离可见性射线查询树 | 两轮的可执行指令序列包含 M73，均与官方一致。包含注释的归一化全文仍有差异。 |

`OWZX_SEAM_REFERENCE_CLI` 默认关闭。开启后单独构建 `owzx-cli-seam-reference`，从固定的上游 HEAD 读取接缝实现和射线树模板，隔离模板实例，避免链接时复用生产实现。该样本指向补丁 0022 涉及的接缝放置和可见性查询路径。第一组诊断二进制随后被替换，两组之间重编过 CLI 核心，无法单独归因于某个树查询函数。诊断结果不参与产品倍率计算。

### 同机阶段复测

原生阶段对比 `build/perf_out/goal_wave1_{1,2,3}.json` 与 `recovery5_{1,2,3}.json`。下表为各阶段独立取三次最小值，单位为 ms。测量粒度为整数毫秒，0 表示低于记录粒度。2m 仅测加载和编辑相关阶段。分轮数据保留了首轮 2m 加载的 112 ms 与 108 ms，缓存会影响结果。

| 模型 | 加载 | meshData | 排版 | 拾取建树 | 场景展开 | 切片 | 预览解析 |
|---|---|---|---|---|---|---|---|
| 400k | 10 → 9 | 0 → 0 | 104 → 105 | 21 → 20 | 2 → 2 | 485 → 476 | 34 → 33 |
| 2m | 52 → 50 | 2 → 2 | 210 → 210 | 95 → 92 | 9 → 9 | — | — |

## 早期配置差异

旧[仪表盘报告](benchmarks/README.md)和 [JSON](benchmarks/latest.json) 属于提交 `9c0e923e`。新报告保存到 `build/perf_out/`。

在 `9ca540da` 工作树下，用已有 OWzx CLI 和安装的 OrcaSlicer 2.5.3，沿 `scripts/perf/run_benchmark_dashboard.py` 的 `_write_unified_configs` 和双端切片参数做了以下诊断。两组各取一次新导出的 G-code。没有记录二进制哈希或保存完整原始文件，以下仅作复测线索，不能外推到历史二进制。

| 模型 | 层数（两端） | OWzx G1 数量 | Orca G1 数量 | OWzx / Orca 耗材长度（mm） |
|---|---:|---:|---:|---:|
| bench_sphere_400k.stl | 500 | 322919 | 307898 | 38764.12 / 42102.24 |
| bench_overhang_tower.stl | 500 | 615532 | 576955 | 206338.93 / 225543.19 |

两组回写配置中分别观察到 `filament_flow_ratio` 为 0.92 / 1、方形床边长 300 / 256 mm、`support_interface_top_layers` 为 2 / 3。先排查两端的默认预设、覆盖顺序与模型位置，不能将指令数差异直接归因于引擎或某个参数。

## 验证流程

1. **本机回归**。按[构建规则](../.codex/rules/build-rules.md)运行当前平台的 PerfBench。以[同机基线](perf-baseline.md)匹配模型、版本、构建、缓存状态和统计量。保留分轮 JSON。进程内阶段耗时与 CLI 端到端时间分开。
2. **跨产品**。按[性能对标技能](../.agents/skills/benchmarking-performance/SKILL.md)核实两端命令、二进制、输入哈希与最终生效配置。固定模型放置和工作负载，比较新产物的归一化差异、路径、层数、支撑及耗材。先处理或解释影响工作量的差异，再交替串行复测。只对通过检查的场景计算倍率。
3. **公开结果**。列样本、失败和跳过项、冷暖状态、噪声、内存采样方法、计时边界与原始记录位置。说明每个指标方向和基准分母。图表和摘要与 JSON 一一对应，保留较慢的场景。未经复核不覆盖已发布的历史资料。

## 复测命令

先按[构建规则](../.codex/rules/build-rules.md)完成平台构建并准备 `build/perf_models/`。结束后台构建、测试及 GPU 负载后，在同一台机器依次运行以下两个入口。示例为 macOS，OrcaSlicer 路径指向应用内实际处理 CLI 参数的可执行文件。

```sh
python3 scripts/perf/run_public_benchmark.py \
  --owzx-perfbench build/PerfBench \
  --owzx-cli build/owzx-cli \
  --orca-cli /Applications/OrcaSlicer.app/Contents/MacOS/OrcaSlicer \
  --models build/perf_models --runs 3 \
  --out-json build/perf_out/bench-01-02-rerun/public.json \
  --out-md build/perf_out/bench-01-02-rerun/public.md

python3 scripts/perf/run_benchmark_dashboard.py \
  --perfbench build/PerfBench --owzx-cli build/owzx-cli \
  --orca-bin /Applications/OrcaSlicer.app/Contents/MacOS/OrcaSlicer \
  --tiers 400k,tower --cli-repeats 3 \
  --out-dir build/perf_out/bench-01-02-rerun/dashboard
```

两端读取同一份固定摆放和床板的单盘 3MF。计时前，工具将 STL 最低点置于 Z=0，保存原 STL、3MF 的哈希及实例变换，再分别生成 OWzx 配置与 Orca 机器、工艺、耗材配置。各轮先后顺序轮换。计时覆盖新进程启动、载入 3MF、切片及 G-code 导出至进程退出。操作系统文件缓存自然保留，准备和哈希读取可能预热文件。线程数使用二进制默认设置。悬挑塔明确启用支撑。

每次运行保存二进制哈希、配置文件、输出及完整命令日志。JSON 的 `unified_cli.models.<模型>.rounds` 记录每轮状态、时间、输出路径、刀路摘要与配置差异。各端 `total_ms` 是成功轮的最小值，`range_ms` 是这些轮次的最小和最大值。Markdown 和 HTML 从同一 JSON 字段取值。只有每轮都有新鲜且可解析的 G-code、参数回写与 G-code 语义均等价时，才显示 Orca 最小耗时 ÷ OWzx 最小耗时。机器指令及 `M73` 进度值分别验证顺序，原始及归一化哈希保留完整序列差异。可用 [G-code 对比工具](../tools/gcode_compare.py) 对保存的成对文件进一步检查归一化差异。

OWzx 原生阶段的排版时长来自 `arrange_total_ms`。原生报告的驻留内存取已记录的 `mem_after_*` 阶段样本最大值。CLI 在支持的 macOS 主机用 `/usr/bin/time -l` 记录内核峰值 RSS，两者都用 MiB。模型查看分别记录 OWzx `--load` 和 Orca `--info`，报告各自的过程观察值。OWzx GUI 启动探测将诊断日志写入每轮独立的目录。

受控子进程回归测试可用 `PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s tests/perf -v` 重跑。BENCH-01 与 BENCH-02 的测量边界和结果见本文，未决项见[任务追踪](源码对照迁移任务追踪.md)。

## 历史同机参考

以下为旧版 Apple M6、macOS 27.0、Qt 6.12 Release 的 OWzx 阶段观测，来源为历史测试及同机基线。未重跑时不得据此宣称当前版本已通过。表中排版使用原生报告字段。

### Stage timings (ms, lower is better)

| Stage / metric | 400k sphere | 2m sphere | Notes |
|---|---:|---:|---|
| Model load (`load_ms`) | **21** | **106** | 2026-12-14 re-anchor; wall-clock, naturally variable |
| Async plate arrange (`arrange_total_ms`) | **104** | **210** | dispatch on GUI thread ~0 ms; worker total shown |
| Slice (`slice_ms`) | **481–490** | not sliced in anchor tier | libslic3r full slice |
| G-code preview parse (`preview_parse_ms`) | **32** | — | pure CPU parse, stable anchor |
| MeshData serialization (`meshdata_ms`) | 0 | 2 | stable anchor; bytes 7.17 MB / 35.94 MB |
| Scene expand (`scene_expand_ms`) | 2 | 9–12 | verts 199,082 / 998,286 |
| BVH pick build (`pick_build_ms`) | 21 | 94–96 | nodes 136,503 / 679,913 |
| BVH ray pick p50 (`pick_ray_p50_ms`) | ~0.0053 | ~0.0084 | 32/32 hits, parity ok |

### Launch and sampled memory

| Metric | Value | Methodology |
|---|---:|---|
| Cold start to ready (`cold_start_ms`) | **~591** | fresh isolated HOME; process spawn → first-frame proxy line in `startup_diagnostics.log` |
| Warm start (`cold_start_ms`) | **583–607** (avg ~596) | 5 serial runs, same HOME; ±4% spread |
| RSS at +2.5 s | **~392–395 MiB** | `ps` RSS sample |
