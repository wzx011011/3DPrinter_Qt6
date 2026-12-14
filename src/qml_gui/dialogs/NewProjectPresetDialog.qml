pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// Both actions share the same selection. Cancelling naming returns to the
// existing selection, as in UnsavedChangesDialog::save.
Item {
    id: root
    required property var configVm
    readonly property bool active: changes.visible || naming.visible
    property bool allowSave: false
    property var tiers: []
    property var rows: []
    property var checkedKeys: ({})
    property var selectedTiers: tiers.filter(tier => (checkedKeys[tier] || []).length > 0)
    signal resolved()
    signal cancelled()

    function titleFor(tier) {
        return tier === "printer" ? qsTr("打印机") : tier === "filament" ? qsTr("耗材") : qsTr("工艺")
    }
    function nameFor(tier) {
        return tier === "printer" ? configVm.currentPrinterPreset
             : tier === "filament" ? configVm.currentFilamentPreset : configVm.currentPrintPreset
    }
    function begin(canSave) {
        allowSave = canSave
        const choices = {}
        const items = []
        const modified = Backend.modifiedPresetTiers()
        for (const tier of modified) {
            const keys = configVm.tierModifiedKeys(tier)
            choices[tier] = keys.slice()
            for (const key of keys)
                items.push({ tier: tier, key: key })
        }
        tiers = modified
        checkedKeys = choices
        rows = items
        const remembered = Backend.presetGuardChoice()
        remember.checked = remembered === 3 && allowSave
        if (remembered === 1 || remembered === 2)
            applyChoice(remembered === 1 ? "keep" : "discard")
        else if (remembered === 3 && allowSave)
            openNaming()
        else
            changes.open()
    }
    function toggle(tier, key, checked) {
        const selection = Object.assign({}, checkedKeys)
        const keys = selection[tier].filter(k => k !== key)
        if (checked)
            keys.push(key)
        selection[tier] = keys
        checkedKeys = selection
    }
    function abort() {
        naming.close()
        changes.close()
    }
    function applyChoice(choice) {
        if (Backend.applyNewProjectPresetChoice(choice, checkedKeys) === "failed") {
            changes.open()
            return
        }
        if (changes.visible && remember.checked)
            Backend.setPresetGuardChoice(choice === "keep" ? 1 : 2)
        abort()
        resolved()
    }
    function openNaming() {
        if (!allowSave || !selectedTiers.length)
            return
        changes.close()
        naming.failed = false
        for (let i = 0; i < editors.count; ++i) {
            const editor = editors.itemAt(i)
            editor.replace = false
            editor.name = ""
        }
        naming.open()
    }
    function submit() {
        const names = {}
        const overwrite = []
        for (let i = 0; i < editors.count; ++i) {
            const editor = editors.itemAt(i)
            names[editor.modelData] = editor.replace ? editor.current : editor.name
            if (editor.replace)
                overwrite.push(editor.modelData)
        }
        const result = Backend.applyNewProjectPresetSaveAsSelected(names, checkedKeys, overwrite)
        naming.failed = result !== "save"
        if (naming.failed)
            return
        if (remember.checked)
            Backend.setPresetGuardChoice(3)
        abort()
        resolved()
    }

    CxDialog {
        id: changes
        objectName: "presetGuardDialog"
        dialogTitle: qsTr("新建项目")
        width: 620
        height: Math.min(580, 250 + 34 * root.rows.length)
        padding: Theme.spacingXL
        onRejected: root.cancelled()

        contentItem: ColumnLayout {
            spacing: Theme.spacingMD
            Label {
                Layout.fillWidth: true
                text: root.allowSave ? qsTr("选择要保留或保存的预设修改。未勾选的选项将恢复原值。")
                                     : qsTr("工程已保存。选择要带入新项目的预设修改。")
                color: Theme.textPrimary
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.fillWidth: true
                Label { Layout.fillWidth: true; text: qsTr("设置"); color: Theme.textSecondary }
                Label { Layout.preferredWidth: 130; text: qsTr("原值"); color: Theme.textSecondary }
                Label { Layout.preferredWidth: 130; text: qsTr("新值"); color: Theme.textSecondary }
            }
            ListView {
                id: options
                Layout.fillHeight: true
                Layout.fillWidth: true
                clip: true
                model: root.rows
                ScrollBar.vertical: ScrollBar {}
                delegate: RowLayout {
                    required property var modelData
                    readonly property string tier: modelData.tier
                    readonly property string key: modelData.key
                    id: row
                    width: options.width
                    height: 34
                    CxCheckBox {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        objectName: "presetChange-" + row.tier + "-" + row.key
                        checked: (root.checkedKeys[row.tier] || []).includes(row.key)
                        onToggled: root.toggle(row.tier, row.key, checked)
                        text: root.titleFor(row.tier) + " · " + root.configVm.tierModifiedLabel(row.tier, row.key)
                        clip: true
                    }
                    Label {
                        Layout.preferredWidth: 130
                        color: Theme.textSecondary
                        text: root.configVm.tierModifiedDefaultValue(row.tier, row.key)
                        elide: Text.ElideRight
                    }
                    Label {
                        Layout.preferredWidth: 130
                        color: Theme.textPrimary
                        text: root.configVm.tierModifiedCurrentValue(row.tier, row.key)
                        elide: Text.ElideRight
                    }
                }
            }
            CxCheckBox {
                id: remember
                objectName: "rememberPresetCheck"
                text: qsTr("记住我的选择（保存时仍需确认名称）")
            }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                CxButton { text: qsTr("取消"); onClicked: changes.reject() }
                CxButton {
                    objectName: "presetDiscardButton"
                    text: qsTr("放弃")
                    onClicked: root.applyChoice("discard")
                }
                CxButton {
                    objectName: "presetSaveButton"
                    text: qsTr("保存")
                    enabled: root.allowSave && root.selectedTiers.length > 0
                    onClicked: root.openNaming()
                }
                CxButton {
                    objectName: "presetKeepButton"
                    text: qsTr("保留")
                    cxStyle: CxButton.Style.Primary
                    enabled: root.selectedTiers.length > 0
                    onClicked: root.applyChoice("keep")
                }
            }
        }
    }

    CxDialog {
        id: naming
        objectName: "presetSaveAsDialog"
        dialogTitle: qsTr("保存预设")
        width: 520
        height: 204 + 92 * root.selectedTiers.length
        padding: Theme.spacingXL
        property bool failed: false
        onRejected: changes.open()
        contentItem: ColumnLayout {
            spacing: Theme.spacingMD
            Repeater {
                id: editors
                model: root.selectedTiers
                delegate: ColumnLayout {
                    id: editor
                    required property string modelData
                    readonly property string current: root.nameFor(modelData)
                    property alias name: field.text
                    property alias replace: overwrite.checked
                    Layout.fillWidth: true
                    RowLayout {
                        Label { color: Theme.textPrimary; text: root.titleFor(editor.modelData) }
                        Label {
                            Layout.fillWidth: true
                            text: editor.current
                            color: Theme.textSecondary
                            elide: Text.ElideMiddle
                        }
                        CxCheckBox {
                            id: overwrite
                            objectName: "presetOverwrite-" + editor.modelData
                            visible: !root.configVm.presetIsReadOnly(editor.current)
                                     && !root.configVm.presetIsProjectEmbedded(editor.current)
                            text: qsTr("覆盖当前预设")
                        }
                    }
                    TextField {
                        id: field
                        objectName: "presetSaveAs-" + editor.modelData
                        Layout.fillWidth: true
                        enabled: !editor.replace
                        placeholderText: editor.replace ? editor.current : qsTr("另存为新预设名称")
                    }
                }
            }
            Label {
                visible: naming.failed
                Layout.fillWidth: true
                text: qsTr("无法保存预设。请检查名称和文件夹的写入权限。工程和编辑内容已保留。")
                color: Theme.statusError
                wrapMode: Text.Wrap
            }
            Item { Layout.fillHeight: true }
            RowLayout {
                Layout.alignment: Qt.AlignRight
                CxButton {
                    objectName: "presetNamingCancel"
                    text: qsTr("取消")
                    onClicked: naming.reject()
                }
                CxButton {
                    objectName: "presetNamingSave"
                    text: qsTr("保存")
                    cxStyle: CxButton.Style.Primary
                    onClicked: root.submit()
                }
            }
        }
    }
}
