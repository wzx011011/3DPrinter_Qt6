import QtQuick
pragma ComponentBehavior: Bound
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
                            // 2026-12-19 UI review (P1): content-adaptive
                            // minimum (six-language labels never clip).
                            width: Math.max(58, implicitWidth)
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
                            // 2026-12-19 UI review (P1): content-adaptive
                            // minimum (six-language labels never clip).
                            width: Math.max(70, implicitWidth)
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

                // 5.2 batch B6: contour selection status (upstream renders
                // the part colors in the viewport, GLGizmoCut.cpp:438-446
                // RightDown toggle + PartSelection::render). Pure
                // presentation: the state lines read the VM properties and
                // the reset entry calls the VM; zero geometry logic here.
                RowLayout {
                    spacing: 8
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm ? root.editorVm.cutMode === 0 : false
                    Text {
                        text: root.editorVm && root.editorVm.cutContourActive
                              ? qsTr("轮廓选择: %1 块 / 已选 %2")
                                    .arg(root.editorVm.cutContourPartCount)
                                    .arg(root.editorVm.cutContourSelectedCount)
                              : qsTr("右键点击模型切换轮廓归属")
                        // 2026-12-19 UI review (P1): the warning state hardcoded
                        // "#E5484D" instead of the theme's error token, so it
                        // stopped tracking dark-theme error colors.
                        color: root.editorVm && root.editorVm.cutContourIsOneObject
                                   ? Theme.statusError : Theme.textMuted
                        font.pixelSize: Theme.fontSizeXS
                    }
                    CxButton {
                        objectName: "resetCutContourButton"
                        compact: true
                        cxStyle: CxButton.Style.Chip
                        visible: root.editorVm ? root.editorVm.cutContourActive : false
                        text: qsTr("重置轮廓选择")
                        onClicked: if (root.editorVm) root.editorVm.resetCutContourSelection()
                    }
                }

                // Connector type (upstream GLGizmoCut connector type:
                // Plug/Dowel/Snap). Upstream keeps the connector rows in the
                // Planar mode only (:2938-2944, "Add connectors" is a
                // planar-mode affordance).
                // 2026-12-19 UI review (P1): the row labels were untranslated
                // English ("Plug/Dowel/Snap") in a zh identity-fill panel;
                // sources are the zh display text now (upstream po: 插销 /
                // 销钉 / 卡扣), and the pills size to content with the
                // former width as the minimum.
                Row {
                    spacing: 4
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm ? (root.editorVm.cutMode === 0 && root.editorVm.advCutConnectors) : false
                    Text { text: qsTr("类型:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS; anchors.verticalCenter: parent.verticalCenter }
                    Repeater {
                        model: [qsTr("插销"), qsTr("销钉"), qsTr("卡扣")]
                        delegate: CxButton {
                            required property var modelData
                            required property int index
                            width: Math.max(52, implicitWidth)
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
                        model: [qsTr("棱柱"), qsTr("棱台")]
                        delegate: CxButton {
                            required property var modelData
                            required property int index
                            width: Math.max(56, implicitWidth)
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
                            width: Math.max(28, implicitWidth)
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
                // on empty cut-plane space places a pin (the viewport computes
                // the plane hit C++-side and the VM stores it mesh-local);
                // clicking an existing pin SELECTS it, Shift adds / Alt
                // deselects, Shift-drag draws a selection rectangle, and
                // Delete removes the selected pins (upstream connector
                // editing, GLGizmoCut.cpp:2941 gate). The execute entry routes
                // the connector cut.
                RowLayout {
                    spacing: 8
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm ? root.editorVm.cutMode === 0 : false
                    CxSwitch {
                        checked: root.editorVm ? root.editorVm.advCutConnectors : false
                        enabled: root.editorVm ? root.editorVm.advCutConnectorsAvailable : false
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
                        text: qsTr("清除全部")
                        onClicked: if (root.editorVm) root.editorVm.clearAdvancedCutConnectors()
                    }
                }
                // 5.2 batch B4: per-pin selection row (upstream
                // delete_selected_connectors; the count text and the enable
                // gate stay pure reads of the VM).
                RowLayout {
                    spacing: 8
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm && root.editorVm.advCutConnectors
                             && root.editorVm.advancedCutSelectedConnectorCount > 0
                    Text {
                        text: root.editorVm
                                  ? qsTr("已选 %1").arg(root.editorVm.advancedCutSelectedConnectorCount)
                                  : ""
                        color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS
                    }
                    CxButton {
                        objectName: "deleteSelectedCutConnectorsButton"
                        compact: true
                        cxStyle: CxButton.Style.Chip
                        enabled: root.editorVm ? root.editorVm.advancedCutSelectedConnectorCount > 0 : false
                        text: qsTr("删除选中")
                        onClicked: if (root.editorVm) root.editorVm.deleteSelectedCutConnectors()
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
                            // 2026-12-19 UI review (P1): content-adaptive
                            // minimum (six-language labels never clip).
                            width: Math.max(70, implicitWidth)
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
                    // Upstream Flap Angle input spans 30..120 (GLGizmoCut.cpp:2955).
                    Text { text: qsTr("翼角:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSpinBox { Layout.preferredWidth: 60; value: root.editorVm ? root.editorVm.grooveFlapsAngle : 60; from: 30; to: 120; onValueModified: if (root.editorVm) root.editorVm.grooveFlapsAngle = value }
                }

                // 5.2 batch B3: multi-slot groove rows (upstream Multiple
                // group, GLGizmoCut.cpp:2956-2984: Count 1..100, Gap disabled
                // at count == 1, and a read-only Spacing = gap + engine
                // groove width the VM computes).
                RowLayout {
                    spacing: 6
                    Layout.alignment: Qt.AlignHCenter
                    visible: root.editorVm ? root.editorVm.cutMode === 1 : false
                    Text { text: qsTr("槽角:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSpinBox { Layout.preferredWidth: 60; value: root.editorVm ? root.editorVm.cutGrooveAngle : 0; from: 0; to: 15; onValueModified: if (root.editorVm) root.editorVm.cutGrooveAngle = value }
                    Text { text: qsTr("槽数:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSpinBox { Layout.preferredWidth: 60; value: root.editorVm ? root.editorVm.cutGrooveCount : 1; from: 1; to: 100; onValueModified: if (root.editorVm) root.editorVm.cutGrooveCount = value }
                    Text { text: qsTr("间距:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    CxSpinBox {
                        objectName: "cutGrooveGapSpin"
                        Layout.preferredWidth: 60
                        enabled: root.editorVm ? root.editorVm.cutGrooveCount > 1 : false
                        value: root.editorVm ? root.editorVm.cutGrooveGap : 0
                        from: 0; to: 200
                        onValueModified: if (root.editorVm) root.editorVm.cutGrooveGap = value
                    }
                    Text { text: qsTr("中心距:"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
                    Text {
                        objectName: "cutGrooveSpacingText"
                        // Q_PROPERTY read (cutToolChanged keeps it live); the
                        // engine math stays in the VM (cutGrooveSpacing).
                        text: root.editorVm ? root.editorVm.cutGrooveSpacing.toFixed(2) + " mm" : "0.00 mm"
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeXS
                        font.family: Theme.fontMono
                    }
                }

                // RG-R4-02 (F8-e) + 5.2 batch B2: the upstream After-cut group
                // (GLGizmoCut.cpp:3000-3013 render_part_action_line): one row
                // per half with a part-color marker (upstream UPPER_PART_COLOR
                // cyan / LOWER_PART_COLOR magenta, :81-82), each row carrying
                // the mutually exclusive Place on cut / Flip pair gated by the
                // VM enable helpers (kept half, no parts, no pins).
                ColumnLayout {
                    spacing: 2
                    Layout.alignment: Qt.AlignHCenter

                    RowLayout {
                        spacing: 8
                        Layout.alignment: Qt.AlignHCenter
                        Rectangle {
                            Layout.preferredWidth: 8; Layout.preferredHeight: 8; radius: 4
                            color: Theme.cutUpper
                            Layout.alignment: Qt.AlignVCenter
                        }
                        Text { text: qsTr("上半部分"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS; Layout.preferredWidth: 52 }
                        CxCheckBox {
                            text: qsTr("切割面放置")
                            checked: root.editorVm && root.editorVm.cutPlaceOnCutUpper
                            enabled: root.editorVm ? root.editorVm.cutUpperActionEnabled : false
                            onToggled: if (root.editorVm) root.editorVm.cutPlaceOnCutUpper = checked
                        }
                        CxCheckBox {
                            text: qsTr("翻转")
                            checked: root.editorVm && root.editorVm.cutFlipUpper
                            enabled: root.editorVm ? root.editorVm.cutUpperActionEnabled : false
                            onToggled: if (root.editorVm) root.editorVm.cutFlipUpper = checked
                        }
                    }
                    RowLayout {
                        spacing: 8
                        Layout.alignment: Qt.AlignHCenter
                        Rectangle {
                            Layout.preferredWidth: 8; Layout.preferredHeight: 8; radius: 4
                            color: Theme.cutLower
                            Layout.alignment: Qt.AlignVCenter
                        }
                        Text { text: qsTr("下半部分"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS; Layout.preferredWidth: 52 }
                        CxCheckBox {
                            text: qsTr("切割面放置")
                            checked: root.editorVm && root.editorVm.cutPlaceOnCutLower
                            enabled: root.editorVm ? root.editorVm.cutLowerActionEnabled : false
                            onToggled: if (root.editorVm) root.editorVm.cutPlaceOnCutLower = checked
                        }
                        CxCheckBox {
                            text: qsTr("翻转")
                            checked: root.editorVm && root.editorVm.cutFlipLower
                            enabled: root.editorVm ? root.editorVm.cutLowerActionEnabled : false
                            onToggled: if (root.editorVm) root.editorVm.cutFlipLower = checked
                        }
                    }
                }

                // RG-R4-02 (F8-e): the upstream "Cut to parts" switch
                // (GLGizmoCut.cpp:2848; zh label from the upstream po).
                Row {
                    spacing: Theme.spacingLG
                    Layout.alignment: Qt.AlignHCenter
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
