import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Layouts
import OWzx

Rectangle {
    id: panel

    readonly property var service: Backend.sliceService
    readonly property var activity: service.sliceActivity
    readonly property bool automatic: activity.automatic === true
    readonly property bool cancelling: activity.cancelling === true
    readonly property var rows: activity.rows ?? []
    readonly property int total: activity.total ?? 0
    visible: total > 0 && Backend.notificationsEnabled && Backend.showProgressNotifications
    implicitWidth: automatic ? 286 : 372
    implicitHeight: content.implicitHeight + 2 * Theme.insetMD
    color: Theme.bgFloating
    radius: Theme.radiusLG
    border.color: Theme.borderSubtle

    // Keep a click on the panel from selecting a model behind it.
    MouseArea { anchors.fill: parent }

    ColumnLayout {
        id: content
        anchors.fill: parent
        anchors.margins: Theme.insetMD
        spacing: Theme.spacingMD

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            Text {
                Layout.fillWidth: true
                text: panel.cancelling ? qsTr("正在取消…")
                    : panel.automatic ? qsTr("后台切片")
                    : panel.total > 1 ? qsTr("已处理 %1 / %2 盘").arg(panel.activity.processed).arg(panel.total)
                    : qsTr("正在切片")
                elide: Text.ElideRight
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeLG
                font.bold: true
            }
            Text {
                text: panel.service.progress + "%"
                font.family: Theme.fontMono
                font.pixelSize: Theme.fontSizeLG
                font.bold: true
                color: Theme.textPrimary
            }
            CxButton {
                objectName: "cancelActiveSlice"
                text: qsTr("取消")
                compact: true
                cxStyle: CxButton.Style.Secondary
                enabled: !panel.cancelling
                onClicked: panel.service.cancelSlice()
            }
        }

        Rectangle {
            objectName: "sliceTotalTrack"
            Layout.fillWidth: true
            implicitHeight: panel.automatic ? 4 : 7
            radius: height / 2
            color: Theme.borderSubtle
            Accessible.role: Accessible.ProgressBar
            Accessible.name: qsTr("切片进度")
            Accessible.description: panel.service.progress + "%"
            Rectangle {
                width: parent.width * panel.service.progress / 100
                height: parent.height
                radius: parent.radius
                color: Theme.accent
            }
        }

        Repeater {
            model: panel.automatic ? 0 : panel.rows.length
            delegate: RowLayout {
                required property int index
                readonly property var plate: panel.rows[index]
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                Text {
                    text: qsTr("盘 %1").arg((parent.plate?.index ?? 0) + 1)
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeMD
                    font.bold: true
                }
                Text {
                    Layout.fillWidth: true
                    text: parent.plate?.stage ?? ""
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeMD
                }
                Text {
                    text: (parent.plate?.percent ?? 0) + "%"
                    color: Theme.textPrimary
                    font.family: Theme.fontMono
                    font.pixelSize: Theme.fontSizeMD
                }
            }
        }
    }
}
