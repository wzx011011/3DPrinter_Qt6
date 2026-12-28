import QtQuick
import QtQuick.Layouts
import OWzx
pragma ComponentBehavior: Bound

// AiThinkingCard.qml -- streaming thinking / reasoning row of the AI chat
// (instantiated ONLY for kind==="thinking" rows by ChatSidebar's
// DelegateChooser, so the former per-kind visibility guards are gone).
// 生成中：内嵌实时滚动预览；结束：自动折叠为“已思考 X.Xs”一行，点击头部
// 可展开完整推理文本。
Rectangle {
    id: thinkingCard

    // Injected by ChatSidebar's ListView from AiMessageListModel roleNames().
    required property int index
    required property string text
    required property bool streaming
    required property bool collapsed
    required property real durationMs

    // Shell-provided view model (toggleEntryExpanded).
    property var aiVm

    readonly property string entryText: String(text)
    readonly property string headerLabel: streaming
        ? qsTranslate("ChatSidebar", "正在思考...")
        : (durationMs >= 100
           ? qsTranslate("ChatSidebar", "已思考 %1s").arg((durationMs / 1000).toFixed(1))
           : qsTranslate("ChatSidebar", "思考过程"))

    objectName: "aiThinkingCard_" + index
    // Row width mirrors the pre-refactor delegate width (view width minus
    // the spacingSM gutter); the chooser is parent and carries the full
    // ListView width.
    width: parent ? parent.width - Theme.spacingSM : 0
    implicitHeight: thinkingCol.implicitHeight + Theme.spacingSM * 2
    radius: Theme.radiusMD
    color: Theme.bgInset
    border.width: 1
    border.color: streaming ? Theme.accent : Theme.borderSubtle

    ColumnLayout {
        id: thinkingCol
        anchors.fill: parent
        anchors.margins: Theme.spacingSM
        spacing: Theme.spacingXS

        Item {
            objectName: "aiThinkingToggle_" + thinkingCard.index
            Layout.fillWidth: true
            implicitHeight: thinkingLabel.implicitHeight

            RowLayout {
                anchors.fill: parent
                spacing: Theme.spacingSM

                Rectangle {
                    id: thinkingStatusDot
                    Layout.preferredWidth: Theme.spacingSM
                    Layout.preferredHeight: Theme.spacingSM
                    radius: width / 2
                    color: thinkingCard.streaming ? Theme.accent : Theme.borderSubtle
                    // 呼吸动画只在本行仍在流式时运行（本组件只会被 thinking
                    // 行实例化）：长会话里隐藏委托的无限动画是常驻空闲 CPU
                    // 来源。
                    SequentialAnimation on opacity {
                        running: thinkingCard.streaming && thinkingStatusDot.visible && !Theme.reducedMotion
                        loops: Animation.Infinite
                        NumberAnimation { to: 0.3; duration: 700; easing.type: Easing.InOutSine }
                        NumberAnimation { to: 1.0; duration: 700; easing.type: Easing.InOutSine }
                        onRunningChanged: if (!running) thinkingStatusDot.opacity = 1.0
                    }
                }

                Text {
                    id: thinkingLabel
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    text: thinkingCard.headerLabel
                    color: thinkingCard.streaming ? Theme.textSecondary : Theme.textTertiary
                    font.pixelSize: Theme.fontSizeXS
                    elide: Text.ElideRight
                }

                Text {
                    text: thinkingCard.collapsed ? "▸" : "▾"
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeSM
                }
            }

            MouseArea {
                anchors.fill: parent
                enabled: !thinkingCard.streaming
                onClicked: if (thinkingCard.aiVm)
                               thinkingCard.aiVm.toggleEntryExpanded(thinkingCard.index)
            }
        }

        // 生成中：只保留尾部实时预览（≤72px、底对齐、不滚动不抖动）。
        // 严格 O(1)：纯 Text 元素，只取尾部 240 字符、最多 4 行，流式
        // token 永不重排整段推理文本。
        Text {
            id: thinkingPreview
            objectName: "aiThinkingPreview_" + thinkingCard.index
            visible: thinkingCard.streaming
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(72, implicitHeight)
            textFormat: Text.PlainText
            text: thinkingCard.streaming ? thinkingCard.entryText.slice(-240) : ""
            maximumLineCount: 4
            elide: Text.ElideRight
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeXS
            wrapMode: Text.Wrap
            verticalAlignment: Text.AlignBottom
            clip: true
        }

        // 已结束且展开：完整可读推理文本。流式或折叠期间保持空串，
        // 0 排版开销（ZERO hidden layout）。
        TextEdit {
            id: thinkingFullText
            objectName: "aiThinkingFull_" + thinkingCard.index
            visible: !thinkingCard.streaming && !thinkingCard.collapsed
            Layout.fillWidth: true
            readOnly: true
            selectByMouse: true
            text: (!thinkingCard.streaming && !thinkingCard.collapsed)
                  ? thinkingCard.entryText : ""
            color: Theme.textSecondary
            font.pixelSize: Theme.fontSizeXS
            wrapMode: TextEdit.Wrap
        }
    }
}
