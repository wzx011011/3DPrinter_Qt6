# 效率自测基线（PerfBench stage benchmark）

Established 2026-09-13 on branch `review/v5.16-gap-closure`, commit context of
the HOTKEY/CANVAS-FOCUS + PERF-STAGE-BENCH round. Machine: local Windows 11
dev box, Release build, Ninja/MSVC.

## 运行方式

本文件保留各时间点的同机样本。Windows 和 macOS 使用各自的[平台入口](../.codex/rules/build-rules.md)，按相同机器和构建条件比较。跨产品结论另见[对标说明](performance-comparison.md)。

### Windows 阶段自测

```powershell
powershell -ExecutionPolicy Bypass -File scripts/perf/run_stage_bench.ps1
```

The harness generates the benchmark STLs on first run
(`scripts/perf/gen_benchmark_models.py`, binary STL UV-spheres; default tiers
400k + 2m triangles, optional 5m and a 20x100k grid-shell scene via
`PERF_BENCH_TIERS` / `GRID_SHELLS`), builds `PerfBench` through the canonical
verify script target list, resolves the Qt bin dir from CMakeCache, runs
`build/PerfBench.exe` with `OWZX_PERF_LOG=1`, and prints
`build/perf_out/stage_report.json` as a table.

## 基线数值（stage_report.json，2026-09-13；**已被 §「Qt 6.12 底座锚点重定」取代为现行判定锚**，本节保留为历史叙述）

### 400k 三角形球体

| Stage | 指标 | 基线 |
|---|---|---|
| load (STL import + ProjectService) | load_ms | 1306 |
| meshData 序列化 | meshdata_ms / bytes | 22 / 14.3 MB |
| scene expand（PrepareSceneData 顶点展开） | scene_expand_ms / verts | 28 / 1,194,480 |
| picking BVH 构建（一次性，懒建） | pick_build_ms / nodes | 406 / 133,597 |
| BVH pick 32-ray sweep | p50 / p95 / hits / parity | **0.0077** / 0.0111 / 32/32 / ok |
| slice（libslic3r 全切片） | slice_ms | 1692 |
| preview parse（GUI 线程 gcode 重解析） | preview_parse_ms | **850**（2026-09-13 修复后；修复前 72147） |
| 峰值内存 | after expand / after preview | 100 / 383 MiB |

### 2m 三角形球体

| Stage | 指标 | 基线 |
|---|---|---|
| load | load_ms | 6924 |
| meshData 序列化 | meshdata_ms / bytes | 121 / 71.9 MB |
| scene expand | scene_expand_ms / verts | 174 / 5,989,704 |
| picking BVH 构建（一次性，懒建） | pick_build_ms / nodes | 2316 / 692,919 |
| BVH pick 32-ray sweep | p50 / p95 / hits / parity | **0.0098** / 0.0139 / 32/32 / ok |
| 峰值内存 | after expand | 495 MiB（BVH 另占 ~50 MiB，首次 pick 后） |

注：`pick_sweep_ms` 自 BVH 轮起包含 32 条 brute-force 对照射线
（ObjectPicking::pick 逐条 parity 校验），不再等于纯加速后的扫描耗时，
故回归判定只看 `pick_ray_p50/p95_ms` 与 `pick_hits`/`pick_parity`。

## 已知热点与结论

- **preview parse 已修复**（2026-09-13，72s → 0.85s，~85x）。根因：
  `parseAxis`/`parseSValue`/`parseFValue` 每次调用都重新构造并编译
  QRegularExpression，每个 G1 move 固定 5 次调用，37.6 万 move 的基准
  gcode 产生 ~190 万次模式编译（~38µs/次 ≈ 72s）。修复为手写扫描 +
  常量模式缓存 + role 标签/映射哈希一次性构建，语义保持不变
  （PreviewParserTests 门禁覆盖）。
- **大模型拾取已加速**（2026-09-13，2m pick p50 33.55ms → 0.0098ms，
  ~3400x）。`PrepareSceneData::pickingRaycaster()` 懒建 binned-SAH BVH
  （PickingRaycaster，上游逐 volume `GUI::MeshRaycaster` AABB 树的对位实现，
  MeshUtils.hpp:159），RhiViewport/SoftwareViewport 全部 4 个生产 pick
  调用点已切换；`ObjectPicking::pick` 保留为 brute-force 参照，测试与
  PerfBench 逐射线断言最近命中完全一致。BVH 构建是每次 mesh 修订后
  首次 pick 的一次性成本（与上游懒建 raycaster 成本结构一致），
  摊销：2m 模型构建 2.3s ≈ 70 次 33ms 的 brute-force pick，悬停
  每次鼠标移动都会 pick，交互开始后即纯收益。
- 场景展开与 meshData 序列化随三角形数线性扩展，量级正常。

## 噪声特性（2026-09-13 三轮复测结论）

同一二进制连续三轮复测（基线轮 + 门禁后两轮）：

- **稳定锚点**（轮间波动 <5%，作为回归判定依据）：`meshdata_ms`、
  `scene_expand_ms`、`pick_ray_p50/p95_ms`、`pick_build_ms`、
  `pick_hits`、`pick_parity`、`scene_vertex_count`、
  `meshdata_bytes`。三轮 pick p50 = 6.58 / 6.53 / 6.65（brute-force 轮）；
  BVH 轮起 pick p50 进入 ~0.01ms 量级，构建耗时为确定性 CPU 工作，
  同样按稳定锚点对待。
- **易变墙钟指标**（随系统负载波动 1.5–2.5 倍，不作单次回归判定）：
  `load_ms`（1306→2568→3508）、`slice_ms`（1692→1872→3567）。
  受磁盘缓存/杀软扫描/后台进程影响明显，复测时应等待系统安静，
  必要时多次取最小值。`preview_parse_ms` 修复前在 72s 量级时同样
  易变（72/79/80s）；修复后（0.85s）为纯 CPU 解析，按稳定锚点对待。
- 内存指标轮间一致。

## 回归规则（常备）

[项目构建与自测](../AGENTS.md#构建和自测)：任何影响加载、网格序列化、场景展开、
拾取、切片、preview 解析或渲染提交的改动，合并前必须重跑本基准；**稳定锚点指标**
相对本文件基线回退超过 ~10% 视为回归，需定位或显式记录原因；易变墙钟
指标只有在与稳定锚点同向恶化且复测复现时才判回归。

## 切片回归门禁（自动门禁，2026-10-10 起）

切片效率与正确性已升级为**自动门禁**（`scripts/perf/run_slice_gate.ps1`，
内嵌于 canonical verify 末尾，触碰切片链路面时自动触发，规则详见
`.codex/rules/build-rules.md`）：

- **正确性**：`owzx-cli` 钉死配置（layer 0.2 / auto 线宽）切
  `bench_sphere_400k.stl` + `Block20XY.stl`，gcode 经
  `tools/gcode_compare.py --summarize` 归一化（去时间戳/缩略图/路径），
  与 `tests/data/slice_gate_baseline.json` 黄金基线逐字段硬比对。
- **效率**：本文件的 `slice_ms` / `preview_parse_ms` 行对应的机器可读
  真值迁移至 `tests/data/slice_gate_baseline.json` 的 `timing` 节
  （min-of-N + 阈值 25% / 10% + 超阈自动复测一轮）；本文件表格保留为
  历史叙述与全阶段基线，两处不一致时以门禁基线 JSON 为准。
- **步骤画像**（P4，2026-10-13 起，门禁第三层）：4 个代表模型各跑一次
  PerfBench 画像轮，逐步骤墙钟真值存于基线 JSON `step_profiles` 节
  （`steps_ms` / `steps_counts`，键=§6d 步骤键），单步骤退化 >+30% 且
  基线 ≥20ms 才记失败，超阈自动复测一轮、两轮都超才 exit 2；步骤键
  （`model_prep…gcode_export` + `unknown_*` 兜底）是引擎 `set_status`
  文本的归一化映射——引擎换版本改文案会让键集变化即门禁红，属设计内
  的重建金触发器。逐步骤毫秒来源：`SliceService` worker 内
  `SliceStepTiming{key,text,percent,firstAtMs,count}` 时间线（首现时间戳
  + 同键计数去重），PerfBench 以相邻首现差算各步耗时，尾部 `done`
  哨兵只作 gcode_export 时长锚、不入表。一致性口径：各步之和 ≈
  `slice_ms`（差值=worker 调度与完成投递开销，本机实测 1–33ms）。
- **G4 enforce 重跑记录（2026-10-14，Qt 6.12 底座，HEAD 002dd3d）**：
  三层全绿 exit 0，**未重建任何金样**。正确性层两模型逐字段 PASS
  （normalized_sha256 / line_count / layer_changes / total_e / command
  counts 全等，gcode size delta 0%）。效率层首跑（默认 repeats=3）
  preview_parse_ms min 1127 对基线 1012 +11.4% 双轮超阈 exit 2——解析
  路径自建金（6cd0cba）以来零代码改动且 slice_ms 钉在基线（2069 vs
  2050），判 min-of-3 边界噪声；以门禁自带 `OWZX_SLICE_GATE_REPEATS=5`
  复跑，slice 2221 (+8.3%)、preview 1081 (+6.8%) 均入噪声内，噪声假设
  证实。步骤画像层第 1 轮 1 项超阈、第 2 轮全入阈（两轮规则）PASS，
  13 键集不变。启示：repeats=3 的 min 在 1s 级纯 CPU 指标上贴近 10% 阈
  时会抖出假阳性，复核先用加大 repeats 再谈重建。

### 逐步骤基线数值（Qt 6.12 重建，2026-10-13T14:32Z 建金 commit 6cd0cba；下表即门禁基线 JSON `step_profiles` 节的展开）

2026-10-13 随 Qt 6.10→6.12 底座切换按 §6e G4 处方 `-UpdateBaseline` 重建
（提交 23c6ada，效率层 slice_ms_min 1670→2050 (+22.8%)、preview_parse_ms_min
791→1012 (+27.9%)）。下表括号内为 6.10 时代建金值（2026-10-13 上午，
5d12d97）作前后对照：全步骤 +20-30% 系统性抬升，13 个步骤键集不变（引擎
`set_status` 文本未动，`z_contouring` 四画像仍未触发）= Qt 侧系统性漂移
而非单点热点，亦非切片输出变化（归因证据链见 开发计划 §7 G4 条目）。

| 步骤键 | sphere_400k | overhang_tower | grid_20x100k | block_20xy |
|---|---:|---:|---:|---:|
| model_prep | 0 (0) | 0 (0) | 0 (0) | 0 (0) |
| config_prep | 2 (1) | 1 (1) | 1 (1) | 1 (1) |
| param_apply | 79 (57) | 39 (34) | 456 (352) | 2 (2) |
| validate | 20 (18) | 2 (2) | 7 (6) | 2 (2) |
| mesh_slicing | 181 (149) | 69 (67) | 1030 (753) | 2 (1) |
| perimeters | 314 (274) | 14 (12) | 1529 (1274) | 3 (3) |
| infill_regions | 155 (130) | 9 (9) | 1487 (1068) | 1 (2) |
| infill_toolpath | 275 (228) | 42 (35) | 1289 (971) | 2 (1) |
| z_contouring | — | — | — | — |
| support | 20 (18) | **686** (**739**) | 284 (205) | 0 (0) |
| overhang_lift | 6 (5) | 5 (5) | 50 (32) | 1 (1) |
| skirt_brim | 15 (11) | 26 (31) | 305 (229) | 0 (0) |
| path_optimization | 13 (12) | 120 (112) | 28 (27) | 2 (2) |
| gcode_export | 1012 (773) | 4325 (3864) | 4088 (2888) | 80 (73) |
| **合计（≈slice_ms）** | **2092 / 2101**（1676/1684） | **5338 / 5344**（4911/4917） | **10554 / 10589**（7806/7839） | **96 / 98**（88/89） |

（`z_contouring` 在四个基准画像中未触发，引擎静默步骤连同
`posEstimateCurledExtrusions`/wipe-tower 时长一并并入相邻步骤间隙。）
（单位 ms；`合计/slice_ms` 为逐步骤之和与同轮 slice_ms 对照。）

画像形态结论（两轮建金同形态）：sphere 以 export/墙线/填充为主（与规格预期
一致）；tower 的 support 是第一非 export 步骤（6.12 建金 686ms / 6.10 建金
739ms，≈球体的 34-40 倍）
——本引擎上 `gcode_export` 对所有模型都是第一大步（47–80%），因为支撑
计算产出的支撑挤出物其 G-code 生成成本约为支撑计算本身的 4 倍，字面
"support 占大头"在引擎现状下不可达，已按可达成口径建金并在此记录。
tower 生成器为 perf/waves 移植版（`overhang_tower(levels=200, side=100,
shrink=0.5, layer_h=0.5, sub=16)`，230,400 三角/100mm 高/50 次外扩桥），
tier 在 PerfBench 内开 `enable_support`（引擎默认关，PrintConfig.cpp）。

## Qt 6.12 底座锚点重定（G4，2026-10-14 记录；现行回归判定锚）

Qt 6.10.2 → 6.12.0 底座切换（M2.5）后的 stage bench 锚点重定。**对照源为
两次官方安静时段整轮跑**（同机同 tiers）：6.10 侧 = 2026-10-11 21:41
（`build/m0_bench_v5.log`，Qt bin E:\Qt6.10，M0 轮）；6.12 侧 = 2026-10-13
12:26（`build/perf_out/stage_report.json`，切换后首轮）。本节表格取代
§「基线数值（2026-09-13）」成为现行判定锚；切片/preview 两项仍以
`tests/data/slice_gate_baseline.json` 为准（见门禁节）。

### 400k 三角形球体（6.10 → 6.12）

| Stage | 指标 | 6.10（10-11） | 6.12 新锚（10-13） | Δ |
|---|---|---:|---:|---|
| load（易变墙钟） | load_ms | 1261 | 1411 | +12%（易变，不判定） |
| meshData 序列化（稳定锚） | meshdata_ms / bytes | 10 / 14,333,796 | 10 / 14,333,796 | 0% |
| scene expand（稳定锚） | scene_expand_ms / verts | 16 / 1,194,480 | 18 / 1,194,480 | +2ms（量级噪声） |
| picking BVH 构建（稳定锚） | pick_build_ms / nodes | 389 / 133,539 | 409 / 133,539 | +5.1% |
| BVH pick 32-ray sweep（稳定锚） | p50 / p95 / hits / parity | 0.0050 / 0.0071 / 32/32 / ok | 0.0053 / 0.0071 / 32/32 / ok | +6% / 0% |
| slice（门禁 JSON 管） | slice_ms | 1539 | 1764 | 易变；基线 2050（+25% 阈）内 |
| preview parse（门禁 JSON 管） | preview_parse_ms | 835 | 816 | −2.3% |
| 峰值内存 | after expand / preview / slice | 100.6 / 465.4 / 346.8 | 100.6 / 449.5 / 329.8 | 持平/改善 |

### 2m 三角形球体（6.10 → 6.12）

| Stage | 指标 | 6.10（10-11） | 6.12 新锚（10-13） | Δ |
|---|---|---:|---:|---|
| load（易变墙钟） | load_ms | 7893 | 8106 | +2.7%（易变，不判定） |
| meshData 序列化（稳定锚） | meshdata_ms / bytes | **55** / 71,876,484 | **72** / 71,876,484 | **+30.9%（超噪，见下）** |
| scene expand（稳定锚） | scene_expand_ms / verts | 88 / 5,989,704 | 88 / 5,989,704 | 0% |
| picking BVH 构建（稳定锚） | pick_build_ms / nodes | 2189 / 692,363 | 2242 / 692,363 | +2.4% |
| BVH pick 32-ray sweep（稳定锚） | p50 / p95 / hits / parity | 0.0076 / 0.0095 / 32/32 / ok | 0.0084 / 0.0106 / 32/32 / ok | +10.5% / +11.6%（µs 级绝对量） |
| 峰值内存 | after expand | 498.6 | 485.6 | −2.6% |

### 重定结论

- **唯一超噪稳定锚 = 2m 档 meshdata_ms 55→72（+30.9%）**。该阶段是
  QByteArray TLV 直写打包热循环（`ProjectServiceMock::meshData()`，
  src/core/services/ProjectServiceMock.cpp:12596；PerfBench.cpp:113 计时），
  与 G4 预期的"导入/解析路径 Qt 容器/字符串实现漂移"吻合；bytes 完全
  一致（71,876,484）= 输出不变、纯耗时漂移。400k 档同代码 10→10 持平
  （14MB 数据上 1ms 粒度不可分辨），pick/expand/build 全体持平在噪声内
  ——漂移限于该打包路径自身，非全局性。按 G4 处方**重建为 72 并在此
  记录前后数值**；挂账观察项：若后续 point release 收敛可回看。
- 2m pick p50/p95 +10.5%/+11.6% 恰在噪声线上的 µs 级绝对量
  （+0.0008/+0.0011ms），按锚点重建值记录、不单独立项。
- 内存峰值全部持平或改善（400k after-preview 465.4→449.5 MiB、
  after-slice 346.8→329.8 MiB；2m after-expand 498.6→485.6 MiB）。
- **测量条件声明**：2026-10-14 的三轮复核直跑（busy box，ToDesk/ZCode
  常驻 ~26% 负载，`build/perf_out/stage_report_g4_qt612_r1..3.json`）
  全指标系统性高于 10-13 官方跑 10–30%（含 6.10→6.12 间曾持平的
  2m expand/pick_build）——证实忙机直跑不可作锚点对照源，锚点 Δ 只从
  两次安静官方跑计算；busy 轮仅用于同版数量级旁证。

### macOS 同机锚点（2026-12-08 建立，Apple M6 / macOS 27.0 / Qt 6.12 Release）

采样锚（非硬门槛；`slice_ms`/`preview_parse_ms` 硬判定仍以
`tests/data/slice_gate_baseline.json` 为准）：两次串行整轮
（`build/perf_out/arrange_stage_report_1/2.json`）。桌面排版为
`EditorViewModel` 异步路径真实测量（6 对象：加载模型 + 5 原语
强制同点重叠，请求→计算→写回→空闲，5 次热迭代中位，首轮单列）：
dispatch 中位含 GUI 线程上的 job 多边形快照（与模型三角数成正比）。

| Stage | 400k | 2m |
|---|---:|---:|
| load_ms（易变） | 21 | 108–111 |
| meshdata_ms / bytes | 0 / 7,166,948 | 2 / 35,938,292 |
| scene_expand_ms / verts | 2 / 199,082 | 9–12 / 998,286 |
| pick_build_ms / nodes | 21 / 136,503 | 94–96 / 679,913 |
| slice_ms（门禁 JSON 管，采样） | 484–487 | —（档位不切片） |
| preview_parse_ms（门禁 JSON 管，采样） | 32 | — |
| arrange_async（dispatch/total） | ~0 / 1217 | ~0 / 3595 |
| arrange 首轮 total | 3292–3297 | 9911–9918 |
| edit_move/add/delete 中位 | 4 / 111 / 1 | 21–24 / 115 / 8–10 |
| cancel→cancelled/idle | 52–54 / 52–54 | — |
| 内存采样（load 后） MiB | ~88 | ~652–664 |

hull 模式 `first_arrange_ms`（引擎同步 arrange_objects_all）口径不变，
与桌面异步路径不是同一指标，不互认。复跑：
`PERF_BENCH_MODELS_DIR=$PWD/build/perf_models ./build/PerfBench`
（阶段键 `arrange_*`/`edit_*`/`cancel_*`）。

**2026-12-08 排版主线程停顿修复注记（两步）**：上表 arrange dispatch 原为
GUI 线程同步段（400k ~1530ms / 2m ~4760ms，主导项是整项目快照
`capturePlateListSnapshot(deepObjects=true)` 的逐对象 3MF 写出，
400k 实测 ~1516ms）。第一步（`b5dbf374`）把多边形提取与前后快照
序列化移至后台临时模型，dispatch 降至 ~0ms 但 total 升至
400k ~4330ms / 2m ~13370ms。第二步（本次）根治吞吐回退：撤销改用
轻量 `ArrangeUndoCommand`（仅记录实际改变的实例矩阵与盘元数据，
不做整工程双份 3MF 归档），worker 不再序列化快照，总时长回落至
400k ~1164ms / 2m ~3498ms——优于修复前总时长且主线程分发 ~0ms。
几何输入与摆放语义未变（同引擎 nesting；几何一致性由既有排版
行为测试锁定）。注：本轮 load_ms 受系统负载（load avg ~4）抬升，
arrange 总时长为计算界、apears 不受影响。
**2026-12-08 多盘撤销复审注记（第三步）**：复审在 `ba573a34` 发现
多盘轻量恢复缺陷（盘表先删至目标数却逐个新建盘、首盘成员/配置未清）
与陈旧签名漏判（截整毫米偏移 + 仅 Z 旋转：亚毫米移动/缩放/同量网格
替换可通过）。已修复：`restoreArrangePlateMetas` 按索引精确重建且
跳过与目标完全一致的盘（未动盘身份与切片效度保留）；签名升级为
稳定身份 + 精确实例矩阵 + 可打印标志 + 盘归属 + 逐卷几何句柄与
精确卷矩阵（仅含本次运行相关实例，无关编辑不误判陈旧）；填充床
统一走同一轻量撤销（计数增减 + 全实例矩阵，pin 语义下他物实例为
固定障碍不移动，已由行为用例锁定）；排版撤销/重做按实际受影响盘
精确失效切片缓存（命令层；`EditorViewModel::undo` 仍按 v5.16 上游
对齐政策全盘失效）。同机同输入复测（PerfBench `arrange_async`，
进程内首次=first、重复=min-of-N 口径不变）：dispatch ~0ms（两档），
first/total 400k 1211/1214ms、2m 3595/3549ms——与第二步基线
（1164/3498ms）同噪声带，无行数门禁退化；内存未测（`mem_after_load`
仅载入点，本阶段无 RSS 采样）。
**2026-12-08 完成生命周期复审注记（第四步）**：`onArrangeFinished`
原先在置忙状态信号（同步发出）之后才读取共享 watcher 结果——
直接连接的忙状态监听器可在此重派一轮并替换 future，旧回调遂
消费新结果。已按 pin `ArrangeJob::finalize` 顺序原子化：先捕获
本班次结果、静默消耗班次槽、应用+落栈，最后单点发布 busy=false
（取消/陈旧分支同路）。身份侧：签名新增全对象稳定 ID 序（任意
删除/重排含无盘成员的 dock 对象即陈旧），应用解析改稳定 ID
（对应 pin 捕获实例指针语义），填充模板与撤销条目同样按 ID
重解析；同变换替代实例不视为陈旧（布局结果不可区分）。复测
400k first/total 1214/1166ms、2m 3538/3544ms，dispatch 仍 ~0ms。

**2026-12-14 load_ms 排版回归根治（qhull 回锚）**：2026-12-08 排版重构
（`b5dbf374..cbe04303`）引入的 worker 临时模型以原型体积深拷贝网格
（`add_volume(TriangleMesh&&)`），该 `ModelVolume` 构造器按 upstream
语义逐体积同步 `calculate_convex_hull()`（整网格 qhull），单模型导入的
load 完成自动排版因此回退：400k load_ms 488ms、2m 2855ms（锚点
21 / 108–111），arrange_async 同步受害（400k 689ms / 2m 2980ms）。
根治（同日）：补丁 0025 扩展 `get_convex_hull_shared_ptr_if_ready`
（不触发惰性 qhull 的句柄）与 `ModelObject::add_volume(共享mesh,
共享hull, type)`（零拷贝零 qhull，缺 hull 转 defer）；
`buildTempArrangeModel` 改共享捕获网格/现成 hull；单对象导入走
sources 直算居中快路径（temp 模型不再物化）。复测：**400k load
21ms / 2m load 106ms（回锚），arrange_async 400k 104ms / 2m 210ms
（较 2026-12-08 注记的 1214/3538ms 再降一个量级——多对象嵌套路径
也不再逐体积 qhull）**；slice_ms 481ms（不回退）。几何摆放语义未变
（同引擎 nesting/居中判定），由新增行为用例
`singleObjectLoadCentersOnBedAndPreservesDeferredHulls` /
`arrangeTempModelSharesMeshesAndHulls` / `multiObjectArrangeKeepsLiveHullState`
锁定（PartPlateTests，92/92）。

## 启动耗时与内存峰值参考点（G4，2026-10-14 建立）

- **6.10 侧基线缺失声明**：§6e G4 原文要求"升级前先留一份 6.10 基线"，
  实际未执行（G4 于切换后的集中切换段内运行）；`.deps/` 下 6.10 目录已
  移除（E:\Qt6.10 磁盘删除留 G5 后人工清理，见 docs/qt612-upgrade-notes.md）、
  唯一构建目录已重配 6.12、追加式
  `build/startup_diagnostics.log` 最早条目为 2026-10-14 00:21——6.10 侧
  启动耗时/内存峰值**无任何可回溯数据**，前后对照不可补测。本节因此
  建立的是 **6.12 首个参考点**，供下一次底座升级做前后对照。
- **方法**（可复现）：`build/OWzxSlicer.exe --open-page home
  --skip-first-run` 真实桌面启动；外部计时 = 进程创建 →
  `startup_diagnostics.log` 出现 "Startup open-page handled" 行（该行经
  `QQuickWindow::frameSwapped` 一次性门 + QueuedConnection 落盘，
  main_qml.cpp FIXTURE-02 = 首帧已上屏代理点，只匹配本轮新增字节防旧
  行误配）；峰值内存 = 到点后 2.5s 读 `PeakWorkingSet64` /
  `PeakVirtualMemorySize64` 后杀进程。1 预热 + 5 测量。
- **6.12.0 参考值**（2026-10-14 凌晨，busy box ~26% 负载，6 轮全成）：
  启动到首帧 min/avg/max = **5004 / 5036 / 5065 ms**（极差 1.2%，极稳；
  构成 ≈0.4s 进程+DLL+RHI 前段 + ≈4.5s `engine->load(main.qml)` QML 树
  编译创建 + ≈65ms 首帧投递，in-app 里程碑见 startup_diagnostics.log）；
  峰值工作集 min/avg/max = **558.9 / 559.9 / 561.0 MiB**；峰值虚拟内存
  ≈5742 MiB。探针脚本为一次性工具未入库（build/g4_startup_probe.ps1，
  本次运行产物 build/perf_out/g4_startup_612.json）。

## macOS 启动耗时基线（2026-12-08 建立，§4.3 收尾）

- **口径**（与上文 G4 同口径，本机可复现）：_release_ 二进制
  `build/OWzxSlicer.app/Contents/MacOS/OWzxSlicer --open-page home
  --skip-first-run` 真实桌面启动（默认 Cocoa 平台，QRhi Metal，
  非 offscreen）；外部计时 = 进程创建 → `startup_diagnostics.log`
  出现本轮新增 "Startup open-page handled" 行（frameSwapped 门 +
  QueuedConnection 落盘 = 首帧已上屏代理点，只匹配本轮新增字节）；
  2026-12-08 隔离 HOME（临时目录，真实 `~/Library/Preferences/com.owzx.*`
  mtime 前后不变已核对）；每轮开始后 2.5s 采样 `ps` RSS（macOS 无
  PeakWorkingSet 口径，为采样值非峰值），随后杀进程。无模型、
  home 页。机器：Apple M6（12 核），macOS 27.0 (26A425)，Qt 6.12.0，
  Release 构建（`build/`，HEAD `b4216dd0`）。
- **样本**（1 冷 + 5 热，同 HOME 串行；外部耗时 = 脚本总量减 2.5s
  等待，含 50ms 轮询粒度）：冷启动（全新 HOME）≈591ms；热启动
  583 / 588 / 598 / 607 / 605ms（avg ≈596ms，极差 4%）。in-app
  里程碑（日志时间戳）：QRhi 选型 → handled 316–330ms，其中
  `engine->load(main.qml)` 171–176ms、load 返回 → handled 42–68ms；
  QRhi 行之前（进程创建→日志首行）约 250–280ms。采样 RSS@+2.5s：
  冷 401,536 KiB，热 402,704–404,816 KiB（≈392–395 MiB）。
- **可重跑命令**（zsh，逐轮串行；偏移量防旧行误配与 G4 同法）：

  ```zsh
  BIN=build/OWzxSlicer.app/Contents/MacOS/OWzxSlicer
  LOG=build/OWzxSlicer.app/Contents/MacOS/startup_diagnostics.log
  OFF=$(stat -f %z "$LOG"); START=$(date +%s.%N)
  HOME=/tmp/owzx_startup_home "$BIN" --open-page home --skip-first-run &
  PID=$!
  # 轮询 tail -c +$((OFF+1)) "$LOG" 出现 "Startup open-page handled"，
  # 记录 FOUND 时刻后 sleep 2.5 采样 ps -o rss= -p $PID，再 kill $PID
  ```

- **局限**：真实 Cocoa/Metal 路径的窗口会短暂激活（测后即杀），
  非 offscreen 数字；与 Windows G4 参考值（≈5036ms，Qt 6.12 首跑
  参考点）不同机不可直接比；冷/热差异在本机同样本下不显著
  （591 vs 596ms 均值），均值噪声约 ±2%。

## macOS 编辑提交与取消时延基线（2026-12-08 建立，§4.3 收尾）

- **编辑提交**（PerfBench `edit_commit` 阶段，VM 信号入口、同步提交至
  模型/撤销栈，信号在调用内同步发出；不含渲染发布）：
  400k 档 move 中位 4ms、add 原语中位 111ms、delete 中位 1ms；
  2m 档 move 21ms、add 114–115ms、delete 8ms（两轮运行一致；
  每档 5 次迭代取中位，move 含 undo 复位不计时）。
  add 的 ~110ms 与模型规模无关（原语创建+场景登记固定成本）。
- **切片取消**（PerfBench `slice_cancel` 阶段，400k 档，两次尝试
  取第二次）：`cancelSlice()` 调用 → sliceState==Cancelled 中位
  52–54ms → slicing()==false（ worker 完成、可重入）同为 52–54ms
  （Cancelled 状态与空闲在同一交付点翻转）；取消后立即再次
  startSlice 并成功进入 Slicing 再取消，证可重入。信号入队不计时。
- **复跑**：`PERF_BENCH_MODELS_DIR=$PWD/build/perf_models
  PERF_BENCH_REPORT=build/perf_out/editcancel_stage_report.json
  ./build/PerfBench`（offscreen 测试进程；编辑提交为 CPU 同步路径，
  无渲染 शामिल；取消时延为 worker 轮询粒度内的交付延迟）。
  机器与构建口径同启动基线节（Apple M6 / macOS 27.0 / Qt 6.12 /
  Release）。

## macOS 预览首帧基线（2026-12-08 建立，2026-12-08 同日口径复核修正）

- **口径**（与上文 G4 同口径，本机可复现）：_release_ 二进制
  `build/OWzxSlicer.app/Contents/MacOS/OWzxSlicer --open-page preview
  --skip-first-run <gcode>` 真实桌面启动（默认 Cocoa 平台，QRhi Metal，
  非 offscreen）；固定输入为 owzx-cli 钉死配置切片的
  `bench_sphere_400k.stl` G-code（4,565,091 bytes，本次 sha256
  `0994b7a2e8b8947cdbe873c332e74caed257c39007d562fbc889db489fb96a6d`，
  834 层 / 1,059,465 moves；G-code 头含时间戳，每次切片字节不同，
  模型与配置不变）。
- **直测分段**（opt-in 诊断，默认关）：解析段由
  `PreviewViewModel::loadGCodeForPreview` 内 `OWZX_RHI_PREVIEW_PERF`
  门控的 QElapsedTimer 直测（`[PREVIEW_FF] parse_ms`）；
  ready→首帧段由 PreviewPage 诊断关联当前场景世代
  （`RhiViewport::sceneGeneration`）与渲染器在
  `GCodeToolpathPass` 真正记录轨迹绘制时发出的
  `previewToolpathFramePresented(gen)` 信号（QueuedConnection 回 GUI
  线程），空帧/旧世代帧不满足武装条件，重复 lifecycleChanged 不重臂。
- **样本**（1 冷 + 5 热，同 HOME 串行；launch→首帧为外部计时含
  50ms 轮询粒度）：launch→首含轨迹帧 冷 1235ms、热 881–943ms
  （均 ~917ms）；解析直测 冷 68ms、热 68–70ms；ready→首含轨迹帧
  冷 103ms、热 97–107ms（均 ~100ms）。launch 总量与启动基线
  ~596ms、解析直测、ready→帧三段之和的残差约 150ms 为
  applyPreviewPackage/场景同步段（未单独计时，不与解析混计）。
- **可重跑命令**：owzx-cli 切固定 G-code 后，隔离 HOME 串行运行
  `HOME=<隔离目录> OWZX_RHI_PREVIEW_PERF=1
  build/OWzxSlicer.app/Contents/MacOS/OWzxSlicer --open-page preview
  --skip-first-run bench_sphere_400k.gcode`，并预置
  `preview_first_frame_diag=true`（macOS 原生 QSettings 不随 $HOME
  重定向——经 `defaults write com.owzx.UI` 写入真实 plist，测毕以
  备份字节级恢复并校验 sha256 一致）；stderr grep
  `parse_ms` 与 `ready_to_toolpath_frame_ms`。
- **局限**：`ready_to_toolpath_frame` 为 Date.now() 墙钟差（两端同钟，
  非单调保证）；终点为含轨迹帧的绘制指令记录完成经 Qt 信号回传的
  时刻，未验证操作系统合成器呈现时刻（`frameSwapped` 代理口径的
  上一轮数值已由本节世代关联直测取代，仅作历史对照保留在提交
  记录中）；单一模型档位；与 Windows 无可比参考点。

## macOS 同机回归复核（2026-12-08，STEP 进度 / 3MF 取消重入 / ZIP 中文名 / PatchStateCheck）

- 机器：Apple M6（macOS 开发机），HEAD `a698a2ec`，`build/` 原生构建；
  PerfBench 错峰串行两轮（`build/perf_out/step3mf_stage_report_1/2.json`，
  ~15–20s 间隔，无并行基准进程）。
- 400k 稳定锚与同机 P3 轮（`p3_stage_report.json`）全等：meshdata_bytes
  7,166,948、scene_vertex_count 199,082、pick_bvh_nodes 136,503、
  pick_hits 32/32、pick_parity ok；pick_build_ms 21（基线 22）、
  preview_parse_ms 32（基线 32）、slice_ms 476/481（基线 525）、
  load_ms 22/9（基线 26，易变墙钟）——无回退，不重建基线。
- 2m 档：meshdata_bytes 35,938,292、verts 998,286、nodes 679,913、
  hits/parity 不变；pick_build_ms 92/91（同机 `stage_report.json` 99）。
- 行为回归（同机）：`ViewModelSmokeTests` 新增四项（STEP 进度与取消后
  重入、3MF 失败/取消后重导入、ZIP GBK/UTF-8 中文名、共享网格凸包
  编辑隔离）全过；CTest 27/27（除 Windows 基线 `VisualRegressionTests`，
  按 macOS 规范排除），含 `PatchStateCheck`。
- 阻塞/暂缓：Windows canonical verify（`auto_verify_with_vcvars.ps1`）
  按本轮指示暂缓，留待 Windows 门禁补跑；macOS 结果不替代 Windows 发布验证。
- 集成复核（2026-12-08，HEAD `2114fbc4` 集成集）：串行单轮
  `integration_stage_report.json` 400k slice_ms 490（上轮 481，+1.9% 噪声内）、
  pick_build 24（21）、parity ok，无回退。切片金样正确性层在 macOS 未复现
  Windows 基线：`owzx-cli` 同钉死配置（layer_height 0.15）切两模型，
  layer_changes 全等（334/134），但 normalized sha/行数/total_e 不等
  （sphere G1 44,536 vs 基线 1,381,757）——CLI 在 macOS 缺捆绑 resources
  时的配置发现与 Windows 门禁环境不同，属环境差异而非本集成集的切片
  代码改动（同机 CTest 的 CliTests/E2EWorkflowTests 平台内切片断言全过）；
  金样复现留待 Windows 门禁补跑，macOS 侧记为待验证。
- 四路集成复核（2026-12-08，合入 Prepare/Preview/参数耗材三路后）：
  同钉死配置两模型 normalized 输出与集成前同机结果逐字节一致
  （sha 全等），PerfBench 400k slice_ms 489（集成前 490），无回退。
