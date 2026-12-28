import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

/// MonitorPage — device monitoring dashboard
///
/// Upstream alignment: third_party/OrcaSlicer/src/slic3r/GUI/Monitor.cpp
///   - Left sidebar: device list with printer name, type, online indicator, signal
///   - Right content: status panel, media files, update, HMS tabs
///   - 1-second refresh timer (REFRESH_INTERVAL = 1000)
///
/// Current scope (P5.1): device list, card UI, selection, search/filter,
/// basic status display for the selected device.
Item {
    id: root
    required property var monitorVm

    // monitor-2 (ref): page-top grid/list view toggle; grid is the default
    // selected mode per monitor_ref.png (first toggle carries the light bg).
    property bool deviceGridView: true
    // monitor-7 (ref): local sort over the filtered device list
    // (column 0 = name, column 1 = online/status).
    property int deviceSortColumn: 0
    property bool deviceSortAscending: true
    // monitor-5 (ref): single placeholder group holding all devices
    // ("New Group1" per the ref); a real group model arrives later.
    property bool groupExpanded: true

    // ── feature/monitor-embedded-webui (AJ): WebUI 控制台 ────────────────
    // Embedded printer WebUI (Fluidd / Mainsail / Moonraker / OctoPrint /
    // Creality …) for the selected LAN device. The URL is derived from
    // selectedDeviceIp and strictly scheme-gated to http(s):// (everything
    // else — file:, javascript:, … — is rejected by sanitizeWebUiUrl). The
    // QtWebEngine view itself lives in panels/MonitorWebUiPanel.qml and is
    // reached only through a source-URL Loader (the ModelLibraryPanel
    // pattern): this file never imports QtWebEngine, so a build without the
    // module (OWZX_ENABLE_WEBENGINE=OFF), a run with OWZX_DISABLE_WEBENGINE=1,
    // or an absent/invalid URL merely collapses that one Loader into the
    // honest fallback card — offscreen CTest never loads Chromium.

    // Strict URL gate: returns the URL only when it is (or cleanly becomes)
    // a http(s):// address with a host; "" for everything else. Bare
    // host[:port][/path] (the hand-typed case: 192.168.1.50,
    // 192.168.1.50:4408) is completed to http://; any other explicit scheme
    // is rejected outright.
    function sanitizeWebUiUrl(raw) {
        var s = String(raw || "").trim()
        if (s === "")
            return ""
        var candidate = s
        if (!/^https?:\/\//i.test(candidate)) {
            // Any other explicit scheme (file:, javascript:, data:, ftp:)
            // never passes; only a bare authority is completed to http.
            if (/^[a-zA-Z][a-zA-Z0-9+.\-]*:/.test(candidate))
                return ""
            candidate = "http://" + candidate
        }
        var m = /^https?:\/\/([^\/?#]+)(?:[\/?#].*)?$/i.exec(candidate)
        if (!m)
            return ""
        // authority = host[:port]: no userinfo (@), no whitespace.
        var authority = m[1]
        if (authority === "" || /[\s@\\]/.test(authority)
                || authority.charAt(0) === ":")
            return ""
        // Port / IPv6 validation: a plain host[:port] needs a numeric port;
        // a bracketed IPv6 host ([::1], [::1]:7125) carries its own shape.
        if (authority.charAt(0) === "[") {
            if (!/^\[[^\[\]]*\](?::\d{1,5})?$/.test(authority))
                return ""
        } else {
            let colon = authority.lastIndexOf(":")
            if (colon !== -1
                    && !/^\d{1,5}$/.test(authority.substring(colon + 1)))
                return ""
        }
        return candidate
    }

    // Default console URL from the selected device ("" without an IP).
    readonly property string deviceWebUiUrl:
        root.monitorVm ? root.sanitizeWebUiUrl(root.monitorVm.selectedDeviceIp)
                       : ""

    // Address-bar draft; "" = follow the device default. Mid-typing the
    // draft may be an invalid URL — the console area reacts to the
    // validated webUiUrl below, while the field keeps showing the raw draft.
    property string webUiAddressDraft: ""

    // Effective console URL ("" = nothing valid → fallback card).
    readonly property string webUiUrl: {
        var draft = root.webUiAddressDraft.trim()
        return draft === "" ? root.deviceWebUiUrl
                            : root.sanitizeWebUiUrl(draft)
    }
    readonly property bool webUiUrlValid: root.webUiUrl !== ""

    readonly property string sdTabState: {
        if (Backend.deviceBackendKind === "moonraker")
            return root.monitorVm && root.monitorVm.selectedDeviceOnline ? "lanFiles" : "lanOffline"
        return root.monitorVm && root.monitorVm.selectedDeviceFilesystemSupported ? "lanFiles" : "unsupported"
    }

    Connections {
        target: root.monitorVm
        // Device switch resets the console to the new device's default URL.
        function onSelectedDeviceChanged() { root.webUiAddressDraft = "" }
    }

    // Sort lightweight display rows once per update. Keep delegate instances
    // stable on telemetry ticks and preserve each command's filtered index.
    readonly property var sortedDevices: {
        var vm = root.monitorVm
        var n = vm ? vm.filteredDeviceCount : 0
        var arr = new Array(n)
        for (let i = 0; i < n; i++)
            arr[i] = { row: i, data: vm.deviceAt(i) }
        var col = root.deviceSortColumn
        var asc = root.deviceSortAscending
        arr.sort(function(a, b) {
            var da = a.data
            var db = b.data
            var r = 0
            if (col === 0) {
                r = String(da.name || "").localeCompare(String(db.name || ""))
            } else {
                r = (da.online ? 0 : 1) - (db.online ? 0 : 1)
                if (r === 0)
                    r = String(da.status || "").localeCompare(String(db.status || ""))
            }
            return asc ? r : -r
        })
        return arr
    }

    // ── monitor-5 (ref y117-131): device group header row — fold chevron +
    // group name + trailing edit pencil. Data is a single placeholder group
    // holding all devices ("New Group1" per the ref) until a group model
    // lands; rename is therefore an honestly disabled affordance.
    component MonitorGroupBar: Rectangle {
        color: "transparent"
        implicitHeight: 32
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Theme.spacingLG
            anchors.rightMargin: Theme.spacingLG
            spacing: Theme.spacingSM

            Item {
                Layout.preferredWidth: 20; Layout.preferredHeight: 20
                Layout.alignment: Qt.AlignVCenter
                TapHandler { onTapped: root.groupExpanded = !root.groupExpanded }
                // The sidebutton_dropdown.svg chevron is stroked white for the
                // dark top chrome; on this page surface it vanished in the
                // light theme. Same polyline (12.5,5.5 7,8.5 1.5,5.5 in a 14
                // box), stroked with the theme text colour.
                Canvas {
                    id: groupChevron
                    anchors.centerIn: parent
                    width: 12; height: 12
                    rotation: root.groupExpanded ? 180 : 0
                    Behavior on rotation { NumberAnimation { duration: Theme.motionFast } }
                    property color strokeColor: Theme.textSecondary
                    onStrokeColorChanged: requestPaint()
                    onPaint: {
                        const ctx = getContext("2d")
                        ctx.reset()
                        const k = width / 14
                        ctx.strokeStyle = strokeColor
                        ctx.lineWidth = 1.2
                        ctx.lineCap = "round"
                        ctx.lineJoin = "round"
                        ctx.beginPath()
                        ctx.moveTo(12.5 * k, 5.5 * k)
                        ctx.lineTo(7 * k, 8.5 * k)
                        ctx.lineTo(1.5 * k, 5.5 * k)
                        ctx.stroke()
                    }
                }
            }

            Text {
                text: qsTr("New Group1")
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeLG
                Layout.alignment: Qt.AlignVCenter
            }

            Item { Layout.fillWidth: true }

            Item {
                Layout.preferredWidth: 20; Layout.preferredHeight: 20
                Layout.alignment: Qt.AlignVCenter
                opacity: 0.45
                Image {
                    anchors.centerIn: parent
                    width: 14; height: 14
                    source: "qrc:/qml/assets/icons/pencil-edit.svg"
                }
                HoverHandler { id: groupPencilHover }
                ToolTip.visible: groupPencilHover.hovered
                ToolTip.text: qsTr("分组编辑暂未提供")
                ToolTip.delay: 400
            }
        }
    }

    // ── monitor-7 (ref y151-163, name col x≈36 / status col x≈133): sortable
    // "设备名称 ⇅" / "设备状态 ⇅" column headers; sorting is local.
    // UI-review fix (2026-12-19): the arrow icon used a hardcoded
    // anchors.leftMargin: 52, which only clears the 4-CJK-char header —
    // "Device Name"/"Gerätename"/"Nom de l'appareil" ran under the arrow.
    // Each cell is now a text+icon Row so the arrow always follows the
    // actual text width.
    component MonitorColumnHeader: Rectangle {
        color: "transparent"
        implicitHeight: 24
        Row {
            anchors.fill: parent
            anchors.leftMargin: Theme.spacingLG
            anchors.rightMargin: Theme.spacingLG
            spacing: 4

            Item {
                width: 110
                height: parent.height
                Row {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 4
                    Text {
                        text: qsTr("设备名称")
                        color: root.deviceSortColumn === 0 ? Theme.textSecondary : Theme.textTertiary
                        font.pixelSize: Theme.fontSizeMD
                    }
                    Image {
                        width: 12; height: 12
                        anchors.verticalCenter: parent.verticalCenter
                        source: "qrc:/qml/assets/icons/sort-arrows.svg"
                        opacity: root.deviceSortColumn === 0 ? 1.0 : 0.5
                    }
                }
                TapHandler {
                    onTapped: {
                        if (root.deviceSortColumn === 0)
                            root.deviceSortAscending = !root.deviceSortAscending
                        else
                            root.deviceSortColumn = 0
                    }
                }
            }

            Item {
                width: parent.width - 110
                height: parent.height
                Row {
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 4
                    Text {
                        text: qsTr("设备状态")
                        color: root.deviceSortColumn === 1 ? Theme.textSecondary : Theme.textTertiary
                        font.pixelSize: Theme.fontSizeMD
                    }
                    Image {
                        width: 12; height: 12
                        anchors.verticalCenter: parent.verticalCenter
                        source: "qrc:/qml/assets/icons/sort-arrows.svg"
                        opacity: root.deviceSortColumn === 1 ? 1.0 : 0.5
                    }
                }
                TapHandler {
                    onTapped: {
                        if (root.deviceSortColumn === 1)
                            root.deviceSortAscending = !root.deviceSortAscending
                        else
                            root.deviceSortColumn = 1
                    }
                }
            }
        }
    }

    // Row numbers change under filtering. Invalidate all pending interactions
    // when their target disappears, without dismissing on telemetry updates.
    readonly property int selectedRow: root.monitorVm ? root.monitorVm.selectedDeviceIndex : -1
    readonly property var selectedData: root.sortedDevices.find(e => e.row === root.selectedRow)?.data ?? ({})
    readonly property string targetIp: selectedRow >= 0 ? root.monitorVm.selectedDeviceIp : ""
    onTargetIpChanged: {
        if (lanFilesModel) lanFilesModel.clear()
        for (const dialog of [accessCodeDialog, disconnectConfirm, stopPrintConfirm,
                              deleteDeviceFileConfirm, removeLanDeviceConfirm, lanRenameDialog])
            if (dialog && dialog.visible) dialog.reject()
    }

    function connectWithAccessCode() {
        if (root.selectedRow < 0) return
        if (root.monitorVm.selectedDeviceRequiresAccessCode && !root.monitorVm.selectedDeviceAccessCode) {
            accessCodeDialog.mqttPort = root.monitorVm.selectedDeviceMqttPort
            accessCodeDialog.deviceIp = root.targetIp
            accessCodeDialog.deviceName = root.monitorVm.selectedDeviceName
            accessCodeDialog.open()
        } else {
            root.monitorVm.connectDevice(root.selectedRow)
        }
    }

    // v2.7 P2-A: Bambu LAN access code input dialog (X2: CxDialog chrome --
    // centering comes from the CxDialog default, no per-instance anchors).
    AccessCodeInputDialog {
        id: accessCodeDialog
        onConnectRequested: function(ip, code, port) {
            if (root.selectedRow < 0 || ip !== root.targetIp) return
            root.monitorVm.setSelectedDeviceAccessCode(code, port);
            root.monitorVm.connectDevice(root.selectedRow);
        }
    }

    // monitor-6 (ref): "+ 手动添加" opens a form dialog (name / IP / access
    // code) and persists through the mock device service
    // (DeviceServiceMock::addManualDevice via MonitorViewModel) so the form
    // has a real effect; the added device starts in the "connecting" state
    // like the seeded discovery flow and comes online at the next scan.
    AccessCodeInputDialog {
        id: manualAddDialog
        objectName: "monitorManualAddDialog"
        manualAddMode: true
        onManualAddRequested: function(name, ip, code, port) {
            if (root.monitorVm.addManualDevice(name, ip, code, port)) {
                Backend.postNotification(
                    Backend.deviceBackendKind === "moonraker"
                        ? qsTr("设备 %1 已添加，正在连接局域网打印机…").arg(name)
                        : qsTr("设备 %1 已添加（演示模式：设备数据为本地模拟，下次扫描后上线）。").arg(name),
                    qsTr("手动添加"), Backend.notiSuccess)
            } else {
                const reason = root.monitorVm ? root.monitorVm.lastAddDeviceError() : ""
                Backend.postNotification(
                    reason && reason.length > 0 ? reason : qsTr("添加设备失败：设备名称不能为空。"),
                    qsTr("手动添加"), Backend.notiWarning)
            }
        }
    }

    // ── Mock refresh timer (mirrors upstream 1000ms REFRESH_INTERVAL,
    // Monitor.cpp:40) ──. The page itself is Loader-gated in main.qml, so the
    // timer only exists while the Monitor tab is active (upstream stops
    // m_refresh_timer on hide and restarts it on show, Monitor.cpp:428-430).
    Timer {
        interval: 1000
        running: true
        repeat: true
        onTriggered: root.monitorVm.refresh()
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.bgBase
    }

    // Phase 171 (CL-01): destructive-action confirm for device disconnect.
    ConfirmDialog {
        id: disconnectConfirm
        dialogTitle: qsTr("断开设备")
        message: qsTr("确定要断开与该设备的连接吗？断开后可通过设备列表重新连接。")
        confirmText: qsTr("断开")
        cancelText: qsTr("取消")
        destructive: true
        onAccepted: {
            if (root.selectedRow >= 0)
                root.monitorVm.disconnectDevice(root.selectedRow)
        }
    }

    // UI-review fix (2026-12-19): stopping a print is destructive and used
    // to fire immediately on tap; same Phase 171 confirm pattern as
    // disconnect.
    ConfirmDialog {
        id: stopPrintConfirm
        objectName: "monitorStopConfirm"
        dialogTitle: qsTr("停止打印")
        message: qsTr("确定要停止当前打印任务吗？打印将被中止。")
        confirmText: qsTr("停止")
        cancelText: qsTr("取消")
        destructive: true
        onAccepted: {
            if (root.selectedRow >= 0)
                root.monitorVm.stopPrint(root.selectedRow)
        }
    }

    // UI-review fix (2026-12-19): deleting a printer SD-card file is
    // destructive and used to fire immediately on tap.
    ConfirmDialog {
        id: deleteDeviceFileConfirm
        dialogTitle: qsTr("删除文件")
        message: qsTr("确定要从打印机的 SD 卡删除 %1 吗？此操作不可恢复。").arg(pendingDeleteFile)
        confirmText: qsTr("删除")
        cancelText: qsTr("取消")
        destructive: true
        property string pendingDeleteFile: ""
        onAccepted: {
            if (root.monitorVm && pendingDeleteFile.length > 0)
                root.monitorVm.deleteDeviceFile(pendingDeleteFile)
            pendingDeleteFile = ""
        }
        onRejected: pendingDeleteFile = ""
    }

    // UI-review fix (2026-12-19): removing the LAN device dropped it from the
    // list immediately with no confirmation.
    ConfirmDialog {
        id: removeLanDeviceConfirm
        dialogTitle: qsTr("移除设备")
        message: qsTr("确定要从设备列表移除 %1 吗？此操作不会影响打印机本身。").arg(root.monitorVm.selectedDeviceName)
        confirmText: qsTr("移除")
        cancelText: qsTr("取消")
        destructive: true
        onAccepted: {
            if (root.monitorVm)
                root.monitorVm.removeLanDevice(root.monitorVm.selectedDeviceIndex)
        }
    }

    // ── Page column: top action row + main horizontal split ──
    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ── Page-top action row (monitor-2, ref monitor_ref.png y37-88): ──
        // small home icon top-left; "manage group" / "view tasks" buttons
        // below it; grid/list view toggles on the far right of the row.
        // Actions without a Backend stay honestly disabled (no empty handlers).
        ColumnLayout {
            Layout.fillWidth: true
            Layout.topMargin: Theme.spacingXS
            Layout.leftMargin: Theme.spacingLG
            Layout.rightMargin: Theme.spacingLG
            spacing: Theme.spacingXXS

            CxIconButton {
                buttonSize: 24
                iconSize: 14
                cxStyle: CxIconButton.Style.Ghost
                iconSource: "qrc:/qml/assets/icons/tab_home_active.svg"
                toolTipText: qsTr("返回主页")
                onClicked: Backend.setCurrentPage(Backend.tpHome)
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingSM

                // Group management has no model yet (single placeholder group
                // below), so both feature entries stay disabled on purpose.
                CxButton {
                    text: qsTr("管理分组")
                    compact: true
                    cxStyle: CxButton.Style.Secondary
                    enabled: false
                    Layout.preferredHeight: 32
                    toolTipText: qsTr("分组管理暂未提供")
                }

                CxButton {
                    text: qsTr("查看任务")
                    compact: true
                    cxStyle: CxButton.Style.Secondary
                    enabled: false
                    Layout.preferredHeight: 32
                    toolTipText: qsTr("任务列表暂未提供")
                }

                Item { Layout.fillWidth: true }

                // Grid/list view toggles (grid selected by default per ref).
                // Both modes are implemented locally over the device list, so
                // both stay enabled; re-clicking the active mode is a no-op.
                CxIconButton {
                    buttonSize: 28
                    iconSize: 16
                    cxStyle: CxIconButton.Style.Ghost
                    iconSource: "qrc:/qml/assets/icons/layout-grid.svg"
                    selected: root.deviceGridView
                    toolTipText: qsTr("网格视图")
                    onClicked: root.deviceGridView = true
                }

                CxIconButton {
                    buttonSize: 28
                    iconSize: 16
                    cxStyle: CxIconButton.Style.Ghost
                    iconSource: "qrc:/qml/assets/icons/list-details.svg"
                    selected: !root.deviceGridView
                    toolTipText: qsTr("列表视图")
                    onClicked: root.deviceGridView = false
                }
            }
        }

        // ── Main horizontal split: device list (left) + detail panel (right) ──
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

        // ══════════════════════════════════════════════════════════
        // LEFT PANEL — Device list with search (aligns with upstream
        // MonitorBasePanel left panel: 182px sidebar with printer name,
        // signal icon, status, time-lapse, video, task list entries)
        // monitor-1 (ref): hidden in the NoPrinter empty state, which swaps
        // the page to a single full-width device panel below.
        // ══════════════════════════════════════════════════════════
        Rectangle {
            Layout.fillHeight: true
            Layout.preferredWidth: 280
            color: Theme.bgSurface
            Layout.rightMargin: 1
            visible: root.monitorVm.monitorState !== 0

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                // ── Header: "Devices" + refresh + add buttons ──
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 52
                    color: Theme.bgSurface

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spacingLG
                        anchors.rightMargin: Theme.spacingLG
                        spacing: Theme.spacingMD

                        Text {
                            text: qsTr("设备")
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeXL
                            font.bold: true
                        }

                        Item { Layout.fillWidth: true }

                        // Phase 168 (VS-01): Refresh button migrated from
                        // Rectangle+Text+HoverHandler+TapHandler pseudo-button
                        // to CxIconButton (gains press-scale, focus border,
                        // consistent disabled state).
                        CxIconButton {
                            buttonSize: 28
                            iconSize: 14
                            cxStyle: CxIconButton.Style.Ghost
                            iconSource: ""
                            toolTipText: qsTr("刷新设备列表")
                            Text {
                                anchors.centerIn: parent
                                text: "\u21BB"
                                color: Theme.textSecondary
                                font.pixelSize: Theme.fontSizeLG
                            }
                            onClicked: root.monitorVm.refresh()
                        }

                        // Phase 168 (VS-01): Scan/Add button migrated from
                        // Rectangle+Text+MouseArea pseudo-button to CxButton
                        // (gains press-scale, focus border, ToolTip).
                        // monitor-6 (ref): the single "+ 添加" becomes the
                        // side-by-side "+ 扫描添加" / "+ 手动添加" pair (ref
                        // x1815-1962, y116-133). Kept on CxButton (Secondary
                        // compact: radius 8, bg #4b4b4d == bgPanel, border
                        // borderStrong) to honor the Cx* migration contract
                        // locked by tests/QmlUiAuditTests.cpp:8951-8953.
                        CxButton {
                            text: qsTr("+ 扫描添加")
                            compact: true
                            cxStyle: CxButton.Style.Secondary
                            Layout.preferredHeight: 32
                            toolTipText: qsTr("扫描并添加新设备")
                            onClicked: root.monitorVm.scanDevices()
                        }

                        CxButton {
                            text: qsTr("+ 手动添加")
                            compact: true
                            cxStyle: CxButton.Style.Secondary
                            Layout.preferredHeight: 32
                            toolTipText: qsTr("手动输入名称 / IP / 访问码添加设备")
                            onClicked: manualAddDialog.open()
                        }
                    }
                }

                // R-P1.E: user-visible disclosure required by
                // docs/依赖与协议边界审计.md -- the device list, connection
                // state, camera and print controls are local mocks; real
                // MQTT/device links are externally blocked.
                // feature/lan-printers L3：moonraker 后端为真实局域网设备
                // 数据，无演示语义——披露横幅仅 mock 后端显示。
                // 多品牌解锁：演示横幅附带"切换到局域网模式"入口——写入
                // Device/Backend=moonraker 并保存，重启后装配真实 LAN 后端。
                Rectangle {
                    visible: Backend.deviceBackendKind !== "moonraker"
                    Layout.fillWidth: true
                    Layout.preferredHeight: visible ? demoBannerCol.implicitHeight + 16 : 0
                    color: Theme.bgInset

                    ColumnLayout {
                        id: demoBannerCol
                        anchors.centerIn: parent
                        width: parent.width - Theme.spacingXL * 2
                        spacing: Theme.spacingSM

                        Text {
                            id: demoLabel
                            Layout.fillWidth: true
                            text: qsTr("演示模式：设备/连接/摄像头/打印控制均为本地模拟数据（真实设备推送依赖 MQTT，当前为外部阻塞项）。")
                            color: Theme.textTertiary
                            font.pixelSize: Theme.fontSizeXS
                            wrapMode: Text.Wrap
                            horizontalAlignment: Text.AlignHCenter
                        }

                        CxButton {
                            Layout.alignment: Qt.AlignHCenter
                            text: qsTr("切换到局域网模式")
                            compact: true
                            cxStyle: CxButton.Style.Secondary
                            toolTipText: qsTr("切换后需重启应用生效")
                            onClicked: {
                                const settingsVm = Backend.settingsViewModel
                                if (!settingsVm)
                                    return
                                settingsVm.setDeviceBackend("moonraker")
                                settingsVm.applyPreferences()
                                Backend.postNotification(
                                    qsTr("已切换到真实局域网模式（Klipper / Moonraker / Creality LAN），重启应用后生效。"),
                                    qsTr("设备后端"), Backend.notiInfo)
                            }
                        }
                    }
                }

                // Separator
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: Theme.borderSubtle
                }

                // ── Search bar ──
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 36
                    Layout.topMargin: Theme.spacingSM
                    Layout.leftMargin: Theme.spacingLG
                    Layout.rightMargin: Theme.spacingLG

                    Rectangle {
                        anchors.fill: parent
                        radius: Theme.radiusMD
                        color: Theme.bgElevated
                        border.width: 1
                        border.color: searchField.activeFocus ? Theme.borderFocus : Theme.borderSubtle

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: 8
                            anchors.rightMargin: 8
                            spacing: 6

                            Text {
                                text: "\u2315"
                                color: Theme.textTertiary
                                font.pixelSize: Theme.fontSize13
                            }

                            CxTextField {
                                id: searchField
                                Layout.fillWidth: true
                                font.pixelSize: Theme.fontSizeMD
                                placeholderText: qsTr("搜索设备...")
                                selectByMouse: true
                                onTextChanged: root.monitorVm.searchText = text
                            }

                            // Clear button
                            Text {
                                visible: searchField.text.length > 0
                                text: "\u2715"
                                color: Theme.textTertiary
                                font.pixelSize: Theme.fontSizeXS
                                TapHandler {
                                    onTapped: {
                                        searchField.text = ""
                                        searchField.forceActiveFocus()
                                    }
                                }
                            }
                        }
                    }
                }

                // ── Device count label ──
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 24
                    Layout.topMargin: Theme.spacingXS

                    Text {
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacingLG + Theme.spacingSM
                        text: qsTr("%1 台设备").arg(root.monitorVm.filteredDeviceCount)
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSizeSM
                    }
                }

                // ── Group header row (monitor-5) + sortable column
                // headers (monitor-7), shared with the empty-state panel.
                MonitorGroupBar {
                    Layout.fillWidth: true
                }

                MonitorColumnHeader {
                    Layout.fillWidth: true
                    visible: root.groupExpanded
                }


                // ── Device list (scrollable) ──
                // monitor-5: hidden while the placeholder group is collapsed.
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.topMargin: Theme.spacingXS
                    visible: root.groupExpanded

                    ScrollView {
                        id: deviceListScroll
                        anchors.fill: parent
                        clip: true
                        ScrollBar.vertical.policy: ScrollBar.AsNeeded

                        Column {
                            id: deviceListColumn
                            // Bind to availableWidth, NOT parent.width: the
                            // ScrollView contentItem width tracks the content's
                            // implicit width, and the delegates below bind their
                            // width back to this Column — a circular dependency
                            // that collapsed every row to ~100px and stacked
                            // name/badge/progress on top of each other.
                            width: deviceListScroll.availableWidth - 4
                            spacing: Theme.spacingXXS

                            Repeater {
                                model: root.sortedDevices.length

                                delegate: Rectangle {
                                    id: deviceDelegate
                                    required property int index
                                    readonly property var entry: root.sortedDevices[index]
                                    readonly property int deviceRow: entry ? entry.row : -1
                                    readonly property var devData: entry ? entry.data : ({})
                                    width: deviceListColumn.width
                                    // monitor-2: grid mode keeps the 78px card,
                                    // list mode compacts to a 36px row.
                                    height: root.deviceGridView ? 78 : 36
                                    radius: Theme.radiusLG
                                    color: {
                                        if (isSelected) return Theme.bgFloating
                                        if (delegateHover.hovered) return Theme.bgHover
                                        return "transparent"
                                    }
                                    border.width: isSelected ? 1 : 0
                                    border.color: Theme.accent

                                    readonly property bool isSelected: deviceRow >= 0 && root.selectedRow === deviceRow

                                    HoverHandler { id: delegateHover }
                                    TapHandler {
                                        onTapped: if (deviceDelegate.deviceRow >= 0) root.monitorVm.selectDevice(deviceDelegate.deviceRow)
                                    }

                                    RowLayout {
                                        anchors.fill: parent
                                        anchors.leftMargin: Theme.spacingLG
                                        anchors.rightMargin: Theme.spacingLG
                                        spacing: Theme.spacingMD

                                        // Online status indicator dot
                                        Rectangle {
                                            Layout.preferredWidth: 8; Layout.preferredHeight: 8; radius: Theme.radiusSM
                                            color: deviceDelegate.devData.online ? Theme.statusSuccess : Theme.textDisabled
                                            Layout.alignment: root.deviceGridView ? Qt.AlignTop : Qt.AlignVCenter
                                            Layout.topMargin: root.deviceGridView ? 12 : 0
                                        }

                                        // Device info column
                                        Column {
                                            Layout.fillWidth: true
                                            spacing: Theme.spacingXXS

                                            // Device name (bold)
                                            Text {
                                                text: deviceDelegate.devData.name || ""
                                                color: Theme.textPrimary
                                                font.pixelSize: Theme.fontSizeLG
                                                font.bold: true
                                                elide: Text.ElideRight
                                                width: parent.width
                                            }

                                            // Model type
                                            Text {
                                                text: deviceDelegate.devData.model || ""
                                                color: Theme.textTertiary
                                                font.pixelSize: Theme.fontSizeSM
                                                elide: Text.ElideRight
                                                width: parent.width
                                                visible: root.deviceGridView
                                            }

                                            // Status line
                                            Row {
                                                spacing: Theme.spacingSM
                                                topPadding: Theme.spacingXXS
                                                visible: root.deviceGridView

                                                // Status badge
                                                Rectangle {
                                                    width: statusText.implicitWidth + 12
                                                    height: 18
                                                    radius: Theme.radiusLG
                                                    color: {
                                                        if (deviceDelegate.devData.status === "printing") return Theme.bgCard
                                                        // chromePressed is pinned to the dark top chrome: a
                                                        // dark pill with blue text on the light page.
                                                        if (deviceDelegate.devData.status === "idle")     return Theme.bgElevated
                                                        if (deviceDelegate.devData.status === "offline")  return Theme.bgFloating
                                                        if (deviceDelegate.devData.status === "connecting") return Theme.bgWarningSubtle
                                                        return Theme.bgElevated
                                                    }
                                                    visible: deviceDelegate.devData.status !== undefined

                                                    Text {
                                                        id: statusText
                                                        anchors.centerIn: parent
                                                        text: {
                                                            if (deviceDelegate.devData.status === "printing")   return qsTr("打印中")
                                                            if (deviceDelegate.devData.status === "idle")       return qsTr("空闲")
                                                            if (deviceDelegate.devData.status === "offline")    return qsTr("离线")
                                                            if (deviceDelegate.devData.status === "connecting") return qsTr("连接中")
                                                            return deviceDelegate.devData.status || ""
                                                        }
                                                        color: {
                                                            if (deviceDelegate.devData.status === "printing")   return Theme.statusSuccess
                                                            if (deviceDelegate.devData.status === "idle")       return Theme.statusInfo
                                                            if (deviceDelegate.devData.status === "offline")    return Theme.textDisabled
                                                            if (deviceDelegate.devData.status === "connecting") return Theme.statusWarning
                                                            return Theme.textSecondary
                                                        }
                                                        font.pixelSize: Theme.fontSizeXS
                                                    }
                                                }

                                                // Signal strength indicator
                                                RowLayout {
                                                    spacing: Theme.spacingXXS
                                                    visible: deviceDelegate.devData.online
                                                    Repeater {
                                                        model: 4
                                                        Rectangle {
                                                            required property int index
                                                            Layout.preferredWidth: 3
                                                            Layout.preferredHeight: 4 + index * 2
                                                            Layout.alignment: Qt.AlignBottom
                                                            radius: Theme.radiusXS
                                                            color: index < (deviceDelegate.devData.signalStrength || 0)
                                                                   ? Theme.statusSuccess
                                                                   : Theme.borderSubtle
                                                        }
                                                    }
                                                }
                                            }
                                        }

                                        // monitor-2: compact right-aligned status
                                        // shown only in list view mode.
                                        Text {
                                            visible: !root.deviceGridView
                                            text: {
                                                if (deviceDelegate.devData.status === "printing")   return qsTr("打印中")
                                                if (deviceDelegate.devData.status === "idle")       return qsTr("空闲")
                                                if (deviceDelegate.devData.status === "offline")    return qsTr("离线")
                                                if (deviceDelegate.devData.status === "connecting") return qsTr("连接中")
                                                return deviceDelegate.devData.status || ""
                                            }
                                            color: deviceDelegate.devData.online ? Theme.textSecondary : Theme.textDisabled
                                            font.pixelSize: Theme.fontSizeSM
                                        }

                                        // Progress indicator (for printing devices)
                                        Column {
                                            visible: root.deviceGridView && deviceDelegate.devData.status === "printing"
                                            Layout.alignment: Qt.AlignVCenter
                                            spacing: Theme.spacingXXS

                                            Text {
                                                text: deviceDelegate.devData.progress + "%"
                                                color: Theme.accent
                                                font.pixelSize: Theme.fontSizeMD
                                                font.bold: true
                                                horizontalAlignment: Text.AlignHCenter
                                                width: 42
                                            }

                                            // Mini progress bar
                                            Rectangle {
                                                width: 42; height: 3; radius: 1.5
                                                color: Theme.borderSubtle

                                                Rectangle {
                                                    width: parent.width * (deviceDelegate.devData.progress / 100)
                                                    height: parent.height
                                                    radius: 1.5
                                                    color: Theme.accent
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            // Empty state when no devices match filter
                            Item {
                                width: deviceListColumn.width
                                height: root.monitorVm.filteredDeviceCount === 0 ? 200 : 0
                                visible: root.monitorVm.filteredDeviceCount === 0

                                Column {
                                    anchors.centerIn: parent
                                    spacing: 8

                                    // monitor-8: upstream empty illustration
                                    // replaces the emoji placeholder.
                                    Image {
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        width: 96; height: 92
                                        source: "qrc:/qml/assets/monitor_status_empty.svg"
                                        fillMode: Image.PreserveAspectFit
                                        smooth: true
                                        opacity: 0.55
                                    }
                                    Text {
                                        text: qsTr("未找到匹配的设备")
                                        color: Theme.textTertiary
                                        font.pixelSize: Theme.fontSizeMD
                                        horizontalAlignment: Text.AlignHCenter
                                    }
                                }
                            }
                        }
                    }
                }

                // Separator at bottom
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: Theme.borderSubtle
                }

                // ── Bottom status bar ──
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 28

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spacingLG
                        anchors.rightMargin: Theme.spacingLG
                        spacing: Theme.spacingMD

                        // Network status dot
                        Rectangle {
                            Layout.preferredWidth: 6; Layout.preferredHeight: 6; radius: Theme.radiusSM
                            color: root.monitorVm.networkOnline ? Theme.statusSuccess : Theme.statusError
                        }

                        Text {
                            text: root.monitorVm.networkOnline
                                  ? qsTr("网络已连接")
                                  : qsTr("网络未连接")
                            color: root.monitorVm.networkOnline ? Theme.textTertiary : Theme.statusError
                            font.pixelSize: Theme.fontSizeXS
                        }

                        Item { Layout.fillWidth: true }

                        Text {
                            text: root.monitorVm.latencyMs > 0
                                  ? qsTr("%1ms").arg(root.monitorVm.latencyMs)
                                  : ""
                            color: Theme.textDisabled
                            font.pixelSize: Theme.fontSizeXS
                        }
                    }
                }
            }
        }

        // ══════════════════════════════════════════════════════════
        // RIGHT PANEL — Device detail / status area
        // Aligns with upstream MonitorBasePanel right panel (1258px)
        // which hosts StatusPanel, MediaFilePanel, UpgradePanel, HMSPanel
        // via Tabbook tabs (PT_STATUS, PT_MEDIA, PT_UPDATE, PT_HMS)
        //
        // State machine（对齐上游 StatusPanel / MonitorBasePanel 状态切换）:
        //   0=NoPrinter: 未检测到打印机
        //   1=Connecting: 正在连接...
        //   2=Disconnected: 连接已断开
        //   3=Normal: 正常状态，显示详情面板
        // ══════════════════════════════════════════════════════════
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: Theme.bgBase

            // ── NoPrinter state (monitorState === 0) — monitor-1 (ref
            // x20-1979 / y105-430): the whole page becomes ONE full-width
            // rounded device panel (group header + column headers + centered
            // empty illustration); the 280px left sidebar is hidden and the
            // page below the panel stays empty.
            Rectangle {
                id: noPrinterPanel
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.topMargin: 12
                anchors.leftMargin: Theme.insetXL
                anchors.rightMargin: Theme.insetXL
                height: noPrinterCol.implicitHeight + 24
                radius: Theme.radiusLG
                color: Theme.bgSurface
                visible: root.monitorVm.monitorState === 0

                ColumnLayout {
                    id: noPrinterCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.margins: 12
                    spacing: 0

                    MonitorGroupBar {
                        Layout.fillWidth: true
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 1
                        color: Theme.borderSubtle
                    }

                    MonitorColumnHeader {
                        Layout.fillWidth: true
                        visible: root.groupExpanded
                    }

                    // monitor-8: upstream AddMachinePanel renders the
                    // "monitor_status_empty" bitmap at 250px (Monitor.cpp:51-53)
                    // with "No Data" beneath (ref y222-378).
                    Column {
                        Layout.fillWidth: true
                        Layout.topMargin: 12
                        visible: root.groupExpanded
                        spacing: Theme.spacingXL

                        Image {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: 250; height: 240
                            source: "qrc:/qml/assets/monitor_status_empty.svg"
                            fillMode: Image.PreserveAspectFit
                            smooth: true
                        }

                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            text: qsTr("No Data")
                            color: Theme.textTertiary
                            font.pixelSize: Theme.fontSizeLG
                        }

                        // monitor-9: upstream AddMachinePanel button is
                        // 96x39, corner radius 12, border #909090, face
                        // following the panel (Monitor.cpp:60-74). X2: the
                        // hand-drawn Rectangle became a system CxButton
                        // (Secondary) at the upstream 96x39 geometry.
                        // UI-review fix (2026-12-19): width becomes a minimum
                        // (Math.max) so long locales ("Geräte scannen") are
                        // not clipped at 96px.
                        Row {
                            anchors.horizontalCenter: parent.horizontalCenter
                            spacing: Theme.spacingMD

                            CxButton {
                                width: Math.max(96, implicitWidth)
                                height: 39
                                text: qsTr("扫描设备")
                                cxStyle: CxButton.Style.Secondary
                                onClicked: root.monitorVm.scanDevices()
                            }

                            // UI-review P0 fix (2026-12-19): the empty-state
                            // guide text below tells users to click
                            // 『+ 手动添加』, but that button lived only in
                            // the 280px left sidebar, which is hidden while
                            // monitorState === 0 — the guidance referenced a
                            // control that did not exist on this screen.
                            // Surface the manual-add entry here, next to the
                            // scan button.
                            CxButton {
                                width: Math.max(96, implicitWidth)
                                height: 39
                                text: qsTr("+ 手动添加")
                                cxStyle: CxButton.Style.Secondary
                                onClicked: manualAddDialog.open()
                            }
                        }

                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: Math.min(noPrinterPanel.width - 48, 560)
                            // 多品牌解锁：moonraker 后端的空态给出明确的
                            // 真实局域网引导（扫描发现 / 手动添加含端口示例）。
                            text: Backend.deviceBackendKind === "moonraker"
                                  ? qsTr("未发现局域网打印机 — 点击『扫描设备』自动发现，或点击『+ 手动添加』输入 Klipper / Moonraker / Creality 局域网 IP（如 192.168.1.50:7125）")
                                  : qsTr("点击扫描并添加打印机")
                            color: Theme.textTertiary
                            font.pixelSize: Theme.fontSizeMD
                            wrapMode: Text.Wrap
                            horizontalAlignment: Text.AlignHCenter
                        }

                        Item { width: 1; height: 8 }
                    }
                }
            }

            // ── Connecting state: 正在连接...（对齐上游 ConnectingPanel） ──
            Column {
                anchors.centerIn: parent
                spacing: 16
                visible: root.monitorVm.monitorState === 1

                // Spinner animation
                Rectangle {
                    width: 48; height: 48; radius: Theme.radiusHero
                    color: "transparent"
                    border.width: 3
                    border.color: Theme.accent
                    anchors.horizontalCenter: parent.horizontalCenter
                    opacity: 0.3

                    Rectangle {
                        width: 48; height: 24; radius: Theme.radiusHero
                        color: "transparent"
                        border.width: 3
                        border.color: Theme.accent
                        anchors.top: parent.top
                        anchors.left: parent.left

                        RotationAnimation on rotation {
                            from: 0; to: 360
                            duration: 1000
                            loops: Animation.Infinite
                        }
                    }
                }

                Text {
                    text: qsTr("正在连接...")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeXL
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    anchors.horizontalCenter: parent.horizontalCenter
                }

                Text {
                    text: qsTr("正在与打印机建立连接，请稍候")
                    color: Theme.textDisabled
                    font.pixelSize: Theme.fontSizeMD
                    horizontalAlignment: Text.AlignHCenter
                    anchors.horizontalCenter: parent.horizontalCenter
                }
            }

            // ── Disconnected state: 连接已断开（对齐上游 DisconnectedPanel） ──
            Column {
                anchors.centerIn: parent
                spacing: 16
                visible: root.monitorVm.monitorState === 2

                // Warning icon
                Text {
                    text: "\u26A0"
                    font.pixelSize: Theme.fontSizeDisplayXL
                    color: Theme.statusWarning
                    horizontalAlignment: Text.AlignHCenter
                    anchors.horizontalCenter: parent.horizontalCenter
                }

                Text {
                    text: qsTr("连接已断开")
                    color: Theme.statusWarning
                    font.pixelSize: Theme.fontSizeXXL
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    anchors.horizontalCenter: parent.horizontalCenter
                }

                Text {
                    text: qsTr("打印机连接已断开，请重试或检查网络")
                    color: Theme.textDisabled
                    font.pixelSize: Theme.fontSizeMD
                    horizontalAlignment: Text.AlignHCenter
                    anchors.horizontalCenter: parent.horizontalCenter
                }

                // Retry button (monitor-9: width was mis-bound to a color
                // token on both branches, collapsing the button; size from
                // the label now). X2: hand-drawn → system CxButton Primary.
                CxButton {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: qsTr("\u21BB 重新连接")
                    cxStyle: CxButton.Style.Primary
                    onClicked: root.connectWithAccessCode()
                }
            }

            // ── Normal state: device header + tabs + detail content ──
            ColumnLayout {
                anchors.fill: parent
                spacing: 0
                visible: root.monitorVm.monitorState === 3

                // ── Device header ──
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 64
                    color: Theme.bgSurface

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spacingXXL
                        anchors.rightMargin: Theme.spacingXXL
                        spacing: Theme.spacingMD

                        // Printer icon placeholder.
                        // UI-review fix (2026-12-19): was a 🖥 emoji glyph —
                        // replaced with the shared vector printer icon so it
                        // matches the rest of the icon set and both themes.
                        Rectangle {
                            Layout.preferredWidth: 36; Layout.preferredHeight: 36; radius: Theme.radiusLG
                            color: Theme.bgElevated
                            border.width: 1; border.color: Theme.borderSubtle
                            Image {
                                anchors.centerIn: parent
                                width: 22; height: 22
                                source: "qrc:/qml/assets/icons/orca_printer.svg"
                                fillMode: Image.PreserveAspectFit
                                smooth: true
                            }
                        }

                        Column {
                            spacing: Theme.spacingXXS
                            RowLayout {
                                spacing: 6
                                Text {
                                    Layout.maximumWidth: Math.max(80, Math.min(320, root.width * 0.20))
                                    elide: Text.ElideRight
                                    text: root.monitorVm.selectedDeviceName || qsTr("未选择设备")
                                    color: Theme.textPrimary
                                    font.pixelSize: Theme.fontSizeXXL
                                    font.bold: true
                                }
                                // 收尾#7：重命名/移除（moonraker 后端）
                                CxButton {
                                    visible: Backend.deviceBackendKind === "moonraker"
                                             && root.selectedRow >= 0
                                    text: qsTr("重命名")
                                    compact: true
                                    Layout.preferredHeight: 24
                                    onClicked: {
                                        lanRenameDialog.open()
                                    }
                                }
                                CxButton {
                                    visible: Backend.deviceBackendKind === "moonraker"
                                             && root.selectedRow >= 0
                                    text: qsTr("移除")
                                    compact: true
                                    cxStyle: CxButton.Style.Danger
                                    Layout.preferredHeight: 24
                                    // UI-review fix (2026-12-19): removed the
                                    // device from the list immediately; route
                                    // through the destructive confirm first.
                                    onClicked: {
                                        removeLanDeviceConfirm.open()
                                    }
                                }
                            }
                            Text {
                                text: root.monitorVm.selectedDeviceModel || ""
                                color: Theme.textTertiary
                                font.pixelSize: Theme.fontSizeMD
                            }
                        }

                        Item { Layout.fillWidth: true }

                        // Signal indicator
                        Row {
                            spacing: Theme.spacingXXS
                            visible: root.monitorVm.selectedDeviceOnline
                            Repeater {
                                model: 4
                                Rectangle {
                                    required property int index
                                    width: 3
                                    height: 5 + index * 2.5
                                    radius: Theme.radiusXS
                                    color: index < root.monitorVm.selectedDeviceSignalStrength
                                           ? Theme.statusSuccess
                                           : Theme.borderSubtle
                                    anchors.bottom: parent.bottom
                                }
                            }
                        }

                        // Online/Offline badge
                        Rectangle {
                            Layout.preferredWidth: onlineText.implicitWidth + 16; Layout.preferredHeight: 22; radius: Theme.radiusXL
                            color: root.monitorVm.selectedDeviceOnline ? Theme.bgCard : Theme.bgFloating
                            border.width: 1
                            border.color: root.monitorVm.selectedDeviceOnline
                                         ? Theme.statusSuccess : Theme.textDisabled

                            Text {
                                id: onlineText
                                anchors.centerIn: parent
                                text: root.monitorVm.selectedDeviceOnline ? qsTr("在线") : qsTr("离线")
                                color: root.monitorVm.selectedDeviceOnline ? Theme.statusSuccess : Theme.textDisabled
                                font.pixelSize: Theme.fontSizeSM
                            }
                        }
                    }
                }

                // Separator
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: Theme.borderSubtle
                }

                // ── Tab bar (aligns with upstream Tabbook: Status / SD Card / Update / HMS) ──
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 36
                    color: Theme.bgSurface

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spacingXXL
                        spacing: 0

                        Repeater {
                            id: detailTabRepeater

                            // monitor-4: upstream tab set is Status / Storage /
                            // Update(Firmware) / Assistant(HMS) (Monitor.cpp:188-199);
                            // the camera tab stays until monitor-3 is adjudicated,
                            // "更新" slots before HMS to preserve the upstream
                            // Update-before-HMS order. feature/monitor-embedded-
                            // webui (AJ) appends the local-only 控制台 (WebUI)
                            // tab — no upstream analog (upstream embeds no
                            // device WebUI; see Tab 5 below).
                            model: [
                                qsTr("状态"),
                                qsTr("SD 卡"),
                                qsTr("视频"),
                                qsTr("更新"),
                                qsTr("HMS"),
                                qsTr("控制台")
                            ]

                            // UI-review fix (2026-12-19): the tab cells were
                            // pointer-only (Rectangle+TapHandler) — no Tab
                            // chain, no arrow-key switching, no accessible
                            // role. Now focusable: Tab enters the row,
                            // ←/→ move between tabs, Space/Return activates,
                            // and VoiceOver reads PageTab/selected state.
                            delegate: Rectangle {
                                id: detailTabCell
                                required property var modelData
                                required property int index
                                objectName: "monitorDetailTab" + index
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                Layout.minimumWidth: tabText.implicitWidth + 24 + (index === 4 && root.monitorVm.selectedUnreadHmsCount > 0 ? 12 : 0)
                                color: tabBar.currentIndex === index ? Theme.bgBase : "transparent"
                                activeFocusOnTab: true
                                border.width: activeFocus ? 1 : 0
                                border.color: Theme.accent

                                Accessible.role: Accessible.PageTab
                                Accessible.name: modelData
                                Accessible.selected: tabBar.currentIndex === index

                                Keys.onPressed: function(event) {
                                    if (event.key === Qt.Key_Space
                                        || event.key === Qt.Key_Return
                                        || event.key === Qt.Key_Enter) {
                                        tabBar.currentIndex = index
                                        event.accepted = true
                                    } else if (event.key === Qt.Key_Left && index > 0) {
                                        detailTabRepeater.itemAt(index - 1).forceActiveFocus()
                                        event.accepted = true
                                    } else if (event.key === Qt.Key_Right && index < detailTabRepeater.count - 1) {
                                        detailTabRepeater.itemAt(index + 1).forceActiveFocus()
                                        event.accepted = true
                                    }
                                }

                                // Bottom highlight for active tab
                                Rectangle {
                                    width: parent.width; height: 2
                                    anchors.bottom: parent.bottom
                                    color: tabBar.currentIndex === detailTabCell.index ? Theme.accent : "transparent"
                                }

                                Text {
                                    id: tabText
                                    anchors.centerIn: parent
                                    // monitor-11: unread marker moved out of the
                                    // label into the monitor_hms_new badge.
                                    text: detailTabCell.modelData
                                    color: tabBar.currentIndex === detailTabCell.index
                                           ? Theme.textPrimary : Theme.textTertiary
                                    font.pixelSize: Theme.fontSizeMD
                                    font.bold: tabBar.currentIndex === detailTabCell.index
                                }

                                // monitor-11: "monitor_hms_new" badge bitmap
                                // overlaid on the HMS tab (upstream renders it
                                // 7px, TabButton.cpp:46; visibility follows
                                // Monitor.cpp:394-411 update_hms_tag).
                                Image {
                                    visible: detailTabCell.index === 4 && root.monitorVm.selectedUnreadHmsCount > 0
                                    anchors.left: tabText.right
                                    anchors.leftMargin: 2
                                    anchors.top: tabText.top
                                    width: 7; height: 8
                                    source: "qrc:/qml/assets/icons/monitor_hms_new.svg"
                                    fillMode: Image.PreserveAspectFit
                                    smooth: true
                                }

                                TapHandler {
                                    onTapped: tabBar.currentIndex = detailTabCell.index
                                }
                            }
                        }
                    }

                    // Invisible tab state holder
                    Item {
                        id: tabBar
                        visible: false
                        objectName: "monitorDetailTabBar"
                        property int currentIndex: 0
                    }
                }

                // Separator
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: Theme.borderSubtle
                }

                // ── Status tab content (main area) ──
                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.margins: Theme.spacingXXL

                    // Tab 0: Status panel (active by default)
                    Item {
                        anchors.fill: parent
                        visible: tabBar.currentIndex === 0

                        // No device selected state (monitor-8: upstream
                        // empty illustration replaces the emoji placeholder)
                        Column {
                            anchors.centerIn: parent
                            spacing: 12
                            visible: root.monitorVm.selectedDeviceName === ""

                            Image {
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: 120; height: 115
                                source: "qrc:/qml/assets/monitor_status_empty.svg"
                                fillMode: Image.PreserveAspectFit
                                smooth: true
                                opacity: 0.55
                            }
                            Text {
                                text: qsTr("请从左侧选择一台设备")
                                color: Theme.textTertiary
                                font.pixelSize: Theme.fontSizeLG
                                horizontalAlignment: Text.AlignHCenter
                            }
                        }

                        // Device status content
                        ColumnLayout {
                            anchors.fill: parent
                            spacing: Theme.spacingXL
                            visible: root.monitorVm.selectedDeviceName !== ""

                            // ── Status row ──
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 72
                                radius: Theme.radiusXL
                                color: Theme.bgPanel
                                border.width: 1; border.color: Theme.borderSubtle

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.margins: Theme.spacingLG
                                    spacing: Theme.spacingXXL

                                    // Status
                                    Column {
                                        spacing: Theme.spacingXXS
                                        Text {
                                            text: qsTr("状态")
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeSM
                                        }
                                        Text {
                                            text: {
                                                var s = root.monitorVm.selectedDeviceStatus
                                                if (s === "printing")   return qsTr("打印中")
                                                if (s === "idle")       return qsTr("空闲")
                                                if (s === "offline")    return qsTr("离线")
                                                if (s === "connecting") return qsTr("连接中")
                                                return s || ""
                                            }
                                            color: {
                                                var s = root.monitorVm.selectedDeviceStatus
                                                if (s === "printing")   return Theme.statusSuccess
                                                if (s === "idle")       return Theme.statusInfo
                                                if (s === "offline")    return Theme.textDisabled
                                                if (s === "connecting") return Theme.statusWarning
                                                return Theme.textPrimary
                                            }
                                            font.pixelSize: Theme.fontSizeLG
                                            font.bold: true
                                        }
                                    }

                                    // Separator
                                    Rectangle {
                                        Layout.fillHeight: true
                                        Layout.preferredWidth: 1
                                        color: Theme.borderSubtle
                                    }

                                    // Temperature
                                    Column {
                                        spacing: Theme.spacingXXS
                                        Text {
                                            text: qsTr("喷头温度")
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeSM
                                        }
                                        Text {
                                            text: root.monitorVm.selectedDeviceTemperature > 0
                                                  ? root.monitorVm.selectedDeviceTemperature + "\u00B0C"
                                                  : "--"
                                            color: root.monitorVm.selectedDeviceOnline
                                                   ? Theme.textPrimary : Theme.textDisabled
                                            font.pixelSize: Theme.fontSizeLG
                                            font.bold: true
                                        }
                                    }

                                    // Separator
                                    Rectangle {
                                        Layout.fillHeight: true
                                        Layout.preferredWidth: 1
                                        color: Theme.borderSubtle
                                    }

                                    // Bed temperature (current / target).
                                    // UI-review fix (2026-12-19): the status
                                    // header had no bed card at all.
                                    Column {
                                        spacing: Theme.spacingXXS
                                        Text {
                                            text: qsTr("热床温度")
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeSM
                                        }
                                        Text {
                                            text: root.monitorVm.selectedDeviceBedTemperature > 0
                                                  ? (root.monitorVm.selectedDeviceBedTargetTemp > 0
                                                     ? root.monitorVm.selectedDeviceBedTemperature + " / " + root.monitorVm.selectedDeviceBedTargetTemp + "°C"
                                                     : root.monitorVm.selectedDeviceBedTemperature + "°C")
                                                  : "--"
                                            color: root.monitorVm.selectedDeviceOnline
                                                   ? Theme.textPrimary : Theme.textDisabled
                                            font.pixelSize: Theme.fontSizeLG
                                            font.bold: true
                                        }
                                    }

                                    // Separator
                                    Rectangle {
                                        Layout.fillHeight: true
                                        Layout.preferredWidth: 1
                                        color: Theme.borderSubtle
                                    }

                                    // IP address
                                    Column {
                                        spacing: Theme.spacingXXS
                                        Text {
                                            text: qsTr("IP 地址")
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeSM
                                        }
                                        Text {
                                            text: root.monitorVm.selectedDeviceIp || "--"
                                            color: Theme.textSecondary
                                            font.pixelSize: Theme.fontSizeLG
                                        }
                                    }

                                    Item { Layout.fillWidth: true }

                                    CxButton {
                                        text: qsTr("连接")
                                        compact: true
                                        cxStyle: CxButton.Style.Info
                                        visible: root.selectedRow >= 0 && !root.monitorVm.selectedDeviceOnline
                                                 && root.monitorVm.selectedDeviceStatus === "offline"
                                        onClicked: root.connectWithAccessCode()
                                    }
                                    // Refresh button (X2: hand-drawn → CxButton;
                                    // Phase 168 migrated the header refresh to
                                    // CxIconButton, this row-level one to CxButton)
                                    CxButton {
                                        text: qsTr("\u21BB 刷新状态")
                                        compact: true
                                        cxStyle: CxButton.Style.Secondary
                                        onClicked: root.monitorVm.refresh()
                                    }
                                }
                            }

                            // ── Print progress card (visible when printing) ──
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 88
                                radius: Theme.radiusXL
                                color: Theme.bgPanel
                                border.width: 1; border.color: Theme.borderSubtle
                                visible: root.monitorVm.selectedDeviceStatus === "printing"

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: Theme.spacingLG
                                    spacing: Theme.spacingSM

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: Theme.spacingMD

                                        Text {
                                            text: qsTr("当前任务")
                                            color: Theme.textSecondary
                                            font.pixelSize: Theme.fontSizeMD
                                        }
                                        Item { Layout.fillWidth: true }
                                        Text {
                                            text: root.monitorVm.selectedDeviceProgress + "%"
                                            color: Theme.accent
                                            font.pixelSize: Theme.fontSizeXXL
                                            font.bold: true
                                        }
                                    }

                                    // Task name
                                    Text {
                                        Layout.fillWidth: true
                                        text: root.monitorVm.selectedDeviceTaskName || qsTr("未知任务")
                                        color: Theme.textPrimary
                                        font.pixelSize: Theme.fontSizeMD
                                        elide: Text.ElideMiddle
                                    }

                                    // Progress bar
                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 6
                                        radius: Theme.radiusSM
                                        color: Theme.borderSubtle

                                        Rectangle {
                                            width: parent.width * (root.monitorVm.selectedDeviceProgress / 100)
                                            height: parent.height
                                            radius: Theme.radiusSM
                                            color: Theme.accent
                                        }
                                    }
                                }
                            }

                            // ── Device lights and recording controls (对齐上游 MachineObject lights / camera) ──
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: 72
                                radius: Theme.radiusXL
                                color: Theme.bgPanel
                                border.width: 1; border.color: Theme.borderSubtle
                                visible: root.monitorVm.selectedDeviceOnline && Backend.deviceBackendKind !== "moonraker"

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.leftMargin: Theme.spacingLG
                                    anchors.rightMargin: Theme.spacingLG
                                    spacing: Theme.spacingXL

                                    // Chamber light toggle (X2: hand-drawn
                                    // capsule → system CxSwitch, same control
                                    // the Cut/Arrange panels already used)
                                    Column {
                                        spacing: 4
                                        Text {
                                            text: qsTr("舱室灯")
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeSM
                                        }
                                        CxSwitch {
                                            checked: root.monitorVm.selectedDeviceChamberLightOn
                                            onToggled: root.monitorVm.setChamberLight(checked)
                                        }
                                    }

                                    // Separator
                                    Rectangle {
                                        Layout.fillHeight: true
                                        Layout.preferredWidth: 1
                                        color: Theme.borderSubtle
                                    }

                                    // Work light toggle (X2: → CxSwitch)
                                    Column {
                                        spacing: 4
                                        Text {
                                            text: qsTr("工作灯")
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeSM
                                        }
                                        CxSwitch {
                                            checked: root.monitorVm.selectedDeviceWorkLightOn
                                            onToggled: root.monitorVm.setWorkLight(checked)
                                        }
                                    }

                                    // Separator
                                    Rectangle {
                                        Layout.fillHeight: true
                                        Layout.preferredWidth: 1
                                        color: Theme.borderSubtle
                                    }

                                    // Camera recording toggle (X2: → CxSwitch;
                                    // the red REC recording state stays carried
                                    // by the video overlay badge + the camera
                                    // toolbar button, which are severity-bound)
                                    Column {
                                        spacing: 4
                                        Text {
                                            text: qsTr("录像")
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeSM
                                        }
                                        CxSwitch {
                                            checked: root.monitorVm.selectedDeviceCameraRecording
                                            onToggled: root.monitorVm.toggleDeviceRecording()
                                        }
                                    }

                                    // Separator
                                    Rectangle {
                                        Layout.fillHeight: true
                                        Layout.preferredWidth: 1
                                        color: Theme.borderSubtle
                                    }

                                    // Camera timelapse toggle (X2: → CxSwitch)
                                    Column {
                                        spacing: 4
                                        Text {
                                            text: qsTr("延时摄影")
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeSM
                                        }
                                        CxSwitch {
                                            checked: root.monitorVm.selectedDeviceCameraTimelapse
                                            onToggled: root.monitorVm.toggleDeviceTimelapse()
                                        }
                                    }

                                    Item { Layout.fillWidth: true }
                                }
                            }

                            // ── Print control card (对齐上游 Monitor StatusPanel 打印控制) ──
                            // UI-review P0 fix (2026-12-19): was a fixed-40px
                            // RowLayout cramming the stage line, five action
                            // buttons, the LAN error banner AND the nine-slot
                            // Moonraker control strip into one single 40px
                            // line — on an online moonraker device the content
                            // exceeded the card and squeezed/overlapped. The
                            // card is now content-sized (implicitHeight) with
                            // three stacked rows: status+actions / error
                            // banner / Moonraker control strip.
                            Rectangle {
                                id: timePanel
                                Layout.fillWidth: true
                                implicitHeight: printControlCol.implicitHeight + 24
                                radius: Theme.radiusXL
                                color: Theme.bgPanel
                                border.width: 1; border.color: Theme.borderSubtle
                                visible: root.monitorVm.selectedDeviceOnline

                                ColumnLayout {
                                    id: printControlCol
                                    anchors.left: parent.left
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.margins: 12
                                    spacing: Theme.spacingSM

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: Theme.spacingSM

                                        // Print stage + layer info
                                        Text {
                                            text: {
                                                var stage = root.monitorVm.selectedPrintStage
                                                if (stage === "heating") return qsTr("加热中...")
                                                if (stage === "mop_first_layer") return qsTr("首层打印中")
                                                if (stage === "cooling") return qsTr("冷却中...")
                                                if (stage) return qsTr("打印中")
                                                return ""
                                            }
                                            color: Theme.accent
                                            font.pixelSize: Theme.fontSizeMD
                                            font.bold: true
                                            visible: root.monitorVm.selectedDeviceStatus === "printing"
                                        }

                                        Text {
                                            text: root.monitorVm.selectedPrintTimeLeft > 0
                                                  ? qsTr("剩余 %1").arg(timePanel.formatTimeLeft(root.monitorVm.selectedPrintTimeLeft))
                                                  : ""
                                            color: Theme.textSecondary
                                            font.pixelSize: Theme.fontSizeSM
                                            visible: root.monitorVm.selectedDeviceStatus === "printing"
                                        }

                                        Text {
                                            text: root.monitorVm.selectedPrintLayer > 0
                                                  ? qsTr("层 %1").arg(root.monitorVm.selectedPrintLayer)
                                                  : ""
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeSM
                                            visible: root.monitorVm.selectedDeviceStatus === "printing"
                                        }

                                        Item { Layout.fillWidth: true }

                                        // Print-control buttons (X2: the six
                                        // hand-drawn Rectangle+MouseArea buttons
                                        // are system CxButtons; semantic styles
                                        // Danger/Primary/Warning/Info from batch 1)
                                        CxButton {
                                            text: qsTr("断开")
                                            compact: true
                                            cxStyle: CxButton.Style.Danger
                                            visible: root.monitorVm.selectedDeviceOnline && root.monitorVm.selectedDeviceStatus !== "printing"
                                            onClicked: {
                                                // Phase 171 (CL-01): confirm before disconnecting.
                                                disconnectConfirm.open()
                                            }
                                        }

                                        // Start print button
                                        CxButton {
                                            text: qsTr("打印")
                                            compact: true
                                            cxStyle: CxButton.Style.Primary
                                            visible: root.monitorVm.selectedDeviceOnline && root.monitorVm.selectedDeviceStatus === "idle"
                                            enabled: root.selectedRow >= 0
                                            onClicked: {
                                                if (Backend.deviceBackendKind === "moonraker") {
                                                    tabBar.currentIndex = 1
                                                    root.monitorVm.requestDeviceFiles()
                                                } else {
                                                    root.monitorVm.startPrint(root.selectedRow, "")
                                                }
                                            }
                                        }

                                        // Pause button
                                        CxButton {
                                            objectName: "monitorPausePrint"
                                            text: qsTr("暂停")
                                            compact: true
                                            cxStyle: CxButton.Style.Warning
                                            visible: root.monitorVm.selectedDeviceStatus === "printing"
                                            enabled: root.selectedRow >= 0
                                            onClicked: root.monitorVm.pausePrint(root.selectedRow)
                                        }

                                        // Resume button
                                        CxButton {
                                            text: qsTr("继续")
                                            compact: true
                                            cxStyle: CxButton.Style.Primary
                                            visible: root.monitorVm.selectedDeviceStatus === "paused"
                                            enabled: root.selectedRow >= 0
                                            onClicked: root.monitorVm.resumePrint(root.selectedRow)
                                        }

                                        // Stop button.
                                        // UI-review fix (2026-12-19): destructive
                                        // stop used to fire immediately; same
                                        // confirm pattern as 断开.
                                        CxButton {
                                            objectName: "monitorStopPrint"
                                            text: qsTr("停止")
                                            compact: true
                                            cxStyle: CxButton.Style.Danger
                                            visible: root.monitorVm.selectedDeviceStatus === "printing" || root.monitorVm.selectedDeviceStatus === "paused"
                                            onClicked: stopPrintConfirm.open()
                                        }

                                    }

                                    // LAN 收尾#1：设备错误横幅（ws err 呈现）。
                                    // UI-review P0 fix: own full-width row.
                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 30
                                        radius: Theme.radiusSM
                                        color: Theme.bgInset
                                        visible: root.monitorVm.selectedDeviceErrorText !== ""
                                        Text {
                                            anchors.centerIn: parent
                                            width: parent.width - 16
                                            text: qsTr("⚠ ") + root.monitorVm.selectedDeviceErrorText
                                            color: Theme.statusError
                                            font.pixelSize: Theme.fontSizeSM
                                            elide: Text.ElideMiddle
                                        }
                                    }

                                    // LAN 收尾#5：详细控制条（moonraker 后端 +
                                    // 已连接时显示：速度四档/舱灯/喷嘴温度预设）。
                                    // UI-review P0 fix: own full-width row.
                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: 6
                                        objectName: "monitorLegacyControls"
                                        visible: root.selectedData.supportsLegacyControls === true
                                                 && root.monitorVm.selectedDeviceOnline

                                        Label {
                                            text: qsTr("速度")
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeXS
                                        }
                                        Repeater {
                                            model: [qsTr("极速"), qsTr("标准"), qsTr("平稳"), qsTr("静音")]
                                            CxButton {
                                                required property string modelData
                                                required property int index
                                                text: modelData
                                                compact: true
                                                Layout.preferredHeight: 26
                                                onClicked: root.monitorVm.setPrintSpeedMode(index)
                                            }
                                        }
                                        Item { Layout.fillWidth: true }
                                        // UI-review fix (2026-12-19): was a
                                        // one-way switch that only ever sent
                                        // setChamberLight(true); reflect the
                                        // VM-reported lamp state as a toggle.
                                        CxButton {
                                            text: qsTr("灯光")
                                            compact: true
                                            selected: root.monitorVm.selectedDeviceChamberLightOn
                                            Layout.preferredHeight: 26
                                            onClicked: root.monitorVm.setChamberLight(!root.monitorVm.selectedDeviceChamberLightOn)
                                        }
                                        CxButton {
                                            text: qsTr("预热 210°")
                                            compact: true
                                            Layout.preferredHeight: 26
                                            onClicked: root.monitorVm.setNozzleTemp(210)
                                        }
                                        CxButton {
                                            text: qsTr("归零")
                                            compact: true
                                            Layout.preferredHeight: 26
                                            onClicked: root.monitorVm.homeLanAxes()
                                        }
                                        CxButton {
                                            text: qsTr("风扇全开")
                                            compact: true
                                            Layout.preferredHeight: 26
                                            onClicked: root.monitorVm.setLanFanSpeed(100)
                                        }
                                        CxButton {
                                            text: qsTr("风扇关")
                                            compact: true
                                            Layout.preferredHeight: 26
                                            onClicked: root.monitorVm.setLanFanSpeed(0)
                                        }
                                    }
                                }

                                function formatTimeLeft(secs) {
                                    if (secs <= 0) return "0s"
                                    var h = Math.floor(secs / 3600)
                                    var m = Math.floor((secs % 3600) / 60)
                                    if (h > 0) return h + "h" + m + "m"
                                    return m + "m" + (secs % 60) + "s"
                                }
                            }

                            // ── Device info cards row ──
                            RowLayout {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                spacing: Theme.spacingLG

                                // Connection type card
                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    radius: Theme.radiusXL
                                    color: Theme.bgPanel
                                    border.width: 1; border.color: Theme.borderSubtle

                                    ColumnLayout {
                                        anchors.fill: parent
                                        anchors.margins: Theme.spacingLG
                                        spacing: Theme.spacingMD

                                        Text {
                                            text: qsTr("连接方式")
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeSM
                                        }
                                        // UI-review fix (2026-12-19): the card
                                        // claimed "MQTT" for every backend;
                                        // Moonraker LAN devices are not MQTT —
                                        // report the actual transport per backend
                                        // kind instead.
                                        Text {
                                            objectName: "monitorTransport"
                                            text: Backend.deviceBackendKind === "moonraker"
                                                  ? (root.monitorVm.selectedDeviceOnline
                                                     ? (root.selectedData.transport || qsTr("不可用"))
                                                     : qsTr("不可用"))
                                                  : (root.monitorVm.mqttConnected
                                                     ? qsTr("MQTT") : qsTr("不可用"))
                                            color: Theme.textPrimary
                                            font.pixelSize: Theme.fontSizeXL
                                            font.bold: true
                                        }
                                        Item { Layout.fillHeight: true }
                                        Text {
                                            text: Backend.deviceBackendKind === "moonraker"
                                                  ? (root.monitorVm.selectedDeviceOnline
                                                     ? (root.selectedData.isBambu ? qsTr("局域网 MQTT 连接") : qsTr("局域网直连"))
                                                     : qsTr("尚未连接"))
                                                  : (root.monitorVm.mqttConnected
                                                     ? qsTr("局域网 MQTT 连接")
                                                     : qsTr("尚未建立 MQTT 连接"))
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeXS
                                        }
                                    }
                                }

                                // Signal card
                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    radius: Theme.radiusXL
                                    color: Theme.bgPanel
                                    border.width: 1; border.color: Theme.borderSubtle

                                    ColumnLayout {
                                        anchors.fill: parent
                                        anchors.margins: Theme.spacingLG
                                        spacing: Theme.spacingMD

                                        Text {
                                            text: qsTr("信号强度")
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeSM
                                        }

                                        Row {
                                            spacing: 4
                                            Repeater {
                                                model: 4
                                                Rectangle {
                                                    required property int index
                                                    width: 6
                                                    height: 8 + index * 4
                                                    radius: Theme.radiusXS
                                                    color: index < root.monitorVm.selectedDeviceSignalStrength
                                                           ? Theme.statusSuccess : Theme.borderSubtle
                                                    anchors.bottom: parent.bottom
                                                }
                                            }
                                        }

                                        Item { Layout.fillHeight: true }

                                        Text {
                                            text: {
                                                var s = root.monitorVm.selectedDeviceSignalStrength
                                                if (s >= 3) return qsTr("信号优秀")
                                                if (s >= 2) return qsTr("信号良好")
                                                if (s >= 1) return qsTr("信号较弱")
                                                return qsTr("无信号")
                                            }
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeXS
                                        }
                                    }
                                }

                                // SN card
                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    radius: Theme.radiusXL
                                    color: Theme.bgPanel
                                    border.width: 1; border.color: Theme.borderSubtle

                                    ColumnLayout {
                                        anchors.fill: parent
                                        anchors.margins: Theme.spacingLG
                                        spacing: Theme.spacingMD

                                        Text {
                                            text: qsTr("序列号")
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeSM
                                        }
                                        Text {
                                            text: root.monitorVm.selectedDeviceSerial || qsTr("不可用")
                                            color: Theme.textPrimary
                                            font.pixelSize: Theme.fontSizeXL
                                            font.bold: true
                                            elide: Text.ElideMiddle
                                            Layout.fillWidth: true
                                        }
                                        Item { Layout.fillHeight: true }
                                        // UI-review fix (2026-12-19): removed the
                                        // hardcoded "固件版本不可用" line — the
                                        // view-model exposes no firmware version,
                                        // so the card claimed a state it cannot
                                        // know instead of simply omitting it.
                                    }
                                }
                            }

                            // ── AMS (Automatic Material System) card ──
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: root.monitorVm.selectedAmsSlotCount > 0 ? 80 : 0
                                radius: Theme.radiusXL
                                color: Theme.bgPanel
                                border.width: 1; border.color: Theme.borderSubtle
                                visible: root.monitorVm.selectedAmsSlotCount > 0
                                clip: true

                                RowLayout {
                                    anchors.fill: parent
                                    anchors.margins: Theme.spacingLG
                                    spacing: Theme.spacingXL

                                    // AMS label. S5 (services-status.md): the
                                    // slot feed is DeviceServiceMock data -- the
                                    // strip must say so explicitly. 零假数据
                                    // 生产契约：moonraker 后端无演示语义，
                                    // 披露仅在调试缝后端显示。
                                    Column {
                                        spacing: 2

                                        Text {
                                            text: qsTr("AMS 耗材")
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeSM
                                        }
                                        Text {
                                            visible: Backend.deviceBackendKind !== "moonraker"
                                            text: qsTr("演示数据")
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeXS
                                        }
                                    }

                                    // AMS slots
                                    Row {
                                        spacing: Theme.spacingSM
                                        Repeater {
                                            model: root.monitorVm.selectedAmsSlotCount

                                            Rectangle {
                                                id: amsSlotRect
                                                required property var modelData
                                                width: 64
                                                height: 48
                                                radius: Theme.radiusMD
                                                color: amsSlotMA.containsMouse ? Theme.bgHover : Theme.bgElevated
                                                border.width: slotData.active ? 2 : 1
                                                border.color: slotData.active ? Theme.accent : Theme.borderSubtle

                                                property var slotData: root.monitorVm.amsSlotAt(modelData)

                                                Column {
                                                    anchors.centerIn: parent
                                                    spacing: 4

                                                    // Color swatch
                                                    Rectangle {
                                                        width: 36
                                                        height: 20
                                                        radius: Theme.radiusSM
                                                        color: amsSlotRect.slotData.color || Theme.borderSubtle
                                                        border.width: 1
                                                        border.color: Theme.borderSubtle
                                                        anchors.horizontalCenter: parent.horizontalCenter

                                                        // Empty indicator
                                                        Text {
                                                            anchors.centerIn: parent
                                                            text: amsSlotRect.slotData.filamentType === "" ? qsTr("空") : ""
                                                            color: Theme.textDisabled
                                                            font.pixelSize: Theme.fontSizeXS
                                                        }
                                                    }

                                                    // Filament type
                                                    Text {
                                                        text: amsSlotRect.slotData.filamentType || "--"
                                                        color: amsSlotRect.slotData.active ? Theme.accent : Theme.textSecondary
                                                        font.pixelSize: Theme.fontSizeXS
                                                        font.bold: amsSlotRect.slotData.active
                                                        anchors.horizontalCenter: parent.horizontalCenter
                                                    }

                                                    // Remaining weight
                                                    Text {
                                                        text: amsSlotRect.slotData.remainingWeight > 0 ? Math.round(amsSlotRect.slotData.remainingWeight) + "g" : ""
                                                        color: Theme.textTertiary
                                                        font.pixelSize: Theme.fontSizeXS
                                                        anchors.horizontalCenter: parent.horizontalCenter
                                                    }
                                                }

                                                // Active indicator
                                                Rectangle {
                                                    visible: amsSlotRect.slotData.active
                                                    width: 6
                                                    height: 6
                                                    radius: Theme.radiusSM
                                                    color: Theme.accent
                                                    anchors.top: parent.top
                                                    anchors.right: parent.right
                                                    anchors.margins: 4
                                                }

                                                MouseArea {
                                                    id: amsSlotMA
                                                    anchors.fill: parent
                                                    hoverEnabled: true
                                                    cursorShape: Qt.PointingHandCursor
                                                    onClicked: root.monitorVm.setActiveAmsSlot(amsSlotRect.modelData)
                                                }
                                            }
                                        }
                                    }

                                    Item { Layout.fillWidth: true }

                                    // Active slot info
                                    Column {
                                        visible: root.monitorVm.selectedAmsSlotCount > 0
                                        spacing: Theme.spacingXXS
                                        Text {
                                            text: qsTr("当前活动")
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeXS
                                        }
                                        Text {
                                            text: {
                                                for (let i = 0; i < root.monitorVm.selectedAmsSlotCount; i++) {
                                                    let slot = root.monitorVm.amsSlotAt(i)
                                                    if (slot.active) {
                                                        return slot.filamentType + " " + qsTr("槽") + (i + 1)
                                                    }
                                                }
                                                return qsTr("未选择")
                                            }
                                            color: Theme.textPrimary
                                            font.pixelSize: Theme.fontSizeMD
                                            font.bold: true
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Tab 1: SD Card (aligns with upstream MediaFilePanel)
                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: 16
                        spacing: 12
                        visible: tabBar.currentIndex === 1

                        // LAN 收尾#4：设备文件管理（moonraker 后端 + 在线时：
                        // 列表/打印/删除；协议 = ws pFileList / Moonraker files API）
                        ColumnLayout {
                            objectName: "sdLanFilesPanel"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            visible: root.sdTabState === "lanFiles"
                            spacing: 8

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                CxButton {
                                    text: qsTr("刷新文件列表")
                                    compact: true
                                    onClicked: root.monitorVm.requestDeviceFiles()
                                }
                                Item { Layout.fillWidth: true }
                            }

                            Connections {
                                target: Backend
                                function onLanDeviceFilesReady(files) {
                                    lanFilesModel.clear()
                                    for (let i = 0; i < files.length; ++i) {
                                        let f = files[i]
                                        lanFilesModel.append({
                                            name: f.name || "",
                                            size: f.size || 0,
                                            path: f.path || ""
                                        })
                                    }
                                }
                            }

                            ListView {
                                id: lanFilesList
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                clip: true
                                spacing: 4
                                model: ListModel { id: lanFilesModel }

                                delegate: Rectangle {
                                    id: deviceFile
                                    required property var model
                                    width: lanFilesList.width
                                    height: 40
                                    radius: Theme.radiusSM
                                    color: fileHover.hovered ? Theme.bgHover : "transparent"

                                    RowLayout {
                                        anchors.fill: parent
                                        anchors.leftMargin: Theme.insetMD
                                        anchors.rightMargin: Theme.insetMD
                                        spacing: 8

                                        ColumnLayout {
                                            spacing: 0
                                            Text {
                                                text: deviceFile.model.name
                                                color: Theme.textPrimary
                                                font.pixelSize: Theme.fontSizeSM
                                                elide: Text.ElideMiddle
                                                Layout.fillWidth: true
                                            }
                                            Text {
                                                text: deviceFile.model.size > 0
                                                      ? (deviceFile.model.size / 1048576).toFixed(1) + " MB"
                                                      : ""
                                                color: Theme.textTertiary
                                                font.pixelSize: Theme.fontSizeXS
                                            }
                                        }
                                        Item { Layout.fillWidth: true }
                                        CxButton {
                                            text: qsTr("打印")
                                            compact: true
                                            onClicked: root.monitorVm.printDeviceFile(deviceFile.model.name)
                                        }
                                        CxButton {
                                            text: qsTr("删除")
                                            compact: true
                                            cxStyle: CxButton.Style.Danger
                                            onClicked: {
                                                deleteDeviceFileConfirm.pendingDeleteFile = deviceFile.model.name
                                                deleteDeviceFileConfirm.open()
                                            }
                                        }
                                    }
                                    HoverHandler { id: fileHover }
                                }

                                Text {
                                    anchors.centerIn: parent
                                    visible: lanFilesModel.count === 0
                                    text: qsTr("点击「刷新文件列表」查看打印机上的文件")
                                    color: Theme.textTertiary
                                    font.pixelSize: Theme.fontSizeSM
                                }
                            }

                        }

                        // SD fallback card.
                        // UI-review fix (2026-12-19): this Item ALWAYS took
                        // Layout.fillHeight — even when the moonraker online
                        // file list was shown, splitting the tab height 50/50
                        // and squeezing the list to half. Gate the whole
                        // fallback item on the same condition as its content so
                        // the online list gets the full tab height.
                        Item {
                            objectName: "sdFallbackCard"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            visible: root.sdTabState === "unsupported"

                            Column {
                                anchors.centerIn: parent
                                width: Math.min(parent.width, 360)
                                spacing: Theme.spacingSM

                                Text {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    text: qsTr("SD 卡文件不可用")
                                    color: Theme.textSecondary
                                    font.pixelSize: Theme.fontSizeLG
                                    font.bold: true
                                }

                                Text {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    width: parent.width
                                    text: qsTr("当前设备连接不支持浏览、导入或删除 SD 卡文件。")
                                    color: Theme.textTertiary
                                    font.pixelSize: Theme.fontSizeMD
                                    horizontalAlignment: Text.AlignHCenter
                                    wrapMode: Text.WordWrap
                                }
                            }
                        }

                        CxEmptyState {
                            objectName: "sdOfflineCard"
                            visible: root.sdTabState === "lanOffline"
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            title: qsTr("设备离线，无法读取文件")
                            message: qsTr("打印机当前不在线或尚未连接。设备重新在线后，点击「刷新文件列表」读取。")
                        }
                    }

                    // Tab 2: Video / Camera（对齐 upstream CameraPopup / MediaPlayCtrl）
                    Item {
                        visible: tabBar.currentIndex === 2
                        anchors.fill: parent

                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: Theme.spacingXL
                            spacing: Theme.spacingLG

                            // ── Camera preview area ──
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                radius: Theme.radiusXL
                                color: Theme.bgPanel
                                border.width: 1; border.color: Theme.borderSubtle

                                ColumnLayout {
                                    anchors.fill: parent
                                    anchors.margins: Theme.spacingLG
                                    spacing: Theme.spacingMD

                                    // Video viewport — live RTSP frames + mock placeholder
                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.fillHeight: true
                                        radius: Theme.radiusMD
                                        color: Theme.bgBase
                                        border.width: 1; border.color: Theme.bgCard
                                        clip: true

                                        // ── v2.6 CAM-03: 实时 RTSP 视频帧 ──
                                        // 仅当 streaming 且帧 token > 0（已收到至少一帧）时显示
                                        // source 带 cache-buster（frameToken），每帧重新拉取
                                        Image {
                                            id: liveVideo
                                            anchors.fill: parent
                                            fillMode: Image.PreserveAspectCrop
                                            smooth: true
                                            visible: root.monitorVm.cameraStreamStatus === 3
                                                     && root.monitorVm.cameraFrameToken > 0
                                            // image://camera/live?<token> — token 变化触发重新加载
                                            source: visible
                                                    ? "image://camera/live?" + root.monitorVm.cameraFrameToken
                                                    : ""
                                            asynchronous: true
                                            cache: false

                                            // 加载状态指示器（对齐上游 MediaPlayCtrl 加载动画）
                                            Rectangle {
                                                anchors.centerIn: parent
                                                width: 40; height: 40; radius: Theme.radiusHero
                                                color: Theme.overlayDim
                                                visible: liveVideo.status === Image.Loading
                                                Text {
                                                    anchors.centerIn: parent
                                                    text: "\u21BB"
                                                    color: Theme.textOnAccent
                                                    font.pixelSize: Theme.fontSizeXXL
                                                    RotationAnimation on rotation {
                                                        from: 0; to: 360
                                                        duration: 1000
                                                        loops: Animation.Infinite
                                                        running: liveVideo.status === Image.Loading
                                                    }
                                                }
                                            }
                                        }

                                        // ── Mock placeholder（无设备 / 连接中 / 错误） ──
                                        Column {
                                            anchors.centerIn: parent
                                            spacing: 12
                                            visible: liveVideo.visible === false

                                            // Stream status icon (monitor-8:
                                            // emoji swapped for the upstream
                                            // empty illustration; the state
                                            // text below carries the meaning)
                                            Image {
                                                anchors.horizontalCenter: parent.horizontalCenter
                                                width: 80; height: 77
                                                source: "qrc:/qml/assets/monitor_status_empty.svg"
                                                fillMode: Image.PreserveAspectFit
                                                smooth: true
                                                opacity: 0.5
                                            }

                                            // Status text
                                            Text {
                                                text: {
                                                    var s = root.monitorVm.cameraStreamStatus
                                                    if (s === 0) return qsTr("摄像头未连接")
                                                    if (s === 1) return qsTr("正在连接...")
                                                    if (s === 2) return qsTr("已连接，等待视频流")
                                                    if (s === 3) return qsTr("视频流传输中，等待首帧...")
                                                    return qsTr("连接失败")
                                                }
                                                color: Theme.textSecondary
                                                font.pixelSize: Theme.fontSizeLG
                                                horizontalAlignment: Text.AlignHCenter
                                            }

                                            // Error message
                                            Text {
                                                text: root.monitorVm.cameraErrorMessage
                                                color: Theme.statusError
                                                font.pixelSize: Theme.fontSizeSM
                                                horizontalAlignment: Text.AlignHCenter
                                                visible: root.monitorVm.cameraErrorMessage !== ""
                                            }
                                        }

                                        // Recording indicator overlay (对齐 upstream CameraRecordingStatus)
                                        Rectangle {
                                            anchors.top: parent.top
                                            anchors.right: parent.right
                                            anchors.margins: 8
                                            width: recordingLabel.implicitWidth + 16
                                            height: 24
                                            radius: Theme.radiusXL
                                            color: root.monitorVm.cameraRecordingStatus >= 3
                                                    ? Theme.monitorRecordingBadge : "transparent"
                                            visible: root.monitorVm.cameraRecordingStatus >= 3

                                            RowLayout {
                                                anchors.centerIn: parent
                                                spacing: 4
                                                Rectangle { Layout.preferredWidth: 8; Layout.preferredHeight: 8; radius: Theme.radiusSM; color: Theme.statusError }
                                                Text {
                                                    id: recordingLabel
                                                    text: qsTr("REC")
                                                    color: Theme.textOnAccent
                                                    font.pixelSize: Theme.fontSizeSM
                                                    font.bold: true
                                                }
                                            }
                                        }

                                        // Timelapse indicator (对齐 upstream CameraTimelapseStatus)
                                        Rectangle {
                                            anchors.top: parent.top
                                            anchors.left: parent.left
                                            anchors.margins: 8
                                            width: timelapseLabel.implicitWidth + 16
                                            height: 24
                                            radius: Theme.radiusXL
                                            color: root.monitorVm.cameraTimelapseStatus >= 3
                                                    ? Theme.monitorTimelapseBadge : "transparent"
                                            visible: root.monitorVm.cameraTimelapseStatus >= 3

                                            RowLayout {
                                                anchors.centerIn: parent
                                                spacing: 4
                                                Text {
                                                    text: "\u{1F4F8}"
                                                    font.pixelSize: Theme.fontSizeSM
                                                }
                                                Text {
                                                    id: timelapseLabel
                                                    text: qsTr("延时摄影")
                                                    color: Theme.textOnAccent
                                                    font.pixelSize: Theme.fontSizeSM
                                                    font.bold: true
                                                }
                                            }
                                        }
                                    }

                                    // ── Camera control toolbar (对齐 upstream CameraPopup controls) ──
                                    // X2: hand-drawn buttons → system CxButtons
                                    // with state-driven styles.
                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: Theme.spacingSM

                                        // Start / Disconnect / Retry stream
                                        CxButton {
                                            text: root.monitorVm.cameraStreamStatus === 4
                                                  ? qsTr("重试")
                                                  : (root.monitorVm.cameraStreamStatus === 0
                                                     ? qsTr("连接") : qsTr("断开"))
                                            compact: true
                                            cxStyle: (root.monitorVm.cameraStreamStatus === 0
                                                      || root.monitorVm.cameraStreamStatus === 4)
                                                     ? CxButton.Style.Primary : CxButton.Style.Secondary
                                            onClicked: {
                                                if (root.monitorVm.cameraStreamStatus === 4)
                                                    root.monitorVm.retryCameraConnection()
                                                else if (root.monitorVm.cameraStreamStatus === 0)
                                                    root.monitorVm.startCameraStream()
                                                else
                                                    root.monitorVm.stopCameraStream()
                                            }
                                        }

                                        // Toggle recording
                                        CxButton {
                                            text: root.monitorVm.cameraRecordingStatus >= 3
                                                  ? qsTr("停止录像") : qsTr("录像")
                                            compact: true
                                            cxStyle: root.monitorVm.cameraRecordingStatus >= 3
                                                     ? CxButton.Style.Danger : CxButton.Style.Primary
                                            visible: root.monitorVm.cameraStreamStatus === 3
                                            onClicked: root.monitorVm.toggleCameraRecording()
                                        }

                                        // Toggle timelapse
                                        CxButton {
                                            text: root.monitorVm.cameraTimelapseStatus >= 3
                                                  ? qsTr("停止延时") : qsTr("延时摄影")
                                            compact: true
                                            cxStyle: root.monitorVm.cameraTimelapseStatus >= 3
                                                     ? CxButton.Style.Warning : CxButton.Style.Info
                                            visible: root.monitorVm.cameraStreamStatus === 3
                                            onClicked: root.monitorVm.toggleCameraTimelapse()
                                        }

                                        Item { Layout.fillWidth: true }

                                        // Switch camera
                                        CxButton {
                                            text: qsTr("切换")
                                            compact: true
                                            cxStyle: CxButton.Style.Secondary
                                            visible: root.monitorVm.cameraStreamStatus === 3
                                            onClicked: root.monitorVm.switchCameraView()
                                        }

                                        // Screenshot.
                                        // UI-review fix (2026-12-19): was an
                                        // emoji-only label with no accessible
                                        // name; a text label reads correctly in
                                        // screen readers and every locale.
                                        CxButton {
                                            text: qsTr("截图")
                                            compact: true
                                            cxStyle: CxButton.Style.Secondary
                                            visible: root.monitorVm.cameraStreamStatus === 3
                                            onClicked: root.monitorVm.takeCameraScreenshot()
                                        }
                                    }

                                    // ── Resolution + URL settings (对齐 upstream CameraPopup resolution switch) ──
                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: Theme.spacingMD

                                        Text {
                                            text: qsTr("分辨率:")
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeSM
                                        }
                                        Row {
                                            spacing: 4
                                            // X2: hand-drawn pills → CxButton Segments.
                                            Repeater {
                                                model: ["720P", "1080P"]
                                                CxButton {
                                                    required property var modelData
                                                    required property int index
                                                    width: 52
                                                    compact: true
                                                    cxStyle: CxButton.Style.Segment
                                                    selected: index === root.monitorVm.cameraResolution
                                                    text: modelData
                                                    onClicked: root.monitorVm.setCameraResolution(index)
                                                }
                                            }
                                        }

                                        Item { Layout.fillWidth: true }

                                        Text {
                                            text: qsTr("URL:")
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeSM
                                        }
                                        CxTextField {
                                            // UI-review fix (2026-12-19): was
                                            // 180x22 — too narrow for real rtsp
                                            // URLs and shorter than the standard
                                            // control height.
                                            Layout.preferredWidth: 260
                                            Layout.preferredHeight: Theme.controlHeightSM
                                            text: root.monitorVm.cameraUrl
                                            placeholderText: "rtsp://..."
                                            font.pixelSize: Theme.fontSizeSM
                                            onEditingFinished: root.monitorVm.setCameraUrl(text)
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Tab 3: Update / firmware (monitor-4, upstream
                    // Monitor.cpp:188-199 adds the UpgradePanel page). The Qt6
                    // side has no firmware channel yet, so the page is an
                    // honestly disabled placeholder.
                    Item {
                        visible: tabBar.currentIndex === 3
                        anchors.fill: parent

                        Column {
                            anchors.centerIn: parent
                            spacing: Theme.spacingMD

                            Image {
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: 48; height: 48
                                source: "qrc:/qml/assets/icons/box.svg"
                                opacity: 0.5
                            }

                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: qsTr("固件更新暂不可用")
                                color: Theme.textSecondary
                                font.pixelSize: Theme.fontSizeLG
                                font.bold: true
                            }

                            Text {
                                anchors.horizontalCenter: parent.horizontalCenter
                                text: qsTr("固件升级通道尚未迁移，当前设备不支持在线更新。")
                                color: Theme.textTertiary
                                font.pixelSize: Theme.fontSizeMD
                            }
                        }
                    }

                    // Tab 4: HMS（对齐上游 HMSPanel / DeviceManager hms_list）
                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: Theme.spacingXL
                        spacing: Theme.spacingLG
                        visible: tabBar.currentIndex === 4

                        // Header row
                        RowLayout {
                            Layout.fillWidth: true
                            Text { text: qsTr("设备健康监控 (HMS)"); color: Theme.textPrimary; font.pixelSize: Theme.fontSizeLG; font.bold: true }
                            Item { Layout.fillWidth: true }
                            Text {
                                text: root.monitorVm.selectedUnreadHmsCount > 0
                                      ? qsTr("%1 条未读").arg(root.monitorVm.selectedUnreadHmsCount)
                                      : qsTr("暂无告警")
                                color: root.monitorVm.selectedUnreadHmsCount > 0 ? Theme.statusWarning : Theme.textTertiary
                                font.pixelSize: Theme.fontSizeSM
                            }
                        }

                        // HMS item count
                        Text {
                            Layout.fillWidth: true
                            text: qsTr("共 %1 条记录").arg(root.monitorVm.selectedHmsCount)
                            color: Theme.textDisabled
                            font.pixelSize: Theme.fontSizeXS
                        }

                        Rectangle { Layout.fillWidth: true; Layout.preferredHeight: 1; color: Theme.borderSubtle }

                        // HMS list
                        ScrollView {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            ScrollBar.vertical.policy: ScrollBar.AsNeeded

                            Column {
                                width: parent.width
                                spacing: 6

                                Repeater {
                                    model: root.monitorVm.selectedHmsCount

                                    delegate: Rectangle {
                                        id: hmsRow
                                        required property int index
                                        width: parent.width - 4
                                        height: 64
                                        radius: Theme.radiusLG
                                        color: hmsData.alreadyRead ? Theme.bgElevated : Theme.bgPanel
                                        border.width: 1
                                        border.color: {
                                            if (hmsData.msgLevel === 1) return Theme.statusError
                                            if (hmsData.msgLevel === 2) return Theme.statusWarning
                                            if (hmsData.msgLevel === 3) return Theme.statusWarning
                                            return Theme.accent
                                        }
                                        opacity: hmsData.alreadyRead ? 0.3 : 1.0

                                        property var hmsData: root.monitorVm.hmsAt(index)

                                        RowLayout {
                                            anchors.fill: parent
                                            anchors.leftMargin: Theme.spacingLG
                                            anchors.rightMargin: Theme.spacingLG
                                            spacing: Theme.spacingMD

                                            // Severity icon
                                            Rectangle {
                                                Layout.preferredWidth: 32; Layout.preferredHeight: 32; radius: Theme.radiusMD
                                                color: {
                                                    if (hmsRow.hmsData.msgLevel === 1) return Theme.bgPanel
                                                    if (hmsRow.hmsData.msgLevel === 2) return Theme.bgPanel
                                                    if (hmsRow.hmsData.msgLevel === 3) return Theme.bgWarningSubtle
                                                    return Theme.bgPanel
                                                }
                                                Text {
                                                    anchors.centerIn: parent
                                                    text: {
                                                        if (hmsRow.hmsData.msgLevel === 1) return "\u{1F6A8}"
                                                        if (hmsRow.hmsData.msgLevel === 2) return "\u26A0"
                                                        if (hmsRow.hmsData.msgLevel === 3) return "\u26A0"
                                                        return "\u2139"
                                                    }
                                                    font.pixelSize: Theme.fontSizeXL
                                                    color: {
                                                        if (hmsRow.hmsData.msgLevel === 1) return Theme.statusError
                                                        if (hmsRow.hmsData.msgLevel === 2) return Theme.statusWarning
                                                        if (hmsRow.hmsData.msgLevel === 3) return Theme.statusWarning
                                                        return Theme.accent
                                                    }
                                                }
                                            }

                                            // Message content
                                            Column {
                                                Layout.fillWidth: true
                                                spacing: Theme.spacingXS

                                                Row {
                                                    spacing: Theme.spacingSM
                                                    Rectangle {
                                                        width: levelBadge.implicitWidth + 10; height: 16; radius: Theme.radiusLG
                                                        color: {
                                                            if (hmsRow.hmsData.msgLevel === 1) return Theme.bgPanel
                                                            if (hmsRow.hmsData.msgLevel === 2) return Theme.bgPanel
                                                            if (hmsRow.hmsData.msgLevel === 3) return Theme.bgWarningSubtle
                                                            return Theme.bgPanel
                                                        }
                                                        Text {
                                                            id: levelBadge
                                                            anchors.centerIn: parent
                                                            text: {
                                                                if (hmsRow.hmsData.msgLevel === 1) return qsTr("严重")
                                                                if (hmsRow.hmsData.msgLevel === 2) return qsTr("警告")
                                                                if (hmsRow.hmsData.msgLevel === 3) return qsTr("一般")
                                                                return qsTr("信息")
                                                            }
                                                            color: {
                                                                if (hmsRow.hmsData.msgLevel === 1) return Theme.statusError
                                                                if (hmsRow.hmsData.msgLevel === 2) return Theme.statusWarning
                                                                if (hmsRow.hmsData.msgLevel === 3) return Theme.statusWarning
                                                                return Theme.accent
                                                            }
                                                            font.pixelSize: Theme.fontSizeXS
                                                            font.bold: true
                                                        }
                                                    }

                                                    Rectangle {
                                                        width: 6; height: 6; radius: Theme.radiusSM
                                                        visible: !hmsRow.hmsData.alreadyRead
                                                        color: Theme.accent
                                                        anchors.verticalCenter: parent.verticalCenter
                                                    }

                                                    Text {
                                                        visible: hmsRow.hmsData.msgCode > 0
                                                        text: "#" + hmsRow.hmsData.msgCode
                                                        color: Theme.textDisabled
                                                        font.pixelSize: Theme.fontSizeXS
                                                        anchors.verticalCenter: parent.verticalCenter
                                                    }
                                                }

                                                Text {
                                                    Layout.fillWidth: true
                                                    text: hmsRow.hmsData.message || ""
                                                    color: Theme.textPrimary
                                                    font.pixelSize: Theme.fontSizeSM
                                                    wrapMode: Text.Wrap
                                                    maximumLineCount: 2
                                                    elide: Text.ElideRight
                                                }
                                            }

                                            Item { Layout.fillWidth: true }

                                            Text {
                                                text: {
                                                    if (hmsRow.hmsData.moduleId === 0) return qsTr("喷头")
                                                    if (hmsRow.hmsData.moduleId === 1) return qsTr("热床")
                                                    if (hmsRow.hmsData.moduleId === 2) return qsTr("挤出机")
                                                    return qsTr("其他")
                                                }
                                                color: Theme.textDisabled
                                                font.pixelSize: Theme.fontSizeXS
                                            }
                                        }

                                        MouseArea {
                                            anchors.fill: parent
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: root.monitorVm.markHmsRead(hmsRow.index)
                                        }
                                    }
                                }

                                // Empty state (monitor-8: emoji replaced by
                                // the upstream empty illustration)
                                Column {
                                    width: parent.width
                                    visible: root.monitorVm.selectedHmsCount === 0
                                    spacing: 8
                                    anchors.horizontalCenter: parent.horizontalCenter

                                    Image {
                                        anchors.horizontalCenter: parent.horizontalCenter
                                        width: 72; height: 69
                                        source: "qrc:/qml/assets/monitor_status_empty.svg"
                                        fillMode: Image.PreserveAspectFit
                                        smooth: true
                                        opacity: 0.5
                                    }
                                    Text {
                                        text: qsTr("设备运行正常，暂无告警")
                                        color: Theme.textTertiary
                                        font.pixelSize: Theme.fontSizeMD
                                        horizontalAlignment: Text.AlignHCenter
                                    }
                                }
                            }
                        }

                        // Clear all button. Width is content+padding (matches
                        // the refresh button above). X2: hand-drawn → CxButton
                        // Secondary (the hover ternary previously sat on
                        // `width`, collapsing the button to 0px wide -- the
                        // CxButton implicit sizing kills that class of bug).
                        CxButton {
                            Layout.alignment: Qt.AlignRight
                            visible: root.monitorVm.selectedHmsCount > 0
                            text: qsTr("全部标为已读")
                            compact: true
                            cxStyle: CxButton.Style.Secondary
                            onClicked: {
                                for (let i = 0; i < root.monitorVm.selectedHmsCount; ++i)
                                    root.monitorVm.markHmsRead(i)
                            }
                        }
                    }

                    // Tab 5: WebUI 控制台 (feature/monitor-embedded-webui, AJ).
                    // Embedded printer WebUI for the selected LAN device. The
                    // QtWebEngine view lives in panels/MonitorWebUiPanel.qml
                    // and is reached ONLY through this source-URL Loader (the
                    // ModelLibraryPanel pattern): tab not selected, WebEngine
                    // disabled/unavailable or URL invalid ⇒ the Loader stays
                    // inactive, Chromium is never loaded (offscreen CTest
                    // included), and the fallback card below states it.
                    Item {
                        id: webUiTab
                        objectName: "monitorWebUiTab"
                        anchors.fill: parent
                        visible: tabBar.currentIndex === 5

                        // Typed accessor (the panel is an OWzx module type, so
                        // qmlcachegen/qmllint resolve its members) — lets the
                        // chrome below drive panel API without Loader.item
                        // dynamic lookups.
                        readonly property MonitorWebUiPanel webUiPanel:
                            webUiLoader.status === Loader.Ready
                                ? webUiLoader.item as MonitorWebUiPanel : null

                        ColumnLayout {
                            anchors.fill: parent
                            spacing: Theme.spacingSM

                            // ── Console chrome: 后退 / 刷新 / address bar / 默认 / 外部浏览器 ──
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Theme.spacingSM

                                CxButton {
                                    compact: true
                                    text: qsTr("后退")
                                    cxStyle: CxButton.Style.Secondary
                                    enabled: webUiTab.webUiPanel !== null
                                             && webUiTab.webUiPanel.canGoBack
                                    onClicked: if (webUiTab.webUiPanel)
                                                   webUiTab.webUiPanel.goBackPage()
                                }
                                CxButton {
                                    compact: true
                                    text: qsTr("刷新")
                                    cxStyle: CxButton.Style.Secondary
                                    onClicked: if (webUiTab.webUiPanel)
                                                   webUiTab.webUiPanel.reloadPage()
                                }

                                // Editable address bar. It mirrors the console
                                // state (the raw draft while editing, else the
                                // effective URL — the device default
                                // http://<ip> or the last committed edit:
                                // :4408 Creality Fluidd, :7125 Moonraker,
                                // :5000 OctoPrint …). The mirror runs through
                                // a Binding paused while the field has focus —
                                // user typing writes `text` imperatively and
                                // would otherwise break a declarative binding,
                                // leaving the bar stale after 默认/device
                                // switches.
                                TextField {
                                    id: webUiAddressField
                                    objectName: "monitorWebUiAddressField"
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: Theme.controlHeightSM
                                    placeholderText: qsTr("打印机 WebUI 地址（http:// 或 https://）")
                                    color: root.webUiAddressDraft === ""
                                           || root.webUiUrlValid
                                           ? Theme.textPrimary : Theme.statusError
                                    selectByMouse: true
                                    font.pixelSize: Theme.fontSizeMD
                                    background: Rectangle {
                                        radius: Theme.radiusMD
                                        color: Theme.bgPanel
                                        border.width: 1
                                        border.color: webUiAddressField.activeFocus
                                                      ? Theme.accent : Theme.borderSubtle
                                    }
                                    onTextEdited: root.webUiAddressDraft = text
                                    onAccepted: {
                                        root.webUiAddressDraft = text
                                        if (webUiTab.webUiPanel)
                                            webUiTab.webUiPanel.reloadPage()
                                    }

                                    Binding {
                                        target: webUiAddressField
                                        property: "text"
                                        value: root.webUiAddressDraft !== ""
                                               ? root.webUiAddressDraft
                                               : root.webUiUrl
                                        when: !webUiAddressField.activeFocus
                                    }
                                }

                                // Escape hatch from a mid-edit draft back to
                                // the device default URL.
                                CxButton {
                                    compact: true
                                    visible: root.webUiAddressDraft !== ""
                                    text: qsTr("默认")
                                    cxStyle: CxButton.Style.Secondary
                                    onClicked: root.webUiAddressDraft = ""
                                }

                                CxButton {
                                    compact: true
                                    text: qsTr("在外部浏览器中打开")
                                    enabled: root.webUiUrlValid
                                    cxStyle: CxButton.Style.Secondary
                                    onClicked: Qt.openUrlExternally(root.webUiUrl)
                                }
                            }

                            // ── Console body ──
                            Item {
                                Layout.fillWidth: true
                                Layout.fillHeight: true

                                Loader {
                                    id: webUiLoader
                                    objectName: "monitorWebUiLoader"
                                    anchors.fill: parent
                                    // The exact ModelLibraryPanel gate: only the
                                    // explicit tab selection + a real WebEngine +
                                    // a validated http(s):// URL reach Chromium.
                                    // Deactivating destroys the view, so leaving
                                    // the tab unloads the page — Chromium lives
                                    // strictly on demand.
                                    active: tabBar.currentIndex === 5
                                            && Backend.webEngineEnabled
                                            && root.webUiUrlValid
                                            && root.monitorVm !== null
                                    source: Qt.resolvedUrl(
                                                "../panels/MonitorWebUiPanel.qml")
                                    onStatusChanged: {
                                        if (status === Loader.Error)
                                            console.warn(
                                                "[MonitorPage] WebUI console:"
                                                + " QtWebEngine view unavailable"
                                                + " (runtime import failed)")
                                    }
                                    onLoaded: webUiTab.webUiPanel.targetUrl
                                              = root.webUiUrl
                                }

                                // targetUrl stays declaratively coupled to the
                                // effective URL (address-bar edits, device
                                // switches); the panel navigates on change.
                                // Stringly target/property — no dynamic member
                                // access, no binding when the item is gone.
                                Binding {
                                    target: webUiLoader.item
                                    property: "targetUrl"
                                    value: root.webUiUrl
                                    when: webUiLoader.status === Loader.Ready
                                }

                                // ── Honest fallback card: no valid URL, no
                                // WebEngine (build flag / env / runtime import
                                // failure ⇒ Loader.Error) — never a fake page.
                                ColumnLayout {
                                    anchors.centerIn: parent
                                    width: Math.min(parent.width - 48, 460)
                                    spacing: Theme.spacingMD
                                    visible: !root.webUiUrlValid
                                             || !Backend.webEngineEnabled
                                             || webUiLoader.status === Loader.Error

                                    Image {
                                        Layout.alignment: Qt.AlignHCenter
                                        Layout.preferredWidth: 48; Layout.preferredHeight: 48
                                        source: "qrc:/qml/assets/icons/box.svg"
                                        fillMode: Image.PreserveAspectFit
                                        smooth: true
                                        opacity: 0.5
                                    }

                                    Text {
                                        Layout.alignment: Qt.AlignHCenter
                                        Layout.maximumWidth: parent.width
                                        // Honest state text: which precondition failed.
                                        text: {
                                            if (!Backend.webEngineEnabled
                                                    || webUiLoader.status === Loader.Error)
                                                return qsTr("内置浏览器组件不可用，无法在应用内打开打印机 WebUI")
                                            if (root.monitorVm !== null
                                                    && root.monitorVm.selectedDeviceName === "")
                                                return qsTr("请先选择一台局域网设备")
                                            if (root.webUiAddressDraft.trim() !== "")
                                                return qsTr("地址无效 — 仅支持 http:// 或 https://")
                                            return qsTr("当前设备没有可用的 WebUI 地址")
                                        }
                                        color: Theme.textSecondary
                                        font.pixelSize: Theme.fontSizeLG
                                        font.bold: true
                                        horizontalAlignment: Text.AlignHCenter
                                        wrapMode: Text.Wrap
                                    }

                                    // The URL stays copyable when only the
                                    // embedded view is unavailable.
                                    Text {
                                        Layout.alignment: Qt.AlignHCenter
                                        Layout.maximumWidth: parent.width
                                        visible: root.webUiUrlValid
                                        text: root.webUiUrl
                                        color: Theme.textTertiary
                                        font.family: Theme.fontMono
                                        font.pixelSize: Theme.fontSizeSM
                                        horizontalAlignment: Text.AlignHCenter
                                        wrapMode: Text.WrapAnywhere
                                    }

                                    CxButton {
                                        Layout.alignment: Qt.AlignHCenter
                                        enabled: root.webUiUrlValid
                                        text: qsTr("在外部浏览器中打开")
                                        cxStyle: CxButton.Style.Primary
                                        onClicked: Qt.openUrlExternally(root.webUiUrl)
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    }


// 收尾#7：LAN 设备重命名对话框（内联）。
// UI-review fix (2026-12-19): bare Dialog + TextField -> CxDialog +
// CxTextField (themed chrome, centered by default); 确定 is disabled on an
// empty/whitespace-only name instead of writing "" into the device list;
// the draft is reset from the current name on every open.
CxDialog {
    id: lanRenameDialog
    objectName: "lanRenameDialog"
    modal: true
    dialogTitle: qsTr("重命名设备")

    function commitRename() {
        var trimmed = lanRenameInput.text.trim()
        if (trimmed.length === 0 || !root.monitorVm)
            return
        root.monitorVm.renameLanDevice(root.monitorVm.selectedDeviceIndex, trimmed)
        lanRenameDialog.accept()
    }

    ColumnLayout {
        spacing: 8
        CxTextField {
            id: lanRenameInput
            objectName: "lanRenameInput"
            Layout.preferredWidth: 260
            placeholderText: qsTr("输入新名称")
            onAccepted: lanRenameDialog.commitRename()
        }
        RowLayout {
            Layout.alignment: Qt.AlignRight
            spacing: 8
            CxButton {
                text: qsTr("取消")
                cxStyle: CxButton.Style.Secondary
                onClicked: lanRenameDialog.close()
            }
            CxButton {
                objectName: "lanRenameConfirm"
                text: qsTr("确定")
                cxStyle: CxButton.Style.Primary
                enabled: lanRenameInput.text.trim().length > 0
                onClicked: lanRenameDialog.commitRename()
            }
        }
    }
    onOpened: {
        lanRenameInput.text = root.monitorVm ? root.monitorVm.selectedDeviceName : ""
        lanRenameInput.forceActiveFocus()
        lanRenameInput.selectAll()
    }
}
}
