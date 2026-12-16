---
name: migrating-source-truth
description: "实施 OWzx 的 OrcaSlicer 到 Qt6/QML 功能迁移，继续指定或下一项任务，或用独立参数 all 批量推进。只读比对使用 analyzing-source-truth-gap。"
---

# 源码迁移

先读[证据约定](../evidence.md)及项目构建规则。默认完成一项。指定功能时只处理该范围。独立参数 `all` 或用户明确要求持续批量时，按[队列与停止条件](reference/stop-conditions.md)循环；`wall` 等名称中的子串不触发批量。用户指定的范围始终有效。

1. 依队列规则核实当前目标和依赖。对照上游入口、处理路径和终态，核查当前 diff、补丁与现有测试。需要深入比对时使用[源码差距分析](../analyzing-source-truth-gap/SKILL.md)的只读步骤，结束分析后才进入已授权的实施阶段。新迁移任务依追踪文档先登记。
2. 确定用户可见结果、受影响文件、非目标、错误与恢复路径。按[分工策略](reference/subagent-strategy.md)确定所有权。依项目最优方案铁律选定直接解决根因的路径，补齐并验证必要依赖。确需人工审核或授权时立即发起请求。先查已有测试，尽量用真实入口复现旧行为。按[回归用例](../../../tests/README.md#回归用例)复用、扩展或补齐缺少的断言，记录不能先复现的原因。
3. 按 `.codex/rules/qml-boundaries.md` 分层。业务规则与重数据留在 C++，QML 负责展示与交互。保持单一事实来源，核查取消、过期回调、缓存失效、撤销和保存。需要替换旧 UI 时一并清理路由、注册、资源、导入及旧测试，保留有效行为覆盖。遵守项目对注释、翻译、引擎和子模块的约束。
4. 按[分级验证](../../../.codex/rules/build-rules.md#verification-by-change)在唯一 `build/` 中定向验证，失败先查最小复现。相关任务共用批次，逐项记录已验行为与待验项。批次交付时按[交付复审](../reviewing-delivery/SKILL.md)统一核对最终集成态及相关专项。
5. 复核 diff 与证据。按追踪规则仅移除已修复且验证闭环的缺口，更新确有变化的领域状态。未验证部分保留，勿改无关条目。按[交接格式](reference/output-format.md)报告。批量模式复查下一项。
