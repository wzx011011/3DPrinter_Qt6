pragma ComponentBehavior: Bound
import QtQuick
import OWzx

// Keep the controls and platform colour dialog off the Prepare startup path.
CxDialogHost {
    id: host
    required property var configVm
    required property var editorVm
    signal slotCommitted(int slot)
    deferredGate: false
    function openFor(slot) { invoke("openFor", slot) }
    function decompose(slot) { invoke("decompose", slot) }
    function forObj(row, color) { invoke("forObj", row, color) }
    sourceComponent: MixedFilamentDialog {
        configVm: host.configVm
        editorVm: host.editorVm
        onSlotCommitted: slot => host.slotCommitted(slot)
    }
}
