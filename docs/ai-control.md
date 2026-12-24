# AI 助手（AI Control）— OWzx-only 决策与实现说明

> 决策性质：**OWzx-only 功能**。上游 OrcaSlicer 没有等价行为，本文即
> `.codex/rules/source-truth-migration.md` 要求的"显式记录为 OWzx-only 决策"。
> 架构演进（2026-12-01，Phase F）：已全面升级为**纯 C++ 进程内原生 AI 运行时（`NativeAiAgentRuntime`）+ 纯原生 QtQuick 聊天侧栏（`ChatSidebar.qml`）**，彻底退役了原 Python/Claude-Agent-SDK sidecar（~350MB）与 `WebEngineView`/`QWebChannel` 聊天页；支持 Anthropic 兼容端点（智谱 GLM / Claude）与 OpenAI 兼容端点，零外部运行时依赖。外部 MCP 客户端（Claude Code / Cursor）仍可通过本地 `McpHttpServer` 复用同一套工具注册表。

## 用参考图创建参数化模型

在 AI 助手中选择「添加建模参考图」，也可以把本机图片拖进输入框，或用系统粘贴快捷键加入截图。一次可选 1–4 张，单个文件最多 20 MB。建议裁去手机截图中的大块黑边，补充正面、侧面等视角，在文字里写明用途、关键尺寸和需要调节的参数。例如「按这张图做一个双面收纳盒，宽 80 mm，壁厚 2.8 mm，宽度和壁厚可调」。

- 选择已登录的 Codex CLI 和支持图片的 GPT 模型，或选择支持图片和工具调用的 OpenAI 兼容 Chat Completions 或 Anthropic 兼容 Messages 服务。也可用本机提供相同接口的视觉模型。内置 Ollama 任务模式、Claude CLI 和 AGY CLI 不接收此类图片。HTTP 接口是否接受图片取决于具体模型，拒收时会报错，不会自动改发纯文字。
- Codex CLI 沿用本机登录，不需要在烬切另填 API Key。点击发送后，Codex 会将图片交给所选模型处理，可能消耗账户额度。烬切在独立临时目录准备 PNG 附件，使用只读、临时会话和 High 推理档，通过结构化回复接收建模脚本。脚本只交给烬切的 CAD 沙箱运行。普通文字聊天的 CLI 参数不变。
- 检查缩略图、模型和接入方式后点击「发送参考图」。按回车不会发送附件。「照片排障」仍用于分析打印缺陷。图片在本机按方向解码并移除文件元数据，最长边不超过 1536 像素，编码后合计最多 12 MiB。图片里可见的文字和个人信息仍会发送，使用在线服务前请自行遮挡。
- 本轮调用建模工具时，后续请求会再次携带参考图，供模型对照生成的四视图。源图不写入对话历史，不自动附在下一轮。修改模型配置、清空对话或关闭 AI 会清除待发送的图片。
- 带图轮次只允许新建参数化 CAD。生成结果先以预览卡显示，确认后放入原盘或新盘，再用参数面板调整。单张图片无法确定真实尺寸、背面或内部结构。模型的推断、配色、细节和可打印性都需要复核。

### 参考图建模验收

`AppToolTests codexReferenceAttachments` 覆盖两张图片的顺序、停止、迟到响应、损坏图片和普通文字下一轮。`QmlInteractiveUiTests aiCodexReferenceModeling` 默认使用测试回复，有 build123d 环境时还会检查建模完成后的四视图、确认放置和参数保留。

仅在有图片发送授权时做在线验证。显式选择 `aiCodexReferenceModeling` 单项，设 `OWZX_REFERENCE_LIVE_CODEX=1`，将 `OWZX_REFERENCE_IMAGE` 指向单张本机图片、`OWZX_REFERENCE_OUTPUT` 指向独立空目录，长任务设置 `QTEST_FUNCTION_TIMEOUT=1300000`。这会调用已登录的 Codex，在一次建模中可能多次提交原图和模型视图，使用 GPT-6.3 Astra High。输出含截图和模型，仅供本机核对。使用新的隔离测试配置，不要把用户图片或生成结果提交到仓库。

## 模型来源与首次使用

「偏好设置 → AI 助手」默认关闭。启用后在「模型来源」选择服务，保存偏好后下次启动沿用该选择。

- **云端或自定义服务**。选择服务商预设或指定兼容协议，填写端点、模型名和自己的 API Key。也可以继续使用原有的本机 CLI 或自行维护的 HTTP 服务。云端选项不会触发本地模型下载。
- **本地模型（按需下载）**。Apple 芯片 Mac 可选择 Qwen2.5-Coder 1.5B（约 986 MB）或 7B（约 4.68 GB）。进入此模式先检查本机已有文件和 Ollama 服务，只有点击下载才会获取模型。缺少运行组件时，另需下载约 195 MB 的 Ollama，安装后约占 600 MB。下载中可取消，下次可继续。点击「移除模型」并确认后会立即删除烬切管理的该型号文件或下载片段，保留其他型号、运行组件、CAD 依赖和已有 Ollama 的文件。下载和移除独立于偏好设置的保存和取消。
- **本地助手**。默认可提问、调用工具、建模、调整场景和切片。读取工程信息无需确认，修改前会显示确认卡。Qwen2.5-Coder 只接收文字，不支持看图标关节、视觉评审或照片排障。使用本地模型时没有云端回退，切换来源会清空当前会话并取消旧请求。原先配置的云端地址、密钥和模型名会保留。
- **参数化建模**。推荐选择 7B。可直接在本地助手输入建模要求，或选择专用「参数化建模」模式生成精密零件。首次缺少环境时可确认下载 Python 与 build123d，安装后约占 600 MB。安装过程中需要额外的临时空间，完成后 uv 释放临时缓存。专用模式每次使用当前描述，请输入完整零件尺寸。生成后用参数滑块调整尺寸，切片前复核几何和打印方向。若只需对话，可跳过引擎安装。

### 从聊天框开始操作

| 在聊天框输入 | 后续操作 |
|---|---|
| 做一个外径 40 mm、内径 16 mm、厚 4 mm 的垫圈 | 查看几何与尺寸，按需确认放置 |
| 将选中的模型绕 Z 轴旋转 30 度，然后切片 | 核对目标并查看切片预览 |
| 让这个手办抬起左手 | 选中普通实体，进入手臂姿态，标出关节并预览 |
| 把圈内表面凸起 1 毫米 | 在局部重塑中圈选目标，生成预览 |
| 把手里的剑换成扇子 | 选择部件或圈选替换范围，生成预览 |
| 用一张照片重建这个配件 | 选择本机 PNG 或 JPEG，核对重建形状 |

聊天工具 `open_vibe_editor` 只打开选中普通网格的编辑器，带入操作模式与描述。每次进入默认关闭分享视图，修改在点击「应用」后生效。识别结果取决于模型，若模型选错任务，请取消并补充描述。已有参数化对象可直接要求修改参数。

Apple 芯片 Mac 会检查所需引擎。缺少组件时会显示内容和预计占用，点击「下载并安装」后在后台准备，成功后继续当前任务。取消或切换目标会阻止旧任务落入新工程。云端和本地建模共用此流程。Windows 仍禁用 CAD 脚本执行。

### 切片参数推荐

在聊天框输入「给当前盘推荐更结实的切片参数」。也可以指定速度、外观或悬垂处理。助手选择目标，应用按当前盘查内置预设表，并用切片医生的网格检查判断是否建议自动支撑或 ABS 外沿。几何无法评估时，相应风险显示为未知。

试点覆盖 Creality K1C 0.4 mm 喷嘴、纹理 PEI 板和单槽 Generic PLA、PETG、ABS、TPU K1C 预设。速度目标采用 0.24 mm Draft，TPU 保持 0.20 mm 标准速度。外观目标采用 0.12 mm Fine，强度目标在标准工艺上加一圈墙。推荐引用的温度、流量和回抽来自预设表，用户的实际工程设置保留。查询只提供建议，修改参数仍使用应用的确认流程。

参数表来自事项 314 的离线实切，版本和来源记录在应用资源中。试点覆盖参数回写与刀路生成，实际打印的外观、强度和附着效果尚待验证。

### 本地文件与实现约束

- `LocalAiStore` 把模型下载到 `QStandardPaths::AppLocalDataLocation/local-ai/models-<tag>`。模型清单固定为 [Ollama 1.5B](https://registry.ollama.ai/v2/library/qwen2.5-coder/manifests/1.5b) 和 [7B](https://registry.ollama.ai/v2/library/qwen2.5-coder/manifests/7b) 的已审版本。分段请求保持连续前缀，续传会重新计算已有内容的摘要。每层 SHA-256 匹配后才提交清单。应用代码只含清单及校验信息，模型文件和可选工具均不进入应用包或 Git。
- `LocalAiViewModel` 仅复用本机 `127.0.0.1:11434` 中名称与清单摘要均匹配、没有远端标识的模型。私有实例使用独立回环端口、模型目录及 `OLLAMA_NO_CLOUD=1`。切换或退出仅终止应用启动的服务。缺少本机命令时，Mac 从官方发布页下载 [Ollama 0.40.25](https://github.com/ollama/ollama/releases/tag/v0.40.25)。Apple 芯片 Mac 安装 CAD 引擎时如无 uv，会下载 [uv 0.13.8](https://github.com/astral-sh/uv/releases/tag/0.13.8)。这两个归档均按预置长度和 SHA-256 校验。
- Python 3.12 独立解释器与 build123d 0.14.0 环境由 uv 安装在 `local-ai/python` 和 `local-ai/cad`。已有 CAD 配置先做实测。沙箱自检构造临时小立方体，不写入工程。显式 `OWZX_CAD_PYTHON` 仍优先，若该路径指向无法在沙箱内启动的系统包装器，请调整此环境变量后重新检测。
- `NativeAiAgentRuntime` 通过回环地址的 [Ollama chat API](https://docs.ollama.com/api/chat) 发送本地请求，不传云端凭据，不走代理或跟随重定向。本地助手先从已注册工具名或文本回复中选择，再按对应工具的参数结构生成和校验输入。执行与确认复用应用工具注册表。专用参数化建模模式只接受名称和脚本组成的[结构化结果](https://docs.ollama.com/capabilities/structured-outputs)，由 `cad_build_parametric` 走已有工具策略和进程隔离。专用模式不会调用其他工具。
- `local-ai/three` 包含 Node.js 24.14.0、Three.js 0.187.0 和 Manifold3D 4.0.0。应用核对下载大小和 SHA-256，解包后运行模块自检。图片重建使用[独立 TripoSR 环境](vibe-reconstruction.md)，不需要向聊天模型上传图片。
- 默认 CTest 的 `LocalAiTests` 使用临时目录和回环服务覆盖下载、取消、校验、凭据和协议。真实网络与推理测试需显式设置 `OWZX_LOCAL_AI_TEST_DIR` 为专用绝对路径。设置 `OWZX_LOCAL_AI_TEST_MODEL=qwen2.5-coder:7b` 运行 `LocalAiTests transfer` 可下载大模型，另设 `OWZX_LOCAL_AI_TEST_CAD=1` 可安装建模环境。在同一专用目录下运行离屏 `QmlInteractiveUiTests optionalLocalAiAndCloud` 可验证真实生成、几何、对话和切换。设置 `OWZX_LOCAL_AI_TEST_EN=1` 可验证英语请求。没有这些变量时测试不下载模型。

## Vibe 3D 创作模式

在准备页选中一个对象，右键对象或部件，选择 **Vibe 3D**。启用 AI 助手后，也可从侧栏标题区进入。普通聊天不会自动替换部件。工作区有正面、轴测、顶部和右侧四个对比视角。编辑时按住右键拖动可旋转到任意水平方向，俯仰限制在 ±85°。旋转在后台渲染，画面与深度一同更新。绿色标出目标，切换部件会清除当前草稿。离线编辑无需启用 AI。

### 圈选重塑

按住鼠标左键拖出轮廓，金色标示第一层可见表面。切换编辑视角会清空圈选。凸起、内凹、向上及向下提拉支持 0.1 至 10 mm。凸起朝向相机，上下方向以当前画面为准。平滑控制局部表面的起伏，扭转与弯曲以选区加权中心为轴心，支持正反方向，最大 45°。边界逐渐回落到零。这些操作针对可见顶点，不会推断关节和骨骼。选区太小、翻面或产生自交时会拒绝重塑。

打开部件后，本机先检查局部编辑所用的网格。对近乎共面的局部折回，只在副本上替换三角形的公共对角线，保留全部顶点。修复前后的局部表面偏差须在网格坐标的 0.01 mm 内，体积变化不超过 0.01%，且修复后仍须是无自交的封闭实体。预览会标明修复，应用时才与本次修改一起写入工程，撤销会恢复原件。如果无法安全修复，局部重塑、分件和姿态会停止。多实体对象仍可用合格的完整配件替换该部件。

### 替换和单图重建

多实体对象可以选择已有部件，载入单个封闭的 STL 配件，或用文字生成配件。两种输入都以毫米为单位。预览时可以查看定位方式，继续创作或从历史中选回候选时沿用该版本的定位。

- **原坐标** 适合已配准的配件。按目标部件的局部 XYZ 直接使用配件顶点，包括负的 Z 坐标。文字生成会向模型提供原件包围盒中心和已知连接点，生成件不会被平移到打印板。普通参数化 CAD 的落盘规则保持不变。
- **中心对齐** 平移配件，让新旧包围盒的中心重合。原坐标和中心对齐都需要手动检查连接。
- **智能连接** 根据原件和主体的主要交叠估计握点，平移新配件的握端，保留方向和大小。

应用后所有实例沿用各自的打印和装配变换。用原坐标替换过的部件会在 OWzx 保存的 3MF 中保留局部坐标系，重开后可以继续使用同一组坐标。旧工程和外部软件保存的无标记部件仍按原有方式导入，请先在预览中确认位置。圈选替换还要求配件覆盖选定的连接位置并能与保留部分可靠融合。

单体可以用 **圈选替换** 标出希望移除的附属部分。算法根据面邻接和三个局部坐标轴上的截面寻找小壳体或窄颈，用实体布尔运算封口和融合。仅支持边界和朝向明确、体积较小的附属部分。遇到跨壳体、多个可能连接处、交叠过多或接触不足时停止。圈选不等同于自动识别任意模型中的手或配件。

也可在 **圈选替换** 下描述要移除和保留的部位。例如“只取右上方夹爪，从细腕中部切开，保留下方持剑的手臂”。勾选 **允许发送模型视图**，点击 **AI 识别部件**。模型提供目标点、保护点和一至两条截线，本机用深度、截面和网格连通性确定实际部件。切换固定视角查看金色区域，核对后再载入或生成配件。若选区有误，清除选区后重新描述。识别本身不修改工程。多处粘连、遮挡和不明确的截面可能使识别失败。

选择白底或透明背景的配件图片后，首次使用可按提示安装[本地 TripoSR 运行环境](vibe-reconstruction.md)。模型在本机预测形状，以原件最长边确定比例。单图的背面和尺寸细节需要人工核对。运行环境和模型权重单独安装。

### 手臂姿态

选择能看清整条手臂的视角，进入 **手臂姿态**。依次点击肩、肘、腕、期望腕部到达的位置，双臂各标一组。也可输入动作描述，允许发送视图后点击 **AI 标记关节**。拖动标记校正位置，用 **朝向镜头** 调整腕部相对原位的深度，正值朝向相机，数值以当前图宽的百分比表示。

手工标记的双臂共用一个深度滑块。AI 同时标记两条手臂时，按图上编号 **1–4** 和 **5–8** 分别调整。两个数值相同时也可独立编辑。撤回再补标第二条手臂的目标点会保留其深度。撤完第二组后重新手工标记，两臂恢复共用第一组的深度。切换编辑视角会清除标记和深度。

点击 **预览姿态**，从正面、顶部和侧面检查肘部曲线、手部间距和穿插，再决定是否应用。模型会收到所选方形视图的毫米跨度。本机根据两段臂长求解目标，带动手臂背面。拳头后方有披风等遮挡层时，只有前后层分离、前臂和变形区域都能确认唯一连接时才尝试移动可见一层。手臂与身体贴合、关节被遮挡、目标超出臂长或变形会产生翻面和自交时，可能无法生成。该模式未提供手指骨骼、全身动作或衣物模拟。

### 文字创作与确认

在 AI 偏好设置选择兼容 OpenAI 或 Anthropic 的 HTTP 模型，或选择已登录的本地 Codex CLI。Vibe 3D 的 Codex 路径默认使用 High 推理。选择 `gpt-6.3-astra` 后可勾选 **使用 Max 推理**，模型名旁会显示当前档位。任务执行中不能切换，变更模型配置后恢复 High。Codex 在临时目录内使用只读沙箱，不提供应用工具。每次请求最多等待 15 分钟。超时后会提示工程未改动，不会自动重发。可随时点 **停止**。Claude CLI 与 Antigravity CLI 未接入此模式。普通聊天保持原有设置。

- 输入描述并点击生成。文字请求包含模型指令、本次描述、所选分支近期指令、目标尺寸及适用的连接信息。重塑请求返回受限的操作和幅度，替换请求返回部件名与 Three.js 脚本，通过本机受限运行器构建。只有通过预览和目标身份检查的结果才能应用。
- **允许发送模型视图** 默认关闭。勾选后，将向所选模型发送渲染视图，如有选区则附加掩码与相对深度，微调时还会发送所选候选视图。原始工程文件与聊天记录不会附加。切换目标或后端时清除授权。模型需要能处理这些图像。
- **AI 评审并按需修正一次** 在有文字设计记录和视图授权时可用。它发送设计意图、几何测量与前后对照图，按评审结果最多再生成一次，最多产生两次模型调用。评分、评语和连接测量只属于受评版本。修订后若没有复评，新候选会显示尚未评审。切回原版本可查看原评语。更改仍需手动采纳。
- **自动优化** 默认最多两轮评审和一次修订，共三次请求。勾选 **允许第三轮评审** 后最多五次请求。比较候选时先看装配风险，再看模型评分。通过要求模型明确接纳、至少 85 分、无待处理问题，且本地检查未发现装配风险。重复网格、重复建议、检查不完整或质量退步会提前停止，保留较佳版本供手动选择。保留某个版本并不表示它已通过评审。
- 可回看和继续修改历史候选。每个候选都相对于初始网格生成，沿用选中版本的指令，历史最多保留六个版本，密集网格会提前淘汰旧版本。停止后迟到回调无效。放弃当前预览可从历史中找回，关闭工作区则清空会话。应用更新所有实例，支持一步撤销及重做。工程保存最终网格和部件结构，草稿和脚本不随 3MF 保存。

带涂装、纹理 UV、文字或 SVG 的目标、切割对象及绑定参数化 CAD 记录的对象不参与编辑。预览展示对象局部装配关系，未包括盘面、修改器或实例变换。应用前检查接触位置和方向，切片后检查薄壁和支撑。生成或模型评审通过不能证明实际打印强度。

### 开发回归

- `VibeSemanticTests`、`VibePoseTests`、`VibeVisionTests` 分别覆盖截面与保护区、关节变形、评审与退化停止。指定尚不存在的绝对输出路径 `OWZX_VIBE_SEGMENT_FIXTURE` 运行 `VibeSemanticTests angledWrist`，或用 `OWZX_VIBE_POSE_FIXTURE` 运行 `VibePoseTests doubleArm`，可导出两种合成 STL。
- 给下述窗口测试指定 `OWZX_VIBE_GUIDED_CASE=segment` 或 `pose` 和对应的 `OWZX_VIBE_GUIDED_STL`。只接受已登记摘要的合成件。测试通过隔离设置配置后端，点击输入框并提交中文输入法事件，核对文本及视图授权门控，再点击识别或标记。默认使用注入回复。显式设置 `OWZX_VIBE_LIVE_ASTRA=1` 会使用本机已登录的 Codex CLI 调用在线 Astra，默认 High。另设 `OWZX_VIBE_MAX=1` 会点击 Max 开关并核对档位。在线请求消耗额度并发送测试视图，须先获授权。姿态测试可再设 `OWZX_VIBE_LIVE_REVIEW=1` 点击自动优化，设置 `OWZX_VIBE_OUTPUT` 保存和重开工程。
- F 版熊猫的在线窗口实验要求 `OWZX_VIBE_LIVE_ASTRA=1` 和 `OWZX_VIBE_FIXTURE` 指向原始演示工程所在目录，测试会先核对 `F-Panda.3mf` 摘要。`OWZX_VIBE_GUIDED_CASE` 可选 `panda-segment`（区分剑刃与护手）、`panda-pose`（抬起空拳）或 `panda-fan`（整剑换成折扇）。前两项也可去掉所有在线开关，用 `OWZX_VIBE_REPLAY=1` 离线重放固定输入。换扇默认要求竹叶浮雕、扇骨、扇钉和折痕，可附加 `OWZX_VIBE_COMPACT_FAN=1` 单独试简洁版。启用 `OWZX_VIBE_LIVE_REVIEW=1` 时，简洁版点击一次评审并按需修正，常规版点击自动优化，含首次生成最多四次请求。每轮使用全新的 `OWZX_UI_SHOTS_DIR` 和 `OWZX_VIBE_OUTPUT`，核对日志、版本及 3MF 后另行切片。失败用例保留真实失败，不计入离线回归结果。
- `QT_QPA_PLATFORM=offscreen build/VibeGeometryTests` 覆盖可见性、亚像素遮挡、局部变形、输入与输出自交、主连接位置。可另设 `OWZX_VIBE_DENSE_STL` 为重采样的 F 版主体，`OWZX_VIBE_SELF_INTERSECTING_STL` 为有自交的原始 F 版主体，两者均需使用对应方向和尺寸的本地夹具。原件局部修复回归将 `OWZX_VIBE_REPAIR_BODY`、`OWZX_VIBE_REPAIR_SWORD` 指向 F 原始身体及剑的局部坐标 STL，分别核对改接 8 面、2 面和顶点不变。将 `OWZX_VIBE_POSE_SOURCE` 指向相同身体 STL 的绝对路径，运行 `VibePoseTests` 核对位移与未动区域。
- `QT_QPA_PLATFORM=offscreen build/QmlInteractiveUiTests vibePlacement` 检查偏心配件的三种定位、圈选替换、历史版本、撤销重做、工程切换及两次重开后再替换。另按标准 3MF 的顶点、组件和实例变换核对世界坐标。macOS 的文字生成行注入本地固定回复，使用真实 Three.js 运行器，需预先安装 Node.js 并运行 `bash scripts/cad/setup_threejs_sandbox.sh`。这些用例不连接在线模型。
- `QT_QPA_PLATFORM=offscreen build/QmlInteractiveUiTests vibePartReplacement` 通过真实窗口事件检查单体圈选、分件替换、预览、取消、应用、撤销重做、3MF 保存重开和切工程失效。设置 `OWZX_VIBE_TEST_SANDBOX=1` 注入固定模型回复并执行真实 Three.js 沙箱，全程不连接在线模型。用 `OWZX_VIBE_MATRIX=1` 和 `OWZX_UI_SHOTS_DIR` 捕获 1100 × 720 六语深浅主题。设置 `OWZX_VIBE_SCULPT_OUTPUT` 可保留重塑工程。
- 单独将 `OWZX_VIBE_FIXTURE` 指向包含 `F-Panda.3mf` 与 `Bamboo Fan.stl` 的目录，测试平移至远处的扇子能否通过智能连接替换原剑。设置 `OWZX_VIBE_OUTPUT` 可保留换扇工程。两个工程输出路径均须尚不存在。
- 在未设置 `OWZX_VIBE_FIXTURE` 时，`OWZX_VIBE_RECONSTRUCT_IMAGE` 可指定白底或透明背景的本地配件图片，用已安装的 TripoSR 运行重建和取消。
- **单独授权的换扇服务回归**。不设 `OWZX_VIBE_GUIDED_CASE`。仅对固定摘要的 F 版示例启用 `OWZX_VIBE_LIVE_ASTRA=1`，指定上述夹具目录和全新的工程输出路径，关闭 `OWZX_VIBE_TEST_SANDBOX`。测试会通过 Codex CLI 调用一次 GPT-6.3 Astra High，发送示例视图、尺寸、握点和设计要求，可能消耗额度。`OWZX_VIBE_LIVE_REVIEW=1` 再请求评审和至多一次修正。`OWZX_VIBE_REFINE_FAN=1` 则从指定摘要的首版折扇继续创作，额外发送其四张预览。每次 Codex 调用限时 900 秒。设置 `OWZX_VIBE_LIVE_ASTRA=1` 时 QtTest 默认总时限为 4000 秒，显式设置的 `QTEST_FUNCTION_TIMEOUT`（毫秒）仍优先。日常测试无须这些开关。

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

- **工具授权**。聊天确认卡和外部 MCP 请求共享 `AppToolRegistry::requiresConfirmation`。应用将每次批准绑定到当次请求及其目标。外部请求只能由一个可见主窗口接收并显示确认框，只有该窗口能答复。窗口隐藏、销毁、请求方断开或目标变化都会取消授权。没有窗口接收时立即拒绝，重新显示窗口不会恢复旧请求。工程文件替换另需用户核对具体目标。
- **工具分类**。`readOnlyHint` 只标记查询。普通写入和取消任务也会改变状态。`destructiveHint` 按操作中风险最高的变体标记。打印控制仅停止需要确认，局域网运动和温控等操作也需要确认。
- **停止与异步交付**。取消聊天或断开 MCP 请求会撤销对应的异步写入权限。即使 CAD 子进程稍后才完成，也不得导入、暂存、替换网格或创建撤销项。
- **上下文获取**：模型按需调用 `get_app_state` / `list_config_keys` / `get_scene` 等查询工具，并内置历史截断（`kMaxHistoryMessages = 40`）与步数熔断（`kMaxAgentTurns = 24`）。
- **外部 MCP 兼容**：`McpHttpServer` 仍保留并共享同一 `AppToolRegistry`；若端口被占用，仅提示告警而不阻塞应用内原生 AI 助手运行。

## 工具面（AppToolRegistry）

外部客户端的连接步骤与工具权限见 [MCP 接入指南](mcp-quickstart.md)。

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
  `reset_scoped_option` `get_presets` `get_current_presets` `save_preset`(⚠)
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
- P3 项目/导出：`new_project`(⚠) `open_project`(⚠) `get_project_files`
  `export_model`(⚠) `export_objects_stl`(⚠)。模型与 G-code 工具只允许新建文件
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
  `save_calibration_result` `save_calibration_to_preset`(⚠)
  `set_calibration_params` `reset_calibration_params`(⚠)
- P5 偏好。按 `get_preference` 与 `set_preference` 各自的名称枚举允许访问，写入校验类型和取值范围。`language` 只读。`reset_preferences`(⚠) 仅重置助手可修改的偏好。沿用设置草稿与应用、取消流程。AI 连接、凭据、设备和云端后端、隐私与调试设置均不开放。
- P5 通知/杂项：`get_notifications` `dismiss_notification`
  `import_downloaded_model` `get_system_info` `check_updates`
- P5 云（需 HomeViewModel）：`get_cloud_state` `cloud_login`
  `cloud_logout`(⚠) `bind_cloud_device` `unbind_cloud_device`(⚠)
  `sync_cloud_presets`
- UI 可见控制：`switch_page` `select_object` `toggle_sidebar`
- 全局：`undo` `redo` `save_project`(⚠) `clear_project`(⚠)

依赖注入：AppToolRegistry 构造追加带默认 nullptr 的
Monitor/Preview/Settings/Project/Calibration/Home/AmsMaterials VM——
headless（测试）下这些 VM 类工具不注册而非半注册（AppToolTests
wysiwygGracefulDegradation 断言该契约）；BackendContext 组装点全部注入。

**已知边界（不做）**：涂刷类逐点画（支撑/缝线/MMU 分色的画笔交互）
无法用 JSON 合理表达，仅暴露清除/状态类；诚实禁用的 UI 占位（Auto
Drop 等）不桥接。设备类工具在无设备环境返回结构化 error。

⚠ 表示最具破坏性的变体需要用户确认。运行时以 `tools/list` 和实际操作的授权规则为准。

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

## 聊天控制层部署（已退役 ai_sidecar）

Phase F（2026-12-01）起，聊天控制层内置于主程序 C++ 核心中。本地推理与 CAD 环境可按需安装。
- 不再需要打包或分发 `ai_sidecar/`（节省 ~350MB Python + Node/SDK 运行时体积）；
- 聊天侧栏改为纯原生 QtQuick，不再拉起 Chromium/WebEngine 进程树；
- 原 `AiAgentService`、`AiChatBridge`、`tools/ai_sidecar/`、`src/qml_gui/web/chat/` 与 `scripts/package_ai_sidecar.ps1` 已彻底删除，并由 `QmlUiAuditTests::architectureBoundaryGuards()` 永久防回归。

## 启用与验收

1. 在偏好设置的 AI 助手页打开开关。远程服务需填写 API Key，自管服务请填写实际的端点和模型名，按需下载的本地模型自动配置端点。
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
