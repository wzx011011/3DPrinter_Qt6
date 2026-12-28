import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import Qt.labs.qmlmodels
import OWzx

// ChatSidebar.qml -- Pure native QtQuick AI assistant sidebar bound to
// Backend.aiViewModel (OWzx::NativeAiAgentRuntime): zero embedded browser,
// zero external Python. Transcript rows go through a DelegateChooser keyed
// on the model's "kind" role, so each row instantiates ONLY the matching
// panels/chat/*.qml card (formerly six hidden card subtrees per row).
// The per-card streaming invariants (240-char thinking preview, 200-char
// draft preview, PlainText-while-streaming, visible-only animations) live
// in those components now.
Rectangle {
    id: root

    readonly property var aiVm: Backend ? Backend.aiViewModel : null
    readonly property int messageCount: aiVm ? aiVm.messageCount : 0
    readonly property bool isBusy: aiVm ? Boolean(aiVm.busy) : false
    readonly property bool isAvailable: aiVm ? Boolean(aiVm.available) : false
    readonly property bool isEnabled: aiVm ? Boolean(aiVm.enabled) : false
    readonly property bool localMode: !!(Backend && Backend.settingsViewModel && Backend.settingsViewModel.aiLocal)
    readonly property bool localCad: root.localMode && localTask.currentIndex === 1
    readonly property var referenceImages: aiVm ? aiVm.referenceImages : []
    readonly property string referenceError: aiVm ? aiVm.referenceError : ""
    readonly property bool referenceLoading: aiVm ? aiVm.referenceLoading : false
    readonly property string referenceDestination: aiVm ? aiVm.referenceDestination : ""
    readonly property bool canUseReferences: root.isAvailable && !root.localCad
        && Boolean(root.aiVm && root.aiVm.referenceCapable)
    readonly property bool referenceDraftActive: referenceImages.length > 0
        || referenceLoading || referenceError.length > 0
    readonly property bool needsApiKey: !!(Backend && Backend.aiControlActive) && !root.isEnabled
    // 打印失败照片排障 entry gate: honest capability from the photo service
    // (VisionReady) AND a live assistant. The card flow refuses with reasons
    // for every other state; the entry simply stays hidden here.
    readonly property bool isPhotoEntryAvailable: root.isAvailable
        && Boolean(root.aiVm && root.aiVm.photoTroubleshootCapable)
    readonly property int turnDepth: (root.aiVm && root.aiVm.turnDepth !== undefined)
        ? Number(root.aiVm.turnDepth) : 0
    readonly property string latestPendingStageId: {
        const msgs = root.aiVm ? root.aiVm.messages : null
        if (!msgs || msgs.length === 0)
            return ""
        for (let i = msgs.length - 1; i >= 0; --i) {
            const m = msgs[i]
            if (m && String(m.kind || "") === "cad_stage"
                    && String(m.stagedState || "pending") === "pending") {
                return String(m.stagedId || "")
            }
        }
        return ""
    }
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
        if (!root.aiVm || root.referenceDraftActive)
            return
        const trimmed = String(rawText || "").trim()
        if (trimmed.length === 0)
            return
        if (root.localCad ? root.aiVm.sendLocalCad(trimmed) : root.aiVm.sendMessage(trimmed)) {
            finishPrompt()
        }
    }

    function finishPrompt() {
        composerInput.text = ""
        messageView.stickToBottom = true
        Qt.callLater(function () { messageView.pinToBottom() })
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
                    Layout.preferredWidth: Theme.spacingMD
                    Layout.preferredHeight: Theme.spacingMD
                    radius: Theme.radiusSM
                    color: root.isBusy
                           ? Theme.statusWarning
                           : (root.isAvailable ? Theme.statusSuccess : Theme.textDisabled)
                    // 呼吸提示：忙碌时状态点轻微脉动，静置时保持不透明。
                    SequentialAnimation on opacity {
                        running: root.isBusy && headerStatusDot.visible && !Theme.reducedMotion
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

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: Theme.spacingXS

                        Text {
                            text: qsTr("AI 助手")
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeLG
                            font.bold: true
                        }

                        Rectangle {
                            objectName: "aiTurnRoundBadge"
                            visible: root.isBusy && root.turnDepth > 0
                            implicitWidth: turnRoundText.implicitWidth + 10
                            implicitHeight: 18
                            radius: Theme.radiusSM
                            color: Theme.bgInset
                            border.width: 1
                            border.color: Theme.borderSubtle

                            Text {
                                id: turnRoundText
                                anchors.centerIn: parent
                                text: qsTr("第 %1 轮").arg(root.turnDepth)
                                color: Theme.textSecondary
                                font.pixelSize: Theme.fontSizeXS
                                font.bold: true
                            }
                        }

                        Item { Layout.fillWidth: true }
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
                    objectName: "vibeEntry"
                    text: qsTr("Vibe 3D")
                    compact: true
                    cxStyle: CxButton.Style.Chip
                    enabled: !root.isBusy
                    toolTipText: root.isBusy ? qsTr("当前 AI 回复完成后可打开 Vibe 3D") : qsTr("打开 Vibe 3D 局部重塑")
                    onClicked: Backend.vibe3D.open()
                }

                CxButton {
                    text: qsTr("清空")
                    cxStyle: CxButton.Style.Chip
                    compact: true
                    enabled: root.messageCount > 0 && !root.isBusy
                    toolTipText: root.isBusy ? qsTr("AI 回复进行中，停止后可清空对话")
                               : (root.messageCount === 0 ? qsTr("当前没有对话记录") : qsTr("清空对话记录"))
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

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Theme.spacingSM
            visible: root.localMode && root.isAvailable
            CxComboBox {
                id: localTask
                objectName: "localAiTask"
                Layout.fillWidth: true
                model: [qsTr("本地助手"), qsTr("参数化建模")]
                enabled: !root.isBusy
                Accessible.name: qsTr("本地模型任务")
                currentIndex: 0
            }
            CxButton {
                text: qsTr("设置")
                compact: true
                cxStyle: CxButton.Style.Secondary
                onClicked: root.openAiPreferencesRequested()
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
                        text: qsTr("AI 切片助手")
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeLG
                        font.bold: true
                        wrapMode: Text.Wrap
                    }

                    Text {
                        Layout.fillWidth: true
                        visible: !root.needsApiKey
                        text: root.localMode && root.isAvailable
                              ? (root.localCad ? qsTr("描述零件和尺寸。本地模型生成的代码会在 CAD 沙箱中运行。")
                                               : qsTr("可直接提问、建模、编辑或切片。本地助手执行修改前会请你确认。"))
                              : root.isAvailable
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
                                text: root.localMode ? qsTr("本地模型尚未就绪") : qsTr("请检查 AI 服务地址和密钥")
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontSizeMD
                                font.bold: true
                                wrapMode: Text.Wrap
                            }

                            Text {
                                Layout.fillWidth: true
                                text: root.localMode ? Backend.localAi.status : qsTr("填写 API Key 或使用本地服务地址后即可与 AI 助手对话。")
                                color: Theme.textSecondary
                                font.pixelSize: Theme.fontSizeSM
                                wrapMode: Text.Wrap
                            }

                            CxButton {
                                objectName: "chatDownloadModel"
                                visible: root.localMode && Backend.localAi.canDownload
                                text: qsTr("下载 %1").arg(Backend.localAi.labels[Backend.localAi.models.indexOf(Backend.settingsViewModel.aiLocalModel)] || "")
                                compact: true
                                onClicked: Backend.localAi.download()
                            }
                            CxButton {
                                visible: root.localMode && Backend.localAi.canCancel
                                text: qsTr("取消下载") + " " + Math.round(Backend.localAi.progress * 100) + "%"
                                compact: true
                                onClicked: Backend.localAi.cancel()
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
                        model: root.localMode
                               ? (root.localCad ? [qsTr("做一个外径 40 mm、内径 16 mm、厚 4 mm 的垫圈，内径可调。")]
                                                : [qsTr("如何减少 PLA 打印时的拉丝？")])
                               : root.aiVm ? root.aiVm.suggestionPrompts : []
                        // UI-review fix (2026-12-19): when the assistant is
                        // unavailable (no API key / disabled), the chips looked
                        // fully clickable — same tint, hover border, pointing
                        // cursor — while the MouseArea silently ignored the
                        // click. Dim them and drop the pointer cursor so the
                        // disabled state reads before the click.
                        delegate: Rectangle {
                            id: suggestionCard
                            required property int index
                            required property var modelData
                            readonly property bool _clickable: root.isAvailable && !root.isBusy
                            Layout.fillWidth: true
                            implicitHeight: suggestionText.implicitHeight + Theme.spacingMD * 2
                            radius: Theme.radiusMD
                            opacity: _clickable ? 1.0 : 0.45
                            color: suggestionMa.containsMouse && _clickable ? Theme.bgHover : Theme.bgCard
                            border.width: 1
                            border.color: suggestionMa.containsMouse && _clickable ? Theme.borderActive : Theme.borderSubtle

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
                                cursorShape: suggestionCard._clickable ? Qt.PointingHandCursor : Qt.ArrowCursor
                                enabled: suggestionCard._clickable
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
                // 长会话（200+ 行）保守复用窗口：只留一屏出头的离屏委托。
                cacheBuffer: 400
                // QAbstractListModel：流式 token 只对末行 dataChanged，委托
                // 原地更新，绝不逐 token 重置模型重建全部委托。
                model: root.aiVm ? root.aiVm.messageModel : null
                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                // ── flicker-free sticky bottom ─────────────────────────────
                // 内容增高时只在吸附状态下平移 contentY（绝不做模型重置或
                // 连发 positionViewAtEnd）；上滑距底 >24px 解除吸附，回到
                // 底部 24px 内或发送时重新吸附。pinning 屏蔽自身 contentY
                // 赋值的回环判定。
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

                // ── kind-keyed exact delegation ────────────────────────────
                // 只实例化与行 kind 匹配的那一张卡；未知 kind 保持旧行为
                // （零高度空行）。
                delegate: DelegateChooser {
                    role: "kind"

                    DelegateChoice {
                        roleValue: "user"
                        delegate: AiMessageBubble {}
                    }

                    DelegateChoice {
                        roleValue: "assistant"
                        delegate: AiMessageBubble {}
                    }

                    DelegateChoice {
                        roleValue: "error"
                        delegate: AiMessageBubble {}
                    }

                    DelegateChoice {
                        roleValue: "thinking"
                        delegate: AiThinkingCard { aiVm: root.aiVm }
                    }

                    DelegateChoice {
                        roleValue: "tool"
                        delegate: AiToolCard {}
                    }

                    DelegateChoice {
                        roleValue: "permission"
                        delegate: AiPermissionCard { aiVm: root.aiVm }
                    }

                    DelegateChoice {
                        roleValue: "cad_stage"
                        delegate: AiCadStageCard {
                            aiVm: root.aiVm
                            latestPendingStageId: root.latestPendingStageId
                        }
                    }

                    // 打印失败照片排障: consent -> structured diagnosis ->
                    // slice_doctor parameter confirmation. Exactly one card
                    // instantiates per row kind.
                    DelegateChoice {
                        roleValue: "photo_consent"
                        delegate: AiPhotoConsentCard { aiVm: root.aiVm }
                    }

                    DelegateChoice {
                        roleValue: "photo_diagnosis"
                        delegate: AiPhotoDiagnosisCard { aiVm: root.aiVm }
                    }

                    DelegateChoice {
                        roleValue: "slice_doctor"
                        delegate: AiSliceDoctorCard { aiVm: root.aiVm }
                    }

                    // (切片医生 Before/After 离线报告已拆分到
                    // SliceDoctorViewModel：独立于对话生命周期，不再进入
                    // 转录流；由切片域的 SliceReportDrawer 渲染。)

                    DelegateChoice {
                        // Unknown kind: zero-height row (all former cards were
                        // hidden on such rows, so nothing changes visually).
                        delegate: Item { implicitHeight: 0 }
                    }
                }
            }
        }

        // ── Live activity bar（底部实时活动条）─────────────────────────────
        AiLiveActivityBar {
            id: liveActivityBar
            aiVm: root.aiVm
            isBusy: root.isBusy
            needsApiKey: root.needsApiKey
            busyStartedAtMs: root.busyStartedAtMs
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacingMD
            Layout.rightMargin: Theme.spacingMD
            Layout.bottomMargin: liveActivityBar.visible ? Theme.spacingSM : 0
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

                Flow {
                    objectName: "aiReferenceThumbnails"
                    Layout.fillWidth: true
                    visible: root.referenceImages.length > 0
                    spacing: Theme.spacingSM

                    Repeater {
                        model: root.referenceImages
                        delegate: Rectangle {
                            id: referenceThumbnail
                            required property int index
                            required property string modelData
                            objectName: "aiReferenceThumbnail" + index
                            width: Math.min(84, Math.floor((parent.width - 3 * Theme.spacingSM) / 4))
                            height: width
                            radius: Theme.radiusSM
                            color: Theme.bgInset
                            border.color: Theme.borderInput

                            Image {
                                anchors.fill: parent
                                anchors.margins: Theme.spacingXS
                                source: referenceThumbnail.modelData
                                fillMode: Image.PreserveAspectFit
                                cache: false
                            }

                            CxButton {
                                objectName: "aiRemoveReferenceImage" + referenceThumbnail.index
                                anchors.top: parent.top
                                anchors.right: parent.right
                                width: 22
                                height: 22
                                leftPadding: 0
                                rightPadding: 0
                                text: "×"
                                compact: true
                                cxStyle: CxButton.Style.Secondary
                                toolTipText: qsTr("移除参考图 %1").arg(referenceThumbnail.index + 1)
                                Accessible.name: toolTipText
                                onClicked: root.aiVm.removeReferenceImage(referenceThumbnail.index)
                            }
                        }
                    }
                }

                Text {
                    objectName: "aiReferenceDestination"
                    Layout.fillWidth: true
                    visible: root.referenceImages.length > 0
                    text: root.canUseReferences && root.referenceDestination.length > 0
                          ? qsTr("参考图将发送给 %1").arg(root.referenceDestination)
                          : qsTr("当前模式或模型无法接收参考图")
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeSM
                }

                Text {
                    objectName: "aiReferenceError"
                    Layout.fillWidth: true
                    visible: root.referenceError.length > 0
                    text: root.referenceError
                    textFormat: Text.PlainText
                    wrapMode: Text.Wrap
                    color: Theme.statusError
                    font.pixelSize: Theme.fontSizeSM
                }

                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: Math.min(Theme.controlHeightXL * 2 + Theme.spacingLG,
                                             Math.max(Theme.controlHeightLG + Theme.spacingSM,
                                                      composerInput.contentHeight + Theme.spacingMD * 2))
                    radius: Theme.radiusMD
                    color: Theme.bgInset
                    border.width: 1
                    border.color: composerInput.activeFocus || referenceDrop.containsDrag
                                  ? Theme.borderFocus : Theme.borderInput

                    Flickable {
                        anchors.fill: parent
                        anchors.margins: Theme.spacingSM
                        contentWidth: width
                        contentHeight: composerInput.contentHeight
                        clip: true

                        TextArea {
                            objectName: "aiComposerInput"
                            id: composerInput
                            width: parent.width
                            placeholderText: !root.isAvailable
                                             ? qsTr("请先在偏好设置中配置并启用 AI 助手")
                                             : root.referenceDraftActive
                                               ? qsTr("描述要根据参考图制作的模型…")
                                               : qsTr("输入指令（Enter 发送，Shift+Enter 换行）...")
                            placeholderTextColor: Theme.textDisabled
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeMD
                            wrapMode: TextArea.Wrap
                            background: null
                            enabled: root.isAvailable
                            Keys.onShortcutOverride: (event) => {
                                if (event.matches(StandardKey.Paste))
                                    event.accepted = true
                            }
                            Keys.onPressed: (event) => {
                                if (event.matches(StandardKey.Paste)) {
                                    event.accepted = !root.isBusy && root.aiVm.pasteReferenceImage()
                                    return
                                }
                                if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                                        && !(event.modifiers & Qt.ShiftModifier)) {
                                    event.accepted = true
                                    if (!root.isBusy)
                                        root.sendPrompt(composerInput.text)
                                }
                            }
                        }
                    }

                    DropArea {
                        id: referenceDrop
                        objectName: "aiReferenceDropArea"
                        anchors.fill: parent
                        enabled: root.isAvailable && !root.isBusy
                        keys: ["text/uri-list"]
                        onEntered: (drag) => {
                            drag.accepted = false
                            if (!drag.hasUrls || !(drag.supportedActions & Qt.CopyAction))
                                return
                            const imageFile = /^file:\/\/.*\.(jpe?g|png|webp|bmp|gif|heic|heif|tiff?|avif)$/i
                            for (let i = 0; i < drag.urls.length; ++i) {
                                if (imageFile.test(String(drag.urls[i]))) {
                                    drag.accepted = true
                                    return
                                }
                            }
                        }
                        onDropped: (drop) => {
                            root.aiVm.addReferenceFiles(drop.urls)
                            drop.accept(Qt.CopyAction)
                        }
                    }
                }

                Flow {
                    Layout.fillWidth: true
                    spacing: Theme.spacingSM
                    CxButton {
                        objectName: "multiViewEntry"
                        enabled: !root.isBusy && Backend.canImport
                        text: qsTr("多视角重建")
                        compact: true
                        cxStyle: CxButton.Style.Secondary
                        onClicked: Backend.multiView.open()
                    }

                    CxButton {
                        objectName: "aiAddReferenceImages"
                        visible: root.canUseReferences
                        enabled: !root.isBusy && !root.referenceLoading && root.referenceImages.length < 4
                        text: qsTr("添加建模参考图")
                        toolTipText: qsTr("可选择、拖入或粘贴图片，最多 4 张")
                        cxStyle: CxButton.Style.Secondary
                        compact: true
                        onClicked: referenceFileDialog.open()
                    }

                    CxButton {
                        objectName: "aiClearReferenceImages"
                        visible: root.referenceError.length > 0 || root.referenceLoading
                        text: qsTr("清除参考图")
                        cxStyle: CxButton.Style.Secondary
                        compact: true
                        onClicked: root.aiVm.clearReferenceImages()
                    }

                    CxButton {
                        objectName: "aiSendReferenceImages"
                        visible: root.referenceImages.length > 0
                        enabled: root.canUseReferences && !root.isBusy && !root.referenceLoading
                            && root.referenceError.length === 0
                            && root.referenceDestination.length > 0 && composerInput.text.trim().length > 0
                        text: qsTr("发送参考图")
                        cxStyle: CxButton.Style.Primary
                        compact: true
                        onClicked: {
                            if (root.aiVm.sendReferenceMessage(composerInput.text.trim()))
                                root.finishPrompt()
                        }
                    }

                    Text {
                        objectName: "aiReferenceLoading"
                        visible: root.referenceLoading
                        text: qsTr("正在读取参考图…")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeSM
                    }
                }

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacingSM

                    // ── 按请求控制深度思考（docs/ai-control.md）──────────────
                    // 粘性选择器，发送时生效并保持到更改为止："默认" 跟随模型
                    // 家族缺省（GLM Flash 快速回答、Claude 带预算的扩展思考），
                    // "深度"/"快速" 逐请求覆盖。模型或后端协议不支持时按钮
                    // 禁用并直接显示不支持状态，不渲染无效开关。
                    CxButton {
                        id: thinkingButton
                        objectName: "aiThinkingModeButton"
                        visible: thinkingSupported || (!root.referenceDraftActive && !root.isBusy)
                        readonly property bool thinkingSupported: Boolean(root.aiVm) && Boolean(root.aiVm.thinkingSupported)
                        readonly property string thinkingChoice: root.aiVm ? String(root.aiVm.thinkingChoice || "auto") : "auto"
                        text: !thinkingSupported
                              ? qsTr("思考：不支持")
                              : qsTr("思考：%1").arg(thinkingChoice === "deep" ? qsTr("深度")
                                                     : thinkingChoice === "fast" ? qsTr("快速")
                                                     : qsTr("默认"))
                        cxStyle: CxButton.Style.Chip
                        compact: true
                        enabled: root.isAvailable && thinkingSupported
                        toolTipText: !thinkingSupported
                                     ? qsTr("当前模型或后端协议不支持深度思考控制")
                                     : thinkingChoice === "deep"
                                       ? qsTr("深度思考已选：后续请求将开启深度思考")
                                       : thinkingChoice === "fast"
                                         ? qsTr("快速回答已选：后续请求跳过深度思考")
                                         : qsTr("跟随模型默认：GLM 默认快速回答，Claude 扩展思考带预算")
                        onClicked: thinkingMenu.popup(thinkingButton, 0,
                                                      thinkingButton.height + Theme.spacingXS)
                    }

                    Text {
                        Layout.fillWidth: true
                        visible: !root.referenceDraftActive || root.isBusy
                        text: root.isBusy ? qsTr("点击停止可中止当前对话") : qsTr("直连模型端点 · 本地原生工具执行")
                        color: Theme.textTertiary
                        font.pixelSize: Theme.fontSizeXS
                        elide: Text.ElideRight
                    }

                    CxButton {
                        objectName: "aiPhotoTroubleshootButton"
                        visible: root.isPhotoEntryAvailable && !root.isBusy && !root.referenceDraftActive
                        text: qsTr("照片排障")
                        cxStyle: CxButton.Style.Secondary
                        compact: true
                        toolTipText: qsTr("选择一张打印失败照片，确认提交内容后再分析")
                        onClicked: photoFileDialog.open()
                    }

                    CxButton {
                        visible: root.isBusy
                        text: qsTr("停止")
                        cxStyle: CxButton.Style.Danger
                        compact: true
                        onClicked: if (root.aiVm) root.aiVm.cancelTurn()
                    }

                    CxButton {
                        objectName: "aiSendTextMessage"
                        visible: !root.isBusy && !root.referenceDraftActive
                        text: qsTr("发送")
                        cxStyle: CxButton.Style.Primary
                        compact: true
                        enabled: root.isAvailable && composerInput.text.trim().length > 0
                        toolTipText: !root.isAvailable ? qsTr("请先在偏好设置中配置并启用 AI 助手")
                                   : (composerInput.text.trim().length === 0 ? qsTr("输入消息后可发送") : qsTr("发送消息"))
                        onClicked: root.sendPrompt(composerInput.text)
                    }
                }
            }
        }
    }

    // ── 深度思考模式菜单 ─────────────────────────────────────────────────
    // Popup 不参与布局（非视觉 Item），声明在宿主根部。三个选项的勾选态
    // 全部派生自同一个视图模型属性，天然互斥；切模型/协议后由
    // thinkingPolicyChanged 刷新按钮的可用态与标签。
    Menu {
        id: thinkingMenu
        objectName: "aiThinkingModeMenu"

        function _choiceEnabled() {
            return root.isAvailable && Boolean(root.aiVm) && Boolean(root.aiVm.thinkingSupported)
        }

        MenuItem {
            objectName: "aiThinkingModeAuto"
            text: qsTr("跟随模型默认")
            checkable: true
            checked: root.aiVm ? String(root.aiVm.thinkingChoice || "auto") === "auto" : true
            enabled: thinkingMenu._choiceEnabled()
            onTriggered: if (root.aiVm) root.aiVm.thinkingChoice = "auto"
        }
        MenuItem {
            objectName: "aiThinkingModeDeep"
            text: qsTr("深度思考")
            checkable: true
            checked: root.aiVm ? String(root.aiVm.thinkingChoice || "auto") === "deep" : false
            enabled: thinkingMenu._choiceEnabled()
            onTriggered: if (root.aiVm) root.aiVm.thinkingChoice = "deep"
        }
        MenuItem {
            objectName: "aiThinkingModeFast"
            text: qsTr("快速回答")
            checkable: true
            checked: root.aiVm ? String(root.aiVm.thinkingChoice || "auto") === "fast" : false
            enabled: thinkingMenu._choiceEnabled()
            onTriggered: if (root.aiVm) root.aiVm.thinkingChoice = "fast"
        }
    }

    // ── 左缘拖拽调宽手柄 ──────────────────────────────────────────────────
    // 锚点布局在 polish 阶段生效，直接累加局部 mouse.x 会把已应用的重排
    // 回读进增量。逐事件用 mapToItem 实测手柄在窗口场景坐标的漂移量补偿
    // 局部读数：dragDelta = 应用宽度增量 − 手柄局部 x 增量，无论锚点是否
    // 滞后一帧都严格等于鼠标净位移。左拖增宽、右拖减窄。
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
            Behavior on opacity { NumberAnimation { duration: Theme.motionFast } }
        }

        // Small centered drag grip pill.
        Rectangle {
            anchors.centerIn: parent
            width: Theme.spacingMD
            height: 3
            radius: Theme.radiusSM
            color: Theme.accent
            opacity: resizeMa.pressed ? 1 : (resizeMa.containsMouse ? 0.75 : 0)
            Behavior on opacity { NumberAnimation { duration: Theme.motionFast } }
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

    FileDialog {
        id: referenceFileDialog
        objectName: "aiReferenceFileDialog"
        title: qsTr("选择建模参考图")
        fileMode: FileDialog.OpenFiles
        nameFilters: [qsTr("参考图片 (*.jpg *.jpeg *.png *.webp *.bmp *.gif *.heic *.heif *.tif *.tiff *.avif)")]
        onAccepted: {
            if (root.canUseReferences && !root.isBusy)
                root.aiVm.addReferenceFiles(selectedFiles)
        }
    }

    // ── 打印失败照片排障 photo picker ─────────────────────────────────────
    // The selected file goes through aiVm.preparePhotoDiagnosis(path), which
    // decodes/downscales it in memory and appends the consent card disclosing
    // the exact submission. Nothing is sent from the dialog itself.
    FileDialog {
        id: photoFileDialog
        objectName: "aiPhotoFileDialog"
        title: qsTr("选择打印失败照片")
        fileMode: FileDialog.OpenFile
        nameFilters: [
            qsTr("图片文件 (*.jpg *.jpeg *.png *.webp *.bmp *.gif)"),
            qsTr("所有文件 (*)")
        ]
        onAccepted: {
            if (!root.aiVm)
                return
            const path = Backend.urlToLocalPath(photoFileDialog.selectedFile)
            if (String(path).length > 0)
                root.aiVm.preparePhotoDiagnosis(String(path))
        }
    }
}
