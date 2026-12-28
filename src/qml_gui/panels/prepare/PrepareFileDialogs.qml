import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import OWzx

Item {
    id: root
    objectName: "prepareFileDialogs"
    required property var editorVm

    function openDialog(dlg) {
        Backend.applyIsolatedDialogFolder(dlg)
        dlg.open()
    }
    function openFile() { root.openDialog(openFileDlg) }
    function openExportGCode() {
        if (!root.editorVm || exportGCodeDlg.visible)
            return
        exportGCodeDlg.exportIdentity = root.editorVm.gcodeExportIdentity()
        exportGCodeDlg.selectedFile = root.editorVm.defaultExportGCodeUrl()
        root.openDialog(exportGCodeDlg)
    }
    function openExportPlateGCode(plateIndex) {
        if (!root.editorVm || plateIndex < 0 || exportPlateGCodeDlg.visible)
            return
        exportPlateGCodeDlg.targetPlateIndex = plateIndex
        exportPlateGCodeDlg.exportIdentity = root.editorVm.gcodeExportIdentity(plateIndex)
        exportPlateGCodeDlg.selectedFile = root.editorVm.defaultExportGCodeUrl(plateIndex)
        root.openDialog(exportPlateGCodeDlg)
    }
    function validateExport(identity, plateIndex) {
        if (!root.editorVm)
            return false
        const error = root.editorVm.gcodeExportValidationError(identity, plateIndex)
        if (error.length > 0)
            Backend.postPlaterWarning(error)
        return error.length === 0
    }
    function openReplaceWithStl() { root.openDialog(replaceWithStlDlg) }
    function openAddModels() { root.openDialog(addModelsToContextPlateDlg) }
    function openAddSvg() { root.openDialog(addSvgObjectDlg) }
    function openReplaceAll() { root.openDialog(replaceAllOnPlateDlg) }
    function openContextExport(separateFiles, drcFormat) {
        contextExportDialog.separateFiles = separateFiles
        contextExportDialog.drcFormat = drcFormat
        root.openDialog(contextExportDialog)
    }
    function openArrangePopup() { arrangeSettingsPopup.open() }

    CxPopup {
        id: arrangeSettingsPopup
        objectName: "arrangeSettingsPopup"
        parent: Overlay.overlay
        anchors.centerIn: Overlay.overlay
        width: 320
        padding: Theme.spacingXL
        modal: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

        ColumnLayout {
            anchors.fill: parent
            spacing: Theme.spacingXL

            // 标题行
            RowLayout {
                Layout.fillWidth: true
                Text {
                    text: qsTr("排列设置")
                    font.pixelSize: Theme.fontSizeLG
                    font.bold: true
                    color: Theme.textPrimary
                    Layout.fillWidth: true
                }
                CxIconButton {
                    buttonSize: 26
                    iconSize: 14
                    iconSource: "qrc:/qml/assets/icons/x.svg"
                    onClicked: arrangeSettingsPopup.close()
                }
            }

            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.borderSubtle }

            // 对象间距
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                Text {
                    text: qsTr("对象间距")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeMD
                    Layout.preferredWidth: 90
                }
                CxTextField {
                    id: arrangeDistField
                    Layout.fillWidth: true
                    text: root.editorVm ? (root.editorVm.arrangeDistance > 0 ? root.editorVm.arrangeDistance.toFixed(1) : "0") : "0"
                    horizontalAlignment: Text.AlignHCenter
                    font.pixelSize: Theme.fontSizeMD
                    selectByMouse: true
                    validator: DoubleValidator { bottom: 0; top: 100 }
                    onAccepted: {
                        if (root.editorVm) root.editorVm.arrangeDistance = parseFloat(text) || 0
                    }
                    onEditingFinished: {
                        if (root.editorVm) root.editorVm.arrangeDistance = parseFloat(text) || 0
                    }
                }
                Text {
                    text: qsTr("mm (0=自动)")
                    color: Theme.textDisabled
                    font.pixelSize: Theme.fontSizeSM
                }
            }

            // 自动旋转
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                Text {
                    text: qsTr("自动旋转")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeMD
                    Layout.fillWidth: true
                }
                CxSwitch {
                    checked: root.editorVm ? root.editorVm.arrangeRotation : false
                    onToggled: { if (root.editorVm) root.editorVm.arrangeRotation = checked }
                }
            }

            // 对齐 Y 轴
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                Text {
                    text: qsTr("对齐 Y 轴")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeMD
                    Layout.fillWidth: true
                }
                CxSwitch {
                    checked: root.editorVm ? root.editorVm.arrangeAlignY : false
                    enabled: root.editorVm ? !root.editorVm.arrangeRotation : true
                    onToggled: { if (root.editorVm) root.editorVm.arrangeAlignY = checked }
                }
            }

            // 允许多耗材同板
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                Text {
                    text: qsTr("允许多耗材")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeMD
                    Layout.fillWidth: true
                }
                CxSwitch {
                    checked: root.editorVm ? root.editorVm.arrangeMultiMaterial : true
                    onToggled: { if (root.editorVm) root.editorVm.arrangeMultiMaterial = checked }
                }
            }

            // 避免校准区域
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                Text {
                    text: qsTr("避免校准区域")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeMD
                    Layout.fillWidth: true
                }
                CxSwitch {
                    checked: root.editorVm ? root.editorVm.arrangeAvoidCalibration : true
                    onToggled: { if (root.editorVm) root.editorVm.arrangeAvoidCalibration = checked }
                }
            }

            Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.borderSubtle }

            // 按钮行
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                Item { Layout.fillWidth: true }
                CxButton {
                    text: qsTr("重置默认")
                    onClicked: { if (root.editorVm) { root.editorVm.resetArrangeSettings(); arrangeDistField.text = "0"; } }
                }
                CxButton {
                    text: qsTr("排列")
                    cxStyle: CxButton.Style.Primary
                    onClicked: {
                        if (root.editorVm) root.editorVm.arrangeDistance = parseFloat(arrangeDistField.text) || 0
                        if (root.editorVm) root.editorVm.arrangeAllObjects()
                        arrangeSettingsPopup.close()
                    }
                }
            }
        }
    }

    FileDialog {
        id: openFileDlg
        objectName: "prepareOpenFileDialog"
        title: qsTr("打开模型文件")
        nameFilters: [
            qsTr("模型 (*.stl *.3mf *.obj *.glb *.amf *.step *.stp)"),
            qsTr("3MF 文件 (*.3mf)"),
            qsTr("STL 文件 (*.stl)"),
            qsTr("OBJ 文件 (*.obj)"),
            qsTr("STEP 文件 (*.step *.stp)"),
            qsTr("AMF 文件 (*.amf)"),
            qsTr("所有文件 (*)")
        ]
        onAccepted: {
            if (root.editorVm)
                root.editorVm.loadFile(selectedFile.toString())
        }
    }

    FileDialog {
        id: exportGCodeDlg
        objectName: "exportGCodeDlg"
        property string exportIdentity: ""
        title: qsTr("导出 G-code")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("G-code 文件 (*.gcode)")]
        defaultSuffix: "gcode"
        onAccepted: {
            if (root.validateExport(exportIdentity, -1)) {
                root.editorVm.rememberGCodeDialogSelection(selectedFile)
                root.editorVm.requestExportGCode(selectedFile.toString())
            }
        }
    }

    FileDialog {
        id: exportPlateGCodeDlg
        objectName: "exportPlateGCodeDlg"
        property string exportIdentity: ""
        property int targetPlateIndex: -1
        title: qsTr("导出当前盘 G-code")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("G-code 文件 (*.gcode)")]
        defaultSuffix: "gcode"
        onAccepted: {
            if (targetPlateIndex >= 0 && root.validateExport(exportIdentity, targetPlateIndex)) {
                root.editorVm.rememberGCodeDialogSelection(selectedFile)
                root.editorVm.exportPlateGCodeToPath(targetPlateIndex, selectedFile.toString())
            }
        }
    }

    // Replace selected object with STL (对齐上游 append_menu_item_replace_with_stl)
    FileDialog {
        id: replaceWithStlDlg
        title: qsTr("替换为 STL")
        nameFilters: [
            qsTr("STL 文件 (*.stl)"),
            qsTr("OBJ 文件 (*.obj)"),
            qsTr("所有文件 (*)")
        ]
        onAccepted: {
            if (root.editorVm)
                root.editorVm.replaceWithStl(selectedFile.toString())
        }
    }

    FileDialog {
        id: addModelsToContextPlateDlg
        title: qsTr("Add models to this plate")
        fileMode: FileDialog.OpenFiles
        nameFilters: [
            qsTr("3D model files (*.3mf *.stl *.obj *.glb *.step *.stp *.amf *.drc)"),
            qsTr("All files (*)")
        ]
        onAccepted: {
            if (root.editorVm) {
                let paths = []
                for (let i = 0; i < selectedFiles.length; ++i)
                    paths.push(selectedFiles[i].toString())
                root.editorVm.addFilesToContextPlate(paths)
            }
        }
    }

    // GLGizmoSVG::create_volume -> choose_svg_file: the SVG becomes a new
    // object on the context plate.
    FileDialog {
        id: addSvgObjectDlg
        title: qsTr("选择 SVG 文件")
        fileMode: FileDialog.OpenFile
        nameFilters: [qsTr("SVG 文件 (*.svg)")]
        onAccepted: {
            if (root.editorVm)
                root.editorVm.addSvgObjectToContextPlate(selectedFile.toString())
        }
    }

    FileDialog {
        id: replaceAllOnPlateDlg
        title: qsTr("Replace all models on this plate")
        fileMode: FileDialog.OpenFiles
        nameFilters: [
            qsTr("3D model files (*.3mf *.stl *.obj *.glb *.step *.stp *.amf *.drc)"),
            qsTr("All files (*)")
        ]
        onAccepted: {
            if (root.editorVm) {
                let paths = []
                for (let i = 0; i < selectedFiles.length; ++i)
                    paths.push(selectedFiles[i].toString())
                root.editorVm.replaceAllOnContextPlate(paths)
            }
        }
    }

    FileDialog {
        id: contextExportDialog
        property bool separateFiles: false
        property bool drcFormat: false
        title: qsTr("Export selected model")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("STL files (*.stl)"), qsTr("DRC files (*.drc)")]
        onAccepted: {
            if (root.editorVm)
                root.editorVm.exportSelectedObjects(selectedFile.toString(), separateFiles, drcFormat)
        }
    }

    // ── 5.2 Print Host batch B (D2): the preset-driven send flow ─────────
    // The Print-Host send dialog wins when the current edited printer
    // preset carries a host URL AND that host has a real client
    // (implemented); the device channel (printDlg) stays the default
    // otherwise, so no existing device workflow regresses. The device
    // dialog rides along as the dual-channel fallback inside SendToHostDialog.
    function openSendToHostOrPrint(variantDialog) {
        const configVm = typeof Backend !== "undefined" && Backend
            ? Backend.configViewModel : null
        const cfg = configVm ? configVm.currentPrinterHostConfig() : null
        const caps = cfg && cfg.print_host && cfg.print_host.trim().length > 0
            ? Backend.printHostCapabilities(cfg.host_type) : null
        if (caps && caps.implemented) {
            sendToHostDlg.deviceDialog = variantDialog
            sendToHostDlg.open()
            return
        }
        if (variantDialog)
            variantDialog.open()
    }

    SendToHostDialog {
        id: sendToHostDlg
        editorVm: root.editorVm
    }
}
