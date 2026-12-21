import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// ─────────────────────────────────────────────────────────────────────────────
// ConfirmDialog.qml — Phase 169 (XD-01) shared destructive-action confirm.
//
// Pattern: every destructive trigger (delete / clear / remove / disconnect)
// routes through this dialog instead of firing immediately. Mirrors upstream
// OrcaSlicer's MessageDialog-based confirmation flow (GUI_Msg.cpp MessageCN).
//
// U17 (confirm-dialog): upstream focuses the default (Yes/OK) button so
// Enter confirms it (MsgDialog.cpp:186-187 add_button set_focus, driven by
// wxYES_DEFAULT; Plater.cpp:17725-17727) and sizes the dialog to its content
// (MsgDialog.cpp:35 wxSize(360, -1) + finalize() Fit, MsgDialog.cpp:227-233).
// Defer (registered): 64px icon column (brand logo/question asset, no asset
// in src/qml_gui/assets/), post-confirm Home jump (main.qml is held by U35).
// Usage:
//   ConfirmDialog {
//       id: deleteConfirm
//       title: qsTr("删除选中")
//       message: qsTr("确定要删除选中的对象吗？此操作不可撤销（但可通过撤销恢复）。")
//       confirmText: qsTr("删除")
//       cancelText: qsTr("取消")
//       onAccepted: // execute the destructive action
//       onRejected: // no-op (default)
//   }
//   // Caller:
//   deleteConfirm.openWithAction(function() { /* the destructive call */ })
// ─────────────────────────────────────────────────────────────────────────────

CxDialog {
    id: root
    modal: true
    dialogTitle: ""
    width: 420
    height: Math.min(
        Math.max(168, confirmLayout.implicitHeight + Theme.dialogHeaderHeight + 2 * Theme.spacingXL),
        Math.min(Overlay.overlay ? Overlay.overlay.height - 2 * Theme.spacingXL : 480, 420)
    )
    padding: 0

    // Dialog contents
    property string message: ""
    property string confirmText: qsTr("确定")
    property string cancelText: qsTr("取消")
    property bool destructive: true   // styles the confirm button as Danger

    // The action to run on accept. Set via openWithAction(fn).
    property var _action: null

    // Phase 171 hotfix: removed `signal accepted()` / `signal rejected()` —
    // these are inherited from QtQuick.Controls Dialog (the CxDialog base)
    // and redeclaring them triggered "Duplicate signal name" at QML compile
    // time, which made ConfirmDialog fail to register as a type, which made
    // HomePage (which uses ConfirmDialog) fail to load, which made the whole
    // app exit with -1. The base Dialog emits accepted()/rejected()
    // automatically when accept()/reject() are called.

    function openWithAction(action) {
        root._action = action
        root.open()
    }

    // The confirmed destructive action (shared by click + Enter/Return).
    function runAction() {
        if (root._action) {
            try { root._action() } catch (e) { console.warn("ConfirmDialog action threw:", e) }
        }
        root.accept()
    }

    onRejected: {
        root._action = null
    }

    onAboutToShow: confirmButton.forceActiveFocus()

    ColumnLayout {
        id: confirmLayout
        anchors.fill: parent
        anchors.margins: Theme.spacingXL
        spacing: Theme.spacingLG

        CxScrollView {
            id: messageScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth
            implicitHeight: messageText.implicitHeight

            Text {
                id: messageText
                objectName: "confirmMessage"
                width: messageScroll.availableWidth
                text: root.message
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeMD
                wrapMode: Text.WordWrap
                textFormat: Text.AutoText
                verticalAlignment: Text.AlignVCenter
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignRight
            spacing: Theme.spacingMD

            CxButton {
                text: root.cancelText
                cxStyle: CxButton.Style.Secondary
                onClicked: root.reject()
            }
            CxButton {
                id: confirmButton
                // U17 (UI-review-helium P2): upstream focuses the default
                // button so Enter confirms it (MsgDialog.cpp:186-187). The
                // button takes active focus on open; Return/Enter then run
                // the confirm action.
                text: root.confirmText
                cxStyle: root.destructive ? CxButton.Style.Danger : CxButton.Style.Primary
                activeFocusOnTab: true
                onClicked: root.runAction()
                Keys.onReturnPressed: root.runAction()
                Keys.onEnterPressed: root.runAction()
            }
        }
    }
}
