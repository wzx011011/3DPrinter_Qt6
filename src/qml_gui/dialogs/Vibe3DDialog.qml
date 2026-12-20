import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

CxDialog {
    id: root
    objectName: "vibeDialog"
    readonly property var vm: Backend.vibe3D
    dialogTitle: "Vibe 3D"
    width: Overlay.overlay.width
    height: Overlay.overlay.height
    padding: 0
    focus: true
    header: null
    background: Rectangle { color: Theme.bgSurface }

    Connections {
        target: root.vm
        function onRequested() {
            stage.reset()
            tools.reset()
            root.open()
        }
    }
    onClosed: vm.close()

    component Rule: Rectangle {
        Layout.fillWidth: true
        implicitHeight: 1
        color: Theme.separator
    }

    contentItem: ColumnLayout {
        spacing: 0
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.spacingLG
            Layout.leftMargin: Theme.spacingXL
            spacing: Theme.spacingXL
            Text {
                text: root.dialogTitle
                font.pixelSize: Theme.fontSizeXXL
                font.bold: true
                color: Theme.textPrimary
            }
            CxComboBox {
                objectName: "vibePart"
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.maximumWidth: 380
                model: root.vm.parts
                enabled: count > 1 && !root.vm.busy && !root.vm.ready
                currentIndex: root.vm.index
                displayText: currentIndex < 0 ? qsTr("选择部件") : currentText
                onActivated: index => {
                    root.vm.select(index)
                    stage.reset()
                    tools.reset()
                }
            }
            Text {
                text: root.vm.size
                font.pixelSize: Theme.fontSize13
                color: Theme.textSecondary
            }
            Item { Layout.fillWidth: true }
            Text {
                visible: history.visible
                text: qsTr("历史版本")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSize13
            }
            CxComboBox {
                id: history
                objectName: "vibeHistory"
                visible: count > 0
                Layout.preferredWidth: Math.min(320, root.width * .22)
                Layout.minimumWidth: 0
                model: root.vm.history
                currentIndex: root.vm.historyIndex
                displayText: currentIndex < 0 ? qsTr("历史版本") : currentText
                enabled: !root.vm.busy && !root.vm.orbiting
                onActivated: index => root.vm.recall(index)
            }
        }
        Rule {}
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumHeight: 0
            spacing: 0
            VibeStage {
                id: stage
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                Layout.minimumHeight: 0
                vm: root.vm
                allowLasso: tools.allowLasso
                poseMode: tools.poseMode
            }
            Rectangle {
                Layout.fillHeight: true
                implicitWidth: 1
                color: Theme.separator
            }
            VibeTools {
                id: tools
                editView: stage.editView
                Layout.preferredWidth: Math.min(424, Math.max(354, root.width * .3))
                Layout.fillHeight: true
                Layout.minimumHeight: 0
                vm: root.vm
            }
        }
        Rule {}
        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.spacingLG
            Layout.leftMargin: Theme.spacingXL
            spacing: Theme.spacingLG
            // Keep Stop/Discard and Apply stable if a worker finishes mid-click.
            Layout.preferredHeight: Math.max(Theme.controlHeightMD, footerMetrics.height * 3)
            FontMetrics {
                id: footerMetrics
                font.pixelSize: Theme.fontSizeLG
            }
            Text {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                textFormat: Text.PlainText
                font.pixelSize: Theme.fontSize13
                wrapMode: Text.Wrap
                maximumLineCount: 3
                elide: Text.ElideRight
                color: root.vm.error ? Theme.statusError : Theme.textSecondary
                text: root.vm.error || root.vm.reviewProgress || (root.vm.busy ? qsTr("正在构建设计…") : root.vm.ready
                      ? qsTr("请核对连接位置。应用会更新所有实例，可一步撤销。")
                      : qsTr("绿色标出目标部件。应用前不会修改工程。"))
                ToolTip.visible: truncated && hover.hovered
                ToolTip.text: text
                HoverHandler { id: hover }
            }
            CxButton {
                objectName: "vibeCancel"
                Layout.preferredWidth: Math.ceil(Math.max(footerMetrics.advanceWidth(qsTr("停止")),
                    footerMetrics.advanceWidth(qsTr("放弃预览")), footerMetrics.advanceWidth(qsTr("关闭"))))
                    + leftPadding + rightPadding
                cxStyle: CxButton.Style.Secondary
                text: root.vm.busy ? qsTr("停止") : root.vm.ready ? qsTr("放弃预览") : qsTr("关闭")
                onClicked: {
                    if (root.vm.busy || root.vm.ready) tools.cancelDraft()
                    else root.close()
                }
            }
            CxButton {
                objectName: "vibeApply"
                Layout.preferredWidth: Math.ceil(Math.max(footerMetrics.advanceWidth(qsTr("应用重塑")),
                    footerMetrics.advanceWidth(qsTr("应用替换")))) + leftPadding + rightPadding
                enabled: root.vm.ready && !root.vm.busy
                text: tools.brushMode || tools.poseMode ? qsTr("应用重塑") : qsTr("应用替换")
                onClicked: if (root.vm.apply()) root.accept()
            }
        }
    }
}
