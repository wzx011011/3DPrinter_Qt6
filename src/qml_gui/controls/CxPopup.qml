import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import OWzx

Popup {
    id: root

    property int popupRadius: Theme.radiusLG

    background: Rectangle {
        color: Theme.bgElevated
        border.color: Theme.borderDefault
        border.width: 1
        radius: root.popupRadius
    }

    Overlay.modal: Rectangle {
        color: Theme.overlayDim
    }
    Overlay.modeless: null
}
