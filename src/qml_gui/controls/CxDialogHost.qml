import QtQuick
pragma ComponentBehavior: Bound
import OWzx

// CxDialogHost — on-demand lazy construction host for the shell's dialogs.
//
// STARTUP-DEFER stage 2: the ~30 shell dialogs stay unconstructed until their
// first open()/invoke() call (~490ms saved on engine->load). The host keeps
// the dialog's id and API surface: `dlg.open()` synchronously sets `active =
// true` (inline sourceComponent Loaders build synchronously) and opens, so
// every call site — including deep links and ConfigWizard — works on demand.
Loader {
    id: root

    /// Optional preload gate (defaults to false in main.qml for pure on-demand
    /// construction; open()/invoke() force synchronous instantiation directly).
    required property bool deferredGate

    active: root.deferredGate

    function open()
    {
        root.active = true
        if (root.item) {
            Backend.applyIsolatedDialogFolder(root.item)
            root.item.open()
        }
    }

    /// Non-modal dialogs (SettingsDialog) surface via present() — it
    /// un-minimizes, raises and re-activates a background window, so a
    /// repeated open always brings the dialog to the front (visible=true
    /// alone is a no-op on an already-visible window). Falls back to
    /// show()/open() for hosts whose dialog predates present().
    function show()
    {
        root.active = true
        if (root.item && typeof root.item.present === "function")
            root.item.present()
        else if (root.item && typeof root.item.show === "function")
            root.item.show()
        else if (root.item)
            root.item.open()
    }

    function close()
    {
        if (root.item)
            root.item.close()
    }

    /// Property write that forces construction first (dialogs configured
    /// before being shown, e.g. EditGCodeDialog's title/key/body).
    function setProp(name, value)
    {
        root.active = true
        if (root.item)
            root.item[name] = value
    }

    /// Method call that forces construction first (FileArchiveDialog.openFor).
    function invoke(method)
    {
        root.active = true
        if (root.item) {
            var args = Array.prototype.slice.call(arguments, 1)
            root.item[method].apply(root.item, args)
        }
    }
}
