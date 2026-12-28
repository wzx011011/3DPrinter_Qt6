import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import OWzx

// ─────────────────────────────────────────────────────────────────────────────
// Plater.qml — Single shared GLViewport host (Prepare / Preview / Assemble)
//
// Phase D architecture:
//   - Plater owns ONE persistent GLViewport (`viewportSurface`) shared across
//     PreparePage (CanvasView3D=0), PreviewPage (CanvasPreview=1), and
//     AssemblePage (CanvasAssembleView=2).
//   - Switching viewMode reparents `viewportSurface` into the active page's
//     `viewportHost` inside the same QQuickWindow, preserving the single
//     QRhi context and all resident GPU buffers (zero VRAM duplication).
//   - Per-mode camera state is isolated in RhiViewport's 3-slot ViewportCameraRig.
// ─────────────────────────────────────────────────────────────────────────────

Item {
    id: root

    required property var editorVm
    required property var previewVm
    property var configVm

    // BackendContext::ViewMode: View3D=0 / Preview=1 / AssembleView=2
    required property int viewMode
    property bool shortcutsBlocked: false

    property alias preparePageRef: preparePage
    property alias previewPageRef: previewPage
    property alias assemblePageRef: assemblePage
    property alias sharedViewportRef: viewportSurface

    property bool leftPanelVisible: true
    property string processCategory: ""

    property bool sidebarCollapsed: false
    property int sidebarWidth: Backend ? Backend.sidebarWidth : 392
    property int sidebarMinWidth: Backend ? Backend.sidebarMinWidth : 300
    property int sidebarMaxWidth: Backend ? Backend.sidebarMaxWidth : 520
    property int sidebarDockArea: 0
    property var sidebarToggleRequested: null
    property var sidebarWidthChangeRequested: null
    property real rightOverlayWidth: 0
    property real previewNotificationHeight: 0
    // Only requested sizes participate in this decision. Never feed the
    // resulting collapsed width back into the next layout pass.
    readonly property bool sidebarConstrained: rightOverlayWidth > 0
        && width - rightOverlayWidth - sidebarWidth < previewPage.sideBySideWidth
    readonly property bool sidebarHidden: sidebarCollapsed || sidebarConstrained

    focus: true

    readonly property int vmView3D: 0
    readonly property int vmPreview: 1
    readonly property int vmAssembleView: 2

    readonly property bool hasPreviewData: root.previewVm && root.previewVm.previewReady

    // This message belongs to the failed viewport. Switching results or
    // successfully reallocating the target removes only this alert.
    Label {
        objectName: "previewTargetError"
        parent: previewPage.viewportHost
        visible: root.viewMode === root.vmPreview && viewportSurface.previewTargetFailed
        z: 6
        readonly property rect frame: viewportSurface.previewCameraFrame
        readonly property real frameWidthPx: frame.width > 0 ? parent.width * frame.width : parent.width
        readonly property real frameCenterX: frame.width > 0 ? parent.width * (frame.x + frame.width / 2) : parent.width / 2
        readonly property real frameCenterY: frame.height > 0 ? parent.height * (frame.y + frame.height / 2) : parent.height / 2
        x: Math.round(frameCenterX - width / 2)
        y: Math.round(frameCenterY - height / 2)
        width: Math.max(0, Math.min(420, Math.max(Math.min(260, parent.width - 16), frameWidthPx - 16)))
        padding: 12
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        color: Theme.textPrimary
        font.pixelSize: Theme.fontSizeMD
        text: qsTr("无法分配刀路预览所需的图形资源。请缩小窗口或减少显示层数后重试。")
        Accessible.role: Accessible.AlertMessage
        Accessible.name: text
        background: Rectangle {
            color: Theme.bgFloating
            radius: Theme.radiusMD
            border.color: Theme.statusError
            border.width: 1
        }
    }

    // Single shared 3D viewport instance reparented into the active page's viewportHost.
    GLViewport {
        id: viewportSurface
        parent: root.viewMode === root.vmPreview ? previewPage.viewportHost
              : root.viewMode === root.vmAssembleView ? assemblePage.viewportHost
              : preparePage.viewportHost
        anchors.fill: parent
        z: -1

        canvasType: root.viewMode
        previewCameraFrame: previewPage.cameraFrame
        renderStore: typeof Backend !== "undefined" ? Backend.sceneRenderStore : null

        showBed: root.viewMode === root.vmAssembleView
                 ? false
                 : (root.viewMode === root.vmPreview
                    ? (root.previewVm ? root.previewVm.showBed : true)
                    : true)

        // Shared bed & plate geometry bindings
        plateIconStates: preparePage.plateIconStatesRef
        uniformScale: root.editorVm ? root.editorVm.uniformScale : true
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
        bedExcludeAreas: root.editorVm ? root.editorVm.bedExcludeAreas : []
        bedPrintableHeight: root.editorVm ? root.editorVm.printableHeight : 0
        bedExtruderAreas: root.editorVm ? root.editorVm.extruderPrintableAreas : []
        bedExtruderHeights: root.editorVm ? root.editorVm.extruderPrintableHeights : []
        imexParallelZones: root.editorVm ? root.editorVm.imexParallelZones : []
        imexVizTheme: root.editorVm ? root.editorVm.imexVizTheme : "standard"
        collisionVolumes: root.editorVm ? root.editorVm.collisionVolumes : []
        bedHeightToRod: root.editorVm ? root.editorVm.bedHeightToRod : 0
        bedHeightToLid: root.editorVm ? root.editorVm.bedHeightToLid : 0
        bedHeightLimitActive: root.editorVm
                              && root.editorVm.resolvedPlatePrintSequence(root.editorVm.currentPlateIndex) === 2
        sequentialClearanceActive: root.editorVm
                                   && root.editorVm.resolvedPlatePrintSequence(root.editorVm.currentPlateIndex) === 2
        sequentialClearanceOutline: root.editorVm ? root.editorVm.sequentialClearanceOutline : null
        sequentialClearanceFill: root.editorVm ? root.editorVm.sequentialClearanceFill : null
        sequentialHeightFill: root.editorVm ? root.editorVm.sequentialHeightFill : null
        sequentialClearancePreviewMode: root.editorVm ? root.editorVm.sequentialClearancePreviewMode : false

        // Shared scene batch metadata & selection
        currentPlateIndex: root.editorVm ? root.editorVm.currentPlateIndex : 0
        currentPlatePrintIndex: root.editorVm ? root.editorVm.currentPlatePrintIndex : -1
        plateCount: root.editorVm ? root.editorVm.plateCount : 1
        activePlateObjectIndices: root.editorVm ? root.editorVm.activePlateObjectIndices : []
        meshBatchSourceObjectIndices: root.editorVm ? root.editorVm.meshBatchSourceObjectIndices : []
        meshBatchVolumeIndices: root.editorVm ? root.editorVm.meshBatchVolumeIndices : []
        meshBatchInstanceIndices: root.editorVm ? root.editorVm.meshBatchInstanceIndices : []
        meshBatchVolumeTypes: root.editorVm ? root.editorVm.meshBatchVolumeTypes : []
        meshBatchExtruderIds: root.editorVm ? root.editorVm.meshBatchExtruderIds : []
        meshBatchPrintableFlags: root.editorVm ? root.editorVm.meshBatchPrintableFlags : []
        meshBatchInstanceTransforms: root.editorVm ? root.editorVm.meshBatchInstanceTransforms : []
        selectedSourceObjectIndex: root.editorVm ? root.editorVm.selectedSourceObjectIndex : -1
        selectedInstanceIndex: root.editorVm ? root.editorVm.selectedInstanceIndex : -1
        selectedInstanceKeys: root.editorVm ? root.editorVm.selectedInstanceKeys : []
        selectedSourceObjectIndices: root.editorVm ? root.editorVm.selectedSourceObjectIndices : []
        extrudersColors: root.editorVm ? root.editorVm.extrudersColors : []

        // Camera & navigator preferences
        reverseZoom: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.reverseZoom : false
        zoomToMouse: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.zoomToMouse : true
        freeCamera: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.freeCamera : false
        navigatorEnabled: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.show3DNavigator : true
        navigatorBottomOffset: root.viewMode === root.vmView3D ? preparePage.targetViewportBottomInset
                               : root.viewMode === root.vmPreview ? previewPage.navigatorInset : 0
        cameraOrbitMultiplier: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.cameraOrbitMultiplier : 1.0
        leftMouseDragAction: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.leftMouseDragAction : 2
        middleMouseDragAction: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.middleMouseDragAction : 1
        rightMouseDragAction: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.rightMouseDragAction : 1
        cameraNavStyle: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.cameraNavStyle : 0

        // Prepare-mode tool overlays & wipe tower
        showWipeTower: root.editorVm ? root.editorVm.showWipeTower : false
        wipeTowerWidth: root.editorVm ? root.editorVm.wipeTowerWidth : 10
        wipeTowerDepth: root.editorVm ? root.editorVm.wipeTowerDepth : 10
        wipeTowerHeight: root.editorVm ? root.editorVm.wipeTowerHeight : 50
        wipeTowerX: root.editorVm ? root.editorVm.wipeTowerX : 100
        wipeTowerZ: root.editorVm ? root.editorVm.wipeTowerZ : 25
        wipeTowerHasRealMesh: root.editorVm ? root.editorVm.wipeTowerHasRealMesh : false
        wipeTowerMeshVertices: root.editorVm ? root.editorVm.wipeTowerMeshVertices : []
        hollowMarkerData: root.editorVm ? root.editorVm.hollowMarkerData : null
        advancedCutMarkerData: root.editorVm ? root.editorVm.advancedCutMarkerData : null
        // 5.2 batch B4: pin world positions for the viewport pin hit test.
        advancedCutConnectorPositions: root.editorVm ? root.editorVm.advancedCutConnectorWorldPositions : []
        cutConnectorEditing: root.editorVm ? root.editorVm.advCutConnectors : false
        // 5.2 batch B6: contour part overlay bytes + the panel cut mode the
        // right-click gesture gates on (planar only, upstream GLGizmoCut.cpp:438).
        cutContourOverlayData: root.editorVm ? root.editorVm.cutContourOverlayData : null
        cutMode: root.editorVm ? root.editorVm.cutMode : 0
        hintLocalRotation: root.editorVm ? root.editorVm.selectedHintLocalRotation : []
        coordinatesType: root.editorVm ? root.editorVm.coordinatesType : 0
        brushRadius: root.editorVm ? preparePage._activeBrushRadius() : 2
        brushCursorType: root.editorVm ? preparePage._activeBrushCursorType() : 1
        paintState: root.editorVm ? preparePage._activePaintState() : 1
        cutAxis: root.editorVm ? root.editorVm.cutAxis : 2
        cutPosition: root.editorVm ? root.editorVm.cutPosition : 0.0
        cutPlaneFlipped: root.editorVm ? root.editorVm.cutPlaneFlipped : false
        cutRotationX: root.editorVm ? root.editorVm.cutRotationX : 0
        cutRotationY: root.editorVm ? root.editorVm.cutRotationY : 0
        cutRotationZ: root.editorVm ? root.editorVm.cutRotationZ : 0
        measureOverlayData: root.editorVm ? root.editorVm.measureOverlayData : null
        flattenHoverData: root.editorVm ? root.editorVm.flattenHoverData : null
        paintToolType: root.editorVm ? root.editorVm.supportPaintToolType : 0
        smartFillAngle: root.editorVm ? root.editorVm.supportPaintSmartFillAngle : 30
        mmuPaintTool: root.editorVm ? root.editorVm.mmuPaintTool : 0
        mmuBucketEdgeDetection: root.editorVm ? root.editorVm.mmuBucketEdgeDetection : false
        brushHeightRange: root.editorVm ? root.editorVm.paintHeightRange : 0.2
        gapArea: root.editorVm ? root.editorVm.supportPaintGapArea : 1
        paintClippingPosition: root.editorVm ? root.editorVm.paintClippingPosition : 0
        activePaintInstanceIndex: root.editorVm ? root.editorVm.activePaintInstanceIndex : -1
        paintClipAnchor: root.editorVm ? root.editorVm.paintClipAnchor : Qt.vector4d(0, 0, 0, 0)
        paintOnOverhangsOnly: root.editorVm ? root.editorVm.supportPaintOnOverhangsOnly : false
        paintOverhangAngle: root.editorVm ? root.editorVm.supportPaintOverhangAngle : 0

        // Preview-mode toolpath & playback bindings
        layerMin: root.previewVm ? root.previewVm.currentLayerMin : 0
        layerMax: root.previewVm ? root.previewVm.currentLayerMax : 0
        moveEnd: root.previewVm ? root.previewVm.currentMoveEnd : 0
        showShells: root.previewVm ? root.previewVm.showShells : true
        showTravelMoves: root.previewVm ? root.previewVm.showTravelMoves : true
        roleVisibility: root.previewVm ? root.previewVm.roleVisibilityMask : []
        showMarker: root.previewVm
                    ? (root.previewVm.showMarker && root.previewVm.hasToolPosition && root.hasPreviewData)
                    : false
        gcodeViewMode: root.previewVm ? root.previewVm.viewModeIndex : 0
        markerX: root.previewVm ? root.previewVm.toolX : 0
        markerY: root.previewVm ? root.previewVm.toolY : 0
        markerZ: root.previewVm ? root.previewVm.toolZ : 0
        conflictActive: root.hasPreviewData && root.previewVm ? root.previewVm.hasConflict : false
        conflictHeightMm: root.previewVm ? root.previewVm.conflictHeightMm : 0

        // Assemble-mode bindings
        explosionRatio: root.editorVm ? root.editorVm.explosionRatio : 1.0
        // 5.2 batch 3: the assemble hidden-volume set rides the same property
        // family; the tint applies only on the CanvasAssembleView path.
        assembleHiddenVolumeKeys: root.editorVm ? root.editorVm.assembleHiddenVolumeKeys : []
    }

    // Override gizmoMode while AssemblePage is active and automatically restore
    // PreparePage's imperative gizmoMode when leaving AssemblePage.
    Binding {
        target: viewportSurface
        property: "gizmoMode"
        value: assemblePage.effectiveGizmoMode
        when: root.viewMode === root.vmAssembleView
        restoreMode: Binding.RestoreValue
    }

    // ═══ View3D slot (Prepare) ═══════════════════════════════════════════════
    PreparePage {
        id: preparePage
        anchors.rightMargin: root.rightOverlayWidth
        anchors.fill: parent
        visible: root.viewMode === root.vmView3D
        sharedViewport: viewportSurface
        editorVm: root.editorVm
        configVm: root.configVm
        leftPanelVisible: root.leftPanelVisible
        processCategory: root.processCategory
        sidebarCollapsed: root.sidebarHidden
        sidebarWidth: root.sidebarWidth
        sidebarMinWidth: root.sidebarMinWidth
        sidebarMaxWidth: root.sidebarMaxWidth
        sidebarDockArea: root.sidebarDockArea
        sidebarToggleRequested: root.sidebarToggleRequested
        sidebarWidthChangeRequested: root.sidebarWidthChangeRequested
    }

    // ═══ Preview slot (G-code preview) ═══════════════════════════════════════
    PreviewPage {
        id: previewPage
        anchors.rightMargin: root.rightOverlayWidth
        anchors.fill: parent
        visible: root.viewMode === root.vmPreview
        sharedViewport: viewportSurface
        previewVm: root.previewVm
        drawerOpen: root.rightOverlayWidth > 0
        notificationHeight: root.previewNotificationHeight
        editorVm: root.editorVm
        configVm: root.configVm
        processCategory: root.processCategory
        sidebarToggleRequested: root.sidebarToggleRequested
        sidebarCollapsed: root.sidebarHidden
    }

    // ═══ AssembleView slot ═══════════════════════════════════════════════════
    AssemblePage {
        id: assemblePage
        anchors.rightMargin: root.rightOverlayWidth
        shortcutsBlocked: root.shortcutsBlocked
        anchors.fill: parent
        visible: root.viewMode === root.vmAssembleView
        sharedViewport: viewportSurface
        editorVm: root.editorVm
        configVm: root.configVm
        processCategory: root.processCategory
        sidebarToggleRequested: root.sidebarToggleRequested
        sidebarCollapsed: root.sidebarHidden
    }
}
