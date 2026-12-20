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
    // Scrub window (inclusive move indices). Guarded reads keep the shell
    // test mocks (which carry only a subset of the VM API) loadable.
    readonly property int windowStart: root.previewVm && root.previewVm.moveWindowStart !== undefined
                                       ? root.previewVm.moveWindowStart : 0
    readonly property int windowEnd: root.previewVm && root.previewVm.moveWindowEnd !== undefined
                                     ? Math.max(root.windowStart, root.previewVm.moveWindowEnd) : 0
    readonly property int windowSpan: Math.max(1, root.windowEnd - root.windowStart)

    // Reserve a usable scrub track before fitting all ten controls on one row.
    readonly property real singleRowWidth: prevMajorMoveButton.preferredWidth + prevMoveButton.preferredWidth
        + nextMoveButton.preferredWidth + nextMajorMoveButton.preferredWidth
        + playPauseButton.implicitWidth + speedCombo.implicitWidth + 9 * controls.columnSpacing
        + currentTimeLabel.Layout.minimumWidth + totalTimeLabel.Layout.minimumWidth
        + moveLabel.Layout.minimumWidth + 3 * prevMoveButton.preferredWidth
    readonly property bool compactRows: width < singleRowWidth
    implicitHeight: controls.implicitHeight

    GridLayout {
        id: controls
        anchors.fill: parent
        columns: root.compactRows ? 5 : 10
        columnSpacing: 6
        rowSpacing: Theme.spacingXS

        CxStepButton {
            id: prevMajorMoveButton
            objectName: "previewPrevMajorMoveButton"
            label: "<<"
            stepValue: -10
            controlEnabled: root.previewVm && root.totalMoves > 0
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("后退 10 步")
            Accessible.focusable: prevMajorMoveButton.controlEnabled
            Accessible.focused: prevMajorMoveButton.activeFocus
            Accessible.onPressAction: if (prevMajorMoveButton.controlEnabled) prevMajorMoveButton.triggered()
            onTriggered: root.previewVm.stepCurrentMove(prevMajorMoveButton.stepValue)
        }

        CxStepButton {
            id: prevMoveButton
            objectName: "previewPrevMoveButton"
            label: "<"
            stepValue: -1
            controlEnabled: root.previewVm && root.totalMoves > 0
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("上一步")
            Accessible.focusable: prevMoveButton.controlEnabled
            Accessible.focused: prevMoveButton.activeFocus
            Accessible.onPressAction: if (prevMoveButton.controlEnabled) prevMoveButton.triggered()
            onTriggered: root.previewVm.stepCurrentMove(prevMoveButton.stepValue)
        }

        CxButton {
            id: playPauseButton
            objectName: "previewPlayPauseButton"
            text: root.previewVm && root.previewVm.isPlaying ? qsTr("暂停") : qsTr("播放")
            compact: true
            implicitWidth: 52
            enabled: root.previewVm && root.totalMoves > 0
            Accessible.name: root.previewVm && root.previewVm.isPlaying ? qsTr("暂停预览播放") : qsTr("开始预览播放")
            onClicked: if (root.previewVm) root.previewVm.togglePlayPause()
        }

        // 上游无时间轴播放（GCodeViewer/IMSlider 无任何播放设施），OWzx 增强：
        // 播放速度档。ViewModel 侧夹取 [0.25,8] 并即时重算播放节拍；此处只列
        // 常用档（0.5x/1x/2x/4x），窄体 64px 不挤右侧时间标签。
        CxComboBox {
            id: speedCombo
            objectName: "previewSpeedCombo"
            readonly property var speedSteps: [0.5, 1, 2, 4]
            model: ["0.5x", "1x", "2x", "4x"]
            implicitWidth: 64
            enabled: root.previewVm && root.totalMoves > 0
            Accessible.name: qsTr("播放速度")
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
                // Leave the scrubber's opaque selection track unobstructed.
                anchors.topMargin: Theme.spacingXS
                visible: changeStripes.count > 0

                Rectangle {
                    anchors.fill: parent
                    radius: Theme.radiusSM
                    color: Theme.borderSubtle
                }

                // Tool-change stripes mapped INSIDE the scrub window (upstream
                // SetSelectionSpan marks the layer-window span of the moves
                // slider). Stripes fully outside the window hide.
                Repeater {
                    id: changeStripes
                    model: root.previewVm ? root.previewVm.toolChangeBands : null
                    delegate: Rectangle {
                        required property int index
                        required property int startMove
                        required property int endMove
                        required property int extruderId
                        required property string toolColor
                        objectName: "previewMoveBand" + index
                        readonly property int clampedStart: Math.max(root.windowStart, Math.min(startMove, root.windowEnd))
                        readonly property int clampedEnd: Math.max(root.windowStart, Math.min(endMove, root.windowEnd))
                        visible: root.totalMoves > 0 && clampedEnd > clampedStart
                        x: (clampedStart - root.windowStart) / root.windowSpan * toolBand.width
                        width: (clampedEnd - clampedStart) / root.windowSpan * toolBand.width
                        height: toolBand.height
                        radius: Theme.radiusSM
                        color: toolColor
                    }
                }
            }

            CxSlider {
                id: moveSlider
                objectName: "previewMoveSlider"
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                from: root.windowStart
                to: root.windowEnd
                stepSize: 1
                property bool _syncingFromVm: false
                property real _lastFrom: 0
                property real _lastTo: 0
                Accessible.role: Accessible.Slider
                Accessible.name: qsTr("移动进度")
                Accessible.description: root.previewVm && root.totalMoves > 0
                    ? qsTr("%1，%2").arg(root.previewVm.currentMoveLabel).arg(root.previewVm.currentTime)
                    : qsTr("无预览轨迹数据")
                Accessible.focusable: moveSlider.enabled
                Accessible.focused: moveSlider.activeFocus
                Accessible.onIncreaseAction: {
                    if (root.previewVm && root.totalMoves > 0)
                        root.previewVm.stepCurrentMove(1)
                }
                Accessible.onDecreaseAction: {
                    if (root.previewVm && root.totalMoves > 0)
                        root.previewVm.stepCurrentMove(-1)
                }
                // Keep slider synced with ViewModel without severing the binding on drag.
                function syncFromVm() {
                    if (!root.previewVm)
                        return
                    moveSlider._lastFrom = moveSlider.from
                    moveSlider._lastTo = moveSlider.to
                    if (moveSlider.pressed)
                        return
                    const vmMove = Math.round(root.previewVm.currentMove)
                    const clamped = Math.max(root.windowStart, Math.min(vmMove, root.windowEnd))
                    if (Math.round(moveSlider.value) !== clamped) {
                        moveSlider._syncingFromVm = true
                        moveSlider.value = clamped
                        moveSlider._syncingFromVm = false
                    }
                }
                function commitMove(rawValue) {
                    if (moveSlider._syncingFromVm || !root.previewVm || root.totalMoves <= 0)
                        return
                    const target = Math.max(root.windowStart, Math.min(Math.round(rawValue), root.windowEnd))
                    if (target !== Math.round(root.previewVm.currentMove))
                        root.previewVm.setCurrentMove(target)
                    // Clamp AX out-of-range writes back immediately even when
                    // PreviewViewModel::setCurrentMove is a no-op.
                    moveSlider.syncFromVm()
                }
                Component.onCompleted: syncFromVm()
                onFromChanged: syncFromVm()
                onToChanged: syncFromVm()
                onPressedChanged: if (!pressed) syncFromVm()
                Connections {
                    target: root.previewVm
                    function onCursorChanged() { moveSlider.syncFromVm() }
                    function onLayerRangeChanged() { moveSlider.syncFromVm() }
                }
                enabled: root.previewVm && root.totalMoves > 0
                onMoved: moveSlider.commitMove(moveSlider.value)
                // AX setCurrentValue updates property "value" without emitting moved().
                onValueChanged: {
                    if (moveSlider._syncingFromVm || !root.previewVm || root.totalMoves <= 0)
                        return
                    if (moveSlider.from !== moveSlider._lastFrom
                            || moveSlider.to !== moveSlider._lastTo)
                        return
                    moveSlider.commitMove(moveSlider.value)
                }
                Keys.onPressed: function(event) {
                    if (!root.previewVm || root.totalMoves <= 0)
                        return
                    const accelerated = (event.modifiers & (Qt.ShiftModifier | Qt.ControlModifier)) !== 0
                    const step = accelerated ? 5 : 1
                    switch (event.key) {
                    case Qt.Key_Left:
                        root.previewVm.stepCurrentMove(-step)
                        event.accepted = true
                        break
                    case Qt.Key_Right:
                        root.previewVm.stepCurrentMove(step)
                        event.accepted = true
                        break
                    case Qt.Key_PageDown:
                        root.previewVm.stepCurrentMove(-10)
                        event.accepted = true
                        break
                    case Qt.Key_PageUp:
                        root.previewVm.stepCurrentMove(10)
                        event.accepted = true
                        break
                    case Qt.Key_Home:
                        root.previewVm.setCurrentMove(root.windowStart)
                        event.accepted = true
                        break
                    case Qt.Key_End:
                        root.previewVm.setCurrentMove(root.windowEnd)
                        event.accepted = true
                        break
                    }
                }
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
            id: currentTimeLabel
            text: root.previewVm ? root.previewVm.currentTime : "0s"
            color: Theme.accentLight
            font.pixelSize: Theme.fontSizeSM
            font.family: Theme.fontMono
            Layout.minimumWidth: 54
            horizontalAlignment: Text.AlignRight
        }

        Label {
            id: totalTimeLabel
            text: root.previewVm ? "/ " + root.previewVm.totalTime : "/ --:--:--"
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
            Layout.minimumWidth: 72
        }

        Label {
            id: moveLabel
            text: root.previewVm ? root.previewVm.currentMoveLabel : "-- / --"
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeXS
            font.family: Theme.fontMono
            Layout.minimumWidth: 86
            horizontalAlignment: Text.AlignRight
        }

        CxStepButton {
            id: nextMoveButton
            objectName: "previewNextMoveButton"
            label: ">"
            stepValue: 1
            controlEnabled: root.previewVm && root.totalMoves > 0
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("下一步")
            Accessible.focusable: nextMoveButton.controlEnabled
            Accessible.focused: nextMoveButton.activeFocus
            Accessible.onPressAction: if (nextMoveButton.controlEnabled) nextMoveButton.triggered()
            onTriggered: root.previewVm.stepCurrentMove(nextMoveButton.stepValue)
        }

        CxStepButton {
            id: nextMajorMoveButton
            objectName: "previewNextMajorMoveButton"
            label: ">>"
            stepValue: 10
            controlEnabled: root.previewVm && root.totalMoves > 0
            Accessible.role: Accessible.Button
            Accessible.name: qsTr("前进 10 步")
            Accessible.focusable: nextMajorMoveButton.controlEnabled
            Accessible.focused: nextMajorMoveButton.activeFocus
            Accessible.onPressAction: if (nextMajorMoveButton.controlEnabled) nextMajorMoveButton.triggered()
            onTriggered: root.previewVm.stepCurrentMove(nextMajorMoveButton.stepValue)
        }
    }
}
