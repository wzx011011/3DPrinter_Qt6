import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Layouts
import OWzx

// PreferencesDialog.qml — upstream hosts Preferences as a modal dialog opened
// from the menu (Preferences.cpp / MainFrame), NOT as a workflow tab (the
// upstream TAB_ID set has 7 tabs). Converted from the former PreferencesPage
// (2026-10-19): same body, CxDialog chrome.
// UI-review fix (2026-12-19): the old header comment claimed settings "apply
// immediately with no transaction" — that is NOT how it works. The
// SettingsViewModel keeps a DRAFT: edits mutate draft properties, 应用
// (applyPreferences) persists them, 取消 (cancelPreferences) reloads the
// store (rolling the draft back, without closing). The three AppSettings-
// backed switches below are folded into the same semantics via the
// _direct* draft helpers.
CxDialog {
    id: root
    objectName: "preferencesDialog"
    dialogTitle: qsTr("偏好设置")
    width: 920
    height: 640
    required property var settingsVm
    readonly property var cameraDragActions: [qsTr("无"), qsTr("平移"), qsTr("旋转")]

    AboutDialog {
        id: aboutDlg
    }

    // Q11-⑤: single source of truth for shortcut documentation. The
    // KBShortcutsDialog data tables (aligned with main.qml's real Shortcut
    // registrations and upstream KBShortcutsDialog.cpp pages) are rendered
    // by the dialog itself and by the shortcuts preference page below — no
    // second hand-copied table exists. This invisible instance is that data
    // source; it is never opened from here.
    KBShortcutsDialog {
        id: shortcutsCatalog
        visible: false
    }

    // UI-review fix (2026-12-19): switching to the 《关于》 category used to
    // AUTO-OPEN the About modal — arrow-key/Tab browsing through the sidebar
    // detonated a dialog mid-navigation, and closing it left the content area
    // blank. The category now renders an inline summary plus an explicit
    // launcher button (see prefCategory === 10 below).

    // Advanced-category diagnostics entries (upstream MainFrame hosts these
    // launchers in Preferences). NetworkTestDialog drives the real Backend
    // DNS+HTTPS probe; TroubleshootDialog is the device diagnostics walkthrough.
    NetworkTestDialog {
        id: networkTestDialog
        // Required properties must be wired or Qt 6 aborts the whole page
        // creation (blank page); same wiring as main.qml:1219.
        networkVm: Backend.monitorViewModel
    }

    TroubleshootDialog {
        id: troubleshootDialog
        monitorVm: Backend.monitorViewModel
    }

    // Dead-control elimination: the update check drives the real
    // Backend.checkForUpdates release query (upstream Help > Check for
    // Update, MainFrame.cpp:2950-2953); the result lands here.
    property string updateCheckMessage: qsTr("点击“检查更新”获取最新版本信息。")
    property bool updateCheckOk: false

    // ── UI-review P1 fix (2026-12-19): transaction for the direct switches ──
    // enable_multi_machine / enable_speed_dial / keep_painting used to write
    // AppSettings IMMEDIATELY on toggle — outside the settingsVm draft→apply/
    // cancel transaction, so 取消 and 恢复默认 could not roll them back. They
    // now bind to QML drafts that commit on 应用 and reload from the store on
    // 取消 (exactly what cancelPreferences does for VM-managed keys).
    property bool _mmEnabled: false
    property bool _sdEnabled: true
    property bool _kpEnabled: false
    property bool _psdEnabled: true

    function _parseLocaleNumber(raw) {
        const s = String(raw === undefined || raw === null ? "" : raw).trim().replace(",", ".")
        return s.length > 0 ? Number(s) : NaN
    }

    function _readDirectSettings() {
        function asBool(v, dflt) {
            return v === true || v === "true" ? true
                 : v === false || v === "false" ? false : dflt
        }
        _mmEnabled = asBool(AppSettings.value("enable_multi_machine", false), false)
        _sdEnabled = asBool(AppSettings.value("enable_speed_dial", true), true)
        _kpEnabled = asBool(AppSettings.value("keep_painting", false), false)
        _psdEnabled = (typeof Backend !== "undefined" && Backend && Backend.editorViewModel)
                      ? Backend.editorViewModel.primitiveSizeDialogEnabled() : true
    }

    function _commitDirectSettings() {
        AppSettings.setValue("enable_multi_machine", _mmEnabled)
        AppSettings.setValue("enable_speed_dial", _sdEnabled)
        AppSettings.setValue("keep_painting", _kpEnabled)
        if (typeof Backend !== "undefined" && Backend && Backend.editorViewModel)
            Backend.editorViewModel.setPrimitiveSizeDialogEnabled(_psdEnabled)
    }

    // Same rollback semantics as SettingsViewModel::cancelPreferences: reload
    // the last committed store state into the draft.
    function _rollbackDirectSettings() {
        _readDirectSettings()
    }

    onOpened: _readDirectSettings()

    // Closing via Escape or the title-bar X rejects the dialog; roll back any
    // unapplied draft edits so live UI state never diverges from the store.
    onRejected: {
        if (root.settingsVm)
            root.settingsVm.cancelPreferences()
        root._rollbackDirectSettings()
    }

    Connections {
        target: Backend
        function onUpdateCheckFinished(ok, available, message) {
            root.updateCheckOk = ok
            root.updateCheckMessage = message
        }
    }


    Rectangle { anchors.fill: parent; color: Theme.bgBase }

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // Sidebar categories
        Rectangle {
            Layout.preferredWidth: 200; Layout.fillHeight: true; color: Theme.bgInset

            Column {
                anchors.fill: parent; anchors.topMargin: 12; spacing: 2

                Repeater {
                    // Upstream TabCtrl entries are plain text, no icons
                    // (Preferences.cpp:1487-1489 AppendItem(_L("General")) ...).
                    model: [
                        qsTr("通用"),
                        qsTr("外观"),
                        qsTr("语言"),
                        qsTr("快捷键"),
                        qsTr("打印机"),
                        qsTr("账号与隐私"),
                        qsTr("更新"),
                        qsTr("高级"),
                        qsTr("开发者"),
                        qsTr("AI 助手"),
                        qsTr("关于")
                    ]
                    delegate: Rectangle {
                        id: categoryRow
                        required property var modelData
                        required property int index
                        objectName: "preferenceCategory" + index
                        activeFocusOnTab: true
                        Accessible.role: Accessible.PageTab
                        Accessible.name: modelData
                        Accessible.selected: root.settingsVm.prefCategory === index
                        Accessible.onPressAction: root.settingsVm.setPrefCategory(index)
                        Keys.onReturnPressed: root.settingsVm.setPrefCategory(index)
                        Keys.onSpacePressed: root.settingsVm.setPrefCategory(index)
                        border.color: activeFocus ? Theme.borderFocus : "transparent"
                        width: parent.width - 12; x: 6; height: 36; radius: 4
                        // Phase 241 (PAGE-04): developerMode gates the
                        // Developer category — the toggle now has a real
                        // consumer (upstream hides debug surfaces the same
                        // way behind the debug build flag).
                        visible: index !== 8 || root.settingsVm.developerMode
                        // Upstream selection is text-only: SetItemBold plus
                        // StateColor #6B6B6C (unselected) / #363636 (selected),
                        // font Body_14 (Preferences.cpp:1477, 1487-1501). No row
                        // fill or border. Theme mapping for the neutralized
                        // palette: textSecondary = unselected role,
                        // textPrimary + bold = selected role; fontSizeLG = 14.
                        color: "transparent"

                        Text {
                            anchors.verticalCenter: parent.verticalCenter
                            anchors.left: parent.left; anchors.leftMargin: 12
                            text: categoryRow.modelData
                            color: root.settingsVm.prefCategory === categoryRow.index ? Theme.textPrimary : Theme.textSecondary
                            font.pixelSize: Theme.fontSizeLG
                            font.bold: root.settingsVm.prefCategory === categoryRow.index
                        }
                        TapHandler { onTapped: root.settingsVm.setPrefCategory(categoryRow.index) }
                    }
                }
            }
        }

        // Content area
        Rectangle {
            Layout.fillWidth: true; Layout.fillHeight: true; color: Theme.bgBase

            ColumnLayout {
                anchors.fill: parent; anchors.margins: 24; spacing: 16

                // Pages scroll; the footer stays pinned below (the General
                // page alone is ~700px against a 548px content area, which
                // used to push 自动消失时间 onto the frame line and the
                // 恢复默认/取消/应用 row outside the sheet entirely).
                Flickable {
                    id: prefPagesScroll
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    contentHeight: pagesColumn.implicitHeight
                    boundsBehavior: Flickable.StopAtBounds

                    Connections {
                        target: root.settingsVm
                        function onPrefCategoryChanged() { prefPagesScroll.contentY = 0 }
                    }

                    ColumnLayout {
                        id: pagesColumn
                        width: prefPagesScroll.width
                        spacing: 16

                // No page-level title or separator: upstream scrolls straight
                // into the group title rows (create_item_title,
                // Preferences.cpp:244-256).

                // General settings (对齐上游 PreferencesDialog create_general_page, index=0)
                ColumnLayout {
                    visible: root.settingsVm.prefCategory === 0
                    Layout.fillWidth: true; spacing: 16

                    // Show home page on startup
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("启动时显示主页"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxSwitch {
                            checked: root.settingsVm.showHomePage
                            onToggled: root.settingsVm.setShowHomePage(checked)
                        }
                    }

                    // Multi-device tab (upstream enable_multi_machine, default
                    // off: MainFrame.cpp:1330 gates TAB_ID_MULTI_DEVICE the
                    // same way; default experience shows the Device tab only).
                    // UI-review P1 fix: drafts through the apply/cancel
                    // transaction instead of writing the store per toggle.
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("启用多设备页签"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180; wrapMode: Text.WordWrap }
                        CxSwitch {
                            checked: root._mmEnabled
                            onToggled: root._mmEnabled = checked
                        }
                    }

                    // Speed Dial keyboard shortcut (upstream
                    // enable_speed_dial, default on: GUI_App.cpp:2850;
                    // Preferences.cpp:1824 "Open the Speed Dial from the
                    // keyboard"). Space opens the command palette from any
                    // page while enabled (main.qml window Shortcut).
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("键盘打开 Speed Dial（命令面板）"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180; wrapMode: Text.WordWrap }
                        CxSwitch {
                            checked: root._sdEnabled
                            onToggled: root._sdEnabled = checked
                        }
                    }

                    // Keep-painting preference (upstream keep_painting,
                    // Preferences.cpp:2368; default off). Gates painting
                    // remap after mesh-changing operations (boolean etc.).
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("网格变更后保留涂装"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180; wrapMode: Text.WordWrap }
                        CxSwitch {
                            checked: root._kpEnabled
                            onToggled: root._kpEnabled = checked
                        }
                    }

                    // Primitive size dialog (upstream
                    // enable_primitive_size_dialog, default on:
                    // AppConfig.cpp:708-709; Preferences.cpp:1892 toggle).
                    // Adding a primitive asks for its dimensions unless this
                    // is off; "Don't show again" in the dialog flips the same
                    // store.
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("添加原始体时询问尺寸"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxSwitch {
                            checked: root._psdEnabled
                            onToggled: root._psdEnabled = checked
                        }
                    }

                    // Default page
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("默认页面"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        Row {
                            spacing: 4
                            Repeater {
                                model: [qsTr("主页"), qsTr("准备")]
                                // UI-review fix (2026-12-19): fixed-width
                                // Rectangle+MouseArea chip → CxButton Segment
                                // (content-sized, keyboard focus, hover and
                                // disabled states).
                                delegate: CxButton {
                                    required property var modelData
                                    required property int index
                                    cxStyle: CxButton.Style.Segment
                                    selected: root.settingsVm.defaultPage === index
                                    text: modelData
                                    onClicked: root.settingsVm.setDefaultPage(index)
                                }
                            }
                        }
                    }

                    // Units
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("单位"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        Row {
                            spacing: 4
                            Repeater {
                                model: [qsTr("公制 (mm)"), qsTr("英制 (inch)")]
                                // UI-review fix (2026-12-19): → CxButton Segment.
                                delegate: CxButton {
                                    required property var modelData
                                    required property int index
                                    cxStyle: CxButton.Style.Segment
                                    selected: root.settingsVm.units === index
                                    text: modelData
                                    onClicked: root.settingsVm.setUnits(index)
                                }
                            }
                        }
                    }

                    // User role row removed (Phase 241 PAGE-04): no upstream
                    // Preferences mapping and no consumer — dead UI must go.

                    // Auto-save / periodic backup（对齐上游 backup_switch，
                    // Preferences.cpp:1179 "Backup your project periodically
                    // for restoring from the occasional crash"）。
                    // Phase 241 (PAGE-04) honest semantics: OWzx writes a
                    // project snapshot to the app-data backup directory every
                    // N minutes while there are unsaved changes (delta from
                    // the upstream seconds-level crash backup timer — the
                    // label says exactly what this build does).
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("定期备份"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxSwitch {
                            checked: root.settingsVm.autoSave
                            onToggled: root.settingsVm.setAutoSave(checked)
                        }
                        Text { text: qsTr("每"); color: Theme.textTertiary; font.pixelSize: Theme.fontSizeSM }
                        CxComboBox {
                            objectName: "preferencesBackupInterval"
                            Layout.preferredWidth: 96
                            model: {
                                const values = ["5", "10", "15", "30"]
                                const current = String(root.settingsVm.autoSaveInterval)
                                return values.includes(current) ? values : values.concat(current)
                            }
                            currentIndex: model.indexOf(String(root.settingsVm.autoSaveInterval))
                            enabled: root.settingsVm.autoSave
                            onActivated: root.settingsVm.setAutoSaveInterval(parseInt(model[currentIndex]))
                        }
                        Text { text: qsTr("分钟"); color: Theme.textTertiary; font.pixelSize: Theme.fontSizeSM }
                    }

                    Text {
                        // notYetEffectiveHint: this setting IS effective (a
                        // real backup file lands in AppData/backup); the hint
                        // documents the upstream interval-semantics delta.
                        text: qsTr("开启后，每 N 分钟将未保存的项目快照写入应用数据 backup 目录（上游为秒级崩溃备份；本版本为分钟级定期备份）。")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeXS
                        wrapMode: Text.Wrap
                        Layout.preferredWidth: 500
                    }

                    // The committed switch gates the startup probe in
                    // BackendContextUpdate.cpp (upstream GUI_App.cpp:1145-1152
                    // fires check_new_version_sf() on every launch; the switch
                    // is the OWzx preference surface). Disabled = no request.
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("启动时检查更新"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxSwitch {
                            checked: root.settingsVm.checkUpdates
                            onToggled: root.settingsVm.setCheckUpdates(checked)
                        }
                    }

                    // STEP import (upstream Preferences import_export group:
                    // enable_step_mesh_setting, linear_deflection [0.001, 0.1],
                    // angle_deflection [0.01, 1], is_split_compound).
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("导入 STEP 文件时显示选项"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxSwitch {
                            checked: root.settingsVm.stepMeshDialogEnabled
                            onToggled: root.settingsVm.setStepMeshDialogEnabled(checked)
                        }
                    }
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("STEP 导入：线性偏差"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxTextField {
                            Layout.preferredWidth: 100
                            text: Number(root.settingsVm.stepLinearDeflection).toFixed(3)
                            onEditingFinished: {
                                const v = root._parseLocaleNumber(text)
                                if (isFinite(v))
                                    root.settingsVm.setStepLinearDeflection(v)
                                text = Qt.binding(function() { return Number(root.settingsVm.stepLinearDeflection).toFixed(3) })
                            }
                        }
                        Text { text: "mm"; color: Theme.textTertiary; font.pixelSize: Theme.fontSizeSM }
                    }
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("STEP 导入：角度偏差"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxTextField {
                            Layout.preferredWidth: 100
                            text: Number(root.settingsVm.stepAngleDeflection).toFixed(2)
                            onEditingFinished: {
                                const v = root._parseLocaleNumber(text)
                                if (isFinite(v))
                                    root.settingsVm.setStepAngleDeflection(v)
                                text = Qt.binding(function() { return Number(root.settingsVm.stepAngleDeflection).toFixed(2) })
                            }
                        }
                    }
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("STEP 导入：拆分为多个对象"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxSwitch {
                            checked: root.settingsVm.stepSplitCompound
                            onToggled: root.settingsVm.setStepSplitCompound(checked)
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        Layout.leftMargin: 196
                        text: qsTr("偏差越小网格质量越高，但处理时间更长。作为导入对话框的默认值；关闭导入对话框时直接使用。")
                        color: Theme.textSecondary; font.pixelSize: Theme.fontSizeXS; wrapMode: Text.Wrap
                        Layout.preferredWidth: 320
                    }

                    // Notification preferences（对齐上游 notification_manager preferences）
                    // R1B-14: section titles live on the theme-following content
                    // pane, so they take content tokens (textPrimary) — chromeText
                    // is pinned near-white (#fefefe light row of ThemeTokens) and
                    // only pairs with dark chrome panels (0ecf1da lesson).
                    Text {
                        text: qsTr("通知设置")
                        color: Theme.textPrimary; font.pixelSize: Theme.fontSize13; font.bold: true
                        Layout.topMargin: 8
                    }

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("配置通知的显示方式和自动消失行为。通知将在切片完成、导出等操作时弹出。")
                        color: Theme.textSecondary; font.pixelSize: Theme.fontSizeXS; wrapMode: Text.Wrap
                        Layout.preferredWidth: 500
                        Layout.bottomMargin: 4
                    }

                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("启用通知"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxSwitch {
                            checked: root.settingsVm.notificationsEnabled
                            onToggled: root.settingsVm.setNotificationsEnabled(checked)
                        }
                    }

                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("显示提示"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxSwitch {
                            checked: root.settingsVm.hintsEnabled
                            enabled: root.settingsVm.notificationsEnabled
                            onToggled: root.settingsVm.setHintsEnabled(checked)
                        }
                    }

                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("显示进度通知"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxSwitch {
                            checked: root.settingsVm.showProgressNotifications
                            enabled: root.settingsVm.notificationsEnabled
                            onToggled: root.settingsVm.setShowProgressNotifications(checked)
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        Layout.leftMargin: 196
                        text: qsTr("关闭后将不再显示切片进度弹窗，切片完成后仍会通知。")
                        color: Theme.textSecondary; font.pixelSize: Theme.fontSizeXS; wrapMode: Text.Wrap
                        Layout.preferredWidth: 320
                    }

                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("自动消失时间"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxComboBox {
                            model: ["3s", "5s", "8s", "10s", "15s"]
                            currentIndex: {
                                var secs = root.settingsVm.autoDismissSec
                                if (secs <= 3) return 0
                                if (secs <= 5) return 1
                                if (secs <= 8) return 2
                                if (secs <= 10) return 3
                                return 4
                            }
                            onActivated: (index) => {
                                var values = [3, 5, 8, 10, 15]
                                root.settingsVm.setAutoDismissSec(values[index])
                            }
                        }
                    }

                    Text {
                        text: qsTr("区域、云同步和设备上传依赖未迁移的网络服务，当前不可用。")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeXS
                        wrapMode: Text.Wrap
                        Layout.preferredWidth: 500
                    }

                    Text {
                        text: qsTr("切片")
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeMD
                        font.bold: true
                    }
                    RowLayout {
                        spacing: 16
                        Text {
                            id: autoSliceEnabledLabel
                            text: qsTr("修改后自动切片")
                            color: Theme.textSecondary
                            font.pixelSize: Theme.fontSizeMD
                            Layout.preferredWidth: 180
                            wrapMode: Text.Wrap
                        }
                        CxSwitch {
                            objectName: "preferencesAutoSliceEnabledSwitch"
                            Accessible.name: autoSliceEnabledLabel.text
                            checked: root.settingsVm.autoSliceEnabled
                            onToggled: root.settingsVm.setAutoSliceEnabled(checked)
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("仅对当前盘自动切片，拖动期间暂停。")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeXS
                        wrapMode: Text.Wrap
                    }
                    RowLayout {
                        spacing: 16
                        enabled: root.settingsVm.autoSliceEnabled
                        Text {
                            id: autoSlicePrepareLabel
                            text: qsTr("在准备页面自动切片")
                            color: enabled ? Theme.textSecondary : Theme.textDisabled
                            font.pixelSize: Theme.fontSizeMD
                            Layout.preferredWidth: 180
                            wrapMode: Text.Wrap
                        }
                        CxSwitch {
                            objectName: "preferencesAutoSlicePrepareSwitch"
                            Accessible.name: autoSlicePrepareLabel.text
                            checked: root.settingsVm.autoSlicePrepare
                            onToggled: root.settingsVm.setAutoSlicePrepare(checked)
                        }
                    }
                    RowLayout {
                        spacing: 16
                        enabled: root.settingsVm.autoSliceEnabled
                        Text {
                            id: autoSlicePreviewLabel
                            text: qsTr("在预览页面自动切片")
                            color: enabled ? Theme.textSecondary : Theme.textDisabled
                            font.pixelSize: Theme.fontSizeMD
                            Layout.preferredWidth: 180
                            wrapMode: Text.Wrap
                        }
                        CxSwitch {
                            objectName: "preferencesAutoSlicePreviewSwitch"
                            Accessible.name: autoSlicePreviewLabel.text
                            checked: root.settingsVm.autoSlicePreview
                            onToggled: root.settingsVm.setAutoSlicePreview(checked)
                        }
                    }
                    RowLayout {
                        spacing: 16
                        enabled: root.settingsVm.autoSliceEnabled
                        Text {
                            id: autoSliceDelayLabel
                            text: qsTr("自动切片延迟")
                            color: enabled ? Theme.textSecondary : Theme.textDisabled
                            font.pixelSize: Theme.fontSizeMD
                            Layout.preferredWidth: 180
                            wrapMode: Text.Wrap
                        }
                        CxSpinBox {
                            id: autoSliceDelayInput
                            objectName: "preferencesAutoSliceDelayInput"
                            Accessible.name: autoSliceDelayLabel.text
                            editable: true
                            from: 0
                            to: 60000
                            stepSize: 500
                            value: root.settingsVm.autoSliceDelayMs
                            suffix: qsTr("秒")
                            Layout.preferredWidth: 120
                            validator: DoubleValidator {
                                locale: autoSliceDelayInput.locale.name
                                bottom: autoSliceDelayInput.from / 1000
                                top: autoSliceDelayInput.to / 1000
                                decimals: 3
                                notation: DoubleValidator.StandardNotation
                            }
                            textFromValue: function(milliseconds, locale) {
                                const decimals = milliseconds % 100 === 0 ? 1 : 3
                                return (milliseconds / 1000).toLocaleString(locale, "f", decimals)
                            }
                            valueFromText: function(text, locale) {
                                try {
                                    return Math.round(Number.fromLocaleString(locale, text) * 1000)
                                } catch (error) {
                                    return autoSliceDelayInput.value
                                }
                            }
                            onValueModified: root.settingsVm.setAutoSliceDelayMs(value)
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        enabled: root.settingsVm.autoSliceEnabled
                        text: qsTr("延迟设为 0 秒时，在修改后立即安排切片。")
                        color: enabled ? Theme.textSecondary : Theme.textDisabled
                        font.pixelSize: Theme.fontSizeXS
                        wrapMode: Text.Wrap
                    }
                }

                // Appearance settings (shown when index=1)
                ColumnLayout {
                    visible: root.settingsVm.prefCategory === 1
                    Layout.fillWidth: true; spacing: 16

                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("界面主题"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 140 }
                        // S6: the theme axis is two-valued (0=dark, 1=light)
                        // since the merged single chain retired Backend's
                        // kThemes 3-tier palette (深蓝/极暗 were dark-shade
                        // palettes with no light-mode story). themeIndex
                        // highlight/set below is unchanged.
                        Repeater {
                            // UI-review fix (2026-12-19): index 0 was labelled
                            // "(默认)" but SettingsViewModel::resetPreferences
                            // restores themeIndex 1 (light, "2026-10-26:
                            // factory default is light") — the default tag
                            // belongs on 浅色. Chips → CxButton Segment.
                            model: [qsTr("深色"), qsTr("浅色 (默认)")]
                            delegate: CxButton {
                                required property var modelData
                                required property int index
                                cxStyle: CxButton.Style.Segment
                                selected: root.settingsVm.themeIndex === index
                                text: modelData
                                onClicked: root.settingsVm.setThemeIndex(index)
                            }
                        }
                    }

                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("字体大小"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 140 }
                        CxSlider {
                            from: 10; to: 16; stepSize: 1; value: root.settingsVm.fontSize
                            Layout.preferredWidth: 200
                            onMoved: root.settingsVm.setFontSize(Math.round(value))
                        }
                        Text { text: root.settingsVm.fontSize + "px"; color: Theme.textSecondary; font.pixelSize: Theme.fontSizeSM }
                    }

                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("界面缩放"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 140 }
                        CxComboBox {
                            model: ["100%","125%","150%","175%","200%"]
                            currentIndex: root.settingsVm.uiScaleIndex
                            onActivated: root.settingsVm.setUiScaleIndex(currentIndex)
                        }
                    }

                    // v5.16 (P17.12): G-code preview prefs — upstream hosts the
                    // "G-code Preview" group in the Graphics pane
                    // (Preferences.cpp:1907-1915).
                    Text {
                        text: qsTr("G-code 预览")
                        color: Theme.textPrimary; font.pixelSize: Theme.fontSizeMD; font.bold: true
                    }
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("变暗下层"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 140 }
                        CxSwitch { checked: root.settingsVm.previewDimPreviousLayers; onToggled: root.settingsVm.setPreviewDimPreviousLayers(checked) }
                    }
                    Text {
                        text: qsTr("在切片预览中拖动层滑块时，将当前层之下的各层渲染为变暗状态，仅当前查看的层保持全亮。")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeXS
                        wrapMode: Text.Wrap
                        Layout.preferredWidth: 400
                    }
                }

                // Language settings (index=2)
                ColumnLayout {
                    id: languageColumn
                    visible: root.settingsVm.prefCategory === 2
                    Layout.fillWidth: true; spacing: 8
                    Repeater {
                        id: languageRepeater
                        model: [qsTr("简体中文"),"English","日本語","한국어","Deutsch","Français"]
                        delegate: Rectangle {
                            id: languageRow
                            required property var modelData
                            required property int index
                            readonly property bool isSelected: root.settingsVm.languageIndex === languageRow.index
                            objectName: "preferenceLanguageRow" + languageRow.index
                            // Keep explicit layout height so ColumnLayout does
                            // not collapse the Rectangle and its MouseArea to 0.
                            Layout.fillWidth: true
                            Layout.preferredHeight: 40
                            implicitHeight: 40
                            radius: Theme.radiusSM
                            activeFocusOnTab: true
                            // Use content-pane tokens rather than dark chromePressed.
                            color: languageRow.isSelected ? Theme.accentSubtle
                                 : langRowMouse.containsMouse ? Theme.bgHover : Theme.bgSurface
                            border.color: languageRow.activeFocus ? Theme.borderFocus
                                        : languageRow.isSelected ? Theme.accent : Theme.borderSubtle
                            border.width: languageRow.activeFocus ? 2 : 1
                            Accessible.role: Accessible.RadioButton
                            Accessible.name: languageRow.modelData
                            Accessible.checkable: true
                            Accessible.checked: languageRow.isSelected
                            Accessible.focusable: true
                            Accessible.focused: languageRow.activeFocus
                            Accessible.onPressAction: {
                                languageRow.forceActiveFocus()
                                root.settingsVm.setLanguageIndex(languageRow.index)
                            }
                            Keys.onReturnPressed: (event) => {
                                root.settingsVm.setLanguageIndex(languageRow.index)
                                event.accepted = true
                            }
                            Keys.onEnterPressed: (event) => {
                                root.settingsVm.setLanguageIndex(languageRow.index)
                                event.accepted = true
                            }
                            Keys.onSpacePressed: (event) => {
                                root.settingsVm.setLanguageIndex(languageRow.index)
                                event.accepted = true
                            }
                            Keys.onUpPressed: (event) => {
                                if (languageRow.index > 0) {
                                    const prev = languageRepeater.itemAt(languageRow.index - 1)
                                    if (prev)
                                        prev.forceActiveFocus()
                                    event.accepted = true
                                }
                            }
                            Keys.onDownPressed: (event) => {
                                if (languageRow.index + 1 < languageRepeater.count) {
                                    const next = languageRepeater.itemAt(languageRow.index + 1)
                                    if (next)
                                        next.forceActiveFocus()
                                    event.accepted = true
                                }
                            }

                            Row {
                                anchors.verticalCenter: parent.verticalCenter
                                anchors.left: parent.left; anchors.leftMargin: 16; spacing: 12
                                Text {
                                    text: languageRow.isSelected ? "✓" : " "
                                    color: Theme.accent; font.pixelSize: Theme.fontSize13; font.bold: true
                                }
                                Text {
                                    text: languageRow.modelData
                                    // Content-pane text token keeps high contrast
                                    // on both light and dark accentSubtle / bgSurface.
                                    color: Theme.textPrimary
                                    font.pixelSize: Theme.fontSize13
                                    font.bold: languageRow.isSelected
                                }
                            }

                            MouseArea {
                                id: langRowMouse
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                onClicked: {
                                    languageRow.forceActiveFocus()
                                    root.settingsVm.setLanguageIndex(languageRow.index)
                                }
                            }
                        }
                    }
                }

                // Shortcuts settings (对齐上游 PreferencesDialog create_key_shortcuts_page, index=3)
                ColumnLayout {
                    visible: root.settingsVm.prefCategory === 3
                    Layout.fillWidth: true; spacing: 12

                    Text {
                        text: qsTr("快捷键绑定")
                        color: Theme.textPrimary; font.pixelSize: Theme.fontSize13; font.bold: true
                    }

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("快捷键列表与《键盘快捷键》总览对话框同源渲染；部分快捷键仅在特定页面生效。")
                        color: Theme.textSecondary; font.pixelSize: Theme.fontSizeXS; wrapMode: Text.Wrap
                        Layout.preferredWidth: 500
                        Layout.bottomMargin: 8
                    }

                    // Q11-⑤: rendered from the KBShortcutsDialog data source
                    // (shortcutsCatalog above) — the single truth that also
                    // feeds the Help-menu dialog and mirrors main.qml's real
                    // Shortcut registrations. The previous hand-copied table
                    // contradicted the actual keymap in several rows (W/E/R
                    // gizmo keys, Ctrl+Shift+X cut, Ctrl+D "clone" vs the real
                    // Delete all) and drifted every time a binding changed.
                    Repeater {
                        model: shortcutsCatalog.groups
                        delegate: ColumnLayout {
                            id: groupSection
                            required property var modelData
                            required property int index
                            Layout.fillWidth: true; spacing: 4

                            Text {
                                text: qsTr("%1 快捷键").arg(groupSection.modelData.name)
                                color: Theme.textMuted; font.pixelSize: Theme.fontSizeSM; font.bold: true
                                Layout.topMargin: groupSection.index === 0 ? 0 : 8
                            }

                            Repeater {
                                model: shortcutsCatalog.shortcutsForGroup(groupSection.modelData.id)
                                delegate: Rectangle {
                                    id: settingsRow
                                    required property var modelData
                                    required property int index
                                    Layout.fillWidth: true; height: 26; radius: Theme.radiusSM
                                    color: index % 2 === 0 ? Theme.bgInset : "transparent"

                                    Row {
                                        anchors.fill: parent; anchors.leftMargin: 12; anchors.rightMargin: 12
                                        spacing: 16
                                        Text {
                                            width: 180; elide: Text.ElideRight
                                            text: settingsRow.modelData.key
                                            // UI-review fix (2026-12-19): chrome
                                            // tokens + a hardcoded "monospace" in
                                            // the content area — content text uses
                                            // content tokens and Theme.fontMono.
                                            color: Theme.textSecondary
                                            font.pixelSize: Theme.fontSizeXS
                                            font.family: Theme.fontMono
                                            anchors.verticalCenter: parent.verticalCenter
                                        }
                                        Text {
                                            text: settingsRow.modelData.desc
                                            color: Theme.textPrimary; font.pixelSize: Theme.fontSizeSM
                                            anchors.verticalCenter: parent.verticalCenter
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                // Printer settings (对齐上游 PreferencesDialog 打印机设置, index=4)
                ColumnLayout {
                    visible: root.settingsVm.prefCategory === 4
                    Layout.fillWidth: true; spacing: 16

                    Text {
                        text: qsTr("默认打印机设置")
                        color: Theme.textPrimary; font.pixelSize: Theme.fontSize13; font.bold: true
                    }

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("配置打印机默认参数。此处设置将作为新项目的初始值。")
                        color: Theme.textSecondary; font.pixelSize: Theme.fontSizeXS; wrapMode: Text.Wrap
                        Layout.preferredWidth: 500
                        Layout.bottomMargin: 8
                    }

                    // 多品牌解锁（feature/lan-device-multibrand）+ 零假数据
                    // 生产契约（2026-12 清除）：演示模式选项仅调试缝
                    // （OWZX_ALLOW_MOCK_BACKEND）可见；生产只读展示真实
                    // 局域网后端。装配点在 BackendContext（读 Device/
                    // Backend），切换后需重启生效——经 backendRestartRequired 提示。
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("设备后端"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxComboBox {
                            id: deviceBackendCombo
                            visible: Backend.mockBackendAllowed === true
                            model: [qsTr("真实局域网（Klipper / Moonraker / Creality LAN）"),
                                    qsTr("演示模式（本地模拟设备）")]
                            currentIndex: root.settingsVm.deviceBackend === "moonraker" ? 0 : 1
                            onActivated: function(activatedIndex) {
                                root.settingsVm.setDeviceBackend(activatedIndex === 0 ? "moonraker" : "mock")
                            }
                        }
                        Text {
                            visible: Backend.mockBackendAllowed !== true
                            text: qsTr("真实局域网（Klipper / Moonraker / Creality LAN）")
                            color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        Layout.leftMargin: 196
                        visible: root.settingsVm.backendRestartRequired
                        text: qsTr("切换设备后端后需重启应用生效")
                        color: Theme.textTertiary; font.pixelSize: Theme.fontSizeXS; wrapMode: Text.Wrap
                        Layout.preferredWidth: 400
                    }

                    // Default nozzle diameter
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("默认喷嘴直径"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        Row {
                            spacing: 4
                            Repeater {
                                model: ["0.2", "0.4", "0.6", "0.8"]
                                // UI-review fix (2026-12-19): → CxButton Segment.
                                delegate: CxButton {
                                    required property var modelData
                                    required property int index
                                    cxStyle: CxButton.Style.Segment
                                    selected: root.settingsVm.defaultNozzleIndex === index
                                    text: modelData
                                    onClicked: root.settingsVm.setDefaultNozzleIndex(index)
                                }
                            }
                        }
                    }

                    // Default bed shape
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("默认热床形状"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        Row {
                            spacing: 4
                            Repeater {
                                model: [qsTr("矩形"), qsTr("圆形")]
                                // UI-review fix (2026-12-19): → CxButton Segment.
                                delegate: CxButton {
                                    required property var modelData
                                    required property int index
                                    cxStyle: CxButton.Style.Segment
                                    selected: root.settingsVm.defaultBedShape === index
                                    text: modelData
                                    onClicked: root.settingsVm.setDefaultBedShape(index)
                                }
                            }
                        }
                    }

                    // v5.12 gap-closure: camera settings (对齐上游 Preferences
                    // General tab, Preferences.cpp:1123-1128).
                    Text {
                        text: qsTr("相机设置")
                        color: Theme.textPrimary; font.pixelSize: Theme.fontSizeMD; font.bold: true
                    }
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("相机风格"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 200 }
                        CxComboBox {
                            objectName: "cameraNavStyleCombo"
                            Accessible.name: qsTr("相机风格")
                            model: [qsTr("默认"), qsTr("触摸板")]
                            currentIndex: root.settingsVm.cameraNavStyle
                            onActivated: index => root.settingsVm.setCameraNavStyle(index)
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: root.settingsVm.cameraNavStyle === 1
                        text: qsTr("无需按鼠标键。按住 Alt 移动以旋转，按住 Shift 移动以平移。")
                        wrapMode: Text.Wrap
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeSM
                    }
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("环绕速度倍率"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 200 }
                        CxTextField {
                            objectName: "cameraOrbitMultiplierInput"
                            Layout.preferredWidth: 120
                            function formattedValue() {
                                return Number(root.settingsVm.cameraOrbitMultiplier).toLocaleString(Qt.locale(), "f", 2)
                            }
                            text: formattedValue()
                            onEditingFinished: {
                                const value = Number(text.trim().replace(",", "."))
                                if (text.trim().length && isFinite(value))
                                    root.settingsVm.setCameraOrbitMultiplier(value)
                                text = Qt.binding(formattedValue)
                            }
                        }
                    }
                    RowLayout {
                        spacing: 16
                        enabled: root.settingsVm.cameraNavStyle === 0
                        Text { text: qsTr("左键拖动"); color: enabled ? Theme.textSecondary : Theme.textDisabled; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 200 }
                        CxComboBox {
                            objectName: "leftMouseDragActionCombo"
                            Layout.preferredWidth: 160
                            model: root.cameraDragActions
                            currentIndex: root.settingsVm.leftMouseDragAction
                            onActivated: index => root.settingsVm.setLeftMouseDragAction(index)
                        }
                    }
                    RowLayout {
                        spacing: 16
                        enabled: root.settingsVm.cameraNavStyle === 0
                        Text { text: qsTr("中键拖动"); color: enabled ? Theme.textSecondary : Theme.textDisabled; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 200 }
                        CxComboBox {
                            objectName: "middleMouseDragActionCombo"
                            Layout.preferredWidth: 160
                            model: root.cameraDragActions
                            currentIndex: root.settingsVm.middleMouseDragAction
                            onActivated: index => root.settingsVm.setMiddleMouseDragAction(index)
                        }
                    }
                    RowLayout {
                        spacing: 16
                        enabled: root.settingsVm.cameraNavStyle === 0
                        Text { text: qsTr("右键拖动"); color: enabled ? Theme.textSecondary : Theme.textDisabled; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 200 }
                        CxComboBox {
                            objectName: "rightMouseDragActionCombo"
                            Layout.preferredWidth: 160
                            model: root.cameraDragActions
                            currentIndex: root.settingsVm.rightMouseDragAction
                            onActivated: index => root.settingsVm.setRightMouseDragAction(index)
                        }
                    }
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("缩放到鼠标位置"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 200 }
                        CxSwitch { checked: root.settingsVm.zoomToMouse; onToggled: root.settingsVm.setZoomToMouse(checked) }
                    }
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("自由相机"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 200 }
                        CxSwitch { checked: root.settingsVm.freeCamera; onToggled: root.settingsVm.setFreeCamera(checked) }
                    }
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("反转滚轮缩放"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 200 }
                        CxSwitch { checked: root.settingsVm.reverseZoom; onToggled: root.settingsVm.setReverseZoom(checked) }
                    }

                    Text {
                        text: qsTr("自动上传需要设备网络通道，当前不可用。")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeXS
                        wrapMode: Text.Wrap
                        Layout.preferredWidth: 400
                    }
                }

                // Updates settings (对齐上游 PreferencesDialog 更新, index=6)
                ColumnLayout {
                    visible: root.settingsVm.prefCategory === 6
                    Layout.fillWidth: true; spacing: 16

                    Text {
                        text: qsTr("软件更新")
                        color: Theme.textPrimary; font.pixelSize: Theme.fontSize13; font.bold: true
                    }

                    // Current version info
                    Rectangle {
                        Layout.fillWidth: true; Layout.preferredHeight: 60; radius: 6
                        // UI-review fix (2026-12-19): chromePressed (a pressed-
                        // state chrome token) as a content-card border → border
                        // token.
                        color: Theme.bgPanel; border.color: Theme.borderSubtle; border.width: 1

                        ColumnLayout {
                            anchors.fill: parent; anchors.margins: 12
                            spacing: 4
                            Text {
                                text: qsTr("当前版本：%1 (Qt6 Edition)").arg(Backend.appVersion)
                                color: Theme.textPrimary; font.pixelSize: Theme.fontSizeMD
                            }
                            Text {
                                text: qsTr("上游基线：OrcaSlicer main branch")
                                color: Theme.textTertiary; font.pixelSize: Theme.fontSizeXS
                            }
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("通道决定检查筛选：稳定版只比较正式发布版本；测试版和开发版优先选取预发布版本，无可选预发布时按最新正式发布提示。结果以每次检查的实际返回为准。")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeXS; wrapMode: Text.Wrap
                        Layout.preferredWidth: 400
                    }

                    // The selection drives the shared release query: the
                    // service captures the channel per request and picks the
                    // semver-maximum per bucket (upstream
                    // check_stable_update_only / prefer_release,
                    // GUI_App.cpp:6735-6748).
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("更新通道"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 200 }
                        Row {
                            spacing: 4
                            Repeater {
                                model: [qsTr("稳定版"), qsTr("测试版"), qsTr("开发版")]
                                // UI-review fix (2026-12-19): → CxButton Segment.
                                delegate: CxButton {
                                    required property var modelData
                                    required property int index
                                    cxStyle: CxButton.Style.Segment
                                    selected: root.settingsVm.updateChannel === index
                                    text: modelData
                                    onClicked: root.settingsVm.setUpdateChannel(index)
                                }
                            }
                        }
                    }

                    // Check now button (dead-control elimination: drives the
                    // real Backend.checkForUpdates release query).
                    CxButton {
                        Layout.preferredWidth: 140
                        cxStyle: CxButton.Style.Primary
                        enabled: !Backend.updateCheckRunning
                        text: Backend.updateCheckRunning ? qsTr("检查中…") : qsTr("检查更新")
                        onClicked: Backend.checkForUpdates()
                    }

                    Text {
                        Layout.fillWidth: true
                        text: root.updateCheckMessage
                        color: root.updateCheckOk ? Theme.statusSuccess : Theme.textSecondary
                        font.pixelSize: Theme.fontSizeXS; wrapMode: Text.Wrap
                        Layout.preferredWidth: 400
                    }
                }

                // Account & Privacy settings (对齐上游 PreferencesDialog 账号与隐私, index=5)
                ColumnLayout {
                    visible: root.settingsVm.prefCategory === 5
                    Layout.fillWidth: true; spacing: 16

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("账号、隐私和云端备份依赖云服务，当前不可用。")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeXS
                        wrapMode: Text.Wrap
                        Layout.preferredWidth: 400
                    }
                }

                // Advanced settings (对齐上游 PreferencesDialog 高级, index=7)
                ColumnLayout {
                    visible: root.settingsVm.prefCategory === 7
                    Layout.fillWidth: true; spacing: 16

                    // Phase 236 (DLG-01): dialog launchers that upstream hosts
                    // in Preferences (AMS / Firmware / Plugin Manager / Lite
                    // Mode). Each opens the already-instantiated main.qml or
                    // page-local dialog via the BackendContext request
                    // signals. NetworkTestDialog drives the real Backend
                    // probe; FirmwareDialog discloses that OTA is not
                    // integrated instead of simulating an update. (Q11-③:
                    // the SpeedLimit launcher is gone with the pure-mock
                    // SpeedLimitDialog.)
                    Text {
                        text: qsTr("工具与设备对话框")
                        color: Theme.textPrimary; font.pixelSize: Theme.fontSize13; font.bold: true
                    }

                    // UI-review fix (2026-12-19): the five launchers sat in a
                    // non-wrapping RowLayout — long de/fr labels overflowed
                    // the content edge. Flow wraps instead.
                    Flow {
                        Layout.fillWidth: true
                        spacing: Theme.spacingSM
                        CxButton {
                            cxStyle: CxButton.Style.Secondary
                            text: qsTr("AMS 设置…")
                            onClicked: Backend.showAMSSettingsDialog()
                        }
                        CxButton {
                            cxStyle: CxButton.Style.Secondary
                            text: qsTr("固件…")
                            onClicked: Backend.showFirmwareDialog()
                        }
                        CxButton {
                            cxStyle: CxButton.Style.Secondary
                            text: qsTr("插件管理…")
                            onClicked: Backend.showPluginManagerDialog()
                        }
                        CxButton {
                            cxStyle: CxButton.Style.Secondary
                            text: qsTr("精简模式…")
                            onClicked: Backend.showEnableLiteModeDialog()
                        }
                        CxButton {
                            cxStyle: CxButton.Style.Secondary
                            text: qsTr("擦料塔…")
                            onClicked: Backend.showWipeTowerDialog()
                        }
                    }

                    Flow {
                        Layout.fillWidth: true
                        spacing: Theme.spacingSM
                        CxButton {
                            cxStyle: CxButton.Style.Secondary
                            text: qsTr("网络测试…")
                            onClicked: networkTestDialog.open()
                        }
                        CxButton {
                            cxStyle: CxButton.Style.Secondary
                            text: qsTr("设备排错…")
                            onClicked: troubleshootDialog.open()
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("文件关联和单实例运行依赖未迁移的平台服务，当前不可用。")
                        color: Theme.textSecondary; font.pixelSize: Theme.fontSizeXS; wrapMode: Text.Wrap
                        Layout.preferredWidth: 500
                    }

                    // Low-detail mode row removed (Phase 241 PAGE-04): no
                    // upstream Preferences mapping (enable_reduce_detail does
                    // not exist upstream) and no renderer consumer — dead UI.

                    // Undo stack limit（对齐上游 undo/redo 历史限制）
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("撤销栈上限"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        Row {
                            spacing: 4
                            Repeater {
                                model: [20, 50, 100, 200]
                                // UI-review fix (2026-12-19): → CxButton Segment.
                                delegate: CxButton {
                                    required property var modelData
                                    required property int index
                                    cxStyle: CxButton.Style.Segment
                                    selected: root.settingsVm.undoLimit === modelData
                                    text: modelData
                                    onClicked: root.settingsVm.setUndoLimit(modelData)
                                }
                            }
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("设置撤销/重做的历史记录上限。值越大可回退的操作越多，但占用更多内存。")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeXS
                        wrapMode: Text.Wrap
                        Layout.preferredWidth: 400
                    }

                    // Developer Mode toggle (accessible from Advanced so the
                    // gated Developer category can actually be unlocked).
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("开发者模式"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxSwitch {
                            objectName: "advancedDeveloperModeSwitch"
                            checked: root.settingsVm.developerMode
                            onToggled: root.settingsVm.setDeveloperMode(checked)
                        }
                    }
                }

                // Developer settings (对齐上游 PreferencesDialog::create_debug_page, index=8)
                ColumnLayout {
                    // Phase 241 (PAGE-04): content hidden with its sidebar
                    // entry when developerMode is off.
                    visible: root.settingsVm.prefCategory === 8
                             && root.settingsVm.developerMode
                    Layout.fillWidth: true; spacing: 16

                    Text {
                        text: qsTr("开发者选项")
                        color: Theme.textPrimary; font.pixelSize: Theme.fontSize13; font.bold: true
                    }

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("这些选项面向开发者调试使用，普通用户无需更改。")
                        color: Theme.textSecondary; font.pixelSize: Theme.fontSizeXS; wrapMode: Text.Wrap
                        Layout.preferredWidth: 500
                        Layout.bottomMargin: 8
                    }

                    // Developer Mode toggle
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("开发者模式"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxSwitch {
                            checked: root.settingsVm.developerMode
                            onToggled: root.settingsVm.setDeveloperMode(checked)
                        }
                    }

                    Text {
                        // notYetEffectiveHint: developerMode IS effective (it
                        // shows/hides this whole category); the knobs below
                        // persist only.
                        text: qsTr("开发者模式控制本分类的显隐；下方各项当前仅持久化，尚未接入运行时。")
                        color: Theme.textSecondary; font.pixelSize: Theme.fontSizeXS; wrapMode: Text.Wrap
                        Layout.preferredWidth: 500
                    }

                    // Debug Overlay toggle
                    // notYetEffectiveHint: persisted only — no renderer
                    // consumer reads the overlay flag yet.
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("调试覆盖层"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxSwitch {
                            checked: root.settingsVm.showDebugOverlay
                            onToggled: root.settingsVm.setShowDebugOverlay(checked)
                        }
                    }

                    // Log Level selector
                    // notYetEffectiveHint: persisted only — logging rules are
                    // compiled in; the level selection has no runtime reader.
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("日志级别"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxComboBox {
                            model: [qsTr("Error"), qsTr("Warning"), qsTr("Info"), qsTr("Debug"), qsTr("Trace")]
                            objectName: "preferencesLogLevel"
                            Layout.preferredWidth: 168
                            currentIndex: root.settingsVm.logLevel
                            onActivated: root.settingsVm.setLogLevel(currentIndex)
                        }
                    }

                    // Verbose G-code toggle
                    // notYetEffectiveHint: persisted only — no G-code export
                    // consumer reads the verbosity flag yet.
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("详细 G-code"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxSwitch {
                            checked: root.settingsVm.verboseGcode
                            onToggled: root.settingsVm.setVerboseGcode(checked)
                        }
                    }

                    // OpenGL Debug toggle
                    // notYetEffectiveHint: persisted only — the GL context is
                    // created before preferences load; takes effect in a test
                    // harness, not the running window.
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("OpenGL 调试上下文"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxSwitch {
                            checked: root.settingsVm.glDebugContext
                            onToggled: root.settingsVm.setGlDebugContext(checked)
                        }
                    }

                    // Max Log Size selector
                    // notYetEffectiveHint: persisted only — log rotation is
                    // not implemented, so the size cap has no runtime reader.
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("最大日志大小 (MB)"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxComboBox {
                            objectName: "preferencesLogSize"
                            Layout.preferredWidth: 168
                            model: {
                                const sizes = [10, 25, 50, 100, 200]
                                const current = root.settingsVm.maxLogSizeMb
                                if (!sizes.includes(current))
                                    sizes.push(current)
                                return sizes.sort((a, b) => a - b).map(String)
                            }
                            currentIndex: model.indexOf(String(root.settingsVm.maxLogSizeMb))
                            onActivated: root.settingsVm.setMaxLogSizeMb(Number(model[currentIndex]))
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("日志文件达到指定大小后将自动轮转。增大此值可保留更多历史日志，但占用更多磁盘空间。")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeXS
                        wrapMode: Text.Wrap
                        Layout.preferredWidth: 400
                    }
                }

                // ── AI 助手设置（OWzx-only 决策，docs/ai-control.md, index=9）──
                ColumnLayout {
                    id: aiSection
                    visible: root.settingsVm.prefCategory === 9
                    Layout.fillWidth: true; spacing: 16

                    // True when the selected transport is a local official CLI
                    // (codex / claude / agy): no API key, baseUrl doubles as an
                    // optional custom CLI executable path.
                    readonly property bool cliMode: root.settingsVm.aiProtocolIsCli

                    Text {
                        text: qsTr("AI 助手")
                        color: Theme.textPrimary; font.pixelSize: Theme.fontSize13; font.bold: true
                    }

                    Text {
                        Layout.fillWidth: true
                        visible: !root.settingsVm.aiLocal
                        text: qsTr("可连接兼容 Anthropic 或 OpenAI 的服务，也可使用本机 CLI。聊天助手会在执行破坏性操作前请你确认。")
                        color: Theme.textSecondary; font.pixelSize: Theme.fontSizeXS; wrapMode: Text.Wrap
                        Layout.preferredWidth: 500
                        Layout.bottomMargin: 8
                    }

                    // Enable toggle
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("启用 AI 助手"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxSwitch {
                            objectName: "aiEnabledSwitch"
                            Accessible.name: qsTr("启用 AI 助手")
                            checked: root.settingsVm.aiEnabled
                            onToggled: root.settingsVm.setAiEnabled(checked)
                        }
                    }

                    RowLayout {
                        spacing: 16
                        Text {
                            text: qsTr("模型来源")
                            color: Theme.textSecondary
                            font.pixelSize: Theme.fontSizeMD
                            Layout.preferredWidth: 180
                        }
                        CxComboBox {
                            objectName: "aiSourceCombo"
                            Accessible.name: qsTr("模型来源")
                            Layout.preferredWidth: 320
                            model: [qsTr("云端或自定义服务"), qsTr("本地模型（按需下载）")]
                            // Retranslation replaces the list and resets ComboBox to its first entry.
                            currentIndex: model.length > 1 && root.settingsVm.aiLocal ? 1 : 0
                            onActivated: idx => root.settingsVm.setAiLocal(idx === 1)
                        }
                    }

                    LocalModelSettings {
                        settingsVm: root.settingsVm
                        visible: root.settingsVm.aiLocal
                    }

                    // Protocol (transport) selector: HTTP endpoints or the
                    // locally installed, user-authenticated official CLIs.
                    RowLayout {
                        visible: !root.settingsVm.aiLocal
                        spacing: 16
                        Text { text: qsTr("接入方式"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxComboBox {
                            objectName: "aiProtocolCombo"
                            Accessible.name: qsTr("接入方式")
                            Layout.preferredWidth: 320
                            readonly property var protocols: [
                                { value: "auto", label: qsTr("自动识别（HTTP 端点）") },
                                { value: "anthropic", label: qsTr("Anthropic 兼容 (HTTP)") },
                                { value: "openai", label: qsTr("OpenAI 兼容 (HTTP)") },
                                { value: "codex-cli", label: qsTr("Codex CLI（本机）") },
                                { value: "claude-cli", label: qsTr("Claude Code CLI（本机）") },
                                { value: "agy-cli", label: qsTr("Antigravity CLI（本机）") }
                            ]
                            model: protocols.map((p) => p.label)
                            currentIndex: {
                                const cur = String(root.settingsVm.aiProtocol || "auto")
                                for (let i = 0; i < protocols.length; ++i) {
                                    if (protocols[i].value === cur)
                                        return i
                                }
                                return 0
                            }
                            onActivated: (idx) => root.settingsVm.setAiProtocol(protocols[idx].value)
                        }
                    }

                    // Provider quick presets
                    RowLayout {
                        visible: !root.settingsVm.aiLocal
                        spacing: 16
                        Text { text: qsTr("服务商快捷预设"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxComboBox {
                            id: aiProviderPresetCombo
                            objectName: "aiProviderPresetCombo"
                            Accessible.name: qsTr("服务商快捷预设")
                            Layout.preferredWidth: 320
                            readonly property var presets: [
                                { label: qsTr("自定义"), protocol: "auto", baseUrl: "", model: "" },
                                { label: qsTr("智谱 GLM (Anthropic 兼容)"), protocol: "auto", baseUrl: "https://open.bigmodel.cn/api/anthropic", model: "glm-5.3-flash" },
                                { label: qsTr("DeepSeek (OpenAI 兼容)"), protocol: "auto", baseUrl: "https://api.deepseek.com/v1", model: "deepseek-chat" },
                                { label: qsTr("通义千问 (OpenAI 兼容)"), protocol: "auto", baseUrl: "https://dashscope.aliyuncs.com/compatible-mode/v1", model: "qwen-vl-max" },
                                { label: "Claude (Anthropic)", protocol: "auto", baseUrl: "https://api.anthropic.com", model: "claude-sonnet-4-20250514" },
                                { label: "OpenAI", protocol: "auto", baseUrl: "https://api.openai.com/v1", model: "gpt-4.1" },
                                { label: qsTr("Gemini (OpenAI 兼容)"), protocol: "auto", baseUrl: "https://generativelanguage.googleapis.com/v1beta/openai", model: "gemini-2.5-pro" },
                                { label: qsTr("本地 Ollama (免密钥)"), protocol: "auto", baseUrl: "http://127.0.0.1:11434/v1", model: "qwen2.5-coder:14b" },
                                { label: qsTr("Codex CLI（本机 GPT-6.3-Astra / 免 API Key）"), protocol: "codex-cli", baseUrl: "", model: "gpt-6.3-astra" },
                                { label: qsTr("Claude Code CLI（本机免 API Key）"), protocol: "claude-cli", baseUrl: "", model: "" },
                                { label: qsTr("Antigravity CLI（本机 Gemini / 免 API Key）"), protocol: "agy-cli", baseUrl: "", model: "" }
                            ]
                            model: presets.map((p) => p.label)
                            currentIndex: {
                                const url = String(root.settingsVm.aiBaseUrl || "").trim()
                                const mdl = String(root.settingsVm.aiModel || "").trim()
                                const proto = String(root.settingsVm.aiProtocol || "auto")
                                for (let i = 1; i < presets.length; ++i) {
                                    if (presets[i].protocol === proto && presets[i].baseUrl === url
                                            && (presets[i].model === mdl || mdl.length === 0))
                                        return i
                                }
                                return 0
                            }
                            onActivated: (idx) => {
                                if (idx > 0 && idx < presets.length) {
                                    root.settingsVm.setAiBaseUrl(presets[idx].baseUrl)
                                    root.settingsVm.setAiModel(presets[idx].model)
                                    root.settingsVm.setAiProtocol(presets[idx].protocol)
                                }
                            }
                        }
                    }

                    // Base URL (HTTP endpoint) / optional CLI executable path
                    RowLayout {
                        visible: !root.settingsVm.aiLocal
                        spacing: 16
                        Text {
                            text: aiSection.cliMode ? qsTr("CLI 可执行文件路径") : qsTr("API 端点")
                            color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180
                        }
                        CxTextField {
                            Layout.preferredWidth: 320
                            objectName: "aiEndpointInput"
                            Accessible.name: aiSection.cliMode ? qsTr("CLI 可执行文件路径") : qsTr("API 端点")
                            placeholderText: aiSection.cliMode ? qsTr("留空自动查找 codex / claude / agy") : "http://localhost:11434/v1"
                            text: root.settingsVm.aiBaseUrl
                            onEditingFinished: root.settingsVm.setAiBaseUrl(text)
                        }
                    }

                    // UI-review fix (2026-12-19): an invalid endpoint silently
                    // disabled the API-Key field with no explanation anywhere;
                    // surface the state inline.
                    Text {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 500
                        visible: !root.settingsVm.aiLocal && !aiSection.cliMode && !root.settingsVm.aiEndpointValid
                        text: qsTr("API 端点无效：请填写完整的服务地址（协议 + 主机，如 http://localhost:11434/v1）。修正前无法填写 API Key。")
                        color: Theme.statusError
                        font.pixelSize: Theme.fontSizeXS
                        wrapMode: Text.Wrap
                    }

                    // API Key (HTTP only — CLI protocols use the logged-in local binary)
                    RowLayout {
                        spacing: 16
                        visible: !root.settingsVm.aiLocal && !aiSection.cliMode
                        Text { text: qsTr("API Key"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxTextField {
                            Layout.preferredWidth: 320
                            placeholderText: qsTr("本地服务可留空")
                            echoMode: TextInput.Password
                            objectName: "aiApiKeyInput"
                            enabled: root.settingsVm.aiEndpointValid
                            Accessible.name: qsTr("API Key")
                            text: root.settingsVm.aiApiKey
                            onEditingFinished: root.settingsVm.setAiApiKey(text)
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: !root.settingsVm.aiLocal && !aiSection.cliMode
                        text: qsTr("密钥保存在本机，仅用于相同协议、主机和端口。切换服务会清空当前对话。")
                        color: Theme.textSecondary; font.pixelSize: Theme.fontSizeXS; wrapMode: Text.Wrap
                        Layout.preferredWidth: 500
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: !root.settingsVm.aiLocal && aiSection.cliMode
                        text: qsTr("本机官方 CLI 模式无需填写 API Key，将直接调用已登录的本机 CLI")
                        color: Theme.textSecondary; font.pixelSize: Theme.fontSizeXS; wrapMode: Text.Wrap
                        Layout.preferredWidth: 500
                    }

                    // Model
                    RowLayout {
                        visible: !root.settingsVm.aiLocal
                        spacing: 16
                        Text { text: qsTr("模型"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxTextField {
                            Layout.preferredWidth: 320
                            placeholderText: "glm-5.3-flash"
                            text: root.settingsVm.aiModel
                            onEditingFinished: root.settingsVm.setAiModel(text)
                        }
                    }

                    // MCP port
                    RowLayout {
                        spacing: 16
                        Text { text: qsTr("本地控制端口"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeMD; Layout.preferredWidth: 180 }
                        CxSpinBox {
                            from: 1024; to: 65535
                            value: root.settingsVm.aiPort
                            onValueModified: root.settingsVm.setAiPort(value)
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        text: qsTr("Claude Code、Cursor 等外部客户端可通过本机 MCP 服务连接。服务仅监听 127.0.0.1，使用随机令牌验证身份。内置聊天无需此服务。")
                        color: Theme.textSecondary; font.pixelSize: Theme.fontSizeXS; wrapMode: Text.Wrap
                        Layout.preferredWidth: 500
                    }

                    // Parametric CAD (build123d) engine status
                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 500
                        Layout.preferredHeight: 1
                        color: Theme.borderSubtle
                    }

                    RowLayout {
                        id: cadEnvRow
                        visible: !root.settingsVm.aiLocal
                        spacing: 16
                        property var cadStatus: Backend && Backend.cadParametricService
                                                ? Backend.cadParametricService.environmentStatus(false)
                                                : ({})
                        Text {
                            text: qsTr("参数化 CAD 引擎")
                            color: Theme.textSecondary
                            font.pixelSize: Theme.fontSizeMD
                            Layout.preferredWidth: 180
                        }
                        RowLayout {
                            spacing: 8
                            Rectangle {
                                Layout.preferredWidth: 8; Layout.preferredHeight: 8; radius: 4
                                color: cadEnvRow.cadStatus.available ? Theme.statusSuccess : Theme.statusWarning
                            }
                            Text {
                                objectName: "cadEnvStatusLabel"
                                text: {
                                    if (cadEnvRow.cadStatus.available) {
                                        const ver = String(cadEnvRow.cadStatus.build123dVersion || "")
                                        return ver.length > 0
                                               ? qsTr("build123d %1 就绪").arg(ver)
                                               : qsTr("Python 沙箱就绪")
                                    }
                                    return qsTr("未检测到 build123d 环境")
                                }
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontSizeSM
                            }
                            CxButton {
                                objectName: "cadEnvRefreshButton"
                                text: qsTr("检测环境")
                                cxStyle: CxButton.Style.Secondary
                                compact: true
                                onClicked: {
                                    if (Backend && Backend.cadParametricService)
                                        cadEnvRow.cadStatus = Backend.cadParametricService.environmentStatus(true)
                                }
                            }
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: !root.settingsVm.aiLocal
                        text: cadEnvRow.cadStatus.available
                              ? qsTr("AI 自主建模将通过隔离的 build123d (OpenCASCADE B-Rep) 沙箱生成水密 STL 与精确 STEP，并附带实时调参滑块与四视图自检。")
                              : qsTr("安装命令：%1").arg(String(cadEnvRow.cadStatus.installCommand || "uv venv ~/.cache/owzx-cad-venv && uv pip install build123d"))
                        color: Theme.textSecondary; font.pixelSize: Theme.fontSizeXS; wrapMode: Text.Wrap
                        Layout.preferredWidth: 500
                    }
                }

                // About (index=10). UI-review fix (2026-12-19): this category
                // had NO page content — selecting it auto-opened the About
                // modal and left the content area blank after closing. Inline
                // summary + explicit launcher now.
                ColumnLayout {
                    visible: root.settingsVm.prefCategory === 10
                    Layout.fillWidth: true; spacing: 16

                    Text {
                        text: qsTr("关于 EmberSlice")
                        color: Theme.textPrimary; font.pixelSize: Theme.fontSize13; font.bold: true
                    }

                    Text {
                        Layout.fillWidth: true
                        Layout.preferredWidth: 500
                        text: qsTr("EmberSlice 是基于 OrcaSlicer 上游基线的 Qt6 桌面切片软件。完整的版本信息、运行时环境与开源组件清单见「关于」对话框。")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeSM
                        wrapMode: Text.Wrap
                    }

                    RowLayout {
                        spacing: Theme.spacingSM
                        CxButton {
                            objectName: "preferenceAboutOpenButton"
                            text: qsTr("打开关于对话框…")
                            cxStyle: CxButton.Style.Primary
                            onClicked: aboutDlg.open()
                        }
                        Text {
                            text: qsTr("当前版本：%1").arg(Backend.appVersion)
                            color: Theme.textTertiary
                            font.pixelSize: Theme.fontSizeSM
                        }
                    }
                }

                    }
                }

                // Save/Restore buttons
                RowLayout {
                    spacing: 12
                    Item { Layout.fillWidth: true }

                    // 应用结果提示.
                    // UI-review fix (2026-12-19): said "已实时生效"
                    // (instantly applied) although 应用 runs the deferred
                    // draft→store persist; the honest wording is "已保存".
                    Text {
                        id: appliedHint
                        text: qsTr("✓ 已保存")
                        color: Theme.accent
                        font.pixelSize: Theme.fontSizeSM
                        opacity: 0
                        Behavior on opacity { NumberAnimation { duration: Theme.motionSlow } }
                    }

                    CxButton {
                        objectName: "preferencesResetButton"
                        text: qsTr("恢复默认")
                        cxStyle: CxButton.Style.Secondary
                        // UI-review fix: factory defaults for the three
                        // direct switches ride the same reset (upstream
                        // defaults: multi-machine off, Speed Dial on,
                        // keep-painting off).
                        onClicked: {
                            root.settingsVm.resetPreferences()
                            root._mmEnabled = false
                            root._sdEnabled = true
                            root._kpEnabled = false
                            root._psdEnabled = true
                        }
                    }
                    CxButton {
                        objectName: "preferencesCancelButton"
                        text: qsTr("取消")
                        cxStyle: CxButton.Style.Secondary
                        onClicked: {
                            root.settingsVm.cancelPreferences()
                            root._rollbackDirectSettings()
                        }
                    }
                    CxButton {
                        objectName: "preferencesApplyButton"
                        text: qsTr("应用")
                        cxStyle: CxButton.Style.Primary
                        onClicked: {
                            root.settingsVm.applyPreferences()
                            root._commitDirectSettings()
                            appliedHint.opacity = 1
                            appliedHintTimer.restart()
                        }
                    }

                    Timer {
                        id: appliedHintTimer
                        interval: 2000
                        onTriggered: appliedHint.opacity = 0
                    }
                }
            }
        }
    }
}
