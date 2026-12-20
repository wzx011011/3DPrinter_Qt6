import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

Item {
    id: root
    required property var editorVm
    property var configVm: Backend.configViewModel
    readonly property var mixedSlots: configVm ? configVm.mixedFilamentSlotList : []
    MixedFilamentHost {
        id: paintMix
        configVm: root.configVm
        editorVm: root.editorVm
        onSlotCommitted: slot => root.editorVm.mmuSelectedExtruder = slot
    }
    required property var viewport3d
    required property int gizmoPanelTopOffset

    // 2026-12-19 UI review (P1): the three paint panels used to reach the
    // page shell's deleteConfirm through a dynamic-scope bare id, and seam /
    // MMU clear-all fired with no confirmation at all (support paint was
    // the only confirmed one). The dialog is self-hosted now: destructive
    // clears retitle this shared instance per action (same contract as the
    // page shell's ConfirmDialog) and the page shell keeps its own dialog
    // for its own triggers.
    ConfirmDialog {
        id: paintClearConfirm
        destructive: true
    }

    // GLCanvas3D::SectionView is shared across the painter gizmos.
    component SectionControls: RowLayout {
        spacing: 6
        Layout.alignment: Qt.AlignHCenter
        Text {
            text: qsTr("截面:")
            color: Theme.textMuted
            font.pixelSize: Theme.fontSizeXS
        }
        CxSlider {
            objectName: "paintSectionSlider"
            from: 0
            to: 100
            stepSize: 1
            value: root.editorVm ? Math.round(root.editorVm.paintClippingPosition * 100) : 0
            implicitWidth: 90
            onMoved: if (root.editorVm) root.editorVm.paintClippingPosition = value / 100.0
        }
        Text {
            text: (root.editorVm ? root.editorVm.paintClippingPosition : 0).toFixed(2)
            color: Theme.textPrimary
            font.pixelSize: Theme.fontSizeXS
            font.family: Theme.fontMono
            Layout.preferredWidth: 32
        }
        CxButton {
            objectName: "paintSectionAlign"
            text: qsTr("设置视角")
            compact: true
            cxStyle: CxButton.Style.Secondary
            onClicked: if (root.viewport3d) root.viewport3d.alignPaintClippingToCamera()
        }
        CxButton {
            objectName: "paintSectionReset"
            text: qsTr("重置")
            compact: true
            cxStyle: CxButton.Style.Secondary
            enabled: root.editorVm && root.editorVm.paintClippingPosition > 0
            onClicked: if (root.editorVm) root.editorVm.resetPaintClippingPlane()
        }
    }

        Rectangle {
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: supportPaintContent.implicitWidth + 24
            height: supportPaintContent.implicitHeight + 16
            radius: Theme.radiusMD
            color: Theme.bgFloating
            border.color: Theme.borderSubtle
            visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoSupportPaint && root.editorVm

            ColumnLayout {
                id: supportPaintContent
                anchors.centerIn: parent
                spacing: 6

                Text {
                    text: qsTr("支撑绘制")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                    Layout.alignment: Qt.AlignHCenter
                }

                // Count readouts (enforced / blocked).
                RowLayout {
                    spacing: 12
                    Layout.alignment: Qt.AlignHCenter
                    Text {
                        text: qsTr("已强制: %1").arg(root.editorVm.enforcedSupportCount)
                        color: Theme.accent
                        font.pixelSize: Theme.fontSizeSM
                    }
                    Text {
                        text: qsTr("已阻止: %1").arg(root.editorVm.blockedSupportCount)
                        color: Theme.statusWarning
                        font.pixelSize: Theme.fontSizeSM
                    }
                }

                // Tool selector (对齐上游 GLGizmoFdmSupports m_current_tool):
                // 1=Enforcer (green), 2=Blocker (red). Bound to supportPaintTool.
                // X2: hand-drawn chips → system CxButton Segment pills.
                // 2026-12-19 UI review (P1): the enforcer/blocker state used
                // to share the plain accent fill with the brush-type pills,
                // flattening the two selector tiers into one green mass.
                // Upstream paints enforcer green / blocker red
                // (GLGizmoFdmSupports), so the selected fill is tinted per
                // tool while the brush pills stay neutral accent.
                Row {
                    spacing: 4
                    Layout.alignment: Qt.AlignHCenter
                    Repeater {
                        model: [{label: qsTr("强制"), val: 1, fill: Theme.accent},
                                {label: qsTr("阻止"), val: 2, fill: Theme.statusError}]
                        delegate: CxButton {
                            required property var modelData
                            width: Math.max(72, implicitWidth)
                            compact: true
                            cxStyle: CxButton.Style.Segment
                            selectedColor: modelData.fill
                            selected: root.editorVm && root.editorVm.supportPaintTool === modelData.val
                            text: modelData.label
                            onClicked: if (root.editorVm) root.editorVm.supportPaintTool = modelData.val
                        }
                    }
                }

                // Tool type selector (Phase 240 GIZ-02, upstream
                // GLGizmoPainterBase ToolType): 0=Brush, 2=SmartFill,
                // 3=GapFill (PAINT-GAPFILL-PORT, upstream GLGizmoFdmSupports
                // ImGui::GapFillIcon). Selecting SmartFill makes clicks
                // seed-fill (Shift+click also triggers a seed fill regardless
                // of the tool); GapFill shows the fragment view + area slider.
                Row {
                    spacing: 4
                    Layout.alignment: Qt.AlignHCenter
                    Repeater {
                        model: [{label: qsTr("笔刷"), val: 0}, {label: qsTr("智能填充"), val: 2}, {label: qsTr("缝隙填充"), val: 3}]
                        delegate: CxButton {
                            required property var modelData
                            // 2026-12-19 UI review (P1): fixed widths clipped
                            // six-language labels; pills size to content with
                            // the former width as the minimum.
                            width: Math.max(76, implicitWidth)
                            compact: true
                            cxStyle: CxButton.Style.Segment
                            selected: root.editorVm && root.editorVm.supportPaintToolType === modelData.val
                            text: modelData.label
                            onClicked: if (root.editorVm) root.editorVm.supportPaintToolType = modelData.val
                        }
                    }
                }

                // Smart-fill angle threshold (upstream m_smart_fill_angle; the
                // maximal angle between two facets painted by the same fill).
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm && root.editorVm.supportPaintToolType === 2
                    Text { text: qsTr("填充角度:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSlider {
                        from: 1; to: 90; stepSize: 1
                        value: root.editorVm ? root.editorVm.supportPaintSmartFillAngle : 30
                        implicitWidth: 90
                        onMoved: if (root.editorVm) root.editorVm.supportPaintSmartFillAngle = value
                    }
                    Text {
                        text: (root.editorVm ? root.editorVm.supportPaintSmartFillAngle : 30).toFixed(0) + "°"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 32
                    }
                }

                // Gap-fill area threshold (PAINT-GAPFILL-PORT, upstream
                // gap_area slider, GLGizmoFdmSupports.cpp:383-386: mm2, 0..5,
                // 0.2 step; TriangleSelectorPatch::GapAreaMin/Max/Step).
                // Facets whose leaf area is below it render in the amber -3
                // fragment view.
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm && root.editorVm.supportPaintToolType === 3
                    Text { text: qsTr("缝隙面积:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSlider {
                        from: 0; to: 5; stepSize: 0.2
                        value: root.editorVm ? root.editorVm.supportPaintGapArea : 1
                        implicitWidth: 90
                        onMoved: if (root.editorVm) root.editorVm.supportPaintGapArea = value
                    }
                    Text {
                        text: (root.editorVm ? root.editorVm.supportPaintGapArea : 1).toFixed(2) + "mm²"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 52
                    }
                }

                SectionControls {}

                // Overhang-only filter (upstream m_paint_on_overhangs_only +
                // m_highlight_by_angle_threshold_deg, GLGizmoPainterBase.hpp:
                // 279-280): restricts painting/filling to facets steeper than
                // the threshold angle.
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    CxCheckBox {
                        text: qsTr("仅悬垂面")
                        checked: root.editorVm ? root.editorVm.supportPaintOnOverhangsOnly : false
                        onToggled: if (root.editorVm) root.editorVm.supportPaintOnOverhangsOnly = checked
                    }
                    CxSlider {
                        visible: root.editorVm && root.editorVm.supportPaintOnOverhangsOnly
                        from: 0; to: 90; stepSize: 1
                        value: root.editorVm ? root.editorVm.supportPaintOverhangAngle : 0
                        implicitWidth: 70
                        onMoved: if (root.editorVm) root.editorVm.supportPaintOverhangAngle = value
                    }
                    Text {
                        visible: root.editorVm && root.editorVm.supportPaintOnOverhangsOnly
                        text: (root.editorVm ? root.editorVm.supportPaintOverhangAngle : 0).toFixed(0) + "°"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 32
                    }
                }

                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    Text { text: qsTr("半径:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSlider {
                        from: 0.05; to: 20; stepSize: 0.1
                        value: root.editorVm ? root.editorVm.supportPaintCursorRadius : 2
                        implicitWidth: 100
                        onMoved: if (root.editorVm) root.editorVm.supportPaintCursorRadius = value
                    }
                    Text {
                        text: root.editorVm ? root.editorVm.supportPaintCursorRadius.toFixed(1) : "2.0"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 30
                    }
                }

                // Cursor type combo (Sphere=1 / Circle=0, 对齐 PaintCursorType).
                // X2: hand-drawn chips → system CxButton Segment pills.
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    Text { text: qsTr("光标:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    Repeater {
                        model: [{label: qsTr("球体"), val: 1}, {label: qsTr("圆形"), val: 0}]
                        delegate: CxButton {
                            required property var modelData
                            width: Math.max(56, implicitWidth)
                            compact: true
                            cxStyle: CxButton.Style.Segment
                            selected: root.editorVm && root.editorVm.supportPaintCursorType === modelData.val
                            text: modelData.label
                            onClicked: if (root.editorVm) root.editorVm.supportPaintCursorType = modelData.val
                        }
                    }
                }

                // Clear button (X2: hand-drawn → CxButton).
                CxButton {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("清除全部")
                    compact: true
                    cxStyle: CxButton.Style.Secondary
                    // v5.14: confirm before wiping all painted facets
                    // (UI-REVIEW blocker: fired instantly before).
                    // 2026-12-19 UI review (P1): routes through the panel's
                    // own dialog instead of the page shell's bare-id dialog.
                    onClicked: {
                        paintClearConfirm.dialogTitle = qsTr("清除全部绘制数据")
                        paintClearConfirm.message = qsTr("确定要清除当前对象的全部绘制数据吗？")
                        paintClearConfirm.confirmText = qsTr("清除")
                        paintClearConfirm.openWithAction(function() {
                            if (root.editorVm) root.editorVm.clearSupportPaintOnSelection()
                        })
                    }
                }
            }
        }

        // Phase 240 (GIZ-05): 2D measure annotation overlay projected from the
        // 3D anchor points (upstream renders the value on the 3D dimension
        // line; the RHI renderer has no text pipeline, so the label is a QML
        // Text projected via root.viewport3d.projectWorldToScreen -- documented
        // upstream delta, position follows the camera each frame).

        Rectangle {
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: seamContent.implicitWidth + 24
            height: seamContent.implicitHeight + 16
            radius: Theme.radiusMD
            color: Theme.bgFloating
            border.color: Theme.borderSubtle
            visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoSeamPaint && root.editorVm

            ColumnLayout {
                id: seamContent
                anchors.centerIn: parent
                spacing: 6

                Text {
                    text: qsTr("缝线绘制")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                    Layout.alignment: Qt.AlignHCenter
                }

                // 工具选择（对齐上游 GLGizmoSeam m_current_tool）
                // X2: hand-drawn chips → system CxButton Segment pills.
                // 2026-12-19 UI review (P1): enforcer/blocker fill tint
                // mirrors the support panel's tool tier.
                Row {
                    spacing: 4
                    Layout.alignment: Qt.AlignHCenter
                    Repeater {
                        model: [{label: qsTr("强制缝线"), val: 1, fill: Theme.accent},
                                {label: qsTr("阻止缝线"), val: 2, fill: Theme.statusError}]
                        delegate: CxButton {
                            required property var modelData
                            width: Math.max(72, implicitWidth)
                            compact: true
                            cxStyle: CxButton.Style.Segment
                            selectedColor: modelData.fill
                            selected: root.editorVm && root.editorVm.seamPaintTool === modelData.val
                            text: modelData.label
                            onClicked: if (root.editorVm) root.editorVm.seamPaintTool = modelData.val
                        }
                    }
                }

                // 光标半径
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    Text { text: qsTr("半径:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSlider {
                        from: 0.05; to: 20; stepSize: 0.1
                        value: root.editorVm ? root.editorVm.seamPaintCursorRadius : 2
                        implicitWidth: 100
                        onMoved: if (root.editorVm) root.editorVm.seamPaintCursorRadius = value
                    }
                    Text {
                        text: root.editorVm ? root.editorVm.seamPaintCursorRadius.toFixed(1) : "2.0"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 30
                    }
                }

                SectionControls {}

                // P11.B2.3（对齐上游 GLGizmoSeam.cpp:322）：缝线面板只提供
                // Vertical 锁——拖动笔画锁定在按下点所在列。
                CxCheckBox {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("垂直")
                    checked: root.editorVm ? root.editorVm.paintLockAxis === 1 : false
                    onToggled: if (root.editorVm) root.editorVm.paintLockAxis = checked ? 1 : 0
                }

                // 清除按钮 (X2: hand-drawn → CxButton)
                // 2026-12-19 UI review (P1): seam clear-all used to fire
                // instantly while support paint confirmed — destructive paint
                // wipes now share the one confirm contract (undoable via
                // Ctrl+Z, noted in the dialog copy).
                CxButton {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("清除全部")
                    compact: true
                    cxStyle: CxButton.Style.Secondary
                    onClicked: {
                        paintClearConfirm.dialogTitle = qsTr("清除全部缝线")
                        paintClearConfirm.message = qsTr("确定要清除当前对象的全部缝线数据吗？可通过撤销（Ctrl+Z）恢复。")
                        paintClearConfirm.confirmText = qsTr("清除")
                        paintClearConfirm.openWithAction(function() {
                            if (root.editorVm) root.editorVm.clearSeamPaintOnSelection()
                        })
                    }
                }
            }
        }

        // Hollow SLA 空洞标记控制面板（对齐上游 GLGizmoHollow::on_render_input_window）

        Rectangle {
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: mmuContent.implicitWidth + 24
            height: mmuContent.implicitHeight + 16
            radius: Theme.radiusMD
            color: Theme.bgFloating
            border.color: Theme.borderSubtle
            visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoMmuSegmentation && root.editorVm

            ColumnLayout {
                id: mmuContent
                anchors.centerIn: parent
                spacing: 6

                Text {
                    text: qsTr("MMU 分段")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                    Layout.alignment: Qt.AlignHCenter
                }

                Grid {
                    columns: 8
                    spacing: 4
                    Layout.alignment: Qt.AlignHCenter
                    visible: !!root.editorVm && root.editorVm.mmuExtruderCount > 1
                    Repeater {
                        model: root.editorVm ? root.editorVm.mmuExtruderCount : 0
                        delegate: AbstractButton {
                            id: paintColor
                            required property int index
                            objectName: "mmuFilament" + index
                            width: 28
                            height: 28
                            readonly property bool current: !!root.editorVm && root.editorVm.mmuSelectedExtruder === index
                            readonly property var mix: root.configVm
                                ? root.mixedSlots.find(m => m.slot === paintColor.index) : null
                            readonly property color swatch: mix?.color || root.editorVm?.mmuExtruderColors?.[index] || Theme.bgInset
                            Accessible.name: qsTr("涂装耗材 %1").arg(index + 1)
                            Accessible.checked: current
                            hoverEnabled: true
                            ToolTip.visible: hovered && !!mix
                            ToolTip.text: mix?.broken ? qsTr("耗材缺失或不匹配。点击修复混色。") : (mix?.sourceLabel || "")
                            background: Rectangle {
                                radius: Theme.radiusSM
                                color: paintColor.swatch
                                border.width: paintColor.current || paintColor.visualFocus ? 3 : 1
                                border.color: paintColor.current || paintColor.visualFocus ? Theme.borderFocus : Theme.borderDefault
                                Text {
                                    anchors.centerIn: parent
                                    text: (paintColor.mix?.broken ? "! " : "") + (paintColor.index + 1)
                                    color: paintColor.swatch.hslLightness > 0.55 ? "black" : "white"
                                    font.pixelSize: Theme.fontSizeSM
                                    font.bold: true
                                }
                            }
                            onClicked: {
                                if (mix?.broken)
                                    paintMix.openFor(index)
                                else
                                    root.editorVm.mmuSelectedExtruder = index
                            }
                        }
                    }
                }
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    CxButton {
                        objectName: "paintAddMix"
                        text: qsTr("调色")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        onClicked: paintMix.openFor(-1)
                    }
                    CxButton {
                        objectName: "paintEditMix"
                        text: qsTr("编辑混色")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        visible: !!root.configVm && !!root.editorVm
                            && root.mixedSlots.some(m => m.slot === root.editorVm.mmuSelectedExtruder)
                        onClicked: paintMix.openFor(root.editorVm.mmuSelectedExtruder)
                    }
                }

                // Honest single-material notice (对齐上游 MM-03: when
                // mmuExtruderCount<=1, the gizmo should explain that multi-
                // material painting requires a multi-extruder printer config).
                Text {
                    visible: root.editorVm && root.editorVm.mmuExtruderCount <= 1
                    text: qsTr("需要多耗材打印机配置")
                    color: Theme.statusWarning
                    font.pixelSize: Theme.fontSizeXS
                    Layout.alignment: Qt.AlignHCenter
                }

                // 当前选中耗材提示（对齐上游 m_selected_extruder_idx）
                Text {
                    text: qsTr("当前耗材: %1").arg(
                        root.editorVm ? root.editorVm.mmuSelectedExtruder + 1 : 1)
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSizeXS
                    Layout.alignment: Qt.AlignHCenter
                }

                // PAINT-MMU-TOOLS: tool selector (对齐上游
                // GLGizmoMmuSegmentation.cpp:504-551 六个工具图标 -- Qt6 以
                // chip 呈现). 0=笔刷(Brush), 1=桶填充(Bucket fill /
                // FillButtonIcon), 4=高度范围(Height range / HeightRangeIcon),
                // 3=缝隙填充(Gap fill / GapFillIcon); 指针笔刷(Pointer /
                // TriangleButtonIcon)是笔刷工具下的光标类型, 见下一行.
                // Bound to the MMU gizmo's own mmuPaintTool (upstream keeps
                // one m_current_tool per painter gizmo instance).
                Row {
                    spacing: 4
                    Layout.alignment: Qt.AlignHCenter
                    Repeater {
                        model: [{label: qsTr("笔刷"), val: 0}, {label: qsTr("桶填充"), val: 1}, {label: qsTr("高度范围"), val: 4}, {label: qsTr("缝隙填充"), val: 3}]
                        delegate: CxButton {
                            required property var modelData
                            // 2026-12-19 UI review (P1): content-adaptive with
                            // the former width as the minimum (six languages).
                            width: Math.max(64, implicitWidth)
                            compact: true
                            cxStyle: CxButton.Style.Segment
                            selected: root.editorVm && root.editorVm.mmuPaintTool === modelData.val
                            text: modelData.label
                            onClicked: if (root.editorVm) root.editorVm.mmuPaintTool = modelData.val
                        }
                    }
                }

                // PAINT-MMU-TOOLS: cursor type selector for the brush tool
                // (对齐上游 Circle/Sphere/Triangle 三个刷子图标,
                // GLGizmoMmuSegmentation.cpp:504-509). 0=Circle 圆, 1=Sphere
                // 球, 2=Pointer 指针 (upstream Triangle button: a click hits
                // the single facet under the cursor, cpp:594-595). Shared
                // channel with the other paint gizmos (supportPaintCursorType).
                Row {
                    spacing: 4
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm && root.editorVm.mmuPaintTool === 0
                    Repeater {
                        model: [{label: qsTr("圆"), val: 0}, {label: qsTr("球"), val: 1}, {label: qsTr("指针"), val: 2}]
                        delegate: CxButton {
                            required property var modelData
                            width: Math.max(48, implicitWidth)
                            compact: true
                            cxStyle: CxButton.Style.Segment
                            selected: root.editorVm && root.editorVm.supportPaintCursorType === modelData.val
                            text: modelData.label
                            onClicked: if (root.editorVm) root.editorVm.supportPaintCursorType = modelData.val
                        }
                    }
                }

                // PAINT-MMU-TOOLS: height-range band span (对齐上游
                // m_cursor_height slider, GLGizmoMmuSegmentation.cpp:669-676;
                // CursorHeightMin=0.1/Max=8/Step=0.2,
                // GLGizmoPainterBase.hpp:242-245). Ctrl+wheel on the
                // height-range tool steps the same value.
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm && root.editorVm.mmuPaintTool === 4
                    Text { text: qsTr("高度范围:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSlider {
                        from: 0.1; to: 8; stepSize: 0.1
                        value: root.editorVm ? root.editorVm.paintHeightRange : 0.2
                        implicitWidth: 90
                        onMoved: if (root.editorVm) root.editorVm.paintHeightRange = value
                    }
                    Text {
                        text: (root.editorVm ? root.editorVm.paintHeightRange : 0.2).toFixed(1) + "mm"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 44
                    }
                }

                // PAINT-MMU-TOOLS: bucket-fill edge detection (对齐上游
                // m_detect_geometry_edge 复选框 + smart_fill_angle 滑条,
                // GLGizmoMmuSegmentation.cpp:623-636). Unchecked = no edge
                // detection (angle -1): the fill floods every same-state
                // neighbour.
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm && root.editorVm.mmuPaintTool === 1
                    CxCheckBox {
                        text: qsTr("边缘检测")
                        checked: root.editorVm ? root.editorVm.mmuBucketEdgeDetection : false
                        onToggled: if (root.editorVm) root.editorVm.mmuBucketEdgeDetection = checked
                    }
                    CxSlider {
                        visible: root.editorVm && root.editorVm.mmuBucketEdgeDetection
                        from: 1; to: 90; stepSize: 1
                        value: root.editorVm ? root.editorVm.supportPaintSmartFillAngle : 30
                        implicitWidth: 80
                        onMoved: if (root.editorVm) root.editorVm.supportPaintSmartFillAngle = value
                    }
                    Text {
                        visible: root.editorVm && root.editorVm.mmuBucketEdgeDetection
                        text: (root.editorVm ? root.editorVm.supportPaintSmartFillAngle : 30).toFixed(0) + "°"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 32
                    }
                }

                // PAINT-MMU-TOOLS: gap-fill area threshold (对齐上游 gap_area
                // 滑条, GLGizmoMmuSegmentation.cpp:705-713; GapAreaMin=0/
                // Max=5/Step=0.2). While the tool is active the -3 amber
                // fragment preview follows this threshold (preview only -- the
                // upstream Perform merge stays a follow-up).
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm && root.editorVm.mmuPaintTool === 3
                    Text { text: qsTr("缝隙面积:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSlider {
                        from: 0; to: 5; stepSize: 0.2
                        value: root.editorVm ? root.editorVm.supportPaintGapArea : 1
                        implicitWidth: 90
                        onMoved: if (root.editorVm) root.editorVm.supportPaintGapArea = value
                    }
                    Text {
                        text: (root.editorVm ? root.editorVm.supportPaintGapArea : 1).toFixed(2) + "mm²"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 52
                    }
                }

                // P11.B2.3（对齐上游 GLGizmoMmuSegmentation.cpp:717-724）：
                // MMU 面板提供 Vertical/Horizontal 两个互斥轴锁复选框。
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter
                    spacing: 12
                    CxCheckBox {
                        text: qsTr("垂直")
                        checked: root.editorVm ? root.editorVm.paintLockAxis === 1 : false
                        onToggled: if (root.editorVm) root.editorVm.paintLockAxis = checked ? 1 : 0
                    }
                    CxCheckBox {
                        text: qsTr("水平")
                        checked: root.editorVm ? root.editorVm.paintLockAxis === 2 : false
                        onToggled: if (root.editorVm) root.editorVm.paintLockAxis = checked ? 2 : 0
                    }
                }

                SectionControls {}

                // 清除分段按钮（对齐上游 reset triangle painting）
                // X2: hand-drawn → CxButton.
                // 2026-12-19 UI review (P1): confirm before wiping all
                // segmentation, matching the support/seam clear contract
                // (undoable via Ctrl+Z).
                CxButton {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("清除分段")
                    compact: true
                    cxStyle: CxButton.Style.Secondary
                    onClicked: {
                        paintClearConfirm.dialogTitle = qsTr("清除全部分段")
                        paintClearConfirm.message = qsTr("确定要清除当前对象的全部多色分段数据吗？可通过撤销（Ctrl+Z）恢复。")
                        paintClearConfirm.confirmText = qsTr("清除")
                        paintClearConfirm.openWithAction(function() {
                            if (root.editorVm) root.editorVm.clearMmuSegmentation()
                        })
                    }
                }
            }
        }

        PrepareFuzzySkinPanel {
            anchors.fill: parent
            editorVm: root.editorVm
            viewport3d: root.viewport3d
            gizmoPanelTopOffset: root.gizmoPanelTopOffset
            sectionControls: Component { SectionControls {} }
        }
}
