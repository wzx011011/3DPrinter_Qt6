import QtQuick
import QtQuick.Layouts
import OWzx
pragma ComponentBehavior: Bound

// AiPhotoConsentCard.qml -- informed-submission consent row of the AI chat
// (打印失败照片排障; instantiated ONLY for kind==="photo_consent" rows by
// ChatSidebar's DelegateChooser). Discloses EXACTLY what a submission sends
// (this one photo, downscaled + JPEG-re-encoded, plus the fixed prompt) and
// what it never sends (project, G-code, device data), then hands the decision
// to the user: 提交分析 or 取消. Nothing is transmitted while this card is
// pending. Resolutions patch the row in place (dataChanged) like the
// cad_stage card, so buttons collapse to a status line without a reset.
Rectangle {
    id: consentCard

    // Injected by ChatSidebar's ListView from AiMessageListModel roleNames().
    required property var entry

    // Shell-provided view model (confirmPhotoDiagnosis / cancelPhotoConsent).
    property var aiVm

    readonly property string consentId: String(entry.consentId || "")
    // "pending" | "submitted" | "cancelled" (entry key "state"; the local
    // alias avoids shadowing QQuickItem.state).
    readonly property string cardState: String(entry.state || "pending")
    readonly property bool isPending: cardState === "pending"
    readonly property string fileName: String(entry.fileName || "")
    readonly property string previewUrl: String(entry.previewUrl || "")
    readonly property int payloadBytes: Number(entry.payloadBytes || 0)
    readonly property string targetHost: String(entry.targetHost || "")
    readonly property string sizeText: {
        const w = Number(entry.widthPx || 0)
        const h = Number(entry.heightPx || 0)
        const sw = Number(entry.sentWidthPx || 0)
        const sh = Number(entry.sentHeightPx || 0)
        const kb = (payloadBytes / 1024).toFixed(0)
        let line = w > 0 && h > 0 ? w + "×" + h + " px" : ""
        if (sw > 0 && (sw !== w || sh !== h))
            line += (line.length > 0 ? " → " : "") + sw + "×" + sh + " px"
        if (payloadBytes > 0)
            line += (line.length > 0 ? " · " : "") + "JPEG ~" + kb + " KB"
        return line
    }
    // A chat turn must not gain transcript rows mid-stream: hold the submit
    // button (reactively) instead of silently swallowing the click.
    readonly property bool chatBusy: aiVm ? Boolean(aiVm.busy) : false

    width: parent ? parent.width - Theme.spacingSM : 0
    implicitHeight: consentCol.implicitHeight + Theme.spacingMD * 2
    radius: Theme.radiusMD
    color: Theme.bgCard
    border.width: 1
    border.color: isPending ? Theme.accent : Theme.borderSubtle

    ColumnLayout {
        id: consentCol
        anchors.fill: parent
        anchors.margins: Theme.spacingMD
        spacing: Theme.spacingSM

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingSM

            Text {
                Layout.fillWidth: true
                text: qsTranslate("ChatSidebar", "照片排障 · 提交确认")
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeMD
                font.bold: true
                elide: Text.ElideRight
            }

            Rectangle {
                visible: consentCard.isPending
                implicitWidth: stateLabel.implicitWidth + 10
                implicitHeight: 18
                radius: Theme.radiusSM
                color: Theme.bgInset
                border.width: 1
                border.color: Theme.accent

                Text {
                    id: stateLabel
                    anchors.centerIn: parent
                    text: qsTranslate("ChatSidebar", "待确认")
                    color: Theme.accent
                    font.pixelSize: Theme.fontSizeXS
                    font.bold: true
                }
            }
        }

        // Photo preview (the actual downscaled payload thumbnail) + file facts.
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingSM

            Rectangle {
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
                    source: consentCard.previewUrl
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
                    text: consentCard.fileName
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                    font.bold: true
                    elide: Text.ElideMiddle
                }

                Text {
                    Layout.fillWidth: true
                    visible: consentCard.sizeText.length > 0
                    text: consentCard.sizeText
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeXS
                    elide: Text.ElideRight
                }

                Text {
                    Layout.fillWidth: true
                    visible: consentCard.targetHost.length > 0
                    text: qsTranslate("ChatSidebar", "发送目标：%1").arg(consentCard.targetHost)
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeXS
                    elide: Text.ElideRight
                }
            }
        }

        // Informed-consent facts. Each line states one boundary, so the
        // user's yes covers exactly these terms.
        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingXS

            Text {
                Layout.fillWidth: true
                text: consentCard.targetHost.length > 0
                      ? qsTranslate("ChatSidebar",
                                    "将提交：这张照片（已压缩重编码）和一条固定的排障提示词到 %1。")
                          .arg(consentCard.targetHost)
                      : qsTranslate("ChatSidebar", "将提交：这张照片（已压缩重编码）和一条固定的排障提示词。")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                text: qsTranslate("ChatSidebar",
                                  "不会提交：工程文件、G-code、设备数据或其他文件；除本次分析外不做其他用途。")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                text: qsTranslate("ChatSidebar",
                                  "照片只能确认照片可见的缺陷；层高、温度等根因需按结果提示补充 G-code 或设备数据。")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
                wrapMode: Text.Wrap
            }

            Text {
                Layout.fillWidth: true
                text: qsTranslate("ChatSidebar",
                                  "分析不会自动修改任何参数；建议的参数调整将在“切片医生”确认卡中逐项审批后才会生效。")
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeSM
                wrapMode: Text.Wrap
            }
        }

        // Pending actions (held while a chat turn is streaming).
        RowLayout {
            visible: consentCard.isPending
            Layout.fillWidth: true
            spacing: Theme.spacingSM

            CxButton {
                objectName: "photoConsentSubmitButton"
                text: qsTranslate("ChatSidebar", "提交分析")
                cxStyle: CxButton.Style.Primary
                compact: true
                enabled: !consentCard.chatBusy
                onClicked: if (consentCard.aiVm)
                               consentCard.aiVm.confirmPhotoDiagnosis(consentCard.consentId, "")
            }

            CxButton {
                objectName: "photoConsentCancelButton"
                text: qsTranslate("ChatSidebar", "取消")
                cxStyle: CxButton.Style.Secondary
                compact: true
                onClicked: if (consentCard.aiVm)
                               consentCard.aiVm.cancelPhotoConsent(consentCard.consentId)
            }

            Item { Layout.fillWidth: true }
        }

        Text {
            visible: consentCard.isPending && consentCard.chatBusy
            Layout.fillWidth: true
            text: qsTranslate("ChatSidebar", "AI 正在回复当前对话，结束后即可提交。")
            color: Theme.textTertiary
            font.pixelSize: Theme.fontSizeXS
            wrapMode: Text.Wrap
        }

        // Resolved state line (in-place dataChanged patch).
        Text {
            visible: !consentCard.isPending
            Layout.fillWidth: true
            text: consentCard.cardState === "submitted"
                  ? qsTranslate("ChatSidebar", "已提交分析")
                  : qsTranslate("ChatSidebar", "已取消，未发送任何数据")
            color: consentCard.cardState === "submitted"
                   ? Theme.statusSuccess : Theme.textTertiary
            font.pixelSize: Theme.fontSizeSM
            font.bold: true
            wrapMode: Text.Wrap
        }
    }
}
