import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// Task lifetime follows the service, independently of the notification queue.
// Non-measurable operations use an activity indicator, never a synthetic timer.
Column {
    id: root
    readonly property var editor: Backend.editorViewModel
    readonly property var slice: Backend.sliceService
    readonly property bool enabledProgress: Backend.notificationsEnabled && Backend.showProgressNotifications
    readonly property real reservedHeight: height > 0 ? height + Theme.insetMD : 0
    spacing: Theme.spacingSM

    component Task: Rectangle {
        id: task
        required property string label
        required property bool running
        property int percent: -1
        property var cancelAction: null
        property bool requested: false
        property bool cancelling: requested
        onRunningChanged: if (!running) requested = false
        property bool alwaysShowCancel: false
        visible: running && (root.enabledProgress || alwaysShowCancel)
        anchors.right: parent.right
        width: Math.min(root.width, 332)
        implicitHeight: content.implicitHeight + 2 * Theme.insetMD
        color: Theme.bgFloating
        border.color: Theme.borderSubtle
        radius: Theme.radiusLG
        MouseArea { anchors.fill: parent }
        ColumnLayout {
            id: content
            anchors.fill: parent
            anchors.margins: Theme.insetMD
            spacing: Theme.spacingSM
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                BusyIndicator {
                    visible: task.percent < 0
                    running: visible
                    Layout.preferredWidth: 20
                    Layout.preferredHeight: 20
                }
                Text {
                    Layout.fillWidth: true
                    text: task.cancelling ? qsTr("正在取消…") : task.label
                    textFormat: Text.PlainText
                    font.pixelSize: Theme.fontSizeMD
                    font.bold: true
                    color: Theme.textPrimary
                    elide: Text.ElideRight
                    maximumLineCount: 2
                    wrapMode: Text.Wrap
                }
                Text {
                    visible: task.percent >= 0
                    text: task.percent + "%"
                    font.family: Theme.fontMono
                    font.pixelSize: Theme.fontSizeMD
                    color: Theme.textPrimary
                }
                CxButton {
                    objectName: task.objectName + "Cancel"
                    visible: !!task.cancelAction
                    enabled: !task.cancelling
                    text: qsTr("取消")
                    compact: true
                    cxStyle: CxButton.Style.Secondary
                    onClicked: {
                        task.requested = true
                        task.cancelAction()
                    }
                }
            }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 5
                visible: task.percent >= 0
                radius: height / 2
                color: Theme.borderSubtle
                Accessible.role: Accessible.ProgressBar
                Accessible.name: task.label
                Accessible.description: task.percent + "%"
                Rectangle {
                    width: parent.width * Math.max(0, task.percent) / 100
                    height: parent.height
                    radius: parent.radius
                    color: Theme.accent
                }
            }
        }
    }

    Task {
        objectName: "loadProgressPanel"
        running: root.editor.loading
        label: root.editor.loadStage || qsTr("正在导入")
        percent: root.editor.loadProgress
        cancelAction: () => root.editor.cancelLoad()
    }
    Task {
        objectName: "arrangeProgressPanel"
        running: root.editor.arranging
        label: qsTr("正在排列对象")
        percent: root.editor.arrangeProgress
        cancelAction: () => root.editor.cancelArrange()
    }
    Task {
        objectName: "exportProgressPanel"
        running: root.slice.exporting
        cancelling: root.slice.exportCancelling
        label: root.slice.statusLabel
        percent: root.slice.progress
        cancelAction: () => root.slice.cancelExport()
    }
    Task {
        objectName: "gcodeArchiveProgressPanel"
        alwaysShowCancel: true
        running: root.editor.gcode3mfExporting
        label: qsTr("正在导出 G-code 3MF")
        cancelAction: () => root.editor.cancelExportGcode3mf()
    }
    Task {
        objectName: "projectArchiveProgressPanel"
        alwaysShowCancel: true
        running: root.editor.project3mfExporting
        label: qsTr("正在导出 3MF 工程")
        cancelAction: () => root.editor.cancelExportProject3mf()
    }
    Task {
        objectName: "modelExportProgressPanel"
        running: root.editor.exporting
        label: qsTr("正在导出模型")
    }
    Task {
        objectName: "projectSaveProgressPanel"
        running: Backend.savingProject
        label: qsTr("正在保存工程")
    }
    Task {
        objectName: "readGcodeProgressPanel"
        running: Backend.readingGcode
        label: qsTr("正在读取 G-code")
    }
    SliceProgressPanel {
        objectName: "sliceProgressPanel"
        anchors.right: parent.right
        width: Math.min(implicitWidth, root.width)
    }
}
