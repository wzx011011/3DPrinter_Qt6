import QtQuick
import QtQuick.Layouts
import OWzx
pragma ComponentBehavior: Bound

// AiPermissionCard.qml -- destructive-action permission confirmation row of
// the AI chat (instantiated ONLY for kind==="permission" rows by
// ChatSidebar's DelegateChooser, so the former per-kind short-circuit guards
// are gone).
Rectangle {
    id: permCard

    // Injected by ChatSidebar's ListView from AiMessageListModel roleNames().
    required property var entry

    // Shell-provided view model (answerPermission).
    property var aiVm

    readonly property int callId: Number(entry.callId || 0)
    readonly property bool isPending: Boolean(entry.pending)
    readonly property bool isGranted: Boolean(entry.granted)
    readonly property string labelText: String(entry.toolLabel || entry.toolName || "")
    readonly property string detailText: String(entry.toolDetail || "")
    readonly property string riskMessage: String(entry.riskText
        || qsTranslate("ChatSidebar", "此操作会修改或清除当前状态，请确认是否继续。"))

    // Row width mirrors the pre-refactor delegate width (view width minus
    // the spacingSM gutter); the chooser is parent and carries the full
    // ListView width.
    width: parent ? parent.width - Theme.spacingSM : 0
    implicitHeight: permCol.implicitHeight + Theme.spacingMD * 2
    radius: Theme.radiusMD
    color: Theme.bgWarningSubtle
    border.width: 1
    border.color: Theme.statusWarning

    ColumnLayout {
        id: permCol
        anchors.fill: parent
        anchors.margins: Theme.spacingMD
        spacing: Theme.spacingSM

        Text {
            Layout.fillWidth: true
            text: qsTranslate("ChatSidebar", "需要确认：") + permCard.labelText
            color: Theme.textPrimary
            font.pixelSize: Theme.fontSizeMD
            font.bold: true
            wrapMode: Text.Wrap
        }

        Text {
            visible: permCard.detailText.length > 0
            Layout.fillWidth: true
            text: permCard.detailText
            textFormat: Text.PlainText
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.Wrap
        }

        Text {
            Layout.fillWidth: true
            text: permCard.riskMessage
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.Wrap
        }

        RowLayout {
            visible: permCard.isPending
            Layout.fillWidth: true
            spacing: Theme.spacingSM

            CxButton {
                text: qsTranslate("ChatSidebar", "允许执行")
                cxStyle: CxButton.Style.Danger
                compact: true
                onClicked: if (permCard.aiVm) permCard.aiVm.answerPermission(permCard.callId, true)
            }

            CxButton {
                text: qsTranslate("ChatSidebar", "拒绝")
                cxStyle: CxButton.Style.Secondary
                compact: true
                onClicked: if (permCard.aiVm) permCard.aiVm.answerPermission(permCard.callId, false)
            }

            Item { Layout.fillWidth: true }
        }

        Text {
            visible: !permCard.isPending
            text: permCard.isGranted
                  ? qsTranslate("ChatSidebar", "已允许执行")
                  : qsTranslate("ChatSidebar", "已拒绝该操作")
            color: permCard.isGranted ? Theme.statusSuccess : Theme.statusError
            font.pixelSize: Theme.fontSizeSM
            font.bold: true
        }
    }
}
