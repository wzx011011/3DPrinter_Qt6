import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// 5.2 Print Host batch B -- PrintHostQueueDialog (upstream truth:
// PrintHostQueueDialog.cpp / PrintHostDialogs.hpp:75-158). Pure
// presentation: the rows render Backend.printHostJobs (id / file / host /
// size / progress / status / error / cancel), the per-row Cancel button
// calls Backend.cancelPrintHostJob; zero queue logic here. Opened globally
// with Ctrl+J (upstream Shortcuts.cpp PrintHostQueue).
CxDialog {
    id: root
    objectName: "printHostQueueDialogHarness"

    closePolicy: Popup.CloseOnEscape
    dialogTitle: qsTr("打印任务队列")  // upstream "Print queue"

    width: 560
    // Tall enough for three rows before the list scrolls (the upstream
    // queue dialog sizes to content and scrolls beyond that).
    implicitHeight: 420

    // Upstream status enum (PrintHostDialogs.hpp) -> localized row text.
    function statusText(status) {
        switch (status) {
        case 0: return qsTr("新建")
        case 1: return qsTr("上传中")
        case 2: return qsTr("错误")
        case 3: return qsTr("取消中")
        case 4: return qsTr("已取消")
        case 5: return qsTr("已完成")
        default: return ""
        }
    }

    function sizeText(bytes) {
        if (bytes >= 1024 * 1024)
            return (bytes / (1024 * 1024)).toFixed(1) + " MB"
        if (bytes >= 1024)
            return (bytes / 1024).toFixed(1) + " KB"
        return bytes + " B"
    }

    contentItem: ColumnLayout {
        spacing: Theme.spacingSM

        Text {
            visible: typeof Backend === "undefined" || !Backend
                     || Backend.printHostJobs.length === 0
            text: qsTr("当前没有上传任务。")
            color: Theme.textTertiary
            font.pixelSize: Theme.fontSizeSM
            Layout.fillWidth: true
        }

        ListView {
            id: jobList
            visible: typeof Backend !== "undefined" && Backend
                     && Backend.printHostJobs.length > 0
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: Theme.spacingXS
            model: typeof Backend !== "undefined" && Backend
                       ? Backend.printHostJobs : []

            delegate: Rectangle {
                id: row
                required property var modelData
                width: jobList.width
                implicitHeight: 56
                radius: Theme.radiusSM
                color: Theme.bgPanel
                border.width: 1
                border.color: Theme.borderSubtle

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: Theme.spacingSM
                    spacing: Theme.spacingMD

                    Text {
                        text: "#" + row.modelData.id
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 36
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 2
                        Text {
                            text: row.modelData.filename
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeSM
                            elide: Text.ElideMiddle
                            Layout.fillWidth: true
                        }
                        Text {
                            text: row.modelData.host + " · " + root.sizeText(row.modelData.sizeBytes)
                                  + (row.modelData.error.length > 0
                                     ? " · " + row.modelData.error : "")
                            color: row.modelData.error.length > 0
                                       ? Theme.statusError : Theme.textTertiary
                            font.pixelSize: Theme.fontSizeXS
                            elide: Text.ElideMiddle
                            Layout.fillWidth: true
                        }
                        // Upload progress bar (upstream PROGRESS state).
                        Rectangle {
                            visible: row.modelData.status === 1
                            Layout.fillWidth: true
                            implicitHeight: 4
                            radius: 2
                            color: Theme.bgHover
                            Rectangle {
                                width: parent.width * row.modelData.progress / 100
                                height: parent.height
                                radius: 2
                                color: Theme.accent
                            }
                        }
                    }
                    Text {
                        id: queueStatusText
                        text: row.modelData.status === 1
                                  ? row.modelData.progress + "%" : root.statusText(row.modelData.status)
                        color: row.modelData.status === 2 ? Theme.statusError
                               : row.modelData.status === 5 ? Theme.statusSuccess
                                                            : Theme.textSecondary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        // UI-review fix (2026-12-19): fixed 56px clipped the
                        // status text in longer locales ("Hochgeladen",
                        // "Supprimé" 等) — content-sized now.
                        Layout.preferredWidth: Math.max(56, queueStatusText.implicitWidth + 8)
                        horizontalAlignment: Text.AlignRight
                    }
                    CxButton {
                        // Per-row cancel (visible while the job can still
                        // cancel: queued or uploading).
                        visible: row.modelData.cancellable
                        text: qsTr("取消")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        onClicked: if (typeof Backend !== "undefined" && Backend)
                                       Backend.cancelPrintHostJob(row.modelData.id)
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
            spacing: Theme.spacingLG
            Item { Layout.fillWidth: true }
            CxButton {
                text: qsTr("关闭")
                cxStyle: CxButton.Style.Primary
                implicitWidth: 100
                implicitHeight: 32
                onClicked: root.close()
            }
        }
    }
}
