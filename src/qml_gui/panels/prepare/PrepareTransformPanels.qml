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
            width: transformMiniContent.implicitWidth + 24
            height: transformMiniContent.implicitHeight + 14
            radius: Theme.radiusMD
            color: Theme.tipGlassBg
            border.width: 1
            border.color: Theme.tipGlassBorder
            visible: root.editorVm
                     && (root.viewport3d.gizmoMode === GLViewport.GizmoMove
                         || root.viewport3d.gizmoMode === GLViewport.GizmoRotate
                         || root.viewport3d.gizmoMode === GLViewport.GizmoScale)

            RowLayout {
                id: transformMiniContent
                anchors.centerIn: parent
                spacing: 12

                // Phase 240 (GIZ-01): editable numeric transform input
                // (upstream GizmoObjectManipulation on_change -> change_*
                // _value, GizmoObjectManipulation.cpp:380-394). Commit fires
                // on editing finished only (upstream FieldsOnEnterMA commits
                // on focus loss / Enter -- NOT per keystroke). Each commit
                // routes through editorVm.setObjectPos/Rot/ScaleX..Z which
                // push a TransformCommand (undoable, mirrors upstream
                // m_glcanvas.do_move/do_rotate/do_scale snapshots).
                //
                // Upstream delta (documented, not faked): upstream exposes a
                // World/Local coordinate selector (GizmoObjectManipulation
                // ECoordinatesType, GizmoObjectManipulation.hpp:114). The Qt6
                // transform API (ProjectService::setObjectPosition/
                // Rotation/Scale) stores a single instance-space transform,
                // so the world/local distinction is not representable here
                // and the panel intentionally stays single-space.
                Text {
                    text: root.viewport3d.gizmoMode === GLViewport.GizmoMove
                          ? qsTr("Move")
                          : root.viewport3d.gizmoMode === GLViewport.GizmoRotate
                            ? qsTr("Rotate")
                            : qsTr("Scale")
                    // R1B-19: pinned-light text on the pinned-dark glass.
                    color: Theme.tipGlassText
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                }

                TransformMetricField {
                    axisName: "X"
                    sidebarField: root.viewport3d.gizmoMode === GLViewport.GizmoMove ? "position_x" : root.viewport3d.gizmoMode === GLViewport.GizmoRotate ? "rotation_x" : "scale_x"
                    accentColor: Theme.extruderPalette[1]
                    decimals: root.viewport3d.gizmoMode === GLViewport.GizmoScale ? 2 : 1
                    // Phase 241 (PAGE-04): Move positions display in the
                    // preferred unit (mm or inch, upstream use_inches);
                    // committed values convert back to mm storage.
                    value: {
                        if (root.viewport3d.gizmoMode === GLViewport.GizmoMove)
                            return root.settingsVm ? root.settingsVm.displayLength(root.editorVm.objectPosX)
                                                   : root.editorVm.objectPosX
                        return root.viewport3d.gizmoMode === GLViewport.GizmoRotate
                                   ? root.editorVm.objectRotX
                                   : root.editorVm.objectScaleX
                    }
                    onCommitValue: function(v) {
                        if (!root.editorVm)
                            return
                        if (root.viewport3d.gizmoMode === GLViewport.GizmoMove)
                            root.editorVm.objectPosX = root.settingsVm ? root.settingsVm.storageLength(v) : v
                        else if (root.viewport3d.gizmoMode === GLViewport.GizmoRotate)
                            root.editorVm.objectRotX = v
                        else
                            root.editorVm.objectScaleX = v
                    }
                }
                TransformMetricField {
                    axisName: "Y"
                    sidebarField: root.viewport3d.gizmoMode === GLViewport.GizmoMove ? "position_y" : root.viewport3d.gizmoMode === GLViewport.GizmoRotate ? "rotation_y" : "scale_y"
                    // R1B-19: the Y axis label sits on the pinned-dark glass —
                    // use the pinned-light dim ink (theme-flipping textTertiary
                    // went near-black on it in light mode).
                    accentColor: Theme.tipGlassTextDim
                    decimals: root.viewport3d.gizmoMode === GLViewport.GizmoScale ? 2 : 1
                    value: {
                        if (root.viewport3d.gizmoMode === GLViewport.GizmoMove)
                            return root.settingsVm ? root.settingsVm.displayLength(root.editorVm.objectPosY)
                                                   : root.editorVm.objectPosY
                        return root.viewport3d.gizmoMode === GLViewport.GizmoRotate
                                   ? root.editorVm.objectRotY
                                   : root.editorVm.objectScaleY
                    }
                    onCommitValue: function(v) {
                        if (!root.editorVm)
                            return
                        if (root.viewport3d.gizmoMode === GLViewport.GizmoMove)
                            root.editorVm.objectPosY = root.settingsVm ? root.settingsVm.storageLength(v) : v
                        else if (root.viewport3d.gizmoMode === GLViewport.GizmoRotate)
                            root.editorVm.objectRotY = v
                        else
                            root.editorVm.objectScaleY = v
                    }
                }
                TransformMetricField {
                    axisName: "Z"
                    sidebarField: root.viewport3d.gizmoMode === GLViewport.GizmoMove ? "position_z" : root.viewport3d.gizmoMode === GLViewport.GizmoRotate ? "rotation_z" : "scale_z"
                    accentColor: Theme.statusInfo
                    decimals: root.viewport3d.gizmoMode === GLViewport.GizmoScale ? 2 : 1
                    value: {
                        if (root.viewport3d.gizmoMode === GLViewport.GizmoMove)
                            return root.settingsVm ? root.settingsVm.displayLength(root.editorVm.objectPosZ)
                                                   : root.editorVm.objectPosZ
                        return root.viewport3d.gizmoMode === GLViewport.GizmoRotate
                                   ? root.editorVm.objectRotZ
                                   : root.editorVm.objectScaleZ
                    }
                    onCommitValue: function(v) {
                        if (!root.editorVm)
                            return
                        if (root.viewport3d.gizmoMode === GLViewport.GizmoMove)
                            root.editorVm.objectPosZ = root.settingsVm ? root.settingsVm.storageLength(v) : v
                        else if (root.viewport3d.gizmoMode === GLViewport.GizmoRotate)
                            root.editorVm.objectRotZ = v
                        else
                            root.editorVm.objectScaleZ = v
                    }
                }

                // Phase 241 (PAGE-04): unit suffix for Move positions.
                Text {
                    visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoMove
                    text: root.settingsVm ? root.settingsVm.lengthUnitLabel() : "mm"
                    // R1B-19: pinned-light dim text on the pinned-dark glass.
                    color: Theme.tipGlassTextDim
                    font.pixelSize: Theme.fontSizeXS
                }

                // Upstream GizmoObjectManipulation reset buttons: the icon
                // slot is always reserved and only drawn when the reset
                // applies (reset_button(..., m_show_clear_*) renders it
                // transparent otherwise).
                CxIconButton {
                    objectName: "rotateResetInitialButton"
                    visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoRotate
                    opacity: enabled ? 1 : 0
                    enabled: !!root.editorVm && root.editorVm.canResetRotationToInitial
                    iconSource: "qrc:/qml/assets/icons/toolbar_reset.svg"
                    toolTipText: qsTr("Reset current rotation to the value when open the rotation tool.")
                    onClicked: root.editorVm.resetObjectRotation(true)
                }
                CxIconButton {
                    objectName: "rotateResetZeroButton"
                    visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoRotate
                    opacity: enabled ? 1 : 0
                    enabled: !!root.editorVm && root.editorVm.canResetRotationToZero
                    iconSource: "qrc:/qml/assets/icons/toolbar_reset_zero.svg"
                    toolTipText: qsTr("Reset current rotation to real zeros.")
                    onClicked: root.editorVm.resetObjectRotation(false)
                }
                CxIconButton {
                    objectName: "scaleResetButton"
                    visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoScale
                    opacity: enabled ? 1 : 0
                    enabled: !!root.editorVm && root.editorVm.canResetScale
                    iconSource: "qrc:/qml/assets/icons/toolbar_reset.svg"
                    toolTipText: qsTr("Reset scale")
                    onClicked: root.editorVm.resetObjectScale()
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
                        onClicked: root.editorVm.flattenSelected()
                    }
                    Text {
                        text: qsTr("(G)")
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
            anchors.bottomMargin: 52
            anchors.left: parent.left
            anchors.leftMargin: 12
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
                    text: root.editorVm ? root.editorVm.selectedObjectInfoText : ""
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                }

                // 非流形边警告（对齐上游 get_mesh_errors_info remaining errors）
                Label {
                    visible: root.editorVm && root.editorVm.selectedObjectOpenEdges > 0
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr(" | %1 non-manifold edges").arg(root.editorVm.selectedObjectOpenEdges)
                    color: Theme.statusErrorDark
                    font.pixelSize: Theme.fontSizeSM
                }

                // 已修复错误计数（对齐 upstream auto-repaired info）
                Label {
                    visible: root.editorVm && root.editorVm.selectedObjectRepairedErrors > 0
                    anchors.verticalCenter: parent.verticalCenter
                    text: qsTr(" | %1 errors repaired").arg(root.editorVm.selectedObjectRepairedErrors)
                    color: Theme.statusWarning
                    font.pixelSize: Theme.fontSizeSM
                }
            }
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
            width: 52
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
