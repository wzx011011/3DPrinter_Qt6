import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// ─────────────────────────────────────────────────────────────────────────────
// MixedFilamentDialog.qml — v2.5.3 B4 (混色) virtual mixed-filament editor.
//
// Upstream source truth: MixedFilamentDialog.{hpp,cpp} (fixed-ratio
// multi-component mixing, Z-gradient mode with direction + per-part toggle
// and the PCHIP anchor curve editor, real-time blended preview) with the
// color/parse/validate math delegated to the engine through
// ConfigViewModel -> MixedFilamentService -> Slic3r::FilamentMixer. This
// dialog is presentation + interaction wiring only: no color math here.
//
// Usage (LeftSidebar):
//   MixedFilamentDialog {
//       id: mixedFilamentDialog
//       configVm: root.configVm
//       onSlotCommitted: (slot) => { ... }
//   }
//   mixedFilamentDialog.openFor(-1)          // create
//   mixedFilamentDialog.openFor(mixedSlot)   // edit
// ─────────────────────────────────────────────────────────────────────────────

CxDialog {
    id: root

    property var configVm: null
    /// 0-based slot being edited; -1 creates a new slot (upstream
    /// add_mixed_filament vs edit_mixed_filament).
    property int editSlot: -1
    signal slotCommitted(int slot)

    /// The editor route: the dialog lives on the sidebar where editorVm is
    /// available; the plater-side colour/paint refresh follows a successful
    /// commit. Falls back to the bare ConfigViewModel path.
    property var editorVm: null
    readonly property int maxMaterialRows: 4
    // Draft state (percent weights normalized to 100 by the last row).
    property var draftComponents: []   // 1-based physical ids
    property var draftRatios: []       // int percents
    property bool draftGradient: false
    property int draftDirection: 0     // 0 = A->B, 1 = B->A (2 components only)
    property bool draftPerPart: false
    property var draftCurveAnchors: []
    property string validationError: ""

    objectName: "mixedFilamentDialog"
    modal: true
    width: 560
    height: 620
    padding: 0

    title: qsTr("混色耗材丝")
    dialogTitle: root.editSlot >= 0 ? qsTr("编辑混色耗材丝") : qsTr("添加混色耗材丝")

    // ── helpers over the VM pool ───────────────────────────────────────────
    readonly property var editorCtx: root.configVm
        ? root.configVm.mixedFilamentEditorContext(root.editSlot) : null
    readonly property var physicalColors: editorCtx ? editorCtx.physicalColors : []
    readonly property var physicalNames: editorCtx ? editorCtx.physicalNames : []
    readonly property int physicalCount: editorCtx ? editorCtx.physicalCount : 0

    function componentColour(oneBased) {
        const idx = oneBased - 1
        return idx >= 0 && idx < root.physicalColors.length
               ? String(root.physicalColors[idx]) : "#888888"
    }

    // Blended preview via the engine: fixed slots blend by the stored
    // weights; gradient slots preview a vertical strip over the effective
    // curve (upstream preview canvas + sidebar gradient swatch).
    readonly property string previewBlendedColor: {
        if (root.draftComponents.length < 2)
            return "#888888"
        if (root.draftGradient && root.draftComponents.length === 2)
            return root.configVm
                ? String(root.configVm.mixedGradientRamp(
                             root.componentColour(root.draftComponents[0]),
                             root.componentColour(root.draftComponents[1]),
                             root.serializeDraftCurve(), root.draftRangeText, 8)[4] || "")
                : "#888888"
        return root.configVm
            ? String(root.configVm.mixedBlendPreview(
                  root.draftComponents.map(c => root.componentColour(c)),
                  root.draftRatios))
            : "#888888"
    }
    readonly property var previewRamp: root.draftGradient && root.draftComponents.length === 2
        ? (root.configVm ? root.configVm.mixedGradientRamp(
               root.componentColour(root.draftComponents[0]),
               root.componentColour(root.draftComponents[1]),
               root.serializeDraftCurve(), root.draftRangeText, 24) : [])
        : []

    // Upstream gradient-range write (Plater.cpp:5293-5301): direction 0 =
    // "0.9000,0.1000" (A->B), direction 1 = "0.1000,0.9000" (B->A).
    readonly property string draftRangeText:
        root.draftGradient && root.draftComponents.length === 2
            ? (root.draftDirection === 0 ? "0.9000,0.1000" : "0.1000,0.9000") : ""

    function serializeDraftCurve() {
        if (!root.draftGradient || root.draftComponents.length !== 2
                || root.draftCurveAnchors.length === 0)
            return ""
        return root.configVm
            ? String(root.configVm.mixedSerializeGradientCurve(root.draftCurveAnchors))
            : ""
    }

    function openFor(slot) {
        root.editSlot = slot
        const ctx = root.configVm ? root.configVm.mixedFilamentEditorContext(slot) : null
        if (slot >= 0 && ctx && ctx.existing) {
            const ex = ctx.existing
            root.draftComponents = Array.from(ex.components || [])
            root.draftRatios = Array.from(ex.ratiosPercent || [])
            root.draftGradient = !!ex.gradient
            root.draftDirection = ex.gradientDirection || 0
            root.draftPerPart = !!ex.perPart
            root.draftCurveAnchors = Array.from(ex.curveAnchors || [])
        } else {
            // Upstream dialog defaults: the first two physical filaments at
            // 50/50, linear gradient off.
            root.draftComponents = [1, 2]
            root.draftRatios = [50, 50]
            root.draftGradient = false
            root.draftDirection = 0
            root.draftPerPart = false
            root.draftCurveAnchors = []
        }
        root.validationError = ""
        root.open()
    }

    function normalizeRatios() {
        const n = root.draftComponents.length
        if (n < 2)
            return
        // The last row carries the remainder so the weights always sum to
        // 100 (upstream apply_manual_ratio normalization).
        let sum = 0
        for (let i = 0; i < n - 1; ++i)
            sum += root.draftRatios[i]
        const last = 100 - sum
        const copy = root.draftRatios.slice(0, n - 1)
        copy.push(last)
        root.draftRatios = copy
    }

    function draftMap() {
        return {
            components: root.draftComponents,
            ratiosPercent: root.draftRatios,
            gradient: root.draftGradient,
            gradientDirection: root.draftDirection,
            perPart: root.draftPerPart,
            curveAnchors: root.draftCurveAnchors
        }
    }

    // Upstream GradientCurveEditor::reset_to_linear over the direction
    // endpoints (kGradientMaxRatio -> kGradientMinRatio, MixedFilamentDialog
    // .cpp:1099-1102). Lives on the dialog root: the gradient toggle and the
    // direction combo both reset the curve.
    function resetLinearCurve() {
        const y0 = root.draftDirection === 0 ? 0.9 : 0.1
        const y1 = root.draftDirection === 0 ? 0.1 : 0.9
        root.draftCurveAnchors = [
            { x: 0.0, y: y0 },
            { x: 1.0, y: y1 }
        ]
    }

    function refreshValidation() {
        if (!root.configVm)
            return
        const result = root.configVm.validateMixedFilamentDraft(root.draftMap(), root.editSlot)
        if (result.ok) {
            root.validationError = ""
            return
        }
        const errors = result.errors || {}
        const keys = Object.keys(errors)
        root.validationError = keys.length > 0 ? String(errors[keys[0]]) : qsTr("参数校验失败")
    }

    footer: RowLayout {
        spacing: Theme.spacingMD

        Item { Layout.fillWidth: true }

        CxButton {
            text: qsTr("取消")
            onClicked: root.close()
        }
        CxButton {
            id: okButton
            objectName: "mixedFilamentOkButton"
            text: qsTr("确定")
            enabled: root.validationError === "" && root.draftComponents.length >= 2
            onClicked: {
                if (!root.configVm)
                    return
                root.normalizeRatios()
                root.refreshValidation()
                if (root.validationError !== "")
                    return
                const result = root.editorVm
                    ? root.editorVm.commitMixedFilamentSlot(root.editSlot, root.draftMap())
                    : root.configVm.commitMixedFilamentSlot(root.editSlot, root.draftMap())
                if (!result.ok) {
                    const errors = result.errors || {}
                    const keys = Object.keys(errors)
                    root.validationError = keys.length > 0
                        ? String(errors[keys[0]]) : qsTr("参数校验失败")
                    return
                }
                root.slotCommitted(result.slot)
                root.close()
            }
        }
    }

    contentItem: ColumnLayout {
        spacing: Theme.spacingMD

        // Validation banner (real validate_mixed_filament_params output).
        Rectangle {
            objectName: "mixedFilamentErrorBanner"
            visible: root.validationError !== ""
            Layout.fillWidth: true
            Layout.margins: Theme.spacingMD
            Layout.bottomMargin: 0
            radius: Theme.radiusSM
            color: Qt.rgba(1, 0.35, 0.35, 0.15)
            border.color: Theme.statusError
            border.width: 1
            height: errorText.implicitHeight + Theme.spacingSM * 2
            Text {
                id: errorText
                anchors.fill: parent
                anchors.margins: Theme.spacingSM
                text: root.validationError
                color: Theme.statusError
                font.pixelSize: Theme.fontSizeSM
                wrapMode: Text.WordWrap
            }
        }

        // ── Material rows: combo + live ratio control per component ──────
        ColumnLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacingXL
            Layout.rightMargin: Theme.spacingXL
            spacing: Theme.spacingXS

            Text {
                text: qsTr("组分耗材 (%1)").arg(root.draftComponents ? root.draftComponents.length : 0)
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
            }

            Repeater {
                model: root.draftComponents ? root.draftComponents.length : 0

                delegate: RowLayout {
                    id: materialRow
                    required property int index
                    Layout.fillWidth: true
                    spacing: Theme.spacingSM

                    // BISECT: minimal probe
                    Rectangle { Layout.preferredWidth: 10; Layout.preferredHeight: 10; color: "#FF0000"; objectName: "bisectProbe" + materialRow.index }

                    Rectangle {
                        Layout.preferredWidth: 20
                        Layout.preferredHeight: 20
                        radius: Theme.radiusSM
                        color: root.componentColour(root.draftComponents[materialRow.index])
                        border.width: 1
                        border.color: Qt.lighter(root.componentColour(root.draftComponents[materialRow.index]), 1.25)
                        Text {
                            anchors.centerIn: parent
                            text: String(root.draftComponents[materialRow.index])
                            color: Theme.textOnAccent
                            font.pixelSize: Theme.fontSizeXS
                            font.bold: true
                        }
                    }

                    CxComboBox {
                        id: materialCombo
                        objectName: "mixedFilamentComponentCombo" + materialRow.index
                        Layout.fillWidth: true
                        // The pool lists every physical slot; choices used by
                        // other rows are disabled (upstream
                        // rebuild_all_combos excludes them per combo).
                        model: {
                            if (!root.configVm)
                                return []
                            const names = root.physicalNames
                            const rows = []
                            for (let i = 0; i < root.physicalCount; ++i) {
                                const used = root.draftComponents.some(
                                    (c, row) => row !== materialRow.index && c === i + 1)
                                rows.push((used ? "• " : "") + String(names[i] || qsTr("耗材 %1").arg(i + 1)))
                            }
                            return rows
                        }
                        currentIndex: {
                            const c = root.draftComponents[materialRow.index]
                            return c >= 1 && c <= root.physicalCount ? c - 1 : 0
                        }
                        onActivated: (i) => {
                            if (i < 0 || i >= root.physicalCount)
                                return
                            const comps = root.draftComponents.slice()
                            comps[materialRow.index] = i + 1
                            root.draftComponents = comps
                            root.refreshValidation()
                        }
                    }

                    // Ratio percent; the last row is read-only (remainder).
                    CxSpinBox {
                        objectName: "mixedFilamentRatioSpin" + materialRow.index
                        visible: materialRow.index < root.draftComponents.length - 1
                        Layout.preferredWidth: 84
                        from: 1
                        to: 99
                        value: root.draftRatios[materialRow.index] || 50
                        suffix: "%"
                        onValueModified: {
                            const ratios = root.draftRatios.slice()
                            ratios[materialRow.index] = value
                            root.draftRatios = ratios
                            root.normalizeRatios()
                            root.refreshValidation()
                        }
                    }
                    Text {
                        visible: materialRow.index === root.draftComponents.length - 1
                        text: (root.draftRatios[materialRow.index] || 0) + "%"
                        Layout.preferredWidth: 84
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                        color: Theme.textSecondary
                    }

                    CxIconButton {
                        objectName: "mixedFilamentRemoveRowButton" + materialRow.index
                        visible: root.draftComponents.length > 2
                        buttonSize: 24
                        iconSize: 13
                        cxStyle: CxIconButton.Style.Ghost
                        iconSource: "qrc:/qml/assets/icons/orca_delete_filament.svg"
                        toolTipText: qsTr("移除组分")
                        onClicked: {
                            if (root.draftComponents.length <= 2)
                                return
                            const comps = root.draftComponents.slice()
                            const ratios = root.draftRatios.slice()
                            comps.splice(materialRow.index, 1)
                            ratios.splice(materialRow.index, 1)
                            root.draftComponents = comps
                            root.draftRatios = ratios
                            root.normalizeRatios()
                            root.refreshValidation()
                        }
                    }
                }
            }

            CxButton {
                objectName: "mixedFilamentAddRowButton"
                visible: root.draftComponents.length < root.maxMaterialRows
                         && root.draftComponents.length < root.physicalCount
                text: qsTr("添加组分耗材")
                onClicked: {
                    // First unused physical slot.
                    for (let i = 1; i <= root.physicalCount; ++i) {
                        if (!root.draftComponents.includes(i)) {
                            const comps = root.draftComponents.concat([i])
                            const ratios = root.draftRatios.slice()
                            ratios.push(0)
                            root.draftComponents = comps
                            root.draftRatios = ratios
                            root.normalizeRatios()
                            root.refreshValidation()
                            return
                        }
                    }
                }
            }
        }

        // ── Live preview ─────────────────────────────────────────────────
        RowLayout {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacingXL
            Layout.rightMargin: Theme.spacingXL
            spacing: Theme.spacingMD

            Text {
                text: qsTr("实时预览")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
            }

            // Blended swatch, or a vertical gradient strip when the gradient
            // mode is on (upstream Effect Preview / sidebar gradient swatch).
            Rectangle {
                objectName: "mixedFilamentPreviewSwatch"
                Layout.preferredWidth: 56
                Layout.preferredHeight: 44
                radius: Theme.radiusSM
                border.width: 1
                border.color: Theme.borderInput
                color: root.draftGradient && root.previewRamp.length > 0
                       ? "#00000000" : root.previewBlendedColor

                Column {
                    anchors.fill: parent
                    visible: root.draftGradient && root.previewRamp.length > 0
                    Repeater {
                        model: root.previewRamp
                        delegate: Rectangle {
                            required property var modelData
                            required property int index
                            width: parent.width
                            height: parent.height / root.previewRamp.length
                            color: String(modelData)
                        }
                    }
                }
            }

            Text {
                Layout.fillWidth: true
                text: (root.draftComponents && root.draftComponents.length >= 2 && root.draftRatios)
                      ? root.draftRatios.map((r, i) => qsTr("%1: %2%").arg(root.draftComponents[i]).arg(r)).join(" · ")
                      : qsTr("至少选择 2 个组分耗材")
                color: Theme.textMuted
                font.pixelSize: Theme.fontSizeSM
                elide: Text.ElideRight
            }
        }

        // ── Gradient section (2-component slots only, upstream gate) ─────
        ColumnLayout {
            visible: !!(root.draftComponents && root.draftComponents.length === 2)
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacingXL
            Layout.rightMargin: Theme.spacingXL
            spacing: Theme.spacingXS

            RowLayout {
                Layout.fillWidth: true
                CxCheckBox {
                    objectName: "mixedFilamentGradientToggle"
                    text: qsTr("渐变色模式（Z 轴渐变）")
                    checked: root.draftGradient
                    onToggled: {
                        root.draftGradient = checked
                        if (checked && root.draftCurveAnchors.length === 0)
                            root.resetLinearCurve()
                        root.refreshValidation()
                    }
                }
                Item { Layout.fillWidth: true }
                CxComboBox {
                    objectName: "mixedFilamentDirectionCombo"
                    visible: root.draftGradient
                    model: [qsTr("A → B（顶部为 A）"), qsTr("B → A（顶部为 B）")]
                    currentIndex: root.draftDirection
                    onActivated: (i) => {
                        root.draftDirection = i
                        root.resetLinearCurve()
                    }
                }
            }

            CxCheckBox {
                objectName: "mixedFilamentPerPartToggle"
                visible: root.draftGradient
                text: qsTr("启用逐零件渐变效果")
                checked: root.draftPerPart
                onToggled: root.draftPerPart = checked
            }

            // PCHIP anchor editor: click empty space to add an anchor, drag an
            // anchor to move it, double-click an anchor to remove it. The
            // preview curve is sampled by the engine
            // (Slic3r::sample_gradient_curve through mixedCurveSamples).
            Rectangle {
                objectName: "mixedFilamentCurveEditor"
                visible: root.draftGradient
                Layout.fillWidth: true
                Layout.preferredHeight: 140
                color: Theme.bgInset
                radius: Theme.radiusSM
                border.color: Theme.borderSubtle
                border.width: 1

                readonly property real padX: 24
                readonly property real padY: 14

                function anchorPos(a) {
                    return Qt.point(padX + a.x * (width - 2 * padX),
                                    height - padY - (a.y - 0.1) / 0.8 * (height - 2 * padY))
                }
                function posToAnchor(p) {
                    return {
                        x: Math.max(0, Math.min(1, (p.x - padX) / (width - 2 * padX))),
                        y: Math.max(0.1, Math.min(0.9,
                           0.1 + (height - padY - p.y) / (height - 2 * padY) * 0.8))
                    }
                }
                // (resetLinearCurve lives on the dialog root -- the gradient
                // toggle calls it across scopes.)

                MouseArea {
                    id: curveMouse
                    anchors.fill: parent
                    hoverEnabled: true
                    property int dragIndex: -1

                    function hitAnchor(p) {
                        for (let i = 0; i < root.draftCurveAnchors.length; ++i) {
                            const pos = parent.anchorPos(root.draftCurveAnchors[i])
                            if (Math.abs(p.x - pos.x) <= 9 && Math.abs(p.y - pos.y) <= 9)
                                return i
                        }
                        return -1
                    }
                    onPressed: (mouse) => {
                        const hit = hitAnchor(Qt.point(mouse.x, mouse.y))
                        if (hit >= 0)
                            dragIndex = hit
                        else {
                            const a = parent.posToAnchor(Qt.point(mouse.x, mouse.y))
                            root.draftCurveAnchors = root.draftCurveAnchors.concat([a])
                            root.draftCurveAnchors.sort((p, q) => p.x - q.x)
                            dragIndex = root.draftCurveAnchors.findIndex(
                                e => Math.abs(e.x - a.x) < 1e-6 && Math.abs(e.y - a.y) < 1e-6)
                        }
                    }
                    onPositionChanged: (mouse) => {
                        if (dragIndex < 0)
                            return
                        const a = parent.posToAnchor(Qt.point(mouse.x, mouse.y))
                        const anchors = root.draftCurveAnchors.slice()
                        // Endpoints stay pinned to x = 0 / 1 (upstream editor).
                        const pinned = dragIndex === 0 || dragIndex === root.draftCurveAnchors.length - 1
                        anchors[dragIndex] = pinned
                            ? { x: anchors[dragIndex].x, y: a.y }
                            : a
                        anchors.sort((p, q) => p.x - q.x)
                        dragIndex = anchors.indexOf(anchors.find(
                            e => Math.abs(e.x - a.x) < 1e-6 && Math.abs(e.y - a.y) < 1e-6))
                        root.draftCurveAnchors = anchors
                    }
                    onReleased: () => { dragIndex = -1; root.refreshValidation() }
                    onDoubleClicked: (mouse) => {
                        const hit = hitAnchor(Qt.point(mouse.x, mouse.y))
                        if (hit > 0 && hit < root.draftCurveAnchors.length - 1) {
                            const anchors = root.draftCurveAnchors.slice()
                            anchors.splice(hit, 1)
                            root.draftCurveAnchors = anchors
                        }
                    }
                }

                Canvas {
                    id: curveCanvas
                    anchors.fill: parent
                    onPaint: {
                        const ctx = getContext("2d")
                        ctx.reset()
                        const w = width, h = height
                        const padX = parent.padX, padY = parent.padY
                        // Grid.
                        ctx.strokeStyle = Qt.rgba(0.5, 0.5, 0.5, 0.25)
                        ctx.lineWidth = 1
                        for (let g = 1; g < 4; ++g) {
                            const gy = padY + g * (h - 2 * padY) / 4
                            ctx.beginPath()
                            ctx.moveTo(padX, gy)
                            ctx.lineTo(w - padX, gy)
                            ctx.stroke()
                        }
                        // Curve samples from the engine sampler.
                        const samples = root.configVm
                            ? root.configVm.mixedCurveSamples(root.serializeDraftCurve(),
                                                              root.draftRangeText, 64) : []
                        if (samples.length >= 2) {
                            ctx.strokeStyle = Theme.sidebarAccent
                            ctx.lineWidth = 2
                            ctx.beginPath()
                            for (let i = 0; i < samples.length; ++i) {
                                const t = i / (samples.length - 1)
                                const yRatio = Number(samples[i])
                                const px = padX + t * (w - 2 * padX)
                                const py = h - padY - (yRatio - 0.1) / 0.8 * (h - 2 * padY)
                                if (i === 0)
                                    ctx.moveTo(px, py)
                                else
                                    ctx.lineTo(px, py)
                            }
                            ctx.stroke()
                        }
                        // Anchors.
                        ctx.fillStyle = Theme.sidebarAccent
                        for (let a = 0; a < root.draftCurveAnchors.length; ++a) {
                            const pos = parent.anchorPos(root.draftCurveAnchors[a])
                            ctx.beginPath()
                            ctx.arc(pos.x, pos.y, 5, 0, 2 * Math.PI)
                            ctx.fill()
                        }
                    }
                    Connections {
                        target: root
                        function onDraftCurveAnchorsChanged() { curveCanvas.requestPaint() }
                        function onDraftDirectionChanged() { curveCanvas.requestPaint() }
                    }
                }

                Text {
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.margins: 4
                    text: qsTr("点击添加锚点 · 拖动编辑 · 双击删除")
                    color: Theme.textMuted
                    font.pixelSize: Theme.fontSizeXS
                }
            }
        }

        Item { Layout.fillHeight: true; Layout.minimumHeight: 8 }
    }
}
