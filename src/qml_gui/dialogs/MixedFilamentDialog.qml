pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

CxDialog {
    id: root
    objectName: "mixedFilamentDialog"
    property var configVm: null
    property var editorVm: null
    property var vm: null
    readonly property var pool: vm ? vm.pool : ({})
    readonly property var draft: vm ? vm.draft : ({})
    readonly property var preview: vm ? vm.preview : ({})
    readonly property var draftRatios: draft.ratiosPercent || []
    readonly property bool draftGradient: !!draft.gradient
    readonly property var draftCurveAnchors: draft.curveAnchors || []
    readonly property bool compact: width < 770
    signal slotCommitted(int slot)

    width: Math.min(914, Overlay.overlay ? Overlay.overlay.width - 28 : 914)
    height: Math.min(706, Overlay.overlay ? Overlay.overlay.height - 28 : 706)
    padding: Theme.spacingXL
    dialogTitle: pool.slot >= 0 ? qsTr("编辑混色耗材 %1").arg(pool.slot + 1)
               : pool.source >= 0 ? qsTr("拆解耗材 %1 的颜色").arg(pool.source + 1)
               : qsTr("调色与混色耗材")

    function openFor(slot) { start(slot, -1, "", -1) }
    function decompose(source) { start(-1, source, "", -1) }
    function forObj(row, color) { start(-1, -1, color, row) }
    function start(slot, source, color, row) {
        if (!configVm || !editorVm)
            return
        study.active = false
        vm = configVm.mixedEditor
        vm.begin(editorVm, slot, source, color, row)
        body.contentY = 0
        open()
    }
    // Retire pending work before a close animation can deliver a result.
    onAboutToHide: {
        if (vm)
            vm.end()
    }
    onClosed: {
        study.active = false
        vm = null
    }

    contentItem: ColumnLayout {
        spacing: Theme.spacingMD
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            Rectangle {
                objectName: "mixedFilamentPreviewSwatch"
                Layout.preferredWidth: 84
                Layout.preferredHeight: 48
                radius: Theme.radiusSM
                color: root.preview.color || Theme.bgInset
                border.color: Theme.borderDefault
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingXS
                Text {
                    text: root.preview.loading ? qsTr("正在读取本地色表…")
                        : root.preview.color ? qsTr("预测色 %1  %2").arg(root.preview.color).arg(root.preview.delta || "")
                        : qsTr("预测色")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeLG
                    font.bold: true
                }
                Text {
                    Layout.fillWidth: true
                    text: root.preview.source || qsTr("请选择组分或输入目标色")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeSM
                    wrapMode: Text.Wrap
                }
            }
            CxButton {
                objectName: "mixedStudy"
                text: study.active ? qsTr("返回配方") : qsTr("曲面与色卡")
                visible: root.pool.slot >= 0 && !root.draftGradient
                enabled: !!root.draft.original && !root.vm?.stale && !(study.item as MixedStudyPane)?.pending
                cxStyle: CxButton.Style.Secondary
                onClicked: {
                    study.active = !study.active
                    body.contentY = 0
                }
            }
            CxButton {
                objectName: "mixedReloadCatalog"
                cxStyle: CxButton.Style.Ghost
                text: qsTr("重新加载色表")
                visible: !!root.vm && !root.vm.stale && !root.preview.loading
                         && (!!root.preview.error || !!root.vm.search.error)
                onClicked: root.vm.reloadCatalog()
            }
        }

        Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.separator }
        Flickable {
            id: body
            objectName: "mixedScroll"
            Layout.fillHeight: true
            Layout.fillWidth: true
            clip: true
            contentWidth: width
            contentHeight: study.active ? study.implicitHeight : columns.implicitHeight
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar {}
            Loader {
                id: study
                active: false
                width: body.width - Theme.spacingMD
                enabled: !!root.vm && !root.vm.stale
                sourceComponent: MixedStudyPane {
                    vm: root.vm
                    onApplied: root.close()
                }
            }
            GridLayout {
                id: columns
                visible: !study.active
                width: body.width - Theme.spacingMD
                columns: root.compact || root.draftGradient ? 1 : 2
                columnSpacing: Theme.spacingXL
                rowSpacing: Theme.spacingLG
                enabled: !!root.vm && !root.vm.stale
                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: 390
                    Layout.alignment: Qt.AlignTop
                    spacing: Theme.spacingMD
                    enabled: !root.vm?.search.missing?.length
                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            text: qsTr("组分与比例")
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeMD
                            font.bold: true
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                        }
                        CxButton {
                            objectName: "mixedTwo"
                            text: qsTr("双色")
                            compact: true
                            selected: root.draftRatios.length === 2
                            cxStyle: CxButton.Style.Segment
                            onClicked: root.vm.setCount(2)
                        }
                        CxButton {
                            objectName: "mixedThree"
                            text: qsTr("三色")
                            compact: true
                            selected: root.draftRatios.length === 3
                            enabled: !root.draftGradient
                            cxStyle: CxButton.Style.Segment
                            onClicked: root.vm.setCount(3)
                        }
                    }
                    Text {
                        objectName: "mixedCompatibility"
                        visible: !!root.draft.compatible || !!root.draft.savedRatios
                        Layout.fillWidth: true
                        text: (root.draft.compatible
                              ? qsTr("兼容编辑 · 保留原组分和低比例。选择双色或三色会重新分配比例。") : "")
                            + (root.draft.savedRatios ? qsTr(" 原配比 %1").arg(root.draft.savedRatios) : "")
                        color: root.draft.compatible ? Theme.statusWarning : Theme.textSecondary
                        wrapMode: Text.Wrap
                        font.pixelSize: Theme.fontSizeSM
                    }
                    Repeater {
                        model: root.draftRatios.length
                        delegate: RowLayout {
                            id: row
                            required property int index
                            Layout.fillWidth: true
                            spacing: Theme.spacingSM
                            Text {
                                text: String.fromCharCode(65 + row.index)
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontSizeMD
                                font.bold: true
                            }
                            CxComboBox {
                                objectName: "mixedFilamentComponentCombo" + row.index
                                enabled: root.draftRatios.length > 1
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                model: root.pool.names || []
                                swatchColors: root.pool.colors || []
                                swatchLabels: root.pool.labels || []
                                currentIndex: (root.draft.components?.[row.index] || 0) - 1
                                Accessible.name: qsTr("组分 %1").arg(row.index + 1)
                                onActivated: i => root.vm.setComponent(row.index, i + 1)
                            }
                            CxSpinBox {
                                objectName: "mixedFilamentRatioSpin" + row.index
                                visible: !root.draftGradient && row.index < root.draftRatios.length - 1
                                Accessible.name: qsTr("组分 %1 的比例").arg(row.index + 1)
                                editable: true
                                from: root.draft.minimum || 1
                                to: root.draft.maxima?.[row.index] || 100
                                suffix: "%"
                                value: root.draftRatios[row.index] || 0
                                onValueModified: root.vm.setPercent(row.index, value)
                            }
                            Text {
                                visible: !root.draftGradient && row.index === root.draftRatios.length - 1
                                Layout.preferredWidth: 90
                                text: (root.draftRatios[row.index] || 0) + "%"
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontSizeMD
                                horizontalAlignment: Text.AlignHCenter
                            }
                        }
                    }
                    CxCheckBox {
                        objectName: "mixedFilamentGradientToggle"
                        visible: root.draftRatios.length === 2
                        checked: root.draftGradient
                        text: qsTr("按高度渐变")
                        onToggled: root.vm.setGradient(checked)
                    }
                    MixedGradientCurve {
                        Layout.fillWidth: true
                        visible: root.draftGradient
                        vm: root.vm
                    }
                    MixedRatioPicker {
                        Layout.fillWidth: true
                        visible: !root.draftGradient && root.draftRatios.length > 1
                        vm: root.vm
                    }
                }
                MixedRecipePane {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    Layout.preferredWidth: 420
                    Layout.alignment: Qt.AlignTop
                    visible: !root.draftGradient
                    vm: root.vm
                }
            }
        }
        Text {
            Layout.fillWidth: true
            visible: text.length > 0
            text: [root.preview.effective, root.pool.guidance].filter(Boolean).join("\n")
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.Wrap
        }
        Text {
            objectName: "mixedFilamentErrorBanner"
            Layout.fillWidth: true
            visible: text.length > 0
            text: root.preview.error || ""
            color: Theme.statusError
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.Wrap
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            Item { Layout.fillWidth: true }
            CxButton {
                objectName: "mixedCancel"
                text: qsTr("取消")
                cxStyle: CxButton.Style.Secondary
                onClicked: root.reject()
            }
            CxButton {
                objectName: "mixedFilamentOkButton"
                visible: !study.active
                text: root.preview.single ? qsTr("使用耗材 %1").arg(root.draft.components?.[0] || "")
                    : root.pool.slot >= 0 ? qsTr("保存配方") : qsTr("添加混色耗材")
                enabled: !!root.preview.valid
                onClicked: {
                    const slot = root.vm.accept()
                    if (slot >= 0) {
                        root.slotCommitted(slot)
                        root.close()
                    }
                }
            }
        }
    }
}
