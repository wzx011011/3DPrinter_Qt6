pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import OWzx

ColumnLayout {
    id: root
    required property var vm
    readonly property var ratioPalette: vm ? vm.palette : ({})
    readonly property var ratios: vm ? vm.draft.ratiosPercent : []
    readonly property bool triple: ratios.length === 3
    readonly property int floorPercent: vm ? vm.draft.minimum : 10
    readonly property real span: Math.max(1, 100 - floorPercent * ratios.length)
    readonly property real a: ((ratios[0] || 0) - floorPercent) / span
    readonly property real b: ((ratios[1] || 0) - floorPercent) / span
    spacing: Theme.spacingMD

    Item {
        id: picker
        objectName: root.triple ? "mixedTriangle" : "mixedRatioBar"
        visible: !!root.ratioPalette.cells?.length
        Layout.fillWidth: true
        Layout.preferredHeight: root.triple ? 168 : 40
        Layout.maximumWidth: root.triple ? 280 : 600
        Layout.alignment: Qt.AlignHCenter
        activeFocusOnTab: true
        Accessible.role: Accessible.Slider
        Accessible.name: root.triple ? qsTr("三色比例，方向键调节") : qsTr("双色比例，左右键调节")
        Accessible.description: root.ratios.join("% / ") + "%"
        Keys.onLeftPressed: root.vm.setPercent(1, root.ratios[1] + (root.triple ? 1 : -1))
        Keys.onRightPressed: root.vm.setPercent(1, root.ratios[1] + (root.triple ? -1 : 1))
        Keys.onUpPressed: root.vm.setPercent(0, root.ratios[0] + 1)
        Keys.onDownPressed: root.vm.setPercent(0, root.ratios[0] - 1)

        Canvas {
            id: field
            anchors.fill: parent
            anchors.margins: 8
            property var cells: root.ratioPalette.cells || []
            onCellsChanged: requestPaint()
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                if (!cells.length)
                    return
                const n = root.ratioPalette.steps
                if (!root.triple) {
                    if (n <= 0 || cells.length <= n)
                        return
                    const fill = ctx.createLinearGradient(0, 0, width, 0)
                    for (let i = 0; i <= n; ++i) {
                        if (!cells[i])
                            return
                        fill.addColorStop(i / n, cells[i])
                    }
                    ctx.fillStyle = fill
                    ctx.fillRect(0, 0, width, height)
                    return
                }
                const expectedCells = (n + 1) * (n + 2) / 2
                if (n <= 0 || cells.length < expectedCells)
                    return
                ctx.beginPath()
                ctx.moveTo(width / 2, 0)
                ctx.lineTo(width, height)
                ctx.lineTo(0, height)
                ctx.closePath()
                ctx.clip()
                let cell = 0
                for (let row = 0; row <= n; ++row) {
                    const inset = width * (n - row) / (2 * n)
                    const fill = ctx.createLinearGradient(inset, 0, Math.max(inset + 1, width - inset), 0)
                    for (let j = 0; j <= row; ++j) {
                        const color = cells[cell++]
                        if (!color)
                            return
                        fill.addColorStop(j / Math.max(1, row), color)
                    }
                    ctx.fillStyle = fill
                    ctx.fillRect(0, Math.floor(height * (row - 0.5) / n), width, Math.ceil(height / n) + 1)
                }
            }
        }
        Rectangle {
            anchors.fill: parent
            radius: Theme.radiusSM
            color: "transparent"
            border.color: picker.activeFocus ? Theme.borderFocus : "transparent"
        }
        Rectangle {
            x: field.x + field.width * (root.triple ? 1 - root.b - root.a / 2 : root.b) - width / 2
            y: field.y + field.height * (root.triple ? 1 - root.a : 0.5) - height / 2
            width: 16
            height: 16
            radius: 8
            color: "transparent"
            border.color: Theme.textPrimary
            border.width: 3
            Rectangle {
                anchors.fill: parent
                anchors.margins: 2
                radius: 6
                color: "transparent"
                border.color: Theme.bgElevated
                border.width: 2
            }
        }
        MouseArea {
            anchors.fill: parent
            cursorShape: Qt.CrossCursor
            preventStealing: true
            function applyPoint(mouse) {
                root.vm.pick((mouse.x - field.x) / field.width, (mouse.y - field.y) / field.height)
            }
            onPressed: mouse => { picker.forceActiveFocus(); applyPoint(mouse) }
            onPositionChanged: mouse => { if (pressed) applyPoint(mouse) }
        }
    }

    Text {
        visible: picker.visible
        text: root.triple ? qsTr("上 A · 左 B · 右 C   每卷至少 %1%").arg(root.floorPercent)
                          : qsTr("左 A · 右 B   每卷至少 %1%").arg(root.floorPercent)
        color: Theme.textSecondary
        font.pixelSize: Theme.fontSizeSM
        Layout.alignment: Qt.AlignHCenter
    }
    Text {
        visible: suggestions.count > 0
        text: qsTr("推荐色")
        font.pixelSize: Theme.fontSizeMD
        color: Theme.textPrimary
        font.bold: true
    }
    GridView {
        id: suggestions
        objectName: "mixedRecommendations"
        visible: count > 0
        Layout.fillWidth: true
        Layout.preferredHeight: Math.min(contentHeight, 74)
        cellWidth: 36
        cellHeight: 36
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}
        model: root.ratioPalette.suggestions || []
        delegate: AbstractButton {
            id: item
            required property var modelData
            required property int index
            objectName: "mixedSuggestion" + index
            width: 34
            height: 34
            hoverEnabled: true
            Accessible.name: modelData.description
            ToolTip.visible: hovered || visualFocus
            ToolTip.text: modelData.description + " · " + modelData.color
            background: Rectangle {
                radius: Theme.radiusSM
                color: item.modelData.color
                border.color: item.visualFocus || item.hovered ? Theme.borderFocus : Theme.borderDefault
                border.width: item.hovered || item.visualFocus ? 2 : 1
            }
            onClicked: root.vm.chooseSuggestion(index)
        }
    }
}
