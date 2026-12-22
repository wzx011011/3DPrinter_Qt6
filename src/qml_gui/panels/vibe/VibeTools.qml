import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Files
import OWzx

Flickable {
    id: tools
    required property var vm
    required property int editView
    objectName: "vibeTools"
    property bool replace: false
    property bool posing: false
    readonly property bool poseMode: vm.ready ? vm.candidateMode === 3 : posing
    readonly property int pinCount: vm.posePins.length
    readonly property bool complete: pinCount === 4 || pinCount === 8
    readonly property bool brushMode: vm.ready ? vm.candidateMode === 0 : !replace && !posing
    readonly property bool segment: vm.ready ? vm.candidateMode === 2 : replace && (!vm.canReplace || partial.checked)
    readonly property bool allowLasso: vm.surfaceReady && (brushMode || segment)
    readonly property bool marked: vm.selectedFaces > 0
    readonly property bool localEdit: brushMode || poseMode || segment
    readonly property bool editable: !vm.busy && !vm.orbiting && vm.focusViews.length >= 4
                                     && (!localEdit || vm.surfaceReady)
    readonly property int targetIndex: vm.index
    readonly property double version: vm.candidateSerial
    readonly property string modelName: vm.model
    contentWidth: width
    contentHeight: panel.implicitHeight + 2 * Theme.spacingXL
    boundsBehavior: Flickable.StopAtBounds
    flickableDirection: Flickable.VerticalFlick
    clip: true
    ScrollBar.vertical: ScrollBar {}

    function reset() {
        posing = vm.chatMode === "pose"
        partial.checked = false
        replace = vm.chatMode ? (vm.chatMode === "replace" || vm.chatMode === "image") : vm.canReplace
        fit.preference = -1
        extraReview.checked = false
        share.checked = false
        prompt.text = vm.chatPrompt
        contentY = 0
    }
    function chooseMode(replacement, pose = false) {
        if (replace === replacement && posing === pose) return
        posing = pose
        replace = replacement
        vm.clearMask()
        share.checked = false
        prompt.clear()
    }
    function cancelDraft() {
        share.checked = false
        vm.cancel()
    }
    onTargetIndexChanged: reset()
    Connections {
        target: tools.vm
        function onConfigurationChanged() { share.checked = false }
    }
    onVersionChanged: {
        // Discarding a recalled version returns to the tools that created it.
        if (vm.ready) {
            posing = vm.candidateMode === 3
            replace = vm.candidateMode === 1 || vm.candidateMode === 2
            if (replace) {
                partial.checked = vm.candidateMode === 2
                fit.preference = vm.candidateFit
            }
        }
        if (vm.ready) prompt.clear()
        contentY = 0
    }
    Files.FileDialog {
        id: file
        nameFilters: ["STL (*.stl *.STL)"]
        onAccepted: {
            if (tools.segment) tools.vm.loadSegment(selectedFile, fit.currentIndex)
            else tools.vm.load(selectedFile, fit.currentIndex)
        }
    }
    Files.FileDialog {
        id: reference
        nameFilters: ["PNG, JPEG (*.png *.jpg *.jpeg *.PNG *.JPG *.JPEG)"]
        onAccepted: tools.vm.reconstruct(selectedFile, fit.currentIndex, tools.segment)
    }

    component Note: Text {
        textFormat: Text.PlainText
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        wrapMode: Text.Wrap
        color: Theme.textSecondary
        font.pixelSize: Theme.fontSize13
    }
    component Heading: Note {
        color: Theme.textPrimary
        font.weight: Font.DemiBold
        font.pixelSize: Theme.fontSizeXL
    }
    component Mode: CxButton {
        Layout.fillWidth: true
        compact: true
        cxStyle: CxButton.Style.Segment
        Accessible.checked: selected
    }
    component PoseDepthSlider: CxSlider {
        required property int arm
        readonly property string pinRange: tools.vm.separatePoseDepths
                                           ? (arm === 0 ? "1–4 · " : "5–8 · ")
                                           : tools.pinCount > 4 ? "1–8 · " : ""
        readonly property string caption: pinRange + qsTranslate("Vibe3DDialog", "朝向镜头 %1%")
            .arg((value * 100).toFixed(3).replace(/0{1,2}$/, ""))
        Layout.fillWidth: true
        from: -1
        to: 1
        stepSize: .005
        value: arm === 0 ? tools.vm.poseDepth : tools.vm.secondPoseDepth
        onMoved: tools.vm.setPoseDepth(value, arm)
        Accessible.name: caption
    }
    component Rule: Rectangle {
        Layout.fillWidth: true
        implicitHeight: 1
        color: Theme.separator
    }

    ColumnLayout {
        id: panel
        x: Theme.spacingXL
        y: Theme.spacingXL
        width: tools.width - 2 * Theme.spacingXL
        spacing: Theme.spacingLG
        Note {
            objectName: "vibeSurfaceStatus"
            visible: tools.localEdit && tools.vm.focusViews.length >= 4
                     && (tools.vm.repairedSurface || !tools.vm.surfaceReady)
            color: tools.vm.surfaceReady ? Theme.textSecondary : Theme.statusError
            text: tools.vm.surfaceReady
                  ? qsTranslate("Vibe3DDialog", "预览已修复局部自交，点击应用后才会写入工程。")
                  : qsTranslate("OWzx::Vibe3DViewModel", "此网格无法安全地局部编辑，请先修复模型。")
        }
        ColumnLayout {
            visible: !tools.vm.ready
            enabled: !tools.vm.busy && !tools.vm.orbiting
            Layout.fillWidth: true
            spacing: Theme.spacingLG
            RowLayout {
                spacing: Theme.spacingSM
                Mode {
                    objectName: "vibeBrushMode"
                    text: qsTranslate("Vibe3DDialog", "局部重塑")
                    selected: tools.brushMode
                    onClicked: tools.chooseMode(false)
                }
                Mode {
                    objectName: "vibeReplaceMode"
                    text: tools.vm.canReplace ? qsTranslate("Vibe3DDialog", "替换部件") : qsTranslate("Vibe3DDialog", "圈选替换")
                    selected: tools.replace
                    onClicked: tools.chooseMode(true)
                }
            }
            Mode {
                objectName: "vibePoseMode"
                text: qsTranslate("Vibe3DDialog", "手臂姿态")
                selected: tools.poseMode
                onClicked: tools.chooseMode(false, true)
            }
            CxCheckBox {
                id: partial
                objectName: "vibePartial"
                visible: tools.replace && tools.vm.canReplace
                text: qsTranslate("Vibe3DDialog", "圈选替换")
                onToggled: tools.vm.clearMask()
            }
            Note {
                visible: !tools.localEdit || tools.vm.surfaceReady
                text: tools.poseMode ? qsTranslate("Vibe3DDialog", "按顺序点击肩、肘、腕和目标点。可拖动调整，再标记另一条手臂。")
                      : tools.segment && tools.vm.semanticSelected ? qsTranslate("Vibe3DDialog", "请核对金色选区，再生成或载入配件。")
                      : tools.brushMode ? qsTranslate("Vibe3DDialog", "只修改圈内可见表面。切换视角会清除选区。")
                      : tools.segment ? qsTranslate("Vibe3DDialog", "圈选要替换的部分，保留其余网格。")
                      : tools.vm.hasContact ? qsTranslate("Vibe3DDialog", "已定位主要连接区。智能连接保留配件朝向，自动移动握柄。")
                      : qsTranslate("Vibe3DDialog", "确认配件的朝向和连接位置。")
            }
            RowLayout {
                visible: tools.allowLasso
                Note {
                    color: Theme.textPrimary
                    text: tools.marked ? qsTranslate("Vibe3DDialog", "已选中 %1 个可见面").arg(tools.vm.selectedFaces)
                          : qsTranslate("Vibe3DDialog", "在绿色表面拖动圈选。")
                }
                CxButton {
                    objectName: "vibeClear"
                    enabled: tools.marked
                    compact: true
                    text: qsTranslate("Vibe3DDialog", "清除选区")
                    cxStyle: CxButton.Style.Secondary
                    onClicked: tools.vm.clearMask()
                }
            }
            ColumnLayout {
                visible: tools.brushMode
                enabled: tools.editable
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                RowLayout {
                    CxComboBox {
                        id: brush
                        objectName: "vibeBrush"
                        readonly property bool angular: currentIndex >= 5
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        model: [qsTranslate("Vibe3DDialog", "凸起"), qsTranslate("Vibe3DDialog", "内凹"),
                                qsTranslate("Vibe3DDialog", "向上提拉"), qsTranslate("Vibe3DDialog", "向下提拉"),
                                qsTranslate("Vibe3DDialog", "平滑"), qsTranslate("Vibe3DDialog", "扭转"),
                                qsTranslate("Vibe3DDialog", "弯曲")]
                    }
                    Note {
                        Layout.fillWidth: false
                        font.weight: Font.DemiBold
                        color: Theme.textPrimary
                        text: brush.angular ? angle.value.toFixed(0) + "°"
                              : amount.value.toFixed(1) + (brush.currentIndex === 4 ? "" : " mm")
                    }
                }
                CxSlider {
                    id: amount
                    objectName: "vibeAmount"
                    visible: !brush.angular
                    Layout.fillWidth: true
                    from: .1
                    to: 10
                    stepSize: .1
                    value: 1
                    Accessible.name: brush.currentIndex === 4 ? qsTranslate("Vibe3DDialog", "平滑强度")
                                                            : qsTranslate("Vibe3DDialog", "重塑幅度")
                }
                CxSlider {
                    id: angle
                    objectName: "vibeAngle"
                    visible: brush.angular
                    Layout.fillWidth: true
                    from: -45
                    to: 45
                    stepSize: 1
                    value: 15
                    Accessible.name: qsTranslate("Vibe3DDialog", "旋转角度")
                }
                CxButton {
                    Layout.fillWidth: true
                    enabled: tools.marked && (!brush.angular || angle.value !== 0)
                    objectName: "vibeSculpt"
                    text: qsTranslate("Vibe3DDialog", "重塑预览")
                    onClicked: tools.vm.sculpt(brush.currentIndex, brush.angular ? angle.value : amount.value)
                }
            }
            ColumnLayout {
                visible: tools.poseMode
                enabled: tools.editable
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                RowLayout {
                    Note {
                        objectName: "vibePoseDepthLabel"
                        text: firstDepth.caption
                    }
                    CxButton {
                        objectName: "vibeRemovePosePin"
                        text: qsTranslate("Vibe3DDialog", "撤回一点")
                        compact: true
                        enabled: tools.pinCount > 0
                        cxStyle: CxButton.Style.Secondary
                        onClicked: tools.vm.removePosePin()
                    }
                }
                PoseDepthSlider {
                    id: firstDepth
                    objectName: "vibePoseDepth"
                    arm: 0
                }
                Note {
                    objectName: "vibeSecondPoseDepthLabel"
                    visible: tools.vm.separatePoseDepths
                    text: secondDepth.caption
                }
                PoseDepthSlider {
                    id: secondDepth
                    objectName: "vibeSecondPoseDepth"
                    visible: tools.vm.separatePoseDepths
                    arm: 1
                }
                CxButton {
                    objectName: "vibePosePreview"
                    Layout.fillWidth: true
                    text: qsTranslate("Vibe3DDialog", "预览姿态")
                    enabled: tools.complete
                    onClicked: tools.vm.previewPose()
                }
            }
            ColumnLayout {
                visible: tools.replace
                Layout.fillWidth: true
                spacing: Theme.spacingMD
                CxComboBox {
                    id: fit
                    property int preference: -1
                    objectName: "vibeFit"
                    Layout.fillWidth: true
                    model: [qsTranslate("Vibe3DDialog", "原坐标"), qsTranslate("Vibe3DDialog", "中心对齐"),
                            qsTranslate("Vibe3DDialog", "智能连接")]
                    currentIndex: preference >= 0 ? preference : (tools.segment || tools.vm.hasContact) ? 2 : 1
                    onActivated: index => preference = index
                }
                CxButton {
                    objectName: "vibeLoad"
                    Layout.fillWidth: true
                    cxStyle: CxButton.Style.Secondary
                    text: qsTranslate("Vibe3DDialog", "载入配件 STL")
                    enabled: tools.editable && (!tools.segment || tools.marked)
                    onClicked: {
                        Backend.applyIsolatedDialogFolder(file)
                        file.open()
                    }
                }
                CxButton {
                    objectName: "vibeReconstruct"
                    Layout.fillWidth: true
                    visible: tools.vm.reconstructionAvailable || Backend.localAi.engineInstallSupported
                    enabled: tools.editable && (!tools.segment || tools.marked)
                    text: qsTranslate("Vibe3DDialog", "从图片重建 3D")
                    cxStyle: tools.vm.chatMode === "image" ? CxButton.Style.Primary : CxButton.Style.Secondary
                    onClicked: {
                        Backend.applyIsolatedDialogFolder(reference)
                        reference.open()
                    }
                }
                Note {
                    text: tools.vm.reconstructionAvailable
                          ? qsTranslate("Vibe3DDialog", "使用白底或透明背景的 PNG、JPEG 图片，在本机重建。")
                          : Backend.localAi.engineInstallSupported
                          ? qsTranslate("Vibe3DDialog", "选择图片后可下载并安装 TripoSR。")
                          : qsTranslate("Vibe3DDialog", "图片重建需要本机安装 TripoSR。")
                }
            }
            Rule {}
        }

        Heading {
            text: tools.vm.ready ? qsTranslate("Vibe3DDialog", "继续创作") : qsTranslate("Vibe3DDialog", "文字创作")
        }
        Note {
            objectName: "vibeCandidateFit"
            visible: tools.vm.ready && tools.replace
            text: visible ? fit.model[tools.vm.candidateFit] : ""
        }
        Note {
            text: tools.modelName ? qsTranslate("Vibe3DDialog", "向 %1 发送本次描述、所选版本的指令、尺寸和连接信息。").arg(tools.modelName)
                                  : qsTranslate("Vibe3DDialog", "在 AI 设置中选择 Codex CLI 或 HTTP 模型即可使用文字创作。")
        }
        ColumnLayout {
            Layout.fillWidth: true
            visible: !!tools.modelName
            enabled: tools.editable
            spacing: Theme.spacingMD
            CxCheckBox {
                objectName: "vibeMax"
                visible: tools.vm.supportsMax
                checked: tools.vm.maxReasoning
                text: qsTranslate("Vibe3DDialog", "使用 Max 推理")
                Layout.fillWidth: true
                onToggled: tools.vm.maxReasoning = checked
            }
            CxTextField {
                id: prompt
                objectName: "vibePrompt"
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.preferredHeight: Theme.controlHeightMD
                placeholderText: tools.vm.ready ? qsTranslate("Vibe3DDialog", "描述下一步修改")
                                 : tools.poseMode ? qsTranslate("Vibe3DDialog", "例如，双手抱拳")
                                 : tools.brushMode ? qsTranslate("Vibe3DDialog", "例如，让圈内表面凸起 1 毫米")
                                 : qsTranslate("Vibe3DDialog", "例如，换成带有竹叶浮雕的折扇")
                onAccepted: {
                    if (generate.enabled) generate.clicked()
                    else if (identify.visible && identify.enabled) identify.clicked()
                }
            }
            CxCheckBox {
                id: share
                visible: tools.vm.supportsViews
                objectName: "vibeShareViews"
                Layout.fillWidth: true
                text: qsTranslate("Vibe3DDialog", "允许发送模型视图")
            }
            Note {
                visible: tools.vm.supportsViews
                text: qsTranslate("Vibe3DDialog", "发送模型视图及已有的选区和深度图。评审还会发送修改后的视图和几何数据。")
            }
            CxButton {
                id: identify
                objectName: "vibeIdentify"
                visible: tools.vm.supportsViews && tools.segment && !tools.vm.ready
                Layout.fillWidth: true
                enabled: share.checked && prompt.text.trim().length > 0
                text: qsTranslate("Vibe3DDialog", "AI 识别部件")
                cxStyle: CxButton.Style.Secondary
                onClicked: tools.vm.identifySegment(prompt.text, share.checked)
            }
            CxButton {
                id: generate
                visible: !tools.poseMode || tools.vm.supportsViews
                objectName: "vibeGenerate"
                Layout.fillWidth: true
                text: tools.poseMode && !tools.vm.ready ? qsTranslate("Vibe3DDialog", "AI 标记关节")
                      : tools.vm.ready ? qsTranslate("Vibe3DDialog", "生成新版本") : qsTranslate("Vibe3DDialog", "生成预览")
                enabled: (!tools.poseMode || share.checked) && (tools.vm.ready || !tools.allowLasso || tools.marked) && prompt.text.trim().length > 0
                onClicked: {
                    if (tools.poseMode && !tools.vm.ready)
                        tools.vm.suggestPose(prompt.text, share.checked, tools.editView)
                    else tools.vm.generateWithContext(prompt.text, tools.vm.ready ? tools.vm.candidateFit : fit.currentIndex,
                                                      share.checked, tools.segment)
                }
            }
            CxButton {
                objectName: "vibeReview"
                visible: tools.vm.supportsViews && tools.vm.ready
                Layout.fillWidth: true
                enabled: share.checked && tools.vm.canReview
                cxStyle: CxButton.Style.Secondary
                text: qsTranslate("Vibe3DDialog", "AI 评审并按需修正一次")
                onClicked: tools.vm.reviewAndRevise(share.checked)
            }
            CxCheckBox {
                id: extraReview
                visible: tools.vm.supportsViews && tools.vm.ready && (tools.vm.canReview || tools.vm.busy)
                Layout.fillWidth: true
                text: qsTranslate("Vibe3DDialog", "允许第三轮评审")
            }
            CxButton {
                objectName: "vibeAutoReview"
                visible: tools.vm.supportsViews && tools.vm.ready
                Layout.fillWidth: true
                enabled: share.checked && tools.vm.canReview
                text: qsTranslate("Vibe3DDialog", "自动优化 · 最多 %1 次请求").arg(extraReview.checked ? 5 : 3)
                onClicked: tools.vm.autoReview(share.checked, extraReview.checked ? 3 : 2)
            }
        }
        Note {
            visible: !!tools.vm.reviewNote
            color: Theme.textPrimary
            text: tools.vm.reviewNote
        }
    }
}
