import QtQuick
import QtQuick.Layouts
import OWzx
pragma ComponentBehavior: Bound

// AiCadStageCard.qml -- non-intrusive AI CAD staging confirmation row of the
// AI chat. The service tracks the original plate by print identity. Its
// current display index and the placement result arrive as in-place row
// updates, even if a different plate is selected.
Rectangle {
    id: stageCard

    // Injected by ChatSidebar's ListView from AiMessageListModel roleNames().
    required property var entry

    // Shell-provided view model (placeStagedCadModel / dismissStagedCadModel).
    property var aiVm
    // Latest pending cad_stage stagedId in the chat stream (empty when standalone).
    property string latestPendingStageId: ""

    readonly property string stagedId: String(entry && entry.stagedId ? entry.stagedId : "")
    readonly property string stagedState: String(entry && entry.stagedState ? entry.stagedState : "pending")
    readonly property bool isPending: stagedState === "pending"
    readonly property bool isSuperseded: isPending && latestPendingStageId.length > 0 && latestPendingStageId !== stagedId
    readonly property int targetPlateIndex: (entry && entry.targetPlateIndex !== undefined && entry.targetPlateIndex !== null)
                                            ? Number(entry.targetPlateIndex) : -1
    readonly property string modelName: String(entry && entry.name ? entry.name : "")
    readonly property var sizeMm: (entry && entry.sizeMm) ? entry.sizeMm : ({})
    readonly property var colorParts: (entry && Array.isArray(entry.colorParts)) ? entry.colorParts : []
    readonly property string dimensionsText: {
        const w = Number(sizeMm.x || 0)
        const d = Number(sizeMm.y || 0)
        const h = Number(sizeMm.z || 0)
        if (w <= 0 && d <= 0 && h <= 0)
            return ""
        return w.toFixed(1) + " × " + d.toFixed(1) + " × " + h.toFixed(1) + " mm"
    }
    readonly property bool isWatertight: Boolean(entry && entry.watertight)
    readonly property bool fitsBed: (!entry || entry.fitsBed === undefined) ? true : Boolean(entry.fitsBed)
    readonly property string thumbnailSource: String(entry && entry.thumbnail ? entry.thumbnail : "")
    readonly property int buildStepCount: Number(entry && entry.buildStepCount ? entry.buildStepCount : 0)

    // Row width mirrors the pre-refactor delegate width (view width minus
    // the spacingSM gutter); the chooser is parent and carries the full
    // ListView width.
    width: parent ? parent.width - Theme.spacingSM : 0
    implicitHeight: stageCol.implicitHeight + Theme.spacingMD * 2
    radius: Theme.radiusMD
    color: Theme.bgCard
    opacity: isSuperseded ? 0.82 : 1.0
    border.width: 1
    border.color: (isPending && !isSuperseded) ? Theme.accent : Theme.borderSubtle

    ColumnLayout {
        id: stageCol
        anchors.fill: parent
        anchors.margins: Theme.spacingMD
        spacing: Theme.spacingSM

        // ── Header row: name + watertight badge ─────────────────────────────
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingSM

            Rectangle {
                implicitWidth: 8
                implicitHeight: 8
                radius: 4
                color: stageCard.isWatertight && stageCard.fitsBed
                       ? Theme.statusSuccess : Theme.statusWarning
            }

            Text {
                Layout.fillWidth: true
                text: stageCard.modelName.length > 0
                      ? stageCard.modelName
                      : qsTranslate("ChatSidebar", "参数化 CAD 模型")
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeMD
                font.bold: true
                elide: Text.ElideRight
            }

            Rectangle {
                objectName: "cadStageSupersededBadge"
                visible: stageCard.isSuperseded
                implicitWidth: supersededLabel.implicitWidth + 10
                implicitHeight: 18
                radius: Theme.radiusSM
                color: Theme.bgInset
                border.width: 1
                border.color: Theme.borderSubtle

                Text {
                    id: supersededLabel
                    anchors.centerIn: parent
                    text: qsTranslate("ChatSidebar", "早期草案")
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeXS
                }
            }

            Rectangle {
                implicitWidth: watertightLabel.implicitWidth + 10
                implicitHeight: 18
                radius: Theme.radiusSM
                color: stageCard.isWatertight ? Theme.bgInset : Theme.bgWarningSubtle
                border.width: 1
                border.color: stageCard.isWatertight ? Theme.statusSuccess : Theme.statusWarning

                Text {
                    id: watertightLabel
                    anchors.centerIn: parent
                    text: stageCard.isWatertight
                          ? qsTranslate("ChatSidebar", "水密")
                          : qsTranslate("ChatSidebar", "需检查流形")
                    color: stageCard.isWatertight ? Theme.statusSuccess : Theme.statusWarning
                    font.pixelSize: Theme.fontSizeXS
                    font.bold: true
                }
            }
        }

        // ── Body: isometric thumbnail + dimension/steps column ──────────────
        RowLayout {
            visible: stageCard.dimensionsText.length > 0 || stageCard.thumbnailSource.length > 0
            Layout.fillWidth: true
            spacing: Theme.spacingSM

            Rectangle {
                visible: stageCard.thumbnailSource.length > 0
                implicitWidth: 84
                implicitHeight: 84
                radius: Theme.radiusSM
                color: Theme.bgInset
                border.width: 1
                border.color: Theme.borderSubtle
                clip: true

                Image {
                    anchors.fill: parent
                    anchors.margins: 2
                    source: stageCard.thumbnailSource
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                    cache: false
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                spacing: 2

                Text {
                    visible: stageCard.dimensionsText.length > 0
                    text: stageCard.dimensionsText
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeSM
                    elide: Text.ElideRight
                }

                Text {
                    visible: stageCard.buildStepCount > 1
                    text: stageCard.isPending
                          ? qsTranslate("ChatSidebar", "放入后自动播放 %1 个建模步骤").arg(stageCard.buildStepCount)
                          : qsTranslate("ChatSidebar", "含 %1 个建模步骤").arg(stageCard.buildStepCount)
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeXS
                    elide: Text.ElideRight
                }

                Text {
                    visible: !stageCard.fitsBed
                    text: qsTranslate("ChatSidebar", "超出热床")
                    color: Theme.statusWarning
                    font.pixelSize: Theme.fontSizeXS
                    font.bold: true
                }

                Flow {
                    objectName: "cadStageColorSwatches"
                    visible: stageCard.colorParts.length > 0
                    Layout.fillWidth: true
                    Layout.topMargin: 2
                    spacing: 4

                    Repeater {
                        model: stageCard.colorParts
                        delegate: Rectangle {
                            id: colorSwatch
                            required property int index
                            required property var modelData
                            readonly property string swatchHex: (modelData && modelData.color)
                                                                ? String(modelData.color) : Theme.swatchFallback
                            readonly property string swatchName: (modelData && modelData.name)
                                                                 ? String(modelData.name) : ""
                            visible: index < 8
                            width: 12
                            height: 12
                            radius: Theme.radiusSwatch
                            color: Qt.color(swatchHex)
                            border.width: 1
                            border.color: Theme.borderSubtle
                            Accessible.role: Accessible.StaticText
                            Accessible.name: swatchName.length > 0 ? swatchName : swatchHex
                        }
                    }

                    Text {
                        text: qsTranslate("ChatSidebar", "%1 色").arg(stageCard.colorParts.length)
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSizeXS
                        verticalAlignment: Text.AlignVCenter
                        height: 12
                    }
                }
            }
        }

        Text {
            objectName: "cadStageTargetHint"
            visible: stageCard.isPending
            Layout.fillWidth: true
            text: stageCard.targetPlateIndex >= 0
                  ? qsTranslate("ChatSidebar", "原打印盘空间不足时，将新开一盘。")
                  : qsTranslate("ChatSidebar", "原打印盘已删除，可放入新盘或暂不放入。")
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.Wrap
        }

        // ── Three actions (pending state) ────────────────────────────────────
        ColumnLayout {
            visible: stageCard.isPending
            Layout.fillWidth: true
            spacing: Theme.spacingXS

            CxButton {
                objectName: "cadStagePlaceCurrentButton"
                visible: stageCard.targetPlateIndex >= 0
                enabled: visible && !!stageCard.aiVm
                Layout.fillWidth: true
                text: visible ? qsTranslate("ChatSidebar", "放入原打印盘（第 %1 盘）")
                                .arg(stageCard.targetPlateIndex + 1) : ""
                cxStyle: stageCard.isSuperseded ? CxButton.Style.Secondary : CxButton.Style.Primary
                compact: true
                onClicked: if (stageCard.aiVm) stageCard.aiVm.placeStagedCadModel(stageCard.stagedId, false)
            }

            CxButton {
                objectName: "cadStagePlaceNewPlateButton"
                Layout.fillWidth: true
                text: qsTranslate("ChatSidebar", "放入新打印盘")
                cxStyle: CxButton.Style.Secondary
                compact: true
                onClicked: if (stageCard.aiVm) stageCard.aiVm.placeStagedCadModel(stageCard.stagedId, true)
            }

            CxButton {
                objectName: "cadStageDismissButton"
                Layout.fillWidth: true
                text: qsTranslate("ChatSidebar", "暂不放入")
                cxStyle: CxButton.Style.Chip
                compact: true
                onClicked: if (stageCard.aiVm) stageCard.aiVm.dismissStagedCadModel(stageCard.stagedId)
            }
        }

        // ── Resolved state line (in-place dataChanged patch) ─────────────────
        Text {
            objectName: "cadStageResolution"
            visible: !stageCard.isPending
            Layout.fillWidth: true
            text: {
                switch (stageCard.stagedState) {
                case "placed_current": return qsTranslate("ChatSidebar", "已放入原打印盘")
                case "placed_new": return qsTranslate("ChatSidebar", "已放入新打印盘")
                case "expired": return qsTranslate("ChatSidebar", "暂存模型已失效")
                default: return qsTranslate("ChatSidebar", "已暂不放入")
                }
            }
            color: stageCard.stagedState === "placed_current" || stageCard.stagedState === "placed_new"
                   ? Theme.statusSuccess : Theme.textTertiary
            font.pixelSize: Theme.fontSizeSM
            font.bold: true
            wrapMode: Text.Wrap
        }
    }
}
