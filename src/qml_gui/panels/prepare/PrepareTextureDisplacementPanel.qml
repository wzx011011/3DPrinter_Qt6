import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import OWzx

// B5-B: the texture-displacement workspace panel (upstream
// GLGizmoTextureDisplacement panel). Presentation + wiring only: every
// business operation routes through EditorViewModel's B5-A/B5-B QML surface
// (layer stack commands, preview/bake job, library, UV editor, projector).
// Layer summaries arrive as metadata-only QVariantMaps (slot, name, depth,
// tilingScale, ...); image bytes never cross here.
Item {
    id: root

    required property var editorVm
    required property var viewport3d
    required property int gizmoPanelTopOffset

    readonly property bool active: Boolean(viewport3d)
        && viewport3d.gizmoMode === GLViewport.GizmoTextureDisplacement
        && Boolean(editorVm)
    property bool painting: false
    onHasLayersChanged: if (!hasLayers) painting = false
    // The active layer's summary row (slot-sorted; the paint target).
    readonly property var activeLayer: {
        if (!active || !editorVm.textureDisplacementLayers.length)
            return null
        const slot = editorVm.activeTextureLayerIndex
        const rows = editorVm.textureDisplacementLayers
        for (let i = 0; i < rows.length; ++i)
            if (rows[i].slot === slot)
                return rows[i]
        return rows[0] || null
    }
    readonly property bool hasLayers: active && editorVm.textureDisplacementLayers.length > 0
    readonly property bool jobBusy: active && editorVm.textureDisplacementBusy

    // 2026-12-19 UI review (P1): deleting a texture layer discards its
    // painted facets; the destructive clear now confirms like the paint
    // panels' clears (self-hosted — the page shell's dialog stays the page
    // shell's).
    ConfirmDialog {
        id: removeLayerConfirm
        destructive: true
    }

    // Shared small parameter label (used by both GroupBoxes).
    component ParamLabel: Text {
        color: Theme.textMuted
        font.pixelSize: Theme.fontSizeXS
        Layout.alignment: Qt.AlignVCenter
    }

    // Binds the viewport's preview light channel (mode / uniforms / target);
    // the displaced mesh itself travels the C++ bus.
    Binding { target: root.viewport3d; property: "texturePreviewMode"; value: root.editorVm ? root.editorVm.texturePreviewMode : 0 }
    Binding { target: root.viewport3d; property: "texturePreviewUniforms"; value: root.editorVm ? root.editorVm.texturePreviewUniforms : [] }
    Binding { target: root.viewport3d; property: "texturePreviewObject"; value: root.editorVm ? root.editorVm.texturePreviewObject : -1 }
    Binding { target: root.viewport3d; property: "texturePreviewVolume"; value: root.editorVm ? root.editorVm.texturePreviewVolume : -1 }

    visible: active

    Rectangle {
        id: panel
        anchors.top: parent.top
        anchors.topMargin: root.gizmoPanelTopOffset
        anchors.horizontalCenter: parent.horizontalCenter
        width: Math.max(0, Math.min(parent.width - 24, root.painting ? 360 : 720))
        height: Math.min(parent.height - root.gizmoPanelTopOffset - 12,
                         maskBar.height + (root.painting ? 0 : panelContent.implicitHeight + 20))
        radius: Theme.radiusMD
        color: Theme.bgFloating
        border.color: Theme.borderSubtle
        visible: root.active

        RowLayout {
            id: maskBar
            visible: root.hasLayers
            height: visible ? implicitHeight + 12 : 0
            anchors.horizontalCenter: parent.horizontalCenter
            width: parent.width - 20
            Text {
                color: Theme.textPrimary
                text: qsTr("笔刷半径")
            }
            CxSlider {
                Layout.fillWidth: true
                from: 0.4
                to: 8
                stepSize: 0.2
                value: root.editorVm ? root.editorVm.supportPaintCursorRadius : 2
                onMoved: root.editorVm.supportPaintCursorRadius = value
            }
            Text {
                color: Theme.textPrimary
                text: root.editorVm ? root.editorVm.supportPaintCursorRadius.toFixed(1) : ""
            }
            CxButton {
                objectName: "texDispMaskMode"
                compact: true
                text: root.painting ? qsTr("图层设置") : qsTr("绘制蒙版")
                onClicked: root.painting = !root.painting
            }
        }

        Flickable {
            visible: !root.painting
            anchors.fill: parent
            anchors.margins: 10
            anchors.topMargin: maskBar.height + 10
            contentWidth: panelContent.width
            contentHeight: panelContent.implicitHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds

            ColumnLayout {
                id: panelContent
                width: Math.max(520, panel.width - 20)
                spacing: 8

                // ── Header ──
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Text {
                        text: qsTr("纹理置换")
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeSM
                        font.bold: true
                    }
                    Item { Layout.fillWidth: true }
                    CxButton {
                        objectName: "texDispAddFromFile"
                        text: qsTr("导入图片")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        // 2026-12-19 UI review (P1): removed the dead
                        // `enabled: root.hasLayers || true` (always true).
                        onClicked: imageDlg.open()
                    }
                    CxButton {
                        objectName: "texDispAddLibrary"
                        text: qsTr("纹理库")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        onClicked: libraryPopup.open()
                    }
                    CxButton {
                        objectName: "texDispUvEditor"
                        text: qsTr("UV 编辑")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        enabled: root.hasLayers
                        onClicked: uvEditorDialog.open()
                    }
                }

                // Layer add from the built-in library (file-scoped popup).
                // 2026-12-19 UI review (P1): the popup declared the overlay
                // as parent but no position, so it opened at the top-left
                // corner (0,0); it opens centered over the window now.
                Popup {
                    id: libraryPopup
                    parent: Overlay.overlay
                    anchors.centerIn: Overlay.overlay
                    width: 320
                    height: Math.min(360, libraryList.count * 40 + 32)
                    modal: true
                    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

                    contentItem: ColumnLayout {
                        spacing: 6
                        Text {
                            text: qsTr("内置纹理库")
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeSM
                            font.bold: true
                        }
                        ListView {
                            id: libraryList
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true
                            model: root.editorVm ? root.editorVm.availableLibraryTextures() : []
                            delegate: ItemDelegate {
                                required property var modelData
                                width: libraryList.width
                                height: 36
                                text: modelData.name + "  (" + (modelData.source === "user" ? qsTr("用户") : qsTr("内置")) + ")"
                                onClicked: {
                                    if (root.editorVm) {
                                        // The library path feeds the same import route as a
                                        // picked file: converted to 8-bit grayscale PNG on the
                                        // C++ side either way.
                                        root.editorVm.addTextureLayerFromFile(modelData.path)
                                    }
                                    libraryPopup.close()
                                }
                            }
                        }
                        Text {
                            text: root.editorVm && root.editorVm.textureDisplacementError.length
                                  ? root.editorVm.textureDisplacementError : ""
                            color: Theme.statusError
                            font.pixelSize: Theme.fontSizeXS
                            visible: text.length > 0
                        }
                    }
                }

                // ── Layer stack (slot-sorted summaries; max 8) ──
                Text {
                    text: qsTr("纹理层 (%1/8)").arg(root.hasLayers ? root.editorVm.textureDisplacementLayers.length : 0)
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeXS
                }
                ListView {
                    id: layerList
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(180, root.hasLayers ? root.editorVm.textureDisplacementLayers.length * 44 + 4 : 44)
                    clip: true
                    spacing: 4
                    interactive: contentHeight > height
                    model: root.hasLayers ? root.editorVm.textureDisplacementLayers : []

                    delegate: Rectangle {
                        id: layerRow
                        required property var modelData
                        required property int index
                        width: layerList.width
                        height: 40
                        radius: Theme.radiusSM
                        color: rowSelected ? Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.18)
                                           : Theme.bgPanel
                        readonly property bool rowSelected:
                            root.activeLayer && root.activeLayer.slot === modelData.slot
                        border.color: rowSelected ? Theme.accent : Theme.borderSubtle

                        RowLayout {
                            anchors.fill: parent
                            anchors.margins: 6
                            spacing: 6

                            CxCheckBox {
                                checked: modelData.enabled
                                onToggled: if (root.editorVm)
                                    root.editorVm.setTextureLayerEnabled(layerRow.index, checked)
                            }
                            ColumnLayout {
                                spacing: 0
                                Layout.fillWidth: true
                                Text {
                                    text: modelData.name + (modelData.hasTexture ? "" : qsTr("（无纹理）"))
                                    color: Theme.textPrimary
                                    font.pixelSize: Theme.fontSizeXS
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                                Text {
                                    text: qsTr("槽 %1 · 深度 %2mm · 已绘制 %3").arg(modelData.slot)
                                        .arg(modelData.depth.toFixed(2)).arg(modelData.paintedFacetCount)
                                    color: Theme.textMuted
                                    font.pixelSize: Theme.fontSizeXS
                                }
                            }
                            CxButton {
                                text: "▲"
                                compact: true
                                cxStyle: CxButton.Style.Secondary
                                enabled: layerRow.index > 0
                                onClicked: if (root.editorVm)
                                    root.editorVm.moveTextureLayer(layerRow.index, layerRow.index - 1)
                            }
                            CxButton {
                                text: "▼"
                                compact: true
                                cxStyle: CxButton.Style.Secondary
                                enabled: layerRow.index < root.editorVm.textureDisplacementLayers.length - 1
                                onClicked: if (root.editorVm)
                                    root.editorVm.moveTextureLayer(layerRow.index, layerRow.index + 1)
                            }
                            CxButton {
                                text: qsTr("复制")
                                compact: true
                                cxStyle: CxButton.Style.Secondary
                                onClicked: if (root.editorVm)
                                    root.editorVm.duplicateTextureLayer(layerRow.index)
                            }
                            CxButton {
                                objectName: "texDispRemoveLayer"
                                text: qsTr("删除")
                                compact: true
                                cxStyle: CxButton.Style.Danger
                                // 2026-12-19 UI review (P1): deleting a layer
                                // discards its painted facets and UV setup;
                                // confirm first like the paint-panel clears.
                                onClicked: {
                                    removeLayerConfirm.dialogTitle = qsTr("删除纹理层")
                                    // removeTextureLayer carries no undo command
                                    // (EditorTextureDisplacement.cpp:234), so
                                    // the copy states the loss plainly instead
                                    // of promising Ctrl+Z.
                                    removeLayerConfirm.message = qsTr("确定要删除纹理层“%1”吗？其已绘制数据与 UV 设置将一并移除。").arg(modelData.name)
                                    removeLayerConfirm.confirmText = qsTr("删除")
                                    const layerIndex = layerRow.index
                                    removeLayerConfirm.openWithAction(function() {
                                        if (root.editorVm)
                                            root.editorVm.removeTextureLayer(layerIndex)
                                    })
                                }
                            }
                            CxButton {
                                text: qsTr("选为绘制层")
                                compact: true
                                cxStyle: CxButton.Style.Secondary
                                enabled: root.activeLayer === null || root.activeLayer.slot !== modelData.slot
                                onClicked: if (root.editorVm)
                                    root.editorVm.activeTextureLayerIndex = modelData.slot
                            }
                        }
                        MouseArea {
                            anchors.fill: parent
                            acceptedButtons: Qt.LeftButton
                            onClicked: if (root.editorVm)
                                root.editorVm.activeTextureLayerIndex = layerRow.modelData.slot
                        }
                    }

                    Text {
                        anchors.centerIn: parent
                        visible: !root.hasLayers
                        text: qsTr("暂无纹理层——导入图片或从纹理库添加")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontSizeXS
                    }
                }

                // ── Active layer parameters (bound to updateTextureLayerParam) ──
                GroupBox {
                    Layout.fillWidth: true
                    title: root.activeLayer
                        ? qsTr("层参数 — %1").arg(root.activeLayer.name)
                        : qsTr("层参数")
                    enabled: root.hasLayers

                    GridLayout {
                        columns: 4
                        columnSpacing: 10
                        rowSpacing: 6
                        width: parent.width

                        ParamLabel { text: qsTr("投影") }
                        CxComboBox {
                            objectName: "texDispProjectionMode"
                            Layout.preferredWidth: 130
                            model: [qsTr("三平面"), qsTr("柱面"), qsTr("球面"),
                                    qsTr("LSCM"), qsTr("视角投影"), qsTr("模型 UV")]
                            currentIndex: root.activeLayer ? root.activeLayer.projectionMode : 0
                            onActivated: function (i) {
                                if (root.editorVm && root.activeLayer)
                                    root.editorVm.updateTextureLayerParam(
                                        root.activeLayerIndex(), "projection_mode", i)
                            }
                        }

                        ParamLabel { text: qsTr("混合") }
                        CxComboBox {
                            objectName: "texDispBlendMode"
                            Layout.preferredWidth: 130
                            model: [qsTr("叠加"), qsTr("减除"), qsTr("相乘"),
                                    qsTr("相除"), qsTr("覆盖")]
                            currentIndex: root.activeLayer ? root.activeLayer.blendMode : 0
                            onActivated: function (i) {
                                if (root.editorVm && root.activeLayer)
                                    root.editorVm.updateTextureLayerParam(
                                        root.activeLayerIndex(), "blend_mode", i)
                            }
                        }

                        ParamLabel { text: qsTr("平铺") }
                        CxComboBox {
                            objectName: "texDispTileMode"
                            Layout.preferredWidth: 130
                            model: [qsTr("重复"), qsTr("镜像重复")]
                            currentIndex: root.activeLayer ? root.activeLayer.tileMode : 0
                            onActivated: function (i) {
                                if (root.editorVm && root.activeLayer)
                                    root.editorVm.updateTextureLayerParam(
                                        root.activeLayerIndex(), "tile_mode", i)
                            }
                        }

                        ParamLabel { text: qsTr("细化") }
                        CxComboBox {
                            objectName: "texDispRefineMode"
                            Layout.preferredWidth: 130
                            // REFINE_PAINTED / REFINE_BORDER: the refinement
                            // region the adaptive subdivision focuses on.
                            model: [qsTr("绘制区"), qsTr("绘制区+边界")]
                            currentIndex: root.activeLayer && root.activeLayer.refineBorder ? 1 : 0
                            onActivated: function (i) {
                                if (root.editorVm && root.activeLayer)
                                    root.editorVm.updateTextureLayerParam(
                                        root.activeLayerIndex(), "refinement_mode", i)
                            }
                        }

                        ParamLabel { text: qsTr("深度 (mm)") }
                        CxSpinBox {
                            objectName: "texDispDepth"
                            Layout.preferredWidth: 120
                            from: 0; to: 200; stepSize: 5
                            value: root.activeLayer ? Math.round(root.activeLayer.depth * 100) : 40
                            editable: true
                            // 0.01mm steps via integer scaling (Qt6 SpinBox
                            // stepSize is int-only).
                            property real mmValue: value / 100.0
                            onValueModified: if (root.editorVm && root.activeLayer)
                                root.editorVm.updateTextureLayerParam(
                                    root.activeLayerIndex(), "depth_mm", mmValue)
                        }

                        ParamLabel { text: qsTr("平铺尺寸 (mm)") }
                        CxSpinBox {
                            Layout.preferredWidth: 120
                            from: 10; to: 10000; stepSize: 25
                            value: root.activeLayer ? Math.round(root.activeLayer.tilingScale * 100) : 1250
                            editable: true
                            property real mmValue: value / 100.0
                            onValueModified: if (root.editorVm && root.activeLayer)
                                root.editorVm.updateTextureLayerParam(
                                    root.activeLayerIndex(), "tiling_scale", mmValue)
                        }

                        ParamLabel { text: qsTr("旋转 (°)") }
                        CxSpinBox {
                            Layout.preferredWidth: 120
                            from: -1800; to: 1800; stepSize: 5
                            value: root.activeLayer ? Math.round(root.activeLayer.rotation * 10) : 0
                            editable: true
                            onValueModified: if (root.editorVm && root.activeLayer)
                                root.editorVm.updateTextureLayerParam(
                                    root.activeLayerIndex(), "rotation_deg", value / 10.0)
                        }

                        ParamLabel { text: qsTr("偏移 X") }
                        CxSpinBox {
                            Layout.preferredWidth: 120
                            from: -50000; to: 50000; stepSize: 10
                            value: root.activeLayer ? Math.round(root.activeLayer.offsetX * 100) : 0
                            editable: true
                            onValueModified: if (root.editorVm && root.activeLayer)
                                root.editorVm.updateTextureLayerParam(
                                    root.activeLayerIndex(), "offset_x", value / 100.0)
                        }

                        ParamLabel { text: qsTr("偏移 Y") }
                        CxSpinBox {
                            Layout.preferredWidth: 120
                            from: -50000; to: 50000; stepSize: 10
                            value: root.activeLayer ? Math.round(root.activeLayer.offsetY * 100) : 0
                            editable: true
                            onValueModified: if (root.editorVm && root.activeLayer)
                                root.editorVm.updateTextureLayerParam(
                                    root.activeLayerIndex(), "offset_y", value / 100.0)
                        }

                        ParamLabel { text: qsTr("中灰位") }
                        CxSpinBox {
                            Layout.preferredWidth: 120
                            from: 0; to: 100; stepSize: 1
                            value: root.activeLayer ? Math.round(root.activeLayer.midlevel * 100) : 0
                            editable: true
                            onValueModified: if (root.editorVm && root.activeLayer)
                                root.editorVm.updateTextureLayerParam(
                                    root.activeLayerIndex(), "midlevel", value / 100.0)
                        }

                        ParamLabel { text: qsTr("平滑") }
                        CxSpinBox {
                            Layout.preferredWidth: 120
                            from: 0; to: 100; stepSize: 1
                            value: root.activeLayer ? Math.round(root.activeLayer.smoothing * 100) : 0
                            editable: true
                            onValueModified: if (root.editorVm && root.activeLayer)
                                root.editorVm.updateTextureLayerParam(
                                    root.activeLayerIndex(), "smoothing", value / 100.0)
                        }

                        ParamLabel { text: qsTr("边缘羽化") }
                        CxSpinBox {
                            Layout.preferredWidth: 120
                            from: 0; to: 100; stepSize: 1
                            value: root.activeLayer
                                   ? Math.round(root.activeLayer.edgeSmoothingAmount * 100) : 0
                            editable: true
                            onValueModified: if (root.editorVm && root.activeLayer) {
                                root.editorVm.updateTextureLayerParam(
                                    root.activeLayerIndex(), "edge_smoothing_amount", value / 100.0)
                                if (value > 0)
                                    root.editorVm.updateTextureLayerParam(
                                        root.activeLayerIndex(), "edge_smoothing", true)
                            }
                        }

                        ParamLabel { text: qsTr("亮度") }
                        CxSpinBox {
                            Layout.preferredWidth: 120
                            from: -100; to: 100; stepSize: 1
                            value: root.activeLayer
                                   ? Math.round(root.activeLayer.adjustBrightness * 100) : 0
                            editable: true
                            onValueModified: if (root.editorVm && root.activeLayer)
                                root.editorVm.updateTextureLayerParam(
                                    root.activeLayerIndex(), "preview_adjust.brightness", value / 100.0)
                        }

                        ParamLabel { text: qsTr("对比度") }
                        CxSpinBox {
                            Layout.preferredWidth: 120
                            from: -100; to: 100; stepSize: 1
                            value: root.activeLayer
                                   ? Math.round(root.activeLayer.adjustContrast * 100) : 0
                            editable: true
                            onValueModified: if (root.editorVm && root.activeLayer)
                                root.editorVm.updateTextureLayerParam(
                                    root.activeLayerIndex(), "preview_adjust.contrast", value / 100.0)
                        }

                        ParamLabel { text: qsTr("反相") }
                        CxCheckBox {
                            checked: root.activeLayer ? root.activeLayer.invert : false
                            onToggled: if (root.editorVm && root.activeLayer)
                                root.editorVm.updateTextureLayerParam(
                                    root.activeLayerIndex(), "invert", checked)
                        }

                        ParamLabel { text: qsTr("颜色映射") }
                        CxCheckBox {
                            objectName: "texDispColorEnabled"
                            checked: root.activeLayer ? Boolean(root.activeLayer.colorEnabled) : false
                            onToggled: if (root.editorVm && root.activeLayer)
                                root.editorVm.updateTextureLayerParam(
                                    root.activeLayerIndex(), "color_enabled", checked)
                        }
                    }
                }

                // ── Paint mask actions (the brush routes Paint Kind 4) ──
                RowLayout {
                    Layout.fillWidth: true
                    spacing: 8
                    Text {
                        text: qsTr("绘制遮罩")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeXS
                    }
                    CxButton {
                        objectName: "texDispClearMask"
                        text: qsTr("清除活动层遮罩")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        enabled: root.hasLayers
                        onClicked: if (root.editorVm)
                            root.editorVm.clearTextureLayerMask(root.activeLayerIndex())
                    }
                    Item { Layout.fillWidth: true }
                    Text {
                        text: qsTr("画笔半径")
                        color: Theme.textMuted
                        font.pixelSize: Theme.fontSizeXS
                    }
                    CxSlider {
                        from: 0.5
                        to: 20
                        stepSize: 0.5
                        implicitWidth: 120
                        // The shared paint cursor radius: Paint Kind 4's
                        // brush rides the same channel as the other painters.
                        value: root.editorVm ? root.editorVm.supportPaintCursorRadius : 3
                        onMoved: if (root.editorVm)
                            root.editorVm.supportPaintCursorRadius = value
                    }
                }

                // ── Preview / bake controls ──
                GroupBox {
                    Layout.fillWidth: true
                    title: qsTr("预览与烘焙")
                    enabled: root.hasLayers

                    GridLayout {
                        columns: 4
                        columnSpacing: 10
                        rowSpacing: 6
                        width: parent.width

                        ParamLabel { text: qsTr("预览模式") }
                        CxComboBox {
                            objectName: "texDispPreviewMode"
                            Layout.preferredWidth: 130
                            model: [qsTr("关闭"), qsTr("着色预览"), qsTr("UV 棋盘"), qsTr("绘制遮罩")]
                            currentIndex: root.editorVm ? root.editorVm.texturePreviewMode : 0
                            onActivated: function (i) {
                                if (root.editorVm)
                                    root.editorVm.texturePreviewMode = i
                            }
                        }
                        CxButton {
                            objectName: "texDispPreview"
                            text: qsTr("计算预览")
                            compact: true
                            enabled: root.hasLayers && !root.jobBusy
                            onClicked: if (root.editorVm) {
                                root.editorVm.texturePreviewMode =
                                    root.editorVm.texturePreviewMode === 0 ? 1 : root.editorVm.texturePreviewMode
                                root.editorVm.requestTexturePreview()
                            }
                        }
                        // 2026-12-19 UI review (P1): the former
                        // "从当前视角投影" panel button called the undeclared
                        // root.projectFromViewRequested() — a TypeError on
                        // every click. The real capture lives in the
                        // projector frame overlay (TextureProjectorOverlay's
                        // texDispProjectorApply button, upstream places it
                        // under the gate too), so the dead duplicate is
                        // removed rather than rewired.

                        CxButton {
                            objectName: "texDispBake"
                            text: qsTr("烘焙到网格")
                            enabled: root.hasLayers && !root.jobBusy
                            onClicked: if (root.editorVm) {
                                root.editorVm.texturePreviewMode = 0
                                root.editorVm.bakeTextureDisplacement()
                            }
                        }
                        ProgressBar {
                            Layout.preferredWidth: 160
                            from: 0; to: 100
                            value: root.editorVm ? root.editorVm.textureDisplacementProgress : 0
                            visible: root.jobBusy
                        }
                        CxButton {
                            objectName: "texDispCancel"
                            text: qsTr("取消")
                            compact: true
                            cxStyle: CxButton.Style.Secondary
                            visible: root.jobBusy
                            onClicked: if (root.editorVm)
                                root.editorVm.cancelTextureJob()
                        }
                        Text {
                            Layout.fillWidth: true
                            text: root.editorVm
                                  ? (root.jobBusy
                                     ? root.editorVm.textureDisplacementStatus
                                     : (root.editorVm.textureDisplacementError.length
                                        ? root.editorVm.textureDisplacementError
                                        : root.editorVm.textureDisplacementStatus))
                                  : ""
                            color: root.editorVm && root.editorVm.textureDisplacementError.length
                                       ? Theme.statusError : Theme.textMuted
                            font.pixelSize: Theme.fontSizeXS
                            elide: Text.ElideRight
                        }
                    }
                }
            }
        }
    }

    // Resolves the slot-sorted layer index the commands take from the active
    // slot (the summaries are slot-sorted, so this is the active row).
    function activeLayerIndex() {
        if (!root.editorVm)
            return 0
        const rows = root.editorVm.textureDisplacementLayers
        for (let i = 0; i < rows.length; ++i)
            if (rows[i].slot === root.editorVm.activeTextureLayerIndex)
                return i
        return 0
    }

    // ── File dialog (PNG/JPG/BMP/WebP) ──
    FileDialog {
        id: imageDlg
        title: qsTr("选择高度图图片")
        nameFilters: [
            qsTr("图片文件 (*.png *.jpg *.jpeg *.bmp *.webp)"),
            qsTr("所有文件 (*)")
        ]
        onAccepted: if (root.editorVm)
            root.editorVm.addTextureLayerFromFile(selectedFile.toString())
    }

    // ── UV editor dialog (self-hosted; opens over the viewport) ──
    TextureUvEditorDialog {
        id: uvEditorDialog
        editorVm: root.editorVm
        viewport3d: root.viewport3d
    }

    // ── View-projected projector frame overlay (active layer uses
    // ViewProjected; drag/resize the gate, then capture the matrix). ──
    TextureProjectorOverlay {
        anchors.fill: parent
        editorVm: root.editorVm
        viewport3d: root.viewport3d
    }
}
