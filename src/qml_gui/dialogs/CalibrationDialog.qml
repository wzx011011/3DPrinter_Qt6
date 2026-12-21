import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// D3 -- CalibrationDialog: upstream two-column hardware calibration dialog
// (Calibration.cpp:23-170). Left 303-wide "step selection" panel with the
// seven hardware checkboxes + "Calibration program" note (:38-93); right
// 182x200 "Calibration Flow" panel with the step indicator and the start
// button (:123-153); body margins 25 (:164).
// Usage: CalibrationDialog { id: calibDlg; calibrationVm: ... }  ->  calibDlg.open()
// CalibrationPage "Start Calibration" button opens this dialog
CxDialog {
    id: root
    required property var calibrationVm

    // Hardware calibration options - the seven upstream checkboxes
    // (Calibration.cpp:53-59). Every option defaults to checked except
    // bed_cali, per STUDIO-10091 (Calibration.cpp:62-65).
    property bool hardwareLidar: true          // Micro lidar calibration (xcam_cali)
    property bool hardwareBedLevel: true       // Bed leveling (bed_leveling)
    property bool hardwareVibration: true      // Vibration compensation (vibration)
    property bool hardwareMotor: true          // Motor noise cancellation (motor_noise)
    property bool hardwareNozzleOffset: true   // Nozzle offset calibration (nozzle_cali)
    property bool hardwareHeatbed: false       // High-temperature Heatbed Calibration (bed_cali)
    property bool hardwareClumpDetection: true // Nozzle clumping detection (clump_pos_cali)

    // U03: capability-gated options hide and force-unselect per upstream
    // update_cali (Calibration.cpp:210-254). Vibration is never gated.
    readonly property string modeId: calibrationVm && calibrationVm.selectedIndex >= 0
                                     ? calibrationVm.calibItemId(calibrationVm.selectedIndex) : ""
    readonly property bool temperatureTower: modeId === "temp_tower"
    readonly property bool vfaTower: modeId === "vfa_tower"
    readonly property bool volumeTower: modeId === "max_volumetric_speed"
    readonly property bool retractTower: modeId === "retraction_tune"
    readonly property bool paLine: modeId === "flow_dynamics"
    readonly property bool paPattern: modeId === "pa_pattern"
    readonly property bool paTower: modeId === "pa_tower"
    readonly property bool localTower: temperatureTower || vfaTower || volumeTower || retractTower || paTower
    readonly property bool localRange: localTower || paLine || paPattern
    readonly property bool caliRunning: root.calibrationVm ? root.calibrationVm.isRunning : false
    readonly property bool caliDone: root.calibrationVm
                                     ? (!root.calibrationVm.isRunning
                                        && root.calibrationVm.progress >= 100) : false
    // Upstream idle "no step selected" check inspects exactly these six
    // options -- clump_pos_cali is intentionally not part of the upstream
    // list (Calibration.cpp:298-300).
    readonly property bool noStepSelected: !hardwareLidar && !hardwareBedLevel
                                           && !hardwareVibration && !hardwareMotor
                                           && !hardwareNozzleOffset && !hardwareHeatbed

    // Use the control's locale throughout. Grouping is ambiguous in editable
    // ranges (e.g. "0.125" in German), so never display or accept it.
    component CalibrationNumberField: CxTextField {
        id: numberField
        property var numberLocale: Qt.locale()
        required property real value
        required property int precision
        property real minimum: -Infinity
        property int maxDecimals: 4
        readonly property real parsedValue: {
            if (!acceptableInput || (numberLocale.groupSeparator && text.includes(numberLocale.groupSeparator)))
                return NaN
            try {
                return Number.fromLocaleString(numberLocale, text)
            } catch (error) {
                return NaN
            }
        }
        readonly property bool validNumber: isFinite(parsedValue)
        text: value.toLocaleString(numberLocale, "f", precision).split(numberLocale.groupSeparator).join("")
        validator: DoubleValidator {
            locale: numberField.numberLocale.name
            bottom: numberField.minimum
            decimals: numberField.maxDecimals
            notation: DoubleValidator.StandardNotation
        }
        color: validNumber ? Theme.textPrimary : Theme.statusError
        font.pixelSize: Theme.fontSizeSM
    }

    readonly property bool inputsValid: {
        if (rangeSection.visible)
            return rangeStartField.validNumber && rangeEndField.validNumber && rangeStepField.validNumber
        for (let i = 0; i < paramRepeater.count; ++i) {
            const row = paramRepeater.itemAt(i)
            if (row && row.visible && !row.validNumber)
                return false
        }
        return true
    }

    // U03: flush the seven checkboxes onto the shared VM right before start,
    // mirroring upstream on_start_calibration -> command_start_calibration
    // (Calibration.cpp:324-341). Previously these selections were dead
    // dialog-local state that nothing consumed.
    function startCali() {
        if (!root.calibrationVm || !root.inputsValid) return
        root.calibrationVm.setHardwareOptions(hardwareLidar, hardwareBedLevel,
                                              hardwareVibration, hardwareMotor,
                                              hardwareNozzleOffset, hardwareHeatbed,
                                              hardwareClumpDetection)
        root.calibrationVm.startCalibration()
    }

    // WP3: metadata-driven snapshot of the selected mode's dialog
    // parameters; rebuilt whenever the mode, the run state or the edited
    // values change (Q_INVOKABLE reads do not auto-refresh bindings).
    property int _selectedModel: 0
    property var _paramRows: []
    property string _paramError: ""
    property string _paramWarning: ""
    property bool _paLinePrintNumbers: false
    function reloadParams() {
        _paLinePrintNumbers = root.paLine && root.calibrationVm.calibParam("print_numbers")
        if (root.paPattern) {
            const accelerations = root.calibrationVm.calibParam("accelerations")
            const speeds = root.calibrationVm.calibParam("speeds")
            // Preserve the cursor and selection when our own edit refreshes validation.
            if (paAccelerations.text !== accelerations)
                paAccelerations.text = accelerations
            if (paSpeeds.text !== speeds)
                paSpeeds.text = speeds
        }
        var rows = []
        if (root.calibrationVm && root.calibrationVm.printerPresetWriteSupported) {
            var n = root.calibrationVm.paramFieldCount()
            for (var i = 0; i < n; ++i) {
                var fid = root.calibrationVm.paramFieldId(i)
                rows.push({
                    id: fid,
                    label: root.calibrationVm.paramFieldLabel(i),
                    unit: root.calibrationVm.paramFieldUnit(i),
                    decimals: root.calibrationVm.paramFieldDecimals(i),
                    isChoice: fid === "shaper_type",
                    isModel: fid === "test_model"
                })
            }
        }
        if (root.temperatureTower || rows.some(function (r) { return r.isModel }))
            root._selectedModel = root.calibrationVm.calibParam("test_model")
        _paramRows = rows
        _paramError = root.calibrationVm ? root.calibrationVm.validateStartParams() : ""
        _paramWarning = root.calibrationVm ? root.calibrationVm.startParamWarning() : ""
    }

    // Accessibility edits can update text without emitting textEdited.
    function commitPatternFields() {
        return !root.paPattern || (root.calibrationVm
                && root.calibrationVm.setPatternInputs(paSpeeds.text, paAccelerations.text))
    }

    // Step indicator snapshot, rebuilt on every VM step/run/state change
    // (Q_INVOKABLE step accessors do not auto-refresh bindings).
    property var _stepItems: []
    function reloadSteps() {
        var arr = []
        if (root.calibrationVm && (root.caliRunning || root.caliDone)) {
            var n = root.calibrationVm.stepCount()
            for (var i = 0; i < n; ++i) {
                arr.push({
                    title: root.calibrationVm.stepTitle(i),
                    state: root.calibrationVm.stepState(i) // 0 pending / 1 active / 2 done
                })
            }
        }
        _stepItems = arr
    }
    onOpened: {
        // Upstream re-creates the IS/cornering dialog per run; the open
        // is the per-run boundary that re-seeds dialect defaults.
        root.calibrationVm.applyDialectDefaults()
        reloadSteps()
        reloadParams()
    }
    ConfirmDialog {
        id: vfaConfirm
        objectName: "vfaConfirm"
        dialogTitle: qsTr("VFA 速度塔")
        destructive: false
        onRejected: root.calibrationVm.respondToVfa(false)
        onAccepted: {
            root.calibrationVm.respondToVfa(true)
            if (root.calibrationVm.isRunning)
                root.close()
        }
    }
    Connections {
        target: root.calibrationVm
        function onVfaConfirmationRequested(message) {
            vfaConfirm.message = message
            vfaConfirm.open()
        }
        function onSelectionChanged() { root.reloadParams(); root.reloadSteps() }
        function onCalibrationParamsChanged() { root.reloadParams() }
        function onCalibrationStartRejected(message) {
            root.reloadParams()
            Backend.postError(message, Backend.notiWarning)
        }
        function onCalibrationStartWarning(message) {
            Backend.postError(message, Backend.notiWarning)
        }
        function onStepChanged() { root.reloadSteps() }
        function onRunningChanged() { root.reloadSteps() }
        function onProgressChanged() { root.reloadSteps() }
    }

    dialogTitle: root.calibrationVm ? root.calibrationVm.selectedTitle : qsTr("校准")
    titleIcon: "⚙"
    showCloseButton: !root.calibrationVm || !root.calibrationVm.isRunning

    closePolicy: root.calibrationVm && root.calibrationVm.isRunning
                 ? Popup.NoAutoClose          // Prevent closing outside during calibration
                 : Popup.CloseOnEscape | Popup.CloseOnPressOutside

    // Centering comes from the CxDialog default (anchors.centerIn:
    // Overlay.overlay, U01 global fix)
    // 303 left panel + 8 gap + 182 right panel + 2 x 25 body margins
    // (Calibration.cpp:38/:118/:123/:164)
    width:  553
    height: contentCol.implicitHeight + 80

    Component {
        id: modelPicker
        RowLayout {
            spacing: Theme.spacingMD

            Text {
                text: qsTr("测试模型")
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeSM
                Layout.preferredWidth: 110
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingLG

                Repeater {
                    model: root.calibrationVm ? root.calibrationVm.testModelLabels : []

                    delegate: RowLayout {
                        id: modelChoice
                        required property int index
                        required property string modelData
                        objectName: "calibrationTestModel" + index
                        spacing: 6

                        Rectangle {
                            width: 16; height: 16; radius: Theme.radiusSM
                            color: root._selectedModel === modelChoice.index
                                   ? Theme.accent : "transparent"
                            border.color: Theme.borderInput
                            border.width: 1.5
                            Text {
                                anchors.centerIn: parent
                                visible: root._selectedModel === modelChoice.index
                                text: "✓"
                                color: Theme.textOnAccent
                                font.pixelSize: Theme.fontSizeSM
                                font.bold: true
                            }
                        }
                        Text {
                            text: modelChoice.modelData
                            color: Theme.textSecondary
                            font.pixelSize: Theme.fontSizeSM
                        }
                        HoverHandler { cursorShape: Qt.PointingHandCursor }
                        TapHandler {
                            onTapped: if (root.calibrationVm)
                                root.calibrationVm.setCalibParam("test_model", modelChoice.index)
                        }
                    }
                }
            }
        }
    }

    // One hardware option row: 18px checkbox + 5px vertical padding + 11px
    // gap + 13px label, 15px indent, tooltip (upstream create_check_option,
    // Calibration.cpp:176-208).
    component CaliOptionRow: Rectangle {
        id: optRow
        property string label: ""
        property bool checked: false
        signal toggled()

        visible: capabilityFlag.length === 0
                 || (root.calibrationVm ? root.calibrationVm[capabilityFlag] : true)
        // Upstream hides the option and force-unchecks it when the device
        // lacks the capability (update_cali, Calibration.cpp:210-254).
        onVisibleChanged: if (!visible && optRow.checked) optRow.toggled()

        // Per-row capability flag name on the VM (supportXxxCali family);
        // empty = never gated (vibration).
        property string capabilityFlag: ""

        Layout.fillWidth: true
        Layout.leftMargin: Theme.insetLG
        height: 28
        radius: Theme.radiusSM
        color: optMA.containsMouse ? Theme.bgHover : "transparent"

        RowLayout {
            anchors.fill: parent
            spacing: Theme.spacingLG

            Item {
                Layout.preferredWidth: 18
                Layout.preferredHeight: 28
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 18; height: 18; radius: Theme.radiusSM
                    color: optRow.checked ? Theme.accent : "transparent"
                    border.color: optRow.checked ? Theme.accent : Theme.borderInput
                    border.width: 1.5
                    Text {
                        anchors.centerIn: parent
                        text: optRow.checked ? "✓" : ""
                        color: Theme.textOnAccent
                        font.pixelSize: Theme.fontSizeSM
                        font.bold: true
                    }
                }
            }

            Text {
                text: optRow.label
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSize13
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }

        MouseArea {
            id: optMA
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: optRow.toggled()
        }

        ToolTip.visible: optMA.containsMouse && optRow.label.length > 0
        ToolTip.text: optRow.label
        ToolTip.delay: 400
    }

    contentItem: ColumnLayout {
        id: contentCol
        width: root.width - 50   // upstream body margins wxALL 25 (Calibration.cpp:164)
        spacing: Theme.spacingLG

        // Local tower calibration has no device steps.
        RowLayout {
            visible: !root.localRange
            Layout.fillWidth: true
            spacing: 8

            // LEFT panel: step selection + calibration program note
            Rectangle {
                Layout.preferredWidth: 303
                Layout.fillHeight: true
                Layout.preferredHeight: leftCol.implicitHeight + 45
                radius: Theme.radiusSM
                color: Theme.bgSurface

                ColumnLayout {
                    id: leftCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.leftMargin: Theme.insetLG
                    anchors.rightMargin: Theme.insetLG
                    anchors.topMargin: 25
                    spacing: Theme.spacingXS

                    // "Calibration step selection" Head_14 (Calibration.cpp:46-51)
                    Text {
                        text: qsTr("校准步骤选择")
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeLG
                        font.bold: true
                    }

                    Item { Layout.preferredHeight: 12; Layout.fillWidth: true }

                    // Micro lidar calibration (aligns with upstream xcam_cali,
                    // gated by SupportAIMonitor && SupportCalibrationLidar)
                    CaliOptionRow {
                        label: qsTr("微型激光雷达校准")
                        checked: root.hardwareLidar
                        capabilityFlag: "supportLidarCali"
                        onToggled: root.hardwareLidar = !root.hardwareLidar
                    }

                    // Bed leveling (aligns with upstream bed_leveling,
                    // gated by is_support_bed_leveling)
                    CaliOptionRow {
                        label: qsTr("热床调平")
                        checked: root.hardwareBedLevel
                        capabilityFlag: "supportBedLeveling"
                        onToggled: root.hardwareBedLevel = !root.hardwareBedLevel
                    }

                    // Vibration compensation (aligns with upstream vibration,
                    // never gated by update_cali)
                    CaliOptionRow {
                        label: qsTr("振动补偿")
                        checked: root.hardwareVibration
                        onToggled: root.hardwareVibration = !root.hardwareVibration
                    }

                    // Motor noise cancellation (aligns with upstream
                    // motor_noise, gated by is_support_motor_noise_cali)
                    CaliOptionRow {
                        label: qsTr("电机降噪")
                        checked: root.hardwareMotor
                        capabilityFlag: "supportMotorNoiseCali"
                        onToggled: root.hardwareMotor = !root.hardwareMotor
                    }

                    // Nozzle offset calibration (aligns with upstream
                    // nozzle_cali, gated by SupportCalibrationNozzleOffset)
                    CaliOptionRow {
                        label: qsTr("喷嘴偏移校准")
                        checked: root.hardwareNozzleOffset
                        capabilityFlag: "supportNozzleOffsetCali"
                        onToggled: root.hardwareNozzleOffset = !root.hardwareNozzleOffset
                    }

                    // High-temperature Heatbed Calibration (aligns with
                    // upstream bed_cali, gated by
                    // SupportCalibrationHighTempBed; the only option that
                    // defaults to unchecked, STUDIO-10091)
                    CaliOptionRow {
                        label: qsTr("高温热床校准")
                        checked: root.hardwareHeatbed
                        capabilityFlag: "supportHighTempBedCali"
                        onToggled: root.hardwareHeatbed = !root.hardwareHeatbed
                    }

                    // Nozzle clumping detection Calibration (aligns with
                    // upstream clump_pos_cali, gated by SupportCaliClumpPos)
                    CaliOptionRow {
                        label: qsTr("喷嘴堵塞检测校准")
                        checked: root.hardwareClumpDetection
                        capabilityFlag: "supportClumpPosCali"
                        onToggled: root.hardwareClumpDetection = !root.hardwareClumpDetection
                    }

                    Item { Layout.preferredHeight: 18; Layout.fillWidth: true }

                    // "Calibration program" Head_14 (Calibration.cpp:77-83)
                    Text {
                        text: qsTr("校准程序")
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeLG
                        font.bold: true
                    }

                    // Description body 13px, wraps ~260 (Calibration.cpp:85-93)
                    Text {
                        text: qsTr("校准程序会自动检测设备状态以减小偏差。\n它能让设备持续保持最佳性能。")
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSize13
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }
            }

            // RIGHT panel: calibration flow + start button (182x200 min,
            // Calibration.cpp:123-153)
            Rectangle {
                Layout.preferredWidth: 182
                Layout.fillHeight: true
                Layout.minimumHeight: 200
                Layout.preferredHeight: Math.max(200, rightCol.implicitHeight + 50)
                radius: Theme.radiusSM
                color: Theme.bgSurface

                ColumnLayout {
                    id: rightCol
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.leftMargin: Theme.insetMD
                    anchors.rightMargin: Theme.insetMD
                    anchors.topMargin: 12
                    spacing: Theme.spacingSM

                    // "Calibration Flow" Head_14 in brand colour, centered
                    // (Calibration.cpp:127-131)
                    Text {
                        text: qsTr("校准流程")
                        color: Theme.accent
                        font.pixelSize: Theme.fontSizeLG
                        font.bold: true
                        Layout.alignment: Qt.AlignHCenter
                    }

                    // StaticLine in brand colour (Calibration.cpp:133-134)
                    Rectangle {
                        Layout.fillWidth: true
                        height: 1
                        color: Theme.accent
                    }

                    // U03: step indicator. Upstream populates it at runtime
                    // from the device's stage_list_info and highlights the
                    // current stage, each row 35px tall (:256-287). The OWzx
                    // VM has no device runtime-stage enumeration, so the
                    // indicator maps the selected mode's wizard step flow
                    // (stepCount/stepTitle/stepState) -- the device runtime
                    // stage channel is the registered gap. Idle shows no
                    // items, mirroring upstream DeleteAllItems (:296) --
                    // the empty _stepItems model already renders zero
                    // delegates. (A previous bare
                    // `visible: root.caliRunning || root.caliDone` placed
                    // here bound to rightCol itself and hid the
                    // always-visible "Calibration Flow" title + StaticLine
                    // when idle; upstream keeps both, Calibration.cpp:127-134.)
                    Repeater {
                        model: root._stepItems

                        delegate: Item {
                            id: stepDelegate
                            // FB-R10-02: without this required property the
                            // modelData lookups below resolved through the
                            // Repeater's context-property fallback, which is
                            // transiently undefined while reloadSteps()
                            // replaces the array on every step switch (the
                            // 'title'/'state' of undefined TypeError family).
                            required property var modelData
                            Layout.fillWidth: true
                            Layout.preferredHeight: 35

                            RowLayout {
                                anchors.fill: parent
                                spacing: 8

                                Rectangle {
                                    width: 8; height: 8; radius: Theme.radiusSM
                                    Layout.alignment: Qt.AlignVCenter
                                    color: stepDelegate.modelData.state >= 1 ? Theme.accent : Theme.borderSubtle
                                }

                                Text {
                                    text: stepDelegate.modelData.title
                                    color: stepDelegate.modelData.state === 1 ? Theme.accent
                                         : stepDelegate.modelData.state === 2 ? Theme.textPrimary
                                         : Theme.textTertiary
                                    font.pixelSize: Theme.fontSize13
                                    font.bold: stepDelegate.modelData.state === 1
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }

                                Text {
                                    visible: stepDelegate.modelData.state === 2
                                    text: "✓"
                                    color: Theme.accent
                                    font.pixelSize: Theme.fontSize13
                                }
                            }
                        }
                    }
                }

                // Main button: 100x32, radius 4, 14px -- upstream
                // ButtonType::Choice (Widgets/Button.cpp:200-204). Three
                // states mirror update_cali (:256-308): running -> disabled
                // "Calibrating"; done -> "Completed" closes on click
                // (:327-330); idle with nothing selected -> disabled
                // "No step selected"; otherwise "Start Calibration".
                CxButton {
                    anchors.bottom: parent.bottom
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottomMargin: 12
                    width: 100
                    height: 32
                    cxStyle: CxButton.Style.Primary
                    enabled: !root.caliRunning && (root.caliDone || (!root.noStepSelected && root.inputsValid))
                    text: root.caliRunning ? qsTr("校准中")
                        : root.caliDone ? qsTr("已完成")
                        : root.noStepSelected ? qsTr("未选择步骤")
                        : qsTr("开始校准")
                    onClicked: {
                        if (root.caliDone) {
                            root.close()
                            return
                        }
                        root.startCali()
                    }
                }
            }
        }

        // ---- Progress (OWzx extension kept: the mock calibration reports
        // live progress; upstream reads the device state instead) ----
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingXS
            visible: !root.localRange && root.calibrationVm
                     && (root.caliRunning || root.calibrationVm.progress > 0)

            RowLayout {
                Layout.fillWidth: true
                Text {
                    text: root.caliRunning ? qsTr("校准进行中，请勿移动打印机…")
                        : root.caliDone ? qsTr("校准完成！")
                        : qsTr("进度")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeSM
                }
                Item { Layout.fillWidth: true }
                Text {
                    text: root.calibrationVm ? root.calibrationVm.progress + "%" : "0%"
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                }
            }
            CxProgressBar {
                Layout.fillWidth: true
                from: 0; to: 100
                value: root.calibrationVm ? root.calibrationVm.progress : 0
            }
        }

        // Phase 125 (CALIB-02): calibration sweep range inputs (start/end/step).
        // Defaults come from the selected CalibrationType (Phase 124 hardcoded
        // seeds); the user can override before starting. The edited values flow
        // CalibrationViewModel -> CalibrationService::setCalibParams ->
        // startSlice. Shown only when idle and a software-sliceable mode
        // WITHOUT dialog metadata is selected (hardware modes and the WP3
        // printer-preset modes have their own sections).
        ColumnLayout {
            id: rangeSection
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            visible: (!root.calibrationVm || !root.calibrationVm.isRunning)
                     && root.calibrationVm && root.calibrationVm.selectedCategory === "slice"
                     && !root.calibrationVm.printerPresetWriteSupported

            Text {
                text: qsTr("校准范围")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
                font.bold: true
            }
            Text {
                text: (root.paTower || root.paLine || root.paPattern) ? qsTr("设置压力提前（PA）范围和步长。")
                      : root.retractTower ? qsTr("设置回抽长度范围和步长（mm）。")
                      : root.volumeTower ? qsTr("设置体积速度范围（mm³/s）。塔每升高 1 mm，流量增加一个步长。")
                      : root.vfaTower ? qsTr("设置外墙速度范围和步长（mm/s）。")
                      : root.temperatureTower ? qsTr("从高温向低温打印，每段降低 5°C。")
                                            : qsTr("编辑扫描范围（起始 / 结束 / 步长），覆盖默认值")
                color: Theme.borderActive
                font.pixelSize: Theme.fontSizeXS
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
            }

            Loader {
                objectName: "temperatureModelPicker"
                Layout.fillWidth: true
                active: root.temperatureTower && root.calibrationVm.beltPrinter
                onActiveChanged: if (root.temperatureTower) root.reloadParams()
                visible: active
                sourceComponent: modelPicker
            }
            Text {
                visible: root.temperatureTower && root._paramError !== ""
                text: root._paramError
                color: Theme.statusError
                font.pixelSize: Theme.fontSizeXS
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
            }
            CxComboBox {
                id: temperatureMaterial
                objectName: "temperatureMaterial"
                visible: root.temperatureTower
                Layout.fillWidth: true
                model: root.temperatureTower ? root.calibrationVm.temperatureRangeChoices() : []
                onActivated: function(index) { root.calibrationVm.selectTemperatureRange(index) }
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                // Start
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingXS
                    Text { text: qsTr("起始"); color: Theme.borderActive; font.pixelSize: Theme.fontSizeXS }
                    CalibrationNumberField {
                        id: rangeStartField
                        objectName: "calibrationRangeStart"
                        onTextEdited: if (root.temperatureTower) temperatureMaterial.currentIndex = temperatureMaterial.count - 1
                        Layout.fillWidth: true
                        value: root.calibrationVm ? root.calibrationVm.calibStart : 0
                        precision: root.temperatureTower ? 0 : 3
                        minimum: 0
                        onEditingFinished: {
                            if (root.calibrationVm && validNumber)
                                root.calibrationVm.calibStart = parsedValue
                        }
                    }
                }

                // End
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingXS
                    Text { text: qsTr("结束"); color: Theme.borderActive; font.pixelSize: Theme.fontSizeXS }
                    CalibrationNumberField {
                        id: rangeEndField
                        objectName: "calibrationRangeEnd"
                        onTextEdited: if (root.temperatureTower) temperatureMaterial.currentIndex = temperatureMaterial.count - 1
                        Layout.fillWidth: true
                        value: root.calibrationVm ? root.calibrationVm.calibEnd : 0
                        precision: root.temperatureTower ? 0 : 3
                        minimum: 0
                        onEditingFinished: {
                            if (root.calibrationVm && validNumber)
                                root.calibrationVm.calibEnd = parsedValue
                        }
                    }
                }

                // Step
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingXS
                    Text { text: qsTr("步长"); color: Theme.borderActive; font.pixelSize: Theme.fontSizeXS }
                    CalibrationNumberField {
                        id: rangeStepField
                        objectName: "calibrationRangeStep"
                        readOnly: root.temperatureTower
                        Layout.fillWidth: true
                        value: root.calibrationVm ? root.calibrationVm.calibStep : 0
                        precision: root.temperatureTower ? 0 : 4
                        minimum: 0.0001
                        onEditingFinished: {
                            if (root.calibrationVm && validNumber)
                                root.calibrationVm.calibStep = parsedValue
                        }
                    }
                }
            }

            GridLayout {
                visible: root.paPattern
                Layout.fillWidth: true
                columns: 2
                columnSpacing: Theme.spacingMD
                rowSpacing: Theme.spacingXS

                Text {
                    id: accelerationLabel
                    text: qsTr("加速度（mm/s²）")
                    color: Theme.borderActive
                    font.pixelSize: Theme.fontSizeXS
                }
                CxTextField {
                    id: paAccelerations
                    objectName: "paAccelerations"
                    Accessible.name: accelerationLabel.text
                    Layout.fillWidth: true
                    placeholderText: "1000,2000"
                    onTextEdited: root.commitPatternFields()
                    onEditingFinished: root.commitPatternFields()
                }
                Text {
                    id: speedLabel
                    text: qsTr("速度（mm/s）")
                    color: Theme.borderActive
                    font.pixelSize: Theme.fontSizeXS
                }
                CxTextField {
                    id: paSpeeds
                    objectName: "paSpeeds"
                    Accessible.name: speedLabel.text
                    Layout.fillWidth: true
                    placeholderText: "60,100"
                    onTextEdited: root.commitPatternFields()
                    onEditingFinished: root.commitPatternFields()
                }
                Text {
                    Layout.columnSpan: 2
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: qsTr("多个数值用英文逗号分隔，留空使用默认值。")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeXS
                }
            }
            CxCheckBox {
                objectName: "paPrintNumbers"
                visible: root.paLine || root.paPattern
                enabled: root.paLine
                text: qsTr("打印数字")
                checked: root.paPattern || root._paLinePrintNumbers
                onToggled: root.calibrationVm.setCalibParam("print_numbers", checked)
            }
            CxCheckBox {
                id: towerResize
                objectName: root.vfaTower ? "vfaNozzleScale" : "temperatureNozzleScale"
                visible: root.temperatureTower || root.vfaTower
                text: qsTr("按喷嘴直径自动缩放")
                checked: root.localTower && root.calibrationVm.calibParam("nozzle_based_resize")
                onToggled: root.calibrationVm.setCalibParam("nozzle_based_resize", checked)
            }
            CxCheckBox {
                objectName: "vfaAutoAdjust"
                visible: root.vfaTower
                enabled: towerResize.checked
                text: qsTr("按耗材流量上限自动调整层高")
                checked: root.vfaTower && root.calibrationVm.vfaAutoAdjust
                onToggled: root.calibrationVm.vfaAutoAdjust = checked
            }
            Text {
                visible: root.localRange && root._paramError !== ""
                Layout.fillWidth: true
                color: Theme.statusError
                wrapMode: Text.WordWrap
                text: root._paramError
            }
            CxButton {
                objectName: root.paLine ? "paLineStartButton"
                            : root.paPattern ? "paPatternStartButton"
                            : root.paTower ? "paStartButton"
                            : root.retractTower ? "retractionStartButton"
                            : root.volumeTower ? "volumeStartButton"
                            : root.vfaTower ? "vfaStartButton" : "temperatureStartButton"
                visible: root.localRange
                Layout.alignment: Qt.AlignRight
                text: qsTr("开始校准")
                cxStyle: CxButton.Style.Primary
                enabled: root.inputsValid && root._paramError === "" && !root.caliRunning
                onClicked: {
                    if (!root.commitPatternFields())
                        return
                    if (root.paPattern && !root.calibrationVm.calibParam("print_numbers")
                        && !root.calibrationVm.setCalibParam("print_numbers", true))
                        return
                    root.calibrationVm.startCalibration()
                    if (root.calibrationVm.isRunning)
                        root.close()
                }
            }
        }

        // WP3: metadata-driven dialog parameters for the printer-preset
        // modes (Input Shaping frequency / damping, cornering). Every field,
        // choice list and validation rule comes from the view model /
        // service metadata -- zero business logic here (upstream
        // Input_Shaping_Freq/Damp_Test_Dlg + Cornering_Test_Dlg).
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            visible: (!root.calibrationVm || !root.calibrationVm.isRunning)
                     && root.calibrationVm && root.calibrationVm.printerPresetWriteSupported

            Text {
                text: qsTr("校准参数")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
                font.bold: true
            }

            Repeater {
                id: paramRepeater
                model: root._paramRows

                delegate: RowLayout {
                    id: paramRow
                    readonly property bool validNumber: paramField.validNumber
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: Theme.spacingMD

                    visible: !paramRow.modelData.isChoice && !paramRow.modelData.isModel

                    Text {
                        text: paramRow.modelData.label
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeSM
                        Layout.preferredWidth: 110
                    }

                    CalibrationNumberField {
                        id: paramField
                        Layout.fillWidth: true
                        value: paramRow.visible && root.calibrationVm
                               ? root.calibrationVm.calibParam(paramRow.modelData.id).valueOf() : 0
                        precision: paramRow.modelData.decimals
                        maxDecimals: 6
                        onEditingFinished: {
                            if (root.calibrationVm && validNumber)
                                root.calibrationVm.setCalibParam(paramRow.modelData.id, parsedValue)
                        }
                    }

                    Text {
                        visible: paramRow.modelData.unit !== ""
                        text: paramRow.modelData.unit
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSizeXS
                        Layout.preferredWidth: 24
                    }
                }
            }

            // Shaper type choice row (dialect-filtered, Disable excluded).
            RowLayout {
                visible: root._paramRows.some(function (r) { return r.isChoice })
                Layout.fillWidth: true
                spacing: Theme.spacingMD

                Text {
                    text: qsTr("整形器类型")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                    Layout.preferredWidth: 110
                }

                CxComboBox {
                    Layout.fillWidth: true
                    model: root.calibrationVm ? root.calibrationVm.shaperTypeChoices() : []
                    currentIndex: {
                        var choices = root.calibrationVm ? root.calibrationVm.shaperTypeChoices() : []
                        var current = root.calibrationVm ? String(root.calibrationVm.calibParam("shaper_type")) : ""
                        return choices.indexOf(current) >= 0 ? choices.indexOf(current) : 0
                    }
                    onActivated: function (i) {
                        if (!root.calibrationVm) return
                        var choices = root.calibrationVm.shaperTypeChoices()
                        if (i >= 0 && i < choices.length)
                            root.calibrationVm.setCalibParam("shaper_type", choices[i])
                    }
                }
            }

            Loader {
                Layout.fillWidth: true
                active: root._paramRows.some(function (r) { return r.isModel })
                visible: active
                sourceComponent: modelPicker
            }

            // Live validation + the non-blocking cornering high-value note
            // (upstream on_start MessageDialogs). Start refuses on error --
            // the VM guards the same rule.
            Text {
                visible: root._paramError !== ""
                text: root._paramError
                color: Theme.statusError
                font.pixelSize: Theme.fontSizeXS
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
            }
            Text {
                visible: root._paramWarning !== ""
                text: root._paramWarning
                color: Theme.textTertiary
                font.pixelSize: Theme.fontSizeXS
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
            }
        }
    }
}
