import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// CrashRecoveryDialog.qml — prompts the user on startup when a prior
// unclean exit left a recovery snapshot (session.json + recovery_latest.3mf).
// "恢复项目 (Restore)" loads the recovery .3mf through the existing
// open/import path and re-adopts the project as untitled + dirty, so the
// user chooses where to save. "放弃 (Discard)" cleans the recovery files.
CxDialog {
    id: root
    modal: true
    width: 440
    // UI-review-helium P2: the fixed 220 grew cramped once the project line
    // wrapped (long project names / translations). Height now follows the
    // content (header + body column + both margins), capped for sanity.
    height: Math.min(400, Math.max(220, Theme.dialogHeaderHeight
                     + bodyColumn.implicitHeight + 2 * Theme.spacingXL))
    padding: 0
    dialogTitle: qsTr("恢复项目")
    showCloseButton: false
    closePolicy: Popup.NoAutoClose

    // Populated from Backend.recoveryProjectSummary(): timestamp,
    // originalName, recoveryPath.
    property var recoverySummary: ({})

    function refreshSummary() {
        recoverySummary = Backend.recoveryProjectSummary()
    }

    ColumnLayout {
        id: bodyColumn
        anchors.fill: parent
        anchors.margins: Theme.spacingXL
        spacing: Theme.spacingLG

        Text {
            Layout.fillWidth: true
            Layout.fillHeight: true
            text: qsTr("检测到上次未正常退出，发现可恢复的项目快照。")
            color: Theme.textPrimary
            font.pixelSize: Theme.fontSizeMD
            wrapMode: Text.WordWrap
            verticalAlignment: Text.AlignVCenter
        }

        Text {
            Layout.fillWidth: true
            textFormat: Text.PlainText
            text: {
                var name = root.recoverySummary.originalName || qsTr("未命名项目")
                var stamp = root.recoverySummary.timestamp || ""
                return stamp.length > 0
                    ? qsTr("项目：%1（%2）").arg(name).arg(stamp)
                    : qsTr("项目：%1").arg(name)
            }
            color: Theme.textMuted
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.WordWrap
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignRight
            spacing: Theme.spacingMD

            CxButton {
                objectName: "discardRecoveryDraft"
                text: qsTr("放弃")
                cxStyle: CxButton.Style.Secondary
                onClicked: {
                    Backend.discardPendingRecovery()
                    root.reject()
                }
            }
            CxButton {
                text: qsTr("恢复项目")
                cxStyle: CxButton.Style.Primary
                onClicked: {
                    Backend.restorePendingRecovery()
                    root.accept()
                }
            }
        }
    }

    onAboutToShow: root.refreshSummary()
}
