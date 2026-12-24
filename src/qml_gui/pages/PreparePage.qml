import QtQuick
pragma ComponentBehavior: Bound
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs
import OWzx

Item {
    id: root
    required property var editorVm
    required property var configVm
    property var sharedViewport: null
    readonly property alias viewportHost: viewportBridge.viewportHost
    readonly property var viewport3d: root.sharedViewport ? root.sharedViewport : viewportBridge.standaloneViewport
    readonly property var viewport3dRef: viewport3d
    readonly property var plateIconStatesRef: viewportArea.plateIconStates
    property string processCategory: ""
    property bool leftPanelVisible: true
    property int activeGizmoDragMode: GLViewport.GizmoMove
    readonly property int gizmoPanelTopOffset: 74
    readonly property bool visualCompareActive: typeof Backend !== "undefined" && Backend.visualCompareMode
    // Phase 241 (PAGE-04): units preference (upstream use_inches, Preferences.cpp:1109)
    // for readouts — display-only mm <-> inch; stored transforms stay mm.
    readonly property var settingsVm: (typeof Backend !== "undefined" && Backend) ? Backend.settingsViewModel : null
    readonly property int targetViewportTopInset: 58
    readonly property int targetViewportBottomInset: 50
    // Q11-⑦: the bottom plate bar is gone per AGENTS.md (off-design UI is removed
    // together with its locks, not resurrected; plate add/switch live on GLToolbars
    // + plate context menus, per-plate state on PlateSettingsDialog). v5.16
    // (NAVIGATOR): the cube replaces the old flat view-button row; the bottom inset
    // reserves room for the navigator cube only.
    // Phase 4: sidebar dockable 三态透传 (Backend → Plater → PreparePage → DockableSidebar)
    property bool sidebarCollapsed: false
    // Phase 164 (SW-01): sidebar resizable within [300, 520] — was min==max==392
    // (no-op drag handle); bound to Backend.* (kSidebar{Min,Max,Default}Width).
    property int sidebarWidth: Backend ? Backend.sidebarWidth : 392
    property int sidebarMinWidth: Backend ? Backend.sidebarMinWidth : 300
    property int sidebarMaxWidth: Backend ? Backend.sidebarMaxWidth : 520
    property int sidebarDockArea: 0   // 0=Left, 1=Right
    // sidebar 操作回调 (转发到 Backend, 由 main.qml 注入)
    property var sidebarToggleRequested: null
    property var sidebarWidthChanged: null
    property real rightOverlayWidth: 0
    focus: true
    // CANVAS-FOCUS: upstream plater letter keys are canvas events -- they
    // reach GLCanvas3D only while the canvas is the focused child. This page
    // root is the focus proxy of the canvas in QML, so claim active focus
    // whenever the page becomes visible (fresh launch, page switches, popup
    // close). The immediate call covers runtime switches; the deferred timer
    // covers the initial grab, where the Plater root's own focus:true wins
    // ordering during construction.
    onVisibleChanged: if (visible) forceActiveFocus()
    Timer {
        running: root.visible
        interval: 0
        onTriggered: root.forceActiveFocus()
    }

    readonly property string undoKey: Qt.platform.os === "osx" ? "⌘Z" : "Ctrl+Z"
    ConfirmDialog {
        id: deleteConfirm
        objectName: "prepareDeleteConfirm"
        cancelText: qsTr("取消")
        destructive: true
    }

    function confirmDeleteSelection() {
        deleteConfirm.dialogTitle = qsTr("删除选中")
        deleteConfirm.message = qsTr("确定要删除选中的对象吗？可通过撤销（%1）恢复。").arg(root.undoKey)
        deleteConfirm.confirmText = qsTr("删除")
        deleteConfirm.openWithAction(function() {
            if (root.editorVm) root.editorVm.deleteSelection()
        })
    }

    // P15.9: shared per-plate delete confirmation. The plate context menu and
    // the anchored plate clusters both land here so destructive plate actions
    // keep the confirm step (v5.14 UI-REVIEW blocker) and target the same
    // Backend API (editorVm.deletePlate).
    function confirmDeletePlateAt(plateIdx) {
        deleteConfirm.dialogTitle = qsTr("删除平板")
        deleteConfirm.message = qsTr("删除这个平板？盘上的模型会保留在盘外，可以拖回其他平板。按 %1 可撤销。").arg(root.undoKey)
        deleteConfirm.confirmText = qsTr("删除")
        deleteConfirm.openWithAction(function() {
            if (root.editorVm) root.editorVm.deletePlate(plateIdx)
        })
    }

    // Phase 174 (FEAT-01): per-object settings override dialog. Opens when
    // selectionSettingsRequested fires (right-click Settings, GLToolbars
    // settings button, ObjectList menu). Reads/writes via the scopedOption*
    // VM proxies; Backend lives on ProjectService.
    SelectionSettingsDialog {
        id: selectionSettingsDialog
        editorVm: root.editorVm
        objectIndex: root.editorVm ? root.editorVm.selectedObjectIndex : -1
        volumeIndex: root.editorVm ? root.editorVm.selectedVolumeIndex : -1
    }

    // ── 5.2 batch 2: CloneDialog + PrimitiveSizeDialog hosting ──────────────
    // The two dialogs and the add-primitive flow live in the
    // PrepareDialogHosts composition component; the page exposes the flow
    // entry the context menu routes to.
    PrepareDialogHosts {
        id: prepareDialogHosts
        editorVm: root.editorVm
    }
    function requestAddPrimitiveFlow(primitiveType, volumeType) {
        prepareDialogHosts.requestAddPrimitiveFlow(primitiveType, volumeType)
    }

    PrepareContextMenus {
        id: prepareContextMenus
        editorVm: root.editorVm
        // U08 (⑬): per-slot filament preset labels for the Change Filament
        // submenu (upstream preset_bundle->filament_presets lookup).
        configVm: root.configVm
        onRequestAddModels: fileDialogs.openAddModels()
        onRequestAddPrimitive: (primitiveType, volumeType) => root.requestAddPrimitiveFlow(primitiveType, volumeType)
        onRequestAddSvgObject: fileDialogs.openAddSvg()
        onRequestReplacePart: fileDialogs.openReplaceWithStl()
        onRequestReplaceAll: fileDialogs.openReplaceAll()
        onRequestConfirmDelete: root.confirmDeleteSelection()
        // v5.14: plate-level destructive actions route through the shared
        // confirm dialog (Panels/Pages UI-REVIEW blocker: they used to fire
        // instantly with no confirm step).
        onRequestConfirmClearPlate: {
            deleteConfirm.dialogTitle = qsTr("清空平板")
            deleteConfirm.message = qsTr("确定要清空该平板上的全部对象吗？可通过撤销（%1）恢复。").arg(root.undoKey)
            deleteConfirm.confirmText = qsTr("清空")
            deleteConfirm.openWithAction(function() {
                if (root.editorVm) root.editorVm.removeAllOnPlate(root.editorVm.contextPlateIndex)
            })
        }
        onRequestConfirmDeletePlate: {
            root.confirmDeletePlateAt(root.editorVm ? root.editorVm.contextPlateIndex : -1)
        }
        onRequestActivateGizmo: function(mode) { root.setGizmoIfAvailable(mode) }
        onRequestObjectLayers: objectLayersDialog.open()
        // X6: the shared Rename item edits the selected row in the object
        // list (upstream obj_list()->rename_item(), GUI_ObjectList.cpp:6080)
        // -- same entry whether the menu was opened from the canvas or the
        // panel, because the menus are one shared instance.
        onRequestRenameSelected: leftSidebar.beginObjectListRename()
        onRequestRenamePlate: {
            if (!root.editorVm || root.editorVm.contextPlateIndex < 0) return
            plateDialogs.openRename(root, root.editorVm.contextPlateIndex,
                                    root.editorVm.plateName(root.editorVm.contextPlateIndex))
        }
        onRequestExport: function(separateFiles, drcFormat) {
            fileDialogs.openContextExport(separateFiles, drcFormat)
        }
        onRequestObjectGridSelected: plateDialogs.openObjectGridDialog(root)
    }

    Connections {
        target: root.editorVm ? root.editorVm : null
        function onPlateGCodeExportRequested(plateIndex) {
            fileDialogs.openExportPlateGCode(plateIndex)
        }
    }

    // Phase 175 (FEAT-02): per-object layer-range editor dialog. Reachable
    // via a new "层高范围" menu item in the object context menu.
    ObjectLayersDialog {
        id: objectLayersDialog
        editorVm: root.editorVm
        objectIndex: root.editorVm ? root.editorVm.selectedObjectIndex : -1
        onOpened: viewport3d.layerEditingInputActive = true
        onClosed: viewport3d.layerEditingInputActive = false
    }

    // RG-R15-01: the "L" plater accelerator opens the same variable-layer
    // editor as the toolbar button (GLToolbars layersEditingRequested).
    function openLayersEditing() {
        if (root.editorVm && root.editorVm.variableLayerHeightAvailable) {
            viewport3d.gizmoMode = GLViewport.GizmoVariableLayerHeight
            return
        }
        objectLayersDialog.open()
    }

    Connections {
        target: root.editorVm
        // Phase 174 (FEAT-01): opens the per-object settings override dialog.
        function onSelectionSettingsRequested() {
            selectionSettingsDialog.open()
        }
        // Phase 198 (PHASE198): opens the per-object layer-range editor. Wired
        // via signal so ObjectList right-click can trigger it without holding a
        // dialog reference (对齐上游 GUI_ObjectLayers dialog launch).
        function onObjectLayerRangeRequested() {
            objectLayersDialog.open()
        }
    }

    function applyFitHintIfReady() {
        if (!root.editorVm)
            return
        var h = root.editorVm.fitHint
        if (h && h.w > 0)
            viewport3d.requestFitView(h.x, h.y, h.z, h.w)
    }

    // Phase 121 (PAINT-03): per-gizmo brush-param selectors. The three paint
    // gizmos (Support=6, Seam=7, MMU=10) each have their own radius/tool/
    // cursor-type property set on the ViewModel; these helpers pick the active
    // set based on the current gizmoMode so the RhiViewport brushRadius /
    // brushCursorType / paintState Q_PROPERTYs bind to the right control. They
    // are pure value selectors -- no picking/geometry logic (the
    // rhiViewportSelectionPickingBridgeStaysCppOwned audit forbids that in QML).
    function _activeBrushRadius() {
        if (!root.editorVm)
            return 2
        if (viewport3d && viewport3d.gizmoMode === GLViewport.GizmoSeamPaint)
            return root.editorVm.seamPaintCursorRadius
        if (viewport3d && viewport3d.gizmoMode === GLViewport.GizmoMmuSegmentation)
            return root.editorVm.supportPaintCursorRadius
        // Default + GizmoSupportPaint: the support-paint cursor radius.
        return root.editorVm.supportPaintCursorRadius
    }
    function _activeBrushCursorType() {
        if (!root.editorVm)
            return 1
        // All three gizmos reuse supportPaintCursorType (0=Circle, 1=Sphere;
        // PAINT-MMU-TOOLS adds 2=Pointer for the MMU triangle brush, routed
        // by the viewport to the single-facet bucket fill).
        return root.editorVm.supportPaintCursorType
    }
    function _activePaintState() {
        if (!root.editorVm)
            return 1
        // Support/Seam: tool 1=Enforcer(1), 2=Blocker(2). MMU: the selected
        // extruder (1-based) maps to EnforcerBlockerType ExtruderN (value N).
        if (viewport3d && viewport3d.gizmoMode === GLViewport.GizmoMmuSegmentation)
            return root.editorVm.mmuSelectedExtruder + 1
        if (viewport3d && viewport3d.gizmoMode === GLViewport.GizmoSeamPaint)
            return root.editorVm.seamPaintTool
        if (viewport3d && (viewport3d.gizmoMode === GLViewport.GizmoFuzzySkin
                           || viewport3d.gizmoMode === GLViewport.GizmoTextureDisplacement))
            return 1 // left paints, right blocks, independent of support selection
        // GizmoSupportPaint: supportPaintTool (1=Enforcer, 2=Blocker).
        return root.editorVm.supportPaintTool
    }

    function undoFromTopbar() {
        // v5.16 (CIRC-01): dispatch to the real QUndoStack path. The previous
        // viewport3d.undo() call was a repaint-only no-op (RhiViewport.h).
        if (root.editorVm)
            root.editorVm.undo()
    }
    function redoFromTopbar() {
        if (root.editorVm)
            root.editorVm.redo()
    }
    function openPrintDialog() {
        // 5.2 Print Host batch B (D2): the preset-driven send dialog wins
        // when a real client is configured; the device channel otherwise.
        fileDialogs.openSendToHostOrPrint(printDlg)
    }
    function openExportDialog() {
        if (!root.editorVm || !root.editorVm.canExportGCode) {
            if (root.editorVm)
                root.editorVm.requestExportGCode("")
            return
        }
        fileDialogs.openExportGCode()
    }

    function openContextExport() {
        fileDialogs.openContextExport(false, false)
    }

    // GL FBO 缩略图捕获（对齐上游 PartPlate::thumbnail_data）
    function requestGLThumbnail() {
        viewport3d.requestThumbnailCapture(root.editorVm ? root.editorVm.currentPlateIndex : 0, 128)
    }

    // Phase 156 (CLOS-03): session-capture sweep for plates missing a
    // thumbnail. Lives on the page ROOT scope — the sessionThumbScheduler
    // Timer calls root.captureMissingPlateThumbnails(), and the former
    // depth-3 declaration made that call throw a silent TypeError, so the
    // scheduler never ran (G3 debt ①, fixed 2026-10-19).
    function captureMissingPlateThumbnails() {
        if (!root.editorVm || !viewport3d) return
        const count = root.editorVm.plateCount
        if (count <= 0) return
        // Capture any plate that has no thumbnail yet (including non-current
        // plates — the gap Phase 151 left). The per-plate signal handler in
        // the viewport Connections persists each capture into
        // PartPlate::setThumbnail.
        for (let i = 0; i < count; i++) {
            if (root.editorVm.plateThumbnailBase64(i).length === 0) {
                viewport3d.requestThumbnailCapture(i, 128)
            }
        }
    }

    function thumbnailSource(data) {
        if (!data || data.length === 0)
            return ""
        return data.indexOf("data:image/") === 0 ? data : "data:image/png;base64," + data
    }

    function setGizmoIfAvailable(mode) {
        if (!root.editorVm || ((root.editorVm.availableGizmoMask & (1 << mode)) === 0))
            return false
        viewport3d.gizmoMode = mode
        return true
    }

    // GAP-4 (HOTKEYS-UPSTREAM-ALIGN): keyboard shortcuts matching the
    // upstream OrcaSlicer Plater table (KBShortcutsDialog.cpp:222-274,
    // implemented in GLCanvas3D.cpp:3089-3306 on_char):
    //   M/S/R = gizmo move/scale/rotate, C = cut, F = place face on bed,
    //   P = paint-on seam, T = text emboss, A / Shift+A = arrange all /
    //   selected plate, Shift+R = auto orient, I / O = zoom, Tab = switch
    //   Prepare/Preview, Shift+Tab = collapse sidebar, 1-9(0) = set
    //   extruder. Arrows nudge, Esc deselects, Ctrl+A select all, Ctrl+D is
    //   Delete all (bound in main.qml -- the old per-page Ctrl+D duplicate
    //   was the conflict, now removed). Ctrl+U measure and Ctrl+Shift+X cut
    //   remain as documented OWzx extensions; W/E (Blender-style) were
    //   self-invented and are gone.
    // CANVAS-FOCUS: the whole key table lives in this function, invoked from
    // Keys.onPressed below while the page root holds active focus -- the QML
    // equivalent of upstream routing wxEVT_CHAR into the focused GLCanvas3D
    // (MainFrame/KBShortcutsDialog.cpp global list). A focused text field
    // never reaches here because it consumes character keys first, which
    // matches the upstream IsTextFocused gate.
    function handleDeleteKey() {
        keyboardHandler.handleDeleteKey()
    }

    function handleCanvasKey(event) {
        keyboardHandler.handleCanvasKey(event)
    }

    Keys.onPressed: (event) => root.handleCanvasKey(event)

    PrepareKeyboardHandler {
        id: keyboardHandler
        editorVm: root.editorVm
        viewport3d: root.viewport3d
        setGizmoIfAvailable: root.setGizmoIfAvailable
        confirmDeleteFn: root.confirmDeleteSelection
    }

    // Rename dialog removed with the object-menu "Rename" entry: the upstream
    // FFF viewport object menu carries no Rename item
    // (GUI_Factories.cpp:1463-1524), so the dialog had no live trigger left.

    function openPlateSettings(plateIndex) {
        plateDialogs.openSettings(root, plateIndex)
    }

    PreparePlateDialogs {
        id: plateDialogs
        editorVm: root.editorVm
        configVm: root.configVm
    }

    PrepareFileDialogs {
        id: fileDialogs
        editorVm: root.editorVm
    }
    PrintDialog {
        id: printDlg
        editorVm: root.editorVm
        // R-P1.E: SelectMachineDialog needs the device VM; it was never
        // injected, so the print flow always opened with an empty device list.
        monitorVm: typeof Backend !== "undefined" ? Backend.monitorViewModel : null
    }

    Rectangle {
        anchors.fill: parent
        color: Theme.bgBase

        RowLayout {
            anchors.fill: parent
            spacing: 0

            // ═══ Left sidebar (280px) ═══
            // Phase 4: DockableSidebar 替代固定 LeftSidebar
            // 折叠/宽度/dockArea 由 Backend 统一管理 + 持久化 (ARCH-08/09/10)
            // dockArea=Right 时通过 Layout 顺序镜像 (见下方 RowLayout 逻辑)
            DockableSidebar {
                id: leftSidebar
                Layout.fillHeight: true
                // UI-review-helium P0: keep the collapsed expand-handle strip
                // clickable (was 0 -> the anchors.fill handle had no width).
                Layout.preferredWidth: root.sidebarCollapsed ? leftSidebar.collapsedWidth : root.sidebarWidth
                Layout.topMargin: 0
                Layout.bottomMargin: 0
                // 折叠时完全收起 (宽度 0 + 隐藏), viewportArea 独占
                collapsed: root.sidebarCollapsed
                sidebarWidth: root.sidebarWidth
                minWidth: root.sidebarMinWidth
                maxWidth: root.sidebarMaxWidth
                editorVm: root.editorVm
                configVm: root.configVm
                processCategory: root.processCategory
                // X6 补全: volume double-click fit passthrough.
                viewportRef: viewport3dRef
                _isRightDocked: root.sidebarDockArea === 1   // sdaRight
                toggleRequested: root.sidebarToggleRequested
                widthChangeRequested: root.sidebarWidthChanged
                onExportRequested: root.openExportDialog()
                // X6: the object-list panel already resolved the menu family
                // against the shared VM context (same surface the canvas
                // right-click uses); popup the SAME menu instance here.
                onObjectListMenuRequested: function(family, menuX, menuY) {
                    prepareContextMenus.openResolved(family, menuX, menuY)
                }
                onPlateSettingsRequested: function(plateIndex) {
                    root.openPlateSettings(plateIndex)
                }
                visible: root.leftPanelVisible
            }

            // ═══ Center: 3D Viewport + overlays ═══
            Item {
                id: viewportArea
                Layout.fillWidth: true
                Layout.fillHeight: true

                // ── Phase G4: 3D 视口工具栏 overlay ──
                // v5.16 (NAVIGATOR): navigator cube label overlay
                // (upstream ImGuizmo axis/face labels).
                NavigatorLabels {
                    anchors.fill: parent
                    z: 99
                    viewport: viewport3d
                }

                // MP9 (dev plan 多盘 2026-10-20): the Select Plate rail
                // (upstream ImGui select-plate toolbar, GLCanvas3D.cpp:8909+)
                // on the canvas' left edge. Layout upstream; brand tokens.
                SelectPlateRail {
                    z: 99
                    anchors.left: parent.left
                    anchors.leftMargin: 12
                    anchors.verticalCenter: parent.verticalCenter
                    editorVm: root.editorVm
                    plateActivated: (plateIndex) =>
                        viewportArea.handleRailPlateActivated(plateIndex)
                }

                // ── PLATEICONS-GL (2026-10-10): the per-plate identity
                // cluster moved INTO the 3D scene. Upstream
                // PartPlate::render_icons (PartPlate.cpp:1128-1230) draws the
                // icon column, index badge, plate name, and rename pencil as
                // ground-pinned bed quads with scene picking
                // (register_model_for_picking, PartPlate.cpp:1505-1516), so
                // they deform with the camera perspective and are occluded by
                // objects. RhiViewport now renders exactly that (atlas +
                // ground quads + ground-plane picking); this page only feeds
                // the per-plate display states, shows the hover tooltip, and
                // routes plateIconActivated to the same ViewModel actions the
                // former QML cluster buttons ran. The screen-space
                // plateCluster overlay (plateAnchors projection) is retired.
                // MP9 (dev plan 多盘 2026-10-20): Select Plate rail
                // activation — upstream select_sliced_plate semantics
                // (Plater.cpp:21184-21202): a sliced plate switches and
                // jumps to its Preview; an unsliced non-empty plate
                // switches and starts its slice; an empty plate only
                // switches. Failed plates stay on 3D (no failure record
                // yet -- see the rail's deviation note).
                function handleRailPlateActivated(plateIndex) {
                    if (!root.editorVm || plateIndex < 0)
                        return
                    const sliced = root.editorVm.isPlateSliced(plateIndex)
                    root.editorVm.setCurrentPlateIndex(plateIndex)
                    if (sliced)
                        Backend.setCurrentPage(Backend.tpPreview)
                    else if (root.editorVm.plateObjectCount(plateIndex) > 0)
                        root.editorVm.requestSlice()
                }

                function handlePlateIconActivated(plateIndex, iconId) {
                    if (!root.editorVm || plateIndex < 0)
                        return                    // Q2: icon ids dispatch on the GLViewport-exposed alias of
                    // PrepareSceneData::PlateIconId (single source), not magic
                    // numbers.
                    switch (iconId) {
                    case GLViewport.PlateIconDelete:  // upstream picking id 1
                        if (root.editorVm.canDeletePlate(plateIndex))
                            root.confirmDeletePlateAt(plateIndex)
                        break
                    case GLViewport.PlateIconOrient:  // auto orient (picking id 2)
                        if (root.editorVm.plateObjectCount(plateIndex) > 0) {
                            root.editorVm.synchronizeViewportContext(2, -1, -1, -1, plateIndex)
                            root.editorVm.autoOrientContextPlate()
                        }
                        break
                    case GLViewport.PlateIconArrange:  // arrange (picking id 3)
                        root.editorVm.arrangePlate(plateIndex)
                        break
                    case GLViewport.PlateIconLock:  // lock/unlock (picking id 4)
                        root.editorVm.togglePlateLocked(plateIndex)
                        break
                    case GLViewport.PlateIconSettings:  // plate settings (picking id 5)
                        root.openPlateSettings(plateIndex)
                        break
                    case GLViewport.PlateIconMoveFront:  // move front (picking id 7)
                        if (plateIndex > 0)
                            root.editorVm.movePlate(plateIndex, 0)
                        break
                    case GLViewport.PlateIconNameEdit:  // rename pencil (picking id 6)
                    {
                        plateDialogs.openRename(root, plateIndex, root.editorVm.plateName(plateIndex))
                        break
                    }
                    }
                }

                // Per-plate display states for the GL icon column. S1: the
                // probes are property-ized on the ViewModel
                // (editorVm.plateIconStates, NOTIFY plateChanged) -- the
                // former Connections-onStateChanged full re-query and the
                // per-dialog dialog.closed refresh layers are gone; every
                // plate-scoped mutation reaches this binding through the
                // plateChanged cluster.
                readonly property var plateIconStates:
                    root.editorVm ? root.editorVm.plateIconStates : []

                // Hover tooltip (upstream show_tooltip, PartPlate.cpp:1141:
                // the icon action hint renders at the cursor).
                Rectangle {
                    readonly property var hover: viewport3d ? viewport3d.plateIconHover : ({})
                    readonly property int hoverIcon:
                        hover && hover.icon !== undefined ? hover.icon : -1
                    // S1: lock state reads the plateIconStates cluster binding
                    // (was a non-reactive Q_INVOKABLE re-probe).
                    readonly property bool hoverPlateLocked: {
                        if (!hover || hover.plate === undefined)
                            return false
                        const states = viewportArea.plateIconStates
                        return hover.plate >= 0 && hover.plate < states.length
                            ? states[hover.plate].locked === true : false
                    }
                    readonly property string hoverText: {
                        // Q2: same GLViewport-exposed PlateIconId names as the
                        // activation switch -- no magic icon numbers.
                        // UI-review-helium P2: the tooltips were the only
                        // remaining English source copy on this page.
                        switch (hoverIcon) {
                        case GLViewport.PlateIconDelete:
                            return qsTr("移除当前平板（若非最后一个）")
                        case GLViewport.PlateIconOrient:
                            return qsTr("自动摆放当前平板上的对象")
                        case GLViewport.PlateIconArrange:
                            return qsTr("排列当前平板上的对象")
                        case GLViewport.PlateIconLock:
                            return hoverPlateLocked ? qsTr("解锁平板")
                                                    : qsTr("锁定平板")
                        case GLViewport.PlateIconSettings:
                            return qsTr("自定义当前平板")
                        case GLViewport.PlateIconMoveFront:
                            return qsTr("将该平板移到最前")
                        case GLViewport.PlateIconNameEdit:
                            return qsTr("重命名平板")
                        default: return ""
                        }
                    }
                    visible: hoverIcon >= 0 && hoverText.length > 0
                    x: (hover && hover.x !== undefined ? hover.x : 0) + 14
                    y: (hover && hover.y !== undefined ? hover.y : 0) + 14
                    z: 101
                    width: hoverLabel.implicitWidth + 16
                    height: hoverLabel.implicitHeight + 8
                    radius: Theme.radiusSM
                    color: Theme.bgFloating
                    border.width: 1
                    border.color: Theme.borderSubtle
                    Label {
                        id: hoverLabel
                        anchors.centerIn: parent
                        text: parent.hoverText
                        color: Theme.textPrimary
                        font.pixelSize: Theme.fontSizeSM
                    }
                }

                GLToolbars {
                    id: glToolbars
                    anchors.fill: parent
                    z: 100
                    editorVm: root.editorVm
                    viewport3d: root.viewport3d
                    // §6 audit: the strip clears the AI chat overlay instead
                    // of running under it (rightOverlayWidth flows main →
                    // Plater → this page for exactly this class of chrome).
                    rightOverlayWidth: root.rightOverlayWidth
                    onAddModelRequested: fileDialogs.openFile()
                    onSliceRequested: if (root.editorVm) root.editorVm.requestSlice()
                    // vp-3: variable layer height toolbar entry.
                    onLayersEditingRequested: root.openLayersEditing()
                }
                PrepareViewportBridge {
                    id: viewportBridge
                    anchors.fill: parent
                    z: 0
                    editorVm: root.editorVm
                    sharedViewport: root.sharedViewport
                    viewport3d: root.viewport3d
                    pageVisible: root.visible
                    plateIconStates: viewportArea.plateIconStates
                    viewportBottomInset: root.targetViewportBottomInset
                    dragModeHolder: root
                    brushRadiusFn: root._activeBrushRadius
                    brushCursorTypeFn: root._activeBrushCursorType
                    paintStateFn: root._activePaintState
                    onPlateIconActivated: (plateIndex, iconId) =>
                        viewportArea.handlePlateIconActivated(plateIndex, iconId)
                    onContextMenuResolved: (family, popupX, popupY) =>
                        prepareContextMenus.openResolved(family, popupX, popupY)
                }

        // AU-gcode3mf: sliced-file export in flight -> cancel affordance
        // (the worker checks the shared cancel flag at stage boundaries).
        CxButton {
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.rightMargin: Theme.insetMD
            anchors.bottomMargin: Theme.insetMD
            text: qsTr("取消导出")
            compact: true
            cxStyle: CxButton.Style.Secondary
            visible: root.editorVm && (root.editorVm.gcode3mfExporting || root.editorVm.project3mfExporting)
            z: 96
            onClicked: {
                if (!root.editorVm)
                    return
                if (root.editorVm.gcode3mfExporting)
                    root.editorVm.cancelExportGcode3mf()
                else
                    root.editorVm.cancelExportProject3mf()
            }
        }

        SliceDoctorPanel { // 切片医生离线报告（独立于 AI 助手，含入口与抽屉）
            anchors.fill: parent; viewportTopInset: 8 + glToolbars.viewportToolbarHeight + Theme.insetMD; rightOverlayWidth: root.rightOverlayWidth }        // ── 视口告警覆盖层（对齐上游 EWarning / Plater::_set_warning_notification）──
        Rectangle {
            objectName: "viewportWarningBanner"
            readonly property real maxBannerWidth: Math.max(0, parent.width - root.rightOverlayWidth - 2 * Theme.insetMD)
            anchors.bottom: parent.bottom
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.horizontalCenterOffset: -root.rightOverlayWidth / 2
            anchors.bottomMargin: Theme.insetMD
            width: Math.min(maxBannerWidth, warningIcon.implicitWidth + warningContent.spacing + warningMeasureText.implicitWidth + 28)
            height: warningContent.implicitHeight + 16
            radius: Theme.radiusLG
            color: root.editorVm && root.editorVm.viewportWarning === 2 ? Theme.bgErrorSubtle : Theme.bgWarningSubtle
            border.width: 1
            border.color: root.editorVm && root.editorVm.viewportWarning === 2 ? Theme.statusError : Theme.statusWarning
            visible: root.editorVm ? root.editorVm.hasViewportWarning : false
            opacity: visible ? 1.0 : 0.0
            Behavior on opacity { NumberAnimation { duration: Theme.motionNormal } }

            Text {
                id: warningMeasureText
                visible: false
                text: root.editorVm ? root.editorVm.viewportWarningMessage : ""
                font.pixelSize: Theme.fontSizeSM
            }
            RowLayout {
                id: warningContent
                anchors.left: parent.left; anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                anchors.leftMargin: 14; anchors.rightMargin: 14
                spacing: 8
                Text {
                    id: warningIcon
                    Layout.alignment: Qt.AlignTop
                    text: root.editorVm && root.editorVm.viewportWarning === 2 ? "⚠" : "⚡"
                    font.pixelSize: Theme.fontSizeLG
                    color: root.editorVm && root.editorVm.viewportWarning === 2 ? Theme.statusError : Theme.statusWarning
                }
                Text {
                    objectName: "viewportWarningText"
                    text: root.editorVm ? root.editorVm.viewportWarningMessage : ""
                    color: Theme.textPrimary
                    font.pixelSize: Theme.fontSizeSM
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                }
            }
        }

        // Gradient overlay removed — was blocking GL FBO rendering

        // 支撑/缝线绘制信息面板（对齐上游 GLGizmoFdmSupports info panel）
        // R1B-19: the strip pins to the upstream dark-glass window treatment
        // in BOTH themes (ImGuiWrapper::COL_WINDOW_BACKGROUND {0.1,0.1,0.1,0.8},
        // ImGuiWrapper.cpp:170 + :3453 — theme-independent, same family as
        // tipGlassBg). The old Theme.bgFloating surface rendered pale-yellow
        // in light / purple in dark: its hex literals store the alpha last
        // (#f5f7fad9 / #4f4f51d9) but QML parses 8-digit hex as #AARRGGBB,
        // so the blue byte lands in the alpha slot of the sampled pixel.
        // The token fix belongs to the ThemeTokens table (RhiViewport.h,
        // out of this wave's reach); the glass tokens below already carry
        // the pinned values.

                PrepareTransformPanels {
                    anchors.fill: parent; z: 10; editorVm: root.editorVm
                    viewport3d: root.viewport3d; gizmoPanelTopOffset: root.gizmoPanelTopOffset; settingsVm: root.settingsVm
                }
                PrepareCutPanels {
                    anchors.fill: parent; z: 10; editorVm: root.editorVm
                    viewport3d: root.viewport3d; gizmoPanelTopOffset: root.gizmoPanelTopOffset
                }
                PreparePaintPanels {
                    anchors.fill: parent; z: 10; editorVm: root.editorVm
                    viewport3d: root.viewport3d; gizmoPanelTopOffset: root.gizmoPanelTopOffset
                }
                PrepareTextureDisplacementPanel {
                    anchors.fill: parent; z: 10; editorVm: root.editorVm
                    viewport3d: root.viewport3d; gizmoPanelTopOffset: root.gizmoPanelTopOffset
                }
                PrepareVariableLayerHeightPanel {
                    anchors.fill: parent; z: 10; editorVm: root.editorVm
                    viewport3d: root.viewport3d; gizmoPanelTopOffset: root.gizmoPanelTopOffset
                }
                PrepareMeasureAndMeshPanels {
                    anchors.fill: parent; z: 10; editorVm: root.editorVm
                    viewport3d: root.viewport3d; gizmoPanelTopOffset: root.gizmoPanelTopOffset; settingsVm: root.settingsVm
                }
                PrepareEmbossAndTextPanels {
                    anchors.fill: parent; z: 10; editorVm: root.editorVm
                    viewport3d: root.viewport3d; gizmoPanelTopOffset: root.gizmoPanelTopOffset
                }
                CadBuildTimelineBar {
                    z: 15
                    readonly property real safeRight: Math.max(
                        Theme.spacingMD, parent.width - root.rightOverlayWidth - Theme.spacingLG)
                    readonly property real freeLeft: Math.min(156, Math.max(Theme.spacingMD, safeRight - 380))
                    availableWidth: Math.max(220, safeRight - freeLeft)
                    x: Math.max(Theme.spacingMD, Math.min(Math.round(freeLeft + (availableWidth - width) * 0.5),
                                                          Math.round(safeRight - width)))
                    anchors { bottom: parent.bottom; bottomMargin: Theme.spacingLG }
                    editorVm: root.editorVm
                    viewport3d: root.viewport3d
                }
            } // end viewportArea

        } // end RowLayout

        // 转发预览请求到页面导航（对齐上游 Plater::priv::on_preview）
        Connections {
            target: root.editorVm
            function onPreviewRequested() { Backend.setCurrentPage(Backend.tpPreview) }
            // 平板切换或对象变更时请求 GL 缩略图更新（对齐上游 Plater::update_plate_thumbnails）
            function onCurrentPlateIndexChanged() { root.requestGLThumbnail() }
            // MP5 (dev plan 多盘 2026-10-20): slice-all advance hands the
            // view to the newly-current plate (upstream select_plate_view).
            function onSliceAllAdvanced(plateIndex) { viewport3d.requestZoomToPlate(plateIndex) }
            function onSceneTopologyChanged() { sessionThumbScheduler.restart() }
            function onPlateChanged() { sessionThumbScheduler.restart() }
            function onTransformChanged() { sessionThumbScheduler.restart() }
        }

        // layout-5: the bottom plate-card bar is gone (reference truth and
        // upstream Plater.cpp:7467-7472 keep the center pane GL-only), but
        // the capture flow stays: thumbnails persist into
        // PartPlate::setThumbnail for project save
        // (Plater::update_plate_thumbnails).
        Connections {
            target: viewport3d
            function onThumbnailCaptured() { /* per-plate path below does the routing */ }
            // Phase 156 (CLOS-03): per-plate capture delivery. Routes the
            // captured bytes back into PartPlate::setThumbnail via the
            // ProjectService write path so non-current plates retain real
            // thumbnails within the session (the gap that forced Phase 151 to
            // ship persisted-only).
            // G-04: variant-aware routing -- 0=main (writes the main AND
            // no_light caches server-side), 1=picking (writes the picking
            // cache). A completed main capture cascades one picking capture
            // for the same plate so both families stay populated for save.
            function onThumbnailCapturedForPlate(plateIndex, data, variant) {
                if (!root.editorVm || !data || data.length === 0) return
                const v = (variant === undefined) ? 0 : variant
                if (v === 1) {
                    root.editorVm.setPlatePickThumbnailFromBase64(plateIndex, data)
                    return
                }
                root.editorVm.setPlateThumbnailFromBase64(plateIndex, data)
                if (viewport3d)
                    viewport3d.requestThumbnailCapture(plateIndex, 128, 1)
            }
        }

        // Phase 156 (CLOS-03): session-capture scheduler. Iterates plates and
        // requests a thumbnail capture for each plate that lacks one. Aligned
        // with upstream Plater::update_plate_thumbnails (fires on content
        // change + before save). The renderer's queued delivery serializes captures naturally.
        Timer { id: sessionThumbScheduler; interval: 250; repeat: false; onTriggered: root.captureMissingPlateThumbnails() }

    }
}
