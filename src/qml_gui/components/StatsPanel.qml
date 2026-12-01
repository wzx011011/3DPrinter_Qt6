import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

Item {
    id: root
    required property var previewVm
    property bool detailsExpanded: false

    implicitHeight: statsLayout.implicitHeight

    ColumnLayout {
        id: statsLayout
        anchors.left: parent.left
        anchors.right: parent.right
        spacing: 6

        // Reference shotScreen/预览页.png "总预估" compact summary block first.
        Rectangle {
            Layout.fillWidth: true
            radius: Theme.radiusMD
            color: Theme.bgCard
            border.width: 1
            border.color: Theme.borderSubtle
            implicitHeight: statValues.implicitHeight + 14

            ColumnLayout {
                id: statValues
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 7
                spacing: Theme.spacingXS

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 6

                    Label {
                        text: qsTr("总预估")
                        color: Theme.textPrimary
                        font.bold: true
                        font.pixelSize: Theme.fontSizeSM
                    }

                    Item { Layout.fillWidth: true }

                    Text {
                        text: qsTr("标准")
                        color: root.previewVm && !root.previewVm.stealthMode ? Theme.accentLight : Theme.textTertiary
                        font.pixelSize: Theme.fontSizeXS
                        font.bold: root.previewVm && !root.previewVm.stealthMode
                    }

                    CxSwitch {
                        checked: root.previewVm ? root.previewVm.stealthMode : false
                        onToggled: if (root.previewVm) root.previewVm.setStealthMode(checked)
                    }

                    Text {
                        text: qsTr("静音")
                        color: root.previewVm && root.previewVm.stealthMode ? Theme.accentLight : Theme.textTertiary
                        font.pixelSize: Theme.fontSizeXS
                        font.bold: root.previewVm && root.previewVm.stealthMode
                    }
                }

                StatRow {
                    label: qsTr("总耗材丝")
                    value: root.previewVm
                           ? (root.previewVm.filamentUsed + "  " + root.previewVm.filamentWeight)
                           : "--"
                }
                StatRow { label: qsTr("成本"); value: root.previewVm ? root.previewVm.estimatedCost : "--" }
                StatRow {
                    label: qsTr("总时间")
                    // Phase 238 (PREV-05): flag the heuristic stealth total.
                    value: (root.previewVm ? root.previewVm.totalTime : "--:--:--")
                           + (root.previewVm && root.previewVm.stealthTimeEstimated
                              ? qsTr(" (估算)") : "")
                }

                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 1
                    Layout.topMargin: 2
                    Layout.bottomMargin: 2
                    color: Theme.borderSubtle
                }

                ToggleRow {
                    visible: root.previewVm && root.previewVm.travelVisibilityAvailable
                    label: qsTr("显示空驶")
                    checked: root.previewVm ? root.previewVm.showTravelMoves : false
                    onChanged: if (root.previewVm) root.previewVm.setShowTravelMoves(checked)
                }

                ToggleRow {
                    label: qsTr("显示热床")
                    checked: root.previewVm ? root.previewVm.showBed : false
                    onChanged: if (root.previewVm) root.previewVm.setShowBed(checked)
                }

                ToggleRow {
                    label: qsTr("显示工具位置")
                    checked: root.previewVm ? root.previewVm.showMarker : false
                    onChanged: if (root.previewVm) root.previewVm.setShowMarker(checked)
                }

                // Collapsible detailed breakdown keeps the floating card compact
                // like shotScreen/预览页.png while retaining all telemetry rows.
                RowLayout {
                    Layout.fillWidth: true
                    Layout.topMargin: 2
                    spacing: 4

                    Label {
                        text: (root.detailsExpanded ? "▾ " : "▸ ") + qsTr("详细统计")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeXS
                        font.bold: true
                    }
                    Item { Layout.fillWidth: true }
                    Label {
                        visible: !root.detailsExpanded && !!root.previewVm
                        text: root.previewVm ? qsTr("%1 层 · %2 移动").arg(root.previewVm.layerCount).arg(root.previewVm.moveCount) : ""
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSizeXS
                    }

                    TapHandler {
                        onTapped: root.detailsExpanded = !root.detailsExpanded
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    visible: root.detailsExpanded
                    spacing: Theme.spacingXS

                    StatRow { label: qsTr("层数"); value: root.previewVm ? String(root.previewVm.layerCount) : "0" }
                    StatRow { label: qsTr("移动"); value: root.previewVm ? String(root.previewVm.moveCount) : "0" }
                    StatRow { label: qsTr("挤出移动"); value: root.previewVm ? String(root.previewVm.extrudeMoveCount) : "0" }
                    StatRow { label: qsTr("空驶移动"); value: root.previewVm ? String(root.previewVm.travelMoveCount) : "0" }
                    StatRow { label: qsTr("耗材长度"); value: root.previewVm ? root.previewVm.filamentUsed : "--" }
                    StatRow { label: qsTr("耗材重量"); value: root.previewVm ? root.previewVm.filamentWeight : "--" }
                    StatRow { label: qsTr("平均速度"); value: root.previewVm ? root.previewVm.avgSpeed : "--" }
                    StatRow { label: qsTr("工具切换"); value: root.previewVm ? String(root.previewVm.toolChangeCount) : "0" }
                    // Phase 238 (PREV-05): the per-kg price actually used for the
                    // cost estimate, from the "; filament_cost" gcode config block.
                    StatRow {
                        label: qsTr("耗材单价")
                        visible: root.previewVm && root.previewVm.filamentPricePerKg > 0
                        value: root.previewVm
                               ? "$" + root.previewVm.filamentPricePerKg.toFixed(2) + "/kg" : "--"
                    }

                // Phase 238 (PREV-05): filament usage split aligned with the
                // upstream statistics columns Model / Support / Flushed /
                // Tower (GCodeViewer.cpp:5161-5277; volume accounting in
                // GCodeProcessor.cpp:3002-3010).
                Label {
                    visible: root.previewVm && root.previewVm.filamentSplit.length > 0
                             && root.previewVm.filamentUsedGrams > 0
                    text: qsTr("耗材分类")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                    Layout.topMargin: 2
                }

                Repeater {
                    model: root.previewVm
                           && root.previewVm.filamentUsedGrams > 0
                           ? root.previewVm.filamentSplit : []
                    delegate: RowLayout {
                        id: splitRow
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 6
                        visible: splitRow.modelData.weightG > 0.05

                        Label {
                            Layout.fillWidth: true
                            text: qsTr(splitRow.modelData.label)
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeSM
                            elide: Text.ElideRight
                        }
                        // U12: selectable value cells (read-only TextEdit,
                        // Theme selection tokens; no elide on this side so
                        // the layout is unchanged).
                        TextEdit {
                            text: splitRow.modelData.lengthText
                            readOnly: true
                            selectByMouse: true
                            color: Theme.textPrimary
                            selectionColor: Theme.selectionColor
                            selectedTextColor: Theme.selectionText
                            font.pixelSize: Theme.fontSizeXS
                            font.family: Theme.fontMono
                            wrapMode: TextEdit.NoWrap
                        }
                        TextEdit {
                            Layout.preferredWidth: 64
                            text: splitRow.modelData.weightText
                            readOnly: true
                            selectByMouse: true
                            color: Theme.textSecondary
                            selectionColor: Theme.selectionColor
                            selectedTextColor: Theme.selectionText
                            font.pixelSize: Theme.fontSizeXS
                            horizontalAlignment: TextEdit.AlignRight
                            wrapMode: TextEdit.NoWrap
                        }
                    }
                }

                Label {
                    visible: root.previewVm && root.previewVm.extruderCount() > 0
                    text: qsTr("耗材用量")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                    Layout.topMargin: 2
                }

                Repeater {
                    model: root.previewVm ? root.previewVm.extruderCount() : 0
                    delegate: RowLayout {
                        id: extruderRow
                        required property int index
                        Layout.fillWidth: true
                        spacing: 6
                        visible: root.previewVm && root.previewVm.extruderUsedLength(extruderRow.index) > 0.001

                        Rectangle {
                            Layout.preferredWidth: 10
                            Layout.preferredHeight: 10
                            radius: Theme.radiusXS
                            color: root.previewVm ? root.previewVm.extruderColor(extruderRow.index) : Theme.accent
                        }
                        Label {
                            Layout.fillWidth: true
                            text: qsTr("挤出机 %1").arg(extruderRow.index + 1)
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeSM
                            elide: Text.ElideRight
                        }
                        // U12: selectable value cells (read-only TextEdit).
                        TextEdit {
                            text: root.previewVm ? root.previewVm.extruderUsedLength(extruderRow.index).toFixed(2) + " m" : "0.00 m"
                            readOnly: true
                            selectByMouse: true
                            color: Theme.textPrimary
                            selectionColor: Theme.selectionColor
                            selectedTextColor: Theme.selectionText
                            font.pixelSize: Theme.fontSizeXS
                            font.family: Theme.fontMono
                            wrapMode: TextEdit.NoWrap
                        }
                        TextEdit {
                            text: root.previewVm ? root.previewVm.extruderUsedWeight(extruderRow.index).toFixed(1) + " g" : "0.0 g"
                            readOnly: true
                            selectByMouse: true
                            color: Theme.textSecondary
                            selectionColor: Theme.selectionColor
                            selectedTextColor: Theme.selectionText
                            font.pixelSize: Theme.fontSizeXS
                            wrapMode: TextEdit.NoWrap
                        }
                    }
                }

                Label {
                    visible: root.previewVm && root.previewVm.roleTimeCount() > 0
                    text: qsTr("按类型耗时")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                    Layout.topMargin: 2
                }

                Repeater {
                    model: root.previewVm ? Math.min(root.previewVm.roleTimeCount(), 8) : 0
                    delegate: RowLayout {
                        id: roleTimeRow
                        required property int index
                        Layout.fillWidth: true
                        spacing: 6
                        visible: root.previewVm && root.previewVm.roleTimePercent(roleTimeRow.index) >= 0.1

                        Label {
                            Layout.fillWidth: true
                            text: root.previewVm ? root.previewVm.roleTimeName(roleTimeRow.index) : ""
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeSM
                            elide: Text.ElideRight
                        }
                        // U12: selectable value cells (read-only TextEdit).
                        TextEdit {
                            text: root.previewVm ? root.previewVm.roleTimeValue(roleTimeRow.index) : ""
                            readOnly: true
                            selectByMouse: true
                            color: Theme.textPrimary
                            selectionColor: Theme.selectionColor
                            selectedTextColor: Theme.selectionText
                            font.pixelSize: Theme.fontSizeXS
                            font.family: Theme.fontMono
                            wrapMode: TextEdit.NoWrap
                        }
                        TextEdit {
                            Layout.preferredWidth: 44
                            text: root.previewVm ? root.previewVm.roleTimePercent(roleTimeRow.index).toFixed(1) + "%" : "0%"
                            readOnly: true
                            selectByMouse: true
                            color: Theme.textSecondary
                            selectionColor: Theme.selectionColor
                            selectedTextColor: Theme.selectionText
                            font.pixelSize: Theme.fontSizeXS
                            horizontalAlignment: TextEdit.AlignRight
                            wrapMode: TextEdit.NoWrap
                        }
                    }
                }

                Label {
                    visible: root.previewVm && root.previewVm.layerTimeCount() > 1
                    text: qsTr("层时间分布")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                    Layout.topMargin: 2
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    visible: root.previewVm && root.previewVm.layerTimeCount() > 1

                    StatPill { label: qsTr("最短"); value: root.previewVm ? root.previewVm.minLayerTime().toFixed(1) + "s" : "--" }
                    StatPill { label: qsTr("平均"); value: root.previewVm ? root.previewVm.avgLayerTime().toFixed(1) + "s" : "--" }
                    StatPill { label: qsTr("最长"); value: root.previewVm ? root.previewVm.maxLayerTime().toFixed(1) + "s" : "--" }
                }
                }
            }
        }
    }

    component ToggleRow: RowLayout {
        id: toggleRoot
        property string label: ""
        property bool checked: false
        signal changed(bool checked)

        Layout.fillWidth: true
        spacing: 8

        Label {
            Layout.fillWidth: true
            text: toggleRoot.label
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
            elide: Text.ElideRight
        }
        CxSwitch {
            checked: toggleRoot.checked
            onToggled: toggleRoot.changed(checked)
        }
    }

    component StatRow: RowLayout {
        id: statRowRoot
        property string label: ""
        property string value: ""

        Layout.fillWidth: true
        spacing: 8

        Label {
            Layout.fillWidth: true
            text: statRowRoot.label
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
            elide: Text.ElideRight
        }
        // U12: value text is selectable (read-only TextEdit) so numbers can
        // be copied out. TextEdit carries no elide, which is why only the
        // non-eliding value side converts -- layout at NoWrap matches the
        // former Label (same implicitWidth/alignment), and selection styling
        // comes from the shared Theme tokens so the highlight never shifts
        // geometry. A focused copy keeps the U10 contract: the window-level
        // edit chords stand down while a text item holds focus.
        TextEdit {
            text: statRowRoot.value
            readOnly: true
            selectByMouse: true
            color: Theme.textPrimary
            selectionColor: Theme.selectionColor
            selectedTextColor: Theme.selectionText
            font.pixelSize: Theme.fontSizeSM
            font.family: Theme.fontMono
            horizontalAlignment: TextEdit.AlignRight
            wrapMode: TextEdit.NoWrap
        }
    }

    component StatPill: Rectangle {
        id: pillRoot
        property string label: ""
        property string value: ""

        Layout.fillWidth: true
        height: 28
        radius: Theme.radiusSM
        color: Theme.bgFloating
        border.width: 1
        border.color: Theme.borderSubtle

        Column {
            anchors.centerIn: parent
            spacing: Theme.spacingXXS
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: pillRoot.label
                color: Theme.textTertiary
                font.pixelSize: Theme.fontSizeXS
            }
            // U12: selectable value (read-only TextEdit, Theme selection
            // tokens).
            TextEdit {
                anchors.horizontalCenter: parent.horizontalCenter
                text: pillRoot.value
                readOnly: true
                selectByMouse: true
                color: Theme.textPrimary
                selectionColor: Theme.selectionColor
                selectedTextColor: Theme.selectionText
                font.pixelSize: Theme.fontSizeXS
                font.family: Theme.fontMono
                wrapMode: TextEdit.NoWrap
            }
        }
    }
}
