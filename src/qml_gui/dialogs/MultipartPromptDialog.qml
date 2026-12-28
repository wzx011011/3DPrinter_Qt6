import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Layouts
import OWzx

// -----------------------------------------------------------------------------
// MultipartPromptDialog.qml - upstream Plater::add_model multi-part confirm
// (OrcaSlicer Plater.cpp): a non-project file that reads as several objects
// at multiple heights asks whether to load as a single object with multiple
// parts. YES converts via Model::convert_multipart_object in the service;
// closing the dialog (X / Esc) answers NO (objects stay separate), matching
// wxID_CANCEL != wxID_YES upstream.
//
// Behaviour lives in MultipartPrompt (src/core/services); this file only
// presents it. The prompt object is EditorViewModel.multipartPrompt.
// -----------------------------------------------------------------------------

CxDialog {
    id: root
    modal: true
    focus: true
    dialogTitle: qsTr("检测到多零件对象")
    width: 520
    padding: 20
    // QQC2 Dialog does not adopt a custom contentItem's implicit height
    // (see RecenterDialog): header 44 + content + padding.
    height: 44 + contentColumn.implicitHeight + topPadding + bottomPadding

    required property var prompt

    property bool answered: false

    function answer(yes) {
        root.answered = true
        if (root.prompt) root.prompt.finish(yes)
        root.close()
    }

    onAboutToShow: root.answered = false
    onOpened: yesButton.forceActiveFocus()
    onAboutToHide: if (!root.answered && root.prompt) root.prompt.finish(false)
    Component.onDestruction: if (!root.answered && root.prompt) root.prompt.finish(false)

    ColumnLayout {
        id: contentColumn
        anchors.fill: parent
        spacing: 12

        Text {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: Theme.textPrimary
            font.pixelSize: Theme.fontSizeMD
            text: root.prompt ? root.prompt.fileName : ""
        }
        Text {
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
            color: Theme.textPrimary
            font.pixelSize: Theme.fontSizeMD
            text: qsTr("该文件包含多个位于不同高度的对象。\n是否不将其视为多个对象，而是作为含多个零件的单个对象载入？")
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.insetMD
            Item { Layout.fillWidth: true }
            CxButton {
                id: yesButton
                text: qsTr("是")
                cxStyle: CxButton.Style.Primary
                onClicked: root.answer(true)
                Keys.onReturnPressed: root.answer(true)
                Keys.onEnterPressed: root.answer(true)
            }
            CxButton {
                id: noButton
                text: qsTr("否")
                cxStyle: CxButton.Style.Secondary
                onClicked: root.answer(false)
                Keys.onReturnPressed: root.answer(false)
                Keys.onEnterPressed: root.answer(false)
            }
        }
    }
}
