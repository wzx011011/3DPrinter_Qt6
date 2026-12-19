# AI 助手（AI Control）— OWzx-only 决策与实现说明

> 决策性质：**OWzx-only 功能**。上游 OrcaSlicer 没有等价行为，本文即
> `.codex/rules/source-truth-migration.md` 要求的"显式记录为 OWzx-only 决策"。
> 架构演进（2026-12-01，Phase F）：已全面升级为**纯 C++ 进程内原生 AI 运行时（`NativeAiAgentRuntime`）+ 纯原生 QtQuick 聊天侧栏（`ChatSidebar.qml`）**，彻底退役了原 Python/Claude-Agent-SDK sidecar（~350MB）与 `WebEngineView`/`QWebChannel` 聊天页；支持 Anthropic 兼容端点（智谱 GLM / Claude）与 OpenAI 兼容端点，零外部运行时依赖。外部 MCP 客户端（Claude Code / Cursor）仍可通过本地 `McpHttpServer` 复用同一套工具注册表。

## Vibe 3D 创作模式

在准备页选中一个对象，右键对象或部件，选择 **Vibe 3D**。启用 AI 助手后，也可从侧栏标题区进入。普通聊天不会自动替换部件。工作区提供正面、轴测、顶部和右侧四个固定视角。绿色标出当前目标，单实体可直接圈选，多实体可在左上角选择目标后切换重塑与替换。两种工具都支持本地操作，无需启用 AI。

### 圈选重塑

在绿色表面按住鼠标左键拖出闭合轮廓。松手后，金色区域标示当前视角中可见的选区。切换视角会清空尚未预览的选区。选取凸起、内凹、向上提拉或向下提拉，设置 0.1 到 10 mm 幅度后点击“重塑预览”。凸起朝向相机，内凹背向相机，上下方向以当前画面为准。幅度是平滑变形的最大值，边界逐渐回落到零。

屏幕圈选按四视图中的深度和面编号确定。局部细分共享边以保持粗网格连续，投影和逐顶点射线共同排除背面与被遮挡区域。对原部件和候选网格检查自交。若原件已有自交，需要先修复网格。对面积过小、翻面或自交的重塑拒绝应用。局部变形支持上述四种操作，尚不支持骨骼姿态推断或自动将单个网格拆成语义部件。

### 分件替换

仅当对象包含至少两个普通实体时可使用。载入单个封闭实体的 STL 配件，按毫米处理。若识别到原部件与主体的主要交叠区，默认使用 **智能连接**。程序估计新配件的握端并将它平移到连接位置，保留原有方向与大小。无法确认连接时不会自动提交。**中心对齐** 将包围盒中心对齐，**原坐标** 适合已配准的本地 STL。后者保留部件局部坐标，仍会应用原部件的变换。

### 文字创作与确认

在 AI 偏好设置中启用兼容 OpenAI 或 Anthropic 的 HTTP 模型。命令行模型暂未接入这个模式。独立请求仅发送系统提示、输入的文字和目标局部 XYZ 尺寸。智能连接替换还会发送局部握点坐标。不会附带网格、图片、聊天记录或应用工具。

- 圈选后可输入“让圈内表面凸起 1 毫米”。模型将文字转换为受限的操作和幅度，几何在本机计算。
- 选中分件后可描述希望生成的配件形状、方向、厚度和握柄。模型返回含 `name` 和 `script` 的 JSON，现有 Three.js 沙箱构建配件。生成件使用智能连接或中心对齐。

点击“生成预览”后核对原件和候选，可切换视角、并排对比或单看效果。确认前可停止或放弃。停止会使迟到的结果失效，已派发的本地计算可能继续到完成。切换工程或更改选择后须重新选择目标。点击应用将更新该对象的所有实例，支持一步撤销与重做。3MF 保存网格和分件结构，不保存本次会话的可执行脚本或文字。

带涂装、纹理 UV、文字或 SVG 的目标、切割对象及绑定参数化 CAD 记录的对象不参与编辑。预览展示对象局部装配关系，未包括盘面、修改器或实例变换。连接估计不保证强度与可打印性，应用前需核对接触位置和方向，应用后应检查切片、薄壁与支撑。

### 开发回归

- `QT_QPA_PLATFORM=offscreen build/VibeGeometryTests` 覆盖可见性、亚像素遮挡、局部变形、输入与输出自交、主连接位置。可另设 `OWZX_VIBE_DENSE_STL` 为重采样的 F 版主体，`OWZX_VIBE_SELF_INTERSECTING_STL` 为有自交的原始 F 版主体，两者均需使用对应方向和尺寸的本地夹具。
- `QT_QPA_PLATFORM=offscreen build/QmlInteractiveUiTests vibePartReplacement` 通过真实窗口事件检查单体圈选、分件替换、预览、取消、应用、撤销重做、3MF 保存重开和切工程失效。设置 `OWZX_VIBE_TEST_SANDBOX=1` 注入固定模型回复并执行真实 Three.js 沙箱，全程不连接在线模型。用 `OWZX_VIBE_MATRIX=1` 和 `OWZX_UI_SHOTS_DIR` 捕获 1100 × 720 六语深浅主题。设置 `OWZX_VIBE_SCULPT_OUTPUT` 可保留重塑工程。
- 单独将 `OWZX_VIBE_FIXTURE` 指向包含 `F-Panda.3mf` 与 `Bamboo Fan.stl` 的目录，测试平移至远处的扇子能否通过智能连接替换原剑。设置 `OWZX_VIBE_OUTPUT` 可保留换扇工程。两个工程输出路径均须尚不存在。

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
AppToolRegistry（src/core/ai/）— JSON-Schema 工具（数量按 `tools/list` 返回）
    ↓ 全部为现有 API 薄包装（GUI 线程执行）
EditorViewModel / ConfigViewModel / PreviewViewModel / MonitorViewModel / SliceService / ProjectService ...

（可选外部接入）
McpHttpServer（src/core/ai/，127.0.0.1 Bearer Token）──▶ 复用同一 AppToolRegistry
```

- **破坏性工具确认**：`NativeAiAgentRuntime` 在执行任何标记 `destructive == true` 的工具前自动暂停工具队列并抛出 `permissionRequested` → `AiViewModel` 渲染原生确认卡（允许/拒绝）→ `answerPermission(callId, allow)` 回传继续或安全拒绝。
- **上下文获取**：模型按需调用 `get_app_state` / `list_config_keys` / `get_scene` 等查询工具，并内置历史截断（`kMaxHistoryMessages = 40`）与步数熔断（`kMaxAgentTurns = 24`）。
- **外部 MCP 兼容**：`McpHttpServer` 仍保留并共享同一 `AppToolRegistry`；若端口被占用，仅提示告警而不阻塞应用内原生 AI 助手运行。

## 工具面（AppToolRegistry）

外部客户端的连接步骤与工具权限见 [Agent 接入指南](../AGENT_QUICKSTART.md)。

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

## 打印失败照片排障（用户选图后知情提交，2026-12-19）

OWzx-only 决策：上游没有照片排障功能。用户在 AI 助手侧栏选择一张打印失败照片，
先在**知情提交卡**上确认提交范围，再发起**单次、非代理**的视觉请求，得到**结构化诊断**。

- **实现**：`PhotoDiagnosisService`（src/core/ai，纯 C++，独立 QNetworkAccessManager
  + `setRequestSenderForTest` 注入传输）。与助手共用同一偏好设置后端
  （BackendContext::applyAiSettings 同步 configure），但不进代理工具循环、
  不带工具清单、不流式（stream:false，一次 JSON 响应）。
- **知情提交**：照片在内存中解码、最长边压到 ≤1024px、白底拍平 alpha、JPEG q85
  重编码；同意卡逐条列出"将提交/不会提交/能力边界/参数需切片医生审批"，
  并披露发送目标主机与压缩后尺寸体积。取消则什么都不发送。
- **图像可确认 vs 需要更多数据**：固定诊断提示词要求模型把照片可见证据归入
  `image_findings`，一切需要切片参数、G-code、设备状态或传感器读数的结论归入
  `needs_more_data`（data_type: gcode/device/photo/history），不得臆测。
  卡片把两段分区呈现；本服务自己不获取任何 G-code/设备数据。
- **参数变更走切片医生确认卡**：模型只能**建议** `parameter_changes`（常见键名）；
  建议落到 `slice_doctor` 确认卡（kind:"slice_doctor"），勾选后经
  `DoctorConfigTransaction` 整批原子应用（`ConfigViewModel::applyPresetConfigValues`
  两阶段事务，upstream Tab::apply_preset_config_values 移植）：开卡时按实时配置
  落基线（卡上显示权威当前值，不信模型自述），应用前重验上下文——未知键/只读/
  基线漂移/部分无效任一命中即整批拒绝（不写任何值、卡片留在待确认态、逐行回显
  原因）；写入走设置页同管线（全局工艺档编辑、未保存语义，不影响对象/板级覆盖，
  有覆盖时逐行提示）；成功批次保留应用前值，卡上"撤销本次应用"一步整批回退，
  应用后参数又被改动时撤销被拒绝（不覆盖更新的手工编辑）。放弃则不改任何设置。
  离线切片不受影响。
- **能力/错误/取消**：CLI 文本后端（codex/claude/agy）与未配置端点在入口即诚实拒绝；
  HTTP 400/422 记为 `vision_rejected` 并置会话标志（后续直接拒绝，重新 configure 复位）；
  网络错误可重试；取消中止请求并回写"已取消"；模型未按 JSON 约定返回时降级为
  原文展示（structured=false）。分析期间不清空聊天记录（重置会话会取消在途请求）。
- **测试**（本地夹具，零真实网络/图像外发）：`AppToolTests::photoDiagnosisRequestContractAndStructuredResult`、
  `photoDiagnosisCapabilityAndErrorPaths`、`photoTroubleshootCardsConsentDoctorApply`。

## 切片医生（切前体检 + 切后审计，2026-12-19）

OWzx-only 决策：上游没有切片医生。两个纯确定性模块经主会话复审后由
`SliceDoctorController`（src/core/services/doctor）接入产品，全部为**建议性离线
诊断**：任何发现都不阻塞、不改判、不重写切片/G-code，也不发起任何上传。

- **切前体检（SlicePreflight）**：切片任务启动（`SliceService::slicingChanged`）时，
  控制器在 GUI 线程对**当前盘**做一次快照（网格从共享引擎三角集一次性物化，
  经 shared_ptr 移交 worker——大网格不二次拷贝；同几何签名+同配置指纹的重切
  直接复用已存报告，不重复转换），在 worker 线程与切片 worker 并行运行
  `SlicePreflight::run`。配置取 `SliceService::makeResolvedPlateConfig` 的
  **切片同款解析结果**（含盘级覆盖），mesh 用实例×体积矩阵落到切片世界系。
- **切后审计（GCodeProcessAudit）**：`plateSliceCompleted` 时对产出的 G-code
  在 worker 线程只读审计（统计 + 显式数据判定），**绝不阻塞导出/预览**；
  读不到文件就不出卡，不伪造报告。切片失败时若已有切前报告则先发仅切前卡
  （失败常可由体检发现解释）。
- **报告过期 / 换盘 / 重新切片**：报告按盘键控并携带（几何签名、配置指纹、
  resultId）；发布时重验——切走其他盘、几何或被消费配置变更 → 切前段标记
  过期；新 resultId 出现 → 切后段标记过期；`sliceResultCleared` 全部丢弃。
  报告卡是不可变快照，不做事后篡改。
- **离线报告 + AI Before/After 建议卡**：每轮完成向 AI 转录追加**一张**
  `slice_report` 卡（kind:"slice_report"，切前/切后分区），纯离线渲染
  （稳定 id 定位本地化，未知 id 回退英文摘要；审计发现按行号截断展示计数）。
  对话轮进行中到达的卡延到轮界追加（转录不插入流中行）；重置会话丢弃积压。
  卡上"请 AI 分析"是**唯一** AI 动作：显式点击，经 `requestSliceReportAnalysis`
  走普通聊天路径（代理工具可深挖），助手不可用时按钮隐藏，离线报告独立可用。
- **独立入口**：`SliceDoctorController::runPreflightNow(plate)` 免照片、免 AI、
  免切片即可体检当前盘；照片诊断流保留自己的 `slice_doctor` 确认卡，两入口
  互不依赖、可共用转录。
- **AI 设置接线搬家**：`PhotoDiagnosisService` 改由 `AiViewModel` 自建自持
  （构造注入保留给测试），`BackendContext::applyAiSettings` 只把四项后端设置
  镜像进 `AiViewModel::applyPhotoBackendSettings`；`applyAiSettings` 本体移至
  `src/qml_gui/BackendContextAi.cpp`，`BackendContext.cpp` 回到 1500 行约束内。
- **测试**：`AppToolTests::photoTroubleshootCardsConsentDoctorApply`（原子事务：
  基线落卡、整批拒绝、未知键、基线漂移拒绝、单步撤销往返）与
  `AppToolTests::sliceDoctorControllerPreflightCard`（手动体检出卡、活配置错误
  以阻断发现呈现、无切片不伪造审计段、种子提示词、越界盘拒绝、修复后重测）。
  绘制的合成图片经 prepare→payload→请求 全链路断言（含 base64 可解码回读）。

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

## 按请求控制深度思考（2026-12-19）

聊天输入区新增粘性逐请求选择器（`ChatSidebar` 底部"思考：默认/深度/快速"
chip + 菜单，`aiThinkingModeButton`），发送时生效并保持到更改为止，挂在
`NativeAiAgentRuntime::ThinkingChoice`（`ModelDefault`/`Enabled`/`Disabled`，
`sendMessage()` 时快照进 `m_activeThinkingChoice`，整轮 agent 循环共用一份
请求策略）。三态语义与线上格式按模型能力类（`ThinkingCapability`）分派，
仅作用于 Anthropic Messages 协议路径（HTTP）：

| 能力类 | 模型/后端 | `默认`（现状保留） | `深度` | `快速` |
|---|---|---|---|---|
| Toggle | GLM-5 / GLM-4.5（智谱 Anthropic 兼容端点） | `{"type":"disabled"}`（**GLM Flash 快速默认**；省略键时服务端默认开思考） | `{"type":"enabled"}`（无 budget——其代理忽略 budget_tokens） | `{"type":"disabled"}` |
| Budgeted | claude-3-7 / sonnet-4 / opus-4 | `{"type":"enabled","budget_tokens":2048}`（保持 CAD 工具环 ~25-40s 预算） | 同左 | 省略整个 `thinking` 键（其契约缺省即关；无可靠 "disabled" 类型可发） |
| Unsupported | 纯文本模型、OpenAI 兼容端点、本机 CLI 后端 | 无 `thinking` 键 | 防御性忽略（仍无键） | 无键 |

- **回放策略**：仅在 `thinkingReplayActive()`（Enabled ∧ Budgeted）时把历史
  thinking 块回放进 assistant 消息——Anthropic 多轮工具环要求回显；GLM 代理
  每轮重新生成推理不收回显，关思考时提供商会拒绝/忽略历史思考块。
- **max_tokens 分档**：16384 为所有档位的统一上限（默认/快速、Flash 与其他
  模型的深度、Claude 的深度都保持它，守住 CAD 工具环延迟包络）。唯一例外是
  已验证的 **GLM-5.4 深度建模档**：Anthropic 兼容端点上其代理把 max_tokens
  消耗在无界思考里，16k 会在 `stop_reason=max_tokens` 处截断深度回合，因此
  glm-5.4（非 flash 命名）显式选"深度"时提升到 **32768**；`glm-5.4-flash`
  等带 flash 命名的变体与默认/快速档不提升。
- **明确不支持状态**：Unsupported 时 `AiViewModel.thinkingSupported` 为
  false，输入区按钮禁用并显示"思考：不支持"（含解释 tooltip），而不是渲染
  一个无效开关；`thinkingPolicyChanged` 随模型/协议重配置刷新。
- **零持久化**：选择是会话内粘性状态，不写入偏好设置；`ModelDefault` 下行
  为与旧版逐家族策略完全一致（已有 GLM/Claude/纯文本序列化断言不变）。
- 回归锚点：`AppToolTests::anthropicMultiTurnReplaysThinkingBlocksInHistory`
  新增 (d) GLM×深度（enabled 无预算、不回放）、(e) Claude×快速（省略键、
  不回放）、(f) GLM-5.4×深度（max_tokens=32768）、(g) GLM-5.4 默认与快速
  （保持 disabled + 16384）、(h) glm-5.4-flash×深度（flash 命名不进 32k 档）
  五段；`perRequestThinkingChoiceAndUnsupportedState` 锁能力分类、协议/CLI
  门控、max_tokens 分档与 AiViewModel 字符串面（"auto"/"deep"/"fast"，未知
  值回退 auto）。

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
