# OWzx 行为测试与验证范围

依据[构建规则](../.codex/rules/build-rules.md)选择平台门禁，用[证据约定](../.agents/skills/evidence.md)区分源码、测试和实机。套件数量取自当前注册和执行记录。改动测试后重跑适用的全量门禁。

## 选择能观察故障的边界

| 风险 | 入口和断言 |
|---|---|
| 配置与工程保存 | 从生产入口加载真实输入，检查生效值、类型与单位，保存重开后复核。失败或取消保留原工程。 |
| 异步切片和多盘 | 用真实任务和信号明确插入改参、删除或重排的时点。检查目标盘身份、结果有效性、预览与导出，另验未修改的盘。 |
| QML 操作 | QmlSmokeTests 验证加载与绑定，QmlInteractiveUiTests 从窗口走实际操作。直接调用 ViewModel 只覆盖其自身契约。 |
| 图形 | 相机与几何测试验证数学条件。VisualRegressionTests 对照受控像素基线。真实 GPU 显示需在目标后端取得画面并关联业务状态。 |
| 发布 | 从候选安装包启动并走关键流程，记录平台、二进制版本和外部依赖。 |

## 回归用例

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

### Windows 验收和跨进程隔离

- `scripts/auto_verify_with_vcvars.ps1` 一次构建全部测试目标，依次运行 18 套 Qt 测试，含 E2E。每套核对进程退出、实际通过数、跳过数与结束标识。开发版启动与退出独立检查，任一失败均阻止通过，成功后执行适用的切片门禁。手动工作流在测试失败时仍收集可独立运行的切片、打包和隔离安装证据，作业保持失败，只有通过发布门禁的标签构建才能上传发行包。
- `IsolatedTestProfile.h` 同时隔离 QSettings 和 AppDataLocation 中的 JSON 预设。对照截图前核对未继承其他进程生成的预设名。`singleInstanceGuardForwardsPathsToPrimary` 启动独立子进程，验证启动排队、实时接收、断开和无效帧。
- `editorSinksAcceptDialogUrls` 验证 Unicode 路径、同步与后台导出字节、拒绝写入目录，以及选中对象后导入 SVG 和源文件移除后的撤销重做。`CliTests::testSliceBlock20XY` 对生成的 M486 标签逐条检查，防止输出本地目录。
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
| 当前默认值 | 44,536 | 8,927 |
| 只关闭圆弧拟合 | 319,973 | 12,119 |
| 再将旧工艺中 8 个以 `line_width` 结尾的参数设为 0.2 mm | 418,861 | 17,201 |
| 再将墙数改为 3 | 455,133 | 16,750 |
| 单独叠加旧版三份配置及各自父级 | 1,380,917 | 40,556 |
| 原 Windows 金样 | 1,381,757 | 41,160 |

最后一次实测按打印机、耗材、工艺顺序合并旧 JSON，每类先父后子，排除描述、兼容性和身份字段，将旧版圆弧开关 `0` 转为 `disabled`。回读确认 CR-10 Max、450 mm 方床、470 mm 高、ABS、首层 0.12 mm、常规层 0.15 mm、线宽 0.2 mm 和 3 层墙。未覆盖的值仍来自当前版本。该实验表明预设变化会显著改变指令数，无法据此将剩余差异归因于单一因素或认定输出等价。原金样与阈值保持不变。

### 引擎依赖

`ServiceSeamTests::openVdbEngineMeshRoundTrip` 从固定引擎生成 12 mm 立方体，经 `mesh_to_grid` 和 `grid_to_mesh` 往返。检查活跃体素、三角网格及各轴尺寸误差小于 1 mm。该项只验证 OpenVDB 的实际构建、加载和转换能力，完整 SLA 工作流仍待产品定界。

## macOS 安装包

```sh
APPLE_SIGNING_IDENTITY=- bash scripts/package_mac_bundle.sh build
root="$(mktemp -d "$PWD/build/dmg-XXXXXX")/suite"
python3 -B scripts/verify_mac_bundle.py build/OWzxSlicer-macos-arm64.dmg --install-to "$root"
profile="$root/gui"
mkdir -p "$profile/tmp" "$profile/logs"
cd "$root/jobs"
env -i HOME="$profile" CFFIXED_USER_HOME="$profile" OWZX_ISOLATED_HOME="$profile" \
  OWZX_DIAGNOSTIC_DIR="$profile/logs" TMPDIR="$profile/tmp/" PATH=/usr/bin:/bin LANG=zh_CN.UTF-8 \
  "$root/Applications/OWzxSlicer.app/Contents/MacOS/OWzxSlicer" --allow-multiple-instances
```

安装脚本从只读挂载的镜像复制应用，校验签名并用随包 CLI 生成和重开 `sample.3mf`。图形验收需另走首启，选择 Creality CR-10 0.4 nozzle 与 CR-PLA @CR-10-all，关闭后用相同环境重开并传入 `"$root/jobs/input.stl"`。核对型号和耗材，从窗口切片并用系统保存框导出到本次 jobs 下的新文件。检查 `printer_settings_id`、`print_settings_id`、`filament_settings_id`、`printable_area`、`printable_height`、实际挤出和换层标记。重开导出的 G-code，比较层数、运动条数和预计总时长。总时长见文件尾的 `estimated printing time (normal mode)`。缺少逐段时钟时按运动耗时和停留时长估算中间进度。启动引线与第一层高度不同也不能多计层。记录 DMG 和二进制 SHA-256，签名、正式公证和各平台兼容性分别判断。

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

修正后 macOS 离屏 29 套通过（234.35 秒）。常规环境缺第二可写卷的跨卷导出分支，在单独挂载的 HFS+ 卷实测通过。同机三轮 `PerfBench` 中，40 万面切片中位数从 476 到 482 ms，预览解析从 33 到 34 ms，层数均为 250。200 万面后两轮加载均为 52 ms，场景展开均为 9 ms。三轮样本不足以归因这些耗时变化。Windows 尚未复跑此次显示修正。

### PRESET-05 用户工艺重启

修复前，正常构造服务时，保存的 0.48 mm 内墙线宽在配置合并后变回 0.45 mm。旧测试通过构造后的 `setUserPresetDir` 载入预设，漏掉了启动时序。现在系统预设在注册时应用出厂设置，不再遍历并改写已经载入的用户工艺。按需加载的厂商工艺和重启恢复的厂商工艺使用同一出厂规则。

2026-12-15 在上述 Mac 上通过定向用例和 29 套离屏测试（241.09 秒），跨卷导出另挂 HFS+ 卷实测通过。与 `f9be3245` 的默认命令行输出逐一对照，两份 0.15 mm 输入归一化后逐行相同。三轮 `PerfBench` 的 40 万面切片中位数从 482 到 484 ms，预览解析均为 34 ms。临时签名包核验 283 个 arm64 Mach-O，隔离安装后随包 CLI 保存并重开 3MF，导出 666,855 字节 G-code。DMG SHA-256 为 `8cb34cf2061cc6b4dd6d3ac08d0456b674c7531899284c96399a38b0627df4e4`。本次未复跑 Metal 窗口及 Windows 验收。

当前 OpenCV 动态库的最低版本标记为 macOS 27.2，链接目标为 27.0。本机 27.0 已完成上述流程，仍需在正式分发前核实最低系统兼容性。正式签名和公证待办。
