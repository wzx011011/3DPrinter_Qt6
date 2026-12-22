import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

CxDialog {
    id: root
    objectName: "aiEngineDialog"
    readonly property var setup: Backend.localAi
    readonly property string engine: setup.pendingEngine
    readonly property bool running: setup.installingEngine
    dialogTitle: qsTr("安装建模组件")
    width: 440
    padding: Theme.spacingXL
    showCloseButton: false
    closePolicy: Popup.NoAutoClose
    contentItem: ColumnLayout {
        spacing: Theme.spacingLG
        Text {
            Layout.fillWidth: true
            color: Theme.textPrimary
            font.pixelSize: Theme.fontSizeMD
            wrapMode: Text.Wrap
            textFormat: Text.PlainText
            text: root.engine === "triposr" ? qsTr("图片重建需要 Python、TripoSR 和模型权重（约 2.3 GB）。图片仅在本机处理。")
                : root.engine === "threejs" ? qsTr("造型需要 Node.js、Three.js 和 Manifold3D（约 220 MB）。")
                : qsTr("精密建模需要 Python 和 build123d（约 600 MB）。")
        }
        Text {
            Layout.fillWidth: true
            textFormat: Text.PlainText
            text: root.running ? root.setup.progressLabel : qsTr("下载并校验后将自动继续本次操作。")
            color: Theme.textSecondary
            wrapMode: Text.Wrap
            font.pixelSize: Theme.fontSizeSM
        }
        ProgressBar {
            Layout.fillWidth: true
            visible: root.running
            value: root.setup.progress
            indeterminate: value <= 0 || value >= 0.999
        }
        RowLayout {
            Layout.alignment: Qt.AlignRight
            CxButton {
                objectName: "cancelEngineInstall"
                text: qsTr("取消")
                cxStyle: CxButton.Style.Secondary
                onClicked: root.setup.answerEngine(false)
            }
            CxButton {
                objectName: "acceptEngineInstall"
                visible: !root.running
                text: qsTr("下载并安装")
                onClicked: root.setup.answerEngine(true)
            }
        }
    }
}
