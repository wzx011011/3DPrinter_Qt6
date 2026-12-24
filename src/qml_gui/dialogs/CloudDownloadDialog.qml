import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// CloudDownloadDialog (feature/cloud-model-library, M4) — progress dialog
// for cloud model downloads, the Qt port of the official
// CloudDownloadProgressDialog (200ms-poll → direct property binding):
// - progress binds Backend.modelDownloadService.progressPercent
// - cancel maps to cancelLatest() (upstream cancel_3mf_download)
// - the dialog closes itself when the queue drains; the C++ side owns the
//   "close dialog, then import" ordering for completed 3mfs (deferred
//   import in BackendContext — upstream CallAfter parity).
CxDialog {
    id: root
    objectName: "cloudDownloadDialog"

    signal dismissed()

    dialogTitle: qsTr("下载云模型")
    width: 420
    focus: true
    showCloseButton: !busy
    closePolicy: busy ? Popup.NoAutoClose : Popup.CloseOnEscape

    readonly property QtObject downloads: Backend ? Backend.modelDownloadService : null
    readonly property bool busy: root.downloads ? root.downloads.busy : false
    // UI-review fix (2026-12-19): the dialog used to flash "下载完成" for a
    // failed OR cancelled download and auto-close 400ms later. Track the
    // terminal state from the service signals instead: success auto-closes,
    // failure/cancel stay readable until the user closes.
    property string lastError: ""
    property bool lastCanceled: false

    onClosed: closeTimer.stop()

    onRejected: root.dismissed()

    Connections {
        target: root.downloads
        function onDownloadFailed(fileId, error) {
            root.lastError = String(error || "")
            root.lastCanceled = false
        }
        function onDownloadCanceled(fileId) {
            root.lastCanceled = true
            root.lastError = ""
        }
        function onStateChanged() {
            if (root.downloads && root.downloads.busy) {
                closeTimer.stop()
                root.lastError = ""
                root.lastCanceled = false
            } else if (root.visible && !root.lastError && !root.lastCanceled) {
                closeTimer.restart()
            }
        }
    }

    Timer {
        id: closeTimer
        interval: 400
        onTriggered: {
            if (root.busy || !root.visible) return
            root.close()
            root.dismissed()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacingMD

        Label {
            Layout.fillWidth: true
            text: {
                if (root.downloads && root.downloads.busy)
                    return qsTr("正在下载：%1").arg(root.downloads.currentName)
                if (root.lastCanceled)
                    return qsTr("已取消下载")
                if (root.lastError.length > 0)
                    return qsTr("下载失败：%1").arg(root.lastError)
                return qsTr("下载完成")
            }
            color: !root.lastCanceled && root.lastError.length > 0
                       ? Theme.statusError : Theme.textPrimary
            font.pixelSize: Theme.fontSizeMD
            elide: Text.ElideRight
            wrapMode: Text.Wrap
        }

        // UI-review fix (2026-12-19): bare ProgressBar → CxProgressBar.
        CxProgressBar {
            Layout.fillWidth: true
            from: 0
            to: 100
            value: root.downloads ? root.downloads.progressPercent : 0
        }

        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignRight
            text: (root.downloads ? root.downloads.progressPercent : 0) + "%"
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
        }

        RowLayout {
            Layout.alignment: Qt.AlignRight
            spacing: 8

            CxButton {
                objectName: "cancelCloudDownload"
                text: qsTr("取消下载")
                cxStyle: CxButton.Style.Secondary
                visible: root.downloads ? root.downloads.busy : false
                onClicked: {
                    if (root.downloads) root.downloads.cancelLatest()
                }
            }
            CxButton {
                text: qsTr("关闭")
                cxStyle: CxButton.Style.Secondary
                highlighted: true
                visible: root.downloads ? !root.downloads.busy : true
                onClicked: {
                    root.close()
                    root.dismissed()
                }
            }
        }
    }
}
