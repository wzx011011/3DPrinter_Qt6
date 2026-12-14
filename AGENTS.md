# OWzx Slicer 项目研发约定

目标是交付可长期使用、性能可复测的 Qt6/QML 桌面切片软件。优先保证切片和导出正确、工程可靠、3D 渲染和预览流畅。当前范围与用户已定的暂缓事项见[任务追踪](docs/源码对照迁移任务追踪.md)。用户当次指令决定本轮边界。

## 先确定依据

| 要判断的问题 | 使用的依据 |
|---|---|
| 用户可见行为与兼容性 | [迁移规则](.codex/rules/source-truth-migration.md)、[上游矩阵](docs/上游基线与功能矩阵.md)和本仓库固定版本的 OrcaSlicer 源码。截图项目用 `shotScreen/` 确定视觉布局 |
| 业务、线程与渲染边界 | [架构说明](docs/架构说明.md)、[核心规则](.codex/rules/core-architecture.md)和 [QML 规则](.codex/rules/qml-boundaries.md) |
| 任务状态、证据与交付 | [任务追踪](docs/源码对照迁移任务追踪.md)、[证据约定](.agents/skills/evidence.md)、[构建规则](.codex/rules/build-rules.md) |
| 出错定位、测试与本地化 | [诊断](.codex/rules/debugging.md)、[测试说明](tests/README.md)、[翻译流程](i18n/workflow.md) |

根目录 `AGENTS.md` 是项目唯一的研发规则入口。`.codex/rules/` 维护工程约束，`.agents/skills/` 维护操作方法。文档描述与当前代码不符时，以代码、构建注册和实际运行判断现状，仍按用户要求与上游契约判断是否正确。历史计划、旧会话、仪表盘和缓存不授予执行权限。

## Engineering Quality Bar（最优方案铁律）

本项目目标是交付**高质量软件**，所有设计、重构、功能迁移与缺陷修复一律遵循以下铁律（除非用户当次明确豁免）：

- **一律按最优方案实现，严禁简化处理**：禁止为了省事、图快或避开改动成本而采用降级方案、半成品、临时绕行（workaround）、表面打补丁或 MVP 妥协实现。
- **架构问题必须从根因彻底解决**：面对上帝类膨胀、模块反向依赖、重数据穿越 QML 绑定层、全能信号风暴、平行双真值镜像、主线程同步阻塞等结构性问题，必须按最优分层与数据流根治，不得在不良抽象上继续叠补丁。
- **质量不可妥协**：保证清晰的单向依赖边界、零冗余数据拷贝与性能不退化、完整覆盖边界与错误态，并以真实行为测试（而非脆弱字符串匹配）锁定最终质量。

## Project Skills

项目技能位于 [.agents/skills](.agents/skills)，共享[证据与结论约定](.agents/skills/evidence.md)。按任务选用对应技能，保持用户指定的范围与权限。

| 技能 | 使用场景 |
|---|---|
| [`/analyzing-source-truth-gap <task-or-feature>`](.agents/skills/analyzing-source-truth-gap/SKILL.md) | 只读核对上游行为、Qt 实现与缺口 |
| [`/migrating-source-truth`](.agents/skills/migrating-source-truth/SKILL.md) | 实施指定或下一项迁移，追加独立参数 `all` 连续推进 |
| [`/auditing-architecture`](.agents/skills/auditing-architecture/SKILL.md) | 只读追踪状态、并发、依赖与资源生命周期 |
| [`/benchmarking-performance`](.agents/skills/benchmarking-performance/SKILL.md) | 同机回归、双端对标与公开数据核查 |
| [`/validating-product-experience`](.agents/skills/validating-product-experience/SKILL.md) | 隔离验收交互与真实 GPU 画面 |
| [`/coordinating-workers`](.agents/skills/coordinating-workers/SKILL.md) | 规划分工、选择模型及协调已授权的并行工作 |
| [`/reviewing-delivery`](.agents/skills/reviewing-delivery/SKILL.md) | 独立复审改动、集成门禁与发布证据 |

## 从问题到交付

1. **定界**。确认是讨论、只读调查、实现还是验收。读当前工作树与任务依据，区分已有改动和本轮所有权。只读任务不改追踪、不写文件、不操作桌面。
2. **定义验收**。写出触发操作、期望、现状、证据与反例。按影响选择行为、性能、实机和发布检查。确认源码与输入实际走过的路径。任务难度与缺陷严重程度分开判断。
3. **实施**。仅在授权实施时改动。新迁移先登记，优先建立能捕获原缺陷的行为用例，再从根因处理。允许改进实现和性能，保持已定的用户语义。替换偏离设计的页面时同步清理旧路由、注册、资源、导入及无效测试。
4. **复核**。主模型负责方案、共享边界、最终 diff 和验证结论。只有获授权才派单。并行工作按文件分配，统一调度构建、基准与实机操作。发现缺口先核实，不能用放宽断言、重建金样或改变范围掩盖问题。
5. **交接**。报告已验证范围、未测项、残余风险与实际提交状态。恢复时核对分支、HEAD、未提交文件、运行中的工作及日志对应版本。保留用户现场，不能用旧会话里的下一步取代用户当前要求。

## 构建和自测

唯一构建目录为 `build/`。不创建其他构建目录，不用替代构建脚本，不跨工作树共享缓存。遵守[平台命令与门禁](.codex/rules/build-rules.md)。

- 修改 C++、QML、测试或构建脚本后，执行对应平台全量验证。Windows 发布使用 `scripts/auto_verify_with_vcvars.ps1`，macOS 本地使用原生构建和离屏 CTest。实际阻塞项全过且进程成功退出才可判绿，核查每个跳过项。
- 切片链路核实 Windows 切片回归门禁。模型加载、meshData、场景展开、拾取、切片、预览解析或渲染提交变动后，另做同机阶段效率自测。仅文档或技能说明变更执行对应的轻量校验，明确未重编。
- 当任务涉及真实性能、视觉、安装或硬件时，分别报告测量条件与缺失的验证。不能把开发验证等同于发布资格。
