import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs as Files
import OWzx

CxDialog {
    id: root
    objectName: "vibeDialog"
    readonly property var vm: Backend.vibe3D
    property int view: 0
    property int strokeView: 0
    property bool solo: false
    property bool replace: false
    readonly property bool brushMode: !vm.canReplace || !replace
    readonly property bool marked: vm.selectedFaces > 0
    readonly property color ink: Theme.isDark ? "#8cdecd" : "#146e64"
    readonly property color paper: Theme.isDark ? "#202d32" : "#eaf1f0"
    dialogTitle: "Vibe 3D"
    width: Math.min(1420, Overlay.overlay.width - 36)
    height: Math.min(980, Overlay.overlay.height - 36)
    padding: Theme.spacingXL
    focus: true
    Connections {
        target: root.vm
        function onRequested() {
            fit.preference = -1
            prompt.clear()
            root.view = 0
            root.solo = false
            root.replace = root.vm.canReplace
            root.open()
        }
    }
    onClosed: vm.close()
    function resetDraft() {
        if (vm.ready || vm.busy) {
            if (marked) view = strokeView
            vm.cancel()
            solo = false
        } else close()
    }
    Files.FileDialog {
        id: file
        nameFilters: ["STL (*.stl *.STL)"]
        onAccepted: root.vm.load(selectedFile, fit.currentIndex)
    }

    component Note: Text {
        textFormat: Text.PlainText
        Layout.fillWidth: true
        Layout.minimumWidth: 0
        wrapMode: Text.Wrap
        color: Theme.textSecondary
        font.pixelSize: Theme.fontSize13
    }
    component LabelLine: Note {
        color: Theme.textPrimary
        font.weight: Font.DemiBold
        font.pixelSize: Theme.fontSizeLG
    }
    component Mode: CxButton {
        cxStyle: CxButton.Style.Segment
        compact: true
        Accessible.name: text
    }

    contentItem: ColumnLayout {
        spacing: Theme.spacingLG
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            CxComboBox {
                objectName: "vibePart"
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.maximumWidth: 380
                model: root.vm.parts
                enabled: count > 1 && !root.vm.busy && !root.vm.ready
                currentIndex: root.vm.index
                displayText: currentIndex < 0 ? qsTr("选择部件") : currentText
                onActivated: index => {
                    root.vm.select(index)
                    root.replace = root.vm.canReplace
                    fit.preference = -1
                    prompt.clear()
                }
            }
            Text {
                text: root.vm.size
                font.pixelSize: Theme.fontSizeMD
                color: Theme.textSecondary
            }
            Item { Layout.fillWidth: true }
            Repeater {
                model: [qsTr("正面"),qsTr("轴测"),qsTr("顶部"),qsTr("右侧")]
                delegate: Mode {
                    required property int index
                    required property string modelData
                    objectName: "vibeView" + index
                    text: modelData
                    selected: index === root.view
                    enabled: !root.vm.busy
                    onClicked: {
                        if (root.view !== index && !root.vm.ready) root.vm.clearMask()
                        root.view = index
                    }
                }
            }
            Mode {
                visible: root.vm.ready
                objectName: "vibeCompare"
                text: root.solo ? qsTr("对比") : qsTr("单看效果")
                onClicked: root.solo = !root.solo
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.spacingXL
            Rectangle {
                id: stage
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                Layout.minimumHeight: 0
                radius: Theme.radiusLG
                gradient: Gradient {
                    GradientStop { position: 0; color: root.paper }
                    GradientStop { position: 1; color: Theme.bgInset }
                }
                border.color: Theme.borderSubtle
                Canvas {
                    id: grid
                    anchors.fill: parent
                    opacity: 0.22
                    property color tint: Theme.textMuted
                    onTintChanged: requestPaint()
                    onPaint: {
                        const ctx = getContext("2d")
                        ctx.clearRect(0,0,width,height)
                        ctx.fillStyle = tint
                        for (let x=14; x<width-4; x+=24)
                            for (let y=14; y<height-4; y+=24) ctx.fillRect(x,y,1.5,1.5)
                    }
                }
                Image {
                    id: focusImage
                    objectName: "vibeSurface"
                    visible: !root.vm.ready && root.vm.focusViews.length > 0
                    anchors.centerIn: parent
                    width: Math.min(parent.height - 48, parent.width - 12)
                    height: width
                    fillMode: Image.PreserveAspectFit
                    cache: false
                    source: visible ? root.vm.focusViews[root.view] : ""
                    Image {
                        anchors.fill: parent
                        source: root.vm.overlay
                        cache: false
                    }
                    Canvas {
                        id: outline
                        anchors.fill: parent
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.clearRect(0,0,width,height)
                            if (pen.points.length < 2) return
                            ctx.beginPath()
                            ctx.moveTo(pen.points[0].x * width,pen.points[0].y * height)
                            for (const p of pen.points) ctx.lineTo(p.x * width,p.y * height)
                            ctx.closePath()
                            ctx.lineWidth = 2
                            ctx.strokeStyle = Theme.accent
                            ctx.stroke()
                        }
                    }
                    MouseArea {
                        id: pen
                        anchors.fill: parent
                        enabled: root.brushMode && !root.vm.busy
                        cursorShape: Qt.CrossCursor
                        property var points: []
                        function add(mouse) {
                            if (points.length >= 4096) return
                            points.push(Qt.point(mouse.x / width, mouse.y / height))
                            outline.requestPaint()
                        }
                        onPressed: mouse => { points = []; add(mouse) }
                        onPositionChanged: mouse => { if (pressed) add(mouse) }
                        onReleased: mouse => {
                            add(mouse)
                            root.strokeView = root.view
                            root.vm.lasso(root.view, points)
                            points = []
                            outline.requestPaint()
                        }
                        onCanceled: { points = []; outline.requestPaint() }
                    }
                }
                Row {
                    visible: root.vm.ready
                    anchors.fill: parent
                    Repeater {
                        model: 2
                        delegate: Item {
                            id: half
                            required property int index
                            visible: !root.solo || index === 1
                            width: root.solo ? stage.width : stage.width / 2
                            height: stage.height
                            Text {
                                anchors.top: parent.top
                                anchors.topMargin: Theme.spacingXL
                                anchors.horizontalCenter: parent.horizontalCenter
                                width: parent.width - 36
                                textFormat: Text.PlainText
                                elide: Text.ElideMiddle
                                horizontalAlignment: Text.AlignHCenter
                                text: half.index === 0 ? qsTr("原始") : root.marked ? qsTr("重塑效果") : root.vm.candidate
                                color: half.index === 0 ? Theme.textSecondary : root.ink
                                font.pixelSize: Theme.fontSizeLG
                                font.weight: Font.DemiBold
                            }
                            Image {
                                anchors.centerIn: parent
                                width: parent.width
                                height: parent.height - 82
                                fillMode: Image.PreserveAspectFit
                                cache: false
                                source: root.vm.ready ? root.vm.image(root.view, half.index === 1) : ""
                            }
                        }
                    }
                }
                Rectangle {
                    anchors.centerIn: parent
                    width: 1
                    height: parent.height - 40
                    visible: root.vm.ready && !root.solo
                    color: Theme.borderDefault
                }
                Text {
                    visible: !focusImage.visible && !root.vm.ready
                    anchors.centerIn: parent
                    width: parent.width * .72
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                    color: Theme.textSecondary
                    font.pixelSize: Theme.fontSizeXL
                    text: root.vm.index < 0 ? qsTr("选择部件") : qsTr("正在构建设计…")
                }
                Text {
                    visible: focusImage.visible && root.brushMode
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.bottom: parent.bottom
                    anchors.bottomMargin: Theme.spacingLG
                    color: root.ink
                    text: root.marked ? qsTr("已选中 %1 个可见面").arg(root.vm.selectedFaces) : qsTr("在绿色表面拖动圈选。")
                    font.pixelSize: Theme.fontSize13
                }
            }
            ColumnLayout {
                visible: !root.vm.ready
                Layout.preferredWidth: 324
                Layout.maximumWidth: 324
                Layout.minimumWidth: 316
                Layout.fillHeight: true
                spacing: Theme.spacingLG
                RowLayout {
                    spacing: Theme.spacingSM
                    visible: root.vm.canReplace
                    enabled: !root.vm.busy
                    Mode {
                        Layout.fillWidth: true
                        objectName: "vibeBrushMode"
                        text: qsTr("局部重塑")
                        selected: root.brushMode
                        onClicked: { root.replace = false; root.vm.clearMask(); prompt.clear() }
                    }
                    Mode {
                        Layout.fillWidth: true
                        text: qsTr("替换部件")
                        selected: !root.brushMode
                        onClicked: { root.replace = true; root.vm.clearMask(); prompt.clear() }
                    }
                }
                LabelLine {
                    font.pixelSize: Theme.fontSizeXXL
                    text: root.brushMode ? qsTr("局部重塑") : qsTr("替换部件")
                }
                Note {
                    text: root.brushMode ? qsTr("只修改圈内可见表面。切换视角会清除选区。")
                          : root.vm.hasContact ? qsTr("已定位主要连接区。智能连接保留配件朝向，自动移动握柄。")
                          : qsTr("确认配件的朝向和连接位置。")
                }
                ColumnLayout {
                    visible: root.brushMode
                    enabled: !root.vm.busy
                    spacing: Theme.spacingLG
                    Layout.fillWidth: true
                    RowLayout {
                        CxComboBox {
                            id: brush
                            Layout.fillWidth: true
                            model: [qsTr("凸起"),qsTr("内凹"),qsTr("向上提拉"),qsTr("向下提拉")]
                        }
                        LabelLine {
                            Layout.fillWidth: false
                            text: amount.value.toFixed(1) + " mm"
                            color: root.ink
                        }
                    }
                    CxSlider {
                        id: amount
                        Layout.fillWidth: true
                        from: .1
                        to: 10
                        stepSize: .1
                        value: 1
                        Accessible.name: qsTr("重塑幅度")
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        CxButton {
                            enabled: root.marked
                            text: qsTr("清除选区")
                            cxStyle: CxButton.Style.Secondary
                            onClicked: root.vm.clearMask()
                        }
                        CxButton {
                            Layout.fillWidth: true
                            enabled: root.marked
                            objectName: "vibeSculpt"
                            text: qsTr("重塑预览")
                            onClicked: root.vm.sculpt(brush.currentIndex, amount.value)
                        }
                    }
                }
                ColumnLayout {
                    visible: !root.brushMode
                    enabled: !root.vm.busy
                    Layout.fillWidth: true
                    CxComboBox {
                        id: fit
                        property int preference: -1
                        objectName: "vibeFit"
                        Layout.fillWidth: true
                        model: [qsTr("原坐标"), qsTr("中心对齐"), qsTr("智能连接")]
                        currentIndex: preference >= 0 ? preference : root.vm.hasContact ? 2 : 1
                        onActivated: index => preference = index
                    }
                    CxButton {
                        Layout.fillWidth: true
                        cxStyle: CxButton.Style.Secondary
                        text: qsTr("载入配件 STL")
                        enabled: root.vm.focusViews.length > 0
                        onClicked: file.open()
                    }
                }
                Item { Layout.fillHeight: true }
                Rectangle {
                    Layout.fillWidth: true
                    height: 1
                    color: Theme.separator
                }
                LabelLine { text: qsTr("文字创作") }
                Note {
                    text: root.vm.model ? qsTr("向 %1 发送描述、尺寸和智能连接所需的握点。").arg(root.vm.model)
                                         : qsTr("在 AI 设置中配置 HTTP 模型即可使用文字创作。")
                }
                CxTextField {
                    id: prompt
                    objectName: "vibePrompt"
                    Layout.fillWidth: true
                    visible: !!root.vm.model
                    enabled: !root.vm.busy
                    placeholderText: root.brushMode ? qsTr("例如，让圈内表面凸起 1 毫米") : qsTr("例如，换成带有竹叶浮雕的折扇")
                    onAccepted: if (generate.enabled) generate.clicked()
                }
                CxButton {
                    id: generate
                    objectName: "vibeGenerate"
                    visible: !!root.vm.model
                    Layout.fillWidth: true
                    text: qsTr("生成预览")
                    enabled: root.vm.focusViews.length > 0 && (!root.brushMode || root.marked)
                             && !root.vm.busy && prompt.text.trim().length > 0
                    onClicked: root.vm.generate(prompt.text, fit.currentIndex)
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingLG
            // A preview may finish between pointer targeting and dispatch.
            // Keep Stop/Discard and Apply in separate, stable hit regions.
            Layout.preferredHeight: Math.max(Theme.controlHeightMD, footerMetrics.height * 3)
            FontMetrics {
                id: footerMetrics
                font.pixelSize: Theme.fontSizeLG
            }
            Note {
                maximumLineCount: 3
                elide: Text.ElideRight
                color: root.vm.error ? Theme.statusError : Theme.textSecondary
                text: root.vm.error || (root.vm.busy ? qsTr("正在构建设计…") : root.vm.ready
                      ? qsTr("请核对连接位置。应用会更新所有实例，可一步撤销。")
                      : qsTr("绿色标出目标部件。应用前不会修改工程。"))
            }
            CxButton {
                objectName: "vibeCancel"
                Layout.preferredWidth: Math.ceil(Math.max(footerMetrics.advanceWidth(qsTr("停止")),
                    footerMetrics.advanceWidth(qsTr("放弃预览")), footerMetrics.advanceWidth(qsTr("关闭"))))
                    + leftPadding + rightPadding
                cxStyle: CxButton.Style.Secondary
                text: root.vm.busy ? qsTr("停止") : root.vm.ready ? qsTr("放弃预览") : qsTr("关闭")
                onClicked: root.resetDraft()
            }
            CxButton {
                objectName: "vibeApply"
                enabled: root.vm.ready
                text: root.brushMode ? qsTr("应用重塑") : qsTr("应用替换")
                onClicked: if (root.vm.apply()) root.accept()
            }
        }
    }
}
