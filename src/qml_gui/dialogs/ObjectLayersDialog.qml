import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Layouts
import OWzx

// GUI_ObjectLayers.cpp edits bounds inline. The editor commits each change
// as one operation on the model's ordered range map (GUI_ObjectList.cpp).
CxDialog {
    id: root
    modal: false
    dialogTitle: qsTr("层高范围")
    width: 520
    height: 420

    property var editorVm: null
    property int objectIndex: -1

    // Slic3r::EPSILON (libslic3r.h:52) — the EPSILON the upstream row editors
    // compare against (GUI_ObjectLayers.cpp:90/:120).
    readonly property real layerEpsilon: 1e-4

    onOpened: refreshModel()
    // ⑥ upstream update_layers_list rebuilds the panel for every selection
    // change (GUI_ObjectLayers.cpp:226-257); objectIndex tracks
    // editorVm.selectedObjectIndex in PreparePage.qml:164.
    onObjectIndexChanged: refreshModel()

    // Upstream Field.cpp:47 double_to_string(4) with trailing zeroes stripped.
    function formatZ(v) {
        var s = v.toFixed(4)
        if (s.indexOf(".") >= 0)
            s = s.replace(/0+$/, "").replace(/\.$/, "")
        return s
    }

    function refreshModel() {
        rangeModel.clear()
        clearHint()
        if (!root.editorVm || root.objectIndex < 0) return
        const rows = root.editorVm.layerRangeBounds(root.objectIndex)
        for (let i = 0; i < rows.length; ++i)
            rangeModel.append({rangeIndex: i, minZ: rows[i].minZ, maxZ: rows[i].maxZ})
    }

    Connections {
        target: root.editorVm
        function onLayerRangesRestored() { if (root.visible) root.refreshModel() }
    }

    // Inline error hint (upstream shows _L("Invalid numeric.") as a modal
    // error, GUI_ObjectLayers.cpp:453; rendered inline here per the fork's
    // dialog conventions).
    function showHint(msg) {
        formHint.text = msg
        hintTimer.restart()
    }
    function clearHint() {
        formHint.text = ""
        hintTimer.stop()
    }
    Timer { id: hintTimer; interval: 4000; onTriggered: formHint.text = "" }

    // Upstream LayerRangeEditor::get_value (GUI_ObjectLayers.cpp:347-352):
    // unparseable or negative input is invalid. Returns NaN on rejection.
    function parseEditorValue(text) {
        const token = text.trim().replace(",", ".")
        const v = /^(?:[0-9]+(?:[.][0-9]*)?|[.][0-9]+)$/.test(token) ? Number(token) : NaN
        if (!Number.isFinite(v) || v < 0.0) {
            showHint(qsTr("Invalid numeric."))
            return NaN
        }
        return v
    }

    // Upstream min-Z editor commit (GUI_ObjectLayers.cpp:88-103): same-value
    // rejected; a min at/above the old max clamps the new max to min + 0.5.
    function commitMinZ(rangeIndex, oldMin, oldMax, editor) {
        var v = parseEditorValue(editor.text)
        if (Number.isNaN(v)) { editor.text = formatZ(oldMin); return }
        if (Math.abs(v - oldMin) < layerEpsilon) { editor.text = formatZ(oldMin); return }
        var newMax = v < oldMax ? oldMax : v + 0.5
        applyRangeEdit(rangeIndex, v, newMax, editor, oldMin)
    }

    // Upstream max-Z editor commit (GUI_ObjectLayers.cpp:118-130): same-value
    // and min > max rejected.
    function commitMaxZ(rangeIndex, oldMin, oldMax, editor) {
        var v = parseEditorValue(editor.text)
        if (Number.isNaN(v)) { editor.text = formatZ(oldMax); return }
        if (Math.abs(v - oldMax) < layerEpsilon || oldMin > v) { editor.text = formatZ(oldMax); return }
        applyRangeEdit(rangeIndex, oldMin, v, editor, oldMax)
    }

    function applyRangeEdit(rangeIndex, newMin, newMax, editor, revertValue) {
        if (!root.editorVm || root.objectIndex < 0) return
        if (!root.editorVm.editObjectLayerRange(root.objectIndex, rangeIndex, newMin, newMax)) {
            editor.text = formatZ(revertValue)
            showHint(qsTr("修改失败：范围无效"))
            return
        }
        refreshModel()
    }

    function addRangeFromInputs() {
        clearHint()
        if (!root.editorVm || root.objectIndex < 0) return
        const minZ = parseEditorValue(newMinZ.text)
        const maxZ = parseEditorValue(newMaxZ.text)
        const explicitHeight = newLH.text.trim().length > 0
        const height = explicitHeight ? parseEditorValue(newLH.text) : undefined
        if (!Number.isFinite(minZ) || !Number.isFinite(maxZ) || (explicitHeight && !(height > 0))) {
            showHint(qsTr("Invalid numeric."))
            return
        }
        const added = explicitHeight
            ? root.editorVm.addObjectLayerRange(root.objectIndex, minZ, maxZ, height)
            : root.editorVm.addObjectLayerRange(root.objectIndex, minZ, maxZ)
        if (!added) {
            showHint(qsTr("添加失败：最小值需小于最大值"))
            return
        }
        newMinZ.text = ""
        newMaxZ.text = ""
        newLH.text = ""
        refreshModel()
    }

    ListModel { id: rangeModel }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.spacingXL
        spacing: Theme.spacingMD

        Text {
            Layout.fillWidth: true
            text: qsTr("为对象的不同高度设置不同层高（例如底部精细、上部加速）。")
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.WordWrap
        }

        Text {
            id: formHint
            Layout.fillWidth: true
            visible: text.length > 0
            color: Theme.statusError
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.WordWrap
        }

        // Existing ranges list
        ListView {
            id: rangeList
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            model: rangeModel
            interactive: true
            spacing: 0 // ④ R11: row 30, pitch 30

            Text {
                anchors.centerIn: parent
                visible: rangeList.count === 0
                text: qsTr("暂无层高范围（使用全局层高）")
                color: Theme.textMuted
                font.pixelSize: Theme.fontSizeSM
            }

            delegate: Rectangle {
                id: rangeRow
                required property int index
                required property int rangeIndex
                required property double minZ
                required property double maxZ

                width: rangeList.width
                height: 30 // ④ R11 row height
                color: index % 2 === 0 ? Theme.bgElevated : Theme.bgBase

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.spacingLG
                    anchors.rightMargin: Theme.spacingLG
                    spacing: Theme.spacingSM

                    Text {
                        text: qsTr("Height Range") // upstream _L("Height Range") GUI_ObjectLayers.cpp:81
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeSM
                    }
                    CxTextField {
                        id: minZField
                        Layout.preferredWidth: 119 // ⑤ R11 input 119×25
                        implicitHeight: 25
                        text: root.formatZ(rangeRow.minZ)
                        font.pixelSize: Theme.fontSizeSM
                        onEditingFinished: root.commitMinZ(rangeRow.rangeIndex, rangeRow.minZ, rangeRow.maxZ, minZField)
                    }
                    Text {
                        text: qsTr("to") // upstream _L("to") GUI_ObjectLayers.cpp:112
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeSM
                    }
                    CxTextField {
                        id: maxZField
                        Layout.preferredWidth: 119
                        implicitHeight: 25
                        text: root.formatZ(rangeRow.maxZ)
                        font.pixelSize: Theme.fontSizeSM
                        onEditingFinished: root.commitMaxZ(rangeRow.rangeIndex, rangeRow.minZ, rangeRow.maxZ, maxZField)
                    }
                    Text {
                        text: qsTr("mm") // upstream _L("mm") GUI_ObjectLayers.cpp:121
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeSM
                    }
                    CxIconButton {
                        buttonSize: 24
                        iconSize: 12
                        cxStyle: CxIconButton.Style.Ghost
                        toolTipText: qsTr("删除该范围")
                        Text {
                            anchors.centerIn: parent
                            text: "×"
                            color: Theme.statusError
                            font.pixelSize: Theme.fontSizeMD
                        }
                        onClicked: {
                            if (root.editorVm) {
                                root.editorVm.removeObjectLayerRange(root.objectIndex, rangeRow.rangeIndex)
                                root.refreshModel()
                            }
                        }
                    }
                    CxIconButton {
                        buttonSize: 24
                        iconSize: 12
                        cxStyle: CxIconButton.Style.Ghost
                        // BBS can_add_new_range_after_current only fails on the
                        // missing-object assert (GUI_ObjectList.cpp:4647-4668),
                        // so the insert is disabled only without an object.
                        enabled: root.editorVm !== null && root.objectIndex >= 0
                        toolTipText: enabled ? qsTr("Add height range") // upstream _L("Add height range") GUI_ObjectLayers.cpp:186
                                             : qsTr("未选中对象")
                        Text {
                            anchors.centerIn: parent
                            text: "+"
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeMD
                        }
                        onClicked: {
                            if (root.editorVm && root.objectIndex >= 0) {
                                if (root.editorVm.addObjectLayerRangeAfter(root.objectIndex, rangeRow.rangeIndex))
                                    root.refreshModel()
                                else
                                    root.showHint(qsTr("修改失败：范围无效"))
                            }
                        }
                    }
                }
            }
        }

        // Add new range row
        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: 50
            color: Theme.bgSurface
            radius: Theme.radiusSM

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: Theme.spacingLG
                anchors.rightMargin: Theme.spacingLG
                spacing: Theme.spacingSM

                CxTextField {
                    id: newMinZ
                    Layout.preferredWidth: 119 // ⑤ R11 input 119×25
                    implicitHeight: 25
                    font.pixelSize: Theme.fontSizeSM
                    placeholderText: qsTr("起 mm")
                }
                CxTextField {
                    id: newMaxZ
                    Layout.preferredWidth: 119
                    implicitHeight: 25
                    font.pixelSize: Theme.fontSizeSM
                    placeholderText: qsTr("止 mm")
                }
                CxTextField {
                    id: newLH
                    Layout.preferredWidth: 119
                    implicitHeight: 25
                    font.pixelSize: Theme.fontSizeSM
                    placeholderText: qsTr("层高 mm")
                }
                Item { Layout.fillWidth: true }
                CxButton {
                    text: qsTr("添加")
                    compact: true
                    cxStyle: CxButton.Style.Primary
                    enabled: newMinZ.text.length > 0 && newMaxZ.text.length > 0
                    onClicked: root.addRangeFromInputs()
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignRight
            spacing: Theme.spacingMD
            CxButton {
                text: qsTr("关闭")
                cxStyle: CxButton.Style.Secondary
                onClicked: root.reject()
            }
        }
    }
}
