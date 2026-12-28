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

    // The Flow keeps each hit rectangle fixed. Only the inner chip follows
    // the cursor, so hit testing at release works across wrapped rows too.
    component SequenceStrip: Flow {
        id: strip
        required property var order
        required property var colors
        signal reordered(var values)
        spacing: 6
        Layout.fillWidth: true
        Layout.preferredHeight: implicitHeight

        function dropAt(source, point) {
            for (let i = 0; i < pills.count; ++i) {
                const target = pills.itemAt(i)
                if (!target || i === source || point.x < target.x || point.x >= target.x + target.width
                        || point.y < target.y || point.y >= target.y + target.height)
                    continue
                const next = strip.order.slice()
                next[source] = strip.order[i]
                next[i] = strip.order[source]
                strip.reordered(next)
                return
            }
        }

        Repeater {
            id: pills
            model: strip.order
            delegate: Item {
                id: cell
                required property int index
                required property int modelData
                objectName: strip.objectName + "Slot" + cell.index
                width: row.implicitWidth + 12
                height: 28
                z: dragArea.pressed ? 1 : 0
                Rectangle {
                    anchors.fill: parent
                    radius: Theme.radiusMD
                    color: Theme.bgElevated
                    border.color: dragArea.pressed ? Theme.accent : Theme.borderSubtle
                    transform: Translate {
                        x: dragArea.pressed ? dragArea.mouseX - dragArea.origin.x : 0
                        y: dragArea.pressed ? dragArea.mouseY - dragArea.origin.y : 0
                    }
                    RowLayout {
                        id: row
                        anchors.centerIn: parent
                        spacing: Theme.spacingXS
                        Rectangle {
                            Layout.preferredWidth: 18
                            Layout.preferredHeight: 18
                            radius: Theme.radiusLG
                            color: strip.colors[cell.modelData - 1] || Theme.accent
                            border.width: 1
                            border.color: Theme.borderSubtle
                        }
                        Text {
                            text: String(cell.modelData)
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeXS
                            font.bold: true
                        }
                        Text {
                            text: "›"
                            color: Theme.textDisabled
                            visible: cell.index < pills.count - 1
                        }
                    }
                }
                MouseArea {
                    id: dragArea
                    anchors.fill: parent
                    preventStealing: true
                    cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                    property point origin
                    onPressed: mouse => origin = Qt.point(mouse.x, mouse.y)
                    onReleased: mouse => strip.dropAt(cell.index, mapToItem(strip, mouse.x, mouse.y))
                }
            }
        }
    }

    function openRename(parentItem, plateIndex, currentName) {
        const dialog = plateRenameDialog.createObject(parentItem, {
            plateIndex: plateIndex,
            currentName: currentName
        })
        if (dialog)
            (dialog as CxDialog)?.open()
    }

    function openSettings(parentItem, plateIndex) {
        if (!root.editorVm || plateIndex < 0)
            return
        const dialog = plateSettingsDialogComp.createObject(parentItem, {
            plateIndex: plateIndex,
            plateName: root.editorVm.plateName(plateIndex)
        })
        if (dialog)
            (dialog as CxDialog)?.open()
    }

    function openObjectGridDialog(parentItem) {
        if (!root.editorVm || !root.editorVm.hasSelection)
            return
        const dialog = objectGridDialogComp.createObject(parentItem)
        if (dialog)
            (dialog as CxDialog)?.open()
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
            property var firstOrder: []
            property var ranges: []
            function refreshOrders() {
                if (!root.editorVm)
                    return
                firstOrder = root.editorVm.plateFirstLayerSeqOrder(plateIndex)
                const rows = []
                const count = root.editorVm.plateOtherLayersSeqCount(plateIndex)
                for (let i = 0; i < count; ++i) {
                    rows.push({ begin: root.editorVm.plateOtherLayersSeqBegin(plateIndex, i),
                                end: root.editorVm.plateOtherLayersSeqEnd(plateIndex, i),
                                order: root.editorVm.plateOtherLayersSeqOrder(plateIndex, i) })
                }
                ranges = rows
            }
            dialogTitle: settingsDlg.plateName.length > 0
                ? qsTr("平板设置") + " — " + settingsDlg.plateName : qsTr("平板设置")
            width: 420
            height: Math.min(
                settingsCol.implicitHeight + Theme.dialogHeaderHeight
                + settingsDlg.topPadding + settingsDlg.bottomPadding + settingsDlg.spacing + 4,
                Overlay.overlay ? Overlay.overlay.height - 48 : 760)

            // 挤出机颜色数组（对齐上游 DragCanvas extruder colors）
            readonly property var extruderColors: root.editorVm?.mmuExtruderColors ?? Theme.extruderPalette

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
                                    if (root.editorVm && root.editorVm.setPlateFirstLayerSeqChoice(settingsDlg.plateIndex, index))
                                        settingsDlg.refreshOrders()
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

                        SequenceStrip {
                            objectName: "plateFirstOrder"
                            visible: firstLayerSeqChoiceCombo.currentIndex === 1
                            order: settingsDlg.firstOrder
                            colors: settingsDlg.extruderColors
                            onReordered: values => {
                                if (root.editorVm?.setPlateFirstLayerSeqOrder(settingsDlg.plateIndex, values))
                                    settingsDlg.firstOrder = values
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
                                    if (root.editorVm && root.editorVm.setPlateOtherLayersSeqChoice(settingsDlg.plateIndex, index))
                                        settingsDlg.refreshOrders()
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
                                model: otherLayersSeqChoiceCombo.currentIndex === 1 ? settingsDlg.ranges : []
                                delegate: Rectangle {
                                    id: rangeEntry
                                    required property var modelData
                                    required property int index
                                    function commitRange() {
                                        const start = Math.max(2, parseInt(beginField.text, 10) || 2)
                                        const end = Math.max(start, parseInt(endField.text, 10) || start)
                                        beginField.text = String(start)
                                        endField.text = String(end)
                                        if ((start !== modelData.begin || end !== modelData.end)
                                                && root.editorVm?.setPlateOtherLayersSeqRange(settingsDlg.plateIndex, index, start, end))
                                            settingsDlg.refreshOrders()
                                    }
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: seqEntryCol.implicitHeight + 8
                                    radius: Theme.radiusMD
                                    color: Theme.bgElevated
                                    border.color: Theme.borderSubtle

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
                                                objectName: "plateRangeBegin" + rangeEntry.index
                                                text: String(rangeEntry.modelData.begin)
                                                font.pixelSize: Theme.fontSizeXS
                                                horizontalAlignment: TextInput.AlignHCenter
                                                onEditingFinished: rangeEntry.commitRange()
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
                                                objectName: "plateRangeEnd" + rangeEntry.index
                                                text: String(rangeEntry.modelData.end)
                                                font.pixelSize: Theme.fontSizeXS
                                                horizontalAlignment: TextInput.AlignHCenter
                                                onEditingFinished: rangeEntry.commitRange()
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
                                                    if (root.editorVm?.removePlateOtherLayersSeqEntry(settingsDlg.plateIndex, rangeEntry.index))
                                                        settingsDlg.refreshOrders()
                                                }
                                            }
                                        }

                                        SequenceStrip {
                                            objectName: "plateRangeOrder" + rangeEntry.index
                                            order: rangeEntry.modelData.order
                                            colors: settingsDlg.extruderColors
                                            onReordered: values => {
                                                if (root.editorVm?.setPlateOtherLayersSeqOrder(settingsDlg.plateIndex, rangeEntry.index, values))
                                                    settingsDlg.refreshOrders()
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
                                        const count = settingsDlg.ranges.length
                                        let beginL = 2
                                        let endL = 100
                                        // 推断下一个范围的起始层
                                        if (count > 0) {
                                            beginL = (root.editorVm.plateOtherLayersSeqEnd(settingsDlg.plateIndex, count - 1) || 99) + 1
                                            endL = beginL + 100
                                        }
                                        if (root.editorVm?.addPlateOtherLayersSeqEntry(settingsDlg.plateIndex, beginL, endL))
                                            settingsDlg.refreshOrders()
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
                settingsDlg.refreshOrders()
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
