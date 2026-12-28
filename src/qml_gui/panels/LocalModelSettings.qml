import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Layouts
import OWzx

ColumnLayout {
    id: root
    required property var settingsVm
    readonly property var local: Backend.localAi
    readonly property bool active: settingsVm.aiEnabled && settingsVm.aiLocal
    readonly property bool running: Backend.aiViewModel.busy
    property string removing: ""
    spacing: Theme.spacingMD
    Layout.fillWidth: true
    onVisibleChanged: removing = ""

    RowLayout {
        spacing: 16
        Text {
            Layout.preferredWidth: 180
            text: qsTr("本地模型")
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeMD
        }
        CxComboBox {
            objectName: "localModelCombo"
            Accessible.name: qsTr("本地模型")
            Layout.preferredWidth: 320
            enabled: !root.local.busy && !root.running
            model: root.local.labels
            currentIndex: root.local.models.indexOf(root.settingsVm.aiLocalModel)
            onActivated: index => {
                root.removing = ""
                root.settingsVm.setAiLocalModel(root.local.models[index])
            }
        }
    }

    Text {
        Layout.fillWidth: true
        Layout.preferredWidth: 500
        text: qsTr("无需密钥。下载后在本机运行，切换服务会清空对话。7B 更适合建模，1.5B 更省空间。")
        font.pixelSize: Theme.fontSizeSM
        color: Theme.textSecondary
        wrapMode: Text.Wrap
    }
    Text {
        Layout.fillWidth: true
        Layout.preferredWidth: 500
        visible: root.active && root.local.needsRuntime && root.local.canDownload && Qt.platform.os === "osx"
        text: qsTr("首次使用还需下载 Ollama（约 195 MB，安装后约占 600 MB）。")
        font.pixelSize: Theme.fontSizeSM
        color: Theme.textSecondary
        wrapMode: Text.Wrap
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacingSM
        Rectangle {
            Layout.preferredWidth: 8
            Layout.preferredHeight: 8
            radius: 4
            color: root.active && root.local.ready ? Theme.statusSuccess : Theme.statusWarning
        }
        Text {
            objectName: "localModelStatus"
            Layout.fillWidth: true
            Layout.preferredWidth: 460
            textFormat: Text.PlainText
            text: !root.active ? qsTr("启用 AI 助手后可检测和下载模型")
                 : root.local.installingCad ? qsTr("正在安装建模引擎…")
                 : root.local.canCancel ? root.local.progressLabel + "  " + Math.floor(root.local.progress * 100) + "%"
                                        : root.local.status
            wrapMode: Text.WrapAnywhere
            color: Theme.textPrimary
            font.pixelSize: Theme.fontSizeMD
        }
    }
    CxProgressBar {
        objectName: "localModelProgress"
        Layout.fillWidth: true
        visible: root.active && root.local.canCancel && !root.local.installingCad
        value: root.local.progress
    }
    RowLayout {
        visible: root.active && root.removing === ""
        spacing: Theme.spacingMD
        CxButton {
            objectName: "localModelDownload"
            visible: root.local.canDownload
            text: root.local.canRemove ? qsTr("继续下载") : qsTr("下载模型")
            onClicked: root.local.download()
        }
        CxButton {
            objectName: "localModelCancel"
            visible: root.local.canCancel
            text: qsTr("取消")
            cxStyle: CxButton.Style.Secondary
            onClicked: root.local.cancel()
        }
        CxButton {
            objectName: "localModelRefresh"
            visible: !root.local.busy
            enabled: !root.running
            text: qsTr("重新检测")
            cxStyle: CxButton.Style.Secondary
            onClicked: root.local.refresh()
        }
        CxButton {
            objectName: "localModelRemove"
            visible: root.local.canRemove
            enabled: !root.running
            text: qsTr("移除模型")
            cxStyle: CxButton.Style.GhostDanger
            onClicked: root.removing = root.settingsVm.aiLocalModel
        }
    }
    ColumnLayout {
        Layout.fillWidth: true
        visible: root.active && root.removing !== ""
        Text {
            Layout.fillWidth: true
            Layout.preferredWidth: 500
            text: qsTr("移除烬切下载的 %1 文件？此操作立即生效。").arg(root.removing)
            color: Theme.textPrimary
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.Wrap
        }
        RowLayout {
            CxButton {
                text: qsTr("取消")
                cxStyle: CxButton.Style.Secondary
                onClicked: root.removing = ""
            }
            CxButton {
                objectName: "localModelConfirmRemove"
                enabled: !root.running && root.local.canRemove && root.removing === root.settingsVm.aiLocalModel
                text: qsTr("移除模型")
                cxStyle: CxButton.Style.Danger
                onClicked: {
                    root.local.removeModel()
                    root.removing = ""
                }
            }
        }
    }
    Rectangle {
        Layout.fillWidth: true
        implicitHeight: 1
        color: Theme.borderSubtle
    }
    RowLayout {
        Layout.fillWidth: true
        visible: root.active
        Text {
            Layout.fillWidth: true
            Layout.preferredWidth: 340
            text: root.local.checkingCad ? qsTr("正在检测建模引擎…")
                : root.local.cadReady ? qsTr("本地建模引擎已就绪")
                                      : qsTr("建模需另装 Python 和 build123d（约占 600 MB）。仅对话可跳过。")
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.Wrap
        }
        CxButton {
            objectName: "localModelInstallCad"
            visible: !root.local.checkingCad && !root.local.cadReady && root.local.canInstallCad
            enabled: !root.local.busy && !root.running
            text: qsTr("安装建模引擎")
            cxStyle: CxButton.Style.Secondary
            onClicked: root.local.installCad()
        }
    }
}
