import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// CadBuildTimelineBar.qml -- Fusion360-inspired bottom-center floating 3D
// modeling stage timeline HUD for AI-generated parametric CAD models.
Rectangle {
    id: root
    objectName: "cadBuildTimelineBar"

    property var editorVm: null
    property var viewport3d: null
    property real availableWidth: 600

    readonly property var cadService: Backend ? Backend.cadParametricService : null
    readonly property bool timelineVisible: cadService ? Boolean(cadService.timelineVisible) : false
    readonly property int currentStep: cadService ? Number(cadService.activeTimelineStep) : -1
    readonly property int stepCount: cadService ? Number(cadService.activeTimelineStepCount) : 0
    readonly property bool isPlaying: cadService ? Boolean(cadService.timelinePlaying) : false
    function displayTitle(title: string): string {
        return title === "最终模型" ? qsTr("最终模型") : title
    }
    readonly property string stepTitle: cadService ? displayTitle(String(cadService.activeTimelineTitle || "")) : ""
    readonly property var steps: cadService ? (cadService.activeTimelineSteps || []) : []

    visible: timelineVisible && stepCount > 0
    implicitWidth: Math.min(root.availableWidth, timelineRow.implicitWidth + Theme.spacingMD * 2)
    implicitHeight: timelineRow.implicitHeight + Theme.spacingSM * 2
    radius: Theme.radiusXXL
    color: Theme.bgFloating
    border.width: 1
    border.color: root.isPlaying ? Theme.accent : Theme.borderStrong

    Behavior on border.color { ColorAnimation { duration: Theme.motionFast } }

    Connections {
        target: root.cadService
        function onTimelineFocusRequested() {
            if (root.viewport3d && root.editorVm)
                root.viewport3d.requestZoomToPlate(root.editorVm.currentPlateIndex)
        }
    }

    RowLayout {
        id: timelineRow
        anchors.fill: parent
        anchors.leftMargin: Theme.spacingMD
        anchors.rightMargin: Theme.spacingMD
        anchors.topMargin: Theme.spacingSM
        anchors.bottomMargin: Theme.spacingSM
        spacing: Theme.spacingSM

        // ── Left: status indicator + badge + step readout ────────────────────
        RowLayout {
            Layout.fillWidth: true
            Layout.minimumWidth: 40
            spacing: Theme.spacingSM

            Rectangle {
                implicitWidth: 8
                implicitHeight: 8
                radius: Theme.radiusSM
                color: root.isPlaying ? Theme.accent : Theme.statusSuccess
            }

            Rectangle {
                visible: root.availableWidth >= 380
                implicitWidth: badgeText.implicitWidth + Theme.spacingMD * 2
                implicitHeight: badgeText.implicitHeight + Theme.spacingXS * 2
                radius: Theme.radiusSM
                color: Theme.accentSubtle

                Text {
                    id: badgeText
                    anchors.centerIn: parent
                    text: qsTr("AI 建模过程")
                    color: Theme.accent
                    font.pixelSize: Theme.fontSizeXS
                    font.bold: true
                }
            }

            Text {
                objectName: "cadTimelineStepLabel"
                Layout.fillWidth: true
                Layout.minimumWidth: 28
                Layout.maximumWidth: 165
                text: {
                    const stepNum = Math.max(1, root.currentStep + 1)
                    const prefix = qsTr("第 %1/%2 步").arg(stepNum).arg(root.stepCount)
                    return root.stepTitle.length > 0 ? (prefix + " · " + root.stepTitle) : prefix
                }
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeSM
                font.bold: true
                elide: Text.ElideRight
            }
        }

        // ── Center: clickable numbered feature step nodes ────────────────────
        RowLayout {
            spacing: Theme.spacingXS

            Repeater {
                model: root.steps
                delegate: Rectangle {
                    id: stepNode
                    required property int index
                    required property var modelData

                    readonly property bool isActive: index === root.currentStep
                    readonly property bool isCompleted: index < root.currentStep
                    readonly property string nodeTitle: root.displayTitle(String(modelData.title || ""))

                    objectName: "cadTimelineStepNode_" + index
                    implicitWidth: 22
                    implicitHeight: 22
                    radius: Theme.radiusXL
                    color: isActive
                           ? Theme.accent
                           : (isCompleted ? Theme.accentSubtle : Theme.bgInset)
                    border.width: 1
                    border.color: isActive
                                  ? Theme.accentLight
                                  : (stepMouse.containsMouse || isCompleted ? Theme.accent : Theme.borderSubtle)

                    Text {
                        anchors.centerIn: parent
                        text: String(stepNode.index + 1)
                        color: stepNode.isActive
                               ? Theme.textOnAccent
                               : (stepNode.isCompleted ? Theme.accent : Theme.textSecondary)
                        font.pixelSize: Theme.fontSizeXS
                        font.bold: stepNode.isActive
                    }

                    ToolTip.visible: stepMouse.containsMouse && stepNode.nodeTitle.length > 0
                    ToolTip.text: (stepNode.index + 1) + ". " + stepNode.nodeTitle
                    ToolTip.delay: 150

                    MouseArea {
                        id: stepMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: if (root.cadService) root.cadService.selectTimelineStep(stepNode.index)
                    }
                }
            }
        }

        // ── Right: Play/Pause + Close ────────────────────────────────────────
        RowLayout {
            spacing: Theme.spacingXS

            CxButton {
                objectName: "cadTimelinePlayButton"
                text: root.isPlaying ? qsTr("⏸ 暂停") : qsTr("▶ 重播")
                cxStyle: CxButton.Style.Chip
                compact: true
                enabled: root.stepCount > 1
                onClicked: if (root.cadService) root.cadService.toggleTimelinePlay()
            }

            CxButton {
                objectName: "cadTimelineCloseButton"
                text: "×"
                Accessible.name: qsTr("关闭建模过程")
                cxStyle: CxButton.Style.Chip
                compact: true
                onClicked: if (root.cadService) root.cadService.closeTimeline(true)
            }
        }
    }
}
