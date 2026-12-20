import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

CxDialog {
    id: root
    objectName: "objColorDialog"
    required property var editorVm
    property var configVm: Backend.configViewModel
    MixedFilamentHost {
        id: objMix
        configVm: root.configVm
        editorVm: root.editorVm
    }
    property string targetObjectName: ""
    readonly property var colors: editorVm ? editorVm.pendingObjColors : []
    readonly property var choices: editorVm ? editorVm.objColorChoices : ({})
    readonly property var mapping: editorVm ? editorVm.objColorMapping : ({})
    readonly property bool busy: !!mapping.busy

    dialogTitle: qsTr("分配 OBJ 颜色")
    width: Math.min(680, Overlay.overlay ? Overlay.overlay.width - 32 : 680)
    height: Math.min(580, Overlay.overlay ? Overlay.overlay.height - 32 : 580)
    padding: Theme.spacingXL
    onClosed: objMix.close()
    onRejected: if (editorVm) editorVm.dismissPendingObjColors()
    onOpened: {
        rows.positionViewAtBeginning()
        limit.forceActiveFocus()
    }
    onMappingChanged: {
        if (visible && !mapping.maximum)
            close()
    }

    contentItem: ColumnLayout {
        spacing: Theme.spacingMD

        Text {
            Layout.fillWidth: true
            text: root.mapping.parts > 1
                ? qsTr("%1 个部件 · %2 种颜色").arg(root.mapping.parts).arg(root.colors.length)
                : qsTr("%1 · %2 种颜色").arg(root.targetObjectName).arg(root.colors.length)
            textFormat: Text.PlainText
            elide: Text.ElideMiddle
            font.pixelSize: Theme.fontSizeMD
            font.bold: true
            color: Theme.textPrimary
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingSM
            enabled: !root.busy
            Text {
                id: limitLabel
                text: qsTr("颜色上限")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeMD
            }
            CxSpinBox {
                id: limit
                objectName: "objColorLimit"
                Accessible.name: limitLabel.text
                editable: true
                from: 1
                to: root.mapping.maximum || 1
                // Both properties change on import. Re-evaluate when the
                // range expands after the model has supplied its colors.
                value: Math.min(to, root.colors.length || 1)
                enabled: to > 1
                onValueModified: root.editorVm.setObjColorLimit(value)
            }
            Item { Layout.fillWidth: true }
            CxButton {
                objectName: "objColorMatch"
                cxStyle: CxButton.Style.Secondary
                text: qsTr("匹配现有耗材")
                toolTipText: qsTr("按色差为每一行选择最接近的项目耗材")
                onClicked: root.editorVm.resetObjColors(true)
            }
            CxButton {
                objectName: "objColorReset"
                cxStyle: CxButton.Style.Secondary
                text: qsTr("重置")
                onClicked: root.editorVm.resetObjColors(false)
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacingMD
            spacing: Theme.spacingXL
            Text {
                text: qsTr("模型颜色")
                Layout.preferredWidth: 126
                font.pixelSize: Theme.fontSizeSM
                color: Theme.textSecondary
            }
            Text {
                text: qsTr("打印耗材")
                Layout.fillWidth: true
                font.pixelSize: Theme.fontSizeSM
                color: Theme.textSecondary
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: Theme.bgInset
            radius: Theme.radiusSM
            border.color: Theme.borderSubtle
            ListView {
                id: rows
                objectName: "objColorRows"
                anchors.fill: parent
                anchors.margins: 1
                clip: true
                enabled: !root.busy
                model: root.colors
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {}
                delegate: Rectangle {
                    id: row
                    required property int index
                    required property string modelData
                    width: rows.width
                    height: Math.max(46, selector.implicitHeight + Theme.spacingMD)
                    color: selector.activeFocus ? Theme.accentSubtle : "transparent"

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spacingMD
                        anchors.rightMargin: Theme.spacingXL
                        spacing: Theme.spacingXL

                        RowLayout {
                            Layout.preferredWidth: 126
                            spacing: Theme.spacingSM
                            Rectangle {
                                Layout.preferredWidth: 24
                                Layout.preferredHeight: 24
                                radius: Theme.radiusSM
                                color: row.modelData
                                border.color: Theme.borderDefault
                            }
                            Text {
                                Layout.fillWidth: true
                                text: row.modelData
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontSizeMD
                            }
                        }
                        CxComboBox {
                            id: selector
                            objectName: "objColorTarget" + row.index
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            Accessible.name: qsTr("颜色 %1 的打印耗材").arg(row.modelData)
                            model: root.choices.names || []
                            swatchColors: root.choices.colors || []
                            swatchLabels: root.choices.labels || []
                            currentIndex: root.mapping.selected && row.index >= 0 && row.index < root.mapping.selected.length
                                ? root.mapping.selected[row.index] : -1
                            // Changing currentIndex transfers keyboard focus to
                            // the delegate and interrupts the open combo box.
                            onActiveFocusChanged: if (activeFocus) rows.positionViewAtIndex(row.index, ListView.Contain)
                            onActivated: function(choice) {
                                root.editorVm.assignObjColor(row.index, root.choices.ids[choice])
                            }
                        }
                        CxButton {
                            objectName: "objMix" + row.index
                            compact: true
                            cxStyle: CxButton.Style.Secondary
                            text: qsTr("调色")
                            Accessible.name: qsTr("为 %1 调色").arg(row.modelData)
                            onClicked: objMix.forObj(row.index, row.modelData)
                        }
                    }
                    Rectangle {
                        anchors.bottom: parent.bottom
                        width: parent.width
                        height: 1
                        color: Theme.borderSubtle
                    }
                }
            }
        }

        Text {
            Layout.fillWidth: true
            visible: !!root.mapping.uncolored
            text: qsTr("%1 个三角面没有颜色或缺少材质，将保留未涂色状态。").arg(root.mapping.uncolored || 0)
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.Wrap
        }
        Text {
            Layout.fillWidth: true
            objectName: "objColorStatus"
            text: root.mapping.error || (root.busy ? qsTr("正在生成面涂装…")
                 : root.mapping.newCount > 0
                     ? qsTr("应用时新增 %1 个项目耗材，沿用首个实体耗材的预设。请核对实际装料。").arg(root.mapping.newCount)
                     : qsTr("取消将保留模型，不应用颜色分配。"))
            color: root.mapping.error ? Theme.statusError : Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.Wrap
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            Item { Layout.fillWidth: true }
            CxButton {
                text: qsTr("取消")
                objectName: "objColorCancel"
                cxStyle: CxButton.Style.Secondary
                onClicked: root.reject()
            }
            CxButton {
                objectName: "objColorApply"
                text: qsTr("应用涂装")
                enabled: !!root.mapping.canApply
                onClicked: root.editorVm.applyPendingObjColors()
            }
        }
    }
}
