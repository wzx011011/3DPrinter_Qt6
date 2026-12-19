import QtQuick
pragma ComponentBehavior: Bound
import OWzx

// -----------------------------------------------------------------------------
// RecenterDialog.qml - out-of-bounds prompt. Geometry follows upstream
// OrcaSlicer RecenterDialog.cpp (third_party/OrcaSlicer/src/slic3r/GUI);
// the copy is a REGISTERED DEVIATION (UI-review-helium P1, 2026-12-19):
//
// Upstream structure (RecenterDialog.cpp):
//   - Window 475 wide with content-fit height: SetSize/SetMinSize(475,-1) +
//     Fit() over a 1px top line (m_line_top) + a 100px draw spacer
//     (DRAW_PANEL_SIZE.y) + the button row (:10, :28, :35-37, :43-46).
//   - Self-drawn hint starting at BORDER=25 wrapped to the 475-2*25 text
//     width (:9-12, :18-19, :57, :65-146). No object list, no panel border,
//     no empty state.
//   - DialogButtons {"OK","Cancel"}: OK = Confirm/primary, Cancel = Regular,
//     right-aligned, 10 gap between buttons, each with 10 top/bottom/right
//     margins (DialogButtons.cpp:135-151, Button.hpp:12); the panel itself
//     adds 10 bottom/right border in the main sizer (:37).
//   - Title is the generic _L("Confirm") (:16); style wxCLOSE_BOX|wxCAPTION
//     (RecenterDialog.hpp:30) -> closes via Esc / title-bar close box.
//
// Deviation rationale: upstream's OK sends the printer a go-home command
// (StatusPanel.cpp:2932-2934 command_go_home), so its copy says "Please home
// all axes ... Go Home". OWzx raises this dialog from the OUT-OF-BED check
// (BackendContext.cpp:249-250 recenterPromptRequested; trigger chain locked
// by tests/QmlUiAuditTests.cpp:10413) and confirm routes through main.qml's
// onRecenterRequested -> EditorViewModel::recenterObjectsOutsideBed -- a
// pure software re-centering of the objects, no hardware homing involved.
// The home-axes copy asked the user for a printer action the button never
// performs, so it now states the actual behavior (objects outside the bed,
// centered onto the plate).
//
// Usage (unchanged wiring in main.qml):
//   RecenterDialog {
//       editorVm: Backend.editorViewModel
//       onRecenterRequested: Backend.editorViewModel.recenterObjectsOutsideBed()
//   }
// -----------------------------------------------------------------------------

CxDialog {
    id: root
    modal: true
    // U01: upstream RecenterDialog is a wxCLOSE_BOX|wxCAPTION modal closed by
    // Esc / the close box / its buttons (RecenterDialog.hpp:30). Keep the
    // CxDialog default (CloseOnEscape) -- do not override closePolicy here.
    dialogTitle: qsTr("对象超出热床")
    width: 475                     // upstream DRAW_PANEL_SIZE.x (:10, :43-44)
    // Upstream Fit() height (RecenterDialog.cpp:43-46): the 1px top line is
    // already the CxDialog header separator; then the 100px draw area (:36),
    // 10 button top margin, the button row, and the 20 bottom inset
    // (10 DialogButtons margin + 10 sizer border, :37 + DialogButtons.cpp:140-151).
    // QQC2 Dialog does not adopt a custom contentItem's implicit size for the
    // popup itself, so the height is computed here instead of left implicit.
    // The deviated copy wraps to ~3 lines at this width, so the draw area
    // reserves the upstream 100px + one spare line.
    height: 44 + 118 + 10 + btnRow.implicitHeight + 20
    padding: 0

    // Injected by main.qml (editorVm: Backend.editorViewModel). Wiring-only:
    // the dialog shows no object list, so nothing reads the model here; the
    // objectsOutsideBed property stays on EditorViewModel.
    required property var editorVm

    signal recenterRequested()

    // Content metrics are upstream literals: DRAW_PANEL_SIZE.y=100, BORDER=25
    // (RecenterDialog.cpp:9-10); the button row keeps 10 top margin, and
    // 20 right/bottom insets = DialogButtons inner margin 10 + the panel's
    // 10 sizer border (:37, DialogButtons.cpp:140-151).
    contentItem: Item {
        implicitWidth: 475
        implicitHeight: 118 + 10 + btnRow.implicitHeight + 20

        // The draw area with the hint at (25,25); font mirrors
        // Label::Body_14, color uses the neutral text token for the upstream
        // gray (107,107,107) (:12, :68).
        Text {
            x: 25
            y: 25
            width: parent.width - 50
            text: qsTr("检测到部分对象位于热床打印范围之外。是否将它们移动到打印板中心？\n超出范围的对象无法正常切片，也可能导致打印越界。")
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeLG   // upstream Label::Body_14
            wrapMode: Text.WordWrap
        }

        // Upstream row: [stretch] primary 10 secondary, right-aligned with
        // 10 button gap (DialogButtons.cpp:145-151).
        Row {
            id: btnRow
            anchors.right: parent.right
            anchors.rightMargin: Theme.insetXL
            anchors.bottom: parent.bottom
            anchors.bottomMargin: Theme.insetXL
            spacing: Theme.spacingMD   // upstream ChoiceButtonGap() = 10 (Button.hpp:12)

            CxButton {
                text: qsTr("居中对象")
                cxStyle: CxButton.Style.Primary
                onClicked: {
                    // Confirm ends the modal and main.qml routes the
                    // recenter action (EditorViewModel::
                    // recenterObjectsOutsideBed) -- the software move this
                    // dialog actually performs.
                    root.recenterRequested()
                    root.accept()
                }
            }
            CxButton {
                text: qsTr("取消")
                cxStyle: CxButton.Style.Secondary
                onClicked: root.reject()
            }
        }
    }
}
