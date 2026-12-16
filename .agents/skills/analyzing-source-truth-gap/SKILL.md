---
name: analyzing-source-truth-gap
description: "只读分析 OWzx 某个功能、页面或任务与 OrcaSlicer 上游的行为差距。用于迁移前核查、遗漏排查或复核已完成声明。"
---

# 源码差距分析

按[证据约定](../evidence.md)只读审计。不要修改文件、更新追踪、运行有副作用的验证或派发实现。

1. 优先使用指定 ID、场景或功能。无参数时按[候选选择](../migrating-source-truth/reference/stop-conditions.md#候选选择)选一项。用 `docs/源码对照迁移任务追踪.md`、`docs/上游基线与功能矩阵.md`、`docs/架构说明.md` 的相关段落定位，核实基线，文档与代码冲突时单列。
2. 把问题写成可观察行为。查上游 `third_party/OrcaSlicer/src/slic3r/GUI` 的事件注册、启用条件和处理函数，追到 `src/libslic3r` 的配置与产物。区分已发布行为、未注册代码、平台宏和 OWzx 专有决策。只有引擎 API 时不能推定上游存在 UI。
3. 对照 `src/qml_gui` 的入口与绑定、BackendContext、`src/core` 的 ViewModel 和 Service，直到引擎、异步回调、缓存、渲染或导出。核对默认值、单位、覆盖顺序、稳定对象身份、撤销、取消与失败后的可见状态。标出首个可解释差异的位置。
4. 从相关符号和测试名定位现有断言，标出可直接复用、需补数据或确实缺失的覆盖。多个缺口共用入口时合并复现方案。检查真实入口是否触发、是否只断言中间值、是否跳过了出错分支。列出最小复现及能推翻判断的对照。仅性能差异交给性能对标，独有体验交给产品验收，均不冒充迁移遗漏。
5. 按[报告格式](reference/output-format.md)输出。发现根因时给修复边界与验收条件，保持本次只读。
