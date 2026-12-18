import QtQuick
import QtQuick.Layouts
import OWzx
pragma ComponentBehavior: Bound

// AiCadStageCard.qml -- non-intrusive AI CAD staging confirmation row of the
// AI chat (方案 1). Instantiated ONLY for kind==="cad_stage" rows by
// ChatSidebar's DelegateChooser. Shown when the async CAD sandbox finished
// while the target plate already has models: the finished build is staged
// (plate / selection / camera untouched) and the user picks one of three
// actions — place on the current plate (non-overlapping free spot + build
// timeline replay), place on a fresh plate, or keep refining in chat. The
// resolved state patches the row in place (dataChanged), so the buttons
// collapse to a quiet status line without any model reset.
Rectangle {
    id: stageCard

    // Injected by ChatSidebar's ListView from AiMessageListModel roleNames().
    required property var entry

    // Shell-provided view model (placeStagedCadModel / dismissStagedCadModel).
    property var aiVm

    readonly property string stagedId: String(entry.stagedId || "")
    // "pending" | "placed_current" | "placed_new" | "dismissed"
    readonly property string stagedState: String(entry.stagedState || "pending")
    readonly property bool isPending: stagedState === "pending"
    readonly property string modelName: String(entry.name || "")
    readonly property var sizeMm: entry.sizeMm || {}
    readonly property string dimensionsText: {
        const w = Number(sizeMm.x || 0)
        const d = Number(sizeMm.y || 0)
        const h = Number(sizeMm.z || 0)
        if (w <= 0 && d <= 0 && h <= 0)
            return ""
        return w.toFixed(1) + " × " + d.toFixed(1) + " × " + h.toFixed(1) + " mm"
    }
    readonly property bool isWatertight: Boolean(entry.watertight)
    readonly property bool fitsBed: entry.fitsBed === undefined ? true : Boolean(entry.fitsBed)
    readonly property string thumbnailSource: String(entry.thumbnail || "")
    readonly property int buildStepCount: Number(entry.buildStepCount || 0)

    // Row width mirrors the pre-refactor delegate width (view width minus
    // the spacingSM gutter); the chooser is parent and carries the full
    // ListView width.
    width: parent ? parent.width - Theme.spacingSM : 0
    implicitHeight: stageCol.implicitHeight + Theme.spacingMD * 2
    radius: Theme.radiusMD
    color: Theme.bgCard
    border.width: 1
    border.color: isPending ? Theme.accent : Theme.borderSubtle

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
                width: 8
                height: 8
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
                    text: qsTranslate("ChatSidebar", "含 %1 个建模步骤").arg(stageCard.buildStepCount)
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
            }
        }

        Text {
            visible: stageCard.isPending
            Layout.fillWidth: true
            text: qsTranslate("ChatSidebar", "当前盘已有模型，选择放入位置：")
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
                Layout.fillWidth: true
                text: qsTranslate("ChatSidebar", "放入当前盘并观看过程")
                cxStyle: CxButton.Style.Primary
                compact: true
                onClicked: if (stageCard.aiVm) stageCard.aiVm.placeStagedCadModel(stageCard.stagedId, false)
            }

            CxButton {
                objectName: "cadStagePlaceNewPlateButton"
                Layout.fillWidth: true
                text: qsTranslate("ChatSidebar", "新开一盘并观看过程")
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
            visible: !stageCard.isPending
            Layout.fillWidth: true
            text: stageCard.stagedState === "placed_current"
                  ? qsTranslate("ChatSidebar", "已放入当前打印盘")
                  : (stageCard.stagedState === "placed_new"
                     ? qsTranslate("ChatSidebar", "已放入新打印盘")
                     : qsTranslate("ChatSidebar", "已暂不放入"))
            color: stageCard.stagedState === "dismissed"
                   ? Theme.textTertiary : Theme.statusSuccess
            font.pixelSize: Theme.fontSizeSM
            font.bold: true
            wrapMode: Text.Wrap
        }
    }
}
