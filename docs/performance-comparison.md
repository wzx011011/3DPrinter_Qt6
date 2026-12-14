# OWzx 性能对标与公开结论

## 当前判定

历史数据可以帮助定位瓶颈。当前证据尚不能支持相同完整配置下的跨产品切片倍率。旧[仪表盘报告](benchmarks/README.md)和 [JSON](benchmarks/latest.json) 属于提交 `9c0e923e`。仪表盘生成器与公开对比脚本是两个入口，不能互相代验。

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

## 工具限制

- `scripts/perf/run_public_benchmark.py` 的 CLI 参数当前只记录路径，不能证明执行了双端工作负载。其 Markdown 时间戳和 PerfBench 排版字段映射仍待修复。不要用它覆盖本文件。详见[任务追踪](源码对照迁移任务追踪.md) BENCH-01 与 BENCH-02。
- macOS 的官方应用通常由 `OrcaSlicer.app/Contents/MacOS/OrcaSlicer` 执行 CLI。OWzx 私有启动参数与日志标记不可用作另一应用的首帧时钟。
- `tests/PerfBench.cpp` 的 `mem_after_*` 是阶段驻留采样。Windows 读取 WorkingSetSize，macOS 读取 resident_size。阶段样本最大值不能当系统记录的峰值。内存单位统一为 MiB。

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
