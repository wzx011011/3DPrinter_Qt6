import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// PrepareDialogHosts — the 5.2 batch 2 page-level dialog composition: the
// CloneDialog (opened through editorVm.requestCloneDialog() -> the
// cloneDialogRequested signal; upstream Plater::clone_selection opens it
// from every entry) and the add-primitive flow (upstream
// ObjectList::primitive_size: with the dialog preference off the undoable VM
// API runs directly with the bed-scaled/saved defaults; otherwise the size
// dialog opens and only its OK reaches the VM, so a cancel leaves no undo
// entry).
Item {
    id: root

    required property var editorVm

    // ── 5.2 batch 2: CloneDialog + PrimitiveSizeDialog hosting ──────────────
    // Every Clone entry (object context menu, Edit menu, Ctrl+K) reaches the
    // dialog through editorVm.requestCloneDialog() -> cloneDialogRequested
    // (upstream Plater::clone_selection opens CloneDialog from every entry).
    CloneDialog {
        id: cloneDialog
        editorVm: root.editorVm
    }
    Connections {
        target: root.editorVm
        function onCloneDialogRequested() {
            if (root.editorVm && root.editorVm.cloneSelectionCount() > 0)
                cloneDialog.open()
        }
    }

    // Add-primitive flow (upstream ObjectList::primitive_size): with the
    // dialog preference off the undoable VM API runs directly with the
    // bed-scaled/saved defaults; otherwise the size dialog opens and only
    // its OK reaches the VM (a cancel leaves no undo entry, matching
    // upstream's snapshot-after-dialog ordering).
    PrimitiveSizeDialog {
        id: primitiveSizeDialog
        editorVm: root.editorVm
    }
    function requestAddPrimitiveFlow(primitiveType, volumeType) {
        if (!root.editorVm)
            return
        if (!root.editorVm.primitiveSizeDialogEnabled()) {
            const fields = root.editorVm.primitiveSizeFields(primitiveType)
            const values = fields.map(function(f) { return f.value })
            if (volumeType < 0)
                // Whole-object adds target the current plate (upstream
                // load_shape_object; the context-menu flow has already
                // switched the current plate before this runs).
                root.editorVm.addPrimitiveToPlate(primitiveType, values, true)
            else
                root.editorVm.addPrimitive(root.editorVm.selectedObjectIndex,
                                           primitiveType, volumeType, values, true)
            return
        }
        primitiveSizeDialog.primitiveType = primitiveType
        primitiveSizeDialog.volumeType = volumeType
        primitiveSizeDialog.open()
    }

    // ── 5.2 batch B5: non-manifold cut-result prompt (upstream GLGizmoCut.cpp
    // :3639-3682 shows the YES/NO dialog once per cut whose results carry open
    // edges; YES repairs with the engine ModelVolume::repair, NO declines).
    // Pure presentation: the VM owns the pending list, the undoable repair,
    // and the dismiss.
    ConfirmDialog {
        id: cutNonManifoldDialog
        objectName: "cutNonManifoldDialog"
        dialogTitle: qsTr("非流形边警告")
        message: qsTr("切割工具产生了非流形边，是否立即修复？")
        confirmText: qsTr("立即修复")
        cancelText: qsTr("否")
        destructive: true
        onRejected: if (root.editorVm) root.editorVm.dismissPendingNonManifoldCutResults()
    }
    Connections {
        target: root.editorVm
        function onCutNonManifoldDetected(affectedVolumeCount) {
            cutNonManifoldDialog.openWithAction(function() {
                if (root.editorVm)
                    root.editorVm.requestMeshRepair(true)
            })
        }
    }

    CxDialog {
        id: repairProgress
        objectName: "meshRepairProgress"
        dialogTitle: qsTr("修复模型")
        visible: !!root.editorVm && !!root.editorVm.meshRepairBusy
        onRejected: if (root.editorVm) root.editorVm.cancelMeshRepair()
        padding: Theme.spacingXL

        RowLayout {
            spacing: Theme.spacingLG
            CxBusyIndicator { running: repairProgress.visible }
            Text {
                text: qsTr("正在修复网格...")
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeMD
            }
            CxButton {
                text: qsTr("取消")
                cxStyle: CxButton.Style.Secondary
                onClicked: repairProgress.reject()
            }
        }
    }
}
