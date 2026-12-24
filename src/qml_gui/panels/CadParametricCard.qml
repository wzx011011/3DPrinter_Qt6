import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Dialogs
import QtQuick.Layouts
import OWzx

// CadParametricCard.qml -- Interactive parametric CAD control card embedded in
// ChatSidebar. Binds to Backend.cadParametricService and
// Backend.editorViewModel.selectedSourceObjectIndex so users can tweak
// AI-generated dimensions locally (zero LLM tokens), inspect 4 rendered views,
// and export STEP.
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
    property int pressedSliderCount: 0
    readonly property bool anySliderPressed: pressedSliderCount > 0

    // Tracks a self-initiated slider/control recompute so its own commit
    // updates values in-place (keeping Repeater delegates, scroll position,
    // and any follow-up edits queued while busy) while any external change
    // (selection, undo/redo, rename, delete, reload, detach) still expires
    // pending edits and bumps the session generation.
    property string activeSelfBuildCadId: ""
    property string selfCommittedSerial: ""
    property var inFlightOverrides: ({})
    property bool inSelfCommitStack: false
    property int quadViewsRefreshTick: 0

    // A session belongs to one view of a record. A restore can reuse even
    // the same CAD id and revision. Stamp the controls as well as the timer
    // so a focus-out or release from a retired delegate cannot start an edit.
    // Keep `recordInfo` separate from `editSession` so in-place self-commits
    // update values/dimensions without re-evaluating Repeater's `model`.
    property var recordInfo: ({})
    property var editSession: ({ generation: 0, schemaKey: "", fields: [] })
    readonly property var recordParams: recordInfo.params || ({})
    readonly property string cadId: String(recordInfo.cadId || "")
    readonly property string modelName: String(recordInfo.name || "")
    readonly property int revision: Number(recordInfo.revision || 1)
    readonly property bool hasStep: Boolean(recordInfo.hasStep)
    readonly property bool hasQuadViews: Boolean(recordInfo.hasQuadViews) || Boolean(recordInfo.quadViews && recordInfo.quadViews.length > 0)
    readonly property var paramSchema: recordInfo.paramSchema || []
    readonly property var quadViews: {
        void root.quadViewsRefreshTick
        if (!root.showQuadViews || !root.hasActiveRecord || !root.cadService)
            return []
        return root.cadService.quadViewDataUris(root.cadId) || []
    }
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
    border.color: (root.isBusy || updateFlashNotice.running) ? Theme.accent : Theme.borderSubtle

    Component.onCompleted: refreshRecord()
    onSelectedIndexChanged: refreshRecord()

    function schemaSignature(record) {
        const id = String(record.cadId || "")
        const schema = record.paramSchema || []
        const parts = [id]
        for (let i = 0; i < schema.length; ++i) {
            const f = schema[i] || {}
            const kind = (f.type === "integer" || f.type === "number") ? "numeric" : String(f.type || "")
            parts.push(String(f.name || "") + "|" + kind)
        }
        return parts.join(";;")
    }

    function fetchActiveRecord() {
        return root.cadService && root.cadService.recordCount > 0
               ? root.cadService.activeRecordInfo(root.selectedIndex) : {}
    }

    function clearSelfCommitTracking() {
        root.activeSelfBuildCadId = ""
        root.selfCommittedSerial = ""
        root.inFlightOverrides = ({})
        root.inSelfCommitStack = false
    }

    function refreshRecord() {
        root.clearSelfCommitTracking()
        root.discardPendingEdit()
        const prevCadId = root.cadId
        const prevScrollY = paramsFlickable ? paramsFlickable.contentY : 0
        const record = root.fetchActiveRecord()
        const generation = (root.editSession?.generation ?? 0) + 1
        const nextSchemaKey = root.schemaSignature(record)
        const fields = (record.paramSchema || []).map(field => ({ field, generation }))
        root.pressedSliderCount = 0
        root.recordInfo = record
        root.editSession = { generation, schemaKey: nextSchemaKey, fields }
        root.quadViewsRefreshTick += 1
        if (paramsFlickable) {
            if (prevCadId.length > 0 && prevCadId === String(record.cadId || "")) {
                const maxY = Math.max(0, paramsFlickable.contentHeight - paramsFlickable.height)
                paramsFlickable.contentY = Math.min(prevScrollY, maxY)
            } else {
                paramsFlickable.contentY = 0
            }
        }
    }

    function applySelfCommitRecord() {
        const record = root.fetchActiveRecord()
        const nextCadId = String(record.cadId || "")
        const nextSchemaKey = root.schemaSignature(record)
        if (nextCadId !== root.cadId || nextSchemaKey !== root.editSession.schemaKey) {
            root.refreshRecord()
            return
        }
        root.selfCommittedSerial = String(record.editSerial || "")
        root.inSelfCommitStack = true
        Qt.callLater(function() { root.inSelfCommitStack = false })
        root.activeSelfBuildCadId = ""
        root.inFlightOverrides = ({})
        // Update recordInfo in-place without touching editSession/fields so
        // Repeater delegates and Flickable scroll position stay completely intact.
        root.recordInfo = record
        root.quadViewsRefreshTick += 1
        updateFlashNotice.restart()

        if (root.pendingEdit && root.pendingEdit.generation === root.editSession.generation
                && root.pendingEdit.cadId === root.cadId
                && !root.anySliderPressed && !root.isBusy) {
            debounceTimer.restart()
        }
    }

    function discardPendingEdit() {
        if (!root.pendingEdit)
            return
        debounceTimer.stop()
        root.pendingEdit = null
        cancellationNotice.restart()
    }

    function flushPendingEdit() {
        debounceTimer.stop()
        const edit = root.pendingEdit
        if (!edit)
            return
        if (edit.generation !== root.editSession.generation || edit.cadId !== root.cadId || !root.cadService) {
            root.pendingEdit = null
            return
        }
        if (root.anySliderPressed || root.isBusy)
            return
        root.pendingEdit = null
        root.activeSelfBuildCadId = edit.cadId
        root.inFlightOverrides = Object.assign({}, edit.overrides)
        root.cadService.requestAsyncParamUpdate(edit.cadId, edit.overrides)
    }

    function queueParamUpdate(generation, paramName, newValue, deferWhileDragging) {
        if (generation !== root.editSession.generation || !root.hasActiveRecord)
            return
        cancellationNotice.stop()
        const previous = root.pendingEdit
        const next = previous && previous.generation === generation
                     ? Object.assign({}, previous.overrides) : {}
        next[paramName] = newValue
        root.pendingEdit = { generation, cadId: root.cadId, overrides: next }
        if (deferWhileDragging) {
            debounceTimer.stop()
        } else if (!root.isBusy) {
            debounceTimer.restart()
        }
    }

    Timer {
        id: cancellationNotice
        interval: 3000
    }

    Timer {
        id: updateFlashNotice
        interval: 2200
    }

    Timer {
        id: debounceTimer
        interval: 180
        repeat: false
        onTriggered: root.flushPendingEdit()
    }

    Connections {
        target: root.cadService
        function onAsyncBuildCancelled(cadId) {
            if (cadId === root.activeSelfBuildCadId) {
                root.activeSelfBuildCadId = ""
                root.inFlightOverrides = ({})
            }
        }
        function onRecordsChanged() {
            if (root.inSelfCommitStack) {
                const latest = root.fetchActiveRecord()
                if (String(latest.cadId || "") === root.cadId
                        && String(latest.editSerial || "") === root.selfCommittedSerial)
                    return
            }
            root.refreshRecord()
        }
        function onBusyChanged() {
            if (!root.cadService)
                return
            if (!root.cadService.busy) {
                // busyChanged(false) is emitted before asyncBuildCompleted /
                // asyncBuildFailed / asyncBuildCancelled on the same stack.
                // Defer fallback cleanup until after synchronous delivery.
                Qt.callLater(function() {
                    if (!root.cadService || root.cadService.busy)
                        return
                    if (root.activeSelfBuildCadId !== "") {
                        root.activeSelfBuildCadId = ""
                        root.inFlightOverrides = ({})
                    }
                    if (root.pendingEdit && !root.anySliderPressed && !debounceTimer.running)
                        debounceTimer.restart()
                })
            }
        }
        function onRecordUpdated(cadId) {
            if (cadId !== root.cadId)
                return
            if (cadId === root.activeSelfBuildCadId) {
                root.applySelfCommitRecord()
            } else {
                root.refreshRecord()
            }
        }
        function onAsyncBuildFailed(cadId) {
            if (cadId === root.cadId)
                root.refreshRecord()
        }
    }

    Connections {
        target: root.editorVm
        function onSceneTopologyChanged() {
            if (root.inSelfCommitStack) {
                const latest = root.fetchActiveRecord()
                if (String(latest.cadId || "") === root.cadId
                        && String(latest.editSerial || "") === root.selfCommittedSerial)
                    return
            }
            root.refreshRecord()
        }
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
                       : (updateFlashNotice.running
                          ? Theme.accent
                          : (root.isWatertight && root.fitsBed ? Theme.statusSuccess : Theme.statusWarning))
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
                        color: updateFlashNotice.running ? Theme.accentSubtle : Theme.bgInset
                        border.width: 1
                        border.color: updateFlashNotice.running ? Theme.accent : Theme.borderSubtle

                        Text {
                            id: revLabel
                            anchors.centerIn: parent
                            text: "v" + root.revision
                            color: updateFlashNotice.running ? Theme.accent : Theme.textSecondary
                            font.pixelSize: Theme.fontSizeXS
                            font.bold: true
                        }
                    }
                }

                Text {
                    Layout.fillWidth: true
                    text: {
                        if (root.isBusy && root.pendingEdit)
                            return qsTr("正在本地重算几何（后续修改已排队）...")
                        if (root.isBusy)
                            return qsTr("正在本地重算几何...")
                        if (root.anySliderPressed && root.pendingEdit)
                            return qsTr("松手后立即更新模型...")
                        if (cancellationNotice.running)
                            return qsTr("已取消未提交的参数修改")
                        let parts = []
                        if (updateFlashNotice.running)
                            parts.push(qsTr("已更新"))
                        if (root.dimensionsText.length > 0)
                            parts.push(root.dimensionsText)
                        parts.push(root.isWatertight ? qsTr("水密有效") : qsTr("需检查流形"))
                        if (!root.fitsBed)
                            parts.push(qsTr("超出热床"))
                        return parts.join(" · ")
                    }
                    color: updateFlashNotice.running && !root.isBusy
                           ? Theme.accent
                           : ((!root.isBusy && (!root.isWatertight || !root.fitsBed))
                              ? Theme.statusWarning : Theme.textTertiary)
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
            id: paramsFlickable
            objectName: "cadParamsFlickable"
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

                        readonly property var field: (root.paramSchema && index < root.paramSchema.length)
                                                     ? root.paramSchema[index] : modelData.field
                        readonly property string pName: String(field.name || "")
                        readonly property string pLabel: String(field.label || pName)
                        readonly property string pType: String(field.type || "number")
                        readonly property string pUnit: String(field.unit || "")
                        readonly property real pMin: field.min !== undefined ? Number(field.min) : 0.1
                        readonly property real pMax: field.max !== undefined ? Number(field.max) : Math.max(pMin + 10, Number(field.value || 10) * 2)
                        readonly property real pStep: field.step !== undefined && Number(field.step) > 0
                                                      ? Number(field.step)
                                                      : (pType === "integer" ? 1.0 : Math.max(0.1, (pMax - pMin) / 100.0))
                        readonly property var effectiveValue: {
                            if (root.pendingEdit && root.pendingEdit.generation === modelData.generation
                                    && root.pendingEdit.overrides[pName] !== undefined)
                                return root.pendingEdit.overrides[pName]
                            if (root.inFlightOverrides && root.inFlightOverrides[pName] !== undefined)
                                return root.inFlightOverrides[pName]
                            if (root.recordParams && root.recordParams[pName] !== undefined)
                                return root.recordParams[pName]
                            return field.value
                        }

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
                                color: paramSlider.pressed ? Theme.accent : Theme.textPrimary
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
                            Component.onCompleted: value = Number(paramItem.effectiveValue ?? paramItem.pMin)
                            Connections {
                                target: paramItem
                                function onEffectiveValueChanged() {
                                    if (!paramSlider.pressed)
                                        paramSlider.value = Number(paramItem.effectiveValue ?? paramItem.pMin)
                                }
                            }
                            onPressedChanged: {
                                if (pressed) {
                                    root.pressedSliderCount += 1
                                    debounceTimer.stop()
                                } else {
                                    root.pressedSliderCount = Math.max(0, root.pressedSliderCount - 1)
                                    if (!root.anySliderPressed && root.pendingEdit
                                            && root.pendingEdit.generation === paramItem.modelData.generation
                                            && !root.isBusy)
                                        debounceTimer.restart()
                                }
                            }
                            onMoved: {
                                const outVal = paramItem.pType === "integer"
                                               ? Math.round(value)
                                               : Math.round(value * 1000) / 1000
                                root.queueParamUpdate(paramItem.modelData.generation, paramItem.pName, outVal, pressed)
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
                                checked: Boolean(paramItem.effectiveValue)
                                onToggled: root.queueParamUpdate(paramItem.modelData.generation, paramItem.pName, checked, false)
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
                                id: paramTextField
                                objectName: "cadParamText_" + paramItem.pName
                                Layout.fillWidth: true
                                text: String(paramItem.effectiveValue || "")
                                property bool edited: false
                                onTextEdited: edited = true
                                onEditingFinished: {
                                    if (edited)
                                        root.queueParamUpdate(paramItem.modelData.generation, paramItem.pName, text, false)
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
                visible: root.hasQuadViews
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
