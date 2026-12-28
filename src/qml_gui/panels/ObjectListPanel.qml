pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQml.Models
import OWzx

// ─────────────────────────────────────────────────────────────────────────────
// ObjectListPanel.qml — X6 object-list panel (spec: 开发计划 §6c X6; upstream
// truth: docs/ui-reference/object-list-parity.md).
//
// Upstream position parity (Plater.cpp:3234, 3243-3245): the ObjectList is a
// section INSIDE the settings sidebar (above the params area, below the
// search bar), not a standalone right rail. This panel mounts into
// LeftSidebar between the sliced-info card and the params panel and rides
// DockableSidebar's left/right docking -- same-position parity with the
// upstream sidebar section.
//
// Data: EditorViewModel.sceneTreeModel (SceneTreeModel, a mirror of upstream
// ObjectDataViewModel: plates -> objects -> volumes + Instances -> Instance N).
// All mutations route back through the VM's undo-wired invokables
// (renameObject / moveObject / toggleObjectPrintableAt / toggleInstancePrintable
// -- RenameCommand / MoveObjectCommand / PrintableCommand; upstream
// "Rename Object" / "Object order changed" / anonymous printable snapshots).
//
// Cx* discipline (X2): the only hand-drawn visuals here are the row cells
// themselves (text + highlight rectangles + the expander glyph); every
// interactive control is a system control (CxIconButton, CxTextField).
//
// Known deviations (registered in object-list-parity.md §7, not re-derived
// here): layer/settings/info rows live in dialogs + canvas gizmos; volume
// rows are read-only (no renameVolume/moveVolume service surface); plate
// rename stays on the canvas pencil; double-click zoom needs a
// selection-scoped fit channel (panel double-click only re-selects).
// ─────────────────────────────────────────────────────────────────────────────
Rectangle {
    id: root

    required property var editorVm

    // Resolved by the panel itself through the shared VM surface (the same
    // synchronizeViewportContext the canvas right-click uses); bubbled up so
    // PreparePage can popup the SAME PrepareContextMenus instance the canvas
    // uses (= upstream "object list and canvas share one menu family",
    // parity doc §6). Coordinates are scene coordinates.
    signal contextMenuResolved(int family, real menuX, real menuY)

    // Upstream node-type ids (SceneTreeModel::NodeType mirrors
    // ObjectDataViewModel.hpp:25-36; kept as literals because the model type
    // is not QML-registered).
    readonly property int nodePlate: 1
    readonly property int nodeObject: 2
    readonly property int nodeVolume: 4
    readonly property int nodeInstanceRoot: 8
    readonly property int nodeInstance: 16

    // ViewportContextTarget ids (ViewportContextHit.h) for the context-menu
    // routing (same values the canvas contextMenuRequested forwards).
    readonly property int targetObject: 0
    readonly property int targetPart: 1
    readonly property int targetPlate: 2

    readonly property int rowHeight: 26

    // Emitted after _selectRow routes a row click: the objects-mode params
    // host follows the clicked NODE TYPE (Orca ParamsPanel::set_active_tab
    // picks the model tab by selection type — plate row → plate settings,
    // object row → the object page set).
    signal treeRowActivated(int nodeType, int plateIndex, int sourceObjectIndex)

    color: Theme.bgElevated
    radius: Theme.radiusSM
    border.width: 1
    border.color: Theme.bgPressed

    // ── inline rename state ──────────────────────────────────────────────────
    // Upstream rename entry = the shared context menu's "Rename" item
    // (GUI_Factories.cpp:1422 append_menu_item_rename -> rename_item,
    // GUI_ObjectList.cpp:6080). Set from outside (canvas menu OR panel row
    // menu) via beginRenameSelection(); -1 = no edit in flight.
    property int editingSourceIndex: -1
    function beginRenameSelection() {
        if (!root.editorVm)
            return
        const idx = root.editorVm.selectedSourceObjectIndex
        if (idx >= 0)
            root.editingSourceIndex = idx
    }

    // ── expansion persistence across model resets ────────────────────────────
    // The VM topology cluster (projectChanged relay) rebuilds the model on
    // every mutation, and a reset collapses the whole view. Upstream wx list
    // cells never collapse on rename, so expansion is remembered per node
    // identity (plate/object/instance-root key) and re-applied after each
    // reset. Defaults mirror the upstream fresh-load look: plates expanded
    // (their objects visible), object children collapsed.
    property var _userExpansion: ({})   // key -> true(expanded)/false(collapsed)

    function _expansionKey(type, plateIdx, srcIdx) {
        if (type === root.nodePlate)
            return "p" + plateIdx
        if (type === root.nodeObject)
            return "o" + srcIdx
        if (type === root.nodeInstanceRoot)
            return "ir" + srcIdx
        return ""
    }

    function _reapplyExpansion() {
        const m = treeView.model
        if (!m || !root.editorVm)
            return
        // Expanding a parent inserts its children immediately after it. Walk
        // the flattened tree in order so earlier plates cannot shift later
        // plate rows out of the scan, and leaves are never retried.
        for (let row = 0; row < treeView.rows; ++row) {
            const idx = treeView.index(row, 0)
            const type = m.nodeTypeAt(idx)
            const key = root._expansionKey(type, m.plateIndexAt(idx), m.sourceObjectIndexAt(idx))
            if (!key)
                continue
            const want = key in root._userExpansion ? root._userExpansion[key] : type === root.nodePlate
            if (want !== treeView.isExpanded(row)) {
                if (want) treeView.expand(row)
                else treeView.collapse(row)
            }
        }
    }

    // A queued Qt.callLater can outlive the panel when a window closes
    // during reset. Own the deferred layout pass with the tree instead.
    Timer {
        id: expansionAfterReset
        interval: 0
        onTriggered: {
            root._reapplyExpansion()
            // A reset clears the selection model's current index. Focus can
            // stay in the tree when a focused row button is recycled.
            treeView.ensureKeyboardRow()
        }
    }
    Connections {
        target: treeView.model
        function onModelReset() { expansionAfterReset.restart() }
    }

    // ── drag-reorder state (upstream OnDrop, parity doc §2 + §7 补全) ────────
    // Object rows AND volume rows (X6 补全, 2026-11-11: moveVolume 服务面
    // 已落地；体拖拽规则 = 单选 + 同对象 + 仅 MODEL_PART，service 层强制)。
    // Drop semantics: object = swap-walk; volume = service swap.
    // X6 补全: viewport reference for the volume double-click fit (forwarded
    // from PreparePage.viewport3dRef through DockableSidebar → LeftSidebar.viewportRef).
    property var viewportRef: null
    property int dragSourceIndex: -1
    property int dragPlateIndex: -1
    property int dragSourceVolumeIndex: -1
    property int dropTargetRow: -1

    function _updateDropTarget(fromItem, localX, localY) {
        root.dropTargetRow = -1
        if (root.dragSourceIndex < 0 || !treeView.model)
            return
        const pos = fromItem.mapToItem(treeView.contentItem, localX, localY)
        const visualRow = Math.floor(pos.y / root.rowHeight)
        if (visualRow < 0 || visualRow >= treeView.rows)
            return
        const idx = treeView.index(visualRow, 0)
        const m = treeView.model
        const targetNode = m.nodeTypeAt(idx)
        if (root.dragSourceVolumeIndex >= 0) {
            // volume drag: target must be a volume row of the SAME object
            if (targetNode !== root.nodeVolume)
                return
            if (m.sourceObjectIndexAt(idx) !== root.dragPlateIndex)
                return // dragPlateIndex 复用为 sourceObjectIndex（体拖拽时）
            root.dropTargetRow = visualRow
            return
        }
        if (targetNode !== root.nodeObject)
            return
        const targetSource = m.sourceObjectIndexAt(idx)
        if (targetSource === root.dragSourceIndex)
            return
        if (m.plateIndexAt(idx) !== root.dragPlateIndex)
            return // upstream can_drop: cross-plate drags are rejected
        root.dropTargetRow = visualRow
    }

    function _finishDrag() {
        const targetRow = root.dropTargetRow
        const from = root.dragSourceIndex
        const fromVol = root.dragSourceVolumeIndex
        root.dragSourceIndex = -1
        root.dragPlateIndex = -1
        root.dragSourceVolumeIndex = -1
        root.dropTargetRow = -1
        if (targetRow < 0 || from < 0 || !treeView.model || !root.editorVm)
            return
        const idx = treeView.index(targetRow, 0)
        if (fromVol >= 0) {
            // X6 补全：体拖拽 → moveVolume 服务面（同对象内 swap）。
            if (treeView.model.nodeTypeAt(idx) !== root.nodeVolume
                    || treeView.model.sourceObjectIndexAt(idx) !== from)
                return
            const toVol = treeView.model.volumeIndexAt(idx)
            if (toVol >= 0 && toVol !== fromVol)
                root.editorVm.moveVolume(from, fromVol, toVol)
            return
        }
        root.editorVm.moveObject(from, treeView.model.sourceObjectIndexAt(idx))
    }

    // ── context-menu routing (shared family with the canvas, parity §6) ──────
    function _openContextMenu(type, srcObj, volIdx, instIdx, plateIdx, fromItem, localX, localY) {
        if (!root.editorVm)
            return
        var kind = root.targetObject
        if (type === root.nodePlate)
            kind = root.targetPlate
        else if (type === root.nodeVolume)
            kind = root.targetPart
        // Object and volume rows have no instance role (-1). Use the
        // primary instance for the shared viewport menu, preserving explicit
        // instance hits and the plate sentinel.
        const instance = type === root.nodeObject || type === root.nodeVolume ? 0 : instIdx
        const family = root.editorVm.synchronizeViewportContext(
                    kind, srcObj, volIdx, instance, plateIdx)
        if (family < 0)
            return
        const scene = fromItem.mapToItem(null, localX, localY)
        root.contextMenuResolved(family, scene.x, scene.y)
    }

    Popup {
        id: objectSearchPopup
        y: objectSearchField.y + objectSearchField.height
        x: objectSearchField.x
        width: objectSearchField.width
        height: Math.min(360, Math.max(40, searchResults.contentHeight + 12))
        padding: 6
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutsideParent
        onClosed: objectSearchField.text = "" // upstream resets on exit
        readonly property var results: opened && root.editorVm && root.editorVm.sceneTreeModel
                                       ? root.editorVm.sceneTreeModel.searchNodes(objectSearchField.text) : []
        background: Rectangle {
            color: Theme.bgElevated
            border.color: Theme.borderInput
            radius: Theme.radiusSM
        }
        contentItem: ListView {
            id: searchResults
            clip: true
            model: objectSearchPopup.results
            delegate: Rectangle {
                id: searchRow
                required property var modelData
                width: searchResults.width
                height: 24
                color: searchRowArea.containsMouse ? Theme.bgPanel : "transparent"
                Text {
                    anchors.fill: parent
                    anchors.leftMargin: 6
                    verticalAlignment: Text.AlignVCenter
                    textFormat: Text.StyledText
                    text: searchRow.modelData.text
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                    elide: Text.ElideRight
                }
                MouseArea {
                    id: searchRowArea
                    anchors.fill: parent
                    hoverEnabled: true
                    onClicked: {
                        root._selectRow(searchRow.modelData, 0)
                        objectSearchPopup.close()
                    }
                }
            }
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Upstream sidebar search bar over the object list (Plater.cpp:
        // 3195-3229): focusing it pops the SearchObjectDialog result list.
        CxTextField {
            id: objectSearchField
            Accessible.name: placeholderText
            Layout.fillWidth: true
            Layout.margins: 2
            placeholderText: qsTr("搜索盘、模型和零件。")
            onActiveFocusChanged: if (activeFocus) objectSearchPopup.open()
            onTextChanged: if (activeFocus && !objectSearchPopup.opened) objectSearchPopup.open()
        }


        TreeView {
            id: treeView
            objectName: "prepareObjectTree"
            activeFocusOnTab: true
            Accessible.role: Accessible.Tree
            Accessible.name: qsTranslate("LeftSidebar", "对象列表")
            selectionModel: ItemSelectionModel { model: treeView.model }

            function focusRow(row) {
                if (row < 0 || row >= rows)
                    return
                selectionModel.setCurrentIndex(index(row, 0), ItemSelectionModel.NoUpdate)
            }
            function ensureKeyboardRow() {
                if (activeFocus && currentRow < 0 && rows > 0)
                    focusRow(0)
            }
            onActiveFocusChanged: ensureKeyboardRow()
            // A reset may invalidate the current index after the layout pass
            // without changing the number of rows. Restore only the keyboard
            // cursor, once the selection model has finished processing signals.
            onCurrentRowChanged: {
                if (activeFocus && currentRow < 0 && rows > 0)
                    keyboardAfterLayout.restart()
            }
            onRowsChanged: {
                if (activeFocus && currentRow < 0 && rows > 0)
                    expansionAfterReset.restart()
            }
            Timer {
                id: keyboardAfterLayout
                interval: 0
                onTriggered: treeView.ensureKeyboardRow()
            }
            // TreeView owns arrow navigation and disclosure. Activation goes
            // through the same source-index selection and scope as a click.
            Keys.onPressed: event => {
                if (event.key === Qt.Key_D && event.modifiers === Qt.NoModifier
                        && treeView.activeFocus && root.editingSourceIndex < 0 && root.editorVm) {
                    const current = treeView.selectionModel.currentIndex
                    if (!current.valid || !treeView.model)
                        return
                    const kind = treeView.model.nodeTypeAt(current)
                    if ((kind === root.nodeObject || kind === root.nodeInstance)
                            && root.editorVm.objectSelectedBySource(treeView.model.sourceObjectIndexAt(current)))
                        event.accepted = root.editorVm.toggleSelectionAutoDrop()
                    return
                }
                if (event.key !== Qt.Key_Space && event.key !== Qt.Key_Return
                        && event.key !== Qt.Key_Enter)
                    return
                // A queued layout may have recycled the current delegate.
                // Keyboard activation follows the model's current index.
                const idx = treeView.selectionModel.currentIndex
                const m = treeView.model
                if (!idx.valid || !m || !root.editorVm)
                    return
                event.accepted = true
                const type = m.nodeTypeAt(idx)
                if (type === root.nodeInstanceRoot)
                    treeView.toggleExpanded(currentRow)
                else
                    root._selectRow({ nodeType: type, plateIndex: m.plateIndexAt(idx),
                                      sourceObjectIndex: m.sourceObjectIndexAt(idx),
                                      volumeIndex: m.volumeIndexAt(idx),
                                      instanceIndex: m.instanceIndexAt(idx) }, event.modifiers)
            }
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: root.editorVm ? root.editorVm.sceneTreeModel : null
            // The object list column is one composed cell (name + state
            // icons), matching upstream's single tree column
            // (BitmapTextRenderer composition, GUI_ObjectList.cpp:551-576).
            // TreeView's column count derives from the model (read-only).

            onExpanded: function(row, depth) {
                const m = treeView.model
                if (!m)
                    return
                const idx = treeView.index(row, 0)
                const key = root._expansionKey(m.nodeTypeAt(idx), m.plateIndexAt(idx),
                                               m.sourceObjectIndexAt(idx))
                if (key !== "")
                    root._userExpansion[key] = true
            }
            onCollapsed: function(row, recursively) {
                const m = treeView.model
                if (!m)
                    return
                const idx = treeView.index(row, 0)
                const key = root._expansionKey(m.nodeTypeAt(idx), m.plateIndexAt(idx),
                                               m.sourceObjectIndexAt(idx))
                if (key !== "")
                    root._userExpansion[key] = false
            }

            ScrollBar.vertical: ScrollBar {
                policy: ScrollBar.AsNeeded
            }

            delegate: Item {
                id: treeRow
                required property int row
                objectName: "objectTreeRow" + row
                Accessible.role: Accessible.TreeItem
                Accessible.name: treeRow.display
                Accessible.focusable: true
                Accessible.focused: treeView.activeFocus && treeView.currentRow === row
                Accessible.selected: nodeType === root.nodePlate ? isCurrentPlate : objectSelected
                Accessible.onPressAction: {
                    treeView.forceActiveFocus(Qt.OtherFocusReason)
                    treeView.focusRow(row)
                    if (treeRow.nodeType === root.nodeInstanceRoot)
                        treeView.toggleExpanded(row)
                    else
                        root._selectRow(treeRow, Qt.NoModifier)
                }

                required property bool expanded
                required property bool hasChildren
                required property int depth
                required property int index

                required property int nodeType
                required property string display
                required property bool printable
                // "objectSelected" model role -- NOT `selected`, which
                // TreeView injects as a view-driven selection state.
                required property bool objectSelected
                required property bool isCurrentPlate
                required property int sourceObjectIndex
                required property int volumeIndex
                required property int instanceIndex
                required property int plateIndex
                required property int extruderId
                required property string volumeTypeLabel

                implicitHeight: root.rowHeight
                // F4: TableView warns on zero delegate implicitWidth ("needs
                // to be greater than zero") -- width alone is not enough.
                implicitWidth: treeView.width
                width: treeView.width

                readonly property bool isDragSource:
                    root.dragSourceIndex === treeRow.sourceObjectIndex
                        && treeRow.nodeType === root.nodeObject
                readonly property bool isDropTarget: root.dropTargetRow === treeRow.index

                // Row highlight: object selection (VM selection set) and the
                // drop-target underline during drags. Plate rows carry the
                // current-plate band instead.
                Rectangle {
                    anchors.fill: parent
                    visible: treeRow.nodeType === root.nodeObject && treeRow.objectSelected
                    color: Theme.bgPressed
                }
                Rectangle {
                    anchors.fill: parent
                    visible: treeRow.nodeType === root.nodePlate && treeRow.isCurrentPlate
                    color: Theme.bgHover
                }
                Rectangle {
                    anchors.fill: parent
                    visible: treeView.activeFocus && treeView.currentRow === treeRow.row
                    color: "transparent"
                    border.color: Theme.borderFocus
                }
                // Drop indicator: 2px accent band on the target row's top
                // edge (insertion before the hovered row).
                Rectangle {
                    visible: treeRow.isDropTarget
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 2
                    color: Theme.accent
                }
                Rectangle {
                    visible: treeRow.isDropTarget
                    anchors.fill: parent
                    color: "transparent"
                    border.width: 1
                    border.color: Theme.accent
                }

                RowLayout {
                    // Keep row buttons above the drag/reorder MouseArea.
                    z: 1
                    anchors.fill: parent
                    anchors.leftMargin: 6 + treeRow.depth * 14
                    anchors.rightMargin: 6
                    spacing: 4
                    opacity: treeRow.isDragSource ? 0.45 : 1.0

                    // Expander (upstream branch arrows). Instance/leaf rows
                    // keep the slot for column alignment.
                    Item {
                        Layout.preferredWidth: 12
                        Layout.preferredHeight: 12
                        Layout.alignment: Qt.AlignVCenter

                        Text {
                            anchors.centerIn: parent
                            visible: treeRow.hasChildren
                            text: "▸"
                            color: Theme.textTertiary
                            font.pixelSize: Theme.fontSizeXS
                            rotation: treeRow.expanded ? 90 : 0
                            Behavior on rotation { NumberAnimation { duration: Theme.motionFast } }
                        }
                        MouseArea {
                            objectName: "objectTreeExpander" + treeRow.row
                            anchors.fill: parent
                            enabled: treeRow.hasChildren
                            cursorShape: Qt.PointingHandCursor
                            onClicked: {
                                const idx = treeView.index(treeRow.row, 0)
                                const key = root._expansionKey(treeRow.nodeType, treeRow.plateIndex, treeRow.sourceObjectIndex)
                                const expanded = !treeView.isExpanded(treeRow.row)
                                if (idx.valid && key)
                                    root._userExpansion[key] = expanded
                                treeView.toggleExpanded(treeRow.row)
                            }
                        }
                    }

                    // Node glyph: plate color chip / object box / volume type
                    // tag / instance dot (upstream colName icon column).
                    Rectangle {
                        visible: treeRow.nodeType === root.nodePlate
                        Layout.preferredWidth: 10
                        Layout.preferredHeight: 10
                        Layout.alignment: Qt.AlignVCenter
                        radius: 2
                        // The outside group and non-plate nodes have no plate index.
                        color: treeRow.plateIndex < 0 ? Theme.statusWarning
                               : treeRow.isCurrentPlate ? Theme.accent : Theme.textTertiary
                    }
                    Image {
                        visible: treeRow.nodeType === root.nodeObject
                        Layout.preferredWidth: 14
                        Layout.preferredHeight: 14
                        Layout.alignment: Qt.AlignVCenter
                        source: "qrc:/qml/assets/icons/box.svg"
                        fillMode: Image.PreserveAspectFit
                        opacity: 0.8
                    }
                    Rectangle {
                        visible: treeRow.nodeType === root.nodeInstance
                        Layout.preferredWidth: 6
                        Layout.preferredHeight: 6
                        Layout.alignment: Qt.AlignVCenter
                        radius: Theme.radiusSM
                        color: Theme.textTertiary
                    }
                    Text {
                        visible: treeRow.nodeType === root.nodeVolume
                        Layout.preferredWidth: 14
                        Layout.preferredHeight: 14
                        Layout.alignment: Qt.AlignVCenter
                        text: "◆"
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSizeXS
                    }

                    // Name cell: inline editor while renaming this object row
                    // (upstream in-list rename, parity §3); read text with
                    // type suffix otherwise.
                    CxTextField {
                        visible: treeRow.nodeType === root.nodeObject
                                 && root.editingSourceIndex === treeRow.sourceObjectIndex
                        Layout.fillWidth: true
                        implicitHeight: 20
                        font.pixelSize: Theme.fontSizeSM
                        padding: 2
                        text: treeRow.display
                        onVisibleChanged: {
                            // Focus when the edit starts (the delegate may
                            // already exist when beginRenameSelection fires).
                            if (visible) {
                                selectAll()
                                forceActiveFocus()
                            }
                        }
                        onAccepted: {
                            if (root.editorVm)
                                root.editorVm.renameObject(treeRow.sourceObjectIndex, text.trim())
                            root.editingSourceIndex = -1
                        }
                        onEditingFinished: {
                            // Upstream OnEditingDone commits unless cancelled
                            // (GUI_ObjectList.cpp:6564-6597); Esc-only cancels
                            // (see Keys handler).
                            if (root.editingSourceIndex === treeRow.sourceObjectIndex) {
                                if (root.editorVm && text.trim().length > 0
                                        && text !== treeRow.display)
                                    root.editorVm.renameObject(treeRow.sourceObjectIndex, text.trim())
                                root.editingSourceIndex = -1
                            }
                        }
                        Keys.onEscapePressed: root.editingSourceIndex = -1
                    }
                    Text {
                        visible: !(treeRow.nodeType === root.nodeObject
                                   && root.editingSourceIndex === treeRow.sourceObjectIndex)
                        Layout.fillWidth: true
                        text: treeRow.nodeType === root.nodeVolume
                              ? treeRow.display + " · " + treeRow.volumeTypeLabel
                              : treeRow.display
                        color: treeRow.nodeType === root.nodePlate
                               ? Theme.textPrimary
                               : (treeRow.nodeType === root.nodeObject
                                  ? Theme.textPrimary : Theme.textSecondary)
                        font.pixelSize: Theme.fontSizeSM
                        font.bold: treeRow.nodeType === root.nodePlate
                        elide: Text.ElideRight
                    }

                    // Extruder readout (upstream colFilament as a read-only
                    // number; edits go through the Change Filament menu,
                    // parity §7).
                    Text {
                        visible: treeRow.nodeType === root.nodeObject && treeRow.extruderId >= 0
                        text: String(treeRow.extruderId + 1)
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSizeXS
                        Layout.alignment: Qt.AlignVCenter
                    }

                    // Printable eye/lock (upstream colPrint). ONE engine flag
                    // covers show/hide AND lock (R-P0.5 single-flag engine;
                    // parity §4) -- open padlock = printable/visible, closed
                    // = excluded from slicing. Object rows flip the whole
                    // object (toggleObjectPrintableAt), instance rows flip
                    // that instance only (upstream :6846-6849).
                    CxIconButton {
                        objectName: "objectTreePrintableToggle" + treeRow.row
                        visible: treeRow.nodeType === root.nodeObject
                                 || treeRow.nodeType === root.nodeInstance
                        buttonSize: 18
                        iconSize: 12
                        cxStyle: CxIconButton.Style.Surface
                        iconSource: treeRow.printable
                                    ? "qrc:/qml/assets/icons/lock_open.svg"
                                    : "qrc:/qml/assets/icons/lock_closed.svg"
                        toolTipText: treeRow.printable ? qsTr("可打印（点击从切片中排除）")
                                                       : qsTr("已排除（点击恢复打印）")
                        onClicked: {
                            if (!root.editorVm)
                                return
                            if (treeRow.nodeType === root.nodeObject)
                                root.editorVm.toggleObjectPrintableAt(treeRow.sourceObjectIndex)
                            else
                                root.editorVm.toggleInstancePrintable(treeRow.sourceObjectIndex,
                                                                      treeRow.instanceIndex)
                        }
                    }
                }

                // Row interaction surface. Object rows additionally carry the
                // drag-reorder gesture (press selects, >6px move starts the
                // drag, release on a valid same-plate row commits the move).
                MouseArea {
                    id: rowMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    acceptedButtons: Qt.LeftButton | Qt.RightButton
                    enabled: !(treeRow.nodeType === root.nodeObject
                               && root.editingSourceIndex === treeRow.sourceObjectIndex)

                    property real _pressX: 0
                    property real _pressY: 0
                    property bool _dragArmed: false

                    onPressed: function(mouse) {
                        if (mouse.button === Qt.RightButton) {
                            root._openContextMenu(treeRow.nodeType, treeRow.sourceObjectIndex,
                                                   treeRow.volumeIndex, treeRow.instanceIndex,
                                                   treeRow.plateIndex, rowMouse, mouse.x, mouse.y)
                            return
                        }
                        if (!root.editorVm)
                            return
                        treeView.forceActiveFocus(Qt.MouseFocusReason)
                        treeView.focusRow(treeRow.row)
                        rowMouse._pressX = mouse.x
                        rowMouse._pressY = mouse.y
                        // X6 补全: volume rows arm drags too (same-object
                        // moves); dragPlateIndex carries sourceObjectIndex.
                        rowMouse._dragArmed = treeRow.nodeType === root.nodeObject
                                              || treeRow.nodeType === root.nodeVolume
                        // wx list: selection lands on left-down; drags start
                        // only after the threshold.
                        root._selectRow(treeRow, mouse.modifiers)
                    }
                    onPositionChanged: function(mouse) {
                        if (!pressed || !rowMouse._dragArmed)
                            return
                        const dx = mouse.x - rowMouse._pressX
                        const dy = mouse.y - rowMouse._pressY
                        if (root.dragSourceIndex < 0
                                && (dx * dx + dy * dy) > 36) {
                            if (treeRow.nodeType === root.nodeVolume) {
                                root.dragSourceIndex = treeRow.sourceObjectIndex
                                root.dragSourceVolumeIndex = treeRow.volumeIndex
                                root.dragPlateIndex = treeRow.sourceObjectIndex
                            } else {
                                root.dragSourceIndex = treeRow.sourceObjectIndex
                                root.dragPlateIndex = treeRow.plateIndex
                            }
                        }
                        if (root.dragSourceIndex >= 0)
                            root._updateDropTarget(rowMouse, mouse.x, mouse.y)
                    }
                    onReleased: {
                        if (root.dragSourceIndex >= 0 || root.dragSourceVolumeIndex >= 0)
                            root._finishDrag()
                        rowMouse._dragArmed = false
                    }
                    onDoubleClicked: function(mouse) {
                        if (mouse.button !== Qt.LeftButton)
                            return
                        // Upstream double-click = zoom_to_selection
                        // (:495-503). X6 补全: volume rows now have a
                        // selection-scoped fit channel (zoomToVolume computes
                        // the world AABB through volume+instance transforms);
                        // other rows re-affirm selection.
                        if (treeRow.nodeType === root.nodeVolume && root.editorVm) {
                            if (root.editorVm.zoomToVolume(treeRow.sourceObjectIndex, treeRow.volumeIndex))
                                (root.viewportRef || null) && root.viewportRef.requestFitView(root.editorVm.volumeFitHint.x, root.editorVm.volumeFitHint.y, root.editorVm.volumeFitHint.z, root.editorVm.volumeFitHint.w)
                        }
                        if (root.editorVm)
                            root._selectRow(treeRow, mouse.modifiers)
                    }
                    onCanceled: {
                        root.dragSourceIndex = -1
                        root.dragSourceVolumeIndex = -1
                        root.dropTargetRow = -1
                        rowMouse._dragArmed = false
                    }
                }
            }
        }
    }

    // Row selection routing (upstream selection_changed :1229-1266 /
    // update_selections :4814): object rows select by SOURCE index (plain
    // click replaces, Ctrl toggles); volume rows select the volume on the
    // canvas via selectVolumeBySource -- the SOURCE-index twin of
    // selectVolume() built for callers that carry (sourceObjectIndex,
    // volumeIndex) directly (EditorViewModel.cpp:7804, the viewport-pick
    // pattern; selectVolume maps a FILTERED index through
    // mapFilteredToSourceIndex and would mis-address multi-plate scenes
    // where visibleObjectIndices = current-plate objects); instance rows
    // select the owning object (no instance-scoped selection surface);
    // plate rows switch the current plate (Plater plate selection surface).
    function _selectRow(row, modifiers) {
        if (!root.editorVm)
            return
        if (row.nodeType === root.nodeObject) {
            if (modifiers & Qt.ControlModifier)
                root.editorVm.toggleSourceObjectSelection(row.sourceObjectIndex)
            else
                root.editorVm.selectSourceObject(row.sourceObjectIndex)
        } else if (row.nodeType === root.nodeVolume) {
            root.editorVm.selectVolumeBySource(row.sourceObjectIndex, row.volumeIndex)
        } else if (row.nodeType === root.nodeInstance) {
            if (modifiers & Qt.ControlModifier)
                root.editorVm.toggleInstanceSelectionBySource(row.sourceObjectIndex, row.instanceIndex)
            else
                root.editorVm.selectInstanceBySource(row.sourceObjectIndex, row.instanceIndex)
        } else if (row.nodeType === root.nodePlate) {
            // MP6 (dev plan 多盘 2026-10-20): the synthetic Outside group
            // (plateIndex -1) is not a switchable plate.
            if (row.plateIndex >= 0)
                root.editorVm.setCurrentPlateIndex(row.plateIndex)
        }
        // AFTER the selection call so settingsTarget*/currentPlateIndex are
        // fresh when the params host re-targets the scope.
        root.treeRowActivated(row.nodeType, row.plateIndex, row.sourceObjectIndex)
    }
}
