import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OWzx
pragma ComponentBehavior: Bound

// SliceDoctorPanel.qml -- 切片医生离线报告的自包含入口（切片域职责拆分）。
// 数据源 SliceDoctorViewModel（经 Backend.aiViewModel.sliceDoctorReports）：
// AI 关闭、对话清除、迟到回调都不影响这里的可读性；报告随工程结构生命周期
// 失效（新建/打开工程时控制器按结构信号重置），不会跨工程残留。
//
// 自包含形态：视口右上浮层按钮（有报告才出现，Tab 聚焦 + Space/Enter 打开）
// + 只读抽屉（列表可键盘滚动，Escape/关闭按钮收起）。宿主（PreparePage）
// 只需声明一个本组件实例；打开动作由 openReports() 暴露给宿主/测试。
Item {
    id: panel

    objectName: "sliceDoctorPanel"

    // 宿主提供的视口锚定参数（浮动按钮贴视口右上，避让工具栏与右缘覆盖）。
    property real viewportTopInset: Theme.insetMD
    property real rightOverlayWidth: 0
    property bool buttonVisible: reportCount > 0

    readonly property var doctorVm:
        typeof Backend !== "undefined" && Backend && Backend.aiViewModel
            ? Backend.aiViewModel.sliceDoctorReports : null
    readonly property int reportCount:
        panel.doctorVm ? Number(panel.doctorVm.reportCount || 0) : 0

    // 非视觉容器：自身不绘制、不拦截事件（无 MouseArea），子件（浮层
    // 按钮）按宿主锚定摆放；抽屉 parent 到 Overlay 不受本容器影响。
    implicitWidth: 1
    implicitHeight: 1

    function openReports() {
        reportDrawer.open()
    }

    // 视口右上浮层入口按钮。
    CxButton {
        objectName: "sliceDoctorReportsButton"
        anchors.top: parent.top
        anchors.right: parent.right
        anchors.topMargin: panel.viewportTopInset
        anchors.rightMargin: panel.rightOverlayWidth + Theme.insetMD
        visible: panel.buttonVisible
        text: qsTr("切片医生报告（%1）").arg(panel.reportCount)
        toolTipText: qsTr("查看离线切片体检与审计报告（独立于 AI 助手）")
        z: 101
        onClicked: reportDrawer.open()
    }

    // 只读报告抽屉。
    Drawer {
        id: reportDrawer

        objectName: "sliceReportDrawer"
        parent: Overlay.overlay
        width: Math.min(620, Overlay.overlay ? Overlay.overlay.width * 0.9 : 620)
        height: Overlay.overlay ? Overlay.overlay.height : 600
        edge: Qt.RightEdge
        focus: true
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        onOpened: if (reportList.count > 0)
                      reportList.forceActiveFocus()

        contentItem: ColumnLayout {
            spacing: Theme.spacingSM

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingSM

                Text {
                    Layout.fillWidth: true
                    text: qsTr("切片医生 · 离线报告")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeLG
                    font.bold: true
                    wrapMode: Text.Wrap
                }

                Text {
                    objectName: "sliceDoctorReportCountText"
                    text: String(panel.reportCount)
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeSM
                }

                CxButton {
                    objectName: "sliceReportDrawerCloseButton"
                    text: qsTr("关闭")
                    cxStyle: CxButton.Style.Secondary
                    compact: true
                    onClicked: reportDrawer.close()
                }
            }

            Text {
                Layout.fillWidth: true
                visible: panel.reportCount === 0
                text: qsTr("暂无离线报告。切片后会在此显示切前体检与切后审计结果。")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
                wrapMode: Text.Wrap
            }

            ListView {
                id: reportList
                objectName: "sliceDoctorReportList"
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: Theme.spacingMD
                model: panel.doctorVm ? panel.doctorVm.reportModel : null
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                delegate: AiSliceReportCard {
                    // 卡根已声明 required entry：与模型 role "entry" 同名，
                    // 视图自动供值；勿在此重复声明（遮蔽即失值）。
                    width: reportList.width - Theme.spacingSM
                    aiVm: typeof Backend !== "undefined" && Backend
                          ? Backend.aiViewModel : null
                }
            }
        }
    }
}
