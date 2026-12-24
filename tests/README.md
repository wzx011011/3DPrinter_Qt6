# OWzx 行为测试与验证范围

依据[构建规则](../.codex/rules/build-rules.md)选择平台门禁，用[证据约定](../.agents/skills/evidence.md)区分源码、测试和实机。套件数量取自当前注册和执行记录。开发时只构建并运行受影响的测试，阶段交付和发布按[分级验证](../.codex/rules/build-rules.md#verification-by-change)执行。

## 选择能观察故障的边界

| 风险 | 入口和断言 |
|---|---|
| 配置与工程保存 | 从生产入口加载真实输入，检查生效值、类型与单位，保存重开后复核。失败或取消保留原工程。 |
| 异步切片和多盘 | 用真实任务和信号明确插入改参、删除或重排的时点。检查目标盘身份、结果有效性、预览与导出，另验未修改的盘。 |
| QML 操作 | QmlSmokeTests 验证加载与绑定，QmlInteractiveUiTests 从窗口走实际操作。直接调用 ViewModel 只覆盖其自身契约。 |
| 图形 | 相机与几何测试验证数学条件。VisualRegressionTests 对照受控像素基线。真实 GPU 显示需在目标后端取得画面并关联业务状态。 |
| 发布 | 从候选安装包启动并走关键流程，记录平台、二进制版本和外部依赖。 |

## 跨卷导出夹具

在 macOS 隔离测试卷上创建空目录，给 `OWZX_TEST_CROSS_VOLUME_DIR` 传入其绝对路径，再运行 `E2EWorkflowTests::test_export_all_plates_content_failure_and_cross_volume`。该目录须可写，且与两盘切片源文件位于不同设备。用例在目录内创建和回收自己的临时子目录，核对两个完成信号、零失败和两个文件的完整哈希。日志中的 `cross-volume export verified for both plates` 表示已执行此分支。未指定目录时仍运行同卷与错误场景，跨卷记为未测。测试不会遍历用户挂载盘。

用隔离 exFAT 镜像复验时，再运行 `SliceExportSafetyTests crossVolumePublicationKeepsWinnerAndIdentity`。该用例让八个写入者在发布前拿到同名目标，检查大小写别名、获胜文件内容及文件身份。只向可回收的测试卷写入。

## 交互验证边界

准备页的删盘、选取、回盘、撤销和重做见[多盘交互回归清单](plate-interaction-cases.md)。

- 业务逻辑优先用 CLI、服务或 ViewModel。QML 操作默认使用隔离配置和 `QT_QPA_PLATFORM=offscreen`，复用 `QmlInteractiveUiTests` 的生产窗口和已有场景。下例只运行一个离屏场景，不需要解锁桌面。
- 声称“点击通过”时，确认控件可见、启用、尺寸有效，用 `mapToScene` 将命中点映射到所属窗口，通过 `QTest::mouseClick` 发送事件。键盘操作确认焦点并发送按键。等待实际状态、输出或恢复结果，不能只检查事件已发出。按风险覆盖禁用、遮挡或取消。直接调用槽、发射 `clicked`、设置属性或注入文件 URL 只证明对应入口之后的行为。
- 离屏可以验证 Qt 场景内的事件路由，不能证明系统窗口无遮挡。原生面板、Finder 跨进程拖入、系统焦点、Metal 像素与呈现流畅度在真实桌面分项验收。开发期保留这些待验项，阶段集成时按影响合并操作，相关缺陷可提前实测。发布候选仍须验证同版安装包。后台控制原生窗口同样依赖桌面。

```sh
(
  set -e
  cmake --build build --target QmlInteractiveUiTests --parallel
  run="$(mktemp -d "$PWD/build/offscreen-XXXXXX")"
  mkdir -p "$run/home/tmp"
  env HOME="$run/home" CFFIXED_USER_HOME="$run/home" OWZX_ISOLATED_HOME="$run/home" \
    TMPDIR="$run/home/tmp/" QT_QPA_PLATFORM=offscreen OWZX_UI_NATIVE_METAL=0 \
    ./build/QmlInteractiveUiTests topbarImportDialogChainDecodesUrls
)
```

文件框会把隔离目录以外的初始路径重定向到隔离目录。请让 `TMPDIR` 位于 `OWZX_ISOLATED_HOME` 内，避免临时夹具被重定向。全量回归时尽量用短路径，避免单实例测试超出系统的本地套接字路径限制。

在上面的隔离环境中复查页面布局时，另建空的 `"$run/shots"`，给测试进程设置 `OWZX_UI_VISUAL_MATRIX=1 OWZX_UI_SHOTS_DIR="$run/shots"`，用例改为 `viewportToolbarClearsTopbarAndAiSidebar`。测试会切换窗口尺寸、主题、语言和 AI 侧栏，逐个点击几何按钮并核对工具状态。仅在全部截图成功后写入 `manifest.json`。按清单目视检查遮挡、文字截断和对比度，离屏图中的 3D 视口留待 Metal 验证。

| 复查范围 | 行为用例 |
|---|---|
| CAD 记录归属 | `AppToolTests::cad3mfDuplicateNamesBindIndependently` 对同名模型执行真实 3MF 往返和单对象更新。`cadDeletedOriginalRejectsSameNameRebind` 验证删除后同名替代不能接管参数。 |
| 多盘体检 | `AppToolTests::sliceDoctorTwoPlateTaskCoordinatesAndReuse` 核对盘局部坐标、异步报告归属、盘序变化及重切复用。 |
| PA 参数 | `QmlInteractiveUiTests towerDialogValidatesAndStarts:paPattern` 验证键盘和无逐键通知的提交路径。`PaPatternMultiPlateTests` 检查实际刀路和分盘清理。 |
| 笔刷 | `QmlInteractiveUiTests textureDisplacementBrushInput` 检查视口拾取、绘制、擦除、滚轮和跨工具状态。 |

体检专项可在已有 `bench_sphere_5m.stl` 夹具的机器上单独运行。记录派发耗时、5 ms 定时器最长间隔和报告完成时间，独占机器串行比较同一输入。

```sh
OWZX_DOCTOR_BENCH_STL="$PWD/build/perf_models/bench_sphere_5m.stl" QT_QPA_PLATFORM=offscreen \
  ./build/AppToolTests sliceDoctorControllerPreflightCard
```

## 回归用例

- 先按入口、测试名和断言搜索。已有测试能发现故障时直接复用。同一流程仅输入不同，优先增加数据行。缺少关键观察点时补断言。新的行为、失败路径或隔离要求才单列用例。单元、集成和窗口测试各自说明独有风险，避免逐层重复同一断言。
- 维护超大套件时按行为域提取夹具、数据构造和断言。独立场景分到职责明确的测试文件，单独注册时同步 CMake 与适用平台验证清单。迁移前后对照用例、数据行、跳过项与失败反例，验证单跑和整套运行，保留失败诊断。不要靠删除慢用例或放宽断言缩短时间。
- 清理匹配源码片段的行为检查时，先让等效运行时用例捕获原错误，再移除冗余匹配。静态架构约束保留独立检查。实际 G-code、工程内容和协议字段属于可观察产物。

- 先给出能使旧实现失败的输入与可观察结果，再验证修复和反例。明确缺少前置条件、执行失败与超时的区别。用限定时间的状态或信号等待，隔离持久化配置并在失败路径也恢复现场。
- 行为通过运行时断言保护。不可用实现、禁止依赖、资源注册等静态约束可保留结构检查，说明理由。重构触发旧源码字符串断言时先核实真实行为，以等效或更强覆盖替换，禁止简单放宽或删除断言。
- 参考 `QmlSmokeTests::s7MockSurfacesCarryDisclosureToken` 的运行时披露检查。视觉基线维护见[像素测试规范](visual_baseline/README.md)。预期输出变化须说明产品依据并复核差异，不能用自动更新基线代替验收。

## Apple Silicon 隔离复验

在已解锁、可用的测试桌面运行。只操作本次启动的进程，保持原有应用和工程不变。使用 Release 构建，关闭 QML 热重载。每次新建目录，避免把上次的截图或工程当成本轮证据。

```sh
run="$(mktemp -d "$PWD/build/metal-XXXXXX")"
mkdir "$run/home"
env HOME="$run/home" CFFIXED_USER_HOME="$run/home" QT_QPA_PLATFORM=cocoa \
  OWZX_UI_NATIVE_METAL=1 OWZX_RHI_PREVIEW_PERF=1 OWZX_UI_SHOTS_DIR="$run" \
  ./build/QmlInteractiveUiTests layerHeightWarningAdjustsOrKeepsInput printerWizardSavesOffsetGeometry \
  newProjectPresetGuardFlow saveAsBatchRollbackOnSecondTierFailure newProjectPresetRememberReplay \
  previewPlateSwitchRendersActiveResult navigationPreferencesDriveSharedViewport \
  transferPresetAndSaveInsideProjectFromDialogs workflowAndTreeKeyboardAccess \
  wizardVendorSelectionCanBeCancelledAndReopened filamentCreationUsesEachPrinterChoice \
  translatedWorkflowAndAiGuide aiEntrySettingsAndKeyboardReturn paintClippingViewport measureViewportSignalChainRealWindow
```

检查首个可绘制视口的六盘构图、不同盘轨迹和选中框。把日志里的 plate、result、builds、uploads、residentBytes、evictions 与截图对应，重切后要换结果。设备释放、复建及读回见 `PreviewToolpathGeometryTests`。相机的偏移原点和圆床见 `ViewportContextMenuTests::previewReentryFitsPublishedPlateBeforeFirstFrame`。键鼠和原生手势测试使用合成事件。

### 预览密集走线

在上面的隔离环境中运行 `./build/QmlInteractiveUiTests previewDensePathsAcrossScales`。默认生成 96 层曲面与平面栅格。单独点名该用例时，可将 `OWZX_PREVIEW_REPLAY_GCODE` 指向本机 G-code 副本，按外部只读文件回放。核对层数和挤出数，检查缩放、裁层和切换配色时复用同一份几何。

原生 Metal 窗口在 `OWZX_UI_SHOTS_DIR` 下保存整盘、远景、近景、局部层、顶视、耗材配色和局部放大图。比较同一角度的曲面明暗环，切换耗材配色区分内外墙颜色，放大确认走线细节。截图按原始像素查看，缩放图片本身也可能引入条纹。用 `./build/PreviewToolpathGeometryTests gpuBeadLighting_filtersDenseProfiles` 复查正交侧视、透视顶视的实际像素。

### 多盘预览与大文件

用同样的隔离方式运行 `QmlInteractiveUiTests previewNinePlatePressure`。九个盘轮换访问八项缓存，检查每次只发起一次读取、包身份与当前结果匹配。最后打开外部文件，核对挤出数、只读状态和关闭时释放。默认外部文件为 8,192 次挤出。可给独立进程设置 `OWZX_PREVIEW_STRESS_MOVES=3000000` 以超过默认显存缓存预算，记录实际包大小、上传字节和进程峰值内存。大件单独串行运行，避免与构建争用资源。在原生 Metal 窗口中，300 万次挤出使用横纵交替的 300 层栅格。固定相机执行 16 次层范围切换并核对相邻变化、重复抓图、83 与 300 层强制重绘和回访的预览区域。设置 OWZX_UI_SHOTS_DIR 后保留这 37 张区域图。

在上述 300 万段原生用例中加 `OWZX_PREVIEW_INTERACTION=1`，固定画面检查后按旋转、缩放、拖层各运行六秒。另起进程将 `OWZX_PREVIEW_STRESS_MOVES` 设为 8192，指定 `OWZX_INTERACTION_MESH="$PWD/build/perf_models/bench_sphere_5m.stl"`，九盘用例关闭工程后再测模型旋转和缩放。两次均给 QtTest 加 `-maxwarnings 0`，防止截断。日志 `PreviewInteraction` 的 event 为定时器投递时刻，swap 为渲染线程 frameSwapped 时刻，单位为秒，分别按阶段取相邻差。只在同一时钟内作差，不能由此推算显示器呈现时间。

设置 `OWZX_PREVIEW_SPEED_SCRUB=1` 可单独测速度着色与空驶开关。两种速度分别为 20 和 50 mm/s。用例同步改变层范围 30 次，验证整单颜色范围和几何代次保持，关掉空驶后核对上限回到 20。日志 `PreviewSpeedScrub` 为 ViewModel 同步耗时，单位是纳秒，随后另执行原生连续交互。

`preview-pressure` 的 `dispatch_us` 记录请求返回时间，`snapshot_us` 记录匹配盘号和结果号的快照到达时间，`max_heartbeat_gap_us` 是 5 毫秒定时器观测到的最长间隔。原生窗口的 `toolpath_draw_us` 记录目标刀路绘制命令已录制的通知回到 GUI 的时间，不能据此推断 GPU 已完成或显示器已刷新。离屏模式该字段为 -1。配合 `PreviewParserTests ninePlateColdRotationAndSupersession externalRequestLifetime` 检查取消与过期结果，配合 `PreviewToolpathGeometryTests gpuCache_ninePlateRotationAndOversizedJob` 检查缓存淘汰。

## 已复核的行为边界

2026-12-15 在 Apple M6、macOS 27.0、Qt 6.12 Release 下以 `29ec235e` 执行上述 15 个窗口场景（含涂绘裁切像素核对和窄窗口测量工具点击），外加初始化和清理，17 项通过，无跳过。同版离屏运行 29 套全部通过（218.40 秒），Windows 截图对照单独验收。以下测试名可用于定位对应输入、失败分支和断言。

| 范围 | 证据与边界 |
|---|---|
| VIEW-01 | Metal 的 `previewPlateSwitchRendersActiveResult` 从单盘增至六盘，经准备页与预览盘列表切换第 1、6 盘。核对首个可绘制帧、选中盘和轨迹。偏移矩形与圆床用视口投影、平移与旋转断言覆盖。 |
| VIEW-02 | 同轮 A、B 首次各构建 1 次、上传 3 次，返回 A→B→A 每次均为 0 构建、0 上传。A 重切换结果后构建 1 次、上传 3 次、逐出 1 项。两盘条目驻留峰值 2,250,144 字节，仅统计轨迹缓存。设备重建另见 `gpuCache_invalidatesResliceAndReleasesDevice`。 |
| INPUT-01 | 对照上游 `GLCanvas3D.cpp`，`touchpadMovesOnlyWithoutButtonsAndWithOneModifier`、`nativeGesturesRotateAtPlateAndPanAtInitialDepth` 和 `controlPivotSurvivesTouchpadOrbit` 核对 Alt、Shift、组合键、按键状态、旋转中心及平移深度。Metal 窗口验证偏好生效，物理触控板手感未测。 |
| UX-01、UX-02 | `aiEntrySettingsAndKeyboardReturn` 验证无密钥时从设置到 AI 引导、返回和关闭，无外发请求。`workflowAndTreeKeyboardAccess` 核对可访问名称、Tab、方向键、对象树选择和焦点。六语种在 1100×700、1440×900 检查工作流标题和 AI 引导布局，未对所有译文逐句审校。 |
| PRESET-01 | `newProjectPresetGuardFlow`、`saveAsBatchRollbackOnSecondTierFailure`、`newProjectPresetRememberReplay` 从窗口验证工程和预设均有改动时的逐键选择、取消、写盘、失败回滚与记忆重放。 |
| PRESET-02 | `mixedFilamentInsertionRemapsPaintAndPlateMapsThroughUndoAnd3mf` 和 `deletingPrimaryFilamentPromotesPresetAndRestoresEdits` 核对涂装、对象、盘、喷头、撤销和重开。删除首槽后，新首槽保留 224 °C，避免继承已删槽的 209 °C。 |
| PRESET-03 | `printerWizardSavesOffsetGeometry`、`createdPrinterReopensWithOffsetBedAndCompatibleTemplates` 验证偏移床面与打印高度落盘、重开和 G-code。另验向导取消与跨厂商持久化、各机型耗材模板、多喷头层高警告、工程预设隔离与比较传递。按 `Tab.cpp`、`UnsavedChangesDialog.cpp` 在编辑层传递选中参数，显式保存前目标文件不变。 |
| PRESET-05 | `userPrintOverridesSurviveStartupAndSlice` 在隔离配置中保存并选中 K1C 自定义工艺。重建服务时使用真实启动顺序，核对预设名、4 层墙、6 项线宽与圆弧设置在合并配置及 20 mm 方块的 G-code 中均保留，出厂标准仍为 2 层墙。对照上游 `Preset.cpp` 对默认值和用户配置的合并顺序。 |
| SLICE-01 至 03 | `sliceInvalidationRejectsInFlightResult` 覆盖串、并行失效。`test_printable_area_reaches_gcode_in_millimeters` 和 `test_absolute_and_percent_line_widths` 核对坐标与线宽。`sliceAllPreservesActiveCachedResult` 验证再次全部切片保留有效结果。`sliceAllInjectsPresetConfigBeforeFirstSlice` 经编辑器入口锁定第二盘，验证首盘缓存命中时没有忙状态或新任务，失效后会按 0.16 mm 重新切成 125 层。Windows 金样、计时和步骤画像独立判断。 |

### 工程导出与自动恢复

- 对照固定上游 `MainFrame.cpp::can_export_model`。`QmlInteractiveUiTests::batchExportDialogsDecodeUrls` 在尚未切片时点选文件菜单中的模型和 3MF 副本导出，检查含中文、空格、井号和字面百分号的目标路径与最终文件。Windows 文件名以字面 `%3F` 检查重复解码，问号只出现在 URL 解码输入中。
- `projectExportUsesLivePresetsAndWaitsForCompletion` 在手动保存前导出 3MF，重开核对项目内工艺与 0.17 mm 层高，再检查工程页另存和失败回报。`AppToolTests::modelExportReportsDispatchAndActualResult` 区分工具请求已受理与实际写入完成。
- `ViewModelSmokeTests::loadFailureAndCancelAllowReimport` 在两盘工程中导入损坏文件和主动取消，核对原工程的模型、盘、选中项、文档路径与状态指纹。另存后新建工程应清空保存目标，随后导出副本不改变当前工程。
- `ViewModelSmokeTests::projectOnlyPresetsFollowProjectLifetime` 覆盖定时恢复快照中的预设、喷头和体积映射。`projectArchiveFailurePreservesExistingDestination` 在派发时取消，逐字节比较原件并核对临时文件清理。Windows 另测目标文件被锁定时的行为。
- TMPROOT（实机回归 2026-12-21）：进程临时根在启动后被外界删除时，另存为曾报「3MF 保存失败」，补建旧 TMPDIR 才恢复。根因是写侧依赖进程临时目录：payload 默认 `QTemporaryDir` 与上游 `Model::get_backup_path()` 的空绑定回退。现 `runStoreBbs3mf` 在既有 staging 校验后把模型副本的 backup path 绑到该 staging（含无预设保存），qScopeGuard 在保存结束或异常时 `set_backup_path("detach")`，副本析构不再派发 `remove_backup` 重建目录；G-code 后处理副本由 `storeGcode3mf` 在目标父目录按需建独立暂存，生命周期覆盖 publish。`projectSaveAsSurvivesVanishedTempRoot` 在 TMPDIR 指向未创建目录时验证另存成功并重开、内嵌预设不丢、无 `.owzx` 残留、旧临时根不被重建、只读目标目录失败时原件逐字节保留；`projectAsyncSaveAndSnapshotSurviveVanishedTempRoot` 覆盖异步另存（ArchiveTarget publish）与异步恢复快照；`gcode3mfPackingSurvivesVanishedTempRoot` 覆盖共享 G-code 3MF 路径的后处理副本与失败保护。窗口内只重定向环境值并按原始字节恢复，不删除宿主真实临时目录。

### Windows 验收和跨进程隔离

- `scripts/auto_verify_with_vcvars.ps1` 一次构建全部测试目标，依次运行 18 套 Qt 测试，含 E2E。每套核对进程退出、实际通过数、跳过数与结束标识。开发版启动与退出独立检查，任一失败均阻止通过，成功后执行适用的切片门禁。手动工作流在测试失败时仍收集可独立运行的切片、打包和隔离安装证据，作业保持失败，只有通过发布门禁的标签构建才能上传发行包。
- `IsolatedTestProfile.h` 同时隔离 QSettings 和 AppDataLocation 中的 JSON 预设。对照截图前核对未继承其他进程生成的预设名。`singleInstanceGuardForwardsPathsToPrimary` 启动独立子进程，验证启动排队、实时接收、断开和无效帧。
- `editorSinksAcceptDialogUrls` 验证 Unicode 路径、同步与后台导出字节、拒绝写入目录，以及选中对象后导入 SVG 和源文件移除后的撤销重做。`CliTests::testSliceBlock20XY` 分别检查 Klipper 的 `EXCLUDE_OBJECT_*` 与 Marlin 的 `M486` 标签，防止输出本地目录。
- `shellShortcutContextRouting` 从真实相机读取 Ctrl+7 目标、朝向和距离，Ctrl+0 恢复适配。`measureViewportSignalChainRealWindow` 检查宽屏与最小窗口的工具条边界，在窄窗口实际点击末端测量工具并验证读数。
- `presetDefaultsFollowSelectedPrinter` 从空设置启动，再以已保存机型和失效工艺重启，核对默认工艺、耗材与机型的兼容性。K1C 0.4 的厂商配置指定的 Generic PLA 仅列出 0.6、0.8 两款喷嘴，回退应匹配同别名的兼容 PLA。`presetServiceSelectionPersistsAcrossInstances` 另验显式选择。
- `QmlSmokeTests::mainQmlLoads` 排除磁盘上的 OWzx 模块目录后，使用与主程序相同的 `qrc:/qml` 搜索路径加载内嵌 Main。安装检查清除开发环境插件路径，核对系统窗口句柄、首帧、持续显示和正常退出。首帧等待上限 60 秒，随后观察 5 秒。
- `E2EWorkflowTests::test_config_injection_applies_preset_values` 在隔离配置下从 K1C 标准工艺切换到 0.16 mm Optimal，检查真实 G-code 工艺 ID 和 20 mm 方块全部 125 层的 Z 坐标与层高。读取上游 `GCode.cpp` 的换层序列，区分换层标记和内部桥接挤出线的高度。

[Windows Server 2022 验收 b2b7f2f4](https://github.com/wzx011011/3DPrinter_Qt6/actions/runs/49460598794) 的 18 套 Qt 测试有 1,177 项通过、4 项截图失败、0 项跳过。17 套非截图测试全过，包括 58 项 E2E。PRESET-04 的 K1C 0.4 首启组合已核对为 `0.20mm Standard @Creality K1C` 和 `Generic PLA @K1C-all`。开发版首帧 5,412 ms，窗口正常退出。便携 ZIP、Inno Setup 编译、隔离安装、随包 CLI 导出 3MF 并重开切片、安装版窗口验证均通过。无标签和发行上传。整个作业仍失败。

截图取自该次运行的 `build-diagnostics-*`，原始数据见 `windows-verification-*/VisualRegressionTests.verify.txt`。Qt 6.12 软件离屏 1440 × 900，单通道容差 12，预算 0.2%。重点核对工具条状态、预览无数据时隐藏的面板、装配耗材标识和新增校准入口。原金样未替换。

| 页面 | 超差像素 | 占比 | 最大通道差 | 平均绝对差 | aHash 距离 |
|---|---:|---:|---:|---:|---:|
| PreparePage | 92,824 | 7.162% | 255 | 3.569 | 15 |
| PreviewPage | 390,598 | 30.139% | 255 | 21.514 | 64 |
| AssemblePage | 14,481 | 1.117% | 255 | 0.756 | 0 |
| CalibrationPage | 3,179 | 0.245% | 228 | 0.233 | 0 |

[Windows Server 2022 复验 5a1393f5](https://github.com/wzx011011/3DPrinter_Qt6/actions/runs/49477945919) 有 1,179 项通过、4 项截图失败、0 项跳过。60 项 E2E 包括用户工艺重启测试。开发版和隔离安装版分别在 5,128 ms、1,005 ms 出现首帧，均正常关闭。四张实际截图逐字节与上表候选图相同。两个模型的归一化哈希与 `b2b7f2f4` 一致，仍与旧金样不同。两轮三次最小切片耗时分别为 2,803 和 2,682 ms，正确性、效率与分步性能门禁均失败。此次未包含下文的 PRESET-06 至 PRESET-09。

#### K1C 默认配置下的 Windows 验收

以下各轮从独立验收分支手动触发 `tag-build.yml`，使用 `scripts/auto_verify_with_vcvars.ps1` 构建并运行 18 套测试。17 套非截图测试通过，含 ViewModelSmokeTests、E2EWorkflowTests、ServiceSeamTests 和 CliTests。4 项失败均来自 VisualRegressionTests。工作流在此之后单独执行切片回归，保留失败状态。便携包、Inno Setup 安装、安装版 CLI 的 3MF 往返以及开发版和安装版窗口正常退出均已核对。随包默认方块导出为 K1C、标准工艺和 Generic PLA，100 层至 Z=20 mm。

| 提交与运行 | 通过 / 失败 / 跳过 | 开发版 / 安装版首帧 ms | 切片门禁两轮最小值 ms |
|---|---:|---:|---:|
| [dd937aa2](https://github.com/wzx011011/3DPrinter_Qt6/actions/runs/49493439983) | 1,209 / 4 / 0 | 6,172 / 1,073 | 3,773 / 3,760 |
| [898cd125](https://github.com/wzx011011/3DPrinter_Qt6/actions/runs/49499938494) | 1,209 / 4 / 0 | 6,186 / 1,067 | 2,958 / 2,952 |

四页候选 PNG 在上述运行间逐字节一致。下表为各轮 `VisualRegressionTests.verify.txt` 对原金样的测量，配置与前表相同。变更涉及准备页工具条和默认耗材、预览无切片时的提示、装配盘号下的材料标签和新增校准入口。截图使用离屏软件后端，不能评价 D3D11 的 3D 绘制。

| 页面 | 超差像素 | 占比 | 最大通道差 | 平均绝对差 | aHash 距离 |
|---|---:|---:|---:|---:|---:|
| PreparePage | 92,657 | 7.149% | 255 | 3.527 | 15 |
| PreviewPage | 390,590 | 30.138% | 255 | 21.475 | 64 |
| AssemblePage | 14,314 | 1.104% | 255 | 0.715 | 0 |
| CalibrationPage | 3,179 | 0.245% | 228 | 0.233 | 0 |

### 跨平台切片对照

同一提交 `b2b7f2f4`，使用 `scripts/perf/run_slice_gate.ps1` 中两份 STL 和 `--layer_height 0.15`。Windows 从验收产物 `perf_out/slice_gate` 读取，macOS 从同版 CLI 输出读取。用 `python3 tools/gcode_compare.py --summarize file.gcode --report summary.json` 复核。两模型与上轮 Windows `29ec235e` 的归一化结果逐行一致。两平台各模型的层高序列相同，轨迹顺序或起点有差异，归一化哈希不同。

| 输入 | 平台 | 层数 | G1 | G2 + G3 | 运动指令 E 字和 | 文件标注用料 mm |
|---|---|---:|---:|---:|---:|---:|
| sphere_400k | Windows | 334 | 44,583 | 17,724 | 22869.32001 | 22860.12 |
| sphere_400k | macOS | 334 | 44,536 | 17,724 | 22869.31945 | 22860.12 |
| block_20xy | Windows | 134 | 8,927 | 133 | 1207.04085 | 1197.84 |
| block_20xy | macOS | 134 | 8,927 | 133 | 1207.04085 | 1197.84 |

`motion_e_word_sum` 是复核时新增的诊断值，累加 G0 至 G3 的带符号 E 参数，含回抽和启动引线。本次均为 M83。绝对挤出模式下累加 E 坐标没有耗材长度含义。v2 门禁的 `total_e` 沿用原有文本指纹，会漏掉 `E.5`，也会纳入速度或加速度设置等非运动指令。对四份文件逐项验证新增诊断前后的门禁数据一致。

旧金样的球和方块分别有 1,381,757 和 41,160 条 G1，均无圆弧。本轮与旧金样的精确比较失败。托管机切片两轮各三次，最小值 3,817 和 3,787 ms，原 Windows 11 基准为 1,622 ms。步骤耗时也超限。保留失败报告，不据跨机数据判定代码性能变化。

### 命令行默认预设与旧金样

`24677359` 和 `f9be3245` 的 `CliRunner.cpp` 都先按类别独立取预设。两版均按 `Creality.json` 列表加载，忽略不可实例化的模板。核对两次引擎固定版本中各类别首个可实例化条目的兼容列表，得到下列组合。旧金样没有保存实际预设 ID，第一行是按源码和清单推导的结果。

| 引擎 | 打印机 | 工艺适用机型 | 耗材适用机型 |
|---|---|---|---|
| `0a3724ed` | CR-10 Max 0.4 mm | CR-6 SE / Max 0.2 mm | Ender-5 Max 0.4 mm，Generic ABS |
| `40c05129` | CR-10 0.4 mm | K2 Plus 0.2 mm | Ender-5 Max 0.4 mm，Hyper ABS |

2026-12-15 用 `f9be3245` 的 macOS Release CLI 分别对两份门禁输入执行 `--load <STL> --layer_height 0.15 --slice --output-dir <独立目录>`，各实验增加 `--load-settings <JSON>`。用 `tools/gcode_compare.py --summarize` 统计。所有实验球体 334 层、方块 134 层。第一行球体有 17,724 条圆弧，方块有 133 条，其余各行均无圆弧。

| 设置 | 球体 G1 | 方块 G1 |
|---|---:|---:|
| `f9be3245` 默认值 | 44,536 | 8,927 |
| 只关闭圆弧拟合 | 319,973 | 12,119 |
| 再将旧工艺中 8 个以 `line_width` 结尾的参数设为 0.2 mm | 418,861 | 17,201 |
| 再将墙数改为 3 | 455,133 | 16,750 |
| 单独叠加旧版三份配置及各自父级 | 1,380,917 | 40,556 |
| 原 Windows 金样 | 1,381,757 | 41,160 |

最后一次实测按打印机、耗材、工艺顺序合并旧 JSON，每类先父后子，排除描述、兼容性和身份字段，将旧版圆弧开关 `0` 转为 `disabled`。回读确认 CR-10 Max、450 mm 方床、470 mm 高、ABS、首层 0.12 mm、常规层 0.15 mm、线宽 0.2 mm 和 3 层墙。未覆盖的值仍来自当前版本。该实验表明预设变化会显著改变指令数，无法据此将剩余差异归因于单一因素或认定输出等价。原金样与阈值保持不变。

### PRESET-06 命令行出厂配置

从 `5a1393f5` 加入 PRESET-06 后，CLI 以空白配置启动，按 GUI 首启的机型兼容关系选择工艺与耗材。即使用户保存过其他选择，命令行也不读取或改写用户预设。项目中的值覆盖出厂值，`--load-settings` 覆盖项目，显式参数优先级最高。用 `CliTests::factoryDefaultsMatchFirstRun`、`explicitInputsOverrideFactoryDefaults` 和 `E2EWorkflowTests::userPrintOverridesSurviveStartupAndSlice` 分别检查输出、优先级和重启隔离。

2026-12-15 在 macOS 上用上述两份门禁输入各重复切片两次。下表使用完成 PRESET-09 后的 Release CLI，SHA-256 以 `462961334d76` 开头。补齐覆盖预设后另存的优先级后，`c0cfd00550bb` 再次对每个模型各切两次，归一化哈希均与前一版一致。只显式指定常规层高 0.15 mm。每个模型两次的归一化输出逐行一致。K1C 的首层为 0.20 mm，按实际 `;Z:` 序列逐层加 0.15 mm，最后恰好到达模型顶部。方块与球均比旧组合少一层。默认工艺关闭圆弧拟合。

| 输入 | 首层至末层 Z（mm） | 换层数 | G1 | G2 + G3 | 运动指令 E 字和 | 文件标注用料 mm |
|---|---|---:|---:|---:|---:|---:|
| sphere_400k | 0.20 → 50 | 333 | 236,685 | 0 | 23264.16189 | 23265.16 |
| block_20xy | 0.20 → 20 | 133 | 7,619 | 0 | 1204.49446 | 1205.49 |

两轮均使用隔离配置，未生成用户配置文件。球体的归一化 SHA-256 为 `13b9f42e3405beab7dd110f08d4e820abe75d36dff189277e3a4378ddaf10b64`，方块为 `2d22e52d162a36eb8257535a901b85711e3b31faf7df6363e53bc4ed301faee3`。两者首条回抽均为 `G1 E-1 F2700`。保留原 Windows 金样及阈值。

#### K1C 跨平台刀路复核

上述 K1C Windows 运行的两份归一化输出在不同运行间保持一致。方块 SHA-256 为 `5d3c19cf69e1955a7e8fc742ccc5dcaca4f873e1343c1b7fc7915b3fd6bc02ca`，球体为 `17af7610b663f78f96f9034b517fc1d1a2e28b10ebe0d4f22014b725cd200154`。切片门禁的正确性、效率和分步性能均失败。原 Windows 11 性能基准为 1,622 ms，托管机计时不可据此认定同机回退。

| Windows 输入 | 换层数 | G1 | G2 + G3 | 运动指令 E 字和 | 文件标注用料 mm |
|---|---:|---:|---:|---:|---:|
| sphere_400k | 333 | 236,599 | 0 | 23264.16409 | 23265.17 |
| block_20xy | 133 | 7,619 | 0 | 1204.49446 | 1205.49 |

与上文 macOS 文件相比，导出的配置、首条回抽、逐层 Z 序列、打印特征集合及去除 Brim 后各层正挤出线段的 XY 包围盒一致。用 `;Z:` 和 `;TYPE:` 分组，在 M83 模式下累加带 XY 位移的正 E，包含 Brim，排除纯 E 指令。此值与包含回抽的运动指令 E 字和分开统计。将每段起终点排序并按特征保留重复次数，单独核对无向线段差异。

- 方块逐层正挤出量相同，合计 1,205.49446 mm。7 层的移动指令有差异，5 层的无向挤出线段有差异，首处在首层底面填充前的空移。
- 球体首处移动差异在首层内墙前的空移。333 层均有外墙分段差异，200 层正挤出量不同。Windows 和 macOS 合计分别为 23,265.16409 和 23,265.16189 mm，最大单层差为 Z=49.4 mm 时 Windows 多 0.00121 mm。上述证据不能证明两端刀路或实打效果等价。

### PRESET-07 项目参数往返

用同一份方块执行 `--load-settings settings.json --slice --export-3mf saved.3mf`，然后在新进程中只加载 `saved.3mf` 再切片，分别指定空输出目录。对照两份 G-code 及归档的 `Metadata/project_settings.config`。

```json
{
  "filament_settings_id": ["Project PLA"],
  "filament_colour": ["#0732EF"],
  "filament_type": ["PLA"],
  "nozzle_temperature": [217],
  "machine_max_speed_x": [377, 261],
  "reduce_fan_stop_start_freq": [false],
  "enable_pressure_advance": [true]
}
```

修复前，CLI 导出工程时遗漏 JSON 数组。重开后 `5a1393f5` 的喷嘴温度从 217°C 回到 260°C，耗材从 PLA 变成 ABS。应用 PRESET-06 后重开仍回退到 220°C 和默认颜色。另将两个布尔数组传入时，首次切片的配置注释已缺少这两项。验收需检查首次和重开输出均与设置文件一致，包括布尔值 0 和 1。

### PRESET-08 工程预设与 CLI-03 同步失败

在 `Metadata/project_settings.config` 中只保留 `printer_settings_id=Creality CR-10 0.4 nozzle`、`layer_height=0.16` 和 `wall_loops=3`。用 `--load <工程> --arrange --slice` 切片，再在 `--arrange` 前追加 `--load <STL>`。两份输出都应包含 CR-10 机型、Marlin、300 × 300 mm 床面、400 mm 打印高度、0.16 mm 层高和 3 层墙。保存工程时若已显式写入床面和高度，这两个项目值优先。追加模型不得清空工程配置。

另用 `Metadata/process_settings_1.config` 与 `Metadata/filament_settings_1.config` 存放只覆盖部分参数的子预设。检查子预设的层高和温度、同类别父预设的外墙速度和流量比例、项目层覆盖的墙数，并在另存的 3MF 中确认两个内嵌项都还存在。

用 `projectPresetIdsFollowActiveSelectionAndPreserveSlots` 核验同时含 OWzx 本地预设名和上游预设名的工程。对 `dd937aa2` 另存并重开时，命令行指定的打印机名和 JSON 指定的工艺名又变回原 CR-10 预设。原用例只验证了另存前的覆盖。修正后，每个类别先取最高优先级来源的名称，再解析同一来源内的别名及依赖默认值。追加测试在不传覆盖参数的全新 CLI 进程中重开，验证三个类别、耗材空槽和带分号的名称。仅由设置文件指定 CR-10 时也核对 Marlin、300 mm 方床及 400 mm 高度。

无可切片对象时，`SliceService::failSliceStart` 在调用线程直接发送 `sliceFailed`。修复前 `CliRunner::runSlice` 会在收到失败后再进入等待，复现工程 60 秒后仍未退出。验收要求进程正常终止、退出码非零、错误中明确盘号及原因，且没有生成 G-code。超时与崩溃均判失败。

### CLI-04 显式设置校验

用 `--load-settings settings.json --slice --export-3mf saved.3mf` 加载方块。修复前 `layer_heigth`、`layer_height="abc"`、`dont_filter_internal_bridges="enabled"` 和嵌套温度数组都会以成功状态导出默认值。空对象反而触发读取失败。`CliTests::settingsFileRejectsInvalidOverrides` 检查错误参数名、正常非零退出、无 G-code 和 3MF 文件，另检查退化床面和非对象文档。`emptySettingsObjectPreservesDefaults` 用空对象检查 K1C 与 0.2 mm 层高。

在 `898cd125` 上新增五个失败用例。旧解析器会接受 `0.28oops`、标量层高 `0.2,0.3`、回抽数组中的 `abc` 和 `nan`。上游部分数值读取器只解析前缀或静默写入零。现在先按定义检查完整数值、有限性和数组元素，再交给上游解析。命令行旧键 `--perimeter_feed_rate 60` 在映射为 `inner_wall_speed` 后还会被 Qt 当作未知选项，改为一次扫描消耗原始键和值。用 `configOverridesConsumeAliasAndRejectNumericSuffix` 验证无效层高不输出文件，并从有效 G-code 读取内墙速度 60、桥接线宽 100% 与科学记数法输入的层高 0.2。

共用切片服务还需在 `Print::apply` 前执行上游 `DynamicPrintConfig::validate`。设置负层高时旧版在应用参数阶段超过 8 秒仍未退出。`E2EWorkflowTests::invalidHeightsFailBeforePrintApply` 用真实模型检查负层高和首层零高度均只报告一次错误，包含参数名且不产出 G-code。双喷头测试明确指定桥接宽度 0.4 mm，满足 `PrintConfig.cpp` 对 0.4 和 0.6 mm 混合喷嘴的检查。按 100% 计算时取最大直径，允许上限取最小直径。

### CLI-05 3MF 导入后的临时目录

`CliTests::test3mfTemporaryFiles` 用随仓方块生成 3MF，再让多个 CLI 进程依次复用同一临时目录。两组分别验证正常切片和加载工程后读取设置失败。每次退出后，目录树须与开始前一致，预先放置的另一进程的 `lock.txt` 内容也须保持不变。

旧版每次导入留下一个 `orcaslicer_model` 备份目录。上游将最终删除安排在 GUI 回调中。命令行现在为每次启动创建独立的引擎临时目录，在备份线程退出后回收。测试覆盖正常退出和返回错误码，强制终止进程不在此保证内。

### PRESET-09 耗材回抽

在 20 mm 方块上将机器的 `retraction_length` 设为 0.8 mm、`retraction_speed` 设为 40 mm/s。用 `--load-settings` 对照出厂耗材、两个耗材覆盖均为 `["nil"]`、分别为 `["1.3"]` 与 `["37"]` 三种情况。检查首条纯回抽 `G1 E… F…` 的实际负挤出与进给速度（mm/min）。修复前三者均为 `G1 E-.8 F2400`。同一 400k 球体 3MF 对照的第 42 行，官方 OrcaSlicer 2.5.3 按 Generic PLA 覆盖值输出 `G1 E-1 F2700`。该差异会改变实际指令，双端基准须重测。

`CliTests::retractionUsesFilamentOverrides` 检查方块首次切片和保存重开后的指令。三组分别为 `G1 E-1 F2700`、`G1 E-.8 F2400`、`G1 E-1.3 F2220`，机器设置保持 0.8 mm 和 40 mm/s。两平台安装检查同时验证实际首条回抽和耗材参数。

`ServiceSeamTests` 调用上游 `compute_filament_override_value`，检查可空数值、百分比、布尔和枚举向量。修正前非法数字会变成 0，缺值的第二槽沿用第一槽的 1.3 mm。修正后 `[1.3, nil, 0]` 对应实际回抽长度 `[1.3, 0.8, 0]`，回抽速度分别为 37、40、25 mm/s。另检查只设置最后一槽、项目已有完整向量、第二槽含两个喷嘴变体以及非法覆盖不破坏原值。CLI 同时拒绝含无效回抽元素或百分比的设置文件。

### 引擎依赖

`ServiceSeamTests::openVdbEngineMeshRoundTrip` 从固定引擎生成 12 mm 立方体，经 `mesh_to_grid` 和 `grid_to_mesh` 往返。检查活跃体素、三角网格及各轴尺寸误差小于 1 mm。该项只验证 OpenVDB 的实际构建、加载和转换能力，完整 SLA 工作流仍待产品定界。

## macOS 安装包

```sh
set -e
work="$(mktemp -d "$PWD/build/dmg-XXXXXX")"
dmg="$work/EmberSlice-macos-arm64-adhoc.dmg"
bash scripts/package_mac_bundle.sh --adhoc build "$dmg"
root="$work/suite"
python3 -B scripts/verify_mac_bundle.py --mode adhoc "$dmg" --install-to "$root"
# 原生文件框优先进入隔离配置下的 jobs。只向这里复制合成模型。
profile="$(mktemp -d /Users/Shared/OWzx-XXXXXX)"
mkdir -p "$profile/tmp" "$profile/logs" "$profile/jobs" "$profile/config/OWzx"
cp "$root/jobs/input.stl" "$profile/jobs/"
printf '[General]\ncheckUpdates=false\n' > "$profile/config/OWzx/OWzxSlicer.ini"
grep -qx 'checkUpdates=false' "$profile/config/OWzx/OWzxSlicer.ini"
env -i HOME="$profile" CFFIXED_USER_HOME="$profile" OWZX_ISOLATED_HOME="$profile" \
  OWZX_DIAGNOSTIC_DIR="$profile/logs" TMPDIR="$profile/tmp/" PATH=/usr/bin:/bin LANG=zh_CN.UTF-8 \
  "$root/Applications/EmberSlice.app/Contents/MacOS/OWzxSlicer" --allow-multiple-instances --load-model "$profile/jobs/input.stl"
```

用 Orca 操作原生保存框时，按隔离 PID 读取主窗口的最新快照，定位「导出 G-code」sheet。核对输入框、目标目录及无同名文件后，用本次快照中的 Save 或「保存」按钮索引执行一次。检查弹窗关闭、实际输出和外部重开。若出现覆盖提示，取消。若 `truncation.truncated` 为真且看不到按钮，先按 sheet 的当前索引读取子树。若仍被截断，核查各级目录列中的条目数量。`--query` 只筛选已读取的节点，不能以搜索不到 Save 推断弹窗没有焦点。保留原目录和窗口，另用上述独立夹具验证。深目录本身的兼容性需单独记录。验收结束将导出证据归档到本次安装目录，清理本次创建的夹具。

安装脚本从只读挂载的镜像复制应用，校验签名并用随包 CLI 生成和重开 `sample.3mf`。图形验收需另走首启，当前默认组选择 Creality K1C 0.4 nozzle 并核实自动匹配的 Generic PLA @K1C-all。另测兼容性时选择 Creality CR-10 0.4 nozzle 与 CR-PLA @CR-10-all。关闭后用相同环境重开并传入 `"$fixture/jobs/input.stl"`。核对型号和耗材，从窗口切片并用系统保存框导出到本次 jobs 下的新文件。检查 `printer_settings_id`、`print_settings_id`、`filament_settings_id`、`printable_area`、`printable_height`、实际挤出和换层标记。重开导出的 G-code，比较层数、运动条数和预计总时长。总时长见文件尾的 `estimated printing time (normal mode)`。缺少逐段时钟时按运动耗时和停留时长估算中间进度。启动引线与第一层高度不同也不能多计层。记录 DMG 和二进制 SHA-256，签名、正式公证和各平台兼容性分别判断。

### 2026-12-15 临时签名安装实测

在上述 Apple Silicon 环境中将 `29ec235e` 的安装包从只读挂载的镜像安装到隔离目录。验证 283 个 arm64 Mach-O 文件、临时签名、随包 CLI 的 3MF 往返与切片。用独立配置从首启选择 CR-10 和 CR-PLA，重启后导入 20 mm 方块。系统保存框沿用了上一候选包的隔离 `jobs` 目录，使用新文件名 `owzx-29ec235e.gcode`。经 `tools/gcode_compare.py` 归一化后，与上次同流程的 `owzx-da0c5cb0.gcode` 逐行一致（24,684 行）。三个预设 ID 分别为 `Creality CR-10 0.4 nozzle`、`0.08mm Extra Fine @Creality CR-10 0.4 nozzle`、`CR-PLA @CR-10-all`。床形与可打印区域为从 (0,0) 到 (300,300) mm 的方形，打印高度 400 mm。核对 249 个换层标记、1,300.43 mm 耗材与 3.88 g 重量。再次启动安装版重开文件，Metal 预览显示 249 层、18,126 条运动和 51 分 42 秒，与切片总时长一致。无估时和双时间模式的独立回归见 `PreviewParserTests`。

| 产物 | SHA-256 |
|---|---|
| DMG | `4f49d0f0f9ba4b18b13c0943ed0c16be669e802b06a6a70f1622e6e1eebedab7` |
| 安装后 GUI | `723d48fb93c10e9906f12ee3ffc73b511a8563c4974627ff6d354ae30678fada` |
| 系统保存框导出的 G-code，638,111 字节 | `462c99db611ae295396c54704de51ca17786485b5d1f6fc0ddd7c42da96a67e1` |

耗材修正版 `b2b7f2f4` 另行验证 283 个 arm64 Mach-O、临时签名、挂载、隔离安装与随包 CLI 往返，生成 666,855 字节的 G-code。离屏 29 套通过（219.21 秒），跨卷导出在另挂的 HFS+ 卷补测通过。该版 DMG SHA-256 为 `a9578f592a72a4b4b8f8f0370679179a859988a5865a808757879e3274234d9c`，安装后 GUI 为 `c959c68e2c6fb845826ef2a73673281505800d7c100f5638c25a5e2660d45140`。

同版补跑上述 15 个 Metal 窗口场景，加初始化和清理共 17 项通过，0 跳过（37.622 秒）。隔离安装版使用全新配置，取消首启向导后进入准备页，退出并重开同一配置，未完成的向导会再次出现。两次均未手选预设，确认默认组合为 `Creality K1C 0.4 nozzle`、`Generic PLA @K1C-all` 和 `0.20mm Standard @Creality K1C`。载入 20 mm 方块后，G-code 内三个预设 ID 与界面一致，床形和可打印区域为 (0,0) 到 (220,220) mm，打印高度 250 mm。系统保存框导出 `owzx-b2b7f2f4.gcode`，354,174 字节，SHA-256 与切片原件均为 `43f231326ac41fc4590d0b2c651e7ad2e457a7329cee35e0c2a2ba54273f4746`。重开显示 100 层、7,606 条移动和 20 分 23 秒。该版切片界面多显示了 1 秒。

### TIME-01 切片和重开估时

上游 `GCodeProcessor.cpp` 使用 `get_time_dhms` 写入估时，整秒部分舍去小数。切片摘要曾四舍五入。同一输入在 `E2EWorkflowTests::test_slice_produces_gcode_file` 实测为 2,046 秒，重开为 2,045 秒。修正 `SliceArtifactExtractor::formatDurationLabel` 后，测试比较切片结果与重读 G-code 的总秒数。`durationMatchesExportedWholeSeconds` 另测分钟跨界、长作业、负数和无效值。

2026-12-15 在同机重打临时签名包，核验 283 个 arm64 Mach-O 和隔离安装，随包 CLI 完成 3MF 往返。用新配置载入相同方块，取消向导，保留默认 K1C 和 PLA。Metal 窗口切片、系统保存框导出和另起进程重开均为 20 分 23 秒、100 层、7,606 条移动。导出前后文件字节相同。与耗材修正版相比，仅生成时间戳变化，归一化后 11,465 行一致。

| 产物 | SHA-256 |
|---|---|
| DMG | `058be3ef07103d094a999467a9aa52a552919e126be3be25df3c581fe93820f8` |
| 安装后 GUI | `c426c9400b02b8eabcc388366f84cd248fe321fc8685b6d77836be200d8ded6e` |
| `owzx-time01.gcode`，354,174 字节 | `6c9a7ee108c8c0179ae1006fe343d84adca121f47f1705029be35dbb7ec46c47` |

修正后 macOS 离屏 29 套通过（234.35 秒）。常规环境缺第二可写卷的跨卷导出分支，在单独挂载的 HFS+ 卷实测通过。同机三轮 `PerfBench` 中，40 万面切片中位数从 476 到 482 ms，预览解析从 33 到 34 ms，层数均为 250。200 万面后两轮加载均为 52 ms，场景展开均为 9 ms。三轮样本不足以归因这些耗时变化。后续 Windows 复验见[跨进程隔离](#windows-验收和跨进程隔离)。

### PRESET-05 用户工艺重启

修复前，正常构造服务时，保存的 0.48 mm 内墙线宽在配置合并后变回 0.45 mm。旧测试通过构造后的 `setUserPresetDir` 载入预设，漏掉了启动时序。现在系统预设在注册时应用出厂设置，不再遍历并改写已经载入的用户工艺。按需加载的厂商工艺和重启恢复的厂商工艺使用同一出厂规则。

2026-12-15 在上述 Mac 上通过定向用例和 29 套离屏测试（241.09 秒），跨卷导出另挂 HFS+ 卷实测通过。与 `f9be3245` 的默认命令行输出逐一对照，两份 0.15 mm 输入归一化后逐行相同。三轮 `PerfBench` 的 40 万面切片中位数从 482 到 484 ms，预览解析均为 34 ms。临时签名包核验 283 个 arm64 Mach-O，隔离安装后随包 CLI 保存并重开 3MF，导出 666,855 字节 G-code。DMG SHA-256 为 `8cb34cf2061cc6b4dd6d3ac08d0456b674c7531899284c96399a38b0627df4e4`。本次未复跑 Metal 窗口及 Windows 验收。

### K1C 默认值和回抽修正后的安装复验

基点 `5a1393f5`，合入 PRESET-06 至 PRESET-09 和 CLI-03、CLI-04 后，在 macOS 27.0、Qt 6.12、Release 上执行 29 套离屏测试，238.42 秒，QtTest 统计 1,315 项通过，零失败、零跳过。另挂可写 HFS+ 卷覆盖跨卷导出。此处按 macOS 构建规则排除 Windows 截图套件。

在同一构建中执行上方 15 个原生 Metal 用例，连同初始化和清理共 17 项通过、零跳过。六盘同屏可见。由第六盘切回第一盘时命中原预览结果，几何构建和上传均为 0。第一盘重切后使用新结果，淘汰一个旧条目。三轮 `PerfBench` 的 40 万面切片为 486、479、484 ms，中位数与 PRESET-05 同为 484 ms。预览解析 34、35、35 ms，均为 250 层。200 万面加载为 112、51、54 ms，场景展开均为 9 ms，拾取一致性均通过。原生工作负载和 0.15 mm CLI 门禁使用不同参数。

临时签名包检查了 283 个 arm64 Mach-O。打包脚本内和独立目录各安装一次，随包 CLI 导出并重开 3MF，两次均生成 248,476 字节的 G-code。校验器接受 CRLF 文件，拒绝空配置、空指令块、第 50 层高度偏差 0.1 mm 和首条回抽错误。

在第二次安装的空白配置里只选 Creality K1C 0.4 nozzle，完成向导并正常退出。重启导入 20 mm 方块，自动选中 0.20mm Standard @Creality K1C 和 Generic PLA @K1C-all。用系统保存框将切片结果导出到隔离目录。两端均通过 `verify_installed_gcode.py`，除去空行与注释后，GUI 和 CLI 的 6,683 条可执行指令逐条相同。重启安装版打开系统导出的文件，Metal 预览显示 100 层、5,412 条运动和 20 分 9 秒，均与窗口切片一致。文件标注总时长为 20 分 9 秒。

| 产物 | SHA-256 |
|---|---|
| DMG | `5425b9748e2db0a1dcc8a42bf72968d35894ef20d681a5053110f5a15869035b` |
| 安装后 GUI | `1261b072e1e310bd1b1e7bd30410fac7eeab180553ec8b98f863cc9761b22adb` |
| 安装后 CLI | `258967b35772cfe0c68ce6239ddba8dbdb368ec90ad6c43845a51804c296de04` |
| 系统保存框导出的 `owzx-slots09.gcode` | `e0047d9453421d94321ef8cab4cf4cf34c195ad6afcbfe885fd1c462b34be0a8` |
| CLI 重开工程导出的 `sample_PLA_20m9s.gcode` | `46a7f280a128660dc3e9ab53d453ddcb96a0eb6bc44a706fb6f39ed0b4c7967b` |

补齐另存时的预设优先级后，完整离屏测试再次通过（29 套，242.07 秒，1,315 项通过、零失败、零跳过，含跨卷导出）。同机三轮 40 万面切片为 516、527、485 ms，预览解析为 34、35、35 ms，均为 250 层。200 万面加载为 110、52、51 ms，场景展开均为 9 ms，拾取一致。两次隔离安装均通过。随包 CLI 的默认输出经归一化与上表版本逐行相同，并在独立目录实测了 CR-10 工程覆盖打印机、工艺、耗材名后另存重开。开发版 GUI 二进制 SHA-256 保持不变，安装版 GUI 重新签名，Mach-O UUID 相同。窗口操作记录来自上表版本。

| 重打包产物 | SHA-256 |
|---|---|
| DMG | `55a974458f8f654b595e876ae06d3421a0c2861260a6d583d02845685e3af164` |
| 安装后 GUI | `99b7d3c6fa91d2cb28e81acce1060146f621253630fb984b3d086b2cb3d6a0b1` |
| 安装后 CLI | `84eff9978b6bbeff130bb1280fbfaf82c2ac9d7307dbb70f05fc442a29d9033c` |

在 `898cd125` 上补齐 CLI 数值及别名校验后，执行 `cmake --build build --parallel 4` 和 `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -E '^VisualRegressionTests$'`。29 套用时 259.70 秒，1,320 项通过、零失败、零跳过，包括 55 项 CLI、ViewModelSmokeTests 和挂载 HFS+ 卷的 E2E。CLI 哈希前缀为 `232f06989114`。两种 0.15 mm 输入各切两次，归一化哈希均与上版相同。同机三轮 PerfBench 的 40 万面切片为 555、558、549 ms，预览解析为 36、36、39 ms，均为 250 层。200 万面加载为 117、54、62 ms，场景展开均为 9 ms，拾取一致。切片中位数高于上一组 516 ms，两组使用同一个未重编的 PerfBench，无法从这两组测量归因于 CLI 改动。另见[双端对照](../docs/performance-comparison.md)。

重新打包检查 283 个 arm64 Mach-O 文件、临时签名和两次隔离安装。随包 CLI 实测旧键和规范键均输出内墙速度 60，非法数值非零退出且无 G-code，CR-10 覆盖另存后重开保留三个预设名。默认方块 100 层共 6,683 条可执行指令与上文系统保存框导出结果逐条相同。安装版 GUI 的 Mach-O UUID 未变，本次未重跑实机窗口。

| 数值校验版产物 | SHA-256 |
|---|---|
| DMG | `2ff88cb6eda0a30d069e11bb42a67ac8631d26e10331817d61e062028ca8b819` |
| 安装后 GUI | `82f833f444c4ac21bfe73be0e000d909e203ae11feef56d0f1528e275f42fb25` |
| 安装后 CLI | `8fb0a03f317c903144a2e08b2cc6d2a34fbebb031748958769b0535aa5b24656` |

### macOS 27.0 运行库与流畅度复验

2026-12-15 在 Apple M6、macOS 27.0、Qt 6.12 Release 上复验。原安装包 `2ff88cb6eda0` 在新审计中被拒绝。OpenCV、OpenEXR、libomp、HarfBuzz、FreeType、SVT-AV1 共 14 个 arm64 库要求 27.2。开发环境仍使用原 Homebrew 库，链接时有版本警告。仅在打包阶段按[本机打包说明](../README.md#macos-apple-silicon-development--benchmarks)部署经过校验的同版本构建。

- 执行 `cmake --build build --parallel 4` 和 `QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure -E '^VisualRegressionTests$'`，另挂 HFS+ 供跨卷测试使用。29 套用时 280.36 秒，1,321 项通过，零失败、零跳过。含 ViewModelSmokeTests、E2EWorkflowTests 和视口计时测试。Windows 视觉套件按平台规则排除。
- `bash scripts/package_mac_bundle.sh build` 生成临时签名 DMG，SHA-256 为 `075684e030f67cb0a264c493b8e31f54a519969e01bf7d6f7f316c47fb071075`。两次从镜像隔离安装，签名校验、3MF 保存重开和切片通过。283 个 Mach-O 的最低系统均不超过 27.0，14 个替换库为 26.0。随包 CLI 在独立 HOME 下的 `DYLD_PRINT_LIBRARIES=1` 日志无外部 Homebrew 加载。默认方块 100 层，6,683 条可执行指令与先前实机 GUI 导出一致。
- `PerfBench` 连跑三次，40 万面球体切片 483、480、487 ms，预览解析 34、35、34 ms，均为 250 层。200 万面加载 113、51、53 ms，场景展开均 9 ms，拾取一致。
- 旧、新安装版 CLI 交替先后顺序，每轮使用新目录，固定 `--layer_height 0.15`。四轮进程总耗时中位数分别为方块 211.82、212.47 ms，球体 673.83、671.74 ms。16 份输出均与各自上文 macOS 参考文件归一化后逐行相同。这个样本量无法确定速度变化。
- [旋转统计](../docs/performance-comparison.md#macos-窗口交换与渲染耗时)现分开计算渲染耗时和窗口交换间隔。本次 Cocoa + Metal 的 15 个交互场景及初始化、清理共 17 项通过，零跳过（37.285 秒）。六盘同屏，按 1→6→1 切换，从请求预览到下一次交换的观测时间为 118、60、60 ms，包含测试轮询。返回第一盘为零构建和零上传。
- 用上述 DMG 隔离安装版运行三轮 500 万面球体自动旋转（4,995,224 面）。使用 build 下独立配置，等模型就绪，跳过首个统计周期。窗口交换速率为 82.9、83.0、82.8 次/秒，分周期 p95 间隔均值为 19.03、18.95、19.04 ms。最长单次间隔 67.11 ms，不能据平均值排除偶发卡顿。系统保存框复验见下节。正式签名和公证待办。

### 安装版 G-code 导出与重开（2026-12-15）

- 上述 `075684e0` 镜像的隔离安装版导入 `Block20XY.stl` 的副本 `input.stl`，选择切片单盘，原生保存框由用户确认。GUI 导出 289,852 字节，SHA-256 为 `8766e532d8eb94c3dfda7df4e2aaa96b848c80bf61db2fb67c913baeb69cc776`。GUI 和 CLI 均通过 `scripts/verify_installed_gcode.py`，逐行去除注释、首尾空白和空行后，6,683 条可执行指令完全相同。
- 将原件复制到隔离目录，用新配置启动安装版并传入位置参数 `owzx-mac27.gcode`。Metal 预览和日志确认 100 层、5,412 次移动，预览估时 20 分 09 秒。参数 `--load-model` 专用于网格导入，不能用于验证外部 G-code 预览。两次启动均带 `--skip-first-run`。
- 原生保存框初版文件名为空。修正后在 `1a0db5ca` 镜像的隔离安装版上，确认保存框自动填入模板文件名，目录为模型所在的 `jobs`。测试 `exportGCodeDialogsReopenInModelDirectory` 覆盖特殊字符路径、指定盘及当前盘的取消重开。临时上传曾污染保存目录，改为仅由已确认的保存框记录目录。`sendToHostDialogDispatchesAndUploadsSlicedPlate` 已验证内部临时导出不改变保存偏好。
- 运行库缓存测试用独立目录模拟下载中断、摘要错误和有效缓存离线复用。另将损坏的 libomp 缓存放入独立目录，实测重取 597,203 字节并通过锁定摘要校验。该测试未更改系统库。

### 编辑器导入与取消（macOS 27.0）

- `editorImportReusesPreparedChunksAndMatchesCli` 校验首次和追加导入的前台几何缓存零未命中、快照复用，逐项对照按需构建的顶点、索引和法线。`cancelledEditorImportPreservesSceneAndPool` 在导入发起时取消、在工作线程已结束且界面尚未接收时取消，并导入损坏 STL，检查原模型、选中项及已发布几何仍可用。
- 临时签名 DMG SHA-256 为 `e8be0ecfaeb5414a5f8fb29ab34b76aa2c75ef712de4a036a2ead687978ef126`。隔离安装后 283 个 Mach-O 通过检查。分别复制 `1a0db5ca` 版隔离 GUI 的自动恢复文件和定时备份，使用本版安装 CLI 重新切片，均通过 100 层 K1C 契约，6,683 条指令与原 GUI 导出一致。这里验证文件可恢复性，未模拟崩溃弹窗。
- 三轮同机 PerfBench 的 40 万面切片分别为 492、492、495 ms，解析 36、35、34 ms，均 250 层。200 万面加载 108、54、55 ms，拾取一致。该加载指标使用服务层，编辑器首帧另测。
- Cocoa + Metal 实机 17 项通过，零跳过（37.042 秒）。六盘完整可见，1→6→1 预览至下一次交换为 65、112、114 ms，含轮询，返回时未重建或上传。重切第一盘换用新结果，重建一次并上传三次。
- 该版离屏门禁 29/29，1,324 项，零失败、零跳过，265.22 秒。安装版用新 HOME、不跳过向导，以位置参数传入方块，实机选择 K1C 0.4 与 Generic PLA @K1C-all，确认 0.20mm Standard，再点单盘切片。原始切片输出通过 K1C 校验，6,683 条指令与同版 CLI 相同。另一个全新配置重开此前导出的 G-code，预览 100 层、5,412 次移动、20 分 09 秒。原始切片输出与系统保存框落盘分别验收。

### 500 万面导入与旋转对照

同一台 macOS 27.0、Cocoa + Metal，独立安装的临时签名版本。用 `run_render_probe` 加载 4,995,224 面球体，每次独立 HOME，10 秒进程，设置 `QT_MESSAGE_PATTERN='[%{time process}] %{message}'` 和 `QSG_RENDER_TIMING=1`，保留进程输出。三组交替顺序为 A/B/C、C/B/A、B/A/C。版本以 DMG SHA-256 前缀区分，B 还含导出窗口改动。

| 版本 | 开始导入至几何就绪（秒） | 读完网格至就绪阶段 GUI 最长间隔（毫秒） | 预热后最长交换间隔（毫秒） |
|---|---|---|---|
| A `075684e0` 原版 | 2.713 / 2.566 / 2.386 | 2496 / 2335 / 2201 | 58.58 / 39.59 / 56.19 |
| B `f954c8e6` 交互期间暂停侧栏预加载 | 2.500 / 2.419 / 2.282 | 2186 / 2209 / 2105 | 29.86 / 38.69 / 41.61 |
| C `e8be0ecf` 加入后台几何构建和取消修正 | 2.777 / 2.749 / 2.891 | 138 / 142 / 139 | 27.87 / 24.94 / 24.22 |

采用 `[import-prof] start`、`read_from_file done` 和 `[FRAME-MODEL-READY]` 定位阶段，GUI 取读完后到就绪后 80 ms 内 Qt 打印的最大 `polishAndSync: start, elapsed since last call`。交换指标剔除就绪后第一段统计。初始动画在不同版本与模型加载重叠时间不同，直接比较全窗口平均帧率会引入偏差。就绪 3 秒后按 Qt 完帧日志计算，三组均约 62–64 帧/秒。此项没有测量 GPU 时间戳。C 版最长 GUI 间隔大幅缩短，导入至几何就绪中位数较 A 增加 0.211 秒，样本量不足以量化一般机型或所有模型的影响。

### 首启向导滚动位置复验

原版在打印机列表勾选第一种喷嘴后，向导会把耗材页加入页面列表，同时重新创建打印机页并丢失滚动位置。现在打印机页与自定义入口保留，按选择更新后续页。离屏与 Cocoa 的 `wizardVendorSelectionCanBeCancelledAndReopened` 核验原滚动区域、勾选状态、页数与滚动偏移，以及取消重开、应用预设。Metal 测试共 17 项，零失败、零跳过（54.524 秒）。

临时签名镜像 SHA-256 为 `7bbb814957d74b8104fc9876c78dfde98cbd416f715912c05cb941fd7813432d`。从镜像隔离安装，签名、283 个 arm64 Mach-O、项目往返和 248,476 字节 CLI 输出通过。隔离 GUI 首次启动时传入方块，向导滚到 Creality K1C，勾选 0.4 后原位置和勾选均保留，新增耗材步骤。直接完成，默认耗材为 Generic PLA @K1C-all，工艺为 0.20mm Standard。单盘切片输出与随包 CLI 的 6,683 条可执行指令一致。复制该切片文件，使用另一隔离配置按位置参数重开，退出首启向导后预览显示 100 层、5,412 次移动、20 分 09 秒。此步骤未经过系统保存框。

该版本 Release 全量编译和离屏 CTest 通过 29/29，1,324 项，零失败、零跳过，273.39 秒。包含跨卷测试，排除使用 Windows 金样的 VisualRegressionTests。

### 原生保存框落盘与外部重开

`1a0db5ca` 隔离安装版自动建议 `input_PLA_20m9s.gcode`，系统保存框由用户确认。导出日志和文件表明实际保存目录为下载目录。文件 289,852 字节，SHA-256 为 `38e2a938796e5bdd3fbed9d05e23805c5c98b3f7d853051d3abc5fe42f0675d6`，通过 K1C 配置与层序列校验，6,683 条可执行指令与 `7bbb8149` 安装 CLI 相同。将副本以位置参数传给 `7bbb8149` 安装 GUI，独立配置加载出 100 层、5,412 次移动和 20 分 09 秒。这里验证了跨版本导出与读取，并未在后续每个镜像上重做原生保存。

### MAC-05 法线、模型尺寸和安装版对照

三张有效面仅共享同一条边时，原先提前合并法线，输出 5 个顶点。修正后输出 9 个，`PrepareSceneDataTests` 同时检查了退化面、面积加权和 512 个仅共点的光滑片。按边的较小端点分组，确定只有两张有效面后才比较夹角。顶点的首个光滑片用连续数组映射，其余分裂顶点单独索引。

主线程采样包含尺寸面板和越界警告多次遍历网格。世界坐标下的轴向缩放、镜像和平移直接变换网格统计极值，非对角变换仍走上游逐顶点计算。`ServiceSeamTests::meshBoundsMatchUpstreamVertexScan` 以固定上游 TriangleMesh 为参照，覆盖平面、实体和空网格。

- 本机 Release 全量构建，离屏 CTest 29/29，1,328 项，零失败、零跳过，269.14 秒。含跨卷测试，排除 Windows 视觉基线。三轮 PerfBench 的 400k 球体切片 533 / 508 / 518 ms，预览解析 35 / 36 / 37 ms，均为 250 层。2M 加载 111 / 54 / 52 ms，场景展开 10 / 11 / 11 ms，拾取三轮一致。
- 开发版 Cocoa + Metal 17 项通过，六盘画面可见。第 1、6、1 盘请求预览至后续交换分别为 63 / 62 / 107 ms。返回命中缓存，无几何重建和上传，重切后重建。此处不含选盘点击，不能推断 GPU 用时。
- 本机临时签名 DMG SHA-256 为 `68542c5a55520dc6e55df2245ae6f8d9c493d4700aa1a5a0a8dfefc0eba22462`。283 个 arm64 文件通过检查，隔离安装、工程往返及 248,476 字节 CLI 切片通过，与上节的原生保存文件逐行比较，6,683 条可执行指令相同。

按上文 500 万面方法，在其他构建、采样和测试退出后交替运行隔离安装版，顺序为旧、新、新、旧、旧、新。每次 10 秒，RSS 在进程退出前采集，非峰值。打包同时执行的诊断采样未计入对照。

| DMG | 导入至几何就绪（秒） | GUI 最长间隔（毫秒） | 预热后最长交换间隔（毫秒） | 末次 RSS（MiB） |
|---|---|---|---|---|
| 旧 `7bbb8149` | 2.662 / 2.508 / 2.605 | 135 / 133 / 129 | 34.80 / 35.57 / 35.46 | 2634.5 / 2599.1 / 2392.8 |
| 新 `68542c5a` | 0.584 / 0.586 / 0.587 | 30 / 25 / 18 | 35.55 / 35.77 / 35.56 | 1607.8 / 1559.9 / 1604.4 |

本机同模型导入中位数下降 77.5%，GUI 最长间隔中位数从 133 降至 25 ms。就绪 3 秒后两版均为 54.6–55.7 帧/秒，低于此前实验的 62–64；本轮未测出稳定旋转提速。结果仅覆盖该机该球体。

### 连续恢复与切片一致性

MAC-06 对照 OrcaSlicer 40c05129 的 Plater.cpp 恢复后立即请求备份的路径。原先恢复成功会删除 session.json，下一次 120 秒捕获前再次异常退出无法发现快照。`ServiceSeamTests::recoveredDraftSurvivesAnotherExitBeforeFirstTimer` 用独立进程验证此场景，修复前 next.hasPendingRecovery() 为假。现在用 QSaveFile 原子交接所有者，保留原快照、时间和工程名。同进程不重复提示，失败可重试，正常退出或放弃时清理。

MAC-07 在临时签名镜像 `82cf0247` 的隔离 GUI 首次实测发现。用随包 CLI 将测试方块存为 sample.3mf，复制到独立 HOME 的恢复目录并放入已退出进程标记。GUI 恢复重切后仍有 100 层，但输出 Marlin、203 条 M486、10,352 条可执行指令，用料 1,151.95 mm。项目配置本身是 Klipper。上游 Config.hpp 中通用枚举继承整数，FloatOrPercent 间接继承浮点数。Project3mfPersistence 现按选项类型区分，保留符号名与百分号。`ViewModelSmokeTests::loadProjectAppliesEmbeddedProjectConfig` 检查从工程读取到切片引擎的实际选项，修复前 klipper 变为 marlin。加强后的 verify_installed_gcode.py 会拒绝旧输出。

复验镜像 SHA-256 为 `1e6cae569fb69a2bad2f30d44717e82a254ada5f7165886d309d9ca360653bfd`。macOS 27.0 隔离安装通过，283 个 arm64 文件通过检查。按上述方式准备快照，点击恢复，核实未保存状态和 20 mm 方块。在首次定时捕获前向该测试进程发送 SIGTERM，再用原隔离目录启动。再次出现恢复弹窗，点击恢复，快照与原件逐字节相同，两次标记仅 PID 变化。GUI 切片预览 100 层、5,412 次移动、20 分 09 秒，Klipper、经典墙、接缝间隙 10%，用料 1,214.13 mm。去掉注释和空行后 6,683 条指令与同一工程随包 CLI 重切完全相同。正常关闭并放弃隔离工程后恢复目录为空。本次核验 GUI 切片原始输出，未重复系统保存框操作。

Release 离屏 CTest 29/29，1,329 项零失败零跳过，295.50 秒，含跨卷检查，排除 Windows 视觉基线。三轮 PerfBench 的 400k 切片 500 / 486 / 494 ms，预览解析 34 / 35 / 35 ms。2M 加载 115 / 49 / 51 ms，场景展开均 10 ms，拾取一致。

### 工程保存与桌面文件打开

MAC-08 对照上游 MainFrame::save_project_as 和 Plater::export_3mf。仅在临时目录内复制 Block20XY.stl 后用「打开项目」打开，修复前保存会改写 STL 字节。另一路在另存工程 A 的同一事件轮调用新建，修复前模型数立即由 1 变为 0。此项复现了提前清空，未证明已有磁盘文件被覆盖。

- `ViewModelSmokeTests::modelOpenedFromAllFilesNeverBecomesSaveTarget` 验证导入文件不成为保存目标、元数据独立导出、另存时继续编辑仍提示未保存、标题和资源树、追加与重开。用 `projectSwitchIsolatesWritesAndUndoHistory` 验证在途保存及打开保护、B 的撤销重做不跨文档、无目标的保存不会改写 A。
- `QmlInteractiveUiTests::metadataProjectGuardOffersSaveAs` 在旧 JSON 上编辑，点击未保存提醒中的保存，检查另存界面与取消后的场景和原件。`newProjectPresetGuardFlow` 覆盖真实写入失败和预设选择。`batchExportDialogsDecodeUrls` 覆盖导出元数据。
- 2026-12-15，本机 27.0 的 MAC-08 工作树在挂载临时跨卷测试盘后，离屏 CTest 排除 VisualRegressionTests，29/29 通过，Qt Test 汇总 1,332 通过、0 失败、0 跳过，300.79 秒。五个非中文语言包严格审计各覆盖 3,711 条。临时签名 DMG SHA-256 为 `f5b326fc5cd70dac35c4641df80f0dc4767ff474e5d9a5ccd8ef509c0e2287ab`。两次独立安装均核验 283 个 arm64 文件、CLI 工程往返和 248,476 字节的 G-code。
- 同一隔离安装 GUI 直接以位置参数打开随包 CLI 生成的 sample.3mf，系统窗口标题为 `*Untitled`，日志记录 topbar-import-model。它把工程当成几何导入。此结果作为 MAC-09 的修复前对照，以上 MAC-08 门禁未覆盖后续代码。

### 系统打开、预览与装配按键

MAC-09 以 GUI_App::MacOpenFiles、Plater::load_files 和 load_gcode 为对照。启动位置参数、QFileOpenEvent 和单实例转发共用 `BackendContext::requestDesktopFile`。识别工程时仅读 ZIP 目录中的 Metadata/project_settings.config，带配置的工程与外部 G-code 交给窗口的未保存提醒，普通网格仍走模型导入。先校验外部 G-code，成功后再清空原工程路径与撤销历史。

- `QmlInteractiveUiTests::desktopDocumentsRespectUnsavedChanges` 使用真实临时 3MF、纯几何 3MF 和 orca_sample.gcode，覆盖保存期间拒绝切换、取消保留编辑、放弃后只读预览、特殊字符工程重开与追加纯几何。该测试从桌面请求入口开始，不模拟 Finder 和第二进程的系统事件。
- `previewPlateSwitchRendersActiveResult` 检查第 1、6、1 盘、重切、新增空盘、返回缓存与新建后无旧结果。两个用例都在修正前测到准备页仍挂着预览画布（模式值 1，期望 0）。新建、打开及导入统一用 requestSelectTab 同步页面与画布。
- MAC-10 的 `shellShortcutContextRouting` 通过 QTest::keyClick 发送 Qt Ctrl+Y（Mac 上为 ⌘Y）。此前直接调用 activated 会跳过快捷键冲突，改为实际按键后复现装配测量未激活。在装配模式下仅把 Ctrl+Shift+Z 留给重做，验证准备重做和装配测量开关，检查输入框让行。
- 本机 27.0、Cocoa/Metal、独立 HOME，以上三条与首启、预设、导航、编辑等合跑。Qt Test 汇总 22 通过、0 失败、0 跳过，50.111 秒。第 1、6、1 盘从请求预览到额外一次交换的观测值分别为 64、66、65 ms，包含轮询，不能推断 GPU 耗时或连续刷新率。三轮离屏 PerfBench 的 200 万面模型加载、meshData 和排版总耗时中位数分别为 56、2、212 ms，上一个 MAC-08 工作树分别为 51、2、211 ms，三轮样本不足以判定趋势。

MAC-09/10 最终复验使用临时签名 DMG `6b4328142c300e7a7a2758eb77975ff4c24d74d36d5236544ee163e6b525e69e`。本机 27.0 的离屏 CTest 排除 VisualRegressionTests，29/29 通过（288.01 秒），Qt Test 汇总 1,333 通过、0 失败、0 跳过。两次安装均通过 283 个 arm64 文件审计及 CLI 工程往返。开发机 Homebrew OpenCV 有 27.2 链接警告，安装包内使用按摘要校验的兼容运行库。

将 MAC-08 的 sample.3mf 原样复制为 edit.v2.3mf，安装版通过位置参数打开，日志为 topbar-open-project，系统标题 edit.v2。用 ⌘K 克隆一次、⌘Z、⌘Y、⌘S，未保存星号按顺序出现、消失、出现、消失。原文件 SHA-256 仍为 `d308dfa056b778040fe44680a01c9d2671ff4f636407b324401f6d8118c8c2e8`。副本 ZIP 校验通过，构建实例从 1 变 2，保留 K1C 0.4、标准工艺、Generic PLA 和 Klipper。新建隔离 HOME 后重开副本，Metal 画面显示两个方块。点击切片后 GUI 临时 G-code 与随包 CLI 在另一独立 HOME 对同一副本的输出均为 100 层（0.2 至 20 mm）、2,428.27 mm 耗材。逐行去除分号注释、首尾空白和空行后，13,131 条可执行指令完全相同。此轮未通过 Finder 或真实第二实例转发，不覆盖外部多文件批量打开。

### MAC-11 回抽塔参数和任务隔离

在 macOS 27.0 arm64、Qt 6.12 上，使用仓库固定版本的 OrcaSlicer 回抽塔资源。以下用例使用真实切片服务，测试目标须链接桌面端的 `qml_assets.qrc`。

```sh
QT_QPA_PLATFORM=offscreen build/E2EWorkflowTests retractionTowerSlicesWithIsolatedOverrides calibrationTowerRefusesBusyProjectAndCancelsPendingLoad
QT_QPA_PLATFORM=offscreen build/ViewModelSmokeTests calibrationSliceOverlayMatchesUpstreamPlaterRules calibrationDialogParamsMatchUpstreamDialogs calibrationImplementedModesEmitSliceRequests calibrationTowerPreservesLiveProject
```

- 0.4 mm 喷嘴、回抽 0–1 mm、步长 0.2 mm，原工艺首层 0.24 mm、普通层 0.16 mm、启用固件回抽。修复前实际 502 层。修复后 32 层，每层 0.2 mm，末层 Z=6.4 mm。逐层读取回抽标记，核对各段负 E 移动，确认 0.2、0.4、0.6、0.8、1.0 mm 均有实际动作。分界使用上游 GCode.cpp 的未舍入层高计算。
- 同一切片服务随后切普通立方体，恢复首层和普通层高度、G10 及原回抽长度。另查三种喷嘴的层高、裁切后对象的两壁零填充、无效参数拒绝、忙碌时不接管导入、取消加载和已有模型保护。以上检查不评估实体打印效果。
- 同机三轮 PerfBench 中位数为 40 万面加载 10 ms、切片 503 ms、预览解析 35 ms，200 万面加载 51 ms。隔离 Cocoa/Metal 测试 24 项通过、零跳过，含校准菜单和打印机预设另存窗口。后者使用测试计时器，实际回抽动作由上述 E2E 验证。第 1、6、1 盘请求预览到下一次窗口交换分别为 64、63、66 ms，含测试轮询时间。
- 本轮临时签名 DMG 的 SHA-256 为 `4f87fa128f881ece365e349aed9dbe8c8d2e19e92a2c348f8072c083bc2cebab`。隔离安装检查 283 个 arm64 Mach-O 文件，CLI 保存、重开并切片生成 248476 字节 G-code，K1C 0.4、0.20mm Standard、Generic PLA、220°C、100 层。此项只验证安装版 CLI。
- 本机离屏 CTest 排除 VisualRegressionTests 后 29/29 通过，Qt Test 共 1335 项通过、0 失败、0 跳过，耗时 293.89 秒。

### MAC-12 校准选材和结果回写

```sh
QT_QPA_PLATFORM=offscreen build/ViewModelSmokeTests calibrationPaLineUsesSelectedFilamentForSliceAndSave calibrationSaveToPresetWritesPresetValues
QT_QPA_PLATFORM=offscreen build/E2EWorkflowTests calibrationTowerRefusesBusyProjectAndCancelsPendingLoad
```

- 普通配置和活动槽使用自定义耗材 A，校准单独选 B。通过真实 PA 线切片时，检查加热指令中有 B 的 229°C、没有 A 的 207°C，并确认有多个不同的压力提前值。改选 A 后保存 0.032，检查 A 全部值保持原样、B 的压力提前和历史条目正确。同一服务随后普通切片恢复 207°C，没有 229°C 和多值扫描。两次切片均使用真实合并的机型与工艺配置。
- 通过服务计时器检查流量粗调完成后可启动精调、精调结束后不能重复进入，以及未测量的历史条目无法把零流量写回预设。加载塔模型时发出无关切片成功或失败通知，校准应继续等待该次加载。流量试片几何和实际挤出另见任务 MAC-13。
- 本机三轮 PerfBench 中位数为 40 万面加载 11 ms、切片 495 ms、预览解析 34 ms，200 万面加载 51 ms。Cocoa/Metal 隔离窗口 24 项通过、零跳过。第 1、6、1 盘请求预览到下一次窗口交换为 67、63、59 ms，含轮询。
- 临时签名 DMG 的 SHA-256 为 `4c1bbabc0bac4e22c0fad415e57644d3fcefb77f10c28334f90a57d007b03245`。隔离安装验证 283 个 arm64 Mach-O 文件。CLI 工程往返后仍为 K1C 0.4、标准工艺、Generic PLA、220°C、100 层。与 MAC-11 同一样本比较，按行首大写字母筛选的 6683 行完全相同。
- 本机离屏 CTest 排除 VisualRegressionTests 后 29/29 通过，Qt Test 共 1336 项通过、0 失败、0 跳过，用时 279.00 秒。

### MAC-13 两阶段流量校准

```sh
QT_QPA_PLATFORM=offscreen build/E2EWorkflowTests flowRateCoarseThenFineWithoutClearingPlate flowRateFineKeepsCoarseFilament
QT_QPA_PLATFORM=offscreen build/ViewModelSmokeTests calibrationSaveToPresetWritesPresetValues
```

- 本机 macOS 27.0，0.4 mm 喷嘴，普通层高 0.16 mm。修复前粗调切出 12 层。修复后两轮均为 10 层，粗调 9 块、精调 10 块。按试片统计顶面每毫米路径的挤出量中位数，与同轮零修正试片相比，每块实测比例与标称比例的绝对差均小于 0.002。
- 选 B 后切换到 A，B 的流量初值为 0.97。输入 0.94 后精调 G-code 使用 0.94，两轮喷温均为 B 的 229°C。保存前 B 仍为 0.97，手动设置结果并调用保存后为 0.96。另用反序的高流量和标准喷嘴配置检查未选列保持不变。
- 两轮之间无需清盘。读取期间改模型名、加载结束通知中改盘名，均应拒绝替换并保留编辑。上述工程保护用例运行于服务层。
- 同一台 Mac 在独立用户目录运行 `QmlInteractiveUiTests flowRateResultControlsDriveFinePassAndSave`。Cocoa/Metal 下从校准页点击开始，实切后检查粗调结果、未开始的精调步骤和输入框。点击加号从 0.970 调到 0.971，启动精调后再调至 0.972，点击保存并回读临时预设。另复测打印机另存和顶栏入口。该窗口使用测试预设，未做实物打印。
- 三轮 PerfBench 中位数为 40 万面加载 10 ms、切片 486 ms、预览解析 34 ms，200 万面加载 49 ms。首轮两种模型加载分别为 22 和 104 ms。
- 临时签名 DMG 的 SHA-256 为 `d95cb31a0d5e98a32928f3eba7938f84ce7861efa997e541f9f397c3314d002a`。隔离安装核对了 283 个 arm64 Mach-O、工程往返及 248476 字节的 CLI G-code。上述窗口证据来自开发测试目标，最终安装版的 GUI 全流程单独验收。
- 合并工作树的 macOS 离屏 CTest 排除 Windows 截图基线套件后，29/29 通过，Qt Test 共 1339 项通过、零失败、零跳过，耗时 273.41 秒。

### MAC-14 普通热床温度塔

在 macOS 27.0 的 Release 构建运行 `E2EWorkflowTests temperatureTowerUsesDescendingBands`。旧模型高 370 mm，限高 250 mm 时实测切片失败。改用上游 DRC 后校验资源字节、G-code 层数、末层高度、首层温度和实际 M104/M109 序列。

| 温区 | 喷嘴 | 自动缩放 | 层数 | 成形高度 |
|---|---|---|---:|---:|
| PLA 230→190°C | 0.4 mm | 开 | 450 | 90 mm |
| PETG 250→230°C | 0.6 mm | 开 | 250 | 75 mm |
| PETG 250→230°C | 0.6 mm | 关 | 250 | 50 mm |

各段降低 5°C。PLA 用例复用同一服务重切普通模型，首层及后续喷温恢复 211°C 和 207°C。离屏及独立 Cocoa/Metal 窗口运行 `QmlInteractiveUiTests towerDialogValidatesAndStarts:temperature`，关闭自动缩放、输入 180→190°C 拒绝启动，再改为 200→190°C，点击启动并检查结果摘要。未实物打印。

### MAC-15 配置耗时对照

在同一 macOS、Qt 6.12 动态库和 Ninja Release 工作树比较 CMake 配置。变更前 20 份 `build/.qt/qml_imports/*_conf.cmake` 内容一致。测试和基准不再各自扫描目录发现静态 QML 插件后，主应用仍执行扫描。对比 `ctest --test-dir build -N` 和 Ninja 的 `-t commands -s` 输出，全部 30 项测试注册和 31 条可执行文件链接命令逐字节一致。单次配置 311.1 秒和 22.5 秒，不包含编译或测试运行时间。

### MAC-16 VFA 速度塔

- macOS 27.0 Release，固定上游 40c05129。原 STL 在 250 mm 打印限高下失败。改用上游 vfa.drc，资源逐字节核对。E2EWorkflowTests 的 `vfaTowerSlicesSpeedBands` 以 0.4 mm 喷嘴、0.16 mm 工艺层高、0.24 mm 首层高度和 20 mm³/s 上限实切 40–70 mm/s，步长 10 mm/s。
- 开启按喷嘴缩放后，实测 100 个成形高度，从 0.2 到 20 mm。相对挤出时上游 SpiralVase.cpp 追加同高度的渐减挤出收尾圈，故有 101 个换层标记。逐层解析第 2–100 层带挤出的外墙移动，进给从 2400 mm/min 起，在第 26、51、76 层分别变为 3000、3600、4200 mm/min。
- 流量计算另测 0.42 mm 线宽、10 mm³/s 上限。目标 200 mm/s 时取兼容工艺的 0.12 mm，目标 400 mm/s 时建议 0.08 mm、310 mm/s。关闭缩放保留 0.16 mm 并提示限速。
- `QmlInteractiveUiTests vfaTowerRequiresFlowConfirmation towerDialogValidatesAndStarts:temperature` 在独立用户目录用离屏和 Cocoa/Metal 通过。4 mm³/s 测试耗材下关闭自动调整，取消后工程为空，重复确认不会启动。重新启用后确认并实切，首层低于 0.2 mm，结果摘要显示调整后的范围，原终速输入仍为 200 mm/s。确认与取消通过弹窗 accept/reject 方法触发。未验证实际打印表面质量。

### MAC-14 至 MAC-16 集成验证

macOS 27.0 arm64、Qt 6.12.0、Release，关闭 QML 热加载。合并工作树的 29 套离屏 CTest 通过，326.48 秒，Qt Test 汇总 1345 项通过、0 失败、0 跳过。排除 Windows 截图套件 VisualRegressionTests。另用 Cocoa/Metal 运行温度塔和 VFA 两条窗口用例并检查画面。

同机 PerfBench 三轮中位数（ms）。本批构建后首组三轮的切片时间为 623、636、554 ms。完整测试和打包退出后原二进制单独复测为 514、492、484 ms。两组均保留，未确定首组变慢的原因。

| 测量 | 40 万面加载 | 切片 | 预览解析 | 200 万面加载 |
|---|---:|---:|---:|---:|
| MAC-13 | 10 | 486 | 34 | 49 |
| 本批构建后 | 11 | 623 | 39 | 66 |
| 本批单独复测 | 10 | 492 | 35 | 51 |

本机临时签名 DMG 的 SHA-256 为 `e0a576a2ab14b6d550ab4492f11b38a7b276b315133bd5af6338ff0e5a3fe815`。隔离安装通过 283 个 arm64 Mach-O、版本与文件关联、工程往返及 248476 字节 CLI G-code 检查。窗口用例来自开发测试目标。最终安装副本的首启、导出及重开仍待验证。

### MAC-17 至 MAC-20 校准塔和小数输入

固定上游 40c05129，macOS 27.0 Release。下列切片均在工程副本上应用作业参数，未实际打印。

- **MAC-17**。原 STEP 整体超过 250 mm 限高。改用上游 SpeedTestStructure.drc，默认 5–20 mm³/s、步长 0.5。E2EWorkflowTests 的 `volumetricTowerUsesPhysicalFlow` 实切 5–9 mm³/s，喷嘴 0.4 mm，线宽 0.70 mm，层高 0.32 mm，耗材流量比 0.95。裁高遵循 Plater.cpp 的 (9 − 5 + 1) / 0.5 = 10 mm。解析 Z 大于 1 mm 的外墙挤出进给，按实际高度、Flow 截面积和耗材比核对。复用同一服务切普通模型，恢复 4 mm³/s 耗材上限、0.28 mm 层高上限并退出螺旋模式。
- 120 mm 窄床初测外墙 X 为 73.85–183.15 mm。裁切后按实际可打印区域居中，220 × 220、120 × 220、原点 (−60, −110) 的 120 × 220 mm 床面均通过。全部外墙挤出移动的起终点离四边至少 5 mm，两种窄床的 X 跨度均超过 108 mm。未覆盖任意凹形床和禁入区。
- **MAC-18**。回抽塔沿用 MAC-11 实切检查。窗口验证起点与终点同为 2 时禁用启动，将起点改为 1 后实切，摘要显示回抽范围。加载取消和忙碌工程保护见 `calibrationTowerRefusesBusyProjectAndCancelsPendingLoad`。
- **MAC-19**。PA 塔直驱默认值 0–0.1，步长 0.002。用 `pressureAdvanceTowerSlicesKlipperBands` 实切短范围 0–0.02，步长 0.005。0.2 mm 层高得到 25 层至 5 mm。逐层核对 Klipper 的 SET_PRESSURE_ADVANCE，每 5 层增加 0.005。普通切片恢复墙数、减速时间并去除校准指令。
- **MAC-20**。离屏和 Cocoa/Metal 运行 `QmlInteractiveUiTests vfaTowerRequiresFlowConfirmation towerDialogValidatesAndStarts flowRateResultControlsDriveFinePassAndSave calibrationPrinterWriteBackOpensSaveAsDialog`。测试在控件上设置德语或英语区域，键入 6,15 和 0.01，拒绝德语分组形式 6.150。流量输入 0,965 后恢复 0,970，两阶段微调保存 0.972。转角测试用计时器完成校准，验证动态创建的结果框能输入 12,5 并打开只读预设另存对话框。Metal 共 9 项通过，含初始化与清理，未跳过。

本批离屏 CTest 排除 Windows VisualRegressionTests 后 29/29 通过，276.02 秒，Qt Test 1352 项通过、零失败、零跳过。六语 lrelease 和五种非中文语言严格审计通过。同机 PerfBench 三轮中位数为 40 万面加载 10 ms、切片 483 ms、预览解析 36 ms，200 万面加载 52 ms。本机临时签名 DMG 的 SHA-256 为 `d65ffe5632830d47fc65be9c628ee92847116768609ff42a2de295bd92992099`，隔离安装验证 283 个 arm64 Mach-O、工程往返和 248476 字节 CLI G-code。上述 Metal 窗口为开发测试目标，最终安装版 GUI 全流程仍待验。

### MAC-21 和 MAC-22 压力提前线和图案

在 macOS 27.0 arm64、Qt 6.12 Release 和固定 OrcaSlicer 40c05129 上验证。测试命令沿用本页的隔离环境。

- `ViewModelSmokeTests calibrationPaLineUsesSelectedFilamentForSliceAndSave` 从空盘开始。旧实现报告 No sliceable model found。加载上游 DRC 后实切使用 B 的 229°C 和多值 PA。切片结束时历史数量不变，改选 A 后手工确认 0.032 仍写入 B。切普通模型恢复 A 的 207°C，再次启动校准时保留原工程。
- `E2EWorkflowTests pressureAdvancePatternSlicesKlipperWalls` 用 0.4 mm 喷嘴，层高 0.2 mm，PA 从 0 到 0.08，步长 0.005。220 mm 方床单图案共四层，含 71 条 Klipper PA 指令、408 段折线挤出。400 mm 方床四图案共 284 条 PA 指令、1,632 段折线挤出。首层检查边框内缩，第 2–4 层逐段核对 40 和 60 mm/s 与 500 和 800 mm/s² 的四种配对。普通批切不得命中校准缓存。
- `QmlInteractiveUiTests towerDialogValidatesAndStarts:paLine towerDialogValidatesAndStarts:paPattern` 在离屏和 Cocoa/Metal 均通过。验证范围、编号开关、无效分隔符和速度加速度颠倒的拒绝，并通过按钮实际切片。新建图案校准从空白单盘开始。传送带机型按上游限制只允许 PA 塔。上述验证未进行实体打印。
- `pressureAdvancePatternCancelAndRetry` 在切片启动后立即取消，确认无成功信号、无输出、无缓存结果。保留的锚块可重试，移动后拒绝接管。PA 线、图案、塔的 Metal 窗口均验证确认前禁用保存，确认后允许保存。VM 另验明确选择 K=0、超出本轮范围、旧自动记录和上次读数的处理。
- 自动分盘用 `PaPatternMultiPlateTests` 实切和导出。验证八个速度与加速度组合在四盘内的归属、床面禁区、整轮成功才发布结果、不可排布时保留工作区、任一盘失败或取消时无可导出结果，以及重试后的盘拓扑。日志 `build/ember-next/integration-1219/pa-clearance-test.log`。
- 本批全量构建和离屏 CTest（排除 VisualRegressionTests）29/29，Qt 1,358 项通过、零跳过，286.19 秒。日志 `build/mac22batch-olYREw/all.log`。与 MAC-20 同样有 59 条 QML TypeError 或 ReferenceError 警告，校准用例未见此类告警。Metal 窗口证据在 `build/mac22metal-B8a3GH`。
- PerfBench 同机 400k 模型切片三次 509、494、508 ms，打包和 CTest 结束后独立复测 520、502、503 ms。独立复测中位数 503 ms，相对 MAC-20 的 483 ms 增加 4.1%。预览解析中位数同为 36 ms，2M 载入中位数从 52 ms 到 51 ms。不同时间测量无法直接归因，保留切片性能对照待办。
- 临时签名 DMG SHA-256 为 `5dfff30948917b64c724c6da5bc6f85d52e901eb249b3a4bc1de3bcb30b12027`。283 个 arm64 Mach-O 通过审计，隔离安装 CLI 完成工程往返并生成 248,476 字节 G-code。安装副本 GUI 全流程留给最终候选版本复验。

### MAC-23 预览快捷键和输入框

`previewKeyboardRouting` 原先用不完整的替身加载预览页，11 个 QML 文件产生 57 条 TypeError 或 ReferenceError。现在用局部 PreviewViewModel 解析十层 G-code，在真实 PreviewPage 按键，观察移动、层范围、单层、窗口切换、重复按键和跳层对话框关闭后的焦点。离屏和 Cocoa/Metal 均通过。数字输入框原先把水平对齐绑定到不存在的 root，改用本控件 editor。验证默认右对齐、切换对齐、输入报错、重新编辑和提交。QmlSmokeTests 使用应用的纹理缩略图提供器，逐例检查引擎告警，删除不再命中的三项豁免。定向证据在 `build/mac23-GBjQ4B` 和 `build/mac23metal-4fVizr`。

本批 `4d9da8e6` 全量构建与离屏 CTest 29/29，通过 1,358 项 Qt 用例，零跳过，257.06 秒。日志 `build/mac23batch-gHI8DZ/all.log` 的 QWARN TypeError 和 ReferenceError 均为零，另有测量窗口 VisibilityFilter 的五条绑定告警，见下文。

后续将五行移动选项的可见性统一为计数大于零。数据未接入时计数为零。`previewVisibilityFilterLateBinding` 在窗口中依次验证空绑定、真实 G-code、速度与线型模式切换、解除绑定，并检查引擎告警。`measureViewportSignalChainRealWindow` 覆盖原触发场景。

### MAC-24 同机切片交替对照

2026-12-17，Apple M6，12 个逻辑核心，macOS 27.0 26A425，Qt 6.12.0，arm64 Release，Ninja，单进程依次运行。对照 4ce30203 和 4d9da8e6，使用同一工作树和 build/ 依次构建并保留两份 PerfBench。两版动态库清单和 OrcaSlicer 40c05129 本地补丁摘要一致，新二进制的 SHA-256 与 MAC-22 相同。输入为 bench_sphere_400k.stl，SHA-256 为 `9dc3156bbd19c0e74808a0115c6351e0171f7a31c48c9464ba5d100f15857f43`。

- 原生 PerfBench 设置 `PERF_BENCH_TIERS=400k` 和 `QT_QPA_PLATFORM=offscreen`，单盘单模型，0.2 mm 层高、自动线宽。每版预热一次，随后交替按 ABBA 顺序跑五组，每个进程使用独立目录。计时从创建信号监听器到切片完成，预览解析另计。解析后再保留输出。
- A 的十次切片耗时为 503、499、496、487、485、497、483、507、506、495 ms。B 为 510、499、521、491、489、488、487、489、499、499 ms。两版中位数 496.5 和 495 ms，最小值 483 和 487 ms，按相邻 AB 或 BA 计算的 B 减 A 差值中位数为 +4 ms。预览解析中位数为 36 和 34 ms。22 份 G-code 均 250 层，10,527,426 字节，经 tools/gcode_compare.py 归一化后 SHA-256 均为 `3210c69e33b3a7553f134159e10b7df59ac81434a64f13a89d96a8f60a499bad`。
- 另从 MAC-20 和 MAC-22 的两份 DMG 隔离复制并验证签名，使用各自的 owzx-cli、默认工厂预设、同一 STL 和 0.2 mm 层高。各预热一次后按 AB、BA 交替十对。从 Slicing plate 到 Slice complete 输出的中位间隔为 421.865 和 423.535 ms，进程总耗时中位数为 629.475 和 627.55 ms。22 份 G-code 均为 250 层，组内归一化哈希一致。CLI 与 PerfBench 的预设和计时边界不同，分别比较。
- 这两组交替测量未复现此前不同时间样本的 4.1% 中位数增幅。结论仅限本机和上述任务，不推断所有模型均无回退。详见 `build/mac24-aVjrI2/stage/all.json`、`paired.json` 和同目录各轮日志。未更改金样或阈值。

### MAC-25 校准值写回与普通切片

- 上游 GCode.cpp 11578–11588 按耗材列检查 `enable_pressure_advance`。这里保存到离线耗材预设，默认保留原开关。主动勾选时仅启用本次校准对应的列。按运行时的挤出机和喷嘴类型匹配列，遇到多列顺序变更或无法确定列的旧历史则拒绝写入。
- `calibrationPaLineUsesSelectedFilamentForSliceAndSave` 使用完整的 K1C 0.4 机型。A 为 207°C，B 为 229°C。选择 B 校准后只保存 K=0.032，B 仍未启用。改用 B 再校准并勾选启用，实际普通切片输出 235°C 和唯一的 PA 值 0.036。用新预设服务重读磁盘，B 为 229°C 和已启用的 0.036，未保存的温度编辑仍留在界面。
- `calibrationSaveToPresetWritesPresetValues` 验证双列、单值扩展和工程隔离。工程 A 已保存的结果不能写进工程 B 同名内嵌耗材。历史缺少可跨重开验证的工程身份，保留查看能力，禁止向内嵌预设回写。新记录另存来源标志，避免内嵌记录误写同名用户预设。
- 证据为 `build/mac25-wiH4dn/run.log` 与 `build/mac25metal-ayONeJ/run.log`。Cocoa/Metal 验证 PA 线和图案的确认与勾选操作，载入同 K 的其他耗材记录时清除勾选。未连接打印机，未验证固件和实际打印。

本批 macOS 27.0 全量构建和离屏 CTest 29/29，Qt 统计 1,359 通过、零失败、零跳过，用时 267.94 秒。排除单独验收的 VisualRegressionTests。日志未见 VisibilityFilter 绑定告警、TypeError 或 ReferenceError。对照 MAC-23 和本批同机三次 PerfBench，40 万面切片中位数 495 → 485 ms，预览解析 34 → 34 ms，200 万面加载 49 → 53 ms（首轮均 109 ms，后两轮 48、49 → 53、50 ms）。三次样本不足以断定加载变化趋势。

证据目录为 `build/mac25batch-cNnqrE`。临时签名 DMG 的 SHA-256 为 `efaa4377ff49fef52deeffad83011d838afa85f25d08fccdf15166c208056bd4`。隔离安装副本通过 283 个 arm64 文件检查、命令行工程往返和 248,476 字节 G-code 验证。本批 Metal 操作使用测试窗口，尚未在该 DMG 副本重跑完整 GUI 流程。

### MAC-26 换机工艺与首启封面

- `70190299` 的临时签名 DMG 另做隔离安装，目录 `build/mac25gui-v2U43H/install`。GUI 可执行文件 SHA-256 为 `b3488dd847d9241f108794b6e615a604cb9adec85d540a34ff9b7407f30cd13b`。首启向导选择 K1C 0.4，正常关闭后用相同隔离 HOME 加载 input.stl，确认 Generic PLA @K1C-all、0.20mm Standard @Creality K1C。预览显示 100 层、5,412 条移动和 20 分 9 秒。原生保存框已预选 jobs 和 input_PLA_20m9s，未能取得焦点，尚无 GUI 输出。sample_PLA_20m9s.gcode 是安装验证 CLI 的产物。保留此窗口，后续候选包仍须重验 GUI 导出及重开。
- `presetDefaultsFollowSelectedPrinter` 经过侧栏同一 requestCurrentPrinterPreset 入口。修改前实际返回 0.08mm Extra Fine。对照 PresetBundle.cpp 的 PreferedPrintProfileMatch，修复后 K1C 0.4 → CR-10 0.4 → K1C 0.4 保留 Standard 0.20，验证机器、喷嘴、耗材槽及合并层高。切换到有对应 Optimal 的机器保留 0.16，没有对应 Fine 0.12 时选 CR-10 默认 Standard 0.20。
- 首启旧安装版只绘制通用图标。依据 WebGuideDialog.cpp 1397–1411，使用厂商目录、printer_model 和 _cover.png 查找封面，缺图时显示原图标。`firstRunOnboardingConfigWizardToSliceFlow:vendor` 检验本地 URL 和真实图片替换占位图，再继续向导、导入与切片。实看 `build/mac26metal-pa8dpx/wizard-covers.png` 首行四款 CR-10 使用各自机型图片。
- 修改后证据在 `build/mac25gui-v2U43H/extended26.log` 和 `build/mac26metal-pa8dpx/run.log`，离屏六个视图模型用例和两条向导流程、原生 Metal 厂商流程通过。本项的合并态门禁与新版 DMG 见 MAC-27。

### MAC-27 换机时的编辑保护和多槽兼容

- `build/mac27preset/before.log` 记录两处原始失败。K1C 0.4 切换到 CR-10 0.4 时，耗材和工艺均有编辑却直接换机，且第二槽仍是 CR-PETG @K1C-all。
- `configUnsavedTransitionsQueueAndCancelPendingChanges` 检查耗材 237°C、工艺 0.22 mm 在首个弹窗取消、丢弃耗材后于第二个弹窗取消两种情况下均保留。逐层确认后才切换。另存失败留在本层，成功的两份副本用新服务从磁盘回读。`sidebarPrinterSwitchGuardsDependentEdits` 在真实侧栏触发 activated 信号，实际点击丢弃，按 Escape 取消，再依次确认。禁止把耗材或工艺的设置转移到打印机预设。
- 按 PresetBundle.cpp 8796–8817、8885–8897 对工程中的每个物理槽独立匹配，保留兼容项、颜色、槽位顺序和混色引用。`presetDefaultsFollowSelectedPrinter` 核对 K1C → CR-10 → K1C，第二槽 CR-PETG 的引擎配置分别为 250 → 220 → 250°C、流量比 0.95 → 0.98 → 0.95、最大体积速度 18 → 12 → 18 mm³/s。此项读取 SliceConfigBuilder 构造的真实配置，尚未用双材料实物打印。手选不兼容的第二槽时，按槽提示与整体校验均显示对应耗材。
- 定向离屏日志位于 `build/mac27preset/{vm,ui,audit}.log`，原生侧栏和向导验收见 `build/mac27metal-5LLv1f/run.log`。使用独立测试进程和配置目录。未在上批仍打开的系统导出框发送输入。

MAC-26 与 MAC-27 在 macOS 27.0 合并验收，全量构建和离屏 CTest 29/29，Qt 统计 1,360 通过、零失败、零跳过，用时 310.00 秒。单独验收的 VisualRegressionTests 未纳入。见 `build/mac27batch-B2zUtu`。对照 MAC-25，本机三轮 PerfBench 中位数，200 万面加载 53 → 53 ms，40 万面切片 485 → 483 ms，预览解析 34 → 33 ms。临时签名 DMG 的 SHA-256 为 `95ae92bf305807ade6f438b9e79e8dc39b9af72c67f020e4185f3982b3b7da89`，隔离副本通过 283 个 arm64 文件校验、CLI 工程保存与重开、248,476 字节 G-code 校验。新版 DMG 原生窗口导出、重开尚待验证。

### MAC-28 多槽工程与命令行切片

- `CliTests::dualFilamentSliceAndProjectReload` 把 Block20XY 的六类挤出角色分配给第二槽。K1C 0.4 使用 Generic PLA 与 HP Ultra PLA，直接切片和从 3MF 重开均检查 `T1`、`M109 S230`、两列温度与流量。显式覆盖时检查 `M109 S233`、保留首槽自定义颜色、补齐第二槽颜色。替换为 CR-PETG 时应报告温度不兼容且无 G-code。另测 65 项耗材、颜色或喷头输入均拒绝。
- `ViewModelSmokeTests::presetDefaultsFollowSelectedPrinter` 连续还原两次工程参数，检查喷头变体与自索引列数、213/247°C 的保存值及引擎配置。只换第二槽为 TPU 后应为 213/220°C。`filamentSlotVectorResizesAndPersistsWithProject` 从三槽删除中间槽，核对两方向冲刷量 300/310 及装卸量，再恢复三槽快照。`projectOnlyPresetsFollowProjectLifetime` 用含分号的内嵌耗材名保存并读取真实 3MF。
- 上游依据为 `PresetBundle::full_fff_config` 的逐耗材变体排列，以及 `PresetBundle.cpp:8644–8690` 的冲刷矩阵尺寸与删除映射。以上检查覆盖生成的打印指令，不含实机打印。
- 三槽同用 Generic PLA 且工程温度为 220/230/220°C 时，删除首槽应保留 230/220°C，撤销应恢复原三列。

2026-12-17，macOS 27.0 Release，证据目录 `build/mac28final-7Dg2TN`。与 MAC-27 同机三轮 PerfBench 中位数对照，200 万面加载 53 → 51 ms，40 万面切片 483 → 481 ms，预览解析 33 → 34 ms。临时签名 DMG 的 SHA-256 为 `4645507b4f9e70c8e576f2cda4896f4d30551ca0dfe6beee08e5aa178bdb2654`，隔离安装通过 283 个 arm64 文件审计和 248,476 字节单槽 G-code 校验。另从只读挂载卷运行包内 CLI，双槽直接切片与重开 3MF 后各 8,970 条可执行指令，去注释及行首尾空白后逐条相同，按 LF 连接的 SHA-256 均为 `abf619cbdfa5d9e4d53bc4fb3606d89e4404d988848875722304f56948ad71fd`。本版原生 GUI 保存及重开待验。

最终构建后，离屏 CTest 29/29 通过，Qt 统计 1,366 通过、零失败、零跳过，耗时 341.89 秒。按 macOS 构建规则排除 Windows 视觉基线套件 VisualRegressionTests。

### MAC-29 单槽温度恢复

上游 `PresetBundle.cpp:6357–6375` 将单槽工程参数交给耗材预设。原先 GUI 重开时把单元素数组读成标量后归到工艺层，随后切片重新注入耗材预设，手改温度被覆盖。`ViewModelSmokeTests::sliceSettingsIdsFollowSelectionsAndProjectReload` 在修复前实切失败，修复后通过。保存和重开真实 3MF 后，G-code 含普通层 213°C、首层 215°C 以及独立指令 `M109 S215`。`presetDefaultsFollowSelectedPrinter` 另验从两槽删除首槽后重载工程参数，保留 PETG 的 247°C，切回 PLA 时恢复 220°C。证据见 `build/mac29-95mMD9/{before,vm}.log`。

### MAC-30 AI 端点与会话隔离

- `ViewModelSmokeTests::aiApiKeyFollowsSavedOrigin` 使用隔离 QSettings 验证旧配置、切换地址、持久化、返回原来源、清空地址、重置和取消。
- `AppToolTests::nativeAiRuntimeAllowsKeylessLoopbackOnly` 离线捕获请求，覆盖本机免密钥、带密钥时拒绝非法地址、路径和查询参数、切换地址中止旧请求、历史隔离、迟到响应及 Qt 同源重定向策略。未连接外部模型，未实测 HTTP 重定向服务器。
- `QmlInteractiveUiTests::aiEntrySettingsAndKeyboardReturn` 验证入口、键盘焦点、切换到本地服务后隐藏原密钥及清空地址后禁用密钥框。见 `build/mac29-95mMD9/ai30-*.log`。六语种 lrelease 通过，五个外语目录严格审计各覆盖 3,741 条源文案。中文资源沿用源文回退，lrelease 忽略 1,269 项。

### MAC-31 顶栏文字可读性

`QmlInteractiveUiTests::aiEntrySettingsAndKeyboardReturn` 在浅色主题 1440×900 离屏窗口验证点击、键盘切换、深链和焦点返回。对照 `build/mac30final-fNXrmn/shots/ai-guide.png` 和 `build/mac31final-uhGb5L/shots/ai-guide.png`。将截图转到 sRGB，用相对亮度计算 [1215,1241) × [8,25) 内像素对背景 (1216,8) 的最大对比度，AI 字样从 1.33∶1 提高到 11.05∶1。此结果只描述该截图，未验证完整无障碍合规或实屏效果。

MAC-29 至 MAC-31 合并态性能见 `build/mac31final-uhGb5L`。与 MAC-28 同机三轮中位数对照，200 万面加载 51 → 51 ms，40 万面切片 481 → 477 ms，预览解析 34 → 33 ms。

在 `mac31final-uhGb5L` 的全量测试中，自定义偏移床面用例曾在纠正无效高度后等不到完成状态。原用例独立运行五次通过，无法确认单次失败的原因。测试现在等弹窗打开、错误行插入后的新帧，并核对完成按钮两次实际点击及保存错误。厂商、自定义两行共五轮通过，未调整超时。最终全量重编检查与离屏 CTest 见 `build/mac31gate-cPeULM`，29/29，Qt 统计 1,367 通过、零失败、零跳过，275.84 秒，未含 Windows 视觉基线。

临时签名 DMG SHA-256 为 `54cf4c9a55de46d38e91cab9dc78dd105afd62338456c96c506574daae349ed2`，向导测试调整后复核摘要不变。隔离安装通过 283 个 arm64 文件审计、工程往返及 248,476 字节 G-code 校验。另从挂载卷运行包内 CLI，单槽生成 M109 S215，双槽直接与重开切片各 8,970 条指令，与 MAC-28 的指令摘要相同。本次未操作桌面，当前安装版的 Metal 与原生保存框仍待验证。

### MAC-32 动态文案

对照上游 `HintNotification.cpp` 的整段提示翻译。用 `scripts/i18n_audit.py --locale en --strict` 及 ja、ko、de、fr 核对 3,784 条源文案，含 JSON 的 38 条提示。六份目录用 lrelease 编译，提示的数字、标签和换行与源文案一致。中文目录有 1,269 条使用源文案回退。

`QmlInteractiveUiTests` 的 `translatedWorkflowAndAiGuide` 在同一窗口切换六种语言、1100×700 和 1440×900 两种尺寸，验证首页首条标题、AI 首条建议及帮助弹窗翻页。`translatedHintKeepsNotificationIdentity` 验证错误消息、历史条目和未读数。离屏截图在本机 `build/mac32-local/shots`，英文图另核对未命名标题。用户工程名沿用非空名称的分支经源码检查，未另做六语种改名实测。

macOS 27.0 本机 `build/mac32final-TYLa6h` 全量构建通过，离屏 CTest 排除 VisualRegressionTests 后 29/29 通过，QtTest 汇总 1,368 通过、无失败或跳过。三轮中位数对照 MAC-31，200 万面加载 51 → 49 ms，40 万面切片 477 → 478 ms，预览解析 33 → 34 ms。临时签名 DMG 的 SHA-256 为 `3f66eda7d9c489f4594db5afc03e99c0ae595abd8367b6f6777ae0a346a4de43`。隔离安装检查 283 个 arm64 Mach-O，CLI 输出 248,476 字节。挂载包内 CLI 重开单槽工程保留 213/215°C，双槽 8,970 条指令逐条相同。未在该包复验原生 GUI 保存或 Metal 画面。

### MAC-33 工程保存状态与草稿归属

上游 `Plater.cpp` 保存成功后调用 `remove_backup`。Qt 异步保存期间仍允许编辑，保存基线必须对应派发时的内容。退出守卫读取 `ProjectViewModel::isDirty`。

- 修复前 `build/mac33/red.log` 复现三处失败。已有配置下保存后、新向导下新建后仍残留恢复标记，另存期间仅改第二槽颜色后工程状态也错误地显示已保存。
- `ViewModelSmokeTests::firstModelImportEnablesAutoSave` 直接检查标记与快照。`projectOnlyPresetsFollowProjectLifetime` 覆盖改色和复原、失败后恢复、拒绝覆盖恢复文件、另存与重开、同名内嵌耗材 PA 改为 0.037 和复原。PA 用例从存储服务写入并通知配置层，未操作校准窗口。`ServiceSeamTests` 验证其他活动会话、待决恢复和再次崩溃的归属保护。
- 以最终 `build/mac33pa-ehf7Pe` 为准。macOS 27.0 全量编译，离屏 CTest 排除 VisualRegressionTests 后 29/29，342.69 秒，QtTest 1,368 通过，0 失败、0 跳过。五种外语严格审计各覆盖 3,785 条。与 MAC-32 同机三轮中位数相比，200 万面加载 49 → 52 ms，40 万面切片 478 → 484 ms，预览解析 34 → 33 ms。
- 临时签名 DMG 的 SHA-256 为 `f3fee635be0b1158539c12c5270d56892def0b8f2e2e2d54995d21a1ce458731`。隔离安装验证 283 个 arm64 Mach-O，生成 248,476 字节 G-code。包内 CLI 单槽工程重开保留 213/215°C，双槽 8,970 条指令一致。未操作实屏退出弹窗、系统保存框或 Metal 窗口。

### MAC-34 次槽校准覆盖

上游 `PrintConfig.cpp` 的 `filament_options_with_variant` 包含流量与 PA，`GCode::set_filament_pressure_advance` 按实际耗材列的启用状态发指令。校准保存必须同时处理预设和重开工程带来的槽位覆盖。多列布局已改变、历史缺少必要工具身份或数据长度不匹配时拒绝写入。

- `build/mac34-HstlTt/before.log` 复现第二槽保存成功后旧工程值 0.019 仍遮蔽新值 0.037。`ViewModelSmokeTests::calibrationPaLineUsesSelectedFilamentForSliceAndSave` 通过校准历史明确启用并写入，重存和重开后实切核对 PA 和喷温。第一槽不变，第二槽工程 233°C、预设 229°C。`calibrationSaveToPresetWritesPresetValues` 验证流量值展开和喷嘴列重排保护。
- `build/mac34final-R2wTyY` 的 macOS 27.0 全量构建及离屏 CTest 排除 VisualRegressionTests 后 29/29，336.67 秒，QtTest 1,368 通过、零失败和跳过。三轮中位数与 MAC-33 对照，200 万面加载 52 → 49 ms，40 万面切片 484 → 481 ms，预览解析 33 → 34 ms。
- 临时签名 DMG 的 SHA-256 为 `26920db8be1e26dd082190109ea6cb561fe9f87913d3bcb73a27c43f11d733cb`。隔离安装验证 283 个 arm64 Mach-O，生成 248,476 字节 G-code。另用包内 CLI 对 Block20XY 指定双槽 PA 0.014/0.037，仅第二槽启用。重开前后各一条 `SET_PRESSURE_ADVANCE ADVANCE=0.037`，8,971 条指令一致。单槽重开保持 213/215°C。本轮未操作原生保存框、Metal 窗口或实物打印。

### MAC-35 导出结果归属和失败保护

上游 `BackgroundSlicingProcess.cpp:865–888`、`PostProcessor.cpp:400–510` 在副本上执行后处理并读取输出名。参照 `Plater.cpp` 的覆盖确认，目录批量导出先核对全部冲突，再逐盘提交。中途某盘失败时保留此前已成功的盘，停止后续盘。

- `build/mac35-TBI0tR/log` 和 `build/mac35-MZavDY/log` 使用 Block20XY、预置同名 G-code 和退出码 7 的脚本。旧版报错后原件消失，修正版返回失败且保留原文。`CliTests::testExportGcode3mfPerPlate` 检查改名后的文件与切片包，脚本仅执行一次。
- `E2EWorkflowTests` 的后处理、批量失败与跨卷用例覆盖目标原件、同名 .tmp、源切片、归档内 G-code、确认后重写和预检后出现的新文件。
- `QmlInteractiveUiTests::previewPlateSwitchRendersActiveResult` 用两份切片验证切盘、重切时的结果身份。首次确认期间同名文件从一个变为两个，第二次提示取消后两份原件均保留。
- `build/mac35final-oG7cHd` 在 macOS 27.0 全量构建，离屏 CTest 排除 VisualRegressionTests 后 29/29 通过，356.78 秒，QtTest 1,368 通过、零失败和跳过。同机三轮中位数对照 MAC-34，200 万面加载 49 → 50 ms，40 万面切片 481 → 479 ms，预览解析 34 → 35 ms。
- 首次隔离安装空间不足，清理已卸载的测试镜像后重新打包通过。临时签名 DMG 的 SHA-256 为 `c4c41b044fbeb8a74138d6c8bebe0b676b320de28d46ce5e3c4a93e34f2d4f4c`，隔离安装核对 283 个 arm64 Mach-O 和 248,476 字节 G-code。另从只读挂载的包运行 CLI，双槽重开前后 8,971 条指令一致，单槽保持 213/215°C，故意报错的脚本保留目标原件。未复测原生 Save 按钮、Metal 画面或实物打印。

### MAC-36 多实例草稿隔离

固定上游 `Model.cpp:1120–1131` 按进程和模型隔离目录，`bbs_3mf.cpp:9820–9837` 在恢复前检查所有权。Qt 版显式允许多实例时，原先所有进程共享一份恢复文件和会话标记。现在每个自动保存会话创建独立目录并持有独占锁，仍读取旧版平铺目录。仅检查已发布的快照，标记缺失或损坏时按文件时间提示。放弃后检查下一份，成功恢复后其他草稿保留供下次启动。

- `ServiceSeamTests::autoSaveIsolatesAndClaimsDrafts` 交错写两份草稿，检查退出清理、存活时排他、遗失及损坏标记。`recoveryReclaimsCrashedWriter` 用独立进程在写入后直接退出，保留锁文件供下一实例接管。再用上一轮快照验证异步写入期间退役后不会重新发布。
- `ViewModelSmokeTests::projectOnlyPresetsFollowProjectLifetime` 通过实际 3MF 保存和恢复验证含工程预设的草稿。`QmlInteractiveUiTests::recoveryPromptsForEachDiscardedDraft` 在隔离目录放入两份无标记测试文件，核对启动后的通知、Esc 不会静默关闭提示、两次点击分别只清理选中的文件。

### MAC-37 切片包覆盖确认

对照上游 `Plater.cpp:19648–19670`。输入 `job` 或 `job.gcode` 都补成 `job.gcode.3mf`，原生保存框没有确认过补全后的路径，若文件存在要再次确认。`ViewModelSmokeTests::gcode3mfAllPlatesArchiveAndFailureSemantics` 检查两个可能路径上的原件和确认后归档。单盘窗口用中文、空格、# 和 % 检查最终名称和取消后的原件。

MAC-36 和 MAC-37 共用 `build/mac36final-Nkmx1T`。macOS 27.0 全量编译及离屏 CTest 排除 VisualRegressionTests 后 29/29 通过，349.31 秒，QtTest 1,373 通过、零失败和跳过。五个外语目录各覆盖 3,791 条源文。临时签名 DMG SHA-256 为 `ae3580080e8bf414ff41dbe722aa7fd9ed696330c8c273905c3d8d2ec88deee7`，隔离安装复核 283 个 arm64 Mach-O、工程往返和 248,476 字节 G-code。未进行双 GUI 进程实机崩溃、原生保存框或 Metal 复验。

### MAC-38 输入整形和转角塔

上游 `calib_dlg.cpp:1270,1338,1536` 将阻尼 0.15 作为频率塔默认输入，RepRapFirmware 使用单一频率。`GCode.cpp:6913–6943` 与 `GCodeWriter.cpp:656–688` 决定实际输出。此前 UI 字段默认 0.15 但分发起点为 0，Klipper 省略阻尼指令，见 `build/mac38-run/before.log`。修正后 `motionCalibrationTowerSweeps` 从空工程加载真实 DRC 并按物理层检查指令，末层螺旋收尾重复高度合并统计。

- Klipper 振纹塔发双轴 0.150 阻尼并扫描 15–110 Hz。快速塔发 X 37、Y 53 Hz 并扫描阻尼至 0.400。RepRapFirmware 以同样的分轴输入检查全局 M593，拒绝隐藏的 53 Hz 覆盖 37 Hz。
- Marlin 2 选择 SCV-V2，原机器转角偏差 0.05，检查 M205 J 扫描至 0.250。三种 DRC 已同固定上游逐个核对 SHA-256。此处验证平床 G-code，未验证皮带机和实物。

### MAC-39 公差样件

按固定上游 `GUI_Factories.cpp:648–682` 使用 `handy_models/OrcaToleranceTest.drc`。校准页快捷入口和右键入口共用模型导入，保留已有项目路径，无自动切片。`calibrationToleranceAppendsToActivePlate` 验证第二盘追加、首盘保留、撤销重做和旧 PA 结果清理。`toleranceShortcutImportsSliceableModel` 验证空工程从校准页点击、返回准备页，在没有外部来源路径时手动切片成功。可在源码树外运行该离屏用例，防止从当前目录误读样件。

MAC-38 和 MAC-39 共用 `build/mac38final-VsuQio`。macOS 27.0 全量编译，离屏 CTest 排除 VisualRegressionTests 后 29/29 通过，337.93 秒，QtTest 1,379 通过、零失败和跳过。五个外语目录各覆盖 3,792 条源文。三轮同机中位数对照 MAC-35，200 万面加载 50 → 53 ms、排版 213 → 214 ms，40 万面切片 479 → 480 ms、预览解析 35 → 33 ms。

临时签名 DMG SHA-256 为 `5bf254e1a896550b9411d87f14365da2c1d581216c374b99b4d31ff332d97c71`。隔离安装核对 283 个 arm64 Mach-O、11 个上游样件、工程往返和 248,476 字节 G-code。另将离屏测试程序置于独立 MacOS 目录，同级 Resources 指向只读挂载的 DMG 资源，空白工作目录下跑通公差样件入口与实切。未操作安装版原生窗口或实物打印。

### MAC-40 皮带机校准

固定上游 `40c05129` 的 `Plater.cpp:16712–16853` 对倾斜带面反向旋转单实例并指定手动混合树支撑。该版本的 `TreeSupport::generate` 未生成模型首层下方的楔形支撑。修复前 45° X 回抽塔首层 Z 为 55.1185 mm，支撑路径数为零。补丁 0027 仅在皮带校准的手动混合树路径下延伸首层轮廓，按倾斜带面逐层裁剪，沿用树支撑填充。温度塔走 `Plater.cpp:17410–17520,17603–17694` 的独立路径。

- `E2EWorkflowTests retractionTowerSlicesWithIsolatedOverrides` 同测平床和 X 轴 45° 皮带。支撑先于模型挤出，随后按模型底面计算 32 层至 6.4 mm，检查实际负 E 动作。首个模型层的 `;HEIGHT:` 包含 0.2 mm 支撑间隙和 0.2 mm 层厚，依据 `GCode.cpp:6774`。
- `temperatureTowerUsesDescendingBands` 检查标准塔三个分块名和实际 230、225、220 ℃ 指令，原工程保留单一模型。`beltTemperatureOverhangUsesEmbossedZones` 在导入前拒绝无刻字资源的 230–220 ℃ 悬垂塔，实切 230–190 ℃ 并检查 8 次 M104 降温。
- `ViewModelSmokeTests calibrationDialogParamsMatchUpstreamDialogs` 验证缺资源时拒绝启动，以及从皮带机切回平床后清除悬垂选择。PA 线和图案保留机型限制。

macOS 27.0 验收记录在 `build/mac40final-JHcPSy`。原生全量构建通过，离屏 CTest 排除 VisualRegressionTests 后 29/29 通过（341.63 秒），含 PatchStateCheck，Qt 用例 1382 通过、0 失败、0 跳过。三轮 PerfBench 的 200 万面加载、40 万面切片和预览解析中位数依次为 48、480、35 ms，上一轮为 53、480、33 ms。临时签名 DMG 的 283 个 arm64 文件、隔离安装、CLI 工程往返和 248476 字节 G-code 通过。尚未验证 Y 轴皮带、多件校准排布和实体打印效果，原生 GUI 保存仍待实机验收。

#### 多件流量样件与 Y 轴回抽

`flowRateCoarseThenFineWithoutClearingPlate` 以有限矩形床实切 9 件粗调和 10 件精调。原排布固定沿 Y 拉开，Y 轴正 45° 的两件样件挤出范围重叠 17.4146 mm。新排布按实际轴向计算楔形支撑超出旋转底面的距离，原底面宽度为 D 时该距离为 D × sin²θ / cosθ。X 轴 60° 用 220 × 300 mm，Y 轴 ±45° 用 220 × 220 mm。测试从 G-code 正挤出段反算床面范围，检查支撑和样件均在床内、件间至少 5 mm。用切片平面上的路径长度核对每件顶面 E/mm 与零修正样件之比，误差小于 0.002。回抽塔增加 Y 轴 ±45°，用绝对 Z 相减后再取整，核实带面上下两种基准。

`build/mac40grid-u3m4Bs` 的 macOS 27.0 全量构建与离屏 CTest（排除 VisualRegressionTests）29/29 通过，341.85 秒，Qt 用例 1387 通过、0 失败、0 跳过。三轮同机 PerfBench 加载、切片与预览解析中位数为 51、484、33 ms。临时签名 DMG 隔离安装、283 个 arm64 文件、CLI 工程往返及导出通过。未覆盖非矩形床、非零盘原点、负 X 倾角和实体打印。安装版 GUI 仍待实机验收。

### MAC-41 至 MAC-43 工程与校准保护

- `ViewModelSmokeTests plainImportIntoMultiPlateProjectKeepsOtherPlates multiPlateFullStateRoundTrip` 覆盖首个 STL 导入已有两盘的空工程。检查选中第二盘、第一盘为空、盘名、床类型、耗材映射快照和对象归属。经 `loadFile` 和 `loadProject` 分别读取 3MF，确认盘级 0.16 mm 覆盖全局 0.2 mm，20 mm 样件实切 125 层。另查 0.25 mm 和不可打印盘，缺字段会失败。
- `E2EWorkflowTests calibrationTowerRefusesBusyProjectAndCancelsPendingLoad flowRateCoarseThenFineWithoutClearingPlate` 覆盖导入通知中取消、采纳后取消、切片失败重试、盘级编辑保护和流量精调取消后重试。先注册的完成回调启动普通导入，再取消校准，两个加载都应成功且不派发校准切片。
- `volumetricTowerUsesPhysicalFlow` 检查标准床、窄床、偏移床的单塔中心、盘数与实切流量。`beltTemperatureOverhangUsesEmbossedZones` 另查皮带机单塔盘数和降温动作。单塔切片前会按校准类型调整几何，导入阶段不按原始尺寸另开空盘。
- 手工构造兼容性输入时，先以 CLI 导出 Block20XY，再用 zipfile 替换 `Metadata/owzx_plate_state.json`。省略该条目期望 100 层。设置第 0 盘 `processOverrides` 中层高和首层高为字符串 `0.16`、墙数为 `4`，期望 125 层。改成 `0.16oops` 和 `0` 时应回到 100 层且保留四道墙。仅覆盖盘层高及墙数时，再分别通过命令行和设置文件指定 0.25 mm，直接切片及另存重开都应为 80 层、四道墙。

`build/mac43release-1KGltl` 记录 macOS 27.0 全量构建、离屏 CTest（排除 VisualRegressionTests）29/29 通过，共 346.46 秒，Qt 用例 1,387 通过、0 失败、0 跳过。三轮同机 PerfBench 的 200 万面加载、40 万面切片和预览解析中位数为 49、499、33 ms。MAC-40 对照为 51、484、33 ms，切片三次分别为 499、521、480 ms，样本不足以判断稳定趋势。

临时签名 DMG SHA-256 为 `198da95253e92ac975fd6d2e5a5912e1d827d5db2020b3de890fb9710fd691e4`。隔离安装检查 283 个 arm64 文件，工程往返和导出 248,476 字节 G-code 通过。只读挂载后使用包内 CLI 完成上述五组输入及两次另存重开，产物在 `sidecar-uuzdroer`。本批未复验 Metal 实屏或原生保存框。

### MAC-44 校准历史与 MAC-45 喷嘴切换

上游 `CaliHistoryDialog.cpp:472、492、1030` 按行处理校准记录。OWzx 离线历史保存在本机 JSON 中。原来的删改会清空列表再逐行写回，遗漏其他记录的 `projectFilament`。现在记录保存类型 ID、是否有实测读数及耗材来源。旧版历史已丢失的来源无法仅凭同名耗材还原。

- `ViewModelSmokeTests::calibrationHistoryPersistsAcrossServiceInstances` 检查单次变更通知、拒绝编辑旧自动读数、删除其他记录、改名与重开。回放工程耗材的 0.041 时，同名个人耗材必须保持 0.013。将测试历史文件暂换成目录，检查写入失败后列表和通知。
- `QmlInteractiveUiTests towerDialogValidatesAndStarts:paLine` 实切后在窗口编辑历史。仅改名时保留 0.0014，拒绝带尾字符的数值，接受逗号小数。
- `ViewModelSmokeTests::presetDefaultsFollowSelectedPrinter` 用 K1C 共用工艺和双槽工程参数恢复编辑器状态。旧代码换到 0.6 mm 时，机器层为 0.6，引擎仍为 0.4，见 `build/mac45-run/home-MfmEF0/tests.log`。修复依据为 `Preset.cpp:1746–1755` 的机器、运动限制和喷嘴参数集合。检查切换前后编辑层和引擎实际配置，保持 0.22 mm 层高和两个耗材槽。该用例直接恢复工程参数，独立的 3MF 与 G-code 验证见 `createdPrinterReopensWithOffsetBedAndCompatibleTemplates`。
- `AppToolTests::calibrationHistoryToolsRoundTrip` 用隔离配置调用本地工具。缺失、非整数、字符串和越界索引均不得读取或删除第一条，正常索引加载 0.037 并可删除。无有效结果时保存应返回失败。未连接外部 AI 服务。

### MAC-46 打包与集成复验

`build/mac45verified-kDOCF4` 对应 macOS 27.0 Release 构建。排除 Windows 基线 VisualRegressionTests 的离屏 CTest 全部 29 套通过（357.62 秒），Qt 用例 1,388 通过、零失败、零跳过。三轮 PerfBench 的 200 万面加载、40 万面切片、预览解析中位数为 50、482、34 ms。六个翻译目录可编译，五个非中文目录严格审计各覆盖 3,796 条。中文目录仍有 1,269 条未译源文由 Qt 回退。

并行运行的首次打包在 ditto 复制安装包时遇到磁盘空间不足，整条组合命令退出 1，见 `package.log`。应用与测试未改动。打包脚本改为先释放刚生成且已封装进镜像的临时应用，再展开隔离副本。`bash -n` 及 `test_mac_bundle.py` 8 项通过，同一构建重新临时签名打包、验证 283 个 arm64 文件、隔离安装、CLI 工程往返和导出 248,476 字节 G-code 通过，见 `repack.log`。DMG SHA-256 为 `43fc302244a4018fa5a51ff7e029a14098cdf06ec6588968303d0ea945f88800`。未在此版复测 Metal 与原生保存框。

### MAC-47 多语言与 MAC-48 本地 AI

- `QmlInteractiveUiTests::translatedWorkflowAndAiGuide` 原先从中文切至英文后，输入整形标题仍是中文。按稳定 ID 更新校准目录后，离屏窗口依次切换英、日、韩、德、法和中文，校验选中标题、参数标签和模型名称，X 起始频率保持 23。中文界面同时检查“测试模型”。
- 对六个目录分别运行 `python3 -B scripts/i18n_audit.py --locale <locale> --strict` 与 `lrelease`。同一批 3,797 个源键，原中文目录报 123 个缺口，补译 118 项，另 5 项保留品牌、缩写或单位。中文按源文回退 1,442 项。六种语言均无审计错误或重复告警。占位符负例检查重复次数和本地化标记，允许重排。自动审计无法判断所有译文的自然程度。
- `AppToolTests::nativeAiRuntimeAcceptsChunkedJson` 将两种协议的 UTF-8 回复逐字节送入运行时，验证聊天模型最终显示“打印板”、服务错误与空回答，以及工具调用取消后工程不变。通过进程内请求接口注入响应，未访问网络或读取个人密钥。

首次合跑 `build/mac48final-Rc1UHY` 为 28/29。图元尺寸复选框和打印主机模拟响应的测试仍查找英文，图元流程提前退出后多条窗口用例报告空引用。改用各自 Qt 上下文的翻译文本后，三项组合复测及 `build/mac48verified-09SfYa` 全量离屏复验通过。29/29 套，Qt Test 汇总 1,390 项通过，零失败、零跳过。按本机规则排除 VisualRegressionTests。

同机 PerfBench 各三轮，以上一批 `build/mac45verified-kDOCF4` 对照 `build/mac48final-Rc1UHY`，200 万面加载、40 万面切片与预览解析中位数由 50、482、34 ms 变为 48、485、35 ms。该批临时签名 DMG 的 SHA-256 为 `5944b7f8353737a676341902e08abdcb4259395bb5eafc217d2a7c6a806ce0c9`。隔离副本检查 283 个 arm64 文件，工程往返及 CLI 导出 248,476 字节通过。复验仅更改测试，镜像摘要复核一致。本候选的真实 Metal、安装版 GUI 及系统保存框流程仍待复验。

### MAC-49 通知队列与 MAC-50 主标签切换

- 上游 `NotificationManager.cpp:2238–2245、3294` 遍历所有活动通知关闭或更新同类消息。Qt 版同时显示六条，满额后也应保留每条待显示通知的原始顺序和身份。`ViewModelSmokeTests::notificationStackOrdersCompressesAndDismissesById` 在满额时交替发送进度和普通重复消息，检查第一条弹出的是切片完成，接着才是普通消息。另覆盖导入成功保留其他通知、切片中关闭通知、排队时收到切片失败。这里直接向服务发送结束信号，取消与失败共用清理路径，未单独触发真实切片取消。
- 上游 `Shortcuts.cpp:33–36、179–180` 在 Mac 用物理 Control，避免占用系统的 Command+Tab。`QmlInteractiveUiTests::shellShortcutContextRouting` 按平台核对注册序列，向当前离屏窗口发送 Tab 加 Qt Meta 以及 Tab 加 Qt Meta、Shift，确认从首页进入准备页再返回。核查其他平台仍注册 Qt Ctrl。离屏按键验证不覆盖 macOS 原生窗口焦点和系统快捷键拦截。

首次合跑 `build/mac50verified-SugKUd` 暴露预设包导出用例继承满额通知的问题。复用画布测试的通知清理步骤，在导出前清空前序用例的消息，检查导出后仅有一条通知且含完整中文路径。定向复测 `build/mac50-oKiqpk` 与全量离屏复验 `build/mac50verified-fWe0m6` 通过，29/29 套、Qt Test 合计 1,390 项，零失败、零跳过，按本机规则排除 VisualRegressionTests。磁盘空间不足以重打包，MAC-48 的 DMG 不含本轮变更。

### MAC-51 删除键与 MAC-52 偏好设置

- 上游 `Shortcuts.cpp:38、84` 在 Mac 使用退格，`GLGizmoBrimEars.cpp:513` 优先处理耳点。修复前在 `shellShortcutContextRouting` 导入 Prusa.stl、放置并选中耳点，发送 Delete 后模型数从 1 降为 0，见 `build/mac52-LYveLX/ui.log`。窗口快捷键现与准备页键盘共用工具分派。保留正向 Delete，Mac 同时支持 ⌫。复测耳点清零、模型 ID 和数量不变，普通对象两种按键弹出确认并可取消，弹窗期间快捷键停用，编辑框退格清除所选文字。连接件优先路径与对象树尚未在安装版单独实发按键。
- 按 `Shortcuts.cpp:37、43、164` 区分 Mac ⌘, 与其他平台 Ctrl+P。在首页和校准页发送 Qt Control + Comma，检查偏好设置实际弹窗，排除只检查加载器可见性的假阳性。Mac 上 ⌘P 不再打开偏好设置。
- `build/mac52-M1ZanO` 定向按键和审计通过。`build/mac52verified-jm0OxM` 全量构建及离屏 CTest 29/29，通过 1,390 项、零失败、零跳过，排除 VisualRegressionTests。未重打 DMG，仍需原生键盘和安装版验收。

### MAC-53 测试缓存和安装包

`installIsolatedTestProfile` 在创建 QML 引擎前将 `QML_DISK_CACHE_PATH` 指向套件静态临时目录的子目录。保留编译缓存，测试内临时切换应用名不会改写该路径。仅影响使用这一隔离配置的测试进程。固定独立 HOME、CFFIXED_USER_HOME、TMPDIR 和 offscreen，运行 `QmlInteractiveUiTests shellShortcutContextRouting`。修复前 `build/mac53-7ezoK3` 退出后残留 115 个 qmlc，约 5.3 MiB。修复后 `build/mac53probe-OnapcQ` 每 250 ms 采样，运行中最多 115 个，正常退出后 0 个。未验证强制终止。

本机三轮 PerfBench 中位数对照 `build/mac48final-Rc1UHY`，200 万面加载 48 → 49 ms，40 万面切片 485 → 503 ms，预览解析 35 → 35 ms。新临时签名 DMG 的 SHA-256 为 `391efe8de2057c90f9693389aa0ed3e2d1c86d83218fca5473c1d03c61ef23ef`。含 MAC-49 至 MAC-52。隔离副本核验 283 个 arm64 文件、3MF 工程往返和 248,476 字节 G-code。安装版首启、原生保存框与 Metal 仍需在同版复验。

本轮构建、签名、安装、基准及测试日志位于 `build/mac53final-ibP948`。全量离屏 CTest 29/29，Qt Test 合计通过 1,390 项，零失败、零跳过，按本机规则排除 VisualRegressionTests。

### MAC-54 切片临时文件

原先每次切片按时间戳生成文件，服务销毁前目录持续累积。现在由写入者创建每盘的文件所有权，最后一个读者释放时只删除该内部文件，批次目录仅在空时移除。引擎暂存路径依据上游 GCode.cpp 的写入和改名流程。外部 G-code 不接管。初版每盘分目录导致同批目录断言失败（`build/mac54-7cjvPJ/plate.log`），保留断言并改为同批共享目录。

- PartPlateTests 复用真实切片，覆盖取消、重切、已完成的 future 持有旧文件、冷复用、单盘及多盘导出开始时清空结果。另存至同一目录的文件仍可读。
- ViewModelSmokeTests 的 gcode3mfAllPlatesArchiveAndFailureSemantics 在打包线程启动前清空两盘，解压后逐字节核对两份 G-code，并检查源文件回收。E2EWorkflowTests 验证另存副本清空后可重载、预览且继续保留。
- 本机 `build/mac54final-t29LHu` 全量构建与离屏 CTest 29/29，328.11 秒，按本机规则排除 VisualRegressionTests，Qt Test 1,390 项通过，零失败、零跳过。同机三轮 PerfBench 中位数对照 MAC-53，200 万面加载 49 → 51 ms，40 万面切片 503 → 482 ms，预览解析 35 → 34 ms。
- 临时签名 DMG SHA-256 为 `96a9e679e49cda1f7d113f632f4f672618c9256e2d6e6e7c093e32ecc0ff2aa5`。隔离安装验证 283 个 arm64 文件、工程往返和 248,476 字节 G-code。未实测设备上传、进程异常退出清理或本版原生窗口与 Metal。旧目录保持原状。

### MAC-55 和 MAC-56 导出保护

旧版 CLI 在隔离目录 `build/mac55before-TXdvwP` 对 Block20XY 副本执行 `--scale-to-fit 30,30,30 --export-stl`，输出目录等于输入目录，原件由 1,487 字节变为 684 字节。另以 `--filename_format ../model.3mf` 切片，输出目录外的 4 字节哨兵变成 250,022 字节的 G-code。

- `CliTests::testExportStlPreservesInputAndPreviousExport` 对同一输入两次缩放，保留原件及第一次导出，重载两个编号文件。`ViewModelSmokeTests::editorSinksAcceptDialogUrls` 检查混合大小写重复扩展名、中文目录、STL 和 DRC 重复导出及已有文件字节，另对照同步和异步 STL、OBJ。模型编码沿用上游，发布前分别检查二进制 STL 长度、OBJ 行数与结尾和 DRC 解码面数。在 CLI 子进程忽略 SIGXFSZ 并设置 RLIMIT_FSIZE 为 300 字节，STL 导出返回 250，原件字节未变，无半成品。未模拟 OBJ 或 DRC 磁盘写满。
- `CliTests::testSliceTemplateStaysInOutputDirectory` 实测目录外 3MF 和目录内同名 G-code 均保持原字节，新文件为 model(1).gcode。`E2EWorkflowTests::test_gcode_export_embeds_thumbnails_and_filename_format` 另测混合路径分隔符、错误扩展名、制表符与占位符。首次测试夹具的反斜线被上游 Config.cpp:150 解码消耗，修正转义后保留预期文件名断言。模板限制不改变用户显式选择路径和后处理脚本的独立规则。
- `build/mac55final-YI0lfC` 完整构建，离屏 CTest 29/29，335.74 秒，按本机规则排除 VisualRegressionTests。Qt Test 1,392 项通过，零失败和跳过。同机三轮 PerfBench 中位数对照 MAC-54，200 万面加载 51 → 50 ms，40 万面切片 482 → 483 ms，预览解析 34 → 35 ms。没有测量大型 DRC 导出的额外解码耗时和峰值内存。
- 临时签名 DMG SHA-256 为 `aa24d2c02b43c44665d8e3ef0a0e387e423c0323b0d4aaa850882e1953a834cf`。隔离安装验证 283 个 arm64 文件、工程往返和 248,476 字节 G-code。未复验本版原生窗口及 Metal。

### MAC-57 预设包导出与回读

旧版在 `build/mac57-vLsmTq` 复现目录冲突仍报告成功、损坏条目导致部分导入、顶栏拒绝本软件的目录包。修复依据包括固定上游 ExportPresetBundleDialog.cpp:228–242 的七项打印主机字段清理，以及 OWzx 既有两种 JSON 格式。目录包以清单为准，无清单的分类、散装 JSON 和 INI 仍走原有目录接口。

- `bundleImportCategoriesRoundTrip`、`bundleExportHonorsSelectedContents` 和旧版单文件包用例覆盖三类预设、跨目录条目、损坏文件、已存在的索引和预设、用户库磁盘冲突、忽略未选文件。检查两种导出均不含测试 API Key，尝试导出到原库后新服务仍能读到原值。
- `ad1ConvertedDialogsDecodeThroughBackend` 通过离屏 QML 目录选择框导出，首次冲突保留原字节和选择，再次提交成功。删除隔离测试耗材后通过顶栏处理函数读回清单，核对类别和流量比 0.973。未操作 macOS 原生文件框。
- `build/mac57-KWP2Oc` 定向通过。六个目录均可用 lrelease 编译，英德法日韩严格审计各覆盖 3,797 个源串。中文目录有 1,267 个源文回退项。首轮全量有一项审计依赖 var 声明，改为验证统一解码和传参后，`build/mac57verified-awmdIJ` 全量构建与离屏 CTest 29/29，282.12 秒，Qt Test 1,392 项通过，零失败和跳过，排除 VisualRegressionTests。
- `build/mac57final-WmaNSS` 同机三轮中位数对照 MAC-55，200 万面加载 50 → 51 ms，40 万面切片 483 → 485 ms，预览解析 35 → 34 ms。临时签名 DMG SHA-256 为 `f072ed697d02c94e88d443a4486fb95c90ccff0705d43baaefd48a67614c8875`。隔离安装核验 283 个 arm64 文件、工程往返和 248,476 字节 G-code。仅修正测试审计后复核 DMG 摘要未变。当前版本 Metal 与原生导出重开仍待实测。

### MAC-58 OrcaSlicer 原生预设导入

- `build/mac58-gXMdiE` 在隔离用户目录运行。E2E 用上游 DynamicPrintConfig::save_to_json 写工艺预设，导入后销毁源目录，重建服务再切片。G-code 记录 K1C 0.4 mm、导入的工艺名、0.16 mm 层高和三层墙。
- `nativePresetFilesImportAtomically` 覆盖耗材数组和跨类别字段过滤、子项在父项之前、父项缺失、重名及床面附件缺失。用 miniz 构造含真实 STL 和测试 SVG 的压缩包，删除源包后重开，核对床面路径与字节。四种扩展名共用该压缩包样本，尚未逐一验证官方桌面版生成的不同类型压缩包。
- `topbarPresetImportConflicts` 从顶栏打开离屏选择框并接受单个文件，多选列表从后端入口送入。实按取消、逐个及全部跳过和覆盖，在第二项按 Esc 时前一项也保持原值。离屏文件框关闭后显式激活测试窗口。未操作系统原生多选框。
- 首轮全量 `build/mac58final-9P3Mpk` 有一项提示翻译测试失败。共享通知栈满时提示会排队，测试现复用已有清理函数保证空栈起步。另在上游写出的工艺中置入非空后处理标记，确认导入后重开为空、真实切片的 plateSliceInfo 不带脚本。未执行该标记。该保护覆盖顶栏预设包读取路径，未核验其他工程或脚本来源。`build/mac58-6fxgvr` 三组定向测试通过。
- 最终 `build/mac58verified-TtsjH0` 全量构建和离屏 CTest 29/29 通过，排除 VisualRegressionTests，QtTest 统计 1,394 通过、零失败、零跳过。英德法日韩严格审计各覆盖 3,803 个源串。同机三轮中位数对照 MAC-57，200 万面加载 51 → 52 ms，40 万面切片 485 → 473 ms，预览解析 34 → 33 ms。
- 临时签名 DMG SHA-256 为 `49144e6955da39fdf7a2613732e683239d04b8d1f4d2c33d692061a85745fe5b`，安装检查通过 283 个 arm64 文件、隔离 CLI 工程保存重开、248,476 字节 G-code。该包的原生窗口和 Metal 尚未验收。

### MAC-59 原生预设导出

- `build/mac59-xZaDAq` 复现 K1C 旧版 thumbnails 数组无法写入字符串选项。按上游 Config.cpp:1034–1052 用逗号连接。`build/mac59-3ZbemL` 中上游完整导入器仅接受父项。PresetBundle.cpp:9240 的 BundleMetadata 以 id 确定目录，bundle_id 仅作显示名回退。现在两字段一致，压缩包按父项优先写入，包内继承使用上游 get_preset_canonical_name。未选中的用户父项不作为隐含导出项。
- `build/mac59-4e05Dv` 定向通过。使用隔离目录和真实 K1C 机型 JSON，在固定上游 PresetBundle::import_presets 中验证导出包的四个预设、两种缩略图尺寸、喷温、床面 STL 和 SVG 字节、父子工艺 0.18 mm 和 27% 填充。仅选子项也能独立恢复。上游 JSON 读回检查凭据和源床面路径未写入，删除压缩包后新 OWzx 用户库可读取附件。
- 离屏窗口验证原有目录导出和原生包同名保护、保留选择换名重试、特殊字符路径、异步忙态及完成信号。英德法日韩严格审计各覆盖 3,809 个源串。未操作官方安装版窗口，实测上游源码和本机安装的桌面程序应分开记录。
- `build/mac59final-Qu3zYJ` 全量离屏 29/29 通过，QtTest 统计 1,394 通过、零失败、零跳过。三轮中位数对照 MAC-58，200 万面加载 52 → 51 ms，40 万面切片 473 → 487 ms，解析 33 → 34 ms。临时签名安装包通过 283 个 arm64 文件、隔离 CLI 工程往返及 248,476 字节 G-code。此轮仍使用引擎版本写预设头，后续单独核对来源版本。

### MAC-60 预设版本与 MAC-61 外部脚本

- 版本依据为固定上游 Preset.cpp:857、PresetBundle.cpp:2577、2660 和 8258–8269。压缩包每项的版本取来源预设，缺少来源时沿用 OWzx 的 1.0.0.0。使用真实 Creality 供应商目录，验证 K1C 派生、脱离、改名、重开与 JSON 备份后保留目录版本。原生包的四项 2.3.0.0 和旧目录的 2.4.1.0 单独核对。
- `build/mac61-xdIj3s` 复现旧目录、内嵌预设和 CLI 工程再导出三个入口保留外部脚本标记。测试使用不可执行的标记字符串，仅检查数据。旧目录与内嵌预设在继承后清除脚本，GUI 在项目编辑副本中清除，CLI 在显式配置覆盖之前排除工程命令。旧包和顶栏导入沿用 MAC-58 的保护。
- `build/mac61-jPhRXj` 旧目录与 CLI 已通过，稀疏 3MF 重开后模型尚未排版。按有效床面排版后，`build/mac61-e82JfE` 实切内嵌工艺和项目选取的本地工艺，分别验证五层和四层墙、导出数据无命令、本地标记未变。CLI 比对两份 3MF 的实际 Metadata/project_settings.config，验证显式设置有标记、重开后无标记且三层墙仍在。
- `build/mac61-5mxAjV` 复核项目禁用脚本提示和版本断言。`build/mac61final-L5DReW` 全量离屏 29/29，QtTest 统计 1,394 通过、零失败、零跳过，包含显式脚本执行和失败保护。英德法日韩严格审计各覆盖 3,810 个源串。三轮中位数对照 MAC-59，200 万面加载 51 → 48 ms，40 万面切片 487 → 487 ms，解析 34 → 34 ms。临时签名 DMG SHA-256 为 `c0dfcad5e16a066270cb19c7a626bbd8d0d1b0cc07cd815f64af1639c0927e87`，通过 283 个 arm64 文件、隔离 CLI 工程往返和 248,476 字节 G-code。
- `build/mac61metal-LK80ik` 开发版 Cocoa/Metal 17 项通过，含初始化和清理。预览请求到后续交换第 1、6、1 盘为 67、59、63 ms。保存失败用例的通知留在截图，单独复测 `build/mac61metal-hh59sU` 三次为 111、8、110 ms，错误通知消失，进度通知和英文警告仍在。该计时包含轮询，不能作为 GPU 用时。未将开发窗口结果计入安装版 GUI 验收。

### MAC-62 切片终态通知与引擎警告

- `build/mac61metal-hh59sU/plate-b.png` 复现刀路已显示，通知仍可取消并累计 146 次。批切中每盘都会发出 sliceFinished，最后一次进度更新在释放请求后发出。现在单盘按完成信号、批次按 sliceAllCompleted 收尾，只有切片运行中才消费进度。对照上游 GUI_App.cpp 的引擎翻译回调与 Print.cpp 的五条运动限制提示，使用随应用语言更新的 Qt 目录。
- `build/mac62final-RVwNXO` 首次全量检查 28/29。架构审计发现旧 HAS_LIBSLIC3R 分支，已移除并在 SliceService 初始化时注册翻译。`build/mac62-KLyi9r` 真实双盘切片后验证中文加速度警告、完成通知数与按钮状态。返回准备页再点击通知的预览按钮，断言页面、视图模式和共享画布同步切换。重切后离屏点击导出，核对预选文件名并取消。
- `build/mac62metal-8sz5wZ` 在 macOS 27.0 隔离 Cocoa/Metal 窗口复跑。第 1、6、1 盘从请求预览到后续交换分别为 109、63、59 ms，含轮询。第 6 盘截图显示一条带预览与导出按钮的成功通知，以及两盘相同警告合并的中文提示。实点预览通过，未操作系统保存框。
- 官方桌面互导另用 `build/mac61official-CfApJf` 的独立 HOME、临时目录与 --datadir，沙箱限制实际用户目录访问和 IP 收发。官方 2.5.3 日志确认加载测试工艺 OWzx Interop，OWzx 导出四项与单项包。窗口内容未提供系统菜单，待打开官方导入对话框。未将此计为互导通过。
- `build/mac62checked-mJV0VJ` 复验离屏 29/29，QtTest 合计 1,394 通过，零失败与跳过。五个非中文目录各覆盖 3,815 源串。对照 MAC-61 三轮中位数，200 万面加载 48 → 49 ms，40 万面切片 487 → 480 ms，预览解析 34 → 34 ms。临时签名 DMG SHA-256 为 `159e6e97f57578e4e16b75dd6a3aa60b7a97de8fb22804a0645579787e443c65`，283 个 arm64 文件通过，隔离安装 CLI 工程往返并导出 248,476 字节。

### MAC-63 预览图例与 MAC-64 预设和页签

- 对照 GCodeViewer.cpp 的角色与移动提示、IMSlider.cpp 的层号和 Z 值。保留原始解析键、过滤编号与包，按当前语言刷新展示、统计和光标。展开时将两端读数放在图例上方，折叠时保留跟随把手的读数。实测 `build/mac63metal-7PNWrG` 的热切换暴露了预设框回到分组标题。
- `build/mac64-eh67NZ` 复现窄栏翻页后由延迟定位重置，宽 230、内容宽 416、点击后位置仍为 0。`build/mac64-7h9QHS` 修复后为 186。复用 previewPlateSwitchRendersActiveResult，检查中英中三种预设显示、合并配置、内部实心填充与内部桥接、过滤掩码、徽标与表头以及鼠标翻页和方向键导航。配置比较只证明此场景下合并配置未变化，双盘切片使用测试配置。
- macOS 27.0 原生窗口 `build/mac64metal-sTC1fJ` 通过。截图 `plate-b-en.png` 可核对英文机型、耗材及图例，`plate-b-narrow.png` 可核对 300 像素侧栏切换。第 1、6、1 盘请求预览到后续交换为 115、63、71 ms，含轮询。`build/mac64scale-NNj4Sz` 另跑 125% 与 150% 离屏缩放。窄栏机型文字及英文界面动态参数残留另见 MAC-65。

### MAC-65 参数语言与窄栏布局

- `build/mac64final-OazwEf` 首次全量 28/29。两个键盘场景在窗口关闭后仍执行页签定位。改为控件持有的单次 Timer，手动翻页取消定位。`build/mac65-vqJ9rR` 复跑两个键盘场景、语言与预览相关用例，含初始化和清理共 7 项通过。
- `build/mac65metal-BrX29t` 原生 Metal 测试通过。抽查六种语言的层高、接缝枚举、喷嘴材质和原始选项值。第 1、6、1 盘请求预览到下一次观测到的换帧为 72、66、63 ms，含轮询。截图 `plate-b-narrow.png` 显示 300 像素侧栏内 K1C 可辨认，工艺四个按钮完整，作用域控件换行，多材料页可见。切换前已生成的通知仍使用生成时的语言。`build/mac65scale-npFZoI` 125% 和 150% 离屏复跑均通过。
- 英、德、法、日、韩的 TS 严格审计各覆盖 3,849 源串。动态参数另用固定上游 PO 目录，未逐条审核译文。三轮 PerfBench 中位数对照 MAC-62，200 万面加载 49 → 49 ms、40 万面切片 480 → 475 ms、预览解析 34 → 34 ms。
- `build/mac65final-AcfeSN` 全量构建通过，离屏 CTest 排除 VisualRegressionTests 后 29/29，269.49 秒。QtTest 1,394 项通过，零失败与跳过。临时签名 DMG SHA-256 为 `e0cad32311f9563ad1e208c5f38c439dbf3deacff00a33296f965c70f462da06`，两次隔离安装均检查 283 个 arm64 文件并从重开的工程导出 248,476 字节 G-code。
- 第二次安装使用 `installed/gui` 独立配置、languageIndex=1 和 --skip-first-run，加载 jobs/input.stl。见 `installed/cold.png` 的 Layer height、Aligned、Brass 和 `installed/sliced.png` 的 100 层、末层 20 mm。原生保存框预填 jobs 和 input_PLA_20m9s，系统拒绝获取焦点，未确认 GUI 写盘。未复跑首启向导。

### MAC-66 高度范围与 MAC-67 参数检索

- 上游 `GUI_ObjectList.cpp:3585–3598,4763–4845,4928–4950` 定义新范围默认值、加号和边界编辑，`Slicing.cpp:256–259` 直接读取层高。Qt 原有删除后重建仅转移层高，排序后写末项，另有一份按对象编号维护的范围缓存。改由模型范围表提供边界和完整配置。新增和改边界沿用项目的重叠剪裁规则，加号补空隙或拆下一段，单次编辑支持撤销。
- `build/mac66-fwNXcT` 的 objectLayerRangeEditing 在同一窗口检查多段间移动边界、壁数和层高、非法输入、撤销重做、连续加号、逆序插入和 3MF 重开。layerRangeSliceAppliesVariableHeights 实切检查区间内外步距为 0.12、0.20 mm，缺值重切依次继承 0.16、0.24 mm，验证原工程未被写入，显式零值报错。装配核对两段随源对象合并，第三个对象保留独立范围。
- `build/mac67final-BTCpUE/probe.py` 在测试 3MF 中写入 0–2 mm 范围和四壁。开发 CLI 指定 0.16 mm 后，缺值样本 125 层，显式 0.12 mm 样本 128 层，检查区间内部和 4–8 mm 的逐层差值。零值进程报错退出，未生成 G-code。
- 参考 `Search.cpp:178–195,230–245`。optionLinesFollowUpstreamTabLines 检查中文短词、键、英文、组合行标题和子项，保留搜索词切换语言后刷新结果。translatedWorkflowAndAiGuide 逐一使用六种语言显示的层高标签匹配。五个非中文 TS 严格审计各通过 3,849 源串。
- `build/mac67metal-9JtQ0W` 原生窗口 16 个场景及初始化和清理共 18 项通过，包含高度范围、双盘预览、首启选择、预设保存、六语和 AI 入口。第 1、6、1 盘请求预览至后续窗口交换分别为 123、64、59 ms，含轮询。此轮编译同时进行，不作为性能基线。
- `build/mac67final-BTCpUE` 全量构建、离屏 CTest 排除 VisualRegressionTests 后 29/29，273.30 秒，QtTest 1,394 通过，无失败或跳过。临时签名 DMG 的 SHA-256 为 `0839170df9c0e056995f1b5f322922105036a93bdcbaac5c912bff421104635d`，两次隔离安装均审计 283 个 arm64 文件，CLI 工程往返导出 248,476 字节。安装版 CLI 复跑上述三个范围工程，两个有效样本分别有 8,237、8,473 条非空去注释指令，逐条等于开发版。无效样本退出码 156，无输出文件。尚未在该安装版 GUI 完成官方互导和首启至保存重开。
- PerfBench 三轮中位数依次比较 MAC-65、本轮全量构建后、全部测试结束后复跑。200 万面加载 49 / 48 / 50 ms，40 万面切片 475 / 490 / 484 ms，预览解析 34 / 35 / 34 ms。切片复测仍高 9 ms，未做同机两版本交替测试，不能将差异归因于本次改动。

### MAC-67 两版安装包交替对照与首启

- `build/mac67paired-Fbzp0E` 的 A、B 分别来自 MAC-65、MAC-67 的隔离安装，运行前核对签名与可执行文件摘要。使用 `bench_sphere_400k.stl`、工厂默认预设、指定 0.20 mm、单盘自动排版。每进程单独的 HOME 和临时目录。每版预热一次，随后十对交替 AB、BA。
- 从 CLI 的 Slicing plate 到 Slice complete，A、B 中位数分别 401.36、401.85 ms，范围 399.18–414.56、396.96–404.13 ms。逐对 B 减 A 的中位数约 −1.84 ms。进程总耗时中位数分别 601.57、599.93 ms。含预热共 22 份 G-code，均为 250 层，归一化 SHA-256 同为 `53b84ec914dc0277d2691c0f7c7182447753b11692c30e68f702c78e7fbd55b1`。该 CLI 场景未复现明显减速。PerfBench 阶段计时与配置不同，不能互相替代。
- `build/mac67final-BTCpUE/installed` 的临时签名副本在新配置 `first` 下通过 --load-model 加载 input.stl，未跳过首启。向导滚动到 Creality K1C，勾选 0.4 后位置保持，完成后使用 0.20mm Standard @Creality K1C 与 Generic PLA @K1C-all。点击切片，预览 100 层、5,412 次移动、末层 20 mm。截图为 `picked.png`、`done.png` 和 `preview.png`。
- GUI 临时切片和安装版 CLI 重开工程的输出均通过 verify_installed_gcode_file，去除注释和空行的 6,683 条指令一致。原生导出框 `dialog.png` 显示 jobs 和 input_PLA_20m9s。工具报告 window_not_focused，尚待确认实际保存与外部重开。

### MAC-68 删除恢复与连续撤销

- `build/mac68repro-Ryttgd` 实测为对象加一段高度范围后删除，撤销删除再撤销新增，仍有 1 段，预期为 0。上游 Model.hpp 的克隆会重新分配对象 ID。保留实际引擎 ID 用于异步任务校验，深度撤销快照另存最初的对象身份。普通复制继续使用不携带撤销来源的容器，兼容旧版裸 3MF。
- `build/mac68-pi97ml` 修复高度范围后，同名双对象中恢复被删对象再回退到早先轻量盘布局，仍仅剩 1 个对象。盘快照改用同一撤销身份。检查恢复后同名副本占用原索引时拒绝交换旧范围。
- `build/mac68checked-7JfJ0X/test.log` 七个针对性场景、初始化和清理共 9 项通过。涵盖删除后跨命令撤销重做、同名对象与粘贴、含连接件与旧格式快照、盘操作、多盘排版和过期任务。arrangeUndoRestoresLayout 检查排版后删除已移动对象，再撤销删除、撤销排版和重做排版时两个对象的实际位置。对齐与排版共用撤销记录，未单测对齐后再删除。
- 三轮 PerfBench 中位数对照 MAC-67，200 万面加载 48 → 48 ms，40 万面切片 490 → 477 ms，预览解析 35 → 35 ms。
- `build/mac68checked-7JfJ0X` 原生全量构建及离屏 CTest 排除 VisualRegressionTests 后 29/29，265.35 秒，QtTest 1,394 项通过，零失败、零跳过。`build/mac68metal-BhodzD` 的 16 个窗口场景及初始化与清理 18 项通过，含高度范围、盘预览、首启选择和键盘路径。连续撤销组合由前述服务与视图模型测试验证。
- DMG SHA-256 为 `ac54689fa61a1d05463fc2d6220ae11b9324d8864f3303319158d16000f0c820`，临时签名。两次隔离安装均通过 283 个 arm64 文件审计、工程往返和 248,476 字节 CLI 导出。MAC-67 原生保存框未确认，未把上一版窗口结果计入本版安装 GUI 验收。

### MAC-68 原生保存框与外部重开

同一临时签名 DMG（SHA-256 `ac54689fa61a1d05463fc2d6220ae11b9324d8864f3303319158d16000f0c820`），证据在 `build/mac68checked-7JfJ0X/installed/`。首启选择 K1C 后完成切片，`first/jobs` 的原生保存框显示默认名和蓝色 Save，工具读取 1200 个节点后截断，未在该窗口完成保存。另起隔离实例跳过向导，使用相同模型和文件名、私有浅目录，读取 229 个节点且未截断，按主窗口 sheet 中的 Save 执行 AXPress。见 `axtrial/sheet.png`、`axtrial/evidence/` 和 `reopen/result.png`。

实存文件通过 verify_installed_gcode_file，6683 条可执行指令与两次 GUI 切片一致。随包 CLI 使用 input.stl，201 条 EXCLUDE_OBJECT 指令仅 NAME 中的模型名不同。另一隔离实例重开导出文件显示 100 层、5412 条移动、20 分 9 秒。首轮为分段验证。

第二轮用同一安装版（主程序 SHA-256 `ac97e0f05dfd0e21460acfa773e73074ee36c0f2d2c799d0a95004394c910aaf`）和全新隔离配置，在首启时由 `--load-model` 传入私有目录中的 input.stl。在同一实例选择 K1C 0.4、完成向导、切片，点击通知中的导出，读取完整 232 个节点并调用原生 Save。实际生成 input_PLA_20m9s.gcode，安装校验通过，与本次 GUI 临时结果及同名输入的随包 CLI 结果逐条比较，6683 条可执行指令一致。独立进程重开显示 100 层、5412 条移动和 20 分 9 秒。证据在 `continuous/` 和 `external/result.png`。此项不覆盖系统打开文件面板或超大目录的工具可操作性。

同机安装版补验 `build/mac68paired-WIaqKj`。核验两个临时签名和 CLI 摘要后，沿用 MAC-67 的 40 万面球体和十对交替方法。MAC-67 与 MAC-68 切片中位数 404.16 和 403.83 ms，逐对差中位数 −3.16 ms，进程中位数 599.27 和 598.91 ms。含预热共 22 份输出均为 250 层、198210 行归一化内容，归一化摘要与 MAC-67 记录相同。六个语言目录通过严格审计，源键 3849 项，中文含 1434 个源文回退。

### MAC-69 归档混选和 MAC-70 自动落床

- `build/mac69-obNoop` 的文件选择框混选两份 ZIP 和一个独立 STL 后未打开第一份 ZIP。`build/mac70-6EvKy9` 的 `topbarImportDialogChainDecodesUrls` 从真实文件菜单创建选择框，用 `acceptPickedUrls` 传入带空格和中文的三个 URL。取消第一包、勾选第二包中的一个文件并实点导入，归档完成信号为 1/1，两个新增模型分别来自第二包和独立 STL。输入经过对话框的 URL 处理函数，未用 Finder 拖放。
- `build/mac70-3Iiq6G` 的对象列表右键未打开菜单。对象和部件行没有实例索引，原来传入的 −1 被视口拒绝。修复后 `build/mac70-yZEefZ` 在 1440×900 窗口点击长菜单的 y=1327 超出范围，`build/mac70menu-iM3ycw` 用方向键能高亮但仍在窗口外。限制菜单高度并跟随当前项滚动后，`workflowAndTreeKeyboardAccess` 通过 D 键切换、右键打开、方向键定位、点击还原，Shift+D 不改变开关。
- `multiFileImportGroupingModes` 将两个对象移至不同高度，验证混合选择开启时落床、第三对象不动、两步撤销重做及 3MF 重开三个对象的开关。手动落床不改变开关。开启操作对齐 GUI_ObjectList.cpp:7246 的立即落床，单选与多选共用此路径。上游 Selection.cpp:662 的批量入口设置后请求场景更新。
- `gizmo*DragCoalescesIntoSingleUndoCommand` 验证准备页拖动释放。移动使用最终底面，旋转和缩放还比较原始底面。按 FFF 的 −0.001 mm 阈值保留操作前后均已沉底的模型。缩放夹具将部件偏移 5 mm，避免原点位于底面而无法触发垂直修正。另测两实例共用的部件移动，一步撤销恢复各自不同的高度和局部位置。镜像覆盖开启时贴床、撤销和关闭时保持抬高 5 mm。对象手柄沿用原先的首实例编辑范围，未扩展侧栏数值输入。

MAC-70 安装包证据在 `build/mac70gate-X0HPoR/`。临时签名 DMG 的 SHA-256 为 `c2e32f757f019aacd4ddb532f7108d4a78cdaff04e4cc94d35b39467785a65ae`，283 个 arm64 文件通过审计。隔离首启选择 K1C 0.4，切片后由主窗口的辅助功能树访问原生保存框，浅目录下读取 229 个节点，未截断。直接点击 Save 后生成 289693 字节的 G-code。GUI 导出、临时切片及安装 CLI 三份均通过 `verify_installed_gcode_file`，6683 条可执行指令相同。独立进程重开核对 100 层、5412 条移动和 20 分 9 秒。截图见 `installed/continuous/` 与 `installed/external/result.png`。未改变系统焦点策略，深目录仍可能触发工具的节点上限。

首次全量测试由架构审计拦下，已缩小属性通知范围、提取 ObjectPlacement 并将部件宿主高度的撤销并入变换命令。修正后离屏 29/29，1394 通过、无跳过。与 `build/mac68checked-7JfJ0X` 同机各三轮 PerfBench 中位数比较，200 万面加载 48 → 49 ms，展开均 10 ms，拾取均一致。40 万面切片 477 → 475 ms，预览解析 35 → 34 ms，均为 250 层。此处只记录阶段值。


同包深路径对照见 `installed/deep/`。隔离实例跳过向导，在私有目录与 jobs 之间增加六层单子目录，辅助功能树为 265 个节点，后台点击原生 Save 成功，字节数和 6683 条指令均与首启一致。对照 MAC-68 的原始 build 路径，单读 sheet 仍达到 1200 节点上限，其中一个分支有超过 7300 个未展示节点。未再次操作该窗口。不能仅凭目录深度或安装方式推断焦点故障。

Metal 首轮右键菜单定位失败，单项复跑通过。测试补充检查对象行几何与可见区域后，`build/mac70metal-GUwGIk/` 18 项通过，无跳过，`tree-menu.png` 留存菜单实图。第 1、6、回 1 盘至下一次交换分别为 109、59、60 ms。与 MAC-68 相同，预览切盘在缩放至 1100×700 后仍记录一次坐标 (458,736) 的越界鼠标事件警告，盘键、结果和图像交换断言通过。补充等待 Quick 内容尺寸与窗口实际尺寸同步，并在滚动前后按真实窗口矩形核对盘卡。定向离屏 `build/mac70rail-FqwkFx` 4 项和 Metal `build/mac70metal-5lj5zU` 18 项通过，均无越界警告。后者三次交换观测值为 116、8、59 ms，含事件轮询，不能作为 GPU 帧时间。

最终构建复验 `build/mac70gate-Qqdo5L`。离屏 CTest 29/29（237.23 s），QtTest 1394 通过，0 失败、0 跳过，无上述越界事件警告。六个语言目录严格审计均通过，覆盖 3849 个源字符串。打包后仅调整测试、验收说明和 Windows 变动检测范围，未改安装版产品代码。未实测 Finder 拖放及官方桌面版预设包双向导入。

### MAC-71 窗口拖入与 SVG 落点

- 固定上游 `Plater.cpp:7156–7174,7820–7849`。单个 SVG 使用鼠标位置，其他拖放按完整列表分发。原先视口直接读取首条 URL，窗口还会引用未声明的计数。旧版 `build/mac71-fJaogC/drop.log` 只尝试加载首个 TXT，有效 STL 丢失。统一入口后 `QmlInteractiveUiTests::prepareWindowFileDrops` 在画布与顶栏发送本地 URL 的 Qt 拖放事件，核验含中文、空格、井号和百分号的 STL、忽略提示、ZIP 选择和 G-code 混合拒绝。`desktopDocumentsRespectUnsavedChanges` 拖入有项目设置的 3MF，取消后仍有两个对象且文档保持未保存。
- SVG 先读取完整几何再加入工程，沿用上游坐标和居中原点。初版在目标 (110,110) 得到 (120,−10)，仅平移修正后重做得到 (99.9999,120)。证据分别在 `build/mac71-nLJT0s` 和 `build/mac71-xLd2Wp`。最终检查几何中心与射线交点误差和底面高度误差均小于 0.01 mm，撤销重做后相同。无效 SVG 警告且不破坏选择，正交前视图射线平行时在当前盘居中创建独立对象。此处覆盖床平面放置，未验证上游在已有模型表面拾取浮雕的流程。
- `build/mac71-bjW6DM` 定向离屏通过，架构审计在落点逻辑归入视口宿主后通过 185 项。`build/mac71metal-Wm9vi3` 真实 Metal 窗口运行 20 项全过，含两个拖放用例。第 1、6、回 1 盘至下一次交换分别为 114、61、115 ms，含轮询。测试向实际窗口投递 QDragEnterEvent、QDragMoveEvent、QDropEvent，不代表 Finder 跨进程拖放已验收。

`build/mac71gate-SKypdr` 离屏 CTest 29/29（284.59 s），QtTest 1395 通过，0 失败、0 跳过。MAC-70 和 MAC-71 同机各三轮 PerfBench 中位数，200 万面加载 49 → 51 ms、展开 10 → 9 ms，三轮拾取均一致；40 万面切片 475 → 482 ms，预览解析 34 → 33 ms，均 250 层。两版加载各有一次超过 100 ms，样本不足以断言性能变化。

`build/mac71pkg-2k1WQQ` 临时签名 DMG SHA-256 为 `6e4622d3ab2ee00ee8f06fa9b35bd55eff602f1e02b64c5e37afeb99e4e72272`。隔离安装通过 283 个 arm64 文件审计、CLI 工程往返与导出。首启选 K1C 0.4、切片、原生 Save 与独立重开截图见 `installed/continuous/` 和 `installed/external/result.png`。289693 字节 GUI 导出、临时切片和安装 CLI 三份通过验证器，6683 条可执行指令相同，重开显示 100 层、5412 条移动及 20 分 9 秒。

### MAC-72 后台导入撤销

修复前 `build/mac72-1hspWf/model.log` 中首次导入后没有可撤销操作。修复后 `build/mac72-Y6Kd3X/target.log` 在隔离 HOME 和 Qt offscreen 下运行 ViewModelSmokeTests，8 个用例数据行及初始化、清理通过，无失败或跳过。

`editorLoadFileUndoRedo` 覆盖首次载入、可撤销原始体编辑、追加、连续回退与恢复、第二盘及损坏文件、零体积 OBJ、取消后保留重做。使用 `editorImportReusesPreparedChunksAndMatchesCli` 验证连续撤销重做后两个网格块指针一致，GUI 缓存未命中计数为零。另跑取消、自动保存、多盘、拖入与多文件分组回归。本次未测原生窗口或安装包。

按[交互验证边界](#交互验证边界)复跑 `topbarImportDialogChainDecodesUrls` 和 `prepareWindowFileDrops`，见 `build/mac72ui-7bw6DD/ui.log`。前者预置中文 STL 的 URL，异步导入后用窗口鼠标事件点击顶栏撤销和重做，模型数回到 0，重做恢复原名称并切换按钮可用状态。未操作系统文件选择器。

`build/mac72gate-YmdUOW` 记录本批 Mac 构建、离屏 CTest 29/29（255.46 秒），QtTest 1396 通过，0 失败、0 跳过。与 `build/mac71gate-SKypdr` 各三轮 PerfBench 中位数对比，200 万面加载 51 → 49 ms、展开 9 → 10 ms，拾取一致。40 万面切片 482 → 478 ms、预览解析 33 → 34 ms，均为 250 层。两组加载首轮均超过 100 ms。该测量不覆盖撤销操作延迟或 Metal 呈现。

### MAC-73 SVG 拖到模型表面

- 对照上游 `Plater.cpp:7832`、`GLGizmoSVG.cpp:258` 与 `EmbossJob.cpp:601,1543,1605–1607`。修复前 `QmlInteractiveUiTests::prepareWindowFileDrops` 在正交前视图下把 SVG 拖到 `Block20XY.stl` 偏心正面时，新建了第 6 个独立对象而非附加部件。
- 为 `ObjectPicking::Hit`、`ObjectPicking::pick`、`PickingRaycaster` 和 `SceneSnapshot::pick` 补齐朝向射线的几何面法线，在 `RhiViewport::pickSurfaceAt` 禁用包围盒兜底并扣除 `plateShift` 后转为切片世界坐标；`ProjectService::addSvgVolumeOnSurface` 在命中实例局部系中应用上游表面变换（含 `normal == +UnitZ` 奇点守卫）、`modify_to_center_geometry=false` 与 0.015 mm 表面嵌入，并校验全部实例所在盘未锁定且可打印；`AddVolumeCommand` 改用 `takeAddedSvg`/`restoreAddedSvg` 保留宿主坐标系并避免撤销回单体积时把变换折入实例。`EditorViewModel::flipCutPlane` 移入 `EditorCutContourActions.cpp` 以保持单文件行数边界。
- `QmlInteractiveUiTests::prepareWindowFileDrops` 离屏验证：空床落点与撤销重做、正交前视图空射线居中新建、无选择状态下拖至 `Block20XY.stl` 偏心正面（命中法线 `(0,-1,0)`）使对象数不变、体积数 1→2、沿法线凸出且撤销重做后包围盒一致，以及损坏 SVG 警告且不破坏现有选择与对象。
- `build/mac73gate` 记录全量构建、离屏 CTest 29/29（283.74 秒），QtTest 1,396 通过、0 失败、0 跳过；六语 `i18n_audit.py --strict` 各覆盖 3,856 条源串、零缺失零未完成；三轮同机 `PerfBench` 中位数为 200 万面加载 53 ms（112/53/53）、展开 9 ms、拾取三轮一致，40 万面切片 510 ms（508/510/510）、预览解析 34 ms、250 层。Metal 真实窗口与安装包留待本批集中验收。
- 后续复核发现 `build/mac73gate` 未覆盖提交中的全部断言。`build/mac73-ualVjm/ui.log` 复现 3MF 几何厚 10 mm、投影深度仅 1 mm。修复见 `b7f08d21`，`build/mac73-27yBMQ` 中第二实例正面偏心拖入、锁盘拒绝、两实例撤销重做、重开后相对宿主六个边界和 3.5 mm 几何及投影深度均通过。拖入使用 Qt 窗口事件，未经过 Finder。
- `build/mac73metal-vWCa07/ui.log` 记录相同代码在 Apple M6 Metal 上运行准备页拖放、涂绘裁剪、测量、导航、多盘预览五项，含初始化和清理 7/7。见 `svg_surface_redo.png`、`six-beds.png` 和三张盘预览。第 1、6、回 1 盘至下一次交换为 107、65、64 ms，含轮询，回 1 时缓存命中、零重建及上传。
- `build/mac73final-a5xzdD` 构建后离屏 CTest 29/29（259.76 秒），QtTest 1396 通过、无失败或跳过。三轮 PerfBench 中位数为 200 万面加载 49 ms、展开 10 ms、拾取一致，40 万面切片 480 ms、预览解析 35 ms、250 层。`inputs`、`changed` 和 `binaries` 记录并行修改，运行期间另一任务重建了 ViewModelSmokeTests，其余 29 个二进制复核哈希相同。这次记录不能替代后续合并态验收。

### MAC-74 至 MAC-76 离线交互与工具收尾

- **MAC-74（涂绘清除、计数与布尔切片失效）**：`PreparePaintPanels.qml` 支撑“清除全部”改调 `clearSupportPaintOnSelection`；支撑、接缝、MMU 三项清除迁移至 `EditorPaintAndMeasure.cpp`，使用独立撤销宏避免与前一笔 `PaintCommand` 合并，并失效所属盘切片；`enforcedSupportCount`/`blockedSupportCount` 改读真实 `PaintEngine`/`supported_facets`；`booleanExecute` 成功后失效当前盘切片。`ViewModelSmokeTests::paintStrokeUndoRestoresFacets` 覆盖三类清除、独立撤销重做与真实支撑计数。
- **MAC-75（浮雕/SVG/简化部件编辑与异步浮雕撤销）**：`canActivateGizmo` 在选中文字/SVG/模型部件时保持浮雕/SVG/简化可用；右键“Edit text”切至 mode 12（`GizmoEmboss`）；`UpdateVolumeMeshCommand` 改为修改前捕获并通过 `ProjectService::replaceVolumeMeshSnapshot` 原位恢复网格与 `text_configuration`；`embossSelectedAsync` 支持原位编辑、补齐撤销与切片失效、按稳定宿主 ID 守卫并去重信号连接；`PrepareEmbossAndTextPanels.qml` 为 SVG 面板补齐文件浏览并使 `svgScale` 生效。`ViewModelSmokeTests::embossInPlaceRegeneratesTextVolume` 覆盖原位编辑撤销重做及连续两次异步浮雕的单次信号与两步撤销。
- **MAC-76（偏好设置更新回调、开发者模式入口与 STEP 绑定）**：`PreferencesDialog.qml` 修复检查更新 `Connections` 目标为全局 `Backend`，在“高级”分类补充“开发者模式”开关解除分类 8 显隐死锁，STEP 偏差输入框改用 `Qt.binding`。`QmlInteractiveUiTests::navigationPreferencesDriveSharedViewport` 离屏点击验证分类 8 显隐切换及 `updateCheckFinished` 信号更新文案。
- `build/mac76gate` 记录干净合并态全量构建、离屏 CTest 29/29（260.39 秒），QtTest 27 套合计 1,396 通过、0 失败、0 跳过；六语 `i18n_audit.py --strict` 各覆盖 3,860 源串、零缺失零未完成；三轮同机 `PerfBench` 中位数为 200 万面加载 52 ms（109/50/52）、展开 10 ms、拾取三轮一致，40 万面切片 485 ms（486/481/485）、预览解析 36 ms、250 层。
- `build/mac76pkg/package.log` 记录基于 `9e46296a` 打包的本机临时签名镜像 `build/OWzxSlicer-macos-arm64.dmg`（389 MB，SHA-256 `536ffd51ec3cf8d3a748ac56860dd4dda67cc136d1958078b73b1f88e7ba0138`）：283 个 arm64 Mach-O 文件均通过 macOS 27.0 兼容性审计与临时签名校验，隔离安装、工程往返与 248,476 字节 CLI G-code 切片通过。安装版 GUI 实机交互未在本镜像重跑，正式签名与公证仍按决定暂缓。
