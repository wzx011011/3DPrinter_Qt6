import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// ─────────────────────────────────────────────────────────────────────────────
// ObjColorDialog.qml — Phase 236 (DLG-03) OBJ mtl color -> extruder mapping.
//
// Upstream: when an OBJ with a multi-color .mtl is imported, the
// ObjImportColorDialog lists the material colors and lets the user assign an
// extruder; the chosen extruder is applied to the new object.
//
// OWzx data flow:
//   ProjectService::objMtlColors parses the sibling .mtl (Kd lines) ->
//   EditorViewModel::pendingObjColors + objColorMappingRequested ->
//   this dialog -> applyPendingObjColors(extruderId) sets every volume of the
//   pending object to the chosen extruder.
// ─────────────────────────────────────────────────────────────────────────────

CxDialog {
    id: root
    modal: true
    // U02: upstream runs ObjImportColorDialog modally (CenterOnParent,
    // ObjColorDialog.cpp:175) — Esc = cancel, which now also dismisses the
    // pending payload like the Cancel button.
    closePolicy: Popup.CloseOnEscape
    dialogTitle: qsTr("OBJ 颜色分配")
    width: 420
    height: 360
    padding: Theme.spacingXL

    required property var editorVm

    property string targetObjectName: ""
    property int extruderCount: 4
    property int selectedExtruder: 0

    signal applyRequested(int extruderId)

    readonly property var colors: root.editorVm ? root.editorVm.pendingObjColors : []

    function extruderLabel(i) {
        return qsTr("挤出机 %1").arg(i + 1)
    }

    // U02: cancel / ✕ discard the pending mapping without touching the model
    // (upstream close-without-confirm). reject() routes through onRejected.
    onRejected: {
        if (root.editorVm && root.editorVm.dismissPendingObjColors)
            root.editorVm.dismissPendingObjColors()
    }

    contentItem: ColumnLayout {
        spacing: Theme.spacingMD

        Text {
            Layout.fillWidth: true
            text: root.targetObjectName !== ""
                ? qsTr("模型“%1”的材质文件包含 %2 种颜色。请选择用于打印的挤出机：")
                    .arg(root.targetObjectName).arg(root.colors.length)
                : qsTr("模型的材质文件包含 %1 种颜色。请选择用于打印的挤出机：").arg(root.colors.length)
            color: Theme.textPrimary
            font.pixelSize: Theme.fontSizeMD
            wrapMode: Text.WordWrap
        }

        // Color swatches (read-only; the whole object maps onto one extruder —
        // per-color extruder assignment arrives with the per-extruder model)
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingSM

            Repeater {
                model: Math.min(root.colors.length, 8)

                Rectangle {
                    required property int index
                    // U02: 24x24 swatch (R10 control size).
                    width: 24
                    height: 24
                    radius: Theme.radiusSM
                    color: root.colors[index] !== undefined ? root.colors[index] : Theme.bgCard
                    border.color: Theme.borderDefault
                    border.width: 1
                    ToolTip.visible: swatchHover.hovered
                    ToolTip.text: root.colors[index] !== undefined ? root.colors[index] : ""
                    HoverHandler { id: swatchHover }
                }
            }

            Text {
                visible: root.colors.length > 8
                text: qsTr("+%1").arg(root.colors.length - 8)
                color: Theme.textTertiary
                font.pixelSize: Theme.fontSizeXS
            }

            Item { Layout.fillWidth: true }
        }

        // Extruder picker
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: Theme.bgInset
            radius: Theme.radiusSM
            border.color: Theme.borderSubtle
            border.width: 1
            clip: true

            ListView {
                id: extruderList
                anchors.fill: parent
                anchors.margins: Theme.spacingXS
                clip: true
                model: root.extruderCount
                spacing: Theme.spacingXXS
                currentIndex: root.selectedExtruder
                // UI-review-helium P2: the list was mouse-only; give it a
                // focus chain entry plus arrow-key selection.
                activeFocusOnTab: true
                Keys.onUpPressed: extruderList.decrementCurrentIndex()
                Keys.onDownPressed: extruderList.incrementCurrentIndex()
                Keys.onReturnPressed:
                    root.selectedExtruder = extruderList.currentIndex
                Keys.onEnterPressed:
                    root.selectedExtruder = extruderList.currentIndex
                Keys.onSpacePressed:
                    root.selectedExtruder = extruderList.currentIndex

                delegate: Rectangle {
                    required property int index
                    width: parent.width
                    height: 32
                    radius: Theme.radiusSM
                    color: extruderList.currentIndex === index ? Theme.accentSubtle
                           : (extruderHover.hovered ? Theme.bgHover : "transparent")
                    border.width: extruderList.activeFocus
                                  && extruderList.currentIndex === index ? 1 : 0
                    border.color: Theme.borderFocus

                    Accessible.role: Accessible.ListItem
                    Accessible.name: root.extruderLabel(index)
                    Accessible.selected: extruderList.currentIndex === index
                    Accessible.onPressAction: {
                        root.selectedExtruder = index
                        extruderList.currentIndex = index
                    }

                    Row {
                        anchors.verticalCenter: parent.verticalCenter
                        anchors.left: parent.left
                        anchors.leftMargin: Theme.spacingSM
                        spacing: Theme.spacingSM

                        Rectangle {
                            anchors.verticalCenter: parent.verticalCenter
                            width: 16
                            height: 16
                            radius: Theme.radiusLG
                            color: extruderList.currentIndex === index ? Theme.accent : Theme.bgCard
                        }

                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            text: root.extruderLabel(index)
                            color: extruderList.currentIndex === index ? Theme.textPrimary : Theme.textSecondary
                            font.pixelSize: Theme.fontSizeSM
                        }
                    }

                    HoverHandler { id: extruderHover }
                    TapHandler {
                        onTapped: {
                            root.selectedExtruder = index
                            extruderList.currentIndex = index
                        }
                    }
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignRight
            spacing: Theme.spacingMD

            CxButton {
                text: qsTr("取消")
                cxStyle: CxButton.Style.Secondary
                onClicked: root.reject()
            }
            CxButton {
                text: qsTr("确定")
                cxStyle: CxButton.Style.Primary
                onClicked: {
                    root.applyRequested(root.selectedExtruder)
                    root.accept()
                }
            }
        }
    }
}
