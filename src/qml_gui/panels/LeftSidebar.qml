pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Dialogs
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

Rectangle {
    id: root
    required property var editorVm
    required property var configVm
    // X6 补全: viewport reference for the object-list volume double-click fit
    // (forwarded from PreparePage.viewport3dRef via DockableSidebar.viewportRef).
    property var viewportRef: null
    // G-07 (v5.17): filament compatibility now comes from the NOTIFY-ful
    // configVm.filamentSlotCompatibility list property (item i =
    // isFilamentCompatible(filamentPresetForSlot(i))), so the row
    // decorations below re-evaluate through normal binding dependencies
    // instead of a manual stateChanged tick. slotIncompatible() at the root
    // maps the list, falling back to list[0] for out-of-range rows — the
    // same currentFilamentPreset_ fallback filamentPresetForSlot applies,
    // so the retired per-slot compatibility Q_INVOKABLE's semantics are
    // preserved exactly.
    property string processCategory: ""
    signal exportRequested()
    // X6: the object-list panel resolves the shared context-menu family; the
    // sidebar bubbles it up so PreparePage can popup the same
    // PrepareContextMenus instance the canvas uses.
    signal objectListMenuRequested(int family, real menuX, real menuY)
    // Upstream TabPrintPlate "Customize" layer sequence opens the plate
    // settings dialog (EVT_OPEN_PLATESETTINGSDIALOG, Tab.cpp:3763-3803).
    signal plateSettingsRequested(int plateIndex)

    /// X6: entry point for the shared menus' Rename item (upstream
    /// append_menu_item_rename -> obj_list()->rename_item()); forwarded to
    /// the object-list panel's inline editor.
    function beginObjectListRename() {
        objectListPanel.beginRenameSelection()
    }

    // Sidebar filament slot rows (upstream add_filament/delete_filament,
    // Plater.cpp:5380,5393): seeded once from the editor extruder count,
    // then driven by the filament title-bar buttons. Every change mirrors
    // into configVm.setExtruderCount (upstream
    // update_multi_material_filament_presets slot-vector resize) so the
    // per-slot preset vector keeps matching the visible rows.
    property int filamentRowCount: 1
    // F1 (R1C-10): the row count follows the project's filament slot count
    // (configVm.filamentSlotCount, filaments_count semantics) — the old
    // one-shot seed from the printer preset's nozzle count showed a single
    // row for multi-filament projects and never followed loads. The +/- buttons
    // still mirror into configVm.setExtruderCount, so the re-seed converges.
    // v2.5.3 B4 (混色): virtual mixed slots render in their own section below
    // (upstream update_mixed_filament_list builds them outside
    // combos_filament), so the combo rows follow the PHYSICAL count only.
    Component.onCompleted: root.reseedFilamentRows()
    function reseedFilamentRows() {
        if (!root.configVm)
            return
        // v2.5.3 B4: physicalFilamentSlotCount is a NOTIFY-ful Q_PROPERTY
        // (mixed slots render in their own section, so the combo rows follow
        // the physical count); the call inside the stateChanged handler
        // re-seeds without a stale binding.
        const n = Math.max(1, root.configVm.physicalFilamentSlotCount)
        if (n !== filamentRowCount)
            filamentRowCount = n
    }

    // v2.5.3 B4: delete/merge guard for mixed-filament dependencies (upstream
    // Sidebar::change_filament wxMessageBox, Plater.cpp:5897-5930, plus the
    // on_filaments_delete mixed remap warning). Every removal path (row
    // delete button, title bar delete, the action menu's merge/delete) routes
    // through here: a conflict surfaces the upstream warning first and runs
    // the removal only on confirmation.
    function confirmFilamentSlotRemoval(from, to) {
        if (!root.editorVm || from < 0)
            return
        let conflict = null
        if (root.configVm && root.configVm.mixedSlotConflictForRemoval) {
            const impact = root.configVm.mixedSlotConflictForRemoval(from, to)
            if (impact && impact.hasConflict)
                conflict = impact
        }
        const runRemoval = function() {
            if (to >= 0 && to !== from)
                root.editorVm.mergeFilamentSlots(from, to)
            else
                root.editorVm.deleteFilamentSlot(from)
        }
        if (!conflict) {
            runRemoval()
            return
        }
        mixedRemovalConfirm.message = root.buildRemovalWarningText(from, to, conflict)
        mixedRemovalConfirm.openWithAction(runRemoval)
    }

    function buildRemovalWarningText(from, to, conflict) {
        if (to >= 0 && to !== from && conflict.mergeTargetUsesSource)
            // Upstream change_filament text (Plater.cpp:5909-5912).
            return qsTr("目标混色耗材丝使用了该物理耗材丝作为组分。合并将移除该物理耗材丝并可能使混色失效。继续？")
        const refs = conflict.referencingSlots || []
        const numbers = refs.map(r => String(r.number)).join(", ")
        return qsTr("耗材丝 %1 正被以下混色耗材丝引用为组分: %2。\n删除后将使其组件失效，混色行将标记为异常。继续？")
            .arg(from + 1).arg(numbers)
    }
    Connections {
        // Guarded: the sidebar instantiates on pages without a ConfigViewModel.
        target: root.configVm ? root.configVm : null
        function onStateChanged() { root.reseedFilamentRows() }
    }

    readonly property int targetSidebarWidth: 392
    readonly property color panelSurface: Theme.bgElevated
    readonly property color sectionSurface: Theme.bgHover
    readonly property color controlSurface: Theme.borderDefault
    readonly property color fieldSurface: Theme.chromePressed
    readonly property color dividerColor: Theme.bgPressed
    readonly property color mutedText: Theme.textSecondary

    property string paramsCurrentTab: "Quality"
    property string paramsSearchText: ""
    // 搜索框展开态；参数显示级别取自 ConfigViewModel.viewMode（上游 app 级
    // user_mode：简单/高级/专家，开发者模式为 develop），过滤代理剔除
    // ConfigOptionDef::mode 高于该级别的行。
    property bool paramsSearchOpen: false
    readonly property int paramsViewMode: root.configVm ? root.configVm.viewMode : 0
    readonly property var paramsOptionModel: {
        if (!root.configVm) return null
        return root.configVm.printOptions
    }
    readonly property string paramsTier: "print"
    // Upstream six process pages incl. Speed
    // (Tab.cpp:2637,2772,2842,2914,2981,3036). Shared by the tab strip and
    // the one-persistent-page-per-tab host below.
    readonly property var paramsTabs: [
        { key: "Quality", label: qsTr("质量") },
        { key: "Strength", label: qsTr("强度") },
        { key: "Speed", label: qsTr("速度") },
        { key: "Support", label: qsTr("支撑") },
        { key: "Multimaterial", label: qsTr("多材料") },
        { key: "Others", label: qsTr("其他") }
    ]

    // ── Orca objects mode (ParamsPanel::set_active_tab + show_object_list):
    // the Global/Objects toggle swaps the whole params stack. 对象 = object
    // tree above a model-config page set; 全局 = the standard process pages
    // with no tree.
    readonly property bool objectsMode: !!root.configVm && root.configVm.settingsScope !== "global"
    // Plate page when the scope IS plate, object pages when the scope is
    // object/volume — TabPrintPlate vs TabPrintObject. Scope-driven (not
    // selection-driven): the tree selection re-targets the scope, and the
    // page set follows it.
    readonly property bool objectScopeActive: root.objectsMode
        && !!root.configVm && root.configVm.settingsScope !== "plate"
    readonly property var paramsPages: {
        if (!root.objectsMode) return root.paramsTabs
        if (root.objectScopeActive)
            return [{ key: "Frequent", label: qsTr("常用") }].concat(root.paramsTabs)
        return [{ key: "Plate", label: qsTr("盘参数设置") }]
    }
    // The tab strip mirrors the page set — plate mode shows its single
    // 盘参数设置 tab as selected: the strip (and everything below it)
    // never moves when the tree selection flips plate ↔ object.
    readonly property var visibleParamsTabs: root.paramsPages
    onObjectsModeChanged: {
        paramsCurrentTab = root.objectsMode
            ? (root.objectScopeActive ? "Frequent" : "Plate") : "Quality"
    }
    // The current tab must always name a page of the ACTIVE page set: a
    // scope flip between plate and object swaps the set, so re-seat the tab
    // (otherwise the host shows no page at all — every delegate is shifted
    // out of the window).
    onObjectScopeActiveChanged: {
        paramsCurrentTab = root.objectScopeActive ? "Frequent"
                                                  : "Plate"
    }

    // ── 对象列表高度（objectListSplitter 可拖拽调节）────────────────────
    // 旧实现把 objectListPanel 钉死在 120px（3–4 行树），多盘/多对象场景
    // 根本读不全。userObjectListHeight = -1 表示"未拖拽过"，跟随响应式
    // 默认值；拖拽写入像素值，双击分隔条复位为 -1。
    property real userObjectListHeight: -1
    // 响应式默认：窗口高度的 34%，夹在 [220, 340] —— 26px 行高下约 8–12
    // 行可见，比旧默认 120px 多约 2.5×。
    readonly property real defaultObjectListHeight: Math.round(
        Math.max(220, Math.min(340, root.height * 0.34)))
    // 拖拽上限：窗口高度的 55%（至少 240），保证下方参数区永远留有余量。
    readonly property real maxObjectListHeight: Math.round(
        Math.max(240, root.height * 0.55))
    // 最终生效高度：夹在 [140, max]，用户值优先于默认值。
    readonly property real effectiveObjectListHeight: Math.max(140, Math.min(
        maxObjectListHeight,
        userObjectListHeight > 0 ? userObjectListHeight : defaultObjectListHeight))

    color: panelSurface
    radius: 0
    border.width: 0

    // Sidebar layout contract (upstream Plater.cpp:2425-2429,3245,3257): the
    // sidebar itself does not scroll as one column. Printer/filament/process
    // sections stay fixed; the params area fills the remaining height and
    // scrolls on its own.

    // ── Prepare-sidebar reference restoration (Orca Plater.cpp Sidebar) ────
    // Nozzle-variant cell (panel_nozzle_dia + combo_nozzle_dia,
    // Plater.cpp:2652-2690): the variant list, its diameter labels and the
    // nozzle-type label come from ConfigViewModel (P4: no preset parsing in
    // QML); switching a variant goes through requestCurrentPrinterPreset.
    readonly property var printerVariantEntries: root.configVm ? root.configVm.printerVariantPresets : []
    readonly property string nozzleTypeLabelText: root.configVm ? root.configVm.nozzleTypeLabel : ""
    // Bed-type → thumbnail, indexed by the libslic3r BedType enum
    // (btDefault=0..btSuperTack=6) — the same image table as upstream
    // bed_type_thumbnails (Plater.cpp:320-327); btDefault follows the preset
    // default and renders the generic textured-PEI tile.
    readonly property var bedTypeThumbnails: [
        "qrc:/qml/assets/icons/orca_bed_pei.png",
        "qrc:/qml/assets/icons/orca_bed_cool.png",
        "qrc:/qml/assets/icons/orca_bed_engineering.png",
        "qrc:/qml/assets/icons/orca_bed_high_templ.png",
        "qrc:/qml/assets/icons/orca_bed_pei.png",
        "qrc:/qml/assets/icons/orca_bed_pei_cool.png",
        "qrc:/qml/assets/icons/orca_bed_cool_supertack.png"
    ]
    component PresetCombo: CxComboBox {
        id: combo
        required property var names
        required property string selectedPreset
        frameless: true
        font.pixelSize: Theme.fontSizeMD
        readonly property int presetIndex: {
            if (!root.configVm || !selectedPreset) return -1
            for (let i = 0; i < names.length; ++i)
                if (root.configVm.plainPresetName(names[i]) === selectedPreset) return i
            return -1
        }
        currentIndex: presetIndex
        // Replacing a translated model can reset the control to its first
        // section header even when the VM selection has the same index.
        function restoreSelection() {
            if (currentIndex !== presetIndex)
                currentIndex = Qt.binding(function() { return combo.presetIndex })
        }
        onModelChanged: Qt.callLater(restoreSelection)
    }

    // Preset-card cell chrome (Orca PanelColors, Plater.cpp:2537-2543):
    // neutral resting border stepping to the EmberSlice terracotta accent
    // (rebranded from the upstream #009688 teal) on hover/focus.
    component PresetCell: Rectangle {
        default property alias content: cellInner.data
        property alias hoverActive: cellHover.hovered
        radius: Theme.radiusMD
        color: cellHover.hovered ? Theme.presetFocusBg : Theme.bgElevated
        border.width: 1
        border.color: cellHover.hovered ? Theme.sidebarAccent
                                        : Theme.presetBorder
        Behavior on border.color { ColorAnimation { duration: Theme.motionFast; easing.type: Theme.easingStandard } }
        HoverHandler { id: cellHover }
        Item { id: cellInner; anchors.fill: parent }
    }

    // v2.5.3 B4: the virtual mixed-filament editor (upstream
    // MixedFilamentDialog.{hpp,cpp}, Plater.cpp:5169-5184
    // add_mixed_filament / edit_mixed_filament).
    MixedFilamentHost {
        id: mixedFilamentDialog
        configVm: root.configVm
        editorVm: root.editorVm
        onSlotCommitted: (slot) => {
            root.reseedFilamentRows()
            Qt.callLater(function() {
                const row = physicalRows.itemAt(slot)
                if (row) {
                    filamentList.contentY = Math.max(0, Math.min(row.y, filamentList.contentHeight - filamentList.height))
                    row.focusPreset()
                } else {
                    filamentList.contentY = Math.max(0, filamentList.contentHeight - filamentList.height)
                }
            })
        }
    }

    ColumnLayout {
        id: sidebarContent
        anchors.fill: parent
        // Orca SidebarProps::ContentMargin (Plater.hpp:128) — 12px side
        // inset for the section stack.
        anchors.leftMargin: 12
        anchors.rightMargin: 12
        anchors.topMargin: 6
        anchors.bottomMargin: 8
        spacing: 6

        // ── 打印机 title band (Plater.cpp:2460-2515) ─────────────────────
        PixelHeader {
            id: printerHeader
            Layout.fillWidth: true
            title: qsTr("打印机")
            iconSource: "qrc:/qml/assets/icons/orca_printer.svg"
            // ORCA titlebar keeps connect + settings on the band
            // (m_printer_connect / m_printer_setting, Plater.cpp:2475-2495);
            // the sync glyph shows only with a live printer and has no mock
            // data plane yet.
            extraActions: [
                { icon: "qrc:/qml/assets/icons/orca_monitor_signal_strong.svg", tooltip: qsTr("打印机连接") }
            ]
            onExtraActionTriggered: (index) => {
                if (index === 0)
                    Backend.showPrintHostDialog()
            }
            actionIcon: "qrc:/qml/assets/icons/orca_settings.svg"
            actionToolTip: qsTr("打印机设置")
            onActionTriggered: Backend.forwardSettingsRequest("printer")
            collapsible: true
            collapsedDetail: root.configVm ? root.configVm.currentPrinterPreset : ""
        }

        // Printer preset card row (Plater.cpp:2540-2830): [photo+combo cell]
        // [nozzle-variant cell] [bed-type cell], each a bordered PresetCell.
        RowLayout {
            id: printerCardRow
            Layout.fillWidth: true
            Layout.preferredHeight: 60
            spacing: 4
            visible: printerHeader.expanded

            // Main preset cell: thumbnail + borderless combo + hover edit.
            PresetCell {
                id: printerPresetRow
                // Keep the preset name across the full cell when the thumbnail
                // and edit action would leave less than 120px for the combo.
                readonly property bool compact: width < 120 + 40 + Theme.insetMD + 24 + 6
                                                + 3 * 4 + (printerDirty.visible ? 14 : 0)
                Layout.fillWidth: true
                Layout.fillHeight: true

                MouseArea {
                    anchors.fill: parent
                    anchors.rightMargin: 24
                    enabled: printerPresetCombo.enabled
                    cursorShape: Qt.PointingHandCursor
                    onClicked: printerPresetCombo.popup.open()
                }

                GridLayout {
                    anchors.fill: parent
                    columns: 5
                    columnSpacing: 4
                    rowSpacing: 0

                    Image {
                        Layout.row: printerPresetRow.compact ? 1 : 0
                        Layout.column: 0
                        Layout.preferredWidth: printerPresetRow.compact ? 22 : 40
                        Layout.preferredHeight: Layout.preferredWidth
                        Layout.alignment: Qt.AlignVCenter
                        Layout.leftMargin: Theme.insetMD
                        // Upstream seeds the cell with "printer_placeholder"
                        // (Plater.cpp:2587) and swaps in the printer model's
                        // rendered image when the bundle carries one; the
                        // flat preset store has no per-model renders yet, so
                        // the same placeholder stands in.
                        source: "qrc:/qml/assets/icons/orca_printer_placeholder.png"
                        fillMode: Image.PreserveAspectFit
                    }

                    PresetCombo {
                        id: printerPresetCombo
                        objectName: "sidebarPrinterPresets"
                        Layout.row: 0
                        Layout.column: printerPresetRow.compact ? 0 : 1
                        Layout.columnSpan: printerPresetRow.compact ? 5 : 1
                        hoverEnabled: true
                        ToolTip.visible: hovered && !popup.visible && selectedPreset.length > 0
                        ToolTip.text: selectedPreset
                        ToolTip.delay: 400
                        Layout.fillWidth: true
                        Layout.preferredHeight: 30
                        names: root.configVm ? root.configVm.decoratedPrinterPresetNames : []
                        selectedPreset: root.configVm ? root.configVm.currentPrinterPreset : ""
                        model: names.slice().concat([qsTr("选择或移除打印机（系统预设）"), qsTr("创建打印机")])
                        onActivated: (i) => {
                            if (!root.configVm) return
                            if (i >= 0 && i < names.length)
                                root.configVm.requestCurrentPrinterPreset(root.configVm.plainPresetName(names[i]))
                            else if (i === names.length)
                                sidebarWizard.invoke("openForTier", "printer", 0)
                            else if (i === names.length + 1)
                                root.createPreset(2)
                            restoreSelection()
                        }
                    }

                    Item {
                        visible: printerPresetRow.compact
                        Layout.row: 1
                        Layout.column: 1
                        Layout.fillWidth: true
                    }

                    // Dirty marker (PREPSB-03): the preset card surfaces
                    // isPresetDirty — 8px accent dot with the compatibility
                    // tooltip, matching the process row's marker. Reactive
                    // Q_PROPERTY, not the isPresetDirtyForTier() Q_INVOKABLE:
                    // an invokable call in a binding creates no QML
                    // dependency, so the dot never appeared after edits.
                    Rectangle {
                        id: printerDirty
                        Layout.row: printerPresetRow.compact ? 1 : 0
                        Layout.column: 2
                        visible: !!root.configVm && root.configVm.isPrinterPresetDirty
                        Layout.preferredWidth: 8
                        Layout.preferredHeight: 8
                        Layout.rightMargin: 2
                        radius: Theme.radiusSM
                        color: Theme.sidebarAccent
                        ToolTip.text: qsTr("预设已修改（未保存）")
                        ToolTip.visible: printerDirtyMA.containsMouse
                        MouseArea { id: printerDirtyMA; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }
                    }

                    // Hover-revealed edit button (Orca btn_edit_printer,
                    // Plater.cpp:2551-2585 shows it only while the cell is
                    // hovered; a disabled control never reports hovered, so
                    // the gate is opacity-only).
                    CxIconButton {
                        objectName: "sidebarPrinterEdit"
                        Layout.row: printerPresetRow.compact ? 1 : 0
                        Layout.column: 3
                        buttonSize: 24
                        iconSize: 14
                        cxStyle: CxIconButton.Style.Ghost
                        bareBorder: true
                        opacity: (printerPresetRow.compact || activeFocus || hovered || printerPresetRow.hoverActive) ? 1.0 : 0.0
                        Behavior on opacity { NumberAnimation { duration: Theme.motionFast } }
                        iconSource: "qrc:/qml/assets/icons/orca_edit.svg"
                        toolTipText: qsTr("点击编辑预设")
                        onClicked: root.editPreset(2, root.configVm ? root.configVm.currentPrinterPreset : "")
                    }

                    Item {
                        Layout.row: printerPresetRow.compact ? 1 : 0
                        Layout.column: 4
                        Layout.rightMargin: 6
                        Layout.fillHeight: true
                    }
                }
            }

            // Nozzle-variant cell (panel_nozzle_dia, Plater.cpp:2652-2690):
            // 变种 title, diameter combo, nozzle-type caption; 70x60.
            PresetCell {
                id: printerVariantCell
                Layout.preferredWidth: 70
                Layout.fillHeight: true

                ColumnLayout {
                    anchors.fill: parent
                    spacing: 0

                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.topMargin: 2
                        text: qsTr("喷嘴")
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSizeXS
                    }

                    CxComboBox {
                        id: variantCombo
                        Layout.fillWidth: true
                        Layout.leftMargin: 2
                        Layout.rightMargin: 2
                        Layout.preferredHeight: 22
                        Layout.minimumHeight: 22
                        Layout.maximumHeight: 22
                        frameless: true
                        font.pixelSize: Theme.fontSizeMD
                        font.bold: true
                        model: {
                            var out = []
                            var labels = root.configVm ? root.configVm.printerVariantLabels : []
                            for (let i = 0; i < labels.length; i++)
                                out.push(labels[i])
                            return out
                        }
                        currentIndex: {
                            if (!root.configVm) return -1
                            return root.printerVariantEntries.indexOf(root.configVm.currentPrinterPreset)
                        }
                        onActivated: (i) => {
                            if (root.configVm && i >= 0 && i < root.printerVariantEntries.length)
                                root.configVm.requestCurrentPrinterPreset(
                                    root.printerVariantEntries[i])
                        }
                    }

                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        Layout.bottomMargin: 2
                        Layout.maximumWidth: printerVariantCell.width - 6
                        text: root.nozzleTypeLabelText
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSizeXS
                        elide: Text.ElideRight
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    enabled: variantCombo.enabled && variantCombo.count > 1
                    cursorShape: Qt.PointingHandCursor
                    z: -1
                    onClicked: variantCombo.popup.open()
                }
            }

            // Bed-type cell (panel_printer_bed, Plater.cpp:2725-2800): an
            // arrow-only combo over the bed thumbnail; the label source stays
            // editorVm.bedTypeLabels and the write stays setPlateBedType
            // (Q11-④ single-source contract).
            PresetCell {
                id: printerBedTypeRow
                Layout.preferredWidth: 70
                Layout.fillHeight: true

                RowLayout {
                    anchors.fill: parent
                    spacing: 0

                    CxComboBox {
                        id: bedTypeCombo
                        Layout.preferredWidth: 20
                        Layout.preferredHeight: 26
                        Layout.alignment: Qt.AlignVCenter
                        Layout.leftMargin: 2
                        frameless: true
                        font.pixelSize: Theme.fontSizeXS
                        model: root.editorVm ? root.editorVm.bedTypeLabels : []
                        enabled: root.editorVm && root.editorVm.currentPlateIndex >= 0
                        currentIndex: root.editorVm ? root.editorVm.currentPlateBedType : 0
                        onActivated: function(index) {
                            if (root.editorVm && root.editorVm.currentPlateIndex >= 0)
                                root.editorVm.setPlateBedType(root.editorVm.currentPlateIndex, index)
                        }
                        // Honest scope disclosure: this writes the current
                        // plate's curr_bed_type (the slice-effective value),
                        // not an app-wide override.
                        ToolTip.visible: bedTypeComboHover.hovered
                        ToolTip.text: root.editorVm && currentIndex >= 0
                                      ? root.editorVm.bedTypeLabels[currentIndex]
                                      : ""
                        ToolTip.delay: 400
                        HoverHandler { id: bedTypeComboHover }
                    }

                    Image {
                        Layout.preferredWidth: 40
                        Layout.preferredHeight: 40
                        Layout.alignment: Qt.AlignVCenter
                        Layout.leftMargin: 2
                        Layout.rightMargin: 2
                        source: root.bedTypeThumbnails[
                                  Math.min(Math.max(root.editorVm
                                    ? root.editorVm.currentPlateBedType : 0, 0),
                                    root.bedTypeThumbnails.length - 1)]
                        fillMode: Image.PreserveAspectFit
                    }

                    Item { Layout.fillWidth: true }
                }

                MouseArea {
                    anchors.fill: parent
                    enabled: bedTypeCombo.enabled
                    cursorShape: Qt.PointingHandCursor
                    z: -1
                    onClicked: bedTypeCombo.popup.open()
                }
            }
        }

        // ── 耗材丝 title band (Plater.cpp:2890-3040) ─────────────────────
        PixelHeader {
            id: filamentHeader
            Layout.fillWidth: true
            title: qsTr("耗材丝")
            iconSource: "qrc:/qml/assets/icons/orca_filament.svg"
            // Upstream titlebar: add/delete slot buttons + flushing volumes
            // (m_bpButton_add_filament / m_bpButton_del_filament /
            // m_flushing_volume_btn, Plater.cpp:2984-3010; delete hides with
            // a single filament, Plater.cpp:3013). Flushing volumes maps to
            // the WipeTowerDialog (the WipingDialog.html port).
            extraActions: [
                // Upstream shows + for the SEMM/BBL gate alone and - only for
                // the gate with >1 slots (Plater.cpp:6589-6597
                // m_bpButton_add_filament->Show(single_or_bbl) /
                // m_bpButton_del_filament->Show(is_multi)).
                { icon: "qrc:/qml/assets/icons/orca_add_filament.svg", tooltip: qsTr("添加一根耗材丝"),
                  visible: root.configVm ? root.configVm.canAddRemoveFilamentSlots : false },
                { icon: "qrc:/qml/assets/icons/orca_flush_volumes.svg", tooltip: qsTr("冲刷体积") },
                { icon: "qrc:/qml/assets/icons/automatic_material_renewal.svg", tooltip: qsTr("自动匹配兼容耗材") },
                { icon: "qrc:/qml/assets/icons/orca_delete_filament.svg", tooltip: qsTr("删除最后一根耗材丝"),
                  visible: root.configVm && root.configVm.canAddRemoveFilamentSlots
                           && root.filamentRowCount > 1 }
            ]
            onExtraActionTriggered: (index) => {
                if (index === 0) {
                    if (root.editorVm)
                        root.editorVm.addFilamentSlot()
                } else if (index === 1) {
                    Backend.showWipeTowerDialog()
                } else if (index === 2) {
                    if (root.configVm)
                        root.configVm.autoMatchFilament()
                } else if (index === 3) {
                    // Unified delete entry: the slot shrink rides the same
                    // remap/undo/slice-invalidation flow as the row delete
                    // (upstream titlebar delete_filament, Plater.cpp:3355-3360;
                    // the former setExtruderCount shortcut skipped the
                    // remap entirely).
                    if (root.editorVm && root.filamentRowCount > 1)
                        root.confirmFilamentSlotRemoval(root.filamentRowCount - 1, -1)
                }
            }
            actionIcon: "qrc:/qml/assets/icons/orca_settings.svg"
            actionToolTip: qsTr("耗材设置")
            onActionTriggered: Backend.forwardSettingsRequest("filament")
            // Whole-bar fold toggle (upstream Plater.cpp:2892-2911).
            collapsible: true
        }

        // F1 (R1C-10): the slot colour chip opens the colour picker and
        // writes the slot's filament preset colour (upstream Plater colour
        // picker edits the preset's filament_colour).
        ColorDialog {
            id: filamentColourDialog
            property int targetSlot: 0
            title: qsTr("选择耗材颜色")
            onAccepted: {
                if (root.editorVm)
                    root.editorVm.setFilamentColourForSlot(
                        targetSlot, selectedColor.toString())
            }
        }

        // v2.5.3 B4: the delete/merge guard confirmation (upstream
        // Sidebar::change_filament wxMessageBox + Plater::on_filaments_delete
        // mixed-remap warning, Plater.cpp:5897-5930).
        ConfirmDialog {
            id: mixedRemovalConfirm
            dialogTitle: qsTr("警告")
            confirmText: qsTr("继续")
        }

        Flickable {
            id: filamentList
            objectName: "filamentList"
            visible: filamentHeader.expanded
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(filamentRows.implicitHeight, Math.max(108, root.height * 0.30))
            contentHeight: filamentRows.implicitHeight
            contentWidth: width
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            ColumnLayout {
                id: filamentRows
                width: filamentList.width - (implicitHeight > filamentList.height ? Theme.spacingMD : 0)
                spacing: 6

                Repeater {
                    id: physicalRows
                    model: Math.max(1, root.filamentRowCount)

                    // Reference shotScreen/准备页.png: single-bordered filament combo
                    // bar with inline color chip, plus a clean borderless edit icon
                    // right beside it (zero nested double borders).
                    delegate: RowLayout {
                        id: filamentPixelRow
                        function focusPreset() { filamentCombo.forceActiveFocus() }
                        required property int index
                        Layout.fillWidth: true
                        Layout.preferredHeight: 30
                        visible: filamentHeader.expanded
                        spacing: 4

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            radius: Theme.radiusSM
                            color: Theme.bgElevated
                            border.width: 1
                            border.color: filamentRowHover.hovered ? Theme.sidebarAccent : Theme.presetBorder
                            Behavior on border.color { ColorAnimation { duration: Theme.motionFast; easing.type: Theme.easingStandard } }
                            HoverHandler { id: filamentRowHover }

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: Theme.insetSM
                                anchors.rightMargin: 2
                                spacing: 4

                                Rectangle {
                                    Layout.preferredWidth: 20
                                    Layout.preferredHeight: 20
                                    Layout.alignment: Qt.AlignVCenter
                                    radius: Theme.radiusSM
                                    color: root.filamentColor(filamentPixelRow.index)
                                    border.width: 1
                                    border.color: Qt.lighter(root.filamentColor(filamentPixelRow.index), 1.25)  // style-exempt: dynamic data-color op

                                    Text {
                                        anchors.centerIn: parent
                                        text: String(filamentPixelRow.index + 1)
                                        color: Theme.textOnAccent
                                        font.pixelSize: Theme.fontSizeXS
                                        font.bold: true
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: {
                                            filamentColourDialog.targetSlot = filamentPixelRow.index
                                            filamentColourDialog.selectedColor = root.filamentColor(filamentPixelRow.index)
                                            filamentColourDialog.open()
                                        }
                                    }
                                }

                                PresetCombo {
                                    id: filamentCombo
                                    objectName: "sidebarFilamentPresets" + filamentPixelRow.index
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    names: root.configVm ? root.configVm.decoratedFilamentPresetNames : []
                                    selectedPreset: root.configVm && filamentPixelRow.index < root.configVm.filamentSlotPresetNames.length
                                        ? root.configVm.filamentSlotPresetNames[filamentPixelRow.index] : ""
                                    model: names.slice().concat([qsTr("添加或移除耗材"), qsTr("拆解颜色…")])
                                    onActivated: (i) => {
                                        if (!root.configVm) return
                                        if (i >= 0 && i < names.length)
                                            root.configVm.requestFilamentPresetForSlot(
                                                filamentPixelRow.index,
                                                root.configVm.plainPresetName(names[i]))
                                        else if (i === names.length)
                                            sidebarWizard.invoke("openForTier", "filament", filamentPixelRow.index)
                                        else if (i === names.length + 1)
                                            mixedFilamentDialog.decompose(filamentPixelRow.index)
                                        restoreSelection()
                                    }
                                }

                                Rectangle {
                                    visible: !!root.configVm
                                             && root.slotIncompatible(filamentPixelRow.index)
                                    Layout.preferredWidth: 8
                                    Layout.preferredHeight: 8
                                    Layout.rightMargin: 4
                                    radius: Theme.radiusSM
                                    color: Theme.statusError
                                    ToolTip.text: root.configVm?.filamentSlotCompatibilityMessages?.[filamentPixelRow.index] ?? ""
                                    ToolTip.visible: filamentCompatMA.containsMouse
                                    MouseArea { id: filamentCompatMA; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }
                                }

                                // 多喷头批次 B: per-slot nozzle badge (e.g. "E1 · 0.4").
                                // The text comes from EditorViewModel's resolved
                                // plate mapping (filamentNozzleBadges, refreshed on
                                // plate-map writes and plate switches); empty on
                                // single-nozzle printers so the row stays clean.
                                Rectangle {
                                    readonly property string badgeText: {
                                        const vm = root.editorVm
                                        if (!vm) return ""
                                        const badges = vm.filamentNozzleBadges
                                        return filamentPixelRow.index < badges.length
                                               ? String(badges[filamentPixelRow.index]) : ""
                                    }
                                    objectName: "filamentNozzleBadge" + filamentPixelRow.index
                                    visible: badgeText !== ""
                                    Layout.preferredHeight: 16
                                    Layout.rightMargin: 4
                                    radius: Theme.radiusSM
                                    color: Theme.bgSurface
                                    border.color: Theme.borderSubtle
                                    border.width: 1
                                    implicitWidth: badgeLabel.implicitWidth + 8
                                    Text {
                                        id: badgeLabel
                                        anchors.centerIn: parent
                                        text: parent.badgeText
                                        color: Theme.textMuted
                                        font.pixelSize: Theme.fontSizeXS
                                    }
                                    ToolTip.visible: nozzleBadgeHover.containsMouse
                                    ToolTip.text: qsTr("当前盘解析的喷头分配")
                                    MouseArea { id: nozzleBadgeHover; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }
                                }
                            }
                        }

                        // Row tail edit button (upstream menu_filament, borderless outside
                        // the preset box matching shotScreen/准备页.png). Under the SEMM
                        // gate it opens the upstream filament action menu
                        // (Plater.cpp:3740-3760: Edit / Merge with / Delete); without
                        // the gate it goes straight to the filament settings, like
                        // upstream's :3752-3760 fallback.
                        CxIconButton {
                            objectName: "filamentRowEditButton" + filamentPixelRow.index
                            buttonSize: 26
                            iconSize: 15
                            cxStyle: CxIconButton.Style.Ghost
                            bareBorder: true
                            iconSource: "qrc:/qml/assets/icons/orca_edit.svg"
                            toolTipText: qsTr("点击编辑预设")
                            onClicked: {
                                if (!root.configVm)
                                    return
                                const row = filamentPixelRow.index
                                if (root.configVm.filamentActionMenuAvailable && root.filamentRowCount > 1) {
                                    filamentActionMenu.menuRow = row
                                    filamentActionMenu.popup()
                                } else {
                                    root.editPreset(1, root.configVm.filamentPresetForSlot(row))
                                }
                            }
                        }
                        CxIconButton {
                            buttonSize: 24
                            iconSize: 14
                            cxStyle: CxIconButton.Style.Ghost
                            bareBorder: true
                            visible: root.filamentRowCount > 1
                            iconSource: "qrc:/qml/assets/icons/orca_delete_filament.svg"
                            toolTipText: qsTr("删除该耗材槽位")
                            onClicked: root.confirmFilamentSlotRemoval(filamentPixelRow.index, -1)
                        }
                    }
                }

                // ── v2.5.3 B4 (混色): mixed-filament section (upstream
                //    update_mixed_filament_list, Plater.cpp:4335-4560). The rows,
                //    swatches and broken indicators live in the dedicated
                //    MixedFilamentSection component; this file only wires the
                //    entries into the shared dialog + removal guard.
                MixedFilamentSection {
                    Layout.fillWidth: true
                    configVm: root.configVm
                    editorVm: root.editorVm
                    onEditRequested: (slot) => mixedFilamentDialog.openFor(slot)
                    onCreateRequested: () => mixedFilamentDialog.openFor(-1)
                    onRemovalRequested: (slot) => root.confirmFilamentSlotRemoval(slot, -1)
                }
            }
        }

        // ── 工艺 title band: process icon + Global/Objects pills +
        //    visibility controls (ParamsPanel.cpp:255-300). ───────────────
        PixelHeader {
            id: processHeader
            Layout.fillWidth: true
            title: qsTr("工艺")
            iconSource: "qrc:/qml/assets/icons/orca_process.svg"
            // Ref/upstream: Global|Objects scope pills sit inline in the
            // process title row (ParamsPanel.cpp:265-267,417).
            middleComponent: processScopePills
            // ORCA row tail (ParamsPanel.cpp:271-297): advanced-visibility
            // cycle icon, the mode switch, the object-settings table, and
            // preset compare. The 简/全 toggle and the molecule icon drive
            // the same app-wide user mode (upstream m_mode_view +
            // m_mode_icon both cycle settings visibility).
            extraActions: [
                { icon: "qrc:/qml/assets/icons/orca_advanced.svg", tooltip: qsTr("切换参数显示模式") },
                { icon: "qrc:/qml/assets/icons/orca_table.svg", tooltip: qsTr("参数清单") },
                { icon: "qrc:/qml/assets/icons/orca_compare.svg", tooltip: qsTr("比较预设") }
            ]
            onExtraActionTriggered: (index) => {
                if (index === 0) {
                    if (root.configVm)
                        root.configVm.cycleUserMode()
                } else if (index === 1) {
                    paramsListDialog.open()
                } else if (index === 2) {
                    presetCompareDialog.openForTier("")
                }
            }
            actionIcon: "qrc:/qml/assets/icons/orca_settings.svg"
            actionToolTip: qsTr("工艺设置")
            onActionTriggered: Backend.forwardSettingsRequest("process")
        }

        // Process preset row (Plater.cpp Tab sidebar & shotScreen/准备页.png):
        // single-bordered frameless combo + borderless save & search icons
        // (editgcode_search.svg uses Orca #949494 so it stays crisp in both
        // light and dark themes). Hidden in Objects mode matching upstream.
        RowLayout {
            id: processPresetRow
            visible: !root.objectsMode
            Layout.fillWidth: true
            Layout.preferredHeight: 30
            spacing: 4

            CxIconButton {
                buttonSize: 24
                iconSize: 14
                cxStyle: CxIconButton.Style.Ghost
                bareBorder: true
                visible: !!root.configVm && root.configVm.isPrintPresetDirty
                iconSource: "qrc:/qml/assets/icons/orca_undo.svg"
                toolTipText: qsTr("放弃未保存的修改")
                onClicked: {
                    if (root.configVm)
                        root.configVm.revertPresetForTier("print")
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                radius: Theme.radiusSM
                color: Theme.bgElevated
                border.width: 1
                border.color: processRowHover.hovered ? Theme.sidebarAccent : Theme.presetBorder
                Behavior on border.color { ColorAnimation { duration: Theme.motionFast; easing.type: Theme.easingStandard } }
                HoverHandler { id: processRowHover }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 2
                    anchors.rightMargin: 2
                    spacing: 4

                    PresetCombo {
                        objectName: "sidebarPrintPresets"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        names: root.configVm ? root.configVm.decoratedPrintPresetNames : []
                        model: names
                        selectedPreset: root.configVm ? root.configVm.currentPrintPreset : ""
                        onActivated: (i) => {
                            if (root.configVm && i >= 0 && i < names.length)
                                root.configVm.requestCurrentPrintPreset(
                                    root.configVm.plainPresetName(names[i]))
                            restoreSelection()
                        }
                    }

                    Rectangle {
                        visible: !!root.configVm && root.configVm.isPrintPresetDirty
                        Layout.preferredWidth: 8
                        Layout.preferredHeight: 8
                        Layout.rightMargin: 4
                        radius: Theme.radiusSM
                        color: Theme.sidebarAccent
                        ToolTip.text: qsTr("预设已修改（未保存）")
                        ToolTip.visible: processDirtyMA.containsMouse
                        MouseArea { id: processDirtyMA; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }
                    }
                }
            }

            CxIconButton {
                buttonSize: 26
                iconSize: 15
                cxStyle: CxIconButton.Style.Ghost
                bareBorder: true
                iconSource: "qrc:/qml/assets/icons/orca_save.svg"
                toolTipText: qsTr("保存当前工艺预设")
                objectName: "sidebarSaveProcess"
                onClicked: {
                    if (root.configVm)
                        root.savePreset("print")
                }
            }

            CxIconButton {
                buttonSize: 26
                iconSize: 15
                cxStyle: CxIconButton.Style.Ghost
                bareBorder: true
                iconSource: "qrc:/qml/assets/icons/editgcode_search.svg"
                toolTipText: qsTr("搜索设置")
                onClicked: root.openParamsSearch()
            }
        }

        // ── U14 (Prepare 页信息密度)：常驻"切片信息"卡 ─────────────────────
        // 上游 Plater 侧栏 SlicedInfo 对齐（third_party/OrcaSlicer
        // Plater.cpp:358-414）：侧栏常驻盒子，切片完成后回填；每行初值 "N/A"，
        // SetTextAndShow(:403-412) 对仍无值的行整行隐藏。本 fork 的这批数值
        // 一直存在于 EditorViewModel（sliceEstimatedTime / sliceResultCost /
        // sliceResultFilament / sliceResultWeight，全部按当前盘有效结果门控），
        // 但此前只有预览页 StatsPanel 可见——现在侧栏常驻，Prepare 页无需切页
        // 即可读数。对象数是场景态（非切片派生），首片前也显示；切片派生各行
        // 跟随各自 getter（当前盘无有效结果/被编辑置 stale 时返回空串 → 整行
        // 隐藏），与上游"切片成功才显示、无值行隐藏"语义一致。数值沿用 U12 的
        // 只读 TextEdit 可选中样式，便于抄录。
        Rectangle {
            id: slicedInfoCard
            Layout.fillWidth: true
            visible: !root.objectsMode
                     && root.editorVm
                     && (root.editorVm.modelCount > 0 || root.editorVm.hasSliceResult)
            radius: Theme.radiusSM
            color: root.sectionSurface
            border.width: 1
            border.color: root.dividerColor
            implicitHeight: slicedInfoLayout.implicitHeight + 12

            ColumnLayout {
                id: slicedInfoLayout
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 6
                spacing: 2

                Text {
                    text: qsTr("切片信息")
                    color: root.mutedText
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                }

                SlicedInfoRow {
                    label: qsTr("对象")
                    value: root.editorVm ? String(root.editorVm.modelCount) : "0"
                }
                SlicedInfoRow {
                    label: qsTr("预计耗时")
                    value: root.editorVm ? root.editorVm.sliceEstimatedTime : ""
                }
                SlicedInfoRow {
                    label: qsTr("总成本")
                    value: root.editorVm ? root.editorVm.sliceResultCost : ""
                }
                SlicedInfoRow {
                    label: qsTr("耗材")
                    value: root.editorVm ? root.editorVm.sliceResultFilament : ""
                }
                SlicedInfoRow {
                    label: qsTr("重量")
                    value: root.editorVm ? root.editorVm.sliceResultWeight : ""
                }
            }
        }

        // ── X6: object list section (upstream Plater sidebar section) ──────
        // ORCA hides the object list inside the settings sidebar
        // (Plater.cpp:3241-3245: `m_object_list = new ObjectList(...);
        // m_object_list->Hide()` — the reference sidebar renders params
        // only). The section stays instantiated (rename entry point for the
        // shared context menus) but out of the visible stack, exactly like
        // upstream.
        PixelHeader {
            id: objectListHeader
            Layout.fillWidth: true
            visible: false
            title: qsTr("对象列表")
            iconSource: "qrc:/qml/assets/icons/list-details.svg"
            collapsible: true
        }

        ObjectListPanel {
            id: objectListPanel
            Layout.fillWidth: true
            // Orca show_object_list(m_mode_region): the tree shows exactly in
            // objects mode. FIXED slot (responsive default, user-resizable via
            // objectListSplitter right below) — the params area's top edge
            // must never move when the tree content grows or a node expands;
            // only an explicit drag (or double-click reset) changes it.
            visible: root.objectsMode
            Layout.preferredHeight: root.objectsMode ? root.effectiveObjectListHeight : 0
            Layout.maximumHeight: root.objectsMode ? root.effectiveObjectListHeight : 0
            editorVm: root.editorVm
            // X6 补全: volume double-click fit — viewport ref passthrough.
            viewportRef: root.viewportRef
            // 盘与对象统一在对象按钮下：选中树的盘节点 → 盘参数设置，
            // 选中模型节点 → 对象页集（用户对照 Orca 2026-10-29）。
            onTreeRowActivated: function(nodeType, plateIndex, sourceObjectIndex) {
                if (root.configVm)
                    root.configVm.activateTreeRowScope(nodeType, plateIndex, sourceObjectIndex)
            }
            onContextMenuResolved: function(family, menuX, menuY) {
                root.objectListMenuRequested(family, menuX, menuY)
            }
        }

        // Draggable vertical splitter directly below the object list: drag
        // down grows the tree (writing userObjectListHeight), drag up shrinks
        // it, double-click resets to the responsive default. Scene-Y based
        // delta (mapToItem(null, …)) — the splitter itself moves while
        // dragging because the list grows under the cursor, so local
        // coordinates would drift frame-to-frame; anchoring the delta to the
        // press point in the window scene keeps the drag jitter-free.
        Rectangle {
            id: objectListSplitter
            objectName: "objectListSplitter"
            visible: root.objectsMode
            Layout.fillWidth: true
            Layout.preferredHeight: root.objectsMode ? 6 : 0
            Layout.maximumHeight: root.objectsMode ? 6 : 0
            color: "transparent"

            // Centered indicator hairline: near-invisible divider at rest,
            // accent while the handle is hovered or dragged.
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: 2
                anchors.rightMargin: 2
                anchors.verticalCenter: parent.verticalCenter
                height: 2
                radius: height / 2
                color: objectListSplitterDrag.pressed
                       || objectListSplitterDrag.containsMouse
                       ? Theme.accent : Theme.borderSubtle
                Behavior on color {
                    ColorAnimation { duration: Theme.motionFast; easing.type: Theme.easingStandard }
                }
            }

            MouseArea {
                id: objectListSplitterDrag
                anchors.fill: parent
                cursorShape: Qt.SplitVCursor
                hoverEnabled: true
                acceptedButtons: Qt.LeftButton
                property real pressSceneY: 0
                property real pressHeight: 0
                onPressed: function(mouse) {
                    pressSceneY = mapToItem(null, 0, mouse.y).y
                    pressHeight = root.effectiveObjectListHeight
                }
                onPositionChanged: function(mouse) {
                    if (!pressed)
                        return
                    const delta = mapToItem(null, 0, mouse.y).y - pressSceneY
                    root.userObjectListHeight = Math.max(
                        140, Math.min(root.maxObjectListHeight, pressHeight + delta))
                }
                onDoubleClicked: root.userObjectListHeight = -1
            }
        }

        // Params area: fills the sidebar remainder; only the option list
        // scrolls (params-1/layout-6).
        //
        // The explicit preferredHeight is load-bearing: Qt Quick Layouts
        // splits space between fillHeight siblings in proportion to their
        // preferred sizes, so a plain Rectangle (implicitHeight 0) receives
        // nothing. With the object list hidden the params panel is the only
        // fillHeight child and takes the whole remainder.
        Rectangle {
            id: paramsInlinePanel
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredHeight: sidebarContent.height * 3 / 4
            radius: 0
            color: "transparent"
            border.width: 0

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: 0
                spacing: 0

                // Reserve the bold label width so selection never shifts adjacent tabs.
                RowLayout {
                    id: paramsStrip
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.leftMargin: 2
                    spacing: 0
                    readonly property bool overflow: tabRow.implicitWidth > width

                    FontMetrics {
                        id: tabMetrics
                        font.pixelSize: Theme.fontSizeLG
                        font.bold: true
                    }

                    CxStepButton {
                        objectName: "sidebarParamsPrevious"
                        visible: paramsStrip.overflow
                        preferredWidth: 22
                        label: "‹"
                        controlEnabled: !tabViewport.atXBeginning
                        onTriggered: tabViewport.page(-1)
                    }

                    Flickable {
                        id: tabViewport
                        objectName: "sidebarParamsTabs"
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.preferredHeight: 34
                        clip: true
                        contentWidth: tabRow.width
                        contentHeight: height
                        flickableDirection: Flickable.HorizontalFlick
                        boundsBehavior: Flickable.StopAtBounds

                        // Layout may finish after the user has already paged.
                        // A pending resize must not undo explicit navigation.
                        Timer {
                            id: revealAfterLayout
                            interval: 0
                            onTriggered: tabViewport.revealCurrent()
                        }
                        onWidthChanged: revealAfterLayout.restart()
                        onContentWidthChanged: revealAfterLayout.restart()
                        onMovementStarted: revealAfterLayout.stop()
                        function page(direction) {
                            revealAfterLayout.stop()
                            contentX = Math.max(0, Math.min(contentWidth - width, contentX + direction * width))
                        }
                        function revealCurrent() {
                            for (let i = 0; i < tabRepeater.count; ++i) {
                                const tab = tabRepeater.itemAt(i)
                                if (tab && tab.selected) {
                                    reveal(tab)
                                    return
                                }
                            }
                        }
                        function reveal(tab) {
                            if (tab.x < contentX) contentX = tab.x
                            else if (tab.x + tab.width > contentX + width)
                                contentX = tab.x + tab.width - width
                        }

                        RowLayout {
                            id: tabRow
                            width: Math.max(tabViewport.width, implicitWidth)
                            height: tabViewport.height
                            spacing: 0

                            Repeater {
                                id: tabRepeater
                                model: root.visibleParamsTabs
                                delegate: AbstractButton {
                                    id: paramsTabDelegate
                                    required property var modelData
                                    required property int index
                                    objectName: "sidebarParamsTab" + modelData.key
                                    readonly property bool selected: modelData.key === root.paramsCurrentTab
                                    text: modelData.label
                                    implicitWidth: Math.ceil(tabMetrics.advanceWidth(text)) + 10
                                    Layout.minimumWidth: implicitWidth
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    focusPolicy: Qt.StrongFocus
                                    Accessible.role: Accessible.PageTab
                                    Accessible.name: text
                                    HoverHandler { cursorShape: Qt.PointingHandCursor }

                                    onActiveFocusChanged: if (activeFocus) tabViewport.reveal(paramsTabDelegate)
                                    onSelectedChanged: if (selected) revealAfterLayout.restart()
                                    function selectAdjacent(delta) {
                                        const tab = tabRepeater.itemAt(index + delta)
                                        if (!tab) return
                                        tab.forceActiveFocus(Qt.TabFocusReason)
                                        root.paramsCurrentTab = tab.modelData.key
                                    }
                                    Keys.onLeftPressed: selectAdjacent(-1)
                                    Keys.onRightPressed: selectAdjacent(1)
                                    Keys.onReturnPressed: clicked()
                                    Keys.onEnterPressed: clicked()
                                    onClicked: root.paramsCurrentTab = modelData.key

                                    contentItem: Text {
                                        id: paramsTabLabel
                                        objectName: "sidebarParamsLabel" + paramsTabDelegate.modelData.key
                                        text: paramsTabDelegate.text
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                        color: paramsTabDelegate.selected ? Theme.textPrimary : Theme.textSecondary
                                        font.pixelSize: Theme.fontSizeLG
                                        font.bold: paramsTabDelegate.selected
                                    }
                                    background: Rectangle {
                                        color: "transparent"
                                        border.color: paramsTabDelegate.visualFocus ? Theme.borderFocus : "transparent"
                                        Rectangle {
                                            visible: paramsTabDelegate.selected
                                            anchors.bottom: parent.bottom
                                            anchors.horizontalCenter: parent.horizontalCenter
                                            width: paramsTabLabel.implicitWidth
                                            height: 3
                                            color: Theme.sidebarAccent
                                        }
                                    }
                                }
                            }
                        }
                    }

                    CxStepButton {
                        objectName: "sidebarParamsNext"
                        visible: paramsStrip.overflow
                        preferredWidth: 22
                        label: "›"
                        controlEnabled: !tabViewport.atXEnd
                        onTriggered: tabViewport.page(1)
                    }
                }

                // 1px full-width baseline under the text tab strip
                // (TabCtrl.cpp:346-351).
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    color: Theme.tabStripLine
                }

                    // One persistent page per process tab (upstream Tab.cpp
                    // keeps a widget tree per page and only shows/hides it —
                    // pages are built once, never rebuilt on a switch). Each
                    // page loads on its first visit; a flip to an
                    // already-built page is a visibility change only, so
                    // repeated switching stays free.
                    Item {
                        id: paramsPagesHost
                        Layout.fillWidth: true
                        Layout.fillHeight: true

                        // Keep the current page immediate. Incubate other tabs only
                        // while the sidebar is visible and the camera has settled.
                        // Stopping the timer preserves the cursor across gestures.
                        property int prewarmIdx: 0
                        Timer {
                            interval: 900
                            repeat: true
                            running: paramsPagesHost.visible && paramsPagesHost.width > 0
                                     && paramsPagesHost.prewarmIdx < paramsPagesRepeater.count
                                     && !(root.viewportRef && root.viewportRef.cameraInteracting)
                            onTriggered: {
                                const page = paramsPagesRepeater.itemAt(paramsPagesHost.prewarmIdx)
                                if (page && !page.visited)
                                    page.visited = true
                                ++paramsPagesHost.prewarmIdx
                            }
                        }

                        Repeater {
                            id: paramsPagesRepeater
                            model: root.paramsPages
                            delegate: Item {
                                id: paramsPageHost
                                required property var modelData
                                readonly property string pageKey: paramsPageHost.modelData.key
                                readonly property bool isCurrent: root.paramsCurrentTab === paramsPageHost.pageKey
                                property bool visited: paramsPageHost.isCurrent
                                onIsCurrentChanged: if (paramsPageHost.isCurrent) paramsPageHost.visited = true
                                width: parent.width
                                height: parent.height
                                // QQuickItemView releases every delegate when
                                // the view's effective visibility drops, so a
                                // visible=false flip silently destroyed and
                                // rebuilt the incoming page's rows on every
                                // switch. Keep pages effectively visible and
                                // shift the non-current ones out of the window
                                // instead: the ListView's own clip keeps them
                                // culled and unhittable, so a flip is a pure
                                // reposition and revisits reuse the live rows.
                                x: paramsPageHost.isCurrent ? 0 : -100000

                                Loader {
                                    anchors.fill: parent
                                    asynchronous: !paramsPageHost.isCurrent
                                    active: paramsPageHost.visited
                                    sourceComponent: ListView {
                                        id: paramsPage
                                        anchors.fill: parent
                                        clip: true
                                        // Objects mode routes the whole host
                                        // at ONE page: Plate when the scope is
                                        // plate, the clicked tab otherwise.
                                        property string effectivePage:
                                            root.objectsMode && !root.objectScopeActive
                                            ? "Plate" : paramsPageHost.pageKey
                                        // Reference rhythm: 26px rows on a
                                        // 30px pitch (4px inter-row gap).
                                        spacing: 4
                                        cacheBuffer: 600
                                        // Plate page leads with curr_bed_type
                                        // (TabPrintPlate appends it before
                                        // skirt_start_angle). A ListView
                                        // header — page CONTENT, not page
                                        // frame — so the list's top edge stays
                                        // identical across modes; the same
                                        // single source as the printer card
                                        // cell (Q11-④).
                                        header: paramsPage.effectivePage === "Plate"
                                                ? plateBedHeader : null
                                        // TabPrintPlate::build ends with the two
                                        // filament-order choices (Tab.cpp:3680-3681).
                                        footer: paramsPage.effectivePage === "Plate"
                                                ? plateSequenceFooter : null
                                        // Per-page C++ filter proxy (replaces
                                        // the QML-side index-array filter
                                        // orchestration). Tab flips only
                                        // toggle this page's visibility — no
                                        // proxy input changes, so no
                                        // re-filtering, and value dataChanged
                                        // now refreshes visible rows in place.
                                        model: ConfigOptionFilterProxy {
                                            sourceModel: root.paramsOptionModel
                                            page: paramsPage.effectivePage
                                            searchText: root.paramsSearchText
                                            viewMode: root.paramsViewMode
                                        }

                                        Component {
                                            id: plateSequenceFooter
                                            Column {
                                                width: paramsPage.width
                                                topPadding: 4
                                                spacing: 4

                                                Repeater {
                                                    // first_layer_sequence_choice /
                                                    // other_layers_sequence_choice
                                                    // (LayerSeq: Auto / Customize).
                                                    model: [qsTr("首层耗材打印顺序"), qsTr("其他层的耗材打印顺序")]
                                                    delegate: RowLayout {
                                                        id: seqRow
                                                        required property string modelData
                                                        required property int index
                                                        width: paramsPage.width
                                                        height: 26
                                                        spacing: 8

                                                        Text {
                                                            text: seqRow.modelData
                                                            color: Theme.textPrimary
                                                            font.pixelSize: Theme.fontSizeLG
                                                            elide: Text.ElideRight
                                                            Layout.leftMargin: Theme.insetXL
                                                            Layout.fillWidth: true
                                                        }

                                                        CxComboBox {
                                                            Layout.preferredWidth: 150
                                                            Layout.preferredHeight: 26
                                                            Layout.rightMargin: Theme.insetMD
                                                            font.pixelSize: Theme.fontSizeMD
                                                            model: [qsTr("自动"), qsTr("自定义")]
                                                            readonly property int plate: root.editorVm ? root.editorVm.currentPlateIndex : -1
                                                            enabled: plate >= 0
                                                            // projectName re-reads on the VM stateChanged
                                                            // the setters emit.
                                                            currentIndex: {
                                                                if (!root.editorVm || plate < 0)
                                                                    return 0
                                                                const name = root.editorVm.projectName
                                                                return seqRow.index === 0 ? root.editorVm.plateFirstLayerSeqChoice(plate)
                                                                                          : root.editorVm.plateOtherLayersSeqChoice(plate)
                                                            }
                                                            onActivated: function(choice) {
                                                                if (!root.editorVm || plate < 0)
                                                                    return
                                                                if (seqRow.index === 0)
                                                                    root.editorVm.setPlateFirstLayerSeqChoice(plate, choice)
                                                                else
                                                                    root.editorVm.setPlateOtherLayersSeqChoice(plate, choice)
                                                                if (choice === 1)
                                                                    root.plateSettingsRequested(plate)
                                                            }
                                                        }
                                                    }
                                                }
                                            }
                                        }

                                        Component {
                                            id: plateBedHeader
                                            RowLayout {
                                                width: paramsPage.width
                                                height: 30
                                                spacing: 8

                                                Text {
                                                    text: qsTr("热床类型")
                                                    color: Theme.textPrimary
                                                    font.pixelSize: Theme.fontSizeLG
                                                    elide: Text.ElideRight
                                                    Layout.leftMargin: Theme.insetXL
                                                }

                                                Item { Layout.fillWidth: true }

                                                CxComboBox {
                                                    Layout.preferredWidth: 150
                                                    Layout.preferredHeight: 26
                                                    Layout.rightMargin: Theme.insetMD
                                                    font.pixelSize: Theme.fontSizeMD
                                                    model: root.editorVm ? root.editorVm.bedTypeLabels : []
                                                    enabled: root.editorVm && root.editorVm.currentPlateIndex >= 0
                                                    currentIndex: root.editorVm ? root.editorVm.currentPlateBedType : 0
                                                    onActivated: function(index) {
                                                        if (root.editorVm && root.editorVm.currentPlateIndex >= 0)
                                                            root.editorVm.setPlateBedType(root.editorVm.currentPlateIndex, index)
                                                    }
                                                }
                                            }
                                        }

                                        ScrollBar.vertical: ScrollBar {
                                            visible: paramsPage.contentHeight > paramsPage.height
                                            // 2026-10-26 light-mode catch: the
                                            // bare Basic bar clipped at the
                                            // panel border (read as a stray
                                            // "Y") — CxScrollView's themed bar,
                                            // inset 3px.
                                            anchors.top: paramsPage.top
                                            anchors.bottom: paramsPage.bottom
                                            anchors.right: paramsPage.right
                                            anchors.rightMargin: Theme.spacingXS
                                            background: Rectangle {
                                                implicitWidth: 8
                                                radius: Theme.radiusSM
                                                color: Theme.scrollBarTrackColor
                                            }
                                            contentItem: Rectangle {
                                                implicitWidth: 8
                                                implicitHeight: 100
                                                radius: Theme.radiusSM
                                                opacity: parent.active ? 1.0 : 0.5
                                                color: Theme.scrollBarColor
                                                Behavior on opacity { NumberAnimation { duration: Theme.motionFast } }
                                            }
                                        }

                                        delegate: Item {
                                            id: paramsDelegate
                                            required property int index
                                            required property int optIdx
                                            required property string optGroup
                                            required property string optPrevGroup
                                            required property string optType
                                            required property string optKey
                                            required property string displayLabel
                                            required property var optValue
                                            required property double optMin
                                            required property double optMax
                                            required property double optStep
                                            required property bool optReadonly
                                            required property bool optEnabled
                                            required property bool optMultiline
                                            required property string optLineHead
                                            required property string optLineLabel
                                            required property bool optDirty
                                            required property string optTooltip
                                            required property string optUnit
                                            required property string optSidetext
                                            required property bool optNullable
                                            required property bool optIsVector
                                            required property var optEnumLabels
                                            required property var optEnumValues
                                            required property var optEnumColors
                                            required property string valueSource

                                            // optPrevGroup is the proxy-fed
                                            // GroupRole of the previous
                                            // *accepted* row; indexing
                                            // neighbors by source row is wrong
                                            // under a filtered proxy.
                                            // Frequent/Plate pages render
                                            // their rows bare (Orca: a single
                                            // heading, no per-group
                                            // StaticLines).
                                            readonly property bool showGroupHeader:
                                                optGroup !== ""
                                                && (index === 0 || optGroup !== optPrevGroup)
                                                && paramsPage.effectivePage !== "Frequent"
                                                && paramsPage.effectivePage !== "Plate"

                                            width: paramsPage.width
                                            height: optRow.totalHeight

                                            OptionRow {
                                                id: optRow
                                                anchors.left: parent.left
                                                anchors.right: parent.right
                                                optionModel: root.paramsOptionModel
                                                configVm: root.configVm
                                                optIdx: paramsDelegate.optIdx
                                                rowIndex: paramsDelegate.index
                                                searchText: root.paramsSearchText
                                                showGroupHeader: paramsDelegate.showGroupHeader
                                                oGroup: paramsDelegate.optGroup
                                                compact: true
                                                compactIndent: 20
                                                compactLabelWidth: 150
                                                compactFieldWidth: 120
                                                compactEnumWidth: 150
                                                valueSource: paramsDelegate.valueSource
                                                oType: paramsDelegate.optType
                                                oKey: paramsDelegate.optKey
                                                oLabel: paramsDelegate.optLineHead !== "" ? paramsDelegate.optLineLabel : paramsDelegate.displayLabel
                                                lineHead: paramsDelegate.optLineHead
                                                lineViewMode: root.paramsViewMode
                                                oVal: paramsDelegate.optValue
                                                oMin: paramsDelegate.optMin
                                                oMax: paramsDelegate.optMax
                                                oStep: paramsDelegate.optStep
                                                oRO: paramsDelegate.optReadonly
                                                oEnabled: paramsDelegate.optEnabled
                                                oMultiline: paramsDelegate.optMultiline
                                                oDirty: paramsDelegate.optDirty
                                                oTip: paramsDelegate.optTooltip
                                                oUnit: paramsDelegate.optUnit
                                                oSidetext: paramsDelegate.optSidetext
                                                oNullable: paramsDelegate.optNullable
                                                oIsVector: paramsDelegate.optIsVector
                                                oEnumLabels: paramsDelegate.optEnumLabels
                                                oEnumValues: paramsDelegate.optEnumValues
                                                oEnumColors: paramsDelegate.optEnumColors
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
    }
    // ── preset search dialog (sidebar-9/layout-8) ──────────────────────────
    // Upstream keeps the sidebar search bar hidden (Plater.cpp:3246-3247);
    // searching happens through a dialog instead of a permanent field.
    function openParamsSearch() {
        paramsSearchDialog.open()
    }

    CxDialog {
        id: paramsSearchDialog
        modal: true
        dialogTitle: qsTr("搜索设置")
        width: 380
        height: 160
        padding: 0

        onAboutToShow: {
            searchDialogField.text = root.paramsSearchText
            searchDialogField.selectAll()
            searchDialogField.forceActiveFocus()
        }

        contentItem: Rectangle {
            color: Theme.bgPanel

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.spacingXL
                spacing: Theme.spacingMD

                CxTextField {
                    id: searchDialogField
                    Layout.fillWidth: true
                    implicitHeight: 28
                    font.pixelSize: Theme.fontSizeSM
                    placeholderText: qsTr("搜索设置...")
                    onTextChanged: {
                        if (root.paramsSearchText !== text.trim())
                            root.paramsSearchText = text.trim()
                    }
                    onAccepted: paramsSearchDialog.accept()
                }

                Text {
                    Layout.fillWidth: true
                    text: qsTr("筛选结果实时生效，关闭对话框后仍保持筛选。")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeXS
                    wrapMode: Text.WordWrap
                }

                Item { Layout.fillHeight: true }

                RowLayout {
                    Layout.alignment: Qt.AlignRight
                    spacing: Theme.spacingMD
                    CxButton {
                        text: qsTr("清除")
                        onClicked: {
                            searchDialogField.text = ""
                            root.paramsSearchText = ""
                        }
                    }
                    CxButton {
                        text: qsTr("关闭")
                        cxStyle: CxButton.Style.Primary
                        onClicked: paramsSearchDialog.accept()
                    }
                }
            }
        }
    }

    function createPreset(category) {
        sidebarCreate.setProp("initialCategory", category)
        sidebarCreate.open()
    }

    function savePreset(tier) {
        sidebarSaveAs.setProp("presetTier", tier)
        sidebarSaveAs.invoke("requestSave")
    }

    // Actions at the end of the preset lists are commands, never selections.
    // Host them on the originating canvas, including when Settings is closed.
    CxDialogHost {
        id: sidebarCreate
        deferredGate: false
        sourceComponent: CreatePresetsDialog {
            objectName: "sidebarCreatePreset"
            configVm: root.configVm
        }
    }
    CxDialogHost {
        id: sidebarWizard
        deferredGate: false
        sourceComponent: ConfigWizardDialog {
            objectName: "sidebarPresetWizard"
            configVm: root.configVm
            onCreateFilamentRequested: root.createPreset(1)
        }
    }
    CxDialogHost {
        id: sidebarSaveAs
        deferredGate: false
        sourceComponent: SavePresetDialog {
            objectName: "sidebarSavePreset"
            configVm: root.configVm
            presetTier: "print"
            onSaveCancelled: {
                if (root.configVm && root.configVm.pendingUnsavedTier === presetTier)
                    root.configVm.requestCancelPendingChanges()
            }
        }
    }

    // Preset compare (Orca ParamsPanel m_compare_btn, ParamsPanel.cpp:291):
    // self-contained diff dialog over comparePresetsDetailed; scoped here so
    // the sidebar compare icon reaches it without opening SettingsDialog
    // (which carries its own scoped instance for the settings-side entry).
    PresetDiffDialog {
        id: presetCompareDialog
        configVm: root.configVm
    }

    // Dirty-preset guard for sidebar actions (2026-10-28 user report):
    // queuePendingAction blocks scope/preset switches while the preset
    // carries unsaved edits and emits pendingUnsavedChangesRequested — the
    // settings dialog listens, the sidebar did not, so the pills looked
    // dead the moment a value was modified. Same single-modal gate
    // (beginUnsavedDialog) keeps the two listeners from doubling up.
    // Settings-lifecycle fix: ownership flag + release for every close
    // path, so the sidebar dialog can never wedge the shared gate shut
    // (a held gate with no dialog to release it froze the dirty guard of
    // all three settings windows).
    property bool ownsUnsavedGate: false

    function beginUnsavedDialog() {
        if (!root.configVm || !root.configVm.beginUnsavedDialog(root))
            return false
        root.ownsUnsavedGate = true
        return true
    }

    function endUnsavedDialog() {
        if (!root.ownsUnsavedGate)
            return
        root.ownsUnsavedGate = false
        if (root.configVm)
            root.configVm.endUnsavedDialog()
    }

    Connections {
        // null-safe target: pages instantiate the sidebar without a configVm
        // in the smoke harness, and a null Connections target is legal while
        // an undefined one warns.
        target: root.configVm ? root.configVm : null
        function onPendingUnsavedChangesRequested() {
            if (root.visible && root.configVm && sidebarUnsavedLoader.item
                && root.beginUnsavedDialog())
                sidebarUnsavedLoader.item.openDialog()
            else if (!sidebarUnsavedLoader.item)
                root.endUnsavedDialog() // never hold the gate with no dialog to release it
        }
    }

    // Panel teardown must not strand a held gate either.
    Component.onDestruction: root.endUnsavedDialog()

    Loader {
        id: sidebarUnsavedLoader
        active: !!root.configVm
        sourceComponent: UnsavedChangesDialog {
            id: sidebarUnsavedDialog
            objectName: "sidebarUnsavedChanges"
            configVm: root.configVm
            presetTier: root.configVm ? (root.configVm.pendingUnsavedTier || root.configVm.activePresetTier) : "print"

            onAccepted: {
                if (!root.configVm)
                    return
                if (sidebarUnsavedDialog.action === "save") {
                    root.savePreset(sidebarUnsavedDialog.presetTier)
                } else if (sidebarUnsavedDialog.action === "discard") {
                    root.configVm.requestDiscardPendingChanges()
                } else if (sidebarUnsavedDialog.action === "transfer") {
                    root.configVm.transferPendingChanges(sidebarUnsavedDialog.checkedKeys)
                }
                root.endUnsavedDialog()
            }

            onRejected: {
                if (root.configVm) {
                    root.configVm.requestCancelPendingChanges()
                    root.endUnsavedDialog()
                }
            }

            // Catch-all release for closes that bypass accept/reject.
            onClosed: root.endUnsavedDialog()
        }
    }

    // ── v5.16 (PSET2-07): preset rename/delete affordance ────────────────
    // Upstream exposes rename/delete on each preset combo's context menu;
    // here each preset row's edit button opens the same actions.
    property int presetEditCategory: -1
    property string presetEditName: ""

    function editPreset(category, currentName) {
        if (!root.configVm || !currentName || currentName.length === 0)
            return
        root.presetEditCategory = category
        root.presetEditName = currentName
        presetEditMenu.popup()
    }

    // Upstream filament action menu (Plater.cpp:3740-3760 +
    // MenuFactory::create_filament_action_menu, GUI_Factories.cpp:1906-1956):
    // Edit / Merge with (every other slot, labelled by its preset) / Delete
    // at the end against accidental clicks.
    CxMenu {
        id: filamentActionMenu
        objectName: "filamentActionMenu"
        property int menuRow: -1

        CxMenuItem {
            text: qsTr("编辑")
            onTriggered: {
                if (!root.configVm || filamentActionMenu.menuRow < 0)
                    return
                root.editPreset(1, root.configVm.filamentPresetForSlot(filamentActionMenu.menuRow))
            }
        }
        CxMenuItem {
            objectName: "decomposeFilamentColor"
            text: qsTr("拆解颜色…")
            onTriggered: mixedFilamentDialog.decompose(filamentActionMenu.menuRow)
        }
        CxMenu {
            id: mergeWithMenu
            objectName: "mergeWithMenu"
            title: qsTr("合并到")
            // Instantiator + insertItem so the entries are real Menu items
            // (Menu.count/itemAt drive CxMenu's width sizing and the test
            // clicks; a Repeater's items stay invisible to both).
            Instantiator {
                model: root.configVm ? root.configVm.filamentSlotTotal : 0
                delegate: CxMenuItem {
                    required property int index
                    // Merge targets list every other slot, labelled by its
                    // preset like upstream's icon entries
                    // (GUI_Factories.cpp:1920-1936 use the preset label).
                    readonly property bool isSourceRow: index === filamentActionMenu.menuRow
                    text: {
                        if (isSourceRow || !root.configVm)
                            return ""
                        const names = root.configVm.filamentSlotPresetNames
                        const preset = (names && index < names.length) ? names[index] : ""
                        return preset && preset.length > 0
                            ? qsTr("%1: %2").arg(index + 1).arg(preset)
                            : qsTr("耗材 %1").arg(index + 1)
                    }
                    visible: !isSourceRow
                    enabled: !isSourceRow
                    onTriggered: root.confirmFilamentSlotRemoval(
                                     filamentActionMenu.menuRow, index)
                }
                onObjectAdded: (index, object) => mergeWithMenu.insertItem(index, object)
                onObjectRemoved: (index, object) => mergeWithMenu.removeItem(object)
            }
        }
        MenuSeparator {}
        CxMenuItem {
            text: qsTr("删除")
            // Upstream keeps Delete gated to >1 slots and the SEMM gate
            // (GUI_Factories.cpp:1948-1955); the gate is already checked at
            // popup time.
            visible: root.filamentRowCount > 1
            onTriggered: if (filamentActionMenu.menuRow >= 0)
                             root.confirmFilamentSlotRemoval(filamentActionMenu.menuRow, -1)
        }
    }

    CxMenu {
        id: presetEditMenu
        // W4 (QmlInteractiveUiTests) drives the real rename chain through the
        // preset edit menu -> rename dialog.
        objectName: "presetEditMenu"

        CxMenuItem {
            text: qsTr("重命名…")
            onTriggered: {
                renamePresetField.text = root.presetEditName
                renamePresetError.visible = false
                renamePresetDialog.open()
            }
        }
        CxMenuItem {
            text: qsTr("删除…")
            onTriggered: {
                // canDeletePreset guards read-only/built-ins (service-side
                // delete would reject them too); in-use presets warn first.
                if (!root.configVm)
                    return
                if (!root.configVm.canDeletePreset(root.presetEditName)) {
                    Backend.postError(root.configVm.presetActionBlocker(
                        root.presetEditCategory, root.presetEditName, "delete"), Backend.notiWarning)
                    return
                }
                deleteConfirmInUse.visible = root.configVm.isPresetInUse(root.presetEditName)
                deletePresetDialog.open()
            }
        }
    }

    // Inline rename dialog (upstream SavePresetDialog rename path).
    CxDialog {
        id: renamePresetDialog
        // W4 (QmlInteractiveUiTests) locates the dialog through the window.
        objectName: "renamePresetDialog"
        modal: true
        dialogTitle: qsTr("重命名预设")
        width: 380
        height: 204
        padding: 0

        onAccepted: {
            if (!root.configVm)
                return
            const newName = renamePresetField.text.trim()
            if (newName.length === 0 || newName === root.presetEditName)
                return
            if (!root.configVm.renamePreset(root.presetEditCategory, root.presetEditName, newName)) {
                renamePresetError.visible = true
                renamePresetDialog.open()
            } else {
                root.presetEditName = newName
            }
        }

        contentItem: Rectangle {
            color: Theme.bgPanel

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.spacingXL
                spacing: Theme.spacingMD

                Text {
                    text: root.presetEditName
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeSM
                    elide: Text.ElideRight
                    Layout.fillWidth: true
                }

                CxTextField {
                    id: renamePresetField
                    Layout.fillWidth: true
                    implicitHeight: 28
                    font.pixelSize: Theme.fontSizeSM
                    placeholderText: qsTr("输入新的预设名称")
                    onAccepted: renamePresetDialog.accept()
                }

                Text {
                    id: renamePresetError
                    text: qsTr("重命名失败（名称为空、重复或内置预设）")
                    color: Theme.statusError
                    font.pixelSize: Theme.fontSizeXS
                    visible: false
                }

                Item { Layout.fillHeight: true }

                RowLayout {
                    Layout.alignment: Qt.AlignRight
                    spacing: Theme.spacingMD
                    CxButton {
                        text: qsTr("取消")
                        cxStyle: CxButton.Style.Secondary
                        onClicked: renamePresetDialog.reject()
                    }
                    CxButton {
                        text: qsTr("确定")
                        cxStyle: CxButton.Style.Primary
                        onClicked: renamePresetDialog.accept()
                    }
                }
            }
        }
    }

    // Delete confirmation (upstream deletes the selected user preset and
    // falls the selection back to the category default).
    CxDialog {
        id: deletePresetDialog
        modal: true
        dialogTitle: qsTr("删除预设")
        width: 380
        height: 214
        padding: 0

        onAccepted: {
            if (root.configVm)
                root.configVm.deletePreset(root.presetEditCategory, root.presetEditName)
        }

        contentItem: Rectangle {
            color: Theme.bgPanel

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.spacingXL
                spacing: Theme.spacingMD

                Text {
                    Layout.fillWidth: true
                    text: qsTr("确定删除预设 “%1”？").arg(root.presetEditName)
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeMD
                    wrapMode: Text.WordWrap
                }

                Text {
                    id: deleteConfirmInUse
                    Layout.fillWidth: true
                    text: qsTr("该预设正在使用，删除后将切换回默认预设。")
                    color: Theme.statusWarning
                    font.pixelSize: Theme.fontSizeXS
                    wrapMode: Text.WordWrap
                    visible: false
                }

                Item { Layout.fillHeight: true }

                RowLayout {
                    Layout.alignment: Qt.AlignRight
                    spacing: Theme.spacingMD
                    CxButton {
                        text: qsTr("取消")
                        cxStyle: CxButton.Style.Secondary
                        onClicked: deletePresetDialog.reject()
                    }
                    CxButton {
                        text: qsTr("删除")
                        cxStyle: CxButton.Style.Primary
                        onClicked: deletePresetDialog.accept()
                    }
                }
            }
        }
    }

    // Scope pills live inside the process PixelHeader row (sidebar-5):
    // the Global/Object pair, joined capsule like the reference band. The
    // PLATE scope is reached through the object tree's plate node
    // (treeRowActivated → requestPlateScope) — PREPSB-04's plate wiring
    // stays in this file without a third pill.
    // Scope pills live inside the process PixelHeader row (sidebar-5):
    // the Global/Object pair, joined capsule like the reference band. The
    // PLATE scope is reached through the object tree's plate node
    // (treeRowActivated → requestPlateScope) — PREPSB-04's plate wiring
    // stays in this file without a third pill.
    Component {
        id: processScopePills
        RowLayout {
            id: processScopeBar
            spacing: 0

            // Joined capsule track (Orca SwitchButton): #E7E7E7 rounded
            // rail; the selected segment paints the accent capsule inside.
            Rectangle {
                id: scopeTrack
                Layout.preferredHeight: 24
                Layout.minimumWidth: scopeRow.implicitWidth + 4
                radius: 12
                color: Theme.bgInset

                RowLayout {
                    id: scopeRow
                    anchors.centerIn: parent
                    spacing: 0

                    ScopeSegment {
                        text: qsTr("全局")
                        joined: true
                        // M2.5/G3 fix (2026-10-14, Qt 6.12): bare `a && b` yields
                        // undefined when a is undefined, and Qt 6.12 now WARNS on
                        // assigning undefined to a bool property ("Unable to assign
                        // [undefined] to bool") — surfaced by
                        // QmlSmokeTests::pagesInstantiate(AssemblePage) where
                        // root.configVm is undefined. `!!` forces the guard to a real
                        // boolean so the expression is bool in every branch.
                        selected: !!root.configVm && root.configVm.settingsScope === "global"
                        onClicked: if (root.configVm) root.configVm.requestGlobalScope()
                    }

                    ScopeSegment {
                        objectName: "objectScopeButton"
                        text: qsTr("对象")
                        joined: true
                        // 盘并入对象模式后，非全局即对象选中（盘参数
                        // 设置也是对象模式的一页）。
                        selected: !!root.configVm && root.configVm.settingsScope !== "global"
                        toolTipText: qsTr("编辑选中对象/盘的参数")
                        // Orca OnToggled: flipping to 对象 lands on the
                        // model-config page the current selection implies —
                        // an object → its Frequent/tabs, nothing → the plate
                        // page. Never a dead click.
                        onClicked: {
                            if (root.configVm)
                                root.configVm.requestObjectsModeScope()
                        }
                    }
                }
            }

            // Mode switch (upstream ModeSwitchButton m_mode_view,
            // ParamsPanel.cpp:281-284): 简 = simple view (advanced options
            // filtered by the proxy), 全 = complete. Sits right of the scope
            // pills like the reference band.
            Item { Layout.preferredWidth: 4 }

            ModeSwitch {
                Layout.alignment: Qt.AlignVCenter
                configVm: root.configVm
                accentColor: Theme.sidebarAccent
            }
        }
    }

    // Filament slot compatibility (G-07): index into configVm
    // .filamentSlotCompatibility; rows beyond the list fall back to list[0],
    // mirroring filamentPresetForSlot's out-of-range fallback to
    // currentFilamentPreset_ (an out-of-range slot judges identically to
    // slot 0).
    // Property reads inside the function are still tracked by the calling
    // bindings, so filamentSlotCompatibilityChanged re-evaluates them.
    function slotIncompatible(i) {
        var list = root.configVm ? root.configVm.filamentSlotCompatibility : []
        return list.length > i ? list[i] === 0 : (list.length > 0 ? list[0] === 0 : false)
    }

    function filamentColor(index) {
        // v5.16 (CIRC-04): configured filament colours (same source as the
        // MMU paint palette) instead of a hardcoded theme palette.
        if (root.editorVm && root.editorVm.extrudersColors
            && index < root.editorVm.extrudersColors.length)
            return root.editorVm.extrudersColors[index]
        var colors = [Theme.statusWarning, Theme.textSecondary, Theme.textSecondary, Theme.statusInfo, Theme.chromeDangerHover]
        return index < colors.length ? colors[index] : Theme.textSecondary
    }

    // Section header: 30px title bar (upstream filament title is
    // SetMinSize(-1, FromDIP(30)), Plater.cpp:2915, printer title 3*em) with
    // leading icon + title, optional inline middle content, then a
    // right-aligned icon group (sidebar-3). The band is the upstream
    // title-bar gradient (SetBackgroundColor(title_bg) #F8F8F8 →
    // BackgroundColor2 #F1F1F1, Plater.cpp:2449,2462-2463); expanded
    // sections show no divider — the reference band sits flush on the white
    // sidebar (the 2px white separator only paces folded sections, and the
    // stack spacing already does that).
    component PixelHeader: Item {
        id: headerRoot
        property string title: ""
        property url iconSource: ""
        property var extraActions: []
        property Component middleComponent: null
        property url actionIcon: ""
        property string actionToolTip: ""
        property bool collapsible: false
        property bool expanded: true
        // Extra title detail shown while folded ("title | detail", upstream
        // printer title swap, Plater.cpp:2518-2521).
        property string collapsedDetail: ""
        signal extraActionTriggered(int index)
        signal actionTriggered()

        readonly property bool stacked: !!middleComponent && middleLoader.implicitWidth > middleSlot.width
        implicitHeight: stacked ? 60 : 30
        Layout.minimumHeight: implicitHeight

        // Title-bar band (vertical #F8F8F8 → #F1F1F1 gradient).
        Rectangle {
            anchors.fill: parent
            gradient: Gradient {
                GradientStop { position: 0.0; color: Theme.titleBandTop }
                GradientStop { position: 1.0; color: Theme.titleBandBottom }
            }
        }

        // Whole-bar fold toggle. Declared before the row so the icon buttons
        // above it keep their own clicks (upstream excludes the button zone
        // from the toggle, Plater.cpp:2897-2905).
        MouseArea {
            anchors.fill: parent
            enabled: headerRoot.collapsible
            cursorShape: Qt.PointingHandCursor
            onClicked: headerRoot.expanded = !headerRoot.expanded
        }

        RowLayout {
            id: headerRow
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: 30
            anchors.leftMargin: 6
            anchors.rightMargin: 4
            spacing: 4

            Image {
                visible: headerRoot.iconSource !== ""
                source: headerRoot.iconSource
                Layout.preferredWidth: 16
                Layout.preferredHeight: 16
                fillMode: Image.PreserveAspectFit
            }

            Text {
                Layout.minimumWidth: headerRoot.middleComponent ? implicitWidth : 0
                text: {
                    if (!headerRoot.collapsible || headerRoot.expanded
                        || headerRoot.collapsedDetail.length === 0)
                        return headerRoot.title
                    return headerRoot.title + "  |  " + headerRoot.collapsedDetail
                }
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeLG
                font.bold: true
                elide: Text.ElideRight
            }

            // Reserve the action buttons first. Moving the scope controls
            // below the title must not change the available width.
            Item {
                id: middleSlot
                Layout.fillWidth: true
                Layout.preferredWidth: 0
                implicitHeight: middleLoader.implicitHeight
                Layout.minimumWidth: 0
                Layout.alignment: Qt.AlignVCenter
                Loader {
                    id: middleLoader
                    sourceComponent: headerRoot.middleComponent
                    x: headerRoot.stacked ? -middleSlot.x : 0
                    y: headerRoot.stacked ? headerRow.height : 0
                }
            }

            Repeater {
                model: headerRoot.extraActions
                // X2: system CxIconButton (was the PixelIconButton copy).
                delegate: CxIconButton {
                    required property int index
                    required property var modelData
                    buttonSize: headerRoot.extraActions.length >= 3 ? 22 : 24
                    iconSize: 14
                    cxStyle: CxIconButton.Style.Ghost
                    bareBorder: true
                    visible: modelData.visible !== false
                    iconSource: modelData.icon
                    toolTipText: modelData.tooltip
                    onClicked: headerRoot.extraActionTriggered(index)
                }
            }

            CxIconButton {
                buttonSize: headerRoot.extraActions.length >= 3 ? 22 : 24
                iconSize: 14
                cxStyle: CxIconButton.Style.Ghost
                bareBorder: true
                visible: headerRoot.actionIcon !== ""
                objectName: headerRoot === processHeader ? "sidebarProcessSettings" : ""
                iconSource: headerRoot.actionIcon
                toolTipText: headerRoot.actionToolTip
                enabled: headerRoot.enabled
                onClicked: headerRoot.actionTriggered()
            }
        }
    }

    // X2 (audit 2026-10-10 ④): the private PixelIconButton component (a
    // near-verbatim CxIconButton clone flagged by the audit) is retired --
    // the sidebar row/header icon buttons are system CxIconButtons now, and
    // the scope pills below are system CxButton Segments instead of the
    // private PixelSegment pseudo-segment.

    // Inline scope pill (ref: small Global/Objects pills inside the title
    // row). X2: system CxButton Segment pills (was the private PixelSegment
    // pseudo-segment) -- same selected = accent capsule + white text look,
    // sourced from the shared control.
    component ScopeSegment: CxButton {
        compact: true
        cxStyle: CxButton.Style.Segment
        // Joined-capsule pills render the sidebar accent (EmberSlice
        // terracotta, rebranded from the upstream #009688 teal), not the
        // brand fill; clicks must not leave a focus ring on the
        // selected segment (the reference SwitchButton has none).
        selectedColor: Theme.sidebarAccent
        focusPolicy: Qt.TabFocus
    }

    // U14: one label/value pair of the persistent Sliced Info card. The row
    // hides itself when the value is empty -- the EditorViewModel slice-stat
    // getters return QString{} when the current plate has no valid (non-stale)
    // slice result, which reproduces upstream SlicedInfo::SetTextAndShow's
    // "N/A rows stay hidden" (Plater.cpp:403-412). Value cell is a read-only
    // selectable TextEdit (U12 pattern, Theme selection tokens).
    component SlicedInfoRow: RowLayout {
        id: slicedInfoRowRoot
        property string label: ""
        property string value: ""

        visible: slicedInfoRowRoot.value.length > 0
        Layout.fillWidth: true
        spacing: 8

        Text {
            text: slicedInfoRowRoot.label
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeXS
        }
        Item { Layout.fillWidth: true }
        TextEdit {
            text: slicedInfoRowRoot.value
            readOnly: true
            selectByMouse: true
            color: Theme.textPrimary
            selectionColor: Theme.selectionColor
            selectedTextColor: Theme.selectionText
            font.pixelSize: Theme.fontSizeSM
            font.family: Theme.fontMono
            wrapMode: TextEdit.NoWrap
        }
    }
// CP 工艺行"参数清单"弹窗（收尾）：按当前过滤结果列出全部参数名与当前值，
// 只读浏览——编辑仍在左侧参数页内进行（与 CP 的清单语义一致：快速核对）。
CxDialog {
    id: paramsListDialog
    objectName: "paramsListDialog"
    width: 420
    height: 560
    dialogTitle: qsTr("参数清单")

    ColumnLayout {
        anchors.fill: parent
        spacing: 8

        ListView {
            id: paramsListview
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            spacing: 2

            model: root.configVm ? root.configVm.printOptions : null

            delegate: Rectangle {
                // pragma ComponentBehavior: Bound -- model roles must be
                // declared, implicit lookups throw ReferenceError.
                required property int index
                required property string optLabel
                required property var optValue
                width: paramsListview.width
                height: 34
                radius: Theme.radiusSM
                color: index % 2 === 0 ? "transparent" : Theme.bgInset
                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 8
                    spacing: 8
                    Text {
                        Layout.preferredWidth: 190
                        text: optLabel
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeSM
                        elide: Text.ElideRight
                    }
                    Item { Layout.fillWidth: true }
                    Text {
                        text: optValue === null ? "—" : String(optValue)
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeSM
                        elide: Text.ElideRight
                    }
                }
            }
        }

        CxButton {
            Layout.alignment: Qt.AlignRight
            text: qsTr("关闭")
            cxStyle: CxButton.Style.Secondary
            onClicked: paramsListDialog.close()
        }
    }
}
}
