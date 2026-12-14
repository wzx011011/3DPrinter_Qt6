// main.qml — OWzx Slicer slim ApplicationWindow shell
//
// 顶层框架对齐：third_party/OrcaSlicer/src/slic3r/GUI/MainFrame.cpp + BBLTopbar.cpp
// - BBLTopbar.qml 承载完整标题栏（Plan 02-02 Task 1）
// - 9-page StackLayout 与 Backend.TabPosition 枚举 0..8 一一对应（ARCH-01）
// - 所有页面索引通过 Backend.TabPosition.tpX 引用，禁止硬编码整数（Pitfall 1）

import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import QtQuick.Window
import OWzx

ApplicationWindow {
    id: root
    width: 1828
    height: 1000
    visible: true
    title: Backend.projectViewModel ? Backend.projectViewModel.windowTitle : qsTr("OWzx Slicer")
    color: Theme.bgBase
    // Frameless + maximized by default for screenshot parity with OrcaSlicer.
    flags: Qt.Window | Qt.FramelessWindowHint
    visibility: Window.Maximized
    minimumWidth: 1100
    minimumHeight: 700

    readonly property int resizeMargin: 6
    // AI 助手聊天侧栏开关（OWzx-only，docs/ai-control.md）
    property bool aiChatOpen: false
    // STARTUP-DEFER (2026-10-19): Plater (Prepare+Preview+Assemble, ~2.7s of
    // the measured engine->load) builds only after the first paint (timer
    // below) — or immediately when the user actually enters the prepare/
    // preview pages, whichever comes first.
    property bool deferredUiReady: false
    // STARTUP-DEFER stage 2: the ~30 shell dialogs build after Plater, off
    // the critical path (~490ms measured). CxDialogHost.open()/invoke() still
    // force synchronous on-demand builds, so early opens keep working.
    property bool dialogsReady: false

    // Null-safe access to the (possibly not-yet-loaded) Plater's prepare
    // page; every plater.preparePageRef call site routes through this.
    function preparePage()
    {
        return platerLoader.item ? platerLoader.item.preparePageRef : null
    }

    Timer {
        id: deferredUiTimer
        interval: 100
        repeat: false
        running: false
        onTriggered: {
            root.deferredUiReady = true
        }
    }
    // Frame margin is 0 by default: the shell fills the whole window so the
    // app content goes edge-to-edge (matching the OrcaSlicer screenshot).
    readonly property int frameMargin: 0
    // topbar-4 (upstream MainFrame.cpp:524): a standard square-corner system
    // frame -- upstream draws no rounded shell, so the radius is a constant 0
    // (was 18 outside visualCompareMode, which rounded the topbar arc).
    readonly property int frameRadius: 0
    readonly property int prepareChromeHeight: 70

    // R-P0.6: force-close is set ONLY after the dirty-project guard is
    // satisfied (confirm dialog accepted, or the project is clean).
    // Qt.quit() never delivers a QCloseEvent, so every quit entry point
    // (frameless X button, File>退出) must go through requestQuit() --
    // a direct Qt.quit() silently bypasses the dirty-project confirm.
    property bool forceClose: false
    property string pendingGuardAction: ""
    property string pendingOpenPath: ""
    property bool openDialogGuardApproved: false
    property bool gcode3mfExportAll: false  // AU-gcode3mf: dialog mode (single vs all plates)
    // AU-dirty guard flow (upstream Plater::close_with_confirm): tri-state
    // remembered choice (Backend.dirtyProjectChoice 0=ask/1=save/2=discard).
    property bool guardSaveInFlight: false
    property bool guardSaveAsPending: false
    property bool guardProjectSavedThisRound: false
    property int guardRememberedAtOpen: 0
    // Tab-switch latency probe token. Set to the token returned by
    // Backend.beginLatency(...) when BBLTopbar starts a tab switch, then
    // consumed by the onCurrentPageChanged handler to close the measurement.
    // Declared here on root so both sides resolve with no QML error.
    property int activeTabSwitchToken: -1

    function guardIsDirty() {
        return Backend.projectViewModel && Backend.projectViewModel.isDirty
    }
    function guardDecide() {
        if (!root.guardIsDirty())
            return "proceed"
        var c = Backend.dirtyProjectChoice()
        if (c === 2)
            return "proceed"
        if (c === 1)
            return "save"
        return "dialog"
    }
    function proceedGuardAction() {
        var action = root.pendingGuardAction
        var path = root.pendingOpenPath
        root.pendingGuardAction = ""
        root.pendingOpenPath = ""
        root.guardSaveInFlight = false
        root.guardSaveAsPending = false
        if (action === "quit" || action === "open")
            root.guardProjectSavedThisRound = false
        // action "new" keeps the flag until the preset stage resolves
        if (action === "quit") {
            root.forceClose = true
            Qt.quit()
        } else if (action === "open") {
            if (path !== "")
                Backend.topbarOpenProject(path)
            else {
                root.openDialogGuardApproved = true
                openProjectDialog.open()
            }
        } else if (action === "gcode") {
            Backend.openExternalGcode(path)
        } else if (action === "new") {
            if (Backend.presetsModified()) {
                var pc = Backend.presetGuardChoice()
                if (pc === 1) {
                    Backend.applyNewProjectPresetChoice("keep")
                    root.guardProjectSavedThisRound = false
                    Backend.topbarNewProject()
                } else if (pc === 2) {
                    var rr = Backend.applyNewProjectPresetChoice("discard")
                    if (rr !== "failed") {
                        root.guardProjectSavedThisRound = false
                        Backend.topbarNewProject()
                    }
                } else {
                    root.pendingGuardAction = "newpreset"
                    presetGuardDialog.open()
                }
            } else {
                root.guardProjectSavedThisRound = false
                Backend.topbarNewProject()
            }
        } else if (action === "newpreset") {
            root.guardProjectSavedThisRound = false
            Backend.topbarNewProject()
        }
    }
    function abortGuard() {
        root.pendingGuardAction = ""
        root.pendingOpenPath = ""
        root.guardSaveInFlight = false
        root.guardSaveAsPending = false
        root.guardProjectSavedThisRound = false
        newProjectDialog.close()
        presetGuardDialog.close()
        presetSaveAsDialog.close()
    }
    function startGuardSave() {
        if (root.guardSaveInFlight)
            return
        if (rememberDiscardCheck.checked)
            Backend.setDirtyProjectChoice(1)
        root.guardSaveInFlight = true
        if (Backend.projectViewModel && Backend.projectViewModel.currentProjectPath !== "") {
            if (!Backend.topbarSaveProject())
                root.onGuardSaveFinished(false)
        } else {
            root.guardSaveAsPending = true
            newProjectDialog.close()
            saveProjectAsDialog.open()
        }
    }
    function onGuardSaveFinished(success) {
        if (!root.guardSaveInFlight && !root.guardSaveAsPending)
            return
        root.guardSaveInFlight = false
        root.guardSaveAsPending = false
        if (success) {
            root.guardProjectSavedThisRound = true
            newProjectDialog.close()
            root.proceedGuardAction()
        } else if (root.guardRememberedAtOpen === 1) {
            // Upstream: a remembered "yes" whose save is cancelled proceeds
            // as discard (Plater::close_with_confirm); a fresh choice aborts.
            newProjectDialog.close()
            root.proceedGuardAction()
        } else {
            root.abortGuard()
        }
    }
    // AU-grouping (upstream Plater::load_files ask_multi): multi-file sets
    // without any .3mf/.amf member ask "single object with multiple parts?"
    // plus Auto-Drop. Returns true when the dialog took over the import.
    property var pendingImportPaths: []
    function groupingApplicable(paths) {
        if (!paths || paths.length < 2)
            return false
        for (var i = 0; i < paths.length; ++i) {
            var lower = paths[i].toLowerCase()
            if (lower.endsWith(".3mf") || lower.endsWith(".amf"))
                return false
        }
        return true
    }
    function maybeGroupImport(paths) {
        if (!root.groupingApplicable(paths))
            return false
        root.pendingImportPaths = paths.slice()
        importGroupingDialog.open()
        return true
    }
    function proceedGroupedImport(singleObject) {
        var paths = root.pendingImportPaths
        root.pendingImportPaths = []
        importGroupingDialog.close()
        if (Backend.editorViewModel && paths.length > 0)
            Backend.editorViewModel.addFilesToCurrentPlateGrouped(
                paths, singleObject, autoDropCheck.checked)
    }

    function handleGuard(action, path) {
        if (root.guardSaveInFlight || newProjectDialog.visible || presetGuardDialog.visible || presetSaveAsDialog.visible)
            return
        // Pin close_with_confirm: an empty project (no model dirt, no
        // objects) short-circuits the project stage straight to the preset
        // check, even though the combined isDirty star includes presets.
        if (action === "new" && Backend.projectViewModel
            && !Backend.projectViewModel.modelDirty
            && Backend.editorViewModel && Backend.editorViewModel.modelCount === 0) {
            root.pendingGuardAction = action
            root.pendingOpenPath = path || ""
            root.proceedGuardAction()
            return
        }
        var decision = root.guardDecide()
        if (decision === "proceed") {
            root.pendingGuardAction = action
            root.pendingOpenPath = path || ""
            root.proceedGuardAction()
        } else if (decision === "save") {
            root.pendingGuardAction = action
            root.pendingOpenPath = path || ""
            root.guardRememberedAtOpen = 1
            root.startGuardSave()
        } else {
            root.pendingGuardAction = action
            root.pendingOpenPath = path || ""
            root.guardRememberedAtOpen = Backend.dirtyProjectChoice()
            newProjectDialog.open()
        }
    }

    onClosing: function(close) {
        if (root.forceClose) {
            close.accepted = true
            return
        }
        if (root.guardDecide() !== "proceed") {
            close.accepted = false
            root.handleGuard("quit", "")
        }
    }

    function requestQuit() {
        root.handleGuard("quit", "")
    }

    function requestNewProject() {
        root.handleGuard("new", "")
    }

    function requestOpenProject(filePath) {
        var path = filePath || ""
        if (path !== "" && root.openDialogGuardApproved) {
            root.openDialogGuardApproved = false
            Backend.topbarOpenProject(path)
            return
        }
        if (root.guardIsDirty() && root.guardDecide() === "proceed" && path === "") {
            root.openDialogGuardApproved = true
            openProjectDialog.open()
            return
        }
        if (path === "" && !root.guardIsDirty()) {
            openProjectDialog.open()
            return
        }
        root.handleGuard("open", path)
    }

    CxDialog {
        id: presetGuardDialog
        objectName: "presetGuardDialog"
        dialogTitle: qsTr("新建项目")
        width: 420
        height: 220
        padding: Theme.spacingXL
        function discardPresets() {
            if (rememberPresetCheck.checked) Backend.setPresetGuardChoice(2)
            var r = Backend.applyNewProjectPresetChoice("discard")
            if (r !== "failed") { presetGuardDialog.close(); root.pendingGuardAction = "newpreset"; root.proceedGuardAction() }
        }
        function keepPresets() {
            if (rememberPresetCheck.checked) Backend.setPresetGuardChoice(1)
            Backend.applyNewProjectPresetChoice("keep")
            presetGuardDialog.close()
            root.pendingGuardAction = "newpreset"
            root.proceedGuardAction()
        }
        function savePresets() {
            presetGuardDialog.close()
            presetSaveAsDialog.resetSelection()
            presetSaveAsDialog.open()
        }
        function reject() {
            presetGuardDialog.close()
            root.abortGuard()
        }
        Column {
            anchors.fill: parent
            spacing: Theme.spacingLG
            Text {
                text: qsTr("部分预设已修改。\n可以保留修改用于新项目、放弃，或保存为新预设。")
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSize13
                wrapMode: Text.Wrap
                width: parent.width
            }
            CxCheckBox {
                id: rememberPresetCheck
                objectName: "rememberPresetCheck"
                text: qsTr("记住我的选择（不再提醒）")
            }
            Row {
                anchors.right: parent.right
                spacing: Theme.spacingMD
                CxButton { width: 80; text: qsTr("取消"); onClicked: presetGuardDialog.reject() }
                CxButton { width: 80; text: qsTr("放弃"); onClicked: presetGuardDialog.discardPresets() }
                CxButton { width: 80; text: qsTr("保存"); enabled: !root.guardProjectSavedThisRound; opacity: root.guardProjectSavedThisRound ? 0.35 : 1.0; onClicked: presetGuardDialog.savePresets() }
                CxButton { width: 80; text: qsTr("保留"); cxStyle: CxButton.Style.Primary; onClicked: presetGuardDialog.keepPresets() }
            }
        }
    }

    CxDialog {
        id: presetSaveAsDialog
        objectName: "presetSaveAsDialog"
        dialogTitle: qsTr("另存为新预设")
        width: 420
        height: 260
        padding: Theme.spacingXL
        property string saveError: ""
        property var checkedKeysByTier: ({})
        property var dirtyKeysByTier: ({})
        function resetSelection() {
            var all = {}
            var tiers = ["print", "filament", "printer"]
            for (var ti = 0; ti < tiers.length; ++ti) {
                var tier = tiers[ti]
                var keys = []
                if (Backend.configViewModel && Backend.modifiedPresetTiers().indexOf(tier) >= 0) {
                    var n = Backend.configViewModel.tierModifiedCount(tier)
                    for (var i = 0; i < n; ++i) keys.push(Backend.configViewModel.tierModifiedKey(tier, i))
                }
                all[tier] = keys
            }
            presetSaveAsDialog.checkedKeysByTier = all
            presetSaveAsDialog.dirtyKeysByTier = all
            presetSaveAsDialog.saveError = ""
            printNameField.text = ""
            filamentNameField.text = ""
            printerNameField.text = ""
        }
        function submitSaveAs() {
            var names = {}
            if (printNameField.text.trim() !== "") names["print"] = printNameField.text.trim()
            if (filamentNameField.text.trim() !== "") names["filament"] = filamentNameField.text.trim()
            if (printerNameField.text.trim() !== "") names["printer"] = printerNameField.text.trim()
            var r = Backend.applyNewProjectPresetSaveAsSelected(names, presetSaveAsDialog.checkedKeysByTier)
            if (r === "save") {
                presetSaveAsDialog.saveError = ""
                presetSaveAsDialog.close()
                presetGuardDialog.close()
                root.pendingGuardAction = "newpreset"
                root.proceedGuardAction()
            } else {
                presetSaveAsDialog.saveError = qsTr("保存失败：名称非法、已存在或缺少必填项，原工程未清除。")
            }
        }
        Column {
            anchors.fill: parent
            spacing: Theme.spacingMD
            Text { text: qsTr("为每个已修改的预设层输入新名称（不会覆盖已有预设）："); color: Theme.textPrimary; font.pixelSize: Theme.fontSize13; wrapMode: Text.Wrap; width: parent.width }
            Row {
                visible: (presetSaveAsDialog.dirtyKeysByTier["print"] || []).length > 0
                spacing: Theme.spacingMD
                Text { text: qsTr("打印配置文件"); width: 110; color: Theme.textPrimary }
                TextField { id: printNameField; objectName: "presetSaveAsPrintName"; width: 220; placeholderText: qsTr("新名称") }
            }
            Column {
                visible: (presetSaveAsDialog.dirtyKeysByTier["print"] || []).length > 0
                Repeater {
                    model: presetSaveAsDialog.dirtyKeysByTier["print"] || []
                    Row {
                        id: rowPrint
                        required property var modelData
                        spacing: Theme.spacingMD
                        CxCheckBox {
                            objectName: "presetSaveAsKeyCheck-print-" + rowPrint.modelData
                            checked: true
                            text: rowPrint.modelData
                            onCheckedChanged: {
                                var keys = (presetSaveAsDialog.checkedKeysByTier["print"] || []).slice()
                                var k = rowPrint.modelData
                                var at = keys.indexOf(k)
                                if (checked && at < 0) keys.push(k)
                                if (!checked && at >= 0) keys.splice(at, 1)
                                var all = presetSaveAsDialog.checkedKeysByTier
                                all["print"] = keys
                                presetSaveAsDialog.checkedKeysByTier = all
                            }
                        }
                    }
                }
            }
            Row {
                visible: (presetSaveAsDialog.dirtyKeysByTier["filament"] || []).length > 0
                spacing: Theme.spacingMD
                Text { text: qsTr("耗材配置文件"); width: 110; color: Theme.textPrimary }
                TextField { id: filamentNameField; objectName: "presetSaveAsFilamentName"; width: 220; placeholderText: qsTr("新名称") }
            }
            Column {
                visible: (presetSaveAsDialog.dirtyKeysByTier["filament"] || []).length > 0
                Repeater {
                    model: presetSaveAsDialog.dirtyKeysByTier["filament"] || []
                    Row {
                        id: rowFilament
                        required property var modelData
                        spacing: Theme.spacingMD
                        CxCheckBox {
                            objectName: "presetSaveAsKeyCheck-filament-" + rowFilament.modelData
                            checked: true
                            text: rowFilament.modelData
                            onCheckedChanged: {
                                var keys = (presetSaveAsDialog.checkedKeysByTier["filament"] || []).slice()
                                var k = rowFilament.modelData
                                var at = keys.indexOf(k)
                                if (checked && at < 0) keys.push(k)
                                if (!checked && at >= 0) keys.splice(at, 1)
                                var all = presetSaveAsDialog.checkedKeysByTier
                                all["filament"] = keys
                                presetSaveAsDialog.checkedKeysByTier = all
                            }
                        }
                    }
                }
            }
            Row {
                visible: (presetSaveAsDialog.dirtyKeysByTier["printer"] || []).length > 0
                spacing: Theme.spacingMD
                Text { text: qsTr("打印机配置文件"); width: 110; color: Theme.textPrimary }
                TextField { id: printerNameField; objectName: "presetSaveAsPrinterName"; width: 220; placeholderText: qsTr("新名称") }
            }
            Column {
                visible: (presetSaveAsDialog.dirtyKeysByTier["printer"] || []).length > 0
                Repeater {
                    model: presetSaveAsDialog.dirtyKeysByTier["printer"] || []
                    Row {
                        id: rowPrinter
                        required property var modelData
                        spacing: Theme.spacingMD
                        CxCheckBox {
                            objectName: "presetSaveAsKeyCheck-printer-" + rowPrinter.modelData
                            checked: true
                            text: rowPrinter.modelData
                            onCheckedChanged: {
                                var keys = (presetSaveAsDialog.checkedKeysByTier["printer"] || []).slice()
                                var k = rowPrinter.modelData
                                var at = keys.indexOf(k)
                                if (checked && at < 0) keys.push(k)
                                if (!checked && at >= 0) keys.splice(at, 1)
                                var all = presetSaveAsDialog.checkedKeysByTier
                                all["printer"] = keys
                                presetSaveAsDialog.checkedKeysByTier = all
                            }
                        }
                    }
                }
            }
            Text {
                visible: presetSaveAsDialog.saveError !== ""
                text: presetSaveAsDialog.saveError
                color: Theme.statusError
                wrapMode: Text.Wrap
                width: parent.width
            }
            Row {
                anchors.right: parent.right
                spacing: Theme.spacingMD
                CxButton { width: 80; text: qsTr("取消"); onClicked: { presetSaveAsDialog.close(); presetGuardDialog.open() } }
                CxButton { width: 80; text: qsTr("保存"); cxStyle: CxButton.Style.Primary; onClicked: presetSaveAsDialog.submitSaveAs() }
            }
        }
    }

    // AU-grouping dialog (upstream RichMessageDialog ask_multi,
    // Plater.cpp:10096-10124): single-object-with-parts choice + Auto-Drop.
    CxDialog {
        id: importGroupingDialog
        dialogTitle: qsTr("多文件导入")
        width: 420
        height: 190
        padding: Theme.spacingXL

        Column {
            anchors.fill: parent
            spacing: Theme.spacingLG
            Text {
                text: qsTr("要将这些文件作为一个多部件对象导入吗？")
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSize13
                wrapMode: Text.Wrap
                width: parent.width
            }
            CxCheckBox {
                id: autoDropCheck
                checked: true
                text: qsTr("Auto-Drop（自动落底）")
            }
            Row {
                anchors.right: parent.right
                spacing: Theme.spacingMD
                CxButton {
                    cxStyle: CxButton.Style.Secondary
                    width: 80
                    text: qsTr("取消")
                    onClicked: {
                        root.pendingImportPaths = []
                        importGroupingDialog.close()
                    }
                }
                CxButton {
                    cxStyle: CxButton.Style.Secondary
                    width: 130
                    text: qsTr("作为多个对象导入")
                    onClicked: root.proceedGroupedImport(false)
                }
                CxButton {
                    cxStyle: CxButton.Style.Primary
                    width: 150
                    text: qsTr("作为多部件对象导入")
                    onClicked: root.proceedGroupedImport(true)
                }
            }
        }
    }

    CxDialogHost {
        id: openModelDialog
        deferredGate: root.dialogsReady
        sourceComponent: FileDialog {
        objectName: "openModelFileDialog"
        title: qsTr("打开模型文件")
        fileMode: FileDialog.OpenFiles
        nameFilters: [
            qsTr("3MF 文件 (*.3mf)"),
            qsTr("STL 文件 (*.stl)"),
            qsTr("OBJ 文件 (*.obj)"),
            qsTr("STEP 文件 (*.step *.stp)"),
            qsTr("AMF 文件 (*.amf)"),
            qsTr("SVG 文件 (*.svg)"),
            qsTr("G-code 文件 (*.gcode)"),
            qsTr("压缩包 (*.zip)"),
            qsTr("所有文件 (*)")
        ]
        onAccepted: acceptPickedUrls((selectedFiles && selectedFiles.length > 0)
                                     ? selectedFiles : [selectedFile])
        function acceptPickedUrls(pickedUrls) {
            // AU-grouping: multi-selection routes through the ask_multi
            // decision when applicable (upstream MultipleOther). Every picked
            // url is decoded through Backend.urlToLocalPath (Qt 6 QML url
            // values expose no toLocalFile()).
            var picked = (pickedUrls && pickedUrls.length > 0) ? pickedUrls : []
            if (picked.length === 0)
                return
            if (picked.length > 1) {
                var allPaths = []
                for (var i = 0; i < picked.length; ++i)
                    allPaths.push(Backend.urlToLocalPath(picked[i]))
                var hasSpecial = allPaths.some(function(p) {
                    var l = p.toLowerCase()
                    return l.endsWith(".zip") || l.endsWith(".gcode") || l.endsWith(".svg")
                })
                if (!hasSpecial) {
                    if (root.maybeGroupImport(allPaths))
                        return
                    if (Backend.editorViewModel)
                        Backend.editorViewModel.addFilesToCurrentPlate(allPaths)
                    return
                }
                // Mixed special files: import model files only, note the rest.
                var modelOnly = allPaths.filter(function(p) {
                    var l = p.toLowerCase()
                    return !(l.endsWith(".zip") || l.endsWith(".gcode") || l.endsWith(".svg"))
                })
                if (modelOnly.length > 0 && Backend.editorViewModel) {
                    if (!root.maybeGroupImport(modelOnly))
                        Backend.editorViewModel.addFilesToCurrentPlate(modelOnly)
                    return
                }
                // fall through to single-file handling for the special pick
                picked = [picked[0]]
            }
            // Phase 236 (DLG-03): zip archives open the FileArchiveDialog tree
            // (upstream FileArchiveDialog) instead of a direct import.
            // FB-R1-03/04: selectedFile is a file:// URL — the zip/gcode
            // branches hand it to APIs that expect a local path, so decode
            // it once here (topbarImportModel normalizes internally, the
            // other two branches did not and silently no-op'd). QML url
            // values expose no toLocalFile(): the one decoder is
            // BackendContext::urlToLocalPath.
            var modelPath = Backend.urlToLocalPath(picked[0])
            if (modelPath.toLowerCase().substring(modelPath.length - 4) === ".zip") {
                fileArchiveDialog.invoke("openFor", modelPath)
                return
            }
            // GAP-6: an externally sliced .gcode opens as a new project in
            // the preview-only context (upstream Plater::load_gcode,
            // Plater.cpp:10037-10058).
            if (modelPath.toLowerCase().substring(modelPath.length - 6) === ".gcode") {
                root.handleGuard("gcode", modelPath)
                return
            }
            // R1C-02 / C10: an .svg becomes an embossed part of the selection,
            // or a new object when nothing is selected (EditorViewModel).
            if (modelPath.toLowerCase().substring(modelPath.length - 4) === ".svg") {
                if (Backend.editorViewModel)
                    Backend.editorViewModel.importSvgFile(modelPath)
                return
            }
            Backend.topbarImportModel(modelPath)
        }
        }
    }

    CxDialogHost {
        id: openProjectDialog
        deferredGate: root.dialogsReady
        sourceComponent: FileDialog {
        title: qsTr("打开项目")
        nameFilters: [qsTr("项目文件 (*.3mf *.cxprj *.json)"), qsTr("所有文件 (*)")]
        onAccepted: root.requestOpenProject(selectedFile.toString())
        onRejected: root.openDialogGuardApproved = false
        }
    }

    CxDialogHost {
        id: saveProjectAsDialog
        deferredGate: root.dialogsReady
        sourceComponent: FileDialog {
        title: qsTr("项目另存为")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("项目文件 (*.3mf *.cxprj)"), qsTr("项目元数据 (*.json)")]
        onAccepted: {
            Backend.topbarSaveProjectAs(selectedFile.toString())
        }
        onRejected: {
            if (root.guardSaveAsPending)
                root.onGuardSaveFinished(false)
        }
        }
    }

    CxDialogHost {
        id: exportModelDialog
        deferredGate: root.dialogsReady
        sourceComponent: FileDialog {
        title: qsTr("导出模型")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("STL (*.stl)"), qsTr("3MF (*.3mf)"), qsTr("OBJ (*.obj)")]
        defaultSuffix: "stl"
        onAccepted: {
            // FB-R7-07 (P1): replace("file:///", "") stripped the LEADING
            // SLASH, so the export ran against a relative path
            // ("home/...") that its_write_stl_binary could not open --
            // silently. The pick decodes through the single QML-side
            // decoder Backend.urlToLocalPath (keeps the root slash,
            // resolves CJK/spaces/% escapes).
            var path = Backend.urlToLocalPath(selectedFile)
            // FB-R7-07 follow-up: the QtQuick dialog can accept with a
            // scheme-less breadcrumb path that lost the root slash
            // ("home/..."); the exporter needs an absolute path.
            if (path.length > 0 && path.charAt(0) !== "/")
                path = "/" + path
            var ext = path.split(".").pop().toLowerCase()
            if (Backend.editorViewModel)
                Backend.editorViewModel.exportModel(path, ext)
        }
        }
    }

    // Phase 237 (VIEW-02): Import Configs file dialog (upstream MainFrame::
    // load_config_file, MainFrame.cpp:3209-3211). Only *.json has a real Qt6
    // importer (PresetService::importBundle).
    CxDialogHost {
        id: importConfigsDialog
        deferredGate: root.dialogsReady
        sourceComponent: FileDialog {
        title: qsTr("导入配置")
        nameFilters: [qsTr("配置文件 (*.json)"), qsTr("所有文件 (*)")]
        onAccepted: Backend.topbarImportConfigs(selectedFile.toString())
        }
    }

    // Phase 237 (VIEW-06): export the plate sliced file as .gcode.3mf
    // (upstream Plater::export_gcode_3mf "Save Sliced file as:",
    // Plater.cpp:11436-11448). No defaultSuffix: the target carries a
    // double extension (.gcode.3mf) and the ViewModel appends it when
    // missing (upstream appends .3mf the same way, Plater.cpp:11546-11547).
    CxDialogHost {
        id: exportGcode3mfDialog
        deferredGate: root.dialogsReady
        sourceComponent: FileDialog {
        title: qsTr("保存切片文件")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("切片文件 (*.gcode.3mf)")]
        onAccepted: {
            if (Backend.editorViewModel) {
                if (root.gcode3mfExportAll)
                    Backend.editorViewModel.requestExportGcode3mfAll(selectedFile.toString())
                else
                    Backend.editorViewModel.requestExportGcode3mf(selectedFile.toString())
            }
        }
        }
    }

    // AU-gcode3mf follow-up: ordinary project 3MF pure export dialog
    // (upstream "Export Generic 3MF" menu semantics via export_3mf_copy:
    // archives the whole project without becoming the project file).
    CxDialogHost {
        id: exportProject3mfDialog
        deferredGate: root.dialogsReady
        sourceComponent: FileDialog {
        title: qsTr("导出项目 3MF")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("项目文件 (*.3mf)")]
        defaultSuffix: "3mf"
        onAccepted: {
            if (Backend.editorViewModel)
                Backend.editorViewModel.requestExportProject3mfCopy(selectedFile.toString())
        }
        }
    }

    // Latency 跟踪迁移：endLatency 在 currentPage 改变后触发
    // (替代旧 onFrameSwapped + pendingSwitchTargetPage 逻辑 — Pitfall 3)
    CxDialogHost {
        id: exportAllGcodeDialog
        deferredGate: root.dialogsReady
        sourceComponent: FolderDialog {
        title: qsTr("导出全部平板 G-code")
        onAccepted: {
            if (Backend.editorViewModel)
                Backend.editorViewModel.requestExportAllGCode(selectedFolder.toString())
        }
        }
    }

    Connections {
        target: Backend
        function onImportGroupingRequested(filePaths) {
            root.maybeGroupImport(filePaths.slice())
        }
        function onProjectSaveFinished(success, filePath, error) {
            root.onGuardSaveFinished(success)
        }
    }
    Connections {
        target: Backend
        function onCrashRecoveryAvailable() {
            // Prompt the user on startup when a prior unclean exit left
            // a pending recovery (AutoSaveService session.json + snapshot).
            if (root.crashRecoveryDialog)
                root.crashRecoveryDialog.open()
        }
    }
    Connections {
        target: Backend
        function onCurrentPageChanged() {
            if (root.activeTabSwitchToken >= 0) {
                Backend.endLatency(root.activeTabSwitchToken)
                root.activeTabSwitchToken = -1
            }
        }
        function onExportGCodeRequested() {
            const p = root.preparePage()
            if (p) p.openExportDialog()
        }
    }

    // Upstream MultiMachineManagerPage::EVT_MULTI_DEVICE_VIEW routes the
    // selected device to Monitor::jump_to_monitor(dev_id). Keep identity
    // resolution in MonitorViewModel and page navigation in the shell.
    Connections {
        target: Backend.multiMachineViewModel
        function onDeviceViewRequested(ip, name, model) {
            if (!Backend.monitorViewModel
                || !Backend.monitorViewModel.selectDeviceByIdentity(ip, name)) {
                Backend.postNotification(qsTr("Device is no longer available in Monitor."),
                                         qsTr("Device"), 2)
                return
            }
            Backend.requestSelectTab(Backend.tpDevice)
        }
    }

    // Phase 237 (VIEW-02): delete-all destructive confirm (upstream
    // "All objects will be removed, continue?" message, Plater.cpp:11107;
    // confirm runs EditorViewModel::clearWorkspace, the OWzx equivalent of
    // delete_all_objects_from_model, Plater.cpp:4939).
    CxDialogHost {
        id: deleteAllConfirm
        deferredGate: root.dialogsReady
        sourceComponent: ConfirmDialog {
        dialogTitle: qsTr("全部删除")
        message: qsTr("将移除所有对象，是否继续？")
        confirmText: qsTr("删除")
        onAccepted: if (Backend.editorViewModel) Backend.editorViewModel.clearWorkspace()
        }
    }

    // Upstream StepMeshDialog (Plater::load_files STEP branch): the import
    // pauses inside StepMeshPrompt::ask until the dialog answers. The shell
    // declares itself the presenter once loaded; without one (headless runs)
    // the stored defaults are used, as with enable_step_mesh_setting off.
    readonly property var stepMeshPrompt: Backend.editorViewModel ? Backend.editorViewModel.stepMeshPrompt : null
    CxDialogHost {
        id: stepMeshDialog
        deferredGate: root.dialogsReady
        sourceComponent: StepMeshDialog { prompt: root.stepMeshPrompt }
    }
    Connections {
        target: root.stepMeshPrompt
        function onDialogRequested() { stepMeshDialog.open() }
    }
    onStepMeshPromptChanged: if (stepMeshPrompt) stepMeshPrompt.presenterAttached = true
    Component.onDestruction: {
        if (stepMeshPrompt) stepMeshPrompt.presenterAttached = false
        if (multipartPrompt) multipartPrompt.presenterAttached = false
    }

    // Upstream add_model multi-part confirm: the import pauses inside
    // MultipartPrompt::ask until the dialog answers YES/NO.
    readonly property var multipartPrompt: Backend.editorViewModel ? Backend.editorViewModel.multipartPrompt : null
    CxDialogHost {
        id: multipartDialog
        deferredGate: root.dialogsReady
        sourceComponent: MultipartPromptDialog { prompt: root.multipartPrompt }
    }
    Connections {
        target: root.multipartPrompt
        function onDialogRequested() { multipartDialog.open() }
    }
    onMultipartPromptChanged: if (multipartPrompt) multipartPrompt.presenterAttached = true

    // Phase 237 (VIEW-04): unit-conversion confirm (upstream "Object too
    // small" dialog, Plater.cpp:4237-4253 — offers scaling a meters/imperial
    // authored mesh to millimeters). The conversion type maps the hint to
    // the upstream ConversionType (1 = CONV_FROM_INCH x25.4,
    // 3 = CONV_FROM_METER x1000).
    CxDialogHost {
        id: unitConvertConfirm
        deferredGate: root.dialogsReady
        sourceComponent: ConfirmDialog {
        property int targetObjectIndex: -1
        property int targetUnitHint: 0
        property string targetObjectName: ""
        dialogTitle: qsTr("对象过小")
        destructive: false
        message: qsTr("来自文件 %1 的对象过小，可能以米或英寸为单位。\n是否缩放为毫米？").arg(targetObjectName)
        confirmText: qsTr("缩放")
        onAccepted: {
            if (Backend.editorViewModel && targetObjectIndex >= 0) {
                // meters -> CONV_FROM_METER (3); imperial -> CONV_FROM_INCH (1)
                Backend.editorViewModel.applyUnitConversion(
                            targetObjectIndex, targetUnitHint === 1 ? 3 : 1)
            }
        }
        }
    }

    // Phase 237 (VIEW-04): editor prompt relayed by BackendContext.
    // setProp, not direct writes: the CxDialogHost exposes only deferredGate,
    // so `host.prop = x` throws TypeError and the open() below never runs
    // (the prompt was dead on every import path before this fix).
    Connections {
        target: Backend
        function onUnitConversionPromptRequested(objectIndex, unitHint, objectName) {
            unitConvertConfirm.setProp("targetObjectIndex", objectIndex)
            unitConvertConfirm.setProp("targetUnitHint", unitHint)
            unitConvertConfirm.setProp("targetObjectName", objectName || "")
            unitConvertConfirm.open()
        }
    }

    // Phase 237 (VIEW-03): window-level file drop (upstream
    // PlaterDropTarget::OnDropFiles, Plater.cpp:2738-2767). Accepted model
    // extensions match the upstream load_files drop patterns
    // (Plater.cpp:17318-17319); a dropped .gcode joins them (U6) and routes
    // through the same GAP-6 preview-only entry as the Ctrl+I dialog. A
    // single .svg routes into the existing SVG emboss flow
    // (EditorViewModel::importSVG, upstream emboss_svg, Plater.cpp:2158-2177);
    // multiple files import into the current plate. Files outside the
    // whitelist surface a toast through the shared notification channel
    // (upstream drops them silently; U6 makes the outcome visible).
    DropArea {
        anchors.fill: parent
        onDropped: function(drop) {
            var modelSuffixes = ["3mf", "stl", "obj", "step", "stp", "amf", "svg", "zip", "gcode"]
            var paths = []
            var gcodePaths = []
            var ignoredCount = 0
            for (var i = 0; i < drop.urls.length; ++i) {
                var rawUrl = drop.urls[i].toString()
                // Local file URLs only (upstream OnDropFiles receives paths);
                // anything else counts as an unsupported drop.
                if (rawUrl.indexOf("file:///") !== 0) {
                    ++ignoredCount
                    continue
                }
                // The pick decodes through the single QML-side decoder
                // Backend.urlToLocalPath (keeps the root slash, resolves
                // CJK/spaces/% escapes).
                var path = Backend.urlToLocalPath(rawUrl)
                var dot = path.lastIndexOf(".")
                var suffix = dot >= 0 ? path.substring(dot + 1).toLowerCase() : ""
                if (suffix === "gcode")
                    gcodePaths.push(path)
                else if (modelSuffixes.indexOf(suffix) >= 0)
                    paths.push(path)
                else
                    ++ignoredCount
            }
            // U6: unsupported drops used to vanish silently; report them via
            // Backend.postNotification (severity 2 = NotiWarning, the same
            // channel ErrorToast renders for every other surface).
            if (ignoredCount > 0)
                Backend.postNotification(
                            qsTr("已忽略 %1 个不支持导入的拖入文件").arg(ignoredCount),
                            qsTr("拖放导入"), 2)
            // Upstream load_files partitions the drop set: G-code and models
            // cannot load together (Plater.cpp:17352-17355) and only one
            // G-code file opens at a time (Plater.cpp:17346-17350); both
            // rejections surface as "G-code loading" messages.
            if (gcodePaths.length > 0) {
                if (paths.length > 0) {
                    Backend.postNotification(qsTr("G-code 文件与模型不能同时加载"),
                                             qsTr("G-code 加载"), 2)
                    return
                }
                if (gcodePaths.length > 1) {
                    Backend.postNotification(qsTr("一次只能打开一个 G-code 文件"),
                                             qsTr("G-code 加载"), 2)
                    return
                }
                root.requestActivate()
                // Same GAP-6 routing as the Ctrl+I openModelDialog onAccepted:
                // a new preview-only project; openExternalGcode switches to
                // the Preview tab itself (BackendContext::openExternalGcode).
                root.handleGuard("gcode", gcodePaths[0])
                return
            }
            if (paths.length === 0)
                return
            // Upstream raises the window and switches to the Prepare tab
            // before importing (Plater.cpp:2745-2748).
            root.requestActivate()
            if (Backend.currentPage !== Backend.tp3DEditor)
                Backend.requestSelectTab(Backend.tp3DEditor)
            // Single .svg: upstream emboss_svg (Plater.cpp:7310-7321) --
            // embossed part of the selection, or a new object (C10).
            if (paths.length === 1 && paths[0].toLowerCase().endsWith(".svg")) {
                if (Backend.editorViewModel)
                    Backend.editorViewModel.importSvgFile(paths[0])
                return
            }
            // Zip archives open the Phase 236 FileArchiveDialog tree instead
            // of a direct import (same routing as the import dialog).
            if (paths.length === 1 && paths[0].toLowerCase().endsWith(".zip")) {
                fileArchiveDialog.invoke("openFor", paths[0])
                return
            }
            if (root.maybeGroupImport(paths))
                return
            if (Backend.editorViewModel)
                Backend.editorViewModel.addFilesToCurrentPlate(paths)
        }
    }

    // Keyboard shortcuts dialog (extracted to dialogs/KBShortcutsDialog.qml,
    // Phase 195 UI-02; 5-group layout aligned with upstream KBShortcutsDialog.cpp).
    CxDialogHost {
        id: shortcutDialog
        deferredGate: root.dialogsReady
        sourceComponent: KBShortcutsDialog {
        }
    }

    // Preferences dialog (2026-10-19): upstream hosts Preferences as a modal
    // dialog opened from the menu, not as a workflow tab. Opened via the
    // topbar preferencesRequested signal, Ctrl+P, the command palette, and
    // Backend.showPreferencesDialog() (--open-dialog preferences).
    CxDialogHost {
        id: preferencesDialog
        objectName: "preferencesDialogHost"
        deferredGate: root.dialogsReady
        sourceComponent: PreferencesDialog {
        settingsVm: Backend.settingsViewModel
        }
    }

    // U7: the "?" global entry the dialog always advertised is now real
    // (upstream KBShortcutsDialog.cpp:206 "?" Show keyboard shortcuts list).
    // Global scope like upstream -- the shortcuts table is useful from any
    // page; text editors keep "?" for typing (the IsTextFocused gate) and
    // an open dialog eats the accelerator (popupHoldsFocus, upstream modal
    // semantics); the Help menu still opens it from anywhere.
    Shortcut {
        sequence: "?"
        enabled: !root.textEditHoldFocus && !root.popupHoldsFocus
        onActivated: shortcutDialog.open()
    }

    // About dialog (Phase 236 DLG-04: replaced the inline duplicate with the
    // shared AboutDialog component so the Help menu surfaces the corrected
    // AGPL-3.0 license + open-source components list from one place; the
    // Preferences "About" category opens the same component).
    CxDialogHost {
        id: crashRecoveryDialog
        deferredGate: root.dialogsReady
        sourceComponent: CrashRecoveryDialog {
        }
    }
    CxDialogHost {
        id: aboutDialog
        deferredGate: root.dialogsReady
        sourceComponent: AboutDialog {
        }
    }

    // New project confirmation dialog. GAP-7: carries the upstream
    // "remember my choice" checkbox (Plater.cpp:11125-11140 persists
    // save_project_choise); a remembered discard makes every dirty guard
    // proceed without prompting.
    // 2026-10-26: was the one bare Dialog in the shell — it rendered the
    // Basic-style white sheet (near-white body text invisible on it) and,
    // once the buttons became CxButton, its fixed 180px height overflowed
    // under CxDialog's 44px header with the button row straddling the
    // bottom edge. Now the standard CxDialog chrome (ConfirmDialog idiom),
    // content-sized: no fixed height, the Column carries the implicit size.
    // AU-dirty: close_with_confirm dialog (upstream Plater.cpp:19211):
    // Save / Discard / Cancel + remember-my-choice (tri-state persisted).
    // Save failure aborts the pending action (project kept); a pre-existing
    // remembered "save" whose save is cancelled proceeds as discard.
    CxDialog {
        id: newProjectDialog
        dialogTitle: root.pendingGuardAction === "quit" ? qsTr("退出")
                     : root.pendingGuardAction === "open" ? qsTr("打开项目")
                                                          : qsTr("新建项目")
        width: 380
        height: 210
        padding: Theme.spacingXL

        Column {
            anchors.fill: parent
            spacing: Theme.spacingLG
            Text {
                text: qsTr("当前项目有未保存的更改。\n是否保存？")
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSize13
                wrapMode: Text.Wrap
                width: parent.width
            }
            CxCheckBox {
                id: rememberDiscardCheck
                text: qsTr("记住我的选择（不再提醒）")
            }
            Row {
                anchors.right: parent.right
                spacing: Theme.spacingMD
                CxButton {
                    cxStyle: CxButton.Style.Secondary
                    width: 80
                    text: qsTr("取消")
                    enabled: !root.guardSaveInFlight
                    onClicked: root.abortGuard()
                }
                CxButton {
                    objectName: "guardProjectDiscardButton"
                    cxStyle: CxButton.Style.Secondary
                    width: 80
                    text: qsTr("放弃")
                    enabled: !root.guardSaveInFlight
                    onClicked: {
                        if (rememberDiscardCheck.checked)
                            Backend.setDirtyProjectChoice(2)
                        newProjectDialog.close()
                        root.proceedGuardAction()
                    }
                }
                CxButton {
                    cxStyle: CxButton.Style.Primary
                    width: 80
                    text: qsTr("保存")
                    enabled: !root.guardSaveInFlight
                    onClicked: root.startGuardSave()
                }
            }
        }
    }

    // U10: the text-editing chords stand down while a text item holds active
    // focus (textEditHoldFocus, same gate as Tab/Shift+Tab below). Upstream
    // routes undo/redo/cut/copy/paste/select-all through the focused canvas
    // (GLCanvas3D wxEVT_CHAR), so a focused text control always kept them;
    // editable QML text items keep them via ShortcutOverride, while read-only
    // TextInputs (NetworkTestDialog / PresetDiffDialog logs and diffs) ignore
    // it -- the gate is the uniform protection.
    Shortcut {
        sequences: [StandardKey.Undo]
        enabled: Backend.currentPage === Backend.tp3DEditor
                 && !root.textEditHoldFocus
        onActivated: { const p = root.preparePage(); if (p) p.undoFromTopbar() }
    }
    Shortcut {
        sequences: [StandardKey.Save]
        onActivated: {
            // R-P1.I: topbarSaveProject() already gates on canSave() (visible
            // error posted). The save-as fallback must not fire for a gated
            // save -- only for the empty-path case.
            if (Backend.canSave && !Backend.topbarSaveProject())
                saveProjectAsDialog.open()
        }
    }
    // Redo chords are listed explicitly in ONE Shortcut: StandardKey.Redo
    // already expands to Ctrl+Shift+Z (and Ctrl+Y on some platforms), so the
    // former StandardKey.Redo + separate "Ctrl+Shift+Z" pair registered the
    // same chord twice and Qt dropped it as ambiguous.
    Shortcut {
        sequences: ["Ctrl+Y", "Ctrl+Shift+Z"]
        enabled: Backend.currentPage === Backend.tp3DEditor
                 && !root.textEditHoldFocus
        onActivated: { const p = root.preparePage(); if (p) p.redoFromTopbar() }
    }
    // Ctrl+Tab / Ctrl+Shift+Tab (upstream Shortcuts.cpp:177-178 TabNext /
    // TabPrevious, "Switch to the next/previous tab"): cycle the top-level
    // pages through the guarded requestSelectTab in the MainFrame tab order.
    // Skips the unmapped debug slot; pages that map to no route keep their
    // current upstream-equivalent no-op. The cycle list and the
    // enable_multi_machine gate are shared by both directions (the hidden
    // multi-device tab must not be reachable through either cycle).
    Shortcut {
        sequences: ["Ctrl+Tab"]
        onActivated: {
            var order = [Backend.tpHome, Backend.tp3DEditor, Backend.tpPreview,
                         Backend.tpDevice, Backend.tpMultiDevice, Backend.tpProject,
                         Backend.tpCalibration]
            // Multi-device follows the upstream enable_multi_machine gate
            // (hidden tab must not be reachable through the cycle either).
            var mmEnabled = AppSettings.value("enable_multi_machine", false)
            if (!(mmEnabled === true || mmEnabled === "true"))
                order = order.filter(function (p) { return p !== Backend.tpMultiDevice })
            var cur = order.indexOf(Backend.currentPage)
            var next = order[(cur + 1 + order.length) % order.length]
            Backend.requestSelectTab(next)
        }
    }
    Shortcut {
        // TabPrevious (upstream Shortcuts.cpp:178): the same cycle walked in
        // reverse. The -1 step stays in range through the +order.length term,
        // mirroring the forward wrap.
        sequences: ["Ctrl+Shift+Tab"]
        onActivated: {
            var order = [Backend.tpHome, Backend.tp3DEditor, Backend.tpPreview,
                         Backend.tpDevice, Backend.tpMultiDevice, Backend.tpProject,
                         Backend.tpCalibration]
            var mmEnabled = AppSettings.value("enable_multi_machine", false)
            if (!(mmEnabled === true || mmEnabled === "true"))
                order = order.filter(function (p) { return p !== Backend.tpMultiDevice })
            var cur = order.indexOf(Backend.currentPage)
            var prev = order[(cur - 1 + order.length) % order.length]
            Backend.requestSelectTab(prev)
        }
    }
    Shortcut {
        sequence: "Delete"
        enabled: Backend.currentPage === Backend.tp3DEditor
                 && Backend.editorViewModel
                 && Backend.editorViewModel.hasSelection
        onActivated: Backend.editorViewModel.deleteSelection()
    }
    Shortcut {
        sequence: "Ctrl+I"
        onActivated: openModelDialog.open()
    }
    Shortcut {
        sequence: "Ctrl+O"
        onActivated: root.requestOpenProject("")
    }
    // Cut/Copy/Paste/Clone are PLATER|OBJECT_LIST context upstream
    // (Shortcuts.cpp:81-86): they act only while the Prepare page owns the
    // window, never from Home/Device/Calibration/Project.
    Shortcut {
        sequence: "Ctrl+X"
        enabled: Backend.currentPage === Backend.tp3DEditor
                 && Backend.editorViewModel && Backend.editorViewModel.hasSelection
                 && !root.textEditHoldFocus
        onActivated: Backend.editorViewModel.cutSelectedObjects()
    }
    Shortcut {
        sequence: "Ctrl+C"
        enabled: Backend.currentPage === Backend.tp3DEditor
                 && Backend.editorViewModel && Backend.editorViewModel.hasSelection
                 && !root.textEditHoldFocus
        onActivated: Backend.editorViewModel.copySelectedObjects()
    }
    Shortcut {
        sequence: "Ctrl+V"
        enabled: Backend.currentPage === Backend.tp3DEditor
                 && Backend.editorViewModel && Backend.editorViewModel.hasClipboardContent
                 && !root.textEditHoldFocus
        onActivated: Backend.editorViewModel.pasteObjects()
    }
    Shortcut {
        sequence: "Ctrl+K"
        enabled: Backend.currentPage === Backend.tp3DEditor
                 && Backend.editorViewModel && Backend.editorViewModel.hasSelection
        // Upstream Ctrl+K routes through clone_selection -> CloneDialog
        // (Shortcuts.cpp:86, MainFrame.cpp:3252).
        onActivated: Backend.editorViewModel.requestCloneDialog()
    }
    // ── Phase 237 (VIEW-02): upstream global shortcut bindings ────────────
    // Each binding calls a real existing API (upstream KBShortcutsDialog.cpp
    // global list, lines 173-215).
    Shortcut {
        // New Project (upstream Ctrl+N, KBShortcutsDialog.cpp:175)
        sequence: "Ctrl+N"
        onActivated: root.requestNewProject()
    }
    Shortcut {
        // Save Project as (upstream Ctrl+Shift+S, KBShortcutsDialog.cpp:178)
        sequence: "Ctrl+Shift+S"
        onActivated: saveProjectAsDialog.open()
    }
    Shortcut {
        // Select all objects (upstream plater Ctrl+A, KBShortcutsDialog.cpp:255)
        sequence: "Ctrl+A"
        enabled: Backend.currentPage === Backend.tp3DEditor && Backend.editorViewModel
                 && !root.textEditHoldFocus
        onActivated: Backend.editorViewModel.selectAllVisibleObjects()
    }
    Shortcut {
        // Arrange all objects (upstream "A" -> evt.arrange / ESC-agnostic
        // plater accelerator, KBShortcutsDialog.cpp plater list; RG-R15-01)
        sequence: "A"
        enabled: Backend.currentPage === Backend.tp3DEditor && Backend.editorViewModel
                 && !root.textEditHoldFocus
        onActivated: Backend.editorViewModel.arrangeAllObjects()
    }
    // C7 (review 2026-11-03): no global L / C / Ctrl+Shift+E here. A matching
    // Shortcut consumes the key before the page Keys handlers, which already
    // follow upstream (KBShortcutsDialog.cpp:258/261 Prepare C = cut gizmo,
    // L = SLA support points; :306-307 Preview L = single-layer mode, C =
    // G-code window). Upstream Ctrl+Shift+E is "Publish 3MF" (:177), which
    // this port does not have; sliced-file export is Ctrl+G below.
    Shortcut {
        // Deselect all (upstream WXK_ESCAPE -> deselect_all,
        // GLCanvas3D.cpp:3234; KBShortcutsDialog.cpp:245)
        sequence: "Esc"
        enabled: Backend.currentPage === Backend.tp3DEditor && Backend.editorViewModel
        onActivated: Backend.editorViewModel.clearObjectSelection()
    }
    Shortcut {
        // Delete all (upstream Ctrl+D "Delete all", GLCanvas3D.cpp:3210
        // -3213 -> EVT_GLTOOLBAR_DELETE_ALL; KBShortcutsDialog.cpp:256).
        // Destructive: confirmed via the shared ConfirmDialog first.
        sequence: "Ctrl+D"
        enabled: Backend.currentPage === Backend.tp3DEditor
                 && Backend.editorViewModel
                 && Backend.editorViewModel.modelCount > 0
        onActivated: deleteAllConfirm.open()
    }
    Shortcut {
        // Preferences (upstream Ctrl+P, KBShortcutsDialog.cpp:197 /
        // MainFrame.cpp:2697). An open dialog eats the accelerator
        // (popupHoldsFocus, upstream modal semantics): no re-open while the
        // Preferences (or any other) dialog already holds the Overlay.
        sequence: "Ctrl+P"
        enabled: !root.popupHoldsFocus
        onActivated: preferencesDialog.open()
    }
    Shortcut {
        // Slice plate (upstream Ctrl+R "Slice plate", KBShortcutsDialog.cpp:184)
        sequence: "Ctrl+R"
        enabled: Backend.editorViewModel && Backend.editorViewModel.canRequestSlice
        onActivated: Backend.editorViewModel.requestSlice()
    }
    Shortcut {
        // Export plate sliced file as .gcode.3mf (upstream Ctrl+G "Export
        // plate sliced file", KBShortcutsDialog.cpp:182 -> Plater::
        // export_gcode_3mf, Plater.cpp:7298)
        sequence: "Ctrl+G"
        enabled: Backend.editorViewModel && Backend.editorViewModel.canExportGCode
        onActivated: {
            root.gcode3mfExportAll = false
            exportGcode3mfDialog.setProp("currentFile", defaultSlicedFileUrl())
            exportGcode3mfDialog.open()
        }
    }
    Shortcut {
        // Print plate (upstream Ctrl+Shift+G "Print plate",
        // KBShortcutsDialog.cpp:189)
        sequence: "Ctrl+Shift+G"
        enabled: Backend.currentPage === Backend.tp3DEditor
        onActivated: { const p = root.preparePage(); if (p) p.openPrintDialog() }
    }
    // ── Phase 237 (VIEW-01): camera view presets (upstream Ctrl+0..6,
    // GLCanvas3D.cpp:3192-3201 / KBShortcutsDialog.cpp:247-253). The
    // active-viewport routing lives on BBLTopbar (same helper the View menu
    // uses; upstream routes to the current canvas3D, MainFrame.cpp:3455).
    Shortcut {
        // Ctrl+0 = upstream ViewDefault (Shortcuts.cpp:141, MainFrame.cpp:961
        // -966): select_view("plate") + zoom_to_bed.
        sequence: "Ctrl+0"
        enabled: Backend.currentPage === Backend.tp3DEditor || Backend.currentPage === Backend.tpPreview
        onActivated: bblTopbar.selectViewOnActiveViewport("default")
    }
    Shortcut {
        sequence: "Ctrl+1"
        enabled: Backend.currentPage === Backend.tp3DEditor || Backend.currentPage === Backend.tpPreview
        onActivated: bblTopbar.selectViewOnActiveViewport("top")
    }
    Shortcut {
        sequence: "Ctrl+2"
        enabled: Backend.currentPage === Backend.tp3DEditor || Backend.currentPage === Backend.tpPreview
        onActivated: bblTopbar.selectViewOnActiveViewport("bottom")
    }
    Shortcut {
        sequence: "Ctrl+3"
        enabled: Backend.currentPage === Backend.tp3DEditor || Backend.currentPage === Backend.tpPreview
        onActivated: bblTopbar.selectViewOnActiveViewport("front")
    }
    Shortcut {
        sequence: "Ctrl+4"
        enabled: Backend.currentPage === Backend.tp3DEditor || Backend.currentPage === Backend.tpPreview
        onActivated: bblTopbar.selectViewOnActiveViewport("rear")
    }
    Shortcut {
        sequence: "Ctrl+5"
        enabled: Backend.currentPage === Backend.tp3DEditor || Backend.currentPage === Backend.tpPreview
        onActivated: bblTopbar.selectViewOnActiveViewport("left")
    }
    Shortcut {
        sequence: "Ctrl+6"
        enabled: Backend.currentPage === Backend.tp3DEditor || Backend.currentPage === Backend.tpPreview
        onActivated: bblTopbar.selectViewOnActiveViewport("right")
    }
    Shortcut {
        // Ctrl+7 = upstream ViewPlate (Shortcuts.cpp:148, MainFrame.cpp:973
        // -976 -> GLCanvas3D::select_plate -> select_plate_view): oblique
        // plate view aimed at the current plate, camera distance kept.
        sequence: "Ctrl+7"
        enabled: Backend.currentPage === Backend.tp3DEditor || Backend.currentPage === Backend.tpPreview
        onActivated: bblTopbar.selectViewOnActiveViewport("plate")
    }

    // True while a text-input item holds active focus (TextInput / TextEdit
    // and the controls wrapping them). The window-level shortcuts for Tab /
    // Shift+Tab and for the text-editing chords (undo/redo, cut/copy/paste,
    // select-all -- U10) must stand down so the editor keeps them, matching
    // upstream where those keys are handled by the focused canvas
    // (GLCanvas3D wxEVT_CHAR) and a focused text control always wins.
    // Editable TextInput/TextEdit also accept ShortcutOverride for the edit
    // chords themselves, but a read-only TextInput ignores the override, so
    // the explicit gate is what keeps the chord semantics uniform.
    readonly property bool textEditHoldFocus: {
        var it = activeFocusItem
        return !!it && it.cursorPosition !== undefined
    }

    // True while a Popup/Dialog owns keyboard focus: an open popup parents
    // its focused contentItem to the window Overlay, so the active-focus
    // chain reaches Overlay exactly in that state. Window-level key
    // Shortcuts must stand down then, matching upstream where a modal
    // dialog eats the frame accelerators -- otherwise e.g. Space would open
    // the command palette BENEATH the overlay and its (invisible) search
    // field would swallow every following keystroke.
    readonly property bool popupHoldsFocus: {
        var overlay = shell.Overlay.overlay
        if (!overlay)
            return false
        var it = activeFocusItem
        while (it) {
            if (it === overlay)
                return true
            it = it.parent
        }
        return false
    }

    // ── CANVAS-FOCUS hotkey model ───────────────────────────────────────────
    // Upstream plater letter keys are canvas events: GLCanvas3D receives
    // wxEVT_CHAR only while the canvas is the focused child (clicking a
    // sidebar control moves focus and the keys go dead there too). The QML
    // equivalent is the active page root holding active focus -- the pages
    // claim it via forceActiveFocus when they become visible (see
    // PreparePage/PreviewPage). Window-level Keys forwarding is NOT used:
    // an attached Keys handler on the ApplicationWindow never receives
    // unhandled events in Qt 6.10 (verified empirically), and forwarding
    // every unconsumed key would also act while a sidebar control holds
    // focus, which upstream does not do.
    //
    // Tab / Shift+Tab stay window Shortcuts: focus navigation consumes Tab
    // before item Keys can see it, so a per-item binding is unreliable.
    Shortcut {
        // Upstream Tab: switch Prepare <-> Preview (KBShortcutsDialog.cpp
        // global list).
        sequence: "Tab"
        enabled: (Backend.currentPage === Backend.tp3DEditor
                  || Backend.currentPage === Backend.tpPreview)
                 && !root.textEditHoldFocus
        onActivated: Backend.requestSelectTab(
            Backend.currentPage === Backend.tpPreview
                ? Backend.tp3DEditor : Backend.tpPreview)
    }
    Shortcut {
        // Upstream Shift+Tab: collapse/expand the sidebar.
        sequence: "Shift+Tab"
        enabled: (Backend.currentPage === Backend.tp3DEditor
                  || Backend.currentPage === Backend.tpPreview)
                 && !root.textEditHoldFocus
        onActivated: Backend.requestToggleSidebar()
    }

    // Phase 237 (VIEW-06): default .gcode.3mf suggestion derived from the
    // gcode export name (upstream derives it from the output template,
    // Plater.cpp:11508-11529).
    function defaultSlicedFileUrl() {
        if (!Backend.editorViewModel)
            return ""
        var name = Backend.editorViewModel.defaultExportGCodeFileName()
        if (name.endsWith(".gcode"))
            name = name.substring(0, name.length - 6)
        return "file:///" + name + ".gcode.3mf"
    }

    // Visual compare reference PNG 映射 — 使用 TabPosition 枚举替代整数（Pitfall 1）
    readonly property string compareReferenceSource: Backend.currentPage === Backend.tp3DEditor
        ? "qrc:/qml/assets/prepare_ref.png"
        : Backend.currentPage === Backend.tpPreview
            ? "qrc:/qml/assets/preview_ref.png"
            : Backend.currentPage === Backend.tpDevice
                ? "qrc:/qml/assets/monitor_ref.png"
                : ""

    Rectangle {
        id: shell
        anchors.fill: parent
        anchors.margins: root.frameMargin
        radius: root.frameRadius
        color: Theme.bgBase
        border.color: Theme.borderDefault
        border.width: root.visibility === Window.Maximized ? 0 : 1
        clip: true

        Image {
            anchors.fill: parent
            visible: Backend.visualCompareMode && root.compareReferenceSource !== ""
            source: root.compareReferenceSource
            fillMode: Image.Stretch
        }

        ColumnLayout {
            visible: !Backend.visualCompareMode || root.compareReferenceSource === ""
            anchors.fill: parent
            spacing: 0

            // ── BBLTopbar 完整标题栏（替代旧的 titleBar Rectangle）──────────
            // `Backend` 由 rootContext 注入（main_qml.cpp:134），BBLTopbar 内部直接读取，
            // 无需显式 property 传递（避免 required property 在构造期求值产生 undefined 误报）
            BBLTopbar {
                id: bblTopbar
                // Phase 3: preparePage 现在是 Plater 内部子组件，通过 root.preparePage() 访问
                // （Plater 延迟构造期间为 null，BBLTopbar 全部消费点已判空）
                preparePageRef: platerLoader.item ? platerLoader.item.preparePageRef : null
                // Phase 237 (VIEW-01): preview canvas for the View menu / Ctrl+0..6
                // active-viewport routing (upstream MainFrame::select_view targets
                // the current canvas3D, MainFrame.cpp:3455).
                previewPageRef: platerLoader.item ? platerLoader.item.previewPageRef : null
                Layout.fillWidth: true
                Layout.preferredHeight: root.prepareChromeHeight
                windowVisibility: root.visibility

                // v5.16 (PLATE-05): confirm only when unsaved changes exist
                // (upstream close_with_confirm semantics); a clean project
                // starts immediately.
                onNewProjectRequested: root.requestNewProject()
                onOpenProjectRequested: function(filePath) {
                    root.requestOpenProject(filePath)
                }
                onSaveAsRequested: saveProjectAsDialog.open()
                onImportModelRequested: function(nameFilter) {
                    openModelDialog.setProp("nameFilters", [nameFilter, qsTr("所有文件 (*)")])
                    openModelDialog.open()
                }
                onExportGcodeRequested: { const p = root.preparePage(); if (p) p.openExportDialog() }
                onExportAllGcodeRequested: exportAllGcodeDialog.open()
                onExportProjectRequested: saveProjectAsDialog.open()
                onExportModelRequested: exportModelDialog.open()
                onExportStlsRequested: exportStlsFolderDialog.open()
                onExportOneDrcRequested: exportOneDrcDialog.open()
                onExportDrcsRequested: exportDrcsFolderDialog.open()
                // Upstream "Export toolpaths as OBJ..." (MainFrame.cpp:3164-
                // 3167 -> Plater::export_toolpaths_to_obj, Plater.cpp:20784-
                // 20795). The menu entry is enabled only while the preview is
                // shown, so the Plater and its Preview page exist here.
                onExportToolpathsObjRequested: {
                    const page = platerLoader.item ? platerLoader.item.previewPageRef : null
                    if (page)
                        page.exportToolpathsObj()
                }
                onUndoRequested: if (Backend.currentPage === Backend.tp3DEditor) { const p = root.preparePage(); if (p) p.undoFromTopbar() }
                onRedoRequested: if (Backend.currentPage === Backend.tp3DEditor) { const p = root.preparePage(); if (p) p.redoFromTopbar() }
                // MENU-EDIT-EXPAND (upstream MainFrame.cpp:2400-2467): the
                // Edit-menu clipboard/delete/clone set routes through the same
                // ViewModel actions as the shortcuts; delete-selected keeps the
                // Phase 169 confirm, duplicate-plate clones the current plate.
                onEditCutRequested: if (Backend.editorViewModel) Backend.editorViewModel.cutSelectedObjects()
                onEditCopyRequested: if (Backend.editorViewModel) Backend.editorViewModel.copySelectedObjects()
                onEditPasteRequested: if (Backend.editorViewModel) Backend.editorViewModel.pasteObjects()
                onEditDeleteRequested: if (Backend.currentPage === Backend.tp3DEditor) { const p = root.preparePage(); if (p) p.confirmDeleteSelection() }
                // Upstream every Clone entry opens the dialog
                // (MainFrame.cpp:3252 -> Plater::clone_selection ->
                // CloneDialog); the VM signal reaches the page shell's
                // CloneDialog.
                onEditCloneRequested: if (Backend.editorViewModel) Backend.editorViewModel.requestCloneDialog()
                onEditDuplicatePlateRequested: if (Backend.editorViewModel) Backend.editorViewModel.clonePlate(Backend.editorViewModel.currentPlateIndex)
                onCalibrationRequested: Backend.requestSelectTab(Backend.tpCalibration)
                onPreferencesRequested: preferencesDialog.open()
                onAiAssistantToggleRequested: root.aiChatOpen = !root.aiChatOpen
                onAboutRequested: aboutDialog.open()
                onShortcutOverviewRequested: shortcutDialog.open()
                // Dead-control elimination: upstream Help menu entries
                // (MainFrame.cpp:2136-2173) — daily tip popup + network test.
                onDailyTipRequested: dailyTipDialog.open()
                onNetworkTestRequested: topbarNetworkTestDialog.open()
                onSliceRequested: sliceTopMenuExternal.popup()
                onSliceSinglePlateRequested: if (Backend.editorViewModel) Backend.editorViewModel.requestSlice()
                onPrintRequested: printTopMenuExternal.popup()
                // Phase 237 (VIEW-02): destructive delete-all confirm (upstream
                // message "All objects will be removed, continue?",
                // Plater.cpp:11107) routes through the shared ConfirmDialog.
                onDeleteAllRequested: deleteAllConfirm.open()
                // Phase 237 (VIEW-02): zip import reuses the Phase 236
                // FileArchiveDialog flow (openModelDialog's zip branch).
                onImportZipRequested: {
                    openModelDialog.setProp("nameFilters", [qsTr("压缩包 (*.zip)"), qsTr("所有文件 (*)")])
                    openModelDialog.open()
                }
                onImportConfigsRequested: importConfigsDialog.open()
                // Phase 237 (VIEW-06): export plate sliced file (.gcode.3mf).
                onExportSlicedFileRequested: {
                    root.gcode3mfExportAll = false
                    exportGcode3mfDialog.setProp("currentFile", defaultSlicedFileUrl())
                    exportGcode3mfDialog.open()
                }
                onExportProject3mfRequested: {
                    exportProject3mfDialog.open()
                }
                onExportAllGcode3mfRequested: {
                    root.gcode3mfExportAll = true
                    exportGcode3mfDialog.setProp("currentFile", defaultSlicedFileUrl())
                    exportGcode3mfDialog.open()
                }
                onBellClicked: notificationCenterPopup.open()
                onWindowMinimizeRequested: root.showMinimized()
                onWindowMaximizeRequested: root.visibility === Window.Maximized ? root.showNormal() : root.showMaximized()
                onWindowCloseRequested: root.requestQuit()
                onQuitRequested: root.requestQuit()
                onTitleBarDragStarted: if (root.visibility !== Window.Maximized) root.startSystemMove()
                onTitleBarDoubleClicked: root.visibility === Window.Maximized ? root.showNormal() : root.showMaximized()

                // BBLTopbar 内部点击 tab 时通过 beginLatency 写入 lastTabSwitchToken，
                // 这里同步到 root.activeTabSwitchToken 以便 Connections onCurrentPageChanged 收尾
                onLastTabSwitchTokenChanged: {
                    if (bblTopbar.lastTabSwitchToken >= 0) {
                        root.activeTabSwitchToken = bblTopbar.lastTabSwitchToken
                    }
                }
            }

            // Slice 下拉菜单（外部 owned by main.qml, BBLTopbar 触发 popup）
            CxMenu {
                id: sliceTopMenuExternal
                CxMenuItem {
                    text: qsTr("切片当前平板")
                    onTriggered: if (Backend.editorViewModel) Backend.editorViewModel.requestSlice()
                }
                CxMenuItem {
                    text: qsTr("切片全部平板")
                    onTriggered: if (Backend.editorViewModel) Backend.editorViewModel.requestSliceAll()
                }
            }

            // Print 下拉菜单
            CxMenu {
                id: printTopMenuExternal
                CxMenuItem {
                    text: qsTr("发送打印")
                    onTriggered: { const p = root.preparePage(); if (p) p.openPrintDialog() }
                }
                CxMenuItem {
                    text: qsTr("导出 G-code")
                    onTriggered: { const p = root.preparePage(); if (p) p.openExportDialog() }
                }
            }

            // Notification center popup（生命周期归 main.qml 管理 — BBLTopbar 仅 emit bellClicked）
            Popup {
                id: notificationCenterPopup
                x: root.width - 340
                y: 44
                width: 320
                height: 420
                padding: 0
                closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
                background: Rectangle { color: "transparent"; border.width: 0 }

                NotificationCenter {
                    anchors.fill: parent
                    onCloseRequested: notificationCenterPopup.close()
                }
            }

            // Warning-level error banner (severity=1)
            ErrorBanner { }

            StackLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                // Phase 3: Plater 单实例共享 —— tp3DEditor 和 tpPreview 都映射到 slot 1（Plater）。
                // viewMode 由 BackendContext::requestSelectTab 联动（tpPreview→Preview, tp3DEditor→View3D），
                // Plater 内部通过 viewMode 切 PreparePage/PreviewPage 可见性。
                // 上游契约：third_party/OrcaSlicer/src/slic3r/GUI/Plater.cpp 单一 wxPanel 实例
                // 被 Prepare/Preview tab 共享（ARCH-05）。
                currentIndex: (Backend.currentPage === Backend.tp3DEditor
                               || Backend.currentPage === Backend.tpPreview)
                              ? Backend.tp3DEditor   // 两 tab 都落到 slot 1 (Plater)
                              : Backend.currentPage

                // Page 0 (tpHome) — Home
                Loader {
                    active: Backend.currentPage === Backend.tpHome
                    sourceComponent: Component {
                        HomePage {
                            homeVm: Backend.homeViewModel
                            onNewProjectRequested: root.requestNewProject()
                            onOpenProjectRequested: function(filePath) {
                                root.requestOpenProject(filePath)
                            }
                            onCrealityLoginRequested: crealityLoginLoader.active = true
                        }
                    }
                }
                // Page 1 (tp3DEditor) + Page 2 (tpPreview) — Plater 单实例共享
                // PreparePage 和 PreviewPage 作为 Plater 内部常驻子组件，由 viewMode 切可见性（ARCH-05/06/07）。
                // STARTUP-DEFER (2026-10-19): Plater 构造占 engine->load 的
                // ~57%（对照量测 4772ms→2041ms），延迟到首帧后 100ms 或用户
                // 进入 prepare/preview 时立即加载，二取先。
                Loader {
                    id: platerLoader
                    active: root.deferredUiReady
                             || Backend.currentPage === Backend.tp3DEditor
                             || Backend.currentPage === Backend.tpPreview
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    sourceComponent: Plater {
                        editorVm: Backend.editorViewModel
                        previewVm: Backend.previewViewModel
                        configVm: Backend.configViewModel
                        viewMode: Backend.currentViewMode
                        // Phase 4: sidebar dockable 三态绑定 Backend (统一管理 + 持久化)
                        sidebarCollapsed: Backend.sidebarCollapsed
                        sidebarWidth: Backend.sidebarWidth
                        sidebarMinWidth: Backend.sidebarMinWidth
                        sidebarMaxWidth: Backend.sidebarMaxWidth
                        sidebarDockArea: Backend.sidebarDockArea
                        sidebarToggleRequested: function() { Backend.requestToggleSidebar() }
                        sidebarWidthChanged: function(w) { Backend.requestSetSidebarWidth(w) }
                        // Phase 4 (Sidebar Dockable) 会在此接 BBLTopbar 折叠按钮；当前默认展开
                        leftPanelVisible: true
                    }
                }
                // Page 2 slot 占位 —— 实际内容由 slot 1 的 Plater 承载（viewMode=Preview 时显示）
                // 此 Item 仅占位以满足 StackLayout 9-slot 结构，不可见（visible 绑定 false）。
                Item {
                    visible: false
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                }
                // Page 3 (tpDevice) — Monitor. Loader-gated like every other
                // page so the page (and its refresh Timer) only exists while
                // the Monitor tab is active (Q7: the previously always-on
                // instance polled monitorVm every second from app start).
                Loader {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    active: Backend.currentPage === Backend.tpDevice
                    sourceComponent: Component {
                        MonitorPage {
                            monitorVm: Backend.monitorViewModel
                        }
                    }
                }
                // Page 4 (tpMultiDevice) — Multi-machine
                Loader {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    active: Backend.currentPage === Backend.tpMultiDevice
                    sourceComponent: Component {
                        MultiMachinePage { multiMachineVm: Backend.multiMachineViewModel }
                    }
                }
                // Page 5 (tpProject) — Project
                Loader {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    active: Backend.currentPage === Backend.tpProject
                    sourceComponent: Component {
                        ProjectPage {
                            projectVm: Backend.projectViewModel
                            editorVm: Backend.editorViewModel
                            onNewProjectRequested: root.requestNewProject()
                            onOpenProjectDialogRequested: root.requestOpenProject("")
                        }
                    }
                }
                // Page 6 (tpCalibration) — Calibration
                Loader {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    active: Backend.currentPage === Backend.tpCalibration
                    sourceComponent: Component {
                        CalibrationPage { calibrationVm: Backend.calibrationViewModel }
                    }
                }
                // Page 7 (tpPlaceholder1) — structural placeholder.
                // AuxiliaryPage was removed in v4.6 Phase 126 (dead code: the page had zero
                // function — its actions all jumped to Prepare/Preview or logged "not yet
                // implemented", and AuxiliaryService was a file-copy service unrelated to the
                // UI). The slot stays as a structural placeholder to keep the StackLayout slot
                // count stable; the "辅助" tab in BBLTopbar is removed.
                Item {
                    visible: false
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                }
                // Page 8 (tpPreferences slot) -- Model Library page.
                // Guarded by Backend.webEngineEnabled so builds compiled with
                // OWZX_ENABLE_WEBENGINE=OFF or run with OWZX_DISABLE_WEBENGINE=1
                // render an honest fallback instead of failing QML load.
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    Loader {
                        id: modelLibraryPageLoader
                        anchors.fill: parent
                        active: Backend.currentPage === Backend.tpPreferences && Backend.webEngineEnabled
                        source: Qt.resolvedUrl("panels/ModelLibraryPanel.qml")
                        onLoaded: {
                            item.closed.connect(function () {
                                Backend.requestSelectTab(Backend.tpHome)
                            })
                            item.loginRequested.connect(function () {
                                if (Backend.webEngineEnabled)
                                    crealityLoginLoader.active = true
                            })
                        }
                    }

                    ColumnLayout {
                        anchors.centerIn: parent
                        visible: Backend.currentPage === Backend.tpPreferences && !Backend.webEngineEnabled
                        spacing: Theme.spacingMD

                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            text: qsTr("内置浏览器组件已禁用（OWZX_ENABLE_WEBENGINE=OFF）")
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeLG
                            font.bold: true
                        }
                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            text: qsTr("当前构建未启用 QtWebEngine，核心 3D 切片与 AI 助手均不受影响。")
                            color: Theme.textSecondary
                            font.pixelSize: Theme.fontSizeMD
                        }
                        CxButton {
                            Layout.alignment: Qt.AlignHCenter
                            text: qsTr("返回首页")
                            cxStyle: CxButton.Style.Secondary
                            onClicked: Backend.requestSelectTab(Backend.tpHome)
                        }
                    }
                }
            }

            // layout-1: no permanent status bar. Upstream MainFrame's sizer
            // holds only the topbar + the tab panel (MainFrame.cpp:524,1025;
            // no CreateStatusBar), and the reference screenshot shows the
            // viewport running to the window's bottom edge. The old 24px
            // StatusBar (with its latencyBrief debug text) is removed; that
            // debug data is env-gated instead (debugOverlayVisible below,
            // driven by QML_DEBUG_LOG / OWZX_DEBUG_OVERLAY in main_qml.cpp).
        }

        // Floating Info toast (severity=0), z-stacked over shell content
        ErrorToast { }

        // Debug-only latency overlay (layout-1): replaces the latency text the
        // removed StatusBar used to carry. Visible only when the process was
        // started with QML_DEBUG_LOG or OWZX_DEBUG_OVERLAY (context property
        // set in main_qml.cpp), never in normal user runs.
        // BUILDGATE restore (2026-09-24): also carries the removed StatusBar's
        // semantic page index (current page / reserved-slot count ending at
        // tpPreferences) that WAVE-4 still locks, without resurrecting the
        // permanent bar upstream MainFrame never had.
        Text {
            visible: Backend.debugOverlayVisible
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: 6
            z: 250
            text: (Backend.currentPage + 1) + " / " + (Backend.tpPreferences + 1)
                  + (Backend.latencyBrief !== "" ? "  |  " + Backend.latencyBrief : "")
            color: Theme.textTertiary
            font.pixelSize: Theme.fontSizeXS
            font.family: Theme.fontMono
        }

        // ── AI 助手聊天侧栏（OWzx-only，docs/ai-control.md）──────────────────
        // 右缘常驻窄条（仅 AI 启用时可见）+ 360px 覆盖式面板；状态与动作全部
        // 走 Backend.aiViewModel（AiViewModel），此处纯呈现。
        Rectangle {
            id: aiChatEdgeTab
            visible: Backend && Backend.aiControlActive && !root.aiChatOpen
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            width: 22
            height: 96
            radius: Theme.radiusLG
            color: aiEdgeMa.containsMouse ? Theme.accent : Theme.bgPanel
            border.width: 1
            border.color: Theme.borderSubtle

            Text {
                anchors.centerIn: parent
                text: qsTr("AI")
                color: aiEdgeMa.containsMouse ? Theme.textOnAccent : Theme.textPrimary
                font.pixelSize: Theme.fontSizeSM
                font.bold: true
            }
            MouseArea {
                id: aiEdgeMa
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: root.aiChatOpen = true
            }
        }

        // Native QtQuick AI chat sidebar (lazy-loaded on first open; zero
        // WebEngine/Chromium or Python sidecar overhead).
        Loader {
            id: aiChatPanelLoader
            active: root.aiChatOpen
            visible: root.aiChatOpen && status === Loader.Ready
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.topMargin: root.prepareChromeHeight
            width: 360
            z: 50

            source: Qt.resolvedUrl("panels/ChatSidebar.qml")
            onLoaded: {
                item.closed.connect(function () { root.aiChatOpen = false })
                item.openAiPreferencesRequested.connect(function () {
                    if (Backend && Backend.settingsViewModel)
                        Backend.settingsViewModel.setPrefCategory(9)
                    preferencesDialog.open()
                })
            }
        }
    }

    // feature/cloud-model-library (M4): 云模型下载进度对话框
    // （Backend.showCloudDownloadDialogRequested → 打开，绑定
    // Backend.modelDownloadService；关窗后导入的时序在 C++ 侧）。
    CxDialogHost {
        id: cloudDownloadDialog
        deferredGate: root.dialogsReady
        sourceComponent: CloudDownloadDialog {
            onDismissed: cloudDownloadDialog.close()
        }
    }

    // feature/cloud-model-library (M2): 创想云 OAuth 登录对话框。source-URL
    // Loader（同 aiChatPanelLoader 理由）：QtWebEngine import 失败或
    // OWZX_DISABLE_WEBENGINE=1 时只有这个 Loader 塌陷，应用其余部分照常。
    Loader {
        id: crealityLoginLoader
        active: false
        anchors.centerIn: parent
        z: 60
        source: Qt.resolvedUrl("dialogs/CrealityLoginDialog.qml")
        onLoaded: {
            item.dismissed.connect(function () { crealityLoginLoader.active = false })
            // Dialog 实例化默认是关闭态，必须显式 open()（onOpened 里启动
            // OAuth 回调监听并加载登录页）。
            item.open()
            // 登录成功后面板页刷新，拾取新 cookie 会话。
            if (modelLibraryPageLoader.active && modelLibraryPageLoader.item)
                item.dismissed.connect(function () { modelLibraryPageLoader.item.reloadPage() })
        }
    }

    // P8.1 — First-run ConfigWizard
    CxDialogHost {
        id: configWizardDialog
        objectName: "configWizardDialogHost"
        deferredGate: root.dialogsReady
        sourceComponent: ConfigWizardDialog {
        onWizardFinished: {
            // R-P1.J (upstream ConfigWizard::apply_config): completing the
            // wizard must APPLY the chosen printer/filament presets, not just
            // persist the vendor/model — otherwise the wizard's choices never
            // took effect and the app kept the previous presets.
            // G-02: upstream load_presets also chains the print (process)
            // preset; Qt6 selects the first available print preset, mirroring
            // the chain's default pick.
            var dlg = configWizardDialog.item
            if (Backend.configViewModel) {
                if (dlg.selectedPrinter && dlg.selectedPrinter.length > 0)
                    Backend.configViewModel.requestCurrentPrinterPreset(dlg.selectedPrinter)
                if (dlg.selectedFilament && dlg.selectedFilament.length > 0)
                    Backend.configViewModel.requestCurrentFilamentPreset(dlg.selectedFilament)
                var printNames = Backend.configViewModel.printPresetNames
                if (printNames && printNames.length > 0)
                    Backend.configViewModel.requestCurrentPrintPreset(printNames[0])
            }
        }
        }
    }

    // Dialog request signals
    Connections {
        target: Backend
        function onShowCloudDownloadDialogRequested() { cloudDownloadDialog.open() }
        function onShowConfigWizardRequested() { configWizardDialog.open() }
        function onShowBedShapeDialogRequested() { bedShapeDialog.open() }
        function onShowEditGCodeDialogRequested(key, value) {
            editGCodeDialog.setProp("dialogTitle", qsTr("编辑自定义 G-code (%1)").arg(key || ""))
            editGCodeDialog.setProp("optionKey", key || "")
            editGCodeDialog.setProp("initialGCode", value || "")
            editGCodeDialog.open()
        }
        function onShowAMSSettingsDialogRequested() { amsSettingsDialog.open() }
        function onShowPreferencesDialogRequested() { preferencesDialog.open() }
        function onShowFirmwareDialogRequested() { firmwareDialog.open() }
        function onShowWipeTowerDialogRequested() { wipeTowerDialog.open() }
        function onShowPrintHostDialogRequested() { printHostDialog.open() }
        function onShowPluginManagerDialogRequested() { pluginManagerDialog.open() }
        function onShowEnableLiteModeDialogRequested() { enableLiteModeDialog.open() }
        // Phase 236 (DLG-01): Export Preset Bundle dialog (File menu).
        function onShowExportPresetBundleDialogRequested() { exportPresetBundleDialog.open() }
        // Phase 236 (DLG-03): system information dialog (Help menu).
        function onShowSysInfoDialogRequested() { sysInfoDialog.open() }
        // Phase 56 — independent settings dialogs (region SETPRINT/SETMAT/SETPROC-SHELL).
        // BackendContext::forwardSettingsRequest(category) already ran
        // setActivePresetTier(category) before emitting, so the dialog opens scoped
        // to the right tier.
        function onSettingsRequested(category) {
            if (category === "printer") printerSettingsDialog.show()
            else if (category === "filament") materialSettingsDialog.show()
            else if (category === "print" || category === "process") processSettingsDialog.show()
        }
    }

    // P8.2 — Bed shape dialog
    CxDialogHost {
        id: bedShapeDialog
        deferredGate: root.dialogsReady
        sourceComponent: BedShapeDialog {
        editorVm: Backend.editorViewModel
        }
    }

    // P8.3 — G-code editor dialog
    CxDialogHost {
        id: editGCodeDialog
        deferredGate: root.dialogsReady
        readonly property string optionKey: item ? item.optionKey : ""
        sourceComponent: EditGCodeDialog {
        onGcodeAccepted: function(gcode) {
            // Phase 236 (DLG-02): write the edited text back onto the source
            // option key. ConfigViewModel::setValue routes through the owning
            // ConfigOptionModel (tier mapping + dirty tracking), identical to
            // an inline OptionRow edit. Key-less opens (template browsing
            // without a source field) skip the write-back.
            if (editGCodeDialog.optionKey !== "" && Backend.configViewModel) {
                if (!Backend.configViewModel.setValue(editGCodeDialog.optionKey, gcode))
                    console.warn("[EditGCode] no owning option for key:",
                                 editGCodeDialog.optionKey)
            }
        }
        }
    }

    // P8.4 — AMS settings dialog
    // Phase 201 (v5.6): bound to AmsMaterialsViewModel (mock data + QSettings persistence).
    CxDialogHost {
        id: amsSettingsDialog
        deferredGate: root.dialogsReady
        sourceComponent: AMSSettingsDialog {
        amsVm: Backend.amsMaterialsViewModel
        }
    }

    // P8.5 — Firmware dialog
    CxDialogHost { id: firmwareDialog; deferredGate: root.dialogsReady
        sourceComponent: FirmwareDialog { } }

    // P8.6b — Wipe tower dialog
    CxDialogHost { id: wipeTowerDialog; deferredGate: root.dialogsReady
        sourceComponent: WipeTowerDialog { } }

    // P8.6c — Print host dialog
    CxDialogHost { id: printHostDialog; deferredGate: root.dialogsReady
        sourceComponent: PrintHostDialog { } }

    // P10.1 — Plugin manager dialog (Phase 202: PluginService real Backend)
    CxDialogHost {
        id: pluginManagerDialog
        deferredGate: root.dialogsReady
        sourceComponent: PluginManagerDialog {
        pluginService: Backend.pluginService
        }
    }

    // P10.2 — Enable lite mode dialog
    CxDialogHost { id: enableLiteModeDialog; deferredGate: root.dialogsReady
        sourceComponent: EnableLiteModeDialog { } }

    // Phase 236 (DLG-01) — Export Preset Bundle (File > 导出预设包...).
    CxDialogHost {
        id: exportPresetBundleDialog
        deferredGate: root.dialogsReady
        sourceComponent: ExportPresetBundleDialog {
        configVm: Backend.configViewModel
        }
    }

    // Phase 236 (DLG-03) — system information dump (Help > 系统信息).
    CxDialogHost { id: sysInfoDialog; deferredGate: root.dialogsReady
        sourceComponent: SysInfoDialog { } }

    // 5.2 Print Host batch B (D5): the upload queue dialog (upstream
    // PrintHostQueueDialog) reachable from any page via Ctrl+J. The dialog
    // is pure presentation: rows render Backend.printHostJobs and the
    // cancel buttons call Backend.cancelPrintHostJob.
    PrintHostQueueDialog {
        id: printHostQueueDialog
        objectName: "printHostQueueDialogHost"
    }

    // D5: the global Ctrl+J accelerator (upstream Shortcuts.cpp
    // PrintHostQueue = Ctrl+J). Same gates as the other global shortcuts:
    // text edits keep the key and an open dialog eats it.
    Shortcut {
        sequence: "Ctrl+J"
        enabled: !root.textEditHoldFocus && !root.popupHoldsFocus
        onActivated: printHostQueueDialog.open()
    }

    // Dead-control elimination — Help > 每日提示 (upstream Show Tip of the
    // Day, MainFrame.cpp:2149 dailytips open). Content comes from the same
    // hints.json database the HomePage Daily Tips card reads.
    CxDialogHost {
        id: dailyTipDialog
        deferredGate: root.dialogsReady
        sourceComponent: CxDialog {
        modal: true
        dialogTitle: qsTr("每日提示")
        anchors.centerIn: parent
        width: 420
        padding: Theme.spacingLG

        contentItem: ColumnLayout {
            spacing: Theme.spacingMD

            Text {
                Layout.fillWidth: true
                text: Backend.currentHintText()
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeMD
                wrapMode: Text.WordWrap
            }

            Text {
                Layout.fillWidth: true
                visible: Backend.currentHintFollowText() !== ""
                text: Backend.currentHintFollowText()
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
                wrapMode: Text.WordWrap
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingSM

                CxButton {
                    text: qsTr("上一条")
                    compact: true
                    onClicked: Backend.prevHint()
                }
                CxButton {
                    text: qsTr("下一条")
                    compact: true
                    onClicked: Backend.nextHint()
                }
                Item { Layout.fillWidth: true }
                CxButton {
                    text: qsTr("关闭")
                    cxStyle: CxButton.Style.Primary
                    compact: true
                    onClicked: dailyTipDialog.close()
                }
            }
        }
        }
    }

    // Dead-control elimination — Help > 网络测试 (upstream Open Network Test,
    // MainFrame.cpp:2167 NetworkTestDialog). Own instance so the entry works
    // from any page (Preferences hosts the other instance).
    CxDialogHost {
        id: topbarNetworkTestDialog
        deferredGate: root.dialogsReady
        sourceComponent: NetworkTestDialog {
        parent: Overlay.overlay
        networkVm: Backend.monitorViewModel
        }
    }

    // Phase 236 (DLG-03) — out-of-bed objects prompt. Opened via
    // Backend.recenterPromptRequested after a load; "全部居中" routes through
    // EditorViewModel::recenterObjectsOutsideBed.
    CxDialogHost {
        id: recenterDialog
        deferredGate: root.dialogsReady
        sourceComponent: RecenterDialog {
        editorVm: Backend.editorViewModel
        onRecenterRequested: {
            if (Backend.editorViewModel)
                Backend.editorViewModel.recenterObjectsOutsideBed()
        }
        }
    }

    // Phase 236 (DLG-03) — zip archive import tree. openFor() lists the
    // model entries; confirm extracts + loads the checked entries.
    CxDialogHost {
        id: fileArchiveDialog
        deferredGate: root.dialogsReady
        sourceComponent: FileArchiveDialog {
        editorVm: Backend.editorViewModel
        onImportRequested: function(archivePath, selectedEntries) {
            if (Backend.editorViewModel && selectedEntries.length > 0)
                Backend.editorViewModel.importArchiveEntries(archivePath, selectedEntries)
        }
        }
    }

    // Track A: upstream "Export as one DRC" / "Export as DRCs" — the mesh
    // export already carries a drcFormat switch (Draco-compressed mesh).
    CxDialogHost {
        id: exportOneDrcDialog
        deferredGate: root.dialogsReady
        sourceComponent: FileDialog {
            objectName: "exportOneDrcFileDialog"
            title: qsTr("Export as one DRC")
            fileMode: FileDialog.SaveFile
            nameFilters: [qsTr("DRC (*.drc)")]
            defaultSuffix: "drc"
            onAccepted: {
                const vm = Backend.editorViewModel
                // Upstream "Export all objects as one DRC" (MainFrame.cpp:2902).
                if (vm && selectedFile)
                    vm.exportAllObjects(Backend.urlToLocalPath(selectedFile), false, true)
            }
        }
    }
    CxDialogHost {
        id: exportDrcsFolderDialog
        deferredGate: root.dialogsReady
        sourceComponent: FolderDialog {
            objectName: "exportDrcsFolderDialog"
            onAccepted: {
                const vm = Backend.editorViewModel
                if (!vm || !selectedFolder)
                    return
                vm.exportAllObjects(Backend.urlToLocalPath(selectedFolder), true, true)
            }
        }
    }

    // RG-R1-03/06: "分别导出 STL" — one STL per model object on every plate
    // (upstream "Export all objects as STLs", MainFrame.cpp:2898). C9: the
    // VM iterates the model; the user's selection is left untouched.
    CxDialogHost {
        id: exportStlsFolderDialog
        deferredGate: root.dialogsReady
        sourceComponent: FolderDialog {
            objectName: "exportStlsFolderDialog"
            onAccepted: {
                const vm = Backend.editorViewModel
                if (!vm || !selectedFolder)
                    return
                vm.exportAllObjects(Backend.urlToLocalPath(selectedFolder), true, false)
            }
        }
    }

    // Phase 236 (DLG-03) — OBJ mtl color → extruder mapping. Opened via
    // editorVm.objColorMappingRequested after a multi-color .obj import.
    CxDialogHost {
        id: objColorDialog
        deferredGate: root.dialogsReady
        sourceComponent: ObjColorDialog {
        editorVm: Backend.editorViewModel
        onApplyRequested: function(extruderId) {
            if (Backend.editorViewModel)
                Backend.editorViewModel.applyPendingObjColors(extruderId)
        }
        }
    }

    // Phase 236 (DLG-03): editor-triggered dialog opens (obj color prompt)
    // and the outside-bed recenter prompt.
    Connections {
        target: Backend.editorViewModel
        function onObjColorMappingRequested(objectName) {
            objColorDialog.setProp("targetObjectName", objectName || "")
            objColorDialog.open()
        }
    }
    Connections {
        target: Backend
        function onRecenterPromptRequested() { recenterDialog.open() }
    }

    // Phase 56 — three independent non-modal settings dialogs (one per
    // PresetCollection scope). Opened from the Prepare sidebar via the
    // onSettingsRequested handler above. Each is an ApplicationWindow that
    // stays focusable alongside the main window (CONTEXT.md decision).
    CxDialogHost {
        id: printerSettingsDialog
        deferredGate: root.dialogsReady
        sourceComponent: SettingsDialog {
        configVm: Backend.configViewModel
        presetTier: "printer"
        optionModel: Backend.configViewModel ? Backend.configViewModel.machineOptions : null
        }
    }
    CxDialogHost {
        id: materialSettingsDialog
        deferredGate: root.dialogsReady
        sourceComponent: SettingsDialog {
        configVm: Backend.configViewModel
        presetTier: "filament"
        optionModel: Backend.configViewModel ? Backend.configViewModel.filamentOptions : null
        }
    }
    CxDialogHost {
        id: processSettingsDialog
        deferredGate: root.dialogsReady
        sourceComponent: SettingsDialog {
        configVm: Backend.configViewModel
        presetTier: "print"
        optionModel: Backend.configViewModel ? Backend.configViewModel.printOptions : null
        }
    }

    // Phase 173 (P3): command palette (Ctrl+Shift+P). Cross-industry
    // baseline: one overlay to reach every page and appearance action. The
    // palette owns presentation; main.qml owns the command table and side
    // effects (Backend page enums, Theme, AppSettings persistence).
    CommandPalette {
        id: commandPalette
        objectName: "commandPalette"
        commands: [
            { id: "page-home",        label: qsTr("转到：首页"),       hint: "" },
            { id: "page-prepare",     label: qsTr("转到：准备"),       hint: "" },
            { id: "page-preview",     label: qsTr("转到：预览"),       hint: "" },
            { id: "page-device",      label: qsTr("转到：设备"),       hint: "" },
            { id: "page-multi",       label: qsTr("转到：多设备"),     hint: "" },
            { id: "page-project",     label: qsTr("转到：项目"),       hint: "" },
            { id: "page-calibration", label: qsTr("转到：校准"),       hint: "" },
            { id: "page-preferences", label: qsTr("打开：偏好设置"),   hint: "" },
            { id: "theme-toggle",     label: Theme.isDark ? qsTr("切换到浅色主题") : qsTr("切换到深色主题"), hint: "" },
            { id: "density-toggle",   label: Theme.compactMode ? qsTr("密度：舒适") : qsTr("密度：紧凑"), hint: "" },
            { id: "scale-100",        label: qsTr("界面缩放：100%（重启后生效）"), hint: "" },
            { id: "scale-125",        label: qsTr("界面缩放：125%（重启后生效）"), hint: "" },
            { id: "scale-150",        label: qsTr("界面缩放：150%（重启后生效）"), hint: "" }
        ]
        onCommandTriggered: (id) => {
            const pageMap = {}
            pageMap["page-home"] = Backend.tpHome
            // tpPrepare does not exist in TabPosition (BackendContext.h:
            // tp3DEditor = 1 is the Prepare canvas page); the old
            // Backend.tpPrepare read was always undefined and the command
            // dead-ended after closing the palette.
            pageMap["page-prepare"] = Backend.tp3DEditor
            pageMap["page-preview"] = Backend.tpPreview
            pageMap["page-device"] = Backend.tpDevice
            pageMap["page-multi"] = Backend.tpMultiDevice
            pageMap["page-project"] = Backend.tpProject
            pageMap["page-calibration"] = Backend.tpCalibration
            if (id === "page-preferences") {
                // Preferences is a menu-opened dialog now (upstream hosts it
                // as a modal, not a workflow tab).
                preferencesDialog.open()
                return
            }
            if (pageMap[id] !== undefined) {
                Backend.requestSelectTab(pageMap[id])
                return
            }
            if (id === "theme-toggle") {
                const nextTheme = Theme.isDark ? "light" : "dark"
                // S6: Theme.setTheme forwards into the merged single chain
                // (Backend.requestTheme persists the "themeIndex" key and
                // re-dispatches); there is no second QML-side store anymore.
                Theme.setTheme(nextTheme)
                return
            }
            if (id === "density-toggle") {
                const nextDensity = Theme.compactMode ? "comfortable" : "compact"
                Theme.setDensity(nextDensity)
                AppSettings.setValue("ui/density", nextDensity)
                return
            }
            if (id.indexOf("scale-") === 0) {
                AppSettings.setValue("ui/scaleFactor", Number(id.slice(6)) / 100)
                Backend.postNotification(qsTr("界面缩放已保存，重启应用后生效"))
                return
            }
        }
    }

    // Palette shortcuts live at window level, NOT inside CommandPalette:
    // a Shortcut parented to a hidden Popup never binds to the window and
    // is silently dead (verified behaviorally 2026-12-08: both chords did
    // nothing while nested).
    Shortcut {
        sequence: "Ctrl+Shift+P"
        autoRepeat: false
        onActivated: commandPalette.open()
    }
    // Pin SpeedDial (Shortcuts.cpp GLOBAL {WXK_SPACE}, MainFrame.cpp
    // :916): Space opens the action search from any page unless a
    // control keeps Space for itself (focus_keeps_space) or the
    // enable_speed_dial preference is off (Preferences "Open the
    // Speed Dial from the keyboard", default on, GUI_App.cpp:2850).
    // OWzx gates mirror focus_keeps_space:
    // - textEditHoldFocus: a focused text editor keeps Space (typing).
    // - activeFocusControl === null: a focused QQC2 Control (button,
    //   checkbox, combo, slider) keeps Space for press-activation;
    //   page root / canvas focus yields null and falls through, like
    //   upstream canvases/panels/Notebook.
    // - !popupHoldsFocus: an open dialog keeps the key.
    // The enable check reads AppSettings live at activation time
    // (QSettings has no change notify for bindings to track).
    Shortcut {
        sequence: "Space"
        autoRepeat: false
        enabled: !root.textEditHoldFocus
                 && root.activeFocusControl === null
                 && !root.popupHoldsFocus
        onActivated: {
            AppSettings.sync()
            const v = AppSettings.value("enable_speed_dial", true)
            // Auto-repeat re-entry is harmless: open() on a visible
            // popup is a no-op (pin consumes repeats at the registry).
            if ((v === true || v === "true") && !commandPalette.visible)
                commandPalette.open()
        }
    }

    Component.onCompleted: {
        if (stepMeshPrompt)
            stepMeshPrompt.presenterAttached = true
        // STARTUP-DEFER: let the window paint Home first; the deferred-UI
        // timer (100ms one-shot) then flips deferredUiReady to build Plater
        // off the critical path.
        deferredUiTimer.start()
        // S6: the persisted theme is applied by BackendContext's constructor
        // (initial applyTheme sync before QML loads) — Theme.qml projects
        // Backend.qmlTheme, so there is no QML-side restore step anymore.
        // Phase 173 (P3): persisted density mode.
        Theme.setDensity(AppSettings.value("ui/density", "comfortable").toString())
        // Crash recovery: BackendContext detected a pending recovery during
        // its constructor (before QML existed to hear crashRecoveryAvailable),
        // so the shell polls the state once here. Recovery wins over the
        // first-run wizard: never stack two modal prompts.
        if (Backend.hasPendingRecovery())
            crashRecoveryDialog.open()
        else if (!Backend.startupSkipFirstRun && !Backend.configWizardCompleted) {
            configWizardDialog.open()
        }
    }

    // Resize borders (8 个边界 MouseArea，对齐 frameless window 体验)
    Rectangle {
        anchors.fill: parent
        color: "transparent"
        border.width: 0
        z: 999
        visible: root.visibility !== Window.Maximized && !Backend.visualCompareMode

        MouseArea {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: root.resizeMargin
            hoverEnabled: true
            cursorShape: Qt.SizeHorCursor
            onPressed: (mouse) => {
                if (mouse.button === Qt.LeftButton)
                    root.startSystemResize(Qt.LeftEdge)
            }
        }

        MouseArea {
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: root.resizeMargin
            hoverEnabled: true
            cursorShape: Qt.SizeHorCursor
            onPressed: (mouse) => {
                if (mouse.button === Qt.LeftButton)
                    root.startSystemResize(Qt.RightEdge)
            }
        }

        MouseArea {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: root.resizeMargin
            hoverEnabled: true
            cursorShape: Qt.SizeVerCursor
            onPressed: (mouse) => {
                if (mouse.button === Qt.LeftButton)
                    root.startSystemResize(Qt.TopEdge)
            }
        }

        MouseArea {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: root.resizeMargin
            hoverEnabled: true
            cursorShape: Qt.SizeVerCursor
            onPressed: (mouse) => {
                if (mouse.button === Qt.LeftButton)
                    root.startSystemResize(Qt.BottomEdge)
            }
        }

        MouseArea {
            anchors.left: parent.left
            anchors.top: parent.top
            width: root.resizeMargin + 4
            height: root.resizeMargin + 4
            hoverEnabled: true
            cursorShape: Qt.SizeFDiagCursor
            onPressed: (mouse) => {
                if (mouse.button === Qt.LeftButton)
                    root.startSystemResize(Qt.TopEdge | Qt.LeftEdge)
            }
        }

        MouseArea {
            anchors.right: parent.right
            anchors.top: parent.top
            width: root.resizeMargin + 4
            height: root.resizeMargin + 4
            hoverEnabled: true
            cursorShape: Qt.SizeBDiagCursor
            onPressed: (mouse) => {
                if (mouse.button === Qt.LeftButton)
                    root.startSystemResize(Qt.TopEdge | Qt.RightEdge)
            }
        }

        MouseArea {
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            width: root.resizeMargin + 4
            height: root.resizeMargin + 4
            hoverEnabled: true
            cursorShape: Qt.SizeBDiagCursor
            onPressed: (mouse) => {
                if (mouse.button === Qt.LeftButton)
                    root.startSystemResize(Qt.BottomEdge | Qt.LeftEdge)
            }
        }

        MouseArea {
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            width: root.resizeMargin + 4
            height: root.resizeMargin + 4
            hoverEnabled: true
            cursorShape: Qt.SizeFDiagCursor
            onPressed: (mouse) => {
                if (mouse.button === Qt.LeftButton)
                    root.startSystemResize(Qt.BottomEdge | Qt.RightEdge)
            }
        }
    }
}
