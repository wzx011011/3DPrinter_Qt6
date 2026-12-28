import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Controls.impl as ControlsImpl
import QtQuick.Layouts
import OWzx

// Upstream reference:
//   CalibrationPanel (CalibrationPanel.hpp/cpp) - left tab panel with tabbook
//   CalibrationWizard (CalibrationWizard.hpp/cpp) - wizard page chain: Start -> Preset -> Cali -> Save
//   CalibrationDialog (Calibration.hpp/cpp) - hardware calibration dialog with step checkboxes
//   CalibMode enum: Calib_PA_Line, Calib_Flow_Rate, Calib_Vol_speed_Tower, Calib_Temp_Tower, etc.
//
// This page merges the CalibrationPanel tab-based layout with the CalibrationDialog
// hardware calibration step selection, driven by CalibrationService/CalibrationViewModel.

Item {
    id: root
    required property var calibrationVm
    readonly property url calibrationIcon: "qrc:/qml/assets/icons/settings.svg"
    // Q11-⑥: machine-scoped preset source (ConfigViewModel exposes the
    // PresetService compatibility-filtered lists for the active printer).
    readonly property var configVm: (typeof Backend !== "undefined" && Backend)
                                    ? Backend.configViewModel : null
    property var _calibItems: []
    property var _totalSteps: 0
    property string activeFilter: "all"

    Component.onCompleted: {
        reloadCalibItems()
        reloadSteps()
    }

    function reloadCalibItems() {
        var arr = []
        var n = calibrationVm.calibItemCount()
        for (let i = 0; i < n; ++i) {
            let category = calibrationVm.calibItemCategory(i)
            if (activeFilter !== "all" && category !== activeFilter)
                continue
            arr.push({
                         sourceIndex: i,
                         category: category,
                         id: calibrationVm.calibItemId(i),
                         name: calibrationVm.calibItemName(i),
                         desc: calibrationVm.calibItemDesc(i),
                         status: calibrationVm.calibItemStatus(i),
                         implemented: calibrationVm.calibItemImplemented(i),
                         startable: calibrationVm.calibItemStartable(i),
                         unavailableReason: calibrationVm.calibItemUnavailableReason(i)
                      })
        }
        _calibItems = arr
    }

    onActiveFilterChanged: reloadCalibItems()

    // Result fields use the same ungrouped decimal notation as CalibrationDialog.
    function resultNumber(text, locale) {
        if (locale.groupSeparator && text.includes(locale.groupSeparator))
            return NaN
        try {
            return Number.fromLocaleString(locale, text)
        } catch (error) {
            return NaN
        }
    }

    component ResultSpinBox: CxSpinBox {
        id: spin
        required property int decimals
        readonly property int factor: Math.pow(10, decimals)
        readonly property real realValue: value / factor
        editable: true
        validator: DoubleValidator {
            locale: spin.locale.name
            bottom: spin.from / spin.factor
            top: spin.to / spin.factor
            decimals: spin.decimals
            notation: DoubleValidator.StandardNotation
        }
        textFromValue: function(v, locale) {
            return (v / spin.factor).toLocaleString(locale, "f", spin.decimals)
        }
        valueFromText: function(text, locale) {
            const parsed = root.resultNumber(text, locale)
            const scaled = Math.round(parsed * spin.factor)
            return isFinite(parsed) && scaled >= spin.from && scaled <= spin.to ? scaled : spin.value
        }
    }

    function adjustPrimaryValue(delta) {
        var current = isFlowRateCalibration ? calibrationVm.currentFlowRate : calibrationVm.currentKValue
        // Bounds ride the VM per selected mode (flow ratio 0.5-1.5, PA K 0-1).
        var adjusted = Math.max(calibrationVm.primaryValueMin, Math.min(calibrationVm.primaryValueMax, current + delta))
        if (isFlowRateCalibration)
            calibrationVm.currentFlowRate = adjusted
        else
            calibrationVm.currentKValue = adjusted
    }

    function adjustNozzleDiameter(delta) {
        calibrationVm.currentNValue = Math.max(calibrationVm.nozzleValueMin, Math.min(calibrationVm.nozzleValueMax, calibrationVm.currentNValue + delta))
    }

    function reloadSteps() {
        var arr = []
        var n = calibrationVm.stepCount()
        for (let i = 0; i < n; ++i)
            arr.push({
                         title: calibrationVm.stepTitle(i),
                         desc: calibrationVm.stepDesc(i),
                         state: calibrationVm.stepState(i)
                     })
        _stepsArr = arr
        _totalSteps = n
    }

    property var _stepsArr: []
    readonly property bool isToleranceTest: calibrationVm.selectedIndex >= 0
                                            && calibrationVm.calibItemId(calibrationVm.selectedIndex) === "tolerance_test"
    property bool isFlowRateCalibration: calibrationVm.selectedIndex >= 0
                                         && calibrationVm.calibItemId(calibrationVm.selectedIndex) === "flow_rate"

    readonly property bool paResult: calibrationVm.hasCalibrationResult
                                     && calibrationVm.filamentPresetSaveSupported && !isFlowRateCalibration
    // While editing, don't save a previously confirmed value behind incomplete text.
    readonly property bool resultReady: calibrationVm.calibrationResultSavable
                                        && (!paResult || kSpinBox.matchesCurrentK)

    Connections {
        target: root.calibrationVm
        function onCatalogChanged() { root.reloadCalibItems() }
        function onSelectionChanged() { root.reloadSteps() }
        function onStatusChanged() { root.reloadCalibItems(); root.reloadSteps() }
        function onStepChanged() { root.reloadSteps() }
        function onCalibrationParamsChanged() { root.reloadSteps() }
    }

    CalibrationDialog {
        id: calibDlg
        calibrationVm: root.calibrationVm
    }

    // WP2: the printer-preset Save-as flow. requestSavePresetForTier("printer")
    // routes a read-only target to saveAsRequired; the lazy settings dialogs
    // are not alive on the calibration page, so the save step hosts its own
    // printer-tier SavePresetDialog (upstream wizard save flow).
    SavePresetDialog {
        id: printerSaveAsDialog
        configVm: root.configVm
        presetTier: "printer"
    }

    Connections {
        target: root.configVm
        function onSaveAsRequired() {
            if (root.configVm && root.configVm.activePresetTier === "printer")
                printerSaveAsDialog.open()
        }
    }

    CaliHistoryDialog {
        id: historyDlg
        calibrationVm: root.calibrationVm
    }

    // Q11 (校准页细节): Reset Parameters wipes the calibration result the
    // user just produced — route it through the shared destructive-action
    // confirm instead of firing immediately.
    ConfirmDialog {
        id: resetParamsConfirm
        dialogTitle: qsTr("重置参数")
        message: qsTr("确定要重置当前校准参数（K 值 / Flow 比率 / N 值）吗？已获得的校准结果将被丢弃。")
        confirmText: qsTr("重置")
        onAccepted: root.calibrationVm.resetParameters()
    }

    // Pill button matching the upstream CaliPageButton geometry: 24DIP high,
    // corner radius 12, Body_13 font (CalibrationWizardPage.cpp:257-259).
    // kind 0 = green bg + white text (Start/Next/Calibrate/Finish,
    // CalibrationWizardPage.cpp:154-157/:238-251), kind 1 = white bg + dark
    // text (Prev/Recalibration, :159-162/:232-237), kind 2 = error bg (the
    // existing Qt6 cancel action, kept in pill form).
    component CaliPillButton: Rectangle {
        id: pillRoot
        signal activated()
        property int kind: 0
        property string label: ""
        implicitWidth: Math.max(64, pillLabel.implicitWidth + 24)
        implicitHeight: 24
        Layout.minimumWidth: implicitWidth
        radius: Theme.radiusXL
        opacity: enabled ? 1.0 : 0.45

        color: {
            const h = pillMA.containsMouse
            const p = pillMA.pressed
            if (kind === 1) {
                // Upstream white pill: Normal #FFFFFF, Hovered #EEEEEE,
                // Pressed #CECECE (CalibrationWizardPage.cpp:159-162)
                if (p) return Theme.caliCardTextDim
                if (h) return Theme.caliCardText
                return Theme.asmCardBgAlt
            }
            if (kind === 2) {
                if (p) return Theme.statusErrorPressed
                if (h) return Theme.statusErrorDark
                return Theme.statusError
            }
            // Upstream green pill: Normal #009688, Hovered #26A69A,
            // Pressed #00897B (CalibrationWizardPage.cpp:154-157) mapped to
            // the Theme accent family
            if (p) return Theme.accentDark
            if (h) return Theme.accentLight
            return Theme.accent
        }

        // Upstream white-pill border Enabled (38,46,48)
        // (CalibrationWizardPage.cpp:167-168); green pill border equals its bg.
        border.color: kind === 1 ? Theme.caliCardBg : "transparent"
        border.width: kind === 1 ? 1 : 0

        Text {
            id: pillLabel
            anchors.centerIn: parent
            text: pillRoot.label
            // Upstream white-pill text Enabled (38,46,48)
            // (CalibrationWizardPage.cpp:173-174)
            color: pillRoot.kind === 1 ? Theme.caliCardBg : Theme.textOnAccent
            font.pixelSize: Theme.fontSize13
        }

        MouseArea {
            id: pillMA
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: pillRoot.activated()
        }
    }

    // Background
    Rectangle { anchors.fill: parent; color: Theme.bgBase }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // Header bar (aligned with upstream CalibrationPanel's SideTools + Tabbook layout)
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 44
            color: Theme.bgSurface

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Theme.spacingXL
                anchors.rightMargin: Theme.spacingXL
                spacing: Theme.spacingLG

                Text {
                    text: qsTr("Calibration Center")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeXL
                    font.bold: true
                }

                Item { Layout.fillWidth: true }

                // History button (对齐上游 FlowCalibHeaderView)
                Rectangle {
                    Layout.preferredHeight: 28
                    Layout.preferredWidth: historyBtnRow.implicitWidth + 20
                    radius: Theme.radiusSM
                    color: historyBtnHov.hovered ? Theme.bgHover : "transparent"
                    border.color: Theme.borderSubtle
                    border.width: 1

                    Row {
                        id: historyBtnRow
                        anchors.centerIn: parent
                        spacing: 6
                        ControlsImpl.IconImage {
                            anchors.verticalCenter: parent.verticalCenter
                            width: Theme.fontSizeXL
                            height: width
                            source: "qrc:/qml/assets/icons/print-time.svg"
                            color: Theme.textSecondary
                        }
                        Text {
                            text: qsTr("历史记录")
                            color: Theme.textSecondary
                            font.pixelSize: Theme.fontSizeSM
                            anchors.verticalCenter: parent.verticalCenter
                        }
                    }

                    HoverHandler { id: historyBtnHov }
                    TapHandler {
                        onTapped: historyDlg.open()
                    }
                }

                // Category filter pills.
                // UI-review fix (2026-12-19): this item previously set
                // Layout.fillWidth AFTER a Layout.fillWidth spacer, so the
                // header's free space was split ~50/50 and the pills floated
                // mid-header instead of hugging the right edge (matches the
                // historical paPattern screenshot). Content-sized now: the
                // spacer takes ALL free space and the pills sit right.
                Item {
                    id: catFilterRow
                    implicitWidth: filterPillsRow.implicitWidth
                    Layout.preferredHeight: 26

                    Row {
                        id: filterPillsRow
                        anchors.verticalCenter: parent.verticalCenter
                        spacing: Theme.spacingSM

                        Repeater {
                            model: [
                                { label: qsTr("All"), cat: "all" },
                                { label: qsTr("Slice Calibration"), cat: "slice" },
                                { label: qsTr("Hardware Calibration"), cat: "hardware" }
                            ]
                            Rectangle {
                                id: categoryRow
                                required property var modelData
                                height: 26
                                width: catLbl.implicitWidth + 20
                                radius: Theme.radiusXL
                                color: root.activeFilter === modelData.cat ? Theme.accent : "transparent"
                                border.color: root.activeFilter === modelData.cat ? Theme.accent : Theme.borderSubtle
                                border.width: 1

                                Text {
                                    id: catLbl
                                    anchors.centerIn: parent
                                    text: categoryRow.modelData.label
                                    color: root.activeFilter === categoryRow.modelData.cat ? Theme.textOnAccent : Theme.textTertiary
                                    font.pixelSize: Theme.fontSizeSM
                                }

                                TapHandler {
                                    onTapped: root.activeFilter = categoryRow.modelData.cat
                                }
                            }
                        }
                    }
                }
            }
        }

        // Separator
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 1
            color: Theme.borderSubtle
        }

        // Main content: left sidebar + right detail
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // === Left sidebar: Calibration type list (aligned with upstream Tabbook tabs) ===
            Rectangle {
                Layout.preferredWidth: 260
                Layout.minimumWidth: 230
                Layout.fillHeight: true
                color: Theme.bgSurface

                Column {
                    anchors.fill: parent
                    spacing: 0

                    // Slice calibration section header
                    Rectangle {
                        width: parent.width
                        height: 28
                        color: Theme.bgPanel

                        Text {
                            anchors.left: parent.left
                            anchors.leftMargin: Theme.spacingLG
                            anchors.verticalCenter: parent.verticalCenter
                            text: root.activeFilter === "hardware"
                                  ? qsTr("HARDWARE CALIBRATION") : qsTr("SLICE CALIBRATION")
                            color: Theme.textSecondary
                            font.pixelSize: Theme.fontSizeXS
                            font.bold: true
                            font.letterSpacing: 1
                        }
                    }

                    ScrollView {
                        width: parent.width
                        id: calibrationScroll
                        height: Math.max(0, parent.height - y)
                        contentWidth: availableWidth
                        clip: true
                        ScrollBar.vertical.policy: _sliceRepeater.count > 3 ? ScrollBar.AsNeeded : ScrollBar.AlwaysOff

                        Column {
                            width: calibrationScroll.availableWidth
                            spacing: Theme.spacingXXS

                            Repeater {
                                id: _sliceRepeater
                                model: root._calibItems

                                delegate: Rectangle {
                                    id: calibRow
                                    required property var modelData
                                    width: parent.width - 8
                                    x: 4
                                    // UI-review fix (2026-12-19): the row height
                                    // used to be a hard 52/66 while the
                                    // description/reason lines were fixed-width —
                                    // long German/French reasons wrapped past the
                                    // row edge. Height now follows the wrapped
                                    // text column (52/66 stay as the minimums).
                                    height: Math.max(modelData.startable ? 52 : 66,
                                                     calibTextCol.implicitHeight + 24)
                                    radius: Theme.radiusMD
                                    color: {
                                        if (root.calibrationVm.selectedIndex === modelData.sourceIndex)
                                            return Theme.bgElevated
                                        if (itemHov.hovered)
                                            return Theme.bgHover
                                        return "transparent"
                                    }
                                    border.color: root.calibrationVm.selectedIndex === modelData.sourceIndex ? Theme.accent : "transparent"
                                    border.width: 1

                                    // Status indicator dot
                                    property color statusColor: {
                                        if (modelData.status === 1) return Theme.statusInfo    // InProgress
                                        if (modelData.status === 2) return Theme.statusSuccess  // Completed
                                        if (modelData.status === 3) return Theme.statusError    // Failed
                                        if (!modelData.startable) return Theme.statusWarning
                                        return Theme.textDisabled                            // NotStarted
                                    }

                                    // R1B-23: the dot anchors to the row edge
                                    // instead of consuming Row-layout space —
                                    // the old in-Row placement shifted the
                                    // icon/text of every status-bearing row
                                    // sideways vs. the plain rows, and its
                                    // color binding walked one parent too far
                                    // (parent.parent.parent = the Column, whose
                                    // undefined statusColor left the dot at the
                                    // Rectangle default white — invisible on
                                    // the light surface, a floating white speck
                                    // in dark).
                                    Rectangle {
                                        width: 6
                                        height: 6
                                        radius: Theme.radiusSM
                                        anchors.left: parent.left
                                        anchors.leftMargin: Theme.spacingXXS
                                        anchors.verticalCenter: parent.verticalCenter
                                        color: calibRow.statusColor
                                        visible: calibRow.modelData.status !== 0 || !calibRow.modelData.startable
                                    }

                                    Row {
                                        anchors.verticalCenter: parent.verticalCenter
                                        anchors.left: parent.left
                                        anchors.leftMargin: Theme.spacingLG
                                        spacing: Theme.spacingMD

                                        ControlsImpl.IconImage {
                                            id: calibIcon
                                            anchors.verticalCenter: parent.verticalCenter
                                            width: Theme.fontSizeMD
                                            height: width
                                            source: root.calibrationIcon
                                            color: calibRow.modelData.startable ? Theme.textSecondary : Theme.textDisabled
                                        }

                                        Column {
                                            id: calibTextCol
                                            spacing: Theme.spacingXXS
                                            anchors.verticalCenter: parent.verticalCenter
                                            // UI-review fix (2026-12-19): text
                                            // lines wrap inside the row instead
                                            // of clipping at a hardcoded 190px.
                                            readonly property real textMaxWidth:
                                                calibRow.width - Theme.spacingLG
                                                - Theme.spacingMD - calibIcon.width
                                                - Theme.spacingMD - Theme.spacingMD
                                            Text {
                                                width: calibTextCol.textMaxWidth
                                                wrapMode: Text.Wrap
                                                text: calibRow.modelData.name
                                                color: calibRow.modelData.startable ? Theme.textPrimary : Theme.textDisabled
                                                font.pixelSize: Theme.fontSizeMD
                                            }
                                            Text {
                                                text: calibRow.modelData.desc || ""
                                                color: Theme.textSecondary
                                                font.pixelSize: Theme.fontSizeXS
                                                width: calibTextCol.textMaxWidth
                                                wrapMode: Text.Wrap
                                            }
                                            Text {
                                                text: calibRow.modelData.unavailableReason || ""
                                                color: Theme.statusWarning
                                                font.pixelSize: Theme.fontSizeXS
                                                visible: !calibRow.modelData.startable && calibRow.modelData.unavailableReason !== ""
                                                width: calibTextCol.textMaxWidth
                                                wrapMode: Text.Wrap
                                            }
                                        }
                                    }

                                    HoverHandler { id: itemHov }
                                    TapHandler {
                                        onTapped: {
                                            root.calibrationVm.selectItem(calibRow.modelData.sourceIndex)
                                            root.reloadSteps()
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Vertical separator
            Rectangle {
                Layout.preferredWidth: 1
                Layout.fillHeight: true
                color: Theme.borderSubtle
            }

            // === Right detail area ===
            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                color: Theme.bgBase

                // Empty state
                // Phase 172 (P2): shared empty-state component (also
                // localizes the former hardcoded English copy).
                Column {
                    anchors.centerIn: parent
                    visible: root.calibrationVm.selectedIndex < 0
                    width: 300
                    spacing: Theme.spacingMD

                    ControlsImpl.IconImage {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: Theme.fontSizeDisplayXL
                        height: width
                        source: root.calibrationIcon
                        color: Theme.textDisabled
                    }
                    CxEmptyState {
                        width: parent.width
                        title: qsTr("从左侧选择一个校准类型")
                    }
                }

                // Selected calibration detail
                ColumnLayout {
                    visible: root.calibrationVm.selectedIndex >= 0
                    anchors.fill: parent
                    anchors.margins: Theme.spacingXXL
                    spacing: Theme.spacingLG

                    // Title row with status badge
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.spacingMD

                        Text {
                            text: root.calibrationVm.selectedTitle
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeXXL
                            font.bold: true
                        }

                        // Status badge
                        Rectangle {
                            visible: root.calibrationVm.selectedStatus > 0
                            Layout.preferredHeight: 22
                            Layout.preferredWidth: statusLbl.implicitWidth + 16
                            radius: Theme.radiusXL
                            color: {
                                if (root.calibrationVm.selectedStatus === 1) return Theme.tint(Theme.caliInfoBlue, 0.15)
                                if (root.calibrationVm.selectedStatus === 2) return Theme.tint(Theme.borderFocus, 0.15)
                                if (root.calibrationVm.selectedStatus === 3) return Theme.tint(Theme.markerRed, 0.15)
                                return "transparent"
                            }

                            Text {
                                id: statusLbl
                                anchors.centerIn: parent
                                text: {
                                    var s = root.calibrationVm.selectedStatus
                                    if (s === 1) return qsTr("In Progress")
                                    if (s === 2) return qsTr("Completed")
                                    if (s === 3) return qsTr("Failed")
                                    return ""
                                }
                                color: {
                                    var s = root.calibrationVm.selectedStatus
                                    if (s === 1) return Theme.statusInfo
                                    if (s === 2) return Theme.statusSuccess
                                    if (s === 3) return Theme.statusError
                                    return Theme.textSecondary
                                }
                                font.pixelSize: Theme.fontSizeXS
                                font.bold: true
                            }
                        }

                        Item { Layout.fillWidth: true }
                    }

                    // Description
                    Text {
                        text: root.calibrationVm.selectedDescription
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeMD
                        wrapMode: Text.Wrap
                        Layout.fillWidth: true
                        Layout.preferredHeight: implicitHeight
                    }

                    Rectangle {
                        visible: root.calibrationVm.selectedIndex >= 0
                                 && !root.calibrationVm.calibItemStartable(root.calibrationVm.selectedIndex)
                        Layout.fillWidth: true
                        Layout.preferredHeight: unavailableText.implicitHeight + 20
                        color: Theme.tint(Theme.statusWarning, 0.12)
                        radius: Theme.radiusMD
                        border.color: Theme.statusWarning
                        border.width: 1

                        Text {
                            id: unavailableText
                            anchors.fill: parent
                            anchors.margins: Theme.spacingMD
                            text: root.calibrationVm.calibItemUnavailableReason(root.calibrationVm.selectedIndex)
                            color: Theme.statusWarning
                            font.pixelSize: Theme.fontSizeSM
                            wrapMode: Text.Wrap
                        }
                    }

                    // === Wizard step indicator (aligned with upstream CalibrationWizard step chain) ===
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: wizardContent.implicitHeight + 32
                        color: Theme.bgSurface
                        radius: Theme.radiusLG
                        border.color: Theme.borderSubtle
                        border.width: 1

                        ColumnLayout {
                            id: wizardContent
                            anchors.fill: parent
                            anchors.margins: Theme.spacingXL
                            spacing: Theme.spacingMD

                            // Step indicator title
                            Text {
                                text: qsTr("Calibration Steps")
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontSizeLG
                                font.bold: true
                            }

                            // Step guide bar - plain text labels joined by thin
                            // lines, the upstream CaliPageStepGuide form
                            // (CalibrationWizardPage.cpp:498-538): inactive label
                            // #CECECE -> Theme.textTertiary (dark-theme map), the
                            // current step label black -> textPrimary bold, 1px
                            // line between steps, 90px whitespace at both ends
                            // and a 15px gap around every label.
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 0

                                // 90DIP end whitespace (CalibrationWizardPage.cpp:508)
                                Item { Layout.preferredWidth: 90 }

                                Repeater {
                                    model: root._stepsArr

                                    delegate: RowLayout {
                                        id: stepItem
                                        required property var modelData
                                        required property int index
                                        spacing: 0
                                        Layout.fillWidth: stepItem.index < root._stepsArr.length - 1

                                        // Step label (state: 0=pending, 1=active,
                                        // 2=completed; set_steps upstream highlights
                                        // only the current index - the VM completed
                                        // state stays highlighted as before)
                                        Text {
                                            text: stepItem.modelData.title
                                            color: stepItem.modelData.state !== 0 ? Theme.textPrimary
                                                                                  : Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeSM
                                            font.bold: stepItem.modelData.state !== 0
                                            Layout.leftMargin: Theme.insetLG
                                            Layout.rightMargin: Theme.insetLG
                                        }

                                        // 1px connector line
                                        Rectangle {
                                            Layout.fillWidth: true
                                            Layout.preferredHeight: 1
                                            color: Theme.borderDefault
                                            visible: stepItem.index < root._stepsArr.length - 1
                                        }
                                    }
                                }

                                // 90DIP end whitespace (CalibrationWizardPage.cpp:520)
                                Item { Layout.preferredWidth: 90 }
                            }

                            // Current step description
                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: stepDescCol.implicitHeight + 24
                                color: Theme.bgInset
                                radius: Theme.radiusMD

                                ColumnLayout {
                                    id: stepDescCol
                                    anchors.fill: parent
                                    anchors.margins: Theme.spacingLG
                                    spacing: Theme.spacingSM

                                    Text {
                                        text: {
                                            if (root.calibrationVm.isRunning)
                                                return qsTr("Step %1: %2").arg(
                                                    root.calibrationVm.currentStepIndex + 1).arg(
                                                    root.calibrationVm.currentStepTitle)
                                            if (root.calibrationVm.selectedStatus === 2)
                                                return root.calibrationVm.currentStepTitle
                                            if (root.calibrationVm.totalStepCount > 0)
                                                return qsTr("Step 1: %1").arg(
                                                    root.calibrationVm.stepCount() > 0 ? root.calibrationVm.stepTitle(0) : "")
                                            return ""
                                        }
                                        color: Theme.textPrimary
                                        font.pixelSize: Theme.fontSizeMD
                                        font.bold: true
                                    }

                                    Text {
                                        text: {
                                            if (root.calibrationVm.isRunning)
                                                return root.calibrationVm.currentStepDesc
                                            if (root.calibrationVm.selectedStatus === 2)
                                                return root.calibrationVm.currentStepDesc
                                            if (root.calibrationVm.stepCount() > 0)
                                                return root.calibrationVm.stepDesc(0)
                                            return ""
                                        }
                                        color: Theme.textSecondary
                                        font.pixelSize: Theme.fontSizeSM
                                        wrapMode: Text.Wrap
                                        Layout.fillWidth: true
                                    }

                                    // K/N 参数输入面板（对齐上游 CalibrationWizardCaliPage K-value / N-value input）
                                    ColumnLayout {
                                        visible: root.calibrationVm.showParamInputs
                                        Layout.fillWidth: true
                                        spacing: Theme.spacingMD

                                        // K 值输入行
                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: Theme.spacingMD

                                            Text {
                                                text: root.isFlowRateCalibration ? qsTr("Flow 比率") : qsTr("K 值")
                                                color: Theme.textPrimary
                                                font.pixelSize: Theme.fontSizeSM
                                                font.bold: true
                                                Layout.preferredWidth: 50
                                            }

                                            Text {
                                                text: root.isFlowRateCalibration ? qsTr("Filament Flow Ratio") : qsTr("Pressure Advance")
                                                color: Theme.textTertiary
                                                font.pixelSize: Theme.fontSizeXS
                                                Layout.fillWidth: true
                                            }

                                            ResultSpinBox {
                                                objectName: "calibration_primaryValue"
                                                id: kSpinBox
                                                readonly property real editedK: root.paResult && contentItem
                                                    ? root.resultNumber(kSpinBox.editText, locale) : NaN
                                                readonly property bool validK: isFinite(editedK)
                                                    && editedK >= from / factor && editedK <= to / factor
                                                readonly property bool matchesCurrentK: validK
                                                    && Math.round(editedK * factor) === Math.round(root.calibrationVm.currentKValue * factor)
                                                value: Math.round((root.isFlowRateCalibration
                                                                   ? root.calibrationVm.currentFlowRate
                                                                   : root.calibrationVm.currentKValue) * factor)
                                                from: Math.round(root.calibrationVm.primaryValueMin * factor)
                                                to: Math.round(root.calibrationVm.primaryValueMax * factor)
                                                // Preserve the fourth decimal accepted by the PA range editor.
                                                stepSize: root.paResult ? 10 : 1
                                                decimals: root.paResult ? 4 : 3
                                                onValueModified: {
                                                    if (root.isFlowRateCalibration)
                                                        root.calibrationVm.currentFlowRate = realValue
                                                    else
                                                        root.calibrationVm.currentKValue = realValue
                                                }
                                                // Q11 (校准页细节): the calibration
                                                // parameter inputs carry hover tooltips
                                                // describing what the value feeds.
                                                HoverHandler { id: kSpinHover }
                                                ToolTip.visible: kSpinHover.hovered
                                                ToolTip.delay: 400
                                                ToolTip.text: root.isFlowRateCalibration
                                                    ? qsTr("Filament Flow Ratio（挤出流量比率），校准结果微调起点，范围 %1 ~ %2")
                                                        .arg(root.calibrationVm.primaryValueMin.toLocaleString(kSpinBox.locale, "f", 3))
                                                        .arg(root.calibrationVm.primaryValueMax.toLocaleString(kSpinBox.locale, "f", 3))
                                                    : qsTr("Pressure Advance K 值（压力提前补偿），校准结果微调起点，范围 %1 ~ %2")
                                                        .arg(root.calibrationVm.primaryValueMin.toLocaleString(kSpinBox.locale, "f", 3))
                                                        .arg(root.calibrationVm.primaryValueMax.toLocaleString(kSpinBox.locale, "f", 3))
                                            }

                                            // Fine adjustment buttons
                                            Rectangle {
                                                Layout.preferredWidth: 24; Layout.preferredHeight: 24
                                                radius: Theme.radiusSM
                                                color: kFineDec.hovered ? Theme.bgHover : Theme.bgPanel
                                                border.color: Theme.borderSubtle
                                                border.width: 1
                                                // UI-review fix (2026-12-19): the
                                                // minus glyph was a double hyphen
                                                // ("--"); a proper minus reads
                                                // correctly and carries an
                                                // accessible name.
                                                Text {
                                                    anchors.centerIn: parent
                                                    text: "−"
                                                    color: Theme.textSecondary
                                                    font.pixelSize: Theme.fontSizeXS
                                                }
                                                Accessible.name: qsTr("减小")
                                                Accessible.role: Accessible.Button
                                                HoverHandler { id: kFineDec }
                                                TapHandler { onTapped: root.adjustPrimaryValue(-0.001) }
                                            }
                                            Rectangle {
                                                Layout.preferredWidth: 24; Layout.preferredHeight: 24
                                                radius: Theme.radiusSM
                                                objectName: "calibration_increment"
                                                color: kFineInc.hovered ? Theme.bgHover : Theme.bgPanel
                                                border.color: Theme.borderSubtle
                                                border.width: 1
                                                Text { anchors.centerIn: parent; text: "+"; color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD }
                                                Accessible.name: qsTr("增大")
                                                Accessible.role: Accessible.Button
                                                HoverHandler { id: kFineInc }
                                                TapHandler { onTapped: root.adjustPrimaryValue(0.001) }
                                            }
                                        }

                                        // N 值输入行
                                        RowLayout {
                                            Layout.fillWidth: true
                                            spacing: Theme.spacingMD

                                            Text {
                                                text: qsTr("N 值")
                                                color: Theme.textPrimary
                                                font.pixelSize: Theme.fontSizeSM
                                                font.bold: true
                                                Layout.preferredWidth: 50
                                            }

                                            Text {
                                                text: qsTr("Nozzle Diameter")
                                                color: Theme.textTertiary
                                                font.pixelSize: Theme.fontSizeXS
                                                Layout.fillWidth: true
                                            }

                                            ResultSpinBox {
                                                id: nSpinBox
                                                objectName: "calibration_nozzleValue"
                                                value: Math.round(root.calibrationVm.currentNValue * 100)
                                                from: Math.round(root.calibrationVm.nozzleValueMin * 100)
                                                to: Math.round(root.calibrationVm.nozzleValueMax * 100)
                                                stepSize: 5
                                                decimals: 2
                                                onValueModified: root.calibrationVm.currentNValue = realValue
                                                // Q11 (校准页细节): hover tooltip.
                                                HoverHandler { id: nSpinHover }
                                                ToolTip.visible: nSpinHover.hovered
                                                ToolTip.delay: 400
                                                ToolTip.text: qsTr("喷嘴直径（mm），用于流量与线宽换算，范围 %1 ~ %2")
                                                    .arg(root.calibrationVm.nozzleValueMin.toLocaleString(nSpinBox.locale, "f", 2))
                                                    .arg(root.calibrationVm.nozzleValueMax.toLocaleString(nSpinBox.locale, "f", 2))
                                            }

                                            // Fine adjustment buttons
                                            Rectangle {
                                                Layout.preferredWidth: 24; Layout.preferredHeight: 24
                                                radius: Theme.radiusSM
                                                color: nFineDec.hovered ? Theme.bgHover : Theme.bgPanel
                                                border.color: Theme.borderSubtle
                                                border.width: 1
                                                // UI-review fix (2026-12-19): "--" → "−"
                                                // plus accessible name (同上).
                                                Text {
                                                    anchors.centerIn: parent
                                                    text: "−"
                                                    color: Theme.textSecondary
                                                    font.pixelSize: Theme.fontSizeXS
                                                }
                                                Accessible.name: qsTr("减小")
                                                Accessible.role: Accessible.Button
                                                HoverHandler { id: nFineDec }
                                                TapHandler { onTapped: root.adjustNozzleDiameter(-0.01) }
                                            }
                                            Rectangle {
                                                Layout.preferredWidth: 24; Layout.preferredHeight: 24
                                                radius: Theme.radiusSM
                                                color: nFineInc.hovered ? Theme.bgHover : Theme.bgPanel
                                                border.color: Theme.borderSubtle
                                                border.width: 1
                                                Text { anchors.centerIn: parent; text: "+"; color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD }
                                                Accessible.name: qsTr("增大")
                                                Accessible.role: Accessible.Button
                                                HoverHandler { id: nFineInc }
                                                TapHandler { onTapped: root.adjustNozzleDiameter(0.01) }
                                            }
                                        }
                                    }

                                    // 保存结果面板（对齐上游 CalibrationWizardSavePage）
                                    ColumnLayout {
                                        visible: root.calibrationVm.currentStepId === "save"
                                                   || root.calibrationVm.currentStepId === "fine_save"
                                                   || root.calibrationVm.currentStepId === "coarse_save"
                                        Layout.fillWidth: true
                                        spacing: Theme.spacingMD

                                        // Result summary card
                                        Rectangle {
                                            Layout.fillWidth: true
                                            Layout.preferredHeight: saveSummaryCol.implicitHeight + 24
                                            radius: Theme.radiusMD
                                            color: Theme.bgElevated
                                            border.width: 1
                                            border.color: root.resultReady ? Theme.statusSuccess : Theme.borderSubtle

                                            ColumnLayout {
                                                id: saveSummaryCol
                                                anchors.fill: parent
                                                anchors.margins: Theme.spacingLG
                                                spacing: Theme.spacingSM

                                                Text {
                                                    text: qsTr("校准结果")
                                                    color: Theme.textPrimary
                                                    font.pixelSize: Theme.fontSizeMD
                                                    font.bold: true
                                                }

                                                Text {
                                                    visible: root.resultReady
                                                    Layout.fillWidth: true
                                                    elide: Text.ElideMiddle
                                                    text: root.resultReady ? root.calibrationVm.calibrationResultSummary : ""
                                                    color: Theme.textSecondary
                                                    font.pixelSize: Theme.fontSizeSM
                                                }

                                                RowLayout {
                                                    visible: root.paResult && !root.resultReady
                                                    Layout.fillWidth: true
                                                    spacing: Theme.spacingSM
                                                    Text {
                                                        Layout.fillWidth: true
                                                        wrapMode: Text.WordWrap
                                                        text: qsTr("请根据打印样件输入或确认本轮校准范围内的 K 值。")
                                                        color: Theme.textSecondary
                                                        font.pixelSize: Theme.fontSizeSM
                                                    }
                                                    CxButton {
                                                        objectName: "calibration_confirmK"
                                                        text: qsTr("确认 K 值")
                                                        cxStyle: CxButton.Style.Secondary
                                                        enabled: kSpinBox.validK
                                                        onClicked: {
                                                            if (!kSpinBox.matchesCurrentK)
                                                                root.calibrationVm.currentKValue = kSpinBox.editedK
                                                            root.calibrationVm.confirmCurrentKValue()
                                                        }
                                                    }
                                                }

                                                Text {
                                                    visible: !root.calibrationVm.hasCalibrationResult
                                                    text: qsTr("尚未获得校准结果，请先完成校准步骤")
                                                    color: Theme.textSecondary
                                                    font.pixelSize: Theme.fontSizeSM
                                                }

                                                CxCheckBox {
                                                    id: enableSavedPa
                                                    objectName: "calibration_enableSavedPa"
                                                    visible: root.paResult && root.resultReady
                                                    text: qsTr("保存时启用耗材 PA（会覆盖打印机自动校准）")
                                                    onVisibleChanged: checked = false
                                                    Connections {
                                                        target: root.calibrationVm
                                                        function onHistorySelectionChanged() { enableSavedPa.checked = false }
                                                    }
                                                }
                                                RowLayout {
                                                    Layout.topMargin: Theme.spacingSM
                                                    spacing: Theme.spacingMD
                                                    CxButton {
                                                        objectName: "calibration_savePreset"
                                                        text: qsTr("保存到预设")
                                                        cxStyle: CxButton.Style.Primary
                                                        enabled: root.resultReady
                                                                 && root.calibrationVm.filamentPresetSaveSupported
                                                        toolTipText: !root.resultReady
                                                                     ? qsTr("完成校准并确认结果后可保存到预设")
                                                                     : (!root.calibrationVm.filamentPresetSaveSupported
                                                                        ? qsTr("当前校准模式或预设不支持直接写入耗材预设")
                                                                        : "")
                                                        onClicked: {
                                                            var ok = root.calibrationVm.saveCalibrationResultToPreset(root.paResult && enableSavedPa.checked)
                                                            if (ok)
                                                                enableSavedPa.checked = false
                                                            if (!ok)
                                                                Backend.postError(qsTr("写入预设失败：预设可能为只读或不支持该模式的保存"), Backend.notiError)
                                                        }
                                                    }

                                                    CxButton {
                                                        objectName: "calibration_saveHistory"
                                                        text: qsTr("保存到历史")
                                                        cxStyle: CxButton.Style.Secondary
                                                        enabled: root.resultReady
                                                        toolTipText: !root.resultReady
                                                                     ? qsTr("完成校准并确认结果后可保存到历史")
                                                                     : ""
                                                        onClicked: {
                                                            if (!root.calibrationVm.saveCalibrationResult())
                                                                Backend.postError(historyDlg.writeError, Backend.notiError)
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }

                                    // WP2: printer-preset write-back panel
                                    // (upstream CalibrationWizardSavePage
                                    // inputs, IS / damping / cornering). The
                                    // readings validate against the run's
                                    // actual sweep; the write lands on the
                                    // edited printer preset and the standard
                                    // save / Save-as flow persists it.
                                    ColumnLayout {
                                        visible: root.calibrationVm.printerResultReady
                                        Layout.fillWidth: true
                                        spacing: Theme.spacingMD

                                        Text {
                                            text: qsTr("从打印件读取结果")
                                            color: Theme.textPrimary
                                            font.pixelSize: Theme.fontSizeSM
                                            font.bold: true
                                        }

                                        Repeater {
                                            model: root.calibrationVm.printerResultReady
                                                   ? root.calibrationVm.printerResultFieldCount() : 0

                                            delegate: RowLayout {
                                                id: printerResultRow
                                                required property int index
                                                Layout.fillWidth: true
                                                spacing: Theme.spacingMD

                                                readonly property string fieldId:
                                                    root.calibrationVm.printerResultFieldId(index)

                                                Text {
                                                    text: root.calibrationVm.printerResultFieldLabel(printerResultRow.index)
                                                    color: Theme.textPrimary
                                                    font.pixelSize: Theme.fontSizeSM
                                                    Layout.preferredWidth: 90
                                                }

                                                CxNumericEdit {
                                                    id: printerResultEdit
                                                    objectName: "calibration_printerResult_" + printerResultRow.fieldId
                                                    property var numberLocale: Qt.locale()
                                                    validatorLocale: numberLocale.name
                                                    parseValue: function(text) { return root.resultNumber(text, numberLocale) }
                                                    Layout.preferredWidth: 130
                                                    decimals: root.calibrationVm.printerResultFieldDecimals(printerResultRow.index)
                                                    suffix: root.calibrationVm.printerResultFieldUnit(printerResultRow.index)
                                                    text: root.calibrationVm.printerResultValue(printerResultRow.fieldId).toLocaleString(
                                                              numberLocale, "f", decimals).split(numberLocale.groupSeparator).join("")
                                                    // The field-level validator runs on the
                                                    // VM; the error text renders beside the
                                                    // editor instead of a second clamp here.
                                                    onCommit: function (valueText) {
                                                        const v = parseValue(valueText)
                                                        if (isFinite(v))
                                                            root.calibrationVm.setPrinterResultValue(
                                                                printerResultRow.fieldId, v)
                                                    }
                                                }

                                                Text {
                                                    visible: {
                                                        root.calibrationVm.printerResultValue(printerResultRow.fieldId)
                                                        return root.calibrationVm.printerResultFieldError(printerResultRow.fieldId) !== ""
                                                    }
                                                    text: root.calibrationVm.printerResultFieldError(printerResultRow.fieldId)
                                                    color: Theme.statusError
                                                    font.pixelSize: Theme.fontSizeXS
                                                    Layout.fillWidth: true
                                                    wrapMode: Text.WordWrap
                                                }
                                            }
                                        }

                                        Text {
                                            visible: root.calibrationVm.printerApplyMessage !== ""
                                            text: root.calibrationVm.printerApplyMessage
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeXS
                                            Layout.fillWidth: true
                                            wrapMode: Text.WordWrap
                                        }

                                        RowLayout {
                                            spacing: Theme.spacingMD

                                            CxButton {
                                                visible: !root.calibrationVm.printerResultApplied
                                                text: qsTr("写入打印机预设")
                                                cxStyle: CxButton.Style.Primary
                                                onClicked: {
                                                    var result = root.calibrationVm.applyPrinterResultToPreset()
                                                    if (!result.ok)
                                                        Backend.postError(result.message || qsTr("写入打印机预设失败"), Backend.notiError)
                                                }
                                            }

                                            // Applied: the edits live on the
                                            // printer tier; save over the user
                                            // preset or Save-as for a read-only one.
                                            CxButton {
                                                visible: root.calibrationVm.printerResultApplied
                                                         && root.calibrationVm.printerPresetTarget !== ""
                                                         // UI-review fix (2026-12-19):
                                                         // configVm may be null
                                                         // (standalone/offline
                                                         // instantiation) — guard
                                                         // like the chip model at :1268.
                                                         && root.configVm
                                                         && !root.configVm.presetIsReadOnly(root.calibrationVm.printerPresetTarget)
                                                text: qsTr("保存打印机预设")
                                                cxStyle: CxButton.Style.Primary
                                                onClicked: {
                                                    if (!root.calibrationVm.savePrinterPreset())
                                                        Backend.postError(qsTr("保存打印机预设失败"), Backend.notiError)
                                                }
                                            }

                                            CxButton {
                                                visible: root.calibrationVm.printerResultApplied
                                                         && root.calibrationVm.printerPresetTarget !== ""
                                                         && root.configVm
                                                         && root.configVm.presetIsReadOnly(root.calibrationVm.printerPresetTarget)
                                                text: qsTr("另存为…")
                                                cxStyle: CxButton.Style.Primary
                                                // Read-only target: requestSavePresetForTier
                                                // emits saveAsRequired; the settings dialog
                                                // opens its printer-tier SavePresetDialog.
                                                onClicked: root.calibrationVm.savePrinterPreset()
                                            }

                                            Text {
                                                visible: root.calibrationVm.printerResultApplied
                                                         && root.calibrationVm.printerPresetTarget !== ""
                                                text: qsTr("已写入 %1（未保存）").arg(root.calibrationVm.printerPresetTarget)
                                                color: Theme.textSecondary
                                                font.pixelSize: Theme.fontSizeXS
                                            }
                                        }
                                    }

                                    // Filament preset selector (对齐上游 CalibrationPresetPage;
                                    // Q11-⑥ feeds the machine-scoped compatible list)
                                    Rectangle {
                                        visible: root.calibrationVm.showPresetSelector
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: 108
                                        radius: Theme.radiusSM
                                        color: Theme.bgElevated
                                        border.width: 1
                                        border.color: Theme.borderSubtle

                                        ColumnLayout {
                                            anchors.fill: parent
                                            anchors.leftMargin: Theme.insetMD
                                            anchors.rightMargin: Theme.insetMD
                                            anchors.topMargin: 8
                                            spacing: 6

                                            RowLayout {
                                                Layout.fillWidth: true
                                                spacing: 6

                                                Text {
                                                    text: qsTr("耗材预设")
                                                    color: Theme.textPrimary
                                                    font.pixelSize: Theme.fontSizeSM
                                                    font.bold: true
                                                }

                                                Item { Layout.fillWidth: true }

                                                // Q11-⑥: honest scope label — the
                                                // selector lists machine-scoped presets,
                                                // not the whole vendor catalogue.
                                                Text {
                                                    text: qsTr("当前打印机作用域")
                                                    color: Theme.textTertiary
                                                    font.pixelSize: Theme.fontSizeXS
                                                }
                                            }

                                            // Current selection display. (Q11-⑥: the
                                            // old ▾ button opened a nonexistent
                                            // filamentMenu id — a dead control, removed
                                            // with the truncation fix below.)
                                            Rectangle {
                                                Layout.fillWidth: true
                                                Layout.preferredHeight: 30
                                                radius: Theme.radiusMD
                                                color: Theme.bgPanel
                                                border.width: 1
                                                border.color: Theme.borderDefault

                                                Text {
                                                    anchors.left: parent.left
                                                    anchors.leftMargin: Theme.insetMD
                                                    // UI-review fix (2026-12-19):
                                                    // no right anchor — elide
                                                    // never engaged and long
                                                    // preset names ran past the
                                                    // box edge.
                                                    anchors.right: parent.right
                                                    anchors.rightMargin: Theme.insetMD
                                                    anchors.verticalCenter: parent.verticalCenter
                                                    text: root.calibrationVm.selectedFilamentPreset
                                                    color: Theme.textPrimary
                                                    font.pixelSize: Theme.fontSizeSM
                                                    elide: Text.ElideRight
                                                }
                                            }

                                            // Machine-scoped preset chips. Q11-⑥: the
                                            // model was `filamentPresetNames.slice(0, 16)`
                                            // — a hard truncation that made 500+
                                            // vendor presets unreachable. The machine-
                                            // scoped compatible list (ConfigViewModel
                                            // -> PresetService compatibility
                                            // filter against the active printer, the
                                            // same source the preset combos use) is
                                            // the comment-acknowledged real fix; the
                                            // chip row scrolls so any list length works.
                                            ListView {
                                                id: filPresetChipRow
                                                Layout.fillWidth: true
                                                Layout.preferredHeight: 26
                                                orientation: ListView.Horizontal
                                                spacing: 4
                                                clip: true
                                                model: root.configVm
                                                       ? root.configVm.compatibleFilamentPresetNames
                                                       : []
                                                delegate: Rectangle {
                                                    id: stepRow
                                                    required property string modelData
                                                    required property int index
                                                    width: filLabel.implicitWidth + 16
                                                    height: 26
                                                    radius: Theme.radiusMD
                                                    color: root.calibrationVm.selectedFilamentPreset === modelData
                                                           ? Theme.accent : (filHov.hovered ? Theme.bgHover : Theme.bgPanel)
                                                    border.width: 1
                                                    border.color: root.calibrationVm.selectedFilamentPreset === modelData
                                                                ? Theme.accent : Theme.borderSubtle

                                                    Text {
                                                        id: filLabel
                                                        anchors.centerIn: parent
                                                        text: stepRow.modelData
                                                        color: root.calibrationVm.selectedFilamentPreset === stepRow.modelData
                                                               ? Theme.textOnAccent : Theme.textSecondary
                                                        font.pixelSize: Theme.fontSizeXS
                                                        elide: Text.ElideRight
                                                    }

                                                    HoverHandler { id: filHov }
                                                    TapHandler {
                                                        onTapped: root.calibrationVm.selectedFilamentPreset = stepRow.modelData
                                                    }
                                                }
                                                // Empty scope: keep an honest empty state
                                                // instead of a blank strip.
                                                Text {
                                                    anchors.centerIn: parent
                                                    visible: filPresetChipRow.count === 0
                                                    text: qsTr("当前打印机无可用耗材预设")
                                                    color: Theme.textSecondary
                                                    font.pixelSize: Theme.fontSizeXS
                                                }
                                            }
                                        }
                                    }
                                }
                            }

                            // Progress bar (visible during calibration)
                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: Theme.spacingSM
                                visible: root.calibrationVm.isRunning

                                RowLayout {
                                    Layout.fillWidth: true
                                    Text {
                                        text: qsTr("Progress")
                                        color: Theme.textTertiary
                                        font.pixelSize: Theme.fontSizeSM
                                    }
                                    Item { Layout.fillWidth: true }
                                    Text {
                                        text: root.calibrationVm.progress + "%"
                                        color: Theme.textPrimary
                                        font.pixelSize: Theme.fontSizeSM
                                        font.bold: true
                                    }
                                }

                                CxProgressBar {
                                    id: progressBar
                                    Layout.fillWidth: true
                                    from: 0
                                    to: 100
                                    value: root.calibrationVm.progress
                                }
                            }
                        }
                    }

                    // Manual results are read from the printed coupons.
                    Rectangle {
                        visible: !root.calibrationVm.filamentPresetSaveSupported
                        Layout.fillWidth: true
                        Layout.preferredHeight: 140
                        color: Theme.bgSurface
                        radius: Theme.radiusLG
                        border.color: Theme.borderSubtle
                        border.width: 1

                        Column {
                            anchors.centerIn: parent
                            spacing: Theme.spacingSM

                            Text {
                                text: root.calibrationVm.selectedPreviewLabel || ""
                                color: Theme.textSecondary
                                font.pixelSize: Theme.fontSizeMD
                                horizontalAlignment: Text.AlignHCenter
                                width: parent.width
                            }

                            Text {
                                visible: !root.isToleranceTest
                                text: qsTr("Preview area - connect printer to see real data")
                                // UI-review fix (2026-12-19): was
                                // Theme.bgHover — a background token used as
                                // text colour, nearly invisible on both themes.
                                color: Theme.textTertiary
                                font.pixelSize: Theme.fontSizeXS
                                horizontalAlignment: Text.AlignHCenter
                                width: parent.width
                            }
                        }
                    }

                    // Action buttons (aligned with upstream CaliPageActionPanel:
                    // the row is centered between two stretch spacers,
                    // CalibrationWizardPage.cpp:738-752)
                    RowLayout {
                        Layout.fillWidth: true
                        // Upstream wraps each button with 5DIP on all sides
                        // (CalibrationWizardPage.cpp:742), i.e. 10px between pills
                        spacing: Theme.spacingMD

                        Item { Layout.fillWidth: true }

                        CaliPillButton {
                            label: {
                                if (root.calibrationVm.isRunning)
                                    return qsTr("Cancel Calibration")
                                if (root.calibrationVm.selectedIndex >= 0
                                        && !root.calibrationVm.calibItemStartable(root.calibrationVm.selectedIndex))
                                    return qsTr("Unavailable")
                                if (root.isToleranceTest)
                                    return qsTr("添加到当前盘")
                                // Phase 241 (PAGE-03): Flow Rate two-stage flow --
                                // after the coarse pass completes, the button starts
                                // the fine pass (upstream CalibState::FineCalibration
                                // loads flowrate-test-pass2.3mf).
                                if (root.calibrationVm.selectedStatus === 2)
                                    return root.calibrationVm.fineCalibrationAvailable
                                           ? qsTr("Fine Calibration (Pass 2)")
                                           : qsTr("Recalibrate")
                                return qsTr("Start Calibration")
                            }
                            objectName: "calibration_run"
                            kind: root.calibrationVm.isRunning ? 2 : 0
                            enabled: root.calibrationVm.selectedIndex >= 0
                                     && (root.calibrationVm.isRunning
                                         || root.calibrationVm.calibItemStartable(root.calibrationVm.selectedIndex))
                            onActivated: {
                                if (root.calibrationVm.isRunning)
                                    root.calibrationVm.cancelCalibration()
                                else if (root.calibrationVm.calibItemStartable(root.calibrationVm.selectedIndex)) {
                                    if (root.calibrationVm.fineCalibrationAvailable)
                                        root.calibrationVm.startFineCalibration()
                                    else if (root.isFlowRateCalibration || root.isToleranceTest)
                                        root.calibrationVm.startCalibration()
                                    else
                                        calibDlg.open()
                                }
                            }
                        }

                        // White pill: Recalibration/ResetParameters family
                        // (CalibrationWizardPage.cpp:232-237). Q11 (校准页细节):
                        // destructive reset confirms first.
                        CaliPillButton {
                            label: qsTr("Reset Parameters")
                            kind: 1
                            visible: root.calibrationVm.selectedStatus !== 0
                            onActivated: resetParamsConfirm.open()
                        }

                        Item { Layout.fillWidth: true }
                    }

                    Item { Layout.fillHeight: true }
                }
            }
        }
    }
}
