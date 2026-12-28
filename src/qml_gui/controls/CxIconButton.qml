import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import OWzx

// Enhanced icon button with animation feedback (aligns with upstream GLToolbar button states)
// Supports: Normal, Hover, Pressed, Disabled, Selected/Active states
// Animations: color transitions, press scale, active glow, smooth opacity
ToolButton {
    id: root

    enum Style { Surface, Ghost, Chrome, ChromeDanger }

    property int cxStyle: CxIconButton.Style.Surface
    property url iconSource: ""
    property string toolTipText: ""
    Accessible.name: root.toolTipText.length > 0 ? root.toolTipText : root.text
    property bool selected: false
    property int buttonSize: Theme.iconButtonSizeMD
    property int iconSize: 16
    // 2026-10-26 pixel audit: the floating top strip renders bare icons
    // (upstream draws per-button boxes only on the right gizmo rail and on
    // hover/selection) — opt out of the persistent Ghost box.
    property bool bareBorder: false

    implicitWidth: buttonSize
    implicitHeight: buttonSize
    flat: true
    hoverEnabled: true

    // Press scale animation (对齐上游 GLToolbar press feedback)
    scale: _pressScale
    property real _pressScale: 1.0
    Behavior on _pressScale { NumberAnimation { duration: Theme.motionFast; easing.type: Theme.easingStandard } }

    onPressedChanged: _pressScale = pressed ? 0.92 : 1.0

    background: Rectangle {
        id: bgRect
        radius: Math.round(root.height / 4)
        scale: root.down ? 0.96 : 1.0
        Behavior on scale { NumberAnimation { duration: Theme.motionFast; easing.type: Theme.easingStandard } }

        color: {
            if (!root.enabled)
                // U09 (G3): disabled Ghost/Chrome/ChromeDanger buttons must not
                // render as filled opaque boxes on the dark titlebar or canvas --
                // only their icon dims.
                return (root.cxStyle === CxIconButton.Style.Ghost
                        || root.cxStyle === CxIconButton.Style.Chrome
                        || root.cxStyle === CxIconButton.Style.ChromeDanger)
                    ? "transparent" : Theme.bgPanel
            // U09 (G5): the selected check must precede the style branches --
            // the Ghost return below made the selected legs unreachable.
            if (root.selected)
                // Solid accent capsule (ref solid green #17cc5f family, R1
                // accent #18c75e); pressed keeps the DS-02
                // Theme.accentSubtlePressed token.
                return root.down ? Theme.accentSubtlePressed : Theme.accent
            if (root.cxStyle === CxIconButton.Style.ChromeDanger)
                return root.down ? Theme.chromeDangerPressed : (root.hovered ? Theme.chromeDangerHover : "transparent")
            if (root.cxStyle === CxIconButton.Style.Chrome)
                return root.down ? Theme.chromePressed : (root.hovered ? Theme.chromeHover : "transparent")
            if (root.cxStyle === CxIconButton.Style.Ghost)
                return root.down ? Theme.bgPressed : (root.hovered ? Theme.bgHover : "transparent")
            return root.down ? Theme.bgPressed : (root.hovered ? Theme.bgHover : Theme.bgPanel)
        }
        Behavior on color { ColorAnimation { duration: Theme.motionFast; easing.type: Theme.easingStandard } }

        border.width: root.activeFocus ? 2
                    : root.cxStyle === CxIconButton.Style.ChromeDanger ? 0 : 1
        border.color: {
            // Phase 170 (P0-2): keyboard focus ring — shared borderFocus,
            // same contract as CxButton/CxTextField.
            if (root.activeFocus) return Theme.borderFocus
            if (!root.enabled)
                // U09 (G3): disabled Ghost/Chrome keep no box at all.
                return (root.cxStyle === CxIconButton.Style.Ghost
                        || root.cxStyle === CxIconButton.Style.Chrome
                        || root.cxStyle === CxIconButton.Style.ChromeDanger)
                    ? "transparent" : Theme.borderSubtle
            if (root.selected)
                // U09 (G5): selected border follows the accent capsule.
                return Theme.accent
            if (root.cxStyle === CxIconButton.Style.Chrome)
                return root.hovered ? Theme.chromeBorder : "transparent"
            if (root.cxStyle === CxIconButton.Style.Ghost) {
                // U09 (G3): enabled Ghost carries a persistent 1px rounded
                // box (ref ≈#464749) — unless the host opts out (top strip,
                // bareBorder) or is hovered (strengthens to borderDefault).
                if (!root.bareBorder || root.hovered)
                    return root.hovered ? Theme.borderDefault : Theme.borderSubtle
                return "transparent"
            }
            return Theme.borderSubtle
        }
        Behavior on border.color { ColorAnimation { duration: Theme.motionFast; easing.type: Theme.easingStandard } }

        opacity: root.enabled ? 1.0 : 0.45
        Behavior on opacity { NumberAnimation { duration: Theme.motionFast } }

        // U09 (G5): the former low-opacity accent glow overlay is gone --
        // the selected state is now the solid accent capsule itself.
    }

    contentItem: Item {
        Image {
            anchors.centerIn: parent
            width: root.iconSize
            height: root.iconSize
            source: root.iconSource
            fillMode: Image.PreserveAspectFit
            smooth: true
            opacity: root.enabled ? 1.0 : 0.35
            Behavior on opacity { NumberAnimation { duration: Theme.motionFast } }
        }
    }

    ToolTip.visible: root.hovered && root.toolTipText.length > 0
    ToolTip.text: root.toolTipText
    ToolTip.delay: 400
}
