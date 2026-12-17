import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import OWzx

// CadParametricCard.qml -- Interactive parametric CAD (build123d B-Rep) control
// card embedded in ChatSidebar. Binds to Backend.cadParametricService and
// Backend.editorViewModel.selectedObjectIndex so users can tweak AI-generated
// dimensions locally (zero LLM tokens), inspect 4 rendered views, and export STEP.
Rectangle {
    id: root
    objectName: "cadParametricCard"

    readonly property var cadService: Backend ? Backend.cadParametricService : null
    readonly property var editorVm: Backend ? Backend.editorViewModel : null
    readonly property int selectedIndex: editorVm ? Number(editorVm.selectedObjectIndex) : -1
    readonly property bool isBusy: cadService ? Boolean(cadService.busy) : false
    readonly property string serviceError: cadService ? String(cadService.lastError || "") : ""

    property int refreshTick: 0
    property bool expanded: true
    property bool showQuadViews: false
    property string exportStatusText: ""
    property var pendingOverrides: ({})

    readonly property var recordInfo: {
        void root.refreshTick
        if (!root.cadService || Number(root.cadService.recordCount) <= 0)
            return ({})
        return root.cadService.activeRecordInfo(root.selectedIndex) || ({})
    }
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

    function queueParamUpdate(paramName, newValue) {
        if (!root.cadService || !root.hasActiveRecord)
            return
        let next = Object.assign({}, root.pendingOverrides)
        next[paramName] = newValue
        root.pendingOverrides = next
        debounceTimer.restart()
    }

    Timer {
        id: debounceTimer
        interval: 180
        repeat: false
        onTriggered: {
            if (!root.cadService || !root.hasActiveRecord)
                return
            const payload = root.pendingOverrides
            root.pendingOverrides = ({})
            if (Object.keys(payload).length > 0)
                root.cadService.requestAsyncParamUpdate(root.cadId, payload)
        }
    }

    Connections {
        target: root.cadService
        function onRecordsChanged() { root.refreshTick += 1 }
        function onRecordUpdated() { root.refreshTick += 1 }
    }

    Connections {
        target: root.editorVm
        function onSelectionChanged() { root.refreshTick += 1 }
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
                width: 8
                height: 8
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
                    model: root.paramSchema
                    delegate: ColumnLayout {
                        id: paramItem
                        required property int index
                        required property var modelData

                        readonly property string pName: String(modelData.name || "")
                        readonly property string pLabel: String(modelData.label || pName)
                        readonly property string pType: String(modelData.type || "number")
                        readonly property string pUnit: String(modelData.unit || "")
                        readonly property real pMin: modelData.min !== undefined ? Number(modelData.min) : 0.1
                        readonly property real pMax: modelData.max !== undefined ? Number(modelData.max) : Math.max(pMin + 10, Number(modelData.value || 10) * 2)
                        readonly property real pStep: modelData.step !== undefined && Number(modelData.step) > 0
                                                      ? Number(modelData.step)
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
                            value: Number(paramItem.modelData.value || paramItem.pMin)
                            enabled: !root.isBusy
                            onMoved: {
                                const outVal = paramItem.pType === "integer"
                                               ? Math.round(value)
                                               : Math.round(value * 1000) / 1000
                                root.queueParamUpdate(paramItem.pName, outVal)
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
                                checked: Boolean(paramItem.modelData.value)
                                enabled: !root.isBusy
                                onToggled: root.queueParamUpdate(paramItem.pName, checked)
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
                                text: String(paramItem.modelData.value || "")
                                enabled: !root.isBusy
                                onEditingFinished: root.queueParamUpdate(paramItem.pName, text)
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
                onClicked: if (root.cadService) root.cadService.resetParamsToInitial(root.cadId)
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
