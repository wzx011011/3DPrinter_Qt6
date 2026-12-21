import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// v2.7 P2-A: Bambu LAN access code input dialog.
// Opened before connecting to a printer that has no access code set.
//
// X2 (audit 2026-10-10 ④): the bare Dialog with self-drawn chrome joins
// CxDialog -- the app's single dialog-chrome contract (header, 1px
// separator, ✕ close, Esc policy, Overlay centering) replaces the private
// background/hand-rolled centering, exactly like the other migrated
// dialogs. The two-line header (icon + title + subtitle) maps to the
// CxDialog titleIcon/dialogTitle header plus a content subtitle row.
CxDialog {
    id: root

    property string deviceIp: ""        // 预填 IP（从设备列表传入）
    property string deviceName: ""      // 设备名（显示用）

    // UI-review fix (2026-12-19, P2): stale input from the previous session
    // (name / access code) persisted across reopens. The port field re-seeds
    // from the same expression as its declaration (a bare "" would both
    // break its binding and hide the default port).
    onOpened: {
        if (manualAddMode) {
            ipField.clear()
            root.mqttPort = 0
        }
        nameField.text = ""
        accessCodeField.text = ""
        portField.text = (root.mqttPort > 0 ? root.mqttPort : root.defaultPort).toString()
        if (root.manualAddMode)
            nameField.forceActiveFocus()
        else if (ipField.text.trim().length === 0)
            ipField.forceActiveFocus()
        else
            accessCodeField.forceActiveFocus()
    }
    property string accessCode: ""      // 用户输入的 access code（结果）
    property int mqttPort: 0            // 连接端口（0 = 未选择，展示 defaultPort）
    property bool accepted_: false      // 是否确认连接
    // monitor-6: manual-add form mode (name / IP / access code) opened from
    // the MonitorPage "+ 手动添加" entry.
    property bool manualAddMode: false
    // 多品牌解锁：moonraker 后端的手动添加 = 真实局域网打印机表单——
    // 端口默认 7125（Moonraker API），访问码降为可选 API Key。
    readonly property bool lanManualAdd: manualAddMode
                                          && Backend.deviceBackendKind === "moonraker"
    readonly property int defaultPort: lanManualAdd ? 7125 : 8883
    // 多品牌：LAN 手动添加访问码可选（Moonraker 默认无鉴权）；
    // Bambu/mock 路径仍要求访问码。
    readonly property bool canSubmit: ipField.text.trim().length > 0 &&
                                      (root.lanManualAdd ||
                                       accessCodeField.text.trim().length > 0) &&
                                      (!root.manualAddMode || nameField.text.trim().length > 0)

    function submit() {
        if (!canSubmit)
            return
        root.accessCode = accessCodeField.text.trim()
        root.mqttPort = parseInt(portField.text) || root.defaultPort
        root.accepted_ = true
        if (root.manualAddMode) {
            root.manualAddRequested(nameField.text.trim(), ipField.text.trim(),
                                    root.accessCode, root.mqttPort)
        } else {
            root.connectRequested(ipField.text.trim(), root.accessCode, root.mqttPort)
        }
        root.accept()
    }

    signal connectRequested(string ip, string accessCode, int port)
    signal manualAddRequested(string name, string ip, string accessCode, int port)

    dialogTitle: {
        if (root.manualAddMode) return qsTr("手动添加设备")
        if (deviceName.length > 0) return qsTr("连接到 %1").arg(deviceName)
        return qsTr("连接 Bambu 打印机")
    }
    titleIcon: "\u{1F5A5}\u{FE0F}"

    width: 420
    // manual mode carries one extra field row; +20 over the old 420/360 to fit
    // the persistent two-line hint below the access code field (upstream
    // ConnectPrinter.cpp:53-59). +44 = the CxDialog header (the former
    // in-content title row moved into it).
    height: manualAddMode ? 470 : 410

    contentItem: ColumnLayout {
        width: root.width - 32
        spacing: Theme.spacingMD

        // Subtitle line (the former in-content title block's second row;
        // the title itself lives in the CxDialog header now)
        Text {
            Layout.fillWidth: true
            text: root.lanManualAdd
                  ? qsTr("输入设备名称与局域网地址（可含端口，支持粘贴 http://IP:7125），加入后立即探测设备")
                  : root.manualAddMode
                        ? qsTr("输入设备名称、IP 与局域网访问码以加入设备列表")
                        : qsTr("输入局域网访问码以建立 MQTT 连接")
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.WordWrap
        }

        // monitor-6: device name (manual add only)
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingSM
            visible: root.manualAddMode
            Text {
                text: qsTr("设备名称")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
            }
            CxTextField {
                id: nameField
                Layout.fillWidth: true
                // 多品牌：LAN 手动添加以机型命名（Voron / Qidi / Sovol / K1C…）
                placeholderText: root.lanManualAdd ? qsTr("如 Voron 2.4 / K1C")
                                                   : qsTr("例如：工作室 X1C")
                selectByMouse: true
                onAccepted: root.submit()
            }
        }

        // IP 输入
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingSM
            Text {
                text: qsTr("打印机 IP 地址")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
            }
            CxTextField {
                id: ipField
                Layout.fillWidth: true
                readOnly: !root.manualAddMode && root.deviceIp.length > 0
                text: root.deviceIp
                // 多品牌：LAN 手动添加接受 host:port 与完整 URL（服务端解析）
                placeholderText: root.lanManualAdd
                                     ? qsTr("如 192.168.1.50 或 192.168.1.50:7125")
                                     : "192.168.1.100"
                selectByMouse: true
                onAccepted: root.submit()
            }
        }

        // Access code 输入
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingSM
            Text {
                text: root.lanManualAdd ? qsTr("访问码 / API Key（可选）")
                                        : qsTr("局域网访问码")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
            }
            CxTextField {
                id: accessCodeField
                Layout.fillWidth: true
                // 占位符不含「>」：zh_CN.ts:175 对旧占位符的翻译把 XML 实体
                // 双重转义成字面 “&gt;”（qsTr 返回译文即带出），且 .ts 不归本
                // 单元所有——改写源串避开该字符后旧条目失配失效。
                placeholderText: root.lanManualAdd
                                     ? qsTr("仅当设备开启 API Key 限流时填写")
                                     : qsTr("请输入访问码")
                selectByMouse: true
                // 上游 ConnectPrinter.cpp:36 SetMaxLength(10)；LAN 多品牌
                // API Key 更长（Moonraker 32 位 hex），上限放宽到 64。
                validator: RegularExpressionValidator {
                    regularExpression: root.lanManualAdd
                                           ? /[A-Za-z0-9\-_ ]{0,64}/
                                           : /[A-Za-z0-9 ]{0,10}/
                }
                onAccepted: root.submit()
            }
            // 上游常驻两行提示（ConnectPrinter.cpp:53-59 “Settings > Network >
            // Access code” 两行 StaticText）；路径分隔用「→」规避 &gt; 转义链
            Text {
                Layout.fillWidth: true
                text: root.lanManualAdd
                          ? qsTr("Klipper / Moonraker 设备默认无需访问码，端口缺省 7125")
                          : qsTr("可在打印机屏幕上找到访问码：\n设置 → 网络 → 局域网访问码")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
                wrapMode: Text.WordWrap
            }
        }

        // 端口（高级，默认隐藏）
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            visible: advancedToggle.checked
            Text {
                text: root.lanManualAdd ? qsTr("Moonraker 端口") : qsTr("MQTT 端口")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
            }
            CxTextField {
                id: portField
                Layout.preferredWidth: 80
                text: (root.mqttPort > 0 ? root.mqttPort : root.defaultPort).toString()
                selectByMouse: true
                validator: IntValidator { bottom: 1; top: 65535 }
                onAccepted: root.submit()
            }
            Item { Layout.fillWidth: true }
        }

        Item { Layout.fillHeight: true }

        // 按钮
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingLG
            CxCheckBox {
                id: advancedToggle
                text: qsTr("高级")
                checked: false
            }
            Item { Layout.fillWidth: true }

            CxButton {
                text: qsTr("取消")
                // 上游 Cancel 为非主色次级（MsgDialog 家族仅 OK/Confirm 主样式）；
                // 绿仅主/激活，双绿失层级
                cxStyle: CxButton.Style.Secondary
                onClicked: {
                    root.accepted_ = false;
                    root.reject();
                }
            }
            CxButton {
                text: root.manualAddMode ? qsTr("添加") : qsTr("连接")
                cxStyle: CxButton.Style.Primary
                enabled: root.canSubmit
                onClicked: root.submit()
                Keys.onReturnPressed: root.submit()
                Keys.onEnterPressed: root.submit()
            }
        }
    }
}
