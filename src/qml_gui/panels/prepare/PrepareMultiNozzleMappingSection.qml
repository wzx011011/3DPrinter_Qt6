// PrepareMultiNozzleMappingSection.qml — the Plate Settings dialog's
// multi-nozzle / mixed-nozzle filament mapping section (multi-nozzle batch B).
// Pure presentation: the IDEX/IQEX parallel-mode selector, capability chips,
// the FilamentMapMode selector, the per-slot mapping table, Auto Assign and
// the validation banner all read EditorViewModel (upstream PartPlate
// filament_maps / filament_nozzle_map / filament_volume_map +
// render_imex_zones + FilamentGroupPopup mode semantics). Extracted from
// PreparePlateDialogs.qml (PHASE-E-QML: per-file <= 800 lines).
import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// 按对话框目标盘读取，当前选中盘只负责视口。
Rectangle {
    id: root

    required property var editorVm
    property var configVm: null
    // 宿主平板索引（对话框的 settingsDlg.plateIndex）。
    property int plateIndex: -1
    // 宿主 ColumnLayout 的行高（镜像同节 Rectangle 的 preferredHeight 语义）。
    readonly property int contentHeight: multiNozzleCol.implicitHeight + 16

    objectName: "multiNozzleSection"
    radius: Theme.radiusLG
    color: Theme.bgSurface
    border.color: Theme.borderSubtle
    border.width: 1
    visible: root.editorVm ? root.editorVm.multiNozzleProfileActive : false

    // Read a single presentation snapshot after each edit, including undo.
    // Qt.callLater coalesces notifications from the same project mutation.
    function refresh() {
        const vm = root.editorVm
        const plate = root.plateIndex
        if (!root.visible || !vm || plate < 0) return
        multiNozzleCol.mapping = {
            capabilities: vm.multiNozzleExtruderCapabilities(),
            mapMode: vm.resolvedPlateFilamentMapMode(plate),
            imexMode: vm.effectivePlateImexMode(plate),
            extruderMaps: vm.resolvedPlateExtruders(plate),
            nozzleMaps: vm.plateFilamentNozzleMap(plate),
            volumeMaps: vm.plateFilamentVolumeMap(plate),
            badges: vm.plateFilamentNozzleBadges(plate),
            validationWarnings: vm.validatePlateFilamentAssignment(plate),
            nozzleSelector: vm.plateNozzleSelectorModel()
        }
    }
    Component.onCompleted: refresh()
    onVisibleChanged: if (visible) Qt.callLater(root.refresh)
    onPlateIndexChanged: Qt.callLater(root.refresh)
    Connections {
        target: root.editorVm
        function onPlateChanged() { Qt.callLater(root.refresh) }
        function onImexZonesChanged() { Qt.callLater(root.refresh) }
        function onBedShapeChanged() { Qt.callLater(root.refresh) }
    }

    ColumnLayout {
        id: multiNozzleCol
        anchors.fill: parent
        anchors.margins: 8
        spacing: 8
        property var mapping: ({
            capabilities: [], mapMode: 0, imexMode: "", extruderMaps: [],
            nozzleMaps: [], volumeMaps: [], badges: [], validationWarnings: [],
            nozzleSelector: { mode: "none", options: [] }
        })

        // ── IDEX/IQEX 并行打印模式（多喷头批次 B；对齐上游
        //    PartPlate::set_imex_mode 模式切换）──只在打印机开启 IDEX/IQEX
        //    （is_imex + 模式名清单或并联打印头能力）时出现；选项 = "primary"
        //    + imex_mode_names 清单。写入走 setPlateImexMode（盘级存储 + 切片失效）。
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            visible: root.editorVm ? root.editorVm.imexParallelAvailable : false
            Text {
                text: qsTr("并行打印模式")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeMD
                Layout.preferredWidth: 100
            }
            CxComboBox {
                id: imexModeCombo
                objectName: "plateImexModeCombo"
                Layout.fillWidth: true
                textRole: "display"
                model: {
                    const vm = root.editorVm
                    if (!vm) return []
                    const entries = []
                    const modes = vm.imexParallelModes
                    for (let i = 0; i < modes.length; i++) {
                        const raw = modes[i]
                        // "primary" 是保留的单喷头模式名（kImexPrimaryMode）。
                        entries.push({ value: raw,
                                       display: raw === "primary" ? qsTr("主模式（单喷头）") : raw })
                    }
                    return entries
                }
                currentIndex: {
                    const vm = root.editorVm
                    if (!vm) return 0
                    const current = multiNozzleCol.mapping.imexMode
                    for (let i = 0; i < imexModeCombo.model.length; i++)
                        if (imexModeCombo.model[i].value === current) return i
                    return 0
                }
                onActivated: function(index) {
                    if (!root.editorVm || index < 0 || index >= imexModeCombo.model.length)
                        return
                    root.editorVm.setPlateImexMode(root.plateIndex,
                                                   imexModeCombo.model[index].value)
                }
            }
        }

        Text {
            text: qsTr("多喷头耗材映射")
            color: Theme.textPrimary
            font.pixelSize: Theme.fontSizeMD
            font.bold: true
        }

        // 挤出机/喷头能力摘要行（E<id> · 直径 · 流量类型 [+ 可打印高度]）
        Flow {
            Layout.fillWidth: true
            spacing: 6
            Repeater {
                model: multiNozzleCol.mapping.capabilities
                delegate: Rectangle {
                    id: capability
                    required property var modelData
                    width: capRow.implicitWidth + 14
                    height: 24
                    radius: Theme.radiusMD
                    color: Theme.bgElevated
                    border.color: Theme.borderSubtle
                    border.width: 1
                    RowLayout {
                        id: capRow
                        anchors.centerIn: parent
                        spacing: 4
                        Text {
                            text: {
                                const c = capability.modelData
                                let text = "E" + c.extruderId + " · " +
                                    Number(c.diameter).toFixed(1) + "mm" +
                                    " · " + c.volumeTypeLabel
                                if (c.printableHeight > 0)
                                    text += " · H" + Number(c.printableHeight).toFixed(0)
                                return text
                            }
                            color: Theme.textSecondary
                            font.pixelSize: Theme.fontSizeXS
                        }
                    }
                }
            }
        }

        // 映射模式（对齐上游 FilamentMapMode：0=自动冲洗/最省冲洗
        // 1=自动匹配 2=手动（挤出机）3=手动（喷头）；4=继承全局不外露）
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            Text {
                text: qsTr("映射模式")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
                Layout.preferredWidth: 60
            }
            CxComboBox {
                id: mapModeCombo
                objectName: "plateMapModeCombo"
                Layout.fillWidth: true
                model: [qsTr("自动（最少冲洗）"), qsTr("自动（匹配耗材）"),
                        qsTr("手动（挤出机）"), qsTr("手动（喷头）")]
                currentIndex: multiNozzleCol.mapping.mapMode >= 0 && multiNozzleCol.mapping.mapMode <= 3
                              ? multiNozzleCol.mapping.mapMode : 0
                onActivated: function(index) {
                    if (root.editorVm) {
                        root.editorVm.setPlateFilamentMapMode(root.plateIndex, index)
                    }
                }
            }
        }

        // 逐耗材槽映射表（Manual 模式可编辑；Auto 模式只读预览）
        Repeater {
            model: multiNozzleCol.mapping.badges.length
            delegate: RowLayout {
                id: slotRow
                required property int index
                Layout.fillWidth: true
                spacing: 6
                readonly property bool manualMode:
                    multiNozzleCol.mapping.mapMode === 2 || multiNozzleCol.mapping.mapMode === 3

                Rectangle {
                    Layout.preferredWidth: 18
                    Layout.preferredHeight: 18
                    radius: Theme.radiusSM
                    color: {
                        const colours = root.editorVm ? root.editorVm.mmuExtruderColors : []
                        return slotRow.index < colours.length && colours[slotRow.index]
                               ? colours[slotRow.index] : Theme.accent
                    }
                    border.width: 1
                    border.color: Theme.borderSubtle
                    // 槽位预设名（configVm 是耗材预设的唯一名称源）
                    ToolTip.visible: slotNameHover.containsMouse
                    ToolTip.text: root.configVm
                                  ? root.configVm.filamentPresetForSlot(slotRow.index) : ""
                    MouseArea { id: slotNameHover; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }
                }
                Text {
                    text: qsTr("耗材槽 %1").arg(slotRow.index + 1)
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeXS
                    Layout.preferredWidth: 62
                    elide: Text.ElideRight
                }
                // 挤出机选择器（E1..EN；手动挤出机模式启用）
                CxComboBox {
                    id: extruderSelector
                    objectName: "plateExtruderSelector" + slotRow.index
                    Layout.preferredWidth: 72
                    font.pixelSize: Theme.fontSizeXS
                    enabled: multiNozzleCol.mapping.mapMode === 2
                    model: {
                        const entries = []
                        for (let i = 0; i < multiNozzleCol.mapping.capabilities.length; i++)
                            entries.push("E" + multiNozzleCol.mapping.capabilities[i].extruderId)
                        return entries
                    }
                    currentIndex: {
                        const maps = multiNozzleCol.mapping.extruderMaps
                        if (slotRow.index < maps.length) {
                            const id = maps[slotRow.index]
                            for (let i = 0; i < multiNozzleCol.mapping.capabilities.length; i++)
                                if (multiNozzleCol.mapping.capabilities[i].extruderId === id) return i
                        }
                        return 0
                    }
                    onActivated: function(sel) {
                        if (!root.editorVm) return
                        const cap = multiNozzleCol.mapping.capabilities[sel]
                        if (!cap) return
                        root.editorVm.setPlateFilamentExtruderForSlot(
                            root.plateIndex, slotRow.index, cap.extruderId)
                    }
                }
                // 喷头组/流量类型选择器（C++ 描述符决定模式与选项：
                // volume = Hybrid/异流量类型 → SF/HF(/EHF)；group =
                // 喷头簇 → 喷头组索引；none → 隐藏）
                CxComboBox {
                    Layout.preferredWidth: 78
                    font.pixelSize: Theme.fontSizeXS
                    readonly property var descriptor: multiNozzleCol.mapping.nozzleSelector
                    visible: descriptor.mode !== "none"
                             && descriptor.options.length > 0
                    enabled: slotRow.manualMode
                    model: {
                        const labels = []
                        const options = descriptor.options
                        for (let i = 0; i < options.length; i++)
                            labels.push(options[i].label)
                        return labels
                    }
                    currentIndex: {
                        const options = descriptor.options
                        const maps = descriptor.mode === "volume"
                                     ? multiNozzleCol.mapping.volumeMaps
                                     : multiNozzleCol.mapping.nozzleMaps
                        if (slotRow.index < maps.length && maps[slotRow.index] !== undefined
                            && maps[slotRow.index] !== null) {
                            for (let i = 0; i < options.length; i++)
                                if (options[i].value === maps[slotRow.index]) return i
                            return 0
                        }
                        return 0
                    }
                    onActivated: function(sel) {
                        if (!root.editorVm || sel < 0) return
                        const option = multiNozzleCol.mapping.nozzleSelector.options[sel]
                        if (!option) return
                        if (multiNozzleCol.mapping.nozzleSelector.mode === "volume")
                            root.editorVm.setPlateFilamentVolumeForSlot(
                                root.plateIndex, slotRow.index, option.value)
                        else
                            root.editorVm.setPlateFilamentNozzleForSlot(
                                root.plateIndex, slotRow.index, option.value)
                    }
                }
                // 当前解析出的喷头徽标（E1 · 0.4 等）
                Text {
                    text: slotRow.index < multiNozzleCol.mapping.badges.length
                          ? multiNozzleCol.mapping.badges[slotRow.index] : ""
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSizeXS
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                }
            }
        }

        // 自动分配 + 校验告警
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            CxButton {
                objectName: "plateAutoAssignButton"
                text: qsTr("自动分配")
                compact: true
                cxStyle: CxButton.Style.Secondary
                onClicked: {
                    if (!root.editorVm) return
                    root.editorVm.autoAssignPlateFilaments(root.plateIndex)
                }
            }
            Item { Layout.fillWidth: true }
        }

        // 校验告警横幅（validatePlateFilamentAssignment 非空时显示）
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 4
            visible: multiNozzleCol.mapping.validationWarnings.length > 0
            Repeater {
                model: multiNozzleCol.mapping.validationWarnings
                delegate: Rectangle {
                    id: warningRow
                    required property string modelData
                    Layout.fillWidth: true
                    Layout.preferredHeight: warnRow.implicitHeight + 10
                    radius: Theme.radiusMD
                    color: Theme.tint(Theme.statusWarning, 0.14)
                    border.color: Theme.statusWarning
                    border.width: 1
                    RowLayout {
                        id: warnRow
                        anchors.fill: parent
                        anchors.margins: Theme.insetSM
                        spacing: 6
                        Text {
                            text: "!"
                            color: Theme.statusWarning
                            font.pixelSize: Theme.fontSizeSM
                            font.bold: true
                        }
                        Text {
                            text: warningRow.modelData
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeXS
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }
        }
    }
}
