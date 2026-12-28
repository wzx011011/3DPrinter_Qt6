import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Controls.impl as ControlsImpl
import QtQuick.Layouts
import OWzx

// ─────────────────────────────────────────────────────────────────────────────
// AssemblePage.qml — Phase 90 AssembleView shell + CanvasAssembleView host.
//
// Mirrors upstream `class AssembleView : public wxPanel`
// (third_party/OrcaSlicer/src/slic3r/GUI/GUI_Preview.hpp:180), the third
// GLCanvas3D host alongside view3D (Prepare) and preview (Preview).
//
// Canvas-overlay chrome (upstream GUI_Preview.cpp:789-794 enables the return
// toolbar and disables the main toolbar; GLCanvas3D.cpp:8659-8679 renders the
// overlay chain: collapse toolbar, plate-selection toolbar, return toolbar).
// The page has NO permanent top/bottom bars — all controls float over the
// full-height canvas, mirroring shotScreen/装配页.png:
//   top-left  : <> sidebar-collapse toggle + "< Return" white pill
//   top-center: green "1 PLA" plate badge (_render_imgui_select_plate_toolbar)
//   top-right : gizmo icon strip (assemble selectable set is Move/Rotate/
//               Measure/Assembly/MmSegmentation, GLGizmosManager.cpp:93)
//   bottom    : floating "Assembly Control" bar centered at canvas_w/2,
//               canvas_h - 10 (GLCanvas3D.cpp:9897) + "Assembly Info" box in
//               the canvas bottom-right corner (GLCanvas3D.cpp:10024).
// ─────────────────────────────────────────────────────────────────────────────

Item {
    id: root
    required property var editorVm
    property bool shortcutsBlocked: false
    property var configVm
    property var sharedViewport: null
    property string processCategory: ""
    readonly property alias viewportHost: assemblyRenderHost
    readonly property var assembleViewport: root.sharedViewport ? root.sharedViewport : standaloneAssembleViewportLoader.item
    readonly property int gizmoMask: root.editorVm ? root.editorVm.availableGizmoMask : 0
    readonly property int effectiveGizmoMode: root.editorVm && root.editorVm.assemblyMeasureGizmoActive
                                              ? GLViewport.GizmoAssemblyMeasure
                                              : (root.gizmoMask & (1 << root.assembleTransformMode))
                                                ? root.assembleTransformMode : -1
    onGizmoMaskChanged: {
        if (!(root.gizmoMask & (1 << root.assembleTransformMode)))
            root.assembleTransformMode = GLViewport.GizmoMove
    }
    onVisibleChanged: {
        if (!visible && root.editorVm) {
            root.assembleTransformMode = GLViewport.GizmoMove
            root.editorVm.deactivateAssemblyMeasureGizmo()
        }
    }

    // Phase 164 (SW-01): assemble sidebar now sources its width from the
    // Backend sidebar constants (was hardcoded 392 — part of the 7-layer lock).
    readonly property int sidebarWidth: Backend ? Backend.sidebarWidth : 392
    // Upstream collapse toolbar toggles the settings sidebar
    // (GLCanvas3D.cpp:8671 _render_collapse_toolbar overlay). Collapsing frees
    // the canvas width; the viewport re-anchors via the sidebar width binding.
    // UI-review-helium P1: the value is injected by Plater from
    // Backend.sidebarCollapsed, so Prepare/Preview/Assemble share one collapse
    // state instead of this page holding a private copy.
    property bool sidebarCollapsed: false
    property var sidebarToggleRequested: null
    readonly property real canvasWidth: assembleViewportHost.width
    readonly property real toastLeftInset: assembleViewportHost.x
    readonly property real toastRightInset: measurePanel.visible ? width - measurePanel.x : 0
    readonly property real toastTopInset: gizmoStrip.y + gizmoStrip.height + Theme.spacingMD
    readonly property real toastBottomInset: height - Math.min(bottomBar.y,
        assemblyInfoBox.visible ? assemblyInfoBox.y : height, ratioHint.visible ? ratioHint.y : height)

    // Light canvas-overlay surface tokens. Theme carries only dark tokens;
    // values below are sampled from shotScreen/装配页.png:
    //   overlaySurface  #FAFAFA  (top icon strip + measure panel fill, 250,250,250)
    //   pillSurface     #FAFAFC  (back-pill fill, 250,250,252)
    //   floatSurface    #E7E7E7  (bottom bar + info box, adjudicated ref sample)
    //   lightBorder     #C8C8C8  (strip border 200,200,200 / info box 204,208,209)
    //   darkText        #545859  (overlay glyphs, 84,88,89)
    //   badgeGreen      #57DF3D  (plate badge fill, 87,223,61)
    //   badgeText       #004E00  (plate badge glyphs, 0,78,0)
    //   selectFirst     #009688  (selection row 1 / teal accents, 0,150,136 family)
    //   selectSecond    #A437A4  (selection row 2, adjudicated ref sample)
    //   revertOrange    #FF6F00  (revert buttons; upstream resources/images/
    //                             revert_btn.svg stroke color)
    readonly property color overlaySurface: Theme.asmCardBg
    readonly property color pillSurface: Theme.asmCardBgAlt
    readonly property color floatSurface: Theme.asmCardBorder
    readonly property color lightBorder: Theme.asmCardTextDim
    readonly property color darkText: Theme.asmCardText
    readonly property color badgeGreen: Theme.asmMeasureGreen
    readonly property color badgeText: Theme.asmMeasureDark
    // Phase 92 (ASMMEASURE-02): teal accent for the measure panel value text.
    // Points at the ref-sampled measure teal (装配页_测量.png, 0,150,136 family)
    // instead of a gray Theme token so values match the upstream measure-panel
    // teal (#4ec9b0 family) and the on-canvas overlay.
    readonly property color measureAccent: Theme.asmSelectTeal
    readonly property color selectFirst: Theme.asmSelectTeal
    readonly property color selectSecond: Theme.asmPurple
    readonly property color revertOrange: Theme.asmRevertOrange

    // Phase 138 (ASM-01): assembly-canvas transform-mode state. Tracks which
    // Move/Rotate gizmo is active when the Assembly Measure gizmo is off.
    // Mirrors PreparePage's activeGizmoDragMode (PreparePage.qml:19). The
    // gizmoMode binding below drives the viewport; the gizmo strip writes this
    // property gated on editorVm.availableGizmoMask.
    // (Scale is NOT part of the assemble selectable gizmo set
    // (GLGizmosManager.cpp:64-71), so no Scale toggle exists here.)
    property int assembleTransformMode: GLViewport.GizmoMove
    property int activeGizmoDragMode: GLViewport.GizmoMove

    // Phase 138 (ASM-01): switch the active transform gizmo if the mask permits
    // it (mirrors PreparePage.setGizmoIfAvailable at PreparePage.qml:112). No
    // business logic — pure mask-gated routing.
    function setAssembleGizmoIfAvailable(mode) {
        if (!root.editorVm)
            return false
        if ((root.editorVm.availableGizmoMask & (1 << mode)) === 0)
            return false
        root.editorVm.deactivateAssemblyMeasureGizmo()
        root.editorVm.clearMeasureReadout()
        root.assembleTransformMode = root.assembleTransformMode === mode
                                      ? GLViewport.GizmoMove : mode
        return true
    }

    // Filament family token for the top-center plate badge. Upstream shows the
    // active plate chip with its filament material
    // (_render_imgui_select_plate_toolbar, GLCanvas3D.cpp:8909). Pure helper
    // fed by the NOTIFY-backed configVm.currentFilamentPreset property.
    function filamentFamilyAbbrev(name) {
        if (!name)
            return ""
        const tokens = String(name).toUpperCase().split(/[^A-Z]+/)
        const families = ["PLA", "PETG", "PCTG", "PEEK", "HIPS", "PET", "ABS",
                          "ASA", "TPU", "TPC", "PVA", "PEI", "PVB", "PA", "PC",
                          "PP", "PS"]
        for (let i = 0; i < tokens.length; ++i) {
            for (let j = 0; j < families.length; ++j) {
                if (tokens[i] === families[j])
                    return families[j]
            }
        }
        for (let i = 0; i < tokens.length; ++i) {
            for (let j = 0; j < families.length; ++j) {
                if (tokens[i].indexOf(families[j]) === 0)
                    return families[j]
            }
        }
        return ""
    }

    // Bottom-bar "?" tooltip content: the assemble-view shortcut list
    // (GLCanvas3D.cpp:1218-1222 m_shortcuts_assembly_view).
    function assemblyShortcutsTooltip() {
        return qsTr("鼠标左键: 选择对象") + "\n"
             + qsTr("Alt+鼠标左键: 选择零件") + "\n"
             + qsTr("1~16 数字键: 快速更改对象颜色")
    }

    // Measure-panel "?" tooltip content: the measure-gizmo shortcut list
    // (GLGizmoMeasure.cpp:455-460 m_shortcuts).
    function measureShortcutsTooltip() {
        return qsTr("鼠标左键: 选择") + "\n"
             + qsTr("Shift+鼠标左键: 选择点") + "\n"
             + qsTr("Delete: 重新开始选择") + "\n"
             + qsTr("Esc: 退出前取消上一个选择")
    }

    // Clipboard helper (same idiom as dialogs/SysInfoDialog.qml:138-145):
    // QML has no direct clipboard API; a hidden TextEdit's selection copy is
    // the standard Quick idiom. Mirrors the upstream per-row copy button
    // (GLGizmoMeasure.cpp:1938-1942 ClipboardBtn -> wxTheClipboard).
    TextEdit {
        id: clipboardHelper
        visible: false
        textFormat: TextEdit.PlainText
    }
    function copyToClipboard(text) {
        clipboardHelper.text = text
        clipboardHelper.selectAll()
        clipboardHelper.copy()
        clipboardHelper.clear()
    }

    // Phase 92 (ASMMEASURE-01): Ctrl+Y toggles the Assembly measurement gizmo,
    // mirroring upstream GLGizmoAssembly (WXK_CONTROL_Y,
    // GLGizmoAssembly.cpp:45-51). Activability is enforced in the viewmodel
    // (AssembleView + explosion ratio ~= 1.0 + >=2 volumes selected), so this
    // shortcut is a pure routing call — no business logic in QML
    // (AGENTS.md qml-boundaries rule). The same key is redo on Prepare
    // (PreparePage.qml), but AssemblePage owns it within its focus scope.
    Shortcut {
        sequences: ["Ctrl+Y"]
        // Only while this page is the visible one: a hidden AssemblePage
        // instance used to keep Ctrl+Y armed, which made the chord ambiguous
        // with the Prepare-page redo and silenced both.
        enabled: root.visible && root.editorVm !== null && root.editorVm !== undefined
                 && !root.shortcutsBlocked
        onActivated: root.toggleAssemblyMeasure()
    }

    function toggleAssemblyMeasure() {
        if (!root.editorVm || !(root.gizmoMask & (1 << GLViewport.GizmoAssemblyMeasure)))
            return
        root.assembleTransformMode = GLViewport.GizmoMove
        if (root.editorVm.assemblyMeasureGizmoActive)
            root.editorVm.deactivateAssemblyMeasureGizmo()
        else
            root.editorVm.activateAssemblyMeasureGizmo()
    }

    // ── Region 1: left settings sidebar (reused from Prepare) ──
    // Phase 90 reuses LeftSidebar as-is (90-CONTEXT.md decision 6); the shared
    // model data renders the same settings. The canvas now spans the full page
    // height (upstream AssembleView canvas fills its wxSplitter pane; the
    // collapse toolbar hides the sidebar entirely), so the sidebar stretches
    // top-to-bottom and collapses to zero width via the <> toggle.
    LeftSidebar {
        id: leftSidebar
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.left: parent.left
        width: root.sidebarCollapsed ? 0 : root.sidebarWidth
        visible: !root.sidebarCollapsed
        clip: true
        editorVm: root.editorVm
        configVm: root.configVm
        viewportRef: root.assembleViewport
        processCategory: root.processCategory
        onObjectListMenuRequested: function(family, menuX, menuY) {
            if (family >= 7)
                assembleContextMenus.openResolved(family, menuX, menuY)
        }
    }

    // ── 5.2 batch 3: assemble context menus + delete confirm ──
    // The three assemble families (7/8/9) reuse the PrepareContextMenus
    // component file: each menu carries exactly the upstream trio
    // Hide/Show + Delete + Change Filament (GUI_Factories.cpp:2283-2374).
    // Delete rides the standard confirm dialog like every other delete
    // entry (upstream append_menu_item_delete -> Plater::remove_selected).
    PrepareContextMenus {
        id: assembleContextMenus
        editorVm: root.editorVm
        configVm: root.configVm
        onRequestConfirmDelete: {
            assembleDeleteConfirm.dialogTitle = qsTr("删除选中")
            assembleDeleteConfirm.message = qsTr("确定要删除选中的对象吗？可通过撤销（%1）恢复。")
                .arg(Qt.platform.os === "osx" ? "⌘Z" : "Ctrl+Z")
            assembleDeleteConfirm.confirmText = qsTr("删除")
            assembleDeleteConfirm.openWithAction(function() {
                if (root.editorVm) root.editorVm.deleteSelection()
            })
        }
    }
    ConfirmDialog {
        id: assembleDeleteConfirm
        objectName: "assembleDeleteConfirm"
    }

    // ── Region 3: central CanvasAssembleView host ──
    Item {
        id: assembleViewportHost
        objectName: "assemblyCanvasHost"
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        anchors.left: leftSidebar.right
        anchors.right: parent.right

        Item {
            id: assemblyRenderHost
            anchors.fill: parent
            anchors.rightMargin: measurePanel.visible && root.canvasWidth < 2 * measurePanel.width + Theme.rightPanelWidthMin
                                 ? measurePanel.width + 2 * Theme.spacingMD : 0
        }
        Loader {
            id: standaloneAssembleViewportLoader
            anchors.fill: assemblyRenderHost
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
                    canvasType: GLViewport.CanvasAssembleView
                    showBed: false
                    explosionRatio: root.editorVm ? root.editorVm.explosionRatio : 1.0
                    gizmoMode: root.effectiveGizmoMode
                    renderStore: typeof Backend !== "undefined" ? Backend.sceneRenderStore : null
                    bedWidth: root.editorVm ? root.editorVm.bedWidth : 220
                    bedDepth: root.editorVm ? root.editorVm.bedDepth : 220
                    bedOriginX: root.editorVm ? root.editorVm.bedOriginX : 0
                    bedOriginY: root.editorVm ? root.editorVm.bedOriginY : 0
                    bedShapeType: root.editorVm ? root.editorVm.bedShapeType : 0
                    bedDiameter: root.editorVm ? root.editorVm.bedDiameter : 220
                    currentPlateIndex: root.editorVm ? root.editorVm.currentPlateIndex : 0
                    plateCount: root.editorVm ? root.editorVm.plateCount : 0
                    activePlateObjectIndices: root.editorVm ? root.editorVm.activePlateObjectIndices : []
                    meshBatchSourceObjectIndices: root.editorVm ? root.editorVm.meshBatchSourceObjectIndices : []
                    meshBatchInstanceTransforms: root.editorVm ? root.editorVm.meshBatchInstanceTransforms : []
                    assembleHiddenVolumeKeys: root.editorVm ? root.editorVm.assembleHiddenVolumeKeys : []
                    selectedSourceObjectIndex: root.editorVm ? root.editorVm.selectedSourceObjectIndex : -1
                    selectedInstanceIndex: root.editorVm ? root.editorVm.selectedInstanceIndex : -1
                    selectedInstanceKeys: root.editorVm ? root.editorVm.selectedInstanceKeys : []
                    selectedSourceObjectIndices: root.editorVm ? root.editorVm.selectedSourceObjectIndices : []
                    measureOverlayData: root.editorVm ? root.editorVm.measureOverlayData : null
                    extrudersColors: root.editorVm ? root.editorVm.extrudersColors : []
                    brushRadius: root.editorVm ? root.editorVm.supportPaintCursorRadius : 2
                    brushCursorType: root.editorVm ? root.editorVm.supportPaintCursorType : 1
                    paintState: root.editorVm ? root.editorVm.mmuSelectedExtruder + 1 : 1
                    mmuPaintTool: root.editorVm ? root.editorVm.mmuPaintTool : 0
                    mmuBucketEdgeDetection: root.editorVm ? root.editorVm.mmuBucketEdgeDetection : false
                    smartFillAngle: root.editorVm ? root.editorVm.supportPaintSmartFillAngle : 30
                    brushHeightRange: root.editorVm ? root.editorVm.paintHeightRange : 0.2
                    gapArea: root.editorVm ? root.editorVm.supportPaintGapArea : 1
                    paintClippingPosition: root.editorVm ? root.editorVm.paintClippingPosition : 0
                    activePaintInstanceIndex: root.editorVm ? root.editorVm.activePaintInstanceIndex : -1
                    paintClipAnchor: root.editorVm ? root.editorVm.paintClipAnchor : Qt.vector4d(0, 0, 0, 0)
                }
            }
        }
    }

    ViewportPaintInput {
        editorVm: root.editorVm
        viewport3d: root.assembleViewport
        enabled: root.visible && !!root.assembleViewport
    }

    Loader {
        anchors.fill: assembleViewportHost
        z: 10
        active: root.visible && !!root.assembleViewport && root.effectiveGizmoMode === GLViewport.GizmoMmuSegmentation
        sourceComponent: PreparePaintPanels {
            editorVm: root.editorVm
            viewport3d: root.assembleViewport
            gizmoPanelTopOffset: gizmoStrip.secondRow ? 120 : 64
        }
    }

    Loader {
        anchors.fill: assembleViewportHost
        z: 10
        active: root.visible && !!root.assembleViewport && root.effectiveGizmoMode === GLViewport.GizmoMeasure
        sourceComponent: PrepareMeasureAndMeshPanels {
            editorVm: root.editorVm
            viewport3d: root.assembleViewport
            settingsVm: Backend.settingsViewModel
            gizmoPanelTopOffset: gizmoStrip.secondRow ? 120 : 64
        }
    }

    Connections {
        target: root.assembleViewport
        enabled: root.visible && root.assembleViewport !== null

        function onMeasurePickRequested(worldOrigin, worldDirection, pickedSourceIndex, shiftHeld, row) {
            if (root.editorVm)
                root.editorVm.pickMeasureFeatureAt(worldOrigin, worldDirection, pickedSourceIndex, shiftHeld, row)
        }
        function onMeasureHoverLeft() {
            if (root.editorVm)
                root.editorVm.clearMeasureReadout()
        }
        function onObjectPickedSource(sourceIndex) {
            if (!root.editorVm)
                return
            if (sourceIndex < 0)
                root.editorVm.clearObjectSelection()
            else
                root.editorVm.selectSourceObject(sourceIndex)
        }
        function onObjectPickedInstance(source, row, toggle, drag) {
            if (root.editorVm)
                root.editorVm.selectViewportInstance(source, row, toggle, drag)
        }
        function onObjectPickedSourceWithModifiers(source, volume, modifiers) {
            if (root.editorVm && (modifiers & Qt.AltModifier))
                root.editorVm.selectVolumeBySource(source, volume)
        }
        function onBedDragMoveBegin() {
            if (root.editorVm)
                root.editorVm.beginGizmoMoveDrag()
        }
        function onBedDragMoveRequested(delta) {
            if (root.editorVm)
                root.editorVm.applyGizmoMoveDelta(delta.x, delta.y, delta.z)
        }
        function onBedDragMoveEnd() {
            if (root.editorVm)
                root.editorVm.endGizmoMoveDrag()
        }
        function onContextMenuRequested(targetKind, sourceObjectIndex, volumeIndex, instanceIndex, plateIndex, popupX, popupY) {
            // 5.2 batch 3 (upstream Plater.cpp:14214-14265): the assemble
            // canvas routes right-clicks into the three assemble menu
            // families; synchronizeViewportContext classifies them (the
            // current-plate gate is skipped for this canvas).
            if (!root.editorVm)
                return
            var family = root.editorVm.synchronizeViewportContext(
                        targetKind, sourceObjectIndex, volumeIndex,
                        instanceIndex, plateIndex)
            if (family >= 7) {
                const src = root.assembleViewport || assembleViewportHost
                const scene = src.mapToItem(null, popupX, popupY)
                assembleContextMenus.openResolved(family, scene.x, scene.y)
            }
        }
        function onGizmoDragBegin() {
            if (root.editorVm && root.assembleViewport) {
                root.activeGizmoDragMode = root.assembleViewport.gizmoMode
                if (root.activeGizmoDragMode === GLViewport.GizmoRotate)
                    root.editorVm.beginGizmoRotateDrag()
                else if (root.activeGizmoDragMode === GLViewport.GizmoScale)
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
            if (root.editorVm) {
                if (root.activeGizmoDragMode === GLViewport.GizmoRotate)
                    root.editorVm.endGizmoRotateDrag()
                else if (root.activeGizmoDragMode === GLViewport.GizmoScale)
                    root.editorVm.endGizmoScaleDrag()
                else
                    root.editorVm.endGizmoMoveDrag()
            }
        }
    }

    // ── Canvas overlay: sidebar-collapse toggle (canvas top-left) ──
    // Upstream _render_collapse_toolbar (GLCanvas3D.cpp:8671) draws the <>
    // chevron pair at the canvas top-left; clicking it collapses/expands the
    // settings sidebar.
    AbstractButton {
        id: collapseToggle
        objectName: "assemblyToggleSidebar"
        Accessible.name: ToolTip.text
        anchors.top: assembleViewportHost.top
        anchors.topMargin: 6
        anchors.left: assembleViewportHost.left
        anchors.leftMargin: 8
        width: 28
        height: 22
        hoverEnabled: true
        opacity: hovered ? 1.0 : 0.75
        ToolTip.visible: hovered
        ToolTip.text: root.sidebarCollapsed ? qsTr("展开侧栏") : qsTr("收起侧栏")
        ToolTip.delay: 400
        contentItem: Text {
            // Both arrows are in the bundled font, just like the Return control.
            text: root.sidebarCollapsed ? "\u203A\u2039" : "\u2039\u203A"
            color: root.darkText
            font.pixelSize: Theme.fontSizeXL
            font.bold: true
            font.letterSpacing: 1
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: Theme.radiusSM
            color: collapseToggle.hovered ? root.lightBorder : "transparent"
        }
        onClicked: root.sidebarToggleRequested ? root.sidebarToggleRequested() : Backend.requestToggleSidebar()
    }

    // ── Canvas overlay: "< 返回" white pill (upstream return toolbar) ──
    // GUI_Preview.cpp:789-794 enable_return_toolbar(true): the assemble canvas
    // hosts a return affordance instead of a main toolbar; activating it goes
    // back to the Prepare (View3D) canvas.
    AbstractButton {
        id: backPill
        anchors.top: assembleViewportHost.top
        anchors.topMargin: 16
        anchors.left: collapseToggle.right
        anchors.leftMargin: 16
        implicitWidth: pillLabel.implicitWidth + 28
        implicitHeight: 28
        hoverEnabled: true
        opacity: hovered ? 1.0 : 0.92
        contentItem: Text {
            id: pillLabel
            text: "\u2039 " + qsTr("返回")
            color: root.darkText
            font.pixelSize: Theme.fontSizeMD
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle {
            radius: height / 2
            color: root.pillSurface
            border.width: 1
            border.color: backPill.hovered ? root.lightBorder : "transparent"
        }
        onClicked: if (typeof Backend !== "undefined" && Backend)
                       Backend.requestChangeViewMode(Backend.vmView3D)
    }

    // ── Canvas overlay: top-center green plate badge ──
    // _render_imgui_select_plate_toolbar (GLCanvas3D.cpp:8909): the selected
    // plate chip shows the plate number over the filament material. Data comes
    // from the existing editorVm plate index (display is 1-based,
    // PreparePage.qml:1691) + the selected filament preset family.
    Rectangle {
        id: plateBadge
        anchors.top: assembleViewportHost.top
        anchors.topMargin: 8
        objectName: "assemblyPlateBadge"
        x: Math.max(backPill.x + backPill.width + 8,
                    Math.min(assembleViewportHost.x + (root.canvasWidth - width) / 2,
                             assembleViewportHost.x + root.canvasWidth - width - gizmoStrip.width - 24))
        width: 56
        height: 48
        radius: Theme.radiusSM
        color: root.badgeGreen
        readonly property string filamentText:
            root.filamentFamilyAbbrev(root.configVm ? root.configVm.currentFilamentPreset : "")
        Column {
            anchors.centerIn: parent
            spacing: 0
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: String(Math.max(0, root.editorVm ? root.editorVm.currentPlateIndex : 0) + 1)
                color: root.badgeText
                font.pixelSize: Theme.fontSizeLG
                font.bold: true
            }
            Text {
                objectName: "assemblyPlateBadgeFilament"
                anchors.horizontalCenter: parent.horizontalCenter
                text: plateBadge.filamentText
                visible: plateBadge.filamentText.length > 0
                color: root.badgeText
                font.pixelSize: Theme.fontSizeSM
            }
        }
    }

    // ── Canvas overlay: top gizmo icon strip ──
    // Upstream draws the selectable gizmos top-centered on the assemble canvas
    // (GLGizmosManager.cpp:1227-1244); the assemble selectable set is exactly
    // Move/Rotate/Measure/Assembly/MmSegmentation (GLGizmosManager.cpp:64-71).
    Rectangle {
        id: gizmoStrip
        anchors.top: assembleViewportHost.top
        objectName: "assemblyGizmoStrip"
        readonly property real rightLimit: assembleViewportHost.x + root.canvasWidth - Theme.spacingMD
        readonly property bool secondRow: plateBadge.x + plateBadge.width + 8 + width > rightLimit
        anchors.topMargin: secondRow ? 64 : 8
        x: secondRow ? rightLimit - width : Math.min(plateBadge.x + plateBadge.width + 24, rightLimit - width)
        width: stripRow.implicitWidth + 20
        height: 48
        radius: Theme.radiusSM
        color: root.overlaySurface
        border.width: 1
        border.color: root.lightBorder

        Row {
            id: stripRow
            anchors.centerIn: parent
            spacing: 4

            function assembleGizmoTip(label, mode) {
                const avail = !!root.editorVm && ((root.gizmoMask & (1 << mode)) !== 0)
                if (avail)
                    return label
                const reason = root.editorVm ? root.editorVm.gizmoStatusText(mode) : ""
                return reason.length > 0 ? (label + " - " + reason) : label
            }

            CxIconButton {
                cxStyle: CxIconButton.Style.Ghost
                buttonSize: 36
                iconSize: 24
                iconSource: "qrc:/qml/assets/icons/toolbar_move.svg"
                toolTipText: stripRow.assembleGizmoTip(qsTr("移动"), GLViewport.GizmoMove)
                selected: !(root.editorVm && root.editorVm.assemblyMeasureGizmoActive)
                          && root.assembleTransformMode === GLViewport.GizmoMove
                enabled: root.editorVm
                         && ((root.editorVm.availableGizmoMask & (1 << GLViewport.GizmoMove)) !== 0)
                onClicked: root.setAssembleGizmoIfAvailable(GLViewport.GizmoMove)
            }
            CxIconButton {
                cxStyle: CxIconButton.Style.Ghost
                buttonSize: 36
                iconSize: 24
                iconSource: "qrc:/qml/assets/icons/toolbar_rotate.svg"
                toolTipText: stripRow.assembleGizmoTip(qsTr("旋转"), GLViewport.GizmoRotate)
                selected: !(root.editorVm && root.editorVm.assemblyMeasureGizmoActive)
                          && root.assembleTransformMode === GLViewport.GizmoRotate
                enabled: root.editorVm
                         && ((root.editorVm.availableGizmoMask & (1 << GLViewport.GizmoRotate)) !== 0)
                onClicked: root.setAssembleGizmoIfAvailable(GLViewport.GizmoRotate)
            }
            CxIconButton {
                cxStyle: CxIconButton.Style.Ghost
                buttonSize: 36
                iconSize: 24
                objectName: "assemblyMeasureButton"
                iconSource: "qrc:/qml/assets/icons/toolbar_measure.svg"
                toolTipText: stripRow.assembleGizmoTip(qsTr("测量"), GLViewport.GizmoMeasure)
                selected: root.effectiveGizmoMode === GLViewport.GizmoMeasure
                enabled: (root.gizmoMask & (1 << GLViewport.GizmoMeasure)) !== 0
                onClicked: root.setAssembleGizmoIfAvailable(GLViewport.GizmoMeasure)
            }
            CxIconButton {
                objectName: "assemblyToolButton"
                cxStyle: CxIconButton.Style.Ghost
                buttonSize: 36
                iconSize: 24
                iconSource: "qrc:/qml/assets/icons/toolbar_double_directional_arrow.svg"
                toolTipText: stripRow.assembleGizmoTip(qsTr("装配测量"), GLViewport.GizmoAssemblyMeasure)
                selected: root.effectiveGizmoMode === GLViewport.GizmoAssemblyMeasure
                enabled: (root.gizmoMask & (1 << GLViewport.GizmoAssemblyMeasure)) !== 0
                onClicked: root.toggleAssemblyMeasure()
            }
            CxIconButton {
                objectName: "assemblyMmuButton"
                cxStyle: CxIconButton.Style.Ghost
                buttonSize: 36
                iconSize: 24
                iconSource: "qrc:/qml/assets/icons/toolbar_mmu_segmentation.svg"
                toolTipText: stripRow.assembleGizmoTip(qsTr("多色涂装"), GLViewport.GizmoMmuSegmentation)
                selected: root.effectiveGizmoMode === GLViewport.GizmoMmuSegmentation
                enabled: (root.gizmoMask & (1 << GLViewport.GizmoMmuSegmentation)) !== 0
                onClicked: root.setAssembleGizmoIfAvailable(GLViewport.GizmoMmuSegmentation)
            }
        }
    }

    // ── Phase 92 (ASMMEASURE-02): right-side 测量 (Measurement) panel ──
    // Mirrors upstream GLGizmoAssembly::on_render_input_window and the
    // shotScreen/装配页_测量.png right-side panel: header, mode label, two
    // colored per-face selection rows with circular revert buttons
    // (GLGizmoMeasure.cpp:1856-1911), the FACE_FACE selection tip, distance +
    // angle value rows each with a copy-to-clipboard button
    // (GLGizmoMeasure.cpp:1931-1943), and a bottom row with the "?" shortcut
    // help button + right-aligned Done primary button (GLGizmoAssembly.cpp:
    // 116-122). Presentation-only: reads editorVm properties and calls the
    // Q_INVOKABLE activator; all measurement math lives in C++
    // (AssemblyMeasureGeometry + EditorViewModel).
    Rectangle {
        id: measurePanel
        objectName: "assemblyMeasurePanel"
        anchors.top: assembleViewportHost.top
        anchors.bottom: assemblyInfoBox.visible ? assemblyInfoBox.top : assembleViewportHost.bottom
        anchors.right: assembleViewportHost.right
        anchors.rightMargin: Theme.spacingMD
        anchors.topMargin: gizmoStrip.secondRow ? 120 : 64
        anchors.bottomMargin: assemblyInfoBox.visible ? Theme.spacingMD : 64
        width: 220
        visible: root.editorVm && root.editorVm.assemblyMeasureGizmoActive
        color: root.overlaySurface
        border.color: root.lightBorder
        border.width: 1
        radius: Theme.radiusMD
        z: 10

        readonly property int planeSelectionCount: root.editorVm ? root.editorVm.measureFeatureCount : 0

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: Theme.spacingMD
            spacing: Theme.spacingSM

            Label {
                text: qsTr("测量")
                color: root.darkText
                font.pixelSize: Theme.fontSizeLG
                font.bold: true
            }
            Label {
                // ONLY_ASSEMBLY measure mode (GLGizmoAssembly.cpp:25-29).
                text: qsTr("装配测量")
                color: root.darkText
                font.pixelSize: Theme.fontSizeMD
            }
            Rectangle { Layout.preferredHeight: 1; Layout.fillWidth: true; color: root.lightBorder }

            // FACE_FACE selection tip (GLGizmoMeasure.cpp:1858-1862; the
            // upstream tip breaks over two lines).
            Label {
                text: qsTr("在物体上选择 2 个平面，\n使物体相互装配。")
                color: root.darkText
                font.pixelSize: Theme.fontSizeSM
                visible: measurePanel.planeSelectionCount < 2
                Layout.fillWidth: true
                wrapMode: Text.WordWrap
            }

            // Selection row 1 (GLGizmoMeasure.cpp:1864-1885): colored caption +
            // circular revert button once the feature exists (:1878).
            RowLayout {
                spacing: Theme.spacingSM
                visible: measurePanel.planeSelectionCount >= 1
                Layout.fillWidth: true
                Label {
                    text: qsTr("选中 1 平面")
                    color: root.selectFirst
                    font.pixelSize: Theme.fontSizeMD
                    Layout.fillWidth: true
                }
                AbstractButton {
                    id: revertFirst
                    implicitWidth: 24
                    implicitHeight: 24
                    hoverEnabled: true
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("重选")
                    ToolTip.delay: 400
                    Accessible.name: ToolTip.text
                    contentItem: ControlsImpl.IconImage {
                        source: "qrc:/qml/assets/icons/arrow-back-up.svg"
                        sourceSize: Qt.size(16, 16)
                        color: root.revertOrange
                        fillMode: Image.Pad
                    }
                    background: Rectangle {
                        radius: width / 2
                        color: revertFirst.hovered ? root.lightBorder : "transparent"
                        border.width: 1
                        border.color: revertFirst.hovered ? root.revertOrange : root.lightBorder
                    }
                    onClicked: {
                        if (root.editorVm)
                            root.editorVm.clearMeasureReadout()
                    }
                }
            }

            // Selection row 2 (GLGizmoMeasure.cpp:1890-1910): revert button
            // only when BOTH features exist (:1903).
            RowLayout {
                spacing: Theme.spacingSM
                visible: measurePanel.planeSelectionCount >= 2
                Layout.fillWidth: true
                Label {
                    text: qsTr("选中 2 平面")
                    color: root.selectSecond
                    font.pixelSize: Theme.fontSizeMD
                    Layout.fillWidth: true
                }
                AbstractButton {
                    id: revertSecond
                    implicitWidth: 24
                    implicitHeight: 24
                    hoverEnabled: true
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("重选")
                    ToolTip.delay: 400
                    Accessible.name: ToolTip.text
                    contentItem: ControlsImpl.IconImage {
                        source: "qrc:/qml/assets/icons/arrow-back-up.svg"
                        sourceSize: Qt.size(16, 16)
                        color: root.revertOrange
                        fillMode: Image.Pad
                    }
                    background: Rectangle {
                        radius: width / 2
                        color: revertSecond.hovered ? root.lightBorder : "transparent"
                        border.width: 1
                        border.color: revertSecond.hovered ? root.revertOrange : root.lightBorder
                    }
                    onClicked: {
                        if (root.editorVm)
                            root.editorVm.clearMeasureSecondFeature()
                    }
                }
            }

            Rectangle { Layout.preferredHeight: 1; Layout.fillWidth: true; color: root.lightBorder }

            // Distance row (mm, formatted to upstream 3-decimal precision) with
            // the trailing copy button (GLGizmoMeasure.cpp:1931-1943: the row
            // copies "<label>: <value>" to the clipboard).
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingSM
                Label {
                    text: qsTr("距离")
                    color: root.darkText
                    font.pixelSize: Theme.fontSizeMD
                    Layout.preferredWidth: 40
                }
                Label {
                    text: root.editorVm ? root.editorVm.assemblyMeasureDistanceText : ""
                    color: root.measureAccent
                    font.pixelSize: Theme.fontSizeMD
                    font.family: Theme.fontMono
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                }
                AbstractButton {
                    id: copyDistance
                    implicitWidth: 22
                    implicitHeight: 22
                    hoverEnabled: true
                    enabled: root.editorVm
                             && root.editorVm.assemblyMeasureDistanceText.length > 0
                    ToolTip.visible: hovered && enabled
                    ToolTip.text: qsTr("复制到剪贴板")
                    ToolTip.delay: 400
                    contentItem: Image {
                        source: "qrc:/qml/assets/icons/copy.svg"
                        sourceSize: Qt.size(14, 14)
                        fillMode: Image.PreserveAspectFit
                        opacity: copyDistance.enabled ? 1.0 : 0.35
                    }
                    onClicked: {
                        if (root.editorVm)
                            root.copyToClipboard(qsTr("距离") + ": "
                                                 + root.editorVm.assemblyMeasureDistanceText)
                    }
                }
            }

            // Angle row (degrees + glyph, formatted to upstream 3-decimal
            // precision) with the trailing copy button.
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingSM
                Label {
                    text: qsTr("角度")
                    color: root.darkText
                    font.pixelSize: Theme.fontSizeMD
                    Layout.preferredWidth: 40
                }
                Label {
                    text: root.editorVm ? root.editorVm.assemblyMeasureAngleText : ""
                    color: root.measureAccent
                    font.pixelSize: Theme.fontSizeMD
                    font.family: Theme.fontMono
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                }
                AbstractButton {
                    id: copyAngle
                    implicitWidth: 22
                    implicitHeight: 22
                    hoverEnabled: true
                    enabled: root.editorVm
                             && root.editorVm.assemblyMeasureAngleText.length > 0
                    ToolTip.visible: hovered && enabled
                    ToolTip.text: qsTr("复制到剪贴板")
                    ToolTip.delay: 400
                    contentItem: Image {
                        source: "qrc:/qml/assets/icons/copy.svg"
                        sourceSize: Qt.size(14, 14)
                        fillMode: Image.PreserveAspectFit
                        opacity: copyAngle.enabled ? 1.0 : 0.35
                    }
                    onClicked: {
                        if (root.editorVm)
                            root.copyToClipboard(qsTr("角度") + ": "
                                                 + root.editorVm.assemblyMeasureAngleText)
                    }
                }
            }

            Item { Layout.fillHeight: true }  // spacer

            // Bottom row: "?" shortcut-help button left + right-aligned Done
            // primary button (GLGizmoAssembly.cpp:116-122 render_tooltip_button
            // + begin_right_aligned_buttons(Done); Done resets all gizmos).
            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.spacingSM
                AbstractButton {
                    id: panelHelpButton
                    objectName: "assemblyMeasureHelp"
                    implicitWidth: 24
                    implicitHeight: 24
                    hoverEnabled: true
                    ToolTip.visible: hovered
                    ToolTip.text: root.measureShortcutsTooltip()
                    ToolTip.delay: 400
                    contentItem: Text {
                        text: "?"
                        color: Theme.textOnAccent
                        font.pixelSize: Theme.fontSizeMD
                        font.bold: true
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        radius: width / 2
                        // Capture-review P1#5: teal → brand accent (same as
                        // the control-bar help chip above).
                        color: Theme.accent
                        opacity: panelHelpButton.hovered ? 1.0 : 0.9
                    }
                }
                Item { Layout.fillWidth: true }
                CxButton {
                    cxStyle: CxButton.Style.Primary
                    compact: true
                    objectName: "assemblyMeasureDone"
                    text: qsTr("完成")
                    onClicked: if (root.editorVm) root.editorVm.deactivateAssemblyMeasureGizmo()
                }
            }
        }
    }

    // Phase 92 (ASMMEASURE-01): activability hint when the gizmo is NOT active
    // but the user is on AssembleView. Mirrors upstream GLGizmoAssembly::
    // on_get_name hint ("Please confirm explosion ratio = 1 and select at
    // least two volumes."). Shown floating over the canvas above the
    // Assembly Control bar.
    Label {
        id: ratioHint
        objectName: "assemblyRatioHint"
        anchors.bottom: assemblyInfoBox.visible && assemblyInfoBox.raised ? assemblyInfoBox.top : bottomBar.top
        anchors.horizontalCenter: assembleViewportHost.horizontalCenter
        width: Math.min(implicitWidth, root.canvasWidth - Theme.spacingXL)
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        anchors.bottomMargin: Theme.spacingMD
        padding: Theme.spacingSM
        visible: root.editorVm && !root.editorVm.assemblyMeasureGizmoActive
                 && root.editorVm.explosionRatio > 1.01
        text: qsTr("请将爆炸比例重置为 1.00 后再使用测量")
        color: root.darkText
        font.pixelSize: Theme.fontSizeMD
        background: Rectangle { color: root.floatSurface; radius: Theme.radiusSM; border.color: root.lightBorder; border.width: 1 }
        z: 10
    }

    // ── Region 4: floating Assembly Control bar (canvas bottom-center) ──
    // _render_assemble_control positions the AlwaysAutoResize title-less
    // window centered at (canvas_w/2, canvas_h - 10*scale)
    // (GLCanvas3D.cpp:9897-9898) — the bar floats OVER the full-height canvas
    // instead of reserving page height. The bar opens with the 25px "?" help
    // button + accent "|" separator (_render_assembly_tooltip_button,
    // GLCanvas3D.cpp:9839-9865, called first at :9900-9904), then the 爆炸比例
    // group. Upstream slider + DragFloat range is 1.0-3.0 (:9943/:9948); the
    // reset affordance calls editorVm.resetExplosionRatio() (upstream
    // reset_explosion_ratio, GLCanvas3D.hpp:770-771). The slider only writes
    // the property; all rendering/separation logic lives in the viewmodel +
    // renderer (QML-boundaries rule).
    Rectangle {
        id: bottomBar
        anchors.bottom: assembleViewportHost.bottom
        anchors.bottomMargin: Theme.insetMD
        anchors.horizontalCenter: assembleViewportHost.horizontalCenter
        objectName: "assemblyBottomBar"
        width: Math.min(controlRow.implicitWidth + 24, Math.max(0, root.canvasWidth - 16))
        height: 38
        radius: Theme.radiusLG
        color: root.floatSurface
        border.width: 1
        border.color: root.lightBorder
        z: 10

        RowLayout {
            id: controlRow
            anchors.centerIn: parent
            width: parent.width - 24
            spacing: root.canvasWidth < 440 ? Theme.spacingXS : Theme.spacingMD

            // "?" shortcut-help button (25px, GLCanvas3D.cpp:9856
            // button_size = 25*scale) listing the assemble-view shortcuts.
            AbstractButton {
                id: barHelpButton
                implicitWidth: 25
                implicitHeight: 25
                hoverEnabled: true
                ToolTip.visible: hovered
                ToolTip.text: root.assemblyShortcutsTooltip()
                ToolTip.delay: 400
                contentItem: Text {
                    text: "?"
                    color: Theme.textOnAccent
                    font.pixelSize: Theme.fontSizeMD
                    font.bold: true
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    radius: width / 2
                    // Capture-review P1#5 (2026-12-19): the teal #009688
                    // family (selectFirst) is the upstream MEASURE-panel
                    // accent; as the control-bar help chip it fought the
                    // terracotta theme. Brand accent now.
                    color: Theme.accent
                    opacity: barHelpButton.hovered ? 1.0 : 0.9
                }
            }

            // COL_ACTIVE "|" separator after the help button
            // (GLCanvas3D.cpp:9861).
            Label {
                text: "|"
                color: Theme.accent
                font.pixelSize: Theme.fontSizeLG
            }

            Label {
                text: qsTr("爆炸比例")
                color: root.darkText
                font.pixelSize: Theme.fontSizeMD
            }
            CxSlider {
                // Upstream range 1.0-3.0 (bbl_slider_float_style,
                // GLCanvas3D.cpp:9943; DragFloat min 1.0 at :9948) — the
                // explosion-ratio semantic floor is 1.
                from: 1.0
                to: 3.0
                stepSize: 0.01
                value: root.editorVm ? root.editorVm.explosionRatio : 1.0
                implicitWidth: 160
                Layout.fillWidth: true
                Layout.minimumWidth: 48
                onMoved: if (root.editorVm) root.editorVm.explosionRatio = value
            }
            Label {
                text: root.editorVm ? root.editorVm.explosionRatio.toFixed(2) : "1.00"
                color: root.darkText
                font.pixelSize: Theme.fontSizeMD
                font.family: Theme.fontMono
                Layout.preferredWidth: 36
            }
            // Capture-review P0#1 (2026-12-19): this reset affordance was a
            // CxButton Ghost, whose label uses the theme-flipping
            // Theme.textPrimary — on this PINNED-LIGHT overlay bar it turned
            // near-white in dark mode and vanished (重置 invisible in
            // page_assemble_dark_1440). The canvas overlays are pinned light
            // by design (see token block at the top), so the button carries
            // pinned-dark text with hover/focus states, like its neighbors.
            AbstractButton {
                id: resetRatioButton
                objectName: "assemblyResetRatio"
                focusPolicy: Qt.StrongFocus
                hoverEnabled: true
                activeFocusOnTab: true
                Accessible.role: Accessible.Button
                Accessible.name: qsTr("重置")
                contentItem: Text {
                    text: qsTr("重置")
                    color: root.darkText
                    font.pixelSize: Theme.fontSizeMD
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    radius: Theme.radiusSM
                    color: resetRatioButton.hovered ? root.lightBorder : "transparent"
                    border.width: resetRatioButton.activeFocus ? 1 : 0
                    border.color: Theme.borderFocus
                }
                onClicked: if (root.editorVm) root.editorVm.resetExplosionRatio()
            }
        }
    }

    // ── Region 5: Assembly Info box (canvas bottom-right) ──
    // _render_assemble_info (GLCanvas3D.cpp:10001-10042): an independent
    // window pinned to the canvas bottom-right corner (margin 10*scale,
    // :10023-10024) that is HIDDEN when the selection is empty (:10007-10009)
    // and shows two aligned rows: "Volume: %.2f" + "Size: %.2f x %.2f x %.2f"
    // (:10035-10038). Data comes from editorVm.measureDimensions
    // (dx, dy, dz, volume — EditorViewModel.h:159-160).
    Rectangle {
        id: assemblyInfoBox
        objectName: "assemblyInfoBox"
        anchors.right: assembleViewportHost.right
        anchors.bottom: assembleViewportHost.bottom
        anchors.rightMargin: Theme.insetMD
        readonly property bool raised: x < bottomBar.x + bottomBar.width + Theme.spacingMD
        anchors.bottomMargin: raised ? bottomBar.anchors.bottomMargin + bottomBar.height + Theme.spacingMD : Theme.insetMD
        width: infoColumn.implicitWidth + 24
        height: infoColumn.implicitHeight + 16
        radius: Theme.radiusLG
        color: root.floatSurface
        border.width: 1
        border.color: root.lightBorder
        visible: root.editorVm && root.editorVm.selectedObjectCount > 0
                 && (root.editorVm.measureDimensions.x > 0
                     || root.editorVm.measureDimensions.y > 0
                     || root.editorVm.measureDimensions.z > 0)
        z: 10

        ColumnLayout {
            id: infoColumn
            anchors.centerIn: parent
            spacing: 4

            Label {
                text: qsTr("装配体信息")
                color: root.darkText
                font.pixelSize: Theme.fontSizeMD
                font.bold: true
            }
            RowLayout {
                spacing: Theme.spacingSM
                Label {
                    text: qsTr("体积:")
                    color: root.darkText
                    font.pixelSize: Theme.fontSizeMD
                    Layout.preferredWidth: 44
                }
                Label {
                    text: root.editorVm
                          ? root.editorVm.measureDimensions.w.toFixed(2) : ""
                    color: root.darkText
                    font.pixelSize: Theme.fontSizeMD
                    font.family: Theme.fontMono
                }
            }
            RowLayout {
                spacing: Theme.spacingSM
                Label {
                    text: qsTr("尺寸:")
                    color: root.darkText
                    font.pixelSize: Theme.fontSizeMD
                    Layout.preferredWidth: 44
                }
                Label {
                    text: root.editorVm
                          ? root.editorVm.measureDimensions.x.toFixed(2) + " x "
                            + root.editorVm.measureDimensions.y.toFixed(2) + " x "
                            + root.editorVm.measureDimensions.z.toFixed(2) : ""
                    color: root.darkText
                    font.pixelSize: Theme.fontSizeMD
                    font.family: Theme.fontMono
                }
            }
        }
    }
}
