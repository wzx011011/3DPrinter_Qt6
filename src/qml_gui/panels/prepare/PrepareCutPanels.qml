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

                // 切割模式（对齐上游 GLGizmoCut Planar/TongueAndGroove）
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
                            text: modelData
                            onClicked: if (root.editorVm) root.editorVm.cutMode = index
                        }
                    }
                }

                // 连接器类型（对齐上游 GLGizmoCut connector type: Plug/Dowel/Snap）
                Row {
                    spacing: 4
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm ? root.editorVm.cutMode === 1 : false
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
                    visible: root.editorVm ? root.editorVm.cutMode === 1 : false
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
                    visible: root.editorVm ? root.editorVm.cutMode === 1 : false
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

                // 连接器尺寸/深度（对齐上游 connector size/depth_ratio）
                RowLayout {
                    spacing: 8
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm ? root.editorVm.cutMode === 1 : false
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
                        from: 0.1; to: 1.0; stepSize: 0.05
                        value: root.editorVm ? root.editorVm.connectorDepth : 0.5
                        implicitWidth: 60
                        onMoved: if (root.editorVm) root.editorVm.connectorDepth = value
                    }
                    Text {
                        text: root.editorVm ? (root.editorVm.connectorDepth * 100).toFixed(0) + "%" : "50%"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                        Layout.preferredWidth: 30
                    }
                }

                // v5.13: 离散连接销开关 + 计数 + 清除（对齐上游 connectors 编辑）。
                // 开启后：点击模型表面放置销钉；执行切割走 connector 消费路径。
                RowLayout {
                    spacing: 8
                    Layout.alignment: Qt.AlignHCenter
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
                    CxButton {
                        text: qsTr("执行切割")
                        compact: true
                        cxStyle: CxButton.Style.Primary
                        onClicked: {
                            // Phase 240 (GIZ-04): rotated plane goes through
                            // cutSelectedWithRotation; a 0/0/0 tilt keeps the
                            // legacy axis-aligned path byte-for-byte.
                            if (root.editorVm) {
                                if (root.editorVm.cutRotationX !== 0
                                        || root.editorVm.cutRotationY !== 0
                                        || root.editorVm.cutRotationZ !== 0)
                                    root.editorVm.cutSelectedWithRotation()
                                else
                                    root.editorVm.cutSelected(root.editorVm.cutAxis, root.editorVm.cutPosition)
                            }
                        }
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

        // Seam 缝线绘制控制面板（对齐上游 GLGizmoSeam::on_render_input_window）

        Rectangle {
            anchors.top: parent.top
            anchors.topMargin: root.gizmoPanelTopOffset
            anchors.horizontalCenter: parent.horizontalCenter
            width: cutContent.implicitWidth + 24
            height: cutContent.implicitHeight + 16
            radius: Theme.radiusMD
            color: Theme.bgFloating
            border.color: Theme.borderSubtle
            visible: Boolean(root.viewport3d) && root.viewport3d.gizmoMode === GLViewport.GizmoAdvancedCut && root.editorVm

            ColumnLayout {
                id: advCutContent
                anchors.centerIn: parent
                spacing: 6

                Text { text: qsTr("高级切割"); color: Theme.textPrimary; font.pixelSize: Theme.fontSizeSM; font.bold: true; Layout.alignment: Qt.AlignHCenter }

                // v5.16 (CIRC-03): mode selector aligned with advCutSelected's
                // dispatch — 0 planar / 1 tongue-groove / discrete connectors.
                // (The executor branches on cutMode==1 then advCutConnectors.)
                // X2: hand-drawn chips → system CxButton Segments.
                RowLayout {
                    spacing: 4
                    Layout.alignment: Qt.AlignHCenter
                    Repeater {
                        model: [qsTr("平面"), qsTr("舌槽"), qsTr("连接销")]
                        CxButton {
                            required property var modelData
                            required property int index
                            width: 52
                            compact: true
                            cxStyle: CxButton.Style.Segment
                            readonly property bool activeMode: index === 2
                                ? (root.editorVm && root.editorVm.advCutConnectors)
                                : (root.editorVm && root.editorVm.cutMode === index && !root.editorVm.advCutConnectors)
                            selected: activeMode
                            text: modelData
                            onClicked: if (root.editorVm) {
                                if (index === 2) {
                                    root.editorVm.advCutConnectors = true
                                } else {
                                    root.editorVm.advCutConnectors = false
                                    root.editorVm.cutMode = index
                                }
                            }
                        }
                    }
                }

                Text { text: qsTr("切割轴"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                CxComboBox { Layout.preferredWidth: 80; model: ["X", "Y", "Z"]; currentIndex: root.editorVm ? root.editorVm.advCutAxis : 2; onActivated: if (root.editorVm) root.editorVm.advCutAxis = currentIndex }

                Text { text: qsTr("位置"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                CxSpinBox { Layout.preferredWidth: 80; value: root.editorVm ? root.editorVm.advCutPosition : 0; from: -500; to: 500; onValueModified: if (root.editorVm) root.editorVm.advCutPosition = value }

                CxCheckBox { text: qsTr("保留两侧"); checked: root.editorVm ? root.editorVm.advCutKeepBoth : true; onToggled: if (root.editorVm) root.editorVm.advCutKeepBoth = checked }

                // Tongue-groove parameters (executor: independent groove params
                // if >0, else connectorSize-derived defaults — upstream Cut::Groove).
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm ? (root.editorVm.cutMode === 1 && !root.editorVm.advCutConnectors) : false
                    Text { text: qsTr("槽深:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSpinBox { Layout.preferredWidth: 60; value: root.editorVm ? root.editorVm.grooveDepth : 0; from: 0; to: 50; onValueModified: if (root.editorVm) root.editorVm.grooveDepth = value }
                    Text { text: qsTr("槽宽:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSpinBox { Layout.preferredWidth: 60; value: root.editorVm ? root.editorVm.grooveWidth : 0; from: 0; to: 50; onValueModified: if (root.editorVm) root.editorVm.grooveWidth = value }
                    Text { text: qsTr("翼角:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSpinBox { Layout.preferredWidth: 60; value: root.editorVm ? root.editorVm.grooveFlapsAngle : 60; from: 0; to: 89; onValueModified: if (root.editorVm) root.editorVm.grooveFlapsAngle = value }
                }

                // Discrete connector pins: click the model surface to place
                // (click routing is active in GizmoAdvancedCut mode).
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm ? root.editorVm.advCutConnectors : false
                    Text {
                        text: qsTr("已放连接销: %1").arg(root.editorVm ? root.editorVm.advancedCutConnectorCount : 0)
                        color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS
                    }
                    CxButton {
                        text: qsTr("清除")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        visible: root.editorVm && root.editorVm.advancedCutConnectorCount > 0
                        onClicked: if (root.editorVm) root.editorVm.clearAdvancedCutConnectors()
                    }
                }

                // Phase 173 (CL-03): migrated from Rectangle+Text+MouseArea
                // pseudo-button to CxButton (compact Secondary).
                // v5.16 (CIRC-03): executes the real groove/connector executor
                // advCutSelected() — was wired to plain cutSelected().
                CxButton {
                    Layout.alignment: Qt.AlignHCenter
                    text: qsTr("执行切割")
                    compact: true
                    cxStyle: CxButton.Style.Secondary
                    onClicked: if (root.editorVm) root.editorVm.advCutSelected()
                }
            }
        }

        // FaceDetector control panel (对齐上游 GLGizmoFaceDetector)

}
