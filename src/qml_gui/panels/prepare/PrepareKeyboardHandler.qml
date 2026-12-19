import QtQuick
pragma ComponentBehavior: Bound
import OWzx

Item {
    id: root
    required property var editorVm
    required property var viewport3d
    required property var setGizmoIfAvailable
    required property var confirmDeleteFn

    // 2026-12-19 UI review (P1): Esc must be able to leave the active tool.
    // RhiViewport publishes no GizmoNone enum value and the shared renderer
    // header is outside this wave's reach, so the "no tool" value is a named
    // constant here: every renderer/input consumer gates on exact GizmoMode
    // equality, and -1 matches none (no gizmo overlay, no tool pick path,
    // plain object selection). Mirrors upstream GLGizmosManager::on_esc_key
    // deactivating the current gizmo back to Undefined.
    readonly property int gizmoNoneMode: -1

    // Shared by the window shortcut (including object tree focus) and
    // canvas events. Active tool selections take priority over the object.
    function handleDeleteKey() {
        if (!root.editorVm)
            return
        if (root.viewport3d && root.viewport3d.gizmoMode === GLViewport.GizmoBrimEars)
            root.editorVm.deleteSelectedBrimEarPoints()
        else if (root.editorVm.advCutConnectors && root.editorVm.advancedCutSelectedConnectorCount > 0)
            root.editorVm.deleteSelectedCutConnectors()
        else if (root.editorVm.hasSelection)
            root.confirmDeleteFn()
    }

    function handleCanvasKey(event) {
        if (!root.editorVm)
            return
        var key = event.key
        var mod = event.modifiers
        switch (key) {
        case Qt.Key_M:
            event.accepted = root.setGizmoIfAvailable(GLViewport.GizmoMove)
            break
        case Qt.Key_S:
            if (!(mod & Qt.ControlModifier)) {
                event.accepted = root.setGizmoIfAvailable(GLViewport.GizmoScale)
            }
            break
        case Qt.Key_R:
            if (mod & Qt.ShiftModifier) {
                // Upstream Shift+R: auto orientate selected objects (or all
                // when nothing is selected) -- EditorViewModel::autoOrientSelected.
                root.editorVm.autoOrientSelected()
                event.accepted = true
            } else if (!(mod & Qt.ControlModifier)) {
                event.accepted = root.setGizmoIfAvailable(GLViewport.GizmoRotate)
            }
            break
        case Qt.Key_Q:
            // Upstream plater table (KBShortcutsDialog.cpp:235-238): Q =
            // auto-orient selected objects (or all when nothing selected),
            // Shift+Q = auto-orient every object on the active plate.
            if (mod & Qt.ShiftModifier) {
                root.editorVm.autoOrientContextPlate()
                event.accepted = true
            } else if (!(mod & Qt.ControlModifier)) {
                root.editorVm.autoOrientSelected()
                event.accepted = true
            }
            break
        case Qt.Key_B:
            // Upstream "B": gizmo mesh boolean.
            if (!(mod & (Qt.ControlModifier | Qt.ShiftModifier | Qt.AltModifier)))
                event.accepted = root.setGizmoIfAvailable(GLViewport.GizmoMeshBoolean)
            break
        case Qt.Key_L:
            // Upstream "L": gizmo SLA support points.
            if (!(mod & (Qt.ControlModifier | Qt.ShiftModifier | Qt.AltModifier)))
                event.accepted = root.setGizmoIfAvailable(GLViewport.GizmoSlaSupports)
            break
        case Qt.Key_V:
            // C13: one Key_V case (a second one further down was unreachable).
            if (mod & Qt.ControlModifier) {
                root.editorVm.pasteObjects()
                event.accepted = true
            } else if (!(mod & (Qt.ShiftModifier | Qt.AltModifier))
                    && root.editorVm && root.editorVm.selectedSourceObjectIndex >= 0) {
                // Upstream "V": toggle printable for the selected object/part
                // (Selection::toggle_instance_printable state lives in the VM).
                var si = root.editorVm.selectedSourceObjectIndex
                root.editorVm.setObjectPrintable(si, !root.editorVm.objectPrintable(si))
                event.accepted = true
            }
            break
        case Qt.Key_Z:
            // Undo handled by Shortcut below
            if (mod & Qt.ControlModifier)
                event.accepted = true
            break
        case Qt.Key_Y:
            if (mod & Qt.ControlModifier) {
                // Redo handled by Shortcut below
                event.accepted = true
            } else if (!(mod & (Qt.ShiftModifier | Qt.AltModifier))) {
                // Upstream "Y": gizmo assemble (GLGizmoAssembly); OWzx hosts
                // it as the assembly-measure gizmo (GizmoAssemblyMeasure).
                event.accepted = root.setGizmoIfAvailable(GLViewport.GizmoAssemblyMeasure)
            }
            break
        case Qt.Key_Delete:
        case Qt.Key_Backspace:
            root.handleDeleteKey()
            event.accepted = true
            break
        case Qt.Key_Escape:
            if (viewport3d && root.viewport3d.gizmoMode === GLViewport.GizmoMeshBoolean
                    && (root.editorVm.booleanSrcObjectIndex >= 0 || root.editorVm.booleanToolObjectIndex >= 0)) {
                root.editorVm.cancelBooleanSelection()
                event.accepted = true
                return
            }
            // 2026-12-19 UI review (P1): the first Escape clears the
            // selection (and a pending A->B measure, Phase 115 REVIEW M2);
            // a second Escape — or one with nothing selected — also leaves
            // the active tool so the floating tool panel closes (upstream
            // GLGizmosManager::on_esc_key deactivates when its gizmo does
            // not consume the key). Move stays as the resting tool: it has
            // no floating panel and is the strip's default.
            if (root.editorVm.hasSelection) {
                root.editorVm.clearObjectSelection()
                if (viewport3d && root.viewport3d.gizmoMode === GLViewport.GizmoMeasure)
                    root.editorVm.clearMeasureReadout()
            } else if (viewport3d
                       && root.viewport3d.gizmoMode !== GLViewport.GizmoMove) {
                root.viewport3d.gizmoMode = root.gizmoNoneMode
            }
            event.accepted = true
            break
        case Qt.Key_A:
            if (mod & Qt.ControlModifier) {
                // AU-3 review: Ctrl+A in BrimEars mode selects all ear points
                // (upstream SelectAll gizmo action), not all objects.
                if (viewport3d && root.viewport3d.gizmoMode === GLViewport.GizmoBrimEars)
                    root.editorVm.selectAllBrimEarPoints()
                else
                    root.editorVm.selectAllVisibleObjects()
                event.accepted = true
            } else if (mod & Qt.ShiftModifier) {
                // Upstream Shift+A (Shortcuts.cpp ArrangePlate): arrange
                // objects on the selected plate. Qt6 tracks one current
                // plate, so the arrange targets currentPlateIndex.
                event.accepted = root.editorVm.arrangePlate(root.editorVm.currentPlateIndex)
            } else if (!(mod & Qt.AltModifier)) {
                // Upstream "A": arrange all objects.
                root.editorVm.arrangeAllObjects()
                event.accepted = true
            }
            break
        case Qt.Key_H:
            // Upstream "H": gizmo fuzzy skin (Shortcuts.cpp GizmoFuzzySkin).
            if (!(mod & (Qt.ControlModifier | Qt.ShiftModifier | Qt.AltModifier)))
                event.accepted = root.setGizmoIfAvailable(GLViewport.GizmoFuzzySkin)
            break
        case Qt.Key_N:
            // Upstream "N": gizmo MMU segmentation (Shortcuts.cpp
            // GizmoMmuSegmentation). Plain N only; Ctrl+N is New Project
            // (window Shortcut in main.qml).
            if (!(mod & (Qt.ControlModifier | Qt.ShiftModifier | Qt.AltModifier)))
                event.accepted = root.setGizmoIfAvailable(GLViewport.GizmoMmuSegmentation)
            break
        case Qt.Key_Plus:
            // Upstream "+": add instance (Shortcuts.cpp AddInstance,
            // REPEATING). The VM guards on a usable selection.
            if (!(mod & Qt.ControlModifier)) {
                root.editorVm.addSelectedInstance()
                event.accepted = true
            }
            break
        case Qt.Key_Minus:
            // Upstream "-": remove instance (Shortcuts.cpp RemoveInstance,
            // REPEATING).
            if (!(mod & Qt.ControlModifier)) {
                root.editorVm.removeSelectedInstance()
                event.accepted = true
            }
            break
        case Qt.Key_PageUp:
            // Upstream PageUp (Shortcuts.cpp RotateSelectionLeft, REPEATING):
            // rotate the selection 45 degrees counterclockwise (about the
            // bed-normal Z axis in the VM's axis numbering).
            if (root.editorVm && root.editorVm.hasSelection
                    && !(mod & Qt.ControlModifier)) {
                root.editorVm.applyRelativeRotation(2, 45.0)
                event.accepted = true
            }
            break
        case Qt.Key_PageDown:
            // Upstream PageDown (Shortcuts.cpp RotateSelectionRight,
            // REPEATING): rotate the selection 45 degrees clockwise.
            if (root.editorVm && root.editorVm.hasSelection
                    && !(mod & Qt.ControlModifier)) {
                root.editorVm.applyRelativeRotation(2, -45.0)
                event.accepted = true
            }
            break
        case Qt.Key_C:
            if (mod & Qt.ControlModifier) {
                root.editorVm.copySelectedObjects()
                event.accepted = true
            } else {
                // Upstream "C": gizmo cut.
                event.accepted = root.setGizmoIfAvailable(GLViewport.GizmoCut)
            }
            break
        case Qt.Key_X:
            // Ctrl+X keeps the standard clipboard cut (the cut GIZMO moved
            // to plain "C" per the upstream table; the old Ctrl+Shift+X
            // binding is gone).
            if (mod & Qt.ControlModifier) {
                root.editorVm.cutSelectedObjects()
                event.accepted = true
            }
            break
        case Qt.Key_F:
            // Upstream "F": gizmo place face on bed (flatten).
            event.accepted = root.setGizmoIfAvailable(GLViewport.GizmoFlatten)
            break
        case Qt.Key_U:
            if (mod & Qt.ControlModifier) {
                // OWzx extension (kept, listed in the shortcuts dialog): measure
                // gizmo via Ctrl+U. Upstream binds no plater key for it.
                event.accepted = root.setGizmoIfAvailable(GLViewport.GizmoMeasure)
            } else if (!(mod & (Qt.ShiftModifier | Qt.AltModifier))) {
                // Upstream "U" (KBShortcutsDialog.cpp plater table): gizmo
                // measure -- the plain-key binding the extension extends.
                event.accepted = root.setGizmoIfAvailable(GLViewport.GizmoMeasure)
            }
            break
        case Qt.Key_P:
            if (!(mod & Qt.ControlModifier)) {
                // Upstream "P": gizmo FDM paint-on seam (KBShortcutsDialog
                // .cpp:259). Support painting stays on the toolbar.
                event.accepted = root.setGizmoIfAvailable(GLViewport.GizmoSeamPaint)
            }
            break
        case Qt.Key_T:
            // Upstream "T": text emboss / engrave gizmo. 2026-12-19 UI
            // review (P0): this key used to open the retired Qt6-only
            // GizmoText panel while the toolbar's Emboss button opened the
            // upstream GLGizmoEmboss — two different panels for one letter.
            // Both entries now open the single upstream Emboss gizmo
            // (GLGizmosManager EType::Text carries exactly one gizmo).
            event.accepted = root.setGizmoIfAvailable(GLViewport.GizmoEmboss)
            break
        case Qt.Key_I:
            // Upstream "I": zoom in.
            if (!(mod & (Qt.ControlModifier | Qt.AltModifier))) {
                root.viewport3d.requestZoom(1.0)
                event.accepted = true
            }
            break
        case Qt.Key_O:
            // Upstream "O": zoom out.
            if (!(mod & (Qt.ControlModifier | Qt.AltModifier))) {
                root.viewport3d.requestZoom(-1.0)
                event.accepted = true
            }
            break
        case Qt.Key_Left:
        case Qt.Key_Right:
        case Qt.Key_Up:
        case Qt.Key_Down:
            // VIEW-ARROW-NUDGE (upstream GLCanvas3D.cpp:3455-3470): arrows
            // nudge the selection on the bed plane; Shift steps 1mm instead
            // of 10mm. TransformCommand mergeWith coalesces key repeats.
            if (root.editorVm && root.editorVm.hasSelection) {
                var step = (mod & Qt.ShiftModifier) ? 1.0 : 10.0
                var dx = 0.0
                var dy = 0.0
                if (key === Qt.Key_Left) dx = -step
                else if (key === Qt.Key_Right) dx = step
                else if (key === Qt.Key_Up) dy = step
                else dy = -step
                root.editorVm.nudgeSelectedObjects(dx, dy)
                event.accepted = true
            }
            break
        default:
            // GAP-5 (upstream GLCanvas3D.cpp:3248-3269): digits 1-9 (0 as
            // the second digit of 10..16) set the filament/extruder of the
            // selection. A second digit within 500ms forms a two-digit
            // number; MMU paint gizmo swallows digits (upstream gate), and
            // modified presses stay with their shortcuts.
            if (key >= Qt.Key_0 && key <= Qt.Key_9
                    && mod === Qt.NoModifier
                    && root.viewport3d.gizmoMode !== GLViewport.GizmoMmuSegmentation) {
                var digit = key - Qt.Key_0
                if (root.pendingExtruderDigit >= 0) {
                    var two = root.pendingExtruderDigit * 10 + digit
                    if (two >= 1 && two <= 16)
                        root.editorVm.setExtruderForSelectedItems(two)
                    root.pendingExtruderDigit = -1
                    extruderDigitTimer.stop()
                } else {
                    root.pendingExtruderDigit = digit
                    extruderDigitTimer.restart()
                }
                event.accepted = true
            }
            break
        }
    }


    // GAP-5: 500ms two-digit filament window (upstream on_char starts a
    // 500ms timer on the first digit and commits on expiry).
    property int pendingExtruderDigit: -1
    Timer {
        id: extruderDigitTimer
        interval: 500
        onTriggered: {
            if (root.pendingExtruderDigit >= 1 && root.editorVm)
                root.editorVm.setExtruderForSelectedItems(root.pendingExtruderDigit)
            root.pendingExtruderDigit = -1
        }
    }

}
