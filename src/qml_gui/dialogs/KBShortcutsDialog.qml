import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// KBShortcutsDialog.qml - keyboard shortcut overview dialog.
//
// 1:1 skeleton with upstream OrcaSlicer KBShortcutsDialog.cpp: a 1px top
// separator line (cpp:33-36), a full-height left selector panel of 150x28
// square tab buttons (cpp:39-43, 116-126) and a scrolling shortcuts page on
// the right (cpp:58-64, 338-365). Content area is 1032x501 = 150 + 12 + 870
// wide and 1 + 500 high.
//
// X2 (audit 2026-10-10 ④): the bare Dialog with self-drawn chrome joins
// CxDialog -- the standard dialog header (title + ✕ + Esc policy + Overlay
// centering) replaces the private chrome, +44px over the upstream content
// geometry; the left selector's hand-drawn Rectangle+MouseArea tabs are
// system CxButton Segment pills (the accent-capsule selected state replaces
// the accent-fill tab fill). The camera preset rows therefore live in the
// Prepare tab (upstream Plater page, cpp:242-248) and the Toolbar tab shows
// the gizmo keys (cpp:276-282).
//
// Presentation only: this dialog documents the user-visible shortcuts. The
// canvas letter/slider keys (A/Q/M/R/S/F/.../arrows/PgUp/PgDn) are handled by
// the page key tables (PreparePage.handleCanvasKey /
// PreviewPage.handlePreviewKey); the app-wide bindings are QML Shortcut{}
// registrations in main.qml (no C++ key handler exists).
//
// U7 ghost-entry alignment (2026-10-10 dev plan §6b U7) + the U2
// row-by-row truth pass (§6b U2 = audit M11): every row below names a
// real binding. Deleted by U7 -- no implementation and no plan:
// Ctrl+Shift+E "Publish 3MF" (no publish/network feature in src/, the
// topbar publish button is a placeholder) and Ctrl+M "3Dconnexion
// devices settings" (no 3Dconnexion/SpaceMouse support anywhere in
// src/). Implemented instead of documented-but-dead: Space -> command
// palette (main.qml) and "?" -> this dialog (main.qml).
// Deleted by U2 (rows that named a key with no distinct behavior --
// per-row comments cite the code): Shift+A, H, E, the Objects List rename
// pair and the Preview Up/Down / Ctrl+wheel slider rows. The gizmo 1mm-snap
// modifier row was also U2-deleted and is restored with its implementation
// (the Shift 1mm move-gizmo drag, see toolbarShortcuts).

CxDialog {
    id: root
    dialogTitle: qsTr("Keyboard Shortcuts")

    // Upstream content geometry (KBShortcutsDialog.cpp:53-64, Fit() +
    // CenterOnParent() at :77-78) + the CxDialog header height.
    width: 1032
    height: 501 + Theme.dialogHeaderHeight

    // Group selector model aligned with the upstream tab labels
    // (KBShortcutsDialog.cpp:45-49); the ids keep the historical names.
    readonly property var groups: [
        { id: "global", name: qsTr("Global") },
        { id: "prepare", name: qsTr("Prepare") },
        { id: "toolbar", name: qsTr("Toolbar") },
        { id: "objects", name: qsTr("Objects list") },
        { id: "preview", name: qsTr("Preview") }
    ]

    // Shortcut entries mapped to the upstream pages.
    // Global: app-wide actions (upstream Global page, cpp:173-208); Undo/Redo
    // live on the Plater page upstream and are listed under Prepare below.
    readonly property var globalShortcuts: [
        { key: "Ctrl+N", desc: qsTr("New Project") },
        { key: "Ctrl+O", desc: qsTr("Open Project") },
        { key: "Ctrl+S", desc: qsTr("Save Project") },
        { key: "Ctrl+Shift+S", desc: qsTr("Save Project as") },
        // U7: upstream's Ctrl+Shift+E "Publish 3MF" (KBShortcutsDialog.cpp
        // :177) and Ctrl+M "3Dconnexion devices settings" (:199-203) are not
        // listed here -- neither feature exists in this port (see header).
        { key: "Ctrl+I", desc: qsTr("Import geometry data from STL/STEP/3MF/OBJ/AMF files") },
        { key: "Ctrl+G", desc: qsTr("Export plate sliced file") },
        { key: "Ctrl+R", desc: qsTr("Slice plate") },
        { key: "Ctrl+Shift+G", desc: qsTr("Print plate") },
        // Cut/Copy/Paste are PLATER|OBJECT_LIST context upstream
        // (Shortcuts.cpp:81-83): they live on the Prepare page below.
        { key: Qt.platform.os === "osx" ? "⌘," : "Ctrl+P", desc: qsTr("Preferences") },
        // Physical Control on macOS (Shortcuts.cpp:33-36, KeyChord.cpp:308-310).
        { key: Qt.platform.os === "osx" ? "⌃Tab" : "Ctrl+Tab", desc: qsTr("Switch to the next tab") },
        { key: Qt.platform.os === "osx" ? "⌃⇧Tab" : "Ctrl+Shift+Tab", desc: qsTr("Switch to the previous tab") },
        // PrintHostQueue (Shortcuts.cpp:72): the print-host upload queue
        // dialog (PrintHostQueueDialogHost).
        { key: "Ctrl+J", desc: qsTr("Print host upload queue") },
        { key: "?", desc: qsTr("Show keyboard shortcuts list") },
        // Pin SpeedDial is GLOBAL (Shortcuts.cpp:184): Space opens the
        // action search from any page unless a control keeps Space or
        // the enable_speed_dial preference is off (MainFrame.cpp:916).
        // This port surfaces that action list as the command palette.
        { key: "Space", desc: qsTr("Open command palette") }
    ]
    // Prepare: the upstream Plater page (KBShortcutsDialog.cpp:219-273) as
    // implemented in PreparePage.qml Keys / RhiViewport mouse handling. The
    // mouse-action mapping reflects the default navigation style
    // (RhiViewport.cpp:1755-1763: left drag orbits, middle drag pans, wheel
    // zooms); Shift+R and the 2-digit filament form are OWzx extensions.
    readonly property string deleteKey: Qt.platform.os === "osx" ? "⌫ / ⌦" : "Delete"
    readonly property var prepareShortcuts: [
        { key: root.deleteKey, desc: qsTr("Delete selected") },
        { key: "Left mouse button", desc: qsTr("Rotate View") },
        { key: "Middle mouse button", desc: qsTr("Pan View") },
        // U2: right-drag pans in this port (RhiViewport.cpp CAM-PARITY
        // branch; upstream default right_mouse_drag_action = Pan,
        // AppConfig.cpp:248-249) and a short right click opens the object
        // context menu -- the old "None" row contradicted the real map.
        { key: "Right mouse button", desc: qsTr("Pan View (short click opens the context menu)") },
        { key: "Mouse wheel", desc: qsTr("Zoom View") },
        { key: "A", desc: qsTr("Arrange all objects") },
        // Upstream Shift+A "arrange on selected plates" (Shortcuts.cpp
        // ArrangePlate) routes to arrangePlate(currentPlateIndex) in
        // PrepareKeyboardHandler -- the single current plate is the Qt6
        // mapping for upstream's selected-plate set.
        { key: "Shift+A", desc: qsTr("Arrange objects on the current plate") },
        { key: "Q", desc: qsTr("Auto orientate selected objects (or all)") },
        { key: "Shift+Q", desc: qsTr("Auto orientate objects on the active plate") },
        { key: "Shift+R", desc: qsTr("Auto orientate selected objects") },
        { key: "Shift+Tab", desc: qsTr("Collapse/Expand the sidebar") },
        // U7: upstream's "Ctrl+Any arrow / Movement in camera space"
        // (KBShortcutsDialog.cpp:231) is not listed -- the arrows here only
        // nudge the selection (10mm, Shift = 1mm); no camera-pan binding
        // exists in RhiViewport or the page key tables (see header).
        { key: "Alt+Left mouse", desc: qsTr("Select a part") },
        { key: "Ctrl+Left mouse", desc: qsTr("Select multiple objects") },
        { key: "Shift+Left mouse", desc: qsTr("Select objects by rectangle") },
        { key: "Arrow Up", desc: qsTr("Move selection 10mm in positive Y direction") },
        { key: "Arrow Down", desc: qsTr("Move selection 10mm in negative Y direction") },
        { key: "Arrow Left", desc: qsTr("Move selection 10mm in negative X direction") },
        { key: "Arrow Right", desc: qsTr("Move selection 10mm in positive X direction") },
        { key: "Shift+Any arrow", desc: qsTr("Movement step set to 1mm") },
        { key: "Esc", desc: qsTr("Deselect All") },
        { key: "1-9", desc: qsTr("Set filament for object/part (0 as second digit for 10..16)") },
        { key: "Ctrl+0", desc: qsTr("Camera view - Default") },
        { key: "Ctrl+1", desc: qsTr("Camera view - Top") },
        { key: "Ctrl+2", desc: qsTr("Camera view - Bottom") },
        { key: "Ctrl+3", desc: qsTr("Camera view - Front") },
        { key: "Ctrl+4", desc: qsTr("Camera view - Behind") },
        { key: "Ctrl+5", desc: qsTr("Camera Angle - Left side") },
        { key: "Ctrl+6", desc: qsTr("Camera Angle - Right side") },
        // ViewPlate (Shortcuts.cpp:148): the oblique plate view aimed at the
        // current plate with the camera distance kept.
        { key: "Ctrl+7", desc: qsTr("Camera view - Current plate") },
        { key: "Ctrl+A", desc: qsTr("Select all objects") },
        { key: "Ctrl+D", desc: qsTr("Delete all") },
        // Upstream Plater page edit chords (Shortcuts.cpp:81-86): PLATER
        // context, bound as window Shortcuts gated on the Prepare page.
        { key: "Ctrl+X", desc: qsTr("Cut") },
        { key: "Ctrl+C", desc: qsTr("Copy to clipboard") },
        { key: "Ctrl+V", desc: qsTr("Paste from clipboard") },
        { key: "Ctrl+K", desc: qsTr("Clone Selected") },
        { key: "Ctrl+Z", desc: qsTr("Undo") },
        { key: "Ctrl+Y", desc: qsTr("Redo") },
        { key: "M", desc: qsTr("Gizmo move") },
        { key: "R", desc: qsTr("Gizmo rotate") },
        { key: "S", desc: qsTr("Gizmo scale") },
        { key: "F", desc: qsTr("Gizmo Place face on bed") },
        { key: "C", desc: qsTr("Gizmo cut") },
        { key: "B", desc: qsTr("Gizmo mesh boolean") },
        // Upstream "H" paint-on fuzzy skin (Shortcuts.cpp GizmoFuzzySkin)
        // is bound in PrepareKeyboardHandler to the same gizmo mode the
        // toolbar button activates (GLToolbars.qml, GizmoFuzzySkin).
        { key: "H", desc: qsTr("Gizmo FDM paint-on fuzzy skin") },
        { key: "N", desc: qsTr("Gizmo multi-material painting") },
        { key: "L", desc: qsTr("Gizmo SLA support points") },
        { key: "P", desc: qsTr("Gizmo FDM paint-on seam") },
        { key: "T", desc: qsTr("Gizmo Text emboss / engrave") },
        { key: "U", desc: qsTr("Gizmo measure") },
        { key: "Y", desc: qsTr("Gizmo assemble") },
        // U2: upstream "E" brim ears (KBShortcutsDialog.cpp:286) has no Qt6
        // gizmo mode in this port yet (GLToolbars.qml: "BrimEars ...
        // still have no Qt6 gizmo mode") -- no key and no gizmo, row
        // dropped.
        { key: "I", desc: qsTr("Zoom in") },
        { key: "O", desc: qsTr("Zoom out") },
        // Upstream "+"/"-" add/remove instance and PageUp/PageDown
        // rotate-selection-45-degrees (Shortcuts.cpp PLATER bindings) are
        // routed by PrepareKeyboardHandler to the same VM operations the
        // object context menu calls.
        { key: "+", desc: qsTr("Add instance") },
        { key: "-", desc: qsTr("Remove instance") },
        { key: "Page Up", desc: qsTr("Rotate selection 45 degrees counterclockwise") },
        { key: "Page Down", desc: qsTr("Rotate selection 45 degrees clockwise") },
        { key: "V", desc: qsTr("Toggle printable for selected object/part") },
        { key: "Tab", desc: qsTr("Switch between Prepare/Preview") },
    ]
    // Toolbar: the upstream Gizmo page (KBShortcutsDialog.cpp:276-282); the
    // third "Toolbar" tab shows the gizmo keys per the page binding order
    // (cpp:45-49 + cpp:67-71).
    readonly property var toolbarShortcuts: [
        { key: "Esc", desc: qsTr("Deselect All") },
        // Restored with the implementation (was deleted by U2 as a dead
        // modifier): the move-gizmo drag quantizes the drag-start-relative
        // projection to 1 mm while Shift is held (RhiViewport move-drag
        // branch mirroring GLGizmoMove3D::calc_projection; upstream
        // { shift, left_button } row, KBShortcutsDialog.cpp:202).
        { key: "Shift+Left mouse", desc: qsTr("Move: press to snap by 1mm") },
        { key: "Ctrl+Mouse wheel", desc: qsTr("Support/Color Painting: adjust pen radius") },
        { key: "Alt+Mouse wheel", desc: qsTr("Support/Color Painting: adjust section position") }
    ]
    // Object-list actions are handled by the tree or the shell shortcuts.
    readonly property var objectsShortcuts: [
        { key: "D", desc: qsTranslate("PrepareContextMenus", "Auto Drop") },
        { key: "1-9", desc: qsTr("Set extruder number for the objects and parts") },
        { key: root.deleteKey, desc: qsTr("Delete selection") },
        { key: "Escape", desc: qsTr("Deselect all") },
        { key: "Ctrl+C", desc: qsTr("Copy selection") },
        { key: "Ctrl+V", desc: qsTr("Paste") },
        { key: "Ctrl+X", desc: qsTr("Cut selection") },
        { key: "Ctrl+A", desc: qsTr("Select all objects") },
        { key: "Ctrl+K", desc: qsTr("Clone selected") },
        { key: "Ctrl+Shift+P", desc: qsTr("Command palette") },
        { key: "Ctrl+Z", desc: qsTr("Undo") },
        { key: "Ctrl+Y", desc: qsTr("Redo") }
    ]
    // Preview: slider navigation keys as implemented in
    // PreviewPage.handlePreviewKey (pin Shortcuts.cpp PREVIEW registry +
    // GLCanvas3D::step_slider: held Shift/Ctrl steps x5; Up/Down drive the
    // layer slider; Shift+G opens go-to-layer). Space has no preview
    // binding at the pin (GLOBAL SpeedDial), so no play/pause row.
    readonly property var previewShortcuts: [
        { key: "Arrow Left", desc: qsTr("Horizontal slider - Move active thumb Left") },
        { key: "Arrow Right", desc: qsTr("Horizontal slider - Move active thumb Right") },
        { key: "Arrow Up", desc: qsTr("Vertical slider - Move active thumb Up") },
        { key: "Arrow Down", desc: qsTr("Vertical slider - Move active thumb Down") },
        { key: "Shift/Ctrl+Arrow", desc: qsTr("Move slider 5x faster") },
        { key: "Shift+Mouse wheel", desc: qsTr("Layer slider: move 5x faster (wheel over the layer rail)") },
        { key: "Shift+G", desc: qsTr("Jump to layer") },
        { key: "L", desc: qsTr("Toggle single-layer mode") },
        { key: "C", desc: qsTr("Toggle G-code window") },
        { key: "Tab", desc: qsTr("Switch between Prepare/Preview") },
        { key: "Home", desc: qsTr("Horizontal slider - Move to start position") },
        { key: "End", desc: qsTr("Horizontal slider - Move to last position") }
    ]

    property string currentGroup: "global"

    // UI-review fix (2026-12-19): most rows hardcoded "Ctrl+…" while the real
    // bindings fire on Qt.ControlModifier — which macOS maps to ⌘ — so the
    // table showed Windows-style chords on a Mac. Every key now renders
    // through keyLabel(): Ctrl→⌘, Shift→⇧, Alt→⌥ on osx, unchanged
    // elsewhere. Entries already carrying Apple glyphs (⌘, / ⌃Tab / ⌫)
    // contain no "Ctrl+"/"Shift+"/"Alt+" and pass through untouched.
    function keyLabel(k) {
        const s = String(k)
        if (Qt.platform.os !== "osx")
            return s
        return s.replace(/Ctrl\+Shift\+/g, "⌘⇧")
                .replace(/Ctrl\+Alt\+/g, "⌘⌥")
                .replace(/Ctrl\+/g, "⌘")
                .replace(/Shift\+/g, "⇧")
                .replace(/Alt\+/g, "⌥")
    }

    function shortcutsForGroup(groupId) {
        const rows = groupId === "global" ? root.globalShortcuts
                   : groupId === "prepare" ? root.prepareShortcuts
                   : groupId === "toolbar" ? root.toolbarShortcuts
                   : groupId === "objects" ? root.objectsShortcuts
                   : groupId === "preview" ? root.previewShortcuts
                   : []
        return rows.map(function(r) { return { key: keyLabel(r.key), desc: r.desc } })
    }

    contentItem: Item {
        implicitWidth: 1032
        implicitHeight: 501

        // Full-height left selector panel (upstream m_panel_selects, full
        // height via wxEXPAND, cpp:39-40 + :54); the neutral elevated surface
        // token stands in for upstream RGB(248,248,248).
        Rectangle {
            id: leftPanel
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            width: 150
            color: Theme.bgElevated

            // 20 DIP above the first button (upstream cpp:43), then flush
            // 150x28 square tab buttons (cpp:116). X2: system CxButton
            // Segment pills (was Rectangle+MouseArea with a hand-painted
            // accent fill).
            Column {
                anchors.top: parent.top
                anchors.topMargin: Theme.insetXL
                width: parent.width
                spacing: 0

                Repeater {
                    model: root.groups
                    delegate: CxButton {
                        required property var modelData
                        width: 150
                        height: 28
                        cxStyle: CxButton.Style.Segment
                        selected: root.currentGroup === modelData.id
                        text: modelData.name
                        onClicked: root.currentGroup = modelData.id
                    }
                }
            }
        }

        // Right content page: 12 DIP left of the selector panel, scrolling
        // shortcuts grid (upstream simplebook + scrolled page, cpp:58-64,
        // 338-365).
        ScrollView {
            anchors.top: parent.top
            anchors.left: leftPanel.right
            anchors.leftMargin: 12
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            clip: true
            contentWidth: availableWidth

            // 20 DIP margin around the grid (upstream cpp:360); rows 10 DIP
            // apart with a 20 DIP column gap (upstream wxFlexGridSizer,
            // cpp:341). Keys are plain bold text (cpp:349-351) and the
            // description wraps (upstream Wrap(600), cpp:356).
            Column {
                x: 20
                y: 20
                width: parent.width - 40
                spacing: Theme.spacingMD

                Repeater {
                    model: root.shortcutsForGroup(root.currentGroup)
                    delegate: RowLayout {
                        id: shortcutRow
                        required property var modelData
                        width: parent.width
                        spacing: Theme.spacingXL

                        Text {
                            Layout.preferredWidth: 150
                            text: shortcutRow.modelData.key
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSize13
                            font.bold: true
                            verticalAlignment: Text.AlignVCenter
                        }

                        Text {
                            Layout.fillWidth: true
                            Layout.maximumWidth: 600
                            text: shortcutRow.modelData.desc
                            wrapMode: Text.Wrap
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSize13
                            verticalAlignment: Text.AlignVCenter
                        }
                    }
                }
            }
        }
    }
}
