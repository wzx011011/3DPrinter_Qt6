import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

Item {
    id: root
    required property var editorVm
    // 多喷头批次 B: the mapping section reads the slot preset names / colours
    // through the config viewmodel (pure presentation pass-through).
    property var configVm: null

    function openRename(parentItem, plateIndex, currentName) {
        var dialog = plateRenameDialog.createObject(parentItem, {
            plateIndex: plateIndex,
            currentName: currentName
        })
        if (dialog)
            dialog.open()
    }

    function openSettings(parentItem, plateIndex) {
        if (!root.editorVm || plateIndex < 0)
            return
        var dialog = plateSettingsDialogComp.createObject(parentItem, {
            plateIndex: plateIndex,
            plateName: root.editorVm.plateName(plateIndex)
        })
        if (dialog)
            dialog.open()
    }

    function openObjectGridDialog(parentItem) {
        if (!root.editorVm || !root.editorVm.hasSelection)
            return
        var dialog = objectGridDialogComp.createObject(parentItem)
        if (dialog)
            dialog.open()
    }

    Component {
        id: plateRenameDialog
        CxDialog {
            id: dlg
            objectName: "plateRenameDialog"
            required property int plateIndex
            required property string currentName
            dialogTitle: qsTr("重命名平板")
            width: 340
            height: Math.max(164, renameCol.implicitHeight + Theme.dialogHeaderHeight + 2 * Theme.spacingLG)

            function commitRename() {
                var trimmed = nameField.text.trim()
                if (trimmed.length === 0)
                    return
                if (root.editorVm)
                    root.editorVm.renamePlate(dlg.plateIndex, trimmed)
                dlg.accept()
            }

            ColumnLayout {
                id: renameCol
                anchors.fill: parent
                spacing: 12

                CxTextField {
                    id: nameField
                    objectName: "plateRenameField"
                    Layout.fillWidth: true
                    text: dlg.currentName
                    font.pixelSize: Theme.fontSize13
                    onAccepted: dlg.commitRename()
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Item { Layout.fillWidth: true }
                    CxButton {
                        text: qsTr("取消")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        onClicked: dlg.reject()
                    }
                    CxButton {
                        objectName: "plateRenameConfirm"
                        text: qsTr("确定")
                        compact: true
                        cxStyle: CxButton.Style.Primary
                        enabled: nameField.text.trim().length > 0
                        onClicked: dlg.commitRename()
                    }
                }
            }

            onOpened: { nameField.forceActiveFocus(); nameField.selectAll() }
            onClosed: destroy()
        }
    }

    // 平板设置对话框（对齐上游 PlateSettingsDialog）
    Component {
        id: plateSettingsDialogComp
        CxDialog {
            id: settingsDlg
            objectName: "plateSettingsDialog"
            required property int plateIndex
            property string plateName: ""
            property int extruderCount: root.editorVm ? root.editorVm.plateExtruderCount(settingsDlg.plateIndex) : 1
            dialogTitle: settingsDlg.plateName.length > 0
                ? qsTr("平板设置") + " — " + settingsDlg.plateName : qsTr("平板设置")
            width: 420
            height: Math.min(
                settingsCol.implicitHeight + Theme.dialogHeaderHeight
                + settingsDlg.topPadding + settingsDlg.bottomPadding + settingsDlg.spacing + 4,
                Overlay.overlay ? Overlay.overlay.height - 48 : 760)

            // 挤出机颜色数组（对齐上游 DragCanvas extruder colors）
            property var extruderColors: [Theme.statusError, Theme.accentDark, Theme.extruderPalette[0], Theme.statusWarning]

            CxScrollView {
                id: settingsScroll
                anchors.fill: parent
                clip: true
                contentWidth: availableWidth
                contentHeight: settingsCol.implicitHeight
                ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
                ScrollBar.vertical.policy: settingsCol.implicitHeight > availableHeight + 1
                    ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff

                ColumnLayout {
                    id: settingsCol
                    width: settingsScroll.availableWidth - (settingsScroll.ScrollBar.vertical.visible ? 12 : 0)
                    spacing: 12

                // 平板名称
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingMD
                    Text {
                        text: qsTr("平板名称")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeMD
                        Layout.preferredWidth: 100
                    }
                    CxTextField {
                        id: psNameField
                        Layout.fillWidth: true
                        text: settingsDlg.plateName
                        maximumLength: 20
                        font.pixelSize: Theme.fontSizeMD
                    }
                }

                // 热床类型（Q11-④: labels from editorVm.bedTypeLabels — the
                // single source indexed by the libslic3r BedType enum,
                // PrintConfig.hpp:404-412. The former inline 8-label table
                // (92a9670, with its fabricated "btDEF/btER" comment enums)
                // was misaligned with that order and offered a fabricated
                // 8th "自定义" value that serialized out of bounds.)
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingMD
                    Text {
                        text: qsTr("热床类型")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeMD
                        Layout.preferredWidth: 100
                    }
                    CxComboBox {
                        id: bedTypeCombo
                        Layout.fillWidth: true
                        model: root.editorVm ? root.editorVm.bedTypeLabels : []
                        currentIndex: root.editorVm ? root.editorVm.plateBedType(settingsDlg.plateIndex) : 0
                        onActivated: function(index) {
                            if (root.editorVm) root.editorVm.setPlateBedType(settingsDlg.plateIndex, index)
                        }
                    }
                }

                // 打印顺序（对齐上游 PlateSettingsDialog print sequence: ByDefault/ByLayer/ByObject）
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingMD
                    Text {
                        text: qsTr("打印顺序")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeMD
                        Layout.preferredWidth: 100
                    }
                    CxComboBox {
                        id: printSeqCombo
                        Layout.fillWidth: true
                        model: [qsTr("跟随全局"), qsTr("按层打印"), qsTr("按对象打印")]
                        currentIndex: root.editorVm ? root.editorVm.platePrintSequence(settingsDlg.plateIndex) : 0
                        onActivated: function(index) {
                            if (root.editorVm) root.editorVm.setPlatePrintSequence(settingsDlg.plateIndex, index)
                        }
                    }
                }

                // 螺旋花瓶模式（对齐上游 PlateSettingsDialog spiral mode）
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingMD
                    Text {
                        text: qsTr("螺旋花瓶")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeMD
                        Layout.preferredWidth: 100
                    }
                    CxComboBox {
                        id: spiralCombo
                        Layout.fillWidth: true
                        model: [qsTr("跟随全局"), qsTr("开启"), qsTr("关闭")]
                        currentIndex: root.editorVm ? root.editorVm.plateSpiralMode(settingsDlg.plateIndex) : 0
                        onActivated: function(index) {
                            if (root.editorVm) root.editorVm.setPlateSpiralMode(settingsDlg.plateIndex, index)
                        }
                    }
                }

                // ── IDEX/IQEX 并行模式 + 多喷头耗材映射（多喷头批次 B）——
                // 独立组件，见 PrepareMultiNozzleMappingSection.qml
                // （PHASE-E-QML 拆分；模式选择器 + 映射区同源）。
                PrepareMultiNozzleMappingSection {
                    id: mappingSection
                    Layout.fillWidth: true
                    Layout.preferredHeight: mappingSection.contentHeight
                    editorVm: root.editorVm
                    configVm: root.configVm
                    plateIndex: settingsDlg.plateIndex
                }

                // ── 首层耗材顺序（对齐 upstream first_layer_print_sequence）──
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: firstLayerCol.implicitHeight + 16
                    radius: Theme.radiusLG
                    color: Theme.bgSurface
                    border.color: Theme.borderSubtle
                    border.width: 1

                    ColumnLayout {
                        id: firstLayerCol
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 8

                        Text {
                            text: qsTr("首层耗材顺序")
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeMD
                            font.bold: true
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Theme.spacingMD
                            Text {
                                text: qsTr("模式")
                                color: Theme.textSecondary
                                font.pixelSize: Theme.fontSizeSM
                                Layout.preferredWidth: 60
                            }
                            CxComboBox {
                                id: firstLayerSeqChoiceCombo
                                Layout.fillWidth: true
                                model: [qsTr("自动"), qsTr("自定义")]
                                onActivated: function(index) {
                                    if (root.editorVm) root.editorVm.setPlateFirstLayerSeqChoice(settingsDlg.plateIndex, index)
                                }
                            }
                        }

                        // 自定义顺序：拖拽排序的挤出机列表（对齐上游 DragCanvas）
                        Text {
                            text: qsTr("挤出机顺序（拖拽调整）")
                            color: Theme.textSecondary
                            font.pixelSize: Theme.fontSizeSM
                            visible: firstLayerSeqChoiceCombo.currentIndex === 1
                        }

                        // DragCanvas-style 拖拽排序挤出机列表
                        Rectangle {
                            Layout.fillWidth: true
                            Layout.preferredHeight: firstLayerCanvas.height + 8
                            radius: Theme.radiusMD
                            color: Theme.bgElevated
                            visible: firstLayerSeqChoiceCombo.currentIndex === 1
                            property var dragData: null

                            // 初始化顺序（首次显示时从 ViewModel 加载）
                            property var seqOrder: {
                                if (!visible || !root.editorVm) return []
                                var order = root.editorVm.plateFirstLayerSeqOrder(settingsDlg.plateIndex)
                                // order 为空时生成默认顺序 1..N
                                if (!order || order.length === 0) {
                                    order = []
                                    for (var i = 1; i <= settingsDlg.extruderCount; i++) order.push(i)
                                }
                                return order
                            }

                            onSeqOrderChanged: {
                                // 持久化到 ViewModel
                                if (visible && root.editorVm && seqOrder.length > 0)
                                    root.editorVm.setPlateFirstLayerSeqOrder(settingsDlg.plateIndex, seqOrder)
                            }

                            // 拖拽完成后交换顺序
                            function swapItems(fromIdx, toIdx) {
                                var arr = seqOrder.slice()
                                var tmp = arr[fromIdx]
                                arr[fromIdx] = arr[toIdx]
                                arr[toIdx] = tmp
                                seqOrder = arr
                            }

                            Flow {
                                id: firstLayerCanvas
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.top: parent.top
                                anchors.margins: 4
                                spacing: 6

                                Repeater {
                                    id: firstLayerSeqRepeater
                                    model: firstLayerCanvas.parent.seqOrder

                                    delegate: Item {
                                        required property var modelData
                                        required property int index
                                        width: pillRow.implicitWidth + 12
                                        height: 28
                                        property int seqIndex: index

                                        // 拖拽源
                                        Drag.active: pillDragMA.drag.active
                                        Drag.hotSpot.x: width / 2
                                        Drag.hotSpot.y: height / 2
                                        Drag.keys: ["first-layer-seq"]

                                        RowLayout {
                                            id: pillRow
                                            anchors.centerIn: parent
                                            spacing: 4

                                            // 挤出机颜色圆
                                            Rectangle {
                                                width: 18; height: 18; radius: Theme.radiusLG
                                                color: settingsDlg.extruderColors[(modelData - 1) % 4]
                                                border.width: 1
                                                border.color: parent.parent.pillDropArea.containsDrag ? "white" : "transparent"
                                            }
                                            Text {
                                                text: qsTr("%1").arg(modelData)
                                                color: Theme.textOnAccent
                                                font.pixelSize: Theme.fontSizeXS
                                                font.bold: true
                                                Layout.alignment: Qt.AlignVCenter
                                            }
                                            // 箭头（非最后一个时显示）
                                            Text {
                                                text: "›"
                                                color: Theme.textDisabled
                                                font.pixelSize: Theme.fontSizeLG
                                                visible: seqIndex < firstLayerSeqRepeater.count - 1
                                            }
                                        }

                                        // 拖拽视觉反馈
                                        Rectangle {
                                            anchors.fill: parent
                                            radius: Theme.radiusMD
                                            color: "transparent"
                                            border.width: 2
                                            border.color: pillDropArea.containsDrag ? Theme.accent : (pillDragMA.containsMouse ? Theme.borderActive : "transparent")
                                            opacity: pillDragMA.drag.active ? 0.3 : (pillDropArea.containsDrag ? 0.15 : 0)
                                        }

                                        // 拖拽目标区域
                                        DropArea {
                                            id: pillDropArea
                                            anchors.fill: parent
                                            keys: ["first-layer-seq"]
                                            onDropped: function(drop) {
                                                if (drop.source !== pillRow.parent && drop.source.seqIndex !== undefined) {
                                                    firstLayerCanvas.parent.swapItems(drop.source.seqIndex, seqIndex)
                                                }
                                                drop.accepted = true
                                            }
                                        }

                                        // 拖拽手势
                                        MouseArea {
                                            id: pillDragMA
                                            anchors.fill: parent
                                            cursorShape: Qt.OpenHandCursor
                                            drag.target: parent
                                            drag.axis: Drag.XAndYAxis
                                            hoverEnabled: true
                                            onReleased: function() {
                                                // 释放时复位位置
                                                parent.x = 0
                                                parent.y = 0
                                                parent.Drag.drop()
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                // ── 其他层耗材顺序（对齐 upstream other_layers_print_sequence + OtherLayersSeqPanel）──
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: otherLayerCol.implicitHeight + 16
                    radius: Theme.radiusLG
                    color: Theme.bgSurface
                    border.color: Theme.borderSubtle
                    border.width: 1

                    ColumnLayout {
                        id: otherLayerCol
                        anchors.fill: parent
                        anchors.margins: 8
                        spacing: 8

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 8
                            Text {
                                text: qsTr("其他层耗材顺序")
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontSizeMD
                                font.bold: true
                                Layout.fillWidth: true
                            }
                            CxComboBox {
                                id: otherLayersSeqChoiceCombo
                                Layout.preferredWidth: 100
                                model: [qsTr("自动"), qsTr("自定义")]
                                onActivated: function(index) {
                                    if (root.editorVm) root.editorVm.setPlateOtherLayersSeqChoice(settingsDlg.plateIndex, index)
                                }
                            }
                        }

                        // 自定义面板（对齐上游 OtherLayersSeqPanel）
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            visible: otherLayersSeqChoiceCombo.currentIndex === 1

                            // 层范围序列条目列表
                            Text {
                                text: qsTr("层范围序列（从第 2 层起，自动排序）")
                                color: Theme.textSecondary
                                font.pixelSize: Theme.fontSizeXS
                                Layout.fillWidth: true
                                wrapMode: Text.Wrap
                            }

                            Repeater {
                                id: otherLayersSeqRepeater
                                model: otherLayersSeqChoiceCombo.currentIndex === 1
                                        ? (root.editorVm ? root.editorVm.plateOtherLayersSeqCount(settingsDlg.plateIndex) : 0) : 0
                                delegate: Rectangle {
                                    required property int index
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: seqEntryCol.implicitHeight + 8
                                    radius: Theme.radiusMD
                                    color: Theme.bgElevated
                                    border.color: Theme.borderSubtle
                                    property int entryIndex: index

                                    ColumnLayout {
                                        id: seqEntryCol
                                        anchors.fill: parent
                                        anchors.margins: 4
                                        spacing: 4

                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: 4
                                            Text {
                                                text: qsTr("起始层")
                                                color: Theme.textSecondary
                                                font.pixelSize: Theme.fontSizeXS
                                            }
                                            CxTextField {
                                                id: beginField
                                                Layout.preferredWidth: 50
                                                text: root.editorVm ? root.editorVm.plateOtherLayersSeqBegin(settingsDlg.plateIndex, delegateModel.entryIndex) : 2
                                                font.pixelSize: Theme.fontSizeXS
                                                horizontalAlignment: TextInput.AlignHCenter
                                                onEditingFinished: {
                                                    var v = parseInt(text, 10)
                                                    if (isNaN(v) || v < 2) v = 2
                                                    if (root.editorVm)
                                                        root.editorVm.setPlateOtherLayersSeqRange(settingsDlg.plateIndex, delegateModel.entryIndex, v,
                                                            parseInt(endField.text, 10) || v)
                                                }
                                            }
                                            Text {
                                                text: "–"
                                                color: Theme.textDisabled
                                                font.pixelSize: Theme.fontSizeXS
                                            }
                                            Text {
                                                text: qsTr("结束层")
                                                color: Theme.textSecondary
                                                font.pixelSize: Theme.fontSizeXS
                                            }
                                            CxTextField {
                                                id: endField
                                                Layout.preferredWidth: 50
                                                text: root.editorVm ? root.editorVm.plateOtherLayersSeqEnd(settingsDlg.plateIndex, delegateModel.entryIndex) : 100
                                                font.pixelSize: Theme.fontSizeXS
                                                horizontalAlignment: TextInput.AlignHCenter
                                                onEditingFinished: {
                                                    var v = parseInt(text, 10)
                                                    var bv = parseInt(beginField.text, 10) || 2
                                                    if (isNaN(v) || v < bv) v = bv
                                                    if (root.editorVm)
                                                        root.editorVm.setPlateOtherLayersSeqRange(settingsDlg.plateIndex, delegateModel.entryIndex, bv, v)
                                                }
                                            }

                                            Item { Layout.fillWidth: true }

                                            // 删除按钮 (X2: hand-drawn chip →
                                            // system CxIconButton, ChromeDanger
                                            // hover family)
                                            CxIconButton {
                                                buttonSize: 20
                                                iconSize: 10
                                                cxStyle: CxIconButton.Style.ChromeDanger
                                                iconSource: "qrc:/qml/assets/icons/x.svg"
                                                toolTipText: qsTr("删除此范围")
                                                onClicked: {
                                                    if (root.editorVm) root.editorVm.removePlateOtherLayersSeqEntry(settingsDlg.plateIndex, delegateModel.entryIndex)
                                                }
                                            }
                                        }

                                        // DragCanvas-style 拖拽排序挤出机顺序
                                        Rectangle {
                                            Layout.fillWidth: true
                                            Layout.preferredHeight: otherLayerCanvas.height + 6
                                            radius: Theme.radiusSM
                                            color: Theme.bgSurface
                                            property int entryIdx: delegateModel.entryIndex

                                            // 从 ViewModel 加载此 entry 的挤出机顺序
                                            property var seqOrder: {
                                                if (!root.editorVm) return []
                                                var order = root.editorVm.plateOtherLayersSeqOrder(settingsDlg.plateIndex, entryIdx)
                                                if (!order || order.length === 0) {
                                                    order = []
                                                    for (var i = 1; i <= settingsDlg.extruderCount; i++) order.push(i)
                                                }
                                                return order
                                            }

                                            onSeqOrderChanged: {
                                                if (root.editorVm && seqOrder.length > 0)
                                                    root.editorVm.setPlateOtherLayersSeqOrder(settingsDlg.plateIndex, entryIdx, seqOrder)
                                            }

                                            function swapItems(fromIdx, toIdx) {
                                                var arr = seqOrder.slice()
                                                var tmp = arr[fromIdx]
                                                arr[fromIdx] = arr[toIdx]
                                                arr[toIdx] = tmp
                                                seqOrder = arr
                                            }

                                            Flow {
                                                id: otherLayerCanvas
                                                anchors.left: parent.left
                                                anchors.right: parent.right
                                                anchors.top: parent.top
                                                anchors.margins: Theme.spacingXS
                                                spacing: 4

                                                Repeater {
                                                    model: otherLayerCanvas.parent.seqOrder

                                                    delegate: Item {
                                                        required property var modelData
                                                        required property int index
                                                        width: pillOLRow.implicitWidth + 10
                                                        height: 24
                                                        property int seqIndex: index

                                                        Drag.active: pillOLDragMA.drag.active
                                                        Drag.hotSpot.x: width / 2
                                                        Drag.hotSpot.y: height / 2
                                                        Drag.keys: ["other-layer-seq-" + otherLayerCanvas.parent.entryIdx]

                                                        RowLayout {
                                                            id: pillOLRow
                                                            anchors.centerIn: parent
                                                            spacing: Theme.spacingXS

                                                            Rectangle {
                                                                width: 16; height: 16; radius: Theme.radiusLG
                                                                color: settingsDlg.extruderColors[(modelData - 1) % 4]
                                                                border.width: 1
                                                                border.color: parent.parent.pillOLDrop.containsDrag ? "white" : "transparent"
                                                            }
                                                            Text {
                                                                text: qsTr("%1").arg(modelData)
                                                                color: Theme.textOnAccent
                                                                font.pixelSize: Theme.fontSizeXS
                                                                font.bold: true
                                                                Layout.alignment: Qt.AlignVCenter
                                                            }
                                                            Text {
                                                                text: "›"
                                                                color: Theme.textDisabled
                                                                font.pixelSize: Theme.fontSizeMD
                                                                visible: seqIndex < (otherLayerCanvas.parent.seqOrder.length - 1)
                                                            }
                                                        }

                                                        Rectangle {
                                                            anchors.fill: parent
                                                            radius: Theme.radiusMD
                                                            color: "transparent"
                                                            border.width: 1
                                                            border.color: pillOLDrop.containsDrag ? Theme.accent : (pillOLDragMA.containsMouse ? Theme.borderActive : "transparent")
                                                            opacity: pillOLDragMA.drag.active ? 0.3 : (pillOLDrop.containsDrag ? 0.15 : 0)
                                                        }

                                                        DropArea {
                                                            id: pillOLDrop
                                                            anchors.fill: parent
                                                            keys: ["other-layer-seq-" + otherLayerCanvas.parent.entryIdx]
                                                            onDropped: function(drop) {
                                                                if (drop.source !== pillOLRow.parent && drop.source.seqIndex !== undefined) {
                                                                    otherLayerCanvas.parent.swapItems(drop.source.seqIndex, seqIndex)
                                                                }
                                                                drop.accepted = true
                                                            }
                                                        }

                                                        MouseArea {
                                                            id: pillOLDragMA
                                                            anchors.fill: parent
                                                            cursorShape: Qt.OpenHandCursor
                                                            drag.target: parent
                                                            drag.axis: Drag.XAndYAxis
                                                            hoverEnabled: true
                                                            onReleased: function() {
                                                                parent.x = 0
                                                                parent.y = 0
                                                                parent.Drag.drop()
                                                            }
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            // 添加层范围条目按钮 (X2: hand-drawn → CxButton)
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 6
                                Item { Layout.fillWidth: true }
                                CxButton {
                                    text: qsTr("+ 添加层范围")
                                    compact: true
                                    cxStyle: CxButton.Style.Secondary
                                    onClicked: {
                                        var count = root.editorVm ? root.editorVm.plateOtherLayersSeqCount(settingsDlg.plateIndex) : 0
                                        var beginL = 2
                                        var endL = 100
                                        // 推断下一个范围的起始层
                                        if (count > 0) {
                                            beginL = (root.editorVm.plateOtherLayersSeqEnd(settingsDlg.plateIndex, count - 1) || 99) + 1
                                            endL = beginL + 100
                                        }
                                        if (root.editorVm) root.editorVm.addPlateOtherLayersSeqEntry(settingsDlg.plateIndex, beginL, endL)
                                    }
                                }
                            }
                        }
                    }
                }

                // 确认按钮 (X2: hand-drawn → CxButton)
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Item { Layout.fillWidth: true }
                    CxButton {
                        text: qsTr("确定")
                        compact: true
                        cxStyle: CxButton.Style.Primary
                        onClicked: {
                            if (root.editorVm) {
                                if (psNameField.text.length > 0)
                                    root.editorVm.renamePlate(settingsDlg.plateIndex, psNameField.text)
                            }
                            settingsDlg.close()
                        }
                    }
                }
                }
            }

            onOpened: {
                if (root.editorVm) {
                    bedTypeCombo.currentIndex = root.editorVm.plateBedType(settingsDlg.plateIndex)
                    printSeqCombo.currentIndex = root.editorVm.platePrintSequence(settingsDlg.plateIndex)
                    spiralCombo.currentIndex = root.editorVm.plateSpiralMode(settingsDlg.plateIndex)
                    firstLayerSeqChoiceCombo.currentIndex = root.editorVm.plateFirstLayerSeqChoice(settingsDlg.plateIndex)
                    otherLayersSeqChoiceCombo.currentIndex = root.editorVm.plateOtherLayersSeqChoice(settingsDlg.plateIndex)
                }
                psNameField.forceActiveFocus()
            }
            onClosed: destroy()
        }
    }

    Component {
        id: objectGridDialogComp
        CxDialog {
            id: objectGridDlg
            dialogTitle: qsTr("阵列复制")
            width: 320
            height: 270
            contentItem: ColumnLayout {
                width: objectGridDlg.width - 32
                spacing: Theme.spacingMD
                RowLayout {
                    Layout.fillWidth: true
                    Text { text: qsTr("行数"); color: Theme.textSecondary; Layout.fillWidth: true }
                    CxSpinBox { id: arrRows; from: 1; to: 50; value: 2 }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Text { text: qsTr("列数"); color: Theme.textSecondary; Layout.fillWidth: true }
                    CxSpinBox { id: arrCols; from: 1; to: 50; value: 2 }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Text { text: qsTr("X 间距 (mm)"); color: Theme.textSecondary; Layout.fillWidth: true }
                    CxSpinBox { id: arrSpaceX; from: 0; to: 200; value: 10 }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Text { text: qsTr("Y 间距 (mm)"); color: Theme.textSecondary; Layout.fillWidth: true }
                    CxSpinBox { id: arrSpaceY; from: 0; to: 200; value: 10 }
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingMD
                    Item { Layout.fillWidth: true }
                    CxButton { text: qsTr("取消"); cxStyle: CxButton.Style.Secondary; onClicked: objectGridDlg.reject() }
                    CxButton {
                        text: qsTr("确定")
                        cxStyle: CxButton.Style.Primary
                        onClicked: {
                            if (root.editorVm)
                                root.editorVm.arrangeObjectGrid(arrRows.value, arrCols.value, arrSpaceX.value, arrSpaceY.value)
                            objectGridDlg.accept()
                        }
                    }
                }
            }
            onClosed: destroy()
        }
    }
}
