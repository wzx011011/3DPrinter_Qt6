import QtQuick
import QtQuick.Window
import QtQuick.Controls
import QtQuick.Layouts
import OWzx

// B5-B: the view-projected projector frame overlay (upstream
// TextureProjectorFrame): an interactive 2D window dragged over the 3D
// viewport while the active layer uses ViewProjected projection. Dragging
// moves the frame; the corner handles resize it; "从当前视角投影" captures
// the exact 3x4 view_project_matrix from the viewport's live clip matrix +
// frame rect (EditorViewModel::computeViewProjectMatrix, the upstream
// apply_projection_frame math) and writes it to the active layer.
Item {
    id: root

    required property var editorVm
    required property var viewport3d

    readonly property bool active: Boolean(editorVm) && Boolean(viewport3d)
        && viewport3d.gizmoMode === GLViewport.GizmoTextureDisplacement
        && projectorLayerActive()

    // The overlay only applies while the active layer projects from view.
    function projectorLayerActive() {
        if (!editorVm)
            return false
        const rows = editorVm.textureDisplacementLayers
        for (let i = 0; i < rows.length; ++i)
            if (rows[i].slot === editorVm.activeTextureLayerIndex)
                return rows[i].projectionMode === 4 // ViewProjected
        return false
    }

    visible: active
    enabled: active
    anchors.fill: parent

    // The frame: a centered gate, resizable via the corner handles.
    property real frameW: Math.min(width * 0.5, 420)
    property real frameH: frameW
    property real frameX: (width - frameW) / 2
    property real frameY: (height - frameH) / 2

    Rectangle {
        id: gate
        x: root.frameX
        y: root.frameY
        width: root.frameW
        height: root.frameH
        color: Qt.rgba(Theme.accent.r, Theme.accent.g, Theme.accent.b, 0.10)
        border.color: Theme.accent
        border.width: 2

        DragHandler {
            id: dragHandler
            target: null
            onTranslationChanged: {
                root.frameX = Math.max(0, Math.min(root.width - gate.width, gate.x + translation.x))
                root.frameY = Math.max(0, Math.min(root.height - gate.height, gate.y + translation.y))
            }
        }

        // Corner handles: dragging resizes from the approached corner.
        component CornerHandle: Rectangle {
            width: 14
            height: 14
            radius: 3
            color: Theme.accent
            border.color: Theme.bgFloating
            // +1 = right/bottom anchor, -1 = left/top.
            property int horizontalAnchor: 1
            property int verticalAnchor: 1
            property point startTopLeft
            property point startSize

            DragHandler {
                target: null
                onActiveChanged: if (active) {
                    parent.startTopLeft = Qt.point(gate.x, gate.y)
                    parent.startSize = Qt.point(gate.width, gate.height)
                }
                onTranslationChanged: {
                    const isRight = parent.horizontalAnchor >= 0
                    const isBottom = parent.verticalAnchor >= 0
                    const dx = isRight ? translation.x : -translation.x
                    const dy = isBottom ? translation.y : -translation.y
                    const newW = Math.max(40, Math.min(root.width, parent.startSize.x + dx))
                    const newH = Math.max(40, Math.min(root.height, parent.startSize.y + dy))
                    gate.width = newW
                    gate.height = newH
                    if (!isRight)
                        gate.x = parent.startTopLeft.x - (newW - parent.startSize.x)
                    if (!isBottom)
                        gate.y = parent.startTopLeft.y - (newH - parent.startSize.y)
                    root.frameX = gate.x
                    root.frameY = gate.y
                    root.frameW = gate.width
                    root.frameH = gate.height
                }
            }
        }

        CornerHandle {
            horizontalAnchor: -1
            verticalAnchor: -1
            x: -7
            y: -7
        }
        CornerHandle {
            horizontalAnchor: 1
            verticalAnchor: -1
            x: parent.width - 7
            y: -7
        }
        CornerHandle {
            horizontalAnchor: -1
            verticalAnchor: 1
            x: -7
            y: parent.height - 7
        }
        CornerHandle {
            horizontalAnchor: 1
            verticalAnchor: 1
            x: parent.width - 7
            y: parent.height - 7
        }
    }

    // ── Capture row (under the gate) ──
    RowLayout {
        x: gate.x
        y: gate.y + gate.height + 6
        spacing: 6
        CxButton {
            objectName: "texDispProjectorApply"
            text: qsTr("从当前视角投影")
            compact: true
            onClicked: root.captureFromView()
        }
        CxButton {
            text: qsTr("重置框")
            compact: true
            cxStyle: CxButton.Style.Secondary
            onClicked: {
                root.frameW = Math.min(root.width * 0.5, 420)
                root.frameH = root.frameW
                root.frameX = (root.width - root.frameW) / 2
                root.frameY = (root.height - root.frameH) / 2
            }
        }
    }

    // Upstream apply_projection_frame (GLGizmoTextureDisplacement.cpp:3238):
    // the gate rect goes into the viewport's PHYSICAL pixel space (the
    // logical size scaled by the screen's device pixel ratio); the exact 3x4
    // projective map is computed C++-side (composeViewProject with the
    // volume chain) and written into the active layer. Tiling is disabled so
    // the frame's border becomes a hard displacement edge (upstream does the
    // same after a capture).
    function captureFromView() {
        if (!root.editorVm || !root.viewport3d)
            return
        const clip = root.viewport3d.viewProjectionMatrix
        if (!clip || clip.length !== 16)
            return
        const scale = Screen.devicePixelRatio > 0 ? Screen.devicePixelRatio : 1.0
        const fw = gate.width * scale
        const fh = gate.height * scale
        if (fw < 1.0 || fh < 1.0)
            return
        const m = root.editorVm.computeViewProjectMatrix(
            clip, root.viewport3d.width * scale, root.viewport3d.height * scale,
            gate.x * scale, gate.y * scale, fw, fh)
        if (m.length !== 12)
            return
        const layerIndex = activeLayerIndex()
        root.editorVm.updateTextureLayerParam(layerIndex, "view_project_matrix", m)
        root.editorVm.updateTextureLayerParam(layerIndex, "view_project_projective", true)
        root.editorVm.updateTextureLayerParam(layerIndex, "tile_enabled", false)
    }

    function activeLayerIndex() {
        if (!root.editorVm)
            return 0
        const rows = root.editorVm.textureDisplacementLayers
        for (let i = 0; i < rows.length; ++i)
            if (rows[i].slot === root.editorVm.activeTextureLayerIndex)
                return i
        return 0
    }
}
