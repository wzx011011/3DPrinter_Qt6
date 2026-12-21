import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

CxDialog {
    id: root
    required property var configVm
    required property var decision
    objectName: "layerHeightLimitDialog"
    focus: true
    dialogTitle: qsTr("层高")
    width: Math.min(440, Overlay.overlay ? Overlay.overlay.width - 32 : 440)
    height: content.implicitHeight + 44 + 2 * Theme.spacingXL
    padding: Theme.spacingXL
    showCloseButton: !decision.mandatory
    closePolicy: decision.mandatory ? Popup.NoAutoClose : Popup.CloseOnEscape
    onOpened: adjustButton.forceActiveFocus()
    onAccepted: if (configVm) configVm.resolveLayerHeightEdit(decision.token, true)
    onRejected: if (configVm) configVm.resolveLayerHeightEdit(decision.token, false)
    onClosed: destroy()

    ColumnLayout {
        id: content
        anchors.fill: parent
        spacing: Theme.spacingLG

        Text {
            Layout.fillWidth: true
            text: root.decision.mandatory
                ? qsTr("层高过小，将设为 %1 mm。").arg(root.decision.height)
                : qsTr("层高超出打印机设置中挤出机的层高限制，可能影响打印质量。是否调整为 %1 mm？").arg(root.decision.height)
            wrapMode: Text.WordWrap
            color: Theme.textPrimary
            font.pixelSize: Theme.fontSizeMD
        }
        RowLayout {
            Layout.alignment: Qt.AlignRight
            spacing: Theme.spacingMD
            CxButton {
                id: ignoreButton
                objectName: "layerHeightIgnoreButton"
                visible: !root.decision.mandatory
                text: qsTr("忽略")
                cxStyle: CxButton.Style.Secondary
                onClicked: root.reject()
                Keys.onReturnPressed: root.reject()
                Keys.onEnterPressed: root.reject()
            }
            CxButton {
                id: adjustButton
                objectName: "layerHeightAdjustButton"
                text: root.decision.mandatory ? qsTr("确定") : qsTr("调整")
                cxStyle: CxButton.Style.Primary
                onClicked: root.accept()
                Keys.onReturnPressed: root.accept()
                Keys.onEnterPressed: root.accept()
            }
        }
    }
}
