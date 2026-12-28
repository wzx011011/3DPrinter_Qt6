// SettingsDialog.qml — non-modal ApplicationWindow settings dialog shell.
// Parameterized by presetTier ("printer"/"filament"/"print").
// Three instances, one per category. Reuses existing SavePresetDialog and
// UnsavedChangesDialog for save/dirty flows.
//
// Region IDs: SETPRINT-SHELL, SETMAT-SHELL, SETPROC-SHELL
//
// Note: the old SettingsPage/ParamsPage/ConfigPage/SearchDialog were removed
// in Phase 57-01 (CLEAN-01); this dialog is the sole settings surface.

import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

ApplicationWindow {
    id: root

    // Required properties
    required property var configVm
    required property string presetTier
    required property var optionModel

    // Window properties
    // Titled window with a close box, like upstream ParamsDialog ("打印机设置"
    // + ✕). Without WindowTitleHint Windows drops the whole title bar, and
    // the ✕ needs WS_SYSMENU (WindowSystemMenuHint).
    flags: Qt.Window | Qt.WindowTitleHint | Qt.WindowSystemMenuHint | Qt.WindowCloseButtonHint
    modality: Qt.NonModal
    width: 736
    height: 593
    minimumWidth: 736
    minimumHeight: 593
    color: Theme.bgElevated

    // Title derived from presetTier
    title: {
        if (presetTier === "printer") return qsTr("打印机设置")
        if (presetTier === "filament") return qsTr("材料设置")
        if (presetTier === "print") return qsTr("工艺设置")
        return qsTr("Settings")
    }

    // Upstream TabPrinter::toggle_options firmware-retraction prompt
    // (Tab.cpp:6200-6222), asked from the printer settings window.
    Connections {
        target: root.configVm
        enabled: root.presetTier === "printer"
        function onFirmwareRetractionConflict() { firmwareRetractionDialog.open() }
    }

    // Internal state
    property string activeTab: ""
    // "Extruder 2" shows the Extruder page with extruder 2's values
    // (one page per extruder, Tab.cpp:5639-5645).
    readonly property string activePage: optionModel ? optionModel.basePageName(activeTab) : activeTab
    onActiveTabChanged: {
        var extruder = optionModel ? optionModel.extruderOfPage(activeTab) : -1
        if (extruder >= 0)
            optionModel.activeExtruder = extruder
    }
    property string searchText: ""
    property bool searchExpanded: false
    // App-wide settings visibility level (ConfigViewModel.viewMode, upstream
    // user_mode); the proxies filter rows whose def mode is above it.
    readonly property int viewMode: root.configVm ? root.configVm.viewMode : 0
    property bool closeAfterSaveAs: false
    property bool closeAfterUnsavedResolution: false
    // Settings-lifecycle fix: set while THIS window owns the ConfigViewModel
    // single-modal unsaved gate. Every release path funnels through
    // endUnsavedDialog() below (accepted / rejected / popup onClosed /
    // window teardown) so a popup that closes without firing accepted or
    // rejected can never wedge beginUnsavedDialog() shut for all three
    // windows — the deadlock that made dirty settings windows unclosable.
    property bool ownsUnsavedGate: false
    // Set only while a resolution-driven teardown (discard / transfer /
    // saved / Save-As-accepted) closes the window: onClosing must not
    // re-arm the dirty guard behind that close.
    property bool forceClosing: false
    // First-show cascade offset: the three windows would otherwise open at
    // the same position and stack pixel-for-pixel, so closing the front one
    // reveals an identical window underneath (reads as "cannot close").
    readonly property int cascadeIndex: presetTier === "printer" ? 0
                                        : presetTier === "filament" ? 1 : 2
    property bool cascadeApplied: false

    // Presentation-only labels; C++ remains the hierarchy and ordering authority.
    function processDisplayLabel(sourceKey) {
        var labels = {
            "Quality": qsTr("Quality"),
            "Strength": qsTr("Strength"),
            "Speed": qsTr("Speed"),
            "Support": qsTr("Support"),
            "Multimaterial": qsTr("Multimaterial"),
            "Others": qsTr("Others"),
            "Layer height": qsTr("Layer height"),
            "Line width": qsTr("Line width"),
            "Seam": qsTr("Seam"),
            "Precision": qsTr("Precision"),
            "Ironing": qsTr("Ironing"),
            "Wall generator": qsTr("Wall generator"),
            "Walls and surfaces": qsTr("Walls and surfaces"),
            "Bridging": qsTr("Bridging"),
            "Overhangs": qsTr("Overhangs"),
            "Walls": qsTr("Walls"),
            "Top/bottom shells": qsTr("Top/bottom shells"),
            "Infill": qsTr("Infill"),
            "Advanced": qsTr("Advanced"),
            "Initial layer speed": qsTr("Initial layer speed"),
            "Other layers speed": qsTr("Other layers speed"),
            "Overhang speed": qsTr("Overhang speed"),
            "Travel speed": qsTr("Travel speed"),
            "Acceleration": qsTr("Acceleration"),
            "Jerk(XY)": qsTr("Jerk(XY)"),
            "Raft": qsTr("Raft"),
            "Support filament": qsTr("Support filament"),
            "Tree supports": qsTr("Tree supports"),
            "Prime tower": qsTr("Prime tower"),
            "Filament for Features": qsTr("Filament for Features"),
            "Ooze prevention": qsTr("Ooze prevention"),
            "Flush options": qsTr("Flush options"),
            "Skirt": qsTr("Skirt"),
            "Brim": qsTr("Brim"),
            "Special mode": qsTr("Special mode"),
            "G-code output": qsTr("G-code output"),
            "Post-processing Scripts": qsTr("Post-processing Scripts"),
            "Notes": qsTr("Notes")
        }
        return labels[sourceKey] || (optionModel ? optionModel.hierarchyLabel(sourceKey) : sourceKey)
    }

    // Tab pages per tier, in upstream order: ConfigOptionModel carries the
    // TabPrint / TabFilament / TabPrinter page -> group -> option hierarchy
    // (Tab.cpp at the pin) for whichever tier the dialog shows.
    readonly property var tabPages: {
        // hiddenPages: the printer Motion ability page follows gcode_flavor
        // (build_unregular_pages).
        var hidden = optionModel ? optionModel.hiddenPages : []
        var extruders = optionModel ? optionModel.extruderCount : 1
        var pages = optionModel ? optionModel.processPageNames() : []
        return pages.map(function(page) {
            return { key: page, label: root.processDisplayLabel(page) }
        })
    }

    // Current preset names list per tier (v5.16 PSET2-05: decorated lists —
    // section separators + incompatibility gray-out suffixes; plain names
    // recover via configVm.plainPresetName).
    readonly property var presetNames: {
        if (presetTier === "printer") return configVm ? configVm.decoratedPrinterPresetNames : []
        if (presetTier === "filament") return configVm ? configVm.decoratedFilamentPresetNames : []
        if (presetTier === "print") return configVm ? configVm.decoratedPrintPresetNames : []
        return []
    }

    // Current preset name per tier
    readonly property string currentPreset: {
        if (presetTier === "printer") return configVm ? configVm.currentPrinterPreset : ""
        if (presetTier === "filament") return configVm ? configVm.currentFilamentPreset : ""
        if (presetTier === "print") return configVm ? configVm.currentPrintPreset : ""
        return ""
    }

    function presetIndexForName(name) {
        if (!configVm || !name) return -1
        for (let i = 0; i < presetNames.length; ++i) {
            if (configVm.plainPresetName(presetNames[i]) === name)
                return i
        }
        return -1
    }

    // Set default tab on first load
    Component.onCompleted: {
        if (tabPages.length > 0) activeTab = tabPages[0].key
    }
    // A page removed while shown falls back to the first page.
    onTabPagesChanged: {
        if (tabPages.length > 0 && tabPages.map(function(page) { return page.key }).indexOf(activeTab) < 0)
            activeTab = tabPages[0].key
    }

    // Per-tier dirty status (independent of the shared activePresetTier).
    readonly property bool tierDirty: !configVm ? false
        : presetTier === "printer" ? configVm.isPrinterPresetDirty
        : presetTier === "filament" ? configVm.isFilamentPresetDirty : configVm.isPrintPresetDirty

    function requestSaveAndMaybeClose(closeOnSuccess) {
        if (!configVm) return
        closeAfterSaveAs = closeOnSuccess
        saveAsDialog.requestSave()
    }

    // v5.16 (PSET2-03, audit-pinned name): acquire the viewmodel's
    // single-modal gate on behalf of THIS window and record ownership so
    // every later release path is a paired, idempotent call.
    function beginUnsavedDialog() {
        if (!root.configVm || !root.configVm.beginUnsavedDialog(root))
            return false
        root.ownsUnsavedGate = true
        return true
    }

    // Paired release (audit-pinned name): idempotent; safe to call from
    // accepted/rejected, the popup's onClosed and Component.onDestruction.
    function endUnsavedDialog() {
        if (!root.ownsUnsavedGate)
            return
        root.ownsUnsavedGate = false
        if (root.configVm)
            root.configVm.endUnsavedDialog()
    }

    function openUnsavedChangesGuard(closeOnResolve) {
        // v5.16 (PSET2-03): three SettingsDialog instances share this
        // configVm and all listen to pendingUnsavedChangesRequested; the
        // begin/endUnsavedDialog gate makes only the first listener open
        // its modal (upstream shows one UnsavedChangesDialog at a time).
        if (!root.beginUnsavedDialog()) {
            // The gate belongs to another settings window (or the sidebar):
            // surface the active dialog instead of silently swallowing the
            // close request — a refused ✕/Esc looked dead with zero
            // feedback while the guard sat behind another window.
            if (root.configVm && root.configVm.unsavedDialogActive) {
                let owner = root.configVm.unsavedDialogOwner
                if (owner && owner !== root
                        && typeof owner.surfaceUnsavedGuard === "function")
                    owner.surfaceUnsavedGuard()
            }
            return
        }
        closeAfterUnsavedResolution = closeOnResolve
        unsavedDialog.openDialog()
    }

    // Raise this window (the gate owner) so its open unsaved-changes dialog
    // becomes visible and takes the user's next click.
    function surfaceUnsavedGuard() {
        root.present()
    }

    // Tier to category index (0=print, 1=filament, 2=printer)
    readonly property int tierCategory: {
        if (presetTier === "printer") return 2
        if (presetTier === "filament") return 1
        return 0
    }

    // Preset selection changed
    function onPresetActivated(presetName) {
        if (!configVm) return
        // v5.16 (PSET2-05): presetName comes from the decorated display
        // list — normalize before dispatching.
        const plain = configVm.plainPresetName(presetName)
        if (presetTier === "printer") configVm.requestCurrentPrinterPreset(plain)
        else if (presetTier === "filament") configVm.requestCurrentFilamentPreset(plain)
        else if (presetTier === "print") configVm.requestCurrentPrintPreset(plain)
    }

    // Dirty-guarded close
    function attemptClose() {
        if (root.forceClosing) {
            root.close()
            return
        }
        if (root.tierDirty) {
            root.openUnsavedChangesGuard(true)
        } else {
            root.close()
        }
    }

    // Show function (non-modal dialog must raise + activate): `visible =
    // true` alone is a no-op when the window is already visible behind the
    // main window / another settings window and does not un-minimize it,
    // and requestActivate() alone does not raise a background NSWindow on
    // macOS — both halves of the "cannot reopen" report. present()
    // re-raises and re-activates on every call, so repeated sidebar clicks
    // always bring the dialog to the front.
    function present() {
        if (root.visibility === Window.Minimized)
            root.showNormal()
        if (!root.cascadeApplied) {
            root.cascadeApplied = true
            root.x += root.cascadeIndex * 28
            root.y += root.cascadeIndex * 28
        }
        root.visible = true
        root.raise()
        root.requestActivate()
    }

    // Compatibility entry point (main.qml dispatch pins call .show()).
    function show() {
        root.present()
    }

    // Close handler with dirty guard
    onClosing: function(close) {
        if (root.forceClosing)
            return // resolution-driven teardown: accept the close
        if (root.tierDirty) {
            close.accepted = false
            root.openUnsavedChangesGuard(true)
        }
    }

    // Release the gate if the window is torn down while its unsaved dialog
    // is open (Loader deactivation, engine teardown).
    Component.onDestruction: root.endUnsavedDialog()

    // A resolution-driven close left no force behind once the window is
    // hidden again: reset for any later user-initiated close.
    onVisibleChanged: {
        if (!visible)
            root.forceClosing = false
    }

    // Esc key handler. Disabled while any child dialog is open so Esc
    // resolves that child (each carries Popup.CloseOnEscape) instead of
    // attemptClose() re-arming the dirty guard behind it — the two
    // competing Escape paths closed the unsaved-changes dialog and
    // instantly reopened it, which reads as "Esc cannot close the window".
    Shortcut {
        sequence: "Escape"
        enabled: root.visible && !root.forceClosing
                 && !unsavedDialog.opened && !saveAsDialog.opened
                 && !createPresetDialog.opened && !comparePresetsDialog.opened
                 && !firmwareRetractionDialog.opened
                 && !deletePresetConfirm.opened
                 && !presetOverflowMenu.opened
        onActivated: root.attemptClose()
    }

    // Unsaved changes dialog instance (scoped to this dialog)
    UnsavedChangesDialog {
        id: unsavedDialog
        configVm: root.configVm
        presetTier: root.presetTier

        onAccepted: {
            if (unsavedDialog.action === "save") {
                root.requestSaveAndMaybeClose(root.closeAfterUnsavedResolution)
                root.closeAfterUnsavedResolution = false
            } else if (unsavedDialog.action === "discard") {
                if (root.configVm && root.configVm.hasPendingUnsavedChanges)
                    root.configVm.requestDiscardPendingChanges()
                else if (root.configVm)
                    root.configVm.revertPresetForTier(root.presetTier)
                if (root.closeAfterUnsavedResolution) {
                    // Bypass the dirty guard for this teardown: the user
                    // already resolved the unsaved-changes question, and a
                    // stale dirty read re-entering onClosing would trap the
                    // window with the gate still held.
                    root.forceClosing = true
                    root.close()
                }
                root.closeAfterUnsavedResolution = false
            } else if (unsavedDialog.action === "transfer") {
                // v5.16 (PSET2-03): move the checked keys onto the pending
                // target preset, then proceed with the pending switch.
                if (root.configVm)
                    root.configVm.transferPendingChanges(unsavedDialog.checkedKeys)
                if (root.closeAfterUnsavedResolution) {
                    root.forceClosing = true
                    root.close()
                }
                root.closeAfterUnsavedResolution = false
            }
            // v5.16 (PSET2-03): release the single-modal gate — for every
            // resolution, so a refused re-entry can never wedge it shut.
            root.endUnsavedDialog()
        }

        onRejected: {
            if (root.configVm) {
                root.configVm.requestCancelPendingChanges()
                root.endUnsavedDialog()
            }
            root.closeAfterUnsavedResolution = false
        }

        // Catch-all release: any close path that does not route through
        // accepted/rejected (the window hiding underneath the popup, parent
        // teardown) still releases the gate. Idempotent with both handlers
        // above.
        onClosed: root.endUnsavedDialog()
    }

    // SavePresetDialog instance (scoped to this dialog)
    SavePresetDialog {
        id: saveAsDialog
        objectName: "settingsSavePreset"
        configVm: root.configVm
        presetTier: root.presetTier
        onAccepted: {
            if (root.closeAfterSaveAs) {
                root.closeAfterSaveAs = false
                // Save-As resolved the dirty question: bypass the dirty
                // guard for this teardown (same rationale as the unsaved
                // dialog's resolution closes).
                root.forceClosing = true
                root.close()
            }
        }
        onSaveCancelled: {
            if (root.configVm && root.configVm.pendingUnsavedTier === root.presetTier)
                root.configVm.requestCancelPendingChanges()
            root.closeAfterSaveAs = false
        }
    }

    // Phase 147 (PSET-02): CreatePresetsDialog instance (scoped to this dialog).
    // Minimal source-truth port of upstream CreatePresetsDialog — scope selector +
    // inherits-from dropdown + name + create button. Opens via onCreatePresetRequired.
    CreatePresetsDialog {
        id: createPresetDialog
        objectName: "settingsCreatePreset"
        initialCategory: root.tierCategory
        configVm: root.configVm
        onAccepted: {
            // Refresh the preset list so the new entry appears; the viewmodel
            // emits stateChanged after createCustomPreset which re-evaluates the
            // Q_PROPERTYs bound above.
            root.closeAfterSaveAs = false
        }
    }

    // Phase 154 (CLOS-01): PresetDiffDialog instance (scoped to this dialog).
    // Minimal source-truth port of upstream UnsavedChangesDialog diff view mode
    // — side-by-side 3-column diff of two presets. Opens via
    // onComparePresetsRequired; consumes the existing
    // comparePresetsDetailed(A,B) primitive (Phase 149).
    PresetDiffDialog {
        id: comparePresetsDialog
        objectName: "settingsComparePresets"
        configVm: root.configVm
    }

    Connections {
        target: root.configVm
        function onSaveAsRequired() {
            if (root.visible && root.configVm && root.configVm.activePresetTier === root.presetTier)
                saveAsDialog.requestSave()
        }
        // Phase 147 (PSET-02): create-preset flow. Opens CreatePresetsDialog.
        function onCreatePresetRequired(tier) {
            if (root.visible && tier === root.presetTier)
                createPresetDialog.open()
        }
        // Phase 154 (CLOS-01): compare-presets flow. Opens PresetDiffDialog.
        function onComparePresetsRequired(tier) {
            if (root.visible && tier === root.presetTier)
                comparePresetsDialog.openForTier(tier)
        }
        function onPendingUnsavedChangesRequested() {
            if (root.visible && (!root.configVm || root.configVm.pendingUnsavedTier === root.presetTier))
                root.openUnsavedChangesGuard(false)
        }
    }

    // G7: overflow actions for the compact preset/action bar. The upstream top
    // bar keeps undo/undo-to-sys/save/search/mode (Tab.cpp:406-441) and comments
    // the compare button out (Tab.cpp:278); Save-As and Compare stay reachable
    // here without compressing the row.
    CxMenu {
        id: presetOverflowMenu

        CxMenuItem {
            objectName: "settingsSaveAsAction"
            text: qsTr("另存为")
            onTriggered: root.requestSaveAndMaybeClose(false)
        }
        CxMenuItem {
            // Phase 154 (CLOS-01): compare presets entry. Opens
            // PresetDiffDialog via ConfigViewModel.requestComparePresets
            // (emits comparePresetsRequired → Connections handler).
            text: qsTr("比较预设")
            objectName: "settingsCompareAction"
            enabled: root.configVm && root.presetNames && root.presetNames.length > 1
            onTriggered: {
                if (root.configVm)
                    root.configVm.requestComparePresets(root.presetTier)
            }
        }
    }

    // Removed dead deleteConfirmDialog/resetAllConfirmDialog: their openers
    // (Preset bar Delete/Reset All buttons) were removed in the compact-layout
    // refactor. Preset deletion goes through the sidebar's per-row "⋮" edit
    // menu (LeftSidebar, PSET2-07). There is no per-row reset control in
    // OptionRow; resetting is per-group via ConfigViewModel::resetGroup,
    // which currently has no settings-dialog button (upstream renders a
    // reset button per group header — wiring it is deferred).

    // Dialog layout (top to bottom)
    Rectangle {
        anchors.fill: parent
        color: Theme.bgElevated

        ColumnLayout {
            anchors.fill: parent
            spacing: Theme.spacingXS
            // 1. Preset and action bar (theme-consistent surface so icons and
            // combo box stay crisp in both Light Mode and Dark Mode).
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 44
                color: Theme.bgSurface

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: 1
                    color: Theme.separator
                }

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.spacingMD
                    anchors.rightMargin: Theme.spacingMD
                    spacing: Theme.spacingSM
                    // Upstream m_undo_btn left of the combo (Tab.cpp:397,
                    // :408): rolls every unsaved change back to the saved
                    // preset.
                    CxIconButton {
                        buttonSize: 28
                        iconSize: 15
                        cxStyle: CxIconButton.Style.Ghost
                        bareBorder: true
                        iconSource: "qrc:/qml/assets/icons/orca_undo.svg"
                        enabled: root.tierDirty
                        toolTipText: root.tierDirty
                                     ? qsTr("点击以将所有设置还原到最后一次保存的版本。")
                                     : qsTr("当前没有未保存的修改")
                        onClicked: {
                            if (root.configVm)
                                root.configVm.revertPresetForTier(root.presetTier)
                        }
                    }

                    // Preset selector
                    CxComboBox {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 350
                        model: root.presetNames
                        currentIndex: {
                            var idx = root.presetIndexForName(root.currentPreset)
                            return idx >= 0 ? idx : 0
                        }
                        onActivated: (i) => {
                            if (i >= 0 && i < root.presetNames.length)
                                root.onPresetActivated(root.presetNames[i])
                        }
                    }

                    CxIconButton {
                        buttonSize: 28
                        iconSize: 15
                        cxStyle: CxIconButton.Style.Ghost
                        bareBorder: true
                        iconSource: "qrc:/qml/assets/icons/plus.svg"
                        toolTipText: qsTr("新建预设")
                        objectName: "settingsCreateAction"
                        enabled: root.configVm !== null
                        onClicked: {
                            if (root.configVm)
                                root.configVm.requestCreatePreset(root.presetTier)
                        }
                    }

                    // Compact dirty marker.
                    Rectangle {
                        visible: root.tierDirty
                        Layout.preferredWidth: 8
                        Layout.preferredHeight: 8
                        radius: Theme.radiusSM
                        color: Theme.statusWarning
                        ToolTip.visible: dirtyHover.containsMouse
                        ToolTip.text: qsTr("预设已修改")
                        MouseArea {
                            id: dirtyHover
                            anchors.fill: parent
                            hoverEnabled: true
                            acceptedButtons: Qt.NoButton
                        }
                    }

                    // Compact compatibility marker.
                    Rectangle {
                        visible: root.configVm && !root.configVm.currentPresetCombinationValid
                        Layout.preferredWidth: 8
                        Layout.preferredHeight: 8
                        radius: Theme.radiusSM
                        color: Theme.statusError
                        ToolTip.visible: compatHover.containsMouse
                        ToolTip.text: root.configVm && root.configVm.currentPresetCompatibilityMessage
                                      ? root.configVm.currentPresetCompatibilityMessage
                                      : qsTr("预设不兼容")
                        MouseArea {
                            id: compatHover
                            anchors.fill: parent
                            hoverEnabled: true
                        }
                    }

                    CxIconButton {
                        buttonSize: 28
                        iconSize: 15
                        cxStyle: CxIconButton.Style.Ghost
                        bareBorder: true
                        iconSource: "qrc:/qml/assets/icons/orca_save.svg"
                        objectName: "settingsSaveAction"
                        selected: root.tierDirty
                        enabled: root.tierDirty
                        toolTipText: root.tierDirty ? qsTr("保存") : qsTr("当前预设已保存")
                        onClicked: root.requestSaveAndMaybeClose(false)
                    }

                    CxIconButton {
                        buttonSize: 28
                        iconSize: 15
                        cxStyle: CxIconButton.Style.Ghost
                        bareBorder: true
                        iconSource: "qrc:/qml/assets/icons/orca_preset_delete.svg"
                        visible: root.configVm && root.currentPreset !== ""
                                 && root.configVm.canDeletePreset(root.currentPreset)
                        toolTipText: qsTr("删除此预设")
                        onClicked: deletePresetConfirm.open()
                    }

                    CxIconButton {
                        buttonSize: 28
                        iconSize: 15
                        cxStyle: CxIconButton.Style.Ghost
                        bareBorder: true
                        iconSource: "qrc:/qml/assets/icons/dots.svg"
                        toolTipText: qsTr("更多操作")
                        onClicked: presetOverflowMenu.popup(this, 0, this.height)
                    }

                    CxIconButton {
                        buttonSize: 28
                        iconSize: 15
                        cxStyle: CxIconButton.Style.Ghost
                        bareBorder: true
                        iconSource: "qrc:/qml/assets/icons/editgcode_search.svg"
                        selected: root.searchExpanded || root.searchText.length > 0
                        toolTipText: qsTr("搜索")
                        onClicked: {
                            root.searchExpanded = !root.searchExpanded
                            if (!root.searchExpanded)
                                root.searchText = ""
                        }
                    }

                    CxTextField {
                        id: compactSearchField
                        visible: root.searchExpanded || root.searchText.length > 0
                        Layout.preferredWidth: visible ? 124 : 0
                        Layout.preferredHeight: 28
                        opacity: visible ? 1 : 0
                        placeholderText: qsTr("搜索")
                        text: root.searchText
                        onTextChanged: {
                            if (root.searchText !== text)
                                root.searchText = text
                        }
                    }

                    CxIconButton {
                        visible: root.presetTier !== "print"
                        buttonSize: 28
                        iconSize: 15
                        cxStyle: CxIconButton.Style.Ghost
                        bareBorder: true
                        iconSource: "qrc:/qml/assets/icons/orca_advanced.svg"
                        enabled: root.configVm && !root.configVm.developerMode
                        toolTipText: qsTr("循环切换设置可见性")
                        onClicked: root.configVm.cycleUserMode()
                    }
                    ModeSwitch {
                        visible: root.presetTier !== "print"
                        configVm: root.configVm
                        Layout.alignment: Qt.AlignVCenter
                    }
                }
            }

            // Upstream Tab variant switch (m_extruder_switch on Print/
            // Printer tabs, m_variant_combo on the Filament tab): picks the
            // (extruder x nozzle-volume type) column the variant rows below
            // show and edit. Hidden when a single column exists.
            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 36
                visible: root.optionModel && root.optionModel.variantSwitchVisible
                color: Theme.bgPanel

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.spacingMD
                    anchors.rightMargin: Theme.spacingMD
                    spacing: Theme.spacingSM
                    objectName: "variantSwitchRow"

                    Repeater {
                        model: root.optionModel ? root.optionModel.variantSwitchEntries : []

                        delegate: CxButton {
                            required property string modelData
                            required property int index
                            objectName: "variantSwitchButton"
                            text: modelData
                            cxStyle: root.optionModel && root.optionModel.variantSwitchIndex === index
                                     ? CxButton.Style.Primary : CxButton.Style.Secondary
                            onClicked: root.optionModel.variantSwitchIndex = index
                        }
                    }
                    Item { Layout.fillWidth: true }
                }
            }

            // 2. Process tab strip
            Rectangle {
                id: processTabStrip
                Layout.fillWidth: true
                Layout.preferredHeight: 38
                color: Theme.bgPanel

                TabBar {
                    id: processTabBar
                    anchors.fill: parent
                    spacing: Theme.spacingXS
                    background: Rectangle { color: Theme.bgPanel }
                    currentIndex: root.tabPages.length > 0
                                  ? Math.max(0, root.tabPages.map(function(page) { return page.key }).indexOf(root.activeTab))
                                  : 0
                    onCurrentIndexChanged: {
                        if (currentIndex >= 0 && currentIndex < root.tabPages.length)
                            root.activeTab = root.tabPages[currentIndex].key
                    }

                    Repeater {
                        model: root.tabPages

                        delegate: TabButton {
                            id: processTab
                            required property var modelData
                            required property int index
                            readonly property string pageKey: modelData.key
                            // G-12: size from the outer strip, not the
                            // TabBar itself -- referencing processTabBar.width
                            // closed a binding loop (implicitWidth aggregates
                            // the child buttons).
                            width: processTabStrip.width > 0
                                   ? (processTabStrip.width - processTabBar.spacing * (processTabBar.count - 1))
                                     / processTabBar.count
                                   : 0
                            height: 38
                            text: modelData.label
                            focusPolicy: Qt.StrongFocus
                            Accessible.name: processTab.text
                            Accessible.role: Accessible.PageTab
                            Accessible.focusable: true
                            Accessible.selected: root.activeTab === processTab.pageKey
                            Accessible.description: qsTr("%1 of %2").arg(index + 1).arg(processTabBar.count)

                            contentItem: Text {
                                text: processTab.text
                                // G4: active tab label is white (R12); the accent
                                // stays on the 2px underline below.
                                color: root.activeTab === processTab.pageKey ? Theme.textPrimary : Theme.textSecondary
                                font.pixelSize: root.activeTab === processTab.pageKey ? Theme.fontSizeMD : Theme.fontSizeSM
                                font.weight: root.activeTab === processTab.pageKey ? Font.DemiBold : Font.Normal
                                elide: Text.ElideRight
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                                maximumLineCount: 1
                            }

                            background: Rectangle {
                                color: processTab.hovered ? Theme.bgHover : "transparent"
                                border.width: processTab.activeFocus ? 1 : 0
                                border.color: Theme.borderFocus

                                Rectangle {
                                    anchors.bottom: parent.bottom
                                    width: parent.width
                                    height: 2
                                    color: root.activeTab === processTab.pageKey ? Theme.accent : "transparent"
                                }
                            }

                            onClicked: root.activeTab = pageKey

                            Keys.onPressed: function(event) {
                                var targetIndex = index
                                if (event.key === Qt.Key_Left) {
                                    targetIndex = Math.max(0, index - 1)
                                } else if (event.key === Qt.Key_Right) {
                                    targetIndex = Math.min(processTabBar.count - 1, index + 1)
                                } else if (event.key === Qt.Key_Home) {
                                    targetIndex = 0
                                } else if (event.key === Qt.Key_End) {
                                    targetIndex = processTabBar.count - 1
                                } else if (event.key !== Qt.Key_Return
                                           && event.key !== Qt.Key_Enter
                                           && event.key !== Qt.Key_Space) {
                                    return
                                }

                                processTabBar.currentIndex = targetIndex
                                var targetTab = processTabBar.itemAt(targetIndex)
                                if (targetTab)
                                    targetTab.forceActiveFocus()
                                event.accepted = true
                            }
                        }
                    }
                }
            }

            // 3. Main content area
            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: Theme.spacingXS
                // Option editing area
                Rectangle {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    color: Theme.bgBase

                    // G6: styled scroll chrome comes from CxScrollView (U01 token
                    // values); the bare ScrollBar.vertical overrides are gone.
                    CxScrollView {
                        anchors.fill: parent
                        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                        ListView {
                            id: processOptionListComponent
                            anchors.fill: parent
                            clip: true
                            model: root.optionModel && root.activeTab !== ""
                                   ? root.optionModel.processGroupsForPage(root.activePage) : []
                            // C++-side projection count: search + page filter plus
                            // (page, group) process-manifest membership — exactly
                            // the rows the per-group proxies below accept.
                            readonly property bool hasProjectedRows:
                                root.optionModel
                                ? root.optionModel.processProjectedRowCountForMode(
                                      root.activePage, root.searchText, root.viewMode) > 0
                                : false
                            readonly property int expertRowCount:
                                root.optionModel
                                ? root.optionModel.processProjectedRowCountForMode(
                                      root.activePage, root.searchText, 2)
                                : 0
                            readonly property int advancedRowCount:
                                root.optionModel
                                ? root.optionModel.processProjectedRowCountForMode(
                                      root.activePage, root.searchText, 1)
                                : 0
                            // G3: R11 row rhythm — 30px rows touch (pitch 30, was 34+4=38).
                            spacing: 0

                            ColumnLayout {
                                anchors.centerIn: parent
                                spacing: Theme.spacingMD
                                visible: !processOptionListComponent.hasProjectedRows

                                readonly property bool hiddenBySimpleMode:
                                    root.searchText.length === 0
                                    && root.viewMode < 2
                                    && processOptionListComponent.expertRowCount > 0

                                Text {
                                    Layout.alignment: Qt.AlignHCenter
                                    text: parent.hiddenBySimpleMode
                                          ? qsTr("当前为「%1」模式，此页签包含 %2 个高级/专家选项")
                                                .arg(root.viewMode === 0 ? qsTr("简单") : qsTr("高级"))
                                                .arg(processOptionListComponent.expertRowCount)
                                          : (root.searchText.length > 0 ? qsTr("无匹配选项") : qsTr("无选项"))
                                    color: Theme.textSecondary
                                    font.pixelSize: Theme.fontSizeMD
                                }

                                CxButton {
                                    Layout.alignment: Qt.AlignHCenter
                                    visible: parent.hiddenBySimpleMode && !!root.configVm
                                    text: processOptionListComponent.advancedRowCount > 0 && root.viewMode < 1
                                          ? qsTr("切换到高级模式")
                                          : qsTr("切换到专家模式")
                                    cxStyle: CxButton.Style.Primary
                                    onClicked: {
                                        if (!root.configVm)
                                            return
                                        const target = (processOptionListComponent.advancedRowCount > 0 && root.viewMode < 1) ? 1 : 2
                                        root.configVm.userMode = target
                                    }
                                }
                            }

                            delegate: Item {
                                id: processGroupDelegate
                                required property var modelData
                                required property int index
                                readonly property string groupName: modelData

                                // Per-group filtered + upstream-manifest-ordered
                                // projection over the option model. count hides
                                // empty groups and drives the inner Repeater.
                                readonly property ConfigOptionFilterProxy groupRows: ConfigOptionFilterProxy {
                                    sourceModel: root.optionModel
                                    page: root.activePage
                                    group: processGroupDelegate.groupName
                                    searchText: root.searchText
                                    viewMode: root.viewMode
                                    upstreamProcessOrder: true
                                }

                                visible: groupRows.count > 0
                                width: processOptionListComponent.width
                                height: visible ? processGroupColumn.implicitHeight : 0

                                Column {
                                    id: processGroupColumn
                                    width: parent.width
                                    // G3: R11 — keep the 30px row pitch inside process
                                    // groups too (the 28px header block carries the
                                    // group separation).
                                    spacing: 0

                                    // Upstream OptionsGroup title (StaticLine.cpp):
                                    // 18px group icon + bold title + rule to the
                                    // right edge.
                                    Item {
                                        width: parent.width
                                        height: 28

                                        RowLayout {
                                            anchors.fill: parent
                                            anchors.leftMargin: Theme.spacingMD
                                            anchors.rightMargin: Theme.spacingMD
                                            spacing: Theme.spacingXS

                                            Image {
                                                readonly property string iconName: root.optionModel
                                                    ? root.optionModel.groupIconName(processGroupDelegate.groupName) : ""
                                                visible: iconName !== ""
                                                source: iconName !== "" ? "qrc:/qml/assets/icons/" + iconName + ".svg" : ""
                                                Layout.preferredWidth: 18
                                                Layout.preferredHeight: 18
                                                sourceSize: Qt.size(18, 18)
                                                fillMode: Image.PreserveAspectFit
                                            }

                                            Text {
                                                text: root.processDisplayLabel(processGroupDelegate.groupName)
                                                color: Theme.textPrimary
                                                font.pixelSize: Theme.fontSizeMD
                                                font.bold: true
                                                elide: Text.ElideRight
                                                Layout.alignment: Qt.AlignVCenter
                                            }

                                            Rectangle {
                                                Layout.fillWidth: true
                                                Layout.preferredHeight: 1
                                                Layout.alignment: Qt.AlignVCenter
                                                color: Theme.borderSubtle
                                            }
                                        }
                                    }

                                    Repeater {
                                        model: processGroupDelegate.groupRows

                                        // Wrapper delegate (same pattern as
                                        // optDelegate below): OptionRow declares
                                        // required properties, so the Repeater can
                                        // no longer inject modelData/index as
                                        // context roles -- unqualified references
                                        // here resolved to the outer group
                                        // delegate's scope instead (a QString for
                                        // index -> "Unable to assign QString to
                                        // int" on every row).
                                        delegate: Item {
                                            id: processOptionDelegate
                                            required property int index
                                            required property int optIdx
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
                                            required property int optOverride
                                            required property bool optOverrideEnabled
                                            required property var optInheritedValue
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

                                            width: processGroupColumn.width
                                            height: processOptRow.totalHeight

                                            OptionRow {
                                                id: processOptRow
                                                anchors.left: parent.left
                                                anchors.right: parent.right
                                                optionModel: root.optionModel
                                                configVm: root.configVm
                                                optIdx: processOptionDelegate.optIdx
                                                rowIndex: processOptionDelegate.index
                                                searchText: root.searchText
                                                showGroupHeader: false
                                                oGroup: processGroupDelegate.groupName
                                                compact: true
                                                compactLabelWidth: 210
                                                compactFieldWidth: 119
                                                compactEnumWidth: 190
                                                valueSource: processOptionDelegate.valueSource
                                                oType: processOptionDelegate.optType
                                                oKey: processOptionDelegate.optKey
                                                oLabel: processOptionDelegate.optLineHead !== "" ? processOptionDelegate.optLineLabel : processOptionDelegate.displayLabel
                                                lineHead: processOptionDelegate.optLineHead
                                                lineViewMode: root.viewMode
                                                // Override off: show the inherited value.
                                                oVal: processOptionDelegate.optOverride === 2
                                                      ? processOptionDelegate.optInheritedValue
                                                      : processOptionDelegate.optValue
                                                oOverride: processOptionDelegate.optOverride
                                                oOverrideEnabled: processOptionDelegate.optOverrideEnabled
                                                oMin: processOptionDelegate.optMin
                                                oMax: processOptionDelegate.optMax
                                                oStep: processOptionDelegate.optStep
                                                oRO: processOptionDelegate.optReadonly
                                                oEnabled: processOptionDelegate.optEnabled
                                                oMultiline: processOptionDelegate.optMultiline
                                                oDirty: processOptionDelegate.optDirty
                                                oTip: processOptionDelegate.optTooltip
                                                oUnit: processOptionDelegate.optUnit
                                                oSidetext: processOptionDelegate.optSidetext
                                                oNullable: processOptionDelegate.optNullable
                                                oIsVector: processOptionDelegate.optIsVector
                                                oEnumLabels: processOptionDelegate.optEnumLabels
                                                oEnumValues: processOptionDelegate.optEnumValues
                                                oEnumColors: processOptionDelegate.optEnumColors
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }

                }
            }

            // END-OF-OPTION-LIST. No footer row — RE-VERIFIED against Orca
            // 2.5.0 Tab.cpp (40ecc66f): only top-bar save/cross/search/revert
            // buttons exist; there is no bottom Save/Discard/Close row. The
            // QmlUiAuditTests contract (no bottom action row) is correct per
            // upstream truth (Orca 2.5.0 Tab.cpp has only the top-bar save /
            // revert buttons); saving stays on the preset-row save icon and
            // the dirty-gated onClosing UnsavedChangesDialog.
        }
    }

    // Declared last: the unsaved-changes dialog keeps the first
    // accept/reject handlers in this file (source audit order).
    ConfirmDialog {
        id: firmwareRetractionDialog
        dialogTitle: qsTr("固件回抽")
        message: qsTr("使用固件回抽模式时，“擦拭前回抽”选项只能为 100%。\n\n是否将其设置为 100% 以启用固件回抽？")
        confirmText: qsTr("是")
        cancelText: qsTr("否")
        destructive: false
        onAccepted: if (root.configVm) root.configVm.resolveFirmwareRetractionConflict(true)
        onRejected: if (root.configVm) root.configVm.resolveFirmwareRetractionConflict(false)
    }

    // Tab::delete_preset confirmation ("%1% Preset" / "Are you sure you
    // want to delete the selected preset?").
    ConfirmDialog {
        id: deletePresetConfirm
        dialogTitle: qsTr("删除预设")
        message: qsTr("确定要删除所选预设吗？")
        confirmText: qsTr("删除")
        onAccepted: {
            if (!root.configVm)
                return
            var category = root.presetTier === "printer" ? 2 : root.presetTier === "filament" ? 1 : 0
            root.configVm.deletePreset(category, root.currentPreset)
        }
    }
}
