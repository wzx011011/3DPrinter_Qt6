import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Layouts
import OWzx

// ─────────────────────────────────────────────────────────────────────────────
// CloneDialog.qml — the clone-count dialog behind every Clone entry (upstream
// CloneDialog.cpp:31-80, opened by Plater::clone_selection from the object
// context menu, the Edit menu and Ctrl+K).
//
// Pure presentation: "份数" spans 1..1000 seeded with 1 on open; the
// auto-arrange checkbox is seeded from the persisted preference and written
// back through the same VM path the OK call persists again; the left "铺满"
// button runs the instances fill (upstream CloneDialog's Fill button calls
// plater()->fill_bed_with_instances, CloneDialog.cpp:45-51); Enter in the
// spin box submits OK.
// ─────────────────────────────────────────────────────────────────────────────

CxDialog {
    id: root

    required property var editorVm

    objectName: "cloneDialog"
    modal: true
    dialogTitle: qsTr("克隆")
    width: 340
    height: 230
    // 2026-12-19 W8 capture review (P1): padding was 0, so the Dialog placed
    // the contentItem at body x=0 — "份数:" hugged the dialog's left border
    // and the spin box ran to the right edge. The inset comes from the
    // Dialog's own padding (Qt Quick Controls positions the contentItem at
    // leftPadding/topPadding and sizes nothing), which keeps the contentItem
    // free of anchors.fill (the CXDIALOG-LAYOUT guard: anchors on a Dialog
    // contentItem fight the Controls layout and overlap the 44px header).
    // The header and background stay full-bleed: Dialog lays both outside
    // the padded content area.
    padding: Theme.spacingXL

    function commit(count) {
        if (root.editorVm)
            root.editorVm.cloneSelectedObjects(count, autoArrange.checked)
        root.accept()
    }

    onOpened: {
        // Upstream seeds the spin at 1 (CloneDialog.cpp:42) and the checkbox
        // from app_config "auto_arrange".
        copyCount.value = 1
        autoArrange.checked = root.editorVm ? root.editorVm.cloneAutoArrangePreferred : true
    }

    contentItem: ColumnLayout {
        // width mirrors the padding inset (root.width - 2 * spacingXL): the
        // Dialog positions the contentItem but does not resize it.
        width: root.width - 2 * Theme.spacingXL
        spacing: Theme.spacingMD

        RowLayout {
            spacing: Theme.spacingMD
            Layout.fillWidth: true

            Text {
                text: qsTr("份数:")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeMD
                Layout.preferredWidth: 110
            }

            CxSpinBox {
                id: copyCount
                objectName: "cloneCopyCount"
                Layout.fillWidth: true
                // Upstream SpinInput is a text input: typing a count is part
                // of the dialog contract, and the embedded TextInput then
                // emits accepted() on Return, which submits OK (upstream
                // CloneDialog's char-hook override).
                editable: true
                from: 1
                to: 1000
                onEditAccepted: enteredValue => root.commit(enteredValue)
            }
        }

        CxCheckBox {
            id: autoArrange
            text: qsTr("克隆后自动排版")
        }

        Item { Layout.fillHeight: true }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD

            // The left-aligned Fill button (upstream DialogButtons with
            // left_aligned Fill/OK/Cancel).
            CxButton {
                text: qsTr("铺满")
                cxStyle: CxButton.Style.Secondary
                onClicked: {
                    if (root.editorVm)
                        root.editorVm.fillBedWithInstances()
                    root.accept()
                }
            }

            Item { Layout.fillWidth: true }

            CxButton {
                text: qsTr("取消")
                cxStyle: CxButton.Style.Secondary
                onClicked: root.reject()
            }
            CxButton {
                text: qsTr("确定")
                cxStyle: CxButton.Style.Primary
                onClicked: root.commit(copyCount.value)
            }
        }
    }
}
