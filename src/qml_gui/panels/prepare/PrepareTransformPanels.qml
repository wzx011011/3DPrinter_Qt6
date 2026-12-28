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

        Rectangle {
            id: transformMiniPanel
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: transformMiniStack.implicitWidth + 24
            height: transformMiniStack.implicitHeight + 14
            radius: Theme.radiusMD
            // 2026-12-19 W8 capture review (P1): this HUD pinned the
            // theme-independent dark-glass tokens (tipGlassBg/Text), so light
            // mode floated a charcoal card over the light viewport and the
            // deep-blue Z accents sank into it. Every sibling gizmo panel
            // rides the theme-following floating surface, and the axis
            // accents (X statusError / Y accentLight / Z statusInfo) resolve
            // per-theme on it, so the HUD joined them.
            color: Theme.bgFloating
            border.width: 1
            border.color: Theme.borderSubtle
            // Only show the numeric transform HUD when an object is selected
            // (matches upstream GizmoObjectManipulation & shotScreen/准备页.png:
            // an empty bed never floats a dangling Move X/Y/Z bar).
            visible: !!root.editorVm
                     && root.editorVm.hasSelection
                     && (root.viewport3d.gizmoMode === GLViewport.GizmoMove
                         || root.viewport3d.gizmoMode === GLViewport.GizmoRotate
                         || root.viewport3d.gizmoMode === GLViewport.GizmoScale)

            readonly property bool isMoveMode: !!root.viewport3d && root.viewport3d.gizmoMode === GLViewport.GizmoMove
            readonly property bool isRotateMode: !!root.viewport3d && root.viewport3d.gizmoMode === GLViewport.GizmoRotate
            readonly property bool isScaleMode: !!root.viewport3d && root.viewport3d.gizmoMode === GLViewport.GizmoScale
            readonly property string lengthUnit: root.settingsVm ? root.settingsVm.lengthUnitLabel() : "mm"
            // 2026-12-19 UI review: the fallback used to read
            // GLViewport.GizmoNone, which no RhiViewport enum member defines
            // (undefined lookup). The renderer's resting mode is Move
            // (RhiViewport.h m_gizmoMode = GizmoMove), so fall back to that.
            readonly property int activeGizmoMode: root.viewport3d ? root.viewport3d.gizmoMode : GLViewport.GizmoMove
            onActiveGizmoModeChanged: {
                if (root.editorVm && (activeGizmoMode === GLViewport.GizmoMove
                                      || activeGizmoMode === GLViewport.GizmoRotate
                                      || activeGizmoMode === GLViewport.GizmoScale)) {
                    root.editorVm.syncCoordinatesTypeForTool(activeGizmoMode)
                }
            }

            function commitTargetSize(axis, displaySizeVal) {
                if (!root.editorVm)
                    return
                const targetMm = root.settingsVm ? root.settingsVm.storageLength(displaySizeVal) : displaySizeVal
                if (!(targetMm > 0.01))
                    return
                root.editorVm.setTargetSize(axis, targetMm)
            }

            ColumnLayout {
                id: transformMiniStack
                anchors.centerIn: parent
                spacing: 6

                RowLayout {
                    id: coordinatesTypeRow
                    spacing: 6
                    visible: !!root.editorVm && (root.editorVm.availableCoordinatesTypes || []).length > 1

                    Text {
                        text: qsTr("坐标系")
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.bold: true
                    }

                    CxButton {
                        objectName: "coordSystemWorldButton"
                        text: qsTr("世界")
                        compact: true
                        cxStyle: root.editorVm && root.editorVm.coordinatesType === 0
                                 ? CxButton.Style.Primary : CxButton.Style.Secondary
                        onClicked: if (root.editorVm) root.editorVm.coordinatesType = 0
                    }

                    CxButton {
                        objectName: "coordSystemObjectButton"
                        visible: !!root.editorVm && (root.editorVm.availableCoordinatesTypes || []).indexOf(1) >= 0
                        text: qsTr("对象")
                        compact: true
                        cxStyle: root.editorVm && root.editorVm.coordinatesType === 1
                                 ? CxButton.Style.Primary : CxButton.Style.Secondary
                        onClicked: if (root.editorVm) root.editorVm.coordinatesType = 1
                    }

                    CxButton {
                        objectName: "coordSystemPartButton"
                        visible: !!root.editorVm && (root.editorVm.availableCoordinatesTypes || []).indexOf(2) >= 0
                        text: qsTr("部件")
                        compact: true
                        cxStyle: root.editorVm && root.editorVm.coordinatesType === 2
                                 ? CxButton.Style.Primary : CxButton.Style.Secondary
                        onClicked: if (root.editorVm) root.editorVm.coordinatesType = 2
                    }
                }

                RowLayout {
                    id: transformMiniContent
                    spacing: Theme.insetMD

                    Text {
                        text: transformMiniPanel.isMoveMode
                              ? qsTr("位置")
                              : transformMiniPanel.isRotateMode
                                ? qsTr("相对")
                                : qsTr("缩放")
                        // R1B-19: pinned-light text on the pinned-dark glass.
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeSM
                        font.bold: true
                    }

                    TransformMetricField {
                        axisName: "X"
                        sidebarField: transformMiniPanel.isMoveMode ? "position_x" : transformMiniPanel.isRotateMode ? "rotation_x" : "scale_x"
                        accentColor: Theme.statusError
                        decimals: transformMiniPanel.isScaleMode ? 1 : 1
                        value: {
                            if (transformMiniPanel.isMoveMode)
                                return root.settingsVm ? root.settingsVm.displayLength(root.editorVm.objectPosX)
                                                       : root.editorVm.objectPosX
                            return transformMiniPanel.isRotateMode
                                       ? 0.0
                                       : root.editorVm.objectScalePercentX
                        }
                        onCommitValue: function(v) {
                            if (!root.editorVm)
                                return
                            if (transformMiniPanel.isMoveMode)
                                root.editorVm.objectPosX = root.settingsVm ? root.settingsVm.storageLength(v) : v
                            else if (transformMiniPanel.isRotateMode)
                                root.editorVm.applyRelativeRotation(0, v)
                            else
                                root.editorVm.objectScalePercentX = v
                        }
                    }
                    TransformMetricField {
                        axisName: "Y"
                        sidebarField: transformMiniPanel.isMoveMode ? "position_y" : transformMiniPanel.isRotateMode ? "rotation_y" : "scale_y"
                        accentColor: Theme.accentLight
                        decimals: transformMiniPanel.isScaleMode ? 1 : 1
                        value: {
                            if (transformMiniPanel.isMoveMode)
                                return root.settingsVm ? root.settingsVm.displayLength(root.editorVm.objectPosY)
                                                       : root.editorVm.objectPosY
                            return transformMiniPanel.isRotateMode
                                       ? 0.0
                                       : root.editorVm.objectScalePercentY
                        }
                        onCommitValue: function(v) {
                            if (!root.editorVm)
                                return
                            if (transformMiniPanel.isMoveMode)
                                root.editorVm.objectPosY = root.settingsVm ? root.settingsVm.storageLength(v) : v
                            else if (transformMiniPanel.isRotateMode)
                                root.editorVm.applyRelativeRotation(1, v)
                            else
                                root.editorVm.objectScalePercentY = v
                        }
                    }
                    TransformMetricField {
                        axisName: "Z"
                        sidebarField: transformMiniPanel.isMoveMode ? "position_z" : transformMiniPanel.isRotateMode ? "rotation_z" : "scale_z"
                        accentColor: Theme.statusInfo
                        decimals: transformMiniPanel.isScaleMode ? 1 : 1
                        value: {
                            if (transformMiniPanel.isMoveMode)
                                return root.settingsVm ? root.settingsVm.displayLength(root.editorVm.objectPosZ)
                                                       : root.editorVm.objectPosZ
                            return transformMiniPanel.isRotateMode
                                       ? 0.0
                                       : root.editorVm.objectScalePercentZ
                        }
                        onCommitValue: function(v) {
                            if (!root.editorVm)
                                return
                            if (transformMiniPanel.isMoveMode)
                                root.editorVm.objectPosZ = root.settingsVm ? root.settingsVm.storageLength(v) : v
                            else if (transformMiniPanel.isRotateMode)
                                root.editorVm.applyRelativeRotation(2, v)
                            else
                                root.editorVm.objectScalePercentZ = v
                        }
                    }

                    Text {
                        text: transformMiniPanel.isMoveMode
                              ? transformMiniPanel.lengthUnit
                              : (transformMiniPanel.isRotateMode ? "°" : "%")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontSizeXS
                    }

                    // Upstream GizmoObjectManipulation Move quick actions: Drop to bed & Center.
                    CxButton {
                        objectName: "moveDropToBedButton"
                        visible: transformMiniPanel.isMoveMode
                        text: qsTr("贴底")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        onClicked: if (root.editorVm) root.editorVm.dropSelectedObjectsToBed()
                    }
                    CxButton {
                        objectName: "moveCenterButton"
                        visible: transformMiniPanel.isMoveMode
                        text: qsTr("居中")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        onClicked: if (root.editorVm) root.editorVm.centerSelectedObjects()
                    }

                    // Upstream GizmoObjectManipulation Scale uniform-lock toggle.
                    CxButton {
                        objectName: "scaleUniformLockButton"
                        visible: transformMiniPanel.isScaleMode
                        text: root.editorVm && root.editorVm.uniformScale ? qsTr("等比:开") : qsTr("等比:关")
                        compact: true
                        cxStyle: root.editorVm && root.editorVm.uniformScale
                                 ? CxButton.Style.Primary : CxButton.Style.Secondary
                        onClicked: if (root.editorVm) root.editorVm.uniformScale = !root.editorVm.uniformScale
                    }

                    // Upstream GizmoObjectManipulation reset buttons: the icon
                    // slot is always reserved and only drawn when the reset
                    // applies (reset_button(..., m_show_clear_*) renders it
                    // transparent otherwise).
                    CxIconButton {
                        objectName: "rotateResetInitialButton"
                        visible: transformMiniPanel.isRotateMode
                        opacity: enabled ? 1 : 0
                        enabled: !!root.editorVm && root.editorVm.canResetRotationToInitial
                        iconSource: "qrc:/qml/assets/icons/toolbar_reset.svg"
                        toolTipText: qsTr("重置为打开旋转工具时的角度")
                        onClicked: root.editorVm.resetObjectRotation(true)
                    }
                    CxIconButton {
                        objectName: "rotateResetZeroButton"
                        visible: transformMiniPanel.isRotateMode
                        opacity: enabled ? 1 : 0
                        enabled: !!root.editorVm && root.editorVm.canResetRotationToZero
                        iconSource: "qrc:/qml/assets/icons/toolbar_reset_zero.svg"
                        toolTipText: qsTr("旋转角度归零")
                        onClicked: root.editorVm.resetObjectRotation(false)
                    }
                    CxIconButton {
                        objectName: "scaleResetButton"
                        visible: transformMiniPanel.isScaleMode
                        opacity: enabled ? 1 : 0
                        enabled: !!root.editorVm && root.editorVm.canResetScale
                        iconSource: "qrc:/qml/assets/icons/toolbar_reset.svg"
                        toolTipText: qsTr("重置缩放")
                        onClicked: root.editorVm.resetObjectScale()
                    }
                }

                // Upstream GizmoObjectManipulation Move relative-delta row (CS-aware).
                RowLayout {
                    id: moveRelativeRow
                    visible: transformMiniPanel.isMoveMode
                    spacing: Theme.insetMD

                    Text {
                        text: qsTr("相对")
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeSM
                        font.bold: true
                    }

                    TransformMetricField {
                        axisName: "X"
                        sidebarField: "rel_position_x"
                        accentColor: Theme.statusError
                        decimals: 1
                        value: 0.0
                        onCommitValue: function(v) {
                            if (!root.editorVm) return
                            const mm = root.settingsVm ? root.settingsVm.storageLength(v) : v
                            root.editorVm.applyRelativeMove(mm, 0, 0)
                        }
                    }
                    TransformMetricField {
                        axisName: "Y"
                        sidebarField: "rel_position_y"
                        accentColor: Theme.accentLight
                        decimals: 1
                        value: 0.0
                        onCommitValue: function(v) {
                            if (!root.editorVm) return
                            const mm = root.settingsVm ? root.settingsVm.storageLength(v) : v
                            root.editorVm.applyRelativeMove(0, mm, 0)
                        }
                    }
                    TransformMetricField {
                        axisName: "Z"
                        sidebarField: "rel_position_z"
                        accentColor: Theme.statusInfo
                        decimals: 1
                        value: 0.0
                        onCommitValue: function(v) {
                            if (!root.editorVm) return
                            const mm = root.settingsVm ? root.settingsVm.storageLength(v) : v
                            root.editorVm.applyRelativeMove(0, 0, mm)
                        }
                    }

                    Text {
                        text: transformMiniPanel.lengthUnit
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontSizeXS
                    }
                }

                // Upstream GizmoObjectManipulation Rotate Absolute row (quaternion Euler).
                RowLayout {
                    id: rotateAbsoluteRow
                    visible: transformMiniPanel.isRotateMode
                    spacing: Theme.insetMD

                    Text {
                        text: qsTr("绝对")
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeSM
                        font.bold: true
                    }

                    TransformMetricField {
                        axisName: "X"
                        sidebarField: "abs_rotation_x"
                        accentColor: Theme.statusError
                        decimals: 1
                        value: root.editorVm ? root.editorVm.absoluteRotX : 0
                        onCommitValue: function(v) { if (root.editorVm) root.editorVm.setAbsoluteRotation(0, v) }
                    }
                    TransformMetricField {
                        axisName: "Y"
                        sidebarField: "abs_rotation_y"
                        accentColor: Theme.accentLight
                        decimals: 1
                        value: root.editorVm ? root.editorVm.absoluteRotY : 0
                        onCommitValue: function(v) { if (root.editorVm) root.editorVm.setAbsoluteRotation(1, v) }
                    }
                    TransformMetricField {
                        axisName: "Z"
                        sidebarField: "abs_rotation_z"
                        accentColor: Theme.statusInfo
                        decimals: 1
                        value: root.editorVm ? root.editorVm.absoluteRotZ : 0
                        onCommitValue: function(v) { if (root.editorVm) root.editorVm.setAbsoluteRotation(2, v) }
                    }

                    Text {
                        text: "°"
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontSizeXS
                    }
                }

                // Upstream GizmoObjectManipulation Move align quick actions.
                // 2026-12-19 UI review (P2): the row used to render in every
                // mode and only carried X — aligning positions is a Move-mode
                // affordance, so it is Move-only now, and Y/Z match the
                // object context menu's full align/distribute set
                // (alignSelected(axis, mode, toParent), axis 0/1/2). The
                // chip components live at document root (inline components
                // cannot nest inside non-root objects).
                RowLayout {
                    spacing: 6
                    visible: transformMiniPanel.isMoveMode
                             && !!root.editorVm && root.editorVm.hasSelection

                    Text {
                        text: qsTr("对齐")
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.bold: true
                    }
                    AlignChip {
                        objectName: "alignXMinButton"
                        text: qsTr("X左")
                    }
                    AlignChip {
                        objectName: "alignXCenterButton"
                        text: qsTr("X中")
                        mode: 1
                    }
                    AlignChip {
                        objectName: "alignXMaxButton"
                        text: qsTr("X右")
                        mode: 2
                    }
                    DistributeChip {
                        objectName: "distributeXButton"
                        text: qsTr("X分布")
                    }
                    AlignChip {
                        objectName: "alignYMinButton"
                        text: qsTr("Y前")
                    }
                    AlignChip {
                        objectName: "alignYCenterButton"
                        text: qsTr("Y中")
                        mode: 1
                    }
                    AlignChip {
                        objectName: "alignYMaxButton"
                        text: qsTr("Y后")
                        mode: 2
                    }
                    DistributeChip {
                        objectName: "distributeYButton"
                        text: qsTr("Y分布")
                        axis: 1
                    }
                    AlignChip {
                        objectName: "alignZMinButton"
                        text: qsTr("Z底")
                    }
                    AlignChip {
                        objectName: "alignZCenterButton"
                        text: qsTr("Z中")
                        mode: 1
                    }
                    AlignChip {
                        objectName: "alignZMaxButton"
                        text: qsTr("Z顶")
                        mode: 2
                    }
                    DistributeChip {
                        objectName: "distributeZButton"
                        text: qsTr("Z分布")
                        axis: 2
                    }
                }

                // Upstream GizmoObjectManipulation Scale Size (mm/in) row:
                // direct dimensional input backed by activeTransformDimensions -> setTargetSize.
                RowLayout {
                    id: scaleSizeRow
                    visible: transformMiniPanel.isScaleMode
                    spacing: Theme.insetMD

                    Text {
                        text: qsTr("尺寸")
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeSM
                        font.bold: true
                    }

                    TransformMetricField {
                        axisName: "X"
                        sidebarField: "size_x"
                        accentColor: Theme.statusError
                        decimals: 2
                        value: {
                            if (!root.editorVm) return 0
                            const mm = root.editorVm.activeTransformDimensions.x
                            return root.settingsVm ? root.settingsVm.displayLength(mm) : mm
                        }
                        onCommitValue: function(v) { transformMiniPanel.commitTargetSize(0, v) }
                    }
                    TransformMetricField {
                        axisName: "Y"
                        sidebarField: "size_y"
                        accentColor: Theme.accentLight
                        decimals: 2
                        value: {
                            if (!root.editorVm) return 0
                            const mm = root.editorVm.activeTransformDimensions.y
                            return root.settingsVm ? root.settingsVm.displayLength(mm) : mm
                        }
                        onCommitValue: function(v) { transformMiniPanel.commitTargetSize(1, v) }
                    }
                    TransformMetricField {
                        axisName: "Z"
                        sidebarField: "size_z"
                        accentColor: Theme.statusInfo
                        decimals: 2
                        value: {
                            if (!root.editorVm) return 0
                            const mm = root.editorVm.activeTransformDimensions.z
                            return root.settingsVm ? root.settingsVm.displayLength(mm) : mm
                        }
                        onCommitValue: function(v) { transformMiniPanel.commitTargetSize(2, v) }
                    }

                    Text {
                        text: transformMiniPanel.lengthUnit
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontSizeXS
                    }
                }
            }

            // GLGizmoRotate::set_init_rotation: record the selection's
            // transform when the rotation tool opens or the selection changes
            // while it is open.
            readonly property bool rotateToolOpen: root.viewport3d.gizmoMode === GLViewport.GizmoRotate
            onRotateToolOpenChanged: if (rotateToolOpen && root.editorVm) root.editorVm.captureRotateToolInitial()
            Connections {
                target: root.editorVm
                function onSelectionChanged() {
                    if (transformMiniPanel.rotateToolOpen)
                        root.editorVm.captureRotateToolInitial()
                }
            }
        }

        // Phase 121 (PAINT-03/OV-07): Support paint panel with brush controls.
        // Modeled on the seam panel below: tool selector (Enforcer/Blocker),
        // radius CxSlider, cursor-type combo, plus the count readouts + clear
        // button. Visible only on GizmoSupportPaint (seam has its own panel).

        Rectangle {
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: flattenContent.implicitWidth + 32
            height: flattenContent.implicitHeight + 20
            radius: Theme.radiusMD
            color: Theme.bgFloating
            border.color: Theme.borderSubtle
            visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoFlatten && root.editorVm

            ColumnLayout {
                id: flattenContent
                anchors.centerIn: parent
                spacing: 8

                Text {
                    text: qsTr("平放至面")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeMD
                    font.bold: true
                    Layout.alignment: Qt.AlignHCenter
                }
                Text {
                    text: root.editorVm ? (qsTr("候选面: ") + root.editorVm.flattenFaceCount) : ""
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSizeSM
                    Layout.alignment: Qt.AlignHCenter
                }
                Row {
                    spacing: 8
                    Layout.alignment: Qt.AlignHCenter
                    // X2: hand-drawn → CxButton.
                    CxButton {
                        text: qsTr("平放")
                        compact: true
                        cxStyle: CxButton.Style.Primary
                        // 2026-12-19 UI review (P1): the action needs the
                        // selection (flattenSelected targets it), so the
                        // button states that gate instead of no-oping.
                        enabled: !!root.editorVm && root.editorVm.hasSelection
                        onClicked: root.editorVm.flattenSelected()
                    }
                    // 2026-12-19 UI review (P1): the hint said (G) but the
                    // real binding is F (PrepareKeyboardHandler Key_F ->
                    // GizmoFlatten, upstream Shortcuts.cpp PlaceFaceOnBed).
                    Text {
                        text: qsTr("(F)")
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSizeXS
                        anchors.verticalCenter: parent.verticalCenter
                    }
                }
                Text {
                    text: qsTr("将选中对象最大面朝下平放")
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeXS
                    Layout.alignment: Qt.AlignHCenter
                }
            }
        }

        // Cut 切割控制面板（对齐上游 GLGizmoCut::on_render_input_window）

        Rectangle {
            id: objectInfoBar
            visible: root.editorVm && root.editorVm.selectedObjectCount === 1
                     && root.editorVm.selectedObjectInfoText !== ""
            anchors.bottom: parent.bottom
            // 2026-12-19 UI review (P0): the bottom-left corner belongs to
            // the 3D navigator stack (NavigatorCube 128x128 at bottom
            // offset 50, x 0..128, plus the NavigatorLabels quick-button
            // capsule at x 126..156, y 20..81). At leftMargin 12 the info
            // bar ran under both — paint-initial.png shows the capsule
            // covering the Y dimension readout. The bar now starts right of
            // the whole stack (x >= 168) and rides the same bottom row.
            anchors.bottomMargin: 58
            anchors.left: parent.left
            anchors.leftMargin: 168
            height: infoRow.implicitHeight + 10
            width: infoRow.implicitWidth + 16
            radius: Theme.radiusSM
            color: Theme.bgInset

            property bool hasErrors: root.editorVm
                && (root.editorVm.selectedObjectOpenEdges > 0
                    || root.editorVm.selectedObjectRepairedErrors > 0)

            Row {
                id: infoRow
                anchors.centerIn: parent
                spacing: 6

                // 流形状态图标
                Rectangle {
                    anchors.verticalCenter: parent.verticalCenter
                    width: 14
                    height: 14
                    radius: Theme.radiusLG
                    color: objectInfoBar.hasErrors
                           ? (root.editorVm.selectedObjectOpenEdges > 0 ? Theme.statusErrorDark : Theme.statusWarning)
                           : Theme.accentDark

                    Label {
                        anchors.centerIn: parent
                        text: objectInfoBar.hasErrors
                              ? (root.editorVm.selectedObjectOpenEdges > 0 ? "!" : "~")
                              : "✓"
                        color: Theme.textOnAccent
                        font.pixelSize: Theme.fontSizeXS
                        font.bold: true
                    }
                }

                Label {
                    anchors.verticalCenter: parent.verticalCenter
                    objectName: "selectedObjectInfoLabel"
                    text: root.editorVm ? root.editorVm.selectedObjectInfoText : ""
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                }

                // 非流形边警告（对齐上游 get_mesh_errors_info remaining errors）
                // 2026-12-19 UI review (P0): the source strings were English
                // ("non-manifold edges") in a zh identity-fill catalog — the
                // bar leaked English into the zh UI. Sources are the zh
                // display text now (catalog resync is owned elsewhere).
                Label {
                    visible: root.editorVm && root.editorVm.selectedObjectOpenEdges > 0
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr(" | %1 条非流形边").arg(root.editorVm.selectedObjectOpenEdges)
                    color: Theme.statusErrorDark
                    font.pixelSize: Theme.fontSizeSM
                }

                // 已修复错误计数（对齐 upstream auto-repaired info）
                Label {
                    visible: root.editorVm && root.editorVm.selectedObjectRepairedErrors > 0
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr(" | %1 处已自动修复").arg(root.editorVm.selectedObjectRepairedErrors)
                    color: Theme.statusWarning
                    font.pixelSize: Theme.fontSizeSM
                }
            }
        }

    // 2026-12-19 UI review (P2): Move-mode align/distribute chips matching
    // the object context menu's full axis set. Content-sized with a small
    // floor so six-language labels never clip. W8 capture review (P1): the
    // disabled capsules kept the full Secondary fill (bright card white),
    // which read louder than the enabled actions on the HUD — a disabled
    // chip fades to half opacity so the row's actionable chips lead.
    component AlignChip: CxButton {
        property int axis: 0
        property int mode: 0
        implicitWidth: Math.max(36, contentItem.implicitWidth + leftPadding + rightPadding)
        compact: true
        opacity: enabled ? 1.0 : 0.55
        enabled: !!root.editorVm && root.editorVm.canAlignSelection
        toolTipText: enabled ? text : qsTr("选中 2 个以上对象或部件后可对齐")
        onClicked: if (root.editorVm) root.editorVm.alignSelected(axis, mode, false)
    }
    component DistributeChip: CxButton {
        property int axis: 0
        implicitWidth: Math.max(36, contentItem.implicitWidth + leftPadding + rightPadding)
        compact: true
        opacity: enabled ? 1.0 : 0.55
        enabled: !!root.editorVm && root.editorVm.canDistributeSelection
        toolTipText: enabled ? text : qsTr("选中 3 个以上对象或部件后可均匀分布")
        onClicked: if (root.editorVm) root.editorVm.distributeSelected(axis)
    }

    // one TransformCommand per character.
    component TransformMetricField: Row {
        id: field
        property string axisName: ""
        property real value: 0
        property int decimals: 1
        property color accentColor: Theme.textSecondary
        property string sidebarField: ""
        signal commitValue(real v)

        spacing: 4

        Text {
            text: field.axisName
            color: field.accentColor
            font.pixelSize: Theme.fontSizeXS
            font.bold: true
            anchors.verticalCenter: parent.verticalCenter
        }

        CxTextField {
            id: valueInput
            // 2026-12-19 UI review (P1): 52px clipped large/negative values
            // ("1024.00", "-170.0"); 68px fits the mono-font extremes while
            // keeping the HUD compact.
            width: 68
            implicitHeight: 22
            font.pixelSize: Theme.fontSizeXS
            font.family: Theme.fontMono
            horizontalAlignment: TextInput.AlignHCenter
            padding: Theme.spacingXXS
            leftPadding: Theme.spacingXXS
            rightPadding: Theme.spacingXXS
            // Display text follows the viewmodel value while NOT editing;
            // while editing the typed text wins (upstream ObjectManipulation
            // FieldsOnEnterMA behavior).
            text: activeFocus ? internal.editText
                 : field.value.toFixed(field.decimals)
            selectByMouse: true
            validator: DoubleValidator {
                locale: "C"
                decimals: 2
                notation: DoubleValidator.StandardNotation
            }

            // Editing scratch buffer: keeps the typed text stable across
            // viewmodel refreshes while the field holds focus.
            QtObject {
                id: internal
                property string editText: ""
            }

            onActiveFocusChanged: {
                if (!root.editorVm || !field.sidebarField)
                    return
                if (activeFocus)
                    root.viewport3d.sidebarField = field.sidebarField
                else if (root.viewport3d.sidebarField === field.sidebarField)
                    root.viewport3d.sidebarField = ""
            }

            onTextEdited: internal.editText = text

            onEditingFinished: {
                const parsed = parseFloat(text)
                if (!isNaN(parsed) && parsed !== field.value)
                    field.commitValue(parsed)
                internal.editText = ""
            }
        }
    }

}
