import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

Item {
    id: root
    required property var previewVm

    property int totalMoves: root.previewVm ? root.previewVm.moveCount : 0
    property int toolChangeCount: root.previewVm ? root.previewVm.toolChangePositionCount() : 0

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

                Repeater {
                    model: root.toolChangeCount
                    delegate: Rectangle {
                        required property int index
                        visible: root.totalMoves > 0
                        x: root.totalMoves > 0
                           ? (root.previewVm.toolChangePositionAt(index) / root.totalMoves) * toolBand.width
                           : 0
                        width: {
                            if (!root.previewVm || root.totalMoves <= 0)
                                return 0
                            const nextPos = index + 1 < root.toolChangeCount
                                ? root.previewVm.toolChangePositionAt(index + 1)
                                : root.totalMoves
                            return ((nextPos - root.previewVm.toolChangePositionAt(index)) / root.totalMoves) * toolBand.width
                        }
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
                from: 0
                to: Math.max(0, root.totalMoves)
                stepSize: 1
                // Keep slider synced with ViewModel without severing the binding on drag.
                function syncFromVm() {
                    if (!root.previewVm || pressed)
                        return
                    value = root.previewVm.currentMove
                }
                Component.onCompleted: syncFromVm()
                onToChanged: syncFromVm()
                onPressedChanged: if (!pressed) syncFromVm()
                Connections {
                    target: root.previewVm
                    function onCursorChanged() { moveSlider.syncFromVm() }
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
                        let hoverMove = (sliderHoverArea.mouseX / Math.max(1, moveSlider.width)) * root.totalMoves
                        hoverMove = Math.max(0, Math.min(Math.round(hoverMove), root.totalMoves))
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
