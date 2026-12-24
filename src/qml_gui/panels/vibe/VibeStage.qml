import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Layouts
import OWzx

Rectangle {
    id: stage
    required property var vm
    required property bool allowLasso
    required property bool poseMode
    property int editView: 0
    property int compareView: 0
    readonly property bool identified: vm.semanticSelected
    onIdentifiedChanged: if (identified && vm.maskView >= 0) editView = vm.maskView
    property bool solo: false
    property bool rotating: false
    readonly property bool comparing: vm.ready
    readonly property int view: comparing ? compareView : editView
    readonly property color ink: Theme.isDark ? "#8cdecd" : "#146e64"
    clip: true
    gradient: Gradient {
        GradientStop { position: 0; color: Theme.isDark ? "#202d32" : "#eaf1f0" }
        GradientStop { position: 1; color: Theme.bgInset }
    }

    function reset() {
        editView = 0
        compareView = 0
        solo = false
        rotating = false
    }
    onComparingChanged: {
        if (comparing) compareView = editView < 4 ? editView : 1
        else {
            solo = false
            if (vm.poseView >= 0) editView = vm.poseView
            else if (vm.maskView >= 0) editView = vm.maskView
        }
    }

    Canvas {
        anchors.fill: parent
        opacity: .22
        property color tint: Theme.textMuted
        onTintChanged: requestPaint()
        onPaint: {
            const ctx = getContext("2d")
            ctx.clearRect(0, 0, width, height)
            ctx.fillStyle = tint
            for (let x = 14; x < width; x += 24)
                for (let y = 14; y < height; y += 24) ctx.fillRect(x, y, 1.5, 1.5)
        }
    }

    MouseArea {
        id: orbit
        objectName: "vibeOrbit"
        anchors.fill: parent
        enabled: !stage.comparing && !stage.vm.busy && stage.vm.viewCount >= 4
        acceptedButtons: Qt.RightButton
        cursorShape: pressed ? Qt.ClosedHandCursor : Qt.ArrowCursor
        property point start
        property real startYaw
        property real startPitch
        onPressed: mouse => {
            start = Qt.point(mouse.x, mouse.y)
            startYaw = stage.editView === 4 ? stage.vm.orbitYaw : [0, 45, 0, 90][stage.editView]
            startPitch = stage.editView === 4 ? stage.vm.orbitPitch : [0, 31, 85, 0][stage.editView]
        }
        onPositionChanged: mouse => {
            const dx = mouse.x - start.x
            const dy = mouse.y - start.y
            if (stage.editView !== 4 && Math.abs(dx) + Math.abs(dy) < 3) return
            const yaw = (startYaw - dx * .45) % 360
            const pitch = Math.max(-85, Math.min(85, startPitch + dy * .45))
            stage.rotating = true
            stage.vm.orbit(yaw, pitch)
        }
    }
    Connections {
        target: stage.vm
        function onSurfaceFrameChanged() {
            // Keep presenting intermediate frames while the VM coalesces mouse moves.
            if (stage.rotating && stage.vm.viewCount > 4 && !stage.vm.error)
                stage.editView = 4
        }
        function onOrbitingChanged() {
            if (!stage.vm.orbiting) stage.rotating = false
        }
        function onChanged() {
            if (!stage.vm.orbiting) stage.rotating = false
            if (!stage.vm.ready && !stage.identified && stage.vm.maskView >= 0)
                stage.editView = stage.vm.maskView
        }
    }
    readonly property bool orbiting: vm.orbiting

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.spacingXL
        spacing: Theme.spacingMD
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacingMD
            Repeater {
                model: [qsTranslate("Vibe3DDialog", "正面"), qsTranslate("Vibe3DDialog", "轴测"),
                        qsTranslate("Vibe3DDialog", "顶部"), qsTranslate("Vibe3DDialog", "右侧")]
                delegate: CxButton {
                    required property int index
                    required property string modelData
                    objectName: "vibeView" + index
                    text: modelData
                    compact: true
                    cxStyle: CxButton.Style.Segment
                    selected: index === stage.view
                    Accessible.checked: selected
                    enabled: !stage.vm.busy
                    onClicked: {
                        if (stage.comparing) stage.compareView = index
                        else {
                            stage.rotating = false
                            stage.vm.cancelOrbit()
                            if (stage.editView !== index) {
                                if (!stage.identified) stage.vm.clearMask()
                                stage.editView = index
                            }
                        }
                    }
                }
            }
            Item { Layout.fillWidth: true }
            Text {
                visible: stage.view === 4
                text: qsTranslate("Vibe3DDialog", "自由视角")
                color: stage.ink
                font.pixelSize: Theme.fontSize13
            }
            CxButton {
                visible: stage.comparing
                objectName: "vibeCompare"
                compact: true
                cxStyle: CxButton.Style.Secondary
                text: stage.solo ? qsTranslate("Vibe3DDialog", "对比") : qsTranslate("Vibe3DDialog", "单看效果")
                onClicked: stage.solo = !stage.solo
            }
        }
        Item {
            id: frame
            Layout.fillWidth: true
            Layout.fillHeight: true
            VibeSurfaceView {
                id: surface
                objectName: "vibeSurface"
                anchors.centerIn: parent
                width: Math.min(parent.width, parent.height)
                height: width
                visible: !stage.comparing && stage.vm.viewCount > stage.editView
                viewModel: stage.vm
                viewIndex: stage.editView
                Image {
                    anchors.fill: parent
                    source: stage.editView === stage.vm.maskView ? stage.vm.overlay
                            : stage.identified && stage.vm.overlay ? stage.vm.semanticOverlay(stage.editView) : ""
                    cache: false
                }
                Item {
                    id: skeleton
                    anchors.fill: parent
                    visible: stage.poseMode && !stage.comparing
                    enabled: stage.vm.surfaceReady && !stage.vm.busy && !stage.orbiting
                    readonly property var pins: stage.vm.posePins
                    onPinsChanged: bones.requestPaint()
                    Canvas {
                        id: bones
                        anchors.fill: parent
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.clearRect(0, 0, width, height)
                            const p = skeleton.pins
                            for (let i = 1; i < p.length; ++i) {
                                if (i % 4 === 0) continue
                                ctx.beginPath()
                                ctx.moveTo(p[i-1].x * width, p[i-1].y * height)
                                ctx.lineTo(p[i].x * width, p[i].y * height)
                                ctx.lineWidth = 3
                                ctx.strokeStyle = i % 4 === 3 ? Theme.accent : Theme.textPrimary
                                ctx.stroke()
                            }
                        }
                    }
                    MouseArea {
                        anchors.fill: parent
                        acceptedButtons: Qt.LeftButton
                        cursorShape: Qt.CrossCursor
                        onClicked: m => stage.vm.setPosePin(stage.editView, skeleton.pins.length,
                                                            Qt.point(m.x/width, m.y/height))
                    }
                    Repeater {
                        model: skeleton.pins
                        delegate: Rectangle {
                            id: marker
                            required property point modelData
                            required property int index
                            width: 22
                            height: width
                            radius: width/2
                            x: modelData.x * skeleton.width - radius
                            y: modelData.y * skeleton.height - radius
                            color: index % 4 === 3 ? Theme.accent : Theme.bgFloating
                            border.color: Theme.textPrimary
                            Text {
                                anchors.centerIn: parent
                                color: Theme.textPrimary
                                text: marker.index + 1
                                font.bold: true
                                font.pixelSize: Theme.fontSize13
                            }
                            MouseArea {
                                id: handle
                                anchors.fill: parent
                                cursorShape: pressed ? Qt.ClosedHandCursor : Qt.OpenHandCursor
                                property point offset
                                onPressed: m => offset = Qt.point(m.x, m.y)
                                onPositionChanged: m => {
                                    if (pressed) {
                                        marker.x += m.x - offset.x
                                        marker.y += m.y - offset.y
                                    }
                                }
                                function restore() {
                                    marker.x = Qt.binding(() => marker.modelData.x * skeleton.width - marker.radius)
                                    marker.y = Qt.binding(() => marker.modelData.y * skeleton.height - marker.radius)
                                }
                                onCanceled: restore()
                                onReleased: {
                                    const pin = Qt.point((marker.x + marker.radius)/skeleton.width,
                                                         (marker.y + marker.radius)/skeleton.height)
                                    restore()
                                    stage.vm.setPosePin(stage.editView, marker.index, pin)
                                }
                            }
                        }
                    }
                }
                Canvas {
                    id: outline
                    anchors.fill: parent
                    onPaint: {
                        const ctx = getContext("2d")
                        ctx.clearRect(0, 0, width, height)
                        if (pen.points.length < 2) return
                        ctx.beginPath()
                        ctx.moveTo(pen.points[0].x * width, pen.points[0].y * height)
                        for (const p of pen.points) ctx.lineTo(p.x * width, p.y * height)
                        ctx.closePath()
                        ctx.lineWidth = 2
                        ctx.strokeStyle = Theme.accent
                        ctx.stroke()
                    }
                }
                MouseArea {
                    id: pen
                    anchors.fill: parent
                    enabled: stage.allowLasso && !stage.vm.busy && !stage.orbiting && !orbit.pressed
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
                        stage.vm.lasso(stage.editView, points)
                        points = []
                        outline.requestPaint()
                    }
                    onCanceled: { points = []; outline.requestPaint() }
                }
            }
            Row {
                visible: stage.comparing
                anchors.fill: parent
                Repeater {
                    model: 2
                    delegate: Item {
                        id: half
                        required property int index
                        visible: !stage.solo || index === 1
                        width: stage.solo ? frame.width : frame.width / 2
                        height: frame.height
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: parent.width - 36
                            textFormat: Text.PlainText
                            elide: Text.ElideMiddle
                            horizontalAlignment: Text.AlignHCenter
                            text: half.index === 0 ? qsTranslate("Vibe3DDialog", "原始")
                                  : stage.vm.candidateMode === 0 ? qsTranslate("Vibe3DDialog", "重塑效果")
                                  : stage.vm.candidate
                            color: half.index === 0 ? Theme.textSecondary : stage.ink
                            font.pixelSize: Theme.fontSizeLG
                            font.weight: Font.DemiBold
                        }
                        Image {
                            anchors.centerIn: parent
                            width: parent.width
                            height: Math.max(0, parent.height - 60)
                            fillMode: Image.PreserveAspectFit
                            cache: false
                            // The selected version may change without leaving comparison mode.
                            source: stage.comparing && stage.vm.candidateSerial > 0
                                  ? stage.vm.image(stage.view, half.index === 1) : ""
                        }
                    }
                }
            }
            Rectangle {
                anchors.centerIn: parent
                width: 1
                height: parent.height
                visible: stage.comparing && !stage.solo
                color: Theme.borderDefault
            }
            Text {
                visible: !surface.visible && !stage.comparing
                anchors.centerIn: parent
                width: parent.width * .72
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                color: Theme.textSecondary
                font.pixelSize: Theme.fontSizeXL
                text: stage.vm.index < 0 ? qsTranslate("Vibe3DDialog", "选择部件") : qsTranslate("Vibe3DDialog", "正在构建设计…")
            }
        }
        Text {
            objectName: "vibeStageHint"
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            color: stage.ink
            font.pixelSize: Theme.fontSize13
            text: stage.comparing ? qsTranslate("Vibe3DDialog", "版本 %1 / %2").arg(stage.vm.historyIndex + 1).arg(stage.vm.history.length)
                  : stage.allowLasso ? qsTranslate("Vibe3DDialog", "右键拖动旋转 · 左键拖动圈选")
                  : qsTranslate("Vibe3DDialog", "右键拖动旋转")
        }
    }
}
