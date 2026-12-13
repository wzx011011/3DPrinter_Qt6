import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// Upstream SequentialSlider (GCodeViewer update_moves_slider + IMSlider):
// the slider spans the CURRENT SCRUB WINDOW only -- with topLayerOnly on
// (default) the moves of the current top layer (moveWindowStart..
// moveWindowEnd), otherwise the whole selected layer window -- so one pixel
// drags one move instead of jumping across layers. currentMoveLabel keeps
// the GLOBAL move index; tool-change stripes and the hover tooltip map
// inside the window.
Item {
    id: root
    required property var previewVm

    readonly property int totalMoves: root.previewVm ? root.previewVm.moveCount : 0
    readonly property int toolChangeCount: root.previewVm ? root.previewVm.toolChangePositionCount() : 0
    // Scrub window (inclusive move indices). Guarded reads keep the shell
    // test mocks (which carry only a subset of the VM API) loadable.
    readonly property int windowStart: root.previewVm && root.previewVm.moveWindowStart !== undefined
                                       ? root.previewVm.moveWindowStart : 0
    readonly property int windowEnd: root.previewVm && root.previewVm.moveWindowEnd !== undefined
                                     ? Math.max(root.windowStart, root.previewVm.moveWindowEnd) : 0
    readonly property int windowSpan: Math.max(1, root.windowEnd - root.windowStart)

    RowLayout {
        anchors.fill: parent
        spacing: 6

        CxStepButton {
            id: prevMajorMoveButton
            label: "<<"
            stepValue: -10
            controlEnabled: root.previewVm && root.totalMoves > 0
            onTriggered: root.previewVm.stepCurrentMove(prevMajorMoveButton.stepValue)
        }

        CxStepButton {
            id: prevMoveButton
            label: "<"
            stepValue: -1
            controlEnabled: root.previewVm && root.totalMoves > 0
            onTriggered: root.previewVm.stepCurrentMove(prevMoveButton.stepValue)
        }

        CxButton {
            text: root.previewVm && root.previewVm.isPlaying ? qsTr("暂停") : qsTr("播放")
            compact: true
            implicitWidth: 52
            enabled: root.previewVm && root.totalMoves > 0
            onClicked: if (root.previewVm) root.previewVm.togglePlayPause()
        }

        // 上游无时间轴播放（GCodeViewer/IMSlider 无任何播放设施），OWzx 增强：
        // 播放速度档。ViewModel 侧夹取 [0.25,8] 并即时重算播放节拍；此处只列
        // 常用档（0.5x/1x/2x/4x），窄体 64px 不挤右侧时间标签。
        CxComboBox {
            id: speedCombo
            readonly property var speedSteps: [0.5, 1, 2, 4]
            model: ["0.5x", "1x", "2x", "4x"]
            implicitWidth: 64
            enabled: root.previewVm && root.totalMoves > 0
            currentIndex: {
                if (!root.previewVm)
                    return 1
                const current = root.previewVm.playbackSpeed
                let best = 1
                for (let i = 0; i < speedCombo.speedSteps.length; ++i) {
                    if (Math.abs(speedCombo.speedSteps[i] - current)
                        < Math.abs(speedCombo.speedSteps[best] - current))
                        best = i
                }
                return best
            }
            onActivated: function(index) {
                if (!root.previewVm)
                    return
                root.previewVm.playbackSpeed = speedCombo.speedSteps[index]
            }
        }

        Item {
            Layout.fillWidth: true
            Layout.preferredHeight: 36

            Item {
                id: toolBand
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 6
                anchors.topMargin: Theme.insetLG

                Rectangle {
                    anchors.fill: parent
                    radius: Theme.radiusSM
                    color: Theme.borderSubtle
                }

                // Tool-change stripes mapped INSIDE the scrub window (upstream
                // SetSelectionSpan marks the layer-window span of the moves
                // slider). Stripes fully outside the window hide.
                Repeater {
                    model: root.toolChangeCount
                    delegate: Rectangle {
                        required property int index
                        readonly property int tickPos: root.previewVm ? root.previewVm.toolChangePositionAt(index) : 0
                        readonly property int nextPos: root.previewVm && index + 1 < root.toolChangeCount
                            ? root.previewVm.toolChangePositionAt(index + 1)
                            : root.totalMoves
                        readonly property int clampedStart: Math.max(root.windowStart, Math.min(tickPos, root.windowEnd))
                        readonly property int clampedEnd: Math.max(root.windowStart, Math.min(nextPos, root.windowEnd))
                        visible: root.totalMoves > 0 && clampedEnd > clampedStart
                        x: (clampedStart - root.windowStart) / root.windowSpan * toolBand.width
                        width: (clampedEnd - clampedStart) / root.windowSpan * toolBand.width
                        height: toolBand.height
                        radius: Theme.radiusSM
                        color: root.previewVm
                            ? root.previewVm.extruderColor(root.previewVm.toolChangeExtruderIdAt(index))
                            : Theme.accent
                        opacity: 0.65
                    }
                }
            }

            CxSlider {
                id: moveSlider
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                from: root.windowStart
                to: root.windowEnd
                stepSize: 1
                // Keep slider synced with ViewModel without severing the binding on drag.
                function syncFromVm() {
                    if (!root.previewVm || pressed)
                        return
                    const vmMove = Math.round(root.previewVm.currentMove)
                    value = Math.max(root.windowStart, Math.min(vmMove, root.windowEnd))
                }
                Component.onCompleted: syncFromVm()
                onToChanged: syncFromVm()
                onPressedChanged: if (!pressed) syncFromVm()
                Connections {
                    target: root.previewVm
                    function onCursorChanged() { moveSlider.syncFromVm() }
                    function onLayerRangeChanged() { moveSlider.syncFromVm() }
                }
                enabled: root.previewVm && root.totalMoves > 0
                onMoved: if (root.previewVm) root.previewVm.setCurrentMove(Math.round(value))
            }

            Rectangle {
                id: hoverTooltip
                anchors.bottom: moveSlider.top
                anchors.bottomMargin: 6
                x: {
                    if (!sliderHoverArea.containsMouse)
                        return -100
                    return Math.max(0, Math.min(sliderHoverArea.mouseX - width / 2, parent.width - width))
                }
                width: hoverTimeText.implicitWidth + 14
                height: 22
                radius: Theme.radiusSM
                color: Theme.bgTooltip
                border.width: 1
                border.color: Theme.borderSubtle
                visible: sliderHoverArea.containsMouse && root.totalMoves > 0

                Text {
                    id: hoverTimeText
                    anchors.centerIn: parent
                    text: {
                        if (!sliderHoverArea.containsMouse || !root.previewVm || root.totalMoves <= 0)
                            return ""
                        // Hover maps within the scrub window (upstream slider
                        // hover labels read the move under the cursor).
                        let hoverMove = root.windowStart
                            + (sliderHoverArea.mouseX / Math.max(1, moveSlider.width)) * root.windowSpan
                        hoverMove = Math.max(root.windowStart, Math.min(Math.round(hoverMove), root.windowEnd))
                        return root.previewVm.timeAtMove(hoverMove)
                    }
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeXS
                    font.family: Theme.fontMono
                }
            }

            MouseArea {
                id: sliderHoverArea
                anchors.fill: parent
                hoverEnabled: true
                acceptedButtons: Qt.NoButton
            }
        }

        Label {
            text: root.previewVm ? root.previewVm.currentTime : "0s"
            color: Theme.accentLight
            font.pixelSize: Theme.fontSizeSM
            font.family: Theme.fontMono
            Layout.minimumWidth: 54
            horizontalAlignment: Text.AlignRight
        }

        Label {
            text: root.previewVm ? "/ " + root.previewVm.totalTime : "/ --:--:--"
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
            Layout.minimumWidth: 72
        }

        Label {
            text: root.previewVm ? root.previewVm.currentMoveLabel : "-- / --"
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeXS
            font.family: Theme.fontMono
            Layout.minimumWidth: 86
            horizontalAlignment: Text.AlignRight
        }

        CxStepButton {
            id: nextMoveButton
            label: ">"
            stepValue: 1
            controlEnabled: root.previewVm && root.totalMoves > 0
            onTriggered: root.previewVm.stepCurrentMove(nextMoveButton.stepValue)
        }

        CxStepButton {
            id: nextMajorMoveButton
            label: ">>"
            stepValue: 10
            controlEnabled: root.previewVm && root.totalMoves > 0
            onTriggered: root.previewVm.stepCurrentMove(nextMajorMoveButton.stepValue)
        }
    }
}
