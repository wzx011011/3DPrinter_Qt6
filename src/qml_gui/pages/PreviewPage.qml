import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import OWzx

Item {
    id: root
    required property var previewVm
    required property var editorVm
    required property var configVm
    property var sharedViewport: null
    property string processCategory: ""
    property var sidebarToggleRequested: null
    function expandSidebar() {
        if (sidebarToggleRequested)
            sidebarToggleRequested()
        else
            Backend.requestToggleSidebar()
    }
    property bool sidebarCollapsed: false
    readonly property alias viewportHost: previewViewportHost
    readonly property var previewViewport: root.sharedViewport ? root.sharedViewport : standalonePreviewViewportLoader.item
    focus: true
    // CANVAS-FOCUS: same contract as PreparePage -- the page root is the
    // focus proxy of the preview canvas; claim active focus whenever the
    // page becomes visible so the playback key table works without a prior
    // click (upstream routes these through the focused canvas).
    onVisibleChanged: if (visible) forceActiveFocus()
    Timer {
        running: root.visible
        interval: 0
        onTriggered: root.forceActiveFocus()
    }

    // Phase 237 (VIEW-01): expose the preview RhiViewport so the shell View
    // menu / Ctrl+0..6 shortcuts can route camera presets to the ACTIVE
    // canvas (upstream MainFrame::select_view targets the current canvas3D,
    // MainFrame.cpp:3455).
    readonly property var previewViewportRef: previewViewport

    // The analysis pane and upstream G-code window are separate surfaces.
    property bool analysisExpanded: true
    // Phase 164 (SW-01): preview left panel now sources its width from the
    // Backend sidebar constants (was hardcoded 392 — part of the 7-layer lock).
    readonly property int targetPreviewLeftWidth: Backend ? Backend.sidebarWidth : 392
    readonly property int targetPreviewRightWidth: Theme.rightPanelWidth
    readonly property int targetPreviewLayerRailWidth: 38
    readonly property int targetPreviewMoveBarHeight: 50
    readonly property int leftPanelWidth: root.targetPreviewLeftWidth
    readonly property int rightPanelWidth: root.targetPreviewRightWidth
    readonly property bool hasPreviewData: root.previewVm && root.previewVm.previewReady
    readonly property int navigatorInset: hasPreviewData ? Math.ceil(centerArea.height - moveSliderBar.y) : 0
    // Use intrinsic chrome sizes, independent of the current sidebar state.
    // A thumbnail-sized gap is the minimum for a model between both rails.
    readonly property real cardsRight: plateCardCluster.x + plateCardCluster.width
    readonly property real legendInset: verticalLayerRail.anchors.rightMargin + verticalLayerRail.width
        + rightPanel.anchors.rightMargin + rightPanel.width
    readonly property real sideBySideWidth: Math.max(cardsRight + plateCardCluster.width + legendInset,
        playback.singleRowWidth + playback.anchors.leftMargin + playback.anchors.rightMargin
        + 2 * moveSliderBar.horizontalMargin)
    readonly property real canvasLeft: plateCardCluster.width > 0 ? cardsRight : 0
    readonly property bool stackedLegend: hasPreviewData && rightPanel.x - canvasLeft < Theme.rightPanelWidth
    readonly property real bannerBottom: toolpathsExportPill.visible ? toolpathsExportPill.y + toolpathsExportPill.height
        : conflictBanner.visible ? conflictBanner.y + conflictBanner.height : 0
    readonly property real sceneRight: !hasPreviewData ? centerArea.width
        : stackedLegend || !analysisExpanded ? verticalLayerRail.x : rightPanel.x
    readonly property real sceneTop: Math.max(
        hasPreviewData && (stackedLegend || !analysisExpanded) ? rightPanel.y + rightPanel.height : 0,
        bannerBottom)
    // Keep a scrollable row for the HUD and a second row for actions even
    // when both conflict and export banners are present.
    readonly property real actionClearance: Theme.controlHeightSM + 2 * Theme.insetMD
    readonly property real compactFooter: plateCardCluster.width + Theme.spacingMD
        + Theme.controlHeightSM + Theme.insetMD + actionClearance
    readonly property real sceneBottom: !hasPreviewData ? centerArea.height
        : Math.min(toolDock.visible ? toolDock.y : moveSliderBar.y,
                   plateNumberBadge.visible ? plateNumberBadge.y : moveSliderBar.y)
    // The toast's scroll viewport is bounded by the free height, never by
    // cameraFrame. Leave a thumbnail-sized strip for the projected model.
    property bool drawerOpen: false
    property real notificationHeight: 0
    readonly property real reservedNotificationHeight: drawerOpen && hasPreviewData && notificationHeight > 0
        ? Math.min(notificationHeight + Theme.insetMD, Math.max(0, sceneBottom - sceneTop - plateCardCluster.width))
        : 0
    readonly property real toastLeftInset: centerArea.x + canvasLeft
    readonly property real toastRightInset: centerArea.width - sceneRight
    readonly property real toastTopInset: sceneTop + (drawerOpen && hasPreviewData ? plateCardCluster.width : Theme.insetMD)
    readonly property real toastBottomInset: centerArea.height - sceneBottom

    // Express the clear area in canvas coordinates so the shared and
    // standalone viewports use the same projection at any device scale.
    readonly property rect cameraFrame: {
        const w = previewViewportHost.width
        const h = previewViewportHost.height
        if (w <= 0 || h <= 0)
            return Qt.rect(0, 0, 0, 0)
        return Qt.rect(canvasLeft / w, sceneTop / h, Math.max(0, sceneRight - canvasLeft) / w,
                       Math.max(0, sceneBottom - sceneTop - reservedNotificationHeight) / h)
    }

    function cameraButtonLabel(index) {
        switch (index) {
        case 0: return qsTr("顶")
        case 1: return qsTr("前")
        case 2: return qsTr("右")
        default: return qsTr("等轴")
        }
    }

    // preview-4: localized display names for the legend-header view-mode
    // combo. The upstream English display strings stay verbatim in
    // PreviewViewModel::viewModes() (locked by ViewModelSmokeTests
    // ::viewModesExposeUpstreamSixteenModes); only this presentation layer
    // localizes them, index-aligned with viewModes().
    function viewModeDisplayName(index) {
        switch (index) {
        case 0: return qsTr("走线类型")     // Line Type
        case 1: return qsTr("耗材")         // Filament
        case 2: return qsTr("速度")         // Speed
        case 3: return qsTr("层高")         // Layer Height
        case 4: return qsTr("线宽")         // Line Width
        case 5: return qsTr("流量")         // Flow
        case 6: return qsTr("层耗时")       // Layer Time
        case 7: return qsTr("层耗时(对数)") // Layer Time (log)
        case 8: return qsTr("风扇转速")     // Fan Speed
        case 9: return qsTr("温度")         // Temperature
        case 10: return qsTr("摘要")        // Summary
        case 11: return qsTr("实际速度")    // Actual Speed
        case 12: return qsTr("加速度")      // Acceleration
        case 13: return qsTr("抖动")        // Jerk
        case 14: return qsTr("实际流量")    // Actual Flow
        case 15: return qsTr("压力前进")    // Pressure Advance
        default: return ""
        }
    }
    readonly property var localizedViewModeNames: {
        const modes = root.previewVm ? root.previewVm.viewModes : []
        const names = []
        for (let i = 0; i < modes.length; ++i)
            names.push(root.viewModeDisplayName(i))
        return names
    }

    // CANVAS-FOCUS: mirror of PreparePage.handleCanvasKey -- the preview
    // playback key table (upstream preview canvas keys) lives in this
    // function, invoked from Keys.onPressed below while the page root holds
    // active focus.
    function handlePreviewKey(event) {
        if (!root.previewVm)
            return
        // Pin registry (Shortcuts.cpp PREVIEW entries + GLCanvas3D
        // step_slider): Left/Right step the moves slider, Up/Down the layer
        // slider; STEPPING bindings match with Shift or Ctrl added and
        // step x5 while held. Home/End are REPEATING. L/C are plain SHORTCUT
        // bindings (no modifiers, auto-repeat consumed but ignored).
        // Shift+G opens go-to-layer. Space has no preview binding at the
        // pin (GLOBAL SpeedDial, handled in main.qml on Prepare only).
        const stepped = (event.modifiers & (Qt.ControlModifier | Qt.ShiftModifier)) !== 0
        switch (event.key) {
        case Qt.Key_Left:
            root.previewVm.stepCurrentMove(stepped ? -5 : -1)
            event.accepted = true
            break
        case Qt.Key_Right:
            root.previewVm.stepCurrentMove(stepped ? 5 : 1)
            event.accepted = true
            break
        case Qt.Key_Up:
            root.previewVm.moveLayerRange(stepped ? 5 : 1)
            event.accepted = true
            break
        case Qt.Key_Down:
            root.previewVm.moveLayerRange(stepped ? -5 : -1)
            event.accepted = true
            break
        case Qt.Key_Home:
            root.previewVm.setCurrentMove(0)
            event.accepted = true
            break
        case Qt.Key_End:
            root.previewVm.setCurrentMove(root.previewVm.moveCount)
            event.accepted = true
            break
        case Qt.Key_G:
            if ((event.modifiers & Qt.ShiftModifier) && !(event.modifiers & Qt.ControlModifier)) {
                if (root.hasPreviewData)
                    previewLayerRail.openJumpToLayerDialog()
                event.accepted = true
            }
            break
        case Qt.Key_L:
            if (!event.modifiers) {
                if (!event.isAutoRepeat)
                    root.previewVm.setSingleLayer(!root.previewVm.singleLayer)
                event.accepted = true
            }
            break
        case Qt.Key_C:
            if (!event.modifiers) {
                if (!event.isAutoRepeat)
                    root.previewVm.setShowGcodeWindow(!root.previewVm.showGcodeWindow)
                event.accepted = true
            }
            break
        }
    }

    Keys.onPressed: (event) => root.handlePreviewKey(event)

    // Opt-in first-toolpath-frame diagnostic (perf-baseline macOS preview
    // section): with AppSettings preview_first_frame_diag=true, arms on the
    // previewReady false->true transition (parse complete) with the
    // viewport's current scene generation, then logs monotonic elapsed
    // when the renderer presents its first frame that actually drew
    // (Date.now() wall-clock delta; both stamps share the same clock)
    // toolpaths at that generation or newer. Frames from older
    // generations (stale/empty) never satisfy the arm; duplicate
    // sliceLifecycleChanged notifications while armed are ignored.
    // Off by default: two disabled Connections, no per-frame work.
    property bool previewDiagArmed: false
    property double previewDiagReadyMs: 0
    property double previewDiagArmedGen: -1
    readonly property bool previewFirstFrameDiag: {
        const v = AppSettings.value("preview_first_frame_diag", false)
        return v === true || v === "true"
    }
    Connections {
        target: root.previewVm
        enabled: root.previewFirstFrameDiag && root.visible
        function onSliceLifecycleChanged() {
            if (!root.previewVm.previewReady)
                return
            const vp = root.previewViewport
            const gen = vp ? vp.sceneGeneration : -1
            if (!root.previewDiagArmed || gen !== root.previewDiagArmedGen) {
                root.previewDiagArmed = true
                root.previewDiagArmedGen = gen
                root.previewDiagReadyMs = Date.now()
            }
        }
    }
    Connections {
        target: root.previewViewport
        enabled: root.previewFirstFrameDiag
        function onPreviewToolpathFramePresented(gen) {
            if (root.previewDiagArmed && gen >= root.previewDiagArmedGen) {
                console.log("[PREVIEW_FF] ready_to_toolpath_frame_ms=" + Math.round(Date.now() - root.previewDiagReadyMs) + " gen=" + gen)
                root.previewDiagArmed = false
            }
        }
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.borderStrong
    }

    // UI-review-helium P0 parity with the Prepare dock handle: when the
    // sidebar is collapsed (Shift+Tab / Backend.sidebarCollapsed), this
    // 16px strip at the canvas left edge is the visible mouse re-entry.
    Rectangle {
        id: expandHandle
        objectName: "previewSidebarExpandHandle"
        activeFocusOnTab: true
        border.color: activeFocus ? Theme.borderFocus : "transparent"
        Keys.onReturnPressed: root.expandSidebar()
        Keys.onSpacePressed: root.expandSidebar()
        visible: root.sidebarCollapsed
        anchors.left: parent.left
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        width: 16
        z: 30
        color: previewExpandMa.containsMouse ? Theme.bgHover : Theme.bgPanel

        Text {
            anchors.centerIn: parent
            text: "»"
            color: previewExpandMa.containsMouse ? Theme.sidebarAccent : Theme.textTertiary
            font.pixelSize: Theme.fontSizeMD
        }

        MouseArea {
            id: previewExpandMa
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: root.expandSidebar()
        }

        Accessible.role: Accessible.PushButton
        Accessible.name: qsTr("展开侧栏")
        Accessible.onPressAction: root.expandSidebar()
    }

    // Reference-aligned full-bleed Preview layout (shotScreen/预览页.png):
    // LeftSidebar + 100%-area 3D viewport with floating overlays (plate card
    // top-left, legend/stats + G-code window top-right, layer rail right edge,
    // move slider bottom-center). Unsliced Preview keeps the entire canvas
    // clean with zero empty side column or redundant top bar.
    RowLayout {
        anchors.fill: parent
        spacing: 0

        Rectangle {
            id: leftPanel
            objectName: "previewSidebar"
            // UI-review-helium P1: honor the global sidebar collapse (the
            // bare LeftSidebar used to ignore Shift+Tab entirely).
            Layout.preferredWidth: root.sidebarCollapsed ? expandHandle.width : root.leftPanelWidth
            Layout.fillHeight: true
            color: Theme.bgCard
            border.width: 1
            border.color: Theme.borderDefault
            clip: true

            ColumnLayout {
                anchors.fill: parent
                spacing: 0

                Item {
                    Layout.fillWidth: true
                    Layout.fillHeight: true

                    LeftSidebar {
                        anchors.fill: parent
                        visible: !root.sidebarCollapsed
                        editorVm: root.editorVm
                        configVm: root.configVm
                        viewportRef: root.previewViewport
                        processCategory: root.processCategory
                    }
                }
            }
        }

        Item {
            id: centerArea
            Layout.fillWidth: true
            Layout.fillHeight: true

            Item {
                id: previewViewportHost
                anchors.fill: parent
                z: 0

                Loader {
                    id: standalonePreviewViewportLoader
                    anchors.fill: parent
                    active: !root.sharedViewport
                    sourceComponent: Component {
                        GLViewport {
                            cameraOrbitMultiplier: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.cameraOrbitMultiplier : 1.0
                            leftMouseDragAction: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.leftMouseDragAction : 2
                            middleMouseDragAction: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.middleMouseDragAction : 1
                            rightMouseDragAction: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.rightMouseDragAction : 1
                            cameraNavStyle: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.cameraNavStyle : 0
                            reverseZoom: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.reverseZoom : false
                            zoomToMouse: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.zoomToMouse : true
                            freeCamera: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.freeCamera : false
                            canvasType: GLViewport.CanvasPreview
                            previewCameraFrame: root.cameraFrame
                            renderStore: typeof Backend !== "undefined" ? Backend.sceneRenderStore : null
                            navigatorBottomOffset: root.navigatorInset
                            navigatorEnabled: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.show3DNavigator : true
                            meshBatchSourceObjectIndices: root.editorVm ? root.editorVm.meshBatchSourceObjectIndices : []
                            meshBatchVolumeIndices: root.editorVm ? root.editorVm.meshBatchVolumeIndices : []
                            meshBatchInstanceIndices: root.editorVm ? root.editorVm.meshBatchInstanceIndices : []
                            meshBatchVolumeTypes: root.editorVm ? root.editorVm.meshBatchVolumeTypes : []
                            meshBatchExtruderIds: root.editorVm ? root.editorVm.meshBatchExtruderIds : []
                            meshBatchPrintableFlags: root.editorVm ? root.editorVm.meshBatchPrintableFlags : []
                            meshBatchInstanceTransforms: root.editorVm ? root.editorVm.meshBatchInstanceTransforms : []
                            activePlateObjectIndices: root.editorVm ? root.editorVm.activePlateObjectIndices : []
                            currentPlateIndex: root.editorVm ? root.editorVm.currentPlateIndex : 0
                            currentPlatePrintIndex: root.editorVm ? root.editorVm.currentPlatePrintIndex : -1
                            plateCount: root.editorVm ? root.editorVm.plateCount : 1
                            bedWidth: root.editorVm ? root.editorVm.bedWidth : 220
                            bedDepth: root.editorVm ? root.editorVm.bedDepth : 220
                            bedOriginX: root.editorVm ? root.editorVm.bedOriginX : 0
                            bedOriginY: root.editorVm ? root.editorVm.bedOriginY : 0
                            bedShapeType: root.editorVm ? root.editorVm.bedShapeType : 0
                            bedDiameter: root.editorVm ? root.editorVm.bedDiameter : 220
                            bedTextureUrl: root.editorVm ? root.editorVm.bedTextureUrl : ""
                            bedModelMeshData: root.editorVm ? root.editorVm.bedModelMeshData : ""
                            bedTypeTexturesActive: root.editorVm ? root.editorVm.bedTypeTexturesActive : false
                            bedCaliLinesActive: root.editorVm ? root.editorVm.bedCaliLinesActive : false
                            bedTypeImagesDir: root.editorVm ? root.editorVm.bedTypeImagesDir : ""
                            currentPlateBedType: root.editorVm ? root.editorVm.currentPlateBedType : 0
                            layerMin: root.previewVm.currentLayerMin
                            layerMax: root.previewVm.currentLayerMax
                            moveEnd: root.previewVm.currentMoveEnd
                            showTravelMoves: root.previewVm.showTravelMoves
                            roleVisibility: root.previewVm.roleVisibilityMask
                            showBed: root.previewVm.showBed
                            showShells: root.previewVm.showShells
                            showMarker: root.previewVm
                                        ? (root.previewVm.showMarker && root.previewVm.hasToolPosition && root.hasPreviewData)
                                        : false
                            gcodeViewMode: root.previewVm.viewModeIndex
                            markerX: root.previewVm.toolX
                            markerY: root.previewVm.toolY
                            markerZ: root.previewVm.toolZ
                            conflictActive: root.hasPreviewData && root.previewVm ? root.previewVm.hasConflict : false
                            conflictHeightMm: root.previewVm ? root.previewVm.conflictHeightMm : 0
                        }
                    }
                }
            }

            // v5.16 (NAVIGATOR): navigator cube label overlay
            // (upstream ImGuizmo axis/face labels).
            NavigatorLabels {
                id: previewNavigator
                anchors.fill: parent
                viewport: root.previewViewport
            }

            // PREVIEW-ALIGN: current plate number badge (upstream
            // PartPlate::render_only_numbers, orange 01/02 badge).
            Rectangle {
                id: plateNumberBadge
                objectName: "previewPlateNumberBadge"
                visible: root.hasPreviewData
                         && root.editorVm
                         && root.editorVm.plateObjectCount(
                                root.editorVm.currentPlateIndex) > 0
                anchors.right: verticalLayerRail.left
                anchors.bottom: moveSliderBar.top
                anchors.margins: 12
                width: plateNumberText.implicitWidth + 14
                height: 24
                radius: Theme.radiusSM
                color: Theme.markerOrange
                Text {
                    id: plateNumberText
                    anchors.centerIn: parent
                    text: {
                        const idx = root.editorVm
                                ? root.editorVm.currentPlateIndex : 0
                        const n = idx + 1
                        return n < 10 ? ("0" + n) : ("" + n)
                    }
                    color: Theme.textOnAccent
                    font.pixelSize: Theme.fontSizeLG
                    font.bold: true
                }
            }

            // preview-7 (ref shotScreen/预览页.png): clean floating plate
            // thumbnail card(s) at canvas top-left (no stray </> button above).
            ListView {
                id: plateCardCluster
                readonly property var percentages: Backend.sliceService.sliceActivity.percentages ?? ({})
                objectName: "previewPlateCards"
                anchors.left: parent.left
                anchors.top: parent.top
                anchors.leftMargin: Theme.insetMD
                anchors.topMargin: root.bannerBottom + 10
                spacing: 8
                width: count > 0 ? 112 : 0
                height: Math.min(count * 112 + Math.max(0, count - 1) * spacing,
                                 Math.max(0, parent.height - Math.max(root.navigatorInset, previewNavigator.reservedHeight) - y - 10))
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                model: root.editorVm ? root.editorVm.plateCount : 0
                currentIndex: root.editorVm ? root.editorVm.currentPlateIndex : -1
                // The preview bar can reappear when the selected result arrives.
                // Only follow a card clipped by a shrinking rail. A later layout
                // change must not undo the user's scroll to a different plate.
                property real previousHeight: 0
                highlightMoveDuration: 0
                onHeightChanged: {
                    const oldHeight = previousHeight
                    previousHeight = height
                    if (height <= 0 || height >= oldHeight || moving || !currentItem)
                        return
                    const bottom = currentItem.y + currentItem.height - contentY
                    if (bottom > height && bottom <= oldHeight)
                        positionViewAtIndex(currentIndex, ListView.Contain)
                }
                ScrollIndicator.vertical: ScrollIndicator { }

                delegate: Rectangle {
                    objectName: "previewPlateCard" + index
                    enabled: !Backend.sliceService.slicing || Backend.sliceService.sliceActivity.automatic === true
                    opacity: enabled ? 1 : 0.7
                    onActiveFocusChanged: if (activeFocus) plateCardCluster.positionViewAtIndex(index, ListView.Contain)
                    id: plateSummaryCard

                    required property int index
                    readonly property int plateIndex: index
                    readonly property bool isCurrent:
                        root.editorVm
                        && root.editorVm.currentPlateIndex === plateIndex
                    // UI-review-helium P2: the cards were mouse-only.
                    activeFocusOnTab: true
                    // MP-THUMB: plateThumbnailBase64() is a Q_INVOKABLE with
                    // zero QML property dependency — the binding must
                    // reference plateThumbnailRevision so EVERY non-current
                    // card re-queries the instant its async capture lands
                    // (the 7-plate left list used to freeze on stale/empty
                    // thumbnails forever).
                    readonly property string plateThumbBase64: {
                        if (!root.editorVm)
                            return ""
                        const revision = root.editorVm.plateThumbnailRevision
                        if (revision < 0)
                            return ""
                        return isCurrent
                            ? root.editorVm.currentPlateThumbnailBase64
                            : root.editorVm.plateThumbnailBase64(plateIndex)
                    }

                    width: 112
                    height: 112
                    radius: Theme.radiusMD
                    color: Theme.glassWindow
                    border.width: isCurrent ? 1.5 : (activeFocus ? 2 : 1)
                    border.color: isCurrent ? Theme.sidebarAccent
                                : activeFocus ? Theme.borderFocus : Theme.borderSubtle
                    clip: true

                    Keys.onReturnPressed:
                        if (root.editorVm) root.editorVm.setCurrentPlateIndex(plateIndex)
                    Keys.onEnterPressed:
                        if (root.editorVm) root.editorVm.setCurrentPlateIndex(plateIndex)
                    Keys.onSpacePressed:
                        if (root.editorVm) root.editorVm.setCurrentPlateIndex(plateIndex)

                    Accessible.role: Accessible.Button
                    Accessible.name: qsTr("盘 %1").arg(plateIndex + 1)
                    Accessible.onPressAction: if (enabled && root.editorVm) root.editorVm.setCurrentPlateIndex(plateIndex)

                    MouseArea {
                        anchors.fill: parent
                        cursorShape: Qt.PointingHandCursor
                        onClicked: if (root.editorVm)
                            root.editorVm.setCurrentPlateIndex(plateSummaryCard.plateIndex)
                    }

                    ToolTip.visible: !plateSummaryCard.enabled && plateSummaryHover.hovered
                    ToolTip.delay: 400
                    ToolTip.text: qsTr("切片进行中，完成后可切换平板")
                    HoverHandler { id: plateSummaryHover }

                    Image {
                        anchors.fill: parent
                        anchors.margins: 4
                        fillMode: Image.PreserveAspectFit
                        source: plateSummaryCard.plateThumbBase64.length > 0
                            ? (plateSummaryCard.plateThumbBase64.indexOf("data:image/") === 0
                               ? plateSummaryCard.plateThumbBase64
                               : "data:image/png;base64," + plateSummaryCard.plateThumbBase64)
                            : ""
                        visible: plateSummaryCard.plateThumbBase64.length > 0
                        asynchronous: true
                    }

                    // Dark-tinted mini-bed fallback when no thumbnail is
                    // cached (avoids a harsh white square on dark/light canvas).
                    Item {
                        anchors.fill: parent
                        anchors.margins: 4
                        visible: plateSummaryCard.plateThumbBase64.length === 0

                        Rectangle {
                            id: miniBed
                            anchors.fill: parent
                            radius: Theme.radiusSM
                            color: Theme.tipGlassBg
                            border.width: 1
                            border.color: Theme.tipGlassBorder
                        }
                        Canvas {
                            id: miniBedGrid
                            anchors.fill: parent
                            antialiasing: false
                            Connections {
                                target: Theme
                                function onThemeChanged() { miniBedGrid.requestPaint() }
                            }
                            onPaint: {
                                const ctx = getContext("2d")
                                ctx.clearRect(0, 0, width, height)
                                ctx.strokeStyle = Theme.tipGlassBorder
                                ctx.lineWidth = 1
                                const pitch = 12
                                ctx.beginPath()
                                for (let gx = 0.5; gx < width; gx += pitch) {
                                    ctx.moveTo(gx, 0); ctx.lineTo(gx, height)
                                }
                                for (let gy = 0.5; gy < height; gy += pitch) {
                                    ctx.moveTo(0, gy); ctx.lineTo(width, gy)
                                }
                                ctx.stroke()
                            }
                        }
                    }

                    Rectangle {
                        readonly property int percent: plateCardCluster.percentages[plateSummaryCard.index] ?? -1
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.margins: 4
                        visible: percent >= 0
                        color: Theme.bgFloating
                        radius: Theme.radiusSM
                        width: progressText.implicitWidth + 12
                        height: progressText.implicitHeight + 6
                        Text {
                            id: progressText
                            anchors.centerIn: parent
                            text: parent.percent + "%"
                            color: Theme.textPrimary
                            font.pixelSize: Theme.fontSizeSM
                            font.bold: true
                        }
                    }

                    // Embedded top-left plate badge (ref "1" badge).
                    Rectangle {
                        id: plateBadge
                        anchors.left: parent.left
                        anchors.top: parent.top
                        anchors.margins: 4
                        width: plateBadgeLabel.implicitWidth + 10
                        height: plateBadgeLabel.implicitHeight + 4
                        radius: Theme.radiusSM
                        color: Theme.glassWindow
                        Label {
                            id: plateBadgeLabel
                            anchors.centerIn: parent
                            text: root.editorVm
                                ? qsTr("盘 %1").arg(plateSummaryCard.plateIndex + 1)
                                : qsTr("盘")
                            color: Theme.tipGlassText
                            font.pixelSize: Theme.fontSizeXS
                        }
                    }
                }
            }

            // Floating top-center collision warning banner when engine reports a conflict.
            // Upstream gate (GLCanvas3D.cpp:12314-12342): show only when the
            // data is ready AND the toolpaths stay inside the build volume --
            // the outside-bed error takes precedence over the conflict.
            Rectangle {
                id: conflictBanner
                objectName: "conflictBanner"
                visible: root.hasPreviewData && root.previewVm && root.previewVm.hasConflict
                         && root.previewVm.toolpathsContainedInBed
                anchors.top: parent.top
                anchors.topMargin: Theme.insetMD
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.max(0, Math.min(parent.width - 20, conflictBannerRow.implicitWidth + 24))
                height: 38
                radius: Theme.radiusMD
                color: Theme.bgFloating
                border.width: 1.5
                border.color: Theme.statusError
                z: 4

                RowLayout {
                    id: conflictBannerRow
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 8
                    spacing: 8

                    Label {
                        Layout.fillWidth: true
                        text: root.previewVm ? root.previewVm.conflictMessage : ""
                        color: Theme.statusError
                        font.pixelSize: Theme.fontSizeSM
                        font.bold: true
                        elide: Text.ElideRight
                    }

                    CxButton {
                        objectName: "locateConflictLayerButton"
                        text: qsTr("定位冲突层")
                        compact: true
                        onClicked: if (root.previewVm) root.previewVm.jumpToConflictLayer()
                    }
                    // Upstream NotificationManager.cpp:2717-2762 "Jump to":
                    // select the conflicted objects and switch to the Prepare
                    // tab. Enabled while either name resolves in the project
                    // (the wipe-tower case keeps only name2 non-empty).
                    CxButton {
                        objectName: "locateConflictObjectButton"
                        text: qsTr("定位对象")
                        compact: true
                        enabled: !!root.previewVm && !!root.editorVm
                                 && (root.editorVm.sourceIndexForObjectName(root.previewVm.conflictObjectName1) >= 0
                                     || root.editorVm.sourceIndexForObjectName(root.previewVm.conflictObjectName2) >= 0)
                        onClicked: if (root.previewVm) root.previewVm.locateConflict()
                    }
                    CxButton {
                        objectName: "exportToolpathsObjButton"
                        text: qsTr("导出轨迹 OBJ")
                        compact: true
                        enabled: !!root.previewVm && !!root.previewVm.canExportToolpathsObj && !root.previewVm.toolpathsExportRunning
                        onClicked: root.exportToolpathsObj()
                    }
                }
            }

            // Jump-to-Prepare wiring (upstream NotificationManager.cpp:2717-2762):
            // the locate entry selects every resolvable conflicted object in
            // the shared EditorViewModel, then the shell switches to the
            // Prepare tab (upstream switches to TAB_ID_PREPARE).
            Connections {
                target: root.previewVm
                function onConflictLocateRequested(name1, name2) {
                    if (!root.editorVm)
                        return
                    if (root.editorVm.selectObjectsByNames([name1, name2]))
                        Backend.requestSelectTab(Backend.tp3DEditor)
                }
            }

            // Toolpath OBJ export in flight. The export runs in the
            // background, so its state and the cancel command must not depend
            // on the conflict banner: File > Export > "导出轨迹 OBJ..." and
            // the banner button both land here.
            Rectangle {
                id: toolpathsExportPill
                objectName: "toolpathsExportPill"
                readonly property bool exporting: !!root.previewVm && !!root.previewVm.toolpathsExportRunning
                visible: exporting
                anchors.top: parent.top
                anchors.topMargin: conflictBanner.visible ? conflictBanner.anchors.topMargin + conflictBanner.height + 10 : 10
                anchors.horizontalCenter: parent.horizontalCenter
                width: toolpathsExportRow.implicitWidth + 24
                height: 38
                radius: Theme.radiusMD
                color: Theme.bgFloating
                border.width: 1
                border.color: Theme.borderSubtle
                z: 4

                RowLayout {
                    id: toolpathsExportRow
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 8
                    spacing: 8

                    CxBusyIndicator {
                        running: toolpathsExportPill.exporting
                        size: 16
                        Layout.alignment: Qt.AlignVCenter
                    }
                    Label {
                        text: qsTr("正在导出轨迹 OBJ...")
                        color: Theme.textSecondary
                        font.pixelSize: Theme.fontSizeSM
                    }
                    CxButton {
                        objectName: "cancelToolpathsObjButton"
                        text: qsTr("取消")
                        compact: true
                        onClicked: if (root.previewVm) root.previewVm.cancelToolpathsExport()
                    }
                }
            }

            Rectangle {
                visible: !root.hasPreviewData
                anchors.centerIn: parent
                width: Math.min(Math.max(0, parent.width - 32),
                                emptyStateText.implicitWidth + 28)
                height: 40
                radius: Theme.radiusMD
                color: Theme.glassWindowHover
                border.width: 1
                border.color: Theme.borderSubtle

                Label {
                    id: emptyStateText
                    anchors.centerIn: parent
                    width: parent.width - 18
                    text: root.previewVm ? root.previewVm.previewStatusText : qsTr("请先切片或载入 G-code")
                    color: Theme.tipGlassText
                    font.pixelSize: Theme.fontSizeMD
                    elide: Text.ElideRight
                    horizontalAlignment: Text.AlignHCenter
                }
            }

            // Floating right-edge vertical layer slider (shotScreen/预览页.png).
            // Completely hidden when unsliced (upstream show_sliders(false)).
            Rectangle {
                id: verticalLayerRail
                objectName: "previewVerticalRail"
                visible: root.hasPreviewData
                anchors.right: parent.right
                anchors.top: parent.top
                anchors.bottom: moveSliderBar.top
                anchors.topMargin: root.bannerBottom + 10
                anchors.rightMargin: 8
                anchors.bottomMargin: Theme.insetMD
                width: root.targetPreviewLayerRailWidth
                radius: Theme.radiusMD
                color: Theme.bgFloating
                border.width: 1
                border.color: Theme.borderSubtle

                PreviewLayerRail {
                    id: previewLayerRail
                    badgeHost: root.analysisExpanded ? layerReadout : null
                    anchors.fill: parent
                    anchors.margins: 4
                    previewVm: root.previewVm
                    // Batch 4A (rail polish): measurement units for the
                    // persistent handle badges (0 = mm, 1 = in).
                    measurementUnits: typeof Backend !== "undefined" && Backend.settingsViewModel
                                      ? Backend.settingsViewModel.units : 0
                }
            }

            // Floating top-right Legend / Stats / G-code overlay (ref
            // shotScreen/预览页.png). Hidden completely until G-code exists
            // so unsliced Preview never displays a dead white side column.
            Rectangle {
                id: rightPanel
                objectName: "previewLegend"
                visible: root.hasPreviewData
                anchors.right: verticalLayerRail.left
                anchors.rightMargin: 8
                anchors.top: parent.top
                anchors.topMargin: root.bannerBottom + 10
                width: root.rightPanelWidth
                // In a narrow workspace the scrollable legend sits above the
                // model, leaving both rails and the playback row accessible.
                height: Math.max(0, Math.min((plateNumberBadge.visible ? plateNumberBadge.y : moveSliderBar.y) - y - 10,
                                   root.stackedLegend ? Math.max(0, moveSliderBar.y - y - root.compactFooter) : Infinity,
                                   root.stackedLegend ? Math.floor((parent.height - root.bannerBottom)
                                       * (gcodeSourcePanel.visible ? 0.5 : 0.4)) : Infinity,
                                   rightPanelColumn.implicitHeight + 16))
                radius: Theme.radiusLG
                color: Theme.bgFloating
                border.width: 1
                border.color: Theme.borderSubtle
                clip: true

                // Animate only the user's fold action. Animating initial layout
                // or data refresh can reset the scroll offset after a wheel event.
                states: State {
                    name: "folded"
                    when: !root.analysisExpanded
                    PropertyChanges { target: rightPanel; height: rightPanelHeader.implicitHeight + 16 }
                }
                transitions: Transition {
                    enabled: !root.stackedLegend
                    NumberAnimation { property: "height"; duration: Theme.motionFast; easing.type: Theme.easingStandard }
                }

                ColumnLayout {
                    id: rightPanelColumn
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 6

                    // preview-4: upstream first row [fold][</>][view mode].
                    SidePanelHeader {
                        id: rightPanelHeader
                        expanded: root.analysisExpanded
                        onToggleRequested: root.analysisExpanded = !root.analysisExpanded
                        onGcodeWindowToggled: if (root.previewVm) root.previewVm.setShowGcodeWindow(!root.previewVm.showGcodeWindow)
                        currentViewMode: root.previewVm ? root.previewVm.viewModeIndex : 0
                        viewModeNames: root.localizedViewModeNames
                        onViewModeSelected: function(currentIndex) {
                            if (root.previewVm)
                                root.previewVm.setViewModeIndex(currentIndex)
                        }
                    }

                    // Compact status notice when the selected view mode lacks data.
                    Rectangle {
                        id: viewModeStatusPill
                        visible: root.analysisExpanded
                                 && root.previewVm
                                 && !root.previewVm.currentViewModeAvailable
                        Layout.fillWidth: true
                        Layout.preferredHeight: 22
                        radius: Theme.radiusSM
                        color: Theme.bgWarningSubtle
                        border.width: 1
                        // UI-review-helium P2: a warning notice carried the error
                        // pressed-state border; the pair now matches its amber text.
                        border.color: Theme.statusWarning

                        Text {
                            anchors.centerIn: parent
                            text: root.previewVm && root.previewVm.currentViewModeStatus.length > 0
                                  ? root.previewVm.currentViewModeStatus
                                  : qsTr("当前模式无数据")
                            color: Theme.statusWarning
                            font.pixelSize: Theme.fontSizeXS
                            font.bold: true
                            elide: Text.ElideRight
                        }
                    }

                    ColumnLayout {
                        visible: root.analysisExpanded && root.hasPreviewData
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        spacing: 6

                        // Compact camera-preset & live layer/move readout strip
                        // folded into the floating panel (replaces the old 40px
                        // full-width top bar that compressed the 3D viewport).
                        Rectangle {
                            id: previewHeader
                            Layout.fillWidth: true
                            Layout.preferredHeight: cameraStrip.implicitHeight + 8
                            radius: Theme.radiusSM
                            color: Theme.bgInset

                            Flow {
                                id: cameraStrip
                                anchors.verticalCenter: parent.verticalCenter
                                anchors.left: parent.left
                                anchors.right: parent.right
                                anchors.leftMargin: 6
                                anchors.rightMargin: 6
                                spacing: 4

                                Repeater {
                                    model: 4
                                    delegate: Rectangle {
                                        id: cameraPresetButton
                                        required property int index
                                        readonly property int preset: index
                                        width: Math.max(22, cameraLabel.implicitWidth + 10)
                                        height: 20
                                        radius: Theme.radiusXS
                                        color: cameraButtonMouse.containsMouse ? Theme.bgHover : Theme.bgElevated
                                        border.width: 1
                                        border.color: cameraButtonMouse.containsMouse ? Theme.accentDark : Theme.borderSubtle

                                        Text {
                                            id: cameraLabel
                                            anchors.centerIn: parent
                                            text: root.cameraButtonLabel(cameraPresetButton.index)
                                            color: Theme.textPrimary
                                            font.pixelSize: Theme.fontSizeXS
                                        }

                                        MouseArea {
                                            id: cameraButtonMouse
                                            anchors.fill: parent
                                            hoverEnabled: true
                                            cursorShape: Qt.PointingHandCursor
                                            onClicked: root.previewViewport.requestViewPreset(cameraPresetButton.preset)
                                        }
                                    }
                                }

                                Rectangle {
                                    id: previewFitButton
                                    width: Math.max(34, fitLabel.implicitWidth + 10)
                                    height: 20
                                    radius: Theme.radiusXS
                                    color: previewFitMouse.containsMouse ? Theme.bgHover : Theme.bgElevated
                                    border.width: 1
                                    border.color: previewFitMouse.containsMouse ? Theme.accentDark : Theme.borderSubtle

                                    Text {
                                        id: fitLabel
                                        anchors.centerIn: parent
                                        text: qsTr("适配")
                                        color: Theme.textPrimary
                                        font.pixelSize: Theme.fontSizeXS
                                        font.bold: true
                                    }

                                    MouseArea {
                                        id: previewFitMouse
                                        anchors.fill: parent
                                        hoverEnabled: true
                                        cursorShape: Qt.PointingHandCursor
                                        onClicked: root.previewViewport.requestPreviewFit()
                                    }

                                    ToolTip.visible: previewFitMouse.containsMouse
                                    ToolTip.text: qsTr("适配预览视图")
                                    ToolTip.delay: 450
                                }

                                Text {
                                    width: cameraStrip.width
                                    horizontalAlignment: Text.AlignHCenter
                                    text: root.previewVm
                                          ? (qsTr("层 ") + root.previewVm.currentLayerLabel
                                             + " · " + root.previewVm.currentMoveLabel)
                                          : ""
                                    color: Theme.textSecondary
                                    font.pixelSize: Theme.fontSizeXS
                                    font.family: Theme.fontMono
                                    wrapMode: Text.Wrap
                                }
                            }
                        }

                        Item {
                            id: layerReadout
                            objectName: "previewLayerReadout"
                            Layout.fillWidth: true
                            Layout.preferredHeight: previewLayerRail.badgeHeight
                        }

                        ScrollView {
                            id: rightAnalysisStack
                            Layout.fillWidth: true
                            // Both lists must be allowed to shrink. A fixed statistics
                            // height clips the entire source window in stacked mode.
                            Layout.fillHeight: true
                            Layout.preferredHeight: gcodeSourcePanel.visible ? 360 : 460
                            Layout.minimumHeight: root.stackedLegend || root.bannerBottom > 0 ? 48 : 200
                            Layout.maximumHeight: gcodeSourcePanel.visible ? 400 : 620
                            clip: true
                            contentWidth: availableWidth
                            ScrollBar.horizontal.policy: ScrollBar.AlwaysOff

                            ColumnLayout {
                                width: rightAnalysisStack.availableWidth
                                spacing: 6

                                // Reference order (shotScreen/预览页.png):
                                // FeatureType (mode 0) uses VisibilityFilter's
                                // 1:1 5-column table (Line Type | Time | % | Usage | Eye);
                                // gradient/ColorPrint modes use Legend. Avoid showing
                                // two stacked FeatureType tables simultaneously.
                                VisibilityFilter {
                                    Layout.fillWidth: true
                                    previewVm: root.previewVm
                                    visible: root.previewVm
                                             && root.previewVm.viewModeIndex === 0
                                             && sectionAvailable
                                }

                                Legend {
                                    Layout.fillWidth: true
                                    previewVm: root.previewVm
                                    visible: !root.previewVm
                                             || root.previewVm.viewModeIndex !== 0
                                             || !root.previewVm.roleVisibilityAvailable
                                }

                                StatsPanel {
                                    Layout.fillWidth: true
                                    previewVm: root.previewVm
                                }
                            }
                        }

                        Rectangle {
                            id: gcodeSourcePanel
                            visible: root.previewVm && root.previewVm.showGcodeWindow && root.hasPreviewData
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            Layout.preferredHeight: 200
                            Layout.minimumHeight: root.stackedLegend || root.bannerBottom > 0 ? 88 : 150
                            radius: Theme.radiusMD
                            color: Theme.glassFloor
                            border.width: 1
                            border.color: Theme.borderSubtle
                            clip: true

                            ColumnLayout {
                                anchors.fill: parent
                                spacing: 0

                                RowLayout {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: 28
                                    Layout.leftMargin: 8
                                    Layout.rightMargin: 8

                                    Label {
                                        text: qsTr("G-code")
                                        // UI-review-helium P0: the panel floor is the
                                        // pinned-dark glass token, so the header and line
                                        // readouts use the pinned-light glass text pair
                                        // (they used to flip dark with the theme and went
                                        // near-invisible on the dark glass in light mode).
                                        color: Theme.tipGlassText
                                        font.bold: true
                                        font.pixelSize: Theme.fontSizeSM
                                    }
                                    Item { Layout.fillWidth: true }
                                    Label {
                                        text: root.previewVm ? qsTr("行 %1 / %2").arg(root.previewVm.currentGcodeLine).arg(root.previewVm.gcodeLineCount) : qsTr("行 -- / --")
                                        color: Theme.tipGlassTextDim
                                        font.pixelSize: Theme.fontSizeXS
                                    }
                                }

                                ListView {
                                    id: gcodeList
                                    Layout.fillWidth: true
                                    Layout.fillHeight: true
                                    clip: true
                                    model: root.previewVm ? root.previewVm.gcodeLines : []

                                    // The source window resets on selection changes. Follow
                                    // playback, keyboard steps and paused scrubs, but leave
                                    // manual scrolling alone while the cursor is stationary.
                                    function followSelection() {
                                        if (visible && root.previewVm && !moving
                                                && root.previewVm.currentGcodeRowIndex >= 0)
                                            positionViewAtIndex(root.previewVm.currentGcodeRowIndex, ListView.Center)
                                    }
                                    onVisibleChanged: if (visible) Qt.callLater(followSelection)
                                    onModelChanged: Qt.callLater(followSelection)

                                    delegate: Rectangle {
                                        id: gcodeRow
                                        required property var modelData
                                        readonly property bool seekable: modelData.targetMove !== undefined
                                        objectName: "previewSourceLine_" + modelData.line
                                        function seek() {
                                            if (seekable && root.previewVm)
                                                root.previewVm.seekGcodeMove(modelData.line, modelData.targetMove)
                                        }
                                        Accessible.role: seekable ? Accessible.Button : Accessible.StaticText
                                        Accessible.name: modelData.line + " " + modelData.text
                                        Accessible.onPressAction: seek()
                                        HoverHandler {
                                            id: rowHover
                                            enabled: gcodeRow.seekable
                                            cursorShape: Qt.PointingHandCursor
                                        }
                                        TapHandler {
                                            enabled: gcodeRow.seekable
                                            onTapped: gcodeRow.seek()
                                        }
                                        width: gcodeList.width
                                        height: 19
                                        // preview-6: upstream highlights the
                                        // current line with an orange RECT
                                        // BORDER, not a row fill (GCodeViewer.cpp
                                        // :945-947 AddRect over the selected
                                        // line); the row background stays
                                        // transparent for every line.
                                        color: rowHover.hovered ? Theme.glassWindowHover : "transparent"
                                        border.width: gcodeRow.modelData.current ? 1 : 0
                                        border.color: Theme.markerRust

                                        RowLayout {
                                            anchors.fill: parent
                                            anchors.leftMargin: 8
                                            anchors.rightMargin: 8
                                            spacing: 8

                                            Text {
                                                Layout.preferredWidth: Math.max(44, implicitWidth)
                                                text: gcodeRow.modelData.line
                                                // preview-6: every line number is
                                                // orange (LINE_NUMBER_COLOR =
                                                // COL_ORANGE_LIGHT =
                                                // ColorRGBA::ORANGE 0.923,0.504,
                                                // 0.264 -- GCodeViewer.cpp:846 +
                                                // :949-955, ImGuiWrapper.cpp:165).
                                                color: Theme.markerAmber
                                                horizontalAlignment: Text.AlignRight
                                                font.pixelSize: Theme.fontSizeXS
                                                font.family: Theme.fontMono
                                            }
                                            // PREVIEW-GCODE-SOURCE-TOKENS (upstream
                                            // GCodeViewer.cpp:537-540): command yellow
                                            // (0.8,0.8,0), parameters white, comment
                                            // gray (0.7). The ViewModel pre-tokenizes
                                            // each line; QML only colors the parts.
                                            Row {
                                                Layout.fillWidth: true
                                                spacing: 0
                                                clip: true

                                                Text {
                                                    id: gcodeCommandText
                                                    text: gcodeRow.modelData.command
                                                    visible: text.length > 0
                                                    color: Theme.markerYellow
                                                    font.pixelSize: Theme.fontSizeXS
                                                    font.family: Theme.fontMono
                                                }
                                                Text {
                                                    text: gcodeRow.modelData.parameters
                                                          && gcodeCommandText.visible
                                                          ? " " + gcodeRow.modelData.parameters : ""
                                                    visible: text.length > 0
                                                    // Pinned-light glass text: parameters sit on
                                                    // the fixed-dark G-code glass (upstream white).
                                                    color: Theme.tipGlassText
                                                    font.pixelSize: Theme.fontSizeXS
                                                    font.family: Theme.fontMono
                                                }
                                                Text {
                                                    text: gcodeRow.modelData.comment
                                                    visible: text.length > 0
                                                    color: Theme.tipGlassTextDim
                                                    font.pixelSize: Theme.fontSizeXS
                                                    font.family: Theme.fontMono
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Floating bottom-center move/playback slider bar
            // (ref shotScreen/预览页.png bottom progress bar).
            Rectangle {
                id: moveSliderBar
                objectName: "previewMoveBar"
                readonly property real horizontalMargin: Theme.insetMD
                visible: root.hasPreviewData
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.bottom: parent.bottom
                anchors.bottomMargin: Theme.insetMD
                width: Math.max(0, Math.min(760, parent.width - 2 * horizontalMargin,
                            Math.max(parent.width - 140, playback.singleRowWidth + 24)))
                height: Math.max(root.targetPreviewMoveBarHeight, playback.implicitHeight + 12)
                radius: Theme.radiusLG
                color: Theme.bgFloating
                border.width: 1
                border.color: Theme.borderSubtle

                MoveSlider {
                    id: playback
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    anchors.topMargin: 6
                    anchors.bottomMargin: 6
                    previewVm: root.previewVm
                }
            }

            // preview-10: ToolPosition HUD anchored above the floating move bar.
            Flickable {
                id: toolDock
                objectName: "previewToolDock"
                visible: root.previewVm ? (root.previewVm.showMarker && root.previewVm.hasToolPosition && root.hasPreviewData) : false
                anchors.bottom: moveSliderBar.top
                anchors.bottomMargin: Theme.spacingMD
                readonly property real rightLimit: Math.min(root.sceneRight,
                    plateNumberBadge.visible ? plateNumberBadge.x - Theme.spacingXS : verticalLayerRail.x)
                width: Math.min(contentWidth, Math.max(0, rightLimit - root.canvasLeft))
                height: Math.min(contentHeight, Math.max(0, moveSliderBar.y - root.sceneTop
                                                         - plateCardCluster.width - anchors.bottomMargin
                                                         - (root.stackedLegend ? root.actionClearance : 0)))
                x: root.canvasLeft + (rightLimit - root.canvasLeft - width) / 2
                contentWidth: toolPosition.width + toolPosition.companionWidth
                contentHeight: toolPosition.combinedHeight
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                interactive: contentWidth > width || contentHeight > height
                ScrollBar.horizontal: ScrollBar {}
                ScrollBar.vertical: ScrollBar {}
                // Keep the fold control in reach as details or a companion plot open.
                onContentHeightChanged: contentY = Math.max(0, contentHeight - height)
                onContentWidthChanged: contentX = Math.max(0, contentWidth - width)

                ToolPositionTooltip {
                    id: toolPosition
                    objectName: "previewToolPosition"
                    x: companionWidth
                    y: combinedHeight - height
                    previewVm: root.previewVm
                }
            }
        }
    }

    component SidePanelHeader: RowLayout {
        id: sidePanelHeaderRoot
        property bool expanded: true
        signal toggleRequested()
        signal gcodeWindowToggled()
        property int currentViewMode: 0
        property var viewModeNames: []
        signal viewModeSelected(int index)

        Layout.fillWidth: true
        spacing: 6

        // [fold] glyph button (upstream GCodeViewer.cpp:3511-3514).
        // UI-review-helium P2: keyboard focus + tooltip + accessible name on
        // the two bare glyph rectangles.
        Rectangle {
            id: foldButton
            Layout.preferredWidth: 26
            Layout.preferredHeight: 26
            radius: 4
            activeFocusOnTab: true
            color: headerMouse.containsMouse || foldButton.activeFocus ? Theme.bgHover : Theme.bgElevated
            border.width: foldButton.activeFocus ? 2 : 1
            border.color: foldButton.activeFocus ? Theme.borderFocus : Theme.borderSubtle

            Text {
                anchors.centerIn: parent
                text: sidePanelHeaderRoot.expanded ? "<" : ">"
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeXL
            }

            MouseArea {
                id: headerMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: sidePanelHeaderRoot.toggleRequested()
            }

            Keys.onReturnPressed: sidePanelHeaderRoot.toggleRequested()
            Keys.onEnterPressed: sidePanelHeaderRoot.toggleRequested()
            Keys.onSpacePressed: sidePanelHeaderRoot.toggleRequested()

            ToolTip.visible: headerMouse.containsMouse || foldButton.activeFocus
            ToolTip.text: sidePanelHeaderRoot.expanded ? qsTr("折叠面板") : qsTr("展开面板")
            ToolTip.delay: 450

            Accessible.role: Accessible.Button
            Accessible.name: sidePanelHeaderRoot.expanded ? qsTr("折叠面板") : qsTr("展开面板")
        }

        // [</>] G-code window toggle (upstream GCodeViewer.cpp:3517-3521
        // gCodeButtonIcon glyph button -> toggle_show_gcode_window).
        Rectangle {
            id: gcodeToggleButton
            Layout.preferredWidth: 26
            Layout.preferredHeight: 26
            radius: 4
            activeFocusOnTab: true
            color: gcodeToggleMouse.containsMouse || gcodeToggleButton.activeFocus ? Theme.bgHover : Theme.bgElevated
            border.width: gcodeToggleButton.activeFocus ? 2 : 1
            border.color: gcodeToggleButton.activeFocus ? Theme.borderFocus : Theme.borderSubtle

            Text {
                anchors.centerIn: parent
                text: "</>"
                color: Theme.textPrimary
                font.pixelSize: Theme.fontSizeXS
                font.bold: true
            }

            MouseArea {
                id: gcodeToggleMouse
                anchors.fill: parent
                hoverEnabled: true
                cursorShape: Qt.PointingHandCursor
                onClicked: sidePanelHeaderRoot.gcodeWindowToggled()
            }

            Keys.onReturnPressed: sidePanelHeaderRoot.gcodeWindowToggled()
            Keys.onEnterPressed: sidePanelHeaderRoot.gcodeWindowToggled()
            Keys.onSpacePressed: sidePanelHeaderRoot.gcodeWindowToggled()

            ToolTip.visible: gcodeToggleMouse.containsMouse || gcodeToggleButton.activeFocus
            ToolTip.text: qsTr("显示 / 隐藏 G-code 窗口")
            ToolTip.delay: 450

            Accessible.role: Accessible.Button
            Accessible.name: qsTr("显示 / 隐藏 G-code 窗口")
        }

        // [view mode] combo (upstream GCodeViewer.cpp:3532-3557 BBLBeginCombo
        // over the view_type_items table); row index still equals the
        // upstream view type, display names localized at the QML layer.
        CxComboBox {
            Layout.fillWidth: true
            model: sidePanelHeaderRoot.viewModeNames
            currentIndex: sidePanelHeaderRoot.currentViewMode
            onActivated: sidePanelHeaderRoot.viewModeSelected(currentIndex)
        }
    }
    // File > Export > "导出轨迹 OBJ..." (BBLTopbar -> main.qml -> here) and
    // the conflict-banner button share this one dialog and export path.
    function exportToolpathsObj() {
        toolpathsObjDialog.open()
    }
    FileDialog {
        id: toolpathsObjDialog
        objectName: "toolpathsObjDialog"
        title: qsTr("导出轨迹 OBJ")
        fileMode: FileDialog.SaveFile
        nameFilters: ["Wavefront OBJ (*.obj)"]
        defaultSuffix: "obj"
        onAccepted: {
            // selectedFile is a url: hand its string over and let the
            // view model decode the file:// path (QML url values expose no
            // toLocalFile(); same hand-over as PrepareFileDialogs.qml).
            if (root.previewVm)
                root.previewVm.exportToolpathsToObj(selectedFile.toString())
        }
    }

}
