import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import OWzx

// MP9 (dev plan 多盘 2026-10-20): the Select Plate rail — upstream
// _render_imgui_select_plate_toolbar (GLCanvas3D.cpp:8909-9330): a vertical
// rail on the canvas' left edge with a "Slice All" header and one thumbnail
// button per plate. Layout follows upstream (left edge, 100px-class
// thumbnails, state badges, empty plates dimmed); colors are brand Theme
// tokens per the 2026-10-07 ruling. MP9-followup completes the badge set:
// the slicing badge shows the live percent (per-plate service data,
// NOT the plateRailModel — per-percent model rebuilds would re-decode every
// thumbnail) and a persistent 切片失败 badge rides the VM's failed-plate set
// (latched at sliceFailed, cleared on that plate's next success).
Rectangle {
    id: root

    property var editorVm: null
    /// (plateIndex) => void — PreparePage owns the activation semantics
    /// (sliced -> jump to preview; unsliced non-empty -> switch + slice).
    property var plateActivated: null

    readonly property var percentages: Backend.sliceService.sliceActivity.percentages ?? ({})
    readonly property bool canSwitch: !Backend.sliceService.slicing || Backend.sliceService.sliceActivity.automatic === true
    readonly property var railModel: editorVm ? editorVm.plateRailModel : []
    readonly property int slicedCount: {
        let n = 0
        for (let i = 0; i < railModel.length; ++i)
            if (railModel[i].sliced) ++n
        return n
    }

    width: 116
    // The rail sizes to its content but never past the canvas; beyond that
    // the plate list scrolls (upstream's select-plate toolbar scrolls when it
    // outgrows the canvas). It used to have no height at all, so with four
    // or more plates the buttons ran off the bottom of the viewport.
    property real topInset: 0
    property real bottomInset: 0
    readonly property real maxHeight: parent ? Math.max(0, parent.height - topInset - bottomInset - 24) : 600
    height: Math.min(header.implicitHeight + plateColumn.implicitHeight + 6 + 16, maxHeight)
    radius: 8
    color: Theme.bgCard
    border.color: Theme.borderSubtle
    border.width: 1
    opacity: railModel.length > 0 ? 1.0 : 0.0
    visible: railModel.length > 1  // single plate: the rail adds nothing

    Column {
        id: header
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: 8
        spacing: 6

        // Header: Slice All (upstream EVT_GLTOOLBAR_SLICE_ALL stats button).
        Rectangle {
            id: sliceAllButton
            objectName: "railSliceAll"
            width: parent.width
            height: 30
            radius: Theme.radiusMD
            // NOTE: not the built-in `enabled` — the gating flag needs its own
            // name so the MouseArea/focus handlers can read it unshadowed.
            readonly property bool sliceAllEnabled: root.editorVm && root.editorVm.canSliceAll
            enabled: sliceAllEnabled
            readonly property bool hovered: sliceAllMouse.containsMouse
            readonly property bool pressed: sliceAllMouse.pressed
            activeFocusOnTab: true
            opacity: sliceAllEnabled ? 1.0 : 0.5
            color: pressed && sliceAllEnabled ? Theme.accentDark
                 : hovered && sliceAllEnabled ? Theme.accentLight : Theme.accent
            border.width: activeFocus ? 2 : 0
            border.color: Theme.textOnAccent

            Text {
                anchors.centerIn: parent
                text: qsTr("全部切片")
                color: Theme.textOnAccent
                font.pixelSize: Theme.fontSizeSM
                font.bold: true
            }
            MouseArea {
                id: sliceAllMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: sliceAllButton.sliceAllEnabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                onClicked: if (sliceAllButton.sliceAllEnabled && root.editorVm) root.editorVm.requestSliceAll()
            }
            Keys.onReturnPressed: if (sliceAllButton.sliceAllEnabled && root.editorVm) root.editorVm.requestSliceAll()
            Keys.onEnterPressed: if (sliceAllButton.sliceAllEnabled && root.editorVm) root.editorVm.requestSliceAll()
            Keys.onSpacePressed: if (sliceAllButton.sliceAllEnabled && root.editorVm) root.editorVm.requestSliceAll()

            ToolTip.visible: hovered && !sliceAllEnabled && !!root.editorVm && root.editorVm.isSlicing()
            ToolTip.text: qsTr("切片进行中")
            ToolTip.delay: 400

            Accessible.role: Accessible.Button
            Accessible.name: qsTr("全部切片")
            Accessible.onPressAction: if (sliceAllButton.sliceAllEnabled && root.editorVm) root.editorVm.requestSliceAll()
        }

        Text {
            width: parent.width
            horizontalAlignment: Text.AlignHCenter
            // Upstream stats item: sliced/total across the plates.
            text: qsTr("%1/%2 已切片").arg(root.slicedCount).arg(root.railModel.length)
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeXS
        }
    }

    Flickable {
        id: plateFlick
        objectName: "preparePlateList"
        function reveal(index) {
            const card = plates.itemAt(index)
            if (!card || height <= 0 || moving)
                return
            const top = index * (card.height + plateColumn.spacing)
            if (top < contentY)
                contentY = top
            else if (top + card.height > contentY + height)
                contentY = Math.min(top, top + card.height - height)
        }
        Connections {
            target: root.editorVm
            function onCurrentPlateIndexChanged() {
                Qt.callLater(plateFlick.reveal, root.editorVm.currentPlateIndex)
            }
        }
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: header.bottom
        anchors.bottom: parent.bottom
        anchors.margins: 8
        anchors.topMargin: 6
        clip: true
        contentHeight: plateColumn.implicitHeight
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        Column {
            id: plateColumn
            width: plateFlick.width
            spacing: 6

            Repeater {
                id: plates
                // The list is a value snapshot. Replacing the Repeater model
                // on every thumbnail arrival destroys focused buttons.
                model: root.railModel.length

                delegate: Rectangle {
                    id: plateButton
                    required property int index
                    readonly property var plate: root.railModel[index] ?? ({name: "", thumb: "", failed: false, sliced: false})
                    objectName: "preparePlateCard" + index
                    enabled: root.canSwitch
                    onActiveFocusChanged: if (activeFocus) plateFlick.reveal(index)
                    readonly property int percent: root.percentages[index] ?? -1
                    width: parent.width
                    height: 104
                    radius: 6
                    // Upstream dims empty plates (no printable instances).
                    opacity: !enabled ? 0.7 : plateButton.plate.objectCount > 0 ? 1.0 : 0.55
                    activeFocusOnTab: true
                    color: plateMouse.pressed ? Theme.bgHover
                         : plateMouse.containsMouse ? Theme.bgElevated : "transparent"
                    border.width: activeFocus ? 2
                                : plateButton.plate.current ? 2 : 1
                    border.color: activeFocus ? Theme.borderFocus
                                : plateButton.plate.current ? Theme.accent : Theme.borderSubtle

                    Keys.onReturnPressed:
                        if (root.plateActivated) root.plateActivated(plateButton.index)
                    Keys.onEnterPressed:
                        if (root.plateActivated) root.plateActivated(plateButton.index)
                    Keys.onSpacePressed:
                        if (root.plateActivated) root.plateActivated(plateButton.index)

                    Accessible.role: Accessible.Button
                    Accessible.name: plateButton.plate.name
                    Accessible.onPressAction:
                        if (root.plateActivated) root.plateActivated(plateButton.index)

                    Image {
                        id: thumb
                        anchors.fill: parent
                        anchors.margins: 6
                        anchors.bottomMargin: plateName.height + 6
                        fillMode: Image.PreserveAspectFit
                        source: plateButton.plate.thumb
                                ? "data:image/png;base64," + plateButton.plate.thumb : ""
                        visible: plateButton.plate.thumb !== ""
                    }

                    Text {
                        id: plateName
                        anchors.left: parent.left
                        anchors.bottom: parent.bottom
                        anchors.margins: 4
                        width: parent.width - 8
                        text: plateButton.plate.name
                        elide: Text.ElideRight
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                    }

                    // State badge (upstream SLICED / SLICING overlays,
                    // GLCanvas3D.cpp:9281-9310). The slicing variant carries the
                    // live percent; upstream renders the percentage inside the
                    // spinner badge (:9296-9304).
                    Rectangle {
                        visible: plateButton.plate.sliced || plateButton.percent >= 0
                        anchors.top: parent.top
                        anchors.right: parent.right
                        anchors.margins: 4
                        width: badgeText.implicitWidth + 10
                        height: 16
                        radius: 8
                        color: plateButton.plate.sliced ? Theme.accent : Theme.markerOrange
                        Text {
                            id: badgeText
                            anchors.centerIn: parent
                            text: plateButton.plate.sliced
                                  ? qsTr("已切片")
                                  : qsTr("%1%").arg(plateButton.percent)
                            color: Theme.textOnAccent
                            font.pixelSize: Theme.fontSizeXS
                        }
                    }

                    // Persistent failure badge (upstream SLICE_FAILED, latched
                    // until the plate re-slices successfully). Hidden while a
                    // new run is in flight or a valid result exists.
                    Rectangle {
                        visible: plateButton.plate.failed
                                 && plateButton.percent < 0
                                 && !plateButton.plate.sliced
                        anchors.top: parent.top
                        anchors.right: parent.right
                        anchors.margins: 4
                        width: failedText.implicitWidth + 10
                        height: 16
                        radius: 8
                        color: Theme.markerRed
                        Text {
                            id: failedText
                            anchors.centerIn: parent
                            text: qsTr("切片失败")
                            color: Theme.textOnAccent
                            font.pixelSize: Theme.fontSizeXS
                        }
                    }

                    MouseArea {
                        id: plateMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (root.plateActivated)
                                root.plateActivated(plateButton.index)
                        }
                    }
                }
            }
        }
    }
}
