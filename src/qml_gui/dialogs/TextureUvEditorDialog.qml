import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Layouts
import OWzx

// B5-B: the texture-displacement UV editor (upstream UVEditorCanvas). An
// interactive 2D canvas over the active layer's LSCM/ModelUV unwrap:
//   - the grayscale texture backdrop via image://texturethumb (the bytes are
//     decoded C++-side; nothing raw crosses QML),
//   - island outlines from EditorViewModel::textureUvChart (metadata-only
//     summaries: centroid/rotation/scale + decimated outlines),
//   - scale / rotation / offset adjustments through the same
//     updateTextureLayerParam channel the panel uses (tiling_scale,
//     rotation_deg, offset_x/y) -- the relief and the checker follow live.
CxDialog {
    id: root

    required property var editorVm
    required property var viewport3d

    dialogTitle: qsTr("纹理 UV 编辑器")
    width: 744
    height: Math.max(540, uvBody.implicitHeight + Theme.dialogHeaderHeight + Theme.dialogFooterHeight + 2 * Theme.spacingLG)
    padding: Theme.spacingLG

    // The unwrap summaries live per (object, volume); re-read when the layer
    // stack moves.
    readonly property var chartModel: {
        if (!editorVm)
            return []
        return editorVm.textureUvChart(panelActiveLayerIndex())
    }
    readonly property string thumbSource: {
        if (!editorVm)
            return ""
        const target = editorVm.texturePreviewObject
        const volume = editorVm.texturePreviewVolume
        const idx = panelActiveLayerIndex()
        if (target < 0 || volume < 0)
            return ""
        return "image://texturethumb/" + target + "_" + volume + "_" + idx
    }

    function panelActiveLayerIndex() {
        if (!editorVm)
            return 0
        const rows = editorVm.textureDisplacementLayers
        for (let i = 0; i < rows.length; ++i)
            if (rows[i].slot === editorVm.activeTextureLayerIndex)
                return i
        return 0
    }
    function activeLayerRow() {
        if (!editorVm)
            return null
        const rows = editorVm.textureDisplacementLayers
        const i = panelActiveLayerIndex()
        return rows.length > i ? rows[i] : null
    }

    property var _snapshot: null
    property int _snapshotLayerIdx: -1

    function parseSpinDecimal(text, locale, scale, fallbackValue) {
        try {
            const parsed = Number.fromLocaleString(locale, text)
            if (isFinite(parsed))
                return Math.round(parsed * scale)
        } catch (error) {
        }
        const norm = String(text === undefined || text === null ? "" : text).trim().replace(",", ".")
        const fallback = norm.length > 0 ? Number(norm) : NaN
        return isFinite(fallback) ? Math.round(fallback * scale) : fallbackValue
    }

    onAboutToShow: {
        const row = activeLayerRow()
        const idx = panelActiveLayerIndex()
        const tilingScale = row && row.tilingScale !== undefined ? Number(row.tilingScale) : 12.5
        const rotation = row && row.rotation !== undefined ? Number(row.rotation) : 0.0
        const offsetX = row && row.offsetX !== undefined ? Number(row.offsetX) : 0.0
        const offsetY = row && row.offsetY !== undefined ? Number(row.offsetY) : 0.0
        root._snapshotLayerIdx = row ? idx : -1
        root._snapshot = {
            tilingScale: tilingScale,
            rotation: rotation,
            offsetX: offsetX,
            offsetY: offsetY
        }
        scaleSpin.value = Math.round(tilingScale * 100)
        rotSpin.value = Math.round(rotation * 10)
        offXSpin.value = Math.round(offsetX * 100)
        offYSpin.value = Math.round(offsetY * 100)
    }

    onRejected: {
        if (!root.editorVm || !root._snapshot || root._snapshotLayerIdx < 0)
            return
        root.editorVm.updateTextureLayerParam(root._snapshotLayerIdx, "tiling_scale", root._snapshot.tilingScale)
        root.editorVm.updateTextureLayerParam(root._snapshotLayerIdx, "rotation_deg", root._snapshot.rotation)
        root.editorVm.updateTextureLayerParam(root._snapshotLayerIdx, "offset_x", root._snapshot.offsetX)
        root.editorVm.updateTextureLayerParam(root._snapshotLayerIdx, "offset_y", root._snapshot.offsetY)
    }

    contentItem: ColumnLayout {
        id: uvBody
        spacing: Theme.spacingSM

        // ── The unwrap canvas ──
        Rectangle {
            id: canvasFrame
            Layout.fillWidth: true
            Layout.preferredHeight: 380
            color: Theme.bgPanel
            border.color: Theme.borderSubtle
            radius: Theme.radiusSM
            clip: true

            // Texture backdrop: the layer's grayscale source, drawn in uv
            // space [0,1]². The provider decodes C++-side on demand.
            Image {
                id: textureBackdrop
                anchors.centerIn: parent
                width: parent.width - 24
                height: width
                source: root.thumbSource
                fillMode: Image.Stretch
                opacity: 0.55
                visible: status === Image.Ready
                cache: false
            }

            // Islands: outline polylines (mm space of the unwrap) drawn over
            // the backdrop at the backdrop's scale. The unwrap's mm space
            // maps to the uv square by the tile size (tilingScale mm per
            // tile, v scaled by the image aspect).
            Repeater {
                model: root.chartModel
                delegate: Canvas {
                    id: islandCanvas
                    required property var modelData
                    anchors.centerIn: parent
                    width: textureBackdrop.width
                    height: textureBackdrop.height
                    onPaint: {
                        const ctx = getContext("2d")
                        ctx.strokeStyle = Theme.accent
                        ctx.lineWidth = 1.5
                        const mmPerTile = root.activeLayerRow()
                            ? Math.max(0.01, root.activeLayerRow().tilingScale) : 12.5
                        const outline = modelData.outline
                        if (outline.length < 4)
                            return
                        ctx.beginPath()
                        const pxPerMm = width / mmPerTile
                        const originX = width / 2 - (textureBackdrop.width / 2) * 0
                        for (let i = 0; i + 1 < outline.length; i += 2) {
                            const x = width / 2 + outline[i] * pxPerMm
                            const y = height / 2 - outline[i + 1] * pxPerMm
                            if (i === 0)
                                ctx.moveTo(x, y)
                            else
                                ctx.lineTo(x, y)
                        }
                        ctx.stroke()
                        // Centroid marker.
                        const cx = width / 2 + modelData.centroidX * pxPerMm
                        const cy = height / 2 - modelData.centroidY * pxPerMm
                        ctx.fillStyle = Theme.statusInfo
                        ctx.beginPath()
                        ctx.arc(cx, cy, 3, 0, Math.PI * 2)
                        ctx.fill()
                        void originX
                    }
                }
            }

            Text {
                anchors.centerIn: parent
                visible: root.chartModel.length === 0
                text: qsTr("暂无展开——绘制活动层后重试（LSCM/模型 UV 才有岛屿）")
                color: Theme.textMuted
                font.pixelSize: Theme.fontSizeXS
            }
        }

        // ── Placement adjustments (the live tiling/rotation/offset knobs) ──
        GridLayout {
            columns: 6
            columnSpacing: Theme.insetMD
            rowSpacing: 6
            Layout.fillWidth: true

            Text { text: qsTr("平铺尺寸 (mm)"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
            CxSpinBox {
                id: scaleSpin
                Layout.preferredWidth: 110
                from: 10; to: 10000; stepSize: 25; editable: true
                validator: DoubleValidator {
                    locale: scaleSpin.locale.name
                    bottom: scaleSpin.from / 100.0
                    top: scaleSpin.to / 100.0
                    decimals: 2
                    notation: DoubleValidator.StandardNotation
                }
                textFromValue: function(val, locale) {
                    return (val / 100.0).toLocaleString(locale, "f", 2)
                }
                valueFromText: function(text, locale) {
                    return root.parseSpinDecimal(text, locale, 100.0, scaleSpin.value)
                }
                onValueModified: if (root.editorVm)
                    root.editorVm.updateTextureLayerParam(
                        root.panelActiveLayerIndex(), "tiling_scale", value / 100.0)
            }
            Text { text: qsTr("旋转 (°)"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
            CxSpinBox {
                id: rotSpin
                Layout.preferredWidth: 100
                from: -1800; to: 1800; stepSize: 5; editable: true
                validator: DoubleValidator {
                    locale: rotSpin.locale.name
                    bottom: rotSpin.from / 10.0
                    top: rotSpin.to / 10.0
                    decimals: 1
                    notation: DoubleValidator.StandardNotation
                }
                textFromValue: function(val, locale) {
                    return (val / 10.0).toLocaleString(locale, "f", 1)
                }
                valueFromText: function(text, locale) {
                    return root.parseSpinDecimal(text, locale, 10.0, rotSpin.value)
                }
                onValueModified: if (root.editorVm)
                    root.editorVm.updateTextureLayerParam(
                        root.panelActiveLayerIndex(), "rotation_deg", value / 10.0)
            }
            Text { text: qsTr("偏移 X/Y (mm)"); color: Theme.textMuted; font.pixelSize: Theme.fontSizeXS }
            RowLayout {
                spacing: 4
                CxSpinBox {
                    id: offXSpin
                    Layout.preferredWidth: 90
                    from: -50000; to: 50000; stepSize: 10; editable: true
                    validator: DoubleValidator {
                        locale: offXSpin.locale.name
                        bottom: offXSpin.from / 100.0
                        top: offXSpin.to / 100.0
                        decimals: 2
                        notation: DoubleValidator.StandardNotation
                    }
                    textFromValue: function(val, locale) {
                        return (val / 100.0).toLocaleString(locale, "f", 2)
                    }
                    valueFromText: function(text, locale) {
                        return root.parseSpinDecimal(text, locale, 100.0, offXSpin.value)
                    }
                    onValueModified: if (root.editorVm)
                        root.editorVm.updateTextureLayerParam(
                            root.panelActiveLayerIndex(), "offset_x", value / 100.0)
                }
                CxSpinBox {
                    id: offYSpin
                    Layout.preferredWidth: 90
                    from: -50000; to: 50000; stepSize: 10; editable: true
                    validator: DoubleValidator {
                        locale: offYSpin.locale.name
                        bottom: offYSpin.from / 100.0
                        top: offYSpin.to / 100.0
                        decimals: 2
                        notation: DoubleValidator.StandardNotation
                    }
                    textFromValue: function(val, locale) {
                        return (val / 100.0).toLocaleString(locale, "f", 2)
                    }
                    valueFromText: function(text, locale) {
                        return root.parseSpinDecimal(text, locale, 100.0, offYSpin.value)
                    }
                    onValueModified: if (root.editorVm)
                        root.editorVm.updateTextureLayerParam(
                            root.panelActiveLayerIndex(), "offset_y", value / 100.0)
                }
            }
        }

        Text {
            text: qsTr("岛屿轮廓来自真实 LSCM 展开（compute_patch_unwrap）；平铺/旋转/偏移实时作用于烘焙采样。")
            color: Theme.textMuted
            font.pixelSize: Theme.fontSizeXS
            Layout.fillWidth: true
            wrapMode: Text.WordWrap
        }
    }

    footer: Rectangle {
        width: parent.width
        height: Theme.dialogFooterHeight
        color: Theme.bgSurface
        radius: Theme.radiusLG
        Rectangle {
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: 12
            color: parent.color
        }

        RowLayout {
            anchors.fill: parent
            anchors.rightMargin: Theme.spacingXL
            spacing: Theme.spacingMD
            Item { Layout.fillWidth: true }

            CxButton {
                text: qsTr("取消")
                cxStyle: CxButton.Style.Secondary
                onClicked: root.reject()
            }
            CxButton {
                text: qsTr("确定")
                cxStyle: CxButton.Style.Primary
                onClicked: root.accept()
            }
        }
    }

    onAccepted: { /* edits committed live via updateTextureLayerParam */ }
}
