# AGENT_QUICKSTART — 外部 AI Agent 接入 EmberSlice

> 面向对象：Claude Code / Cursor 等外部 MCP 客户端，以及需要驱动本切片软件的编码 agent。
> 事实基准：**commit `b659148a`（2026-12-19 核对）**，macOS arm64 / Qt 6.12 构建树。
> 所有端点、端口、协议、工具数与响应形状均取自当前源码并用已构建测试核对，
> 未运行任何构建、桌面应用或外部网络服务，未使用任何用户密钥。
> 决策记录与工具面背景见 [docs/ai-control.md](docs/ai-control.md)（OWzx-only 决策）。

## 0. 30 秒总览

EmberSlice（烬切）是一个 Qt 6.12 原生桌面切片软件，向 AI agent 暴露三个入口：

| 入口 | 形态 | 用途 |
|---|---|---|
| **MCP 服务器**（GUI 进程内） | `POST http://127.0.0.1:27417/mcp`，Bearer Token | 128 个 JSON-Schema 工具，全功能驱动 GUI 应用 |
| **owzx-cli**（无头 CLI） | `build/owzx-cli`（需 `-DBUILD_CLI=ON`） | 无桌面的批量切片/变换/导出，上游 BBS CLI 面 |
| **测试二进制** | `ctest` 注册的套件 | 行为验证；AI/MCP 契约在 `AppToolTests` |

MCP 服务器不在仓库里单独注册为可执行入口——它**运行在 GUI 应用进程内**，
随应用启动而存在。仓库没有 headless MCP 入口（缺口与接入方案见 §7）。

## 1. 可执行入口（已逐一核对）

| 入口 | 路径（本仓库唯一构建目录 `build/`） | 核对方式 |
|---|---|---|
| GUI 应用 | `build/OWzxSlicer.app`（macOS bundle，identifier `com.owzx.OWzxSlicer`） | 存在性核对；本单未启动 |
| 无头 CLI | `build/owzx-cli`（`-DBUILD_CLI=ON` 时构建，CMakeLists.txt:42） | 实跑 `--help`，输出与 `src/cli/CliRunner.cpp` 一致 |
| AI/MCP 契约测试 | `build/AppToolTests`（ctest 名 `AppToolTests`） | 实跑 4 个测试函数全过（§6） |

`owzx-cli` 选项面（实跑 `--help` 核对）：`--load`（可多次）、`--load-settings`、
`--slice`、`--plate`、`--output-dir`、`--quiet`、`--arrange`、`--orient`、
`--cut <axis:pos>`、`--split`、`--assemble`、`--repair`、`--scale-to-fit <x,y,z>`、
`--export-stl`、`--export-3mf <file>`、`--export-slicedata <dir>`、
`--load-slicedata <dir>`、`--export-gcode3mf <dir>`，
外加任意 `--key value` 打印配置覆盖（未知键报错退出）。

## 2. 连接配置（MCP over Streamable HTTP，仅回环）

### 2.1 端点与传输

实现：`src/core/ai/McpHttpServer.cpp`（稳定核心子集，JSON-RPC 2.0）。

| 项 | 值 |
|---|---|
| URL | `http://127.0.0.1:<aiPort>/mcp`，默认端口 **27417**（QSettings 键 `aiPort`） |
| 方法 | 仅 `POST /mcp`；`GET` → 405，其他路径 → 404 |
| 鉴权 | 请求头 `Authorization: Bearer <token>`；错误 token → 401 |
| 防护 | Host/Origin 必须为回环（否则 403，防 DNS rebinding）；请求体上限 4 MiB（超限 413） |
| 连接 | 一请求一连接（响应带 `Connection: close`）；空闲 30 秒被回收 |
| 协议版本 | 回显客户端 `protocolVersion`，缺省 `2025-06-18` |
| serverInfo | `{"name": "owzx-slicer", "version": "1.0"}` |

支持的方法：`initialize`、`tools/list`、`tools/call`、`ping`；
无 `id` 的通知（如 `notifications/initialized`）返回 202 空体。
不实现 `resources/*`、`prompts/*`、`completion`、`logging`、SSE 服务端推送
（`capabilities.tools.listChanged = false`），无会话状态。

### 2.2 Token

- 存放：QSettings（macOS 域 `com.owzx.OWzxSlicer`）分组 `aiControl` 键 `token`，
  值为随机 UUID（`QUuid::WithoutBraces`）。
- 生命周期：**首次成功启动 MCP 服务时惰性铸造**，之后跨重启复用；
  偏好设置的“重置偏好”**不清除**它（独立分组，防 token 轮换断连）。
- 读取：`defaults read com.owzx.OWzxSlicer aiControl`（自行读取，勿写入日志/提交）。
  手动轮换：删除该键后重启应用。

### 2.3 启动前提（关键坑，已在本机核对）

MCP 服务**不是**打开 AI 开关就启动。`BackendContext::applyAiSettings`
（src/qml_gui/BackendContext.cpp:1155 附近）要求三者同时成立：

1. `aiEnabled == true`（偏好设置 AI 助手页开关，QSettings 键 `aiEnabled`）；
2. 内置助手运行时 `configured()`：HTTP 协议需合法端点（非回环端点还需 API Key，
   回环端点可留空）；**CLI 协议免密钥**（见下）；
3. 运行时 `start()` 成功。

任一不成立 → `aiMcp_->stop()`，外部 MCP 客户端连接被拒。
CLI 协议（零密钥满足条件 2 的路径）：偏好设置 `aiProtocol` 置为
`claude-cli` / `codex-cli` / `agy-cli`，用本机已安装且已登录的官方 CLI。
可执行文件解析（`src/core/ai/AiCliAdapter.cpp`）：偏好里“CLI 可执行文件路径”
（`aiBaseUrl` 字段兼任）→ `QStandardPaths` → `/opt/homebrew/bin`、
`/usr/local/bin`、`~/.local/bin`、`/usr/bin`、`/bin`。解析失败时侧栏给出诚实诊断。

### 2.4 副作用与生命周期

- 服务只绑 `127.0.0.1`，不监听外网；端口被占用时**仅告警不阻塞**应用内助手
  （toast：“本地 MCP 控制服务端口被占用…”），第二个应用实例即此情况。
- **每个 `tools/call` 在 GUI 线程同步执行**（复用应用真实 ViewModel/Service）：
  应用忙于长操作时响应排队等待。慢操作是“提交后轮询”语义，不会占住连接：
  `slice_plate` 立即返回 `{"ok":true,"started":true}`，轮询 `get_slice_status`
  至 completed/error；设备动作返回 requested 并指示轮询对应 get_* 工具。
- 工具直接改活场景：载入/删除/改参立即生效且多数可 undo；导出/保存写文件；
  无设备环境下设备类工具返回结构化 error（零假数据契约，不返回虚构设备）。
- 应用退出即服务停止，无独立守护进程。

## 3. 最小可复现连接示例（curl，无用户密钥）

前置（用户操作，本单未执行）：启动应用 → 偏好设置启用 AI 助手 →
配置满足 §2.3（可选用已配置的 `claude-cli`，无需在应用中录入 API Key）→
`TOKEN=$(defaults read com.owzx.OWzxSlicer aiControl | awk -F'"' '/token/{print $2}')`。

三步握手（响应形状已由 `AppToolTests::mcpServerInitializeListAndCall` 锁定）：

```sh
BASE=http://127.0.0.1:27417/mcp
AUTH="Authorization: Bearer $TOKEN"

# 1) initialize
curl -s $BASE -H "$AUTH" -H 'Content-Type: application/json' -d '{
  "jsonrpc":"2.0","id":1,"method":"initialize",
  "params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"my-agent","version":"0"}}}'
# → result: {"protocolVersion":"2025-06-18","capabilities":{"tools":{"listChanged":false}},
#            "serverInfo":{"name":"owzx-slicer","version":"1.0"}}

# 2) initialized 通知（无 id → 202，无响应体）
curl -s -o /dev/null -w '%{http_code}\n' $BASE -H "$AUTH" -H 'Content-Type: application/json' \
  -d '{"jsonrpc":"2.0","method":"notifications/initialized"}'

# 3) 只读调用：读取应用状态
curl -s $BASE -H "$AUTH" -H 'Content-Type: application/json' -d '{
  "jsonrpc":"2.0","id":3,"method":"tools/call",
  "params":{"name":"get_app_state","arguments":{}}}'
# → result.content[0].text 是一段 JSON 信封 {"ok":true,"currentPage":...,"objectCount":...}
#   result.isError == false
```

工具发现与执行：

```sh
# tools/list：128 个工具，每项含 name/description/inputSchema/annotations
curl -s $BASE -H "$AUTH" -d '{"jsonrpc":"2.0","id":2,"method":"tools/list"}'
# 注：MCP 服务器是“一请求一连接”，上述每条 curl 各自建连即可，无需复用会话。
```

错误路由（`mcpServerAuthAndErrorRouting` 锁定）：错误 token 401；
未知 JSON-RPC 方法 → `error.code = -32601`；未知工具名 → `-32602`；
`ping` → 空 `result`。

### Claude Code 接入（由用户自行执行，本单未配置任何系统状态）

```sh
claude mcp add --transport http ember-slice http://127.0.0.1:27417/mcp \
  --header "Authorization: Bearer $TOKEN"
```

其他 MCP 客户端（如 Cursor）：任意支持 Streamable HTTP 传输的配置均可——
URL `http://127.0.0.1:<port>/mcp` + 请求头 `Authorization: Bearer <token>`；
具体配置文件格式以各客户端官方文档为准。

## 4. 工具面（128 个，其中 12 个标注为破坏性）

- 运行时发现：`tools/list`（权威，含每工具 JSON Schema 与 annotations）。
- 离线发现：注册顺序即 wire 顺序——
  `src/core/ai/AppToolRegistry.cpp::buildTools()` 调
  `AiSceneTools.cpp`（57）+ `AiPresetSliceTools.cpp`（68）+ `AiCadTools.cpp`（3）。
- 域分组速览：场景查询/操作、编辑闭环（mesh 修复/简化/布尔/切割/文字/阵列等 27）、
  作用域参数与预设、切片与导出、G-code 预览、多盘操作、设备监控（17）、校准（10）、
  偏好、通知、云同步（6）、参数化 CAD（`cad_build_parametric` / `cad_update_params` /
  `cad_get_parametric_info`）、项目文件与系统工具。
**12 个 `destructiveHint=true` 工具**（全部经源码逐一提取核对）：
`delete_object`、`delete_plate`、`clear_project`、`delete_preset`、`send_print`、
`print_device_file`、`delete_device_file`、`delete_calibration_entry`、
`reset_calibration_params`、`reset_preferences`、`cloud_logout`、`unbind_cloud_device`。

> **安全不对称（务必注意）**：确认卡门禁只存在于**应用内**助手运行时
> （NativeAiAgentRuntime 的 permissionRequested 流程）。
> **MCP 通道的服务端不拦截破坏性工具**——`tools/call` 直接执行
> （McpHttpServer::dispatch → registry_->execute，无 destructive 检查）。
> 外部 MCP 客户端**必须自行**依据 `annotations.destructiveHint` 落实人工确认，
> 否则 `clear_project` 等会立刻生效。当前 `readOnlyHint` 由 `!destructive` 派生，载入文件、改参及其他会变更状态的工具也可能标为 true。客户端应通过工具名和实际语义明确列出允许自动执行的查询。另注意 `print_control` 的注解是
> `destructiveHint=false`，但其 `action=stop` 会取消打印（破坏性体现在描述里）——
> 对待 stop 请按破坏性处理。

无 ViewModel 注入的环境（headless 测试）按契约降级：预览（10）、设备（17）、
校准（10）、偏好（3）、云（6）五族**不注册**而非半注册
（`AppToolTests::wysiwygGracefulDegradation` 锁定）；GUI 应用全量注入，
恒为 128。

## 5. 只读命令速查（已由测试核对）

常用只读查询：`get_app_state`（页面/对象数/选中）、
`get_scene`、`get_plate_info`、`get_slice_status`（轮询切片进度）、
`get_object_info`、`list_config_keys`（含当前值/类型/枚举/范围，支持过滤）、
`get_selection`、`get_presets` / `get_current_presets`、`get_preview_state`、
`get_devices` / `get_device_status`、`get_notifications`、`get_system_info`、
`get_project_files`、`get_cloud_state`、CAD 的 `cad_get_parametric_info`。

典型只读回路：`get_app_state` → `list_config_keys`(filter) →
`get_scoped_option`，全部无副作用、无需确认。

## 6. 本单已核对的证据

| 验证 | 方式 | 结果 |
|---|---|---|
| MCP 握手/tools/list/tools/call | 实跑 `build/AppToolTests mcpServerInitializeListAndCall` | PASS |
| 鉴权与错误路由（401/405/404/403/-32601/-32602） | 实跑 `mcpServerAuthAndErrorRouting` | PASS |
| 每工具 schema 契约 + 16 个核心工具存在性 | 实跑 `toolDefinitionsExposeSchemaForEveryTool` | PASS |
| 只读查询工具回路（app_state/scene/object_info） | 实跑 `appStateSceneObjectInfoRoundTrip` | PASS |
| 工具数 128 / 标注为破坏性 12 | 源码注册计数三重核对（push_back 总数 = true/false 标志总数 = 分族求和 82+46） | 一致 |
| owzx-cli 入口与选项面 | 实跑 `./build/owzx-cli --help` | 与源码一致 |

本单约束下未执行（留待授权）：启动 GUI 应用实测线上 MCP、Claude Code 实连、
`owzx-cli` 实际切片。回环测试覆盖协议与错误路由。实际安装版及外部客户端连接仍待验证。

复跑命令：

```sh
cd build && ./AppToolTests toolDefinitionsExposeSchemaForEveryTool \
  appStateSceneObjectInfoRoundTrip mcpServerInitializeListAndCall mcpServerAuthAndErrorRouting
```

## 7. 已知缺口与接入方案

1. **无 headless MCP 入口**。MCP 服务器只随 GUI 应用启动（§2.3 前提链），
   CI/agent 无法在无桌面环境获得工具面。接入方案：给 `owzx-cli` 加
   `--mcp-server` 模式——复用 `CliRunner` 的服务组装（ProjectService/SliceService/
   ConfigViewModel 已可无头运行，测试已证明）+ 现成 `McpHttpServer` + 空
   `AppToolUiProvider`（UI 族工具按既有契约诚实降级），事件循环用 QCoreApplication。
   改动集中在 src/cli/CliRunner.{h,cpp}，不动 GUI。
2. **MCP 通道无服务端破坏性确认**（§4 安全不对称）。短期：外部客户端按
   annotations 自行门禁（本文档已写明）；中期：可加 QSettings 开关
   （如 `aiControl/requireConfirmation`），对 destructiveHint=true 的 tools/call
   返回需要确认的错误而非直接执行。
3. **协议子集**：无 resources/prompts/completions/SSE 推送/listChanged。
   这是刻意的稳定核心子集（对齐多数客户端的公共交集）；客户端只需
   initialize → tools/list → tools/call 三件事。建议保持，不扩面。
4. **token 无 API 轮换**：只能手动删 QSettings 键后重启。
5. **单实例端口**：第二个实例拿不到端口只告警；多实例驱动需在接入层固定
   不同 `aiPort` 后逐实例连接。

## 8. 相关文件索引

| 层 | 文件 |
|---|---|
| MCP 服务器 | `src/core/ai/McpHttpServer.{h,cpp}` |
| 工具注册表（顺序=wire 契约） | `src/core/ai/AppToolRegistry.{h,cpp}`、`AiSceneTools.cpp`、`AiPresetSliceTools.cpp`、`AiCadTools.cpp` |
| 应用内运行时/确认卡 | `src/core/ai/NativeAiAgentRuntime.{h,cpp}` |
| 组合根接线与启动前提 | `src/qml_gui/BackendContext.cpp`（applyAiSettings） |
| 设置（开关/端口/协议/CLI 路径） | `src/core/viewmodels/SettingsViewModel.{h,cpp}` |
| CLI 协议与可执行解析 | `src/core/ai/AiCliAdapter.{h,cpp}` |
| 无头 CLI | `src/cli/CliRunner.{h,cpp}`、`src/cli/main_cli.cpp` |
| 行为证据 | `tests/AppToolTests.cpp`（mcpServer*/toolDefinitions*/…） |
| 决策记录 | `docs/ai-control.md` |
