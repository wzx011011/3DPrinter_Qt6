// BBLTopbar.qml — OWzx Slicer top strip component
//
// 上游对齐：third_party/OrcaSlicer/src/slic3r/GUI/BBLTopbar.cpp
//   - CUSTOM_ID enum (lines 29-41): ID_LOGO, ID_TOP_FILE_MENU, ID_TOP_DROPDOWN_MENU,
//     ID_TITLE, ID_MODEL_STORE, ID_PUBLISH, ID_CALIB
//   - CenteredTitle pattern (lines 43-94): project name centered horizontally with ellipsizing
//
// 本组件为 main.qml 顶层 ApplicationWindow 内的标题栏区域（不是独立 Window）。
// It contains: Logo + [file-icon + label + caret] + [caret] + Save/Undo/Redo/Calibration
//              + CenteredTitle + window controls, plus a 7-tab text-only
//              workflow bar (upstream TAB_ID set, MainFrame.hpp:42-52) whose
//              right end carries the persistent slice/export groups --
//              upstream injects side_tools into the Notebook tab strip
//              (MainFrame.cpp:1244-1246) so the groups show on every page.
//
// 所有 Tab 切换通过 Backend.requestSelectTab(Backend.TabPosition.tpX)（Plan 02-01 提供）。
// 所有页面索引通过 Backend.TabPosition 枚举引用——禁止硬编码整数（Pitfall 1）。

import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import QtQuick.Window
import OWzx

Item {
    id: root

    // ── 外部依赖 ──────────────────────────────────────────────────────────
    // `Backend` 是 rootContext 的 context property（main_qml.cpp:134 注入），
    // 因此 BBLTopbar 内部直接通过 `Backend` 引用，无需重复声明为 required property
    // （QML required property 在构造时绑定求值会先于 main.qml 的属性赋值，导致 undefined 误报）。
    property var preparePageRef: null        // PreparePage reference (undo/redo dispatch)
    property var previewPageRef: null        // PreviewPage reference (VIEW-01 preview-canvas viewport routing)
    property int windowVisibility: Window.Windowed  // 用于 Maximize/Restore 图标切换

    // ── BBLTopbar 对外发射的信号（main.qml 监听并 dispatch） ──────────────
    signal newProjectRequested()
    signal openProjectRequested(string filePath)
    signal saveAsRequested()
    /// R-P0.6: quit requests route to main.qml's guarded requestQuit() -- the
    /// topbar must never call Qt.quit() directly (it bypasses the dirty-
    /// project confirm, upstream MainFrame.cpp:443 close_with_confirm).
    signal quitRequested()
    signal importModelRequested(string nameFilter)
    /// feature/cloud-model-library (M3): online model library dock toggle
    /// (upstream ID_MODEL_STORE anchor; main.qml opens the panel Loader).
    signal exportGcodeRequested()
    signal exportAllGcodeRequested()
    signal exportProjectRequested()
    signal exportAllGcode3mfRequested()
    signal exportProject3mfRequested()
    signal exportModelRequested()
    // RG-R1-03/06: one STL per object (upstream "Export all objects as
    // STLs...", GUI_Factories export menu) — FolderDialog lives in main.qml.
    signal exportStlsRequested()
    // Track A: upstream "Export as one DRC" / "Export as DRCs" (object
    // right-click export family) surfaced in the Export menu.
    signal exportOneDrcRequested()
    signal exportDrcsRequested()
    /// Upstream "Export toolpaths as OBJ..." (MainFrame.cpp:3164-3167,
    /// menu_export_toolpaths) in the File > Export submenu. The save dialog
    /// lives in the Preview page, which owns the export state; main.qml
    /// routes the request there like every other dialog route.
    signal exportToolpathsObjRequested()
    signal undoRequested()
    signal redoRequested()
    // MENU-EDIT-EXPAND (upstream MainFrame.cpp:2400-2467): Edit-menu entries
    // for the clipboard/delete/clone set the shortcuts already drive.
    signal editCutRequested()
    signal editCopyRequested()
    signal editPasteRequested()
    signal editDeleteRequested()
    signal editCloneRequested()
    signal editDuplicatePlateRequested()
    signal calibrationRequested()
    signal sliceRequested()
    signal sliceSinglePlateRequested()
    signal printRequested()
    // Phase 237 (VIEW-02): Edit-menu delete-all confirm (upstream Ctrl+D
    // "Delete all", GLCanvas3D.cpp:3210-3213 -> EVT_GLTOOLBAR_DELETE_ALL).
    signal deleteAllRequested()
    // Phase 237 (VIEW-02): File-menu entries (upstream MainFrame.cpp:2327
    // -2332 import_zip_archive / load_config_file, and the export-sliced-file
    // entry backing Ctrl+G "Export plate sliced file",
    // KBShortcutsDialog.cpp:182).
    signal importZipRequested()
    signal importConfigsRequested()
    signal exportSlicedFileRequested()
    signal bellClicked()
    signal windowMinimizeRequested()
    signal windowMaximizeRequested()
    signal windowCloseRequested()
    // topbar-14 (StateColor.cpp:28): group backing panel, pinned dark —
    // darkModeColorFor(#3B4446) = #2D2D30 regardless of app theme.
    // 2026-10-27/28: group 背板整体透明 —— 上游按钮直接坐在 tab 条上无独立
    // 背板；此前 #2d5a8c 为热更新实验残留色，在深色条上呈现为突兀蓝盒。
    readonly property color groupBackingColor: "transparent"

    signal titleBarDragStarted()
    signal titleBarDoubleClicked()

    // ── 内部状态：当前 tab-switch latency token（main.qml 读取用于 onCurrentPageChanged 收尾）
    property int lastTabSwitchToken: -1

    // Upstream MainFrame.hpp:42-52 TAB_ID has exactly 7 built-in tabs. The
    // reference frame (prepare_ref.png) shows text-only tabs, so the per-tab
    // 16px icon column is dropped (topbar-12).
    // Upstream TAB_ID has exactly 7 workflow tabs (MainFrame.hpp:42-52) —
    // Preferences is NOT one of them: upstream opens it as a modal dialog
    // from the menu. 2026-10-19: the 8th strip tab is removed to match; the
    // tpPreferences enum slot stays (BackendContext routing / kLastTab still
    // ends at tpPreferences, the StackLayout keeps a structural placeholder).
    // Upstream gates the Multi-device tab on app_config
    // enable_multi_machine (default OFF, MainFrame.cpp:1330 — the default
    // experience shows the Device tab only; our screenshot reference agrees).
    // Toggle: PreferencesDialog 通用 page. When disabled,
    // BackendContext::requestSelectTab rejects tpMultiDevice and Ctrl+Tab /
    // CommandPalette omit it (single source of truth).
    // (raw QVariant bool/string compare: QML unwraps QVariant to JS
    // primitives, which have no .toBool(); the Connections handler below
    // re-reads on settingChanged so the strip updates without a restart)
    property bool multiMachineEnabled: {
        const v = AppSettings.value("enable_multi_machine", false)
        return v === true || v === "true"
    }
    Connections {
        target: AppSettings
        function onSettingChanged(key) {
            if (key === "enable_multi_machine") {
                const v = AppSettings.value("enable_multi_machine", false)
                root.multiMachineEnabled = (v === true || v === "true")
            }
        }
    }
    readonly property var workflowTabs: {
        var tabs = [
        { label: qsTr("首页"), pos: Backend.tpHome },
        { label: qsTr("准备"), pos: Backend.tp3DEditor },
        { label: qsTr("预览"), pos: Backend.tpPreview },
        { label: qsTr("设备"), pos: Backend.tpDevice },
        { label: qsTr("多设备"), pos: Backend.tpMultiDevice },
        { label: qsTr("项目"), pos: Backend.tpProject },
        // 2026-10-23 用户拍板互换：模型库占用页签位——复用 tpPreferences
        // 结构占位槽做真正的页面（main.qml Page 8 承载 ModelLibraryPanel），
        // 不再是全屏遮罩 dock；校准入工具栏下拉（上方）。
        { label: qsTr("模型库"), pos: Backend.tpPreferences }
        ]
        if (!root.multiMachineEnabled)
            tabs = tabs.filter(function (t) { return t.pos !== Backend.tpMultiDevice })
        return tabs
    }

    function selectWorkflowTab(tab) {
        if (!tab || Backend.currentPage === tab.pos)
            return
        root.lastTabSwitchToken = Backend.beginLatency("tab-switch", tab.label)
        Backend.requestSelectTab(tab.pos)
    }

    // ── Phase 237 (VIEW-01): View-menu camera routing ────────────────────
    // Upstream routes select_view() to the CURRENT canvas
    // (MainFrame.cpp:3455 -> Plater::select_view -> current canvas3D). The
    // Preview tab hosts its own RhiViewport inside PreviewPage, so the
    // active-viewport resolution follows Backend.currentPage.
    readonly property var activeViewport: {
        if (Backend.currentPage === Backend.tpPreview && root.previewPageRef)
            return root.previewPageRef.previewViewportRef
        if (root.preparePageRef)
            return root.preparePageRef.viewport3dRef
        return null
    }

    function selectViewOnActiveViewport(direction) {
        if (root.activeViewport)
            root.activeViewport.selectView(direction)
    }

    readonly property bool viewMenuEnabled: Backend.currentPage === Backend.tp3DEditor
                                            || Backend.currentPage === Backend.tpPreview

    // MD6: single canonical calibration model shared by calibMenuPopup,
    // macOS MenuBar, and topMenu Calibration submenu.
    readonly property var calibEntries: [
        { label: qsTr("温度塔 (Temperature)"), calibId: "temp_tower", separatorBefore: false },
        { label: qsTr("最大流量 (Max flowrate)"), calibId: "max_volumetric_speed", separatorBefore: false },
        { label: qsTr("压力前进 (Pressure advance)"), calibId: "pa_tower", separatorBefore: false },
        { label: qsTr("流量比 (Flow ratio)"), calibId: "flow_rate", separatorBefore: false },
        { label: qsTr("回抽 (Retraction)"), calibId: "retraction_tune", separatorBefore: false },
        { label: qsTr("转角 (Cornering)"), calibId: "cornering", separatorBefore: false },
        { label: qsTr("输入整形频率 (Input Shaping Frequency)"), calibId: "input_shaping_freq", separatorBefore: false },
        { label: qsTr("输入整形阻尼 (Input Shaping Damping)"), calibId: "input_shaping_damp", separatorBefore: false },
        { label: qsTr("VFA"), calibId: "vfa_tower", separatorBefore: false },
        { label: qsTr("校准指南 (Calibration Guide)"), calibId: "", separatorBefore: false },
        // 我们的超集条目（上游菜单没有，校准中心有）
        { label: qsTr("流道动力学 (Flow Dynamics)"), calibId: "flow_dynamics", separatorBefore: true },
        { label: qsTr("PA 图样 (PA Pattern)"), calibId: "pa_pattern", separatorBefore: false },
        { label: qsTr("床网校准 (Bed Leveling)"), calibId: "bed_leveling", separatorBefore: false }
    ]

    function openCalibrationEntry(calibId) {
        if (calibId !== "" && Backend.calibrationViewModel)
            Backend.calibrationViewModel.selectItemById(calibId)
        root.calibrationRequested()
    }

    implicitHeight: 70

    // macOS 系统菜单栏（TOPBAR-07）：仅 macOS 激活，Windows/Linux 保持 inactive。
    // MD5: keep visible: true (Qt 6.12 requires isVisible() for the native
    // macOS menu bar) while disabling pointer input on the hidden in-window
    // MenuBarItems via enabled: false.
    Loader {
        id: macOSMenuBarLoader
        objectName: "macOSMenuBarLoader"
        active: Qt.platform.os === "osx"
        enabled: false
        anchors.fill: parent
        sourceComponent: MenuBar {
            Menu {
                title: qsTr("文件")
                MenuItem { text: qsTr("新建项目"); onTriggered: root.newProjectRequested() }
                MenuItem { text: qsTr("打开项目..."); onTriggered: root.openProjectRequested("") }
                Menu {
                    id: macRecentMenu
                    title: qsTr("最近文件")
                    Instantiator {
                        model: Backend.projectViewModel ? Backend.projectViewModel.recentProjects : []
                        delegate: MenuItem {
                            required property string modelData
                            text: modelData
                            onTriggered: root.openProjectRequested(modelData)
                        }
                        onObjectAdded: (index, object) => macRecentMenu.insertItem(index, object)
                        onObjectRemoved: (index, object) => macRecentMenu.removeItem(object)
                    }
                    MenuSeparator {}
                    MenuItem {
                        text: qsTr("清空最近文件")
                        enabled: Backend.projectViewModel && Backend.projectViewModel.recentProjects.length > 0
                        onTriggered: Backend.projectViewModel && Backend.projectViewModel.clearRecentProjects()
                    }
                }
                MenuSeparator {}
                MenuItem {
                    text: qsTr("保存项目")
                    // R-P1.I: gated while slicing (topbarSaveProject posts the
                    // visible error); save-as fallback only for empty path.
                    enabled: Backend.canSave
                    onTriggered: if (Backend.canSave && !Backend.topbarSaveProject()) root.saveAsRequested()
                }
                MenuItem { text: qsTr("项目另存为..."); onTriggered: root.saveAsRequested() }
                MenuSeparator {}
                Menu {
                    title: qsTr("导入")
                    MenuItem { enabled: Backend.canImport; text: qsTr("导入 3MF"); onTriggered: root.importModelRequested(qsTr("3MF 文件 (*.3mf)")) }
                    MenuItem { enabled: Backend.canImport; text: qsTr("导入 STL"); onTriggered: root.importModelRequested(qsTr("STL 文件 (*.stl)")) }
                    MenuItem { enabled: Backend.canImport; text: qsTr("多视角重建"); onTriggered: Backend.multiView.open() }
                    MenuItem { enabled: Backend.canImport; text: "GLB"; onTriggered: root.importModelRequested(qsTr("GLB (*.glb)")) }
                    MenuItem { enabled: Backend.canImport; text: qsTr("导入 OBJ"); onTriggered: root.importModelRequested(qsTr("OBJ 文件 (*.obj)")) }
                    MenuItem { enabled: Backend.canImport; text: qsTr("导入 STEP"); onTriggered: root.importModelRequested(qsTr("STEP 文件 (*.step *.stp)")) }
                    MenuItem { enabled: Backend.canImport; text: qsTr("导入 AMF"); onTriggered: root.importModelRequested(qsTr("AMF 文件 (*.amf)")) }
                    MenuItem { enabled: Backend.canImport; text: qsTr("导入压缩包..."); onTriggered: root.importZipRequested() }
                    MenuItem { text: qsTr("导入配置..."); onTriggered: root.importConfigsRequested() }
                }
                Menu {
                    title: qsTr("导出")
                    MenuItem { enabled: Backend.canExport; text: qsTr("导出 G-code"); onTriggered: root.exportGcodeRequested() }
                    MenuItem { enabled: Backend.editorViewModel && Backend.editorViewModel.canExportGCode; text: qsTr("导出切片文件..."); onTriggered: root.exportSlicedFileRequested() }
                    MenuItem { enabled: Backend.canExport; text: qsTr("导出各盘 G-code 到文件夹"); onTriggered: root.exportAllGcodeRequested() }
                    MenuItem { enabled: Backend.canExport; text: qsTr("导出全部盘切片文件 (.gcode.3mf)"); onTriggered: root.exportAllGcode3mfRequested() }
                    MenuItem { enabled: Backend.canSave && !!Backend.editorViewModel && Backend.editorViewModel.modelCount > 0; text: qsTr("导出项目 3MF..."); onTriggered: root.exportProject3mfRequested() }
                    MenuItem { enabled: Backend.canSave && !!Backend.editorViewModel && Backend.editorViewModel.modelCount > 0; text: qsTr("导出模型"); onTriggered: root.exportModelRequested() }
                    MenuItem { enabled: !!Backend.editorViewModel && Backend.editorViewModel.modelCount > 0; text: qsTr("全部对象导出为 STL..."); onTriggered: root.exportStlsRequested() }
                    MenuItem { enabled: !!Backend.editorViewModel && Backend.editorViewModel.modelCount > 0; text: qsTr("全部对象导出为单个 DRC..."); onTriggered: root.exportOneDrcRequested() }
                    MenuItem { enabled: !!Backend.editorViewModel && Backend.editorViewModel.modelCount > 0; text: qsTr("全部对象导出为多个 DRC..."); onTriggered: root.exportDrcsRequested() }
                    MenuItem {
                        enabled: Backend.currentViewMode === Backend.vmPreview
                                 && !!Backend.previewViewModel
                                 && Backend.previewViewModel.canExportToolpathsObj
                                 && !Backend.previewViewModel.toolpathsExportRunning
                        text: qsTr("导出轨迹 OBJ...")
                        onTriggered: root.exportToolpathsObjRequested()
                    }
                    MenuSeparator {}
                    MenuItem { text: qsTr("导出预设包..."); onTriggered: Backend.showExportPresetBundleDialog() }
                }
                MenuSeparator {}
                MenuItem { text: qsTr("偏好设置..."); onTriggered: root.preferencesRequested() }
                MenuSeparator {}
                MenuItem { text: qsTr("退出"); onTriggered: root.quitRequested() }
            }
            Menu {
                title: qsTr("编辑")
                MenuItem {
                    text: qsTr("撤销")
                    enabled: Backend.currentPage === Backend.tp3DEditor && Backend.canUndo
                    onTriggered: if (Backend.currentPage === Backend.tp3DEditor && Backend.canUndo) root.undoRequested()
                }
                MenuItem {
                    text: qsTr("重做")
                    enabled: Backend.currentPage === Backend.tp3DEditor && Backend.canRedo
                    onTriggered: if (Backend.currentPage === Backend.tp3DEditor && Backend.canRedo) root.redoRequested()
                }
                MenuSeparator {}
                // MENU-EDIT-EXPAND (upstream MainFrame.cpp:2400-2467).
                MenuItem { text: qsTr("剪切"); enabled: Backend.editorViewModel && Backend.editorViewModel.hasSelection; onTriggered: root.editCutRequested() }
                MenuItem { text: qsTr("复制"); enabled: Backend.editorViewModel && Backend.editorViewModel.hasSelection; onTriggered: root.editCopyRequested() }
                MenuItem { text: qsTr("粘贴"); enabled: Backend.editorViewModel && Backend.editorViewModel.hasClipboardContent; onTriggered: root.editPasteRequested() }
                MenuItem { text: qsTr("克隆选中"); enabled: Backend.editorViewModel && Backend.editorViewModel.hasSelection; onTriggered: root.editCloneRequested() }
                MenuItem { text: qsTr("克隆当前平板"); enabled: Backend.editorViewModel && Backend.editorViewModel.modelCount > 0; onTriggered: root.editDuplicatePlateRequested() }
                MenuSeparator {}
                MenuItem { text: qsTr("删除选中"); enabled: Backend.editorViewModel && Backend.editorViewModel.hasSelection; onTriggered: root.editDeleteRequested() }
                MenuItem { text: qsTr("全部删除"); enabled: Backend.editorViewModel && Backend.editorViewModel.modelCount > 0; onTriggered: root.deleteAllRequested() }
                MenuItem { text: qsTr("全选"); onTriggered: if (Backend.editorViewModel) Backend.editorViewModel.selectAllVisibleObjects() }
                MenuItem { text: qsTr("取消选择"); onTriggered: if (Backend.editorViewModel) Backend.editorViewModel.clearObjectSelection() }
            }
            // Phase 237 (VIEW-01) parity: the same camera presets / projection
            // / toggles the in-window View menu carries (MainFrame.cpp:2213-
            // 2235 + :2601-2638), routed through the shared active-viewport
            // helper and gates.
            Menu {
                title: qsTr("视图")
                MenuItem { text: qsTr("默认视图"); enabled: root.viewMenuEnabled && root.activeViewport !== null; onTriggered: root.selectViewOnActiveViewport("default") }
                MenuItem { text: qsTr("平板视图"); enabled: root.viewMenuEnabled && root.activeViewport !== null; onTriggered: root.selectViewOnActiveViewport("plate") }
                MenuItem { text: qsTr("顶部视图"); enabled: root.viewMenuEnabled && root.activeViewport !== null; onTriggered: root.selectViewOnActiveViewport("top") }
                MenuItem { text: qsTr("底部视图"); enabled: root.viewMenuEnabled && root.activeViewport !== null; onTriggered: root.selectViewOnActiveViewport("bottom") }
                MenuItem { text: qsTr("前部视图"); enabled: root.viewMenuEnabled && root.activeViewport !== null; onTriggered: root.selectViewOnActiveViewport("front") }
                MenuItem { text: qsTr("后部视图"); enabled: root.viewMenuEnabled && root.activeViewport !== null; onTriggered: root.selectViewOnActiveViewport("rear") }
                MenuItem { text: qsTr("左侧视图"); enabled: root.viewMenuEnabled && root.activeViewport !== null; onTriggered: root.selectViewOnActiveViewport("left") }
                MenuItem { text: qsTr("右侧视图"); enabled: root.viewMenuEnabled && root.activeViewport !== null; onTriggered: root.selectViewOnActiveViewport("right") }
                MenuSeparator {}
                MenuItem { text: qsTr("重置视图"); enabled: root.preparePageRef !== null; onTriggered: if (root.preparePageRef) root.preparePageRef.applyFitHintIfReady() }
                MenuItem { text: qsTr("重置窗口布局"); enabled: root.viewMenuEnabled; onTriggered: Backend.resetWindowLayout() }
                MenuItem {
                    text: (root.activeViewport && root.activeViewport.showSelectedOutline ? "✓ " : "") + qsTr("显示选中对象轮廓")
                    enabled: root.viewMenuEnabled && root.activeViewport !== null
                    onTriggered: if (root.activeViewport) root.activeViewport.showSelectedOutline = !root.activeViewport.showSelectedOutline
                }
                MenuSeparator {}
                MenuItem {
                    text: qsTr("使用透视投影")
                    enabled: root.viewMenuEnabled && root.activeViewport !== null
                    onTriggered: if (root.activeViewport) root.activeViewport.orthographicCamera = false
                }
                MenuItem {
                    text: qsTr("使用正交投影")
                    enabled: root.viewMenuEnabled && root.activeViewport !== null
                    onTriggered: if (root.activeViewport) root.activeViewport.orthographicCamera = true
                }
                MenuSeparator {}
                MenuItem {
                    text: qsTr("显示 G-code 窗口")
                    enabled: Backend.currentPage === Backend.tpPreview && Backend.previewViewModel !== null
                             && Backend.previewViewModel.previewReady
                    onTriggered: if (Backend.previewViewModel)
                        Backend.previewViewModel.setShowGcodeWindow(!Backend.previewViewModel.showGcodeWindow)
                }
                MenuItem {
                    text: qsTr("显示 3D 导航器")
                    enabled: root.viewMenuEnabled && Backend.settingsViewModel !== null
                    onTriggered: if (Backend.settingsViewModel)
                        Backend.settingsViewModel.setShow3DNavigator(!Backend.settingsViewModel.show3DNavigator)
                }
                MenuSeparator {}
                MenuItem {
                    text: qsTr("装配视图")
                    enabled: Backend.currentPage === Backend.tp3DEditor
                    onTriggered: Backend.requestChangeViewMode(Backend.vmAssembleView)
                }
            }
            // MD6: unified calibration entries shared with calibMenuPopup & topMenu.
            Menu {
                id: macCalibMenu
                title: qsTr("校准")
                MenuItem { text: qsTr("校准中心"); onTriggered: root.calibrationRequested() }
                MenuSeparator {}
                Instantiator {
                    model: root.calibEntries
                    delegate: MenuItem {
                        required property var modelData
                        text: modelData.label
                        onTriggered: root.openCalibrationEntry(modelData.calibId)
                    }
                    onObjectAdded: (index, object) => macCalibMenu.insertItem(2 + index, object)
                    onObjectRemoved: (index, object) => macCalibMenu.removeItem(object)
                }
            }
            // Phase 236 tool dialogs (same entries as the in-window 工具 menu).
            Menu {
                title: qsTr("工具")
                MenuItem { text: qsTr("AMS 设置..."); onTriggered: Backend.showAMSSettingsDialog() }
                MenuItem { text: qsTr("固件..."); onTriggered: Backend.showFirmwareDialog() }
                MenuItem { text: qsTr("擦料塔..."); onTriggered: Backend.showWipeTowerDialog() }
                MenuItem { text: qsTr("插件管理..."); onTriggered: Backend.showPluginManagerDialog() }
                MenuItem { text: qsTr("精简模式..."); onTriggered: Backend.showEnableLiteModeDialog() }
            }
            Menu {
                title: qsTr("帮助")
                MenuItem { text: qsTr("快捷键概览"); onTriggered: root.shortcutOverviewRequested() }
                MenuItem { text: qsTr("设置向导"); onTriggered: Backend.showConfigWizard() }
                MenuSeparator {}
                MenuItem { text: qsTr("显示配置文件夹"); onTriggered: Backend.openConfigFolder() }
                MenuItem { text: qsTr("每日提示"); onTriggered: root.dailyTipRequested() }
                MenuItem {
                    text: root.updateCheckRunning ? qsTr("正在检查更新…") : qsTr("检查更新")
                    enabled: !root.updateCheckRunning
                    onTriggered: Backend.checkForUpdates()
                }
                MenuItem { text: qsTr("网络测试"); onTriggered: root.networkTestRequested() }
                MenuItem { text: qsTr("系统信息"); onTriggered: Backend.showSysInfoDialog() }
                MenuSeparator {}
                MenuItem { text: qsTr("关于 EmberSlice"); onTriggered: root.aboutRequested() }
                // "导出诊断日志..." (exportDiagnosticLogs): Save FileDialog,
                // then Backend.exportDiagnosticLogs packs sanitized
                // startup diagnostics + crash logs + system summary.
                MenuItem {
                    text: qsTr("导出诊断日志...")
                    onTriggered: exportDiagnosticLogsDialog.open()
                }
            }
        }
    }

    Rectangle {
        id: topbarBackground
        anchors.fill: parent
        color: Theme.chromeSurface

        // Title bar drag for frameless window (与上游 BBLTopbar forwardMouseEvent 等价)
        MouseArea {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            // R2 (restoration-map): upstream title bar height 32 (BBLTopbar.cpp).
            height: 32
            acceptedButtons: Qt.LeftButton
            propagateComposedEvents: true
            z: -1
            onPressed: (mouse) => {
                if (mouse.button === Qt.LeftButton)
                    root.titleBarDragStarted()
            }
            onDoubleClicked: root.titleBarDoubleClicked()
        }

        // R2 (restoration-map): upstream title row height 32.
        RowLayout {
            id: titleToolRow
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: 32
            anchors.leftMargin: Theme.insetSM
            anchors.rightMargin: 0
            // topbar-13: upstream spaces the title tools with AddSpacer(10)
            // between save/undo/redo/calib (BBLTopbar.cpp:293-319).
            spacing: 10  // style-exempt: upstream-measured AddSpacer(10)

            // ── LEFT GROUP ───────────────────────────────────────────────
            // Logo (对齐上游 ID_LOGO)
            Rectangle {
                id: logoBtn
                objectName: "topbarLogoButton"
                Layout.preferredWidth: 36
                Layout.preferredHeight: 32
                color: logoHover.hovered ? Theme.chromeHover : "transparent"
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("首页")
                Accessible.onPressAction: Backend.requestSelectTab(Backend.tpHome)

                Image {
                    anchors.centerIn: parent
                    width: Theme.fontSizeDisplay
                    height: width
                    source: "qrc:/qml/assets/branding/EmberSlice.png"
                    sourceSize: Qt.size(width * Screen.devicePixelRatio, height * Screen.devicePixelRatio)
                    fillMode: Image.PreserveAspectFit
                }
                HoverHandler { id: logoHover }
                TapHandler {
                    onTapped: Backend.requestSelectTab(Backend.tpHome)
                }
            }

            // topbar-13: the reference frame shows a divider right after the
            // logo (prepare_ref.png column sample x59). Upstream carries only
            // the post-dropdown separator (BBLTopbar.cpp:286-288), but the
            // ref wins, so all three title-bar dividers are restored.
            TitleBarDivider { Layout.leftMargin: 0; Layout.rightMargin: 0 }

            // [File ▾] 按钮 (对齐上游 ID_TOP_FILE_MENU)
            Rectangle {
                id: fileBtn
                objectName: "topbarFileMenuButton"
                Layout.preferredHeight: 30
                Layout.preferredWidth: Math.max(60, fileBtnRow.implicitWidth + 16)
                radius: Theme.radiusSM
                color: fileBtnMouse.containsMouse ? Theme.chromeHover : "transparent"
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("文件")
                Accessible.onPressAction: fileMenu.popup(fileBtn, 0, fileBtn.height)

                Row {
                    id: fileBtnRow
                    anchors.centerIn: parent
                    spacing: 4
                    // topbar-10: upstream AddTool(ID_TOP_FILE_MENU, "File",
                    // topbar_file) draws the icon left of the label
                    // (BBLTopbar.cpp:275-276).
                    Image {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 16; height: 16
                        source: "qrc:/qml/assets/icons/topbar_file.svg"
                        fillMode: Image.PreserveAspectFit
                    }
                    Text {
                        text: qsTr("文件")
                        color: Theme.chromeText
                        font.pixelSize: Theme.fontSizeMD
                        anchors.verticalCenter: parent.verticalCenter
                        Accessible.ignored: true
                    }
                    Image {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 10; height: 10
                        source: "qrc:/qml/assets/icons/sidebutton_dropdown.svg"
                        fillMode: Image.PreserveAspectFit
                        opacity: 0.75
                    }
                }

                MouseArea {
                    id: fileBtnMouse
                    objectName: "topbarFileButton"
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: fileMenu.popup(fileBtn, 0, fileBtn.height)
                }
            }

            // [☰] 二级菜单 (对齐上游 ID_TOP_DROPDOWN_MENU & shotScreen/准备页.png)
            Rectangle {
                id: dropBtn
                objectName: "topbarMoreMenuButton"
                Layout.preferredWidth: 28
                Layout.preferredHeight: 28
                radius: Theme.radiusSM
                color: dropBtnMouse.containsMouse ? Theme.chromeHover : "transparent"
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("编辑 / 视图 / 帮助")
                Accessible.onPressAction: topMenu.popup(dropBtn, 0, dropBtn.height)

                Image {
                    anchors.centerIn: parent
                    width: 16; height: 16
                    source: "qrc:/qml/assets/icons/list-details.svg"
                    fillMode: Image.PreserveAspectFit
                }

                MouseArea {
                    id: dropBtnMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: topMenu.popup(dropBtn, 0, dropBtn.height)
                }

                ToolTip.visible: dropBtnMouse.containsMouse
                ToolTip.text: qsTr("编辑 / 视图 / 帮助")
                ToolTip.delay: 400
            }

            TitleBarDivider { Layout.leftMargin: Theme.insetSM; Layout.rightMargin: Theme.insetSM }

            // Save 按钮 (对齐上游 wxID_SAVE) — Phase 51 SHELL-03: canSave gate (disabled while slicing)
            // topbar-13: 28px hit target with the upstream 18px icon size.
            CxIconButton {
                cxStyle: CxIconButton.Style.Chrome
                buttonSize: 28
                iconSize: 18
                objectName: "topbarSaveButton"
                iconSource: "qrc:/qml/assets/icons/device-floppy.svg"
                toolTipText: qsTr("保存项目")
                enabled: Backend.canSave
                onClicked: {
                    if (Backend.canSave && !Backend.topbarSaveProject())
                        root.saveAsRequested()
                }
            }

            // Undo (对齐上游 wxID_UNDO) — Phase 51 SHELL-03: gate on BOTH page AND canUndo (undo stack non-empty)
            CxIconButton {
                cxStyle: CxIconButton.Style.Chrome
                buttonSize: 28
                iconSize: 18
                objectName: "topbarUndoButton"
                iconSource: "qrc:/qml/assets/icons/arrow-back-up.svg"
                toolTipText: qsTr("撤销")
                enabled: Backend.currentPage === Backend.tp3DEditor && Backend.canUndo
                onClicked: if (Backend.currentPage === Backend.tp3DEditor && Backend.canUndo) root.undoRequested()
            }

            // Redo (对齐上游 wxID_REDO) — Phase 51 SHELL-03: gate on BOTH page AND canRedo (redo stack non-empty)
            CxIconButton {
                cxStyle: CxIconButton.Style.Chrome
                buttonSize: 28
                iconSize: 18
                objectName: "topbarRedoButton"
                iconSource: "qrc:/qml/assets/icons/arrow-forward-up.svg"
                toolTipText: qsTr("重做")
                enabled: Backend.currentPage === Backend.tp3DEditor && Backend.canRedo
                onClicked: if (Backend.currentPage === Backend.tp3DEditor && Backend.canRedo) root.redoRequested()
            }

            // 校准按钮（对齐上游 ID_CALIB & shotScreen/准备页.png: [icon] 校准）
            Rectangle {
                id: calibToolSlot
                objectName: "topbarCalibrationButton"
                Layout.preferredWidth: calibBtnRow.implicitWidth + 14
                Layout.preferredHeight: 28
                radius: Theme.radiusSM
                color: calibBtnMouse.containsMouse ? Theme.chromeHover : "transparent"
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("校准")
                Accessible.onPressAction: {
                    calibMenuPopup.x = 0
                    calibMenuPopup.y = calibToolSlot.height + 4
                    calibMenuPopup.open()
                }

                Row {
                    id: calibBtnRow
                    anchors.centerIn: parent
                    spacing: 4

                    Image {
                        anchors.verticalCenter: parent.verticalCenter
                        width: 16; height: 16
                        source: "qrc:/qml/assets/icons/calib_sf.svg"
                        fillMode: Image.PreserveAspectFit
                    }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: qsTr("校准")
                        color: Theme.chromeText
                        font.pixelSize: Theme.fontSizeMD
                        Accessible.ignored: true
                    }
                }

                MouseArea {
                    id: calibBtnMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        calibMenuPopup.x = 0
                        calibMenuPopup.y = calibToolSlot.height + 4
                        calibMenuPopup.open()
                    }
                }

                ToolTip.visible: calibBtnMouse.containsMouse
                ToolTip.text: qsTr("校准")
                ToolTip.delay: 400

                CxPopup {
                    id: calibMenuPopup
                    // W2 (QmlInteractiveUiTests) opens and inspects the popup.
                    objectName: "calibMenuPopup"
                    width: 250
                    padding: Theme.spacingXS
                    modal: true
                    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

                    component CalibMenuRow: Item {
                        id: row
                        required property string label
                        required property string calibId   // "" = 只跳页
                        property bool enabledRow: true
                        readonly property bool hovered: rowMa.containsMouse
                        width: parent ? parent.width : 0
                        height: 32
                        enabled: row.enabledRow
                        function activateRow() {
                            if (!row.enabledRow)
                                return
                            calibMenuPopup.close()
                            if (row.calibId !== "")
                                Backend.calibrationViewModel.selectItemById(row.calibId)
                            root.calibrationRequested()
                        }
                        Accessible.role: Accessible.MenuItem
                        Accessible.name: row.label
                        Accessible.onPressAction: row.activateRow()

                        Text {
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.spacingMD
                            anchors.verticalCenter: parent.verticalCenter
                            text: row.label
                            color: !row.enabledRow ? Theme.textDisabled
                                  : row.hovered ? Theme.accent : Theme.chromeText
                            font.pixelSize: Theme.fontSizeMD
                            Accessible.ignored: true
                        }
                        Rectangle { anchors.fill: parent; visible: row.hovered && row.enabledRow; color: Theme.chromeHover; radius: Theme.radiusSM; z: -1 }
                        MouseArea {
                            id: rowMa
                            anchors.fill: parent
                            hoverEnabled: true
                            enabled: row.enabledRow
                            cursorShape: Qt.PointingHandCursor
                            onClicked: row.activateRow()
                        }
                    }

                    Column {
                        width: parent.width
                        spacing: 2

                        Repeater {
                            model: root.calibEntries
                            delegate: Column {
                                id: menuColumn
                                required property var modelData
                                width: parent ? parent.width : 0
                                spacing: 2

                                Rectangle {
                                    visible: menuColumn.modelData.separatorBefore
                                    width: parent.width - 2 * Theme.spacingSM
                                    height: 1
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    color: Theme.borderSubtle
                                }

                                CalibMenuRow {
                                    label: menuColumn.modelData.label
                                    calibId: menuColumn.modelData.calibId
                                }
                            }
                        }
                    }
                }
            }

            // Account 占位按钮 (对齐上游 条件按钮，v2.0 仅占位 — CONTEXT.md 决策)
            CxIconButton {
                cxStyle: CxIconButton.Style.Chrome
                buttonSize: 30
                iconSize: 16
                iconSource: "qrc:/qml/assets/icons/printer.svg"
                toolTipText: ""
                enabled: false
                visible: false
            }


            // Publish placeholder (upstream ID_PUBLISH). Deliberately hidden:
            // this port has NO live non-mock cloud-publishing backend, so a
            // visible "发布"/Publish button would be a dead affordance. Keep
            // it out of the layout until a real publish service exists.
            CxIconButton {
                cxStyle: CxIconButton.Style.Chrome
                buttonSize: 30
                iconSize: 16
                iconSource: "qrc:/qml/assets/icons/send-2.svg"
                toolTipText: ""
                enabled: false
                visible: false
            }

            // Stretch spacer
            Item { Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumWidth: 20 }

            // ── RIGHT GROUP: CenteredTitle + Bell + 窗口控制 ──

            // Symmetric right-side spacer balances the left spacer so
            // projectTitleLabel centers cleanly in the title bar instead of
            // drifting against the right-side bell/window buttons.
            Text {
                id: projectTitleLabel
                Layout.alignment: Qt.AlignVCenter
                Layout.maximumWidth: Math.max(160, (root.width - 210) / 2 - 210)
                Layout.minimumWidth: 120
                text: Backend.displayProjectTitle
                color: Theme.chromeText
                font.pixelSize: Theme.fontSizeMD
                elide: Text.ElideRight
                horizontalAlignment: Text.AlignHCenter
                HoverHandler { id: titleHover }
                ToolTip.visible: titleHover.hovered
                ToolTip.text: projectTitleLabel.text
            }

            Item { Layout.fillWidth: true; Layout.fillHeight: true; Layout.minimumWidth: 20 }

            // topbar-9/13: the reference frame keeps a divider + notification
            // bell after the title (prepare_ref.png column samples: x2413
            // divider, x2434-2451 bell glyph, x2481 minimize). Upstream
            // BBLTopbar.cpp:275-363 has no bell tool, but the ref wins. The
            // [▾] menu entry still emits the same bellClicked() signal
            // (main.qml owns the popup).
            TitleBarDivider { Layout.leftMargin: Theme.insetMD; Layout.rightMargin: Theme.insetMD }

            // Bell icon (notification center)
            Item {
                Layout.alignment: Qt.AlignVCenter
                Layout.preferredWidth: 30; Layout.preferredHeight: 30

                CxIconButton {
                    id: bellButton
                    objectName: "topbarBellButton"
                    cxStyle: CxIconButton.Style.Chrome
                    buttonSize: 30
                    iconSize: 14
                    iconSource: "qrc:/qml/assets/icons/bell.svg"
                    toolTipText: qsTr("通知中心")
                    onClicked: root.bellClicked()
                }

                // 8x8 unread badge (Theme.statusError #e04040), gated on the
                // BackendContext unread-history counter.
                Rectangle {
                    visible: Backend.unreadHistoryCount > 0
                    anchors.top: bellButton.top; anchors.topMargin: 2
                    anchors.left: bellButton.left; anchors.leftMargin: 16
                    width: 8; height: 8; radius: Theme.radiusSM
                    color: Theme.statusError
                    z: 1
                }
            }

            // Phase 171 (P1): dark/light theme toggle (OWzx extension --
            // upstream has no chrome toggle; Orca 2.3 dark_color_mode parity).
            // S6: Theme.setTheme forwards into the merged single chain
            // (Backend.requestTheme persists "themeIndex" and re-dispatches);
            // the former parallel AppSettings "ui/theme" write is retired.
            CxIconButton {
                objectName: "topbarThemeToggleButton"
                cxStyle: CxIconButton.Style.Chrome
                buttonSize: 30
                iconSize: 14
                iconSource: "qrc:/qml/assets/icons/theme-toggle.svg"
                toolTipText: Theme.isDark ? qsTr("切换到浅色主题") : qsTr("切换到深色主题")
                onClicked: {
                    const next = Theme.isDark ? "light" : "dark"
                    Theme.setTheme(next)
                }
            }

            // AI 助手入口（启用后常驻；补右缘 22px 窄条难发现的问题）。
            CxButton {
                id: aiToggle
                objectName: "topbarAiToggle"
                Accessible.name: toolTipText
                visible: Backend && Backend.aiControlActive
                cxStyle: CxButton.Style.Chrome
                compact: true
                text: qsTr("AI")
                toolTipText: qsTr("打开 / 关闭 AI 助手")
                onClicked: root.aiAssistantToggleRequested()
            }

            // ── 窗口控制 (TOPBAR-06) ─────────────────────────────────────
            CxIconButton {
                objectName: "topbarMinimizeButton"
                cxStyle: CxIconButton.Style.Chrome
                // R7 (restoration-map): upstream window-control hit area ~50x32.
                // Keep height <= 32 so RowLayout never overflows titleToolRow's 32px row.
                buttonSize: 32
                Layout.preferredWidth: 50
                Layout.preferredHeight: 32
                iconSize: 14
                iconSource: "qrc:/qml/assets/icons/minus.svg"
                toolTipText: qsTr("最小化")
                onClicked: root.windowMinimizeRequested()
            }

            CxIconButton {
                objectName: "topbarMaximizeButton"
                cxStyle: CxIconButton.Style.Chrome
                // R7: upstream ~50x32.
                buttonSize: 32
                Layout.preferredWidth: 50
                Layout.preferredHeight: 32
                iconSize: 14
                iconSource: root.windowVisibility === Window.Maximized
                    ? "qrc:/qml/assets/icons/restore.svg"
                    : "qrc:/qml/assets/icons/maximize.svg"
                toolTipText: root.windowVisibility === Window.Maximized ? qsTr("还原") : qsTr("最大化")
                onClicked: root.windowMaximizeRequested()
            }

            CxIconButton {
                objectName: "topbarCloseButton"
                cxStyle: CxIconButton.Style.ChromeDanger
                // R7: upstream ~50x32.
                buttonSize: 32
                Layout.preferredWidth: 50
                Layout.preferredHeight: 32
                iconSize: 14
                iconSource: "qrc:/qml/assets/icons/x.svg"
                toolTipText: qsTr("关闭")
                onClicked: root.windowCloseRequested()
            }
        }

        Rectangle {
            id: workflowBar
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            // R2+R3 (restoration-map): title bar 32 + navigation row 38.
            anchors.topMargin: 32
            height: 38
            color: Theme.chromeSurface
            clip: true

            RowLayout {
                anchors.fill: parent
                spacing: 0

                Repeater {
                    id: workflowButtons
                    model: root.workflowTabs
                    delegate: Button {
                        id: workflowTab
                        required property int index
                        objectName: "workflowTab" + modelData.pos
                        Accessible.selected: Backend.currentPage === modelData.pos
                        required property var modelData
                        // Reserve only the label and its insets when the strip
                        // is tight. Short tabs release space for longer translations.
                        Layout.fillWidth: true
                        Layout.minimumWidth: Math.ceil(workflowLabel.implicitWidth) + 8
                        Layout.preferredWidth: Math.max(112, Math.ceil(workflowLabel.implicitWidth) + 48)
                        Layout.maximumWidth: Layout.preferredWidth
                        Layout.fillHeight: true
                        activeFocusOnTab: true
                        padding: 0
                        hoverEnabled: true
                        Accessible.name: workflowTab.modelData.label
                        onClicked: root.selectWorkflowTab(workflowTab.modelData)

                        Keys.onPressed: (event) => {
                            // On macOS the default Tab chain can skip buttons.
                            // Leave both ends to the surrounding focus chain.
                            if (event.key === Qt.Key_Tab || event.key === Qt.Key_Backtab) {
                                const back = event.key === Qt.Key_Backtab || (event.modifiers & Qt.ShiftModifier)
                                const neighbor = workflowButtons.itemAt(index + (back ? -1 : 1))
                                if (neighbor) {
                                    neighbor.forceActiveFocus(back ? Qt.BacktabFocusReason : Qt.TabFocusReason)
                                    event.accepted = true
                                }
                                return
                            }
                            if (event.key === Qt.Key_Return
                                    || event.key === Qt.Key_Enter
                                    || event.key === Qt.Key_Space) {
                                root.selectWorkflowTab(workflowTab.modelData)
                                event.accepted = true
                            }
                        }

                        background: Rectangle {
                            color: Backend.currentPage === workflowTab.modelData.pos ? Theme.accent : "transparent"
                        }

                        contentItem: Item {
                            Text {
                                id: workflowLabel
                                objectName: "workflowLabel"
                                anchors.centerIn: parent
                                width: Math.min(implicitWidth, parent.width - 8)
                                text: workflowTab.modelData.label
                                color: Backend.currentPage === workflowTab.modelData.pos ? Theme.textOnAccent : Theme.chromeText
                                font.pixelSize: Theme.fontSizeMD
                                font.bold: Backend.currentPage === workflowTab.modelData.pos
                                elide: Text.ElideRight
                                horizontalAlignment: Text.AlignHCenter
                            }
                        }
                    }
                }

                Item { Layout.fillWidth: true; Layout.fillHeight: true }

                // Slice/export groups -- upstream create_side_tools injects
                // side_tools into the Notebook tab strip (MainFrame.cpp:
                // 1244-1246), so the groups are persistent and only the
                // enabled states flip between pages (slice-1). Upstream
                // ships ONLY these two groups plus a 19DIP tail here
                // (MainFrame.cpp:1956-1961; the sole aux-button Add sits in
                // a comment block), so the former 92x24 Assemble-view toggle
                // is removed from this strip -- the view mode stays
                // reachable through the View menu below (topbar-7/slice-5).
                // Each group is a #2D2D30 backing panel (topbar-14;
                // upstream StateColor::darkModeColorFor(#3B4446) = #2D2D30,
                // StateColor.cpp:28 "Top Bar / Main tab bar bg color";
                // panels at MainFrame.cpp:2496-2498) holding the 14px
                // sidebutton_dropdown chevron and the action pill with a 2px
                // seam between them (upstream 1DIP margins per side,
                // MainFrame.cpp:1942-1944 -- slice-8). Pill states follow the
                // upstream SideButton three-state colors (SideButton.cpp:
                // 29-46) mapped onto the OWzx accent ramp (slice-7); disabled
                // is #818183 bg + #E0E0E0 text (slice-4/topbar-14).
                // slice-4/topbar-14 上游钉色：禁用态深灰在双主题下恒定
                // （原 controlDisabledBg 随主题翻浅，在深色 tab 条上发白 —
                // 2026-10-27 用户像素对比）。
                QtObject {
                    id: sliceExportColors
                    // style-exempt: slice-4 upstream-pinned disabled colors
                    readonly property color disabledBg: "#818183"  // style-exempt: slice-4
                    readonly property color disabledText: "#e0e0e0"  // style-exempt: slice-4
                }

                Rectangle {
                    id: prepareSliceButton
                    objectName: "prepareSliceButton"
                    Layout.minimumWidth: Math.ceil(implicitWidth)
                    property string toolTipText: Backend.editorViewModel ? Backend.editorViewModel.sliceActionHint : qsTr("后端不可用")
                    readonly property bool multiNozzle: Boolean(Backend.editorViewModel && Backend.editorViewModel.multiNozzleConfigured)
                    Layout.alignment: Qt.AlignVCenter
                    implicitWidth: sliceGroupRow.implicitWidth
                    implicitHeight: 24
                    // topbar-14 group backing: upstream darkModeColorFor
                    // (#3B4446) = #2D2D30, pinned DARK in both app themes
                    // (the top chrome is dark in light mode too). The former
                    // Theme.surfaceDeep flipped WHITE in light mode — white
                    // boxes on the dark bar (2026-10-26 user catch).
                    color: root.groupBackingColor
                    // PP2-4: suppress tooltip while multiNozzleConfigured so it
                    // does not collide with the hover FilamentGroupPopup.
                    ToolTip.visible: slicePill.hovered && !prepareSliceButton.multiNozzle && prepareSliceButton.toolTipText.length > 0
                    ToolTip.text: prepareSliceButton.toolTipText
                    ToolTip.delay: 400

                    // PP2-4: hover trigger for FilamentGroupPopup matching upstream
                    // MainFrame.cpp:2382-2389 (only on multi-nozzle printers when
                    // the slice split menu is closed).
                    HoverHandler {
                        id: sliceGroupHover
                        onHoveredChanged: {
                            if (hovered) {
                                filamentGroupPopup.cancelAutoClose()
                                if (prepareSliceButton.multiNozzle && !sliceSplitMenu.visible) {
                                    const p = prepareSliceButton.mapToItem(Overlay.overlay, 0, 0)
                                    filamentGroupPopup.x = Math.max(8, p.x - 228)
                                    filamentGroupPopup.y = p.y + prepareSliceButton.height + 8
                                    if (!filamentGroupPopup.visible)
                                        filamentGroupPopup.openForCurrentPlate()
                                }
                            } else if (filamentGroupPopup.visible) {
                                filamentGroupPopup.armAutoClose()
                            }
                        }
                    }

                    Row {
                        id: sliceGroupRow
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 1  // Orca chevron 与 pill 间 1-2px 细缝（用户裁定）

                        // Chevron block: upstream keeps the option button
                        // accent-colored and always enabled
                        // (MainFrame.cpp:1938, 2478-2482 -- 24x24, 14px icon).
                        AbstractButton {
                            id: sliceChevron
                            objectName: "prepareSliceMenuButton"
                            implicitWidth: 24
                            implicitHeight: 24
                            width: 24
                            height: 24
                            padding: 0
                            hoverEnabled: true
                            activeFocusOnTab: true
                            text: qsTr("切片")
                            Accessible.name: text
                            onClicked: sliceSplitMenu.popup(sliceChevron, 0, sliceChevron.height + 2)
                            Keys.onReturnPressed: (event) => {
                                sliceSplitMenu.popup(sliceChevron, 0, sliceChevron.height + 2)
                                event.accepted = true
                            }
                            Keys.onEnterPressed: (event) => {
                                sliceSplitMenu.popup(sliceChevron, 0, sliceChevron.height + 2)
                                event.accepted = true
                            }
                            background: Rectangle {
                                // Orca 形状：无缝一体胶囊 —— chevron 只圆外侧，
                                // 右缘拉直；启用时深一档绿与 pill 成双色调
                                radius: 0
                                topLeftRadius: 12; bottomLeftRadius: 12
                                border.width: sliceChevron.activeFocus ? 2 : 0
                                border.color: sliceChevron.activeFocus ? Theme.borderFocus : "transparent"
                                color: sliceChevron.pressed ? Theme.accentDark
                                     : sliceChevron.hovered ? Theme.accentLight
                                     : (slicePill.enabled ? Theme.accentDark : Theme.accent)
                            }
                            contentItem: Item {
                                Image {
                                    anchors.centerIn: parent
                                    width: 14; height: 14
                                    source: "qrc:/qml/assets/icons/sidebutton_dropdown.svg"
                                    fillMode: Image.PreserveAspectFit
                                }
                            }
                            HoverHandler { cursorShape: Qt.PointingHandCursor }
                        }

                        AbstractButton {
                            id: slicePill
                            objectName: "prepareSliceActionButton"
                            implicitWidth: sliceLabel.implicitWidth + 40
                            implicitHeight: 24
                            width: implicitWidth
                            height: 24
                            padding: 0
                            hoverEnabled: true
                            activeFocusOnTab: true
                            enabled: Backend.editorViewModel && Backend.editorViewModel.canRequestSlice
                            text: qsTr("切片单盘")
                            Accessible.name: text
                            Accessible.description: prepareSliceButton.toolTipText
                            onClicked: root.sliceSinglePlateRequested()
                            Keys.onReturnPressed: (event) => {
                                if (slicePill.enabled) {
                                    root.sliceSinglePlateRequested()
                                    event.accepted = true
                                }
                            }
                            Keys.onEnterPressed: (event) => {
                                if (slicePill.enabled) {
                                    root.sliceSinglePlateRequested()
                                    event.accepted = true
                                }
                            }

                            background: Rectangle {
                                radius: 0
                                topRightRadius: 12; bottomRightRadius: 12
                                border.width: slicePill.activeFocus ? 2 : 0
                                border.color: slicePill.activeFocus ? Theme.borderFocus : "transparent"
                                color: !slicePill.enabled ? sliceExportColors.disabledBg  // topbar-14/slice-4: #818183 pinned dark
                                     : slicePill.pressed ? Theme.accentDark
                                     : slicePill.hovered ? Theme.accentLight
                                     : Theme.accent
                            }

                            contentItem: Item {
                                Text {
                                    id: sliceLabel
                                    anchors.centerIn: parent
                                    text: slicePill.text
                                    color: slicePill.enabled ? Theme.textOnAccent : sliceExportColors.disabledText
                                    font.pixelSize: Theme.fontSizeLG
                                    Accessible.ignored: true
                                }
                            }

                            HoverHandler {
                                cursorShape: slicePill.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                            }
                        }
                    }
                }

                Item { Layout.preferredWidth: 15; Layout.minimumWidth: 15 }

                Rectangle {
                    id: prepareExportGcodeButton
                    objectName: "prepareExportGcodeButton"
                    Layout.minimumWidth: Math.ceil(implicitWidth)
                    property string toolTipText: Backend.editorViewModel ? Backend.editorViewModel.exportActionHint : qsTr("后端不可用")
                    readonly property bool exportReady: Boolean(Backend.editorViewModel && Backend.editorViewModel.canExportGCode)
                    Layout.alignment: Qt.AlignVCenter
                    implicitWidth: exportGroupRow.implicitWidth
                    implicitHeight: 24
                    color: root.groupBackingColor
                    ToolTip.visible: exportPill.hovered && prepareExportGcodeButton.toolTipText.length > 0
                    ToolTip.text: prepareExportGcodeButton.toolTipText
                    ToolTip.delay: 400

                    Row {
                        id: exportGroupRow
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: 1  // Orca chevron 与 pill 间 1-2px 细缝（用户裁定）

                        AbstractButton {
                            id: exportChevron
                            objectName: "prepareExportMenuButton"
                            implicitWidth: 24
                            implicitHeight: 24
                            width: 24
                            height: 24
                            padding: 0
                            hoverEnabled: true
                            activeFocusOnTab: true
                            text: qsTr("导出")
                            Accessible.name: text
                            onClicked: exportSplitMenu.popup(exportChevron, 0, exportChevron.height + 2)
                            Keys.onReturnPressed: (event) => {
                                exportSplitMenu.popup(exportChevron, 0, exportChevron.height + 2)
                                event.accepted = true
                            }
                            Keys.onEnterPressed: (event) => {
                                exportSplitMenu.popup(exportChevron, 0, exportChevron.height + 2)
                                event.accepted = true
                            }
                            background: Rectangle {
                                radius: 0
                                topLeftRadius: 12; bottomLeftRadius: 12
                                border.width: exportChevron.activeFocus ? 2 : 0
                                border.color: exportChevron.activeFocus ? Theme.borderFocus : "transparent"
                                color: exportChevron.pressed ? Theme.accentDark
                                     : exportChevron.hovered ? Theme.accentLight
                                     : (prepareExportGcodeButton.exportReady ? Theme.accentDark : Theme.accent)
                            }
                            contentItem: Item {
                                Image {
                                    anchors.centerIn: parent
                                    width: 14; height: 14
                                    source: "qrc:/qml/assets/icons/sidebutton_dropdown.svg"
                                    fillMode: Image.PreserveAspectFit
                                }
                            }
                            HoverHandler { cursorShape: Qt.PointingHandCursor }
                        }

                        AbstractButton {
                            id: exportPill
                            objectName: "prepareExportActionButton"
                            implicitWidth: exportLabel.implicitWidth + 40
                            implicitHeight: 24
                            width: implicitWidth
                            height: 24
                            padding: 0
                            hoverEnabled: true
                            activeFocusOnTab: true
                            enabled: prepareExportGcodeButton.exportReady
                            text: qsTr("导出G-code文件")
                            Accessible.name: text
                            Accessible.description: prepareExportGcodeButton.toolTipText
                            onClicked: root.exportGcodeRequested()
                            Keys.onReturnPressed: (event) => {
                                if (exportPill.enabled) {
                                    root.exportGcodeRequested()
                                    event.accepted = true
                                }
                            }
                            Keys.onEnterPressed: (event) => {
                                if (exportPill.enabled) {
                                    root.exportGcodeRequested()
                                    event.accepted = true
                                }
                            }

                            background: Rectangle {
                                radius: 0
                                topRightRadius: 12; bottomRightRadius: 12
                                border.width: exportPill.activeFocus ? 2 : 0
                                border.color: exportPill.activeFocus ? Theme.borderFocus : "transparent"
                                color: !exportPill.enabled ? sliceExportColors.disabledBg
                                     : exportPill.pressed ? Theme.accentDark
                                     : exportPill.hovered ? Theme.accentLight
                                     : Theme.accent
                            }

                            contentItem: Item {
                                Text {
                                    id: exportLabel
                                    anchors.centerIn: parent
                                    text: exportPill.text
                                    color: exportPill.enabled ? Theme.textOnAccent : sliceExportColors.disabledText
                                    font.pixelSize: Theme.fontSizeLG
                                    Accessible.ignored: true
                                }
                            }

                            HoverHandler {
                                cursorShape: exportPill.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                            }
                        }
                    }
                }

                // Upstream create_side_tools trailing spacer
                // (MainFrame.cpp:1958-1961 -- 15DIP between groups, 19DIP tail).
                Item { Layout.preferredWidth: 19; Layout.minimumWidth: 19 }
            }
        }

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: 1
            color: Theme.chromeBorder
        }
    }

    // Phase 110 (FMAP-03): FilamentGroupPopup instance. Bound to the
    // BackendContext EditorViewModel so the popup can read the Phase 108
    // auto-recommended map preview and write the selected mode back.
    FilamentGroupPopup {
        id: filamentGroupPopup
        objectName: "filamentGroupPopup"
        parent: Overlay.overlay
        editorVm: Backend.editorViewModel
        autoCloseDelay: 300
    }

    // ── TitleBarDivider 复用组件 ────────────────────────────────────────
    component TitleBarDivider: Rectangle {
        implicitWidth: 1
        implicitHeight: 18
        radius: Theme.radiusXS
        color: Theme.chromeBorder
    }

    // R5: split-button dropdown menus for the top-right Slice / Export chevrons
    // (upstream Plater::create_side_tools option dropdowns).
    CxMenu {
        id: sliceSplitMenu
        objectName: "topbarSliceSplitMenu"

        CxMenuItem {
            text: qsTr("切片单盘")
            enabled: Boolean(Backend.editorViewModel && Backend.editorViewModel.canRequestSlice)
            onTriggered: root.sliceSinglePlateRequested()
        }
        CxMenuItem {
            text: qsTr("切片全部平板")
            enabled: Boolean(Backend.editorViewModel && Backend.editorViewModel.canSliceAll)
            onTriggered: if (Backend.editorViewModel) Backend.editorViewModel.requestSliceAll()
        }
    }

    CxMenu {
        id: exportSplitMenu
        objectName: "topbarExportSplitMenu"

        CxMenuItem {
            text: qsTr("导出 G-code 文件")
            enabled: prepareExportGcodeButton.exportReady
            onTriggered: root.exportGcodeRequested()
        }
        CxMenuItem {
            text: qsTr("导出切片文件 (.gcode.3mf)...")
            enabled: prepareExportGcodeButton.exportReady
            onTriggered: root.exportSlicedFileRequested()
        }
        CxMenuItem {
            text: qsTr("导出全部平板 G-code...")
            enabled: Backend.canExport
            onTriggered: root.exportAllGcodeRequested()
        }
        MenuSeparator {}
        CxMenuItem {
            text: qsTr("导出项目 (.3mf)...")
            enabled: Backend.canSave && !!Backend.editorViewModel && Backend.editorViewModel.modelCount > 0
            onTriggered: root.exportProjectRequested()
        }
        CxMenuItem {
            text: qsTr("发送到打印机...")
            enabled: prepareExportGcodeButton.exportReady
            onTriggered: root.printRequested()
        }
    }

    // ── [File ▾] 菜单 — 完整覆盖 CONTEXT.md 锁定结构 ───────────────────
    // 顺序：New / Open / Recent / Save / Save As / Import(3MF/STL/OBJ/STEP/AMF) / Export(G-code/3MF/Model) / Quit
    CxMenu {
        id: fileMenu
        objectName: "topbarFileMenu"

        CxMenuItem {
            text: qsTr("新建项目")
            onTriggered: root.newProjectRequested()
        }
        CxMenuItem {
            text: qsTr("打开项目...")
            onTriggered: root.openProjectRequested("")
        }

        // Recent 子菜单 — Instantiator 动态绑定 recentProjects
        CxMenu {
            id: fileRecentMenu
            title: qsTr("最近文件")
            Instantiator {
                model: Backend.projectViewModel ? Backend.projectViewModel.recentProjects : []
                delegate: CxMenuItem {
                    required property string modelData
                    text: modelData
                    // WR-04: modelData is a local QString path (ProjectViewModel::recentProjects),
                    // not QUrl-encoded. topbarOpenProject tolerates both via QUrl::isLocalFile()
                    // fallback — see BackendContext::topbarOpenProject.
                    onTriggered: root.openProjectRequested(modelData)
                }
                onObjectAdded: (index, object) => fileRecentMenu.insertItem(index, object)
                onObjectRemoved: (index, object) => fileRecentMenu.removeItem(object)
            }
            MenuSeparator {}
            CxMenuItem {
                text: qsTr("清空最近文件")
                enabled: Backend.projectViewModel && Backend.projectViewModel.recentProjects.length > 0
                onTriggered: Backend.projectViewModel && Backend.projectViewModel.clearRecentProjects()
            }
        }

        MenuSeparator {}

        CxMenuItem {
            text: qsTr("保存项目")
            // R-P1.I: gated while slicing (topbarSaveProject posts the
            // visible error); save-as fallback only for empty path.
            enabled: Backend.canSave
            onTriggered: {
                if (Backend.canSave && !Backend.topbarSaveProject())
                    root.saveAsRequested()
            }
        }
        CxMenuItem {
            text: qsTr("项目另存为...")
            onTriggered: root.saveAsRequested()
        }

        MenuSeparator {}

        // Import 子菜单 — TOPBAR-02 完整覆盖 — Phase 51 SHELL-03: canImport gate (!isBusy)
        CxMenu {
            title: qsTr("导入")
            CxMenuItem {
                enabled: Backend.canImport
                text: qsTr("导入 3MF")
                onTriggered: root.importModelRequested(qsTr("3MF 文件 (*.3mf)"))
            }
            CxMenuItem {
                enabled: Backend.canImport
                text: qsTr("导入 STL")
                onTriggered: root.importModelRequested(qsTr("STL 文件 (*.stl)"))
            }
            CxMenuItem {
                enabled: Backend.canImport
                text: qsTr("多视角重建")
                onTriggered: Backend.multiView.open()
            }
            CxMenuItem {
                enabled: Backend.canImport
                text: "GLB"
                onTriggered: root.importModelRequested(qsTr("GLB (*.glb)"))
            }
            CxMenuItem {
                enabled: Backend.canImport
                text: qsTr("导入 OBJ")
                onTriggered: root.importModelRequested(qsTr("OBJ 文件 (*.obj)"))
            }
            CxMenuItem {
                enabled: Backend.canImport
                text: qsTr("导入 STEP")
                onTriggered: root.importModelRequested(qsTr("STEP 文件 (*.step *.stp)"))
            }
            CxMenuItem {
                enabled: Backend.canImport
                text: qsTr("导入 AMF")
                onTriggered: root.importModelRequested(qsTr("AMF 文件 (*.amf)"))
            }
            // Phase 237 (VIEW-02): Import Zip Archive (upstream
            // Plater::import_zip_archive, MainFrame.cpp:2327-2329). The
            // existing openModelDialog zip branch opens the FileArchiveDialog
            // (Phase 236), so this reuses the same file dialog + routing.
            CxMenuItem {
                enabled: Backend.canImport
                text: qsTr("导入压缩包...")
                onTriggered: root.importZipRequested()
            }
            // Phase 237 (VIEW-02): Import Configs (upstream MainFrame::
            // load_config_file, MainFrame.cpp:2330-2332). The Qt6 consumer
            // surface is the .json preset bundle (PresetService::
            // importBundle); upstream's zip/orca_* formats have no importer
            // here so they stay out of the filter.
            CxMenuItem {
                text: qsTr("导入配置...")
                onTriggered: root.importConfigsRequested()
            }
        }

        // Export 子菜单 — TOPBAR-02 完整覆盖 — Phase 51 SHELL-03: canExport gate
        CxMenu {
            title: qsTr("导出")
            CxMenuItem {
                enabled: Backend.canExport
                text: qsTr("导出 G-code")
                onTriggered: root.exportGcodeRequested()
            }
            // Phase 237 (VIEW-06): Export plate sliced file as .gcode.3mf
            // (upstream Plater::export_gcode_3mf, Plater.cpp:11499; Ctrl+G
            // "Export plate sliced file", KBShortcutsDialog.cpp:182). Gated
            // on a valid current-plate slice result, matching the Prepare
            // export button's canExportGCode gate.
            CxMenuItem {
                enabled: Backend.editorViewModel && Backend.editorViewModel.canExportGCode
                text: qsTr("导出切片文件...") + "\tCtrl+G"
                onTriggered: root.exportSlicedFileRequested()
            }
            CxMenuItem {
                enabled: Backend.canExport
                text: qsTr("导出各盘 G-code 到文件夹")
                onTriggered: root.exportAllGcodeRequested()
            }
            CxMenuItem {
                enabled: Backend.canExport
                text: qsTr("导出全部盘切片文件 (.gcode.3mf)")
                onTriggered: root.exportAllGcode3mfRequested()
            }
            CxMenuItem {
                enabled: Backend.canSave && !!Backend.editorViewModel && Backend.editorViewModel.modelCount > 0
                text: qsTr("导出项目 3MF...")
                onTriggered: root.exportProject3mfRequested()
            }
            CxMenuItem {
                enabled: Backend.canSave && !!Backend.editorViewModel && Backend.editorViewModel.modelCount > 0
                text: qsTr("导出模型")
                onTriggered: root.exportModelRequested()
            }
            // The model exports below follow upstream can_export_model()
            // (MainFrame.cpp:2027-2030, the gate of MainFrame.cpp:3139-3151):
            // the platter holds at least one object. They export meshes, so
            // they need no slice result -- Backend.canExport is the G-code
            // export gate (a valid current-plate slice).
            CxMenuItem {
                enabled: !!Backend.editorViewModel && Backend.editorViewModel.modelCount > 0
                text: qsTr("全部对象导出为 STL...")
                onTriggered: root.exportStlsRequested()
            }
            // Upstream export family (MainFrame.cpp:2895-2906): every model
            // object, as one Draco-compressed DRC or one DRC per object.
            CxMenuItem {
                enabled: !!Backend.editorViewModel && Backend.editorViewModel.modelCount > 0
                text: qsTr("全部对象导出为单个 DRC...")
                onTriggered: root.exportOneDrcRequested()
            }
            CxMenuItem {
                enabled: !!Backend.editorViewModel && Backend.editorViewModel.modelCount > 0
                text: qsTr("全部对象导出为多个 DRC...")
                onTriggered: root.exportDrcsRequested()
            }
            // Upstream "Export toolpaths as OBJ..." (MainFrame.cpp:3164-3167).
            // Gate = MainFrame::can_export_toolpaths() (MainFrame.cpp:2032-
            // 2034): the preview is shown and holds toolpaths to export; an
            // export already in flight keeps the entry off until it lands.
            CxMenuItem {
                objectName: "exportToolpathsObjMenuItem"
                enabled: Backend.currentViewMode === Backend.vmPreview
                         && !!Backend.previewViewModel
                         && Backend.previewViewModel.canExportToolpathsObj
                         && !Backend.previewViewModel.toolpathsExportRunning
                text: qsTr("导出轨迹 OBJ...")
                onTriggered: root.exportToolpathsObjRequested()
            }
            MenuSeparator {}
            // Phase 236 (DLG-01): Export Preset Bundle entry (upstream
            // ExportPresetBundleDialog; preset export is always available,
            // not gated on a sliced result).
            CxMenuItem {
                text: qsTr("导出预设包...")
                onTriggered: Backend.showExportPresetBundleDialog()
            }
        }

        MenuSeparator {}

        // topbar-6: with the 8th workflow tab removed (upstream TAB_ID set
        // has 7 tabs, MainFrame.hpp:42-52), Preferences stays reachable from
        // the File menu; the existing topMenu entry is kept as well.
        CxMenuItem {
            text: qsTr("偏好设置...")
            onTriggered: root.preferencesRequested()
        }

        MenuSeparator {}

        CxMenuItem {
            text: qsTr("退出")
            onTriggered: root.quitRequested()
        }
    }

    // ── [▾] 二级菜单 — Edit / View / Preferences / Calibration(9+1 占位) / Help
    CxMenu {
        id: topMenu

        // Edit 子菜单
        CxMenu {
            title: qsTr("编辑")
            CxMenuItem {
                text: qsTr("撤销")
                enabled: Backend.currentPage === Backend.tp3DEditor && Backend.canUndo
                onTriggered: if (Backend.currentPage === Backend.tp3DEditor && Backend.canUndo) root.undoRequested()
            }
            CxMenuItem {
                text: qsTr("重做")
                enabled: Backend.currentPage === Backend.tp3DEditor && Backend.canRedo
                onTriggered: if (Backend.currentPage === Backend.tp3DEditor && Backend.canRedo) root.redoRequested()
            }
            MenuSeparator {}
            CxMenuItem {
                text: qsTr("剪切")
                enabled: Backend.editorViewModel && Backend.editorViewModel.hasSelection
                onTriggered: Backend.editorViewModel.cutSelectedObjects()
            }
            CxMenuItem {
                text: qsTr("复制")
                enabled: Backend.editorViewModel && Backend.editorViewModel.hasSelection
                onTriggered: Backend.editorViewModel.copySelectedObjects()
            }
            CxMenuItem {
                text: qsTr("粘贴")
                enabled: Backend.editorViewModel && Backend.editorViewModel.hasClipboardContent
                onTriggered: Backend.editorViewModel.pasteObjects()
            }
            // R15: upstream Edit menu carries Clone Selected (Ctrl+K,
            // MainFrame.cpp:3088) and Duplicate Current Plate (3101). The
            // handlers exist in main.qml (editCloneRequested /
            // editDuplicatePlateRequested) but only the macOS stub menu had
            // the entries -- the Windows CxMenu never emitted the signals.
            CxMenuItem {
                text: qsTr("克隆选中") + "\tCtrl+K"
                enabled: Backend.editorViewModel && Backend.editorViewModel.hasSelection
                onTriggered: root.editCloneRequested()
            }
            CxMenuItem {
                text: qsTr("克隆当前平板")
                enabled: Backend.editorViewModel && Backend.editorViewModel.modelCount > 0
                onTriggered: root.editDuplicatePlateRequested()
            }
            MenuSeparator {}
            CxMenuItem {
                // UI-review-helium P1: this entry used to fire
                // deleteSelection() directly, bypassing the confirm dialog
                // every other delete route goes through (main.qml routes the
                // signal to preparePage.confirmDeleteSelection()).
                text: qsTr("删除选中")
                enabled: Backend.editorViewModel && Backend.editorViewModel.hasSelection
                onTriggered: root.editDeleteRequested()
            }
            // Phase 237 (VIEW-02): Delete All (upstream Ctrl+D, KBShortcuts
            // .cpp:256 "Delete all"; GLCanvas3D.cpp:3210-3213 posts
            // EVT_GLTOOLBAR_DELETE_ALL -> Plater::delete_all_objects_from_
            // model, Plater.cpp:4939). main.qml confirms first.
            CxMenuItem {
                text: qsTr("全部删除") + "\tCtrl+D"
                enabled: Backend.editorViewModel && Backend.editorViewModel.modelCount > 0
                onTriggered: root.deleteAllRequested()
            }
            CxMenuItem {
                text: qsTr("全选")
                onTriggered: if (Backend.editorViewModel) Backend.editorViewModel.selectAllVisibleObjects()
            }
            CxMenuItem {
                text: qsTr("取消选择")
                onTriggered: if (Backend.editorViewModel) Backend.editorViewModel.clearObjectSelection()
            }
        }

        // View submenu -- Phase 237 (VIEW-01). Mirrors the upstream View
        // menu camera presets (MainFrame.cpp:2213-2235 add_common_view_menu_
        // items) plus the projection radio pair, the G-code window check item
        // and the 3D navigator check item from MainFrame.cpp:2601-2638.
        // Wave 4 exposes only controls with a live Qt6 consumer. Labels and
        // overhang are intentionally omitted: labels lack the upstream
        // object-instance text render path, and overhang is only a paint-tool
        // filter rather than a global scene overlay.
        CxMenu {
            id: viewMenu
            // G3 debt ④ (fixed 2026-10-19): a CxMenu without a title renders
            // no parent row in the top-menu popup, which made the whole view
            // menu — including the assembly-view entry — unreachable.
            title: qsTr("视图")

            readonly property bool viewEnabled: Backend.currentPage === Backend.tp3DEditor
                                                || Backend.currentPage === Backend.tpPreview

            CxMenuItem {
                // Upstream ViewDefault (MainFrame.cpp:3001-3005): the oblique
                // plate orientation fitted to the bed (Ctrl+0).
                text: qsTr("默认视图") + "\tCtrl+0"
                enabled: viewMenu.viewEnabled && root.activeViewport !== null
                onTriggered: root.selectViewOnActiveViewport("default")
            }
            CxMenuItem {
                // Upstream ViewPlate (Shortcuts.cpp:148, Ctrl+7): the same
                // oblique orientation aimed at the current plate, camera
                // distance kept (select_plate_view). UI-review-helium P0: the
                // label used to be an empty qsTr("") and rendered as a blank
                // row carrying only its shortcut.
                text: qsTr("平板视图") + "\tCtrl+7"
                enabled: viewMenu.viewEnabled && root.activeViewport !== null
                onTriggered: root.selectViewOnActiveViewport("plate")
            }
            CxMenuItem {
                text: qsTr("顶部视图") + "\tCtrl+1"
                enabled: viewMenu.viewEnabled && root.activeViewport !== null
                onTriggered: root.selectViewOnActiveViewport("top")
            }
            CxMenuItem {
                text: qsTr("底部视图") + "\tCtrl+2"
                enabled: viewMenu.viewEnabled && root.activeViewport !== null
                onTriggered: root.selectViewOnActiveViewport("bottom")
            }
            CxMenuItem {
                text: qsTr("前部视图") + "\tCtrl+3"
                enabled: viewMenu.viewEnabled && root.activeViewport !== null
                onTriggered: root.selectViewOnActiveViewport("front")
            }
            CxMenuItem {
                text: qsTr("后部视图") + "\tCtrl+4"
                enabled: viewMenu.viewEnabled && root.activeViewport !== null
                onTriggered: root.selectViewOnActiveViewport("rear")
            }
            CxMenuItem {
                text: qsTr("左侧视图") + "\tCtrl+5"
                enabled: viewMenu.viewEnabled && root.activeViewport !== null
                onTriggered: root.selectViewOnActiveViewport("left")
            }
            CxMenuItem {
                text: qsTr("右侧视图") + "\tCtrl+6"
                enabled: viewMenu.viewEnabled && root.activeViewport !== null
                onTriggered: root.selectViewOnActiveViewport("right")
            }

            MenuSeparator {}

            CxMenuItem {
                text: qsTr("重置视图")
                enabled: root.preparePageRef !== null
                onTriggered: if (root.preparePageRef) root.preparePageRef.applyFitHintIfReady()
            }
            CxMenuItem {
                text: qsTr("重置窗口布局")
                enabled: viewMenu.viewEnabled
                onTriggered: Backend.resetWindowLayout()
            }
            CxMenuItem {
                text: (root.activeViewport && root.activeViewport.showSelectedOutline ? "✓ " : "")
                      + qsTr("显示选中对象轮廓")
                enabled: viewMenu.viewEnabled && root.activeViewport !== null
                onTriggered: if (root.activeViewport)
                    root.activeViewport.showSelectedOutline = !root.activeViewport.showSelectedOutline
            }

            MenuSeparator {}

            // Projection toggle (upstream View-menu radio pair "Use
            // Perspective View" / "Use Orthogonal View", MainFrame.cpp:2604
            // -2620; persisted upstream as use_perspective_camera).
            CxMenuItem {
                text: (root.activeViewport && !root.activeViewport.orthographicCamera ? "● " : "○ ")
                      + qsTr("使用透视投影")
                enabled: viewMenu.viewEnabled && root.activeViewport !== null
                onTriggered: if (root.activeViewport) root.activeViewport.orthographicCamera = false
            }
            CxMenuItem {
                text: (root.activeViewport && root.activeViewport.orthographicCamera ? "● " : "○ ")
                      + qsTr("使用正交投影")
                enabled: viewMenu.viewEnabled && root.activeViewport !== null
                onTriggered: if (root.activeViewport) root.activeViewport.orthographicCamera = true
            }

            MenuSeparator {}

            // Show G-code Window (upstream MainFrame.cpp:2623-2629 -- enabled
            // only on the Preview tab, toggles show_gcode_window). The Qt6
            // PreviewPage right-panel G-code source view is the consumer.
            CxMenuItem {
                text: (Backend.previewViewModel && Backend.previewViewModel.showGcodeWindow ? "✓ " : "")
                      + qsTr("显示 G-code 窗口")
                enabled: Backend.currentPage === Backend.tpPreview
                          && Backend.previewViewModel !== null
                          && Backend.previewViewModel.previewReady
                onTriggered: if (Backend.previewViewModel)
                    Backend.previewViewModel.setShowGcodeWindow(!Backend.previewViewModel.showGcodeWindow)
            }

            // v5.16 (NAVIGATOR): Show 3D Navigator (upstream MainFrame.cpp:
            // 2630-2638, app_config show_3d_navigator default on,
            // AppConfig.cpp:200 -- "Show 3D navigator in Prepare and Preview
            // scene"). The viewport navigatorEnabled Q_PROPERTY binds this.
            CxMenuItem {
                text: (Backend.settingsViewModel && Backend.settingsViewModel.show3DNavigator ? "✓ " : "")
                      + qsTr("显示 3D 导航器")
                enabled: viewMenu.viewEnabled && Backend.settingsViewModel !== null
                onTriggered: if (Backend.settingsViewModel)
                    Backend.settingsViewModel.setShow3DNavigator(!Backend.settingsViewModel.show3DNavigator)
            }

            MenuSeparator {}

            // topbar-7/slice-5: the Assemble-view entry point lives in the
            // View menu after the tab-strip toggle was removed, matching the
            // upstream select_view("Assemble") view-mode semantics
            // (Plater.cpp:7631 binds the assemble canvas toggle the same way).
            CxMenuItem {
                text: (Backend.currentViewMode === Backend.vmAssembleView ? "✓ " : "")
                      + qsTr("装配视图")
                enabled: Backend.currentPage === Backend.tp3DEditor
                onTriggered: Backend.requestChangeViewMode(Backend.vmAssembleView)
            }
        }

        MenuSeparator {}

        // Alternate route to the notification center; the title-bar bell
        // (topbar-9) emits the same bellClicked() (main.qml owns the popup).
        CxMenuItem {
            text: qsTr("通知中心")
            onTriggered: root.bellClicked()
        }

        MenuSeparator {}

        // Preferences — 仅发射信号（main.qml 打开 Preferences）
        CxMenuItem {
            text: qsTr("偏好设置")
            onTriggered: root.preferencesRequested()
        }

        // Phase 236 (DLG-01): tool dialogs that upstream hosts in the
        // Preferences dialog (now dialogs/PreferencesDialog.qml, opened by
        // the entries above). The same dialog ids also open via the
        // BackendContext request signals.
        CxMenu {
            title: qsTr("工具")
            CxMenuItem {
                text: qsTr("AMS 设置...")
                onTriggered: Backend.showAMSSettingsDialog()
            }
            CxMenuItem {
                text: qsTr("固件...")
                onTriggered: Backend.showFirmwareDialog()
            }
            CxMenuItem {
                text: qsTr("擦料塔...")
                onTriggered: Backend.showWipeTowerDialog()
            }
            CxMenuItem {
                text: qsTr("插件管理...")
                onTriggered: Backend.showPluginManagerDialog()
            }
            CxMenuItem {
                text: qsTr("精简模式...")
                onTriggered: Backend.showEnableLiteModeDialog()
            }
        }

        MenuSeparator {}

        // Calibration submenu aligned with upstream BBLTopbar::GetCalibMenu.
        // MD6: unified with calibMenuPopup and macOS MenuBar via root.calibEntries.
        CxMenu {
            id: topCalibMenu
            title: qsTr("校准")
            CxMenuItem {
                text: qsTr("校准中心")
                onTriggered: root.calibrationRequested()
            }
            MenuSeparator {}
            Instantiator {
                model: root.calibEntries
                delegate: CxMenuItem {
                    required property var modelData
                    text: modelData.label
                    onTriggered: root.openCalibrationEntry(modelData.calibId)
                }
                onObjectAdded: (index, object) => topCalibMenu.insertItem(2 + index, object)
                onObjectRemoved: (index, object) => topCalibMenu.removeItem(object)
            }
        }

        MenuSeparator {}

        // Help 子菜单（对齐上游 generate_help_menu，MainFrame.cpp:2136-2173）
        CxMenu {
            title: qsTr("帮助")
            CxMenuItem {
                text: qsTr("快捷键概览")
                onTriggered: root.shortcutOverviewRequested()
            }
            CxMenuItem {
                text: qsTr("设置向导")
                onTriggered: Backend.showConfigWizard()
            }
            MenuSeparator {}
            CxMenuItem {
                text: qsTr("显示配置文件夹")
                onTriggered: Backend.openConfigFolder()
            }
            CxMenuItem {
                text: qsTr("每日提示")
                onTriggered: root.dailyTipRequested()
            }
            CxMenuItem {
                text: root.updateCheckRunning ? qsTr("正在检查更新…") : qsTr("检查更新")
                enabled: !root.updateCheckRunning
                onTriggered: Backend.checkForUpdates()
            }
            CxMenuItem {
                text: qsTr("网络测试")
                onTriggered: root.networkTestRequested()
            }
            MenuSeparator {}
            // Phase 236 (DLG-03): system information dump entry (upstream
            // Help > System Information).
            CxMenuItem {
                text: qsTr("系统信息")
                onTriggered: Backend.showSysInfoDialog()
            }
            CxMenuItem { text: qsTr("关于 EmberSlice"); onTriggered: root.aboutRequested() }
            CxMenuItem {
                text: qsTr("导出诊断日志...")
                onTriggered: exportDiagnosticLogsDialog.open()
            }
        }
    }

    // 追加 BBLTopbar 缺失的信号（追加在末尾以保持代码可读）
    signal preferencesRequested()
    function focusAiToggle() { aiToggle.forceActiveFocus(Qt.OtherFocusReason) }
    signal aiAssistantToggleRequested()
    signal aboutRequested()
    signal shortcutOverviewRequested()
    signal dailyTipRequested()
    signal networkTestRequested()

    // Drives the busy label on Help > 检查更新.
    property bool updateCheckRunning: Backend ? Backend.updateCheckRunning : false

    // "导出诊断日志..." Save FileDialog (Help menu entry): packs sanitized
    // startup diagnostics + crash logs/dumps + system_summary.txt.
    FileDialog {
        id: exportDiagnosticLogsDialog
        fileMode: FileDialog.SaveFile
        defaultSuffix: "zip"
        nameFilters: [qsTr("Zip (*.zip)")]
        onAccepted: Backend.exportDiagnosticLogs(Backend.urlToLocalPath(selectedFile))
    }
}
