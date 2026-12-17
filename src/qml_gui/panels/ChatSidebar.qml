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
    readonly property var messageList: aiVm ? aiVm.messages : []
    readonly property bool isBusy: aiVm ? Boolean(aiVm.busy) : false
    readonly property bool isAvailable: aiVm ? Boolean(aiVm.available) : false
    readonly property bool isEnabled: aiVm ? Boolean(aiVm.enabled) : false
    readonly property bool needsApiKey: !!(Backend && Backend.aiControlActive) && !root.isEnabled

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

    color: Theme.bgPanel
    border.width: 1
    border.color: Theme.borderSubtle

    function sendPrompt(rawText) {
        if (!root.aiVm)
            return
        const trimmed = String(rawText || "").trim()
        if (trimmed.length === 0)
            return
        if (root.aiVm.sendMessage(trimmed))
            composerInput.text = ""
    }

    function scrollToLatest() {
        if (messageView.count > 0)
            Qt.callLater(function () { messageView.positionViewAtEnd() })
    }

    Connections {
        target: root.aiVm
        function onMessagesChanged() { root.scrollToLatest() }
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
                    width: Theme.spacingMD
                    height: Theme.spacingMD
                    radius: Theme.radiusSM
                    color: root.isBusy
                           ? Theme.statusWarning
                           : (root.isAvailable ? Theme.statusSuccess : Theme.textDisabled)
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
                              ? qsTr("处理中...")
                              : (root.isAvailable ? qsTr("就绪") : qsTr("未配置"))
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSizeSM
                        wrapMode: Text.Wrap
                    }
                }

                CxButton {
                    text: qsTr("清空")
                    cxStyle: CxButton.Style.Chip
                    compact: true
                    enabled: root.messageList.length > 0 && !root.isBusy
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
                visible: root.needsApiKey || root.messageList.length === 0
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
                anchors.fill: parent
                anchors.leftMargin: Theme.spacingMD
                anchors.rightMargin: Theme.spacingMD
                anchors.topMargin: Theme.spacingMD
                anchors.bottomMargin: Theme.spacingMD
                visible: !root.needsApiKey && root.messageList.length > 0
                clip: true
                spacing: Theme.spacingMD
                model: root.messageList
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                delegate: Item {
                    id: msgRow
                    required property var modelData
                    readonly property string entryKind: String(modelData.kind || "")
                    readonly property string entryText: String(modelData.text || "")
                    readonly property bool entryStreaming: Boolean(modelData.streaming)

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
                                text: msgRow.entryText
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
                                    Layout.fillWidth: true
                                    readOnly: true
                                    selectByMouse: true
                                    textFormat: TextEdit.MarkdownText
                                    text: msgRow.entryText
                                    color: Theme.textPrimary
                                    font.pixelSize: Theme.fontSizeMD
                                    wrapMode: TextEdit.Wrap
                                }

                                Text {
                                    visible: msgRow.entryStreaming
                                    text: qsTr("正在生成回复...")
                                    color: Theme.accent
                                    font.pixelSize: Theme.fontSizeXS
                                }
                            }
                        }

                        // Tool execution card (collapsible details)
                        Rectangle {
                            id: toolCard
                            property bool expanded: false
                            readonly property bool hasFinished: msgRow.modelData.toolOk !== undefined
                            readonly property bool toolSucceeded: Boolean(msgRow.modelData.toolOk)
                            readonly property string labelText: String(msgRow.modelData.toolLabel || msgRow.modelData.toolName || "")
                            readonly property string detailText: String(msgRow.modelData.toolDetail || "")
                            readonly property string resultText: String(msgRow.modelData.toolResult || msgRow.modelData.toolSummary || "")

                            visible: msgRow.entryKind === "tool"
                            Layout.fillWidth: true
                            implicitHeight: toolCol.implicitHeight + Theme.spacingSM * 2
                            radius: Theme.radiusMD
                            color: Theme.bgInset
                            border.width: 1
                            border.color: toolCard.hasFinished
                                          ? (toolCard.toolSucceeded ? Theme.borderSubtle : Theme.statusError)
                                          : Theme.statusWarning

                            ColumnLayout {
                                id: toolCol
                                anchors.fill: parent
                                anchors.margins: Theme.spacingSM
                                spacing: Theme.spacingXS

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: Theme.spacingSM

                                    Rectangle {
                                        width: Theme.spacingSM
                                        height: Theme.spacingSM
                                        radius: Theme.radiusXS
                                        color: toolCard.hasFinished
                                               ? (toolCard.toolSucceeded ? Theme.statusSuccess : Theme.statusError)
                                               : Theme.statusWarning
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
                                        text: toolCard.hasFinished
                                              ? (toolCard.toolSucceeded ? qsTr("完成") : qsTr("失败"))
                                              : qsTr("执行中")
                                        color: toolCard.hasFinished
                                               ? (toolCard.toolSucceeded ? Theme.statusSuccess : Theme.statusError)
                                               : Theme.statusWarning
                                        font.pixelSize: Theme.fontSizeXS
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
                            readonly property int callId: Number(msgRow.modelData.callId || 0)
                            readonly property bool isPending: Boolean(msgRow.modelData.pending)
                            readonly property bool isGranted: Boolean(msgRow.modelData.granted)
                            readonly property string labelText: String(msgRow.modelData.toolLabel || msgRow.modelData.toolName || "")
                            readonly property string detailText: String(msgRow.modelData.toolDetail || "")
                            readonly property string riskMessage: String(msgRow.modelData.riskText || qsTr("此操作会修改或清除当前状态，请确认是否继续。"))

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
                                text: msgRow.entryText
                                color: Theme.statusError
                                font.pixelSize: Theme.fontSizeSM
                                wrapMode: Text.Wrap
                            }
                        }
                    }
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
}
