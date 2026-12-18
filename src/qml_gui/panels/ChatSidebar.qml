import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// ChatSidebar.qml -- Pure native QtQuick AI assistant sidebar.
// Binds directly to Backend.aiViewModel (backed by OWzx::NativeAiAgentRuntime)
// with zero embedded browser or external Python process dependencies.
Rectangle {
    id: root

    readonly property var aiVm: Backend ? Backend.aiViewModel : null
    readonly property int messageCount: aiVm ? aiVm.messageCount : 0
    readonly property bool isBusy: aiVm ? Boolean(aiVm.busy) : false
    readonly property bool isAvailable: aiVm ? Boolean(aiVm.available) : false
    readonly property bool isEnabled: aiVm ? Boolean(aiVm.enabled) : false
    readonly property bool needsApiKey: !!(Backend && Backend.aiControlActive) && !root.isEnabled
    // 忙碌起点（供底部活动条计时）；忙碌结束清零。
    property real busyStartedAtMs: 0
    onIsBusyChanged: {
        if (root.isBusy)
            root.busyStartedAtMs = Date.now()
        else
            root.busyStartedAtMs = 0
    }

    function focusAssistant() {
        if (root.needsApiKey)
            preferencesButton.forceActiveFocus(Qt.OtherFocusReason)
        else if (composerInput.enabled)
            composerInput.forceActiveFocus(Qt.OtherFocusReason)
        else
            closeButton.forceActiveFocus(Qt.OtherFocusReason)
    }

    signal closed()
    signal openAiPreferencesRequested()
    // Left-edge resize handle -> main.qml clamps and applies to the Loader.
    signal widthChangeRequested(real newWidth)

    color: Theme.bgPanel
    border.width: 1
    border.color: Theme.borderSubtle

    function sendPrompt(rawText) {
        if (!root.aiVm)
            return
        const trimmed = String(rawText || "").trim()
        if (trimmed.length === 0)
            return
        if (root.aiVm.sendMessage(trimmed)) {
            composerInput.text = ""
            // Sending re-arms sticky-bottom so the user bubble + streaming
            // answer stay in view even after the user had scrolled up.
            messageView.stickToBottom = true
            Qt.callLater(function () { messageView.pinToBottom() })
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        // ── Header bar ───────────────────────────────────────────────────────
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: Math.max(Theme.controlHeightLG, headerRow.implicitHeight) + Theme.spacingSM
            color: Theme.bgSurface

            RowLayout {
                id: headerRow
                anchors.fill: parent
                anchors.leftMargin: Theme.spacingLG
                anchors.rightMargin: Theme.spacingMD
                spacing: Theme.spacingSM

                Rectangle {
                    id: headerStatusDot
                    width: Theme.spacingMD
                    height: Theme.spacingMD
                    radius: Theme.radiusSM
                    color: root.isBusy
                           ? Theme.statusWarning
                           : (root.isAvailable ? Theme.statusSuccess : Theme.textDisabled)
                    // 呼吸提示：忙碌时状态点轻微脉动，静置时保持不透明。
                    SequentialAnimation on opacity {
                        running: root.isBusy
                        loops: Animation.Infinite
                        NumberAnimation { from: 1.0; to: 0.35; duration: 900; easing.type: Easing.InOutSine }
                        NumberAnimation { from: 0.35; to: 1.0; duration: 900; easing.type: Easing.InOutSine }
                        onRunningChanged: if (!running) headerStatusDot.opacity = 1.0
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    spacing: 0

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("AI 助手")
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeLG
                        font.bold: true
                        wrapMode: Text.Wrap
                    }

                    Text {
                        Layout.fillWidth: true
                        text: root.isBusy
                              ? ((root.aiVm && String(root.aiVm.activityText || "").length > 0)
                                 ? root.aiVm.activityText : qsTr("处理中..."))
                              : (root.isAvailable ? qsTr("就绪") : qsTr("未配置"))
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSizeSM
                        elide: Text.ElideRight
                    }
                }

                CxButton {
                    text: qsTr("清空")
                    cxStyle: CxButton.Style.Chip
                    compact: true
                    enabled: root.messageCount > 0 && !root.isBusy
                    onClicked: if (root.aiVm) root.aiVm.clearHistory()
                }

                CxButton {
                    id: closeButton
                    objectName: "aiChatCloseButton"
                    text: qsTr("关闭")
                    cxStyle: CxButton.Style.Chip
                    compact: true
                    onClicked: root.closed()
                }
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: Theme.borderSubtle
            }
        }

        // ── Message stream / empty state ─────────────────────────────────────
        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            // Empty-state welcome & suggestion chips
            Flickable {
                anchors.fill: parent
                anchors.margins: Theme.spacingLG
                visible: root.needsApiKey || root.messageCount === 0
                contentHeight: emptyColumn.implicitHeight
                clip: true

                ColumnLayout {
                    id: emptyColumn
                    width: parent.width
                    spacing: Theme.spacingMD

                    Text {
                        Layout.fillWidth: true
                        text: qsTr("原生 C++ AI 切片助手")
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeLG
                        font.bold: true
                        wrapMode: Text.Wrap
                    }

                    Text {
                        Layout.fillWidth: true
                        visible: !root.needsApiKey
                        text: root.isAvailable
                              ? qsTr("可直接查看打印板模型、调整切片参数、自动排版、切片及管理项目。破坏性操作前会自动弹出确认卡片。")
                              : qsTr("AI 助手已启用，正在准备本地服务。")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeMD
                        wrapMode: Text.Wrap
                    }

                    Rectangle {
                        objectName: "aiMissingKeyCard"
                        Layout.fillWidth: true
                        visible: root.needsApiKey
                        implicitHeight: missingKeyColumn.implicitHeight + Theme.spacingLG * 2
                        radius: Theme.radiusMD
                        color: Theme.bgCard
                        border.width: 1
                        border.color: Theme.borderActive

                        ColumnLayout {
                            id: missingKeyColumn
                            anchors.fill: parent
                            anchors.margins: Theme.spacingLG
                            spacing: Theme.spacingMD

                            Text {
                                Layout.fillWidth: true
                                text: qsTr("请检查 AI 服务地址和密钥")
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontSizeMD
                                font.bold: true
                                wrapMode: Text.Wrap
                            }

                            Text {
                                Layout.fillWidth: true
                                text: qsTr("填写 API Key 或使用本地服务地址后即可与 AI 助手对话。")
                                color: Theme.textSecondary
                                font.pixelSize: Theme.fontSizeSM
                                wrapMode: Text.Wrap
                            }

                            CxButton {
                                id: preferencesButton
                                objectName: "aiOpenPreferencesButton"
                                Layout.alignment: Qt.AlignLeft
                                text: qsTr("打开 AI 助手设置")
                                cxStyle: CxButton.Style.Secondary
                                compact: true
                                onClicked: root.openAiPreferencesRequested()
                            }
                        }
                    }

                    Repeater {
                        model: root.aiVm ? root.aiVm.suggestionPrompts : []
                        delegate: Rectangle {
                            id: suggestionCard
                            required property int index
                            required property var modelData
                            Layout.fillWidth: true
                            implicitHeight: suggestionText.implicitHeight + Theme.spacingMD * 2
                            radius: Theme.radiusMD
                            color: suggestionMa.containsMouse ? Theme.bgHover : Theme.bgCard
                            border.width: 1
                            border.color: suggestionMa.containsMouse ? Theme.borderActive : Theme.borderSubtle

                            Text {
                                id: suggestionText
                                objectName: "aiSuggestion" + suggestionCard.index
                                anchors.fill: parent
                                anchors.margins: Theme.spacingMD
                                text: String(suggestionCard.modelData)
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontSizeMD
                                wrapMode: Text.Wrap
                            }

                            MouseArea {
                                id: suggestionMa
                                anchors.fill: parent
                                hoverEnabled: true
                                cursorShape: Qt.PointingHandCursor
                                enabled: root.isAvailable && !root.isBusy
                                onClicked: root.sendPrompt(suggestionCard.modelData)
                            }
                        }
                    }
                }
            }

            // Live conversation list
            ListView {
                id: messageView
                objectName: "aiMessageListView"
                anchors.fill: parent
                anchors.leftMargin: Theme.spacingMD
                anchors.rightMargin: Theme.spacingMD
                anchors.topMargin: Theme.spacingMD
                anchors.bottomMargin: Theme.spacingMD
                visible: !root.needsApiKey && root.messageCount > 0
                clip: true
                spacing: Theme.spacingMD
                // 长会话（200+ 行）保守复用窗口：只保留一屏出头的离屏委托，
                // 避免数百个重型 TextEdit 常驻内存。
                cacheBuffer: 400
                // QAbstractListModel（AiViewModel::messageModel）：流式 token
                // 只对末行 dataChanged，委托原地更新——不再像 QVariantList 那样
                // 逐 token 重置模型、重建全部委托并把视图甩回顶部。
                model: root.aiVm ? root.aiVm.messageModel : null
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                // ── flicker-free sticky bottom ─────────────────────────────
                // 吸底跟随：内容增高（新行插入 / 流式文本变长 / markdown
                // 重排抖动）时只在吸附状态下平移 contentY，绝不做模型重置或
                // 连发 positionViewAtEnd；用户上滑（距底 >24px）即解除吸附，
                // 回到底部 24px 内或发送消息时重新吸附。pinning 屏蔽自身
                // contentY 赋值造成的回环判定。
                property bool stickToBottom: true
                property bool pinning: false

                function pinToBottom() {
                    if (!stickToBottom)
                        return
                    pinning = true
                    contentY = Math.max(0, contentHeight - height)
                    pinning = false
                }

                onContentHeightChanged: pinToBottom()
                onHeightChanged: pinToBottom()
                onContentYChanged: {
                    if (pinning)
                        return
                    stickToBottom = contentY >= contentHeight - height - Theme.spacingXXL
                }

                delegate: Item {
                    id: msgRow
                    required property int index
                    // 热路径（kind/text/streaming/thinking/drafting）用扁平角色
                    // 直绑；其余字段走整行 entry 映射（toolOk 缺省保持
                    // undefined 语义）。
                    required property var entry
                    required property string kind
                    required property string text
                    required property bool streaming
                    required property bool collapsed
                    required property real durationMs
                    required property bool drafting
                    required property int draftBytes
                    required property string draftPreview
                    required property string stageText
                    readonly property string entryKind: String(kind)
                    readonly property string entryText: String(text)
                    readonly property bool entryStreaming: Boolean(streaming)

                    width: messageView.width - Theme.spacingSM
                    height: entryLoader.implicitHeight

                    ColumnLayout {
                        id: entryLoader
                        width: parent.width
                        spacing: Theme.spacingXS

                        // User message bubble
                        Rectangle {
                            visible: msgRow.entryKind === "user"
                            Layout.alignment: Qt.AlignRight
                            Layout.maximumWidth: parent.width * 0.88
                            implicitWidth: Math.min(parent.width * 0.88,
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
                                // 只在 user 行上持有文本：其余 kind 的委托里该
                                // TextEdit 保持空串，0 排版开销（流式 token 风暴
                                // 不再触发隐藏控件的整段字形整形）。
                                text: msgRow.entryKind === "user" ? msgRow.entryText : ""
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontSizeMD
                                wrapMode: TextEdit.Wrap
                            }
                        }

                        // Assistant message card (Markdown + streaming badge)
                        Rectangle {
                            visible: msgRow.entryKind === "assistant"
                            Layout.fillWidth: true
                            implicitHeight: assistantCol.implicitHeight + Theme.spacingMD * 2
                            radius: Theme.radiusLG
                            color: Theme.bgCard
                            border.width: 1
                            border.color: msgRow.entryStreaming ? Theme.accent : Theme.borderSubtle

                            ColumnLayout {
                                id: assistantCol
                                anchors.fill: parent
                                anchors.margins: Theme.spacingMD
                                spacing: Theme.spacingXS

                                TextEdit {
                                    id: assistantText
                                    objectName: "aiAssistantText_" + msgRow.index
                                    Layout.fillWidth: true
                                    readOnly: true
                                    selectByMouse: true
                                    // 流式期间用纯文本（零 Markdown 重解析、
                                    // O(N²) 整段重排消失），结束的一瞬切回
                                    // Markdown 渲染完整排版。
                                    textFormat: msgRow.entryStreaming ? TextEdit.PlainText
                                                                      : TextEdit.MarkdownText
                                    // 只在 assistant 行上持有文本。
                                    text: msgRow.entryKind === "assistant" ? msgRow.entryText : ""
                                    color: Theme.textPrimary
                                    font.pixelSize: Theme.fontSizeMD
                                    wrapMode: TextEdit.Wrap
                                }

                                Text {
                                    visible: msgRow.entryKind === "assistant" && msgRow.entryStreaming
                                    text: qsTr("正在生成回复...")
                                    color: Theme.accent
                                    font.pixelSize: Theme.fontSizeXS
                                }
                            }
                        }

                        // Streaming thinking / reasoning card（可折叠思考卡）
                        // 生成中：内嵌实时滚动预览；结束：自动折叠为“已思考
                        // X.Xs”一行，点击头部可展开完整推理文本。
                        Rectangle {
                            id: thinkingCard
                            objectName: "aiThinkingCard_" + msgRow.index
                            readonly property string headerLabel: msgRow.entryKind !== "thinking" ? ""
                                : (msgRow.entryStreaming
                                ? qsTr("正在思考...")
                                : (msgRow.durationMs >= 100
                                   ? qsTr("已思考 %1s").arg((msgRow.durationMs / 1000).toFixed(1))
                                   : qsTr("思考过程")))

                            visible: msgRow.entryKind === "thinking"
                            Layout.fillWidth: true
                            implicitHeight: thinkingCol.implicitHeight + Theme.spacingSM * 2
                            radius: Theme.radiusMD
                            color: Theme.bgInset
                            border.width: 1
                            border.color: msgRow.entryStreaming ? Theme.accent : Theme.borderSubtle

                            ColumnLayout {
                                id: thinkingCol
                                anchors.fill: parent
                                anchors.margins: Theme.spacingSM
                                spacing: Theme.spacingXS

                                Item {
                                    objectName: "aiThinkingToggle_" + msgRow.index
                                    Layout.fillWidth: true
                                    implicitHeight: thinkingLabel.implicitHeight

                                    RowLayout {
                                        anchors.fill: parent
                                        spacing: Theme.spacingSM

                                        Rectangle {
                                            id: thinkingStatusDot
                                            width: Theme.spacingSM
                                            height: Theme.spacingSM
                                            radius: width / 2
                                            color: msgRow.entryStreaming ? Theme.accent : Theme.borderSubtle
                                            // 呼吸动画只在本行确实是 thinking 且
                                            // 仍在流式时运行：长会话里隐藏委托的
                                            // 无限动画是常驻空闲 CPU 来源。
                                            SequentialAnimation on opacity {
                                                running: msgRow.entryKind === "thinking" && msgRow.entryStreaming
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
                                            color: msgRow.entryStreaming ? Theme.textSecondary : Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeXS
                                            elide: Text.ElideRight
                                        }

                                        Text {
                                            text: msgRow.collapsed ? "▸" : "▾"
                                            color: Theme.textTertiary
                                            font.pixelSize: Theme.fontSizeSM
                                        }
                                    }

                                    MouseArea {
                                        anchors.fill: parent
                                        enabled: !msgRow.entryStreaming
                                        onClicked: if (root.aiVm) root.aiVm.toggleEntryExpanded(msgRow.index)
                                    }
                                }

                                // 生成中：只保留尾部实时预览（≤72px、底对齐、
                                // 不滚动不抖动）。严格 O(1)：纯 Text 元素，只取
                                // 尾部 240 字符、最多 4 行，流式 token 永不重排
                                // 整段推理文本。
                                Text {
                                    id: thinkingPreview
                                    objectName: "aiThinkingPreview_" + msgRow.index
                                    visible: msgRow.entryKind === "thinking" && msgRow.entryStreaming
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: Math.min(72, implicitHeight)
                                    textFormat: Text.PlainText
                                    text: (msgRow.entryKind === "thinking" && msgRow.entryStreaming)
                                          ? msgRow.entryText.slice(-240) : ""
                                    maximumLineCount: 4
                                    elide: Text.ElideRight
                                    color: Theme.textSecondary
                                    font.pixelSize: Theme.fontSizeXS
                                    wrapMode: Text.Wrap
                                    verticalAlignment: Text.AlignBottom
                                    clip: true
                                }

                                // 已结束且展开：完整可读推理文本。流式或折叠期间
                                // 保持空串，0 排版开销。
                                TextEdit {
                                    id: thinkingFullText
                                    objectName: "aiThinkingFull_" + msgRow.index
                                    visible: msgRow.entryKind === "thinking"
                                             && !msgRow.entryStreaming && !msgRow.collapsed
                                    Layout.fillWidth: true
                                    readOnly: true
                                    selectByMouse: true
                                    text: (msgRow.entryKind === "thinking"
                                           && !msgRow.entryStreaming && !msgRow.collapsed)
                                          ? msgRow.entryText : ""
                                    color: Theme.textSecondary
                                    font.pixelSize: Theme.fontSizeXS
                                    wrapMode: TextEdit.Wrap
                                }
                            }
                        }

                        // Tool execution card (collapsible details) — three
                        // live states: drafting (args streaming in), running,
                        // finished (with duration).
                        Rectangle {
                            id: toolCard
                            objectName: "aiToolCard_" + msgRow.index
                            property bool expanded: false
                            property bool previewExpanded: false
                            // 派生字段全部先按 kind 短路：非 tool 行上这些绑定
                            // 恒为空/false，流式 dataChanged 不做任何字符串工作。
                            readonly property bool isToolRow: msgRow.entryKind === "tool"
                            readonly property bool isDrafting: isToolRow && msgRow.drafting
                            readonly property bool hasFinished: isToolRow && msgRow.entry.toolOk !== undefined
                            readonly property bool toolSucceeded: Boolean(msgRow.entry.toolOk)
                            readonly property string labelText: isToolRow
                                ? String(msgRow.entry.toolLabel || msgRow.entry.toolName || "") : ""
                            readonly property string detailText: isToolRow
                                ? String(msgRow.entry.toolDetail || "") : ""
                            readonly property string resultText: isToolRow
                                ? String(msgRow.entry.toolResult || msgRow.entry.toolSummary || "") : ""
                            readonly property string statusBadge: !isToolRow ? "" : (toolCard.isDrafting
                                ? (msgRow.draftBytes > 0
                                   ? qsTr("生成中 · %1 KB").arg((msgRow.draftBytes / 1024).toFixed(1))
                                   : qsTr("生成中..."))
                                : (!toolCard.hasFinished
                                   ? qsTr("执行中")
                                   : (!toolCard.toolSucceeded
                                      ? qsTr("失败")
                                      : (msgRow.durationMs >= 100
                                         ? qsTr("完成 · %1s").arg((msgRow.durationMs / 1000).toFixed(1))
                                         : qsTr("完成")))))
                            readonly property color statusColor: !isToolRow ? Theme.borderSubtle : (toolCard.isDrafting
                                ? Theme.accent
                                : (!toolCard.hasFinished
                                   ? Theme.statusWarning
                                   : (toolCard.toolSucceeded ? Theme.statusSuccess : Theme.statusError)))

                            visible: msgRow.entryKind === "tool"
                            Layout.fillWidth: true
                            implicitHeight: toolCol.implicitHeight + Theme.spacingSM * 2
                            radius: Theme.radiusMD
                            color: Theme.bgInset
                            border.width: 1
                            border.color: toolCard.isDrafting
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
                                        width: Theme.spacingSM
                                        height: Theme.spacingSM
                                        radius: Theme.radiusXS
                                        color: toolCard.statusColor
                                        SequentialAnimation on opacity {
                                            running: toolCard.isDrafting
                                            loops: Animation.Infinite
                                            NumberAnimation { to: 0.3; duration: 700; easing.type: Easing.InOutSine }
                                            NumberAnimation { to: 1.0; duration: 700; easing.type: Easing.InOutSine }
                                            onRunningChanged: if (!running) toolStatusDot.opacity = 1.0
                                        }
                                    }

                                    Text {
                                        Layout.fillWidth: true
                                        text: toolCard.labelText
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
                                        visible: toolCard.isDrafting && msgRow.draftPreview.length > 0
                                        text: toolCard.previewExpanded ? qsTr("收起") : qsTr("预览")
                                        cxStyle: CxButton.Style.Chip
                                        compact: true
                                        onClicked: toolCard.previewExpanded = !toolCard.previewExpanded
                                    }

                                    CxButton {
                                        visible: toolCard.resultText.length > 0
                                        text: toolCard.expanded ? qsTr("收起") : qsTr("详情")
                                        cxStyle: CxButton.Style.Chip
                                        compact: true
                                        onClicked: toolCard.expanded = !toolCard.expanded
                                    }
                                }

                                Text {
                                    visible: toolCard.detailText.length > 0
                                    Layout.fillWidth: true
                                    text: toolCard.detailText
                                    color: Theme.textSecondary
                                    font.pixelSize: Theme.fontSizeXS
                                    wrapMode: Text.Wrap
                                }

                                // 执行中阶段行（CAD 沙盒构建 / 四视图渲染等）。
                                Text {
                                    visible: !toolCard.isDrafting && !toolCard.hasFinished
                                             && msgRow.stageText.length > 0
                                    Layout.fillWidth: true
                                    text: msgRow.stageText
                                    color: Theme.statusWarning
                                    font.pixelSize: Theme.fontSizeXS
                                    wrapMode: Text.Wrap
                                }

                                // 生成中：参数 JSON 尾部实时预览（等宽两行）。
                                // 只在展开预览时持有尾部 ≤200 字符，其余状态
                                // 空串零开销。
                                Text {
                                    visible: toolCard.isDrafting && toolCard.previewExpanded
                                             && msgRow.draftPreview.length > 0
                                    Layout.fillWidth: true
                                    text: (toolCard.isDrafting && toolCard.previewExpanded
                                           && msgRow.draftPreview.length > 0)
                                          ? msgRow.draftPreview.slice(-200) : ""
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
                                    color: Theme.textTertiary
                                    font.pixelSize: Theme.fontSizeXS
                                    font.family: Theme.fontMono
                                    wrapMode: Text.Wrap
                                }
                            }
                        }

                        // Destructive-action permission confirmation card
                        Rectangle {
                            id: permCard
                            // 全部派生字段按 kind 短路（同 toolCard）。
                            readonly property bool isPermRow: msgRow.entryKind === "permission"
                            readonly property int callId: isPermRow ? Number(msgRow.entry.callId || 0) : 0
                            readonly property bool isPending: isPermRow && Boolean(msgRow.entry.pending)
                            readonly property bool isGranted: Boolean(msgRow.entry.granted)
                            readonly property string labelText: isPermRow
                                ? String(msgRow.entry.toolLabel || msgRow.entry.toolName || "") : ""
                            readonly property string detailText: isPermRow
                                ? String(msgRow.entry.toolDetail || "") : ""
                            readonly property string riskMessage: isPermRow
                                ? String(msgRow.entry.riskText || qsTr("此操作会修改或清除当前状态，请确认是否继续。")) : ""

                            visible: msgRow.entryKind === "permission"
                            Layout.fillWidth: true
                            implicitHeight: permCol.implicitHeight + Theme.spacingMD * 2
                            radius: Theme.radiusMD
                            color: Theme.bgWarningSubtle
                            border.width: 1
                            border.color: Theme.statusWarning

                            ColumnLayout {
                                id: permCol
                                anchors.fill: parent
                                anchors.margins: Theme.spacingMD
                                spacing: Theme.spacingSM

                                Text {
                                    Layout.fillWidth: true
                                    text: qsTr("需要确认：") + permCard.labelText
                                    color: Theme.textPrimary
                                    font.pixelSize: Theme.fontSizeMD
                                    font.bold: true
                                    wrapMode: Text.Wrap
                                }

                                Text {
                                    visible: permCard.detailText.length > 0
                                    Layout.fillWidth: true
                                    text: permCard.detailText
                                    color: Theme.textSecondary
                                    font.pixelSize: Theme.fontSizeSM
                                    wrapMode: Text.Wrap
                                }

                                Text {
                                    Layout.fillWidth: true
                                    text: permCard.riskMessage
                                    color: Theme.textSecondary
                                    font.pixelSize: Theme.fontSizeSM
                                    wrapMode: Text.Wrap
                                }

                                RowLayout {
                                    visible: permCard.isPending
                                    Layout.fillWidth: true
                                    spacing: Theme.spacingSM

                                    CxButton {
                                        text: qsTr("允许执行")
                                        cxStyle: CxButton.Style.Danger
                                        compact: true
                                        onClicked: if (root.aiVm) root.aiVm.answerPermission(permCard.callId, true)
                                    }

                                    CxButton {
                                        text: qsTr("拒绝")
                                        cxStyle: CxButton.Style.Secondary
                                        compact: true
                                        onClicked: if (root.aiVm) root.aiVm.answerPermission(permCard.callId, false)
                                    }

                                    Item { Layout.fillWidth: true }
                                }

                                Text {
                                    visible: !permCard.isPending
                                    text: permCard.isGranted ? qsTr("已允许执行") : qsTr("已拒绝该操作")
                                    color: permCard.isGranted ? Theme.statusSuccess : Theme.statusError
                                    font.pixelSize: Theme.fontSizeSM
                                    font.bold: true
                                }
                            }
                        }

                        // Error banner card
                        Rectangle {
                            visible: msgRow.entryKind === "error"
                            Layout.fillWidth: true
                            implicitHeight: errorText.implicitHeight + Theme.spacingMD * 2
                            radius: Theme.radiusMD
                            color: Theme.bgErrorSubtle
                            border.width: 1
                            border.color: Theme.statusError

                            Text {
                                id: errorText
                                anchors.fill: parent
                                anchors.margins: Theme.spacingMD
                                text: msgRow.entryKind === "error" ? msgRow.entryText : ""
                                color: Theme.statusError
                                font.pixelSize: Theme.fontSizeSM
                                wrapMode: Text.Wrap
                            }
                        }
                    }
                }
            }
        }

        // ── Live activity bar（底部实时活动条）─────────────────────────────
        // 发送即刻出现：呼吸陶土指示点 + 当前阶段文案 + 计时 + 紧凑停止。
        Rectangle {
            id: activityBar
            objectName: "aiLiveActivityBar"
            readonly property real busyStartedAtMs: root.busyStartedAtMs
            property string elapsedText: "0.0s"

            visible: root.isBusy && !root.needsApiKey
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacingMD
            Layout.rightMargin: Theme.spacingMD
            Layout.bottomMargin: visible ? Theme.spacingSM : 0
            implicitHeight: activityRow.implicitHeight + Theme.spacingSM * 2
            radius: Theme.radiusMD
            color: Theme.bgInset
            border.width: 1
            border.color: Theme.borderSubtle

            Timer {
                running: root.isBusy && activityBar.visible
                interval: 200
                repeat: true
                triggeredOnStart: true
                onTriggered: {
                    if (activityBar.busyStartedAtMs > 0)
                        activityBar.elapsedText =
                            ((Date.now() - activityBar.busyStartedAtMs) / 1000).toFixed(1) + "s"
                }
            }

            RowLayout {
                id: activityRow
                anchors.fill: parent
                anchors.margins: Theme.spacingSM
                anchors.leftMargin: Theme.spacingMD
                anchors.rightMargin: Theme.spacingSM
                spacing: Theme.spacingSM

                Rectangle {
                    id: activityStatusDot
                    width: Theme.spacingSM
                    height: Theme.spacingSM
                    radius: width / 2
                    color: Theme.accent
                    SequentialAnimation on opacity {
                        running: activityBar.visible
                        loops: Animation.Infinite
                        NumberAnimation { to: 0.3; duration: 700; easing.type: Easing.InOutSine }
                        NumberAnimation { to: 1.0; duration: 700; easing.type: Easing.InOutSine }
                        onRunningChanged: if (!running) activityStatusDot.opacity = 1.0
                    }
                }

                Text {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    text: (root.aiVm && String(root.aiVm.activityText || "").length > 0)
                          ? root.aiVm.activityText : qsTr("处理中...")
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeSM
                    elide: Text.ElideRight
                }

                Text {
                    text: activityBar.elapsedText
                    color: Theme.textTertiary
                    font.pixelSize: Theme.fontSizeXS
                    font.family: Theme.fontMono
                }

                CxButton {
                    objectName: "aiLiveActivityStopButton"
                    text: qsTr("停止")
                    cxStyle: CxButton.Style.Danger
                    compact: true
                    onClicked: if (root.aiVm) root.aiVm.cancelTurn()
                }
            }
        }

        // ── Interactive Parametric CAD Card (auto-shown for build123d parts) ─
        CadParametricCard {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacingMD
            Layout.rightMargin: Theme.spacingMD
            Layout.bottomMargin: visible ? Theme.spacingSM : 0
        }

        // ── Bottom composer ──────────────────────────────────────────────────
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: composerLayout.implicitHeight + Theme.spacingMD * 2
            color: Theme.bgSurface

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 1
                color: Theme.borderSubtle
            }

            ColumnLayout {
                id: composerLayout
                anchors.fill: parent
                anchors.margins: Theme.spacingMD
                spacing: Theme.spacingSM

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: Math.min(Theme.controlHeightXL * 2 + Theme.spacingLG,
                                             Math.max(Theme.controlHeightLG + Theme.spacingSM,
                                                      composerInput.contentHeight + Theme.spacingMD * 2))
                    radius: Theme.radiusMD
                    color: Theme.bgInset
                    border.width: 1
                    border.color: composerInput.activeFocus ? Theme.borderFocus : Theme.borderInput

                    Flickable {
                        anchors.fill: parent
                        anchors.margins: Theme.spacingSM
                        contentWidth: width
                        contentHeight: composerInput.contentHeight
                        clip: true

                        TextArea {
                            id: composerInput
                            width: parent.width
                            placeholderText: root.isAvailable
                                             ? qsTr("输入指令（Enter 发送，Shift+Enter 换行）...")
                                             : qsTr("请先在偏好设置中配置并启用 AI 助手")
                            placeholderTextColor: Theme.textDisabled
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeMD
                            wrapMode: TextArea.Wrap
                            background: null
                            enabled: root.isAvailable && !root.isBusy
                            Keys.onPressed: (event) => {
                                if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                                        && !(event.modifiers & Qt.ShiftModifier)) {
                                    event.accepted = true
                                    root.sendPrompt(composerInput.text)
                                }
                            }
                        }
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingSM

                    Text {
                        Layout.fillWidth: true
                        text: root.isBusy ? qsTr("点击停止可中止当前对话") : qsTr("直连模型端点 · 本地原生工具执行")
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSizeXS
                        elide: Text.ElideRight
                    }

                    CxButton {
                        visible: root.isBusy
                        text: qsTr("停止")
                        cxStyle: CxButton.Style.Danger
                        compact: true
                        onClicked: if (root.aiVm) root.aiVm.cancelTurn()
                    }

                    CxButton {
                        visible: !root.isBusy
                        text: qsTr("发送")
                        cxStyle: CxButton.Style.Primary
                        compact: true
                        enabled: root.isAvailable && composerInput.text.trim().length > 0
                        onClicked: root.sendPrompt(composerInput.text)
                    }
                }
            }
        }
    }

    // ── 左缘拖拽调宽手柄 ──────────────────────────────────────────────────
    // 拖拽数学：手柄骑在被调宽的面板左缘上，锚点布局在 polish 阶段生效，
    // 直接累加局部 mouse.x 会把已应用的重排回读进增量（甚至冻结或发散）。
    // 这里逐事件用 mapToItem 实测手柄在窗口场景坐标里的漂移量补偿局部
    // 读数：dragDelta = 应用宽度增量 − 手柄局部 x 增量，无论锚点是否滞后
    // 一帧都严格等于鼠标在窗口坐标里的净位移。左拖增宽、右拖减窄。
    Item {
        id: resizeHandle
        objectName: "aiChatResizeHandle"
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 8
        z: 20

        // Subtle terracotta accent line, hover/drag affordance only.
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: parent.top
            anchors.topMargin: Theme.spacingXXL
            anchors.bottom: parent.bottom
            anchors.bottomMargin: Theme.spacingXXL
            width: 2
            radius: Theme.radiusSM
            color: Theme.accent
            opacity: resizeMa.pressed ? 0.9 : (resizeMa.containsMouse ? 0.5 : 0)
            Behavior on opacity { NumberAnimation { duration: 120 } }
        }

        // Small centered drag grip pill.
        Rectangle {
            anchors.centerIn: parent
            width: Theme.spacingMD
            height: 3
            radius: Theme.radiusSM
            color: Theme.accent
            opacity: resizeMa.pressed ? 1 : (resizeMa.containsMouse ? 0.75 : 0)
            Behavior on opacity { NumberAnimation { duration: 120 } }
        }

        MouseArea {
            id: resizeMa
            anchors.fill: parent
            hoverEnabled: true
            acceptedButtons: Qt.LeftButton
            cursorShape: Qt.SplitHCursor

            property real lastLocalX: 0
            property real lastEdgeSceneX: 0

            onPressed: (mouse) => {
                lastLocalX = mouse.x
                lastEdgeSceneX = resizeHandle.mapToItem(null, 0, 0).x
            }
            onPositionChanged: (mouse) => {
                if (!pressed)
                    return
                const edgeSceneX = resizeHandle.mapToItem(null, 0, 0).x
                const dragDelta = (lastEdgeSceneX - edgeSceneX) - (mouse.x - lastLocalX)
                lastLocalX = mouse.x
                lastEdgeSceneX = edgeSceneX
                if (dragDelta !== 0)
                    root.widthChangeRequested(root.width + dragDelta)
            }
            onDoubleClicked: root.widthChangeRequested(360)
        }
    }
}
