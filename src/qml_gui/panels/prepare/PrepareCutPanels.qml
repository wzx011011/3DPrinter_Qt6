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

        Rectangle {
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: cutContent.implicitWidth + 32
            height: cutContent.implicitHeight + 20
            radius: Theme.radiusMD
            color: Theme.bgFloating
            border.color: Theme.borderSubtle
            visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoCut && root.editorVm

            ColumnLayout {
                id: cutContent
                anchors.centerIn: parent
                spacing: 8

                Text {
                    text: qsTr("切割对象")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeMD
                    font.bold: true
                    Layout.alignment: Qt.AlignHCenter
                }

                // 切割轴选择 (X2: hand-drawn chips → system CxButton Segments)
                Row {
                    spacing: 4
                    Layout.alignment: Qt.AlignHCenter
                    Repeater {
                        model: [qsTr("X 轴"), qsTr("Y 轴"), qsTr("Z 轴")]
                        delegate: CxButton {
                            required property var modelData
                            required property int index
                            width: 58
                            compact: true
                            cxStyle: CxButton.Style.Segment
                            selected: root.editorVm && root.editorVm.cutAxis === index
                            text: modelData
                            onClicked: if (root.editorVm) root.editorVm.cutAxis = index
                        }
                    }
                }

                // Cut mode (upstream GLGizmoCut Planar/TongueAndGroove).
                // Locked while connector pins exist (upstream
                // GLGizmoCut.cpp:2917 locks the mode combo with connectors).
                Row {
                    spacing: 4
                    Layout.alignment: Qt.AlignHCenter
                    Repeater {
                        model: [qsTr("平面切割"), qsTr("舌槽模式")]
                        delegate: CxButton {
                            required property var modelData
                            required property int index
                            width: 70
                            compact: true
                            cxStyle: CxButton.Style.Segment
                            selected: root.editorVm && root.editorVm.cutMode === index
                            enabled: root.editorVm
                                     && root.editorVm.advancedCutConnectorCount === 0
                                     && !root.editorVm.advCutConnectors
                            text: modelData
                            onClicked: if (root.editorVm) root.editorVm.cutMode = index
                        }
                    }
                }

                // Connector type (upstream GLGizmoCut connector type:
                // Plug/Dowel/Snap). Upstream keeps the connector rows in the
                // Planar mode only (:2938-2944, "Add connectors" is a
                // planar-mode affordance).
                Row {
                    spacing: 4
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm ? (root.editorVm.cutMode === 0 && root.editorVm.advCutConnectors) : false
                    Text { text: qsTr("类型:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS; anchors.verticalCenter: parent.verticalCenter }
                    Repeater {
                        model: [qsTr("Plug"), qsTr("Dowel"), qsTr("Snap")]
                        delegate: CxButton {
                            required property var modelData
                            required property int index
                            width: 52
                            compact: true
                            cxStyle: CxButton.Style.Segment
                            selected: root.editorVm && root.editorVm.connectorType === index
                            text: modelData
                            onClicked: if (root.editorVm) root.editorVm.connectorType = index
                        }
                    }
                }

                // 连接器样式（对齐上游 GLGizmoCut connector style: Prism/Frustum）
                Row {
                    spacing: 4
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm ? (root.editorVm.cutMode === 0 && root.editorVm.advCutConnectors) : false
                    enabled: root.editorVm ? root.editorVm.connectorType === 0 : false
                    opacity: enabled ? 1.0 : 0.45
                    Text { text: qsTr("样式:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS; anchors.verticalCenter: parent.verticalCenter }
                    Repeater {
                        model: [qsTr("Prism"), qsTr("Frustum")]
                        delegate: CxButton {
                            required property var modelData
                            required property int index
                            width: 56
                            compact: true
                            cxStyle: CxButton.Style.Segment
                            enabled: root.editorVm ? root.editorVm.connectorType === 0 : false
                            selected: root.editorVm && root.editorVm.connectorStyle === index
                            text: modelData
                            onClicked: if (root.editorVm) root.editorVm.connectorStyle = index
                        }
                    }
                }

                // 连接器形状（对齐上游 GLGizmoCut connector shape: Triangle/Square/Hexagon/Circle）
                Row {
                    spacing: Theme.spacingXS
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm ? (root.editorVm.cutMode === 0 && root.editorVm.advCutConnectors) : false
                    enabled: root.editorVm ? root.editorVm.connectorType !== 2 : false
                    opacity: enabled ? 1.0 : 0.45
                    Text { text: qsTr("形状:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS; anchors.verticalCenter: parent.verticalCenter }
                    Repeater {
                        model: ["△", "□", "⬡", "○"]
                        delegate: CxButton {
                            required property var modelData
                            required property int index
                            width: 28
                            compact: true
                            cxStyle: CxButton.Style.Segment
                            enabled: root.editorVm ? root.editorVm.connectorType !== 2 : false
                            selected: root.editorVm && root.editorVm.connectorShape === index
                            text: modelData
                            onClicked: if (root.editorVm) root.editorVm.connectorShape = index
                        }
                    }
                }

                // Connector size/depth (upstream Size/Depth sliders; Depth
                // is the pin height in mm, GLGizmoCut.cpp:2477-2483/:3891-3894).
                RowLayout {
                    spacing: 8
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm ? (root.editorVm.cutMode === 0 && root.editorVm.advCutConnectors) : false
                    Text { text: qsTr("尺寸:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSlider {
                        from: 2; to: 20; stepSize: 0.5
                        value: root.editorVm ? root.editorVm.connectorSize : 5
                        implicitWidth: 80
                        onMoved: if (root.editorVm) root.editorVm.connectorSize = value
                    }
                    Text {
                        text: root.editorVm ? root.editorVm.connectorSize.toFixed(1) : "5.0"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 30
                    }
                    Text { text: qsTr("深度:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSlider {
                        from: 0.5; to: 10; stepSize: 0.5
                        value: root.editorVm ? root.editorVm.connectorDepth : 3
                        implicitWidth: 60
                        onMoved: if (root.editorVm) root.editorVm.connectorDepth = value
                    }
                    Text {
                        text: root.editorVm ? root.editorVm.connectorDepth.toFixed(1) + " mm" : "3.0 mm"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 44
                    }
                }

                // Connector pin toggle + count + clear (upstream "Add
                // connectors" editing, planar mode only). While on, a click
                // places a pin on the cut plane (the viewport computes the
                // plane hit C++-side and the VM stores it mesh-local); the
                // execute entry routes the connector cut.
                RowLayout {
                    spacing: 8
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm ? root.editorVm.cutMode === 0 : false
                    CxSwitch {
                        checked: root.editorVm ? root.editorVm.advCutConnectors : false
                        onToggled: if (root.editorVm) root.editorVm.advCutConnectors = checked
                    }
                    Text {
                        text: qsTr("连接销") + (root.editorVm && root.editorVm.advCutConnectors
                              ? qsTr("（点击放置，已放 %1）").arg(root.editorVm.advancedCutConnectorCount)
                              : "")
                        color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS
                    }
                    // X2: hand-drawn micro-chips → system CxButton Chips.
                    CxButton {
                        compact: true
                        cxStyle: CxButton.Style.Chip
                        visible: root.editorVm && root.editorVm.advCutConnectors
                                 && root.editorVm.advancedCutConnectorCount > 0
                        text: qsTr("清除")
                        onClicked: if (root.editorVm) root.editorVm.clearAdvancedCutConnectors()
                    }
                }

                // 切割位置滑块
                RowLayout {
                    spacing: 8
                    Layout.alignment: Qt.AlignHCenter
                    Text { text: qsTr("位置:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSlider {
                        from: -50; to: 50; stepSize: 0.5
                        value: root.editorVm ? root.editorVm.cutPosition : 0
                        implicitWidth: 120
                        onMoved: if (root.editorVm) root.editorVm.cutPosition = value
                    }
                    Text {
                        text: root.editorVm ? root.editorVm.cutPosition.toFixed(1) + " mm" : "0.0 mm"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 50
                    }
                }

                // Phase 240 (GIZ-04): interactive plane tilt readout (upstream
                // GLGizmoCut3D rotation grabbers). The plane is dragged/rotated
                // directly in the viewport; the panel shows + resets the tilt.
                RowLayout {
                    spacing: 8
                    Layout.alignment: Qt.AlignHCenter
                    Text { text: qsTr("旋转:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    Text {
                        text: root.editorVm
                              ? root.editorVm.cutRotationX.toFixed(0) + "° / "
                                + root.editorVm.cutRotationY.toFixed(0) + "° / "
                                + root.editorVm.cutRotationZ.toFixed(0) + "°"
                              : "0° / 0° / 0°"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                    }
                    // X2: hand-drawn micro-chip → system CxButton Chip.
                    CxButton {
                        compact: true
                        cxStyle: CxButton.Style.Chip
                        text: qsTr("重置")
                        onClicked: if (root.editorVm) {
                            root.editorVm.cutRotationX = 0
                            root.editorVm.cutRotationY = 0
                            root.editorVm.cutRotationZ = 0
                        }
                    }
                }

                // 保留模式 (X2: hand-drawn chips → system CxButton Segments)
                Row {
                    spacing: 4
                    Layout.alignment: Qt.AlignHCenter
                    Repeater {
                        model: [qsTr("全部保留"), qsTr("保留上半"), qsTr("保留下半")]
                        delegate: CxButton {
                            required property var modelData
                            required property int index
                            width: 70
                            compact: true
                            cxStyle: CxButton.Style.Segment
                            selected: root.editorVm && root.editorVm.cutKeepMode === index
                            // Upstream GLGizmoCut.cpp:2937: keep choice is locked in parts mode.
                            enabled: !(root.editorVm && root.editorVm.cutToParts)
                            text: modelData
                            onClicked: if (root.editorVm) root.editorVm.cutKeepMode = index
                        }
                    }
                }

                // Tongue-and-groove parameters (upstream T&G mode rows,
                // GLGizmoCut.cpp:2946-2959). Zero values fall back to the
                // connectorSize-derived defaults (VM effectiveGrooveParams).
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm ? root.editorVm.cutMode === 1 : false
                    Text { text: qsTr("槽深:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSpinBox { Layout.preferredWidth: 60; value: root.editorVm ? root.editorVm.grooveDepth : 0; from: 0; to: 50; onValueModified: if (root.editorVm) root.editorVm.grooveDepth = value }
                    Text { text: qsTr("槽宽:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSpinBox { Layout.preferredWidth: 60; value: root.editorVm ? root.editorVm.grooveWidth : 0; from: 0; to: 50; onValueModified: if (root.editorVm) root.editorVm.grooveWidth = value }
                    Text { text: qsTr("翼角:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSpinBox { Layout.preferredWidth: 60; value: root.editorVm ? root.editorVm.grooveFlapsAngle : 60; from: 0; to: 89; onValueModified: if (root.editorVm) root.editorVm.grooveFlapsAngle = value }
                }

                // RG-R4-02 (F8-e): the two upstream cut-panel switches
                // (GLGizmoCut.cpp:2830 "Place on cut" / :2848 "Cut to parts";
                // zh labels from the upstream po).
                Row {
                    spacing: Theme.spacingLG
                    Layout.alignment: Qt.AlignHCenter
                    CxCheckBox {
                        text: qsTr("切割面放置到热床")
                        checked: root.editorVm && root.editorVm.cutPlaceOnCut
                        enabled: !(root.editorVm && root.editorVm.cutToParts)
                        onToggled: if (root.editorVm) root.editorVm.cutPlaceOnCut = checked
                    }
                    CxCheckBox {
                        text: qsTr("切割为零件")
                        checked: root.editorVm && root.editorVm.cutToParts
                        onToggled: if (root.editorVm) root.editorVm.cutToParts = checked
                    }
                }

                // 操作按钮 (X2: hand-drawn → CxButton)
                Row {
                    spacing: 8
                    Layout.alignment: Qt.AlignHCenter
                    CxButton {
                        text: qsTr("翻转")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        onClicked: if (root.editorVm) root.editorVm.flipCutPlane()
                    }
                    CxButton {
                        text: qsTr("居中")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        onClicked: if (root.editorVm) root.editorVm.centerCutPlane()
                    }
                    // Unified execute entry: the C++ side validates
                    // canPerformCut (upstream can_perform_cut) and dispatches
                    // groove / connector / plane (rotated) on the panel state;
                    // QML never picks the method.
                    CxButton {
                        text: qsTr("执行切割")
                        compact: true
                        cxStyle: CxButton.Style.Primary
                        enabled: root.editorVm ? root.editorVm.canPerformCut : false
                        onClicked: if (root.editorVm) root.editorVm.performCut()
                    }
                }
                Text {
                    text: qsTr("(Ctrl+Shift+X)")
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeXS
                    Layout.alignment: Qt.AlignHCenter
                }
            }
        }

        // FaceDetector control panel (对齐上游 GLGizmoFaceDetector)

}
