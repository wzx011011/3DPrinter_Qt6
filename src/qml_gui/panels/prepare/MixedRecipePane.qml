pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls
import QtQuick.Dialogs as Platform
import OWzx

ColumnLayout {
    id: root
    required property var vm
    readonly property var query: vm ? vm.search : ({})
    readonly property bool missing: !!query.missing?.length
    spacing: Theme.spacingMD

    RowLayout {
        Layout.fillWidth: true
        Text {
            text: qsTr("目标色")
            font.pixelSize: Theme.fontSizeMD
            font.bold: true
            color: Theme.textPrimary
        }
        CxTextField {
            id: input
            objectName: "mixedTarget"
            Layout.fillWidth: true
            Layout.minimumWidth: 90
            placeholderText: "#RRGGBB"
            Accessible.name: qsTr("目标色十六进制值")
            text: root.query.target || ""
            onTextEdited: root.vm.setTarget(text)
        }
        Rectangle {
            objectName: "mixedTargetSwatch"
            Layout.preferredWidth: 26
            Layout.preferredHeight: 26
            radius: Theme.radiusSM
            color: root.query.targetColor || Theme.bgInset
            border.color: Theme.borderDefault
        }
        CxButton {
            objectName: "mixedPickTarget"
            text: qsTr("取色")
            cxStyle: CxButton.Style.Secondary
            onClicked: {
                picker.selectedColor = root.query.targetColor || root.vm.preview.color || Theme.accent
                picker.open()
            }
        }
        CxButton {
            objectName: "mixedClearTarget"
            text: qsTr("清空")
            cxStyle: CxButton.Style.Ghost
            enabled: !!input.text
            onClicked: root.vm.setTarget("")
        }
    }
    Platform.ColorDialog {
        id: picker
        title: qsTr("选择目标色")
        onAccepted: root.vm.setTarget(selectedColor.toString().toUpperCase())
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacingSM
        Repeater {
            model: [qsTr("项目耗材"), "CMYW", "RYBW"]
            CxButton {
                required property int index
                required property string modelData
                objectName: "mixedMode" + index
                Layout.fillWidth: true
                text: modelData
                selected: root.query.mode === index
                cxStyle: CxButton.Style.Segment
                onClicked: root.vm.setMode(index)
            }
        }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacingSM
        CxComboBox {
            objectName: "mixedMaterial"
            model: root.vm ? root.vm.pool.materials || [] : []
            Layout.fillWidth: true
            Layout.minimumWidth: 70
            currentIndex: root.query.material ?? -1
            Accessible.name: qsTr("配方材料")
            onActivated: index => root.vm.setMaterial(index)
        }
        Text {
            text: qsTr("ΔE00 容差")
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
        }
        CxSpinBox {
            objectName: "mixedTolerance"
            editable: true
            from: 0
            to: 100
            value: root.query.tolerance ?? 2
            Accessible.name: qsTr("目标色差容差")
            onValueModified: root.vm.setTolerance(value)
        }
    }
    CxCheckBox {
        objectName: "mixedAvailableOnly"
        visible: !!root.query.mode
        checked: !!root.query.availableOnly
        text: qsTr("仅看项目已有的实体卷")
        onToggled: root.vm.setAvailableOnly(checked)
    }
    Text {
        Layout.fillWidth: true
        objectName: "mixedSearchStatus"
        text: root.query.error || (root.query.busy ? qsTr("正在计算本地配方…")
              : root.query.limited ? qsTr("已从最接近的 8 种颜色中搜索。")
              : input.text ? qsTr("按目标色差选配方 · 每卷至少 %1%").arg(root.query.minimum || 10)
              : qsTr("输入目标色查找配方。项目耗材按预设与颜色匹配，请自行核对实际装料。"))
        color: root.query.error ? Theme.statusError : Theme.textSecondary
        wrapMode: Text.Wrap
        font.pixelSize: Theme.fontSizeSM
    }
    Text {
        objectName: "mixedMissingRolls"
        Layout.fillWidth: true
        visible: root.missing
        text: (root.query.missing || []).join("\n") + "\n" + (root.query.blocked
              ? qsTr("可涂装槽不足，请先移除未使用的耗材。")
              : qsTr("请核对所需卷。确认仅新增项目耗材，不会确认设备装料。"))
        color: Theme.textSecondary
        font.pixelSize: Theme.fontSizeSM
        wrapMode: Text.Wrap
    }
    CxButton {
        objectName: "mixedConfirmRolls"
        visible: root.missing
        enabled: root.missing && !root.query.blocked
        text: qsTr("确认所需卷并添加到项目")
        cxStyle: CxButton.Style.Secondary
        onClicked: root.vm.confirmRolls()
    }
    Flow {
        Layout.fillWidth: true
        visible: results.count > 0
        spacing: Theme.spacingXS
        Repeater {
            model: [qsTr("成色优先"), qsTr("容差内低料费"), qsTr("最近单色")]
            delegate: CxButton {
                required property int index
                required property string modelData
                objectName: "mixedPriority" + index
                text: modelData
                compact: true
                cxStyle: CxButton.Style.Secondary
                enabled: !!root.vm && root.vm.candidates.some(c => c.ready
                         && (index === 0 || (index === 1 ? c.within && c.cost >= 0 : c.single)))
                onClicked: root.vm.choosePriority(index)
            }
        }
    }
    Text {
        Layout.fillWidth: true
        visible: results.count > 0 && !!root.vm && root.vm.candidates.some(c => c.cost >= 0)
        text: qsTr("按候选配方每 100 cm³ 估算材料费，未含冲刷和擦料塔。")
        wrapMode: Text.Wrap
        color: Theme.textSecondary
        font.pixelSize: Theme.fontSizeXS
    }
    ListView {
        id: results
        objectName: "mixedResults"
        visible: count > 0
        Layout.fillWidth: true
        Layout.preferredHeight: Math.min(contentHeight, root.missing ? 150 : 258)
        model: root.vm ? root.vm.candidates : []
        currentIndex: root.query.selected ?? -1
        clip: true
        spacing: Theme.spacingXS
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar {}
        delegate: AbstractButton {
            id: choice
            required property var modelData
            required property int index
            objectName: "mixedCandidate" + index
            width: results.width - Theme.spacingMD
            height: info.implicitHeight + Theme.spacingMD
            Accessible.name: modelData.description + " ΔE00 " + modelData.delta
            hoverEnabled: true
            background: Rectangle {
                color: choice.ListView.isCurrentItem ? Theme.accentSubtle
                     : choice.hovered ? Theme.bgHover : Theme.bgInset
                border.color: choice.visualFocus || choice.ListView.isCurrentItem
                            ? Theme.borderFocus : Theme.borderSubtle
                radius: Theme.radiusSM
            }
            RowLayout {
                id: info
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                anchors.margins: Theme.spacingMD
                spacing: Theme.spacingSM
                Rectangle {
                    Layout.preferredWidth: 32
                    Layout.preferredHeight: 32
                    color: choice.modelData.color
                    radius: Theme.radiusSM
                    border.color: Theme.borderDefault
                }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingXS
                    Text {
                        Layout.fillWidth: true
                        text: choice.modelData.description
                        font.pixelSize: Theme.fontSizeSM
                        font.bold: choice.ListView.isCurrentItem
                        wrapMode: Text.Wrap
                        color: Theme.textPrimary
                    }
                    Text {
                        Layout.fillWidth: true
                        text: choice.modelData.source + " · " + choice.modelData.color
                            + (choice.modelData.cost >= 0 ? " · " + (100 * choice.modelData.cost).toFixed(2) : "")
                        font.pixelSize: Theme.fontSizeXS
                        color: Theme.textSecondary
                        wrapMode: Text.Wrap
                    }
                }
                ColumnLayout {
                    spacing: Theme.spacingXS
                    Text {
                        text: "ΔE00 " + choice.modelData.delta
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeSM
                    }
                    Text {
                        text: !choice.modelData.ready ? qsTr("缺卷")
                            : choice.modelData.within ? qsTr("容差内") : qsTr("超出容差")
                        color: !choice.modelData.ready || !choice.modelData.within
                              ? Theme.statusWarning : Theme.statusSuccess
                        font.pixelSize: Theme.fontSizeXS
                    }
                }
            }
            onClicked: root.vm.chooseCandidate(index)
        }
    }
}
