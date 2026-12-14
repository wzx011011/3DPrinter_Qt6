import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// ─────────────────────────────────────────────────────────────────────────────
// MixedFilamentSection.qml — v2.5.3 B4 (混色) sidebar section.
//
// Upstream source truth: Sidebar::update_mixed_filament_list
// (Plater.cpp:4335-4560) — the "+ Add Mixed Filament" entry while none
// exists, the title row with add/remove buttons once one does, and one row
// per virtual mixed slot carrying a blended colour swatch (or a vertical
// gradient strip for gradient slots) plus the broken-mix indicator.
// Presentation only: slot metadata comes from ConfigViewModel
// (mixedFilamentSlotList), all colour/curve math lives in the engine via
// MixedFilamentService, and the interactions delegate back to the host
// (LeftSidebar) through the three signals below.
// ─────────────────────────────────────────────────────────────────────────────

ColumnLayout {
    id: root

    required property var configVm
    required property var editorVm
    /// A mixed row's edit button (upstream edit_mixed_filament on the swatch
    /// click, Plater.cpp:4561-4562) — `slot` is the 0-based config index.
    signal editRequested(int slot)
    /// The section's add entry (upstream add_mixed_filament).
    signal createRequested()
    /// A row/last-slot removal (upstream delete_mixed_filament_at routes
    /// through the delete/merge guard; the host owns the confirm dialog).
    signal removalRequested(int slot)

    spacing: 4
    // NOTIFY-ful counts (Q_PROPERTYs): an int-count binding must re-evaluate
    // on slot changes, which the bare Q_INVOKABLE call would pin.
    readonly property int totalSlots: root.configVm ? root.configVm.filamentSlotTotal : 0
    readonly property int physicalCount: root.configVm
        ? root.configVm.physicalFilamentSlotCount : 0
    readonly property var mixedSlots: root.configVm ? root.configVm.mixedFilamentSlotList : []
    readonly property int mixedCount: mixedSlots.length

    // Explicit ternaries: `undefined && x` yields undefined (not false) and
    // trips the no-QML-warnings gate on pages whose sidebar has no ConfigViewModel.
    visible: root.configVm ? root.totalSlots >= 2 : false

    RowLayout {
        Layout.fillWidth: true
        Layout.leftMargin: 4
        Layout.rightMargin: 4
        spacing: 4

        Text {
            Layout.fillWidth: true
            text: qsTr("混色耗材丝")
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
            font.bold: true
            visible: root.mixedCount > 0
        }

        CxIconButton {
            objectName: "addMixedFilamentButton"
            buttonSize: 24
            iconSize: 14
            cxStyle: CxIconButton.Style.Ghost
            bareBorder: true
            visible: root.configVm ? (root.totalSlots >= 2
                     && root.mixedCount === 0
                     && root.totalSlots < root.configVm.filamentSlotLimit()) : false
            iconSource: "qrc:/qml/assets/icons/orca_add_filament.svg"
            toolTipText: qsTr("添加混色耗材丝")
            onClicked: root.createRequested()
        }
        CxIconButton {
            buttonSize: 24
            iconSize: 14
            cxStyle: CxIconButton.Style.Ghost
            bareBorder: true
            visible: root.mixedCount > 0
            iconSource: "qrc:/qml/assets/icons/orca_add_filament.svg"
            toolTipText: qsTr("添加混色耗材丝")
            onClicked: root.createRequested()
        }
        CxIconButton {
            objectName: "deleteLastMixedFilamentButton"
            buttonSize: 24
            iconSize: 14
            cxStyle: CxIconButton.Style.Ghost
            bareBorder: true
            visible: root.mixedCount > 0
            iconSource: "qrc:/qml/assets/icons/orca_delete_filament.svg"
            toolTipText: qsTr("移除最后一个混色耗材丝")
            onClicked: {
                // Upstream m_btn_mixed_del deletes the last mixed row
                // (Plater.cpp:3469-3477: delete_mixed_filament_at of
                // mixed_indices.back()).
                const mixed = root.configVm ? root.configVm.mixedFilamentSlotIndices() : []
                if (mixed.length > 0)
                    root.removalRequested(mixed[mixed.length - 1])
            }
        }
    }

    Repeater {
        id: mixedRows
        objectName: "mixedFilamentRows"
        model: root.mixedSlots

        delegate: RowLayout {
            id: mixedRow
            required property var modelData
            required property int index
            Layout.fillWidth: true
            Layout.leftMargin: 4
            Layout.rightMargin: 4
            Layout.preferredHeight: 30

            Rectangle {
                Layout.fillWidth: true
                Layout.fillHeight: true
                radius: Theme.radiusSM
                color: Theme.bgElevated
                border.width: 1
                border.color: mixedRow.modelData.broken
                              ? Theme.statusError : Theme.presetBorder

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 5
                    anchors.rightMargin: 2
                    spacing: 4

                    // Blended swatch, or a vertical gradient strip for
                    // gradient slots (upstream sidebar swatch panel).
                    Rectangle {
                        Layout.preferredWidth: 20
                        Layout.preferredHeight: 20
                        Layout.alignment: Qt.AlignVCenter
                        radius: Theme.radiusSM
                        border.width: 1
                        border.color: Theme.presetBorder
                        color: mixedRow.modelData.gradientStops.length > 0
                               ? "#00000000"
                               : String(mixedRow.modelData.color)

                        Column {
                            anchors.fill: parent
                            visible: mixedRow.modelData.gradientStops.length > 0
                            Repeater {
                                model: mixedRow.modelData.gradientStops
                                delegate: Rectangle {
                                    required property var modelData
                                    required property int index
                                    width: parent.width
                                    height: parent.height / mixedRow.modelData.gradientStops.length
                                    color: String(modelData)
                                }
                            }
                        }

                        Text {
                            anchors.centerIn: parent
                            text: String(mixedRow.modelData.number)
                            color: Theme.textOnAccent
                            font.pixelSize: Theme.fontSizeXS
                            font.bold: true
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        text: {
                            const comps = mixedRow.modelData.components || []
                            const ratios = mixedRow.modelData.ratiosPercent || []
                            const parts = []
                            for (let i = 0; i < comps.length && i < ratios.length; ++i)
                                parts.push(qsTr("%1: %2%").arg(comps[i]).arg(ratios[i]))
                            let label = parts.join(" · ")
                            if (mixedRow.modelData.gradient)
                                label += " · " + qsTr("渐变")
                            if (mixedRow.modelData.perPart)
                                label += " · " + qsTr("逐零件")
                            return label
                        }
                        color: mixedRow.modelData.broken
                               ? Theme.statusError : Theme.textPrimary
                        font.pixelSize: Theme.fontSizeSM
                        elide: Text.ElideRight
                    }

                    // Broken indicator (upstream red warning bar +
                    // BBLMixedFilamentBroken notification).
                    Rectangle {
                        visible: mixedRow.modelData.broken
                        Layout.preferredWidth: 8
                        Layout.preferredHeight: 8
                        Layout.rightMargin: 4
                        radius: Theme.radiusSM
                        color: Theme.statusError
                        ToolTip.visible: brokenHover.containsMouse
                        ToolTip.text: qsTr("混色耗材丝的组分无效或不匹配，请重新编辑")
                        MouseArea { id: brokenHover; anchors.fill: parent; hoverEnabled: true; acceptedButtons: Qt.NoButton }
                    }
                }
            }

            CxIconButton {
                objectName: "mixedRowEditButton" + mixedRow.index
                buttonSize: 24
                iconSize: 14
                cxStyle: CxIconButton.Style.Ghost
                bareBorder: true
                iconSource: "qrc:/qml/assets/icons/orca_edit.svg"
                toolTipText: qsTr("编辑混色耗材丝")
                onClicked: root.editRequested(mixedRow.modelData.slot)
            }
            CxIconButton {
                objectName: "mixedRowDeleteButton" + mixedRow.index
                buttonSize: 24
                iconSize: 14
                cxStyle: CxIconButton.Style.Ghost
                bareBorder: true
                iconSource: "qrc:/qml/assets/icons/orca_delete_filament.svg"
                toolTipText: qsTr("移除混色耗材丝")
                onClicked: root.removalRequested(mixedRow.modelData.slot)
            }
        }
    }
}
