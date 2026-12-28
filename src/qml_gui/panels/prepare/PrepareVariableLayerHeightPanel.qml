import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Layouts
import OWzx

Item {
    id: root
    required property var editorVm
    required property var viewport3d
    required property int gizmoPanelTopOffset

    readonly property bool active: Boolean(viewport3d)
        && viewport3d.gizmoMode === GLViewport.GizmoVariableLayerHeight
        && Boolean(editorVm)
    visible: active

    Rectangle {
        id: panel
        anchors.top: parent.top
        anchors.topMargin: root.gizmoPanelTopOffset
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.min(parent.width - 24, 420)
        height: panelContent.implicitHeight + 20
        radius: Theme.radiusMD
        color: Theme.bgFloating
        border.color: Theme.borderSubtle
        visible: root.active

        ColumnLayout {
            id: panelContent
            anchors.fill: parent
            anchors.margins: Theme.insetMD
            spacing: 8

            Text {
                text: qsTr("可变层高")
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeSM
                font.bold: true
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Text { text: qsTr("质量 / 速度"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeXS }
                // 2026-12-19 UI review (P1): the two bare QtQuick Sliders join
                // the Cx system (peer gizmo panels already use CxSlider).
                CxSlider {
                    id: qualitySlider
                    Layout.fillWidth: true
                    from: 0.0; to: 1.0
                    value: root.editorVm ? root.editorVm.variableLayerHeightQuality : 0.5
                    onMoved: if (root.editorVm) root.editorVm.variableLayerHeightQuality = value
                }
                Text { text: qualitySlider.value.toFixed(2); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS; Layout.preferredWidth: 36 }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                // 2026-12-19 UI review (P1): the bilingual "(Adaptive)" /
                // "(Smooth)" / "(Reset)" suffixes duplicated the catalog's
                // job; labels are the zh source text now.
                CxButton {
                    objectName: "vlhAdaptiveBtn"
                    text: qsTr("自适应")
                    compact: true
                    cxStyle: CxButton.Style.Primary
                    enabled: root.editorVm && root.editorVm.variableLayerHeightAvailable
                    onClicked: root.editorVm.applyAdaptiveVariableLayerHeight(qualitySlider.value)
                }
                CxButton {
                    objectName: "vlhSmoothBtn"
                    text: qsTr("平滑")
                    compact: true
                    cxStyle: CxButton.Style.Secondary
                    enabled: root.editorVm && root.editorVm.variableLayerHeightAvailable
                    onClicked: root.editorVm.applySmoothVariableLayerHeight(smoothSlider.value, false)
                }
                CxButton {
                    objectName: "vlhResetBtn"
                    text: qsTr("重置")
                    compact: true
                    cxStyle: CxButton.Style.Danger
                    enabled: root.editorVm && root.editorVm.variableLayerHeightAvailable
                    // 2026-12-19 UI review (P1): instead of a confirm dialog,
                    // surface that the reset is an undoable profile command
                    // (EditorVariableLayerHeight.cpp pushes VlhProfileCommand
                    // "Reset layer height") — Ctrl+Z restores it.
                    toolTipText: qsTr("恢复默认层高分布，可通过撤销（Ctrl+Z）恢复")
                    onClicked: root.editorVm.resetVariableLayerHeight()
                }
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 8
                Text { text: qsTr("平滑半径"); color: Theme.textSecondary; font.pixelSize: Theme.fontSizeXS }
                CxSlider {
                    id: smoothSlider
                    Layout.fillWidth: true
                    from: 1; to: 10; stepSize: 1
                    value: root.editorVm ? root.editorVm.variableLayerHeightSmoothRadius : 5
                    onMoved: if (root.editorVm) root.editorVm.variableLayerHeightSmoothRadius = Math.round(value)
                }
                Text { text: Math.round(smoothSlider.value); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS; Layout.preferredWidth: 20 }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 220
                radius: Theme.radiusSM
                color: Theme.bgPanel
                border.color: Theme.borderSubtle

                Canvas {
                    id: curve
                    anchors.fill: parent
                    anchors.margins: 8
                    property var samples: root.editorVm ? root.editorVm.variableLayerHeightSamples : []
                    property double minH: root.editorVm ? root.editorVm.variableLayerHeightMinMm : 0.08
                    property double maxH: root.editorVm ? root.editorVm.variableLayerHeightMaxMm : 0.28
                    property double defH: root.editorVm ? root.editorVm.variableLayerHeightDefaultMm : 0.2
                    property double objH: root.editorVm ? root.editorVm.variableLayerHeightObjectHeightMm : 1.0
                    property double hoverZ: root.editorVm ? root.editorVm.variableLayerHeightHoverZ : -1
                    onSamplesChanged: requestPaint()
                    onHoverZChanged: requestPaint()
                    onWidthChanged: requestPaint()
                    onHeightChanged: requestPaint()
                    // Theme tokens repainted live (the 2026-12-19 review fix
                    // replaced four hardcoded hexes with Theme colors).
                    Connections {
                        target: Theme
                        function onThemeChanged() { curve.requestPaint() }
                    }

                    function xForHeight(h) {
                        const minH = Math.max(0.01, curve.minH)
                        const maxH = Math.max(minH + 0.01, curve.maxH)
                        return (h - minH) / (maxH - minH) * width
                    }
                    function yForZ(z) {
                        const h = Math.max(0.1, curve.objH)
                        return height - (z / h) * height
                    }
                    function zForY(y) {
                        const h = Math.max(0.1, curve.objH)
                        return (1.0 - y / height) * h
                    }

                    onPaint: {
                        var ctx = getContext("2d")
                        ctx.clearRect(0, 0, width, height)
                        // 2026-12-19 UI review (P1): the canvas painted four
                        // hardcoded dark-theme hexes, so light mode showed a
                        // near-black panel inside a light surface. Everything
                        // resolves through Theme tokens now (the band data
                        // color stays data-driven from the VM profile).
                        ctx.fillStyle = Theme.bgPanel
                        ctx.fillRect(0, 0, width, height)
                        // nominal line
                        ctx.strokeStyle = Theme.borderStrong
                        ctx.lineWidth = 1
                        ctx.beginPath()
                        const nx = xForHeight(defH)
                        ctx.moveTo(nx, 0); ctx.lineTo(nx, height); ctx.stroke()
                        // samples
                        const s = samples || []
                        for (let i = 0; i < s.length; ++i) {
                            const b = s[i]
                            const y1 = yForZ(b.zMax)
                            const y2 = yForZ(b.zMin)
                            const x = xForHeight(b.height)
                            ctx.strokeStyle = b.color || Theme.accent
                            ctx.lineWidth = 2
                            ctx.beginPath()
                            ctx.moveTo(nx, (y1+y2)/2)
                            ctx.lineTo(x, (y1+y2)/2)
                            ctx.stroke()
                            ctx.fillStyle = b.color || Theme.accent
                            ctx.fillRect(Math.min(nx, x), y1, Math.max(2, Math.abs(x-nx)), Math.max(1, y2-y1))
                        }
                        // hover
                        if (hoverZ >= 0) {
                            const hy = yForZ(hoverZ)
                            ctx.strokeStyle = Theme.textPrimary
                            ctx.lineWidth = 1
                            ctx.beginPath(); ctx.moveTo(0, hy); ctx.lineTo(width, hy); ctx.stroke()
                        }
                    }

                    MouseArea {
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton | Qt.RightButton
                        property bool dragging: false
                        property double lastY: 0
                        property bool rightDrag: false
                        onPositionChanged: function(mouse) {
                            const z = curve.zForY(mouse.y)
                            if (root.editorVm) root.editorVm.setVariableLayerHeightHoverZ(z)
                            if (!dragging) return
                            const dy = lastY - mouse.y
                            const deltaMm = dy * 0.01 * (rightDrag ? 1 : -1) * -1
                            // left drag = finer (negative), right/shift = coarser (positive)
                            const signed = rightDrag ? Math.abs(deltaMm) : -Math.abs(deltaMm)
                            const actual = (mouse.modifiers & Qt.ShiftModifier) ? Math.abs(deltaMm) : signed
                            if (Math.abs(mouse.y - lastY) > 1 && root.editorVm) {
                                root.editorVm.sculptVariableLayerHeight(z, Math.max(1.0, curve.objH * 0.08), actual, false)
                                lastY = mouse.y
                            }
                        }
                        onPressed: function(mouse) {
                            dragging = true; lastY = mouse.y
                            rightDrag = (mouse.button === Qt.RightButton)
                        }
                        onReleased: function(mouse) {
                            if (dragging && root.editorVm) {
                                const z = curve.zForY(mouse.y)
                                root.editorVm.sculptVariableLayerHeight(z, Math.max(1.0, curve.objH * 0.08), 0.0, true)
                            }
                            dragging = false
                        }
                        onExited: if (root.editorVm) root.editorVm.setVariableLayerHeightHoverZ(-1)
                        onWheel: function(wheel) {
                            // wheel adjusts brush radius by changing smooth radius as a proxy is not ideal; keep simple
                            if (root.editorVm) {
                                const r = root.editorVm.variableLayerHeightSmoothRadius + (wheel.angleDelta.y > 0 ? 1 : -1)
                                root.editorVm.variableLayerHeightSmoothRadius = Math.max(1, Math.min(10, r))
                            }
                        }
                    }
                }
            }

            Text {
                Layout.fillWidth: true
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeXS
                wrapMode: Text.Wrap
                text: root.editorVm
                    ? qsTr("Min %1 / Max %2 / 默认 %3 mm · 预计层数 %4")
                        .arg(root.editorVm.variableLayerHeightMinMm.toFixed(2))
                        .arg(root.editorVm.variableLayerHeightMaxMm.toFixed(2))
                        .arg(root.editorVm.variableLayerHeightDefaultMm.toFixed(2))
                        .arg(root.editorVm.variableLayerHeightEstimatedLayers)
                    : ""
            }
        }
    }
}
