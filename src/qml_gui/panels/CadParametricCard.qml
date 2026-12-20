import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Dialogs
import QtQuick.Layouts
import OWzx

// CadParametricCard.qml -- Interactive parametric CAD (build123d B-Rep) control
// card embedded in ChatSidebar. Binds to Backend.cadParametricService and
// Backend.editorViewModel.selectedSourceObjectIndex so users can tweak AI-generated
// dimensions locally (zero LLM tokens), inspect 4 rendered views, and export STEP.
Rectangle {
    id: root
    objectName: "cadParametricCard"

    readonly property var cadService: Backend ? Backend.cadParametricService : null
    readonly property var editorVm: Backend ? Backend.editorViewModel : null
    readonly property int selectedIndex: editorVm ? Number(editorVm.selectedSourceObjectIndex) : -1
    readonly property bool isBusy: cadService ? Boolean(cadService.busy) : false
    readonly property string serviceError: cadService ? String(cadService.lastError || "") : ""

    property bool expanded: true
    property bool showQuadViews: false
    property string exportStatusText: ""
    property var pendingEdit: null

    // A session belongs to one view of a record. A restore can reuse even
    // the same CAD id and revision. Stamp the controls as well as the timer
    // so a focus-out or release from a retired delegate cannot start an edit.
    property var editSession: ({ generation: 0, record: {}, fields: [] })
    readonly property var recordInfo: editSession.record
    readonly property string cadId: String(recordInfo.cadId || "")
    readonly property string modelName: String(recordInfo.name || "")
    readonly property int revision: Number(recordInfo.revision || 1)
    readonly property bool hasStep: Boolean(recordInfo.hasStep)
    readonly property var paramSchema: recordInfo.paramSchema || []
    readonly property var quadViews: recordInfo.quadViews || []
    readonly property var geometryInfo: recordInfo.geometry || ({})
    readonly property bool isWatertight: Boolean(geometryInfo.watertight)
    readonly property bool fitsBed: Boolean(geometryInfo.fitsBed)
    readonly property string dimensionsText: {
        const sz = geometryInfo.sizeMm
        if (!sz)
            return ""
        const x = Number(sz.x !== undefined ? sz.x : (Array.isArray(sz) ? sz[0] : 0))
        const y = Number(sz.y !== undefined ? sz.y : (Array.isArray(sz) ? sz[1] : 0))
        const z = Number(sz.z !== undefined ? sz.z : (Array.isArray(sz) ? sz[2] : 0))
        if (x <= 0 && y <= 0 && z <= 0)
            return ""
        return x.toFixed(1) + " × " + y.toFixed(1) + " × " + z.toFixed(1) + " mm"
    }
    readonly property bool hasActiveRecord: cadId.length > 0

    visible: hasActiveRecord
    implicitHeight: visible ? cardLayout.implicitHeight + Theme.spacingMD * 2 : 0
    radius: Theme.radiusMD
    color: Theme.bgCard
    border.width: 1
    border.color: root.isBusy ? Theme.accent : Theme.borderSubtle

    Component.onCompleted: refreshRecord()
    onSelectedIndexChanged: refreshRecord()

    function refreshRecord() {
        root.discardPendingEdit()
        const record = root.cadService && root.cadService.recordCount > 0
                       ? root.cadService.activeRecordInfo(root.selectedIndex) : {}
        const generation = (root.editSession?.generation ?? 0) + 1
        const fields = (record.paramSchema || []).map(field => ({ field, generation }))
        root.editSession = { generation, record, fields }
    }

    function discardPendingEdit() {
        if (!root.pendingEdit)
            return
        debounceTimer.stop()
        root.pendingEdit = null
        cancellationNotice.restart()
    }

    function queueParamUpdate(generation, paramName, newValue) {
        if (generation !== root.editSession.generation || !root.hasActiveRecord || root.isBusy)
            return
        cancellationNotice.stop()
        const previous = root.pendingEdit
        const next = previous ? Object.assign({}, previous.overrides) : {}
        next[paramName] = newValue
        root.pendingEdit = { generation, cadId: root.cadId, overrides: next }
        debounceTimer.restart()
    }

    Timer {
        id: cancellationNotice
        interval: 3000
    }

    Timer {
        id: debounceTimer
        interval: 180
        repeat: false
        onTriggered: {
            const edit = root.pendingEdit
            root.pendingEdit = null
            if (edit && edit.generation === root.editSession.generation && root.cadService)
                root.cadService.requestAsyncParamUpdate(edit.cadId, edit.overrides)
        }
    }

    Connections {
        target: root.cadService
        function onRecordsChanged() { root.refreshRecord() }
        function onBusyChanged() {
            if (root.pendingEdit && root.cadService.busy)
                root.refreshRecord()
        }
        function onRecordUpdated(cadId) {
            if (cadId === root.cadId)
                root.refreshRecord()
        }
        function onAsyncBuildFailed(cadId) {
            if (cadId === root.cadId)
                root.refreshRecord()
        }
    }

    Connections {
        target: root.editorVm
        function onSceneTopologyChanged() { root.refreshRecord() }
        function onCurrentPlateIndexChanged() { root.refreshRecord() }
    }

    FileDialog {
        id: exportStepDialog
        title: qsTr("导出精确 STEP 模型")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("STEP CAD 文件 (*.step *.stp)")]
        onAccepted: {
            if (!root.cadService || !root.hasActiveRecord)
                return
            const ok = root.cadService.exportStepToPath(root.cadId, String(selectedFile))
            root.exportStatusText = ok ? qsTr("已导出 STEP 文件") : qsTr("导出 STEP 失败")
        }
    }

    ColumnLayout {
        id: cardLayout
        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: Theme.spacingMD
        spacing: Theme.spacingSM

        // ── Header row ───────────────────────────────────────────────────────
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingSM

            Rectangle {
                implicitWidth: 8
                implicitHeight: 8
                radius: 4
                color: root.isBusy
                       ? Theme.statusWarning
                       : (root.isWatertight && root.fitsBed ? Theme.statusSuccess : Theme.statusWarning)
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 1

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingXS

                    Text {
                        Layout.fillWidth: true
                        text: root.modelName.length > 0 ? root.modelName : qsTr("参数化 CAD 模型")
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeMD
                        font.bold: true
                        elide: Text.ElideRight
                    }

                    Rectangle {
                        implicitWidth: revLabel.implicitWidth + 10
                        implicitHeight: 18
                        radius: Theme.radiusSM
                        color: Theme.bgInset
                        border.width: 1
                        border.color: Theme.borderSubtle

                        Text {
                            id: revLabel
                            anchors.centerIn: parent
                            text: "v" + root.revision
                            color: Theme.textSecondary
                            font.pixelSize: Theme.fontSizeXS
                            font.bold: true
                        }
                    }
                }

                Text {
                    Layout.fillWidth: true
                    text: {
                        if (root.isBusy)
                            return qsTr("正在本地重算 B-Rep 几何...")
                        if (cancellationNotice.running)
                            return qsTr("已取消未提交的参数修改")
                        let parts = []
                        if (root.dimensionsText.length > 0)
                            parts.push(root.dimensionsText)
                        parts.push(root.isWatertight ? qsTr("水密有效") : qsTr("需检查流形"))
                        if (!root.fitsBed)
                            parts.push(qsTr("超出热床"))
                        return parts.join(" · ")
                    }
                    color: (!root.isBusy && (!root.isWatertight || !root.fitsBed))
                           ? Theme.statusWarning : Theme.textTertiary
                    font.pixelSize: Theme.fontSizeXS
                    elide: Text.ElideRight
                }
            }

            CxButton {
                objectName: "cadParametricToggleButton"
                text: root.expanded ? qsTr("收起") : qsTr("调参")
                cxStyle: CxButton.Style.Chip
                compact: true
                onClicked: root.expanded = !root.expanded
            }
        }

        // ── Inline error banner ──────────────────────────────────────────────
        Rectangle {
            visible: root.expanded && root.serviceError.length > 0
            Layout.fillWidth: true
            implicitHeight: errText.implicitHeight + Theme.spacingSM * 2
            radius: Theme.radiusSM
            color: Theme.bgErrorSubtle
            border.width: 1
            border.color: Theme.statusError

            Text {
                id: errText
                anchors.fill: parent
                anchors.margins: Theme.spacingSM
                text: root.serviceError
                color: Theme.statusError
                font.pixelSize: Theme.fontSizeXS
                wrapMode: Text.Wrap
            }
        }

        // ── Optional 4-view thumbnail strip ──────────────────────────────────
        GridLayout {
            visible: root.expanded && root.showQuadViews && root.quadViews.length > 0
            Layout.fillWidth: true
            columns: 2
            columnSpacing: Theme.spacingXS
            rowSpacing: Theme.spacingXS

            Repeater {
                model: root.quadViews
                delegate: Rectangle {
                    id: viewTile
                    required property var modelData
                    Layout.fillWidth: true
                    implicitHeight: 96
                    radius: Theme.radiusSM
                    color: Theme.bgInset
                    border.width: 1
                    border.color: Theme.borderSubtle
                    clip: true

                    Image {
                        anchors.fill: parent
                        anchors.margins: 2
                        source: String(viewTile.modelData.dataUri || "")
                        fillMode: Image.PreserveAspectFit
                        smooth: true
                        cache: false
                    }
                }
            }
        }

        // ── Dynamic PARAMS controls ──────────────────────────────────────────
        Flickable {
            visible: root.expanded && root.paramSchema.length > 0
            Layout.fillWidth: true
            implicitHeight: Math.min(200, paramsColumn.implicitHeight)
            contentHeight: paramsColumn.implicitHeight
            clip: true

            ColumnLayout {
                id: paramsColumn
                width: parent.width
                spacing: Theme.spacingSM

                Repeater {
                    model: root.editSession.fields
                    delegate: ColumnLayout {
                        id: paramItem
                        required property int index
                        required property var modelData

                        readonly property var field: modelData.field
                        readonly property string pName: String(field.name || "")
                        readonly property string pLabel: String(field.label || pName)
                        readonly property string pType: String(field.type || "number")
                        readonly property string pUnit: String(field.unit || "")
                        readonly property real pMin: field.min !== undefined ? Number(field.min) : 0.1
                        readonly property real pMax: field.max !== undefined ? Number(field.max) : Math.max(pMin + 10, Number(field.value || 10) * 2)
                        readonly property real pStep: field.step !== undefined && Number(field.step) > 0
                                                      ? Number(field.step)
                                                      : (pType === "integer" ? 1.0 : Math.max(0.1, (pMax - pMin) / 100.0))

                        Layout.fillWidth: true
                        spacing: 2

                        // Numeric / integer slider row
                        RowLayout {
                            visible: paramItem.pType === "number" || paramItem.pType === "integer"
                            Layout.fillWidth: true
                            spacing: Theme.spacingSM

                            Text {
                                Layout.fillWidth: true
                                text: paramItem.pLabel
                                color: Theme.textSecondary
                                font.pixelSize: Theme.fontSizeSM
                                elide: Text.ElideRight
                            }

                            Text {
                                text: {
                                    const v = paramSlider.value
                                    const fmt = paramItem.pType === "integer" ? Math.round(v).toString() : v.toFixed(1)
                                    return paramItem.pUnit.length > 0 ? (fmt + " " + paramItem.pUnit) : fmt
                                }
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontSizeSM
                                font.bold: true
                            }
                        }

                        CxSlider {
                            id: paramSlider
                            objectName: "cadParamSlider_" + paramItem.pName
                            visible: paramItem.pType === "number" || paramItem.pType === "integer"
                            Layout.fillWidth: true
                            from: paramItem.pMin
                            to: paramItem.pMax
                            stepSize: paramItem.pStep
                            value: Number(paramItem.field.value ?? paramItem.pMin)
                            enabled: !root.isBusy
                            onMoved: {
                                const outVal = paramItem.pType === "integer"
                                               ? Math.round(value)
                                               : Math.round(value * 1000) / 1000
                                root.queueParamUpdate(paramItem.modelData.generation, paramItem.pName, outVal)
                            }
                        }

                        // Boolean toggle row
                        RowLayout {
                            visible: paramItem.pType === "boolean"
                            Layout.fillWidth: true
                            spacing: Theme.spacingSM

                            Text {
                                Layout.fillWidth: true
                                text: paramItem.pLabel
                                color: Theme.textSecondary
                                font.pixelSize: Theme.fontSizeSM
                                elide: Text.ElideRight
                            }

                            CxSwitch {
                                objectName: "cadParamSwitch_" + paramItem.pName
                                checked: Boolean(paramItem.field.value)
                                enabled: !root.isBusy
                                onToggled: root.queueParamUpdate(paramItem.modelData.generation, paramItem.pName, checked)
                            }
                        }

                        // String field row
                        RowLayout {
                            visible: paramItem.pType === "string"
                            Layout.fillWidth: true
                            spacing: Theme.spacingSM

                            Text {
                                Layout.preferredWidth: 92
                                text: paramItem.pLabel
                                color: Theme.textSecondary
                                font.pixelSize: Theme.fontSizeSM
                                elide: Text.ElideRight
                            }

                            CxTextField {
                                objectName: "cadParamText_" + paramItem.pName
                                Layout.fillWidth: true
                                text: String(paramItem.field.value || "")
                                enabled: !root.isBusy
                                property bool edited: false
                                onTextEdited: edited = true
                                onEditingFinished: {
                                    if (edited)
                                        root.queueParamUpdate(paramItem.modelData.generation, paramItem.pName, text)
                                    edited = false
                                }
                            }
                        }
                    }
                }
            }
        }

        // ── Footer actions ───────────────────────────────────────────────────
        Flow {
            visible: root.expanded
            Layout.fillWidth: true
            spacing: Theme.spacingXS

            CxButton {
                objectName: "cadQuadViewToggleButton"
                visible: root.quadViews.length > 0
                text: root.showQuadViews ? qsTr("隐藏四视图") : qsTr("四视图自检")
                cxStyle: CxButton.Style.Chip
                compact: true
                onClicked: root.showQuadViews = !root.showQuadViews
            }

            CxButton {
                objectName: "cadReplayTimelineButton"
                visible: Boolean(root.recordInfo.buildSteps && root.recordInfo.buildSteps.length > 1)
                text: qsTr("▶ 重播过程")
                cxStyle: CxButton.Style.Chip
                compact: true
                enabled: !root.isBusy
                onClicked: if (root.cadService) root.cadService.startTimelineReplay(root.cadId, true)
            }

            CxButton {
                objectName: "cadResetParamsButton"
                text: qsTr("重置")
                cxStyle: CxButton.Style.Chip
                compact: true
                enabled: !root.isBusy && root.paramSchema.length > 0
                onClicked: {
                    root.discardPendingEdit()
                    root.cadService.resetParamsToInitial(root.cadId)
                }
            }

            CxButton {
                objectName: "cadExportStepButton"
                text: qsTr("导出 STEP")
                cxStyle: CxButton.Style.Secondary
                compact: true
                enabled: root.hasStep && !root.isBusy
                onClicked: {
                    root.exportStatusText = ""
                    exportStepDialog.open()
                }
            }
        }

        Text {
            visible: root.expanded && root.exportStatusText.length > 0
            Layout.fillWidth: true
            text: root.exportStatusText
            color: Theme.textTertiary
            font.pixelSize: Theme.fontSizeXS
            elide: Text.ElideRight
        }
    }
}
