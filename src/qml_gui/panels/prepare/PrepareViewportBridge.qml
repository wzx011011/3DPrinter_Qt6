import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

Item {
    id: root
    required property var editorVm
    required property var sharedViewport
    required property var viewport3d
    required property bool pageVisible
    required property var plateIconStates
    required property int viewportBottomInset
    required property var dragModeHolder
    required property var brushRadiusFn
    required property var brushCursorTypeFn
    required property var paintStateFn
    readonly property alias viewportHost: viewportHostItem
    readonly property alias standaloneViewport: standaloneViewportLoader.item

    signal plateIconActivated(int plateIndex, int iconId)
    signal contextMenuResolved(int family, real popupX, real popupY)

                Item {
                    id: viewportHostItem
                    property bool fileDragOverViewport: false
                    function containsFileDrop(x, y) {
                        return root.pageVisible && visible && !!root.viewport3d
                                && contains(mapFromItem(null, x, y))
                    }
                    function placeDroppedSvg(path, x, y) {
                        const point = root.viewport3d.mapFromItem(null, x, y)
                        const hit = root.viewport3d.pickSurfaceAt(point.x, point.y)
                        if (hit && hit.valid) {
                            if (!root.editorVm.placeSvgOnSurface(path, hit.sourceObjectIndex, hit.instanceIndex,
                                                                 hit.position, hit.normal))
                                Backend.postNotification(root.editorVm.statusText, "SVG", 2)
                            return
                        }
                        const bed = root.viewport3d.screenToBedPoint(point.x, point.y)
                        if (root.editorVm.placeSvgAtBedPoint(path, bed.x, bed.y) < 0)
                            Backend.postNotification(root.editorVm.statusText, "SVG", 2)
                    }
                    anchors.fill: parent
                    z: 0

                    Loader {
                        id: standaloneViewportLoader
                        anchors.fill: parent
                        active: !root.sharedViewport
                        sourceComponent: Component {
                            GLViewport {
                                canvasType: GLViewport.CanvasView3D
                                plateIconStates: root.plateIconStates
                                uniformScale: root.editorVm ? root.editorVm.uniformScale : true
                                renderStore: typeof Backend !== "undefined" ? Backend.sceneRenderStore : null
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
                                showWipeTower: root.editorVm ? root.editorVm.showWipeTower : false
                                wipeTowerWidth: root.editorVm ? root.editorVm.wipeTowerWidth : 10
                                wipeTowerDepth: root.editorVm ? root.editorVm.wipeTowerDepth : 10
                                wipeTowerHeight: root.editorVm ? root.editorVm.wipeTowerHeight : 50
                                wipeTowerX: root.editorVm ? root.editorVm.wipeTowerX : 100
                                wipeTowerZ: root.editorVm ? root.editorVm.wipeTowerZ : 25
                                wipeTowerHasRealMesh: root.editorVm ? root.editorVm.wipeTowerHasRealMesh : false
                                wipeTowerMeshVertices: root.editorVm ? root.editorVm.wipeTowerMeshVertices : []
                                paintOverlayData: root.editorVm ? root.editorVm.paintOverlayData : null
                                hollowMarkerData: root.editorVm ? root.editorVm.hollowMarkerData : null
                                brimEarsMarkerData: root.editorVm ? root.editorVm.brimEarsMarkerData : null
                                variableLayerHeightOverlayData: root.editorVm ? root.editorVm.variableLayerHeightBands() : []
                                advancedCutMarkerData: root.editorVm ? root.editorVm.advancedCutMarkerData : null
                                // 5.2 batch B4: pin world positions drive the
                                // viewport's pin-proximity hit test + rect selection.
                                advancedCutConnectorPositions: root.editorVm ? root.editorVm.advancedCutConnectorWorldPositions : []
                                cutConnectorEditing: root.editorVm ? root.editorVm.advCutConnectors : false
                                // 5.2 batch B6: contour part overlay bytes +
                                // the cut mode the right-click gesture gates on.
                                cutContourOverlayData: root.editorVm ? root.editorVm.cutContourOverlayData : null
                                cutMode: root.editorVm ? root.editorVm.cutMode : 0
                                extrudersColors: root.editorVm ? root.editorVm.extrudersColors : []
                                reverseZoom: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.reverseZoom : false
                                zoomToMouse: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.zoomToMouse : true
                                freeCamera: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.freeCamera : false
                                hintLocalRotation: root.editorVm ? root.editorVm.selectedHintLocalRotation : []
                                coordinatesType: root.editorVm ? root.editorVm.coordinatesType : 0
                                navigatorEnabled: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.show3DNavigator : true
                                navigatorBottomOffset: root.viewportBottomInset
                                cameraOrbitMultiplier: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.cameraOrbitMultiplier : 1.0
                                leftMouseDragAction: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.leftMouseDragAction : 2
                                middleMouseDragAction: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.middleMouseDragAction : 1
                                rightMouseDragAction: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.rightMouseDragAction : 1
                                cameraNavStyle: typeof Backend !== "undefined" && Backend.settingsViewModel ? Backend.settingsViewModel.cameraNavStyle : 0
                                brushRadius: root.editorVm ? root.brushRadiusFn() : 2
                                brushCursorType: root.editorVm ? root.brushCursorTypeFn() : 1
                                paintState: root.editorVm ? root.paintStateFn() : 1
                                currentPlateIndex: root.editorVm ? root.editorVm.currentPlateIndex : 0
                                plateCount: root.editorVm ? root.editorVm.plateCount : 0
                                activePlateObjectIndices: root.editorVm ? root.editorVm.activePlateObjectIndices : []
                                meshBatchSourceObjectIndices: root.editorVm ? root.editorVm.meshBatchSourceObjectIndices : []
                                meshBatchVolumeIndices: root.editorVm ? root.editorVm.meshBatchVolumeIndices : []
                                meshBatchInstanceIndices: root.editorVm ? root.editorVm.meshBatchInstanceIndices : []
                                meshBatchVolumeTypes: root.editorVm ? root.editorVm.meshBatchVolumeTypes : []
                                meshBatchExtruderIds: root.editorVm ? root.editorVm.meshBatchExtruderIds : []
                                meshBatchPrintableFlags: root.editorVm ? root.editorVm.meshBatchPrintableFlags : []
                                meshBatchInstanceTransforms: root.editorVm ? root.editorVm.meshBatchInstanceTransforms : []
                                selectedSourceObjectIndex: root.editorVm ? root.editorVm.selectedSourceObjectIndex : -1
                                selectedSourceObjectIndices: root.editorVm ? root.editorVm.selectedSourceObjectIndices : []
                                // PER-INSTANCE-SEL: instance-scoped highlight + gizmo
                                // pivot row of the selected object (-1 = object level).
                                selectedInstanceIndex: root.editorVm ? root.editorVm.selectedInstanceIndex : -1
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
                            }
                        }
                    }

                    Rectangle {
                        anchors.fill: parent
                        color: Theme.overlayDim
                        visible: viewportHostItem.fileDragOverViewport

                        Rectangle {
                            anchors.centerIn: parent
                            width: 260
                            height: 64
                            radius: Theme.radiusXL
                            color: Theme.bgPanel
                            border.width: 1
                            border.color: Theme.accent

                            Text {
                                anchors.centerIn: parent
                                text: qsTr("松开以导入模型")
                                color: Theme.textPrimary
                                font.pixelSize: Theme.fontSizeXL
                                font.bold: true
                            }
                        }
                    }
                }

                Connections {
                    target: root.viewport3d
                    enabled: root.pageVisible && root.viewport3d !== null

                    function onPlateIconActivated(plateIndex, iconId) {
                        root.plateIconActivated(plateIndex, iconId)
                    }
                    function onPlateBodyPicked(plateIndex) {
                        if (root.editorVm)
                            root.editorVm.setCurrentPlateIndex(plateIndex)
                    }
                    function onGizmoModeChanged() {
                        if (!root.viewport3d || !root.editorVm)
                            return
                        const mode = root.viewport3d.gizmoMode
                        if (mode === GLViewport.GizmoSupportPaint)
                            root.editorVm.activePaintKind = 0
                        else if (mode === GLViewport.GizmoSeamPaint)
                            root.editorVm.activePaintKind = 1
                        else if (mode === GLViewport.GizmoMmuSegmentation)
                            root.editorVm.activePaintKind = 2
                        else if (mode === GLViewport.GizmoFuzzySkin)
                            root.editorVm.activePaintKind = 3
                        else if (mode === GLViewport.GizmoTextureDisplacement)
                            root.editorVm.activePaintKind = 4 // B5-B: Paint Kind 4
                        else
                            root.editorVm.activePaintKind = -1
                        if (mode === GLViewport.GizmoHollow)
                            root.editorVm.refreshHollowMarkers()
                        else if (mode === GLViewport.GizmoBrimEars)
                            root.editorVm.refreshBrimEarMarkers()
                        else if (mode === GLViewport.GizmoCut)
                            root.editorVm.refreshAdvancedCutConnectors()
                    }
                    function onObjectPickedSource(sourceIndex) {
                        if (!root.editorVm)
                            return
                        if (root.viewport3d && root.viewport3d.gizmoMode === GLViewport.GizmoMeshBoolean) {
                            // Plain signal carries no volume index (empty-canvas
                            // -1 included): volume picks arrive via the
                            // modifier-carrying signal; a miss changes nothing
                            // in the pin gizmo state machine.
                            if (sourceIndex >= 0)
                                root.editorVm.booleanPickVolume(sourceIndex, -1)
                            return
                        }
                        if (sourceIndex < 0)
                            root.editorVm.clearObjectSelection()
                        else
                            root.editorVm.selectSourceObject(sourceIndex)
                    }
                    // PER-INSTANCE-SEL: plain click on a multi-instance object
                    // routes the clicked instance row to the instance selection
                    // (upstream Selection stores (object, instance) pairs).
                    // Emitted AFTER objectPickedSource, only for rows > 0 —
                    // instance 0 keeps the legacy object-level selection.
                    function onObjectPickedInstance(sourceIndex, instanceIndex) {
                        if (!root.editorVm || sourceIndex < 0 || instanceIndex <= 0)
                            return
                        if (root.editorVm.objectInstanceCountForSource(sourceIndex) > instanceIndex)
                            root.editorVm.selectInstanceBySource(sourceIndex, instanceIndex)
                    }
                    function onObjectPickedSourceWithModifiers(sourceIndex, volumeIndex, modifiers) {
                        if (!root.editorVm)
                            return
                        if (root.viewport3d && root.viewport3d.gizmoMode === GLViewport.GizmoMeshBoolean) {
                            if (sourceIndex >= 0)
                                root.editorVm.booleanPickVolume(sourceIndex, volumeIndex)
                            return
                        }
                        if ((modifiers & Qt.ControlModifier) !== 0)
                            root.editorVm.toggleSourceObjectSelection(sourceIndex)
                        else if ((modifiers & Qt.AltModifier) !== 0)
                            root.editorVm.selectVolumeBySource(sourceIndex, volumeIndex)
                    }
                    function onRectangleSelectionFinished(modifiers, rect, containedIndices) {
                        if (root.editorVm)
                            root.editorVm.selectObjectsInRect(modifiers, rect, containedIndices)
                    }
                    function onContextMenuRequested(targetKind, sourceObjectIndex, volumeIndex, instanceIndex, plateIndex, popupX, popupY) {
                        if (!root.editorVm)
                            return
                        var family = root.editorVm.synchronizeViewportContext(
                                    targetKind, sourceObjectIndex, volumeIndex,
                                    instanceIndex, plateIndex)
                        if (family >= 0)
                            root.contextMenuResolved(family, popupX, popupY)
                    }
                    function onGizmoDragBegin() {
                        if (root.editorVm && root.viewport3d) {
                            root.viewport3d.contextToolInputCaptured = true
                            root.dragModeHolder.activeGizmoDragMode = root.viewport3d.gizmoMode
                            if (root.dragModeHolder.activeGizmoDragMode === GLViewport.GizmoRotate)
                                root.editorVm.beginGizmoRotateDrag()
                            else if (root.dragModeHolder.activeGizmoDragMode === GLViewport.GizmoScale)
                                root.editorVm.beginGizmoScaleDrag()
                            else
                                root.editorVm.beginGizmoMoveDrag()
                        }
                    }
                    function onGizmoMoveRequested(worldDelta) {
                        if (root.editorVm)
                            root.editorVm.applyGizmoMoveDelta(worldDelta.x, worldDelta.y, worldDelta.z)
                    }
                    function onGizmoRotateRequested(axis, radians) {
                        if (root.editorVm)
                            root.editorVm.applyGizmoRotateDelta(axis, radians)
                    }
                    function onGizmoScaleRequested(axis, factor) {
                        if (root.editorVm)
                            root.editorVm.applyGizmoScaleFactor(axis, factor)
                    }
                    function onGizmoDragEnd() {
                        if (root.editorVm && root.viewport3d) {
                            root.viewport3d.contextToolInputCaptured = false
                            if (root.dragModeHolder.activeGizmoDragMode === GLViewport.GizmoRotate)
                                root.editorVm.endGizmoRotateDrag()
                            else if (root.dragModeHolder.activeGizmoDragMode === GLViewport.GizmoScale)
                                root.editorVm.endGizmoScaleDrag()
                            else
                                root.editorVm.endGizmoMoveDrag()
                        }
                    }
                    function onBedDragMoveBegin() {
                        if (root.editorVm && root.viewport3d) {
                            root.viewport3d.contextToolInputCaptured = true
                            root.editorVm.beginGizmoMoveDrag()
                        }
                    }
                    function onBedDragMoveRequested(worldDelta) {
                        if (root.editorVm)
                            root.editorVm.applyGizmoMoveDelta(worldDelta.x, worldDelta.y, worldDelta.z)
                    }
                    function onBedDragMoveEnd() {
                        if (root.editorVm && root.viewport3d) {
                            root.viewport3d.contextToolInputCaptured = false
                            root.editorVm.endGizmoMoveDrag()
                        }
                    }
                    function onMeasurePickRequested(worldOrigin, worldDirection, pickedSourceIndex, shiftHeld) {
                        if (root.editorVm)
                            root.editorVm.pickMeasureFeatureAt(worldOrigin, worldDirection, pickedSourceIndex, shiftHeld)
                    }
                    function onMeasureHoverLeft() {
                        if (root.editorVm)
                            root.editorVm.clearMeasureReadout()
                    }
                    function onPaintHoverRequested(source, worldOrigin, worldDirection, cameraForward) {
                        if (root.editorVm)
                            root.viewport3d.setPaintHoverPoint(root.editorVm.paintHoverPoint(source, worldOrigin, worldDirection, cameraForward))
                    }
                    function onPaintPickRequested(worldOrigin, worldDirection, cameraPosition, cameraForward, pickedSourceIndex, brushRadius, cursorType, paintState, smartFill) {
                        if (root.editorVm && !smartFill)
                            root.editorVm.paintAtFacet(-1, -1, -1, 0.0, 0.0, 0.0, paintState, brushRadius, cursorType, pickedSourceIndex, worldOrigin, worldDirection, cameraPosition, cameraForward)
                    }
                    function onSmartFillPickRequested(worldOrigin, worldDirection, cameraForward, pickedSourceIndex, paintState, smartFillAngle, overhangsOnly, overhangAngle) {
                        if (root.editorVm)
                            root.editorVm.smartFillAtFacet(paintState, smartFillAngle, overhangsOnly, overhangAngle, pickedSourceIndex, worldOrigin, worldDirection, cameraForward)
                    }
                    function onBucketFillPickRequested(worldOrigin, worldDirection, cameraForward, pickedSourceIndex, paintState, seedFillAngle, propagate) {
                        if (root.editorVm)
                            root.editorVm.bucketFillAtFacet(paintState, seedFillAngle, propagate, pickedSourceIndex, worldOrigin, worldDirection, cameraForward)
                    }
                    function onHeightRangePickRequested(worldOrigin, worldDirection, cameraPosition, cameraForward, pickedSourceIndex, paintState, height) {
                        if (root.editorVm)
                            root.editorVm.paintHeightRangeAt(paintState, height, pickedSourceIndex, worldOrigin, worldDirection, cameraPosition, cameraForward)
                    }
                    function onHeightRangeTuned(height) {
                        if (root.editorVm)
                            root.editorVm.paintHeightRange = height
                    }
                    function onBrushRadiusTuned(radius) {
                        if (!root.editorVm)
                            return
                        if (root.viewport3d.gizmoMode === GLViewport.GizmoSeamPaint)
                            root.editorVm.seamPaintCursorRadius = radius
                        else
                            root.editorVm.supportPaintCursorRadius = radius
                    }
                    function onGapAreaTuned(gapArea) {
                        if (root.editorVm)
                            root.editorVm.supportPaintGapArea = gapArea
                    }
                    function onPaintClippingTuned(position) {
                        if (root.editorVm)
                            root.editorVm.paintClippingPosition = position
                    }
                    function onFlattenHoverRequested(worldOrigin, worldDirection, pickedSourceIndex) {
                        if (root.editorVm)
                            root.editorVm.flattenHoverPick(pickedSourceIndex, worldOrigin, worldDirection)
                    }
                    function onFlattenPickRequested(worldOrigin, worldDirection, pickedSourceIndex) {
                        if (root.editorVm)
                            root.editorVm.flattenPickFace(pickedSourceIndex, worldOrigin, worldDirection)
                    }
                    function onCutPlaneDragRequested(position) {
                        if (!root.editorVm)
                            return
                        root.editorVm.cutPosition = position
                    }
                    function onCutPlaneRotateRequested(rotationAxis, deltaDegrees) {
                        if (!root.editorVm)
                            return
                        if (rotationAxis === 1)
                            root.editorVm.cutRotationX = root.editorVm.cutRotationX + deltaDegrees
                        else if (rotationAxis === 2)
                            root.editorVm.cutRotationY = root.editorVm.cutRotationY + deltaDegrees
                        else
                            root.editorVm.cutRotationZ = root.editorVm.cutRotationZ + deltaDegrees
                    }
                    function onBrimEarPickRequested(worldOrigin, worldDirection, pickedSourceIndex, modifiers) {
                        if (root.editorVm)
                            root.editorVm.placeBrimEarPoint(pickedSourceIndex, worldOrigin, worldDirection, modifiers)
                    }
                    function onBrimEarRightClickRequested(worldOrigin, worldDirection, pickedSourceIndex) {
                        if (root.editorVm)
                            root.viewport3d.brimRightClickHandled = root.editorVm.rightClickBrimEarPoint(pickedSourceIndex, worldOrigin, worldDirection)
                    }
                    function onBrimEarRadiusWheelRequested(steps) {
                        if (root.editorVm)
                            root.editorVm.adjustBrimEarRadiusByWheel(steps)
                    }
                    function onBrimEarHoverRequested(worldOrigin, worldDirection, pickedSourceIndex) {
                        if (root.editorVm)
                            root.editorVm.updateBrimEarHover(pickedSourceIndex, worldOrigin, worldDirection)
                    }
                    function onBrimEarHoverLeaveRequested() {
                        if (root.editorVm)
                            root.editorVm.clearBrimEarHover()
                    }
                    function onBrimEarDragMoveRequested(worldOrigin, worldDirection) {
                        if (root.editorVm)
                            root.editorVm.moveBrimEarPointDrag(worldOrigin, worldDirection)
                    }
                    function onBrimEarDragEndRequested() {
                        if (root.editorVm)
                            root.editorVm.endBrimEarPointDrag()
                    }
                    function onBrimRectSelectFinished(modifiers, rect, viewportSize, viewMatrix, projectionMatrix) {
                        if (root.editorVm)
                            root.editorVm.applyBrimEarRectSelection(rect, viewportSize, viewMatrix, projectionMatrix, modifiers)
                    }
                    function onHollowPickRequested(worldOrigin, worldDirection, pickedSourceIndex) {
                        if (root.editorVm)
                            root.editorVm.placeHollowPoint(pickedSourceIndex, worldOrigin, worldDirection)
                    }
                    function onCutConnectorPickRequested(worldPlaneHit, pickedSourceIndex) {
                        if (root.editorVm)
                            root.editorVm.placeCutConnector(pickedSourceIndex, worldPlaneHit)
                    }
                    // 5.2 batch B4: a click ON an existing pin selects it
                    // (Shift adds, Alt deselects) instead of placing a
                    // duplicate pin on top of it (upstream
                    // is_selection_changed, GLGizmoCut.cpp:3945-3957).
                    function onCutConnectorPinPicked(pinIndex, modifiers) {
                        if (!root.editorVm)
                            return
                        const shift = (modifiers & Qt.ShiftModifier) !== 0
                        const alt = (modifiers & Qt.AltModifier) !== 0
                        root.editorVm.selectCutConnector(pinIndex, shift, alt)
                    }
                    function onCutConnectorRectSelectFinished(pinIndices, additive) {
                        if (root.editorVm)
                            root.editorVm.selectCutConnectorsInList(pinIndices, additive)
                    }
                    // 5.2 batch B6 (upstream GLGizmoCut.cpp:438-446): a right
                    // click in planar cut mode toggles the contour part under
                    // the cursor. The handshake mirrors brimRightClickHandled:
                    // a consumed click (part toggled) suppresses the context
                    // menu, a miss keeps it. Pure forwarder: the pick math
                    // stays in the viewport + the view model.
                    function onCutContourRightClickRequested(originPoint, dirPoint, pickedSourceIndex) {
                        if (!root.editorVm)
                            return
                        root.viewport3d.cutContourRightClickHandled =
                            root.editorVm.toggleCutContourByRay(originPoint, dirPoint, pickedSourceIndex)
                    }
                }

                // SEL-MODIFIERS-RECT: rubber-band selection band (upstream
                // GLSelectionRectangle::render, GLSelectionRectangle.cpp:57-121
                // -- dashed screen-space line loop). The drag rect comes from
                // the viewport in item-local pixels; this overlay only draws
                // it (same C++-computed/QML-drawn pattern as plateAnchors).
                Rectangle {
                    readonly property rect band: root.viewport3d ? root.viewport3d.selectionRubberBand : Qt.rect(0, 0, 0, 0)
                    x: band.x
                    y: band.y
                    width: band.width
                    height: band.height
                    visible: Boolean(root.viewport3d) && root.viewport3d.selectionRubberBandActive
                    color: "transparent"
                    border.color: Theme.accent
                    border.width: 1
                    z: 97
                }
}
