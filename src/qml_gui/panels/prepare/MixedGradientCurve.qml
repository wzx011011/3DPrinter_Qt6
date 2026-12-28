pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import OWzx

ColumnLayout {
    id: root
    required property var vm
    readonly property var draft: vm ? vm.draft : ({})
    readonly property var preview: vm ? vm.preview : ({})
    readonly property var points: draft.curveAnchors || []
    spacing: Theme.spacingSM

    RowLayout {
        Layout.fillWidth: true
        CxCheckBox {
            objectName: "mixedFilamentPerPartToggle"
            text: qsTr("逐零件渐变")
            checked: !!root.draft.perPart
            onToggled: root.vm.setPerPart(checked)
        }
        Item { Layout.fillWidth: true }
        CxButton {
            objectName: "mixedReverse"
            cxStyle: CxButton.Style.Secondary
            text: root.draft.gradientDirection ? qsTr("反转 B → A") : qsTr("反转 A → B")
            onClicked: root.vm.reverseGradient()
        }
        CxButton {
            objectName: "mixedResetCurve"
            cxStyle: CxButton.Style.Ghost
            text: qsTr("恢复线性")
            onClicked: root.vm.resetCurve()
        }
    }
    Text {
        Layout.fillWidth: true
        text: qsTr("横轴为从底部到顶部的高度，纵轴为 A 的比例。单击添加锚点，拖动调整，双击删除。")
        wrapMode: Text.Wrap
        color: Theme.textSecondary
        font.pixelSize: Theme.fontSizeSM
    }
    Rectangle {
        id: graph
        objectName: "mixedFilamentCurveEditor"
        Layout.fillWidth: true
        Layout.preferredHeight: 128
        radius: Theme.radiusSM
        color: Theme.bgInset
        border.color: activeFocus ? Theme.borderFocus : Theme.borderSubtle
        activeFocusOnTab: true
        Accessible.name: qsTr("高度曲线")
        property int selected: 0
        function shift(dx, dy) {
            const anchor = root.points[selected]
            if (anchor)
                root.vm.moveAnchor(selected, anchor.x + dx, anchor.y + dy)
        }
        Keys.onUpPressed: shift(0, 0.01)
        Keys.onDownPressed: shift(0, -0.01)
        Keys.onLeftPressed: shift(-0.01, 0)
        Keys.onRightPressed: shift(0.01, 0)
        Keys.onDeletePressed: { root.vm.removeAnchor(selected); selected = 0 }
        Keys.onSpacePressed: selected = (selected + 1) % Math.max(1, root.points.length)
        Canvas {
            id: plot
            anchors.fill: parent
            anchors.margins: Theme.insetMD
            property var samples: root.preview.curve || []
            property var points: root.points
            property int selected: graph.selected
            property color ink: Theme.sidebarAccent
            onInkChanged: requestPaint()
            onSamplesChanged: requestPaint()
            onPointsChanged: requestPaint()
            onSelectedChanged: requestPaint()
            function py(ratio) { return height * (0.9 - ratio) / 0.8 }
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                ctx.strokeStyle = Theme.borderDefault
                ctx.lineWidth = 1
                for (let i = 1; i < 4; ++i) {
                    ctx.beginPath()
                    ctx.moveTo(0, i * height / 4)
                    ctx.lineTo(width, i * height / 4)
                    ctx.stroke()
                }
                ctx.strokeStyle = ink
                ctx.lineWidth = 2
                if (samples.length < 2)
                    return
                ctx.beginPath()
                for (let j = 0; j < samples.length; ++j)
                    ctx.lineTo(j * width / (samples.length - 1), py(samples[j]))
                ctx.stroke()
            }
        }
        Repeater {
            model: root.points
            Rectangle {
                required property var modelData
                required property int index
                x: plot.x + modelData.x * plot.width - width / 2
                y: plot.y + plot.py(modelData.y) - height / 2
                width: 12
                height: 12
                radius: 6
                color: graph.selected === index ? Theme.sidebarAccent : Theme.bgElevated
                border.color: Theme.sidebarAccent
                border.width: 2
            }
        }
        MouseArea {
            anchors.fill: parent
            preventStealing: true
            cursorShape: Qt.CrossCursor
            property int dragIndex: -1
            function hit(mouse) {
                return root.points.findIndex(p => Math.abs(mouse.x - plot.x - p.x * plot.width) < 10
                                           && Math.abs(mouse.y - plot.y - plot.py(p.y)) < 10)
            }
            function edit(mouse) {
                return root.vm.moveAnchor(dragIndex, (mouse.x - plot.x) / plot.width,
                                          0.9 - 0.8 * (mouse.y - plot.y) / plot.height)
            }
            onPressed: mouse => {
                graph.forceActiveFocus()
                dragIndex = hit(mouse)
                if (dragIndex < 0)
                    dragIndex = edit(mouse)
                graph.selected = dragIndex
            }
            onPositionChanged: mouse => { if (pressed && dragIndex >= 0) edit(mouse) }
            onReleased: dragIndex = -1
            onCanceled: dragIndex = -1
            onDoubleClicked: mouse => { root.vm.removeAnchor(hit(mouse)); graph.selected = 0 }
        }
    }
    Row {
        Layout.fillWidth: true
        Layout.preferredHeight: 16
        Repeater {
            id: stops
            model: root.preview.ramp || []
            Rectangle {
                required property string modelData
                color: modelData
                width: parent.width / Math.max(1, stops.count)
                height: parent.height
            }
        }
    }
    RowLayout {
        Layout.fillWidth: true
        Text { text: qsTr("底部"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeSM }
        CxSlider {
            objectName: "mixedSampleHeight"
            Layout.fillWidth: true
            from: 0
            to: 100
            stepSize: 1
            value: root.draft.sample || 0
            onMoved: root.vm.setSample(value)
        }
        Text { text: qsTr("顶部"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeSM }
    }
    Text {
        objectName: "mixedGradientWarning"
        visible: !!root.vm && !root.vm.pool.sublayers && !root.draft.enableSublayers
        text: qsTr("混色子层已关闭。整层切片不会打印渐变，仍可保存配方。")
        Layout.fillWidth: true
        wrapMode: Text.Wrap
        color: Theme.statusWarning
        font.pixelSize: Theme.fontSizeSM
    }
    CxCheckBox {
        objectName: "mixedEnableSublayers"
        visible: !!root.vm && !root.vm.pool.sublayers
        checked: !!root.draft.enableSublayers
        text: qsTr("保存时启用全局混色子层")
        onToggled: root.vm.setEnableSublayers(checked)
    }
}
