import QtQuick
import QtQuick.Layouts
import OWzx
pragma ComponentBehavior: Bound

// AiPhotoDiagnosisCard.qml -- structured vision-diagnosis row of the AI chat
// (打印失败照片排障; instantiated ONLY for kind==="photo_diagnosis" rows).
// States: analyzing -> done | failed | cancelled. The done state renders the
// PhotoDiagnosisService result with the image-confirmable / needs-more-data
// split as first-class sections, so the user always sees which findings the
// photo itself supports and which require G-code or device data. Failures
// carry their class (http / network / vision_rejected / invalid) plus a
// retry action only when a retry can actually help.
Rectangle {
    id: diagCard

    required property var entry

    // Shell-provided view model (retryPhotoDiagnosis / cancelPhotoDiagnosis).
    property var aiVm

    readonly property string diagId: String(entry.diagId || "")
    // "analyzing" | "done" | "failed" | "cancelled" (entry key "state"; the
    // local alias avoids shadowing QQuickItem.state).
    readonly property string cardState: String(entry.state || "analyzing")
    readonly property bool isAnalyzing: cardState === "analyzing"
    readonly property bool isDone: cardState === "done"
    readonly property bool isFailed: cardState === "failed"
    readonly property string fileName: String(entry.fileName || "")
    readonly property string previewUrl: String(entry.previewUrl || "")
    readonly property string errorKind: String(entry.errorKind || "")
    readonly property string errorMessage: String(entry.errorMessage || "")
    readonly property bool retryable: Boolean(entry.retryable)
    readonly property var result: entry.result || {}
    readonly property bool structured: Boolean(result.structured)
    readonly property string summary: String(result.summary || "")
    readonly property string confidence: String(result.confidence || "")
    readonly property string model: String(result.model || "")
    readonly property int elapsedMs: Number(result.elapsedMs || 0)
    readonly property var imageFindings: result.imageFindings || []
    readonly property var moreData: result.moreData || []
    readonly property var paramChanges: result.parameterChanges || []
    readonly property var limits: result.limits || []
    readonly property string rawText: String(result.rawText || "")

    // Severity is encoded by color AND always paired with its own text row,
    // so the state never relies on color alone.
    function severityColor(severity) {
        const s = String(severity || "info")
        if (s === "critical")
            return Theme.statusError
        if (s === "warning")
            return Theme.statusWarning
        return Theme.textTertiary
    }

    function confidenceLabel(value) {
        if (value === "high")
            return qsTranslate("ChatSidebar", "置信度：高")
        if (value === "medium")
            return qsTranslate("ChatSidebar", "置信度：中")
        if (value === "low")
            return qsTranslate("ChatSidebar", "置信度：低")
        return ""
    }

    // User-facing failure class; the raw server message travels alongside.
    function failureKindLabel(kind) {
        if (kind === "network")
            return qsTranslate("ChatSidebar", "网络错误")
        if (kind === "http")
            return qsTranslate("ChatSidebar", "服务返回错误")
        if (kind === "vision_rejected")
            return qsTranslate("ChatSidebar", "当前模型端点不支持图像输入")
        if (kind === "invalid")
            return qsTranslate("ChatSidebar", "响应无法解析")
        if (kind === "capability")
            return qsTranslate("ChatSidebar", "当前配置不支持照片分析")
        return qsTranslate("ChatSidebar", "分析失败")
    }

    function dataTypeLabel(kind) {
        if (kind === "gcode")
            return qsTranslate("ChatSidebar", "G-code")
        if (kind === "device")
            return qsTranslate("ChatSidebar", "设备数据")
        if (kind === "photo")
            return qsTranslate("ChatSidebar", "补充照片")
        if (kind === "history")
            return qsTranslate("ChatSidebar", "打印历史")
        return qsTranslate("ChatSidebar", "其他")
    }

    width: parent ? parent.width - Theme.spacingSM : 0
    implicitHeight: diagCol.implicitHeight + Theme.spacingMD * 2
    radius: Theme.radiusMD
    color: Theme.bgCard
    border.width: 1
    border.color: diagCard.isFailed ? Theme.statusError
                           : (diagCard.isAnalyzing ? Theme.accent : Theme.borderSubtle)

    ColumnLayout {
        id: diagCol
        anchors.fill: parent
        anchors.margins: Theme.spacingMD
        spacing: Theme.spacingSM

        // ── Header: subject photo + state ────────────────────────────────────
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingSM

            Rectangle {
                implicitWidth: 48
                implicitHeight: 48
                radius: Theme.radiusSM
                color: Theme.bgInset
                border.width: 1
                border.color: Theme.borderSubtle
                clip: true

                Image {
                    anchors.fill: parent
                    anchors.margins: 2
                    source: diagCard.previewUrl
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
                    Layout.fillWidth: true
                    text: qsTranslate("ChatSidebar", "照片排障")
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeMD
                    font.bold: true
                    elide: Text.ElideRight
                }

                Text {
                    Layout.fillWidth: true
                    visible: diagCard.fileName.length > 0
                    text: diagCard.fileName
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeXS
                    elide: Text.ElideMiddle
                }
            }

            Text {
                visible: diagCard.isAnalyzing
                text: qsTranslate("ChatSidebar", "分析中…")
                color: Theme.accent
                font.pixelSize: Theme.fontSizeSM
                font.bold: true
            }

            Text {
                visible: diagCard.isFailed
                text: diagCard.failureKindLabel(diagCard.errorKind)
                color: Theme.statusError
                font.pixelSize: Theme.fontSizeSM
                font.bold: true
            }
        }

        // ── Analyzing ─────────────────────────────────────────────────────────
        RowLayout {
            visible: diagCard.isAnalyzing
            Layout.fillWidth: true
            spacing: Theme.spacingSM

            Text {
                Layout.fillWidth: true
                text: qsTranslate("ChatSidebar",
                                  "正在按约定结构分析照片（仅提交了确认过的这张照片）…")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
                wrapMode: Text.Wrap
            }

            CxButton {
                objectName: "photoDiagnosisCancelButton"
                text: qsTranslate("ChatSidebar", "取消")
                cxStyle: CxButton.Style.Secondary
                compact: true
                onClicked: if (diagCard.aiVm)
                               diagCard.aiVm.cancelPhotoDiagnosis(diagCard.diagId)
            }
        }

        // ── Failed / cancelled ────────────────────────────────────────────────
        Text {
            visible: diagCard.isFailed
            Layout.fillWidth: true
            text: diagCard.errorMessage.length > 0
                  ? diagCard.errorMessage
                  : qsTranslate("ChatSidebar", "本次分析未完成。")
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.Wrap
        }

        RowLayout {
            visible: diagCard.isFailed
            Layout.fillWidth: true
            spacing: Theme.spacingSM

            CxButton {
                objectName: "photoDiagnosisRetryButton"
                visible: diagCard.retryable
                text: qsTranslate("ChatSidebar", "重试")
                cxStyle: CxButton.Style.Secondary
                compact: true
                onClicked: if (diagCard.aiVm)
                               diagCard.aiVm.retryPhotoDiagnosis(diagCard.diagId)
            }

            Item { Layout.fillWidth: true }
        }

        Text {
            visible: diagCard.cardState === "cancelled"
            Layout.fillWidth: true
            text: qsTranslate("ChatSidebar", "已取消本次分析。")
            color: Theme.textTertiary
            font.pixelSize: Theme.fontSizeSM
            wrapMode: Text.Wrap
        }

        // ── Done: structured result ───────────────────────────────────────────
        Text {
            visible: diagCard.isDone && diagCard.summary.length > 0
            Layout.fillWidth: true
            text: diagCard.summary
            color: Theme.textPrimary
            font.pixelSize: Theme.fontSizeSM
            font.bold: true
            wrapMode: Text.Wrap
        }

        RowLayout {
            visible: diagCard.isDone && diagCard.confidence.length > 0
            Layout.fillWidth: true
            spacing: Theme.spacingSM

            Rectangle {
                implicitWidth: confLabel.implicitWidth + 10
                implicitHeight: 18
                radius: Theme.radiusSM
                color: Theme.bgInset
                border.width: 1
                border.color: Theme.borderSubtle

                Text {
                    id: confLabel
                    anchors.centerIn: parent
                    text: diagCard.confidenceLabel(diagCard.confidence)
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeXS
                    font.bold: true
                }
            }

            Item { Layout.fillWidth: true }
        }

        // Section: findings the PHOTO ITSELF supports.
        ColumnLayout {
            visible: diagCard.isDone && diagCard.imageFindings.length > 0
            Layout.fillWidth: true
            spacing: Theme.spacingXS

            Text {
                text: qsTranslate("ChatSidebar", "图像可确认")
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeSM
                font.bold: true
            }

            Repeater {
                model: diagCard.imageFindings

                delegate: RowLayout {
                    id: findingRow
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: Theme.spacingSM

                    Rectangle {
                        Layout.preferredWidth: 8
                        Layout.preferredHeight: 8
                        radius: 4
                        color: diagCard.severityColor(findingRow.modelData.severity)
                        Layout.alignment: Qt.AlignTop
                        Layout.topMargin: Theme.insetSM
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 1

                        Text {
                            Layout.fillWidth: true
                            visible: String(findingRow.modelData.title || "").length > 0
                            text: String(findingRow.modelData.title || "")
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeSM
                            wrapMode: Text.Wrap
                        }

                        Text {
                            Layout.fillWidth: true
                            visible: String(findingRow.modelData.detail || "").length > 0
                            text: String(findingRow.modelData.detail || "")
                            color: Theme.textSecondary
                            font.pixelSize: Theme.fontSizeSM
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }
        }

        // Section: what needs G-code / device data — never auto-fetched.
        ColumnLayout {
            visible: diagCard.isDone && diagCard.moreData.length > 0
            Layout.fillWidth: true
            spacing: Theme.spacingXS

            Text {
                text: qsTranslate("ChatSidebar", "需 G-code / 设备数据确认")
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeSM
                font.bold: true
            }

            Repeater {
                model: diagCard.moreData

                delegate: RowLayout {
                    id: moreRow
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: Theme.spacingSM

                    Rectangle {
                        implicitWidth: moreKind.implicitWidth + 10
                        implicitHeight: 18
                        radius: Theme.radiusSM
                        color: Theme.bgInset
                        border.width: 1
                        border.color: Theme.borderSubtle
                        Layout.alignment: Qt.AlignTop

                        Text {
                            id: moreKind
                            anchors.centerIn: parent
                            text: diagCard.dataTypeLabel(String(moreRow.modelData.dataType || ""))
                            color: Theme.textTertiary
                            font.pixelSize: Theme.fontSizeXS
                            font.bold: true
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        spacing: 1

                        Text {
                            Layout.fillWidth: true
                            text: String(moreRow.modelData.question || "")
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeSM
                            wrapMode: Text.Wrap
                        }

                        Text {
                            Layout.fillWidth: true
                            visible: String(moreRow.modelData.why || "").length > 0
                            text: String(moreRow.modelData.why || "")
                            color: Theme.textTertiary
                            font.pixelSize: Theme.fontSizeXS
                            wrapMode: Text.Wrap
                        }
                    }
                }
            }
        }

        // Section: PROPOSED parameter changes (gated by the doctor card).
        ColumnLayout {
            visible: diagCard.isDone && diagCard.paramChanges.length > 0
            Layout.fillWidth: true
            spacing: Theme.spacingXS

            Text {
                text: qsTranslate("ChatSidebar", "建议参数调整（未生效）")
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeSM
                font.bold: true
            }

            Repeater {
                model: diagCard.paramChanges

                delegate: ColumnLayout {
                    id: changeRow
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 1

                    Text {
                        Layout.fillWidth: true
                        text: {
                            const key = String(changeRow.modelData.key || "")
                            const current = String(changeRow.modelData.current || "")
                            const suggested = String(changeRow.modelData.suggested || "")
                            if (current.length > 0)
                                return key + "：" + current + " → " + suggested
                            return key + " → " + suggested
                        }
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeSM
                        wrapMode: Text.Wrap
                    }

                    Text {
                        Layout.fillWidth: true
                        visible: String(changeRow.modelData.reason || "").length > 0
                        text: String(changeRow.modelData.reason || "")
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSizeXS
                        wrapMode: Text.Wrap
                    }
                }
            }

            Text {
                Layout.fillWidth: true
                text: qsTranslate("ChatSidebar",
                                  "以上改动尚未生效，请在下方“切片医生”确认卡中逐项审批。")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeXS
                wrapMode: Text.Wrap
            }
        }

        Text {
            visible: diagCard.isDone && diagCard.paramChanges.length === 0
            Layout.fillWidth: true
            text: qsTranslate("ChatSidebar", "本次未提出参数修改建议。")
            color: Theme.textTertiary
            font.pixelSize: Theme.fontSizeXS
            wrapMode: Text.Wrap
        }

        // Honest degrade: the model ignored the JSON contract.
        ColumnLayout {
            visible: diagCard.isDone && !diagCard.structured
            Layout.fillWidth: true
            spacing: Theme.spacingXS

            Text {
                Layout.fillWidth: true
                text: qsTranslate("ChatSidebar",
                                  "模型未返回结构化诊断，以下为原文（仅供参考）：")
                color: Theme.statusWarning
                font.pixelSize: Theme.fontSizeXS
                font.bold: true
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                text: diagCard.rawText
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
                wrapMode: Text.Wrap
            }
        }

        // Capability-boundary notes from the model itself.
        ColumnLayout {
            visible: diagCard.isDone && diagCard.limits.length > 0
            Layout.fillWidth: true
            spacing: 1

            Text {
                text: qsTranslate("ChatSidebar", "能力边界")
                color: Theme.textTertiary
                font.pixelSize: Theme.fontSizeXS
                font.bold: true
            }

            Repeater {
                model: diagCard.limits

                delegate: Text {
                    id: limitRow
                    required property var modelData
                    Layout.fillWidth: true
                    text: "· " + String(limitRow.modelData || "")
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeXS
                    wrapMode: Text.Wrap
                }
            }
        }

        Text {
            visible: diagCard.isDone
            Layout.fillWidth: true
            text: {
                let line = qsTranslate("ChatSidebar", "结果仅供参考，不会自动修改任何参数。")
                if (diagCard.model.length > 0)
                    line += " · " + diagCard.model
                            + (diagCard.elapsedMs > 0
                               ? " · " + diagCard.elapsedMs + " ms" : "")
                return line
            }
            color: Theme.textTertiary
            font.pixelSize: Theme.fontSizeXS
            wrapMode: Text.Wrap
        }
    }
}
