import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import OWzx

// v5.16 (NAVIGATOR): label overlay + quick camera controls beside the
// bottom-left 3D navigator cube (matches shotScreen/准备页.png & 预览页.png).
Item {
    id: root

    required property var viewport
    readonly property real reservedHeight: viewport && viewport.navigatorEnabled
        ? viewport.navigatorSize + viewport.navigatorBottomOffset : 0

    anchors.fill: parent

    Repeater {
        id: labelRepeater
        model: root.viewport ? root.viewport.navigatorLabelCount : 0

        delegate: Text {
            required property int index
            property var md: {
                const v = root.viewport
                if (!v)
                    return null
                const d = v.navigatorLabels
                return index < d.length ? d[index] : null
            }
            property string faceText: {
                const map = {
                    front: qsTr("Front"),
                    back: qsTr("Back"),
                    top: qsTr("Top"),
                    bottom: qsTr("Bottom"),
                    left: qsTr("Left"),
                    right: qsTr("Right")
                }
                return md ? (map[md.text] || md.text) : ""
            }

            visible: md !== null
            opacity: md && md.opacity !== undefined ? md.opacity : 1.0
            x: md ? md.x - width / 2 : 0
            y: md ? md.y - height / 2 : 0
            text: md ? (md.kind === "axis" ? md.text : faceText) : ""
            color: (md && md.kind === "axis" && md.color) ? md.color : Theme.textPrimary
            font.pixelSize: md && md.kind === "axis" ? Theme.fontSizeXS : Theme.fontSizeSM
            font.weight: md && md.kind === "axis" ? Font.Bold : Font.Medium
        }
    }

    // Cohesive floating capsule for quick camera projection/presets + fit-all,
    // tucked tightly beside the bottom-left 3D navigator cube.
    Rectangle {
        id: navQuickButtons
        visible: !!root.viewport && root.viewport.navigatorEnabled
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.leftMargin: 126
        anchors.bottomMargin: 20 + (root.viewport ? root.viewport.navigatorBottomOffset : 0)
        width: 30
        height: 61
        radius: width / 2
        color: Theme.isDark ? Theme.tipGlassBg : Theme.bgPanel
        border.width: 1
        border.color: Theme.isDark ? Theme.tipGlassBorder : Theme.borderSubtle

        Column {
            anchors.fill: parent
            spacing: 0

            Item {
                id: navViewMenuButton
                width: 30
                height: 30

                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 2
                    radius: width / 2
                    color: navViewMenuMouse.pressed ? Theme.bgPressed
                         : navViewMenuMouse.containsMouse ? Theme.bgHover
                         : "transparent"
                    Behavior on color { ColorAnimation { duration: Theme.motionFast } }
                }

                // Crisp vector 3-bar menu icon (replaces raw Unicode "≡").
                Canvas {
                    id: menuGlyphCanvas
                    anchors.centerIn: parent
                    width: 12
                    height: 10
                    antialiasing: true
                    property color strokeColor: navViewMenuMouse.containsMouse ? Theme.accent : Theme.textSecondary
                    onStrokeColorChanged: requestPaint()
                    Connections {
                        target: Theme
                        function onThemeChanged() { menuGlyphCanvas.requestPaint() }
                    }
                    onPaint: {
                        const ctx = getContext("2d")
                        ctx.clearRect(0, 0, width, height)
                        ctx.strokeStyle = strokeColor
                        ctx.lineWidth = 1.5
                        ctx.lineCap = "round"
                        const ys = [1.5, 5.0, 8.5]
                        for (let i = 0; i < ys.length; ++i) {
                            ctx.beginPath()
                            ctx.moveTo(1.0, ys[i])
                            ctx.lineTo(width - 1.0, ys[i])
                            ctx.stroke()
                        }
                    }
                }

                MouseArea {
                    id: navViewMenuMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: navViewMenu.popup(navViewMenuButton, 0, -navViewMenu.implicitHeight - 4)
                }

                ToolTip.visible: navViewMenuMouse.containsMouse
                ToolTip.text: qsTr("视角与投影")
                ToolTip.delay: 400
            }

            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                width: 16
                height: 1
                color: Theme.separator
            }

            Item {
                id: navFitButton
                width: 30
                height: 30

                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 2
                    radius: width / 2
                    color: navFitMouse.pressed ? Theme.bgPressed
                         : navFitMouse.containsMouse ? Theme.bgHover
                         : "transparent"
                    Behavior on color { ColorAnimation { duration: Theme.motionFast } }
                }

                Image {
                    anchors.centerIn: parent
                    width: 14
                    height: 14
                    source: "qrc:/qml/assets/icons/editgcode_search.svg"
                    fillMode: Image.PreserveAspectFit
                    opacity: navFitMouse.containsMouse ? 1.0 : 0.78
                }

                MouseArea {
                    id: navFitMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    cursorShape: Qt.PointingHandCursor
                    onClicked: {
                        if (!root.viewport)
                            return
                        if (root.viewport.canvasType === GLViewport.CanvasPreview)
                            root.viewport.requestPreviewFit()
                        else
                            root.viewport.requestFitAllPlates()
                    }
                }

                ToolTip.visible: navFitMouse.containsMouse
                ToolTip.text: qsTr("适配全部视图")
                ToolTip.delay: 400
            }
        }
    }

    CxMenu {
        id: navViewMenu

        CxMenuItem {
            text: root.viewport && root.viewport.orthographicCamera
                  ? qsTr("切换为透视视角") : qsTr("切换为正交视角")
            onTriggered: if (root.viewport) root.viewport.orthographicCamera = !root.viewport.orthographicCamera
        }
        MenuSeparator {}
        CxMenuItem {
            text: qsTr("等轴视图")
            onTriggered: if (root.viewport) root.viewport.requestViewPreset(3)
        }
        CxMenuItem {
            text: qsTr("顶视图")
            onTriggered: if (root.viewport) root.viewport.requestViewPreset(0)
        }
        CxMenuItem {
            text: qsTr("前视图")
            onTriggered: if (root.viewport) root.viewport.requestViewPreset(1)
        }
        CxMenuItem {
            text: qsTr("右视图")
            onTriggered: if (root.viewport) root.viewport.requestViewPreset(2)
        }
        MenuSeparator {}
        CxMenuItem {
            text: qsTr("适配全部平板")
            onTriggered: {
                if (!root.viewport)
                    return
                if (root.viewport.canvasType === GLViewport.CanvasPreview)
                    root.viewport.requestPreviewFit()
                else
                    root.viewport.requestFitAllPlates()
            }
        }
    }
}
