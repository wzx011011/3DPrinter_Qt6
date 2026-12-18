import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import OWzx

TextField {
    id: root

    implicitHeight: Theme.controlHeightSM
    leftPadding: Theme.spacingMD
    rightPadding: Theme.spacingMD
    font.pixelSize: Theme.fontSizeMD
    color: Theme.textPrimary
    selectionColor: Theme.selectionColor
    selectedTextColor: Theme.selectionText
    placeholderTextColor: Theme.textDisabled

    // Optical vertical centering (single-line control audit, same probe as
    // CxCheckBox.qml): Basic TextField centers its TextInput contentItem with
    // symmetric 6/6 padding, so the geometry is already centered — but the
    // rendered CJK ink still rides ~1.9px above the line-box center on macOS
    // HarmonyOS Sans SC. One-sided top/bottom padding shifts the AlignVCenter
    // region by half the added amount; implicitHeight is pinned above, so the
    // padding never resizes the field. The binding reads only font + text /
    // placeholder layout outputs (never geometry), so there is no loop.
    // Empty text AND placeholder (e.g. a focused empty field) measure to
    // zeros and keep the plain symmetric padding.
    TextInkMetrics { id: inkProbe }

    readonly property string inkSource: text.length > 0 ? text : placeholderText
    readonly property var inkData: inkSource.length > 0
        ? inkProbe.measure(root.font, inkSource) : null
    readonly property real inkShift: inkData
        ? (inkData.lineHeight / 2 - inkData.lineAscent + inkData.inkAbove) : 0
    topPadding: inkShift > 0 ? 2 * inkShift : 0
    bottomPadding: inkShift < 0 ? -2 * inkShift : 0

    background: Rectangle {
        radius: Theme.radiusSM
        // ctl-12: flat base, same color as the hosting panel (upstream input
        // background maps to the window base in dark mode; no raised step).
        color: {
            if (!root.enabled) return Theme.bgPanel
            if (root.activeFocus) {
                // ctl-10: focused field picks up a ~10% accent tint over the
                // panel base (upstream ComboBox.cpp:54-59 focused #E5F0EE
                // semantics, adapted to the OWzx accent).
                const a = Theme.accent
                const b = Theme.bgPanel
                return Theme.blend(b, a, 0.1)
            }
            return Theme.bgPanel
        }
        border.color: {
            if (!root.enabled) return Theme.borderSubtle
            if (root.activeFocus) return Theme.borderFocus
            // ctl-10: hover border turns accent (upstream TextInput.cpp:33-35
            // Normal #DBDBDB -> Hovered teal); OWzx accent dark tier per the
            // adjudicated value.
            if (root.hovered) return Theme.accentDark
            return Theme.borderDefault
        }
        border.width: 1
        Behavior on color { ColorAnimation { duration: Theme.motionFast; easing.type: Theme.easingStandard } }
        Behavior on border.color { ColorAnimation { duration: Theme.motionFast; easing.type: Theme.easingStandard } }
        opacity: root.enabled ? 1.0 : 0.45
    }
}
