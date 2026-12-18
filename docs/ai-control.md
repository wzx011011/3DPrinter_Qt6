# AI 助手（AI Control）— OWzx-only 决策与实现说明

> 决策性质：**OWzx-only 功能**。上游 OrcaSlicer 没有等价行为，本文即
> `.codex/rules/source-truth-migration.md` 要求的"显式记录为 OWzx-only 决策"。
> 架构演进（2026-12-01，Phase F）：已全面升级为**纯 C++ 进程内原生 AI 运行时（`NativeAiAgentRuntime`）+ 纯原生 QtQuick 聊天侧栏（`ChatSidebar.qml`）**，彻底退役了原 Python/Claude-Agent-SDK sidecar（~350MB）与 `WebEngineView`/`QWebChannel` 聊天页；支持 Anthropic 兼容端点（智谱 GLM / Claude）与 OpenAI 兼容端点，零外部运行时依赖。外部 MCP 客户端（Claude Code / Cursor）仍可通过本地 `McpHttpServer` 复用同一套工具注册表。

## 架构

```
ChatSidebar.qml（纯原生 QtQuick 右侧聊天侧栏，零 WebEngine / WebChannel，main.qml 懒加载）
    ↓ 直接绑定
AiViewModel（src/core/viewmodels/）— 流式消息列表 / 折叠工具卡片 / 破坏性操作确认卡 / 快捷指令建议
    ↓ Qt signals（assistantDelta 逐 token 流式更新）
NativeAiAgentRuntime（src/core/ai/）— 纯 C++ QNetworkAccessManager HTTP/2、SSE 流式解析与普通 JSON 响应
    ├─ Anthropic Messages API（/v1/messages，含智谱 GLM 兼容端点）
    └─ OpenAI Chat Completions API（/v1/chat/completions）
    ↓ 进程内直接调用（零进程间跳转、零 Python/Node 孤儿进程风险）
AppToolRegistry（src/core/ai/）— 125 个 JSON-Schema 工具（v3 "所见即所得"）
    ↓ 全部为现有 API 薄包装（GUI 线程执行）
EditorViewModel / ConfigViewModel / PreviewViewModel / MonitorViewModel / SliceService / ProjectService ...

（可选外部接入）
McpHttpServer（src/core/ai/，127.0.0.1 Bearer Token）──▶ 复用同一 AppToolRegistry
```

- **破坏性工具确认**：`NativeAiAgentRuntime` 在执行任何标记 `destructive == true` 的工具前自动暂停工具队列并抛出 `permissionRequested` → `AiViewModel` 渲染原生确认卡（允许/拒绝）→ `answerPermission(callId, allow)` 回传继续或安全拒绝。
- **上下文获取**：模型按需调用 `get_app_state` / `list_config_keys` / `get_scene` 等查询工具，并内置历史截断（`kMaxHistoryMessages = 40`）与步数熔断（`kMaxAgentTurns = 24`）。
- **外部 MCP 兼容**：`McpHttpServer` 仍保留并共享同一 `AppToolRegistry`；若端口被占用，仅提示告警而不阻塞应用内原生 AI 助手运行。

## 工具面（AppToolRegistry，v3 "所见即所得" = 125 个）

v3（2026-11-15）把 UI 全功能面桥接进工具面；目标：UI 能做的 AI 都能做。
全部为现有 ViewModel/Service API 薄包装（无新业务逻辑），变更一律走
EditorViewModel/ConfigViewModel 保持 undo 与 UI 一致。

- 查询：`get_app_state` `get_scene` `get_plate_info` `get_slice_status`
  `get_object_info` `list_config_keys`（含当前值/类型/枚举/范围）
  `get_selection`（当前选择与右键菜单上下文）
- 场景：`load_model` `delete_object`(⚠) `duplicate_object`
  `set_object_transform` `arrange_objects` `orient_objects`
- P1 编辑闭环：`fix_mesh` `simplify_mesh` `subdivide_mesh`
  `boolean_execute` `cut_object` `flatten_object` `mirror_objects`
  `split_objects_to_objects` `split_objects_to_parts` `assemble_objects`
  `merge_parts` `center_objects` `drop_objects` `add_text_object`
  `add_primitive` `add_handy_model` `add_volume_primitive`
  `add_volume_from_file` `change_volume_type`
  `set_extruder_for_selection` `set_instances_count` `add_remove_instance`
  `fill_bed` `array_object` `instance_to_object` `reload_from_disk`
- P2 作用域参数/预设：`set_scoped_option` `get_scoped_option`
  `reset_scoped_option` `get_presets` `get_current_presets` `save_preset`
  `create_preset` `delete_preset`(⚠) `rename_preset` `compare_presets`
  `set_extruder_count` `set_filament_color` `set_plate_settings`
- P2 平盘（多盘操作，2026-10-20 v2 新增）：`select_plate`（切片中拒绝）
  `create_plate`（undoable）`delete_plate`(⚠，末盘不可删)
  `move_objects_to_plate`（按索引跨盘移动，世界位置按盘网格偏移平移到
  目标盘打印区内保持可切片；不入 undo，描述已注明）
- P2 配置：`set_config_value`（走 ConfigViewModel::setValue 同一管线）
  `select_preset`
- P3 预览（需 PreviewViewModel 注入）：`get_preview_state`
  `set_preview_mode` `set_layer_range` `jump_to_layer` `play_preview`
  `preview_step` `add_color_change` `add_pause_tick` `remove_tick`
  `toggle_preview_visibility` `open_gcode_preview`
- P3 项目/导出：`new_project` `open_project` `get_project_files`
  `export_model` `export_objects_stl`
- P3 切片（异步，轮询 `get_slice_status`）：`slice_plate`
  `slice_all_plates` `cancel_slice` `export_gcode`
- P4 设备（需 MonitorViewModel）：`get_devices` `scan_devices`
  `select_device` `connect_device` `disconnect_device` `add_device_manual`
  `get_device_status` `set_device_light` `set_print_speed_mode`
  `device_lan_control` `send_print`(⚠) `print_control`(stop=⚠)
  `get_device_files` `print_device_file`(⚠) `delete_device_file`(⚠)
  `camera_control` `ams_set_active_slot`——异步动作返回"requested"并
  指示轮询对应 get_* 工具（与 slice_plate 同构）
- P4 校准（需 CalibrationViewModel）：`get_calibration_items`
  `select_calibration_item` `start_calibration` `get_calibration_history`
  `load_calibration_entry` `delete_calibration_entry`(⚠)
  `save_calibration_result` `save_calibration_to_preset`
  `set_calibration_params` `reset_calibration_params`(⚠)
- P5 偏好（需 SettingsViewModel，QMetaObject 反射 + 属性白名单语义）：
  `get_preference` `set_preference` `reset_preferences`(⚠)
- P5 通知/杂项：`get_notifications` `dismiss_notification`
  `import_downloaded_model` `get_system_info` `check_updates`
- P5 云（需 HomeViewModel）：`get_cloud_state` `cloud_login`
  `cloud_logout`(⚠) `bind_cloud_device` `unbind_cloud_device`(⚠)
  `sync_cloud_presets`
- UI 可见控制：`switch_page` `select_object` `toggle_sidebar`
- 全局：`undo` `redo` `save_project` `clear_project`(⚠)

依赖注入：AppToolRegistry 构造追加带默认 nullptr 的
Monitor/Preview/Settings/Project/Calibration/Home/AmsMaterials VM——
headless（测试）下这些 VM 类工具不注册而非半注册（AppToolTests
wysiwygGracefulDegradation 断言该契约）；BackendContext 组装点全部注入。

**已知边界（不做）**：涂刷类逐点画（支撑/缝线/MMU 分色的画笔交互）
无法用 JSON 合理表达，仅暴露清除/状态类；诚实禁用的 UI 占位（Auto
Drop 等）不桥接。设备类工具在无设备环境返回结构化 error。

(⚠) = destructive，经 can_use_tool 走用户确认卡。

## 安全

- MCP 服务器仅绑定 127.0.0.1，Bearer Token 鉴权（QSettings
  `aiControl/token` 随机 UUID，独立分组，重置偏好不清除），Host/Origin
  校验防 DNS rebinding，4MiB 请求上限。
- 助手默认关闭。启用后顶栏和右侧立即显示入口。远程端点缺少密钥时，侧栏提供设置入口，运行时与 MCP 服务保持停止。
- 客户端请求流式输出。兼容服务也可以返回完整的 OpenAI `choices[0].message` 或 Anthropic `content` JSON。完整回复在接收结束后显示，工具调用沿用原有授权流程。无文本且无工具调用时，聊天框会提示响应无效。
- 本地 HTTP(S) 端点的主机为 `localhost` 或回环 IP 时，可以留空密钥。此时客户端省略认证头。
- 先设置 HTTP(S) 服务地址，再填写 API Key。地址为空、缺少主机、含登录信息或 URL 片段时停用请求。地址中的查询参数会保留。
- 本地 QSettings 保存一个密钥及其所属的协议、主机和有效端口。旧版密钥首次读取时关联当时保存的服务地址。切换到其他来源后密钥框留空，回到原来源可继续使用。填写新密钥并应用会替换原密钥。
- 运行时切换实际请求地址时会中止当前请求并清空对话。取消偏好设置可恢复上次应用的配置，已清空的对话无法恢复。网络层仅允许同源重定向。
- 单轮工具循环上限 24 turns（`NativeAiAgentRuntime::kMaxAgentTurns` 保险丝），历史消息窗口上限 40 条（自动对齐 user 边界）。

## 本机官方 CLI 模式（Codex / Claude Code / Antigravity，2026-12-18）

除 HTTP 端点外，内置助手可以直接调用**本机已安装、用户已登录的官方 CLI**
（免 API Key，零私有凭据读取，只用其公开的非交互流式 JSON 接口）：

| 协议（`SettingsViewModel.aiProtocol`） | 本机命令 | 参数（全部为公开文档化接口） |
|---|---|---|
| `codex-cli` | `codex` | `codex exec --json --skip-git-repo-check [-m <model>] -`（prompt 经 stdin 写入并关闭） |
| `claude-cli` | `claude` | `claude -p --output-format stream-json --verbose [--model <model>]`（prompt 经 stdin） |
| `agy-cli` | `agy` | `agy -p --output-format stream-json [--model <model>]`（prompt 经 stdin） |

- 可执行文件解析：偏好设置「CLI 可执行文件路径」（`baseUrl` 字段兼任）→
  `QStandardPaths` → `/opt/homebrew/bin`、`/usr/local/bin`、`~/.local/bin`、
  `/usr/bin`、`/bin`。解析不到时 `configured()` 为 false，聊天侧给出诚实诊断；
  CLI 协议无需 API Key。
- 实现在 `src/core/ai/AiCliAdapter.{h,cpp}`（纯助手层，无 QObject/无进程管理）：
  协议字符串映射、可执行文件解析、命令行构造与 `AiCliNdjsonParser`。进程由
  `NativeAiAgentRuntime::runCliProcess` 用 `QProcess` 管理（prompt 经 stdin、
  NDJSON 经 stdout、stderr 仅用于失败诊断，`cancelTurn()` 先 `terminate()`
  3 秒后 `kill()`）。
- 解析器把三种 CLI 方言（codex JSONL 的 item/turn/error 事件、claude/agy
  stream-json 的 assistant/result/stream_event 事件）增量翻译到与 HTTP 相同的
  `SseStreamCallbacks`（thinking 卡片 / 工具草稿卡 / 流式回复 / 活动条零 QML
  改动）；任何 JSON 事件之前出现的纯文本行按普通回复收集。
- **EmberSlice 工具信封**：CLI 单轮进程无法持有进程内工具注册表，提示词
  包装层把 `AppToolRegistry` 全部工具（名称/描述/JSON schema）与确定性信封
  协议写进每轮 prompt；模型在回复文本中输出
  `<emberslice_tool_call>{"name":"...","input":{...}}</emberslice_tool_call>`
  即视为工具调用，解析进标准 `ParsedToolCall`，信封文本同时从流式与最终
  回复中剥离，执行路径（权限确认卡、`CadParametricService`、四视图渲染）
  与 HTTP 模式完全一致；工具结果以 `[Tool Result]` 块并入下一轮 prompt，
  仍受 `kMaxAgentTurns` 熔断。四视图 PNG 在 CLI 文本模式下以文件标签提示，
  不携带 base64 图像数据。
- 单元测试（全部注入式 `CliProcessRunner`，零真实 CLI/网络）：
  `AppToolTests::cliNdjsonParserCodexClaudeAgy`（三方言解析 + 信封提取 +
  参数契约）、`cliBackendMultiTurnToolExecutionAndCancel`（两轮真实工具执行
  + 取消）、`cliProtocolConfiguredWithoutApiKey`（免密钥配置与诚实失败）。

## 零外部组件部署（已退役 ai_sidecar）

Phase F（2026-12-01）起，AI 引擎完全内置于主程序 C++ 核心中：
- 不再需要打包或分发 `ai_sidecar/`（节省 ~350MB Python + Node/SDK 运行时体积）；
- 聊天侧栏改为纯原生 QtQuick，不再拉起 Chromium/WebEngine 进程树；
- 原 `AiAgentService`、`AiChatBridge`、`tools/ai_sidecar/`、`src/qml_gui/web/chat/` 与 `scripts/package_ai_sidecar.ps1` 已彻底删除，并由 `QmlUiAuditTests::architectureBoundaryGuards()` 永久防回归。

## 启用与验收

1. 在偏好设置的 AI 助手页打开开关。远程服务需填写 API Key，本地服务请填写实际的端点和模型名。
2. 点击顶栏 AI 或右侧标签。缺少密钥时可从引导卡进入设置，关闭设置返回助手，按 Esc 收起侧栏。
3. 自动化回归（`AppToolTests` + `QmlSmokeTests`）：
   - Anthropic / OpenAI SSE 分片流式解析与 tool_use 拼接；
   - 进程内多轮工具循环 + `AiViewModel` 流式增量合并；
   - 破坏性工具（`delete_object`）确认门禁（拒绝不改场景 / 允许才执行）；
   - 取消回合干净中止；
   - `ChatSidebar.qml` 无 WebEngine 离屏实例化零告警。

## 真机验收记录（2026-08-28，GLM Coding Plan key，glm-5.3-flash）

三场景全部通过（应用内嵌 sidecar + 桌面 UI 实测）：

1. 读状态：侧栏输入"当前应用在哪个页面？有几个模型？" →
   `get_app_state`/`get_scene` 工具卡（绿勾）→ 回复"首页，0 个模型"；
2. 自然语言调参："把壁厚循环数(wall_loops)设置为4" →
   `list_config_keys`(filter) → `set_config_value`（旧值 2 → 新值 4）→
   再读确认，回复带新旧值对照表；
3. 破坏性确认：`clear_project` → 确认卡（允许/拒绝）→ 允许后执行。

期间发现并修复的三个问题（均已加回归锁定）：

- **SDK 消息解析**：claude-agent-sdk 0.2.147 的消息是 dataclass 实例而非
  dict，`run_turn` 按 dict 取值在首个真实回合崩溃；解析提取为
  `_emit_message_events` 并入 `--selftest`。
- **智谱端点 schema 严格性**：`tools` 中出现联合类型
  `"type": "string|number|boolean"` 会被端点以错误码 1210 拒绝
  （Anthropic 原生端点则容忍）。全部工具 schema 收敛为单一具体类型，
  `AppToolTests` 递归校验属性类型合法性。
- **确认卡粒度**：最初所有工具调用都弹确认卡；按既定决策改为
  MCP annotations（`readOnlyHint`/`destructiveHint`）标注，
  sidecar 启动时拉取 tools/list，只读工具自动放行，
  仅 destructive 工具（delete_object/clear_project）走确认卡。

## 全量 UI 验收补充（2026-08-28 晚，重装 sidecar 包后）

重建 `build/ai_sidecar` 可选包后，经真实 ChatSidebar 逐项复核：
load_model / duplicate_object / orient_objects / set_object_transform /
select_object / switch_page(preview→currentPage=2) / arrange_objects /
select_preset / slice_plate / slice_all_plates / export_gcode /
save_project / undo / redo / get_app_state / get_scene 全部经 GLM 真实
回合执行成功；产物 `build/ai_ui_export.gcode`（约 480KB）与
`build/ai_ui_project.3mf` 非空。

期间发现并修复第四个问题：

- **`allowed_tools` 预授权绕过确认卡（安全回归）**：为修正工具路由而加入的
  `allowed_tools=["mcp__owzx__*"]` 在 SDK 语义中是"免提示预授权"，
  会使 `can_use_tool` 完全不被调用——实测 `delete_object` 在无任何
  确认卡交互的情况下直接执行（objectCount 1→0）。修复：`allowed_tools`
  恒为空，门控完全收敛到 `can_use_tool`（annotations 自动放行只读工具，
  destructive 工具等待确认卡）。修复后实测：delete_object 发起后
  objectCount 保持 1、聊天输入框禁用、确认卡（允许/拒绝）出现，
  点击"允许"后 objectCount 才变为 0。

`cancel_slice` 说明：测试模型切片约 2 秒完成，快于 GLM 回合延迟，
聊天内"切片中取消"竞态在真实 UI 下无法稳定复现；工具空闲时返回
`{"ok":true}`（幂等无操作），真实取消语义由 E2E
`test_cancelled_slice_clears_active_result_and_blocks_preview_export`
锁定（同一 SliceService::cancelSlice 路径）。

## 相关文件

| 层 | 文件 |
|---|---|
| 工具注册表 | `src/core/ai/AppToolRegistry.h/.cpp` |
| MCP 服务器 | `src/core/ai/McpHttpServer.h/.cpp` |
| sidecar 宿主 | `src/core/ai/AiAgentService.h/.cpp` |
| 聊天状态 | `src/core/viewmodels/AiViewModel.h/.cpp` |
| 组合根接线 | `src/qml_gui/BackendContext.h/.cpp`（实现 AppToolUiProvider） |
| 设置 | `src/core/viewmodels/SettingsViewModel.h/.cpp`（aiEnabled/aiApiKey/aiModel/aiBaseUrl/aiPort/aiControlToken） |
| UI | `src/qml_gui/panels/ChatSidebar.qml`、`main.qml`（右缘窄条+面板）、`src/qml_gui/dialogs/PreferencesDialog.qml`（AI 助手分类） |
| harness | `tools/ai_sidecar/agent.py`、`requirements.txt` |
| 打包 | `scripts/package_ai_sidecar.ps1`、`CMakeLists.txt`（OWZX_AI_SIDECAR 选项） |
| 回归 | `tests/AppToolTests.cpp`（14 用例：工具定义/状态/配置读写/场景操作/多盘/125 工具契约与降级/MCP 握手/鉴权/路由） |

## 已知边界

- 流式输出按 SDK 消息粒度（非逐字）；逐字流式留后续。
- `switch_page` 仅映射 home/prepare/preview/monitor/preferences 与 0..8 整数。
- sidecar 崩溃自动重启上限 3 次，之后报错停机。
- 外部 harness 直连（Claude Code 等）：服务器已具备，仅缺文档章节——
  属后续增量。

## 网页版聊天 UI（2026-08-29，step 2，commit bc1ddf5）

架构：ChatSidebar.qml 只做面板宿主（边框 + WebChannel 注册），聊天 UI 全部
在 qrc:/web/chat 本地网页（vanilla JS + vendored marked/DOMPurify，免构建），
经 QWebChannel 桥（AiChatBridge，objectName="bridge"）与宿主互通。main.qml
用 Loader 懒加载（Chromium 进程树首开才启动）。QtWebEngineQuick 在
main() 里经 QLibrary 动态初始化（静态链接会在部分机器上 pre-main 加载器
中止）。同一 WebEngine 基础设施后续直接服务网页版模型库。

两个关键坑（排障记录）：
1. 自编 Qt（E:/Qt6.10 旧版）未启用 Vulkan，缺 16 个 Qt6Gui Vulkan 导出 +
   Qt6Quick::QSGVulkanTexture::fromNative，导致 Qt6WebEngineCore.dll 入口点
   错误、应用无法启动。修复：用官方 6.10.2（qtbase/qtdeclarative/qtsvg/
   qttools/qtshadertools）覆盖 E:/Qt6.10（备份在 E:\qt_ext_cache\qt_backup），
   然后删 build/ 旧 Qt6*.dll 让 windeployqt 重新部署（同版本它会跳过）。
2. QML WebChannel 的 registeredObjects 按对象 objectName 发布；桥必须
   setObjectName("bridge")，否则 channel.objects.bridge 为 undefined，
   网页 JS 静默异常（面板空白、欢迎语不出现）。

真机验收（2026-08-29，GLM）：欢迎页/建议胶囊/输入栏渲染；用户气泡；
load_model 工具卡（✓ + "test_cube.stl 已加载"）；delete_object 权限卡
（"将删除第 1 个对象，可撤销" + 拒绝/允许）拒绝全链路（卡收敛为"已拒绝"
灰条、忙碌条消失、AI 回复确认）；✕ 关闭 + 重开 pageReady 历史回放完整。

## 多盘操作工具（2026-10-20，v2）

MP1-MP10 多盘落地后工具面只读不写（能看 plateCount/归属，不能操作）。
v2 补 4 个操作工具，位置平移语义放在 VM 层新入口
`EditorViewModel::moveObjectsToPlate(QList<int>, int)`（AI 工具仍是薄包装）：
仅改归属会把对象留在源盘网格区域、落入 outside 检查使盘不可切片，故移动时
按 `PartPlateGridLayout::gridOffset`（渲染器同一公式，AXES-ROT 场景 X/Z）
平移世界位置，并对源/目标盘做切片结果失效 + 条目重建。选择版
`moveSelectedObjectToPlate` 受当前盘对象列表限制，跨盘索引版与其并存。
回归锁定：`AppToolTests::plateToolsRoundTrip`（创建/选盘/移动含网格平移与
就绪断言/幂等/坏参数门/末盘保护）。

### v2 真机验收（2026-10-21）

- 运行中的应用经 MCP loopback（`build/ai_acceptance.ps1`，token 走注册表）
  实测 29 工具：create_plate → select_plate → move_objects_to_plate
  （position (0,0,0)→(360,0,0)，步距 = 床 300 × 1.2）→ get_plate_info
  readyForSlice=true → delete_plate，全链路 PASS。注意盘网格平移量的床宽
  取 VM bedWidth/bedDepth（渲染器同源）；PartPlateList 的尺寸副本只有
  arrange/3MF 路径才被喂，裸会话为 0——首测平移量为 0 即此因，已修。
- `AppToolTests` 11/0、`QmlSmokeTests` 27/0、切片门禁（正确性+效率+步骤
  画像）全绿。
- GLM 真回合未跑成：提供的 key 在大模型开放平台两套端点均返回
  1113"余额不足或无可用资源包"（含 coding 端点、多模型矩阵），非限流。
  待充值/续资源包或换 key 后，用 `build/ai_glm_turn.py`（sidecar 独立进程
  驱动，密钥走注册表不落日志）补一轮即可。
