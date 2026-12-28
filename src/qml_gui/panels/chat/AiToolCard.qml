import QtQuick
import QtQuick.Layouts
import OWzx
pragma ComponentBehavior: Bound

// AiToolCard.qml -- tool execution row of the AI chat (instantiated ONLY for
// kind==="tool" rows by ChatSidebar's DelegateChooser, so the former
// per-kind short-circuit guards are gone and streaming dataChanged only ever
// touches real tool rows). Three live states: drafting (args streaming in),
// running, finished (with duration).
Rectangle {
    id: toolCard

    // Injected by ChatSidebar's ListView from AiMessageListModel roleNames().
    required property int index
    required property var entry
    required property bool drafting
    required property int draftBytes
    required property string draftPreview
    required property real durationMs
    required property string stageText

    property bool expanded: false
    property bool previewExpanded: false

    readonly property bool hasFinished: entry.toolOk !== undefined
    readonly property bool toolSucceeded: Boolean(entry.toolOk)
    readonly property string labelText: String(entry.toolLabel || entry.toolName || "")
    readonly property string detailText: String(entry.toolDetail || "")
    readonly property string resultText: String(entry.toolResult || entry.toolSummary || "")
    readonly property string statusBadge: toolCard.drafting
        ? (toolCard.draftBytes > 0
           ? qsTranslate("ChatSidebar", "生成中 · %1 KB").arg((toolCard.draftBytes / 1024).toFixed(1))
           : qsTranslate("ChatSidebar", "生成中..."))
        : (!toolCard.hasFinished
           ? qsTranslate("ChatSidebar", "执行中")
           : (!toolCard.toolSucceeded
              ? qsTranslate("ChatSidebar", "失败")
              : (toolCard.durationMs >= 100
                 ? qsTranslate("ChatSidebar", "完成 · %1s").arg((toolCard.durationMs / 1000).toFixed(1))
                 : qsTranslate("ChatSidebar", "完成"))))
    readonly property color statusColor: toolCard.drafting
        ? Theme.accent
        : (!toolCard.hasFinished
           ? Theme.statusWarning
           : (toolCard.toolSucceeded ? Theme.statusSuccess : Theme.statusError))

    objectName: "aiToolCard_" + index
    // Row width mirrors the pre-refactor delegate width (view width minus
    // the spacingSM gutter); the chooser is parent and carries the full
    // ListView width.
    width: parent ? parent.width - Theme.spacingSM : 0
    implicitHeight: toolCol.implicitHeight + Theme.spacingSM * 2
    radius: Theme.radiusMD
    color: Theme.bgInset
    border.width: 1
    border.color: toolCard.drafting
                  ? Theme.accent
                  : (toolCard.hasFinished
                     ? (toolCard.toolSucceeded ? Theme.borderSubtle : Theme.statusError)
                     : Theme.statusWarning)

    ColumnLayout {
        id: toolCol
        anchors.fill: parent
        anchors.margins: Theme.spacingSM
        spacing: Theme.spacingXS

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingSM

            Rectangle {
                id: toolStatusDot
                Layout.preferredWidth: Theme.spacingSM
                Layout.preferredHeight: Theme.spacingSM
                radius: Theme.radiusXS
                color: toolCard.statusColor
                // 呼吸动画只在参数仍在流式生成时运行。
                SequentialAnimation on opacity {
                    running: toolCard.drafting && toolStatusDot.visible && !Theme.reducedMotion
                    loops: Animation.Infinite
                    NumberAnimation { to: 0.3; duration: 700; easing.type: Easing.InOutSine }
                    NumberAnimation { to: 1.0; duration: 700; easing.type: Easing.InOutSine }
                    onRunningChanged: if (!running) toolStatusDot.opacity = 1.0
                }
            }

            Text {
                Layout.fillWidth: true
                text: toolCard.labelText
                textFormat: Text.PlainText
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeSM
                font.bold: true
                elide: Text.ElideRight
            }

            Text {
                text: toolCard.statusBadge
                color: toolCard.statusColor
                font.pixelSize: Theme.fontSizeXS
            }

            CxButton {
                visible: toolCard.drafting && toolCard.draftPreview.length > 0
                text: toolCard.previewExpanded
                      ? qsTranslate("ChatSidebar", "收起")
                      : qsTranslate("ChatSidebar", "预览")
                cxStyle: CxButton.Style.Chip
                compact: true
                onClicked: toolCard.previewExpanded = !toolCard.previewExpanded
            }

            CxButton {
                visible: toolCard.resultText.length > 0
                text: toolCard.expanded
                      ? qsTranslate("ChatSidebar", "收起")
                      : qsTranslate("ChatSidebar", "详情")
                cxStyle: CxButton.Style.Chip
                compact: true
                onClicked: toolCard.expanded = !toolCard.expanded
            }
        }

        Text {
            visible: toolCard.detailText.length > 0
            Layout.fillWidth: true
            text: toolCard.detailText
            textFormat: Text.PlainText
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeXS
            wrapMode: Text.Wrap
        }

        // 执行中阶段行（CAD 沙盒构建 / 四视图渲染等）。
        Text {
            visible: !toolCard.drafting && !toolCard.hasFinished
                     && toolCard.stageText.length > 0
            Layout.fillWidth: true
            text: toolCard.stageText
            color: Theme.statusWarning
            font.pixelSize: Theme.fontSizeXS
            wrapMode: Text.Wrap
        }

        // 生成中：参数 JSON 尾部实时预览（等宽两行）。只在展开预览时持有
        // 尾部 ≤200 字符，其余状态空串零开销。
        Text {
            visible: toolCard.drafting && toolCard.previewExpanded
                     && toolCard.draftPreview.length > 0
            Layout.fillWidth: true
            textFormat: Text.PlainText
            text: (toolCard.drafting && toolCard.previewExpanded
                   && toolCard.draftPreview.length > 0)
                  ? toolCard.draftPreview.slice(-200) : ""
            color: Theme.textTertiary
            font.pixelSize: Theme.fontSizeXS
            font.family: Theme.fontMono
            maximumLineCount: 2
            wrapMode: Text.Wrap
            elide: Text.ElideRight
        }

        Text {
            visible: toolCard.expanded && toolCard.resultText.length > 0
            Layout.fillWidth: true
            text: toolCard.resultText
            textFormat: Text.PlainText
            color: Theme.textTertiary
            font.pixelSize: Theme.fontSizeXS
            font.family: Theme.fontMono
            wrapMode: Text.Wrap
        }
    }
}
