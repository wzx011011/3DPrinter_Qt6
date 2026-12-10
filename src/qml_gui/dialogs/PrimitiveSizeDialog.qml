import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// ─────────────────────────────────────────────────────────────────────────────
// PrimitiveSizeDialog.qml — asks for the dimensions of a primitive shape, in
// mm, before it is generated (upstream PrimitiveSizeDialog, applied through
// ObjectList::primitive_size, GUI_ObjectList.cpp:2543-2568).
//
// Pure presentation: the field rows come from
// EditorViewModel::primitiveSizeFields (bed defaults overlaid by the saved
// size), the uniform-scale ratio math is
// EditorViewModel::computeUniformScaledPrimitiveSize, and OK persists
// through savePrimitiveSizeDefault / setPrimitiveSizeDialogEnabled and
// performs the undoable add through addPrimitive/addPrimitiveToPlate.
// Cancel closes without touching the model, so it leaves no undo entry.
// ─────────────────────────────────────────────────────────────────────────────

CxDialog {
    id: root

    required property var editorVm
    /// Canonical primitive type (OWzx::Primitives::Type 0..5).
    property int primitiveType: 0
    /// In-object volume type (0..4); -1 = add a whole object on the context
    /// plate (upstream ModelVolumeType::INVALID -> load_shape_object).
    property int volumeType: -1
    /// Locale-free English display name of the primitive for the title.
    readonly property string primitiveName: ["Cube", "Sphere", "Cylinder", "Cone", "Torus", "Disc"][root.primitiveType] || ""

    // One {labelId, value} row per field, kept as text for the inputs.
    property var _rows: []
    // Locale-free label ids captured at open (presentation maps them to
    // translated labels; core stays qsTr-free).
    property var _labelIds: []
    // Live input fields in ROW order (registered by the delegates; a plain
    // contentItem walk does not guarantee row order).
    property var _inputs: []
    function registerInput(row, input) {
        const next = root._inputs.slice()
        next[row] = input
        root._inputs = next
    }
    function unregisterInput(row, input) {
        if (root._inputs[row] === input) {
            const next = root._inputs.slice()
            next[row] = null
            root._inputs = next
        }
    }
    // Last valid numeric value per field (upstream m_last_values).
    property var _lastValid: []

    objectName: "primitiveSizeDialog"
    modal: true
    dialogTitle: root.primitiveTitle(root.primitiveName)
    width: 360
    height: Math.min(560, 150 + root._rows.length * 56 + 128)
    padding: 0

    function primitiveTitle(name) {
        // Upstream titles the dialog with the localized type name.
        if (name === "Cube") return qsTr("立方体")
        if (name === "Sphere") return qsTr("球体")
        if (name === "Cylinder") return qsTr("圆柱体")
        if (name === "Cone") return qsTr("圆锥体")
        if (name === "Torus") return qsTr("圆环体")
        if (name === "Disc") return qsTr("圆盘")
        return name
    }

    function labelFor(labelId) {
        if (labelId === "X") return qsTr("X")
        if (labelId === "Y") return qsTr("Y")
        if (labelId === "Z") return qsTr("Z")
        if (labelId === "Diameter") return qsTr("直径")
        if (labelId === "Height") return qsTr("高度")
        if (labelId === "Inner diameter") return qsTr("内径")
        if (labelId === "Tube diameter") return qsTr("管径")
        return labelId
    }

    // TextField text -> number, accepting either decimal separator (upstream
    // parse_input). false when not a finite positive number.
    function parseField(text) {
        const normalized = String(text).trim().replace(",", ".")
        if (normalized.length === 0)
            return { ok: false, value: 0.0 }
        const value = Number(normalized)
        if (!isFinite(value) || value <= 0)
            return { ok: false, value: 0.0 }
        return { ok: true, value: value }
    }

    function formatField(value) {
        // Two decimals like upstream double_to_string(..., 2).
        return Number(value).toFixed(2)
    }

    function seedFields() {
        if (!root.editorVm)
            return
        const rows = root.editorVm.primitiveSizeFields(root.primitiveType)
        const labels = []
        const texts = []
        const valid = []
        for (let i = 0; i < rows.length; ++i) {
            labels.push(rows[i].labelId)
            texts.push(root.formatField(rows[i].value))
            valid.push(rows[i].value)
        }
        root._labelIds = labels
        root._rows = texts
        root._lastValid = valid
        // Direct text writes: fields edited in a previous confirmation have
        // broken their declarative text bindings, so _rows alone would not
        // re-seed them for this open.
        const inputs = root.fieldInputs()
        for (let i = 0; i < texts.length && i < inputs.length; ++i)
            inputs[i].text = texts[i]
    }

    function onFieldEdited(changedIndex, text) {
        // Upstream PrimitiveSizeDialog::on_input_changed: the ratio baseline
        // is the PREVIOUS last-valid value of the edited field -- compute the
        // uniform-scale result BEFORE adopting the new value, otherwise the
        // ratio degenerates to newValue/newValue = 1 (a no-op).
        const parsed = root.parseField(text)
        if (!parsed.ok)
            return
        if (uniformScale.checked) {
            const scaled = root.editorVm
                ? root.editorVm.computeUniformScaledPrimitiveSize(changedIndex, parsed.value, root._lastValid)
                : []
            const nextValid = []
            // Sibling fields get direct text writes (a user-edited field has
            // already broken its declarative text binding, so a _rows
            // reassignment would not refresh it); the row-ordered input list
            // keeps walk position == row index, so the currently edited field
            // keeps the user's raw text and cursor.
            const inputs = root.fieldInputs()
            for (let i = 0; i < scaled.length; ++i) {
                nextValid.push(scaled[i])
                if (i !== changedIndex && i < inputs.length)
                    inputs[i].text = root.formatField(scaled[i])
            }
            root._lastValid = nextValid
        } else {
            // Non-uniform path: track the last valid value of the edited
            // field only (upstream on_input_changed tail).
            const nextValid = root._lastValid.slice()
            nextValid[changedIndex] = parsed.value
            root._lastValid = nextValid
        }
    }

    // The live input fields in ROW order (the typed text lives in the
    // TextFields; _rows only mirrors the seeded/uniform-scaled state).
    function fieldInputs() {
        const out = []
        for (let i = 0; i < root._inputs.length; ++i) {
            if (root._inputs[i])
                out.push(root._inputs[i])
        }
        return out
    }

    function commit() {
        // Upstream read_values: every input must parse to a finite positive
        // number; otherwise the dialog stays open.
        const values = []
        const inputs = root.fieldInputs()
        for (let i = 0; i < inputs.length; ++i) {
            const parsed = root.parseField(inputs[i].text)
            if (!parsed.ok)
                return
            values.push(parsed.value)
        }
        if (root.editorVm) {
            if (saveDefault.checked)
                root.editorVm.savePrimitiveSizeDefault(root.primitiveType, values)
            if (dontShow.checked)
                root.editorVm.setPrimitiveSizeDialogEnabled(false)
            // Whole-object adds target the current plate (upstream
            // load_shape_object places on the active plate; the context-menu
            // flow has already switched the current plate before opening).
            if (root.volumeType < 0)
                root.editorVm.addPrimitiveToPlate(root.primitiveType, values, true)
            else
                root.editorVm.addPrimitive(root.editorVm.selectedObjectIndex,
                                           root.primitiveType, root.volumeType, values, true)
        }
        root.accept()
    }

    onOpened: {
        // Upstream builds the dialog fresh per creation; this instance is
        // reused, so every checkbox resets per open (no stale carry-over
        // from the prior confirmation).
        root.seedFields()
        uniformScale.checked = false
        saveDefault.checked = false
        dontShow.checked = false
    }

    contentItem: ColumnLayout {
        width: root.width - 32
        spacing: Theme.spacingMD

        Repeater {
            model: root._rows.length

            delegate: RowLayout {
                id: fieldRow
                required property int index

                spacing: Theme.spacingMD
                Layout.fillWidth: true

                Text {
                    text: root.labelFor(root._labelIds[fieldRow.index] || "")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeMD
                    Layout.preferredWidth: 120
                }

                CxTextField {
                    id: fieldInput
                    Layout.fillWidth: true
                    text: root._rows[fieldRow.index] !== undefined ? root._rows[fieldRow.index] : ""
                    onTextEdited: root.onFieldEdited(fieldRow.index, text)
                    onAccepted: root.commit()
                    Component.onCompleted: root.registerInput(fieldRow.index, fieldInput)
                    Component.onDestruction: root.unregisterInput(fieldRow.index, fieldInput)
                }

                    Text {
                    text: qsTr("mm")
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeSM
                }
            }
        }

        CxCheckBox {
            id: uniformScale
            visible: root._rows.length > 1
            text: qsTr("Uniform scale")
        }

        CxCheckBox {
            id: saveDefault
            text: qsTr("Save these settings as default")
        }

        CxCheckBox {
            id: dontShow
            text: qsTr("Don't show again")
        }

        Item { Layout.fillHeight: true }

        RowLayout {
            Layout.fillWidth: true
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
                onClicked: root.commit()
            }
        }
    }
}
