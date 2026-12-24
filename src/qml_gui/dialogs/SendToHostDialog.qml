import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// 5.2 Print Host batch B -- SendToHostDialog (upstream truth:
// PrintHostSendDialog.cpp + Plater::send_gcode_legacy). Pure presentation:
// the fields render the current printer preset's host config, the Upload /
// Upload and Print buttons collect the job spec and hand it to
// Backend.printHostEnqueue; zero HTTP / business logic lives here.
//   - Group dropdown: Repetier model groups via
//     Backend.fetchPrintHostGroups (PrintHostSendDialog.cpp group combo).
//   - Filename: recent prefix (AppConfig "recent/upload_path") + a default
//     gcode name, stem preselected (PrintHostSendDialog filename field).
//   - "Switch to Device tab after upload." checkbox (persisted
//     open_device_tab_post_upload).
//   - The optional device-channel button keeps the D2 dual-channel escape
//     hatch without blocking the direct host upload.
CxDialog {
    id: root
    objectName: "sendToHostDialogHarness"

    closePolicy: Popup.CloseOnEscape
    dialogTitle: qsTr("发送到打印机")  // upstream "Send to printer"

    width: 480
    implicitHeight: Math.max(300, bodyColumn.implicitHeight + 2 * Theme.spacingMD
                    + Theme.dialogHeaderHeight + Theme.dialogFooterHeight)

    readonly property var configVm: typeof Backend !== "undefined" && Backend
        ? Backend.configViewModel : null
    // The editor view model provides the default file name (project stem).
    property var editorVm: null
    // Opened by the D2 dispatch (PreparePage.openPrintDialog) with the
    // device-channel dialog as the fallback.
    property var deviceDialog: null

    // Set on every open (onOpenedHydrate): currentPrinterHostConfig() is a
    // plain invokable with no notify, so a creation-time binding would cache
    // whatever preset was selected when the shell loaded.
    property var hostConfig: null
    readonly property var hostCaps: (typeof Backend !== "undefined" && Backend && hostConfig)
        ? Backend.printHostCapabilities(hostConfig.host_type) : null
    readonly property bool isRepetier: hostConfig ? hostConfig.host_type === "repetier" : false
    // "Upload and print" exists only when the host's post-upload action set
    // carries StartPrint (bit 0 of the upstream bitmask).
    readonly property bool canStartPrint: hostCaps ? (hostCaps.postActions & 1) !== 0 : false

    // Async group load state (Repetier only).
    property var groupModel: [qsTr("Default")]
    property string saveError: ""

    function defaultFileName() {
        if (editorVm && typeof editorVm.defaultExportGCodeFileName === "function") {
            const name = editorVm.defaultExportGCodeFileName()
            if (name.length > 0)
                return name
        }
        return "plate.gcode"
    }

    function onOpenedHydrate() {
        saveError = ""
        groupModel = [qsTr("Default")]
        hostConfig = configVm ? configVm.currentPrinterHostConfig() : null
        const prefix = typeof Backend !== "undefined" && Backend
            ? Backend.recentUploadPathPrefix() : ""
        const name = defaultFileName()
        sendPathField.text = prefix.length > 0 ? prefix + name : name
        // Stem preselected (upstream PrintHostSendDialog selects the stem).
        const dot = sendPathField.text.indexOf(".", prefix.length)
        sendPathField.select(prefix.length, dot > prefix.length ? dot : sendPathField.text.length)
        deviceTabCheck.checked = typeof Backend !== "undefined" && Backend
            ? Backend.openDeviceTabPostUpload() : true
        groupRow.visible = isRepetier
        if (isRepetier && typeof Backend !== "undefined" && Backend)
            Backend.fetchPrintHostGroups(hostConfig.host_type,
                                         hostConfig.print_host,
                                         hostConfig.printhost_apikey,
                                         hostConfig.printhost_port,
                                         hostConfig.printhost_cafile)
    }
    onOpened: onOpenedHydrate()

    function collectAndSend(postAction) {
        const path = sendPathField.text.trim()
        if (path.length === 0) {
            saveError = qsTr("文件名不允许为空。")
            return
        }
        if (typeof Backend === "undefined" || !Backend || !hostConfig)
            return
        // Recent prefix memory (PrintHostSendDialog.cpp recent/upload_path)
        // + the device-tab persistence, then the enqueue.
        const name = path.substring(path.lastIndexOf("/") + 1)
        const prefix = path.substring(0, path.lastIndexOf("/") + 1)
        Backend.setRecentUploadPathPrefix(prefix)
        Backend.setOpenDeviceTabPostUpload(deviceTabCheck.checked)
        const uploadPath = prefix + name
        // sourcePath stays empty: Backend.printHostEnqueue resolves the
        // local sliced file in C++ (temp export of the sliced plate or the
        // last slice output) -- zero source-resolution logic in QML.
        const jobId = Backend.printHostEnqueue({
            "hostType": hostConfig.host_type,
            "hostUrl": hostConfig.print_host,
            "apiKey": hostConfig.printhost_apikey,
            "user": hostConfig.printhost_user,
            "password": hostConfig.printhost_password,
            "caFile": hostConfig.printhost_cafile,
            "port": hostConfig.printhost_port,
            "sourcePath": "",
            "uploadPath": uploadPath,
            "group": groupRow.visible ? groupCombo.currentText : "",
            "postAction": postAction,
            "plateIndex": 0,
            "use3mf": false,
            "removeSource": false,
            "switchToDeviceTab": deviceTabCheck.checked
        })
        if (jobId < 0) {
            // The refusal arrived through onPrintHostJobFailed(-1) below
            // (a direct connection, so saveError is already set); the
            // fallback keeps the message honest if it ever raced.
            if (root.saveError.length === 0)
                root.saveError = qsTr("上传失败，请先切片后再试。")
            return // keep the dialog open: the user can slice and retry
        }
        root.close()
    }

    Connections {
        target: typeof Backend !== "undefined" ? Backend : null
        function onPrintHostJobFailed(id, message) {
            // The pre-enqueue refusals carry id -1 (unknown host type, no
            // sliced file): surface the reason on the dialog.
            if (id === -1)
                root.saveError = message
        }
        function onPrintHostGroupsFetched(groups, error) {
            if (error !== "") {
                root.saveError = error
                return
            }
            // The leading "Default" always exists (upstream Choice seed);
            // keep the server list behind it.
            const merged = [qsTr("Default")]
            for (let i = 0; i < groups.length; ++i)
                if (merged.indexOf(groups[i]) < 0)
                    merged.push(groups[i])
            root.groupModel = merged
        }
    }

    Connections {
        target: typeof Backend !== "undefined" && Backend ? Backend.editorViewModel : null
        function onSliceReadinessChanged() {
            if (root.visible && Backend.editorViewModel.canExportGCode && root.saveError.length > 0)
                root.saveError = ""
        }
    }

    contentItem: ScrollView {
        clip: true
        contentWidth: availableWidth

        ColumnLayout {
            id: bodyColumn
            width: parent.width
            spacing: Theme.spacingMD

            Text {
                text: qsTr("打印主机")  // the preset-driven target
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeMD
                font.bold: true
            }
            Text {
                text: root.hostCaps && root.hostConfig
                      ? root.hostCaps.label + "  ·  " + root.hostConfig.print_host
                      : ""
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeSM
                font.family: Theme.fontMono
                Layout.fillWidth: true
                elide: Text.ElideMiddle
            }

            // Upload path / file name (PrintHostSendDialog filename field).
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                OptionLabel {
                    text: qsTr("文件名")
                }
                CxTextField {
                    id: sendPathField
                    objectName: "sendToHostPathField"
                    Layout.fillWidth: true
                    implicitHeight: 24
                    font.pixelSize: Theme.fontSizeSM
                    selectByMouse: true
                }
            }

            // Repetier model groups (PrintHostSendDialog group combo).
            RowLayout {
                id: groupRow
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                visible: false
                OptionLabel {
                    text: qsTr("分组")
                }
                CxComboBox {
                    id: groupCombo
                    objectName: "sendToHostGroupCombo"
                    Layout.fillWidth: true
                    implicitHeight: 24
                    font.pixelSize: Theme.fontSizeSM
                    model: root.groupModel
                }
            }

            // "Switch to Device tab after upload." persistence.
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                CxCheckBox {
                    id: deviceTabCheck
                    objectName: "sendToHostDeviceTabCheck"
                    text: qsTr("上传后切换到设备页")
                }
                Item { Layout.fillWidth: true }
            }

            Text {
                visible: root.saveError.length > 0
                text: root.saveError
                color: Theme.statusError
                font.pixelSize: Theme.fontSizeSM
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }

            RowLayout {
                id: unslicedQuickRow
                readonly property var editorVm: typeof Backend !== "undefined" && Backend ? Backend.editorViewModel : null
                readonly property bool needsSlice: !!editorVm && !editorVm.canExportGCode && editorVm.modelCount > 0
                readonly property bool slicingNow: !!editorVm && editorVm.isSlicing()
                visible: needsSlice
                Layout.fillWidth: true
                spacing: Theme.spacingSM

                Text {
                    Layout.fillWidth: true
                    text: unslicedQuickRow.slicingNow
                          ? qsTr("正在切片，完成后即可直接上传…")
                          : qsTr("当前盘尚未切片，可直接在此触发切片。")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeXS
                    wrapMode: Text.WordWrap
                }

                CxButton {
                    objectName: "sendToHostSliceNowButton"
                    visible: !unslicedQuickRow.slicingNow
                    enabled: !!unslicedQuickRow.editorVm && unslicedQuickRow.editorVm.canRequestSlice
                    text: qsTr("立即切片")
                    compact: true
                    cxStyle: CxButton.Style.Secondary
                    onClicked: {
                        if (unslicedQuickRow.editorVm)
                            unslicedQuickRow.editorVm.requestSlice()
                    }
                }
            }
        }
    }

    footer: Rectangle {
        width: parent.width
        height: Theme.dialogFooterHeight
        color: Theme.bgSurface
        radius: Theme.radiusLG
        Rectangle {
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: 12
            color: parent.color
        }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Theme.spacingLG
            anchors.rightMargin: Theme.spacingLG
            spacing: Theme.spacingMD
            // D2 dual-channel escape hatch: the local device list stays one
            // click away when both channels are configured.
            CxButton {
                objectName: "sendToHostDeviceChannelButton"
                visible: root.deviceDialog !== null
                text: qsTr("改用本地设备发送...")
                compact: true
                cxStyle: CxButton.Style.Secondary
                onClicked: {
                    root.close()
                    if (root.deviceDialog)
                        root.deviceDialog.open()
                }
            }
            Item { Layout.fillWidth: true }
            CxButton {
                text: qsTr("取消")
                compact: true
                cxStyle: CxButton.Style.Secondary
                onClicked: root.close()
            }
            CxButton {
                objectName: "sendToHostUploadButton"
                text: qsTr("上传")
                // UI-review fix (2026-12-19): both 上传 and 上传并打印 were
                // solid Primary — two competing final actions. Plain upload
                // becomes Secondary; the print-capable host keeps exactly
                // one Primary. Fixed 100px widths dropped (long locales).
                cxStyle: CxButton.Style.Secondary
                implicitHeight: 32
                onClicked: root.collectAndSend(0) // PostActionNone
            }
            // "Upload and print" exists only when the host carries
            // StartPrint (PrintHostSendDialog post-action buttons).
            CxButton {
                objectName: "sendToHostUploadPrintButton"
                visible: root.canStartPrint
                text: qsTr("上传并打印")
                cxStyle: CxButton.Style.Primary
                implicitHeight: 32
                onClicked: root.collectAndSend(1) // PostActionStartPrint
            }
        }
    }

    component OptionLabel: Text {
        Layout.preferredWidth: 80
        color: Theme.textTertiary
        font.pixelSize: Theme.fontSizeSM
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}
