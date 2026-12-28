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
                anchors.margins: Theme.insetCompactPanel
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

                // Batch 3A: ghost-shell (un-sliced model outline) visibility,
                // upstream GCodeViewer::Shells lit translucent at alpha 0.15.
                ToggleRow {
                    switchName: "previewShellsSwitch"
                    label: qsTr("显示外壳")
                    checked: root.previewVm ? root.previewVm.showShells : false
                    onChanged: function(show) {
                        if (root.previewVm)
                            root.previewVm.setShowShells(show)
                    }
                }

                ToggleRow {
                    label: qsTr("显示工具位置")
                    checked: root.previewVm ? root.previewVm.showMarker : false
                    onChanged: if (root.previewVm) root.previewVm.setShowMarker(checked)
                }

                // Collapsible detailed breakdown keeps the floating card compact
                // like shotScreen/预览页.png while retaining all telemetry rows.
                RowLayout {
                    objectName: "previewStatsDetailsToggle"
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
                            text: splitRow.modelData.label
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

                Repeater {
                    model: root.previewVm?.mixedRecipeRows || []
                    delegate: RowLayout {
                        id: mix
                        required property var modelData
                        Layout.fillWidth: true
                        Rectangle {
                            implicitWidth: 26
                            implicitHeight: 26
                            radius: Theme.radiusSM
                            border.color: Theme.borderDefault
                            color: mix.modelData.color
                        }
                        Text {
                            Layout.fillWidth: true
                            text: qsTr("配方 %1 · 预测色 %2").arg(mix.modelData.slot).arg(mix.modelData.color)
                                  + "\n" + mix.modelData.tools
                            font.pixelSize: Theme.fontSizeSM
                            color: Theme.textPrimary
                            wrapMode: Text.Wrap
                        }
                    }
                }
                CxButton {
                    visible: !!root.previewVm?.mixedRecipeRows?.length
                    objectName: "mixedPhysicalPaths"
                    text: qsTr("查看实体耗材路径")
                    compact: true
                    cxStyle: CxButton.Style.Secondary
                    onClicked: root.previewVm.setViewModeIndex(1)
                }

                Label {
                    objectName: "previewUsageHeading"
                    visible: usageRows.count > 0
                    text: qsTr("耗材用量")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                    Layout.topMargin: 2
                }

                Repeater {
                    id: usageRows
                    model: root.previewVm ? root.previewVm.extruderVisibilities : []
                    delegate: ColumnLayout {
                        id: extruderRow
                        required property var modelData
                        objectName: "previewUsageTool" + modelData.extruderId
                        Layout.fillWidth: true
                        spacing: Theme.spacingXS

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: 6
                            Rectangle {
                                objectName: "usageSwatch"
                                Layout.preferredWidth: 10
                                Layout.preferredHeight: 10
                                radius: Theme.radiusXS
                                color: extruderRow.modelData.color
                            }
                            Label {
                                objectName: "usageLabel"
                                Layout.fillWidth: true
                                text: qsTr("挤出机 %1").arg(extruderRow.modelData.extruderId + 1)
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontSizeSM
                                elide: Text.ElideRight
                            }
                            // U12: selectable value cells (read-only TextEdit).
                            TextEdit {
                                objectName: "usageLength"
                                text: extruderRow.modelData.lengthText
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
                                objectName: "usageWeight"
                                text: extruderRow.modelData.weightText
                                readOnly: true
                                selectByMouse: true
                                color: Theme.textSecondary
                                selectionColor: Theme.selectionColor
                                selectedTextColor: Theme.selectionText
                                font.pixelSize: Theme.fontSizeXS
                                wrapMode: TextEdit.NoWrap
                            }
                        }
                        Text {
                            readonly property var usage: extruderRow.modelData
                            objectName: "usageBreakdown"
                            Layout.fillWidth: true
                            wrapMode: Text.Wrap
                            text: qsTr("模型 %1 g · 支撑 %2 g · 冲刷 %3 g · 擦料塔 %4 g")
                                .arg(usage.modelG.toFixed(2)).arg(usage.supportG.toFixed(2))
                                .arg(usage.flushG.toFixed(2)).arg(usage.towerG.toFixed(2))
                                + "\n" + qsTr("换入 %1 次 · 运动 %2 s · 材料费 %3")
                                .arg(usage.changes).arg(Math.round(usage.motionSeconds))
                                .arg(usage.materialCost.toFixed(2))
                            color: Theme.textSecondary
                            font.pixelSize: Theme.fontSizeXS
                        }
                    }
                }

                Label {
                    visible: roleTimeRepeater.count > 0
                    text: qsTr("按类型耗时")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                    Layout.topMargin: 2
                }

                Repeater {
                    id: roleTimeRepeater
                    model: root.previewVm ? root.previewVm.roleTimeRows : []
                    delegate: RowLayout {
                        id: roleTimeRow
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 6
                        visible: roleTimeRow.modelData.percent >= 0.1

                        Label {
                            Layout.fillWidth: true
                            text: roleTimeRow.modelData.name
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeSM
                            elide: Text.ElideRight
                        }
                        // U12: selectable value cells (read-only TextEdit).
                        TextEdit {
                            text: roleTimeRow.modelData.value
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
                            text: roleTimeRow.modelData.percent.toFixed(1) + "%"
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
                    visible: root.previewVm && root.previewVm.layerTimeSampleCount > 0
                    text: qsTr("层时间分布")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                    Layout.topMargin: 2
                }

                StatRow {
                    visible: root.previewVm && root.previewVm.layerTimeSampleCount > 0
                    objectName: "previewCurrentLayerTime"
                    label: qsTr("当前层耗时")
                    value: {
                        if (!root.previewVm || root.previewVm.layerTimeSampleCount <= 0)
                            return "--"
                        const idx = Math.max(0, Math.min(root.previewVm.currentLayerMax,
                                                         root.previewVm.layerTimeSampleCount - 1))
                        return root.previewVm.layerTimeAt(idx).toFixed(1) + "s"
                    }
                }

                StatRow {
                    visible: root.previewVm && root.previewVm.layerTimeSampleCount > 0
                    label: qsTr("累计耗时")
                    value: {
                        if (!root.previewVm || root.previewVm.layerTimeSampleCount <= 0)
                            return "--"
                        const idx = Math.max(0, Math.min(root.previewVm.currentLayerMax,
                                                         root.previewVm.layerTimeSampleCount - 1))
                        return root.previewVm.layerTimeLabel(idx)
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    visible: root.previewVm && root.previewVm.layerTimeSampleCount > 1

                    StatPill {
                        label: qsTr("最短")
                        value: root.previewVm && root.previewVm.layerTimeSampleCount > 1
                               ? root.previewVm.minLayerTime().toFixed(1) + "s" : "--"
                    }
                    StatPill {
                        label: qsTr("平均")
                        value: root.previewVm && root.previewVm.layerTimeSampleCount > 1
                               ? root.previewVm.avgLayerTime().toFixed(1) + "s" : "--"
                    }
                    StatPill {
                        label: qsTr("最长")
                        value: root.previewVm && root.previewVm.layerTimeSampleCount > 1
                               ? root.previewVm.maxLayerTime().toFixed(1) + "s" : "--"
                    }
                }

                Rectangle {
                    id: layerTimeChartCard
                    visible: root.previewVm && root.previewVm.layerTimeSampleCount > 1
                    Layout.fillWidth: true
                    Layout.preferredHeight: 68
                    radius: Theme.radiusSM
                    color: Theme.bgFloating
                    border.width: 1
                    border.color: Theme.borderSubtle
                    clip: true

                    Canvas {
                        id: layerTimeCanvas
                        anchors.fill: parent
                        anchors.margins: 4

                        Connections {
                            target: root.previewVm ? root.previewVm : null
                            function onLayerRangeChanged() { layerTimeCanvas.requestPaint() }
                            function onLayerTimesChanged() { layerTimeCanvas.requestPaint() }
                        }
                        Component.onCompleted: requestPaint()
                        onWidthChanged: requestPaint()
                        onHeightChanged: requestPaint()

                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.clearRect(0, 0, width, height)
                            if (!root.previewVm)
                                return
                            const count = root.previewVm.layerTimeSampleCount
                            const maxT = root.previewVm.maxLayerTime()
                            if (count <= 0 || maxT <= 0 || width <= 2 || height <= 2)
                                return
                            const lo = root.previewVm.currentLayerMin
                            const hi = root.previewVm.currentLayerMax
                            const bars = Math.min(count, Math.max(1, Math.floor(width / 2)))
                            const stepX = width / bars
                            const barW = Math.max(1, stepX - 0.5)
                            for (let b = 0; b < bars; ++b) {
                                const startIdx = Math.floor((b * count) / bars)
                                const endIdx = Math.max(startIdx + 1, Math.floor(((b + 1) * count) / bars))
                                let peak = 0
                                let inRange = false
                                let isTop = false
                                for (let idx = startIdx; idx < endIdx; ++idx) {
                                    const t = root.previewVm.layerTimeAt(idx)
                                    if (t > peak) peak = t
                                    if (idx >= lo && idx <= hi) inRange = true
                                    if (idx === hi) isTop = true
                                }
                                const h = Math.max(2, (peak / maxT) * (height - 2))
                                if (isTop) {
                                    ctx.fillStyle = Theme.accentLight
                                } else if (inRange) {
                                    ctx.fillStyle = Theme.accent
                                } else {
                                    ctx.globalAlpha = 0.35
                                    ctx.fillStyle = Theme.textTertiary
                                }
                                ctx.fillRect(b * stepX, height - h, barW, h)
                                ctx.globalAlpha = 1.0
                            }
                            if (root.previewVm.hasConflict && root.previewVm.conflictLayer >= 0) {
                                const cx = (root.previewVm.conflictLayer / Math.max(1, count - 1)) * (width - 2)
                                ctx.fillStyle = Theme.statusError
                                ctx.fillRect(cx, 0, 2, height)
                            }
                        }
                    }

                    MouseArea {
                        id: layerChartMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        readonly property int hoveredLayer: {
                            if (!root.previewVm || root.previewVm.layerTimeSampleCount <= 0 || width <= 0)
                                return -1
                            const count = root.previewVm.layerTimeSampleCount
                            return Math.max(0, Math.min(count - 1, Math.floor((mouseX / width) * count)))
                        }
                        onClicked: {
                            if (!root.previewVm || hoveredLayer < 0)
                                return
                            root.previewVm.setLayerRange(root.previewVm.singleLayer ? hoveredLayer : 0,
                                                         hoveredLayer)
                        }
                        ToolTip.visible: containsMouse && hoveredLayer >= 0
                        ToolTip.delay: 200
                        ToolTip.text: {
                            if (!root.previewVm || hoveredLayer < 0 || hoveredLayer >= root.previewVm.layerTimeSampleCount)
                                return ""
                            return qsTr("第 %1 层: %2s (累计 %3)")
                                .arg(hoveredLayer + 1)
                                .arg(root.previewVm.layerTimeAt(hoveredLayer).toFixed(1))
                                .arg(root.previewVm.layerTimeLabel(hoveredLayer))
                        }
                    }
                }
                }
            }
        }
    }

    component ToggleRow: RowLayout {
        id: toggleRoot
        property string switchName: ""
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
            id: optionSwitch
            objectName: toggleRoot.switchName
            checked: toggleRoot.checked
            onToggled: toggleRoot.changed(optionSwitch.checked)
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
