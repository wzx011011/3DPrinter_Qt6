import QtQuick
import QtQuick.Layouts
import OWzx
pragma ComponentBehavior: Bound

// AiMessageBubble.qml -- one transcript row of the AI chat for the
// "user" / "assistant" / "error" kinds (instantiated ONLY for those kinds by
// ChatSidebar's DelegateChooser, so exactly one of the three subtrees below
// ever exists per row; the other two are Component templates, not objects).
// User rows render a right-aligned accent bubble; assistant rows a full-width
// markdown card with a streaming badge; error rows a full-width banner.
Loader {
    id: bubbleRow

    // Injected by ChatSidebar's ListView from AiMessageListModel roleNames().
    required property int index
    required property string kind
    required property string text
    required property bool streaming

    readonly property string entryText: String(text)
    readonly property bool entryStreaming: Boolean(streaming)

    // Row width mirrors the pre-refactor delegate width (view width minus
    // the spacingSM gutter); the chooser is parent and carries the full
    // ListView width.
    width: parent ? parent.width - Theme.spacingSM : 0

    sourceComponent: bubbleRow.kind === "user" ? userBubbleComponent
                   : bubbleRow.kind === "assistant" ? assistantCardComponent
                   : bubbleRow.kind === "error" ? errorBannerComponent
                   : null

    // ── User message bubble ──────────────────────────────────────────────
    Component {
        id: userBubbleComponent

        Rectangle {
            // Right-aligned, hugging the text but never wider than 88% of
            // the row (the two guards collapse into one min(), matching the
            // former Layout.maximumWidth + implicitWidth pair).
            x: parent.width - width
            width: Math.min(parent.width * 0.88,
                            userText.implicitWidth + Theme.spacingLG * 2)
            implicitHeight: userText.implicitHeight + Theme.spacingMD * 2
            radius: Theme.radiusLG
            color: Theme.accentSubtle
            border.width: 1
            border.color: Theme.accent

            TextEdit {
                id: userText
                anchors.fill: parent
                anchors.margins: Theme.spacingMD
                readOnly: true
                selectByMouse: true
                text: bubbleRow.entryText
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeMD
                wrapMode: TextEdit.Wrap
            }
        }
    }

    // ── Assistant message card (Markdown + streaming badge) ──────────────
    Component {
        id: assistantCardComponent

        Rectangle {
            width: parent.width
            implicitHeight: assistantCol.implicitHeight + Theme.spacingMD * 2
            radius: Theme.radiusLG
            color: Theme.bgCard
            border.width: 1
            border.color: bubbleRow.entryStreaming ? Theme.accent : Theme.borderSubtle

            ColumnLayout {
                id: assistantCol
                anchors.fill: parent
                anchors.margins: Theme.spacingMD
                spacing: Theme.spacingXS

                TextEdit {
                    id: assistantText
                    objectName: "aiAssistantText_" + bubbleRow.index
                    Layout.fillWidth: true
                    readOnly: true
                    selectByMouse: true
                    // 流式期间用纯文本（零 Markdown 重解析、O(N²) 整段重排
                    // 消失），结束的一瞬切回 Markdown 渲染完整排版。
                    textFormat: bubbleRow.entryStreaming ? TextEdit.PlainText
                                                         : TextEdit.MarkdownText
                    text: bubbleRow.entryText
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeMD
                    wrapMode: TextEdit.Wrap
                }

                Text {
                    visible: bubbleRow.entryStreaming
                    text: qsTranslate("ChatSidebar", "正在生成回复...")
                    color: Theme.accent
                    font.pixelSize: Theme.fontSizeXS
                }
            }
        }
    }

    // ── Error banner card ────────────────────────────────────────────────
    Component {
        id: errorBannerComponent

        Rectangle {
            width: parent.width
            implicitHeight: errorText.implicitHeight + Theme.spacingMD * 2
            radius: Theme.radiusMD
            color: Theme.bgErrorSubtle
            border.width: 1
            border.color: Theme.statusError

            Text {
                id: errorText
                anchors.fill: parent
                anchors.margins: Theme.spacingMD
                text: bubbleRow.entryText
                color: Theme.statusError
                font.pixelSize: Theme.fontSizeSM
                wrapMode: Text.Wrap
            }
        }
    }
}
