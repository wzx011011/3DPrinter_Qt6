import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

Item {
    id: root
    required property var editorVm
    required property var viewport3d
    required property int gizmoPanelTopOffset
    required property var settingsVm

    // 2026-12-19 UI review (P2): the unit suffix and the volume readout used
    // to hardcode mm; read the Phase 241 units preference reactively (the
    // `units` Q_PROPERTY, SettingsViewModel) so the row tracks the same
    // mm <-> inch toggle the transform fields use.
    readonly property bool imperialUnits: root.settingsVm ? root.settingsVm.units === 1 : false

    // Volume display: the settings VM only converts lengths, so the cubic
    // factor is derived from the same displayLength(1mm) conversion the
    // length rows use (mm³ -> in³ divides by 25.4³).
    function displayVolume(volMm3) {
        if (!root.settingsVm)
            return { value: Number(volMm3).toFixed(0), unit: "mm³" }
        const factor = Math.pow(root.settingsVm.displayLength(1.0), 3)
        return {
            value: (volMm3 * factor).toFixed(factor < 1.0 ? 3 : 0),
            unit: root.settingsVm.lengthUnitLabel() + "³"
        }
    }

    // 2026-12-19 UI review (P1): the context-menu Simplify entry now opens
    // this panel (GizmoSimplify). Seed the target like upstream
    // GLGizmoSimplify on_activate (m_wanted_count defaults to the current
    // triangle count, :116-120) so the slider does not sit at the 100 floor.
    Connections {
        target: root.viewport3d
        function onGizmoModeChanged() {
            if (!root.editorVm
                    || root.viewport3d.gizmoMode !== GLViewport.GizmoSimplify)
                return
            if (root.editorVm.simplifyWantedCount > 0)
                return
            const current = root.editorVm.selectedObjectTriangleCount()
            if (current > 0)
                root.editorVm.simplifyWantedCount = current
        }
    }

        Repeater {
            model: root.editorVm && Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoMeasure
                   ? root.editorVm.measureOverlayLabels : []
            delegate: Text {
                required property var modelData
                x: {
                    var p = root.viewport3d.projectWorldToScreen(modelData.x, modelData.y, modelData.z)
                    return p.x + 8
                }
                y: {
                    var p = root.viewport3d.projectWorldToScreen(modelData.x, modelData.y, modelData.z)
                    return p.y - 10
                }
                text: modelData.label
                color: Theme.statusInfo
                font.pixelSize: Theme.fontSizeXS
                font.bold: true
                font.family: Theme.fontMono
                style: Text.Outline
                styleColor: Theme.bgPanel
                z: 150
            }
        }

        // 测量信息面板（对齐上游 GLGizmoMeasure::on_render_input_window）
        Rectangle {
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: measureContent.implicitWidth + 24
            height: measureContent.implicitHeight + 16
            radius: Theme.radiusMD
            color: Theme.bgFloating
            border.color: Theme.borderSubtle
            visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoMeasure && root.editorVm

            ColumnLayout {
                id: measureContent
                anchors.centerIn: parent
                spacing: 4

                // 测量拾取模式（对齐上游 GLGizmoMeasure selection mode）
                // X2: hand-drawn chips → system CxButton Segment pills.
                Row {
                    spacing: 4
                    Layout.alignment: Qt.AlignHCenter
                    Repeater {
                        model: [qsTr("点测量"), qsTr("特征测量")]
                        delegate: CxButton {
                            required property var modelData
                            required property int index
                            // 2026-12-19 UI review (P2): content-adaptive
                            // minimum (six-language labels never clip).
                            width: Math.max(60, implicitWidth)
                            compact: true
                            cxStyle: CxButton.Style.Segment
                            selected: root.editorVm && root.editorVm.measureSelectionMode === index
                            text: modelData
                            onClicked: if (root.editorVm) root.editorVm.measureSelectionMode = index
                        }
                    }
                }

                Row {
                    spacing: 16
                    // Phase 241 (PAGE-04): measure dimensions convert mm ->
                    // inch for display when the units preference is Imperial
                    // (upstream use_inches); the stored value stays mm.
                    // 2026-12-19 UI review (P2): X/Y axis colors now match
                    // the transform panel's axis accents (X statusError /
                    // Y accentLight / Z statusInfo) instead of the off-palette
                    // extruder/textTertiary pair.
                    Label { text: qsTr("X:"); color: Theme.statusError; font.pixelSize: Theme.fontSizeSM; font.bold: true; font.family: Theme.fontMono }
                    Label { text: root.editorVm ? (root.settingsVm ? root.settingsVm.displayLength(root.editorVm.measureDimensions.x) : root.editorVm.measureDimensions.x).toFixed(1) : "0.0"; color: Theme.textPrimary; font.pixelSize: Theme.fontSizeSM; font.family: Theme.fontMono }
                    Label { text: qsTr("Y:"); color: Theme.accentLight; font.pixelSize: Theme.fontSizeSM; font.bold: true; font.family: Theme.fontMono }
                    Label { text: root.editorVm ? (root.settingsVm ? root.settingsVm.displayLength(root.editorVm.measureDimensions.y) : root.editorVm.measureDimensions.y).toFixed(1) : "0.0"; color: Theme.textPrimary; font.pixelSize: Theme.fontSizeSM; font.family: Theme.fontMono }
                    Label { text: qsTr("Z:"); color: Theme.statusInfo; font.pixelSize: Theme.fontSizeSM; font.bold: true; font.family: Theme.fontMono }
                    Label { text: root.editorVm ? (root.settingsVm ? root.settingsVm.displayLength(root.editorVm.measureDimensions.z) : root.editorVm.measureDimensions.z).toFixed(1) : "0.0"; color: Theme.textPrimary; font.pixelSize: Theme.fontSizeSM; font.family: Theme.fontMono }
                    // Unit suffix for the converted readout (tracks the
                    // units preference reactively via imperialUnits).
                    Label { text: root.imperialUnits ? "in" : "mm"; color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                }
                Label {
                    // 2026-12-19 UI review (P2): the volume row hardcoded
                    // mm³; it converts through the same length unit now.
                    text: {
                        if (!root.editorVm)
                            return ""
                        const v = root.displayVolume(root.editorVm.measureDimensions.w)
                        return qsTr("体积: ") + v.value + " " + v.unit
                    }
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSizeXS
                    font.family: Theme.fontMono
                    Layout.alignment: Qt.AlignHCenter
                }
                // Phase 115 (MEASURE-04): the picked-feature readouts. Surfaces
                // the MeasureEngine angle / perpendicular distance / direct
                // distance live as the cursor moves (MS-03 visual feedback).
                // Mirrors the upstream GLGizmoMeasure.cpp:1990-2048 readout
                // rows. Empty until the second click completes the measure.
                Label {
                    visible: root.editorVm && root.editorVm.measureReadoutValid
                    text: root.editorVm && root.editorVm.measureAngleText
                          ? (qsTr("角度: ") + root.editorVm.measureAngleText)
                          : ""
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                    font.family: Theme.fontMono
                    Layout.alignment: Qt.AlignHCenter
                }
                Label {
                    visible: root.editorVm && root.editorVm.measureReadoutValid
                    text: root.editorVm && root.editorVm.measurePerpendicularDistanceText
                          ? (qsTr("垂直距离: ") + root.editorVm.measurePerpendicularDistanceText)
                          : ""
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                    font.family: Theme.fontMono
                    Layout.alignment: Qt.AlignHCenter
                }
                Label {
                    visible: root.editorVm && root.editorVm.measureReadoutValid
                    text: root.editorVm && root.editorVm.measureDirectDistanceText
                          ? (qsTr("直线距离: ") + root.editorVm.measureDirectDistanceText)
                          : ""
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                    font.family: Theme.fontMono
                    Layout.alignment: Qt.AlignHCenter
                }
                Label {
                    text: root.editorVm && root.editorVm.measureSelectionMode === 1
                        ? qsTr("点击网格面拾取特征 (点/边/圆/平面)")
                        : qsTr("点测量模式 — 显示选中对象尺寸")
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeXS
                    Layout.alignment: Qt.AlignHCenter
                }
                // Phase 115 (MEASURE-04): the live hover-feature indicator.
                // Surfaces the FeatureKind of the feature currently under the
                // cursor (MS-03 visual feedback) + the Shift-toggle hint.
                Label {
                    visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoMeasure && root.editorVm
                    text: {
                        if (!root.editorVm || root.editorVm.measureHoverFeatureKind === 0)
                            return qsTr("悬停特征: 无")
                        // OWzx::FeatureKind: 1=Point, 2=Edge, 4=Circle, 8=Plane
                        switch (root.editorVm.measureHoverFeatureKind) {
                            case 1: return qsTr("悬停特征: 点")
                            case 2: return qsTr("悬停特征: 边")
                            case 4: return qsTr("悬停特征: 圆")
                            case 8: return qsTr("悬停特征: 平面")
                            default: return qsTr("悬停特征: 未知")
                        }
                    }
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeXS
                    Layout.alignment: Qt.AlignHCenter
                }
                Label {
                    visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoMeasure
                    // 2026-12-19 UI review (P2): dropped the developer
                    // annotation that leaked into the user-visible hint.
                    text: qsTr("Shift = 点测量")
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeXS
                    Layout.alignment: Qt.AlignHCenter
                }
            }
        }

        // Flatten 信息面板（对齐上游 GLGizmoFlatten::on_render_input_window）

        Rectangle {
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: hollowContent.implicitWidth + 24
            height: hollowContent.implicitHeight + 16
            radius: Theme.radiusMD
            color: Theme.bgFloating
            border.color: Theme.borderSubtle
            visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoHollow && root.editorVm

            ColumnLayout {
                id: hollowContent
                anchors.centerIn: parent
                spacing: 6

                Text {
                    text: qsTr("SLA 空洞标记")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                    Layout.alignment: Qt.AlignHCenter
                }

                // 启用/禁用空洞（对齐上游 GLGizmoHollow m_enable_hollowing）
                // X2: the hand-drawn hollow capsule switch (PreparePage:3450
                // in the audit) joins the Cx* system as a real CxSwitch — the
                // same control the Cut panel already used.
                RowLayout {
                    spacing: 8
                    Layout.alignment: Qt.AlignHCenter
                    Text { text: qsTr("启用空洞化:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSwitch {
                        checked: root.editorVm ? root.editorVm.hollowEnabled : false
                        onToggled: if (root.editorVm) root.editorVm.hollowEnabled = checked
                    }
                }

                // 钻孔半径（对齐上游 m_new_hole_radius）
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    Text { text: qsTr("钻孔半径:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSlider {
                        from: 0.5; to: 10; stepSize: 0.1
                        value: root.editorVm ? root.editorVm.hollowHoleRadius : 2
                        implicitWidth: 100
                        onMoved: if (root.editorVm) root.editorVm.hollowHoleRadius = value
                    }
                    Text {
                        text: root.editorVm ? root.editorVm.hollowHoleRadius.toFixed(1) : "2.0"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 30
                    }
                }

                // 钻孔高度（对齐上游 m_new_hole_height）
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    Text { text: qsTr("钻孔高度:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSlider {
                        from: 1; to: 20; stepSize: 0.5
                        value: root.editorVm ? root.editorVm.hollowHoleHeight : 6
                        implicitWidth: 100
                        onMoved: if (root.editorVm) root.editorVm.hollowHoleHeight = value
                    }
                    Text {
                        text: root.editorVm ? root.editorVm.hollowHoleHeight.toFixed(1) : "6.0"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 30
                    }
                }

                // 空洞偏移（对齐上游 m_offset_stash）
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    Text { text: qsTr("偏移:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSlider {
                        from: 0.5; to: 10; stepSize: 0.1
                        value: root.editorVm ? root.editorVm.hollowOffset : 3
                        implicitWidth: 100
                        onMoved: if (root.editorVm) root.editorVm.hollowOffset = value
                    }
                    Text {
                        text: root.editorVm ? root.editorVm.hollowOffset.toFixed(1) : "3.0"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 30
                    }
                }

                // 删除选中钻孔 (X2: hand-drawn → CxButton)
                CxButton {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("删除全部 (%1)").arg(root.editorVm ? root.editorVm.hollowHoleCount : 0)
                    compact: true
                    cxStyle: CxButton.Style.Secondary
                    // MVP clears ALL holes on the object (no per-point
                    // selection yet), so label says "删除全部" not "删除选中".
                    onClicked: if (root.editorVm) root.editorVm.deleteSelectedHollowPoints()
                }
            }
        }

        // Brim Ears 边耳控制面板（对齐上游 GLGizmoBrimEars::on_render_input_window）
        Rectangle {
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: brimEarsContent.implicitWidth + 24
            height: brimEarsContent.implicitHeight + 16
            radius: Theme.radiusMD
            color: Theme.bgFloating
            border.color: Theme.borderSubtle
            visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoBrimEars && root.editorVm

            ColumnLayout {
                id: brimEarsContent
                anchors.centerIn: parent
                spacing: 6

                Text {
                    text: qsTr("边耳")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                    Layout.alignment: Qt.AlignHCenter
                }

                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    Text { text: qsTr("边耳半径:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSlider {
                        from: 0.1; to: 100; stepSize: 0.1
                        value: root.editorVm ? root.editorVm.brimEarRadius : 3.2
                        implicitWidth: 100
                        onMoved: if (root.editorVm) root.editorVm.brimEarRadius = value
                    }
                    Text {
                        text: root.editorVm ? root.editorVm.brimEarRadius.toFixed(1) : "3.2"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 30
                    }
                }

                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    Text { text: qsTr("最大角度:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSlider {
                        from: 0; to: 180; stepSize: 1
                        value: root.editorVm ? root.editorVm.brimEarsMaxAngle : 125
                        implicitWidth: 100
                        onMoved: if (root.editorVm) root.editorVm.brimEarsMaxAngle = value
                    }
                    Text {
                        text: root.editorVm ? root.editorVm.brimEarsMaxAngle.toFixed(0) : "125"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 30
                    }
                }

                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    Text { text: qsTr("检测半径:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSlider {
                        from: 0; to: 10; stepSize: 0.1
                        value: root.editorVm ? root.editorVm.brimEarsDetectionLength : 1
                        implicitWidth: 100
                        onMoved: if (root.editorVm) root.editorVm.brimEarsDetectionLength = value
                    }
                    Text {
                        text: root.editorVm ? root.editorVm.brimEarsDetectionLength.toFixed(1) : "1.0"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 30
                    }
                }

                RowLayout {
                    spacing: 8
                    Layout.alignment: Qt.AlignHCenter
                    Text { text: qsTr("仅外轮廓:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSwitch {
                        checked: root.editorVm ? root.editorVm.brimEarsOuterOnly : false
                        onToggled: if (root.editorVm) root.editorVm.brimEarsOuterOnly = checked
                    }
                }

                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    CxButton {
                        text: qsTr("自动生成")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        onClicked: if (root.editorVm) root.editorVm.autoGenerateBrimEars()
                    }
                    CxButton {
                        text: qsTr("删除选中")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        onClicked: if (root.editorVm) root.editorVm.deleteSelectedBrimEarPoints()
                    }
                    CxButton {
                        text: qsTr("删除全部 (%1)").arg(root.editorVm ? root.editorVm.brimEarPointCount : 0)
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        onClicked: if (root.editorVm) root.editorVm.clearBrimEarPoints()
                    }
                }

                // 上游警告：brim_type 未设 painted 时边耳不生效（GLGizmoBrimEars.cpp:781）
                ColumnLayout {
                    spacing: 4
                    visible: root.editorVm && !root.editorVm.brimEarsPainted
                    Text {
                        text: qsTr("警告：边耳类型未设置为“已绘制”，边耳将不生效！")
                        color: Theme.statusWarning
                        font.pixelSize: Theme.fontSizeXS
                        wrapMode: Text.WordWrap
                        Layout.maximumWidth: 240
                    }
                    CxButton {
                        text: qsTr("将此对象边耳类型设为“已绘制”")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        Layout.alignment: Qt.AlignHCenter
                        onClicked: if (root.editorVm) root.editorVm.setBrimTypePainted()
                    }
                }

                Text {
                    visible: root.editorVm && root.editorVm.brimEarsInvalidCount > 0
                    text: root.editorVm ? qsTr("警告: %1 个无效边耳").arg(root.editorVm.brimEarsInvalidCount) : ""
                    color: Theme.statusWarning
                    font.pixelSize: Theme.fontSizeXS
                }
            }
        }

        // 简化模型控制面板（对齐上游 GLGizmoSimplify）
        Rectangle {
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: simplifyContent.implicitWidth + 24
            height: simplifyContent.implicitHeight + 16
            radius: Theme.radiusMD
            color: Theme.bgFloating
            border.color: Theme.borderSubtle
            visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoSimplify && root.editorVm

            ColumnLayout {
                id: simplifyContent
                anchors.centerIn: parent
                spacing: 6

                Text {
                    text: qsTr("模型简化")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                    Layout.alignment: Qt.AlignHCenter
                }

                // 当前三角面数（对齐上游 GLGizmoSimplify m_triangles_count）
                // 2026-12-19 UI review: selectedObjectTriangleCount is a
                // Q_INVOKABLE, not a Q_PROPERTY — the old bare read rendered
                // the function source instead of a count. Call it against a
                // selection-driven tick so the readout refreshes with the
                // selection and after mesh edits (stateChanged).
                property int triangleCountTick: 0
                Connections {
                    target: root.editorVm
                    function onSelectionChanged() { simplifyContent.triangleCountTick++ }
                    function onStateChanged() { simplifyContent.triangleCountTick++ }
                }
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    Text { text: qsTr("当前面数:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    Text {
                        text: {
                            if (!root.editorVm)
                                return "0"
                            void simplifyContent.triangleCountTick
                            return root.editorVm.selectedObjectTriangleCount().toLocaleString()
                        }
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                    }
                }

                // 目标面数（对齐上游 GLGizmoSimplify wanted_count）
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    Text { text: qsTr("目标面数:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSlider {
                        from: 100; to: 500000; stepSize: 100
                        value: root.editorVm ? root.editorVm.simplifyWantedCount : 0
                        implicitWidth: 100
                        onMoved: if (root.editorVm) root.editorVm.simplifyWantedCount = value
                    }
                    Text {
                        text: root.editorVm ? root.editorVm.simplifyWantedCount.toLocaleString() : "0"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 50
                    }
                }

                // 最大误差（对齐上游 GLGizmoSimplify max_error）
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    Text { text: qsTr("最大误差:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSlider {
                        from: 0.001; to: 1.0; stepSize: 0.001
                        value: root.editorVm ? root.editorVm.simplifyMaxError : 0
                        implicitWidth: 100
                        onMoved: if (root.editorVm) root.editorVm.simplifyMaxError = value
                    }
                    Text {
                        text: root.editorVm ? root.editorVm.simplifyMaxError.toFixed(3) : "0.000"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 40
                    }
                }

                // Phase 240 (GIZ-06): three-stage preview flow (upstream
                // GLGizmoSimplify start/preview/apply + cancel). Preview runs
                // the decimation on a copy (no model mutation) and reports the
                // resulting facet count; Apply commits (undoable); Cancel
                // drops the preview.
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    // X2: hand-drawn simplify flow buttons → CxButton.
                    CxButton {
                        text: root.editorVm && root.editorVm.simplifyPreviewRunning
                              ? qsTr("计算中…") : qsTr("预览简化")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        enabled: !(root.editorVm && root.editorVm.simplifyPreviewRunning)
                        onClicked: if (root.editorVm) root.editorVm.simplifyPreviewStart()
                    }
                    CxButton {
                        visible: root.editorVm && root.editorVm.simplifyPreviewValid
                        text: qsTr("应用")
                        compact: true
                        cxStyle: CxButton.Style.Primary
                        onClicked: if (root.editorVm) root.editorVm.simplifyPreviewApply()
                    }
                    CxButton {
                        visible: root.editorVm && root.editorVm.simplifyPreviewValid
                        text: qsTr("取消")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        onClicked: if (root.editorVm) root.editorVm.simplifyPreviewCancel()
                    }
                }

                // Phase 240 (GIZ-06): preview facet-count readout.
                Text {
                    visible: root.editorVm && root.editorVm.simplifyPreviewValid
                    text: root.editorVm
                          ? qsTr("预览面数: %1").arg(root.editorVm.simplifyPreviewTriangleCount.toLocaleString())
                          : ""
                    color: Theme.statusInfo
                    font.pixelSize: Theme.fontSizeXS
                    font.family: Theme.fontMono
                    Layout.alignment: Qt.AlignHCenter
                }
            }
        }

        // MMU 多耗材分段控制面板（对齐上游 GLGizmoMmuSegmentation）

        Rectangle {
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: drillContent.implicitWidth + 24
            height: drillContent.implicitHeight + 16
            radius: Theme.radiusMD
            color: Theme.bgFloating
            border.color: Theme.borderSubtle
            visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoDrill && root.editorVm

            ColumnLayout {
                id: drillContent
                anchors.centerIn: parent
                spacing: 6

                Text { text: qsTr("钻孔"); color: Theme.textPrimary; font.pixelSize: Theme.fontSizeSM; font.bold: true; Layout.alignment: Qt.AlignHCenter }

                Text { text: qsTr("半径"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                CxSpinBox { Layout.preferredWidth: 80; value: root.editorVm ? root.editorVm.drillRadius : 5; from: 1; to: 50; onValueModified: if (root.editorVm) root.editorVm.drillRadius = value }

                Text { text: qsTr("深度"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                CxSpinBox { Layout.preferredWidth: 80; value: root.editorVm ? root.editorVm.drillDepth : 50; from: 1; to: 200; onValueModified: if (root.editorVm) root.editorVm.drillDepth = value }

                Text { text: qsTr("形状"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                CxComboBox { Layout.preferredWidth: 80; model: [qsTr("圆形"), qsTr("三角形"), qsTr("方形")]; currentIndex: root.editorVm ? root.editorVm.drillShape : 0; onActivated: if (root.editorVm) root.editorVm.drillShape = currentIndex }

                Text { text: qsTr("方向"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                CxComboBox { Layout.preferredWidth: 80; model: [qsTr("法线"), qsTr("平行平台"), qsTr("垂直屏幕")]; currentIndex: root.editorVm ? root.editorVm.drillDirection : 0; onActivated: if (root.editorVm) root.editorVm.drillDirection = currentIndex }

                // Phase 173 (CL-03): migrated from Rectangle+Text+MouseArea
                // pseudo-button to CxButton (compact Secondary).
                CxButton {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("执行钻孔")
                    compact: true
                    cxStyle: CxButton.Style.Secondary
                    onClicked: if (root.editorVm) root.editorVm.drillSelected()
                }
            }
        }

        // Emboss control panel (对齐上游 GLGizmoEmboss)

        Rectangle {
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: boolContent.implicitWidth + 24
            height: boolContent.implicitHeight + 16
            radius: Theme.radiusMD
            color: Theme.bgFloating
            border.color: Theme.borderSubtle
            visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoMeshBoolean && root.editorVm

            ColumnLayout {
                id: boolContent
                anchors.centerIn: parent
                spacing: 6

                Text { text: qsTr("布尔运算"); color: Theme.textPrimary; font.pixelSize: Theme.fontSizeSM; font.bold: true; Layout.alignment: Qt.AlignHCenter }

                Text { text: qsTr("运算类型"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                CxComboBox { Layout.preferredWidth: 100; model: [qsTr("并集"), qsTr("差集"), qsTr("交集")]; currentIndex: root.editorVm ? root.editorVm.booleanOperation : 1; onActivated: if (root.editorVm) root.editorVm.booleanOperation = currentIndex }

                // Pin delete-input checkboxes (GLGizmoMeshBoolean): default
                // off for both diff and inter modes; union always consumes
                // the tool volume.
                CxCheckBox {
                    visible: root.editorVm && root.editorVm.booleanOperation === 1
                    text: qsTr("删除工具体积")
                    checked: root.editorVm ? root.editorVm.booleanDeleteInputDiff : false
                    onToggled: if (root.editorVm) root.editorVm.booleanDeleteInputDiff = checked
                }
                CxCheckBox {
                    visible: root.editorVm && root.editorVm.booleanOperation === 2
                    text: qsTr("删除工具体积")
                    checked: root.editorVm ? root.editorVm.booleanDeleteInputInter : false
                    onToggled: if (root.editorVm) root.editorVm.booleanDeleteInputInter = checked
                }

                Text { visible: !root.editorVm || root.editorVm.selectedObjectCount < 2; text: qsTr("需选中 2 个以上对象"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS; Layout.alignment: Qt.AlignHCenter }

                // Phase 173 (CL-03): migrated from Rectangle+Text+MouseArea
                // pseudo-button to CxButton (compact Secondary).
                // 2026-12-19 UI review (P2): the execute button used to stay
                // clickable under a <2-object selection (only the hint text
                // explained the gate) — the button now carries the gate.
                CxButton {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("执行运算")
                    compact: true
                    cxStyle: CxButton.Style.Secondary
                    enabled: root.editorVm && root.editorVm.selectedObjectCount >= 2
                    onClicked: if (root.editorVm) root.editorVm.booleanExecute()
                }
            }
        }

        // FaceDetector control panel follows in the Rectangle below.

        Rectangle {
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: fdContent.implicitWidth + 24
            height: fdContent.implicitHeight + 16
            radius: Theme.radiusMD
            color: Theme.bgFloating
            border.color: Theme.borderSubtle
            visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoFaceDetector && root.editorVm

            ColumnLayout {
                id: fdContent
                anchors.centerIn: parent
                spacing: 6

                Text { text: qsTr("面检测"); color: Theme.textPrimary; font.pixelSize: Theme.fontSizeSM; font.bold: true; Layout.alignment: Qt.AlignHCenter }

                Text { text: qsTr("角度阈值"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                CxSpinBox { Layout.preferredWidth: 80; value: root.editorVm ? root.editorVm.faceDetectorAngle : 5; from: 1; to: 90; onValueModified: if (root.editorVm) root.editorVm.faceDetectorAngle = value }

                Text { text: qsTr("检测与 Z 轴平行的平面"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS; Layout.alignment: Qt.AlignHCenter }

                // Phase 173 (CL-03): migrated from Rectangle+Text+MouseArea
                // pseudo-button to CxButton (compact Secondary).
                CxButton {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("执行检测")
                    compact: true
                    cxStyle: CxButton.Style.Secondary
                    onClicked: if (root.editorVm) root.editorVm.detectFlatFaces()
                }
            }
        }

        // Text tool control panel (对齐上游 GLGizmoText)

        Rectangle {
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: slaContent.implicitWidth + 24
            height: slaContent.implicitHeight + 16
            radius: Theme.radiusMD
            color: Theme.bgFloating
            border.color: Theme.borderSubtle
            visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoSlaSupports && root.editorVm

            ColumnLayout {
                id: slaContent
                anchors.centerIn: parent
                spacing: 6

                Text { text: qsTr("SLA 支撑"); color: Theme.textPrimary; font.pixelSize: Theme.fontSizeSM; font.bold: true; Layout.alignment: Qt.AlignHCenter }

                Text { text: qsTr("点击模型表面添加支撑点"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS; Layout.alignment: Qt.AlignHCenter; wrapMode: Text.Wrap; Layout.maximumWidth: 120 }
                Text { text: qsTr("右键删除单个支撑"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS; Layout.alignment: Qt.AlignHCenter }
                Text { text: qsTr("（需 SLA 切片配置）"); color: Theme.statusWarning; font.pixelSize: Theme.fontSizeXS; Layout.alignment: Qt.AlignHCenter }
            }
        }


}
