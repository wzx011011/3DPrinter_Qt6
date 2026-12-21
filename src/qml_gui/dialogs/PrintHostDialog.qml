import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import OWzx

// P8.6c -- PrintHostDialog (upstream truth: PhysicalPrinterDialog.cpp)
// "Physical Printer" dialog = preset-name save block ("Save Printer as",
// PhysicalPrinterDialog.cpp:69-95) + the "Print Host upload" option group
// (build_printhost_settings :133-404) + a single OK footer
// (DialogButtons(this, {"OK"}) :103).
// Geometry / visibility cite PhysicalPrinterDialog.cpp unless noted; colors
// stay on the OWzx neutral/accent tokens. Usage:
//   PrintHostDialog { id: dlg }  ->  dlg.open()

CxDialog {
    id: root
    // W-level tests (QmlInteractiveUiTests) locate the dialog through the
    // object tree.
    objectName: "printHostDialogHarness"

    // Upstream binds the window close to EndModal(wxID_NO) -- closing
    // discards, and no Cancel button exists (PhysicalPrinterDialog.cpp:117).
    closePolicy: Popup.CloseOnEscape

    dialogTitle: qsTr("物理打印机")  // _L("Physical Printer") :55

    // Centering comes from CxDialog (Overlay.overlay); the instance-level
    // `anchors.centerIn: parent` override shadowed it and stuck the dialog
    // at (0,0).
    // wxSize(45 * em, -1) = 450px wide at em=10 with content-driven height;
    // DPI min size 45x35em = 450x350 (:55, :795-796).
    width: 450
    // The ScrollView wrapper guarantees a transient under-estimate of the
    // content height scrolls instead of clipping (round0 audit symptom).
    // NOTE: no instance `padding` here — Dialog repurposes top padding for
    // the header band, so an instance padding shoves the content under the
    // header (round0/round1 symptom); insets live on the ScrollView margins.
    implicitHeight: Math.max(350, bodyColumn.implicitHeight + 2 * Theme.spacingMD
                    + Theme.dialogHeaderHeight + Theme.dialogFooterHeight)

    // Preset-service handle for the OK save (upstream OnOK writes the printer
    // preset, :792-797; OWzx routes through ConfigViewModel).
    readonly property var configVm: typeof Backend !== "undefined" && Backend
        ? Backend.configViewModel : null

    // ── Host-type capability table (5.2 Print Host batch A) ───────────────
    // The 17 rows live in core (Backend.printHostCapabilityTable, the
    // upstream PrintHost virtual surface keyed by the engine host_type
    // enum_values strings, PrintConfig.cpp:5759-5800). This dialog holds no
    // capability literals: the combo model is the core table and every
    // visibility/default/button state reads the per-host capability map.
    readonly property var hostTable: typeof Backend !== "undefined" && Backend
        ? Backend.printHostCapabilityTable() : []
    // Combo index into hostTable; default = the engine default host type
    // htOctoPrint (PrintConfig.cpp:5800) = index 2 in the upstream order.
    property int hostTypeIndex: 2
    readonly property string hostConfigValue:
        hostTypeIndex >= 0 && hostTypeIndex < hostTable.length
            ? hostTable[hostTypeIndex].configValue : "octoprint"
    readonly property var hostCaps: typeof Backend !== "undefined" && Backend
        ? Backend.printHostCapabilities(hostConfigValue) : null

    // ── update() visibility branches (:601-730) ───────────────────────────
    readonly property bool isPrusaLink: hostConfigValue === "prusalink"
    // printhost_authorization_type default atKeyPassword (PrintConfig.cpp);
    // combo labels "API key"/"HTTP digest" (upstream enum labels).
    property int authTypeIndex: 0
    readonly property bool authIsKey: authTypeIndex === 0
    // PrusaLink shows the combo and swaps apikey <-> user/password (:626-631);
    // every other host hides the combo. The apikey row hides for the hosts
    // whose capability row says apiKeyHidden (SimplyPrint :685, 3DPrinterOS
    // :698, UltiMaker :711); UltiMaker swaps in the user/password pair
    // (:715-716), carried by userPasswordSupported + apiKeyHidden.
    readonly property bool showAuthTypeRow: isPrusaLink
    readonly property bool showApiKeyRow: isPrusaLink ? authIsKey
        : (hostCaps ? !hostCaps.apiKeyHidden : true)
    readonly property bool showUserPasswordRows: isPrusaLink ? !authIsKey
        : (hostCaps ? hostCaps.userPasswordSupported && hostCaps.apiKeyHidden : false)
    // supports_multiple_printers (Repetier / Obico only, :637) drives the
    // printhost_port row + Refresh (:745-746).
    readonly property bool showPortRow: hostCaps ? hostCaps.multiPrinter : false
    readonly property bool showWebuiRow: hostCaps ? !hostCaps.webuiHidden : true
    // The fake coBool only shows for SimplyPrint + BBL vendor (:672-673);
    // this BBL-lineage fork always satisfies the vendor half.
    readonly property bool showBblWebuiRow: hostConfigValue === "simplyprint"
    // SimplyPrint disables printhost_cafile and its Browse button (:686-692);
    // UltiMaker hides the whole CA row (:714,719-721).
    readonly property bool caRowEnabled: hostCaps ? !hostCaps.caDisabled : true

    // Async probe state (Backend.testPrintHost -> onPrintHostTestFinished).
    property bool testRunning: false
    // OnOK persistence failure text; empty while the name check rules the label.
    property string saveError: ""

    // ── update_preset_input (:513-589) ────────────────────────────────────
    // First failing rule wins; "warning" keeps OK enabled, "invalid" gates it
    // (btnOK->Disable() :581-584).
    function validatePresetName(name) {
        const unusableSymbols = "<>[]:/\\|?*\""
        for (let i = 0; i < unusableSymbols.length; ++i) {
            if (name.indexOf(unusableSymbols[i]) >= 0)
                return { state: "invalid",
                         info: qsTr("名称无效；\n非法字符：") + " " + unusableSymbols }
        }
        if (name.indexOf(" (modified)") >= 0)
            return { state: "invalid",
                     info: qsTr("名称无效；\n非法后缀：\n\t(modified)") }
        if (name === "Default Setting" || name === "Default Filament"
                || name === "Default Printer")
            return { state: "invalid", info: qsTr("该名称不可用。") }
        if (configVm) {
            const idx = configVm.printerPresetNames.indexOf(name)
            if (idx >= 0) {
                // Default/system presets are not overwrite targets; an
                // existing USER preset warns and allows the overwrite.
                const isUser = configVm.userPresetNamesForCategory(2).indexOf(name) >= 0
                if (!isUser)
                    return { state: "invalid", info: qsTr("不允许覆盖系统配置。") }
                if (name !== configVm.currentPrinterPreset)
                    return { state: "warning",
                             info: qsTr("预设 %1 已存在。\n请注意保存将覆盖当前预设。").arg(name) }
            }
        }
        if (name.length === 0)
            return { state: "invalid", info: qsTr("名称不允许为空。") }
        if (name.charAt(0) === " ")
            return { state: "invalid", info: qsTr("名称不允许以空格开头。") }
        if (name.charAt(name.length - 1) === " ")
            return { state: "invalid", info: qsTr("名称不允许以空格结尾。") }
        return { state: "valid", info: "" }
    }
    readonly property var presetNameCheck: validatePresetName(presetNameField.text)
    readonly property string validationInfo: saveError.length > 0
        ? saveError : presetNameCheck.info
    readonly property bool okEnabled: saveError.length === 0
        && presetNameCheck.state !== "invalid"

    // Constructor preseed (:69-71): is_default -> "Untitled", is_system ->
    // "<name> - Copy", else the plain name. OWzx derives the system case from
    // the preset's inheritance parent.
    // UI-review fix (2026-12-19): the seed ran only at construction, so
    // reopening the dialog after switching printer presets kept a STALE
    // name; re-run the seed on every open.
    function seedPresetName() {
        const current = configVm ? configVm.currentPrinterPreset : ""
        if (current === "")
            presetNameField.text = "Untitled"
        else if (configVm.presetInheritsParent(current) !== "")
            presetNameField.text = current + " - " + qsTr("副本")
        else
            presetNameField.text = current
    }

    Component.onCompleted: seedPresetName()

    // ── Preset read/write binding (5.2 Print Host batch A) ────────────────
    // Open hydrates all nine print-host keys from the current printer preset
    // (upstream binds the option group straight onto the edited preset
    // config); OK persists them through savePrinterHostConfig under the
    // validated name.
    function hydrateFromPreset() {
        saveError = ""
        if (!configVm)
            return
        const cfg = configVm.currentPrinterHostConfig()
        if (!cfg)
            return
        let idx = 2 // engine default htOctoPrint
        for (let i = 0; i < hostTable.length; ++i) {
            if (hostTable[i].configValue === cfg.host_type) {
                idx = i
                break
            }
        }
        hostTypeIndex = idx
        authTypeIndex = cfg.printhost_authorization_type === 1 ? 1 : 0
        hostUrlField.text = cfg.print_host
        webuiField.text = cfg.print_host_webui
        bblWebuiCheck.checked = cfg.print_host_webui.length > 0
        apiKeyField.text = cfg.printhost_apikey
        caFileField.text = cfg.printhost_cafile
        userField.text = cfg.printhost_user
        passwordField.text = cfg.printhost_password
        // The port combo always seeds from the config, even when empty
        // (upstream update_printers seeds Choice with the stored port,
        // PhysicalPrinterDialog.cpp:492-497).
        portCombo.model = [cfg.printhost_port]
        portCombo.currentIndex = 0
    }
    onOpened: {
        seedPresetName()
        hydrateFromPreset()
    }

    // update() host-type switch branches, data-driven off the capability
    // rows (:613-699): a stale preconfigured default clears from the URL
    // field first (:613-625), then the new row's default address fills an
    // empty field (:639-699). SimplyPrint pins the panel URL (overwrite,
    // :660) and mirrors the webui state into the Device-tab checkbox.
    function onHostTypeSwitched() {
        const caps = hostCaps
        if (!caps)
            return
        for (let i = 0; i < hostTable.length; ++i) {
            const stale = hostTable[i].defaultUrl
            if (stale.length > 0 && hostUrlField.text === stale) {
                hostUrlField.text = ""
                break
            }
        }
        if (caps.defaultUrl.length > 0) {
            if (hostUrlField.text.length === 0 || caps.defaultUrl === "https://simplyprint.io/panel")
                hostUrlField.text = caps.defaultUrl
        }
        if (showBblWebuiRow)
            bblWebuiCheck.checked = webuiField.text.length > 0
    }

    // All nine print-host keys as the save payload. Hidden rows keep their
    // hydrated values so a persisted key never silently drops.
    function collectHostValues() {
        const port = portCombo.currentText !== undefined && portCombo.currentText !== null
            ? String(portCombo.currentText) : ""
        return {
            "host_type": hostConfigValue,
            "print_host": hostUrlField.text.trim(),
            "print_host_webui": webuiField.text.trim(),
            "printhost_authorization_type": authTypeIndex,
            "printhost_apikey": apiKeyField.text,
            "printhost_cafile": caFileField.text.trim(),
            "printhost_user": userField.text,
            "printhost_password": passwordField.text,
            "printhost_port": port
        }
    }

    contentItem: ScrollView {
        id: hostScroll
        clip: true
        contentWidth: availableWidth

        ColumnLayout {
            id: bodyColumn
            width: hostScroll.availableWidth
            spacing: Theme.spacingMD

        // ── Preset-name input block (input_sizer :69-95) ──────────────────
        Text {
            text: qsTr("将打印机保存为")  // "Save %s as" x printer tab title
            color: Theme.textPrimary
            font.pixelSize: Theme.fontSizeLG  // Label::Body_14
        }
        // m_input_area RoundedRectangle: radius 3, 1px border, min 360x32
        // (:76-77); the text ctrl is inset 12px left/right (:84).
        // UI-review fix (2026-12-19): hand-rolled Rectangle + bare TextField
        // → the system CxTextField (same chrome everywhere, focus/hover/
        // disabled states for free).
        CxTextField {
            id: presetNameField
            objectName: "printHostPresetNameField"
            Layout.fillWidth: true
            Layout.preferredHeight: 32
            font.pixelSize: Theme.fontSizeMD
            selectByMouse: true
            onTextEdited: root.saveError = ""
        }
        // m_valid_label, orange (upstream wxColour(255,111,0) :89); hidden
        // while the name is clean (:585-587).
        Text {
            visible: root.validationInfo.length > 0
            text: root.validationInfo
            color: Theme.statusWarning
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }

        // ── "Print Host upload" group (ConfigOptionsGroup :99) ────────────
        Text {
            text: qsTr("打印主机上传")
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeMD
            font.bold: true
        }

        // host_type (append_single_option_line "host_type" :141)
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            OptionLabel {
                text: qsTr("主机类型")  // L("Host Type")
            }
            CxComboBox {
                id: hostTypeCombo
                objectName: "printHostTypeCombo"
                Layout.fillWidth: true
                implicitHeight: 24
                font.pixelSize: Theme.fontSizeSM
                textRole: "label"
                model: root.hostTable
                currentIndex: root.hostTypeIndex
                onActivated: function(idx) {
                    root.hostTypeIndex = idx
                    root.onHostTypeSwitched()
                }
            }
        }

        // print_host line with inline Browse / Test / Log Out (:300-306)
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            OptionLabel {
                text: qsTr("主机地址")  // L("Hostname, IP or URL")
            }
            CxTextField {
                id: hostUrlField
                objectName: "printHostUrlField"
                Layout.fillWidth: true
                implicitHeight: 24
                font.pixelSize: Theme.fontSizeSM
                onTextEdited: {
                    // Upstream strips leading/trailing spaces on every edit
                    // (PhysicalPrinterDialog.cpp:642-651).
                    const trimmed = text.trim()
                    if (trimmed !== text)
                        text = trimmed
                }
            }
            CxButton {
                // m_printhost_browse_btn: shown iff has_auto_discovery (:598).
                // X2: system CxButton (was the ParameterButton copy).
                visible: root.hostCaps ? root.hostCaps.browse : false
                text: qsTr("浏览…")  // _L("Browse") + dots :153
                compact: true
                cxStyle: CxButton.Style.Secondary
                iconSource: "qrc:/qml/assets/icons/printer_host_browser.svg"
                onClicked: discoveryPopup.open()
            }
            CxButton {
                // m_printhost_test_btn: "Login/Test" for cloud hosts (:509).
                // X2: system CxButton (was the ParameterButton copy).
                text: root.hostCaps && root.hostCaps.cloud ? qsTr("登录/测试") : qsTr("测试")
                compact: true
                cxStyle: CxButton.Style.Secondary
                iconSource: "qrc:/qml/assets/icons/printer_host_test.svg"
                // Enable(!print_host.empty() && can_test) :596; the probe is
                // async so the button also parks while a test is in flight.
                enabled: root.testRunning === false
                    && hostUrlField.text.trim().length > 0
                onClicked: {
                    root.testRunning = true
                    // 5.2 batch B+C: the probe routes by host type -- 12/17
                    // hosts implemented (OctoPrint / Repetier / Obico /
                    // Moonraker / PrusaLink / Prusa Connect / Duet /
                    // AstroBox / CrealityPrint / MKS / ESP3D / FlashAir) run
                    // the real upstream validation.
                    Backend.testPrintHost(root.hostConfigValue,
                                          hostUrlField.text.trim(),
                                          root.showApiKeyRow ? apiKeyField.text : "",
                                          root.showUserPasswordRows ? userField.text : "",
                                          root.showUserPasswordRows ? passwordField.text : "",
                                          caFileField.text.trim())
                }
            }
            CxButton {
                // m_printhost_logout_btn: created with an empty icon (:268)
                // and shown iff is_logged_in (:599) -- only SimplyPrint /
                // 3DPrinterOS report it (and only with stored credentials).
                // X2: system CxButton (was the ParameterButton copy).
                visible: root.hostCaps && root.hostCaps.login
                    && apiKeyField.text.length > 0
                text: qsTr("退出登录")
                compact: true
                cxStyle: CxButton.Style.Secondary
                onClicked: logoutConfirm.open()
            }
        }

        // print_host_webui (append_single_option_line :308-310)
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            visible: root.showWebuiRow
            OptionLabel {
                text: qsTr("设备界面")  // L("Device UI")
            }
            CxTextField {
                id: webuiField
                objectName: "printHostWebuiField"
                Layout.fillWidth: true
                implicitHeight: 24
                font.pixelSize: Theme.fontSizeSM
            }
        }

        // bbl_use_print_host_webui fake coBool (:312-323), SimplyPrint only
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            visible: root.showBblWebuiRow
            OptionLabel {
                text: qsTr("在设备页显示打印主机 Web UI")
                Layout.preferredWidth: 150
            }
            CxCheckBox {
                id: bblWebuiCheck
                onToggled: {
                    // update_webui (:459-487): checked fills the SimplyPrint
                    // panel URL, unchecked clears the field.
                    webuiField.text = checked ? "https://simplyprint.io/panel" : ""
                }
            }
            Item { Layout.fillWidth: true }
        }

        // printhost_authorization_type (:395 append order: before apikey)
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            visible: root.showAuthTypeRow
            OptionLabel {
                text: qsTr("认证方式")  // L("Authorization Type")
            }
            CxComboBox {
                id: authTypeCombo
                objectName: "printHostAuthTypeCombo"
                Layout.fillWidth: true
                implicitHeight: 24
                font.pixelSize: Theme.fontSizeSM
                model: [qsTr("API 密钥"), qsTr("HTTP 摘要")]
                currentIndex: root.authTypeIndex
                onActivated: function(idx) {
                    // Swaps the API-key field against the User/Password pair
                    // (:624-629).
                    root.authTypeIndex = idx
                }
            }
        }

        // printhost_apikey (:397-398)
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            visible: root.showApiKeyRow
            OptionLabel {
                text: qsTr("API 密钥/密码")  // L("API Key / Password")
            }
            CxTextField {
                id: apiKeyField
                objectName: "printHostApiKeyField"
                Layout.fillWidth: true
                implicitHeight: 24
                font.pixelSize: Theme.fontSizeSM
            }
        }

        // printhost_port line with the Refresh widget (:335-339), hidden
        // unless Repetier/Obico (:722-723)
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            visible: root.showPortRow
            OptionLabel {
                text: qsTr("打印机")  // L("Printer")
            }
            CxComboBox {
                id: portCombo
                objectName: "printHostPortCombo"
                Layout.fillWidth: true
                implicitHeight: 24
                font.pixelSize: Theme.fontSizeSM
                // Always seed from the config, even when empty (:656-661).
                model: [""]
            }
            CxButton {
                // m_printhost_port_browse_btn "Refresh …" (:290-297); shown
                // together with the line (:723). X2: system CxButton.
                visible: root.showPortRow
                text: qsTr("刷新…")  // _L("Refresh") + dots :291
                compact: true
                cxStyle: CxButton.Style.Secondary
                iconSource: "qrc:/qml/assets/icons/monitor_signal_strong.svg"
                onClicked: {
                    // WP10 / 5.2 batch B (upstream update_printers,
                    // PhysicalPrinterDialog.cpp:786-804): the roster comes
                    // from the REAL host client (Repetier / Obico) or the
                    // injected provider -- this button only requests the
                    // refresh; the result arrives through the
                    // onPrintHostPrintersRefreshed connection below.
                    if (typeof Backend !== "undefined" && Backend)
                        Backend.refreshPrintHostPrinters(
                            root.hostConfigValue,
                            hostUrlField.text.trim(),
                            root.showApiKeyRow ? apiKeyField.text.trim() : "",
                            root.showUserPasswordRows ? userField.text.trim() : "",
                            root.showUserPasswordRows ? passwordField.text.trim() : "",
                            caFileField.text.trim())
                }
            }
        }

        // printhost_cafile line + Browse widget (:343-360)
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            OptionLabel {
                text: qsTr("HTTPS CA 证书")  // L("HTTPS CA File")
            }
            CxTextField {
                id: caFileField
                objectName: "printHostCaFileField"
                Layout.fillWidth: true
                implicitHeight: 24
                font.pixelSize: Theme.fontSizeSM
                enabled: root.caRowEnabled
            }
            CxButton {
                // m_printhost_cafile_browse_btn; disabled for SimplyPrint
                // together with the field (:686-692). X2: system CxButton.
                text: qsTr("浏览…")
                compact: true
                cxStyle: CxButton.Style.Secondary
                iconSource: "qrc:/qml/assets/icons/monitor_signal_strong.svg"
                enabled: root.caRowEnabled
                onClicked: caFileDialog.open()
            }
        }
        // Full-width CA hint line (:361-373); Qt Network supports custom CA
        // files, so the ca_file_supported() branch applies.
        Text {
            text: qsTr("HTTPS CA 证书为可选项。仅在使用自签名证书的 HTTPS 连接时才需要。")
            color: Theme.textTertiary
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.WordWrap
            Layout.fillWidth: true
        }

        // printhost_user / printhost_password (:395-399)
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            visible: root.showUserPasswordRows
            OptionLabel {
                text: qsTr("用户名")  // L("User")
            }
            CxTextField {
                id: userField
                objectName: "printHostUserField"
                Layout.fillWidth: true
                implicitHeight: 24
                font.pixelSize: Theme.fontSizeSM
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            visible: root.showUserPasswordRows
            OptionLabel {
                text: qsTr("密码")  // L("Password")
            }
            CxTextField {
                id: passwordField
                objectName: "printHostPasswordField"
                Layout.fillWidth: true
                implicitHeight: 24
                font.pixelSize: Theme.fontSizeSM
            }
        }
        }
    }

    // ── Footer: the single upstream OK button (DialogButtons {"OK"} :103) ──
    footer: Rectangle {
        width: parent.width
        height: Theme.dialogFooterHeight  // 52 = OK 32 + 2x10 btn_gap
        color: Theme.bgSurface
        radius: Theme.radiusLG
        Rectangle {
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: 12
            color: parent.color
        }

        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: Theme.spacingLG
            anchors.rightMargin: Theme.spacingLG  // btn_gap margins
            spacing: Theme.spacingLG
            // AddStretchSpacer before the right-aligned OK
            // (DialogButtons.cpp:136-138).
            Item { Layout.fillWidth: true }

            CxButton {
                text: qsTr("确定")
                cxStyle: CxButton.Style.Primary  // Confirm/Choice styling
                implicitWidth: 100   // Choice min size 100x32 (Button.cpp:200)
                implicitHeight: 32
                // btnOK->Disable() while NoValid (:581-584).
                enabled: root.okEnabled
                onClicked: {
                    // OnOK (:792-797): save the printer preset under the
                    // typed name, carrying the nine print-host keys; keep
                    // the dialog open when persistence rejects it.
                    if (root.configVm) {
                        const name = presetNameField.text.trim()
                        if (!root.configVm.savePrinterHostConfig(name, root.collectHostValues())) {
                            root.saveError = root.configVm.lastPresetError.length > 0
                                ? root.configVm.lastPresetError : qsTr("保存预设失败。")
                            return
                        }
                    }
                    root.accept()
                }
            }
        }
    }

    // ── Inline components ─────────────────────────────────────────────────
    // Left column of an option line (ConfigOptionsGroup label gutter).
    component OptionLabel: Text {
        Layout.preferredWidth: 80
        color: Theme.textTertiary
        font.pixelSize: Theme.fontSizeSM
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    // X2 (audit 2026-10-10 ④): the private ParameterButton copy (Rectangle +
    // MouseArea, an upstream ButtonType::Parameter stand-in) is retired --
    // the browse/test/logout buttons are system CxButtons; the optional
    // leading icon is the CxButton iconSource slot added in X2 batch 1.

    // ── Discovery picker (Browse …, :151-208) ─────────────────────────────
    // Upstream opens BonjourDialog / CrealityDiscoveryDialog / the Flashforge
    // scanner; OWzx lists the mock device roster instead and writes the same
    // "http://<ip>" form the Creality branch uses (:171-174).
    Popup {
        id: discoveryPopup
        property var printers: []
        modal: true
        dim: true
        parent: Overlay.overlay
        anchors.centerIn: Overlay.overlay
        width: 320
        height: Math.min(320, discoveryBody.implicitHeight + 2 * Theme.spacingXL)
        padding: Theme.spacingXL
        background: Rectangle {
            color: Theme.bgElevated
            border.width: 1
            border.color: Theme.borderInput
            radius: Theme.radiusLG
        }
        onOpened: {
            const vm = typeof Backend !== "undefined" && Backend
                ? Backend.monitorViewModel : null
            discoveryPopup.printers = vm ? vm.discoveredPrinters() : []
        }
        contentItem: ColumnLayout {
            id: discoveryBody
            spacing: Theme.spacingMD
            Text {
                text: qsTr("发现的打印机")
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeMD
                font.bold: true
            }
            Text {
                visible: discoveryPopup.printers.length === 0
                text: qsTr("未发现可用的打印机。")
                color: Theme.textTertiary
                font.pixelSize: Theme.fontSizeSM
                Layout.fillWidth: true
            }
            ListView {
                id: discoveryList
                visible: discoveryPopup.printers.length > 0
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(240, contentHeight)
                clip: true
                spacing: Theme.spacingXXS
                model: discoveryPopup.printers
                delegate: ItemDelegate {
                    id: discoveryRow
                    required property var modelData
                    width: discoveryList.width
                    height: Theme.controlHeightSM
                    contentItem: Text {
                        leftPadding: Theme.spacingMD
                        text: discoveryRow.modelData.name + " (" + discoveryRow.modelData.ip + ")"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeSM
                        elide: Text.ElideRight
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        color: discoveryRow.hovered ? Theme.bgHover : "transparent"
                        radius: Theme.radiusSM
                    }
                    onClicked: {
                        hostUrlField.text = "http://" + discoveryRow.modelData.ip
                        discoveryPopup.close()
                    }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                CxButton {
                    text: qsTr("取消")
                    cxStyle: CxButton.Style.Secondary
                    compact: true
                    onClicked: discoveryPopup.close()
                }
            }
        }
    }

    // ── Test result modal (show_info / show_error, :256-259) ──────────────
    Popup {
        id: testResultPopup
        property bool isError: false
        property string message: ""
        modal: true
        dim: true
        parent: Overlay.overlay
        anchors.centerIn: Overlay.overlay
        width: 320
        padding: Theme.spacingXL
        background: Rectangle {
            color: Theme.bgElevated
            border.width: 1
            border.color: Theme.borderInput
            radius: Theme.radiusLG
        }
        contentItem: ColumnLayout {
            spacing: Theme.spacingMD
            Text {
                text: testResultPopup.isError ? qsTr("错误") : qsTr("成功！")
                color: testResultPopup.isError ? Theme.statusError : Theme.statusSuccess
                font.pixelSize: Theme.fontSizeLG
                font.bold: true
            }
            Text {
                text: testResultPopup.message
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeMD
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                Item { Layout.fillWidth: true }
                CxButton {
                    text: qsTr("确定")
                    cxStyle: CxButton.Style.Primary
                    onClicked: testResultPopup.close()
                }
            }
        }
    }
    Connections {
        target: typeof Backend !== "undefined" ? Backend : null
        function onPrintHostTestFinished(ok, detail) {
            root.testRunning = false
            testResultPopup.isError = !ok
            testResultPopup.message = detail
            testResultPopup.open()
        }
        // WP10 (upstream update_printers, PhysicalPrinterDialog.cpp:786-804):
        // a provider failure surfaces the error and keeps the existing
        // candidates; a success replaces the combo model with the normalized
        // roster (leading "" per Choice::set_values) and enables the combo
        // only when a real entry exists (:753 disables on an empty roster).
        function onPrintHostPrintersRefreshed(printers, error) {
            if (error !== "") {
                testResultPopup.isError = true
                testResultPopup.message = error
                testResultPopup.open()
                return
            }
            portCombo.model = printers
            portCombo.enabled = printers.length > 1
        }
    }

    // ── Log Out confirm ("Are you sure to log out?", :279-282) ────────────
    Popup {
        id: logoutConfirm
        modal: true
        dim: true
        parent: Overlay.overlay
        anchors.centerIn: Overlay.overlay
        width: 320
        padding: Theme.spacingXL
        background: Rectangle {
            color: Theme.bgElevated
            border.width: 1
            border.color: Theme.borderInput
            radius: Theme.radiusLG
        }
        contentItem: ColumnLayout {
            spacing: Theme.spacingMD
            Text {
                text: qsTr("确定要退出登录吗？")
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeMD
                wrapMode: Text.WordWrap
                Layout.fillWidth: true
            }
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                Item { Layout.fillWidth: true }
                CxButton {
                    text: qsTr("取消")
                    cxStyle: CxButton.Style.Secondary
                    compact: true
                    onClicked: logoutConfirm.close()
                }
                CxButton {
                    text: qsTr("确定")
                    cxStyle: CxButton.Style.Primary
                    compact: true
                    onClicked: {
                        // host->log_out() mock: clears the stored credential,
                        // which also hides the Log Out button (:599).
                        apiKeyField.text = ""
                        logoutConfirm.close()
                    }
                }
            }
        }
    }

    // CA certificate file picker (masks from PhysicalPrinterDialog.cpp:351).
    FileDialog {
        id: caFileDialog
        objectName: "printHostCaFileDialog"
        nameFilters: [qsTr("证书文件 (*.crt *.pem)"), qsTr("所有文件 (*)")]
        onAccepted: {
            caFileField.text = Backend.urlToLocalPath(selectedFile)
        }
    }
}
