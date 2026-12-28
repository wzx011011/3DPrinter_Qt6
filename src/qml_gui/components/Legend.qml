import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

Item {
    id: root
    required property var previewVm

    readonly property int legendType: root.previewVm ? root.previewVm.legendType : 0
    implicitHeight: legendLayout.implicitHeight

    // P17.10: imperial display — SettingsViewModel.units 1 = inch
    // (upstream use_inches, Preferences.cpp:1110). ONLY length quantities
    // convert (mm -> in /25.4): upstream converts filament lengths and
    // distances (GCodeViewer.cpp:3469/:4074 use_inches consumers) and never
    // speed/temperature/fan/flow/time. legendGradientIsLength gates that on
    // the Layer-height / Line-width gradient views so e.g. the Speed legend
    // never shows mm/min-scale numbers suffixed " in".
    readonly property bool imperialUnits: {
        const b = typeof Backend !== "undefined" ? Backend : null
        return b && b.settingsViewModel ? b.settingsViewModel.units === 1 : false
    }
    readonly property bool lengthLegend: root.previewVm && root.previewVm.legendGradientIsLength
    function lengthValue(mmText) {
        if (!root.imperialUnits || !root.lengthLegend)
            return mmText
        // mmText is a plain decimal mm string from the ViewModel stops.
        const mm = parseFloat(mmText)
        if (isNaN(mm))
            return mmText
        return (mm / 25.4).toFixed(2)
    }

    // P17.3: gradient stop color lookup by index into the VM's 10-step list.
    function stopColor(index) {
        if (!root.previewVm)
            return Theme.chromeBorder
        const stops = root.previewVm.legendGradientStops
        if (!stops || index >= stops.length)
            return Theme.chromeBorder
        return stops[index].color
    }

    function stopValue(index) {
        if (!root.previewVm)
            return "--"
        const stops = root.previewVm.legendGradientStops
        if (!stops || index >= stops.length)
            return "--"
        return stops[index].value
    }

    ColumnLayout {
        id: legendLayout
        anchors.left: parent.left
        anchors.right: parent.right
        spacing: 6

        Label {
            text: qsTr("图例")
            color: Theme.textPrimary
            font.bold: true
            font.pixelSize: Theme.fontSizeMD
        }

        Rectangle {
            Layout.fillWidth: true
            radius: Theme.radiusMD
            color: Theme.bgCard
            border.width: 1
            border.color: Theme.borderSubtle
            implicitHeight: legendContent.implicitHeight + 16

            ColumnLayout {
                id: legendContent
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.margins: 8
                spacing: Theme.spacingMD

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 6
                    visible: root.legendType === 1

                    // Upstream gradient legend title with unit suffix
                    // (imgui.title "Speed (mm/s)" etc., GCodeViewer.cpp:4615-4641).
                    Label {
                        visible: root.previewVm && root.previewVm.legendGradientTitle.length > 0
                        text: root.previewVm ? root.previewVm.legendGradientTitle : ""
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeXS
                        font.bold: true
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: 16
                        radius: Theme.radiusSM
                        // P17.3: the 10 upstream Range_Color stops come from
                        // the ViewModel (legendGradientStops), replacing the
                        // earlier Theme-token approximation.
                        // P17.3: the 10 upstream Range_Color stops come from
                        // the ViewModel (legendGradientStops); Gradient is not
                        // an Item, so the stops are explicit bindings.
                        gradient: Gradient {
                            GradientStop { position: 0.0; color: root.stopColor(0) }
                            GradientStop { position: 0.11; color: root.stopColor(1) }
                            GradientStop { position: 0.22; color: root.stopColor(2) }
                            GradientStop { position: 0.33; color: root.stopColor(3) }
                            GradientStop { position: 0.44; color: root.stopColor(4) }
                            GradientStop { position: 0.55; color: root.stopColor(5) }
                            GradientStop { position: 0.66; color: root.stopColor(6) }
                            GradientStop { position: 0.77; color: root.stopColor(7) }
                            GradientStop { position: 0.88; color: root.stopColor(8) }
                            GradientStop { position: 1.0; color: root.stopColor(9) }
                        }
                        border.width: 1
                        border.color: Theme.borderSubtle
                    }

                    // P17.3: per-step value labels (upstream append_range rows).
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 0
                        Repeater {
                            model: root.previewVm ? root.previewVm.legendGradientStops : []
                            delegate: Text {
                                required property int index
                                Layout.fillWidth: true
                                horizontalAlignment: index === 0 ? Text.AlignLeft
                                    : (index === 9 ? Text.AlignRight : Text.AlignHCenter)
                                text: root.lengthLegend && root.imperialUnits
                                          ? root.lengthValue(root.stopValue(index))
                                          : root.stopValue(index)
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontSizeXS - 1
                                font.family: Theme.fontMono
                            }
                        }
                    }

                    // P17.3: the upstream min/max endpoints (legendGradient*
                    // Labels) remain bound for the collapsed two-value readout.
                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            // P17.10: only length legends convert under
                            // imperial (and gain the in suffix); every other
                            // unit keeps its own scale.
                            text: root.lengthLegend && root.imperialUnits
                                      ? root.lengthValue(root.previewVm ? root.previewVm.legendGradientMinLabel : "--") + " in"
                                      : (root.previewVm ? root.previewVm.legendGradientMinLabel : "--")
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeXS
                            font.family: Theme.fontMono
                        }
                        Item { Layout.fillWidth: true }
                        Text {
                            text: root.lengthLegend && root.imperialUnits
                                      ? root.lengthValue(root.previewVm ? root.previewVm.legendGradientMaxLabel : "--") + " in"
                                      : (root.previewVm ? root.previewVm.legendGradientMaxLabel : "--")
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeXS
                            font.family: Theme.fontMono
                        }
                    }
                }

                Repeater {
                    model: root.previewVm ? root.previewVm.legendItems : []
                    delegate: RowLayout {
                        id: legendRow
                        required property var modelData
                        Layout.fillWidth: true
                        spacing: 8
                        // In FeatureType mode (legendType === 0) when the unified
                        // 5-column role table below has data, avoid duplicating
                        // every role row twice (matches shotScreen/预览页.png).
                        visible: root.legendType !== 1
                                 && !(root.legendType === 0
                                      && root.previewVm
                                      && root.previewVm.legendRoleColumns.length > 0)

                        Rectangle {
                            Layout.preferredWidth: 10
                            Layout.preferredHeight: 10
                            radius: Theme.radiusXS
                            color: legendRow.modelData.color
                        }
                        Label {
                            Layout.fillWidth: true
                            text: legendRow.modelData.label + (legendRow.modelData.count > 0 ? " (" + legendRow.modelData.count + ")" : "")
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeSM
                            elide: Text.ElideRight
                        }
                        // Phase 238 (PREV-06): per-extruder visibility toggle.
                        // The Filament (ColorPrint) / Tool legend rows carry
                        // extruderId; upstream toggles m_tool_visibles from the
                        // legend row click and refreshes the render paths
                        // (GCodeViewer.cpp:5088-5094). Applies in those two
                        // view modes only (upstream gates the skip on
                        // ColorPrint, GCodeViewer.cpp:3337).
                        CxCheckBox {
                            visible: root.legendType === 2
                                     && root.previewVm
                                     && root.previewVm.extruderVisibilityAvailable
                                     && legendRow.modelData.extruderId !== undefined
                            checked: legendRow.modelData.visible !== undefined
                                     ? legendRow.modelData.visible : true
                            onToggled: if (visible && root.previewVm
                                            && legendRow.modelData.extruderId !== undefined)
                                           root.previewVm.toggleExtruderVisibility(
                                                       legendRow.modelData.extruderId)
                        }
                    }
                }

                Label {
                    visible: !root.previewVm
                             || (root.previewVm.legendItems.length === 0
                                 && root.previewVm.legendRoleColumns.length === 0)
                    text: qsTr("暂无图例数据")
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeSM
                }

                // P17.4 + ref shotScreen/预览页.png: unified high-density
                // FeatureType legend table (swatch + type + time + % + usage)
                // with click-to-toggle role visibility directly on each row.
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingSM / 2
                    visible: root.legendType === 0
                             && root.previewVm
                             && root.previewVm.legendRoleColumns.length > 0

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 4
                        Item { Layout.preferredWidth: 12; Layout.preferredHeight: 1 }
                        Text { Layout.fillWidth: true; text: qsTr("走线类型"); color: Theme.textTertiary; font.pixelSize: Theme.fontSizeXS }
                        Text { Layout.preferredWidth: 50; horizontalAlignment: Text.AlignRight; text: qsTr("时间"); color: Theme.textTertiary; font.pixelSize: Theme.fontSizeXS }
                        Text { Layout.preferredWidth: 36; horizontalAlignment: Text.AlignRight; text: qsTr("%"); color: Theme.textTertiary; font.pixelSize: Theme.fontSizeXS }
                        Text { Layout.preferredWidth: 56; horizontalAlignment: Text.AlignRight; text: qsTr("用量"); color: Theme.textTertiary; font.pixelSize: Theme.fontSizeXS }
                    }
                    Repeater {
                        model: root.previewVm ? root.previewVm.legendRoleColumns : []
                        delegate: Item {
                            id: roleColRow
                            required property var modelData
                            readonly property int roleIdx: modelData.roleIndex !== undefined ? modelData.roleIndex : -1
                            readonly property bool roleOn: {
                                if (!root.previewVm || roleIdx < 0)
                                    return true
                                const mask = root.previewVm.roleVisibilityMask
                                return roleIdx < mask.length ? Boolean(mask[roleIdx]) : true
                            }
                            Layout.fillWidth: true
                            implicitHeight: 20

                            RowLayout {
                                anchors.fill: parent
                                spacing: 4
                                opacity: roleColRow.roleOn ? 1.0 : 0.35

                                Rectangle {
                                    Layout.preferredWidth: 10
                                    Layout.preferredHeight: 10
                                    Layout.alignment: Qt.AlignVCenter
                                    radius: Theme.radiusXS
                                    color: roleColRow.modelData.color || Theme.accent
                                    border.width: roleColRow.roleOn ? 0 : 1
                                    border.color: Theme.borderStrong
                                }
                                Text {
                                    Layout.fillWidth: true
                                    text: roleColRow.modelData.label
                                    color: Theme.textPrimary
                                    font.pixelSize: Theme.fontSizeXS
                                    elide: Text.ElideRight
                                }
                                Text {
                                    Layout.preferredWidth: 50
                                    horizontalAlignment: Text.AlignRight
                                    text: roleColRow.modelData.time
                                    color: Theme.textPrimary
                                    font.pixelSize: Theme.fontSizeXS
                                    font.family: Theme.fontMono
                                }
                                Text {
                                    Layout.preferredWidth: 36
                                    horizontalAlignment: Text.AlignRight
                                    text: roleColRow.modelData.percent
                                    color: Theme.textSecondary
                                    font.pixelSize: Theme.fontSizeXS
                                    font.family: Theme.fontMono
                                }
                                Text {
                                    Layout.preferredWidth: 56
                                    horizontalAlignment: Text.AlignRight
                                    text: roleColRow.modelData.filament
                                    color: Theme.textSecondary
                                    font.pixelSize: Theme.fontSizeXS
                                    font.family: Theme.fontMono
                                }
                            }

                            MouseArea {
                                anchors.fill: parent
                                enabled: roleColRow.roleIdx >= 0 && !!root.previewVm && root.previewVm.roleVisibilityAvailable
                                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                                onClicked: if (root.previewVm && roleColRow.roleIdx >= 0)
                                               root.previewVm.toggleRoleVisibility(roleColRow.roleIdx)
                            }
                        }
                    }
                }

                // P17.6: ColorPrint extras — filament-change count, Prepare
                // time, and the custom g-code overview table (upstream
                // GCodeViewer.cpp:5156-5159, :5479-5545, prepare_time).
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 4
                    visible: root.legendType === 2 && root.previewVm

                    Text {
                        text: qsTr("换色次数: %1").arg(root.previewVm ? root.previewVm.colorChangeCount : 0)
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                    }
                    Text {
                        text: qsTr("准备时间: %1").arg(root.previewVm ? root.previewVm.prepareTime : "--")
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                    }

                    Text {
                        visible: root.previewVm && root.previewVm.customGcodeRows.length > 0
                        text: qsTr("自定义 G-code")
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSizeXS
                    }
                    Repeater {
                        model: root.previewVm ? root.previewVm.customGcodeRows : []
                        delegate: RowLayout {
                            id: legendRowDelegate
                            required property var modelData
                            Layout.fillWidth: true
                            Text { Layout.preferredWidth: 80; text: legendRowDelegate.modelData.type; color: Theme.textPrimary; font.pixelSize: Theme.fontSizeXS; elide: Text.ElideRight }
                            Text { Layout.preferredWidth: 48; text: qsTr("层 %1").arg(legendRowDelegate.modelData.layer); color: Theme.textPrimary; font.pixelSize: Theme.fontSizeXS }
                            Text { Layout.fillWidth: true; text: legendRowDelegate.modelData.time; color: Theme.textPrimary; font.pixelSize: Theme.fontSizeXS }
                        }
                    }
                }
            }
        }
    }
}
