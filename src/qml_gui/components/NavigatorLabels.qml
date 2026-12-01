import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import OWzx

// v5.16 (NAVIGATOR): label overlay + quick camera controls beside the
// bottom-left 3D navigator cube (matches shotScreen/准备页.png & 预览页.png).
Item {
    id: root

    required property var viewport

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
            x: md ? md.x - width / 2 : 0
            y: md ? md.y - height / 2 : 0
            text: md ? (md.kind === "axis" ? md.text : faceText) : ""
            color: Theme.textPrimary
            font.pixelSize: Theme.fontSize13
        }
    }

    // Reference bottom-left circular camera menu + zoom-to-fit buttons sitting
    // right beside the 3D navigator cube (shotScreen/准备页.png & 预览页.png).
    Column {
        id: navQuickButtons
        visible: !!root.viewport && root.viewport.navigatorEnabled
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        anchors.leftMargin: 144
        anchors.bottomMargin: 18
        spacing: 8

        Rectangle {
            id: navViewMenuButton
            width: 28
            height: 28
            radius: 14
            color: navViewMenuMouse.containsMouse ? Theme.bgHover : Theme.tipGlassBg
            border.width: 1
            border.color: navViewMenuMouse.containsMouse ? Theme.sidebarAccent : Theme.tipGlassBorder

            Text {
                anchors.centerIn: parent
                text: "≡"
                color: Theme.tipGlassText
                font.pixelSize: Theme.fontSizeMD
                font.bold: true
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
            id: navFitButton
            width: 28
            height: 28
            radius: 14
            color: navFitMouse.containsMouse ? Theme.bgHover : Theme.tipGlassBg
            border.width: 1
            border.color: navFitMouse.containsMouse ? Theme.sidebarAccent : Theme.tipGlassBorder

            Image {
                anchors.centerIn: parent
                width: 14
                height: 14
                source: "qrc:/qml/assets/icons/search.svg"
                fillMode: Image.PreserveAspectFit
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
