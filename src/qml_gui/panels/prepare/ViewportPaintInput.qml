import QtQuick
import OWzx

Item {
    id: root
    required property var editorVm
    required property var viewport3d
    readonly property int mode: enabled && root.viewport3d ? root.viewport3d.gizmoMode : -1

    function syncPaintKind() {
        if (!enabled || !editorVm || !viewport3d)
            return
        switch (mode) {
        case GLViewport.GizmoSupportPaint: editorVm.activePaintKind = 0; break
        case GLViewport.GizmoSeamPaint: editorVm.activePaintKind = 1; break
        case GLViewport.GizmoMmuSegmentation: editorVm.activePaintKind = 2; break
        case GLViewport.GizmoFuzzySkin: editorVm.activePaintKind = 3; break
        case GLViewport.GizmoTextureDisplacement: editorVm.activePaintKind = 4; break
        default: editorVm.activePaintKind = -1
        }
    }
    onModeChanged: syncPaintKind()
    Component.onCompleted: syncPaintKind()

    Connections {
        target: root.viewport3d
        enabled: root.enabled && !!root.viewport3d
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
    }
}
