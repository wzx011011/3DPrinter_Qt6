import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Window
import OWzx

ComboBox {
    id: root

    implicitHeight: Theme.controlHeightSM
    font.pixelSize: Theme.fontSizeMD

    // Optical-center audit (user-visible: combo label rode visibly high):
    // pin the vertical padding to zero so no style can shrink the custom
    // contentItem and push the label off the box center. The conf pins
    // Style=Basic (whose ComboBox leaves vertical padding at 0), but the
    // macOS NativeStyle measured topPadding/bottomPadding 7/7 — these
    // explicit zeros keep the geometry fixed under any style pin.
    // leftPadding/rightPadding deliberately stay with the style: Basic
    // derives rightPadding = indicator.width + spacing from it, which is the
    // chevron reserve this file's text padding leans on.
    padding: 0
    topPadding: 0
    bottomPadding: 0

    // v5.16 (PSET2-05): section headers + disabled entries in plain string
    // models (upstream PresetComboBoxes.cpp:1281-1317 — "User presets"/
    // "System presets" separators and LABEL_ITEM_DISABLED graying).
    // Entries starting with sectionPrefix render as non-selectable group
    // headers; entries ending with disabledSuffix render grayed and cannot
    // be activated.
    property string sectionPrefix: "—"
    property string disabledSuffix: " (不兼容)"

    // Orca sidebar preset card (Plater.cpp:2545-2560): the CELL carries the
    // #DBDBDB border and the combo paints none — the whole cell forwards its
    // clicks into the combo. flat=true strips the chrome; hover/focus
    // feedback stays with the hosting cell.
    property bool frameless: false

    // Filament slot swatches (upstream DynamicFilamentList entries carry
    // get_extruder_color_icons bitmaps, Plater.cpp:1346-1348 /
    // wxExtensions.cpp:572-620): per-entry "#RRGGBB" chips ("" = no chip)
    // and their 1-based slot numbers. Both default empty, which renders
    // exactly as before; presentation only.
    property var swatchColors: []
    property var swatchLabels: []

    function swatchColorAt(i) {
        if (!swatchColors || swatchColors.length === 0 || i < 0 || i >= swatchColors.length)
            return ""
        return swatchColors[i] || ""
    }

    function swatchLabelAt(i) {
        if (!swatchLabels || swatchLabels.length === 0 || i < 0 || i >= swatchLabels.length)
            return ""
        return swatchLabels[i] || ""
    }

    // One slot chip: the colour block with the black/white slot number by
    // luminance (wxExtensions.cpp:572-620); light colours get the gray rim.
    component SwatchChip: Rectangle {
        id: swatch
        property string chipColor: ""
        property string chipText: ""
        readonly property color parsedColor: chipColor !== "" ? Qt.color(chipColor) : "transparent"
        readonly property bool lightChip: chipColor !== ""
            && (0.299 * parsedColor.r + 0.587 * parsedColor.g + 0.114 * parsedColor.b) >= 0.51
        implicitWidth: 16
        implicitHeight: 16
        radius: Theme.radiusSwatch
        color: chipColor !== "" ? chipColor : "transparent"
        border.width: chipColor !== "" && lightChip ? 1 : 0
        border.color: Theme.swatchOutline

        Text {
            anchors.centerIn: parent
            visible: swatch.chipText !== ""
            text: swatch.chipText
            color: swatch.lightChip ? Theme.textOnLightSwatch : Theme.textOnAccent
            font.pixelSize: Theme.fontSizeXS
            font.bold: true
        }
    }

    background: Rectangle {
        radius: Theme.radiusSM
        // ctl-12: flat base, same color as the hosting panel. Upstream reacts
        // to hover via the BORDER only (ComboBox.cpp:54-59), not the fill.
        color: {
            if (root.frameless) return "transparent"
            if (!root.enabled) return Theme.bgPanel
            if (root.activeFocus) {
                // ctl-10: focused combo picks up a ~10% accent tint over the
                // panel base (upstream readonly combo focused bg #E5F0EE,
                // dark #283232 -- adapted to the OWzx accent).
                const a = Theme.accent
                const b = Theme.bgPanel
                return Theme.blend(b, a, 0.1)
            }
            return Theme.bgPanel
        }
        border.color: {
            if (root.frameless) return "transparent"
            if (!root.enabled) return Theme.borderSubtle
            // ctl-10 + Phase 170 (P0-2): focus uses the shared borderFocus
            // ring (same as CxTextField/CxButton); hover steps to the accent
            // dark tier (was a merged hover||focus hard-coded darker green).
            if (root.activeFocus) return Theme.borderFocus
            if (root.hovered) return Theme.accentDark
            return Theme.borderDefault
        }
        border.width: 1
        Behavior on color { ColorAnimation { duration: Theme.motionFast; easing.type: Theme.easingStandard } }
        Behavior on border.color { ColorAnimation { duration: Theme.motionFast; easing.type: Theme.easingStandard } }
        opacity: root.enabled ? 1.0 : 0.45
    }

    contentItem: Item {
        implicitWidth: currentChip.visible ? currentChip.width + currentText.implicitWidth + 6
                                           : currentText.implicitWidth
        readonly property string currentSwatch: root.swatchColorAt(root.currentIndex)

        SwatchChip {
            id: currentChip
            visible: parent.currentSwatch !== ""
            chipColor: parent.currentSwatch
            chipText: root.swatchLabelAt(root.currentIndex)
            x: Theme.spacingMD
            anchors.verticalCenter: parent.verticalCenter
        }

        Text {
            id: currentText
            anchors.left: currentChip.visible ? currentChip.right : parent.left
            anchors.leftMargin: currentChip.visible ? 6 : Theme.spacingMD
            anchors.right: parent.right
            // Fill the contentItem's full height. Without top/bottom anchors
            // the Text sat at y=0 with its own line-box height, so
            // AlignVCenter centered inside that sliver at the top edge — the
            // closed combo's label rode visibly high (user report).
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            rightPadding: root.indicator.width + Theme.spacingXS
            text: root.displayText
            color: root.enabled ? Theme.textPrimary : Theme.textDisabled
            font: root.font
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter

            // Optical vertical centering (same probe as CxCheckBox.qml):
            // AlignVCenter centers the laid-out LINE BOX, but the rendered
            // CJK ink sits ~1.9px above that center on macOS HarmonyOS Sans
            // SC. One-sided padding shifts the AlignVCenter region by half
            // the added amount. The binding reads only font+text layout
            // outputs (never this Text's geometry), so there is no loop.
            TextInkMetrics { id: currentInkProbe }

            readonly property var inkData: root.displayText.length > 0
                ? currentInkProbe.measure(root.font, root.displayText) : null
            readonly property real inkShift: inkData
                ? (inkData.lineHeight / 2 - inkData.lineAscent + inkData.inkAbove) : 0
            topPadding: inkShift > 0 ? 2 * inkShift : 0
            bottomPadding: inkShift < 0 ? -2 * inkShift : 0
        }
    }

    indicator: Canvas {
        id: comboChevron
        x: root.width - width - Theme.spacingMD
        y: Math.round((root.height - height) / 2)
        width: 10
        height: 6
        antialiasing: true
        opacity: root.enabled ? 1.0 : 0.45

        Connections {
            target: Theme
            function onThemeChanged() { comboChevron.requestPaint() }
        }
        onPaint: {
            const ctx = getContext("2d")
            ctx.clearRect(0, 0, width, height)
            ctx.strokeStyle = Theme.textMuted
            ctx.lineWidth = 1.4
            ctx.lineCap = "round"
            ctx.lineJoin = "round"
            ctx.beginPath()
            ctx.moveTo(1.5, 1.2)
            ctx.lineTo(width / 2, height - 1.2)
            ctx.lineTo(width - 1.5, 1.2)
            ctx.stroke()
        }
    }

    // Minimum popup width override; by default the popup auto-expands to fit
    // the widest entry in `model` so narrow combos (e.g. 20px bed-type arrow,
    // 66px nozzle diameter, 64px playback speed) never open as unreadably thin
    // slits.
    property real popupMinWidth: 0

    FontMetrics {
        id: comboFontMetrics
        font.family: root.font.family
        font.pixelSize: Math.max(root.font.pixelSize, Theme.fontSizeMD)
    }

    readonly property real _autoPopupWidth: {
        let maxW = Math.max(root.width, root.popupMinWidth)
        const m = root.model
        // Use ComboBox's native count + textAt() so C++ QStringList, JS Array,
        // ListModel, and QAbstractItemModel all measure reliably (in Qt 6 QML,
        // Array.isArray() is false for C++ QStringList properties).
        const n = Math.min(root.count, 80)
        for (let i = 0; i < n; ++i) {
            let txt = root.textAt(i)
            if ((!txt || txt.length === 0) && m && typeof m.length === "number") {
                const raw = m[i]
                txt = root.textRole && raw && typeof raw === "object"
                      ? String(raw[root.textRole] || "")
                      : String(raw || "")
            }
            if (txt && txt.length > 0) {
                const w = comboFontMetrics.advanceWidth(txt) + Theme.spacingLG * 2 + 36
                if (w > maxW)
                    maxW = w
            }
        }
        return Math.min(Math.max(maxW, root.width), 380)
    }

    readonly property var popupWindow: Window.window
    popup: Popup {
        y: root.height + 2
        width: root._autoPopupWidth
        // Keep the widened popup inside the window horizontally (e.g. narrow
        // right-edge combos like bedTypeCombo shift left instead of clipping).
        x: {
            const win = root.popupWindow
            if (!win)
                return 0
            const globalX = root.mapToItem(null, 0, 0).x
            const overflow = (globalX + width) - (win.width - 8)
            return overflow > 0 ? -Math.min(overflow, globalX - 8) : 0
        }
        implicitHeight: contentItem.implicitHeight
        padding: 0

        background: Rectangle {
            // ctl-11: popup base follows the (ctl-1) flat panel gray instead
            // of the raised bgElevated step.
            color: Theme.bgPanel
            border.color: Theme.borderDefault
            border.width: 1
            radius: Theme.radiusSM
        }

        contentItem: ListView {
            clip: true
            implicitHeight: Math.min(contentHeight, 240)
            model: root.popup.visible ? root.delegateModel : null
            ScrollIndicator.vertical: ScrollIndicator {}
        }
    }

    delegate: ItemDelegate {
        id: comboItem
        required property var modelData
        required property int index
        required property var model
        readonly property string entryText: root.textRole
            ? (Array.isArray(root.model) ? modelData[root.textRole] : model[root.textRole])
            : modelData
        readonly property string entrySwatch: root.swatchColorAt(index)
        readonly property string entrySwatchLabel: root.swatchLabelAt(index)
        // v5.16 (PSET2-05): section headers ("— … —") and incompatible
        // entries ("… (不兼容)") are disabled so they never activate.
        readonly property bool isSection: typeof entryText === "string"
            && entryText.length > 0
            && entryText.startsWith(root.sectionPrefix)
        readonly property bool isDisabledEntry: typeof entryText === "string"
            && entryText.length > root.disabledSuffix.length
            && entryText.endsWith(root.disabledSuffix)

        width: root.popup.width
        height: Theme.controlHeightSM - 2
        // Basic ItemDelegate carries a control-level padding: 12, which in a
        // 26px row shrank the custom contentItem to a 2px strip inset 12px
        // down — popup text rendered pinned to the bottom half of every row.
        // Zero it all: the chip/label margins below are authored against the
        // full row rect (upstream wxExtensions chip rows).
        padding: 0
        topPadding: 0
        bottomPadding: 0
        leftPadding: 0
        rightPadding: 0
        enabled: !isSection && !isDisabledEntry
        highlighted: root.highlightedIndex === index
        opacity: enabled ? 1.0 : (isSection ? 0.9 : 0.45)
        background: Rectangle {
            // ctl-11: upstream dropdown highlight is translucent accent, not a
            // solid fill (StateColor.cpp:50-51: checked item #BFE1DE = 25%
            // accent, hovered item #E5F0EE = 10%).
            color: !comboItem.enabled ? "transparent"
                 : comboItem.highlighted ? Theme.tint(Theme.accent, 0.25)
                 : comboItem.hovered ? Theme.tint(Theme.accent, 0.1)
                 : "transparent"
        }
        contentItem: Item {
            implicitWidth: comboItem.isSection
                ? entryLabel.implicitWidth
                : (entryChip.visible ? entryChip.width + entryLabel.implicitWidth + 6
                                     : entryLabel.implicitWidth)

            SwatchChip {
                id: entryChip
                visible: !comboItem.isSection && comboItem.entrySwatch !== ""
                chipColor: comboItem.entrySwatch
                chipText: comboItem.entrySwatchLabel
                x: Theme.spacingLG
                anchors.verticalCenter: parent.verticalCenter
            }

            Text {
                id: entryLabel
                objectName: "cxComboEntryLabel"
                anchors.left: entryChip.visible ? entryChip.right : parent.left
                anchors.leftMargin: entryChip.visible ? 6 : Theme.spacingLG
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: parent.bottom
                text: comboItem.entryText
                color: comboItem.isSection ? Theme.textMuted
                     : comboItem.enabled ? Theme.textPrimary
                     : Theme.textDisabled
                font.pixelSize: comboItem.isSection ? Theme.fontSizeXS : Theme.fontSizeMD
                font.bold: comboItem.isSection
                horizontalAlignment: comboItem.isSection ? Text.AlignHCenter : Text.AlignLeft
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter

                // Optical vertical centering — same probe/shift contract as
                // the closed combo's currentText above and CxCheckBox.qml.
                TextInkMetrics { id: entryInkProbe }

                readonly property var inkData: comboItem.entryText.length > 0
                    ? entryInkProbe.measure(entryLabel.font, comboItem.entryText) : null
                readonly property real inkShift: inkData
                    ? (inkData.lineHeight / 2 - inkData.lineAscent + inkData.inkAbove) : 0
                topPadding: inkShift > 0 ? 2 * inkShift : 0
                bottomPadding: inkShift < 0 ? -2 * inkShift : 0
            }
        }
    }
}
